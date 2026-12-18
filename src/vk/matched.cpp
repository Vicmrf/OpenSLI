#include "paths.hpp"
#include "../runtime/scene.hpp"
#include <sstream>
#include <stdexcept>

namespace opensli {

MatchedPresent measure_matched_present(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames, int hz) {
    if (frames < 20 || frames > 60 || !width || !height || source.size() != static_cast<size_t>(width) * height) {
        throw std::runtime_error("bad matched present");
    }
    double budget = 0;
    if (!refresh_budget_ms(hz, budget)) throw std::runtime_error("refresh budget must be 60 or 120");
    PersistentSwapchain swap(width, height);
    auto present = [&](const std::vector<uint32_t>& pixels, const AdapterId& post_id) {
        if (swap.info().adapter_id != post_id)
            throw std::runtime_error("post and presentation adapters differ, single-device comparison unavailable");
        swap.upload({pixels.data(), width, height, width});
        return swap.present();
    };
    MatchedPresent report = measure_cycles(source, width, height, frames, budget, present);
    report.helper_detail = std::to_string(report.adapters) + " Vulkan adapter(s), helper post and peer copy disabled";
    report.color = swap.info().color;
    report.mode = swap.info().mode;
    report.detail = "same static source and swapchain. Totals include upload and fence wait. Primary total also includes "
                    "sharpen, readback and pixel checks. Budget trial is separate. refresh_hz " + std::to_string(hz) +
                    ". No scanout or photon timing. " +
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

MovingScene present_moving_scene(uint32_t width, uint32_t height, int frames, int hz) {
    PersistentSwapchain swap(width, height);
    auto present = [&](const std::vector<uint32_t>& pixels, const AdapterId& post_id) {
        if (swap.info().adapter_id != post_id)
            throw std::runtime_error("post and presentation adapters differ, single-device comparison unavailable");
        if (pixels.size() != static_cast<size_t>(width) * height) throw std::runtime_error("moving frame size");
        swap.upload({pixels.data(), width, height, width});
        return swap.present();
    };
    MovingScene scene = measure_moving_scene(width, height, frames, hz, present);
    scene.cycles.color = swap.info().color;
    scene.cycles.mode = swap.info().mode;
    scene.cycles.detail += " Presented on one swapchain. ";
    scene.cycles.detail += scene.cycles.helper_detail;
    return scene;
}

std::string format_moving_scene(const MovingScene& scene) {
    std::ostringstream out;
    out << "moving_hz " << scene.hz
        << " identity_native " << scene.identity_native
        << " identity_post_source " << scene.identity_post_source
        << " chronological " << scene.chronological
        << " order_ok " << (scene.order_ok ? "yes" : "no")
        << " output_ok " << (scene.output_ok ? "yes" : "no")
        << " mixed_checked " << scene.mixed_checked << "\n"
        << "budget_trace samples " << scene.budget_trace.samples
        << " estimate_ms " << scene.budget_trace.estimate_ms
        << " final_estimate_ms " << scene.budget_trace.final_estimate_ms
        << " transfer_p95_ms " << scene.budget_trace.transfer_p95_ms
        << " process_p95_ms " << scene.budget_trace.process_p95_ms
        << " present_p95_ms " << scene.budget_trace.present_p95_ms
        << " rejected_estimate " << scene.budget_trace.rejected_estimate
        << " rejected_capacity " << scene.budget_trace.rejected_capacity
        << " rejected_other " << scene.budget_trace.rejected_other
        << " content_reject " << scene.budget_trace.content_reject
        << " present_guard " << scene.budget_trace.present_guard
        << " recovery_probes " << scene.budget_trace.recovery_probes
        << " recovery_replaced " << (scene.budget_trace.recovery_replaced ? "yes" : "no")
        << "\n"
        << format_matched_present(scene.cycles);
    return out.str();
}

}  // namespace opensli
