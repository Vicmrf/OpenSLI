#include "stock_nvidia.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace opensli {
namespace {
constexpr int kQueryBoundMs = 20000;
constexpr size_t kQueryBoundBytes = 1024 * 1024;

std::string hardware_id(DEVINST node) {
    wchar_t id[MAX_DEVICE_ID_LEN] = {};
    if (CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) return {};
    std::wstring wide(id);
    const auto slash = wide.find_last_of(L'\\');
    const auto first = wide.find(L'\\');
    if (slash != std::wstring::npos && first != std::wstring::npos && slash != first) wide.resize(slash);
    std::string narrow;
    narrow.reserve(wide.size());
    for (wchar_t ch : wide) {
        if (ch < 32 || ch > 126) return {};
        narrow.push_back(static_cast<char>(ch));
    }
    return narrow;
}

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

std::string capture_nvidia_smi(std::string& error, const wchar_t* args = L"-q") {
    error.clear();
    wchar_t path[MAX_PATH];
    if (!SearchPathW(nullptr, L"nvidia-smi.exe", nullptr, MAX_PATH, path, nullptr)) {
        error = "nvidia-smi was not found";
        return {};
    }
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        error = "nvidia-smi pipe was not created";
        return {};
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    std::wstring command = L"\"";
    command += path;
    command += L"\" ";
    command += args;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        error = "nvidia-smi did not start";
        return {};
    }
    CloseHandle(write_pipe);
    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kQueryBoundMs);
    bool bounded = false;
    for (;;) {
        DWORD available = 0;
        if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) && available && output.size() < kQueryBoundBytes) {
            const size_t room = kQueryBoundBytes - output.size();
            std::string chunk(std::min(room, static_cast<size_t>(available)), '\0');
            DWORD read = 0;
            if (ReadFile(read_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr) && read) {
                chunk.resize(read);
                output += chunk;
            }
        }
        const DWORD wait = WaitForSingleObject(process.hProcess, 50);
        if (wait == WAIT_OBJECT_0) {
            for (;;) {
                DWORD remaining = 0;
                if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &remaining, nullptr) || !remaining || output.size() >= kQueryBoundBytes) break;
                const size_t room = kQueryBoundBytes - output.size();
                std::string chunk(std::min(room, static_cast<size_t>(remaining)), '\0');
                DWORD read = 0;
                if (!ReadFile(read_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr) || !read) break;
                chunk.resize(read);
                output += chunk;
            }
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline || output.size() >= kQueryBoundBytes) {
            TerminateProcess(process.hProcess, 1);
            bounded = true;
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    if (bounded) {
        error = "nvidia-smi exceeded the time or output bound";
        return {};
    }
    if (code != 0) {
        error = "nvidia-smi exited nonzero";
        return {};
    }
    return output;
}

int parse_int(const std::string& text) {
    std::string digits;
    for (char c : text) {
        if (c >= '0' && c <= '9') digits.push_back(c);
        else if (!digits.empty()) break;
    }
    if (digits.empty()) return -1;
    try {
        return std::stoi(digits);
    } catch (const std::exception&) {
        return -1;
    }
}

StockField detected_int(int value, const char* source) {
    StockField field;
    if (value < 0) return field;
    field.known = true;
    field.value = value;
    field.evidence = Evidence::Detected;
    field.source = source;
    return field;
}

struct GpuQuery {
    std::string name;
    std::string pci;
    std::string uuid;
    std::string driver;
    StockField gen_current;
    StockField gen_max;
    StockField width_current;
    StockField width_max;
    StockField bar1_bytes;
};

