#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace opensli {

// Tile dirty-region transport. History is the last reconstructed destination.
// A resize, a camera cut, or a dropped frame invalidates that base and the next
// publish sends the whole frame. This is not a GPU, USB4, or peer measurement.
struct DirtyRect {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct DirtyMetrics {
    uint32_t tile = 0;
    uint64_t packed_bytes = 0;
    uint64_t full_bytes = 0;
    int tiles_dirty = 0;
    int rects = 0;
    double detect_ms = 0;
    double pack_ms = 0;
    double transfer_ms = 0;
    double reconstruct_ms = 0;
    double validate_ms = 0;
    bool full_frame = false;
    bool valid = false;
    bool history_valid = false;
    bool device_timed = false;
    double device_transfer_ms = 0;
    std::string fallback;
    std::vector<DirtyRect> regions;
};

class DirtyTransport {
public:
    explicit DirtyTransport(uint32_t tile) : tile_(tile) {
        if (tile != 8 && tile != 16 && tile != 32 && tile != 64) tile_ = 0;
    }

    void invalidate(const std::string& reason) {
        history_ = false;
        invalid_reason_ = reason;
        dest_.clear();
        width_ = 0;
        height_ = 0;
    }

    void note_cut() { cut_ = true; }
    void note_dropped() { invalidate("dropped frame"); }

    const std::vector<uint32_t>& destination() const { return dest_; }
    bool history_valid() const { return history_; }

    DirtyMetrics publish(const std::vector<uint32_t>& frame, uint32_t width, uint32_t height) {
        DirtyMetrics metrics;
        metrics.tile = tile_;
        if (!tile_ || !width || !height || frame.size() != static_cast<size_t>(width) * height) {
            metrics.fallback = "the frame does not match a supported tile size";
            invalidate(metrics.fallback);
            return metrics;
        }
        metrics.full_bytes = static_cast<uint64_t>(width) * height * 4ull;
        if (history_ && (width_ != width || height_ != height)) invalidate("resize");
        const bool forced = !history_ || cut_;
        cut_ = false;
        if (forced) return send_full(frame, width, height, history_ ? "camera cut" : (invalid_reason_.empty() ? "no destination history" : invalid_reason_));
        std::vector<char> dirty;
        uint32_t cols = 0;
        uint32_t rows = 0;
        metrics.detect_ms = time_ms([&] { dirty = detect(frame, width, height, cols, rows, metrics.tiles_dirty); });
        const int tiles = static_cast<int>(cols * rows);
        if (tiles > 0 && metrics.tiles_dirty * 2 >= tiles) return send_full(frame, width, height, "camera cut");
        metrics.regions = merge(dirty, cols, rows, width, height);
        metrics.rects = static_cast<int>(metrics.regions.size());
        uint64_t pixels = 0;
        for (const auto& rect : metrics.regions) pixels += static_cast<uint64_t>(rect.width) * rect.height;
        const uint64_t packed = pixels * 4ull + static_cast<uint64_t>(metrics.rects) * 16ull;
        if (metrics.rects == 0) {
            metrics.packed_bytes = 0;
            metrics.valid = dest_ == frame;
            metrics.history_valid = metrics.valid;
            metrics.validate_ms = time_ms([&] { metrics.valid = dest_ == frame; });
            if (!metrics.valid) invalidate("validation failed");
            metrics.history_valid = history_;
            return metrics;
        }
        if (packed >= metrics.full_bytes) return send_full(frame, width, height, "dirty regions were not cheaper");
        std::vector<uint32_t> payload;
        metrics.pack_ms = time_ms([&] { payload = pack(frame, width, metrics.regions); });
        std::vector<uint32_t> moved;
        metrics.transfer_ms = time_ms([&] { moved = payload; });
        metrics.reconstruct_ms = time_ms([&] { apply(moved, metrics.regions); });
        metrics.validate_ms = time_ms([&] { metrics.valid = dest_ == frame; });
        metrics.packed_bytes = packed;
        metrics.history_valid = metrics.valid;
        if (!metrics.valid) invalidate("validation failed");
        return metrics;
    }

private:
    template <class Fn>
    static double time_ms(Fn&& fn) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    DirtyMetrics send_full(const std::vector<uint32_t>& frame, uint32_t width, uint32_t height, const std::string& why) {
        DirtyMetrics metrics;
        metrics.tile = tile_;
        metrics.full_bytes = static_cast<uint64_t>(width) * height * 4ull;
        metrics.full_frame = true;
        metrics.fallback = why;
        metrics.packed_bytes = metrics.full_bytes;
        metrics.pack_ms = time_ms([&] { dest_ = frame; });
        std::vector<uint32_t> moved;
        metrics.transfer_ms = time_ms([&] { moved = dest_; });
        metrics.reconstruct_ms = time_ms([&] { dest_ = moved; });
        width_ = width;
        height_ = height;
        history_ = true;
        invalid_reason_.clear();
        metrics.validate_ms = time_ms([&] { metrics.valid = dest_ == frame; });
        metrics.history_valid = metrics.valid && history_;
        if (!metrics.valid) invalidate("validation failed");
        return metrics;
    }

