#pragma once
#include "../runtime/frame_gate.hpp"
#include <cstdint>
#include <cstddef>
#include <vector>
#include <string>

namespace opensli {

struct PresentStats {
    int frames = 0;
    bool presented = false;
    bool hdr_available = false;
    bool mailbox_available = false;
    double median_ms = 0;
    std::string color;
    std::string mode;
    std::string owner;
    std::string detail;
};

// A view into a complete, tightly packed SDR source. The caller owns the pixels.
struct SdrView {
    const uint32_t* data = nullptr;
    uint32_t width = 0, height = 0, stride = 0;
    const uint32_t* row(uint32_t y) const { return data + std::size_t(y) * stride; }
};

inline SdrView sdr_view(const std::vector<uint32_t>& pixels, const OwnedFrame& frame) {
    if (frame.color != ColorSpace::Srgb8 || frame.width <= 0 || frame.height <= 0 ||
        !crop_inside(frame) || pixels.size() / frame.width < std::size_t(frame.height)) return {};
    const auto offset = std::size_t(frame.crop_y) * frame.width + frame.crop_x;
    return {pixels.data() + offset,
            static_cast<uint32_t>(frame.crop_w ? frame.crop_w : frame.width),
            static_cast<uint32_t>(frame.crop_h ? frame.crop_h : frame.height),
            static_cast<uint32_t>(frame.width)};
}

struct OwnedPresentResult {
    PresentStats present;
    bool bypassed = false;
    bool history_reset = false;
    bool completion_fence_waited = false;
    int epoch = 0;
    uint64_t frame_id = 0;
    FrameMetadata metadata;
    std::string reason;
};

// Retain one gate per stream. Repeats measure the same accepted source image.
// median_ms ends at vkQueuePresentKHR return. The submit fence is waited separately.
OwnedPresentResult present_owned(FrameGate& gate, const std::vector<uint32_t>& pixels,
                                 const OwnedFrame& frame, int repeats);

}  // namespace opensli
