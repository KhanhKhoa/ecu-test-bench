#include "report.h"
#include <algorithm>
#include <ctime>
#include <filesystem>

namespace bb {

static std::string bytesText(const Bytes& d, size_t max) {
    return d.size() <= max ? hex(d) : hex(d.data(), max) + strf(" ... (%zu bytes)", d.size());
}
LogEntry udsEntry(double t, bool tx, const Bytes& d, double ms, const Bytes& req) {
    LogEntry e;
    e.t = t;
    e.ms = ms;
    if (d.empty()) return e;
    uint8_t sid = d[0];
    if (tx) e.k = LogEntry::Tx, e.id = sidName(sid);
    else if (sid == 0x7F && d.size() > 2) {
        sid = d[1];
        e.k = d[2] == 0x78 ? LogEntry::RxPending : LogEntry::RxNegative;
        e.id = strf("%s response 0x%02X %s", d[2] == 0x78 ? "Pending," : "Negative", d[2], nrcName(d[2]));
    } else {
        e.k = LogEntry::Rx;
        sid -= 0x40;
        e.id = "Positive response";
    }
    e.block = sid == 0x36;
    e.text = bytesText(d, e.block ? 16 : 256);
    if (!tx && (!e.block || e.k == LogEntry::RxNegative)) e.detail = decodeUds(d, req);
    return e;
}
std::string frameText(const CanFrame& f, const DbcMessage* m) {
    std::string s = strf("CAN%d  0x%X%s%s  ", f.ch, f.id, f.ext ? "x" : "", f.fd ? "  FD" : "") + (f.rtr ? "Remote frame" : hex(f.data, f.len));
    if (!m) return s;
    std::string v;
    for (auto& g : m->sig) if (m->present(g, f.data, f.len)) v += (v.empty() ? "" : ", ") + g.name + strf(" = %g", g.phys(f.data, f.len)) + (g.unit.empty() ? "" : " " + g.unit);
    return s + (v.empty() ? "" : "  (" + v + ")");
}

static std::string wall(std::chrono::system_clock::time_point p, double add, const char* fmt, bool ms) {
    using namespace std::chrono;
    int64_t n = duration_cast<milliseconds>(p.time_since_epoch()).count() + (int64_t)(add * 1000 + 0.5);
    time_t s = n / 1000;
    tm t;
    localtime_s(&t, &s);
    char b[64];
    strftime(b, sizeof b, fmt, &t);
    return ms ? b + strf(".%03d", (int)(n % 1000)) : b;
}

std::vector<std::pair<std::string, std::string>> setupInfo(const Config& cfg) {
    std::vector<std::pair<std::string, std::string>> v;
    for (size_t i = 0; i < cfg.ch.size(); i++) {
        auto& c = cfg.ch[i];
        if (!c.enabled) continue;
        v.push_back({strf("CAN%zu", i + 1), (!c.vector ? "Simulated ECU" : c.hw.empty() ? "First Vector channel" : c.hw) + strf(", %u kbit/s", c.bitrate / 1000) + (c.fd ? strf(", CAN FD %u kbit/s", c.dataBitrate / 1000) : "") + (c.silent ? ", listen only" : "")});
    }
    v.push_back({"Diagnostics", cfg.doip ? strf("DoIP %s:%u, tester 0x%04X, ECU 0x%04X", cfg.ip.ip.c_str(), cfg.ip.port, cfg.ip.source, cfg.ip.target)
                                         : strf("UDS on CAN%d%s, request 0x%X, response 0x%X", cfg.tp.ch, cfg.tp.fd ? " (CAN FD)" : "", cfg.tp.txId, cfg.tp.rxId)});
    return v;
}

static const char* verdictText(ReportItem::V v) {
    static const char* n[] = {"not run", "running", "passed", "failed", "skipped", ""};
    return n[v];
}

std::string ReportDoc::html() const {
    static const char* label[] = {"Info", "Pass", "Fail", "Warning", "Sent", "Received", "Received", "Received"};
    static const char* css[] = {"info", "pass", "fail", "warn", "tx", "rx", "warn", "fail"};
    auto esc = [](const std::string& s) { return htmlEscape(s); };
    std::string s = "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\"><title>" + esc(title) + (ok ? " - passed" : " - failed") + R"(</title><style>
body{font:14px/1.5 "Segoe UI",sans-serif;max-width:1180px;margin:32px auto;padding:0 20px;color:#1f2328;background:#fff}
h1{font-size:23px;margin:0}h2{font-size:16px;margin:28px 0 8px}.dim,.t,.d{color:#656d76}.d{padding-left:14px;white-space:pre-wrap}
.sum{margin:16px 0;padding:12px 16px;border-radius:8px;background:#e8f5ec;border:1px solid #a9d8b8}.sum.bad{background:#fdeceb;border-color:#f0b4b0}
.sum b{font-size:16px}table{border-collapse:collapse;width:100%}td,th{padding:4px 10px;text-align:left;vertical-align:top;border-top:1px solid #eaecef}
th{color:#656d76;font-weight:400;border-top:0;white-space:nowrap}.kv{width:auto}.kv td{border:0;padding:1px 24px 1px 0}.kv td:last-child{overflow-wrap:anywhere}
details.step{border:1px solid #d3d7dc;border-radius:8px;margin:8px 0;overflow:hidden}summary{cursor:pointer;padding:8px 12px}details.step>summary{background:#f6f7f9}
details.step>p{margin:8px 12px}.log{table-layout:fixed}.log td{font-size:13px}.log td:nth-child(1),.log td:nth-child(2),.log td:nth-child(3),.log td:last-child{white-space:nowrap}
.log td:nth-child(1),.log td:nth-child(2),code{font-family:Consolas,monospace}code{overflow-wrap:anywhere;font-size:13px}.r{float:right}.n{text-align:right}
.pass,.passed{color:#1a7f45}.fail,.failed{color:#cf2f2a}.warn{color:#9a6200}.tx{color:#2563eb}.rx{color:#1a7f45}.v{font-weight:600}.skipped,.notrun{color:#656d76}a{color:inherit}
button{font:13px "Segoe UI",sans-serif;padding:3px 10px;border:1px solid #d3d7dc;border-radius:5px;background:#fff;cursor:pointer}
@media print{button{display:none}details.step{break-inside:auto}body{margin:0;max-width:none}}
</style></head><body>
)";
    int n[6] = {};
    for (auto& i : items) n[i.verdict]++;
    s += "<div class=\"dim\">" + esc(kind) + "</div><h1>" + esc(title) + "</h1>";
    s += strf("<div class=\"sum%s\"><b class=\"%s\">%s</b> &nbsp; %d passed, %d failed", ok ? "" : " bad", ok ? "passed" : "failed", ok ? "PASSED" : "FAILED", n[ReportItem::Passed], n[ReportItem::Failed]);
    if (n[ReportItem::Skipped]) s += strf(", %d skipped", n[ReportItem::Skipped]);
    if (n[ReportItem::NotRun]) s += strf(", %d not run", n[ReportItem::NotRun]);
    if (!error.empty()) s += "<br>" + esc(error);
    s += "</div>\n<table class=\"kv\">";
    auto kv = [&](const std::string& a, const std::string& b) { s += "<tr><td class=\"dim\">" + esc(a) + "</td><td>" + esc(b) + "</td></tr>"; };
    kv("Started", wall(start, 0, "%Y-%m-%d %H:%M:%S", true));
    kv("Finished", wall(start, duration, "%Y-%m-%d %H:%M:%S", true));
    kv("Duration", strf("%.3f s", duration));
    for (auto& [a, b] : info) kv(a, b);
    for (auto& f : files) {
        std::string name = f.path.substr(f.path.find_last_of("\\/") + 1), url;
        for (char c : name) url += isalnum((unsigned char)c) || strchr("-_.", c) ? std::string(1, c) : strf("%%%02X", (uint8_t)c);
        s += "<tr><td class=\"dim\">" + esc(f.label) + "</td><td>" + (f.link ? "<a href=\"" + url + "\">" + esc(name) + "</a>" : esc(f.path)) + ", " + esc(f.note) + "</td></tr>";
    }
    s += "</table>\n<h2>Overview</h2><table><tr><th>#</th><th>Step</th><th>Started</th><th class=\"n\">Duration</th><th>Result</th></tr>";
    auto cls = [](ReportItem::V v) { return v == ReportItem::NotRun ? "notrun" : verdictText(v); };
    for (size_t i = 0; i < items.size(); i++) {
        auto& t = items[i];
        bool ran = t.verdict != ReportItem::NotRun && t.verdict != ReportItem::Skipped;
        s += strf("<tr><td class=\"t\">%zu</td><td>", i + 1) + (ran ? strf("<a href=\"#s%zu\">", i + 1) + esc(t.title) + "</a>" : esc(t.title)) + "</td><td class=\"t\">" + (ran ? wall(start, t.start, "%H:%M:%S", true) : "") +
             "</td><td class=\"t n\">" + (ran ? strf("%.3f s", t.duration) : "") + strf("</td><td class=\"v %s\">%s</td></tr>\n", cls(t.verdict), verdictText(t.verdict));
    }
    s += "</table>\n<h2>Log <span class=\"r\"><button onclick=\"all(true)\">Expand all</button> <button onclick=\"all(false)\">Collapse all</button></span></h2>\n";

    auto head = [&] { s += "<table class=\"log\"><tr><th style=\"width:100px\">Time</th><th style=\"width:75px\">+ s</th><th style=\"width:70px\">Type</th><th>Content</th><th style=\"width:100px\" class=\"n\">Response time</th></tr>\n"; };
    auto row = [&](const LogEntry& e) {
        s += "<tr><td>" + wall(start, e.t, "%H:%M:%S", true) + strf("</td><td class=\"t\">%.3f</td><td class=\"%s\">%s</td><td>", e.t, css[e.k], label[e.k]);
        if (!e.id.empty()) s += strf("<span class=\"%s\">", e.k >= LogEntry::Rx ? css[e.k] : "") + esc(e.id) + "</span> &nbsp;";
        s += e.k >= LogEntry::Tx ? "<code>" + esc(e.text) + "</code>" : esc(e.text);
        for (auto& l : e.detail) s += "<div class=\"d\">" + esc(l) + "</div>";
        s += "</td><td class=\"t n\">" + (e.ms >= 0 ? strf("%.1f ms", e.ms) : "") + "</td></tr>\n";
    };
    for (size_t i = 0; i < items.size(); i++) {
        auto& t = items[i];
        if (t.verdict == ReportItem::NotRun || t.verdict == ReportItem::Skipped) continue;
        s += strf("<details class=\"step\" id=\"s%zu\" open><summary><b>%zu. ", i + 1, i + 1) + esc(t.title) + strf("</b><span class=\"r\"><span class=\"dim\">%.3f s</span> &nbsp; <span class=\"v %s\">%s</span></span></summary>", t.duration, cls(t.verdict), verdictText(t.verdict));
        if (!t.note.empty()) s += "<p>" + esc(t.note) + "</p>";
        if (t.log.empty()) { s += "<p class=\"dim\">No services or messages in this step.</p></details>\n"; continue; }
        // entries come from several threads
        std::vector<const LogEntry*> l;
        for (auto& e : t.log) l.push_back(&e);
        std::stable_sort(l.begin(), l.end(), [](auto* a, auto* b) { return a->t < b->t; });
        head();
        for (size_t a = 0; a < l.size();) {
            size_t b = a, sentN = 0;
            while (b < l.size() && l[b]->block) sentN += l[b++]->k == LogEntry::Tx;
            if (sentN < 3) { row(*l[a++]); continue; }
            s += "<tr><td>" + wall(start, l[a]->t, "%H:%M:%S", true) + strf("</td><td class=\"t\">%.3f</td><td class=\"tx\">Transfer</td><td colspan=\"2\"><details><summary style=\"padding:0\">TransferData, %zu requests until ", l[a]->t, sentN) + wall(start, l[b - 1]->t, "%H:%M:%S", true) + "</summary>";
            head();
            for (; a < b; a++) row(*l[a]);
            s += "</table></details></td></tr>\n";
        }
        s += "</table></details>\n";
    }
    s += "<p class=\"dim\">Created by K-Bench. Times are taken on the PC when a request is handed over for sending and when a response is complete.</p>\n"
         "<script>function all(o){document.querySelectorAll('details.step').forEach(d=>d.open=o)}addEventListener('beforeprint',()=>all(true))</script></body></html>\n";
    return s;
}

std::string logFolder(const std::string& source, const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    return narrow((dir.empty() ? fs::absolute(widen(source), ec).parent_path() / "reports" : fs::absolute(widen(dir), ec)).wstring());
}
bool checkLogDir(const std::string& dir, std::string& err) {
    namespace fs = std::filesystem;
    if (dir.empty()) return true;
    std::error_code ec;
    fs::create_directories(widen(dir), ec);
    std::string probe = narrow((fs::path(widen(dir)) / strf("~kbench_%llu.tmp", (unsigned long long)nowNs())).wstring());
    bool ok = writeFile(probe, "x");
    fs::remove(widen(probe), ec);
    if (!ok) err = "Cannot write to the log folder " + dir;
    return ok;
}
std::string runBase(const std::string& source, std::chrono::system_clock::time_point start, const std::string& logDir) {
    namespace fs = std::filesystem;
    fs::path src(widen(source)), dir(widen(logFolder(source, logDir)));
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string base = narrow(src.stem().wstring()) + "_" + wall(start, 0, "%Y-%m-%d_%H-%M-%S", false), p;
    for (int i = 1; i < 1000; i++) {
        p = narrow((dir / widen(base + (i > 1 ? strf("_%d", i) : ""))).wstring());
        if (!fs::exists(widen(p + ".html"), ec) && !fs::exists(widen(p + ".asc"), ec) && !fs::exists(widen(p + ".pcap"), ec)) break;
    }
    return p;
}

}  // namespace bb
