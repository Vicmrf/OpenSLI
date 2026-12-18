#pragma once
#include <cstdint>
#include <string>

namespace opensli {

// Simulated compact jobs and a secondary presentation path.
// A simulated present is not a measurement from the RTX 5080.
struct CompactBenchmark {
    int jobs = 0;
    int completed = 0;
    int cancelled = 0;
    int secondary_presents = 0;
    uint64_t completed_bytes = 0;
    double service_ms = 0;
    bool secondary_simulated = true;
    bool hardware_present = false;
    std::string note;
};

inline CompactBenchmark simulate_compact(int jobs, uint64_t bytes, double estimate_ms, int cancel_after, bool secondary_requested,
                                        bool secondary_attached) {
    CompactBenchmark report;
    report.jobs = jobs < 0 ? 0 : jobs;
    report.secondary_simulated = true;
    report.hardware_present = false;
    report.note = secondary_attached
                      ? "A second adapter record is present. Presentation stays simulated until that path is measured."
                      : "No second adapter is attached. Secondary presentation stays simulated.";
    if (!(estimate_ms >= 0)) return report;
    const int stop = cancel_after < 0 ? 0 : cancel_after;
    for (int i = 0; i < report.jobs; ++i) {
        if (i >= stop) {
            ++report.cancelled;
            continue;
        }
        ++report.completed;
        report.completed_bytes += bytes;
        report.service_ms += estimate_ms;
        if (secondary_requested) ++report.secondary_presents;
    }
    return report;
}

}  // namespace opensli
