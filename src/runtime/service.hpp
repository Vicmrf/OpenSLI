#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <stdexcept>

namespace opensli {

enum class JobClass { Presentation, Inference };
enum class AdmitCode { Ok, Yield, Cancelled, OverBudget, Full };

struct Budget {
    double frame_ms = 0;
    uint64_t bytes = 0;
};

struct Task {
    JobClass kind = JobClass::Inference;
    double estimate_ms = 0;
    uint64_t bytes = 0;
    int id = 0;
};

struct ServiceJob {
    int finished = 0;
    bool admitted = false;
    bool completed = false;
    bool cancelled = false;
    bool preempted = false;
    bool over_budget = false;
};

// Presentation work is always selected before inference.
// Inference runs only when the remaining frame budget can hold the whole chunk.
class ServiceQueue {
public:
    static constexpr int kCapacity = 8;

    explicit ServiceQueue(Budget budget) : budget_(budget) {
        if (!std::isfinite(budget.frame_ms) || budget.frame_ms < 0) throw std::invalid_argument("invalid budget");
    }

    // Call once when a fresh slice of measured idle time becomes available.
    void begin_frame(Budget remaining) {
        if (!std::isfinite(remaining.frame_ms) || remaining.frame_ms < 0)
            throw std::invalid_argument("invalid remaining budget");
        budget_ = remaining;
        used_ms_ = 0;
        used_bytes_ = 0;
        release_admissions();
    }

    void cancel() {
        cancelled_ = true;
        release_admissions();
    }
    bool cancelled() const { return cancelled_; }

    // Drops one queued inference task. Presentation work is left in place.
    bool cancel_inference(int id) {
        for (auto it = infer_.begin(); it != infer_.end(); ++it) {
            if (it->id == id) {
                infer_.erase(it);
                return true;
            }
        }
        return false;
    }

    // Presentation needs the machine. Queued inference is reclaimed and is not a success.
    int reclaim_inference() {
        const int dropped = static_cast<int>(infer_.size());
        infer_.clear();
        return dropped;
    }

    // Model capacity is resident storage. begin_frame renews time only.
    // Shrinking below the reservations already held marks those admissions stale.
    void set_model_capacity(uint64_t bytes) {
        model_bytes_ = bytes;
        residency_stale_ = resident_ > model_bytes_;
    }
    uint64_t model_capacity() const { return model_bytes_; }
    uint64_t resident_bytes() const { return resident_; }
    void release_resident(uint64_t bytes) {
        resident_ = bytes >= resident_ ? 0 : resident_ - bytes;
        // Staleness follows current state: once resident bytes fit again, an
        // admitted job is no longer rejected for the old capacity.
        residency_stale_ = resident_ > model_bytes_;
    }

    AdmitCode push(const Task& task) {
        if (cancelled_) return AdmitCode::Cancelled;
        if (!std::isfinite(task.estimate_ms) || task.estimate_ms < 0) throw std::invalid_argument("invalid task");
        auto& queue = task.kind == JobClass::Presentation ? present_ : infer_;
        if (static_cast<int>(queue.size()) >= kCapacity) return AdmitCode::Full;
        queue.push_back(task);
        return AdmitCode::Ok;
    }

    AdmitCode next(Task& out) {
        if (cancelled_) return AdmitCode::Cancelled;
        if (!present_.empty()) {
            const Task task = present_.front();
            present_.pop_front();
            out = task;
            return AdmitCode::Ok;
        }
        if (infer_.empty()) return AdmitCode::Yield;
        if (static_cast<int>(admitted_.size()) >= kCapacity) return AdmitCode::Full;
        const Task task = infer_.front();
        const bool time_over = used_ms_ + task.estimate_ms > budget_.frame_ms;
        const bool frame_over = used_bytes_ > budget_.bytes || task.bytes > budget_.bytes - used_bytes_;
        const bool model_over = resident_ > model_bytes_ || task.bytes > model_bytes_ - resident_;
        if (time_over || frame_over || model_over) return AdmitCode::OverBudget;
        infer_.pop_front();
        used_ms_ += task.estimate_ms;
        used_bytes_ += task.bytes;
        resident_ += task.bytes;
        admitted_.push_back(Admission{task.id, task.estimate_ms, task.bytes, task.kind});
        out = task;
        return AdmitCode::Ok;
    }

    int pending_admissions() const { return static_cast<int>(admitted_.size()); }

