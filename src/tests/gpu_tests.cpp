#include "../dx12/probe.hpp"
#include "../vk/paths.hpp"
#include "../vk/present.hpp"
#include <iostream>
#include <vector>

int main() {
    int failures = 0;
    const opensli::TransportReport transport = opensli::measure_transports();
    std::cout << opensli::format_transport_report(transport);
    bool staged = false;
    bool peer_timed = false;
    for (const auto& path : transport.paths) {
        if (path.name == "staged" && path.integrity && path.has_time) staged = true;
        if (path.name == "peer" && path.has_time) peer_timed = true;
    }
    if (!transport.error.empty() || !staged || peer_timed) {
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
        const opensli::PresentStats present = opensli::present_rgba(pixels.data(), 320, 180, 3);
        std::cout << "present frames " << present.frames
                  << " median_ms " << present.median_ms
                  << " mode " << present.mode
                  << " color " << present.color
                  << " owner " << present.owner
                  << " detail " << present.detail << "\n";
        if (!present.presented || present.frames != 3) ++failures;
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
