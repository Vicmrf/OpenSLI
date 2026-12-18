#pragma once
#include "presentation_policy.hpp"
#include "../net/session.hpp"
#include "../transport/link.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace opensli {

// Labels that sit beside the backend evidence enum. PendingPhysical is not hardware-tested.
enum class ClaimState {
    Simulated,
    Detected,
    Activated,
    Verified,
    HardwareTested,
    Unsupported,
    PendingPhysical
};

enum class WorkClass { Presentation, Interactive, Service, Inference, Background, Batch };

enum class PlaceResult { Local, Remote, Rejected };

struct SimAdapter {
    int id = 0;
    std::string name;
    uint64_t memory_bytes = 0;
    uint64_t used_bytes = 0;
    double exec_scale = 1;
    bool simulated = true;
    bool physical = false;
};

struct CostParts {
    double input_ms = 0;
    double queue_ms = 0;
    double exec_ms = 0;
    double output_ms = 0;
    double sync_ms = 0;
    double composite_ms = 0;
    double margin_ms = 0;
    double total() const {
        return input_ms + queue_ms + exec_ms + output_ms + sync_ms + composite_ms + margin_ms;
    }
};

struct WorkItem {
    int id = 0;
    WorkClass kind = WorkClass::Batch;
    double deadline_ms = 0;
    double ready_ms = 0;
    uint64_t bytes = 0;
    int home = 0;
    bool eligible_to_move = false;
    CostParts local;
    CostParts remote;
};

struct PlaceDecision {
    PlaceResult where = PlaceResult::Rejected;
    ClaimState claim = ClaimState::Simulated;
    int adapter = 0;
    std::string reason;
};

inline int work_rank(WorkClass kind, double age_ms, double starve_ms) {
    int rank = static_cast<int>(kind);
    if (kind != WorkClass::Presentation && age_ms >= starve_ms && rank > 1) --rank;
    return rank;
}

inline void order_work(std::vector<WorkItem>& items, double now_ms, double starve_ms) {
    std::sort(items.begin(), items.end(), [&](const WorkItem& left, const WorkItem& right) {
        const int left_rank = work_rank(left.kind, now_ms - left.ready_ms, starve_ms);
        const int right_rank = work_rank(right.kind, now_ms - right.ready_ms, starve_ms);
        if (left_rank != right_rank) return left_rank < right_rank;
        if (left.deadline_ms != right.deadline_ms) return left.deadline_ms < right.deadline_ms;
        return left.id < right.id;
    });
}

inline bool cost_parts_ok(const CostParts& cost) {
    const double parts[] = {cost.input_ms, cost.queue_ms, cost.exec_ms, cost.output_ms, cost.sync_ms, cost.composite_ms, cost.margin_ms};
    for (double part : parts) {
        if (!std::isfinite(part) || part < 0) return false;
    }
    return true;
}

// Execution scale applies only to GPU execution. Transfer, queue, sync,
// compositing and margin stay at their measured values. The deadline is absolute.
inline double remote_prediction(const CostParts& cost, double exec_scale) {
    return cost.input_ms + cost.queue_ms + cost.exec_ms * exec_scale + cost.output_ms + cost.sync_ms + cost.composite_ms +
           cost.margin_ms;
}

// Presentation stays on its home adapter. A remote placement needs the existing
// 5% advantage and a total that still meets the deadline. Results are simulated
// unless the caller has a physical measurement, which this function never invents.
inline PlaceDecision place_work(const WorkItem& item, const SimAdapter& remote, double now_ms) {
    PlaceDecision decision;
    decision.claim = ClaimState::Simulated;
    decision.adapter = item.home;
    if (!std::isfinite(now_ms) || now_ms < 0 || !std::isfinite(item.ready_ms) || item.ready_ms < 0 ||
        !std::isfinite(item.deadline_ms) || item.deadline_ms < item.ready_ms || !std::isfinite(remote.exec_scale) ||
        remote.exec_scale <= 0 || !cost_parts_ok(item.local) || !cost_parts_ok(item.remote)) {
        decision.where = PlaceResult::Rejected;
        decision.reason = "invalid timestamp or cost";
        return decision;
    }
    if (item.kind == WorkClass::Presentation || !item.eligible_to_move || (!remote.simulated && !remote.physical)) {
        decision.where = PlaceResult::Local;
        decision.reason = "presentation and unmeasured adapters stay local";
        return decision;
    }
    const double start_ms = now_ms > item.ready_ms ? now_ms : item.ready_ms;
    const double predicted = remote_prediction(item.remote, remote.exec_scale);
    if (!std::isfinite(predicted) || predicted < 0 || start_ms + predicted > item.deadline_ms) {
        decision.where = PlaceResult::Local;
        decision.reason = "remote prediction misses the deadline";
        return decision;
    }
    if (!offload_has_advantage(predicted, item.local.total())) {
        decision.where = PlaceResult::Local;
        decision.reason = "remote cost has no measured 5 percent advantage";
        return decision;
    }
    if (remote.used_bytes > remote.memory_bytes || item.bytes > remote.memory_bytes - remote.used_bytes) {
        decision.where = PlaceResult::Local;
        decision.reason = "remote memory domain cannot hold the working set";
        return decision;
    }
    decision.where = PlaceResult::Remote;
    decision.adapter = remote.id;
    decision.reason = "simulated remote placement";
    if (!remote.physical) decision.claim = ClaimState::Simulated;
    return decision;
}

