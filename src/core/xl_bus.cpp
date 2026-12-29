#include "engine.h"
#include "xl_abi.h"
#define NOMINMAX
#include <windows.h>

namespace bb {
using namespace xl;

static std::mutex g_m;
static std::string g_path = "vxlapi64.dll";
static HMODULE g_dll = nullptr;
static Api g_api;

void setVectorDllPath(const std::string& p) {
    std::lock_guard l(g_m);
    if (!g_dll) g_path = p;
}

static bool loadApi(std::string& err) {
    std::lock_guard l(g_m);
    if (g_dll) return true;
    // Bare name: only System32 (where Vector's setup puts it) and the exe folder, never the working directory.
    bool full = g_path.find_first_of("\\/") != std::string::npos;
    HMODULE h = LoadLibraryExW(widen(g_path).c_str(), nullptr,
                               full ? LOAD_WITH_ALTERED_SEARCH_PATH : LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!h && !full) {  // then a "dll" folder next to the exe or one level above it
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir(exe);
        for (int up = 0; up < 2 && !h; up++) {
            size_t cut = dir.find_last_of(L'\\');
            if (cut == std::wstring::npos) break;
            dir.erase(cut);
            h = LoadLibraryExW((dir + L"\\dll\\" + widen(g_path)).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        }
    }
    if (!h) {
        err = "Cannot load " + g_path + " - install the Vector driver (Vector Driver Setup) and, if the DLL is still missing, the free XL Driver Library";
        return false;
    }
    const char* missing = nullptr;
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(h, name));
        if (!fn) missing = name;
    };
    get(g_api.OpenDriver, "xlOpenDriver");
    get(g_api.CloseDriver, "xlCloseDriver");
    get(g_api.GetDriverConfig, "xlGetDriverConfig");
    get(g_api.OpenPort, "xlOpenPort");
    get(g_api.ClosePort, "xlClosePort");
    get(g_api.ActivateChannel, "xlActivateChannel");
    get(g_api.DeactivateChannel, "xlDeactivateChannel");
    get(g_api.SetNotification, "xlSetNotification");
    get(g_api.GetSyncTime, "xlGetSyncTime");
    get(g_api.Receive, "xlReceive");
    get(g_api.CanTransmit, "xlCanTransmit");
    get(g_api.CanSetChannelBitrate, "xlCanSetChannelBitrate");
    get(g_api.CanSetChannelMode, "xlCanSetChannelMode");
    get(g_api.CanSetChannelOutput, "xlCanSetChannelOutput");
    get(g_api.CanFdSetConfiguration, "xlCanFdSetConfiguration");
    get(g_api.CanReceive, "xlCanReceive");
    get(g_api.CanTransmitEx, "xlCanTransmitEx");
    get(g_api.GetErrorString, "xlGetErrorString");
    if (missing) {
        err = std::string("Vector DLL is too old: function ") + missing + " not found";
        FreeLibrary(h);
        return false;
    }
    Status s = g_api.OpenDriver();
    if (s != kOk) {
        err = std::string("xlOpenDriver failed: ") + g_api.GetErrorString(s);
        FreeLibrary(h);
        return false;
    }
    g_dll = h;  // stays loaded for the process lifetime
    return true;
}

static std::string xlErr(const char* what, Status s) { return std::string(what) + ": " + g_api.GetErrorString(s) + strf(" (%d)", s); }

bool listVectorChannels(std::vector<HwChannel>& out, std::string& err) {
    out.clear();
    if (!loadApi(err)) return false;
    auto cfg = std::make_unique<DriverConfig>();
    memset(cfg.get(), 0, sizeof *cfg);
    Status s = g_api.GetDriverConfig(cfg.get());
    if (s != kOk) return err = xlErr("xlGetDriverConfig", s), false;
    for (uint32_t i = 0; i < cfg->count && i < 64; i++) {
        auto& c = cfg->ch[i];
        HwChannel h;
        h.name = std::string(c.name, strnlen(c.name, 32)) + strf(" #%u", c.serial);
        h.transceiver = std::string(c.xcvrName, strnlen(c.xcvrName, 32));
        h.serial = c.serial;
        h.index = c.index;
        h.mask = c.mask;
        h.can = c.busCaps & kActiveCan;
        h.fd = c.caps & kCapFdIso;
        h.onBus = c.isOnBus;
        out.push_back(h);
    }
    return true;
}

