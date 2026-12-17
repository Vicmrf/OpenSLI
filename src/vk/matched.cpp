#include "paths.hpp"
#include <sstream>
#include <stdexcept>

namespace opensli {

MatchedPresent measure_matched_present(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames) {
    if (frames < 1 || frames > 60 || !width || !height || source.size() != static_cast<size_t>(width) * height) {
        throw std::runtime_error("bad matched present");
    }
    PrimaryPost posted = repeat_primary_post(source, width, height, frames);
    PersistentSwapchain swap(width, height);
    MatchedPresent report;
    report.adapters = posted.adapters;
    report.helper_post = false;
    report.helper_detail = std::to_string(posted.adapters) + " vulkan adapter" +
                           (posted.adapters == 1 ? "" : "s") +
                           "; helper post was not run; peer copy stays disabled";
    report.native_present = present_repeated(swap, source, frames);
    report.primary_present = present_repeated(swap, posted.pixels, frames);
    report.primary_post = summarize_times(std::move(posted.samples), std::move(posted.intervals));
    report.primary_frame = std::move(posted.pixels);
    report.color = swap.info().color;
    report.mode = swap.info().mode;
    report.detail = "same source, extent and frame count on one swapchain; primary post is post.comp sharpen with readback included; "
                    "present-call samples exclude that readback; neither series is input-to-photon; " +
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
        << line("native_present", report.native_present)
        << line("primary_post", report.primary_post)
        << line("primary_present", report.primary_present)
        << report.detail << "\n";
    return out.str();
}

}  // namespace opensli
