#include "../capl/runtime.h"
#include "../core/flash.h"
#include <cstdio>
#include <iostream>
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>

using namespace bb;

static std::atomic<bool> g_stop{false};
static capl::Runtime* g_rt = nullptr;
static FlashRunner* g_flash = nullptr;
static BOOL WINAPI ctrlC(DWORD) {
    if (g_flash) g_flash->stop();
    if (g_rt) g_rt->stop();
    g_stop = true;
    return TRUE;
}
static int usage() {
    puts("K-Bench command line\n\n"
         "  kbench-cli channels                         list Vector channels\n"
         "  kbench-cli run <file.can> [options]         run a CAPL script / test module\n"
         "       --report <file.html>  --junit <file.xml>  --asc <file.asc>  --duration <ms>  --skip <testcase>\n"
         "  kbench-cli check <file.can>                 compile only\n"
         "  kbench-cli uds \"22 F1 90\" [\"...\"]           send diagnostic requests\n"
         "  kbench-cli flash [file.flash]               run a download sequence (FBL/OTA)\n"
         "       --report <file.html>  --asc <file.asc>\n"
         "  kbench-cli flash-check [file.flash]         check the sequence and its files, send nothing\n"
         "  kbench-cli doip-ecu [port]                  simulated DoIP ECU on 127.0.0.1\n"
         "  kbench-cli send <id>[x] \"11 22 33\" [ch]     send one CAN frame\n"
         "  kbench-cli monitor [ms]                     print bus traffic\n"
         "       run, flash: --log-dir <folder>       where to save the report and the logs\n\n"
         "Options for all commands: --config <file.bbcfg>  --dbc <file.dbc>\n"
         "run and flash write an HTML report, the CAN log (.asc) and the Ethernet log (.pcap) to the folder \"reports\" next to the script or sequence unless --log-dir or --report is given.\n"
         "Without --config the simulated ECU is used.\n"
         "Exit code: 0 ok, 1 test failed / negative response, 2 error");
    return 2;
}
// Traffic logs and HTML report of one run. --report names the file; otherwise all go to the folder "reports" next to the script or sequence.
struct RunFiles {
    std::string base, html;
    std::unique_ptr<TrafficLog> log;
    bool ownAsc;
    RunFiles(CanPort& port, const Config& cfg, const std::string& source, const std::string& to, const std::string& asc) : ownAsc(!asc.empty()) {
        size_t dot = to.find_last_of('.'), dir = to.find_last_of("\\/");
        base = to.empty() ? runBase(source, std::chrono::system_clock::now(), cfg.logDir) : to.substr(0, dot != std::string::npos && (dir == std::string::npos || dot > dir) ? dot : to.size());
        html = to.empty() ? base + ".html" : to;
        if (cfg.logTraffic || ownAsc) log = std::make_unique<TrafficLog>(port, ownAsc ? asc : base + ".asc", base + ".pcap");
    }
    std::vector<LogFile> stop() {
        if (!log) return {};
        log->stop();
        if (!log->error.empty()) fprintf(stderr, "Error: %s\n", log->error.c_str());
        auto v = log->files();
        for (auto& f : v) {
            printf("%s: %s (%s)\n", f.label.c_str(), f.path.c_str(), f.note.c_str());
            if (f.label == "CAN log") f.link = !ownAsc;
        }
        return v;
    }
    bool ok() const { return !log || log->error.empty(); }
    bool report(const std::string& text) const {
        if (!writeFile(html, text)) return fprintf(stderr, "Error: Cannot write %s\n", html.c_str()), false;
        printf("Report: %s\n", html.c_str());
        return true;
    }
};
static int fail(const std::string& s) { fprintf(stderr, "Error: %s\n", s.c_str()); return 2; }
static void print(const CanFrame& f, const Dbc& dbc) {
    if (f.err) { printf("%12.6f  CAN%d  Error frame\n", f.t / 1e9, f.ch); return; }
    auto* m = dbc.find(f.id, f.ext);
    printf("%12.6f  CAN%d  %s  %8X%c  %s%2d  %s  %s\n", f.t / 1e9, f.ch, f.tx ? "Tx" : "Rx", f.id, f.ext ? 'x' : ' ', f.fd ? "FD " : "", f.len, hex(f.data, f.len).c_str(), m ? m->name.c_str() : "");
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    setvbuf(stdout, nullptr, _IOLBF, 4096);
    std::vector<std::string> a, skip;
    std::map<std::string, std::string> opt;
    std::vector<std::string> dbcs;
    for (int i = 1; i < argc; i++) {
        std::string s = narrow(argv[i]);
        if (s.rfind("--", 0) == 0) {
            if (i + 1 >= argc) return usage();
            std::string v = narrow(argv[++i]);
            if (s == "--dbc") dbcs.push_back(v);
            else if (s == "--skip") skip.push_back(v);
            else if (s == "--config" || s == "--report" || s == "--junit" || s == "--asc" || s == "--log-dir" || s == "--duration") opt[s] = v;
            else return usage();
        } else a.push_back(s);
    }
    if (a.empty()) return usage();
    std::string err;
    Config cfg;
    if (opt.count("--config")) {
        if (!cfg.load(opt["--config"], err)) return fail(err);
        cfg.resolvePaths(opt["--config"]);
    }
    if (opt.count("--log-dir")) cfg.logDir = opt["--log-dir"];
    if ((a[0] == "run" || a[0] == "flash") && !opt.count("--report") && !checkLogDir(cfg.logDir, err)) return fail(err);
    cfg.dbc.insert(cfg.dbc.end(), dbcs.begin(), dbcs.end());

    if (a[0] == "channels") {
        std::vector<HwChannel> hw;
        if (!listVectorChannels(hw, err)) return fail(err);
        if (hw.empty()) return fail("vxlapi64.dll is loaded but reports no channels - install Vector Driver Setup and connect the device");
        for (auto& h : hw) printf("%-40s %-28s %s%s%s\n", h.name.c_str(), h.transceiver.c_str(), h.can ? "CAN" : "-", h.fd ? " FD" : "", h.onBus ? "  (in use)" : "");
        return 0;
    }
    Dbc dbc;
    for (auto& d : cfg.dbc) if (!dbc.load(d, err)) return fail(err);
    timeBeginPeriod(1);
    SetConsoleCtrlHandler(ctrlC, TRUE);
    Engine eng;
    eng.log = [](std::string s) { printf("%s\n", s.c_str()); };

    if (a[0] == "run" || a[0] == "check") {
        if (a.size() < 2) return usage();
        capl::DiagDefs defs;
        if (!cfg.diagFile.empty() && !defs.load(cfg.diagFile, err)) return fail(err);
        capl::Program prog;
        std::vector<capl::Diagnostic> msgs;
        bool ok = capl::compile(a[1], dbc, defs, prog, msgs);
        for (auto& m : msgs) printf("%s(%d): %s: %s\n", m.file.c_str(), m.line, m.error ? "error" : "warning", m.text.c_str());
        if (!ok) return 2;
        if (a[0] == "check") { printf("OK, %zu instructions\n", prog.code.size()); return 0; }
        if (!eng.start(cfg.ch, err)) return fail(err);
        RunFiles files(eng, cfg, a[1], opt["--report"], opt["--asc"]);
        capl::Runtime rt(prog, eng, cfg);
        rt.skip = skip;
        rt.onWrite = [&](const std::string& s) { printf("%10.3f  %s\n", rt.nowMs() / 1000, s.c_str()); };
        g_rt = &rt;
        rt.run(opt.count("--duration") ? atoi(opt["--duration"].c_str()) : 0);
        g_rt = nullptr;
        auto logs = files.stop();
        eng.stop();
        auto rep = rt.report();
        rep.files = logs;
        if ((opt.count("--report") || !rep.tests.empty()) && !files.report(rep.html())) return 2;
        if (opt.count("--junit") && !writeFile(opt["--junit"], rep.junit())) return fail("Cannot write " + opt["--junit"]);
        if (!files.ok()) return 2;
        if (!rep.tests.empty()) printf("\n%d passed, %d failed, %d skipped\n", rep.count(capl::TestResult::Passed), rep.count(capl::TestResult::Failed), rep.count(capl::TestResult::Skipped));
        return rt.failed() ? 2 : rt.moduleFails ? 1 : 0;
    }
    if (a[0] == "uds") {
        if (a.size() < 2) return usage();
        std::unique_ptr<UdsTransport> t;
        if (cfg.doip) t = makeDoipTransport(cfg.ip, err);
        else if (eng.start(cfg.ch, err)) t = makeIsoTpTransport(eng, cfg.tp);
        if (!t) return fail(err);
        UdsClient u(std::move(t), cfg.timing);
        bool bad = false;
        for (size_t i = 1; i < a.size(); i++) {
            Bytes q;
            if (!parseHex(a[i], q) || q.empty()) return fail("Invalid hex data: " + a[i]);
            auto r = u.request(q);
            printf("> %s  %s\n< %s  (%.1f ms)\n", hex(q).c_str(), sidName(q[0]), r.describe().c_str(), r.ms);
            for (auto& l : r.explain(q)) printf("    %s\n", l.c_str());
            bad |= r.kind != UdsResponse::Positive && r.kind != UdsResponse::Suppressed;
        }
        return bad;
    }
    if (a[0] == "flash" || a[0] == "flash-check") {
        if (a.size() < 2 && cfg.flashFile.empty()) return usage();
        FlashPlan plan;
        if (!plan.load(a.size() > 1 ? a[1] : cfg.flashFile, cfg.timing, err)) return fail(err);
        if (a[0] == "flash-check") {
            for (auto& f : plan.files) printf("File %s\n", f.c_str());
            for (size_t i = 0; i < plan.steps.size(); i++) printf("%3zu  %s\n", i + 1, plan.steps[i].describe().c_str());
            printf("OK, %zu steps, %zu bytes to transfer\n", plan.steps.size(), plan.bytes);
            return 0;
        }
        if (!cfg.doip && !eng.start(cfg.ch, err)) return fail(err);
        RunFiles files(eng, cfg, plan.path, opt["--report"], opt["--asc"]);
        FlashRunner r(plan, eng, cfg);
        r.onLog = [](const std::string& s) { printf("%10.3f  %s\n", nowNs() / 1e9, s.c_str()); };
        g_flash = &r;
        bool ok = r.run();
        g_flash = nullptr;
        auto logs = files.stop();
        eng.stop();
        auto rep = r.report();
        rep.files = logs;
        if (!files.report(rep.html()) || !files.ok()) return 2;
        return ok ? 0 : 1;
    }
    if (a[0] == "doip-ecu") {
        uint32_t port = 13400;
        if (a.size() > 1 && (!parseUInt(a[1], port) || !port || port > 65535)) return usage();
        DoipSimServer s((uint16_t)port);
        if (!s.ok()) return fail(strf("Port %u is not available", port));
        printf("Simulated DoIP ECU on 127.0.0.1:%u, address 0x0001. Ctrl+C stops it.\n", port);
        while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return 0;
    }
    if (a[0] == "send") {
        if (a.size() < 3) return usage();
        CanFrame f;
        std::string id = a[1];
        Bytes d;
        if (id.size() > 1 && id.back() == 'x') f.ext = true, id.pop_back();
        if (!parseUInt(id, f.id) || !parseHex(a[2], d) || d.size() > 64) return fail("Invalid id or data");
        f.len = d.size() > 8 ? dlcToLen(lenToDlc((uint8_t)d.size())) : (uint8_t)d.size();
        f.fd = f.brs = d.size() > 8;
        memcpy(f.data, d.data(), d.size());
        if (a.size() > 3) f.ch = (uint8_t)atoi(a[3].c_str());
        eng.hub.subscribe([&](const CanFrame& x) { if (x.tx) print(x, dbc); });
        if (!eng.start(cfg.ch, err) || !eng.send(f, err)) return fail(err);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        eng.stop();
        return 0;
    }
    if (a[0] == "monitor") {
        FrameQueue q;
        eng.hub.subscribe([&](const CanFrame& f) { q.push(f); });
        if (!eng.start(cfg.ch, err)) return fail(err);
        auto end = Clock::now() + std::chrono::milliseconds(a.size() > 1 ? atoi(a[1].c_str()) : 1 << 30);
        CanFrame f;
        while (!g_stop && Clock::now() < end) if (q.pop(f, std::min(end, Clock::now() + std::chrono::milliseconds(100)))) print(f, dbc);
        eng.stop();
        return 0;
    }
    return usage();
}
