#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace opensli {

// Linear interpolation, matching Stats::percentile. q is in [0, 1].
inline double percentile(std::vector<double> values, double q) {
    if (values.empty() || !std::isfinite(q)) return 0;
    std::sort(values.begin(), values.end());
    if (values.size() == 1) return values.front();
    const double pos = q * static_cast<double>(values.size() - 1);
    const auto index = static_cast<size_t>(pos);
    const double fraction = pos - static_cast<double>(index);
    if (index + 1 >= values.size()) return values.back();
    return values[index] * (1.0 - fraction) + values[index + 1] * fraction;
}

// Share of the shorter interval that intersects the other. Touching endpoints are zero.
inline double interval_overlap_percent(double a0, double a1, double b0, double b1) {
    if (!(a1 > a0) || !(b1 > b0) || !std::isfinite(a0) || !std::isfinite(a1) || !std::isfinite(b0) || !std::isfinite(b1))
        return 0;
    const double start = a0 > b0 ? a0 : b0;
    const double end = a1 < b1 ? a1 : b1;
    const double overlap = end > start ? end - start : 0;
    const double left = a1 - a0;
    const double right = b1 - b0;
    const double basis = left < right ? left : right;
    return 100.0 * overlap / basis;
}

// Runs fn on a worker thread and returns its exception text. The process stays up.
template <class F>
std::string capture_worker_exception(F&& fn) {
    std::exception_ptr caught;
    std::thread worker([&] {
        try {
            std::forward<F>(fn)();
        } catch (...) {
            caught = std::current_exception();
        }
    });
    worker.join();
    if (!caught) return {};
    try {
        std::rethrow_exception(caught);
    } catch (const std::exception& ex) {
        return ex.what();
    } catch (...) {
        return "unknown worker exception";
    }
}

}  // namespace opensli
