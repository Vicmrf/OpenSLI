#pragma once
#include "presentation_policy.hpp"
#include <cmath>

namespace opensli {

// Probe requests are queued on the present path. The measurement runs later,
// after native presentation has returned, and it does not present.
class AsyncProbes {
public:
    void request(const Scheduler& scheduler) {
        if (scheduler.probe_open()) ++queued_;
    }

    int queued() const { return queued_; }

    bool collect(Scheduler& scheduler, double processing) {
        if (queued_ < 1 || !scheduler.probe_open()) return false;
        --queued_;
        return scheduler.observe_probe(processing);
    }

private:
    int queued_ = 0;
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
