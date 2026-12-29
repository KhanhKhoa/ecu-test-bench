#include "../src/capl/runtime.h"
#include "../src/core/flash.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <sstream>
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
using namespace bb;

static int g_bad = 0, g_n = 0;
#define CHECK(x) do { g_n++; if (!(x)) { g_bad++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

struct NullPort : CanPort {
    std::vector<CanFrame> sent;
    bool send(const CanFrame& f, std::string&) override { sent.push_back(f); return true; }
};
static std::string tmp() { char b[MAX_PATH]; GetTempPathA(MAX_PATH, b); return std::string(b) + strf("kbench_%lu.can", GetCurrentProcessId()); }

// Compiles and runs a script; returns everything it wrote.
static std::string run(const std::string& src, const Dbc& dbc = {}, NullPort* port = nullptr, capl::Report* rep = nullptr) {
    writeFile(tmp(), src);
    capl::Program p;
    std::vector<capl::Diagnostic> m;
    capl::DiagDefs d;
    if (!capl::compile(tmp(), dbc, d, p, m)) return strf("line %d: ", m.empty() ? 0 : m[0].line) + (m.empty() ? "?" : m[0].text);
    NullPort np;
    std::string out;
    capl::Runtime rt(p, port ? *port : np, Config{});
    rt.onWrite = [&](const std::string& s) { out += s + "|"; };
    rt.run(1);
    if (rep) *rep = rt.report();
    return out;
}
static void expect(const char* name, const std::string& got, const std::string& want) {
    g_n++;
    if (got != want) { g_bad++; printf("FAILED %s\n  got:  %s\n  want: %s\n", name, got.c_str(), want.c_str()); }
}
static std::string body(const std::string& s) { return run("on start {" + s + "}"); }

static void language() {
    expect("precedence", body("write(\"%d %d %d\", 2+3*4, (2+3)*4, 1<<3|1);"), "14 20 9|");
    expect("int wraps to 16 bit", body("int i; i = 32767; i++; write(\"%d\", i);"), "-32768|");
    expect("byte wraps", body("byte b = 250; b += 10; write(\"%d\", b);"), "4|");
    expect("dword wraps", body("dword d; d = 0; d--; write(\"%u %X\", d, d);"), "4294967295 FFFFFFFF|");
    expect("unsigned compare", body("dword d; long l; d = 1; l = -1; write(\"%d\", l < d);"), "0|");
    expect("float", body("float f; f = 7; write(\"%.2f %g %d\", f / 2, 1.5e3, (int)3.99);"), "3.50 1500 3|");
    expect("int division", body("write(\"%d %d %d\", 7/2, -7/2, -7%3);"), "3 -3 -1|");
    expect("ternary", body("int a; a = 5; write(\"%d %.1f\", a > 3 ? 1 : 2, a < 3 ? 1 : 2.5);"), "1 2.5|");
    expect("ternary is not folded wrongly", body("int c; c = 1; write(\"%d\", (c ? 1 : 2) + 3);"), "4|");
    expect("short circuit", run("int n = 0; int f() { n++; return 1; } on start { }"), "line 1: Expected '(' before '='");
    expect("short circuit 2", run("variables { int n; } int f() { n++; return 1; } on start { int r; r = 0 && f(); r = 1 || f(); r = r && f(); write(\"%d %d\", n, r); }"), "1 1|");
    expect("loops", body("int i, s; s = 0; for (i = 0; i < 10; i++) { if (i == 3) continue; if (i == 6) break; s += i; } while (s > 5) s -= 5; do { s++; } while (s < 10); write(\"%d %d\", i, s);"), "6 10|");
    expect("switch", run("void f(int x) { switch (x) { case 1: write(\"one\"); case 2: write(\"two\"); break; default: write(\"def\"); break; } } on start { f(1); f(2); f(9); }"), "one|two|two|def|");
    expect("switch in loop with continue", body("int i; for (i = 0; i < 4; i++) { switch (i) { case 1: continue; case 2: break; } write(\"%d\", i); }"), "0|2|3|");
    expect("return from switch", run("int f(int x) { switch (x) { case 1: return 10; } return 20; } on start { write(\"%d %d\", f(1), f(2)); }"), "10 20|");
    expect("arrays", body("int a[2][3] = {{1,2,3},{4,5,6}}; int i, j, s; s = 0; for (i = 0; i < elcount(a); i++) for (j = 0; j < elcount(a[i]); j++) s += a[i][j]; write(\"%d\", s);"), "21|");
    expect("array bounds", body("int a[3]; int i; i = 3; a[i] = 1; write(\"no\");"), "Runtime error at line 1: Array index 3 is out of range (size 3)|");
    expect("array by reference", run("void f(byte d[], long & n) { d[1] = 7; n = elcount(d); } on start { byte b[4]; long n; f(b, n); write(\"%d %d\", b[1], n); }"), "7 4|");
    expect("struct", run("variables { struct P { int x; byte d[3]; }; struct P a = {5, {1,2,3}}; struct P b[2]; } on start { b[1] = a; b[1].x++; write(\"%d %d %d\", a.x, b[1].x, b[1].d[2]); }"), "5 6 3|");
    expect("enum and const", run("variables { enum E { A, B = 5, C }; const int N = C * 2; int a[N]; } on start { write(\"%d %d\", C, elcount(a)); }"), "6 12|");
    expect("locals are static", run("int f() { int n = 10; n++; return n; } on start { f(); write(\"%d\", f()); }"), "12|");
    expect("recursion", run("long f(long n) { return n < 2 ? 1 : n * f(n - 1); } on start { write(\"%d\", f(10)); }"), "3628800|");
    expect("endless recursion is caught", run("long f(long n) { return f(n + 1); } on start { f(0); }"), "Runtime error at line 1: Calls are nested too deeply|");
    expect("division by zero", body("int z; z = 0; write(\"%d\", 1 / z);"), "Runtime error at line 1: Division by zero|");
    expect("strings", body("char s[10] = \"abc\"; char t[20]; strncat(s, \"defghijkl\", elcount(s)); snprintf(t, elcount(t), \"%s-%03d\", s, 7); write(\"%s %d %d\", t, strlen(s), strstr(s, \"cd\"));"), "abcdefghi-007 9 2|");
    expect("hex formats", body("write(\"%02X %x %5d|%-5d| %c%%\", 10, -1, 42, 42, 'z');"), "0A ffffffff    42|42   | z%|");
    expect("missing format argument", body("write(\"%d\");"), "Runtime error at line 1: Too few arguments for the format string \"%d\"|");
    expect("64 bit", body("qword q; int64 i; q = 0xFFFFFFFFFFFFFFFF; i = -1; write(\"%I64u %lld %d\", q, i, q > 5);"), "18446744073709551615 -1 1|");
    expect("postfix/prefix", body("int i; int a[3] = {1,2,3}; i = 0; write(\"%d %d %d\", a[i++], a[i], ++a[i]);"), "1 2 3|");
    expect("unsized array", body("byte a[] = {1, 2, 3}; char s[] = \"hi\"; write(\"%d %d\", elcount(a), elcount(s));"), "3 3|");
    expect("undefined name", body("\n x = 1;"), "line 2: Unknown name 'x'");
    expect("wrong argument", body("strlen(5);"), "line 1: Argument 1 of strlen must be a char/byte array");
    expect("const write", run("variables { const int K = 1; } on start { K = 2; }"), "line 1: The left side cannot be assigned");
    expect("sysvar", run("on sysvar NS::V { write(\"v=%g\", @this); } on start { @NS::V = 4; @NS::V = 4; @NS::V += 1; }"), "v=4|v=5|");
    expect("timers", run("variables { msTimer t; msTimer c; int n; } on start { n = 0; setTimer(t, 30); setTimerCyclic(c, 10); testWaitForTimeout(1); } on timer t { cancelTimer(c); write(\"%d\", n >= 2 && n <= 3); } on timer c { n++; } testcase T() { testWaitForTimeout(60); }").substr(0, 13), "Runtime error");
    expect("timers 2", run("variables { msTimer t; msTimer c; int n; } on timer t { cancelTimer(c); write(\"%d\", n >= 2 && n <= 3); } on timer c { n++; } void MainTest() { n = 0; setTimer(t, 35); setTimerCyclic(c, 10); testWaitForTimeout(80); }"), "1|");
}

