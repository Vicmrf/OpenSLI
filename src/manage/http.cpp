#include "http.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdexcept>
#include <string>

namespace opensli {
namespace {
struct Winsock {
    Winsock() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("WSAStartup failed");
    }
    ~Winsock() { WSACleanup(); }
};

std::string response_for(const std::string& request, const std::string& json, const std::string& html) {
    if (request.size() > 8192) return "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    const auto line_end = request.find("\r\n");
    const std::string line = request.substr(0, line_end == std::string::npos ? request.size() : line_end);
    std::string body;
    std::string type = "text/plain; charset=utf-8";
    int status = 404;
    std::string reason = "Not Found";
    if (line.rfind("GET /health ", 0) == 0 || line == "GET /health") {
        body = json;
        type = "application/json; charset=utf-8";
        status = 200;
        reason = "OK";
    } else if (line.rfind("GET / ", 0) == 0 || line == "GET /") {
        body = html;
        type = "text/html; charset=utf-8";
        status = 200;
        reason = "OK";
    } else if (line.rfind("GET ", 0) != 0) {
        status = 400;
        reason = "Bad Request";
    }
    return "HTTP/1.1 " + std::to_string(status) + " " + reason +
           "\r\nContent-Type: " + type +
           "\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}
}  // namespace

LoopbackServer::LoopbackServer(std::string json, std::string html) : json_(std::move(json)), html_(std::move(html)) {
    static Winsock winsock;
    SOCKET listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_socket == INVALID_SOCKET) throw std::runtime_error("socket failed");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(0);
    if (inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1) {
        closesocket(listen_socket);
        throw std::runtime_error("loopback address failed");
    }
    if (bind(listen_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(listen_socket, 1) != 0) {
        closesocket(listen_socket);
        throw std::runtime_error("bind failed");
    }
    sockaddr_in bound{};
    int size = sizeof(bound);
    if (getsockname(listen_socket, reinterpret_cast<sockaddr*>(&bound), &size) != 0 || bound.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
        closesocket(listen_socket);
        throw std::runtime_error("server is not bound to loopback");
    }
    port_ = ntohs(bound.sin_port);
    listen_ = reinterpret_cast<void*>(listen_socket);
}

LoopbackServer::~LoopbackServer() {
    if (listen_) closesocket(reinterpret_cast<SOCKET>(listen_));
}

bool LoopbackServer::serve_one(int timeout_ms) {
    SOCKET listen_socket = reinterpret_cast<SOCKET>(listen_);
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(listen_socket, &read_set);
    timeval wait{};
    wait.tv_sec = timeout_ms / 1000;
    wait.tv_usec = (timeout_ms % 1000) * 1000;
    const int ready = select(0, &read_set, nullptr, nullptr, &wait);
    if (ready <= 0) return false;
    SOCKET client = accept(listen_socket, nullptr, nullptr);
    if (client == INVALID_SOCKET) return false;
    std::string request;
    char buffer[1024];
    while (request.size() < 8192) {
        const int n = recv(client, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        request.append(buffer, buffer + n);
        if (request.find("\r\n\r\n") != std::string::npos) break;
    }
    const std::string response = response_for(request, json_, html_);
    size_t sent = 0;
    while (sent < response.size()) {
        const int n = send(client, response.data() + sent, static_cast<int>(response.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    closesocket(client);
    return true;
}

}  // namespace opensli
