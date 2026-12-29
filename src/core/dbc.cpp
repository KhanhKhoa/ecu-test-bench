#include "dbc.h"
#include <cmath>
#include <sstream>

namespace bb {

int64_t DbcSignal::raw(const uint8_t* d, size_t n) const {
    uint64_t v = 0;
    int bit = start;
    for (int i = 0; i < len; i++) {
        uint64_t b = (size_t)(bit / 8) < n ? d[bit / 8] >> (bit % 8) & 1 : 0;
        if (intel) v |= b << i, bit++;
        else v = v << 1 | b, bit = bit % 8 ? bit - 1 : bit + 15;
    }
    if (sign && !floatType && len < 64 && v >> (len - 1) & 1) v |= ~0ull << len;
    return (int64_t)v;
}
void DbcSignal::setRaw(uint8_t* d, size_t n, int64_t sv) const {
    uint64_t v = (uint64_t)sv;
    int bit = start;
    for (int i = 0; i < len; i++) {
        uint64_t b = intel ? v >> i & 1 : v >> (len - 1 - i) & 1;
        if ((size_t)(bit / 8) < n) {
            uint8_t m = (uint8_t)(1 << (bit % 8));
            d[bit / 8] = b ? d[bit / 8] | m : d[bit / 8] & ~m;
        }
        bit = intel ? bit + 1 : bit % 8 ? bit - 1 : bit + 15;
    }
}
double DbcSignal::phys(const uint8_t* d, size_t n) const {
    int64_t r = raw(d, n);
    double v;
    if (floatType == 1) { float f; uint32_t u = (uint32_t)r; memcpy(&f, &u, 4); v = f; }
    else if (floatType == 2) memcpy(&v, &r, 8);
    else v = sign ? (double)r : (double)(uint64_t)r;
    return v * factor + offset;
}
void DbcSignal::setPhys(uint8_t* d, size_t n, double p) const {
    double v = factor ? (p - offset) / factor : 0;
    int64_t r = 0;
    if (floatType == 1) { float f = (float)v; uint32_t u; memcpy(&u, &f, 4); r = u; }
    else if (floatType == 2) memcpy(&r, &v, 8);
    else {  // saturate to the raw range
        double hi = sign ? std::ldexp(1.0, len - 1) - 1 : std::ldexp(1.0, len) - 1, lo = sign ? -std::ldexp(1.0, len - 1) : 0;
        v = std::round(v);
        if (!(v > lo)) v = lo;
        if (v >= hi) r = len == 64 ? (sign ? INT64_MAX : -1) : (int64_t)hi;
        else r = v >= 9.2e18 ? (int64_t)(uint64_t)v : (int64_t)v;
    }
    setRaw(d, n, r);
}

const DbcSignal* DbcMessage::find(const std::string& n) const {
    for (auto& s : sig) if (s.name == n) return &s;
    return nullptr;
}
bool DbcMessage::present(const DbcSignal& s, const uint8_t* d, size_t n) const {
    if (s.mux < 0) return true;
    for (auto& m : sig) if (m.isMux) return m.raw(d, n) == s.mux;
    return true;
}
const DbcMessage* Dbc::find(const std::string& n) const {
    for (auto& m : msg) if (m.name == n) return &m;
    return nullptr;
}
const DbcMessage* Dbc::find(uint32_t id, bool ext) const {
    auto it = idx_.find((uint64_t)ext << 32 | id);
    return it == idx_.end() ? nullptr : &msg[it->second];
}

bool Dbc::load(const std::string& path, std::string& err) {
    std::string t;
    if (!readFile(path, t)) return err = "Cannot open " + path, false;
    if (!parse(t, err)) return err = path + ": " + err, false;
    return true;
}
bool Dbc::parse(const std::string& text, std::string& err) {
    std::istringstream in(text);
    std::string line;
    int cur = -1, ln = 0;
    size_t before = msg.size();
    auto byId = [&](uint32_t raw) -> DbcMessage* {
        auto it = idx_.find((uint64_t)(raw >> 31) << 32 | (raw & 0x1FFFFFFF));
        return it == idx_.end() ? nullptr : &msg[it->second];
    };
    while (std::getline(in, line)) {
        ln++;
        std::string s = trim(line);
        if (s.rfind("BO_ ", 0) == 0) {
            unsigned id;
            char name[256];
            int len;
            if (sscanf_s(s.c_str(), "BO_ %u %255[^: ] : %d", &id, name, (unsigned)sizeof name, &len) != 3) return err = strf("line %d: invalid BO_", ln), false;
            cur = -1;
            if (std::string(name) == "VECTOR__INDEPENDENT_SIG_MSG") continue;
            DbcMessage m;
            m.ext = id >> 31;
            m.id = id & 0x1FFFFFFF;
            m.name = name;
            m.len = std::min(std::max(len, 0), 64);
            idx_[(uint64_t)m.ext << 32 | m.id] = msg.size();
            cur = (int)msg.size();
            msg.push_back(m);
        } else if (s.rfind("SG_ ", 0) == 0) {
            if (cur < 0) continue;
            size_t c = s.find(':');
            if (c == std::string::npos) return err = strf("line %d: invalid SG_", ln), false;
            std::istringstream h(s.substr(4, c - 4));
            DbcSignal g;
            std::string mx;
            h >> g.name >> mx;
            if (!mx.empty()) {
                if (mx.back() == 'M') g.isMux = true;
                if (mx[0] == 'm') g.mux = atoi(mx.c_str() + 1);
            }
            char sg = '+';
            int order = 1;
            if (sscanf_s(s.c_str() + c + 1, " %d|%d@%d%c (%lf,%lf) [%lf|%lf]", &g.start, &g.len, &order, &sg, 1u, &g.factor, &g.offset, &g.min, &g.max) < 6 ||
                g.len < 1 || g.len > 64 || g.start < 0 || g.start > 511)
                return err = strf("line %d: invalid signal %s", ln, g.name.c_str()), false;
            g.intel = order == 1;
            g.sign = sg == '-';
            size_t q1 = s.find('"', c), q2 = q1 == std::string::npos ? q1 : s.find('"', q1 + 1);
            if (q2 != std::string::npos) g.unit = s.substr(q1 + 1, q2 - q1 - 1);
            msg[cur].sig.push_back(g);
        } else if (s.rfind("VAL_ ", 0) == 0 || s.rfind("SIG_VALTYPE_ ", 0) == 0) {
            std::istringstream h(s.substr(s.find(' ') + 1));
            unsigned id;
            std::string nm;
            if (!(h >> id >> nm)) continue;
            DbcMessage* m = byId(id);
            DbcSignal* g = m ? const_cast<DbcSignal*>(m->find(nm)) : nullptr;
            if (!g) continue;
            if (s[0] == 'S') {
                char col;
                h >> col >> g->floatType;
                continue;
            }
            int64_t v;
            while (h >> v) {
                std::string t;
                std::getline(h, t, '"');
                std::getline(h, t, '"');
                g->values[v] = t;
            }
        }
    }
    if (msg.size() == before) return err = "no messages found (not a DBC file?)", false;
    return true;
}

}  // namespace bb
