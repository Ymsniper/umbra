#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// The colour the game gives each squad, read without the rest of the reader so
// it can be checked offline: see test/squads_test.cpp.

#include "mem.hpp"
#include "runtime_offsets.hpp"

#include <cstring>
#include <map>
#include <vector>

// The colour index the game gives every other squad, by squad actor, read off
// our own squad's state. The game colours squads as seen from the viewer, so
// only our squad's list counts. Empty unless it reads as that list: each other
// squad once and never ours, each a live object with an index of its own, and
// at least one of them a squad a player in the match belongs to.
inline std::map<uintptr_t, int> squadColours(const Mem& mem, uintptr_t localSquad,
                                             const std::vector<uintptr_t>& states) {
    std::map<uintptr_t, int> out;
    uintptr_t state = mem.readPtr(localSquad + g_off.SquadActor_State);
    if (g_off.SquadActor_StateInArray && state && !(state & 7)) state = mem.readPtr(state);
    if (!state || (state & 7)) return out;
    const uintptr_t list = state + g_off.SquadState_ColorRep;
    const uintptr_t data = mem.readPtr(list);
    const int32_t   num  = mem.read<int32_t>(list + 8);
    const size_t stride = g_off.SquadColorRep_Stride, at = g_off.SquadColorRep_IndexOff;
    if (!data || (data & 7) || num < 1 || num > 32 || stride < 9 || stride > 0x100 || at >= stride)
        return out;
    std::vector<uint8_t> raw((size_t)num * stride);
    if (!mem.read_raw(data, raw.data(), raw.size())) return out;
    bool used[64] = {};
    for (int k = 0; k < num; k++) {
        const uint8_t* e = raw.data() + (size_t)k * stride;
        uintptr_t sq = 0;
        std::memcpy(&sq, e, sizeof sq);
        const int idx = (int8_t)e[at];
        if (!sq || (sq & 7) || sq == localSquad || idx < 0 || idx > 63 || used[idx]
            || out.count(sq) || !mem.vtableInModule(mem.readPtr(sq)))
            return {};
        used[idx] = true;
        out[sq] = idx;
    }
    for (uintptr_t ps : states)
        if (ps && out.count(mem.readPtr(ps + g_off.APlayerState_Squad))) return out;
    return {};
}
