#include "paths.hpp"
#include "../transport/copies.hpp"
#include "../transport/probe.hpp"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#endif
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>
#include <thread>

namespace opensli {
namespace {

std::string vendor_name(uint32_t id) {
    switch (id) {
    case 0x10DEu: return "NVIDIA";
    case 0x1002u: return "AMD";
    case 0x8086u: return "Intel";
    default: return "Other";
    }
}

const char* kind_name(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
    }
}

bool has_extension(VkPhysicalDevice device, const char* name) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> props(count);
    if (count && vkEnumerateDeviceExtensionProperties(device, nullptr, &count, props.data()) != VK_SUCCESS) return false;
    for (const auto& prop : props) {
        if (std::strcmp(prop.extensionName, name) == 0) return true;
    }
    return false;
}

Pixels load_spirv(const char* name) {
    std::ifstream file(name, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error(std::string(name) + " is not in the working directory");
    const auto bytes = static_cast<std::streamoff>(file.tellg());
    if (bytes < 20 || bytes > 2000000 || bytes % 4) throw std::runtime_error(std::string(name) + " is damaged");
    Pixels code(static_cast<size_t>(bytes) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), bytes);
    if (!file || code[0] != 0x07230203) throw std::runtime_error(std::string(name) + " is not SPIR-V");
    return code;
}

Pixels load_shader() {
    return load_spirv("orbit.spv");
}

PathMeasurement make_row(const char* name, uint64_t bytes, const char* direction, bool same, uint32_t pattern,
                         const PublishedProbe& published, const std::string& detail_override) {
    PathMeasurement result;
    result.name = name;
    result.bytes = bytes;
    result.direction = direction ? direction : "";
    result.pattern = pattern;
    result.supported = published.supported;
    result.integrity = published.integrity;
    result.has_time = published.has_time;
    result.same_adapter = same;
    result.samples = published.samples;
    result.median_ms = published.has_time ? published.median_ms : 0;
    result.p95_ms = published.has_time ? published.p95_ms : 0;
    result.p99_ms = published.has_time ? published.p99_ms : 0;
    result.detail = detail_override.empty() ? published.detail : detail_override;
    return result;
}

void measure_pair(TransportReport& report, Device& primary, Device& secondary, bool same) {
    for (bool shared : {false, true}) {
        const char* name = shared ? "shared-host" : "staged";
        for (bool to_primary : {true, false}) {
            auto& dst = to_primary ? primary : secondary;
            auto& src = to_primary ? secondary : primary;
            const char* direction = to_primary ? "secondary-to-primary" : "primary-to-secondary";
            uint64_t bytes = 0;
            try {
                CopyProbe probe(dst, src, shared, report.limit);
                for (uint64_t size : {65536ull, 230400ull}) {
                    bytes = size;
                    const auto timing = probe.run(bytes, 7);
                    const auto verified = publish_probe(ProbeBlock::None, timing.ok, timing.samples,
                        timing.median_ms, timing.p95_ms, timing.p99_ms);
                    auto row = make_row(name, bytes, direction, same, kTransportPattern, verified, {});
                    row.peak_in_flight = timing.peak;
                    report.paths.push_back(row);
                }
            } catch (const std::exception& ex) {
                const auto block = classify_transport_failure(ex.what());
                const auto failed = publish_probe(block, false, 0, 0, 0, 0);
                report.paths.push_back(make_row(name, bytes, direction, same, kTransportPattern, failed, ex.what()));
                // Missing import support is an expected fallback. Failed integrity
                // or submission must fail the run and suppress partial timings.
                if (!shared || block == ProbeBlock::CorruptOutput) throw;
                return;
            }
        }
    }
}

}  // namespace

