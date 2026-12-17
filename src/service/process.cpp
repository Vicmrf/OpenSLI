#include "process.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <chrono>
#include <filesystem>

namespace opensli {
namespace {
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int chars = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), chars);
    return out;
}
}  // namespace

ProcessResult run_bounded(const std::wstring& executable, const std::wstring& command, double budget_ms, size_t max_output,
                           const std::atomic<bool>* cancel) {
    ProcessResult result;
    if (executable.empty() || budget_ms <= 0 || max_output == 0 || max_output > 1024 * 1024) {
        result.error = "invalid process request";
        return result;
    }
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        result.error = "CreatePipe failed";
        return result;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    PROCESS_INFORMATION process{};
    std::wstring mutable_command = command;
    const BOOL created = CreateProcessW(executable.c_str(), mutable_command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &process);
    CloseHandle(write_pipe);
    if (!created) {
        CloseHandle(read_pipe);
        result.error = "CreateProcess failed";
        return result;
    }
    result.ran = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(budget_ms);
    std::string output;
    for (;;) {
        const DWORD remaining = static_cast<DWORD>(std::max(0.0, std::chrono::duration<double, std::milli>(deadline - std::chrono::steady_clock::now()).count()));
        const DWORD wait = WaitForSingleObject(process.hProcess, output.size() >= max_output ? 0 : std::min<DWORD>(remaining, 50));
        DWORD available = 0;
        if (PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr) && available) {
            const size_t room = max_output - output.size();
            std::string chunk(std::min<size_t>(available, room), '\0');
            DWORD read = 0;
            if (ReadFile(read_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr)) {
                chunk.resize(read);
                output += chunk;
            }
        }
        if (wait == WAIT_OBJECT_0) break;
        if (cancel && cancel->load()) {
            TerminateProcess(process.hProcess, 1);
            result.cancelled = true;
            WaitForSingleObject(process.hProcess, 2000);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline || output.size() >= max_output) {
            TerminateProcess(process.hProcess, 1);
            result.timed_out = true;
            WaitForSingleObject(process.hProcess, 2000);
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    result.exit_code = static_cast<int>(code);
    result.output = std::move(output);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(read_pipe);
    return result;
}

ProcessResult run_llama(const LlamaRequest& request) {
    ProcessResult result;
    if (request.executable.empty() || request.model.empty()) {
        result.error = "llama.cpp is not configured";
        return result;
    }
    if (request.prompt.size() > 2048) {
        result.error = "prompt exceeds 2048 bytes";
        return result;
    }
    if (!std::filesystem::exists(request.model)) {
        result.error = "model file is missing";
        return result;
    }
    const int tokens = std::max(1, std::min(request.max_tokens, 64));
    std::wstring command = L"\"" + widen(request.executable) + L"\" -m \"" + widen(request.model) + L"\" -p \"" +
                           widen(request.prompt) + L"\" -n " + std::to_wstring(tokens) + L" --no-display-prompt";
    return run_bounded(widen(request.executable), command, request.budget_ms, 65536);
}

ProcessResult probe_comfy(const std::string& base_url, int timeout_ms) {
    ProcessResult result;
    const std::string prefix = "http://127.0.0.1:";
    if (base_url.rfind(prefix, 0) != 0) {
        result.error = "ComfyUI calls are limited to http://127.0.0.1";
        return result;
    }
    const auto slash = base_url.find('/', prefix.size());
    const std::string port_text = base_url.substr(prefix.size(), slash == std::string::npos ? std::string::npos : slash - prefix.size());
    const std::string path = slash == std::string::npos ? "/" : base_url.substr(slash);
    int port = 0;
    try {
        port = std::stoi(port_text);
    } catch (const std::exception&) {
        result.error = "invalid ComfyUI port";
        return result;
    }
    if (port <= 0 || port > 65535) {
        result.error = "invalid ComfyUI port";
        return result;
    }
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        result.error = "WSAStartup failed";
        return result;
    }
    SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_handle == INVALID_SOCKET) {
        WSACleanup();
        result.error = "socket failed";
        return result;
    }
    u_long mode = 1;
    ioctlsocket(socket_handle, FIONBIO, &mode);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    connect(socket_handle, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    fd_set write_set;
    FD_ZERO(&write_set);
    FD_SET(socket_handle, &write_set);
    timeval wait{};
    wait.tv_sec = timeout_ms / 1000;
    wait.tv_usec = (timeout_ms % 1000) * 1000;
    if (select(0, nullptr, &write_set, nullptr, &wait) <= 0) {
        closesocket(socket_handle);
        WSACleanup();
        result.error = "ComfyUI is not reachable";
        return result;
    }
    mode = 0;
    ioctlsocket(socket_handle, FIONBIO, &mode);
    const std::string request = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    send(socket_handle, request.data(), static_cast<int>(request.size()), 0);
    std::string response;
    char buffer[512];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline && response.size() < 4096) {
        const int n = recv(socket_handle, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        response.append(buffer, buffer + n);
    }
    closesocket(socket_handle);
    WSACleanup();
    result.ran = true;
    result.output = response;
    if (response.find("200") == std::string::npos) result.error = "ComfyUI probe did not return 200";
    else result.exit_code = 0;
    return result;
}

}  // namespace opensli
