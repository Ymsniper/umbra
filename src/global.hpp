#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// State shared between the reader and render threads, and the
// runtime values the menu edits.
#include "structs.hpp"
#include "visibility.hpp"
#include <cstdint>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

// Each class's total health, Light, Medium and Heavy, as the game's balance
// sets them. They move with balance patches, so they are kept here alone.
inline constexpr double kClassMaxHealth[3] = {175.0, 250.0, 325.0};

struct EntityData {
    bool      valid       = false;
    // Head/feet in world space, from the skeleton. The bone array is
    // parent-relative, so only ROOT-PARENTED bones are usable without the
    // hierarchy - the head bone is one (large on-axis translation).
    bool      hasSkeleton = false;
    // Collision-capsule half height, straight from the game. Exact per class,
    // so the box needs no per-rig guessing. 0 = unavailable.
    float     capsuleHalf = 0.f;
    // The collision capsule's radius, which the engine keeps in the four bytes
    // after its half-height. The game's own statement of how wide this class is.
    float     capsuleRadius = 0.f;
    FVector   headWorld;
    FVector   feetWorld;
    // The player state's address: the same player for the whole match, across
    // respawns, so anything drawn over time can follow one player.
    uintptr_t id          = 0;
    uintptr_t pawn        = 0;   // this frame's body, for reading what it owns later in the frame
    bool      isSelf      = false;
    bool      isTeammate  = false;   // same SquadIndex as the local player
    // In the player list with no health on its pawn, or with the game's own
    // spectator flag. The game never draws it and nothing can hit it.
    bool      isSpectator = false;

    FVector   origin;   // world-space root location
    double    health    = 0.0;
    double    maxHealth = 100.0;
    int       squadIdx  = -1;
    std::string name;

    bool    hasHeadJoint = false;
    FVector headJoint{};
    bool    hasRig    = false;
    FVector boneHead{}, boneChest{}, bonePelvis{}, boneFeet{};
    float   eyeHeight = 0.f;
    // UPrimitiveComponent::LastRenderTime for this player's mesh, and the
    // verdict derived from it. `visible` is only meaningful when the offset has
    // been derived; with the offset 0 it stays true so nothing is filtered out.
    float   lastRenderTime = 0.f;   // the stamp being believed, engine seconds
    vis::Sample renderStamps{};     // and its neighbours, for deciding which
    bool    visible   = true;
    FVector velocity{};
    int     rigCount  = 0;
    FVector rigBones[128] = {};
    const void* rig   = nullptr;      // const skel::Rig*
    uintptr_t mesh    = 0;            // the mesh component the stamps were read from
    // A Light turned into a prop: the static mesh of its own that is drawn in
    // place of its skeleton, and that mesh's box, an origin and a half size.
    uintptr_t prop    = 0;
    FVector   propAt{}, propHalf{};
    // And for the log, what of the body was in the renderer then: its own
    // mesh, and how many other meshes of its class; and how long, in seconds,
    // its own mesh had been out of the renderer.
    bool      propOwnMesh = false;
    int       propParts   = 0;
    float     propOutFor  = 0.f;
    // Meshes of its own mesh's class that draw the body while that mesh is
    // hidden, as some skins do: how many, 0 when the mesh draws it itself.
    int       drawnParts = 0;

    // Cached screen projections (filled by render side)
    Vec2    screenBones[80] = {};
    Vec2    screenOrigin = {};
    bool    onScreen    = false;

    float   distance    = 0.f; // metres (divide UE units by 100)
};

// Globals
inline constexpr int kMaxEntities = 64;

inline std::mutex       g_entityMtx;
inline EntityData       g_entities[kMaxEntities];
inline int              g_entityCount = 0;
inline uint64_t         g_entityGen   = 0;   // bumped with every list published

inline ViewInfo         g_camView;    // camera snapshot (reader side writes)
inline std::mutex       g_camMtx;

inline std::atomic<bool> g_running { true };

