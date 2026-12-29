#pragma once
#include "report.h"

namespace bb {

uint32_t crc32(const uint8_t* d, size_t n);  // IEEE 802.3, as in zlib
uint16_t crc16(const uint8_t* d, size_t n);  // CCITT-FALSE: poly 0x1021, init 0xFFFF

struct Segment { uint32_t addr = 0; Bytes data; };

// Contiguous memory areas of a firmware file, sorted by address.
struct Firmware {
    std::vector<Segment> seg;
    size_t size() const { size_t n = 0; for (auto& s : seg) n += s.data.size(); return n; }
    // Type by extension: .hex .ihex .ihx .h86 | .s19 .s28 .s37 .srec .mot .sx | .bin (needs an address)
    bool load(const std::string& path, const uint32_t* binAddr, std::string& err);
    bool parseHex(const std::string& text, std::string& err);
    bool parseSrec(const std::string& text, std::string& err);
    // Joins areas that are at most 'gap' bytes apart and pads both ends to 'align'. Added bytes get 'fill'.
    bool normalize(uint32_t gap, uint32_t align, uint8_t fill, std::string& err);
private:
    bool finish(std::string& err);  // sorts, merges, rejects overlaps
};

struct FlashStep {
    enum Kind { Send, Functional, Security, Download, Wait, Reconnect, TesterPresent } kind = Send;
    std::string title;
    int line = 0;
    UdsTiming tm;
    int retry = 0;       // repeats after a timeout or NRC 0x21
    uint32_t delay = 0;  // ms before the step
    std::vector<uint8_t> allow;  // NRCs that count as success
    Bytes req;
    std::vector<int> expect;     // response prefix, -1 = any byte
    uint8_t level = 1;           // Security
    std::string key = "dll", variant;
    Segment seg;                 // Download
    uint8_t format = 0, addrLen = 4, sizeLen = 4;
    uint32_t maxBlock = 0;       // limit for SID + counter + data, 0 = what the ECU allows
    Bytes exitData;
    uint32_t ms = 0;             // Wait, Reconnect, TesterPresent period (0 = off)
    std::string describe(bool withTitle = true) const;
};

// A sequence file, fully expanded: placeholders, areas and requests are resolved before anything is sent.
struct FlashPlan {
    std::string path;
    std::vector<FlashStep> steps;
    uint32_t nBs = 0, nCr = 0;   // ISO-TP timeouts, 0 = default
    size_t bytes = 0;
    std::vector<std::string> files;  // summary per firmware file
    // badCrc: the n-th {crc32} / {crc16} of the sequence gets a wrong value, 0 = none
    bool load(const std::string& path, const UdsTiming& def, std::string& err, uint32_t badCrc = 0);
    int badStep = -1;                // the step that contains it
};

// A deliberate error, to test how the ECU reacts.
struct FlashFault {
    enum Kind { None, Counter, Skip, Data, Stop, Crc, Key, Omit } kind = None;
    uint32_t block = 1, download = 1, nth = 1;  // counted from 1
    Bytes req;                                  // Omit: requests that start with these bytes are left out
    // "counter|skip|data|stop [block=n] [download=n]", "crc [nth=n]", "key", "omit <hex>", "" = none
    bool parse(const std::string& text, std::string& err);
};

class FlashRunner {
public:
    FlashRunner(const FlashPlan& p, CanPort& port, const Config& cfg) : plan(p), port_(port), cfg_(cfg) {}
    // Runs until the first step that fails; no further service is sent after that.
    bool run();
    ReportDoc report() const { return rep_; }  // call after run() has returned
    void stop() { cancel_ = true; }
    std::function<void(const std::string&)> onLog;
    const FlashPlan plan;
    FlashFault fault;        // set before run()
    bool faultDone = false;  // the error was really sent
    // After run(): 0 finished, >0 NRC, -1 no response, -2 unexpected response content, -3 stopped by the injected error, -4 anything else
    int code = 0;
    uint8_t failedSid = 0;   // the service that failed, 0 = none
    std::atomic<int> current{0};
    std::atomic<size_t> sent{0};
    std::atomic<bool> failed{false};
private:
    bool connect(std::string& err);
    bool omits(uint8_t sid) const;
    bool omitted(const FlashStep& s) const;
    void inject(const std::string& what);
    uint32_t downloads_ = 0;
    bool step(const FlashStep& s, std::string& err);
    bool ask(const FlashStep& s, const Bytes& q, const std::vector<int>& expect, Bytes& resp, std::string& err, bool quiet = false);
    bool download(const FlashStep& s, std::string& err);
    bool security(const FlashStep& s, std::string& err);
    bool sleep(uint32_t ms);
    void log(const std::string& s) { if (onLog) onLog(s); }
    void note(LogEntry::K k, const std::string& id, const std::string& text);
    void traffic(uint64_t ns, bool tx, const Bytes& d, double ms);
    ReportDoc rep_;
    uint64_t t0_ = 0;
    ReportItem* item_ = nullptr;
    std::vector<size_t> blocks_;  // positions of the TransferData entries in item_->log
    Bytes lastReq_;
    size_t dropped_ = 0;
    CanPort& port_;
    Config cfg_;
    std::unique_ptr<UdsClient> uds_;
    std::atomic<bool> cancel_{false};
    uint32_t tpMs_ = 0;
};

}  // namespace bb
