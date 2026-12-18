#pragma once
// Per-job records for the offline lighting experiment (Phase 5).
// This module is measurement bookkeeping only. It never touches a Scheduler:
// benchmark averages and these summaries must not be sent to
// Scheduler::observe. Only real, per-cycle completed observations may train
// admission, and that decision lives with the caller.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lighting_jobs {

enum class Outcome { Completed, Timeout, Dropped, Failed, Rejected };

struct JobRecord {
    std::uint64_t request_id = 0;
    int frame = -1;              // originating frame
    std::uint64_t generation = 0;
    std::uint64_t revision = 0;  // snapshot (material/light) revision
    double submit_ms = 0;
    double dequeue_ms = 0;       // stage timestamp: left the queue
    double finish_ms = 0;        // stage timestamp: completed or gave up
    std::uint64_t input_bytes = 0;
    std::uint64_t output_bytes = 0;
    Outcome outcome = Outcome::Rejected;
    int accepted_samples = 0;
    std::uint64_t memory_peak_bytes = 0;

    double queue_wait_ms() const { return dequeue_ms - submit_ms; }
    double cycle_ms() const { return finish_ms - submit_ms; }
    double age_ms(double now_ms) const { return now_ms - submit_ms; }
};

struct Summary {
    std::size_t jobs = 0;
    std::size_t completed = 0;
    std::size_t timeouts = 0;
    double timeout_rate = 0;  // timeouts / jobs, 0 when no jobs
    double p50_ms = 0;        // whole-cycle percentiles of completed jobs only
    double p95_ms = 0;
    double p99_ms = 0;
    std::uint64_t input_bytes = 0;
    std::uint64_t output_bytes = 0;
    std::uint64_t memory_peak_bytes = 0;
};

// Same rank rule as the presentation scheduler: ordered[ceil(p*n)-1].
inline double percentile(std::vector<double> values, double p) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const auto index = static_cast<std::size_t>(std::ceil(p * static_cast<double>(values.size()))) - 1;
    return values[index];
}

inline Summary summarize(const std::vector<JobRecord>& records) {
    Summary out;
    out.jobs = records.size();
    std::vector<double> cycles;
    for (const auto& record : records) {
        out.input_bytes += record.input_bytes;
        out.output_bytes += record.output_bytes;
        out.memory_peak_bytes = std::max(out.memory_peak_bytes, record.memory_peak_bytes);
        if (record.outcome == Outcome::Timeout) ++out.timeouts;
        if (record.outcome == Outcome::Completed) {
            ++out.completed;
            cycles.push_back(record.cycle_ms());
        }
    }
    out.timeout_rate = out.jobs ? static_cast<double>(out.timeouts) / static_cast<double>(out.jobs) : 0;
    out.p50_ms = percentile(cycles, 0.50);
    out.p95_ms = percentile(cycles, 0.95);
    out.p99_ms = percentile(cycles, 0.99);
    return out;
}

}  // namespace lighting_jobs
