#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace opensli {

// XOR the seed with each sequence number to distinguish stale slot contents.
inline constexpr uint32_t kTransportPattern = 0xffbc5371u;

// copied_bytes of `pattern`, then zeros through word_count. A short or odd size fails closed.
inline bool copied_words_match(const uint32_t* words, size_t word_count, uint64_t copied_bytes, uint32_t pattern) {
    if (!words || !copied_bytes || copied_bytes % 4 != 0 || copied_bytes / 4 > word_count || word_count == 0) return false;
    const size_t copied = static_cast<size_t>(copied_bytes / 4);
    for (size_t j = 0; j < word_count; ++j) {
        const uint32_t expect = j < copied ? pattern : 0u;
        if (words[j] != expect) return false;
    }
    return true;
}

enum class ProbeBlock { None, MissingExtension, UnsupportedTransferBuffer, CorruptOutput };

struct PublishedProbe {
    bool supported = false;
    bool integrity = false;
    bool has_time = false;
    int samples = 0;
    double median_ms = 0;
    double p95_ms = 0;
    double p99_ms = 0;
    const char* detail = "";
};

// Times are published only after a passing pattern check and at least one sample.
inline PublishedProbe publish_probe(ProbeBlock block, bool pattern_ok, int samples, double median_ms, double p95_ms,
                                    double p99_ms) {
    PublishedProbe out;
    if (block == ProbeBlock::MissingExtension) {
        out.detail = "VK_EXT_external_memory_host is not exposed on both devices";
        return out;
    }
    if (block == ProbeBlock::UnsupportedTransferBuffer) {
        out.detail = "Host import unsupported for transfer buffers";
        return out;
    }
    if (block == ProbeBlock::CorruptOutput || !pattern_ok) {
        out.supported = true;
        out.detail = "transfer did not preserve the pattern";
        return out;
    }
    out.supported = true;
    out.integrity = true;
    out.detail = "pattern verified after the fence";
    if (samples > 0) {
        out.has_time = true;
        out.samples = samples;
        out.median_ms = median_ms;
        out.p95_ms = p95_ms;
        out.p99_ms = p99_ms;
    }
    return out;
}

inline ProbeBlock classify_transport_failure(const char* message) {
    if (!message || !message[0]) return ProbeBlock::CorruptOutput;
    if (std::strstr(message, "VK_EXT_external_memory_host") || std::strstr(message, "Host pointer query"))
        return ProbeBlock::MissingExtension;
    if (std::strstr(message, "unsupported for transfer") || std::strstr(message, "No compatible coherent"))
        return ProbeBlock::UnsupportedTransferBuffer;
    return ProbeBlock::CorruptOutput;
}

}  // namespace opensli
