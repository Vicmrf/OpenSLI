#include "../vk/paths.hpp"
#include "../transport/probe.hpp"
#include <iostream>
#include <stdexcept>
#include <set>

int main(int argc, char**) try {
    // CTest forces two logical devices on one adapter. With an extra argument
    // exercise the first available pair (including mixed software drivers).
    for (uint32_t limit : {1u, 2u, 3u}) {
        const auto report = opensli::measure_transports(limit, argc == 1);
        std::cout << opensli::format_transport_report(report);
        if (!report.error.empty() || report.limit != limit) throw std::runtime_error("probe failed");
        std::set<std::string> seen;
        bool unavailable = false, peer = false;
        for (const auto& row : report.paths) {
            if (row.name == "peer") {
                if (row.has_time || row.supported) throw std::runtime_error("unexpected peer timing");
                peer = true;
                continue;
            }
            if (row.name == "shared-host" && !row.supported && !row.has_time) {
                unavailable = true;
                continue;
            }
            if (!row.supported || !row.has_time || !row.integrity || row.samples != 7 ||
                row.peak_in_flight != limit || (argc == 1 && !row.same_adapter) ||
                row.pattern != opensli::kTransportPattern ||
                !(row.median_ms >= 0 && row.median_ms <= row.p95_ms && row.p95_ms <= row.p99_ms))
                throw std::runtime_error("invalid transport row");
            seen.insert(row.name + row.direction + std::to_string(row.bytes));
        }
        if (!peer || seen.size() != (unavailable ? 4u : 8u)) throw std::runtime_error("missing path");
    }
    return 0;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << "\n";
    return 1;
}
