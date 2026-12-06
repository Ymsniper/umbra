#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// What a hand puts into a pull that a filter does not.
//
// A smoothed pull is exact: it holds the point to the pixel for as long as the
// button is down and lands on it the same way every time, and no hand does
// either. These are the motor-synergy models (an Ornstein-Uhlenbeck drift,
// the 8 to 12 Hz physiological tremor, Harris-Wolpert signal-dependent noise,
// and a first reach under Fitts' law that falls short or runs past and is put
// right by a correction), with the amounts a rotation aim was tuned to.
//
// They are layered on the pull, never in place of it: the wander and the shake
// move the point the pull goes to, the push noise rides on each move, and the
// reach moves the point for the first fraction of a second on a new target.
// Nothing here reads the game. It is handed pixels and seconds and hands back
// pixels and degrees, so it is checked offline: see test/hand_test.cpp.

#include <algorithm>
#include <cmath>
#include <random>

namespace hand {

constexpr double kPi = 3.14159265358979323846;

using Rng = std::mt19937_64;

inline Rng& rng() {
    static Rng r{ std::random_device{}() };
    return r;
}
inline double uniform(Rng& r, double lo, double hi) {
    return std::uniform_real_distribution<double>(lo, hi)(r);
}
inline double normal(Rng& r) {
    return std::normal_distribution<double>(0.0, 1.0)(r);
}

// THE WANDER AND THE SHAKE, in degrees, since a hand turns the view by angle.
//
// The wander is mean-reverting, so it strays and comes back and never walks
// off: its spread settles at sigma / sqrt(2 theta), 0.15 degrees. The shake is
// one sine a hand keeps for a whole target, its rate and size drawn when the
// target is taken, and it quietens while the hand is travelling, the way the
// tremor does under a fast move. Both are where the point is moved to, not a
// move made each frame: added to a move, a wander adds up into a walk the pull
// has to keep taking back.
struct Noise {
    double theta = 2.0, sigma = 0.3;
    double hzLo = 8.0, hzHi = 12.0;
    double ampLo = 0.02, ampHi = 0.05;   // degrees
    double pushK = 0.005;                // degrees of noise a degree still to go

    double ouX = 0.0, ouY = 0.0;
    double hz = 10.0, phX = 0.0, phY = 0.0, amp = 0.03;
    double t = 0.0;

    void reset(Rng& r) {
        ouX = ouY = 0.0;
        t = 0.0;
        hz  = uniform(r, hzLo, hzHi);
        phX = uniform(r, 0.0, 2.0 * kPi);
        phY = uniform(r, 0.0, 2.0 * kPi);
        amp = uniform(r, ampLo, ampHi);
    }

    // One frame, `dt` seconds after the last, with `togoDeg` still to cover:
    // where the hand has strayed to from the point. A gap of more than 100 ms
    // is a stall, not time the hand spent moving, so it does not move it.
    void step(Rng& r, double dt, double togoDeg, double& x, double& y) {
        if (dt > 0.0 && dt <= 0.1) {
            const double sq = std::sqrt(dt);
            ouX += -theta * ouX * dt + sigma * sq * normal(r);
            ouY += -theta * ouY * dt + sigma * sq * normal(r);
            t += dt;
        }
        const double quiet = 1.0 / (1.0 + togoDeg * 0.5);
        x = ouX + amp * quiet * std::sin(2.0 * kPi * hz * t + phX);
        y = ouY + amp * quiet * std::sin(2.0 * kPi * hz * t + phY);
    }

    // The push's own noise on one axis of one move: the harder the hand
    // pushes, the less exactly it moves.
    double push(Rng& r, double togoDeg) const {
        return pushK * togoDeg * normal(r);
    }
};

// THE FIRST REACH. A hand sent at a target covers 92 to 97 percent of the way
// in its first move, or one time in seven runs 2 to 8 percent past, and a
// correction starts a little over half way through the movement time Fitts'
// law gives the distance. The correction covers 88 to 102 percent of what was
// left, and a quarter of the time a second one takes what that one missed.
//
// The point the pull goes to is moved along the way the target lay when it
// was taken, by the share it falls short or runs past, and stays moved with the
// target. A correction starts only once the crosshair has got to where it was
// going, so a slow smoothing does not hide the fall short, and the whole reach
// is over by 1.15 times the movement time whatever has happened, so the aim is
// never kept short of someone who keeps moving.
struct Reach {
    double fittsA = 50.0, fittsB = 150.0;   // ms, ms a bit
    double width = 20.0;                     // px: a nudge inside it has nothing to miss
    double shortLo = 0.92, shortHi = 0.97;
    double pastP = 0.15, pastLo = 1.02, pastHi = 1.08;
    double secondP = 0.25;

    bool   on = false;
    int    part = 0;          // 0 the reach, 1 the correction, 2 the second
    double wx = 0.0, wy = 0.0;// the way to the point when it was taken, px
    double t = 0.0, mt = 0.0, at1 = 0.0, at2 = 0.0, end = 0.0;   // s
    double miss0 = 0.0, miss1 = 0.0;   // share of the way the point is moved

    void stop() { on = false; }

    // A new target, the crosshair `x`, `y` pixels from the point.
    void begin(Rng& r, double x, double y) {
        const double d = std::hypot(x, y);
        on = d > width;
        if (!on) return;
        wx = x; wy = y;
        t = 0.0;
        part = 0;
        mt = std::max(80.0, (fittsA + fittsB * std::log2(d / width + 1.0))
                                * std::exp(0.08 * normal(r))) / 1000.0;
        const bool past = uniform(r, 0.0, 1.0) < pastP;
        miss0 = (past ? uniform(r, pastLo, pastHi) : uniform(r, shortLo, shortHi)) - 1.0;
        const double left = 1.0 - uniform(r, 0.88, 1.02);
        miss1 = (uniform(r, 0.0, 1.0) < secondP) ? miss0 * left : 0.0;
        at1 = mt * uniform(r, 0.55, 0.68);
        at2 = mt * uniform(r, 0.78, 0.88);
        end = mt * 1.15;
    }

    double miss() const { return part == 0 ? miss0 : part == 1 ? miss1 : 0.0; }

    // One frame, `dt` seconds on, the crosshair `x`, `y` pixels from the
    // target's point: how far to move that point this frame.
    void step(double dt, double x, double y, double& ox, double& oy) {
        ox = oy = 0.0;
        if (!on) return;
        t += std::clamp(dt, 0.0, 0.1);
        const double m = miss();
        const double gap = std::hypot(x + wx * m, y + wy * m);
        const bool there = gap <= std::max(2.0, 0.25 * std::fabs(m) * std::hypot(wx, wy));
        const bool late = t >= end;
        if (part == 0 && ((t >= at1 && there) || late)) part = 1;
        else if (part == 1 && ((t >= at2 && there) || late)) part = 2;
        if (part == 2 && t >= end) { on = false; return; }
        ox = wx * miss();
        oy = wy * miss();
    }
};

} // namespace hand
