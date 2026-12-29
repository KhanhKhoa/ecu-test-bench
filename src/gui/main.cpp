#include "../capl/runtime.h"
#include "../core/flash.h"
#include "style.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <dwmapi.h>
#include <sstream>
#include <commdlg.h>
#include <d3d11.h>
#include <filesystem>
#include <shellapi.h>
#include <shobjidl.h>
#include <timeapi.h>

using namespace bb;
namespace fs = std::filesystem;

// ---------------------------------------------------------------- helpers
static HWND g_wnd;
static bool g_close = false;
static std::vector<std::string> g_dropped;
static std::string fileDialog(bool save, const wchar_t* filter, const wchar_t* ext, const wchar_t* name = L"") {
    wchar_t b[2048] = {};
    wcsncpy_s(b, name, _TRUNCATE);
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = g_wnd;
    o.lpstrFilter = filter;
    o.lpstrFile = b;
    o.nMaxFile = 2048;
    o.lpstrDefExt = ext;
    o.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)) ? narrow(b) : "";
}
static std::string folderDialog(const std::string& current) {
    std::string r;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
        IShellItem* it = nullptr;
        d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        d->SetTitle(L"Folder for reports and logs");
        if (!current.empty() && SUCCEEDED(SHCreateItemFromParsingName(widen(current).c_str(), nullptr, IID_PPV_ARGS(&it)))) d->SetFolder(it), it->Release();
        it = nullptr;
        wchar_t* p = nullptr;
        if (SUCCEEDED(d->Show(g_wnd)) && SUCCEEDED(d->GetResult(&it))) {
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) r = narrow(p), CoTaskMemFree(p);
            it->Release();
        }
        d->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return r;
}
static bool inputText(const char* label, std::string& s, float w = 0) {
    char b[1024];
    strncpy_s(b, s.c_str(), _TRUNCATE);
    if (w) ImGui::SetNextItemWidth(w * ui::scale);
    if (!ImGui::InputText(label, b, sizeof b)) return false;
    s = b;
    return true;
}
static bool hintText(const char* label, const char* hint, std::string& s, float w) {
    char b[1024];
    strncpy_s(b, s.c_str(), _TRUNCATE);
    if (w) ImGui::SetNextItemWidth(w * ui::scale);
    if (!ImGui::InputTextWithHint(label, hint, b, sizeof b)) return false;
    s = b;
    return true;
}
template <class T> static void inputHex(const char* label, T& v, float w = 110) {
    uint32_t x = v;
    ImGui::SetNextItemWidth(w * ui::scale);
    if (ImGui::InputScalar(label, ImGuiDataType_U32, &x, nullptr, nullptr, "%X", ImGuiInputTextFlags_CharsHexadecimal)) v = (T)x;
}
template <class T> static void inputDec(const char* label, T& v, float w = 110) {
    uint32_t x = v;
    ImGui::SetNextItemWidth(w * ui::scale);
    if (ImGui::InputScalar(label, ImGuiDataType_U32, &x)) v = (T)x;
}
static std::string baseName(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }

struct Log {
    std::mutex m;
    std::deque<std::string> l;
    void add(const std::string& s) {
        std::lock_guard g(m);
        if (l.size() >= 20000) l.pop_front();
        l.push_back(s);
    }
    void clear() { std::lock_guard g(m); l.clear(); }
    std::string text() { std::lock_guard g(m); std::string s; for (auto& x : l) s += x + "\r\n"; return s; }
    std::string last() { std::lock_guard g(m); return l.empty() ? "" : l.back(); }
    void draw(const char* id, ImVec2 size, const char* hint = "") {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::card);
        ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleColor();
        std::lock_guard g(m);
        if (l.empty()) ui::dimText(hint);
        ImGui::PushFont(ui::mono, 0);
        ImGuiListClipper c;
        c.Begin((int)l.size());
        while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
            const std::string& s = l[i];
            bool bad = s.find("FAIL") != std::string::npos || (s.find("rror") != std::string::npos && s.find("njected error") == std::string::npos) || s.find("< Negative") != std::string::npos || s.find("< No response (P2") != std::string::npos || s.find("< No final") != std::string::npos;
            bool good = s.find("PASS ") != std::string::npos || s.find(": passed") != std::string::npos || s.find("< Positive") != std::string::npos;
            if (bad) ImGui::PushStyleColor(ImGuiCol_Text, ui::red);
            else if (good) ImGui::PushStyleColor(ImGuiCol_Text, ui::green);
            ImGui::TextUnformatted(s.c_str());
            if (bad || good) ImGui::PopStyleColor();
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2) ImGui::SetScrollHereY(1);
        ImGui::PopFont();
        ImGui::EndChild();
    }
};

// ---------------------------------------------------------------- application state
struct TxRow {
    bool cyclic = false, ext = false, fd = false;
    uint32_t id = 0x200;
    int ch = 1, period = 100;
    std::string data = "01 00 00 00 00 00 00 00";
    bool open = false;  // signals are shown
    Clock::time_point next{};
    std::string err;
};

class App {
public:
    Config cfg;
    std::string cfgPath;
    Engine eng;
    Dbc dbc;
    Log log, scriptLog, udsLog, flashLog;
    std::string error;

    // trace
    std::mutex tm;
    std::deque<CanFrame> trace;
    uint64_t rxCount = 0, startNs = 0;
    bool paused = false, latest = false;
    std::string filter;
    int selected = -1;
    CanFrame selFrame;
    struct Latest { CanFrame f; uint64_t n = 0, dt = 0; };
    std::map<uint64_t, Latest> byId;

    // transmit (cyclic frames are sent from their own thread, independent of the display)
    std::mutex txm;
    std::vector<TxRow> tx{TxRow{}};
    std::thread txTh;
    std::atomic<bool> quit{false};

    // diagnostics
    std::shared_ptr<UdsClient> uds;
    std::atomic<bool> udsCancel{false}, udsBusy{false};
    std::thread udsTh;
    std::string udsReq = "22 F1 90";
    int secLevel = 1;
    std::mutex dm;
    std::vector<DoipEntity> doipFound;

    // CAPL
    capl::Program prog;
    std::vector<capl::Diagnostic> diags;
    bool compiled = false;
    std::vector<std::pair<std::string, bool>> tests;
    std::unique_ptr<capl::Runtime> rt;
    std::thread rtTh;
    std::atomic<bool> rtRunning{false};
    capl::Report report;
    // Files of the last run; written before rtRunning / frRunning become false.
    struct RunFiles { std::string base, report, any; std::unique_ptr<TrafficLog> log; } caplFiles, flashFiles;
    std::string scriptText;

    // Flash
    FlashPlan plan;
    bool planOk = false;
    std::string planErr;
    std::unique_ptr<FlashRunner> fr;  // kept after the run to show the result
    std::thread frTh;
    std::atomic<bool> frRunning{false};
    int shownStep = -1;

    // Ethernet
    std::unique_ptr<NetSocket> sock;
    bool ethTcp = false;
    std::string ethIp = "127.0.0.1", ethData = "01 02 03", ethErr;
    int ethPort = 30490, ethLocal = 0;

    std::vector<HwChannel> hw;
    std::string hwErr;

    App() {
        eng.log = [this](std::string s) { log.add(s); };
        eng.hub.subscribe([this](const CanFrame& f) {
            std::lock_guard l(tm);
            rxCount++;
            if (paused) return;
            if (trace.size() >= 500000) trace.pop_front();
            trace.push_back(f);
            auto& x = byId[(uint64_t)f.ch << 40 | (uint64_t)f.tx << 34 | (uint64_t)f.err << 33 | (uint64_t)f.ext << 32 | f.id];
            x.dt = x.n ? f.t - x.f.t : 0;
            x.f = f;
            x.n++;
        });
        txTh = std::thread([this] { txLoop(); });
        scanHw();
    }
    ~App() {
        stop();
        quit = true;
        txTh.join();
        if (udsTh.joinable()) udsTh.join();
    }

    void scanHw() { hwErr.clear(); listVectorChannels(hw, hwErr); }

    // --- application settings: theme and recently used configurations, per Windows user ---
    std::vector<std::string> recent;
    std::string demoPath, clean = cfg.text();  // clean: configuration as last loaded or saved
    bool dirty() const { return cfg.text() != clean; }
    static std::string settingsPath(const char* app = "K-Bench") {
        const wchar_t* a = _wgetenv(L"APPDATA");
        return a ? narrow(a) + "\\" + app + "\\settings.ini" : "";
    }
    static void setTheme(bool light) {
        ui::theme(light);
        BOOL dark = !light;
        DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    }
    void loadSettings() {
        DWORD light = 0, n = sizeof light;  // default: what Windows uses for apps
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
        std::string t, l;
        for (const char* app : {"K-Bench", "EcuPilot", "BusBench"}) if (readFile(settingsPath(app), t)) break;  // the last two are former names
        std::istringstream in(t);
        while (std::getline(in, l)) {
            l = trim(l);
            if (l.rfind("theme=", 0) == 0) light = l == "theme=light";
            else if (l.rfind("recent=", 0) == 0 && fs::exists(widen(l.substr(7)))) recent.push_back(l.substr(7));
        }
        setTheme(light != 0);
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        for (auto d = fs::path(exe).parent_path(); demoPath.empty(); d = d.parent_path()) {
            if (fs::exists(d / "examples" / "demo.bbcfg")) demoPath = narrow((d / "examples" / "demo.bbcfg").wstring());
            if (d == d.parent_path() || d == fs::path(exe).parent_path().parent_path()) break;
        }
    }
    void saveSettings() {
        std::string p = settingsPath(), t = std::string("theme=") + (ui::light ? "light" : "dark") + "\n";
        if (p.empty()) return;
        for (auto& r : recent) t += "recent=" + r + "\n";
        std::error_code ec;
        fs::create_directories(fs::path(widen(p)).parent_path(), ec);
        writeFile(p, t);
    }
    void remember(const std::string& path) {
        std::error_code ec;
        std::string p = narrow(fs::absolute(widen(path), ec).wstring());
        recent.erase(std::remove(recent.begin(), recent.end(), p), recent.end());
        recent.insert(recent.begin(), p);
        if (recent.size() > 6) recent.resize(6);
        saveSettings();
    }

