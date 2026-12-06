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
uniform vec4 uAccent;
uniform int uMode;      // 0 = shadow and glow, 1 = panel content, 2 = backdrop dim, 3 = cursor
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
        float a = (0.30 + 0.30 * v) * uAlpha;
        oColor = vec4(0.0, 0.0, 0.0, a);
        return;
    }

    vec2 halfSize = uBox.zw * 0.5;
    vec2 center = uBox.xy + halfSize;
    float r = min(uRadius, min(halfSize.x, halfSize.y));

    if (uMode == 3)
    {
        // Controller cursor: a bright ring with a soft halo; it tightens when pressed.
        float radius = halfSize.x * (0.42 - 0.08 * uPress);
        float dist = length(fPixel - center);
        float ring = 1.0 - smoothstep(1.2, 2.6, abs(dist - radius));
        float halo = exp(-max(dist - radius, 0.0) / 9.0) * 0.45;
        float core = (1.0 - smoothstep(radius * 0.18, radius * 0.18 + 1.5, dist)) * 0.9;
        float a = clamp(ring + halo * (1.0 - ring) + core, 0.0, 1.0) * uAlpha;
        vec3 col = mix(uAccent.rgb, vec3(1.0), ring * 0.7 + core);
        oColor = vec4(col * a, a);
        return;
    }

    if (uMode == 0)
    {
        // Soft drop shadow that deepens and spreads on hover, plus a faint
        // accent-coloured glow hugging the edge.
        float lift = 1.0 + uHover * 0.7 - uPress * 0.4;
        float blur = (16.0 * lift + 4.0) * uScale;
        float dShadow = roundedBox(fPixel - (center + vec2(0.0, 7.0 * lift * uScale)), halfSize, r);
        float shadow = (1.0 - smoothstep(-blur, blur, dShadow)) * 0.62;

        float dEdge = roundedBox(fPixel - center, halfSize, r);
        float outside = step(0.0, dEdge);
        float glow = exp(-max(dEdge, 0.0) / ((8.0 + 6.0 * uHover) * uScale)) * outside * (0.10 + 0.40 * uHover);

        // Shadow is black, so it only adds coverage; the glow adds colour.
        float a = clamp(shadow * (1.0 - glow) + glow, 0.0, 1.0) * uAlpha;
        oColor = vec4(uAccent.rgb * glow * uAlpha, a);
        return;
    }

    float d = roundedBox(fPixel - center, halfSize, r);
    float aa = max(fwidth(d), 0.0005);
    float mask = 1.0 - smoothstep(-aa, aa, d);
    if (mask <= 0.0) discard;

    // The panel is a frosted glass card: a thin dark bezel with a bright
    // hairline and top highlight, and the touchscreen image set inside it.
    float bezel = clamp(min(uBox.z, uBox.w) * 0.035, 3.0, 9.0); // must match hit testing
    vec2 innerHalf = max(halfSize - bezel, vec2(1.0));
    float innerR = max(r - bezel, 2.0);
    float dIn = roundedBox(fPixel - center, innerHalf, innerR);
    float aaIn = max(fwidth(dIn), 0.0005);
    float inner = 1.0 - smoothstep(-aaIn, aaIn, dIn);

    vec2 boxUV = clamp((fPixel - uBox.xy) / uBox.zw, 0.0, 1.0);
    vec3 glass = mix(vec3(0.075, 0.085, 0.11), uAccent.rgb * 0.30, 0.35 + 0.25 * uHover);
    glass += vec3(0.10) * pow(1.0 - boxUV.y, 3.0);
    float hairline = 1.0 - smoothstep(0.0, 1.2, abs(d + 0.8));
    glass = mix(glass, mix(vec3(1.0), uAccent.rgb, 0.4), hairline * (0.45 + 0.4 * uHover));
    float innerEdge = 1.0 - smoothstep(0.0, 1.5, abs(dIn));
    glass = mix(glass, vec3(0.0), innerEdge * 0.35);

    vec2 innerMin = center - innerHalf;
    vec2 uv = clamp((fPixel - innerMin) / (innerHalf * 2.0), 0.0, 1.0);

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

    // Glass styling: a gentle sheen at the top, a thin bright rim, and a
    // slight darkening while pressed.
    float sheen = (1.0 - uv.y);
    col += vec3(0.045) * sheen * sheen;
    col *= 1.0 - 0.10 * uPress;

    // Tap ripple: a bright ring spreading from where the panel was pressed.
    if (uRipple.z >= 0.0 && uRipple.z < 1.0)
    {
        float t = uRipple.z;
        float radius = mix(4.0, max(uBox.z, uBox.w) * 0.9, 1.0 - (1.0 - t) * (1.0 - t));
        float width = 10.0 * uScale + 14.0 * t * uScale;
        float ringD = abs(length(fPixel - uRipple.xy) - radius);
        float ring = (1.0 - smoothstep(0.0, width, ringD)) * (1.0 - t) * 0.45;
        col = mix(col, mix(vec3(1.0), uAccent.rgb, 0.35), ring);
    }

    // Glass bezel shows where the image does not; 92% opaque for a hint of the game behind.
    float glassAlpha = 0.92;
    vec3 outCol = mix(glass * glassAlpha, col, inner);
    float outA = mix(glassAlpha, 1.0, inner);
    float a = mask * uAlpha;
    oColor = vec4(outCol * a, outA * a);
}
)";

#endif // TOUCHOVERLAY_SHADERS_H
