#include "flash.h"
#include <algorithm>
#include <array>
#include <sstream>

namespace bb {

uint32_t crc32(const uint8_t* d, size_t n) {
    static const auto tab = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~0u;
    while (n--) c = tab[(c ^ *d++) & 255] ^ (c >> 8);
    return ~c;
}
uint16_t crc16(const uint8_t* d, size_t n) {
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*d++ << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
    }
    return c;
}

static std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
static std::string be(uint64_t v, int n) {
    std::string s;
    for (int i = n; i--;) s += strf("%02X", (unsigned)(v >> (8 * i) & 255));
    return s;
}
static void putBe(Bytes& b, uint64_t v, int n) { for (int i = n; i--;) b.push_back((uint8_t)(v >> (8 * i))); }

// ---------------------------------------------------------------- firmware files
static void append(std::vector<Segment>& v, uint32_t addr, const uint8_t* d, size_t n) {
    if (!n) return;
    if (v.empty() || (uint64_t)v.back().addr + v.back().data.size() != addr) v.push_back({addr, {}});
    v.back().data.insert(v.back().data.end(), d, d + n);
}
bool Firmware::finish(std::string& err) {
    if (seg.empty()) return err = "the file contains no data", false;
    std::stable_sort(seg.begin(), seg.end(), [](auto& a, auto& b) { return a.addr < b.addr; });
    std::vector<Segment> r;
    for (auto& s : seg) {
        if ((uint64_t)s.addr + s.data.size() > 0x100000000ull) return err = "data beyond the 32-bit address range", false;
        if (!r.empty() && (uint64_t)r.back().addr + r.back().data.size() > s.addr) return err = strf("address 0x%08X is defined twice", s.addr), false;
        append(r, s.addr, s.data.data(), s.data.size());
    }
    seg = std::move(r);
    return true;
}
static bool hexLine(const std::string& l, size_t from, Bytes& b) {
    return l.size() > from && (l.size() - from) % 2 == 0 && bb::parseHex(l.substr(from), b) && b.size() == (l.size() - from) / 2;
}
bool Firmware::parseHex(const std::string& text, std::string& err) {
    seg.clear();
    std::istringstream in(text);
    std::string l;
    uint32_t base = 0;
    int ln = 0;
    Bytes b;
    while (std::getline(in, l)) {
        ln++;
        l = trim(l);
        if (l.empty()) continue;
        if (l[0] != ':' || !hexLine(l, 1, b) || b.size() < 5 || b.size() != b[0] + 5u) return err = strf("line %d: invalid Intel HEX record", ln), false;
        uint8_t sum = 0;
        for (uint8_t x : b) sum += x;
        if (sum) return err = strf("line %d: checksum error", ln), false;
        uint32_t off = b[1] << 8 | b[2];
        switch (b[3]) {
        case 0:
            if (off + b[0] > 0x10000u) return err = strf("line %d: record crosses a 64 KiB boundary", ln), false;
            append(seg, base + off, b.data() + 4, b[0]);
            break;
        case 1: return finish(err);
        case 2: case 4:
            if (b[0] != 2) return err = strf("line %d: invalid address record", ln), false;
            base = (uint32_t)(b[4] << 8 | b[5]) << (b[3] == 2 ? 4 : 16);
            break;
        case 3: case 5: break;  // start address
        default: return err = strf("line %d: unknown record type %02X", ln, b[3]), false;
        }
    }
    return err = "end-of-file record is missing, the file is incomplete", false;
}
bool Firmware::parseSrec(const std::string& text, std::string& err) {
    seg.clear();
    std::istringstream in(text);
    std::string l;
    int ln = 0;
    size_t records = 0;
    Bytes b;
    while (std::getline(in, l)) {
        ln++;
        l = trim(l);
        if (l.empty()) continue;
        if (l.size() < 10 || (l[0] != 'S' && l[0] != 's') || !isdigit((unsigned char)l[1]) || !hexLine(l, 2, b) || b.size() != b[0] + 1u) return err = strf("line %d: invalid S-record", ln), false;
        uint8_t sum = 0;
        for (uint8_t x : b) sum += x;
        if (sum != 0xFF) return err = strf("line %d: checksum error", ln), false;
        int t = l[1] - '0';
        if (t >= 1 && t <= 3) {
            size_t an = t + 1;
            if (b.size() < an + 2) return err = strf("line %d: invalid S-record", ln), false;
            uint32_t a = 0;
            for (size_t i = 0; i < an; i++) a = a << 8 | b[1 + i];
            append(seg, a, b.data() + 1 + an, b.size() - an - 2);
            records++;
        } else if (t == 5 || t == 6) {
            size_t n = 0;
            for (size_t i = 1; i + 1 < b.size(); i++) n = n << 8 | b[i];
            if (n != (records & (t == 5 ? 0xFFFF : 0xFFFFFF))) return err = strf("line %d: record count does not match, lines are missing", ln), false;
        } else if (t >= 7) return finish(err);
    }
    return err = "termination record (S7/S8/S9) is missing, the file is incomplete", false;
}
bool Firmware::load(const std::string& path, const uint32_t* binAddr, std::string& err) {
    std::string t, e = path.find('.') == std::string::npos ? "" : lower(path.substr(path.find_last_of('.') + 1));
    if (!readFile(path, t)) return err = "Cannot open " + path, false;
    auto is = [&](std::initializer_list<const char*> l) { return std::any_of(l.begin(), l.end(), [&](const char* x) { return e == x; }); };
    bool ok;
    if (is({"hex", "ihex", "ihx", "h86"})) ok = parseHex(t, err);
    else if (is({"s19", "s28", "s37", "srec", "mot", "sx"})) ok = parseSrec(t, err);
    else if (is({"bin"})) {
        if (!binAddr) return err = path + ": a .bin file needs address=0x...", false;
        seg.assign(1, {*binAddr, Bytes(t.begin(), t.end())});
        if (t.empty()) seg.clear();
        ok = finish(err);
    } else return err = path + ": unknown file type (use .hex, .s19/.s28/.s37/.srec/.mot or .bin)", false;
    if (ok && binAddr && !is({"bin"})) return err = path + ": address= is only for .bin files", false;
    if (!ok) err = path + ": " + err;
    return ok;
}
bool Firmware::normalize(uint32_t gap, uint32_t align, uint8_t fill, std::string& err) {
    if (!align) align = 1;
    std::vector<Segment> r;
    uint64_t end = 0, total = 0;
    for (auto& s : seg) {
        uint64_t a = s.addr / align * (uint64_t)align, e = (s.addr + s.data.size() + align - 1) / align * align;
        if (e > 0x100000000ull) return err = "alignment exceeds the 32-bit address range", false;
        if (r.empty() || a > end + gap) r.push_back({(uint32_t)a, {}});
        else a = r.back().addr;
        total += e - a - r.back().data.size();
        if (total > (512ull << 20)) return err = "filled image is larger than 512 MiB", false;
        r.back().data.resize((size_t)(e - a), fill);
        std::copy(s.data.begin(), s.data.end(), r.back().data.begin() + (size_t)(s.addr - a));
        end = e;
    }
    seg = std::move(r);
    return true;
}

