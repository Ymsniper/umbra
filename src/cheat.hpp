#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Reader thread. Resolves the local player and the GameState, then
// fills the shared entity list the render side draws from.
#include "mem.hpp"
#include "offsets.hpp"
#include "runtime_offsets.hpp"
#include "skeleton.hpp"
#include "structs.hpp"
#include "global.hpp"
#include "settings.hpp"
#include "body.hpp"
#include "gobjects_direct.hpp"
#include "drawn.hpp"
#include "physx_los.hpp"
#include "colors.hpp"
#include "squads.hpp"
#include <cstdarg>
#include <cstdio>
#include <sys/stat.h>
#include <chrono>
#include <map>
#include <ctime>
#include <cmath>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <vector>
#include <string>

// UWorld auto-discovery via RVA_FN_GET_WORLD_FROM_CTX

static constexpr size_t kScanBytes = 0x600;

inline uintptr_t findGWorld(const Mem& mem) {
    using namespace offsets;

    // export UWORLD_ADDR=0x<addr>
    {
        const char* env = getenv("UWORLD_ADDR");
        if (env && *env) {
            uintptr_t addr = (uintptr_t)strtoull(env, nullptr, 16);
            if (addr && addr > 0x10000 && addr < 0x7FFFFFFFFFFFULL) {
                uintptr_t vtable = addr ? mem.readPtr(addr) : 0;
                if (mem.vtableInModule(vtable)) {
                    printf("[gworld] UWORLD_ADDR=0x%lx  vtable=0x%lx  OK - using directly.\n",
                           addr, vtable);
                    return addr;
                }
                printf("[gworld] UWORLD_ADDR=0x%lx  vtable=0x%lx  INVALID - ignoring env var.\n",
                       addr, vtable);
            }
        }
    }

    if (GWorldOffset != 0) {
        uintptr_t ptr    = mem.readPtr(mem.modbase + GWorldOffset);
        uintptr_t vtable = ptr ? mem.readPtr(ptr) : 0;
        if (ptr && mem.vtableInModule(vtable)) {
            printf("[gworld] pre-set offset 0x%lx  →  UWorld = 0x%lx  (vtable OK)\n",
                   GWorldOffset, ptr);
            return ptr;
        }
        // Offset is stale (game updated) - fall through to auto-scan
        printf("[gworld] pre-set offset 0x%lx  →  0x%lx  INVALID (vtable=0x%lx)\n",
               GWorldOffset, ptr, vtable);
        printf("[gworld] GWorldOffset is stale - engaging auto-scan\n");
    }

    // ── auto-discovery via function RVA
    printf("[gworld] GWorldOffset not set - scanning fn @ modbase+0x%lx\n",
           RVA_FN_GET_WORLD_FROM_CTX);

    uintptr_t fnAddr = mem.modbase + RVA_FN_GET_WORLD_FROM_CTX;

    std::vector<uint8_t> buf(kScanBytes);
    if (!mem.read_raw(fnAddr, buf.data(), buf.size())) {
        printf("[gworld] ERROR: cannot read function bytes at 0x%lx\n", fnAddr);
        printf("         Is RVA_FN_GET_WORLD_FROM_CTX correct for this build?\n");
        return 0;
    }

    for (size_t i = 0; i + 7 <= buf.size(); ++i) {
        if (buf[i]   != 0x48) continue;            // REX.W
        if (buf[i+1] != 0x8B) continue;            // MOV
        if ((buf[i+2] & 0xC7) != 0x05) continue;   // mod=00, rm=101 (rip-relative)

        int32_t disp;
        memcpy(&disp, &buf[i+3], 4);

        uintptr_t nextInstr  = fnAddr + i + 7;
        uintptr_t targetAddr = (uintptr_t)((int64_t)nextInstr + disp);

        // targetAddr is the storage location of the UWorld global pointer
        uintptr_t candidate = mem.readPtr(targetAddr);

        // Basic pointer sanity
        if (!candidate || candidate < 0x10000 || candidate > 0x7FFFFFFFFFFFULL) continue;
        if (candidate % 8 != 0) continue;  // UObjects are 8-byte aligned

        // Hop 1: candidate's vtable should be inside the game module
        uintptr_t vtable = mem.readPtr(candidate);
        if (!mem.vtableInModule(vtable)) continue;

        // Hop 2: UWorld->OwningGameInstance should also be a vtable'd object
        uintptr_t gi = mem.readPtr(candidate + UWorld::OwningGameInstance);
        if (!gi || gi < 0x10000 || gi > 0x7FFFFFFFFFFFULL) continue;
        uintptr_t giVtable = mem.readPtr(gi);
        if (!mem.vtableInModule(giVtable)) continue;

        // Both hops pass - this is almost certainly UWorld
        uintptr_t resolvedOffset = targetAddr - mem.modbase;
        printf("[gworld] auto-found: fn+0x%03zx  →  storage @ modbase+0x%lx\n",
               i, resolvedOffset);
        printf("[gworld] UWorld = 0x%lx  (vtable=0x%lx  gi=0x%lx)\n",
               candidate, vtable, gi);
        printf("[gworld] TIP: set GWorldOffset = 0x%lx in offsets.hpp to skip scan next time\n",
               resolvedOffset);
        return candidate;
    }

    printf("[gworld] auto-discovery failed - no valid candidate found.\n");
    printf("         Run ./find_uworld for detailed diagnostics.\n");
    printf("         Or: sudo scanmem %d  then search for UWorld address\n", mem.pid);
    return 0;
}

// UTF-16LE FString → std::string
inline std::string readFString(const Mem& mem, uintptr_t addr) {
    uintptr_t dataPtr = mem.readPtr(addr + offsets::FString_Data);
    int32_t   len     = mem.read<int32_t>(addr + offsets::FString_Len);
    if (!dataPtr || len <= 0 || len > 256) return "";

    std::vector<uint16_t> buf(len);
    mem.read_raw(dataPtr, buf.data(), len * sizeof(uint16_t));

    std::string out;
    out.reserve(len);
    for (auto c : buf) {
        if (!c) break;
        if      (c < 0x80)  { out += (char)c; }
        else if (c < 0x800) { out += (char)(0xC0|(c>>6)); out += (char)(0x80|(c&0x3F)); }
        else                 { out += (char)(0xE0|(c>>12)); out += (char)(0x80|((c>>6)&0x3F)); out += (char)(0x80|(c&0x3F)); }
    }
    return out;
}

// The world's own clock, which every render stamp is written from: the renderer
// stamps a component with its view family's time, and that is the world's
// TimeSeconds for the frame being drawn. Any component holds its world, and the
// world's vtable says it is one before anything is read out of it.
struct WorldClock {
    uintptr_t world = 0;
    double    now   = -1.0;
    float     frame = 0.f;     // the world's own frame time, when it came along
};

// The last mesh read, so the clock can be found while you are dead or watching.
inline uintptr_t g_clockMesh = 0;

inline WorldClock readWorldClock(const Mem& mem, uintptr_t component) {
    WorldClock c;
    if (!component || !g_off.UActorComponent_World || !g_off.UWorld_TimeSeconds)
        return c;
    const uintptr_t w = mem.readPtr(component + g_off.UActorComponent_World);
    if (!w || (w & 7)) return c;
    if (g_off.VT_UWorld && mem.readPtr(w) != mem.modbase + g_off.VT_UWorld) return c;
    // World.h:1782-1797 has TimeSeconds, UnpausedTimeSeconds, RealTimeSeconds and
    // AudioTimeSeconds as doubles, then DeltaRealTimeSeconds and DeltaTimeSeconds
    // as floats. The frame time is only taken from there when the block looks
    // like that: four times within a pause of each other, then two frame times.
    // When it does not, the time is still good and the frame is measured instead.
    unsigned char blk[40];
    if (!mem.read_raw(w + g_off.UWorld_TimeSeconds, blk, sizeof blk)) return c;
    double d[4]; float f[2];
    std::memcpy(d, blk, sizeof d);
    std::memcpy(f, blk + sizeof d, sizeof f);
    if (!std::isfinite(d[0]) || d[0] <= 0.0 || d[0] >= 1e7) return c;
    c.world = w;
    c.now   = d[0];
    bool shaped = f[0] > 0.0005f && f[0] < 0.25f && f[1] > 0.0005f && f[1] < 0.25f;
    for (int i = 1; i < 4 && shaped; i++)
        shaped = std::isfinite(d[i]) && std::fabs(d[i] - d[0]) < 600.0;
    if (shaped) c.frame = f[1];
    return c;
}

// A component's render stamps: the derived one and the fields either side of
// it, in one read. One of the neighbours is the same time but only for being
// drawn on screen, which is the one worth believing; visibility.hpp decides
// which by watching them rather than by assuming an order.
inline bool heldStamps(const Mem& mem, uintptr_t comp, vis::Sample& out) {
    if (!g_off.Mesh_LastRenderTime) return false;
    float raw[vis::kNeighbours] = {0, 0, 0, 0, 0};
    const uintptr_t at = comp + g_off.Mesh_LastRenderTime + vis::kOffsets[0];
    if (!mem.read_raw(at, raw, sizeof raw)) return false;
    // Kept for every component stamps are read from: a player's mesh, the
    // parts that draw their body, a prop.
    static std::map<uintptr_t, vis::Sample> s_lrt;
    if (s_lrt.size() > 1024) s_lrt.clear();
    vis::Sample& held = s_lrt[comp];
    for (int i = 0; i < vis::kNeighbours; i++) {
        const float v = raw[i];
        if (!std::isfinite(v) || v <= 0.f || v >= 1e7f) continue;
        // Rises normally; a large drop is the level clock restarting on
        // a round change, which has to be taken rather than ignored.
        if (v > held.v[i] || v < held.v[i] - 5.0f) held.v[i] = v;
    }
    out = held;
    return true;
}

inline void readStamps(const Mem& mem, uintptr_t comp, EntityData& ent) {
    vis::Sample s;
    if (!heldStamps(mem, comp, s)) return;
    ent.renderStamps = s;
    ent.lastRenderTime = s.v[2];
}