TransportReport measure_transports(uint32_t limit, bool same_adapter_test) {
    TransportReport report;
    report.limit = limit;
    try {
        if (!limit || limit > max_copies) throw std::invalid_argument("copy limit must be 1, 2 or 3");
        Instance instance;
        auto adapters = enumerate(instance.i);
        for (size_t i = 0; i < adapters.size(); ++i) {
            DeviceRecord record;
            record.index = static_cast<int>(i);
            record.name = adapters[i].name();
            record.vendor = vendor_name(adapters[i].prop.vendorID);
            record.kind = kind_name(adapters[i].prop.deviceType);
            record.local_bytes = adapters[i].local;
            record.hardware = adapters[i].gpu();
            record.api_major = VK_VERSION_MAJOR(adapters[i].prop.apiVersion);
            record.api_minor = VK_VERSION_MINOR(adapters[i].prop.apiVersion);
            record.host_import = has_extension(adapters[i].handle, "VK_EXT_external_memory_host");
            record.external_win32 = has_extension(adapters[i].handle, "VK_KHR_external_memory_win32");
            report.devices.push_back(record);
        }
        if (adapters.empty()) throw std::runtime_error("no Vulkan device");
        const bool same = same_adapter_test || adapters.size() < 2;
        const Adapter& primary = adapters[0];
        const Adapter& secondary = same ? adapters[0] : adapters[1];
        const Pixels code = load_shader();
        Device primary_device(primary, 320, 180, 1);
        Device secondary_device(secondary, 320, 180, 1);
        primary_device.init(code);
        secondary_device.init(code);
        measure_pair(report, primary_device, secondary_device, same);
        PathMeasurement peer;
        peer.name = "peer";
        peer.same_adapter = same;
        // External handle support alone cannot establish peer access.
        peer.supported = false;
        peer.detail = same ? "same adapter; direct peer copy was not attempted"
                           : "peer copy requires a passing integrity check before use";
        if (!same) peer.detail += "; integrity check is not implemented for this pair yet";
        report.paths.push_back(peer);
    } catch (const std::exception& ex) {
        report.error = ex.what();
        for (auto& row : report.paths) {
            row.has_time = false;
            row.samples = 0;
            row.median_ms = row.p95_ms = row.p99_ms = 0;
        }
    }
    return report;
}

std::vector<uint32_t> render_primary_frame(uint32_t width, uint32_t height) {
    Instance instance;
    auto adapters = enumerate(instance.i);
    if (adapters.empty()) throw std::runtime_error("no Vulkan device");
    const Pixels code = load_shader();
    Device device(adapters[0], width, height, 1);
    device.init(code);
    device.render(0, false, 0);
    device.wait();
    auto frame = device.snapshot();
    if (invalidTags(frame, width, 0, Strips, 0)) throw std::runtime_error("invalid Orbit frame");
    for (auto& px : frame) px |= 0xff000000u;
    return frame;
}

std::string uuid_hex(const Adapter& adapter) {
    static const char* digits = "0123456789abcdef";
    std::string out(32, '0');
    for (int i = 0; i < 16; ++i) {
        const auto byte = static_cast<unsigned>(adapter.id.deviceUUID[static_cast<size_t>(i)]);
        out[static_cast<size_t>(i * 2)] = digits[(byte >> 4) & 15];
        out[static_cast<size_t>(i * 2 + 1)] = digits[byte & 15];
    }
    return out;
}

bool same_physical(const Adapter& left, const Adapter& right) {
    if (left.pci != "unknown" && left.pci == right.pci) return true;
    return uuid_hex(left) == uuid_hex(right);
}

