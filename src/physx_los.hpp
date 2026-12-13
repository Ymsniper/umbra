#pragma once
#include "mem.hpp"
#include "runtime_offsets.hpp"
#include "structs.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <sys/resource.h>
#include <thread>
#include <unordered_map>
#include <vector>

namespace physx_los {

// PhysX's own layout, which has held from one game update to the next. The
// slots that move with an update (the scene, its query object and the two
// pruners) come from offsets.cfg instead, and PhysX stays off while any of
// them is zero.
inline constexpr double   kUnitsPerMeter        = 100.0;
inline constexpr float    kMaxTraceMeters       = 1000.f;
inline constexpr uintptr_t kOffPrunerCount      = 0x1A0;
inline constexpr uintptr_t kOffPrunerBoxes      = 0x1A8;
inline constexpr uintptr_t kOffPrunerPayload    = 0x1B0;
inline constexpr uintptr_t kOffPrunerPool       = 0x1A0;
inline constexpr uintptr_t kOffPoolCount        = 0x0;
inline constexpr uintptr_t kOffPoolBoxes        = 0x8;
inline constexpr uintptr_t kOffPoolPayload      = 0x10;
inline constexpr uintptr_t kOffPrunerTree       = 0x8;
inline constexpr uintptr_t kOffTreeNodes        = 0x10;
inline constexpr uintptr_t kOffTreeIndices      = 0x0;
inline constexpr uintptr_t kPrunerBoxStride     = 24;
inline constexpr uintptr_t kPayloadStride       = 16;
inline constexpr uintptr_t kPayloadActor        = 8;

inline constexpr uintptr_t kOffShapeQueryWords  = 0x24;
inline constexpr uintptr_t kOffShapeLocalPose   = 0x40;
inline constexpr uintptr_t kOffShapeType        = 0x68;
inline constexpr uintptr_t kOffShapeGeom        = 0x6C;
inline constexpr uintptr_t kOffShapeScaleQuat   = 0x78;
inline constexpr uintptr_t kOffShapeConvexMesh  = 0x88;
inline constexpr uintptr_t kOffShapeTriMesh     = 0x90;

inline constexpr uintptr_t kOffConvexHull       = 0x20;
inline constexpr uintptr_t kOffConvexVertCount  = 0x46;
inline constexpr uintptr_t kOffConvexPolyCount  = 0x47;
inline constexpr uintptr_t kOffConvexPolys      = 0x48;

inline constexpr uintptr_t kOffPrunerRebuildFlag   = 0x1F0;
inline constexpr uintptr_t kOffPrunerRebuildCount0 = 164;
inline constexpr uintptr_t kOffPrunerRebuildCount1 = 236;
inline constexpr uintptr_t kOffPrunerRebuildPool   = 0xF0;
inline constexpr uintptr_t kOffPrunerRebuildTree0  = 0x68;
inline constexpr uintptr_t kOffPrunerRebuildTree1  = 0xB0;
inline constexpr uintptr_t kOffRebuildTreeRoot     = 0x470;
inline constexpr uintptr_t kOffPrunerSideCount     = 324;
inline constexpr uintptr_t kOffPrunerSideTree      = 0x148;
inline constexpr uintptr_t kOffPrunerSideBoxes     = 0x170;
inline constexpr uintptr_t kOffPrunerSidePayload   = 0x178;

inline constexpr uint32_t kTriMeshProbeOffs[] = {
    0x20, 0x18, 0x28, 0x30, 0x38, 0x40, 0x48, 0x1C
};

inline constexpr bool     kRequireVisBit   = true;
inline constexpr int      kVisibilityBit   = 3;
inline constexpr bool     kIgnoreGlass     = true;
inline constexpr uint32_t kGlassWord0      = 0xAA713EE9u;
inline constexpr uint32_t kGlassWord1      = 0x04020016u;
inline constexpr uint32_t kGlassWord2      = 0x00200023u;

inline constexpr int      kVisibleRefreshMs = 40;
inline constexpr int      kBlockedRefreshMs = 25;
inline constexpr int      kTreeHoldMs       = 100;
inline constexpr int      kWorkerCount      = 1;

inline constexpr int32_t  kGeomSphere       = 0;
inline constexpr int32_t  kGeomPlane        = 1;
inline constexpr int32_t  kGeomCapsule      = 2;
inline constexpr int32_t  kGeomBox          = 3;
inline constexpr int32_t  kGeomConvex       = 4;
inline constexpr int32_t  kGeomTriangleMesh = 5;

inline constexpr int32_t  kMaxVerts            = 48000;
inline constexpr int32_t  kMaxTris             = 48000;
inline constexpr int32_t  kMaxConvexVerts      = 255;
inline constexpr int32_t  kMaxConvexPolys      = 255;
inline constexpr int32_t  kMaxConvexIndexBytes = 32768;

inline uint64_t nowMs() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline bool validPtr(uintptr_t p) {
    return p >= 0x10000ULL && (p >> 48) == 0 && (p & 7ULL) == 0;
}

inline bool readRaw(const Mem& mem, uintptr_t addr, void* dst, size_t sz) {
    if (addr < 0x10000ULL || (addr >> 48) != 0 || !dst || sz == 0) return false;
    return mem.read_raw(addr, dst, sz);
}

template <typename T>
inline T readVal(const Mem& mem, uintptr_t addr) {
    T v{};
    readRaw(mem, addr, &v, sizeof(T));
    return v;
}

struct Vec3f { float X, Y, Z; };

struct PrunerAabbNode {
    float minX, minY, minZ;
    float maxX, maxY, maxZ;
    uint32_t data;
};
static_assert(sizeof(PrunerAabbNode) == 28, "PrunerAabbNode must be 28 bytes");

struct PrunerPtrTreeNode {
    float MinX, MinY, MinZ, MinW;
    float MaxX, MaxY, MaxZ, MaxW;
    uint64_t Word32;
    uint64_t ChildOrList;
    uint64_t Internal;
    uint64_t Word56;
};
static_assert(sizeof(PrunerPtrTreeNode) == 64, "PrunerPtrTreeNode must be 64 bytes");

inline bool segmentHitsAabb(const FVector& o, const FVector& d, float len,
                            const PrunerAabbNode& box, float& tEnter) {
    float tMin = 0.f, tMax = len;
    const float O[3] = { (float)o.X, (float)o.Y, (float)o.Z };
    const float D[3] = { (float)d.X, (float)d.Y, (float)d.Z };
    const float BMin[3] = { box.minX, box.minY, box.minZ };
    const float BMax[3] = { box.maxX, box.maxY, box.maxZ };
    for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(BMin[a]) || !std::isfinite(BMax[a])) return false;
        if (std::fabs(D[a]) < 1.0e-8f) {
            if (O[a] < BMin[a] || O[a] > BMax[a]) return false;
            continue;
        }
        const float inv = 1.f / D[a];
        float t1 = (BMin[a] - O[a]) * inv;
        float t2 = (BMax[a] - O[a]) * inv;
        if (t1 > t2) std::swap(t1, t2);
        if (t1 > tMin) tMin = t1;
        if (t2 < tMax) tMax = t2;
        if (tMin > tMax) return false;
    }
    tEnter = tMin;
    return tMax >= 0.f;
}

inline FVector rotateByQuat(double qx, double qy, double qz, double qw, const FVector& v) {
    const double tx = 2.0 * (qy * v.Z - qz * v.Y);
    const double ty = 2.0 * (qz * v.X - qx * v.Z);
    const double tz = 2.0 * (qx * v.Y - qy * v.X);
    return FVector(
        v.X + qw * tx + (qy * tz - qz * ty),
        v.Y + qw * ty + (qz * tx - qx * tz),
        v.Z + qw * tz + (qx * ty - qy * tx));
}