std::vector<GpuQuery> parse_gpus(const std::string& query) {
    enum class Section { None, Gen, Width, Bar };
    std::vector<GpuQuery> gpus;
    GpuQuery current;
    bool open = false;
    Section section = Section::None;
    std::string driver;
    std::istringstream lines(query);
    std::string line;
    auto push = [&] {
        if (!open) return;
        if (current.driver.empty()) current.driver = driver;
        gpus.push_back(current);
        current = {};
        open = false;
        section = Section::None;
    };
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto colon = line.find(':');
        const std::string key = trim(colon == std::string::npos ? line : line.substr(0, colon));
        const std::string value = colon == std::string::npos ? std::string{} : trim(line.substr(colon + 1));
        if (key == "Product Name") {
            push();
            current.name = value;
            open = true;
        } else if (key == "Driver Version" && driver.empty()) {
            driver = value;
            if (open && current.driver.empty()) current.driver = value;
        } else if (key == "Bus Id" && open && current.pci.empty()) {
            current.pci = value;
        } else if (key == "GPU UUID" && open && current.uuid.empty()) {
            current.uuid = value;
        } else if (key == "PCIe Generation") {
            section = Section::Gen;
        } else if (key == "Link Width") {
            section = Section::Width;
        } else if (key == "BAR1 Memory Usage") {
            section = Section::Bar;
        } else if (open && section == Section::Gen && key == "Max" && !current.gen_max.known) {
            current.gen_max = detected_int(parse_int(value), "nvidia-smi PCIe Generation Max");
        } else if (open && section == Section::Gen && key == "Current" && !current.gen_current.known) {
            current.gen_current = detected_int(parse_int(value), "nvidia-smi PCIe Generation Current");
        } else if (open && section == Section::Width && key == "Max" && !current.width_max.known) {
            current.width_max = detected_int(parse_int(value), "nvidia-smi Link Width Max");
        } else if (open && section == Section::Width && key == "Current" && !current.width_current.known) {
            current.width_current = detected_int(parse_int(value), "nvidia-smi Link Width Current");
        } else if (open && section == Section::Bar && key == "Total" && !current.bar1_bytes.known) {
            const int mib = parse_int(value);
            if (mib > 0 && value.find("MiB") != std::string::npos) {
                current.bar1_bytes.known = true;
                current.bar1_bytes.value = static_cast<int64_t>(mib) * 1024 * 1024;
                current.bar1_bytes.evidence = Evidence::Detected;
                current.bar1_bytes.source = "nvidia-smi BAR1 Memory Usage Total";
            }
        }
    }
    push();
    return gpus;
}

struct PciLoc {
    unsigned domain = 0;
    unsigned bus = 0;
    unsigned device = 0;
    unsigned function = 0;
    bool ok = false;
};

PciLoc parse_pci(const std::string& text) {
    PciLoc loc;
    unsigned domain = 0, bus = 0, device = 0, function = 0;
    if (std::sscanf(text.c_str(), "%x:%x:%x.%u", &domain, &bus, &device, &function) == 4) {
        loc = {domain, bus, device, function, true};
    }
    return loc;
}

std::string canonical_pci(const PciLoc& loc) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04x:%02x:%02x.%u", loc.domain, loc.bus, loc.device, loc.function);
    return buffer;
}

bool pci_equal(const std::string& left, const std::string& right) {
    const PciLoc a = parse_pci(left);
    const PciLoc b = parse_pci(right);
    return a.ok && b.ok && a.domain == b.domain && a.bus == b.bus && a.device == b.device && a.function == b.function;
}

std::string compact_hex(std::string text) {
    if (text.rfind("GPU-", 0) == 0) text.erase(0, 4);
    std::string out;
    for (char c : text) {
        if (c == '-' || c == '{' || c == '}' || c == ' ') continue;
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) out.push_back(c);
    }
    return out;
}

std::string mixed_endian(const std::string& hex) {
    if (hex.size() != 32) return {};
    std::string out = hex;
    auto rev = [&](int a, int b) {
        std::swap(out[a * 2], out[b * 2]);
        std::swap(out[a * 2 + 1], out[b * 2 + 1]);
    };
    rev(0, 3);
    rev(1, 2);
    rev(4, 5);
    rev(6, 7);
    return out;
}

bool uuid_equal(const std::string& nvidia, const std::string& vulkan) {
    const std::string left = compact_hex(nvidia);
    const std::string right = compact_hex(vulkan);
    if (left.size() != 32 || right.size() != 32) return false;
    return left == right || left == mixed_endian(right) || mixed_endian(left) == right;
}

struct DevNode {
    std::wstring instance;
    PciLoc loc;
};