// Feature flags (toggled at runtime)
inline bool g_espBoxes      = true;
inline bool g_espSnaplines  = false;  // line from screen bottom to each target
// From the crosshair to the middle of the box instead. The off-screen pins point
// along the same projection from the same place, so each sits on its line.
inline bool g_espSnapCenter = false;
inline bool g_espBones      = false;
inline bool g_espHealth     = true;
inline bool g_espName       = true;
inline bool g_espDistance   = true;
inline bool g_espTeamColor  = true;   // different color for same squad
inline bool g_espTeammates  = false;  // draw squadmates too (off = enemies only)
inline bool g_espSelf       = false;  // draw a box on yourself
// The sonar and the off-screen pins never show spectators; the ESP when asked.
inline bool g_espSpectators = false;
inline int  g_espAlpha      = 170;    // opacity of boxes and lines (0-255).
inline float g_boxHeadroom  = 0.07f;
// Outline width in pixels for boxes, bones and snaplines.
inline float g_espThickness = 2.0f;
// Floor on the drawn box height, in pixels. 0 keeps true perspective, so a
// target twice as far is drawn half as tall. Above 0, every target past that
// range comes out the same size, which trades the depth cue for legibility.
inline float g_boxMinPx     = 0.f;
// Label height in pixels. The font atlas is rasterised once and scaled, so
// this is free to change at runtime.
inline float g_espTextSize  = 13.f;

// ── aim assist
inline bool  g_aimEnabled   = false;  // master toggle (hotkey + menu)
inline bool  g_aimHeld      = false;  // set by the X11 poll: fire button down
inline int   g_aimButton    = 0;      // 0 = RMB (ADS), 1 = LMB, 2 = either
inline int   g_aimBone      = 1;      // 0 head, 1 chest, 2 body, 3 legs, 4 whole body
// The chosen part's whole shape rather than a point on it: the crosshair is
// left alone while it is on the part, and pulled back in by the shortest way
// once it is off. The whole body is always aimed at this way, having no one
// point to aim at.
inline bool  g_aimZone      = false;
inline float g_aimZoneDepth = 0.5f;   // how far in before it lets go, of the way to the middle
inline bool  g_aimLegs      = true;   // the whole body takes in the legs
inline bool  g_aimInside    = false;  // runtime: on the part, and left alone
inline float g_aimSmooth    = 1.2f;   // 1 = instant snap, higher = slower pull
inline float g_aimFovPx     = 301.f;  // only engage within N px of the crosshair
inline float g_aimMaxDist   = 111.f;  // metres
inline bool  g_aimIgnoreSpectators = true;   // aim and trigger pass over them
inline int   g_aimTargetCnt = 0;      // diagnostics for the menu

inline float g_aimHeadLift  = 0.045f;

// ── the skeleton, as ONE feature
inline bool  g_espSkeleton  = false;
// A Light turned into a prop is drawn as the prop, its box marked with a
// circle; with this on, as the player it is, skeleton and all, with no circle.
inline bool  g_espPropSkeleton = false;
// The body's own silhouette, traced from its mesh (body.hpp, outline.hpp).
inline bool  g_espOutline      = false;
inline float g_espOutlineWidth = 2.0f;   // the band's width in pixels
inline int   g_espOutlineFill  = 40;     // how much colour shows inside, of 255
inline int   g_outlineTubes    = 0;      // runtime: players outlined from tubes
// and not for normal use. See render.hpp.
inline float g_aimTargetBias = 1.0f;
// How much a player's health left counts toward taking them, against the
// crosshair-or-distance score: 0 not at all, 1 as much as that whole score.
// Health left, not a share of it: it is the shots still needed that matter.
inline float g_aimWeakBias   = 0.0f;

inline bool  g_aimSticky     = true;
inline float g_aimStickiness = 1.35f;   // challenger must be this much better
inline int   g_aimLockedIdx  = -1;      // runtime, not a setting
// Which player the aim is holding, by the player itself rather than by its
// place in the list. The list is rebuilt every frame and its order changes
// whenever anyone is dropped from it, so a slot is not a player: holding one by
// slot quietly starts holding whoever moved into it.
inline uintptr_t g_aimLockedId = 0;

inline bool  g_aimDistFov    = true;
// Draw the aim FOV as a ring around the crosshair. The radius is a number in
// the menu and a guess in play; showing it makes the setting concrete.
inline bool  g_aimShowFov     = false;

inline int   g_aimSmoothMode = 0;   // 0 divisor, 1 inertia
inline float g_aimInertia    = 0.40f;
inline float g_aimInertiaAccX = 0.f, g_aimInertiaAccY = 0.f;   // runtime

inline float g_aimHeadFwd   = 0.020f;
inline float g_aimHeadUp    = 0.020f;

