// Stand-in for the Vector DLL: one CAN FD channel whose transmitted frames come back as Tx receipt and,
// with id + 1, as received frame. Lets the tests run the driver backend without hardware.
#include "../src/core/xl_abi.h"
#include <chrono>
#include <deque>
#include <mutex>
#include <cstring>
#include <windows.h>
using namespace bb::xl;
#define API extern "C" __declspec(dllexport)

static std::mutex m;
static std::deque<Event> q;
static std::deque<FdRxEvent> qf;
static HANDLE evt;
static bool active;
static uint32_t ver;
static uint64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

API Status xlOpenDriver() { return 0; }
API Status xlCloseDriver() { return 0; }
API Status xlGetDriverConfig(DriverConfig* c) {
    memset(c, 0, sizeof *c);
    c->count = 1;
    auto& h = c->ch[0];
    strcpy_s(h.name, "Mock VN1640 Channel 1");
    strcpy_s(h.xcvrName, "On board CAN 1051cap");
    h.mask = 4;
    h.index = 2;
    h.serial = 12345;
    h.caps = kCapFdIso;
    h.busCaps = kActiveCan | kBusCan;
    return 0;
}
API Status xlOpenPort(Port* p, const char*, Mask a, Mask* perm, uint32_t rx, uint32_t v, uint32_t bus) {
    if (a != 4 || bus != kBusCan) return 101;
    if (v == kIfV4 ? rx < 8192 || rx > kFdQueueMax || (rx & (rx - 1)) : rx < 16 || rx > kQueueMax) return 101;
    *p = 7;
    *perm = a;
    ver = v;
    return 0;
}
API Status xlClosePort(Port) { active = false; return 0; }
API Status xlActivateChannel(Port, Mask, uint32_t, uint32_t) { active = true; return 0; }
API Status xlDeactivateChannel(Port, Mask) { active = false; return 0; }
API Status xlSetNotification(Port, void** h, int) { *h = evt = CreateEventW(nullptr, FALSE, FALSE, nullptr); return 0; }
API Status xlGetSyncTime(Port, uint64_t* t) { *t = now(); return 0; }
API Status xlReceive(Port, uint32_t* n, Event* e) {
    std::lock_guard l(m);
    if (q.empty()) { *n = 0; return kQueueEmpty; }
    *e = q.front();
    q.pop_front();
    *n = 1;
    return 0;
}
API Status xlCanTransmit(Port, Mask, uint32_t* n, Event* e) {
    if (!active || ver != kIfV3 || *n != 1 || e->tag != kTagTx) return 101;
    {
        std::lock_guard l(m);
        Event r = *e;
        r.tag = kTagRx;
        r.time = now();
        r.msg.flags = kMsgTxDone;
        q.push_back(r);
        r.msg.flags = 0;
        r.msg.id++;
        if (e->msg.id == 0x7F0) r.flags = kEventOverrun;
        q.push_back(r);
    }
    SetEvent(evt);
    return 0;
}
API Status xlCanSetChannelBitrate(Port, Mask, uint32_t b) { return b == 500000 ? 0 : 101; }
API Status xlCanSetChannelMode(Port, Mask, int, int) { return 0; }
API Status xlCanSetChannelOutput(Port, Mask, int) { return 0; }
API Status xlCanFdSetConfiguration(Port, Mask, FdConf* c) {
    auto ok = [](uint32_t r, uint32_t a, uint32_t b, uint32_t s) { return 80000000 % (r * (1 + a + b)) == 0 && s > 0 && s <= b && a > 1 && b > 1 && a < 127 && b < 127; };
    return ver == kIfV4 && c->dbr >= c->abr && ok(c->abr, c->tseg1A, c->tseg2A, c->sjwA) && ok(c->dbr, c->tseg1D, c->tseg2D, c->sjwD) ? 0 : 101;
}
API Status xlCanReceive(Port, FdRxEvent* e) {
    std::lock_guard l(m);
    if (qf.empty()) return kQueueEmpty;
    *e = qf.front();
    qf.pop_front();
    return 0;
}
API Status xlCanTransmitEx(Port, Mask, uint32_t n, uint32_t* sent, FdTxEvent* e) {
    if (!active || n != 1 || e->tag != kFdTxMsg) return 101;
    {
        std::lock_guard l(m);
        FdRxEvent r{};
        r.size = sizeof r;
        r.time = now();
        r.tag = kFdTxOk;
        r.msg.id = e->id;
        r.msg.flags = e->flags;
        r.msg.dlc = e->dlc;
        memcpy(r.msg.data, e->data, 64);
        qf.push_back(r);
        r.tag = kFdRxOk;
        r.msg.id++;
        if (e->id == 0x7F0) r.flagsChip = kFdOverflow;
        qf.push_back(r);
    }
    *sent = 1;
    SetEvent(evt);
    return 0;
}
API const char* xlGetErrorString(Status) { return "mock error"; }
