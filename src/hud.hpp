#pragma once
// SPDX-License-Identifier: GPL-2.0
#include <cstddef>
#include <cstdint>

struct Color {
    uint8_t r, g, b, a;
};
struct Vector2 {
    float x, y;
};
struct Rectangle {
    float x, y, width, height;
};
inline constexpr Color WHITE{255, 255, 255, 255}, BLACK{0, 0, 0, 255};

namespace hud {
inline constexpr float pi = 3.14159265358979323846f;
struct Canvas;
struct Bounds {
    int x, y, width, height;
    uint32_t sibling, client;
};
struct Frame {
    Canvas* canvas;
    double time, delta;
    int width, height, fps;
    bool interactive, shortcuts;
};
struct Vertex {
    float x, y;
    Color color;
};
struct Outline {
    Rectangle bounds;
    float width, fill, time, strength, seenFill, hz, speed, period;
    int style;
};
static_assert(sizeof(Vector2) == 8 && sizeof(Color) == 4 && sizeof(Vertex) == 12);

extern "C" {
bool hud_input(Canvas*, bool);
bool hud_run(uint32_t gamePid, bool (*bounds)(Bounds*), bool (*tick)(void*, const Frame*), void* data);
void hud_line(Canvas*, Vector2, Vector2, float, Color);
void hud_rect(Canvas*, Rectangle, float, Color);
void hud_circle(Canvas*, Vector2, float, float, Color);
void hud_triangle(Canvas*, Vector2, Vector2, Vector2, Color);
void hud_gradient(Canvas*, Vector2, float, Color, Color);
void hud_ring(Canvas*, Vector2, float, float, float, float, int, Color);
void hud_poly(Canvas*, Vector2, int, float, float, Color);
Vector2 hud_measure(Canvas*, const char*, float);
void hud_text(Canvas*, const char*, Vector2, float, Color);
void hud_outline(Canvas*, const Vertex*, size_t, const Outline*);
}

// Borrowed only while eframe is invoking the synchronous render callback.
inline thread_local Frame frame{};
template <class Tick> bool run(uint32_t gamePid, bool (*bounds)(Bounds*), Tick tick) {
    return hud_run(
        gamePid, bounds,
        [](void* data, const Frame* next) noexcept {
            frame = *next;
            bool again = (*static_cast<Tick*>(data))();
            frame.canvas = nullptr;
            return again;
        },
        &tick);
}
} // namespace hud
