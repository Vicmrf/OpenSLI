#include "../net/protocol.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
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
    opensli::OrbitJob job{320, 180, 2, 3, 1};
    auto request = opensli::encode_request(token, sizeof(token), job);
    send(socket_handle, reinterpret_cast<const char*>(request.data()), static_cast<int>(request.size()), 0);
    uint8_t header[20];
    size_t got = 0;
    while (got < sizeof(header)) {
        const int n = recv(socket_handle, reinterpret_cast<char*>(header + got), static_cast<int>(sizeof(header) - got), 0);
        if (n <= 0) {
            std::cerr << "response header failed\n" << output;
            TerminateProcess(process.hProcess, 1);
            return 1;
        }
        got += static_cast<size_t>(n);
    }
    const uint32_t nbytes = header[16] | (header[17] << 8) | (header[18] << 16) | (header[19] << 24);
    std::vector<uint8_t> message(sizeof(header) + nbytes);
    std::memcpy(message.data(), header, sizeof(header));
    got = 0;
    while (got < nbytes) {
        const int n = recv(socket_handle, reinterpret_cast<char*>(message.data() + sizeof(header) + got), static_cast<int>(nbytes - got), 0);
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    closesocket(socket_handle);
    WaitForSingleObject(process.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    WSACleanup();
    opensli::WorkerResponse response = opensli::decode_response(message.data(), sizeof(header) + got);
    const size_t expect = 320ull * 180ull * 4ull * 2ull / 20ull;
    bool nonzero = false;
    for (uint8_t byte : response.payload) nonzero = nonzero || byte != 0;
    if (code != 0 || response.status != opensli::WorkerStatus::Ok || response.payload.size() != expect || !nonzero) {
        std::cerr << "worker status " << static_cast<int>(response.status) << " bytes " << response.payload.size()
                  << " exit " << code << "\n" << output;
        return 1;
    }
    std::cout << "worker payload " << response.payload.size() << " bytes on 127.0.0.1:" << port << "\n";
    std::cout << "PASS worker\n";
    return 0;
}
