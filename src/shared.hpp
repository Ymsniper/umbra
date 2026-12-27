#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Menu status and sonar data consumed on the overlay thread.
#include "global.hpp"
#include "settings.hpp"
#include <cstdint>

inline constexpr int      kSharedBlips   = 64;

// One enemy on the sonar. The offset is in world units from the local player,
// unrotated: the sonar turns it into screen space itself, so the reader does
// not have to know how the sonar is oriented or scaled.
struct SonarBlip {
    float   dx = 0.f, dy = 0.f;
    int32_t squad = -1;
    uint8_t cls   = 3;       // 0 light, 1 medium, 2 heavy, 3 unknown
};

struct SonarFrame {
    float   yaw   = 0.f;     // where the local player is facing, degrees
    int32_t count = 0;
    SonarBlip blips[kSharedBlips];
};

// The class whose total is nearest (kClassMaxHealth), so a health buff or a
// class that is not one of the three still lands on something sensible.
inline uint8_t classFromMaxHealth(double maxHp) {
    if (maxHp < 50.0) return 3;
    uint8_t best = 3;
    double bestErr = 1e18;
    for (uint8_t i = 0; i < 3; i++) {
        const double t = kClassMaxHealth[i];
        const double err = maxHp > t ? maxHp - t : t - maxHp;
        if (err < bestErr) { bestErr = err; best = i; }
    }
    return best;
}

// Everything the menu shows that is not itself a setting.
struct Status {
    int32_t  entityCount    = 0;
    int32_t  aimTargetCnt   = 0;
    int32_t  visVisibleCnt  = 0;
    int32_t  visHiddenCnt   = 0;
    int32_t  fps            = 0;
    float    trigOnTargetPx = 0.f;
    float    trigOnTargetTol= 0.f;
    float    camFov         = 0.f;
    float    visFrameMs     = 0.f;
    int16_t  visBehindNear  = -1;   // % drawn while behind you, within 50 m
    float    visTolMs       = 0.f;
    uint8_t  visWorldClock  = 0;
    uint8_t  visPhysXReady  = 0;      // 1 when offsets.cfg can reach the PhysX query scene
    int32_t  visPhysXHits   = 0;      // players PhysX had a ray result for this pass
    uint64_t kmodOk         = 0;
    uint64_t kmodFellBack   = 0;
    uint8_t  aimHeld        = 0;
    uint8_t  aimSuppressed  = 0;
    uint8_t  aimKillPaused  = 0;
    uint8_t  aimLostWaiting = 0;
    uint8_t  aimInside      = 0;    // on a whole part, and left alone
    uint8_t  aimHand        = 0;    // what the hand held this frame, kept to the main weapon: see fire::Hand
    int8_t   visFieldOff    = 0;
    uint8_t  visFieldSure   = 0;
    uint8_t  trigHeld       = 0;
    uint8_t  trigOnTarget   = 0;
    uint8_t  trigUsedMesh   = 0;
    uint8_t  rapidOn        = 0;    // 1 its button is held, 2 and it is clicking
    float    rapidHz        = 0.f;  // the rate in use
    float    rapidCapHz     = 0.f;  // the most the game's frames allow
    uint8_t  rapidLeft      = 0;    // why the left button cannot work it: see fire::g_rapidLeft
    uint8_t  rapidHand      = 0;    // what the hand held at the last look: see fire::Hand
    int32_t  bodyShown      = 0;
    int32_t  outlineTubes   = 0;
    int32_t  bodyBuilt      = 0;
    int32_t  bodyRefused    = 0;
    uint8_t  visHave        = 0;
    uint8_t  haveLastRenderTime = 0;
    uint8_t  usingKmod      = 0;
    uint8_t  vmouseReady    = 0;
    uint8_t  vmouseKernel   = 0;
};
