#pragma once
#include "dbc.h"
#include "engine.h"
#include "uds.h"

namespace bb {
struct Config {
    std::vector<ChannelCfg> ch{ChannelCfg{}};
    std::vector<std::string> dbc;
    bool doip = false;
    std::string logDir;      // folder for reports and traffic logs; empty: "reports" next to the script or sequence
    bool logTraffic = true;  // save the CAN and Ethernet traffic of CAPL and flash runs
    IsoTpCfg tp;
    DoipCfg ip;
    UdsTiming timing;
    std::string seedKeyDll, diagFile, script, flashFile;
    // Relative paths in the file are relative to the configuration file.
    void resolvePaths(const std::string& cfgPath);
    bool load(const std::string& path, std::string& err);
    std::string text() const;
    bool save(const std::string& path) const;
};
// ASC (Vector ASCII log) text for a frame list.
std::string ascHeader(std::chrono::system_clock::time_point start);
std::string ascLine(const CanFrame& f, uint64_t t0);
std::string toAsc(const std::vector<CanFrame>& f);
}  // namespace bb
