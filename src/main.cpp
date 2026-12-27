// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Entry point: attach to the game, create the click-through overlay
// window, start the reader thread and run the render loop.
#include "mem.hpp"
#include "cheat.hpp"
#include "render.hpp"
#include "global.hpp"
#include "vmouse.hpp"
#include "fire.hpp"
#include "runtime_offsets.hpp"
#include "settings.hpp"
#include "ui_state.hpp"
#include "x11_overlay.hpp"
#include "shared.hpp"
#include "hud.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <csignal>
#include <unistd.h>

void drawSettingsPanel(const Status& st);
void drawSonar(const SonarFrame& frame);

// Clean shutdown on Ctrl-C
static void sigHandler(int) { g_running = false; }

// Config
static constexpr const char*    kUmbraVersion = "1.7.1";
// The game's executable has shipped under both of these names. Whichever one
// the running game maps is the one whose encrypted decoy image has to be told
// apart from the real one.
static constexpr const char*    kGameNames[] = { "Discovery.exe", "Discovery-d.exe" };

static const char* gameNameIn(pid_t pid) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", (int)pid);
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line))
        for (const char* n : kGameNames)
            if (line.find(n) != std::string::npos) return n;
    return kGameNames[0];
}

// parse --pid <N> or env GAME_PID
static pid_t parseForcedPID(int argc, char* argv[]) {
    // 1. Command-line: --pid <N> or -p <N>
    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--pid") == 0 || strcmp(argv[i], "-p") == 0) && i + 1 < argc) {
            pid_t p = (pid_t)atoi(argv[++i]);
            if (p > 0) return p;
            fprintf(stderr, "[main] invalid --pid value '%s'\n", argv[i]);
            return -1;
        }
    }
    // 2. Environment variable: GAME_PID=12345
    const char* env = getenv("GAME_PID");
    if (env && *env) {
        pid_t p = (pid_t)atoi(env);
        if (p > 0) return p;
    }
    return -1; // not specified - fall back to name search
}

// Everything the menu shows that is not a setting it can edit itself.
static Status menuStatus() {
    Status st;
    st.entityCount     = g_entityCount;
    st.aimTargetCnt    = g_aimTargetCnt;
    st.visVisibleCnt   = g_visVisibleCnt;
    st.visHiddenCnt    = g_visHiddenCnt;
    st.fps             = hud::frame.fps;
    st.trigOnTargetPx  = g_trigOnTargetPx;
    st.trigOnTargetTol = g_trigOnTargetTol;
    st.camFov          = g_camView.FOV;
    st.kmodOk          = g_mem.kmodOk;
    st.kmodFellBack    = g_mem.kmodFellBack;
    st.aimHeld         = g_aimHeld       ? 1 : 0;
    st.aimSuppressed   = g_aimSuppressed ? 1 : 0;
    st.aimKillPaused   = g_aimKillPaused ? 1 : 0;
    st.aimLostWaiting  = g_aimLostWaiting ? 1 : 0;
    st.aimInside       = g_aimInside     ? 1 : 0;
    st.visFieldOff     = (int8_t)g_visFieldOff;
    st.visFieldSure    = g_visFieldSure ? 1 : 0;
    st.visFrameMs      = g_visFrameMs;
    st.visBehindNear   = (int16_t)g_visBehindNear;
    st.visTolMs        = g_visTolMs;
    st.visWorldClock   = g_visWorldClock ? 1 : 0;
    st.visPhysXReady   = g_off.QueryObj_Pruner0 ? 1 : 0;
    st.visPhysXHits    = g_visPhysXHits;
    st.trigHeld        = g_trigHeld      ? 1 : 0;
    st.trigOnTarget    = g_trigOnTarget  ? 1 : 0;
    st.trigUsedMesh    = g_trigUsedMesh  ? 1 : 0;
    st.rapidOn         = fire::g_rapidFiring.load(std::memory_order_relaxed) ? 2
                       : fire::g_rapidOn.load(std::memory_order_relaxed)     ? 1 : 0;
    st.rapidHz         = fire::g_rapidHz.load(std::memory_order_relaxed);
    st.rapidCapHz      = fire::g_rapidCapHz.load(std::memory_order_relaxed);
    st.rapidLeft       = (uint8_t)fire::g_rapidLeft.load(std::memory_order_relaxed);
    st.rapidHand       = (uint8_t)fire::g_hand.load(std::memory_order_relaxed);
    st.aimHand         = (uint8_t)g_aimHand;
    st.bodyShown       = g_bodyShown;
    st.outlineTubes    = g_outlineTubes;
    st.bodyBuilt       = g_bodyBuilt;
    st.bodyRefused     = g_bodyRefused;
    st.visHave         = g_visHave       ? 1 : 0;
    st.haveLastRenderTime = g_off.Mesh_LastRenderTime ? 1 : 0;
    st.usingKmod       = g_mem.usingKmod()      ? 1 : 0;
    st.vmouseReady     = g_vmouse.ready()       ? 1 : 0;
    st.vmouseKernel    = g_vmouse.usingKernel() ? 1 : 0;
    return st;
}

