// thin_emit_arm64_num.cpp - ARM64 code for functions that only work with numbers (audio.num).
//
// emit_arm64 keeps every value in a place on the stack and lets each operation fetch its operands from there. That is right for
// games, where a function is long and its loops are short of arithmetic. A sound filter is the other way round: a loop of a hundred
// multiplications that runs 48,000 times a second, on a core that starts one instruction a cycle. Here such a function gets what a
// compiler for numbers does: every value lives in a register for as long as it is needed (graph colouring over the whole function,
// constants and addresses of global arrays included), an operation names its three registers, and the instructions of a block are
// put in an order in which a result is not waited for.
//
// What it computes is the same, bit for bit: the same operations on the same operands, no fusing, no reordering of arithmetic, the
// same traps (budget, bounds) at the same places, the same calls. fp_aot_equal compares the two.
//
// It takes a function only when it knows every operation in it: numbers of 64 bits, f32, f64 and bool, global arrays of them, native
// and script calls with up to eight of each in registers. Anything else: false, and emit_arm64 does the function as before. It is
// switched on for the filters that ember_aot compiles, whose checks (budget on) and whose context (x19, a trap stub, no debug
// locations, no depth count) it expects; it is no part of level 2.
#include "thin_emit.hpp"

#if defined(__EMSCRIPTEN__)      // the web module makes no ARM64 code
namespace ember { bool emit_arm64_num(const ThinFunction&, const CodeGenCtx&, CompiledFn&) { return false; } uint64_t emit_arm64_num_made() { return 0; } }
#else

#include "arm64_emitter.hpp"
#include "audio_abi.hpp"
#include "codegen.hpp"
#include "context.hpp"
#include "sema.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ember {
namespace {

enum class M : uint8_t {
    Mov, MovI, FConst, GAddr,                          // d = a | imm | constant k | globals base + imm
    Add, Sub, Mul, And, Or, Xor, Shl, Shr, Sar,        // whole numbers
    AddI, SubI, ShlI, ShrI, SarI, AndMask, Neg, Inv,   // d = a op imm
    CSet, FCSet,                                       // d = a cc b (or imm)
    FAdd, FSub, FMul, FDiv, FAbs, FSqrt, FFloor, FSel, // FSel: a cc b ? a : b
    FWiden, FNarrow, FromI, FromU, ToI, ToU,
    Ld, LdX, St, StX,                                  // [a + imm], [a + b << log2 width]; the value of a store is c
    Chk, Budget, CallN, CallS, SampSt,
    SampBase, SampLen, SampLd,                         // where a channel's samples are (or 0), how many (or 0), one of them (or 0)
    Jmp, Br, BrCmp, BrFCmp, Ret, Trap
};
struct Ins {
    M op = M::Mov;
    int d = -1, a = -1, b = -1, c = -1;
    int64_t imm = 0;
    bool f32 = false, hasImm = false;   // hasImm: b is the number imm
    ArmCond cc = ArmCond::eq;
    std::vector<int> args;              // calls: the arguments; where the samples are: context, channel (context, place)
    const ThinInstr* in = nullptr;      // calls
    uint32_t t = 0, f = 0;              // branches
    const ThinTerm* term = nullptr;
};
struct Var { bool fp = false, f32 = false; int konst = -1; int64_t gaddr = -1; bool isImm = false; int64_t imm = 0; };   // konst, gaddr, isImm: what a value that is never written again can be made from
struct Refuse {};
[[noreturn]] void refuse() { throw Refuse{}; }

enum class Kind : uint8_t { None, I, U, B, S, D };
Kind kind_of(const Type* t) {
    if (!t || t->is_slice || t->is_lambda || t->array_len != 0 || !t->struct_name.empty() || t->is_fn_handle) return Kind::None;
    switch (t->prim) {
    case Prim::I64: return Kind::I;
    case Prim::U64: return Kind::U;
    case Prim::Bool: return Kind::B;
    case Prim::F32: return Kind::S;
    case Prim::F64: return Kind::D;
    default: return Kind::None;
    }
}
bool is_fp(Kind k) { return k == Kind::S || k == Kind::D; }

struct Bits {
    std::vector<uint64_t> w;
    explicit Bits(size_t n = 0) : w((n + 63) / 64, 0) {}
    bool get(int i) const { return (w[size_t(i) >> 6] >> (i & 63)) & 1; }
    void set(int i) { w[size_t(i) >> 6] |= uint64_t(1) << (i & 63); }
    void clr(int i) { w[size_t(i) >> 6] &= ~(uint64_t(1) << (i & 63)); }
    bool join(const Bits& o) { bool ch = false; for (size_t i = 0; i < w.size(); ++i) { const uint64_t n = w[i] | o.w[i]; if (n != w[i]) { w[i] = n; ch = true; } } return ch; }
    template <class F> void each(F f) const { for (size_t i = 0; i < w.size(); ++i) for (uint64_t x = w[i]; x; x &= x - 1) f(int(i * 64 + size_t(__builtin_ctzll(x)))); }
};

// registers: 0..31 whole numbers, 32..63 floats
constexpr int kF = 32;
constexpr int kGCaller[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 13, 14, 15}, kGCallee[] = {20, 21, 22, 23, 24, 25, 26, 27, 28};
constexpr int kFCaller[] = {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29}, kFCallee[] = {8, 9, 10, 11, 12, 13, 14, 15};
constexpr XReg kS0 = XReg::x9, kS1 = XReg::x10, kS2 = XReg::x11, kS3 = XReg::x12;   // never given to a value; also what a check or a call needs
constexpr ArmVReg kV0 = ArmVReg(30), kV1 = ArmVReg(31);

struct NumEmit {
    const ThinFunction& thf;
    const CodeGenCtx& ctx;
    Arm64Emitter e;
    std::vector<std::vector<Ins>> bl;       // by position in thf.blocks
    std::map<uint32_t, int> pos;            // block id -> position
    std::vector<int> depth;                 // loop depth of each block
    std::vector<Var> var;
    std::map<VReg, int> vv;                 // VReg -> value
    std::map<int32_t, int> sv;              // frame slot -> value
    std::map<VReg, Kind> vk;
    std::map<VReg, int> defs;
    std::map<VReg, int64_t> ki;             // VRegs that are a whole number known here
    std::map<VReg, std::pair<uint64_t, bool>> kf;   // ... and floats: bits, f32
    std::vector<std::pair<uint64_t, bool>> pool;
    std::map<std::pair<uint64_t, bool>, int> poolVar;
    std::map<int64_t, int> addrVar;
    std::map<int64_t, int> immVar;
    std::vector<Ins> entry;                 // constants that live in registers from the start of the function
    std::vector<int> loc;                   // value -> register, or -1 (on the stack or made anew)
    std::vector<int> spill;                 // value -> offset from sp, or -1
    std::vector<Label> lab;

    NumEmit(const ThinFunction& f, const CodeGenCtx& c) : thf(f), ctx(c) {}

    int newVar(bool fp, bool f32 = false) { Var v; v.fp = fp; v.f32 = f32; var.push_back(v); return int(var.size()) - 1; }

    // ---- reading the function ----
    static bool is_call(ThinOp op) { return op == ThinOp::CallNative || op == ThinOp::CallScript; }
    Kind def_kind(const ThinInstr& in) const {
        switch (in.op) {
        case ThinOp::Cmp: case ThinOp::Not: case ThinOp::ConstBool: return Kind::B;
        case ThinOp::IndexAddr: return Kind::I;
        case ThinOp::ConstFloat: { const Kind k = kind_of(in.meta.type); return k != Kind::None ? k : (in.meta.is_f32 ? Kind::S : Kind::D); }
        case ThinOp::CallNative: case ThinOp::CallScript: return kind_of(in.ret_type);
        default: return kind_of(in.meta.type);
        }
    }
    int vreg(VReg v) {
        auto it = vv.find(v);
        if (it != vv.end()) return it->second;
        auto k = vk.find(v);
        if (k == vk.end() || k->second == Kind::None) refuse();
        return vv[v] = newVar(is_fp(k->second), k->second == Kind::S);
    }
    int slot(int32_t off, Kind k) {
        if (k == Kind::None) refuse();
        auto it = sv.find(off);
        if (it != sv.end()) { if (var[size_t(it->second)].fp != is_fp(k) || var[size_t(it->second)].f32 != (k == Kind::S)) refuse(); return it->second; }
        return sv[off] = newVar(is_fp(k), k == Kind::S);
    }

    void loops() {
        const size_t n = bl.size();
        std::vector<std::vector<int>> pred(n), succ(n);
        for (size_t i = 0; i < n; ++i) for (int s : succs(i)) { succ[i].push_back(s); pred[size_t(s)].push_back(int(i)); }
        // dominators, the plain way: these functions have a few dozen blocks
        std::vector<Bits> dom(n, Bits(n));
        for (size_t i = 0; i < n; ++i) for (size_t j = 0; j < n; ++j) if (i != 0 || j == 0) dom[i].set(int(j));
        for (bool ch = true; ch;) {
            ch = false;
            for (size_t i = 1; i < n; ++i) {
                Bits d(n);
                bool first = true;
                for (int p : pred[i]) { if (first) { d = dom[size_t(p)]; first = false; } else for (size_t w = 0; w < d.w.size(); ++w) d.w[w] &= dom[size_t(p)].w[w]; }
                if (first) continue;
                d.set(int(i));
                if (d.w != dom[i].w) { dom[i] = d; ch = true; }
            }
        }
        depth.assign(n, 0);
        std::map<int, Bits> body;
        for (size_t i = 0; i < n; ++i) for (int s : succ[i]) if (dom[i].get(s)) {
            Bits& b = body.try_emplace(s, n).first->second;
            b.set(s);
            std::vector<int> st{int(i)};
            while (!st.empty()) { const int x = st.back(); st.pop_back(); if (b.get(x)) continue; b.set(x); for (int p : pred[size_t(x)]) st.push_back(p); }
        }
        for (auto& kv : body) kv.second.each([&](int x) { ++depth[size_t(x)]; });
        loopBody = std::move(body);
    }
    std::map<int, Bits> loopBody;      // header -> its blocks
    std::vector<int> succs(size_t i) const {
        const ThinTerm& t = thf.blocks[i].term;
        if (t.kind == TermKind::Jmp) return {pos.at(t.target)};
        if (t.kind == TermKind::Branch) return {pos.at(t.target), pos.at(t.false_target)};
        return {};
    }

