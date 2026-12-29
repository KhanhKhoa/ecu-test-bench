#include "net.h"
#include "uds.h"
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

namespace bb {

static void wsa() {
    static bool ok = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    (void)ok;
}
static bool addr(const std::string& ip, uint16_t port, sockaddr_in& a) {
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    return inet_pton(AF_INET, ip.empty() ? "0.0.0.0" : ip.c_str(), &a.sin_addr) == 1;
}
static std::string ipStr(const sockaddr_in& a) {
    char b[32] = {};
    inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
    return b;
}
static bool readable(SOCKET s, int ms) {
    WSAPOLLFD p{s, POLLRDNORM, 0};
    return WSAPoll(&p, 1, ms) > 0;
}
static SOCKET tcpConnect(const std::string& ip, uint16_t port, int ms, std::string& err) {
    wsa();
    sockaddr_in a;
    if (!addr(ip, port, a)) return err = "Invalid IPv4 address: " + ip, INVALID_SOCKET;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    connect(s, (sockaddr*)&a, sizeof a);
    fd_set w, x;
    FD_ZERO(&w); FD_ZERO(&x);
    FD_SET(s, &w); FD_SET(s, &x);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    if (select(0, nullptr, &w, &x, &tv) <= 0 || !FD_ISSET(s, &w)) {
        closesocket(s);
        return err = strf("Cannot connect to %s:%u", ip.c_str(), port), INVALID_SOCKET;
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    BOOL nd = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&nd, sizeof nd);
    return s;
}
static bool sendAll(SOCKET s, const Bytes& d) {
    size_t p = 0;
    while (p < d.size()) {
        int n = ::send(s, (const char*)d.data() + p, (int)(d.size() - p), 0);
        if (n <= 0) return false;
        p += n;
    }
    return true;
}

EthMonitor& ethMonitor() { static EthMonitor m; return m; }
static std::string localOf(SOCKET s) {
    sockaddr_in a{};
    int n = sizeof a;
    getsockname(s, (sockaddr*)&a, &n);
    return ipStr(a) + strf(":%u", ntohs(a.sin_port));
}
void EthMonitor::add(bool tx, const char* proto, uint64_t s, const std::string& peer, const uint8_t* d, size_t n) {
    std::lock_guard l(m);
    if (q.size() >= 20000) q.pop_front();
    q.push_back({nowNs(), tx, proto, localOf((SOCKET)s), peer, Bytes(d, d + n)});
    for (auto& [id, f] : sinks) f(q.back());
}
std::string localIpFor(const std::string& ip) {
    wsa();
    sockaddr_in a;
    std::string r = "0.0.0.0";
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (addr(ip, 9, a) && !connect(s, (sockaddr*)&a, sizeof a)) r = localOf(s), r = r.substr(0, r.find(':'));  // UDP: sends nothing
    closesocket(s);
    return r;
}

std::unique_ptr<NetSocket> NetSocket::udp(const std::string& ip, uint16_t port, Rx rx, std::string& err) {
    wsa();
    sockaddr_in a;
    if (!addr(ip, port, a)) return err = "Invalid IPv4 address: " + ip, nullptr;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    BOOL bc = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&bc, sizeof bc);
    if (bind(s, (sockaddr*)&a, sizeof a)) {
        err = strf("Cannot bind UDP port %u (error %d)", port, WSAGetLastError());
        closesocket(s);
        return nullptr;
    }
    std::unique_ptr<NetSocket> n(new NetSocket);
    n->s_ = s;
    n->rx_ = std::move(rx);
    n->th_ = std::thread([p = n.get()] { p->loop(); });
    return n;
}
std::unique_ptr<NetSocket> NetSocket::tcp(const std::string& ip, uint16_t port, Rx rx, std::string& err) {
    SOCKET s = tcpConnect(ip, port, 2000, err);
    if (s == INVALID_SOCKET) return nullptr;
    std::unique_ptr<NetSocket> n(new NetSocket);
    n->s_ = s;
    n->tcp_ = true;
    n->peer_ = strf("%s:%u", ip.c_str(), port);
    n->rx_ = std::move(rx);
    n->th_ = std::thread([p = n.get()] { p->loop(); });
    return n;
}
NetSocket::~NetSocket() {
    run_ = false;
    if (th_.joinable()) th_.join();
    if (s_ != ~0ull) closesocket(s_);
}
uint16_t NetSocket::localPort() const {
    sockaddr_in a{};
    int n = sizeof a;
    getsockname(s_, (sockaddr*)&a, &n);
    return ntohs(a.sin_port);
}
bool NetSocket::sendTo(const std::string& ip, uint16_t port, const Bytes& d, std::string& err) {
    if (tcp_) {
        if (!sendAll(s_, d)) return err = "TCP connection closed", false;
        ethMonitor().add(true, "TCP", s_, peer_, d.data(), d.size());
        return true;
    }
    sockaddr_in a;
    if (!addr(ip, port, a)) return err = "Invalid IPv4 address: " + ip, false;
    if (sendto(s_, (const char*)d.data(), (int)d.size(), 0, (sockaddr*)&a, sizeof a) < 0)
        return err = strf("UDP send failed (error %d)", WSAGetLastError()), false;
    ethMonitor().add(true, "UDP", s_, strf("%s:%u", ip.c_str(), port), d.data(), d.size());
    return true;
}
void NetSocket::loop() {
    Bytes b(65536);
    while (run_) {
        if (!readable(s_, 50)) continue;
        sockaddr_in a{};
        int al = sizeof a;
        int n = recvfrom(s_, (char*)b.data(), (int)b.size(), 0, (sockaddr*)&a, &al);
        if (tcp_ && n <= 0) { run_ = false; break; }
        if (n < 0) continue;  // e.g. ICMP port unreachable
        std::string ip = ipStr(a);
        ethMonitor().add(false, tcp_ ? "TCP" : "UDP", s_, tcp_ ? peer_ : strf("%s:%u", ip.c_str(), ntohs(a.sin_port)), b.data(), n);
        if (rx_) rx_(ip, ntohs(a.sin_port), Bytes(b.begin(), b.begin() + n));
    }
}

