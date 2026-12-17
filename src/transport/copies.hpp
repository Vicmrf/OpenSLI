#pragma once
#include "../bridge.hpp"
#include "window.hpp"
#include <array>

namespace opensli {

// One endpoint per slot and logical device. Command pools and queues stay
// owned by Device. Only the caller thread submits or resets commands.
class CopyEndpoint {
    Device& device;
    VkCommandBuffer cmd{};
    VkFence fence{};
    bool pending = false;

public:
    Buffer local{}, stage{}, upload{};
    explicit CopyEndpoint(Device& d) : device(d) {}
    CopyEndpoint(const CopyEndpoint&) = delete;
    void init(bool need_stage) {
        device.alloc(local, false);
        if (need_stage) device.alloc(stage, true);
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = device.pool;
        info.commandBufferCount = 1;
        info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        VK(vkAllocateCommandBuffers(device.d, &info, &cmd));
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK(vkCreateFence(device.d, &fc, nullptr, &fence));
    }
    VkCommandBuffer begin() {
        if (pending) throw logic_error("copy slot is still busy");
        VK(vkResetFences(device.d, 1, &fence));
        VK(vkResetCommandBuffer(cmd, 0));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK(vkBeginCommandBuffer(cmd, &info));
        return cmd;
    }
    void submit() {
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount = 1;
        info.pCommandBuffers = &cmd;
        VK(vkQueueSubmit(device.q, 1, &info, fence));
        pending = true;
    }
    void wait() {
        if (!pending) throw logic_error("missing copy submission");
        VK(vkWaitForFences(device.d, 1, &fence, VK_TRUE, 30000000000ull));
        pending = false;
    }
    ~CopyEndpoint() {
        // Also drain submissions left by an exception in a different slot.
        if (pending) vkDeviceWaitIdle(device.d);
        if (cmd) vkFreeCommandBuffers(device.d, device.pool, 1, &cmd);
        vkDestroyFence(device.d, fence, nullptr);
        upload.release(device.d);
        stage.release(device.d);
        local.release(device.d);
    }
};

struct SplitSample {
    double transfer_ms = 0;
    double end_ms = 0;
};

class CopySlot {
    // Member order keeps all imported allocations alive through endpoint cleanup.
    SharedTransfer imported;
    CopyEndpoint source, destination;
    const VkDeviceSize capacity;
    Device& target;
    bool shared;
    Clock::time_point start;
    static void barrier(VkCommandBuffer cmd, bool to_host) {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = to_host ? VK_ACCESS_HOST_READ_BIT : VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
            to_host ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 1, &b, 0, nullptr, 0, nullptr);
    }

public:
    CopySlot(Device& dst, Device& src, bool use_shared)
        : imported(dst, src), source(src), destination(dst), capacity(dst.bytes),
          target(dst), shared(use_shared) {}
    void init() {
        source.init(!shared);
        destination.init(true);
        if (shared) imported.open();
        else target.alloc(destination.upload, true);
    }
    void launch(VkDeviceSize bytes, U sequence) {
        const VkBufferCopy region{0, 0, bytes};
        auto cmd = source.begin();
        vkCmdFillBuffer(cmd, source.local.b, 0, bytes, kTransportPattern ^ sequence);
        barrier(cmd, false);
        vkCmdCopyBuffer(cmd, source.local.b, shared ? imported.source() : source.stage.b, 1, &region);
        barrier(cmd, true);
        start = Clock::now();
        source.submit();
    }
    void forward(VkDeviceSize bytes) {
        source.wait();
        if (!shared) memcpy(destination.upload.ptr, source.stage.ptr, bytes);
        auto cmd = destination.begin();
        const VkBufferCopy region{0, 0, bytes}, full{0, 0, capacity};
        if (bytes < capacity) vkCmdFillBuffer(cmd, destination.local.b, bytes, capacity - bytes, 0);
        vkCmdCopyBuffer(cmd, shared ? imported.destination() : destination.upload.b, destination.local.b, 1, &region);
        barrier(cmd, false);
        vkCmdCopyBuffer(cmd, destination.local.b, destination.stage.b, 1, &full);
        barrier(cmd, true);
        destination.submit();
    }
    double retire(VkDeviceSize bytes, U sequence) {
        destination.wait();
        const double ms = elapsed(start);
        if (!copied_words_match(static_cast<const U*>(destination.stage.ptr),
                                capacity / 4, bytes, kTransportPattern ^ sequence))
            throw runtime_error("Transfer integrity failure at copy " + to_string(sequence));
        return ms;
    }
    // Transfer time stops when the payload is in device memory. The following
    // readback is validation time and is not included in transfer_ms.
    SplitSample split(VkDeviceSize bytes, U sequence) {
        const VkBufferCopy region{0, 0, bytes};
        auto prepare = source.begin();
        vkCmdFillBuffer(prepare, source.local.b, 0, bytes, kTransportPattern ^ sequence);
        barrier(prepare, false);
        vkCmdCopyBuffer(prepare, source.local.b, shared ? imported.source() : source.stage.b, 1, &region);
        barrier(prepare, true);
        source.submit();
        source.wait();
        if (bytes < capacity) {
            auto clear = destination.begin();
            vkCmdFillBuffer(clear, destination.local.b, bytes, capacity - bytes, 0);
            barrier(clear, false);
            destination.submit();
            destination.wait();
        }
        const auto origin = Clock::now();
        if (!shared) memcpy(destination.upload.ptr, source.stage.ptr, static_cast<size_t>(bytes));
        auto payload = destination.begin();
        vkCmdCopyBuffer(payload, shared ? imported.destination() : destination.upload.b, destination.local.b, 1, &region);
        barrier(payload, false);
        destination.submit();
        destination.wait();
        const double transfer_ms = elapsed(origin);
        auto check = destination.begin();
        const VkBufferCopy full{0, 0, capacity};
        vkCmdCopyBuffer(check, destination.local.b, destination.stage.b, 1, &full);
        barrier(check, true);
        destination.submit();
        destination.wait();
        if (!copied_words_match(static_cast<const U*>(destination.stage.ptr),
                                capacity / 4, bytes, kTransportPattern ^ sequence))
            throw runtime_error("Transfer integrity failure at copy " + to_string(sequence));
        return {transfer_ms, elapsed(origin)};
    }
};

