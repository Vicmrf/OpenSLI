#pragma once
#include "frame_gate.hpp"
#include "presentation_policy.hpp"

namespace opensli {

struct LoopEvent {
    bool admitted = false;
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
            gate_.invalidate();
            scheduler_.reset();
            multiplier_ = 1;
            event.bypassed = true;
            return report(event);
        }
        // Validate against a copy so a rejected request can be retried.
        FrameGate candidate = gate_;
        const GateDecision decision = candidate.evaluate(owned);
        if (decision.action != GateAction::Present || frame.id < 0 ||
            static_cast<uint64_t>(frame.id) != owned.frame_id || frame.epoch != decision.epoch) {
            event.bypassed = true;
            return report(event);
        }
        if (decision.history_reset) {
            gate_.invalidate();
            if (decision.layout_changed) scheduler_.reset();
            else scheduler_.invalidate_history();
        }
        if (!scheduler_.admit(frame, now_ms)) {
            event.dropped = true;
            lower();
            return report(event);
        }
        gate_ = candidate;
        event.admitted = true;
        return report(event);
    }

    LoopEvent finish(const Frame& frame, double now_ms) {
        const int before = scheduler_.pending();
        LoopEvent event;
        event.presented = scheduler_.complete(frame, now_ms);
        // Out-of-order and stale completions do not retire a queue entry.
        event.dropped = !event.presented && scheduler_.pending() < before;
        if (event.dropped) lower();
        return report(event);
    }

private:
    LoopEvent report(LoopEvent event) const {
        event.multiplier = multiplier_;
        event.pending = scheduler_.pending();
        return event;
    }

    void lower() {
        if (multiplier_ > 1) --multiplier_;
    }

    Scheduler scheduler_;
    FrameGate gate_;
    int multiplier_ = 2;
};

}  // namespace opensli
