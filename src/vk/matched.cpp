#include "paths.hpp"
#include <sstream>
#include <stdexcept>

namespace opensli {

MatchedPresent measure_matched_present(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames) {
    if (frames < 20 || frames > 60 || !width || !height || source.size() != static_cast<size_t>(width) * height) {
        throw std::runtime_error("bad matched present");
    }
    PersistentSwapchain swap(width, height);
    auto present = [&](const std::vector<uint32_t>& pixels, const AdapterId& post_id) {
        if (swap.info().adapter_id != post_id)
            throw std::runtime_error("post and presentation adapters differ, single-device comparison unavailable");
        swap.upload({pixels.data(), width, height, width});
        return swap.present();
    };
    // A diagnostic 120 Hz budget. It does not imply a particular display mode.
    MatchedPresent report = measure_cycles(source, width, height, frames, 1000.0 / 120.0, present);
    report.helper_detail = std::to_string(report.adapters) + " Vulkan adapter(s), helper post and peer copy disabled";
    report.color = swap.info().color;
    report.mode = swap.info().mode;
    report.detail = "same static source and swapchain. Totals include upload and fence wait. Primary total also includes "
                    "sharpen, readback and pixel checks. Budget trial is separate. No scanout or photon timing. " +
                    report.helper_detail;
    return report;
}

std::string format_matched_present(const MatchedPresent& report) {
    auto line = [](const char* name, const PresentPath& path) {
        return std::string(name) + " frames " + std::to_string(path.frames) +
               " median_ms " + std::to_string(path.median_ms) +
               " p95_ms " + std::to_string(path.p95_ms) +
               " p99_ms " + std::to_string(path.p99_ms) +
               " interval_median_ms " + std::to_string(path.interval_median_ms) +
               " interval_p95_ms " + std::to_string(path.interval_p95_ms) +
               " interval_p99_ms " + std::to_string(path.interval_p99_ms) + "\n";
    };
    std::ostringstream out;
    out << "matched adapters " << report.adapters
        << " helper_post " << (report.helper_post ? "yes" : "no")
        << " mode " << report.mode
        << " color " << report.color << "\n"
        << line("native_total", report.native_total)
        << line("primary_total", report.primary_total)
        << line("native_present", report.native_present)
        << line("primary_post", report.primary_post)
        << line("primary_present", report.primary_present)
        << "budget_ms " << report.budget_ms
        << " processed_on_time " << report.processed_on_time
        << " processed_late " << report.processed_late
        << " predicted_fallback " << report.predicted_fallback
        << " fallback_after_post " << report.fallback_after_post
        << " native_late " << report.native_late << "\n"
        << report.detail << "\n";
    return out.str();
}

}  // namespace opensli
