#pragma once
#include "presentation_policy.hpp"
#include <cmath>

namespace opensli {

// Probe requests are queued on the present path. The measurement is a fresh
// processing sample taken after native presentation returns. A request does not
// measure, and a sample from an older epoch is dropped.
class AsyncProbes {
public:
    static constexpr int kCap = 20;

    void align(const Scheduler& scheduler) {
        if (epoch_ != scheduler.epoch()) {
            queued_ = 0;
            collected_ = 0;
            epoch_ = scheduler.epoch();
        }
        // A re-armed window starts with an empty sample count. Follow it so a
        // later window in the same epoch can collect its own 20 samples.
        if (scheduler.probe_open() && scheduler.recovery_probes() < collected_)
            collected_ = scheduler.recovery_probes();
    }

    void request(const Scheduler& scheduler) {
        align(scheduler);
        if (!scheduler.probe_open() || queued_ >= kCap || collected_ >= kCap) return;
        ++queued_;
    }

    int queued() const { return queued_; }

    // True only for a request made in the scheduler's current epoch.
    bool due(const Scheduler& scheduler) const {
        return queued_ > 0 && collected_ < kCap && epoch_ == scheduler.epoch() && scheduler.probe_open();
    }

    bool collect(Scheduler& scheduler, double processing) {
        if (epoch_ != scheduler.epoch()) {
            align(scheduler);
            return false;
        }
        align(scheduler);
        if (queued_ < 1 || collected_ >= kCap || !scheduler.probe_open()) return false;
        // An invalid sample does not consume the queued request.
        if (!std::isfinite(processing) || processing < 0) return false;
        --queued_;
        if (!scheduler.observe_probe(processing)) return false;
        ++collected_;
        return true;
    }

private:
    int queued_ = 0;
    int collected_ = 0;
    int epoch_ = 0;
};

struct RecoveryRun {
    int frames = 0;
    int admitted = 0;
    int rejected = 0;
    int probes = 0;
    double estimate_before = 0;
    double estimate_after = 0;
    double transfer_p95 = 0;
    double present_p95 = 0;
    bool recovered = false;
};

struct MovingBudget {
    int frames = 0;
    int admitted = 0;
    int rejected = 0;
    int probes = 0;
    double estimate_before = 0;
    double estimate_after = 0;
    double transfer_p95 = 0;
    double process_p95 = 0;
    double present_p95 = 0;
    bool replaced = false;
};

// The moving-scene budget loop. `fresh_processing` is read only after the
// admission decision, which is where native presentation has already returned.
// It must not be a recycled path percentile. Transfer and present costs stay
// in the scheduler. Each window is capped at 20 probes, and a completed
// window must cool down before another window can open.
template <class Measure>
MovingBudget run_moving_budget(Scheduler& scheduler, int frames, double deadline_ms, Measure&& fresh_processing) {
    MovingBudget run;
    run.frames = frames;
    run.estimate_before = scheduler.estimate();
    AsyncProbes probes;
    for (int frame = 0; frame < frames; ++frame) {
        probes.align(scheduler);
        const Frame ticket{frame, deadline_ms, scheduler.epoch()};
        const double predicted = scheduler.estimate() * (static_cast<double>(scheduler.pending()) + 1.0);
        const bool estimate_blocks = !(0.0 + predicted <= deadline_ms);
        const bool admitted = scheduler.admit(ticket, 0);
        if (admitted) ++run.admitted;
        else ++run.rejected;
        if (!admitted && estimate_blocks) probes.request(scheduler);
        const double processing = fresh_processing(frame);
        if (admitted) scheduler.complete(ticket, 0);
        if (probes.due(scheduler) && probes.collect(scheduler, processing)) ++run.probes;
    }
    run.estimate_after = scheduler.estimate();
    run.transfer_p95 = scheduler.path_p95(0);
    run.process_p95 = scheduler.path_p95(1);
    run.present_p95 = scheduler.path_p95(2);
    run.replaced = scheduler.recovery_replaced();
    return run;
}

// Training observes a slow process. The live workload is faster. Probes of that
// live cost run only after each frame's admission decision. This is not a GPU present.
inline RecoveryRun simulate_recovering_workload(int frames, double deadline_ms) {
    RecoveryRun run;
    run.frames = frames;
    Scheduler scheduler(2, 1.0);
    for (int i = 0; i < 20; ++i) scheduler.observe(2, 40, 1);
    run.estimate_before = scheduler.estimate();
    AsyncProbes probes;
    const double live_process = 1;
    for (int frame = 0; frame < frames; ++frame) {
        const Frame ticket{frame, deadline_ms, scheduler.epoch()};
        const bool admitted = scheduler.admit(ticket, 0);
        if (!admitted) {
            ++run.rejected;
            probes.request(scheduler);
        } else {
            scheduler.complete(ticket, 1);
            scheduler.observe(2, live_process, 1);
            ++run.admitted;
        }
        if (probes.collect(scheduler, live_process)) ++run.probes;
    }
    run.estimate_after = scheduler.estimate();
    run.transfer_p95 = scheduler.path_p95(0);
    run.present_p95 = scheduler.path_p95(2);
    run.recovered = run.admitted > 0 && run.estimate_after < run.estimate_before && run.estimate_after <= deadline_ms;
    return run;
}

}  // namespace opensli
