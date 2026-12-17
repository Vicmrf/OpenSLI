#pragma once
#include <cstdint>
#include <string>

namespace opensli {

struct Dx12Probe {
    bool device_ok = false;
    bool hardware = false;
    bool copy_ok = false;
    std::string name;
    std::string error;
};

Dx12Probe probe_d3d12();

}  // namespace opensli