inline void mulQuat(double aqx, double aqy, double aqz, double aqw,
                    double bqx, double bqy, double bqz, double bqw,
                    double& oqx, double& oqy, double& oqz, double& oqw) {
    oqx = aqw * bqx + aqx * bqw + aqy * bqz - aqz * bqy;
    oqy = aqw * bqy - aqx * bqz + aqy * bqw + aqz * bqx;
    oqz = aqw * bqz + aqx * bqy - aqy * bqx + aqz * bqw;
    oqw = aqw * bqw - aqx * bqx - aqy * bqy - aqz * bqz;
}

inline void transformMul(double aqx, double aqy, double aqz, double aqw,
                         double apx, double apy, double apz,
                         double bqx, double bqy, double bqz, double bqw,
                         double bpx, double bpy, double bpz,
                         double& oqx, double& oqy, double& oqz, double& oqw,
                         double& opx, double& opy, double& opz) {
    mulQuat(aqx, aqy, aqz, aqw, bqx, bqy, bqz, bqw, oqx, oqy, oqz, oqw);
    const FVector r = rotateByQuat(aqx, aqy, aqz, aqw, FVector(bpx, bpy, bpz));
    opx = r.X + apx; opy = r.Y + apy; opz = r.Z + apz;
}

inline void transformInv(double qx, double qy, double qz, double qw,
                         double px, double py, double pz,
                         double& oqx, double& oqy, double& oqz, double& oqw,
                         double& opx, double& opy, double& opz) {
    oqx = -qx; oqy = -qy; oqz = -qz; oqw = qw;
    const FVector r = rotateByQuat(oqx, oqy, oqz, oqw, FVector(-px, -py, -pz));
    opx = r.X; opy = r.Y; opz = r.Z;
}

inline bool quatNearIdentity(double qx, double qy, double qz, double qw) {
    return std::fabs(qx) < 1e-4 && std::fabs(qy) < 1e-4 &&
           std::fabs(qz) < 1e-4 && std::fabs(qw - 1.0) < 1e-3;
}

inline bool readFloat7Pose(const Mem& mem, uintptr_t addr,
                           double& qx, double& qy, double& qz, double& qw,
                           double& px, double& py, double& pz) {
    if (!validPtr(addr)) return false;
    float f[7]{};
    if (!readRaw(mem, addr, f, sizeof(f))) return false;
    const double len2 = (double)f[0]*f[0] + (double)f[1]*f[1] + (double)f[2]*f[2] + (double)f[3]*f[3];
    if (!std::isfinite(len2) || len2 < 0.25 || len2 > 2.25) return false;
    if (!std::isfinite(f[4]) || !std::isfinite(f[5]) || !std::isfinite(f[6])) return false;
    const double inv = 1.0 / std::sqrt(len2);
    qx = f[0] * inv; qy = f[1] * inv; qz = f[2] * inv; qw = f[3] * inv;
    px = f[4]; py = f[5]; pz = f[6];
    return true;
}

// Resolves both PxRigidStatic and PxRigidDynamic poses (including indirect Ext slots).
inline bool readActorPose(const Mem& mem, uintptr_t actor,
                          double& qx, double& qy, double& qz, double& qw,
                          double& px, double& py, double& pz) {
    if (!validPtr(actor)) return false;
    const uint32_t hdr = readVal<uint32_t>(mem, actor + 0x08);
    const uintptr_t ext = readVal<uintptr_t>(mem, actor + 0x10);
    const bool isStatic = (((hdr >> 24) & 0xFu) == 5u);

    uintptr_t poseAddr = actor + 0xE0;
    uint32_t flags11C = 0;
    if (isStatic) {
        poseAddr = ((hdr & 0x40u) && validPtr(ext)) ? (ext + 0xB0) : (actor + 0x30);
    } else {
        flags11C = readVal<uint32_t>(mem, actor + 0x11C);
        const uint16_t state16 = ((flags11C & 0x4000u) && validPtr(ext))
            ? readVal<uint16_t>(mem, ext + 0x15C)
            : readVal<uint16_t>(mem, actor + 0x4C);
        if ((~state16 & 3u) == 0u) {
            if ((flags11C & 0x8000u) && validPtr(ext)) {
                poseAddr = ext + 0x110;
            } else if (hdr <= 0xBFFFFFFFu) {
                const uintptr_t buf = readVal<uintptr_t>(mem, actor + 0xD0);
                if (validPtr(buf) &&
                    readVal<uint8_t>(mem, buf + 0x1F) == 1 &&
                    readVal<uint8_t>(mem, buf + 0x1C) != 0) {
                    poseAddr = buf;
                }
            }
        }
    }

    if (!readFloat7Pose(mem, poseAddr, qx, qy, qz, qw, px, py, pz)) {
        // Fallback to actor+0x30
        if (!readFloat7Pose(mem, actor + 0x30, qx, qy, qz, qw, px, py, pz))
            return false;
    }

    // Apply body-to-actor inverse correction for dynamic bodies
    if (!isStatic) {
        const uintptr_t btaAddr = ((flags11C & 0x400u) && validPtr(ext))
            ? (ext + 0xE0) : (actor + 0x50);
        double bqx, bqy, bqz, bqw, bpx, bpy, bpz;
        if (readFloat7Pose(mem, btaAddr, bqx, bqy, bqz, bqw, bpx, bpy, bpz)) {
            if (!(quatNearIdentity(bqx, bqy, bqz, bqw) &&
                  std::fabs(bpx) < 1e-2 && std::fabs(bpy) < 1e-2 && std::fabs(bpz) < 1e-2)) {
                double iqx, iqy, iqz, iqw, ipx, ipy, ipz;
                transformInv(bqx, bqy, bqz, bqw, bpx, bpy, bpz,
                             iqx, iqy, iqz, iqw, ipx, ipy, ipz);
                double gqx, gqy, gqz, gqw, gpx, gpy, gpz;
                transformMul(qx, qy, qz, qw, px, py, pz,
                             iqx, iqy, iqz, iqw, ipx, ipy, ipz,
                             gqx, gqy, gqz, gqw, gpx, gpy, gpz);
                qx = gqx; qy = gqy; qz = gqz; qw = gqw;
                px = gpx; py = gpy; pz = gpz;
            }
        }
    }
    return true;
}

inline uintptr_t shapeGeomBase(const Mem& mem, uintptr_t shape, uint8_t flags) {
    if ((flags & 1u) != 0) {
        const uintptr_t ind = readVal<uintptr_t>(mem, shape + 0x10);
        if (validPtr(ind)) return ind + 0x40;
    }
    return shape + kOffShapeType;
}

inline bool readShapeLocalPose(const Mem& mem, uintptr_t shape, uint8_t flags,
                               double& qx, double& qy, double& qz, double& qw,
                               double& px, double& py, double& pz) {
    qx = qy = qz = 0.0; qw = 1.0;
    px = py = pz = 0.0;
    uintptr_t poseAddr = shape + kOffShapeLocalPose;
    if ((flags & 4u) != 0) {
        const uintptr_t ind = readVal<uintptr_t>(mem, shape + 0x10);
        if (validPtr(ind)) poseAddr = ind;
    }
    readFloat7Pose(mem, poseAddr, qx, qy, qz, qw, px, py, pz);
    return true;
}

