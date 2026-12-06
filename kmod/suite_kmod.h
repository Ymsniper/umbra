// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
/* suite_kmod.h - shared ioctl contract for the kernel-module memory backend.
 *
 * ONE header, compiled by BOTH the kernel module and the external. That is the
 * point: the struct layout and the ioctl number are computed from the same
 * source on both sides, so they cannot drift. Do not fork this into two copies.
 *
 * The struct is the wire contract exactly as specified: int + three u64. On
 * every Linux/LP64 target `int` is 32-bit and the u64s are 8-byte aligned, so
 * the layout is 4 + pad(4) + 8 + 8 + 8 = 32 bytes in kernel and userspace
 * alike, and _IOWR bakes that size into the command number.
 */
#ifndef SUITE_KMOD_H
#define SUITE_KMOD_H

#ifdef __KERNEL__
#  include <linux/types.h>
#  include <linux/ioctl.h>
#  define SUITE_U64 __u64
#else
#  include <stdint.h>
#  include <sys/ioctl.h>
#  define SUITE_U64 uint64_t
#endif

#define SUITE_DEVICE_PATH "/dev/suite_kmod"
#define SUITE_MAGIC       'S'

struct suite_read_req {
    int       target_pid;   /* PID to read FROM                              */
    SUITE_U64 address;       /* address in the target                         */
    SUITE_U64 size;          /* bytes to read                                 */
    SUITE_U64 out_ptr;       /* buffer in OUR process to receive the bytes    */
};

/* SUITE_READ_MEM: read `size` bytes from `target_pid` at `address` into the
 * caller's `out_ptr`. Returns the number of bytes actually read (>= 0), or a
 * negative errno. A short return means a page in the range was unreadable -
 * the same semantics access_process_vm() already gives. */
#define SUITE_READ_MEM    _IOWR(SUITE_MAGIC, 1, struct suite_read_req)

/* Upper bound on a single request, so a bad `size` cannot ask the kernel to
 * allocate unboundedly. The external's largest reads are the ~32 MB region
 * sweeps; 64 MB leaves headroom. Bigger reads must be chunked by the caller. */
#define SUITE_MAX_READ    (64u * 1024u * 1024u)

/* ── mouse injection ──────────────────────────────────────────────────────
 * The module binds to the real relative pointer(s) as an input handler and
 * reports motion THROUGH the device the user is actively using. So the events
 * are born in kernel space, carry the real mouse's identity, and create NO new
 * device node - unlike the uinput puppet, which is enumerable in
 * /proc/bus/input/devices. If no pointer is bound the ioctl returns -ENODEV and
 * the external falls back to uinput. */
struct suite_move_req {
    int dx;
    int dy;
};

/* SUITE_MOVE_MOUSE: report a relative (dx, dy) through the active pointer.
 * Returns 0, or -ENODEV if no pointer is bound. */
#define SUITE_MOVE_MOUSE    _IOW(SUITE_MAGIC, 2, struct suite_move_req)

/* SUITE_MOUSE_STATUS: writes 1 if a pointer is bound and injection is live,
 * else 0. Used by the external to decide whether to use this path or uinput. */
#define SUITE_MOUSE_STATUS  _IOR(SUITE_MAGIC, 3, int)

/* SUITE_CLICK: press (down=1) or release (down=0) the left mouse button through
 * the active pointer. Used by the triggerbot. Returns 0, or -ENODEV. */
struct suite_click_req { int down; };
#define SUITE_CLICK         _IOW(SUITE_MAGIC, 4, struct suite_click_req)

/* ── the hand's own left button ───────────────────────────────────────────
 * For rapid fire worked by the left button itself. The hand holds the button
 * down and the tool has to click it, and the two cannot share a device: the
 * kernel passes on a button event only when it changes the device's state, so
 * a click put through a mouse whose button is already down goes nowhere, and a
 * click from a second device is dropped by the compositor for as long as the
 * first device has the button down. So while asked to, the module keeps the
 * hand's left presses and releases from the rest of the system and says
 * instead whether the button is down, and the tool clicks from a pointer of
 * its own.
 *
 * SUITE_HOLD with arm=1 asks for that for the next SUITE_HOLD_MS, to be asked
 * again before it runs out; arm=0 ends it at once. Either way `down` comes back
 * 1 while the hand holds a press that was kept, else 0. It ends by itself when
 * the asking stops or the file is closed, so a tool that hangs or dies never
 * leaves the button dead. A press already down when the asking starts was
 * passed on as usual, and so is its release. An older module answers ENOTTY. */
struct suite_hold_req {
    int arm;    /* in:  1 keep the left button's presses, 0 stop             */
    int down;   /* out: 1 while the hand holds a press that was kept         */
};
#define SUITE_HOLD          _IOWR(SUITE_MAGIC, 5, struct suite_hold_req)
#define SUITE_HOLD_MS       300

/* What is done with one left-button event from the hand. `armed` says whether
 * the keeping is being asked for at this moment, `value` is 1 for a press and
 * 0 for a release, and the answer is 1 to keep the event from the system. It
 * has no kernel in it and lives here so that the very same lines can be run in
 * a test. */
struct suite_hold_state {
    int finger;   /* the button as the hand has it                           */
    int eaten;    /* its press was kept, so its release is to be kept too    */
};

static inline int suite_hold_step(struct suite_hold_state *s, int armed, int value)
{
    s->finger = value ? 1 : 0;
    if (value) {
        s->eaten = armed ? 1 : 0;
        return s->eaten;
    }
    if (s->eaten) {
        s->eaten = 0;
        return 1;
    }
    return 0;
}

/* The tool's own uinput pointer. The module does not bind to it: it is what
 * the tool clicks with while the hand's button is kept, and those clicks are
 * not the hand's. */
#define SUITE_PUPPET_VENDOR   0x1234
#define SUITE_PUPPET_PRODUCT  0x5679

#endif /* SUITE_KMOD_H */
