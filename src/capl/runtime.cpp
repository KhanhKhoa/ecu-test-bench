#include "runtime.h"
#include "../core/flash.h"
#include <algorithm>
#include <cmath>

namespace bb::capl {

Runtime::Runtime(const Program& p, CanPort& c, const Config& k) : prog(p), cfg(k), port(c), mem(p.mem), stack_(65536) {
    for (auto& h : p.handler) if (h.kind == Handler::Message) msgHandlers_.push_back(&h);
    rep_.info = setupInfo(k);
}
Runtime::~Runtime() {
    stop();
    if (dth_.joinable()) dth_.join();
    if (sub_) port.hub.unsubscribe(sub_);
}

void Runtime::stop() {
    stopping = true;
    dcancel_ = true;
    qcv_.notify_all();
    dcv_.notify_all();
}
void Runtime::post(Ev e) {
    {
        std::lock_guard l(qm_);
        if (q_.size() > 200000) return;
        q_.push_back(std::move(e));
    }
    qcv_.notify_one();
}
void Runtime::key(int k) { Ev e{Ev::Key}; e.i = k; post(e); }

void Runtime::write(const std::string& s) { if (onWrite) onWrite(s); }

void Runtime::setStr(Value ref, const std::string& s, size_t max) {
    size_t cap = std::min<size_t>(refCount(ref), max);
    if (!cap) return;
    size_t n = std::min(s.size(), cap - 1);
    auto* p = at(refOff(ref), n + 1);
    memcpy(p, s.data(), n);
    p[n] = 0;
}

std::string Runtime::format(Value* a, const ArgT* t, int n) {
    std::string f = str(a[0]), o;
    int k = 1;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] != '%') { o += f[i]; continue; }
        if (f[i + 1] == '%') { o += '%'; i++; continue; }
        std::string sp = "%";
        size_t j = i + 1;
        while (j < f.size() && strchr("-+ #0", f[j])) sp += f[j++];
        size_t digits = 0;
        while (j < f.size() && (isdigit((unsigned char)f[j]) || f[j] == '.') && digits++ < 6) sp += f[j++];
        while (j < f.size() && (f[j] == 'l' || f[j] == 'h' || f[j] == 'L')) j++;
        if (f.compare(j, 3, "I64") == 0) j += 3;
        if (j >= f.size()) { o += f.substr(i); break; }
        char c = f[j];
        if (!strchr("diuxXocsfgGeE", c)) { o += f.substr(i, j - i + 1); i = j; continue; }
        i = j;
        if (k >= n) fail("Too few arguments for the format string \"" + f + "\"");
        Value v = a[k];
        ArgT at_ = t[k++];
        if (c == 's') {
            if (!at_.ref) fail("%s needs a char array");
            o += strf((sp + "s").c_str(), str(v).c_str());
        } else if (at_.ref) fail(strf("%%%c needs a number", c));
        else if (strchr("fgGeE", c)) o += strf((sp + c).c_str(), convert(at_.k, F64, v).f);
        else {
            int64_t x = convert(at_.k, I64, v).i;
            if (c == 'c') o += (char)x;
            else {
                if (strchr("uxXo", c) && at_.k < I64) x = (uint32_t)x;  // negative 32-bit values print as in C
                o += strf((sp + "ll" + c).c_str(), (long long)x);
            }
        }
    }
    return o;
}

void Runtime::step(TestStep::K k, const std::string& id, const std::string& text) {
    static const char* n[] = {"", "PASS ", "FAIL ", "WARN "};
    {
        std::lock_guard l(rm_);
        (curTest_ >= 0 ? rep_.tests[curTest_].steps : rep_.other).push_back({nowMs() / 1000, k, id, text});
        if (curTest_ >= 0 && k == TestStep::Fail) rep_.tests[curTest_].verdict = TestResult::Failed;
    }
    if (k == TestStep::Fail) moduleFails++;
    write("  " + std::string(n[k]) + (id.empty() ? "" : "[" + id + "] ") + text);
}
Report Runtime::report(bool withLog) {
    std::lock_guard l(rm_);
    if (withLog) return rep_;
    Report r;
    for (auto& t : rep_.tests) { r.tests.emplace_back(); r.tests.back().name = t.name; r.tests.back().verdict = t.verdict; }
    return r;
}
void Runtime::note(TestStep e) {
    const size_t limit = 50000;  // per test case; steps and verdicts are always kept
    std::lock_guard l(rm_);
    auto& v = curTest_ >= 0 ? rep_.tests[curTest_].steps : rep_.other;
    if (v.size() == limit) v.push_back({e.t, TestStep::Warning, "", "The log is full. Only test steps are recorded from here on."});
    else if (v.size() < limit) v.push_back(std::move(e));
}