LadderReport measure_staged_ladder(int source_index, int destination_index) {
    LadderReport report;
    report.source_index = source_index;
    report.destination_index = destination_index;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        if (source_index < 0 || destination_index < 0 ||
            source_index >= static_cast<int>(adapters.size()) || destination_index >= static_cast<int>(adapters.size())) {
            throw std::runtime_error("staged ladder source or destination is outside the enumerated adapters");
        }
        report.same_adapter = same_physical(adapters[static_cast<size_t>(source_index)], adapters[static_cast<size_t>(destination_index)]);
        const Pixels code = load_shader();
        Device source(adapters[static_cast<size_t>(source_index)], 8192, 8192, 1);
        Device destination(adapters[static_cast<size_t>(destination_index)], 8192, 8192, 1);
        source.init(code);
        destination.init(code);
        const uint64_t frames[] = {1280ull * 720 * 4, 1920ull * 1080 * 4, 2560ull * 1440 * 4, 3840ull * 2160 * 4};
        for (bool to_destination : {true, false}) {
            Device& dst = to_destination ? destination : source;
            Device& src = to_destination ? source : destination;
            CopyProbe probe(dst, src, false, 1);
            auto record = [&](uint64_t bytes, bool frame_payload) {
                LadderRow row;
                row.bytes = bytes;
                row.a_to_b = to_destination;
                row.same_adapter = report.same_adapter;
                row.frame_payload = frame_payload;
                row.peer = false;
                const auto timing = probe.run_split(bytes, 3);
                row.integrity = timing.ok;
                row.has_time = timing.ok && timing.samples == 3 && timing.transfer_median_ms > 0 && timing.end_median_ms >= timing.transfer_median_ms;
                row.samples = timing.samples;
                row.median_ms = timing.transfer_median_ms;
                row.p95_ms = timing.transfer_p95_ms;
                row.p99_ms = timing.transfer_p99_ms;
                row.end_median_ms = timing.end_median_ms;
                row.end_p95_ms = timing.end_p95_ms;
                row.end_p99_ms = timing.end_p99_ms;
                row.evidence = row.integrity && row.has_time ? Evidence::HardwareTested : Evidence::Unknown;
                report.rows.push_back(row);
            };
            for (int step = 0; step < kTransferSteps; ++step) record(transfer_step_bytes(step), false);
            for (uint64_t bytes : frames) record(bytes, true);
        }
    } catch (const std::exception& ex) {
        report.error = ex.what();
        for (auto& row : report.rows) {
            row.has_time = false;
            row.integrity = false;
            row.evidence = Evidence::Unknown;
            row.median_ms = row.p95_ms = row.p99_ms = 0;
            row.end_median_ms = row.end_p95_ms = row.end_p99_ms = 0;
        }
    }
    return report;
}

std::vector<ExternalGpuId> vulkan_gpu_ids() {
    std::vector<ExternalGpuId> ids;
    Instance instance;
    for (const Adapter& adapter : enumerate(instance.i)) {
        if (adapter.prop.vendorID != 0x10DEu) continue;
        ExternalGpuId id;
        id.pci = adapter.pci;
        id.uuid_hex = uuid_hex(adapter);
        ids.push_back(id);
    }
    return ids;
}

void keep_adapter_busy(const ExternalGpuId& id, std::atomic<bool>& run, std::atomic<bool>& ready) {
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* found = nullptr;
        for (const Adapter& adapter : adapters) {
            if (adapter.pci == id.pci || uuid_hex(adapter) == id.uuid_hex) found = &adapter;
        }
        if (!found) return;
        Device device(*found, 640, 360, 1);
        device.init(load_shader());
        device.render(0, false, 0);
        device.wait();
        ready.store(true);
        while (run.load()) {
            device.render(0, false, 0);
            device.wait();
        }
    } catch (const std::exception&) {
        ready.store(false);
    }
}

