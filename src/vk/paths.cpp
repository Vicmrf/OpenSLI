#include "paths.hpp"
#include "../bridge.hpp"
#include "../transport/probe.hpp"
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

Pixels load_shader() {
    std::ifstream file("orbit.spv", std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("orbit.spv is not in the working directory");
    const auto bytes = static_cast<std::streamoff>(file.tellg());
    if (bytes < 20 || bytes > 2000000 || bytes % 4) throw std::runtime_error("orbit.spv is damaged");
    Pixels code(static_cast<size_t>(bytes) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), bytes);
    if (!file || code[0] != 0x07230203) throw std::runtime_error("orbit.spv is not SPIR-V");
    return code;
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

void append_copy(std::vector<PathMeasurement>& out, const char* name, uint64_t bytes, bool to_primary, bool same,
                 const Bridge::CopyTiming& timing) {
    const char* direction = to_primary ? "secondary-to-primary" : "primary-to-secondary";
    if (!timing.ok) {
        const ProbeBlock block = classify_transport_failure(timing.error.c_str());
        const PublishedProbe published =
            publish_probe(block, false, timing.samples, timing.median_ms, timing.p95_ms, timing.p99_ms);
        std::string detail;
        const bool named = block == ProbeBlock::MissingExtension || block == ProbeBlock::UnsupportedTransferBuffer ||
                           timing.error.find("integrity") != std::string::npos ||
                           timing.error.find("pattern") != std::string::npos;
        if (!named) detail = timing.error;
        out.push_back(make_row(name, bytes, direction, same, kTransportPattern, published, detail));
        return;
    }
    const PublishedProbe published =
        publish_probe(ProbeBlock::None, true, timing.samples, timing.median_ms, timing.p95_ms, timing.p99_ms);
    out.push_back(make_row(name, bytes, direction, same, kTransportPattern, published, {}));
}

void measure_pair(std::vector<PathMeasurement>& out, Device& primary, Device& secondary, bool same) {
    Bridge bridge(primary, secondary);
    constexpr uint64_t kSizes[] = {65536ull, 230400ull};
    constexpr U kSamples = 7;
    for (uint64_t bytes : kSizes) {
        append_copy(out, "staged", bytes, true, same, bridge.measure_copy(bytes, true, kSamples));
        append_copy(out, "staged", bytes, false, same, bridge.measure_copy(bytes, false, kSamples));
    }
    const std::string shared_error = bridge.prepare_shared();
    if (!shared_error.empty()) {
        const ProbeBlock block = classify_transport_failure(shared_error.c_str());
        if (block == ProbeBlock::MissingExtension || block == ProbeBlock::UnsupportedTransferBuffer) {
            const PublishedProbe published = publish_probe(block, false, 1, 1, 1, 1);
            out.push_back(make_row("shared-host", 0, "n/a", same, 0, published, {}));
        } else {
            PathMeasurement failed;
            failed.name = "shared-host";
            failed.direction = "n/a";
            failed.same_adapter = same;
            failed.detail = shared_error;
            out.push_back(failed);
        }
        return;
    }
    for (uint64_t bytes : kSizes) {
        append_copy(out, "shared-host", bytes, true, same, bridge.measure_copy(bytes, true, kSamples));
        append_copy(out, "shared-host", bytes, false, same, bridge.measure_copy(bytes, false, kSamples));
    }
}

}  // namespace

TransportReport measure_transports() {
    TransportReport report;
    try {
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
        const bool same = adapters.size() < 2;
        const Adapter& primary = adapters[0];
        const Adapter& secondary = same ? adapters[0] : adapters[1];
        const Pixels code = load_shader();
        Device primary_device(primary, 320, 180, 1);
        Device secondary_device(secondary, 320, 180, 1);
        primary_device.init(code);
        secondary_device.init(code);
        measure_pair(report.paths, primary_device, secondary_device, same);
        PathMeasurement peer;
        peer.name = "peer";
        peer.same_adapter = same;
        // External handle support alone cannot establish peer access.
        peer.supported = false;
        peer.detail = same ? "one physical device; direct peer copy was not attempted"
                           : "peer copy requires a passing integrity check before use";
        if (!same) peer.detail += "; integrity check is not implemented for this pair yet";
        report.paths.push_back(peer);
    } catch (const std::exception& ex) {
        report.error = ex.what();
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

std::string format_transport_report(const TransportReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "error " << report.error << "\n";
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
            out << " pattern 0x" << std::hex << path.pattern << std::dec;
        } else {
            out << " pattern n/a";
        }
        if (path.has_time) {
            out << " samples " << path.samples << " median_ms " << path.median_ms << " p95_ms " << path.p95_ms
                << " p99_ms " << path.p99_ms;
        }
        out << " detail " << path.detail << "\n";
    }
    out << "cable unknown (cable not detected)\n";
    out << "input_to_photon not instrumented\n";
    return out.str();
}

}  // namespace opensli
