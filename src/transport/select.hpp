#pragma once

namespace opensli {

enum class TransportPath { Staged, SharedHost, Peer, Unavailable };

struct TransportOffer {
    bool staged_integrity = false;
    bool shared_supported = false;
    bool shared_integrity = false;
    bool peer_supported = false;
    bool peer_distinct_devices = false;
    bool peer_integrity = false;
};

struct TransportChoice {
    TransportPath path = TransportPath::Unavailable;
    const char* reason = "";
};

// Peer is eligible only after a capability check and a passing integrity check.
// A failed peer check never disables the staged path.
inline TransportChoice choose_transport(const TransportOffer& offer) {
    if (offer.peer_supported && offer.peer_distinct_devices && offer.peer_integrity) {
        return {TransportPath::Peer, "peer passed capability and integrity checks"};
    }
    if (offer.shared_supported && offer.shared_integrity) {
        return {TransportPath::SharedHost, "shared pinned host memory passed integrity checks"};
    }
    if (offer.staged_integrity) {
        return {TransportPath::Staged, "host-staged copy"};
    }
    const char* reason = "no transport passed integrity checks";
    if (offer.peer_supported && offer.peer_distinct_devices && !offer.peer_integrity) {
        reason = "peer failed integrity; no other path passed";
    }
    return {TransportPath::Unavailable, reason};
}

}  // namespace opensli
