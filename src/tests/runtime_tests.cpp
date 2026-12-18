#include "../engine/passes.hpp"
#include "../net/protocol.hpp"
#include "../runtime/orchestration.hpp"
#include "../runtime/cli.hpp"
#include "../runtime/frame_gate.hpp"
#include "../runtime/scene.hpp"
#include "../runtime/compat.hpp"
#include "../net/session.hpp"
#include "../vk/present.hpp"
#include "../runtime/present_loop.hpp"
#include "../runtime/frame_pool.hpp"
#include "../runtime/interpolate.hpp"
#include "../runtime/metadata.hpp"
#include "../runtime/service.hpp"
#include "../runtime/upscale.hpp"
#include "../transport/probe.hpp"
#include "../transport/window.hpp"
#include "../transport/select.hpp"
#include "../transport/identity.hpp"
#include "../transport/summary.hpp"
#include "../transport/bandwidth.hpp"
#include "../transport/dirty.hpp"
#include "../transport/commission.hpp"
#include "../runtime/async_probe.hpp"
#include "../runtime/compact.hpp"
#include "../service/process.hpp"
#ifdef _WIN32
#include "../net/seal.hpp"
#include "../manage/http.hpp"
#include "../service/process.hpp"
#endif
#include "../../include/opensli.h"
#include "../../include/opensli_backend.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <limits>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

using namespace opensli;

static int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL " << message << "\n";
        ++failures;
    }
}

void warm(Scheduler& scheduler) {
    for (int i = 0; i < 20; ++i) scheduler.observe(1, 2, 1);
}

void test_policy_matches_python() {
    Scheduler cold(2);
    expect(!cold.admit(Frame{0, 100, 0}, 0), "cold admit fails closed");
    Scheduler scheduler(2);
    warm(scheduler);
    expect(scheduler.admit(Frame{0, 20, 0}, 0), "capacity first");
    expect(scheduler.admit(Frame{1, 20, 0}, 0), "capacity second");
    expect(!scheduler.admit(Frame{2, 20, 0}, 0), "capacity full");
    Scheduler deadline(2);
    warm(deadline);
    expect(!deadline.admit(Frame{0, 4, 0}, 0), "deadline");
    Scheduler reset(2);
    warm(reset);
    Frame frame{0, 20, 0};
    expect(reset.admit(frame, 0), "admit before reset");
    reset.reset();
    expect(!reset.complete(frame, 1), "reset drops the frame");
    Scheduler late(2);
    warm(late);
    expect(late.admit(frame, 0), "admit before late complete");
    expect(!late.complete(frame, 21), "late complete");
    expect(late.pending() == 0, "late head is still removed");
    Scheduler unsupported(2);
    warm(unsupported);
    expect(!unsupported.admit(Frame{0, 20, 0}, 0, false), "unsupported");
}

