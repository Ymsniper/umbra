#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Whether a player can actually be seen, and therefore shot.
//
// The engine already works this out every frame: it decides what to draw, and
// it stamps each mesh with the time of the frame it last drew it in. Reading
// that stamp is a better answer than anything a tool can compute from outside,
// because it is the same answer the game itself acted on, occlusion, culling,
// destroyed walls and all. What it takes to use it is getting four things right.
//
// WHICH STAMP. A mesh is drawn into more than the view on your screen: shadow
// maps, reflections and other passes all count as "rendered". The engine keeps
// a second stamp beside the first that is only touched when the mesh is drawn
// on screen, and that is the one worth reading. Which of the neighbouring
// fields it is differs by build, so it is not assumed: both are read, and the
// one that is never ahead of the other, and falls behind it at least sometimes,
// is the on-screen one. That is what being a subset means, written as a test.
//
// WHICH FRAMES COUNT. A stamp is the world's time for one frame, so a player is
// being drawn when their stamp belongs to one of the latest frames drawn, and
// that is a question about frames, not about how long ago. The newest stamp
// seen being written is the newest frame drawn, and the two before it still
// count: one because a read can land while the renderer is part way through
// stamping a frame, one because the game leaves a body out of a frame now and
// then with nothing in front of it. Asked that way a stall changes nothing: while the game draws
// no frame nobody's stamp falls behind one, where a clock carried on by the
// wall called everyone on screen hidden for as long as the stall lasted, and
// the one late frame that ended it, carrying the time from before, set that
// clock back and put every stamp after it in the future.
//
// WHEN NOBODY IS DRAWN. Then no stamp moves, and frames still pass. The world's
// own TimeSeconds says so: it is the time the stamps are written from, it moves
// once a frame whoever is drawn, and it stands still when the game does. It
// runs a frame or so ahead of the stamps, which is why a stamp is never judged
// against it: it only says that frames have gone by, and which. It is believed
// while it keeps agreeing with the stamps being written, and without it the
// wall clock stands in, with two of the game's frames for slack.
//
// ONE FRAME IS NOT BEING SEEN. A mesh coming into the view is drawn for a frame
// before the game has tested it against the walls: the test is a query on the
// frame before, and for a mesh that was not in that frame the answer is taken
// to be yes. So turning toward a player behind a wall stamps them once. Two
// different frames' stamps are what being drawn looks like.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>
#include "structs.hpp"

namespace vis {

// The floats around the derived one, read together. Which is which is decided
// by how they behave, not by their order.
inline constexpr int kNeighbours = 5;
inline constexpr int kOffsets[kNeighbours] = {-8, -4, 0, 4, 8};

struct Sample {
    float v[kNeighbours] = {0, 0, 0, 0, 0};
};

// A stamp is a float and the world's time a double, so the two can read a
// little apart for being the same number.
inline constexpr double kRound = 0.005;

// Decides which neighbour is the on-screen stamp, from the one rule that has to
// hold: a mesh cannot be drawn on screen at a time it was not drawn at all, so
// the on-screen stamp is never ahead of the other one. A field that is always
// equal is the same stamp read twice, which tells us nothing; a field that is
// sometimes behind is the one we want.
class FieldPick {
public:
    // The index into kOffsets that is believed to hold the on-screen stamp,
    // or 2 (the derived offset itself) while nothing better has shown itself.
    int index() const { return chosen_; }
    int offset() const { return kOffsets[chosen_]; }
    bool decided() const { return decided_; }
    int  offScreenSeen() const { return far_[chosen_]; }

