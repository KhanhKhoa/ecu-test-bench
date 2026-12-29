#include "program.h"
#include <cmath>
#include <set>
#define NOMINMAX
#include <windows.h>

namespace bb::capl {

int64_t wrap(TK t, int64_t v) {
    switch (t) {
    case I8: return (int8_t)v;
    case U8: return (uint8_t)v;
    case I16: return (int16_t)v;
    case U16: return (uint16_t)v;
    case I32: return (int32_t)v;
    case U32: return (uint32_t)v;
    default: return v;
    }
}
Value convert(TK from, TK to, Value v) {
    if (from == to) return v;
    Value r;
    if (to == F64) r.f = from == U64 ? (double)v.u : (double)v.i;
    else if (from == F64) {
        double d = v.f;
        if (!(d == d)) r.i = 0;
        else if (d >= 9223372036854775808.0) r.u = d >= 18446744073709551616.0 ? ~0ull : (uint64_t)d;
        else r.i = d <= -9223372036854775808.0 ? INT64_MIN : (int64_t)d;
        r.i = wrap(to, r.i);
    } else r.i = wrap(to, v.i);
    return r;
}
bool evalBin(Op op, TK t, Value a, Value b, Value& r) {
    if (t == F64) {
        switch (op) {
        case ADD: r.f = a.f + b.f; return true;
        case SUB: r.f = a.f - b.f; return true;
        case MUL: r.f = a.f * b.f; return true;
        case DIV: r.f = a.f / b.f; return true;
        case MOD: r.f = std::fmod(a.f, b.f); return true;
        case EQ: r.i = a.f == b.f; return true;
        case NE: r.i = a.f != b.f; return true;
        case LT: r.i = a.f < b.f; return true;
        case LE: r.i = a.f <= b.f; return true;
        case GT: r.i = a.f > b.f; return true;
        case GE: r.i = a.f >= b.f; return true;
        default: return false;
        }
    }
    bool u = t == U64;
    switch (op) {  // unsigned arithmetic avoids signed-overflow UB
    case ADD: r.i = wrap(t, (int64_t)(a.u + b.u)); return true;
    case SUB: r.i = wrap(t, (int64_t)(a.u - b.u)); return true;
    case MUL: r.i = wrap(t, (int64_t)(a.u * b.u)); return true;
    case DIV:
        if (!b.i) return false;
        r.i = u ? (int64_t)(a.u / b.u) : b.i == -1 ? wrap(t, (int64_t)(0 - a.u)) : wrap(t, a.i / b.i);
        return true;
    case MOD:
        if (!b.i) return false;
        r.i = u ? (int64_t)(a.u % b.u) : b.i == -1 ? 0 : a.i % b.i;
        return true;
    case AND: r.i = a.i & b.i; return true;
    case OR: r.i = a.i | b.i; return true;
    case XOR: r.i = a.i ^ b.i; return true;
    case SHL: r.i = b.u > 63 ? 0 : wrap(t, (int64_t)(a.u << b.u)); return true;
    case SHR: r.i = b.u > 63 ? 0 : u ? (int64_t)(a.u >> b.u) : a.i >> b.u; return true;
    case EQ: r.i = a.i == b.i; return true;
    case NE: r.i = a.i != b.i; return true;
    case LT: r.i = u ? a.u < b.u : a.i < b.i; return true;
    case LE: r.i = u ? a.u <= b.u : a.i <= b.i; return true;
    case GT: r.i = u ? a.u > b.u : a.i > b.i; return true;
    case GE: r.i = u ? a.u >= b.u : a.i >= b.i; return true;
    default: return false;
    }
}

bool DiagDefs::load(const std::string& path, std::string& err) {
    std::string t;
    if (!readFile(path, t)) return err = "Cannot open " + path, false;
    int ln = 0;
    for (size_t p = 0; p < t.size();) {
        size_t e = std::min(t.find('\n', p), t.size());
        std::string l = trim(t.substr(p, e - p));
        p = e + 1;
        ln++;
        if (l.empty() || l[0] == '#' || l.rfind("//", 0) == 0) continue;
        size_t q = l.find('=');
        Bytes b;
        if (q == std::string::npos || !parseHex(l.substr(q + 1), b) || b.empty()) return err = strf("%s line %d: expected Name = hex bytes", path.c_str(), ln), false;
        req[trim(l.substr(0, q))] = b;
    }
    return true;
}

namespace {

struct Error { std::string file; int line; std::string text; };

struct Tok {
    enum K { Id, Int, Flt, Str, Chr, P, End } k = End;
    std::string s;
    int64_t i = 0;
    double f = 0;
    bool ext = false;  // "123x" message identifier
    int line = 0, file = 0;
};

struct Type {
    TK k = Void;
    int aux = -1;  // Struct: index; Msg: DBC index; Diag: qualifier
    std::vector<int> dims;
    bool array() const { return !dims.empty(); }
    bool scalar() const { return dims.empty() && isNum(k); }
    Type elem() const { Type t = *this; t.dims.erase(t.dims.begin()); return t; }
};
struct Field { std::string name; Type t; int off; };
struct StructDef { std::string name; std::vector<Field> f; int size = 0; };

struct Var {
    Type t;
    uint32_t off = 0;
    int slot = -1;       // parameter
    bool byRef = false;  // parameter holds a reference
    bool cnst = false, known = false;
    Value v{};
    uint32_t id = 0;
};

struct Val {
    enum K { R, Addr, Slot, Prop } k = R;
    Type t;
    int slot = -1;
    Ins get{NOP}, set{NOP};  // Prop
    bool hasRef = false;     // Prop: reference on the stack
    bool sys = false, cnst = false;
};

struct Param { Type t; std::string name; bool byRef; };
struct FnSig { int idx; Type ret; std::vector<Param> p; };

class Compiler {
public:
    Compiler(const Dbc& d, const DiagDefs& dd, Program& p, std::vector<Diagnostic>& m) : dbc(d), defs(dd), out(p), msgs(m) {}

    bool run(const std::string& path) {
        out = Program{};
        out.dbc = &dbc;
        out.mem.assign(16, 0);  // offset 0 is never valid
        out.func.push_back({"<init>"});
        out.init = 0;
        scopes.emplace_back();
        try {
            lexFile(path, 0, 0);
        } catch (Error& e) { report(e); return false; }
        toks.push_back(end());
        top();
        for (auto& b : bodies) {
            try { body(b); } catch (Error& e) { report(e); }
        }
        out.func[0].entry = (int)code.size();
        for (auto& i : initCode) emitRaw(i.first, i.second);
        emitRaw({RET}, 0);
        align(8);
        out.thisBase = (uint32_t)out.mem.size();
        out.mem.resize(out.mem.size() + kMaxNest * (sizeof(DiagObj) + 8));
        out.code = std::move(code);
        out.line = std::move(lines);
        for (auto& m : msgs) if (m.error) return false;
        return true;
    }

private:
    const Dbc& dbc;
    const DiagDefs& defs;
    Program& out;
    std::vector<Diagnostic>& msgs;
    std::vector<std::string> files;
    std::set<std::string> included;
    std::vector<Tok> toks;
    size_t p = 0;
    std::vector<Ins> code;
    std::vector<int> lines;
    std::vector<std::pair<Ins, int>> initCode;
    size_t barrier = 0;
    std::vector<std::map<std::string, Var>> scopes;
    std::map<std::string, FnSig> fns;
    std::vector<StructDef> structs;
    std::map<std::string, int> structIdx;
    std::set<std::string> enums;
    std::map<std::string, uint32_t> sysvars;
    std::map<std::string, uint32_t> strings;
    struct Body { size_t tok; int func; std::vector<Param> params; Type thisT; bool hasThis; };
    std::vector<Body> bodies;
    Type thisT, retT;
    bool hasThis = false, dynamic = false;
    int switches = 0;
    struct Loop { std::vector<size_t> brk, cont; int sw; bool isSwitch; };
    std::vector<Loop> loops;

    // ---- diagnostics ----
    void report(const Error& e) { msgs.push_back({e.file, e.line, true, e.text}); }
    void warn(const std::string& t) { msgs.push_back({files[cur().file], cur().line, false, t}); }
    [[noreturn]] void fail(const std::string& t) { fail(cur(), t); }
    [[noreturn]] void fail(const Tok& k, const std::string& t) { throw Error{files.empty() ? "" : files[k.file], k.line, t}; }

    // ---- lexer ----
    Tok end() { Tok t; t.line = toks.empty() ? 1 : toks.back().line; t.file = toks.empty() ? 0 : toks.back().file; return t; }

    static std::string toUtf8(const std::string& s) {
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0) || s.empty()) return s;
        int n = MultiByteToWideChar(1252, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, 0);
        MultiByteToWideChar(1252, 0, s.data(), (int)s.size(), w.data(), n);
        return narrow(w);
    }