    // --- configuration ---
    // Asks before unsaved changes are lost. Returns false if the user wants to stay.
    bool confirmDiscard() {
        if (!dirty()) return true;
        int r = MessageBoxW(g_wnd, L"Save the changes to the configuration?", L"K-Bench", MB_YESNOCANCEL | MB_ICONQUESTION);
        return r == IDNO || (r == IDYES && save(false));
    }
    bool confirmClose() {
        if (frRunning && MessageBoxW(g_wnd, L"A download is running. Closing aborts it and may leave the ECU without a valid application.\n\nClose anyway?", L"K-Bench", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return false;
        return confirmDiscard();
    }
    bool save(bool as) {
        std::string p = as || cfgPath.empty() ? fileDialog(true, L"K-Bench configuration\0*.bbcfg\0", L"bbcfg") : cfgPath;
        if (p.empty()) return false;
        if (!cfg.save(p)) return error = "Cannot write " + p, false;
        cfgPath = p;
        clean = cfg.text();
        remember(p);
        log.add("Configuration saved");
        return true;
    }
    void openDialog() {
        if (frRunning || !confirmDiscard()) return;
        auto p = fileDialog(false, L"K-Bench configuration\0*.bbcfg\0", L"bbcfg");
        if (!p.empty()) { error.clear(); open(p); }
    }
    void reset() {
        stop();
        cfg = {};
        cfgPath.clear();
        clean = cfg.text();
        error.clear();
        diags.clear();
        tests.clear();
        report = {};
        fr.reset();
        checkFlash();
        loadServices();
        reloadDbc();
    }
    void addDbc(const std::string& p) {
        Dbc t;
        if (t.load(p, error)) { cfg.dbc.push_back(p); reloadDbc(); }
    }
    capl::DiagDefs services;  // from the diagnostic services file, for the Diagnostics page
    void loadServices() {
        services = {};
        std::string e;
        if (!cfg.diagFile.empty() && !services.load(cfg.diagFile, e)) error = e;
    }
    // A file dropped onto the window goes where its type belongs.
    void drop(const std::string& p) {
        size_t dot = p.find_last_of('.');
        std::string e = dot == std::string::npos ? "" : p.substr(dot + 1);
        for (char& c : e) c = (char)tolower((unsigned char)c);
        if (frRunning) { error = "A download is running"; return; }
        if (e == "bbcfg") { if (confirmDiscard()) error.clear(), open(p); }
        else if (e == "can" || e == "cin") { cfg.script = p; compileScript(); page = Capl; }
        else if (e == "flash") { cfg.flashFile = p; fr.reset(); checkFlash(); page = Flash; }
        else if (e != "dbc" && e != "diag" && e != "dll") error = "Unknown file type: " + baseName(p);
        else if (eng.running()) error = "Stop the measurement first";
        else {
            if (e == "dbc") addDbc(p);
            else if (e == "diag") cfg.diagFile = p, loadServices();
            else cfg.seedKeyDll = p;
            page = Setup;
        }
    }
    void open(const std::string& path) {
        Config c;
        if (!c.load(path, error)) return;
        stop();
        c.resolvePaths(path);
        cfg = c;
        caplFiles = {};
        flashFiles = {};
        cfgPath = path;
        clean = cfg.text();
        remember(path);
        loadServices();
        diags.clear();
        tests.clear();
        report = {};
        reloadDbc();
        if (!cfg.script.empty()) compileScript();
        fr.reset();
        checkFlash();
    }
    void reloadDbc() {
        Dbc n;
        std::string e;
        for (auto& d : cfg.dbc) if (!n.load(d, e)) error = e;
        std::lock_guard l(txm);
        dbc = std::move(n);
        compiled = false;
    }

    // --- measurement ---
    void start() {
        error.clear();
        clearTrace();
        startNs = nowNs();
        if (!eng.start(cfg.ch, error)) return;
        log.add("Measurement started");
    }
    void stop() {
        stopFlash();
        stopScript();
        closeUds();
        if (eng.running()) { eng.stop(); log.add("Measurement stopped"); }
    }
    void clearTrace() {
        std::lock_guard l(tm);
        trace.clear();
        byId.clear();
        rxCount = 0;
        selected = -1;
    }

    void txLoop() {
        while (!quit) {
            auto wake = Clock::now() + std::chrono::milliseconds(5);
            {
                std::lock_guard l(txm);
                for (auto& r : tx) {
                    if (!r.cyclic || !eng.running()) continue;
                    auto now = Clock::now();
                    if (now >= r.next) {
                        r.next = r.next + std::chrono::milliseconds(std::max(r.period, 1)) < now ? now + std::chrono::milliseconds(std::max(r.period, 1)) : r.next + std::chrono::milliseconds(std::max(r.period, 1));
                        sendRow(r);
                        if (!r.err.empty()) r.cyclic = false;
                    }
                    wake = std::min(wake, r.next);
                }
            }
            std::this_thread::sleep_until(wake);
        }
    }
    void sendRow(TxRow& r) {
        Bytes d;
        r.err.clear();
        if (!parseHex(r.data, d) || d.size() > (r.fd ? 64u : 8u)) { r.err = r.fd ? "Data: 0 to 64 hex bytes" : "Data: 0 to 8 hex bytes"; return; }
        CanFrame f;
        f.id = r.id;
        f.ch = (uint8_t)r.ch;
        f.ext = r.ext;
        f.fd = f.brs = r.fd;
        f.len = r.fd ? dlcToLen(lenToDlc((uint8_t)d.size())) : (uint8_t)d.size();
        memcpy(f.data, d.data(), d.size());
        eng.send(f, r.err);
    }

    // --- diagnostics ---
    std::string askName, askReq;
    // What a request changes in the ECU, or nullptr if one click may send it.
    static const char* effect(const std::string& req) {
        Bytes b;
        if (!parseHex(req, b) || b.empty()) return nullptr;
        switch (b[0]) {
        case 0x11: return "This restarts the ECU.";
        case 0x14: return "This deletes the stored trouble codes.";
        case 0x2E: case 0x3D: return "This writes data to the ECU.";
        default: return nullptr;
        }
    }
    void closeUds() {
        udsCancel = true;
        if (udsTh.joinable()) udsTh.join();
        uds.reset();
        udsCancel = false;
    }
    bool ensureUds(std::string& e) {
        if (uds) return true;
        std::unique_ptr<UdsTransport> t;
        if (cfg.doip) t = makeDoipTransport(cfg.ip, e, &udsCancel);
        else if (!eng.running()) e = "Start the measurement first";
        else t = makeIsoTpTransport(eng, cfg.tp, &udsCancel);
        if (!t) return false;
        uds = std::make_shared<UdsClient>(std::move(t), cfg.timing);
        return true;
    }
    template <class F> void udsJob(F f) {
        if (udsBusy || frRunning) return;
        if (udsTh.joinable()) udsTh.join();
        udsBusy = true;
        udsTh = std::thread([this, f] {
            std::string e;
            if (ensureUds(e)) f();
            else udsLog.add("Error: " + e);
            udsBusy = false;
        });
    }
    UdsResponse ask(const Bytes& q) {
        udsLog.add(strf("> %s   ", sidName(q[0])) + hex(q));
        auto r = uds->request(q);
        udsLog.add("< " + r.describe() + strf("   (%.1f ms)", r.ms));
        for (auto& l : r.explain(q)) udsLog.add("    " + l);
        if (r.kind == UdsResponse::Error && cfg.doip) uds.reset();  // reconnect next time
        return r;
    }
    void request(const std::string& text) {
        Bytes q;
        if (!parseHex(text, q) || q.empty()) { udsLog.add("Error: invalid hex data: " + text); return; }
        if (!cfg.doip && !eng.running()) start();
        if (!cfg.doip && !eng.running()) return;
        udsJob([this, q] { ask(q); });
    }
    void unlock() {
        int lv = secLevel;
        std::string dll = cfg.seedKeyDll;
        udsJob([this, lv, dll] {
            auto r = ask({0x27, (uint8_t)lv});
            if (r.kind != UdsResponse::Positive || r.data.size() < 3) return;
            Bytes seed(r.data.begin() + 2, r.data.end()), key;
            if (std::all_of(seed.begin(), seed.end(), [](uint8_t b) { return !b; })) { udsLog.add("ECU is already unlocked"); return; }
            std::string e;
            if (!generateKey(dll, seed, lv, "", key, e)) { udsLog.add("Error: " + e); return; }
            Bytes q{0x27, (uint8_t)(lv + 1)};
            q.insert(q.end(), key.begin(), key.end());
            if (uds) ask(q);
        });
    }

    // --- CAPL ---
    void compileScript() {
        stopScript();
        compiled = false;
        diags.clear();
        std::string e;
        capl::DiagDefs defs;
        if (!readFile(cfg.script, scriptText)) { diags.push_back({cfg.script, 0, true, "Cannot open file"}); return; }
        if (!cfg.diagFile.empty() && !defs.load(cfg.diagFile, e)) { diags.push_back({cfg.diagFile, 0, true, e}); return; }
        compiled = capl::compile(cfg.script, dbc, defs, prog, diags);
        std::map<std::string, bool> old(tests.begin(), tests.end());
        tests.clear();
        if (compiled) for (auto& f : prog.func) if (f.isTest) tests.push_back({f.name, old.count(f.name) ? old[f.name] : true});
    }
    void runScript() {
        if (frRunning) return;
        compileScript();  // always run what is on disk
        if (!compiled) return;
        error.clear();
        if (!checkLogDir(cfg.logDir, error)) return;
        if (!eng.running()) start();
        if (!eng.running()) return;
        closeUds();  // the script uses its own diagnostic connection
        scriptLog.clear();
        report = {};
        rt = std::make_unique<capl::Runtime>(prog, eng, cfg);
        for (auto& t : tests) if (!t.second) rt->skip.push_back(t.first);
        rt->onWrite = [this](const std::string& s) { scriptLog.add(strf("%9.3f  ", rt->nowMs() / 1000) + s); };
        begin(caplFiles, cfg.script);
        rtRunning = true;
        rtTh = std::thread([this] {
            rt->run();
            auto r = rt->report();
            r.files = finish(caplFiles, scriptLog);
            if (!r.tests.empty()) store(caplFiles, scriptLog, r.html());
            savedIn(caplFiles, scriptLog);
            rtRunning = false;
        });
    }
    void begin(RunFiles& f, const std::string& source) {
        f = {};
        f.base = runBase(source, std::chrono::system_clock::now(), cfg.logDir);
        if (cfg.logTraffic) f.log = std::make_unique<TrafficLog>(eng, f.base + ".asc", f.base + ".pcap");
    }
    static std::vector<LogFile> finish(RunFiles& f, Log& l) {
        if (!f.log) return {};
        f.log->stop();
        if (!f.log->error.empty()) l.add("Error: " + f.log->error);
        auto v = f.log->files();
        f.log.reset();
        for (auto& x : v) l.add(x.label + ": " + baseName(x.path) + " (" + x.note + ")"), f.any = x.path;
        return v;
    }
    static void store(RunFiles& f, Log& l, const std::string& html) {
        std::string p = f.base + ".html";
        if (!writeFile(p, html)) { l.add("Error: Cannot write the report " + p); return; }
        l.add("Report: " + baseName(p));
        f.report = f.any = p;
    }
    static void savedIn(const RunFiles& f, Log& l) { if (!f.any.empty()) l.add("Saved in " + f.any.substr(0, f.any.find_last_of("\\/"))); }
    void resultButtons(const RunFiles& f, const std::string& source, bool running) {
        if (!running && !f.report.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Open report")) ShellExecuteW(g_wnd, L"open", widen(f.report).c_str(), nullptr, nullptr, SW_SHOW);
            ui::tip(f.report);
        }
        ImGui::SameLine();
        openLogsButton(logFolder(source, cfg.logDir), running ? "" : f.any);
    }
    // Opens the folder; the files of the last run are selected if they still exist.
    void openLogsButton(const std::string& dir, const std::string& file) {
        std::error_code ec;
        bool sel = !file.empty() && fs::exists(widen(file), ec);
        if (ImGui::Button(ICON_FOLDER "  Open logs")) {
            if (sel) ShellExecuteW(g_wnd, L"open", L"explorer.exe", (L"/select,\"" + widen(file) + L"\"").c_str(), nullptr, SW_SHOW);
            else {
                fs::create_directories(widen(dir), ec);
                if ((INT_PTR)ShellExecuteW(g_wnd, L"explore", widen(dir).c_str(), nullptr, nullptr, SW_SHOW) <= 32) error = "Cannot open the folder " + dir;
            }
        }
        ui::tip("Open the folder with the reports and the CAN / Ethernet logs\n" + (sel ? file : dir));
    }
    void stopScript() {
        if (rt) rt->stop();
        if (rtTh.joinable()) rtTh.join();
        if (rt) report = rt->report();
        rt.reset();
    }

    // --- flash ---
    void checkFlash() {
        planErr.clear();
        planOk = !cfg.flashFile.empty() && plan.load(cfg.flashFile, cfg.timing, planErr);
        if (!planOk) plan = {};
    }
    void startFlash() {
        if (frRunning || rtRunning) return;
        stopFlash();
        fr.reset();
        checkFlash();  // always use what is on disk
        if (!planOk) return;
        error.clear();
        if (!checkLogDir(cfg.logDir, error)) return;
        closeUds();    // the sequence uses its own diagnostic connection
        if (!cfg.doip && !eng.running()) start();
        if (!cfg.doip && !eng.running()) return;
        flashLog.clear();
        shownStep = -1;
        fr = std::make_unique<FlashRunner>(plan, eng, cfg);
        uint64_t t0 = nowNs();
        fr->onLog = [this, t0](const std::string& s) { flashLog.add(strf("%9.3f  ", (nowNs() - t0) / 1e9) + s); };
        begin(flashFiles, plan.path);
        frRunning = true;
        frTh = std::thread([this] {
            fr->run();
            auto r = fr->report();
            r.files = finish(flashFiles, flashLog);
            store(flashFiles, flashLog, r.html());
            savedIn(flashFiles, flashLog);
            frRunning = false;
        });
    }
    void stopFlash() {
        if (fr) fr->stop();
        if (frTh.joinable()) frTh.join();
    }

    // ------------------------------------------------------------ user interface
    enum Page { Setup, Trace, Transmit, Diagnostics, Flash, Capl, Ethernet, PageCount };
    static constexpr const char* kPages[PageCount] = {"Setup", "Trace", "Transmit", "Diagnostics", "Flash", "CAPL", "Ethernet"};
    int page = Setup;
    bool setupScrolls = false;
    void showPage(const std::string& n) { for (int i = 0; i < PageCount; i++) if (n == kPages[i]) page = i; }

    void draw() {
        if (rt) {
            report = rt->report(false);
            if (!rtRunning) stopScript();
        }
        auto& kio = ImGui::GetIO();
        // Tab, arrows and Space operate the controls, except while a script may wait for these keys
        if (rtRunning) kio.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        else kio.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        if (kio.KeyCtrl) for (int i = 0; i < PageCount; i++) if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i), false)) page = i;
        auto& io = ImGui::GetIO();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) openDialog();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) save(false);
        if (!rtRunning && ImGui::IsKeyPressed(ImGuiKey_F9, false)) toggleRun();  // a running script gets the key

        auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::PopStyleVar();
        sidebar();
        ImGui::SameLine(0, 0);
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * ui::scale, 16 * ui::scale));
        const auto& st = ImGui::GetStyle();
        float side = 22 * ui::scale, gap = st.ItemSpacing.y, foot = 30 * ui::scale + gap, bar = 0, wrap = 0;
        if (!error.empty()) {
            wrap = ImGui::GetContentRegionAvail().x - 2 * side - 2 * ImGui::GetFrameHeight() - 40 * ui::scale;
            bar = std::max(ImGui::GetFrameHeight(), ImGui::CalcTextSize(error.c_str(), nullptr, false, wrap).y + 2 * st.FramePadding.y) + 14 * ui::scale;
        }
        ImGui::BeginChild("content", ImVec2(0, -foot - (bar > 0 ? bar + gap : 0)), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
        ImGui::PopStyleVar();
        header();
        ImGui::PushID(page);
        switch (page) {
        case Setup: {  // only the cards scroll; the scrollbar uses the page margin, so that nothing shifts
            ImGui::BeginChild("cards", ImVec2(ImGui::GetContentRegionAvail().x + (setupScrolls ? st.ScrollbarSize : 0), 0), ImGuiChildFlags_NavFlattened);
            setup();
            setupScrolls = ImGui::GetScrollMaxY() > 0;
            ImGui::EndChild();
            break;
        }
        case Trace: traceTab(); break;
        case Transmit: transmit(); break;
        case Diagnostics: diagnostics(); break;
        case Flash: flashTab(); break;
        case Capl: capl(); break;
        case Ethernet: ethernet(); break;
        }
        ImGui::PopID();
        ImGui::EndChild();
        if (bar > 0) errorBar(side, bar, wrap);
        statusBar();
        ImGui::EndGroup();
        ImGui::End();
    }

    void errorBar(float side, float h, float wrap) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + side);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::fade(ui::red, 0.12f));
        ImGui::PushStyleColor(ImGuiCol_Border, ui::fade(ui::red, 0.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * ui::scale, 6 * ui::scale));
        ImGui::BeginChild("error", ImVec2(ImGui::GetContentRegionAvail().x - side, h), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ui::red, ICON_ERROR);
        ImGui::SameLine();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
        ImGui::TextUnformatted(error.c_str());
        ImGui::PopTextWrapPos();
        ui::right(ImGui::GetFrameHeight());
        if (ui::icon(ICON_CLOSE, "Dismiss")) error.clear();
        ImGui::EndChild();
    }

    void sidebar() {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::side);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * ui::scale, 16 * ui::scale));
        ImGui::BeginChild("nav", ImVec2(176 * ui::scale, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3 * ui::scale));
        ImGui::SetCursorPosX(10 * ui::scale);
        ui::logo(24);
        ImGui::SameLine(0, 9 * ui::scale);
        ImGui::PushFont(ui::bold, 19);
        ImGui::TextUnformatted("K-Bench");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 10 * ui::scale));
        static const char* icons[PageCount] = {ICON_SETUP, ICON_TRACE, ICON_SEND, ICON_DIAG, ICON_FLASH, ICON_CODE, ICON_NET};
        for (int i = 0; i < PageCount; i++) {
            if (ui::navItem(icons[i], kPages[i], page == i, (i == Flash && frRunning) || (i == Capl && rtRunning))) page = i;
            ui::tip(strf("Ctrl+%d", i + 1));
        }
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 50 * ui::scale);
        if (ui::navItem(ui::light ? ICON_DARK : ICON_LIGHT, ui::light ? "Dark theme" : "Light theme", false, false)) setTheme(!ui::light), saveSettings();
        ImGui::PopStyleVar();
        ImGui::EndChild();
    }

    void toggleRun() { eng.running() ? stop() : start(); }

    void header() {
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(ui::bold, 22);
        ImGui::TextUnformatted(kPages[page]);
        ImGui::PopFont();
        std::string name = ui::fit(cfgPath.empty() ? "New configuration" : baseName(cfgPath), 260 * ui::scale) + (dirty() ? " *" : "") + "   " ICON_DOWN "###cfg";
        float runW = 96;
        ui::right(ui::buttonW(name.c_str()) + runW * ui::scale + ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button(name.c_str())) ImGui::OpenPopup("cfgmenu");
        ui::tip(cfgPath.empty() ? "" : cfgPath + (dirty() ? "\nNot saved yet" : ""));
        configMenu();
        ImGui::SameLine();
        bool run = eng.running();
        if (run ? ImGui::Button(ICON_STOP "  Stop###run", ImVec2(runW * ui::scale, 0)) : ui::filled(ICON_PLAY "  Start###run", ui::rgb(ui::light ? 0x1F8A4C : 0x2B8A50), runW)) toggleRun();
        ui::tip(run ? "Leave the bus (F9)" : "Connect to the configured channels (F9)");
        ImGui::Dummy(ImVec2(0, 2 * ui::scale));
    }

    void configMenu() {
        if (!ImGui::BeginPopup("cfgmenu")) return;
        std::string load;
        ImGui::BeginDisabled(frRunning);  // opening a file would abort the download
        if (ImGui::MenuItem("New") && confirmDiscard()) reset();
        if (ImGui::MenuItem("Open...", "Ctrl+O")) openDialog();
        ImGui::EndDisabled();
        if (ImGui::MenuItem("Save", "Ctrl+S")) save(false);
        if (ImGui::MenuItem("Save as...")) save(true);
        ImGui::BeginDisabled(frRunning);
        if (!recent.empty()) {
            ImGui::Separator();
            for (auto& r : recent) {
                if (ImGui::MenuItem((baseName(r) + "##" + r).c_str())) load = r;
                ui::tip(r);
            }
        }
        if (!demoPath.empty()) {
            ImGui::Separator();
            if (ImGui::MenuItem("Open the demo")) load = demoPath;
            ui::tip("Simulated ECU, no hardware needed");
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
        if (!load.empty() && confirmDiscard()) { error.clear(); open(load); }
    }

    void statusBar() {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * ui::scale, 5 * ui::scale));
        ImGui::BeginChild("status", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        bool run = eng.running();
        auto p = ImGui::GetCursorScreenPos();
        float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 4 * ui::scale, p.y + h * 0.55f), 4 * ui::scale, ImGui::GetColorU32(run ? ui::green : ui::dim));
        ImGui::Dummy(ImVec2(10 * ui::scale, h));
        ImGui::SameLine();
        uint64_t n;
        { std::lock_guard l(tm); n = rxCount; }
        ui::dimText(run ? strf("Running, %llu frames", (unsigned long long)n) : "Stopped");
        std::string last = log.last();
        if (!last.empty()) {
            if (last.size() > 110) last = last.substr(0, 107) + "...";
            ui::right(ImGui::CalcTextSize(last.c_str()).x);
            ui::dimText(last);
            ui::tip("Click to see all messages");
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsItemClicked()) ImGui::OpenPopup("messages");
        }
        ImGui::SetNextWindowSize(ImVec2(720 * ui::scale, 300 * ui::scale));
        if (ImGui::BeginPopup("messages")) { log.draw("log", ImVec2(0, 0)); ImGui::EndPopup(); }
        ImGui::EndChild();
    }

    // --- setup ---
    void setup() {
        bool locked = eng.running() || frRunning;
        if (locked) ui::wrapped(ui::amber, frRunning ? "These settings are locked until the download has finished." : "Click Stop to change the channels, diagnostics and files.");
        ImGui::BeginDisabled(locked);
        ui::beginCard("CAN channels");
        ui::right(ui::buttonW(ICON_ADD "  Add channel") + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
        if (ui::icon(ICON_REFRESH, "Search for Vector hardware again")) scanHw();
        ImGui::SameLine();
        ImGui::BeginDisabled(cfg.ch.size() >= 16);
        if (ImGui::Button(ICON_ADD "  Add channel")) cfg.ch.push_back({});
        ImGui::EndDisabled();
        int del = -1;
        for (int i = 0; i < (int)cfg.ch.size(); i++) {
            ImGui::PushID(i);
            if (channelRow(i)) del = i;
            ImGui::PopID();
        }
        if (del >= 0) cfg.ch.erase(cfg.ch.begin() + del);
        size_t nc = std::count_if(hw.begin(), hw.end(), [](auto& h) { return h.can; });
        bool want = std::any_of(cfg.ch.begin(), cfg.ch.end(), [](auto& c) { return c.enabled && c.vector; });
        if (nc) ui::dimText(ui::count(nc, "Vector CAN channel") + " found");
        else if (want) ui::wrapped(ui::amber, !hwErr.empty() ? hwErr : "No Vector CAN channel found. Install Vector Driver Setup, connect the device and search again.");
        else {
            ui::dimText("No Vector device connected");
            ui::tip(!hwErr.empty() ? hwErr : "Install Vector Driver Setup, connect the device and search again.");
        }
        ui::endCard();

        ui::beginCard("Diagnostics");
        int d = cfg.doip;
        ui::label("Transport");
        if (ui::segmented("transport", {"UDS on CAN", "DoIP"}, d)) { cfg.doip = d; closeUds(); }
        if (!cfg.doip) {
            auto id = [&](const char* n, uint32_t& v) {
                inputHex(n, v);
                if (ImGui::IsItemDeactivatedAfterEdit() && v > 0x7FF) cfg.tp.ext = true;
            };
            ui::label("Request ID (hex)");
            id("##tx", cfg.tp.txId);
            ui::label("Response ID (hex)", 330);
            id("##rx", cfg.tp.rxId);
            if (advanced()) {
                ui::label("Functional ID (hex)");
                id("##func", cfg.tp.funcId);
                ui::label("Channel", 330);
                ImGui::SetNextItemWidth(110 * ui::scale);
                if (ui::beginCombo("##ch", strf("CAN%d", cfg.tp.ch).c_str())) {
                    for (int i = 1; i <= (int)cfg.ch.size(); i++) if (ImGui::Selectable(strf("CAN%d", i).c_str(), cfg.tp.ch == i)) cfg.tp.ch = (uint8_t)i;
                    ImGui::EndCombo();
                }
                ui::label("Padding byte (hex)");
                inputHex("##pad", cfg.tp.pad);
                ui::label("Frames", 330);
                ui::check("29-bit IDs", &cfg.tp.ext);
                ImGui::SameLine();
                ui::check("CAN FD", &cfg.tp.fd);
                timeouts();
            }
        } else {
            ui::label("ECU IP address");
            inputText("##ip", cfg.ip.ip, 160);
            ImGui::SameLine();
            ImGui::BeginDisabled(udsBusy);
            if (ImGui::Button("Find ECUs")) {
                if (udsTh.joinable()) udsTh.join();
                udsBusy = true;
                udsTh = std::thread([this] {
                    auto r = doipDiscover("", 1500);
                    log.add(r.empty() ? "No DoIP ECU answered" : ui::count(r.size(), "DoIP ECU") + " found");
                    std::lock_guard l(dm);
                    doipFound = r;
                    udsBusy = false;
                });
            }
            ImGui::EndDisabled();
            if (udsBusy) { ImGui::SameLine(); ui::dimText("Searching..."); }
            {
                std::lock_guard l(dm);
                for (auto& e : doipFound) if (ImGui::Selectable(strf("%s   0x%04X   VIN %s", e.ip.c_str(), e.address, e.vin.c_str()).c_str())) cfg.ip.ip = e.ip, cfg.ip.target = e.address;
            }
            ui::label("ECU address (hex)");
            inputHex("##target", cfg.ip.target);
            if (advanced()) {
                ui::label("Port");
                inputDec("##port", cfg.ip.port);
                ui::label("Tester address (hex)", 330);
                inputHex("##source", cfg.ip.source);
                ui::label("Functional addr. (hex)");
                inputHex("##funcaddr", cfg.ip.functional);
                timeouts();
            }
        }
        ui::endCard();

        ui::beginCard("Files");
        ImGui::SameLine(0, 12 * ui::scale);
        ui::dimText("Files can also be dropped onto this window.");
        del = -1;
        for (int i = 0; i < (int)cfg.dbc.size(); i++) {
            ImGui::PushID(i);
            std::string p = cfg.dbc[i];
            if (fileRow(i ? "" : "Databases (DBC)", p, kDbcFilter, L"dbc")) {
                if (p.empty()) del = i;
                else cfg.dbc[i] = p, reloadDbc();
            }
            ImGui::PopID();
        }
        if (del >= 0) { cfg.dbc.erase(cfg.dbc.begin() + del); reloadDbc(); }
        std::string add;
        if (fileRow(cfg.dbc.empty() ? "Databases (DBC)" : "##add", add, kDbcFilter, L"dbc", "Add a database...")) addDbc(add);
        if (fileRow("Diagnostic services", cfg.diagFile, kDiagFilter, L"diag")) loadServices();
        fileRow("Seed & key DLL", cfg.seedKeyDll, L"DLL (64-bit)\0*.dll\0", L"dll");
        ui::endCard();
        ImGui::EndDisabled();

        ui::beginCard("Reports and logs");  // applies to the next run, so it can be changed at any time
        ui::label("Traffic log");
        ui::check("Save the CAN and Ethernet traffic of every CAPL and flash run", &cfg.logTraffic);
        ui::tip("CAN as .asc, Ethernet as .pcap, in the log folder");
        logDirRow();
        ui::endCard();
    }
    static constexpr const wchar_t* kDbcFilter = L"CAN database\0*.dbc\0";
    static constexpr const wchar_t* kDiagFilter = L"Diagnostic services\0*.diag;*.txt\0";

    bool advanced() {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
        bool o = ImGui::TreeNodeEx("Advanced", ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanLabelWidth);
        ImGui::PopStyleColor();
        return o;
    }
    void timeouts() {
        ui::label("P2 timeout (ms)");
        inputDec("##p2", cfg.timing.p2);
        ui::label("P2* timeout (ms)", 330);
        inputDec("##p2ext", cfg.timing.p2ext);
    }
    // Returns true if the channel is to be removed.
    bool channelRow(int i) {
        auto& c = cfg.ch[i];
        bool del = false;
        ui::check(strf("CAN%d", i + 1).c_str(), &c.enabled);
        ImGui::BeginDisabled(!c.enabled);
        ImGui::SameLine(96 * ui::scale);
        std::string cur = !c.vector ? "Simulated ECU" : c.hw.empty() ? "First Vector channel" : c.hw;
        ImGui::SetNextItemWidth(300 * ui::scale);
        if (ui::beginCombo("##hw", cur.c_str())) {
            if (ImGui::Selectable("Simulated ECU", !c.vector)) c.vector = false;
            if (ImGui::Selectable("First Vector channel", c.vector && c.hw.empty())) c.vector = true, c.hw.clear();
            for (auto& h : hw) if (h.can && ImGui::Selectable((h.name + (h.fd ? "  [FD]" : "") + (h.onBus ? "  (in use)" : "")).c_str(), c.vector && c.hw == h.name)) c.vector = true, c.hw = h.name;
            ImGui::EndCombo();
        }
        auto rate = [](const char* id, const char* unit, uint32_t& v, std::initializer_list<uint32_t> list) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(128 * ui::scale);
            if (ui::beginCombo(id, strf("%u %s", v / 1000, unit).c_str())) {
                for (uint32_t r : list) if (ImGui::Selectable(strf("%u %s", r / 1000, unit).c_str(), r == v)) v = r;
                ImGui::EndCombo();
            }
        };
        rate("##rate", "kbit/s", c.bitrate, {125000, 250000, 500000, 1000000});
        ui::tip("Bitrate");
        ImGui::SameLine();
        ui::check("FD", &c.fd);
        if (c.fd) { rate("##data", "kbit/s", c.dataBitrate, {1000000, 2000000, 4000000, 5000000, 8000000}); ui::tip("Bitrate of the data phase"); }
        if (c.silent) { ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::TextColored(ui::amber, "listen only"); }
        ImGui::EndDisabled();
        ui::right(ImGui::GetFrameHeight());
        if (ui::icon(ICON_MORE, "More settings")) ImGui::OpenPopup("more");
        if (ImGui::BeginPopup("more")) {
            ui::check("Listen only", &c.silent);
            ui::tip("Receives without sending or acknowledging anything");
            if (c.fd) {
                inputDec("Sample point (%)", c.samplePoint, 60);
                c.samplePoint = std::clamp(c.samplePoint, 50u, 90u);
            }
            if (cfg.ch.size() > 1) { ImGui::Separator(); del = ImGui::MenuItem(ICON_DELETE "  Remove channel"); }
            ImGui::EndPopup();
        }
        return del;
    }
    // Shows the file name and opens the file dialog on click. Returns true if the path was changed or cleared.
    bool fileRow(const char* name, std::string& p, const wchar_t* filter, const wchar_t* ext, const char* hint = "Choose a file...") {
        ImGui::PushID(name);
        bool ch = false;
        ui::label(name[0] == '#' ? "" : name);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
        if (p.empty()) ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
        bool none = p.empty();
        if (ImGui::Button(((none ? hint : ui::fit(baseName(p), 306 * ui::scale)) + std::string("###f")).c_str(), ImVec2(330 * ui::scale, 0))) {
            auto n = fileDialog(false, filter, ext);
            if (!n.empty()) p = n, ch = true;
        }
        if (none) ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ui::tip(p);
        if (!none) { ImGui::SameLine(); if (ui::icon(ICON_CLOSE, "Remove")) p.clear(), ch = true; }
        ImGui::PopID();
        return ch;
    }

    void logDirRow() {
        bool none = cfg.logDir.empty();
        ui::label("Log folder");
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
        if (none) ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
        bool pick = ImGui::Button(((none ? "Next to the script or sequence" : ui::fit(cfg.logDir, 306 * ui::scale, true)) + std::string("###logdir")).c_str(), ImVec2(330 * ui::scale, 0));
        if (none) ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ui::tip(none ? "Reports and logs go to the folder \"reports\" next to the script or sequence.\nClick to choose one folder for all runs." : cfg.logDir + "\nReports and logs of all runs are saved here. Click to change.");
        if (pick) {
            std::string n = folderDialog(cfg.logDir), e;
            if (!n.empty()) {
                if (checkLogDir(n, e)) cfg.logDir = n;
                else error = e;
            }
        }
        if (none) return;
        ImGui::SameLine();
        if (ui::icon(ICON_CLOSE, "Back to the folder next to the script or sequence")) { cfg.logDir.clear(); return; }
        ImGui::SameLine();
        openLogsButton(cfg.logDir, "");
    }

    // --- trace ---
    bool match(const CanFrame& f, const DbcMessage* m) const {
        if (filter.empty()) return true;
        std::string s = strf("%X ", f.id) + (m ? m->name : "") + (f.tx ? " tx" : " rx"), k = filter;
        for (auto* p : {&s, &k}) for (char& c : *p) c = (char)tolower((unsigned char)c);
        return s.find(k) != std::string::npos;
    }
    void traceTab() {
        int mode = latest;
        if (ui::segmented("mode", {"All frames", "Latest per ID"}, mode)) latest = mode;
        ImGui::SameLine();
        hintText("##filter", "Filter: ID, name, rx, tx", filter, 220);
        if (paused) {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ui::amber, "Paused");
            ui::tip("New frames are not recorded until you continue");
        }
        bool none;
        { std::lock_guard l(tm); none = rxCount == 0; }
        ui::right(3 * ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().ItemSpacing.x);
        if (ui::icon(paused ? ICON_PLAY : ICON_PAUSE, paused ? "Continue recording" : "Pause recording")) { std::lock_guard l(tm); paused = !paused; }
        ImGui::SameLine();
        if (ui::icon(ICON_SAVE, "Save as ASC")) {
            auto p = fileDialog(true, L"ASC log\0*.asc\0", L"asc", L"trace.asc");
            if (!p.empty()) {
                std::vector<CanFrame> c;
                { std::lock_guard l(tm); c.assign(trace.begin(), trace.end()); }
                if (!writeFile(p, toAsc(c))) error = "Cannot write " + p;
            }
        }
        ImGui::SameLine();
        if (ui::icon(ICON_DELETE, "Clear")) clearTrace();
        if (none) {
            if (eng.running()) ui::empty("No frames yet", "Check the bitrate and the wiring if the bus should be active.");
            else if (ui::empty("Nothing recorded", "Start the measurement to see the bus traffic.", ICON_PLAY "  Start")) start();
            return;
        }

        bool detail = selected >= 0;
        if (ImGui::BeginTable("trace", latest ? 8 : 7, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_NoBordersInBody, ImVec2(0, detail ? ImGui::GetContentRegionAvail().y * 0.66f : 0))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Time (s)", ImGuiTableColumnFlags_WidthFixed, 105 * ui::scale);
            ImGui::TableSetupColumn("Ch", ImGuiTableColumnFlags_WidthFixed, 45 * ui::scale);
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 85 * ui::scale);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 160 * ui::scale);
            ImGui::TableSetupColumn("Dir", ImGuiTableColumnFlags_WidthFixed, 35 * ui::scale);
            ImGui::TableSetupColumn("Len", ImGuiTableColumnFlags_WidthFixed, 50 * ui::scale);
            if (latest) ImGui::TableSetupColumn("Count / cycle", ImGuiTableColumnFlags_WidthFixed, 150 * ui::scale);
            ImGui::TableSetupColumn("Data", ImGuiTableColumnFlags_WidthStretch);
            headers();
            ImGui::PushFont(ui::mono, 0);
            std::unique_lock l(tm);
            auto row = [&](int i, const CanFrame& f, const Latest* x) {
                auto* m = f.err ? nullptr : dbc.find(f.id, f.ext);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                bool sel = selected >= 0 && selFrame.t == f.t && selFrame.id == f.id && selFrame.tx == f.tx;
                ImGui::Selectable(strf("%.6f", (double)(int64_t)(f.t - startNs) / 1e9).c_str(), sel, ImGuiSelectableFlags_SpanAllColumns);
                // on press, not on release: the list may scroll in between
                if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(0)) selected = i, selFrame = f;
                ImGui::PopID();
                ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "%d", f.ch);
                ImGui::TableNextColumn();
                if (f.err) ImGui::TextColored(ui::red, "Error");
                else ImGui::Text("%X%s", f.id, f.ext ? "x" : "");
                ImGui::TableNextColumn(); if (m) ImGui::TextUnformatted(m->name.c_str());
                ImGui::TableNextColumn(); ImGui::TextColored(f.tx ? ui::amber : ui::dim, f.tx ? "Tx" : "Rx");
                ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "%d%s", f.len, f.fd ? " FD" : "");
                if (x) { ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "%llu / %.1f ms", (unsigned long long)x->n, x->dt / 1e6); }
                ImGui::TableNextColumn(); ImGui::TextUnformatted(f.rtr ? "Remote frame" : hex(f.data, f.len).c_str());
            };
            if (latest) {
                int i = 0;
                for (auto& [k, x] : byId) if (match(x.f, dbc.find(x.f.id, x.f.ext))) row(i++, x.f, &x);
            } else if (filter.empty()) {
                ImGuiListClipper c;
                c.Begin((int)trace.size());
                while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) row(i, trace[i], nullptr);
            } else {
                // the last matches only, so that filtering a full buffer stays fast
                std::vector<int> hit;
                int lim = std::max<int>(0, (int)trace.size() - 100000);
                for (int i = (int)trace.size(); i-- > lim && hit.size() < 5000;) if (match(trace[i], dbc.find(trace[i].id, trace[i].ext))) hit.push_back(i);
                std::reverse(hit.begin(), hit.end());
                ImGuiListClipper c;
                c.Begin((int)hit.size());
                while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) row(hit[i], trace[hit[i]], nullptr);
            }
            if (!latest && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2) ImGui::SetScrollHereY(1);
            if (latest && selected >= 0) for (auto& [k, x] : byId) if (x.f.id == selFrame.id && x.f.ext == selFrame.ext && x.f.tx == selFrame.tx && x.f.ch == selFrame.ch) selFrame = x.f;
            l.unlock();
            ImGui::PopFont();
            ImGui::EndTable();
        }
        if (!detail) return;
        auto* m = dbc.find(selFrame.id, selFrame.ext);
        ImGui::Separator();
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(ui::bold, 0);
        ImGui::Text("%s  %X", m ? m->name.c_str() : "Frame", selFrame.id);
        ImGui::PopFont();
        ui::right(ImGui::GetFrameHeight());
        if (ui::icon(ICON_CLOSE, "Close the details")) selected = -1;
        if (!m) { ui::dimText("This frame is not described in the loaded DBC files."); return; }
        if (ImGui::BeginTable("sig", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg)) {
            for (auto& s : m->sig) {
                if (!m->present(s, selFrame.data, selFrame.len)) continue;
                int64_t raw = s.raw(selFrame.data, selFrame.len);
                auto v = s.values.find(raw);
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(s.name.c_str());
                ImGui::TableNextColumn(); ImGui::Text("%g %s %s", s.phys(selFrame.data, selFrame.len), s.unit.c_str(), v == s.values.end() ? "" : ("(" + v->second + ")").c_str());
                ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "raw 0x%llX", (unsigned long long)raw & (s.len == 64 ? ~0ull : (1ull << s.len) - 1));
            }
            ImGui::EndTable();
        }
    }
    static void headers() {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
        ImGui::TableHeadersRow();
        ImGui::PopStyleColor();
    }

    // --- transmit ---
    void transmit() {
        if (ImGui::Button(ICON_ADD "  Add frame")) { std::lock_guard l(txm); tx.push_back({}); }
        if (!dbc.msg.empty()) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(190 * ui::scale);
            if (ui::beginCombo("##dbc", "Add from database")) {
                for (auto& m : dbc.msg) {
                    if (!ImGui::Selectable(strf("%s  (%X)", m.name.c_str(), m.id).c_str())) continue;
                    TxRow r;
                    r.id = m.id;
                    r.ext = m.ext;
                    r.fd = m.len > 8;
                    r.open = true;
                    r.data = hex(Bytes(m.len, 0));
                    std::lock_guard l(txm);
                    tx.push_back(r);
                }
                ImGui::EndCombo();
            }
        }
        if (tx.empty()) { ui::empty("No frames", "Add a frame to send it once or cyclically."); return; }
        int del = -1, send = -1;
        bool arm = false;
        std::unique_lock l(txm);
        if (ImGui::BeginTable("tx", 7, ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("ID (hex)", ImGuiTableColumnFlags_WidthFixed, 95 * ui::scale);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 135 * ui::scale);
            ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, 85 * ui::scale);
            ImGui::TableSetupColumn("Data (hex)", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Repeat (ms)", ImGuiTableColumnFlags_WidthFixed, 105 * ui::scale);
            ImGui::TableSetupColumn("##send", ImGuiTableColumnFlags_WidthFixed, 80 * ui::scale);
            ImGui::TableSetupColumn("##del", ImGuiTableColumnFlags_WidthFixed, 30 * ui::scale);
            headers();
            for (int i = 0; i < (int)tx.size(); i++) {
                auto& r = tx[i];
                auto* m = dbc.find(r.id, r.ext);
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                inputHex("##id", r.id, 95);
                ImGui::TableNextColumn();
                static const char* types[] = {"CAN", "CAN, 29-bit", "CAN FD", "CAN FD, 29-bit"};
                int t = r.ext + 2 * r.fd;
                ImGui::SetNextItemWidth(-1);
                if (ui::beginCombo("##type", types[t])) {
                    for (int k = 0; k < 4; k++) if (ImGui::Selectable(types[k], k == t)) r.ext = k & 1, r.fd = k > 1;
                    ImGui::EndCombo();
                }
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1);
                if (ui::beginCombo("##ch", strf("CAN%d", r.ch).c_str())) {
                    for (int k = 1; k <= (int)cfg.ch.size(); k++) if (ImGui::Selectable(strf("CAN%d", k).c_str(), r.ch == k)) r.ch = k;
                    ImGui::EndCombo();
                }
                ImGui::TableNextColumn();
                ImGui::PushFont(ui::mono, 0);
                ImGui::SetNextItemWidth(-1);
                inputText("##data", r.data);
                ImGui::PopFont();
                if (!r.err.empty()) ui::wrapped(ui::red, r.err);
                if (m) signals(r, *m);
                ImGui::TableNextColumn();
                if (ui::check("##cyc", &r.cyclic) && r.cyclic) r.next = Clock::now(), arm = true;
                ui::tip("Send repeatedly");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-1);
                ImGui::InputInt("##ms", &r.period, 0);
                r.period = std::clamp(r.period, 1, 3600000);
                ImGui::TableNextColumn();
                if (ImGui::Button("Send", ImVec2(-1, 0))) send = i;
                ImGui::TableNextColumn();
                if (ui::icon(ICON_DELETE, "Remove")) del = i;
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (send >= 0 || arm) {
            if (!eng.running()) { l.unlock(); start(); l.lock(); }
            if (send >= 0 && eng.running()) sendRow(tx[send]);
        }
        if (del >= 0) tx.erase(tx.begin() + del);
    }
    void signals(TxRow& r, const DbcMessage& m) {
        ImGui::SetNextItemOpen(r.open, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
        bool o = ImGui::TreeNodeEx("sig", ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanLabelWidth, "%s, %zu signals", m.name.c_str(), m.sig.size());
        if (ImGui::IsItemToggledOpen()) r.open = !r.open;
        ImGui::PopStyleColor();
        Bytes d;
        if (!o || !parseHex(r.data, d)) return;
        d.resize(m.len);
        for (auto& s : m.sig) {
            double v = s.phys(d.data(), d.size());
            ImGui::SetNextItemWidth(130 * ui::scale);
            if (ImGui::InputDouble((s.name + (s.unit.empty() ? "" : " [" + s.unit + "]")).c_str(), &v, 0, 0, "%.6g")) {
                s.setPhys(d.data(), d.size(), v);
                r.data = hex(d);
            }
        }
    }

    // --- diagnostics ---
    void diagnostics() {
        bool off = udsBusy || rtRunning || frRunning;
        if (rtRunning) ui::wrapped(ui::amber, "The CAPL script is using the diagnostic connection.");
        if (frRunning) ui::wrapped(ui::amber, "The download sequence is using the diagnostic connection.");
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::card);
        ImGui::BeginChild("services", ImVec2(225 * ui::scale, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
        ImGui::PopStyleColor();
        ImGui::BeginDisabled(off);
        bool confirm = false;
        auto item = [&](const std::string& n, const std::string& bytes) {
            if (ImGui::Selectable(n.c_str())) {
                if (effect(bytes)) askName = n, askReq = bytes, confirm = true;
                else udsReq = bytes, request(bytes);
            }
            ui::tip("Send " + bytes);
        };
        ui::dimText("Click to send");
        struct Q { const char* n; const char* r; };
        static const Q qs[] = {{"Default session", "10 01"}, {"Programming session", "10 02"}, {"Extended session", "10 03"}, {"Hard reset", "11 01"}, {"Read VIN", "22 F1 90"}, {"Read DTCs", "19 02 FF"}, {"Clear DTCs", "14 FF FF FF"}};
        for (auto& q : qs) item(q.n, q.r);
        if (!services.req.empty()) {
            ImGui::Separator();
            ui::dimText(baseName(cfg.diagFile));
            for (auto& [n, b] : services.req) item(n, hex(b));
        }
        ImGui::EndDisabled();
        if (confirm) ImGui::OpenPopup("confirm");
        if (ImGui::BeginPopup("confirm")) {
            const char* what = effect(askReq);
            ImGui::PushFont(ui::bold, 0);
            ImGui::TextUnformatted(askName.c_str());
            ImGui::PopFont();
            ImGui::TextUnformatted(what ? what : "");
            ui::dimText("Request: " + ui::fit(askReq, 360 * ui::scale));
            ImGui::BeginDisabled(off);
            if (ui::primary("Send", 90)) { udsReq = askReq; request(askReq); ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(90 * ui::scale, 0))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::BeginDisabled(off);
        float w = 90 * ui::scale;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - w - ImGui::GetStyle().ItemSpacing.x);
        char b[8192];
        strncpy_s(b, udsReq.c_str(), _TRUNCATE);
        ImGui::PushFont(ui::mono, 0);
        bool go = ImGui::InputTextWithHint("##req", "Request in hex, e.g. 22 F1 90", b, sizeof b, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopFont();
        udsReq = b;
        ImGui::SameLine();
        go |= ui::primary("Send", 90);
        if (go) request(udsReq);
        bool tp = !udsBusy && uds && uds->testerPresentOn();
        if (ui::check("Tester present", &tp)) udsJob([this, tp] { uds->testerPresent(tp); });
        ui::tip("Sends 3E 80 every 2 s to keep the session active");
        if (!cfg.seedKeyDll.empty()) {
            ImGui::SameLine(0, 24 * ui::scale);
            if (ImGui::Button("Unlock")) unlock();
            ui::tip("SecurityAccess with the seed & key DLL");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(125 * ui::scale);
            ImGui::InputInt("Level", &secLevel, 2);
            secLevel = std::clamp(secLevel | 1, 1, 0x7D);
        }
        ImGui::EndDisabled();
        logButtons(udsLog, L"diagnostics.txt");
        udsLog.draw("uds", ImVec2(0, 0), "Click a service on the left or enter a request. Requests and responses appear here.");
        ImGui::EndGroup();
    }
    // Copy, save, clear: right-aligned on the current line.
    void logButtons(Log& l, const wchar_t* name) {
        ui::right(3 * ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().ItemSpacing.x);
        if (ui::icon(ICON_COPY, "Copy the log")) ImGui::SetClipboardText(l.text().c_str());
        ImGui::SameLine();
        if (ui::icon(ICON_SAVE, "Save the log")) {
            auto p = fileDialog(true, L"Text\0*.txt\0", L"txt", name);
            if (!p.empty() && !writeFile(p, l.text())) error = "Cannot write " + p;
        }
        ImGui::SameLine();
        if (ui::icon(ICON_DELETE, "Clear the log")) l.clear();
    }
    static void edit(const std::string& p) { ShellExecuteW(g_wnd, L"open", L"notepad.exe", (L"\"" + widen(p) + L"\"").c_str(), nullptr, SW_SHOW); }

    // --- flash ---
    void openFlash() {
        auto p = fileDialog(false, L"Download sequence\0*.flash;*.txt\0", L"flash");
        if (!p.empty()) { cfg.flashFile = p; fr.reset(); checkFlash(); }
    }
    void flashTab() {
        if (cfg.flashFile.empty()) {
            if (ui::empty("No download sequence", "Open a .flash file. It lists the services to send and the HEX, S19 or BIN files.", ICON_FOLDER "  Open sequence")) openFlash();
            return;
        }
        if (frRunning) { if (ui::danger(ICON_STOP "  Abort###go", 150) && fr) fr->stop(); }
        else {
            ImGui::BeginDisabled(rtRunning);
            if (ui::primary(ICON_FLASH "  Start download###go", 150)) startFlash();
            ImGui::EndDisabled();
            if (rtRunning) ui::tip("Stop the CAPL script first, it uses the diagnostic connection");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(frRunning);
        if (ImGui::Button((ui::fit(baseName(cfg.flashFile), 180 * ui::scale) + "###file").c_str())) openFlash();
        ui::tip(cfg.flashFile + "\nClick to open another sequence");
        ImGui::SameLine();
        if (ui::icon(ICON_CHECK, "Check the sequence and its files again, send nothing")) { fr.reset(); checkFlash(); }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ui::icon(ICON_EDIT, "Edit in Notepad")) edit(cfg.flashFile);
        resultButtons(flashFiles, cfg.flashFile, frRunning);
        std::string via = cfg.doip ? "via DoIP, " + cfg.ip.ip : strf("via CAN%d, 0x%X / 0x%X", cfg.tp.ch, cfg.tp.txId, cfg.tp.rxId);
        if (!planErr.empty()) ui::wrapped(ui::red, planErr);
        const FlashPlan& p = fr ? fr->plan : plan;
        if (p.steps.empty()) return;
        size_t sent = fr ? fr->sent.load() : 0;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::border);
        if (p.bytes) ImGui::ProgressBar((float)((double)sent / p.bytes), ImVec2(-1, 6 * ui::scale), "");
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        int cur = fr ? fr->current.load() : -1;
        if (fr && !frRunning) ImGui::TextColored(fr->failed ? ui::red : ui::green, "%s", fr->failed ? strf(ICON_ERROR "  Failed at step %d, see the log", cur + 1).c_str() : ICON_OK "  Sequence finished, every step passed");
        else ui::dimText(fr ? strf("Step %d of %zu ", std::min(cur + 1, (int)p.steps.size()), p.steps.size()) + via : "Ready, " + ui::count(p.steps.size(), "step") + " " + via);
        std::string files;
        for (auto& f : p.files) files += (files.empty() ? "" : "\n") + f;
        std::string amount = strf("%zu / %zu bytes, ", sent, p.bytes) + ui::count(p.files.size(), "file");
        ui::right(ImGui::CalcTextSize(amount.c_str()).x);
        ui::dimText(amount);
        ui::tip(files);

        if (ImGui::BeginTable("steps", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_NoClip, ImVec2(0, ImGui::GetContentRegionAvail().y * (flashLog.last().empty() ? 1.f : 0.52f)))) {
            ImGui::TableSetupColumn("ok", ImGuiTableColumnFlags_WidthFixed, 22 * ui::scale);
            ImGui::TableSetupColumn("n", ImGuiTableColumnFlags_WidthFixed, 26 * ui::scale);
            ImGui::TableSetupColumn("step", ImGuiTableColumnFlags_WidthStretch);
            for (int i = 0; i < (int)p.steps.size(); i++) {
                if (auto& t = p.steps[i].title; !t.empty() && (!i || t != p.steps[i - 1].title)) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(1);
                    ImGui::PushFont(ui::bold, 0);
                    ImGui::TextUnformatted(t.c_str());
                    ImGui::PopFont();
                }
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (i < cur) ImGui::TextColored(ui::green, ICON_OK);
                else if (i == cur && frRunning) ImGui::TextColored(ui::accent, ICON_PLAY);
                else if (i == cur && fr->failed) ImGui::TextColored(ui::red, ICON_ERROR);
                if (i == cur && cur != shownStep) { ImGui::SetScrollHereY(0.5f); shownStep = cur; }
                ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "%d", i + 1);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(p.steps[i].describe(false).c_str());
            }
            ImGui::EndTable();
        }
        if (flashLog.last().empty()) return;
        ImGui::AlignTextToFramePadding();
        ui::dimText("Log");
        logButtons(flashLog, L"flash_log.txt");
        flashLog.draw("flash", ImVec2(0, 0));
    }

    // --- CAPL ---
    void openScript() {
        auto p = fileDialog(false, L"CAPL\0*.can;*.cin\0", L"can");
        if (!p.empty()) { cfg.script = p; compileScript(); }
    }
    void capl() {
        if (cfg.script.empty()) {
            if (ui::empty("No script", "Open a CAPL file (.can) to run a simulation or a test module.", ICON_FOLDER "  Open script")) openScript();
            return;
        }
        if (rtRunning) { if (ui::danger(ICON_STOP "  Stop script###run", 125)) stopScript(); }
        else {
            ImGui::BeginDisabled(frRunning);
            if (ui::primary(ICON_PLAY "  Run###run", 125)) runScript();
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(rtRunning);
        if (ImGui::Button((ui::fit(baseName(cfg.script), 180 * ui::scale) + "###file").c_str())) openScript();
        ui::tip(cfg.script + "\nClick to open another script");
        ImGui::SameLine();
        if (ui::icon(ICON_CHECK, "Compile only")) compileScript();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ui::icon(ICON_EDIT, "Edit in Notepad")) edit(cfg.script);
        resultButtons(caplFiles, cfg.script, rtRunning);
        if (!report.tests.empty() && !rtRunning) {
            ImGui::SameLine();
            if (ImGui::Button("Export...")) saveReportAs();
            ui::tip("Save the report as HTML or JUnit XML");
        }
        using V = capl::TestResult;
        for (auto& d : diags) ui::wrapped(d.error ? ui::red : ui::amber, baseName(d.file) + (d.line ? strf("(%d): ", d.line) : ": ") + d.text);

        if (!tests.empty()) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::card);
            ImGui::BeginChild("tests", ImVec2(290 * ui::scale, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX | ImGuiChildFlags_NavFlattened);
            ImGui::PopStyleColor();
            ImGui::BeginDisabled(rtRunning);
            bool all = std::all_of(tests.begin(), tests.end(), [](auto& t) { return t.second; }), was = all;
            ImGui::PushStyleColor(ImGuiCol_Text, ui::dim);
            if (ui::check((ui::count(tests.size(), "test case") + "##all").c_str(), &all)) for (auto& t : tests) t.second = !was;
            ImGui::PopStyleColor();
            ImGui::Separator();
            for (auto& t : tests) {
                ui::check(t.first.c_str(), &t.second);
                for (auto r = report.tests.rbegin(); r != report.tests.rend(); ++r) if (r->name == t.first) {
                    const char* ic = r->verdict == V::Passed ? ICON_OK : r->verdict == V::Failed ? ICON_ERROR : r->verdict == V::Running ? ICON_PLAY : "-";
                    ui::right(ImGui::CalcTextSize(ic).x);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(r->verdict == V::Passed ? ui::green : r->verdict == V::Failed ? ui::red : r->verdict == V::Running ? ui::accent : ui::dim, "%s", ic);
                    break;
                }
            }
            ImGui::EndDisabled();
            ImGui::EndChild();
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        if (!report.tests.empty()) {
            int f = report.count(V::Failed);
            ImGui::TextColored(f ? ui::red : ui::green, "%d passed, %d failed, %d skipped", report.count(V::Passed), f, report.count(V::Skipped));
        } else if (compiled) ui::dimText(rtRunning ? "Keys pressed here reach 'on key'" : "Compiled");
        else ImGui::TextColored(ui::red, "Not compiled");
        logButtons(scriptLog, L"capl_log.txt");
        scriptLog.draw("out", ImVec2(0, 0), "Click Run to start the script. Its output appears here.");
        ImGui::EndGroup();
        // "on key" handlers: only while no input field is active
        if (rt && rtRunning && !ImGui::GetIO().WantTextInput) {
            for (ImWchar c : ImGui::GetIO().InputQueueCharacters) if (c < 256) rt->key(c);
            for (int k = 0; k < 12; k++) if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_F1 + k), false)) rt->key(0x170 + k);
        }
    }
    void saveReportAs() {
        auto p = fileDialog(true, L"HTML report\0*.html\0JUnit XML\0*.xml\0", L"html", L"report.html");
        if (p.empty()) return;
        bool xml = p.size() > 4 && p.substr(p.size() - 4) == ".xml";
        if (!writeFile(p, xml ? report.junit() : report.html())) error = "Cannot write " + p;
        else if (!xml) ShellExecuteW(g_wnd, L"open", widen(p).c_str(), nullptr, nullptr, SW_SHOW);
    }

    // --- Ethernet ---
    void ethernet() {
        if (sock && !sock->alive()) { sock.reset(); ethErr = "Connection closed by the other side"; }
        ImGui::BeginDisabled(sock != nullptr);
        int k = ethTcp;
        if (ui::segmented("proto", {"UDP", "TCP client"}, k)) ethTcp = k;
        ImGui::SameLine();
        hintText("##ip", "IP address", ethIp, 140);
        ui::tip("IP address of the other side");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ui::dimText("Port");
        ImGui::SameLine();
        inputDec("##port", ethPort, 75);
        ui::tip("Port of the other side");
        if (!ethTcp) {
            ImGui::SameLine();
            ui::dimText("Local port");
            ImGui::SameLine();
            inputDec("##local", ethLocal, 75);
            ui::tip("0 = any free port");
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (sock ? ImGui::Button("Close###open", ImVec2(80 * ui::scale, 0)) : ui::primary("Open###open", 80)) {
            ethErr.clear();
            if (sock) sock.reset();
            else sock = ethTcp ? NetSocket::tcp(ethIp, (uint16_t)ethPort, {}, ethErr) : NetSocket::udp("", (uint16_t)ethLocal, {}, ethErr);
        }
        auto& mon = ethMonitor();
        ui::right(ImGui::GetFrameHeight());
        if (ui::icon(ICON_DELETE, "Clear")) { std::lock_guard l(mon.m); mon.q.clear(); }
        if (sock) {
            ImGui::PushFont(ui::mono, 0);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 80 * ui::scale - ImGui::GetStyle().ItemSpacing.x);
            hintText("##data", "Data in hex", ethData, 0);
            ImGui::PopFont();
            ImGui::SameLine();
            if (ui::primary("Send", 80)) {
                Bytes d;
                ethErr.clear();
                if (!parseHex(ethData, d)) ethErr = "Invalid hex data";
                else sock->sendTo(ethIp, (uint16_t)ethPort, d, ethErr);
            }
        }
        if (!ethErr.empty()) ui::wrapped(ui::red, ethErr);
        std::lock_guard l(mon.m);
        if (mon.q.empty()) { ui::empty("No traffic", "Open a connection above, or send a diagnostic request over DoIP. Only the traffic of this tool is shown."); return; }
        if (ImGui::BeginTable("eth", 6, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Time (s)", ImGuiTableColumnFlags_WidthFixed, 105 * ui::scale);
            ImGui::TableSetupColumn("Protocol", ImGuiTableColumnFlags_WidthFixed, 70 * ui::scale);
            ImGui::TableSetupColumn("Dir", ImGuiTableColumnFlags_WidthFixed, 35 * ui::scale);
            ImGui::TableSetupColumn("Peer", ImGuiTableColumnFlags_WidthFixed, 170 * ui::scale);
            ImGui::TableSetupColumn("Len", ImGuiTableColumnFlags_WidthFixed, 60 * ui::scale);
            ImGui::TableSetupColumn("Data", ImGuiTableColumnFlags_WidthStretch);
            headers();
            ImGui::PushFont(ui::mono, 0);
            ImGuiListClipper c;
            c.Begin((int)mon.q.size());
            while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
                auto& e = mon.q[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%.6f", e.t / 1e9);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(e.proto.c_str());
                ImGui::TableNextColumn(); ImGui::TextColored(e.tx ? ui::amber : ui::dim, e.tx ? "Tx" : "Rx");
                ImGui::TableNextColumn(); ImGui::TextUnformatted(e.peer.c_str());
                ImGui::TableNextColumn(); ImGui::TextColored(ui::dim, "%zu", e.data.size());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(hex(e.data.data(), std::min<size_t>(e.data.size(), 256)).c_str());
            }
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2) ImGui::SetScrollHereY(1);
            ImGui::PopFont();
            ImGui::EndTable();
        }
    }
};

