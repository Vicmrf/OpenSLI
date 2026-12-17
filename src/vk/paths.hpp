#pragma once
#include "present.hpp"
#include <string>
#include <cstdint>
#include <vector>

namespace opensli {

struct PathMeasurement {
    std::string name;
    uint64_t bytes = 0;
    std::string direction;
    uint32_t pattern = 0;
    int samples = 0;
    uint32_t peak_in_flight = 0;
    bool supported = false;
    bool integrity = false;
    bool has_time = false;
    bool same_adapter = false;
    double median_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    std::string detail;
};

struct DeviceRecord {
    int index = 0;
    std::string name;
    std::string vendor;
    std::string kind;
    uint64_t local_bytes = 0;
    bool hardware = false;
    uint32_t api_major = 0;
    uint32_t api_minor = 0;
    bool host_import = false;
    bool external_win32 = false;
};

struct TransportReport {
    uint32_t limit = 0;
    std::vector<DeviceRecord> devices;
    std::vector<PathMeasurement> paths;
    std::string error;
};

TransportReport measure_transports(uint32_t limit = 2, bool same_adapter_test = false);
std::string format_transport_report(const TransportReport& report);
std::vector<uint32_t> render_primary_frame(uint32_t width, uint32_t height);

struct MatchedPresent {
    PresentPath native_present;
    PresentPath primary_post;
    PresentPath primary_present;
    int adapters = 0;
    bool helper_post = false;
    std::string helper_detail;
    std::string color;
    std::string mode;
    std::string detail;
    std::vector<uint32_t> primary_frame;
};

// Same source, same extent, same frame count. Primary post is post.comp on this adapter
// and includes its readback. Helper post is not run. Peer copy stays disabled.
MatchedPresent measure_matched_present(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames);
std::string format_matched_present(const MatchedPresent& report);

struct PrimaryPost {
    int adapters = 0;
    std::vector<uint32_t> pixels;
    std::vector<double> samples;
    std::vector<double> intervals;
};

// post.comp sharpen on one adapter. Each sample includes the readback.
PrimaryPost repeat_primary_post(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames);

}  // namespace opensli