// ---------------------------------------------------------------- sequence file
namespace {
struct Line { int no; std::vector<std::string> w; std::map<std::string, std::string> opt; };

struct Parser {
    FlashPlan& out;
    std::string dir;
    UdsTiming tm;
    std::map<std::string, Firmware> fw;
    std::string title;

    [[noreturn]] static void fail(int no, const std::string& t) { throw std::pair<int, std::string>(no, t); }

    static std::vector<Line> split(const std::string& text) {
        std::vector<Line> v;
        std::istringstream in(text);
        std::string s;
        int no = 0;
        while (std::getline(in, s)) {
            Line l{++no};
            if (no == 1 && s.rfind("\xEF\xBB\xBF", 0) == 0) s.erase(0, 3);
            for (size_t i = 0; i < s.size();) {
                if (isspace((unsigned char)s[i])) { i++; continue; }
                if (s[i] == '#') break;
                std::string t;
                size_t eq = std::string::npos;
                while (i < s.size() && !isspace((unsigned char)s[i]) && s[i] != '#') {
                    if (s[i] == '"') {
                        size_t e = s.find('"', i + 1);
                        if (e == std::string::npos) fail(no, "missing closing quote");
                        t += s.substr(i + 1, e - i - 1);
                        i = e + 1;
                    } else {
                        if (s[i] == '=' && eq == std::string::npos) eq = t.size();
                        t += s[i++];
                    }
                }
                if (eq != std::string::npos && eq > 0) l.opt[lower(t.substr(0, eq))] = t.substr(eq + 1);
                else l.w.push_back(t);
            }
            if (!l.w.empty() || !l.opt.empty()) v.push_back(l);
        }
        return v;
    }
    static uint32_t num(const Line& l, const std::string& s) {
        uint32_t v;
        if (!parseUInt(s, v)) fail(l.no, "'" + s + "' is not a number");
        return v;
    }
    // Removes the option from the line, so that unknown ones can be reported at the end.
    static bool take(Line& l, const char* k, std::string& v) {
        auto it = l.opt.find(k);
        if (it == l.opt.end()) return false;
        v = it->second;
        l.opt.erase(it);
        return true;
    }
    template <class T> static void takeNum(Line& l, const char* k, T& v, uint32_t lo = 0, uint32_t hi = 0xFFFFFFFF) {
        std::string s;
        if (!take(l, k, s)) return;
        uint32_t n = num(l, s);
        if (n < lo || n > hi) fail(l.no, strf("%s must be between %u and %u", k, lo, hi));
        v = (T)n;
    }
    static void done(const Line& l) { if (!l.opt.empty()) fail(l.no, "unknown option '" + l.opt.begin()->first + "' for " + l.w[0]); }
    static void takeTiming(Line& l, UdsTiming& t) {
        takeNum(l, "p2", t.p2, 1, 3600000);
        takeNum(l, "p2ext", t.p2ext, 1, 3600000);
        takeNum(l, "total", t.total, 0, 86400000);
    }
    const Firmware& file(int no, const std::string& n) const {
        auto it = fw.find(n);
        if (it == fw.end()) fail(no, "unknown file '" + n + "', declare it first: file " + n + " <path>");
        return it->second;
    }