    void lexFile(const std::string& path, int fromFile, int fromLine) {
        std::string src;
        if (!readFile(path, src)) throw Error{files.empty() ? path : files[fromFile], fromLine, "Cannot open " + path};
        if (!included.insert(path).second) return;
        src = toUtf8(src);
        if (src.rfind("\xEF\xBB\xBF", 0) == 0) src.erase(0, 3);
        int file = (int)files.size();
        files.push_back(path);
        size_t i = 0, n = src.size();
        int line = 1;
        auto bad = [&](const std::string& t) { throw Error{path, line, t}; };
        auto at = [&](size_t k) { return k < n ? src[k] : '\0'; };
        auto esc = [&]() -> char {
            char c = at(i++);
            switch (c) {
            case 'n': return '\n';
            case 't': return '\t';
            case 'r': return '\r';
            case '0': return '\0';
            case 'x': {
                int v = 0, k = 0;
                while (k < 2 && isxdigit((unsigned char)at(i))) v = v * 16 + (int)strtol(std::string(1, src[i++]).c_str(), nullptr, 16), k++;
                return (char)v;
            }
            default: return c;
            }
        };
        while (i < n) {
            char c = src[i];
            if (c == '\n') { line++; i++; continue; }
            if (isspace((unsigned char)c)) { i++; continue; }
            if (c == '/' && at(i + 1) == '/') { while (i < n && src[i] != '\n') i++; continue; }
            if (c == '/' && at(i + 1) == '*') {
                size_t e = src.find("*/", i + 2);
                if (e == std::string::npos) bad("Unterminated comment");
                for (; i < e + 2; i++) if (src[i] == '\n') line++;
                continue;
            }
            if (c == '#') {
                size_t e = std::min(src.find('\n', i), n);
                std::string d = trim(src.substr(i, e - i));
                i = e;
                if (d.rfind("#include", 0) == 0) {
                    size_t a = d.find('"'), b = d.find('"', a + 1);
                    if (a == std::string::npos || b == std::string::npos) bad("Invalid #include");
                    std::string f = d.substr(a + 1, b - a - 1);
                    if (f.size() < 2 || f[1] != ':') {
                        size_t s = path.find_last_of("\\/");
                        if (s != std::string::npos) f = path.substr(0, s + 1) + f;
                    }
                    lexFile(f, file, line);
                } else if (d.rfind("#pragma library", 0) == 0) msgs.push_back({path, line, false, "CAPL DLLs / node layer modules are not supported, ignored: " + d});
                else if (d.rfind("#pragma", 0) == 0) {}
                else bad("Unsupported directive: " + d);
                continue;
            }
            Tok t;
            t.line = line;
            t.file = file;
            if (isalpha((unsigned char)c) || c == '_') {
                size_t s = i;
                while (isalnum((unsigned char)at(i)) || at(i) == '_') i++;
                t.k = Tok::Id;
                t.s = src.substr(s, i - s);
            } else if (isdigit((unsigned char)c) || (c == '.' && isdigit((unsigned char)at(i + 1)))) {
                size_t s = i;
                t.k = Tok::Int;
                if (c == '0' && (at(i + 1) == 'x' || at(i + 1) == 'X') && isxdigit((unsigned char)at(i + 2))) {
                    i += 2;
                    while (isxdigit((unsigned char)at(i))) i++;
                    t.i = (int64_t)strtoull(src.substr(s + 2, i - s - 2).c_str(), nullptr, 16);
                } else {
                    while (isdigit((unsigned char)at(i))) i++;
                    bool fl = false;
                    if (at(i) == '.') { fl = true; i++; while (isdigit((unsigned char)at(i))) i++; }
                    if ((at(i) == 'e' || at(i) == 'E') && (isdigit((unsigned char)at(i + 1)) || ((at(i + 1) == '-' || at(i + 1) == '+') && isdigit((unsigned char)at(i + 2))))) {
                        fl = true;
                        i += 2;
                        while (isdigit((unsigned char)at(i))) i++;
                    }
                    if (fl) t.k = Tok::Flt, t.f = strtod(src.substr(s, i - s).c_str(), nullptr);
                    else t.i = (int64_t)strtoull(src.substr(s, i - s).c_str(), nullptr, 10);
                }
                if (t.k == Tok::Int && (at(i) == 'x' || at(i) == 'X') && !isalnum((unsigned char)at(i + 1))) t.ext = true, i++;
                else while (t.k == Tok::Int && strchr("uUlL", at(i)) && at(i)) i++;
                if (isalnum((unsigned char)at(i)) || at(i) == '_') bad("Invalid number");
            } else if (c == '"') {
                i++;
                t.k = Tok::Str;
                while (i < n && src[i] != '"') {
                    if (src[i] == '\n') bad("Unterminated string");
                    if (src[i] == '\\') { i++; t.s += esc(); }
                    else t.s += src[i++];
                }
                if (i++ >= n) bad("Unterminated string");
                if (!toks.empty() && toks.back().k == Tok::Str) { toks.back().s += t.s; continue; }
            } else if (c == '\'') {
                i++;
                t.k = Tok::Chr;
                char v = at(i++);
                if (v == '\\') v = esc();
                t.i = v;
                if (at(i++) != '\'') bad("Invalid character constant");
            } else {
                static const char* ops[] = {"<<=", ">>=", "...", "==", "!=", "<=", ">=", "&&", "||", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "::"};
                t.k = Tok::P;
                for (auto* o : ops) if (src.compare(i, strlen(o), o) == 0) { t.s = o; break; }
                if (t.s.empty()) {
                    if (!strchr("+-*/%=<>!&|^~?:;,.(){}[]@$", c)) bad(strf("Unexpected character '%c'", c));
                    t.s = c;
                }
                i += t.s.size();
            }
            toks.push_back(t);
        }
    }

    // ---- token helpers ----
    const Tok& cur() const { return toks[std::min(p, toks.size() - 1)]; }
    const Tok& peek(int n = 1) const { return toks[std::min(p + n, toks.size() - 1)]; }
    bool is(const char* s) const { return cur().k == Tok::P && cur().s == s; }
    bool isId(const char* s) const { return cur().k == Tok::Id && cur().s == s; }
    bool accept(const char* s) { if (is(s)) { p++; return true; } return false; }
    bool acceptId(const char* s) { if (isId(s)) { p++; return true; } return false; }
    std::string show() const { return cur().k == Tok::End ? "end of file" : cur().k == Tok::Int ? std::to_string(cur().i) : cur().k == Tok::Str ? "\"" + cur().s + "\"" : "'" + cur().s + "'"; }
    void expect(const char* s) { if (!accept(s)) fail(strf("Expected '%s' before ", s) + show()); }
    std::string ident() {
        if (cur().k != Tok::Id) fail("Expected a name, found " + show());
        return toks[p++].s;
    }
    void skipBraces() {
        const Tok st = cur();
        expect("{");
        for (int d = 1; d;) {
            if (cur().k == Tok::End) fail(st, "Missing '}'");
            if (is("{")) d++;
            if (is("}")) d--;
            p++;
        }
    }

    // ---- code emission ----
    void emitRaw(Ins i, int line) { code.push_back(i); lines.push_back(line); }
    size_t emit(Ins i) { emitRaw(i, cur().line); return code.size() - 1; }
    size_t jump(Op o) { return emit({o}); }
    void patch(size_t at) { code[at].a = (int)(code.size() - at); barrier = code.size(); }
    void jumpTo(Op o, size_t target) { Ins i{o}; i.a = (int)target - (int)code.size(); emit(i); }
    void push(Value v, TK t) { Ins i{PUSH, t}; i.v = v; emit(i); }
    void pushI(int64_t v, TK t = I32) { Value x; x.i = v; push(x, t); }
    void pushRef(uint32_t off, uint32_t cnt) { Ins i{PUSHR}; i.v = makeRef(off, cnt); emit(i); }
    bool constAt(int back) const { return code.size() >= barrier + back && code[code.size() - back].op == PUSH; }
    void conv(TK from, TK to, int depth = 0) {
        if (from == to) return;
        if (isInt(from) && isInt(to) && (to == I64 || to == U64)) return;  // slots are already extended
        if (depth == 0 && constAt(1)) { auto& i = code.back(); i.v = convert(from, to, i.v); i.t = to; return; }
        if (depth == 1 && constAt(1) && constAt(2)) { auto& i = code[code.size() - 2]; i.v = convert(from, to, i.v); i.t = to; return; }
        Ins i{CONV, to};
        i.a = from;
        i.c = (uint16_t)depth;
        emit(i);
    }
    void bin(Op o, TK t) {
        if (constAt(1) && constAt(2)) {
            Value r;
            if (!evalBin(o, t, code[code.size() - 2].v, code.back().v, r)) fail("Division by zero");
            code.pop_back(); lines.pop_back();
            code.back().v = r;
            code.back().t = o >= EQ && o <= GE ? I32 : t;
            return;
        }
        emit({o, t});
    }