// Bone reading
inline void readBones(const Mem& mem, uintptr_t pawn, EntityData& ent) {
    using namespace offsets;
    ent.hasSkeleton = false;

    // Collision capsule first - it is the game's own per-class height and needs
    // no bone data at all.
    uintptr_t cap = (g_off.ACharacter_CapsuleComponent && g_off.Capsule_HalfHeight)
                  ? mem.readPtr(pawn + g_off.ACharacter_CapsuleComponent) : 0;
    if (cap) {
        // UCapsuleComponent declares the radius straight after the half-height,
        // and the deprecated field beside them is editor-only, so in a shipped
        // build the two are adjacent: one read, no second offset to derive. The
        // engine will not let a radius exceed the half-height, which is what
        // proves the second float is the one meant.
        struct { float half, radius; } cs{};
        if (mem.read_raw(cap + g_off.Capsule_HalfHeight, &cs, sizeof cs)) {
            if (cs.half > 20.f && cs.half < 300.f) ent.capsuleHalf = cs.half;
            if (cs.radius > 10.f && cs.radius <= cs.half)
                ent.capsuleRadius = cs.radius;
        }
    }

    // The game's own eye height for this pawn. Reflected, replicated, and exact.
    if (g_off.APawn_BaseEyeHeight) {
        const float eh = mem.read<float>(pawn + g_off.APawn_BaseEyeHeight);
        if (std::isfinite(eh) && eh > 10.f && eh < 200.f) ent.eyeHeight = eh;
    }

    if (!g_off.APawn_Mesh) return;
    uintptr_t mesh = mem.readPtr(pawn + g_off.APawn_Mesh);
    if (!mesh) return;
    // A pawn being torn down can point anywhere. Only a mesh that is still one
    // of the game's objects is read, or its stamps and bones are whatever that
    // memory holds now.
    if ((mesh & 7) || !mem.vtableInModule(mem.readPtr(mesh))) return;
    g_clockMesh = mesh;
    ent.mesh = mesh;
    readStamps(mem, mesh, ent);

    if (!g_off.Mesh_BoneArray || !g_off.Mesh_ComponentToWorld) return;
    uintptr_t data = mem.readPtr(mesh + g_off.Mesh_BoneArray);
    int32_t   num  = mem.read<int32_t>(mesh + g_off.Mesh_BoneArray + 8);
    if (!data || num < 8 || num > 512) return;

    // ComponentToWorld, in one read
    unsigned char ctw[FTransformLayout::Scale3D + sizeof(FVector)];
    if (!mem.read_raw(mesh + g_off.Mesh_ComponentToWorld, ctw, sizeof ctw)) return;
    FQuat cq; FVector ct, cs;
    std::memcpy(&cq, ctw + FTransformLayout::Rotation,    sizeof cq);
    std::memcpy(&ct, ctw + FTransformLayout::Translation, sizeof ct);
    std::memcpy(&cs, ctw + FTransformLayout::Scale3D,     sizeof cs);
    double qn = std::sqrt(cq.X*cq.X + cq.Y*cq.Y + cq.Z*cq.Z + cq.W*cq.W);
    if (!(qn > 0.9 && qn < 1.1)) return;          // not a real transform

    // The whole bone array in one read, and everything below works out of this
    // copy. Reading it a bone at a time, as this used to, was most of what the
    // reader spent: a read per bone per player per pass.
    static thread_local std::vector<uint8_t> raw;
    raw.resize(size_t(num) * skel::kTransform);
    if (!mem.read_raw(data, raw.data(), raw.size())) return;
    auto boneT = [&](int i) {
        FVector t;
        std::memcpy(&t, raw.data() + size_t(i) * FTransformLayout::Size
                        + FTransformLayout::Translation, sizeof t);
        return t;
    };

    // Head: the on-axis bone with the greatest local Z.
    int   bestIdx = -1;
    double bestZ  = 60.0;                          // must clear the torso
    for (int i = 0; i < num && i < 256; i++) {
        const FVector t = boneT(i);
        if (std::isnan(t.X) || std::isnan(t.Y) || std::isnan(t.Z)) continue;
        if (std::fabs(t.X) > 20.0 || std::fabs(t.Y) > 20.0) continue;   // off-axis
        if (t.Z > bestZ) { bestZ = t.Z; bestIdx = i; }
    }
    if (bestIdx < 0) return;

    const FVector hb = boneT(bestIdx);
    // rotate by the component quaternion: v + 2w(qxv) + 2(qx(qxv))
    double vx = hb.X * cs.X, vy = hb.Y * cs.Y, vz = hb.Z * cs.Z;
    double ux = cq.Y*vz - cq.Z*vy, uy = cq.Z*vx - cq.X*vz, uz = cq.X*vy - cq.Y*vx;
    double wx = cq.Y*uz - cq.Z*uy, wy = cq.Z*ux - cq.X*uz, wz = cq.X*uy - cq.Y*ux;
    ent.headWorld = FVector(vx + 2.0*(cq.W*ux + wx) + ct.X,
                            vy + 2.0*(cq.W*uy + wy) + ct.Y,
                            vz + 2.0*(cq.W*uz + wz) + ct.Z);
    ent.feetWorld = FVector(ct.X, ct.Y, ct.Z);     // mesh origin = feet
    ent.hasSkeleton = true;

    // ── the real hierarchy, if it resolves. The skeleton ESP draws it, the
    // trigger tests the shot against it, and the outline poses the mesh on it,
    // so any one of them is reason enough to read it.
    bool wantBody = !ent.isSelf && (g_espOutline || (g_trigEnabled && g_trigMesh));
    if (wantBody) {
        // A body behind the camera is posed for nothing: the outline cannot
        // draw it and the shot cannot reach it.
        const double D2R = 3.14159265358979323846 / 180.0;
        const double p = g_camView.Rotation.Pitch * D2R, y = g_camView.Rotation.Yaw * D2R;
        const FVector to = ent.origin - g_camView.Location;
        const double ahead = to.X * cos(p) * cos(y) + to.Y * cos(p) * sin(y) + to.Z * sin(p);
        if (ahead < -300.0) wantBody = false;
    }
    if (!g_espSkeleton && !g_trigEnabled && !wantBody) return;
    skel::Rig* rig = skel::rigFor(mem, mesh);
    if (!rig || !rig->ok) return;
    if (num != rig->count) {
        static uintptr_t warned = 0;
        if (warned != rig->skeleton) {
            warned = rig->skeleton;
            printf("[skel] bone array has %d entries but the table has %d -- "
                   "different index spaces, rig rejected\n", num, rig->count);
        }
        return;
    }

    // Every bone in component space, composed once from the parent-relative
    // copy, for the head, the named bones, the tubes and the body alike. Each
    // of them used to walk its own way up to the root.
    static thread_local std::vector<FQuat>   R;
    static thread_local std::vector<FVector> P;
    body::compose(raw, num, rig->parents, R, P);
    auto world = [&](int idx, FVector& dst) {
        if (idx < 0 || idx >= num) return false;
        const FVector s{ P[idx].X * cs.X, P[idx].Y * cs.Y, P[idx].Z * cs.Z };
        const FVector r = skel::qrot(cq, s);
        dst = FVector(r.X + ct.X, r.Y + ct.Y, r.Z + ct.Z);
        return std::isfinite(dst.X) && std::isfinite(dst.Y) && std::isfinite(dst.Z);
    };

    // The head's LATERAL position. Height is the game's own eye height; the
    // bones supply only X and Y, which is the one thing eye height cannot give.
    // Only with the skeleton on, as it always was: the aim reads it, and how the
    // aim behaves must not change because the trigger or the outline is on.
    if (g_espSkeleton && ent.capsuleHalf > 20.f && ent.eyeHeight > 0.f) {
        // the eye, measured from the mesh origin -- which IS the feet, a capsule
        // half-height below the root
        const double eyeLocal = (double)ent.capsuleHalf + (double)ent.eyeHeight;
        const double latMax = 0.22 * (double)ent.capsuleHalf * 2.0;
        FVector hl;
        bool gotLateral = false;

        if (rig->head >= 0 && rig->head < num) {
            const FVector& lp = P[rig->head];
            const FQuat&   lr = R[rig->head];
            {
                const double bodyH = 2.0 * (double)ent.capsuleHalf;
                const FVector local{ bodyH * (double)g_aimHeadFwd, 0.0,
                                     bodyH * (double)g_aimHeadUp };
                const FVector off = skel::qrot(lr, local);
                const FVector p2{ (lp.X + off.X) * cs.X, (lp.Y + off.Y) * cs.Y,
                                  (lp.Z + off.Z) * cs.Z };
                const FVector w2 = skel::qrot(cq, p2);
                ent.headJoint = FVector(w2.X + ct.X, w2.Y + ct.Y, w2.Z + ct.Z);
                ent.hasHeadJoint = true;
                gotLateral = true;
            }
        }
        if (!gotLateral && skel::headLateral(*rig, raw, num, eyeLocal, latMax, hl)) {
            const FVector scaled{ hl.X * cs.X, hl.Y * cs.Y, hl.Z * cs.Z };
            const FVector r2 = skel::qrot(cq, scaled);
            // X and Y from the bone, Z from the game. The height can never be
            // wrong and the lateral now follows the head.
            ent.headJoint = FVector(r2.X + ct.X, r2.Y + ct.Y,
                                    ent.origin.Z + (double)ent.eyeHeight);
            ent.hasHeadJoint = true;
        }
    }

    FVector lf{}, rf{};
    const bool okHead = world(rig->head,   ent.boneHead);
    const bool okCh   = world(rig->chest,  ent.boneChest);
    const bool okPel  = world(rig->pelvis, ent.bonePelvis);
    world(rig->lFoot, lf); world(rig->rFoot, rf);
    ent.boneFeet = FVector((lf.X + rf.X) * 0.5, (lf.Y + rf.Y) * 0.5,
                           (lf.Z + rf.Z) * 0.5);
    (void)okCh;
    ent.hasRig = rig->ok && (okHead || okPel || num > 8);

    // The trigger needs the pose too, whatever the ESP is drawing: its test is
    // the shot's line against the tubes the bones make. So does the outline,
    // which falls back to those same tubes for a body whose mesh is not read.
    if ((g_espSkeleton || g_trigSkeleton || g_trigEnabled || g_espOutline) && ent.hasRig) {
        ent.rig = rig;
        ent.rigCount = std::min(num, 128);
        for (int i = 0; i < ent.rigCount; ++i)
            if (!world(i, ent.rigBones[i])) ent.rigBones[i] = FVector(0, 0, 0);
    }

    // The body itself, posed on the same bones for the outline and the shot.
    if (wantBody && ent.hasRig)
        body::add(mem, mesh, *rig, R, P, num, cq, ct, cs, ent.id);
}

// the chain died at `self=0x0`.
// smaps rather than maps, because smaps says how much of each mapping holds
// memory. Most of the game's writable address space is reserved and never
// touched, hundreds of GB after a long session, and a sweep reads that as
// zeros at the full cost of reading. A mapping with nothing resident and
// nothing swapped out has nothing in it to find.
inline std::vector<MemRegion> heapRegionsFor(const Mem& mem) {
    std::vector<MemRegion> out;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/smaps", mem.pid);
    std::ifstream f(path);
    std::string line;
    uintptr_t b = 0, e = 0;
    bool writable = false;
    size_t kb = 0;
    auto flush = [&]() {
        if (e <= b || !writable || (e - b) < 0x10000 || kb == 0) return;
        if (b >= mem.modbase && e <= mem.modend) return;
        out.push_back({b, e - b});
    };
    while (std::getline(f, line)) {
        const size_t sp = line.find(' ');
        const std::string head = line.substr(0, sp);
        if (head.find('-') != std::string::npos && head.find(':') == std::string::npos) {
            flush();
            b = strtoull(head.c_str(), nullptr, 16);
            e = strtoull(head.c_str() + head.find('-') + 1, nullptr, 16);
            writable = sp != std::string::npos && line.size() > sp + 2 &&
                       line[sp + 1] == 'r' && line[sp + 2] == 'w';
            kb = 0;
        } else if (head == "Rss:" || head == "Swap:") {
            kb += strtoull(line.c_str() + head.size(), nullptr, 10);
        }
    }
    flush();
    return out;
}

// Found during the same startup scan as the controller.
inline uintptr_t g_gameState = 0;
inline uintptr_t g_cameraMgr = 0;

// Result of the single startup scan.
struct LocalRefs {
    uintptr_t controller = 0;
    uintptr_t gameState  = 0;
};

inline bool validateGameState(const Mem& mem, uintptr_t gs) {
    using namespace offsets;
    uintptr_t data = mem.readPtr(gs + g_off.AGameStateBase_PlayerArray + TArray_Data);
    int32_t   num  = mem.read<int32_t>(gs + g_off.AGameStateBase_PlayerArray + TArray_Num);
    if (!data || (data & 7) || num < 2 || num > 64) return false;

    uintptr_t common = 0;
    int checked = 0, agree = 0, withPawn = 0;
    for (int i = 0; i < num && checked < 12; i++) {
        uintptr_t ps = mem.readPtr(data + i * 8);
        if (!ps || (ps & 7)) continue;
        uintptr_t vt = mem.readPtr(ps);
        if (!mem.vtableInModule(vt)) continue;
        checked++;
        if (!common) { common = vt; agree = 1; }
        else if (vt == common) agree++;
        if (g_off.APlayerState_PawnPrivate) {
            uintptr_t pawn = mem.readPtr(ps + g_off.APlayerState_PawnPrivate);
            if (pawn && !(pawn & 7) && mem.vtableInModule(mem.readPtr(pawn))) withPawn++;
        }
    }
    if (checked < 2 || agree < (checked + 1) / 2) return false;
    if (g_off.APlayerState_PawnPrivate && withPawn == 0) return false;

    if (!g_off.VT_APlayerState && common > mem.modbase && common < mem.modend)
        g_off.VT_APlayerState = common - mem.modbase;     // derived, not assumed
    return true;
}

// Our pawn's anim state updater keeps the GameState it animates against, so
// the live GameState is two reads from the pawn: no sweep, and never a
// GameState that an earlier match left behind in the heap. `known` has already
// been validated, so finding it again costs nothing more than the reads.
inline uintptr_t gameStateOfPawn(const Mem& mem, uintptr_t pawn, uintptr_t known = 0) {
    if (!pawn || (pawn & 7) || !g_off.ADiscoveryCharacter_AnimSU || !g_off.AnimSU_GameState)
        return 0;
    const uintptr_t asu = mem.readPtr(pawn + g_off.ADiscoveryCharacter_AnimSU);
    if (!asu || (asu & 7) || !mem.vtableInModule(mem.readPtr(asu))) return 0;
    const uintptr_t gs = mem.readPtr(asu + g_off.AnimSU_GameState);
    if (!gs || (gs & 7) || !mem.vtableInModule(mem.readPtr(gs))) return 0;
    if (gs == known) return gs;
    return validateGameState(mem, gs) ? gs : 0;
}

inline bool playerListHas(const Mem& mem, uintptr_t gs, uintptr_t ps) {
    const uintptr_t data = mem.readPtr(gs + g_off.AGameStateBase_PlayerArray
                                          + offsets::TArray_Data);
    const int32_t num = mem.read<int32_t>(gs + g_off.AGameStateBase_PlayerArray
                                             + offsets::TArray_Num);
    if (!data || num <= 0 || num > 128) return false;
    std::vector<uintptr_t> v((size_t)num);
    if (!mem.read_raw(data, v.data(), v.size() * sizeof(uintptr_t))) return false;
    return std::find(v.begin(), v.end(), ps) != v.end();
}

inline uintptr_t pickGameStateByClock(const Mem& mem,
                                      const std::vector<uintptr_t>& cands) {
    if (cands.empty()) return 0;
    if (cands.size() == 1 && !g_off.AGameStateBase_WorldTime) return cands[0];

    std::vector<double> before(cands.size());
    for (size_t i = 0; i < cands.size(); i++)
        before[i] = g_off.AGameStateBase_WorldTime
                  ? mem.read<double>(cands[i] + g_off.AGameStateBase_WorldTime) : 0.0;

    const double WAIT = 1.5;
    struct timespec ts{ (time_t)WAIT, (long)((WAIT - (long)WAIT) * 1e9) };
    nanosleep(&ts, nullptr);

    for (size_t i = 0; i < cands.size(); i++) {
        if (!g_off.AGameStateBase_WorldTime) continue;
        double a = before[i];
        double b = mem.read<double>(cands[i] + g_off.AGameStateBase_WorldTime);
        if (!std::isfinite(a) || !std::isfinite(b)) continue;
        // A real match clock is well past zero by the time anyone runs this,
        // and it advances by roughly the wall time. Near-zero values drifting a
        // little look identical to a clock and were being accepted.
        if (a < 5.0 || a > 1e7) continue;                 // seconds of a match
        double d = b - a;
        if (d < WAIT * 0.25 || d > WAIT * 4.0 + 1.0) continue;
        if (!validateGameState(mem, cands[i])) continue;  // still a real roster?
        printf("[reader] GameState 0x%lx - match clock at +0x%lX now %.1fs "
               "(%zu candidate(s) rejected)\n",
               cands[i], (unsigned long)g_off.AGameStateBase_WorldTime, b,
               cands.size() - 1);
        return cands[i];
    }
    printf("[reader] %zu object(s) held a player list but none carried an "
           "advancing match clock - refusing to guess.\n", cands.size());
    return 0;
}

// The local controller from GObjects -- no heap sweep.
inline bool pitchLooksHuman(double p) {
    if (!std::isfinite(p)) return false;
    double a = std::fmod(p, 360.0);
    if (a < 0) a += 360.0;
    return a <= 91.0 || a >= 269.0;
}

inline bool rollIsLevel(double r) {
    if (!std::isfinite(r)) return false;
    double a = std::fmod(r, 360.0);
    if (a < 0) a += 360.0;
    return a <= 1.0 || a >= 359.0;
}

// The camera manager is the object holding our controller at PCOwner, but it
// is not the only object that does, and projecting through one of the others
// puts every box off screen while the sonar, which needs no camera, still
// works. The camera class settles it. Without a class match, a POV that
// describes a real view near our own pawn is the next best evidence, and an
// object with neither is not a camera.
enum class CamFit { None, View, Class };
inline CamFit cameraIsOurs(const Mem& mem, uintptr_t cam, uintptr_t pawn) {
    if (g_off.VT_APlayerCameraManager &&
        mem.readPtr(cam) == mem.modbase + g_off.VT_APlayerCameraManager)
        return CamFit::Class;
    if (!g_off.APlayerCameraManager_POVLoc) return CamFit::None;
    const uintptr_t pov = cam + g_off.APlayerCameraManager_POVLoc;
    const float    f = mem.read<float>(pov + povFovOff());
    const FRotator r = mem.read<FRotator>(pov + povRotOff());
    const FVector  L = mem.read<FVector>(pov);
    if (!(f > 1.f && f < 170.f)) return CamFit::None;
    if (!std::isfinite(r.Yaw) || std::fabs(r.Yaw) > 361.0) return CamFit::None;
    if (!pitchLooksHuman(r.Pitch) || !std::isfinite(r.Roll)) return CamFit::None;
    double roll = std::fmod(r.Roll, 360.0);
    if (roll < 0) roll += 360.0;
    if (roll > 5.0 && roll < 355.0) return CamFit::None;    // shake, not a tilt
    if (!std::isfinite(L.X) || !std::isfinite(L.Y) || !std::isfinite(L.Z) || L.isZero())
        return CamFit::None;
    uintptr_t root = pawn ? mem.readPtr(pawn + g_off.AActor_RootComponent) : 0;
    if (root && !(root & 7)) {
        const FVector me = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
        if (!me.isZero() && L.dist(me) > 5000.0) return CamFit::None;
    }
    return CamFit::View;
}