    // {addr} {end} {size} {crc32} {crc16}: current area. {size:app}: whole file. {addr.3}: 3 bytes wide.
    uint32_t badCrc = 0;
    mutable uint32_t crcs = 0;
    std::string expand(int no, const std::string& s, const Segment* cur) const {
        std::string o;
        for (size_t i = 0; i < s.size();) {
            if (s[i] != '{') { o += s[i++]; continue; }
            size_t e = s.find('}', i);
            if (e == std::string::npos) fail(no, "missing '}'");
            std::string k = s.substr(i + 1, e - i - 1), f;
            i = e + 1;
            int width = 4;
            size_t c = k.find(':');
            if (c != std::string::npos) f = k.substr(c + 1), k = k.substr(0, c);
            std::string& withWidth = f.empty() ? k : f;
            size_t d = withWidth.find('.');
            bool hasWidth = d != std::string::npos;
            if (hasWidth) { width = atoi(withWidth.c_str() + d + 1); withWidth = withWidth.substr(0, d); }
            if (width < 1 || width > 8) fail(no, "invalid width in {" + k + "}");
            uint32_t addr, end;
            uint64_t size;
            Bytes all;
            const Bytes* data;
            if (f.empty()) {
                if (!cur) fail(no, "{" + k + "} is only possible inside each ... end; use {" + k + ":<file>} here");
                addr = cur->addr;
                data = &cur->data;
                end = addr + (uint32_t)data->size() - 1;
            } else {
                auto& w = file(no, f);
                for (auto& g : w.seg) all.insert(all.end(), g.data.begin(), g.data.end());
                addr = w.seg.front().addr;
                end = w.seg.back().addr + (uint32_t)w.seg.back().data.size() - 1;
                data = &all;
            }
            size = data->size();
            uint64_t v;
            if (k == "addr") v = addr;
            else if (k == "end") v = end;
            else if (k == "size") v = size;
            else if (k == "crc32" || k == "crc16") {
                if (hasWidth) fail(no, "{" + k + "} has a fixed width");
                v = k == "crc32" ? crc32(data->data(), data->size()) : crc16(data->data(), data->size());
                if (++crcs == badCrc) v ^= k == "crc32" ? 0xFFFFFFFF : 0xFFFF;
                width = k == "crc32" ? 4 : 2;
            } else fail(no, "unknown placeholder {" + k + "}");
            if (width < 8 && v >> (8 * width)) fail(no, strf("the value of {%s} does not fit into %d byte(s)", k.c_str(), width));
            o += " " + be(v, width) + " ";
        }
        return o;
    }
    Bytes bytes(int no, const std::string& s, const Segment* cur) const {
        Bytes b;
        std::string x = expand(no, s, cur);
        if (!parseHex(x, b)) fail(no, "invalid hex bytes: " + trim(s));
        return b;
    }

    FlashStep base(Line& l, FlashStep::Kind k) {
        FlashStep s;
        s.kind = k;
        s.line = l.no;
        s.title = title;
        s.tm = tm;
        takeTiming(l, s.tm);
        takeNum(l, "retry", s.retry, 0, 100);
        takeNum(l, "delay", s.delay, 0, 3600000);
        std::string v;
        if (take(l, "allow", v)) if (!parseHex(v, s.allow)) fail(l.no, "allow= needs NRCs in hex, e.g. allow=12,31");
        return s;
    }
    void addDownload(const Line& l0, const Segment& g) {
        Line l = l0;
        FlashStep s = base(l, FlashStep::Download);
        if (!s.allow.empty()) fail(l.no, "allow= is not possible for download");
        std::string v;
        if (take(l, "format", v)) {
            Bytes b;
            if (!parseHex(v, b) || b.size() != 1) fail(l.no, "format= needs one hex byte");
            s.format = b[0];
        }
        takeNum(l, "addr", s.addrLen, 1, 8);
        takeNum(l, "size", s.sizeLen, 1, 8);
        takeNum(l, "block", s.maxBlock, 3);
        if (take(l, "exit", v)) s.exitData = bytes(l.no, v, &g);
        done(l);
        if ((s.addrLen < 4 && g.addr >> (8 * s.addrLen)) || (s.sizeLen < 4 && g.data.size() >> (8 * s.sizeLen))) fail(l.no, "address or size does not fit, increase addr= / size=");
        s.seg = g;
        out.bytes += g.data.size();
        out.steps.push_back(std::move(s));
    }