    // ---- types ----
    static int sizeK(TK k) {
        switch (k) {
        case I8: case U8: return 1;
        case I16: case U16: return 2;
        case I32: case U32: return 4;
        case I64: case U64: case F64: return 8;
        case Msg: return sizeof(MsgObj);
        case Timer: case MsTimer: return 8;
        case DiagReq: case DiagResp: return sizeof(DiagObj);
        default: return 0;
        }
    }
    int size(const Type& t) const {
        int64_t s = t.k == Struct ? structs[t.aux].size : sizeK(t.k);
        for (int d : t.dims) s *= d;
        if (s > (64 << 20)) const_cast<Compiler*>(this)->fail("Object is too large");
        return (int)s;
    }
    void align(size_t n) { while (out.mem.size() % n) out.mem.push_back(0); }
    uint32_t alloc(const Type& t) {
        int s = size(t);
        if (t.k != Struct) align(8);
        uint32_t o = (uint32_t)out.mem.size();
        out.mem.resize(o + s);
        initObjects(t, o);
        return o;
    }
    void initObjects(const Type& t, uint32_t o) {
        if (t.array()) {
            if (isNum(t.k)) return;
            Type e = t.elem();
            int s = size(e);
            for (int i = 0; i < t.dims[0]; i++) initObjects(e, o + i * s);
        } else if (t.k == Struct) {
            for (auto& f : structs[t.aux].f) initObjects(f.t, o + f.off);
        } else if (t.k == Msg) {
            MsgObj m{};
            m.dbc = t.aux;
            m.dlc = 8;
            if (t.aux >= 0) {
                auto& d = dbc.msg[t.aux];
                m.id = d.id | (d.ext ? 0x80000000u : 0);
                m.dlc = lenToDlc((uint8_t)d.len);
                m.fd = d.len > 8;
                m.brs = m.fd;
            }
            memcpy(&out.mem[o], &m, sizeof m);
        } else if (t.k == DiagReq || t.k == DiagResp) {
            DiagObj d{};
            d.qual = t.aux;
            if (t.aux >= 0 && t.k == DiagReq) {
                auto& b = out.qualReq[t.aux];
                d.len = (uint32_t)std::min<size_t>(b.size(), kDiagMax);
                memcpy(d.data, b.data(), d.len);
            }
            memcpy(&out.mem[o], &d, sizeof d);
        }
    }

    bool baseType(Type& t) {
        if (cur().k != Tok::Id) return false;
        static const std::map<std::string, TK> m = {
            {"void", Void}, {"char", I8}, {"byte", U8}, {"int", I16}, {"word", U16}, {"long", I32}, {"dword", U32}, {"int64", I64}, {"qword", U64}, {"float", F64}, {"double", F64},
            {"timer", Timer}, {"msTimer", MsTimer}, {"mstimer", MsTimer}, {"message", Msg}, {"diagRequest", DiagReq}, {"diagrequest", DiagReq}, {"diagResponse", DiagResp}, {"diagresponse", DiagResp}};
        t = Type{};
        const std::string& s = cur().s;
        auto it = m.find(s);
        if (it != m.end()) { t.k = it->second; p++; return true; }
        if (s == "struct" && peek().k == Tok::Id) {
            auto f = structIdx.find(peek().s);
            if (f == structIdx.end()) fail(peek(), "Unknown struct " + peek().s);
            p += 2;
            t.k = Struct;
            t.aux = f->second;
            return true;
        }
        if (s == "enum" && peek().k == Tok::Id) {
            if (!enums.count(peek().s)) fail(peek(), "Unknown enum " + peek().s);
            p += 2;
            t.k = I32;
            return true;
        }
        return false;
    }
    bool startsType() const {
        static const std::set<std::string> s = {"char", "byte", "int", "word", "long", "dword", "int64", "qword", "float", "double", "timer", "msTimer", "mstimer", "message", "diagRequest",
                                                "diagrequest", "diagResponse", "diagresponse", "struct", "enum", "const", "stack"};
        return cur().k == Tok::Id && s.count(cur().s);
    }
    int channelPrefix() {  // "CAN1." / "CAN2::"
        if (cur().k == Tok::Id && cur().s.rfind("CAN", 0) == 0 && cur().s.size() > 3 && isdigit((unsigned char)cur().s[3]) && peek().k == Tok::P && (peek().s == "." || peek().s == "::")) {
            int c = atoi(cur().s.c_str() + 3);
            p += 2;
            return c;
        }
        return 0;
    }
    uint32_t idLiteral() {
        const Tok& t = cur();
        if (t.k != Tok::Int) fail("Expected a message identifier, found " + show());
        uint32_t v = (uint32_t)t.i;
        if (t.ext) v |= 0x80000000u;
        if (!(v & 0x80000000u) && v > 0x7FF) fail("Message identifier needs the 'x' suffix for extended ids (e.g. 0x18FF1234x)");
        p++;
        return v;
    }
    int dbcIndex(const std::string& name) const {
        for (size_t i = 0; i < dbc.msg.size(); i++) if (dbc.msg[i].name == name) return (int)i;
        return -1;
    }
    std::string dotted() {
        std::string s = ident();
        while (is(".") || is("::")) { p++; s += "." + ident(); }
        return s;
    }
    int qualifier(const std::string& s) {
        for (size_t i = 0; i < out.qual.size(); i++) if (out.qual[i] == s) return (int)i;
        auto it = defs.req.find(s);
        if (it == defs.req.end()) fail("Unknown diagnostic service " + s + " - add a line '" + s + " = <hex request>' to the diagnostic definition file");
        out.qual.push_back(s);
        out.qualReq.push_back(it->second);
        return (int)out.qual.size() - 1;
    }
    // Type specifics between the keyword and the variable name. Sets id/channel for messages.
    void objectSpec(Type& t, uint32_t& id, int& ch) {
        id = 0;
        ch = 0;
        if (t.k == Msg) {
            ch = channelPrefix();
            if (accept("*")) return;
            if (cur().k == Tok::Int) {
                id = idLiteral();
                for (size_t i = 0; i < dbc.msg.size(); i++) if (dbc.msg[i].id == (id & 0x1FFFFFFF) && dbc.msg[i].ext == (id >> 31 != 0)) t.aux = (int)i;
                id |= 0;
                return;
            }
            const Tok n = cur();
            std::string s = ident();
            while (accept(".") || accept("::")) s = ident();
            t.aux = dbcIndex(s);
            if (t.aux < 0) fail(n, "Message " + s + " is not in the loaded DBC files");
        } else if (t.k == DiagReq || t.k == DiagResp) {
            if (accept("*")) return;
            if (cur().k == Tok::Id && (peek().k == Tok::Id || (peek().k == Tok::P && (peek().s == "." || peek().s == "::")))) t.aux = qualifier(dotted());
        }
    }

    // ---- symbols ----
    Var* find(const std::string& n) {
        for (size_t i = scopes.size(); i--;) {
            auto it = scopes[i].find(n);
            if (it != scopes[i].end()) return &it->second;
        }
        return nullptr;
    }
    Var& define(const Tok& at, const std::string& n, const Var& v) {
        auto r = scopes.back().emplace(n, v);
        if (!r.second) fail(at, "'" + n + "' is already defined");
        return r.first->second;
    }
    uint32_t strConst(const std::string& s) {
        auto it = strings.find(s);
        if (it != strings.end()) return it->second;
        uint32_t o = (uint32_t)out.mem.size();
        out.mem.insert(out.mem.end(), s.begin(), s.end());
        out.mem.push_back(0);
        return strings[s] = o;
    }

    int64_t constInt() {
        size_t b = code.size();
        const Tok at = cur();
        Val v = rv(ternary());
        if (code.size() != b + 1 || code.back().op != PUSH || !isNum(v.t.k)) fail(at, "Constant expression required");
        int64_t r = convert(v.t.k, I64, code.back().v).i;
        code.pop_back();
        lines.pop_back();
        return r;
    }

    // Initializes memory at 'off'. Constant values go to the memory image, the rest becomes code.
    void initMem(const Type& t, uint32_t off, bool image) {
        if (t.array()) {
            if (cur().k == Tok::Str && sizeK(t.k) == 1 && t.dims.size() == 1) {
                const std::string s = toks[p].s;
                if ((int)s.size() + 1 > t.dims[0]) fail("String is longer than the array");
                p++;
                if (!image) fail("String initializers are not possible for stack variables");
                memcpy(&out.mem[off], s.c_str(), s.size() + 1);
                return;
            }
            expect("{");
            Type e = t.elem();
            int s = size(e);
            for (int i = 0; !is("}"); i++) {
                if (i >= t.dims[0]) fail("Too many initializers");
                initMem(e, off + i * s, image);
                if (!accept(",")) break;
            }
            expect("}");
        } else if (t.k == Struct) {
            expect("{");
            auto fields = structs[t.aux].f;
            for (size_t i = 0; !is("}"); i++) {
                size_t k = i;
                if (cur().k == Tok::Id && peek().k == Tok::P && peek().s == "=") {
                    for (k = 0; k < fields.size() && fields[k].name != cur().s; k++) {}
                    p += 2;
                }
                if (k >= fields.size()) fail("Too many initializers or unknown field");
                initMem(fields[k].t, off + fields[k].off, image);
                if (!accept(",")) break;
            }
            expect("}");
        } else if (t.k == Msg) {
            expect("{");
            while (!is("}")) {
                pushRef(off, 1);
                Val b;
                b.k = Val::Addr;
                b.t = t;
                Val l = member(b);
                const Tok at = cur();
                expect("=");
                store(l, at, rv(ternary()));
                emit({POP});
                if (!accept(",")) break;
            }
            expect("}");
        } else {
            if (!isNum(t.k)) fail("This type cannot be initialized");
            size_t b = code.size();
            Val v = rv(ternary());
            need(v);
            conv(v.t.k, t.k);
            if (image && code.size() == b + 1 && code.back().op == PUSH) {
                memcpy(&out.mem[off], &code.back().v, sizeK(t.k));  // little endian
                code.pop_back();
                lines.pop_back();
                return;
            }
            // value is on the stack; store through a direct reference
            Ins g{VARSET, t.k};
            g.c = 0xFFFF;
            g.a = (int)off;
            emit(g);
        }
    }

