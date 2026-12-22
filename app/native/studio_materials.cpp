// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#define STUDIO_API __declspec(dllexport)
#else
#define STUDIO_API __attribute__((visibility("default")))
#endif

namespace {
constexpr double pi = 3.141592653589793;
constexpr int side = 96;
constexpr int frames = 41;
struct Pixel { uint8_t r, g, b, a; };
static_assert(sizeof(Pixel) == 4);

uint8_t channel(double value) {
    return static_cast<uint8_t>(std::clamp(value, 0.0, 255.0) + .5);
}
Pixel rgb(uint32_t value) {
    return {uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value), 255};
}
Pixel light(Pixel base, double factor, double reflection = 0) {
    return {channel(base.r * factor + reflection), channel(base.g * factor + reflection),
            channel(base.b * factor + reflection), 255};
}
Pixel mix(Pixel a, Pixel b, double amount) {
    const double t = std::clamp(amount, 0.0, 1.0);
    return {channel(a.r + t * (b.r - a.r)), channel(a.g + t * (b.g - a.g)),
            channel(a.b + t * (b.b - a.b)), channel(a.a + t * (b.a - a.a))};
}

// The optional face is a 96-square, straight-alpha RGBA texture. All illumination
// stays fixed while the value marker follows the host's 270-degree sweep.
Pixel dialBase(double x, double y, Pixel metal, Pixel accent, int ticks, const Pixel* face) {
    const double r = std::hypot(x, y);
    const double angle = std::atan2(y, x);
    const double shadow = std::clamp((43 - std::hypot(x - 1, y - 5)) / 11, 0.0, 1.0);
    Pixel pixel{0, 0, 0, channel(195 * shadow * shadow)};
    if (r >= 35) {
        const double theta = std::remainder(angle + pi / 2, 2 * pi);
        const double step = 1.5 * pi / (ticks - 1);
        const double index = std::round(theta / step + (ticks - 1) * .5);
        if (index < 0 || index >= ticks) return pixel;
        const double distance = std::abs(theta - (index - (ticks - 1) * .5) * step) * r;
        const bool major = int(index) % 2 == 0;
        const double coverage = std::min({(major ? 1.45 : 1.0) - distance,
                                          r - (major ? 37 : 40), 44 - r});
        return mix(pixel, accent, coverage);
    }
    const double facing = std::cos(angle + 2.15);
    pixel = mix(pixel, rgb(0x0b0b0d), 35 - r);
    pixel = mix(pixel, light(metal, .76 + .5 * facing, 19 + 17 * facing), 33.5 - r);
    pixel = mix(pixel, rgb(0x141418), 31.7 - r);
    if (r >= 30.5) return pixel;
    const double brush = std::sin(5 * r + .7 * std::sin(13 * angle));
    const double shine = std::pow(std::abs(facing), 6);
    Pixel surface = light(metal, .74 + .17 * facing, 56 * shine + 3 * brush);
    if (face) {
        const int u = int(48 + x * 1.35), v = int(48 + y * 1.35);
        const Pixel texel = face[v * side + u];
        surface = mix(surface, {texel.r, texel.g, texel.b, 255}, texel.a / 255.);
    }
    return mix(pixel, surface, 30.5 - r);
}
}

extern "C" STUDIO_API void studio_dial(Pixel* output, const Pixel* face,
                                        uint32_t body, uint32_t accent, int ticks, int width, int count) {
    if (output == nullptr) return;
    if (width != side || count != frames) return;
    const auto ink = rgb(accent);
    ticks = std::clamp(ticks, 3, 41);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x)
            output[y * side + x] = dialBase(x - 47.5, y - 45.5, rgb(body), ink, ticks, face);
    for (int i = frames - 1; i >= 0; --i) {
        auto* frame = output + i * side * side;
        if (i) std::memcpy(frame, output, side * side * sizeof(Pixel));
        const double theta = pi * (.75 + 1.5 * i / (frames - 1));
        const double dx = std::cos(theta), dy = std::sin(theta);
        for (int y = 16; y < 76; ++y) {
            for (int x = 18; x < 78; ++x) {
                const double u = x - 47.5, v = y - 45.5;
                const double along = std::clamp(dx * u + dy * v, 16., 28.);
                const double d = std::hypot(u - along * dx, v - along * dy);
                if (d >= 2.7) continue;
                auto& p = frame[y * side + x];
                p = mix(p, rgb(0x101010), 2.7 - d);
                p = mix(p, mix(ink, rgb(0xffffff), .58), 1.8 - d);
            }
        }
    }
}

// Rounded switch cap with a recessed rim and illuminated status bar.
extern "C" STUDIO_API void studio_switch(Pixel* output, int width, int height,
                                          uint32_t body, uint32_t accent, int active) {
    if (output == nullptr) return;
    if (width <= 0 || height <= 0) return;
    // Guard against signed 32-bit overflow of width * height * 4.
    const int64_t totalBytes = static_cast<int64_t>(width) * height * 4;
    if (totalBytes > 0x7fffffff) return;
    const double radius = std::min(width, height) * .17;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const double u = std::abs(x + .5 - width * .5);
            const double v = std::abs(y + .5 - height * .5);
            const double edge = radius - std::hypot(std::max(0., u - width * .5 + radius),
                                                     std::max(0., v - height * .5 + radius));
            const double t = (y + .5) / height;
            auto p = light(rgb(body), 1.16 - .56 * t, active ? 0 : 14);
            p = mix(rgb(0x101114), p, edge - 1);
            if (t < .5 && edge > 2 && edge < 3) p = light(p, 1, 42);
            const double led = std::min(width * .24 - u, height * .039 - std::abs(y - height * .26));
            p = mix(p, light(rgb(accent), active ? 1. : .27), led + .5);
            const auto opacity = std::clamp(edge, 0., 1.);
            p = light(p, opacity);
            p.a = channel(255 * opacity);
            output[y * width + x] = p;
        }
    }
}
