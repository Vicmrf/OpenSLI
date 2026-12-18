#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace opensli {

// A commissioning record is an adapter the caller already enumerated.
// The decision does not detect a cable, a dock, or a second GPU.
struct CommissionAdapter {
    std::string name;
    std::string pci;
    std::string uuid;
    uint32_t vendor = 0;
};

struct CommissionDecision {
    bool ready = false;
    bool pending = true;
    bool distinct = false;
    std::string reason;
};

// Ready means two distinct NVIDIA records name a 5090 and a 5080.
// Peer DMA, USB4, OCuLink, and the AOOSTAR AG03 stay unverified until measured.
inline CommissionDecision commission_pair(const std::vector<CommissionAdapter>& adapters) {
    CommissionDecision decision;
    const CommissionAdapter* primary = nullptr;
    const CommissionAdapter* secondary = nullptr;
    int nvidia = 0;
    for (const auto& adapter : adapters) {
        if (adapter.vendor != 0x10DEu || adapter.pci.empty() || adapter.uuid.empty()) continue;
        ++nvidia;
        if (!primary && adapter.name.find("5090") != std::string::npos) primary = &adapter;
        else if (!secondary && adapter.name.find("5080") != std::string::npos) secondary = &adapter;
    }
    if (!primary || !secondary) {
        decision.pending = true;
        decision.ready = false;
        decision.reason = nvidia < 2
                              ? "The second adapter is not connected. The AOOSTAR AG03 is the planned enclosure and was not detected. "
                                "No USB4, OCuLink, or peer measurement was invented."
                              : "A 5090 and a 5080 were not both present. No dock or peer path was claimed.";
        return decision;
    }
    if (primary->pci == secondary->pci || primary->uuid == secondary->uuid) {
        decision.pending = false;
        decision.ready = false;
        decision.distinct = false;
        decision.reason = "The 5090 and 5080 records are not distinct adapters. Measurement stays closed.";
        return decision;
    }
    decision.pending = false;
    decision.ready = true;
    decision.distinct = true;
    decision.reason = "The 5090 and 5080 records are distinct. Staged copies may be measured. "
                      "Peer DMA, USB4, OCuLink, and the AOOSTAR AG03 stay unverified until those readings exist.";
    return decision;
}

}  // namespace opensli