inline bool prepareWorldPose(const Mem& mem, uintptr_t actor, uintptr_t shape, uint8_t flags,
                             double& wqx, double& wqy, double& wqz, double& wqw,
                             double& wpx, double& wpy, double& wpz) {
    double aqx, aqy, aqz, aqw, apx, apy, apz;
    if (!readActorPose(mem, actor, aqx, aqy, aqz, aqw, apx, apy, apz))
        return false;
    double sqx, sqy, sqz, sqw, spx, spy, spz;
    readShapeLocalPose(mem, shape, flags, sqx, sqy, sqz, sqw, spx, spy, spz);
    transformMul(aqx, aqy, aqz, aqw, apx, apy, apz,
                 sqx, sqy, sqz, sqw, spx, spy, spz,
                 wqx, wqy, wqz, wqw, wpx, wpy, wpz);
    return true;
}

struct ConvexPoly { uint16_t vRef8 = 0; uint8_t nbVerts = 0; };
struct ConvexGeom {
    std::vector<Vec3f> verts;
    std::vector<ConvexPoly> polys;
    std::vector<uint8_t> indices;
    bool ok = false;
};

struct TriGeom {
    std::vector<Vec3f> verts;
    std::vector<uint32_t> indices;
    bool ok = false;
};

struct SharedGeomCache {
    std::mutex mtx;
    std::unordered_map<uintptr_t, std::shared_ptr<const ConvexGeom>> convex;
    std::unordered_map<uintptr_t, std::shared_ptr<const TriGeom>> trimesh;
};

inline SharedGeomCache& geomCache() {
    static SharedGeomCache c;
    return c;
}

#pragma pack(push, 8)
struct ConvexHullHeader {
    float aabbCenter[3];
    float aabbExtents[3];
    float centerOfMass[3];
    uint16_t nbEdges;
    uint8_t hullVertsNb;
    uint8_t polysNb;
    uint64_t polysBlob;
};
#pragma pack(pop)

