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
    bool rejected = false;
    std::string reason;
};

inline bool pci_identity_ok(const std::string& pci) {
    if (pci.size() != 12 || pci[4] != ':' || pci[7] != ':' || pci[10] != '.') return false;
    auto hex = [](char ch) {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    for (int index : {0, 1, 2, 3, 5, 6, 8, 9}) {
        if (hex(pci[static_cast<size_t>(index)]) < 0) return false;
    }
    const int device = hex(pci[8]) * 16 + hex(pci[9]);
    const int function = hex(pci[11]);
    return device >= 0 && device <= 0x1f && function >= 0 && function <= 7;
}

inline bool uuid_identity_ok(const std::string& uuid) {
    if (uuid.size() != 32) return false;
    bool any = false;
    for (char ch : uuid) {
        const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        if (!hex) return false;
        if (ch != '0') any = true;
    }
    return any;
}

// Ready means two distinct NVIDIA records name a 5090 and a 5080.
// Peer DMA, USB4, OCuLink, and the AOOSTAR AG03 stay unverified until measured.
inline CommissionDecision commission_pair(const std::vector<CommissionAdapter>& adapters) {
    CommissionDecision decision;
    for (const auto& adapter : adapters) {
        if (adapter.pci.empty() && adapter.uuid.empty()) continue;
        if (!pci_identity_ok(adapter.pci) || !uuid_identity_ok(adapter.uuid)) {
            decision.pending = false;
            decision.ready = false;
            decision.rejected = true;
            decision.reason = "An adapter identity is not a PCI address and a non-zero UUID. Commissioning stays closed.";
            return decision;
        }
    }
    const CommissionAdapter* primary = nullptr;
    const CommissionAdapter* secondary = nullptr;
    int nvidia = 0;
    for (const auto& adapter : adapters) {
        if (adapter.vendor != 0x10DEu || !pci_identity_ok(adapter.pci) || !uuid_identity_ok(adapter.uuid)) continue;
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
        decision.rejected = true;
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
