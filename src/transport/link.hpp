#pragma once
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>

namespace opensli {

// Coarse copy path. Peer stays unselected until every gate in decide_route passes.
enum class TransportPath { Staged, SharedHost, Peer, Unavailable };

enum class DriverBackend { StockNvidia, ExperimentalNvdriver, External };

enum class PeerCapability { Unknown, Advertised, Absent };
enum class PeerActivation { NotAttempted, Failed, Activated };
enum class PeerIntegrity { NotChecked, Failed, Passed };
enum class PhysicalRoute { Unknown, Internal, Usb4, Thunderbolt, Oculink, HostBridge };
enum class PeerPerformance { Unverified, Measured };
enum class LinkHealth { Unknown, Stable, Degraded, Disconnected };
enum class CopyClass { Unpublished, HostStaged, Peer, SilentHostStaged, Corrupt };

// Simulated is a CPU stand-in. Detected was read from the stock stack.
// Activated means an enable call succeeded. Verified means a pattern check passed.
// Hardware-tested means that check was timed on a physical device. A lower
// reading must not be stored as a higher one.
enum class Evidence { Unknown = 0, Simulated = 1, Detected = 2, Activated = 3, Verified = 4, HardwareTested = 5 };

inline bool evidence_within(Evidence value, Evidence ceiling) {
    return static_cast<int>(value) <= static_cast<int>(ceiling);
}

struct ObservedValue {
    bool known = false;
    int64_t value = 0;
    Evidence evidence = Evidence::Unknown;
};

inline ObservedValue observe_value(bool known, int64_t value, Evidence evidence, Evidence ceiling) {
    ObservedValue out;
    if (!known || !evidence_within(evidence, ceiling)) return out;
    out.known = true;
    out.value = value;
    out.evidence = evidence;
    return out;
}

inline const char* evidence_label(Evidence evidence) {
    switch (evidence) {
    case Evidence::Simulated: return "simulated";
    case Evidence::Detected: return "detected";
    case Evidence::Activated: return "activated";
    case Evidence::Verified: return "verified";
    case Evidence::HardwareTested: return "hardware-tested";
    case Evidence::Unknown: break;
    }
    return "unknown";
}
enum class FallbackReason {
    None,
    FalseAdvertisement,
    ActivationFailed,
    IntegrityFailed,
    RouteUnverified,
    SilentStaging,
    LinkDegraded,
    AdapterDisconnected,
    BarTooSmall,
    StagedUnverified
};

// A physical reading must set verified. Filled-in numbers without that flag stay unknown.
struct TopologyObservation {
    int capable_gen = 0;
    int negotiated_gen = 0;
    int capable_width = 0;
    int negotiated_width = 0;
    bool verified = false;
};

struct PcieLink {
    int capable_gen = 0;
    int negotiated_gen = 0;
    int capable_width = 0;
    int negotiated_width = 0;
    bool verified = false;
    const char* detail = "PCIe generation and width are unverified";
};

struct BarObservation {
    uint64_t aperture_bytes = 0;
    bool resizable_bar = false;
    bool verified = false;
};

struct Bar1Info {
    uint64_t aperture_bytes = 0;
    bool resizable_bar = false;
    bool resize_attempted = false;
    bool verified = false;
    const char* detail = "BAR1 aperture is unverified";
};

struct RouteFacts {
    bool staged_integrity = false;
    bool shared_supported = false;
    bool shared_integrity = false;
    bool distinct_devices = false;
    PeerCapability capability = PeerCapability::Unknown;
    PeerActivation activation = PeerActivation::NotAttempted;
    PeerIntegrity integrity = PeerIntegrity::NotChecked;
    bool route_verified = false;
    PhysicalRoute route = PhysicalRoute::Unknown;
    bool silent_host_staged = false;
    LinkHealth link = LinkHealth::Unknown;
    bool bar_verified = false;
    uint64_t bar_aperture = 0;
    uint64_t transfer_bytes = 0;
    bool performance_verified = false;
};

struct RouteDecision {
    TransportPath path = TransportPath::Unavailable;
    FallbackReason why = FallbackReason::StagedUnverified;
    bool publish_peer_performance = false;
};

// One function per gate. A null function leaves that gate untouched.
// Capability must not imply activation, integrity, route, or performance.
struct BackendFns {
    PeerCapability (*capability)(const void* ctx) = nullptr;
    PeerActivation (*activation)(const void* ctx) = nullptr;
    PeerIntegrity (*integrity)(const void* ctx) = nullptr;
    PhysicalRoute (*route)(const void* ctx, bool* verified) = nullptr;
    bool (*performance_verified)(const void* ctx) = nullptr;
    bool (*silent_staged)(const void* ctx) = nullptr;
    bool (*available)(const void* ctx) = nullptr;
};

// Stock NVIDIA is the built-in adapter. An experimental adapter is selectable
// only when opt_in is set. OpenSLI does not load the driver behind the adapter.
struct BackendAdapter {
    DriverBackend id = DriverBackend::StockNvidia;
    const char* name = "stock-nvidia";
    bool experimental = false;
    bool opt_in = false;
    const void* ctx = nullptr;
    BackendFns fns;
};

struct BackendView {
    bool available = true;
    PeerCapability capability = PeerCapability::Unknown;
    PeerActivation activation = PeerActivation::NotAttempted;
    PeerIntegrity integrity = PeerIntegrity::NotChecked;
    bool route_verified = false;
    PhysicalRoute route = PhysicalRoute::Unknown;
    bool performance_verified = false;
    bool silent_host_staged = false;
};

struct BackendChoice {
    DriverBackend id = DriverBackend::StockNvidia;
    const char* name = "stock-nvidia";
    bool experimental = false;
    bool fell_back = false;
    bool driver_loaded = false;
    const char* detail = "stock NVIDIA driver; link telemetry is unverified";
};

struct LadderPoint {
    uint64_t bytes = 0;
    bool a_to_b = true;
};

struct LadderResult {
    uint64_t bytes = 0;
    bool a_to_b = true;
    CopyClass kind = CopyClass::Unpublished;
    bool time_published = false;
    bool hardware_verified = false;
};

inline constexpr int kTransferSteps = 9;

inline uint64_t transfer_step_bytes(int step) {
    if (step < 0 || step >= kTransferSteps) return 0;
    return 4096ull << (2 * step);
}

inline int fill_transfer_ladder(LadderPoint* out, int capacity) {
    const int count = kTransferSteps * 2;
    if (!out || capacity < count) return 0;
    int n = 0;
    for (int step = 0; step < kTransferSteps; ++step) {
        const uint64_t bytes = transfer_step_bytes(step);
        out[n++] = {bytes, true};
        out[n++] = {bytes, false};
    }
    return n;
}

inline PcieLink interpret_link(const TopologyObservation& obs) {
    PcieLink link;
    if (!obs.verified || obs.negotiated_gen <= 0 || obs.negotiated_width <= 0 || obs.capable_gen < obs.negotiated_gen ||
        obs.capable_width < obs.negotiated_width) {
        return link;
    }
    link.capable_gen = obs.capable_gen;
    link.negotiated_gen = obs.negotiated_gen;
    link.capable_width = obs.capable_width;
    link.negotiated_width = obs.negotiated_width;
    link.verified = true;
    link.detail = "negotiated PCIe link supplied by a physical reading";
    return link;
}

inline Bar1Info interpret_bar(const BarObservation& obs) {
    Bar1Info bar;
    bar.resize_attempted = false;
    if (!obs.verified || obs.aperture_bytes == 0) return bar;
    bar.aperture_bytes = obs.aperture_bytes;
    bar.resizable_bar = obs.resizable_bar;
    bar.verified = true;
    bar.detail = "BAR1 aperture supplied by a physical reading";
    return bar;
}

inline PeerCapability stock_capability(const void*) { return PeerCapability::Unknown; }
inline PeerActivation stock_activation(const void*) { return PeerActivation::NotAttempted; }
inline PeerIntegrity stock_integrity(const void*) { return PeerIntegrity::NotChecked; }
inline PhysicalRoute stock_route(const void*, bool* verified) {
    if (verified) *verified = false;
    return PhysicalRoute::Unknown;
}
inline bool stock_unverified(const void*) { return false; }
inline bool stock_available(const void*) { return true; }

inline BackendAdapter stock_nvidia_adapter() {
    BackendAdapter adapter;
    adapter.fns.capability = stock_capability;
    adapter.fns.activation = stock_activation;
    adapter.fns.integrity = stock_integrity;
    adapter.fns.route = stock_route;
    adapter.fns.performance_verified = stock_unverified;
    adapter.fns.silent_staged = stock_unverified;
    adapter.fns.available = stock_available;
    return adapter;
}

// Default is stock. An experimental adapter becomes active only after opt-in
// and an availability check. A missing or refused adapter falls back to stock.
inline BackendChoice resolve_backend(const BackendAdapter* requested) {
    BackendChoice choice;
    if (!requested || !requested->experimental || !requested->opt_in) {
        if (requested && requested->experimental && !requested->opt_in) {
            choice.fell_back = true;
            choice.detail = "experimental backend was not opted in; stock NVIDIA remains active";
        }
        return choice;
    }
    if (requested->fns.available && !requested->fns.available(requested->ctx)) {
        choice.fell_back = true;
        choice.detail = "experimental backend is unavailable; stock NVIDIA remains active";
        return choice;
    }
    choice.id = requested->id;
    choice.name = requested->name ? requested->name : "experimental";
    choice.experimental = true;
    choice.detail = "experimental backend opted in; peer gates stay independent";
    return choice;
}

inline BackendView observe_backend(const BackendAdapter& adapter) {
    BackendView view;
    if (adapter.fns.available && !adapter.fns.available(adapter.ctx)) {
        view.available = false;
        return view;
    }
    if (adapter.fns.capability) view.capability = adapter.fns.capability(adapter.ctx);
    if (adapter.fns.activation) view.activation = adapter.fns.activation(adapter.ctx);
    if (adapter.fns.integrity) view.integrity = adapter.fns.integrity(adapter.ctx);
    if (adapter.fns.route) view.route = adapter.fns.route(adapter.ctx, &view.route_verified);
    if (adapter.fns.performance_verified) view.performance_verified = adapter.fns.performance_verified(adapter.ctx);
    if (adapter.fns.silent_staged) view.silent_host_staged = adapter.fns.silent_staged(adapter.ctx);
    return view;
}

// Copies only the gates the adapter reported. Advertised capability does not
// fill activation, integrity, the route, or a performance result.
inline void apply_backend_view(RouteFacts& facts, const BackendView& view) {
    facts.capability = view.capability;
    facts.activation = view.activation;
    facts.integrity = view.integrity;
    facts.route_verified = view.route_verified;
    facts.route = view.route;
    facts.performance_verified = view.performance_verified;
    facts.silent_host_staged = view.silent_host_staged;
}

inline CopyClass classify_transfer(bool claimed_peer, bool activation_ok, bool pattern_ok, bool host_staged) {
    if (!pattern_ok) return CopyClass::Corrupt;
    if (claimed_peer && (!activation_ok || host_staged)) return CopyClass::SilentHostStaged;
    if (claimed_peer && activation_ok) return CopyClass::Peer;
    return CopyClass::HostStaged;
}

inline LadderResult evaluate_transfer(uint64_t bytes, bool a_to_b, bool claimed_peer, bool activation_ok, bool pattern_ok,
                                     bool host_staged) {
    LadderResult result;
    result.bytes = bytes;
    result.a_to_b = a_to_b;
    result.kind = classify_transfer(claimed_peer, activation_ok, pattern_ok, host_staged);
    result.time_published = result.kind != CopyClass::Corrupt && result.kind != CopyClass::Unpublished;
    result.hardware_verified = false;
    return result;
}

class LinkWatch {
public:
    void observe(int gen, int width, bool present, bool surprise_removal, const std::string& identity = {}) {
        if (!identity.empty()) {
            if (!identity_.empty() && identity != identity_) {
                replaced_ = true;
                identity_ = identity;
                if (!present || surprise_removal) {
                    health_ = LinkHealth::Disconnected;
                    return;
                }
                if (gen <= 0 || width <= 0) {
                    health_ = LinkHealth::Unknown;
                    return;
                }
                baseline_gen_ = gen;
                baseline_width_ = width;
                health_ = LinkHealth::Stable;
                return;
            }
            identity_ = identity;
        }
        if (!present || surprise_removal) {
            health_ = LinkHealth::Disconnected;
            return;
        }
        if (gen <= 0 || width <= 0) {
            health_ = LinkHealth::Unknown;
            return;
        }
        if (baseline_gen_ == 0) {
            baseline_gen_ = gen;
            baseline_width_ = width;
            health_ = LinkHealth::Stable;
            return;
        }
        if (gen < baseline_gen_ || width < baseline_width_) health_ = LinkHealth::Degraded;
        else health_ = LinkHealth::Stable;
    }

