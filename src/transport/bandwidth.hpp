#pragma once
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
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
    double psnr_db = 0;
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

inline double rgb_psnr(double mse) {
    if (mse < 0) return -1;
    if (mse == 0) return std::numeric_limits<double>::infinity();
    return 10.0 * std::log10((255.0 * 255.0) / mse);
}

// BT.601 full range. The forward and inverse matrices are the same integer coefficients.
inline int round_div256(int value) {
    if (value >= 0) return (value + 128) / 256;
    return -((-value + 128) / 256);
}

inline int bt601_y(int r, int g, int b) { return clamp_channel(round_div256(77 * r + 150 * g + 29 * b)); }

inline int bt601_cb(int r, int g, int b) { return clamp_channel(round_div256(-43 * r - 85 * g + 128 * b) + 128); }

inline int bt601_cr(int r, int g, int b) { return clamp_channel(round_div256(128 * r - 107 * g - 21 * b) + 128); }

inline uint32_t bt601_rgb(int y, int cb, int cr) {
    const int cb128 = cb - 128;
    const int cr128 = cr - 128;
    const int r = clamp_channel(y + round_div256(359 * cr128));
    const int g = clamp_channel(y - round_div256(88 * cb128 + 183 * cr128));
    const int b = clamp_channel(y + round_div256(454 * cb128));
    return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) | (static_cast<uint32_t>(b) << 16) | 0xff000000u;
}

inline double rgb_mse(const std::vector<uint32_t>& left, const std::vector<uint32_t>& right);

struct Nv12Image {
    std::vector<uint8_t> plane;
    std::vector<uint32_t> reconstructed;
    uint64_t packed_bytes = 0;
    double conversion_ms = 0;
    double mse = -1;
    double psnr_db = -1;
};

inline Nv12Image convert_nv12(const std::vector<uint32_t>& rgba, uint32_t width, uint32_t height) {
    Nv12Image image;
    if (!width || !height || (width % 2) || (height % 2) || rgba.size() != static_cast<size_t>(width) * height) return image;
    const size_t y_bytes = static_cast<size_t>(width) * height;
    image.plane.assign(y_bytes + y_bytes / 2, 0);
    image.reconstructed.assign(rgba.size(), 0);
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t pixel = rgba[static_cast<size_t>(y) * width + x];
            image.plane[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(
                bt601_y(static_cast<int>(pixel & 255u), static_cast<int>((pixel >> 8) & 255u), static_cast<int>((pixel >> 16) & 255u)));
        }
    }
    for (uint32_t y = 0; y < height; y += 2) {
        for (uint32_t x = 0; x < width; x += 2) {
            int r = 0;
            int g = 0;
            int b = 0;
            for (uint32_t dy = 0; dy < 2; ++dy) {
                for (uint32_t dx = 0; dx < 2; ++dx) {
                    const uint32_t pixel = rgba[static_cast<size_t>(y + dy) * width + (x + dx)];
                    r += static_cast<int>(pixel & 255u);
                    g += static_cast<int>((pixel >> 8) & 255u);
                    b += static_cast<int>((pixel >> 16) & 255u);
                }
            }
            const size_t uv = y_bytes + static_cast<size_t>(y / 2) * width + x;
            image.plane[uv] = static_cast<uint8_t>(bt601_cb(r / 4, g / 4, b / 4));
            image.plane[uv + 1] = static_cast<uint8_t>(bt601_cr(r / 4, g / 4, b / 4));
        }
    }
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const int luma = image.plane[static_cast<size_t>(y) * width + x];
            const size_t uv = y_bytes + static_cast<size_t>(y / 2) * width + (x & ~1u);
            image.reconstructed[static_cast<size_t>(y) * width + x] =
                bt601_rgb(luma, image.plane[uv], image.plane[uv + 1]);
        }
    }
    image.conversion_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    image.packed_bytes = static_cast<uint64_t>(image.plane.size());
    image.mse = rgb_mse(rgba, image.reconstructed);
    image.psnr_db = rgb_psnr(image.mse);
    return image;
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
    const Nv12Image yuv = convert_nv12(rgba, width, height);
    nv12.conversion_ms = yuv.conversion_ms;
    nv12.packed_bytes = yuv.packed_bytes;
    nv12.mse = yuv.mse;
    nv12.psnr_db = yuv.psnr_db;
    nv12.exact = yuv.mse == 0;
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
    for (auto& row : rows) {
        if (row.psnr_db == 0) row.psnr_db = rgb_psnr(row.mse);
    }
    return rows;
}

}  // namespace opensli