    void run(const std::vector<Line>& ls, size_t a, size_t b, const Segment* cur) {
        for (size_t i = a; i < b; i++) {
            Line l = ls[i];
            if (l.w.empty()) fail(l.no, "command missing");
            std::string c = lower(l.w[0]);
            auto args = [&](size_t mn, size_t mx, const char* usage) { if (l.w.size() - 1 < mn || l.w.size() - 1 > mx) fail(l.no, std::string("usage: ") + usage); };
            if (c == "file") {
                args(2, 2, "file <name> <path> [address=0x..] [gap=n] [align=n] [fill=FF]");
                if (cur) fail(l.no, "file is not possible inside each");
                uint32_t ad = 0, gap = 0, al = 1;
                bool hasAd = l.opt.count("address") != 0;
                takeNum(l, "address", ad);
                takeNum(l, "gap", gap);
                takeNum(l, "align", al, 1, 1 << 20);
                std::string v;
                Bytes fill{0xFF};
                if (take(l, "fill", v) && (!parseHex(v, fill) || fill.size() != 1)) fail(l.no, "fill= needs one hex byte");
                done(l);
                std::string p = l.w[2], e;
                bool abs = p.size() > 1 && (p[1] == ':' || p[0] == '\\' || p[0] == '/');
                Firmware f;
                if (!f.load(abs ? p : dir + p, hasAd ? &ad : nullptr, e) || !f.normalize(gap, al, fill[0], e)) fail(l.no, e);
                if (l.w[1].find_first_of(":.{}") != std::string::npos) fail(l.no, "invalid file name " + l.w[1]);
                std::string sum = strf("%s: %s, %zu bytes in %zu area(s)", l.w[1].c_str(), p.c_str(), f.size(), f.seg.size());
                for (size_t k = 0; k < f.seg.size() && k < 8; k++) sum += strf("  0x%08X..0x%08X", f.seg[k].addr, f.seg[k].addr + (uint32_t)f.seg[k].data.size() - 1);
                out.files.push_back(sum);
                if (!fw.emplace(l.w[1], std::move(f)).second) fail(l.no, "file " + l.w[1] + " is declared twice");
            } else if (c == "timeout") {
                args(0, 0, "timeout [p2=ms] [p2ext=ms] [total=ms] [nbs=ms] [ncr=ms]");
                takeTiming(l, tm);
                takeNum(l, "nbs", out.nBs, 1, 3600000);
                takeNum(l, "ncr", out.nCr, 1, 3600000);
                done(l);
            } else if (c == "step") {
                args(1, 100, "step <title>");
                done(l);
                title.clear();
                for (size_t k = 1; k < l.w.size(); k++) title += (k > 1 ? " " : "") + l.w[k];
            } else if (c == "send" || c == "functional") {
                FlashStep s = base(l, c == "send" ? FlashStep::Send : FlashStep::Functional);
                done(l);
                std::string q, e;
                bool resp = false;
                for (size_t k = 1; k < l.w.size(); k++) {
                    if (l.w[k] == "->" && !resp) resp = true;
                    else (resp ? e : q) += l.w[k] + " ";
                }
                s.req = bytes(l.no, q, cur);
                if (s.req.empty()) fail(l.no, "usage: " + c + " <hex bytes> [-> <expected response>]");
                if (resp) {
                    std::istringstream in(expand(l.no, e, cur));
                    std::string t;
                    while (in >> t) {
                        Bytes b1;
                        if (t == "??") s.expect.push_back(-1);
                        else if (parseHex(t, b1)) s.expect.insert(s.expect.end(), b1.begin(), b1.end());
                        else fail(l.no, "invalid expected response '" + t + "'");
                    }
                    if (s.expect.empty()) fail(l.no, "expected response missing after ->");
                    if (s.expect[0] != -1 && s.expect[0] != (uint8_t)(s.req[0] + 0x40)) fail(l.no, strf("a positive response to %02X starts with %02X", s.req[0], (uint8_t)(s.req[0] + 0x40)));
                }
                if (s.req[0] == 0x36) fail(l.no, "use the download command for TransferData");
                out.steps.push_back(std::move(s));
            } else if (c == "security") {
                args(1, 1, "security <level in hex> [key=dll|not|xor:<hex>] [variant=name]");
                FlashStep s = base(l, FlashStep::Security);
                Bytes lv;
                if (!parseHex(l.w[1], lv) || lv.size() != 1 || !(lv[0] & 1) || lv[0] > 0x7D) fail(l.no, "the security level must be an odd hex number (requestSeed)");
                s.level = lv[0];
                take(l, "key", s.key);
                take(l, "variant", s.variant);
                done(l);
                Bytes x;
                if (s.key != "dll" && s.key != "not" && !(s.key.rfind("xor:", 0) == 0 && parseHex(s.key.substr(4), x) && !x.empty())) fail(l.no, "key= must be dll, not or xor:<hex>");
                out.steps.push_back(std::move(s));
            } else if (c == "download") {
                args(cur ? 0 : 1, 1, "download <file>, or download without a name inside each ... end");
                if (l.w.size() == 1) addDownload(l, *cur);
                else for (auto& g : file(l.no, l.w[1]).seg) addDownload(l, g);
            } else if (c == "wait" || c == "reconnect") {
                args(1, 1, c == "wait" ? "wait <ms>" : "reconnect <timeout ms>");
                FlashStep s = base(l, c == "wait" ? FlashStep::Wait : FlashStep::Reconnect);
                done(l);
                s.ms = num(l, l.w[1]);
                out.steps.push_back(std::move(s));
            } else if (c == "testerpresent") {
                args(1, 1, "testerpresent on|off [period=ms]");
                uint32_t per = 2000;
                takeNum(l, "period", per, 10, 60000);
                FlashStep s = base(l, FlashStep::TesterPresent);
                done(l);
                std::string v = lower(l.w[1]);
                if (v != "on" && v != "off") fail(l.no, "usage: testerpresent on|off");
                s.ms = v == "on" ? per : 0;
                out.steps.push_back(std::move(s));
            } else if (c == "each") {
                args(1, 1, "each <file>");
                done(l);
                if (cur) fail(l.no, "each cannot be nested");
                size_t e = i + 1;
                while (e < b && !(ls[e].w.size() == 1 && lower(ls[e].w[0]) == "end")) e++;
                if (e == b) fail(l.no, "'end' is missing");
                std::string keep = title;
                for (auto& g : file(l.no, l.w[1]).seg) { title = keep; run(ls, i + 1, e, &g); }
                i = e;
            } else fail(l.no, "unknown command '" + l.w[0] + "'");
        }
    }
};
}  // namespace