    void check() {
        if (!ctx.use_context_reg || !ctx.trap_stub || ctx.debug_trap_locs || ctx.use_gc_env || ctx.emit_depth_checks || ctx.native_budget_recheck || !ctx.natives) refuse();
        if (thf.blocks.empty() || thf.frame.returns_struct_by_ptr || !thf.rodata.empty() || !thf.non_serializable_reason.empty()) refuse();
        if (thf.ret_type && !thf.ret_type->is_void() && kind_of(thf.ret_type) == Kind::None) refuse();
        int g = 0, f = 0;
        for (const auto& p : thf.frame.params) { const Kind k = p.ty ? kind_of(p.ty) : Kind::None; if (k == Kind::None) refuse(); (is_fp(k) ? f : g)++; }
        if (g > 8 || f > 8) refuse();
        for (size_t i = 0; i < thf.blocks.size(); ++i) pos[thf.blocks[i].id] = int(i);
        // the kind of every VReg, and that no slot is used in two ways
        std::set<int32_t> named;
        for (const auto& p : thf.frame.params) named.insert(p.off);
        for (const auto& b : thf.blocks) for (const auto& in : b.instrs) {
            if ((in.op == ThinOp::LoadFrame && in.src1 == 0) || (in.op == ThinOp::StoreFrame && in.src2 == 0)) named.insert(in.meta.frame_off);
            if (in.dst == 0) continue;
            ++defs[in.dst];
            Kind k = def_kind(in);
            if (in.op == ThinOp::Move && k == Kind::None) { auto it = vk.find(in.src1); if (it != vk.end()) k = it->second; }
            if (k == Kind::None) refuse();
            auto it = vk.find(in.dst);
            if (it != vk.end() && (is_fp(it->second) != is_fp(k) || (it->second == Kind::S) != (k == Kind::S))) refuse();
            vk[in.dst] = k;
        }
        for (const auto& b : thf.blocks) for (const auto& in : b.instrs)
            if (in.dst != 0 && in.op != ThinOp::LoadFrame && in.op != ThinOp::IndexAddr && in.meta.frame_off != 0 && named.count(in.meta.frame_off)) refuse();   // the home of a value is a variable's own slot
    }

    // ---- to machine operations ----
    std::vector<Ins>* out = nullptr;
    size_t cur = 0;
    std::map<int, int> alias;
    std::set<std::pair<int, int64_t>> checked;
    int re(int v) const { auto it = alias.find(v); return it != alias.end() ? it->second : v; }
    void wrote(int d) {
        alias.erase(d);
        for (auto it = alias.begin(); it != alias.end();) it = it->second == d ? alias.erase(it) : std::next(it);
        for (auto it = checked.begin(); it != checked.end();) it = it->first == d ? checked.erase(it) : std::next(it);
    }
    Ins& put(Ins i) { if (i.d >= 0) wrote(i.d); out->push_back(std::move(i)); return out->back(); }
    Ins mk(M op, int d = -1, int a = -1, int b = -1) { Ins i; i.op = op; i.d = d; i.a = a; i.b = b; return i; }

    int constF(uint64_t bits, bool f32) {
        const auto key = std::make_pair(bits, f32);
        auto it = poolVar.find(key);
        if (it != poolVar.end()) return it->second;
        pool.push_back(key);
        const int v = newVar(true, f32);
        var[size_t(v)].konst = int(pool.size()) - 1;
        Ins i = mk(M::FConst, v); i.imm = var[size_t(v)].konst; i.f32 = f32;
        entry.push_back(i);
        return poolVar[key] = v;
    }
    int constI(int64_t x) {
        auto it = immVar.find(x);
        if (it != immVar.end()) return it->second;
        const int v = newVar(false);
        var[size_t(v)].isImm = true; var[size_t(v)].imm = x;
        Ins i = mk(M::MovI, v); i.imm = x;
        entry.push_back(i);
        return immVar[x] = v;
    }
    int addr(int64_t add) {
        auto it = addrVar.find(add);
        if (it != addrVar.end()) return it->second;
        const int v = newVar(false);
        var[size_t(v)].gaddr = add;
        Ins i = mk(M::GAddr, v); i.imm = add;
        entry.push_back(i);
        return addrVar[add] = v;
    }
    int useF(VReg v) { auto k = kf.find(v); if (k != kf.end()) return constF(k->second.first, k->second.second); return re(vreg(v)); }
    int useI(VReg v) { auto k = ki.find(v); if (k != ki.end()) return constI(k->second); return re(vreg(v)); }
    int use(VReg v) { auto k = vk.find(v); if (k == vk.end()) refuse(); return is_fp(k->second) ? useF(v) : useI(v); }
    bool knownI(VReg v, int64_t& x) const { auto k = ki.find(v); if (k == ki.end()) return false; x = k->second; return true; }