void test_rank_and_paths() {
    Scheduler scheduler(2, 1.0);
    for (int value = 1; value <= 20; ++value) scheduler.observe(value, 0, 0);
    expect(scheduler.estimate() == 20, "sum p95 plus margin");
    expect(scheduler.path_p95(0) == 19, "transfer p95");
    expect(scheduler.path_p95(1) == 0, "processing p95");
    bool threw = false;
    try {
        scheduler.observe(-1, 0, 0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    expect(threw, "negative timing");
    threw = false;
    try {
        Scheduler bad(4, 0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    expect(threw, "capacity bound");
    Scheduler epoch(2);
    warm(epoch);
    expect(!epoch.admit(Frame{0, 20, 1}, 0), "epoch mismatch");
    expect(epoch.admit(Frame{0, 20, 0}, 0), "first id");
    expect(!epoch.admit(Frame{0, 20, 0}, 0), "duplicate id");
}

void test_pool_and_metadata() {
    FramePool pool(2);
    const int a = pool.acquire(1);
    const int b = pool.acquire(2);
    expect(a == 0 && b == 1, "two slots");
    expect(pool.acquire(3) < 0, "pool full while fences are open");
    expect(!pool.presentable(a), "unsignaled slot");
    pool.signal(a);
    expect(pool.presentable(a), "signaled slot");
    const int c = pool.acquire(4);
    expect(c == 0, "reuse after signal");
    pool.reset();
    expect(!pool.presentable(c), "old epoch is not presentable");
    expect(pool.acquire(5) < 0, "unsignaled slots survive the reset");
    pool.signal(b);
    pool.signal(c);
    expect(pool.acquire(6) >= 0, "signaled slots reuse on the new epoch");

    SurfaceCaps caps{false, false, 1280, 720};
    PresentDecision decision = decide_present(caps, nullptr);
    expect(decision.color == ColorSpace::Srgb8 && decision.mode == PresentMode::Fifo && !decision.reset_epoch, "srgb fifo");
    caps.hdr10 = true;
    caps.mailbox = true;
    decision = decide_present(caps, nullptr);
    expect(decision.color == ColorSpace::Hdr10 && decision.mode == PresentMode::Mailbox, "hdr mailbox");
    SurfaceCaps sdr{false, false, 1280, 720};
    expect(decide_present(caps, &sdr).reset_epoch, "mode change resets history");
    SurfaceCaps resized = caps;
    resized.width = 1920;
    decision = decide_present(resized, &caps);
    expect(decision.reset_epoch, "resize resets epoch");
    expect(choose_owner(true, true) == PresentOwner::Secondary, "secondary presents");
    expect(choose_owner(false, true) == PresentOwner::Primary, "primary fallback");
    expect(choose_owner(false, false) == PresentOwner::Offscreen, "offscreen fallback");
    expect(parse_link_note("usb4") == LinkNote::Usb4, "usb4 note");
    expect(std::string(link_note_label(LinkNote::Unknown)).find("not detected") != std::string::npos, "unknown cable");
}

void test_images() {
    expect(std::fabs(catmull_rom(0, 0, 10, 10, 0.5f) - 5.f) < 1e-4f, "catmull midpoint");
    expect(std::fabs(catmull_rom(10, 10, 10, 10, 0.5f) - 10.f) < 1e-4f, "catmull constant");
    const uint32_t red = pack_rgba8(255, 0, 0);
    const uint32_t black = pack_rgba8(0, 0, 0);
    uint32_t source[4] = {red, red, red, red};
    uint32_t scaled[4] = {};
    upscale_rgba8(source, 2, 2, scaled, 2, 2);
    expect(scaled[0] == red && scaled[3] == red, "identity upscale");
    uint32_t larger[16] = {};
    upscale_rgba8(source, 2, 2, larger, 4, 4);
    bool constant = true;
    for (uint32_t pixel : larger) constant = constant && pixel == red;
    expect(constant, "constant upscale");

    uint32_t frame_a[4] = {red, black, black, black};
    uint32_t frame_b[4] = {black, black, red, black};
    uint32_t generated[4] = {};
    interpolate_frames(frame_a, frame_b, 4, 1, 0.f, nullptr, nullptr, generated);
    expect(generated[0] == red && generated[2] == black, "t=0 is native A");
    interpolate_frames(frame_a, frame_b, 4, 1, 1.f, nullptr, nullptr, generated);
    expect(generated[2] == red && generated[0] == black, "t=1 is native B");
    float motion_x[4] = {2, 2, 2, 2};
    float motion_y[4] = {};
    interpolate_frames(frame_a, frame_b, 4, 1, 0.5f, motion_x, motion_y, generated);
    expect(generated[1] == red, "motion places the sprite halfway");
    FrameMetadata meta;
    meta.generated = true;
    meta.motion = true;
    expect(meta.generated && meta.motion, "generated frames are tagged");
}

void test_service_and_passes() {
    ServiceQueue queue(Budget{5.0, 1000});
    expect(queue.push(Task{JobClass::Inference, 1, 10, 1}) == AdmitCode::Ok, "queue inference");
    expect(queue.push(Task{JobClass::Presentation, 9, 1, 2}) == AdmitCode::Ok, "queue present");
    Task task;
    expect(queue.next(task) == AdmitCode::Ok && task.id == 2, "presentation first");
    expect(queue.next(task) == AdmitCode::Ok && task.id == 1, "then inference");
    expect(queue.next(task) == AdmitCode::Yield, "empty yields");
    expect(queue.push(Task{JobClass::Inference, 10, 1, 3}) == AdmitCode::Ok, "over budget task");
    expect(queue.next(task) == AdmitCode::OverBudget, "budget holds the chunk");
    queue.begin_frame({11, 1});
    expect(queue.next(task) == AdmitCode::Ok && task.id == 3, "next frame resumes chunk");
    queue.push(Task{JobClass::Inference, 1, UINT64_MAX, 4});
    expect(queue.next(task) == AdmitCode::OverBudget, "byte counter cannot wrap");
    queue.cancel();
    expect(queue.push(Task{JobClass::Presentation, 1, 1, 4}) == AdmitCode::Cancelled, "cancel");

    Scheduler scheduler(2);
    PassList passes;
    Pass read_pass;
    read_pass.id = 0;
    read_pass.deadline_ms = 50;
    read_pass.uses.push_back({1, false});
    expect(!passes.admit(read_pass, scheduler, 0), "cold scheduler rejects the pass");
    warm(scheduler);
    expect(!passes.admit(read_pass, scheduler, 0), "missing evidence");
    read_pass.supported = read_pass.local_fallback = read_pass.history_safe = true;
    read_pass.asynchronous = read_pass.inputs_ready = true;
    read_pass.output_bytes = read_pass.output_budget = 4096;
    read_pass.local_p95_ms = 5;
    expect(!passes.admit(read_pass, scheduler, 0), "local wins ties");
    read_pass.local_p95_ms = 5.2;
    expect(!passes.admit(read_pass, scheduler, 0), "advantage under 5 percent stays local");
    read_pass.local_p95_ms = 10;
    Scheduler remote(2, 0);
    for (int i = 0; i < 20; ++i) remote.observe(100, 0, 0);
    PassList narrow;
    Pass thin = read_pass;
    thin.local_p95_ms = 102;
    thin.deadline_ms = 1000;
    thin.output_budget = 4096;
    expect(std::fabs(remote.estimate() - 100.0) < 1e-9 && !narrow.admit(thin, remote, 0), "100 ms remote versus 102 ms local stays local");
    thin.local_p95_ms = 106;
    expect(narrow.admit(thin, remote, 0), "5 percent remote advantage is admitted");
    read_pass.output_budget = 4095;
    expect(!passes.admit(read_pass, scheduler, 0), "oversize output");
    read_pass.output_budget = 4096;
    expect(passes.admit(read_pass, scheduler, 0), "read pass admitted");
    Pass write_pass = read_pass;
    write_pass.id = 1;
    write_pass.uses[0].write = true;
    expect(!passes.admit(write_pass, scheduler, 0), "write hazard");
    Frame first{0, 50, 0};
    expect(passes.release(first, scheduler, 1), "release on time");
    expect(passes.admit(write_pass, scheduler, 1), "write after release");
    ServiceQueue reclaim(Budget{100, 1000});
    expect(reclaim.push(Task{JobClass::Inference, 1, 1, 9}) == AdmitCode::Ok, "queue reclaimable inference");
    expect(reclaim.cancel_inference(9) && reclaim.reclaim_inference() == 0, "one inference id can be cancelled");
    expect(reclaim.push(Task{JobClass::Inference, 1, 1, 10}) == AdmitCode::Ok, "queue again");
    expect(reclaim.push(Task{JobClass::Presentation, 1, 1, 11}) == AdmitCode::Ok, "presentation remains");
    expect(reclaim.reclaim_inference() == 1, "gaming priority reclaims queued inference");
    Task kept;
    expect(reclaim.next(kept) == AdmitCode::Ok && kept.id == 11, "presentation was not reclaimed");
    std::atomic<bool> stop{false};
    expect(service_chunks(4, &stop) == 4, "chunks finish when cancellation is clear");
    stop.store(true);
    expect(service_chunks(4, &stop) == 0, "a set cancel flag finishes no chunk");
    Scheduler engine(2, 0);
    for (int i = 0; i < 20; ++i) engine.observe(100, 0, 0);
    Pass engine_pass = thin;
    engine_pass.id = 7;
    engine_pass.local_p95_ms = 106;
    engine_pass.deadline_ms = 1000;
    PassList engine_list;
    const EngineAttempt failed = attempt_engine_pass(engine_list, engine_pass, engine, 0, true);
    expect(failed.admitted && failed.fell_back && !failed.remote_completed && engine_list.inflight() == 0 && engine.pending() == 0,
           "a failed engine pass falls back and leaves the queue");
    const EngineAttempt failed_again = attempt_engine_pass(engine_list, engine_pass, engine, 0, true);
    expect(!failed_again.admitted && !failed_again.fell_back && !failed_again.remote_completed, "the local fallback runs once");
    engine_pass.id = 8;
    EngineAttempt ran = attempt_engine_pass(engine_list, engine_pass, engine, 0, false);
    expect(ran.admitted && !ran.remote_completed && !ran.fell_back && engine_list.inflight() == 1, "admission is not completion");
    const Frame held{8, 1000, 0};
    expect(ran.bound && ran.id == 8 && ran.epoch == 0 && ran.deadline_ms == 1000, "the attempt is bound to its frame");
    expect(complete_engine_pass(engine_list, held, engine, 1, ran) && ran.remote_completed && engine_list.inflight() == 0,
           "completion is a separate step");
    expect(!complete_engine_pass(engine_list, held, engine, 1, ran), "completion does not run twice");

    engine_pass.id = 11;
    EngineAttempt late = attempt_engine_pass(engine_list, engine_pass, engine, 0, false);
    const Frame late_frame{11, 1000, 0};
    expect(late.bound && late.admitted && !late.fell_back && late.id == 11, "a late candidate stays bound");
    expect(!complete_engine_pass(engine_list, late_frame, engine, 5000, late) && late.fell_back && !late.remote_completed &&
               engine_list.inflight() == 0,
           "a late remote pass falls back once");
    expect(!complete_engine_pass(engine_list, late_frame, engine, 5000, late) && late.fell_back && !late.remote_completed,
           "a duplicate late completion does not fall back again");
    const EngineAttempt late_again = attempt_engine_pass(engine_list, engine_pass, engine, 0, false);
    expect(!late_again.admitted && !late_again.fell_back, "the late frame is not fallen back a second time");

    engine_pass.id = 12;
    EngineAttempt cancelled_pass = attempt_engine_pass(engine_list, engine_pass, engine, 0, true);
    expect(cancelled_pass.bound && cancelled_pass.fell_back && !cancelled_pass.remote_completed, "cancellation falls back when the pass fails");
    expect(!complete_engine_pass(engine_list, Frame{12, 1000, 0}, engine, 1, cancelled_pass) && cancelled_pass.fell_back &&
               !cancelled_pass.remote_completed,
           "a cancelled pass is not completed later");

    engine_pass.id = 13;
    engine_pass.uses = {{13, true}};
    EngineAttempt head_attempt = attempt_engine_pass(engine_list, engine_pass, engine, 0, false);
    engine_pass.id = 14;
    engine_pass.uses = {{14, true}};
    EngineAttempt tail_attempt = attempt_engine_pass(engine_list, engine_pass, engine, 0, false);
    expect(head_attempt.admitted && tail_attempt.admitted && engine_list.inflight() == 2, "two bound passes stay in order");
    expect(!complete_engine_pass(engine_list, Frame{14, 1000, 0}, engine, 1, tail_attempt) && !tail_attempt.remote_completed &&
               !tail_attempt.fell_back && engine_list.inflight() == 2,
           "a reordered completion leaves the head in place");
    expect(!complete_engine_pass(engine_list, Frame{14, 1000, 0}, engine, 1, head_attempt) && !head_attempt.remote_completed &&
               !head_attempt.fell_back && !tail_attempt.remote_completed && engine_list.inflight() == 2,
           "a mismatched frame mutates neither attempt");
    expect(complete_engine_pass(engine_list, Frame{13, 1000, 0}, engine, 1, head_attempt) && head_attempt.remote_completed,
           "the head completes in order");
    expect(complete_engine_pass(engine_list, Frame{14, 1000, 0}, engine, 1, tail_attempt) && tail_attempt.remote_completed &&
               engine_list.inflight() == 0,
           "the later pass completes after the head");

    Scheduler history(2, 0);
    for (int i = 0; i < 20; ++i) history.observe(1, 0, 0);
    PassList remembered;
    Pass sample = thin;
    sample.local_p95_ms = 106;
    sample.deadline_ms = 10000;
    for (int i = 0; i < 40; ++i) {
        sample.id = i + 1;
        sample.uses = {{100 + i, true}};
        expect(remembered.admit(sample, history, 0), "a failed-history sample admits");
        expect(remembered.fail(Frame{sample.id, sample.deadline_ms, 0}, history), "a failed-history sample is recorded");
    }
    expect(remembered.failed_remembered() == 32, "failed pass history stays bounded");
    expect(!remembered.fail(Frame{40, 10000, 0}, history), "the newest failure is still remembered");

    Scheduler life(2, 0);
    for (int i = 0; i < 20; ++i) life.observe(1, 0, 0);
    PassList once;
    Pass job = thin;
    job.local_p95_ms = 106;
    job.deadline_ms = 10000;
    job.id = 1;
    job.uses = {{201, true}};
    EngineAttempt started = attempt_engine_pass(once, job, life, 0, false);
    expect(started.admitted && started.stop == EngineStop::None && once.executions() == 1, "a new pass executes once");
    EngineAttempt duplicate = attempt_engine_pass(once, job, life, 0, false);
    expect(!duplicate.admitted && !duplicate.fell_back && duplicate.stop == EngineStop::Duplicate && once.executions() == 1,
           "a duplicate submission does not fall back");
    expect(complete_engine_pass(once, Frame{1, 10000, 0}, life, 1, started) && started.remote_completed, "the single execution completes");
    EngineAttempt retry = attempt_engine_pass(once, job, life, 0, false);
    expect(!retry.admitted && !retry.fell_back && retry.stop == EngineStop::Completed && once.executions() == 1,
           "a completed frame is not executed again");
    job.id = 2;
    job.epoch = 3;
    job.uses = {{202, true}};
    EngineAttempt expired = attempt_engine_pass(once, job, life, 0, false);
    expect(!expired.admitted && !expired.fell_back && expired.stop == EngineStop::Expired && once.executions() == 1,
           "an expired epoch does not fall back");
    EngineAttempt expired_again = attempt_engine_pass(once, job, life, 0, true);
    expect(!expired_again.fell_back && expired_again.stop == EngineStop::Expired && once.executions() == 1,
           "an expired epoch does not fall back twice");
    job.epoch = 0;
    job.id = 3;
    job.uses = {{203, true}};
    EngineAttempt failed_remote = attempt_engine_pass(once, job, life, 0, true);
    expect(failed_remote.admitted && failed_remote.fell_back && once.executions() == 2, "a remote failure executes once");
    EngineAttempt failed_remote_again = attempt_engine_pass(once, job, life, 0, true);
    expect(!failed_remote_again.admitted && !failed_remote_again.fell_back && failed_remote_again.stop == EngineStop::Duplicate &&
               once.executions() == 2,
           "a failed frame is not failed again");

    Scheduler slow(2, 1.0);
    for (int i = 0; i < 20; ++i) slow.observe(1, 30, 0);
    expect(slow.estimate() == 32 && slow.path_p95(0) == 1 && slow.path_p95(2) == 0 && !slow.probe_open() && !slow.observe_probe(1),
           "probes stay closed before sustained rejection");
    for (int i = 0; i < 8; ++i) expect(!slow.admit(Frame{i + 1, 10, 0}, 0), "an over-budget frame stays rejected");
    expect(slow.probe_open() && slow.estimate() == 32, "eight rejections open a non-presenting probe");
    for (int i = 0; i < 20; ++i) expect(slow.observe_probe(1), "a probe sample is recorded off the present path");
    expect(slow.recovery_replaced() && !slow.probe_open() && slow.estimate() == 3 && slow.path_p95(0) == 1 && slow.path_p95(2) == 0,
           "probes replace processing and keep the measured transfer and present costs");
    expect(slow.admit(Frame{100, 10, 0}, 0) && !slow.admit(Frame{101, 1, 0}, 0) && !slow.observe_probe(1),
           "the deadline test is unchanged after recovery");

    Scheduler gap(2, 1.0);
    for (int i = 0; i < 20; ++i) gap.observe(2, 40, 1);
    for (int i = 0; i < 8; ++i) expect(!gap.admit(Frame{i + 1, 10, 0}, 0), "the interrupted window starts with rejection");
    for (int i = 0; i < 10; ++i) expect(gap.observe_probe(1), "a partial probe window is stored");
    expect(gap.recovery_probes() == 10 && gap.estimate() == 44 && gap.admit(Frame{100, 1000, 0}, 0), "an admitted frame pauses the probe");
    expect(!gap.probe_open() && gap.recovery_probes() == 10 && gap.path_p95(0) == 2 && gap.path_p95(2) == 1, "a pause keeps the partial window");
    for (int i = 0; i < 8; ++i) expect(!gap.admit(Frame{200 + i, 10, 0}, 0), "rejection resumes the same window");
    expect(gap.probe_open(), "the paused window opens again");
    for (int i = 0; i < 10; ++i) expect(gap.observe_probe(1), "the interrupted window can reach 20 samples");
    expect(gap.recovery_replaced() && gap.estimate() == 5 && gap.path_p95(0) == 2 && gap.path_p95(2) == 1,
           "a resumed window replaces processing only");

    Scheduler recover(2, 1.0);
    for (int i = 0; i < 20; ++i) recover.observe(2, 40, 1);
    int admitted_frames = 0;
    int probe_samples = 0;
    for (int frame = 0; frame < 300; ++frame) {
        const Frame ticket{frame, 10, recover.epoch()};
        if (recover.admit(ticket, 0)) {
            expect(recover.complete(ticket, 1), "a recovered frame completes");
            recover.observe(2, 1, 1);
            ++admitted_frames;
        } else if (recover.probe_open() && recover.observe_probe(1)) {
            ++probe_samples;
        }
    }
    expect(admitted_frames == 273 && probe_samples == 20 && recover.recovery_replaced() && recover.estimate() == 5 &&
               recover.path_p95(0) == 2 && recover.path_p95(2) == 1,
           "300 frames recover without putting probes on the present path");
    Scheduler parked(2, 1.0);
    for (int i = 0; i < 20; ++i) parked.observe(2, 40, 1);
    for (int i = 0; i < 8; ++i) expect(!parked.admit(Frame{i + 1, 10, 0}, 0), "open the probe before any measurement");
    AsyncProbes parked_probes;
    parked_probes.request(parked);
    expect(parked_probes.queued() == 1 && parked.recovery_probes() == 0 && parked.estimate() == 44, "a request does not measure");
    expect(parked_probes.collect(parked, 1) && parked.recovery_probes() == 1 && parked_probes.queued() == 0,
           "the measurement runs when the probe is collected");
    parked_probes.request(parked);
    expect(parked_probes.queued() == 1 && !parked_probes.collect(parked, std::numeric_limits<double>::quiet_NaN()) &&
               parked_probes.queued() == 1 && parked.recovery_probes() == 1 && !parked_probes.collect(parked, -1) &&
               parked_probes.queued() == 1 && parked.recovery_probes() == 1,
           "an invalid probe sample keeps the queued request");
    expect(parked_probes.collect(parked, 1) && parked_probes.queued() == 0 && parked.recovery_probes() == 2,
           "the kept request still collects a valid sample");
    const RecoveryRun faster = simulate_recovering_workload(300, 10);
    expect(faster.estimate_before == 44 && faster.probes == 20 && faster.admitted == 273 && faster.rejected == 27 &&
               faster.estimate_after == 5 && faster.transfer_p95 == 2 && faster.present_p95 == 1 && faster.recovered,
           "a workload that becomes faster is admitted after asynchronous probes");
    double pace = 0;
    expect(refresh_budget_ms(120, pace), "120 Hz deadline");
    Scheduler dropping(2, 1.0);
    for (int i = 0; i < 20; ++i) dropping.observe(1, 9, 1);
    const MovingBudget dropped = run_moving_budget(dropping, 60, pace, [](int) { return 1.0; });
    expect(dropped.frames == 60 && dropped.probes == 20 && dropped.admitted == 33 && dropped.rejected == 27 &&
               dropped.estimate_before == 12 && dropped.estimate_after == 4 && dropped.replaced &&
               dropped.transfer_p95 == 1 && dropped.process_p95 == 1 && dropped.present_p95 == 1,
           "the moving-scene loop admits once fresh processing falls from 9 ms to 1 ms");
    Scheduler stuck(2, 1.0);
    for (int i = 0; i < 20; ++i) stuck.observe(1, 9, 1);
    const MovingBudget slow_scene = run_moving_budget(stuck, 60, pace, [](int) { return 9.0; });
    expect(slow_scene.probes == AsyncProbes::kCap && slow_scene.admitted == 0 && slow_scene.rejected == 60 &&
               slow_scene.estimate_after == 12 && slow_scene.transfer_p95 == 1 && slow_scene.process_p95 == 9 &&
               slow_scene.present_p95 == 1 && !stuck.probe_open() && !stuck.observe_probe(9),
           "a slow moving scene keeps one 20-probe window and stays rejected");
    Scheduler slow_then_fast(2, 1.0);
    for (int i = 0; i < 20; ++i) slow_then_fast.observe(1, 9, 1);
    const MovingBudget recovered_late = run_moving_budget(slow_then_fast, 240, pace, [](int frame) { return frame < 90 ? 9.0 : 1.0; });
    expect(recovered_late.probes > AsyncProbes::kCap && recovered_late.admitted > 0 && recovered_late.replaced &&
               recovered_late.estimate_before == 12 && recovered_late.estimate_after == 4 && recovered_late.transfer_p95 == 1 &&
               recovered_late.process_p95 == 1 && recovered_late.present_p95 == 1,
           "a slow-then-fast scene opens a new probe window after cooldown and admission resumes");
    Scheduler aged(2, 1.0);
    for (int i = 0; i < 20; ++i) aged.observe(1, 9, 1);
    for (int i = 0; i < 8; ++i) expect(!aged.admit(Frame{i + 1, pace, 0}, 0), "open a probe in the old epoch");
    AsyncProbes old_probes;
    old_probes.request(aged);
    expect(old_probes.queued() == 1 && aged.recovery_probes() == 0, "the old epoch has a request and no sample");
    aged.invalidate_history();
    expect(!old_probes.collect(aged, 9) && old_probes.queued() == 0 && aged.recovery_probes() == 0 && aged.epoch() == 1,
           "a measurement from the previous epoch is not applied");
    for (int i = 0; i < 8; ++i) expect(!aged.admit(Frame{i + 1, pace, aged.epoch()}, 0), "the new epoch can open its own probe");
    expect(aged.probe_open() && !old_probes.due(aged), "the cleared request does not measure the new epoch");

    Scheduler clock(2, 0);
    for (int i = 0; i < 20; ++i) clock.observe(1, 0, 0);
    PassList flood;
    Pass flood_pass = job;
    flood_pass.local_p95_ms = 106;
    flood_pass.deadline_ms = 10000;
    flood_pass.uses = {{1, true}};
    int flood_ran = 0;
    for (int i = 0; i < 10000; ++i) {
        flood_pass.id = i;
        flood_pass.epoch = 0;
        EngineAttempt attempt = attempt_engine_pass(flood, flood_pass, clock, 0, false);
        if (!attempt.admitted || attempt.stop != EngineStop::None) break;
        if (!complete_engine_pass(flood, Frame{i, 10000, 0}, clock, 1, attempt)) break;
        ++flood_ran;
    }
    expect(flood_ran == 10000 && flood.executions() == 10000, "ten thousand frames execute once");
    flood_pass.id = 0;
    EngineAttempt stale = attempt_engine_pass(flood, flood_pass, clock, 0, false);
    expect(!stale.admitted && !stale.fell_back && stale.stop == EngineStop::Stale && flood.executions() == 10000,
           "a stale id is rejected after the 32-entry history");
    flood_pass.id = 9999;
    flood_pass.deadline_ms = 5000;
    EngineAttempt changed_deadline = attempt_engine_pass(flood, flood_pass, clock, 0, false);
    expect(!changed_deadline.admitted && !changed_deadline.fell_back && changed_deadline.stop == EngineStop::Duplicate &&
               flood.executions() == 10000,
           "a changed deadline is not a new frame");
    flood.reset_epoch(clock);
    flood_pass.id = 0;
    flood_pass.epoch = 1;
    flood_pass.deadline_ms = 10000;
    EngineAttempt new_epoch = attempt_engine_pass(flood, flood_pass, clock, 0, false);
    expect(new_epoch.admitted && new_epoch.stop == EngineStop::None && flood.executions() == 10001, "an epoch change accepts a fresh id");

    Scheduler order(2, 0);
    for (int i = 0; i < 20; ++i) order.observe(100, 0, 0);
    PassList queued;
    Pass head = engine_pass;
    head.id = 1;
    head.deadline_ms = 1000;
    head.uses = {{1, true}};
    Pass later = head;
    later.id = 2;
    later.uses = {{2, true}};
    expect(queued.admit(head, order, 0) && queued.admit(later, order, 0), "two passes are in flight");
    expect(queued.fail(Frame{2, 1000, 0}, order), "a non-head failure leaves the earlier pass");
    expect(!queued.fail(Frame{2, 1000, 0}, order), "a failed pass is not failed twice");
    expect(queued.inflight() == 1 && order.pending() == 1, "presentation order keeps the earlier pass");
    Pass reused = head;
    reused.id = 4;
    expect(!queued.admit(reused, order, 1), "the earlier pass still holds its hazard");
    Pass freed = later;
    freed.id = 3;
    expect(queued.admit(freed, order, 1), "the failed pass released its hazard");
    expect(queued.release(Frame{1, 1000, 0}, order, 1), "the earlier pass still presents first");
    expect(!queued.release(Frame{2, 1000, 0}, order, 1), "the failed pass is not presented");
    queued.reset_epoch(order);
    expect(queued.inflight() == 0 && order.epoch() == 1 && order.pending() == 0, "an epoch reset clears in-flight hazards");
    expect(!queued.fail(Frame{1, 1000, 0}, order), "an old frame cannot fail after the reset");
    Pass fresh = head;
    fresh.id = 5;
    fresh.epoch = 1;
    fresh.deadline_ms = 5000;
    expect(queued.admit(fresh, order, 0), "the new epoch can admit");
    expect(!queued.release(Frame{5, 5000, 0}, order, 1), "the old epoch does not complete the new pass");
    expect(queued.release(Frame{5, 5000, 1}, order, 1), "the matching epoch completes");

    ServiceQueue jobs(Budget{100, 1000});
    expect(jobs.push(Task{JobClass::Inference, 1, 1, 20}) == AdmitCode::Ok, "an inference job is admitted");
    Task running;
    expect(jobs.next(running) == AdmitCode::Ok && running.id == 20, "the admitted job is the one that runs");
    std::atomic<bool> cancel_job{false};
    int mid_calls = 0;
    const ServiceJob mid = jobs.execute(running, 4, &cancel_job, [&](int step) {
        ++mid_calls;
        if (step == 1) cancel_job.store(true);
    });
    expect(mid.admitted && mid.cancelled && !mid.completed && !mid.preempted && mid.finished == 2 && mid_calls == 2,
           "cancellation is checked before the next callback");
    ServiceQueue preempt(Budget{100, 1000});
    expect(preempt.push(Task{JobClass::Inference, 1, 1, 30}) == AdmitCode::Ok, "queue the preempted job");
    Task inference;
    expect(preempt.next(inference) == AdmitCode::Ok, "take the inference job");
    expect(preempt.push(Task{JobClass::Presentation, 1, 1, 31}) == AdmitCode::Ok, "presentation is already queued");
    int preempt_calls = 0;
    const ServiceJob stopped = preempt.execute(inference, 4, nullptr, [&](int) { ++preempt_calls; });
    expect(stopped.preempted && !stopped.admitted && !stopped.completed && !stopped.cancelled && stopped.finished == 0 && preempt_calls == 0,
           "presentation priority is checked before any callback");
    Task presentation;
    expect(preempt.next(presentation) == AdmitCode::Ok && presentation.id == 31, "the presentation still runs");

    ServiceQueue wide(Budget{100, 1000});
    wide.cancel();
    int wide_calls = 0;
    const ServiceJob blocked = wide.execute(Task{JobClass::Inference, 1, 1, 40}, 4, nullptr, [&](int) { ++wide_calls; });
    expect(blocked.cancelled && !blocked.admitted && !blocked.completed && blocked.finished == 0 && wide_calls == 0,
           "queue cancellation finishes no chunk");
    ServiceQueue during(Budget{100, 1000});
    expect(during.push(Task{JobClass::Inference, 1, 1, 41}) == AdmitCode::Ok, "queue the cancellable job");
    Task during_task;
    expect(during.next(during_task) == AdmitCode::Ok, "admit the cancellable job");
    int during_calls = 0;
    const ServiceJob queue_mid = during.execute(during_task, 4, nullptr, [&](int step) {
        ++during_calls;
        if (step == 0) during.cancel();
    });
    expect(queue_mid.admitted && queue_mid.cancelled && !queue_mid.completed && queue_mid.finished == 1 && during_calls == 1,
           "queue cancellation stops before the next callback");
    ServiceQueue tight(Budget{100, 5});
    expect(tight.push(Task{JobClass::Inference, 2, 2, 51}) == AdmitCode::Ok, "queue a bounded job");
    Task chunk;
    expect(tight.next(chunk) == AdmitCode::Ok, "admit the bounded job");
    int steps = 0;
    const ServiceJob bounded = tight.execute(chunk, 4, nullptr, [&](int) { ++steps; });
    expect(bounded.admitted && bounded.over_budget && !bounded.completed && !bounded.cancelled && bounded.finished == 2 && steps == 2,
           "a later chunk stops before its callback");
    ServiceQueue zero(Budget{0, 0});
    expect(zero.push(Task{JobClass::Inference, 1, 1, 90}) == AdmitCode::Ok, "queue a zero-budget job");
    Task denied;
    expect(zero.next(denied) == AdmitCode::OverBudget, "a zero budget admits nothing");
    int zero_calls = 0;
    const ServiceJob unpaid = zero.execute(Task{JobClass::Inference, 1, 1, 90}, 2, nullptr, [&](int) { ++zero_calls; });
    expect(!unpaid.admitted && !unpaid.completed && unpaid.finished == 0 && zero_calls == 0, "zero-budget execution runs no callback");
    ServiceQueue drained(Budget{100, 1000});
    expect(drained.push(Task{JobClass::Inference, 1, 1, 91}) == AdmitCode::Ok, "queue before the budget is cleared");
    Task held_job;
    expect(drained.next(held_job) == AdmitCode::Ok, "admit before the budget is cleared");
    drained.begin_frame(Budget{0, 0});
    int drained_calls = 0;
    const ServiceJob cleared = drained.execute(held_job, 3, nullptr, [&](int) { ++drained_calls; });
    expect(!cleared.admitted && !cleared.completed && cleared.finished == 0 && drained_calls == 0,
           "a new frame drops the stale admission");
    ServiceQueue locked(Budget{100, 1000});
    expect(locked.push(Task{JobClass::Inference, 1, 4, 70}) == AdmitCode::Ok, "queue an immutable admission");
    Task original;
    expect(locked.next(original) == AdmitCode::Ok, "admit the immutable task");
    Task changed = original;
    changed.bytes = 8;
    int changed_calls = 0;
    const ServiceJob rejected_cost = locked.execute(changed, 1, nullptr, [&](int) { ++changed_calls; });
    expect(!rejected_cost.admitted && changed_calls == 0 && locked.pending_admissions() == 1, "a changed cost is not the admitted task");
    const ServiceJob kept_job = locked.execute(original, 1, nullptr, [&](int) { ++changed_calls; });
    expect(kept_job.admitted && kept_job.completed && changed_calls == 1 && locked.pending_admissions() == 0, "the admitted requirements still run");
    ServiceQueue capped(Budget{1000, 100000});
    for (int i = 0; i < ServiceQueue::kCapacity; ++i) {
        expect(capped.push(Task{JobClass::Inference, 1, 1, i}) == AdmitCode::Ok, "fill the admission list");
    }
    for (int i = 0; i < ServiceQueue::kCapacity; ++i) {
        Task stored;
        expect(capped.next(stored) == AdmitCode::Ok, "store each admission");
    }
    expect(capped.pending_admissions() == ServiceQueue::kCapacity, "admissions stay within the queue capacity");
    expect(capped.push(Task{JobClass::Inference, 1, 1, 80}) == AdmitCode::Ok, "queue one more task");
    Task extra;
    expect(capped.next(extra) == AdmitCode::Full && capped.pending_admissions() == ServiceQueue::kCapacity && extra.id == 0,
           "a full admission list leaves the queued task in place");
    int ninth_calls = 0;
    const ServiceJob freed_slot = capped.execute(Task{JobClass::Inference, 1, 1, 0}, 1, nullptr, [&](int) { ++ninth_calls; });
    expect(freed_slot.completed && ninth_calls == 1, "one admission finishes and frees a slot");
    Task ninth;
    expect(capped.next(ninth) == AdmitCode::Ok && ninth.id == 80 && capped.pending_admissions() == ServiceQueue::kCapacity,
           "the ninth task is still queued");
    const ServiceJob ninth_job = capped.execute(ninth, 1, nullptr, [&](int) { ++ninth_calls; });
    expect(ninth_job.completed && ninth_calls == 2, "the ninth task runs after capacity is available");
    ServiceQueue room(Budget{100, 1000});
    room.set_model_capacity(100);
    expect(room.push(Task{JobClass::Inference, 1, 80, 1}) == AdmitCode::Ok, "queue the reserved job");
    expect(room.push(Task{JobClass::Inference, 1, 80, 2}) == AdmitCode::Ok, "queue the job waiting on that reservation");
    Task reserved;
    expect(room.next(reserved) == AdmitCode::Ok && room.resident_bytes() == 80, "the first job reserves model bytes");
    std::atomic<bool> stop_reserved{true};
    int reserved_calls = 0;
    const ServiceJob unused = room.execute(reserved, 2, &stop_reserved, [&](int) { ++reserved_calls; });
    expect(unused.cancelled && !unused.admitted && reserved_calls == 0 && room.resident_bytes() == 0,
           "cancellation before execution releases the reservation");
    Task resumed;
    expect(room.next(resumed) == AdmitCode::Ok && resumed.id == 2 && room.resident_bytes() == 80,
           "the next job can use the released capacity");
    ServiceQueue stage(Budget{100, 1000});
    stage.set_model_capacity(50);
    expect(stage.push(Task{JobClass::Inference, 1, 40, 3}) == AdmitCode::Ok, "queue the preempted reservation");
    expect(stage.push(Task{JobClass::Inference, 1, 40, 4}) == AdmitCode::Ok, "queue the job behind it");
    Task blocked_job;
    expect(stage.next(blocked_job) == AdmitCode::Ok, "reserve the preempted job");
    expect(stage.push(Task{JobClass::Presentation, 1, 1, 5}) == AdmitCode::Ok, "presentation arrives before execution");
    int stage_calls = 0;
    const ServiceJob yielded = stage.execute(blocked_job, 1, nullptr, [&](int) { ++stage_calls; });
    expect(yielded.preempted && stage_calls == 0 && stage.resident_bytes() == 0, "preemption before execution releases the reservation");
    Task shown;
    expect(stage.next(shown) == AdmitCode::Ok && shown.id == 5, "presentation still runs");
    Task after_preempt;
    expect(stage.next(after_preempt) == AdmitCode::Ok && after_preempt.id == 4 && stage.resident_bytes() == 40,
           "a later job consumes the released reservation");
    ServiceQueue shrink(Budget{100, 1000});
    shrink.set_model_capacity(10);
    expect(shrink.push(Task{JobClass::Inference, 1, 5, 11}) == AdmitCode::Ok, "queue the first 5-unit job");
    expect(shrink.push(Task{JobClass::Inference, 1, 5, 12}) == AdmitCode::Ok, "queue the second 5-unit job");
    Task left_job;
    Task right_job;
    expect(shrink.next(left_job) == AdmitCode::Ok && shrink.next(right_job) == AdmitCode::Ok && shrink.resident_bytes() == 10,
           "both 5-unit jobs are admitted under the old capacity");
    shrink.set_model_capacity(5);
    int shrink_calls = 0;
    const ServiceJob left_run = shrink.execute(left_job, 1, nullptr, [&](int) { ++shrink_calls; });
    expect(left_run.over_budget && !left_run.admitted && shrink_calls == 0 && shrink.resident_bytes() == 5,
           "the first job is rejected and its reservation is released");
    const ServiceJob right_run = shrink.execute(right_job, 1, nullptr, [&](int) { ++shrink_calls; });
    expect(right_run.over_budget && !right_run.admitted && shrink_calls == 0 && shrink.resident_bytes() == 0,
           "the second job is rejected before its callback");
    expect(shrink.push(Task{JobClass::Inference, 1, 5, 13}) == AdmitCode::Ok, "queue a job for the released capacity");
    Task refit;
    expect(shrink.next(refit) == AdmitCode::Ok && refit.id == 13 && shrink.resident_bytes() == 5,
           "a later 5-unit job fits the reduced capacity");
    ServiceQueue refit_queue(Budget{100, 1000});
    refit_queue.set_model_capacity(10);
    expect(refit_queue.push(Task{JobClass::Inference, 1, 5, 21}) == AdmitCode::Ok, "queue the job released before it runs");
    expect(refit_queue.push(Task{JobClass::Inference, 1, 5, 22}) == AdmitCode::Ok, "queue the job that fits after that release");
    Task unused_job;
    Task fitting_job;
    expect(refit_queue.next(unused_job) == AdmitCode::Ok && refit_queue.next(fitting_job) == AdmitCode::Ok &&
               refit_queue.resident_bytes() == 10,
           "both jobs are admitted before the capacity shrinks");
    refit_queue.set_model_capacity(5);
    std::atomic<bool> stop_unused{true};
    int fitting_calls = 0;
    const ServiceJob unused_release = refit_queue.execute(unused_job, 1, &stop_unused, [&](int) { ++fitting_calls; });
    expect(unused_release.cancelled && fitting_calls == 0 && refit_queue.resident_bytes() == 5,
           "cancelling the unused job releases its reservation after the shrink");
    const ServiceJob fitting_run = refit_queue.execute(fitting_job, 1, nullptr, [&](int) { ++fitting_calls; });
    expect(fitting_run.completed && fitting_run.admitted && !fitting_run.over_budget && fitting_calls == 1,
           "an already-admitted job that now fits runs after the unused release");
    // No capacity shrink anywhere below: a later-chunk overrun of one job must
    // not mark the other still-admitted jobs stale.
    ServiceQueue timed(Budget{12, 1000});
    timed.set_model_capacity(1000);
    expect(timed.push(Task{JobClass::Inference, 4, 10, 31}) == AdmitCode::Ok, "no shrink: queue the time-overrun job");
    expect(timed.push(Task{JobClass::Inference, 4, 10, 32}) == AdmitCode::Ok, "no shrink: queue the second time job");
    expect(timed.push(Task{JobClass::Inference, 4, 10, 33}) == AdmitCode::Ok, "no shrink: queue the third time job");
    Task timed_first;
    Task timed_second;
    Task timed_third;
    expect(timed.next(timed_first) == AdmitCode::Ok && timed.next(timed_second) == AdmitCode::Ok &&
               timed.next(timed_third) == AdmitCode::Ok && timed.resident_bytes() == 30,
           "no shrink: all three time jobs are admitted within model capacity");
    int timed_calls = 0;
    const ServiceJob timed_overrun = timed.execute(timed_first, 3, nullptr, [&](int) { ++timed_calls; });
    expect(timed_overrun.over_budget && timed_overrun.admitted && timed_overrun.finished == 1 && timed_calls == 1,
           "no shrink: the first job overruns the frame time budget at a later chunk after one chunk ran");
    const ServiceJob timed_second_run = timed.execute(timed_second, 1, nullptr, [&](int) { ++timed_calls; });
    expect(timed_second_run.completed && !timed_second_run.over_budget && timed_calls == 2,
           "no shrink: the second admitted job still completes after the time overrun");
    const ServiceJob timed_third_run = timed.execute(timed_third, 1, nullptr, [&](int) { ++timed_calls; });
    expect(timed_third_run.completed && !timed_third_run.over_budget && timed_calls == 3,
           "no shrink: the third admitted job still completes after the time overrun");
    ServiceQueue byte_bound(Budget{1000, 20});
    byte_bound.set_model_capacity(1000);
    expect(byte_bound.push(Task{JobClass::Inference, 1, 5, 41}) == AdmitCode::Ok, "no shrink: queue the byte-overrun job");
    expect(byte_bound.push(Task{JobClass::Inference, 1, 5, 42}) == AdmitCode::Ok, "no shrink: queue the second byte job");
    expect(byte_bound.push(Task{JobClass::Inference, 1, 5, 43}) == AdmitCode::Ok, "no shrink: queue the third byte job");
    Task byte_first;
    Task byte_second;
    Task byte_third;
    expect(byte_bound.next(byte_first) == AdmitCode::Ok && byte_bound.next(byte_second) == AdmitCode::Ok &&
               byte_bound.next(byte_third) == AdmitCode::Ok && byte_bound.resident_bytes() == 15,
           "no shrink: all three byte jobs are admitted within model capacity");
    int byte_calls = 0;
    const ServiceJob byte_overrun = byte_bound.execute(byte_first, 3, nullptr, [&](int) { ++byte_calls; });
    expect(byte_overrun.over_budget && byte_overrun.admitted && byte_overrun.finished == 2 && byte_calls == 2,
           "no shrink: the first job overruns the frame byte budget at a later chunk after two chunks ran");
    const ServiceJob byte_second_run = byte_bound.execute(byte_second, 1, nullptr, [&](int) { ++byte_calls; });
    expect(byte_second_run.completed && !byte_second_run.over_budget && byte_calls == 3,
           "no shrink: the second admitted job still completes after the byte overrun");
    const ServiceJob byte_third_run = byte_bound.execute(byte_third, 1, nullptr, [&](int) { ++byte_calls; });
    expect(byte_third_run.completed && !byte_third_run.over_budget && byte_calls == 4,
           "no shrink: the third admitted job still completes after the byte overrun");
    ServiceQueue plain(Budget{100, 1000});
    plain.set_model_capacity(100);
    expect(plain.push(Task{JobClass::Inference, 1, 5, 51}) == AdmitCode::Ok, "no shrink: queue the first plain job");
    expect(plain.push(Task{JobClass::Inference, 1, 5, 52}) == AdmitCode::Ok, "no shrink: queue the second plain job");
    Task plain_first;
    Task plain_second;
    expect(plain.next(plain_first) == AdmitCode::Ok && plain.next(plain_second) == AdmitCode::Ok,
           "no shrink: both plain jobs are admitted");
    int plain_calls = 0;
    const ServiceJob plain_first_run = plain.execute(plain_first, 2, nullptr, [&](int) { ++plain_calls; });
    const ServiceJob plain_second_run = plain.execute(plain_second, 2, nullptr, [&](int) { ++plain_calls; });
    expect(plain_first_run.completed && plain_second_run.completed && plain_calls == 4,
           "no shrink: both admitted jobs execute normally and complete");
    int unadmitted_calls = 0;
    const ServiceJob skipped_job = drained.execute(Task{JobClass::Inference, 1, 1, 92}, 1, nullptr, [&](int) { ++unadmitted_calls; });
    expect(!skipped_job.admitted && !skipped_job.completed && unadmitted_calls == 0, "execution requires admission");
}

void test_orchestration() {
    std::vector<WorkItem> items(3);
    items[0] = WorkItem{};
    items[0].id = 3;
    items[0].kind = WorkClass::Batch;
    items[0].deadline_ms = 5;
    items[0].ready_ms = 0;
    items[1].id = 1;
    items[1].kind = WorkClass::Presentation;
    items[1].deadline_ms = 50;
    items[1].ready_ms = 0;
    items[2].id = 2;
    items[2].kind = WorkClass::Inference;
    items[2].deadline_ms = 10;
    items[2].ready_ms = 0;
    order_work(items, 100, 1000);
    expect(items[0].kind == WorkClass::Presentation && items[1].id == 2, "presentation stays ahead of starved batch work");
    SimAdapter slow{1, "simulated-5080", 16ull << 30, 0, 2.0, true, false};
    WorkItem present = items[0];
    present.kind = WorkClass::Presentation;
    present.eligible_to_move = true;
    present.local = {0, 0, 20, 0, 0, 0, 1};
    present.remote = {1, 0, 5, 1, 0, 0, 1};
    present.deadline_ms = 100;
    expect(place_work(present, slow, 0).where == PlaceResult::Local, "presentation is not migrated");
    WorkItem job;
    job.id = 8;
    job.kind = WorkClass::Inference;
    job.eligible_to_move = true;
    job.deadline_ms = 100;
    job.local = {0, 0, 12, 0, 0, 0, 0};
    job.remote = {1, 0, 2, 1, 0, 0, 0};
    const PlaceDecision placed = place_work(job, slow, 0);
    expect(placed.where == PlaceResult::Remote && placed.claim == ClaimState::Simulated, "a simulated advantage can move eligible work");
    job.deadline_ms = 5;
    expect(place_work(job, slow, 0).where == PlaceResult::Local, "a missed remote deadline stays local");
    slow.memory_bytes = 10;
    job.deadline_ms = 100;
    job.bytes = 32;
    expect(place_work(job, slow, 0).where == PlaceResult::Local, "a full memory domain refuses the move");
    SimAdapter absent{2, "absent", 1, 0, 1, false, false};
    job.bytes = 1;
    expect(place_work(job, absent, 0).claim == ClaimState::Simulated && place_work(job, absent, 0).where == PlaceResult::Local,
           "an absent adapter is not a hardware route");
    SimAdapter twice{1, "scaled", 16ull << 30, 0, 2.0, true, false};
    WorkItem scaled;
    scaled.kind = WorkClass::Inference;
    scaled.eligible_to_move = true;
    scaled.deadline_ms = 100;
    scaled.local = {0, 0, 40, 0, 0, 0, 0};
    scaled.remote = {10, 0, 5, 10, 0, 0, 0};
    expect(place_work(scaled, twice, 0).where == PlaceResult::Remote, "execution scale does not multiply the transfers");
    scaled.remote.exec_ms = -1;
    expect(place_work(scaled, twice, 0).where == PlaceResult::Rejected, "a negative cost is rejected");
    scaled.remote.exec_ms = 5;
    scaled.ready_ms = 80;
    expect(place_work(scaled, twice, 0).where == PlaceResult::Local, "work that is not ready yet can miss the deadline");
    expect(place_work(scaled, twice, std::numeric_limits<double>::quiet_NaN()).where == PlaceResult::Rejected, "a bad timestamp is rejected");
    Residency memory({SimAdapter{0, "5090", 100, 0, 1, true, false}, SimAdapter{1, "5080", 40, 0, 1, true, false}});
    expect(memory.allocate(1, 0, 80, true) && memory.allocate(2, 1, 30, false) && memory.pooled() == 0, "domains stay separate");
    expect(!memory.allocate(3, 1, 20, false), "the second domain cannot borrow from the first");
    expect(memory.write(2) && !memory.evict(1, 30) && memory.used(1) == 30, "a dirty resource is not evicted");
    ProfileBook book;
    ProfileRow row;
    row.key = {"orbit", "1", "5090", "617.42", "internal", 1920, 1080};
    row.strategy = "native-only";
    book.store(row);
    ProfileKey changed = row.key;
    changed.driver = "next";
    expect(book.invalidate(changed) == 1, "a driver change stales the profile");
    std::string strategy;
    expect(!book.recommend("orbit", strategy), "a stale profile is not a recommendation");
    expect(choose_topology(PresentTopology::LocalPrimary, true, false).allowed, "local presentation stays available");
    const TopologyChoice blocked = choose_topology(PresentTopology::ReturnToPrimary, false, false);
    expect(!blocked.allowed && blocked.claim == ClaimState::PendingPhysical, "a missing secondary display path stays pending");
    const TopologyChoice simulated = choose_topology(PresentTopology::SecondaryPresents, true, true);
    expect(simulated.allowed && simulated.claim == ClaimState::Simulated, "a simulated topology is not hardware-tested");
    AsyncGraph graph(2, 2);
    expect(graph.submit(GraphNode{1, {}, WorkClass::Batch, false, false, 0}), "batch node");
    expect(graph.submit(GraphNode{2, {}, WorkClass::Presentation, false, false, 0}), "presentation node");
    expect(!graph.submit(GraphNode{3, {}, WorkClass::Service, false, false, 0}), "the graph bound holds");
    const auto ready = graph.ready();
    expect(ready.size() == 2 && ready[0] == 2, "presentation is ready before batch");
    expect(graph.complete(2) && graph.cancel(1) == 1, "completion and cancel are isolated");
    AsyncGraph steal(2, 4);
    expect(steal.submit(GraphNode{4, {}, WorkClass::Presentation, false, false, 0}) && !steal.steal(0, 1), "presentation does not move");
    expect(steal.submit(GraphNode{5, {}, WorkClass::Background, false, false, 0}) && steal.steal(0, 1), "eligible background work can move");
    AsyncGraph dependencies(1, 4);
    expect(dependencies.submit(GraphNode{1, {}, WorkClass::Batch, false, false, 0}), "root node");
    expect(!dependencies.submit(GraphNode{2, {99}, WorkClass::Batch, false, false, 0}), "an unknown dependency is rejected");
    expect(!dependencies.submit(GraphNode{2, {2}, WorkClass::Batch, false, false, 0}), "a self cycle is rejected");
    expect(!dependencies.submit(GraphNode{2, {1}, WorkClass::Batch, false, false, 3}), "a queue outside the graph is rejected");
    expect(dependencies.submit(GraphNode{2, {1}, WorkClass::Background, false, false, 0}), "a dependent node");
    expect(!dependencies.complete(2), "a blocked node cannot complete");
    expect(!dependencies.steal(0, 0) && dependencies.cancel(1) == 2, "cancellation reaches the dependent node");
    expect(dependencies.retained() == 0, "cancelled nodes are released");
    AsyncGraph retained_graph(1, 2);
    for (int id = 10; id < 14; ++id) {
        expect(retained_graph.submit(GraphNode{id, {}, WorkClass::Batch, false, false, 0}) && retained_graph.complete(id) &&
                   retained_graph.retained() == 0,
               "finished nodes do not accumulate");
    }
    AsyncGraph closed(1, 2);
    expect(!closed.submit(GraphNode{1, {}, WorkClass::Batch, true, false, 0}), "a completed node is not admitted");
    expect(!closed.submit(GraphNode{2, {}, WorkClass::Batch, false, true, 0}), "a cancelled node is not admitted");
    expect(closed.inflight() == 0 && closed.retained() == 0, "rejected nodes do not occupy the graph");
    expect(closed.submit(GraphNode{3, {}, WorkClass::Batch, false, false, 0}) && closed.submit(GraphNode{4, {}, WorkClass::Batch, false, false, 0}),
           "fresh nodes fill the bound");
    expect(!closed.submit(GraphNode{5, {}, WorkClass::Batch, false, false, 0}), "capacity is exhausted");
    expect(closed.complete(3) && closed.inflight() == 1 && closed.submit(GraphNode{5, {}, WorkClass::Batch, false, false, 0}),
           "completion restores a slot");
    AsyncGraph refs(1, 4);
    expect(refs.submit(GraphNode{1, {}, WorkClass::Batch, false, false, 0}) && refs.submit(GraphNode{2, {1}, WorkClass::Batch, false, false, 0}),
           "a dependent reference");
    expect(refs.complete(1) && refs.retained() == 2 && refs.inflight() == 1, "a dependent keeps the finished node");
    expect(refs.complete(2) && refs.retained() == 0 && refs.inflight() == 0, "both nodes leave after the dependent finishes");
}

void test_protocol() {
    const uint8_t token[] = {1, 2, 3, 4, 5, 6, 7, 8};
    OrbitJob job{320, 180, 2, 7, 1};
    auto encoded = encode_request(token, sizeof(token), job);
    DecodedRequest decoded = decode_request(encoded.data(), encoded.size(), token, sizeof(token));
    expect(decoded.ok() && decoded.job.tick == 7 && decoded.job.k == 2, "request round trip");
    uint8_t wrong[] = {1, 2, 3, 4, 5, 6, 7, 9};
    expect(decode_request(encoded.data(), encoded.size(), wrong, sizeof(wrong)).status == WorkerStatus::Auth, "bad token");
    encoded[8] = 2;
    expect(decode_request(encoded.data(), encoded.size(), token, sizeof(token)).status == WorkerStatus::Version, "bad version");
    const uint8_t pixels[] = {9, 8, 7, 6};
    auto response_bytes = encode_response(WorkerStatus::Ok, pixels, 4);
    pixels;  // source can change after encode; the buffer owns its copy
    WorkerResponse response = decode_response(response_bytes.data(), response_bytes.size());
    expect(response.status == WorkerStatus::Ok && response.payload.size() == 4 && response.payload[0] == 9, "owned response");
    uint32_t huge = kMaxPayload + 1;
    auto claimed = encode_response(WorkerStatus::Ok, pixels, 4);
    claimed[16] = static_cast<uint8_t>(huge);
    claimed[17] = static_cast<uint8_t>(huge >> 8);
    claimed[18] = static_cast<uint8_t>(huge >> 16);
    claimed[19] = static_cast<uint8_t>(huge >> 24);
    expect(decode_response(claimed.data(), claimed.size()).status == WorkerStatus::TooLarge, "bounded payload");
    expect(!tokens_equal(token, token, 0), "empty token");
#ifdef _WIN32
    std::array<uint8_t, 32> key{};
    expect(!token_key(nullptr, 0, key) && key[0] == 0, "key derivation failure does not produce a key");
    expect(token_key(token, sizeof(token), key), "token derives a key");
    std::remove("nonce-test.bin");
    NonceStore store;
    expect(NonceStore::open("nonce-test.bin", store), "nonce store creates a counter");
    uint32_t salt_a = 0, salt_b = 0;
    uint64_t counter_a = 0, counter_b = 0;
    expect(store.issue(salt_a, counter_a) && store.issue(salt_b, counter_b), "two nonces are issued");
    expect(salt_a == salt_b && counter_a != counter_b && counter_b == counter_a + 1, "issued counters are unique");
    NonceStore restarted;
    expect(NonceStore::open("nonce-test.bin", restarted) && restarted.salt() == salt_a && restarted.next_counter() == counter_b + 1,
           "a restart continues the counter");
    uint32_t salt_c = 0;
    uint64_t counter_c = 0;
    expect(restarted.issue(salt_c, counter_c) && counter_c == counter_b + 1, "the restarted store does not reuse a counter");
    const uint8_t body[] = {'o', 'k'};
    auto sealed = seal_buffer(key.data(), key.size(), body, sizeof(body), salt_a, counter_a, 0);
    auto retry = seal_buffer(key.data(), key.size(), body, sizeof(body), salt_b, counter_b, 1);
    expect(!sealed.empty() && !retry.empty() && sealed != retry, "a retry uses a different nonce");
    std::vector<uint8_t> opened;
    uint32_t opened_salt = 0;
    uint64_t opened_counter = 0;
    expect(open_buffer(key.data(), key.size(), sealed.data(), sealed.size(), 0, opened_salt, opened_counter, opened) &&
               opened_salt == salt_a && opened_counter == counter_a && opened.size() == 2 && opened[0] == 'o',
           "sealed payload round-trips");
    SeenNonces seen;
    expect(seen.accept(opened_salt, opened_counter) && !seen.accept(opened_salt, opened_counter), "a repeated nonce is rejected");
    expect(seen.accept(opened_salt, opened_counter + 1), "the next nonce is accepted");
    sealed.back() ^= 1;
    expect(!open_buffer(key.data(), key.size(), sealed.data(), sealed.size(), 0, opened_salt, opened_counter, opened),
           "a tampered seal is rejected");
    std::array<uint8_t, 32> zero{};
    expect(seal_buffer(zero.data(), zero.size(), body, sizeof(body), salt_a, counter_a, 0).empty(), "an all-zero key is not used");
    std::remove("nonce-pair.bin");
    NonceStore left;
    NonceStore right;
    expect(NonceStore::open("nonce-pair.bin", left) && NonceStore::open("nonce-pair.bin", right), "two stores share one file");
    uint32_t pair_salt_a = 0, pair_salt_b = 0;
    uint64_t pair_a = 0, pair_b = 0;
    expect(left.issue(pair_salt_a, pair_a) && right.issue(pair_salt_b, pair_b), "both writers issue");
    expect(pair_salt_a == pair_salt_b && pair_a != pair_b && pair_b == pair_a + 1, "two writers do not reuse a counter");
    uint32_t thread_salt_a = 0, thread_salt_b = 0;
    uint64_t thread_a = 0, thread_b = 0;
    std::thread writer_a([&] { left.issue(thread_salt_a, thread_a); });
    std::thread writer_b([&] { right.issue(thread_salt_b, thread_b); });
    writer_a.join();
    writer_b.join();
    expect(thread_a != 0 && thread_b != 0 && thread_a != thread_b && thread_salt_a == thread_salt_b, "overlapping writers take distinct counters");
    std::remove("replay-test.bin");
    ReplayLog replay;
    expect(ReplayLog::open("replay-test.bin", replay) && replay.accept(pair_salt_a, 5), "the first counter is stored");
    expect(!replay.accept(pair_salt_a, 5) && !replay.accept(pair_salt_a, 4), "a replay and an older counter are rejected");
    ReplayLog reopened;
    expect(ReplayLog::open("replay-test.bin", reopened) && !reopened.accept(pair_salt_a, 5) && reopened.accept(pair_salt_a, 6),
           "replay state survives a restart");
    std::remove("nonce-test.bin");
    std::remove("nonce-pair.bin");
    std::remove("replay-test.bin");
#endif
}

void test_sdk() {
    OpensliScheduler* scheduler = nullptr;
    expect(opensli_scheduler_create(4, 1, &scheduler) == -1 && scheduler == nullptr, "sdk rejects capacity");
    expect(opensli_scheduler_create(2, 1, &scheduler) == 0, "sdk create");
    expect(opensli_scheduler_admit(scheduler, 0, 100, 0, 0, 1) == 1, "sdk cold reject");
    for (int i = 0; i < 20; ++i) expect(opensli_scheduler_observe(scheduler, 1, 2, 1) == 0, "sdk observe");
    expect(opensli_scheduler_admit(scheduler, 0, 20, 0, 0, 1) == 0, "sdk admit");
    expect(opensli_scheduler_complete(scheduler, 1, 20, 0, 10) == 2, "mismatched completion");
    expect(opensli_scheduler_complete(scheduler, 0, 20, 0, 21) == 1, "late frame retired");
    for (int i = 1; i <= 10; ++i) {
        expect(opensli_scheduler_admit(scheduler, i, 100, 0, i, 1) == 0, "reuse slot");
        expect(opensli_scheduler_complete(scheduler, i, 100, 0, i + 1) == 0, "retire frame");
    }
    const uint32_t src[1] = {pack_rgba8(10, 20, 30)};
    uint32_t dst[1] = {};
    expect(opensli_upscale_rgba8(src, 1, 1, dst, 1, 1) == 0 && dst[0] == src[0], "sdk upscale");
    opensli_scheduler_destroy(scheduler);
}

#ifdef _WIN32
std::string http_get(int port, const char* path) {
    SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(socket_handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        closesocket(socket_handle);
        return {};
    }
    const std::string request = std::string("GET ") + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    send(socket_handle, request.data(), static_cast<int>(request.size()), 0);
    std::string response;
    char buffer[1024];
    for (;;) {
        const int n = recv(socket_handle, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        response.append(buffer, buffer + n);
    }
    closesocket(socket_handle);
    return response;
}

void test_http() {
    LoopbackServer server("{\"status\":\"ok\",\"version\":\"0.9.0-dev\"}", "<!doctype html><title>OpenSLI</title><p>loopback</p>");
    std::thread thread([&] { server.serve_one(); });
    const std::string health = http_get(server.port(), "/health");
    thread.join();
    expect(health.find("200") != std::string::npos && health.find("\"status\":\"ok\"") != std::string::npos, "health");
    std::thread page([&] { server.serve_one(); });
    const std::string root = http_get(server.port(), "/");
    page.join();
    expect(root.find("200") != std::string::npos && root.find("loopback") != std::string::npos, "management page");
}

void test_process_bridge() {
    ProcessResult missing = run_llama(LlamaRequest{});
    expect(missing.error.find("not configured") != std::string::npos, "llama stays unconfigured");
    ProcessResult echoed = run_bounded(L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c echo opensli-bridge", 3000, 4096);
    expect(echoed.ran && !echoed.timed_out && echoed.output.find("opensli-bridge") != std::string::npos, "bounded process");
    ProcessResult timed = run_bounded(L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c ping -n 5 127.0.0.1", 200, 4096);
    expect(timed.ran && timed.timed_out, "process budget cancels the child");
    std::atomic<bool> cancel{true};
    ProcessResult stopped = run_bounded(L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c ping -n 30 127.0.0.1", 5000, 4096, &cancel);
    expect(stopped.ran && stopped.cancelled && !stopped.timed_out, "an explicit cancel stops the child");
    ServiceQueue application(Budget{5000, 1000000});
    expect(application.push(Task{JobClass::Inference, 10, 32, 70}) == AdmitCode::Ok, "queue the application job");
    Task application_task;
    expect(application.next(application_task) == AdmitCode::Ok, "admit the application job");
    int ran = 0;
    const ServiceJob done = application.execute(application_task, 1, nullptr, [&](int) {
        ProcessResult echo = run_bounded(L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c echo opensli-job", 3000, 4096);
        if (echo.ran && echo.output.find("opensli-job") != std::string::npos) ++ran;
    });
    expect(done.completed && done.finished == 1 && ran == 1, "a bounded application command runs inside the service job");
    ServiceQueue refused(Budget{5000, 1000000});
    refused.cancel();
    int spawned = 0;
    const ServiceJob skipped = refused.execute(Task{JobClass::Inference, 10, 32, 71}, 1, nullptr, [&](int) { ++spawned; });
    expect(skipped.cancelled && skipped.finished == 0 && spawned == 0, "queue cancellation runs no application command");
    ProcessResult remote = probe_comfy("http://example.com/prompt", 200);
    expect(remote.error.find("127.0.0.1") != std::string::npos, "comfy stays on loopback");
    LoopbackServer server("{\"status\":\"ok\"}", "<p>ok</p>");
    std::thread thread([&] { server.serve_one(); });
    ProcessResult local = probe_comfy("http://127.0.0.1:" + std::to_string(server.port()) + "/health", 2000);
    thread.join();
    expect(local.ran && local.exit_code == 0, "comfy probe reaches loopback");
}

#endif

void test_copy_window() {
    auto noop = [](uint32_t, uint32_t) {};
    for (uint32_t invalid : {0u, 4u, UINT32_MAX}) {
        bool rejected = false;
        try { copy_window(invalid, 1, noop, noop, noop); }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "invalid copy depth rejected");
    }
    for (uint32_t cap : {1u, 2u, 3u}) {
        for (uint32_t count : {1u, 2u, 7u, 1001u}) {
            uint32_t busy = 0, next = 0, actual = 0;
            uint32_t id[3]{}, state[3]{};
            auto peak = copy_window(cap, count,
                [&](uint32_t slot, uint32_t seq) {
                    expect(slot < cap && !state[slot], "only a retired slot may be acquired");
                    state[slot] = 1;
                    id[slot] = seq;
                    ++busy;
                    actual = (std::max)(actual, busy);
                    expect(busy <= cap, "hard copy cap");
                },
                [&](uint32_t slot, uint32_t seq) {
                    expect(state[slot] == 1 && id[slot] == seq, "correct source fence");
                    state[slot] = 2;
                },
                [&](uint32_t slot, uint32_t seq) {
                    expect(state[slot] == 2 && id[slot] == seq && seq == next++, "retire in order");
                    state[slot] = 0;
                    --busy;
                });
            expect(!busy && next == count && peak == actual && peak == (std::min)(count, cap), "full drain");
        }
    }
    uint32_t retired = 0;
    bool stopped = false;
    try {
        copy_window(3, 7, noop, noop, [&](uint32_t, uint32_t seq) {
            const uint32_t word = kTransportPattern ^ (seq == 4 ? 1u : seq);
            if (!copied_words_match(&word, 1, 4, kTransportPattern ^ seq))
                throw std::runtime_error("stale transfer");
            ++retired;
        });
    } catch (const std::runtime_error&) { stopped = true; }
    expect(stopped && retired == 4, "stale middle copy stops the batch");
}

void test_transport_probe() {
    uint32_t words[4] = {kTransportPattern, kTransportPattern, 0u, 0u};
    expect(copied_words_match(words, 4, 8, kTransportPattern), "pattern matches the copied prefix");
    words[1] ^= 1u;
    expect(!copied_words_match(words, 4, 8, kTransportPattern), "corrupted copied word fails");
    words[1] = kTransportPattern;
    words[3] = 1u;
    expect(!copied_words_match(words, 4, 8, kTransportPattern), "corrupted tail fails");
    expect(!copied_words_match(words, 4, 7, kTransportPattern), "odd transfer size fails");
    expect(!copied_words_match(nullptr, 4, 8, kTransportPattern), "missing buffer fails");

    const PublishedProbe missing = publish_probe(ProbeBlock::MissingExtension, true, 5, 1.0, 2.0, 3.0);
    expect(!missing.supported && !missing.has_time && missing.median_ms == 0, "missing extension publishes no time");
    expect(std::string(missing.detail).find("VK_EXT_external_memory_host") != std::string::npos, "missing extension names the extension");

    const PublishedProbe unsupported = publish_probe(ProbeBlock::UnsupportedTransferBuffer, true, 5, 1.0, 2.0, 3.0);
    expect(!unsupported.supported && !unsupported.has_time && unsupported.samples == 0, "unsupported transfer buffer publishes no time");
    expect(std::string(unsupported.detail).find("transfer buffers") != std::string::npos, "unsupported buffer is named");

    const PublishedProbe corrupt = publish_probe(ProbeBlock::CorruptOutput, false, 5, 9.0, 10.0, 11.0);
    expect(corrupt.supported && !corrupt.integrity && !corrupt.has_time && corrupt.samples == 0 && corrupt.median_ms == 0,
           "corrupted output drops collected times");

    const PublishedProbe mismatch = publish_probe(ProbeBlock::None, false, 5, 9.0, 10.0, 11.0);
    expect(!mismatch.has_time && mismatch.median_ms == 0 && mismatch.p99_ms == 0, "failed pattern check drops percentiles");

    const PublishedProbe ok = publish_probe(ProbeBlock::None, true, 7, 0.25, 0.4, 0.5);
    expect(ok.supported && ok.integrity && ok.has_time && ok.samples == 7 && ok.p95_ms == 0.4 && ok.p99_ms == 0.5,
           "verified probe keeps its samples");
    const PublishedProbe cold = publish_probe(ProbeBlock::None, true, 0, 1, 1, 1);
    expect(cold.integrity && !cold.has_time, "zero samples are not a timing result");

    expect(classify_transport_failure("VK_EXT_external_memory_host missing on one or both adapters") ==
               ProbeBlock::MissingExtension,
           "classify missing extension");
    expect(classify_transport_failure("Host import unsupported for transfer buffers") == ProbeBlock::UnsupportedTransferBuffer,
           "classify unsupported buffer");
    expect(classify_transport_failure("Transfer integrity failure") == ProbeBlock::CorruptOutput, "classify corrupt output");
}

void test_frame_gate() {
    OwnedFrame frame;
    frame.consent = true;
    frame.fence_signaled = true;
    frame.width = 8;
    frame.height = 8;
    frame.frame_id = 4;
    frame.monotonic_ns = 1000;
    FrameGate gate;
    frame.consent = false;
    const GateDecision denied = gate.evaluate(frame);
    expect(denied.action == GateAction::Bypass && gate.epoch() == 0, "consent is required");
    frame.consent = true;
    frame.protected_content = true;
    expect(gate.evaluate(frame).reason == std::string("protected surface skipped"), "protected surface is skipped");
    frame.protected_content = false;
    frame.capture_other_process = true;
    expect(std::string(gate.evaluate(frame).reason).find("desktop capture") != std::string::npos, "other-process capture stays off");
    frame.capture_other_process = false;
    frame.bypass = true;
    expect(gate.evaluate(frame).action == GateAction::Bypass, "caller bypass");
    frame.bypass = false;
    frame.color = ColorSpace::Hdr10;
    expect(std::string(gate.evaluate(frame).reason).find("hdr") != std::string::npos, "hdr without a surface bypasses");
    frame.color = ColorSpace::Srgb8;
    frame.crop_x = 6;
    frame.crop_w = 4;
    frame.crop_h = 2;
    expect(std::string(gate.evaluate(frame).reason).find("crop") != std::string::npos, "crop outside the frame bypasses");
    frame.crop_x = 1;
    frame.crop_y = 2;
    frame.crop_w = 3;
    frame.crop_h = 4;
    std::vector<uint32_t> pixels(64);
    for (uint32_t i = 0; i < pixels.size(); ++i) pixels[i] = i;
    const auto view = sdr_view(pixels, frame);
    expect(view.data && view.width == 3 && view.height == 4 && view.row(0)[0] == 17 &&
           view.row(3)[2] == 43, "crop respects source stride on first and last rows");
    pixels.pop_back();
    expect(!sdr_view(pixels, frame).data, "short source buffer denied");
    pixels.push_back(63);
    frame.color = ColorSpace::Hdr10;
    frame.hdr_surface = true;
    expect(!sdr_view(pixels, frame).data, "HDR metadata cannot enable SDR output");
    frame.color = ColorSpace::Srgb8;
    frame.fence_signaled = false;
    expect(std::string(gate.evaluate(frame).reason).find("fence") != std::string::npos, "unsignaled fence bypasses");
    frame.fence_signaled = true;
    frame.monotonic_ns = 0;
    expect(std::string(gate.evaluate(frame).reason).find("timestamp") != std::string::npos, "missing timestamp bypasses");
    frame.monotonic_ns = 1000;
    const GateDecision first = gate.evaluate(frame);
    const FrameMetadata meta = metadata_for(frame, first);
    expect(first.action == GateAction::Present && !first.history_reset && first.epoch == 0, "first owned frame presents");
    expect(meta.frame_id == 4 && meta.crop_w == 3 && meta.crop_h == 4 && meta.fence == 1 && meta.monotonic_ns == 1000, "metadata follows the frame");
    frame.frame_id = 5;
    frame.monotonic_ns = 1800;
    expect(gate.evaluate(frame).action == GateAction::Present && gate.epoch() == 0, "next id presents");
    frame.frame_id = 5;
    frame.monotonic_ns = 1900;
    const GateDecision stale = gate.evaluate(frame);
    expect(stale.action == GateAction::Bypass && !stale.history_reset && gate.epoch() == 0, "stale id does not reset history");
    frame.frame_id = 9;
    frame.monotonic_ns = 2000;
    const GateDecision gap = gate.evaluate(frame);
    expect(gap.action == GateAction::Present && gap.history_reset && gap.epoch == 1, "id gap resets history and presents");
    expect(metadata_for(frame, gap).reset && metadata_for(frame, gap).epoch == 1, "reset is tagged on the new epoch");
    frame.frame_id = 10;
    frame.monotonic_ns = 1500;
    const GateDecision clock = gate.evaluate(frame);
    expect(clock.history_reset && clock.epoch == 2 && clock.action == GateAction::Present, "backwards timestamp resets history");
    frame.frame_id = 11;
    frame.monotonic_ns = 2100;
    frame.reset = true;
    const GateDecision cut = gate.evaluate(frame);
    expect(cut.history_reset && cut.epoch == 3, "explicit reset starts a new epoch");
    frame.reset = false;
    frame.frame_id = 12;
    frame.monotonic_ns = 2200;
    expect(gate.evaluate(frame).action == GateAction::Present && gate.epoch() == 3, "sequence continues after the reset");
}

OwnedFrame consented(uint64_t id, uint64_t time_ns) {
    OwnedFrame frame;
    frame.consent = true;
    frame.fence_signaled = true;
    frame.width = 8;
    frame.height = 8;
    frame.frame_id = id;
    frame.monotonic_ns = time_ns;
    return frame;
}

void test_present_loop() {
    PresentationLoop cold;
    const LoopEvent blocked = cold.submit(consented(0, 1000), Frame{0, 100, 0}, 0, true);
    expect(blocked.dropped && !blocked.presented && cold.pending() == 0 && cold.multiplier() == 1, "cold admit drops and lowers");
    PresentationLoop unsupported;
    unsupported.scheduler().observe(1, 1, 1);
    const LoopEvent bypass = unsupported.submit(consented(0, 1000), Frame{0, 100, 0}, 0, false);
    expect(bypass.bypassed && unsupported.pending() == 0 && unsupported.multiplier() == 1, "unsupported path bypasses");
    PresentationLoop hidden;
    warm(hidden.scheduler());
    OwnedFrame no_consent = consented(0, 1000);
    no_consent.consent = false;
    const LoopEvent refused = hidden.submit(no_consent, Frame{0, 100, 0}, 0, true);
    expect(refused.bypassed && hidden.pending() == 0 && hidden.multiplier() == 2, "gate bypass does not queue");

    PresentationLoop loop;
    warm(loop.scheduler());
    const LoopEvent late = loop.submit(consented(0, 1000), Frame{0, 4, 0}, 0, true);
    expect(late.dropped && loop.pending() == 0 && loop.multiplier() == 1, "tight deadline is not queued");
    const LoopEvent recovered = loop.submit(consented(1, 2000), Frame{1, 40, 0}, 0, true);
    expect(recovered.admitted && !recovered.presented && loop.pending() == 1, "later frame is admitted");
    const LoopEvent done = loop.finish(Frame{1, 40, 0}, 5);
    expect(done.presented && loop.pending() == 0 && loop.multiplier() == 1, "on-time finish drains the queue");

    PresentationLoop missed;
    warm(missed.scheduler());
    expect(missed.submit(consented(0, 1000), Frame{0, 40, 0}, 0, true).admitted, "admit before a miss");
    const LoopEvent overdue = missed.finish(Frame{0, 40, 0}, 41);
    expect(!overdue.presented && overdue.dropped && missed.pending() == 0 && missed.multiplier() == 1, "late finish removes the frame and lowers");
    expect(missed.submit(consented(1, 2000), Frame{1, 40, 0}, 0, true).pending == 1, "queue accepts the next frame");
    expect(missed.finish(Frame{1, 40, 0}, 1).pending == 0, "queue returns to empty");

    PresentationLoop stream;
    warm(stream.scheduler());
    const Frame first{0, 40, 0}, second{1, 40, 0};
    expect(stream.submit(consented(1, 1000), first, 0, true).bypassed, "mismatched frame id bypasses");
    expect(stream.submit(consented(0, 1000), Frame{0, 40, 1}, 0, true).bypassed, "wrong epoch bypasses");
    expect(stream.submit(consented(0, 1000), first, 0, true).admitted, "first id still valid");
    expect(stream.submit(consented(1, 2000), second, 0, true).admitted, "second admitted");
    const LoopEvent unordered = stream.finish(second, 41);
    expect(!unordered.presented && !unordered.dropped && unordered.pending == 2 && unordered.multiplier == 2,
           "out-of-order finish cannot retire or penalize the head");
    const Frame third{2, 40, 0};
    expect(stream.submit(consented(2, 3000), third, 0, true).dropped, "full queue drops");
    expect(stream.finish(first, 5).presented && stream.submit(consented(2, 3000), third, 5, true).admitted,
           "retry after full queue does not look stale");
    OwnedFrame resized = consented(3, 4000);
    resized.width = 16;
    const Frame next{3, 40, 1};
    expect(stream.submit(resized, next, 6, true).dropped && stream.pending() == 0 &&
           !std::isfinite(stream.scheduler().estimate()), "resize invalidates both old frames and path timings");
    warm(stream.scheduler());
    expect(stream.submit(resized, next, 7, true).admitted, "retry after resize calibration");
    expect(!stream.finish(second, 7).presented && stream.pending() == 1, "old epoch cannot present");
    OwnedFrame cut = resized;
    cut.reset = true;
    cut.frame_id = 4;
    cut.monotonic_ns = 5000;
    const Frame fresh{4, 40, 2};
    expect(stream.submit(cut, fresh, 7, true).admitted && stream.pending() == 1 &&
           !stream.finish(next, 7).presented, "a cut discards old work but keeps same-layout calibration");
    expect(stream.submit(consented(5, 6000), Frame{5, 40, 2}, 7, false).bypassed && stream.pending() == 0,
           "unsupported path cancels pending work");
    expect(!stream.finish(fresh, 8).presented && !std::isfinite(stream.scheduler().estimate()),
           "lost path invalidates completion and calibration");

    PresentationLoop native;
    const LoopEvent cold_drop = native.submit(consented(1, 1000), Frame{1, 100, 0}, 0, true);
    expect(disposition(cold_drop, std::isfinite(native.scheduler().estimate())) == ScheduleDisposition::Calibrating,
           "cold failure is calibration");
    native.remember_shown(consented(1, 1000));
    expect(native.submit(consented(1, 1500), Frame{1, 100, 0}, 0, true).bypassed, "shown native frame stays in history");
    warm(native.scheduler());
    const LoopEvent predicted = native.submit(consented(2, 2000), Frame{2, 0, 0}, 0, true);
    expect(disposition(predicted, std::isfinite(native.scheduler().estimate())) == ScheduleDisposition::Missed,
           "a finite estimate turns a rejected deadline into a miss");
    expect(native.pending() == 0, "a predicted miss is not queued");
}

void test_scene_and_profile() {
    const auto first = moving_scene_frame(0, 4, 3);
    const auto repeat = moving_scene_frame(0, 4, 3);
    const auto next = moving_scene_frame(1, 4, 3);
    expect(scene_frame_matches(first, 0, 4, 3) && first == repeat && first != next, "moving scene repeats");
    expect(first.size() == 12 && first[0] == 0xff000000u && first[1] == 0xff101418u &&
           next[1] == 0xff000001u && next[0] == 0xff101418u, "marker moves with the frame index");
    FrameOrder order;
    order.observe(0);
    order.observe(1);
    order.observe(2);
    expect(order.ok && order.accepted == 3, "chronological frames");
    order.observe(2);
    expect(!order.ok && order.accepted == 3, "a repeated index breaks order");
    double budget = 0;
    expect(refresh_budget_ms(60, budget) && budget > 16.6 && budget < 16.7, "60 Hz budget");
    expect(refresh_budget_ms(120, budget) && budget > 8.3 && budget < 8.4, "120 Hz budget");
    expect(!refresh_budget_ms(144, budget) && !refresh_budget_ms(0, budget), "other refresh rates are rejected");
    expect(allow_display_path(true, false, false, false, false, false, 60) == ProfileBlock::Peer, "peer stays blocked");
    expect(allow_display_path(false, true, false, false, false, false, 60) == ProfileBlock::Helper, "helper post stays blocked");
    expect(allow_display_path(false, false, true, false, false, false, 60) == ProfileBlock::Hdr, "hdr stays blocked");
    expect(allow_display_path(false, false, false, true, false, false, 60) == ProfileBlock::Vrr, "vrr stays blocked");
    expect(allow_display_path(false, false, false, false, true, false, 60) == ProfileBlock::Fullscreen, "fullscreen stays blocked");
    expect(allow_display_path(false, false, false, false, false, true, 60) == ProfileBlock::Monitor, "monitor loss stays blocked");
    expect(allow_display_path(false, false, false, false, false, false, 90) == ProfileBlock::Refresh, "unknown budget stays blocked");
    expect(allow_display_path(false, false, false, false, false, false, 60) == ProfileBlock::Allow, "60 Hz sdr budget is allowed");
    expect(allow_display_path(false, false, false, false, false, false, 120) == ProfileBlock::Allow, "120 Hz sdr budget is allowed");
    expect(std::string(profile_reason(ProfileBlock::Peer)) == "peer copy stays disabled", "peer reason");
    expect(std::string(profile_reason(ProfileBlock::Helper)) == "helper post needs a second physical gpu", "helper reason");

    FrameOrder recovered;
    int identity = 0;
    expect(accept_scene_frame(moving_scene_frame(0, 4, 3), 4, 3, recovered, identity), "recovered index 0");
    expect(accept_scene_frame(moving_scene_frame(1, 4, 3), 4, 3, recovered, identity), "recovered index 1");
    expect(accept_scene_frame(moving_scene_frame(2, 4, 3), 4, 3, recovered, identity), "recovered index 2");
    expect(identity == 3 && recovered.ok && recovered.accepted == 3, "identity follows the marker");
    expect(!accept_scene_frame(moving_scene_frame(2, 4, 3), 4, 3, recovered, identity) && identity == 3 && !recovered.ok,
           "a repeated frame fails chronological validation");
    FrameOrder swapped;
    int swapped_identity = 0;
    expect(!accept_scene_frame(moving_scene_frame(1, 4, 3), 4, 3, swapped, swapped_identity) && swapped_identity == 0,
           "a skipped index is not chronological");
    auto broken = moving_scene_frame(1, 4, 3);
    broken[0] = 0xff000001u;
    expect(scene_marker_index(broken, 4, 3) < 0, "two markers are rejected");
    auto misplaced = moving_scene_frame(0, 4, 3);
    misplaced[0] = 0xff101418u;
    misplaced[1] = 0xff000000u;
    expect(scene_marker_index(misplaced, 4, 3) < 0, "a marker in the wrong pixel is rejected");

    auto tagged = [](int index, uint32_t rgb) {
        std::vector<uint32_t> image(4, (static_cast<uint32_t>(index + 1) << 24) | rgb);
        return image;
    };
    const auto source = moving_scene_frame(1, 2, 2);
    auto fresh = tagged(1, 0x00111111u);
    expect(classify_processed_output(fresh, 1, -1, &source) == OutputFault::Ok, "processed tag identifies the frame");
    expect(classify_processed_output(fresh, 1, 1, &source) == OutputFault::Duplicate, "duplicate processed output");
    expect(classify_processed_output(tagged(0, 0x00111111u), 1, -1, &source) == OutputFault::Stale, "stale processed output");
    auto unchanged = source;
    for (auto& pixel : unchanged) pixel = (2u << 24) | (pixel & 0x00ffffffu);
    expect(classify_processed_output(unchanged, 1, -1, &source) == OutputFault::Stale, "unprocessed buffer is stale");
    fresh[1] = (3u << 24) | 0x00111111u;
    expect(classify_processed_output(fresh, 1, -1, &source) == OutputFault::Corrupt, "corrupted processed tag");
    expect(classify_processed_output(tagged(3, 0x00111111u), 1, -1, &source) == OutputFault::Reordered, "reordered processed output");

    std::vector<std::vector<uint32_t>> frozen(20, tagged(0, 0x00111111u));
    std::vector<std::vector<uint32_t>> moving;
    moving.reserve(20);
    for (int i = 0; i < 20; ++i) moving.push_back(tagged(i, 0x00100000u + static_cast<uint32_t>(i)));
    for (int hz : {60, 120}) {
        const ProcessedOrder stuck = simulate_processed_order(hz, frozen);
        const ProcessedOrder live = simulate_processed_order(hz, moving);
        expect(!stuck.order_ok && stuck.duplicates == 19 && stuck.hz == hz, "frozen processed output fails order");
        expect(live.order_ok && live.accepted == 20 && live.duplicates == 0 && live.hz == hz, "distinct processed output stays in order");
    }
    std::vector<uint32_t> flat(4, 0xff202020u);
    const auto sharpened = expected_sharpen_rgb(flat, 2, 2);
    expect(rgb_matches_reference(sharpened, flat), "a flat image is unchanged by sharpen");
    auto tagged_rgb = sharpened;
    for (auto& pixel : tagged_rgb) pixel |= 3u << 24;
    expect(rgb_matches_reference(tagged_rgb, sharpened), "the RGB check ignores the shader tag");
    tagged_rgb[0] ^= 0x1u;
    expect(!rgb_matches_reference(tagged_rgb, sharpened), "changed RGB fails independently of the tag");
    const auto rejected = accept_processed_present(false, true);
    const auto accepted = accept_processed_present(true, true);
    expect(!rejected.present_processed && !rejected.count_success && accepted.present_processed && accepted.count_success,
           "rejected RGB is native and is not a processed success");
}

void test_display_compat() {
    const uint16_t ramp[] = {1, 2, 4};
    const uint16_t reversed[] = {4, 2, 1};
    const uint16_t empty[] = {0, 0, 0};
    expect(depth_ramp_ok(ramp, 3) && !depth_ramp_ok(reversed, 3) && !depth_ramp_ok(empty, 3), "depth is nearer to farther");
    int16_t dx[4] = {kMotionHud, 16, 0, 0};
    int16_t dy[4] = {0, 0, 0, 0};
    expect(hud_edge_count(dx, 2, 2) == 1, "one HUD edge");
    int16_t solid[4] = {kMotionHud, kMotionHud, kMotionHud, kMotionHud};
    expect(hud_edge_count(solid, 2, 2) == 0, "solid HUD has no edge");
    CompatPlanes planes;
    planes.width = 2;
    planes.height = 2;
    planes.motion_dx = dx;
    planes.motion_dy = dy;
    const uint16_t depth[4] = {1, 2, 3, 4};
    planes.depth = depth;
    expect(check_planes(planes) == CompatFault::Ok, "sdr planes pass");
    uint16_t zeros[4] = {};
    planes.depth = zeros;
    expect(check_planes(planes) == CompatFault::Depth && !depth_ramp_ok(zeros, 4), "all-zero depth is rejected");
    planes.depth = depth;
    planes.color = ColorSpace::Hdr10;
    expect(check_planes(planes) == CompatFault::Color, "hdr color is refused");
    planes.color = ColorSpace::Srgb8;
    dy[0] = 1;
    expect(check_planes(planes) == CompatFault::Hud, "HUD sentinel requires zero dy");
    dy[0] = 0;
    dx[1] = 5000;
    expect(check_planes(planes) == CompatFault::Motion, "motion beyond 256 pixels is refused");
    dx[1] = 16;
    planes.overlay = true;
    planes.overlay_w = 3;
    planes.overlay_h = 1;
    expect(check_planes(planes) == CompatFault::Overlay, "overlay outside the frame is refused");
    planes.overlay = false;
    planes.want_screenshot = true;
    planes.shot_w = 1;
    planes.shot_h = 2;
    expect(check_planes(planes) == CompatFault::Screenshot, "screenshot size must match");
    planes.shot_w = 2;
    std::vector<uint32_t> shot;
    const auto image = moving_scene_frame(0, 2, 2);
    expect(check_planes(planes) == CompatFault::Ok && copy_screenshot(image, 2, 2, shot) && shot == image, "screenshot copies the frame");
    expect(!resume_after_monitor_loss() && history_reset_required(true, false) && history_reset_required(false, true) &&
           !history_reset_required(false, false), "monitor loss stays blocked and cuts reset history");
}

void test_workload_and_session() {
    ServiceQueue queue(Budget{100.0, 100000});
    queue.set_model_capacity(1000);
    expect(queue.push(Task{JobClass::Presentation, 50, 1, 1}) == AdmitCode::Ok, "present under pressure");
    expect(queue.push(Task{JobClass::Inference, 0.1, 800, 2}) == AdmitCode::Ok, "small inference");
    Task task;
    expect(queue.next(task) == AdmitCode::Ok && task.id == 1, "presentation still runs first");
    expect(queue.next(task) == AdmitCode::Ok && task.id == 2 && queue.resident_bytes() == 800, "model bytes accumulate");
    expect(queue.push(Task{JobClass::Inference, 0.1, 300, 3}) == AdmitCode::Ok, "queue the overflowing chunk");
    expect(queue.next(task) == AdmitCode::OverBudget && queue.resident_bytes() == 800, "capacity is separate from the time budget");
    queue.release_resident(800);
    queue.begin_frame({100, 100000});
    expect(queue.resident_bytes() == 0 && queue.next(task) == AdmitCode::Ok && task.id == 3, "released capacity accepts the chunk");
    expect(reject_comfy_workflow().error.find("not enabled") != std::string::npos, "workflow submit stays disabled");

    WorkerSession session(10);
    expect(session.discover() == SessionFault::Discovery && !session.discovery_enabled(), "discovery stays off");
    expect(session.accept(1, 0, 0) == SessionFault::Ok, "first nonce");
    expect(session.accept(1, 0, 1) == SessionFault::Replay, "replay is rejected");
    expect(session.accept(2, 0, 20) == SessionFault::Timeout, "gap past the timeout expires");
    expect(session.accept(2, 0, 5) == SessionFault::Ok, "a later nonce inside the timeout is accepted");
    session.set_inflight(2);
    session.disconnect();
    expect(session.epoch() == 1 && session.inflight() == 0, "disconnect drops in-flight work");
    expect(session.accept(3, 0, 6) == SessionFault::Expired, "old epoch cannot resume");
    expect(session.accept(2, 1, 6) == SessionFault::Replay, "disconnect does not reuse a nonce");
    expect(session.accept(4, 1, 6) == SessionFault::Ok, "new epoch continues with a fresh nonce");
    WorkerSession timed(10);
    expect(timed.accept(1, 0, 0) == SessionFault::Ok, "timeout baseline");
    expect(timed.accept(2, 0, 30) == SessionFault::Timeout, "gap is a timeout");
    timed.recover_timeout();
    expect(timed.accept(1, 0, 31) == SessionFault::Replay, "recovery does not revive a spent nonce");
    expect(timed.accept(2, 0, 31) == SessionFault::Ok && timed.inflight() == 0, "a later nonce proceeds after timeout recovery");
    timed.set_inflight(1);
    timed.drop_connection();
    expect(timed.inflight() == 0 && timed.accept(2, timed.epoch(), 32) == SessionFault::Replay, "a dropped socket does not spend a new nonce");
    expect(timed.accept(3, timed.epoch(), 32) == SessionFault::Ok, "the next nonce proceeds after the drop");
    expect(!offload_has_advantage(10, 10) && !offload_has_advantage(10, 10.4) && offload_has_advantage(10, 10.5),
           "offload needs a measured 5 percent advantage");
    expect(!offload_has_advantage(0, 10), "missing remote time stays local");
}

void test_transport_choice() {
    TransportOffer offer;
    offer.staged_integrity = true;
    expect(choose_transport(offer).path == TransportPath::Staged, "staged default");
    offer.peer_supported = true;
    offer.peer_distinct_devices = true;
    expect(choose_transport(offer).path == TransportPath::Staged, "peer without integrity stays staged");
    offer.peer_integrity = true;
    expect(choose_transport(offer).path == TransportPath::Staged, "advertised peer without activation stays staged");
    offer.peer_activated = true;
    offer.route_verified = true;
    offer.route = PhysicalRoute::Internal;
    offer.link_stable = true;
    offer.bar_fits = true;
    expect(choose_transport(offer).path == TransportPath::Peer, "peer after activation, integrity, and a verified route");
    expect(!decide_route(facts_from_offer(offer)).publish_peer_performance, "peer selection does not publish an unverified speed");
    offer.peer_distinct_devices = false;
    offer.shared_supported = true;
    offer.shared_integrity = true;
    expect(choose_transport(offer).path == TransportPath::SharedHost, "shared host when peer is the same device");
    TransportOffer none;
    expect(choose_transport(none).path == TransportPath::Unavailable, "fail closed");
    expect(command_exit_code(true) == 0 && command_exit_code(false) == 2, "a finished command exits 0 and no command exits 2");
    expect(opensli_backend_abi() == OPENSLI_BACKEND_ABI, "backend sdk abi is versioned");
    expect(std::string(opensli_evidence_name(OPENSLI_EVIDENCE_SIMULATED)) == "simulated" &&
               std::string(opensli_evidence_name(OPENSLI_EVIDENCE_DETECTED)) == "detected" &&
               std::string(opensli_evidence_name(OPENSLI_EVIDENCE_ACTIVATED)) == "activated" &&
               std::string(opensli_evidence_name(OPENSLI_EVIDENCE_VERIFIED)) == "verified" &&
               std::string(opensli_evidence_name(OPENSLI_EVIDENCE_HARDWARE_TESTED)) == "hardware-tested",
           "evidence names stay distinct");
    const ObservedValue raised = observe_value(true, 16, Evidence::HardwareTested, Evidence::Detected);
    const ObservedValue detected = observe_value(true, 16, Evidence::Detected, Evidence::Detected);
    expect(!raised.known && detected.known && detected.value == 16 && detected.evidence == Evidence::Detected,
           "a detected value cannot be reported as hardware-tested");
    InflightCopy present_copy;
    present_copy.begin();
    expect(!recover_disconnect(1, 1, present_copy) && present_copy.busy && !present_copy.failed,
           "an adapter that is still present does not recover");
    expect(recover_disconnect(1, 0, present_copy) && present_copy.failed && !present_copy.busy,
           "adapter loss fails the in-flight copy");
}

PeerCapability advertised_only(const void*) { return PeerCapability::Advertised; }
bool adapter_down(const void*) { return false; }

void test_link_regressions() {
    const BackendChoice stock = resolve_backend(nullptr);
    expect(stock.id == DriverBackend::StockNvidia && !stock.experimental && !stock.fell_back && !stock.driver_loaded,
           "the default backend is stock NVIDIA");
    const BackendAdapter builtin = stock_nvidia_adapter();
    const BackendView stock_view = observe_backend(builtin);
    expect(stock_view.capability == PeerCapability::Unknown && stock_view.activation == PeerActivation::NotAttempted &&
               stock_view.integrity == PeerIntegrity::NotChecked && !stock_view.route_verified && !stock_view.performance_verified,
           "stock discovery leaves every peer gate independent and unverified");
    TopologyObservation invented;
    invented.negotiated_gen = 5;
    invented.negotiated_width = 16;
    invented.capable_gen = 5;
    invented.capable_width = 16;
    expect(!interpret_link(invented).verified, "unverified PCIe numbers stay unknown");
    invented.verified = true;
    invented.capable_width = 8;
    expect(!interpret_link(invented).verified, "a wider negotiated link than the capability is rejected");
    invented.capable_width = 16;
    const PcieLink read = interpret_link(invented);
    expect(read.verified && read.negotiated_gen == 5 && read.negotiated_width == 16, "a physical PCIe reading can be recorded");
    BarObservation bar_obs;
    bar_obs.aperture_bytes = 256ull << 20;
    expect(!interpret_bar(bar_obs).verified && !interpret_bar(bar_obs).resize_attempted, "BAR1 is not resized or assumed");
    bar_obs.verified = true;
    bar_obs.resizable_bar = true;
    const Bar1Info bar = interpret_bar(bar_obs);
    expect(bar.verified && bar.aperture_bytes == (256ull << 20) && !bar.resize_attempted, "a physical BAR1 reading does not resize it");

    BackendAdapter hidden;
    hidden.id = DriverBackend::ExperimentalNvdriver;
    hidden.name = "nvdriver";
    hidden.experimental = true;
    hidden.opt_in = false;
    hidden.fns.capability = advertised_only;
    const BackendChoice refused = resolve_backend(&hidden);
    expect(refused.id == DriverBackend::StockNvidia && refused.fell_back && !refused.driver_loaded,
           "an experimental backend without opt-in stays on stock");

    BackendAdapter nvdriver;
    nvdriver.id = DriverBackend::ExperimentalNvdriver;
    nvdriver.name = "nvdriver";
    nvdriver.experimental = true;
    nvdriver.opt_in = true;
    nvdriver.fns.capability = advertised_only;
    nvdriver.fns.available = stock_available;
    const BackendChoice opted = resolve_backend(&nvdriver);
    expect(opted.id == DriverBackend::ExperimentalNvdriver && opted.experimental && !opted.fell_back && !opted.driver_loaded,
           "an opted-in nvdriver adapter can become the active backend");
    const BackendView advertised = observe_backend(nvdriver);
    expect(advertised.capability == PeerCapability::Advertised && advertised.activation == PeerActivation::NotAttempted &&
               advertised.integrity == PeerIntegrity::NotChecked && !advertised.route_verified && !advertised.performance_verified,
           "advertised peer support does not fill the other gates");
    RouteFacts from_adapter;
    from_adapter.staged_integrity = true;
    from_adapter.distinct_devices = true;
    from_adapter.link = LinkHealth::Stable;
    apply_backend_view(from_adapter, advertised);
    expect(decide_route(from_adapter).path == TransportPath::Staged &&
               decide_route(from_adapter).why == FallbackReason::FalseAdvertisement,
           "an opted-in backend still falls back when only support is advertised");

    BackendAdapter external;
    external.id = DriverBackend::External;
    external.name = "external";
    external.experimental = true;
    external.opt_in = true;
    external.fns.available = stock_available;
    expect(resolve_backend(&external).id == DriverBackend::External, "another opted-in driver adapter is selectable");

    nvdriver.fns.available = adapter_down;
    const BackendChoice down = resolve_backend(&nvdriver);
    expect(down.id == DriverBackend::StockNvidia && down.fell_back, "an unavailable experimental backend falls back to stock");

    RouteFacts facts;
    facts.staged_integrity = true;
    facts.distinct_devices = true;
    facts.capability = PeerCapability::Advertised;
    facts.activation = PeerActivation::Failed;
    facts.link = LinkHealth::Stable;
    RouteDecision false_peer = decide_route(facts);
    expect(false_peer.path == TransportPath::Staged && false_peer.why == FallbackReason::FalseAdvertisement,
           "a peer advertisement that does not activate stays staged");

    facts.capability = PeerCapability::Absent;
    facts.activation = PeerActivation::Failed;
    expect(decide_route(facts).path == TransportPath::Staged && decide_route(facts).why == FallbackReason::ActivationFailed,
           "failed activation falls back to staging");

    facts.capability = PeerCapability::Advertised;
    facts.activation = PeerActivation::Activated;
    facts.integrity = PeerIntegrity::Failed;
    facts.route_verified = true;
    facts.route = PhysicalRoute::Internal;
    facts.bar_verified = true;
    facts.bar_aperture = 32ull << 30;
    facts.transfer_bytes = 4096;
    expect(decide_route(facts).why == FallbackReason::IntegrityFailed && decide_route(facts).path == TransportPath::Staged,
           "failed integrity falls back to staging");
    const LadderResult corrupt = evaluate_transfer(4096, true, true, true, false, false);
    expect(corrupt.kind == CopyClass::Corrupt && !corrupt.time_published && !corrupt.hardware_verified,
           "a corrupted transfer publishes no time");

    facts.integrity = PeerIntegrity::Passed;
    facts.silent_host_staged = true;
    expect(decide_route(facts).why == FallbackReason::SilentStaging && decide_route(facts).path == TransportPath::Staged,
           "a peer claim that staged through the host is not peer");
    const LadderResult silent = evaluate_transfer(256ull << 20, false, true, false, true, true);
    expect(silent.kind == CopyClass::SilentHostStaged && !silent.hardware_verified, "silent staging is labeled");

    facts.silent_host_staged = false;
    facts.link = LinkHealth::Degraded;
    facts.route = PhysicalRoute::Usb4;
    expect(decide_route(facts).why == FallbackReason::LinkDegraded && decide_route(facts).path == TransportPath::Staged,
           "a degraded USB4 link uses host staging");
    LinkWatch watch;
    watch.observe(4, 4, true, false);
    expect(watch.health() == LinkHealth::Stable, "first link sample is the baseline");
    watch.observe(3, 2, true, false);
    expect(watch.health() == LinkHealth::Degraded, "a narrower or slower link is degradation");
    watch.observe(3, 2, false, true);
    expect(watch.health() == LinkHealth::Disconnected, "surprise removal disconnects the adapter");
    InflightCopy copy;
    copy.begin();
    copy.on_adapter_loss();
    expect(copy.failed && !copy.busy, "an in-flight copy fails on disconnect");
    LinkBaseline saved;
    saved.valid = true;
    saved.gen = 5;
    saved.width = 16;
    saved.identity = "0000:01:00.0_abc";
    expect(store_link_baseline("link-baseline-cpu.txt", saved), "baseline stores");
    LinkBaseline loaded;
    expect(load_link_baseline("link-baseline-cpu.txt", loaded) && loaded.identity == saved.identity && loaded.width == 16, "baseline reloads");
    std::remove("link-baseline-cpu.txt");
    LinkWatch persisted;
    persisted.restore(loaded.gen, loaded.width, loaded.identity);
    persisted.observe(5, 2, true, false, loaded.identity);
    expect(persisted.health() == LinkHealth::Degraded, "a later narrower sample of the same adapter is degradation");
    persisted.observe(5, 16, true, false, "0000:02:00.0_def");
    expect(persisted.replaced() && persisted.health() == LinkHealth::Stable, "a different adapter replaces the baseline");
    InflightCopy replaced;
    replaced.begin();
    expect(recover_replacement(saved.identity, "0000:02:00.0_def", 1, 1, replaced) && replaced.failed,
           "replacement fails an in-flight copy without a device-count change");
    InflightCopy same_adapter;
    same_adapter.begin();
    expect(!recover_replacement(saved.identity, saved.identity, 1, 1, same_adapter) && same_adapter.busy && !same_adapter.failed,
           "the same identity is not a replacement");
    facts.link = LinkHealth::Disconnected;
    expect(decide_route(facts).path == TransportPath::Unavailable && decide_route(facts).why == FallbackReason::AdapterDisconnected,
           "a disconnected adapter does not invent a staged success");

    facts.link = LinkHealth::Stable;
    facts.route = PhysicalRoute::Internal;
    facts.transfer_bytes = 1ull << 30;
    facts.bar_aperture = 256ull << 20;
    expect(decide_route(facts).why == FallbackReason::BarTooSmall, "a copy larger than BAR1 is not peer");
    facts.transfer_bytes = 4096;
    facts.bar_aperture = 32ull << 30;
    facts.route_verified = false;
    expect(decide_route(facts).why == FallbackReason::RouteUnverified, "peer without a verified route stays unselected");
    facts.route_verified = true;
    facts.performance_verified = false;
    RouteDecision ready = decide_route(facts);
    expect(ready.path == TransportPath::Peer && !ready.publish_peer_performance, "qualified peer without a measurement publishes no speed");

    LadderPoint ladder[18];
    expect(fill_transfer_ladder(ladder, 18) == 18, "the ladder has both directions");
    expect(ladder[0].bytes == 4096 && ladder[0].a_to_b && !ladder[1].a_to_b && ladder[17].bytes == (256ull << 20) && !ladder[17].a_to_b,
           "the ladder runs from 4 KiB to 256 MiB in both directions");
    const LadderResult staged = evaluate_transfer(ladder[0].bytes, true, false, false, true, true);
    expect(staged.kind == CopyClass::HostStaged && staged.time_published && !staged.hardware_verified,
           "a software ladder result is not a hardware measurement");
}

void test_identity_and_percentiles() {
    std::vector<double> values;
    for (int i = 1; i <= 100; ++i) values.push_back(i);
    expect(std::fabs(percentile(values, 0.50) - 50.5) < 1e-9, "p50 of 1..100");
    expect(std::fabs(percentile(values, 0.95) - 95.05) < 1e-9, "p95 of 1..100");
    expect(std::fabs(percentile(values, 0.99) - 99.01) < 1e-9, "p99 of 1..100");
    expect(std::fabs(interval_overlap_percent(0, 10, 5, 15) - 50.0) < 1e-9, "partial intervals overlap");
    expect(interval_overlap_percent(0, 5, 5, 10) == 0, "serial intervals do not overlap");
    expect(capture_worker_exception([] { throw std::runtime_error("copy failed"); }) == "copy failed",
           "a worker exception is reported");
    ListedAdapter amd{0, 0x1002, "0000:03:00.0", "amd-uuid", "AMD"};
    ListedAdapter intel{0, 0x8086, "0000:00:02.0", "intel-uuid", "Intel"};
    ListedAdapter nvidia{0, 0x10DE, "0000:01:00.0", "ABCDEFAB-CDEF-ABCD-EFAB-CDEFABCDEFAB", "NVIDIA"};
    auto order = [](std::vector<ListedAdapter> rows) {
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) rows[static_cast<size_t>(i)].index = i;
        return rows;
    };
    const auto amd_first = order({amd, intel, nvidia});
    const auto intel_first = order({intel, nvidia, amd});
    const auto nvidia_first = order({nvidia, amd, intel});
    const auto swapped = order({nvidia, intel, amd});
    auto check = [&](const std::vector<ListedAdapter>& rows, const char* label) {
        const int at = find_adapter(rows, "0000:1:00.0", "abcdefabcdefabcdefabcdefabcdefab");
        const ListedAdapter* found = at < 0 ? nullptr : adapter_at(rows, at);
        expect(found && found->vendor == 0x10DE && found->pci == "0000:01:00.0" &&
                   found->uuid == "ABCDEFAB-CDEF-ABCD-EFAB-CDEFABCDEFAB" && found->index == at,
               label);
    };
    check(amd_first, "AMD-first keeps the NVIDIA identity");
    check(intel_first, "Intel-first keeps the NVIDIA identity");
    check(nvidia_first, "NVIDIA-first keeps the NVIDIA identity");
    check(swapped, "a reordered list keeps the NVIDIA identity");
    expect(adapter_at(amd_first, 0)->vendor == 0x1002, "AMD-first index follows that list");
    expect(adapter_at(intel_first, 0)->vendor == 0x8086, "Intel-first index follows that list");
    expect(adapter_at(nvidia_first, 0)->vendor == 0x10DE, "NVIDIA-first index follows that list");
    expect(adapter_at(amd_first, 2)->vendor == 0x10DE && adapter_at(nvidia_first, 2)->vendor == 0x8086,
           "the same index is a different adapter after a reorder");
    expect(find_adapter(amd_first, "0000:01:00.0", "00000000000000000000000000000001") < 0, "a UUID mismatch is not a match");
    expect(find_adapter(amd_first, "0000:01:00.0", "00000000000000000000000000000000") < 0, "a zero UUID does not match");
    expect(adapter_at(amd_first, 9) == nullptr, "an index outside the list is absent");

    CommissionAdapter only{"NVIDIA GeForce RTX 5090", "0000:01:00.0", "00000000000000000000000000005090", 0x10DE};
    const CommissionDecision absent = commission_pair({only});
    expect(absent.pending && !absent.ready && !absent.rejected && absent.reason.find("not connected") != std::string::npos,
           "one adapter stays pending");
    CommissionAdapter same_pci{"NVIDIA GeForce RTX 5080", "0000:01:00.0", "00000000000000000000000000005080", 0x10DE};
    const CommissionDecision collided = commission_pair({only, same_pci});
    expect(!collided.pending && !collided.ready && !collided.distinct && collided.rejected, "the same PCI is not a second adapter");
    CommissionAdapter secondary{"NVIDIA GeForce RTX 5080", "0000:65:00.0", "00000000000000000000000000005080", 0x10DE};
    const CommissionDecision ready = commission_pair({only, secondary});
    expect(ready.ready && ready.distinct && !ready.pending && ready.reason.find("unverified") != std::string::npos,
           "distinct 5090 and 5080 records can be measured");
    const CommissionDecision reordered = commission_pair({secondary, only});
    expect(reordered.ready && reordered.distinct && !reordered.pending, "adapter order does not change the pair");
    CommissionAdapter other{"NVIDIA GeForce RTX 5070", "0000:02:00.0", "00000000000000000000000000005070", 0x10DE};
    const CommissionDecision wrong_pair = commission_pair({only, other});
    expect(wrong_pair.pending && !wrong_pair.ready && wrong_pair.reason.find("not both present") != std::string::npos,
           "a different product pair stays pending");
    CommissionAdapter bad_pci{"NVIDIA GeForce RTX 5080", "0000:00:20.0", "00000000000000000000000000005080", 0x10DE};
    const CommissionDecision unknown_pci = commission_pair({only, bad_pci});
    expect(unknown_pci.rejected && !unknown_pci.ready && !unknown_pci.pending, "an invalid PCI address is rejected");
    CommissionAdapter zero_uuid{"NVIDIA GeForce RTX 5080", "0000:03:00.0", "00000000000000000000000000000000", 0x10DE};
    const CommissionDecision zero = commission_pair({only, zero_uuid});
    expect(zero.rejected && !zero.ready && !zero.pending, "a zero UUID is rejected");
    std::vector<uint32_t> gradient(32 * 32);
    for (uint32_t y = 0; y < 32; ++y) {
        for (uint32_t x = 0; x < 32; ++x)
            gradient[y * 32 + x] = x | (y << 8) | (((x + y) & 255u) << 16) | 0xff000000u;
    }
    const std::vector<BandwidthRow> packed = compare_bandwidth(gradient, 32, 32);
    expect(packed.size() == 5 && packed[0].name == "rgba8" && packed[0].exact && packed[0].packed_bytes == 32ull * 32 * 4, "RGBA8 keeps its bytes");
    expect(packed[1].name == "rgb10a2" && packed[1].packed_bytes == packed[0].packed_bytes && packed[1].exact, "RGB10A2 stays four bytes");
    expect(packed[2].name == "nv12" && packed[2].packed_bytes * 8 == packed[0].source_bytes * 3 && packed[2].mse > 0 && packed[2].psnr_db > 0,
           "NV12 moves fewer bytes");
    auto solid = [](uint32_t pixel) { return std::vector<uint32_t>(16, pixel); };
    const Nv12Image black = convert_nv12(solid(0xff000000u), 4, 4);
    const Nv12Image white = convert_nv12(solid(0xffffffffu), 4, 4);
    const Nv12Image gray = convert_nv12(solid(0xff808080u), 4, 4);
    const Nv12Image red = convert_nv12(solid(0xff0000ffu), 4, 4);
    const Nv12Image green = convert_nv12(solid(0xff00ff00u), 4, 4);
    const Nv12Image blue = convert_nv12(solid(0xffff0000u), 4, 4);
    expect(black.mse == 0 && white.mse == 0 && gray.mse == 0 && black.psnr_db > 80 && white.conversion_ms >= 0 && gray.conversion_ms >= 0,
           "BT.601 full range keeps black, white, and gray");
    expect(red.mse < 2 && green.mse < 2 && blue.mse < 2 && red.psnr_db > 40 && green.psnr_db > 40 && blue.psnr_db > 40 &&
               red.packed_bytes * 8 == 16ull * 4 * 3,
           "BT.601 primaries reconstruct with the same matrix");
    expect(packed[2].conversion_ms >= 0 && std::isfinite(packed[2].psnr_db), "NV12 reports conversion latency and PSNR");
    expect(packed[3].name == "half-rgba8" && packed[3].packed_bytes * 4 == packed[0].source_bytes && packed[3].mse > 0, "half resolution moves a quarter");
    expect(packed[4].name == "dirty-rgba8" && packed[4].exact && packed[4].packed_bytes < packed[0].source_bytes, "a dirty rectangle is exact");
    const CompactBenchmark compact = simulate_compact(4, 4096, 0.5, 2, true, false);
    expect(compact.completed == 2 && compact.cancelled == 2 && compact.secondary_presents == 2 && compact.completed_bytes == 8192 &&
               compact.service_ms == 1.0 && compact.secondary_simulated && !compact.hardware_present,
           "compact secondary presentation stays simulated");
    const CompactBenchmark attached = simulate_compact(1, 128, 0.25, 1, true, true);
    expect(attached.secondary_simulated && !attached.hardware_present && attached.secondary_presents == 1,
           "an attached record is still not a measured present");
    std::vector<uint32_t> base(64 * 64, 0xff101010u);
    std::vector<uint32_t> changed = base;
    for (uint32_t y = 0; y < 8; ++y) {
        for (uint32_t x = 0; x < 16; ++x) changed[y * 64 + x] = 0xfff0f0f0u;
    }
    const std::vector<DirtyMetrics> tiles = benchmark_dirty_tiles(base, changed, 64, 64);
    expect(tiles.size() == 4 && tiles[0].tile == 8 && tiles[1].tile == 16 && tiles[2].tile == 32 && tiles[3].tile == 64, "four tile sizes are benchmarked");
    expect(tiles[0].valid && !tiles[0].full_frame && tiles[0].rects == 1 && tiles[0].regions[0].width == 16 && tiles[0].regions[0].height == 8 &&
               tiles[0].packed_bytes < tiles[0].full_bytes && tiles[0].detect_ms >= 0 && tiles[0].pack_ms >= 0 && tiles[0].transfer_ms >= 0 &&
               tiles[0].reconstruct_ms >= 0 && tiles[0].validate_ms >= 0,
           "adjacent 8x8 tiles merge and stay cheaper than a full frame");
    expect(tiles[1].valid && tiles[1].rects == 1 && tiles[1].regions[0].width == 16 && tiles[1].regions[0].height == 16, "a 16x16 tile covers the change");
    expect(tiles[3].valid && tiles[3].full_frame && tiles[3].packed_bytes == tiles[3].full_bytes, "a full-tile change falls back to the whole frame");
    DirtyTransport history(8);
    expect(history.publish(base, 64, 64).full_frame, "the first frame has no destination history");
    const DirtyMetrics partial = history.publish(changed, 64, 64);
    expect(partial.valid && history.destination() == changed, "destination history keeps the reconstructed frame");
    std::vector<uint32_t> corner = changed;
    corner[63 * 64 + 63] = 0xff0000ffu;
    const DirtyMetrics second = history.publish(corner, 64, 64);
    expect(second.valid && second.rects == 1 && !second.full_frame && history.destination() == corner, "later tiles stay on the same history");
    history.note_dropped();
    const DirtyMetrics dropped = history.publish(corner, 64, 64);
    expect(dropped.full_frame && dropped.fallback.find("dropped") != std::string::npos, "a dropped frame invalidates history");
    DirtyTransport sized(8);
    sized.publish(base, 64, 64);
    const DirtyMetrics resized = sized.publish(std::vector<uint32_t>(32 * 32, 1u), 32, 32);
    expect(resized.full_frame && resized.fallback.find("resize") != std::string::npos, "a resize invalidates history");
    DirtyTransport cut(8);
    cut.publish(base, 64, 64);
    cut.note_cut();
    const DirtyMetrics cut_frame = cut.publish(changed, 64, 64);
    expect(cut_frame.full_frame && cut_frame.fallback.find("camera") != std::string::npos, "a camera cut sends the whole frame");
    CommissionAdapter dashed{"NVIDIA GeForce RTX 5080", "0000:65:00.0", "00000000-0000-0000-0000-000000005080", 0x10DE};
    const CommissionDecision dashed_pair = commission_pair({only, dashed});
    expect(dashed_pair.ready && dashed_pair.distinct, "UUID punctuation does not change the pair");
    CommissionAdapter same_form{"NVIDIA GeForce RTX 5080", "0000:1:00.0", "00000000-0000-0000-0000-000000005090", 0x10DE};
    const CommissionDecision same_form_pair = commission_pair({only, same_form});
    expect(same_form_pair.rejected && !same_form_pair.ready, "normalized PCI and UUID still reject one adapter");
    const CommissionSuite planned = commission_physical({only, secondary});
    expect(planned.pair.ready && !planned.physical_ready && planned.checks.size() >= 6, "records alone do not commission the dock");
    bool peer_closed = false;
    bool dock_closed = false;
    for (const auto& gate : planned.checks) {
        if (gate.name == "peer") peer_closed = gate.closed && !gate.hardware;
        if (gate.name == "ag03") dock_closed = gate.closed && gate.detail.find("not detected") != std::string::npos;
    }
    expect(peer_closed && dock_closed, "peer DMA and the AOOSTAR AG03 stay closed");
    CommissionEvidence evidence;
    evidence.dock_present = true;
    evidence.gpu_on_dock = true;
    evidence.route_verified = true;
    evidence.distinct_devices_measured = true;
    expect(commission_physical({only, secondary}, evidence).physical_ready, "every required flag opens the physical suite");
    evidence.gpu_on_dock = false;
    expect(!commission_physical({only, secondary}, evidence).physical_ready, "a dock without the GPU stays closed");
    expect(!commission_physical({only}).physical_ready && commission_physical({only}).pair.pending, "one live adapter stays pending");
    MeasuredPair invented;
    invented.attempted = true;
    invented.integrity = true;
    invented.hardware_tested = true;
    invented.same_adapter = false;
    invented.source_index = 0;
    invented.destination_index = 1;
    invented.source_pci = "0000:01:00.0";
    invented.destination_pci = "0000:65:00.0";
    invented.median_ms = 1;
    const CommissionMode one = commission_measured({only}, invented);
    expect(one.single_gpu && !one.dual_verified && !one.measurement_ran, "one adapter does not become a dual result");
    const CommissionMode waiting = commission_measured({only, secondary});
    expect(!waiting.single_gpu && !waiting.dual_verified && !waiting.measurement_ran, "two records without a copy stay unverified");
    MeasuredPair staged = invented;
    staged.source_pci = secondary.pci;
    staged.destination_pci = only.pci;
    const CommissionMode verified = commission_measured({secondary, only}, staged);
    expect(verified.dual_verified && verified.measurement_ran && !verified.link.peer && verified.detail.find("Peer DMA stays closed") != std::string::npos,
           "a measured staged copy can verify two adapters");
    staged.same_adapter = true;
    expect(!commission_measured({only, secondary}, staged).dual_verified, "a same-adapter copy is not a dual result");
    staged.same_adapter = false;
    staged.peer = true;
    expect(!commission_measured({only, secondary}, staged).dual_verified, "peer DMA is not accepted from this mode");
    int measured_pairs = 0;
    int measured_source = -1;
    int measured_destination = -1;
    const int reversed_calls = measure_if_distinct({secondary, only}, [&](const DualMeasureGate& gate) {
        ++measured_pairs;
        measured_source = gate.source;
        measured_destination = gate.destination;
    });
    expect(reversed_calls == 1 && measured_pairs == 1 && measured_source == 1 && measured_destination == 0,
           "reversed enumeration still measures two distinct adapters");
    CommissionAdapter broken_pci{"NVIDIA GeForce RTX 5080", "0000:00:20.0", "00000000000000000000000000005080", 0x10DE};
    CommissionAdapter zero_id{"NVIDIA GeForce RTX 5080", "0000:65:00.0", "00000000-0000-0000-0000-000000000000", 0x10DE};
    CommissionAdapter junk{"NVIDIA GeForce RTX 5080", "not-a-pci", "not-a-uuid", 0x10DE};
    expect(measure_if_distinct({only, broken_pci}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({only, zero_id}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({only, junk}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measured_pairs == 1,
           "a malformed PCI address or UUID does not measure");
    CommissionAdapter copied_uuid{"NVIDIA GeForce RTX 5080", "0000:65:00.0", "00000000-0000-0000-0000-000000005090", 0x10DE};
    CommissionAdapter copied_pci{"NVIDIA GeForce RTX 5080", "0000:1:00.0", "00000000000000000000000000005080", 0x10DE};
    expect(measure_if_distinct({only, copied_uuid}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({only, copied_pci}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measured_pairs == 1,
           "a duplicate PCI address or UUID produces no measurement");
    CommissionAdapter respelled_uuid{"NVIDIA GeForce RTX 5080", "0000:65:00.0", "00000000-0000-0000-0000-000000005090", 0x10DE};
    CommissionAdapter duplicate_primary{"NVIDIA GeForce RTX 5090", "0000:02:00.0", "00000000000000000000000000005091", 0x10DE};
    CommissionAdapter duplicate_secondary{"NVIDIA GeForce RTX 5080", "0000:66:00.0", "00000000000000000000000000005081", 0x10DE};
    CommissionAdapter duplicate_same_uuid{"NVIDIA GeForce RTX 5090", "0000:02:00.0", "00000000-0000-0000-0000-000000005090", 0x10DE};
    expect(measure_if_distinct({only, respelled_uuid}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({only, secondary, duplicate_primary}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({only, secondary, duplicate_secondary}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({secondary, only, duplicate_same_uuid}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measure_if_distinct({secondary, duplicate_primary, only}, [&](const DualMeasureGate&) { ++measured_pairs; }) == 0 &&
               measured_pairs == 1,
           "a respelled or ambiguous duplicate identity produces no measurement in either enumeration");
    int forward_calls = 0;
    int forward_source = -1;
    int forward_destination = -1;
    const int forward_measured = measure_if_distinct({only, secondary}, [&](const DualMeasureGate& gate) {
        ++forward_calls;
        forward_source = gate.source;
        forward_destination = gate.destination;
    });
    expect(forward_measured == 1 && forward_calls == 1 && forward_source == 0 && forward_destination == 1,
           "forward enumeration maps gate indices to the input vector");
}

int main() {
    try {
        test_policy_matches_python();
        test_rank_and_paths();
        test_pool_and_metadata();
        test_images();
        test_service_and_passes();
        test_orchestration();
        test_protocol();
        test_sdk();
#ifdef _WIN32
        test_http();
        test_process_bridge();
#endif
        test_frame_gate();
        test_present_loop();
        test_scene_and_profile();
        test_display_compat();
        test_workload_and_session();
        test_copy_window();
        test_transport_probe();
        test_transport_choice();
        test_link_regressions();
        test_identity_and_percentiles();
    } catch (const std::exception& ex) {
        std::cerr << "EXCEPTION " << ex.what() << "\n";
        return 1;
    }
    if (failures) {
        std::cerr << failures << " assertion(s) failed\n";
        return 1;
    }
    std::cout << "PASS runtime tests\n";
    return 0;
}