bool FlashPlan::load(const std::string& path, const UdsTiming& def, std::string& err, uint32_t badCrc) {
    *this = FlashPlan{};
    this->path = path;
    std::string t;
    if (!readFile(path, t)) return err = "Cannot open " + path, false;
    size_t s = path.find_last_of("\\/");
    Parser p{*this, s == std::string::npos ? "" : path.substr(0, s + 1), def};
    p.badCrc = badCrc;
    try {
        auto ls = Parser::split(t);
        p.run(ls, 0, ls.size(), nullptr);
    } catch (std::pair<int, std::string>& e) {
        *this = FlashPlan{};
        return err = path.substr(s + 1) + strf("(%d): ", e.first) + e.second, false;
    }
    if (steps.empty()) return err = path + ": the sequence is empty", false;
    if (badCrc) {  // find the step by comparing with the unchanged sequence
        FlashPlan ok;
        if (!ok.load(path, def, err)) return false;
        for (size_t i = 0; i < steps.size() && i < ok.steps.size() && badStep < 0; i++)
            if (steps[i].req != ok.steps[i].req || steps[i].exitData != ok.steps[i].exitData) badStep = (int)i;
    }
    return true;
}

std::string FlashStep::describe(bool withTitle) const {
    std::string s = title.empty() || !withTitle ? "" : title + ": ";
    switch (kind) {
    case Send: case Functional: {
        s += std::string(sidName(req[0])) + (kind == Functional ? " (functional) " : " ") + (req.size() > 32 ? hex(req.data(), 32) + strf(" ... (%zu bytes)", req.size()) : hex(req));
        if (!expect.empty()) {
            s += " ->";
            for (int e : expect) s += e < 0 ? " ??" : strf(" %02X", e);
        }
        return s;
    }
    case Security: return s + strf("SecurityAccess level %02X", level);
    case Download: return s + strf("Download 0x%08X, %zu bytes", seg.addr, seg.data.size());
    case Wait: return s + strf("Wait %u ms", ms);
    case Reconnect: return s + strf("Reconnect, up to %u ms", ms);
    default: return s + (ms ? strf("Tester present every %u ms", ms) : "Tester present off");
    }
}

// ---------------------------------------------------------------- injected errors
bool FlashFault::parse(const std::string& text, std::string& err) {
    *this = {};
    std::istringstream in(text);
    std::string w, rest;
    if (!(in >> w)) return true;
    static const std::pair<const char*, Kind> kinds[] = {{"counter", Counter}, {"skip", Skip}, {"data", Data}, {"stop", Stop}, {"crc", Crc}, {"key", Key}, {"omit", Omit}};
    for (auto& [n, k] : kinds) if (lower(w) == n) kind = k;
    if (!kind) return err = "unknown error '" + w + "', use counter, skip, data, stop, crc, key or omit", false;
    if (kind == Omit) {
        std::getline(in, rest);
        if (!parseHex(rest, req) || req.empty()) return err = "omit needs the first bytes of a request in hex, e.g. omit 31 01 FF 00", false;
        return true;
    }
    while (in >> w) {
        size_t e = w.find('=');
        std::string k = lower(w.substr(0, e));
        uint32_t v = 0;
        bool blockKind = kind != Crc && kind != Key;
        if (e == std::string::npos || !parseUInt(w.substr(e + 1), v) || !v) return err = "'" + w + "': expected name=number, counted from 1", false;
        if (blockKind && k == "block") block = v;
        else if (blockKind && k == "download") download = v;
        else if (kind == Crc && k == "nth") nth = v;
        else return err = "unknown option '" + w + "'", false;
    }
    return true;
}
bool FlashRunner::omits(uint8_t sid) const { return fault.kind == FlashFault::Omit && fault.req.size() == 1 && fault.req[0] == sid; }
bool FlashRunner::omitted(const FlashStep& s) const {
    if (s.kind == FlashStep::Security) return omits(0x27);
    if (s.kind != FlashStep::Send && s.kind != FlashStep::Functional) return false;
    return fault.kind == FlashFault::Omit && s.req.size() >= fault.req.size() && std::equal(fault.req.begin(), fault.req.end(), s.req.begin());
}
void FlashRunner::inject(const std::string& what) {
    faultDone = true;
    log("  Injected error: " + what);
    note(LogEntry::Warning, "Injected error", what);
}