    void move(int d, int s) {
        if (d == s) return;
        put(mk(M::Mov, d, s));
        alias[d] = s;
    }
    struct Addr { int base = -1, idx = -1; int64_t off = 0; int width = 8; };
    std::map<VReg, Addr> at;      // IndexAddr results: folded into the load or store
    void access(const ThinInstr& in, const Addr& a, bool load, Kind k, int value, int dst) {
        const int w = k == Kind::S ? 4 : k == Kind::B ? in.meta.width : 8;
        if ((k == Kind::B && w != 1) || a.width != w) refuse();
        if (k == Kind::B) refuse();       // (no script has a global array of bools; one would need its own accesses)
        Ins i = mk(load ? M::Ld : M::St, load ? dst : -1);
        i.f32 = k == Kind::S;
        i.c = value;
        if (a.idx < 0) {
            if (a.off >= 0 && a.off % w == 0 && a.off / w <= 0xFFF && a.base < 0) { i.a = addr(0); i.imm = a.off; }
            else { i.a = a.base >= 0 ? a.base : addr(a.off); i.imm = 0; if (a.base >= 0 && a.off != 0) refuse(); }
        } else {
            i.op = load ? M::LdX : M::StX;
            i.a = a.base >= 0 ? a.base : addr(a.off);
            i.b = a.idx;
        }
        put(i);
    }
    void intop(const ThinInstr& in) {
        const Kind k = kind_of(in.meta.type);
        if (k != Kind::I && k != Kind::U && k != Kind::B) refuse();
        const int d = vreg(in.dst);
        int64_t x = in.imm.i;
        const bool imm = in.src2 == 0 || knownI(in.src2, x);
        const int a = useI(in.src1);
        ThinOp op = in.op;
        if (imm) {
            if (op == ThinOp::Sub) { op = ThinOp::Add; x = int64_t(0 - uint64_t(x)); }
            Ins i = mk(M::AddI, d, a);
            if (op == ThinOp::Add && x >= 0 && x <= 0xFFF) { i.imm = x; put(i); return; }
            if (op == ThinOp::Add && x < 0 && x >= -0xFFF) { i.op = M::SubI; i.imm = -x; put(i); return; }
            if (op == ThinOp::Mul && x > 0 && (x & (x - 1)) == 0) { i.op = M::ShlI; i.imm = __builtin_ctzll(uint64_t(x)); if (i.imm == 0) { move(d, a); return; } put(i); return; }
            if (op == ThinOp::And && x > 0 && ((x + 1) & x) == 0) { i.op = M::AndMask; i.imm = __builtin_popcountll(uint64_t(x)); put(i); return; }
            if ((op == ThinOp::Shl || op == ThinOp::Shr) && x >= 0 && x < 64) {
                if (x == 0) { move(d, a); return; }
                i.op = op == ThinOp::Shl ? M::ShlI : (in.meta.is_unsigned ? M::ShrI : M::SarI); i.imm = x; put(i); return;
            }
            if (in.op == ThinOp::Sub) { op = ThinOp::Sub; x = int64_t(0 - uint64_t(x)); }
        }
        const int b = imm ? constI(x) : useI(in.src2);
        M m;
        switch (op) {
        case ThinOp::Add: m = M::Add; break;
        case ThinOp::Sub: m = M::Sub; break;
        case ThinOp::Mul: m = M::Mul; break;
        case ThinOp::And: m = M::And; break;
        case ThinOp::Or: m = M::Or; break;
        case ThinOp::Xor: m = M::Xor; break;
        case ThinOp::Shl: m = M::Shl; break;
        case ThinOp::Shr: m = in.meta.is_unsigned ? M::Shr : M::Sar; break;
        default: refuse();
        }
        put(mk(m, d, a, b));
    }
    static ArmCond fcond(uint8_t c) { const ArmCond t[6] = {ArmCond::eq, ArmCond::ne, ArmCond::mi, ArmCond::ls, ArmCond::gt, ArmCond::ge}; return t[c < 6 ? c : 0]; }
    static ArmCond icond(uint8_t c, bool u) {
        const ArmCond s[6] = {ArmCond::eq, ArmCond::ne, ArmCond::lt, ArmCond::le, ArmCond::gt, ArmCond::ge}, n[6] = {ArmCond::eq, ArmCond::ne, ArmCond::cc, ArmCond::ls, ArmCond::hi, ArmCond::cs};
        return (u ? n : s)[c < 6 ? c : 0];
    }
    void compare(const ThinInstr& in) {
        const Kind t = kind_of(in.meta.type);
        const int d = vreg(in.dst);
        if (in.meta.is_f32 || is_fp(t)) {
            const auto a = vk.find(in.src1);
            const bool f32 = in.meta.is_f32 || t == Kind::S;
            if (a == vk.end() || !is_fp(a->second) || (a->second == Kind::S) != f32) refuse();
            Ins i = mk(M::FCSet, d, useF(in.src1));
            if (in.src2 == 0) { uint64_t bits = 0; if (f32) { const float x = float(in.imm.f); uint32_t u; std::memcpy(&u, &x, 4); bits = u; } else std::memcpy(&bits, &in.imm.f, 8); i.b = constF(bits, f32); }
            else { const auto b = vk.find(in.src2); if (b == vk.end() || b->second != a->second) refuse(); i.b = useF(in.src2); }
            i.f32 = f32;
            i.cc = fcond(in.meta.cmp);
            put(i);
            return;
        }
        Ins i = mk(M::CSet, d, useI(in.src1));
        i.cc = icond(in.meta.cmp, in.meta.is_unsigned != 0);
        int64_t x = in.imm.i;
        if (in.src2 == 0 || knownI(in.src2, x)) { if (x >= 0 && x <= 0xFFF) { i.hasImm = true; i.imm = x; } else i.b = constI(x); }
        else i.b = useI(in.src2);
        put(i);
    }
    NativeIntrinsic intrinsic(const ThinInstr& in) const {
        auto it = ctx.natives->find(in.meta.native_name);
        return it == ctx.natives->end() ? NativeIntrinsic::None : it->second.intrinsic;
    }
    void call(const ThinInstr& in) {
        for (size_t i = 0; i < in.args.size(); ++i) if (in.args[i] == 0 || (i < in.arg_frame_offs.size() && in.arg_frame_offs[i] != -1)) refuse();
        if (in.arg_types.size() != in.args.size()) refuse();
        const Kind rk = in.dst ? kind_of(in.ret_type) : Kind::None;
        if (in.ret_type && !in.ret_type->is_void() && kind_of(in.ret_type) == Kind::None) refuse();
        int g = 0, f = 0;
        for (size_t i = 0; i < in.args.size(); ++i) {
            const Kind k = kind_of(in.arg_types[i]);
            auto v = vk.find(in.args[i]);
            if (k == Kind::None || v == vk.end() || is_fp(k) != is_fp(v->second) || (k == Kind::S) != (v->second == Kind::S)) refuse();
            (is_fp(k) ? f : g)++;
        }
        if (g > 8 || f > 8) refuse();
        Ins i = mk(in.op == ThinOp::CallNative ? M::CallN : M::CallS, in.dst ? vreg(in.dst) : -1);
        i.in = &in;
        if (in.op == ThinOp::CallNative) {
            if (in.meta.native_name.empty() || !in.ret_type) refuse();
            const NativeIntrinsic k = intrinsic(in);
            const bool two = in.args.size() == 2, one = in.args.size() == 1;
            auto all = [&](Kind want) { bool ok = rk == want; for (const Type* t : in.arg_types) ok = ok && kind_of(t) == want; return ok; };
            if (ctx.audio.mathops && in.dst) {
                const bool s = k == NativeIntrinsic::MathSqrtF32 || k == NativeIntrinsic::MathAbsF32 || k == NativeIntrinsic::MathFloorF32 || k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMaxF32;
                M m = M::Trap;
                if (k == NativeIntrinsic::MathSqrtF32 || k == NativeIntrinsic::MathSqrtF64) m = M::FSqrt;
                if (k == NativeIntrinsic::MathAbsF32 || k == NativeIntrinsic::MathAbsF64) m = M::FAbs;
                if (k == NativeIntrinsic::MathFloorF32 || k == NativeIntrinsic::MathFloorF64) m = M::FFloor;
                if (m != M::Trap && one && all(s ? Kind::S : Kind::D)) { Ins q = mk(m, i.d, useF(in.args[0])); q.f32 = s; put(q); return; }
                if ((k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMinF64 || k == NativeIntrinsic::MathMaxF32 || k == NativeIntrinsic::MathMaxF64) && two && all(s ? Kind::S : Kind::D)) {
                    Ins q = mk(M::FSel, i.d, useF(in.args[0]), useF(in.args[1]));
                    q.f32 = s;
                    q.cc = k == NativeIntrinsic::MathMinF32 || k == NativeIntrinsic::MathMinF64 ? ArmCond::mi : ArmCond::gt;
                    put(q);
                    return;
                }
            }
            if (ctx.audio.inline_samples && (k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioLoadF64 || k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64)) {
                const bool store = k == NativeIntrinsic::AudioStoreF32 || k == NativeIntrinsic::AudioStoreF64;
                i.f32 = k == NativeIntrinsic::AudioLoadF32 || k == NativeIntrinsic::AudioStoreF32;
                if (in.args.size() != (store ? 4u : 3u) || (!store && !in.dst) || (store ? kind_of(in.arg_types[3]) : rk) != (i.f32 ? Kind::S : Kind::D)) refuse();
                // The checks of the inlined native (a null context, the wrong precision, a channel or an index out of range, a missing
                // buffer give 0 or no store) in two parts: what holds for all samples of the channel, which leaves a loop, and the index.
                const int cx = use(in.args[0]), ch = use(in.args[1]);
                Ins base = mk(M::SampBase, newVar(false));
                base.args = {cx, ch}; base.imm = store ? 1 : 0; base.f32 = i.f32;
                put(base);
                Ins len = mk(M::SampLen, newVar(false));
                len.args = {cx, base.d};
                put(len);
                Ins s = mk(store ? M::SampSt : M::SampLd, store ? -1 : i.d, base.d, use(in.args[2]));
                s.args = {len.d}; s.f32 = i.f32;
                if (store) s.c = use(in.args[3]);
                put(s);
                return;
            }
        } else if (in.meta.slot < 0 || in.meta.slot > 0xFFF) refuse();
        for (VReg v : in.args) i.args.push_back(use(v));
        const bool real = i.op == M::CallN || i.op == M::CallS;
        put(i);
        if (real) checked.clear();
    }
    void select() {
        loops();
        for (const auto& p : thf.frame.params) slot(p.off, kind_of(p.ty));
        for (const auto& b : thf.blocks) for (const auto& in : b.instrs) if (in.dst && defs[in.dst] == 1) {
            if (in.op == ThinOp::ConstInt || in.op == ThinOp::ConstBool) { if (is_fp(vk[in.dst])) refuse(); ki[in.dst] = in.op == ThinOp::ConstBool ? (in.imm.i ? 1 : 0) : in.imm.i; }
            if (in.op == ThinOp::ConstFloat) {
                const bool f32 = vk[in.dst] == Kind::S;
                uint64_t bits = 0;
                if (f32) { const float x = float(in.imm.f); uint32_t u; std::memcpy(&u, &x, 4); bits = u; } else std::memcpy(&bits, &in.imm.f, 8);
                kf[in.dst] = {bits, f32};
            }
        }
        // Two constants (a negative literal is one times -1) are worked out here, with the operation the function would have done. The sound thread runs
        // with flush-to-zero, and here it is off: nothing is worked out with a number too small to be a normal one, nor when the result is not surely
        // larger than that. (The smallest normal number itself may be a smaller result that was rounded up; the processor decides before it rounds.)
        const auto normal = [](double v) { return v == 0.0 || std::fabs(v) >= std::numeric_limits<double>::min(); };
        for (bool any = true; any;) {
            any = false;
            for (const auto& b : thf.blocks) for (const auto& in : b.instrs) {
                if ((in.op != ThinOp::FAdd && in.op != ThinOp::FSub && in.op != ThinOp::FMul) || in.src2 == 0 || in.meta.is_f32 || defs[in.dst] != 1 || kf.count(in.dst)) continue;
                const auto x = kf.find(in.src1), y = kf.find(in.src2);
                if (x == kf.end() || y == kf.end() || x->second.second || y->second.second || vk[in.dst] != Kind::D) continue;
                double l, q;
                std::memcpy(&l, &x->second.first, 8); std::memcpy(&q, &y->second.first, 8);
                const double r = in.op == ThinOp::FAdd ? l + q : in.op == ThinOp::FSub ? l - q : l * q;
                if (!(r == r) || !normal(l) || !normal(q) || !(r == 0.0 || std::fabs(r) > std::numeric_limits<double>::min())) continue;
                uint64_t bits; std::memcpy(&bits, &r, 8);
                kf[in.dst] = {bits, false};
                any = true;
            }
        }
        std::map<VReg, int> uses;
        for (const auto& b : thf.blocks) {
            for (const auto& in : b.instrs) { if (in.src1) ++uses[in.src1]; if (in.src2) ++uses[in.src2]; for (VReg a : in.args) ++uses[a]; }
            if (b.term.cond) ++uses[b.term.cond];
            if (b.term.ret) ++uses[b.term.ret];
        }
        for (size_t bi = 0; bi < thf.blocks.size(); ++bi) {
            const ThinBlock& b = thf.blocks[bi];
            out = &bl[bi]; cur = bi;
            alias.clear(); checked.clear(); at.clear();
            for (const ThinInstr& in : b.instrs) {
                switch (in.op) {
                case ThinOp::ConstInt: case ThinOp::ConstBool:
                    if (!ki.count(in.dst)) { Ins i = mk(M::MovI, vreg(in.dst)); i.imm = in.op == ThinOp::ConstBool ? (in.imm.i ? 1 : 0) : in.imm.i; put(i); }
                    break;
                case ThinOp::ConstFloat: if (!kf.count(in.dst)) refuse(); break;
                case ThinOp::Move: {
                    int64_t x;
                    if (!is_fp(vk[in.dst]) && knownI(in.src1, x)) { Ins i = mk(M::MovI, vreg(in.dst)); i.imm = x; put(i); }
                    else move(vreg(in.dst), use(in.src1));
                    break;
                }
                case ThinOp::LoadFrame: {
                    const Kind k = kind_of(in.meta.type);
                    if (in.dst == 0 || k == Kind::None) refuse();
                    if (in.src1 == 0) { move(vreg(in.dst), re(slot(in.meta.frame_off, k))); break; }
                    auto a = at.find(in.src1);
                    if (a == at.end() || in.meta.field_off != 0) refuse();
                    access(in, a->second, true, k, -1, vreg(in.dst));
                    break;
                }
                case ThinOp::StoreFrame: {
                    if (in.src2 != 0 || in.meta.field_off != 0) refuse();
                    Kind k = kind_of(in.meta.type);
                    if (k == Kind::None) { auto it = vk.find(in.src1); if (it != vk.end()) k = it->second; }
                    const int d = slot(in.meta.frame_off, k);
                    int64_t x;
                    if (!is_fp(k) && knownI(in.src1, x)) { Ins i = mk(M::MovI, d); i.imm = x; put(i); break; }
                    const int s = use(in.src1);
                    if (var[size_t(s)].fp != var[size_t(d)].fp || var[size_t(s)].f32 != var[size_t(d)].f32) refuse();
                    move(d, s);
                    break;
                }
                case ThinOp::StoreAddr: {
                    auto a = at.find(in.src2);
                    Kind k = kind_of(in.meta.type);
                    if (k == Kind::None) { auto it = vk.find(in.src1); if (it != vk.end()) k = it->second; }
                    if (a == at.end() || in.meta.frame_off != 0 || k == Kind::None) refuse();
                    const int s = use(in.src1);
                    if (var[size_t(s)].fp != is_fp(k) || var[size_t(s)].f32 != (k == Kind::S)) refuse();
                    access(in, a->second, false, k, s, -1);
                    break;
                }
                case ThinOp::IndexAddr: {
                    if (in.src1 != 0 || in.meta.base_kind != AbsFixup::GlobalsBase || defs[in.dst] != 1) refuse();
                    Addr a;
                    a.width = in.meta.width;
                    int64_t x = in.imm.i;
                    if (a.width != 4 && a.width != 8) refuse();
                    if (in.src2 == 0 || knownI(in.src2, x)) a.off = int64_t(int32_t(in.meta.addend)) + x * a.width;
                    else {
                        a.off = int64_t(int32_t(in.meta.addend));
                        a.idx = vreg(in.src2);      // the value itself, not the variable it may be a copy of: that one may be written again before the access
                    }
                    at[in.dst] = a;
                    break;
                }
                case ThinOp::LoadGlobal: case ThinOp::StoreGlobal: {
                    const bool load = in.op == ThinOp::LoadGlobal;
                    Kind k = kind_of(in.meta.type);
                    if (k == Kind::None && !load) { auto it = vk.find(in.src1); if (it != vk.end()) k = it->second; }
                    if (k == Kind::None || k == Kind::B || in.meta.base_kind != AbsFixup::GlobalsBase || (!is_fp(k) && in.meta.width != 8)) refuse();
                    Addr a; a.width = k == Kind::S ? 4 : 8; a.off = int64_t(int32_t(in.meta.addend));
                    access(in, a, load, k, load ? -1 : use(in.src1), load ? vreg(in.dst) : -1);
                    break;
                }
                case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr: intop(in); break;
                case ThinOp::Neg: if (kind_of(in.meta.type) != Kind::I) refuse(); put(mk(M::Neg, vreg(in.dst), useI(in.src1))); break;
                case ThinOp::BitNot: if (kind_of(in.meta.type) != Kind::I) refuse(); put(mk(M::Inv, vreg(in.dst), useI(in.src1))); break;
                case ThinOp::Not: { Ins i = mk(M::CSet, vreg(in.dst), useI(in.src1)); i.hasImm = true; i.cc = ArmCond::eq; put(i); break; }
                case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: {
                    const bool f32 = in.meta.is_f32 != 0;
                    if (kf.count(in.dst)) break;         // two constants
                    if (vk[in.dst] != (f32 ? Kind::S : Kind::D) || vk[in.src1] != vk[in.dst]) refuse();
                    int b2;
                    if (in.src2 == 0) { uint64_t bits = 0; if (f32) { const float x = float(in.imm.f); uint32_t u; std::memcpy(&u, &x, 4); bits = u; } else std::memcpy(&bits, &in.imm.f, 8); b2 = constF(bits, f32); }
                    else { if (vk[in.src2] != vk[in.dst]) refuse(); b2 = useF(in.src2); }
                    Ins i = mk(in.op == ThinOp::FAdd ? M::FAdd : in.op == ThinOp::FSub ? M::FSub : in.op == ThinOp::FMul ? M::FMul : M::FDiv, vreg(in.dst), useF(in.src1), b2);
                    i.f32 = f32;
                    put(i);
                    break;
                }
                case ThinOp::Cmp: compare(in); break;
                case ThinOp::Cast: {
                    const Kind from = vk.count(in.src1) ? vk[in.src1] : Kind::None, to = kind_of(in.meta.type);
                    if (from == Kind::None || to == Kind::None || from == Kind::B || to == Kind::B) refuse();
                    const int d = vreg(in.dst);
                    if (from == to || (!is_fp(from) && !is_fp(to))) { int64_t x; if (!is_fp(from) && knownI(in.src1, x)) { Ins i = mk(M::MovI, d); i.imm = x; put(i); } else move(d, use(in.src1)); break; }
                    Ins i = mk(M::FWiden, d, use(in.src1));
                    if (from == Kind::S && to == Kind::D) i.op = M::FWiden;
                    else if (from == Kind::D && to == Kind::S) i.op = M::FNarrow;
                    else if (is_fp(to)) { i.op = from == Kind::U ? M::FromU : M::FromI; i.f32 = to == Kind::S; }
                    else { i.op = to == Kind::U ? M::ToU : M::ToI; i.f32 = from == Kind::S; }
                    put(i);
                    break;
                }
                case ThinOp::BoundsCheck: {
                    if (in.src1 == 0 || in.meta.range_check) refuse();
                    Ins i = mk(M::Chk);
                    int64_t x, n = in.imm.i;
                    const bool kn = in.src2 == 0 || knownI(in.src2, n);
                    if (kn && knownI(in.src1, x) && x >= 0 && x < n) break;         // in range whatever happens
                    i.a = useI(in.src1);
                    if (kn && n >= 0 && n <= 0xFFF) { i.hasImm = true; i.imm = n; if (!checked.insert({i.a, n}).second) break; }
                    else if (kn && n > 0xFFF && n <= (0xFFF << 12) && (n & 0xFFF) == 0) { i.hasImm = true; i.imm = n; if (!checked.insert({i.a, n}).second) break; }
                    else i.b = kn ? constI(n) : useI(in.src2);
                    i.t = in.meta.trap_reason;
                    put(i);
                    break;
                }
                case ThinOp::BudgetCheck: { if (in.imm.i <= 0) break; Ins i = mk(M::Budget); i.imm = std::min<int64_t>(in.imm.i, 0x7FFFFFFF); put(i); break; }
                case ThinOp::DepthCheck: break;      // (check(): the host counts no depth)
                case ThinOp::CallNative: case ThinOp::CallScript: call(in); break;
                default: refuse();
                }
                // an index that is written again would make a folded address wrong
                if (in.dst) { auto w = vv.find(in.dst); if (w != vv.end()) for (const auto& a : at) if (a.second.idx == w->second && a.first != in.dst && uses[a.first] > 0 && defs[in.dst] != 1) refuse(); }
            }
            const ThinTerm& t = b.term;
            Ins i; i.term = &t;
            switch (t.kind) {
            case TermKind::Jmp: i.op = M::Jmp; i.t = t.target; break;
            case TermKind::Branch: {
                i.op = M::Br; i.t = t.target; i.f = t.false_target;
                int64_t x;
                if (knownI(t.cond, x)) { i.op = M::Jmp; i.t = x ? t.target : t.false_target; break; }
                i.a = re(vreg(t.cond));
                break;
            }
            case TermKind::Return: i.op = M::Ret; if (t.ret && thf.ret_type && !thf.ret_type->is_void()) i.a = use(t.ret); break;
            case TermKind::Trap: i.op = M::Trap; break;
            default: refuse();
            }
            put(i);
        }
    }

