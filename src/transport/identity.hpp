#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace opensli {

// One row from a single adapter enumeration. Index is the position in that list.
struct ListedAdapter {
    int index = 0;
    uint32_t vendor = 0;
    std::string pci;
    std::string uuid;
    std::string name;
};

inline const ListedAdapter* adapter_at(const std::vector<ListedAdapter>& list, int index) {
    if (index < 0 || index >= static_cast<int>(list.size())) return nullptr;
    return &list[static_cast<size_t>(index)];
}

inline int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

// Canonical BDF is lowercase domain:bus:device.function. Empty means the text is not a PCI address.
inline std::string canonical_pci(const std::string& text) {
    size_t index = 0;
    while (index < text.size() && (text[index] == ' ' || text[index] == '\t')) ++index;
    auto part = [&](unsigned& value, int max_digits) {
        value = 0;
        int digits = 0;
        while (index < text.size() && digits < max_digits) {
            const int digit = hex_value(text[index]);
            if (digit < 0) break;
            value = (value << 4) | static_cast<unsigned>(digit);
            ++index;
            ++digits;
        }
        return digits > 0;
    };
    unsigned domain = 0, bus = 0, device = 0, function = 0;
    if (!part(domain, 8) || index >= text.size() || text[index++] != ':') return {};
    if (!part(bus, 2) || index >= text.size() || text[index++] != ':') return {};
    if (!part(device, 2) || index >= text.size() || text[index++] != '.') return {};
    if (!part(function, 1)) return {};
    if (index != text.size() || domain > 0xffffu || bus > 0xffu || device > 0x1fu || function > 7u) return {};
    auto put = [](std::string& out, unsigned value, int digits) {
        for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4)
            out.push_back(static_cast<char>("0123456789abcdef"[(value >> shift) & 0xfu]));
    };
    std::string out;
    out.reserve(12);
    put(out, domain, 4);
    out.push_back(':');
    put(out, bus, 2);
    out.push_back(':');
    put(out, device, 2);
    out.push_back('.');
    put(out, function, 1);
    return out;
}

// 32 lowercase hex digits, ignoring dashes, braces, and spaces. Empty means it is not a UUID.
inline std::string canonical_uuid(const std::string& text) {
    std::string out;
    out.reserve(32);
    for (char ch : text) {
        if (ch == '-' || ch == '{' || ch == '}' || ch == ' ' || ch == '\t') continue;
        const int digit = hex_value(ch);
        if (digit < 0) return {};
        out.push_back(static_cast<char>(ch >= 'A' && ch <= 'F' ? ch - 'A' + 'a' : ch));
    }
    return out.size() == 32 ? out : std::string{};
}

// Both PCI and UUID must match after normalization. A hit in one field and a miss in the other is not a match.
inline int find_adapter(const std::vector<ListedAdapter>& list, const std::string& pci, const std::string& uuid) {
    const std::string want_pci = canonical_pci(pci);
    const std::string want_uuid = canonical_uuid(uuid);
    if (want_pci.empty() || want_uuid.empty()) return -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        const ListedAdapter& row = list[static_cast<size_t>(i)];
        if (canonical_pci(row.pci) == want_pci && canonical_uuid(row.uuid) == want_uuid) return i;
    }
    return -1;
}

}  // namespace opensli
