#pragma once
#include "present.hpp"
#include "../runtime/scene.hpp"
#include "../transport/bandwidth.hpp"
#include "../transport/commission.hpp"
#include "../transport/dirty.hpp"
#include "../transport/identity.hpp"
#include "../transport/link.hpp"
#include "../transport/stock_nvidia.hpp"
#include <atomic>
#include <string>
#include <functional>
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

struct LadderRow {
    uint64_t bytes = 0;
    bool a_to_b = true;
    bool integrity = false;
    bool has_time = false;
    bool same_adapter = true;
    bool peer = false;
    bool frame_payload = false;
    Evidence evidence = Evidence::Unknown;
    int samples = 0;
    double median_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    double end_median_ms = 0;
    double end_p95_ms = 0;
    double end_p99_ms = 0;
};

struct LadderReport {
    std::string error;
    bool same_adapter = true;
    int source_index = 0;
    int destination_index = 0;
    std::string source_pci;
    std::string destination_pci;
    std::vector<LadderRow> rows;
};

// Staged copies between the selected adapters. Identity is PCI plus UUID, not a second vendor filter.
// This is not a peer or USB4 measurement.
LadderReport measure_staged_ladder(const ListedAdapter& source, const ListedAdapter& destination);
std::string format_ladder(const LadderReport& report);
CommissionMode collect_commission_mode(const std::vector<ListedAdapter>& listed);

struct OverlapReport {
    std::string error;
    std::string note;
    bool same_adapter = false;
    bool peer = false;
    bool integrity = false;
    double wall_ms = 0;
    double serial_wall_ms = 0;
    double forward_ms = 0;
    double reverse_ms = 0;
    double forward_begin_ns = 0;
    double forward_end_ns = 0;
    double reverse_begin_ns = 0;
    double reverse_end_ns = 0;
    double overlap_percent = -1;
    double serial_overlap_percent = -1;
    double source_overlap_percent = -1;
    double source_overlap_p95 = -1;
    double dest_overlap_p95 = -1;
    double source_forward_begin_ns = 0;
    double source_forward_end_ns = 0;
    double source_reverse_begin_ns = 0;
    double source_reverse_end_ns = 0;
    double uncertainty_ns = 0;
    int trials = 0;
    int source_above_uncertainty = 0;
    int dest_above_uncertainty = 0;
    Evidence evidence = Evidence::Unknown;
};

struct PhaseReport {
    std::string error;
    std::string pci;
    std::string label;
    uint64_t bytes = 0;
    bool same_adapter = false;
    bool parts_sum = false;
    int samples = 0;
    double readback_p50 = 0, readback_p95 = 0, readback_p99 = 0;
    double copy_p50 = 0, copy_p95 = 0, copy_p99 = 0;
    double upload_p50 = 0, upload_p95 = 0, upload_p99 = 0;
    double transfer_p50 = 0, transfer_p95 = 0, transfer_p99 = 0;
    double validation_p50 = 0, validation_p95 = 0, validation_p99 = 0;
    Evidence evidence = Evidence::Unknown;
};

struct ClockReport {
    std::string error;
    std::string note;
    bool supported = false;
    double period_ns = 0;
    double device_delta_ns = 0;
    double host_delta_ns = 0;
    uint64_t max_deviation_ns = 0;
};

// Two staged copies on one physical adapter. Overlap comes from timestamp intervals.
// This does not establish peer DMA.
OverlapReport measure_concurrent_copies(const ListedAdapter& adapter);
std::string format_overlap(const OverlapReport& report);
// One hundred staged samples with separate phase percentiles. Pattern fill is excluded.
PhaseReport measure_transfer_phases(const ListedAdapter& adapter, uint32_t width = 256, uint32_t height = 256,
                                    uint64_t bytes = 65536, const char* label = "65536");
std::string format_phases(const PhaseReport& report);

