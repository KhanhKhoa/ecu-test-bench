#include "uds.h"
#define NOMINMAX
#include <windows.h>

namespace bb {

const char* nrcName(uint8_t n) {
    switch (n) {
    case 0x10: return "generalReject";
    case 0x11: return "serviceNotSupported";
    case 0x12: return "subFunctionNotSupported";
    case 0x13: return "incorrectMessageLengthOrInvalidFormat";
    case 0x14: return "responseTooLong";
    case 0x21: return "busyRepeatRequest";
    case 0x22: return "conditionsNotCorrect";
    case 0x24: return "requestSequenceError";
    case 0x25: return "noResponseFromSubnetComponent";
    case 0x26: return "failurePreventsExecution";
    case 0x31: return "requestOutOfRange";
    case 0x33: return "securityAccessDenied";
    case 0x34: return "authenticationRequired";
    case 0x35: return "invalidKey";
    case 0x36: return "exceededNumberOfAttempts";
    case 0x37: return "requiredTimeDelayNotExpired";
    case 0x70: return "uploadDownloadNotAccepted";
    case 0x71: return "transferDataSuspended";
    case 0x72: return "generalProgrammingFailure";
    case 0x73: return "wrongBlockSequenceCounter";
    case 0x78: return "responsePending";
    case 0x7E: return "subFunctionNotSupportedInActiveSession";
    case 0x7F: return "serviceNotSupportedInActiveSession";
    case 0x38: return "secureDataTransmissionRequired";
    case 0x39: return "secureDataTransmissionNotAllowed";
    case 0x3A: return "secureDataVerificationFailed";
    case 0x50: return "certificateInvalidTimePeriod";
    case 0x51: return "certificateInvalidSignature";
    case 0x52: return "certificateInvalidChainOfTrust";
    case 0x53: return "certificateInvalidType";
    case 0x54: return "certificateInvalidFormat";
    case 0x55: return "certificateInvalidContent";
    case 0x56: return "certificateInvalidScope";
    case 0x57: return "certificateInvalid";
    case 0x58: return "ownershipVerificationFailed";
    case 0x59: return "challengeCalculationFailed";
    case 0x5A: return "settingAccessRightsFailed";
    case 0x5B: return "sessionKeyCreationFailed";
    case 0x5C: return "configurationDataUsageFailed";
    case 0x5D: return "deAuthenticationFailed";
    case 0x81: return "rpmTooHigh";
    case 0x82: return "rpmTooLow";
    case 0x83: return "engineIsRunning";
    case 0x84: return "engineIsNotRunning";
    case 0x85: return "engineRunTimeTooLow";
    case 0x86: return "temperatureTooHigh";
    case 0x87: return "temperatureTooLow";
    case 0x88: return "vehicleSpeedTooHigh";
    case 0x89: return "vehicleSpeedTooLow";
    case 0x8A: return "throttlePedalTooHigh";
    case 0x8B: return "throttlePedalTooLow";
    case 0x8C: return "transmissionRangeNotInNeutral";
    case 0x8D: return "transmissionRangeNotInGear";
    case 0x8F: return "brakeSwitchNotClosed";
    case 0x90: return "shifterLeverNotInPark";
    case 0x91: return "torqueConverterClutchLocked";
    case 0x92: return "voltageTooHigh";
    case 0x93: return "voltageTooLow";
    case 0x94: return "resourceTemporarilyNotAvailable";
    default: return n >= 0xF0 && n <= 0xFE ? "manufacturerSpecificConditionsNotCorrect" : "unknown NRC";
    }
}
const char* sidName(uint8_t s) {
    switch (s) {
    case 0x10: return "DiagnosticSessionControl";
    case 0x11: return "ECUReset";
    case 0x14: return "ClearDiagnosticInformation";
    case 0x19: return "ReadDTCInformation";
    case 0x22: return "ReadDataByIdentifier";
    case 0x23: return "ReadMemoryByAddress";
    case 0x24: return "ReadScalingDataByIdentifier";
    case 0x27: return "SecurityAccess";
    case 0x28: return "CommunicationControl";
    case 0x29: return "Authentication";
    case 0x2A: return "ReadDataByPeriodicIdentifier";
    case 0x2C: return "DynamicallyDefineDataIdentifier";
    case 0x2E: return "WriteDataByIdentifier";
    case 0x2F: return "InputOutputControlByIdentifier";
    case 0x31: return "RoutineControl";
    case 0x34: return "RequestDownload";
    case 0x35: return "RequestUpload";
    case 0x36: return "TransferData";
    case 0x37: return "RequestTransferExit";
    case 0x38: return "RequestFileTransfer";
    case 0x3D: return "WriteMemoryByAddress";
    case 0x3E: return "TesterPresent";
    case 0x84: return "SecuredDataTransmission";
    case 0x85: return "ControlDTCSetting";
    case 0x86: return "ResponseOnEvent";
    case 0x87: return "LinkControl";
    default: return "Service";
    }
}
static bool hasSubFunction(uint8_t s) {
    switch (s) {
    case 0x10: case 0x11: case 0x19: case 0x27: case 0x28: case 0x29: case 0x2C: case 0x31: case 0x3E: case 0x85: case 0x86: case 0x87: return true;
    }
    return false;
}

std::string UdsResponse::describe() const {
    switch (kind) {
    case Positive: return "Positive: " + hex(data);
    case Negative: return strf("Negative 0x%02X %s: ", nrc, nrcName(nrc)) + hex(data);
    case Timeout: return pending ? "No final response after response pending (P2* or total timeout)" : "No response (P2 timeout)";
    case Suppressed: return "No response (suppressed, as requested)";
    default: return "Error: " + error;
    }
}

class IsoTpTransport : public UdsTransport {
public:
    IsoTpTransport(CanPort& p, const IsoTpCfg& c) : tp(p, c) {}
    IsoTp tp;
    bool send(const Bytes& d, std::string& e) override { return tp.send(d, e); }
    bool recv(Bytes& d, Clock::time_point t, std::string& e) override { return tp.recv(d, t, e); }
    void flush() override { tp.flush(); }
    bool sendFunctional(const Bytes& d, std::string& e) override { return tp.sendFunctional(d, e); }
    bool testerPresent(std::string& e) override { return tp.sendFunctional({0x3E, 0x80}, e); }
};
std::unique_ptr<UdsTransport> makeIsoTpTransport(CanPort& p, const IsoTpCfg& c, std::atomic<bool>* cancel) {
    auto t = std::make_unique<IsoTpTransport>(p, c);
    t->tp.cancel = cancel;
    return t;
}

UdsResponse UdsClient::request(const Bytes& req, const std::function<void()>& onSent, const UdsTiming* timing, bool functional) {
    const UdsTiming tm = timing ? *timing : tm_;
    UdsResponse r;
    if (req.empty()) return r.error = "Empty request", r;
    std::lock_guard l(m_);
    t_->flush();
    auto t0 = Clock::now();
    if (onTraffic) onTraffic(nowNs(), true, req, -1);
    auto got = [&](const Bytes& d) { if (onTraffic) onTraffic(nowNs(), false, d, std::chrono::duration<double, std::milli>(Clock::now() - t0).count()); };
    if (!(functional ? t_->sendFunctional(req, r.error) : t_->send(req, r.error))) return r;
    auto t1 = Clock::now();
    if (onSent) onSent();
    auto dl = t1 + std::chrono::milliseconds(tm.p2);
    for (;;) {
        Bytes d;
        std::string err;
        if (!t_->recv(d, dl, err)) {
            if (!err.empty()) return r.error = err, r;
            bool sup = !r.pending && req.size() > 1 && hasSubFunction(req[0]) && (req[1] & 0x80);
            r.kind = sup ? UdsResponse::Suppressed : UdsResponse::Timeout;
            break;
        }
        if (d.size() >= 3 && d[0] == 0x7F && d[1] == req[0]) {
            got(d);
            if (d[2] == 0x78) {
                r.pending++;
                dl = Clock::now() + std::chrono::milliseconds(tm.p2ext);
                if (tm.total) dl = std::min(dl, t1 + std::chrono::milliseconds(tm.total));
                continue;
            }
            r.kind = UdsResponse::Negative;
            r.nrc = d[2];
        } else if (d[0] == (uint8_t)(req[0] + 0x40)) got(d), r.kind = UdsResponse::Positive;
        else continue;  // response to something else
        r.data = std::move(d);
        break;
    }
    r.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return r;
}

void UdsClient::testerPresent(bool on, int period) {
    if (on == tpOn_) return;
    if (!on) {
        {
            std::lock_guard l(tpM_);
            tpOn_ = false;
        }
        tpCv_.notify_all();
        if (tp_.joinable()) tp_.join();
        return;
    }
    tpOn_ = true;
    tp_ = std::thread([this, period] {
        std::unique_lock l(tpM_);
        while (tpOn_) {
            std::string e;
            t_->testerPresent(e);
            tpCv_.wait_for(l, std::chrono::milliseconds(period), [this] { return !tpOn_; });
        }
    });
}

bool generateKey(const std::string& dll, const Bytes& seed, uint32_t level, const std::string& variant, Bytes& key, std::string& err) {
    using Ex = int (*)(const uint8_t*, uint32_t, uint32_t, const char*, uint8_t*, uint32_t, uint32_t*);
    using Opt = int (*)(const uint8_t*, uint32_t, uint32_t, const char*, const char*, uint8_t*, uint32_t, uint32_t*);
    HMODULE h = LoadLibraryW(widen(dll).c_str());
    if (!h) {
        DWORD e = GetLastError();
        err = e == ERROR_BAD_EXE_FORMAT ? "Seed&key DLL is 32-bit; this tool needs a 64-bit DLL" : strf("Cannot load seed&key DLL (error %lu): ", e) + dll;
        return false;
    }
    key.assign(256, 0);
    uint32_t n = 0;
    int rc = -1;
    if (auto f = (Ex)GetProcAddress(h, "GenerateKeyEx")) rc = f(seed.data(), (uint32_t)seed.size(), level, variant.c_str(), key.data(), 256, &n);
    else if (auto g = (Opt)GetProcAddress(h, "GenerateKeyExOpt")) rc = g(seed.data(), (uint32_t)seed.size(), level, variant.c_str(), "", key.data(), 256, &n);
    else err = "Seed&key DLL exports neither GenerateKeyEx nor GenerateKeyExOpt";
    FreeLibrary(h);
    if (rc != 0 || n > 256) {
        if (err.empty()) err = strf("Seed&key DLL returned error %d", rc);
        return false;
    }
    key.resize(n);
    return true;
}

}  // namespace bb
