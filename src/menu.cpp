// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// The settings menu, drawn on the overlay by egui: this says which controls
// there are and what they are bound to, overlay/src/menu.rs draws them.
#include "shared.hpp"
#include "fire.hpp"
#include "hud.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <type_traits>

// See overlay/src/menu.rs. Everything is drawn during the call, and nothing
// passed in is kept.
extern "C" {
void menu_window(hud::Canvas*, int alpha, float* width, float* height, void (*draw)(void*), void* data);
void menu_scroll(hud::Canvas*, void (*draw)(void*), void* data);
int  menu_tabs(hud::Canvas*, const char* const* names, int count);
void menu_same_line(hud::Canvas*);
void menu_spacing(hud::Canvas*);
void menu_separator(hud::Canvas*);
void menu_begin_disabled(hud::Canvas*, bool disabled);
void menu_end_disabled(hud::Canvas*);
void menu_text(hud::Canvas*, const char* text, Color color);
bool menu_checkbox(hud::Canvas*, const char* label, bool* value);
bool menu_combo(hud::Canvas*, const char* label, int* value, const char* const* items, int count);
bool menu_slider(hud::Canvas*, const char* label, double* value, double lo, double hi,
                 double typedLo, double typedHi, int typedDecimals, const char* fmt, float width);
bool menu_number(hud::Canvas*, const char* label, double* value, double speed,
                 double lo, double hi, const char* fmt, float width);
}

namespace {

// One accent, #7cffa8 on near black, shared with the banner run.sh prints, so
// the launcher and the menu read as one tool.
constexpr Color kAccent { 124, 255, 168, 255 };
constexpr Color kText   { 207, 232, 220, 255 };
constexpr Color kDim    { 111, 128, 121, 255 };
constexpr Color kIdle   { 153, 153, 153, 255 };
constexpr Color kWarn   { 255, 204,  77, 255 };
constexpr Color kBad    { 255, 102, 102, 255 };

// The calls below put one item on a line of its own, unless sameLine() comes
// before it. A label's "##..." tells it from another of the same name and is
// not shown.
namespace ui {

hud::Canvas* canvas() { return hud::frame.canvas; }

template<class Draw>
void window(int alpha, float& w, float& h, Draw draw) {
    menu_window(canvas(), alpha, &w, &h, [](void* d) noexcept { (*static_cast<Draw*>(d))(); }, &draw);
}

template<class Draw>
void scroll(Draw draw) {
    menu_scroll(canvas(), [](void* d) noexcept { (*static_cast<Draw*>(d))(); }, &draw);
}

void sameLine()               { menu_same_line(canvas()); }
void spacing()                { menu_spacing(canvas()); }
void separator()              { menu_separator(canvas()); }
void beginDisabled(bool off = true) { menu_begin_disabled(canvas(), off); }
void endDisabled()            { menu_end_disabled(canvas()); }

void textV(Color color, const char* fmt, va_list args) {
    char line[512];
    vsnprintf(line, sizeof line, fmt, args);
    menu_text(canvas(), line, color);
}

[[gnu::format(printf, 1, 2)]] void text(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    textV(kText, fmt, args);
    va_end(args);
}

[[gnu::format(printf, 1, 2)]] void note(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    textV(kDim, fmt, args);
    va_end(args);
}

[[gnu::format(printf, 2, 3)]] void colored(Color color, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    textV(color, fmt, args);
    va_end(args);
}

bool checkbox(const char* label, bool* v) { return menu_checkbox(canvas(), label, v); }

template<int N>
bool combo(const char* label, int* v, const char* const (&items)[N]) {
    return menu_combo(canvas(), label, v, items, N);
}

template<class T>
T narrow(double v) {
    if constexpr (std::is_integral_v<T>) return (T)std::lround(v);
    else                                return (T)v;
}

// `fmt` holds one number at most; one with none is shown instead of the value.
template<class T>
void sliderTyped(const char* label, T* v, T lo, T hi, T typedLo, T typedHi, const char* fmt) {
    double d = *v;
    if (menu_slider(canvas(), label, &d, lo, hi, typedLo, typedHi,
                    std::is_integral_v<T> ? 0 : 2, fmt, 0.f))
        *v = narrow<T>(d);
    *v = std::clamp(*v, typedLo, typedHi);
}

template<class T>
void slider(const char* label, T* v, T lo, T hi,
            const char* fmt = std::is_integral_v<T> ? "%d" : "%.3f", float width = 0.f) {
    double d = *v;
    if (menu_slider(canvas(), label, &d, lo, hi, lo, hi, 0, fmt, width)) *v = narrow<T>(d);
}

template<class T>
void number(const char* label, T* v, T lo, T hi, const char* fmt, float width = 0.f) {
    double d = *v;
    if (menu_number(canvas(), label, &d, 1.0, lo, hi, fmt, width)) *v = narrow<T>(d);
}

} // namespace ui

// What a feature kept to the main weapon does about what is in the hand, as
// the overlay last looked (fire::Hand): `does` with the weapon out, `instead`
// with anything else in the hand or nothing read.
static void handNote(uint8_t hand, const char* does, const char* instead) {
    switch (hand) {
    case fire::kHandMain:
        ui::note("The main weapon is out, so it %s.", does);
        break;
    case fire::kHandOther:
        ui::note("Something else is in the hand,\nso %s.", instead);
        break;
    case fire::kHandUnread:
        ui::note("What is in the hand cannot be read,\nso %s.", instead);
        break;
    default:
        ui::note("offsets.cfg cannot say what is in the hand yet,\n"
                 "so this changes nothing.");
        break;
    }
}

} // namespace

