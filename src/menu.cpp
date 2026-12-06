// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// The settings menu, which runs as its own process in its own ordinary window.
// See shared.hpp for why it is not drawn by the overlay.
#include "shared.hpp"
#include "fire.hpp"
#include "x11_overlay.hpp"

#include <raylib.h>
#include <rlgl.h>
#include <imgui.h>
#include <rlImGui.h>
#include <algorithm>
#include <cstdio>
#include <sys/prctl.h>
#include <unistd.h>
#include <signal.h>

// One accent, #7cffa8 on near black, shared with the banner run.sh prints, so
// the launcher and the menu read as one tool.
static const ImVec4 kAccent(0.486f, 1.000f, 0.659f, 1.0f);

static ImVec4 accent(float a) { return ImVec4(kAccent.x, kAccent.y, kAccent.z, a); }

static void applyTheme() {
    ImVec4* c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text]                      = ImVec4(0.812f, 0.910f, 0.863f, 1.00f);
    c[ImGuiCol_TextDisabled]              = ImVec4(0.435f, 0.502f, 0.475f, 1.00f);
    c[ImGuiCol_WindowBg]                  = ImVec4(0.016f, 0.027f, 0.039f, 1.00f);
    c[ImGuiCol_PopupBg]                   = ImVec4(0.027f, 0.043f, 0.051f, 0.97f);
    c[ImGuiCol_Border]                    = accent(0.20f);
    c[ImGuiCol_FrameBg]                   = accent(0.07f);
    c[ImGuiCol_FrameBgHovered]            = accent(0.15f);
    c[ImGuiCol_FrameBgActive]             = accent(0.24f);
    c[ImGuiCol_ScrollbarBg]               = ImVec4(0.f, 0.f, 0.f, 0.20f);
    c[ImGuiCol_ScrollbarGrab]             = accent(0.22f);
    c[ImGuiCol_ScrollbarGrabHovered]      = accent(0.36f);
    c[ImGuiCol_ScrollbarGrabActive]       = accent(0.52f);
    c[ImGuiCol_CheckMark]                 = kAccent;
    c[ImGuiCol_SliderGrab]                = accent(0.62f);
    c[ImGuiCol_SliderGrabActive]          = kAccent;
    c[ImGuiCol_Button]                    = accent(0.10f);
    c[ImGuiCol_ButtonHovered]             = accent(0.24f);
    c[ImGuiCol_ButtonActive]              = accent(0.38f);
    c[ImGuiCol_Header]                    = accent(0.12f);
    c[ImGuiCol_HeaderHovered]             = accent(0.24f);
    c[ImGuiCol_HeaderActive]              = accent(0.36f);
    c[ImGuiCol_Separator]                 = accent(0.22f);
    c[ImGuiCol_SeparatorHovered]          = accent(0.45f);
    c[ImGuiCol_SeparatorActive]           = kAccent;
    c[ImGuiCol_ResizeGrip]                = accent(0.12f);
    c[ImGuiCol_ResizeGripHovered]         = accent(0.35f);
    c[ImGuiCol_ResizeGripActive]          = accent(0.60f);
    c[ImGuiCol_InputTextCursor]           = kAccent;
    c[ImGuiCol_Tab]                       = accent(0.06f);
    c[ImGuiCol_TabHovered]                = accent(0.28f);
    c[ImGuiCol_TabSelected]               = accent(0.18f);
    c[ImGuiCol_TabSelectedOverline]       = kAccent;
    c[ImGuiCol_TabDimmed]                 = accent(0.04f);
    c[ImGuiCol_TabDimmedSelected]         = accent(0.12f);
    c[ImGuiCol_TabDimmedSelectedOverline] = accent(0.50f);
    c[ImGuiCol_TextLink]                  = kAccent;
    c[ImGuiCol_TextSelectedBg]            = accent(0.30f);
    c[ImGuiCol_DragDropTarget]            = kAccent;
    c[ImGuiCol_NavCursor]                 = kAccent;
}

// A slider with a box beside it to type the same number into, for when the
// slider is too coarse or does not reach: the box takes the wider range.
static void sliderTyped(const char* id, const char* label, int* v, int lo, int hi,
                        int typedLo, int typedHi, const char* fmt) {
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(220.f);
    ImGui::SliderInt("##slider", v, lo, hi, fmt);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.f);
    ImGui::InputInt("##typed", v, 0, 0);
    *v = std::clamp(*v, typedLo, typedHi);
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    ImGui::PopID();
}

static void sliderTyped(const char* id, const char* label, float* v, float lo, float hi,
                        float typedLo, float typedHi, const char* fmt) {
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(220.f);
    ImGui::SliderFloat("##slider", v, lo, hi, fmt);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90.f);
    ImGui::InputFloat("##typed", v, 0.f, 0.f, "%.2f");
    *v = std::clamp(*v, typedLo, typedHi);
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    ImGui::PopID();
}

// What a feature kept to the main weapon does about what is in the hand, as
// the overlay last looked (fire::Hand): `does` with the weapon out, `instead`
// with anything else in the hand or nothing read.
static void handNote(uint8_t hand, const char* does, const char* instead) {
    switch (hand) {
    case fire::kHandMain:
        ImGui::TextDisabled("The main weapon is out, so it %s.", does);
        break;
    case fire::kHandOther:
        ImGui::TextDisabled("Something else is in the hand,\nso %s.", instead);
        break;
    case fire::kHandUnread:
        ImGui::TextDisabled("What is in the hand cannot be read,\nso %s.", instead);
        break;
    default:
        ImGui::TextDisabled("offsets.cfg cannot say what is in the hand yet,\n"
                            "so this changes nothing.");
        break;
    }
}

