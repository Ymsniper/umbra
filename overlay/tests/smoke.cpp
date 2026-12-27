// SPDX-License-Identifier: GPL-2.0
#include "hud.hpp"
#include "shared.hpp"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/shape.h>
#undef Status
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

void drawSettingsPanel(const Status&);
void drawSonar(const SonarFrame&);
#include <cassert>
#include <cstdio>

static Window overlay(Display* display) {
    Window root, parent, *kids = nullptr, found = 0;
    unsigned count;
    assert(XQueryTree(display, DefaultRootWindow(display), &root, &parent, &kids, &count));
    for (unsigned i = 0; i < count; ++i) {
        XWindowAttributes attr{};
        if (XGetWindowAttributes(display, kids[i], &attr) && attr.map_state == IsViewable &&
            attr.depth == 32) {
            assert(!found);
            assert(bool(attr.override_redirect) == (getenv("HYPRLAND_INSTANCE_SIGNATURE") == nullptr));
            found = kids[i];
        }
    }
    if (kids)
        XFree(kids);
    return found;
}

static void checkWindow(Display* display, bool menu) {
    const Window win = overlay(display);
    assert(win);
    Window owner;
    assert(XGetTransientForHint(display, win, &owner));
    assert(owner != None && owner != win);
    XClassHint hint{};
    assert(XGetClassHint(display, win, &hint));
    assert(!strcmp(hint.res_class, "umbra"));
    XFree(hint.res_class);
    XFree(hint.res_name);
    char* title = nullptr;
    assert(XFetchName(display, win, &title));
    assert(std::string(title) == "umbra_overlay_" + std::to_string(getpid()));
    XFree(title);
    XWMHints* hints = XGetWMHints(display, win);
    assert(hints && (hints->flags & InputHint) && bool(hints->input) == menu);
    XFree(hints);
    XWindowAttributes attr{};
    assert(XGetWindowAttributes(display, win, &attr));
    assert(attr.x == 55 && attr.y == 65 && attr.width == 900 && attr.height == 640);
    int count, order;
    XRectangle* shape = XShapeGetRectangles(display, win, ShapeInput, &count, &order);
    if (shape)
        XFree(shape);
    assert(menu == (count > 0));
    XImage* img = XGetImage(display, win, 0, 0, 900, 640, AllPlanes, ZPixmap);
    assert(img);
    if (!menu) {
        assert(XGetPixel(img, 850, 620) == 0);
        assert(XGetPixel(img, 20, 20) == 0x80800000UL);
        assert(XGetPixel(img, 100, 80) == 0xff0000ffUL);
        assert(XGetPixel(img, 140, 140) == 0xffff0000UL);
        assert(XGetPixel(img, 140, 118) == 0xffff0000UL);
    } else {
        Window focus;
        int revert;
        XGetInputFocus(display, &focus, &revert);
        assert(focus == win);
        assert(XGetPixel(img, 300, 300) >> 24);
        if (const char* path = getenv("UMBRA_TEST_PPM")) {
            FILE* out = fopen(path, "wb");
            assert(out);
            fprintf(out, "P6\n900 640\n255\n");
            for (int y = 0; y < 640; ++y)
                for (int x = 0; x < 900; ++x) {
                    auto pixel = XGetPixel(img, x, y);
                    for (int shift : {16, 8, 0})
                        fputc((pixel >> shift) & 255, out);
                }
            fclose(out);
        }
    }
    XDestroyImage(img);
}

// This test moves the pointer and clicks, so it only runs on the Xvfb screen
// that smoke.sh starts, never on a desktop.
static bool isolated(Display* display) {
    int op, event, error;
    return getenv("UMBRA_SMOKE_XVFB") && !XQueryExtension(display, "XWAYLAND", &op, &event, &error) &&
           DisplayWidth(display, DefaultScreen(display)) == 1024 &&
           DisplayHeight(display, DefaultScreen(display)) == 768;
}

// The first checkbox on the ESP tab: overlay origin plus its place in the menu.
constexpr int BOXES_X = 55 + 58, BOXES_Y = 65 + 154;

static void button(Display* display, bool down) {
    assert(XTestFakeButtonEvent(display, Button1, down, CurrentTime));
    XSync(display, False);
}

