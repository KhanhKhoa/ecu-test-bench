#pragma once
#include "../core/config.h"
#include "../core/net.h"
#include "../core/report.h"
#include "program.h"
#include <array>

namespace bb::capl {

using TestStep = LogEntry;
struct TestResult {
    std::string name, title, description;
    enum V { Running, Passed, Failed, Skipped } verdict = Running;
    double start = 0, duration = 0;
    std::vector<TestStep> steps;
};
struct Report {
    std::string script, title;
    std::chrono::system_clock::time_point start;
    double duration = 0;
    std::string error;            // the run ended early: runtime error or stopped
    std::vector<TestStep> other;  // outside of test cases, e.g. in MainTest
    std::vector<std::pair<std::string, std::string>> info;
    std::vector<LogFile> files;
    std::vector<TestResult> tests;
    bool ok() const;
    int count(TestResult::V v) const { int n = 0; for (auto& t : tests) n += t.verdict == v; return n; }
    std::string html() const;
    std::string junit() const;
};

struct RuntimeError { std::string text; };
struct StopRun {};

class Runtime {
public:
    Runtime(const Program& p, CanPort& port, const Config& cfg);
    ~Runtime();
    // Runs the program on the calling thread until it finishes or stop() is called.
    // With test cases: MainTest(), or all test cases in file order. Without: until stop()/durationMs.
    void run(int durationMs = 0);
    void stop();
    void key(int k);
    std::function<void(const std::string&)> onWrite;
    std::vector<std::string> skip;  // test cases to leave out
    Report report(bool withLog = true);  // withLog = false: verdicts only, cheap enough for every display update
    bool failed() const { return error_; }

    // ---- used by the VM and the builtins ----
    struct Wait {
        enum K { None, Time, Message, DiagSent, DiagResp, Signal, Flash } k = None;
        uint32_t id = 0;
        bool any = false;
        int msg = 0, sig = 0;
        double lo = 0, hi = 0;
        bool done = false;
    };
    int wait(Wait w, int64_t ms);
    void setTitle(const std::string& t, bool module);
    void setDescription(const std::string& t);
    void write(const std::string& s);
    void step(TestStep::K k, const std::string& id, const std::string& text);
    // Adds to the report log of the running test case.
    void note(TestStep e);
    void note(TestStep::K k, const std::string& id, const std::string& text) { note(TestStep{nowMs() / 1000, k, id, text}); }
    void userWrite(const std::string& s) { note(TestStep::Info, "write", s); write(s); }
    [[noreturn]] void fail(const std::string& t) const { throw RuntimeError{t}; }
    uint8_t* at(uint32_t off, size_t n) {
        if ((size_t)off + n > mem.size() || off < 16) fail("Invalid memory access");
        return &mem[off];
    }
    std::string str(Value ref) {
        auto* p = (const char*)at(refOff(ref), refCount(ref));
        return std::string(p, strnlen(p, refCount(ref)));
    }
    void setStr(Value ref, const std::string& s, size_t max);
    std::string format(Value* a, const ArgT* t, int n);  // a[0] = format string
    double signal(int msg, int sig);
    void setSignal(int msg, int sig, double v);
    void output(uint32_t off);
    double nowMs() const { return (double)(nowNs() - t0_) / 1e6; }
    uint64_t relNs() const { return nowNs() - t0_; }

    struct TimerState { bool active = false; Clock::time_point due; std::chrono::nanoseconds period{0}; };
    std::map<uint32_t, TimerState> timers;
    struct DiagState { bool sent = false, have = false, busy = false; int code = 0; Bytes resp; uint64_t seq = 0; };
    std::map<uint32_t, DiagState> diag;
    void diagSend(uint32_t off);
    std::unique_ptr<UdsClient>& uds(std::string& err);
    int flash(const std::string& file, const std::string& fault);  // runs a .flash sequence, see FlashRunner::code
    int flashSid = 0;                                              // service that failed in the last one
    std::map<int, std::unique_ptr<NetSocket>> udp;
    struct UdpWait { Value buf; };
    std::map<int, UdpWait> udpRx;
    int openUdp(const std::string& ip, uint16_t port);

    const Program& prog;
    Config cfg;
    CanPort& port;
    std::vector<uint8_t> mem;
    CanFrame lastWaitFrame;
    bool haveWaitFrame = false;
    int moduleFails = 0, lastVerdict = 0;
    std::atomic<bool> stopping{false};
    std::map<int, std::pair<std::array<uint8_t, 64>, bool>> sigData;

private:
    struct Ev { enum K { Frame, Key, DiagSent, DiagDone, Udp, FlashDone } k; CanFrame f; int i = 0; UdsResponse r; uint32_t addr = 0; uint64_t seq = 0; Bytes data; std::string ip; uint16_t port = 0; };
    void post(Ev e);
    bool pump(Clock::time_point until, Wait* w);  // true when the wait condition was met
    void dispatch(Ev& e, Wait* w);
    void fire(int func, Value thisV);
    void fireAll(Handler::Kind k);
    void fireTimers();
    uint32_t scratch(size_t n);
    Value call(int func);           // arguments are already on the stack
    void exec(int pc, size_t base);
    void runTest(int func);
    void diagWorker();
    void closeDiag();
    void push(Value v) { if (sp_ >= stack_.size()) fail("Stack overflow (endless recursion?)"); stack_[sp_++] = v; }

    uint64_t t0_ = 0;
    std::vector<Value> stack_;
    size_t sp_ = 0;
    int depth_ = 0, callDepth_ = 0, handler_ = 0, testDepth_ = 0;
    int curPc_ = 0;
    Value this_{};
    std::mutex qm_;
    std::condition_variable qcv_;
    std::deque<Ev> q_;
    int sub_ = 0;
    std::vector<const Handler*> msgHandlers_;
    std::map<std::pair<int, int>, double> sigLast_;
    std::mutex rm_;
    Report rep_;
    int curTest_ = -1;
    bool error_ = false;
    int nextSock_ = 1;
    // diagnostics worker
    struct DiagJob { uint32_t addr; Bytes req; uint64_t seq; };
    std::mutex dm_, um_;
    std::condition_variable dcv_;
    std::deque<DiagJob> dq_;
    std::thread dth_;
    std::atomic<bool> dcancel_{false};
    uint64_t dseq_ = 0;
    std::unique_ptr<UdsClient> uds_;
};

Value callBuiltin(int id, Runtime& rt, Value* a, const ArgT* t, int n);

}  // namespace bb::capl
