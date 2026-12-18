#include "opensli.h"
#include "../runtime/presentation_policy.hpp"
#include "../runtime/upscale.hpp"
#include <new>

struct OpensliScheduler {
    opensli::Scheduler scheduler;
    explicit OpensliScheduler(int capacity, double margin) : scheduler(capacity, margin) {}
};

int opensli_scheduler_create(int capacity, double margin_ms, OpensliScheduler** out) {
    if (!out) return -1;
    *out = nullptr;
    try {
        *out = new OpensliScheduler(capacity, margin_ms);
        return 0;
    } catch (const std::exception&) {
        return -1;
    }
}

void opensli_scheduler_destroy(OpensliScheduler* scheduler) { delete scheduler; }

int opensli_scheduler_observe(OpensliScheduler* scheduler, double transfer_ms, double processing_ms, double composition_ms) {
    if (!scheduler) return -1;
    try {
        scheduler->scheduler.observe(transfer_ms, processing_ms, composition_ms);
        return 0;
    } catch (const std::exception&) {
        return -1;
    }
}

int opensli_scheduler_admit(OpensliScheduler* scheduler, int id, double deadline_ms, int epoch, double now_ms, int supported) {
    if (!scheduler) return -1;
    const opensli::Frame frame{id, deadline_ms, epoch};
    try {
        return scheduler->scheduler.admit(frame, now_ms, supported != 0) ? 0 : 1;
    } catch (const std::exception&) { return -1; }
}

int opensli_scheduler_complete(OpensliScheduler* scheduler, int id, double deadline_ms, int epoch, double now_ms) {
    if (!scheduler || !std::isfinite(now_ms)) return -1;
    auto& policy = scheduler->scheduler;
    const int before = policy.pending();
    if (policy.complete({id, deadline_ms, epoch}, now_ms)) return 0;
    return policy.pending() < before ? 1 : 2;
}

int opensli_scheduler_reset(OpensliScheduler* scheduler) {
    if (!scheduler) return -1;
    scheduler->scheduler.reset();
    return 0;
}

int opensli_upscale_rgba8(const uint32_t* src, int src_w, int src_h, uint32_t* dst, int dst_w, int dst_h) {
    try {
        opensli::upscale_rgba8(src, src_w, src_h, dst, dst_w, dst_h);
        return 0;
    } catch (const std::exception&) {
        return -1;
    }
}