    void restore(int gen, int width, const std::string& identity) {
        if (gen <= 0 || width <= 0) return;
        baseline_gen_ = gen;
        baseline_width_ = width;
        identity_ = identity;
    }

    LinkHealth health() const { return health_; }
    bool replaced() const { return replaced_; }
    int baseline_gen() const { return baseline_gen_; }
    int baseline_width() const { return baseline_width_; }
    const std::string& identity() const { return identity_; }

private:
    int baseline_gen_ = 0;
    int baseline_width_ = 0;
    bool replaced_ = false;
    std::string identity_;
    LinkHealth health_ = LinkHealth::Unknown;
};

struct LinkBaseline {
    bool valid = false;
    int gen = 0;
    int width = 0;
    std::string identity;
};

inline bool store_link_baseline(const std::string& path, const LinkBaseline& baseline) {
    if (path.empty() || !baseline.valid || baseline.identity.empty() || baseline.identity.find(' ') != std::string::npos ||
        baseline.identity.find('\n') != std::string::npos) return false;
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << baseline.gen << ' ' << baseline.width << ' ' << baseline.identity << '\n';
    return static_cast<bool>(out);
}

inline bool load_link_baseline(const std::string& path, LinkBaseline& baseline) {
    baseline = {};
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    if (!std::getline(in, line)) return false;
    std::istringstream parsed(line);
    if (!(parsed >> baseline.gen >> baseline.width >> baseline.identity)) return false;
    baseline.valid = baseline.gen > 0 && baseline.width > 0 && !baseline.identity.empty();
    return baseline.valid;
}

struct InflightCopy {
    bool busy = false;
    bool failed = false;