struct Resident {
    int id = 0;
    int owner = -1;
    uint64_t bytes = 0;
    int version = 0;
    bool dirty = false;
    bool pinned = false;
};

// Independent memory domains. Bytes are not added together into one pool.
class Residency {
public:
    explicit Residency(std::vector<SimAdapter> adapters) : adapters_(std::move(adapters)) {}

    bool allocate(int resource, int adapter, uint64_t bytes, bool pinned) {
        SimAdapter* domain = find(adapter);
        if (!domain || bytes == 0 || domain->used_bytes > domain->memory_bytes || bytes > domain->memory_bytes - domain->used_bytes) return false;
        if (find_resource(resource)) return false;
        domain->used_bytes += bytes;
        resources_.push_back(Resident{resource, adapter, bytes, 1, false, pinned});
        return true;
    }

    bool evict(int adapter, uint64_t bytes) {
        SimAdapter* domain = find(adapter);
        if (!domain) return false;
        for (auto it = resources_.begin(); it != resources_.end() && bytes > 0; ) {
            if (it->owner == adapter && !it->pinned && !it->dirty) {
                domain->used_bytes = it->bytes >= domain->used_bytes ? 0 : domain->used_bytes - it->bytes;
                bytes = it->bytes >= bytes ? 0 : bytes - it->bytes;
                it = resources_.erase(it);
            } else {
                ++it;
            }
        }
        return bytes == 0;
    }

    bool write(int resource) {
        Resident* item = find_resource(resource);
        if (!item) return false;
        item->dirty = true;
        ++item->version;
        return true;
    }

    uint64_t used(int adapter) const {
        const SimAdapter* domain = find_const(adapter);
        return domain ? domain->used_bytes : 0;
    }

    uint64_t pooled() const { return 0; }

private:
    SimAdapter* find(int id) {
        for (auto& adapter : adapters_) if (adapter.id == id) return &adapter;
        return nullptr;
    }
    const SimAdapter* find_const(int id) const {
        for (const auto& adapter : adapters_) if (adapter.id == id) return &adapter;
        return nullptr;
    }
    Resident* find_resource(int id) {
        for (auto& item : resources_) if (item.id == id) return &item;
        return nullptr;
    }
    std::vector<SimAdapter> adapters_;
    std::vector<Resident> resources_;
};

struct ProfileKey {
    std::string app;
    std::string version;
    std::string gpu;
    std::string driver;
    std::string connection;
    int width = 0;
    int height = 0;
};

struct ProfileRow {
    ProfileKey key;
    std::string strategy;
    bool stale = false;
};

class ProfileBook {
public:
    void store(ProfileRow row) { rows_.push_back(std::move(row)); }

    int invalidate(const ProfileKey& now) {
        int count = 0;
        for (auto& row : rows_) {
            const bool changed = row.key.gpu != now.gpu || row.key.driver != now.driver || row.key.connection != now.connection ||
                                 row.key.width != now.width || row.key.height != now.height || row.key.version != now.version;
            if (row.key.app == now.app && changed && !row.stale) {
                row.stale = true;
                ++count;
            }
        }
        return count;
    }

    bool recommend(const std::string& app, std::string& strategy) const {
        for (auto it = rows_.rbegin(); it != rows_.rend(); ++it) {
            if (it->key.app == app && !it->stale) {
                strategy = it->strategy;
                return true;
            }
        }
        return false;
    }

private:
    std::vector<ProfileRow> rows_;
};

enum class PresentTopology { LocalPrimary, SecondaryPresents, ReturnToPrimary };

struct TopologyChoice {
    bool allowed = false;
    ClaimState claim = ClaimState::PendingPhysical;
    std::string reason;
};

inline TopologyChoice choose_topology(PresentTopology topology, bool second_physical, bool simulated_pair) {
    TopologyChoice choice;
    if (topology == PresentTopology::LocalPrimary) {
        choice.allowed = true;
        choice.claim = second_physical || !simulated_pair ? ClaimState::Detected : ClaimState::Simulated;
        choice.reason = "primary renders and presents locally";
        return choice;
    }
    if (!second_physical) {
        choice.allowed = false;
        choice.claim = ClaimState::PendingPhysical;
        choice.reason = "the secondary adapter is not connected";
        return choice;
    }
    if (simulated_pair) {
        choice.allowed = true;
        choice.claim = ClaimState::Simulated;
        choice.reason = "simulated second adapter; not a hardware route";
        return choice;
    }
    choice.allowed = false;
    choice.claim = ClaimState::PendingPhysical;
    choice.reason = "the physical route has not been measured";
    return choice;
}