inline uintptr_t findLocalControllerViaGObjects(const Mem& mem) {
    if (!godirect::recipe().ok) {
        static bool said = false;
        if (!said)
            printf("[gobjects] %s, so the player is searched for by sweeping the heap "
                   "instead. The update tool writes that file beside offsets.cfg.\n",
                   godirect::recipe().code.empty()
                       ? "no instructions for reaching the object array were found"
                       : "the instructions beside offsets.cfg are incomplete");
        said = true;
        return 0;
    }
    GObjectsView g = godirect::resolve(mem);
    if (!g.ok) {
        printf("[gobjects] the instructions in %s no longer reach the object array -- "
               "falling back to the sweep\n", godirect::recipePath().c_str());
        return 0;
    }
    if (!godirect::verify(mem, g)) {
        printf("[gobjects] chunks 0x%lx but index correspondence FAILED -- "
               "not trusting it\n", (unsigned long)g.chunks);
        return 0;
    }
    printf("[gobjects] chunks 0x%lx  %d objects  (no heap sweep)\n",
           (unsigned long)g.chunks, g.count);

    auto looksReal = [&](uintptr_t ctrl, uintptr_t pawn) -> bool {
        // a controller owns a PlayerState
        if (g_off.AController_PlayerState) {
            uintptr_t ps = mem.readPtr(ctrl + g_off.AController_PlayerState);
            if (!ps || (ps & 7) || !mem.vtableInModule(mem.readPtr(ps))) return false;
        }
        // and a rotation a human could be looking along -- upright means roll 0
        if (g_off.AController_ControlRotation) {
            FRotator r = mem.read<FRotator>(ctrl + g_off.AController_ControlRotation);
            if (!std::isfinite(r.Pitch) || !std::isfinite(r.Yaw) || !std::isfinite(r.Roll))
                return false;
            if (!pitchLooksHuman(r.Pitch) || !rollIsLevel(r.Roll)) return false;
            if (!std::isfinite(r.Yaw) || std::fabs(r.Yaw) > 361.0) return false;
        }
        // the pawn stands somewhere in the world
        uintptr_t root = mem.readPtr(pawn + g_off.AActor_RootComponent);
        if (!root || (root & 7) || !mem.vtableInModule(mem.readPtr(root))) return false;
        FVector p = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
        if (!std::isfinite(p.X) || !std::isfinite(p.Y) || !std::isfinite(p.Z))
            return false;
        if (p.isZero() || std::fabs(p.X) > 1e7 || std::fabs(p.Y) > 1e7) return false;
        return true;
    };

    static std::vector<uintptr_t> objs;
    static std::chrono::steady_clock::time_point lastEnum{};
    static int lastCount = 0;
    auto nowT = std::chrono::steady_clock::now();
    bool stale = objs.empty() ||
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     nowT - lastEnum).count() > 3000 ||
                 (g.count && std::abs(g.count - lastCount) > 2048);
    if (stale) {
        godirect::allObjects(mem, g, objs);
        lastEnum = nowT;
        lastCount = g.count;
        printf("[gobjects] %zu object pointers read in blocks\n", objs.size());
    }

    // Count what happens at every gate, so a run that finds nobody says which
    // test rejected everything rather than only that nothing survived.
    int nObj = 0, nVt = 0, nPawn = 0, nCycle = 0, nReal = 0;
    uintptr_t firstCycleCtrl = 0, firstCyclePawn = 0;

    for (size_t i = 0; i < objs.size(); i++) {
        uintptr_t o = objs[i];
        if (!o || (o & 7) || o < 0x10000) continue;
        nObj++;
        if (!mem.vtableInModule(mem.readPtr(o))) continue;
        nVt++;
        uintptr_t pawn = mem.readPtr(o + g_off.AController_Pawn);
        if (!pawn || (pawn & 7) || !mem.vtableInModule(mem.readPtr(pawn))) continue;
        nPawn++;
        if (mem.readPtr(pawn + g_off.APawn_Controller) != o) continue;
        nCycle++;
        if (!firstCycleCtrl) { firstCycleCtrl = o; firstCyclePawn = pawn; }
        if (!looksReal(o, pawn)) continue;   // a coincidence, not the player
        nReal++;
        printf("[gobjects] controller 0x%lx <-> pawn 0x%lx  (index %zu)\n",
               (unsigned long)o, (unsigned long)pawn, i);

        auto learnVt = [&](const char* name, uintptr_t obj, uintptr_t* slot) {
            if (!obj) return;
            uintptr_t vt = mem.readPtr(obj);
            if (vt <= mem.modbase || vt >= mem.modend) return;
            uintptr_t rva = vt - mem.modbase;
            if (*slot == rva) return;
            printf("[gobjects] %-24s = 0x%lX   (was 0x%lX)\n", name,
                   (unsigned long)rva, (unsigned long)*slot);
            *slot = rva;
        };
        learnVt("VT_APlayerController", o, &g_off.VT_APlayerController);
        learnVt("VT_APawn", pawn, &g_off.VT_APawn);
        if (g_off.AController_PlayerState)
            learnVt("VT_APlayerState",
                    mem.readPtr(o + g_off.AController_PlayerState),
                    &g_off.VT_APlayerState);

        if (g_off.APlayerCameraManager_PCOwner) {
            uintptr_t found = 0;
            for (size_t k = 0; k < objs.size(); k++) {
                uintptr_t c = objs[k];
                if (!c || (c & 7) || c < 0x10000) continue;
                if (!mem.vtableInModule(mem.readPtr(c))) continue;
                if (mem.readPtr(c + g_off.APlayerCameraManager_PCOwner) != o) continue;
                const CamFit fit = cameraIsOurs(mem, c, pawn);
                if (fit == CamFit::Class) { found = c; break; }
                if (fit == CamFit::View && !found) found = c;
            }
            if (found) {
                if (found != g_cameraMgr) {
                    g_cameraMgr = found;
                    float f = mem.read<float>(found + g_off.APlayerCameraManager_POVLoc
                                              + povFovOff());
                    if (!(f > 1.f && f < 170.f)) {
                        uintptr_t root = mem.readPtr(pawn + g_off.AActor_RootComponent);
                        FVector me{};
                        if (root && !(root & 7))
                            me = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
                        for (uintptr_t x = 0x300; x < 0x900; x += 8) {
                            FVector  L = mem.read<FVector> (found + x);
                            FRotator R = mem.read<FRotator>(found + x + povRotOff());
                            float    F = mem.read<float>   (found + x + povFovOff());
                            if (!std::isfinite(L.X) || !std::isfinite(R.Yaw) ||
                                !std::isfinite(F)) continue;
                            if (!(F > 1.f && F < 170.f)) continue;
                            if (!rollIsLevel(R.Roll) || !pitchLooksHuman(R.Pitch))
                                continue;
                            if (std::fabs(R.Yaw) > 361.0) continue;
                            if (!me.isZero() && L.dist(me) > 3000.0) continue;
                            printf("[gobjects] POVLoc derived: camera+0x%lX "
                                   "(offsets.cfg had 0x%lX, FOV there was %.1f)\n",
                                   (unsigned long)x,
                                   (unsigned long)g_off.APlayerCameraManager_POVLoc, f);
                            g_off.APlayerCameraManager_POVLoc = x;
                            f = F;
                            break;
                        }
                    }
                    printf("[gobjects] camera manager 0x%lx via PCOwner  (FOV %.1f)%s\n",
                           (unsigned long)found, f,
                           (f > 1.f && f < 170.f) ? ""
                           : "   <-- no POV block found, FOV stays fixed");
                    learnVt("VT_APlayerCameraManager", found,
                            &g_off.VT_APlayerCameraManager);
                }
            } else if (!g_cameraMgr) {
                printf("[gobjects] no camera manager points back at this controller "
                       "-- FOV stays fixed at %.0f, so boxes will not scale when "
                       "you scope\n", (double)g_fov);
            }
        }

        if (g_off.ADiscoveryCharacter_AnimSU && g_off.AnimSU_GameState) {
            uintptr_t asu = mem.readPtr(pawn + g_off.ADiscoveryCharacter_AnimSU);
            if (asu && mem.vtableInModule(mem.readPtr(asu))) {
                uintptr_t gs = mem.readPtr(asu + g_off.AnimSU_GameState);
                if (gs && mem.vtableInModule(mem.readPtr(gs))) {
                    double clock = g_off.AGameStateBase_WorldTime
                                 ? mem.read<double>(gs + g_off.AGameStateBase_WorldTime) : 0.0;
                    int32_t num = mem.read<int32_t>(gs + g_off.AGameStateBase_PlayerArray
                                                       + offsets::TArray_Num);
                    const bool clockOk = !g_off.AGameStateBase_WorldTime
                                      || (clock > 1.0 && clock < 1e7);
                    if (clockOk && num >= 1 && num < 64) {
                        // Only announce a CHANGE -- this now runs on every
                        // re-resolve, and printing each time would bury the
                        // one line that matters: the match handover.
                        if (gs != g_gameState) {
                            printf("[gobjects] gamestate 0x%lx via AnimSU  "
                                   "(clock %.1fs, %d players)%s\n",
                                   (unsigned long)gs, clock, num,
                                   g_gameState ? "   <- NEW MATCH" : "");
                            g_gameState = gs;
                            learnVt("VT_AGameStateBase", gs,
                                    &g_off.VT_AGameStateBase);
                        }
                    } else if (gs != g_gameState) {
                        printf("[gobjects] AnimSU -> 0x%lx but clock %.1f / players %d "
                               "are not sane -- keeping 0x%lx\n",
                               (unsigned long)gs, clock, num,
                               (unsigned long)g_gameState);
                    }
                }
            }
        }

        if (!g_gameState) {
            for (size_t k = 0; k < objs.size(); k++) {
                uintptr_t c = objs[k];
                if (!c || (c & 7) || c < 0x10000) continue;
                if (!mem.vtableInModule(mem.readPtr(c))) continue;
                double clk = g_off.AGameStateBase_WorldTime
                           ? mem.read<double>(c + g_off.AGameStateBase_WorldTime) : 0.0;
                if (g_off.AGameStateBase_WorldTime && !(clk > 5.0 && clk < 1e7)) continue;
                if (!validateGameState(mem, c)) continue;
                g_gameState = c;
                int32_t n = mem.read<int32_t>(c + g_off.AGameStateBase_PlayerArray
                                                + offsets::TArray_Num);
                printf("[gobjects] gamestate 0x%lx found in the object array "
                       "(clock %.1fs, %d players) -- AnimSU was unavailable\n",
                       (unsigned long)c, clk, n);
                learnVt("VT_AGameStateBase", c, &g_off.VT_AGameStateBase);
                break;
            }
        }
        {
            {
                {
                }
            }
        }
        return o;
    }
    printf("[gobjects] no usable cycle. gates: %zu pointers -> %d aligned -> "
           "%d with vtable -> %d with a pawn -> %d closed cycles -> %d passed "
           "validation\n", objs.size(), nObj, nVt, nPawn, nCycle, nReal);
    if (firstCycleCtrl) {
        // A cycle existed and validation threw it away. Say WHICH test failed,
        // with the values, instead of reporting nothing.
        uintptr_t ps = mem.readPtr(firstCycleCtrl + g_off.AController_PlayerState);
        FRotator r = mem.read<FRotator>(firstCycleCtrl + g_off.AController_ControlRotation);
        uintptr_t root = mem.readPtr(firstCyclePawn + g_off.AActor_RootComponent);
        FVector pos{};
        if (root && !(root & 7)) pos = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
        printf("           first rejected cycle: ctrl 0x%lx pawn 0x%lx\n"
               "             PlayerState 0x%lx %s\n"
               "             ControlRotation %.2f %.2f %.2f %s\n"
               "             RootComponent 0x%lx  pos %.0f %.0f %.0f %s\n",
               (unsigned long)firstCycleCtrl, (unsigned long)firstCyclePawn,
               (unsigned long)ps,
               (ps && !(ps & 7) && mem.vtableInModule(mem.readPtr(ps))) ? "ok" : "<-- FAILED",
               r.Pitch, r.Yaw, r.Roll,
               (rollIsLevel(r.Roll) && pitchLooksHuman(r.Pitch)) ? "ok" : "<-- FAILED",
               (unsigned long)root, pos.X, pos.Y, pos.Z,
               (root && !pos.isZero()) ? "ok" : "<-- FAILED");
    }
    return 0;
}

