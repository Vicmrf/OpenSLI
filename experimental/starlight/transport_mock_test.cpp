// Phase 4 (mock backend) and Phase 5 (per-job records). No real device pair
// exists in this pass, so every transport result here is a deterministic
// CPU simulation of the mock backend, not a transport measurement. Failure
// modes stay visible in the records; nothing is averaged into a Scheduler.
#include "transport_mock.hpp"
#include <iostream>

using namespace lighting_transport;
using namespace lighting_jobs;

static int checks = 0;
#define CHECK(x)                                                \
    do {                                                        \
        ++checks;                                               \
        if (!(x)) {                                             \
            std::cerr << "Failed line " << __LINE__ << ": " #x "\n"; \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    // No real pair: closed, no jobs, no timings.
    {
        MockTransport closed({"", ""}, MockMode::Ok);
        CHECK(!closed.open() && closed.roundtrip(96, 96, 0) == Status::Closed && closed.records().empty());
        MockTransport same({"pci:0000:01:00.0", "pci:0000:01:00.0"}, MockMode::Ok);
        CHECK(!same.open() && same.roundtrip(96, 96, 0) == Status::Closed && same.records().empty());
        const Summary empty = summarize(closed.records());
        CHECK(empty.jobs == 0 && empty.timeout_rate == 0 && empty.p95_ms == 0);
    }

    // Happy path on a distinct mock pair, with per-job records.
    {
        MockTransport mock({"pci:0000:01:00.0", "pci:0000:65:00.0"}, MockMode::Ok);
        CHECK(mock.open());
        for (int i = 0; i < 4; ++i) CHECK(mock.roundtrip(96, 96, i * 10.0) == Status::Ok);
        const auto& records = mock.records();
        CHECK(records.size() == 4 && records[0].request_id == 1 && records[3].request_id == 4);
        CHECK(records[0].queue_wait_ms() == 0.5 && records[0].cycle_ms() == 2 && records[0].age_ms(5) == 5);
        CHECK(records[0].input_bytes == 96 && records[0].output_bytes == 96 && records[0].accepted_samples == 1);
        const Summary summary = summarize(records);
        CHECK(summary.jobs == 4 && summary.completed == 4 && summary.timeouts == 0 && summary.timeout_rate == 0);
        CHECK(summary.p50_ms == 2 && summary.p95_ms == 2 && summary.p99_ms == 2);
        CHECK(summary.input_bytes == 384 && summary.memory_peak_bytes == 192);
    }

    // Failure modes are recorded as their own outcomes, never as successes.
    {
        MockTransport integrity({"a", "b"}, MockMode::IntegrityFailure);
        CHECK(integrity.roundtrip(32, 32, 0) == Status::Integrity);
        CHECK(integrity.records()[0].outcome == Outcome::Failed && summarize(integrity.records()).completed == 0);

        MockTransport timeout({"a", "b"}, MockMode::Timeout);
        CHECK(timeout.roundtrip(32, 32, 0) == Status::Timeout && timeout.roundtrip(32, 32, 20) == Status::Timeout);
        const Summary timed = summarize(timeout.records());
        CHECK(timed.jobs == 2 && timed.timeouts == 2 && timed.timeout_rate == 1 && timed.completed == 0 && timed.p95_ms == 0);

        MockTransport removed({"a", "b"}, MockMode::DeviceRemoved);
        CHECK(removed.roundtrip(32, 32, 0) == Status::Removed && removed.records()[0].outcome == Outcome::Failed);

        MockTransport reordered({"a", "b"}, MockMode::OutOfOrder);
        CHECK(reordered.roundtrip(32, 32, 0) == Status::Reordered && reordered.records()[0].outcome == Outcome::Dropped);
    }

    // Percentile ranks over known completed cycles.
    {
        std::vector<JobRecord> records;
        for (int i = 1; i <= 20; ++i) {
            JobRecord record;
            record.request_id = static_cast<std::uint64_t>(i);
            record.submit_ms = 0;
            record.dequeue_ms = 0;
            record.finish_ms = i;  // cycles 1..20 ms
            record.outcome = Outcome::Completed;
            records.push_back(record);
        }
        records[0].outcome = Outcome::Timeout;  // one timeout among 20 jobs
        const Summary summary = summarize(records);
        CHECK(summary.jobs == 20 && summary.completed == 19 && summary.timeouts == 1 && summary.timeout_rate == 0.05);
        CHECK(summary.p50_ms == 11 && summary.p95_ms == 20 && summary.p99_ms == 20);
    }

    std::cout << "PASS " << checks << " mock-transport and job-record CPU checks. Synthetic only.\n";
    return 0;
}
