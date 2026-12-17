#pragma once
#include "../runtime/presentation_policy.hpp"
#include <vector>

namespace opensli {

struct ResourceUse {
    int resource = 0;
    bool write = false;
};

struct Pass {
    int id = 0;
    int epoch = 0;
    double deadline_ms = 0;
    bool supported = true;
    std::vector<ResourceUse> uses;
};

// In-flight render passes. Admission requires a hazard-free resource set and a
// passing presentation-scheduler decision. Measured timing lives in Scheduler.
class PassList {
public:
    bool admit(const Pass& pass, Scheduler& scheduler, double now_ms) {
        if (hazard(pass)) return false;
        Frame frame{pass.id, pass.deadline_ms, pass.epoch};
        if (!scheduler.admit(frame, now_ms, pass.supported)) return false;
        inflight_.push_back(Inflight{pass, frame});
        return true;
    }

    // Drops the oldest pass when it matches. Returns whether completion was on time.
    bool release(const Frame& frame, Scheduler& scheduler, double now_ms) {
        if (inflight_.empty() || !(inflight_.front().frame == frame)) return false;
        const bool on_time = scheduler.complete(frame, now_ms);
        inflight_.erase(inflight_.begin());
        return on_time;
    }

    int inflight() const { return static_cast<int>(inflight_.size()); }

private:
    struct Inflight {
        Pass pass;
        Frame frame;
    };

    bool hazard(const Pass& pass) const {
        for (const auto& flight : inflight_) {
            for (const auto& existing : flight.pass.uses) {
                for (const auto& requested : pass.uses) {
                    if (existing.resource == requested.resource && (existing.write || requested.write)) return true;
                }
            }
        }
        return false;
    }

    std::vector<Inflight> inflight_;
};

}  // namespace opensli