    // ---- what is alive, and what is not needed ----
    template <class F> static void reads(const Ins& i, F f) { if (i.a >= 0) f(i.a); if (i.b >= 0) f(i.b); if (i.c >= 0) f(i.c); for (int a : i.args) f(a); }
    static bool effect(const Ins& i) { return (i.op >= M::St && i.op <= M::SampSt) || i.op >= M::Jmp; }     // stores, checks, calls, branches
    std::vector<Bits> liveOut;
    void liveness() {
        const size_t n = bl.size(), nv = var.size();
        std::vector<Bits> gen(n, Bits(nv)), kill(n, Bits(nv)), in(n, Bits(nv));
        liveOut.assign(n, Bits(nv));
        for (size_t b = 0; b < n; ++b) for (const Ins& i : bl[b]) { reads(i, [&](int v) { if (!kill[b].get(v)) gen[b].set(v); }); if (i.d >= 0) kill[b].set(i.d); }
        for (bool ch = true; ch;) {
            ch = false;
            for (size_t b = n; b-- > 0;) {
                for (int s : succs(b)) if (liveOut[b].join(in[size_t(s)])) ch = true;
                Bits x = liveOut[b];
                for (size_t w = 0; w < x.w.size(); ++w) x.w[w] = (x.w[w] & ~kill[b].w[w]) | gen[b].w[w];
                if (in[b].join(x)) ch = true;
            }
        }
        entryLive = in[0];
    }
    Bits entryLive;
    bool sweep() {      // takes out what nobody reads
        bool any = false;
        for (size_t b = 0; b < bl.size(); ++b) {
            Bits live = liveOut[b];
            std::vector<Ins> keep;
            for (size_t k = bl[b].size(); k-- > 0;) {
                Ins& i = bl[b][k];
                if (!effect(i) && i.d >= 0 && !live.get(i.d)) { any = true; continue; }
                if (i.d >= 0) live.clr(i.d);
                reads(i, [&](int v) { live.set(v); });
                keep.push_back(std::move(i));
            }
            std::reverse(keep.begin(), keep.end());
            bl[b] = std::move(keep);
        }
        return any;
    }
    // a compare that only feeds the branch at the end of its block
    void fuse() {
        std::vector<int> n(var.size(), 0);
        for (const auto& b : bl) for (const Ins& i : b) reads(i, [&](int v) { ++n[size_t(v)]; });
        for (auto& b : bl) {
            bool inv = false;
            for (int round = 0; round < 3 && b.back().op == M::Br && n[size_t(b.back().a)] == 1; ++round) {
                // a test of another compare's 0 or 1 for false: look through it
                const int cond = b.back().a;
                int k = int(b.size()) - 2;
                while (k >= 0 && b[size_t(k)].d != cond) --k;
                if (k < 0) break;
                const Ins c = b[size_t(k)];
                if (!(c.op == M::CSet && c.hasImm && c.imm == 0 && (c.cc == ArmCond::eq || c.cc == ArmCond::ne)) || n[size_t(c.a)] != 1) break;
                int q = k - 1;
                while (q >= 0 && b[size_t(q)].d != c.a) --q;
                if (q < 0 || (b[size_t(q)].op != M::CSet && b[size_t(q)].op != M::FCSet)) break;
                bool again = false;
                for (size_t z = size_t(k) + 1; z + 1 < b.size(); ++z) if (b[z].d == c.a) again = true;
                if (again) break;
                if (c.cc == ArmCond::eq) inv = !inv;
                b.back().a = c.a;
                b.erase(b.begin() + k);
            }
            fuse_done(b, inv, n);
        }
    }
    void fuse_done(std::vector<Ins>& b, bool inv, const std::vector<int>& n) {
        Ins& t = b.back();
        if (t.op == M::Br && n[size_t(t.a)] == 1) {
            size_t k = b.size() - 1;
            bool found = false;
            while (k-- > 0) if (b[k].d == t.a) { found = true; break; }
            if (found && (b[k].op == M::CSet || b[k].op == M::FCSet)) {
                const Ins c = b[k];
                bool ok = true;
                for (size_t z = k + 1; z + 1 < b.size(); ++z) if (b[z].d >= 0 && (b[z].d == c.a || b[z].d == c.b)) ok = false;
                if (ok) {
                    t.op = c.op == M::CSet ? M::BrCmp : M::BrFCmp;
                    t.a = c.a; t.b = c.b; t.hasImm = c.hasImm; t.imm = c.imm; t.f32 = c.f32; t.cc = c.cc;
                    b.erase(b.begin() + long(k));
                }
            }
        }
        if (inv) std::swap(b.back().t, b.back().f);
    }

