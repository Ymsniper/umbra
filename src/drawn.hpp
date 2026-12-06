#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
//
// What a character is drawn as: its own mesh, other meshes of its class drawn
// alongside, and the prop a Light-turned-into-one is drawn as. Fed into the
// stamp judge, so it tells a mesh out of the renderer from one just hidden
// and a prop pickup from the character's own body. It reads nothing but a
// character's own components: walls are the line of sight's business, and
// that asks the game's own collision scene.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace lvl {

// Where the engine keeps what a character is drawn as. The five fields are
// read on every character, so missing any of them turns the stamp judge
// back into a dumb LastRenderTime read.
struct Keys {
    uintptr_t proxy = 0;            // in a component: the renderer's handle, null when it draws nothing
    uintptr_t staticMesh = 0;       // in a component: the mesh it draws
    uintptr_t vtMesh = 0;           // a UStaticMesh's vtable rva, to tell static meshes from others
    uintptr_t owned = 0;            // in an actor: the set of its components
    uintptr_t bounds = 0;           // in a component: its box, an origin and a half size
};

// Whatever the components and their meshes are read from: the game, or a
// made-up one for the checks. A character's components are reached from the
// character, so no object array is needed.
struct Source {
    virtual bool read(uintptr_t addr, void* buf, size_t n) const = 0;
    virtual uintptr_t base() const { return 0; }
    virtual ~Source() = default;
};

inline bool boxFine(const double b[6]) {
    for (int i = 0; i < 6; i++)
        if (!std::isfinite(b[i]) || std::fabs(b[i]) > 1e7) return false;
    return b[3] >= 0 && b[4] >= 0 && b[5] >= 0;
}

// Each side taken as at least ten units so a flat box can still be set
// against another one.
inline double volumeOf(const double b[6]) {
    return 8.0 * std::max(b[3], 5.0) * std::max(b[4], 5.0) * std::max(b[5], 5.0);
}

inline constexpr int kMostOwned = 4096;     // components of one actor

// The components an actor owns, as the engine keeps them in its set: a sparse
// array, then the bits that say which of its slots are in use, four words
// inline until more are needed. Each slot is sixteen bytes, the component
// first. False where the set cannot be read.
inline bool ownedBy(const Source& src, uintptr_t actor, uintptr_t owned, std::vector<uintptr_t>& out) {
    out.clear();
    struct {
        uintptr_t data; int32_t n, max;
        uint32_t inl[4]; uintptr_t heap; int32_t bits, maxBits;
    } set{};
    if (!actor || (actor & 7) || !owned || !src.read(actor + owned, &set, sizeof set) || !set.data || set.n <= 0
        || set.n > kMostOwned || set.n > set.max || set.bits < set.n) return false;
    std::vector<uint32_t> used(((size_t)set.n + 31) / 32);
    if (set.maxBits > 128) {
        if (!set.heap || !src.read(set.heap, used.data(), used.size() * sizeof(uint32_t))) return false;
    } else {
        for (size_t w = 0; w < used.size() && w < 4; w++) used[w] = set.inl[w];
    }
    std::vector<uintptr_t> slots((size_t)set.n * 2);
    if (!src.read(set.data, slots.data(), slots.size() * sizeof(uintptr_t))) return false;
    for (int i = 0; i < set.n; i++) {
        const uintptr_t c = slots[(size_t)i * 2];
        if (((used[i / 32] >> (i % 32)) & 1) && c && !(c & 7)) out.push_back(c);
    }
    return true;
}

// Share of a prop's half size the sight lines are drawn inside it: a box
// usually takes in some air round what it contains.
inline constexpr double kPropInset = 0.6;

// The largest static mesh that is drawn, of `comps`, the components an actor
// owns: what a Light turned into a prop is drawn as. 0 where there is none.
// `box` gets its bounds: an origin and a half size.
inline uintptr_t propAmong(const Source& src, const Keys& k, const std::vector<uintptr_t>& comps, double box[6]) {
    const uintptr_t base = src.base();
    if (!base || !k.proxy || !k.staticMesh || !k.vtMesh || !k.bounds) return 0;
    uintptr_t best = 0;
    double most = -1.0;
    for (uintptr_t c : comps) {
        uintptr_t drawnBy = 0, mesh = 0, vt = 0;
        double b[6];
        if (!src.read(c + k.proxy, &drawnBy, sizeof drawnBy) || !drawnBy) continue;
        if (!src.read(c + k.staticMesh, &mesh, sizeof mesh) || !mesh || (mesh & 7)) continue;
        if (!src.read(mesh, &vt, sizeof vt) || vt != base + k.vtMesh) continue;
        if (!src.read(c + k.bounds, b, sizeof b) || !boxFine(b)) continue;
        const double v = volumeOf(b);
        if (v > most) { most = v; best = c; std::copy(b, b + 6, box); }
    }
    return best;
}