// ── triggerbot
inline bool  g_trigEnabled     = false;
inline int   g_trigButton      = 0;      // 0 = RMB held, 1 = always (no button)
inline bool  g_trigHeld        = false;  // runtime: button state from the poll
inline float g_trigForgiveness = 3.0f;   // px tolerance; sensitive slider
inline int   g_trigActivateMs  = 0;      // ms after the button is HELD before the
                                         // triggerbot arms (so ADS doesn't insta-fire)
inline int   g_trigDelayMs     = 0;      // ms ON-TARGET before firing (humanize)
inline int   g_trigHoldMs      = 25;     // how long the click is held
inline int   g_trigCooldownMs  = 45;     // min ms between shots (rate limit)

// ── rapid fire: clicks while the right button is held, see fire.hpp
inline bool  g_rapidEnabled    = false;
inline int   g_rapidButton     = 0;      // held to fire: 0 = left mouse, 1 = right, 2 = middle
inline float g_rapidRate       = 10.f;   // clicks a second asked for
inline bool  g_rapidStart      = false;  // wait before the first click of a hold,
inline int   g_rapidStartMs    = 150;    // this long: the same every time
inline int   g_rapidDelayFrom  = -10;    // ms each click comes off the rate, picked at
inline int   g_rapidDelayTo    = 15;     // random between the two; negative is earlier
// Only while the main weapon is out, once offsets.cfg can say what is in the
// hand (fire::Hand). Off, it clicks for anything held, gadgets too.
inline bool  g_rapidMainOnly   = true;
// The aim lets go at each of rapid fire's shots and is taken up again before
// the next: see fire::Rest. Whatever button the aim itself is on.
inline bool  g_rapidAimRest      = false;
inline int   g_rapidRestOffFrom  = 0;    // ms after the shot that it lets go, picked between
inline int   g_rapidRestOffTo    = 10;   //   the two; negative is before the shot
inline int   g_rapidRestLeadMs   = 40;   // ms before the next shot that it is taken up again,
inline int   g_rapidRestLeadFrom = -10;  //   moved by a pick between these two: negative
inline int   g_rapidRestLeadTo   = 10;   //   is earlier
// Our own pawn as the reader last found it, 0 while there is none: rapid
// fire's thread and the aim look through it at what is in the hand, each on
// its own clock.
inline std::atomic<uintptr_t> g_localPawn{ 0 };
// already fires at the exact bone the aimbot targets.
inline bool  g_aimPredict   = true;
inline float g_aimLeadMs    = 35.f;    // ms of lead; ~ reader + present latency
// How fast the shot flies, metres a second, so a moving player is also led
// by the time it takes to get there. 0 is a shot that arrives at once.
inline float g_aimShotSpeed = 0.f;

// QUICK SCOPE. A sniper's recoil is part of aiming it, and an assist that keeps
// pulling through the shot fights that. With this on, firing hands control back
// immediately; the aim re-arms on the next ADS press, or after a delay if set.
// CURVED PULL. A straight line to the target is the shape no human produces;
// detectors key on it. Adding a perpendicular component to the delta makes the
// path arc instead, which is the "spiral aim" of Witschel & Wressnegger,
// EuroSec 2020. Orthogonal to the smoothing: this sets the SHAPE of the path,
// smoothing still sets the RATE, so it layers over either mode.
inline bool  g_aimCurve       = false;
// Each divisor rotates one axis of the delta into the OTHER axis, so the name
// of the axis it is scaled from is not the axis it deflects. Smaller = wider.
inline float g_aimCurveX      = 1.30f;   // sideways travel bows the path up/down
inline float g_aimCurveY      = 3.90f;   // up/down travel bows it sideways
inline bool  g_aimCurveAbove  = true;    // arc above the straight line, or below
inline bool  g_aimCurveRandom = false;   // or either, picked as each pull starts
inline float g_aimCurveJitter = 1.0f;    // per-frame variation, percent
// A hand's wander, shake and push noise on the pull, and a first reach that
// falls short or runs past and is corrected: see hand.hpp. The amount scales
// the noise from the amounts a hand was measured at.
inline bool  g_aimNoise       = false;
inline float g_aimNoiseAmt    = 1.0f;
inline bool  g_aimReach       = false;