    void observe(const Sample& s) {
        const float all = s.v[2];
        if (!plausible(all)) return;
        for (int i = 0; i < kNeighbours; i++) {
            if (i == 2) continue;
            const float v = s.v[i];
            // A mesh never drawn on screen keeps whatever the field started
            // as, which is not a time at all. That is not a reason to throw
            // the field out: it is the very case being looked for, so it
            // counts as being a long way behind.
            if (!plausible(v)) { far_[i]++; continue; }
            // Ahead of the stamp we already have cannot be an on-screen stamp.
            if (v > all + 0.001f) { ahead_[i]++; continue; }
            // The signature is both of these, from the same field: level with
            // the other stamp for a player being drawn on screen, and a long
            // way behind it for one that is only in a shadow map. A field that
            // merely lags, the way a submission time does, is level with it
            // never; a field that is frozen is level with it never either.
            if (all - v < 0.020f) level_[i]++;
            else if (all - v > 0.500f) far_[i]++;
        }
        if (++seen_ < 240) return;                 // a few seconds of watching

        int best = 2, bestFar = 0;
        for (int i = 0; i < kNeighbours; i++) {
            if (i == 2 || ahead_[i] > 2) continue;             // not a subset
            if (level_[i] < 20 || far_[i] < 20) continue;      // not the signature
            if (far_[i] > bestFar) { bestFar = far_[i]; best = i; }
        }
        if (best != chosen_) chosen_ = best;
        decided_ = true;
    }

    void reset() {
        for (int i = 0; i < kNeighbours; i++) ahead_[i] = far_[i] = level_[i] = 0;
        seen_ = 0;
        chosen_ = 2;
        decided_ = false;
    }

private:
    // A stamp is a time since the level began, and an unrendered mesh carries a
    // large negative default rather than zero.
    static bool plausible(float v) {
        return std::isfinite(v) && v > 0.f && v < 1e7f;
    }

    int ahead_[kNeighbours] = {0, 0, 0, 0, 0};   // disqualifying
    int far_[kNeighbours]   = {0, 0, 0, 0, 0};   // a long way behind: off screen
    int level_[kNeighbours] = {0, 0, 0, 0, 0};   // level with it: on screen
    int seen_ = 0;
    int chosen_ = 2;
    bool decided_ = false;
};

// Which stamps are being written right now. A stamp that moved on since it was
// last read, by no more than the time that has passed since, belongs to a mesh
// the game is drawing at this moment, so it is the time of a frame just drawn.
// One that stands still says nothing about now, whatever it reads; and one that
// leapt further than time allows is not a stamp at all. A player being killed
// and torn down can leave anything in those fields for a while, and the newest
// of all the stamps, taken as now, then put every real stamp in the past for
// good: everyone read hidden until the next level.
class Liveness {
public:
    // Once a pass, before the stamps. `ceiling` is the world's own time, read
    // after the stamps were, when it is trusted: nothing is drawn at a time the
    // world has not reached, so a stamp past it is not the game's, and nothing
    // else needs guessing. Without it, `expected` is the newest frame as the
    // clock had it, carried on to this pass, or zero with no clock yet.
    void begin(double wall, double expected = 0.0, double ceiling = 0.0) {
        wall_ = wall; expected_ = expected; ceiling_ = ceiling;
        cand_.clear(); over_ = 0;
    }

    // True when `stamp`, for whatever `key` names, is one being written now.
    // Only a change between two reads close together was written between them:
    // a player read again after a spell out of the list, or after this reader
    // stalled, carries a stamp that may have changed seconds ago.
    bool advance(uintptr_t key, float stamp) {
        if (!(stamp > 0.f)) return false;
        Rec& r = recs_[key];
        bool live = false;
        if (r.seen && stamp > r.stamp && wall_ - r.seenAt <= kSeenGap) {
            const double dt = wall_ - r.wall;         // since it last moved
            live = dt > 0.0 && (double)(stamp - r.stamp) <= dt + kLeap;
        }
        if (!r.seen || stamp != r.stamp) { r.stamp = stamp; r.wall = wall_; r.seen = true; }
        r.seenAt = wall_;
        if (live) cand_.push_back({ key, stamp });
        return live;
    }