static void messages(const std::string& ex) {
    Dbc dbc;
    std::string err;
    CHECK(dbc.load(ex + "/database/demo.dbc", err));
    auto* m = dbc.find("EchoRequest");
    CHECK(m && m->id == 0x200 && m->sig.size() == 2);
    uint8_t d[8] = {};
    m->find("SetPoint")->setPhys(d, 8, -12.5);
    CHECK(d[1] == 0xFF && d[2] == 0x83);  // -125, Motorola
    CHECK(m->find("SetPoint")->phys(d, 8) == -12.5);
    m->find("SetPoint")->setPhys(d, 8, 1e9);
    CHECK(m->find("SetPoint")->raw(d, 8) == 32767);
    NullPort np;
    expect("message access", run("variables { message EngineData e; message 0x123 a = { dlc = 3, byte(0) = 1 }; message 0x18FF0001x x; message * any; }"
        "on start { e.EngineSpeed = 4000; write(\"%d %.1f %d\", e.EngineSpeed, e.EngineSpeed.phys, e.word(0)); a.byte(2) = 0xAB; output(a); output(x); any = a; any.id = 0x124; any.can = 2; output(any); write(\"%X\", any.byte(2)); }", dbc, &np), "4000 1000.0 4000|AB|");
    CHECK(np.sent.size() == 3);
    if (np.sent.size() == 3) {
        CHECK(np.sent[0].id == 0x123 && np.sent[0].len == 3 && np.sent[0].data[0] == 1 && np.sent[0].data[2] == 0xAB && np.sent[0].ch == 1);
        CHECK(np.sent[1].ext && np.sent[1].id == 0x18FF0001);
        CHECK(np.sent[2].id == 0x124 && np.sent[2].ch == 2);
    }
    expect("message offset", run("on start { message 1 m; int i; i = 5; m.dword(i) = 1; i = 61; m.dword(i) = 1; }"), "Runtime error at line 1: Message byte offset 61 is out of range|");
    capl::Report rep;
    run("testcase A() { testStepPass(\"1\", \"ok\"); } testcase B() { testStepFail(\"1\", \"<bad>\"); } testcase C() { int z; z = 0; z = 1 / z; } testcase D() { }", dbc, nullptr, &rep);
    CHECK(rep.tests.size() == 4 && rep.count(capl::TestResult::Failed) == 2 && rep.count(capl::TestResult::Passed) == 2);
    CHECK(rep.junit().find("&lt;bad&gt;") != std::string::npos);
}

static void diagnostics(bool fd) {
    Engine e;
    std::string err;
    ChannelCfg c;
    c.fd = fd;
    CHECK(e.start({c}, err));
    IsoTpCfg tc;
    tc.fd = fd;
    UdsClient u(makeIsoTpTransport(e, tc));
    auto r = u.request({0x22, 0xF1, 0x90});
    CHECK(r.kind == UdsResponse::Positive && r.data.size() == 20);
    CHECK(u.request({0x3E, 0x80}).kind == UdsResponse::Suppressed);
    r = u.request({0x22, 0x99, 0x99});
    CHECK(r.kind == UdsResponse::Negative && r.nrc == 0x31);
    r = u.request({0x31, 1, 2, 3});
    CHECK(r.kind == UdsResponse::Positive && r.pending == 1);
    CHECK(u.request({0x10, 3}).kind == UdsResponse::Positive);
    r = u.request({0x27, 1});
    CHECK(r.data.size() == 6);
    if (r.data.size() == 6) CHECK(u.request({0x27, 2, (uint8_t)~r.data[2], (uint8_t)~r.data[3], (uint8_t)~r.data[4], (uint8_t)~r.data[5]}).kind == UdsResponse::Positive);
    for (size_t n : {1, 4, 5, 60, 61, 500, 4092, 4093, 9000}) {  // around the single/first-frame and 12/32-bit length limits
        Bytes w{0x2E, 0x01, 0x00};
        for (size_t i = 0; i < n; i++) w.push_back((uint8_t)(i * 7));
        CHECK(u.request(w).kind == UdsResponse::Positive);
        r = u.request({0x22, 0x01, 0x00});
        CHECK(r.data.size() == n + 3 && std::equal(w.begin() + 3, w.end(), r.data.begin() + 3));
    }
    IsoTpCfg none = tc;
    none.txId = 0x700;
    none.rxId = 0x708;
    UdsClient dead(makeIsoTpTransport(e, none), {50, 100});
    CHECK(dead.request({0x22, 0xF1, 0x90}).kind == UdsResponse::Timeout);
}

static void doip() {
    DoipSimServer s(13499);
    CHECK(s.ok());
    DoipCfg c;
    c.port = 13499;
    std::string err;
    auto t = makeDoipTransport(c, err);
    CHECK(t);
    if (t) {
        UdsClient u(std::move(t));
        auto r = u.request({0x22, 0xF1, 0x90});
        CHECK(r.kind == UdsResponse::Positive && r.data.size() == 20);
        CHECK(u.request({0x31, 1, 2, 3}).pending == 1);
    }
    c.target = 0x99;
    t = makeDoipTransport(c, err);
    if (t) { UdsClient u(std::move(t)); auto r = u.request({0x3E, 0}); CHECK(r.kind == UdsResponse::Error && r.error.find("rejected") != std::string::npos); }
    c.port = 13498;
    CHECK(!makeDoipTransport(c, err));
    expect("udp from CAPL", run("variables { dword a, b; byte rx[16]; byte tx[3] = {1,2,3}; }"
        "void OnUdpReceiveFrom(dword s, long res, dword addr, dword port, byte buf[], dword n) { write(\"%d %d %d\", n, buf[2], addr == ipGetAddressAsNumber(\"127.0.0.1\")); }"
        "void MainTest() { a = udpOpen(0, 45871); b = udpOpen(0, 45872); udpReceiveFrom(a, rx, 16); udpSendTo(b, ipGetAddressAsNumber(\"127.0.0.1\"), 45871, tx, 3); testWaitForTimeout(1000); }"), "3 3 1|");
}

// ECU whose answers are chosen by the test; records every service it receives.
struct FakeEcu : CanPort {
    struct Side : CanPort {
        FakeEcu& o;
        explicit Side(FakeEcu& e) : o(e) {}
        bool send(const CanFrame& f, std::string&) override { CanFrame r = f; r.tx = false; o.hub.publish(r); return true; }
    } side{*this};
    std::function<std::vector<Bytes>(const Bytes&)> on;
    std::mutex m;
    std::vector<Bytes> got;
    std::atomic<bool> stop{false}, dead{false};  // dead: frames never reach the bus
    std::unique_ptr<IsoTp> tp;
    std::thread th;
    explicit FakeEcu(std::function<std::vector<Bytes>(const Bytes&)> f) : on(std::move(f)) {
        IsoTpCfg c;
        std::swap(c.txId, c.rxId);
        c.confirmTx = false;
        tp = std::make_unique<IsoTp>(side, c);
        tp->cancel = &stop;
        th = std::thread([this] {
            Bytes q;
            std::string e;
            while (!stop) {
                if (!tp->recv(q, Clock::now() + std::chrono::milliseconds(50), e)) continue;
                { std::lock_guard l(m); got.push_back(q); }
                for (auto& r : on(q)) tp->send(r, e);
            }
        });
    }
    ~FakeEcu() { stop = true; th.join(); }
    bool send(const CanFrame& f, std::string&) override {
        if (dead) return true;
        CanFrame x = f;
        x.tx = true;
        hub.publish(x);
        x.tx = false;
        side.hub.publish(x);
        return true;
    }
    std::string sids() { std::lock_guard l(m); std::string s; for (auto& q : got) s += strf("%02X ", q[0]); return s; }
};
static std::vector<Bytes> goodEcu(const Bytes& q) {
    if (q[0] == 0x34) return {{0x74, 0x10, 0x22}};  // 32 data bytes per block
    Bytes r{(uint8_t)(q[0] + 0x40)};
    if (q.size() > 1 && q[0] != 0x37) r.push_back(q[1]);
    return {r};
}