// Bit timing for the 80 MHz CAN FD core clock.
static bool timing(uint32_t rate, uint32_t sp, uint32_t& t1, uint32_t& t2, uint32_t& sjw) {
    if (!rate || 80000000 % rate) return false;
    uint32_t n = 80000000 / rate;
    for (uint32_t p = 1; p <= 64; p++) {
        if (n % p) continue;
        uint32_t tq = n / p;
        if (tq > 40) continue;
        if (tq < 5) break;
        t2 = std::max<uint32_t>(2, (tq * (100 - sp) + 50) / 100);
        if (t2 + 3 > tq) return false;  // the driver requires tseg1 > 1 and tseg2 > 1
        t1 = tq - 1 - t2;
        sjw = std::min<uint32_t>(t2, 16);
        return true;
    }
    return false;
}

class XlBus : public Bus {
public:
    Port port = -1;
    Mask mask = 0;
    uint8_t ch = 1;
    bool fd = false;
    int64_t offset = 0;
    void* evt = nullptr;
    Sink sink;
    std::function<void(std::string)> log;
    std::thread th;
    std::atomic<bool> run{true};
    uint8_t lastBusStatus = 0;

    ~XlBus() override {
        run = false;
        if (th.joinable()) {
            SetEvent(evt);
            th.join();
        }
        if (port != -1) {
            g_api.DeactivateChannel(port, mask);
            g_api.ClosePort(port);
        }
    }

    bool send(const CanFrame& f, std::string& err) override {
        uint32_t id = f.id | (f.ext ? kExtId : 0);
        Status s;
        if (fd) {
            FdTxEvent e{};
            e.tag = kFdTxMsg;
            e.id = id;
            e.flags = (f.fd ? kFdEdl : 0) | (f.fd && f.brs ? kFdBrs : 0) | (f.rtr ? kFdRtr : 0);
            e.dlc = lenToDlc(f.len);
            memcpy(e.data, f.data, f.len);
            uint32_t sent = 0;
            s = g_api.CanTransmitEx(port, mask, 1, &sent, &e);
        } else {
            if (f.fd || f.len > 8) return err = "Channel is not configured for CAN FD", false;
            Event e{};
            e.tag = kTagTx;
            e.msg.id = id;
            e.msg.dlc = f.len;
            e.msg.flags = f.rtr ? kMsgRemote : 0;
            memcpy(e.msg.data, f.data, f.len);
            uint32_t n = 1;
            s = g_api.CanTransmit(port, mask, &n, &e);
        }
        if (s != kOk) return err = xlErr("Transmit failed", s), false;
        return true;
    }

    void chipState(uint8_t st) {
        if (st == lastBusStatus) return;
        lastBusStatus = st;
        if (log) log(strf("CAN%d: %s", ch, st & 1 ? "BUS OFF" : st & 2 ? "error passive" : st & 4 ? "error warning" : "error active"));
    }

    void loop() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        while (run) {
            WaitForSingleObject(evt, 100);
            while (run && (fd ? readFd() : readClassic())) {}
        }
    }
    bool readClassic() {
        Event e{};
        uint32_t n = 1;
        if (g_api.Receive(port, &n, &e) != kOk || !n) return false;
        bool rx = e.tag == kTagRx;
        if ((e.flags & kEventOverrun || (rx && e.msg.flags & kMsgOverrun)) && log) log(strf("CAN%d: receive queue overrun, frames were lost", ch));
        if (e.tag == kTagChipState) return chipState(e.chip.busStatus), true;
        if (!rx) return true;
        if (e.msg.flags & kMsgTxReq) return true;
        CanFrame f;
        f.t = e.time + offset;
        f.ch = ch;
        f.err = e.msg.flags & kMsgErr;
        f.tx = e.msg.flags & kMsgTxDone;
        f.rtr = e.msg.flags & kMsgRemote;
        if (!f.err) {
            f.ext = e.msg.id & kExtId;
            f.id = e.msg.id & 0x1FFFFFFF;
            f.len = (uint8_t)std::min<int>(e.msg.dlc, 8);
            if (!f.rtr) memcpy(f.data, e.msg.data, f.len);
        }
        sink(f);
        return true;
    }
    bool readFd() {
        FdRxEvent e{};
        e.size = sizeof e;
        if (g_api.CanReceive(port, &e) != kOk) return false;
        if (e.flagsChip & kFdOverflow && log) log(strf("CAN%d: receive queue overrun, frames were lost", ch));
        CanFrame f;
        f.t = e.time + offset;
        f.ch = ch;
        if (e.tag == kFdChipState) return chipState(e.chip.busStatus), true;
        if (e.tag == kFdRxErr || e.tag == kFdTxErr) {
            f.err = true;
            f.tx = e.tag == kFdTxErr;
        } else if (e.tag == kFdRxOk || e.tag == kFdTxOk) {
            f.tx = e.tag == kFdTxOk;
            f.ext = e.msg.id & kExtId;
            f.id = e.msg.id & 0x1FFFFFFF;
            f.fd = e.msg.flags & kFdEdl;
            f.brs = e.msg.flags & kFdBrs;
            f.esi = e.msg.flags & kFdEsi;
            f.rtr = e.msg.flags & kFdRtr;
            f.len = dlcToLen(e.msg.dlc);
            if (!f.fd && f.len > 8) f.len = 8;
            if (!f.rtr) memcpy(f.data, e.msg.data, f.len);
        } else return true;
        sink(f);
        return true;
    }
};

