#include "paths.hpp"
#include "../bench.hpp"
#include <cstring>
#include <sstream>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>

namespace opensli {
namespace {

std::string vendor_name(uint32_t id) {
    switch (id) {
    case 0x10DEu: return "NVIDIA";
    case 0x1002u: return "AMD";
    case 0x8086u: return "Intel";
    default: return "Other";
    }
}

const char* kind_name(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
    }
}

bool has_extension(VkPhysicalDevice device, const char* name) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS) return false;
    std::vector<VkExtensionProperties> props(count);
    if (count && vkEnumerateDeviceExtensionProperties(device, nullptr, &count, props.data()) != VK_SUCCESS) return false;
    for (const auto& prop : props) {
        if (std::strcmp(prop.extensionName, name) == 0) return true;
    }
    return false;
}

Pixels load_shader() {
    std::ifstream file("orbit.spv", std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("orbit.spv is not in the working directory");
    const auto bytes = static_cast<std::streamoff>(file.tellg());
    if (bytes < 20 || bytes > 2000000 || bytes % 4) throw std::runtime_error("orbit.spv is damaged");
    Pixels code(static_cast<size_t>(bytes) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), bytes);
    if (!file || code[0] != 0x07230203) throw std::runtime_error("orbit.spv is not SPIR-V");
    return code;
}

double median_of(const std::vector<double>& values) {
    auto ordered = values;
    std::sort(ordered.begin(), ordered.end());
    const double index = 0.5 * static_cast<double>(ordered.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(index));
    const size_t hi = static_cast<size_t>(std::ceil(index));
    return ordered[lo] + (ordered[hi] - ordered[lo]) * (index - static_cast<double>(lo));
}

PathMeasurement measure_staged(const Adapter& primary, const Adapter& secondary, const Pixels& code, bool same) {
    PathMeasurement result;
    result.name = "staged";
    result.same_adapter = same;
    result.supported = true;
    Device main_gpu(primary, 320, 180, 1);
    Device guest(secondary, 320, 180, 1);
    main_gpu.init(code);
    guest.init(code);
    Link link = transfer(main_gpu, guest, main_gpu.bytes, 5);
    result.integrity = true;
    result.has_time = true;
    result.median_ms = link.t.med();
    std::ostringstream detail;
    detail << link.bytes << " bytes, median includes staging and synchronization";
    result.detail = detail.str();
    return result;
}

struct Imported {
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkBuffer local = VK_NULL_HANDLE;
    VkDeviceMemory local_memory = VK_NULL_HANDLE;
    ~Imported() {
        if (!device) return;
        vkDeviceWaitIdle(device);
        if (cmd) vkFreeCommandBuffers(device, pool, 1, &cmd);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        if (local) vkDestroyBuffer(device, local, nullptr);
        if (local_memory) vkFreeMemory(device, local_memory, nullptr);
        vkDestroyDevice(device, nullptr);
    }
};

uint32_t memory_index(const VkPhysicalDeviceMemoryProperties& mem, uint32_t bits, VkMemoryPropertyFlags need) {
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & need) == need) return i;
    }
    throw std::runtime_error("no matching memory type");
}

