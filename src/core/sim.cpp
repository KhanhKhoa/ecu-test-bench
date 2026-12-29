#include "engine.h"
#include "flash.h"
#include "uds.h"

namespace bb {

SimEcu::SimEcu() {
    std::string vin = "KBENCH000SIMECU01";
    did_[0xF190] = Bytes(vin.begin(), vin.end());
    did_[0xF195] = {1, 0, 3};
    did_[0x0100] = {0x12, 0x34};
    dtc_ = {0x123456, 0xC10087};
}

void SimEcu::write(uint32_t a, const uint8_t* d, size_t n) {
    for (; n--; a++) {
        auto& p = mem_[a >> 12];
        if (p.empty()) p.assign(4096, 0xFF);
        p[a & 4095] = *d++;
    }
}
bool SimEcu::erased(uint64_t a, uint64_t e, bool take) {
    if (e <= 0x08000000 || a >= 0x10000000) return true;  // RAM
    for (auto& r : erased_) if (r.first <= a && r.second >= e) {
        if (take) {
            auto rest = std::make_pair(e, r.second);
            r.second = a;
            erased_.push_back(rest);
        }
        return true;
    }
    return false;
}
// 0x23, 0x34, 0x36, 0x37 and the routines erase (FF00) and check CRC (0202)
std::vector<Bytes> SimEcu::download(const Bytes& q) {
    auto neg = [&](uint8_t n) { return std::vector<Bytes>{{0x7F, q[0], n}}; };
    // <addressAndLengthFormatIdentifier> <address> <size>
    auto range = [&](size_t at, uint64_t& a, uint64_t& n) {
        if (q.size() <= at) return false;
        size_t la = q[at] & 15, ln = q[at] >> 4;
        if (!la || !ln || la > 8 || ln > 8 || q.size() != at + 1 + la + ln) return false;
        a = n = 0;
        for (size_t i = 0; i < la; i++) a = a << 8 | q[at + 1 + i];
        for (size_t i = 0; i < ln; i++) n = n << 8 | q[at + 1 + la + i];
        return true;
    };
    auto valid = [](uint64_t a, uint64_t n) { return n && a <= 0xFFFFFFFF && n <= 0x100000000 - a; };
    uint64_t a = 0, n = 0;
    switch (q[0]) {
    case 0x23: {
        if (!range(1, a, n)) return neg(0x13);
        if (!valid(a, n) || n > 4000) return neg(0x31);
        Bytes r{0x63};
        for (; n--; a++) {
            auto p = mem_.find((uint32_t)a >> 12);
            r.push_back(p == mem_.end() ? 0xFF : p->second[a & 4095]);
        }
        return {r};
    }
    case 0x34:
        if (!range(2, a, n)) return neg(0x13);
        if (active_) return neg(0x22);
        if (!valid(a, n)) return neg(0x31);
        if (!erased(a, a + n, true)) return neg(0x70);
        active_ = true;
        done_ = false;
        next_ = 1;
        blocks_ = 0;
        addr_ = (uint32_t)a;
        size_ = (uint32_t)n;
        got_.clear();
        return {{0x74, 0x20, 0x04, 0x02}};  // up to 1026 bytes including SID and counter
    case 0x36:
        if (!active_) return neg(0x24);
        if (q.size() < 3 || q.size() > 0x402) return neg(0x13);
        if (blocks_ && q[1] == (uint8_t)(next_ - 1)) return {{0x76, q[1]}};  // repeated block
        if (q[1] != next_) return neg(0x73);
        if (got_.size() + q.size() - 2 > size_) return neg(0x71);
        write(addr_ + (uint32_t)got_.size(), q.data() + 2, q.size() - 2);
        got_.insert(got_.end(), q.begin() + 2, q.end());
        next_++;
        blocks_++;
        return {{0x76, q[1]}};
    case 0x37:
        if (!active_ || got_.size() != size_) return neg(0x24);
        active_ = false;
        done_ = true;
        return {{0x77}};
    }
    if (q[2] == 0xFF) {  // erase: 31 01 FF 00 44 <address> <size>
        if (!range(4, a, n)) return neg(0x13);
        if (!valid(a, n)) return neg(0x31);
        for (auto p = mem_.lower_bound((uint32_t)(a >> 12)); p != mem_.end() && (uint64_t)p->first << 12 < a + n; ++p)
            for (uint64_t x = 0; x < 4096; x++) {
                uint64_t at = ((uint64_t)p->first << 12) + x;
                if (at >= a && at < a + n) p->second[x] = 0xFF;
            }
        erased_.push_back({a, a + n});
        return {{0x7F, 0x31, 0x78}, {0x71, 1, 0xFF, 0, 0}};
    }
    if (q.size() != 8) return neg(0x13);  // check: 31 01 02 02 <CRC-32 of the last download>
    if (!done_) return neg(0x24);
    uint32_t want = (uint32_t)q[4] << 24 | q[5] << 16 | q[6] << 8 | q[7];
    return {{0x71, 1, 2, 2, (uint8_t)(want != crc32(got_.data(), got_.size()))}};
}

std::vector<Bytes> SimEcu::handle(const Bytes& q) {
    std::lock_guard lock(m_);
    if (q.empty()) return {};
    uint8_t sid = q[0];
    auto neg = [&](uint8_t n) { return std::vector<Bytes>{{0x7F, sid, n}}; };
    uint8_t sub = q.size() > 1 ? q[1] & 0x7F : 0;
    bool quiet = q.size() > 1 && (q[1] & 0x80);
    auto pos = [&](Bytes b) { return quiet ? std::vector<Bytes>{} : std::vector<Bytes>{std::move(b)}; };
    switch (sid) {
    case 0x10:
        if (q.size() != 2) return neg(0x13);
        if (sub < 1 || sub > 3) return neg(0x12);
        session_ = sub;
        unlocked_ = active_ = false;
        return pos({0x50, sub, 0, 0x32, 1, 0xF4});
    case 0x11:
        if (q.size() != 2) return neg(0x13);
        if (sub < 1 || sub > 3) return neg(0x12);
        session_ = 1;
        unlocked_ = active_ = done_ = false;
        return pos({0x51, sub});
    case 0x3E:
        if (q.size() != 2) return neg(0x13);
        return sub ? neg(0x12) : pos({0x7E, 0});
    case 0x22: {
        if (q.size() < 3 || q.size() % 2 == 0) return neg(0x13);
        Bytes r{0x62};
        for (size_t i = 1; i < q.size(); i += 2) {
            auto it = did_.find((uint16_t)(q[i] << 8 | q[i + 1]));
            if (it == did_.end()) continue;
            r.insert(r.end(), {q[i], q[i + 1]});
            r.insert(r.end(), it->second.begin(), it->second.end());
        }
        return r.size() == 1 ? neg(0x31) : std::vector<Bytes>{r};
    }
    case 0x2E:
        if (q.size() < 4) return neg(0x13);
        if (session_ == 1) return neg(0x7F);
        if (!unlocked_) return neg(0x33);
        did_[(uint16_t)(q[1] << 8 | q[2])] = Bytes(q.begin() + 3, q.end());
        return {{0x6E, q[1], q[2]}};
    case 0x27:
        if (q.size() < 2) return neg(0x13);
        if (session_ == 1) return neg(0x7F);
        if (sub == 1) {
            seed_ = unlocked_ ? 0 : (uint32_t)(nowNs() | 1);
            return pos({0x67, 1, (uint8_t)(seed_ >> 24), (uint8_t)(seed_ >> 16), (uint8_t)(seed_ >> 8), (uint8_t)seed_});
        }
        if (sub == 2) {  // demo algorithm: key = ~seed
            if (q.size() != 6) return neg(0x13);
            if (!seed_) return neg(0x24);
            uint32_t k = (uint32_t)q[2] << 24 | q[3] << 16 | q[4] << 8 | q[5];
            bool good = k == ~seed_;
            seed_ = 0;
            if (!good) return neg(0x35);
            unlocked_ = true;
            return pos({0x67, 2});
        }
        return neg(0x12);
    case 0x14:
        if (q.size() != 4) return neg(0x13);
        dtc_.clear();
        return {{0x54}};
    case 0x19: {
        if (sub != 2) return neg(0x12);
        if (q.size() != 3) return neg(0x13);
        Bytes r{0x59, 2, 0xFF};
        for (uint32_t d : dtc_) r.insert(r.end(), {(uint8_t)(d >> 16), (uint8_t)(d >> 8), (uint8_t)d, 0x2F});
        return pos(r);
    }
    case 0x28:
        if (q.size() < 3) return neg(0x13);
        return sub > 3 ? neg(0x12) : session_ == 1 ? neg(0x7F) : pos({0x68, sub});
    case 0x85:
        if (q.size() < 2) return neg(0x13);
        return sub < 1 || sub > 2 ? neg(0x12) : session_ == 1 ? neg(0x7F) : pos({0xC5, sub});
    case 0x31: {
        if (q.size() < 4) return neg(0x13);
        int id = q[2] << 8 | q[3];
        if (sub == 1 && (id == 0xFF00 || id == 0x0202)) {
            if (session_ != 2) return neg(0x7F);
            return unlocked_ ? download(q) : neg(0x33);
        }
        return {{0x7F, 0x31, 0x78}, {0x71, sub, q[2], q[3], 0}};  // any other routine: slow, response pending first
    }
    case 0x23: return download(q);
    case 0x34: case 0x36: case 0x37:
        if (session_ != 2) return neg(0x7F);
        return unlocked_ ? download(q) : neg(0x33);
    }
    return neg(0x11);
}

// Virtual bus with an ECU on the other side: diag on 0x7E0/0x7DF -> 0x7E8, periodic 0x100, echo 0x200 -> 0x201.
class SimBus : public Bus {
    struct EcuPort : CanPort {
        SimBus& b;
        explicit EcuPort(SimBus& s) : b(s) {}
        bool send(const CanFrame& f, std::string&) override {
            CanFrame r = f;
            r.t = nowNs();
            r.ch = b.ch;
            r.tx = false;
            b.sink(r);
            return true;
        }
    };
public:
    ChannelCfg cfg;
    uint8_t ch;
    Sink sink;
    EcuPort ecu{*this};
    SimEcu uds;
    std::atomic<bool> stop{false};
    std::unique_ptr<IsoTp> tp;
    std::thread diag, cyc;
    FrameQueue echo;
    int sub;