// ---- signals and messages ----
double Runtime::signal(int m, int s) {
    auto it = sigData.find(m);
    static const std::array<uint8_t, 64> zero{};
    return prog.dbc->msg[m].sig[s].phys(it == sigData.end() ? zero.data() : it->second.first.data(), 64);
}
void Runtime::setSignal(int m, int s, double v) {
    auto& d = sigData[m];
    auto& dm = prog.dbc->msg[m];
    dm.sig[s].setPhys(d.first.data(), 64, v);
    CanFrame f;
    f.id = dm.id;
    f.ext = dm.ext;
    f.len = (uint8_t)dm.len;
    f.fd = f.brs = dm.len > 8;
    memcpy(f.data, d.first.data(), 64);
    std::string e;
    double t = nowMs() / 1000;  // before sending: the answer may arrive before send() returns
    if (!port.send(f, e)) write("Error: cannot send " + dm.name + ": " + e);
    else if (!handler_) note(TestStep{t, TestStep::Tx, dm.name, frameText(f, &dm)});
}
void Runtime::output(uint32_t off) {
    MsgObj m;
    memcpy(&m, at(off, sizeof m), sizeof m);
    CanFrame f;
    f.id = m.id & 0x1FFFFFFF;
    f.ext = m.id >> 31;
    f.ch = m.ch ? (uint8_t)m.ch : 1;
    f.fd = m.fd;
    f.brs = m.brs && m.fd;
    f.rtr = m.rtr;
    f.len = m.fd ? dlcToLen(m.dlc) : std::min<uint8_t>(m.dlc, 8);
    memcpy(f.data, m.data, f.len);
    std::string e;
    double at0 = nowMs() / 1000;
    if (!port.send(f, e)) {
        std::string t = strf("output of message 0x%X failed: ", f.id) + e;
        if (curTest_ >= 0) step(TestStep::Warning, "", t);
        else write("Error: " + t);
    } else if (!handler_) {  // frames from event handlers (cyclic traffic) would hide the test flow
        auto* dm = prog.dbc->find(f.id, f.ext);
        note(TestStep{at0, TestStep::Tx, dm ? dm->name : "Message", frameText(f, dm)});
    }
}

// ---- events ----
uint32_t Runtime::scratch(size_t n) {
    if (depth_ >= kMaxNest) fail("Events are nested too deeply");
    uint32_t o = prog.thisBase + depth_ * (uint32_t)(sizeof(DiagObj) + 8);
    memset(at(o, n), 0, n);
    return o;
}
void Runtime::fire(int func, Value v) {
    Value old = this_;
    this_ = v;
    depth_++;
    handler_++;
    call(func);
    handler_--;
    depth_--;
    this_ = old;
}
void Runtime::fireAll(Handler::Kind k) { for (auto& h : prog.handler) if (h.kind == k) fire(h.func, {}); }

void Runtime::fireTimers() {
    for (;;) {
        auto now = Clock::now();
        auto best = timers.end();
        for (auto i = timers.begin(); i != timers.end(); ++i)
            if (i->second.active && i->second.due <= now && (best == timers.end() || i->second.due < best->second.due)) best = i;
        if (best == timers.end()) return;
        uint32_t a = best->first;
        if (best->second.period.count()) {
            best->second.due += best->second.period;
            if (best->second.due < now - std::chrono::seconds(1)) best->second.due = now + best->second.period;  // do not pile up
        } else best->second.active = false;
        for (auto& h : prog.handler) if (h.kind == Handler::TimerEv && a >= h.lo && a <= h.hi) fire(h.func, makeRef(a, 1));
        if (stopping) throw StopRun{};
    }
}

