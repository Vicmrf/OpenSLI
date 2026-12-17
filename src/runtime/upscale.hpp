#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace opensli {

// Catmull-Rom cubic. At t = 0 the result is p1.
inline float catmull_rom(float p0, float p1, float p2, float p3, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return 0.5f * ((2.f * p1) + (-p0 + p2) * t + (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * t2 +
                   (-p0 + 3.f * p1 - 3.f * p2 + p3) * t3);
}

inline uint32_t pack_rgba8(float r, float g, float b) {
    auto quantize = [](float value) {
        value = std::clamp(value, 0.f, 255.f);
        return static_cast<uint32_t>(value + 0.5f);
    };
    return (255u << 24) | (quantize(b) << 16) | (quantize(g) << 8) | quantize(r);
}

inline void unpack_rgba8(uint32_t pixel, float& r, float& g, float& b) {
    r = static_cast<float>(pixel & 255u);
    g = static_cast<float>((pixel >> 8) & 255u);
    b = static_cast<float>((pixel >> 16) & 255u);
}

// Separable Catmull-Rom resize. Pixels are 0xAABBGGRR, matching the Orbit shader.
// Output alpha is opaque. This is a spatial upscale of a native frame, not a generated frame.
inline void upscale_rgba8(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh) {
    if (!src || !dst || sw < 1 || sh < 1 || dw < 1 || dh < 1) throw std::invalid_argument("bad image");
    if (sw > 7680 || sh > 7680 || dw > 7680 || dh > 7680) throw std::invalid_argument("image too large");
    std::vector<float> horizontal(static_cast<size_t>(dw) * static_cast<size_t>(sh) * 3u);
    auto sample_row = [&](const float* row, int width, int index) {
        index = std::clamp(index, 0, width - 1);
        return row[index];
    };
    for (int y = 0; y < sh; ++y) {
        std::vector<float> red(static_cast<size_t>(sw)), green(red), blue(red);
        for (int x = 0; x < sw; ++x) unpack_rgba8(src[static_cast<size_t>(y) * sw + x], red[x], green[x], blue[x]);
        const std::vector<float>* planes[3] = {&red, &green, &blue};
        for (int x = 0; x < dw; ++x) {
            const float src_x = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / static_cast<float>(dw) - 0.5f;
            const int x1 = static_cast<int>(std::floor(src_x));
            const float t = src_x - static_cast<float>(x1);
            for (int c = 0; c < 3; ++c) {
                const auto& plane = *planes[c];
                auto at = [&](int index) { return sample_row(plane.data(), sw, index); };
                horizontal[(static_cast<size_t>(y) * dw + x) * 3 + c] = catmull_rom(at(x1 - 1), at(x1), at(x1 + 1), at(x1 + 2), t);
            }
        }
    }
    for (int y = 0; y < dh; ++y) {
        const float src_y = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / static_cast<float>(dh) - 0.5f;
        const int y1 = static_cast<int>(std::floor(src_y));
        const float t = src_y - static_cast<float>(y1);
        auto at = [&](int row, int x, int c) {
            row = std::clamp(row, 0, sh - 1);
            return horizontal[(static_cast<size_t>(row) * dw + x) * 3 + c];
        };
        for (int x = 0; x < dw; ++x) {
            const float r = catmull_rom(at(y1 - 1, x, 0), at(y1, x, 0), at(y1 + 1, x, 0), at(y1 + 2, x, 0), t);
            const float g = catmull_rom(at(y1 - 1, x, 1), at(y1, x, 1), at(y1 + 1, x, 1), at(y1 + 2, x, 1), t);
            const float b = catmull_rom(at(y1 - 1, x, 2), at(y1, x, 2), at(y1 + 1, x, 2), at(y1 + 2, x, 2), t);
            dst[static_cast<size_t>(y) * dw + x] = pack_rgba8(r, g, b);
        }
    }
}

}  // namespace opensli