    // After the stamps: the newest of those being written now that the game
    // can have written, or zero when none is.
    //
    // Under the world's time that is every one not past it. Without it, the
    // stamps have only each other and the clock so far. Frames are drawn in
    // order, so the stamps written in one pass belong together: one reading
    // past the rest is not the game's, and is not asked again for a while. When
    // all of them read past the clock it is the clock that is behind, and it
    // follows them once they have kept on for a few passes with nothing still
    // being written at the old time: by up to the 0.4 s the engine gives the
    // frame after a stall, and further than that only for two of them in step
    // or for one that keeps on a good while longer.
    //
    // None of this takes anything away from a player. Leaving a stamp's player
    // unbelieved for ten seconds, as this once did, turned one late frame after
    // a stall into a minute of everyone in plain view reading hidden, each
    // disbelieved in turn for being right.
    float newest() {
        float best = 0.f;
        if (ceiling_ > 0.0) {
            for (const Cand& c : cand_) {
                if ((double)c.stamp > ceiling_ + kRound) { over_++; continue; }
                best = std::max(best, c.stamp);
            }
        } else {
            int okN = 0;
            for (const Cand& c : cand_)
                if (!ahead(c)) { okN++; best = std::max(best, c.stamp); }
            float farHi = 0.f, farLo = 1e30f, kept = 0.f;
            int farN = 0;
            for (const Cand& c : cand_) {
                if (!ahead(c)) continue;
                Rec& r = recs_[c.key];
                if (okN > 0) { r.suspectUntil = wall_ + kSuspect; continue; }
                if (wall_ < r.suspectUntil) continue;
                if (wall_ - r.aheadLast > kSeenGap) r.aheadFirst = wall_;
                r.aheadLast = wall_;
                const bool near = (double)c.stamp <= expected_ + kAgree;
                if (wall_ - r.aheadFirst >= (near ? kKeptNear : kKeptOn)) kept = std::max(kept, c.stamp);
                if (near) continue;
                farN++;
                farHi = std::max(farHi, c.stamp);
                farLo = std::min(farLo, c.stamp);
            }
            if (okN == 0) {
                best = kept;
                if (farN >= 2 && farHi - farLo <= kStep) best = std::max(best, farHi);
            }
        }
        if (recs_.size() > 512) recs_.clear();
        return best;
    }