void Runtime::dispatch(Ev& e, Wait* w) {
    if (e.k == Ev::Frame) {
        const CanFrame& f = e.f;
        if (f.err) return fireAll(Handler::ErrorFrame);
        if (f.tx) return;  // own frames do not trigger handlers, as in a CANoe node
        uint32_t id = f.id | (f.ext ? 0x80000000u : 0);
        const DbcMessage* dm = prog.dbc->find(f.id, f.ext);
        int di = dm ? (int)(dm - prog.dbc->msg.data()) : -1;
        if (dm) {
            auto& d = sigData[di];
            d.second = true;
            d.first.fill(0);
            memcpy(d.first.data(), f.data, f.len);
            for (auto& h : prog.handler) {
                if (h.kind != Handler::Signal || h.msg != di || !dm->present(dm->sig[h.sig], f.data, f.len)) continue;
                Value v;
                v.f = signal(di, h.sig);
                auto key = std::make_pair(di, h.func);
                auto old = sigLast_.find(key);
                if (h.onChange && old != sigLast_.end() && old->second == v.f) continue;
                sigLast_[key] = v.f;
                fire(h.func, v);
            }
        }
        // "on message *" only sees messages without a handler of their own
        bool specific = false;
        for (int pass = 0; pass < 2 && !specific; pass++)
            for (auto* h : msgHandlers_) {
                if (h->any != (pass == 1) || (h->ch && h->ch != f.ch) || (!h->any && (id < h->lo || id > h->hi))) continue;
                specific = true;
                uint32_t o = scratch(sizeof(MsgObj));
                MsgObj m{};
                m.id = id;
                m.dlc = f.fd ? lenToDlc(f.len) : f.len;
                m.fd = f.fd;
                m.brs = f.brs;
                m.esi = f.esi;
                m.rtr = f.rtr;
                m.ch = f.ch;
                m.dbc = di;
                m.t = (int64_t)(f.t - t0_);
                memcpy(m.data, f.data, 64);
                memcpy(at(o, sizeof m), &m, sizeof m);
                fire(h->func, makeRef(o, 1));
            }
        if (w && ((w->k == Wait::Message && (w->any || w->id == id)))) {
            lastWaitFrame = f;
            haveWaitFrame = true;
            w->done = true;
        }
        if (w && w->k == Wait::Signal && w->msg == di) {
            double v = signal(w->msg, w->sig);
            w->done = v >= w->lo && v <= w->hi;
        }
    } else if (e.k == Ev::Key) {
        bool hit = false;
        for (int pass = 0; pass < 2 && !hit; pass++)
            for (auto& h : prog.handler) if (h.kind == Handler::Key && h.any == (pass == 1) && (h.any || h.lo == (uint32_t)e.i)) {
                Value v;
                v.i = e.i;
                hit = true;
                fire(h.func, v);
            }
    } else if (e.k == Ev::DiagSent) {
        auto& d = diag[e.addr];
        if (d.seq != e.seq) return;
        d.sent = true;
        if (w && w->k == Wait::DiagSent && w->id == e.addr) w->done = true;
    } else if (e.k == Ev::DiagDone) {
        auto& d = diag[e.addr];
        if (d.seq != e.seq) return;
        d.busy = false;
        if (e.r.kind == UdsResponse::Error) write("Diagnostics error: " + e.r.error);
        if (e.r.kind != UdsResponse::Positive && e.r.kind != UdsResponse::Negative) return;
        d.sent = d.have = true;
        d.resp = e.r.data;
        d.code = e.r.kind == UdsResponse::Positive ? -1 : e.r.nrc;
        int32_t q = ((DiagObj*)at(e.addr, sizeof(DiagObj)))->qual;
        for (auto& h : prog.handler) {
            if (h.kind != Handler::DiagResponse || (!h.any && (int32_t)h.lo != q)) continue;
            uint32_t o = scratch(sizeof(DiagObj));
            auto* r = (DiagObj*)at(o, sizeof(DiagObj));
            r->qual = q;
            r->len = (uint32_t)std::min<size_t>(d.resp.size(), kDiagMax);
            memcpy(r->data, d.resp.data(), r->len);
            fire(h.func, makeRef(o, 1));
        }
        if (w && w->k == Wait::DiagSent && w->id == e.addr) w->done = true;
        if (w && w->k == Wait::DiagResp && (w->any || w->id == e.addr)) w->done = true;
    } else if (e.k == Ev::FlashDone) {
        if (w && w->k == Wait::Flash) w->done = true;
    } else if (e.k == Ev::Udp) {
        auto it = udpRx.find(e.i);
        if (it == udpRx.end()) return;
        note(TestStep::Rx, "UDP", e.ip + strf(":%u  ", e.port) + hex(e.data.data(), std::min<size_t>(e.data.size(), 256)) + (e.data.size() > 256 ? strf(" ... (%zu bytes)", e.data.size()) : ""));
        Value buf = it->second.buf;
        udpRx.erase(it);
        uint32_t n = (uint32_t)std::min<size_t>(e.data.size(), refCount(buf));
        memcpy(at(refOff(buf), n), e.data.data(), n);
        int f = prog.find("OnUdpReceiveFrom");
        if (f < 0 || prog.func[f].nargs != 6) return;
        unsigned a, b, c, d;
        sscanf_s(e.ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d);
        Value v{};
        v.i = e.i; push(v);
        v.i = 0; push(v);
        v.i = a | b << 8 | c << 16 | (int64_t)d << 24; push(v);
        v.i = e.port; push(v);
        push(buf);
        v.i = n; push(v);
        fire(f, {});
        if (prog.func[f].ret != Void) {}
    }
}