static std::string hexRec(uint8_t type, uint16_t a, const Bytes& d) {
    Bytes b{(uint8_t)d.size(), (uint8_t)(a >> 8), (uint8_t)a, type};
    b.insert(b.end(), d.begin(), d.end());
    uint8_t s = 0;
    for (uint8_t x : b) s += x;
    b.push_back((uint8_t)-s);
    return ":" + hex(b, "") + "\n";
}

static void flashFiles() {
    const uint8_t* c9 = (const uint8_t*)"123456789";
    CHECK(crc32(c9, 9) == 0xCBF43926 && crc16(c9, 9) == 0x29B1);
    std::string err, eof = ":00000001FF\n";
    // --- firmware files
    Firmware f;
    CHECK(f.parseHex(":10010000214601360121470136007EFE09D2190140\n:100110002146017E17C20001FF5F16002148011928\n" + eof, err));  // published example
    CHECK(f.seg.size() == 1 && f.seg[0].addr == 0x100 && f.size() == 32 && f.seg[0].data[0] == 0x21);
    CHECK(!f.parseHex(":10010000214601360121470136007EFE09D2190141\n" + eof, err) && err.find("line 1: checksum") == 0);
    CHECK(!f.parseHex(hexRec(0, 0, {1, 2}), err) && err.find("incomplete") != std::string::npos);
    CHECK(!f.parseHex(hexRec(0, 0, {1, 2}) + hexRec(0, 1, {3}) + eof, err) && err.find("twice") != std::string::npos);
    CHECK(!f.parseHex("garbage\n" + eof, err) && !f.parseHex(eof, err));
    CHECK(f.parseHex(hexRec(4, 0, {0x08, 0x01}) + hexRec(0, 0x10, {5}) + hexRec(4, 0, {0x08, 0x00}) + hexRec(0, 0, {1}) + hexRec(2, 0, {0x10, 0x00}) + hexRec(0, 4, {9}) + eof, err));
    CHECK(f.seg.size() == 3 && f.seg[0].addr == 0x10004 && f.seg[1].addr == 0x08000000 && f.seg[2].addr == 0x08010010);
    CHECK(f.parseSrec("S00F000068656C6C6F202020202000003C\nS11F00007C0802A6900100049421FFF07C6C1B787C8C23783C6000003863000026\nS5030001FB\nS9030000FC\n", err));  // published example
    CHECK(f.seg.size() == 1 && f.size() == 28 && f.seg[0].data[1] == 0x08);
    CHECK(!f.parseSrec("S11F00007C0802A6900100049421FFF07C6C1B787C8C23783C6000003863000027\nS9030000FC\n", err) && err.find("checksum") != std::string::npos);
    CHECK(!f.parseSrec("S5030001FB\nS9030000FC\n", err) && err.find("count") != std::string::npos);
    CHECK(!f.parseSrec("S11F00007C0802A6900100049421FFF07C6C1B787C8C23783C6000003863000026\n", err) && err.find("incomplete") != std::string::npos);
    f.seg = {{0x103, {1, 2}}, {0x108, {3}}, {0x200, {4}}};
    CHECK(f.normalize(8, 4, 0xEE, err) && f.seg.size() == 2 && f.seg[0].addr == 0x100 && f.seg[1].addr == 0x200);
    CHECK(f.seg[0].data == Bytes({0xEE, 0xEE, 0xEE, 1, 2, 0xEE, 0xEE, 0xEE, 3, 0xEE, 0xEE, 0xEE}) && f.seg[1].data.size() == 4);
    f.seg = {{0x101, {1}}, {0x103, {2}}};  // both end up in the same aligned unit
    CHECK(f.normalize(0, 4, 0xFF, err) && f.seg.size() == 1 && f.seg[0].data == Bytes({0xFF, 1, 0xFF, 2}));

    // --- sequence files
    std::string base = tmp(), seq = base + ".flash", bin = base + ".bin", name = bin.substr(bin.find_last_of('\\') + 1);
    std::string image;
    for (int i = 0; i < 100; i++) image += (char)(i * 3);
    writeFile(bin, image);
    std::string decl = "file app " + name + " address=0x1000\n";
    FlashPlan p;
    auto load = [&](const std::string& s) { writeFile(seq, s); err.clear(); return p.load(seq, {}, err) ? "" : err.substr(std::min(err.size(), err.find('('))); };
    expect("placeholders", load(decl + "timeout p2=77 ncr=5\nsend 31 01 FF 00 {addr:app.3} {size:app} {end:app.2} p2ext=9\neach app\ndownload addr=2 size=3 exit={crc16}\nend\n"), "");
    CHECK(p.steps.size() == 2 && p.bytes == 100 && p.nCr == 5);
    if (p.steps.size() == 2) {
        CHECK(p.steps[0].req == Bytes({0x31, 1, 0xFF, 0, 0, 0x10, 0, 0, 0, 0, 100, 0x10, 0x63}) && p.steps[0].tm.p2 == 77 && p.steps[0].tm.p2ext == 9);
        CHECK(p.steps[1].exitData.size() == 2 && p.steps[1].tm.p2 == 77 && p.steps[1].tm.p2ext == 5000);
    }
    expect("bad hex", load("send 10 0G\n"), "(1): invalid hex bytes: 10 0G");
    expect("unknown option", load("\nsend 10 02 timout=5\n"), "(2): unknown option 'timout' for send");
    expect("unknown command", load("sned 10 02\n"), "(1): unknown command 'sned'");
    expect("missing end", load(decl + "each app\ndownload\n"), "(2): 'end' is missing");
    expect("unknown file", load("download foo\n"), "(1): unknown file 'foo', declare it first: file foo <path>");
    expect("transfer data by hand", load("send 36 01 00\n"), "(1): use the download command for TransferData");
    expect("impossible expectation", load("send 10 02 -> 51\n"), "(1): a positive response to 10 starts with 50");
    expect("area outside each", load(decl + "send 22 {crc32}\n"), "(2): {crc32} is only possible inside each ... end; use {crc32:<file>} here");
    CHECK(load("file app nothere.hex\n").find("(1): Cannot open") == 0);
    CHECK(load("file app " + name + "\n").find("needs address=") != std::string::npos);
    load("# nothing\n");
    CHECK(err.find("empty") != std::string::npos);

    remove(seq.c_str());
    remove(bin.c_str());
}

