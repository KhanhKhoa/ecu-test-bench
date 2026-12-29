#pragma once
#include "common.h"

namespace bb {
struct EthEvent {
    uint64_t t = 0;
    bool tx = false;
    std::string proto, local, peer;  // "UDP"/"TCP"/"DoIP", "ip:port"
    Bytes data;
};
// Diagnostic and socket traffic of this tool, for the Ethernet monitor.
struct EthMonitor {
    std::mutex m;
    std::deque<EthEvent> q;
    void add(bool tx, const char* proto, uint64_t socket, const std::string& peer, const uint8_t* d, size_t n);
    using Sink = std::function<void(const EthEvent&)>;  // must only enqueue
    int subscribe(Sink s) { std::lock_guard l(m); sinks[++last] = std::move(s); return last; }
    void unsubscribe(int id) { std::lock_guard l(m); sinks.erase(id); }
private:
    std::map<int, Sink> sinks;
    int last = 0;
};
EthMonitor& ethMonitor();
std::string localIpFor(const std::string& peerIp);  // address of this PC that Windows uses to reach the peer

// UDP or TCP client socket with a receive thread.
class NetSocket {
public:
    using Rx = std::function<void(const std::string& ip, uint16_t port, const Bytes&)>;
    ~NetSocket();
    static std::unique_ptr<NetSocket> udp(const std::string& localIp, uint16_t localPort, Rx rx, std::string& err);
    static std::unique_ptr<NetSocket> tcp(const std::string& ip, uint16_t port, Rx rx, std::string& err);
    bool sendTo(const std::string& ip, uint16_t port, const Bytes& d, std::string& err);  // ip/port ignored for TCP
    uint16_t localPort() const;
    bool alive() const { return run_; }
private:
    void loop();
    uint64_t s_ = ~0ull;
    bool tcp_ = false;
    std::string peer_;
    std::atomic<bool> run_{true};
    Rx rx_;
    std::thread th_;
};
}  // namespace bb