// The button that works rapid fire, read for its thread.
//
// The right and the middle button are only looked at. The left one is the
// button being clicked, so the hand's own press has to be kept from the game
// for the clicks to be clicks at all: the kernel module does that for as long
// as it is asked, and says whether the button is held (SUITE_HOLD in
// kmod/suite_kmod.h). The asking stops the moment rapid fire is not wanted,
// which gives the button straight back for the menu and for anything else.
static bool rapidHeld(int button, bool wanted) {
    static bool   kept = false;         // the module is being asked for the left button
    static double triedAt = -1e9;
    int why = 0;
    if (button == 0) {
        why = (int)g_vmouse.canHold();
        if (why == 0 && wanted && !g_vmouse.puppetReady()) {
            // Not every pass: a pointer that cannot be made says so each time.
            const double now = fire::seconds();
            if (now - triedAt > 2.0) { triedAt = now; g_vmouse.openPuppet(); }
            if (!g_vmouse.puppetReady()) why = 3;
        }
    }
    fire::g_rapidLeft.store(why, std::memory_order_relaxed);
    if (button == 0 && wanted && why == 0) {
        kept = true;
        fire::g_leftKept.store(true, std::memory_order_relaxed);
        return g_vmouse.hold(true) == 1;
    }
    if (kept) {
        g_vmouse.hold(false);
        kept = false;
        fire::g_leftKept.store(false, std::memory_order_relaxed);
    }
    if (!wanted) return false;
    return button == 1 ? ovl::rmbDown() : button == 2 ? ovl::mmbDown() : false;
}

// A hold of rapid fire's button, written to rapid.log once it is over.
static void rapidTold(const fire::Told& t) {
    static const char* const kNames[] = { "left", "right", "middle" };
    char b[160];
    std::string s = kNames[std::clamp(t.ord.button, 0, 2)];
    snprintf(b, sizeof b, " held %.0f ms, %d click%s", t.held * 1000.0, t.clicks, t.clicks == 1 ? "" : "s");
    s += b;
    if (t.clicks > 0) {
        const int n = t.kept();
        s += t.clicks > n ? ", the last of them at" : " at";
        for (int i = 0; i < n; i++) { snprintf(b, sizeof b, " %.0f", t.at[i] * 1000.0); s += b; }
        s += " ms and down";
        for (int i = 0; i < n; i++) {
            if (t.down[i] < 0.0) { s += " ?"; continue; }
            snprintf(b, sizeof b, " %.0f", t.down[i] * 1000.0);
            s += b;
        }
        const double past = t.down[n - 1] < 0.0 ? 0.0 : t.at[n - 1] + t.down[n - 1] - t.held;
        snprintf(b, sizeof b, " ms; the last began %.0f ms before the button was let go",
                 (t.held - t.at[n - 1]) * 1000.0);
        s += b;
        if (past > 0.0) { snprintf(b, sizeof b, " and stayed down %.0f ms past it", past * 1000.0); s += b; }
    }
    if (t.bounces > 0) {
        snprintf(b, sizeof b, "; the button bounced %d time%s and was not believed",
                 t.bounces, t.bounces == 1 ? "" : "s");
        s += b;
    }
    snprintf(b, sizeof b, "  [%.1f a second, %+.0f to %+.0f ms, ", t.ord.rate,
             std::min(t.ord.delayA, t.ord.delayB) * 1000.0, std::max(t.ord.delayA, t.ord.delayB) * 1000.0);
    s += b;
    if (t.ord.startSec > 0.0) { snprintf(b, sizeof b, "the first after %.0f ms, ", t.ord.startSec * 1000.0); s += b; }
    snprintf(b, sizeof b, "a half %.0f ms, slowest look %.1f ms]", t.half * 1000.0, t.slowest * 1000.0);
    s += b;
    g_fireLog.say("%s", s.c_str());
}