    // How many stamps being written this pass read past the world's time.
    int over() const { return over_; }
    void reset() { recs_.clear(); cand_.clear(); }

private:
    // A frame after a stall is given at most 0.4 s by the engine, so that is
    // the furthest one stamp can be past the one before it, or past a clock
    // that the late frame before it was taken for.
    static constexpr double kLeap = 0.45;          // s
    static constexpr double kAgree = 0.45;         // s
    static constexpr double kNear = 0.06;          // s: a few frames, past which stamps do not belong together
    static constexpr float  kStep = 0.25f;         // s: stamps of the same few frames
    static constexpr double kKeptOn = 0.30;        // s: garbage does not keep time this long
    static constexpr double kKeptNear = 0.03;      // s: a few passes with nothing against it
    static constexpr double kSuspect = 2.0;        // s
    static constexpr double kSeenGap = 0.15;       // s: reads further apart than this say nothing of now
    struct Rec {
        float stamp = 0.f;
        double wall = 0.0, seenAt = 0.0;
        bool seen = false;
        double aheadFirst = 0.0, aheadLast = -1e9, suspectUntil = 0.0;
    };
    struct Cand { uintptr_t key; float stamp; };
    bool ahead(const Cand& c) const {
        return expected_ > 0.0 && (double)c.stamp > expected_ + kNear;
    }
    std::unordered_map<uintptr_t, Rec> recs_;
    std::vector<Cand> cand_;
    double wall_ = 0.0, expected_ = 0.0, ceiling_ = 0.0;
    int over_ = 0;
};

// The frames the game has drawn, and so which stamps are current.
class Clock {
public:
    // Once a pass, after the stamps. `live` is the newest stamp being written
    // now (see Liveness), or zero when none is. `wall` is any steady clock, in
    // seconds. `world` is the world the stamps' time is read from and `t` its
    // TimeSeconds, read after the stamps, negative when it could not be;
    // `worldFrame` is its own frame time when that came along.
    void feed(float live, double wall, uintptr_t world = 0, double t = -1.0,
              float worldFrame = 0.f) {
        wall_ = wall;
        wentBack_ = 0.0;

        // A new world starts its clock again, and every stamp with it.
        if (world && world != world_) {
            if (world_) { frames_ = 0; stepN_ = stepAt_ = 0; }
            world_ = world;
            dropWorld();
        }

        const bool readBefore = read_;
        read_ = world != 0 && t > 0.0;
        if (read_ && tickN_ > 0 && t < tick_[0] - 1.0) dropWorld();   // started again
        if (read_) {
            if (tickN_ == 0 || t > tick_[0] + 1e-5) {
                // Read every pass and not moved for this long: the game stood still.
                if (tickN_ > 0 && readBefore && wall - tickWall_ > kStall)
                    stalled_ = wall - tickWall_;
                for (int i = kTicks - 1; i > 0; i--) tick_[i] = tick_[i - 1];
                tick_[0] = t;
                if (tickN_ < kTicks) tickN_++;
                tickWall_ = wall;
            }
            t_ = t;
            worldFrame_ = worldFrame > 0.f ? worldFrame : 0.f;
        }

        if (live > 0.f) {
            liveWall_ = wall;
            const double lv = live;
            if (frames_ == 0) {
                f_[0] = lv; frames_ = 1; f1Wall_ = wall; back_ = 0;
            } else if (lv > f_[0] + kSame) {
                // How far it moves on between frames is the game's own frame,
                // measured rather than assumed.
                const double step = lv - f_[0];
                if (step > 0.001 && step < 0.5) {
                    steps_[stepAt_++ % kSteps] = (float)step;
                    if (stepN_ < kSteps) stepN_++;
                }
                for (int i = kFrames - 1; i > 0; i--) f_[i] = f_[i - 1];
                f_[0] = lv;
                if (frames_ < kFrames) frames_++;
                f1Wall_ = wall; back_ = 0;
            } else if (lv >= f_[0] - kSame) {
                f1Wall_ = wall; back_ = 0;            // the same frame, still being stamped
            } else if (lv < f_[0] - kBack) {
                // Frames are drawn in order, so a stamp being written now is
                // never older than the newest frame. When one keeps being,
                // the newest frame is what is wrong: a new level's clock begun
                // again, or something taken for a stamp that was not one.
                if (++back_ >= kBackPasses) {
                    wentBack_ = f_[0] - lv;
                    f_[0] = lv; frames_ = 1; f1Wall_ = wall; back_ = 0;
                    stepN_ = stepAt_ = 0;
                }
            }
            if (read_) {
                lead_[leadAt_++ % kLeads] = t - lv;
                if (leadN_ < kLeads) leadN_++;
            }
        }

        // The world's clock is the stamps' clock when the newest stamp being
        // written is never past it and is, some of the time, right up with it.
        const bool was = ok_;
        ok_ = false;
        if (read_ && tickN_ >= kTicks && leadN_ >= kLeadsNeeded) {
            double lo = 1e18;
            for (int i = 0; i < leadN_; i++) lo = std::min(lo, lead_[i]);
            leadLo_ = lo;
            ok_ = lo >= -kRound && lo <= kTight;
        }
        if (ok_ != was) changed_ = true;
        // Under the world's time a newest frame past it is not one.
        if (ok_ && frames_ > 0 && f_[0] > t_ + kRound) frames_ = 0;
    }

    // The world's clock stopped being one the stamps agree with: stamps keep
    // being written past it. It has to earn its place again.
    void dropWorld() {
        tickN_ = 0; leadN_ = leadAt_ = 0;
        if (ok_) changed_ = true;
        ok_ = false;
    }

