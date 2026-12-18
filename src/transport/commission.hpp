#pragma once
#include "identity.hpp"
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

inline bool pci_identity_ok(const std::string& pci) { return !canonical_pci(pci).empty(); }

inline bool uuid_identity_ok(const std::string& uuid) {
    const std::string hex = canonical_uuid(uuid);
    if (hex.empty()) return false;
    for (char ch : hex) {
        if (ch != '0') return true;
    }
    return false;
}

// Ready means two distinct NVIDIA records name a 5090 and a 5080.
// Peer DMA, USB4, OCuLink, and the AOOSTAR AG03 stay unverified until measured.
inline std::vector<CommissionAdapter> normalized_adapters(const std::vector<CommissionAdapter>& adapters) {
    std::vector<CommissionAdapter> out;
    out.reserve(adapters.size());
    for (const auto& adapter : adapters) {
        CommissionAdapter row = adapter;
        row.pci = canonical_pci(adapter.pci);
        row.uuid = canonical_uuid(adapter.uuid);
        out.push_back(row);
    }
    return out;
}

inline CommissionDecision commission_pair(const std::vector<CommissionAdapter>& adapters) {
    CommissionDecision decision;
    const std::vector<CommissionAdapter> rows = normalized_adapters(adapters);
    for (size_t i = 0; i < adapters.size(); ++i) {
        const auto& adapter = adapters[i];
        if (adapter.pci.empty() && adapter.uuid.empty()) continue;
        if (rows[i].pci.empty() || !uuid_identity_ok(adapter.uuid)) {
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
    for (const auto& adapter : rows) {
        if (adapter.vendor != 0x10DEu || adapter.pci.empty() || !uuid_identity_ok(adapter.uuid)) continue;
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

// Caller-supplied evidence. This suite does not detect a dock, a cable, or a second GPU.
struct CommissionEvidence {
    bool dock_present = false;
    bool gpu_on_dock = false;
    bool route_verified = false;
    bool distinct_devices_measured = false;
    bool peer_integrity = false;
    bool usb4_gpu_path = false;
    bool oculink_gpu_path = false;
    bool secondary_present = false;
};

struct CommissionCheck {
    std::string name;
    bool closed = true;
    bool hardware = false;
    std::string detail;
};

struct CommissionSuite {
    CommissionDecision pair;
    bool physical_ready = false;
    std::vector<CommissionCheck> checks;
};

// Ready for a physical 5090 + 5080 run only when the pair is distinct and every
// required reading was supplied by the caller. Peer DMA stays closed here.
inline CommissionSuite commission_physical(const std::vector<CommissionAdapter>& adapters, const CommissionEvidence& evidence = {}) {
    CommissionSuite suite;
    suite.pair = commission_pair(adapters);
    auto add = [&](const char* name, bool closed, bool hardware, const std::string& detail) {
        suite.checks.push_back(CommissionCheck{name, closed, hardware, detail});
    };
    add("pair", !suite.pair.ready, suite.pair.ready && evidence.distinct_devices_measured,
        suite.pair.reason.empty() ? "No commissioning pair was evaluated." : suite.pair.reason);
    add("ag03", !(evidence.dock_present && evidence.gpu_on_dock), evidence.dock_present && evidence.gpu_on_dock,
        evidence.dock_present && evidence.gpu_on_dock
            ? "The caller asserted that the AOOSTAR AG03 holds the secondary GPU. This function did not detect it."
            : "The AOOSTAR AG03 is not detected. A USB4 controller elsewhere is not the dock.");
    add("route", !evidence.route_verified, evidence.route_verified,
        evidence.route_verified ? "The caller asserted a verified route." : "The GPU route is not a verified USB4, OCuLink, or internal dual-GPU path.");
    add("usb4", !evidence.usb4_gpu_path, false,
        "A USB4 GPU path is not claimed. The product name does not identify the cable.");
    add("oculink", !evidence.oculink_gpu_path, false,
        "An OCuLink GPU path is not claimed.");
    add("peer", true, false, "Peer DMA stays closed. An asserted integrity flag is not a timed copy.");
    add("secondary-present", !evidence.secondary_present, false,
        evidence.secondary_present ? "The caller asserted a secondary present. It is not a measurement from this suite."
                                   : "Secondary presentation stays unmeasured.");
    suite.physical_ready = suite.pair.ready && suite.pair.distinct && evidence.dock_present && evidence.gpu_on_dock &&
                           evidence.route_verified && evidence.distinct_devices_measured;
    return suite;
}

}  // namespace opensli
