#pragma once
#include "../runtime/presentation_policy.hpp"
#include "../net/session.hpp"
#include <vector>
#include <cstdint>

namespace opensli {

struct ResourceUse {
    int resource = 0;
    bool write = false;
};

struct Pass {
    int id = 0;
    int epoch = 0;
    double deadline_ms = 0;
    // Engine declarations. Missing evidence always keeps the pass local.
    bool supported = false;
    bool local_fallback = false;
    bool history_safe = false;
    bool asynchronous = false;
    bool inputs_ready = false;
    uint64_t output_bytes = 0;
    uint64_t output_budget = 0;
    double local_p95_ms = 0;
    std::vector<ResourceUse> uses;
};

// In-flight render passes. Admission requires a hazard-free resource set and a
// passing presentation-scheduler decision. Measured timing lives in Scheduler.
class PassList {
public:
    bool admit(const Pass& pass, Scheduler& scheduler, double now_ms) {
        // The scheduler's sample includes transfers, execution, composition and
        // the configured safety margin. Use one scheduler per measured path.
        if (!pass.supported || !pass.local_fallback || !pass.history_safe ||
            !pass.asynchronous || !pass.inputs_ready || pass.uses.empty() ||
            !pass.output_bytes || pass.output_bytes > pass.output_budget ||
            !offload_has_advantage(scheduler.estimate(), pass.local_p95_ms) ||
            hazard(pass)) return false;
        for (const auto& use : pass.uses) if (use.resource < 0) return false;
        Frame frame{pass.id, pass.deadline_ms, pass.epoch};
        if (!scheduler.admit(frame, now_ms, pass.supported)) return false;
        inflight_.push_back(Inflight{pass, frame});
        return true;
    }

    // Drops the oldest pass when it matches. Returns whether completion was on time.
    bool release(const Frame& frame, Scheduler& scheduler, double now_ms) {
        if (inflight_.empty() || !(inflight_.front().frame == frame)) return false;
        const bool on_time = scheduler.complete(frame, now_ms);
        inflight_.erase(inflight_.begin());
        return on_time;
    }

    int inflight() const { return static_cast<int>(inflight_.size()); }

    // A failed pass in any queue position releases its hazards and is not a completion.
    // A second call for the same frame returns false so the local fallback runs once.
    bool fail(const Frame& frame, Scheduler& scheduler) {
        if (was_failed(frame)) return false;
        auto it = inflight_.begin();
        for (; it != inflight_.end(); ++it) {
            if (it->frame == frame) break;
        }
        if (it == inflight_.end()) return false;
        if (!scheduler.drop(frame)) return false;
        inflight_.erase(it);
        failed_.push_back(frame);
        return true;
    }

    bool was_failed(const Frame& frame) const {
        for (const auto& item : failed_) if (item == frame) return true;
        return false;
    }

    void reset_epoch(Scheduler& scheduler) {
        scheduler.invalidate_history();
        inflight_.clear();
        failed_.clear();
    }

private:
    struct Inflight {
        Pass pass;
        Frame frame;
    };

    bool hazard(const Pass& pass) const {
        for (const auto& flight : inflight_) {
            for (const auto& existing : flight.pass.uses) {
                for (const auto& requested : pass.uses) {
                    if (existing.resource == requested.resource && (existing.write || requested.write)) return true;
                }
            }
        }
        return false;
    }

    std::vector<Inflight> inflight_;
    std::vector<Frame> failed_;
};

struct EngineAttempt {
    bool admitted = false;
    bool remote_completed = false;
    bool fell_back = false;
};

inline EngineAttempt attempt_engine_pass(PassList& passes, const Pass& pass, Scheduler& scheduler, double now_ms, bool remote_failed) {
    EngineAttempt attempt;
    const Frame frame{pass.id, pass.deadline_ms, pass.epoch};
    if (!passes.admit(pass, scheduler, now_ms)) {
        attempt.fell_back = pass.local_fallback && !passes.was_failed(frame);
        return attempt;
    }
    attempt.admitted = true;
    if (remote_failed) {
        attempt.fell_back = passes.fail(frame, scheduler);
        return attempt;
    }
    return attempt;
}

// Completion is a separate step from admission. A pass that was not admitted, or that already fell back, stays incomplete.
inline bool complete_engine_pass(PassList& passes, const Frame& frame, Scheduler& scheduler, double now_ms, EngineAttempt& attempt) {
    if (!attempt.admitted || attempt.fell_back || attempt.remote_completed) return false;
    if (!passes.release(frame, scheduler, now_ms)) return false;
    attempt.remote_completed = true;
    return true;
}

}  // namespace opensli