OverlapReport measure_concurrent_copies(int adapter_index) {
    OverlapReport report;
    report.peer = false;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        if (adapter_index < 0 || adapter_index >= static_cast<int>(adapters.size())) {
            throw std::runtime_error("concurrent copy adapter is outside the enumerated list");
        }
        const Adapter& adapter = adapters[static_cast<size_t>(adapter_index)];
        const Pixels code = load_shader();
        Device forward_src(adapter, 256, 256, 1);
        Device forward_dst(adapter, 256, 256, 1);
        Device reverse_src(adapter, 256, 256, 1);
        Device reverse_dst(adapter, 256, 256, 1);
        forward_src.init(code);
        forward_dst.init(code);
        reverse_src.init(code);
        reverse_dst.init(code);
        report.same_adapter = true;
        CopyProbe forward(forward_dst, forward_src, false, 1);
        CopyProbe reverse(reverse_dst, reverse_src, false, 1);
        constexpr VkDeviceSize kBytes = 65536;
        forward.once(kBytes, 1);
        reverse.once(kBytes, 1);
        SplitSample forward_sample;
        SplitSample reverse_sample;
        const auto origin = std::chrono::steady_clock::now();
        std::thread forward_thread([&] { forward_sample = forward.once(kBytes, 2); });
        std::thread reverse_thread([&] { reverse_sample = reverse.once(kBytes, 2); });
        forward_thread.join();
        reverse_thread.join();
        report.wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - origin).count();
        report.forward_ms = forward_sample.transfer_ms;
        report.reverse_ms = reverse_sample.transfer_ms;
        report.integrity = report.forward_ms > 0 && report.reverse_ms > 0 && report.wall_ms > 0;
        report.evidence = report.integrity ? Evidence::HardwareTested : Evidence::Unknown;
    } catch (const std::exception& ex) {
        report.error = ex.what();
        report.integrity = false;
        report.evidence = Evidence::Unknown;
    }
    return report;
}

std::string format_overlap(const OverlapReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "overlap_error " << report.error << "\n";
    out << "overlap same_adapter " << (report.same_adapter ? "yes" : "no")
        << " peer " << (report.peer ? "yes" : "no")
        << " integrity " << (report.integrity ? "yes" : "no")
        << " wall_ms " << report.wall_ms
        << " forward_ms " << report.forward_ms
        << " reverse_ms " << report.reverse_ms
        << " evidence " << evidence_label(report.evidence)
        << " staged copies on one adapter; not a peer result\n";
    return out.str();
}

ClockReport measure_clock(int adapter_index) {
    ClockReport report;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        if (adapter_index < 0 || adapter_index >= static_cast<int>(adapters.size())) {
            throw std::runtime_error("clock adapter is outside the enumerated list");
        }
        const Adapter& adapter = adapters[static_cast<size_t>(adapter_index)];
        report.period_ns = adapter.prop.limits.timestampPeriod;
        uint32_t count = 0;
        if (vkEnumerateDeviceExtensionProperties(adapter.handle, nullptr, &count, nullptr) != VK_SUCCESS) {
            throw std::runtime_error("device extensions were not enumerated");
        }
        std::vector<VkExtensionProperties> extensions(count);
        if (count && vkEnumerateDeviceExtensionProperties(adapter.handle, nullptr, &count, extensions.data()) != VK_SUCCESS) {
            throw std::runtime_error("device extensions were not enumerated");
        }
        bool advertised = false;
        for (const auto& extension : extensions) {
            if (std::strcmp(extension.extensionName, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) == 0) advertised = true;
        }
        if (!advertised || !(report.period_ns > 0)) {
            report.supported = false;
            report.note = "VK_KHR_calibrated_timestamps is not advertised. No calibration was invented.";
            return report;
        }
        Device device(adapter, 64, 64, 1);
        device.init(load_shader(), VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        auto read_pair = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(vkGetDeviceProcAddr(device.d, "vkGetCalibratedTimestampsKHR"));
        if (!read_pair) {
            report.supported = false;
            report.note = "The calibrated timestamp entry point did not load. No calibration was invented.";
            return report;
        }
        VkCalibratedTimestampInfoKHR infos[2]{};
        infos[0].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
        infos[0].timeDomain = VK_TIME_DOMAIN_DEVICE_KHR;
        infos[1].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
        infos[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
        uint64_t first[2]{};
        uint64_t second[2]{};
        uint64_t deviation = 0;
        if (read_pair(device.d, 2, infos, first, &deviation) != VK_SUCCESS ||
            read_pair(device.d, 2, infos, second, &deviation) != VK_SUCCESS) {
            throw std::runtime_error("calibrated timestamps were not read");
        }
        report.supported = true;
        report.max_deviation_ns = deviation;
        if (second[0] >= first[0]) report.device_delta_ns = static_cast<double>(second[0] - first[0]) * report.period_ns;
#ifdef _WIN32
        LARGE_INTEGER frequency{};
        if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 && second[1] >= first[1]) {
            report.host_delta_ns = static_cast<double>(second[1] - first[1]) * (1e9 / static_cast<double>(frequency.QuadPart));
        }
        report.note = "Device and query-performance-counter timestamps were sampled back to back. This is not input-to-photon.";
#else
        report.note = "The query-performance-counter domain is not used on this platform. This is not input-to-photon.";
#endif
    } catch (const std::exception& ex) {
        report.error = ex.what();
        report.supported = false;
    }
    return report;
}

