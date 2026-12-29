#include "uds.h"

namespace bb {

IsoTp::IsoTp(CanPort& p, const IsoTpCfg& c) : p_(p), c_(c) {
    sub_ = p.hub.subscribe([this](const CanFrame& f) {
        if (f.tx && !f.err && f.ch == c_.ch && f.id == c_.txId && f.ext == c_.ext) {
            { std::lock_guard l(cm_); if (onBus_ < queued_) onBus_++; }
            ccv_.notify_all();
        }
        if (!f.tx && !f.err && !f.rtr && f.ch == c_.ch && f.id == c_.rxId && f.ext == c_.ext) q_.push(f);
    });
}
IsoTp::~IsoTp() { p_.hub.unsubscribe(sub_); }

bool IsoTp::pop(CanFrame& f, Clock::time_point dl) {
    for (;;) {
        if (cancel && *cancel) return false;
        auto slice = std::min(dl, Clock::now() + std::chrono::milliseconds(50));
        if (q_.pop(f, slice)) return true;
        if (Clock::now() >= dl) return false;
    }
}

bool IsoTp::tx(uint32_t id, const uint8_t* d, size_t n, std::string& err) {
    CanFrame f;
    f.ch = c_.ch;
    f.id = id;
    f.ext = c_.ext;
    f.fd = c_.fd;
    f.brs = c_.fd && c_.brs;
    f.len = n <= 8 ? 8 : dlcToLen(lenToDlc((uint8_t)n));
    memset(f.data, c_.pad, sizeof f.data);
    memcpy(f.data, d, n);
    if (id != c_.txId) return p_.send(f, err);
    { std::lock_guard l(cm_); queued_++; }  // first: the receipt may arrive before send() returns
    if (p_.send(f, err)) return true;
    std::lock_guard l(cm_);
    queued_--;
    return false;
}

bool IsoTp::confirm(std::string& err) {
    if (!c_.confirmTx) return true;
    std::unique_lock l(cm_);
    auto last = Clock::now();
    while (onBus_ < queued_) {
        uint64_t seen = onBus_;
        ccv_.wait_for(l, std::chrono::milliseconds(50));
        if (cancel && *cancel) return err = "Cancelled", false;
        if (onBus_ != seen) last = Clock::now();
        else if (Clock::now() - last > std::chrono::seconds(1)) {
            onBus_ = queued_;
            return err = "CAN frame was not acknowledged on the bus (ECU off, wrong bitrate or missing termination?)", false;
        }
    }
    return true;
}

bool IsoTp::sendFunctional(const Bytes& d, std::string& err) {
    if (d.empty() || d.size() > 7) return err = "Functional request must fit in a single frame", false;
    uint8_t b[8] = {(uint8_t)d.size()};
    memcpy(b + 1, d.data(), d.size());
    return tx(c_.funcId, b, d.size() + 1, err);
}

bool IsoTp::send(const Bytes& d, std::string& err) {
    const size_t dl = c_.fd ? 64 : 8;
    uint8_t b[64];
    if (d.empty()) return err = "Empty request", false;
    if (d.size() <= 7) {
        b[0] = (uint8_t)d.size();
        memcpy(b + 1, d.data(), d.size());
        return tx(c_.txId, b, d.size() + 1, err) && confirm(err);
    }
    if (c_.fd && d.size() <= dl - 2) {
        b[0] = 0;
        b[1] = (uint8_t)d.size();
        memcpy(b + 2, d.data(), d.size());
        return tx(c_.txId, b, d.size() + 2, err) && confirm(err);
    }
    size_t h = 2;
    if (d.size() <= 0xFFF) {
        b[0] = 0x10 | (uint8_t)(d.size() >> 8);
        b[1] = (uint8_t)d.size();
    } else {
        b[0] = 0x10;
        b[1] = 0;
        for (int i = 0; i < 4; i++) b[2 + i] = (uint8_t)(d.size() >> (24 - 8 * i));
        h = 6;
    }
    size_t pos = dl - h;
    memcpy(b + h, d.data(), pos);
    if (!tx(c_.txId, b, dl, err)) return false;
    uint8_t sn = 1;
    int waits = 0;
    while (pos < d.size()) {
        CanFrame f;
        auto end = Clock::now() + std::chrono::milliseconds(c_.nBs);
        do {
            if (!pop(f, end)) return err = "ISO-TP: no flow control from ECU (N_Bs timeout)", false;
        } while ((f.data[0] >> 4) != 3 || f.len < 3);
        int fs = f.data[0] & 15;
        if (fs == 1) {
            if (++waits > 100) return err = "ISO-TP: too many WAIT flow controls", false;
            continue;
        }
        if (fs == 2) return err = "ISO-TP: ECU reports buffer overflow", false;
        if (fs) return err = "ISO-TP: invalid flow status", false;
        waits = 0;
        int bs = f.data[1];
        uint8_t st = f.data[2];
        uint64_t gapUs = st <= 0x7F ? st * 1000ull : st >= 0xF1 && st <= 0xF9 ? (st - 0xF0) * 100ull : 127000;
        for (int n = 0; pos < d.size() && (!bs || n < bs); n++) {
            if (n && gapUs) preciseSleepUs(gapUs);
            if (cancel && *cancel) return err = "Cancelled", false;
            size_t k = std::min(dl - 1, d.size() - pos);
            b[0] = 0x20 | sn;
            sn = (sn + 1) & 15;
            memcpy(b + 1, d.data() + pos, k);
            // The driver queue is finite: retry for a moment before giving up on long transfers.
            auto until = Clock::now() + std::chrono::milliseconds(500);
            while (!tx(c_.txId, b, k + 1, err)) {
                if (Clock::now() > until) return false;
                preciseSleepUs(500);
            }
            pos += k;
        }
        if (!confirm(err)) return false;  // per block: N_Bs and P2 must not include the driver queue
    }
    return true;
}

bool IsoTp::recv(Bytes& d, Clock::time_point deadline, std::string& err) {
    err.clear();
    CanFrame f;
    size_t total = 0;
    uint8_t sn = 0;
    bool active = false;
    d.clear();
    for (;;) {
        auto dl = active ? Clock::now() + std::chrono::milliseconds(c_.nCr) : deadline;
        if (!pop(f, dl)) {
            if (active) err = "ISO-TP: missing consecutive frame (N_Cr timeout)";
            return false;
        }
        if (f.len < 1) continue;
        int pci = f.data[0] >> 4;
        if (pci == 0) {
            size_t n = f.data[0] & 15, h = 1;
            if (!n && f.len > 8) n = f.data[1], h = 2;
            if (!n || n + h > f.len) continue;
            d.assign(f.data + h, f.data + h + n);
            return true;
        }
        if (pci == 1 && f.len >= 8) {
            size_t h = 2;
            total = (size_t)(f.data[0] & 15) << 8 | f.data[1];
            if (!total) {
                total = (size_t)f.data[2] << 24 | f.data[3] << 16 | f.data[4] << 8 | f.data[5];
                h = 6;
            }
            uint8_t fc[3] = {0x30, 0, c_.stMin};
            if (total > (16u << 20)) {
                fc[0] = 0x32;
                tx(c_.txId, fc, 3, err);
                return err = "ISO-TP: response too long", false;
            }
            if (total <= f.len - h) continue;
            d.assign(f.data + h, f.data + f.len);
            sn = 1;
            active = true;
            if (!tx(c_.txId, fc, 3, err)) return false;
        } else if (pci == 2 && active) {
            if ((f.data[0] & 15) != sn) return err = "ISO-TP: wrong sequence number, frames were lost", false;
            sn = (sn + 1) & 15;
            size_t k = std::min<size_t>(f.len - 1, total - d.size());
            d.insert(d.end(), f.data + 1, f.data + 1 + k);
            if (d.size() >= total) return true;
        }
    }
}

}  // namespace bb
