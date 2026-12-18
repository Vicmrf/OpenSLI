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
    VkQueryPool stamps = VK_NULL_HANDLE;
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
    void enable_stamps() {
        if (stamps) return;
        if (!device.a.timestampBits) throw runtime_error("the queue has no timestamps");
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = 2;
        VK(vkCreateQueryPool(device.d, &info, nullptr, &stamps));
    }
    void mark(VkCommandBuffer command, uint32_t query) {
        if (!stamps) return;
        if (query == 0) vkCmdResetQueryPool(command, stamps, 0, 2);
        vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TRANSFER_BIT, stamps, query);
    }
    bool read_stamps(uint64_t& begin, uint64_t& end) const {
        if (!stamps) return false;
        uint64_t ticks[2]{};
        if (vkGetQueryPoolResults(device.d, stamps, 0, 2, sizeof(ticks), ticks, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS)
            return false;
        begin = ticks[0];
        end = ticks[1];
        return end > begin;
    }
    ~CopyEndpoint() {
        // Also drain submissions left by an exception in a different slot.
        if (pending) vkDeviceWaitIdle(device.d);
        if (cmd) vkFreeCommandBuffers(device.d, device.pool, 1, &cmd);
        if (stamps) vkDestroyQueryPool(device.d, stamps, nullptr);
        vkDestroyFence(device.d, fence, nullptr);
        upload.release(device.d);
        stage.release(device.d);
        local.release(device.d);
    }
};

