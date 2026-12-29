#include "runtime.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace bb::capl {
namespace {

struct C {
    Runtime& rt;
    Value* a;
    const ArgT* t;
    int n;
    std::string s(int i) { return rt.str(a[i]); }
    DiagObj* diag(int i) { return (DiagObj*)rt.at(refOff(a[i]), sizeof(DiagObj)); }
    MsgObj* msg(int i) { return (MsgObj*)rt.at(refOff(a[i]), sizeof(MsgObj)); }
    uint8_t* buf(int i, int64_t len) {
        if (len < 0 || len > refCount(a[i])) rt.fail(strf("Length %lld exceeds the array size %u", (long long)len, refCount(a[i])));
        return rt.at(refOff(a[i]), (size_t)len);
    }
};
Value I(int64_t v) { Value r; r.i = v; return r; }
Value F(double v) { Value r; r.f = v; return r; }
using Fn = Value (*)(C&);
struct Def { BuiltinSig s; Fn f; };

Value stepFn(C& c, TestStep::K k) {  // (), (text), (id, format, ...)
    std::string id, text;
    if (c.n == 1) text = c.s(0);
    else if (c.n > 1) {
        id = c.t[0].ref ? c.s(0) : std::to_string(c.a[0].i);
        text = c.rt.format(c.a + 1, c.t + 1, c.n - 1);
    }
    c.rt.step(k, id, text);
    return I(0);
}
std::chrono::nanoseconds unit(C& c, int i) {
    int64_t v = std::clamp<int64_t>(c.a[i].i, 0, 1000000000);
    return c.t[0].k == Timer ? std::chrono::nanoseconds(v * 1000000000) : std::chrono::nanoseconds(v * 1000000);
}
void startTimer(C& c, std::chrono::nanoseconds first, std::chrono::nanoseconds period) {
    auto& t = c.rt.timers[refOff(c.a[0])];
    t.active = true;
    t.due = Clock::now() + first;
    t.period = period;
}
std::string ip(uint32_t v) { return strf("%u.%u.%u.%u", v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24); }

// Last response for a request object; nullptr if there is none.
Runtime::DiagState* last(C& c, int i) {
    auto it = c.rt.diag.find(refOff(c.a[i]));
    return it == c.rt.diag.end() || !it->second.have ? nullptr : &it->second;
}
int respCode(DiagObj* d) { return !d->len ? 0 : d->data[0] == 0x7F ? (d->len > 2 ? d->data[2] : 0) : -1; }

std::mt19937 g_rng{std::random_device{}()};

const Def kDefs[] = {
    // --- output / strings ---
    {{"write", Void, "s*"}, [](C& c) { c.rt.userWrite(c.rt.format(c.a, c.t, c.n)); return I(0); }},
    {{"writeEx", Void, "iis*"}, [](C& c) { c.rt.userWrite(c.rt.format(c.a + 2, c.t + 2, c.n - 2)); return I(0); }},
    {{"writeLineEx", Void, "iis*"}, [](C& c) { c.rt.userWrite(c.rt.format(c.a + 2, c.t + 2, c.n - 2)); return I(0); }},
    {{"writeClear", Void, "i"}, [](C&) { return I(0); }},
    {{"snprintf", I32, "sis*"}, [](C& c) {
        std::string r = c.rt.format(c.a + 2, c.t + 2, c.n - 2);
        c.rt.setStr(c.a[0], r, (size_t)std::max<int64_t>(c.a[1].i, 0));
        return I((int64_t)r.size()); }},
    {{"strlen", I32, "s"}, [](C& c) { return I((int64_t)c.s(0).size()); }},
    {{"strncpy", Void, "ssi"}, [](C& c) { c.rt.setStr(c.a[0], c.s(1), (size_t)std::max<int64_t>(c.a[2].i, 0)); return I(0); }},
    {{"strncat", Void, "ssi"}, [](C& c) { c.rt.setStr(c.a[0], c.s(0) + c.s(1), (size_t)std::max<int64_t>(c.a[2].i, 0)); return I(0); }},
    {{"strncmp", I32, "ssi"}, [](C& c) { return I(strncmp(c.s(0).c_str(), c.s(1).c_str(), (size_t)std::max<int64_t>(c.a[2].i, 0))); }},
    {{"strstr", I32, "ss"}, [](C& c) { size_t p = c.s(0).find(c.s(1)); return I(p == std::string::npos ? -1 : (int64_t)p); }},
    {{"substr_cpy", Void, "ssiii"}, [](C& c) {
        std::string s = c.s(1);
        size_t b = (size_t)std::clamp<int64_t>(c.a[2].i, 0, (int64_t)s.size());
        c.rt.setStr(c.a[0], s.substr(b, c.a[3].i < 0 ? std::string::npos : (size_t)c.a[3].i), (size_t)std::max<int64_t>(c.a[4].i, 0));
        return I(0); }},
    {{"toLower", I8, "i"}, [](C& c) { return I(tolower((int)(c.a[0].i & 255))); }},
    {{"toUpper", I8, "i"}, [](C& c) { return I(toupper((int)(c.a[0].i & 255))); }},
    {{"atol", I32, "s"}, [](C& c) { std::string s = trim(c.s(0)); bool h = s.size() > 2 && s[0] == '0' && (s[1] | 32) == 'x'; return I((int32_t)strtoll(s.c_str(), nullptr, h ? 16 : 10)); }},
    {{"atodbl", F64, "s"}, [](C& c) { return F(strtod(c.s(0).c_str(), nullptr)); }},
    {{"_atoi64", I64, "s"}, [](C& c) { return I(strtoll(c.s(0).c_str(), nullptr, 0)); }},
    {{"ltoa", Void, "isi"}, [](C& c) {
        int b = (int)c.a[2].i;
        if (b < 2 || b > 36) c.rt.fail("ltoa: invalid base");
        int64_t v = c.a[0].i;
        bool neg = b == 10 && v < 0;
        uint64_t u = neg ? 0 - (uint64_t)v : b == 10 ? (uint64_t)v : (uint32_t)v;
        std::string s;
        do { s.insert(s.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[u % b]); u /= b; } while (u);
        c.rt.setStr(c.a[1], neg ? "-" + s : s, SIZE_MAX);
        return I(0); }},
    {{"memcpy", Void, "bbi"}, [](C& c) { memmove(c.buf(0, c.a[2].i), c.buf(1, c.a[2].i), (size_t)c.a[2].i); return I(0); }},
    {{"memcmp", I32, "bbi"}, [](C& c) { return I(memcmp(c.buf(0, c.a[2].i), c.buf(1, c.a[2].i), (size_t)c.a[2].i)); }},
    // --- math ---
    {{"abs", I64, "i"}, [](C& c) { return I(c.a[0].i < 0 ? -c.a[0].i : c.a[0].i); }},
    {{"fabs", F64, "f"}, [](C& c) { return F(std::fabs(c.a[0].f)); }},
    {{"sqrt", F64, "f"}, [](C& c) { return F(std::sqrt(c.a[0].f)); }},
    {{"sin", F64, "f"}, [](C& c) { return F(std::sin(c.a[0].f)); }},
    {{"cos", F64, "f"}, [](C& c) { return F(std::cos(c.a[0].f)); }},
    {{"exp", F64, "f"}, [](C& c) { return F(std::exp(c.a[0].f)); }},
    {{"_log", F64, "f"}, [](C& c) { return F(std::log(c.a[0].f)); }},
    {{"_log10", F64, "f"}, [](C& c) { return F(std::log10(c.a[0].f)); }},
    {{"_pow", F64, "ff"}, [](C& c) { return F(std::pow(c.a[0].f, c.a[1].f)); }},
    {{"_ceil", F64, "f"}, [](C& c) { return F(std::ceil(c.a[0].f)); }},
    {{"_floor", F64, "f"}, [](C& c) { return F(std::floor(c.a[0].f)); }},
    {{"_round", I32, "f"}, [](C& c) { return I((int32_t)std::llround(c.a[0].f)); }},
    {{"_max", F64, "ff"}, [](C& c) { return F(std::max(c.a[0].f, c.a[1].f)); }},
    {{"_min", F64, "ff"}, [](C& c) { return F(std::min(c.a[0].f, c.a[1].f)); }},
    {{"random", U32, "i"}, [](C& c) { return I(c.a[0].i > 0 ? (int64_t)(g_rng() % (uint32_t)std::min<int64_t>(c.a[0].i, 0xFFFFFFFF)) : 0); }},
    {{"swapWord", U16, "i"}, [](C& c) { return I(_byteswap_ushort((uint16_t)c.a[0].i)); }},
    {{"swapInt", I16, "i"}, [](C& c) { return I((int16_t)_byteswap_ushort((uint16_t)c.a[0].i)); }},
    {{"swapDWord", U32, "i"}, [](C& c) { return I(_byteswap_ulong((uint32_t)c.a[0].i)); }},
    {{"swapLong", I32, "i"}, [](C& c) { return I((int32_t)_byteswap_ulong((uint32_t)c.a[0].i)); }},
    // --- time and control ---
    {{"timeNow", U32, ""}, [](C& c) { return I((uint32_t)(c.rt.relNs() / 10000)); }},
    {{"timeNowNS", I64, ""}, [](C& c) { return I((int64_t)c.rt.relNs()); }},
    {{"timeNowInt64", I64, ""}, [](C& c) { return I((int64_t)c.rt.relNs()); }},
    {{"timeNowFloat", F64, ""}, [](C& c) { return F((double)c.rt.relNs() / 10000.0); }},
    {{"setTimer", Void, "ti|tii"}, [](C& c) {
        auto d = unit(c, 1);
        if (c.n == 3) d += std::chrono::nanoseconds(c.a[2].i);
        startTimer(c, d, {});
        return I(0); }},
    {{"setTimerCyclic", Void, "ti|tii"}, [](C& c) {
        auto p = unit(c, c.n - 1);
        if (p.count() < 1000000) c.rt.fail("setTimerCyclic: the period must be at least 1 ms");
        startTimer(c, unit(c, 1), p);
        return I(0); }},
    {{"cancelTimer", Void, "t"}, [](C& c) { c.rt.timers[refOff(c.a[0])].active = false; return I(0); }},
    {{"isTimerActive", I32, "t"}, [](C& c) { return I(c.rt.timers[refOff(c.a[0])].active); }},
    {{"stop", Void, ""}, [](C& c) -> Value { c.rt.stopping = true; throw StopRun{}; }},
    {{"runError", Void, "ii"}, [](C& c) -> Value { c.rt.fail(strf("runError(%lld, %lld)", (long long)c.a[0].i, (long long)c.a[1].i)); }},
    {{"output", Void, "m"}, [](C& c) { c.rt.output(refOff(c.a[0])); return I(0); }},
    // --- test control ---
    {{"testCaseTitle", Void, "ss"}, [](C& c) { c.rt.setTitle(c.s(0) + " " + c.s(1), false); return I(0); }},
    {{"testCaseDescription", Void, "s"}, [](C& c) { c.rt.setDescription(c.s(0)); return I(0); }},
    {{"testCaseComment", Void, "s"}, [](C& c) { c.rt.step(TestStep::Info, "", c.s(0)); return I(0); }},
    {{"testModuleTitle", Void, "s"}, [](C& c) { c.rt.setTitle(c.s(0), true); return I(0); }},
    {{"testModuleDescription", Void, "s"}, [](C& c) { c.rt.write(c.s(0)); return I(0); }},
    {{"testGroupBegin", Void, "ss?s"}, [](C& c) { c.rt.write("Group " + c.s(0) + " " + c.s(1)); return I(0); }},
    {{"testGroupEnd", Void, ""}, [](C&) { return I(0); }},
    {{"testStep", Void, "?**"}, [](C& c) { return stepFn(c, TestStep::Info); }},
    {{"testStepPass", Void, "?**"}, [](C& c) { return stepFn(c, TestStep::Pass); }},
    {{"testStepFail", Void, "?**"}, [](C& c) { return stepFn(c, TestStep::Fail); }},
    {{"testStepWarning", Void, "?**"}, [](C& c) { return stepFn(c, TestStep::Warning); }},
    {{"testCaseFail", Void, "?s"}, [](C& c) { c.rt.step(TestStep::Fail, "", c.n ? c.s(0) : "testCaseFail"); return I(0); }},
    {{"testGetVerdictLastTestCase", I32, ""}, [](C& c) { return I(c.rt.lastVerdict); }},
    {{"testGetVerdictModule", I32, ""}, [](C& c) { return I(c.rt.moduleFails > 0); }},
    {{"testWaitForTimeout", I32, "i"}, [](C& c) { return I(c.rt.wait({Runtime::Wait::Time}, c.a[0].i)); }},
    {{"testWaitForMessage", I32, "i|Mi"}, [](C& c) {
        Runtime::Wait w{Runtime::Wait::Message};
        w.any = c.n == 1;
        if (c.n == 2) w.id = c.t[0].k == Msg ? c.msg(0)->id : (uint32_t)c.a[0].i;
        return I(c.rt.wait(w, c.a[c.n - 1].i)); }},
    {{"testGetWaitEventMsgData", I32, "m|im"}, [](C& c) {
        if (!c.rt.haveWaitFrame) return I(-1);
        auto* m = c.msg(c.n - 1);
        auto& f = c.rt.lastWaitFrame;
        m->id = f.id | (f.ext ? 0x80000000u : 0);
        m->dlc = f.fd ? lenToDlc(f.len) : f.len;
        m->fd = f.fd;
        m->brs = f.brs;
        m->rtr = f.rtr;
        m->ch = f.ch;
        m->dir = 0;
        m->t = (int64_t)c.rt.relNs() - (int64_t)(nowNs() - f.t);
        memcpy(m->data, f.data, 64);
        return I(0); }},
    {{"testWaitForSignalInRange", I32, "gffi"}, [](C& c) {
        Runtime::Wait w{Runtime::Wait::Signal};
        w.msg = (int)(c.a[0].i >> 32);
        w.sig = (int)(uint32_t)c.a[0].i;
        w.lo = c.a[1].f;
        w.hi = c.a[2].f;
        if (c.rt.sigData.count(w.msg)) {
            double v = c.rt.signal(w.msg, w.sig);
            if (v >= w.lo && v <= w.hi) return I(1);
        }
        return I(c.rt.wait(w, c.a[3].i)); }},
    {{"testWaitForSignalMatch", I32, "gfi"}, [](C& c) {
        Runtime::Wait w{Runtime::Wait::Signal};
        w.msg = (int)(c.a[0].i >> 32);
        w.sig = (int)(uint32_t)c.a[0].i;
        double tol = std::fabs(c.rt.prog.dbc->msg[w.msg].sig[w.sig].factor) / 2;
        w.lo = c.a[1].f - tol;
        w.hi = c.a[1].f + tol;
        if (c.rt.sigData.count(w.msg)) {
            double v = c.rt.signal(w.msg, w.sig);
            if (v >= w.lo && v <= w.hi) return I(1);
        }
        return I(c.rt.wait(w, c.a[2].i)); }},
    {{"checkSignalInRange", I32, "gff"}, [](C& c) {
        int m = (int)(c.a[0].i >> 32);
        double v = c.rt.signal(m, (int)(uint32_t)c.a[0].i);
        return I(c.rt.sigData.count(m) && v >= c.a[1].f && v <= c.a[2].f); }},
    {{"testValidateSignalInRange", I32, "sgff"}, [](C& c) {
        int m = (int)(c.a[1].i >> 32), s = (int)(uint32_t)c.a[1].i;
        double v = c.rt.signal(m, s);
        bool ok = c.rt.sigData.count(m) && v >= c.a[2].f && v <= c.a[3].f;
        c.rt.step(ok ? TestStep::Pass : TestStep::Fail, c.s(0), strf("%s = %g, expected %g..%g", c.rt.prog.dbc->msg[m].sig[s].name.c_str(), v, c.a[2].f, c.a[3].f));
        return I(ok ? 0 : 1); }},
    // --- diagnostics ---
    {{"flashRun", I32, "s|ss"}, [](C& c) { return I(c.rt.flash(c.s(0), c.n > 1 ? c.s(1) : "")); }},
    {{"flashFailedService", I32, ""}, [](C& c) { return I(c.rt.flashSid); }},
    {{"diagSendRequest", I32, "q"}, [](C& c) { c.rt.diagSend(refOff(c.a[0])); return I(0); }},
    {{"diagResize", I32, "di"}, [](C& c) {
        if (c.a[1].i < 0 || c.a[1].i > kDiagMax) c.rt.fail("diagResize: invalid size");
        auto* d = c.diag(0);
        if (c.a[1].i > d->len) memset(d->data + d->len, 0, (size_t)c.a[1].i - d->len);
        d->len = (uint32_t)c.a[1].i;
        return I(0); }},
    {{"diagGetPrimitiveSize", I32, "d"}, [](C& c) { return I(c.diag(0)->len); }},
    {{"diagSetPrimitiveByte", I32, "dii"}, [](C& c) {
        auto* d = c.diag(0);
        if (c.a[1].u >= d->len) c.rt.fail("diagSetPrimitiveByte: position is outside of the object, use diagResize first");
        d->data[c.a[1].i] = (uint8_t)c.a[2].i;
        return I(0); }},
    {{"diagGetPrimitiveByte", I32, "di"}, [](C& c) { auto* d = c.diag(0); return I(c.a[1].u < d->len ? d->data[c.a[1].i] : -1); }},
    {{"diagSetPrimitiveData", I32, "dbi"}, [](C& c) {
        if (c.a[2].i > kDiagMax) c.rt.fail("diagSetPrimitiveData: too long");
        memcpy(c.diag(0)->data, c.buf(1, c.a[2].i), (size_t)c.a[2].i);
        c.diag(0)->len = (uint32_t)c.a[2].i;
        return I(0); }},
    {{"diagGetPrimitiveData", I32, "dbi"}, [](C& c) {
        int64_t k = std::min<int64_t>(c.a[2].i, c.diag(0)->len);
        memcpy(c.buf(1, k), c.diag(0)->data, (size_t)k);
        return I(k); }},
    {{"diagGetLastResponse", I32, "r|qr"}, [](C& c) {
        Runtime::DiagState* d = nullptr;
        if (c.n == 2) d = last(c, 0);
        else for (auto& [a, s] : c.rt.diag) if (s.have && (!d || s.seq > d->seq)) d = &s;
        if (!d) return I(-1);
        auto* r = c.diag(c.n - 1);
        r->len = (uint32_t)std::min<size_t>(d->resp.size(), kDiagMax);
        memcpy(r->data, d->resp.data(), r->len);
        return I(0); }},
    {{"diagGetLastResponseCode", I32, "?q"}, [](C& c) {
        if (c.n) { auto* d = last(c, 0); return I(d ? d->code : 0); }
        Runtime::DiagState* d = nullptr;
        for (auto& [a, s] : c.rt.diag) if (s.have && (!d || s.seq > d->seq)) d = &s;
        return I(d ? d->code : 0); }},
    {{"diagGetResponseCode", I32, "r"}, [](C& c) { return I(respCode(c.diag(0))); }},
    {{"diagIsPositiveResponse", I32, "r"}, [](C& c) { return I(respCode(c.diag(0)) == -1); }},
    {{"diagIsNegativeResponse", I32, "r"}, [](C& c) { return I(respCode(c.diag(0)) > 0); }},
    {{"diagSetTarget", I32, "s"}, [](C&) { return I(0); }},
    {{"diagStartTesterPresent", I32, "?s"}, [](C& c) { std::string e; auto& u = c.rt.uds(e); if (!u) { c.rt.write(e); return I(-1); } u->testerPresent(true); return I(0); }},
    {{"diagStopTesterPresent", I32, "?s"}, [](C& c) { std::string e; auto& u = c.rt.uds(e); if (u) u->testerPresent(false); return I(0); }},
    {{"diagGetTesterPresentState", I32, "?s"}, [](C& c) { std::string e; auto& u = c.rt.uds(e); return I(u && u->testerPresentOn()); }},
    {{"diagGenerateKeyFromSeed", I32, "biissbi&"}, [](C& c) {
        auto* s = c.buf(0, c.a[1].i);
        Bytes key;
        std::string e;
        if (!generateKey(c.rt.cfg.seedKeyDll, Bytes(s, s + c.a[1].i), (uint32_t)c.a[2].i, c.s(3), key, e)) { c.rt.write(e); return I(-1); }
        if ((int64_t)key.size() > c.a[6].i) return I(-1);
        memcpy(c.buf(5, (int64_t)key.size()), key.data(), key.size());
        uint32_t k = (uint32_t)key.size();
        memcpy(c.rt.at(refOff(c.a[7]), 4), &k, 4);
        return I(0); }},
    {{"testWaitForDiagRequestSent", I32, "qi"}, [](C& c) {
        uint32_t o = refOff(c.a[0]);
        if (c.rt.diag[o].sent) return I(1);
        Runtime::Wait w{Runtime::Wait::DiagSent};
        w.id = o;
        return I(c.rt.wait(w, c.a[1].i)); }},
    {{"testWaitForDiagResponse", I32, "i|qi"}, [](C& c) {
        Runtime::Wait w{Runtime::Wait::DiagResp};
        if (c.n == 1) {
            w.any = true;
            uint64_t newest = 0;
            bool have = false;
            for (auto& [a, s] : c.rt.diag) if (s.seq > newest) newest = s.seq, have = s.have;
            if (have) return I(1);
        } else {
            w.id = refOff(c.a[0]);
            if (c.rt.diag[w.id].have) return I(1);
        }
        return I(c.rt.wait(w, c.a[c.n - 1].i)); }},
    // --- UDP ---
    {{"ipGetAddressAsNumber", U32, "s"}, [](C& c) {
        unsigned a, b, d, e;
        if (sscanf_s(c.s(0).c_str(), "%u.%u.%u.%u", &a, &b, &d, &e) != 4 || (a | b | d | e) > 255) return I(0xFFFFFFFF);
        return I(a | b << 8 | d << 16 | (int64_t)e << 24); }},
    {{"udpOpen", U32, "ii"}, [](C& c) { return I(c.rt.openUdp(ip((uint32_t)c.a[0].i), (uint16_t)c.a[1].i)); }},
    {{"udpClose", I32, "i"}, [](C& c) { c.rt.udpRx.erase((int)c.a[0].i); return I(c.rt.udp.erase((int)c.a[0].i) ? 0 : -1); }},
    {{"udpSendTo", I32, "iiibi"}, [](C& c) {
        auto it = c.rt.udp.find((int)c.a[0].i);
        if (it == c.rt.udp.end()) return I(-1);
        auto* p = c.buf(3, c.a[4].i);
        std::string e;
        bool ok = it->second->sendTo(ip((uint32_t)c.a[1].i), (uint16_t)c.a[2].i, Bytes(p, p + c.a[4].i), e);
        if (!ok) c.rt.write(e);
        else c.rt.note(TestStep::Tx, "UDP", ip((uint32_t)c.a[1].i) + strf(":%u  ", (unsigned)c.a[2].i) + hex(p, std::min<size_t>((size_t)c.a[4].i, 256)));
        return I(ok ? 0 : -1); }},
    {{"udpReceiveFrom", I32, "ibi"}, [](C& c) {
        if (!c.rt.udp.count((int)c.a[0].i)) return I(-1);
        c.buf(1, c.a[2].i);
        c.rt.udpRx[(int)c.a[0].i] = {makeRef(refOff(c.a[1]), (uint32_t)c.a[2].i)};
        return I(0); }},
};
}  // namespace

const std::vector<BuiltinSig>& builtinSigs() {
    static const std::vector<BuiltinSig> v = [] {
        std::vector<BuiltinSig> r;
        for (auto& d : kDefs) r.push_back(d.s);
        return r;
    }();
    return v;
}
Value callBuiltin(int id, Runtime& rt, Value* a, const ArgT* t, int n) {
    C c{rt, a, t, n};
    return kDefs[id].f(c);
}

void Runtime::setTitle(const std::string& t, bool module) {
    std::lock_guard l(rm_);
    if (module) rep_.title = t;
    else if (curTest_ >= 0) rep_.tests[curTest_].title = t;
}
void Runtime::setDescription(const std::string& t) {
    std::lock_guard l(rm_);
    if (curTest_ >= 0) rep_.tests[curTest_].description = t;
}

}  // namespace bb::capl