static void drawSettingsPanel(const Status& st) {
    // The panel fills the window; the window itself is what the user moves and
    // resizes, so ImGui does not draw a second set of chrome inside it.
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2((float)GetScreenWidth(), (float)GetScreenHeight()));
    // Only the panel's background fades; the text and widgets on it stay solid,
    // which keeps it readable over whatever is behind.
    ImGui::SetNextWindowBgAlpha((float)g_menuAlpha / 255.f);
    ImGui::Begin("Umbra", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove    | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoBringToFrontOnFocus);

    // Header: name, and the two facts worth seeing without opening a tab.
    ImGui::TextColored(kAccent, "UMBRA");
    ImGui::SameLine();
    ImGui::TextDisabled("| %d entities", st.entityCount);
    if (g_aimEnabled) {
        const bool notMain = st.aimHeld && !fire::lets((fire::Hand)st.aimHand);
        ImGui::SameLine();
        ImGui::TextColored(notMain || st.aimSuppressed || st.aimKillPaused || st.aimLostWaiting
                                             ? ImVec4(1.0f, 0.8f, 0.3f, 1.0f)
                           : st.aimHeld       ? kAccent
                                             : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                           notMain          ? "| aim let go (not the main weapon)"
                           : st.aimKillPaused ? "| aim paused (kill)"
                           : st.aimLostWaiting ? "| aim waiting (behind cover)"
                           : st.aimSuppressed ? "| aim released"
                           : st.aimHeld     ? "| AIM" : "| aim");
    }
    if (g_trigEnabled) {
        ImGui::SameLine();
        ImGui::TextColored(st.trigOnTarget ? kAccent
                                          : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                           st.trigOnTarget ? "| TRIG" : "| trig");
    }
    if (g_rapidEnabled) {
        ImGui::SameLine();
        ImGui::TextColored(st.rapidOn == 2 ? kAccent
                                          : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                           st.rapidOn == 2 ? "| RAPID" : "| rapid");
    }
    ImGui::Separator();

    if (ImGui::BeginTabBar("umbra_tabs")) {

    if (ImGui::BeginTabItem("ESP")) {
        ImGui::Checkbox("Boxes",       &g_espBoxes);
        ImGui::Checkbox("Skeleton",    &g_espSkeleton);
        // A player turned into a prop gets a circle on the prop's own box; the
        // X stays for behind cover.
        ImGui::Checkbox("Props as players (skeleton, no circle)", &g_espPropSkeleton);
        ImGui::Checkbox("Outline",     &g_espOutline);
        if (g_espOutline) {
            ImGui::SameLine();
            // What the outline is drawn from: the mesh where it was read, the
            // tubes on the bones where it was not.
            if (st.bodyShown > 0 || st.outlineTubes > 0)
                ImGui::TextDisabled("(%d from the mesh, %d from the bones)",
                                    st.bodyShown, st.outlineTubes);
            else if (st.bodyRefused > 0 && st.bodyBuilt == 0)
                ImGui::TextDisabled("(mesh not in memory, the bones stand in)");
            else
                ImGui::TextDisabled("(nobody to outline)");
            ImGui::SliderFloat("Outline width", &g_espOutlineWidth, 1.0f, 6.0f, "%.1f px");
            ImGui::SliderInt("Outline fill", &g_espOutlineFill, 0, 160);
        }
        ImGui::Checkbox("Snaplines",   &g_espSnaplines);
        if (g_espSnaplines) {
            ImGui::SameLine();
            ImGui::Checkbox("from crosshair", &g_espSnapCenter);
        }
        ImGui::Checkbox("Health",      &g_espHealth);
        ImGui::Checkbox("Names",       &g_espName);
        ImGui::Checkbox("Distance",    &g_espDistance);
        ImGui::Checkbox("Team colors", &g_espTeamColor);
        ImGui::Spacing();
        ImGui::Checkbox("Show squadmates", &g_espTeammates);
        ImGui::Checkbox("Show self",       &g_espSelf);
        ImGui::Checkbox("Show spectators", &g_espSpectators);
        ImGui::SameLine(); ImGui::TextDisabled("(0 health, the game never draws them)");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::SliderInt("Opacity",       &g_espAlpha, 30, 255);
        ImGui::SliderFloat("Line width",  &g_espThickness, 1.f, 6.f, "%.1f px");
        ImGui::SliderFloat("Text size",   &g_espTextSize, 8.f, 28.f, "%.0f px");
        ImGui::SliderFloat("Max distance", &g_maxEspDist, 50.f, 1000.f, "%.0f m");
        ImGui::SliderFloat("Box headroom", &g_boxHeadroom, 0.f, 0.20f, "%.3f");
        ImGui::SameLine(); ImGui::TextDisabled("(no skeleton only)");
        ImGui::SliderFloat("Min box height", &g_boxMinPx, 0.f, 60.f, "%.0f px");
        ImGui::SameLine();
        ImGui::TextDisabled(g_boxMinPx <= 0.f ? "(off: true scaling)"
                                              : "(far targets stop shrinking)");
        ImGui::Spacing();
        ImGui::SliderFloat("FOV scale", &g_fovScale, 0.70f, 1.60f, "%.3f");
        ImGui::TextDisabled("game FOV %.1f -> drawn at %.1f",
                            st.camFov, st.camFov * g_fovScale);
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Off-screen")) {
        ImGui::Checkbox("Enabled##oof", &g_oofEnabled);
        ImGui::SameLine();
        ImGui::TextDisabled("(pins toward players off the screen)");
        if (!g_oofEnabled) ImGui::BeginDisabled();

        // At the top the pins leave the ring for the window's own edge.
        ImGui::SliderFloat("Ring radius", &g_oofRadius, 60.f, kOofRadiusEdge,
                           g_oofRadius >= kOofRadiusEdge ? "window edge" : "%.0f px");
        ImGui::SameLine();
        ImGui::TextDisabled(g_oofRadius >= kOofRadiusEdge ? "(along the border)"
                                                          : "(max = window edge)");
        ImGui::SliderFloat("Pin size", &g_oofSize, 8.f, 40.f, "%.0f px");
        ImGui::SliderFloat("Max distance##oof", &g_oofMaxDist, 10.f, 300.f, "%.0f m");
        // The reader stops listing players at the ESP's own max distance, so
        // nothing past it can get a pin either.
        if (g_oofMaxDist > g_maxEspDist) {
            ImGui::SameLine();
            ImGui::TextDisabled("(ESP stops at %.0f m)", g_maxEspDist);
        }
        ImGui::Checkbox("Smaller when far", &g_oofScaleDist);
        ImGui::SliderInt("Opacity##oof", &g_oofAlpha, 10, 255);
        ImGui::SameLine(); ImGui::TextDisabled("(all of it, flicker included)");
        ImGui::SliderInt("Far opacity", &g_oofFarAlpha, 0, 255);
        ImGui::SameLine();
        ImGui::TextDisabled("(%d%% of Opacity at max distance)", g_oofFarAlpha * 100 / 255);

        ImGui::Separator();
        ImGui::TextDisabled("On each pin");
        ImGui::Checkbox("Class letter", &g_oofLetters);
        ImGui::SameLine(); ImGui::TextDisabled("(L / M / H)");
        ImGui::Checkbox("Distance behind it", &g_oofDistance);
        ImGui::Checkbox("Height marker", &g_oofHeight);
        ImGui::SameLine(); ImGui::TextDisabled("(above / below you)");
        if (g_oofHeight)
            ImGui::SliderFloat("Counts from", &g_oofHeightM, 1.f, 20.f, "%.1f m");
        ImGui::Checkbox("Health band", &g_oofHealth);
        ImGui::Checkbox("Show squadmates##oof", &g_oofTeammates);

        ImGui::Separator();
        ImGui::TextDisabled("Close-range warning");
        ImGui::Checkbox("Neon flicker", &g_oofFlash);
        if (g_oofFlash) {
            ImGui::SliderFloat("Starts at", &g_oofFlashDist, 3.f, 100.f, "%.0f m");
            ImGui::SliderFloat("Slowest", &g_oofFlashMinHz, 0.5f, 10.f, "%.1f /s");
            ImGui::SliderFloat("Fastest", &g_oofFlashMaxHz, 1.f, 20.f, "%.1f /s");
            if (g_oofFlashMaxHz < g_oofFlashMinHz) g_oofFlashMaxHz = g_oofFlashMinHz;
            ImGui::TextDisabled("Speeds up steadily as they close in.");
        }
        if (!g_oofEnabled) ImGui::EndDisabled();
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Aim")) {
        ImGui::Checkbox("Enabled##aim", &g_aimEnabled);
        ImGui::SameLine();
        if (st.vmouseReady)
            ImGui::TextDisabled("HOME toggles");
        else
            ImGui::TextColored(ImVec4(1.f, 0.4f, 0.4f, 1.f), "no mouse backend");

        const char* btns[] = { "Right mouse (ADS)", "Left mouse", "Either" };
        ImGui::Combo("Hold", &g_aimButton, btns, 3);
        ImGui::Checkbox("Main weapon only##aim", &g_aimMainOnly);
        ImGui::SameLine();
        ImGui::TextDisabled(g_aimMainOnly ? "(lets go while anything else is out)"
                                          : "(pulls with gadgets out too)");
        if (g_aimMainOnly)
            handNote(st.aimHand, "pulls", "it lets go");
        const char* bones[] = { "Head", "Chest", "Body", "Legs", "Whole body" };
        ImGui::Combo("Target bone", &g_aimBone, bones, 5);
        if (g_aimBone == 4) {
            ImGui::Checkbox("Include legs", &g_aimLegs);
            if (!g_aimLegs) {
                ImGui::SameLine();
                ImGui::TextDisabled("(head, body and arms; the trigger too)");
            }
        } else {
            ImGui::Checkbox("Whole part, not a point", &g_aimZone);
        }
        if (g_aimBone == 4 || g_aimZone) {
            ImGui::TextDisabled("Free while on it; pulled back in the shortest way once off.");
            ImGui::SliderFloat("Pull in", &g_aimZoneDepth, 0.f, 0.9f, "%.2f");
            ImGui::SameLine();
            ImGui::TextDisabled("(of the way to the middle)");
            // One body for both: where the aim lets go is where the trigger fires.
            ImGui::SliderFloat("Body size##aim", &g_trigSizeScale, 0.0f, 3.0f, "%.2f");
            ImGui::SameLine();
            ImGui::TextDisabled(g_trigSizeScale <= 0.05f ? "(trigger on pixels; true size)"
                                                        : "(the trigger's too)");
        }

        ImGui::Separator();
        ImGui::TextDisabled("Motion");
        ImGui::Combo("Smoothing", &g_aimSmoothMode, "divisor\0inertia (EMA)\0");
        ImGui::SliderFloat("Smoothness", &g_aimSmooth, 1.f, 20.f, "%.1f");
        if (g_aimSmoothMode == 1)
            ImGui::SliderFloat("Inertia", &g_aimInertia, 0.f, 1.f, "%.2f");
        ImGui::Checkbox("Predict moving targets", &g_aimPredict);
        if (g_aimPredict) {
            ImGui::SliderFloat("Lead (ms)", &g_aimLeadMs, 0.f, 120.f, "%.0f");
            // Only a shot that takes time to arrive needs leading by its flight,
            // and one that drops on the way is led as if it flew straight.
            ImGui::SliderFloat("Shot speed (m/s)", &g_aimShotSpeed, 0.f, 1000.f, "%.0f");
            ImGui::SameLine();
            ImGui::TextDisabled(g_aimShotSpeed <= 0.f ? "(arrives at once)" : "(led by its flight too)");
        }
        // The curve shapes the path whatever button drives the aim, so it is
        // not tied to the quick-scope button condition below.
        ImGui::Checkbox("Curved pull", &g_aimCurve);
        ImGui::SameLine();
        ImGui::TextDisabled("(arc instead of a straight line)");
        if (g_aimCurve) {
            ImGui::SliderFloat("Bow: sideways -> up/down", &g_aimCurveX, 0.5f, 20.f, "%.2f");
            ImGui::SameLine(); ImGui::TextDisabled("(lower = wider)");
            ImGui::SliderFloat("Bow: up/down -> sideways", &g_aimCurveY, 0.5f, 20.f, "%.2f");
            ImGui::SameLine(); ImGui::TextDisabled("(lower = wider)");
            ImGui::BeginDisabled(g_aimCurveRandom);
            ImGui::Checkbox("Arc above", &g_aimCurveAbove);
            ImGui::SameLine(); ImGui::TextDisabled(g_aimCurveAbove ? "" : "(below)");
            ImGui::EndDisabled();
            ImGui::Checkbox("Either side, at random", &g_aimCurveRandom);
            ImGui::SameLine(); ImGui::TextDisabled("(picked as each pull starts)");
            ImGui::SliderFloat("Curve jitter (%)", &g_aimCurveJitter, 0.f, 25.f, "%.1f");
        }
        // See hand.hpp: both ride on the pull, whichever smoothing drives it.
        ImGui::Checkbox("Hand noise", &g_aimNoise);
        ImGui::SameLine();
        ImGui::TextDisabled("(wander, shake, push noise)");
        if (g_aimNoise)
            ImGui::SliderFloat("Amount##noise", &g_aimNoiseAmt, 0.f, 4.f, "%.2f");
        ImGui::Checkbox("Land short, then correct", &g_aimReach);
        ImGui::SameLine();
        ImGui::TextDisabled("(or past, on a new target)");

        // Quick scope only means something when the aim is on a different
        // button from the shot. On "Left mouse" or "Either" the trigger IS the
        // aim button, so firing would release and re-arm in the same instant
        // and do nothing at all.
        const bool qsUsable = (g_aimButton == 0);
        if (!qsUsable) ImGui::BeginDisabled();
        ImGui::Checkbox("Quick scope", &g_aimQuickScope);
        ImGui::SameLine();
        ImGui::TextDisabled(qsUsable ? "(let go the moment you fire)"
                                     : "(needs Hold = right mouse)");
        if (g_aimQuickScope && qsUsable) {
            ImGui::SliderInt("Re-arm (ms)", &g_aimQuickRestoreMs, 0, 1500);
            ImGui::SameLine();
            ImGui::TextDisabled(g_aimQuickRestoreMs == 0 ? "(next ADS press)" : "");
        }
        if (!qsUsable) ImGui::EndDisabled();

        ImGui::Checkbox("Pause after a kill", &g_aimKillPause);
        ImGui::SameLine();
        ImGui::TextDisabled("(no snapping to the next target)");
        if (g_aimKillPause) {
            ImGui::SliderInt("Re-arm (ms)##kill", &g_aimKillRestoreMs, 0, 1500);
            ImGui::SameLine();
            ImGui::TextDisabled(g_aimKillRestoreMs == 0 ? "(next press)" : "");
        }

        // Only aiming at visible players does the aim leave someone for going
        // behind cover, so only then is there anything to wait for.
        ImGui::Checkbox("Wait when the target goes behind cover", &g_aimLostWait);
        ImGui::SameLine();
        ImGui::TextDisabled(g_aimVisibleOnly ? "(before the next target)" : "(needs Aim: visible only)");
        if (g_aimLostWait)
            ImGui::SliderInt("Wait (ms)##lost", &g_aimLostWaitMs, 0, 1500);

        ImGui::Separator();
        ImGui::TextDisabled("Target choice");
        ImGui::SliderFloat("Near me <-> crosshair", &g_aimTargetBias, 0.f, 1.f, "%.2f");
        ImGui::SliderFloat("Prefer low health", &g_aimWeakBias, 0.f, 1.f, "%.2f");
        ImGui::Checkbox("Sticky target", &g_aimSticky);
        if (g_aimSticky)
            ImGui::SliderFloat("Stickiness", &g_aimStickiness, 1.0f, 3.0f, "%.2f");
        ImGui::SliderFloat("FOV (px)",     &g_aimFovPx, 20.f, 600.f, "%.0f");
        ImGui::Checkbox("Show FOV circle", &g_aimShowFov);
        ImGui::Checkbox("Scale FOV by distance", &g_aimDistFov);
        ImGui::SliderFloat("Max distance##aim", &g_aimMaxDist, 10.f, 300.f, "%.0f m");
        ImGui::Checkbox("Ignore spectators", &g_aimIgnoreSpectators);
        ImGui::SameLine(); ImGui::TextDisabled("(aim and trigger)");

        ImGui::Separator();
        ImGui::TextDisabled("Head offset");
        ImGui::SliderFloat("Forward", &g_aimHeadFwd, -0.05f, 0.08f, "%.3f");
        ImGui::SliderFloat("Up",      &g_aimHeadUp,  -0.05f, 0.08f, "%.3f");
        ImGui::SliderFloat("Lift",    &g_aimHeadLift, -0.05f, 0.08f, "%.3f");
        ImGui::SameLine(); ImGui::TextDisabled("(no capsule fallback)");

        ImGui::Separator();
        ImGui::Text("%d in range", st.aimTargetCnt);
        ImGui::SameLine();
        if (st.aimHeld && !fire::lets((fire::Hand)st.aimHand))
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "  let go (not the main weapon)");
        else if (st.aimKillPaused)
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "  paused (kill)");
        else if (st.aimLostWaiting)
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "  waiting (behind cover)");
        else if (st.aimSuppressed)
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "  released (shot)");
        else if (st.aimHeld && st.aimInside)
            ImGui::TextColored(kAccent, "  on the body, free");
        else
            ImGui::TextColored(st.aimHeld ? kAccent
                                         : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                               st.aimHeld ? "  pulling" : "  idle");
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Trigger")) {
        ImGui::Checkbox("Enabled##trig", &g_trigEnabled);
        ImGui::SameLine();
        ImGui::TextDisabled(!g_aimEnabled                   ? "(fires on the body)"
                            : (g_aimBone == 4 || g_aimZone) ? "(fires on the aimed part)"
                                                           : "(fires at the aimed point)");
        const char* trigBtns[] = { "Right mouse held", "Always on" };
        ImGui::Combo("Activate", &g_trigButton, trigBtns, 2);

        ImGui::Separator();
        ImGui::TextDisabled("Hit test");
        const bool skelAimActive = g_aimEnabled && g_espSkeleton;
        if (skelAimActive) ImGui::BeginDisabled();
        ImGui::Checkbox("Use skeleton##trig", &g_trigSkeleton);
        ImGui::SameLine();
        ImGui::TextDisabled(skelAimActive ? "(uses the aimed bone)"
                            : g_trigSkeleton ? "(one part)" : "(whole body)");
        if (g_trigSkeleton) {
            const char* parts[] = { "Head", "Chest", "Body", "Legs", "All body" };
            ImGui::Combo("Shoot on", &g_trigSkelPart, parts, 5);
        }
        if (skelAimActive) ImGui::EndDisabled();

        // The mesh is the body as the game draws it; the tubes stand in until
        // it has been read, and for any player whose mesh did not fit.
        ImGui::Checkbox("Use the body's mesh##trig", &g_trigMesh);
        ImGui::SameLine();
        ImGui::TextDisabled(!g_trigMesh           ? "(tubes)"
                          : st.trigUsedMesh       ? "(testing the mesh)"
                          : st.bodyBuilt > 0      ? "(mesh ready)"
                          : st.bodyRefused > 0    ? "(mesh did not fit, tubes)"
                                                  : "(reading the mesh, tubes)");

        ImGui::SliderFloat("Size scale", &g_trigSizeScale, 0.0f, 3.0f, "%.2f");
        ImGui::SameLine();
        ImGui::TextDisabled(g_trigSizeScale <= 0.01f ? "(pixels only)"
                                                     : "(tubes; 1.00 = true size)");
        ImGui::SliderFloat("Forgiveness (px)", &g_trigForgiveness, 0.0f, 25.0f, "%.1f");
        ImGui::SliderFloat("Min forgiveness (px)", &g_trigMinTol, 0.0f, 8.0f, "%.1f");
        ImGui::SameLine(); ImGui::TextDisabled("(raise if far shots miss)");

        ImGui::Separator();
        ImGui::TextDisabled("Timing");
        ImGui::SliderInt("Arm delay (ms)", &g_trigActivateMs, 0, 500);
        ImGui::SliderInt("Delay (ms)",     &g_trigDelayMs,    0, 200);
        ImGui::SliderInt("Hold (ms)",      &g_trigHoldMs,     5, 120);
        ImGui::SliderInt("Cooldown (ms)",  &g_trigCooldownMs, 0, 400);

        ImGui::Separator();
        if (!g_trigEnabled)
            ImGui::TextDisabled("disabled");
        else if (st.rapidOn)
            ImGui::TextDisabled("standing down while rapid fire has the button");
        else if (!st.trigHeld)
            ImGui::TextDisabled("waiting for the activate button");
        else if (st.trigOnTarget)
            ImGui::TextColored(kAccent, "ON TARGET   forgiving %.1f px",
                               st.trigOnTargetTol);
        else if (st.trigOnTargetPx > 0.f)
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                               "no target   off by %.1f px", st.trigOnTargetPx);
        else
            ImGui::TextDisabled("no target   nothing in the way");
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Rapid fire")) {
        ImGui::Checkbox("Enabled##rapid", &g_rapidEnabled);
        ImGui::SameLine();
        ImGui::TextDisabled("(clicks the left button for as long as you hold one)");
        ImGui::TextDisabled("For a gun that fires once a click.");
        const char* rapidBtns[] = { "Left mouse held", "Right mouse held", "Middle mouse held" };
        ImGui::Combo("Fire while", &g_rapidButton, rapidBtns, 3);
        // The left button is the one being clicked, so held by the hand it has
        // no click left to give: the kernel module has to keep the hand's own
        // press from the game, and the clicks go out through a second pointer.
        if (g_rapidButton == 0) {
            const ImVec4 warn(1.0f, 0.8f, 0.3f, 1.0f);
            if (st.rapidLeft == 1)
                ImGui::TextColored(warn, "The left button needs the kernel module loaded:\n"
                                         "it has to keep your own press from the game.");
            else if (st.rapidLeft == 2)
                ImGui::TextColored(warn, "The kernel module that is loaded is an older one.\n"
                                         "Build kmod again and load the new one.");
            else if (st.rapidLeft == 3)
                ImGui::TextColored(warn, "No second pointer to click with: /dev/uinput cannot be opened.");
            else
                ImGui::TextDisabled("Your own press is kept from the game while this is on,\n"
                                    "and the clicks go out through a second pointer.");
        }
        // Kept to the main weapon, it clicks only while that is out, once
        // offsets.cfg can say what is in the hand: see fire::Hand.
        ImGui::Checkbox("Main weapon only##rapid", &g_rapidMainOnly);
        ImGui::SameLine();
        ImGui::TextDisabled(g_rapidMainOnly ? "(a gadget gets your own click)"
                                            : "(clicks for gadgets too)");
        if (g_rapidMainOnly)
            handNote(st.rapidHand, "clicks", "your own click goes through as it is");

        ImGui::Separator();
        sliderTyped("rapidrate", "Clicks a second", &g_rapidRate, 1.f, 30.f, 1.f, 30.f, "%.1f");
        // The game takes a click as a click only if each half of it outlasts
        // one of its frames, which is what this number is: see fire.hpp.
        if (st.rapidCapHz > 0.f && g_rapidRate > st.rapidCapHz + 0.05f) {
            ImGui::SameLine();
            ImGui::TextDisabled("(the game's frames allow %.1f)", st.rapidCapHz);
        }

        ImGui::Spacing();
        ImGui::TextDisabled("Random delay: each click comes this much off the rate, picked");
        ImGui::TextDisabled("anew each time between the two. Negative is earlier.");
        sliderTyped("rapidfrom", "from", &g_rapidDelayFrom, -100, 100, -1000, 1000, "%d ms");
        sliderTyped("rapidto",   "to",   &g_rapidDelayTo,   -100, 100, -1000, 1000, "%d ms");
        {
            // What the three settings come to, so a delay earlier than the
            // frames allow is seen not to be given.
            const double floorSec = st.rapidCapHz > 0.f ? 1.0 / st.rapidCapHz : 0.0;
            const fire::Gaps g = fire::gaps(g_rapidRate, g_rapidDelayFrom * 0.001,
                                            g_rapidDelayTo * 0.001, floorSec);
            ImGui::TextDisabled("clicks %.0f to %.0f ms apart, %.1f a second on the whole",
                                g.least * 1000.0, g.most * 1000.0, 1.0 / g.mean);
        }

        ImGui::Spacing();
        ImGui::Checkbox("Delay the first shot", &g_rapidStart);
        ImGui::SameLine();
        ImGui::TextDisabled("(hold the button, and it fires after the wait)");
        if (g_rapidStart)
            sliderTyped("rapidstart", "the same every time", &g_rapidStartMs, 0, 1000, 0, 5000, "%d ms");

        // The aim lets go for the kick of each shot and is back in time for the
        // next: see fire::Rest. It goes by rapid fire's shots, not by which
        // button the aim itself is on.
        ImGui::Spacing();
        ImGui::Checkbox("Pause the aim between shots", &g_rapidAimRest);
        ImGui::SameLine();
        ImGui::TextDisabled("(whatever button the aim is on)");
        if (g_rapidAimRest) {
            ImGui::TextDisabled("It lets go this long after each shot, picked anew between the two.\n"
                                "Negative is before the shot.");
            sliderTyped("restfrom", "from", &g_rapidRestOffFrom, -100, 100, -1000, 1000, "%d ms");
            sliderTyped("restto",   "to",   &g_rapidRestOffTo,   -100, 100, -1000, 1000, "%d ms");
            sliderTyped("restlead", "and is back this long before the next shot",
                        &g_rapidRestLeadMs, 0, 300, 0, 1000, "%d ms");
            ImGui::TextDisabled("That moved by a pick of its own between these two. Negative is earlier.");
            sliderTyped("leadfrom", "from", &g_rapidRestLeadFrom, -100, 100, -1000, 1000, "%d ms");
            sliderTyped("leadto",   "to",   &g_rapidRestLeadTo,   -100, 100, -1000, 1000, "%d ms");
            // What is left of the gap between shots once both ends are taken
            // off it, so a rate too fast for any rest at all shows as one.
            const double floorSec = st.rapidCapHz > 0.f ? 1.0 / st.rapidCapHz : 0.0;
            const double gap = fire::gaps(g_rapidRate, g_rapidDelayFrom * 0.001,
                                          g_rapidDelayTo * 0.001, floorSec).mean * 1000.0;
            const double rests = gap - g_rapidRestLeadMs
                               + 0.5 * (g_rapidRestLeadFrom + g_rapidRestLeadTo)
                               - 0.5 * (g_rapidRestOffFrom + g_rapidRestOffTo);
            if (rests > 0.5)
                ImGui::TextDisabled("the aim rests about %.0f ms of the %.0f between shots",
                                    std::min(rests, gap), gap);
            else
                ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                                   "at this rate there are %.0f ms between shots: no time to rest", gap);
        }

        ImGui::Separator();
        if (!g_rapidEnabled)
            ImGui::TextDisabled("disabled");
        else if (!st.vmouseReady)
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "no mouse to click with");
        else if (st.rapidOn == 2)
            ImGui::TextColored(kAccent, "FIRING   %.1f a second", st.rapidHz);
        else if (st.rapidOn == 1)
            ImGui::TextDisabled("held   the first click is on its way");
        else
            ImGui::TextDisabled(g_rapidButton == 0 && st.rapidLeft ? "cannot use the left button, see above"
                                : g_rapidButton == 0 ? "waiting for the left mouse button"
                                : g_rapidButton == 2 ? "waiting for the middle mouse button"
                                                     : "waiting for the right mouse button");
        if (g_rapidEnabled && g_trigEnabled)
            ImGui::TextDisabled("The triggerbot waits while this fires.");
        ImGui::TextDisabled("Each hold goes to rapid.log beside settings.cfg. PAGE DOWN in the game marks "
                            "a shot that should not have come.");
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Visibility")) {
        if (!st.visHave) {
            if (st.haveLastRenderTime)
                ImGui::TextColored(ImVec4(1.f, 0.8f, 0.3f, 1.f),
                                   "no render times; showing everyone");
            else
                ImGui::TextDisabled("Mesh_LastRenderTime is 0 in offsets.cfg");
            ImGui::Separator();
            ImGui::BeginDisabled();
        }
        ImGui::Checkbox("Aim: visible only",     &g_aimVisibleOnly);
        ImGui::Checkbox("Trigger: visible only", &g_trigVisibleOnly);
        ImGui::Spacing();
        ImGui::Combo("ESP style", &g_visStyle, "off\0X out hidden\0hide hidden\0");
        if (g_visStyle == 1) {
            ImGui::SliderInt("Hidden fade", &g_visDimAlpha, 0, 255);
            ImGui::SameLine(); ImGui::TextDisabled("(x opacity)");
            ImGui::SliderFloat("X width", &g_visXThick, 1.f, 8.f, "%.1f px");
        }
        ImGui::SliderFloat("Tolerance (s)", &g_visTolerance, 0.01f, 0.40f, "%.3f");
        ImGui::SameLine(); ImGui::TextDisabled("(lower drops cover faster)");
        // The verdict goes by frames: a stamp counts while it belongs to the
        // newest frame drawn or the one before it, since a read can land while
        // the renderer is part way through stamping one. The slider can only
        // add to that, and showing the number in use says when it does not.
        if (st.visFrameMs > 0.f) {
            if (st.visTolMs > g_visTolerance * 1000.f + 0.5f)
                ImGui::TextDisabled("frame %.1f ms, so it waits %.0f ms",
                                    st.visFrameMs, st.visTolMs);
            else
                ImGui::TextDisabled("frame %.1f ms, waiting %.0f ms",
                                    st.visFrameMs, st.visTolMs);
        }
        ImGui::TextDisabled(st.visWorldClock ? "frames counted by the game's own clock: a stall hides nobody"
                                             : "frames counted by the wall clock, with two frames of slack");
        // Line of sight through the engine's PhysX query scene: the shapes the
        // game itself traces against, so what stops a ray is what stops the game's.
        ImGui::Checkbox("Check the line of sight through the engine's PhysX scene", &g_visPhysX);
        if (!st.visPhysXReady)
            ImGui::TextDisabled("offsets.cfg cannot reach the PhysX query scene yet, so the stamp decides alone");
        else if (!g_visPhysX)
            ImGui::TextDisabled("off: the stamp decides alone");
        else
            ImGui::TextDisabled("overriding the stamp on %d player%s this pass",
                                (int)st.visPhysXHits, st.visPhysXHits == 1 ? "" : "s");
        // Which of the engine's two stamps is being read: the one for being
        // drawn at all, or the one for being drawn on your screen.
        if (st.visFieldSure)
            ImGui::TextDisabled(st.visFieldOff == 0
                                ? "reading the only stamp this build keeps"
                                : "reading the on-screen stamp, %+d from the derived one",
                                (int)st.visFieldOff);
        else
            ImGui::TextDisabled("watching the stamps to see which is on-screen only");
        // Behind you nothing can be on your screen, so players there that keep
        // reading drawn are being drawn for something else, and near you their
        // stamp cannot tell a wall from a clear view.
        if (st.visBehindNear >= 50)
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                               "Players behind you within 50 m read drawn %d%% of the time: the game draws "
                               "them for more than your view (ray-traced lighting does this to everything "
                               "moving within 50 m), so near you a stamp cannot see walls.",
                               (int)st.visBehindNear);
        if (!st.visHave) ImGui::EndDisabled();
        else {
            ImGui::Separator();
            ImGui::Text("%d visible", st.visVisibleCnt);
            ImGui::SameLine();
            ImGui::TextDisabled("/ %d hidden", st.visHiddenCnt);
        }
        ImGui::TextDisabled("What it sees goes to vis.log beside settings.cfg. PAGE DOWN in the game marks "
                            "a moment that looked wrong.");
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Sonar")) {
        ImGui::Checkbox("Enabled##sonar", &g_sonarEnabled);
        ImGui::SameLine();
        ImGui::TextDisabled("(its own window, put it anywhere)");
        if (!g_sonarEnabled) ImGui::BeginDisabled();

        ImGui::SliderFloat("Range", &g_sonarRange, 10.f, 250.f, "%.0f m");
        ImGui::SameLine();
        ImGui::TextDisabled("(centre to rim)");
        ImGui::SliderInt("Opacity##sonar", &g_sonarAlpha, 30, 255);

        ImGui::Separator();
        ImGui::Checkbox("Class letters", &g_sonarLetters);
        ImGui::SameLine();
        ImGui::TextDisabled(g_sonarLetters ? "(L / M / H)" : "(plain dots)");
        ImGui::Checkbox("Range rings", &g_sonarRings);

        ImGui::Separator();
        ImGui::Checkbox("Lock in place", &g_sonarLock);
        ImGui::SameLine();
        ImGui::TextDisabled(g_sonarLock ? "(mouse ignored)"
                                        : "(drag to move, corner to resize)");
        ImGui::TextDisabled("%.0f,%.0f  %.0fx%.0f",
                            g_sonarX, g_sonarY, g_sonarW, g_sonarH);

        ImGui::Separator();
        ImGui::TextDisabled("It turns with you: up is where you are facing.");
        ImGui::TextDisabled("Squad colours match the ESP. Squadmates are not shown.");
        if (!g_sonarEnabled) ImGui::EndDisabled();
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Status")) {
        ImGui::Text("Entities  %d", st.entityCount);
        ImGui::SameLine();
        ImGui::TextDisabled("   %d FPS", st.fps);
        ImGui::Separator();
        ImGui::TextDisabled("Memory");
        if (st.usingKmod) {
            ImGui::TextColored(kAccent,
                               "kernel module   %llu reads",
                               (unsigned long long)st.kmodOk);
            if (st.kmodFellBack)
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                                   "fell back to process_vm_readv: %llu",
                                   (unsigned long long)st.kmodFellBack);
            else
                ImGui::TextDisabled("no fallbacks");
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                               "process_vm_readv (module not loaded)");
        }
        ImGui::Spacing();
        ImGui::TextDisabled("Mouse");
        if (st.vmouseKernel)
            ImGui::TextColored(kAccent,
                               "kernel injection, real pointer");
        else if (st.vmouseReady)
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                               "uinput device (enumerable)");
        else
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "unavailable");
        ImGui::Separator();
        ImGui::SliderInt("Menu opacity", &g_menuAlpha, 40, 255);
        ImGui::Separator();
        ImGui::TextDisabled("INSERT menu   HOME aim   End quit");
        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
    }

    // Footer
    ImGui::Separator();
    ImGui::TextDisabled("by Ymsniper   GPLv2, no warranty");

    ImGui::End();
}