    // Where a channel's samples are is the same for every sample: that leaves the loops (nothing a script can write changes the context).
    void hoist() {
        for (bool any = true; any;) {
            any = false;
            for (const auto& l : loopBody) {
                int pre = -1, outside = 0;
                for (size_t b = 0; b < bl.size(); ++b) if (!l.second.get(int(b))) for (int s : succs(b)) if (s == l.first) { pre = int(b); ++outside; }
                if (outside != 1 || succs(size_t(pre)).size() != 1) continue;
                Bits made(var.size());
                l.second.each([&](int b) { for (const Ins& i : bl[size_t(b)]) if (i.d >= 0) made.set(i.d); });
                l.second.each([&](int b) {
                    auto& v = bl[size_t(b)];
                    for (size_t k = 0; k < v.size();) {
                        const Ins i = v[k];
                        bool fixed = i.op == M::SampBase || i.op == M::SampLen;
                        reads(i, [&](int r) { if (made.get(r)) fixed = false; });
                        if (!fixed) { ++k; continue; }
                        v.erase(v.begin() + long(k));
                        auto& p = bl[size_t(pre)];
                        p.insert(p.end() - 1, i);
                        made.clr(i.d);
                        any = true;
                    }
                });
            }
        }
    }
    // The order of the blocks in memory: the test of a loop stands behind its last block, so a turn has one jump, not two.
    std::vector<int> order;
    void layout() {
        for (size_t b = 0; b < bl.size(); ++b) order.push_back(int(b));
        std::vector<std::pair<size_t, int>> hs;
        for (const auto& l : loopBody) { size_t n = 0; l.second.each([&](int) { ++n; }); hs.push_back({n, l.first}); }
        std::sort(hs.begin(), hs.end());
        for (const auto& h : hs) {
            if (h.second == 0 || succs(size_t(h.second)).size() != 2) continue;
            int last = -1;
            for (size_t q = 0; q < order.size(); ++q) { const int b = order[q]; if (b != h.second && loopBody.at(h.second).get(b) && bl[size_t(b)].back().op == M::Jmp && pos[bl[size_t(b)].back().t] == h.second) last = int(q); }
            const auto at2 = std::find(order.begin(), order.end(), h.second);
            if (last < 0 || at2 - order.begin() > last || at2 == order.begin()) continue;
            const int v = order[size_t(last)];
            order.erase(at2);
            order.insert(std::find(order.begin(), order.end(), v) + 1, h.second);
        }
    }

    // ---- order: the handheld's core starts one instruction a cycle and waits for a result that is not there yet ----
    static int latency(const Ins& i) {
        switch (i.op) {
        case M::FAdd: case M::FSub: case M::FMul: case M::FWiden: case M::FNarrow: case M::FromI: case M::FromU: case M::FFloor: return 4;
        case M::ToI: case M::ToU: return 4;
        case M::FSel: return 4;
        case M::FDiv: return i.f32 ? 13 : 22;
        case M::FSqrt: return i.f32 ? 13 : 22;
        case M::Ld: case M::LdX: case M::SampLd: return 3;
        case M::Mul: return 3;
        default: return 1;
        }
    }
    static int busy(const Ins& i) {     // cycles in which nothing else starts
        switch (i.op) { case M::FSel: return 2; case M::Chk: return 2; case M::Budget: return 4; case M::SampLd: case M::SampSt: return 4; case M::SampBase: return 12; case M::SampLen: return 5; default: return 1; }
    }
    void schedule(size_t b) {
        std::vector<Ins>& v = bl[b];
        const int n = int(v.size());
        if (n < 6) return;
        std::vector<std::vector<std::pair<int, int>>> succ(static_cast<size_t>(n));
        std::vector<int> preds(size_t(n), 0), prio(size_t(n), 0);
        auto dep = [&](int from, int to, int lat) { if (from < 0 || from == to) return; succ[size_t(from)].push_back({to, lat}); ++preds[size_t(to)]; };
        std::map<int, int> def;
        std::map<int, std::vector<int>> use;
        std::vector<int> loads;
        int store = -1, fence = -1;
        for (int k = 0; k < n; ++k) {
            const Ins& i = v[size_t(k)];
            reads(i, [&](int x) { auto d = def.find(x); if (d != def.end()) dep(d->second, k, latency(v[size_t(d->second)])); use[x].push_back(k); });
            if (i.d >= 0) {
                auto d = def.find(i.d);
                if (d != def.end()) dep(d->second, k, 1);
                for (int u : use[i.d]) dep(u, k, 0);
                use[i.d].clear();
                def[i.d] = k;
            }
            // memory and everything with an effect keeps its order; loads may pass each other. A check stays before the accesses it guards.
            const bool load = i.op == M::Ld || i.op == M::LdX || i.op == M::SampLd || i.op == M::SampBase || i.op == M::SampLen;
            const bool hard = i.op == M::CallN || i.op == M::CallS || i.op == M::Budget || i.op == M::Chk || k == n - 1;
            dep(fence, k, 0);
            if (hard) { for (int q = fence + 1; q < k; ++q) if (q > fence && (i.op != M::Chk || effect(v[size_t(q)]) || v[size_t(q)].op == M::Ld || v[size_t(q)].op == M::LdX || v[size_t(q)].op == M::SampLd)) dep(q, k, 0); fence = i.op == M::Chk ? fence : k; if (i.op == M::Chk) { store = k; loads.clear(); } else { store = -1; loads.clear(); } }
            else if (load) { dep(store, k, 0); loads.push_back(k); }
            else if (effect(i)) { dep(store, k, 0); for (int q : loads) dep(q, k, 0); store = k; loads.clear(); }
        }
        for (int k = n; k-- > 0;) { int p = latency(v[size_t(k)]); for (auto& s : succ[size_t(k)]) p = std::max(p, s.second + prio[size_t(s.first)]); prio[size_t(k)] = p; }
        // how many floats are alive decides between "the longest way to the end first" and "what frees a register first"
        std::map<int, int> left;
        for (const Ins& i : v) reads(i, [&](int x) { ++left[x]; });
        Bits live(var.size());
        int nf = 0;
        {   // alive at the start
            Bits x = liveOut[b];
            for (int k = n; k-- > 0;) { if (v[size_t(k)].d >= 0) x.clr(v[size_t(k)].d); reads(v[size_t(k)], [&](int r) { x.set(r); }); }
            live = x;
            x.each([&](int r) { if (var[size_t(r)].fp) ++nf; });
        }
        std::vector<int> ready, when(size_t(n), 0);
        for (int k = 0; k < n; ++k) if (preds[size_t(k)] == 0) ready.push_back(k);
        std::vector<Ins> order;
        int clock = 0;
        auto gain = [&](const Ins& i) {     // floats freed minus floats made
            int g = i.d >= 0 && var[size_t(i.d)].fp ? -1 : 0;
            std::set<int> seen;
            reads(i, [&](int x) { if (var[size_t(x)].fp && seen.insert(x).second) { int c = 0; reads(i, [&](int y) { if (y == x) ++c; }); if (left[x] == c && !liveOut[b].get(x)) ++g; } });
            return g;
        };
        while (!ready.empty()) {
            int best = -1;
            long bestKey = 0;
            for (size_t q = 0; q < ready.size(); ++q) {
                const int k = ready[q];
                const int wait = std::max(0, when[size_t(k)] - clock);
                const int g = gain(v[size_t(k)]);
                long key = nf >= 25 ? long(g) * 100000 - wait * 100 + prio[size_t(k)] : -long(wait) * 10000 + prio[size_t(k)] * 10 + g;
                key = key * 1024 - k;
                if (best < 0 || key > bestKey) { best = int(q); bestKey = key; }
            }
            const int k = ready[size_t(best)];
            ready.erase(ready.begin() + best);
            const Ins& i = v[size_t(k)];
            nf -= gain(i);
            reads(i, [&](int x) { --left[x]; });
            clock = std::max(clock, when[size_t(k)]) + busy(i);
            for (auto& s : succ[size_t(k)]) { when[size_t(s.first)] = std::max(when[size_t(s.first)], clock - 1 + s.second); if (--preds[size_t(s.first)] == 0) ready.push_back(s.first); }
            order.push_back(i);
        }
        if (int(order.size()) != n) refuse();
        v = std::move(order);
    }