void make_device(Imported& out, const Adapter& adapter, void* host, VkDeviceSize bytes) {
    const char* extension = "VK_EXT_external_memory_host";
    float priority = 1;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = adapter.family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    VkDeviceCreateInfo create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queue_info;
    create.enabledExtensionCount = 1;
    create.ppEnabledExtensionNames = &extension;
    VK(vkCreateDevice(adapter.handle, &create, nullptr, &out.device));
    vkGetDeviceQueue(out.device, adapter.family, 0, &out.queue);
    auto query = reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(
        vkGetDeviceProcAddr(out.device, "vkGetMemoryHostPointerPropertiesEXT"));
    if (!query) throw std::runtime_error("vkGetMemoryHostPointerPropertiesEXT is unavailable");
    VkMemoryHostPointerPropertiesEXT host_props{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    VK(query(out.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, host, &host_props));

    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.pNext = &external;
    buffer_info.size = bytes;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateBuffer(out.device, &buffer_info, nullptr, &out.buffer));
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(out.device, out.buffer, &requirements);
    VkImportMemoryHostPointerInfoEXT import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    import.pHostPointer = host;
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.pNext = &import;
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = memory_index(adapter.mem, requirements.memoryTypeBits & host_props.memoryTypeBits,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    VK(vkAllocateMemory(out.device, &alloc, nullptr, &out.memory));
    VK(vkBindBufferMemory(out.device, out.buffer, out.memory, 0));

    VkBufferCreateInfo local_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    local_info.size = bytes;
    local_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateBuffer(out.device, &local_info, nullptr, &out.local));
    vkGetBufferMemoryRequirements(out.device, out.local, &requirements);
    alloc.pNext = nullptr;
    alloc.allocationSize = requirements.size;
    alloc.memoryTypeIndex = memory_index(adapter.mem, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK(vkAllocateMemory(out.device, &alloc, nullptr, &out.local_memory));
    VK(vkBindBufferMemory(out.device, out.local, out.local_memory, 0));

    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = adapter.family;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VK(vkCreateCommandPool(out.device, &pool, nullptr, &out.pool));
    VkCommandBufferAllocateInfo buffers{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    buffers.commandPool = out.pool;
    buffers.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffers.commandBufferCount = 1;
    VK(vkAllocateCommandBuffers(out.device, &buffers, &out.cmd));
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK(vkCreateFence(out.device, &fence, nullptr, &out.fence));
}

void copy_buffers(Imported& gpu, VkBuffer src, VkBuffer dst, VkDeviceSize bytes) {
    VK(vkResetFences(gpu.device, 1, &gpu.fence));
    VK(vkResetCommandBuffer(gpu.cmd, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK(vkBeginCommandBuffer(gpu.cmd, &begin));
    VkBufferCopy region{0, 0, bytes};
    vkCmdCopyBuffer(gpu.cmd, src, dst, 1, &region);
    VK(vkEndCommandBuffer(gpu.cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &gpu.cmd;
    VK(vkQueueSubmit(gpu.queue, 1, &submit, gpu.fence));
    VK(vkWaitForFences(gpu.device, 1, &gpu.fence, VK_TRUE, 30000000000ull));
}

PathMeasurement measure_shared(const Adapter& primary, const Adapter& secondary, bool same) {
    PathMeasurement result;
    result.name = "shared-host";
    result.same_adapter = same;
    const bool primary_ext = has_extension(primary.handle, "VK_EXT_external_memory_host");
    const bool secondary_ext = has_extension(secondary.handle, "VK_EXT_external_memory_host");
    if (!primary_ext || !secondary_ext) {
        result.detail = "VK_EXT_external_memory_host is not exposed on both devices";
        return result;
    }
    result.supported = true;
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &limits};
    vkGetPhysicalDeviceProperties2(primary.handle, &props);
    if (limits.minImportedHostPointerAlignment > 65536) {
        result.detail = "imported host alignment is larger than a page allocation";
        return result;
    }
    struct HostBlock {
        void* pointer = nullptr;
        ~HostBlock() { if (pointer) VirtualFree(pointer, 0, MEM_RELEASE); }
    } block;
    block.pointer = VirtualAlloc(nullptr, 1u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!block.pointer) throw std::runtime_error("VirtualAlloc failed");
    VirtualLock(block.pointer, 1u << 20);
    void* host = block.pointer;
    const VkDeviceSize bytes = 65536;
    auto* words = static_cast<uint32_t*>(host);
    for (size_t i = 0; i < bytes / 4; ++i) words[i] = 0u;
    Imported source;
    Imported destination;
    make_device(source, secondary, host, bytes);
    make_device(destination, primary, host, bytes);
    void* mapped = nullptr;
    VK(vkMapMemory(source.device, source.local_memory, 0, bytes, 0, &mapped));
    auto* pattern = static_cast<uint32_t*>(mapped);
    for (size_t i = 0; i < bytes / 4; ++i) pattern[i] = 0xA15A11EDu;
    vkUnmapMemory(source.device, source.local_memory);
    copy_buffers(source, source.local, source.buffer, bytes);
    VK(vkDeviceWaitIdle(source.device));
    copy_buffers(destination, destination.buffer, destination.local, bytes);
    VK(vkMapMemory(destination.device, destination.local_memory, 0, bytes, 0, &mapped));
    const auto* got = static_cast<const uint32_t*>(mapped);
    bool match = true;
    for (size_t i = 0; i < bytes / 4; ++i) match = match && got[i] == 0xA15A11EDu;
    vkUnmapMemory(destination.device, destination.local_memory);
    result.integrity = match;
    if (!match) {
        result.detail = "shared host import did not preserve the pattern";
        return result;
    }
    std::vector<double> samples;
    for (int i = 0; i < 7; ++i) {
        const auto start = std::chrono::steady_clock::now();
        copy_buffers(source, source.local, source.buffer, bytes);
        VK(vkDeviceWaitIdle(source.device));
        copy_buffers(destination, destination.buffer, destination.local, bytes);
        if (i >= 2) samples.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    result.has_time = true;
    result.median_ms = median_of(samples);
    result.detail = same ? "two logical devices imported one pinned allocation on the same adapter"
                         : "two adapters imported one pinned allocation";
    return result;
}

}  // namespace

TransportReport measure_transports() {
    TransportReport report;
    try {
        Instance instance;
        auto adapters = enumerate(instance.i);
        for (size_t i = 0; i < adapters.size(); ++i) {
            DeviceRecord record;
            record.index = static_cast<int>(i);
            record.name = adapters[i].name();
            record.vendor = vendor_name(adapters[i].prop.vendorID);
            record.kind = kind_name(adapters[i].prop.deviceType);
            record.local_bytes = adapters[i].local;
            record.hardware = adapters[i].gpu();
            record.api_major = VK_VERSION_MAJOR(adapters[i].prop.apiVersion);
            record.api_minor = VK_VERSION_MINOR(adapters[i].prop.apiVersion);
            record.host_import = has_extension(adapters[i].handle, "VK_EXT_external_memory_host");
            record.external_win32 = has_extension(adapters[i].handle, "VK_KHR_external_memory_win32");
            report.devices.push_back(record);
        }
        if (adapters.empty()) throw std::runtime_error("no Vulkan device");
        const bool same = adapters.size() < 2;
        const Adapter& primary = adapters[0];
        const Adapter& secondary = same ? adapters[0] : adapters[1];
        const Pixels code = load_shader();
        report.paths.push_back(measure_staged(primary, secondary, code, same));
        try {
            report.paths.push_back(measure_shared(primary, secondary, same));
        } catch (const std::exception& ex) {
            PathMeasurement failed;
            failed.name = "shared-host";
            failed.same_adapter = same;
            failed.supported = true;
            failed.detail = ex.what();
            report.paths.push_back(failed);
        }
        PathMeasurement peer;
        peer.name = "peer";
        peer.same_adapter = same;
        // External handle support alone cannot establish peer access.
        peer.supported = false;
        peer.detail = same ? "one physical device; direct peer copy was not attempted"
                           : "peer copy requires a passing integrity check before use";
        if (!same) peer.detail += "; integrity check is not implemented for this pair yet";
        report.paths.push_back(peer);
    } catch (const std::exception& ex) {
        report.error = ex.what();
    }
    return report;
}

std::vector<uint32_t> render_primary_frame(uint32_t width, uint32_t height) {
    Instance instance;
    auto adapters = enumerate(instance.i);
    if (adapters.empty()) throw std::runtime_error("no Vulkan device");
    const Pixels code = load_shader();
    Device device(adapters[0], width, height, 1);
    device.init(code);
    device.render(0, false, 0);
    device.wait();
    auto frame = device.snapshot();
    if (invalidTags(frame, width, 0, Strips, 0)) throw std::runtime_error("invalid Orbit frame");
    for (auto& px : frame) px |= 0xff000000u;
    return frame;
}

std::string format_transport_report(const TransportReport& report) {
    std::ostringstream out;
    if (!report.error.empty()) out << "error " << report.error << "\n";
    for (const auto& device : report.devices) {
        out << "device " << device.index << " " << device.name << " vendor " << device.vendor
            << " kind " << device.kind << " hardware " << (device.hardware ? "yes" : "no")
            << " local_mib " << (device.local_bytes / 1048576)
            << " api " << device.api_major << "." << device.api_minor
            << " host_import " << (device.host_import ? "yes" : "no")
            << " external_win32 " << (device.external_win32 ? "yes" : "no") << "\n";
    }
    for (const auto& path : report.paths) {
        out << "path " << path.name
            << " supported " << (path.supported ? "yes" : "no")
            << " integrity " << (!path.supported ? "n/a" : path.integrity ? "pass" : "fail")
            << " same_adapter " << (path.same_adapter ? "yes" : "no");
        if (path.has_time) out << " median_ms " << path.median_ms;
        out << " detail " << path.detail << "\n";
    }
    out << "cable unknown (cable not detected)\n";
    out << "input_to_photon not instrumented\n";
    return out.str();
}

}  // namespace opensli
