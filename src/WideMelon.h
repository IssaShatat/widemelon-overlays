// WideMelon renderer profile.
// Copyright (C) 2026 WideMelon contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace WideMelon
{

// Immutable for the lifetime of a process: geometry and GL allocations must agree.
inline int Width()
{
    static const int width = []
    {
        const char* value = std::getenv("WIDEMELON_VIEW_WIDTH");
        if (!value)
            return 256;

        char* end = nullptr;
        const long parsed = std::strtol(value, &end, 10);
        if (end != value && *end == '\0' && parsed >= 256 && parsed <= 768 && parsed % 2 == 0)
            return static_cast<int>(parsed);
        return 256;
    }();
    return width;
}

inline bool Enabled()
{
    return Width() > 256;
}

inline int32_t ProjectX(int32_t x)
{
    return static_cast<int32_t>(static_cast<int64_t>(x) * 256 / Width());
}

// 3D zoom, in 1/4096 units: 4096 is the game's own view, smaller values zoom
// out and larger values zoom in. The frontend writes it; the geometry engine
// latches it once per frame so a frame is never drawn with two zoom levels.
constexpr int kZoomOne = 4096;
constexpr int kZoomMin = 2048; // 0.5x
constexpr int kZoomMax = 8192; // 2.0x

inline std::atomic<int>& ZoomRequest()
{
    static std::atomic<int> zoom{kZoomOne};
    return zoom;
}

inline int ClampZoom(int zoom)
{
    return zoom < kZoomMin ? kZoomMin : (zoom > kZoomMax ? kZoomMax : zoom);
}

inline int32_t ZoomCoord(int32_t v, int zoom)
{
    return static_cast<int32_t>((static_cast<int64_t>(v) * zoom) >> 12);
}

}