std::string format_clock(const ClockReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "clock_error " << report.error << "\n";
    out << "clock supported " << (report.supported ? "yes" : "no")
        << " period_ns " << report.period_ns
        << " device_delta_ns " << report.device_delta_ns
        << " host_delta_ns " << report.host_delta_ns
        << " max_deviation_ns " << report.max_deviation_ns
        << " " << report.note << "\n";
    return out.str();
}

std::string format_ladder(const LadderReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "ladder_error " << report.error << "\n";
    out << "ladder source " << report.source_index << " destination " << report.destination_index
        << " same_adapter " << (report.same_adapter ? "yes" : "no")
        << " peer no transfer_ms excludes pattern fill and tail clear; end_ms includes validation\n";
    for (const auto& row : report.rows) {
        out << (row.frame_payload ? "frame" : "staged") << " bytes " << row.bytes
            << " direction " << (row.a_to_b ? "a-to-b" : "b-to-a")
            << " samples " << row.samples
            << " transfer_median_ms " << row.median_ms << " transfer_p95_ms " << row.p95_ms
            << " transfer_p99_ms " << row.p99_ms
            << " end_median_ms " << row.end_median_ms << " end_p95_ms " << row.end_p95_ms
            << " end_p99_ms " << row.end_p99_ms
            << " integrity " << (row.integrity ? "yes" : "no")
            << " evidence " << evidence_label(row.evidence)
            << " same_adapter " << (row.same_adapter ? "yes" : "no") << " peer no\n";
    }
    return out.str();
}

std::string format_transport_report(const TransportReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "error " << report.error << "\n";
    out << "in_flight_limit " << report.limit << " timing submit_to_observed_readback_fence_ms\n";
    for (const auto& device : report.devices) {
        out << "device " << device.index << " " << device.name << " vendor " << device.vendor
            << " kind " << device.kind << " hardware " << (device.hardware ? "yes" : "no")
            << " local_mib " << (device.local_bytes / 1048576)
            << " api " << device.api_major << "." << device.api_minor
            << " host_import " << (device.host_import ? "yes" : "no")
            << " external_win32 " << (device.external_win32 ? "yes" : "no") << "\n";
    }
    for (const auto& path : report.paths) {
        out << "path " << path.name
            << " bytes " << path.bytes
            << " direction " << (path.direction.empty() ? "n/a" : path.direction)
            << " supported " << (path.supported ? "yes" : "no")
            << " integrity " << (!path.supported ? "n/a" : path.integrity ? "pass" : "fail")
            << " same_adapter " << (path.same_adapter ? "yes" : "no");
        if (path.pattern) {
            out << " pattern_seed 0x" << std::hex << path.pattern << std::dec;
        } else {
            out << " pattern n/a";
        }
        if (path.has_time) {
            out << " peak_in_flight " << path.peak_in_flight << " samples " << path.samples << " median_ms " << path.median_ms << " p95_ms " << path.p95_ms
                << " p99_ms " << path.p99_ms;
        }
        out << " detail " << path.detail << "\n";
    }
    out << "cable unknown (cable not detected)\n";
    out << "input_to_photon not instrumented\n";
    return out.str();
}

