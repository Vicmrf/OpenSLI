#pragma once
#include "link.hpp"
#include <atomic>
#include <chrono>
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

struct LinkPhaseReport {
    LinkReading idle;
    LinkReading during;
    LinkReading after;
    std::string note;
    std::string error;
};

StockSnapshot read_stock_nvidia(const std::vector<ExternalGpuId>& vulkan, const std::string& baseline_path = {});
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
    run.store(false);
    worker.join();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    report.after = read_nvidia_link(pci);
    report.note = explain_link_phases(report.idle, report.during, report.after);
    if (!report.idle.gen_current.known || !report.during.gen_current.known || !report.after.gen_current.known) {
        report.error = "a link phase was not read";
    }
    return report;
}

}  // namespace opensli
