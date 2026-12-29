#pragma once
#include "common.h"

namespace bb {

struct ChannelCfg {
    bool enabled = true;
    bool vector = false;       // false: built-in simulation (virtual ECU)
    std::string hw;            // Vector channel name as shown by listVectorChannels(); empty = first CAN channel
    uint32_t bitrate = 500000, dataBitrate = 2000000;
    bool fd = false, silent = false;
    uint32_t samplePoint = 80; // %, CAN FD only
};

struct HwChannel {
    std::string name;  // unique: "<channel name> #<serial>"
    std::string transceiver;
    uint32_t serial = 0;
    int index = 0;
    uint64_t mask = 0;
    bool can = false, fd = false, onBus = false;
};

// Loads vxlapi64.dll on demand. Returns false + readable reason if driver/hardware is missing.
bool listVectorChannels(std::vector<HwChannel>& out, std::string& err);
void setVectorDllPath(const std::string& path);  // default "vxlapi64.dll"

class Bus {
public:
    using Sink = std::function<void(const CanFrame&)>;
    virtual ~Bus() = default;
    virtual bool send(const CanFrame& f, std::string& err) = 0;
};
std::unique_ptr<Bus> openVectorBus(const ChannelCfg&, uint8_t ch, Bus::Sink, std::function<void(std::string)> log, std::string& err);
std::unique_ptr<Bus> openSimBus(const ChannelCfg&, uint8_t ch, Bus::Sink);

// All configured channels, one time base, one traffic hub.
class Engine : public CanPort {
public:
    ~Engine() { stop(); }
    bool start(const std::vector<ChannelCfg>& cfg, std::string& err);
    void stop();
    bool running() const { return running_; }
    bool send(const CanFrame& f, std::string& err) override;
    std::function<void(std::string)> log;
private:
    std::mutex m_;
    std::map<int, std::unique_ptr<Bus>> buses_;
    std::atomic<bool> running_{false};
};

}  // namespace bb
