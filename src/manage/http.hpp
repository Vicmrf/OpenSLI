#pragma once
#include <string>

namespace opensli {

// HTTP/1.1 on 127.0.0.1 only. One request at a time. Bodies are bounded.
class LoopbackServer {
public:
    LoopbackServer(std::string json, std::string html);
    ~LoopbackServer();
    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    int port() const { return port_; }
    // Blocks until one request is answered or the timeout elapses.
    bool serve_one(int timeout_ms = 5000);

private:
    std::string json_;
    std::string html_;
    int port_ = 0;
    void* listen_ = nullptr;
};

}  // namespace opensli