    // ---- registers ----
    std::vector<int> par;
    int find(int x) { while (par[size_t(x)] != x) x = par[size_t(x)] = par[size_t(par[size_t(x)])]; return x; }
    int frameBytes = 0;
    std::vector<int> savedG, savedF;
    void colour() {
        const int nv = int(var.size());
        const size_t nz = size_t(nv);
        std::vector<Bits> adj(nz, Bits(nz));
        std::vector<char> cross(nz, 0), seen(nz, 0);
        std::vector<double> weight(nz, 0);
        auto edge = [&](int a, int b) { if (a != b && var[size_t(a)].fp == var[size_t(b)].fp) { adj[size_t(a)].set(b); adj[size_t(b)].set(a); } };
        struct Mv { int a, b; double w; };
        std::vector<Mv> mv;
        for (size_t b = 0; b < bl.size(); ++b) {
            double w = 1;
            for (int k = 0; k < std::min(depth[b], 4); ++k) w *= 10;
            Bits live = liveOut[b];
            for (size_t k = bl[b].size(); k-- > 0;) {
                const Ins& i = bl[b][k];
                if (i.d >= 0) {
                    seen[size_t(i.d)] = 1; weight[size_t(i.d)] += w;
                    live.each([&](int l) { if (!(i.op == M::Mov && l == i.a)) edge(i.d, l); });
                    if (i.op == M::Mov) mv.push_back({i.d, i.a, w});
                    live.clr(i.d);
                }
                if (i.op == M::CallN || i.op == M::CallS) live.each([&](int l) { cross[size_t(l)] = 1; });
                reads(i, [&](int v) { seen[size_t(v)] = 1; weight[size_t(v)] += w; live.set(v); });
            }
        }
        // the parameters are all there at the start
        std::vector<int> ps;
        for (const auto& p : thf.frame.params) ps.push_back(sv[p.off]);
        for (int a : ps) { seen[size_t(a)] = 1; for (int b : ps) edge(a, b); entryLive.each([&](int l) { edge(a, l); }); }
        par.resize(size_t(nv));
        for (int i = 0; i < nv; ++i) par[size_t(i)] = i;
        auto room = [&](int v) { return var[size_t(v)].fp ? (cross[size_t(v)] ? 8 : 30) : (cross[size_t(v)] ? 9 : 21); };
        std::stable_sort(mv.begin(), mv.end(), [](const Mv& a, const Mv& b) { return a.w > b.w; });
        for (const Mv& m : mv) {
            const int a = find(m.a), b = find(m.b);
            if (a == b || adj[size_t(a)].get(b)) continue;
            auto fixed = [&](int v) { return var[size_t(v)].konst >= 0 || var[size_t(v)].gaddr >= 0 || var[size_t(v)].isImm; };
            if (fixed(a) || fixed(b)) continue;      // a constant stays what it can be made from
            Bits u = adj[size_t(a)];
            u.join(adj[size_t(b)]);
            int big = 0;
            u.each([&](int x) { if (find(x) == x) { int deg = 0; adj[size_t(x)].each([&](int y) { if (find(y) == y) ++deg; }); if (deg >= room(x)) ++big; } });
            const bool cr = cross[size_t(a)] || cross[size_t(b)];
            if (big >= (var[size_t(a)].fp ? (cr ? 8 : 30) : (cr ? 9 : 21))) continue;
            par[size_t(b)] = a;
            adj[size_t(b)].each([&](int x) { adj[size_t(a)].set(x); adj[size_t(x)].set(a); });
            cross[size_t(a)] = char(cr); weight[size_t(a)] += weight[size_t(b)]; seen[size_t(a)] = 1;
        }
        std::vector<int> nodes, deg(size_t(nv), 0), stack;
        for (int i = 0; i < nv; ++i) if (seen[size_t(i)] && find(i) == i) nodes.push_back(i);
        std::vector<char> gone(size_t(nv), 0);
        for (int i : nodes) adj[size_t(i)].each([&](int y) { if (find(y) == y && seen[size_t(y)]) ++deg[size_t(i)]; });
        size_t leftN = nodes.size();
        while (leftN > 0) {
            int pick = -1;
            for (int i : nodes) if (!gone[size_t(i)] && deg[size_t(i)] < room(i)) { pick = i; break; }
            if (pick < 0) {
                double best = 0;
                for (int i : nodes) if (!gone[size_t(i)]) {
                    const bool cheap = var[size_t(i)].konst >= 0 || var[size_t(i)].gaddr >= 0 || var[size_t(i)].isImm;
                    const double c = weight[size_t(i)] * (cheap ? 0.5 : 1.0) / double(deg[size_t(i)] + 1);
                    if (pick < 0 || c < best) { pick = i; best = c; }
                }
            }
            gone[size_t(pick)] = 1; --leftN;
            stack.push_back(pick);
            adj[size_t(pick)].each([&](int y) { if (find(y) == y && !gone[size_t(y)]) --deg[size_t(y)]; });
        }
        std::vector<int> col(size_t(nv), -1);
        while (!stack.empty()) {
            const int v = stack.back(); stack.pop_back();
            uint32_t used = 0;
            for (int y = 0; y < nv; ++y) if (adj[size_t(v)].get(y)) { const int r = col[size_t(find(y))]; if (r >= 0) used |= 1u << r; }
            int r = -1;
            auto tryAll = [&](const int* p, size_t n) { for (size_t k = 0; k < n && r < 0; ++k) if (!(used >> p[k] & 1)) r = p[k]; };
            if (var[size_t(v)].fp) { if (!cross[size_t(v)]) tryAll(kFCaller, 22); tryAll(kFCallee, 8); }
            else { if (!cross[size_t(v)]) tryAll(kGCaller, 12); tryAll(kGCallee, 9); }
            col[size_t(v)] = r;
        }
        loc.assign(size_t(nv), -1);
        spill.assign(size_t(nv), -1);
        int top = 0;
        std::set<int> sg, sf;
        std::map<int, int> place;
        for (int i = 0; i < nv; ++i) {
            const int q = find(i);
            if (!seen[size_t(i)] && !seen[size_t(q)]) continue;
            loc[size_t(i)] = col[size_t(q)];
            const bool cheap = var[size_t(q)].konst >= 0 || var[size_t(q)].gaddr >= 0 || var[size_t(q)].isImm;
            if (loc[size_t(i)] < 0 && !cheap) { if (!place.count(q)) { place[q] = top; top += 8; } spill[size_t(i)] = place[q]; }
            if (loc[size_t(i)] >= 0) {
                if (var[size_t(i)].fp) { if (loc[size_t(i)] >= 8 && loc[size_t(i)] <= 15) sf.insert(loc[size_t(i)]); }
                else if (loc[size_t(i)] >= 20) sg.insert(loc[size_t(i)]);
            }
        }
        savedG.assign(sg.begin(), sg.end()); savedF.assign(sf.begin(), sf.end());
        saveAt = top;
        top += 8 * int(savedG.size() + savedF.size());
        frameBytes = (top + 15) & ~15;
        if (frameBytes > 3968) refuse();         // larger frames touch every page on their way: not here
    }
    int saveAt = 0;

    // ---- code ----
    struct Cold { Label l; int reason; const char* detail; };
    std::vector<Cold> cold;
    struct Lit { uint32_t at; int k; };
    std::vector<Lit> lits;
    struct Native { CompiledNativeBinding b; void* target; };
    std::vector<Native> natives;
    Label trapAt(int reason, const char* detail) { const Label l = e.alloc_label(); cold.push_back({l, reason, detail}); return l; }

    void loadConst(ArmVReg d, int k) {
        const uint64_t bits = pool[size_t(k)].first;
        const bool f32 = pool[size_t(k)].second;
        const uint32_t ty = f32 ? 0u : 0x400000u;
        if (bits == 0) { e.insn(0x2F00E400u | uint32_t(d)); return; }        // movi d, #0
        double x;
        if (f32) { float q; const uint32_t u = uint32_t(bits); std::memcpy(&q, &u, 4); x = q; } else std::memcpy(&x, &bits, 8);
        for (int s = 0; s < 2; ++s) for (int ex = -3; ex <= 4; ++ex) for (int m = 0; m < 16; ++m) {
            const double y = (s ? -1.0 : 1.0) * double(16 + m) / 16.0 * (ex >= 0 ? double(1 << ex) : 1.0 / double(1 << -ex));
            if (y != x) continue;
            const uint32_t imm8 = (uint32_t(s) << 7) | (ex <= 0 ? 0x40u | (uint32_t(ex + 3) << 4) : uint32_t(ex - 1) << 4) | uint32_t(m);
            e.insn(0x1E201000u | ty | (imm8 << 13) | uint32_t(d));
            return;
        }
        lits.push_back({uint32_t(e.code.size()), k});
        e.insn((f32 ? 0x1C000000u : 0x5C000000u) | uint32_t(d));
    }
    void loadAddr(XReg d, int64_t add) {
        e.ldr_literal_ptr(d, AbsFixup::GlobalsBase);
        if (add == 0) return;
        if (add < 0 || add >= (1 << 24)) refuse();
        if (add >> 12) e.add_reg_imm(d, d, uint32_t(add >> 12), true);
        if (add & 0xFFF) e.add_reg_imm(d, d, uint32_t(add & 0xFFF));
    }
    // the register a value is read from: its own, or `s` after it was fetched or made there
    XReg g(int v, XReg s) {
        if (loc[size_t(v)] >= 0) return XReg(loc[size_t(v)]);
        const Var& x = var[size_t(find(v))];
        if (x.isImm) e.mov_reg_imm64(s, x.imm);
        else if (x.gaddr >= 0) loadAddr(s, x.gaddr);
        else e.ldr64(s, XReg::sp, uint32_t(spill[size_t(v)] / 8));
        return s;
    }
    ArmVReg f(int v, ArmVReg s) {
        if (loc[size_t(v)] >= 0) return ArmVReg(loc[size_t(v)]);
        const Var& x = var[size_t(find(v))];
        if (x.konst >= 0) loadConst(s, x.konst);
        else e.ldr_f64(s, XReg::sp, uint32_t(spill[size_t(v)] / 8));
        return s;
    }
    XReg gd(int v) const { return loc[size_t(v)] >= 0 ? XReg(loc[size_t(v)]) : kS0; }
    ArmVReg fd(int v) const { return loc[size_t(v)] >= 0 ? ArmVReg(loc[size_t(v)]) : kV0; }
    void done(int v) {      // a result that lives on the stack goes there
        if (loc[size_t(v)] >= 0 || spill[size_t(v)] < 0) return;
        if (var[size_t(v)].fp) e.str_f64(kV0, XReg::sp, uint32_t(spill[size_t(v)] / 8));
        else e.str64(kS0, XReg::sp, uint32_t(spill[size_t(v)] / 8));
    }
    void fp2(uint32_t op, bool f32, ArmVReg d, ArmVReg n, ArmVReg m) { e.insn(0x1E200800u | (f32 ? 0u : 0x400000u) | (op << 12) | (uint32_t(m) << 16) | (uint32_t(n) << 5) | uint32_t(d)); }
    void fp1(uint32_t base, bool f32, ArmVReg d, ArmVReg n) { e.insn(base | (f32 ? 0u : 0x400000u) | (uint32_t(n) << 5) | uint32_t(d)); }

