#pragma once
#include "../runtime/frame_gate.hpp"
#include <cstdint>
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

// Copies an owned 0xAABBGGRR image into a window on this process.
// median_ms is the time from command submit through vkQueuePresentKHR return.
// It is not input-to-photon latency. The call waits for the submit fence.
PresentStats present_rgba(const uint32_t* pixels, uint32_t width, uint32_t height, int frames);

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

// Presents only when FrameGate accepts the frame. A bypass does not open a window.
OwnedPresentResult present_owned(const uint32_t* pixels, const OwnedFrame& frame, int frames);

}  // namespace opensli
