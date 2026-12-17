#include "bench.hpp"
#include "net/protocol.hpp"
#include "net/session.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>

namespace {
int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    throw std::runtime_error("token must be hex");
}

std::vector<uint8_t> parse_hex(const std::string& text) {
    if (text.size() < 16 || text.size() > 256 || text.size() % 2) throw std::runtime_error("token length");
    std::vector<uint8_t> out(text.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<uint8_t>((nibble(text[i * 2]) << 4) | nibble(text[i * 2 + 1]));
    return out;
}

void read_exact(SOCKET socket, uint8_t* dst, size_t n) {
    size_t got = 0;
    while (got < n) {
        const int read = recv(socket, reinterpret_cast<char*>(dst + got), static_cast<int>(n - got), 0);
        if (read <= 0) throw std::runtime_error("worker connection closed");
        got += static_cast<size_t>(read);
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        bool once = false;
        bool lan = false;
        std::string token_hex;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--once") once = true;
            else if (arg == "--lan") lan = true;
            else if (arg == "--token" && i + 1 < argc) token_hex = argv[++i];
            else throw std::runtime_error("usage: opensli-worker --token HEX [--once]");
        }
        if (lan) throw std::runtime_error("non-loopback requires authenticated encryption");
        const std::vector<uint8_t> token = parse_hex(token_hex);
        Instance instance;
        auto adapters = enumerate(instance.i);
        if (adapters.empty()) throw std::runtime_error("no Vulkan device");
        std::ifstream shader("orbit.spv", std::ios::binary | std::ios::ate);
        if (!shader) throw std::runtime_error("orbit.spv is not in the working directory");
        Pixels code(static_cast<size_t>(shader.tellg()) / 4);
        shader.seekg(0);
        shader.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(code.size() * 4));

        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("WSAStartup failed");
        SOCKET listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(0);
        inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
        if (bind(listen_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listen_socket, 1) != 0) {
            throw std::runtime_error("worker bind failed");
        }
        sockaddr_in bound{};
        int bound_size = sizeof(bound);
        getsockname(listen_socket, reinterpret_cast<sockaddr*>(&bound), &bound_size);
        if (bound.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
            throw std::runtime_error("non-loopback requires authenticated encryption");
        std::cout << "listening 127.0.0.1 " << ntohs(bound.sin_port) << std::endl;
        opensli::WorkerSession session(30000);
        const auto started = std::chrono::steady_clock::now();
        do {
            SOCKET client = accept(listen_socket, nullptr, nullptr);
            if (client == INVALID_SOCKET) throw std::runtime_error("accept failed");
            uint8_t header[16];
            read_exact(client, header, sizeof(header));
            const uint32_t token_len = header[12] | (header[13] << 8) | (header[14] << 16) | (header[15] << 24);
            if (token_len > 128) {
                auto reply = opensli::encode_response(opensli::WorkerStatus::Auth, nullptr, 0);
                send(client, reinterpret_cast<const char*>(reply.data()), static_cast<int>(reply.size()), 0);
                closesocket(client);
                continue;
            }
            std::vector<uint8_t> message(16 + token_len + 20);
            std::memcpy(message.data(), header, 16);
            read_exact(client, message.data() + 16, token_len + 20);
            opensli::DecodedRequest request = opensli::decode_request(message.data(), message.size(), token.data(), token.size());
            std::vector<uint8_t> payload;
            opensli::WorkerStatus status = request.status;
            if (request.ok()) {
                const double now_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
                const opensli::SessionFault fault = session.accept(request.job.tick, session.epoch(), now_ms);
                if (fault == opensli::SessionFault::Timeout) {
                    session.recover_timeout();
                    status = opensli::WorkerStatus::Unavailable;
                } else if (fault != opensli::SessionFault::Ok) status = opensli::WorkerStatus::Auth;
                else if (request.job.w > 1920 || request.job.h > 1080) status = opensli::WorkerStatus::TooLarge;
                else {
                    session.set_inflight(1);
                    Device device(adapters[0], request.job.w, request.job.h, request.job.spp);
                    device.init(code);
                    device.render(request.job.k, true, request.job.tick);
                    device.wait();
                    session.set_inflight(0);
                    const size_t bytes = static_cast<size_t>(device.bytes * request.job.k / 20);
                    payload.assign(static_cast<uint8_t*>(device.stage.ptr), static_cast<uint8_t*>(device.stage.ptr) + bytes);
                    status = opensli::WorkerStatus::Ok;
                }
            }
            auto reply = opensli::encode_response(status, payload.empty() ? nullptr : payload.data(), static_cast<uint32_t>(payload.size()));
            size_t sent = 0;
            while (sent < reply.size()) {
                const int n = send(client, reinterpret_cast<const char*>(reply.data() + sent), static_cast<int>(reply.size() - sent), 0);
                if (n <= 0) break;
                sent += static_cast<size_t>(n);
            }
            closesocket(client);
        } while (!once);
        closesocket(listen_socket);
        WSACleanup();
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "opensli-worker: " << ex.what() << "\n";
        return 1;
    }
}