// ---------------------------------------------------------------- execution
bool FlashRunner::sleep(uint32_t ms) {
    auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (!cancel_ && Clock::now() < end) std::this_thread::sleep_until(std::min(end, Clock::now() + std::chrono::milliseconds(20)));
    return !cancel_;
}
void FlashRunner::note(LogEntry::K k, const std::string& id, const std::string& text) {
    if (item_) item_->log.push_back({(nowNs() - t0_) / 1e9, k, id, text});
}
void FlashRunner::traffic(uint64_t ns, bool tx, const Bytes& d, double ms) {
    if (!item_) return;
    if (tx) lastReq_.assign(d.begin(), d.begin() + std::min<size_t>(d.size(), 256));
    auto e = udsEntry((ns - t0_) / 1e9, tx, d, ms, lastReq_);
    // Long transfers: the first 2000 blocks and the last 200 are listed, irregular responses always.
    if (e.block && (e.k == LogEntry::Tx || e.k == LogEntry::Rx)) {
        const size_t head = 4000, tail = 400;
        auto& l = item_->log;
        if (blocks_.size() >= head + tail) {
            size_t drop = blocks_[head];
            l.erase(l.begin() + drop);
            blocks_.erase(blocks_.begin() + head);
            for (size_t i = head; i < blocks_.size(); i++) blocks_[i]--;
            dropped_++;
        }
        blocks_.push_back(l.size());
    }
    item_->log.push_back(std::move(e));
}
bool FlashRunner::connect(std::string& err) {
    uds_.reset();
    std::unique_ptr<UdsTransport> t;
    if (cfg_.doip) t = makeDoipTransport(cfg_.ip, err, &cancel_);
    else {
        IsoTpCfg c = cfg_.tp;
        if (plan.nBs) c.nBs = plan.nBs;
        if (plan.nCr) c.nCr = plan.nCr;
        t = makeIsoTpTransport(port_, c, &cancel_);
    }
    if (!t) return false;
    uds_ = std::make_unique<UdsClient>(std::move(t), cfg_.timing);
    uds_->onTraffic = [this](uint64_t ns, bool tx, const Bytes& d, double ms) { traffic(ns, tx, d, ms); };
    return true;
}

// Sends one service and accepts only the response it asked for.
bool FlashRunner::ask(const FlashStep& s, const Bytes& q, const std::vector<int>& expect, Bytes& resp, std::string& err, bool quiet) {
    for (int attempt = 0;; attempt++) {
        if (cancel_) return code = -4, err = "Stopped by user", false;
        if (!quiet) log("  > " + (q.size() > 32 ? hex(q.data(), 32) + strf(" ... (%zu bytes)", q.size()) : hex(q)));
        auto r = uds_->request(q, {}, &s.tm, s.kind == FlashStep::Functional);
        if (cancel_) return code = -4, err = "Stopped by user", false;
        if (!quiet) {
            log("  < " + r.describe() + strf("  (%.1f ms)", r.ms));
            for (auto& l : r.explain(q)) log("      " + l);
        }
        if (r.kind == UdsResponse::Timeout || r.kind == UdsResponse::Error || r.kind == UdsResponse::Suppressed) note(r.kind == UdsResponse::Suppressed ? LogEntry::Info : LogEntry::Warning, "", r.describe());
        resp = r.data;
        failedSid = q[0];
        code = r.kind == UdsResponse::Negative ? r.nrc : r.kind == UdsResponse::Timeout ? -1 : r.kind == UdsResponse::Positive ? -2 : -4;
        bool again = r.kind == UdsResponse::Timeout || (r.kind == UdsResponse::Negative && r.nrc == 0x21);
        if (again && attempt < s.retry) {
            log(strf("  Retry %d of %d: ", attempt + 1, s.retry) + r.describe());
            note(LogEntry::Info, "", strf("Retry %d of %d", attempt + 1, s.retry));
            if (r.kind == UdsResponse::Negative) sleep(100);
            continue;
        }
        if (r.kind == UdsResponse::Suppressed) return expect.empty() ? true : (code = -1, err = "No response, although one is expected", false);
        if (r.kind == UdsResponse::Negative && std::find(s.allow.begin(), s.allow.end(), r.nrc) != s.allow.end()) {
            log(strf("  NRC 0x%02X is accepted here (allow=)", r.nrc));
            note(LogEntry::Info, "", strf("NRC 0x%02X is accepted here (allow=)", r.nrc));
            return true;
        }
        if (r.kind != UdsResponse::Positive) return err = std::string(sidName(q[0])) + ": " + r.describe(), false;
        for (size_t i = 0; i < expect.size(); i++)
            if (i >= resp.size() || (expect[i] >= 0 && resp[i] != expect[i])) return err = std::string(sidName(q[0])) + ": positive response, but not with the expected content: " + hex(resp), false;
        return true;
    }
}