static void flashAbort() {
    std::string err, base = tmp(), seq = base + ".flash", bin = base + ".bin", name = bin.substr(bin.find_last_of('\\') + 1), image;
    for (int i = 0; i < 100; i++) image += (char)(i * 3);
    writeFile(bin, image);
    std::string decl = "file app " + name + " address=0x1000\n";
    FlashPlan p;
    auto load = [&](const std::string& s) { writeFile(seq, s); return p.load(seq, {}, err) ? "" : err; };
    // --- order and abort: nothing may be sent after a step that was not positive
    std::string log;
    auto go = [&](FakeEcu& e, const std::string& s) {
        std::string l = load(s);
        if (!l.empty()) return printf("%s\n", l.c_str()), false;
        log.clear();
        FlashRunner r(p, e, Config{});
        r.onLog = [&](const std::string& x) { log += x + "\n"; };
        return r.run();
    };
    const std::string steps = decl + "timeout p2=600 p2ext=600\nsend 10 02\ndownload app\nsend 31 01 02 02\nsend 11 01\n";
    {
        FakeEcu e(goodEcu);
        CHECK(go(e, steps));
        expect("services in order", e.sids(), "10 34 36 36 36 36 37 31 11 ");
        Bytes d;
        std::lock_guard l(e.m);
        CHECK(e.got[1] == Bytes({0x34, 0, 0x44, 0, 0, 0x10, 0, 0, 0, 0, 100}));
        for (int i = 2; i < 6; i++) { CHECK(e.got[i][1] == i - 1); d.insert(d.end(), e.got[i].begin() + 2, e.got[i].end()); }
        CHECK(std::string(d.begin(), d.end()) == image);
    }
    struct Case { const char* name; uint8_t sid; std::vector<Bytes> resp; const char* sent; };
    for (auto& c : std::vector<Case>{
             {"negative session", 0x10, {{0x7F, 0x10, 0x22}}, "10 "},
             {"no response", 0x10, {}, "10 "},
             {"wrong session echoed", 0x10, {{0x50, 0x03}}, "10 "},
             {"download refused", 0x34, {{0x7F, 0x34, 0x70}}, "10 34 "},
             {"no block length", 0x34, {{0x74}}, "10 34 "},
             {"zero block length", 0x34, {{0x74, 0x10, 0x00}}, "10 34 "},
             {"block refused", 0x36, {{0x7F, 0x36, 0x72}}, "10 34 36 "},
             {"block without response", 0x36, {}, "10 34 36 "},
             {"block with a wrong counter", 0x36, {{0x76, 0x09}}, "10 34 36 "},
             {"pending without an end", 0x36, {{0x7F, 0x36, 0x78}}, "10 34 36 "},
             {"exit refused", 0x37, {{0x7F, 0x37, 0x24}}, "10 34 36 36 36 36 37 "}}) {
        FakeEcu e([&](const Bytes& q) { return q[0] == c.sid ? c.resp : goodEcu(q); });
        CHECK(!go(e, steps));
        expect(c.name, e.sids(), c.sent);
        CHECK(log.find("FAIL Step") != std::string::npos && log.find("PASS") == std::string::npos);
    }
    {   // positive response with a negative result
        FakeEcu e([](const Bytes& q) { return q[0] == 0x31 ? std::vector<Bytes>{{0x71, 1, 2, 2, 1}} : goodEcu(q); });
        CHECK(!go(e, "send 31 01 02 02 -> 71 01 02 02 00\nsend 11 01\n"));
        expect("routine result", e.sids(), "31 ");
        CHECK(go(e, "send 31 01 02 02 -> 71 01 02 02 ??\n"));
    }
    {   // response pending keeps the request alive until the total limit
        FakeEcu e([](const Bytes& q) {
            std::vector<Bytes> r;
            return q[0] == 0x31 ? std::vector<Bytes>(3, {0x7F, 0x31, 0x78}) : goodEcu(q);
        });
        auto t0 = Clock::now();
        CHECK(!go(e, "send 31 01 FF 00 p2=100 p2ext=5000 total=300\nsend 11 01\n"));
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
        CHECK(ms >= 290 && ms < 1500);
        expect("total timeout", e.sids(), "31 ");
    }
    {   // retry repeats the block with the same counter; other NRCs are never retried
        int n = 0;
        FakeEcu e([&](const Bytes& q) { return q[0] == 0x36 && q[1] == 2 && n++ == 0 ? std::vector<Bytes>{} : goodEcu(q); });
        CHECK(go(e, decl + "timeout p2=600\ndownload app retry=1\n"));
        expect("retry", e.sids(), "34 36 36 36 36 36 37 ");
        CHECK(e.got[2] == e.got[3]);
        FakeEcu b([](const Bytes&) { return std::vector<Bytes>{{0x7F, 0x10, 0x22}}; });
        CHECK(!go(b, "send 10 02 retry=3\n"));
        expect("no retry", b.sids(), "10 ");
        CHECK(go(b, "send 10 02 allow=22\n"));
    }
    {   // frames without a transmit receipt
        FakeEcu e(goodEcu);
        e.dead = true;
        CHECK(!go(e, "send 10 02\n") && log.find("not acknowledged") != std::string::npos);
    }
    {   // stop
        FakeEcu e([](const Bytes&) { return std::vector<Bytes>{}; });
        load("send 10 02 p2=60000\nsend 11 01\n");
        FlashRunner r(p, e, Config{});
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); r.stop(); });
        auto t0 = Clock::now();
        CHECK(!r.run() && Clock::now() - t0 < std::chrono::seconds(2));
        t.join();
        expect("stopped", e.sids(), "10 ");
    }

    remove(seq.c_str());
    remove(bin.c_str());
}