bool Runtime::pump(Clock::time_point until, Wait* w) {
    for (;;) {
        if (stopping) throw StopRun{};
        fireTimers();
        auto dl = until;
        for (auto& [a, t] : timers) if (t.active && t.due < dl) dl = t.due;
        Ev e;
        {
            std::unique_lock l(qm_);
            qcv_.wait_until(l, dl, [&] { return !q_.empty() || stopping; });
            if (stopping) throw StopRun{};
            if (q_.empty()) {
                l.unlock();
                if (Clock::now() >= until) return false;
                continue;
            }
            e = std::move(q_.front());
            q_.pop_front();
        }
        dispatch(e, w);
        if (w && w->done) return true;
        if (Clock::now() >= until) {
            // Busy bus: do not let queued traffic extend the wait forever, but honour what arrived in time.
            if (e.k == Ev::Frame && e.f.t < nowNs() - 50000000 && !(w && w->k == Wait::Time)) continue;
            return false;
        }
    }
}

int Runtime::wait(Wait w, int64_t ms) {
    if (handler_) fail("Test wait functions cannot be used inside event handlers");
    if (ms < 0) ms = 0;
    if (ms > 86400000) ms = 86400000;
    if (w.k == Wait::Message) haveWaitFrame = false;
    if (w.k == Wait::Time) note(TestStep::Info, "", strf("Wait %lld ms", (long long)ms));
    bool ok = pump(Clock::now() + std::chrono::milliseconds(ms), &w);
    const DbcMessage* m = w.k == Wait::Message ? prog.dbc->find(ok ? lastWaitFrame.id : w.id & 0x1FFFFFFF, ok ? lastWaitFrame.ext : w.id >> 31) : nullptr;
    if (ok && w.k == Wait::Message) note({(double)(int64_t)(lastWaitFrame.t - t0_) / 1e9, TestStep::Rx, m ? m->name : "Message", frameText(lastWaitFrame, m)});
    if (!ok && w.k == Wait::Message) note(TestStep::Warning, "", (w.any ? std::string("No message") : strf("No message 0x%X ", w.id & 0x1FFFFFFF) + (m ? m->name : "")) + strf(" within %lld ms", (long long)ms));
    if (w.k == Wait::Signal) {
        auto& g = prog.dbc->msg[w.msg].sig[w.sig];
        note(ok ? TestStep::Info : TestStep::Warning, "", g.name + strf(ok ? " = %g, within %g..%g" : " = %g, not within %g..%g", signal(w.msg, w.sig), w.lo, w.hi) + (ok ? "" : strf(" after %lld ms", (long long)ms)));
    }
    if (!ok && w.k == Wait::DiagResp) note(TestStep::Warning, "", strf("No diagnostic response within %lld ms", (long long)ms));
    return ok;
}

