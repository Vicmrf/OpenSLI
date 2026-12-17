#pragma once
#include "link.hpp"

namespace opensli {

struct TransportOffer {
    bool staged_integrity = false;
    bool shared_supported = false;
    bool shared_integrity = false;
    bool peer_supported = false;
    bool peer_distinct_devices = false;
    bool peer_integrity = false;
    bool peer_activated = false;
    bool route_verified = false;
    PhysicalRoute route = PhysicalRoute::Unknown;
    bool link_stable = false;
    bool link_degraded = false;
    bool bar_fits = false;
    bool silent_staged = false;
    bool adapter_present = true;
};

struct TransportChoice {
    TransportPath path = TransportPath::Unavailable;
    const char* reason = "";
};

inline RouteFacts facts_from_offer(const TransportOffer& offer) {
    RouteFacts facts;
    facts.staged_integrity = offer.staged_integrity;
    facts.shared_supported = offer.shared_supported;
    facts.shared_integrity = offer.shared_integrity;
    facts.distinct_devices = offer.peer_distinct_devices;
    facts.capability = offer.peer_supported ? PeerCapability::Advertised : PeerCapability::Absent;
    facts.activation = offer.peer_activated ? PeerActivation::Activated
                                            : (offer.peer_supported ? PeerActivation::Failed : PeerActivation::NotAttempted);
    facts.integrity = offer.peer_integrity ? PeerIntegrity::Passed
                                           : ((offer.peer_supported && offer.peer_distinct_devices) ? PeerIntegrity::Failed
                                                                                                    : PeerIntegrity::NotChecked);
    facts.route_verified = offer.route_verified;
    facts.route = offer.route;
    facts.silent_host_staged = offer.silent_staged;
    if (!offer.adapter_present) facts.link = LinkHealth::Disconnected;
    else if (offer.link_degraded) facts.link = LinkHealth::Degraded;
    else if (offer.link_stable) facts.link = LinkHealth::Stable;
    facts.bar_verified = offer.bar_fits;
    facts.bar_aperture = offer.bar_fits ? 1 : 0;
    facts.transfer_bytes = offer.bar_fits ? 1 : 0;
    facts.performance_verified = false;
    return facts;
}

inline const char* route_reason(FallbackReason why, TransportPath path) {
    switch (why) {
    case FallbackReason::None:
        return path == TransportPath::Peer ? "peer passed capability, activation, integrity, and route checks"
                                           : (path == TransportPath::SharedHost ? "shared pinned host memory passed integrity checks"
                                                                                : "host-staged copy");
    case FallbackReason::FalseAdvertisement: return "peer was advertised but did not activate";
    case FallbackReason::ActivationFailed: return "peer activation failed";
    case FallbackReason::IntegrityFailed: return "peer failed integrity";
    case FallbackReason::RouteUnverified: return "physical route is unverified";
    case FallbackReason::SilentStaging: return "peer copy was host-staged";
    case FallbackReason::LinkDegraded: return "link degraded; verified host-staged copy";
    case FallbackReason::AdapterDisconnected: return "adapter disconnected";
    case FallbackReason::BarTooSmall: return "BAR1 aperture does not cover the copy";
    case FallbackReason::StagedUnverified: return "no transport passed integrity checks";
    }
    return "no transport passed integrity checks";
}

// Stock NVIDIA is the backend. Peer is eligible only after advertisement, activation,
// integrity, a verified route, a covering BAR1 window, and a stable link.
inline TransportChoice choose_transport(const TransportOffer& offer) {
    const RouteDecision decision = decide_route(facts_from_offer(offer));
    return {decision.path, route_reason(decision.why, decision.path)};
}

}  // namespace opensli
