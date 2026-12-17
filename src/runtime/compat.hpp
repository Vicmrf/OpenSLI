#pragma once
#include "metadata.hpp"
#include <cstdint>
#include <vector>

namespace opensli {

// Motion is previous-to-current displacement in sixteenths of a pixel.
// dx == -32768 marks HUD or disocclusion and must carry dy == 0.
inline constexpr int16_t kMotionHud = -32768;
inline constexpr int kMotionLimit = 4096;

enum class CompatFault { Ok, Motion, Depth, Hud, Color, Overlay, Screenshot };

struct CompatPlanes {
    int width = 0;
    int height = 0;
    ColorSpace color = ColorSpace::Srgb8;
    const int16_t* motion_dx = nullptr;
    const int16_t* motion_dy = nullptr;
    const uint16_t* depth = nullptr;
    bool overlay = false;
    int overlay_x = 0;
    int overlay_y = 0;
    int overlay_w = 0;
    int overlay_h = 0;
    bool want_screenshot = false;
    int shot_w = 0;
    int shot_h = 0;
};

inline bool hud_pixel(int16_t dx) { return dx == kMotionHud; }

// HUD pixels that touch a non-HUD neighbor. A solid HUD plane has no edge.
inline int hud_edge_count(const int16_t* dx, int width, int height) {
    if (!dx || width <= 0 || height <= 0) return 0;
    int edges = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            if (!hud_pixel(dx[i])) continue;
            const int nx[4] = {x - 1, x + 1, x, x};
            const int ny[4] = {y, y, y - 1, y + 1};
            for (int n = 0; n < 4; ++n) {
                if (nx[n] < 0 || ny[n] < 0 || nx[n] >= width || ny[n] >= height) continue;
                const size_t j = static_cast<size_t>(ny[n]) * static_cast<size_t>(width) + static_cast<size_t>(nx[n]);
                if (!hud_pixel(dx[j])) {
                    ++edges;
                    break;
                }
            }
        }
    }
    return edges;
}

// Depth uses 0 for a missing sample. A ramp is nearer-to-farther and must contain a sample.
inline bool depth_ramp_ok(const uint16_t* depth, int count) {
    if (!depth || count < 2) return false;
    bool sample = false;
    for (int i = 0; i < count; ++i) {
        if (depth[i] != 0) sample = true;
        if (i > 0 && depth[i] < depth[i - 1]) return false;
    }
    return sample;
}

// SDR planes only. HDR, a wild motion vector, a HUD sentinel with a nonzero dy,
// an overlay outside the frame, and a screenshot of the wrong size fail closed.
// Monitor loss is not recoverable from this check.
inline CompatFault check_planes(const CompatPlanes& planes) {
    if (planes.width <= 0 || planes.height <= 0) return CompatFault::Motion;
    if (planes.color != ColorSpace::Srgb8) return CompatFault::Color;
    const size_t count = static_cast<size_t>(planes.width) * static_cast<size_t>(planes.height);
    if (planes.motion_dx || planes.motion_dy) {
        if (!planes.motion_dx || !planes.motion_dy) return CompatFault::Motion;
        for (size_t i = 0; i < count; ++i) {
            const int16_t dx = planes.motion_dx[i];
            const int16_t dy = planes.motion_dy[i];
            if (dx == kMotionHud) {
                if (dy != 0) return CompatFault::Hud;
                continue;
            }
            if (dx < -kMotionLimit || dx > kMotionLimit || dy < -kMotionLimit || dy > kMotionLimit)
                return CompatFault::Motion;
        }
    }
    if (planes.depth) {
        for (size_t i = 0; i < count; ++i) {
            if (planes.motion_dx && hud_pixel(planes.motion_dx[i])) continue;
            (void)planes.depth[i];
        }
    }
    if (planes.overlay) {
        if (planes.overlay_w <= 0 || planes.overlay_h <= 0 || planes.overlay_x < 0 || planes.overlay_y < 0)
            return CompatFault::Overlay;
        if (planes.overlay_x > planes.width - planes.overlay_w || planes.overlay_y > planes.height - planes.overlay_h)
            return CompatFault::Overlay;
    }
    if (planes.want_screenshot && (planes.shot_w != planes.width || planes.shot_h != planes.height))
        return CompatFault::Screenshot;
    return CompatFault::Ok;
}

inline bool copy_screenshot(const std::vector<uint32_t>& image, int width, int height, std::vector<uint32_t>& out) {
    if (width <= 0 || height <= 0 || image.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) return false;
    out = image;
    return true;
}

inline bool resume_after_monitor_loss() { return false; }

inline bool history_reset_required(bool cut, bool layout_changed) { return cut || layout_changed; }

}  // namespace opensli