// ---- diagnostics ----
std::unique_ptr<UdsClient>& Runtime::uds(std::string& err) {
    std::lock_guard l(um_);
    if (!uds_) {
        auto t = cfg.doip ? makeDoipTransport(cfg.ip, err, &dcancel_) : makeIsoTpTransport(port, cfg.tp, &dcancel_);
        if (t) uds_ = std::make_unique<UdsClient>(std::move(t), cfg.timing);
        if (uds_) uds_->onTraffic = [this, req = Bytes()](uint64_t ns, bool tx, const Bytes& d, double ms) mutable {
            if (tx) req = d;
            note(udsEntry((double)(int64_t)(ns - t0_) / 1e9, tx, d, ms, req));
        };
    }
    return uds_;
}
void Runtime::diagSend(uint32_t off) {
    auto* o = (DiagObj*)at(off, sizeof(DiagObj));
    if (!o->len) fail("The diagnostic request is empty");
    auto& d = diag[off];
    d = DiagState{};
    d.busy = true;
    d.seq = ++dseq_;
    {
        std::lock_guard l(dm_);
        dq_.push_back({off, Bytes(o->data, o->data + o->len), d.seq});
    }
    if (!dth_.joinable()) dth_ = std::thread([this] { diagWorker(); });
    dcv_.notify_all();
}
void Runtime::diagWorker() {
    for (;;) {
        DiagJob j;
        {
            std::unique_lock l(dm_);
            dcv_.wait(l, [&] { return dcancel_ || !dq_.empty(); });
            if (dcancel_) return;
            j = std::move(dq_.front());
            dq_.pop_front();
        }
        Ev e{Ev::DiagDone};
        e.addr = j.addr;
        e.seq = j.seq;
        auto& u = uds(e.r.error);
        if (u) {
            e.r = u->request(j.req, [&] { Ev s{Ev::DiagSent}; s.addr = j.addr; s.seq = j.seq; post(s); });
        }
        if (e.r.kind == UdsResponse::Timeout || e.r.kind == UdsResponse::Error) note(TestStep::Warning, "", e.r.describe());
        post(std::move(e));
    }
}

// Ends the diagnostic connection of the script; the next request opens a new one.
void Runtime::closeDiag() {
    { std::lock_guard l(dm_); dcancel_ = true; dq_.clear(); }
    dcv_.notify_all();
    if (dth_.joinable()) dth_.join();
    { std::lock_guard l(um_); uds_.reset(); }
    dcancel_ = false;
    if (stopping) throw StopRun{};  // stop() may have set dcancel_ in between
}
int Runtime::flash(const std::string& file, const std::string& faultText) {
    if (handler_) fail("flashRun cannot be used inside event handlers");
    std::string e, path = file;
    bool abs = path.size() > 1 && (path[1] == ':' || path[0] == '\\' || path[0] == '/');
    size_t s = prog.path.find_last_of("\\/");
    if (!abs && s != std::string::npos) path = prog.path.substr(0, s + 1) + path;
    FlashFault fault;
    FlashPlan plan;
    if (!fault.parse(faultText, e)) fail("flashRun: " + e);
    if (!plan.load(path, cfg.timing, e, fault.kind == FlashFault::Crc ? fault.nth : 0)) fail("flashRun: " + e);
    closeDiag();  // the sequence has its own connection; an ECU usually accepts only one tester

    std::string what = path.substr(path.find_last_of("\\/") + 1) + (faultText.empty() ? "" : ", injected error: " + faultText);
    note(TestStep::Info, "Flash sequence", what);
    write("  Flash " + what);
    FlashRunner r(plan, port, cfg);
    r.fault = fault;
    r.onLog = [this](const std::string& t) { if (t[0] == '[' || t.find("Injected error") != std::string::npos) write("    " + t); };
    const double start = nowMs() / 1000;
    size_t from;
    { std::lock_guard l(rm_); from = (curTest_ >= 0 ? rep_.tests[curTest_].steps : rep_.other).size(); }
    std::exception_ptr ex;
    bool ok = false;
    std::thread th([&] { ok = r.run(); post(Ev{Ev::FlashDone}); });
    // Timers and message handlers of the script keep running meanwhile.
    try { Wait w{Wait::Flash}; pump(Clock::now() + std::chrono::hours(24 * 365), &w); }
    catch (...) { ex = std::current_exception(); r.stop(); }
    th.join();
    auto d = r.report();
    for (auto& i : d.items) {
        if (i.verdict == ReportItem::NotRun) continue;
        note({start + i.start, TestStep::Info, "Flash step", i.title});
        for (auto& l : i.log) {
            l.t += start;
            // A failed step of the sequence may be what the test expects, so it is no verdict here.
            if (l.k == LogEntry::Pass) continue;
            if (l.k == LogEntry::Fail) l.k = LogEntry::Warning, l.id = "Flash step failed";
            note(l);
        }
    }
    {
        std::lock_guard l(rm_);
        auto& v = curTest_ >= 0 ? rep_.tests[curTest_].steps : rep_.other;
        std::stable_sort(v.begin() + std::min(from, v.size()), v.end(), [](auto& a, auto& b) { return a.t < b.t; });
    }
    if (ex) std::rethrow_exception(ex);
    flashSid = r.failedSid;
    int code = r.code;
    std::string res = ok ? strf("finished, %zu bytes in %.1f s", r.sent.load(), d.duration) : d.error.substr(0, d.error.find(". The sequence was aborted"));
    if (fault.kind && !r.faultDone) {
        // Without this a test could pass although the ECU never saw the error.
        code = -4;
        res = "the injected error was never reached: " + res;
    }
    note(code ? TestStep::Warning : TestStep::Info, "Flash sequence", res);
    write("  Flash " + res);
    return code;
}

