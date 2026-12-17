#pragma once
#include "frame_gate.hpp"
#include "presentation_policy.hpp"

namespace opensli {

struct LoopEvent {
    bool presented = false;
    bool dropped = false;
    bool bypassed = false;
    int multiplier = 1;
    int pending = 0;
};

// Simulated presentation. The scheduler still owns admission. This loop does not
// open a device. A miss lowers the generated-frame multiplier and never leaves
// the rejected frame queued.
class PresentationLoop {
public:
    PresentationLoop() : scheduler_(2, 1.0) {}

    Scheduler& scheduler() { return scheduler_; }
    int multiplier() const { return multiplier_; }
    int pending() const { return scheduler_.pending(); }

    LoopEvent submit(const OwnedFrame& owned, const Frame& frame, double now_ms, bool supported) {
        LoopEvent event;
        if (!supported) {
            multiplier_ = 1;
            event.bypassed = true;
            event.multiplier = multiplier_;
            event.pending = scheduler_.pending();
            return event;
        }
        if (gate_.evaluate(owned).action != GateAction::Present) {
            event.bypassed = true;
            event.multiplier = multiplier_;
            event.pending = scheduler_.pending();
            return event;
        }
        if (!scheduler_.admit(frame, now_ms, true)) {
            event.dropped = true;
            lower();
            event.multiplier = multiplier_;
            event.pending = scheduler_.pending();
            return event;
        }
        event.presented = true;
        event.multiplier = multiplier_;
        event.pending = scheduler_.pending();
        return event;
    }

    LoopEvent finish(const Frame& frame, double now_ms) {
        const int before = scheduler_.pending();
        const bool on_time = scheduler_.complete(frame, now_ms);
        LoopEvent event;
        event.presented = scheduler_.pending() + 1 == before;
        if (event.presented && !on_time) lower();
        event.multiplier = multiplier_;
        event.pending = scheduler_.pending();
        return event;
    }

private:
    void lower() {
        if (multiplier_ > 1) --multiplier_;
    }

    Scheduler scheduler_;
    FrameGate gate_;
    int multiplier_ = 2;
};

}  // namespace opensli