    // Runs one inference task that next() already admitted. Budget, cancellation, and
    // presentation priority are checked before the work callback. A stopped job is not a completion.
    template <class Hook>
    ServiceJob execute(const Task& task, int chunks, const std::atomic<bool>* cancel, Hook&& between) {
        ServiceJob job;
        if (task.kind != JobClass::Inference || chunks < 1) return job;
        const bool cancel_now = cancelled_ || (cancel && cancel->load());
        if (!take_admission(task)) {
            if (cancel_now) job.cancelled = true;
            return job;
        }
        // Releasing an unused reservation for a non-budget reason (cancel or
        // preemption) re-evaluates staleness from current state, so a remaining
        // admitted job that now fits can still run. An over-budget rejection
        // keeps the stale set rejected until it has fully drained.
        auto release_unused = [&]() {
            release_reservation(task);
            residency_stale_ = resident_ > model_bytes_;
        };
        auto release_rejected = [&]() {
            release_reservation(task);
            residency_stale_ = !admitted_.empty() || resident_ > model_bytes_;
        };
        if (cancel_now) {
            release_unused();
            job.cancelled = true;
            return job;
        }
        if (!present_.empty()) {
            release_unused();
            job.preempted = true;
            return job;
        }
        // Capacity may have shrunk since next(). The whole unused set is rejected
        // before any callback, and each rejection returns its reservation.
        if (residency_stale_ || resident_ > model_bytes_ || !chunk_fits(task, false)) {
            release_rejected();
            job.over_budget = true;
            return job;
        }
        job.admitted = true;
        for (int step = 0; step < chunks; ++step) {
            if (cancelled_ || (cancel && cancel->load())) {
                job.cancelled = true;
                if (step == 0) release_unused();
                return job;
            }
            if (!present_.empty()) {
                job.preempted = true;
                if (step == 0) release_unused();
                return job;
            }
            if (resident_ > model_bytes_ || !chunk_fits(task, step > 0)) {
                job.over_budget = true;
                if (step == 0) release_rejected();
                return job;
            }
            if (step > 0) {
                used_ms_ += task.estimate_ms;
                used_bytes_ += task.bytes;
                resident_ += task.bytes;
            }
            between(step);
            ++job.finished;
        }
        job.completed = job.finished == chunks;
        return job;
    }

private:
    struct Admission {
        int id = 0;
        double estimate_ms = 0;
        uint64_t bytes = 0;
        JobClass kind = JobClass::Inference;
    };

    void release_reservation(const Task& task) {
        release_resident(task.bytes);
        used_bytes_ = task.bytes >= used_bytes_ ? 0 : used_bytes_ - task.bytes;
        if (task.estimate_ms >= used_ms_) used_ms_ = 0;
        else used_ms_ -= task.estimate_ms;
    }

    void release_admissions() {
        for (const auto& item : admitted_) {
            release_resident(item.bytes);
            used_bytes_ = item.bytes >= used_bytes_ ? 0 : used_bytes_ - item.bytes;
            if (item.estimate_ms >= used_ms_) used_ms_ = 0;
            else used_ms_ -= item.estimate_ms;
        }
        admitted_.clear();
        residency_stale_ = resident_ > model_bytes_;
    }

    bool take_admission(const Task& task) {
        for (auto it = admitted_.begin(); it != admitted_.end(); ++it) {
            if (it->id == task.id && it->kind == task.kind && it->bytes == task.bytes && it->estimate_ms == task.estimate_ms) {
                admitted_.erase(it);
                return true;
            }
        }
        return false;
    }

    bool chunk_fits(const Task& task, bool extra) const {
        if (!extra) {
            return !(task.estimate_ms > budget_.frame_ms || task.bytes > budget_.bytes || task.bytes > model_bytes_);
        }
        const bool time_over = used_ms_ + task.estimate_ms > budget_.frame_ms;
        const bool frame_over = used_bytes_ > budget_.bytes || task.bytes > budget_.bytes - used_bytes_;
        const bool model_over = resident_ > model_bytes_ || task.bytes > model_bytes_ - resident_;
        return !(time_over || frame_over || model_over);
    }

    Budget budget_;
    double used_ms_ = 0;
    uint64_t used_bytes_ = 0;
    uint64_t model_bytes_ = UINT64_MAX;
    uint64_t resident_ = 0;
    bool residency_stale_ = false;
    bool cancelled_ = false;
    std::deque<Admission> admitted_;
    std::deque<Task> present_;
    std::deque<Task> infer_;
};

// Cooperative chunks. A set cancel flag stops the remaining chunks and does not count them as finished.
inline int service_chunks(int count, const std::atomic<bool>* cancel) {
    int done = 0;
    if (count < 0) return 0;
    for (int i = 0; i < count; ++i) {
        if (cancel && cancel->load()) break;
        ++done;
    }
    return done;
}

}  // namespace opensli
