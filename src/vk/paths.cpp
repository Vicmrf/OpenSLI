#include "paths.hpp"
#include "../runtime/async_probe.hpp"
#include "../transport/commission.hpp"
#include "../transport/copies.hpp"
#include "../transport/probe.hpp"
#include "../transport/summary.hpp"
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

const Adapter* select_adapter(const std::vector<Adapter>& adapters, const ListedAdapter& id, std::string& error) {
    if (id.pci.empty() || id.uuid.empty()) {
        error = "the requested adapter identity was not supplied";
        return nullptr;
    }
    for (const Adapter& adapter : adapters) {
        if (adapter.pci == id.pci && uuid_hex(adapter) == id.uuid && adapter.prop.vendorID == id.vendor) return &adapter;
    }
    error = "the requested adapter identity was not in this enumeration";
    return nullptr;
}

bool calibrated_extension(const Adapter& adapter) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(adapter.handle, nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> extensions(count);
    if (count && vkEnumerateDeviceExtensionProperties(adapter.handle, nullptr, &count, extensions.data()) != VK_SUCCESS) return false;
    for (const auto& extension : extensions) {
        if (std::strcmp(extension.extensionName, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) == 0) return true;
    }
    return false;
}

struct HostMap {
    bool ok = false;
    double period_ns = 0;
    uint64_t device_tick = 0;
    uint64_t host_tick = 0;
    double host_ns_per_tick = 0;
    uint64_t deviation_ns = 0;
};

bool calibrate_device(Device& device, HostMap& map) {
    map = {};
    map.period_ns = device.a.prop.limits.timestampPeriod;
    if (!(map.period_ns > 0)) return false;
    auto read_pair = reinterpret_cast<PFN_vkGetCalibratedTimestampsKHR>(vkGetDeviceProcAddr(device.d, "vkGetCalibratedTimestampsKHR"));
    if (!read_pair) return false;
#ifdef _WIN32
    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return false;
    map.host_ns_per_tick = 1e9 / static_cast<double>(frequency.QuadPart);
    VkCalibratedTimestampInfoKHR infos[2]{};
    infos[0].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
    infos[0].timeDomain = VK_TIME_DOMAIN_DEVICE_KHR;
    infos[1].sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR;
    infos[1].timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
    uint64_t ticks[2]{};
    uint64_t deviation = 0;
    if (read_pair(device.d, 2, infos, ticks, &deviation) != VK_SUCCESS) return false;
    map.device_tick = ticks[0];
    map.host_tick = ticks[1];
    map.deviation_ns = deviation;
    map.ok = true;
    return true;
#else
    (void)device;
    return false;
#endif
}

double host_ns(const HostMap& map, uint64_t tick) {
    const double device_ns = static_cast<double>(static_cast<int64_t>(tick - map.device_tick)) * map.period_ns;
    return static_cast<double>(map.host_tick) * map.host_ns_per_tick + device_ns;
}