// ---- DoIP (ISO 13400-2) ----
static Bytes doipMsg(uint16_t type, const Bytes& p) {
    uint32_t n = (uint32_t)p.size();
    Bytes b{2, 0xFD, (uint8_t)(type >> 8), (uint8_t)type, (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
    b.insert(b.end(), p.begin(), p.end());
    return b;
}
// Incremental reader: keeps partial messages across timeouts.
struct DoipReader {
    Bytes buf, raw;  // raw: the last message as received
    enum R { Msg, Timeout, Closed, Bad };
    R next(SOCKET s, uint16_t& type, Bytes& p, Clock::time_point dl, std::atomic<bool>* cancel) {
        for (;;) {
            if (buf.size() >= 8) {
                if (buf[0] != (uint8_t)~buf[1]) return Bad;
                uint32_t n = (uint32_t)buf[4] << 24 | buf[5] << 16 | buf[6] << 8 | buf[7];
                if (n > (16u << 20)) return Bad;
                if (buf.size() >= 8ull + n) {
                    type = (uint16_t)(buf[2] << 8 | buf[3]);
                    p.assign(buf.begin() + 8, buf.begin() + 8 + n);
                    raw.assign(buf.begin(), buf.begin() + 8 + n);
                    buf.erase(buf.begin(), buf.begin() + 8 + n);
                    return Msg;
                }
            }
            if (cancel && *cancel) return Timeout;
            auto now = Clock::now();
            auto left = now >= dl ? 0 : std::chrono::duration_cast<std::chrono::milliseconds>(dl - now).count() + 1;
            if (!readable(s, (int)std::min<int64_t>(left, 50))) {
                if (!left) return Timeout;
                continue;
            }
            uint8_t t[8192];
            int n = ::recv(s, (char*)t, sizeof t, 0);
            if (n <= 0) return Closed;
            buf.insert(buf.end(), t, t + n);
        }
    }
};

class DoipTransport : public UdsTransport {
public:
    DoipCfg c;
    SOCKET s = INVALID_SOCKET;
    DoipReader rd;
    std::atomic<bool>* cancel = nullptr;
    std::mutex tx;
    std::string peer;
    ~DoipTransport() override { if (s != INVALID_SOCKET) closesocket(s); }

    bool raw(uint16_t type, const Bytes& p, std::string& err) {
        std::lock_guard l(tx);
        Bytes m = doipMsg(type, p);
        if (!sendAll(s, m)) return err = "DoIP connection closed by ECU", false;
        ethMonitor().add(true, "DoIP", s, peer, m.data(), m.size());
        return true;
    }
    bool next(uint16_t& type, Bytes& p, Clock::time_point dl, std::string& err) {
        for (;;) {
            err.clear();
            auto r = rd.next(s, type, p, dl, cancel);
            if (r == DoipReader::Timeout) return false;
            if (r == DoipReader::Closed) return err = "DoIP connection closed by ECU", false;
            if (r == DoipReader::Bad) return err = "Invalid DoIP header received", false;
            ethMonitor().add(false, "DoIP", s, peer, rd.raw.data(), rd.raw.size());
            if (type == 7) {  // alive check
                if (!raw(8, {(uint8_t)(c.source >> 8), (uint8_t)c.source}, err)) return false;
                continue;
            }
            return true;
        }
    }
    bool open(std::string& err) {
        s = tcpConnect(c.ip, c.port, 2000, err);
        if (s == INVALID_SOCKET) return false;
        peer = strf("%s:%u", c.ip.c_str(), c.port);
        if (!raw(5, {(uint8_t)(c.source >> 8), (uint8_t)c.source, c.activation, 0, 0, 0, 0}, err)) return false;
        uint16_t t;
        Bytes p;
        auto dl = Clock::now() + std::chrono::seconds(2);
        while (next(t, p, dl, err)) {
            if (t != 6 || p.size() < 5) continue;
            if (p[4] == 0x10) return true;
            return err = strf("DoIP routing activation denied (code 0x%02X)", p[4]), false;
        }
        if (err.empty()) err = "No DoIP routing activation response";
        return false;
    }
    bool send(const Bytes& d, std::string& err) override { return to(c.target, d, err); }
    bool sendFunctional(const Bytes& d, std::string& err) override { return to(c.functional, d, err); }
    bool to(uint16_t ta, const Bytes& d, std::string& err) {
        Bytes p{(uint8_t)(c.source >> 8), (uint8_t)c.source, (uint8_t)(ta >> 8), (uint8_t)ta};
        p.insert(p.end(), d.begin(), d.end());
        return raw(0x8001, p, err);
    }
    bool recv(Bytes& d, Clock::time_point dl, std::string& err) override {
        uint16_t t;
        Bytes p;
        while (next(t, p, dl, err)) {
            if (t == 0x8003) return err = strf("DoIP diagnostic message rejected (code 0x%02X)", p.size() > 4 ? p[4] : 0), false;
            if (t == 0) return err = strf("DoIP header rejected (code 0x%02X)", p.empty() ? 0 : p[0]), false;
            if (t != 0x8001 || p.size() < 5) continue;
            if ((p[0] << 8 | p[1]) != c.target || (p[2] << 8 | p[3]) != c.source) continue;
            d.assign(p.begin() + 4, p.end());
            return true;
        }
        return false;
    }
    void flush() override {
        uint16_t t;
        Bytes p;
        std::string e;
        while (next(t, p, Clock::now(), e)) {}
    }
    bool testerPresent(std::string& e) override { return send({0x3E, 0x80}, e); }
};
std::unique_ptr<UdsTransport> makeDoipTransport(const DoipCfg& c, std::string& err, std::atomic<bool>* cancel) {
    auto t = std::make_unique<DoipTransport>();
    t->c = c;
    t->cancel = cancel;
    if (!t->open(err)) return nullptr;
    return t;
}

std::vector<DoipEntity> doipDiscover(const std::string& ip, int ms) {
    std::vector<DoipEntity> out;
    std::mutex m;
    std::string err;
    auto s = NetSocket::udp("", 0, [&](const std::string& from, uint16_t, const Bytes& b) {
        if (b.size() < 40 || b[2] != 0 || b[3] != 4) return;
        DoipEntity e;
        e.ip = from;
        e.vin.assign(b.begin() + 8, b.begin() + 25);
        e.address = (uint16_t)(b[25] << 8 | b[26]);
        e.eid.assign(b.begin() + 27, b.begin() + 33);
        std::lock_guard l(m);
        for (auto& o : out) if (o.ip == e.ip && o.address == e.address) return;
        out.push_back(e);
    }, err);
    if (!s) return out;
    s->sendTo(ip.empty() ? "255.255.255.255" : ip, 13400, doipMsg(1, {}), err);
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    s.reset();
    return out;
}

DoipSimServer::DoipSimServer(uint16_t port) {
    wsa();
    SOCKET l = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a;
    addr("127.0.0.1", port, a);
    if (bind(l, (sockaddr*)&a, sizeof a) || listen(l, 4)) {
        closesocket(l);
        return;
    }
    ls_ = l;
    th_ = std::thread([this] { loop(); });
}
DoipSimServer::~DoipSimServer() {
    run_ = false;
    if (th_.joinable()) th_.join();
    if (ls_ != ~0ull) closesocket(ls_);
}
void DoipSimServer::loop() {
    SimEcu ecu;  // keeps its memory when the connection is lost
    while (run_) {
        if (!readable(ls_, 50)) continue;
        SOCKET s = accept(ls_, nullptr, nullptr);
        if (s == INVALID_SOCKET) continue;
        DoipReader rd;
        bool active = false;
        while (run_) {
            uint16_t t;
            Bytes p;
            auto r = rd.next(s, t, p, Clock::now() + std::chrono::milliseconds(100), nullptr);
            if (r == DoipReader::Timeout) continue;
            if (r != DoipReader::Msg) break;
            if (t == 5 && p.size() >= 7) {
                active = true;
                sendAll(s, doipMsg(6, {p[0], p[1], 0, 1, 0x10, 0, 0, 0, 0}));
            } else if (t == 0x8001 && p.size() > 4) {
                Bytes back{0, 1, p[0], p[1]};
                int ta = p[2] << 8 | p[3];
                bool ok = active && (ta == 1 || ta == 0xE400), reset = false;
                Bytes ack = back;
                ack.push_back(ok ? 0 : 3);
                sendAll(s, doipMsg(ok ? 0x8002 : 0x8003, ack));
                if (!ok) continue;
                for (auto& x : ecu.handle(Bytes(p.begin() + 4, p.end()))) {
                    Bytes m = back;
                    m.insert(m.end(), x.begin(), x.end());
                    sendAll(s, doipMsg(0x8001, m));
                    reset |= x[0] == 0x51;
                }
                if (reset) break;  // like a real ECU, a reset drops the connection
            }
        }
        closesocket(s);
    }
}

}  // namespace bb
