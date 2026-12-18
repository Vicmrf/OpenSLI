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

// A staged-copy result supplied by a measurement. Flags alone are not a result.
struct MeasuredPair {
    bool attempted = false;
    bool integrity = false;
    bool same_adapter = true;
    bool hardware_tested = false;
    bool peer = false;
    int source_index = -1;
    int destination_index = -1;
    std::string source_pci;
    std::string destination_pci;
    double median_ms = 0;
};

struct CommissionMode {
    CommissionDecision pair;
    MeasuredPair link;
    bool single_gpu = true;
    bool measurement_ran = false;
    bool dual_verified = false;
    std::string detail;
};

// Indices into the same adapter vector. `call` is true only when both rows have a
// canonical PCI address and a non-zero UUID, and those two identities differ in both fields.
struct DualMeasureGate {
    bool call = false;
    int source = -1;
    int destination = -1;
};

inline DualMeasureGate gate_staged_ladder(const std::vector<CommissionAdapter>& adapters) {
    DualMeasureGate gate;
    const std::vector<CommissionAdapter> rows = normalized_adapters(adapters);
    // Consistent with commission_pair: a malformed identity is a rejection,
    // not a row to skip in favour of a later record.
    for (size_t i = 0; i < adapters.size(); ++i) {
        if (adapters[i].pci.empty() && adapters[i].uuid.empty()) continue;
        if (rows[i].pci.empty() || !uuid_identity_ok(adapters[i].uuid)) return gate;
    }
    // No canonical PCI address or UUID may appear twice, under any spelling.
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].pci.empty()) continue;
        for (size_t j = i + 1; j < rows.size(); ++j) {
            if (rows[i].pci == rows[j].pci || rows[i].uuid == rows[j].uuid) return gate;
        }
    }
    int source = -1;
    int destination = -1;
    int primaries = 0;
    int secondaries = 0;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const CommissionAdapter& row = rows[static_cast<size_t>(i)];
        if (row.vendor != 0x10DEu) continue;
        if (!pci_identity_ok(row.pci) || !uuid_identity_ok(row.uuid)) return gate;
        if (row.name.find("5090") != std::string::npos) {
            ++primaries;
            source = i;
        } else if (row.name.find("5080") != std::string::npos) {
            ++secondaries;
            destination = i;
        }
    }
    // An ambiguous duplicate 5090 or 5080 record never silently selects a pair.
    if (primaries != 1 || secondaries != 1 || source < 0 || destination < 0 || source == destination) return gate;
    const CommissionAdapter& primary = rows[static_cast<size_t>(source)];
    const CommissionAdapter& secondary = rows[static_cast<size_t>(destination)];
    if (primary.pci == secondary.pci || primary.uuid == secondary.uuid) return gate;
    gate.call = true;
    gate.source = source;
    gate.destination = destination;
    return gate;
}

// The measurement function runs only after the gate accepts the pair.
template <class Measure>
int measure_if_distinct(const std::vector<CommissionAdapter>& adapters, Measure&& measure) {
    const DualMeasureGate gate = gate_staged_ladder(adapters);
    if (!gate.call) return 0;
    measure(gate);
    return 1;
}

// One adapter never becomes a dual result, even if a link record is attached.
// Two adapters are verified only when a staged copy between them was measured.
inline CommissionMode commission_measured(const std::vector<CommissionAdapter>& adapters, const MeasuredPair& link = {}) {
    CommissionMode mode;
    mode.pair = commission_pair(adapters);
    mode.link = link;
    int nvidia = 0;
    std::string primary_pci;
    std::string secondary_pci;
    for (const auto& adapter : normalized_adapters(adapters)) {
        if (adapter.vendor != 0x10DEu || adapter.pci.empty() || !uuid_identity_ok(adapter.uuid)) continue;
        ++nvidia;
        if (primary_pci.empty() && adapter.name.find("5090") != std::string::npos) primary_pci = adapter.pci;
        else if (secondary_pci.empty() && adapter.name.find("5080") != std::string::npos) secondary_pci = adapter.pci;
    }
    mode.single_gpu = nvidia < 2 || !mode.pair.ready || !mode.pair.distinct;
    if (mode.single_gpu) {
        mode.measurement_ran = false;
        mode.dual_verified = false;
        mode.detail = "One adapter is present. Dual-adapter measurement was not run.";
        return mode;
    }
    const std::string source = canonical_pci(link.source_pci);
    const std::string destination = canonical_pci(link.destination_pci);
    const bool endpoints = !source.empty() && !destination.empty() && source != destination &&
                           ((source == primary_pci && destination == secondary_pci) ||
                            (source == secondary_pci && destination == primary_pci));
    const bool measured = link.attempted && link.integrity && link.hardware_tested && !link.same_adapter && !link.peer &&
                          link.source_index >= 0 && link.destination_index >= 0 && link.source_index != link.destination_index &&
                          link.median_ms > 0 && endpoints;
    mode.measurement_ran = link.attempted;
    mode.dual_verified = measured;
    mode.detail = measured ? "Staged copies between the 5090 and 5080 passed. Peer DMA stays closed. This is not a USB4 or OCuLink attribution."
                           : "Two adapters are recorded. A verified staged copy between them is not in this result.";
    return mode;
}

}  // namespace opensli