bool FlashRunner::security(const FlashStep& s, std::string& err) {
    Bytes r;
    if (!ask(s, {0x27, s.level}, {0x67, s.level}, r, err)) return false;
    if (r.empty() || r[0] != 0x67) return true;  // NRC accepted by allow=
    Bytes seed(r.begin() + 2, r.end()), key;
    if (seed.empty()) return err = "SecurityAccess: the response contains no seed", false;
    if (std::all_of(seed.begin(), seed.end(), [](uint8_t b) { return !b; })) return log("  ECU is already unlocked"), note(LogEntry::Info, "", "ECU is already unlocked"), true;
    if (s.key == "dll") {
        if (cfg_.seedKeyDll.empty()) return err = "No seed & key DLL configured (page Setup, or seed_key_dll in the configuration)", false;
        if (!generateKey(cfg_.seedKeyDll, seed, s.level, s.variant, key, err)) return false;
    } else {
        Bytes x{0xFF};
        if (s.key != "not") parseHex(s.key.substr(4), x);
        for (size_t i = 0; i < seed.size(); i++) key.push_back(seed[i] ^ x[i % x.size()]);
    }
    Bytes q{0x27, (uint8_t)(s.level + 1)};
    q.insert(q.end(), key.begin(), key.end());
    if (fault.kind == FlashFault::Key && q.size() > 2) q.back() ^= 0xFF, inject("wrong key");
    return ask(s, q, {0x67, s.level + 1}, r, err);
}

bool FlashRunner::download(const FlashStep& s, std::string& err) {
    const Bytes& d = s.seg.data;
    Bytes q{0x34, s.format, (uint8_t)(s.sizeLen << 4 | s.addrLen)}, r;
    putBe(q, s.seg.addr, s.addrLen);
    putBe(q, d.size(), s.sizeLen);
    downloads_++;
    const bool here = fault.download == downloads_;
    const size_t at = here && (fault.kind == FlashFault::Counter || fault.kind == FlashFault::Skip || fault.kind == FlashFault::Data || fault.kind == FlashFault::Stop) ? fault.block : 0;
    if (omits(0x34)) inject("RequestDownload left out"), r = {0x74, 0x10, 0x82};
    else if (!ask(s, q, {0x74}, r, err)) return false;
    size_t n = r.size() > 1 ? r[1] >> 4 : 0;
    if (!n || n > 8 || r.size() < 2 + n) return err = "RequestDownload: maxNumberOfBlockLength is missing in the response: " + hex(r), false;
    uint64_t block = 0;
    for (size_t i = 0; i < n; i++) block = block << 8 | r[2 + i];
    uint64_t ecu = block;
    block = std::min<uint64_t>(block, cfg_.doip ? 0x10000 : 4095);  // 4095: limit of the 12-bit ISO-TP length
    if (s.maxBlock) block = std::min<uint64_t>(block, s.maxBlock);
    if (block < 3) return err = strf("RequestDownload: invalid maxNumberOfBlockLength %llu", (unsigned long long)ecu), false;
    size_t chunk = (size_t)block - 2, blocks = (d.size() + chunk - 1) / chunk;
    log(strf("  TransferData: %zu blocks of up to %zu data bytes (ECU allows %llu)", blocks, chunk, (unsigned long long)ecu));
    auto t0 = Clock::now(), shown = t0;
    uint8_t cnt = 1;
    if (omits(0x36)) inject("TransferData left out");
    for (size_t pos = 0, no = 1; pos < d.size() && !omits(0x36); no++, cnt++) {
        size_t k = std::min(chunk, d.size() - pos);
        uint8_t c = cnt;
        if (no == at && fault.kind == FlashFault::Skip) {
            inject(strf("block %zu left out", no));
            pos += k;
            continue;
        }
        if (no == at && fault.kind == FlashFault::Counter) c++, inject(strf("block %zu sent with counter %02X instead of %02X", no, c, cnt));
        q.assign({0x36, c});
        q.insert(q.end(), d.begin() + pos, d.begin() + pos + k);
        if (no == at && fault.kind == FlashFault::Data) q[2] ^= 0xFF, inject(strf("first data byte of block %zu inverted", no));
        // A repeated block keeps its counter: the ECU then confirms it without programming it twice.
        if (!ask(s, q, {0x76, c}, r, err, true)) return err = strf("Block %zu of %zu at 0x%08X: ", no, blocks, s.seg.addr + (uint32_t)pos) + err, false;
        pos += k;
        sent += k;
        if (no == at && fault.kind == FlashFault::Stop) {
            inject(strf("stopped after block %zu", no));
            code = -3;
            return err = strf("Stopped after block %zu of %zu, as requested", no, blocks), false;
        }
        if (Clock::now() - shown > std::chrono::seconds(5)) {
            shown = Clock::now();
            log(strf("  %zu of %zu bytes (%.0f %%)", pos, d.size(), 100.0 * pos / d.size()));
        }
    }
    double sec = std::chrono::duration<double>(Clock::now() - t0).count();
    std::string rate = strf("%zu bytes in %zu blocks, %.2f s (%.1f KiB/s)", d.size(), blocks, sec, sec > 0 ? d.size() / 1024.0 / sec : 0.0);
    log("  " + rate);
    if (dropped_) rate += strf(". %zu regular entries in the middle of the transfer are not listed", dropped_);
    note(LogEntry::Info, "", rate);
    if (omits(0x37)) return inject("RequestTransferExit left out"), true;
    q.assign({0x37});
    q.insert(q.end(), s.exitData.begin(), s.exitData.end());
    return ask(s, q, {0x77}, r, err);
}