// What our character holds, for rapid fire and the aim kept to the main
// weapon: read by rapid fire's thread every turn and by the draw loop every
// frame, so that a switch is seen the moment it begins. Four reads a look.
static fire::Hand inHand() {
    if (!g_off.ADiscoveryCharacter_Inventory || !g_off.Inventory_EquippedSlot || !g_off.Inventory_TargetSlot
        || !g_off.Inventory_EquipState || !g_off.Inventory_MainSlotPlusOne)
        return fire::kHandAny;
    const uintptr_t pawn = g_localPawn.load(std::memory_order_relaxed);
    const uintptr_t inv = pawn ? g_mem.readPtr(pawn + g_off.ADiscoveryCharacter_Inventory) : 0;
    uint32_t slot = 0, target = 0, state = 0;
    const bool read = inv && !(inv & 7)
                   && g_mem.read_raw(inv + g_off.Inventory_EquippedSlot, &slot, sizeof slot)
                   && g_mem.read_raw(inv + g_off.Inventory_TargetSlot, &target, sizeof target)
                   && g_mem.read_raw(inv + g_off.Inventory_EquipState, &state, sizeof state);
    return fire::handOf(read, slot, target, state, g_off.Inventory_MainSlotPlusOne - 1);
}

// Rapid fire's clicks, on a thread of their own: see fire.hpp.
static void rapidThread() {
    fire::run(rapidHeld, [] { return (bool)g_running; }, rapidTold, inHand);
    // the left button is never left kept by a thread that has gone
    rapidHeld(-1, false);
}

// Enemy positions relative to the local player, plus which way it is facing.
// Squadmates are deliberately absent: the sonar is for what you cannot see.
// Spectators too: there is nobody there to see.
static void renderSonar() {
    SonarFrame f;
    {
        std::lock_guard<std::mutex> lk(g_camMtx);
        f.yaw = (float)g_camView.Rotation.Yaw;
    }
    FVector me;
    {
        std::lock_guard<std::mutex> lk(g_camMtx);
        me = g_camView.Location;
    }
    {
        std::lock_guard<std::mutex> lk(g_entityMtx);
        for (int i = 0; i < g_entityCount && f.count < kSharedBlips; i++) {
            const EntityData& e = g_entities[i];
            if (!e.valid || e.isSelf || e.isTeammate || e.isSpectator) continue;
            SonarBlip& b = f.blips[f.count++];
            b.dx    = (float)(e.origin.X - me.X);
            b.dy    = (float)(e.origin.Y - me.Y);
            b.squad = e.squadIdx;
            b.cls   = classFromMaxHealth(e.maxHealth);
        }
    }
    drawSonar(f);
}

