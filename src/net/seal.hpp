#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

namespace opensli {

inline constexpr char kSealMagic[8] = {'O', 'P', 'E', 'N', 'S', 'L', 'I', '2'};
inline constexpr uint32_t kSealVersion = 3;
inline constexpr int kSocketDeadlineMs = 5000;
inline constexpr size_t kSealHeaderBytes = 28;
inline constexpr uint64_t kNonceCounterLimit = 1ull << 56;

struct SealHeader {
    uint32_t salt = 0;
    uint64_t counter = 0;
    uint32_t nbytes = 0;
    bool ok = false;
};

inline bool sha256_bytes(const uint8_t* data, size_t n, uint8_t out[32]) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!data || n == 0 || !out) return false;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    DWORD object_size = 0;
    DWORD written = 0;
    bool ok = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &written, 0) == 0 &&
              object_size > 0;
    std::vector<uint8_t> object(ok ? object_size : 1);
    ok = ok && BCryptCreateHash(algorithm, &hash, object.data(), object_size, nullptr, 0, 0) == 0;
    ok = ok && BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(n), 0) == 0;
    ok = ok && BCryptFinishHash(hash, out, 32, 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}

// A derivation failure leaves the key untouched and returns false. Callers must not seal.
inline bool token_key(const uint8_t* token, size_t n, std::array<uint8_t, 32>& key) {
    std::array<uint8_t, 32> derived{};
    if (!sha256_bytes(token, n, derived.data())) return false;
    bool any = false;
    for (uint8_t byte : derived) any = any || byte != 0;
    if (!any) return false;
    key = derived;
    return true;
}

inline void write_nonce(uint8_t nonce[12], uint32_t salt, uint64_t counter, uint32_t direction) {
    nonce[0] = static_cast<uint8_t>(salt);
    nonce[1] = static_cast<uint8_t>(salt >> 8);
    nonce[2] = static_cast<uint8_t>(salt >> 16);
    nonce[3] = static_cast<uint8_t>(salt >> 24);
    for (int i = 0; i < 7; ++i) nonce[4 + i] = static_cast<uint8_t>(counter >> (8 * i));
    nonce[11] = static_cast<uint8_t>(direction);
}

inline SealHeader parse_seal_header(const uint8_t* header, size_t n) {
    SealHeader parsed;
    if (!header || n < kSealHeaderBytes) return parsed;
    if (std::memcmp(header, kSealMagic, 8) != 0) return parsed;
    uint32_t version = 0;
    for (int i = 0; i < 4; ++i) version |= static_cast<uint32_t>(header[8 + i]) << (8 * i);
    if (version != kSealVersion) return parsed;
    for (int i = 0; i < 4; ++i) parsed.salt |= static_cast<uint32_t>(header[12 + i]) << (8 * i);
    for (int i = 0; i < 8; ++i) parsed.counter |= static_cast<uint64_t>(header[16 + i]) << (8 * i);
    for (int i = 0; i < 4; ++i) parsed.nbytes |= static_cast<uint32_t>(header[24 + i]) << (8 * i);
    parsed.ok = parsed.salt != 0 && parsed.counter > 0 && parsed.counter < kNonceCounterLimit && parsed.nbytes > 0 &&
                parsed.nbytes <= 64u * 1024u * 1024u;
    return parsed;
}

