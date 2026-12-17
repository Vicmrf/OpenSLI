#include "paths.hpp"
#include "../runtime/metadata.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace opensli {
namespace {
#define CHECK(call) do { VkResult status_ = (call); if (status_ != VK_SUCCESS) throw std::runtime_error(std::string(#call) + " returned " + std::to_string(status_)); } while (0)

LRESULT CALLBACK present_window(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_CLOSE) { DestroyWindow(hwnd); return 0; }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

}  // helpers

struct PersistentSwapchain::State {
    uint32_t width = 0;
    uint32_t height = 0;
    HWND hwnd = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t copy_width = 0;
    uint32_t copy_height = 0;
    bool presented_once = false;
    PresentStats stats;

    void destroy() {
        if (device) vkDeviceWaitIdle(device);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (surface && instance) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
        if (hwnd) DestroyWindow(hwnd);
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        fence = VK_NULL_HANDLE;
        pool = VK_NULL_HANDLE;
        swapchain = VK_NULL_HANDLE;
        device = VK_NULL_HANDLE;
        surface = VK_NULL_HANDLE;
        instance = VK_NULL_HANDLE;
        hwnd = nullptr;
        queue = VK_NULL_HANDLE;
        command = VK_NULL_HANDLE;
    }

    void open(uint32_t frame_width, uint32_t frame_height) {
        width = frame_width;
        height = frame_height;
        stats.owner = "primary";
        WNDCLASSW window_class{};
        window_class.lpfnWndProc = present_window;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.lpszClassName = L"OpenSLIPresent";
        RegisterClassW(&window_class);
        RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        hwnd = CreateWindowExW(0, window_class.lpszClassName, L"OpenSLI", WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                nullptr, nullptr, window_class.hInstance, nullptr);
        if (!hwnd) throw std::runtime_error("CreateWindow failed");
        ShowWindow(hwnd, SW_SHOWNA);
        pump();

        const char* instance_extensions[] = {"VK_KHR_surface", "VK_KHR_win32_surface"};
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "OpenSLI";
        app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instance_info.pApplicationInfo = &app;
        instance_info.enabledExtensionCount = 2;
        instance_info.ppEnabledExtensionNames = instance_extensions;
        CHECK(vkCreateInstance(&instance_info, nullptr, &instance));
        uint32_t device_count = 0;
        CHECK(vkEnumeratePhysicalDevices(instance, &device_count, nullptr));
        if (!device_count) throw std::runtime_error("no Vulkan device can present");
        std::vector<VkPhysicalDevice> physical(device_count);
        CHECK(vkEnumeratePhysicalDevices(instance, &device_count, physical.data()));
        VkWin32SurfaceCreateInfoKHR surface_info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surface_info.hinstance = window_class.hInstance;
        surface_info.hwnd = hwnd;
        CHECK(vkCreateWin32SurfaceKHR(instance, &surface_info, nullptr, &surface));

        VkPhysicalDevice chosen = VK_NULL_HANDLE;
        uint32_t family = 0;
        for (VkPhysicalDevice candidate : physical) {
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
            std::vector<VkQueueFamilyProperties> properties(families);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, properties.data());
            for (uint32_t index = 0; index < families; ++index) {
                VkBool32 supports = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(candidate, index, surface, &supports);
                if ((properties[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) && supports) {
                    chosen = candidate;
                    family = index;
                    break;
                }
            }
            if (chosen) break;
        }
        if (!chosen) throw std::runtime_error("no graphics queue can present this window");
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props.pNext = &id;
        vkGetPhysicalDeviceProperties2(chosen, &props);
        std::copy_n(id.deviceUUID, stats.adapter_id.size(), stats.adapter_id.begin());
        float priority = 1;
        const char* device_extensions[] = {"VK_KHR_swapchain"};
        VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue_info.queueFamilyIndex = family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        device_info.enabledExtensionCount = 1;
        device_info.ppEnabledExtensionNames = device_extensions;
        CHECK(vkCreateDevice(chosen, &device_info, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);

        VkSurfaceCapabilitiesKHR capabilities{};
        CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(chosen, surface, &capabilities));
        if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
            throw std::runtime_error("surface cannot copy an owned frame");
        }
        uint32_t format_count = 0;
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(chosen, surface, &format_count, nullptr));
        std::vector<VkSurfaceFormatKHR> formats(format_count);
        CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(chosen, surface, &format_count, formats.data()));
        if (!format_count) throw std::runtime_error("no swapchain formats");
        VkSurfaceFormatKHR selected = formats[0];
        bool found = false;
        for (const auto& candidate : formats) {
            if (candidate.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
                (candidate.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT || candidate.colorSpace == VK_COLOR_SPACE_BT2020_LINEAR_EXT)) {
                stats.hdr_available = true;
            }
            if (!found && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && candidate.format == VK_FORMAT_R8G8B8A8_UNORM) {
                selected = candidate;
                found = true;
            }
        }
        if (!found) {
            for (const auto& candidate : formats) {
                if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && candidate.format == VK_FORMAT_B8G8R8A8_UNORM) {
                    selected = candidate;
                    found = true;
                    break;
                }
            }
        }
        if (!found) throw std::runtime_error("no 8-bit swapchain format");
        format = selected.format;
        uint32_t mode_count = 0;
        CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(chosen, surface, &mode_count, nullptr));
        std::vector<VkPresentModeKHR> modes(mode_count);
        CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(chosen, surface, &mode_count, modes.data()));
        stats.mailbox_available = std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end();
        SurfaceCaps caps;
        caps.hdr10 = false;
        caps.mailbox = stats.mailbox_available;
        caps.width = static_cast<int>(width);
        caps.height = static_cast<int>(height);
        const PresentDecision decision = decide_present(caps, nullptr);
        stats.color = color_label(decision.color);
        stats.mode = present_mode_label(decision.mode);
        const VkPresentModeKHR mode = decision.mode == PresentMode::Mailbox ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;

        VkSwapchainCreateInfoKHR swap_info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swap_info.surface = surface;
        swap_info.minImageCount = capabilities.minImageCount < 2 && (capabilities.maxImageCount == 0 || capabilities.maxImageCount >= 2)
                                      ? 2
                                      : capabilities.minImageCount;
        swap_info.imageFormat = selected.format;
        swap_info.imageColorSpace = selected.colorSpace;
        swap_info.imageExtent = capabilities.currentExtent.width == 0xFFFFFFFFu
                                    ? VkExtent2D{width, height}
                                    : capabilities.currentExtent;
        swap_info.imageArrayLayers = 1;
        swap_info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        swap_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        swap_info.preTransform = capabilities.currentTransform;
        swap_info.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                       ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                       : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        swap_info.presentMode = mode;
        swap_info.clipped = VK_TRUE;
        CHECK(vkCreateSwapchainKHR(device, &swap_info, nullptr, &swapchain));
        uint32_t image_count = 0;
        CHECK(vkGetSwapchainImagesKHR(device, swapchain, &image_count, nullptr));
        images.resize(image_count);
        CHECK(vkGetSwapchainImagesKHR(device, swapchain, &image_count, images.data()));
        copy_width = swap_info.imageExtent.width;
        copy_height = swap_info.imageExtent.height;

        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
        VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer_info.size = bytes;
        buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        CHECK(vkCreateBuffer(device, &buffer_info, nullptr, &buffer));
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer, &requirements);
        VkPhysicalDeviceMemoryProperties memory_props{};
        vkGetPhysicalDeviceMemoryProperties(chosen, &memory_props);
        uint32_t memory_index = UINT32_MAX;
        for (uint32_t i = 0; i < memory_props.memoryTypeCount; ++i) {
            const auto flags = memory_props.memoryTypes[i].propertyFlags;
            if ((requirements.memoryTypeBits & (1u << i)) &&
                (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                memory_index = i;
                break;
            }
        }
        if (memory_index == UINT32_MAX) throw std::runtime_error("no coherent staging memory");
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = requirements.size;
        alloc.memoryTypeIndex = memory_index;
        CHECK(vkAllocateMemory(device, &alloc, nullptr, &memory));
        CHECK(vkBindBufferMemory(device, buffer, memory, 0));

        VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool_info.queueFamilyIndex = family;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        CHECK(vkCreateCommandPool(device, &pool_info, nullptr, &pool));
        VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        command_info.commandPool = pool;
        command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command_info.commandBufferCount = 1;
        CHECK(vkAllocateCommandBuffers(device, &command_info, &command));
        VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        CHECK(vkCreateFence(device, &fence_info, nullptr, &fence));
    }

    void upload(const SdrView& view) {
        if (!view.data || view.width != width || view.height != height) throw std::runtime_error("swapchain upload size mismatch");
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;
        void* mapped = nullptr;
        CHECK(vkMapMemory(device, memory, 0, bytes, 0, &mapped));
        auto* dst = static_cast<uint32_t*>(mapped);
        for (uint32_t y = 0; y < height; ++y) {
            const auto* row = view.row(y);
            auto* out = dst + static_cast<size_t>(y) * width;
            if (format == VK_FORMAT_B8G8R8A8_UNORM) {
                for (uint32_t x = 0; x < width; ++x) {
                    const uint32_t pixel = row[x];
                    out[x] = (pixel & 0xFF00FF00u) | ((pixel & 0x00FF0000u) >> 16) | ((pixel & 0x000000FFu) << 16);
                }
            } else {
                std::memcpy(out, row, sizeof(uint32_t) * width);
            }
        }
        vkUnmapMemory(device, memory);
    }

    double present() {
        pump();
        if (presented_once) CHECK(vkResetFences(device, 1, &fence));
        uint32_t image_index = 0;
        CHECK(vkAcquireNextImageKHR(device, swapchain, 30000000000ull, VK_NULL_HANDLE, fence, &image_index));
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 30000000000ull));
        CHECK(vkResetFences(device, 1, &fence));
        CHECK(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK(vkBeginCommandBuffer(command, &begin));
        VkImageMemoryBarrier to_copy{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_copy.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_copy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_copy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_copy.image = images[image_index];
        to_copy.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_copy.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_copy);
        VkBufferImageCopy region{};
        region.bufferRowLength = width;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {std::min(width, copy_width), std::min(height, copy_height), 1};
        vkCmdCopyBufferToImage(command, buffer, images[image_index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier to_present = to_copy;
        to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_present.dstAccessMask = 0;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);
        CHECK(vkEndCommandBuffer(command));
        const auto start = std::chrono::steady_clock::now();
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        VkPresentInfoKHR present_info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present_info.swapchainCount = 1;
        present_info.pSwapchains = &swapchain;
        present_info.pImageIndices = &image_index;
        const VkResult presented = vkQueuePresentKHR(queue, &present_info);
        const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) {
            throw std::runtime_error("vkQueuePresentKHR returned " + std::to_string(presented));
        }
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 30000000000ull));
        presented_once = true;
        return elapsed;
    }
};