int main(int argc, char* argv[]) {
    signal(SIGINT,  sigHandler);
    signal(SIGTERM, sigHandler);
    signal(SIGPIPE, SIG_IGN);

    printf("=== Umbra %s - external overlay for THE FINALS (Linux) ===\n"
           "    Copyright (C) 2026 Ymsniper. GPLv2, no warranty.\n\n",
           kUmbraVersion);
    if (!loadOffsets()) {
        printf("[offsets] offsets.cfg not found next to the binary or one level up.\n"
               "          It carries every game offset; the tool cannot run without it.\n");
        return 1;
    }
    if (!offsetsSane()) {
        printf("[offsets] offsets.cfg is present but incomplete (see above).\n"
               "          Re-derive it with the updater and copy it back here.\n");
        return 1;
    }
    loadSettings();   // menu preferences from the last run

    // 1. Attach to process
    pid_t forced_pid = parseForcedPID(argc, argv);
    auto tryAttach = [&]() -> bool {
        if (forced_pid > 0)
            return g_mem.initByPID(forced_pid, gameNameIn(forced_pid));
        for (const char* n : kGameNames)
            if (g_mem.init(n, n)) return true;
        return false;
    };

    if (!tryAttach()) {
        if (forced_pid > 0) {
            printf("[main] PID %d: the game's image was not found in its maps.\n", forced_pid);
            printf("[main] Is the game running and is the PID correct?\n");
            return 1;
        }
        printf("[main] Waiting for %s or %s ...\n", kGameNames[0], kGameNames[1]);
        printf("[main] Under Proton/Wine, use --pid or GAME_PID= if this loops forever.\n");
        printf("[main]   grep -rlE 'Discovery(-d)?\\.exe' /proc/*/maps 2>/dev/null | head -5\n");
        while (g_running && !tryAttach())
            std::this_thread::sleep_for(std::chrono::seconds(2));
        if (!g_running) return 1;
    }

    // Virtual pointer for aim assist. A SEPARATE device, so the real mouse keeps
    // working and its movement sums with ours - the assist can be fought.
    uintptr_t GWorld = 0;          // unused at runtime; reader ignores it
    const char* noMouse = std::getenv("UMBRA_NO_MOUSE");
    const bool mouseEnabled = !(noMouse && std::strcmp(noMouse, "1") == 0);
    if (mouseEnabled) {
        g_vmouse.open();
    } else {
        printf("[input] passive mode: mouse device and input workers disabled\n");
    }
    // One left button for the triggerbot and rapid fire. While the hand's own
    // is being kept by the module a click goes out through the second pointer,
    // and a release always goes the way its press went.
    fire::g_button.bind([](bool down) {
        static bool puppet = false;
        if (down) puppet = fire::g_leftKept.load(std::memory_order_relaxed)
                        && g_vmouse.puppetReady();
        if (puppet) g_vmouse.pressPuppet(down);
        else        g_vmouse.press(down);
    });

    const bool haveX11 = ovl::init();

    // Start the workers before entering the eframe event loop.
    std::thread reader(readerThread, GWorld);
    std::thread rapid;
    if (mouseEnabled) rapid = std::thread(rapidThread);

    unsigned long frames = 0;
    bool menuVisible = false;
    Shortcut insert, end, home, mark;
    SettingsSave autosave(settingsFingerprint());
    const bool overlayOk = haveX11 && hud::run(g_mem.pid, [](hud::Bounds* b) {
        return ovl::gameRect(g_mem.pid, b->x, b->y, b->width, b->height, b->sibling, b->client);
    }, [&] {
        if (!g_running) return false;
        ++frames;
        {
            menuVisible = hud::frame.interactive;
            const bool focused = hud::frame.shortcuts;
            auto pressed = [&](Shortcut& shortcut, int key) {
                return shortcut.pressed(focused, focused && ovl::keyDown(key));
            };
            if (pressed(insert, ovl::KeyInsert)) {
                menuVisible = !menuVisible;
                if (!hud::hud_input(hud::frame.canvas, menuVisible)) menuVisible = false;
            }
            if (pressed(end, ovl::KeyEnd)) g_running = false;
            if (pressed(home, ovl::KeyHome)) {
                g_aimEnabled = !g_aimEnabled;
                printf("[aim] %s (HOME)\n", g_aimEnabled ? "ENABLED" : "disabled");
            }

            // PAGE DOWN bookmarks the moment in vis.log, with what every
            // player's stamps read then, for a verdict that looked wrong; and
            // in rapid.log, for a shot that should not have come.
            if (pressed(mark, ovl::KeyPageDown)) {
                g_visMarkSeq.fetch_add(1, std::memory_order_relaxed);
                if (g_rapidEnabled) g_fireLog.say("PAGE DOWN");
            }

            // Rapid fire's clicks would read here as the fire button going
            // down and up many times a second, and an aim that pulls while it
            // is held would stutter with them. It is one long press; and when
            // the left button works it, the hand's own press is one the server
            // never sees, so it is taken from rapid fire's word for it.
            const bool lmb = ovl::lmbDown()
                          || fire::g_rapidFiring.load(std::memory_order_relaxed)
                          || (g_rapidButton == 0
                              && fire::g_rapidOn.load(std::memory_order_relaxed));
            const bool rmb = ovl::rmbDown();
            g_lmbHeld  = lmb;
            // While the menu is up the mouse is the menu's: a click on a slider
            // must not pull the aim or fire the trigger, and the aim must not
            // drag away the pointer that is working the menu. Both come back
            // the moment it closes. The buttons are still followed above, so
            // closing the menu on a held one is not a fresh press.
            const bool forGame = !menuVisible;
            g_aimHeld  = forGame && ((g_aimButton == 1) ? lmb
                                   : (g_aimButton == 2) ? (lmb || rmb)
                                                        : rmb);  // RMB = ADS default
            // The aim's own look at the hand, on the frame it decides on:
            // rapid fire's thread does not look while its box is unticked,
            // and only every 50 ms while it is off. Taken whenever this box
            // is ticked, so that the menu can say what the aim would do.
            g_aimHand = g_aimMainOnly ? (int)inHand() : (int)fire::kHandAny;
            // The triggerbot takes RMB held or no button at all, deliberately
            // fewer choices than the aimbot.
            g_trigHeld = forGame && ((g_trigButton == 1) ? true : rmb);

            // Rapid fire is only told its settings here. It stands down for
            // the menu too: its clicks would land on whatever the pointer is
            // over.
            {
                fire::Orders o;
                o.enabled  = g_rapidEnabled && g_vmouse.ready();
                o.clear    = forGame;
                o.button   = g_rapidButton;
                o.rate     = g_rapidRate;
                o.startSec = g_rapidStart ? g_rapidStartMs * 0.001 : 0.0;
                o.delayA   = g_rapidDelayFrom * 0.001;
                o.delayB   = g_rapidDelayTo * 0.001;
                o.frameSec = g_visFrameMs * 0.001;
                o.rest.on    = g_rapidAimRest;
                o.rest.offA  = g_rapidRestOffFrom * 0.001;
                o.rest.offB  = g_rapidRestOffTo * 0.001;
                o.rest.lead  = g_rapidRestLeadMs * 0.001;
                o.rest.leadA = g_rapidRestLeadFrom * 0.001;
                o.rest.leadB = g_rapidRestLeadTo * 0.001;
                o.mainOnly   = g_rapidMainOnly;
                fire::g_orders.set(o);
            }

            // Quick scope. The shot releases the aim; it comes back on the next
            // ADS press, or after the restore delay if one is set.
            {
                static bool prevLmb = false, prevAim = false;
                static std::chrono::steady_clock::time_point firedAt;
                // aim and fire must be different buttons; see the menu note
                if (g_aimQuickScope && g_aimButton == 0) {
                    if (lmb && !prevLmb && g_aimHeld) {
                        g_aimSuppressed = true;
                        firedAt = std::chrono::steady_clock::now();
                    }
                    if (g_aimSuppressed) {
                        if (g_aimHeld && !prevAim) {
                            g_aimSuppressed = false;      // fresh ADS press
                        } else if (g_aimQuickRestoreMs > 0) {
                            const auto ms = std::chrono::duration_cast<
                                std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - firedAt).count();
                            if (ms >= g_aimQuickRestoreMs) g_aimSuppressed = false;
                        }
                    }
                } else {
                    g_aimSuppressed = false;
                }
                prevLmb = lmb; prevAim = g_aimHeld;
            }

            // Pause after a kill. renderFrame starts it when the aim's target
            // dies; a fresh press of the aim button ends it, and so does the
            // delay if one is set.
            {
                static bool prevAim = false;
                if (!g_aimKillPause) {
                    g_aimKillPaused = false;
                } else if (g_aimKillPaused) {
                    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - g_aimKillAt).count();
                    if ((g_aimHeld && !prevAim) ||
                        (g_aimKillRestoreMs > 0 && ms >= g_aimKillRestoreMs))
                        g_aimKillPaused = false;
                }
                prevAim = g_aimHeld;
            }

        }

        if (!autosave.update(settingsFingerprint(), std::chrono::steady_clock::now(),
                             [] { return saveSettings(); }))
            fprintf(stderr, "[settings] save failed, retrying in three seconds\n");

        if (hud::frame.canvas) {
            renderFrame();
            if (g_sonarEnabled) renderSonar();
            if (menuVisible) {
                drawSettingsPanel(menuStatus());
            }
        }
        return (bool)g_running;
    });

    printf("[loop] exited after %lu frames\n", frames);

    // Cleanup
    g_running = false;
    if (reader.joinable()) reader.join();
    if (rapid.joinable()) rapid.join();
    body::shutdown();        // a mesh mid-read must finish before memory goes
    const bool saved = saveSettings();
    if (!saved) fprintf(stderr, "[settings] could not save settings on exit\n");
    ovl::shutdown();

    if (g_mem.usingKmod())
        printf("[mem] kernel backend: %llu reads via module, %llu fell back to pvr\n",
               (unsigned long long)g_mem.kmodOk,
               (unsigned long long)g_mem.kmodFellBack);
    else
        printf("[mem] backend was process_vm_readv the whole run (no module)\n");

    if (overlayOk && saved) printf("[main] clean exit.\n");
    return overlayOk && saved ? 0 : 1;
}
