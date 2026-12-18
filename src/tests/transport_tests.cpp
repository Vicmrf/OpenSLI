#include "../vk/paths.hpp"
#include "../transport/probe.hpp"
#include <iostream>
#include <stdexcept>
#include <set>
#include <chrono>
#include <thread>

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
    // Offscreen Vulkan sharpen with a test sink. The sink returns a zero
    // submit duration while the surrounding wait must still appear in totals.
    std::vector<uint32_t> source(16 * 16, 0xff202020u);
    source[8 * 16 + 8] = 0xff808080u;
    constexpr int count = 21;
    int seen_native = 0, seen_filtered = 0;
    auto sink = [&](const std::vector<uint32_t>& image, const opensli::AdapterId& id) {
        if (image.size() != source.size() || id == opensli::AdapterId{}) throw std::runtime_error("invalid source");
        if (image == source) ++seen_native;
        else {
            if (image[8 * 16 + 8] <= source[8 * 16 + 8] || image.front() != source.front())
                throw std::runtime_error("invalid sharpened pixels");
            ++seen_filtered;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return 0.0;
    };
    const auto cycles = opensli::measure_cycles(source, 16, 16, count, 0, sink);
    if (seen_native != 2 * count + 1 || seen_filtered != count + 1 ||
        cycles.native_total.frames != count || cycles.primary_total.frames != count ||
        cycles.native_total.median_ms < 1 || cycles.primary_total.median_ms < 1 ||
        cycles.primary_present.median_ms != 0 || cycles.predicted_fallback != count ||
        cycles.native_late != count || cycles.processed_on_time || cycles.processed_late)
        throw std::runtime_error("invalid full-cycle or fallback accounting");
    seen_native = seen_filtered = 0;
    const auto roomy = opensli::measure_cycles(source, 16, 16, count, 30000, sink);
    if (seen_native != count + 1 || seen_filtered != 2 * count + 1 ||
        roomy.processed_on_time != count || roomy.processed_late || roomy.predicted_fallback ||
        roomy.fallback_after_post || roomy.native_late)
        throw std::runtime_error("full-cycle admission lost a processed frame");
    return 0;
} catch (const std::exception& ex) {
    std::cerr << ex.what() << "\n";
    return 1;
}