inline uintptr_t findLocalController(const Mem& mem) {
    using namespace offsets;
    if (uintptr_t viaGO = findLocalControllerViaGObjects(mem))
        return viaGO;
    auto regions = heapRegionsFor(mem);
    const uintptr_t knownVt   = mem.modbase + g_off.VT_APlayerController;
    const uintptr_t knownGsVt = mem.modbase + g_off.VT_AGameStateBase;

    auto closesCycle = [&](uintptr_t x) -> bool {
        uintptr_t pawn = mem.readPtr(x + g_off.AController_Pawn);
        if (!pawn || (pawn & 15)) return false;
        return mem.readPtr(pawn + g_off.APawn_Controller) == x;
    };

    // A controller from the heap is trusted as ours when what it points at
    // agrees: its PlayerState names the same pawn, and that pawn reaches a
    // GameState whose player list holds the PlayerState. Objects an earlier
    // match left in the heap can still close the pawn cycle, so the first
    // controller the sweep meets is not necessarily live. One that agrees is,
    // and the sweep stops there instead of reading the rest of the heap.
    uintptr_t liveGs = 0;
    auto liveGameStateOf = [&](uintptr_t ctrl) -> uintptr_t {
        const uintptr_t pawn = mem.readPtr(ctrl + g_off.AController_Pawn);
        const uintptr_t gs = gameStateOfPawn(mem, pawn);
        if (!gs) return 0;
        if (!g_off.AController_PlayerState) return gs;
        const uintptr_t ps = mem.readPtr(ctrl + g_off.AController_PlayerState);
        if (!ps || mem.readPtr(ps + g_off.APlayerState_PawnPrivate) != pawn) return 0;
        return playerListHas(mem, gs, ps) ? gs : 0;
    };

    uintptr_t viaVtable = 0;
    std::vector<uintptr_t> viaCycle;
    std::vector<uintptr_t> camCandidates;
    std::vector<uintptr_t> gsCandidates;
    const uintptr_t knownCamVt = mem.modbase + g_off.VT_APlayerCameraManager;

    // One pass over the heap, in chunks, on every core. It stops as soon as it
    // holds a controller its own objects vouch for and, when the camera class
    // is known, the camera manager that points back at it: that is all startup
    // needs. Found one after the other on a single thread, the controller and
    // then the camera each cost a sweep of their own.
    struct Chunk { uintptr_t base; size_t size; };
    const size_t CH = 32u << 20;
    std::vector<Chunk> work;
    for (const MemRegion& r : regions)
        for (uintptr_t a = r.base; a < r.base + r.size; a += CH)
            work.push_back({a, std::min(CH, (size_t)(r.base + r.size - a))});
    const bool wantCam = g_off.VT_APlayerCameraManager && g_off.APlayerCameraManager_PCOwner;
    std::atomic<size_t> next{0};
    std::atomic<bool> done{false};
    std::atomic<bool> haveGs{false};         // a GameState is in hand
    std::mutex mu;
    uintptr_t liveCtrl = 0;                  // all of these under mu
    auto camFor = [&](uintptr_t ctrl) {
        for (uintptr_t c : camCandidates)
            if (mem.readPtr(c + g_off.APlayerCameraManager_PCOwner) == ctrl) return true;
        return false;
    };
    unsigned nthreads = std::thread::hardware_concurrency();
    nthreads = std::max(2u, std::min(16u, nthreads));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nthreads; t++) {
        pool.emplace_back([&]() {
            std::vector<unsigned char> b(CH + 0x600);
            const size_t need = (g_off.AController_Pawn / 8) + 2;
            for (;;) {
                if (done.load(std::memory_order_relaxed)) return;
                const size_t k = next.fetch_add(1);
                if (k >= work.size()) return;
                const Chunk& ck = work[k];
                size_t got = 0;
                if (!mem.read_raw_partial(ck.base, b.data(), ck.size + 0x600, got) || got < 0x600) {
                    if (!mem.read_raw_partial(ck.base, b.data(), ck.size, got) || got < 0x600)
                        continue;
                }
                const uint64_t* q = reinterpret_cast<const uint64_t*>(b.data());
                const size_t nq = got / 8;
                for (size_t i = 0; i + need < nq; i += 2) {
                    if (i * 8 >= ck.size) break;
                    const uint64_t vt = q[i];
                    if (!mem.vtableInModule(vt)) continue;
                    const uintptr_t x = ck.base + i * 8;
                    if (wantCam && vt == knownCamVt) {
                        std::lock_guard<std::mutex> lk(mu);
                        if (camCandidates.size() < 64) camCandidates.push_back(x);
                        if (liveCtrl &&
                            mem.readPtr(x + g_off.APlayerCameraManager_PCOwner) == liveCtrl)
                            done = true;
                    }
                    if (vt == knownGsVt) {
                        std::lock_guard<std::mutex> lk(mu);
                        if (!g_gameState && validateGameState(mem, x)) {
                            g_gameState = x;   // same pass, no second scan
                            haveGs = true;
                        }
                    }
                    // No usable GameState vtable (blank build, or it moved in a
                    // patch)? Then collect candidates structurally in the same
                    // pass and let the match clock decide between them afterwards.
                    if (g_off.AGameStateBase_PlayerArray) {
                        size_t ds = g_off.AGameStateBase_PlayerArray / 8;
                        if (i + ds + 1 < nq) {
                            uint64_t d = q[i + ds];
                            int32_t  m = (int32_t)(q[i + ds + 1] & 0xFFFFFFFFu);
                            if (d && !(d & 7) && m >= 2 && m <= 64 &&
                                !haveGs.load(std::memory_order_relaxed)) {
                                // Checked outside the lock: plenty of objects
                                // have a small list at this offset, and holding
                                // it while each is read would put every thread
                                // back in single file.
                                bool wanted;
                                {
                                    std::lock_guard<std::mutex> lk(mu);
                                    wanted = !g_gameState && !liveGs && gsCandidates.size() < 64;
                                }
                                if (wanted && validateGameState(mem, x)) {
                                    std::lock_guard<std::mutex> lk(mu);
                                    if (gsCandidates.size() < 64) gsCandidates.push_back(x);
                                }
                            }
                        }
                    }
                    if (vt == knownVt) {
                        if (closesCycle(x)) {
                            const uintptr_t gs = liveGameStateOf(x);
                            std::lock_guard<std::mutex> lk(mu);
                            if (!liveCtrl) viaVtable = x;
                            if (gs && !liveCtrl) {
                                liveCtrl = x;
                                liveGs = gs;
                                viaVtable = x;
                                haveGs = true;
                                if (!wantCam || camFor(x)) done = true;
                            }
                        }
                        continue;
                    }
                    // fallback candidates: any object closing the cycle
                    uint64_t pawn = q[i + g_off.AController_Pawn / 8];
                    if (!pawn || (pawn & 15) || pawn == x) continue;
                    if (!mem.vtableInModule(mem.readPtr(pawn))) continue;
                    if (mem.readPtr(pawn + g_off.APawn_Controller) == x) {
                        std::lock_guard<std::mutex> lk(mu);
                        viaCycle.push_back(x);
                    }
                }
            }
        });
    }
    for (auto& th : pool) th.join();
    if (liveGs) g_gameState = liveGs;
    std::vector<unsigned char> buf((32u << 20) + 0x600);

    if (!g_gameState && !gsCandidates.empty()) {
        g_gameState = pickGameStateByClock(mem, gsCandidates);
        if (g_gameState) {
            uintptr_t gvt = mem.readPtr(g_gameState);
            if (gvt > mem.modbase && gvt < mem.modend)
                g_off.VT_AGameStateBase = gvt - mem.modbase;
            printf("[reader] derived VT_AGameStateBase 0x%lX, VT_APlayerState 0x%lX\n",
                   (unsigned long)g_off.VT_AGameStateBase,
                   (unsigned long)g_off.VT_APlayerState);
        }
    }

    // The camera manager for this controller. The controller's own
    // PlayerCameraManager pointer is the direct way, since the engine spawns
    // the camera manager on clients too. Without that offset the camera is
    // matched by its PCOwner back-pointer instead, and because more than one
    // object holds the controller at that offset, a match has to be the
    // camera class or at least carry a real view near our pawn.
    auto pickCamera = [&](uintptr_t ctrl) {
        if (g_cameraMgr && g_off.APlayerCameraManager_PCOwner &&
            mem.readPtr(g_cameraMgr + g_off.APlayerCameraManager_PCOwner) != ctrl)
            g_cameraMgr = 0;                    // the last match's camera
        if (g_off.APlayerController_CameraManager) {
            const uintptr_t c = mem.readPtr(ctrl + g_off.APlayerController_CameraManager);
            if (c && !(c & 7) && mem.vtableInModule(mem.readPtr(c)) &&
                (!g_off.APlayerCameraManager_PCOwner ||
                 mem.readPtr(c + g_off.APlayerCameraManager_PCOwner) == ctrl)) {
                if (c != g_cameraMgr)
                    printf("[reader] APlayerCameraManager = 0x%lx (the controller's own "
                           "pointer)\n", c);
                g_cameraMgr = c;
                return;
            }
        }
        if (g_cameraMgr || !g_off.APlayerCameraManager_PCOwner) return;
        const uintptr_t pawn = mem.readPtr(ctrl + g_off.AController_Pawn);
        for (uintptr_t c : camCandidates) {
            if (mem.readPtr(c + g_off.APlayerCameraManager_PCOwner) != ctrl) continue;
            g_cameraMgr = c;
            printf("[reader] APlayerCameraManager = 0x%lx (camera class, PCOwner match)\n", c);
            return;
        }
        const size_t slot = g_off.APlayerCameraManager_PCOwner / 8;
        int notCamera = 0;
        for (const MemRegion& r : regions) {
            for (uintptr_t a = r.base; a < r.base + r.size; ) {
                size_t n = std::min((size_t)(32u << 20), (size_t)(r.base + r.size - a));
                size_t got = 0;
                if (!mem.read_raw_partial(a, buf.data(), n + 0x600, got) || got < 0x600) {
                    if (!mem.read_raw_partial(a, buf.data(), n, got) || got < 0x600) { a += n; continue; }
                }
                const uint64_t* q2 = reinterpret_cast<const uint64_t*>(buf.data());
                size_t nq2 = got / 8;
                for (size_t i = 0; i + slot < nq2; i += 2) {
                    if (i * 8 >= n) break;
                    if (q2[i + slot] != ctrl) continue;
                    if (!mem.vtableInModule(q2[i])) continue;   // a real object
                    uintptr_t x = a + i * 8;
                    const CamFit fit = cameraIsOurs(mem, x, pawn);
                    if (fit == CamFit::None) { notCamera++; continue; }
                    g_cameraMgr = x;
                    printf("[reader] APlayerCameraManager = 0x%lx (%s, found by PCOwner "
                           "back-pointer)\n", x,
                           fit == CamFit::Class ? "camera class" : "its POV is a real view");
                    return;
                }
                a += n;
            }
        }
        printf("[reader] WARNING: %d object(s) hold the controller at PCOwner and none "
               "is a camera - falling back to ControlRotation + BaseEyeHeight "
               "(set g_fov to your in-game FOV)\n", notCamera);
    };

    if (viaVtable) {
        printf("[reader] local APlayerController = 0x%lx (known vtable RVA 0x%X, cycle OK)\n",
               viaVtable, (unsigned)g_off.VT_APlayerController);
        pickCamera(viaVtable);
        return viaVtable;
    }
    if (viaCycle.size() == 1) {
        uintptr_t x = viaCycle[0];
        printf("[reader] local APlayerController = 0x%lx via cycle; vtable RVA is now 0x%lx\n"
               "         (moved - update g_off.VT_APlayerController)\n",
               x, mem.readPtr(x) - mem.modbase);
        pickCamera(x);
        return x;
    }
    if (viaCycle.empty()) {
        printf("[reader] no Controller<->Pawn cycle found - are you in a match?\n");
        return 0;
    }

    std::vector<uintptr_t> real;
    for (uintptr_t x : viaCycle) {
        uintptr_t pawn = mem.readPtr(x + g_off.AController_Pawn);
        if (g_off.AController_PlayerState) {
            uintptr_t ps = mem.readPtr(x + g_off.AController_PlayerState);
            if (!ps || (ps & 7) || !mem.vtableInModule(mem.readPtr(ps))) continue;
        }
        if (g_off.AController_ControlRotation) {
            FRotator r = mem.read<FRotator>(x + g_off.AController_ControlRotation);
            if (!std::isfinite(r.Yaw) || std::fabs(r.Yaw) > 361.0) continue;
            if (!pitchLooksHuman(r.Pitch) || !rollIsLevel(r.Roll)) continue;
        }
        uintptr_t root = pawn ? mem.readPtr(pawn + g_off.AActor_RootComponent) : 0;
        if (!root || (root & 7) || !mem.vtableInModule(mem.readPtr(root))) continue;
        FVector p = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
        if (!std::isfinite(p.X) || p.isZero() || std::fabs(p.X) > 1e7) continue;
        real.push_back(x);
    }
    printf("[reader] %zu cycle(s) found, %zu behave like a real player\n",
           viaCycle.size(), real.size());
    if (real.size() == 1 || (real.size() > 1 && viaCycle.size() > 1)) {
        uintptr_t x = real[0];
        printf("[reader] local APlayerController = 0x%lx via cycle + behaviour; "
               "vtable RVA is now 0x%lx\n", x, mem.readPtr(x) - mem.modbase);
        g_off.VT_APlayerController = mem.readPtr(x) - mem.modbase;
        uintptr_t pawn = mem.readPtr(x + g_off.AController_Pawn);
        if (pawn) g_off.VT_APawn = mem.readPtr(pawn) - mem.modbase;
        pickCamera(x);
        return x;
    }
    printf("[reader] none of the %zu cycles behaves like a player - "
           "not guessing.\n", viaCycle.size());
    return 0;
}

// Touches no window, no GL, no X11.
inline void dumpDiagnostics(const Mem& mem, uintptr_t uworld) {
    using namespace offsets;
    printf("\n================ DIAGNOSTIC DUMP ================\n");
    printf("module      0x%lx - 0x%lx\n", mem.modbase, mem.modend);
    printf(".rdata      0x%lx - 0x%lx\n", mem.rdataStart, mem.rdataEnd);
    printf("UWorld      0x%lx  vtRVA 0x%lx\n", uworld, mem.readPtr(uworld) - mem.modbase);
    printf("  PersistentLevel 0x%lx   NetDriver 0x%lx   Levels.Num %d\n",
           mem.readPtr(uworld + g_off.UWorld_PersistentLevel),
           mem.readPtr(uworld + g_off.UWorld_NetDriver),
           mem.read<int32_t>(uworld + g_off.UWorld_Levels + TArray_Num));

    printf("\n[scan] resolving local player + GameState...\n");
    uintptr_t ctrl = findLocalController(mem);
    if (!ctrl) { printf("FAIL: no local controller\n"); return; }
    uintptr_t pawn = mem.readPtr(ctrl + g_off.AController_Pawn);
    uintptr_t ps   = mem.readPtr(ctrl + g_off.AController_PlayerState);
    printf("Controller  0x%lx  vtRVA 0x%lx\n", ctrl, mem.readPtr(ctrl) - mem.modbase);
    printf("Pawn        0x%lx  vtRVA 0x%lx\n", pawn, pawn ? mem.readPtr(pawn) - mem.modbase : 0);
    printf("PlayerState 0x%lx\n", ps);

    // camera chain - the most likely cause of "everything projects off-screen"
    // Diagnostic only. Uses the DERIVED camera offset; there is no compiled
    // fallback, because a stale one would report "valid object" for the wrong
    // field and send you chasing a camera bug that does not exist.
    uintptr_t cam = 0;
    if (g_off.APlayerCameraManager_PCOwner) {
        cam = mem.readPtr(ctrl + g_off.APlayerCameraManager_PCOwner);
        printf("\n[camera] via PCOwner @ctrl+0x%X = 0x%lx  %s\n",
               (unsigned)g_off.APlayerCameraManager_PCOwner, cam,
               (cam && mem.vtableInModule(mem.readPtr(cam))) ? "(valid object)"
                                                            : "<-- INVALID");
    } else {
        printf("\n[camera] no derived camera offset -- run the update tool\n");
    }
    if (cam && mem.vtableInModule(mem.readPtr(cam))) {
        uintptr_t povLoc = cam + g_off.APlayerCameraManager_POVLoc;
        FVector  L = mem.read<FVector> (povLoc);
        FRotator R = mem.read<FRotator>(povLoc + povRotOff());
        float    F = mem.read<float>   (povLoc + povFovOff());
        printf("  POV loc  %.1f %.1f %.1f\n", L.X, L.Y, L.Z);
        printf("  POV rot  %.2f %.2f %.2f\n", R.Pitch, R.Yaw, R.Roll);
        printf("  POV FOV  %.2f  %s\n", F,
               (F > 1.f && F < 170.f) ? "(sane)" : "<-- INSANE, camera chain is wrong");
    }
    printf("  (compare: g_off.AController_ControlRotation = %.2f %.2f %.2f  <- known good)\n",
           mem.read<FRotator>(ctrl + g_off.AController_ControlRotation).Pitch,
           mem.read<FRotator>(ctrl + g_off.AController_ControlRotation).Yaw,
           mem.read<FRotator>(ctrl + g_off.AController_ControlRotation).Roll);

    // self position
    uintptr_t root = pawn ? mem.readPtr(pawn + g_off.AActor_RootComponent) : 0;
    FVector selfPos{};
    if (root) selfPos = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
    printf("\n[self] RootComponent 0x%lx  pos %.1f %.1f %.1f\n",
           root, selfPos.X, selfPos.Y, selfPos.Z);

    // entity list
    if (!g_gameState) { printf("\nFAIL: no GameState\n"); return; }
    uintptr_t arr = mem.readPtr(g_gameState + g_off.AGameStateBase_PlayerArray + TArray_Data);
    int32_t   num = mem.read<int32_t>(g_gameState + g_off.AGameStateBase_PlayerArray + TArray_Num);
    printf("\n[entities] GameState 0x%lx  PlayerArray Data=0x%lx Num=%d\n",
           g_gameState, arr, num);
    if (!arr || num <= 0 || num > 64) { printf("FAIL: bad PlayerArray\n"); return; }
    printf("  %-3s %-16s %-16s %-22s %9s %s\n", "#", "PlayerState", "Pawn", "position", "dist(m)", "name");
    for (int i = 0; i < num; i++) {
        uintptr_t e = mem.readPtr(arr + i * 8);
        if (!e) continue;
        uintptr_t p = mem.readPtr(e + g_off.APlayerState_PawnPrivate);
        std::string nm = readFString(mem, e + g_off.APlayerState_DisplayName);
        std::string tag = readFString(mem, e + g_off.APlayerState_Discriminator);
        FVector pos{};
        if (p) {
            uintptr_t rc = mem.readPtr(p + g_off.AActor_RootComponent);
            if (rc) pos = mem.read<FVector>(rc + g_off.USceneComponent_RelLocation);
        }
        double d = pos.dist(selfPos) / 100.0;
        printf("  %-3d 0x%-14lx 0x%-14lx %7.0f %7.0f %6.0f %8.1f  %s#%s\n",
               i, e, p, pos.X, pos.Y, pos.Z, d, nm.c_str(), tag.c_str());
    }
    printf("================================================\n\n");
}

