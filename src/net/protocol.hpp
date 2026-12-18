#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

// Version 1 request:
//   magic[8] = "OPENSLI1", version u32, token_len u32, token bytes, then
//   w, h, k, tick, spp as little-endian u32.
// The response copies its payload into memory owned by WorkerResponse.
// Payloads above 64 MiB are rejected. An empty token is rejected.
namespace opensli {

inline constexpr uint32_t kProtocolVersion = 1;
inline constexpr uint32_t kMaxPayload = 64u * 1024u * 1024u;
inline constexpr char kMagic[8] = {'O', 'P', 'E', 'N', 'S', 'L', 'I', '1'};

enum class WorkerStatus : uint32_t { Ok = 0, Auth = 1, Version = 2, TooLarge = 3, BadRequest = 4, Unavailable = 5 };

struct OrbitJob {
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t k = 0;
    uint32_t tick = 0;
    uint32_t spp = 0;
};

struct DecodedRequest {
    OrbitJob job{};
    WorkerStatus status = WorkerStatus::BadRequest;
    bool ok() const { return status == WorkerStatus::Ok; }
};

struct WorkerResponse {
    WorkerStatus status = WorkerStatus::BadRequest;
    std::vector<uint8_t> payload;
};

inline bool tokens_equal(const uint8_t* a, const uint8_t* b, size_t n) {
    if (!a || !b || n == 0 || n > 128) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < n; ++i) diff |= static_cast<unsigned>(a[i] ^ b[i]);
    return diff == 0;
}

inline void append_u32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 24));
}

inline bool read_u32(const uint8_t*& cursor, const uint8_t* end, uint32_t& value) {
    if (end - cursor < 4) return false;
    value = static_cast<uint32_t>(cursor[0]) | (static_cast<uint32_t>(cursor[1]) << 8) |
            (static_cast<uint32_t>(cursor[2]) << 16) | (static_cast<uint32_t>(cursor[3]) << 24);
    cursor += 4;
    return true;
}

inline std::vector<uint8_t> encode_request(const uint8_t* token, size_t token_len, const OrbitJob& job) {
    if (!token || token_len == 0 || token_len > 128) throw std::invalid_argument("token");
    std::vector<uint8_t> out;
    out.insert(out.end(), kMagic, kMagic + 8);
    append_u32(out, kProtocolVersion);
    append_u32(out, static_cast<uint32_t>(token_len));
    out.insert(out.end(), token, token + token_len);
    append_u32(out, job.w);
    append_u32(out, job.h);
    append_u32(out, job.k);
    append_u32(out, job.tick);
    append_u32(out, job.spp);
    return out;
}

inline DecodedRequest decode_request(const uint8_t* data, size_t n, const uint8_t* token, size_t token_len) {
    DecodedRequest decoded;
    if (!data || !token || token_len == 0 || token_len > 128) {
        decoded.status = WorkerStatus::Auth;
        return decoded;
    }
    if (n < 8 || std::memcmp(data, kMagic, 8) != 0) return decoded;
    const uint8_t* cursor = data + 8;
    const uint8_t* end = data + n;
    uint32_t version = 0;
    uint32_t declared = 0;
    if (!read_u32(cursor, end, version) || !read_u32(cursor, end, declared)) return decoded;
    if (version != kProtocolVersion) {
        decoded.status = WorkerStatus::Version;
        return decoded;
    }
    if (declared != token_len || declared > 128) {
        decoded.status = WorkerStatus::Auth;
        return decoded;
    }
    if (static_cast<size_t>(end - cursor) < declared) {
        decoded.status = WorkerStatus::BadRequest;
        return decoded;
    }
    if (!tokens_equal(cursor, token, declared)) {
        decoded.status = WorkerStatus::Auth;
        return decoded;
    }
    cursor += declared;
    uint32_t fields[5] = {};
    for (uint32_t& field : fields) {
        if (!read_u32(cursor, end, field)) return decoded;
    }
    decoded.job = {fields[0], fields[1], fields[2], fields[3], fields[4]};
    const OrbitJob& job = decoded.job;
    if (job.w == 0 || job.h == 0 || job.h % 20u != 0 || job.k == 0 || job.k > 10 || job.spp == 0 || job.spp > 16) {
        return decoded;
    }
    const uint64_t bytes = static_cast<uint64_t>(job.w) * job.h * 4u * job.k / 20u;
    if (bytes > kMaxPayload) {
        decoded.status = WorkerStatus::TooLarge;
        return decoded;
    }
    decoded.status = WorkerStatus::Ok;
    return decoded;
}

inline std::vector<uint8_t> encode_response(WorkerStatus status, const uint8_t* payload, uint32_t nbytes) {
    if (nbytes > kMaxPayload) throw std::invalid_argument("bounded payload exceeded");
    if (nbytes && !payload) throw std::invalid_argument("payload");
    std::vector<uint8_t> out;
    out.insert(out.end(), kMagic, kMagic + 8);
    append_u32(out, kProtocolVersion);
    append_u32(out, static_cast<uint32_t>(status));
    append_u32(out, nbytes);
    if (nbytes) out.insert(out.end(), payload, payload + nbytes);
    return out;
}

inline WorkerResponse decode_response(const uint8_t* data, size_t n) {
    WorkerResponse response;
    if (!data || n < 8 || std::memcmp(data, kMagic, 8) != 0) return response;
    const uint8_t* cursor = data + 8;
    const uint8_t* end = data + n;
    uint32_t version = 0;
    uint32_t status = 0;
    uint32_t nbytes = 0;
    if (!read_u32(cursor, end, version) || !read_u32(cursor, end, status) || !read_u32(cursor, end, nbytes)) return response;
    if (version != kProtocolVersion) {
        response.status = WorkerStatus::Version;
        return response;
    }
    if (nbytes > kMaxPayload) {
        response.status = WorkerStatus::TooLarge;
        return response;
    }
    if (static_cast<size_t>(end - cursor) < nbytes) return response;
    response.status = static_cast<WorkerStatus>(status);
    response.payload.assign(cursor, cursor + nbytes);
    return response;
}

}  // namespace opensli