    SimBus(const ChannelCfg& c, uint8_t n, Sink s) : cfg(c), ch(n), sink(std::move(s)) {
        sub = ecu.hub.subscribe([this](const CanFrame& f) { if ((f.id == 0x200 || f.id == 0x7DF) && !f.ext) echo.push(f); });
        // subscribe before start() returns, otherwise the first request could be lost
        IsoTpCfg tc;
        tc.ch = ch;
        tc.txId = 0x7E8;
        tc.rxId = 0x7E0;
        tc.fd = cfg.fd;
        tc.pad = 0xAA;
        tc.confirmTx = false;  // this side of the bus reports no transmit receipts
        tp = std::make_unique<IsoTp>(ecu, tc);
        tp->cancel = &stop;
        diag = std::thread([this] {
            while (!stop) {
                Bytes q;
                std::string e;
                if (!tp->recv(q, Clock::now() + std::chrono::milliseconds(200), e)) continue;
                auto rs = uds.handle(q);
                for (size_t i = 0; i < rs.size(); i++) {
                    if (i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    tp->send(rs[i], e);
                }
            }
        });
        cyc = std::thread([this] {
            uint16_t n = 0;
            auto next = Clock::now();
            while (!stop) {
                next += std::chrono::milliseconds(100);
                CanFrame f;
                while (echo.pop(f, next)) {
                    std::string e;
                    if (f.id == 0x7DF) { functional(f); continue; }
                    f.id = 0x201;
                    ecu.send(f, e);
                }
                CanFrame c;
                c.id = 0x100;
                c.len = 8;
                uint16_t rpm = 3200 + (n % 100) * 40;  // raw, factor 0.25
                c.data[0] = (uint8_t)rpm;
                c.data[1] = rpm >> 8;
                c.data[2] = 80 + n % 20;
                c.data[7] = (uint8_t)n++;
                std::string e;
                ecu.send(c, e);
            }
        });
    }
    // Single frames only, and independent of a segmented transfer that may be running on 0x7E0.
    void functional(const CanFrame& f) {
        size_t n = f.data[0];
        if (!n || n > 7 || n >= f.len) return;
        for (auto& r : uds.handle(Bytes(f.data + 1, f.data + 1 + n))) {
            // ISO 14229: these negative responses are not sent to functional requests
            if (r[0] == 0x7F && (r[2] == 0x11 || r[2] == 0x12 || r[2] == 0x31 || r[2] == 0x7E || r[2] == 0x7F)) continue;
            if (r.size() > 7) continue;
            CanFrame a;
            a.id = 0x7E8;
            a.len = 8;
            memset(a.data, 0xAA, 8);
            a.data[0] = (uint8_t)r.size();
            memcpy(a.data + 1, r.data(), r.size());
            std::string e;
            ecu.send(a, e);
        }
    }
    ~SimBus() override {
        stop = true;
        diag.join();
        cyc.join();
        tp.reset();
        ecu.hub.unsubscribe(sub);
    }
    bool send(const CanFrame& f, std::string& err) override {
        if ((f.fd || f.len > 8) && !cfg.fd) return err = "Channel is not configured for CAN FD", false;
        if (cfg.silent) return err = "Channel is in listen-only mode", false;
        CanFrame e = f;
        e.t = nowNs();
        e.ch = ch;
        e.tx = true;
        sink(e);
        e.tx = false;
        ecu.hub.publish(e);
        return true;
    }
};
std::unique_ptr<Bus> openSimBus(const ChannelCfg& c, uint8_t ch, Bus::Sink s) { return std::make_unique<SimBus>(c, ch, std::move(s)); }

bool Engine::start(const std::vector<ChannelCfg>& cfg, std::string& err) {
    stop();
    std::map<int, std::unique_ptr<Bus>> nb;
    auto sink = [this](const CanFrame& f) { hub.publish(f); };
    for (size_t i = 0; i < cfg.size(); i++) {
        if (!cfg[i].enabled) continue;
        uint8_t ch = (uint8_t)(i + 1);
        auto b = cfg[i].vector ? openVectorBus(cfg[i], ch, sink, log, err) : openSimBus(cfg[i], ch, sink);
        if (!b) return err = strf("CAN%d: ", ch) + err, false;
        nb[ch] = std::move(b);
    }
    std::lock_guard l(m_);
    buses_ = std::move(nb);
    running_ = true;
    return true;
}
void Engine::stop() {
    std::map<int, std::unique_ptr<Bus>> old;
    {
        std::lock_guard l(m_);
        running_ = false;
        old.swap(buses_);
    }
}
bool Engine::send(const CanFrame& f, std::string& err) {
    std::lock_guard l(m_);
    if (!running_) return err = "Measurement is not running", false;
    auto it = buses_.find(f.ch);
    if (it == buses_.end()) return err = strf("CAN%d is not configured", f.ch), false;
    if (f.id > (f.ext ? 0x1FFFFFFFu : 0x7FFu)) return err = strf("CAN ID 0x%X is out of range", f.id), false;
    return it->second->send(f, err);
}

}  // namespace bb
