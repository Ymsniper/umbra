#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Rapid fire: clicks for you while a button is held, for a gun that fires once
// a click. Semi-automatic, or worked by hand between shots, it is the same to
// the mouse.
//
// A CLICK THE GAME CANNOT MISS
//
// The game does not watch the button move. Once a frame it is handed whatever
// presses and releases arrived since the frame before, and works out from
// those whether the button is down (UPlayerInput::ProcessNonAxesKeys). A press
// counts as a new one only if the button was not down the frame before, and
// "down" there takes in any press that arrived during that frame, however
// short (UEnhancedPlayerInput::EvaluateInputDelegates). Two things follow:
//
//   - a release and the next press arriving inside one frame read as a button
//     that was never let go, and that shot is lost;
//   - a press and its release inside one frame leave the button reading up at
//     the end of it, so whatever asks "is it held" never sees it down.
//
// Neither can happen when each half of a click, the time down and the time up,
// outlasts a frame of the game: a frame's end then always falls inside each.
// That, and not a number that felt right, is what limits how fast this clicks:
// at 60 frames a second it comes to about 19 clicks a second. The frame time
// is the game's own, as the visibility reader measures it.
//
// The clicking runs on a thread of its own, since the overlay's draw loop
// turns 60 times a second and would round every half to a multiple of 16.7 ms.
// Nothing here touches the mouse: Repeat only says where the button should be
// and when to look again, so it can be run against a made-up game.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