inline bool  g_aimQuickScope     = false;
inline int   g_aimQuickRestoreMs = 0;      // 0 = only on the next ADS press
inline bool  g_lmbHeld           = false;  // runtime: fire button, polled
inline bool  g_aimSuppressed     = false;  // runtime: released by the shot
// Pause after a kill: once the player the aim is pulling onto dies, the aim
// stops instead of moving on to whoever is next, until its button is pressed
// again, or until the delay runs out if one is set.
inline bool  g_aimKillPause      = false;
inline int   g_aimKillRestoreMs  = 0;      // 0 = only on the next press
inline bool  g_aimKillPaused     = false;  // runtime: paused by a kill
inline std::chrono::steady_clock::time_point g_aimKillAt{};   // runtime
// Wait when the target goes behind cover: the player the aim is pulling onto
// steps out of sight, and instead of swinging onto whoever is next the aim
// holds still this long, in case they come straight back out.
inline bool  g_aimLostWait       = false;
inline int   g_aimLostWaitMs     = 300;
inline bool  g_aimLostWaiting    = false;  // runtime: holding for a target behind cover
// Only while the main weapon is out, once offsets.cfg can say what is in the
// hand (fire::Hand): a gadget is thrown or placed where the hand points it,
// and an aim pulling the view meanwhile puts it somewhere else.
inline bool  g_aimMainOnly       = false;
inline int   g_aimHand           = 0;      // runtime: the fire::Hand this frame looked at
inline bool  g_trigSkeleton    = false;
inline int   g_trigSkelPart    = 0;      // 0 head, 1 chest, 2 body, 3 legs, 4 ALL body
inline bool  g_trigOnTarget    = false;  // runtime: is the crosshair on target now

// ── visibility (UPrimitiveComponent::LastRenderTime)
inline bool   g_visHave        = false;  // offset present AND calibrated
inline float  g_visMaxSeen     = 0.f;    // highest LastRenderTime observed
inline double g_visMaxWall     = 0.0;
// How stale a stamp may be before a player counts as hidden. It used to have
// to cover for a drifting clock as well as for the engine, which is why it was
// most of a tenth of a second; now it only has to cover the frame or two
// between the engine drawing and this reading the result.
inline float  g_visTolerance   = 0.05f;  // seconds of slack before "hidden"
// The game's own frame, from the world when it can be read and from how far the
// stamps jump when it cannot. Two of these is the least slack the verdict takes.
inline float  g_visFrameMs     = 0.f;
inline float  g_visTolMs       = 0.f;    // the slack actually used, setting or floor
// The overlay's size, which the reader needs to know how wide the view is.
inline std::atomic<int> g_viewW{0}, g_viewH{0};
inline int    g_visOutOfView   = 0;      // runtime: fresh stamps on players out of view
inline int    g_visBehindNear  = -1;     // runtime: % of readings of players behind you within 50 m
                                         // that were drawn, over the last half minute; -1 too few
inline bool   g_visWorldClock  = false;  // timed by the world's own clock
inline std::atomic<uint32_t> g_visMarkSeq{ 0 };   // PAGE DOWN presses, for vis.log
inline int    g_visFieldOff    = 0;      // runtime: which stamp is being read
inline bool   g_visFieldSure   = false;
inline int    g_visVisibleCnt  = 0;      // diagnostics for the menu
inline int    g_visHiddenCnt   = 0;
inline bool   g_aimVisibleOnly = false;  // aimbot: skip players behind cover
inline bool   g_trigVisibleOnly= false;  // trigger: hold fire on hidden players
inline int    g_visStyle       = 1;
inline int    g_visDimAlpha    = 60;      // alpha for players you cannot hit
inline float  g_visXThick      = 2.5f;    // stroke width of the "behind cover" X
// The line of sight against the level's solid pieces. A stamp says the game
// drew a player, which it does through its cull box for a while after they
// PhysX line-of-sight: when QueryObj_Pruner0 is in the cfg, raycast through
// the game's own collision shapes and let the result override the stamp
// verdict. The stamp is kept as a fast first pass; PhysX takes over on the
// frames a cached ray is ready.
inline bool   g_visPhysX       = true;
inline int    g_visPhysXHits   = 0;        // runtime: players PhysX had a ray result for this pass
inline float g_trigSizeScale   = 1.0f;   // 0 = pure pixels, 1 = true part size
// FLOOR. Size-scaling is right in principle but collapses at range: a head 8 px
// tall gives 8*0.06 = 0.48 px of tolerance, finer than the projection's own
// jitter, so far shots can never land. Never go stricter than this many pixels.
inline float g_trigMinTol      = 2.0f;
inline float g_trigOnTargetTol = 0.f;    // runtime: the tolerance used this frame
inline float g_trigOnTargetPx  = 0.f;    // runtime: measured offset this frame
// Test the shot against the body's own mesh when it has been read, and against
// the tubes only when it has not.
inline bool  g_trigMesh        = true;
inline bool  g_trigUsedMesh    = false;  // runtime: the last test was the mesh
inline int   g_bodyShown       = 0;      // runtime: players posed this frame
inline int   g_bodyBuilt       = 0;      // runtime: meshes read
inline int   g_bodyRefused     = 0;      // runtime: meshes that did not fit