// Flash sequences with injected errors, started from CAPL.
static void flashFaults(const std::string& ex) {
    std::string err, dir = tmp(), seq = dir + ".flash", bin = dir + ".bin", can = dir + "_f.can";
    auto base = [](const std::string& p) { return p.substr(p.find_last_of('\\') + 1); };
    writeFile(bin, std::string(100, 'x'));
    writeFile(seq, "file app " + base(bin) + " address=0x1000\ntimeout p2=600 p2ext=600\nsend 10 02\nsecurity 01 key=not\ndownload app\nsend 31 01 02 02 {crc32:app}\nsend 11 01\n");
    FlashFault f;
    CHECK(f.parse("", err) && f.kind == FlashFault::None);
    CHECK(f.parse("Counter block=3 download=2", err) && f.kind == FlashFault::Counter && f.block == 3 && f.download == 2);
    CHECK(f.parse("omit 31 01 FF 00", err) && f.req == Bytes({0x31, 1, 0xFF, 0}));
    for (const char* s : {"foo", "counter blok=3", "counter block=0", "counter block", "crc block=1", "key nth=1", "omit", "omit 3G"}) { g_n++; if (f.parse(s, err)) g_bad++, printf("FAILED accepted: %s\n", s); }

    std::string html;
    const Dbc dbc;  // the program refers to it
    auto script = [&](CanPort& port, const std::string& body, const Config& c = {}, int stopMs = 0) {
        writeFile(can, body);
        capl::Program p;
        std::vector<capl::Diagnostic> m;
        if (!capl::compile(can, dbc, capl::DiagDefs{}, p, m)) return m.empty() ? std::string("?") : m[0].text;
        capl::Runtime rt(p, port, c);
        std::string out;
        rt.onWrite = [&](const std::string& s) { if (s.compare(0, 2, "  ")) out += s + "|"; };
        std::thread t([&] { if (stopMs) std::this_thread::sleep_for(std::chrono::milliseconds(stopMs)), rt.stop(); });
        rt.run(1);
        t.join();
        html = rt.report().html();
        return out;
    };
    auto run1 = [&](const std::string& fault, std::function<std::vector<Bytes>(const Bytes&)> ecu, std::string* sids = nullptr) {
        FakeEcu e(std::move(ecu));
        auto o = script(e, "void MainTest() { int r; r = flashRun(\"" + base(seq) + "\", \"" + fault + "\"); write(\"%d %02X\", r, flashFailedService()); }");
        if (sids) *sids = e.sids();
        return o;
    };
    auto ecu = [](const Bytes& q) { return q[0] == 0x27 && q[1] == 1 ? std::vector<Bytes>{{0x67, 1, 0x11, 0x22}} : goodEcu(q); };
    std::string s;
    expect("no fault", run1("", ecu, &s), "0 00|");
    expect("no fault, sent", s, "10 27 27 34 36 36 36 36 37 31 11 ");
    // an ECU that accepts everything: the result must never look like a rejection
    expect("counter accepted", run1("counter block=2", ecu), "0 00|");
    expect("block skipped", run1("skip block=2", ecu, &s), "0 00|");
    expect("block skipped, sent", s, "10 27 27 34 36 36 36 37 31 11 ");
    expect("omit 37", run1("omit 37", ecu, &s), "0 00|");
    expect("omit 37, sent", s, "10 27 27 34 36 36 36 36 31 11 ");
    expect("omit 36", run1("omit 36", ecu, &s), "0 00|");
    expect("omit 36, sent", s, "10 27 27 34 37 31 11 ");
    expect("omit 27", run1("omit 27", ecu, &s), "0 00|");
    expect("omit 27, sent", s, "10 34 36 36 36 36 37 31 11 ");
    expect("stop", run1("stop block=2", ecu, &s), "-3 36|");
    expect("stop, sent", s, "10 27 27 34 36 36 ");
    // an error that is never sent is no result
    expect("block not reached", run1("counter block=9", ecu), "-4 00|");
    expect("download not reached", run1("stop download=2", ecu), "-4 00|");
    expect("omit nothing", run1("omit 2E", ecu), "-4 00|");
    expect("failed before", run1("counter block=2", [&](const Bytes& q) { return q[0] == 0x34 ? std::vector<Bytes>{{0x7F, 0x34, 0x73}} : ecu(q); }), "-4 34|");
    // what is sent and what comes back
    Bytes key, crc, blk;
    auto spy = [&](const Bytes& q) {
        if (q[0] == 0x27 && q[1] == 2) key = q;
        if (q[0] == 0x31) crc = q;
        if (q[0] == 0x36 && q[1] == 3) blk = q;
        return ecu(q);
    };
    run1("key", spy);
    CHECK(key == Bytes({0x27, 2, 0xEE, 0x22}));
    run1("crc", spy);
    uint32_t v = ~crc32((const uint8_t*)std::string(100, 'x').data(), 100);
    CHECK(crc == Bytes({0x31, 1, 2, 2, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}));
    run1("data block=3", spy);
    CHECK(blk.size() == 34 && blk[2] == (uint8_t)~'x' && blk[3] == 'x');
    expect("rejected", run1("counter block=2", [&](const Bytes& q) { return q[0] == 0x36 && q[1] == 3 ? std::vector<Bytes>{{0x7F, 0x36, 0x73}} : ecu(q); }), "115 36|");
    expect("no response", run1("omit 27", [&](const Bytes& q) { return q[0] == 0x34 ? std::vector<Bytes>{} : ecu(q); }), "-1 34|");
    CHECK(html.find("Injected error") != std::string::npos && html.find("RequestDownload") != std::string::npos);
    // the helpers must fail a test when the ECU accepts the error
    std::string helpers;
    CHECK(readFile(ex + "/testcases/helpers.cin", helpers));
    {
        FakeEcu e(ecu);
        std::string call = "expectFlash(\"" + base(seq) + "\", \"";
        auto o = script(e, helpers + "variables { byte w[4] = {0x2E, 1, 2, 3}; } testcase A() { " + call + "counter block=2\", 0x36, 0x73); } testcase B() { expectNrc(w, 4, 0x33, \"x\"); } testcase C() { " + call + "stop block=2\", 0x36, -3); " + call + "\", 0, 0); expectNrc(w, 4, 0x33, \"x\"); }");
        for (const char* n : {"A: FAILED", "B: FAILED", "C: FAILED"}) CHECK(o.find(n) != std::string::npos);
    }
    {   // timers keep running, a slow ECU does not block the script; user stop ends it soon
        auto slow = [&](const Bytes& q) { if (q[0] == 0x31) std::this_thread::sleep_for(std::chrono::milliseconds(300)); return ecu(q); };
        const std::string v = "variables { msTimer t; int n; } on timer t { n++; setTimer(t, 20); } ";
        FakeEcu e(slow);
        expect("timers", script(e, v + "testcase A() { setTimer(t, 20); flashRun(\"" + base(seq) + "\"); if (n < 3) testStepFail(\"n\", \"%d\", n); }").substr(0, 21), "Test case A|A: passed");
        FakeEcu d([](const Bytes&) { return std::vector<Bytes>{}; });
        writeFile(seq, "send 10 02 p2=60000\n");
        auto t0 = Clock::now();
        auto o = script(d, "testcase A() { flashRun(\"" + base(seq) + "\"); } testcase B() { write(\"not reached\"); }", {}, 300);
        CHECK(Clock::now() - t0 < std::chrono::seconds(5) && o.find("A: FAILED") != std::string::npos && o.find("reached") == std::string::npos);
        CHECK(html.find("Stopped by user") != std::string::npos);
        expect("missing file", script(d, "void MainTest() { flashRun(\"nothere.flash\"); }").substr(0, 53), "Runtime error at line 1: flashRun: Cannot open " + can.substr(0, 6));
        CHECK(script(d, "void MainTest() { flashRun(\"" + base(seq) + "\", \"foo\"); }").find("unknown error 'foo'") != std::string::npos);
    }
    {   // DoIP, with diagnostics of the script before and after
        DoipSimServer srv(13496);
        CHECK(srv.ok());
        Config c;
        c.doip = true;
        c.ip.port = 13496;
        NullPort np;
        std::string q = ex + "/flash/demo.flash";
        std::replace(q.begin(), q.end(), '\\', '/');
        auto o = script(np, helpers + "variables { byte r[3] = {0x22, 0xF1, 0x90}; byte a[64]; } "
            "testcase A() { if (udsRaw(r, 3, a) != 20) testStepFail(\"1\", \"\"); expectFlash(\"" + q + "\", \"counter block=2 download=2\", 0x36, 0x73); expectFlash(\"" + q + "\", \"\", 0, 0); if (udsRaw(r, 3, a) != 20) testStepFail(\"2\", \"\"); }", c);
        g_n++;
        if (o.find("A: passed") == std::string::npos) g_bad++, printf("FAILED DoIP: %s\n", o.c_str());
    }
    for (auto& p : {seq, bin, can}) remove(p.c_str());
}