namespace fire {

inline constexpr double kFrameDefault = 1.0 / 60.0;   // s, until the game's is known
inline constexpr double kFrameMin = 0.004;            // s, 250 frames a second
inline constexpr double kFrameMax = 0.045;            // s, a longer one is a stall, not a frame rate
inline constexpr double kFall     = 0.020;            // s a second: how fast a long frame is forgotten
inline constexpr int    kKeep     = 64;               // readings the usual frame is the middle of,
inline constexpr double kEvery    = 0.0625;           // s apart: four seconds of them
inline constexpr int    kSettled  = 16;               // readings before the usual frame is believed
inline constexpr double kOver     = 1.25;             // a half lasts this many frames,
inline constexpr double kLag      = 0.004;            // s, and this much for the road to the game
inline constexpr double kDownUsual = 0.050;           // s, as long as a quick finger stays down
inline constexpr double kRateMin  = 1.0;              // clicks a second
inline constexpr double kRateMax  = 30.0;
inline constexpr double kDelayMax = 1.0;              // s, the most a click is moved either way
inline constexpr double kRetry    = 0.001;            // s, before asking for a taken button again
inline constexpr double kBounce   = 0.025;            // s after its button changes that a change back is not believed

// Seconds on a clock that only goes forward, from the first call.
inline double seconds() {
    using clock = std::chrono::steady_clock;
    static const clock::time_point t0 = clock::now();
    return std::chrono::duration<double>(clock::now() - t0).count();
}

// The frame to size a click for: the longest of late, and never less than the
// usual one.
//
// The click that straddles one slow frame is the one that gets lost, so a long
// frame counts at once and is let go of over a second or so. The usual frame
// is the middle of the last four seconds' readings, and is there for the other
// mistake: a reading far too short, which the reader gives for a moment now
// and then, would shrink the halves under a real frame if it were taken at its
// word. Until a second of readings is in, 60 frames a second is the least
// assumed.
//
// A stall is not a frame rate. The click it swallows is gone whatever the
// halves were, and sizing them for it would only slow the fire after every
// hitch.
class Frames {
public:
    void feed(double now, double frameSec) {
        if (frameSec <= 0.0 || frameSec > kFrameMax) return;
        const double f = std::max(frameSec, kFrameMin);
        peak_ = have_ ? std::max(f, peak_ - std::max(now - at_, 0.0) * kFall) : f;
        have_ = true;
        at_ = now;
        if (now - keptAt_ < kEvery) return;
        keptAt_ = now;
        ring_[head_] = f;
        head_ = (head_ + 1) % kKeep;
        if (n_ < kKeep) n_++;
        double v[kKeep];
        std::copy(ring_, ring_ + n_, v);
        std::nth_element(v, v + n_ / 2, v + n_);
        usual_ = v[n_ / 2];
    }
    double get() const {
        if (!have_) return kFrameDefault;
        const double f = std::max(peak_, usual_);
        return n_ < kSettled ? std::max(f, kFrameDefault) : f;
    }

private:
    bool   have_ = false;
    double peak_ = 0.0, usual_ = 0.0, at_ = 0.0, keptAt_ = -1e9;
    double ring_[kKeep] = {};
    int    head_ = 0, n_ = 0;
};

struct In {
    bool   on       = false;   // switched on, its button held, nothing in the way
    bool   busy     = false;   // the left button is down for someone else
    double rate     = 10.0;    // clicks a second asked for
    double startSec = 0.0;     // held this long before the first click
    double delayA   = 0.0;     // each click comes this much off the rate, picked at
    double delayB   = 0.0;     // random between the two: negative is earlier
    double frameSec = 0.0;     // the game's frame time, 0 when it is not known
    double lastUp   = -1e9;    // when the left button was last let go, by anyone
};

// The time from one click to the next: at its least, at its most, and on the
// whole. For a rate asked for, a random delay between `a` and `b` in either
// order, and the shortest gap the game's frames allow, which a click moved
// earlier is never let under.
struct Gaps { double least = 0.0, most = 0.0, mean = 0.0; };

inline Gaps gaps(double rate, double a, double b, double floorSec) {
    const double base = 1.0 / std::clamp(rate, kRateMin, kRateMax);
    const double lo = base + std::clamp(std::min(a, b), -kDelayMax, kDelayMax);
    const double hi = base + std::clamp(std::max(a, b), -kDelayMax, kDelayMax);
    Gaps g;
    g.least = std::max(lo, floorSec);
    g.most  = std::max(hi, floorSec);
    if (lo >= floorSec)                         g.mean = 0.5 * (lo + hi);
    else if (hi <= floorSec || hi - lo < 1e-9)  g.mean = floorSec;
    else g.mean = ((floorSec - lo) * floorSec + (hi - floorSec) * 0.5 * (floorSec + hi)) / (hi - lo);
    return g;
}

struct Out {
    bool   down = false;       // where the button should be now
    double wake = 0.0;         // when that can next change
};

class Repeat {
public:
    Out step(double now, const In& in) {
        frames_.feed(now, in.frameSec);
        const double m = half();
        if (!in.on) {
            heldAt_ = -1.0;
            nextAt_ = 0.0;
            firing_ = false;
            if (down_) {
                // A click that has begun is seen through its first half. Cut
                // off at once it could end inside the frame it began in, and
                // the shot it was for might not be taken.
                const double until = std::min(downUntil_, pressedAt_ + m);
                if (now < until) return { true, until };
                down_ = false;
                upAt_ = now;
            }
            return { false, now + 1.0 };
        }
        if (heldAt_ < 0.0) heldAt_ = now;
        if (down_) {
            if (now < downUntil_) return { true, downUntil_ };
            down_ = false;
            upAt_ = now;
        }
        if (in.busy) return { false, now + kRetry };
        const double at = std::max({ heldAt_ + std::max(in.startSec, 0.0),
                                     std::max(upAt_, in.lastUp) + m, nextAt_ });
        if (now < at) return { false, at };

        // The next click by the rate, moved by the random delay. One moved
        // earlier is never let under a frame for each half. The time down is
        // moved half as far by a pick of its own, so that no two clicks last
        // the same either.
        const double base = 1.0 / std::clamp(in.rate, kRateMin, kRateMax);
        const double lo = std::clamp(std::min(in.delayA, in.delayB), -kDelayMax, kDelayMax);
        const double hi = std::clamp(std::max(in.delayA, in.delayB), -kDelayMax, kDelayMax);
        const double period = std::max(base + lo + (hi - lo) * unit(), 2.0 * m);
        const double down = std::clamp(std::min(0.5 * base, kDownUsual) + 0.5 * (lo + (hi - lo) * unit()),
                                       m, std::max(m, period - m));
        down_ = true;
        firing_ = true;
        pressedAt_ = now;
        downUntil_ = now + down;
        nextAt_ = now + period;
        return { true, downUntil_ };
    }

