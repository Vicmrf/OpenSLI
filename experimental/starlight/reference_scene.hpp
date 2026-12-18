#pragma once
// Matched CPU reference scene for the offline lighting experiment (Phase 3).
// One small static scene, identical deterministic rays for the local and the
// replay ("helper") path. This is a CPU simulation: no GPU, D3D12 device, or
// second adapter is involved, and no timing here is a GPU measurement.
// Per-frame timestamps are a logical 120 Hz clock so the data is repeatable.
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "lighting_replay.hpp"

namespace lighting_reference {

// Unit sphere at (0, 2, 0) occludes the sky for upward rays passing near it.
inline float shade(const lighting_replay::Query& query) {
    const double ox = query.position[0], oy = query.position[1] - 2.0, oz = query.position[2];
    const double m = ox * query.normal[0] + oy * query.normal[1] + oz * query.normal[2];
    const double d = ox * ox + oy * oy + oz * oz;
    return (m < 0 && m * m >= d - 1) ? 0.0f : 1.0f;
}

inline lighting_replay::Reply shade_all(const lighting_replay::Request& request) {
    lighting_replay::Reply reply{};
    reply.frame = request.frame;
    reply.epoch = request.epoch;
    reply.scene = request.scene;
    reply.revision = request.revision;
    reply.count = request.count;
    for (std::size_t i = 0; i < request.count; ++i) {
        const float light = shade(request.entries[i]);
        reply.entries[i] = {request.entries[i].key, {light, light, light}, 1.0f, request.scene};
    }
    return reply;
}

// Deterministic queries: no randomness, same rays for every run and path.
inline lighting_replay::Request make_frame_queries(int frame, std::uint64_t scene, std::uint64_t revision,
                                                   int epoch, std::size_t count) {
    lighting_replay::Request request{};
    request.frame = frame;
    request.epoch = epoch;
    request.scene = scene;
    request.revision = revision;
    request.count = count;
    for (std::size_t i = 0; i < count; ++i) {
        const float x = static_cast<float>(static_cast<int>((i * 37 + static_cast<std::size_t>(frame) * 11) % 16) - 8) * 0.25f;
        const float z = static_cast<float>(static_cast<int>((i * 13 + static_cast<std::size_t>(frame) * 7) % 8) - 4) * 0.25f;
        request.entries[i] = {static_cast<std::uint64_t>(i + 1), {x, 0.0f, z}, {0.0f, 1.0f, 0.0f}};
    }
    return request;
}

struct FrameStamp {
    int frame = -1;
    double start_ms = 0;     // logical frame start
    double deadline_ms = 0;  // start + one 120 Hz interval
    double submit_ms = 0;
    double complete_ms = 0;
};

inline FrameStamp stamp_for_frame(int frame) {
    const double start = frame * (1000.0 / 120.0);
    return FrameStamp{frame, start, start + (1000.0 / 120.0), start, start + 2.0};
}

}  // namespace lighting_reference
