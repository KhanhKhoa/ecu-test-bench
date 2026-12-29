#include "config.h"
#include <ctime>
#include <filesystem>
#include <sstream>

namespace bb {

bool Config::load(const std::string& path, std::string& err) {
    std::string t;
    if (!readFile(path, t)) return err = "Cannot open " + path, false;
    *this = Config{};
    ch.clear();
    std::istringstream in(t);
    std::string l;
    int ln = 0;
    while (std::getline(in, l)) {
        ln++;
        l = trim(l);
        if (l.empty() || l[0] == '#') continue;
        if (l == "[channel]") { ch.push_back({}); continue; }
        size_t e = l.find('=');
        if (e == std::string::npos) return err = strf("%s line %d: expected key = value", path.c_str(), ln), false;
        std::string k = trim(l.substr(0, e)), v = trim(l.substr(e + 1));
        uint32_t n = 0;
        bool num = parseUInt(v, n), known = true;
        auto needNum = [&](auto& dst) {
            if (num) dst = static_cast<std::decay_t<decltype(dst)>>(n);
            else known = false;
        };
        if (!ch.empty() && k == "enabled") ch.back().enabled = n;
        else if (!ch.empty() && k == "driver") ch.back().vector = v == "vector";
        else if (!ch.empty() && k == "hardware") ch.back().hw = v;
        else if (!ch.empty() && k == "bitrate") needNum(ch.back().bitrate);
        else if (!ch.empty() && k == "data_bitrate") needNum(ch.back().dataBitrate);
        else if (!ch.empty() && k == "sample_point") needNum(ch.back().samplePoint);
        else if (!ch.empty() && k == "fd") ch.back().fd = n;
        else if (!ch.empty() && k == "listen_only") ch.back().silent = n;
        else if (k == "dbc") dbc.push_back(v);
        else if (k == "script") script = v;
        else if (k == "diag_file") diagFile = v;
        else if (k == "seed_key_dll") seedKeyDll = v;
        else if (k == "diag_transport") doip = v == "doip";
        else if (k == "diag_channel") needNum(tp.ch);
        else if (k == "diag_tx_id") needNum(tp.txId);
        else if (k == "diag_rx_id") needNum(tp.rxId);
        else if (k == "diag_functional_id") needNum(tp.funcId);
        else if (k == "diag_extended_ids") tp.ext = n;
        else if (k == "diag_fd") tp.fd = n;
        else if (k == "diag_padding") needNum(tp.pad);
        else if (k == "p2_ms") needNum(timing.p2);
        else if (k == "p2ext_ms") needNum(timing.p2ext);
        else if (k == "doip_ip") ip.ip = v;
        else if (k == "doip_port") needNum(ip.port);
        else if (k == "doip_source") needNum(ip.source);
        else if (k == "doip_target") needNum(ip.target);
        else if (k == "doip_functional") needNum(ip.functional);
        else if (k == "log_dir") logDir = v;
        else if (k == "log_traffic") logTraffic = n;
        else if (k == "flash_file") flashFile = v;
        else known = false;
        if (!known) return err = strf("%s line %d: invalid setting '%s'", path.c_str(), ln, l.c_str()), false;
    }
    if (ch.empty()) ch.push_back({});
    return true;
}

void Config::resolvePaths(const std::string& base) {
    namespace fs = std::filesystem;
    auto fix = [&](std::string& p) {
        if (p.empty()) return;
        fs::path x(widen(p));
        if (!x.is_absolute()) p = narrow((fs::path(widen(base)).parent_path() / x).wstring());
    };
    for (auto& d : dbc) fix(d);
    for (auto* p : {&script, &diagFile, &seedKeyDll, &flashFile, &logDir}) fix(*p);
}

bool Config::save(const std::string& path) const { return writeFile(path, text()); }
std::string Config::text() const {
    std::string s = "# K-Bench configuration\n";
    for (auto& c : ch)
        s += strf("[channel]\nenabled = %d\ndriver = %s\nhardware = %s\nbitrate = %u\nfd = %d\ndata_bitrate = %u\nsample_point = %u\nlisten_only = %d\n", c.enabled,
                  c.vector ? "vector" : "sim", c.hw.c_str(), c.bitrate, c.fd, c.dataBitrate, c.samplePoint, c.silent);
    for (auto& d : dbc) s += "dbc = " + d + "\n";
    s += "script = " + script + "\ndiag_file = " + diagFile + "\nseed_key_dll = " + seedKeyDll + "\n";
    s += strf("diag_transport = %s\ndiag_channel = %d\ndiag_tx_id = 0x%X\ndiag_rx_id = 0x%X\ndiag_functional_id = 0x%X\ndiag_extended_ids = %d\ndiag_fd = %d\ndiag_padding = 0x%X\n",
              doip ? "doip" : "can", tp.ch, tp.txId, tp.rxId, tp.funcId, tp.ext, tp.fd, tp.pad);
    s += strf("p2_ms = %u\np2ext_ms = %u\ndoip_ip = %s\ndoip_port = %u\ndoip_source = 0x%X\ndoip_target = 0x%X\ndoip_functional = 0x%X\n", timing.p2, timing.p2ext, ip.ip.c_str(), ip.port, ip.source, ip.target, ip.functional);
    s += strf("log_traffic = %d\n", logTraffic);
    s += "log_dir = " + logDir + "\n";
    s += "flash_file = " + flashFile + "\n";
    return s;
}

std::string ascHeader(std::chrono::system_clock::time_point start) {
    using namespace std::chrono;
    int64_t ms = duration_cast<milliseconds>(start.time_since_epoch()).count();
    time_t s = ms / 1000;
    tm v;
    localtime_s(&v, &s);
    char a[32], b[16];
    strftime(a, sizeof a, "%a %b %d %I:%M:%S", &v);
    strftime(b, sizeof b, "%p %Y", &v);
    return strf("date %s.%03d %s\nbase hex  timestamps absolute\ninternal events logged\n// version 9.0.0\n", a, (int)(ms % 1000), b);
}
std::string ascLine(const CanFrame& f, uint64_t t0) {
    double t = std::max((double)(int64_t)(f.t - t0), 0.0) / 1e9;
    const char* dir = f.tx ? "Tx" : "Rx";
    std::string id = strf("%X%s", f.id, f.ext ? "x" : "");
    if (f.err) return strf("%11.6f %d  ErrorFrame\n", t, f.ch);
    if (f.fd)
        return strf("%11.6f CANFD %3d %s %10s                                  %d %d %x %2d ", t, f.ch, dir, id.c_str(), f.brs, f.esi, lenToDlc(f.len), f.len) + hex(f.data, f.len) +
               strf(" 0 0 %x 0 0 0 0 0\n", 0x1000 | (f.brs ? 0x2000 : 0) | (f.esi ? 0x4000 : 0));
    if (f.rtr) return strf("%11.6f %d  %-15s %s   r\n", t, f.ch, id.c_str(), dir);
    return strf("%11.6f %d  %-15s %s   d %d ", t, f.ch, id.c_str(), dir, f.len) + hex(f.data, f.len) + "\n";
}
std::string toAsc(const std::vector<CanFrame>& fs) {
    uint64_t t0 = fs.empty() ? nowNs() : fs[0].t;
    std::string s = ascHeader(std::chrono::system_clock::now() - std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::nanoseconds(nowNs() - t0)));
    for (auto& f : fs) s += ascLine(f, t0);
    return s;
}

}  // namespace bb