    // The press step() just asked for could not be made: the button was taken
    // in between. Nothing went down, so there is nothing to wait out after it.
    void refused(double now) {
        down_ = false;
        nextAt_ = now + kRetry;
    }

    // From the first click of a hold until its button is let go. To anything
    // that asks whether the fire button is held, this is one long press, as
    // it would be from the finger; the clicks inside it are not the question.
    bool firing() const { return firing_; }

    // What each half of a click is held to, the rate that leaves, and the
    // rate a setting comes to on the whole.
    double half() const { return kOver * frames_.get() + kLag; }
    double rateCap() const { return 0.5 / half(); }
    double rateFor(double asked, double delayA, double delayB) const {
        return 1.0 / gaps(asked, delayA, delayB, 2.0 * half()).mean;
    }

    // When the next click is meant for, as decided at the last one.
    double planned() const { return nextAt_; }

    void seed(uint32_t s) { rng_ = s ? s : 1u; }

private:
    // 0 to 1, evenly. Xorshift: any even pick will do, and it has to be the
    // same on every machine for the checks.
    double unit() {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        return (double)(rng_ & 0xFFFFFF) / (double)0xFFFFFF;
    }

    Frames   frames_;
    bool     down_ = false, firing_ = false;
    double   heldAt_ = -1.0;        // when its button went down, -1 while it is up
    double   pressedAt_ = 0.0, downUntil_ = 0.0;
    double   upAt_ = -1e9;          // when this last let the left button go
    double   nextAt_ = 0.0;         // the next press, by the rate
    uint32_t rng_ = 0x9E3779B9u;
};

// The aim, let go between rapid fire's shots.
//
// A gun kicks at the shot, and an aim that goes on pulling through the kick is
// fighting what the hand is meant to be riding, which is the reason quick
// scope lets go at the shot too. So at each shot the aim is let go, and taken
// up again a set time before the next one, which rapid fire knows the moment
// it clicks. Each end is moved by a pick of its own between two numbers, so
// that neither falls on the same beat every time.
//
// Letting go may be set for before the shot rather than after it. That moment
// is then fixed at the shot before, the only time the coming one is known.
struct RestIn {
    bool   on    = false;
    double offA  = 0.0, offB = 0.0;    // s after the shot that the aim is let go, picked between
                                       //   the two; negative is before the shot
    double lead  = 0.0;                // s before the next shot that it is taken up again,
    double leadA = 0.0, leadB = 0.0;   //   moved by a pick between these two: negative is earlier
};

class Rest {
public:
    // A shot has just gone, and the next is meant for `next`.
    void shot(double now, double next, const RestIn& in) {
        if (!in.on) { clear(); return; }
        // A first shot had none before it at which to be let go ahead of time.
        const double off = planned_ ? off_ : std::max(pick(in.offA, in.offB), 0.0);
        restAt_ = off < 0.0 ? std::min(preAt_, now) : now + off;
        backAt_ = next - std::clamp(in.lead, 0.0, kDelayMax) + pick(in.leadA, in.leadB);
        off_ = pick(in.offA, in.offB);
        planned_ = true;
        preAt_ = off_ < 0.0 ? next + off_ : kNever;
    }

    // The button was let go: no shot is coming to let go ahead of. The rest
    // after the last shot runs its course like any other.
    void stop() { preAt_ = kNever; planned_ = false; }

    void clear() { restAt_ = backAt_ = -1e9; stop(); }

    bool resting(double now) const {
        return (now >= restAt_ && now < backAt_) || now >= preAt_;
    }

    // When that answer next changes, for whoever is waiting on it.
    double edge(double now) const {
        double e = now + 1.0;
        for (double t : { restAt_, backAt_, preAt_ })
            if (t > now && t < e) e = t;
        return e;
    }

    void seed(uint32_t s) { rng_ = s ? s : 1u; }

private:
    static constexpr double kNever = 1e18;