PersistentSwapchain::PersistentSwapchain(uint32_t width, uint32_t height) : state_(nullptr) {
    if (!width || !height) throw std::runtime_error("bad present request");
    state_ = new State;
    try {
        state_->open(width, height);
    } catch (...) {
        state_->destroy();
        delete state_;
        state_ = nullptr;
        throw;
    }
}

PersistentSwapchain::~PersistentSwapchain() {
    if (!state_) return;
    state_->destroy();
    delete state_;
}

uint32_t PersistentSwapchain::width() const { return state_->width; }
uint32_t PersistentSwapchain::height() const { return state_->height; }
void PersistentSwapchain::upload(const SdrView& view) { state_->upload(view); }
double PersistentSwapchain::present() { return state_->present(); }
const PresentStats& PersistentSwapchain::info() const { return state_->stats; }

PresentStats present_rgba(const SdrView& pixels, int frames) {
    if (!pixels.data || pixels.width == 0 || pixels.height == 0 || frames < 1 || frames > 30) {
        throw std::runtime_error("bad present request");
    }
    PersistentSwapchain session(pixels.width, pixels.height);
    session.upload(pixels);
    std::vector<double> samples;
    for (int frame = 0; frame < frames; ++frame) samples.push_back(session.present());
    PresentStats stats = session.info();
    stats.frames = frames;
    stats.presented = true;
    stats.median_ms = summarize_times(samples, {}).median_ms;
    stats.owner = "primary";
    stats.detail = "owned-frame copy; completion fence waited; present-call time excludes display photon latency";
    return stats;
}

