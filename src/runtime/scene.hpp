#pragma once
#include <cstdint>
#include <vector>

namespace opensli {

// Only these two refresh budgets are selectable. The value is the frame
// deadline in milliseconds. It is not a measured monitor mode.
inline bool refresh_budget_ms(int hz, double& budget_ms) {
    if (hz != 60 && hz != 120) return false;
    budget_ms = 1000.0 / static_cast<double>(hz);
    return budget_ms > 0;
}

// A deterministic SDR frame. The marker carries the frame index and moves one
// pixel each frame. The same index always rebuilds the same image.
inline std::vector<uint32_t> moving_scene_frame(int index, uint32_t width, uint32_t height) {
    if (index < 0 || width == 0 || height == 0) return {};
    std::vector<uint32_t> image(static_cast<size_t>(width) * height, 0xff101418u);
    const uint32_t x = static_cast<uint32_t>(index) % width;
    const uint32_t y = (static_cast<uint32_t>(index) / width) % height;
    image[static_cast<size_t>(y) * width + x] = 0xff000000u | (static_cast<uint32_t>(index) & 0x00ffffffu);
    return image;
}

inline bool scene_frame_matches(const std::vector<uint32_t>& image, int index, uint32_t width, uint32_t height) {
    const auto expected = moving_scene_frame(index, width, height);
    return !expected.empty() && image == expected;
}

// Recover the index from the marker pixel. A missing marker, a second marker,
// or a marker whose position does not match its stored index is rejected.
inline int scene_marker_index(const std::vector<uint32_t>& image, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0 || image.size() != static_cast<size_t>(width) * height) return -1;
    int found = -1;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t pixel = image[static_cast<size_t>(y) * width + x];
            if (pixel == 0xff101418u) continue;
            if (found >= 0 || (pixel >> 24) != 0xffu) return -1;
            const uint32_t index = pixel & 0x00ffffffu;
            if (x != index % width || y != (index / width) % height) return -1;
            found = static_cast<int>(index);
        }
    }
    return found;
}

struct FrameOrder {
    int last = -1;
    int accepted = 0;
    bool ok = true;
    void observe(int index) {
        if (!ok || index != last + 1) ok = false;
        else {
            last = index;
            ++accepted;
        }
    }
};

// Identity counts a buffer only after its marker index matches every pixel
// and that recovered index is the next frame. The caller does not pass the index.
inline bool accept_scene_frame(const std::vector<uint32_t>& image, uint32_t width, uint32_t height,
                               FrameOrder& order, int& identity) {
    const int found = scene_marker_index(image, width, height);
    if (found < 0 || !scene_frame_matches(image, found, width, height)) {
        order.ok = false;
        return false;
    }
    const int before = order.accepted;
    order.observe(found);
    if (!order.ok || order.accepted != before + 1) return false;
    ++identity;
    return true;
}

enum class ProfileBlock { Allow, Peer, Helper, Hdr, Vrr, Refresh, Fullscreen, Monitor };

// Fail closed for paths this process cannot prove. Peer stays off until a
// second physical GPU passes an integrity check.
inline ProfileBlock allow_display_path(bool peer, bool helper, bool hdr, bool vrr, bool fullscreen,
                                       bool monitor_lost, int hz) {
    if (peer) return ProfileBlock::Peer;
    if (helper) return ProfileBlock::Helper;
    if (hdr) return ProfileBlock::Hdr;
    if (vrr) return ProfileBlock::Vrr;
    if (fullscreen) return ProfileBlock::Fullscreen;
    if (monitor_lost) return ProfileBlock::Monitor;
    double budget = 0;
    if (!refresh_budget_ms(hz, budget)) return ProfileBlock::Refresh;
    return ProfileBlock::Allow;
}

inline const char* profile_reason(ProfileBlock block) {
    switch (block) {
    case ProfileBlock::Allow: return "sdr budget allowed";
    case ProfileBlock::Peer: return "peer copy stays disabled";
    case ProfileBlock::Helper: return "helper post needs a second physical gpu";
    case ProfileBlock::Hdr: return "hdr presentation is not enabled";
    case ProfileBlock::Vrr: return "vrr is not instrumented";
    case ProfileBlock::Fullscreen: return "fullscreen transitions are not enabled";
    case ProfileBlock::Monitor: return "monitor loss is not instrumented";
    case ProfileBlock::Refresh: return "refresh budget must be 60 or 120";
    }
    return "unsupported path";
}

}  // namespace opensli
