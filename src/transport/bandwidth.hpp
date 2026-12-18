#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace opensli {

// Experimental packing comparison. RGB10A2 is still four bytes per pixel.
// NV12, half resolution, and a dirty rectangle move fewer bytes. This is not an HDR mode.
struct BandwidthRow {
    std::string name;
    uint64_t source_bytes = 0;
    uint64_t packed_bytes = 0;
    double conversion_ms = 0;
    double transfer_p50_ms = 0;
    double total_ms = 0;
    double mse = 0;
    bool exact = false;
    bool simulated = true;
};

struct BandwidthStudy {
    std::string error;
    bool same_adapter = false;
    bool experimental = true;
    std::vector<BandwidthRow> rows;
};

inline int clamp_channel(int value) {
    if (value < 0) return 0;
    if (value > 255) return 255;
    return value;
}

inline double rgb_mse(const std::vector<uint32_t>& left, const std::vector<uint32_t>& right) {
    if (left.size() != right.size() || left.empty()) return -1;
    double error = 0;
    for (size_t i = 0; i < left.size(); ++i) {
        for (int shift = 0; shift <= 16; shift += 8) {
            const int delta = static_cast<int>((left[i] >> shift) & 255u) - static_cast<int>((right[i] >> shift) & 255u);
            error += static_cast<double>(delta * delta);
        }
    }
    return error / static_cast<double>(left.size() * 3);
}

