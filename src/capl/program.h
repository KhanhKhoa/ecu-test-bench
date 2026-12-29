#pragma once
#include "../core/dbc.h"

namespace bb::capl {

enum TK : uint8_t { Void, I8, U8, I16, U16, I32, U32, I64, U64, F64, Msg, Timer, MsTimer, DiagReq, DiagResp, Struct };
inline bool isNum(TK k) { return k >= I8 && k <= F64; }
inline bool isInt(TK k) { return k >= I8 && k <= U64; }

union Value {
    int64_t i;
    uint64_t u;
    double f;
};
// Reference to script memory: byte offset (low 32 bits) and element count (high 32 bits).
inline Value makeRef(uint32_t off, uint32_t count) { Value v; v.u = (uint64_t)count << 32 | off; return v; }
inline uint32_t refOff(Value v) { return (uint32_t)v.u; }
inline uint32_t refCount(Value v) { return (uint32_t)(v.u >> 32); }

struct MsgObj {  // in-memory layout of a CAPL message
    uint32_t id;  // bit 31 = extended
    uint8_t dir, dlc, fd, brs;
    uint16_t ch;
    uint8_t rtr, esi;
    int32_t dbc;
    int64_t t;
    uint8_t data[64];
};
static_assert(sizeof(MsgObj) == 88);
constexpr uint32_t kDiagMax = 4096;
struct DiagObj {
    uint32_t len;
    int32_t qual;
    uint8_t data[kDiagMax];
};

enum Op : uint8_t {
    PUSH, PUSHR, POP, DUP, LDG, LD, ST, LDS, STS, INC, INCS, INDEX, COUNT, COPY,
    ADD, SUB, MUL, DIV, MOD, AND, OR, XOR, SHL, SHR, NEG, NOT, LNOT, CONV,
    EQ, NE, LT, LE, GT, GE, JMP, JZ, JNZ, CALL, CALLB, RET, RETV, NOP,
    THIS, MDATA, SIGGET, SIGSET, DLGET, DLSET, TIMEGET, VARGET, VARSET,
};
struct Ins {
    Op op;
    TK t = Void;      // operand/result type
    uint16_t c = 0;
    int32_t a = 0;
    Value v{};
};
struct ArgT { TK k; bool ref; };

struct Func {
    std::string name;
    std::string file;
    int entry = -1, line = 0, nargs = 0;
    TK ret = Void;
    bool isTest = false;
};
struct Handler {
    enum Kind { PreStart, Start, StopM, PreStop, Message, TimerEv, Key, ErrorFrame, DiagResponse, Signal, SysVar } kind;
    int func = -1;
    int ch = 0;                // Message: 0 = any channel
    uint32_t lo = 0, hi = 0;   // Message: id range incl. bit 31; TimerEv/SysVar: address; Key: code; DiagResponse: qualifier
    bool any = false;
    int msg = -1, sig = -1;    // Signal
    bool onChange = true;
};
struct Program {
    std::string path;  // the main script file
    std::vector<Ins> code;
    std::vector<int> line;                  // per instruction
    std::vector<Func> func;
    std::vector<Handler> handler;
    std::vector<uint8_t> mem;               // initial memory image
    std::vector<std::vector<ArgT>> argT;    // per builtin call site
    std::vector<std::string> qual;          // diagnostic qualifiers
    std::vector<Bytes> qualReq;
    int init = -1;
    uint32_t thisBase = 0;                  // scratch objects for nested event handlers
    const Dbc* dbc = nullptr;
    int find(const std::string& name) const {
        for (size_t i = 0; i < func.size(); i++) if (func[i].name == name) return (int)i;
        return -1;
    }
};
constexpr int kMaxNest = 16;

struct Diagnostic { std::string file; int line; bool error; std::string text; };

// Argument signatures: i int, f float, s char array, b byte-like array, m message, t timer, q diagRequest,
// r diagResponse, d either diag object, M message name/id, g signal, * anything (repeats), ? rest optional.
// & long/dword variable by reference. Alternatives are separated by '|'.
struct BuiltinSig { const char* name; TK ret; const char* sig; };
const std::vector<BuiltinSig>& builtinSigs();

struct DiagDefs {  // "ECU.Service = 22 F1 90" lines
    std::map<std::string, Bytes> req;
    bool load(const std::string& path, std::string& err);
};

bool compile(const std::string& path, const Dbc& dbc, const DiagDefs& diag, Program& out, std::vector<Diagnostic>& msgs);

int64_t wrap(TK t, int64_t v);
Value convert(TK from, TK to, Value v);
bool evalBin(Op op, TK t, Value a, Value b, Value& r);  // false = division by zero

}  // namespace bb::capl