// Main reader thread
inline bool worldStillValid(const Mem& mem, uintptr_t ctrl) {
    if (!ctrl || !mem.vtableInModule(mem.readPtr(ctrl))) return false;
    if (!g_gameState || !mem.vtableInModule(mem.readPtr(g_gameState))) return false;
    // PlayerArray must still look like a roster.
    int32_t num = mem.read<int32_t>(g_gameState + g_off.AGameStateBase_PlayerArray
                                    + offsets::TArray_Num);
    if (num < 1 || num > 128) return false;
    uintptr_t data = mem.readPtr(g_gameState + g_off.AGameStateBase_PlayerArray);
    if (!data || (data & 7)) return false;
    return true;
}

// How `drawn.hpp` reads a character's components out of the running game.
struct LevelSource : lvl::Source {
    const Mem& mem;
    explicit LevelSource(const Mem& m) : mem(m) {}
    bool read(uintptr_t addr, void* buf, size_t n) const override { return mem.read_raw(addr, buf, n); }
    uintptr_t base() const override { return mem.modbase; }
};

inline lvl::Keys levelKeys() {
    lvl::Keys k;
    k.proxy = g_off.Primitive_SceneProxy;
    k.staticMesh = g_off.UStaticMeshComponent_StaticMesh;
    k.vtMesh = g_off.VT_StaticMesh;
    k.owned = g_off.AActor_OwnedComponents;
    k.bounds = g_off.USceneComponent_Bounds;
    return k;
}

// Which of a sample's fields is the on-screen stamp, as the judge last
// decided, and the newest frame's time by its clock then, 0 until it has one.
// What a character is drawn as is told by what of theirs was last drawn on
// screen; the other stamp is written for the shadows too, and a body a prop
// hides goes on being drawn into them.
inline int g_onScreenField = 2;
inline double g_stampNow = 0.0;

// What else of a character's own is drawn is found by walking what it owns,
// a read for every component, and that changes only when a part or a prop
// comes or goes. So the walk is done again this often, in seconds, and what
// it found is checked each frame by its proxy in between.
inline constexpr double kLookEvery = 0.5;

// What a character is drawn as (lvl::drawnOf). Its body is its own mesh and
// the other meshes of its class in the renderer, stamped by the freshest of
// them, field by field: some skins keep the main mesh in the renderer and
// never draw it, drawing the body through the others, its bones still posing
// them. A prop (lvl::propInPlace) is stamped instead, with the lines, the aim
// and the shot going by its box; its bones go on posing the person under it,
// and are kept for drawing them where that is asked for.
inline void readDrawn(const Mem& mem, uintptr_t pawn, EntityData& ent) {
    ent.prop = 0;
    ent.drawnParts = 0;
    ent.propOwnMesh = false;
    ent.propParts = 0;
    ent.propOutFor = 0.f;
    // `since`: the newest frame's time when this mesh was first looked at;
    // `outAt` and `outWall`: when it was seen out of the renderer, by that
    // clock and by the wall's, while it is out; `spawned`: when the character
    // came into the list or back from the dead.
    struct Look {
        lvl::Drawn d;
        uintptr_t mesh = 0;
        std::chrono::steady_clock::time_point at{}, outWall{}, spawned{};
        double since = 0.0, outAt = 0.0;
        bool out = false, dead = false;
    };
    static std::unordered_map<uintptr_t, Look> s_looks;
    if (s_looks.size() > 256) s_looks.clear();
    const auto now = std::chrono::steady_clock::now();
    if (ent.health <= 0.0) {
        if (const auto it = s_looks.find(pawn); it != s_looks.end()) {
            it->second.out = false;
            it->second.dead = true;
        }
        return;
    }
    if (!ent.mesh || !g_off.Primitive_SceneProxy) return;
    const LevelSource src(mem);
    const lvl::Keys keys = levelKeys();
    const auto fresh = s_looks.find(pawn) == s_looks.end();
    Look& look = s_looks[pawn];
    if (fresh || look.dead) {
        look.spawned = now;
        look.dead = false;
    }
    const bool own = mem.readPtr(ent.mesh + g_off.Primitive_SceneProxy) != 0;
    // Walked again as its own mesh goes out of the renderer, and each frame it
    // stays out until a prop is found: a prop comes as the mesh goes.
    if (look.mesh != ent.mesh || look.at == std::chrono::steady_clock::time_point{}
        || std::chrono::duration<double>(now - look.at).count() >= kLookEvery
        || (!own && (!look.out || !look.d.prop))) {
        if (look.mesh != ent.mesh) {
            look.since = 0.0;
            look.out = false;
        }
        look.d = lvl::drawnOf(src, keys, pawn, ent.mesh);
        look.mesh = ent.mesh;
        look.at = now;
    }
    // A clock gone back is a new level's, and what was first looked at in
    // the old one was not looked at in this one.
    if (look.since <= 0.0 || look.since > g_stampNow + 5.0) look.since = g_stampNow;
    const int f = std::clamp(g_onScreenField, 0, vis::kNeighbours - 1);
    const vis::Sample main = ent.renderStamps;
    vis::Sample others{};
    std::vector<uintptr_t> drawing;
    for (uintptr_t c : look.d.parts) {
        vis::Sample s;
        if (!mem.readPtr(c + g_off.Primitive_SceneProxy) || !heldStamps(mem, c, s)) continue;
        for (int i = 0; i < vis::kNeighbours; i++) others.v[i] = std::max(others.v[i], s.v[i]);
        drawing.push_back(c);
    }
    const int parts = (int)drawing.size();
    vis::Sample body = main;
    for (int i = 0; i < vis::kNeighbours && parts; i++) body.v[i] = std::max(main.v[i], others.v[i]);
    if (own) look.out = false;
    else if (!look.out) {
        look.out = true;
        look.outWall = now;
        look.outAt = g_stampNow;
    }
    lvl::BodyState bs;
    bs.self = ent.isSelf;
    bs.spawnedFor = std::chrono::duration<double>(now - look.spawned).count();
    bs.mainThere = own;
    bs.outAt = look.out ? look.outAt : 0.0;
    bs.mainOn = main.v[f];
    bs.others = parts > 0;
    bs.othersOn = others.v[f];
    double box[6];
    vis::Sample prop{};
    if (look.since > 0.0 && look.d.prop && lvl::propStill(src, keys, look.d.prop, box) && heldStamps(mem, look.d.prop, prop)
        && lvl::propInPlace(prop.v[f], look.since, bs)) {
        ent.prop = look.d.prop;
        ent.propAt = {box[0], box[1], box[2]};
        ent.propHalf = {box[3], box[4], box[5]};
        ent.propOwnMesh = own;
        ent.propParts = parts;
        ent.propOutFor = look.out ? (float)std::chrono::duration<double>(now - look.outWall).count() : 0.f;
        ent.mesh = look.d.prop;
        ent.renderStamps = prop;
        ent.lastRenderTime = prop.v[2];
        return;
    }
    if (!parts) return;
    // Said in the log where its own mesh is out of the renderer and the others
    // draw the body.
    if (!own) ent.drawnParts = parts;
    ent.renderStamps = body;
    ent.lastRenderTime = body.v[2];
}


// For the log: what a character owns that is in the renderer, and how long
// before `now` each was last drawn on screen, read from `field`. A component
// is in the renderer when its proxy is an object of the game's own; meshes of
// the character's own mesh's class and static meshes are told apart, anything
// else is given by where its class sits in the image.
inline std::string drawnInventory(const Mem& mem, uintptr_t pawn, const FVector& root, int field, double now) {
    const uintptr_t mesh = (pawn && g_off.APawn_Mesh) ? mem.readPtr(pawn + g_off.APawn_Mesh) : 0;
    const lvl::Keys k = levelKeys();
    const LevelSource src(mem);
    std::vector<uintptr_t> comps;
    if (!mesh || !g_off.Primitive_SceneProxy || !g_off.Mesh_LastRenderTime || !lvl::ownedBy(src, pawn, k.owned, comps))
        return "what it owns could not be read";
    const uintptr_t cls = mem.readPtr(mesh);
    field = std::clamp(field, 0, vis::kNeighbours - 1);
    // Seconds since, or kNever for a stamp that is not a time.
    constexpr double kNever = -1e9;
    auto ago = [&](uintptr_t c) {
        float raw[vis::kNeighbours] = {0, 0, 0, 0, 0};
        if (!mem.read_raw(c + g_off.Mesh_LastRenderTime + vis::kOffsets[0], raw, sizeof raw)) return kNever;
        const float s = raw[field];
        return (std::isfinite(s) && s > 0.f && s < 1e7f) ? std::max(0.0, now - (double)s) : kNever;
    };
    auto inRenderer = [&](uintptr_t c) {
        const uintptr_t proxy = mem.readPtr(c + g_off.Primitive_SceneProxy);
        return proxy && !(proxy & 7) && !mem.vtableInModule(proxy) && mem.vtableIsReal(mem.readPtr(proxy));
    };
    auto when = [&](double s) {
        char b[32];
        if (s <= kNever) return std::string("never");
        snprintf(b, sizeof b, "%.1f s ago", s);
        return std::string(b);
    };
    char b[256];
    std::string out;
    snprintf(b, sizeof b, "it owns %zu components; its mesh is %s, on screen %s", comps.size(),
             inRenderer(mesh) ? "in the renderer" : "not in the renderer", when(ago(mesh)).c_str());
    out += b;
    int parts = 0, statics = 0, others = 0;
    double partsAgo = kNever, most = -1.0, bigAgo = kNever, big[6] = {0, 0, 0, 0, 0, 0};
    std::string otherList;
    for (uintptr_t c : comps) {
        if (c == mesh) continue;
        const uintptr_t vt = mem.readPtr(c);
        if (!mem.vtableInModule(vt) || !inRenderer(c)) continue;
        if (vt == cls) {
            parts++;
            const double a = ago(c);
            if (a > kNever && (partsAgo <= kNever || a < partsAgo)) partsAgo = a;
            continue;
        }
        double bx[6];
        const bool boxed = k.bounds && mem.read_raw(c + k.bounds, bx, sizeof bx) && lvl::boxFine(bx);
        const uintptr_t sm = k.staticMesh ? mem.readPtr(c + k.staticMesh) : 0;
        if (sm && !(sm & 7) && k.vtMesh && mem.readPtr(sm) == mem.modbase + k.vtMesh) {
            statics++;
            if (boxed && lvl::volumeOf(bx) > most) {
                most = lvl::volumeOf(bx);
                std::copy(bx, bx + 6, big);
                bigAgo = ago(c);
            }
            continue;
        }
        if (++others > 3) continue;
        if (boxed)
            snprintf(b, sizeof b, "%sclass +0x%lX, %.0f x %.0f x %.0f cm, on screen %s", otherList.empty() ? "" : "; ",
                     (unsigned long)(vt - mem.modbase), bx[3] * 2.0, bx[4] * 2.0, bx[5] * 2.0, when(ago(c)).c_str());
        else
            snprintf(b, sizeof b, "%sclass +0x%lX, no box", otherList.empty() ? "" : "; ", (unsigned long)(vt - mem.modbase));
        otherList += b;
    }
    snprintf(b, sizeof b, "; %d other meshes of its class in it, the freshest on screen %s", parts, when(partsAgo).c_str());
    out += b;
    if (statics && most >= 0.0) {
        const double side = std::hypot(big[0] - root.X, big[1] - root.Y);
        snprintf(b, sizeof b, "; %d static meshes, the largest %.0f x %.0f x %.0f cm, %.0f cm to the side of the root and "
                 "%+.0f cm above it, on screen %s", statics, big[3] * 2.0, big[4] * 2.0, big[5] * 2.0, side,
                 big[2] - root.Z, when(bigAgo).c_str());
        out += b;
    } else {
        snprintf(b, sizeof b, "; %d static meshes", statics);
        out += b;
    }
    snprintf(b, sizeof b, "; %d of other classes%s%s", others, others ? ": " : "", otherList.c_str());
    out += b;
    return out;
}

// A log beside settings.cfg, a line at a time with the time of day in front.
// A match played is then enough to see why something went as it did, with
// nothing pasted. More than one thread may write to one.
struct LogFile {
    explicit LogFile(const char* name) : name(name) {}
    const char* name;
    FILE* f = nullptr;
    bool tried = false;
    std::mutex m;
    void say(const char* fmt, ...) {
        std::lock_guard<std::mutex> lk(m);
        if (!f && !tried) {
            tried = true;
            const std::string& sp = settingsPath();
            const size_t slash = sp.find_last_of('/');
            const std::string path = (slash == std::string::npos ? std::string() : sp.substr(0, slash + 1))
                                   + name;
            struct stat st{};
            if (::stat(path.c_str(), &st) == 0 && st.st_size > 20 * 1024 * 1024)
                std::rename(path.c_str(), (path + ".old").c_str());
            f = fopen(path.c_str(), "a");
        }
        if (!f) return;
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        const int ms = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(
                                 now.time_since_epoch()).count() % 1000);
        std::tm tmv{};
        localtime_r(&tt, &tmv);
        fprintf(f, "%02d:%02d:%02d.%03d ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fflush(f);
    }
};

// What visibility saw: every player's stamps a second, and at once whatever
// has gone wrong before: someone leaving the list, a verdict turning, a stamp
// reading ahead of now, the game standing still, a mesh drawn for one frame,
// and PAGE DOWN pressed over a verdict that looked wrong.
inline LogFile g_visLog{ "vis.log" };

// What rapid fire clicked: a line a hold of its button, with when each click
// began against when the button was let go, and PAGE DOWN pressed after a shot
// that should not have come.
inline LogFile g_fireLog{ "rapid.log" };