PaceReport present_scheduled(PresentationLoop& loop, const std::vector<ScheduledFrame>& frames) {
    PaceReport report;
    std::unique_ptr<PersistentSwapchain> swap;
    std::vector<double> samples;
    std::vector<double> intervals;
    std::chrono::steady_clock::time_point previous{};
    bool have_previous = false;
    for (const ScheduledFrame& item : frames) {
        const auto started = std::chrono::steady_clock::now();
        const bool sdr = item.owned.color == ColorSpace::Srgb8;
        const SdrView native = (sdr && item.native) ? sdr_view(*item.native, item.owned) : SdrView{};
        if (!native.data || !std::isfinite(item.now_ms) || !std::isfinite(item.deadline_ms) ||
            item.owned.frame_id > static_cast<uint64_t>(std::numeric_limits<int>::max())) {
            ++report.bypassed;
            continue;
        }
        Frame ticket;
        ticket.id = static_cast<int>(item.owned.frame_id);
        ticket.deadline_ms = item.deadline_ms;
        ticket.epoch = loop.gate_epoch_for(item.owned);
        const LoopEvent event = loop.submit(item.owned, ticket, item.now_ms, true);
        const bool finite = std::isfinite(loop.scheduler().estimate());
        const ScheduleDisposition kind = disposition(event, finite);
        if (kind == ScheduleDisposition::Bypass) {
            ++report.bypassed;
            continue;
        }
        const SdrView* image = &native;
        SdrView processed;
        if (kind == ScheduleDisposition::Admitted && item.processed) {
            processed = sdr_view(*item.processed, item.owned);
            if (processed.data && processed.width == native.width && processed.height == native.height) {
                image = &processed;
                ++report.processed_presents;
            }
        }
        if (!swap || swap->width() != image->width || swap->height() != image->height) {
            swap.reset(new PersistentSwapchain(image->width, image->height));
            ++report.swapchains;
            have_previous = false;
        }
        swap->upload(*image);
        const double ms = swap->present();
        const auto ended = std::chrono::steady_clock::now();
        samples.push_back(ms);
        if (have_previous) intervals.push_back(std::chrono::duration<double, std::milli>(ended - previous).count());
        previous = ended;
        have_previous = true;
        ++report.presented;
        // The swapchain call reports only submission through present return.
        // Use elapsed wall time through the wait for actual scheduling decisions.
        const double elapsed = std::chrono::duration<double, std::milli>(ended - started).count();
        loop.scheduler().observe(0, 0, elapsed);
        if (kind == ScheduleDisposition::Admitted) {
            ++report.queued;
            const LoopEvent done = loop.finish(ticket, item.now_ms + elapsed);
            if (done.presented) ++report.completed;
            else if (done.dropped) {
                ++report.missed;
                ++report.late_after_submit;
            }
        } else {
            loop.remember_shown(item.owned);
            ++report.native_fallback;
            if (kind == ScheduleDisposition::Calibrating) ++report.calibrating;
            else ++report.missed;
        }
    }
    if (swap) {
        report.color = swap->info().color;
        report.mode = swap->info().mode;
    }
    const auto timings = summarize_times(samples, intervals);
    report.present_median_ms = timings.median_ms;
    report.present_p95_ms = timings.p95_ms;
    report.present_p99_ms = timings.p99_ms;
    report.interval_median_ms = timings.interval_median_ms;
    report.interval_p95_ms = timings.interval_p95_ms;
    report.interval_p99_ms = timings.interval_p99_ms;
    report.multiplier = loop.multiplier();
    report.epoch = loop.scheduler().epoch();
    report.detail = "scripted budgets (0/1000 ms), precomputed images. Admission misses use native. A late submit cannot be recalled. Timings exclude display latency.";
    return report;
}

