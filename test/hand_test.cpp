// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Offline checks for src/hand.hpp: no game, no window.
//   g++ -std=c++17 -O1 -Isrc test/hand_test.cpp -o build/hand_test && build/hand_test

#include "hand.hpp"

#include <cmath>
#include <cstdio>

static int g_fail = 0, g_pass = 0;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; \
    std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void noise() {
    hand::Rng r(7);
    hand::Noise n;
    n.reset(r);
    // The wander settles at sigma / sqrt(2 theta) and never walks off.
    double sum = 0, sq = 0, most = 0, x = 0, y = 0;
    const int frames = 60 * 600;
    for (int i = 0; i < frames; i++) {
        n.step(r, 1.0 / 60.0, 0.0, x, y);
        sum += n.ouX; sq += n.ouX * n.ouX;
        most = std::max(most, std::fabs(x));
    }
    const double mean = sum / frames, sd = std::sqrt(sq / frames - mean * mean);
    CHECK(sd > 0.11 && sd < 0.19, "wander spread %.3f deg, expected about 0.15", sd);
    CHECK(most < 1.0, "the point strayed %.3f deg", most);

    // The shake alone, standing still and travelling.
    hand::Noise s;
    s.sigma = 0.0;
    s.reset(r);
    double still = 0, moving = 0;
    for (int i = 0; i < 120; i++) {
        s.step(r, 1.0 / 120.0, 0.0, x, y);  still  = std::max(still,  std::fabs(x));
    }
    for (int i = 0; i < 120; i++) {
        s.step(r, 1.0 / 120.0, 10.0, x, y); moving = std::max(moving, std::fabs(x));
    }
    CHECK(s.amp >= s.ampLo && s.amp <= s.ampHi, "shake size %.4f deg drawn", s.amp);
    CHECK(still <= s.amp + 1e-9 && still > s.amp * 0.9, "shake %.4f deg standing still, %.4f drawn", still, s.amp);
    CHECK(moving <= s.amp / 6.0 + 1e-9, "shake %.4f deg at 10 deg to go, %.4f drawn", moving, s.amp);

    // A stall is not time the hand spent moving.
    const double ox = n.ouX, t = n.t;
    n.step(r, 0.5, 0.0, x, y);
    CHECK(n.ouX == ox && n.t == t, "a 500 ms stall moved the wander");

    // The push noise grows with what is left to cover.
    double ps = 0, pq = 0;
    for (int i = 0; i < 20000; i++) { const double p = n.push(r, 4.0); ps += p; pq += p * p; }
    const double psd = std::sqrt(pq / 20000 - (ps / 20000) * (ps / 20000));
    CHECK(std::fabs(psd - 0.02) < 0.002, "push noise %.4f deg at 4 deg, expected 0.02", psd);
}

// A pull of 1/1.2 of the gap a frame at 60 fps, the default divisor, on a
// target that stands still `dist` pixels to the right.
struct Run { double miss0, atCorrection, end, final; bool stoppedInTime; };
static Run pull(hand::Rng& r, double dist) {
    hand::Reach h;
    double cx = 0.0;
    h.begin(r, dist, 0.0);
    Run out{ h.miss0, 0.0, h.end, 0.0, false };
    double ox = 0, oy = 0;
    bool wasReach = true;
    for (int f = 0; f < 120; f++) {
        h.step(1.0 / 60.0, dist - cx, 0.0, ox, oy);
        if (wasReach && h.part != 0) { out.atCorrection = cx; wasReach = false; }
        if (!h.on && !out.stoppedInTime) out.stoppedInTime = (f + 1) / 60.0 <= h.end + 2.0 / 60.0;
        cx += (dist + ox - cx) / 1.2;
    }
    out.final = cx;
    return out;
}

static void reach() {
    hand::Rng r(11);
    hand::Reach small;
    small.begin(r, 12.0, 5.0);
    double ox = 1, oy = 1;
    small.step(1.0 / 60.0, 12.0, 5.0, ox, oy);
    CHECK(!small.on && ox == 0 && oy == 0, "a 13 px nudge was given a reach");

    int past = 0, shortShown = 0, shorts = 0, late = 0, off = 0;
    const int runs = 4000;
    for (int i = 0; i < runs; i++) {
        const Run u = pull(r, 300.0);
        const bool isPast = u.miss0 > 0.0;
        if (isPast) { past++; CHECK(u.miss0 >= 0.02 && u.miss0 <= 0.08, "ran past by %.3f", u.miss0); }
        else {
            shorts++;
            CHECK(u.miss0 >= -0.08 && u.miss0 <= -0.03, "fell short by %.3f", u.miss0);
            // The fall short is seen: the crosshair stood short when the correction began.
            if (u.atCorrection < 300.0 * 0.985) shortShown++;
        }
        if (!u.stoppedInTime) late++;
        if (std::fabs(u.final - 300.0) > 0.5) off++;
    }
    const double pastShare = (double)past / runs;
    CHECK(pastShare > 0.12 && pastShare < 0.18, "ran past %.3f of the time, expected 0.15", pastShare);
    CHECK(shortShown == shorts, "the fall short showed on %d of %d", shortShown, shorts);
    CHECK(late == 0, "%d reaches outlasted 1.15 times their movement time", late);
    CHECK(off == 0, "%d runs did not end on the target", off);

    // A target the pull never catches still ends the reach on time.
    hand::Reach chase;
    chase.begin(r, 300.0, 0.0);
    int frames = 0;
    while (chase.on && frames < 600) { chase.step(1.0 / 60.0, 300.0, 0.0, ox, oy); frames++; }
    CHECK(frames / 60.0 <= chase.end + 2.0 / 60.0, "chasing, the reach took %.3f s for %.3f", frames / 60.0, chase.end);
}

int main() {
    noise();
    reach();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