    // Parses "type a, b[3] = {...};" in the current scope.
    void declaration(bool global) {
        bool cnst = false, stack = false;
        for (;;) {
            if (acceptId("const")) cnst = true;
            else if (acceptId("stack")) stack = true;
            else break;
        }
        if ((isId("struct") || isId("enum")) && ((peek().k == Tok::Id && peek(2).k == Tok::P && peek(2).s == "{") || (peek().k == Tok::P && peek().s == "{"))) {
            Type t = isId("struct") ? structDef() : enumDef();
            if (accept(";")) return;
            return declarators(t, 0, 0, cnst, stack, global);
        }
        Type t;
        if (!baseType(t) || t.k == Void) fail("Expected a declaration, found " + show());
        uint32_t id;
        int ch;
        objectSpec(t, id, ch);
        declarators(t, id, ch, cnst, stack, global);
    }
    void declarators(Type base, uint32_t id, int ch, bool cnst, bool stack, bool global) {
        do {
            Type t = base;
            const Tok at = cur();
            std::string n = ident();
            bool open = false;
            while (accept("[")) {
                if (accept("]")) {
                    if (!t.dims.empty()) fail("Only the first dimension may be omitted");
                    open = true;
                    t.dims.push_back(0);
                    continue;
                }
                if (startsType()) fail("Associative arrays are not supported");
                int64_t d = constInt();
                if (d < 1 || d > (16 << 20)) fail(at, "Invalid array size");
                t.dims.push_back((int)d);
                expect("]");
            }
            if (open) {
                if (!is("=")) fail(at, "Array size missing");
                t.dims[0] = countInit();
            }
            Var v;
            v.t = t;
            v.cnst = cnst;
            v.id = id;
            v.off = alloc(t);
            if (t.k == Msg && (id || ch)) {
                int cnt = size(t) / (int)sizeof(MsgObj);
                for (int i = 0; i < cnt; i++) {
                    auto* m = (MsgObj*)&out.mem[v.off + i * sizeof(MsgObj)];
                    if (id) m->id = id;
                    m->ch = (uint16_t)ch;
                }
            }
            Var& ref = define(at, n, v);
            if (accept("=")) {
                size_t b = code.size(), ob = barrier;
                barrier = b;
                dynamic = false;
                if (cnst && t.scalar()) {
                    // keep the value for constant expressions
                    size_t s = p;
                    Val e = rv(ternary());
                    if (code.size() == b + 1 && code.back().op == PUSH && isNum(e.t.k)) ref.known = true, ref.v = convert(e.t.k, t.k, code.back().v);
                    code.resize(b);
                    lines.resize(b);
                    p = s;
                    barrier = b;
                }
                initMem(t, ref.off, !stack);
                // CAPL locals are static: initialized once. Only non-constant initializers run in place.
                if (global || (!dynamic && !stack)) {
                    for (size_t i = b; i < code.size(); i++) initCode.push_back({code[i], lines[i]});
                    code.resize(b);
                    lines.resize(b);
                    barrier = ob;
                } else barrier = code.size();
            }
        } while (accept(","));
        expect(";");
    }
    int countInit() {
        if (peek().k == Tok::Str) return (int)peek().s.size() + 1;
        size_t q = p + 1;
        if (toks[q].s != "{") fail("Initializer list expected");
        int d = 0, n = 0;
        bool any = false;
        for (; q < toks.size(); q++) {
            const Tok& t = toks[q];
            if (t.k == Tok::P && (t.s == "{" || t.s == "(")) { if (d++) any = true; continue; }
            if (t.k == Tok::P && (t.s == "}" || t.s == ")")) { if (!--d) break; continue; }
            if (t.k == Tok::P && t.s == "," && d == 1) { n++; any = false; continue; }
            any = true;
        }
        if (n + any < 1) fail("Empty initializer list");
        return n + any;
    }
    Type structDef() {
        p++;
        StructDef s;
        if (cur().k == Tok::Id) s.name = ident();
        expect("{");
        while (!accept("}")) {
            Type b;
            if (!baseType(b) || b.k == Void) fail("Expected a field declaration, found " + show());
            uint32_t id;
            int ch;
            objectSpec(b, id, ch);
            do {
                Type t = b;
                std::string n = ident();
                while (accept("[")) {
                    int64_t d = constInt();
                    if (d < 1 || d > (16 << 20)) fail("Invalid array size");
                    t.dims.push_back((int)d);
                    expect("]");
                }
                s.f.push_back({n, t, s.size});
                s.size += size(t);
            } while (accept(","));
            expect(";");
        }
        Type t;
        t.k = Struct;
        t.aux = (int)structs.size();
        structs.push_back(s);
        if (!s.name.empty()) structIdx[s.name] = t.aux;
        return t;
    }
    Type enumDef() {
        p++;
        if (cur().k == Tok::Id) enums.insert(ident());
        expect("{");
        int64_t v = 0;
        while (!is("}")) {
            const Tok at = cur();
            std::string n = ident();
            if (accept("=")) v = constInt();
            Var x;
            x.t.k = I32;
            x.cnst = x.known = true;
            x.v.i = v++;
            define(at, n, x);
            if (!accept(",")) break;
        }
        expect("}");
        Type t;
        t.k = I32;
        return t;
    }

    // ---- top level ----
    void top() {
        int inc = 0;
        while (cur().k != Tok::End) {
            size_t start = p;
            try {
                if (isId("includes") && peek().s == "{") { p += 2; inc++; }  // the lexer has spliced the included files in here
                else if (inc && is("}")) { p++; inc--; }
                else if (isId("variables") && peek().s == "{") {
                    p += 2;
                    while (!accept("}")) {
                        if (cur().k == Tok::End) fail("Missing '}' after variables");
                        size_t d = p;
                        try { declaration(true); }
                        catch (Error& e) {
                            report(e);
                            p = d;
                            while (cur().k != Tok::End && !is(";") && !(is("}") && peek().k != Tok::P)) p++;
                            accept(";");
                        }
                    }
                } else if (isId("on")) handler();
                else function();
            } catch (Error& e) {
                report(e);
                p = start;
                while (cur().k != Tok::End && !is("{")) p++;
                if (cur().k == Tok::End) return;
                try { skipBraces(); } catch (Error&) { return; }
            }
        }
    }
    int newFunc(const std::string& n, const Tok& at) {
        Func f;
        f.name = n;
        f.file = files[at.file];
        f.line = at.line;
        out.func.push_back(f);
        return (int)out.func.size() - 1;
    }
    void function() {
        const Tok at = cur();
        bool test = false;
        FnSig s;
        s.ret.k = Void;
        while (isId("export") || isId("testfunction") || isId("inline") || isId("static")) p++;
        if (acceptId("testcase")) test = true;
        Type t;
        if (baseType(t)) s.ret = t;
        if (!(s.ret.k == Void || isNum(s.ret.k))) fail(at, "Unsupported return type");
        std::string n = ident();
        expect("(");
        if (!accept(")")) {
            do {
                if (isId("void") && peek().s == ")") { p++; break; }
                acceptId("const");
                Param a;
                if (!baseType(a.t) || a.t.k == Void) fail("Expected a parameter type, found " + show());
                uint32_t id;
                int ch;
                objectSpec(a.t, id, ch);
                a.byRef = accept("&") || !isNum(a.t.k);
                a.name = ident();
                while (accept("[")) {
                    a.byRef = true;
                    if (is("]")) {
                        if (!a.t.dims.empty()) fail("Inner array dimensions need a size");
                        a.t.dims.push_back(-1);
                    } else a.t.dims.push_back((int)constInt());
                    expect("]");
                }
                s.p.push_back(a);
            } while (accept(","));
            expect(")");
        }
        if (fns.count(n)) fail(at, "Function " + n + " is already defined (overloading is not supported)");
        s.idx = newFunc(n, at);
        out.func[s.idx].nargs = (int)s.p.size();
        out.func[s.idx].ret = s.ret.k;
        out.func[s.idx].isTest = test;
        fns[n] = s;
        bodies.push_back({p, s.idx, s.p, {}, false});
        skipBraces();
    }