OwnedFrame scheduled_source(uint64_t id, int width, int height) {
    OwnedFrame frame;
    frame.consent = true;
    frame.fence_signaled = true;
    frame.color = ColorSpace::Srgb8;
    frame.width = width;
    frame.height = height;
    frame.frame_id = id;
    frame.monotonic_ns = id * 1000;
    return frame;
}

PaceReport demonstrate_live_schedule(const std::vector<uint32_t>& pixels, const std::vector<uint32_t>* processed) {
    if (pixels.size() != 320u * 180u) throw std::runtime_error("live schedule expects 320x180");
    PresentationLoop loop;
    std::vector<ScheduledFrame> frames;
    auto add = [&](OwnedFrame owned, double deadline, const std::vector<uint32_t>* extra) {
        ScheduledFrame step;
        step.owned = owned;
        step.native = &pixels;
        step.processed = extra;
        step.now_ms = 0;
        step.deadline_ms = deadline;
        frames.push_back(step);
    };
    add(scheduled_source(1, 320, 180), 1000, nullptr);
    OwnedFrame hdr = scheduled_source(90, 320, 180);
    hdr.color = ColorSpace::Hdr10;
    hdr.hdr_surface = false;
    add(hdr, 1000, nullptr);
    OwnedFrame declared = scheduled_source(91, 320, 180);
    declared.color = ColorSpace::Hdr10;
    declared.hdr_surface = true;
    add(declared, 1000, nullptr);
    OwnedFrame short_buffer = scheduled_source(92, 320, 180);
    ScheduledFrame missing;
    missing.owned = short_buffer;
    missing.native = nullptr;
    missing.deadline_ms = 1000;
    frames.push_back(missing);
    add(scheduled_source(1, 320, 180), 1000, nullptr);
    for (uint64_t id = 2; id <= 20; ++id) add(scheduled_source(id, 320, 180), 1000, nullptr);
    add(scheduled_source(21, 320, 180), 0, nullptr);
    add(scheduled_source(22, 320, 180), 1000, processed);
    OwnedFrame cropped = scheduled_source(23, 320, 180);
    cropped.crop_x = 32;
    cropped.crop_y = 18;
    cropped.crop_w = 256;
    cropped.crop_h = 144;
    add(cropped, 1000, nullptr);
    return present_scheduled(loop, frames);
}

