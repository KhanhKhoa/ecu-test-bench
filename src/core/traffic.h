#pragma once
#include "net.h"

namespace bb {

struct LogFile { std::string label, path, note; bool link = true; };  // link: lies in the same folder as the report

// Streams the bus traffic to disk while a script or a flash sequence runs, independent of the report.
// CAN: Vector ASCII (.asc), all channels, sent and received. Ethernet: .pcap with the UDP, TCP and DoIP data of this tool.
// A file is only created if there is something to write. Times count from the construction, as in the report.
class TrafficLog {
public:
    TrafficLog(CanPort& port, const std::string& canPath, const std::string& ethPath);
    ~TrafficLog() { stop(); }
    void stop();
    // After stop():
    std::vector<LogFile> files() const;
    std::string error;
private:
    struct File {
        std::string path;
        FILE* f = nullptr;
        size_t count = 0, lost = 0;
        bool bad = false;
    };
    void loop();
    void write(File& f, const std::string& data, const std::string& header);
    std::string packet(const EthEvent& e);
    CanPort& port_;
    File can_, eth_;
    std::chrono::system_clock::time_point start_;
    uint64_t t0_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<CanFrame> cq_;
    std::vector<EthEvent> eq_;
    bool run_ = true;
    int canSub_ = 0, ethSub_ = 0;
    std::map<std::string, std::pair<uint32_t, uint32_t>> seq_;  // TCP connection -> next sequence numbers Tx, Rx
    std::map<std::string, std::string> route_;
    std::thread th_;
};

}  // namespace bb