inline uintptr_t propOf(const Source& src, const Keys& k, uintptr_t actor, double box[6]) {
    std::vector<uintptr_t> comps;
    if (!ownedBy(src, actor, k.owned, comps)) return 0;
    return propAmong(src, k, comps, box);
}

// What else of a character's own is drawn besides its main mesh. Some skins
// draw the body through other meshes of the main mesh's own class, posed by
// the hidden one. A Light turned into a prop draws a static mesh of its own,
// and its body stays in the renderer, through the main mesh or those other
// meshes, drawn into the shadows but no longer on screen. So both can be
// there at once, and which one the character is drawn as is for their
// on-screen stamps to say: see propInPlace.
struct Drawn {
    std::vector<uintptr_t> parts;           // meshes of the main mesh's class with a render proxy
    uintptr_t prop = 0;                     // the largest static mesh of its own with one, if body-sized
    double box[6] = {0, 0, 0, 0, 0, 0};     // the prop's box: an origin and a half size
};

// Half the largest side a prop's box has at least: a trinket left drawn on a
// hidden body is no prop.
inline constexpr double kPropLeast = 15.0;

// Seconds after a character comes into the list or back from the dead before
// a prop is believed: the effect it spawns in with takes its own mesh out of
// the renderer for 3 s, drawing the body through two other meshes of its
// class, whatever it holds drawn with them.
inline constexpr double kSpawnIn = 3.5;

// A stamp may be this long past the moment a mesh was seen out of the
// renderer and still be one written before it went: the two are read a
// frame or so apart.
inline constexpr double kOutSkew = 0.1;

// What the prop test knows of a character's body. Times are the newest
// frame's, 0 for never or unknown.
struct BodyState {
    bool self = false;
    double spawnedFor = 1e9;
    bool mainThere = false;
    double outAt = 0.0;
    double mainOn = 0.0;
    bool others = false;
    double othersOn = 0.0;
};

// Whether a character is drawn as its prop, last drawn on screen at `propOn`;
// `since` is when the character was first looked at. Taken the frame the
// prop is drawn: every frame it reads hidden is one shot not taken.
//
// A Light turned into a prop takes its own mesh out of the renderer and
// keeps the other meshes of its class in it, off the screen. So with its
// own mesh out, a character is one when the prop was drawn after it went,
// and after those others last were, and none of them was drawn since it
// went. A skin that draws the body through those others draws them with
// whatever it holds, and its own mesh coming back for a frame does too.
// Held weapons and carried boxes are drawn on frames the body is not,
// close behind a wall and far off alike, while its own mesh stays in; so
// with it in, nobody is a prop but you, whose own mesh is never on screen
// in first person: you are one when the prop was drawn after anything of
// your body or of your own view last was.
inline bool propInPlace(double propOn, double since, const BodyState& b) {
    if (!(propOn > 0.0) || b.spawnedFor < kSpawnIn) return false;
    if (b.mainThere) return b.self && propOn > std::max({b.mainOn, b.othersOn, since});
    const double from = std::max(since, b.outAt);
    if (b.others && (b.othersOn > from + kOutSkew || !(propOn > b.othersOn))) return false;
    return propOn >= from;
}

// A prop drawnOf found, read again between its walks: still drawn, still
// body-sized, and where its box is now. False when it is not.
inline bool propStill(const Source& src, const Keys& k, uintptr_t prop, double box[6]) {
    uintptr_t drawnBy = 0;
    double b[6];
    if (!prop || !k.proxy || !k.bounds || !src.read(prop + k.proxy, &drawnBy, sizeof drawnBy) || !drawnBy) return false;
    if (!src.read(prop + k.bounds, b, sizeof b) || !boxFine(b) || std::max({b[3], b[4], b[5]}) < kPropLeast) return false;
    std::copy(b, b + 6, box);
    return true;
}

inline Drawn drawnOf(const Source& src, const Keys& k, uintptr_t actor, uintptr_t mesh) {
    Drawn d;
    uintptr_t cls = 0;
    std::vector<uintptr_t> comps;
    if (!mesh || !k.proxy || !src.read(mesh, &cls, sizeof cls) || !cls || !ownedBy(src, actor, k.owned, comps)) return d;
    for (uintptr_t c : comps) {
        uintptr_t vt = 0, drawnBy = 0;
        if (c == mesh || !src.read(c, &vt, sizeof vt) || vt != cls) continue;
        if (!src.read(c + k.proxy, &drawnBy, sizeof drawnBy) || !drawnBy) continue;
        d.parts.push_back(c);
    }
    double box[6];
    const uintptr_t prop = propAmong(src, k, comps, box);
    if (prop && std::max({box[3], box[4], box[5]}) >= kPropLeast) {
        d.prop = prop;
        std::copy(box, box + 6, d.box);
    }
    return d;
}

}  // namespace lvl