    // `to`: register, `from`: value; all at once (a register may be the source of one and the target of another)
    struct Put { int reg; int v; };
    void parallel(const std::vector<Put>& ps, bool fp) {
        std::vector<std::pair<int, int>> mv;     // from register, to register
        for (const Put& p : ps) if (loc[size_t(p.v)] >= 0 && loc[size_t(p.v)] != p.reg) mv.push_back({loc[size_t(p.v)], p.reg});
        moves(mv, fp);
        for (const Put& p : ps) if (loc[size_t(p.v)] < 0) { if (fp) { if (f(p.v, ArmVReg(p.reg)) != ArmVReg(p.reg)) refuse(); } else if (g(p.v, XReg(p.reg)) != XReg(p.reg)) refuse(); }
    }
    void moves(std::vector<std::pair<int, int>> mv, bool fp) {
        auto one = [&](int from, int to) { if (fp) e.fmov_f64(ArmVReg(to), ArmVReg(from)); else e.mov_reg(XReg(to), XReg(from)); };
        while (!mv.empty()) {
            bool any = false;
            for (size_t k = 0; k < mv.size(); ++k) {
                bool blocked = false;
                for (size_t q = 0; q < mv.size(); ++q) if (q != k && mv[q].first == mv[k].second) blocked = true;
                if (blocked) continue;
                one(mv[k].first, mv[k].second);
                mv.erase(mv.begin() + long(k));
                any = true;
                break;
            }
            if (any) continue;
            const int tmp = fp ? int(kV1) : int(XReg::x16);      // a circle: one of them waits outside
            one(mv[0].first, tmp);
            const int from = mv[0].first;
            for (auto& m : mv) if (m.first == from) m.first = tmp;
        }
    }
    void cmpI(const Ins& i) {
        const XReg a = g(i.a, kS0);
        if (i.hasImm) { if (i.imm <= 0xFFF) e.cmp_reg_imm(a, uint32_t(i.imm)); else e.cmp_reg_imm(a, uint32_t(i.imm >> 12), true); }
        else e.cmp_reg(a, g(i.b, kS1));
    }
    void cmpF(const Ins& i) { const ArmVReg a = f(i.a, kV0), b = f(i.b, kV1); if (i.f32) e.fcmp_f32(a, b); else e.fcmp_f64(a, b); }
    void mem(const Ins& i, bool load) {
        const bool fp = load ? var[size_t(i.d)].fp : var[size_t(i.c)].fp, x = i.op == M::LdX || i.op == M::StX;
        const XReg base = g(i.a, kS2);
        const XReg idx = x ? g(i.b, kS1) : XReg::xzr;
        const int w = i.f32 ? 4 : 8;
        const uint32_t sz = i.f32 ? 2u : 3u;
        const uint32_t rt = fp ? uint32_t(load ? fd(i.d) : f(i.c, kV0)) : uint32_t(load ? gd(i.d) : g(i.c, kS0));
        if (x) e.insn((sz << 30) | 0x38207800u | (fp ? 0x04000000u : 0u) | (load ? 0x400000u : 0u) | (uint32_t(idx) << 16) | (uint32_t(base) << 5) | rt);
        else e.insn((sz << 30) | 0x39000000u | (fp ? 0x04000000u : 0u) | (load ? 0x400000u : 0u) | (uint32_t(i.imm / w) << 10) | (uint32_t(base) << 5) | rt);
        if (load) done(i.d);
    }
    void sampleBase(const Ins& i) {
        const XReg cx = g(i.args[0], kS0), ch = g(i.args[1], kS1), t = kS3;
        const Label none = e.alloc_label(), end = e.alloc_label();
        e.cbz64(cx, none);
        e.ldr64(t, cx, uint32_t(audio_abi::kSamplePrecision / 8));
        e.cmp_reg_imm(t, i.f32 ? 32 : 64);
        e.b_cond(ArmCond::ne, none);
        e.ldr64(t, cx, uint32_t((i.imm ? audio_abi::kNumOutputChannels : audio_abi::kNumInputChannels) / 8));
        e.cmp_reg(ch, t);
        e.b_cond(ArmCond::cs, none);
        e.ldr64(t, cx, uint32_t((i.imm ? audio_abi::kOutputBufferPtr : audio_abi::kInputBufferPtr) / 8));
        e.cbz64(t, none);
        e.ldr64_idx8(gd(i.d), t, ch);
        e.b(end);
        e.bind(none);
        e.mov_reg_imm64(gd(i.d), 0);
        e.bind(end);
        done(i.d);
    }
    void sampleLen(const Ins& i) {
        const XReg cx = g(i.args[0], kS1), base = g(i.args[1], kS2), t = kS3;
        const Label none = e.alloc_label();
        e.mov_reg_imm64(t, 0);
        e.cbz64(base, none);
        e.ldr64(t, cx, uint32_t(audio_abi::kBlockSize / 8));
        e.bind(none);
        e.mov_reg(gd(i.d), t);
        done(i.d);
    }
    void sample(const Ins& i, bool store) {
        const ArmVReg val = store ? f(i.c, kV0) : fd(i.d);
        const XReg base = g(i.a, kS0), ix = g(i.b, kS1), len = g(i.args[0], kS2);
        const Label skip = e.alloc_label();
        if (!store) e.insn(0x2F00E400u | uint32_t(val));      // movi: 0 when there is no such sample
        e.cmp_reg(ix, len);
        e.b_cond(ArmCond::cs, skip);
        if (store) { if (i.f32) e.str_f32_idx4(val, base, ix); else e.str_f64_idx8(val, base, ix); }
        else { if (i.f32) e.ldr_f32_idx4(val, base, ix); else e.ldr_f64_idx8(val, base, ix); }
        e.bind(skip);
        if (!store) done(i.d);
    }
    void callOut(const Ins& i) {
        std::vector<Put> pg, pf;
        int ng = 0, nf = 0;
        for (int a : i.args) { if (var[size_t(a)].fp) pf.push_back({nf++, a}); else pg.push_back({ng++, a}); }
        parallel(pg, false);
        parallel(pf, true);
        const ThinInstr& in = *i.in;
        if (i.op == M::CallN) {
            e.mov_reg_native(kS2, in.meta.native_name);
            Native n;
            n.b.code_offset = 0; n.b.name = std::string(in.meta.native_name); n.b.ret = *in.ret_type;
            for (const Type* t : in.arg_types) n.b.params.push_back(*t);
            n.target = in.native_fn;
            if (!n.target) { auto it = ctx.natives->find(in.meta.native_name); if (it == ctx.natives->end()) refuse(); n.target = it->second.fn_ptr; }
            natives.push_back(std::move(n));
        } else {
            e.ldr_literal_ptr(kS2, AbsFixup::DispatchTableBase);
            e.ldr64(kS2, kS2, uint32_t(in.meta.slot));
        }
        e.blr(kS2);
        if (i.d < 0) return;
        if (var[size_t(i.d)].fp) { if (fd(i.d) != ArmVReg::v0) e.fmov_f64(fd(i.d), ArmVReg::v0); }
        else if (kind_of(in.ret_type) == Kind::B) { e.insn(0x12001C00u | (0u << 5) | uint32_t(kS0)); e.cmp_reg_imm(kS0, 0); e.cset(gd(i.d), ArmCond::ne); }   // and w9, w0, #255: a C++ bool is its low byte
        else if (gd(i.d) != XReg::x0) e.mov_reg(gd(i.d), XReg::x0);
        done(i.d);
    }
    void budget(int64_t cost) {
        const Label bad = trapAt(int(TrapReason::BudgetExceeded), "budget exceeded");
        const uint32_t slot = uint32_t(context_offsets::budget() / 8);
        e.ldr64(kS0, XReg::x19, slot);
        if (cost <= 0xFFF) e.insn(0xF1000000u | (uint32_t(cost) << 10) | (9u << 5) | 9u);      // subs x9, x9, #cost
        else { e.mov_reg_imm64(kS1, cost); e.subs_reg(kS0, kS0, kS1); }
        e.b_cond(ArmCond::le, bad);
        e.str64(kS0, XReg::x19, slot);
    }
    void leave() {
        int o = saveAt;
        for (int r : savedG) { e.ldr64(XReg(r), XReg::sp, uint32_t(o / 8)); o += 8; }
        for (int r : savedF) { e.ldr_f64(ArmVReg(r), XReg::sp, uint32_t(o / 8)); o += 8; }
        e.add_reg_imm(XReg::sp, XReg::x29, 0);
        e.insn(0xA8C17BFDu);       // ldp x29, x30, [sp], #16
        e.ret();
    }
    void code(const Ins& i, uint32_t next) {
        switch (i.op) {
        case M::Mov:
            if (var[size_t(i.d)].fp) { const ArmVReg s = f(i.a, fd(i.d)); if (s != fd(i.d)) e.fmov_f64(fd(i.d), s); }
            else { const XReg s = g(i.a, gd(i.d)); if (s != gd(i.d)) e.mov_reg(gd(i.d), s); }
            done(i.d);
            break;
        case M::MovI: if (loc[size_t(i.d)] >= 0 || spill[size_t(i.d)] >= 0) { e.mov_reg_imm64(gd(i.d), i.imm); done(i.d); } break;
        case M::FConst: if (loc[size_t(i.d)] >= 0) loadConst(fd(i.d), int(i.imm)); break;
        case M::GAddr: if (loc[size_t(i.d)] >= 0) loadAddr(gd(i.d), i.imm); break;
        case M::Add: case M::Sub: case M::Mul: case M::And: case M::Or: case M::Xor: case M::Shl: case M::Shr: case M::Sar: {
            const XReg a = g(i.a, kS0), b = g(i.b, kS1), d = gd(i.d);
            switch (i.op) {
            case M::Add: e.add_reg(d, a, b); break;
            case M::Sub: e.sub_reg(d, a, b); break;
            case M::Mul: e.mul_reg(d, a, b); break;
            case M::And: e.and_reg(d, a, b); break;
            case M::Or: e.orr_reg(d, a, b); break;
            case M::Xor: e.eor_reg(d, a, b); break;
            case M::Shl: e.lsl_reg(d, a, b); break;
            case M::Shr: e.lsr_reg(d, a, b); break;
            default: e.asr_reg(d, a, b); break;
            }
            done(i.d);
            break;
        }
        case M::AddI: e.add_reg_imm(gd(i.d), g(i.a, kS0), uint32_t(i.imm)); done(i.d); break;
        case M::SubI: e.sub_reg_imm(gd(i.d), g(i.a, kS0), uint32_t(i.imm)); done(i.d); break;
        case M::ShlI: e.lsl_imm(gd(i.d), g(i.a, kS0), uint8_t(i.imm)); done(i.d); break;
        case M::ShrI: e.lsr_imm(gd(i.d), g(i.a, kS0), uint8_t(i.imm)); done(i.d); break;
        case M::SarI: e.asr_imm(gd(i.d), g(i.a, kS0), uint8_t(i.imm)); done(i.d); break;
        case M::AndMask: e.insn(0x92400000u | (uint32_t(i.imm - 1) << 10) | (uint32_t(g(i.a, kS0)) << 5) | uint32_t(gd(i.d))); done(i.d); break;
        case M::Neg: e.neg_reg(gd(i.d), g(i.a, kS0)); done(i.d); break;
        case M::Inv: e.mvn_reg(gd(i.d), g(i.a, kS0)); done(i.d); break;
        case M::CSet: cmpI(i); e.cset(gd(i.d), i.cc); done(i.d); break;
        case M::FCSet: cmpF(i); e.cset(gd(i.d), i.cc); done(i.d); break;
        case M::FMul: fp2(0, i.f32, fd(i.d), f(i.a, kV0), f(i.b, kV1)); done(i.d); break;
        case M::FDiv: fp2(1, i.f32, fd(i.d), f(i.a, kV0), f(i.b, kV1)); done(i.d); break;
        case M::FAdd: fp2(2, i.f32, fd(i.d), f(i.a, kV0), f(i.b, kV1)); done(i.d); break;
        case M::FSub: fp2(3, i.f32, fd(i.d), f(i.a, kV0), f(i.b, kV1)); done(i.d); break;
        case M::FAbs: fp1(0x1E20C000u, i.f32, fd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::FSqrt: fp1(0x1E21C000u, i.f32, fd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::FFloor: fp1(0x1E254000u, i.f32, fd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::FSel: {
            const ArmVReg a = f(i.a, kV0), b = f(i.b, kV1);
            if (i.f32) e.fcmp_f32(a, b); else e.fcmp_f64(a, b);
            e.insn(0x1E200C00u | (i.f32 ? 0u : 0x400000u) | (uint32_t(b) << 16) | (uint32_t(i.cc) << 12) | (uint32_t(a) << 5) | uint32_t(fd(i.d)));
            done(i.d);
            break;
        }
        case M::FWiden: e.fcvt_d32(fd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::FNarrow: e.fcvt_s32d(fd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::FromI: if (i.f32) e.scvtf_f32_x(fd(i.d), g(i.a, kS0)); else e.scvtf_f64_x(fd(i.d), g(i.a, kS0)); done(i.d); break;
        case M::FromU: if (i.f32) e.ucvtf_f32_x(fd(i.d), g(i.a, kS0)); else e.ucvtf_f64_x(fd(i.d), g(i.a, kS0)); done(i.d); break;
        case M::ToI: if (i.f32) e.fcvtzs_x_f32(gd(i.d), f(i.a, kV0)); else e.fcvtzs_x_f64(gd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::ToU: if (i.f32) e.fcvtzu_x_f32(gd(i.d), f(i.a, kV0)); else e.fcvtzu_x_f64(gd(i.d), f(i.a, kV0)); done(i.d); break;
        case M::Ld: case M::LdX: mem(i, true); break;
        case M::St: case M::StX: mem(i, false); break;
        case M::Chk: cmpI(i); e.b_cond(ArmCond::cs, trapAt(int(i.t ? i.t : uint32_t(TrapReason::BoundsCheck)), "array/slice index out of bounds")); break;
        case M::Budget: budget(i.imm); break;
        case M::CallN: case M::CallS: callOut(i); break;
        case M::SampBase: sampleBase(i); break;
        case M::SampLen: sampleLen(i); break;
        case M::SampLd: sample(i, false); break;
        case M::SampSt: sample(i, true); break;
        case M::Jmp: if (i.t != next) e.b(lab[size_t(pos[i.t])]); break;
        case M::Br: case M::BrCmp: case M::BrFCmp: {
            const Label T = lab[size_t(pos[i.t])], F = lab[size_t(pos[i.f])];
            if (i.op == M::Br) {
                const XReg a = g(i.a, kS0);
                if (i.t == next) e.cbz64(a, F);
                else { e.cbnz64(a, T); if (i.f != next) e.b(F); }
                break;
            }
            if (i.op == M::BrCmp) cmpI(i); else cmpF(i);
            if (i.t == next) e.b_cond(ArmCond(uint8_t(i.cc) ^ 1), F);      // (also right for a float compare: what is not ordered takes the other way)
            else { e.b_cond(i.cc, T); if (i.f != next) e.b(F); }
            break;
        }
        case M::Ret:
            if (i.a >= 0) {
                if (var[size_t(i.a)].fp) { const ArmVReg s = f(i.a, ArmVReg::v0); if (s != ArmVReg::v0) e.fmov_f64(ArmVReg::v0, s); }
                else { const XReg s = g(i.a, XReg::x0); if (s != XReg::x0) e.mov_reg(XReg::x0, s); }
            }
            leave();
            break;
        case M::Trap: {
            const ThinTerm& t = *i.term;
            if (t.trap_text == 0) refuse();
            trapHere(int(t.trap_reason), trap_text_of(t.trap_text).c_str());
            break;
        }
        }
    }
    void trapHere(int reason, const char* detail) {     // as emit_trap: the stub does not come back
        e.mov_reg(XReg::x0, XReg::x19);
        e.mov_reg_imm64(XReg::x1, int64_t(reason));
        e.mov_reg_imm64(XReg::x2, int64_t(reinterpret_cast<uintptr_t>(detail)));
        e.mov_reg_imm64(XReg::x11, int64_t(reinterpret_cast<uintptr_t>(ctx.trap_stub)));
        e.blr(XReg::x11);
        e.udf(0);
    }

    CompiledFn run() {
        check();
        bl.resize(thf.blocks.size());
        select();
        liveness();
        while (sweep()) liveness();
        fuse();
        liveness();
        while (sweep()) liveness();
        hoist();
        liveness();
        for (size_t b = 0; b < bl.size(); ++b) schedule(b);
        layout();
        // constants and addresses that are used somewhere, at the very start
        {
            std::set<int> used;
            for (const auto& b : bl) for (const Ins& i : b) reads(i, [&](int v) { used.insert(v); });
            std::vector<Ins> first;
            for (const Ins& i : entry) if (used.count(i.d)) first.push_back(i);
            bl[0].insert(bl[0].begin(), first.begin(), first.end());
        }
        liveness();
        colour();

        for (size_t i = 0; i < bl.size(); ++i) lab.push_back(e.alloc_label());
        e.insn(0xA9BF7BFDu);                              // stp x29, x30, [sp, #-16]!
        e.add_reg_imm(XReg::x29, XReg::sp, 0);
        if (frameBytes) e.sub_reg_imm(XReg::sp, XReg::sp, uint32_t(frameBytes));
        int o = saveAt;
        for (int r : savedG) { e.str64(XReg(r), XReg::sp, uint32_t(o / 8)); o += 8; }
        for (int r : savedF) { e.str_f64(ArmVReg(r), XReg::sp, uint32_t(o / 8)); o += 8; }
        // a bool is its low byte, whatever the caller left above it (the ordinary generator loads just that byte)
        {
            int at3 = 0;
            for (const auto& p : thf.frame.params) {
                const Kind k = kind_of(p.ty);
                if (is_fp(k)) continue;
                if (k == Kind::B && entryLive.get(sv[p.off])) e.insn(0x12001C00u | (uint32_t(at3) << 5) | uint32_t(at3));      // and wN, wN, #255
                ++at3;
            }
        }
        // the parameters into their registers (or places)
        std::vector<std::pair<int, int>> mg, mf;
        int ng = 0, nf = 0;
        for (const auto& p : thf.frame.params) {
            const int v = sv[p.off];
            const bool fp = var[size_t(v)].fp;
            const int from = fp ? nf++ : ng++;
            if (!entryLive.get(v)) continue;
            if (loc[size_t(v)] >= 0) { if (loc[size_t(v)] != from) (fp ? mf : mg).push_back({from, loc[size_t(v)]}); }
            else if (spill[size_t(v)] >= 0) { if (fp) e.str_f64(ArmVReg(from), XReg::sp, uint32_t(spill[size_t(v)] / 8)); else e.str64(XReg(from), XReg::sp, uint32_t(spill[size_t(v)] / 8)); }
        }
        moves(mg, false);
        moves(mf, true);
        bool has = false;
        for (const ThinInstr& in : thf.blocks[0].instrs) if (in.op == ThinOp::BudgetCheck) has = true;
        if (ctx.emit_budget_checks && !has) { int64_t cost = 0; for (const auto& b : thf.blocks) cost += int64_t(b.instrs.size()) + 1; budget(cost); }
        for (size_t q = 0; q < order.size(); ++q) {
            const size_t b = size_t(order[q]);
            e.bind(lab[b]);
            const uint32_t next = q + 1 < order.size() ? thf.blocks[size_t(order[q + 1])].id : ~0u;
            for (const Ins& i : bl[b]) { if (i.op == M::Budget && !ctx.emit_budget_checks) continue; code(i, next); }
        }
        for (size_t k = 0; k < cold.size(); ++k) { const Cold c = cold[k]; e.bind(c.l); trapHere(c.reason, c.detail); }
        // the constants that are no short form of an instruction
        if (!lits.empty()) {
            while (e.code.size() % 8) e.udf(0);
            std::map<int, uint32_t> at2;
            for (const Lit& l : lits) if (!at2.count(l.k)) { at2[l.k] = uint32_t(e.code.size()); e.imm64(int64_t(pool[size_t(l.k)].first)); }
            for (const Lit& l : lits) {
                const uint32_t d = (at2[l.k] - l.at) / 4;
                if (d >= (1u << 18)) refuse();
                uint32_t w; std::memcpy(&w, &e.code[l.at], 4);
                w |= d << 5;
                std::memcpy(&e.code[l.at], &w, 4);
            }
        }
        // A conditional branch and a load of a literal reach 1 MiB. Every address in the pool behind the code has at least its own 8 bytes of code in front
        // of it, so a function of less than half of that is within reach of all of it; a longer one is left to the ordinary generator.
        if (e.code.size() >= (size_t(1) << 19)) refuse();
        e.resolve_fixups();
        for (const auto& af : e.abs_fixups()) {
            uint64_t v = af.kind == AbsFixup::DispatchTableBase ? uint64_t(ctx.dispatch_base) : uint64_t(ctx.globals_base);
            for (int k = 0; k < 8; ++k) e.code[af.code_offset + size_t(k)] = uint8_t(v >> (8 * k));
        }
        CompiledFn r;
        r.name = thf.name;
        const auto& nfx = e.native_fixups();
        for (size_t k = 0; k < natives.size(); ++k) {
            natives[k].b.code_offset = nfx.at(k).code_offset;
            const uint64_t v = reinterpret_cast<uintptr_t>(natives[k].target);
            for (int q = 0; q < 8; ++q) e.code[natives[k].b.code_offset + size_t(q)] = uint8_t(v >> (8 * q));
            r.native_fixups.push_back(natives[k].b);
        }
        r.abs_fixups = e.abs_fixups();
        r.page_start = e.needs_page_start();
        r.non_serializable_reason = "trap stub/context/detail pointers require a host runtime binding";
        r.bytes = std::move(e.code);
        r.stack_bytes = uint32_t(frameBytes + 16);
        return r;
    }
};

}  // namespace

static std::atomic<uint64_t> made{0};
uint64_t emit_arm64_num_made() { return made.load(std::memory_order_relaxed); }

bool emit_arm64_num(const ThinFunction& thf, const CodeGenCtx& ctx, CompiledFn& out) {
    try {
        NumEmit n(thf, ctx);
        out = n.run();
        made.fetch_add(1, std::memory_order_relaxed);
        return true;
    } catch (const Refuse&) {
        return false;
    }
}

}  // namespace ember

#endif