inline std::shared_ptr<const ConvexGeom> loadConvexGeom(const Mem& mem, uintptr_t meshPtr) {
    if (!validPtr(meshPtr)) return nullptr;
    {
        std::lock_guard<std::mutex> lk(geomCache().mtx);
        auto it = geomCache().convex.find(meshPtr);
        if (it != geomCache().convex.end())
            return (it->second && it->second->ok) ? it->second : nullptr;
    }
    auto g = std::make_shared<ConvexGeom>();
    ConvexHullHeader hull{};
    uint8_t nv = 0, np = 0;
    uintptr_t blob = 0;
    if (readRaw(mem, meshPtr + kOffConvexHull, &hull, sizeof(hull)) &&
        readRaw(mem, meshPtr + kOffConvexVertCount, &nv, 1) &&
        readRaw(mem, meshPtr + kOffConvexPolyCount, &np, 1) &&
        readRaw(mem, meshPtr + kOffConvexPolys, &blob, sizeof(blob)) &&
        nv >= 4 && nv <= kMaxConvexVerts && np >= 1 && np <= kMaxConvexPolys &&
        validPtr(blob)) {
        std::vector<uint8_t> polyRaw((size_t)np * 20u);
        g->verts.resize(nv);
        if (readRaw(mem, blob, polyRaw.data(), polyRaw.size()) &&
            readRaw(mem, blob + 20ULL * np, g->verts.data(), (size_t)nv * 12u)) {
            bool vertsOk = true;
            for (const auto& v : g->verts) {
                if (!std::isfinite(v.X) || !std::isfinite(v.Y) || !std::isfinite(v.Z)) {
                    vertsOk = false; break;
                }
            }
            uint32_t idxBytes = 0;
            g->polys.reserve(np);
            for (uint8_t p = 0; p < np && vertsOk; ++p) {
                const uint8_t* row = polyRaw.data() + (size_t)p * 20u;
                ConvexPoly cp;
                std::memcpy(&cp.vRef8, row + 16, 2);
                cp.nbVerts = row[18];
                if (cp.nbVerts < 3) { vertsOk = false; break; }
                idxBytes += cp.nbVerts;
                g->polys.push_back(cp);
            }
            if (vertsOk && idxBytes > 0 && idxBytes <= kMaxConvexIndexBytes) {
                const uint16_t edges = (uint16_t)(hull.nbEdges & 0x7FFFu);
                uintptr_t idxPtr = blob + 20ULL * np + 12ULL * nv + 2ULL * edges + 3ULL * nv;
                if (hull.nbEdges & 0x8000u) idxPtr += 4ULL * edges;
                g->indices.resize(idxBytes);
                if (readRaw(mem, idxPtr, g->indices.data(), g->indices.size())) {
                    bool idxOk = true;
                    for (uint8_t idx : g->indices)
                        if (idx >= nv) { idxOk = false; break; }
                    if (idxOk) g->ok = true;
                }
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(geomCache().mtx);
        if (geomCache().convex.size() > 8192) geomCache().convex.clear();
        geomCache().convex[meshPtr] = g;
    }
    return g->ok ? g : nullptr;
}

inline std::shared_ptr<const TriGeom> loadTriGeom(const Mem& mem, uintptr_t meshPtr) {
    if (!validPtr(meshPtr)) return nullptr;
    {
        std::lock_guard<std::mutex> lk(geomCache().mtx);
        auto it = geomCache().trimesh.find(meshPtr);
        if (it != geomCache().trimesh.end())
            return (it->second && it->second->ok) ? it->second : nullptr;
    }
    auto g = std::make_shared<TriGeom>();
    for (uint32_t off : kTriMeshProbeOffs) {
        uint32_t counts[2]{};
        if (!readRaw(mem, meshPtr + off, counts, sizeof(counts))) continue;
        const uint32_t nv = counts[0], nt = counts[1];
        if (nv < 3 || nv > (uint32_t)kMaxVerts || nt < 1 || nt > (uint32_t)kMaxTris) continue;
        const uint32_t ptrOff = (off + 8u + 7u) & ~7u;
        uintptr_t ptrs[2]{};
        if (!readRaw(mem, meshPtr + ptrOff, ptrs, sizeof(ptrs))) continue;
        if (!validPtr(ptrs[0]) || !validPtr(ptrs[1])) continue;
        float probe[3]{};
        if (!readRaw(mem, ptrs[0], probe, sizeof(probe))) continue;
        if (!std::isfinite(probe[0]) || !std::isfinite(probe[1]) || !std::isfinite(probe[2]) ||
            std::fabs(probe[0]) > 1e7f) continue;

        uint16_t s16[3]{};
        int32_t  s32[3]{};
        const bool ok16 = nv <= 65535u && readRaw(mem, ptrs[1], s16, sizeof(s16)) &&
                          s16[0] < nv && s16[1] < nv && s16[2] < nv;
        const bool ok32 = readRaw(mem, ptrs[1], s32, sizeof(s32)) &&
                          s32[0] >= 0 && s32[1] >= 0 && s32[2] >= 0 &&
                          (uint32_t)s32[0] < nv && (uint32_t)s32[1] < nv && (uint32_t)s32[2] < nv;
        if (!ok16 && !ok32) continue;
        const bool prefer16 = (nv <= 65535u && ok16 && !ok32);

        std::vector<Vec3f> verts(nv);
        if (!readRaw(mem, ptrs[0], verts.data(), (size_t)nv * sizeof(Vec3f))) continue;
        bool vertsOk = true;
        for (uint32_t i = 0; i < nv; ++i) {
            if (!std::isfinite(verts[i].X) || !std::isfinite(verts[i].Y) || !std::isfinite(verts[i].Z)) {
                vertsOk = false; break;
            }
        }
        if (!vertsOk) continue;

        auto tryIndices = [&](bool use16) -> bool {
            const size_t stride = use16 ? 6u : 12u;
            std::vector<uint8_t> raw((size_t)nt * stride);
            if (!readRaw(mem, ptrs[1], raw.data(), raw.size())) return false;
            std::vector<uint32_t> idx((size_t)nt * 3u);
            for (uint32_t t = 0; t < nt; ++t) {
                uint32_t a, b, c;
                if (use16) {
                    const uint16_t* s = reinterpret_cast<const uint16_t*>(raw.data() + (size_t)t * 6u);
                    a = s[0]; b = s[1]; c = s[2];
                } else {
                    const int32_t* s = reinterpret_cast<const int32_t*>(raw.data() + (size_t)t * 12u);
                    if (s[0] < 0 || s[1] < 0 || s[2] < 0) return false;
                    a = (uint32_t)s[0]; b = (uint32_t)s[1]; c = (uint32_t)s[2];
                }
                if (a >= nv || b >= nv || c >= nv) return false;
                idx[(size_t)t * 3 + 0] = a;
                idx[(size_t)t * 3 + 1] = b;
                idx[(size_t)t * 3 + 2] = c;
            }
            g->verts = std::move(verts);
            g->indices = std::move(idx);
            g->ok = true;
            return true;
        };

        if (tryIndices(prefer16) || ((prefer16 ? ok32 : ok16) && tryIndices(!prefer16)))
            break;
    }
    {
        std::lock_guard<std::mutex> lk(geomCache().mtx);
        if (geomCache().trimesh.size() > 4096) geomCache().trimesh.clear();
        geomCache().trimesh[meshPtr] = g;
    }
    return g->ok ? g : nullptr;
}

inline FVector meshScaleTransform(double sx, double sy, double sz,
                                  double sqx, double sqy, double sqz, double sqw,
                                  const Vec3f& loc) {
    const FVector r0 = rotateByQuat(sqx, sqy, sqz, sqw, FVector(loc.X, loc.Y, loc.Z));
    return rotateByQuat(-sqx, -sqy, -sqz, sqw, FVector(r0.X * sx, r0.Y * sy, r0.Z * sz));
}

inline bool rayTriangle(const FVector& o, const FVector& d, double len,
                        const FVector& v0, const FVector& v1, const FVector& v2) {
    constexpr double eps = 1e-7;
    const FVector e1 = v1 - v0;
    const FVector e2 = v2 - v0;
    const FVector p(d.Y * e2.Z - d.Z * e2.Y,
                    d.Z * e2.X - d.X * e2.Z,
                    d.X * e2.Y - d.Y * e2.X);
    const double det = e1.X * p.X + e1.Y * p.Y + e1.Z * p.Z;
    if (det > -eps && det < eps) return false;
    const double inv = 1.0 / det;
    const FVector tv = o - v0;
    const double u = (tv.X * p.X + tv.Y * p.Y + tv.Z * p.Z) * inv;
    if (u < 0.0 || u > 1.0) return false;
    const FVector q(tv.Y * e1.Z - tv.Z * e1.Y,
                    tv.Z * e1.X - tv.X * e1.Z,
                    tv.X * e1.Y - tv.Y * e1.X);
    const double v = (d.X * q.X + d.Y * q.Y + d.Z * q.Z) * inv;
    if (v < 0.0 || u + v > 1.0) return false;
    const double t = (e2.X * q.X + e2.Y * q.Y + e2.Z * q.Z) * inv;
    return t > 0.0 && t < len && t < (double)kMaxTraceMeters * kUnitsPerMeter;
}

inline bool raySphere(const FVector& o, const FVector& d, double len,
                      const FVector& c, double r) {
    if (!std::isfinite(r) || r <= 1e-4) return false;
    const double ox = o.X - c.X, oy = o.Y - c.Y, oz = o.Z - c.Z;
    const double b = ox * d.X + oy * d.Y + oz * d.Z;
    const double cc = ox * ox + oy * oy + oz * oz - r * r;
    if (cc > 0.0 && b > 0.0) return false;
    const double disc = b * b - cc;
    if (disc < 0.0) return false;
    double t = -b - std::sqrt(disc);
    if (t < 0.0) t = -b + std::sqrt(disc);
    return t > 0.0 && t <= len;
}

inline bool rayLocalBox(const FVector& o, const FVector& d, double len,
                        double hx, double hy, double hz) {
    double tMin = 0.0, tMax = len;
    auto slab = [&](double oo, double dd, double bMin, double bMax) {
        if (std::fabs(dd) < 1e-8) return oo >= bMin && oo <= bMax;
        const double inv = 1.0 / dd;
        double t1 = (bMin - oo) * inv, t2 = (bMax - oo) * inv;
        if (t1 > t2) std::swap(t1, t2);
        if (t1 > tMin) tMin = t1;
        if (t2 < tMax) tMax = t2;
        return tMin <= tMax;
    };
    if (!slab(o.X, d.X, -hx, hx)) return false;
    if (!slab(o.Y, d.Y, -hy, hy)) return false;
    if (!slab(o.Z, d.Z, -hz, hz)) return false;
    return tMax > 0.0 && tMin < len;
}

struct PrunerSnap {
    uintptr_t pruner = 0;
    uint32_t  count  = 0;
    uintptr_t boxes  = 0;
    uintptr_t payload = 0;
    uintptr_t treeObj = 0;
    uintptr_t treeNodes = 0;
    uintptr_t leafDataBase = 0;
    std::vector<PrunerAabbNode> nodeCopy;
    std::vector<uint32_t>       indexCopy;
};

struct CachedShapePose {
    double wqx = 0, wqy = 0, wqz = 0, wqw = 1;
    double wpx = 0, wpy = 0, wpz = 0;
    double sx = 1, sy = 1, sz = 1;
    double sqx = 0, sqy = 0, sqz = 0, sqw = 1;
    float  geom[3]{};
    uintptr_t meshPtr = 0;
    int32_t type = -1;
    bool ok = false;
};

struct ShapeActorKey {
    uintptr_t shape = 0, actor = 0;
    bool operator==(const ShapeActorKey& other) const {
        return shape == other.shape && actor == other.actor;
    }
};

struct ShapeActorHash {
    size_t operator()(const ShapeActorKey& key) const {
        const size_t a = std::hash<uintptr_t>{}(key.shape);
        const size_t b = std::hash<uintptr_t>{}(key.actor);
        return a ^ (b + static_cast<size_t>(0x9e3779b9u) + (a << 6) + (a >> 2));
    }
};

struct WorkerFrame {
    uint64_t tick = 0;
    uintptr_t world = 0;
    PrunerSnap pruners[2]{};
    std::unordered_map<ShapeActorKey, CachedShapePose, ShapeActorHash> shapeCache;
};

inline bool resolvePrunerArrays(const Mem& mem, uintptr_t pruner,
                                uint32_t& count, uintptr_t& boxes, uintptr_t& payload) {
    if (!validPtr(pruner)) return false;
    count   = readVal<uint32_t>(mem, pruner + kOffPrunerCount);
    boxes   = readVal<uintptr_t>(mem, pruner + kOffPrunerBoxes);
    payload = readVal<uintptr_t>(mem, pruner + kOffPrunerPayload);
    if (count == 0 || count > 100000u || !validPtr(boxes) || !validPtr(payload)) {
        const uintptr_t pool = readVal<uintptr_t>(mem, pruner + kOffPrunerPool);
        if (!validPtr(pool)) return false;
        count   = readVal<uint32_t>(mem, pool + kOffPoolCount);
        boxes   = readVal<uintptr_t>(mem, pool + kOffPoolBoxes);
        payload = readVal<uintptr_t>(mem, pool + kOffPoolPayload);
        if (count == 0 || count > 100000u || !validPtr(boxes) || !validPtr(payload))
            return false;
    }
    return true;
}

inline bool treeNodesReachable(const std::vector<PrunerAabbNode>& nodes,
                               uint32_t& outNodes, uint32_t& outIdxEnd) {
    outNodes = 0; outIdxEnd = 0;
    if (nodes.empty()) return false;
    std::vector<uint32_t> stack;
    std::vector<uint8_t> seen;
    stack.push_back(0);
    uint32_t maxN = 0, idxEnd = 0;
    int guard = 0;
    while (!stack.empty() && guard < 250000) {
        ++guard;
        const uint32_t idx = stack.back();
        stack.pop_back();
        if (idx >= nodes.size()) return false;
        if (seen.size() <= idx) seen.resize((size_t)idx + 1u, 0);
        if (seen[idx]) continue;
        seen[idx] = 1;
        if (idx > maxN) maxN = idx;
        const PrunerAabbNode& n = nodes[idx];
        if (n.data & 1u) {
            const uint32_t lc = (n.data >> 1) & 0xFu;
            const uint32_t off = (n.data >> 3) & 0xFFFFFFFCu;
            if (lc == 0) continue;
            const uint32_t end = off / 4u + lc;
            if (end > idxEnd) idxEnd = end;
            continue;
        }
        const uint32_t c0 = n.data >> 1;
        if (c0 > 2000000u) return false;
        stack.push_back(c0);
        stack.push_back(c0 + 1u);
    }
    if (idxEnd == 0) return false;
    outNodes = maxN + 1u;
    outIdxEnd = idxEnd;
    return true;
}

// Read the longest contiguous prefix when the allocated tree is shorter than
// the maximum estimate. A failed large block may still contain valid nodes.
template <typename ReadBlock>
inline void readTreePrefix(uint32_t maxNodes, std::vector<PrunerAabbNode>& nodes, ReadBlock readBlock) {
    nodes.clear();
    nodes.reserve(maxNodes);
    uint32_t got = 0;
    while (got < maxNodes) {
        const uint32_t room = maxNodes - got;
        uint32_t batch = room > 512u ? 512u : room;
        bool read = false;
        while (batch) {
            std::vector<PrunerAabbNode> tmp(batch);
            if (readBlock(got, tmp.data(), batch)) {
                nodes.insert(nodes.end(), tmp.begin(), tmp.end());
                got += batch;
                read = true;
                break;
            }
            batch /= 2u;
        }
        if (!read) break;
    }
}

inline void copyPrunerTree(const Mem& mem, PrunerSnap& snap) {
    snap.nodeCopy.clear();
    snap.indexCopy.clear();
    if (!validPtr(snap.treeObj) || !validPtr(snap.treeNodes) || !validPtr(snap.leafDataBase))
        return;
    if (snap.count == 0 || snap.count > 100000u) return;
    const uint32_t maxNodes = snap.count * 2u;
    std::vector<PrunerAabbNode> nodes(maxNodes);
    if (!readRaw(mem, snap.treeNodes, nodes.data(), (size_t)maxNodes * 28u)) {
        readTreePrefix(maxNodes, nodes, [&](uint32_t first, PrunerAabbNode* dst, uint32_t count) {
            return readRaw(mem, snap.treeNodes + uintptr_t(first) * sizeof(PrunerAabbNode),
                           dst, size_t(count) * sizeof(PrunerAabbNode));
        });
    }
    uint32_t nodeCount = 0, idxEnd = 0;
    if (!treeNodesReachable(nodes, nodeCount, idxEnd)) return;
    // Allow up to 2x count during incremental pruner updates (building destruction)
    if (idxEnd > snap.count * 2u) return;
    std::vector<uint32_t> indices(idxEnd);
    if (!readRaw(mem, snap.leafDataBase, indices.data(), indices.size() * sizeof(uint32_t)))
        return;
    snap.nodeCopy.assign(nodes.begin(), nodes.begin() + nodeCount);
    snap.indexCopy = std::move(indices);
}

// The slots an update moves, from offsets.cfg alone: a guess at a moved slot
// would raycast through whatever it lands on. When any reads zero,
// resolveQueryObject returns 0 and PhysX stays off. The third pruner
// (CompoundPrunerExt on PhysX 4.1) holds nothing the line of sight needs.
inline uintptr_t offUWorldPhysScene() { return g_off.UWorld_PhysicsScene; }
inline uintptr_t offPhysSceneQuery()  { return g_off.PhysicsScene_Query; }
inline uintptr_t offPruner0()         { return g_off.QueryObj_Pruner0; }
inline uintptr_t offPruner1()         { return g_off.QueryObj_Pruner1; }

inline uintptr_t resolveQueryObject(const Mem& mem, uintptr_t world) {
    static std::atomic<uintptr_t> s_cachedWorld{0};
    if (!validPtr(world)) return 0;
    const uintptr_t sOff = offUWorldPhysScene();
    const uintptr_t qOff = offPhysSceneQuery();
    const uintptr_t p0Off = offPruner0();
    const uintptr_t p1Off = offPruner1();
    if (!sOff || !qOff || !p0Off || !p1Off) return 0;
    const uintptr_t sc = readVal<uintptr_t>(mem, world + sOff);
    if (!validPtr(sc) || (sc >= mem.modbase && sc < mem.modend)) return 0;
    const uintptr_t q = readVal<uintptr_t>(mem, sc + qOff);
    if (!validPtr(q) || (q >= mem.modbase && q < mem.modend)) return 0;
    if (!mem.vtableInModule(readVal<uintptr_t>(mem, q))) return 0;
    const uintptr_t p0 = readVal<uintptr_t>(mem, q + p0Off);
    const uintptr_t p1 = readVal<uintptr_t>(mem, q + p1Off);
    const bool p0Ok = validPtr(p0) && mem.vtableInModule(readVal<uintptr_t>(mem, p0));
    const bool p1Ok = validPtr(p1) && mem.vtableInModule(readVal<uintptr_t>(mem, p1));
    if (!p0Ok && !p1Ok) return 0;
    uint32_t c0 = 0, c1 = 0; uintptr_t b = 0, pl = 0;
    const bool anyShape = (p0Ok && resolvePrunerArrays(mem, p0, c0, b, pl)) ||
                          (p1Ok && resolvePrunerArrays(mem, p1, c1, b, pl));
    if (!anyShape) return 0;
    if (s_cachedWorld.exchange(world, std::memory_order_relaxed) != world) {
        printf("[physx] ready: world=0x%lx sceneOff=0x%lx query=0x%lx P0=%u P1=%u\n",
               (unsigned long)world, (unsigned long)sOff, (unsigned long)q, c0, c1);
        fflush(stdout);
    }
    return q;
}

// What the last refresh raycast against: the scene's query object and the
// shapes in each pruner. vis.log carries it every second, so a match log says
// which scene a verdict came from and how much of the level it held.
inline std::atomic<uintptr_t> g_physxQuery{0};
inline std::atomic<uint32_t>  g_physxShapes[2]{};

inline void refreshFrame(const Mem& mem, WorkerFrame& wf, uintptr_t world) {
    const uint64_t now = nowMs();
    if (wf.world == world && (now - wf.tick) < (uint64_t)kTreeHoldMs) return;
    wf.tick = now;
    wf.world = world;
    wf.shapeCache.clear();
    const uintptr_t query = resolveQueryObject(mem, world);
    const uintptr_t offs[2] = { offPruner0(), offPruner1() };
    for (int p = 0; p < 2; ++p) {
        PrunerSnap snap{};
        if (query) {
            snap.pruner = readVal<uintptr_t>(mem, query + offs[p]);
            if (resolvePrunerArrays(mem, snap.pruner, snap.count, snap.boxes, snap.payload)) {
                snap.treeObj = readVal<uintptr_t>(mem, snap.pruner + kOffPrunerTree);
                if (validPtr(snap.treeObj)) {
                    snap.treeNodes    = readVal<uintptr_t>(mem, snap.treeObj + kOffTreeNodes);
                    snap.leafDataBase = readVal<uintptr_t>(mem, snap.treeObj + kOffTreeIndices);
                    copyPrunerTree(mem, snap);
                }
            }
        }
        g_physxShapes[p].store(snap.count, std::memory_order_relaxed);
        wf.pruners[p] = std::move(snap);
    }
    g_physxQuery.store(query, std::memory_order_relaxed);
}

inline bool testShapeHit(const Mem& mem, WorkerFrame& wf, uintptr_t shape, uintptr_t actor,
                         const FVector& orig, const FVector& dir, double len) {
    // A shape can be shared by multiple actors, but its world pose cannot.
    const ShapeActorKey key{shape, actor};
    auto it = wf.shapeCache.find(key);
    if (it == wf.shapeCache.end()) {
        CachedShapePose sp{};
        uint8_t flags = 0;
        readRaw(mem, shape + 0x08, &flags, 1);
        const uintptr_t gbase = shapeGeomBase(mem, shape, flags);
        int32_t type = -1;
        if (readRaw(mem, gbase, &type, sizeof(type))) {
            sp.type = type;
            uint32_t qw[3]{};
            bool passFilter = true;
            if ((kRequireVisBit || kIgnoreGlass) &&
                readRaw(mem, shape + kOffShapeQueryWords, qw, sizeof(qw))) {
                if (kRequireVisBit && (qw[0] & (1u << kVisibilityBit)) == 0)
                    passFilter = false;
                if (passFilter && kIgnoreGlass &&
                    qw[0] == kGlassWord0 && qw[1] == kGlassWord1 && qw[2] == kGlassWord2)
                    passFilter = false;
            }
            if (passFilter &&
                (type == kGeomSphere || type == kGeomBox ||
                 type == kGeomConvex || type == kGeomTriangleMesh)) {
                if (prepareWorldPose(mem, actor, shape, flags,
                                     sp.wqx, sp.wqy, sp.wqz, sp.wqw,
                                     sp.wpx, sp.wpy, sp.wpz)) {
                    if (type == kGeomSphere) {
                        if (readRaw(mem, gbase + 4, &sp.geom[0], 4) &&
                            std::isfinite(sp.geom[0]) && sp.geom[0] > 1e-4f && sp.geom[0] <= 50000.f)
                            sp.ok = true;
                    } else if (type == kGeomBox) {
                        if (readRaw(mem, gbase + 4, sp.geom, 12) &&
                            std::isfinite(sp.geom[0]) && sp.geom[0] > 1e-4f && sp.geom[0] <= 50000.f &&
                            std::isfinite(sp.geom[1]) && sp.geom[1] > 1e-4f && sp.geom[1] <= 50000.f &&
                            std::isfinite(sp.geom[2]) && sp.geom[2] > 1e-4f && sp.geom[2] <= 50000.f)
                            sp.ok = true;
                    } else {
                        float sc[3] = { 1.f, 1.f, 1.f };
                        readRaw(mem, gbase + 4, sc, 12);
                        auto scOk = [](float v) { return std::isfinite(v) && std::fabs(v) > 1e-4f && std::fabs(v) < 100.f; };
                        sp.sx = scOk(sc[0]) ? sc[0] : 1.0;
                        sp.sy = scOk(sc[1]) ? sc[1] : 1.0;
                        sp.sz = scOk(sc[2]) ? sc[2] : 1.0;
                        float sq[4]{};
                        if (readRaw(mem, gbase + 0x10, sq, 16)) {
                            const double l2 = (double)sq[0]*sq[0] + (double)sq[1]*sq[1] + (double)sq[2]*sq[2] + (double)sq[3]*sq[3];
                            if (l2 > 0.25 && l2 < 2.25) {
                                const double inv = 1.0 / std::sqrt(l2);
                                sp.sqx = sq[0]*inv; sp.sqy = sq[1]*inv; sp.sqz = sq[2]*inv; sp.sqw = sq[3]*inv;
                            }
                        }
                        const uintptr_t mOff = (type == kGeomConvex) ? 0x20 : 0x28;
                        sp.meshPtr = readVal<uintptr_t>(mem, gbase + mOff);
                        if (validPtr(sp.meshPtr)) sp.ok = true;
                    }
                }
            }
        }
        it = wf.shapeCache.emplace(key, sp).first;
    }

    const CachedShapePose& sp = it->second;
    if (!sp.ok) return false;

    if (sp.type == kGeomSphere) {
        return raySphere(orig, dir, len, FVector(sp.wpx, sp.wpy, sp.wpz), (double)sp.geom[0]);
    }
    if (sp.type == kGeomBox) {
        const FVector lo = rotateByQuat(-sp.wqx, -sp.wqy, -sp.wqz, sp.wqw,
                                        FVector(orig.X - sp.wpx, orig.Y - sp.wpy, orig.Z - sp.wpz));
        const FVector ld = rotateByQuat(-sp.wqx, -sp.wqy, -sp.wqz, sp.wqw, dir);
        return rayLocalBox(lo, ld, len, sp.geom[0], sp.geom[1], sp.geom[2]);
    }
    if (sp.type == kGeomConvex) {
        auto cg = loadConvexGeom(mem, sp.meshPtr);
        if (!cg) return false;
        auto toWorld = [&](const Vec3f& v) {
            const FVector sc = meshScaleTransform(sp.sx, sp.sy, sp.sz, sp.sqx, sp.sqy, sp.sqz, sp.sqw, v);
            const FVector r  = rotateByQuat(sp.wqx, sp.wqy, sp.wqz, sp.wqw, sc);
            return FVector(r.X + sp.wpx, r.Y + sp.wpy, r.Z + sp.wpz);
        };
        for (const auto& poly : cg->polys) {
            for (uint8_t j = 0; j + 2 < poly.nbVerts; ++j) {
                const uint32_t i0 = (uint32_t)poly.vRef8;
                const uint32_t i1 = i0 + j + 1u;
                const uint32_t i2 = i0 + j + 2u;
                if (i2 >= cg->indices.size()) continue;
                const uint8_t a = cg->indices[i0], b = cg->indices[i1], c = cg->indices[i2];
                if (a >= cg->verts.size() || b >= cg->verts.size() || c >= cg->verts.size()) continue;
                if (rayTriangle(orig, dir, len, toWorld(cg->verts[a]), toWorld(cg->verts[b]), toWorld(cg->verts[c])))
                    return true;
            }
        }
        return false;
    }
    if (sp.type == kGeomTriangleMesh) {
        auto tg = loadTriGeom(mem, sp.meshPtr);
        if (!tg) return false;
        const bool flip = (sp.sx * sp.sy * sp.sz) < 0.0;
        const size_t nTri = std::min<size_t>(tg->indices.size() / 3, 4096u);
        auto toWorld = [&](const Vec3f& v) {
            const FVector sc = meshScaleTransform(sp.sx, sp.sy, sp.sz, sp.sqx, sp.sqy, sp.sqz, sp.sqw, v);
            const FVector r  = rotateByQuat(sp.wqx, sp.wqy, sp.wqz, sp.wqw, sc);
            return FVector(r.X + sp.wpx, r.Y + sp.wpy, r.Z + sp.wpz);
        };
        for (size_t t = 0; t < nTri; ++t) {
            uint32_t i0 = tg->indices[t * 3 + 0];
            uint32_t i1 = tg->indices[t * 3 + 1];
            uint32_t i2 = tg->indices[t * 3 + 2];
            if (flip) std::swap(i1, i2);
            if (rayTriangle(orig, dir, len, toWorld(tg->verts[i0]), toWorld(tg->verts[i1]), toWorld(tg->verts[i2])))
                return true;
        }
        return false;
    }
    return false;
}

inline bool testLeaf(const Mem& mem, WorkerFrame& wf, const PrunerSnap& snap,
                     uint32_t objIdx, const FVector& orig, const FVector& dir, double len) {
    if (objIdx >= snap.count) return false;
    uintptr_t pair[2]{};
    if (!readRaw(mem, snap.payload + (uintptr_t)objIdx * kPayloadStride, pair, sizeof(pair)))
        return false;
    if (!validPtr(pair[0]) || !validPtr(pair[1])) return false;
    return testShapeHit(mem, wf, pair[0], pair[1], orig, dir, len);
}

inline bool prunerTreeBlocked(const Mem& mem, WorkerFrame& wf, const PrunerSnap& snap,
                              const FVector& orig, const FVector& dir, double len) {
    const bool local = !snap.nodeCopy.empty() && !snap.indexCopy.empty();
    if (!local && (!validPtr(snap.treeNodes) || !validPtr(snap.leafDataBase))) return false;
    const float lenF = (float)len;
    std::vector<uint32_t> stack;
    stack.reserve(256);
    stack.push_back(0);
    int visits = 0;
    while (!stack.empty() && visits++ < 4096) {
        const uint32_t idx = stack.back();
        stack.pop_back();
        if (local ? idx >= snap.nodeCopy.size() : idx > 2000000u) continue;
        const PrunerAabbNode node = local
            ? snap.nodeCopy[idx]
            : readVal<PrunerAabbNode>(mem, snap.treeNodes + (uintptr_t)idx * 28u);
        float tEnter = 0.f;
        if (!segmentHitsAabb(orig, dir, lenF, node, tEnter)) continue;
        if (node.data & 1u) {
            const uint32_t lc = (node.data >> 1) & 0xFu;
            if (lc == 0) continue;
            const uint32_t off = (node.data >> 3) & 0xFFFFFFFCu;
            const uint32_t base = off / 4u;
            for (uint32_t li = 0; li < lc; ++li) {
                uint32_t objIdx = 0;
                if (local) {
                    if (base + li >= snap.indexCopy.size()) continue;
                    objIdx = snap.indexCopy[base + li];
                } else if (!readRaw(mem, snap.leafDataBase + off + (uintptr_t)li * 4u, &objIdx, 4)) {
                    continue;
                }
                if (objIdx >= snap.count) continue;
                if (lc >= 2) {
                    float box[6]{};
                    if (!readRaw(mem, snap.boxes + (uintptr_t)objIdx * kPrunerBoxStride, box, sizeof(box)))
                        continue;
                    PrunerAabbNode bn{ box[0], box[1], box[2], box[3], box[4], box[5], 0 };
                    float te = 0.f;
                    if (!segmentHitsAabb(orig, dir, lenF, bn, te)) continue;
                }
                if (testLeaf(mem, wf, snap, objIdx, orig, dir, len))
                    return true;
            }
            continue;
        }
        const uint32_t c0 = node.data >> 1;
        const uint32_t c1 = c0 + 1u;
        if (local && (c0 >= snap.nodeCopy.size() || c1 >= snap.nodeCopy.size())) continue;
        if (!local && (c0 > 2000000u || c1 > 2000000u)) continue;
        const PrunerAabbNode n0 = local ? snap.nodeCopy[c0] : readVal<PrunerAabbNode>(mem, snap.treeNodes + (uintptr_t)c0 * 28u);
        const PrunerAabbNode n1 = local ? snap.nodeCopy[c1] : readVal<PrunerAabbNode>(mem, snap.treeNodes + (uintptr_t)c1 * 28u);
        float t0 = 0.f, t1 = 0.f;
        const bool h0 = segmentHitsAabb(orig, dir, lenF, n0, t0);
        const bool h1 = segmentHitsAabb(orig, dir, lenF, n1, t1);
        if (!h0 && !h1) continue;
        if (h0 && h1) {
            const float dot =
                ((n1.minX + n1.maxX) - (n0.minX + n0.maxX)) * (float)dir.X +
                ((n1.minY + n1.maxY) - (n0.minY + n0.maxY)) * (float)dir.Y +
                ((n1.minZ + n1.maxZ) - (n0.minZ + n0.maxZ)) * (float)dir.Z;
            stack.push_back(dot > 0.f ? c1 : c0);
            stack.push_back(dot > 0.f ? c0 : c1);
        } else {
            stack.push_back(h0 ? c0 : c1);
        }
    }
    return false;
}

inline bool ptrTreeBlocked(const Mem& mem, WorkerFrame& wf, const PrunerSnap& snap,
                           uintptr_t root, const FVector& orig, const FVector& dir, double len) {
    if (!validPtr(root)) return false;
    const float lenF = (float)len;
    std::vector<uintptr_t> stack;
    stack.reserve(128);
    stack.push_back(root);
    int visits = 0;
    while (!stack.empty() && visits++ < 2048) {
        const uintptr_t np = stack.back();
        stack.pop_back();
        PrunerPtrTreeNode node{};
        if (!readRaw(mem, np, &node, sizeof(node))) continue;
        PrunerAabbNode bn{ node.MinX, node.MinY, node.MinZ, node.MaxX, node.MaxY, node.MaxZ, 0 };
        float te = 0.f;
        if (!segmentHitsAabb(orig, dir, lenF, bn, te)) continue;
        if (node.Internal != 0) {
            const uintptr_t c0 = (uintptr_t)node.ChildOrList;
            const uintptr_t c1 = c0 + 64u;
            if (validPtr(c0)) { stack.push_back(c1); stack.push_back(c0); }
            continue;
        }
        const uintptr_t list = (uintptr_t)node.ChildOrList;
        uint32_t lc = 0;
        if (!validPtr(list) || !readRaw(mem, list, &lc, 4) || lc == 0 || lc > 64) continue;
        for (uint32_t li = 0; li < lc; ++li) {
            uint32_t objIdx = 0;
            if (!readRaw(mem, list + 4u + (uintptr_t)li * 4u, &objIdx, 4)) continue;
            if (objIdx >= snap.count) continue;
            if (testLeaf(mem, wf, snap, objIdx, orig, dir, len))
                return true;
        }
    }
    return false;
}

inline bool prunerExtrasBlocked(const Mem& mem, WorkerFrame& wf, uintptr_t pruner,
                                const FVector& orig, const FVector& dir, double len) {
    if (!validPtr(pruner)) return false;
    uint8_t flag = 0;
    if (!readRaw(mem, pruner + kOffPrunerRebuildFlag, &flag, 1) || flag != 1)
        return false;
    const uint32_t c0 = readVal<uint32_t>(mem, pruner + kOffPrunerRebuildCount0);
    const uint32_t c1 = readVal<uint32_t>(mem, pruner + kOffPrunerRebuildCount1);
    if ((uint64_t)c0 + c1 > 0) {
        const uintptr_t pool = readVal<uintptr_t>(mem, pruner + kOffPrunerRebuildPool);
        if (validPtr(pool)) {
            PrunerSnap ps{};
            ps.pruner  = pruner;
            ps.count   = 0xFFFFFFFFu;
            ps.boxes   = readVal<uintptr_t>(mem, pool + kOffPoolBoxes);
            ps.payload = readVal<uintptr_t>(mem, pool + kOffPoolPayload);
            const uintptr_t trees[2] = {
                readVal<uintptr_t>(mem, pruner + kOffPrunerRebuildTree0),
                readVal<uintptr_t>(mem, pruner + kOffPrunerRebuildTree1),
            };
            for (uintptr_t tr : trees) {
                if (!validPtr(tr)) continue;
                const uintptr_t root = readVal<uintptr_t>(mem, tr + kOffRebuildTreeRoot);
                if (ptrTreeBlocked(mem, wf, ps, root, orig, dir, len))
                    return true;
            }
        }
    }
    if (readVal<uint32_t>(mem, pruner + kOffPrunerSideCount) > 0) {
        const uintptr_t tree = readVal<uintptr_t>(mem, pruner + kOffPrunerSideTree);
        if (validPtr(tree)) {
            PrunerSnap side{};
            side.pruner       = pruner;
            side.count        = 0xFFFFFFFFu;
            side.treeObj      = tree;
            side.treeNodes    = readVal<uintptr_t>(mem, tree + kOffTreeNodes);
            side.leafDataBase = readVal<uintptr_t>(mem, tree + kOffTreeIndices);
            side.boxes        = readVal<uintptr_t>(mem, pruner + kOffPrunerSideBoxes);
            side.payload      = readVal<uintptr_t>(mem, pruner + kOffPrunerSidePayload);
            if (prunerTreeBlocked(mem, wf, side, orig, dir, len))
                return true;
        }
    }
    return false;
}

inline bool segmentBlocked(const Mem& mem, WorkerFrame& wf, uintptr_t world,
                           const FVector& start, const FVector& end) {
    const double dx = end.X - start.X;
    const double dy = end.Y - start.Y;
    const double dz = end.Z - start.Z;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 45.0) return false; // point-blank: visible
    const FVector dir(dx / len, dy / len, dz / len);
    // Offset start/end slightly inward so we never clip shooter or target body shapes.
    const FVector s(start.X + dir.X * 15.0, start.Y + dir.Y * 15.0, start.Z + dir.Z * 15.0);
    const double traceLen = len - 40.0;
    if (traceLen <= 1.0) return false;

    refreshFrame(mem, wf, world);
    for (int p = 0; p < 2; ++p) {
        const PrunerSnap& snap = wf.pruners[p];
        if (snap.count > 0 && prunerTreeBlocked(mem, wf, snap, s, dir, traceLen))
            return true;
        if (prunerExtrasBlocked(mem, wf, snap.pruner, s, dir, traceLen))
            return true;
    }
    return false;
}

class AsyncRaycaster {
public:
    // Checks head and chest; returns true if either has clear 3D LOS.
    // Sets `ready` to true once PhysX scene is active and slot has a result.
    bool isVisible(const Mem& mem, uintptr_t world, uintptr_t key,
                   const FVector& cam, const FVector& head, const FVector& chest,
                   bool& hasResult) {
        hasResult = false;
        if (!validPtr(world) || !key) return false;
        ensureStarted(&mem);

        const uint64_t now = nowMs();
        std::lock_guard<std::mutex> lk(mtx_);
        if (slots_.size() > 128) { slots_.clear(); queue_.clear(); ++epoch_; }
        Slot& sl = slots_[key];
        sl.job = Job{ world, cam, head, chest };

        const bool had = sl.hasResult;
        const bool vis = sl.visible;
        const uint64_t limit = vis ? (uint64_t)kVisibleRefreshMs : (uint64_t)kBlockedRefreshMs;
        if (!sl.pending && (!had || (now - sl.tick) >= limit) && queue_.size() < 96) {
            sl.pending = true;
            queue_.push_back(key);
            cv_.notify_one();
        }
        hasResult = had && physxOk_.load(std::memory_order_acquire);
        return vis;
    }

    bool sceneReady() const { return physxOk_.load(std::memory_order_acquire); }

    void shutdown() {
        stop_.store(true, std::memory_order_release);
        cv_.notify_all();
        for (auto& t : threads_)
            if (t.joinable()) t.join();
        threads_.clear();
        started_.store(false, std::memory_order_release);
    }

    ~AsyncRaycaster() { shutdown(); }

private:
    struct Job {
        uintptr_t world = 0;
        FVector cam{}, head{}, chest{};
    };
    struct Slot {
        Job job{};
        bool hasResult = false;
        bool visible   = false;
        bool pending   = false;
        uint64_t tick  = 0;
    };

    void ensureStarted(const Mem* memPtr) {
        bool expected = false;
        if (!started_.compare_exchange_strong(expected, true)) return;
        mem_ = memPtr;
        stop_.store(false, std::memory_order_release);
        for (int i = 0; i < kWorkerCount; ++i) {
            threads_.emplace_back([this]() { workerLoop(); });
        }
    }

    void workerLoop() {
        setpriority(PRIO_PROCESS, 0, 12);
        WorkerFrame wf{};
        while (!stop_.load(std::memory_order_acquire)) {
            uintptr_t key = 0;
            Job job{};
            uint64_t epoch = 0;
            {
                std::unique_lock<std::mutex> lk(mtx_);
                cv_.wait(lk, [&]() {
                    return stop_.load(std::memory_order_acquire) || !queue_.empty();
                });
                if (stop_.load(std::memory_order_acquire) && queue_.empty()) return;
                key = queue_.front();
                queue_.pop_front();
                const auto it = slots_.find(key);
                if (it == slots_.end()) continue;
                job = it->second.job;
                epoch = epoch_;
            }
            bool vis = false;
            bool ok = false;
            if (mem_ && validPtr(job.world)) {
                refreshFrame(*mem_, wf, job.world);
                ok = (wf.pruners[0].count > 0 || wf.pruners[1].count > 0);
                physxOk_.store(ok, std::memory_order_release);
                if (ok) {
                    const bool headVis = !segmentBlocked(*mem_, wf, job.world, job.cam, job.head);
                    if (headVis) {
                        vis = true;
                    } else if (!job.chest.isZero()) {
                        vis = !segmentBlocked(*mem_, wf, job.world, job.cam, job.chest);
                    }
                }
            }
            std::lock_guard<std::mutex> lk(mtx_);
            auto it = slots_.find(key);
            if (it != slots_.end() && epoch == epoch_) {
                it->second.visible   = vis;
                it->second.hasResult = ok;
                it->second.pending   = false;
                it->second.tick      = nowMs();
            }
        }
    }

    const Mem* mem_ = nullptr;
    std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<uintptr_t> queue_;
    uint64_t epoch_ = 0;
    std::unordered_map<uintptr_t, Slot> slots_;
    std::atomic<bool> started_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> physxOk_{false};
    std::vector<std::thread> threads_;
};

inline AsyncRaycaster g_raycaster;

} // namespace physx_los
