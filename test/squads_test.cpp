// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Offline checks for src/squads.hpp. The squads, their states and the colour
// list are laid out in this process's own memory and read back through Mem.
//   g++ -std=c++17 -O1 -Isrc test/squads_test.cpp -o build/squads_test && build/squads_test

#include "squads.hpp"

#include <cstdio>
#include <unistd.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; \
    std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct alignas(8) Obj { uint8_t b[0x600] = {}; };

template <class T> static void put(Obj& o, size_t at, T v) { std::memcpy(o.b + at, &v, sizeof v); }
static uintptr_t addr(const void* p) { return (uintptr_t)p; }

// A game module of 256 bytes, so a squad's first qword can be a vtable in it.
alignas(8) static uint8_t g_module[256];

struct World {
    Obj ours, b, c, d, state, arr, list, ps1, ps2;
    std::vector<uintptr_t> states;

    // Our squad's list names b, c and d with the indices given, each entry
    // 0x20 apart with its index at +0x18.
    World(int ib = 0, int ic = 1, int id = 2) {
        const uintptr_t vt = addr(g_module) + 64;
        for (Obj* s : { &ours, &b, &c, &d }) put(*s, 0, vt);
        put(ours, 0x2E0, addr(arr.b));         // a TArray: data first
        put(arr, 0, addr(state.b));             // its first element, the state
        put(state, 0x1C8, addr(list.b));
        put(state, 0x1C8 + 8, (int32_t)3);
        put(state, 0x1C8 + 12, (int32_t)4);
        const Obj* who[3] = { &b, &c, &d };
        const int  idx[3] = { ib, ic, id };
        for (int k = 0; k < 3; k++) {
            put(list, k * 0x20, addr(who[k]->b));
            put(list, k * 0x20 + 0x18, (uint8_t)idx[k]);
        }
        put(ps1, 0x490, addr(c.b));
        put(ps2, 0x490, addr(ours.b));
        states = { addr(ps1.b), addr(ps2.b) };
    }
    std::map<uintptr_t, int> read(const Mem& m) { return squadColours(m, addr(ours.b), states); }
};

int main() {
    Mem mem;
    mem.pid = getpid();
    mem.modbase = addr(g_module);
    mem.modend = addr(g_module) + sizeof g_module;
    g_off.SquadActor_State = 0x2E0;
    g_off.SquadActor_StateInArray = 1;
    g_off.SquadState_ColorRep = 0x1C8;
    g_off.SquadColorRep_Stride = 0x20;
    g_off.SquadColorRep_IndexOff = 0x18;
    g_off.APlayerState_Squad = 0x490;

    {
        World w(2, 0, 1);
        auto m = w.read(mem);
        CHECK(m.size() == 3, "a good list read %zu squads", m.size());
        CHECK(m[addr(w.b.b)] == 2 && m[addr(w.c.b)] == 0 && m[addr(w.d.b)] == 1, "indices not as listed");
        CHECK(!m.count(addr(w.ours.b)), "our own squad got a colour index");
    }
    {
        World w(1, 1, 2);
        CHECK(w.read(mem).empty(), "two squads sharing an index were taken");
    }
    {
        World w;
        put(w.list, 0x20, addr(w.ours.b));
        CHECK(w.read(mem).empty(), "a list naming our own squad was taken");
    }
    {
        World w;
        put(w.list, 0x40, addr(w.b.b));
        CHECK(w.read(mem).empty(), "a list naming one squad twice was taken");
    }
    {
        World w;
        put(w.d, 0, (uintptr_t)0x1000);
        CHECK(w.read(mem).empty(), "a squad without a vtable in the module was taken");
    }
    {
        World w;
        w.states = { addr(w.ps2.b) };
        CHECK(w.read(mem).empty(), "a list naming no squad any player is in was taken");
    }
    {
        World w;
        put(w.list, 0x18, (uint8_t)0xF0);
        CHECK(w.read(mem).empty(), "a negative index was taken");
    }
    {
        // Read as if the state were held directly, the array's data pointer is
        // taken for the state, and what lies there is no list.
        World w;
        g_off.SquadActor_StateInArray = 0;
        CHECK(w.read(mem).empty(), "the array read as the state gave a list");
        g_off.SquadActor_StateInArray = 1;
    }
    {
        World w;
        put(w.state, 0x1C8 + 8, (int32_t)0);
        CHECK(w.read(mem).empty(), "an empty list gave colours");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