    // Whether there is anything to judge by yet.
    bool have() const { return frames_ > 0 || read_; }
    // Whether the world's clock is counting the frames.
    bool world() const { return ok_; }
    // The world's time when it is trusted, for Liveness; zero when not.
    double ceiling() const { return ok_ ? t_ : 0.0; }

    // The newest frame known to have been drawn.
    double now() const {
        if (frames_ == 0) return read_ ? t_ : 0.0;
        if (ok_) return std::max(f_[0], drawnByWorld(0));
        return f_[0] + (wall_ - f1Wall_);
    }
    // The same, carried to `wall`, for a pass about to be read.
    double expect(double wall) const {
        if (frames_ == 0) return 0.0;
        return ok_ ? now() : f_[0] + (wall - f1Wall_);
    }

    // The oldest stamp that still counts as being drawn. `setting` is the
    // slack asked for in seconds, which can only ever loosen it.
    //
    // Under the world's clock that is the third newest frame seen, or the one
    // before the frame the world's clock says has certainly been drawn since,
    // which in practice has one more drawn after it. Without it, two frames
    // behind now on the wall clock.
    double floor(double setting) const {
        const double n = now();
        if (frames_ == 0) return read_ ? n - std::max(setting, slack()) - kSame : 0.0;
        if (!ok_) return n - std::max(setting, slack()) - kSame;
        // Fewer frames seen than count, just after starting: the ones not
        // seen are taken to have come a frame apart before the oldest that was.
        const double oldest = f_[frames_ - 1] - (kFrames - frames_) * (double)frameNow();
        const double f = std::max(oldest, drawnByWorld(1));
        return std::min(f, n - setting) - kSame;
    }

    // How long a stamp seen being written stays current for that alone. Under
    // the world's clock the frames say, and this is no time at all. Without
    // it, the clock a stamp is judged against is carried by the wall and can
    // be off by what a stall left it, so a stamp is good for the same two
    // frames by the wall after it last moved.
    double hold(double setting) const { return ok_ ? 0.0 : std::max(setting, slack()); }

    // How long since a stamp was last seen being written.
    double sinceLive() const { return frames_ > 0 ? wall_ - liveWall_ : -1.0; }
    // How far the world's clock is past the newest stamp, at its closest of
    // late; negative when it cannot be said.
    double worldAhead() const { return (read_ && leadN_ >= kLeadsNeeded && tickN_ >= kTicks) ? leadLo_ : -1.0; }

    // The middle of the recent jumps between frames, so one long hitch does
    // not set it; or the world's own frame time when its clock is trusted.
    float frameNow() const {
        if (ok_ && worldFrame_ > 0.f) return worldFrame_;
        if (stepN_ == 0) return 0.f;
        float v[kSteps] = {0};
        for (int i = 0; i < stepN_; i++) v[i] = steps_[i];
        for (int i = 1; i < stepN_; i++)
            for (int j = i; j > 0 && v[j] < v[j-1]; j--) std::swap(v[j], v[j-1]);
        return v[stepN_ / 2];
    }

    // News for the log, each told once.
    bool worldChanged() { const bool c = changed_; changed_ = false; return c; }
    double wentBack() const { return wentBack_; }
    double stalled() { const double s = stalled_; stalled_ = 0.0; return s; }

    void reset() { *this = Clock(); }

private:
    double slack() const {
        const float fr = frameNow();
        return fr > 0.f ? 2.0 * fr + 0.004 : 0.0;
    }
    // A frame the world's clock says has been drawn, whoever was in it, and
    // the frames before that one, `back` of them. The game thread runs no more
    // than a frame ahead of the renderer, so the time two changes back is a
    // frame drawn. Where the stamps have been seen trailing by more than that,
    // it is as far back as they have trailed, and a frame more.
    double drawnByWorld(int back) const {
        if (tickN_ < kTicks) return 0.0;
        double hi = 0.0;
        for (int i = 0; i < leadN_; i++)
            if (lead_[i] <= kLeadMax) hi = std::max(hi, lead_[i]);
        return std::min(tick_[kSure + back], t_ - hi - (1 + back) * (double)frameNow());
    }

