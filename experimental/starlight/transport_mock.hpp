#pragma once
// Mock transport backend for the offline lighting experiment (Phase 4).
// Design under test: two independently identified devices, reusable staging
// slots, directional fences, staged copies compared with shared heaps. Every
// mode stays closed until identity, integrity, and route checks pass, and a
// successful shared handle would never by itself claim peer DMA.
// No real device pair exists in this pass, so this backend only simulates
// outcomes deterministically. It produces per-job records (Phase 5); it is
// not a transport measurement and its synthetic cycles are never fed to a
// Scheduler.
#include <cstdint>
#include <string>
#include <vector>
#include "job_records.hpp"

namespace lighting_transport {

enum class MockMode { Ok, IntegrityFailure, Timeout, DeviceRemoved, OutOfOrder };
enum class Status { Ok, Closed, Integrity, Timeout, Removed, Reordered };

struct DevicePair {
    std::string primary_id;    // canonical identity of device A
    std::string secondary_id;  // canonical identity of device B
};

inline bool pair_valid(const DevicePair& pair) {
    return !pair.primary_id.empty() && !pair.secondary_id.empty() && pair.primary_id != pair.secondary_id;
}

class MockTransport {
public:
    MockTransport(DevicePair pair, MockMode mode) : pair_(pair), mode_(mode) {}

    // Closed when the pair is absent or not distinct. No job is recorded and
    // no timing exists in that state: failure is reported, not averaged away.
    bool open() const { return pair_valid(pair_); }
    const char* closed_reason() const {
        return open() ? "" : "device pair absent or not distinct; transport stays closed";
    }

    Status roundtrip(std::uint64_t input_bytes, std::uint64_t output_bytes, double now_ms) {
        if (!open()) return Status::Closed;
        lighting_jobs::JobRecord record;
        record.request_id = next_id_++;
        record.frame = static_cast<int>(record.request_id);
        record.generation = 1;
        record.submit_ms = now_ms;
        record.dequeue_ms = now_ms + 0.5;
        record.input_bytes = input_bytes;
        record.output_bytes = output_bytes;
        record.memory_peak_bytes = input_bytes + output_bytes;
        switch (mode_) {
            case MockMode::Ok:
                record.finish_ms = now_ms + 2.0;
                record.outcome = lighting_jobs::Outcome::Completed;
                record.accepted_samples = 1;
                records_.push_back(record);
                return Status::Ok;
            case MockMode::IntegrityFailure:
                record.finish_ms = now_ms + 2.0;
                record.outcome = lighting_jobs::Outcome::Failed;
                records_.push_back(record);
                return Status::Integrity;
            case MockMode::Timeout:
                record.finish_ms = now_ms + 10.0;
                record.outcome = lighting_jobs::Outcome::Timeout;
                records_.push_back(record);
                return Status::Timeout;
            case MockMode::DeviceRemoved:
                record.finish_ms = now_ms + 1.0;
                record.outcome = lighting_jobs::Outcome::Failed;
                records_.push_back(record);
                return Status::Removed;
            case MockMode::OutOfOrder:
                record.finish_ms = now_ms + 2.0;
                record.outcome = lighting_jobs::Outcome::Dropped;
                records_.push_back(record);
                return Status::Reordered;
        }
        return Status::Closed;
    }

    const std::vector<lighting_jobs::JobRecord>& records() const { return records_; }

private:
    DevicePair pair_;
    MockMode mode_;
    std::uint64_t next_id_ = 1;
    std::vector<lighting_jobs::JobRecord> records_;
};

}  // namespace lighting_transport
