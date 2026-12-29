#pragma once
#include "common.h"

namespace bb {

struct IsoTpCfg {  // ISO 15765-2, normal addressing
    uint8_t ch = 1;
    uint32_t txId = 0x7E0, rxId = 0x7E8, funcId = 0x7DF;
    bool ext = false;
    bool fd = false, brs = true;  // fd: 64-byte frames
    uint8_t pad = 0xCC;
    uint8_t stMin = 0;            // requested from the ECU
    uint32_t nBs = 1000, nCr = 1000;
    bool confirmTx = true;        // wait until the frames are really on the bus; response timeouts start then
};

class IsoTp {
public:
    IsoTp(CanPort& p, const IsoTpCfg& c);
    ~IsoTp();
    bool send(const Bytes& d, std::string& err);
    // Returns false on timeout (err empty) or protocol error (err set).
    bool recv(Bytes& d, Clock::time_point deadline, std::string& err);
    bool sendFunctional(const Bytes& d, std::string& err);  // single frame to funcId
    void flush() { q_.clear(); }
    std::atomic<bool>* cancel = nullptr;
private:
    bool tx(uint32_t id, const uint8_t* d, size_t n, std::string& err);
    bool pop(CanFrame& f, Clock::time_point dl);
    bool confirm(std::string& err);
    CanPort& p_;
    IsoTpCfg c_;
    FrameQueue q_;
    int sub_;
    std::mutex cm_;
    std::condition_variable ccv_;
    uint64_t queued_ = 0, onBus_ = 0;  // frames with txId
};

struct UdsResponse {
    enum Kind { Positive, Negative, Timeout, Suppressed, Error } kind = Error;
    Bytes data;
    uint8_t nrc = 0;
    int pending = 0;  // number of 0x78 responses seen
    double ms = 0;
    std::string error;
    std::string describe() const;
    std::vector<std::string> explain(const Bytes& req) const;  // what it means, one fact per line
};
// Meaning of a response. req: the request it belongs to, needed to separate several DIDs.
std::vector<std::string> decodeUds(const Bytes& resp, const Bytes& req = {});
const char* nrcName(uint8_t nrc);
const char* sidName(uint8_t sid);

class UdsTransport {
public:
    virtual ~UdsTransport() = default;
    virtual bool send(const Bytes& d, std::string& err) = 0;
    virtual bool sendFunctional(const Bytes& d, std::string& err) = 0;
    virtual bool recv(Bytes& d, Clock::time_point deadline, std::string& err) = 0;
    virtual void flush() = 0;
    virtual bool testerPresent(std::string& err) = 0;  // 3E 80, no response expected
};

struct DoipCfg {
    std::string ip = "127.0.0.1";
    uint16_t port = 13400;
    uint16_t source = 0x0E00, target = 0x0001, functional = 0xE400;
    uint8_t activation = 0;
};
std::unique_ptr<UdsTransport> makeIsoTpTransport(CanPort&, const IsoTpCfg&, std::atomic<bool>* cancel = nullptr);
std::unique_ptr<UdsTransport> makeDoipTransport(const DoipCfg&, std::string& err, std::atomic<bool>* cancel = nullptr);

struct DoipEntity { std::string ip, vin; uint16_t address; Bytes eid; };
std::vector<DoipEntity> doipDiscover(const std::string& ip, int timeoutMs);  // ip empty = broadcast

// total: limit for all response-pending cycles of one request, 0 = none
struct UdsTiming { uint32_t p2 = 1000, p2ext = 5000, total = 0; };
class UdsClient {
public:
    UdsClient(std::unique_ptr<UdsTransport> t, UdsTiming tm = {}) : t_(std::move(t)), tm_(tm) {}
    ~UdsClient() { testerPresent(false); }
    UdsResponse request(const Bytes& req, const std::function<void()>& onSent = {}, const UdsTiming* timing = nullptr, bool functional = false);
    void testerPresent(bool on, int periodMs = 2000);
    bool testerPresentOn() const { return tpOn_; }
    // Every request and every response to it (also response pending) with its nowNs() time; ms: time since the request.
    std::function<void(uint64_t ns, bool tx, const Bytes& d, double ms)> onTraffic;
private:
    std::unique_ptr<UdsTransport> t_;
    UdsTiming tm_;
    std::mutex m_;
    std::thread tp_;
    std::atomic<bool> tpOn_{false};
    std::mutex tpM_;
    std::condition_variable tpCv_;
};

// Seed&key DLL with the common GenerateKeyEx / GenerateKeyExOpt interface.
bool generateKey(const std::string& dll, const Bytes& seed, uint32_t level, const std::string& variant, Bytes& key, std::string& err);

// Virtual ECU: used by the simulation channel, the DoIP simulator and the tests.
class SimEcu {
public:
    SimEcu();
    // Returns the responses in order (several if 0x78 comes first); empty = no response.
    std::vector<Bytes> handle(const Bytes& req);
private:
    // Bootloader model. 0x08000000..0x0FFFFFFF is flash and must be erased before it is written; the rest is RAM.
    std::vector<Bytes> download(const Bytes& req);
    void write(uint32_t addr, const uint8_t* d, size_t n);
    bool erased(uint64_t from, uint64_t to, bool take);
    std::mutex m_;
    std::map<uint32_t, Bytes> mem_;                       // 4 KiB pages
    std::vector<std::pair<uint64_t, uint64_t>> erased_;  // [from, to)
    bool active_ = false, done_ = false;
    uint8_t next_ = 1;       // expected block sequence counter
    uint64_t blocks_ = 0;
    uint32_t addr_ = 0, size_ = 0;
    Bytes got_;
    std::map<uint16_t, Bytes> did_;
    uint8_t session_ = 1;
    bool unlocked_ = false;
    uint32_t seed_ = 0;
    std::vector<uint32_t> dtc_;
};
class DoipSimServer {
public:
    DoipSimServer(uint16_t port);
    ~DoipSimServer();
    bool ok() const { return ls_ != ~0ull; }
private:
    void loop();
    uint64_t ls_ = ~0ull;
    std::atomic<bool> run_{true};
    std::thread th_;
};

}  // namespace bb