int Runtime::openUdp(const std::string& ip, uint16_t p) {
    std::string e;
    int id = nextSock_;
    auto s = NetSocket::udp(ip, p, [this, id](const std::string& from, uint16_t fp, const Bytes& d) {
        Ev v{Ev::Udp};
        v.i = id;
        v.ip = from;
        v.port = fp;
        v.data = d;
        post(std::move(v));
    }, e);
    if (!s) { write(e); return 0; }
    udp[id] = std::move(s);
    return nextSock_++;
}

// ---- execution ----
void Runtime::runTest(int f) {
    const std::string& name = prog.func[f].name;
    bool sk = std::find(skip.begin(), skip.end(), name) != skip.end();
    if (curTest_ >= 0) fail("Test cases cannot be nested");
    {
        std::lock_guard l(rm_);
        TestResult t;
        t.name = t.title = name;
        t.start = nowMs() / 1000;
        if (sk) t.verdict = TestResult::Skipped;
        rep_.tests.push_back(t);
        if (!sk) curTest_ = (int)rep_.tests.size() - 1;
    }
    if (sk) { sp_ -= prog.func[f].nargs; return; }
    write("Test case " + name);
    size_t base = sp_ - prog.func[f].nargs;
    int cd = callDepth_, dp = depth_, hd = handler_;
    bool stopped = false;
    try { call(f); }
    catch (RuntimeError& e) {
        step(TestStep::Fail, "", "Runtime error at line " + std::to_string(prog.line[curPc_]) + ": " + e.text);
        callDepth_ = cd; depth_ = dp; handler_ = hd;
    }
    catch (StopRun&) {
        step(TestStep::Fail, "", "Stopped by user");
        stopped = true;
    }
    sp_ = base;
    std::string v;
    {
        std::lock_guard l(rm_);
        auto& t = rep_.tests[curTest_];
        t.duration = nowMs() / 1000 - t.start;
        if (t.verdict != TestResult::Failed) t.verdict = TestResult::Passed;
        lastVerdict = t.verdict == TestResult::Failed;
        v = strf("%s: %s (%.3f s)", name.c_str(), lastVerdict ? "FAILED" : "passed", t.duration);
        curTest_ = -1;
    }
    write(v);
    if (stopped) throw StopRun{};
}

