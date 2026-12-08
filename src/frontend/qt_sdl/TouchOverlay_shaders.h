/*
    Copyright 2026 WideMelon contributors

    This file is part of WideMelon, a derivative of melonDS.

    WideMelon is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    WideMelon is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with WideMelon. If not, see http://www.gnu.org/licenses/.
*/

#ifndef TOUCHOVERLAY_SHADERS_H
#define TOUCHOVERLAY_SHADERS_H

const char* kTouchOverlayVS = R"(#version 140

uniform vec2 uScreenSize; // logical window size
uniform vec4 uRect;       // quad to cover: x, y, w, h in logical pixels (top-left origin)

in vec2 vPosition;        // unit quad

smooth out vec2 fPixel;

void main()
{
    vec2 p = uRect.xy + vPosition * uRect.zw;
    fPixel = p;
    vec2 n = (p * 2.0) / uScreenSize - 1.0;
    gl_Position = vec4(n.x, -n.y, 0.0, 1.0);
}
)";

const char* kTouchOverlayFS = R"(#version 140

uniform sampler2DArray ScreenTex;

uniform vec4 uBox;      // panel: x, y, w, h in logical pixels
uniform vec4 uSrc;      // touchscreen region: x, y, w, h in DS pixels
uniform float uRadius;
uniform float uAlpha;
uniform float uHover;
uniform float uPress;
uniform int uMode;      // 0 = shadow, 1 = panel, 2 = vignette, 3 = cursor, 4 = column backdrop
uniform float uScale;   // window height / 1080, so effects keep their proportions
uniform vec3 uRipple;   // tap ripple: x, y (logical pixels), progress 0..1 (negative = none)
uniform vec2 uScreenSize;

smooth in vec2 fPixel;

out vec4 oColor;

float roundedBox(vec2 p, vec2 halfSize, float r)
{
    vec2 q = abs(p) - halfSize + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main()
{
    if (uMode == 2)
    {
        // Backdrop for focus screens: a soft vignette, darker at the edges.
        vec2 q = (fPixel / uScreenSize - 0.5) * vec2(uScreenSize.x / uScreenSize.y, 1.0);
        float v = smoothstep(0.25, 1.05, length(q));
        float a = (0.34 + 0.30 * v) * uAlpha;
        oColor = vec4(0.0, 0.0, 0.0, a);
        return;
    }

    vec2 halfSize = uBox.zw * 0.5;
    vec2 center = uBox.xy + halfSize;
    float r = min(uRadius, min(halfSize.x, halfSize.y));

    if (uMode == 3)
    {
        // Controller cursor: a white ring with a soft dark edge, so it reads
        // on any background; it tightens when pressed.
        float radius = halfSize.x * (0.40 - 0.07 * uPress);
        float dist = length(fPixel - center);
        float ring = 1.0 - smoothstep(1.0 * uScale, 2.4 * uScale, abs(dist - radius));
        float edge = (1.0 - smoothstep(2.0 * uScale, 5.5 * uScale, abs(dist - radius))) * 0.45;
        float core = 1.0 - smoothstep(radius * 0.14, radius * 0.14 + 1.5, dist);
        float light = clamp(ring + core, 0.0, 1.0);
        float a = clamp(light + edge * (1.0 - light), 0.0, 1.0) * uAlpha;
        oColor = vec4(vec3(light) * uAlpha, a);
        return;
    }

    if (uMode == 4)
    {
        // One soft dark pool behind the whole column. It ties separate
        // buttons together and lifts them off a bright scene.
        float blur = 46.0 * uScale;
        float d = roundedBox(fPixel - center, halfSize, r);
        float a = (1.0 - smoothstep(-blur, blur, d)) * 0.30 * uAlpha;
        oColor = vec4(0.0, 0.0, 0.0, a);
        return;
    }

    if (uMode == 0)
    {
        // Contact shadow: tight, dark, slightly below the panel.
        float lift = 1.0 + uHover * 0.5 - uPress * 0.6;
        float blur = 9.0 * lift * uScale;
        float d = roundedBox(fPixel - (center + vec2(0.0, 3.0 * lift * uScale)), halfSize, r);
        float a = (1.0 - smoothstep(-blur, blur, d)) * 0.50 * uAlpha;
        oColor = vec4(0.0, 0.0, 0.0, a);
        return;
    }

    float d = roundedBox(fPixel - center, halfSize, r);
    float aa = max(fwidth(d), 0.0005);
    float mask = 1.0 - smoothstep(-aa, aa, d);
    if (mask <= 0.0) discard;

    vec2 uv = clamp((fPixel - uBox.xy) / uBox.zw, 0.0, 1.0);

    // Sharp bilinear: pixels stay crisp when scaled up, with antialiased edges
    // between them instead of nearest-neighbour shimmer.
    vec2 ds = uSrc.xy + uv * uSrc.zw;
    vec2 t = ds - 0.5;
    vec2 it = floor(t);
    vec2 ft = fract(t);
    vec2 fw = max(fwidth(t), vec2(0.0001));
    ft = clamp((ft - 0.5) / fw + 0.5, 0.0, 1.0);
    vec2 dsSharp = clamp(it + ft + 0.5, vec2(0.5), vec2(255.5, 191.5));

    // The touchscreen sits, at native 4:3, in the centre of its texture layer.
    vec3 size = vec3(textureSize(ScreenTex, 0));
    float nativeW = size.y * (256.0 / 192.0);
    float x0 = (size.x - nativeW) * 0.5;
    vec2 tex = vec2(x0 + dsSharp.x * (nativeW / 256.0), dsSharp.y * (size.y / 192.0)) / size.xy;
    vec3 col = texture(ScreenTex, vec3(tex, 1.0)).rgb;

    // Focus: the image lifts a little; a held button darkens.
    col = mix(col, vec3(1.0), 0.07 * uHover * (1.0 - uPress));
    col *= 1.0 - 0.12 * uPress;

    // Tap ripple: a faint ring spreading from where the panel was pressed.
    if (uRipple.z >= 0.0 && uRipple.z < 1.0)
    {
        float rt = uRipple.z;
        float radius = mix(4.0, max(uBox.z, uBox.w) * 0.8, 1.0 - (1.0 - rt) * (1.0 - rt));
        float width = (8.0 + 12.0 * rt) * uScale;
        float ringD = abs(length(fPixel - uRipple.xy) - radius);
        float ring = (1.0 - smoothstep(0.0, width, ringD)) * (1.0 - rt) * 0.30;
        col = mix(col, vec3(1.0), ring);
    }

    // Edge: a dark hairline outside, a light one just inside. The light line
    // brightens into a focus ring under the pointer or cursor.
    float px = max(uScale, 0.75);
    float outer = 1.0 - smoothstep(0.0, 1.3 * px, abs(d + 0.6 * px));
    col = mix(col, vec3(0.0), outer * 0.65);
    float inner = 1.0 - smoothstep(0.0, 1.1 * px, abs(d + 2.1 * px));
    col = mix(col, vec3(1.0), inner * (0.16 + 0.62 * uHover));

    float a = mask * uAlpha;
    oColor = vec4(col * a, a);
}
)";

#endif // TOUCHOVERLAY_SHADERS_H
