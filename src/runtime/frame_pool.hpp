#pragma once
#include <stdexcept>
#include <vector>

// In-flight frame slots. A slot cannot be reused until its fence is signaled.
// reset() starts a new epoch; an old slot stays unpresentable until it signals,
// and it is never presented under the new epoch.
namespace opensli {

class FramePool {
public:
    explicit FramePool(size_t capacity) : slots_(capacity) {
        if (capacity != 2 && capacity != 3) throw std::invalid_argument("invalid configuration");
    }

    void reset() { epoch_ += 1; }
    int epoch() const { return epoch_; }

    // Returns a slot index, or -1 when every slot is still waiting on a fence.
    int acquire(int frame_id) {
        for (size_t i = 0; i < slots_.size(); ++i) {
            Slot& slot = slots_[i];
            if (slot.in_flight && !slot.signaled) continue;
            slot.in_flight = true;
            slot.signaled = false;
            slot.epoch = epoch_;
            slot.frame_id = frame_id;
            return static_cast<int>(i);
        }
        return -1;
    }

    void signal(int slot) {
        Slot& item = at(slot);
        if (!item.in_flight) throw std::logic_error("signal on an idle slot");
        item.signaled = true;
    }

    bool presentable(int slot) const {
        const Slot& item = at(slot);
        return item.in_flight && item.signaled && item.epoch == epoch_;
    }

    int frame_id(int slot) const { return at(slot).frame_id; }

private:
    struct Slot {
        int epoch = -1;
        int frame_id = -1;
        bool in_flight = false;
        bool signaled = true;
    };

    Slot& at(int slot) {
        if (slot < 0 || static_cast<size_t>(slot) >= slots_.size()) throw std::out_of_range("slot");
        return slots_[static_cast<size_t>(slot)];
    }
    const Slot& at(int slot) const {
        if (slot < 0 || static_cast<size_t>(slot) >= slots_.size()) throw std::out_of_range("slot");
        return slots_[static_cast<size_t>(slot)];
    }

    int epoch_ = 0;
    std::vector<Slot> slots_;
};

}  // namespace opensli
