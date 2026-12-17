#pragma once
#include "upscale.hpp"
#include <cstdint>
#include <stdexcept>

namespace opensli {

inline void sample_bilinear(const uint32_t* image, int w, int h, float x, float y, float& r, float& g, float& b) {
    x = std::clamp(x, 0.f, static_cast<float>(w - 1));
    y = std::clamp(y, 0.f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float tx = x - static_cast<float>(x0);
    const float ty = y - static_cast<float>(y0);
    float r00, g00, b00, r10, g10, b10, r01, g01, b01, r11, g11, b11;
    unpack_rgba8(image[static_cast<size_t>(y0) * w + x0], r00, g00, b00);
    unpack_rgba8(image[static_cast<size_t>(y0) * w + x1], r10, g10, b10);
    unpack_rgba8(image[static_cast<size_t>(y1) * w + x0], r01, g01, b01);
    unpack_rgba8(image[static_cast<size_t>(y1) * w + x1], r11, g11, b11);
    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    r = mix(mix(r00, r10, tx), mix(r01, r11, tx), ty);
    g = mix(mix(g00, g10, tx), mix(g01, g11, tx), ty);
    b = mix(mix(b00, b10, tx), mix(b01, b11, tx), ty);
}

// Motion is the per-pixel displacement, in pixels, from frame A to frame B.
// The output is a generated frame. Callers must set FrameMetadata::generated.
// t = 0 reproduces A and t = 1 reproduces B.
inline void interpolate_frames(const uint32_t* a, const uint32_t* b, int w, int h, float t,
                               const float* mvx, const float* mvy, uint32_t* out) {
    if (!a || !b || !out || w < 1 || h < 1) throw std::invalid_argument("bad frame");
    if (w > 7680 || h > 7680) throw std::invalid_argument("image too large");
    if (!std::isfinite(t) || t < 0.f || t > 1.f) throw std::invalid_argument("bad blend");
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = static_cast<size_t>(y) * w + x;
            const float dx = mvx ? mvx[i] : 0.f;
            const float dy = mvy ? mvy[i] : 0.f;
            float ar, ag, ab, br, bg, bb;
            sample_bilinear(a, w, h, static_cast<float>(x) - t * dx, static_cast<float>(y) - t * dy, ar, ag, ab);
            sample_bilinear(b, w, h, static_cast<float>(x) + (1.f - t) * dx, static_cast<float>(y) + (1.f - t) * dy, br, bg, bb);
            const float s = 1.f - t;
            out[i] = pack_rgba8(s * ar + t * br, s * ag + t * bg, s * ab + t * bb);
        }
    }
}

}  // namespace opensli