// The reports must show what was sent and received, and when.
static void reports() {
    using K = LogEntry;
    std::string err, base = tmp(), seq = base + ".flash", bin = base + ".bin", name = bin.substr(bin.find_last_of('\\') + 1);
    writeFile(bin, std::string(100, 'x'));
    FlashPlan p;
    auto load = [&](const std::string& s) { writeFile(seq, s); CHECK(p.load(seq, {}, err)); };
    auto kinds = [](const std::vector<K>& l) { std::string s; for (auto& e : l) s += "IPFWTRpn"[e.k]; return s; };
    {   // erase: pending after 60 ms, final response after another 80 ms
        FakeEcu e(goodEcu);
        e.on = [&](const Bytes& q) -> std::vector<Bytes> {
            if (q[0] != 0x31) return goodEcu(q);
            std::string x;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            e.tp->send({0x7F, 0x31, 0x78}, x);
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            return {{0x71, 1, 0xFF, 0}};
        };
        load("file app " + name + " address=0x1000\nstep Er<b>ase\nsend 31 01 FF 00\ndownload app\nsend 11 01\n");
        FlashRunner r(p, e, Config{});
        CHECK(r.run());
        auto d = r.report();
        CHECK(d.ok && d.items.size() == 3 && d.duration >= 0.14);
        auto& l = d.items[0].log;
        expect("erase log", kinds(l), "TpRP");
        if (l.size() == 4) {
            CHECK(l[1].ms >= 55 && l[1].ms < 600 && l[2].ms >= l[1].ms + 75 && l[2].ms < 1200);
            CHECK(std::abs((l[2].t - l[0].t) * 1000 - l[2].ms) < 5 && l[2].text == "71 01 FF 00" && l[0].id == "RoutineControl");
        }
        expect("download log", kinds(d.items[1].log), "TRTRTRTRTRITRP");
        CHECK(d.items[2].start >= d.items[1].start && d.items[1].start >= 0.14);
        auto h = d.html();
        CHECK(h.find("Er&lt;b&gt;ase") != std::string::npos && h.find("Er<b>") == std::string::npos && h.find(">PASSED<") != std::string::npos);
        CHECK(h.find("TransferData, 4 requests") != std::string::npos);
        auto a = runBase(seq, d.start) + ".asc";
        CHECK(writeFile(a, "x"));
        CHECK(runBase(seq, d.start) + ".asc" != a);  // the same second must not overwrite
        remove(a.c_str());
        std::string dir = tmp() + "_logs\\\xC4\x90o", why;  // chosen folder, not existing yet, not ASCII
        CHECK(checkLogDir(dir, why) && std::filesystem::is_empty(widen(dir)));
        CHECK(runBase(seq, d.start, dir).rfind(dir + "\\", 0) == 0);
        CHECK(writeFile(dir + "\\file", "x") && !checkLogDir(dir + "\\file", why) && !why.empty());
        std::filesystem::remove(widen(dir + "\\file"));
        std::filesystem::remove(widen(dir));
        std::filesystem::remove(std::filesystem::path(widen(dir)).parent_path());
    }
    {   // failure
        FakeEcu e([](const Bytes& q) { return q[0] == 0x34 ? std::vector<Bytes>{{0x7F, 0x34, 0x70}} : goodEcu(q); });
        load("file app " + name + " address=0x1000\nsend 10 02\ndownload app\nsend 11 01\n");
        FlashRunner r(p, e, Config{});
        CHECK(!r.run());
        auto d = r.report();
        CHECK(!d.ok && d.items[0].verdict == ReportItem::Passed && d.items[1].verdict == ReportItem::Failed && d.items[2].verdict == ReportItem::NotRun);
        expect("refused", kinds(d.items[1].log), "TnF");
        CHECK(d.items[2].log.empty() && d.html().find("uploadDownloadNotAccepted") != std::string::npos && d.html().find(">FAILED<") != std::string::npos);
    }
    {   // a long transfer is shortened, but an irregular response in the middle is kept
        writeFile(bin, std::string(3000, 'x'));
        int n = 0;
        FakeEcu e([&](const Bytes& q) -> std::vector<Bytes> {
            if (q[0] == 0x34) return {{0x74, 0x10, 0x03}};  // one data byte per block
            if (q[0] == 0x36 && ++n == 2500) return {{0x7F, 0x36, 0x78}, {0x76, q[1]}};
            return goodEcu(q);
        });
        load("file app " + name + " address=0x1000\ndownload app\n");
        FlashRunner r(p, e, Config{});
        CHECK(r.run());
        auto d = r.report();
        auto k = kinds(d.items[0].log);
        CHECK(k.size() > 4300 && k.size() < 4420 && std::count(k.begin(), k.end(), 'p') == 1);
        CHECK(d.html().find("1600 regular entries") != std::string::npos);
        bool sorted = true;
        for (size_t i = 1; i < d.items[0].log.size(); i++) sorted &= d.items[0].log[i].t >= d.items[0].log[i - 1].t;
        CHECK(sorted);
    }
    remove(seq.c_str());
    remove(bin.c_str());

    // CAPL
    Engine e;
    CHECK(e.start({ChannelCfg{}}, err));
    capl::Report rep;
    auto script = [&](const std::string& s) {
        writeFile(tmp(), s);
        capl::Program pr;
        std::vector<capl::Diagnostic> m;
        static Dbc none;
        CHECK(capl::compile(tmp(), none, {}, pr, m));
        capl::Runtime rt(pr, e, Config{});
        rt.run();
        rep = rt.report();
    };
    script("testcase A() { diagRequest * q; message 0x200 m = { dlc = 1 }; byte d[2] = {0x3E, 0}; write(\"hello\"); output(m); testWaitForMessage(0x201, 300); testWaitForMessage(0x555, 20);"
           "diagResize(q, 2); diagSetPrimitiveData(q, d, 2); diagSendRequest(q); testWaitForDiagResponse(q, 500); testStepPass(\"x\", \"done\"); }");
    CHECK(rep.tests.size() == 1 && rep.ok() && rep.script == tmp());
    if (rep.tests.size() == 1) {
        auto& l = rep.tests[0].steps;
        expect("CAPL log", kinds(l), "ITRWTRP");
        if (l.size() == 7) {
            CHECK(l[0].text == "hello" && l[1].text.find("0x200") != std::string::npos && l[2].text.find("0x201") != std::string::npos);
            CHECK(l[2].t >= l[1].t && l[3].t - l[2].t >= 0.019 && l[4].id == "TesterPresent" && l[5].text == "7E 00" && l[5].ms >= 0);
        }
    }
    script("testcase A() { testStepPass(\"\", \"ok\"); } void MainTest() { int z; A(); z = 0; z = 1 / z; }");
    CHECK(!rep.ok() && rep.count(capl::TestResult::Failed) == 0 && rep.html().find("Division by zero") != std::string::npos && rep.html().find(">FAILED<") != std::string::npos);
}

static void decode() {
    auto d = [](const char* resp, const char* req = "") {
        Bytes r, q;
        parseHex(resp, r);
        parseHex(req, q);
        std::string s;
        for (auto& l : decodeUds(r, q)) s += (s.empty() ? "" : " | ") + l;
        return s;
    };
    expect("session", d("50 03 00 32 01 F4"), "Now in extended session | ECU timing: P2 50 ms, P2* 5000 ms");
    expect("vin", d("62 F1 90 4B 42 45 4E 43 48 30 30 30 53 49 4D 45 43 55 30 31"), "DID 0xF190 (VIN): \"KBENCH000SIMECU01\"");
    expect("short vin", d("62 F1 90 01 02"), "DID 0xF190 (VIN): 01 02  (decimal 258)  (2 bytes, a VIN has 17)");
    expect("active session", d("62 F1 86 02"), "DID 0xF186 (active diagnostic session): programming session");
    expect("two dids", d("62 01 00 12 34 F1 95 01 00 03", "22 01 00 F1 95"), "DID 0x0100: 12 34  (decimal 4660) | DID 0xF195 (supplier ECU software version): 01 00 03");
    std::string raw = "The values of the requested DIDs cannot be told apart reliably. Read them one by one.";
    expect("ambiguous", d("62 01 00 12 F1 95 01 F1 95 03", "22 01 00 F1 95"), raw);
    expect("one missing", d("62 01 00 12 34", "22 01 00 F1 95"), raw);
    expect("dtcs", d("59 02 FF 12 34 56 2F C1 00 87 08"),
           "2 trouble codes | P1234-56  (0x123456) |   status 2F: failed now, failed this cycle, pending, confirmed, failed since clear | U0100-87  (0xC10087) |   status 08: confirmed");
    expect("chassis and body", d("59 02 FF 4A BC 01 00 91 23 00 80"), "2 trouble codes | C0ABC-01  (0x4ABC01) |   status 00: no flag set | B1123-00  (0x912300) |   status 80: warning lamp on");
    expect("no dtc", d("59 02 FF"), "No trouble codes");
    expect("dtc count", d("59 01 FF 01 01 02"), "Number of trouble codes: 258");
    expect("counter", d("59 14 12 34 56 FF"), "1 trouble code | P1234-56  (0x123456)  fault detection counter -1");
    std::string cut = "The response is shorter or longer than ISO 14229 specifies for this service";
    expect("cut dtc", d("59 02 FF 12 34 56"), cut);
    for (const char* s : {"50", "51", "59", "62 F1", "62 F1 90", "67", "67 01", "68", "6E F1", "71 01 FF", "74", "74 20 04", "76", "C5"}) expect(s, d(s), cut);
    expect("seed", d("67 01 11 22 33 44"), "Seed for level 0x01, 4 bytes: 11 22 33 44");
    expect("zero seed", d("67 01 00 00"), "Level 0x01 is already unlocked (seed is zero)");
    expect("key", d("67 02"), "Key accepted, level 0x01 is unlocked");
    expect("routine", d("71 01 FF 00 00"), "Routine 0xFF00 (erase memory): started | Status (ECU specific): 00");
    expect("download", d("74 20 04 02"), "Download accepted, up to 1026 bytes per TransferData request (1024 data bytes)");
    expect("locked", d("7F 2E 33"), "Rejected: The ECU is locked. Unlock it with SecurityAccess (27) first.");
    expect("pending", d("7F 31 78"), "Still running: The ECU needs more time. The final response follows.");
    expect("named nrc", d("7F 29 51"), "Rejected: certificateInvalidSignature");
    expect("unknown nrc", d("7F 22 E1"), "Rejected, reason 0xE1 is not defined in ISO 14229");
    // any bytes: no crash, no endless search
    uint32_t x = 1;
    for (int i = 0; i < 200000; i++) {
        Bytes r(1 + i % 40), q{0x22};
        for (auto& b : r) x = x * 1103515245 + 12345, b = (uint8_t)(x >> 16) & (i & 1 ? 0xFF : 1);
        r[0] = (uint8_t)(i / 40 % 256);
        for (int k = 0; k < i % 9; k++) q.push_back(0), q.push_back((uint8_t)(i >> k & 1));
        decodeUds(r, q);
    }
    Bytes r(4000, 0), q(101, 0);
    r[0] = 0x62, q[0] = 0x22;
    auto t0 = Clock::now();
    decodeUds(r, q);
    CHECK(Clock::now() - t0 < std::chrono::seconds(1));
    // through the client and into the report
    FakeEcu e([](const Bytes& q) { return q[0] == 0x31 ? std::vector<Bytes>{{0x7F, 0x31, 0x78}, {0x71, 1, 2, 3, 0}} : std::vector<Bytes>{{0x7F, q[0], 0x33}}; });
    Config c;
    UdsClient u(makeIsoTpTransport(e, c.tp), c.timing);
    auto a = u.request({0x31, 1, 2, 3});
    auto l = a.explain({0x31, 1, 2, 3});
    CHECK(a.kind == UdsResponse::Positive && l.size() == 3 && l[0] == "The ECU asked for more time 1 time (0x78)");
    ReportDoc doc;
    doc.items.push_back({"x"});
    doc.items[0].verdict = ReportItem::Passed;
    doc.items[0].log.push_back(udsEntry(0, false, {0x59, 2, 0xFF, 0x12, 0x34, 0x56, 8}, 1));
    CHECK(doc.html().find("P1234-56") != std::string::npos && doc.html().find("confirmed") != std::string::npos);
}

