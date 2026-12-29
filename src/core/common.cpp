#include "common.h"
#include <cstdarg>
#include <cstdlib>
#include <fstream>
#include <sstream>
#define NOMINMAX
#include <windows.h>

namespace bb {

static const Clock::time_point g_start = Clock::now();
uint64_t nowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - g_start).count(); }

void preciseSleepUs(uint64_t us) {
    auto end = Clock::now() + std::chrono::microseconds(us);
    if (us > 3000) std::this_thread::sleep_for(std::chrono::microseconds(us - 2000));
    while (Clock::now() < end) std::this_thread::yield();
}

std::string hex(const uint8_t* d, size_t n, const char* sep) {
    static const char* k = "0123456789ABCDEF";
    std::string s;
    s.reserve(n * 3);
    for (size_t i = 0; i < n; i++) {
        if (i) s += sep;
        s += k[d[i] >> 4];
        s += k[d[i] & 15];
    }
    return s;
}

bool parseHex(const std::string& in, Bytes& out) {
    out.clear();
    std::string tok;
    auto flush = [&]() {
        if (tok.empty()) return true;
        if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) tok = tok.substr(2);
        if (tok.size() == 1) tok = "0" + tok;
        if (tok.size() % 2) return false;
        for (size_t i = 0; i < tok.size(); i += 2) {
            if (!isxdigit((unsigned char)tok[i]) || !isxdigit((unsigned char)tok[i + 1])) return false;
            out.push_back((uint8_t)strtoul(tok.substr(i, 2).c_str(), nullptr, 16));
        }
        tok.clear();
        return true;
    };
    for (char c : in) {
        if (isspace((unsigned char)c) || c == ',' || c == ';' || c == '-') {
            if (!flush()) return false;
        } else tok += c;
    }
    return flush();
}

bool parseUInt(const std::string& s0, uint32_t& out) {
    std::string s = trim(s0);
    if (s.empty() || s[0] == '-') return false;
    char* e = nullptr;
    bool hx = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    unsigned long long v = strtoull(s.c_str(), &e, hx ? 16 : 10);
    if (*e || v > 0xFFFFFFFFull) return false;
    out = (uint32_t)v;
    return true;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string strf(const char* fmt, ...) {
    va_list a, b;
    va_start(a, fmt);
    va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, a);
    va_end(a);
    std::string s(n > 0 ? n : 0, 0);
    if (n > 0) vsnprintf(s.data(), n + 1, fmt, b);
    va_end(b);
    return s;
}

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(widen(path), std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
bool writeFile(const std::string& path, const std::string& data) {
    std::ofstream f(widen(path), std::ios::binary);
    f << data;
    f.flush();
    return (bool)f;
}

std::string htmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '&') o += "&amp;";
        else if (c == '"') o += "&quot;";
        else if ((unsigned char)c < 32 && c != '\n' && c != '\t' && c != '\r') o += '?';
        else o += c;
    }
    return o;
}

static const uint8_t kLen[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
uint8_t dlcToLen(uint8_t dlc) { return kLen[dlc & 15]; }
uint8_t lenToDlc(uint8_t len) {
    for (uint8_t i = 0; i < 16; i++) if (kLen[i] >= len) return i;
    return 15;
}

int Hub::subscribe(Sink s) {
    std::lock_guard l(m_);
    sinks_[next_] = std::move(s);
    return next_++;
}
void Hub::unsubscribe(int id) {
    std::lock_guard l(m_);
    sinks_.erase(id);
}
void Hub::publish(const CanFrame& f) {
    std::lock_guard l(m_);
    for (auto& [id, s] : sinks_) s(f);
}

void FrameQueue::push(const CanFrame& f) {
    {
        std::lock_guard l(m_);
        if (q_.size() >= 100000) q_.pop_front();
        q_.push_back(f);
    }
    cv_.notify_one();
}
bool FrameQueue::pop(CanFrame& f, Clock::time_point dl) {
    std::unique_lock l(m_);
    if (!cv_.wait_until(l, dl, [&] { return !q_.empty(); })) return false;
    f = q_.front();
    q_.pop_front();
    return true;
}
void FrameQueue::clear() {
    std::lock_guard l(m_);
    q_.clear();
}

}  // namespace bb
