// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// uinput and kernel-module mouse backends. See vmouse.hpp for why the
// linux/uinput.h include lives here and not in the header.
#include "vmouse.hpp"

#include <cstdio>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/uinput.h>
#include "../kmod/suite_kmod.h"   // optional kernel mouse-injection backend

static void emitTo(int fd, unsigned short type, unsigned short code, int value) {
    struct input_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type; ev.code = code; ev.value = value;
    if (::write(fd, &ev, sizeof ev) < 0) { /* non-blocking; drop */ }
}

// A uinput pointer with relative motion and a left button. Returns its file,
// or -1 having said why.
static int makePointer() {
    int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) fd = ::open("/dev/input/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("[vmouse] cannot open /dev/uinput (%s)\n", strerror(errno));
        printf("[vmouse]   try: sudo modprobe uinput\n");
        printf("[vmouse]   and be in the 'uinput' or 'input' group\n");
        return -1;
    }
    auto fail = [&](const char* what) {
        printf("[vmouse] ioctl %s failed: %s\n", what, strerror(errno));
        ::close(fd);
        return -1;
    };

    if (ioctl(fd, UI_SET_EVBIT,  EV_REL) < 0) return fail("EV_REL");
    if (ioctl(fd, UI_SET_EVBIT,  EV_SYN) < 0) return fail("EV_SYN");
    if (ioctl(fd, UI_SET_RELBIT, REL_X)  < 0) return fail("REL_X");
    if (ioctl(fd, UI_SET_RELBIT, REL_Y)  < 0) return fail("REL_Y");

    // libinput needs a button capability to classify this as a mouse, or
    // REL_X/REL_Y are ignored entirely. Declared but never emitted by the
    // aim path - only the clicks use it.
    if (ioctl(fd, UI_SET_EVBIT,  EV_KEY)   < 0) return fail("EV_KEY");
    if (ioctl(fd, UI_SET_KEYBIT, BTN_LEFT) < 0) return fail("BTN_LEFT");

    // The kernel module knows the tool's pointers by these numbers and leaves
    // them alone: see SUITE_PUPPET_VENDOR.
    struct uinput_user_dev dev;
    memset(&dev, 0, sizeof dev);
    snprintf(dev.name, UINPUT_MAX_NAME_SIZE, "virtual pointer");
    dev.id.bustype = BUS_USB;
    dev.id.vendor  = SUITE_PUPPET_VENDOR;
    dev.id.product = SUITE_PUPPET_PRODUCT;
    dev.id.version = 1;
    if (::write(fd, &dev, sizeof dev) < 0) return fail("write(uinput_user_dev)");
    if (ioctl(fd, UI_DEV_CREATE, 0) < 0)   return fail("UI_DEV_CREATE");

    usleep(100000);          // let udev settle before the first event
    return fd;
}

bool VMouse::open() {
    if (kmodFd_ >= 0 || fd_ >= 0) return true;

    // Prefer the kernel module: it reports motion THROUGH the real pointer
    // from kernel space, so there is no new /dev/input node and the events
    // carry the real mouse's identity. Only used if a pointer is actually
    // bound (SUITE_MOUSE_STATUS == 1); otherwise fall back to uinput.
    int kf = ::open(SUITE_DEVICE_PATH, O_RDWR);
    if (kf >= 0) {
        int ready = 0;
        if (::ioctl(kf, SUITE_MOUSE_STATUS, &ready) == 0 && ready == 1) {
            kmodFd_ = kf;
            printf("[vmouse] kernel injection into the real pointer "
                   "(no device node, no uinput)\n");
            // A module from before SUITE_HOLD answers ENOTTY, and then the
            // left button cannot work rapid fire.
            struct suite_hold_req h;
            h.arm = 0; h.down = 0;
            holdOk_ = ::ioctl(kf, SUITE_HOLD, &h) == 0;
            return true;
        }
        ::close(kf);   // module present but no pointer bound - use uinput
        printf("[vmouse] kernel module has no bound pointer -- using uinput\n");
    }

    fd_ = makePointer();
    if (fd_ < 0) return false;
    printf("[vmouse] virtual pointer created\n");
    return true;
}

bool VMouse::openPuppet() {
    if (puppet_ >= 0) return true;
    puppet_ = makePointer();
    if (puppet_ >= 0)
        printf("[vmouse] second pointer created, for the clicks made while "
               "the left button is held\n");
    return puppet_ >= 0;
}

int VMouse::hold(bool arm) {
    if (kmodFd_ < 0 || !holdOk_) return -1;
    struct suite_hold_req h;
    h.arm = arm ? 1 : 0; h.down = 0;
    if (::ioctl(kmodFd_, SUITE_HOLD, &h) != 0) return -1;
    return h.down ? 1 : 0;
}

void VMouse::close() {
    if (kmodFd_ >= 0) { ::close(kmodFd_); kmodFd_ = -1; }
    if (puppet_ >= 0) { ioctl(puppet_, UI_DEV_DESTROY); ::close(puppet_); puppet_ = -1; }
    if (fd_ < 0) return;
    ioctl(fd_, UI_DEV_DESTROY);
    ::close(fd_);
    fd_ = -1;
}

VMouse::~VMouse() { close(); }

void VMouse::moveRel(double dx, double dy) {
    if (kmodFd_ < 0 && fd_ < 0) return;
    accX_ += dx; accY_ += dy;
    int ix = (int)accX_, iy = (int)accY_;
    accX_ -= ix; accY_ -= iy;
    if (!ix && !iy) return;

    if (kmodFd_ >= 0) {
        // one syscall, injected through the real pointer in kernel space
        struct suite_move_req req;
        req.dx = ix;
        req.dy = iy;
        ::ioctl(kmodFd_, SUITE_MOVE_MOUSE, &req);
        return;
    }
    if (ix) emitTo(fd_, EV_REL, REL_X, ix);
    if (iy) emitTo(fd_, EV_REL, REL_Y, iy);
    emitTo(fd_, EV_SYN, SYN_REPORT, 0);
}

void VMouse::press(bool down) {
    if (kmodFd_ >= 0) {
        struct suite_click_req req; req.down = down ? 1 : 0;
        ::ioctl(kmodFd_, SUITE_CLICK, &req);
        return;
    }
    if (fd_ < 0) return;
    emitTo(fd_, EV_KEY, BTN_LEFT, down ? 1 : 0);
    emitTo(fd_, EV_SYN, SYN_REPORT, 0);
}

void VMouse::pressPuppet(bool down) {
    if (puppet_ < 0) return;
    emitTo(puppet_, EV_KEY, BTN_LEFT, down ? 1 : 0);
    emitTo(puppet_, EV_SYN, SYN_REPORT, 0);
}