static volatile sig_atomic_t g_menuQuit = 0;
static void menuSignal(int) { g_menuQuit = 1; }

int menuMain(SharedState* sh) {
    // Follow the overlay out: without this a crash upstairs leaves the menu
    // behind as an orphan window.
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    // Handlers inherited across fork() set a flag this loop never reads, so
    // SIGTERM would go unanswered and the overlay would wait forever on exit.
    // Take them over: leave the loop, publish, and go.
    signal(SIGINT,  menuSignal);
    signal(SIGTERM, menuSignal);

    SettingsMirror settings;
    settings.gen = sh->settingsGen.load();
    sharedReadFields(sh);
    mirrorCapture(settings);

    const int w = (int)(g_menuW > 200.f ? g_menuW : 380.f);
    const int h = (int)(g_menuH > 200.f ? g_menuH : 460.f);

    SetTraceLogLevel(LOG_WARNING);
    // An ordinary window: managed, resizable, focusable. Topmost so it is not
    // lost behind the game when it is called up. ALWAYS_RUN matters: while the
    // menu is hidden its window is unmapped, which GLFW reports as minimized,
    // and without it WindowShouldClose blocks in glfwWaitEvents -- the loop
    // would stall and never see the key that is supposed to bring it back.
    // HIDDEN so that starting the tool never activates anything: the window is
    // mapped for the first time when INSERT asks for it.
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_TOPMOST |
                   FLAG_WINDOW_ALWAYS_RUN | FLAG_WINDOW_HIDDEN |
                   FLAG_WINDOW_TRANSPARENT);
    InitWindow(w, h, "Umbra");
    if (!IsWindowReady()) { printf("[menu] could not create the menu window\n"); return 1; }
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlImGuiSetup(true);
    applyTheme();
    // Same separate factors as the overlay: raylib's default alpha blend uses
    // the source alpha on the alpha channel too, which would make the panel
    // fade out faster than the opacity asked for.
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA,
                              RL_ONE, RL_ONE_MINUS_SRC_ALPHA,
                              RL_FUNC_ADD, RL_FUNC_ADD);

    if (!ovl::init()) { printf("[menu] no X display; menu unavailable\n"); return 1; }
    ovl::adoptSelf("Umbra");

    // Never mapped yet, so nothing has been activated. It stays that way until
    // INSERT asks for it.
    bool visible = false;

    printf("[menu] ready - INSERT opens the settings window\n");
    fflush(stdout);

    bool prevInsert = false;
    while (!g_menuQuit) {
        if (getppid() == 1) break;             // the overlay is gone

        // The window's close button hides the menu rather than ending the
        // tool; End and Ctrl-C are how the tool is quit.
        if (WindowShouldClose() && visible) {
            visible = false;
            ovl::setVisible(false, false);
            // The overlay holds the aim, the trigger and rapid fire back for
            // as long as this says the menu is up.
            sh->menuVisible.store(0);
            ovl::focusGame(sh->gamePid);
        }

        const bool nowInsert = ovl::keyDown(ovl::KeyInsert);
        if (nowInsert && !prevInsert) {
            visible = !visible;
            ovl::setVisible(visible, true);
            sh->menuVisible.store(visible ? 1 : 0);
            printf("[menu] %s\n", visible ? "shown" : "hidden");
            fflush(stdout);
            // Hiding an ordinary window hands activation back the way closing
            // any window does, which is what makes the game re-grab the cursor.
            if (!visible) ovl::focusGame(sh->gamePid);
        }
        prevInsert = nowInsert;

        // Synced even while hidden, so a change made elsewhere is never missed.
        sharedSync(sh, settings);

        if (!visible) {
            // Nothing to draw, and no window to draw into. Idle cheaply.
            WaitTime(0.03);
            continue;
        }

        Status st = sh->status;

        BeginDrawing();
        ClearBackground(BLANK);
        BeginBlendMode(BLEND_CUSTOM_SEPARATE);
            rlImGuiBegin();
            drawSettingsPanel(st);
            rlImGuiEnd();
        EndBlendMode();
        EndDrawing();

        g_menuW = (float)GetScreenWidth();
        g_menuH = (float)GetScreenHeight();
    }

    // Publish before leaving, so an edit made in the last frame is not lost.
    sharedSync(sh, settings);
    ovl::setVisible(false, false);
    ovl::focusGame(sh->gamePid);
    ovl::shutdown();
    rlImGuiShutdown();
    CloseWindow();
    return 0;
}
