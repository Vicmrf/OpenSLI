#include "dx12/probe.hpp"
#include "manage/http.hpp"
#include "opensli.h"
#include "runtime/cli.hpp"
#include "transport/stock_nvidia.hpp"
#include "vk/paths.hpp"
#include "vk/present.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void usage() {
    std::cout << "opensli-runtime " << OPENSLI_VERSION_STRING << "\n"
              << "  --version\n"
              << "  --devices\n"
              << "  --transport [--in-flight 1|2|3]\n"
              << "  --link [--source N --destination N]\n"
              << "  --present\n"
              << "  --pace [--hz 60|120]\n"
              << "  --manage\n"
              << "The Orbit benchmark remains OpenSLI.exe.\n";
}
}  // namespace

int main(int argc, char** argv) {
    try {
        bool manage = false;
        bool transport = false;
        bool link = false;
        bool present = false;
        bool pace = false;
        int hz = 0;
        uint32_t depth = 0;
        int source_index = 0;
        int destination_index = 0;
        bool source_set = false;
        bool destination_set = false;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--version") {
                std::cout << OPENSLI_VERSION_STRING << "\n";
                return 0;
            } else if (arg == "--manage") manage = true;
            else if (arg == "--devices" || arg == "--transport") transport = true;
            else if (arg == "--link") link = true;
            else if (arg == "--in-flight") {
                if (depth || ++i >= argc) throw std::invalid_argument("supply one --in-flight value");
                const std::string value = argv[i];
                if (value.size() != 1 || value[0] < '1' || value[0] > '3')
                    throw std::invalid_argument("--in-flight expects 1, 2 or 3");
                depth = static_cast<uint32_t>(value[0] - '0');
            }
            else if (arg == "--source" || arg == "--destination") {
                if (++i >= argc) throw std::invalid_argument("supply an adapter index");
                int value = 0;
                try {
                    value = std::stoi(argv[i]);
                } catch (const std::exception&) {
                    throw std::invalid_argument("adapter index");
                }
                if (value < 0) throw std::invalid_argument("adapter index");
                if (arg == "--source") {
                    source_index = value;
                    source_set = true;
                } else {
                    destination_index = value;
                    destination_set = true;
                }
            }
            else if (arg == "--present") present = true;
            else if (arg == "--pace") pace = true;
            else if (arg == "--hz") {
                if (hz || ++i >= argc) throw std::invalid_argument("supply one --hz value");
                const std::string value = argv[i];
                if (value != "60" && value != "120") throw std::invalid_argument("--hz expects 60 or 120");
                hz = value == "60" ? 60 : 120;
            }
            else if (arg == "--help") {
                usage();
                return 0;
            } else {
                throw std::runtime_error("Unknown option: " + arg);
            }
        }
        if (depth && !transport) throw std::invalid_argument("--in-flight requires --transport");
        if (hz && !pace) throw std::invalid_argument("--hz requires --pace");
        if ((source_set || destination_set) && !link) throw std::invalid_argument("--source and --destination require --link");
        if (link) {
            const auto listed = opensli::list_adapters();
            if (listed.empty() || source_index < 0 || destination_index < 0 ||
                source_index >= static_cast<int>(listed.size()) || destination_index >= static_cast<int>(listed.size())) {
                std::cout << "link_error the requested source adapter is not in the Vulkan list\n";
                return 1;
            }
            const opensli::ListedAdapter source = listed[static_cast<size_t>(source_index)];
            const opensli::ListedAdapter destination = listed[static_cast<size_t>(destination_index)];
            opensli::ExternalGpuId source_id;
            source_id.pci = source.pci;
            source_id.uuid_hex = source.uuid;
            const opensli::StockSnapshot stock = opensli::read_stock_nvidia({source_id}, "link-baseline.txt", 0);
            std::cout << opensli::format_stock_snapshot(stock);
            const bool identity = stock.error.empty() && stock.vulkan_matched && stock.pci == source.pci;
            if (!identity) {
                if (stock.error.empty()) std::cout << "phase_error link measurement identity did not match the requested adapter\n";
                return 1;
            }
            const opensli::LadderReport ladder = opensli::measure_staged_ladder(source, destination);
            std::cout << opensli::format_ladder(ladder);
            const opensli::PhaseReport transfer_phases = opensli::measure_transfer_phases(source);
            std::cout << opensli::format_phases(transfer_phases);
            const opensli::FramePhaseSet frame_phases = opensli::measure_frame_phases(source);
            std::cout << opensli::format_frame_phases(frame_phases);
            const opensli::BandwidthStudy bandwidth = opensli::measure_bandwidth(source);
            std::cout << opensli::format_bandwidth(bandwidth);
            const opensli::OverlapReport overlap = opensli::measure_concurrent_copies(source);
            std::cout << opensli::format_overlap(overlap);
            const opensli::ClockReport clock = opensli::measure_clock(source);
            std::cout << opensli::format_clock(clock);
            const opensli::LinkPhaseReport phases = opensli::measure_link_phases(stock.pci, [&](std::atomic<bool>& run, std::atomic<bool>& ready) {
                opensli::keep_adapter_busy(source_id, run, ready);
            });
            std::cout << opensli::format_link_phases(phases);
            if (!ladder.error.empty() || !transfer_phases.error.empty() || !frame_phases.error.empty() || !bandwidth.error.empty() ||
                !phases.error.empty() || !overlap.error.empty() || !clock.error.empty()) return 1;
        }
        if (transport) {
            const opensli::TransportReport report = opensli::measure_transports(depth ? depth : 2);
            std::cout << opensli::format_transport_report(report);
            const opensli::Dx12Probe dx12 = opensli::probe_d3d12();
            std::cout << "d3d12 " << dx12.name << " hardware " << (dx12.hardware ? "yes" : "no")
                      << " copy " << (dx12.copy_ok ? "pass" : "fail") << "\n";
            if (!report.error.empty()) return 1;
        }
        if (present) {
            const auto pixels = opensli::render_primary_frame(320, 180);
            opensli::FrameGate gate;
            opensli::OwnedFrame frame;
            frame.consent = present; // Explicit --present for our own Orbit image.
            frame.fence_signaled = true; // render_primary_frame waits before readback.
            frame.width = 320;
            frame.height = 180;
            frame.monotonic_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            const auto result = opensli::present_owned(gate, pixels, frame, 5);
            if (result.bypassed) throw std::runtime_error(result.reason);
            const auto& stats = result.present;
            std::cout << "present median_ms " << stats.median_ms << " mode " << stats.mode
                      << " frames " << stats.frames << "\n"
                      << stats.detail << "\n";
        }
        if (pace) {
            const auto pixels = opensli::render_primary_frame(320, 180);
            const int rates[2] = {hz ? hz : 60, hz ? hz : 120};
            const int rate_count = hz ? 1 : 2;
            bool failed = false;
            std::vector<uint32_t> processed;
            for (int rate_index = 0; rate_index < rate_count; ++rate_index) {
                const int rate = rates[rate_index];
                if (opensli::allow_display_path(false, false, false, false, false, false, rate) != opensli::ProfileBlock::Allow) {
                    failed = true;
                    continue;
                }
                const opensli::MatchedPresent matched = opensli::measure_matched_present(pixels, 320, 180, 30, rate);
                std::cout << opensli::format_matched_present(matched);
                if (processed.empty()) processed = matched.primary_frame;
                const opensli::MovingScene moving = opensli::present_moving_scene(320, 180, 20, rate);
                std::cout << opensli::format_moving_scene(moving);
                if (matched.helper_post || matched.native_present.frames != 30 || moving.cycles.helper_post ||
                    !moving.order_ok || !moving.output_ok || moving.mixed_checked != 4 ||
                    moving.identity_native != 20 || moving.identity_post_source != 20 ||
                    moving.chronological != 40) {
                    failed = true;
                }
            }
            const opensli::PaceReport live = opensli::demonstrate_live_schedule(pixels, processed.empty() ? nullptr : &processed);
            std::cout << opensli::format_pace(live);
            const opensli::ResizeReport resized = opensli::measure_resize_recovery();
            std::cout << opensli::format_resize(resized);
            if (failed || live.completed < 1 || live.native_fallback < 1 || !resized.order_ok ||
                resized.presented != 4 || resized.identity != resized.presented || !resized.stale_bypassed ||
                !resized.history_cleared || resized.swapchains < 2) {
                return 1;
            }
        }
        if (!manage) return opensli::command_exit_code(link || transport || present || pace);
        const std::string json =
            std::string("{\"status\":\"ok\",\"version\":\"") + OPENSLI_VERSION_STRING +
            "\",\"cable\":\"unknown (cable not detected)\",\"input_to_photon\":\"not instrumented\"}";
        const std::string html =
            "<!doctype html><meta charset=utf-8><title>OpenSLI</title>"
            "<body style=\"font:16px system-ui;background:#0c1019;color:#edf1fe;max-width:720px;margin:40px auto\">"
            "<h1>OpenSLI management</h1><p>Loopback only. Version " +
            std::string(OPENSLI_VERSION_STRING) +
            ".</p><p>Cable detection is not available. Input-to-photon latency is not instrumented.</p>"
            "<p><a href=\"/health\">Health</a></p></body>";
        opensli::LoopbackServer server(json, html);
        std::cout << "management http://127.0.0.1:" << server.port() << "/\n" << std::flush;
        for (;;) server.serve_one(60000);
    } catch (const std::exception& ex) {
        std::cerr << "opensli-runtime: " << ex.what() << "\n";
        return 1;
    }
}
