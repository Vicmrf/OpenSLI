#include "paths.hpp"
#include "../transport/copies.hpp"
#include "../transport/probe.hpp"
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>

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

LadderReport measure_staged_ladder() {
    LadderReport report;
    report.same_adapter = true;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        if (adapters.size() != 1) throw std::runtime_error("the staged ladder needs the single enumerated adapter");
        const Pixels code = load_shader();
        Device source(adapters[0], 8192, 8192, 1);
        Device destination(adapters[0], 8192, 8192, 1);
        source.init(code);
        destination.init(code);
        for (bool to_destination : {true, false}) {
            Device& dst = to_destination ? destination : source;
            Device& src = to_destination ? source : destination;
            CopyProbe probe(dst, src, false, 1);
            for (int step = 0; step < kTransferSteps; ++step) {
                const uint64_t bytes = transfer_step_bytes(step);
                LadderRow row;
                row.bytes = bytes;
                row.a_to_b = to_destination;
                row.same_adapter = true;
                const auto timing = probe.run(bytes, 3);
                const auto published = publish_probe(ProbeBlock::None, timing.ok, timing.samples, timing.median_ms,
                                                      timing.p95_ms, timing.p99_ms);
                row.integrity = published.integrity;
                row.has_time = published.has_time;
                row.samples = published.samples;
                row.median_ms = published.median_ms;
                row.p95_ms = published.p95_ms;
                row.p99_ms = published.p99_ms;
                row.evidence = published.integrity && published.has_time ? Evidence::HardwareTested : Evidence::Unknown;
                row.peer = false;
                report.rows.push_back(row);
            }
        }
    } catch (const std::exception& ex) {
        report.error = ex.what();
        for (auto& row : report.rows) {
            row.has_time = false;
            row.integrity = false;
            row.evidence = Evidence::Unknown;
            row.median_ms = row.p95_ms = row.p99_ms = 0;
        }
    }
    return report;
}

std::string format_ladder(const LadderReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "ladder_error " << report.error << "\n";
    out << "ladder same_adapter " << (report.same_adapter ? "yes" : "no")
        << " peer no evidence label follows each verified staged copy\n";
    for (const auto& row : report.rows) {
        out << "staged bytes " << row.bytes << " direction " << (row.a_to_b ? "a-to-b" : "b-to-a")
            << " samples " << row.samples << " median_ms " << row.median_ms << " p95_ms " << row.p95_ms
            << " p99_ms " << row.p99_ms << " integrity " << (row.integrity ? "yes" : "no")
            << " evidence " << evidence_label(row.evidence) << " same_adapter yes peer no\n";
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
    auto sharpen = [&] {
        device.post(source, 1, 1, 0, true, {});
        report.primary_frame = device.collect();
        for (auto& pixel : report.primary_frame) {
            if ((pixel >> 24) != 1u) throw std::runtime_error("Post identity error");
            pixel |= 0xff000000u;
        }
    };

    // Warm both paths outside the measured series.
    present(source, id);
    sharpen();
    present(report.primary_frame, id);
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
        const double call = present(report.primary_frame, id);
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
        const bool use_post = admitted && spent + scheduler.path_p95(2) <= budget_ms;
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
    MovingScene scene;
    scene.hz = hz;
    scene.output_ok = true;
    FrameOrder native_order, post_order;
    present(frame_at(0), id);
    present_opaque(sharpen(frame_at(0), 0));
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
        const OutputFault fault = classify_processed_output(posted, i, previous_post, &image, prior);
        if (fault == OutputFault::Ok) {
            const int found = processed_tag_index(posted);
            const int before = post_order.accepted;
            post_order.observe(found);
            if (post_order.ok && post_order.accepted == before + 1) {
                ++scene.identity_post_source;
                previous_post = found;
                previous_post_image = posted;
            }
        } else {
            post_order.ok = false;
            scene.output_ok = false;
        }
        present_opaque(posted);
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
        const bool use_post = admitted && spent + scheduler.path_p95(2) <= budget;
        if (use_post) {
            const Pixels* prior = previous_budget < 0 ? nullptr : &previous_budget_image;
            if (classify_processed_output(posted, i, previous_budget, &image, prior) != OutputFault::Ok) scene.output_ok = false;
            else {
                previous_budget = processed_tag_index(posted);
                previous_budget_image = posted;
            }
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
            if (classify_processed_output(posted, i, previous_mixed, &image, prior) != OutputFault::Ok) scene.output_ok = false;
            else {
                previous_mixed = processed_tag_index(posted);
                previous_mixed_image = posted;
                ++scene.mixed_checked;
            }
            present_opaque(posted);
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
    scene.cycles.detail = "repeatable moving scene. Native identity is the marker. Processed identity is the shader tag "
                          "on the collected output. Mixed fallback checks the buffer that was presented. "
                          "Totals include upload and the presentation fence. Primary also includes sharpen and readback. "
                          "refresh_hz " + std::to_string(hz) + ". No scanout or photon timing.";
    return scene;
}

}  // namespace opensli