    static constexpr double kSame = 0.002;      // s: within this, the same frame
    static constexpr double kBack = 0.05;       // s
    static constexpr int    kBackPasses = 3;
    static constexpr double kTight = 0.05;      // s: the closest the two must come
    static constexpr double kLeadMax = 0.15;    // s: further apart than this is a stall ending
    static constexpr double kStall = 0.10;      // s: a gap worth mentioning
    static constexpr int    kLeads = 32, kLeadsNeeded = 8;
    static constexpr int    kSteps = 16;
    static constexpr int    kFrames = 3;        // the frames that count as now
    static constexpr int    kSure = 2;          // changes of the world's clock back to a frame surely drawn
    static constexpr int    kTicks = kSure + 2;

    double wall_ = 0.0;
    // the frames, from the stamps
    double f_[kFrames] = {0};           // the newest frames seen drawn, newest first
    int    frames_ = 0;
    double f1Wall_ = 0.0, liveWall_ = 0.0;
    int    back_ = 0;
    double wentBack_ = 0.0;
    float  steps_[kSteps] = {0};
    int    stepAt_ = 0, stepN_ = 0;
    // the world's clock
    uintptr_t world_ = 0;
    bool   read_ = false, ok_ = false, changed_ = false;
    double t_ = -1.0;
    float  worldFrame_ = 0.f;
    double tick_[kTicks] = {0};         // its last different readings, newest first
    int    tickN_ = 0;
    double tickWall_ = 0.0, stalled_ = 0.0;
    double lead_[kLeads] = {0};         // how far past the newest stamp it has read
    int    leadAt_ = 0, leadN_ = 0;
    double leadLo_ = -1.0;
};

// Whether a body can be on your screen at all. A stamp says a body was drawn,
// and a body is drawn for more than your view: for the shadows it casts, and
// for any other view the game renders. One wholly outside your view can only
// have been drawn for one of those. The body is a sphere, tested against the
// four sides of the view as planes, so anyone even partly in counts as in.
// `cam` is the camera basis the ESP projects with: forward, right and up in its
// first three rows, the eye in the fourth. `fovDeg` is vertical, as this game's
// is, and `aspect` widens it to the sides.
class View {
public:
    View(const FMatrix& cam, double fovDeg, double aspect) : cam_(cam) {
        const double v = std::clamp(fovDeg, 1.0, 170.0) * 3.14159265358979323846 / 360.0;
        const double tanV = std::tan(v), tanH = tanV * (aspect > 0.1 ? aspect : 16.0 / 9.0);
        cosV_ = 1.0 / std::sqrt(1.0 + tanV * tanV); sinV_ = tanV * cosV_;
        cosH_ = 1.0 / std::sqrt(1.0 + tanH * tanH); sinH_ = tanH * cosH_;
    }
    bool holds(const FVector& centre, double radius) const {
        const double dx = centre.X - cam_.m[3][0];
        const double dy = centre.Y - cam_.m[3][1];
        const double dz = centre.Z - cam_.m[3][2];
        const double depth = dx * cam_.m[0][0] + dy * cam_.m[0][1] + dz * cam_.m[0][2];
        if (depth < -radius) return false;
        const double right = dx * cam_.m[1][0] + dy * cam_.m[1][1] + dz * cam_.m[1][2];
        const double up    = dx * cam_.m[2][0] + dy * cam_.m[2][1] + dz * cam_.m[2][2];
        // how far outside each side's plane the centre lies, against the radius
        if (std::fabs(right) * cosH_ - depth * sinH_ > radius) return false;
        if (std::fabs(up)    * cosV_ - depth * sinV_ > radius) return false;
        return true;
    }
private:
    FMatrix cam_;
    double cosV_ = 1, sinV_ = 0, cosH_ = 1, sinH_ = 0;
};

// The verdict for one player, from whether their stamp is current each pass.
//
// Two passes of disagreement before it changes. The stamp is a frame or two
// behind the game by the time it is read, so a player crossing a doorway sits
// on the boundary for a moment; without this the answer chatters, and
// everything downstream chases it.
//
// And to be seen, two different frames' stamps. See ONE FRAME IS NOT BEING
// SEEN at the top: a single stamp is what the game leaves on a mesh it drew
// once before finding it was behind a wall.
class Verdict {
public:
    bool update(bool current, float stamp) {
        oneFrame_ = false;
        if (!current) {
            oneFrame_ = frames_ == 1 && !state_;
            frames_ = 0;
        } else if (stamp != last_ || frames_ == 0) {
            if (frames_ < 1000) frames_++;
        }
        last_ = stamp;
        if (current == state_) { run_ = 0; return state_; }
        if (++run_ >= 2 && (!current || frames_ >= 2)) { state_ = current; run_ = 0; }
        return state_;
    }
    bool state() const { return state_; }
    // True on the pass a stamp stopped being current having only ever been one
    // frame's: the game drew this mesh once and thought better of it.
    bool oneFrame() const { return oneFrame_; }
    void reset(bool v) { state_ = v; run_ = 0; frames_ = 0; }

private:
    bool  state_ = true;
    int   run_ = 0;
    int   frames_ = 0;        // different stamps seen while it has been current
    float last_ = 0.f;
    bool  oneFrame_ = false;
};

// One player's stamps for a pass, in.
struct Seen {
    uintptr_t key = 0;
    Sample    stamps;
    bool      inView = true;      // can be on your screen at all (see View)
    bool      self = false;
};

// And what they come to, out.
struct Told {
    float stamp = 0.f;        // the one judged by
    bool  current = false;    // belongs to one of the latest frames drawn
    bool  visible = true;
    bool  was = true;         // the verdict before this pass
    bool  past = false;       // reads past the world's time: not the game's
    bool  oneFrame = false;   // just now drawn for a single frame, and not shown
};

// A pass of the reader, whole: which stamp, which frames, who is being drawn.
// Kept here, apart from the memory it is read out of, so it can be run against
// frames that are made up to go wrong the ways the game has.
class Judge {
public:
    // `world`, `worldNow` and `worldFrame` are the world's clock read after the
    // stamps (see Clock::feed); `setting` is the slack asked for, in seconds.
    void pass(double wall, uintptr_t world, double worldNow, float worldFrame,
              float setting, const Seen* in, Told* out, int n) {
        news_.clear();
        for (int i = 0; i < n; i++) pick_.observe(in[i].stamps);
        const int idx = pick_.index();
        if (idx != idx_) {
            if (idx_ >= 0)
                say("reading the stamp at %+d from now on (was %+d)", kOffsets[idx], kOffsets[idx_]);
            idx_ = idx;
        }

        // The frames are told from any stamp being written at the moment, by
        // anyone and for any pass, your own mesh's shadow included. Who is on
        // screen is told from the on-screen stamp alone.
        const double ceiling = (worldNow > 0.0 && clock_.world()) ? worldNow : 0.0;
        live_.begin(wall, clock_.have() ? clock_.expect(wall) : 0.0, ceiling);
        drawn_.begin(wall);
        for (int i = 0; i < n; i++) {
            const Sample& s = in[i].stamps;
            live_.advance(in[i].key, std::max(s.v[2], s.v[idx]));
            if (drawn_.advance(in[i].key, s.v[idx])) seen_[in[i].key].movedAt = wall;
        }
        const float live = live_.newest();

        // Stamps that keep being written past the world's time, with none
        // under it, say the time is not this world's any more.
        if (live_.over() > 0 && live <= 0.f) {
            if (++over_ >= 10) { clock_.dropWorld(); over_ = 0; }
        } else {
            over_ = 0;
        }

        clock_.feed(live, wall, world, worldNow, worldFrame);
        if (clock_.worldChanged())
            say(clock_.world() ? "the world's clock agrees with the stamps being written; counting frames by it"
                               : "the world's clock stopped agreeing with the stamps; counting frames by the "
                                 "wall clock");
        if (clock_.wentBack() > 0.0)
            say("the stamps being written read %.0f ms before the newest frame, again and again; taken as "
                "the newest (a new level, or a stamp that was not one)", clock_.wentBack() * 1000.0);
        const double stall = clock_.stalled();
        if (stall > 0.0)
            say("the game drew nothing for %.0f ms%s", stall * 1000.0,
                clock_.world() ? "; nobody's verdict moved for it" : "");

        usable_ = clock_.have();
        now_ = clock_.now();
        floor_ = clock_.floor((double)setting);
        const double top = clock_.ceiling();
        const double hold = clock_.hold((double)setting);
        shown_ = hidden_ = outOfView_ = 0;
        for (int i = 0; i < n; i++) {
            Told& o = out[i];
            One& one = seen_[in[i].key];
            one.listedAt = wall;
            const float st = in[i].stamps.v[idx];
            o.stamp = st;
            o.past = top > 0.0 && (double)st > top + kRound;
            // A stamp seen moving was written then, whatever it reads: the
            // frame that ends a stall carries the time from before it.
            o.current = st > 0.f && !o.past && ((double)st >= floor_ || wall - one.movedAt <= hold);
            bool raw = !usable_ || o.current;
            if (usable_ && raw && !in[i].inView) { raw = false; outOfView_++; }
            o.was = one.verdict.state();
            o.visible = one.verdict.update(raw, st);
            o.oneFrame = one.verdict.oneFrame();
            if (o.visible) shown_++; else hidden_++;
        }
        // Players long gone from the list are forgotten, a few at a time and
        // never all at once: a verdict forgotten starts again as seen.
        if (seen_.size() > 256)
            for (auto it = seen_.begin(); it != seen_.end();)
                it = wall - it->second.listedAt > 60.0 ? seen_.erase(it) : std::next(it);
    }