static void reportClick(Display* display, int click) {
    Window root, child, focus;
    int rx, ry, x, y, revert;
    unsigned mask;
    XQueryPointer(display, DefaultRootWindow(display), &root, &child, &rx, &ry, &x, &y, &mask);
    XGetInputFocus(display, &focus, &revert);
    fprintf(stderr,
            "FAIL: click %d on Boxes changed nothing: pointer=%d,%d buttons=%#x over=%#lx "
            "overlay=%#lx focus=%#lx interactive=%d g_espBoxes=%d\n",
            click, rx, ry, mask, child, overlay(display), focus, hud::frame.interactive, g_espBoxes);
}

int main() {
    XInitThreads();
    auto* display = XOpenDisplay(nullptr);
    assert(display);
    if (!isolated(display)) {
        fprintf(stderr, "Refusing to click on this display. Run overlay/tests/smoke.sh.\n");
        XCloseDisplay(display);
        return 2;
    }
    constexpr Color RED{255, 0, 0, 255}, BLUE{0, 0, 255, 255}, GREEN{0, 255, 0, 255},
        YELLOW{255, 255, 0, 255}, BLANK{};
    static int ticks = 0;
    static Window client =
        XCreateSimpleWindow(display, DefaultRootWindow(display), 25, 35, 900, 640, 0, 0, 0);
    XMapWindow(display, client);
    XSetInputFocus(display, client, RevertToPointerRoot, CurrentTime);
    XSync(display, False);
    Window other = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 8, 8, 0, 0, 0);
    XMapWindow(display, other);
    // Keep a client-owned grab through startup and the first resize. Only
    // this Xvfb fixture ever grabs a pointer, never the production overlay.
    assert(XGrabPointer(display, client, False, 0, GrabModeAsync, GrabModeAsync, client, None,
                        CurrentTime) == GrabSuccess);
    static int phase = 0;
    static int misses = 0;
    Window hudWindow = 0;
    double deadline = 0;
    // Test normal and one-frame clicks with and without a client grab.
    enum { POINT, PRESS, RELEASE, SETTLE } step = POINT;
    int clicks = 0;
    double stepAt = 0;
    const bool boxes = g_espBoxes;
    auto checkFocus = [&] {
        Window focus;
        int revert;
        XGetInputFocus(display, &focus, &revert);
        assert(focus == client);
    };
    bool resized = false;
    bool ok = hud::run(
        987654,
        [](hud::Bounds* b) {
            *b = ticks < 12 ? hud::Bounds{25, 35, 320, 200, 0} : hud::Bounds{55, 65, 900, 640, 0};
            b->client = b->sibling = static_cast<uint32_t>(client);
            if (phase == 6) {
                ++misses;
                if (misses == 1)
                    return false;
                if (misses == 2)
                    b->sibling = 0xffffffff; // vanished WM frame
            }
            if (phase == 1)
                b->width = 820;
            return phase != 3;
        },
        [&] {
            const auto& f = hud::frame;
            auto* c = f.canvas;
            if (phase == 6) {
                assert(f.interactive && c);
                if (misses < 3)
                    return true;
                hudWindow = overlay(display);
                assert(hudWindow);
                XSetInputFocus(display, other, RevertToPointerRoot, CurrentTime);
                XSync(display, False);
                deadline = f.time + 0.3;
                phase = 7;
                return true;
            }
            if (phase == 7) {
                if (f.interactive && f.time < deadline)
                    return true;
                assert(!f.interactive && !f.shortcuts);
                int count, order, revert;
                XFree(XShapeGetRectangles(display, hudWindow, ShapeInput, &count, &order));
                assert(count == 0);
                if (c)
                    assert(!hud_input(c, true)); // Insert in another window
                Window focused;
                XGetInputFocus(display, &focused, &revert);
                assert(focused == other);
                XSetInputFocus(display, client, RevertToPointerRoot, CurrentTime);
                XSync(display, False);
                deadline = f.time + 0.12;
                phase = 8;
                return true;
            }
            if (phase == 8 && c) {
                if (f.time < deadline)
                    return true;
                assert(hud_input(c, true));
                phase = 1;
                return true;
            }
            if (!c) {
                assert(!f.shortcuts);
                if (phase == 3 && !overlay(display)) {
                    assert(!f.interactive);
                    checkFocus();
                    phase = 4;
                }
                return true;
            }
            if (phase == 1 && f.width == 820) {
                assert(f.interactive);
                phase = 2;
            }
            if (phase == 2 && f.width == 900) {
                assert(f.interactive);
                phase = 3;
            }
            if (phase >= 1 && phase <= 3)
                return true;
            if (phase == 4) {
                assert(!f.interactive);
                phase = 5;
            }

            resized |= f.width == 900 && f.height == 640;
            hud_rect(c, {10, 10, 40, 40}, 0, {255, 0, 0, 128});
            hud_line(c, {10, 60}, {60, 60}, 2, GREEN);
            hud_circle(c, {100, 80}, 12, 0, BLUE);
            hud_ring(c, {150, 80}, 10, 14, 0, 270, 32, WHITE);
            hud_gradient(c, {200, 80}, 15, GREEN, BLANK);
            hud_poly(c, {250, 80}, 4, 10, 0, YELLOW);
            hud_triangle(c, {20, 90}, {40, 90}, {30, 110}, WHITE);
            auto size = hud_measure(c, "Umbra", 18);
            assert(size.x > 20 && size.y > 5);
            hud_text(c, "Umbra", {10, 130}, 18, WHITE);
            hud::Vertex tri[] = {{110, 120, RED}, {170, 120, RED}, {140, 180, RED}};
            hud::Outline outline{{100, 110, 80, 80}, 4, 1, 0, 0, 0, 1, 0, 10, 0};
            hud_outline(c, tri, 3, &outline);
            if (ticks == 30) {
                auto* probe = XOpenDisplay(nullptr);
                assert(probe);
                assert(XGrabPointer(probe, DefaultRootWindow(probe), False, 0, GrabModeAsync,
                                    GrabModeAsync, None, None, CurrentTime) == AlreadyGrabbed);
                XCloseDisplay(probe);
                XUngrabPointer(display, CurrentTime);
                // Generate crossing events with explicit grab and ungrab modes.
                assert(XGrabPointer(display, other, False, 0, GrabModeAsync, GrabModeAsync, None, None,
                                    CurrentTime) == GrabSuccess);
                XUngrabPointer(display, CurrentTime);
                XSync(display, False);
            }
            if (ticks == 40) {
                checkWindow(display, false);
                checkFocus();
                assert(f.shortcuts);
                assert(hud_input(c, true));
            }
            if (ticks >= 40 && ticks < 80) {
                drawSonar(SonarFrame{});
                drawSettingsPanel(Status{});
                if (ticks == 75)
                    checkWindow(display, true);
                if (ticks == 76 && clicks < 4) {
                    // Hold this tick, spacing the steps as a hand would.
                    const bool want = (clicks % 2) ? boxes : !boxes;
                    if (step == SETTLE && g_espBoxes == want) {
                        if (++clicks == 1) {
                            // Hold the grab for a one-frame click and a longer click.
                            assert(XGrabPointer(display, client, False,
                                                PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
                                                GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess);
                        } else if (clicks == 3) {
                            XUngrabPointer(display, CurrentTime);
                            XSync(display, False);
                        }
                        step = POINT;
                    } else if (step == SETTLE && f.time > stepAt + 1.0) {
                        reportClick(display, clicks + 1);
                        exit(1);
                    } else if (step != SETTLE && (((clicks % 2) && step == RELEASE) || f.time > stepAt + 0.1)) {
                        stepAt = f.time;
                        if (step == POINT) {
                            assert(XTestFakeMotionEvent(display, -1, BOXES_X, BOXES_Y, CurrentTime));
                            XSync(display, False);
                            step = PRESS;
                        } else {
                            button(display, step == PRESS);
                            step = step == PRESS ? RELEASE : SETTLE;
                        }
                    }
                    return true;
                }
            }
            if (ticks == 80) {
                assert(hud_input(c, false));
                checkFocus();
            }
            if (ticks == 85) {
                assert(hud_input(c, true));
                phase = 6;
            }
            if (ticks == 95)
                checkWindow(display, false);
            return ++ticks < 100;
        });
    fprintf(stderr, "ok=%d resized=%d ticks=%d\n", ok, resized, ticks);
    assert(ok && resized && ticks == 100 && phase == 5 && clicks == 4 && g_espBoxes == boxes);
    assert(!overlay(display));
    XCloseDisplay(display);
    puts("X11 geometry, transparency, input, focus loss, transient failures, menu, clicks, outlines and "
         "shutdown passed");
}
