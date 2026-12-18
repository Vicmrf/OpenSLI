#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <vector>

// Deadline admission for the presentation runtime.
// Port of experimental/presentation_policy.py. The policy does not own a GPU,
// a queue, or a clock. Callers pass monotonic timestamps in milliseconds.
namespace opensli {

struct Frame {
    int id = 0;
    double deadline_ms = 0;
    int epoch = 0;
    bool operator==(const Frame& other) const {
        return id == other.id && deadline_ms == other.deadline_ms && epoch == other.epoch;
    }
};

class Scheduler {
public:
    Scheduler(int capacity = 3, double margin_ms = 1.0)
        : capacity_(capacity), margin_(margin_ms) {
        if (capacity != 2 && capacity != 3) throw std::invalid_argument("invalid configuration");
        if (!std::isfinite(margin_ms) || margin_ms < 0) throw std::invalid_argument("invalid configuration");
    }

    // A cut invalidates queued work, but the same path still has valid timings.
    void invalidate_history() {
        ++epoch_;
        pending_.clear();
        last_id_ = -1;
        rejection_streak_ = 0;
        recovery_probes_ = 0;
        recovery_replaced_ = false;
        probe_cooldown_ = 0;
        close_partial_probe();
    }

    void reset() {
        invalidate_history();
        samples_.clear();
        for (auto& path : paths_) path.clear();
    }

    // transfer, processing and composition are per-path milliseconds for one completed frame.
    void observe(double transfer, double processing, double composition) {
        const double parts[3] = {transfer, processing, composition};
        for (double value : parts) {
            if (!std::isfinite(value) || value < 0) throw std::invalid_argument("invalid timing");
        }
        push_capped(samples_, transfer + processing + composition);
        for (int i = 0; i < 3; ++i) push_capped(paths_[i], parts[i]);
    }

    // Conservative until 20 samples exist: infinity, so admit() fails closed.
    double estimate() const {
        if (samples_.size() < 20) return std::numeric_limits<double>::infinity();
        return rank95(samples_) + margin_;
    }

    // Per-path 95th percentile with the same rank statistic as estimate(), without margin.
    double path_p95(int path) const {
        if (path < 0 || path > 2) throw std::invalid_argument("invalid path");
        if (paths_[path].size() < 20) return std::numeric_limits<double>::infinity();
        return rank95(paths_[path]);
    }

    bool admit(const Frame& frame, double now_ms, bool supported = true) {
        if (!supported || frame.epoch != epoch_ || frame.id <= last_id_) return false;
        if (!std::isfinite(now_ms) || !std::isfinite(frame.deadline_ms)) return false;
        if (static_cast<int>(pending_.size()) >= capacity_) return false;
        const double predicted = estimate() * (static_cast<double>(pending_.size()) + 1.0);
        if (now_ms + predicted > frame.deadline_ms) {
            note_estimate_rejection();
            return false;
        }
        rejection_streak_ = 0;
        // A presentable frame pauses collection. Samples already taken stay, so a later
        // rejection streak can finish the same 20-probe window.
        if (probe_open_) probe_open_ = false;
        pending_.push_back(frame);
        last_id_ = frame.id;
        return true;
    }

    // Removes the frame when it is the queue head. A late head is still removed.
    bool complete(const Frame& frame, double now_ms) {
        if (pending_.empty() || !(pending_.front() == frame)) return false;
        pending_.erase(pending_.begin());
        return std::isfinite(now_ms) && now_ms <= frame.deadline_ms && frame.epoch == epoch_;
    }

    // Removes one pending frame in any position. This is not a completion and does not reorder the rest.
    bool drop(const Frame& frame) {
        if (frame.epoch != epoch_) return false;
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (*it == frame) {
                pending_.erase(it);
                return true;
            }
        }
        return false;
    }

    int epoch() const { return epoch_; }
    int pending() const { return static_cast<int>(pending_.size()); }
    int capacity() const { return capacity_; }
    int sample_count() const { return static_cast<int>(samples_.size()); }
    bool probe_open() const { return probe_open_; }
    bool recovery_replaced() const { return recovery_replaced_; }
    int recovery_probes() const { return recovery_probes_; }