void drawSettingsPanel(const Status& st) {
    if (!hud::frame.canvas) return;

    float w = g_menuW > 200.f ? g_menuW : 380.f;
    float h = g_menuH > 200.f ? g_menuH : 460.f;
    ui::window(g_menuAlpha, w, h, [&] {
    // Header: name, and the two facts worth seeing without opening a tab.
    ui::colored(kAccent, "UMBRA");
    ui::sameLine();
    ui::note("| %d entities", st.entityCount);
    if (g_aimEnabled) {
        const bool notMain = st.aimHeld && !fire::lets((fire::Hand)st.aimHand);
        ui::sameLine();
        ui::colored(notMain || st.aimSuppressed || st.aimKillPaused || st.aimLostWaiting
                    ? kWarn
                    : st.aimHeld       ? kAccent
                    : kIdle,
                    notMain          ? "| aim let go (not the main weapon)"
                    : st.aimKillPaused ? "| aim paused (kill)"
                    : st.aimLostWaiting ? "| aim waiting (behind cover)"
                    : st.aimSuppressed ? "| aim released"
                    : st.aimHeld     ? "| AIM" : "| aim");
    }
    if (g_trigEnabled) {
        ui::sameLine();
        ui::colored(st.trigOnTarget ? kAccent
                    : kIdle,
                    st.trigOnTarget ? "| TRIG" : "| trig");
    }
    if (g_rapidEnabled) {
        ui::sameLine();
        ui::colored(st.rapidOn == 2 ? kAccent
                    : kIdle,
                    st.rapidOn == 2 ? "| RAPID" : "| rapid");
    }
    ui::separator();

    static const char* const kTabs[] = { "ESP", "Off-screen", "Aim", "Trigger",
                                         "Rapid fire", "Visibility", "Sonar", "Status" };
    enum { kEsp, kOffscreen, kAim, kTrigger, kRapid, kVisibility, kSonar, kStatus };
    const int tab = menu_tabs(ui::canvas(), kTabs, 8);
    ui::scroll([&] {

    if (tab == kEsp) {
        ui::checkbox("Boxes",       &g_espBoxes);
        ui::checkbox("Skeleton",    &g_espSkeleton);
        // A player turned into a prop gets a circle on the prop's own box; the
        // X stays for behind cover.
        ui::checkbox("Props as players (skeleton, no circle)", &g_espPropSkeleton);
        ui::checkbox("Outline",     &g_espOutline);
        if (g_espOutline) {
            ui::sameLine();
            // What the outline is drawn from: the mesh where it was read, the
            // tubes on the bones where it was not.
            if (st.bodyShown > 0 || st.outlineTubes > 0)
                ui::note("(%d from the mesh, %d from the bones)",
                         st.bodyShown, st.outlineTubes);
            else if (st.bodyRefused > 0 && st.bodyBuilt == 0)
                ui::note("(mesh not in memory, the bones stand in)");
            else
                ui::note("(nobody to outline)");
            ui::slider("Outline width", &g_espOutlineWidth, 1.0f, 6.0f, "%.1f px");
            ui::slider("Outline fill", &g_espOutlineFill, 0, 160);
        }
        ui::checkbox("Snaplines",   &g_espSnaplines);
        if (g_espSnaplines) {
            ui::sameLine();
            ui::checkbox("from crosshair", &g_espSnapCenter);
        }
        ui::checkbox("Health",      &g_espHealth);
        ui::checkbox("Names",       &g_espName);
        ui::checkbox("Distance",    &g_espDistance);
        ui::checkbox("Team colors", &g_espTeamColor);
        ui::spacing();
        ui::checkbox("Show squadmates", &g_espTeammates);
        ui::checkbox("Show self",       &g_espSelf);
        ui::checkbox("Show spectators", &g_espSpectators);
        ui::sameLine(); ui::note("(0 health, the game never draws them)");
        ui::spacing();
        ui::separator();
        ui::slider("Opacity",       &g_espAlpha, 30, 255);
        ui::slider("Line width",  &g_espThickness, 1.f, 6.f, "%.1f px");
        ui::slider("Text size",   &g_espTextSize, 8.f, 28.f, "%.0f px");
        ui::slider("Max distance", &g_maxEspDist, 50.f, 1000.f, "%.0f m");
        ui::slider("Box headroom", &g_boxHeadroom, 0.f, 0.20f, "%.3f");
        ui::sameLine(); ui::note("(no skeleton only)");
        ui::slider("Min box height", &g_boxMinPx, 0.f, 60.f, "%.0f px");
        ui::sameLine();
        ui::note(g_boxMinPx <= 0.f ? "(off: true scaling)"
                                              : "(far targets stop shrinking)");
        ui::spacing();
        ui::slider("FOV scale", &g_fovScale, 0.70f, 1.60f, "%.3f");
        ui::note("game FOV %.1f -> drawn at %.1f",
                            st.camFov, st.camFov * g_fovScale);
    }

    if (tab == kOffscreen) {
        ui::checkbox("Enabled##oof", &g_oofEnabled);
        ui::sameLine();
        ui::note("(pins toward players off the screen)");
        if (!g_oofEnabled) ui::beginDisabled();

        // At the top the pins leave the ring for the window's own edge.
        ui::slider("Ring radius", &g_oofRadius, 60.f, kOofRadiusEdge,
                   g_oofRadius >= kOofRadiusEdge ? "window edge" : "%.0f px");
        ui::sameLine();
        ui::note(g_oofRadius >= kOofRadiusEdge ? "(along the border)"
                 : "(max = window edge)");
        ui::slider("Pin size", &g_oofSize, 8.f, 40.f, "%.0f px");
        ui::slider("Max distance##oof", &g_oofMaxDist, 10.f, 300.f, "%.0f m");
        // The reader stops listing players at the ESP's own max distance, so
        // nothing past it can get a pin either.
        if (g_oofMaxDist > g_maxEspDist) {
            ui::sameLine();
            ui::note("(ESP stops at %.0f m)", g_maxEspDist);
        }
        ui::checkbox("Smaller when far", &g_oofScaleDist);
        ui::slider("Opacity##oof", &g_oofAlpha, 10, 255);
        ui::sameLine(); ui::note("(all of it, flicker included)");
        ui::slider("Far opacity", &g_oofFarAlpha, 0, 255);
        ui::sameLine();
        ui::note("(%d%% of Opacity at max distance)", g_oofFarAlpha * 100 / 255);

        ui::separator();
        ui::note("On each pin");
        ui::checkbox("Class letter", &g_oofLetters);
        ui::sameLine(); ui::note("(L / M / H)");
        ui::checkbox("Distance behind it", &g_oofDistance);
        ui::checkbox("Height marker", &g_oofHeight);
        ui::sameLine(); ui::note("(above / below you)");
        if (g_oofHeight)
            ui::slider("Counts from", &g_oofHeightM, 1.f, 20.f, "%.1f m");
        ui::checkbox("Health band", &g_oofHealth);
        ui::checkbox("Show squadmates##oof", &g_oofTeammates);

        ui::separator();
        ui::note("Close-range warning");
        ui::checkbox("Neon flicker", &g_oofFlash);
        if (g_oofFlash) {
            ui::slider("Starts at", &g_oofFlashDist, 3.f, 100.f, "%.0f m");
            ui::slider("Slowest", &g_oofFlashMinHz, 0.5f, 10.f, "%.1f /s");
            ui::slider("Fastest", &g_oofFlashMaxHz, 1.f, 20.f, "%.1f /s");
            if (g_oofFlashMaxHz < g_oofFlashMinHz) g_oofFlashMaxHz = g_oofFlashMinHz;
            ui::note("Speeds up steadily as they close in.");
        }
        if (!g_oofEnabled) ui::endDisabled();
    }

    if (tab == kAim) {
        ui::checkbox("Enabled##aim", &g_aimEnabled);
        ui::sameLine();
        if (st.vmouseReady)
            ui::note("HOME toggles");
        else
            ui::colored(kBad, "no mouse backend");

        const char* btns[] = { "Right mouse (ADS)", "Left mouse", "Either" };
        ui::combo("Hold", &g_aimButton, btns);
        ui::checkbox("Main weapon only##aim", &g_aimMainOnly);
        ui::sameLine();
        ui::note(g_aimMainOnly ? "(lets go while anything else is out)"
                                          : "(pulls with gadgets out too)");
        if (g_aimMainOnly)
            handNote(st.aimHand, "pulls", "it lets go");
        const char* bones[] = { "Head", "Chest", "Body", "Legs", "Whole body" };
        ui::combo("Target bone", &g_aimBone, bones);
        if (g_aimBone == 4) {
            ui::checkbox("Include legs", &g_aimLegs);
            if (!g_aimLegs) {
                ui::sameLine();
                ui::note("(head, body and arms; the trigger too)");
            }
        } else {
            ui::checkbox("Whole part, not a point", &g_aimZone);
        }
        if (g_aimBone == 4 || g_aimZone) {
            ui::note("Free while on it; pulled back in the shortest way once off.");
            ui::slider("Pull in", &g_aimZoneDepth, 0.f, 0.9f, "%.2f");
            ui::sameLine();
            ui::note("(of the way to the middle)");
            // One body for both: where the aim lets go is where the trigger fires.
            ui::slider("Body size##aim", &g_trigSizeScale, 0.0f, 3.0f, "%.2f");
            ui::sameLine();
            ui::note(g_trigSizeScale <= 0.05f ? "(trigger on pixels; true size)"
                     : "(the trigger's too)");
        }

        ui::separator();
        ui::note("Motion");
        const char* smoothing[] = { "divisor", "inertia (EMA)" };
        ui::combo("Smoothing", &g_aimSmoothMode, smoothing);
        ui::slider("Smoothness", &g_aimSmooth, 1.f, 20.f, "%.1f");
        if (g_aimSmoothMode == 1)
            ui::slider("Inertia", &g_aimInertia, 0.f, 1.f, "%.2f");
        ui::checkbox("Predict moving targets", &g_aimPredict);
        if (g_aimPredict) {
            ui::slider("Lead (ms)", &g_aimLeadMs, 0.f, 120.f, "%.0f");
            // Only a shot that takes time to arrive needs leading by its flight,
            // and one that drops on the way is led as if it flew straight.
            ui::slider("Shot speed (m/s)", &g_aimShotSpeed, 0.f, 1000.f, "%.0f");
            ui::sameLine();
            ui::note(g_aimShotSpeed <= 0.f ? "(arrives at once)" : "(led by its flight too)");
        }
        // The curve shapes the path whatever button drives the aim, so it is
        // not tied to the quick-scope button condition below.
        ui::checkbox("Curved pull", &g_aimCurve);
        ui::sameLine();
        ui::note("(arc instead of a straight line)");
        if (g_aimCurve) {
            ui::slider("Bow: sideways -> up/down", &g_aimCurveX, 0.5f, 20.f, "%.2f");
            ui::sameLine(); ui::note("(lower = wider)");
            ui::slider("Bow: up/down -> sideways", &g_aimCurveY, 0.5f, 20.f, "%.2f");
            ui::sameLine(); ui::note("(lower = wider)");
            ui::beginDisabled(g_aimCurveRandom);
            ui::checkbox("Arc above", &g_aimCurveAbove);
            ui::sameLine(); ui::note(g_aimCurveAbove ? "" : "(below)");
            ui::endDisabled();
            ui::checkbox("Either side, at random", &g_aimCurveRandom);
            ui::sameLine(); ui::note("(picked as each pull starts)");
            ui::slider("Curve jitter (%)", &g_aimCurveJitter, 0.f, 25.f, "%.1f");
        }
        // See hand.hpp: both ride on the pull, whichever smoothing drives it.
        ui::checkbox("Hand noise", &g_aimNoise);
        ui::sameLine();
        ui::note("(wander, shake, push noise)");
        if (g_aimNoise)
            ui::slider("Amount##noise", &g_aimNoiseAmt, 0.f, 4.f, "%.2f");
        ui::checkbox("Land short, then correct", &g_aimReach);
        ui::sameLine();
        ui::note("(or past, on a new target)");

        // Quick scope only means something when the aim is on a different
        // button from the shot. On "Left mouse" or "Either" the trigger IS the
        // aim button, so firing would release and re-arm in the same instant
        // and do nothing at all.
        const bool qsUsable = (g_aimButton == 0);
        if (!qsUsable) ui::beginDisabled();
        ui::checkbox("Quick scope", &g_aimQuickScope);
        ui::sameLine();
        ui::note(qsUsable ? "(let go the moment you fire)"
                 : "(needs Hold = right mouse)");
        if (g_aimQuickScope && qsUsable) {
            ui::slider("Re-arm (ms)", &g_aimQuickRestoreMs, 0, 1500);
            ui::sameLine();
            ui::note(g_aimQuickRestoreMs == 0 ? "(next ADS press)" : "");
        }
        if (!qsUsable) ui::endDisabled();

        ui::checkbox("Pause after a kill", &g_aimKillPause);
        ui::sameLine();
        ui::note("(no snapping to the next target)");
        if (g_aimKillPause) {
            ui::slider("Re-arm (ms)##kill", &g_aimKillRestoreMs, 0, 1500);
            ui::sameLine();
            ui::note(g_aimKillRestoreMs == 0 ? "(next press)" : "");
        }

        // Only aiming at visible players does the aim leave someone for going
        // behind cover, so only then is there anything to wait for.
        ui::checkbox("Wait when the target goes behind cover", &g_aimLostWait);
        ui::sameLine();
        ui::note(g_aimVisibleOnly ? "(before the next target)" : "(needs Aim: visible only)");
        if (g_aimLostWait)
            ui::slider("Wait (ms)##lost", &g_aimLostWaitMs, 0, 1500);

        ui::separator();
        ui::note("Target choice");
        ui::slider("Near me <-> crosshair", &g_aimTargetBias, 0.f, 1.f, "%.2f");
        ui::slider("Prefer low health", &g_aimWeakBias, 0.f, 1.f, "%.2f");
        ui::checkbox("Sticky target", &g_aimSticky);
        if (g_aimSticky)
            ui::slider("Stickiness", &g_aimStickiness, 1.0f, 3.0f, "%.2f");
        ui::slider("FOV (px)",     &g_aimFovPx, 20.f, 600.f, "%.0f");
        ui::checkbox("Show FOV circle", &g_aimShowFov);
        ui::checkbox("Scale FOV by distance", &g_aimDistFov);
        ui::slider("Max distance##aim", &g_aimMaxDist, 10.f, 300.f, "%.0f m");
        ui::checkbox("Ignore spectators", &g_aimIgnoreSpectators);
        ui::sameLine(); ui::note("(aim and trigger)");

        ui::separator();
        ui::note("Head offset");
        ui::slider("Forward", &g_aimHeadFwd, -0.05f, 0.08f, "%.3f");
        ui::slider("Up",      &g_aimHeadUp,  -0.05f, 0.08f, "%.3f");
        ui::slider("Lift",    &g_aimHeadLift, -0.05f, 0.08f, "%.3f");
        ui::sameLine(); ui::note("(no capsule fallback)");

        ui::separator();
        ui::text("%d in range", st.aimTargetCnt);
        ui::sameLine();
        if (st.aimHeld && !fire::lets((fire::Hand)st.aimHand))
            ui::colored(kWarn, "  let go (not the main weapon)");
        else if (st.aimKillPaused)
            ui::colored(kWarn, "  paused (kill)");
        else if (st.aimLostWaiting)
            ui::colored(kWarn, "  waiting (behind cover)");
        else if (st.aimSuppressed)
            ui::colored(kWarn, "  released (shot)");
        else if (st.aimHeld && st.aimInside)
            ui::colored(kAccent, "  on the body, free");
        else
            ui::colored(st.aimHeld ? kAccent
                        : kIdle,
                        st.aimHeld ? "  pulling" : "  idle");
    }

    if (tab == kTrigger) {
        ui::checkbox("Enabled##trig", &g_trigEnabled);
        ui::sameLine();
        ui::note(!g_aimEnabled                   ? "(fires on the body)"
                 : (g_aimBone == 4 || g_aimZone) ? "(fires on the aimed part)"
                                                : "(fires at the aimed point)");
        const char* trigBtns[] = { "Right mouse held", "Always on" };
        ui::combo("Activate", &g_trigButton, trigBtns);

        ui::separator();
        ui::note("Hit test");
        const bool skelAimActive = g_aimEnabled && g_espSkeleton;
        if (skelAimActive) ui::beginDisabled();
        ui::checkbox("Use skeleton##trig", &g_trigSkeleton);
        ui::sameLine();
        ui::note(skelAimActive ? "(uses the aimed bone)"
                 : g_trigSkeleton ? "(one part)" : "(whole body)");
        if (g_trigSkeleton) {
            const char* parts[] = { "Head", "Chest", "Body", "Legs", "All body" };
            ui::combo("Shoot on", &g_trigSkelPart, parts);
        }
        if (skelAimActive) ui::endDisabled();

        // The mesh is the body as the game draws it; the tubes stand in until
        // it has been read, and for any player whose mesh did not fit.
        ui::checkbox("Use the body's mesh##trig", &g_trigMesh);
        ui::sameLine();
        ui::note(!g_trigMesh           ? "(tubes)"
                 : st.trigUsedMesh       ? "(testing the mesh)"
                 : st.bodyBuilt > 0      ? "(mesh ready)"
                 : st.bodyRefused > 0    ? "(mesh did not fit, tubes)"
                                         : "(reading the mesh, tubes)");

        ui::slider("Size scale", &g_trigSizeScale, 0.0f, 3.0f, "%.2f");
        ui::sameLine();
        ui::note(g_trigSizeScale <= 0.01f ? "(pixels only)"
                 : "(tubes; 1.00 = true size)");
        ui::slider("Forgiveness (px)", &g_trigForgiveness, 0.0f, 25.0f, "%.1f");
        ui::slider("Min forgiveness (px)", &g_trigMinTol, 0.0f, 8.0f, "%.1f");
        ui::sameLine(); ui::note("(raise if far shots miss)");

        ui::separator();
        ui::note("Timing");
        ui::slider("Arm delay (ms)", &g_trigActivateMs, 0, 500);
        ui::slider("Delay (ms)",     &g_trigDelayMs,    0, 200);
        ui::slider("Hold (ms)",      &g_trigHoldMs,     5, 120);
        ui::slider("Cooldown (ms)",  &g_trigCooldownMs, 0, 400);

        ui::separator();
        if (!g_trigEnabled)
            ui::note("disabled");
        else if (st.rapidOn)
            ui::note("standing down while rapid fire has the button");
        else if (!st.trigHeld)
            ui::note("waiting for the activate button");
        else if (st.trigOnTarget)
            ui::colored(kAccent, "ON TARGET   forgiving %.1f px",
                        st.trigOnTargetTol);
        else if (st.trigOnTargetPx > 0.f)
            ui::colored(kWarn,
                        "no target   off by %.1f px", st.trigOnTargetPx);
        else
            ui::note("no target   nothing in the way");
    }

    if (tab == kRapid) {
        ui::checkbox("Enabled##rapid", &g_rapidEnabled);
        ui::sameLine();
        ui::note("(clicks the left button for as long as you hold one)");
        ui::note("For a gun that fires once a click.");
        const char* rapidBtns[] = { "Left mouse held", "Right mouse held", "Middle mouse held" };
        ui::combo("Fire while", &g_rapidButton, rapidBtns);
        // The left button is the one being clicked, so held by the hand it has
        // no click left to give: the kernel module has to keep the hand's own
        // press from the game, and the clicks go out through a second pointer.
        if (g_rapidButton == 0) {
            if (st.rapidLeft == 1)
                ui::colored(kWarn, "The left button needs the kernel module loaded:\n"
                            "it has to keep your own press from the game.");
            else if (st.rapidLeft == 2)
                ui::colored(kWarn, "The kernel module that is loaded is an older one.\n"
                            "Build kmod again and load the new one.");
            else if (st.rapidLeft == 3)
                ui::colored(kWarn, "No second pointer to click with: /dev/uinput cannot be opened.");
            else
                ui::note("Your own press is kept from the game while this is on,\n"
                         "and the clicks go out through a second pointer.");
        }
        // Kept to the main weapon, it clicks only while that is out, once
        // offsets.cfg can say what is in the hand: see fire::Hand.
        ui::checkbox("Main weapon only##rapid", &g_rapidMainOnly);
        ui::sameLine();
        ui::note(g_rapidMainOnly ? "(a gadget gets your own click)"
                 : "(clicks for gadgets too)");
        if (g_rapidMainOnly)
            handNote(st.rapidHand, "clicks", "your own click goes through as it is");

        ui::separator();
        ui::sliderTyped("Clicks a second##rapidrate", &g_rapidRate, 1.f, 30.f, 1.f, 30.f, "%.1f");
        // The game takes a click as a click only if each half of it outlasts
        // one of its frames, which is what this number is: see fire.hpp.
        if (st.rapidCapHz > 0.f && g_rapidRate > st.rapidCapHz + 0.05f) {
            ui::sameLine();
            ui::note("(the game's frames allow %.1f)", st.rapidCapHz);
        }

        ui::spacing();
        ui::note("Random delay: each click comes this much off the rate, picked");
        ui::note("anew each time between the two. Negative is earlier.");
        ui::sliderTyped("from##rapidfrom", &g_rapidDelayFrom, -100, 100, -1000, 1000, "%d ms");
        ui::sliderTyped("to##rapidto",   &g_rapidDelayTo,   -100, 100, -1000, 1000, "%d ms");
        {
            // What the three settings come to, so a delay earlier than the
            // frames allow is seen not to be given.
            const double floorSec = st.rapidCapHz > 0.f ? 1.0 / st.rapidCapHz : 0.0;
            const fire::Gaps g = fire::gaps(g_rapidRate, g_rapidDelayFrom * 0.001,
                                            g_rapidDelayTo * 0.001, floorSec);
            ui::note("clicks %.0f to %.0f ms apart, %.1f a second on the whole",
                     g.least * 1000.0, g.most * 1000.0, 1.0 / g.mean);
        }

        ui::spacing();
        ui::checkbox("Delay the first shot", &g_rapidStart);
        ui::sameLine();
        ui::note("(hold the button, and it fires after the wait)");
        if (g_rapidStart)
            ui::sliderTyped("the same every time##rapidstart", &g_rapidStartMs, 0, 1000, 0, 5000, "%d ms");

        // The aim lets go for the kick of each shot and is back in time for the
        // next: see fire::Rest. It goes by rapid fire's shots, not by which
        // button the aim itself is on.
        ui::spacing();
        ui::checkbox("Pause the aim between shots", &g_rapidAimRest);
        ui::sameLine();
        ui::note("(whatever button the aim is on)");
        if (g_rapidAimRest) {
            ui::note("It lets go this long after each shot, picked anew between the two.\n"
                     "Negative is before the shot.");
            ui::sliderTyped("from##restfrom", &g_rapidRestOffFrom, -100, 100, -1000, 1000, "%d ms");
            ui::sliderTyped("to##restto",   &g_rapidRestOffTo,   -100, 100, -1000, 1000, "%d ms");
            ui::sliderTyped("and is back this long before the next shot##restlead",
                            &g_rapidRestLeadMs, 0, 300, 0, 1000, "%d ms");
            ui::note("That moved by a pick of its own between these two. Negative is earlier.");
            ui::sliderTyped("from##leadfrom", &g_rapidRestLeadFrom, -100, 100, -1000, 1000, "%d ms");
            ui::sliderTyped("to##leadto",   &g_rapidRestLeadTo,   -100, 100, -1000, 1000, "%d ms");
            // What is left of the gap between shots once both ends are taken
            // off it, so a rate too fast for any rest at all shows as one.
            const double floorSec = st.rapidCapHz > 0.f ? 1.0 / st.rapidCapHz : 0.0;
            const double gap = fire::gaps(g_rapidRate, g_rapidDelayFrom * 0.001,
                                          g_rapidDelayTo * 0.001, floorSec).mean * 1000.0;
            const double rests = gap - g_rapidRestLeadMs
                               + 0.5 * (g_rapidRestLeadFrom + g_rapidRestLeadTo)
                               - 0.5 * (g_rapidRestOffFrom + g_rapidRestOffTo);
            if (rests > 0.5)
                ui::note("the aim rests about %.0f ms of the %.0f between shots",
                         std::min(rests, gap), gap);
            else
                ui::colored(kWarn,
                            "at this rate there are %.0f ms between shots: no time to rest", gap);
        }

        ui::separator();
        if (!g_rapidEnabled)
            ui::note("disabled");
        else if (!st.vmouseReady)
            ui::colored(kBad, "no mouse to click with");
        else if (st.rapidOn == 2)
            ui::colored(kAccent, "FIRING   %.1f a second", st.rapidHz);
        else if (st.rapidOn == 1)
            ui::note("held   the first click is on its way");
        else
            ui::note(g_rapidButton == 0 && st.rapidLeft ? "cannot use the left button, see above"
                     : g_rapidButton == 0 ? "waiting for the left mouse button"
                     : g_rapidButton == 2 ? "waiting for the middle mouse button"
                                          : "waiting for the right mouse button");
        if (g_rapidEnabled && g_trigEnabled)
            ui::note("The triggerbot waits while this fires.");
        ui::note("Each hold goes to rapid.log beside settings.cfg. PAGE DOWN in the game marks "
                 "a shot that should not have come.");
    }

    if (tab == kVisibility) {
        if (!st.visHave) {
            if (st.haveLastRenderTime)
                ui::colored(kWarn,
                            "no render times; showing everyone");
            else
                ui::note("Mesh_LastRenderTime is 0 in offsets.cfg");
            ui::separator();
            ui::beginDisabled();
        }
        ui::checkbox("Aim: visible only",     &g_aimVisibleOnly);
        ui::checkbox("Trigger: visible only", &g_trigVisibleOnly);
        ui::spacing();
        const char* styles[] = { "off", "X out hidden", "hide hidden" };
        ui::combo("ESP style", &g_visStyle, styles);
        if (g_visStyle == 1) {
            ui::slider("Hidden fade", &g_visDimAlpha, 0, 255);
            ui::sameLine(); ui::note("(x opacity)");
            ui::slider("X width", &g_visXThick, 1.f, 8.f, "%.1f px");
        }
        ui::slider("Tolerance (s)", &g_visTolerance, 0.01f, 0.40f, "%.3f");
        ui::sameLine(); ui::note("(lower drops cover faster)");
        // The verdict goes by frames: a stamp counts while it belongs to the
        // newest frame drawn or the one before it, since a read can land while
        // the renderer is part way through stamping one. The slider can only
        // add to that, and showing the number in use says when it does not.
        if (st.visFrameMs > 0.f) {
            if (st.visTolMs > g_visTolerance * 1000.f + 0.5f)
                ui::note("frame %.1f ms, so it waits %.0f ms",
                         st.visFrameMs, st.visTolMs);
            else
                ui::note("frame %.1f ms, waiting %.0f ms",
                         st.visFrameMs, st.visTolMs);
        }
        ui::note(st.visWorldClock ? "frames counted by the game's own clock: a stall hides nobody"
                 : "frames counted by the wall clock, with two frames of slack");
        // Line of sight through the engine's PhysX query scene: the shapes the
        // game itself traces against, so what stops a ray is what stops the game's.
        ui::checkbox("Check the line of sight through the engine's PhysX scene", &g_visPhysX);
        if (!st.visPhysXReady)
            ui::note("offsets.cfg cannot reach the PhysX query scene yet, so the stamp decides alone");
        else if (!g_visPhysX)
            ui::note("off: the stamp decides alone");
        else
            ui::note("overriding the stamp on %d player%s this pass",
                     (int)st.visPhysXHits, st.visPhysXHits == 1 ? "" : "s");
        // Which of the engine's two stamps is being read: the one for being
        // drawn at all, or the one for being drawn on your screen.
        if (st.visFieldSure)
            ui::note(st.visFieldOff == 0
                     ? "reading the only stamp this build keeps"
                     : "reading the on-screen stamp, %+d from the derived one",
                     (int)st.visFieldOff);
        else
            ui::note("watching the stamps to see which is on-screen only");
        // Behind you nothing can be on your screen, so players there that keep
        // reading drawn are being drawn for something else, and near you their
        // stamp cannot tell a wall from a clear view.
        if (st.visBehindNear >= 50)
            ui::colored(Color{ 255, 153, 77, 255 },
                        "Players behind you within 50 m read drawn %d%% of the time: the game draws "
                        "them for more than your view (ray-traced lighting does this to everything "
                        "moving within 50 m), so near you a stamp cannot see walls.",
                        (int)st.visBehindNear);
        if (!st.visHave) ui::endDisabled();
        else {
            ui::separator();
            ui::text("%d visible", st.visVisibleCnt);
            ui::sameLine();
            ui::note("/ %d hidden", st.visHiddenCnt);
        }
        ui::note("What it sees goes to vis.log beside settings.cfg. PAGE DOWN in the game marks "
                 "a moment that looked wrong.");
    }

    if (tab == kSonar) {
        ui::checkbox("Enabled##sonar", &g_sonarEnabled);
        ui::sameLine();
        ui::note("(drawn on the game overlay)");
        if (!g_sonarEnabled) ui::beginDisabled();

        ui::slider("Range", &g_sonarRange, 10.f, 250.f, "%.0f m");
        ui::sameLine();
        ui::note("(centre to rim)");
        ui::slider("Opacity##sonar", &g_sonarAlpha, 30, 255);

        ui::separator();
        ui::checkbox("Class letters", &g_sonarLetters);
        ui::sameLine();
        ui::note(g_sonarLetters ? "(L / M / H)" : "(plain dots)");
        ui::checkbox("Range rings", &g_sonarRings);

        ui::separator();
        ui::checkbox("Lock in place", &g_sonarLock);
        ui::beginDisabled(g_sonarLock);
        ui::number("Left", &g_sonarX, 0.f, 32767.f, "%.0f px");
        ui::number("Top", &g_sonarY, 0.f, 32767.f, "%.0f px");
        ui::number("Width", &g_sonarW, 120.f, 32767.f, "%.0f px");
        ui::number("Height", &g_sonarH, 120.f, 32767.f, "%.0f px");
        ui::endDisabled();

        ui::separator();
        ui::note("It turns with you: up is where you are facing.");
        ui::note("Squad colours match the ESP. Squadmates are not shown.");
        if (!g_sonarEnabled) ui::endDisabled();
    }

    if (tab == kStatus) {
        ui::text("Entities  %d", st.entityCount);
        ui::sameLine();
        ui::note("   %d FPS", st.fps);
        ui::separator();
        ui::note("Memory");
        if (st.usingKmod) {
            ui::colored(kAccent,
                        "kernel module   %llu reads",
                        (unsigned long long)st.kmodOk);
            if (st.kmodFellBack)
                ui::colored(kBad,
                            "fell back to process_vm_readv: %llu",
                            (unsigned long long)st.kmodFellBack);
            else
                ui::note("no fallbacks");
        } else {
            ui::colored(kWarn,
                        "process_vm_readv (module not loaded)");
        }
        ui::spacing();
        ui::note("Mouse");
        if (st.vmouseKernel)
            ui::colored(kAccent,
                        "kernel injection, real pointer");
        else if (st.vmouseReady)
            ui::colored(kWarn,
                        "uinput device (enumerable)");
        else
            ui::colored(kBad, "unavailable");
        ui::separator();
        ui::slider("Menu opacity", &g_menuAlpha, 40, 255);
        ui::separator();
        ui::note("INSERT menu   HOME aim   End quit");
    }

    });

    // Footer
    ui::separator();
    ui::note("by Ymsniper   GPLv2, no warranty");

    });
    g_menuW = w;
    g_menuH = h;
}
