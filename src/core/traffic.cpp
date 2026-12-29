#include "traffic.h"
#include "config.h"
#include <algorithm>

namespace bb {

TrafficLog::TrafficLog(CanPort& port, const std::string& canPath, const std::string& ethPath) : port_(port) {
    can_.path = canPath;
    eth_.path = ethPath;
    start_ = std::chrono::system_clock::now();
    t0_ = nowNs();
    const size_t limit = 2000000;  // only reached if the disk does not keep up
    canSub_ = port_.hub.subscribe([this](const CanFrame& f) {
        std::lock_guard l(m_);
        if (cq_.size() < limit) cq_.push_back(f);
        else can_.lost++;
    });
    ethSub_ = ethMonitor().subscribe([this](const EthEvent& e) {
        std::lock_guard l(m_);
        if (eq_.size() < limit / 20) eq_.push_back(e);
        else eth_.lost++;
    });
    th_ = std::thread([this] { loop(); });
}

void TrafficLog::stop() {
    if (!th_.joinable()) return;
    port_.hub.unsubscribe(canSub_);
    ethMonitor().unsubscribe(ethSub_);
    { std::lock_guard l(m_); run_ = false; }
    cv_.notify_all();
    th_.join();
    for (auto* f : {&can_, &eth_}) {
        if (f->f && fclose(f->f)) f->bad = true;
        f->f = nullptr;
        if (f->bad) error += (error.empty() ? "" : "; ") + ("Cannot write " + f->path);
    }
}

void TrafficLog::write(File& f, const std::string& data, const std::string& header) {
    if (data.empty() || f.bad) return;
    if (!f.f) {
        f.f = _wfopen(widen(f.path).c_str(), L"wb");
        if (!f.f || fwrite(header.data(), 1, header.size(), f.f) != header.size()) { f.bad = true; return; }
    }
    // flushed every time: the log survives a crash
    if (fwrite(data.data(), 1, data.size(), f.f) != data.size() || fflush(f.f)) f.bad = true;
}

static void le(std::string& s, uint32_t v, int n) { for (int i = 0; i < n; i++) s += (char)(v >> (8 * i)); }
static void be(std::string& s, uint32_t v, int n) { for (int i = n; i--;) s += (char)(v >> (8 * i)); }

void TrafficLog::loop() {
    std::string pcap;  // nanosecond resolution, link type 101: packets start with the IP header
    le(pcap, 0xA1B23C4D, 4); le(pcap, 2, 2); le(pcap, 4, 2); le(pcap, 0, 4); le(pcap, 0, 4); le(pcap, 262144, 4); le(pcap, 101, 4);
    for (bool run = true; run;) {
        std::vector<CanFrame> c;
        std::vector<EthEvent> e;
        {
            std::unique_lock l(m_);
            cv_.wait_for(l, std::chrono::milliseconds(200), [&] { return !run_; });
            run = run_;
            c.swap(cq_);
            e.swap(eq_);
        }
        std::stable_sort(c.begin(), c.end(), [](auto& a, auto& b) { return a.t < b.t; });  // several channels
        std::string s;
        for (auto& f : c) s += ascLine(f, t0_);
        write(can_, s, ascHeader(start_));
        can_.count += c.size();
        s.clear();
        for (auto& x : e) s += packet(x);
        write(eth_, s, pcap);
        eth_.count += e.size();
    }
}

// The operating system hands over payload only, so the IP and TCP/UDP headers are rebuilt from the addresses.
std::string TrafficLog::packet(const EthEvent& e) {
    auto split = [](const std::string& s, uint32_t& ip, uint32_t& port) {
        unsigned a = 0, b = 0, c = 0, d = 0, p = 0;
        sscanf_s(s.c_str(), "%u.%u.%u.%u:%u", &a, &b, &c, &d, &p);
        ip = a << 24 | b << 16 | c << 8 | d;
        port = p;
    };
    uint32_t lip, lport, rip, rport;
    std::string local = e.local;
    if (local.rfind("0.0.0.0:", 0) == 0) {  // socket bound to all addresses
        std::string to = e.peer.substr(0, e.peer.find(':'));
        auto it = route_.find(to);
        if (it == route_.end()) it = route_.emplace(to, localIpFor(to)).first;
        local = it->second + local.substr(7);
    }
    split(local, lip, lport);
    split(e.peer, rip, rport);
    uint32_t src = e.tx ? lip : rip, dst = e.tx ? rip : lip, sp = e.tx ? lport : rport, dp = e.tx ? rport : lport;
    bool udp = e.proto == "UDP";
    auto& q = seq_.try_emplace(local + ">" + e.peer, 1, 1).first->second;
    uint64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(start_.time_since_epoch()).count() + (int64_t)(e.t - t0_);
    auto sum = [](const std::string& s, uint32_t c) {
        for (size_t i = 0; i < s.size(); i++) c += (uint32_t)(uint8_t)s[i] << (i & 1 ? 0 : 8), c = (c & 0xFFFF) + (c >> 16);
        return c;
    };
    std::string out;
    size_t pos = 0;
    do {
        size_t n = std::min<size_t>(e.data.size() - pos, 65000);
        std::string l4;
        be(l4, sp, 2); be(l4, dp, 2);
        if (udp) be(l4, (uint32_t)n + 8, 2), be(l4, 0, 2);
        else {
            uint32_t &mine = e.tx ? q.first : q.second, other = e.tx ? q.second : q.first;
            be(l4, mine, 4); be(l4, other, 4); be(l4, 0x5018, 2); be(l4, 0xFFFF, 2); be(l4, 0, 2); be(l4, 0, 2);
            mine += (uint32_t)n;
        }
        l4.append((const char*)e.data.data() + pos, n);
        std::string pseudo;
        be(pseudo, src, 4); be(pseudo, dst, 4); be(pseudo, udp ? 17 : 6, 2); be(pseudo, (uint32_t)l4.size(), 2);
        uint32_t ck = ~sum(l4, sum(pseudo, 0)) & 0xFFFF;
        if (udp && !ck) ck = 0xFFFF;
        size_t at = udp ? 6 : 16;
        l4[at] = (char)(ck >> 8);
        l4[at + 1] = (char)ck;
        std::string ip;
        be(ip, 0x4500, 2); be(ip, (uint32_t)l4.size() + 20, 2); be(ip, 0, 2); be(ip, 0x4000, 2); be(ip, 0x4000 | (udp ? 17 : 6), 2); be(ip, 0, 2); be(ip, src, 4); be(ip, dst, 4);
        ck = ~sum(ip, 0) & 0xFFFF;
        ip[10] = (char)(ck >> 8);
        ip[11] = (char)ck;
        uint32_t len = (uint32_t)(ip.size() + l4.size());
        le(out, (uint32_t)(ns / 1000000000), 4); le(out, (uint32_t)(ns % 1000000000), 4); le(out, len, 4); le(out, len, 4);
        out += ip + l4;
        pos += n;
    } while (pos < e.data.size());
    return out;
}

std::vector<LogFile> TrafficLog::files() const {
    std::vector<LogFile> v;
    auto add = [&](const char* label, const File& f, const char* unit) {
        if (f.count && !f.bad) v.push_back({label, f.path, strf("%zu %s", f.count, unit) + (f.lost ? strf(", %zu lost because the disk was too slow", f.lost) : "")});
    };
    add("CAN log", can_, "frames");
    add("Ethernet log", eth_, "messages");
    return v;
}

}  // namespace bb
