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

enum class PassFinish { Absent, OnTime, Late };
enum class EngineStop { None, Duplicate, Completed, Expired, Stale };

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
        return finish(frame, scheduler, now_ms) == PassFinish::OnTime;
    }

    // Head-only. Absent leaves the queue untouched. Late still removes the head.
    PassFinish finish(const Frame& frame, Scheduler& scheduler, double now_ms) {
        if (inflight_.empty() || !(inflight_.front().frame == frame)) return PassFinish::Absent;
        const bool on_time = scheduler.complete(frame, now_ms);
        inflight_.erase(inflight_.begin());
        if (!on_time) {
            remember_failed(frame);
            return PassFinish::Late;
        }
        remember_completed(frame);
        return PassFinish::OnTime;
    }

    int inflight() const { return static_cast<int>(inflight_.size()); }
    int failed_remembered() const { return static_cast<int>(failed_.size()); }
    int executions() const { return executions_; }
    void note_execution() { ++executions_; }

    bool was_completed(const Frame& frame) const {
        for (const auto& item : completed_) if (item == frame) return true;
        return false;
    }

    bool was_attempted(const Frame& frame) const {
        for (const auto& item : attempted_) if (item == frame) return true;
        return false;
    }

    void mark_attempt(const Frame& frame) { remember_attempt(frame); }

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
        remember_failed(frame);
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
        attempted_.clear();
        completed_.clear();
        high_id_ = -1;
        high_deadline_ = 0;
    }

    // Ids at or below the newest attempt stay rejected after the 32-entry record is gone.
    // The same id with a different deadline is a duplicate, not a new frame.
    EngineStop replay_stop(const Frame& frame) const {
        if (high_id_ < 0 || frame.id > high_id_) return EngineStop::None;
        if (frame.id == high_id_ && frame.deadline_ms != high_deadline_) return EngineStop::Duplicate;
        return EngineStop::Stale;
    }

    void remember_identity(const Frame& frame) {
        if (frame.id >= high_id_) {
            high_id_ = frame.id;
            high_deadline_ = frame.deadline_ms;
        }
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

    void remember_failed(const Frame& frame) {
        remember_capped(failed_, frame);
    }

    void remember_completed(const Frame& frame) {
        remember_capped(completed_, frame);
    }

    void remember_attempt(const Frame& frame) {
        remember_capped(attempted_, frame);
    }

    static void remember_capped(std::vector<Frame>& history, const Frame& frame) {
        for (const auto& item : history) if (item == frame) return;
        if (static_cast<int>(history.size()) >= kFailedHistory) history.erase(history.begin());
        history.push_back(frame);
    }

    static constexpr int kFailedHistory = 32;
    int executions_ = 0;
    int high_id_ = -1;
    double high_deadline_ = 0;
    std::vector<Inflight> inflight_;
    std::vector<Frame> failed_;
    std::vector<Frame> attempted_;
    std::vector<Frame> completed_;
};

struct EngineAttempt {
    int id = -1;
    int epoch = 0;
    double deadline_ms = 0;
    bool bound = false;
    bool admitted = false;
    bool remote_completed = false;
    bool fell_back = false;
    EngineStop stop = EngineStop::None;
};

inline bool attempt_matches(const EngineAttempt& attempt, const Frame& frame) {
    return attempt.bound && attempt.id == frame.id && attempt.epoch == frame.epoch && attempt.deadline_ms == frame.deadline_ms;
}

inline EngineAttempt attempt_engine_pass(PassList& passes, const Pass& pass, Scheduler& scheduler, double now_ms, bool remote_failed) {
    EngineAttempt attempt;
    const Frame frame{pass.id, pass.deadline_ms, pass.epoch};
    attempt.id = frame.id;
    attempt.epoch = frame.epoch;
    attempt.deadline_ms = frame.deadline_ms;
    attempt.bound = true;
    if (pass.epoch != scheduler.epoch()) {
        attempt.stop = EngineStop::Expired;
        return attempt;
    }
    if (passes.was_completed(frame)) {
        attempt.stop = EngineStop::Completed;
        return attempt;
    }
    if (passes.was_attempted(frame)) {
        attempt.stop = EngineStop::Duplicate;
        return attempt;
    }
    const EngineStop replay = passes.replay_stop(frame);
    if (replay != EngineStop::None) {
        attempt.stop = replay;
        return attempt;
    }
    passes.mark_attempt(frame);
    passes.remember_identity(frame);
    if (!passes.admit(pass, scheduler, now_ms)) {
        attempt.fell_back = pass.local_fallback && !passes.was_failed(frame);
        return attempt;
    }
    attempt.admitted = true;
    passes.note_execution();
    if (remote_failed) {
        attempt.fell_back = passes.fail(frame, scheduler);
        return attempt;
    }
    return attempt;
}

// Completion is a separate step from admission. The frame must be this attempt.
// A mismatch returns before either attempt or the queue changes. A late finish falls back once.
inline bool complete_engine_pass(PassList& passes, const Frame& frame, Scheduler& scheduler, double now_ms, EngineAttempt& attempt) {
    if (!attempt_matches(attempt, frame)) return false;
    if (!attempt.admitted || attempt.fell_back || attempt.remote_completed) return false;
    const PassFinish code = passes.finish(frame, scheduler, now_ms);
    if (code == PassFinish::OnTime) {
        attempt.remote_completed = true;
        return true;
    }
    if (code == PassFinish::Late) attempt.fell_back = true;
    return false;
}

}  // namespace opensli
