#pragma once
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Mouse output for the aim assist and triggerbot. Injects through
// the kernel module when loaded, otherwise a uinput device.
//
// linux/uinput.h is kept in vmouse.cpp on purpose: it pulls in
// linux/input-event-codes.h, whose KEY_* macros collide with raylib's
// KeyboardKey enumerators. Nothing that includes raylib may include it.

// Mouse output - two backends, kernel preferred
class VMouse {
public:
    bool open();
    void close();
    ~VMouse();

    bool ready() const { return kmodFd_ >= 0 || fd_ >= 0; }

    // True when motion is going through the kernel module (real pointer, no
    // node) rather than the enumerable uinput device.
    bool usingKernel() const { return kmodFd_ >= 0; }

    // Relative move. Sub-pixel remainders are carried between calls: smoothing
    // often asks for well under one count per frame, and truncating that to 0
    // would stall the aim completely near the target.
    void moveRel(double dx, double dy);

    // Left mouse button, for the triggerbot. Kernel path clicks through the real
    // pointer; uinput path clicks the virtual device (which declared BTN_LEFT).
    void press(bool down);

    // The hand's own left button, for rapid fire worked by it. While `arm`
    // keeps being asked, the kernel module keeps that button's presses from
    // the system, and the answer is whether one is held: 1 or 0, or -1 when
    // the module cannot do it. It gives the button back by itself a moment
    // after the asking stops, and at once when asked with `arm` false.
    int hold(bool arm);

    // Why hold() cannot work, if it cannot.
    enum Hold { kHoldOk = 0, kHoldNoModule = 1, kHoldOldModule = 2 };
    Hold canHold() const {
        return kmodFd_ < 0 ? kHoldNoModule : holdOk_ ? kHoldOk : kHoldOldModule;
    }

    // A second pointer of the tool's own, clicked in place of the real one
    // while the hand's button is kept: a click cannot go through the mouse
    // whose button is physically down. Made only when asked for, because
    // unlike the kernel path it is a device anyone can list.
    bool openPuppet();
    bool puppetReady() const { return puppet_ >= 0; }
    void pressPuppet(bool down);

private:
    int    fd_     = -1;   // uinput fd (fallback path)
    int    kmodFd_ = -1;   // /dev/suite_kmod fd (kernel-injection path)
    int    puppet_ = -1;   // uinput fd of the second pointer
    bool   holdOk_ = false;
    double accX_ = 0.0, accY_ = 0.0;
};

inline VMouse g_vmouse;
