// Phase 2 regression tests for the offline lighting replay. CPU simulation
// only, single owner thread. The replay is not a thread-safe broker, and
// logical admission is kept separate from physical resource retirement.
#include "lighting_replay.hpp"
#include <cmath>
#include <iostream>
#include <limits>

using namespace lighting_replay;

static int checks = 0;
#define CHECK(x)                                                \
    do {                                                        \
        ++checks;                                               \
        if (!(x)) {                                             \
            std::cerr << "Failed line " << __LINE__ << ": " #x "\n"; \
            return 1;                                           \
        }                                                       \
    } while (false)

static void warm(Replay& replay) {
    for (int i = 0; i < 20; ++i) replay.observe_fixture(0.5, 1, 0.5);
}

static Request make_request(const Replay& replay, int id) {
    Request query{};
    query.scene = 7;
    query.revision = replay.revision();
    query.epoch = replay.epoch();
    query.frame = id;
    query.count = 2;
    query.entries[0] = {23, {0, 0, 0}, {0, 1, 0}};
    query.entries[1] = {42, {2, 0, 0}, {0, 1, 0}};
    return query;
}

static Reply reply_for(const Request& query) {
    Reply reply{};
    reply.frame = query.frame;
    reply.epoch = query.epoch;
    reply.scene = query.scene;
    reply.revision = query.revision;
    reply.count = query.count;
    for (std::size_t i = 0; i < query.count; ++i)
        reply.entries[i] = {query.entries[i].key, {1, 1, 1}, 1.0f, query.scene};
    return reply;
}

int main() {
    // Delayed and out-of-order completions.
    {
        Replay replay;
        replay.reset(7);
        warm(replay);
        auto query = make_request(replay, 10);
        CHECK(replay.submit(query, 0, 10, 5));
        Reply wrong = reply_for(query);
        wrong.frame = 9;  // completion for an earlier frame while 10 is in flight
        CHECK(replay.receive(wrong, 11, 1) == Outcome::Ignore && replay.pending());
        wrong.frame = 11;  // completion for a later frame, also out of order
        CHECK(replay.receive(wrong, 11, 1) == Outcome::Ignore && replay.pending());
        CHECK(replay.receive(reply_for(query), 11, 2) == Outcome::Ready && !replay.pending());
        CHECK(replay.lookup(23, 11).has_value());

        query = make_request(replay, 12);
        CHECK(replay.submit(query, 20, 25, 5));
        // Delayed past the two-frame publication window: local fallback, and
        // the late reply afterwards is ignored rather than published.
        CHECK(replay.poll(15, 22) == Outcome::Local && !replay.pending());
        CHECK(replay.receive(reply_for(query), 15, 22) == Outcome::Ignore);
        CHECK(!replay.lookup(23, 15));
    }

    // Stale material/light revisions.
    {
        Replay replay;
        replay.reset(7);
        warm(replay);
        replay.set_revision(12);
        auto stale = make_request(replay, 20);
        stale.revision = 11;  // built against an older snapshot
        CHECK(!replay.submit(stale, 0, 10, 5) && !replay.pending());
        auto query = make_request(replay, 20);
        CHECK(query.revision == 12 && replay.submit(query, 0, 10, 5));
        Reply old = reply_for(query);
        old.revision = 11;  // helper answered from the stale snapshot
        CHECK(replay.receive(old, 21, 1) == Outcome::Local && !replay.pending());
        CHECK(!replay.lookup(23, 21));
        auto fresh = make_request(replay, 21);
        CHECK(replay.submit(fresh, 2, 12, 5));
        CHECK(replay.receive(reply_for(fresh), 22, 3) == Outcome::Ready);
        CHECK(replay.lookup(42, 22).has_value());
    }

    // Reset before retirement: admission and retirement stay separate.
    {
        Replay replay;
        replay.reset(7);
        warm(replay);
        auto query = make_request(replay, 30);
        CHECK(replay.submit(query, 0, 10, 5));
        replay.reset(7);  // reset while the job is still outstanding
        CHECK(!replay.pending() && replay.retirement_pending());
        CHECK(replay.receive(reply_for(query), 31, 1) == Outcome::Ignore);  // old ticket is dead
        warm(replay);
        auto fresh = make_request(replay, 31);
        // Admission proceeds while retirement is still pending; the owner
        // alone must not reuse the old physical slot until retire().
        CHECK(replay.submit(fresh, 1, 11, 5));
        CHECK(replay.retirement_pending() && replay.retire() && !replay.retirement_pending());
        CHECK(!replay.retire());
        CHECK(replay.receive(reply_for(fresh), 32, 2) == Outcome::Ready);
    }

    // Clock rollback.
    {
        Replay replay;
        replay.reset(7);
        warm(replay);
        auto query = make_request(replay, 40);
        CHECK(replay.submit(query, 10, 20, 5));
        // A completion timestamped before submission is not trusted.
        CHECK(replay.receive(reply_for(query), 41, 9) == Outcome::Local && !replay.pending());
        CHECK(!replay.lookup(23, 41));
        query = make_request(replay, 41);
        CHECK(replay.submit(query, 10, 20, 5));
        CHECK(replay.poll(42, 5) == Outcome::Local && !replay.pending());  // rolled-back poll
    }

    // Bounded queue pressure: one outstanding request, cap on batch size.
    {
        Replay replay;
        replay.reset(7);
        warm(replay);
        auto query = make_request(replay, 50);
        CHECK(replay.submit(query, 0, 10, 5));
        for (int i = 0; i < 8; ++i) CHECK(!replay.submit(make_request(replay, 51 + i), 0, 10, 5));
        CHECK(replay.pending());
        CHECK(replay.receive(reply_for(query), 51, 1) == Outcome::Ready);
        auto next = make_request(replay, 51);
        CHECK(replay.submit(next, 2, 12, 5));  // pressure releases after completion
        auto oversized = make_request(replay, 52);
        oversized.count = capacity + 1;
        CHECK(replay.cancel() == Outcome::Local);
        CHECK(!replay.submit(oversized, 3, 13, 5) && !replay.pending());
    }

    std::cout << "PASS " << checks << " extended CPU checks. Synthetic only.\n";
    return 0;
}