    void handler() {
        const Tok at = cur();
        p++;
        std::string k = ident();
        std::vector<Handler> hs;
        Type th;
        bool hasTh = false;
        auto add = [&](Handler::Kind kind) -> Handler& { hs.push_back({kind}); return hs.back(); };
        if (k == "start") add(Handler::Start);
        else if (k == "preStart") add(Handler::PreStart);
        else if (k == "stopMeasurement") add(Handler::StopM);
        else if (k == "preStop") add(Handler::PreStop);
        else if (k == "errorFrame") add(Handler::ErrorFrame);
        else if (k == "message") {
            hasTh = true;
            th.k = Msg;
            int cnt = 0, idx = -1;
            do {
                Handler& h = add(Handler::Message);
                h.ch = channelPrefix();
                if (accept("*")) h.any = true;
                else if (cur().k == Tok::Int) {
                    h.lo = h.hi = idLiteral();
                    if (accept("-")) h.hi = idLiteral();
                    if (h.lo == h.hi) for (size_t i = 0; i < dbc.msg.size(); i++) if (dbc.msg[i].id == (h.lo & 0x1FFFFFFF) && dbc.msg[i].ext == (h.lo >> 31 != 0)) idx = (int)i;
                } else {
                    const Tok n = cur();
                    std::string s = ident();
                    while (accept(".") || accept("::")) s = ident();
                    idx = dbcIndex(s);
                    if (idx < 0) fail(n, "Message " + s + " is not in the loaded DBC files");
                    h.lo = h.hi = dbc.msg[idx].id | (dbc.msg[idx].ext ? 0x80000000u : 0);
                }
                cnt++;
            } while (accept(","));
            if (cnt == 1 && !hs[0].any) th.aux = idx;
        } else if (k == "timer") {
            const Tok n = cur();
            Var* v = find(ident());
            if (!v || (v->t.k != Timer && v->t.k != MsTimer)) fail(n, "Unknown timer " + n.s);
            Handler& h = add(Handler::TimerEv);
            h.lo = v->off;
            h.hi = v->off + size(v->t) - 1;
            hasTh = true;
            th.k = v->t.k;
        } else if (k == "key") {
            Handler& h = add(Handler::Key);
            if (accept("*")) h.any = true;
            else if (cur().k == Tok::Chr) h.lo = (uint8_t)toks[p++].i;
            else {
                static const std::map<std::string, int> keys = {{"F1", 0x170}, {"F2", 0x171}, {"F3", 0x172}, {"F4", 0x173}, {"F5", 0x174}, {"F6", 0x175}, {"F7", 0x176}, {"F8", 0x177}, {"F9", 0x178}, {"F10", 0x179}, {"F11", 0x17A}, {"F12", 0x17B}};
                const Tok n = cur();
                auto it = keys.find(ident());
                if (it == keys.end()) fail(n, "Unsupported key " + n.s);
                h.lo = it->second;
            }
            hasTh = true;
            th.k = I32;
        } else if (k == "diagResponse") {
            Handler& h = add(Handler::DiagResponse);
            if (accept("*")) h.any = true;
            else h.lo = qualifier(dotted());
            hasTh = true;
            th.k = DiagResp;
        } else if (k == "signal" || k == "signal_change" || k == "signal_update") {
            Handler& h = add(Handler::Signal);
            h.onChange = k != "signal_update";
            signalRef(h.msg, h.sig);
            hasTh = true;
            th.k = F64;
        } else if (k == "sysvar" || k == "sysvar_change" || k == "sysvar_update") {
            Handler& h = add(Handler::SysVar);
            h.onChange = k != "sysvar_update";
            accept("@");
            h.lo = sysvar();
            hasTh = true;
            th.k = F64;
        } else {
            warn("'on " + k + "' is not supported by this tool; the handler will never run");
            while (!is("{") && cur().k != Tok::End) p++;
            skipBraces();
            return;
        }
        std::string name = "on " + k;
        if (hs[0].kind == Handler::TimerEv || hs[0].kind == Handler::Message) name += " " + toks[p - 1].s;
        int f = newFunc(name, at);
        for (auto& h : hs) {
            h.func = f;
            out.handler.push_back(h);
        }
        bodies.push_back({p, f, {}, th, hasTh});
        skipBraces();
    }

    void body(Body& b) {
        p = b.tok;
        thisT = b.thisT;
        hasThis = b.hasThis;
        retT = Type{};
        retT.k = out.func[b.func].ret;
        loops.clear();
        switches = 0;
        scopes.resize(1);
        scopes.emplace_back();
        for (size_t i = 0; i < b.params.size(); i++) {
            Var v;
            v.t = b.params[i].t;
            v.slot = (int)i;
            v.byRef = b.params[i].byRef;
            define(cur(), b.params[i].name, v);
        }
        out.func[b.func].entry = (int)code.size();
        barrier = code.size();
        block();
        if (retT.k != Void) { pushI(0); emit({RETV}); }
        else emit({RET});
        scopes.resize(1);
    }

    // ---- statements ----
    void block() {
        expect("{");
        scopes.emplace_back();
        while (!accept("}")) {
            if (cur().k == Tok::End) fail("Missing '}'");
            statement();
        }
        scopes.pop_back();
    }
    void cond() {
        expect("(");
        Val v = rv(expr());
        truth(v);
        expect(")");
    }
    void truth(const Val& v) {
        need(v);
        if (v.t.k == F64) { Value z; z.f = 0; push(z, F64); bin(NE, F64); }
    }
    void breakTo(Loop& l) { for (size_t j : l.brk) patch(j); }
    void discard(const Val& v) {
        if (v.k == Val::Addr || (v.k == Val::Prop && v.hasRef) || (v.k == Val::R && v.t.k != Void)) emit({POP});
    }
    void exprList(const char* stop) {
        if (is(stop)) return;
        do discard(assign()); while (accept(","));
    }
    void statement() {
        if (is("{")) return block();
        if (accept(";")) return;
        if (startsType()) return declaration(false);
        if (acceptId("if")) {
            cond();
            size_t j = jump(JZ);
            statement();
            if (acceptId("else")) {
                size_t e = jump(JMP);
                patch(j);
                statement();
                patch(e);
            } else patch(j);
        } else if (acceptId("while")) {
            size_t s = code.size();
            barrier = s;
            cond();
            size_t j = jump(JZ);
            loops.push_back({{}, {}, switches, false});
            statement();
            for (size_t c : loops.back().cont) code[c].a = (int)s - (int)c;
            jumpTo(JMP, s);
            patch(j);
            breakTo(loops.back());
            loops.pop_back();
        } else if (acceptId("do")) {
            size_t s = code.size();
            barrier = s;
            loops.push_back({{}, {}, switches, false});
            statement();
            for (size_t c : loops.back().cont) patch(c);
            if (!acceptId("while")) fail("Expected 'while'");
            cond();
            expect(";");
            jumpTo(JNZ, s);
            breakTo(loops.back());
            loops.pop_back();
        } else if (acceptId("for")) {
            expect("(");
            scopes.emplace_back();
            if (startsType()) {
                // unlike other locals, a loop variable must be set on every entry
                Type t;
                if (!baseType(t) || !isNum(t.k)) fail("Invalid loop variable");
                const Tok at = cur();
                Var v;
                v.t = t;
                std::string n = ident();
                v.off = alloc(t);
                uint32_t off = define(at, n, v).off;
                expect("=");
                pushRef(off, 1);
                Val l;
                l.k = Val::Addr;
                l.t = t;
                store(l, at, rv(ternary()));
                emit({POP});
            } else exprList(";");
            expect(";");
            size_t s = code.size();
            barrier = s;
            size_t j = SIZE_MAX;
            if (!is(";")) {
                truth(rv(expr()));
                j = jump(JZ);
            }
            expect(";");
            size_t step = p;
            int d = 0;
            while (cur().k != Tok::End && !(is(")") && d == 0)) {
                if (is("(")) d++;
                if (is(")")) d--;
                p++;
            }
            expect(")");
            loops.push_back({{}, {}, switches, false});
            statement();
            for (size_t c : loops.back().cont) patch(c);
            size_t after = p;
            p = step;
            exprList(")");
            if (!is(")")) fail("Expected ')'");
            p = after;
            jumpTo(JMP, s);
            if (j != SIZE_MAX) patch(j);
            breakTo(loops.back());
            loops.pop_back();
            scopes.pop_back();
        } else if (acceptId("switch")) {
            expect("(");
            Val v = rv(expr());
            need(v);
            if (!isInt(v.t.k)) fail("switch needs an integer expression");
            expect(")");
            size_t disp = jump(JMP);
            expect("{");
            switches++;
            loops.push_back({{}, {}, switches, true});
            scopes.emplace_back();
            std::vector<std::pair<int64_t, size_t>> cases;
            size_t def = SIZE_MAX;
            while (!accept("}")) {
                if (cur().k == Tok::End) fail("Missing '}'");
                if (acceptId("case")) {
                    int64_t c = constInt();
                    expect(":");
                    for (auto& o : cases) if (o.first == c) fail(strf("Duplicate case %lld", (long long)c));
                    cases.push_back({c, code.size()});
                    barrier = code.size();
                } else if (acceptId("default")) {
                    expect(":");
                    def = code.size();
                    barrier = code.size();
                } else statement();
            }
            scopes.pop_back();
            size_t out1 = jump(JMP);
            patch(disp);
            for (auto& c : cases) {
                emit({DUP});
                pushI(c.first, I64);
                emit({EQ, I64});
                jumpTo(JNZ, c.second);
            }
            if (def != SIZE_MAX) jumpTo(JMP, def);
            patch(out1);
            breakTo(loops.back());
            emit({POP});
            loops.pop_back();
            switches--;
        } else if (isId("break")) {
            if (loops.empty()) fail("break outside of a loop or switch");
            p++;
            loops.back().brk.push_back(jump(JMP));
            expect(";");
        } else if (isId("continue")) {
            Loop* l = nullptr;
            for (size_t i = loops.size(); i--;) if (!loops[i].isSwitch) { l = &loops[i]; break; }
            if (!l) fail("continue outside of a loop");
            p++;
            for (int i = l->sw; i < switches; i++) emit({POP});
            l->cont.push_back(jump(JMP));
            expect(";");
        } else if (acceptId("return")) {
            if (is(";")) {
                if (retT.k != Void) fail("return needs a value");
                emit({RET});
            } else {
                const Tok at = cur();
                Val v = rv(expr());
                if (retT.k == Void) fail(at, "This function does not return a value");
                need(v);
                conv(v.t.k, retT.k);
                emit({RETV});
            }
            expect(";");
            barrier = code.size();
        } else {
            discard(assign());
            while (accept(",")) discard(assign());
            expect(";");
        }
    }