// The log files must contain exactly what was on the bus or in the sockets.
static void trafficLog(const std::string& ex) {
    std::string err, base = tmp(), asc = base + ".asc", pcap = base + ".pcap", s;
    FlashPlan p;
    CHECK(p.load(ex + "/flash/demo.flash", {}, err));
    for (bool fd : {false, true}) {
        Config c;
        c.ch[0].fd = c.tp.fd = fd;
        Engine e;
        std::mutex m;
        std::vector<CanFrame> seen;
        CHECK(e.start(c.ch, err));
        std::vector<LogFile> files;
        {
            TrafficLog log(e, asc, pcap);
            int sub = e.hub.subscribe([&](const CanFrame& f) { std::lock_guard l(m); seen.push_back(f); });
            FlashRunner r(p, e, c);
            CHECK(r.run());
            e.stop();
            e.hub.unsubscribe(sub);
            log.stop();
            files = log.files();
            CHECK(log.error.empty());
        }
        CHECK(files.size() == 1 && files[0].path == asc && readFile(asc, s));
        std::istringstream in(s);
        std::string l;
        size_t n = 0, uds = 0;
        double last = 0;
        bool order = true;
        while (std::getline(in, l)) {
            if (l.empty() || !isdigit((unsigned char)trim(l)[0])) continue;
            n++;
            double t = atof(l.c_str());
            order &= t >= last - 0.0005;
            last = t;
            uds += l.find(" 7E0 ") != std::string::npos;
        }
        size_t want = std::count_if(seen.begin(), seen.end(), [](auto& f) { return f.id == 0x7E0; });
        CHECK(order && uds == want && want > 300 && n + 2 >= seen.size() && n <= seen.size() + 2);
        CHECK(s.rfind("date ", 0) == 0 && s.find(fd ? "CANFD   1 Tx        7E0 " : "7E0             Tx   d 8 02 10 03") != std::string::npos);
        remove(asc.c_str());
    }
    {   // DoIP: walk through the packets and join the TCP data
        DoipSimServer srv(13496);
        Config c;
        c.doip = true;
        c.ip.port = 13496;
        Engine e;
        std::vector<EthEvent> seen;
        std::vector<LogFile> files;
        {
            TrafficLog log(e, asc, pcap);
            int sub = ethMonitor().subscribe([&](const EthEvent& x) { seen.push_back(x); });
            FlashRunner r(p, e, c);
            CHECK(r.run());
            auto u = NetSocket::udp("", 0, {}, err);
            CHECK(u && u->sendTo("127.0.0.1", 45999, {1, 2, 3}, err));
            u.reset();
            ethMonitor().unsubscribe(sub);
            log.stop();
            files = log.files();
        }
        CHECK(files.size() == 1 && files[0].path == pcap && readFile(pcap, s) && s.size() > 24);
        auto le = [&](size_t i) { uint32_t v = 0; for (int k = 3; k >= 0; k--) v = v << 8 | (uint8_t)s[i + k]; return v; };
        auto be = [&](size_t i, int n) { uint32_t v = 0; while (n--) v = v << 8 | (uint8_t)s[i++]; return v; };
        CHECK(le(0) == 0xA1B23C4D && le(20) == 101);
        size_t i = 24, k = 0, bad = 0, udp = 0;
        std::map<uint64_t, uint32_t> next;
        while (i + 16 <= s.size() && k < seen.size()) {
            uint32_t len = le(i + 8);
            i += 16;
            if (i + len > s.size() || be(i, 2) != 0x4500 || be(i + 2, 2) != len) { bad++; break; }
            uint32_t sum = 0;
            for (int j = 0; j < 20; j += 2) sum += be(i + j, 2);
            bad += (sum & 0xFFFF) + (sum >> 16) != 0xFFFF;
            bool isUdp = (uint8_t)s[i + 9] == 17;
            size_t h = isUdp ? 28 : 40;
            sum = be(i + 12, 2) + be(i + 14, 2) + be(i + 16, 2) + be(i + 18, 2) + (uint8_t)s[i + 9] + len - 20;
            for (size_t j = 20; j < len; j += 2) sum += j + 1 < len ? be(i + j, 2) : be(i + j, 1) << 8;
            while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
            bad += sum != 0xFFFF;
            if (isUdp) udp++, bad += be(i + 12, 4) != 0x7F000001 || be(i + 22, 2) != 45999;
            else {
                uint64_t flow = (uint64_t)be(i + 20, 4);
                if (next.count(flow)) bad += next[flow] != be(i + 24, 4);
                next[flow] = be(i + 24, 4) + (uint32_t)(len - h);
                bad += be(i + (seen[k].tx ? 22 : 20), 2) != 13496;
            }
            bad += len - h != seen[k].data.size() || memcmp(s.data() + i + h, seen[k].data.data(), len - h);
            i += len;
            k++;
        }
        CHECK(!bad && i == s.size() && k == seen.size() && k > 100 && udp == 1);
        remove(pcap.c_str());
    }
    {   // nothing to log: no file; not writable: reported
        FakeEcu e(goodEcu);
        { TrafficLog log(e, asc, pcap); log.stop(); CHECK(log.files().empty() && log.error.empty() && !readFile(asc, s)); }
        TrafficLog log(e, base + "_no\\such\\dir.asc", pcap);
        CanFrame f;
        e.send(f, err);
        log.stop();
        CHECK(log.files().empty() && log.error.find("Cannot write") != std::string::npos);
    }
}