struct FramePhaseSet {
    std::string error;
    std::vector<PhaseReport> frames;
};

// 720p, 1080p, 1440p, and 4K RGBA8 byte counts. Each row is its own 100-sample study.
// The 4K row is a byte count, not an HDR mode.
FramePhaseSet measure_frame_phases(const ListedAdapter& adapter);
std::string format_frame_phases(const FramePhaseSet& set);
// Eight samples of each packed size. Quality is the CPU reconstruction. Not an HDR mode.
BandwidthStudy measure_bandwidth(const ListedAdapter& adapter);
std::string format_bandwidth(const BandwidthStudy& study);

struct DirtyStudy {
    std::string error;
    bool same_adapter = false;
    std::vector<DirtyMetrics> rows;
};

DirtyStudy measure_dirty_tiles(const ListedAdapter& adapter);
std::string format_dirty(const DirtyStudy& study);
// Back-to-back calibrated device and host timestamps, when the device advertises them.
ClockReport measure_clock(const ListedAdapter& adapter);
std::string format_clock(const ClockReport& report);
std::vector<ListedAdapter> list_adapters();
std::vector<ExternalGpuId> vulkan_gpu_ids();
void keep_adapter_busy(const ExternalGpuId& id, std::atomic<bool>& run, std::atomic<bool>& ready);
std::vector<uint32_t> render_primary_frame(uint32_t width, uint32_t height);

struct MatchedPresent {
    PresentPath native_total;
    PresentPath primary_total;
    PresentPath native_present;
    PresentPath primary_post;
    PresentPath primary_present;
    int adapters = 0;
    int predicted_fallback = 0;
    int fallback_after_post = 0;
    int processed_on_time = 0;
    int processed_late = 0;
    int native_late = 0;
    double budget_ms = 0;
    bool helper_post = false;
    std::string helper_detail;
    std::string color;
    std::string mode;
    std::string detail;
    std::vector<uint32_t> primary_frame;
};

PresentPath summarize_times(const std::vector<double>& samples, const std::vector<double>& intervals);

// The callback must finish the upload, present and wait before returning
// the narrower submit-to-present duration. The adapter must match the post device.
using PresentImage = std::function<double(const std::vector<uint32_t>&, const AdapterId&)>;

// Same source and extent, 20 to 60 frames for estimator calibration. Primary post is post.comp on this adapter
// and includes its readback. Helper post is not run. Peer copy stays disabled.
MatchedPresent measure_matched_present(const std::vector<uint32_t>& source, uint32_t width, uint32_t height, int frames, int hz = 120);
std::string format_matched_present(const MatchedPresent& report);

struct BudgetTrace {
    double estimate_ms = 0;
    double final_estimate_ms = 0;
    double transfer_p95_ms = 0;
    double process_p95_ms = 0;
    double present_p95_ms = 0;
    int samples = 0;
    int rejected_estimate = 0;
    int rejected_capacity = 0;
    int rejected_other = 0;
    int content_reject = 0;
    int present_guard = 0;
    int recovery_probes = 0;
    bool recovery_replaced = false;
};

struct MovingScene {
    MatchedPresent cycles;
    BudgetTrace budget_trace;
    int hz = 0;
    int identity_native = 0;
    int identity_post_source = 0;
    int chronological = 0;
    bool order_ok = false;
    bool output_ok = false;
    int mixed_checked = 0;
};

// The same generated frames feed native and primary. Identity counts measured
// frames only. Helper post and peer copy stay disabled.
MovingScene measure_moving_scene(uint32_t width, uint32_t height, int frames, int hz, const PresentImage& present);
MovingScene present_moving_scene(uint32_t width, uint32_t height, int frames, int hz);
std::string format_moving_scene(const MovingScene& scene);

MatchedPresent measure_cycles(const std::vector<uint32_t>& source, uint32_t width, uint32_t height,
                              int frames, double budget_ms, const PresentImage& present);

}  // namespace opensli
