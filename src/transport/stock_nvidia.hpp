#pragma once
#include "link.hpp"
#include <string>

namespace opensli {

struct StockField {
    bool known = false;
    int64_t value = 0;
    Evidence evidence = Evidence::Unknown;
    std::string source;
};

// A reading from the installed NVIDIA driver and the Windows device tree.
// Fields stay unknown when the source does not report them.
struct StockSnapshot {
    std::string error;
    std::string name;
    std::string pci;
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
    LinkHealth health = LinkHealth::Unknown;
    bool experimental_loaded = false;
    std::string detail;
};

StockSnapshot read_stock_nvidia();
std::string format_stock_snapshot(const StockSnapshot& snapshot);

}  // namespace opensli
