#include "uds.h"

// Meaning of UDS responses as far as ISO 14229-1 defines it. Data with an ECU specific meaning is shown as it is.
namespace bb {
namespace {

using Lines = std::vector<std::string>;

const char* nrcHelp(uint8_t n) {
    switch (n) {
    case 0x10: return "The ECU gives no reason.";
    case 0x11: return "The ECU does not know this service.";
    case 0x12: return "The ECU knows the service, but not this sub-function.";
    case 0x13: return "The request has the wrong length or format.";
    case 0x14: return "The answer does not fit into one response. Request less data.";
    case 0x21: return "The ECU is busy. Send the request again.";
    case 0x22: return "A precondition is not met, for example vehicle speed, voltage or an earlier step.";
    case 0x24: return "Wrong order of requests, for example a key without a seed or data without a download.";
    case 0x25: return "A subnet node behind the ECU did not answer.";
    case 0x26: return "A fault in the ECU prevents the execution.";
    case 0x31: return "The identifier, address or value is not supported, or not in this session.";
    case 0x33: return "The ECU is locked. Unlock it with SecurityAccess (27) first.";
    case 0x34: return "Authentication (29) is required first.";
    case 0x35: return "The key is wrong. Check the seed & key algorithm and the level.";
    case 0x36: return "Too many wrong keys. Wait for the delay time or reset the ECU.";
    case 0x37: return "The delay time after wrong keys or a reset has not passed yet.";
    case 0x70: return "The ECU refuses the download, for example because the memory is not erased.";
    case 0x71: return "The transfer was stopped, for example because of too much or wrong data.";
    case 0x72: return "Erasing or programming the memory went wrong.";
    case 0x73: return "The block sequence counter is not the expected one.";
    case 0x78: return "The ECU needs more time. The final response follows.";
    case 0x7E: return "Sub-function not available in this session. Change the session (10) first.";
    case 0x7F: return "Service not available in this session. Change the session (10) first.";
    case 0x92: return "The supply voltage is too high.";
    case 0x93: return "The supply voltage is too low.";
    default: return n >= 0x81 && n <= 0x94 ? "A vehicle condition is not met." : n >= 0xF0 && n <= 0xFE ? "A condition defined by the vehicle manufacturer is not met." : "";
    }
}

std::string session(uint8_t s) {
    static const char* n[] = {"", "default", "programming", "extended", "safety system"};
    return s >= 1 && s <= 4 ? std::string(n[s]) + " session" : strf("session 0x%02X", s);
}

const char* didName(int d) {
    switch (d) {
    case 0xF180: return "boot software identification";
    case 0xF181: return "application software identification";
    case 0xF182: return "application data identification";
    case 0xF183: return "boot software fingerprint";
    case 0xF184: return "application software fingerprint";
    case 0xF185: return "application data fingerprint";
    case 0xF186: return "active diagnostic session";
    case 0xF187: return "manufacturer spare part number";
    case 0xF188: return "manufacturer ECU software number";
    case 0xF189: return "manufacturer ECU software version";
    case 0xF18A: return "system supplier";
    case 0xF18B: return "ECU manufacturing date";
    case 0xF18C: return "ECU serial number";
    case 0xF190: return "VIN";
    case 0xF191: return "manufacturer ECU hardware number";
    case 0xF192: return "supplier ECU hardware number";
    case 0xF193: return "supplier ECU hardware version";
    case 0xF194: return "supplier ECU software number";
    case 0xF195: return "supplier ECU software version";
    case 0xF197: return "system name or engine type";
    case 0xF198: return "repair shop code or tester serial number";
    case 0xF199: return "programming date";
    case 0xF19D: return "ECU installation date";
    case 0xF19E: return "ODX file";
    default: return "";
    }
}
std::string withName(const std::string& id, const char* name) { return *name ? id + " (" + name + ")" : id; }
std::string didText(int d) { return withName(strf("DID 0x%04X", d), didName(d)); }
std::string routine(int r) { return withName(strf("Routine 0x%04X", r), r == 0xFF00 ? "erase memory" : r == 0xFF01 ? "check programming dependencies" : ""); }

// Text if the data looks like text, otherwise hex; short values also in decimal.
std::string value(const uint8_t* d, size_t n) {
    if (!n) return "no data";
    size_t e = n;
    while (e && (d[e - 1] == 0 || d[e - 1] == 0xFF || d[e - 1] == ' ')) e--;
    bool text = e >= 3;
    for (size_t i = 0; i < e; i++) text &= d[i] >= 0x20 && d[i] < 0x7F;
    if (text) return "\"" + std::string((const char*)d, e) + "\"";
    std::string s = n > 256 ? hex(d, 256) + strf(" ... (%zu bytes)", n) : hex(d, n);
    if (n == 1 || n == 2 || n == 4) {
        uint32_t v = 0;
        for (size_t i = 0; i < n; i++) v = v << 8 | d[i];
        s += strf("  (decimal %u)", v);
    }
    return s;
}

// SAE J2012: letter, four digits and failure type
std::string dtc(const uint8_t* d) {
    return strf("%c%d%X%02X-%02X  (0x%02X%02X%02X)", "PCBU"[d[0] >> 6], d[0] >> 4 & 3, d[0] & 15, d[1], d[2], d[0], d[1], d[2]);
}
std::string dtcStatus(uint8_t s) {
    static const char* n[] = {"failed now", "failed this cycle", "pending", "confirmed", "not tested since clear", "failed since clear", "not tested this cycle", "warning lamp on"};
    std::string t;
    for (int i = 0; i < 8; i++) if (s >> i & 1) t += (t.empty() ? "" : ", ") + std::string(n[i]);
    return strf("status %02X: ", s) + (t.empty() ? "no flag set" : t);
}

bool dtcs(const Bytes& d, Lines& o) {
    if (d.size() < 2) return false;
    uint8_t sub = d[1];
    size_t n = d.size();
    auto list = [&](size_t at, size_t rec, const char* what, auto&& line) {
        if (n < at || (n - at) % rec) return false;
        size_t c = (n - at) / rec;
        o.push_back(c ? strf("%zu %s%s", c, what, c == 1 ? "" : "s") : strf("No %ss", what));
        for (size_t i = at; i < n; i += rec) line(&d[i]);
        return true;
    };
    switch (sub) {
    case 0x01: case 0x07: case 0x11: case 0x12:
        if (n != 6) return false;
        o.push_back(strf("Number of trouble codes: %d", d[4] << 8 | d[5]));
        return true;
    case 0x02: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x13: case 0x15:
        return list(3, 4, "trouble code", [&](const uint8_t* p) { o.push_back(dtc(p)); o.push_back("  " + dtcStatus(p[3])); });
    case 0x08: case 0x09:
        return list(3, 6, "trouble code", [&](const uint8_t* p) { o.push_back(dtc(p + 2) + strf("  severity 0x%02X, functional unit 0x%02X", p[0], p[1])); o.push_back("  " + dtcStatus(p[5])); });
    case 0x03:
        return list(2, 4, "snapshot record", [&](const uint8_t* p) { o.push_back(dtc(p) + strf("  record 0x%02X", p[3])); });
    case 0x14:
        return list(2, 4, "trouble code", [&](const uint8_t* p) { o.push_back(dtc(p) + strf("  fault detection counter %d", (int8_t)p[3])); });
    case 0x04: case 0x06:
        if (n < 6) return false;
        o.push_back(dtc(&d[2]));
        o.push_back("  " + dtcStatus(d[5]));
        o.push_back(std::string(sub == 4 ? "Snapshot" : "Extended data") + (n > 6 ? strf(" record 0x%02X: ", d[6]) + (n > 7 ? hex(&d[7], n - 7) : "no data") : ": none stored"));
        return true;
    }
    return true;  // manufacturer specific or rare: the bytes are in the response line
}

// The response does not contain the lengths of the values. With several DIDs it can only be split if there is exactly one way.
int split(const Bytes& d, const std::vector<int>& ids, size_t k, size_t at, std::vector<size_t>& cur, std::vector<size_t>& best, int& budget) {
    if (k == ids.size()) { best = cur; return 1; }
    int found = 0;
    for (size_t i = at; i + 1 < d.size() && found < 2 && budget > 0; i++, budget--) {
        if ((d[i] << 8 | d[i + 1]) == ids[k]) {
            cur.push_back(i);
            found += split(d, ids, k + 1, i + 3, cur, best, budget);  // at least one byte of data
            cur.pop_back();
        }
        if (!k) break;  // the first one is at the start
    }
    return found;
}
bool dids(const Bytes& d, const Bytes& req, Lines& o) {
    if (d.size() < 4) return false;
    std::vector<int> ids;
    if (!req.empty() && req[0] == 0x22) for (size_t i = 1; i + 1 < req.size(); i += 2) ids.push_back(req[i] << 8 | req[i + 1]);
    auto add = [&](size_t a, size_t e) {
        int id = d[a] << 8 | d[a + 1];
        std::string v = value(&d[a + 2], e - a - 2);
        if (id == 0xF186 && e - a == 3) v = session(d[a + 2]);
        if (id == 0xF190 && e - a - 2 != 17) v += strf("  (%zu bytes, a VIN has 17)", e - a - 2);
        o.push_back(didText(id) + ": " + v);
    };
    if (ids.size() < 2) return add(1, d.size()), true;
    std::vector<size_t> cur, best;
    int budget = 100000;
    if (split(d, ids, 0, 1, cur, best, budget) == 1 && budget > 0)
        for (size_t i = 0; i < best.size(); i++) add(best[i], i + 1 < best.size() ? best[i + 1] : d.size());
    else o.push_back("The values of the requested DIDs cannot be told apart reliably. Read them one by one.");
    return true;
}

bool positive(const Bytes& d, const Bytes& req, Lines& o) {
    size_t n = d.size();
    uint8_t sub = n > 1 ? d[1] & 0x7F : 0;
    auto id = [&](size_t at) { return d[at] << 8 | d[at + 1]; };
    auto name = [&](std::initializer_list<const char*> l) { return sub < l.size() ? std::string(l.begin()[sub]) : strf("type 0x%02X", sub); };
    switch (d[0] - 0x40) {
    case 0x10:
        if (n < 2) return false;
        o.push_back("Now in " + session(sub));
        if (n >= 6) o.push_back(strf("ECU timing: P2 %d ms, P2* %d ms", id(2), id(4) * 10));
        return true;
    case 0x11:
        if (n < 2) return false;
        o.push_back("Reset accepted: " + name({"type 0x00", "hard reset", "key off/on", "soft reset", "enable rapid power shutdown", "disable rapid power shutdown"}));
        if (sub == 4 && n > 2) o.push_back(d[2] == 0xFF ? "Power down time not available" : strf("Power down time %d s", d[2]));
        return true;
    case 0x14: o.push_back("Trouble codes cleared"); return true;
    case 0x19: return dtcs(d, o);
    case 0x22: return dids(d, req, o);
    case 0x23:
        if (n < 2) return false;
        o.push_back(strf("Memory, %zu byte%s: ", n - 1, n == 2 ? "" : "s") + value(&d[1], n - 1));
        return true;
    case 0x27: {
        if (n < 2) return false;
        if (!(sub & 1)) { o.push_back(strf("Key accepted, level 0x%02X is unlocked", sub - 1)); return true; }
        if (n < 3) return false;
        bool zero = true;
        for (size_t i = 2; i < n; i++) zero &= !d[i];
        o.push_back(zero ? strf("Level 0x%02X is already unlocked (seed is zero)", sub) : strf("Seed for level 0x%02X, %zu bytes: ", sub, n - 2) + hex(&d[2], n - 2));
        return true;
    }
    case 0x28:
        if (n < 2) return false;
        o.push_back("Communication: " + name({"receive and send enabled", "receive enabled, send disabled", "receive disabled, send enabled", "receive and send disabled"}));
        return true;
    case 0x2E: case 0x2F:
        if (n < 3) return false;
        o.push_back(didText(id(1)) + (d[0] == 0x6E ? " written" : " controlled"));
        if (d[0] == 0x6F && n > 4) o.push_back("State: " + value(&d[4], n - 4));
        return true;
    case 0x31:
        if (n < 4) return false;
        o.push_back(routine(id(2)) + ": " + name({"type 0x00", "started", "stopped", "results"}));
        if (n > 4) o.push_back("Status (ECU specific): " + hex(&d[4], n - 4));
        return true;
    case 0x34: case 0x35: {
        size_t len = n > 1 ? d[1] >> 4 : 0;
        if (!len || len > 8 || n < 2 + len) return false;
        uint64_t v = 0;
        for (size_t i = 0; i < len; i++) v = v << 8 | d[2 + i];
        o.push_back(strf("%s accepted, up to %llu bytes per TransferData request (%llu data bytes)", d[0] == 0x74 ? "Download" : "Upload", (unsigned long long)v, (unsigned long long)(v > 2 ? v - 2 : 0)));
        return true;
    }
    case 0x36:
        if (n < 2) return false;
        o.push_back(strf("Block 0x%02X accepted", d[1]));
        return true;
    case 0x37:
        o.push_back("Transfer finished");
        if (n > 1) o.push_back("Data (ECU specific): " + hex(&d[1], n - 1));
        return true;
    case 0x3D: o.push_back("Memory written"); return true;
    case 0x3E: o.push_back("Session is kept active"); return true;
    case 0x85:
        if (n < 2) return false;
        o.push_back("Storing of trouble codes: " + name({"type 0x00", "on", "off"}));
        return true;
    }
    return true;
}

}  // namespace

std::vector<std::string> decodeUds(const Bytes& d, const Bytes& req) {
    Lines o;
    if (d.empty()) return o;
    if (d[0] == 0x7F) {
        if (d.size() < 3) return {"Negative response without a reason (too short)"};
        const char* h = nrcHelp(d[2]);
        o.push_back(std::string(d[2] == 0x78 ? "Still running" : "Rejected") + (*h ? std::string(": ") + h : std::string(nrcName(d[2])) != "unknown NRC" ? std::string(": ") + nrcName(d[2]) : strf(", reason 0x%02X is not defined in ISO 14229", d[2])));
    } else if (!positive(d, req, o)) o.push_back("The response is shorter or longer than ISO 14229 specifies for this service");
    return o;
}

std::vector<std::string> UdsResponse::explain(const Bytes& req) const {
    Lines o;
    if (pending) o.push_back(strf("The ECU asked for more time %d time%s (0x78)", pending, pending == 1 ? "" : "s"));
    if (kind == Timeout && !pending) o.push_back("Check the diagnostic IDs or address, the wiring and that the ECU is awake.");
    if (kind == Positive || kind == Negative) for (auto& l : decodeUds(data, req)) o.push_back(l);
    return o;
}

}  // namespace bb