    double pick(double a, double b) {
        rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
        const double u = (double)(rng_ & 0xFFFFFF) / (double)0xFFFFFF;
        const double lo = std::clamp(std::min(a, b), -kDelayMax, kDelayMax);
        const double hi = std::clamp(std::max(a, b), -kDelayMax, kDelayMax);
        return lo + (hi - lo) * u;
    }

    double   restAt_ = -1e9, backAt_ = -1e9;   // the rest after the last shot
    double   preAt_ = kNever;                  // the letting go ahead of the next, if it is to be ahead
    double   off_ = 0.0;                       // the next shot's letting go, off the shot
    bool     planned_ = false;
    uint32_t rng_ = 0x85EBCA6Bu;
};

// The one left button, clicked by the triggerbot and by rapid fire from two
// threads. Whoever took it down is the only one who can let it go, so neither
// cuts the other's click short, and no release goes out with no press behind
// it.
class Button {
public:
    enum Who { kNobody = 0, kTrigger, kRapid };
    using Sink = void (*)(bool down);

    void bind(Sink sink) {
        std::lock_guard<std::mutex> lk(m_);
        sink_ = sink;
    }

    bool down(Who who) {
        std::lock_guard<std::mutex> lk(m_);
        if (holder_ == who) return true;
        if (holder_ != kNobody || !sink_) return false;
        holder_ = who;
        sink_(true);
        return true;
    }

    void up(Who who, double now) {
        std::lock_guard<std::mutex> lk(m_);
        if (holder_ != who) return;
        holder_ = kNobody;
        upAt_ = now;
        if (sink_) sink_(false);
    }

    Who holder() const {
        std::lock_guard<std::mutex> lk(m_);
        return holder_;
    }

    double upAt() const {
        std::lock_guard<std::mutex> lk(m_);
        return upAt_;
    }

private:
    mutable std::mutex m_;
    Sink   sink_ = nullptr;
    Who    holder_ = kNobody;
    double upAt_ = -1e9;
};

inline Button g_button;

// What the clicking thread is told by the loop that holds the settings.
struct Orders {
    bool   enabled  = false;   // switched on, and there is a mouse to click
    bool   clear    = true;    // the menu is not up under the pointer
    int    button   = 0;       // which button works it, as the settings number them
    double rate     = 10.0;
    double startSec = 0.0;
    double delayA   = 0.0;
    double delayB   = 0.0;
    double frameSec = 0.0;
    RestIn rest;               // the aim's rest between shots
    bool   mainOnly = true;    // only while the main weapon is out, if the hand can be read
};

class Desk {
public:
    void set(const Orders& o) { std::lock_guard<std::mutex> lk(m_); o_ = o; }
    Orders get() const        { std::lock_guard<std::mutex> lk(m_); return o_; }
private:
    mutable std::mutex m_;
    Orders o_;
};

inline Desk g_orders;

// What is in the hand, for rapid fire and the aim kept to the main weapon: a
// gadget clicked at rapid fire's rate would be every charge of it gone at
// once, and one being thrown or placed goes where the hand points it, not
// where the aim pulls.
//
// The inventory says which slot is equipped, which one a switch is going to,
// and whether a switch is under way, and a switch shows on the very read it
// begins, before either slot changes. So both stop the moment a switch away
// begins, and on the way back they wait until the weapon is all the way out.
// The switch can read as over a frame or two before the slot equipped names
// the new item, while the slot it went to already does; so both slots have to
// name the main weapon. Which slot is the main weapon's is the game's own
// word: once a gadget is spent the game puts it away by itself, and it always
// switches back to that slot.
enum Hand : int {
    kHandAny = 0,    // not kept to the main weapon, or offsets.cfg cannot say: anything goes
    kHandMain,       // the main weapon, out
    kHandOther,      // anything else, or a switch under way
    kHandUnread,     // no character of ours to look at, or the reads failed
};

// From the inventory's words: the slot equipped, the slot switched to, the
// switch under way, and the main weapon's slot.
inline Hand handOf(bool read, uint32_t slot, uint32_t target, uint32_t state, uint64_t mainSlot) {
    if (!read) return kHandUnread;
    return state == 0 && slot == mainSlot && target == mainSlot ? kHandMain : kHandOther;
}

inline bool lets(Hand h) { return h == kHandAny || h == kHandMain; }

// What the hand held at the thread's last look, for the menu.
inline std::atomic<int> g_hand{ kHandAny };

// What the thread says back: whether it has its button, whether it has begun
// to click, and the rate in use.
inline std::atomic<bool>  g_rapidOn{ false };
inline std::atomic<bool>  g_rapidFiring{ false };
inline std::atomic<float> g_rapidHz{ 0.f };
inline std::atomic<float> g_rapidCapHz{ 0.f };

// The aim is to hold off pulling: it is between two of rapid fire's shots.
inline std::atomic<bool>  g_aimRest{ false };

// For rapid fire worked by the left button itself. The hand's own press is
// then kept from the system by the kernel module, and while it is, a click
// has to go out through the tool's second pointer: g_leftKept says so to
// whoever does the clicking. g_rapidLeft says why the left button cannot be
// used, when it cannot: 0 it can, 1 no kernel module, 2 one too old to keep a
// button, 3 no second pointer to click with.
inline std::atomic<bool> g_leftKept{ false };
inline std::atomic<int>  g_rapidLeft{ 0 };

// The button that works rapid fire, steadied.
//
// A switch does not change over cleanly: on its way down or up the contact can
// make and break again inside a few milliseconds. The system hides that from
// everything that reads the mouse through it (libinput holds back a change
// that comes within 25 ms of the one before). The left button is read below
// the system, as the kernel has it, and there a bounce on the way up is a
// press of its own: a tap, to the clicker, and one more shot after the button
// was let go.
//
// So a change is taken at once, as the first click and the last both need,
// and for kBounce after it a change back is believed only once it has lasted
// to the end of that time. It costs nothing unless the button changes twice
// inside 25 ms, which a finger does not do.
class Steady {
public:
    bool step(double now, bool raw) {
        if (raw == is_) {
            if (odd_) { odd_ = false; bounces_++; }
        } else if (now - at_ >= kBounce) {
            is_ = raw;
            at_ = now;
            odd_ = false;
        } else {
            odd_ = true;
        }
        return is_;
    }

