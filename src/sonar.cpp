// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
// Drawn in game-window coordinates by the main overlay.
#include "shared.hpp"
#include "colors.hpp"
#include "hud.hpp"
#include <algorithm>
#include <cmath>

namespace {

constexpr float kUnitsPerMetre = 100.f;   // UE works in centimetres

const char* classLetter(uint8_t cls) {
    switch (cls) {
        case 0:  return "L";
        case 1:  return "M";
        case 2:  return "H";
        default: return "?";
    }
}

// The dial: a disc, the range rings, and a marker for you at the centre facing
// up. Everything is scaled to the smaller side so the dial stays round when the
// window is not.
void drawDial(float cx, float cy, float radius, int alpha) {
    hud::hud_circle(hud::frame.canvas, Vector2{cx, cy}, radius, 0.f, rgba(10, 12, 16, alpha * 70 / 255));
    hud::hud_circle(hud::frame.canvas, Vector2{cx, cy}, radius, 1.f, rgba(150, 160, 175, alpha));

    if (g_sonarRings) {
        const Color faint = rgba(150, 160, 175, alpha * 45 / 255);
        hud::hud_circle(hud::frame.canvas, Vector2{cx, cy}, radius * 0.66f, 1.f, faint);
        hud::hud_circle(hud::frame.canvas, Vector2{cx, cy}, radius * 0.33f, 1.f, faint);
        hud::hud_line(hud::frame.canvas, Vector2{cx - radius, cy}, Vector2{cx + radius, cy}, 1.f, faint);
        hud::hud_line(hud::frame.canvas, Vector2{cx, cy - radius}, Vector2{cx, cy + radius}, 1.f, faint);
    }

    // You, facing up. The dial rotates with you rather than the marker turning.
    const float s = radius * 0.058f;
    const Color me = neon(rgba(0, 255, 120), 0.15f);
    hud::hud_triangle(hud::frame.canvas, Vector2{cx, cy - s * 1.6f},
                 Vector2{cx - s, cy + s},
                 Vector2{cx + s, cy + s}, rgba(me.r, me.g, me.b, alpha));
}

void drawBlip(const SonarBlip& b, float cx, float cy,
              float radius, float unitsToPx, int alpha, float yawRad) {
    // Into view space: forward is (cos yaw, sin yaw), right is (-sin yaw,
    // cos yaw). Forward goes up the window, so it subtracts from y.
    const float c = cosf(yawRad), s = sinf(yawRad);
    const float fwd   =  b.dx * c + b.dy * s;
    const float right = -b.dx * s + b.dy * c;

    const float px = cx + right * unitsToPx;
    const float py = cy - fwd   * unitsToPx;
    const float ox = px - cx, oy = py - cy;
    if (ox * ox + oy * oy > radius * radius) return;    // outside the range

    const Color col = neon(squadColor(b.squad, false));
    const Color solid = rgba(col.r, col.g, col.b, alpha);

    if (!g_sonarLetters) {
        hud::hud_circle(hud::frame.canvas, Vector2{px, py}, 3.5f, 0.f, solid);
        hud::hud_circle(hud::frame.canvas, Vector2{px, py}, 3.5f, 1.f, rgba(0, 0, 0, alpha));
        return;
    }

    const char*   letter = classLetter(b.cls);
    const float   size   = radius * 0.165f < 12.f ? 12.f : radius * 0.165f;
    const Vector2 m      = hud::hud_measure(hud::frame.canvas, letter, size);
    const float   lx     = px - m.x * 0.5f;
    const float   ly     = py - m.y * 0.5f;

    // Ringed in black so a letter stays legible against whatever is behind the
    // window when the sonar is see-through.
    const Color edge = rgba(0, 0, 0, alpha);
    static const float dx[8] = {-1, 1,  0, 0, -1,  1, -1, 1};
    static const float dy[8] = { 0, 0, -1, 1, -1, -1,  1, 1};
    for (int i = 0; i < 8; i++)
        hud::hud_text(hud::frame.canvas, letter, Vector2{lx + dx[i], ly + dy[i]}, size, edge);
    hud::hud_text(hud::frame.canvas, letter, Vector2{lx, ly}, size, solid);
}

}  // namespace

void drawSonar(const SonarFrame& frame) {
    const float sw = hud::frame.width, sh = hud::frame.height;
    const float w = std::min(sw, std::max(120.f, g_sonarW));
    const float h = std::min(sh, std::max(120.f, g_sonarH));
    const float radius = std::min(w, h) * 0.5f - 6.f;
    if (radius <= 0.f) return;
    const float cx = std::clamp(g_sonarX, 0.f, sw - w) + w * 0.5f;
    const float cy = std::clamp(g_sonarY, 0.f, sh - h) + h * 0.5f;
    const float toPx = radius / (std::max(5.f, g_sonarRange) * kUnitsPerMetre);
    const int alpha = std::clamp(g_sonarAlpha, 0, 255);
    const float yawRad = frame.yaw * (hud::pi / 180.f);
    drawDial(cx, cy, radius, alpha);
    for (int i = 0; i < frame.count; ++i)
        drawBlip(frame.blips[i], cx, cy, radius, toPx, alpha, yawRad);
}
