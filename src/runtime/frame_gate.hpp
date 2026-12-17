#pragma once
#include "metadata.hpp"
#include <cstdint>

namespace opensli {

// A completed frame this process already owns. Desktop capture and protected
// surfaces never become presentable through this gate.
struct OwnedFrame {
    bool consent = false;
    bool protected_content = false;
    bool capture_other_process = false;
    bool bypass = false;
    bool hdr_surface = false;
    bool fence_signaled = false;
    bool reset = false;
    ColorSpace color = ColorSpace::Srgb8;
    int width = 0;
    int height = 0;
    int crop_x = 0;
    int crop_y = 0;
    int crop_w = 0;
    int crop_h = 0;
    uint64_t frame_id = 0;
    uint64_t monotonic_ns = 0;
};

enum class GateAction { Present, Bypass };

struct GateDecision {
    GateAction action = GateAction::Bypass;
    bool history_reset = false;
    bool layout_changed = false;
    int epoch = 0;
    const char* reason = "";
};

inline bool crop_inside(const OwnedFrame& frame) {
    if (frame.crop_x == 0 && frame.crop_y == 0 && frame.crop_w == 0 && frame.crop_h == 0) return true;
    if (frame.crop_w <= 0 || frame.crop_h <= 0 || frame.crop_x < 0 || frame.crop_y < 0) return false;
    if (frame.crop_x > frame.width || frame.crop_y > frame.height) return false;
    return frame.crop_w <= frame.width - frame.crop_x && frame.crop_h <= frame.height - frame.crop_y;
}

inline FrameMetadata metadata_for(const OwnedFrame& frame, const GateDecision& decision) {
    FrameMetadata meta;
    if (decision.action != GateAction::Present) return meta;
    meta.frame_id = frame.frame_id;
    meta.epoch = decision.epoch;
    meta.monotonic_ns = frame.monotonic_ns;
    meta.color = frame.color;
    meta.crop_x = frame.crop_x;
    meta.crop_y = frame.crop_y;
    meta.crop_w = frame.crop_w;
    meta.crop_h = frame.crop_h;
    meta.fence = 1;
    meta.reset = decision.history_reset;
    meta.width = frame.width;
    meta.height = frame.height;
    return meta;
}

// Presents only an explicitly consented, signaled, unprotected frame.
// A gap, rewind, or reset starts a new epoch and still presents that frame.
// A repeated id is stale and does not move history.
class FrameGate {
public:
    GateDecision evaluate(const OwnedFrame& frame) {
        GateDecision out;
        out.epoch = epoch_;
        auto deny = [&](const char* why) {
            out.action = GateAction::Bypass;
            out.history_reset = false;
            out.epoch = epoch_;
            out.reason = why;
            return out;
        };
        if (!frame.consent) return deny("explicit consent required");
        if (frame.protected_content) return deny("protected surface skipped");
        if (frame.capture_other_process) return deny("desktop capture is not enabled");
        if (frame.bypass) return deny("caller requested bypass");
        if (frame.color == ColorSpace::Hdr10 && !frame.hdr_surface) return deny("hdr frame has no hdr surface");
        if (frame.width <= 0 || frame.height <= 0) return deny("frame size is missing");
        if (!crop_inside(frame)) return deny("crop is outside the frame");
        if (!frame.fence_signaled) return deny("completion fence is not signaled");
        if (frame.monotonic_ns == 0) return deny("timestamp is missing");

        if (have_ && !frame.reset && frame.frame_id == last_.frame_id) return deny("stale frame id");
        const bool sequential = frame.frame_id > last_.frame_id && frame.frame_id == last_.frame_id + 1 &&
                                frame.monotonic_ns > last_.monotonic_ns;
        const bool same_layout = frame.width == last_.width && frame.height == last_.height &&
            frame.color == last_.color && frame.crop_x == last_.crop_x && frame.crop_y == last_.crop_y &&
            frame.crop_w == last_.crop_w && frame.crop_h == last_.crop_h;
        out.layout_changed = have_ && !same_layout;
        if (frame.reset || out.layout_changed || (have_ && !sequential)) {
            invalidate();
            out.history_reset = true;
        }
        last_ = frame;
        have_ = true;
        out.action = GateAction::Present;
        out.epoch = epoch_;
        out.reason = out.history_reset ? "history reset" : "present owned frame";
        return out;
    }

    void invalidate() {
        ++epoch_;
        have_ = false;
    }

    // Remember a frame that was shown without queueing generated work.
    // Does not start a new epoch; the caller already applied any reset.
    void remember_shown(const OwnedFrame& frame) {
        last_ = frame;
        have_ = true;
    }

    int epoch() const { return epoch_; }

private:
    int epoch_ = 0;
    bool have_ = false;
    OwnedFrame last_{};
};

}  // namespace opensli