    // ---- expressions ----
    void need(const Val& v) {
        if (!(v.k == Val::R && v.t.scalar())) fail(v.t.k == Void ? "Expression has no value" : "A numeric value is required here");
    }
    Val rv(Val v) {  // load
        if (v.k == Val::Addr) {
            if (v.t.scalar()) {
                if (code.size() > barrier && code.back().op == PUSHR) {
                    uint32_t o = refOff(code.back().v);
                    code.back() = Ins{LDG, v.t.k};
                    code.back().a = (int)o;
                } else emit({LD, v.t.k});
            }
        } else if (v.k == Val::Slot) {
            Ins i{LDS};
            i.a = v.slot;
            emit(i);
        } else if (v.k == Val::Prop) {
            if (v.get.op == NOP) fail("This attribute cannot be read");
            emit(v.get);
        }
        v.k = Val::R;
        return v;
    }
    static TK promote(TK k) { return k < I32 && isInt(k) ? I32 : k; }
    static TK common(TK a, TK b) {
        if (a == F64 || b == F64) return F64;
        return std::max(promote(a), promote(b));  // enum order matches C rank order
    }
    Val num(TK k) { Val v; v.t.k = k; return v; }

    Val expr() {
        Val v = assign();
        while (is(",")) { discard(v); p++; v = assign(); }
        return v;
    }
    // Stack: [target ref] value -> value
    Val store(const Val& l, const Tok& at, const Val& r) {
        if (l.cnst) fail(at, "A constant cannot be changed");
        need(r);
        conv(r.t.k, l.t.k);
        if (l.k == Val::Slot) {
            Ins i{STS, l.t.k};
            i.a = l.slot;
            emit(i);
        } else if (l.k == Val::Prop) {
            if (l.set.op == NOP) fail(at, "This attribute is read-only");
            emit(l.set);
        } else if (l.k == Val::Addr) {
            emit({ST, l.t.k, (uint16_t)l.sys});
        }
        return num(l.t.k);
    }
    void arith(Op o, TK a, TK b, TK& res) {
        if (o == SHL || o == SHR) {
            if (!isInt(a) || !isInt(b)) fail("Shift needs integer operands");
            res = promote(a);
            bin(o, res);
            return;
        }
        TK c = common(a, b);
        if (c == F64 && (o == AND || o == OR || o == XOR || o == MOD)) fail("This operator needs integer operands");
        conv(a, c, 1);
        conv(b, c);
        res = o >= EQ && o <= GE ? I32 : c;
        bin(o, c);
    }
    Val assign() {
        Val l = ternary();
        if (cur().k != Tok::P) return l;
        static const std::map<std::string, Op> m = {{"=", NOP}, {"+=", ADD}, {"-=", SUB}, {"*=", MUL}, {"/=", DIV}, {"%=", MOD}, {"&=", AND}, {"|=", OR}, {"^=", XOR}, {"<<=", SHL}, {">>=", SHR}};
        auto it = m.find(cur().s);
        if (it == m.end()) return l;
        const Tok at = cur();
        if (l.k == Val::R) fail("The left side cannot be assigned");
        p++;
        if (it->second == NOP) {
            if (!l.t.scalar()) {  // object copy
                Val r = assign();
                if (l.k != Val::Addr || r.k != Val::Addr || l.t.array() || r.t.array() || l.t.k != r.t.k || (l.t.k == Struct && l.t.aux != r.t.aux) || l.t.k == Timer || l.t.k == MsTimer)
                    fail(at, "These objects cannot be assigned");
                Ins i{COPY, l.t.k};
                i.a = size(l.t);
                emit(i);
                return num(Void);
            }
            return store(l, at, rv(assign()));
        }
        if (!l.t.scalar()) fail(at, "A numeric variable is required on the left side");
        load2(l);
        Val r = rv(assign());
        need(r);
        TK res;
        arith(it->second, l.t.k, r.t.k, res);
        return store(l, at, num(res));
    }
    // Loads the value but keeps the reference for a later store.
    void load2(const Val& l) {
        if (l.k == Val::Addr) { emit({DUP}); emit({LD, l.t.k}); }
        else if (l.k == Val::Slot) { Ins i{LDS}; i.a = l.slot; emit(i); }
        else {
            if (l.get.op == NOP) fail("This attribute cannot be read");
            if (l.hasRef) emit({DUP});
            emit(l.get);
        }
    }
    Val ternary() {
        Val c = binary(0);
        if (!is("?")) return c;
        p++;
        truth(rv(c));
        size_t j = jump(JZ);
        barrier = code.size();
        Val a = rv(assign());
        need(a);
        size_t cv = emit({NOP});
        size_t e = jump(JMP);
        expect(":");
        patch(j);
        Val b = rv(ternary());
        need(b);
        TK t = common(a.t.k, b.t.k);
        conv(b.t.k, t);
        code[cv].op = CONV;
        code[cv].t = t;
        code[cv].a = a.t.k;
        patch(e);
        return num(t);
    }
    Val binary(int lvl) {
        struct L { const char* s; Op o; };
        static const std::vector<std::vector<L>> tab = {
            {{"||", OR}}, {{"&&", AND}}, {{"|", OR}}, {{"^", XOR}}, {{"&", AND}}, {{"==", EQ}, {"!=", NE}}, {{"<", LT}, {"<=", LE}, {">", GT}, {">=", GE}}, {{"<<", SHL}, {">>", SHR}}, {{"+", ADD}, {"-", SUB}}, {{"*", MUL}, {"/", DIV}, {"%", MOD}}};
        if (lvl == (int)tab.size()) return unary();
        Val l = binary(lvl + 1);
        for (;;) {
            const L* m = nullptr;
            if (cur().k == Tok::P) for (auto& x : tab[lvl]) if (cur().s == x.s) m = &x;
            if (!m) return l;
            l = rv(l);
            if (lvl < 2) {
                boolean(l);
                p++;
                emit({DUP});
                size_t j = jump(lvl == 0 ? JNZ : JZ);
                emit({POP});
                barrier = code.size();
                boolean(rv(binary(lvl + 1)));
                patch(j);
                l = num(I32);
                continue;
            }
            need(l);
            p++;
            Val r = rv(binary(lvl + 1));
            need(r);
            TK res;
            arith(m->o, l.t.k, r.t.k, res);
            l = num(res);
        }
    }
    void boolean(const Val& v) {
        need(v);
        Value z{};
        if (v.t.k == F64) z.f = 0;
        push(z, v.t.k);
        bin(NE, v.t.k);
    }
    Val unary() {
        const Tok at = cur();
        if (accept("+")) { Val v = rv(unary()); need(v); return v; }
        if (accept("-")) {
            Val v = rv(unary());
            need(v);
            TK t = promote(v.t.k);
            if (constAt(1)) {
                auto& i = code.back();
                if (t == F64) i.v.f = -i.v.f;
                else i.v.i = wrap(t, (int64_t)(0 - i.v.u));
                i.t = t;
            } else emit({NEG, t});
            return num(t);
        }
        if (accept("~")) {
            Val v = rv(unary());
            need(v);
            if (!isInt(v.t.k)) fail(at, "~ needs an integer operand");
            TK t = promote(v.t.k);
            if (constAt(1)) code.back().v.i = wrap(t, ~code.back().v.i), code.back().t = t;
            else emit({NOT, t});
            return num(t);
        }
        if (accept("!")) {
            truth(rv(unary()));
            emit({LNOT});
            return num(I32);
        }
        if (is("++") || is("--")) {
            int d = is("++") ? 1 : -1;
            p++;
            return incdec(unary(), at, d, false);
        }
        if (is("(") && peek().k == Tok::Id) {
            size_t s = p++;
            Type t;
            if (startsType() && baseType(t) && isNum(t.k) && accept(")")) {
                Val v = rv(unary());
                need(v);
                conv(v.t.k, t.k);
                return num(t.k);
            }
            p = s;
        }
        return postfix(primary());
    }
    Val incdec(Val v, const Tok& at, int d, bool post) {
        if (v.k == Val::R || !v.t.scalar()) fail(at, "++/-- needs a numeric variable");
        if (v.cnst) fail(at, "A constant cannot be changed");
        if (v.k == Val::Prop || v.sys) {
            load2(v);
            pushI(d);
            TK r;
            arith(ADD, v.t.k, I32, r);
            v = store(v, at, num(r));
            if (post) { pushI(d); arith(SUB, v.t.k, I32, r); v = num(r); }
            return v;
        }
        Ins i{v.k == Val::Slot ? INCS : INC, v.t.k};
        i.c = post;
        i.a = v.k == Val::Slot ? v.slot : 0;
        i.v.i = d;
        emit(i);
        return num(v.t.k);
    }
    Val postfix(Val v) {
        for (;;) {
            const Tok at = cur();
            if (accept("[")) {
                if (v.k != Val::Addr || !v.t.array()) fail(at, "Only arrays can be indexed");
                Val i = rv(expr());
                need(i);
                if (!isInt(i.t.k)) fail(at, "The array index must be an integer");
                expect("]");
                Type e = v.t.elem();
                int stride = size(e), cnt = e.array() ? e.dims[0] : 1;
                if (constAt(1) && code.size() >= barrier + 2 && code[code.size() - 2].op == PUSHR) {
                    int64_t k = code.back().v.i;
                    Value base = code[code.size() - 2].v;
                    if (k < 0 || k >= refCount(base)) fail(at, strf("Array index %lld is out of range (size %u)", (long long)k, refCount(base)));
                    code.pop_back();
                    lines.pop_back();
                    code.back().v = makeRef(refOff(base) + (uint32_t)k * stride, cnt);
                } else {
                    Ins x{INDEX};
                    x.a = stride;
                    x.v.i = cnt;
                    emit(x);
                }
                v.t = e;
            } else if (accept(".")) v = member(v);
            else if (is("++") || is("--")) {
                int d = is("++") ? 1 : -1;
                p++;
                v = incdec(v, at, d, true);
            } else return v;
        }
    }
    static std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
    void offset(uint32_t o, uint32_t cnt = 1) {  // ref -> ref + constant
        if (code.size() > barrier && code.back().op == PUSHR) { code.back().v = makeRef(refOff(code.back().v) + o, cnt); return; }
        Ins i{MDATA};
        i.a = (int)o;
        i.v.i = cnt;
        i.c = 1;
        emit(i);
    }
    Val member(Val v) {
        const Tok at = cur();
        if (v.k != Val::Addr || v.t.array()) fail(at, "This value has no attributes");
        std::string n = ident();
        Val r;
        r.k = Val::Addr;
        if (v.t.k == Struct) {
            for (auto& f : structs[v.t.aux].f) if (f.name == n) {
                offset(f.off, f.t.array() ? f.t.dims[0] : 1);
                r.t = f.t;
                r.cnst = v.cnst;
                return r;
            }
            fail(at, "Struct " + structs[v.t.aux].name + " has no field " + n);
        }
        if (v.t.k != Msg) fail(at, "This object has no attribute " + n);
        // signals take precedence over selectors, like in CAPL
        if (v.t.aux >= 0) {
            auto& d = dbc.msg[v.t.aux];
            for (size_t i = 0; i < d.sig.size(); i++) if (d.sig[i].name == n) {
                bool phys = false;
                if (is(".") && peek().k == Tok::Id) {
                    p++;
                    std::string s = ident();
                    if (s == "phys") phys = true;
                    else if (s != "raw") fail("Unsupported signal attribute " + s);
                }
                r.k = Val::Prop;
                r.hasRef = true;
                r.t.k = phys || d.sig[i].floatType ? F64 : d.sig[i].sign ? I64 : U64;
                if (!phys && !d.sig[i].floatType && d.sig[i].len <= 32) r.t.k = d.sig[i].sign ? I32 : U32;
                r.get = {SIGGET, r.t.k, (uint16_t)phys, v.t.aux};
                r.get.v.i = (int64_t)i;
                r.set = r.get;
                r.set.op = SIGSET;
                return r;
            }
        }
        std::string l = lower(n);
        auto field = [&](size_t off, TK k) { offset((uint32_t)off); r.t.k = k; return r; };
        static const std::map<std::string, TK> acc = {{"byte", U8}, {"char", I8}, {"word", U16}, {"int", I16}, {"dword", U32}, {"long", I32}, {"qword", U64}, {"int64", I64}, {"float", F64}};
        auto a = acc.find(l);
        if (a != acc.end()) {
            expect("(");
            Val i = rv(expr());
            need(i);
            if (!isInt(i.t.k)) fail("The byte offset must be an integer");
            expect(")");
            Ins x{MDATA};
            x.a = sizeK(a->second);
            emit(x);
            r.t.k = a->second;
            return r;
        }
        if (l == "id") return field(offsetof(MsgObj, id), U32);
        if (l == "dir") return field(offsetof(MsgObj, dir), U8);
        if (l == "dlc") return field(offsetof(MsgObj, dlc), U8);
        if (l == "fdf" || l == "edl") return field(offsetof(MsgObj, fd), U8);
        if (l == "brs") return field(offsetof(MsgObj, brs), U8);
        if (l == "esi") return field(offsetof(MsgObj, esi), U8);
        if (l == "rtr") return field(offsetof(MsgObj, rtr), U8);
        if (l == "can" || l == "msgchannel") return field(offsetof(MsgObj, ch), U16);
        if (l == "time_ns") { r = field(offsetof(MsgObj, t), I64); r.cnst = true; return r; }
        r.k = Val::Prop;
        r.hasRef = true;
        if (l == "datalength") { r.t.k = U8; r.get = {DLGET}; r.set = {DLSET}; return r; }
        if (l == "time") { r.t.k = U32; r.get = {TIMEGET}; return r; }
        fail(at, "Unknown message attribute or signal " + n);
    }

