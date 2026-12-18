#pragma once
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace opensli {

enum class SessionFault { Ok, Replay, Timeout, Expired, Discovery };

// Loopback sessions. Discovery stays off. A nonce cannot be reused, a gap
// larger than the timeout expires the session, and disconnect bumps the epoch.
class WorkerSession {
public:
    explicit WorkerSession(double timeout_ms) : timeout_ms_(timeout_ms) {
        if (!std::isfinite(timeout_ms) || timeout_ms <= 0) throw std::invalid_argument("invalid session timeout");
    }

    SessionFault accept(uint64_t nonce, int epoch, double now_ms) {
        if (!std::isfinite(now_ms) || now_ms < 0) return SessionFault::Timeout;
        if (epoch != epoch_) return SessionFault::Expired;
        if (have_nonce_ && nonce <= last_nonce_) return SessionFault::Replay;
        if (open_ && (now_ms < last_ms_ || now_ms - last_ms_ > timeout_ms_)) return SessionFault::Timeout;
        last_nonce_ = nonce;
        last_ms_ = now_ms;
        have_nonce_ = true;
        open_ = true;
        ++accepted_;
        return SessionFault::Ok;
    }

    void disconnect() {
        ++epoch_;
        open_ = false;
        inflight_ = 0;
    }

    // A dropped socket clears in-flight work and does not spend a nonce.
    void drop_connection() {
        open_ = false;
        inflight_ = 0;
    }

    // A gap past the timeout closes the open window. The last nonce stays
    // spent, so the next higher nonce can proceed and an old one cannot.
    void recover_timeout() {
        open_ = false;
        inflight_ = 0;
    }

    SessionFault discover() const { return SessionFault::Discovery; }
    bool discovery_enabled() const { return false; }
    int epoch() const { return epoch_; }
    int accepted() const { return accepted_; }
    int inflight() const { return inflight_; }
    void set_inflight(int count) { inflight_ = count < 0 ? 0 : count; }

private:
    double timeout_ms_ = 0;
    double last_ms_ = 0;
    uint64_t last_nonce_ = 0;
    int epoch_ = 0;
    int accepted_ = 0;
    int inflight_ = 0;
    bool have_nonce_ = false;
    bool open_ = false;
};

// Offload requires a measured local p95 at least 5% above the remote p95.
// Missing or non-finite samples stay local.
inline bool offload_has_advantage(double remote_p95_ms, double local_p95_ms) {
    if (!std::isfinite(remote_p95_ms) || !std::isfinite(local_p95_ms)) return false;
    if (remote_p95_ms <= 0 || local_p95_ms <= 0) return false;
    return local_p95_ms >= remote_p95_ms * 1.05;
}

}  // namespace opensli
