#pragma once
#include "common.h"

namespace bb {
struct DbcSignal {
    std::string name, unit;
    int start = 0, len = 0;
    bool intel = true, sign = false;
    int floatType = 0;  // 0 integer, 1 float32, 2 float64
    double factor = 1, offset = 0, min = 0, max = 0;
    int mux = -1;  // multiplexer value, -1 = always present
    bool isMux = false;
    std::map<int64_t, std::string> values;
    int64_t raw(const uint8_t* d, size_t n) const;
    void setRaw(uint8_t* d, size_t n, int64_t v) const;
    double phys(const uint8_t* d, size_t n) const;
    void setPhys(uint8_t* d, size_t n, double v) const;
};
struct DbcMessage {
    uint32_t id = 0;
    bool ext = false;
    std::string name;
    int len = 8;
    std::vector<DbcSignal> sig;
    const DbcSignal* find(const std::string& n) const;
    bool present(const DbcSignal& s, const uint8_t* d, size_t n) const;
};
struct Dbc {
    std::vector<DbcMessage> msg;
    bool load(const std::string& path, std::string& err);  // appends
    bool parse(const std::string& text, std::string& err);
    const DbcMessage* find(const std::string& name) const;
    const DbcMessage* find(uint32_t id, bool ext) const;
private:
    std::map<uint64_t, size_t> idx_;
};
}  // namespace bb