    // A processing-only sample. Call it after native presentation has returned.
    // Transfer and composition stay the measured path costs. Twenty probes replace
    // the processing window and rebuild the full-cycle samples from those preserved costs.
    bool observe_probe(double processing) {
        if (!probe_open_ || probe_samples_.size() >= static_cast<size_t>(kProbeCap)) return false;
        if (!std::isfinite(processing) || processing < 0) throw std::invalid_argument("invalid timing");
        probe_samples_.push_back(processing);
        recovery_probes_ = static_cast<int>(probe_samples_.size());
        if (static_cast<int>(probe_samples_.size()) == kProbeCap) commit_probe_window();
        return true;
    }

private:
    void note_estimate_rejection() {
        ++rejection_streak_;
        if (probe_open_) return;
        // After a completed window, a bounded cooldown must elapse before a
        // fresh rejection streak can arm another window. This re-arms recovery
        // when the scene later speeds up, without flooding probes: at most one
        // 20-sample window per cooldown + streak + window rejections.
        if (probe_cooldown_ > 0) {
            if (--probe_cooldown_ == 0) rejection_streak_ = 0;
            return;
        }
        if (rejection_streak_ >= kRejectionStreak &&
            probe_samples_.size() < static_cast<size_t>(kProbeCap)) {
            probe_open_ = true;
            if (probe_samples_.empty()) recovery_probes_ = 0;
        }
    }

    void close_partial_probe() {
        probe_open_ = false;
        probe_samples_.clear();
        recovery_probes_ = 0;
    }

    static std::vector<double> tail20(const std::vector<double>& values) {
        if (values.size() < static_cast<size_t>(kProbeCap)) return {};
        return std::vector<double>(values.end() - kProbeCap, values.end());
    }

    void commit_probe_window() {
        const std::vector<double> transfer = tail20(paths_[0]);
        const std::vector<double> present = tail20(paths_[2]);
        if (transfer.size() != static_cast<size_t>(kProbeCap) || present.size() != static_cast<size_t>(kProbeCap)) {
            close_partial_probe();
            return;
        }
        paths_[0] = transfer;
        paths_[1] = probe_samples_;
        paths_[2] = present;
        samples_.resize(static_cast<size_t>(kProbeCap));
        for (int i = 0; i < kProbeCap; ++i)
            samples_[static_cast<size_t>(i)] = transfer[static_cast<size_t>(i)] + probe_samples_[static_cast<size_t>(i)] +
                                               present[static_cast<size_t>(i)];
        probe_samples_.clear();
        probe_open_ = false;
        recovery_replaced_ = true;
        recovery_probes_ = kProbeCap;
        // Whether this window recovered or stayed slow, the next window needs
        // a cooldown plus a fresh rejection streak before it can open.
        probe_cooldown_ = kProbeCooldownRejections;
        rejection_streak_ = 0;
    }

    static constexpr int kRejectionStreak = 8;
    static constexpr int kProbeCooldownRejections = 32;
    static constexpr int kProbeCap = 20;
    static void push_capped(std::vector<double>& samples, double value) {
        samples.push_back(value);
        if (samples.size() > 120) samples.erase(samples.begin());
    }

    // Matches the Python reference: ordered[ceil(0.95 * n) - 1].
    static double rank95(const std::vector<double>& samples) {
        auto ordered = samples;
        std::sort(ordered.begin(), ordered.end());
        const auto index = static_cast<size_t>(std::ceil(0.95 * static_cast<double>(ordered.size()))) - 1;
        return ordered[index];
    }

    int capacity_;
    double margin_;
    std::vector<Frame> pending_;
    int epoch_ = 0;
    int last_id_ = -1;
    int rejection_streak_ = 0;
    int recovery_probes_ = 0;
    bool probe_open_ = false;
    int probe_cooldown_ = 0;
    bool recovery_replaced_ = false;
    std::vector<double> samples_;
    std::vector<double> paths_[3];
    std::vector<double> probe_samples_;
};

}  // namespace opensli