    uint32_t sysvar() {
        std::string n = ident();
        while (accept("::")) n += "::" + ident();
        if (n.rfind("sysvar::", 0) == 0) n = n.substr(8);
        auto it = sysvars.find(n);
        if (it != sysvars.end()) return it->second;
        Type t;
        t.k = F64;
        return sysvars[n] = alloc(t);
    }
    // [CANn::][Message::]Signal
    void signalRef(int& mi, int& si) {
        const Tok at = cur();
        channelPrefix();
        std::string a = ident(), b;
        while (accept("::") || accept(".")) b = a, a = ident();
        mi = si = -1;
        for (size_t i = 0; i < dbc.msg.size(); i++) {
            if (!b.empty() && dbc.msg[i].name != b) continue;
            for (size_t k = 0; k < dbc.msg[i].sig.size(); k++) if (dbc.msg[i].sig[k].name == a) {
                if (mi >= 0) fail(at, "Signal " + a + " is ambiguous, write Message::" + a);
                mi = (int)i;
                si = (int)k;
            }
        }
        if (mi < 0) fail(at, "Signal " + a + " is not in the loaded DBC files");
    }

    Val primary() {
        const Tok t = cur();
        Val r;
        if (t.k == Tok::Int) {
            p++;
            TK k = t.i >= 0 && t.i <= 0x7FFFFFFF ? I32 : (uint64_t)t.i <= 0xFFFFFFFFull ? U32 : t.i >= 0 ? I64 : U64;
            pushI(t.ext ? t.i | 0x80000000ll : t.i, t.ext ? U32 : k);
            return num(t.ext ? U32 : k);
        }
        if (t.k == Tok::Flt) { p++; Value v; v.f = t.f; push(v, F64); return num(F64); }
        if (t.k == Tok::Chr) { p++; pushI(t.i, I8); return num(I8); }
        if (t.k == Tok::Str) {
            p++;
            pushRef(strConst(t.s), (uint32_t)t.s.size() + 1);
            r.k = Val::Addr;
            r.t.k = I8;
            r.t.dims = {(int)t.s.size() + 1};
            r.cnst = true;
            return r;
        }
        if (accept("(")) { r = expr(); expect(")"); return r; }
        if (accept("$")) {
            if (acceptId("this")) return thisVal(t);
            int m, s;
            signalRef(m, s);
            dynamic = true;
            r.k = Val::Prop;
            r.t.k = F64;
            r.get = {VARGET, F64, 0, m};
            r.get.v.i = s;
            r.set = r.get;
            r.set.op = VARSET;
            return r;
        }
        if (accept("@")) {
            if (acceptId("this")) return thisVal(t);
            pushRef(sysvar(), 1);
            dynamic = true;
            r.k = Val::Addr;
            r.t.k = F64;
            r.sys = true;
            return r;
        }
        if (t.k != Tok::Id) fail("Unexpected " + show());
        p++;
        if (t.s == "this") return thisVal(t);
        if (is("(")) return call(t);
        if (Var* v = find(t.s)) {
            if (v->known) { push(v->v, v->t.k); return num(v->t.k); }
            r.t = v->t;
            r.cnst = v->cnst;
            if (v->slot >= 0) {
                dynamic = true;
                if (!v->byRef) { r.k = Val::Slot; r.slot = v->slot; return r; }
                Ins i{LDS};
                i.a = v->slot;
                emit(i);
                r.k = Val::Addr;
                return r;
            }
            if (scopes[0].find(t.s) == scopes[0].end() || &scopes[0][t.s] != v) dynamic = true;
            pushRef(v->off, v->t.array() ? v->t.dims[0] : 1);
            r.k = Val::Addr;
            return r;
        }
        static const std::map<std::string, int64_t> consts = {{"rx", 0}, {"RX", 0}, {"Rx", 0}, {"tx", 1}, {"TX", 1}, {"Tx", 1}, {"TXREQUEST", 2}};
        auto c = consts.find(t.s);
        if (c != consts.end()) { pushI(c->second); return num(I32); }
        if (t.s == "PI") { Value v; v.f = 3.14159265358979323846; push(v, F64); return num(F64); }
        fail(t, "Unknown name '" + t.s + "'");
    }
    Val thisVal(const Tok& t) {
        if (!hasThis) fail(t, "'this' is not available here");
        dynamic = true;
        emit({THIS});
        Val r;
        r.t = thisT;
        r.k = isNum(thisT.k) ? Val::R : Val::Addr;
        return r;
    }

