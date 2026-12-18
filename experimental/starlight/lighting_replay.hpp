#pragma once
// Offline CPU experiment. No device, executable plugin, networking or game resources.
// The consumer calls these methods serially on one owner thread.
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include "engine/passes.hpp"

namespace lighting_replay {
constexpr std::size_t capacity = 256;
// Logical payload sizes for cost modelling only. Never transmit C++ object memory.
constexpr std::uint64_t header_bytes = 32;
constexpr std::uint64_t entry_bytes = 32;
constexpr std::uint64_t bytes(std::size_t n) { return header_bytes + entry_bytes * n; }

struct Query {
    std::uint64_t key = 0;
    std::array<float, 3> position{}, normal{};
};
struct Sample {
    std::uint64_t key = 0;
    std::array<float, 3> rgb{};
    float confidence = 0;
    std::uint64_t revision = 0;
};
template<class T> struct Batch {
    int frame = -1, epoch = -1;
    std::uint64_t scene = 0;
    // Snapshot (material/light) revision the batch was built against. Zero is
    // the unspecified revision used by the original fixture.
    std::uint64_t revision = 0;
    std::size_t count = 0;
    std::array<T, capacity> entries{};
};
using Request = Batch<Query>;
using Reply = Batch<Sample>;
enum class Outcome { Ignore, Local, Ready };
struct Caps {
    std::uint64_t send = bytes(capacity);
    std::uint64_t receive = bytes(capacity);
    std::uint64_t both = 2 * bytes(capacity);
};

class Replay {
    opensli::Scheduler path_{2, 1.0};
    opensli::PassList queue_;
    opensli::EngineAttempt ticket_{};
    std::uint64_t scene_ = 0;
    Request request_{};
    Reply published_{};
    bool busy_ = false;
    double start_ = 0;
    int published_at_ = -1;
    std::uint64_t revision_ = 0;
    bool retirement_pending_ = false;
    opensli::Frame frame() const { return {ticket_.id, ticket_.deadline_ms, ticket_.epoch}; }
    static bool valid(const Request& q, const Caps& cap) {
        if (!q.count || q.count > capacity || q.frame < 0) return false;
        const auto size = bytes(q.count);
        if (size > cap.send || size > cap.receive || size * 2 > cap.both) return false;
        for (std::size_t i=0; i<q.count; ++i) {
            const auto& v=q.entries[i];
            if (!v.key) return false;
            for (std::size_t j=0; j<i; ++j) if (q.entries[j].key==v.key) return false;
            double norm=0;
            for (float x:v.position) if (!std::isfinite(x)) return false;
            for (float x:v.normal) norm+=double(x)*x;
            if (!std::isfinite(norm) || std::abs(norm-1)>0.01) return false;
        }
        return true;
    }
public:
    // One active profile. Changing scene, camera continuity or path clears it.
    // Reset invalidates the logical ticket immediately, but an outstanding
    // physical resource is retired separately: retirement_pending_ stays set
    // until the owner confirms producer/consumer completion via retire().
    // Admission is not blocked by a pending retirement; the owner must not
    // reuse that physical slot until retire() clears it. Single owner thread
    // only: this replay is not a thread-safe broker.
    void reset(std::uint64_t scene) {
        if (busy_) retirement_pending_ = true;
        path_.reset();
        queue_=opensli::PassList{};
        scene_=scene;
        revision_ = 0;
        busy_=false;
        published_={};
        published_at_=-1;
        request_={};
        ticket_={};
    }
    void set_revision(std::uint64_t revision) { revision_ = revision; }
    std::uint64_t revision() const { return revision_; }
    bool retirement_pending() const { return retirement_pending_; }
    bool retire() {
        if (!retirement_pending_) return false;
        retirement_pending_ = false;
        return true;
    }
    int epoch() const { return path_.epoch(); }
    bool pending() const { return busy_; }
    // Inputs are synthetic per-cycle costs. Aggregate CSV rows must never enter this method.
    void observe_fixture(double transfer, double compute, double merge) {
        path_.observe(transfer,compute,merge);
    }
    bool submit(const Request& q, double now, double deadline, double local_p95, Caps limits={}) {
        if (busy_ || !scene_ || q.scene!=scene_ || q.revision!=revision_ || q.epoch!=epoch() || !valid(q,limits) ||
            !std::isfinite(now) || now<0 || !std::isfinite(deadline) || deadline<=now) return false;
        opensli::Pass p{};
        p.id=q.frame; p.epoch=path_.epoch(); p.deadline_ms=deadline;
        p.asynchronous=p.history_safe=p.inputs_ready=p.local_fallback=p.supported=true;
        p.uses={{1,false},{2,true}}; // immutable scene snapshot, inactive candidate buffer
        p.output_bytes=bytes(q.count); p.output_budget=limits.receive; p.local_p95_ms=local_p95;
        ticket_=opensli::attempt_engine_pass(queue_,p,path_,now,false);
        if (!ticket_.admitted) return false;
        request_=q; busy_=true; start_=now;
        return true;
    }
    Outcome cancel() {
        if (!busy_) return Outcome::Ignore;
        busy_=false;
        return queue_.fail(frame(),path_)?Outcome::Local:Outcome::Ignore;
    }
    // Poll at the start of a later frame even if a reply never arrives.
    Outcome poll(int consumer, double now) {
        if (!busy_) return Outcome::Ignore;
        if (!std::isfinite(now) || now<start_ || now>ticket_.deadline_ms ||
            consumer<request_.frame || consumer-request_.frame>2) return cancel();
        return Outcome::Ignore;
    }
    Outcome receive(const Reply& b, int consumer, double now) {
        if (!busy_ || b.frame!=request_.frame || b.scene!=scene_ || b.epoch!=epoch())
            return Outcome::Ignore;
        // A completion built against a stale material/light snapshot is a
        // fallback for this frame, never a publication.
        if (b.revision!=request_.revision) return cancel();
        if (poll(consumer,now)==Outcome::Local) return Outcome::Local;
        if (consumer==request_.frame || b.count!=request_.count) return cancel();
        for (std::size_t i=0; i<b.count; ++i) {
            const auto& s=b.entries[i];
            if (s.key!=request_.entries[i].key || s.revision!=scene_ ||
                !(s.confidence>0 && s.confidence<=1)) return cancel();
            for (float v:s.rgb) if (!std::isfinite(v) || v<0 || v>65504) return cancel();
        }
        if (!opensli::complete_engine_pass(queue_,frame(),path_,now,ticket_)) return cancel();
        busy_=false;
        published_=b; published_at_=consumer;
        return Outcome::Ready;
    }
    std::optional<Sample> lookup(std::uint64_t key,int consumer) const {
        if (!published_.count || consumer<published_at_ || consumer-published_.frame>2)
            return std::nullopt;
        for (std::size_t i=0; i<published_.count; ++i)
            if (published_.entries[i].key==key) return published_.entries[i];
        return std::nullopt;
    }
};
} // namespace lighting_replay