    std::vector<char> detect(const std::vector<uint32_t>& frame, uint32_t width, uint32_t height, uint32_t& cols, uint32_t& rows,
                             int& dirty_tiles) const {
        cols = (width + tile_ - 1) / tile_;
        rows = (height + tile_ - 1) / tile_;
        std::vector<char> dirty(static_cast<size_t>(cols) * rows, 0);
        dirty_tiles = 0;
        for (uint32_t ty = 0; ty < rows; ++ty) {
            for (uint32_t tx = 0; tx < cols; ++tx) {
                const uint32_t x0 = tx * tile_;
                const uint32_t y0 = ty * tile_;
                const uint32_t x1 = std::min(width, x0 + tile_);
                const uint32_t y1 = std::min(height, y0 + tile_);
                bool changed = false;
                for (uint32_t y = y0; y < y1 && !changed; ++y) {
                    for (uint32_t x = x0; x < x1; ++x) {
                        if (frame[static_cast<size_t>(y) * width + x] != dest_[static_cast<size_t>(y) * width + x]) {
                            changed = true;
                            break;
                        }
                    }
                }
                if (changed) {
                    dirty[static_cast<size_t>(ty) * cols + tx] = 1;
                    ++dirty_tiles;
                }
            }
        }
        return dirty;
    }

    std::vector<DirtyRect> merge(const std::vector<char>& dirty, uint32_t cols, uint32_t rows, uint32_t width, uint32_t height) const {
        std::vector<DirtyRect> active;
        std::vector<DirtyRect> finished;
        auto emit = [&](const DirtyRect& rect) {
            if (rect.width && rect.height) finished.push_back(rect);
        };
        for (uint32_t ty = 0; ty < rows; ++ty) {
            std::vector<DirtyRect> row;
            uint32_t tx = 0;
            while (tx < cols) {
                if (!dirty[static_cast<size_t>(ty) * cols + tx]) {
                    ++tx;
                    continue;
                }
                const uint32_t start = tx;
                while (tx < cols && dirty[static_cast<size_t>(ty) * cols + tx]) ++tx;
                DirtyRect rect;
                rect.x = start * tile_;
                rect.y = ty * tile_;
                rect.width = std::min(width, tx * tile_) - rect.x;
                rect.height = std::min(height, rect.y + tile_) - rect.y;
                row.push_back(rect);
            }
            std::vector<DirtyRect> next;
            std::vector<char> used(active.size(), 0);
            for (const auto& rect : row) {
                bool extended = false;
                for (size_t i = 0; i < active.size(); ++i) {
                    DirtyRect& prev = active[i];
                    if (!used[i] && prev.x == rect.x && prev.width == rect.width && prev.y + prev.height == rect.y) {
                        prev.height += rect.height;
                        next.push_back(prev);
                        used[i] = 1;
                        extended = true;
                        break;
                    }
                }
                if (!extended) next.push_back(rect);
            }
            for (size_t i = 0; i < active.size(); ++i) {
                if (!used[i]) emit(active[i]);
            }
            active.swap(next);
        }
        for (const auto& rect : active) emit(rect);
        return finished;
    }

    std::vector<uint32_t> pack(const std::vector<uint32_t>& frame, uint32_t width, const std::vector<DirtyRect>& regions) const {
        std::vector<uint32_t> payload;
        for (const auto& rect : regions) {
            for (uint32_t y = 0; y < rect.height; ++y) {
                const size_t src = static_cast<size_t>(rect.y + y) * width + rect.x;
                payload.insert(payload.end(), frame.begin() + static_cast<std::ptrdiff_t>(src),
                               frame.begin() + static_cast<std::ptrdiff_t>(src + rect.width));
            }
        }
        return payload;
    }

    void apply(const std::vector<uint32_t>& payload, const std::vector<DirtyRect>& regions) {
        size_t cursor = 0;
        for (const auto& rect : regions) {
            for (uint32_t y = 0; y < rect.height; ++y) {
                uint32_t* dst = dest_.data() + static_cast<size_t>(rect.y + y) * width_ + rect.x;
                std::memcpy(dst, payload.data() + cursor, static_cast<size_t>(rect.width) * sizeof(uint32_t));
                cursor += rect.width;
            }
        }
    }

    uint32_t tile_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    bool history_ = false;
    bool cut_ = false;
    std::string invalid_reason_;
    std::vector<uint32_t> dest_;
};

inline std::vector<DirtyMetrics> benchmark_dirty_tiles(const std::vector<uint32_t>& base, const std::vector<uint32_t>& next, uint32_t width,
                                                       uint32_t height) {
    std::vector<DirtyMetrics> rows;
    for (uint32_t tile : {8u, 16u, 32u, 64u}) {
        DirtyTransport transport(tile);
        transport.publish(base, width, height);
        rows.push_back(transport.publish(next, width, height));
    }
    return rows;
}

}  // namespace opensli
