#include "stock_nvidia.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <cfgmgr32.h>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace opensli {
namespace {
std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

std::string capture_nvidia_smi() {
    wchar_t path[MAX_PATH];
    if (!SearchPathW(nullptr, L"nvidia-smi.exe", nullptr, MAX_PATH, path, nullptr)) return {};
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) return {};
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    std::wstring command = L"\"";
    command += path;
    command += L"\" -q";
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        return {};
    }
    CloseHandle(write_pipe);
    std::string output;
    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(read_pipe, buffer, sizeof(buffer), &read, nullptr) && read) output.append(buffer, buffer + read);
    WaitForSingleObject(process.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    if (code != 0) return {};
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

void apply_query(StockSnapshot& snapshot, const std::string& query) {
    enum class Section { None, Gen, Width, Bar };
    Section section = Section::None;
    bool saw_gpu = false;
    std::istringstream lines(query);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto colon = line.find(':');
        const std::string key = trim(colon == std::string::npos ? line : line.substr(0, colon));
        const std::string value = colon == std::string::npos ? std::string{} : trim(line.substr(colon + 1));
        if (key == "Product Name") {
            if (saw_gpu) break;
            saw_gpu = true;
            snapshot.name = value;
        } else if (key == "Driver Version" && snapshot.driver_version.empty()) {
            snapshot.driver_version = value;
        } else if (key == "Bus Id" && snapshot.pci.empty()) {
            snapshot.pci = value;
        } else if (key == "PCIe Generation") {
            section = Section::Gen;
        } else if (key == "Link Width") {
            section = Section::Width;
        } else if (key == "BAR1 Memory Usage") {
            section = Section::Bar;
        } else if (section == Section::Gen && key == "Max" && !snapshot.gen_max.known) {
            snapshot.gen_max = detected_int(parse_int(value), "nvidia-smi PCIe Generation Max");
        } else if (section == Section::Gen && key == "Current" && !snapshot.gen_current.known) {
            snapshot.gen_current = detected_int(parse_int(value), "nvidia-smi PCIe Generation Current");
        } else if (section == Section::Width && key == "Max" && !snapshot.width_max.known) {
            snapshot.width_max = detected_int(parse_int(value), "nvidia-smi Link Width Max");
        } else if (section == Section::Width && key == "Current" && !snapshot.width_current.known) {
            snapshot.width_current = detected_int(parse_int(value), "nvidia-smi Link Width Current");
        } else if (section == Section::Bar && key == "Total" && !snapshot.bar1_bytes.known) {
            const int mib = parse_int(value);
            if (mib > 0 && value.find("MiB") != std::string::npos) {
                snapshot.bar1_bytes.known = true;
                snapshot.bar1_bytes.value = static_cast<int64_t>(mib) * 1024 * 1024;
                snapshot.bar1_bytes.evidence = Evidence::Detected;
                snapshot.bar1_bytes.source = "nvidia-smi BAR1 Memory Usage Total";
            }
        }
    }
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

std::wstring first_id(const wchar_t* filter, const wchar_t* needle) {
    ULONG bytes = 0;
    if (CM_Get_Device_ID_List_SizeW(&bytes, filter, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || bytes < 2) return {};
    std::vector<wchar_t> list(bytes);
    if (CM_Get_Device_ID_ListW(filter, list.data(), bytes, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) return {};
    for (const wchar_t* cursor = list.data(); *cursor; cursor += wcslen(cursor) + 1) {
        if (wcsstr(cursor, needle)) return cursor;
    }
    return {};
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

void read_route(StockSnapshot& snapshot) {
    snapshot.usb4_controller = id_list_contains(L"USB4", L"USB4");
    snapshot.usb4_evidence = Evidence::Detected;
    const std::wstring nvidia = first_id(L"PCI", L"VEN_10DE");
    if (nvidia.empty()) {
        snapshot.route_evidence = Evidence::Unknown;
        snapshot.detail += " The NVIDIA PCI device was not found in the device tree.";
        return;
    }
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(nvidia.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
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
}  // namespace

StockSnapshot read_stock_nvidia() {
    StockSnapshot snapshot;
    snapshot.experimental_loaded = false;
    snapshot.resizable_bar.source = "the stock query does not report a Resizable BAR feature bit";
    const std::string query = capture_nvidia_smi();
    if (query.empty()) {
        snapshot.error = "nvidia-smi did not return a query";
        snapshot.detail = "Stock NVIDIA discovery failed closed. No link or BAR value was invented.";
        return snapshot;
    }
    apply_query(snapshot, query);
    if (snapshot.name.empty() || !snapshot.gen_current.known || !snapshot.width_current.known || !snapshot.bar1_bytes.known) {
        snapshot.error = "nvidia-smi query was missing the GPU, link, or BAR1 field";
        snapshot.detail = "Incomplete stock query. Missing fields stay unknown.";
        return snapshot;
    }
    read_route(snapshot);
    snapshot.below_maximum = (snapshot.gen_max.known && snapshot.gen_current.value < snapshot.gen_max.value) ||
                             (snapshot.width_max.known && snapshot.width_current.value < snapshot.width_max.value);
    LinkWatch watch;
    watch.observe(static_cast<int>(snapshot.gen_current.value), static_cast<int>(snapshot.width_current.value), true, false);
    snapshot.health = watch.health();
    snapshot.degraded_since_baseline = false;
    snapshot.detail = "Stock NVIDIA driver query and the Windows device tree. "
                      "A current link below its maximum is recorded as detected. "
                      "This single sample is not a degradation event. "
                      "Resizable BAR was not reported as its own feature bit. "
                      "No experimental driver was loaded.";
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
    out << "backend stock-nvidia experimental_loaded " << (snapshot.experimental_loaded ? "yes" : "no") << "\n";
    out << "gpu " << snapshot.name << "\n";
    out << "pci " << snapshot.pci << "\n";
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
        << " health " << static_cast<int>(snapshot.health) << "\n";
    out << snapshot.detail << "\n";
    return out.str();
}

}  // namespace opensli
