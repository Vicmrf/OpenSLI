#pragma once
#include "link.hpp"
#include <atomic>
#include <chrono>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace opensli {

struct StockField {
    bool known = false;
    int64_t value = 0;
    Evidence evidence = Evidence::Unknown;
    std::string source;
};

// Identity supplied by the caller from Vulkan. An empty list does not select a GPU.
struct ExternalGpuId {
    std::string pci;
    std::string uuid_hex;
};

struct LinkReading {
    std::string error;
    std::string pci;
    StockField gen_current;
    StockField gen_max;
    StockField width_current;
    StockField width_max;
};

// One stock query row. A row is selected only when its PCI address and UUID
// agree with a caller-supplied Vulkan adapter and a Windows device node.
struct StockGpu {
    std::string name;
    std::string pci;
    std::string uuid;
    std::string instance_id;
    StockField gen_current;
    StockField gen_max;
    StockField width_current;
    StockField width_max;
    StockField bar1_bytes;
    bool vulkan_matched = false;
    bool devnode_matched = false;
};

struct StockSnapshot {
    std::string error;
    std::string name;
    std::string pci;
    std::string uuid;
    std::string instance_id;
    std::string driver_version;
    StockField gen_current;
    StockField gen_max;
    StockField width_current;
    StockField width_max;
    StockField bar1_bytes;
    StockField resizable_bar;
    bool usb4_controller = false;
    Evidence usb4_evidence = Evidence::Unknown;
    bool gpu_on_usb4 = false;
    PhysicalRoute route = PhysicalRoute::Unknown;
    Evidence route_evidence = Evidence::Unknown;
    bool below_maximum = false;
    bool degraded_since_baseline = false;
    bool replaced = false;
    bool assumed_first = false;
    bool vulkan_matched = false;
    bool devnode_matched = false;
    int selected = -1;
    int adapter_count = 0;
    int vulkan_count = 0;
    LinkHealth health = LinkHealth::Unknown;
    bool experimental_loaded = false;
    std::string detail;
    std::vector<StockGpu> gpus;
};

struct LinkSample {
    std::string timestamp;
    std::string pci;
    std::string error;
    StockField utilization;
    StockField gen_current;
    StockField gen_max;
    StockField width_current;
    StockField width_max;
    bool matches_query = false;
};

// Windows PCI device property for one node. A missing property stays unknown.
struct PortLink {
    std::string role;
    std::string error;
    StockField speed;
    StockField width;
    StockField max_speed;
    StockField max_width;
    int generation = 0;
    std::string hardware_id;
};

struct LinkPhaseReport {
    LinkReading idle;
    LinkReading during;
    LinkReading after;
    std::vector<LinkSample> load_checks;
    PortLink gpu_port;
    PortLink parent_port;
    PortLink upstream_port;
    int upstream_hops = 0;
    int ancestors_walked = 0;
    std::string ancestor_ids;
    std::string port_note;
    std::string note;
    std::string error;
};

void read_upstream_link(const std::string& pci, PortLink& gpu, PortLink& parent, PortLink& upstream, int& hops,
                        std::string& ancestors, int& walked);

StockSnapshot read_stock_nvidia(const std::vector<ExternalGpuId>& vulkan, const std::string& baseline_path = {}, int prefer = 0);
LinkSample read_link_sample(const std::string& pci);
LinkReading read_nvidia_link(const std::string& pci);
std::string format_stock_snapshot(const StockSnapshot& snapshot);
std::string format_link_phases(const LinkPhaseReport& report);

inline std::string explain_link_phases(const LinkReading& idle, const LinkReading& during, const LinkReading& after) {
    if (!idle.width_current.known || !during.width_current.known || !after.width_current.known ||
        !during.width_max.known) {
        return "A link phase was missing. No width was invented, and no firmware was changed.";
    }
    const auto idle_w = idle.width_current.value;
    const auto load_w = during.width_current.value;
    const auto after_w = after.width_current.value;
    const auto max_w = during.width_max.value;
    if (load_w > idle_w && after_w < load_w) {
        return "Current width rose while the GPU was busy and fell after the load. "
               "The lower idle reading is not a USB4 attribution. No firmware was changed.";
    }
    if (load_w == max_w) {
        return "The width during load matched the reported maximum. "
               "A lower idle width is not, by itself, a degradation event. No firmware was changed.";
    }
    if (load_w < max_w) {
        return "Current width stayed below the maximum while the GPU was busy. "
               "This is the negotiated reading from the stock driver, not a USB4 attribution. No firmware was changed.";
    }
    return "Idle, loaded, and post-load widths were read. No firmware was changed.";
}

