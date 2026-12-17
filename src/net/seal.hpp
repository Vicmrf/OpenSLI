#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>

namespace opensli {

inline constexpr char kSealMagic[8] = {'O', 'P', 'E', 'N', 'S', 'L', 'I', '2'};
inline constexpr uint32_t kSealVersion = 2;
inline constexpr int kSocketDeadlineMs = 5000;

inline bool sha256_bytes(const uint8_t* data, size_t n, uint8_t out[32]) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    DWORD object_size = 0;
    DWORD written = 0;
    bool ok = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size), sizeof(object_size), &written, 0) == 0;
    std::vector<uint8_t> object(object_size);
    ok = ok && BCryptCreateHash(algorithm, &hash, object.data(), object_size, nullptr, 0, 0) == 0;
    ok = ok && BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(n), 0) == 0;
    ok = ok && BCryptFinishHash(hash, out, 32, 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}

inline std::array<uint8_t, 32> token_key(const uint8_t* token, size_t n) {
    std::array<uint8_t, 32> key{};
    if (!token || n == 0 || !sha256_bytes(token, n, key.data())) key.fill(0);
    return key;
}

inline std::vector<uint8_t> seal_buffer(const uint8_t* key, size_t key_len, const uint8_t* plain, size_t n,
                                       uint64_t counter, uint32_t direction) {
    std::vector<uint8_t> out;
    if (!key || key_len != 32 || !plain || n == 0 || n > 64u * 1024u * 1024u) return out;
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
    for (int i = 0; i < 8; ++i) nonce[i] = static_cast<uint8_t>(counter >> (8 * i));
    nonce[8] = static_cast<uint8_t>(direction);
    uint8_t tag[16] = {};
    std::vector<uint8_t> cipher(n);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof(nonce);
    info.pbTag = tag;
    info.cbTag = sizeof(tag);
    ULONG written = 0;
    const NTSTATUS status = BCryptEncrypt(handle, const_cast<PUCHAR>(plain), static_cast<ULONG>(n), &info, nullptr, 0,
                                          cipher.data(), static_cast<ULONG>(cipher.size()), &written, 0);
    BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status != 0 || written != n) return {};
    out.insert(out.end(), kSealMagic, kSealMagic + 8);
    auto append = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    };
    append(kSealVersion);
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(counter >> (8 * i)));
    append(static_cast<uint32_t>(n));
    out.insert(out.end(), cipher.begin(), cipher.end());
    out.insert(out.end(), tag, tag + sizeof(tag));
    return out;
}

inline bool open_buffer(const uint8_t* key, size_t key_len, const uint8_t* message, size_t n, uint32_t direction,
                        uint64_t& counter, std::vector<uint8_t>& plain) {
    plain.clear();
    counter = 0;
    if (!key || key_len != 32 || !message || n < 24 + 16) return false;
    if (std::memcmp(message, kSealMagic, 8) != 0) return false;
    auto read_u32 = [&](size_t offset, uint32_t& value) {
        value = 0;
        for (int i = 0; i < 4; ++i) value |= static_cast<uint32_t>(message[offset + i]) << (8 * i);
    };
    uint32_t version = 0;
    uint32_t nbytes = 0;
    read_u32(8, version);
    if (version != kSealVersion) return false;
    for (int i = 0; i < 8; ++i) counter |= static_cast<uint64_t>(message[12 + i]) << (8 * i);
    read_u32(20, nbytes);
    if (nbytes == 0 || nbytes > 64u * 1024u * 1024u) return false;
    if (n != 24u + nbytes + 16u) return false;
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
    for (int i = 0; i < 8; ++i) nonce[i] = static_cast<uint8_t>(counter >> (8 * i));
    nonce[8] = static_cast<uint8_t>(direction);
    uint8_t tag[16];
    std::memcpy(tag, message + 24 + nbytes, 16);
    plain.resize(nbytes);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof(nonce);
    info.pbTag = tag;
    info.cbTag = sizeof(tag);
    ULONG written = 0;
    const NTSTATUS status = BCryptDecrypt(handle, const_cast<PUCHAR>(message + 24), nbytes, &info, nullptr, 0,
                                          plain.data(), nbytes, &written, 0);
    BCryptDestroyKey(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status != 0 || written != nbytes) {
        plain.clear();
        return false;
    }
    return true;
}

}  // namespace opensli
