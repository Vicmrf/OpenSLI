#pragma once
#include "../runtime/frame_gate.hpp"
#include "../runtime/present_loop.hpp"
#include <cstdint>
#include <array>
#include <cstddef>
#include <vector>
#include <string>

namespace opensli {

using AdapterId = std::array<uint8_t, 16>;

struct PresentStats {
    AdapterId adapter_id{};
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

// One window, device and swapchain. Destroying it is the only teardown.
class PersistentSwapchain {
public:
    PersistentSwapchain(uint32_t width, uint32_t height);
    ~PersistentSwapchain();
    PersistentSwapchain(const PersistentSwapchain&) = delete;
    PersistentSwapchain& operator=(const PersistentSwapchain&) = delete;
    uint32_t width() const;
    uint32_t height() const;
    void upload(const SdrView& view);
    // Submit through vkQueuePresentKHR return. The completion fence is waited before return.
    double present();
    const PresentStats& info() const;

private:
    struct State;
    State* state_;
};

struct ScheduledFrame {
    OwnedFrame owned;
    const std::vector<uint32_t>* native = nullptr;
    const std::vector<uint32_t>* processed = nullptr;
    double now_ms = 0;
    double deadline_ms = 0;
};

struct PaceReport {
    int queued = 0;
    int completed = 0;
    int missed = 0;
    int late_after_submit = 0;
    int calibrating = 0;
    int native_fallback = 0;
    int bypassed = 0;
    int presented = 0;
    int processed_presents = 0;
    int swapchains = 0;
    int multiplier = 1;
    int epoch = 0;
    double present_median_ms = 0;
    double present_p95_ms = 0;
    double present_p99_ms = 0;
    double interval_median_ms = 0;
    double interval_p95_ms = 0;
    double interval_p99_ms = 0;
    std::string color;
    std::string mode;
    std::string detail;
};

struct PresentPath {
    int frames = 0;
    double median_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    double interval_median_ms = 0;
    double interval_p95_ms = 0;
    double interval_p99_ms = 0;
};

// Deadline policy on one swapchain. A rejected generated frame is shown as the native image.
// HDR, a short buffer, a bad crop and a stale id do not present. A crop extent recreates the swapchain.
PaceReport present_scheduled(PresentationLoop& loop, const std::vector<ScheduledFrame>& frames);

// Measured calibration presents, then one predicted miss and one admitted frame.
// `processed` is optional and is used only for the admitted frame when its view matches.
PaceReport demonstrate_live_schedule(const std::vector<uint32_t>& pixels, const std::vector<uint32_t>* processed);

std::string format_pace(const PaceReport& report);

struct ResizeReport {
    int presented = 0;
    int swapchains = 0;
    int identity = 0;
    int chronological = 0;
    bool order_ok = false;
    bool stale_bypassed = false;
    bool history_cleared = false;
    int epoch = 0;
    std::string detail;
};

// Presents a short moving sequence, changes the extent, and continues in order.
// The resize clears scheduler samples. A repeated id does not present.
ResizeReport measure_resize_recovery();
std::string format_resize(const ResizeReport& report);

}  // namespace opensli