    int argCount() const {  // tokens from the current '(' to its match
        int d = 0, n = 0;
        for (size_t q = p; q < toks.size(); q++) {
            const Tok& t = toks[q];
            if (t.k != Tok::P) { if (!n) n = 1; continue; }
            if (t.s == "(" || t.s == "[" || t.s == "{") { if (d++ && !n) n = 1; }
            else if (t.s == ")" || t.s == "]" || t.s == "}") { if (!--d) break; }
            else { if (!n) n = 1; if (t.s == "," && d == 1) n++; }
        }
        return n;
    }
    Val call(const Tok& at) {
        dynamic = true;
        auto f = fns.find(at.s);
        if (f != fns.end()) {
            const FnSig s = f->second;
            expect("(");
            for (size_t i = 0; i < s.p.size(); i++) {
                if (i) expect(",");
                const Tok a = cur();
                const Param& q = s.p[i];
                Val v = assign();
                if (!q.byRef) {
                    v = rv(v);
                    need(v);
                    conv(v.t.k, q.t.k);
                    continue;
                }
                bool ok = v.k == Val::Addr && v.t.dims.size() == q.t.dims.size();
                if (ok && isNum(q.t.k)) ok = isNum(v.t.k) && sizeK(v.t.k) == sizeK(q.t.k) && (v.t.k == F64) == (q.t.k == F64);
                else if (ok) ok = v.t.k == q.t.k && (q.t.k != Struct || v.t.aux == q.t.aux);
                for (size_t k = 1; ok && k < q.t.dims.size(); k++) ok = v.t.dims[k] == q.t.dims[k];
                if (!ok) fail(a, "Wrong type for parameter '" + q.name + "' of " + at.s);
            }
            if (!accept(")")) fail(strf("%s expects %zu argument(s)", at.s.c_str(), s.p.size()));
            Ins c{CALL};
            c.a = s.idx;
            emit(c);
            return num(s.ret.k);
        }
        if (at.s == "elcount" || at.s == "elCount") {
            expect("(");
            Val v = assign();
            if (v.k != Val::Addr || !v.t.array()) fail(at, "elcount needs an array");
            expect(")");
            emit({COUNT});
            return num(I32);
        }
        const BuiltinSig* bs = nullptr;
        int id = 0;
        for (auto& b : builtinSigs()) {
            if (lower(at.s) == lower(b.name)) { bs = &b; break; }
            id++;
        }
        if (!bs) fail(at, "Unknown function " + at.s + " (not defined and not supported by this tool)");
        int n = argCount();
        std::string alts = bs->sig, sig;
        bool found = false;
        for (size_t s = 0; !found;) {
            size_t e = std::min(alts.find('|', s), alts.size());
            std::string one = alts.substr(s, e - s);
            size_t opt = one.find('?');
            std::string flat = one;
            if (opt != std::string::npos) flat.erase(opt, 1);
            size_t mn = opt == std::string::npos ? flat.size() : opt, mx = flat.size();
            if (!flat.empty() && flat.back() == '*') { mx = 1000; if (mn == flat.size()) mn--; }
            if ((size_t)n >= mn && (size_t)n <= mx) { sig = flat; found = true; }
            if (e == alts.size()) break;
            s = e + 1;
        }
        if (!found) fail(at, strf("Wrong number of arguments for %s", at.s.c_str()));
        expect("(");
        std::vector<ArgT> types;
        for (int i = 0; i < n; i++) {
            if (i) expect(",");
            types.push_back(arg(i < (int)sig.size() ? sig[i] : '*', at.s, i + 1));
        }
        expect(")");
        Ins c{CALLB, bs->ret, (uint16_t)n, id};
        c.v.i = (int64_t)out.argT.size();
        out.argT.push_back(types);
        emit(c);
        return num(bs->ret);
    }
    ArgT arg(char k, const std::string& fn, int no) {
        const Tok at = cur();
        auto bad = [&](const char* what) { fail(at, strf("Argument %d of %s must be ", no, fn.c_str()) + what); };
        if (k == 'g') {
            accept("$");
            int m, s;
            signalRef(m, s);
            pushI((int64_t)m << 32 | s, I64);
            return {I64, false};
        }
        if (k == 'M' && at.k == Tok::Id && !find(at.s)) {
            int d = dbcIndex(at.s);
            if (d >= 0) {
                p++;
                pushI(dbc.msg[d].id | (dbc.msg[d].ext ? 0x80000000ll : 0), U32);
                return {U32, false};
            }
        }
        Val v = assign();
        if (k == '&') {
            if (v.k != Val::Addr || !v.t.scalar() || v.cnst || sizeK(v.t.k) != 4) bad("a long/dword variable");
            return {v.t.k, true};
        }
        if (v.k != Val::Addr || v.t.scalar()) v = rv(v);
        bool num = v.k == Val::R && v.t.scalar();
        bool arr = v.k == Val::Addr && v.t.dims.size() == 1;
        switch (k) {
        case 'M':
            if (v.k == Val::Addr && !v.t.array() && v.t.k == Msg) return {Msg, true};
            [[fallthrough]];
        case 'i':
            if (!num) bad("a number");
            conv(v.t.k, I64);
            return {v.t.k == F64 ? I64 : v.t.k, false};
        case 'f':
            if (!num) bad("a number");
            conv(v.t.k, F64);
            return {F64, false};
        case 's':
        case 'b':
            if (!arr || sizeK(v.t.k) != 1) bad("a char/byte array");
            break;
        case 'm':
            if (v.k != Val::Addr || v.t.array() || v.t.k != Msg) bad("a message");
            break;
        case 't':
            if (v.k != Val::Addr || v.t.array() || (v.t.k != Timer && v.t.k != MsTimer)) bad("a timer");
            break;
        case 'q':
        case 'r':
        case 'd':
            if (v.k != Val::Addr || v.t.array() || !((k != 'r' && v.t.k == DiagReq) || (k != 'q' && v.t.k == DiagResp))) bad(k == 'q' ? "a diagRequest" : k == 'r' ? "a diagResponse" : "a diagnostic object");
            break;
        default:
            if (!num && !(arr && sizeK(v.t.k) == 1)) bad("a number or a char array");
        }
        return {v.t.k, !num};
    }
};

}  // namespace

bool compile(const std::string& path, const Dbc& dbc, const DiagDefs& diag, Program& o, std::vector<Diagnostic>& msgs) {
    msgs.clear();
    bool ok = Compiler(dbc, diag, o, msgs).run(path);
    o.path = path;
    return ok;
}

}  // namespace bb::capl