namespace {
using Clock = std::chrono::steady_clock;
double elapsed_ms(Clock::time_point begin, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

double median_of(std::vector<double> values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const double index = 0.5 * static_cast<double>(values.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(index));
    const size_t hi = static_cast<size_t>(std::ceil(index));
    return values[lo] + (values[hi] - values[lo]) * (index - static_cast<double>(lo));
}

double rank_stat(std::vector<double> values, double fraction) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const auto index = static_cast<size_t>(std::ceil(fraction * static_cast<double>(values.size()))) - 1;
    return values[index];
}

struct Series {
    std::vector<double> samples, intervals;
    Clock::time_point previous{};
    void add(double ms, Clock::time_point end) {
        if (!samples.empty()) intervals.push_back(elapsed_ms(previous, end));
        samples.push_back(ms);
        previous = end;
    }
};
}  // namespace

PresentPath summarize_times(const std::vector<double>& samples, const std::vector<double>& intervals) {
    return {static_cast<int>(samples.size()), median_of(samples), rank_stat(samples, 0.95),
            rank_stat(samples, 0.99), median_of(intervals), rank_stat(intervals, 0.95),
            rank_stat(intervals, 0.99)};
}

MatchedPresent measure_cycles(const Pixels& source, uint32_t width, uint32_t height,
                              int frames, double budget_ms, const PresentImage& present) {
    if (frames < 20 || frames > 60 || !width || !height || source.size() != static_cast<size_t>(width) * height ||
        !std::isfinite(budget_ms) || budget_ms < 0 || !present) throw std::runtime_error("bad matched present");
    Instance instance;
    auto adapters = enumerate(instance.i);
    if (adapters.empty()) throw std::runtime_error("no Vulkan device");
    MatchedPresent report;
    report.adapters = static_cast<int>(adapters.size());
    report.budget_ms = budget_ms;
    AdapterId id{};
    std::copy_n(adapters[0].id.deviceUUID, id.size(), id.begin());
    if (id == AdapterId{}) throw std::runtime_error("missing post adapter UUID");
    Device device(adapters[0], width, height, 1);
    device.historyBytes = 8ull * width * height;
    device.init(load_spirv("post.spv"));
    bool content_ok = false;
    auto sharpen = [&] {
        device.post(source, 1, 1, 0, true, {});
        report.primary_frame = device.collect();
        const auto reference = expected_sharpen_rgb(source, width, height);
        content_ok = rgb_matches_reference(report.primary_frame, reference);
        for (auto& pixel : report.primary_frame) {
            if ((pixel >> 24) != 1u) content_ok = false;
            pixel |= 0xff000000u;
        }
    };

    // Warm both paths outside the measured series.
        present(source, id);
    sharpen();
    present(content_ok ? report.primary_frame : source, id);
    Series native, native_call, primary, primary_call, post;
    Scheduler scheduler(2, 1.0);
    for (int i = 0; i < frames; ++i) {
        const auto start = Clock::now();
        const double call = present(source, id);
        const auto end = Clock::now();
        native.add(elapsed_ms(start, end), end);
        native_call.add(call, end);
    }
    for (int i = 0; i < frames; ++i) {
        const auto start = Clock::now();
        sharpen();
        const auto ready = Clock::now();
        const double call = present(content_ok ? report.primary_frame : source, id);
        const auto end = Clock::now();
        primary.add(elapsed_ms(start, end), end);
        primary_call.add(call, end);
        post.add(elapsed_ms(start, ready), ready);
        scheduler.observe(0, elapsed_ms(start, ready), elapsed_ms(ready, end));
    }

    // Separate fixed-budget trial. Only complete post cycles can train the
    // estimator. Fast native fallbacks must never make post look cheaper.
    for (int i = 0; i < frames; ++i) {
        const auto start = Clock::now();
        const Frame ticket{i, budget_ms, scheduler.epoch()};
        const bool admitted = scheduler.admit(ticket, 0);
        if (admitted) sharpen();
        const auto ready = Clock::now();
        const double spent = elapsed_ms(start, ready);
        const bool use_post = admitted && content_ok && spent + scheduler.path_p95(2) <= budget_ms;
        present(use_post ? report.primary_frame : source, id);
        const auto end = Clock::now();
        const double elapsed = elapsed_ms(start, end);
        if (admitted) scheduler.complete(ticket, elapsed);
        if (use_post) {
            scheduler.observe(0, spent, elapsed_ms(ready, end));
            if (elapsed <= budget_ms) ++report.processed_on_time;
            else ++report.processed_late;
        } else {
            if (admitted) ++report.fallback_after_post;
            else ++report.predicted_fallback;
            if (elapsed > budget_ms) ++report.native_late;
        }
    }
    report.native_total = summarize_times(native.samples, native.intervals);
    report.primary_total = summarize_times(primary.samples, primary.intervals);
    report.native_present = summarize_times(native_call.samples, native_call.intervals);
    report.primary_present = summarize_times(primary_call.samples, primary_call.intervals);
    report.primary_post = summarize_times(post.samples, post.intervals);
    return report;
}