struct GraphNode {
    int id = 0;
    std::vector<int> deps;
    WorkClass kind = WorkClass::Batch;
    bool done = false;
    bool cancelled = false;
    int queue = 0;
};

class AsyncGraph {
public:
    explicit AsyncGraph(int queues, int bound) : queues_(queues), bound_(bound) {
        if (queues < 1 || bound < 1) throw std::invalid_argument("invalid graph");
    }

    bool submit(GraphNode node) {
        if (node.done || node.cancelled) return false;
        reclaim();
        if (inflight_ >= bound_ || static_cast<int>(nodes_.size()) >= bound_) return false;
        if (node.queue < 0 || node.queue >= queues_) return false;
        for (const auto& existing : nodes_) if (existing.id == node.id) return false;
        for (int dep : node.deps) {
            if (dep == node.id || !find(dep)) return false;
            std::vector<int> seen;
            if (reaches(dep, node.id, seen)) return false;
        }
        nodes_.push_back(std::move(node));
        ++inflight_;
        return true;
    }

    std::vector<int> ready() const {
        std::vector<int> ids;
        for (const auto& node : nodes_) {
            if (node.done || node.cancelled || blocked(node)) continue;
            ids.push_back(node.id);
        }
        std::sort(ids.begin(), ids.end(), [&](int a, int b) {
            const GraphNode* left = find(a);
            const GraphNode* right = find(b);
            if (left->kind != right->kind) return static_cast<int>(left->kind) < static_cast<int>(right->kind);
            return left->id < right->id;
        });
        return ids;
    }

    bool complete(int id) {
        GraphNode* node = find_mut(id);
        if (!node || node->cancelled || node->done || blocked(*node)) return false;
        node->done = true;
        if (inflight_ > 0) --inflight_;
        reclaim();
        return true;
    }

    int cancel(int id) {
        int count = 0;
        std::vector<int> pending{id};
        while (!pending.empty()) {
            const int current = pending.back();
            pending.pop_back();
            GraphNode* node = find_mut(current);
            if (!node || node->cancelled || node->done) continue;
            node->cancelled = true;
            if (inflight_ > 0) --inflight_;
            ++count;
            for (const auto& other : nodes_) {
                for (int dep : other.deps) if (dep == current) pending.push_back(other.id);
            }
        }
        reclaim();
        return count;
    }

    // Moves one ready eligible node from a busier queue. Presentation and blocked nodes stay put.
    bool steal(int from, int to) {
        if (from == to || from < 0 || to < 0 || from >= queues_ || to >= queues_) return false;
        int from_count = 0;
        int to_count = 0;
        GraphNode* candidate = nullptr;
        for (auto& node : nodes_) {
            if (node.done || node.cancelled) continue;
            if (node.queue == from) ++from_count;
            if (node.queue == to) ++to_count;
            if (node.queue == from && !candidate && !blocked(node) && node.kind != WorkClass::Presentation &&
                node.kind != WorkClass::Interactive)
                candidate = &node;
        }
        if (!candidate || from_count <= to_count) return false;
        candidate->queue = to;
        return true;
    }

    int inflight() const { return inflight_; }
    int retained() const { return static_cast<int>(nodes_.size()); }

private:
    const GraphNode* find(int id) const {
        for (const auto& node : nodes_) if (node.id == id) return &node;
        return nullptr;
    }
    GraphNode* find_mut(int id) {
        for (auto& node : nodes_) if (node.id == id) return &node;
        return nullptr;
    }
    bool blocked(const GraphNode& node) const {
        for (int dep : node.deps) {
            const GraphNode* other = find(dep);
            if (!other || !other->done || other->cancelled) return true;
        }
        return false;
    }
    bool reaches(int from, int target, std::vector<int>& seen) const {
        if (from == target) return true;
        if (std::find(seen.begin(), seen.end(), from) != seen.end()) return false;
        seen.push_back(from);
        const GraphNode* node = find(from);
        if (!node) return false;
        for (int dep : node->deps) {
            if (reaches(dep, target, seen)) return true;
        }
        return false;
    }
    bool referenced(int id) const {
        for (const auto& node : nodes_) {
            for (int dep : node.deps) if (dep == id) return true;
        }
        return false;
    }
    void reclaim() {
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto it = nodes_.begin(); it != nodes_.end();) {
                if ((it->done || it->cancelled) && !referenced(it->id)) {
                    it = nodes_.erase(it);
                    changed = true;
                } else {
                    ++it;
                }
            }
        }
    }
    int queues_ = 1;
    int bound_ = 1;
    int inflight_ = 0;
    std::vector<GraphNode> nodes_;
};

}  // namespace opensli