    bool   usable() const { return usable_; }
    double now() const { return now_; }
    // How far behind the newest frame a stamp can be and still count, seconds.
    double slack() const { return usable_ ? now_ - floor_ : 0.0; }
    float  frame() const { return clock_.frameNow(); }
    int    offset() const { return kOffsets[idx_ < 0 ? 2 : idx_]; }
    int    index() const { return idx_ < 0 ? 2 : idx_; }
    bool   decided() const { return pick_.decided(); }
    bool   worldClock() const { return clock_.world(); }
    double worldAhead() const { return clock_.worldAhead(); }
    double sinceLive() const { return clock_.sinceLive(); }
    int    shown() const { return shown_; }
    int    hidden() const { return hidden_; }
    int    outOfView() const { return outOfView_; }
    // What happened this pass that is worth a line in the log.
    const std::vector<std::string>& news() const { return news_; }

private:
    void say(const char* fmt, ...) {
        char b[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        news_.emplace_back(b);
    }

    FieldPick pick_;
    Clock     clock_;
    Liveness  live_;      // any stamp, for the frames
    Liveness  drawn_;     // the on-screen stamp, for who was drawn this pass
    struct One { Verdict verdict; double movedAt = -1e9, listedAt = 0.0; };
    std::unordered_map<uintptr_t, One> seen_;
    std::vector<std::string> news_;
    int    idx_ = -1;
    int    over_ = 0;
    bool   usable_ = false;
    double now_ = 0.0, floor_ = 0.0;
    int    shown_ = 0, hidden_ = 0, outOfView_ = 0;
};

}  // namespace vis