void Runtime::run(int durationMs) {
    t0_ = nowNs();
    int mainT = prog.find("MainTest");
    std::vector<int> tests;
    for (size_t i = 0; i < prog.func.size(); i++) if (prog.func[i].isTest) tests.push_back((int)i);
    {
        std::lock_guard l(rm_);
        rep_.start = std::chrono::system_clock::now();
        rep_.script = prog.path;
        rep_.title = rep_.script.substr(rep_.script.find_last_of("\\/") + 1);
    }
    auto guard = [&](auto fn) {
        try { fn(); }
        catch (RuntimeError& e) {
            error_ = true;
            int ln = curPc_ < (int)prog.line.size() ? prog.line[curPc_] : 0;
            std::string s = strf("Runtime error at line %d: ", ln) + e.text;
            { std::lock_guard l(rm_); rep_.error = s; }
            write(s);
        }
        catch (StopRun&) { std::lock_guard l(rm_); rep_.error = "Stopped by user"; }
        sp_ = 0;
        callDepth_ = depth_ = handler_ = 0;
    };
    guard([&] {
        call(prog.init);
        fireAll(Handler::PreStart);
        sub_ = port.hub.subscribe([this](const CanFrame& f) { Ev e{Ev::Frame}; e.f = f; post(e); });
        fireAll(Handler::Start);
        if (mainT >= 0) {
            if (prog.func[mainT].nargs) fail("MainTest must not have parameters");
            call(mainT);
        } else if (!tests.empty()) {
            for (int t : tests) {
                if (prog.func[t].nargs) { write("Test case " + prog.func[t].name + " needs parameters and is only run from MainTest"); continue; }
                runTest(t);
            }
        } else pump(durationMs ? Clock::now() + std::chrono::milliseconds(durationMs) : Clock::now() + std::chrono::hours(24 * 365), nullptr);
    });
    stopping = false;
    guard([&] { fireAll(Handler::PreStop); fireAll(Handler::StopM); });
    if (sub_) { port.hub.unsubscribe(sub_); sub_ = 0; }
    udp.clear();
    stop();
    if (dth_.joinable()) dth_.join();
    uds_.reset();
    std::lock_guard l(rm_);
    rep_.duration = nowMs() / 1000;
}

// ---- reports ----
bool Report::ok() const {
    return error.empty() && !count(TestResult::Failed) && std::none_of(other.begin(), other.end(), [](auto& s) { return s.k == TestStep::Fail; });
}
std::string Report::html() const {
    ReportDoc d;
    d.title = title;
    d.kind = "CAPL test report";
    d.start = start;
    d.duration = duration;
    d.ok = ok();
    d.error = error;
    d.info = {{"Script", script}};
    d.files = files;
    d.info.insert(d.info.end(), info.begin(), info.end());
    for (auto& t : tests) {
        static const ReportItem::V v[] = {ReportItem::Running, ReportItem::Passed, ReportItem::Failed, ReportItem::Skipped};
        d.items.push_back({t.title, t.description, v[t.verdict], t.start, t.duration, t.steps});
    }
    if (!other.empty()) {
        bool bad = std::any_of(other.begin(), other.end(), [](auto& s) { return s.k == TestStep::Fail; });
        d.items.push_back({"Outside of test cases", "", bad ? ReportItem::Failed : ReportItem::Neutral, other[0].t, other.back().t - other[0].t, other});
    }
    return d.html();
}
std::string Report::junit() const {
    std::string s = strf("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"%s\" tests=\"%zu\" failures=\"%d\" skipped=\"%d\">\n", htmlEscape(title).c_str(), tests.size(), count(TestResult::Failed), count(TestResult::Skipped));
    for (auto& t : tests) {
        s += "  <testcase name=\"" + htmlEscape(t.name) + strf("\" time=\"%.3f\">", t.duration);
        if (t.verdict == TestResult::Skipped) s += "<skipped/>";
        if (t.verdict == TestResult::Failed) {
            s += "<failure message=\"failed\">";
            for (auto& p : t.steps) if (p.k == TestStep::Fail) s += htmlEscape((p.id.empty() ? "" : p.id + ": ") + p.text) + "\n";
            s += "</failure>";
        }
        s += "</testcase>\n";
    }
    return s + "</testsuite>\n";
}

}  // namespace bb::capl