inline std::vector<BandwidthRow> compare_bandwidth(const std::vector<uint32_t>& rgba, uint32_t width, uint32_t height) {
    std::vector<BandwidthRow> rows;
    if (!width || !height || rgba.size() != static_cast<size_t>(width) * height) return rows;
    const uint64_t source_bytes = static_cast<uint64_t>(width) * height * 4ull;
    auto time_ms = [](auto&& fn) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };

    BandwidthRow full;
    full.name = "rgba8";
    full.source_bytes = source_bytes;
    full.packed_bytes = source_bytes;
    full.exact = true;
    full.mse = 0;
    rows.push_back(full);

    BandwidthRow ten;
    ten.name = "rgb10a2";
    ten.source_bytes = source_bytes;
    std::vector<uint32_t> packed10(rgba.size());
    std::vector<uint32_t> back10(rgba.size());
    ten.conversion_ms = time_ms([&] {
        for (size_t i = 0; i < rgba.size(); ++i) {
            const uint32_t pixel = rgba[i];
            const uint32_t r = pixel & 255u;
            const uint32_t g = (pixel >> 8) & 255u;
            const uint32_t b = (pixel >> 16) & 255u;
            const uint32_t a = ((pixel >> 24) & 255u) * 3u / 255u;
            packed10[i] = (r << 2) | (g << 12) | (b << 22) | (a << 30);
            const uint32_t ur = (packed10[i] & 0x3ffu) >> 2;
            const uint32_t ug = ((packed10[i] >> 10) & 0x3ffu) >> 2;
            const uint32_t ub = ((packed10[i] >> 20) & 0x3ffu) >> 2;
            const uint32_t ua = ((packed10[i] >> 30) & 3u) * 255u / 3u;
            back10[i] = ur | (ug << 8) | (ub << 16) | (ua << 24);
        }
    });
    ten.packed_bytes = source_bytes;
    ten.mse = rgb_mse(rgba, back10);
    ten.exact = ten.mse == 0;
    rows.push_back(ten);

    BandwidthRow nv12;
    nv12.name = "nv12";
    nv12.source_bytes = source_bytes;
    if ((width % 2) == 0 && (height % 2) == 0) {
        const size_t y_bytes = static_cast<size_t>(width) * height;
        const size_t uv_bytes = y_bytes / 2;
        std::vector<uint8_t> plane(y_bytes + uv_bytes);
        std::vector<uint32_t> back(rgba.size());
        nv12.conversion_ms = time_ms([&] {
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    const uint32_t pixel = rgba[static_cast<size_t>(y) * width + x];
                    const int r = static_cast<int>(pixel & 255u);
                    const int g = static_cast<int>((pixel >> 8) & 255u);
                    const int b = static_cast<int>((pixel >> 16) & 255u);
                    plane[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(clamp_channel((r * 66 + g * 129 + b * 25 + 128) >> 8));
                }
            }
            for (uint32_t y = 0; y < height; y += 2) {
                for (uint32_t x = 0; x < width; x += 2) {
                    int u = 0;
                    int v = 0;
                    for (uint32_t dy = 0; dy < 2; ++dy) {
                        for (uint32_t dx = 0; dx < 2; ++dx) {
                            const uint32_t pixel = rgba[static_cast<size_t>(y + dy) * width + (x + dx)];
                            const int r = static_cast<int>(pixel & 255u);
                            const int b = static_cast<int>((pixel >> 16) & 255u);
                            const int luma = static_cast<int>(plane[static_cast<size_t>(y + dy) * width + (x + dx)]);
                            u += clamp_channel(((b - luma) * 112 + 128) >> 8) ;
                            v += clamp_channel(((r - luma) * 143 + 128) >> 8);
                        }
                    }
                    const size_t uv = y_bytes + static_cast<size_t>(y / 2) * width + x;
                    plane[uv] = static_cast<uint8_t>(u / 4);
                    plane[uv + 1] = static_cast<uint8_t>(v / 4);
                }
            }
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    const int luma = plane[static_cast<size_t>(y) * width + x];
                    const size_t uv = y_bytes + static_cast<size_t>(y / 2) * width + (x & ~1u);
                    const int u = static_cast<int>(plane[uv]) - 128;
                    const int v = static_cast<int>(plane[uv + 1]) - 128;
                    const int r = clamp_channel(luma + ((v * 359) >> 8));
                    const int g = clamp_channel(luma - ((u * 88 + v * 183) >> 8));
                    const int b = clamp_channel(luma + ((u * 454) >> 8));
                    back[static_cast<size_t>(y) * width + x] = static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) |
                                                               (static_cast<uint32_t>(b) << 16) | 0xff000000u;
                }
            }
        });
        nv12.packed_bytes = static_cast<uint64_t>(plane.size());
        nv12.mse = rgb_mse(rgba, back);
        nv12.exact = nv12.mse == 0;
    }
    rows.push_back(nv12);

    BandwidthRow half;
    half.name = "half-rgba8";
    half.source_bytes = source_bytes;
    if ((width % 2) == 0 && (height % 2) == 0) {
        const uint32_t hw = width / 2;
        const uint32_t hh = height / 2;
        std::vector<uint32_t> small(static_cast<size_t>(hw) * hh);
        std::vector<uint32_t> back(rgba.size());
        half.conversion_ms = time_ms([&] {
            for (uint32_t y = 0; y < hh; ++y) {
                for (uint32_t x = 0; x < hw; ++x) {
                    uint32_t channels[4] = {};
                    for (uint32_t dy = 0; dy < 2; ++dy) {
                        for (uint32_t dx = 0; dx < 2; ++dx) {
                            const uint32_t pixel = rgba[static_cast<size_t>(y * 2 + dy) * width + (x * 2 + dx)];
                            for (int c = 0; c < 4; ++c) channels[c] += (pixel >> (8 * c)) & 255u;
                        }
                    }
                    uint32_t pixel = 0;
                    for (int c = 0; c < 4; ++c) pixel |= ((channels[c] / 4u) & 255u) << (8 * c);
                    small[static_cast<size_t>(y) * hw + x] = pixel;
                }
            }
            for (uint32_t y = 0; y < height; ++y) {
                for (uint32_t x = 0; x < width; ++x)
                    back[static_cast<size_t>(y) * width + x] = small[static_cast<size_t>(y / 2) * hw + (x / 2)];
            }
        });
        half.packed_bytes = static_cast<uint64_t>(small.size()) * 4ull;
        half.mse = rgb_mse(rgba, back);
        half.exact = half.mse == 0;
    }
    rows.push_back(half);

    BandwidthRow dirty;
    dirty.name = "dirty-rgba8";
    dirty.source_bytes = source_bytes;
    const uint32_t dw = width >= 8 ? 8 : width;
    const uint32_t dh = height >= 8 ? 8 : height;
    std::vector<uint32_t> changed = rgba;
    std::vector<uint32_t> region(static_cast<size_t>(dw) * dh);
    std::vector<uint32_t> back = rgba;
    dirty.conversion_ms = time_ms([&] {
        for (uint32_t y = 0; y < dh; ++y) {
            for (uint32_t x = 0; x < dw; ++x) {
                const uint32_t pixel = rgba[static_cast<size_t>(y) * width + x] ^ 0x00ff00ffu;
                changed[static_cast<size_t>(y) * width + x] = pixel;
                region[static_cast<size_t>(y) * dw + x] = pixel;
            }
        }
        for (uint32_t y = 0; y < dh; ++y) {
            for (uint32_t x = 0; x < dw; ++x)
                back[static_cast<size_t>(y) * width + x] = region[static_cast<size_t>(y) * dw + x];
        }
    });
    dirty.packed_bytes = static_cast<uint64_t>(region.size()) * 4ull;
    dirty.mse = rgb_mse(changed, back);
    dirty.exact = dirty.mse == 0;
    rows.push_back(dirty);
    return rows;
}

}  // namespace opensli