LadderReport measure_staged_ladder(const ListedAdapter& source_id, const ListedAdapter& destination_id) {
    LadderReport report;
    report.source_index = source_id.index;
    report.destination_index = destination_id.index;
    report.source_pci = source_id.pci;
    report.destination_pci = destination_id.pci;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* source_adapter = select_adapter(adapters, source_id, report.error);
        const Adapter* destination_adapter = source_adapter ? select_adapter(adapters, destination_id, report.error) : nullptr;
        if (!source_adapter || !destination_adapter) {
            if (report.error.empty()) report.error = "the requested adapter identity was not in this enumeration";
            return report;
        }
        report.same_adapter = source_id.pci == destination_id.pci && source_id.uuid == destination_id.uuid;
        const Pixels code = load_shader();
        Device source(*source_adapter, 8192, 8192, 1);
        Device destination(*destination_adapter, 8192, 8192, 1);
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

std::vector<ListedAdapter> list_adapters() {
    std::vector<ListedAdapter> listed;
    Instance instance;
    const auto adapters = enumerate(instance.i);
    for (int i = 0; i < static_cast<int>(adapters.size()); ++i) {
        const Adapter& adapter = adapters[static_cast<size_t>(i)];
        ListedAdapter row;
        row.index = i;
        row.vendor = adapter.prop.vendorID;
        row.pci = adapter.pci;
        row.uuid = uuid_hex(adapter);
        row.name = adapter.name();
        listed.push_back(row);
    }
    return listed;
}

std::vector<ExternalGpuId> vulkan_gpu_ids() {
    std::vector<ExternalGpuId> ids;
    for (const ListedAdapter& row : list_adapters()) {
        ExternalGpuId id;
        id.pci = row.pci;
        id.uuid_hex = row.uuid;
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
            if (!id.pci.empty() && !id.uuid_hex.empty() && adapter.pci == id.pci && uuid_hex(adapter) == id.uuid_hex)
                found = &adapter;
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

OverlapReport measure_concurrent_copies(const ListedAdapter& adapter_id) {
    OverlapReport report;
    report.peer = false;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* selected = select_adapter(adapters, adapter_id, report.error);
        if (!selected) return report;
        const bool stamps_available = selected->timestampBits > 0 && calibrated_extension(*selected);
        const char* extension = stamps_available ? VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME : nullptr;
        const Pixels code = load_shader();
        Device forward_src(*selected, 256, 256, 1);
        Device forward_dst(*selected, 256, 256, 1);
        Device reverse_src(*selected, 256, 256, 1);
        Device reverse_dst(*selected, 256, 256, 1);
        forward_src.init(code, extension);
        forward_dst.init(code, extension);
        reverse_src.init(code, extension);
        reverse_dst.init(code, extension);
        report.same_adapter = true;
        CopyProbe forward(forward_dst, forward_src, false, 1);
        CopyProbe reverse(reverse_dst, reverse_src, false, 1);
        if (stamps_available) {
            forward.enable_stamps();
            reverse.enable_stamps();
        }
        HostMap forward_src_map;
        HostMap forward_dst_map;
        HostMap reverse_src_map;
        HostMap reverse_dst_map;
        const bool mapped = stamps_available && calibrate_device(forward_src, forward_src_map) &&
                            calibrate_device(forward_dst, forward_dst_map) && calibrate_device(reverse_src, reverse_src_map) &&
                            calibrate_device(reverse_dst, reverse_dst_map);
        constexpr VkDeviceSize kBytes = 65536;
        forward.once(kBytes, 1);
        reverse.once(kBytes, 1);
        auto overlap_ns = [](double a0, double a1, double b0, double b1) {
            if (!(a1 > a0) || !(b1 > b0)) return 0.0;
            const double start = a0 > b0 ? a0 : b0;
            const double end = a1 < b1 ? a1 : b1;
            return end > start ? end - start : 0.0;
        };
        const double dest_uncertainty = mapped ? static_cast<double>(forward_dst_map.deviation_ns + reverse_dst_map.deviation_ns) : 0;
        const double source_uncertainty = mapped ? static_cast<double>(forward_src_map.deviation_ns + reverse_src_map.deviation_ns) : 0;
        report.uncertainty_ns = dest_uncertainty > source_uncertainty ? dest_uncertainty : source_uncertainty;
        std::vector<double> dest_percents;
        std::vector<double> source_percents;
        bool copies_ok = true;
        for (int trial = 0; trial < 8; ++trial) {
            SplitSample forward_sample;
            SplitSample reverse_sample;
            std::string forward_error;
            std::string reverse_error;
            const auto origin = std::chrono::steady_clock::now();
            std::thread forward_thread([&, trial] {
                try {
                    forward_sample = forward.once(kBytes, static_cast<uint32_t>(10 + trial));
                } catch (const std::exception& ex) {
                    forward_error = ex.what();
                } catch (...) {
                    forward_error = "unknown worker exception";
                }
            });
            std::thread reverse_thread([&, trial] {
                try {
                    reverse_sample = reverse.once(kBytes, static_cast<uint32_t>(100 + trial));
                } catch (const std::exception& ex) {
                    reverse_error = ex.what();
                } catch (...) {
                    reverse_error = "unknown worker exception";
                }
            });
            forward_thread.join();
            reverse_thread.join();
            report.wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - origin).count();
            if (!forward_error.empty() || !reverse_error.empty()) {
                report.error = forward_error.empty() ? reverse_error : forward_error;
                report.integrity = false;
                report.evidence = Evidence::Unknown;
                report.note = "A worker thread exception was captured. The process was not terminated.";
                return report;
            }
            report.forward_ms = forward_sample.transfer_ms;
            report.reverse_ms = reverse_sample.transfer_ms;
            copies_ok = copies_ok && report.forward_ms > 0 && report.reverse_ms > 0 && report.wall_ms > 0;
            if (!mapped) continue;
            uint64_t forward_begin = 0, forward_end = 0, reverse_begin = 0, reverse_end = 0;
            uint64_t source_forward_begin = 0, source_forward_end = 0, source_reverse_begin = 0, source_reverse_end = 0;
            if (!forward.read_stamps(forward_begin, forward_end) || !reverse.read_stamps(reverse_begin, reverse_end) ||
                !forward.read_source_stamps(source_forward_begin, source_forward_end) ||
                !reverse.read_source_stamps(source_reverse_begin, source_reverse_end)) {
                throw std::runtime_error("timestamp intervals were not read");
            }
            report.forward_begin_ns = host_ns(forward_dst_map, forward_begin);
            report.forward_end_ns = host_ns(forward_dst_map, forward_end);
            report.reverse_begin_ns = host_ns(reverse_dst_map, reverse_begin);
            report.reverse_end_ns = host_ns(reverse_dst_map, reverse_end);
            report.source_forward_begin_ns = host_ns(forward_src_map, source_forward_begin);
            report.source_forward_end_ns = host_ns(forward_src_map, source_forward_end);
            report.source_reverse_begin_ns = host_ns(reverse_src_map, source_reverse_begin);
            report.source_reverse_end_ns = host_ns(reverse_src_map, source_reverse_end);
            const double dest_ns = overlap_ns(report.forward_begin_ns, report.forward_end_ns, report.reverse_begin_ns, report.reverse_end_ns);
            const double source_ns = overlap_ns(report.source_forward_begin_ns, report.source_forward_end_ns,
                                                 report.source_reverse_begin_ns, report.source_reverse_end_ns);
            dest_percents.push_back(interval_overlap_percent(report.forward_begin_ns, report.forward_end_ns,
                                                             report.reverse_begin_ns, report.reverse_end_ns));
            source_percents.push_back(interval_overlap_percent(report.source_forward_begin_ns, report.source_forward_end_ns,
                                                               report.source_reverse_begin_ns, report.source_reverse_end_ns));
            if (dest_ns > dest_uncertainty) ++report.dest_above_uncertainty;
            if (source_ns > source_uncertainty) ++report.source_above_uncertainty;
        }
        report.trials = static_cast<int>(dest_percents.size());
        report.integrity = copies_ok;
        if (mapped && report.trials == 8) {
            report.overlap_percent = percentile(dest_percents, 0.50);
            report.dest_overlap_p95 = percentile(dest_percents, 0.95);
            report.source_overlap_percent = percentile(source_percents, 0.50);
            report.source_overlap_p95 = percentile(source_percents, 0.95);
            const auto serial_origin = std::chrono::steady_clock::now();
            forward.once(kBytes, 3);
            reverse.once(kBytes, 4);
            uint64_t forward_begin = 0, forward_end = 0, reverse_begin = 0, reverse_end = 0;
            if (!forward.read_stamps(forward_begin, forward_end) || !reverse.read_stamps(reverse_begin, reverse_end))
                throw std::runtime_error("serialized timestamps were not read");
            const double serial_forward_begin = host_ns(forward_dst_map, forward_begin);
            const double serial_forward_end = host_ns(forward_dst_map, forward_end);
            const double serial_reverse_begin = host_ns(reverse_dst_map, reverse_begin);
            const double serial_reverse_end = host_ns(reverse_dst_map, reverse_end);
            report.serial_wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - serial_origin).count();
            report.serial_overlap_percent = interval_overlap_percent(serial_forward_begin, serial_forward_end,
                                                                     serial_reverse_begin, serial_reverse_end);
            report.note = "Eight trials compare source-readback intervals and destination-upload intervals on the host clock. "
                          "Raw overlap inside the summed calibration deviation is not counted. "
                          "The serial run executes the same two copies one after the other. A shorter wall time is not overlapping GPU work. "
                          "This is not peer DMA.";
        } else if (!mapped) {
            report.note = "Timestamp intervals were not converted. No overlap percentage was invented.";
        } else {
            report.note = "Timestamp trials were incomplete. No overlap percentage was invented.";
            report.integrity = false;
        }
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
        << " serial_wall_ms " << report.serial_wall_ms
        << " forward_ms " << report.forward_ms
        << " reverse_ms " << report.reverse_ms
        << " trials " << report.trials
        << " overlap_percent " << report.overlap_percent
        << " dest_overlap_p95 " << report.dest_overlap_p95
        << " source_overlap_percent " << report.source_overlap_percent
        << " source_overlap_p95 " << report.source_overlap_p95
        << " serial_overlap_percent " << report.serial_overlap_percent
        << " uncertainty_ns " << report.uncertainty_ns
        << " source_above_uncertainty " << report.source_above_uncertainty
        << " dest_above_uncertainty " << report.dest_above_uncertainty
        << " evidence " << evidence_label(report.evidence)
        << " " << report.note << "\n";
    return out.str();
}

PhaseReport measure_transfer_phases(const ListedAdapter& adapter_id, uint32_t width, uint32_t height, uint64_t bytes, const char* label) {
    PhaseReport report;
    report.pci = adapter_id.pci;
    report.label = label ? label : "";
    report.bytes = bytes;
    try {
        if (!width || !height || !bytes || bytes > static_cast<uint64_t>(width) * height * 4ull) {
            report.error = "phase extent does not cover the payload";
            return report;
        }
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* selected = select_adapter(adapters, adapter_id, report.error);
        if (!selected) return report;
        const Pixels code = load_shader();
        Device source(*selected, width, height, 1);
        Device destination(*selected, width, height, 1);
        source.init(code);
        destination.init(code);
        report.same_adapter = true;
        CopyProbe probe(destination, source, false, 1);
        const PhaseTiming timing = probe.run_phases(bytes, 100);
        report.samples = timing.samples;
        report.parts_sum = timing.parts_sum;
        report.readback_p50 = timing.readback_p50;
        report.readback_p95 = timing.readback_p95;
        report.readback_p99 = timing.readback_p99;
        report.copy_p50 = timing.copy_p50;
        report.copy_p95 = timing.copy_p95;
        report.copy_p99 = timing.copy_p99;
        report.upload_p50 = timing.upload_p50;
        report.upload_p95 = timing.upload_p95;
        report.upload_p99 = timing.upload_p99;
        report.transfer_p50 = timing.transfer_p50;
        report.transfer_p95 = timing.transfer_p95;
        report.transfer_p99 = timing.transfer_p99;
        report.validation_p50 = timing.validation_p50;
        report.validation_p95 = timing.validation_p95;
        report.validation_p99 = timing.validation_p99;
        const bool ordered = timing.readback_p50 <= timing.readback_p95 && timing.readback_p95 <= timing.readback_p99 &&
                             timing.copy_p50 <= timing.copy_p95 && timing.copy_p95 <= timing.copy_p99 &&
                             timing.upload_p50 <= timing.upload_p95 && timing.upload_p95 <= timing.upload_p99 &&
                             timing.transfer_p50 <= timing.transfer_p95 && timing.transfer_p95 <= timing.transfer_p99 &&
                             timing.validation_p50 <= timing.validation_p95 && timing.validation_p95 <= timing.validation_p99;
        report.evidence = timing.ok && timing.parts_sum && timing.samples >= 100 && ordered && timing.transfer_p50 > 0 &&
                                  timing.validation_p50 > 0
                              ? Evidence::HardwareTested
                              : Evidence::Unknown;
        if (report.evidence != Evidence::HardwareTested) report.error = "phase timing did not meet the sample contract";
    } catch (const std::exception& ex) {
        report.error = ex.what();
        report.evidence = Evidence::Unknown;
    }
    return report;
}

std::string format_phases(const PhaseReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "phase_timing_error " << report.error << "\n";
    out << "phase_timing label " << report.label
        << " bytes " << report.bytes
        << " samples " << report.samples
        << " pci " << report.pci
        << " same_adapter " << (report.same_adapter ? "yes" : "no")
        << " parts_sum " << (report.parts_sum ? "yes" : "no")
        << " readback_p50 " << report.readback_p50 << " readback_p95 " << report.readback_p95 << " readback_p99 " << report.readback_p99
        << " copy_p50 " << report.copy_p50 << " copy_p95 " << report.copy_p95 << " copy_p99 " << report.copy_p99
        << " upload_p50 " << report.upload_p50 << " upload_p95 " << report.upload_p95 << " upload_p99 " << report.upload_p99
        << " transfer_p50 " << report.transfer_p50 << " transfer_p95 " << report.transfer_p95 << " transfer_p99 " << report.transfer_p99
        << " validation_p50 " << report.validation_p50 << " validation_p95 " << report.validation_p95
        << " validation_p99 " << report.validation_p99
        << " evidence " << evidence_label(report.evidence)
        << " pattern fill excluded; same-adapter staged copy\n";
    return out.str();
}

FramePhaseSet measure_frame_phases(const ListedAdapter& adapter) {
    FramePhaseSet set;
    const struct Row { const char* label; uint32_t width; uint32_t height; } rows[] = {
        {"720p", 1280, 720},
        {"1080p", 1920, 1080},
        {"1440p", 2560, 1440},
        {"4k", 3840, 2160},
    };
    for (const auto& row : rows) {
        const uint64_t bytes = static_cast<uint64_t>(row.width) * row.height * 4ull;
        PhaseReport report = measure_transfer_phases(adapter, row.width, row.height, bytes, row.label);
        if (!report.error.empty() && set.error.empty()) set.error = report.error;
        set.frames.push_back(std::move(report));
    }
    return set;
}

std::string format_frame_phases(const FramePhaseSet& set) {
    std::ostringstream out;
    if (!set.error.empty()) out << "frame_phase_error " << set.error << "\n";
    out << "frame_phases 720p 1080p 1440p 4k rgba8; 4k is a byte count and not an HDR mode\n";
    for (const auto& frame : set.frames) out << format_phases(frame);
    return out.str();
}

BandwidthStudy measure_bandwidth(const ListedAdapter& adapter_id) {
    BandwidthStudy study;
    try {
        constexpr uint32_t kWidth = 1280;
        constexpr uint32_t kHeight = 720;
        std::vector<uint32_t> image(static_cast<size_t>(kWidth) * kHeight);
        for (uint32_t y = 0; y < kHeight; ++y) {
            for (uint32_t x = 0; x < kWidth; ++x) {
                image[static_cast<size_t>(y) * kWidth + x] = (x & 255u) | ((y & 255u) << 8) | (((x + y) & 255u) << 16) | 0xff000000u;
            }
        }
        study.rows = compare_bandwidth(image, kWidth, kHeight);
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* selected = select_adapter(adapters, adapter_id, study.error);
        if (!selected) return study;
        const Pixels code = load_shader();
        Device source(*selected, kWidth, kHeight, 1);
        Device destination(*selected, kWidth, kHeight, 1);
        source.init(code);
        destination.init(code);
        study.same_adapter = true;
        CopyProbe probe(destination, source, false, 1);
        for (auto& row : study.rows) {
            if (!row.packed_bytes || row.packed_bytes % 4 || row.packed_bytes > source.bytes) {
                if (study.error.empty()) study.error = "a packed size does not fit the timed copy";
                continue;
            }
            const PhaseTiming timing = probe.run_phases(row.packed_bytes, 8);
            if (!timing.ok || !(timing.transfer_p50 > 0)) {
                if (study.error.empty()) study.error = "bandwidth transfer did not time";
                continue;
            }
            row.transfer_p50_ms = timing.transfer_p50;
            row.total_ms = row.conversion_ms + row.transfer_p50_ms;
            row.simulated = false;
        }
    } catch (const std::exception& ex) {
        study.error = ex.what();
    }
    return study;
}

DirtyStudy measure_dirty_tiles(const ListedAdapter& adapter_id) {
    DirtyStudy study;
    try {
        constexpr uint32_t kWidth = 128;
        constexpr uint32_t kHeight = 128;
        std::vector<uint32_t> base(static_cast<size_t>(kWidth) * kHeight, 0xff204060u);
        std::vector<uint32_t> next = base;
        for (uint32_t y = 0; y < 8; ++y) {
            for (uint32_t x = 0; x < 8; ++x) next[static_cast<size_t>(y) * kWidth + x] ^= 0x00ff00ffu;
        }
        study.rows = benchmark_dirty_tiles(base, next, kWidth, kHeight);
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* selected = select_adapter(adapters, adapter_id, study.error);
        if (!selected) return study;
        const Pixels code = load_shader();
        Device source(*selected, kWidth, kHeight, 1);
        Device destination(*selected, kWidth, kHeight, 1);
        source.init(code);
        destination.init(code);
        study.same_adapter = true;
        CopyProbe probe(destination, source, false, 1);
        for (auto& row : study.rows) {
            if (!row.valid || !row.packed_bytes || row.packed_bytes % 4 || row.packed_bytes > source.bytes) {
                if (study.error.empty()) study.error = "a dirty payload does not fit the timed copy";
                continue;
            }
            const PhaseTiming timing = probe.run_phases(row.packed_bytes, 4);
            if (!timing.ok || !(timing.transfer_p50 > 0)) {
                if (study.error.empty()) study.error = "dirty transfer did not time";
                continue;
            }
            row.device_timed = true;
            row.device_transfer_ms = timing.transfer_p50;
        }
    } catch (const std::exception& ex) {
        study.error = ex.what();
    }
    return study;
}

std::string format_dirty(const DirtyStudy& study) {
    std::ostringstream out;
    if (!study.error.empty()) out << "dirty_error " << study.error << "\n";
    out << "dirty_tiles experimental yes same_adapter " << (study.same_adapter ? "yes" : "no")
        << " history is not a second GPU\n";
    for (const auto& row : study.rows) {
        out << "dirty_row tile " << row.tile
            << " packed_bytes " << row.packed_bytes
            << " full_bytes " << row.full_bytes
            << " rects " << row.rects
            << " detect_ms " << row.detect_ms
            << " pack_ms " << row.pack_ms
            << " transfer_ms " << row.transfer_ms
            << " reconstruct_ms " << row.reconstruct_ms
            << " validate_ms " << row.validate_ms
            << " device_transfer_ms " << row.device_transfer_ms
            << " full_frame " << (row.full_frame ? "yes" : "no")
            << " valid " << (row.valid ? "yes" : "no")
            << " device_timed " << (row.device_timed ? "yes" : "no")
            << " " << row.fallback << "\n";
    }
    return out.str();
}

std::string format_bandwidth(const BandwidthStudy& study) {
    std::ostringstream out;
    if (!study.error.empty()) out << "bandwidth_error " << study.error << "\n";
    out << "bandwidth experimental yes same_adapter " << (study.same_adapter ? "yes" : "no")
        << " rgb10a2 is four bytes per pixel and is not an HDR mode\n";
    for (const auto& row : study.rows) {
        out << "bandwidth_row " << row.name
            << " source_bytes " << row.source_bytes
            << " packed_bytes " << row.packed_bytes
            << " conversion_ms " << row.conversion_ms
            << " transfer_p50_ms " << row.transfer_p50_ms
            << " total_ms " << row.total_ms
            << " mse " << row.mse
            << " psnr_db " << row.psnr_db
            << " exact " << (row.exact ? "yes" : "no")
            << " simulated " << (row.simulated ? "yes" : "no") << "\n";
    }
    return out.str();
}

ClockReport measure_clock(const ListedAdapter& adapter_id) {
    ClockReport report;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        const Adapter* selected = select_adapter(adapters, adapter_id, report.error);
        if (!selected) return report;
        const Adapter& adapter = *selected;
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
        << " peer no transfer_ms is readback plus host copy plus upload; pattern fill and tail clear are excluded; validation is separate\n";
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
    scene.budget_trace.estimate_ms = scheduler.estimate();
    scene.budget_trace.transfer_p95_ms = scheduler.path_p95(0);
    scene.budget_trace.process_p95_ms = scheduler.path_p95(1);
    scene.budget_trace.present_p95_ms = scheduler.path_p95(2);
    scene.budget_trace.samples = scheduler.sample_count();
    AsyncProbes recovery;
    for (int i = 0; i < frames; ++i) {
        const auto image = frame_at(i);
        const auto start = Clock::now();
        const Frame ticket{i, budget, scheduler.epoch()};
        const double predicted = scheduler.estimate() * (static_cast<double>(scheduler.pending()) + 1.0);
        const bool estimate_blocks = !(0.0 + predicted <= budget);
        const bool capacity_blocks = scheduler.pending() >= scheduler.capacity();
        const bool admitted = scheduler.admit(ticket, 0);
        if (!admitted) {
            if (capacity_blocks) ++scene.budget_trace.rejected_capacity;
            else if (estimate_blocks) ++scene.budget_trace.rejected_estimate;
            else ++scene.budget_trace.rejected_other;
            if (estimate_blocks) recovery.request(scheduler);
        }
        Pixels posted;
        if (admitted) posted = sharpen(image, i);
        const auto ready = Clock::now();
        const double spent = elapsed_ms(start, ready);
        const Pixels* budget_prior = previous_budget < 0 ? nullptr : &previous_budget_image;
        const bool accepted = admitted && content_ok(posted, image, i, previous_budget, budget_prior);
        const bool use_post = accepted && spent + scheduler.path_p95(2) <= budget;
        if (admitted && !accepted) {
            scene.output_ok = false;
            ++scene.budget_trace.content_reject;
        } else if (admitted && !use_post) {
            ++scene.budget_trace.present_guard;
        }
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
        const double trained_process = scheduler.path_p95(1);
        if (std::isfinite(trained_process) && recovery.collect(scheduler, trained_process)) ++scene.budget_trace.recovery_probes;
    }
    scene.budget_trace.final_estimate_ms = scheduler.estimate();
    scene.budget_trace.recovery_replaced = scheduler.recovery_replaced();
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

CommissionMode collect_commission_mode(const std::vector<ListedAdapter>& listed) {
    std::vector<CommissionAdapter> rows;
    rows.reserve(listed.size());
    const ListedAdapter* primary = nullptr;
    const ListedAdapter* secondary = nullptr;
    int nvidia = 0;
    for (const auto& adapter : listed) {
        rows.push_back(CommissionAdapter{adapter.name, adapter.pci, adapter.uuid, adapter.vendor});
        if (adapter.vendor != 0x10DEu || canonical_pci(adapter.pci).empty() || !uuid_identity_ok(adapter.uuid)) continue;
        ++nvidia;
        if (!primary && adapter.name.find("5090") != std::string::npos) primary = &adapter;
        else if (!secondary && adapter.name.find("5080") != std::string::npos) secondary = &adapter;
    }
    MeasuredPair link;
    if (nvidia >= 2 && primary && secondary && canonical_pci(primary->pci) != canonical_pci(secondary->pci)) {
        const LadderReport ladder = measure_staged_ladder(*primary, *secondary);
        link.attempted = true;
        link.same_adapter = ladder.same_adapter;
        link.source_index = ladder.source_index;
        link.destination_index = ladder.destination_index;
        link.source_pci = ladder.source_pci;
        link.destination_pci = ladder.destination_pci;
        link.peer = false;
        bool integrity = ladder.error.empty() && !ladder.rows.empty();
        double median = 0;
        for (const auto& row : ladder.rows) {
            if (!row.integrity || !row.has_time || row.peer || row.evidence != Evidence::HardwareTested) integrity = false;
            if (row.median_ms > median) median = row.median_ms;
        }
        link.integrity = integrity;
        link.hardware_tested = integrity && !ladder.same_adapter;
        link.median_ms = median;
    }
    return commission_measured(rows, link);
}

}  // namespace opensli