// Exclusive lock around a nonce or replay file. The handle stays shareable so a second opener can wait.
class LockedFile {
public:
    explicit LockedFile(const std::string& path) {
        file_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    LockedFile(const LockedFile&) = delete;
    ~LockedFile() {
        if (locked_) UnlockFileEx(file_, 0, 16, 0, &overlap_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }
    bool lock() {
        if (file_ == INVALID_HANDLE_VALUE) return false;
        if (!LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK, 0, 16, 0, &overlap_)) return false;
        locked_ = true;
        return true;
    }
    HANDLE get() const { return file_; }
    bool valid() const { return file_ != INVALID_HANDLE_VALUE && locked_; }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlap_{};
    bool locked_ = false;
};

// Persists the next counter before it is returned. A restart continues from that value.
// issue() re-reads the file under an exclusive lock so two openers cannot mint the same counter.
// A corrupt file fails closed and is not replaced with a new salt.
class NonceStore {
public:
    static bool open(const std::string& path, NonceStore& out) {
        out = NonceStore();
        if (path.empty()) return false;
        out.path_ = path;
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            uint32_t salt = 0;
            if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&salt), sizeof(salt), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 || salt == 0)
                return false;
            out.salt_ = salt;
            out.next_ = 1;
            return out.persist();
        }
        char magic[4] = {};
        uint32_t salt = 0;
        uint64_t next = 0;
        in.read(magic, 4);
        in.read(reinterpret_cast<char*>(&salt), 4);
        in.read(reinterpret_cast<char*>(&next), 8);
        if (!in || std::memcmp(magic, "OSLN", 4) != 0 || salt == 0 || next == 0 || next >= kNonceCounterLimit) return false;
        out.salt_ = salt;
        out.next_ = next;
        return true;
    }

    bool issue(uint32_t& salt, uint64_t& counter) {
        if (path_.empty()) return false;
        LockedFile file(path_);
        if (!file.lock()) return false;
        char magic[4] = {};
        uint32_t file_salt = 0;
        uint64_t next = 0;
        DWORD got = 0;
        if (SetFilePointer(file.get(), 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return false;
        if (!ReadFile(file.get(), magic, 4, &got, nullptr)) return false;
        if (got == 0) {
            if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&file_salt), sizeof(file_salt), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
                file_salt == 0)
                return false;
            std::memcpy(magic, "OSLN", 4);
            next = 1;
        } else {
            if (got != 4) return false;
            DWORD more = 0;
            if (!ReadFile(file.get(), &file_salt, 4, &more, nullptr) || more != 4) return false;
            if (!ReadFile(file.get(), &next, 8, &more, nullptr) || more != 8) return false;
            if (std::memcmp(magic, "OSLN", 4) != 0 || file_salt == 0 || next == 0 || next >= kNonceCounterLimit) return false;
        }
        if (next == 0 || next >= kNonceCounterLimit) return false;
        const uint64_t issued = next;
        const uint64_t stored = next + 1;
        if (stored >= kNonceCounterLimit) return false;
        struct Record {
            char magic[4];
            uint32_t salt;
            uint64_t next;
        } record{};
        std::memcpy(record.magic, "OSLN", 4);
        record.salt = file_salt;
        record.next = stored;
        if (SetFilePointer(file.get(), 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return false;
        DWORD wrote = 0;
        if (!WriteFile(file.get(), &record, sizeof(record), &wrote, nullptr) || wrote != sizeof(record)) return false;
        if (!FlushFileBuffers(file.get())) return false;
        salt_ = file_salt;
        next_ = stored;
        salt = file_salt;
        counter = issued;
        return true;
    }

    uint32_t salt() const { return salt_; }
    uint64_t next_counter() const { return next_; }

private:
    bool persist() const {
        const std::string temp = path_ + ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out.write("OSLN", 4);
            out.write(reinterpret_cast<const char*>(&salt_), 4);
            out.write(reinterpret_cast<const char*>(&next_), 8);
            if (!out) return false;
        }
        if (!MoveFileExA(temp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
        return true;
    }

    std::string path_;
    uint32_t salt_ = 0;
    uint64_t next_ = 0;
};

class SeenNonces {
public:
    bool accept(uint32_t salt, uint64_t counter) {
        if (salt == 0 || counter == 0) return false;
        for (const auto& item : seen_) {
            if (item.salt == salt && item.counter == counter) return false;
        }
        if (seen_.size() >= 1024) seen_.erase(seen_.begin());
        seen_.push_back(Item{salt, counter});
        return true;
    }

private:
    struct Item {
        uint32_t salt = 0;
        uint64_t counter = 0;
    };
    std::vector<Item> seen_;
};

// High-water replay log. A counter at or below the stored maximum for its salt is rejected after a restart.
// The new maximum is written before accept returns. A failed write does not accept the counter.
class ReplayLog {
public:
    static bool open(const std::string& path, ReplayLog& out) {
        out = ReplayLog();
        if (path.empty()) return false;
        out.path_ = path;
        LockedFile file(path);
        if (!file.lock()) return false;
        std::vector<Entry> entries;
        if (!load(file, entries)) return false;
        if (!store(file, entries)) return false;
        return true;
    }

    bool accept(uint32_t salt, uint64_t counter) {
        if (path_.empty() || salt == 0 || counter == 0 || counter >= kNonceCounterLimit) return false;
        LockedFile file(path_);
        if (!file.lock()) return false;
        std::vector<Entry> entries;
        if (!load(file, entries)) return false;
        bool found = false;
        for (auto& entry : entries) {
            if (entry.salt != salt) continue;
            if (counter <= entry.max_counter) return false;
            entry.max_counter = counter;
            found = true;
            break;
        }
        if (!found) {
            if (entries.size() >= 32) return false;
            entries.push_back(Entry{salt, counter});
        }
        if (!store(file, entries)) return false;
        return true;
    }

private:
    struct Entry {
        uint32_t salt = 0;
        uint64_t max_counter = 0;
    };

    static bool load(LockedFile& file, std::vector<Entry>& entries) {
        entries.clear();
        if (SetFilePointer(file.get(), 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return false;
        char magic[4] = {};
        DWORD got = 0;
        if (!ReadFile(file.get(), magic, 4, &got, nullptr)) return false;
        if (got == 0) return true;
        if (got != 4 || std::memcmp(magic, "OSLR", 4) != 0) return false;
        uint32_t count = 0;
        if (!ReadFile(file.get(), &count, 4, &got, nullptr) || got != 4 || count > 32) return false;
        entries.resize(count);
        if (count == 0) return true;
        const DWORD bytes = count * sizeof(Entry);
        if (!ReadFile(file.get(), entries.data(), bytes, &got, nullptr) || got != bytes) return false;
        for (const auto& entry : entries) {
            if (entry.salt == 0 || entry.max_counter == 0 || entry.max_counter >= kNonceCounterLimit) return false;
        }
        return true;
    }

    static bool store(LockedFile& file, const std::vector<Entry>& entries) {
        if (entries.size() > 32) return false;
        std::vector<uint8_t> image(8 + entries.size() * sizeof(Entry));
        std::memcpy(image.data(), "OSLR", 4);
        const uint32_t count = static_cast<uint32_t>(entries.size());
        std::memcpy(image.data() + 4, &count, 4);
        if (!entries.empty()) std::memcpy(image.data() + 8, entries.data(), entries.size() * sizeof(Entry));
        if (SetFilePointer(file.get(), 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR) return false;
        DWORD wrote = 0;
        if (!WriteFile(file.get(), image.data(), static_cast<DWORD>(image.size()), &wrote, nullptr) || wrote != image.size()) return false;
        if (!SetEndOfFile(file.get()) || !FlushFileBuffers(file.get())) return false;
        return true;
    }

    std::string path_;
};

inline std::vector<uint8_t> seal_buffer(const uint8_t* key, size_t key_len, const uint8_t* plain, size_t n, uint32_t salt,
                                       uint64_t counter, uint32_t direction) {
    std::vector<uint8_t> out;
    bool key_nonzero = false;
    if (key && key_len == 32) {
        for (size_t i = 0; i < key_len; ++i) key_nonzero = key_nonzero || key[i] != 0;
    }
    if (!key_nonzero || !plain || n == 0 || n > 64u * 1024u * 1024u || salt == 0 || counter == 0 || counter >= kNonceCounterLimit ||
        direction > 1)
        return out;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return out;
    if (BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                          sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return out;
    }
    if (BCryptGenerateSymmetricKey(algorithm, &handle, nullptr, 0, const_cast<PUCHAR>(key), static_cast<ULONG>(key_len), 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return out;
    }
    uint8_t nonce[12] = {};
    write_nonce(nonce, salt, counter, direction);
    uint8_t tag[16] = {};
    std::vector<uint8_t> cipher(n);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof(nonce);
    info.pbTag = tag;
    info.cbTag = sizeof(tag);
    ULONG written = 0;
    const NTSTATUS status = BCryptEncrypt(handle, const_cast<PUCHAR>(plain), static_cast<ULONG>(n), &info, nullptr, 0, cipher.data(),
                                          static_cast<ULONG>(cipher.size()), &written, 0);
    BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status != 0 || written != n) return {};
    out.insert(out.end(), kSealMagic, kSealMagic + 8);
    auto append = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    };
    append(kSealVersion);
    append(salt);
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(counter >> (8 * i)));
    append(static_cast<uint32_t>(n));
    out.insert(out.end(), cipher.begin(), cipher.end());
    out.insert(out.end(), tag, tag + sizeof(tag));
    return out;
}

inline bool open_buffer(const uint8_t* key, size_t key_len, const uint8_t* message, size_t n, uint32_t direction, uint32_t& salt,
                        uint64_t& counter, std::vector<uint8_t>& plain) {
    plain.clear();
    salt = 0;
    counter = 0;
    bool key_nonzero = false;
    if (key && key_len == 32) {
        for (size_t i = 0; i < key_len; ++i) key_nonzero = key_nonzero || key[i] != 0;
    }
    if (!key_nonzero || !message || direction > 1 || n < kSealHeaderBytes + 16) return false;
    const SealHeader header = parse_seal_header(message, n);
    if (!header.ok || n != kSealHeaderBytes + header.nbytes + 16u) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
    if (BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                          sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return false;
    }
    if (BCryptGenerateSymmetricKey(algorithm, &handle, nullptr, 0, const_cast<PUCHAR>(key), static_cast<ULONG>(key_len), 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return false;
    }
    uint8_t nonce[12] = {};
    write_nonce(nonce, header.salt, header.counter, direction);
    uint8_t tag[16];
    std::memcpy(tag, message + kSealHeaderBytes + header.nbytes, 16);
    plain.resize(header.nbytes);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof(nonce);
    info.pbTag = tag;
    info.cbTag = sizeof(tag);
    ULONG written = 0;
    const NTSTATUS status = BCryptDecrypt(handle, const_cast<PUCHAR>(message + kSealHeaderBytes), header.nbytes, &info, nullptr, 0,
                                          plain.data(), header.nbytes, &written, 0);
    BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status != 0 || written != header.nbytes) {
        plain.clear();
        return false;
    }
    salt = header.salt;
    counter = header.counter;
    return true;
}

}  // namespace opensli