// Complete demo sequence against the simulated bootloader.
static void flashDemo(const std::string& ex) {
    std::string err, log, seq = tmp() + ".flash", bin = tmp() + ".bin";
    writeFile(bin, std::string(100, 'x'));
    FlashPlan p;
    DoipSimServer srv(13497);
    CHECK(srv.ok());
    for (int k = 0; k < 3; k++) {
        const char* bus[] = {"CAN", "CAN FD", "DoIP"};
        Config c;
        c.ch[0].fd = c.tp.fd = k == 1;
        c.doip = k == 2;
        c.ip.port = 13497;
        Engine e;
        CHECK(e.start(c.ch, err));
        auto play = [&](const std::string& path) {
            log.clear();
            if (!p.load(path, {}, err)) return printf("%s\n", err.c_str()), false;
            FlashRunner r(p, e, c);
            r.onLog = [&](const std::string& x) { log += x + "\n"; };
            bool ok = r.run();
            CHECK(!ok || (r.sent == p.bytes && r.current == (int)p.steps.size()));
            return ok;
        };
        bool ok = play(ex + "/flash/demo.flash");
        g_n++;
        if (!ok) { g_bad++; printf("FAILED demo.flash on %s\n%s\n", bus[k], log.c_str()); continue; }
        // read the memory back and compare it with what the files contain
        auto t = c.doip ? makeDoipTransport(c.ip, err) : makeIsoTpTransport(e, c.tp);
        CHECK(t);
        if (!t) continue;
        {
            UdsClient u(std::move(t));
            size_t n = 0;
            for (auto& s : p.steps) for (size_t o = 0; s.kind == FlashStep::Download && o < s.seg.data.size(); o += 2000) {
                uint32_t a = s.seg.addr + (uint32_t)o, l = (uint32_t)std::min<size_t>(2000, s.seg.data.size() - o);
                auto r = u.request({0x23, 0x24, (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, (uint8_t)(l >> 8), (uint8_t)l});
                CHECK(r.data.size() == l + 1 && std::equal(r.data.begin() + 1, r.data.end(), s.seg.data.begin() + o));
                n += l;
            }
            CHECK(n == p.bytes);
        }
        const std::string head = "file app \"" + bin + "\" address=0x08001000\nfunctional 10 03\nfunctional 28 83 01 p2=50\nsend 10 02\n", unl = "security 01 key=not\n";
        writeFile(seq, head + "download app\n");
        CHECK(!play(seq) && log.find("securityAccessDenied") != std::string::npos);
        writeFile(seq, head + "security 01 key=xor:55\n");
        CHECK(!play(seq) && log.find("invalidKey") != std::string::npos);
        writeFile(seq, head + unl + "download app\n");  // not erased
        CHECK(!play(seq) && log.find("uploadDownloadNotAccepted") != std::string::npos);
        writeFile(seq, head + unl + "send 31 01 FF 00 44 {addr:app} {size:app}\ndownload app block=20\nsend 31 01 02 02 00 00 00 00 -> 71 01 02 02 00\nsend 11 01\n");
        CHECK(!play(seq) && log.find("71 01 02 02 01") != std::string::npos && log.find("> 11 01") == std::string::npos);
    }
    remove(seq.c_str());
    remove(bin.c_str());
}

static void vectorBackend(const std::string& dll) {
    std::string err;
    std::vector<HwChannel> hw;
    setVectorDllPath("no_such_file.dll");
    CHECK(!listVectorChannels(hw, err) && err.find("driver") != std::string::npos);
    setVectorDllPath(dll);
    CHECK(listVectorChannels(hw, err));
    CHECK(hw.size() == 1 && hw[0].name == "Mock VN1640 Channel 1 #12345" && hw[0].fd);
    for (bool fd : {false, true}) {
        Engine e;
        FrameQueue q;
        e.hub.subscribe([&](const CanFrame& f) { q.push(f); });
        ChannelCfg c;
        c.vector = true;
        c.fd = fd;
        std::atomic<int> lost{0};
        e.log = [&](std::string s) { if (s.find("overrun") != std::string::npos) lost++; };
        CHECK(e.start({c}, err));
        CanFrame f, r;
        f.id = 0x12345;
        f.ext = true;
        f.fd = f.brs = fd;
        f.len = fd ? 64 : 8;
        for (int i = 0; i < f.len; i++) f.data[i] = (uint8_t)(i + 1);
        CHECK(e.send(f, err));
        auto dl = Clock::now() + std::chrono::seconds(1);
        CHECK(q.pop(r, dl) && r.tx && r.id == 0x12345 && r.ext && r.len == f.len);
        CHECK(q.pop(r, dl) && !r.tx && r.id == 0x12346 && r.fd == fd && !memcmp(r.data, f.data, 64));
        CHECK(r.t <= nowNs() && nowNs() - r.t < 1000000000);
        CanFrame o;  // the mock reports lost events for this id
        o.id = 0x7F0;
        o.len = 1;
        CHECK(e.send(o, err) && q.pop(r, dl) && q.pop(r, dl));
        CHECK(lost == 1);
        if (!fd) { f.len = 12; f.fd = true; CHECK(!e.send(f, err)); }
    }
    Engine e;
    ChannelCfg c;
    c.vector = true;
    c.fd = true;
    c.bitrate = 333333;
    CHECK(!e.start({c}, err));
    c.bitrate = 1000000;
    c.dataBitrate = 500000;  // data phase slower than arbitration
    CHECK(!e.start({c}, err) && err.find("data bitrate") != std::string::npos);
    for (uint32_t d : {1000000, 2000000, 4000000, 5000000, 8000000})
        for (uint32_t sp : {50, 70, 80, 90}) { c.dataBitrate = d; c.samplePoint = sp; CHECK(e.start({c}, err)); }
}

static void config() {
    Config c;
    c.ch.push_back({});
    c.ch[1].vector = true;
    c.ch[1].hw = "VN1640 Channel 2 #1";
    c.ch[1].fd = true;
    c.tp.txId = 0x18DA10F1;
    c.dbc = {"a = b.dbc"};
    c.flashFile = "x\\app.flash";
    c.ip.functional = 0xE4FF;
    c.logTraffic = false;
    c.logDir = "logs";
    std::string f = tmp() + ".cfg", err;
    CHECK(c.save(f));
    Config d;
    CHECK(d.load(f, err));
    CHECK(d.ch.size() == 2 && d.ch[1].hw == c.ch[1].hw && d.ch[1].vector && d.ch[1].fd && d.tp.txId == 0x18DA10F1 && d.dbc == c.dbc && d.flashFile == c.flashFile && d.ip.functional == 0xE4FF && !d.logTraffic && d.logDir == "logs");
    d.script = "C:\\abs.can";
    d.resolvePaths("D:\\cfg\\a.bbcfg");
    CHECK(d.flashFile == "D:\\cfg\\x\\app.flash" && d.script == "C:\\abs.can" && d.logDir == "D:\\cfg\\logs" && d.seedKeyDll.empty());
    Bytes b;
    CHECK(parseHex("22 F1 90", b) && b == Bytes({0x22, 0xF1, 0x90}));
    CHECK(parseHex("0x22,0xF190", b) && b.size() == 3);
    CHECK(!parseHex("22 G1", b) && !parseHex("123", b));
}

static void speed() {
    std::string s = run("variables { long g[256]; } on start { long i; dword x; float t; x = 1; t = timeNowFloat(); for (i = 0; i < 20000000; i++) { x = x * 1664525 + 1013904223; g[x & 255] += 1; } write(\"%.0f\", (timeNowFloat() - t) / 100); }");
    printf("CAPL VM: 20M loop iterations in %s ms\n", s.substr(0, s.find('|')).c_str());
}

int main(int argc, char** argv) {
    if (argc < 4) return puts("usage: tests <group> <examples dir> <mock dll>"), 2;
    setvbuf(stdout, nullptr, _IONBF, 0);  // keep the output if a test crashes
    timeBeginPeriod(1);
    std::string g = argv[1];
    if (g == "language") language();
    else if (g == "messages") messages(argv[2]), config();
    else if (g == "diag_can") diagnostics(false);
    else if (g == "diag_canfd") diagnostics(true);
    else if (g == "doip") doip();
    else if (g == "flash_files") flashFiles();
    else if (g == "flash_abort") flashAbort();
    else if (g == "reports") reports();
    else if (g == "decode") decode();
    else if (g == "flash_faults") flashFaults(argv[2]);
    else if (g == "traffic_log") trafficLog(argv[2]);
    else if (g == "flash_demo") flashDemo(argv[2]);
    else if (g == "vector") {
        char full[MAX_PATH];
        GetFullPathNameA(argv[3], MAX_PATH, full, nullptr);
        vectorBackend(full);
    } else if (g == "speed") speed();
    else return puts("unknown group"), 2;
    remove(tmp().c_str());
    printf("%d checks, %d failed\n", g_n, g_bad);
    return g_bad != 0;
}
