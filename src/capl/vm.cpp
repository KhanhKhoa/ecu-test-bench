#include "runtime.h"

namespace bb::capl {

static inline Value load(const uint8_t* p, TK t) {
    Value v;
    switch (t) {
    case I8: v.i = (int8_t)*p; break;
    case U8: v.i = *p; break;
    case I16: { int16_t x; memcpy(&x, p, 2); v.i = x; break; }
    case U16: { uint16_t x; memcpy(&x, p, 2); v.i = x; break; }
    case I32: { int32_t x; memcpy(&x, p, 4); v.i = x; break; }
    case U32: { uint32_t x; memcpy(&x, p, 4); v.i = x; break; }
    default: memcpy(&v, p, 8);
    }
    return v;
}
static inline size_t width(TK t) { return t <= U8 ? 1 : t <= U16 ? 2 : t <= U32 ? 4 : 8; }

Value Runtime::call(int f) {
    size_t base = sp_ - prog.func[f].nargs;
    if (++callDepth_ > 200) fail("Calls are nested too deeply");
    int pc = curPc_;
    exec(prog.func[f].entry, base);
    curPc_ = pc;
    callDepth_--;
    Value r{};
    if (prog.func[f].ret != Void) r = stack_[--sp_];
    return r;
}

// Script-to-script calls recurse into exec(); test cases and event handlers enter here as well.
void Runtime::exec(int pc, size_t fp) {
    const Ins* code = prog.code.data();
    if (sp_ + 64 > stack_.size()) fail("Stack overflow (endless recursion?)");
    Value* s = stack_.data() + sp_;  // s points to the next free slot
    Value* lim = stack_.data() + stack_.size() - 32;
    for (;; pc++) {
        const Ins& i = code[pc];
        switch (i.op) {
        case PUSH: case PUSHR: *s++ = i.v; break;
        case POP: s--; break;
        case DUP: *s = s[-1]; s++; break;
        case LDG: *s++ = load(&mem[i.a], i.t); break;
        case LD: curPc_ = pc; s[-1] = load(at(refOff(s[-1]), width(i.t)), i.t); break;
        case ST: {
            curPc_ = pc;
            uint32_t o = refOff(s[-2]);
            Value v = s[-1];
            uint8_t* p = at(o, width(i.t));
            bool changed = i.c && memcmp(p, &v, 8);
            memcpy(p, &v, width(i.t));
            s--;
            s[-1] = v;
            if (i.c) {
                sp_ = s - stack_.data();
                for (auto& h : prog.handler) if (h.kind == Handler::SysVar && h.lo == o && (changed || !h.onChange)) fire(h.func, v);
            }
            break;
        }
        case LDS: *s++ = stack_[fp + i.a]; break;
        case STS: s[-1].i = i.t == F64 ? s[-1].i : wrap(i.t, s[-1].i); stack_[fp + i.a] = s[-1]; break;
        case INC: case INCS: {
            curPc_ = pc;
            uint8_t* p = i.op == INC ? at(refOff(s[-1]), width(i.t)) : nullptr;
            Value o = p ? load(p, i.t) : stack_[fp + i.a], v;
            if (i.t == F64) v.f = o.f + (double)i.v.i;
            else v.i = wrap(i.t, (int64_t)(o.u + i.v.u));
            if (p) memcpy(p, &v, width(i.t));
            else stack_[fp + i.a] = v, s++;
            s[-1] = i.c ? o : v;
            break;
        }
        case INDEX: {
            uint64_t k = s[-1].u;
            Value r = s[-2];
            if (k >= refCount(r)) { curPc_ = pc; fail(strf("Array index %lld is out of range (size %u)", (long long)k, refCount(r))); }
            s--;
            s[-1] = makeRef(refOff(r) + (uint32_t)k * i.a, (uint32_t)i.v.i);
            break;
        }
        case COUNT: s[-1].i = refCount(s[-1]); break;
        case COPY: {
            curPc_ = pc;
            uint8_t* d = at(refOff(s[-2]), i.a);
            memmove(d, at(refOff(s[-1]), i.a), i.a);
            s -= 2;
            break;
        }
#define ARITH(OP, EXPR) case OP: if (i.t == F64) s[-2].f = s[-2].f EXPR s[-1].f; else s[-2].i = wrap(i.t, (int64_t)(s[-2].u EXPR s[-1].u)); s--; break;
        ARITH(ADD, +)
        ARITH(SUB, -)
        ARITH(MUL, *)
#undef ARITH
        case DIV: case MOD: case AND: case OR: case XOR: case SHL: case SHR: case EQ: case NE: case LT: case LE: case GT: case GE:
            if (!evalBin(i.op, i.t, s[-2], s[-1], s[-2])) { curPc_ = pc; fail("Division by zero"); }
            s--;
            break;
        case NEG: if (i.t == F64) s[-1].f = -s[-1].f; else s[-1].i = wrap(i.t, (int64_t)(0 - s[-1].u)); break;
        case NOT: s[-1].i = wrap(i.t, ~s[-1].i); break;
        case LNOT: s[-1].i = !s[-1].i; break;
        case CONV: s[-1 - i.c] = convert((TK)i.a, i.t, s[-1 - i.c]); break;
        case JMP: pc += i.a - 1; if (i.a < 0 && stopping.load(std::memory_order_relaxed)) throw StopRun{}; break;
        case JZ: if (!(--s)->i) pc += i.a - 1; break;
        case JNZ: if ((--s)->i) { pc += i.a - 1; if (i.a < 0 && stopping.load(std::memory_order_relaxed)) throw StopRun{}; } break;
        case CALL: {
            curPc_ = pc;
            sp_ = s - stack_.data();
            const Func& f = prog.func[i.a];
            if (f.isTest) runTest(i.a);
            else {
                Value r = call(i.a);
                if (f.ret != Void) stack_[sp_++] = r;
            }
            s = stack_.data() + sp_;
            break;
        }
        case CALLB: {
            curPc_ = pc;
            sp_ = s - stack_.data();
            Value r = callBuiltin(i.a, *this, s - i.c, prog.argT[i.v.i].data(), i.c);
            s -= i.c;
            if (i.t != Void) *s++ = r;
            curPc_ = pc;
            break;
        }
        case RET: sp_ = fp; return;
        case RETV: stack_[fp] = s[-1]; sp_ = fp + 1; return;
        case NOP: break;
        case THIS: *s++ = this_; break;
        case MDATA:
            curPc_ = pc;
            if (i.c) s[-1] = makeRef(refOff(s[-1]) + i.a, (uint32_t)i.v.i);
            else {
                uint64_t k = s[-1].u;
                if (k > (uint64_t)(64 - i.a)) fail(strf("Message byte offset %lld is out of range", (long long)k));
                s--;
                s[-1] = makeRef(refOff(s[-1]) + (uint32_t)(offsetof(MsgObj, data) + k), 1);
            }
            break;
        case SIGGET: {
            curPc_ = pc;
            auto& g = prog.dbc->msg[i.a].sig[(size_t)i.v.i];
            auto* m = (MsgObj*)at(refOff(s[-1]), sizeof(MsgObj));
            if (i.t == F64) {
                double v = g.phys(m->data, 64);
                s[-1].f = i.c || !g.factor ? v : (v - g.offset) / g.factor;
            } else s[-1].i = g.raw(m->data, 64);
            break;
        }
        case SIGSET: {
            curPc_ = pc;
            auto& g = prog.dbc->msg[i.a].sig[(size_t)i.v.i];
            auto* m = (MsgObj*)at(refOff(s[-2]), sizeof(MsgObj));
            if (i.t == F64) g.setPhys(m->data, 64, i.c ? s[-1].f : s[-1].f * g.factor + g.offset);
            else g.setRaw(m->data, 64, s[-1].i);
            s[-2] = s[-1];
            s--;
            break;
        }
        case DLGET: {
            curPc_ = pc;
            auto* m = (MsgObj*)at(refOff(s[-1]), sizeof(MsgObj));
            s[-1].i = m->fd ? dlcToLen(m->dlc) : std::min<int>(m->dlc, 8);
            break;
        }
        case DLSET:
            curPc_ = pc;
            ((MsgObj*)at(refOff(s[-2]), sizeof(MsgObj)))->dlc = lenToDlc((uint8_t)std::min<int64_t>(s[-1].u, 64));
            s[-2] = s[-1];
            s--;
            break;
        case TIMEGET: curPc_ = pc; s[-1].i = (uint32_t)(((MsgObj*)at(refOff(s[-1]), sizeof(MsgObj)))->t / 10000); break;
        case VARGET: (s++)->f = signal(i.a, (int)i.v.i); break;
        case VARSET:
            if (i.c == 0xFFFF) { s--; memcpy(&mem[i.a], s, width(i.t)); break; }
            curPc_ = pc;
            setSignal(i.a, (int)i.v.i, s[-1].f);
            break;
        }
        if (s >= lim) fail("Stack overflow");
    }
}

}  // namespace bb::capl
