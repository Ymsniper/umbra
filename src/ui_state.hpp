#pragma once
// SPDX-License-Identifier: GPL-2.0
#include <chrono>
#include <cstdint>

struct Shortcut {
    bool held = true;
    bool pressed(bool focused, bool down) {
        const bool edge = focused && down && !held;
        held = !focused || down;
        return edge;
    }
};

class SettingsSave {
    using Clock = std::chrono::steady_clock;
    uint64_t seen;
    Clock::time_point due{};
    bool pending = false;
public:
    explicit SettingsSave(uint64_t initial) : seen(initial) {}

    template<class Save>
    bool update(uint64_t current, Clock::time_point now, Save save) {
        if (current != seen) {
            seen = current;
            pending = true;
            due = now + std::chrono::seconds(3);
        }
        if (!pending || now < due) return true;
        pending = !save();
        if (pending) due = now + std::chrono::seconds(3);
        return !pending;
    }
};