    void begin() {
        busy = true;
        failed = false;
    }

    void finish_ok() {
        if (failed) return;
        busy = false;
    }

    void on_adapter_loss() {
        if (busy) failed = true;
        busy = false;
    }
};

// A drop in the enumerated device count fails an in-flight copy.
// The same count is not a disconnect.
inline bool recover_disconnect(int previous_devices, int current_devices, InflightCopy& copy) {
    if (previous_devices < 0 || current_devices < 0) return false;
    if (previous_devices > 0 && current_devices < previous_devices) {
        copy.on_adapter_loss();
        return true;
    }
    return false;
}

// Same device count, different adapter identity. An empty identity is not a replacement.
inline bool recover_replacement(const std::string& previous_id, const std::string& current_id,
                                int previous_devices, int current_devices, InflightCopy& copy) {
    if (previous_devices < 0 || current_devices < 0 || previous_devices != current_devices) return false;
    if (previous_id.empty() || current_id.empty() || previous_id == current_id) return false;
    copy.on_adapter_loss();
    return true;
}

inline bool peer_qualified(const RouteFacts& facts) {
    const bool bar_ok = facts.bar_verified && facts.bar_aperture > 0 &&
                        (facts.transfer_bytes == 0 || facts.transfer_bytes <= facts.bar_aperture);
    return facts.distinct_devices && facts.capability == PeerCapability::Advertised &&
           facts.activation == PeerActivation::Activated && facts.integrity == PeerIntegrity::Passed &&
           facts.route_verified && facts.route != PhysicalRoute::Unknown && !facts.silent_host_staged &&
           facts.link == LinkHealth::Stable && bar_ok;
}

inline FallbackReason peer_rejection(const RouteFacts& facts) {
    if (facts.link == LinkHealth::Disconnected) return FallbackReason::AdapterDisconnected;
    if (facts.capability == PeerCapability::Advertised && facts.activation != PeerActivation::Activated)
        return FallbackReason::FalseAdvertisement;
    if (facts.activation == PeerActivation::Failed) return FallbackReason::ActivationFailed;
    if (facts.integrity == PeerIntegrity::Failed) return FallbackReason::IntegrityFailed;
    if (facts.silent_host_staged) return FallbackReason::SilentStaging;
    if (facts.link == LinkHealth::Degraded) return FallbackReason::LinkDegraded;
    if (facts.bar_verified && facts.bar_aperture > 0 && facts.transfer_bytes > facts.bar_aperture)
        return FallbackReason::BarTooSmall;
    if (facts.capability == PeerCapability::Advertised && (!facts.route_verified || facts.route == PhysicalRoute::Unknown))
        return FallbackReason::RouteUnverified;
    return FallbackReason::None;
}

// Peer requires every gate. A missing staged check cannot be replaced by an advertised peer.
// Disconnect fails the route. Degradation and a failed peer fall back only when staging was verified.
inline RouteDecision decide_route(const RouteFacts& facts) {
    RouteDecision decision;
    if (facts.link == LinkHealth::Disconnected) {
        decision.path = TransportPath::Unavailable;
        decision.why = FallbackReason::AdapterDisconnected;
        return decision;
    }
    if (peer_qualified(facts)) {
        decision.path = TransportPath::Peer;
        decision.why = FallbackReason::None;
        decision.publish_peer_performance = facts.performance_verified;
        return decision;
    }
    const FallbackReason why = peer_rejection(facts);
    if (facts.shared_supported && facts.shared_integrity) {
        decision.path = TransportPath::SharedHost;
        decision.why = why;
        return decision;
    }
    if (facts.staged_integrity) {
        decision.path = TransportPath::Staged;
        decision.why = why;
        return decision;
    }
    decision.path = TransportPath::Unavailable;
    decision.why = why == FallbackReason::None ? FallbackReason::StagedUnverified : why;
    return decision;
}

}  // namespace opensli
