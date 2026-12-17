#include "dx12/probe.hpp"
#include "manage/http.hpp"
#include "opensli.h"
#include "vk/paths.hpp"
#include "vk/present.hpp"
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
              << "  --present\n"
              << "  --pace\n"
              << "  --manage\n"
              << "The Orbit benchmark remains OpenSLI.exe.\n";
}
}  // namespace

int main(int argc, char** argv) {
    try {
        bool manage = false;
        bool transport = false;
        bool present = false;
        bool pace = false;
        uint32_t depth = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--version") {
                std::cout << OPENSLI_VERSION_STRING << "\n";
                return 0;
            } else if (arg == "--manage") manage = true;
            else if (arg == "--devices" || arg == "--transport") transport = true;
            else if (arg == "--in-flight") {
                if (depth || ++i >= argc) throw std::invalid_argument("supply one --in-flight value");
                const std::string value = argv[i];
                if (value.size() != 1 || value[0] < '1' || value[0] > '3')
                    throw std::invalid_argument("--in-flight expects 1, 2 or 3");
                depth = static_cast<uint32_t>(value[0] - '0');
            }
            else if (arg == "--present") present = true;
            else if (arg == "--pace") pace = true;
            else if (arg == "--help") {
                usage();
                return 0;
            } else {
                throw std::runtime_error("Unknown option: " + arg);
            }
        }
        if (depth && !transport) throw std::invalid_argument("--in-flight requires --transport");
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
            const opensli::MatchedPresent matched = opensli::measure_matched_present(pixels, 320, 180, 30);
            std::cout << opensli::format_matched_present(matched);
            const opensli::PaceReport live = opensli::demonstrate_live_schedule(pixels, &matched.primary_frame);
            std::cout << opensli::format_pace(live);
            if (matched.helper_post || matched.native_present.frames != 30 || live.completed < 1 || live.native_fallback < 1) {
                return 1;
            }
        }
        if (!manage) return (transport || present || pace) ? 0 : 2;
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
