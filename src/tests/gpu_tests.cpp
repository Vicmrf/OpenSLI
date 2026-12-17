#include "../dx12/probe.hpp"
#include "../transport/probe.hpp"
#include "../transport/stock_nvidia.hpp"
#include "../vk/paths.hpp"
#include "../vk/present.hpp"
#include <atomic>
#include <iostream>
#include <vector>

int main() {
    int failures = 0;
    const opensli::TransportReport transport = opensli::measure_transports();
    std::cout << opensli::format_transport_report(transport);
    int staged = 0;
    int shared = 0;
    bool shared_blocked = false;
    bool closed = transport.error.empty();
    auto timed_copy = [](const opensli::PathMeasurement& path) {
        return path.integrity && path.has_time && path.samples == 7 && path.peak_in_flight == 2 && path.pattern == opensli::kTransportPattern &&
               (path.bytes == 65536 || path.bytes == 230400) &&
               (path.direction == "secondary-to-primary" || path.direction == "primary-to-secondary");
    };
    for (const auto& path : transport.paths) {
        if (path.has_time && !path.integrity) closed = false;
        if (path.name == "peer" && (path.has_time || path.supported)) closed = false;
        if (path.name == "staged") {
            if (!timed_copy(path)) closed = false;
            ++staged;
        }
        if (path.name == "shared-host") {
            if (!path.supported) {
                shared_blocked = true;
                if (path.has_time) closed = false;
            } else if (!timed_copy(path)) {
                closed = false;
            } else {
                ++shared;
            }
        }
    }
    if (staged != 4 || (!shared_blocked && shared != 4) || (shared_blocked && shared != 0)) closed = false;
    if (!closed) {
        std::cerr << "transport report failed closed-path checks\n";
        ++failures;
    }
    const opensli::Dx12Probe dx12 = opensli::probe_d3d12();
    std::cout << "d3d12 name " << dx12.name
              << " hardware " << (dx12.hardware ? "yes" : "no")
              << " copy " << (dx12.copy_ok ? "pass" : "fail");
    if (!dx12.error.empty()) std::cout << " error " << dx12.error;
    std::cout << "\n";
    if (!dx12.copy_ok) ++failures;
    try {
        const std::vector<uint32_t> pixels = opensli::render_primary_frame(320, 180);
        bool varied = false;
        for (size_t i = 1; i < pixels.size(); ++i) varied = varied || pixels[i] != pixels[0];
        if (!varied || (pixels[0] >> 24) != 255) {
            std::cerr << "orbit frame was empty\n";
            ++failures;
        }
        opensli::FrameGate gate;
        opensli::OwnedFrame denied;
        denied.width = 320;
        denied.height = 180;
        denied.frame_id = 1;
        denied.monotonic_ns = 1000;
        denied.fence_signaled = true;
        const opensli::OwnedPresentResult skipped = opensli::present_owned(gate, pixels, denied, 1);
        std::cout << "owned bypass " << skipped.reason << "\n";
        if (!skipped.bypassed || skipped.present.presented || skipped.completion_fence_waited) ++failures;
        opensli::OwnedFrame accepted = denied;
        accepted.consent = true;
        opensli::OwnedFrame probe = accepted;
        probe.frame_id = 0;
        probe.monotonic_ns = 500;
        const auto present = opensli::present_owned(gate, pixels, probe, 3).present;
        std::cout << "present frames " << present.frames
                  << " median_ms " << present.median_ms
                  << " mode " << present.mode
                  << " color " << present.color
                  << " owner " << present.owner
                  << " detail " << present.detail << "\n";
        if (!present.presented || present.frames != 3) ++failures;
        opensli::OwnedFrame hdr = accepted;
        hdr.hdr_surface = true;
        hdr.color = opensli::ColorSpace::Hdr10;
        if (!opensli::present_owned(gate, pixels, hdr, 1).bypassed ||
            !opensli::present_owned(gate, {}, accepted, 1).bypassed) ++failures;
        const opensli::OwnedPresentResult owned = opensli::present_owned(gate, pixels, accepted, 1);
        std::cout << "owned frames " << owned.present.frames
                  << " median_ms " << owned.present.median_ms
                  << " fence " << (owned.completion_fence_waited ? "waited" : "open")
                  << " epoch " << owned.epoch
                  << " detail " << owned.present.detail << "\n";
        if (!owned.present.presented || owned.present.frames != 1 || !owned.completion_fence_waited || owned.bypassed ||
            owned.metadata.frame_id != 1 || owned.metadata.fence != 1) ++failures;
        const auto duplicate = opensli::present_owned(gate, pixels, accepted, 1);
        if (!duplicate.bypassed || duplicate.present.presented || duplicate.completion_fence_waited) ++failures;
        accepted.frame_id = 2;
        accepted.monotonic_ns = 2000;
        accepted.crop_x = 32;
        accepted.crop_y = 18;
        accepted.crop_w = 256;
        accepted.crop_h = 144;
        const auto cropped = opensli::present_owned(gate, pixels, accepted, 1);
        if (!cropped.present.presented || !cropped.history_reset || cropped.epoch != 1) ++failures;
        const opensli::MatchedPresent matched = opensli::measure_matched_present(pixels, 320, 180, 30);
        std::cout << opensli::format_matched_present(matched);
        if (matched.helper_post || matched.adapters < 1 || matched.native_present.frames != 30 ||
            matched.primary_post.frames != 30 || matched.primary_present.frames != 30 ||
            matched.native_present.median_ms <= 0 || matched.primary_post.median_ms <= 0 ||
            matched.primary_present.median_ms <= 0 || matched.native_total.frames != 30 ||
            matched.primary_total.frames != 30 || matched.native_total.median_ms < matched.native_present.median_ms ||
            matched.primary_total.median_ms < matched.primary_post.median_ms ||
            matched.primary_total.median_ms < matched.primary_present.median_ms ||
            matched.processed_on_time + matched.processed_late + matched.predicted_fallback + matched.fallback_after_post != 30 ||
            matched.native_late > matched.predicted_fallback + matched.fallback_after_post) {
            ++failures;
        }
        const opensli::PaceReport pace = opensli::demonstrate_live_schedule(pixels, &matched.primary_frame);
        std::cout << opensli::format_pace(pace);
        if (pace.bypassed != 4 || pace.calibrating != 21 || pace.missed != 1 || pace.queued != 1 ||
            pace.completed != 1 || pace.native_fallback != 22 || pace.processed_presents != 1 ||
            pace.swapchains != 2 || pace.late_after_submit != 0 || pace.presented != pace.native_fallback + pace.queued) {
            ++failures;
        }
        auto check_moving = [&](int hz, double low, double high) {
            const opensli::MovingScene scene = opensli::present_moving_scene(320, 180, 20, hz);
            std::cout << opensli::format_moving_scene(scene);
            const opensli::MatchedPresent& cycles = scene.cycles;
            const int parts = cycles.processed_on_time + cycles.processed_late + cycles.predicted_fallback +
                              cycles.fallback_after_post;
            if (!scene.order_ok || !scene.output_ok || scene.mixed_checked != 4 || scene.hz != hz ||
                scene.identity_native != 20 || scene.identity_post_source != 20 ||
                scene.chronological != 40 || cycles.helper_post || cycles.budget_ms <= low || cycles.budget_ms >= high ||
                cycles.native_total.frames != 20 || cycles.primary_total.frames != 20 || cycles.native_total.median_ms <= 0 ||
                cycles.primary_total.median_ms <= 0 || parts != 20 ||
                cycles.native_late > cycles.predicted_fallback + cycles.fallback_after_post) {
                ++failures;
            }
        };
        check_moving(60, 16.6, 16.7);
        check_moving(120, 8.3, 8.4);
        const opensli::ResizeReport resized = opensli::measure_resize_recovery();
        std::cout << opensli::format_resize(resized);
        if (resized.presented != 4 || resized.swapchains < 2 || resized.identity != resized.presented ||
            resized.chronological != 4 || !resized.order_ok || !resized.stale_bypassed || !resized.history_cleared ||
            resized.epoch < 1) {
            ++failures;
        }
        std::remove("link-baseline-gpu.txt");
        const auto ids = opensli::vulkan_gpu_ids();
        const opensli::StockSnapshot stock = opensli::read_stock_nvidia(ids, "link-baseline-gpu.txt");
        std::cout << opensli::format_stock_snapshot(stock);
        opensli::InflightCopy live;
        live.begin();
        const bool false_loss = opensli::recover_disconnect(1, 1, live);
        const bool link_ok = stock.health == (stock.degraded_since_baseline ? opensli::LinkHealth::Degraded : opensli::LinkHealth::Stable);
        if (!stock.error.empty() || stock.experimental_loaded || stock.assumed_first || stock.selected < 0 ||
            !stock.vulkan_matched || !stock.devnode_matched || stock.name.find("NVIDIA") == std::string::npos ||
            stock.pci.empty() || stock.uuid.empty() || stock.instance_id.empty() ||
            !stock.gen_current.known || stock.gen_current.evidence != opensli::Evidence::Detected ||
            stock.gen_current.value < 1 || !stock.gen_max.known || stock.gen_current.value > stock.gen_max.value ||
            !stock.width_current.known || stock.width_current.value < 1 || !stock.width_max.known ||
            stock.width_current.value > stock.width_max.value || !stock.bar1_bytes.known ||
            stock.bar1_bytes.evidence != opensli::Evidence::Detected || stock.bar1_bytes.value <= 0 ||
            stock.resizable_bar.known || stock.usb4_evidence != opensli::Evidence::Detected || !stock.usb4_controller ||
            stock.gpu_on_usb4 || stock.route != opensli::PhysicalRoute::Internal ||
            stock.route_evidence != opensli::Evidence::Detected || stock.degraded_since_baseline ||
            !link_ok || stock.replaced || false_loss || live.failed || ids.empty()) {
            ++failures;
        }
        if (ids.empty() || stock.pci != ids.front().pci) ++failures;
        else {
            const opensli::LinkPhaseReport phases = opensli::measure_link_phases(stock.pci, [&](std::atomic<bool>& run, std::atomic<bool>& ready) {
                opensli::keep_adapter_busy(ids.front(), run, ready);
            });
            std::cout << opensli::format_link_phases(phases);
            const auto phase_ok = [](const opensli::LinkReading& reading) {
                return reading.error.empty() && reading.gen_current.known && reading.width_current.known &&
                       reading.gen_current.evidence == opensli::Evidence::Detected &&
                       reading.width_current.evidence == opensli::Evidence::Detected &&
                       reading.gen_current.value >= 1 && reading.width_current.value >= 1 &&
                       reading.gen_max.known && reading.width_max.known &&
                       reading.gen_current.value <= reading.gen_max.value &&
                       reading.width_current.value <= reading.width_max.value;
            };
            bool queries = phases.load_checks.size() >= 2;
            for (const auto& sample : phases.load_checks) {
                queries = queries && sample.error.empty() && !sample.timestamp.empty() && sample.utilization.known &&
                          sample.gen_current.known && sample.width_current.known &&
                          sample.gen_current.evidence == opensli::Evidence::Detected &&
                          sample.gen_current.value >= 1 && sample.width_current.value >= 1 &&
                          sample.gen_max.known && sample.width_max.known &&
                          sample.gen_current.value <= sample.gen_max.value &&
                          sample.width_current.value <= sample.width_max.value;
            }
            if (!phases.error.empty() || !phase_ok(phases.idle) || !phase_ok(phases.during) || !phase_ok(phases.after) || !queries) ++failures;
            const opensli::OverlapReport overlap = opensli::measure_concurrent_copies(0);
            std::cout << opensli::format_overlap(overlap);
            const opensli::ClockReport clock = opensli::measure_clock(0);
            std::cout << opensli::format_clock(clock);
            if (!overlap.error.empty() || !overlap.integrity || overlap.peer || !overlap.same_adapter ||
                overlap.evidence != opensli::Evidence::HardwareTested) ++failures;
            if (!clock.error.empty() || !(clock.period_ns > 0)) ++failures;
            if (clock.supported && (clock.device_delta_ns < 0 || clock.host_delta_ns < 0)) ++failures;
            if (!clock.supported && clock.note.empty()) ++failures;
        }
        const opensli::LadderReport ladder = opensli::measure_staged_ladder(0, 0);
        std::cout << opensli::format_ladder(ladder);
        if (!ladder.error.empty() || !ladder.same_adapter || ladder.source_index != 0 || ladder.destination_index != 0 ||
            ladder.rows.size() != 26) ++failures;
        for (const auto& row : ladder.rows) {
            if (!row.integrity || !row.has_time || row.peer || !row.same_adapter || row.samples != 3 ||
                row.evidence != opensli::Evidence::HardwareTested || !(row.median_ms > 0 && row.median_ms <= row.p95_ms &&
                                                                        row.p95_ms <= row.p99_ms) ||
                row.end_median_ms < row.median_ms) {
                ++failures;
            }
        }
    } catch (const std::exception& ex) {
        std::cerr << "present failed: " << ex.what() << "\n";
        ++failures;
    }
    if (failures) {
        std::cerr << failures << " gpu check(s) failed\n";
        return 1;
    }
    std::cout << "PASS gpu checks\n";
    return 0;
}