ResizeReport measure_resize_recovery() {
    ResizeReport report;
    PresentationLoop loop;
    FrameOrder order;
    std::unique_ptr<PersistentSwapchain> swap;
    const int epoch_before = loop.scheduler().epoch();
    int shown_w = 0;
    int shown_h = 0;
    auto show = [&](int index, int width, int height, bool stale) {
        const auto pixels = moving_scene_frame(index, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
        OwnedFrame owned = scheduled_source(static_cast<uint64_t>(index + 1), width, height);
        Frame ticket;
        ticket.id = index + 1;
        ticket.deadline_ms = 1000;
        ticket.epoch = loop.gate_epoch_for(owned);
        const int epoch_before_submit = loop.scheduler().epoch();
        const bool extent_changed = shown_w != 0 && (shown_w != width || shown_h != height);
        const LoopEvent event = loop.submit(owned, ticket, 0, true);
        const bool finite_after = std::isfinite(loop.scheduler().estimate());
        const ScheduleDisposition kind = disposition(event, finite_after);
        if (extent_changed && !finite_after && loop.scheduler().epoch() > epoch_before_submit) report.history_cleared = true;
        if (kind == ScheduleDisposition::Bypass) {
            if (stale) report.stale_bypassed = true;
            return;
        }
        if (!swap || swap->width() != static_cast<uint32_t>(width) || swap->height() != static_cast<uint32_t>(height)) {
            swap.reset(new PersistentSwapchain(static_cast<uint32_t>(width), static_cast<uint32_t>(height)));
            ++report.swapchains;
        }
        if (scene_frame_matches(pixels, index, static_cast<uint32_t>(width), static_cast<uint32_t>(height))) ++report.identity;
        order.observe(index);
        const auto began = std::chrono::steady_clock::now();
        swap->upload({pixels.data(), static_cast<uint32_t>(width), static_cast<uint32_t>(height), static_cast<uint32_t>(width)});
        const double call = swap->present();
        const auto ended = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double, std::milli>(ended - began).count();
        ++report.presented;
        loop.scheduler().observe(0, 0, elapsed);
        if (kind == ScheduleDisposition::Admitted) loop.finish(ticket, elapsed);
        else loop.remember_shown(owned);
        shown_w = width;
        shown_h = height;
        (void)call;
    };
    show(0, 32, 32, false);
    show(1, 32, 32, false);
    show(2, 48, 32, false);
    show(2, 48, 32, true);
    show(3, 48, 32, false);
    report.chronological = order.accepted;
    report.order_ok = order.ok && order.accepted == 4;
    report.epoch = loop.scheduler().epoch();
    report.history_cleared = report.history_cleared && report.epoch > epoch_before;
    report.detail = "extent change clears frame history and opens another swapchain. A repeated id does not present. "
                    "The following frame continues in order. No monitor mode was changed.";
    return report;
}

std::string format_resize(const ResizeReport& report) {
    return "resize_recovery presented " + std::to_string(report.presented) +
           " swapchains " + std::to_string(report.swapchains) +
           " identity " + std::to_string(report.identity) +
           " chronological " + std::to_string(report.chronological) +
           " order_ok " + (report.order_ok ? "yes" : "no") +
           " stale_bypassed " + (report.stale_bypassed ? "yes" : "no") +
           " history_cleared " + (report.history_cleared ? "yes" : "no") +
           " epoch " + std::to_string(report.epoch) +
           "\n" + report.detail + "\n";
}

std::string format_pace(const PaceReport& report) {
    return "scripted_pace queued " + std::to_string(report.queued) +
           " completed " + std::to_string(report.completed) +
           " missed " + std::to_string(report.missed) +
           " late_after_submit " + std::to_string(report.late_after_submit) +
           " calibrating " + std::to_string(report.calibrating) +
           " native_fallback " + std::to_string(report.native_fallback) +
           " bypassed " + std::to_string(report.bypassed) +
           " presented " + std::to_string(report.presented) +
           " processed " + std::to_string(report.processed_presents) +
           " swapchains " + std::to_string(report.swapchains) +
           " multiplier " + std::to_string(report.multiplier) +
           " epoch " + std::to_string(report.epoch) +
           " present_median_ms " + std::to_string(report.present_median_ms) +
           " present_p95_ms " + std::to_string(report.present_p95_ms) +
           " present_p99_ms " + std::to_string(report.present_p99_ms) +
           " interval_median_ms " + std::to_string(report.interval_median_ms) +
           " interval_p95_ms " + std::to_string(report.interval_p95_ms) +
           " interval_p99_ms " + std::to_string(report.interval_p99_ms) +
           " mode " + report.mode +
           " color " + report.color +
           "\n" + report.detail + "\n";
}


OwnedPresentResult present_owned(FrameGate& gate, const std::vector<uint32_t>& pixels,
                                 const OwnedFrame& frame, int repeats) {
    OwnedPresentResult result;
    result.frame_id = frame.frame_id;
    FrameGate candidate = gate;
    const GateDecision decision = candidate.evaluate(frame);
    const auto bypass = [&](const char* reason) {
        result.epoch = gate.epoch();
        result.bypassed = true;
        result.present.detail = result.reason = reason;
        return result;
    };
    if (decision.action != GateAction::Present) return bypass(decision.reason);
    if (frame.color != ColorSpace::Srgb8) return bypass("owned presenter requires srgb8");
    const auto view = sdr_view(pixels, frame);
    if (!view.data) return bypass("source pixel buffer is too short");
    result.present = present_rgba(view, repeats);
    gate = candidate;
    result.epoch = decision.epoch;
    result.history_reset = decision.history_reset;
    result.reason = decision.reason;
    result.metadata = metadata_for(frame, decision);
    result.completion_fence_waited = result.present.presented;
    if (result.history_reset) result.present.detail += "; history reset";
    return result;
}

}  // namespace opensli