// ---------------------------------------------------------------- window and rendering
static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static IDXGISwapChain* g_sc;
static ID3D11RenderTargetView* g_rtv;
static UINT g_w, g_h;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static void makeRtv() {
    ID3D11Texture2D* t = nullptr;
    g_sc->GetBuffer(0, IID_PPV_ARGS(&t));
    if (t) { g_dev->CreateRenderTargetView(t, nullptr, &g_rtv); t->Release(); }
}
static LRESULT WINAPI wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    if (m == WM_SIZE && w != SIZE_MINIMIZED) { g_w = LOWORD(l); g_h = HIWORD(l); return 0; }
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_KEYMENU) return 0;
    if (m == WM_CLOSE) { g_close = true; return 0; }
    if (m == WM_GETMINMAXINFO) { ((MINMAXINFO*)l)->ptMinTrackSize = {(LONG)(940 * ui::scale), (LONG)(560 * ui::scale)}; return 0; }
    if (m == WM_DROPFILES) {
        wchar_t b[2048];
        for (UINT i = 0, n = DragQueryFileW((HDROP)w, 0xFFFFFFFF, nullptr, 0); i < n; i++) if (DragQueryFileW((HDROP)w, i, b, 2048)) g_dropped.push_back(narrow(b));
        DragFinish((HDROP)w);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    ImGui_ImplWin32_EnableDpiAwareness();
    timeBeginPeriod(1);
    WNDCLASSEXW wc{sizeof wc, CS_CLASSDC, wndProc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)), nullptr, nullptr, L"K-Bench"};
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);
    float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    g_wnd = CreateWindowW(L"K-Bench", L"K-Bench", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, (int)(1280 * scale), (int)(800 * scale), nullptr, nullptr, inst, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_wnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    HRESULT hr = E_FAIL;
    for (auto drv : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {  // WARP: works without a GPU, e.g. remote desktop
        hr = D3D11CreateDeviceAndSwapChain(nullptr, drv, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &g_sc, &g_dev, nullptr, &g_ctx);
        if (SUCCEEDED(hr)) break;
    }
    if (FAILED(hr)) { MessageBoxW(g_wnd, L"Direct3D 11 is not available.", L"K-Bench", MB_ICONERROR); return 1; }
    makeRtv();

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    char win[MAX_PATH];
    GetWindowsDirectoryA(win, MAX_PATH);
    ui::init(std::string(win) + "\\Fonts\\", scale, [](const std::string& p) { return fs::exists(p); });
    ImGui_ImplWin32_Init(g_wnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    DragAcceptFiles(g_wnd, TRUE);
    {
        App app;
        app.loadSettings();
        ShowWindow(g_wnd, show);
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        // KBench.exe [config.bbcfg] [--tab <page>] [--theme light|dark] [--start] [--run]
        bool autoStart = false, autoRun = false, named = false;
        for (int i = 1; i < argc; i++) {
            std::string a = narrow(argv[i]);
            if (a == "--tab" && i + 1 < argc) app.showPage(narrow(argv[++i]));
            else if (a == "--theme" && i + 1 < argc) app.setTheme(narrow(argv[++i]) == "light");
            else if (a == "--start") autoStart = true;
            else if (a == "--run") autoRun = true;
            else app.open(a), named = true;
        }
        if (!named && !app.recent.empty()) app.open(std::string(app.recent[0]));  // continue where the user left off
        if (autoRun) app.runScript();
        else if (autoStart) app.start();
        LocalFree(argv);
        UINT cw = 0, ch = 0;
        for (bool run = true; run;) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
                if (m.message == WM_QUIT) run = false;
            }
            if (!run) break;
            if (g_close) {
                g_close = false;
                if (app.confirmClose()) { DestroyWindow(g_wnd); continue; }
            }
            for (auto& p : std::exchange(g_dropped, {})) app.drop(p);
            if (IsIconic(g_wnd)) { Sleep(50); continue; }
            if (g_w && (g_w != cw || g_h != ch)) {
                cw = g_w;
                ch = g_h;
                if (g_rtv) g_rtv->Release(), g_rtv = nullptr;
                g_sc->ResizeBuffers(0, cw, ch, DXGI_FORMAT_UNKNOWN, 0);
                makeRtv();
            }
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            app.draw();
            ImGui::Render();
            const auto c = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
            const float bg[4] = {c.x, c.y, c.z, 1};
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_rtv, bg);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (g_sc->Present(1, 0) == DXGI_STATUS_OCCLUDED) Sleep(20);
        }
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
