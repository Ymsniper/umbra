#version 330
// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Ymsniper
in vec2 fragTexCoord;

uniform sampler2D texture0;
uniform vec2 texel;
uniform float width;
uniform float fill;
out vec4 finalColor;
uniform float time;
uniform int   style;
uniform float strength;
uniform float seenFill;
uniform float hz;
uniform float speed;
uniform float period;
uniform float screenH;
// A pixel of a seen part carries an odd alpha (seen.hpp flagAlpha). It is lit by
// the same pulse or bands the lines use, by the screen height down from the top.
bool seenPx(float a) { return mod(floor(a * 255.0 + 0.5), 2.0) > 0.5; }
vec3 lit(vec3 c) {
    float amt = strength;
    if (style == 1) amt = strength * (0.5 + 0.5 * sin(6.28318530718 * hz * time));
    if (style == 2) {
        float y = screenH - gl_FragCoord.y;
        amt = fract((y + speed * time) / period) < 0.5 ? strength : 0.0;
    }
    return mix(c, vec3(1.0), amt);
}
void main() {
    vec4 c = texture(texture0, fragTexCoord);
    if (c.a > 0.0) {
        bool s = seenPx(c.a);
        float f = (s && seenFill > 0.0) ? seenFill : fill;
        if (f <= 0.0) discard;
        finalColor = vec4(s ? lit(c.rgb) : c.rgb, c.a * f);
        return;
    }
    vec4 best = vec4(0.0);
    for (int ring = 1; ring <= 3; ring++) {
        float r = width * float(ring) / 3.0;
        for (int i = 0; i < 16; i++) {
            float a = 6.28318530718 * (float(i) + 0.5 * float(ring)) / 16.0;
            vec4 s = texture(texture0, fragTexCoord + vec2(cos(a), sin(a)) * r * texel);
            if (s.a > best.a) best = s;
        }
    }
    if (best.a <= 0.0) discard;
    finalColor = seenPx(best.a) ? vec4(lit(best.rgb), best.a) : best;
}
