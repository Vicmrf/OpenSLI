#include "../net/protocol.hpp"
#include "../net/seal.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

int main() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring path = self;
    const auto slash = path.find_last_of(L"\\/");
    const std::wstring dir = path.substr(0, slash);
    const std::wstring exe = dir + L"\\opensli-worker.exe";
    std::wstring command = L"\"" + exe + L"\" --once --token 0011223344556677";
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) return 1;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &startup, &process)) {
        std::cerr << "worker did not start\n";
        return 1;
    }
    CloseHandle(write_pipe);
    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline && output.find('\n') == std::string::npos) {
        DWORD available = 0;
        if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) && available) {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (ReadFile(read_pipe, chunk.data(), available, &read, nullptr)) {
                chunk.resize(read);
                output += chunk;
            }
        } else if (WaitForSingleObject(process.hProcess, 50) == WAIT_OBJECT_0) {
            break;
        }
    }
    if (output.find("listening ") == std::string::npos) {
        std::cerr << output << "\n";
        TerminateProcess(process.hProcess, 1);
        return 1;
    }
    const int port = std::stoi(output.substr(output.rfind(' ') + 1));
    WSADATA data{};
    WSAStartup(MAKEWORD(2, 2), &data);
    SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    DWORD timeout = 20000;
    setsockopt(socket_handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (connect(socket_handle, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        std::cerr << "connect failed\n";
        TerminateProcess(process.hProcess, 1);
        return 1;
    }
    const uint8_t token[] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
    std::array<uint8_t, 32> key{};
    if (!opensli::token_key(token, sizeof(token), key)) return 1;
    opensli::NonceStore client_nonces;
    if (!opensli::NonceStore::open("client-nonce.bin", client_nonces)) return 1;
    auto exchange_on = [&](SOCKET client, const opensli::OrbitJob& job, opensli::WorkerResponse& reply) {
        uint32_t salt = 0;
        uint64_t counter = 0;
        if (!client_nonces.issue(salt, counter)) return false;
        auto plain = opensli::encode_request(token, sizeof(token), job);
        auto sealed = opensli::seal_buffer(key.data(), key.size(), plain.data(), plain.size(), salt, counter, 0);
        if (sealed.empty()) return false;
        size_t sent = 0;
        while (sent < sealed.size()) {
            const int n = send(client, reinterpret_cast<const char*>(sealed.data() + sent), static_cast<int>(sealed.size() - sent), 0);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        uint8_t header[opensli::kSealHeaderBytes];
        size_t got = 0;
        while (got < sizeof(header)) {
            const int n = recv(client, reinterpret_cast<char*>(header + got), static_cast<int>(sizeof(header) - got), 0);
            if (n <= 0) return false;
            got += static_cast<size_t>(n);
        }
        const opensli::SealHeader parsed = opensli::parse_seal_header(header, sizeof(header));
        if (!parsed.ok || parsed.nbytes > opensli::kMaxPayload) return false;
        std::vector<uint8_t> message(opensli::kSealHeaderBytes + parsed.nbytes + 16u);
        std::memcpy(message.data(), header, opensli::kSealHeaderBytes);
        got = 0;
        while (got < parsed.nbytes + 16u) {
            const int n = recv(client, reinterpret_cast<char*>(message.data() + opensli::kSealHeaderBytes + got),
                               static_cast<int>(parsed.nbytes + 16u - got), 0);
            if (n <= 0) return false;
            got += static_cast<size_t>(n);
        }
        std::vector<uint8_t> opened;
        uint32_t response_salt = 0;
        uint64_t response_counter = 0;
        if (!opensli::open_buffer(key.data(), key.size(), message.data(), message.size(), 1, response_salt, response_counter, opened))
            return false;
        reply = opensli::decode_response(opened.data(), opened.size());
        return true;
    };
    opensli::OrbitJob job{320, 180, 2, 3, 1};
    opensli::WorkerResponse response;
    if (!exchange_on(socket_handle, job, response)) {
        std::cerr << "sealed response failed\n" << output;
        TerminateProcess(process.hProcess, 1);
        return 1;
    }
    closesocket(socket_handle);
    WaitForSingleObject(process.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    const size_t expect = 320ull * 180ull * 4ull * 2ull / 20ull;
    bool nonzero = false;
    for (uint8_t byte : response.payload) nonzero = nonzero || byte != 0;
    if (code != 0 || response.status != opensli::WorkerStatus::Ok || response.payload.size() != expect || !nonzero) {
        std::cerr << "worker status " << static_cast<int>(response.status) << " bytes " << response.payload.size()
                  << " exit " << code << "\n" << output;
        return 1;
    }
    std::cout << "worker payload " << response.payload.size() << " bytes on 127.0.0.1:" << port << "\n";

    auto spawn = [&](const std::wstring& args, PROCESS_INFORMATION& child, HANDLE& pipe, std::string& text) {
        SECURITY_ATTRIBUTES inherited = security;
        HANDLE child_write = nullptr;
        if (!CreatePipe(&pipe, &child_write, &inherited, 0)) return false;
        SetHandleInformation(pipe, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW info{};
        info.cb = sizeof(info);
        info.dwFlags = STARTF_USESTDHANDLES;
        info.hStdOutput = child_write;
        info.hStdError = child_write;
        std::wstring line = L"\"" + exe + L"\" " + args;
        const BOOL created = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &info, &child);
        CloseHandle(child_write);
        if (!created) return false;
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (std::chrono::steady_clock::now() < limit && text.find('\n') == std::string::npos) {
            DWORD available = 0;
            if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available) {
                std::string chunk(available, '\0');
                DWORD read = 0;
                if (ReadFile(pipe, chunk.data(), available, &read, nullptr)) {
                    chunk.resize(read);
                    text += chunk;
                }
            } else if (WaitForSingleObject(child.hProcess, 50) == WAIT_OBJECT_0) break;
        }
        DWORD available = 0;
        if (PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available) {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (ReadFile(pipe, chunk.data(), available, &read, nullptr)) {
                chunk.resize(read);
                text += chunk;
            }
        }
        return true;
    };
    PROCESS_INFORMATION blocked{};
    HANDLE blocked_pipe = nullptr;
    std::string blocked_text;
    if (!spawn(L"--once --lan --token 0011223344556677", blocked, blocked_pipe, blocked_text)) return 1;
    WaitForSingleObject(blocked.hProcess, 5000);
    DWORD blocked_code = 0;
    GetExitCodeProcess(blocked.hProcess, &blocked_code);
    CloseHandle(blocked.hThread);
    CloseHandle(blocked.hProcess);
    CloseHandle(blocked_pipe);
    if (blocked_code == 0 || blocked_text.find("listening") != std::string::npos ||
        blocked_text.find("authenticated encryption") == std::string::npos) {
        std::cerr << "lan worker was not refused\n" << blocked_text;
        return 1;
    }

    PROCESS_INFORMATION replay_process{};
    HANDLE replay_pipe = nullptr;
    std::string replay_text;
    if (!spawn(L"--token 0011223344556677", replay_process, replay_pipe, replay_text) ||
        replay_text.find("listening ") == std::string::npos) {
        std::cerr << "replay worker did not listen\n" << replay_text;
        if (replay_process.hProcess) TerminateProcess(replay_process.hProcess, 1);
        return 1;
    }
    const int replay_port = std::stoi(replay_text.substr(replay_text.rfind(' ') + 1));
    auto exchange = [&](uint32_t tick, opensli::WorkerResponse& reply) {
        SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        DWORD wait_ms = 20000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&wait_ms), sizeof(wait_ms));
        sockaddr_in endpoint = address;
        endpoint.sin_port = htons(static_cast<u_short>(replay_port));
        if (connect(client, reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint)) != 0) {
            closesocket(client);
            return false;
        }
        opensli::OrbitJob again = job;
        again.tick = tick;
        const bool ok = exchange_on(client, again, reply);
        closesocket(client);
        return ok;
    };
    SOCKET dropped = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in drop_endpoint = address;
    drop_endpoint.sin_port = htons(static_cast<u_short>(replay_port));
    if (connect(dropped, reinterpret_cast<sockaddr*>(&drop_endpoint), sizeof(drop_endpoint)) != 0) {
        std::cerr << "drop connect failed\n";
        TerminateProcess(replay_process.hProcess, 1);
        return 1;
    }
    const char partial[4] = {1, 2, 3, 4};
    send(dropped, partial, 4, 0);
    closesocket(dropped);
    opensli::WorkerResponse first_live;
    opensli::WorkerResponse repeated;
    const bool live_ok = exchange(3, first_live) && exchange(3, repeated);
    TerminateProcess(replay_process.hProcess, 1);
    CloseHandle(replay_process.hThread);
    CloseHandle(replay_process.hProcess);
    CloseHandle(replay_pipe);
    if (!live_ok || first_live.status != opensli::WorkerStatus::Ok || first_live.payload.size() != expect ||
        repeated.status != opensli::WorkerStatus::Auth || !repeated.payload.empty()) {
        std::cerr << "replay status " << static_cast<int>(repeated.status) << " bytes " << repeated.payload.size() << "\n";
        return 1;
    }
    WSACleanup();
    std::cout << "PASS worker\n";
    return 0;
}