inline std::string explain_upstream(const PortLink& gpu, const PortLink& parent, const PortLink& upstream, int hops, const LinkReading& during) {
    std::ostringstream out;
    out << "Windows PCI properties were read while the GPU was busy.";
    if (gpu.width.known) {
        out << " GPU endpoint speed code " << gpu.speed.value;
        if (gpu.generation > 0) out << " gen " << gpu.generation;
        out << " width " << gpu.width.value << ".";
    } else {
        out << " GPU endpoint link width was not reported.";
    }
    if (parent.width.known) {
        out << " Immediate parent speed code " << parent.speed.value;
        if (parent.generation > 0) out << " gen " << parent.generation;
        out << " width " << parent.width.value << ".";
    } else {
        out << " Immediate parent link width was not reported.";
    }
    if (upstream.width.known) {
        out << " Upstream hop " << hops << " speed code " << upstream.speed.value;
        if (upstream.generation > 0) out << " gen " << upstream.generation;
        out << " width " << upstream.width.value << ".";
        if (during.width_current.known && gpu.width.known && upstream.width.value == gpu.width.value &&
            during.width_current.value == gpu.width.value)
            out << " The GPU endpoint, upstream bridge, and nvidia-smi width agree.";
        else if (during.width_current.known)
            out << " The upstream width and the GPU width are both kept.";
    } else {
        out << " No upstream bridge reported a link width.";
    }
    out << " No firmware, driver, or security setting was changed. This is not a USB4 attribution.";
    return out.str();
}

// `busy` is called on a side thread and must keep the selected GPU submitted
// until `run` becomes false. It sets `ready` after the first submission.
template <typename Busy>
LinkPhaseReport measure_link_phases(const std::string& pci, Busy&& busy) {
    LinkPhaseReport report;
    report.idle = read_nvidia_link(pci);
    std::atomic<bool> run{true};
    std::atomic<bool> ready{false};
    std::thread worker([&] { busy(run, ready); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!ready.load() && run.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!ready.load()) {
        run.store(false);
        worker.join();
        report.error = "the GPU load did not start";
        report.note = explain_link_phases(report.idle, report.during, report.after);
        return report;
    }
    report.during = read_nvidia_link(pci);
    read_upstream_link(pci, report.gpu_port, report.parent_port, report.upstream_port, report.upstream_hops,
                       report.ancestor_ids, report.ancestors_walked);
    report.load_checks.push_back(read_link_sample(pci));
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    report.load_checks.push_back(read_link_sample(pci));
    bool matched = !report.load_checks.empty();
    for (auto& sample : report.load_checks) {
        sample.matches_query = sample.error.empty() && sample.gen_current.known && sample.width_current.known &&
                               report.during.gen_current.known && report.during.width_current.known &&
                               sample.gen_current.value == report.during.gen_current.value &&
                               sample.width_current.value == report.during.width_current.value;
        matched = matched && sample.matches_query;
    }
    run.store(false);
    worker.join();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    report.after = read_nvidia_link(pci);
    report.note = explain_link_phases(report.idle, report.during, report.after);
    report.port_note = explain_upstream(report.gpu_port, report.parent_port, report.upstream_port, report.upstream_hops, report.during);
    report.note += matched ? " The query-gpu generation and width matched nvidia-smi -q during load."
                           : " A query-gpu load sample did not match nvidia-smi -q. Both readings are reported. No firmware was changed.";
    if (!report.idle.gen_current.known || !report.during.gen_current.known || !report.after.gen_current.known) {
        report.error = "a link phase was not read";
    }
    return report;
}

}  // namespace opensli