inline void readerThread(uintptr_t UWorld2f) {
    using namespace offsets;
    auto& mem = g_mem;

    (void)UWorld2f;

    // Preferred path: the engine's object array, which gives every live object
    // by index, so the player is found by reading rather than by searching. The
    // heap sweep is kept for when the array's constants are missing or do not
    // decode, which is what a game patch does to them.
    uintptr_t localCtrl = 0, localPawn = 0;
    if (!localCtrl) {
        printf("[reader] resolving the local player...\n");
        localCtrl = findLocalController(mem);
        localPawn = mem.readPtr(localCtrl + g_off.AController_Pawn);
    }
    if (!localCtrl)
        printf("[reader] no local player yet -- will keep looking (menu? loading?)\n");
    printf("[reader] Pawn = 0x%lx   PlayerState = 0x%lx\n",
           localPawn, mem.readPtr(localCtrl + g_off.AController_PlayerState));
    if (g_gameState)
        printf("[reader] GameState = 0x%lx   PlayerArray.Num = %d\n", g_gameState,
               mem.read<int32_t>(g_gameState + g_off.AGameStateBase_PlayerArray + TArray_Num));

    auto lastScan = std::chrono::steady_clock::now();

    while (g_running) {
        auto t0 = std::chrono::steady_clock::now();

        // Follow our own pawn to the GameState. A new match brings a new one,
        // and this switches on the first frame, instead of waiting for the old
        // one to stop validating and a sweep to find the next.
        if (localCtrl && mem.vtableInModule(mem.readPtr(localCtrl))) {
            const uintptr_t gs = gameStateOfPawn(
                mem, mem.readPtr(localCtrl + g_off.AController_Pawn), g_gameState);
            if (gs && gs != g_gameState) {
                printf("[reader] GameState 0x%lx, reached from our pawn%s\n", gs,
                       g_gameState ? " (a new match)" : "");
                g_gameState = gs;
            }
        }

        // Re-resolve when the cached objects die (match end, map change, or the
        // tool started at the menu). The scan walks the heap, so it is rate
        // limited to once every 2s rather than run every frame.
        if (!worldStillValid(mem, localCtrl)) {
            // The chain costs six reads, so it can be re-walked every frame --
            // no rate limit and nothing stale to carry across a match change.
            bool got = false;
            if (!got &&
                std::chrono::duration_cast<std::chrono::milliseconds>(t0 - lastScan).count() > 2000) {
                lastScan = t0;
                g_entityCount = 0;
                // The sweep only looks for a GameState while none is held, so
                // the last match's has to be let go or it is never replaced.
                if (g_gameState && !validateGameState(mem, g_gameState)) g_gameState = 0;
                uintptr_t found = findLocalController(mem);
                if (found) {
                    localCtrl = found;
                    localPawn = mem.readPtr(localCtrl + g_off.AController_Pawn);
                    printf("[reader] re-resolved by sweep: controller 0x%lx  gamestate 0x%lx\n",
                           localCtrl, g_gameState);
                }
            }
            if (!worldStillValid(mem, localCtrl)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                g_localPawn.store(0, std::memory_order_relaxed);
                continue;                       // nothing live to read yet
            }
        }

        // ── local character (changes on respawn)
        uintptr_t ackpawn = mem.readPtr(localCtrl + g_off.AController_Pawn);
        g_localPawn.store(ackpawn, std::memory_order_relaxed);

        // ── camera snapshot
        {
            ViewInfo vi;
            if (g_off.AController_ControlRotation)
                vi.Rotation = mem.read<FRotator>(localCtrl + g_off.AController_ControlRotation);
            uintptr_t camPawn = ackpawn ? ackpawn : localPawn;
            if (camPawn) {
                uintptr_t rc = mem.readPtr(camPawn + g_off.AActor_RootComponent);
                if (rc) {
                    vi.Location = mem.read<FVector>(rc + g_off.USceneComponent_RelLocation);
                    float eye = g_off.APawn_BaseEyeHeight
                              ? mem.read<float>(camPawn + g_off.APawn_BaseEyeHeight) : 0.f;
                    if (eye > 0.f && eye < 400.f) vi.Location.Z += eye;
                }
            }
            vi.FOV = g_fov;
            if (vi.FOV < 1.f || vi.FOV > 170.f) vi.FOV = 90.f;

            // Prefer the real POV, resolved by PCOwner during the startup scan.
            // The controller's own pointer is read every frame, so a camera
            // manager replaced during the session is picked up at once.
            if (g_off.APlayerController_CameraManager) {
                const uintptr_t c = mem.readPtr(localCtrl + g_off.APlayerController_CameraManager);
                if (c && c != g_cameraMgr && !(c & 7) && mem.vtableInModule(mem.readPtr(c)))
                    g_cameraMgr = c;
            }
            uintptr_t camMgr = g_off.APlayerCameraManager_POVLoc ? g_cameraMgr : 0;
            if (camMgr && mem.vtableInModule(mem.readPtr(camMgr))) {
                uintptr_t povLoc = camMgr + g_off.APlayerCameraManager_POVLoc;
                float f = mem.read<float>(povLoc + povFovOff());
                if (f > 1.f && f < 170.f) {
                    vi.Location = mem.read<FVector> (povLoc);
                    vi.Rotation = mem.read<FRotator>(povLoc + povRotOff());
                    vi.FOV      = f;
                }
            }

            {
                static const bool cDbg = getenv("ESP_DEBUG") != nullptr;
                static int cN = 0;
                if (cDbg && (cN++ % 120) == 0) {
                    FRotator ctrlRot = mem.read<FRotator>(
                        localCtrl + g_off.AController_ControlRotation);
                    printf("[cam] %s  loc %.0f %.0f %.0f  rot %.1f %.1f %.1f  fov %.1f"
                           "   | ControlRotation %.1f %.1f %.1f\n",
                           g_cameraMgr ? "POV" : "derived",
                           vi.Location.X, vi.Location.Y, vi.Location.Z,
                           vi.Rotation.Pitch, vi.Rotation.Yaw, vi.Rotation.Roll,
                           vi.FOV,
                           ctrlRot.Pitch, ctrlRot.Yaw, ctrlRot.Roll);
                }
            }

            std::lock_guard<std::mutex> lk(g_camMtx);
            g_camView = vi;
        }

        // ── local squad index
        // AEmbarkPlayerStateBase::Squad is the squad actor itself, one object
        // shared by squadmates, so comparing it needs no index to be right.
        // The squad component on the pawn is the way when that is missing.
        const bool squadByState = g_off.APlayerState_Squad != 0;
        const bool squads = g_off.ADiscoveryCharacter_Squad && g_off.Squad_Index;
        int localteam = -1;
        uintptr_t localSquad = 0;
        if (squadByState && g_off.AController_PlayerState) {
            const uintptr_t lps = mem.readPtr(localCtrl + g_off.AController_PlayerState);
            if (lps) localSquad = mem.readPtr(lps + g_off.APlayerState_Squad);
        } else if (ackpawn && squads) {
            uintptr_t sc = mem.readPtr(ackpawn + g_off.ADiscoveryCharacter_Squad);
            if (sc) localteam = mem.read<int32_t>(sc + g_off.Squad_Index);
        }

        // ── GameState → PlayerArray
        uintptr_t gameState    = g_gameState;
        uintptr_t playerArrPtr = mem.readPtr(gameState + g_off.AGameStateBase_PlayerArray
        + TArray_Data);
        int32_t   playerCount  = mem.read<int32_t>(gameState + g_off.AGameStateBase_PlayerArray
        + TArray_Num);

        if (!playerArrPtr || playerCount <= 0 || playerCount > kMaxEntities) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // ── self position for distance
        FVector selfPos;
        if (ackpawn) {
            uintptr_t root = mem.readPtr(ackpawn + g_off.AActor_RootComponent);
            if (root) selfPos = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
        }

        // ── read all player states in one batch
        std::vector<uintptr_t> psArr(playerCount);
        mem.read_raw(playerArrPtr, psArr.data(), playerCount * sizeof(uintptr_t));

        // Squads are numbered in the order they are first seen, and the
        // numbering lasts as long as the GameState does, so a squad keeps its
        // colour while players join, leave and die.
        static std::map<uintptr_t, int> s_squadNo;
        static uintptr_t s_squadGs = 0;
        if (s_squadGs != gameState) { s_squadNo.clear(); s_squadGs = gameState; }
        if (squadByState && !localSquad && ackpawn) {
            for (int i = 0; i < playerCount; i++)
                if (psArr[i] && mem.readPtr(psArr[i] + g_off.APlayerState_PawnPrivate) == ackpawn) {
                    localSquad = mem.readPtr(psArr[i] + g_off.APlayerState_Squad);
                    break;
                }
        }

        // The game's own colour for every other squad, off our squad's list.
        // It is fixed for a match, so it is read every two seconds, and begun
        // again with a new game state or a new squad of ours.
        static std::map<uintptr_t, int> s_squadColour;
        static uintptr_t s_colourGs = 0, s_colourOf = 0;
        static auto s_colourAt = std::chrono::steady_clock::time_point{};
        // Said in vis.log each time it changes, so a match log tells colours
        // taken from the game apart from squads only numbered by order.
        static int s_colourSaid = -1;
        if (s_colourGs != gameState || s_colourOf != localSquad) {
            s_squadColour.clear();
            s_colourGs = gameState; s_colourOf = localSquad;
            s_colourAt = std::chrono::steady_clock::time_point{};
            s_colourSaid = -1;
        }
        if (squadByState && localSquad && g_off.SquadActor_State && g_off.SquadState_ColorRep
            && g_off.SquadColorRep_Stride && g_off.SquadColorRep_IndexOff
            && std::chrono::steady_clock::now() - s_colourAt >= std::chrono::seconds(2)) {
            s_colourAt = std::chrono::steady_clock::now();
            s_squadColour = squadColours(mem, localSquad, psArr);
            if ((int)s_squadColour.size() != s_colourSaid) {
                s_colourSaid = (int)s_squadColour.size();
                if (s_squadColour.empty())
                    g_visLog.say("squad colours: our squad's list (squad 0x%lx) does not read as one, "
                                 "so squads are numbered by order", (unsigned long)localSquad);
                else {
                    std::string which;
                    char one[48];
                    for (const auto& [sq, idx] : s_squadColour) {
                        snprintf(one, sizeof one, "%s0x%lx=%d", which.empty() ? "" : " ",
                                 (unsigned long)sq, idx);
                        which += one;
                    }
                    g_visLog.say("squad colours: the game's own, our squad 0x%lx lists %d other squad(s): %s",
                                 (unsigned long)localSquad, s_colourSaid, which.c_str());
                }
            }
        }

        // The spectator flag hides whoever has it set, so a byte that is not
        // the flag hides players, and a byte every player shares hides all of
        // them. A match cannot have every player with a pawn spectating, and
        // we are not spectating while we play our own pawn. When the byte says
        // either, it is not the flag, and it hides nobody until it stops.
        bool hideSpectators = false;
        if (g_off.APlayerState_Spectator) {
            int withPawn = 0, flagged = 0;
            bool selfFlagged = false;
            for (int i = 0; i < playerCount; i++) {
                const uintptr_t ps = psArr[i];
                if (!ps) continue;
                const uintptr_t pw = mem.readPtr(ps + g_off.APlayerState_PawnPrivate);
                if (!pw) continue;
                withPawn++;
                if (mem.read<uint8_t>(ps + g_off.APlayerState_Spectator) & (1 << 1)) {
                    flagged++;
                    if (pw == ackpawn) selfFlagged = true;
                }
            }
            hideSpectators = !selfFlagged && !(withPawn >= 2 && flagged == withPawn);
            static int s_hide = -1;
            if (s_hide != (int)hideSpectators && (s_hide != -1 || !hideSpectators)) {
                if (hideSpectators)
                    printf("[ents] APlayerState_Spectator 0x%lX fits the match again; "
                           "hiding spectators\n",
                           (unsigned long)g_off.APlayerState_Spectator);
                else
                    printf("[ents] APlayerState_Spectator 0x%lX marks %s as spectating, "
                           "which a match cannot have, so it is not the flag and "
                           "hides nobody\n", (unsigned long)g_off.APlayerState_Spectator,
                           selfFlagged ? "you while you play" : "every player with a pawn");
            }
            s_hide = (int)hideSpectators;
        }

        // The component the world's clock is found through: your own mesh, or
        // the last one read when you have none.
        const uintptr_t clockComp = localPawn && g_off.APawn_Mesh
                                  ? mem.readPtr(localPawn + g_off.APawn_Mesh) : 0;

        // The bodies posed this pass go into storage the overlay is not reading.
        body::beginFrame();

        EntityData tempEnts[kMaxEntities] = {};
        int count = 0;
        // Why does a roster of 12 become one box? Six `continue`s can drop a
        // player and none of them said so. Count each: the answer is which
        // number is 11, not a guess about which offset moved.
        int dropNoPs = 0, dropNoPawn = 0, dropNoRoot = 0,
            dropZeroPos = 0, dropDist = 0, dropDead = 0;
        bool noHealth[kMaxEntities] = {};
        int healthRead = 0;

        for (int i = 0; i < playerCount && count < kMaxEntities; i++) {
            uintptr_t ps = psArr[i];
            if (!ps) { dropNoPs++; continue; }

            bool spectator = false;
            if (hideSpectators) {
                uint8_t flags = mem.read<uint8_t>(ps + g_off.APlayerState_Spectator);
                spectator = (flags & (1 << 1)) != 0;
            }

            uintptr_t pawn = mem.readPtr(ps + g_off.APlayerState_PawnPrivate);
            if (!pawn) { dropNoPawn++; continue; }

            EntityData& ent = tempEnts[count];
            ent.id     = ps;
            ent.pawn   = pawn;
            ent.isSelf = (pawn == ackpawn);
            ent.isSpectator = spectator;

            uintptr_t root = mem.readPtr(pawn + g_off.AActor_RootComponent);
            if (!root) { dropNoRoot++; continue; }
            ent.origin = mem.read<FVector>(root + g_off.USceneComponent_RelLocation);
            if (ent.origin.isZero()) { dropZeroPos++; continue; }

            bool gotVel = false;
            if (g_off.SceneComp_ComponentVelocity) {
                const FVector v = mem.read<FVector>(
                    root + g_off.SceneComp_ComponentVelocity);
                if (std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z)
                    && (v.X || v.Y || v.Z)
                    && std::fabs(v.X) < 1e5 && std::fabs(v.Y) < 1e5
                    && std::fabs(v.Z) < 1e5) {
                    ent.velocity = v; gotVel = true;
                }
            }

            // measured fallback: successive origins over successive samples,
            // keyed by PAWN so it survives the entity list being reordered.
            if (!gotVel) {
                struct Track { FVector pos; double t; FVector vel; };
                static std::map<uintptr_t, Track> s_track;
                const double now = std::chrono::duration<double>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                auto it = s_track.find(pawn);
                if (it == s_track.end()) {
                    s_track[pawn] = Track{ent.origin, now, FVector(0,0,0)};
                } else {
                    const double dt = now - it->second.t;
                    if (dt > 0.002 && dt < 0.5) {
                        FVector raw((ent.origin.X - it->second.pos.X) / dt,
                                    (ent.origin.Y - it->second.pos.Y) / dt,
                                    (ent.origin.Z - it->second.pos.Z) / dt);
                        const double a = 0.35;          // EMA on the velocity
                        it->second.vel.X += (raw.X - it->second.vel.X) * a;
                        it->second.vel.Y += (raw.Y - it->second.vel.Y) * a;
                        it->second.vel.Z += (raw.Z - it->second.vel.Z) * a;
                        it->second.pos = ent.origin; it->second.t = now;
                    } else if (dt >= 0.5) {             // stale: restart cleanly
                        it->second.pos = ent.origin; it->second.t = now;
                        it->second.vel = FVector(0,0,0);
                    }
                    ent.velocity = it->second.vel;
                }
                if (s_track.size() > 256) s_track.clear();
            }

            ent.distance = (float)(ent.origin.dist(selfPos) / 100.0);
            if (ent.distance > g_maxEspDist) { dropDist++; continue; }

            // Health: two adjacent floats, the smaller of them the current one
            uintptr_t hc = (g_off.ADiscoveryCharacter_Health && g_off.Health_A && g_off.Health_B)
                         ? mem.readPtr(pawn + g_off.ADiscoveryCharacter_Health) : 0;
            bool hasHealth = false;
            if (hc) {
                float a = mem.read<float>(hc + g_off.Health_A);
                float b = mem.read<float>(hc + g_off.Health_B);
                if (std::isfinite(a) && std::isfinite(b) &&
                    a >= 0.f && b >= 0.f && a <= 1000.f && b <= 1000.f) {
                    hasHealth = true;
                    healthRead++;
                    ent.health    = (a < b) ? a : b;     // current is the smaller
                    ent.maxHealth = (a < b) ? b : a;
                    if (ent.maxHealth <= 0.0) ent.maxHealth = 100.0;
                    if (ent.health <= 0.0) { dropDead++; continue; }
                }
            }
            // The slot may still hold a player dropped just before, whose
            // numbers would stand in for the ones that could not be read.
            if (!hasHealth) { ent.health = 0.0; ent.maxHealth = 100.0; }
            noHealth[count] = !hasHealth;

            // Squad. Who is a squadmate comes from the squad actor, which needs no
            // number to be right. The colour is the game's own: ours is the ally
            // colour and every other squad has the index our squad's list gives
            // it. Without that list, a squad is numbered by its place in the
            // game state's list, as the pawn's squad component holds it, or else
            // in the order it is first met; both are only orders, not colours.
            if (squadByState) {
                const uintptr_t sq = mem.readPtr(ps + g_off.APlayerState_Squad);
                int idx = -1;
                if (sq && !s_squadColour.empty()) {
                    if (sq == localSquad) idx = kSquadAlly;
                    else if (auto c = s_squadColour.find(sq); c != s_squadColour.end()) idx = c->second;
                }
                if (idx < 0 && squads) {
                    const uintptr_t sc = mem.readPtr(pawn + g_off.ADiscoveryCharacter_Squad);
                    if (sc && !(sc & 7)) idx = mem.read<int32_t>(sc + g_off.Squad_Index);
                    if (idx < 0 || idx > 63) idx = -1;
                }
                if (idx < 0 && sq) {
                    auto it = s_squadNo.find(sq);
                    if (it == s_squadNo.end() && s_squadNo.size() < 64)
                        it = s_squadNo.emplace(sq, (int)s_squadNo.size()).first;
                    if (it != s_squadNo.end()) idx = it->second;
                }
                ent.squadIdx = idx;
                ent.isTeammate = (localSquad && sq == localSquad && !ent.isSelf);
            } else {
                uintptr_t sc = squads ? mem.readPtr(pawn + g_off.ADiscoveryCharacter_Squad) : 0;
                if (sc) ent.squadIdx = mem.read<int32_t>(sc + g_off.Squad_Index);
                ent.isTeammate = (localteam >= 0 && ent.squadIdx == localteam && !ent.isSelf);
            }

            // Name. The engine's own PlayerNamePrivate is unused on this game;
            // what the match shows is DisplayName with the discriminator after
            // it, the same pair the scoreboard prints. A name does not change
            // during a match, so it is read once and then every few seconds,
            // which is often enough to catch a player state reused for someone
            // else between matches, rather than six reads a player every pass.
            if (g_off.APlayerState_DisplayName) {
                struct Named { std::string name; std::chrono::steady_clock::time_point at; };
                static std::map<uintptr_t, Named> s_names;
                const auto now = std::chrono::steady_clock::now();
                auto it = s_names.find(ps);
                if (it == s_names.end() || now - it->second.at > std::chrono::seconds(3)) {
                    std::string n = readFString(mem, ps + g_off.APlayerState_DisplayName);
                    if (g_off.APlayerState_Discriminator) {
                        std::string tag = readFString(mem, ps + g_off.APlayerState_Discriminator);
                        if (!tag.empty()) n += "#" + tag;
                    }
                    if (s_names.size() > 512) s_names.clear();
                    it = s_names.insert_or_assign(ps, Named{ std::move(n), now }).first;
                }
                ent.name = it->second.name;
            }

            // Bones, and what is drawn when the mesh itself is not
            readBones(mem, pawn, ent);
            readDrawn(mem, pawn, ent);

            ent.valid = true;
            count++;
        }

        // A pawn with no health on it is a spectator's: the game never draws
        // it, nothing can hit it, and its box reads 0 health. The dead are gone
        // already, their health read as zero. When nobody's health could be
        // read at all, the reads are what failed, not the players, and nobody
        // is taken for a spectator.
        int specs = 0;
        for (int k = 0; k < count; k++) {
            if (healthRead > 0 && noHealth[k]) tempEnts[k].isSpectator = true;
            if (tempEnts[k].isSpectator && !tempEnts[k].isSelf) specs++;
        }

        // An empty screen has to say why without a debug build. While players
        // are listed and none is left to draw, print what removed them, again
        // every half minute while it lasts, and say when there is someone.
        // Squadmates are counted too: a squad offset that lands on something
        // every pawn has alike makes the whole lobby one squad, and this line
        // is where that shows.
        {
            int mates = 0, others = 0, selves = 0;
            for (int k = 0; k < count; k++) {
                if (tempEnts[k].isSelf) { selves++; continue; }
                if (tempEnts[k].isSpectator) continue;
                others++;
                if (tempEnts[k].isTeammate) mates++;
            }
            const int left = others - mates;
            const bool empty = playerCount >= 2 && left == 0;
            static bool s_empty = false, s_told = false;
            static std::chrono::steady_clock::time_point s_since{}, s_said{};
            if (empty && !s_empty) s_since = t0;
            if (empty && t0 - s_since > std::chrono::seconds(2) &&
                (!s_told || t0 - s_said > std::chrono::seconds(30))) {
                printf("[ents] %d in the player list, none to draw. dropped: no pawn "
                       "%d, no root %d, at origin %d, past max_esp_dist %d, dead %d, "
                       "empty slot %d. kept but not drawn: squadmate %d, spectator %d, "
                       "you %d\n", playerCount, dropNoPawn, dropNoRoot, dropZeroPos,
                       dropDist, dropDead, dropNoPs, mates, specs, selves);
                s_said = t0;
                s_told = true;
            }
            if (!empty && s_told) {
                printf("[ents] %d player(s) to draw again\n", left);
                s_told = false;
            }
            s_empty = empty;
        }

        {
            static const bool eDbg = getenv("ESP_DEBUG") != nullptr;
            static int dbgN = 0;
            if (eDbg && (dbgN++ % 120) == 0)
                printf("[ents] roster %d -> kept %d (spectators %d)   dropped: noPS %d  "
                       "noPawn %d  noRoot %d  zeroPos %d  tooFar %d  dead %d\n",
                       playerCount, count, specs, dropNoPs, dropNoPawn,
                       dropNoRoot, dropZeroPos, dropDist, dropDead);
        }

        // ── visibility verdict
        if (g_off.Mesh_LastRenderTime && count > 0) {
            const double wall = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();

            // The world's clock, read after every stamp has been, so that no
            // stamp the game wrote can read past it: it is the time they are
            // all written from.
            const WorldClock worldClock = readWorldClock(mem, clockComp ? clockComp
                                                                        : g_clockMesh);

            // A player outside your view cannot be on your screen, so a fresh
            // stamp on one was drawn for something else: a shadow, or a view
            // that is not yours. Tested as a sphere round the whole body against
            // the four sides of the view, with room to spare, so someone half
            // in at the edge still counts as in.
            const int vw = g_viewW.load(std::memory_order_relaxed);
            const int vh = g_viewH.load(std::memory_order_relaxed);
            const vis::View view(buildVPMatrix(g_camView, 0, 0),
                                 (double)g_camView.FOV * g_fovScale,
                                 (vw > 0 && vh > 0) ? (double)vw / vh : 16.0 / 9.0);

            static vis::Judge judge;
            static vis::Seen seen[kMaxEntities];
            static vis::Told told[kMaxEntities];
            double feetUp[kMaxEntities] = {};        // their feet above your eye, cm
            bool viewIn[kMaxEntities] = {};          // inside the view, whatever is in the way
            for (int k = 0; k < count; k++) {
                const EntityData& e = tempEnts[k];
                const double half = e.capsuleHalf > 20.f ? (double)e.capsuleHalf : 90.0;
                seen[k].key = e.id ? e.id : (uintptr_t)(k + 1);
                seen[k].stamps = e.renderStamps;
                seen[k].self = e.isSelf;
                seen[k].inView = viewIn[k] = e.isSelf || view.holds(e.origin, half + 40.0);
                feetUp[k] = e.origin.Z - half - g_camView.Location.Z;
            }
            // A player whose own mesh is not drawn, said each time what draws
            // them changes: other meshes of its class, as some skins do, or a
            // prop, with how far it stands from the character's own root,
            // which the aim and the box still go by.
            {
                static std::map<uintptr_t, int> s_drawnBy;
                for (int k = 0; k < count; k++) {
                    const EntityData& e = tempEnts[k];
                    if (e.isSpectator) continue;
                    const int now = e.prop ? 2 : e.drawnParts ? 1 : 0;
                    int& was = s_drawnBy[seen[k].key];
                    if (now == was) continue;
                    was = now;
                    const std::string who = e.isSelf ? std::string("you")
                                          : e.name.empty() ? std::string("?") : e.name.substr(0, 20);
                    if (now == 2) {
                        char body[160];
                        if (e.propOwnMesh)
                            snprintf(body, sizeof body, "nothing of your body or of your own view was on screen");
                        else
                            snprintf(body, sizeof body, "its own mesh went out of the renderer %.0f ms before, with %d "
                                     "other meshes of its class in it and off the screen", e.propOutFor * 1000.0, e.propParts);
                        g_visLog.say("%s is drawn as a prop, a mesh of their own %.0f x %.0f x %.0f cm, its middle %.0f cm "
                                     "to the side of the character's root and %+.0f cm above it; %s",
                                     who.c_str(), e.propHalf.X * 2.0, e.propHalf.Y * 2.0, e.propHalf.Z * 2.0,
                                     std::hypot(e.propAt.X - e.origin.X, e.propAt.Y - e.origin.Y),
                                     e.propAt.Z - e.origin.Z, body);
                    }
                    else if (now == 1)
                        g_visLog.say("%s's own mesh is not drawn; %d other meshes of its class draw the body, and "
                                     "stamp it", who.c_str(), e.drawnParts);
                    else
                        g_visLog.say("%s is drawn by their own mesh again", who.c_str());
                }
                if (s_drawnBy.size() > 256) s_drawnBy.clear();
            }

            judge.pass(wall, worldClock.world, worldClock.now, worldClock.frame,
                       g_visTolerance, seen, told, count);
            for (const std::string& line : judge.news()) g_visLog.say("%s", line.c_str());

            const bool usable = judge.usable();
            const double nowSec = judge.now();
            const double tol = judge.slack();
            const float frame = judge.frame();
            const int idx = judge.index();
            g_onScreenField = idx;
            g_stampNow = usable ? nowSec : 0.0;

            auto nameOf = [&](const EntityData& e) {
                return e.name.empty() ? std::string("?") : e.name.substr(0, 20);
            };
            float newest = 0.f;
            bool fresh[kMaxEntities] = {}, inViewOf[kMaxEntities] = {};
            static std::map<uintptr_t, double> s_aheadSaid;
            for (int k = 0; k < count; k++) {
                EntityData& e = tempEnts[k];
                const vis::Told& t = told[k];
                const float stamp = t.stamp;
                newest = std::max(newest, std::max(e.renderStamps.v[2], stamp));
                e.lastRenderTime = stamp;
                e.visible = t.visible;
                fresh[k] = t.current;
                inViewOf[k] = viewIn[k];
                if (!e.isSelf && t.visible != t.was)
                    g_visLog.say("%s: %s, %.1f m, stamp %.0f ms old, %s, feet %+.1f m from your eye",
                                 nameOf(e).c_str(), e.visible ? "visible" : "hidden", e.distance,
                                 stamp > 0.f ? (nowSec - stamp) * 1000.0 : -1.0,
                                 inViewOf[k] ? "in view" : "out of view",
                                 feetUp[k] / 100.0);
                // The game's own doing, and common: counted in the log so it
                // can be told how often a turn of the head would have flashed
                // someone behind a wall as seen.
                if (!e.isSelf && t.oneFrame)
                    g_visLog.say("%s: drawn for one frame and no more, %.1f m, %s; not shown",
                                 nameOf(e).c_str(), e.distance, inViewOf[k] ? "in view" : "out of view");
                // A stamp past the world's own time, or well past now, cannot
                // be one the game wrote; said once in a while for each.
                if (usable && (t.past || stamp > nowSec + 0.05)) {
                    double& said = s_aheadSaid[seen[k].key];
                    if (wall - said > 2.0) {
                        said = wall;
                        g_visLog.say("%s: a stamp %.0f ms ahead of now (%.3f against %.3f)%s, health %.0f%s",
                                     nameOf(e).c_str(), (stamp - nowSec) * 1000.0, stamp, nowSec,
                                     t.past ? ", past the world's clock" : "", e.health,
                                     e.isSpectator ? ", spectating" : "");
                    }
                }
            }
            if (s_aheadSaid.size() > 256) s_aheadSaid.clear();
            // PhysX raycast through the game's own collision shapes, when its
            // keys are in the cfg: overrides the stamp verdict on the frames
            // the cached ray has a result. The stamp stays in place as the
            // first-pass answer, so a cfg without the PhysX keys still sees.
            // Reach the world for PhysX without the clock: our own pawn's
            // root component carries UActorComponent::WorldPrivate, which
            // must point at an object whose vtable is VT_UWorld. If any
            // PhysX key an update moves is zero, PhysX stays off and the
            // stamp judge decides.
            uintptr_t physxWorld = 0;
            if (g_visPhysX && g_off.AActor_RootComponent &&
                g_off.UActorComponent_World && g_off.VT_UWorld &&
                g_off.UWorld_PhysicsScene && g_off.PhysicsScene_Query &&
                g_off.QueryObj_Pruner0 && g_off.QueryObj_Pruner1) {
                for (int k = 0; k < count; k++) {
                    const EntityData& e = tempEnts[k];
                    if (!e.isSelf) continue;
                    const uintptr_t ourPawn = (uintptr_t)e.pawn;
                    if (!ourPawn || (ourPawn & 7)) break;
                    const uintptr_t ourRoot = mem.readPtr(ourPawn + g_off.AActor_RootComponent);
                    if (!ourRoot || (ourRoot & 7)) break;
                    const uintptr_t w = mem.readPtr(ourRoot + g_off.UActorComponent_World);
                    if (!w || (w & 7)) break;
                    const uintptr_t vt = mem.readPtr(w);
                    if (vt != mem.modbase + g_off.VT_UWorld) break;
                    physxWorld = w;
                    break;
                }
            }
            if (physxWorld) {
                FVector camLoc = g_camView.Location;
                if (!camLoc.isZero()) {
                    int physxHits = 0;
                    for (int k = 0; k < count; k++) {
                        EntityData& e = tempEnts[k];
                        if (e.isSelf || e.isSpectator) continue;
                        const double half = e.capsuleHalf > 20.f ? (double)e.capsuleHalf : 90.0;
                        FVector headPt = (!e.boneHead.isZero()) ? e.boneHead
                                       : FVector(e.origin.X, e.origin.Y, e.origin.Z + half * 0.85);
                        FVector chestPt = (!e.boneChest.isZero()) ? e.boneChest
                                        : FVector(e.origin.X, e.origin.Y, e.origin.Z + half * 0.35);
                        bool hasRes = false;
                        const bool pv = physx_los::g_raycaster.isVisible(
                            mem, physxWorld, (uintptr_t)e.pawn, camLoc, headPt, chestPt, hasRes);
                        if (hasRes) { e.visible = pv; physxHits++; }
                    }
                    g_visPhysXHits = physxHits;
                }
            }
            const int shown = judge.shown(), hidden = judge.hidden(), outOfView = judge.outOfView();

            // A player in view and near who has read hidden for a while, said
            // now and then with what of theirs is in the renderer and when it
            // was last drawn on screen. A body the game hides with no wall in
            // the way, as a prop's is, shows here as something of theirs drawn
            // on screen while the body is not.
            if (usable) {
                static std::map<uintptr_t, double> s_hiddenSince, s_ownedSaid;
                for (int k = 0; k < count; k++) {
                    const EntityData& e = tempEnts[k];
                    const uintptr_t key = seen[k].key;
                    if (e.visible || e.isSpectator || e.health <= 0.0 || !inViewOf[k] || e.distance > 40.f) {
                        s_hiddenSince.erase(key);
                        continue;
                    }
                    const double since = s_hiddenSince.emplace(key, wall).first->second;
                    double& said = s_ownedSaid.emplace(key, -1e9).first->second;
                    if (wall - since < 3.0 || wall - said < 30.0) continue;
                    said = wall;
                    g_visLog.say("%s has read hidden for %.0f s, in view %.1f m away%s; %s",
                                 e.isSelf ? "you" : nameOf(e).c_str(), wall - since, e.distance,
                                 e.prop ? ", drawn as a prop" : "",
                                 drawnInventory(mem, e.pawn, e.origin, idx, nowSec).c_str());
                }
                if (s_hiddenSince.size() > 256) s_hiddenSince.clear();
                if (s_ownedSaid.size() > 256) s_ownedSaid.clear();
            }

            // How big the box is that the game culls a body by, said once for
            // each size met. A player is drawn, and so reads visible, whenever
            // any of that box shows, which is sooner than the body does.
            {
                static std::map<std::pair<int, int>, int> s_boxes;
                for (int k = 0; k < count; k++) {
                    const EntityData& e = tempEnts[k];
                    const float scale = e.renderStamps.v[0], slackCm = e.renderStamps.v[4];
                    if (e.isSelf || !(scale >= 0.5f && scale <= 20.f) || !(slackCm >= 0.f && slackCm < 1e4f))
                        continue;
                    const std::pair<int, int> key{ (int)std::lround(scale * 100.f), (int)std::lround(slackCm) };
                    if (s_boxes.size() < 32 && s_boxes.emplace(key, 1).second)
                        g_visLog.say("the fields beside the stamp, where the engine keeps the scale of the "
                                     "box a mesh is culled by and its slack, read %.2f and %.0f on %s",
                                     scale, slackCm, nameOf(e).c_str());
                }
            }

            // With the keys for it in offsets.cfg: the box the game culls each
            // body by, against the body, and what is attached to a player with
            // a box of its own. A player is drawn whenever any of the big box
            // shows; whether the smaller ones can tell a body from the air
            // round it is what this is for finding out, so it is only said,
            // now and then for each player in view, and nothing is judged by it.
            if (g_off.USceneComponent_Bounds || g_off.USceneComponent_AttachChildren) {
                struct Box { double ox, oy, oz, ex, ey, ez, r; };
                auto boxAt = [&](uintptr_t comp, Box& b) {
                    if (!g_off.USceneComponent_Bounds) return false;
                    if (!mem.read_raw(comp + g_off.USceneComponent_Bounds, &b, sizeof b)) return false;
                    for (double v : { b.ox, b.oy, b.oz, b.ex, b.ey, b.ez, b.r })
                        if (!std::isfinite(v)) return false;
                    return b.ex > 0.5 && b.ey > 0.5 && b.ez > 0.5 && b.ex < 5000.0 && b.ey < 5000.0
                        && b.ez < 5000.0 && b.r > 0.5 && b.r < 9000.0;
                };
                static std::map<uintptr_t, double> s_at;
                static int s_left = 400;
                for (int k = 0; k < count && s_left > 0; k++) {
                    const EntityData& e = tempEnts[k];
                    if (e.isSelf || e.isSpectator || !e.mesh || !inViewOf[k] || e.distance > 80.f) continue;
                    double& at = s_at[seen[k].key];
                    if (wall - at < 30.0) continue;
                    at = wall; s_left--;
                    const double half = e.capsuleHalf > 20.f ? (double)e.capsuleHalf : 90.0;
                    Box b{};
                    if (boxAt(e.mesh, b))
                        g_visLog.say("%s, %.1f m, %s: culled by a box reaching %.0f x %.0f x %.0f cm from its "
                                     "middle, %.0f cm below the feet and %.0f cm above the head, %.0f cm past the "
                                     "capsule to the sides; its sphere %.0f cm",
                                     nameOf(e).c_str(), e.distance, e.visible ? "seen" : "hidden", b.ex, b.ey, b.ez,
                                     (e.origin.Z - half) - (b.oz - b.ez), (b.oz + b.ez) - (e.origin.Z + half),
                                     std::min(b.ex, b.ey) - (double)e.capsuleRadius, b.r);
                    if (!g_off.USceneComponent_AttachChildren) continue;
                    struct { uint64_t data; int32_t num, max; } arr{};
                    if (!mem.read_raw(e.mesh + g_off.USceneComponent_AttachChildren, &arr, sizeof arr)) continue;
                    if (!arr.data || (arr.data & 7) || arr.num < 1 || arr.num > 64 || arr.max < arr.num) continue;
                    uint64_t kids[16] = {};
                    const int n = std::min(arr.num, 16);
                    if (!mem.read_raw((uintptr_t)arr.data, kids, sizeof(uint64_t) * (size_t)n)) continue;
                    for (int i = 0; i < n; i++) {
                        const uintptr_t c = (uintptr_t)kids[i];
                        if (!c || (c & 7) || !mem.vtableInModule(mem.readPtr(c))) continue;
                        float raw[vis::kNeighbours] = {0, 0, 0, 0, 0};
                        mem.read_raw(c + g_off.Mesh_LastRenderTime + vis::kOffsets[0], raw, sizeof raw);
                        const float all = raw[2], on = raw[idx];
                        auto when = [&](float v, char* out, size_t cap) {
                            if (!std::isfinite(v) || v > nowSec + 1.0 || v < -2000.f) snprintf(out, cap, "not a time");
                            else if (v <= 0.f) snprintf(out, cap, "never");
                            else snprintf(out, cap, "%.0f ms ago", (nowSec - v) * 1000.0);
                        };
                        char allTxt[32], onTxt[32], boxTxt[112] = "no box read", proxyTxt[24] = "";
                        when(all, allTxt, sizeof allTxt);
                        when(on, onTxt, sizeof onTxt);
                        Box cb{};
                        if (boxAt(c, cb))
                            snprintf(boxTxt, sizeof boxTxt, "box %.0f x %.0f x %.0f cm, its middle %.0f cm off the "
                                     "body's and %+.0f cm up", cb.ex, cb.ey, cb.ez,
                                     std::hypot(cb.ox - e.origin.X, cb.oy - e.origin.Y), cb.oz - e.origin.Z);
                        if (g_off.Primitive_SceneProxy)
                            snprintf(proxyTxt, sizeof proxyTxt, ", %s",
                                     mem.readPtr(c + g_off.Primitive_SceneProxy) ? "in the scene" : "not in the scene");
                        int32_t more = 0;
                        mem.read_raw(c + g_off.USceneComponent_AttachChildren + 8, &more, sizeof more);
                        g_visLog.say("    attached %d of %d: %s%s; drawn %s, on screen %s; %d attached to it",
                                     i + 1, arr.num, boxTxt, proxyTxt, allTxt, onTxt,
                                     (more >= 0 && more <= 64) ? more : -1);
                    }
                }
                if (s_at.size() > 256) s_at.clear();
            }

            // Who came and went, which is when things have gone wrong before.
            {
                static std::map<uintptr_t, std::string> s_listed;
                std::map<uintptr_t, std::string> now;
                for (int k = 0; k < count; k++)
                    if (tempEnts[k].id && !tempEnts[k].isSelf) now[tempEnts[k].id] = nameOf(tempEnts[k]);
                for (const auto& [id, n] : s_listed)
                    if (!now.count(id)) g_visLog.say("%s left the list", n.c_str());
                for (const auto& [id, n] : now)
                    if (!s_listed.count(id) && !s_listed.empty()) g_visLog.say("%s came into the list", n.c_str());
                s_listed.swap(now);
            }

            // Drawn while behind you can only be for something other than your
            // view: shadows, or lighting that traces every moving thing near
            // you. Counted by range over half a minute.
            {
                static int nearN = 0, nearDrawn = 0, farN = 0, farDrawn = 0;
                static double nextSay = wall + 30.0;
                for (int k = 0; k < count; k++) {
                    if (tempEnts[k].isSelf || inViewOf[k]) continue;
                    if (tempEnts[k].distance < 50.f) { nearN++; if (fresh[k]) nearDrawn++; }
                    else { farN++; if (fresh[k]) farDrawn++; }
                }
                if (wall >= nextSay) {
                    nextSay = wall + 30.0;
                    g_visBehindNear = nearN >= 20 ? nearDrawn * 100 / nearN : -1;
                    if (nearN + farN > 0)
                        g_visLog.say("behind you, over half a minute: drawn in %d of %d readings within 50 m, "
                                     "%d of %d past it", nearDrawn, nearN, farDrawn, farN);
                    nearN = nearDrawn = farN = farDrawn = 0;
                }
            }

            // Every player once a second, and at once on PAGE DOWN.
            {
                static double nextSnap = 0.0;
                static uint32_t markSeen = g_visMarkSeq.load();
                const uint32_t mark = g_visMarkSeq.load(std::memory_order_relaxed);
                const bool marked = mark != markSeen;
                markSeen = mark;
                if (marked || wall >= nextSnap) {
                    nextSnap = wall + 1.0;
                    const double ahead = judge.worldAhead();
                    char aheadTxt[64] = "not read";
                    if (ahead > -0.5)
                        snprintf(aheadTxt, sizeof aheadTxt, "%.0f ms ahead%s", ahead * 1000.0,
                                 judge.worldClock() ? ", counting the frames" : "");
                    char physTxt[96] = "off";
                    if (g_visPhysX) {
                        const uintptr_t q = physx_los::g_physxQuery.load(std::memory_order_relaxed);
                        if (q)
                            snprintf(physTxt, sizeof physTxt, "query 0x%lx, %u static + %u dynamic shapes",
                                     (unsigned long)q,
                                     physx_los::g_physxShapes[0].load(std::memory_order_relaxed),
                                     physx_los::g_physxShapes[1].load(std::memory_order_relaxed));
                        else
                            snprintf(physTxt, sizeof physTxt, "no query object reached");
                    }
                    g_visLog.say("%snow %.3f, a stamp last seen being written %.0f ms ago; frame %.1f ms, "
                                 "slack %.0f ms (setting %.0f); stamp at %+d%s; world clock %s; "
                                 "shown %d, hidden %d, out of view %d, of them %d overridden by PhysX; "
                                 "PhysX %s",
                                 marked ? "MARK (PAGE DOWN): " : "", nowSec, judge.sinceLive() * 1000.0,
                                 frame * 1000.f, tol * 1000.0, g_visTolerance * 1000.f, vis::kOffsets[idx],
                                 judge.decided() ? "" : " (still watching)", aheadTxt, shown, hidden, outOfView,
                                 g_visPhysXHits, physTxt);
                    for (int k = 0; k < count; k++) {
                        const EntityData& e = tempEnts[k];
                        const vis::Sample& s = e.renderStamps;
                        const float st = s.v[idx];
                        g_visLog.say("  %-20s %5.1f m  %-11s stamps %.3f %.3f  %6.0f ms old  hp %.0f%s%s -> %s  feet %+.1f m",
                                     nameOf(e).c_str(), e.distance,
                                     inViewOf[k] ? "in view" : "out of view",
                                     s.v[2], s.v[3], st > 0.f ? (nowSec - st) * 1000.0 : -1.0, e.health,
                                     e.isSpectator ? " spectating" : "", e.isSelf ? " (you)" : "",
                                     e.visible ? "VISIBLE" : "hidden", feetUp[k] / 100.0);
                    }
                }
            }

            g_visVisibleCnt = shown;
            g_visHiddenCnt  = hidden;
            g_visOutOfView  = outOfView;
            g_visHave = usable;
            g_visMaxSeen = newest;
            g_visMaxWall = wall;
            g_visFieldOff  = vis::kOffsets[idx];
            g_visFieldSure = judge.decided();
            g_visFrameMs   = frame * 1000.f;
            g_visTolMs     = (float)(tol * 1000.0);
            g_visWorldClock = judge.worldClock();

            // What the fields are doing, for the one session it takes to be
            // sure the right one is being read.
            static const bool probe = getenv("VIS_PROBE") != nullptr;
            static int probeN = 0;
            if (probe && (probeN++ % 120) == 0) {
                const double ahead = judge.worldAhead();
                char aheadTxt[64] = "the world's clock not read";
                if (ahead > -0.5)
                    snprintf(aheadTxt, sizeof aheadTxt, "the world's clock %.0f ms ahead of it",
                             ahead * 1000.0);
                printf("[vis] now %.3f by the newest frame drawn (%s)  field %+d%s  frame %.1f ms  "
                       "frames counted by %s  slack %.0f ms (setting %.0f)  drawn while out of view %d\n",
                       nowSec, aheadTxt, vis::kOffsets[idx], judge.decided() ? " (decided)" : " (watching)",
                       frame * 1000.f, judge.worldClock() ? "the world's clock" : "the wall clock",
                       tol * 1000.0, g_visTolerance * 1000.f, outOfView);
                for (int k = 0; k < count && k < 6; k++) {
                    const vis::Sample& s = tempEnts[k].renderStamps;
                    const float st = s.v[idx];
                    printf("      %s %-14s  -8 %9.2f  -4 %9.2f  0 %9.2f  +4 %9.2f  +8 %9.2f"
                           "  age %7.0f ms  -> %s\n",
                           tempEnts[k].isSelf ? "you " : "them",
                           tempEnts[k].name.empty() ? "?" : tempEnts[k].name.substr(0, 14).c_str(),
                           s.v[0], s.v[1], s.v[2], s.v[3], s.v[4],
                           st > 0.f ? (nowSec - st) * 1000.0 : -1.0,
                           tempEnts[k].visible ? "visible" : "hidden");
                }
                fflush(stdout);
            }
        }

        {
            std::lock_guard<std::mutex> lk(g_entityMtx);
            for (int k = 0; k < count; k++) g_entities[k] = tempEnts[k];
            g_entityCount = count;
            g_entityGen++;
        }
        // The bodies go out with the list they were posed for, never ahead of it.
        if (body::g_filling) g_bodyShown = body::g_filling->n;
        body::publish();
        g_bodyBuilt   = body::builder().built.load();
        g_bodyRefused = body::builder().refused.load();

        // ~60 Hz
        auto elapsed = std::chrono::steady_clock::now() - t0;
        auto sleep   = std::chrono::milliseconds(16) - elapsed;
        if (sleep.count() > 0)
            std::this_thread::sleep_for(sleep);
    }

    printf("[reader] thread done\n");
}