bool FlashRunner::step(const FlashStep& s, std::string& err) {
    if (s.delay && !sleep(s.delay)) return err = "Stopped by user", false;
    Bytes r;
    switch (s.kind) {
    case FlashStep::Send: case FlashStep::Functional: {
        // Without an explicit expectation at least the echoed sub-function must match.
        auto e = s.expect;
        static const uint8_t sub[] = {0x10, 0x11, 0x27, 0x28, 0x31, 0x3E, 0x85};
        bool quiet = s.req.size() > 1 && s.req[1] & 0x80;
        if (e.empty() && !quiet && s.req.size() > 1 && std::find(std::begin(sub), std::end(sub), s.req[0]) != std::end(sub)) e = {s.req[0] + 0x40, s.req[1]};
        return ask(s, s.req, e, r, err);
    }
    case FlashStep::Security: return security(s, err);
    case FlashStep::Download: return download(s, err);
    case FlashStep::Wait: return sleep(s.ms) ? true : (err = "Stopped by user", false);
    case FlashStep::TesterPresent:
        uds_->testerPresent(false);
        tpMs_ = s.ms;
        if (tpMs_) uds_->testerPresent(true, tpMs_);
        return true;
    case FlashStep::Reconnect: {
        // After a reset: until the ECU answers again (any response to 3E 00 will do).
        auto end = Clock::now() + std::chrono::milliseconds(s.ms);
        std::string last, shown;
        UdsTiming tm{500, 2000, 5000};
        do {
            if (connect(last)) {
                auto a = uds_->request({0x3E, 0x00}, {}, &tm);
                if (a.kind == UdsResponse::Positive || a.kind == UdsResponse::Negative) {
                    log("  ECU answers again");
                    note(LogEntry::Info, "", "ECU answers again");
                    if (tpMs_) uds_->testerPresent(true, tpMs_);
                    return true;
                }
                last = a.describe();
            }
            if (last != shown) note(LogEntry::Info, "", "Not reachable yet: " + last), shown = last;
            if (!sleep(100)) return err = "Stopped by user", false;
        } while (Clock::now() < end);
        code = -1;
        failedSid = 0x3E;
        return err = "ECU does not answer: " + last, false;
    }
    }
    return false;
}

bool FlashRunner::run() {
    auto t0 = Clock::now();
    t0_ = nowNs();
    rep_ = {};
    rep_.start = std::chrono::system_clock::now();
    rep_.title = plan.path.substr(plan.path.find_last_of("\\/") + 1);
    rep_.kind = "Flash programming report";
    rep_.info = {{"Sequence", plan.path}};
    for (auto& f : plan.files) rep_.info.push_back({"Firmware", f});
    for (auto& i : setupInfo(cfg_)) if (!cfg_.doip || i.first == "Diagnostics") rep_.info.push_back(i);
    for (auto& s : plan.steps) rep_.items.push_back({s.describe()});
    for (auto& f : plan.files) log("File " + f);
    log(cfg_.doip ? strf("DoIP %s:%u, ECU address 0x%04X", cfg_.ip.ip.c_str(), cfg_.ip.port, cfg_.ip.target) : strf("CAN%d, request 0x%X, response 0x%X", cfg_.tp.ch, cfg_.tp.txId, cfg_.tp.rxId));
    std::string err;
    code = -4;
    failedSid = 0;
    faultDone = false;
    downloads_ = 0;
    bool ok = connect(err);
    for (size_t i = 0; ok && i < plan.steps.size(); i++) {
        current = (int)i;
        log(strf("[%zu/%zu] ", i + 1, plan.steps.size()) + plan.steps[i].describe());
        item_ = &rep_.items[i];
        item_->start = (nowNs() - t0_) / 1e9;
        blocks_.clear();
        dropped_ = 0;
        if (omitted(plan.steps[i])) {
            inject("step left out");
            item_->verdict = ReportItem::Skipped;
            item_ = nullptr;
            continue;
        }
        if ((int)i == plan.badStep) inject("wrong CRC");
        code = -4;
        failedSid = 0;
        ok = step(plan.steps[i], err);
        note(ok ? LogEntry::Pass : LogEntry::Fail, "", ok ? "Step passed" : err);
        item_->duration = (nowNs() - t0_) / 1e9 - item_->start;
        item_->verdict = ok ? ReportItem::Passed : ReportItem::Failed;
        item_ = nullptr;
        if (!ok) err = strf("Step %zu (line %d): ", i + 1, plan.steps[i].line) + err;
    }
    uds_.reset();
    failed = !ok;
    if (ok) code = 0, failedSid = 0;
    if (ok) current = (int)plan.steps.size();
    double sec = std::chrono::duration<double>(Clock::now() - t0).count();
    rep_.ok = ok;
    rep_.duration = sec;
    rep_.error = ok ? "" : err + ". The sequence was aborted, no further services were sent.";
    log(ok ? strf("PASS Sequence finished in %.1f s", sec) : "FAIL " + err);
    if (!ok) log("Sequence aborted, no further services were sent.");
    return ok;
}

}  // namespace bb