struct CopyTiming {
    bool ok = false;
    U peak = 0;
    int samples = 0;
    double median_ms = 0, p95_ms = 0, p99_ms = 0;
};

struct SplitTiming {
    bool ok = false;
    int samples = 0;
    double transfer_median_ms = 0, transfer_p95_ms = 0, transfer_p99_ms = 0;
    double end_median_ms = 0, end_p95_ms = 0, end_p99_ms = 0;
};

class CopyProbe {
    array<unique_ptr<CopySlot>, max_copies> slots;
    U limit;
    VkDeviceSize capacity;
public:
    CopyProbe(Device& dst, Device& src, bool shared, U depth)
        : limit(depth), capacity(dst.bytes) {
        if (!depth || depth > max_copies || src.bytes != capacity || src.d == dst.d)
            throw invalid_argument("invalid transport probe");
        for (U i = 0; i < limit; ++i) {
            slots[i] = make_unique<CopySlot>(dst, src, shared);
            slots[i]->init();
        }
    }
    CopyTiming run(VkDeviceSize bytes, U samples) {
        if (!bytes || bytes > capacity || bytes % 4 || !samples || samples > 10000)
            throw invalid_argument("invalid transport sample size or count");
        Stats stats;
        stats.ms.reserve(samples);
        // Drain warmups before starting the measured window. Keep one sequence
        // across both phases and publish only once every result has passed.
        auto phase = [&](U count, U offset) {
            return copy_window(limit, count,
                [&](U i, U n) { slots[i]->launch(bytes, offset + n); },
                [&](U i, U) { slots[i]->forward(bytes); },
                [&](U i, U n) {
                    const double ms = slots[i]->retire(bytes, offset + n);
                    if (offset) stats.ms.push_back(ms);
                });
        };
        phase(2, 0);
        const U peak = phase(samples, 2);
        return {true, peak, int(samples), stats.med(), stats.tail(), stats.percentile(.99)};
    }
    SplitTiming run_split(VkDeviceSize bytes, U samples) {
        if (!bytes || bytes > capacity || bytes % 4 || !samples || samples > 10000)
            throw invalid_argument("invalid transport sample size or count");
        Stats transfer, end;
        auto once = [&](U count, U offset) {
            for (U n = 0; n < count; ++n) {
                const SplitSample sample = slots[n % limit]->split(bytes, offset + n);
                if (offset) {
                    transfer.ms.push_back(sample.transfer_ms);
                    end.ms.push_back(sample.end_ms);
                }
            }
        };
        once(2, 0);
        once(samples, 2);
        return {true, int(samples), transfer.med(), transfer.tail(), transfer.percentile(.99),
                end.med(), end.tail(), end.percentile(.99)};
    }
    // One measured copy. Pattern fill and tail clear stay outside transfer_ms.
    SplitSample once(VkDeviceSize bytes, U sequence) {
        if (!bytes || bytes > capacity || bytes % 4) throw invalid_argument("invalid transport sample size or count");
        return slots[0]->split(bytes, sequence);
    }
};

} // namespace opensli