std::unique_ptr<Bus> openVectorBus(const ChannelCfg& c, uint8_t ch, Bus::Sink sink, std::function<void(std::string)> log, std::string& err) {
    std::vector<HwChannel> hw;
    if (!listVectorChannels(hw, err)) return nullptr;
    const HwChannel* sel = nullptr;
    for (auto& h : hw) if (h.can && (c.hw.empty() || h.name == c.hw)) { sel = &h; break; }
    if (!sel) return err = c.hw.empty() ? "No Vector CAN channel found" : "Vector channel not found: " + c.hw, nullptr;
    if (c.fd && !sel->fd) return err = sel->name + " does not support CAN FD", nullptr;
    if (c.fd && c.dataBitrate < c.bitrate) return err = "The data bitrate must not be lower than the arbitration bitrate", nullptr;

    auto b = std::make_unique<XlBus>();
    b->ch = ch;
    b->mask = sel->mask;
    b->fd = c.fd;
    b->sink = std::move(sink);
    b->log = log;
    Mask perm = b->mask;
    Status s = g_api.OpenPort(&b->port, "K-Bench", b->mask, &perm, c.fd ? kFdQueueMax : kQueueMax, c.fd ? kIfV4 : kIfV3, kBusCan);
    if (s != kOk) {
        b->port = -1;
        return err = xlErr("xlOpenPort", s), nullptr;
    }
    if (perm) {
        if (c.fd) {
            FdConf f{};
            f.abr = c.bitrate;
            f.dbr = c.dataBitrate;
            if (!timing(f.abr, c.samplePoint, f.tseg1A, f.tseg2A, f.sjwA) || !timing(f.dbr, c.samplePoint, f.tseg1D, f.tseg2D, f.sjwD))
                return err = "Bitrate is not possible with the 80 MHz CAN FD clock", nullptr;
            s = g_api.CanFdSetConfiguration(b->port, b->mask, &f);
        } else s = g_api.CanSetChannelBitrate(b->port, b->mask, c.bitrate);
        if (s != kOk) return err = xlErr("Setting the bitrate failed", s), nullptr;
        s = g_api.CanSetChannelOutput(b->port, b->mask, c.silent ? kOutSilent : kOutNormal);
        if (s != kOk) return err = xlErr("Setting the output mode failed", s), nullptr;
    } else if (log) log(strf("CAN%d: channel is in use by another application - its bitrate settings stay in effect", ch));
    if (!c.fd && perm) g_api.CanSetChannelMode(b->port, b->mask, 1, 0);  // Tx receipts on, Tx request echo off
    s = g_api.SetNotification(b->port, &b->evt, 1);
    if (s != kOk) return err = xlErr("xlSetNotification", s), nullptr;
    s = g_api.ActivateChannel(b->port, b->mask, kBusCan, kResetClock);
    if (s != kOk) return err = xlErr("xlActivateChannel", s), nullptr;
    uint64_t t = 0;
    if (g_api.GetSyncTime(b->port, &t) == kOk) b->offset = (int64_t)nowNs() - (int64_t)t;
    b->th = std::thread([p = b.get()] { p->loop(); });
    return b;
}

}  // namespace bb
