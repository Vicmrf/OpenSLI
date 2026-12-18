// Phase 3: matched CPU reference scene. The local path and the replay path
// shade identical deterministic rays and must agree exactly. Per-frame
// timestamps are a logical 120 Hz clock. CPU simulation only: no GPU or
// D3D12 reference was run, and no benchmark average is sent to a Scheduler;
// the replay is warmed only with individual synthetic per-cycle fixtures.
#include "reference_scene.hpp"
#include <iostream>

using namespace lighting_replay;
using namespace lighting_reference;

static int checks = 0;
#define CHECK(x)                                                \
    do {                                                        \
        ++checks;                                               \
        if (!(x)) {                                             \
            std::cerr << "Failed line " << __LINE__ << ": " #x "\n"; \
            return 1;                                           \
        }                                                       \
    } while (false)

int main() {
    Replay replay;
    replay.reset(7);
    replay.set_revision(3);
    for (int i = 0; i < 20; ++i) replay.observe_fixture(0.5, 1, 0.5);  // per-cycle fixtures, not averages

    double previous_start = -1;
    for (int frame = 100; frame < 112; ++frame) {
        const FrameStamp stamp = stamp_for_frame(frame);
        CHECK(stamp.start_ms > previous_start && stamp.deadline_ms > stamp.start_ms);
        previous_start = stamp.start_ms;
        auto request = make_frame_queries(frame, 7, 3, replay.epoch(), 16);
        CHECK(replay.submit(request, stamp.submit_ms, stamp.submit_ms + 100, 5));
        const Reply helper = shade_all(request);
        CHECK(replay.receive(helper, frame + 1, stamp.complete_ms) == Outcome::Ready);
        for (std::size_t i = 0; i < request.count; ++i) {
            const float local = shade(request.entries[i]);  // matched local reference
            const auto published = replay.lookup(request.entries[i].key, frame + 1);
            CHECK(published.has_value() && published->rgb[0] == local);
        }
        CHECK(stamp.complete_ms <= stamp.deadline_ms + 100);
    }

    // Determinism: the same frame regenerates the same rays and shading.
    const auto first = make_frame_queries(105, 7, 3, replay.epoch(), 16);
    const auto second = make_frame_queries(105, 7, 3, replay.epoch(), 16);
    for (std::size_t i = 0; i < first.count; ++i) {
        CHECK(first.entries[i].key == second.entries[i].key && shade(first.entries[i]) == shade(second.entries[i]));
    }

    std::cout << "PASS " << checks << " reference-scene CPU checks. Synthetic only.\n";
    return 0;
}