MovingScene measure_moving_scene(uint32_t width, uint32_t height, int frames, int hz, const PresentImage& present) {
    double budget = 0;
    if (frames < 20 || frames > 60 || !width || !height || !refresh_budget_ms(hz, budget) || !present)
        throw std::runtime_error("bad moving scene");
    Instance instance;
    auto adapters = enumerate(instance.i);
    if (adapters.empty()) throw std::runtime_error("no Vulkan device");
    AdapterId id{};
    std::copy_n(adapters[0].id.deviceUUID, id.size(), id.begin());
    if (id == AdapterId{}) throw std::runtime_error("missing post adapter UUID");
    Device device(adapters[0], width, height, 1);
    device.historyBytes = 8ull * width * height;
    device.init(load_spirv("post.spv"));
    auto frame_at = [&](int index) {
        auto image = moving_scene_frame(index, width, height);
        if (!scene_frame_matches(image, index, width, height)) throw std::runtime_error("moving frame was not repeatable");
        return image;
    };
    auto sharpen = [&](const Pixels& image, int index) {
        device.post(image, 1, 1, static_cast<uint32_t>(index), true, {});
        return device.collect();
    };
    auto present_opaque = [&](Pixels image) {
        for (auto& pixel : image) pixel |= 0xff000000u;
        return present(image, id);
    };
    auto content_ok = [&](const Pixels& posted, const Pixels& image, int index, int previous, const Pixels* prior) {
        const auto reference = expected_sharpen_rgb(image, width, height);
        const bool rgb = rgb_matches_reference(posted, reference);
        const bool order = classify_processed_output(posted, index, previous, &image, prior) == OutputFault::Ok;
        return accept_processed_present(rgb, order).present_processed;
    };
    MovingScene scene;
    scene.hz = hz;
    scene.output_ok = true;
    FrameOrder native_order, post_order;
    present(frame_at(0), id);
    {
        const auto warmup = frame_at(0);
        const auto posted = sharpen(warmup, 0);
        if (content_ok(posted, warmup, 0, -1, nullptr)) present_opaque(posted);
        else {
            scene.output_ok = false;
            present(warmup, id);
        }
    }
    Series native, primary;
    Scheduler scheduler(2, 1.0);
    for (int i = 0; i < frames; ++i) {
        const auto image = frame_at(i);
        accept_scene_frame(image, width, height, native_order, scene.identity_native);
        const auto start = Clock::now();
        present(image, id);
        const auto end = Clock::now();
        native.add(elapsed_ms(start, end), end);
    }
    int previous_post = -1;
    Pixels previous_post_image;
    for (int i = 0; i < frames; ++i) {
        const auto image = frame_at(i);
        const auto start = Clock::now();
        const auto posted = sharpen(image, i);
        const auto ready = Clock::now();
        const Pixels* prior = previous_post < 0 ? nullptr : &previous_post_image;
        if (content_ok(posted, image, i, previous_post, prior)) {
            const int found = processed_tag_index(posted);
            const int before = post_order.accepted;
            post_order.observe(found);
            if (post_order.ok && post_order.accepted == before + 1) {
                ++scene.identity_post_source;
                previous_post = found;
                previous_post_image = posted;
            }
            present_opaque(posted);
        } else {
            post_order.ok = false;
            scene.output_ok = false;
            present(image, id);
        }
        const auto end = Clock::now();
        primary.add(elapsed_ms(start, end), end);
        scheduler.observe(0, elapsed_ms(start, ready), elapsed_ms(ready, end));
    }
    int previous_budget = -1;
    Pixels previous_budget_image;
    for (int i = 0; i < frames; ++i) {
        const auto image = frame_at(i);
        const auto start = Clock::now();
        const Frame ticket{i, budget, scheduler.epoch()};
        const bool admitted = scheduler.admit(ticket, 0);
        Pixels posted;
        if (admitted) posted = sharpen(image, i);
        const auto ready = Clock::now();
        const double spent = elapsed_ms(start, ready);
        const Pixels* budget_prior = previous_budget < 0 ? nullptr : &previous_budget_image;
        const bool accepted = admitted && content_ok(posted, image, i, previous_budget, budget_prior);
        const bool use_post = accepted && spent + scheduler.path_p95(2) <= budget;
        if (admitted && !accepted) scene.output_ok = false;
        if (use_post) {
            previous_budget = processed_tag_index(posted);
            previous_budget_image = posted;
            present_opaque(posted);
        } else {
            if (scene_marker_index(image, width, height) != i || !scene_frame_matches(image, i, width, height))
                scene.output_ok = false;
            present(image, id);
        }
        const auto end = Clock::now();
        const double elapsed = elapsed_ms(start, end);
        if (admitted) scheduler.complete(ticket, elapsed);
        if (use_post) {
            scheduler.observe(0, spent, elapsed_ms(ready, end));
            if (elapsed <= budget) ++scene.cycles.processed_on_time;
            else ++scene.cycles.processed_late;
        } else {
            if (admitted) ++scene.cycles.fallback_after_post;
            else ++scene.cycles.predicted_fallback;
            if (elapsed > budget) ++scene.cycles.native_late;
        }
    }
    int previous_mixed = -1;
    Pixels previous_mixed_image;
    for (int i = 0; i < 4; ++i) {
        const auto image = frame_at(i);
        const bool use_post = (i % 2) == 0;
        if (use_post) {
            const auto posted = sharpen(image, i);
            const Pixels* prior = previous_mixed < 0 ? nullptr : &previous_mixed_image;
            if (!content_ok(posted, image, i, previous_mixed, prior)) {
                scene.output_ok = false;
                present(image, id);
            } else {
                previous_mixed = processed_tag_index(posted);
                previous_mixed_image = posted;
                ++scene.mixed_checked;
                present_opaque(posted);
            }
        } else if (scene_marker_index(image, width, height) == i && scene_frame_matches(image, i, width, height)) {
            ++scene.mixed_checked;
            present(image, id);
        } else {
            scene.output_ok = false;
            present(image, id);
        }
    }
    scene.chronological = native_order.accepted + post_order.accepted;
    scene.order_ok = scene.output_ok && native_order.ok && post_order.ok && native_order.accepted == frames &&
                     post_order.accepted == frames;
    scene.cycles.native_total = summarize_times(native.samples, native.intervals);
    scene.cycles.primary_total = summarize_times(primary.samples, primary.intervals);
    scene.cycles.budget_ms = budget;
    scene.cycles.adapters = static_cast<int>(adapters.size());
    scene.cycles.helper_post = false;
    scene.cycles.helper_detail = std::to_string(adapters.size()) +
                                 " Vulkan adapter(s), helper post and peer copy disabled";
    scene.cycles.detail = "repeatable moving scene. Native identity is the marker. Processed RGB is compared with the CPU sharpen reference. "
                          "A rejected frame is presented native and is not a processed success. "
                          "Totals include upload and the presentation fence. Primary also includes sharpen and readback. "
                          "refresh_hz " + std::to_string(hz) + ". No scanout or photon timing.";
    return scene;
}

}  // namespace opensli
