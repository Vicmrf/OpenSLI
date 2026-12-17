#pragma once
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
// It is not input-to-photon latency.
PresentStats present_rgba(const uint32_t* pixels, uint32_t width, uint32_t height, int frames);

}  // namespace opensli