std::vector<std::wstring> pci_ids() {
    std::vector<std::wstring> ids;
    ULONG bytes = 0;
    if (CM_Get_Device_ID_List_SizeW(&bytes, L"PCI", CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || bytes < 2) return ids;
    std::vector<wchar_t> list(bytes);
    if (CM_Get_Device_ID_ListW(L"PCI", list.data(), bytes, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) return ids;
    for (const wchar_t* cursor = list.data(); *cursor; cursor += wcslen(cursor) + 1) {
        if (wcsstr(cursor, L"VEN_10DE")) ids.emplace_back(cursor);
    }
    return ids;
}

bool read_u32_prop(DEVINST node, const DEVPROPKEY& key, ULONG& value) {
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(value);
    value = 0;
    return CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(&value), &size, 0) == CR_SUCCESS &&
           type == DEVPROP_TYPE_UINT32 && size == sizeof(value);
}

std::vector<DevNode> nvidia_nodes() {
    const DEVPROPKEY bus_key = { {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 23 };
    const DEVPROPKEY addr_key = { {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 30 };
    std::vector<DevNode> nodes;
    for (const std::wstring& id : pci_ids()) {
        DEVINST node = 0;
        std::wstring writable = id;
        if (CM_Locate_DevNodeW(&node, writable.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
        ULONG bus = 0;
        ULONG address = 0;
        DevNode item;
        item.instance = id;
        if (read_u32_prop(node, bus_key, bus) && read_u32_prop(node, addr_key, address)) {
            item.loc.bus = bus;
            item.loc.device = (address >> 16) & 0xffffu;
            item.loc.function = address & 0xffffu;
            item.loc.ok = true;
        }
        nodes.push_back(item);
    }
    return nodes;
}

bool id_list_contains(const wchar_t* filter, const wchar_t* needle) {
    ULONG bytes = 0;
    if (CM_Get_Device_ID_List_SizeW(&bytes, filter, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || bytes < 2) return false;
    std::vector<wchar_t> list(bytes);
    if (CM_Get_Device_ID_ListW(filter, list.data(), bytes, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) return false;
    for (const wchar_t* cursor = list.data(); *cursor; cursor += wcslen(cursor) + 1) {
        if (wcsstr(cursor, needle)) return true;
    }
    return false;
}

bool chain_contains(DEVINST node, const wchar_t* needle) {
    for (int guard = 0; guard < 16 && node; ++guard) {
        wchar_t id[MAX_DEVICE_ID_LEN];
        if (CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) return false;
        if (wcsstr(id, needle)) return true;
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) return false;
        node = parent;
    }
    return false;
}

void read_route(StockSnapshot& snapshot, const std::wstring& instance) {
    snapshot.usb4_controller = id_list_contains(L"USB4", L"USB4");
    snapshot.usb4_evidence = Evidence::Detected;
    if (instance.empty()) {
        snapshot.route_evidence = Evidence::Unknown;
        return;
    }
    DEVINST node = 0;
    std::wstring writable = instance;
    if (CM_Locate_DevNodeW(&node, writable.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        snapshot.route_evidence = Evidence::Unknown;
        return;
    }
    const bool usb4 = chain_contains(node, L"USB4");
    const bool thunderbolt = chain_contains(node, L"THUNDERBOLT") || chain_contains(node, L"Thunderbolt");
    const bool pci_root = chain_contains(node, L"PNP0A08") || chain_contains(node, L"PNP0A03");
    snapshot.gpu_on_usb4 = usb4 || thunderbolt;
    snapshot.route_evidence = Evidence::Detected;
    if (snapshot.gpu_on_usb4) snapshot.route = usb4 ? PhysicalRoute::Usb4 : PhysicalRoute::Thunderbolt;
    else if (pci_root) snapshot.route = PhysicalRoute::Internal;
    else snapshot.route = PhysicalRoute::Unknown;
}

int find_gpu(const std::vector<GpuQuery>& gpus, const ExternalGpuId& id) {
    const bool have_pci = parse_pci(id.pci).ok;
    const bool have_uuid = compact_hex(id.uuid_hex).size() == 32;
    if (!have_pci && !have_uuid) return -1;
    for (int index = 0; index < static_cast<int>(gpus.size()); ++index) {
        const bool pci = have_pci && pci_equal(gpus[index].pci, id.pci);
        const bool uuid = have_uuid && uuid_equal(gpus[index].uuid, id.uuid_hex);
        if (have_pci && have_uuid && pci && uuid) return index;
        if (have_pci && !have_uuid && pci) return index;
        if (!have_pci && uuid) return index;
    }
    return -1;
}

std::string narrow_instance(const std::wstring& text) {
    if (text.empty()) return {};
    const int chars = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(chars), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), chars, nullptr, nullptr);
    return out;
}

void copy_selected(StockSnapshot& snapshot, const GpuQuery& gpu) {
    snapshot.name = gpu.name;
    const PciLoc loc = parse_pci(gpu.pci);
    snapshot.pci = loc.ok ? canonical_pci(loc) : gpu.pci;
    snapshot.uuid = compact_hex(gpu.uuid);
    snapshot.driver_version = gpu.driver;
    snapshot.gen_current = gpu.gen_current;
    snapshot.gen_max = gpu.gen_max;
    snapshot.width_current = gpu.width_current;
    snapshot.width_max = gpu.width_max;
    snapshot.bar1_bytes = gpu.bar1_bytes;
}

void apply_baseline(StockSnapshot& snapshot, const std::string& path) {
    const std::string identity = snapshot.pci + "_" + snapshot.uuid;
    LinkBaseline stored;
    const bool had = !path.empty() && load_link_baseline(path, stored);
    LinkWatch watch;
    if (had && stored.identity == identity) watch.restore(stored.gen, stored.width, stored.identity);
    watch.observe(static_cast<int>(snapshot.gen_current.value), static_cast<int>(snapshot.width_current.value), true, false, identity);
    snapshot.health = watch.health();
    snapshot.degraded_since_baseline = watch.health() == LinkHealth::Degraded;
    snapshot.replaced = had && stored.identity != identity;
    if (!path.empty() && (!had || snapshot.replaced)) {
        LinkBaseline fresh;
        fresh.valid = true;
        fresh.gen = watch.baseline_gen();
        fresh.width = watch.baseline_width();
        fresh.identity = identity;
        store_link_baseline(path, fresh);
    }
}
}  // namespace

std::vector<std::string> split_csv(const std::string& line) {
    std::vector<std::string> fields;
    std::string current;
    for (char c : line) {
        if (c == ',') {
            fields.push_back(trim(current));
            current.clear();
        } else if (c != '\r') {
            current.push_back(c);
        }
    }
    fields.push_back(trim(current));
    return fields;
}

LinkSample read_link_sample(const std::string& pci) {
    LinkSample sample;
    sample.pci = pci;
    std::string error;
    const std::string query = capture_nvidia_smi(
        error, L"--query-gpu=timestamp,utilization.gpu,pcie.link.gen.current,pcie.link.gen.max,pcie.link.width.current,pcie.link.width.max,pci.bus_id --format=csv,noheader");
    if (query.empty()) {
        sample.error = error.empty() ? "nvidia-smi query-gpu did not return a row" : error;
        return sample;
    }
    std::istringstream lines(query);
    std::string line;
    while (std::getline(lines, line)) {
        if (trim(line).empty()) continue;
        const std::vector<std::string> fields = split_csv(line);
        if (fields.size() < 7 || !pci_equal(fields[6], pci)) continue;
        sample.timestamp = fields[0];
        sample.utilization = detected_int(parse_int(fields[1]), "nvidia-smi --query-gpu");
        sample.gen_current = detected_int(parse_int(fields[2]), "nvidia-smi --query-gpu");
        sample.gen_max = detected_int(parse_int(fields[3]), "nvidia-smi --query-gpu");
        sample.width_current = detected_int(parse_int(fields[4]), "nvidia-smi --query-gpu");
        sample.width_max = detected_int(parse_int(fields[5]), "nvidia-smi --query-gpu");
        const PciLoc loc = parse_pci(fields[6]);
        if (loc.ok) sample.pci = canonical_pci(loc);
        return sample;
    }
    sample.error = "query-gpu did not list the requested PCI address";
    return sample;
}

void read_upstream_link(const std::string& pci, PortLink& gpu, PortLink& parent, PortLink& upstream, int& hops,
                        std::string& ancestors, int& walked_out) {
    gpu = PortLink{};
    parent = PortLink{};
    upstream = PortLink{};
    hops = 0;
    ancestors.clear();
    walked_out = 0;
    gpu.role = "gpu";
    parent.role = "parent";
    upstream.role = "upstream";
    const PciLoc loc = parse_pci(pci);
    if (!loc.ok) {
        gpu.error = parent.error = "the PCI address was not parsed";
        return;
    }
    DEVINST node = 0;
    bool found = false;
    for (const DevNode& item : nvidia_nodes()) {
        if (!item.loc.ok) continue;
        if (item.loc.bus != loc.bus || item.loc.device != loc.device || item.loc.function != loc.function) continue;
        std::wstring writable = item.instance;
        if (CM_Locate_DevNodeW(&node, writable.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) found = true;
        break;
    }
    if (!found) {
        gpu.error = parent.error = upstream.error = "the GPU device node was not found";
        return;
    }
    // {3AB22E31-8264-4b4e-9AF5-A8D2D8E33E62} from pciprop.h. PID 9/10/11/12 are the express link properties.
    const DEVPROPKEY speed_key = {{0x3ab22e31, 0x8264, 0x4b4e, {0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62}}, 9};
    const DEVPROPKEY width_key = {{0x3ab22e31, 0x8264, 0x4b4e, {0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62}}, 10};
    const DEVPROPKEY max_speed_key = {{0x3ab22e31, 0x8264, 0x4b4e, {0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62}}, 11};
    const DEVPROPKEY max_width_key = {{0x3ab22e31, 0x8264, 0x4b4e, {0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62}}, 12};
    auto read_link = [](DEVINST target, const DEVPROPKEY& key, ULONG& value) {
        DEVPROPTYPE type = 0;
        unsigned char bytes[8] = {};
        ULONG size = sizeof(bytes);
        value = 0;
        if (CM_Get_DevNode_PropertyW(target, &key, &type, bytes, &size, 0) != CR_SUCCESS || size == 0 || size > sizeof(bytes)) return false;
        if (type == DEVPROP_TYPE_UINT32 && size >= 4) {
            std::memcpy(&value, bytes, 4);
        } else if (type == DEVPROP_TYPE_UINT16 && size >= 2) {
            uint16_t narrow = 0;
            std::memcpy(&narrow, bytes, 2);
            value = narrow;
        } else if (type == DEVPROP_TYPE_BYTE && size >= 1) {
            value = bytes[0];
        } else {
            return false;
        }
        return value != 0;
    };
    auto fill = [&](DEVINST target, PortLink& link) {
        link.hardware_id = hardware_id(target);
        ULONG speed = 0;
        ULONG width = 0;
        if (!read_link(target, speed_key, speed) || !read_link(target, width_key, width)) {
            link.error = "the Windows PCI link property was not present";
            return;
        }
        link.speed.known = true;
        link.speed.value = speed;
        link.speed.evidence = Evidence::Detected;
        link.speed.source = "windows-pci-property";
        link.width.known = true;
        link.width.value = width;
        link.width.evidence = Evidence::Detected;
        link.width.source = "windows-pci-property";
        if (speed >= 1 && speed <= 6) link.generation = static_cast<int>(speed);
        ULONG maximum = 0;
        if (read_link(target, max_speed_key, maximum) && maximum > 0) {
            link.max_speed.known = true;
            link.max_speed.value = maximum;
            link.max_speed.evidence = Evidence::Detected;
            link.max_speed.source = "windows-pci-property";
        }
        if (read_link(target, max_width_key, maximum) && maximum > 0) {
            link.max_width.known = true;
            link.max_width.value = maximum;
            link.max_width.evidence = Evidence::Detected;
            link.max_width.source = "windows-pci-property";
        }
    };
    fill(node, gpu);
    DEVINST current = node;
    bool found_upstream = false;
    int matched_hop = 0;
    int walked = 0;
    ancestors.clear();
    for (int guard = 0; guard < 8; ++guard) {
        DEVINST next = 0;
        if (CM_Get_Parent(&next, current, 0) != CR_SUCCESS) break;
        ++walked;
        PortLink candidate;
        candidate.role = walked == 1 ? "parent" : "upstream";
        fill(next, candidate);
        if (!candidate.hardware_id.empty()) {
            if (!ancestors.empty()) ancestors += " > ";
            ancestors += candidate.hardware_id;
        }
        if (walked == 1) parent = candidate;
        if (!found_upstream && candidate.width.known) {
            upstream = candidate;
            upstream.role = "upstream";
            matched_hop = walked;
            found_upstream = true;
        }
        current = next;
    }
    walked_out = walked;
    hops = found_upstream ? matched_hop : 0;
    if (!found_upstream) {
        upstream.role = "upstream";
        upstream.error = "no upstream bridge reported a link width";
    }
}

LinkReading read_nvidia_link(const std::string& pci) {
    LinkReading reading;
    reading.pci = pci;
    std::string error;
    const std::string query = capture_nvidia_smi(error);
    if (query.empty()) {
        reading.error = error.empty() ? "nvidia-smi did not return a query" : error;
        return reading;
    }
    const std::vector<GpuQuery> gpus = parse_gpus(query);
    for (const GpuQuery& gpu : gpus) {
        if (!pci_equal(gpu.pci, pci)) continue;
        reading.gen_current = gpu.gen_current;
        reading.gen_max = gpu.gen_max;
        reading.width_current = gpu.width_current;
        reading.width_max = gpu.width_max;
        reading.pci = canonical_pci(parse_pci(gpu.pci));
        return reading;
    }
    reading.error = "the requested PCI address was not in the stock query";
    return reading;
}

StockSnapshot read_stock_nvidia(const std::vector<ExternalGpuId>& vulkan, const std::string& baseline_path, int prefer) {
    StockSnapshot snapshot;
    snapshot.experimental_loaded = false;
    snapshot.assumed_first = false;
    snapshot.vulkan_count = static_cast<int>(vulkan.size());
    snapshot.resizable_bar.source = "the stock query does not report a Resizable BAR feature bit";
    std::string error;
    const std::string query = capture_nvidia_smi(error);
    if (query.empty()) {
        snapshot.error = error.empty() ? "nvidia-smi did not return a query" : error;
        snapshot.detail = "Stock NVIDIA discovery failed closed. No link or BAR value was invented.";
        return snapshot;
    }
    const std::vector<GpuQuery> gpus = parse_gpus(query);
    snapshot.adapter_count = static_cast<int>(gpus.size());
    const std::vector<DevNode> nodes = nvidia_nodes();
    for (const GpuQuery& gpu : gpus) {
        StockGpu row;
        const PciLoc loc = parse_pci(gpu.pci);
        row.name = gpu.name;
        row.pci = loc.ok ? canonical_pci(loc) : gpu.pci;
        row.uuid = compact_hex(gpu.uuid);
        row.gen_current = gpu.gen_current;
        row.gen_max = gpu.gen_max;
        row.width_current = gpu.width_current;
        row.width_max = gpu.width_max;
        row.bar1_bytes = gpu.bar1_bytes;
        for (const ExternalGpuId& id : vulkan) {
            if ((parse_pci(id.pci).ok && pci_equal(gpu.pci, id.pci)) || uuid_equal(gpu.uuid, id.uuid_hex)) row.vulkan_matched = true;
        }
        for (const DevNode& node : nodes) {
            if (loc.ok && node.loc.ok && loc.bus == node.loc.bus && loc.device == node.loc.device && loc.function == node.loc.function) {
                row.devnode_matched = true;
                row.instance_id = narrow_instance(node.instance);
            }
        }
        snapshot.gpus.push_back(row);
    }
    if (vulkan.empty()) {
        snapshot.error = "Vulkan identity was not supplied; the first NVIDIA device was not assumed";
        snapshot.detail = "Discovery listed the stock devices and selected none.";
        return snapshot;
    }
    if (prefer < 0 || prefer >= static_cast<int>(vulkan.size())) {
        snapshot.error = "the requested adapter is outside the Vulkan list";
        snapshot.detail = "The first listed GPU was not substituted for the requested adapter.";
        return snapshot;
    }
    const int selected = find_gpu(gpus, vulkan[static_cast<size_t>(prefer)]);
    if (selected < 0) {
        snapshot.error = "no stock GPU matched the Vulkan PCI address and UUID";
        snapshot.detail = "A listed NVIDIA device was not substituted for the requested adapter.";
        return snapshot;
    }
    snapshot.selected = selected;
    copy_selected(snapshot, gpus[static_cast<size_t>(selected)]);
    snapshot.vulkan_matched = snapshot.gpus[static_cast<size_t>(selected)].vulkan_matched;
    snapshot.devnode_matched = snapshot.gpus[static_cast<size_t>(selected)].devnode_matched;
    snapshot.instance_id = snapshot.gpus[static_cast<size_t>(selected)].instance_id;
    if (!snapshot.vulkan_matched || !snapshot.devnode_matched) {
        snapshot.error = "the selected GPU did not match both Vulkan and the Windows device tree";
        snapshot.detail = "PCI, UUID, and device-tree identity stayed separate. No other GPU was substituted.";
        return snapshot;
    }
    std::wstring instance;
    for (const DevNode& node : nodes) {
        if (narrow_instance(node.instance) == snapshot.instance_id) instance = node.instance;
    }
    read_route(snapshot, instance);
    snapshot.below_maximum = (snapshot.gen_max.known && snapshot.gen_current.value < snapshot.gen_max.value) ||
                             (snapshot.width_max.known && snapshot.width_current.value < snapshot.width_max.value);
    apply_baseline(snapshot, baseline_path);
    snapshot.detail = "Each NVIDIA GPU was matched by PCI address and UUID to Vulkan and the device tree. "
                      "The first listed GPU was not assumed. A current link below its maximum is detected. "
                      "One sample below a stored baseline of the same adapter is degradation. "
                      "Resizable BAR was not reported as its own feature bit. No experimental driver was loaded.";
    return snapshot;
}

std::string format_stock_snapshot(const StockSnapshot& snapshot) {
    std::ostringstream out;
    auto field = [&](const char* name, const StockField& item) {
        out << name << " ";
        if (!item.known) out << "unknown evidence " << evidence_label(item.evidence);
        else out << item.value << " evidence " << evidence_label(item.evidence);
        if (!item.source.empty()) out << " source " << item.source;
        out << "\n";
    };
    if (!snapshot.error.empty()) out << "error " << snapshot.error << "\n";
    out << "backend stock-nvidia experimental_loaded " << (snapshot.experimental_loaded ? "yes" : "no")
        << " assumed_first " << (snapshot.assumed_first ? "yes" : "no")
        << " adapters " << snapshot.adapter_count << " vulkan " << snapshot.vulkan_count
        << " selected " << snapshot.selected << "\n";
    for (int index = 0; index < static_cast<int>(snapshot.gpus.size()); ++index) {
        const StockGpu& gpu = snapshot.gpus[static_cast<size_t>(index)];
        out << "enumerated " << index << " " << gpu.name << " pci " << gpu.pci << " uuid " << gpu.uuid
            << " vulkan_match " << (gpu.vulkan_matched ? "yes" : "no")
            << " devnode_match " << (gpu.devnode_matched ? "yes" : "no") << "\n";
    }
    out << "gpu " << snapshot.name << "\n";
    out << "pci " << snapshot.pci << "\n";
    out << "uuid " << snapshot.uuid << "\n";
    out << "instance " << snapshot.instance_id << "\n";
    out << "driver " << snapshot.driver_version << "\n";
    field("pcie_gen_current", snapshot.gen_current);
    field("pcie_gen_max", snapshot.gen_max);
    field("pcie_width_current", snapshot.width_current);
    field("pcie_width_max", snapshot.width_max);
    field("bar1_bytes", snapshot.bar1_bytes);
    field("resizable_bar", snapshot.resizable_bar);
    out << "usb4_controller " << (snapshot.usb4_controller ? "yes" : "no")
        << " evidence " << evidence_label(snapshot.usb4_evidence) << "\n";
    out << "gpu_on_usb4 " << (snapshot.gpu_on_usb4 ? "yes" : "no") << "\n";
    out << "route " << static_cast<int>(snapshot.route) << " evidence " << evidence_label(snapshot.route_evidence) << "\n";
    out << "below_maximum " << (snapshot.below_maximum ? "yes" : "no")
        << " degraded_since_baseline " << (snapshot.degraded_since_baseline ? "yes" : "no")
        << " replaced " << (snapshot.replaced ? "yes" : "no")
        << " health " << static_cast<int>(snapshot.health) << "\n";
    out << snapshot.detail << "\n";
    return out.str();
}

std::string format_link_phases(const LinkPhaseReport& report) {
    std::ostringstream out;
    auto line = [&](const char* name, const LinkReading& reading) {
        out << name << " gen " << (reading.gen_current.known ? std::to_string(reading.gen_current.value) : "unknown")
            << " width " << (reading.width_current.known ? std::to_string(reading.width_current.value) : "unknown")
            << " max_gen " << (reading.gen_max.known ? std::to_string(reading.gen_max.value) : "unknown")
            << " max_width " << (reading.width_max.known ? std::to_string(reading.width_max.value) : "unknown")
            << " evidence " << evidence_label(reading.gen_current.evidence);
        if (!reading.error.empty()) out << " error " << reading.error;
        out << "\n";
    };
    if (!report.error.empty()) out << "phase_error " << report.error << "\n";
    line("link_idle", report.idle);
    line("link_load", report.during);
    line("link_after", report.after);
    for (size_t index = 0; index < report.load_checks.size(); ++index) {
        const LinkSample& sample = report.load_checks[index];
        out << "link_query " << index
            << " timestamp " << (sample.timestamp.empty() ? "unknown" : sample.timestamp)
            << " util " << (sample.utilization.known ? std::to_string(sample.utilization.value) : "unknown")
            << " gen " << (sample.gen_current.known ? std::to_string(sample.gen_current.value) : "unknown")
            << " width " << (sample.width_current.known ? std::to_string(sample.width_current.value) : "unknown")
            << " max_gen " << (sample.gen_max.known ? std::to_string(sample.gen_max.value) : "unknown")
            << " max_width " << (sample.width_max.known ? std::to_string(sample.width_max.value) : "unknown")
            << " matches_query " << (sample.matches_query ? "yes" : "no")
            << " evidence " << evidence_label(sample.gen_current.evidence);
        if (!sample.error.empty()) out << " error " << sample.error;
        out << "\n";
    }
    auto port_line = [&](const PortLink& link) {
        out << "link_port " << link.role
            << " speed " << (link.speed.known ? std::to_string(link.speed.value) : "unknown")
            << " gen " << (link.generation > 0 ? std::to_string(link.generation) : "unknown")
            << " width " << (link.width.known ? std::to_string(link.width.value) : "unknown")
            << " max_speed " << (link.max_speed.known ? std::to_string(link.max_speed.value) : "unknown")
            << " max_width " << (link.max_width.known ? std::to_string(link.max_width.value) : "unknown")
            << " evidence " << evidence_label(link.width.known ? link.width.evidence : Evidence::Unknown);
        if (!link.hardware_id.empty()) out << " hw " << link.hardware_id;
        if (!link.error.empty()) out << " error " << link.error;
        out << "\n";
    };
    port_line(report.gpu_port);
    port_line(report.parent_port);
    out << "link_port upstream hops " << report.upstream_hops
        << " speed " << (report.upstream_port.speed.known ? std::to_string(report.upstream_port.speed.value) : "unknown")
        << " gen " << (report.upstream_port.generation > 0 ? std::to_string(report.upstream_port.generation) : "unknown")
        << " width " << (report.upstream_port.width.known ? std::to_string(report.upstream_port.width.value) : "unknown")
        << " max_speed " << (report.upstream_port.max_speed.known ? std::to_string(report.upstream_port.max_speed.value) : "unknown")
        << " max_width " << (report.upstream_port.max_width.known ? std::to_string(report.upstream_port.max_width.value) : "unknown")
        << " evidence " << evidence_label(report.upstream_port.width.known ? report.upstream_port.width.evidence : Evidence::Unknown);
    if (!report.upstream_port.hardware_id.empty()) out << " hw " << report.upstream_port.hardware_id;
    if (!report.upstream_port.error.empty()) out << " error " << report.upstream_port.error;
    out << "\n";
    out << "link_ancestors walked " << report.ancestors_walked
        << " ids " << (report.ancestor_ids.empty() ? "unknown" : report.ancestor_ids) << "\n";
    if (!report.port_note.empty()) out << report.port_note << "\n";
    out << report.note << "\n";
    return out.str();
}

}  // namespace opensli