    // Changes that had gone back by the time they would have been believed.
    int bounces() const { return bounces_; }

private:
    bool   is_ = false, odd_ = false;
    double at_ = -1e9;
    int    bounces_ = 0;
};

// One hold of the button as it went, for the record. A shot that seems to come
// after the button was let go is either a click that began before it, and then
// how long before is the whole question, or it is not one of these clicks at
// all.
struct Told {
    static constexpr int kMost = 16;
    double held    = 0.0;        // s from the button going down to its being let go
    int    clicks  = 0;
    double at[kMost]   = {};     // when the last kMost began, s after the button went down,
    double down[kMost] = {};     //   and how long each stayed down
    int    bounces = 0;          // changes of the button that were not believed
    double slowest = 0.0;        // s, the longest the button went unlooked at
    double half    = 0.0;        // s each half of a click was held to
    Orders ord;                  // the settings it ran under

    int kept() const { return std::min(clicks, kMost); }

    void pressed(double t) {
        if (clicks >= kMost) {
            std::copy(at + 1, at + kMost, at);
            std::copy(down + 1, down + kMost, down);
        }
        const int i = std::min(clicks, kMost - 1);
        at[i] = t;
        down[i] = -1.0;
        clicks++;
    }

    void released(double t) {
        if (clicks > 0) down[kept() - 1] = t - at[kept() - 1];
    }
};

// The clicking thread's loop. It runs on a clock of its own because the draw
// loop will not do, and reads its button itself, every few milliseconds, so
// the first click and the last are not a draw frame late; the settings it is
// handed through g_orders. `held` reads the button it is worked by, given the
// one the settings name. It is asked every turn, with `wanted` false while
// rapid fire is off, the menu is up or, kept to the main weapon, the hand
// holds anything else, so that a button it has taken hold of can be given
// back. `hand` says what the hand holds, looked at every turn it is kept to
// the main weapon, so that a switch away stops the clicks on the turn it
// begins. `alive` says when to stop, and `told` is handed each hold once it
// is over.
template <class Held, class Alive, class Tell, class InHand>
inline void run(Held&& held, Alive&& alive, Tell&& told, InHand&& hand) {
    const double kPoll = 0.004;          // s between looks at the button
    Repeat rep;
    Rest rest;
    Steady steady;
    const uint32_t seed = (uint32_t)std::chrono::steady_clock::now().time_since_epoch().count();
    rep.seed(seed);
    rest.seed(seed * 2654435761u + 1u);
    bool mine = false;
    Told note;
    bool noting = false, was = false;
    double began = 0.0, letGo = 0.0, looked = 0.0;
    int bounced = 0;
    while (alive()) {
        const Orders ord = g_orders.get();
        const Hand h = ord.mainOnly ? hand() : kHandAny;
        g_hand.store(h, std::memory_order_relaxed);
        const bool wanted = ord.enabled && ord.clear && lets(h);
        const bool raw = held(ord.button, wanted);
        const double now = seconds();
        const bool on = steady.step(now, raw) && wanted;

        auto tell = [&] {
            note.bounces = steady.bounces() - bounced;
            note.half = rep.half();
            note.ord = ord;
            told(note);
            noting = false;
        };
        if (on && !was) {
            if (noting) tell();
            note = Told{};
            noting = true;
            began = now;
            bounced = steady.bounces();
        } else if (on) {
            note.slowest = std::max(note.slowest, now - looked);
        } else if (was) {
            letGo = now;
            note.held = now - began;
        }
        looked = now;
        was = on;

        In in;
        in.on       = on;
        in.busy     = g_button.holder() == Button::kTrigger;
        in.rate     = ord.rate;
        in.startSec = ord.startSec;
        in.delayA   = ord.delayA;
        in.delayB   = ord.delayB;
        in.frameSec = ord.frameSec;
        in.lastUp   = g_button.upAt();
        Out o = rep.step(now, in);
        if (o.down && !mine) {
            if (g_button.down(Button::kRapid)) {
                mine = true;
                rest.shot(now, rep.planned(), ord.rest);
                if (noting) note.pressed(now - began);
            } else {
                rep.refused(now);
                o = { false, now + kRetry };
            }
        } else if (!o.down && mine) {
            g_button.up(Button::kRapid, now);
            mine = false;
            if (noting) note.released(now - began);
        }
        // Held back for as long as a bounce can follow the letting go, so that
        // one is counted with the hold it came after.
        if (noting && !on && !mine && now - letGo >= kBounce) tell();
        if (!on) rest.stop();
        if (!ord.rest.on) rest.clear();
        const bool resting = rest.resting(now);
        g_aimRest.store(resting, std::memory_order_relaxed);
        g_rapidOn.store(on, std::memory_order_relaxed);
        g_rapidFiring.store(rep.firing(), std::memory_order_relaxed);
        g_rapidHz.store((float)rep.rateFor(ord.rate, ord.delayA, ord.delayB), std::memory_order_relaxed);
        g_rapidCapHz.store((float)rep.rateCap(), std::memory_order_relaxed);

        // Switched off there is nothing to be quick about, but a click still
        // down, or an aim still held off, is never left waiting on the long
        // sleep.
        const double wake = (ord.enabled || mine || resting)
                          ? std::min({ o.wake, rest.edge(now), now + kPoll }) : now + 0.05;
        std::this_thread::sleep_for(
            std::chrono::duration<double>(std::max(wake - seconds(), 0.0002)));
    }
    if (mine) g_button.up(Button::kRapid, seconds());
    g_rapidOn.store(false, std::memory_order_relaxed);
    g_rapidFiring.store(false, std::memory_order_relaxed);
    g_aimRest.store(false, std::memory_order_relaxed);
}

// With nothing to say what the hand holds, it clicks for anything.
template <class Held, class Alive, class Tell>
inline void run(Held&& held, Alive&& alive, Tell&& told) {
    run(held, alive, told, [] { return kHandAny; });
}

}  // namespace fire
