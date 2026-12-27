#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Everything the overlay draws each frame: the ESP, plus the aim
// assist and triggerbot. The settings menu is a separate process.
#include <cstdint>
#include "vmouse.hpp"
#include "fire.hpp"
#include <cstdlib>
#include <chrono>
#include "global.hpp"
#include "skeleton.hpp"
#include "structs.hpp"
#include "hud.hpp"
#include "colors.hpp"
#include "offscreen.hpp"
#include "hitbox.hpp"
#include "body.hpp"
#include "outline.hpp"
#include "hand.hpp"
#include <map>
#include <thread>
#include <cstdio>
#include <cmath>

inline double nowMs() {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Colour helpers
inline Color healthColor(double hp, double maxHp) {
    float ratio = (maxHp > 0) ? (float)(hp / maxHp) : 0.f;
    ratio = std::max(0.f, std::min(1.f, ratio));
    return rgba((int)(255 * (1.f - ratio)), (int)(255 * ratio), 0, 220);
}

// Unoutlined labels disappear over bright
// scenery. Ring the glyphs in black first, then draw the text itself.
inline void drawTextOutlined(const char* s, float x, float y,
                             float size, Color col) {
    if (!s || !*s) return;
    const Color edge = rgba(0, 0, 0, col.a);
    static const float ox[8] = {-1, 1,  0, 0, -1,  1, -1, 1};
    static const float oy[8] = { 0, 0, -1, 1, -1, -1,  1, 1};
    for (int i = 0; i < 8; i++)
        hud::hud_text(hud::frame.canvas, s, Vector2{x + ox[i], y + oy[i]}, size, edge);
    hud::hud_text(hud::frame.canvas, s, Vector2{x, y}, size, col);
}

inline void drawTextCentered(const char* s, float cx, float y,
                             float size, Color col) {
    if (!s || !*s) return;
    const Vector2 m = hud::hud_measure(hud::frame.canvas, s, size);
    drawTextOutlined(s, cx - m.x * 0.5f, y, size, col);
}

// Character capsule half-height in UE units. RootComponent sits at the capsule
// centre, so origin +/- this gives head and feet without needing bone data.
static constexpr float kCapsuleHalfHeight = 90.f;

// Whether the ESP shows this player at all, and in what colour, by the same
// rules drawEntity applies below, for anything drawn of them outside it. Your
// own body is never outlined: it stands round the camera, and tracing it would
// paint the edge of the screen.
inline bool espColour(const EntityData& ent, Color& out) {
    if (g_visStyle == 2 && g_visHave && !ent.visible) return false;
    if (!ent.valid || ent.isSelf) return false;
    if (ent.isTeammate && !g_espTeammates) return false;
    if (ent.isSpectator && !g_espSpectators) return false;
    const bool dim = g_visHave && g_visStyle == 1 && !ent.visible;
    const Color col = squadColor(ent.squadIdx, ent.isSelf);
    const int   masterA = std::clamp(g_espAlpha, 0, 255);
    const float dimF = std::clamp(g_visDimAlpha, 0, 255) / 255.f;
    const int   a = (int)((float)masterA * (dim ? dimF : 1.f));
    if (a <= 0) return false;
    out = rgba(col.r, col.g, col.b, a);
    return true;
}

// Draw a single entity
inline void drawEntity(const EntityData& ent,
                       const FMatrix& vp, int sw, int sh)
{
    // Style 2 hides what you cannot shoot; style 1 (default) keeps it on screen
    // but makes the shootable ones unmistakable. Both inert unless the offset
    // has been derived AND the data is currently trustworthy (g_visHave).
    const bool visKnown = (g_visHave && g_visStyle != 0);
    if (g_visStyle == 2 && g_visHave && !ent.visible) return;
    const bool visDim = (visKnown && g_visStyle == 1 && !ent.visible);
    static const bool eDbg = getenv("ESP_DEBUG") != nullptr;
    static int entDbg = 0;
    bool dbg = eDbg && ((entDbg++ % 240) == 0);
    if (!ent.valid) { if (dbg) printf("[draw] SKIP: ent.valid == false\n"); return; }
    if (ent.isSelf     && !g_espSelf)      return;
    if (ent.isTeammate && !g_espTeammates) return;
    if (ent.isSpectator && !g_espSpectators) return;

    Vec2 sRoot;
    if (!worldToScreen(vp, ent.origin, sRoot, sw, sh)) {
        if (dbg) printf("[draw] SKIP: origin not on screen\n");
        return;
    }
    if (dbg) printf("[draw] drawing ent at root=(%.0f,%.0f) dist=%.0fm\n",
                    sRoot.x, sRoot.y, ent.distance);

    const Color col     = squadColor(ent.squadIdx, ent.isSelf);
    const int   masterA = (g_espAlpha < 0) ? 0 : (g_espAlpha > 255 ? 255 : g_espAlpha);
    const float dimF    = ((g_visDimAlpha < 0) ? 0 :
                           (g_visDimAlpha > 255 ? 255 : g_visDimAlpha)) / 255.f;
    auto withA = [&](Color c, bool faded) {
        const float a = (float)masterA * (faded ? dimF : 1.f);
        return rgba(c.r, c.g, c.b, (int)a);
    };
    const Color colA  = withA(col, visDim);
    const float thick = std::max(0.5f, g_espThickness);
    // A player turned into a prop is drawn as the prop: its own box with a
    // circle in it, which says prop, never the X, which says behind cover.
    // Asked for, they are drawn as the player they are instead.
    const bool asProp = ent.prop && !g_espPropSkeleton;

    // the composed rig
    if (g_espSkeleton && !asProp && ent.hasRig && ent.rig && ent.rigCount > 1) {
        const skel::Rig* rg = static_cast<const skel::Rig*>(ent.rig);
        const Color rigCol = withA(rgba(120, 255, 160), visDim);
        static const int kBodyBones[] = { 1,  4,  7,  8,  9, 10, 11, 31, 32,
                                        33, 34, 65, 66, 67, 69, 70, 71 };
        auto isBodyBone = [](int b) {
            for (int x : kBodyBones) if (x == b) return true;
            return false;
        };
        for (int i = 1; i < ent.rigCount && i < rg->count; ++i) {
            int p = rg->parents[i];
            if (!isBodyBone(i)) continue;
            while (p > 0 && !isBodyBone(p)) p = rg->parents[p];
            // If the walk ran out without landing on a body bone it ends at 0,
            // the ROOT -- which sits on the ground between the feet. Drawing to
            // it produced a long line dangling from the pelvis to the floor.
            // No ancestor in the set means no link, not a link to the root.
            if (!isBodyBone(p)) continue;
            if (p < 0 || p >= ent.rigCount) continue;
            if (ent.rigBones[i].isZero() || ent.rigBones[p].isZero()) continue;
            Vec2 a, b;
            if (!worldToScreen(vp, ent.rigBones[i], a, sw, sh)) continue;
            if (!worldToScreen(vp, ent.rigBones[p], b, sw, sh)) continue;
            hud::hud_line(hud::frame.canvas, Vector2{a.x, a.y}, Vector2{b.x, b.y}, thick, rigCol);
        }
    }

    if (g_espBoxes) {
        Vec2 head{}, foot{};
        bool headOk = false, footOk = false;
        float propW = -1.f, propX = 0.f;
        if (asProp) {
            // The prop's box as it lands on screen: all eight corners.
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            int on = 0;
            for (int i = 0; i < 8; i++) {
                const FVector c(ent.propAt.X + ((i & 1) ? ent.propHalf.X : -ent.propHalf.X),
                                ent.propAt.Y + ((i & 2) ? ent.propHalf.Y : -ent.propHalf.Y),
                                ent.propAt.Z + ((i & 4) ? ent.propHalf.Z : -ent.propHalf.Z));
                Vec2 s;
                if (!worldToScreen(vp, c, s, sw, sh)) continue;
                x0 = std::min(x0, s.x); x1 = std::max(x1, s.x);
                y0 = std::min(y0, s.y); y1 = std::max(y1, s.y);
                on++;
            }
            if (on == 8 && x1 > x0 && y1 > y0) {
                propX = (x0 + x1) * 0.5f;
                propW = x1 - x0;
                head = {propX, y0};
                foot = {propX, y1};
                headOk = footOk = true;
            }
        } else {
            // Prefer the real skeleton: the head bone is root-parented so it
            // needs no hierarchy, and ComponentToWorld's translation is the mesh
            // origin, which sits at the feet. Falls back to the capsule
            // approximation only when the skeleton could not be read.
            FVector hw, fw;
            if (ent.capsuleHalf > 0.f) {
                // Exact: the capsule is centred on the root, and the game sizes
                // it per class. No headroom fudge needed.
                hw = ent.origin; fw = ent.origin;
                hw.Z += ent.capsuleHalf;
                fw.Z -= ent.capsuleHalf;
            } else if (ent.hasSkeleton) {
                hw = ent.headWorld;
                fw = ent.feetWorld;
                // Scale the skull allowance with the character's own height so
                // Light / Medium / Heavy all cap correctly.
                double h = hw.Z - fw.Z;
                if (h > 1.0) hw.Z += h * (double)g_boxHeadroom;
            } else {
                hw = ent.origin; fw = ent.origin;
                hw.Z += kCapsuleHalfHeight;
                fw.Z -= kCapsuleHalfHeight;
            }
            Vec2 hs, fs;
            if (worldToScreen(vp, hw, hs, sw, sh) &&
                worldToScreen(vp, fw, fs, sw, sh)) {
                head = hs; foot = fs;
                headOk = footOk = true;
            }
        }

        static const bool bDbg = getenv("ESP_DEBUG") != nullptr;
        static int boxDbg = 0;
        if (bDbg && (boxDbg++ % 120) == 0)
            printf("[box] valid=%d espBoxes=%d headOk=%d footOk=%d head=(%.0f,%.0f) foot=(%.0f,%.0f)\n",
                   (int)ent.valid, (int)g_espBoxes, (int)headOk, (int)footOk,
                   head.x, head.y, foot.x, foot.y), fflush(stdout);

        if (headOk && footOk) {
            float h2f = foot.y - head.y;
            // The floor is off by default: clamping the height flattens the
            // depth cue, since every target past that range draws the same
            // size. Width is derived from the clamped height either way, so
            // the box keeps its proportions.
            if (g_boxMinPx > 0.f && h2f < g_boxMinPx) h2f = g_boxMinPx;
            const float width = propW > 0.f ? propW : h2f * 0.40f;   // human aspect over the full span
            const float cx    = propW > 0.f ? propX : (head.x + foot.x) * 0.5f;

            static const bool rDbg = getenv("ESP_DEBUG") != nullptr;
            static int rectDbg = 0;
            if (rDbg && (rectDbg++ % 120) == 0)
                printf("[rect] pos=(%.0f,%.0f) size=(%.0f,%.0f) col=(%d,%d,%d,%d)\n",
                       cx - width * 0.5f, head.y, width, h2f,
                       col.r, col.g, col.b, colA.a), fflush(stdout);

            hud::hud_rect(hud::frame.canvas, Rectangle{cx - width * 0.5f, head.y, width, h2f},
                                 thick, colA);

            // Behind cover -> cross it out. The box still shows WHERE he is and
            // WHICH squad he is on; the X says you cannot hit him from here.
            // Drawn at full master alpha rather than the dimmed one, so the
            // marker stays readable while the box itself fades back.
            if (asProp) {
                // A prop: the circle in its box, faded with the box when it
                // is behind cover.
                const float r  = 0.5f * std::min(width, h2f);
                const float rt = std::max(1.f, g_visXThick);
                hud::hud_ring(hud::frame.canvas, Vector2{cx, head.y + h2f * 0.5f}, std::max(0.f, r - rt), r, 0.f, 360.f, 32, colA);
            } else if (visDim) {
                const float x0 = cx - width * 0.5f, x1 = cx + width * 0.5f;
                const float y0 = head.y,            y1 = head.y + h2f;
                const Color xc = withA(col, false);
                const float xt = std::max(1.f, g_visXThick);
                hud::hud_line(hud::frame.canvas, Vector2{x0, y0}, Vector2{x1, y1}, xt, xc);
                hud::hud_line(hud::frame.canvas, Vector2{x1, y0}, Vector2{x0, y1}, xt, xc);
            }

            // Snapline from the bottom centre of the screen. A thin distant box
            // is easy to miss; a line to it is not, and it makes misalignment
            // obvious immediately.
            if (g_espSnaplines) {
                const Vector2 from = g_espSnapCenter
                                   ? Vector2{(float)sw * 0.5f, (float)sh * 0.5f}
                                   : Vector2{(float)sw * 0.5f, (float)sh};
                const Vector2 to   = g_espSnapCenter ? Vector2{cx, head.y + h2f * 0.5f}
                                                     : Vector2{cx, head.y + h2f};
                hud::hud_line(hud::frame.canvas, from, to, std::max(1.f, thick * 0.6f), colA);
            }

            // health bar on the left side
            if (g_espHealth && ent.maxHealth > 0) {
                const float barH = h2f;
                float ratio = (float)(ent.health / ent.maxHealth);
                ratio = std::max(0.f, std::min(1.f, ratio));
                const float bx = cx - width * 0.5f - 6.f;

                hud::hud_rect(hud::frame.canvas, Rectangle{bx, head.y, 4.f, barH}, 0.f,
                                 rgba(40, 40, 40, (int)(180 * masterA / 255.f)));
                hud::hud_rect(hud::frame.canvas, Rectangle{bx, head.y + barH * (1.f - ratio),
                                           4.f, barH * ratio}, 0.f,
                                 healthColor(ent.health, ent.maxHealth));
            }
        }
    }

    // text labels
    {
        char buf[128] = {};
        const float ts = std::max(6.f, g_espTextSize);
        float ty = sRoot.y - ts * 2.4f;

        if (g_espName && !ent.name.empty()) {
            drawTextCentered(ent.name.c_str(), sRoot.x, ty, ts,
                             withA(col, visDim));
            ty += ts + 2.f;
        }

        if (g_espHealth) {
            snprintf(buf, sizeof(buf), "%.0f/%.0f HP", ent.health, ent.maxHealth);
            drawTextCentered(buf, sRoot.x, ty, ts - 1.f,
                             withA(healthColor(ent.health, ent.maxHealth), visDim));
            ty += ts + 1.f;
        }

        if (g_espDistance) {
            snprintf(buf, sizeof(buf), "%.0fm", ent.distance);
            drawTextCentered(buf, sRoot.x, ty, ts - 2.f,
                             withA(rgba(200, 200, 200), visDim));
        }
    }
}

// How tall a player is on screen, which is what tells the hand how close is
// close enough. The shot itself is decided in the world; this is only a size.
inline float targetPixelHeight(const EntityData& e, const FMatrix& vp,
                               int sw, int sh) {
    if (e.capsuleHalf <= 20.f) return 0.f;
    FVector top = e.origin, bot = e.origin;
    top.Z += e.capsuleHalf; bot.Z -= e.capsuleHalf;
    Vec2 ts, bs;
    if (!worldToScreen(vp, top, ts, sw, sh)) return 0.f;
    if (!worldToScreen(vp, bot, bs, sw, sh)) return 0.f;
    const float h = bs.y - ts.y;
    return h > 0.f ? h : 0.f;
}

// How far ahead of the pose that was read a player is aimed and shot at, in
// seconds: the time the pose takes to reach the screen and, for a shot that
// flies, the time it takes to get to them from `from`. The flight is to where
// they will be, which changes the distance it is timed over, so it is worked
// out three times, each from where the last put them.
inline double leadSec(const EntityData& e, const FVector& from) {
    if (!g_aimPredict) return 0.0;
    const double late = g_aimLeadMs > 0.f ? (double)g_aimLeadMs * 0.001 : 0.0;
    if (g_aimShotSpeed <= 0.f) return late;
    const double speed = (double)g_aimShotSpeed * 100.0;   // world units are cm
    double fly = 0.0;
    for (int i = 0; i < 3; i++) {
        const double t = late + fly;
        const FVector at(e.origin.X + e.velocity.X * t, e.origin.Y + e.velocity.Y * t,
                         e.origin.Z + e.velocity.Z * t);
        fly = at.dist(from) / speed;
    }
    return late + fly;
}

// How far a player has moved since the pose that was read of them. The aim
// point is pushed forward by the same amount for the same reason, so the trigger
// and the aim are never testing two different moments.
inline FVector trigLead(const EntityData& e, const FVector& from) {
    const double t = leadSec(e, from);
    return FVector(e.velocity.X * t, e.velocity.Y * t, e.velocity.Z * t);
}

// The shot against one player: their own mesh when it has been read and posed
// this pass, and the tubes when it has not, or when the mesh cannot say which
// part a vertex belongs to and a part was asked for. A prop is not the body the
// mesh is posed as, so it is shot at as the capsule its box makes.
inline hit::Result shotTest(const EntityData& e, const hit::Ray& ray, int part,
                            double padPx, const body::Frame* frame, bool& usedMesh) {
    const FVector lead = trigLead(e, ray.o);
    if (frame && !e.prop) {
        if (const body::Body* b = body::find(*frame, e.id)) {
            const body::RayHit mh = body::rayHit(*b, ray, part, padPx, lead);
            if (mh.applicable) {
                usedMesh = true;
                hit::Result r;
                r.hit = mh.hit;
                r.range = mh.range;
                r.gapPx = mh.hit ? 0.0 : mh.gapPx;
                return r;
            }
        }
    }
    return hit::against(e, ray, part, padPx, (double)g_trigSizeScale, lead);
}

// The point the aim pulls to on one player, for the part chosen, led by its
// velocity and on screen in `sp`. False when it is behind the camera.
inline bool aimPointFor(const EntityData& e, const FMatrix& vp, int sw, int sh,
                        Vec2& sp, bool& usedSkel) {
    // The aim point comes from the SKELETON when there is one. The
    // head bone is measured, not guessed -- readBones finds it
    // geometrically every frame -- so a headshot aims at that player's
    // actual head rather than at a fraction of a capsule.
    FVector aim;
    usedSkel = false;
    if (e.prop) {
        // A prop has no head: what can be hit is the prop, middle first.
        aim = e.propAt;
    } else if (e.hasSkeleton) {
        usedSkel = true;
        const double bodyH = e.headWorld.Z - e.feetWorld.Z;
        if (g_aimBone == 0 && e.hasHeadJoint) {
            aim = e.headJoint;
        } else if (g_aimBone == 0 && e.eyeHeight > 0.f) {
            // no rig this frame: the game's own eye height, exact per
            // pawn and correct per class, on the body axis
            aim = e.origin;
            aim.Z += (double)e.eyeHeight;
        } else if (e.capsuleHalf > 20.f) {
            const double half = (double)e.capsuleHalf;
            const double feetZ = e.origin.Z - half, fullH = half * 2.0;
            const double t = (g_aimBone == 0) ? (double)kHeadCapsuleT
                           : (g_aimBone == 1) ? 0.78
                           : (g_aimBone == 2) ? 0.55 : 0.25;
            aim = e.origin;
            aim.Z = feetZ + fullH * t;
        } else if (g_aimBone == 0) {
            aim = e.headWorld;
            aim.Z += bodyH * (double)g_aimHeadLift;
        } else {
            double t = (g_aimBone == 1) ? 0.78     // chest
                     : (g_aimBone == 2) ? 0.55     // body
                                        : 0.25;    // legs
            aim = FVector(e.feetWorld.X + (e.headWorld.X - e.feetWorld.X) * t,
                          e.feetWorld.Y + (e.headWorld.Y - e.feetWorld.Y) * t,
                          e.feetWorld.Z + (e.headWorld.Z - e.feetWorld.Z) * t);
        }
    } else {
        double half = (e.capsuleHalf > 20.f) ? (double)e.capsuleHalf : 90.0;
        aim = e.origin;
        aim.Z += (g_aimBone == 0) ? half * 0.95
               : (g_aimBone == 1) ? half * 0.45
               : (g_aimBone == 2) ? 0.0
                                  : -half * 0.60;
    }

    // Which body part this frame's aim point actually came from. The
    // sources are not interchangeable: the rig's joint, the game's eye
    // height and a fraction of the capsule are three different places
    // on a player, tens of pixels apart. When the rig fails to resolve
    // for a frame the point falls to the next source and back again,
    // and the aim chases it both ways.
    const int aimRank = usedSkel && (g_aimBone != 0 || e.hasHeadJoint) ? 0
                      : (g_aimBone == 0 && e.eyeHeight > 0.f)          ? 1
                                                                       : 2;
    {
        // Kept as an offset from the player, so it travels with them
        // while it stands in for a source that is briefly missing.
        struct Held { FVector off; double t; int rank; };
        static std::map<uintptr_t, Held> s_hold;
        const double nowSec = nowMs() / 1000.0;
        if (e.id) {
            auto it = s_hold.find(e.id);
            const bool stale = (it == s_hold.end()) || (nowSec - it->second.t > 0.25);
            if (stale || aimRank <= it->second.rank)
                s_hold[e.id] = Held{aim - e.origin, nowSec, aimRank};
            else
                aim = e.origin + it->second.off;
            if (s_hold.size() > 256) s_hold.clear();
        }
    }

    // LEAD. Cancels the constant trail described at g_aimPredict: the
    // aim point is where the target was, so push it forward by the
    // measured velocity over the latency, and over the shot's flight when
    // it has one. Applies to the trigger too, since the trigger tests this
    // same projected point.
    {
        const double lead = leadSec(e, FVector(vp.m[3][0], vp.m[3][1], vp.m[3][2]));
        aim.X += e.velocity.X * lead;
        aim.Y += e.velocity.Y * lead;
        aim.Z += e.velocity.Z * lead;
    }

    return worldToScreen(vp, aim, sp, sw, sh);
}

// Click state machine, called every frame with wantFire = "on target now".
// Handles delay-before-shot, click hold duration, and a cooldown between shots,
// and always releases a held click when the target is lost or trigger released.
// The button is the one rapid fire clicks too, so it goes through fire::Button:
// a press is only its own to release, and one refused is simply not made.
inline void triggerUpdate(bool active, bool wantFire) {
    using clock = std::chrono::steady_clock;
    static auto lastShot    = clock::now() - std::chrono::hours(1);
    static auto heldSince   = clock::time_point{};
    static auto streakStart = clock::time_point{};   // start of on-target streak
    static auto lastOnTgt   = clock::time_point{};    // last frame seen on-target
    static auto clickStart  = clock::time_point{};
    static bool clicking    = false;
    static int  onFrames    = 0;
    const auto now = clock::now();
    auto ms = [](auto d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };

    // release a held click once the hold duration is up
    if (clicking && ms(now - clickStart) >= g_trigHoldMs) {
        fire::g_button.up(fire::Button::kTrigger, fire::seconds());
        clicking = false; lastShot = now;
    }

    // ARM DELAY: time since the button was first held. Until it elapses the
    // triggerbot is not armed, so ADS'ing does not insta-fire.
    if (active) { if (heldSince == clock::time_point{}) heldSince = now; }
    else {
        heldSince = clock::time_point{};
        if (clicking) { fire::g_button.up(fire::Button::kTrigger, fire::seconds()); clicking = false; }
    }
    const bool armed = active && ms(now - heldSince) >= g_trigActivateMs;

    // ON-TARGET tracking with a GRACE window. A single-frame projection dropout
    // (the "sometimes doesn't shoot" case) must not reset the streak, so a brief
    // flicker to off-target within GRACE_MS keeps it alive.
    const long GRACE_MS = 45;
    if (active && wantFire) {
        if (streakStart == clock::time_point{} || ms(now - lastOnTgt) > GRACE_MS) {
            streakStart = now; onFrames = 0;         // start a fresh streak
        }
        lastOnTgt = now; onFrames++;
    } else if (streakStart != clock::time_point{} && ms(now - lastOnTgt) > GRACE_MS) {
        streakStart = clock::time_point{}; onFrames = 0;   // truly off target
    }

    // Fire needs: armed; a 2-FRAME confirmation (kills single-frame false fires,
    // the "sometimes shoots when it shouldn't" case, and is framerate-independent);
    // the user's on-target delay; the cooldown; and on-target THIS frame.
    const bool ready = streakStart != clock::time_point{} && onFrames >= 2
                       && ms(now - streakStart) >= g_trigDelayMs;
    if (!clicking && armed && ready && wantFire
        && ms(now - lastShot) >= g_trigCooldownMs
        && fire::g_button.down(fire::Button::kTrigger)) {
        clicking = true; clickStart = now;
    }
}

// Main render frame
inline void renderFrame()
{
    const int sw = hud::frame.width;
    const int sh = hud::frame.height;
    g_viewW.store(sw, std::memory_order_relaxed);
    g_viewH.store(sh, std::memory_order_relaxed);

    ViewInfo vi;
    {
        std::lock_guard<std::mutex> lk(g_camMtx);
        vi = g_camView;
    }
    FMatrix vp = buildVPMatrix(vi, sw, sh);

    {
        std::lock_guard<std::mutex> lk(g_entityMtx);
        // Entity count is correct and live, yet nothing appears on screen, so
        // the break is between world coords and pixels. Print the camera and
        // the first entity's projection so the failing stage is visible.
        static const bool espDbg = getenv("ESP_DEBUG") != nullptr;
        static int dbg = 0;
        if (espDbg && (dbg++ % 120) == 0) {
            printf("[proj] cam loc %.0f %.0f %.0f  rot %.1f %.1f %.1f  fov %.1f  screen %dx%d  ents %d\n",
                   vi.Location.X, vi.Location.Y, vi.Location.Z,
                   vi.Rotation.Pitch, vi.Rotation.Yaw, vi.Rotation.Roll,
                   vi.FOV, sw, sh, g_entityCount);
            for (int i = 0; i < g_entityCount && i < 3; i++) {
                Vec2 sp;
                bool ok = worldToScreen(vp, g_entities[i].origin, sp, sw, sh);
                printf("       ent[%d] world %.0f %.0f %.0f -> %s (%.0f, %.0f)  dist %.0fm\n",
                       i, g_entities[i].origin.X, g_entities[i].origin.Y,
                       g_entities[i].origin.Z, ok ? "ON " : "OFF", sp.x, sp.y,
                       g_entities[i].distance);
            }
            fflush(stdout);
        }
        // Each player's own outline, first, so their box and name sit on top:
        // their mesh when it has been read, the tubes on their bones when not.
        if (g_espOutline) {
            const std::shared_ptr<const body::Frame> frame = body::current();
            static std::vector<outline::Item> items;
            items.clear();
            int tubes = 0;
            for (int i = 0; i < g_entityCount; i++) {
                const EntityData& e = g_entities[i];
                Color c;
                if (!espColour(e, c)) continue;
                // A prop is not the body the mesh would pose; its box shows it,
                // unless it is to be drawn as the player it is.
                if (e.prop && !g_espPropSkeleton) continue;
                const body::Body* b = frame ? body::find(*frame, e.id) : nullptr;
                if (b) items.push_back({ b, nullptr, c });
                else if (e.rig && e.rigCount > 1) { items.push_back({ nullptr, &e, c }); tubes++; }
            }
            g_outlineTubes = tubes;
            outline::draw(items, vp, sw, sh, g_espOutlineWidth, g_espOutlineFill);
        }
        for (int i = 0; i < g_entityCount; i++)
            drawEntity(g_entities[i], vp, sw, sh);
        // After the boxes, so a pin is never drawn under one.
        oof::draw(g_entities, g_entityCount, vi, vp, sw, sh,
                  std::chrono::duration<double>(
                      std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    // Pause after a kill. The aim's target is followed by player, not by slot.
    // Once it is gone from the list, or left in it only as a spectator, it has
    // died, and the aim stops rather than move on to whoever is next. Missing
    // from one list can be a bad read, so it has to be missing from the next
    // list too; until then the aim holds still, so it never drifts toward
    // anyone else in between.
    static uintptr_t s_lockId  = 0;
    static uint64_t  s_goneGen = 0;
    bool holdForKill = false;
    if (!g_aimKillPause || !g_aimHeld || g_aimKillPaused) {
        s_lockId = 0; s_goneGen = 0;
    } else if (s_lockId) {
        std::lock_guard<std::mutex> lk(g_entityMtx);
        bool alive = false;
        for (int i = 0; i < g_entityCount && !alive; i++)
            alive = g_entities[i].valid && g_entities[i].id == s_lockId
                 && !g_entities[i].isSpectator;
        if (alive) {
            s_goneGen = 0;
        } else if (!s_goneGen || g_entityGen == s_goneGen) {
            if (!s_goneGen) s_goneGen = g_entityGen;
            holdForKill = true;
        } else {
            g_aimKillPaused = true;
            g_aimKillAt = std::chrono::steady_clock::now();
            s_lockId = 0; s_goneGen = 0;
        }
    }

    // Wait when the target goes behind cover. Aiming at visible players only,
    // the one the aim is pulling onto drops out of the running the moment they
    // step out of sight, and the aim would swing onto whoever is next. Instead
    // it holds still for the wait: they may come straight back out, and if they
    // do it carries on with them. Still out of sight when the wait runs out,
    // the next target is free to be taken, and that player is not waited on
    // again until they have been seen. Only a target taken during this press
    // of the button is waited on.
    static uintptr_t s_lostId = 0, s_lostDone = 0;
    static std::chrono::steady_clock::time_point s_lostAt{};
    static bool s_lostArmed = false;
    bool holdForLost = false;
    if (!g_aimLostWait || !g_aimHeld || !g_visHave || !g_aimVisibleOnly || g_aimKillPaused) {
        s_lostId = 0; s_lostDone = 0;
        if (!g_aimHeld) s_lostArmed = false;
    } else if (s_lostArmed) {
        std::lock_guard<std::mutex> lk(g_entityMtx);
        auto find = [&](uintptr_t id) -> const EntityData* {
            if (!id) return nullptr;
            for (int i = 0; i < g_entityCount; i++)
                if (g_entities[i].valid && g_entities[i].id == id && !g_entities[i].isSpectator) return &g_entities[i];
            return nullptr;
        };
        const auto now = std::chrono::steady_clock::now();
        if (const EntityData* d = find(s_lostDone); !d || d->visible) s_lostDone = 0;
        if (s_lostId) {
            const EntityData* e = find(s_lostId);
            if (!e || e->visible) s_lostId = 0;              // gone, or back in sight
            else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lostAt).count() < g_aimLostWaitMs)
                holdForLost = true;
            else { s_lostDone = s_lostId; s_lostId = 0; }    // waited long enough: free to move on
        } else if (g_aimLockedId && g_aimLockedId != s_lostDone) {
            const EntityData* e = find(g_aimLockedId);
            if (e && !e->visible) {
                s_lostId = g_aimLockedId;
                s_lostAt = now;
                holdForLost = g_aimLostWaitMs > 0;
            }
        }
    }
    g_aimLostWaiting = holdForLost;

    // aim assist. Kept to the main weapon, anything else in the hand lets go
    // the way a button let up does, but without counting as one: taking the
    // gun back out under a held button is not a fresh press, so it neither
    // ends a pause after a kill nor re-arms a quick scope.
    const bool aimActive  = g_aimEnabled  && g_aimHeld && !g_aimSuppressed
                          && !g_aimKillPaused && !holdForKill && !holdForLost
                          && fire::lets((fire::Hand)g_aimHand);
    // While rapid fire has its button the gun is already firing as fast as it
    // is let, so the triggerbot stands down rather than click across it.
    const bool trigActive = g_trigEnabled && g_trigHeld
                          && !fire::g_rapidOn.load(std::memory_order_relaxed);
    bool trigWantFire = false;

    // Targets inside this ring are the ones the aim will take.
    if (g_aimShowFov && g_aimEnabled)
        hud::hud_circle(hud::frame.canvas, Vector2{sw * 0.5f, sh * 0.5f}, g_aimFovPx, 1.f,
                         rgba(255, 255, 255, g_espAlpha / 2));

    static hit::Hold s_zone;
    // The hand on the pull: see hand.hpp. Kept per target, so a new target, or
    // the aim taken up again, is a new reach and a new shake.
    static hand::Noise s_noise;
    static hand::Reach s_reach;
    static uintptr_t   s_handId = 0;
    // The arc's side, when it is left to chance: picked as a pull starts, on a
    // new target or coming back onto one, and kept for that pull, since a side
    // changed part way is a wobble, not an arc.
    static bool s_arcAbove = true, s_wasPulling = false;

    if ((aimActive || trigActive) && g_vmouse.ready()) {
        std::lock_guard<std::mutex> lk(g_entityMtx);
        const float cx = sw * 0.5f, cy = sh * 0.5f;
        // Behind cover -> not a candidate. Gated on g_visHave so this is a
        // NO-OP until Mesh_LastRenderTime is derived (every player reads
        // visible while the offset is 0), and on the mode that is actually
        // running, so the aim and trigger each honour their own switch.
        const bool visFilter = g_visHave &&
            ((aimActive && g_aimVisibleOnly) || (trigActive && g_trigVisibleOnly));
        float bestScore = 1e30f;
        float bestX = 0.f, bestY = 0.f;
        bool  found = false;
        int   bestIdx = -1;
        // The line the shot will take. The trigger tests the world against it
        // rather than measuring pixels on the screen: see hitbox.hpp.
        const hit::Ray trigRay = trigActive ? hit::rayThrough(vp, cx, cy, sw, sh)
                                            : hit::Ray{};
        const int    trigPart = g_trigSkeleton
                             ? (g_trigSkelPart < 0 || g_trigSkelPart > 4
                                ? (int)hit::pAll : g_trigSkelPart)
                             : (int)hit::pAll;
        // The sliders stay in pixels because that is what a crosshair has: a
        // pad in pixels is a pad in angle, the same at every range.
        const double trigPad = std::max(0.f, std::max(g_trigForgiveness, g_trigMinTol));
        double trigRange = 1e30, trigGapPx = 1e30;
        int    trigIdx   = -1;
        // The bodies the reader posed, held for the whole decision so every
        // player is tested against the same pass.
        const std::shared_ptr<const body::Frame> shotFrame =
            (trigActive && g_trigMesh) ? body::current() : nullptr;
        bool trigMeshUsed = false;
        // A whole part rather than a point on it. The whole body has no one
        // point to aim at, so it is always aimed at whole.
        const bool aimZone  = g_aimBone == 4 || g_aimZone;
        const int  zonePart = (g_aimBone == 4 && !g_aimLegs)     ? (int)hit::pUpper
                            : (g_aimBone >= 0 && g_aimBone <= 4) ? g_aimBone
                                                                 : (int)hit::pAll;
        // The trigger's own tubes at the trigger's own size, so the aim lets go
        // where the trigger fires. On pixels alone the trigger has no size to
        // lend, and the tubes are taken as they are.
        const double zoneScale = g_trigSizeScale > 0.05f ? (double)g_trigSizeScale : 1.0;
        const hit::Ray aimRay = !aimZone   ? hit::Ray{}
                              : trigRay.ok ? trigRay
                                           : hit::rayThrough(vp, cx, cy, sw, sh);
        float stickyScore = 1e30f;          // the held target's score, if alive
        int   stickyIdx = -1;               // and where it sits in this frame's list
        // How the held target would be aimed at, kept for when it is held on
        // to rather than picked: the same part, led as far, the same way in.
        float stickyX = 0.f, stickyY = 0.f, stickyDist = 0.f;
        Vec2  stickyPt{};
        bool  stickySkel = false, stickyInside = false, stickyDeep = false;
        int   considered = 0, skelCnt = 0, noSkelCnt = 0;
        bool  lockSkel = false;
        bool  lockInside = false, lockDeep = false;
        Vec2  lockPt{};
        float lockDist = 0.f;
        // Health left is weighed against the most any enemy here can have, so
        // a light at full health still counts as closer to a kill than a heavy.
        double hpMost = 0.0;
        if (g_aimWeakBias > 0.f)
            for (int i = 0; i < g_entityCount; i++) {
                const EntityData& e = g_entities[i];
                if (e.valid && !e.isSelf && !e.isTeammate && !e.isSpectator)
                    hpMost = std::max(hpMost, std::max(e.maxHealth, e.health));
            }

        for (int i = 0; i < g_entityCount; i++) {
            const EntityData& e = g_entities[i];
            if (!e.valid || e.isSelf || e.isTeammate) continue;   // never squadmates
            if (e.isSpectator && g_aimIgnoreSpectators) continue;  // nobody there
            if (visFilter && !e.visible) continue;                  // behind cover
            if (e.distance > g_aimMaxDist) continue;

            // THE TRIGGER asks the world: does the shot's line run through this
            // player. Kept out of the aim's pick, and out of the FOV gate, so a
            // biased or held target can never make it fire at someone else.
            if (trigActive && trigRay.ok
                && !(g_trigVisibleOnly && g_visHave && !e.visible)) {
                const hit::Result hr = shotTest(e, trigRay, trigPart, trigPad,
                                                shotFrame.get(), trigMeshUsed);
                if (hr.hit) {
                    if (hr.range < trigRange) { trigRange = hr.range; trigIdx = i; }
                } else if (hr.gapPx > 0.0 && hr.gapPx < trigGapPx) {
                    trigGapPx = hr.gapPx;      // for the readout, when nothing is hit
                }
            }

            // Where the aim would take the crosshair on this player, and how
            // far off that is now: a point on them, or for a whole part the
            // nearest way into it, with nothing left to cover once on it.
            Vec2      sp;
            bool      usedSkel = false;
            hit::Zone zn;
            if (aimZone) {
                zn = hit::zone(e, vp, sw, sh, aimRay, zonePart, zoneScale,
                               (double)g_aimZoneDepth, trigLead(e, aimRay.o));
                if (!zn.ok) continue;                        // behind camera
                sp = Vec2{ zn.x, zn.y };
                usedSkel = e.rig && e.rigCount > 1;
            } else if (!aimPointFor(e, vp, sw, sh, sp, usedSkel)) {
                continue;                                    // behind camera
            }
            const float dx = sp.x - cx, dy = sp.y - cy;
            const float pix = aimZone ? (float)zn.gapPx : std::sqrt(dx * dx + dy * dy);

            float fovLimit = g_aimFovPx;
            if (g_aimDistFov) {
                const float d = e.distance;
                fovLimit *= (d > 50.f) ? 1.0f : (5.0f - d / 12.5f);
            }
            if (pix > fovLimit) continue;
            considered++;
            if (usedSkel) skelCnt++; else noSkelCnt++;

            const float nPix  = pix / (fovLimit > 1.f ? fovLimit : 1.f);
            const float nDist = (g_aimMaxDist > 1.f)
                              ? (e.distance / g_aimMaxDist) : 0.f;
            const float bias  = (g_aimTargetBias < 0.f) ? 0.f
                              : (g_aimTargetBias > 1.f) ? 1.f : g_aimTargetBias;
            // Health not read counts as full: an unknown is no reason to pick them.
            const float nHp = (hpMost > 0.0 && e.health > 0.0)
                            ? (float)std::min(1.0, e.health / hpMost) : 1.f;
            const float score = bias * nPix + (1.0f - bias) * nDist
                              + std::max(0.f, g_aimWeakBias) * nHp;

            if (g_aimSticky && e.id && e.id == g_aimLockedId) {
                stickyScore = score;
                stickyIdx = i;
                stickyX = dx; stickyY = dy; stickyPt = sp; stickyDist = e.distance;
                stickySkel = usedSkel; stickyInside = zn.inside; stickyDeep = zn.deep;
            }

            if (score < bestScore) {
                bestScore = score; bestX = dx; bestY = dy; found = true;
                bestIdx = i;
                lockSkel = usedSkel; lockPt = sp; lockDist = e.distance;
                lockInside = zn.inside; lockDeep = zn.deep;
            }
        }

        if (g_aimSticky && stickyIdx >= 0 && stickyScore < 1e29f
            && bestIdx != stickyIdx
            && bestScore * g_aimStickiness > stickyScore) {
            bestX = stickyX; bestY = stickyY; bestIdx = stickyIdx;
            lockPt = stickyPt; lockDist = stickyDist; lockSkel = stickySkel;
            lockInside = stickyInside; lockDeep = stickyDeep;
        }
        g_aimLockedIdx = found ? bestIdx : -1;
        g_aimLockedId  = found ? g_entities[bestIdx].id : 0;
        if (aimActive && g_aimKillPause) s_lockId = g_aimLockedId;
        if (aimActive && found) s_lostArmed = true;
        g_aimTargetCnt = considered;
        g_aimSkelCnt   = skelCnt;
        g_aimNoSkelCnt = noSkelCnt;
        g_aimLockSkel  = found && lockSkel;
        g_aimLockPx    = found ? std::sqrt(bestX*bestX + bestY*bestY) : 0.f;
        g_aimLockPt    = lockPt;
        g_aimLockDist  = found ? lockDist : 0.f;

        // On a whole part the pull goes by hit::Hold: none while on it, back
        // in by the shortest way once off.
        bool pull = true;
        if (aimZone && found && aimActive)
            pull = s_zone.step(g_entities[bestIdx].id, lockInside, lockDeep);
        else
            s_zone.reset();
        g_aimInside = found && aimActive && !pull;
        // Between rapid fire's shots the aim can be asked to let go, so that
        // the kick is the hand's to ride. Only the pull stops: the target is
        // still followed, so it is the same one the aim comes back to.
        const bool rest = fire::g_aimRest.load(std::memory_order_relaxed);
        // Taken up again from rest, not at the speed it was going when it let go.
        if (!pull || rest) g_aimInertiaAccX = g_aimInertiaAccY = 0.f;

        const uintptr_t handId = (found && aimActive) ? g_entities[bestIdx].id : 0;
        const bool pulling = found && aimActive && pull;
        if (pulling && (!s_wasPulling || handId != s_handId)) s_arcAbove = hand::rng()() & 1;
        s_wasPulling = pulling;
        if (handId != s_handId) {
            s_handId = handId;
            s_noise.reset(hand::rng());
            if (handId && g_aimReach) s_reach.begin(hand::rng(), bestX, bestY);
            else s_reach.stop();
        }
        // On a whole part, being on it is where any reach was going.
        if (!pull || !g_aimReach) s_reach.stop();

        if (found && aimActive && pull && !rest) {
            // The point the pull goes to, moved by the hand: the reach for the
            // first fraction of a second on a target, the wander and the shake
            // throughout. Degrees become pixels at the middle of the view,
            // where every pull here is measured.
            const double dt = (double)hud::frame.delta;
            const hit::Ray mid = trigRay.ok ? trigRay : hit::rayThrough(vp, cx, cy, sw, sh);
            const double pxPerDeg = mid.ok ? hand::kPi / 180.0 / mid.pxAt1 : 0.0;
            const double togoDeg = pxPerDeg > 0.0 ? std::hypot(bestX, bestY) / pxPerDeg : 0.0;
            const bool   noise = g_aimNoise && pxPerDeg > 0.0;
            const double amt = std::max(0.f, g_aimNoiseAmt) * pxPerDeg;
            float aimX = bestX, aimY = bestY;
            if (s_reach.on) {
                double ox = 0.0, oy = 0.0;
                s_reach.step(dt, bestX, bestY, ox, oy);
                aimX += (float)ox; aimY += (float)oy;
            }
            if (noise) {
                double nx = 0.0, ny = 0.0;
                s_noise.step(hand::rng(), dt, togoDeg, nx, ny);
                aimX += (float)(nx * amt); aimY += (float)(ny * amt);
            }
            float pullX = aimX, pullY = aimY;

            // CURVED PULL, applied before smoothing so it shapes the path while
            // smoothing still governs the rate. Rotating part of the delta into
            // its perpendicular makes the approach arc rather than run straight
            // at the target; a dead-straight line is the shape no hand draws.
            if (g_aimCurve) {
                auto jit = [](float v, float pct) {
                    if (pct <= 0.f) return v;
                    const float r = ((float)rand() / (float)RAND_MAX) * 2.f - 1.f;
                    return v * (1.f + r * pct * 0.01f);
                };
                const float ccx = std::max(0.10f, jit(g_aimCurveX, g_aimCurveJitter));
                const float ccy = std::max(0.10f, jit(g_aimCurveY, g_aimCurveJitter));
                // Sign follows the direction of travel, so the arc bends the same
                // way whichever side the target is on, and flips with "above".
                const bool above = g_aimCurveRandom ? s_arcAbove : g_aimCurveAbove;
                const float sgn = (above ? -1.f : 1.f)
                                * ((bestX >= 0.f) ? 1.f : -1.f);
                pullY = aimY + sgn * (aimX / ccx);
                pullX = aimX + sgn * (aimY / ccy);
            }

            // A moving body goes on moving while it is pulled toward, and an
            // eased pull covers only a share of the way each frame, so on its
            // own it trails a body by its speed times the smoothing: across the
            // view at 15 m that is wider than a chest, and the pull would never
            // get back on. So on a whole part the pull also turns the view at
            // the speed the body is crossing it, for its own movement and yours.
            float carryX = 0.f, carryY = 0.f;
            if (aimZone) {
                const EntityData& t = g_entities[bestIdx];
                FVector v = t.velocity;
                for (int i = 0; i < g_entityCount; i++)
                    if (g_entities[i].valid && g_entities[i].isSelf) {
                        v = v - g_entities[i].velocity;
                        break;
                    }
                const double dt = std::clamp((double)hud::frame.delta, 0.001, 0.05);
                if (!hit::crossing(vp, sw, sh, t.origin, v, dt, carryX, carryY))
                    carryX = carryY = 0.f;
            }

            const float s = g_aimSmooth < 1.f ? 1.f : g_aimSmooth;
            float mx = pullX / s + carryX, my = pullY / s + carryY;
            if (noise) {
                mx += (float)(s_noise.push(hand::rng(), togoDeg) * amt);
                my += (float)(s_noise.push(hand::rng(), togoDeg) * amt);
            }
            if (g_aimSmoothMode == 1) {
                const float in = (g_aimInertia < 0.f) ? 0.f
                               : (g_aimInertia > 1.f) ? 1.f : g_aimInertia;
                const float alpha = 1.0f - in * 0.5f;
                g_aimInertiaAccX += (mx - g_aimInertiaAccX) * alpha;
                g_aimInertiaAccY += (my - g_aimInertiaAccY) * alpha;
                g_vmouse.moveRel(g_aimInertiaAccX, g_aimInertiaAccY);
            } else {
                g_vmouse.moveRel(mx, my);
            }
        }

        // triggerbot decision
        if (trigActive && trigRay.ok && aimActive && found
            && g_aimLockedIdx >= 0 && g_aimLockedIdx < g_entityCount) {
            // COMBINED: the aim is pulling toward one player, so the shot is for
            // that player and that part. Anyone who walks between the two is not
            // what the user asked for.
            const EntityData& t = g_entities[g_aimLockedIdx];
            trigMeshUsed = false;      // only the locked player's test counts here
            const hit::Result hr = shotTest(t, trigRay, zonePart, trigPad,
                                            shotFrame.get(), trigMeshUsed);
            trigWantFire = hr.hit;
            g_trigOnTargetTol = (float)trigPad;
            g_trigOnTargetPx  = hr.hit ? 0.f : (float)hr.gapPx;
        } else if (trigActive && trigRay.ok) {
            trigWantFire = (trigIdx >= 0);
            g_trigOnTargetTol = (float)trigPad;
            g_trigOnTargetPx  = trigWantFire ? 0.f
                              : (trigGapPx < 1e17 ? (float)trigGapPx : 0.f);
        } else {
            g_trigOnTargetTol = 0.f; g_trigOnTargetPx = 0.f;
        }
        g_trigOnTarget = trigWantFire;      // for the menu diagnostic
        g_trigUsedMesh = trigMeshUsed;
    }

    else {
        g_aimInertiaAccX = g_aimInertiaAccY = 0.f; g_aimLockedIdx = -1;
        s_zone.reset(); g_aimInside = false;
        s_handId = 0; s_reach.stop(); s_wasPulling = false;
    }

    // fire (or release) the shot; runs every frame so a held click always ends
    triggerUpdate(trigActive, trigWantFire);

}
