#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bb {

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

// Monotonic time in ns since process start; the common time base of all buses.
uint64_t nowNs();
// Sleeps with sub-millisecond precision (needed for ISO-TP STmin).
void preciseSleepUs(uint64_t us);

std::string hex(const uint8_t* d, size_t n, const char* sep = " ");
inline std::string hex(const Bytes& b, const char* sep = " ") { return hex(b.data(), b.size(), sep); }
// Accepts "22 F1 90", "22F190", "0x22,0xF1"... Returns false on malformed input.
bool parseHex(const std::string& s, Bytes& out);
bool parseUInt(const std::string& s, uint32_t& out);  // decimal or 0x..
std::string trim(const std::string& s);
std::string strf(const char* fmt, ...);
bool readFile(const std::string& path, std::string& out);
bool writeFile(const std::string& path, const std::string& data);
std::string htmlEscape(const std::string& s);
// Paths inside the app are UTF-8; Windows APIs need UTF-16.
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);

struct CanFrame {
    uint64_t t = 0;  // ns
    uint32_t id = 0;
    uint8_t ch = 1;  // 1-based, like CANoe
    uint8_t len = 0; // payload bytes (0..64)
    bool ext = false, fd = false, brs = false, esi = false, rtr = false;
    bool tx = false, err = false;
    uint8_t data[64] = {};
};

uint8_t dlcToLen(uint8_t dlc);
uint8_t lenToDlc(uint8_t len);  // rounds up

// Fan-out of received/transmitted frames. Sinks must only enqueue: they run on the bus thread.
class Hub {
public:
    using Sink = std::function<void(const CanFrame&)>;
    int subscribe(Sink s);
    void unsubscribe(int id);  // no callback runs after this returns
    void publish(const CanFrame& f);
private:
    std::mutex m_;
    std::map<int, Sink> sinks_;
    int next_ = 1;
};

class FrameQueue {
public:
    void push(const CanFrame& f);
    bool pop(CanFrame& f, Clock::time_point deadline);
    void clear();
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<CanFrame> q_;
};

// Anything able to send CAN frames and to report the bus traffic.
class CanPort {
public:
    virtual ~CanPort() = default;
    virtual bool send(const CanFrame& f, std::string& err) = 0;
    Hub hub;
};

}  // namespace bb