struct SplitSample {
    double readback_ms = 0;
    double copy_ms = 0;
    double upload_ms = 0;
    double transfer_ms = 0;
    double validation_ms = 0;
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
    void enable_stamps() {
        source.enable_stamps();
        destination.enable_stamps();
    }
    bool read_source_stamps(uint64_t& begin, uint64_t& end) const { return source.read_stamps(begin, end); }
    bool read_destination_stamps(uint64_t& begin, uint64_t& end) const { return destination.read_stamps(begin, end); }
    bool read_stamps(uint64_t& begin, uint64_t& end) const { return read_destination_stamps(begin, end); }
    // Pattern fill and tail clear are untimed. The five clocks are source readback,
    // host memcpy, destination upload, their sum, and validation readback.
    SplitSample split(VkDeviceSize bytes, U sequence) {
        const VkBufferCopy region{0, 0, bytes};
        auto fill = source.begin();
        vkCmdFillBuffer(fill, source.local.b, 0, bytes, kTransportPattern ^ sequence);
        barrier(fill, false);
        source.submit();
        source.wait();
        if (bytes < capacity) {
            auto clear = destination.begin();
            vkCmdFillBuffer(clear, destination.local.b, bytes, capacity - bytes, 0);
            barrier(clear, false);
            destination.submit();
            destination.wait();
        }
        SplitSample sample;
        const auto readback_origin = Clock::now();
        auto readback = source.begin();
        source.mark(readback, 0);
        vkCmdCopyBuffer(readback, source.local.b, shared ? imported.source() : source.stage.b, 1, &region);
        barrier(readback, true);
        source.mark(readback, 1);
        source.submit();
        source.wait();
        sample.readback_ms = elapsed(readback_origin);
        const auto copy_origin = Clock::now();
        if (!shared) memcpy(destination.upload.ptr, source.stage.ptr, static_cast<size_t>(bytes));
        sample.copy_ms = elapsed(copy_origin);
        const auto upload_origin = Clock::now();
        auto payload = destination.begin();
        destination.mark(payload, 0);
        vkCmdCopyBuffer(payload, shared ? imported.destination() : destination.upload.b, destination.local.b, 1, &region);
        barrier(payload, false);
        destination.mark(payload, 1);
        destination.submit();
        destination.wait();
        sample.upload_ms = elapsed(upload_origin);
        sample.transfer_ms = sample.readback_ms + sample.copy_ms + sample.upload_ms;
        const auto validation_origin = Clock::now();
        auto check = destination.begin();
        const VkBufferCopy full{0, 0, capacity};
        vkCmdCopyBuffer(check, destination.local.b, destination.stage.b, 1, &full);
        barrier(check, true);
        destination.submit();
        destination.wait();
        if (!copied_words_match(static_cast<const U*>(destination.stage.ptr),
                                capacity / 4, bytes, kTransportPattern ^ sequence))
            throw runtime_error("Transfer integrity failure at copy " + to_string(sequence));
        sample.validation_ms = elapsed(validation_origin);
        sample.end_ms = sample.transfer_ms + sample.validation_ms;
        return sample;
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

struct PhaseTiming {
    bool ok = false;
    bool parts_sum = false;
    int samples = 0;
    double readback_p50 = 0, readback_p95 = 0, readback_p99 = 0;
    double copy_p50 = 0, copy_p95 = 0, copy_p99 = 0;
    double upload_p50 = 0, upload_p95 = 0, upload_p99 = 0;
    double transfer_p50 = 0, transfer_p95 = 0, transfer_p99 = 0;
    double validation_p50 = 0, validation_p95 = 0, validation_p99 = 0;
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
    PhaseTiming run_phases(VkDeviceSize bytes, U samples) {
        if (!bytes || bytes > capacity || bytes % 4 || !samples || samples > 10000)
            throw invalid_argument("invalid transport sample size or count");
        Stats readback, copy, upload, transfer, validation;
        bool summed = true;
        auto once = [&](U count, U offset) {
            for (U n = 0; n < count; ++n) {
                const SplitSample sample = slots[n % limit]->split(bytes, offset + n);
                if (!offset) continue;
                const double sum = sample.readback_ms + sample.copy_ms + sample.upload_ms;
                if (!(sample.readback_ms >= 0 && sample.copy_ms >= 0 && sample.upload_ms >= 0 && sample.validation_ms > 0) ||
                    std::fabs(sample.transfer_ms - sum) > 1e-9 || std::fabs(sample.end_ms - (sum + sample.validation_ms)) > 1e-9)
                    summed = false;
                readback.ms.push_back(sample.readback_ms);
                copy.ms.push_back(sample.copy_ms);
                upload.ms.push_back(sample.upload_ms);
                transfer.ms.push_back(sample.transfer_ms);
                validation.ms.push_back(sample.validation_ms);
            }
        };
        once(2, 0);
        once(samples, 2);
        PhaseTiming timing;
        timing.ok = summed && readback.ms.size() == samples;
        timing.parts_sum = summed;
        timing.samples = int(samples);
        timing.readback_p50 = readback.med();
        timing.readback_p95 = readback.tail();
        timing.readback_p99 = readback.percentile(.99);
        timing.copy_p50 = copy.med();
        timing.copy_p95 = copy.tail();
        timing.copy_p99 = copy.percentile(.99);
        timing.upload_p50 = upload.med();
        timing.upload_p95 = upload.tail();
        timing.upload_p99 = upload.percentile(.99);
        timing.transfer_p50 = transfer.med();
        timing.transfer_p95 = transfer.tail();
        timing.transfer_p99 = transfer.percentile(.99);
        timing.validation_p50 = validation.med();
        timing.validation_p95 = validation.tail();
        timing.validation_p99 = validation.percentile(.99);
        return timing;
    }
    void enable_stamps() { slots[0]->enable_stamps(); }
    bool read_stamps(uint64_t& begin, uint64_t& end) const { return slots[0]->read_destination_stamps(begin, end); }
    bool read_source_stamps(uint64_t& begin, uint64_t& end) const { return slots[0]->read_source_stamps(begin, end); }
    // One measured copy. Pattern fill and tail clear stay outside the phase clocks.
    SplitSample once(VkDeviceSize bytes, U sequence) {
        if (!bytes || bytes > capacity || bytes % 4) throw invalid_argument("invalid transport sample size or count");
        return slots[0]->split(bytes, sequence);
    }
};

} // namespace opensli