// ── sonar: a live top-down view of where the enemies are, in a window of its
// own so it can sit anywhere, including on a second screen.
inline bool  g_sonarEnabled = false;
inline float g_sonarRange   = 60.f;    // metres from the centre to the rim
inline int   g_sonarAlpha   = 200;     // opacity of the whole window
inline bool  g_sonarLetters = true;    // H/M/L rather than plain dots
inline bool  g_sonarRings   = true;    // range rings and the cross
inline bool  g_sonarLock    = false;   // stop the mouse moving or resizing it
inline float g_sonarX = 60.f, g_sonarY = 60.f;
inline float g_sonarW = 260.f, g_sonarH = 260.f;

// ── off-screen indicators: a pin for each player the ESP cannot show, on a ring
// around the crosshair or along the window's edge, pointing the way they are.
// The radius slider's top. From there on the pins run along the window's edge.
inline constexpr float kOofRadiusEdge = 1200.f;
inline bool  g_oofEnabled    = true;
inline float g_oofRadius     = kOofRadiusEdge;   // ring radius around the crosshair, px
inline float g_oofSize       = 20.f;    // pin radius up close, px
inline float g_oofMaxDist    = 40.f;    // metres; nobody further gets a pin
inline bool  g_oofScaleDist  = true;    // far pins drawn smaller
inline int   g_oofAlpha      = 155;     // opacity of everything the pins draw
inline int   g_oofFarAlpha   = 140;     // share of that left at the max distance, of 255
inline bool  g_oofLetters    = true;    // L / M / H inside the pin
inline bool  g_oofDistance   = true;    // distance behind the pin
inline bool  g_oofHeight     = true;    // a marker for players well above or below
inline float g_oofHeightM    = 4.f;     // metres of height difference that counts
inline bool  g_oofHealth     = true;    // health as a band around the pin
inline bool  g_oofTeammates  = false;
// Close-range warning: the pin flickers neon green inside this distance, faster
// the closer they get.
inline bool  g_oofFlash      = true;
inline float g_oofFlashDist  = 30.f;    // metres
inline float g_oofFlashMinHz = 0.8f;    // at the edge of that distance
inline float g_oofFlashMaxHz = 14.9f;   // point blank

// ── menu window (size and opacity, both persisted)
inline int   g_menuAlpha = 225;   // background opacity of the settings window
inline float g_menuW = 300.f;
inline float g_menuH = 320.f;

inline constexpr float kHeadHalf     = 0.06f;   // joint -> centre of the skull
inline constexpr float kHeadCapsuleT = 0.892f;  // measured eye height, as a fraction

// ── aim debug, for the menu
inline bool  g_aimDebug     = false;  // draw the aim point and its source
inline int   g_aimSkelCnt   = 0;      // targets in range WITH a skeleton
inline int   g_aimNoSkelCnt = 0;      // targets in range WITHOUT one
inline bool  g_aimLockSkel  = false;  // is the CURRENT lock using bone data?
inline float g_aimLockPx    = 0.f;    // pixels from crosshair to the aim point
inline Vec2  g_aimLockPt    = {};     // where it is aiming, in screen space
inline float g_aimLockDist  = 0.f;    // metres to the locked target
inline float g_maxEspDist   = 300.f; // metres
// Camera FOV. PlayerCameraManager reads NULL on this build so the real POV FOV
// is unreachable; the camera is derived from ControlRotation + BaseEyeHeight
// instead. Match this to your in-game FOV setting or the ESP will drift.
inline float g_fov          = 90.f;
// g_fovScale lives in structs.hpp (used by worldToScreen there).

