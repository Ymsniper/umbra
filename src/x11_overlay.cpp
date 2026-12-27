// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Xlib host-window lookup and hotkey polling.
#include "x11_overlay.hpp"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>

#include <cstdio>
#include <vector>

namespace ovl {
namespace {

Display* g_dpy = nullptr;
::Window g_gameWindow = 0;

int ignoreError(Display* d, XErrorEvent* e) {
    char buf[128] = {0};
    XGetErrorText(d, e->error_code, buf, sizeof(buf));
    printf("[x11] (ignored) %s  request %d.%d\n",
           buf, e->request_code, e->minor_code);
    return 0;
}

// Breadth-first walk of the window tree, collecting mapped windows whose
// _NET_WM_PID matches. The game nests its drawable inside the top-level client,
// and the window manager wraps that again in a decoration frame. Aligning to
// the wrong one of those puts the whole ESP out by the titlebar height, so a
// window carrying WM_STATE -- the ICCCM mark of a real top-level client -- is
// always preferred over a plain child, and only then does area break the tie.
::Window findByPid(pid_t pid) {
    Atom pidAtom = XInternAtom(g_dpy, "_NET_WM_PID", True);
    if (!pidAtom) return 0;
    Atom wmStateAtom = XInternAtom(g_dpy, "WM_STATE", True);
    ::Window best = 0;
    unsigned bestArea = 0;
    int bestRank = -1;

    std::vector< ::Window> queue{ DefaultRootWindow(g_dpy) };
    for (size_t qi = 0; qi < queue.size() && qi < 4096; qi++) {
        ::Window w = queue[qi];
        ::Window root = 0, parent = 0, *kids = nullptr;
        unsigned nkids = 0;
        if (XQueryTree(g_dpy, w, &root, &parent, &kids, &nkids)) {
            for (unsigned i = 0; i < nkids; i++) queue.push_back(kids[i]);
            if (kids) XFree(kids);
        }
        Atom type = 0; int fmt = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(g_dpy, w, pidAtom, 0, 1, False, XA_CARDINAL,
                               &type, &fmt, &nitems, &after, &data) != Success)
            continue;
        if (!data) continue;
        pid_t wpid = (pid_t)(*(unsigned long*)data);
        XFree(data);
        if (pid > 0 && wpid != pid) continue;

        XWindowAttributes at{};
        if (!XGetWindowAttributes(g_dpy, w, &at)) continue;
        if (at.map_state != IsViewable) continue;
        if (at.c_class != InputOutput) continue;

        int rank = 0;
        if (wmStateAtom) {
            Atom st = 0; int sf = 0;
            unsigned long sn = 0, sa = 0;
            unsigned char* sd = nullptr;
            if (XGetWindowProperty(g_dpy, w, wmStateAtom, 0, 1, False,
                                   AnyPropertyType, &st, &sf, &sn, &sa, &sd)
                    == Success && sd) {
                rank = 1;                       // a managed top-level client
                XFree(sd);
            }
        }
        unsigned area = (unsigned)at.width * (unsigned)at.height;
        if (rank > bestRank || (rank == bestRank && area > bestArea)) {
            bestRank = rank; bestArea = area; best = w;
        }
    }
    return best;
}

KeySym keysymFor(int key) {
    switch (key) {
        case KeyInsert: return XK_Insert;
        case KeyEnd:    return XK_End;
        case KeyPageDown: return XK_Next;
        default:        return XK_Home;
    }
}

}  // namespace

bool init() {
    XInitThreads();
    XSetErrorHandler(ignoreError);
    g_dpy = XOpenDisplay(nullptr);
    if (!g_dpy) {
        printf("[x11] XOpenDisplay failed: no click-through, no positioning.\n"
               "[x11] Run with: DISPLAY=:0 ./TheFinals --pid <PID>\n");
        return false;
    }
    return true;
}

void shutdown() {
    if (!g_dpy) return;
    XFlush(g_dpy);
    XCloseDisplay(g_dpy);
    g_dpy = nullptr;
    g_gameWindow = 0;
}

bool gameRect(pid_t gamePid, int& x, int& y, int& w, int& h, uint32_t& sibling, uint32_t& client) {
    if (!g_dpy) return false;
    ::Window gw = g_gameWindow;
    XWindowAttributes at{};
    if (!gw || !XGetWindowAttributes(g_dpy, gw, &at) || at.map_state != IsViewable) {
        gw = g_gameWindow = findByPid(gamePid);
        if (gw && !XGetWindowAttributes(g_dpy, gw, &at)) return false;
    }
    static ::Window announced = 0;
    static bool warned = false;
    if (!gw) {
        if (!warned) {
            printf("[x11] no mapped window has _NET_WM_PID %d yet\n", (int)gamePid);
            warned = true;
        }
        return false;
    }
    if (gw != announced) {
        printf("[x11] game window is 0x%lx\n", gw);
        announced = gw;
        warned = false;
    }
    // XWindowAttributes x/y are parent-relative; the overlay needs screen space.
    ::Window child = 0;
    if (!XTranslateCoordinates(g_dpy, gw, DefaultRootWindow(g_dpy),
                               0, 0, &x, &y, &child))
        return false;
    w = at.width;
    h = at.height;
    // Stacking is relative to the root-level frame, even with a reparenting WM.
    ::Window frame = gw;
    for (;;) {
        ::Window root, parent, *children = nullptr;
        unsigned count;
        if (!XQueryTree(g_dpy, frame, &root, &parent, &children, &count)) return false;
        if (children) XFree(children);
        if (parent == root) break;
        if (!parent) return false;
        frame = parent;
    }
    sibling = static_cast<uint32_t>(frame);
    client = static_cast<uint32_t>(gw);
    return w > 16 && h > 16;
}

bool lmbDown() {
    if (!g_dpy) return false;
    ::Window r, c; int rx, ry, wx, wy; unsigned mask = 0;
    if (!XQueryPointer(g_dpy, DefaultRootWindow(g_dpy),
                       &r, &c, &rx, &ry, &wx, &wy, &mask)) return false;
    return (mask & Button1Mask) != 0;
}

bool rmbDown() {
    if (!g_dpy) return false;
    ::Window r, c; int rx, ry, wx, wy; unsigned mask = 0;
    if (!XQueryPointer(g_dpy, DefaultRootWindow(g_dpy),
                       &r, &c, &rx, &ry, &wx, &wy, &mask)) return false;
    return (mask & Button3Mask) != 0;      // Button2 is middle, not right
}

bool mmbDown() {
    if (!g_dpy) return false;
    ::Window r, c; int rx, ry, wx, wy; unsigned mask = 0;
    if (!XQueryPointer(g_dpy, DefaultRootWindow(g_dpy),
                       &r, &c, &rx, &ry, &wx, &wy, &mask)) return false;
    return (mask & Button2Mask) != 0;
}

bool keyDown(int key) {
    if (!g_dpy) return false;
    char keys[32];
    XQueryKeymap(g_dpy, keys);
    KeyCode kc = XKeysymToKeycode(g_dpy, keysymFor(key));
    if (!kc) return false;
    return (keys[kc / 8] & (1 << (kc % 8))) != 0;
}

}  // namespace ovl
