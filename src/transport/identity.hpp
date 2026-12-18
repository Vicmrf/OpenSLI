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

// Both PCI and UUID must match. A hit in one field and a miss in the other is not a match.
inline int find_adapter(const std::vector<ListedAdapter>& list, const std::string& pci, const std::string& uuid) {
    if (pci.empty() || uuid.empty()) return -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        const ListedAdapter& row = list[static_cast<size_t>(i)];
        if (row.pci == pci && row.uuid == uuid) return i;
    }
    return -1;
}

}  // namespace opensli
