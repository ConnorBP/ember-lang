// interp_bytecode_test: what the decoder of the ThinIR interpreter makes (src/thin_interp_bc.hpp) against the canonical handlers.
//
//  1. Small functions made by hand, each with a value that must be read before something changes its place, a loop, an element access or a trap
//     with a place of its own. Each runs three times: on the canonical handlers alone (BF_Canonical), decoded, and with a deliberate fault in the
//     decoder that this function must show (the control).
//  2. Random ThinIR, not by way of the language, so it holds what the lowering never makes: registers written in several blocks and read where a
//     path reaches them unwritten, slots that overlap or lie at odd offsets, homes that are addressed as places, narrow and wide views of one slot,
//     loads and stores through checked addresses into the frame and the globals, calls in between. Result, trap with its place and operands,
//     units and globals must be those of the canonical handlers; every decoded function passes interp_bc::audit().
//     Control: with a fault the same seeds must show a difference.
//  3. audit() itself: a good function with one field spoilt must be refused.
//
//   interp_bytecode_test [--seeds N] [--from S] [--verbose] [--show SEED]
#include "../src/thin_interp.hpp"
#include "../src/thin_interp_bc.hpp"
#include "../src/codegen.hpp"
#include "../src/context.hpp"
#include "../src/ast.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace ember;
namespace bc = ember::interp_bc;

namespace {
int g_fail = 0;
void ok(bool c, const std::string& what) { if (!c) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; } }

Type plain(Prim p) { Type t; t.prim = p; return t; }
const Type kI8 = plain(Prim::I8), kU8 = plain(Prim::U8), kI16 = plain(Prim::I16), kI32 = plain(Prim::I32), kU32 = plain(Prim::U32);
const Type kSliceI64 = [] { Type t; t.is_slice = true; t.elem = std::make_shared<Type>(type_i64()); return t; }();

// ---- natives the functions call
int64_t n_add3(int64_t a, int64_t b, int64_t c) { return int64_t(uint64_t(a) * 3 + uint64_t(b) * 5 + uint64_t(c) * 7); }
double n_half(double a, int64_t b) { return a * 0.5 + double(b); }
int64_t* g_poke = nullptr;   // the global a native changes
void n_poke(int64_t v) { if (g_poke) *g_poke = v; }

int64_t g_globals[64];       // (always at the same address: a program may look at the words of a slice)
struct World {
    std::unordered_map<std::string, NativeSig> natives;
    CodeGenCtx ctx;
    InterpDispatch dispatch;
    World() {
        auto add = [&](const char* name, void* fn, const Type& ret, std::vector<Type> ps) { NativeSig s; s.name = name; s.fn_ptr = fn; s.ret = ret; s.params = std::move(ps); natives[name] = s; };
        add("add3", reinterpret_cast<void*>(&n_add3), type_i64(), {type_i64(), type_i64(), type_i64()});
        add("half", reinterpret_cast<void*>(&n_half), type_f64(), {type_f64(), type_i64()});
        add("poke", reinterpret_cast<void*>(&n_poke), type_void(), {type_i64()});
        ctx.natives = &natives;
        ctx.globals_base = int64_t(reinterpret_cast<intptr_t>(g_globals));
        ctx.emit_budget_checks = true;
        ctx.emit_depth_checks = true;
    }
};

struct Outcome {
    bool trapped = false;
    int64_t value = 0;      // the result's bits, or the trap's reason
    Loc loc{0, 0};
    bool has_ops = false;
    int64_t a = 0, b = 0;
    int64_t left = 0;
    uint64_t globals = 0;
    bool operator==(const Outcome& o) const {
        return trapped == o.trapped && value == o.value && loc.line == o.loc.line && loc.col == o.loc.col && has_ops == o.has_ops && a == o.a && b == o.b &&
               left == o.left && globals == o.globals;
    }
    std::string text() const {
        return (trapped ? "trap " : "value ") + std::to_string(value) + " at " + std::to_string(loc.line) + ":" + std::to_string(loc.col) +
               (has_ops ? " ops " + std::to_string(a) + "," + std::to_string(b) : "") + " left " + std::to_string(left) + " globals " + std::to_string(globals);
    }
};

// Runs fns[0] with a fresh world; `fault` is the decoder's setting for everything decoded on the way.
Outcome run(const std::vector<ThinFunction>& fns, int fault, int64_t budget = 5000) {
    bc::g_bc_fault = fault;
    World w;
    for (size_t i = 0; i < 64; ++i) g_globals[i] = int64_t(i) * 11 - 40;
    g_poke = &g_globals[3];
    std::vector<ThinFunction> mine = fns;   // (copies: no tables of an earlier run)
    for (const ThinFunction& f : mine) w.dispatch.push_back(&f);
    context_t e;
    e.budget_remaining = budget;
    e.max_call_depth = 20;
    Outcome o;
    o.value = interpret_thin_i64_safe(mine[0], w.dispatch, w.ctx, &e, nullptr, 0, &o.trapped);
    if (o.trapped) { o.loc = interp_last_trap_loc(); o.has_ops = interp_last_trap_ops(&o.a, &o.b); }
    o.left = e.budget_remaining;
    o.globals = 1469598103934665603ull;
    for (int64_t v : g_globals) { o.globals ^= uint64_t(v); o.globals *= 1099511628211ull; }
    bc::g_bc_fault = bc::BF_None;
    return o;
}

// ---- making functions
struct Maker {
    ThinFunction f;
    uint32_t line = 1;
    explicit Maker(int32_t frame = 128) { f.name = "f"; f.ret_type = &type_i64(); f.frame.frame_size = frame; block(); }
    uint32_t block() { f.blocks.emplace_back(); f.blocks.back().id = uint32_t(f.blocks.size() - 1); f.blocks.back().term.kind = TermKind::None; return uint32_t(f.blocks.size() - 1); }
    uint32_t cur = 0;
    ThinInstr& op(ThinOp o, VReg d, VReg a, VReg b, const Type* t = &type_i64()) {
        ThinInstr in;
        in.op = o; in.dst = d; in.src1 = a; in.src2 = b; in.meta.type = t;
        in.meta.width = t ? bc::int_bits_bc(t) / 8 : 8;
        if (t && t->is_float()) { in.meta.is_f32 = t->prim == Prim::F32; in.meta.width = in.meta.is_f32 ? 4 : 8; }
        if (t && t->is_uint()) in.meta.is_unsigned = 1;
        in.loc = Loc{line++, 1};
        f.blocks[cur].instrs.push_back(in);
        return f.blocks[cur].instrs.back();
    }
    void konst(VReg d, int64_t v, const Type* t = &type_i64()) { op(ThinOp::ConstInt, d, 0, 0, t).imm.i = v; }
    void load(VReg d, int32_t off, const Type* t = &type_i64()) { op(ThinOp::LoadFrame, d, 0, 0, t).meta.frame_off = off; }
    void store(int32_t off, VReg v, const Type* t = &type_i64()) { op(ThinOp::StoreFrame, 0, v, 0, t).meta.frame_off = off; }
    void loadg(VReg d, uint32_t at) { ThinInstr& i = op(ThinOp::LoadGlobal, d, 0, 0); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.addend = at; }
    void storeg(uint32_t at, VReg v) { ThinInstr& i = op(ThinOp::StoreGlobal, 0, v, 0); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.addend = at; }
    void check(VReg idx, int64_t len) { ThinInstr& i = op(ThinOp::BoundsCheck, 0, idx, 0, nullptr); i.imm.i = len; }
    void elem(VReg addr, VReg idx, uint32_t at, int32_t width = 8) { ThinInstr& i = op(ThinOp::IndexAddr, addr, 0, idx); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.addend = at; i.meta.width = width; }
    void cmp(VReg d, int pred, VReg a, VReg b) { op(ThinOp::Cmp, d, a, b).meta.cmp = uint8_t(pred); }
    void budget(int64_t n) { op(ThinOp::BudgetCheck, 0, 0, 0, nullptr).imm.i = n; }
    ThinInstr& native(const char* name, VReg d, std::vector<VReg> args, const Type* ret = &type_i64(), std::vector<const Type*> types = {}) {
        ThinInstr& i = op(ThinOp::CallNative, d, 0, 0);
        i.meta.native_name = std::string(name);
        for (size_t n = 0; n < args.size(); ++n) { i.args.push_back(args[n]); i.arg_types.push_back(n < types.size() ? types[n] : &type_i64()); i.arg_frame_offs.push_back(-1); }
        i.ret_type = ret;
        return i;
    }
    void jmp(uint32_t t) { f.blocks[cur].term.kind = TermKind::Jmp; f.blocks[cur].term.target = t; }
    void br(VReg c, uint32_t t, uint32_t e) { ThinTerm& x = f.blocks[cur].term; x.kind = TermKind::Branch; x.cond = c; x.target = t; x.false_target = e; }
    void ret(VReg v) { f.blocks[cur].term.kind = TermKind::Return; f.blocks[cur].term.ret = v; }
};

// Writes zeros where the tables of the next run will lie: a register that a fault leaves unwritten must not hold what the run before left there.
void wipe() {
    Maker m(4096);
    m.konst(1, 0); m.store(-4096, 1); m.load(2, -4096); m.ret(2);
    run({m.f}, bc::BF_None);
}

// One function by hand: decoded it does what the canonical handlers do, and with the fault it does not.
void by_hand(const char* what, int fault, const Maker& m, int64_t budget = 5000) {
    const std::vector<ThinFunction> fns{m.f};
    const bc::BcFunction b = bc::predecode_function(m.f, 64, false);
    ok(!b.canonical, std::string(what) + ": the decoder takes the function (" + b.why + ")");
    const std::string wrong = bc::audit(b, m.f);
    ok(wrong.empty(), std::string(what) + ": audit: " + wrong);
    const Outcome want = run(fns, bc::BF_Canonical, budget), got = run(fns, bc::BF_None, budget);
    ok(want == got, std::string(what) + ": canonical [" + want.text() + "], decoded [" + got.text() + "]");
    wipe();
    if (fault) ok(!(run(fns, fault, budget) == want), std::string(what) + ": the control: fault " + std::to_string(fault) + " is not seen");
}

void hand_made() {
    {   // a cast that names no type, for nobody: the canonical handler traps
        Maker m;
        m.konst(1, 5); m.op(ThinOp::Cast, 0, 0, 0, nullptr); m.ret(1);
        by_hand("a cast without a type and without a target", 0, m);
        ok(run({m.f}, bc::BF_None).trapped, "a cast without a type traps");
    }
    for (int how = 0; how < 2; ++how) {   // a slice is stored, or moved, to a place eight bytes on from its own: its length is read before it is written over
        Maker m;
        for (int i = 0; i < 3; ++i) m.load(VReg(9 + i), -16 - 8 * i);   // (so that all three words are places, and the slice lies there)
        ThinInstr& g = m.op(ThinOp::LoadGlobal, 1, 0, 0, &kSliceI64); g.meta.base_kind = AbsFixup::GlobalsBase; g.meta.addend = 64; g.meta.frame_off = -32;
        if (how == 0) m.store(-24, 1, &kSliceI64);
        else m.op(ThinOp::Move, 3, 1, 0, &kSliceI64).meta.frame_off = -24;
        m.load(5, -16); m.ret(5);
        by_hand(how == 0 ? "a slice stored over its own length" : "a slice moved over its own length", 0, m);
        ok(run({m.f}, bc::BF_None).value == g_globals[9], "the length of the slice arrives");
    }
    {   // two words do not come back from a native: the register behind the result keeps what it held
        Maker m;
        m.konst(3, 1000); m.konst(1, 1); m.native("add3", 2, {1, 1, 1}, &kSliceI64); m.ret(3);
        by_hand("a native whose result is a slice", 0, m);
        ok(run({m.f}, bc::BF_None).trapped, "a native whose result is a slice traps");
    }
    {   // x = 5; v = x; x = 9; w = x; return v * 100 + w
        Maker m;
        m.konst(1, 5); m.store(-16, 1); m.load(2, -16); m.konst(3, 9); m.store(-16, 3); m.load(4, -16);
        m.konst(5, 100); m.op(ThinOp::Mul, 6, 2, 5); m.op(ThinOp::Add, 7, 6, 4); m.ret(7);
        by_hand("a value read before its slot is written", bc::BF_ForwardPastStore, m);
    }
    {   // the same with a write of half the slot
        Maker m;
        m.konst(1, 5); m.store(-16, 1); m.load(2, -16); m.konst(3, 9);
        ThinInstr& s = m.op(ThinOp::StoreFrame, 0, 3, 0, &kI32); s.meta.frame_off = -12; s.meta.field_off = 4; s.meta.width = 4;
        m.load(4, -16); m.op(ThinOp::Xor, 5, 2, 4); m.op(ThinOp::Sub, 6, 5, 2); m.ret(6);
        by_hand("a value read before half its slot is written", bc::BF_ForwardPastStore, m);
    }
    {   // a[0] is read, a call gets the address of the array, the value of before is used
        Maker m;
        m.f.frame.agg_exts.push_back({-32, 16});
        m.konst(1, 5); m.store(-32, 1); m.load(2, -32);
        m.konst(3, 0); ThinInstr& ia = m.op(ThinOp::IndexAddr, 4, 0, 3); ia.meta.frame_off = -32;
        ThinInstr& c = m.op(ThinOp::CallScript, 5, 0, 0); c.meta.slot = 1; c.args.push_back(4); c.arg_types.push_back(&type_i64()); c.arg_frame_offs.push_back(-1); c.ret_type = &type_i64();
        m.load(6, -32); m.konst(7, 100); m.op(ThinOp::Mul, 8, 2, 7); m.op(ThinOp::Add, 9, 8, 6); m.ret(9);
        Maker callee;   // fn(p) { *p = 77; return 1; }
        ThinFramePlan::ParamSpill p; p.name = "p"; p.ty = &type_i64(); p.off = -16; callee.f.frame.params.push_back(p);
        callee.load(1, -16); callee.konst(2, 77); callee.op(ThinOp::StoreAddr, 0, 2, 1); callee.konst(3, 1); callee.ret(3);
        const std::vector<ThinFunction> fns{m.f, callee.f};
        const Outcome want = run(fns, bc::BF_Canonical), got = run(fns, bc::BF_None);
        ok(!want.trapped && want.value == 577, "an array written by a call: the canonical handlers give 577, not " + want.text());
        ok(want == got, "an array written by a call: canonical [" + want.text() + "], decoded [" + got.text() + "]");
        ok(!(run(fns, bc::BF_ForwardPastCall) == want), "an array written by a call: the control is not seen");
    }
    {   // g is read, a native writes it, the value of before is an argument
        Maker m;
        m.loadg(1, 24); m.konst(2, 1234); m.native("poke", 0, {2}, &type_void()); m.loadg(3, 24); m.native("add3", 4, {1, 3, 2}); m.ret(4);
        by_hand("a global read before a native writes it", bc::BF_GlobalPastStore, m);
    }
    {   // ... and a store through an address writes it
        Maker m;
        m.loadg(1, 24); m.konst(2, 3); m.check(2, 64); m.elem(3, 2, 0); m.konst(4, 99); m.op(ThinOp::StoreAddr, 0, 4, 3); m.native("add3", 5, {1, 1, 4}); m.ret(5);
        by_hand("a global read before an element store writes it", bc::BF_GlobalPastStore, m);
    }
    for (int64_t ix : {int64_t(7), int64_t(8), int64_t(-1), int64_t(1) << 61, INT64_MIN, INT64_MAX}) {   // a[i], the check at a place of its own
        Maker m;
        m.konst(1, ix); m.store(-16, 1); m.load(2, -16); m.check(2, 8); m.elem(3, 2, 64); ThinInstr& l = m.op(ThinOp::LoadFrame, 4, 3, 0); l.meta.field_off = 0; m.ret(4);
        by_hand("an element access that traps at its check", ix == 7 ? 0 : bc::BF_TrapPlace, m);
        if (ix == 8) by_hand("one past the end", bc::BF_BoundsOneMore, m);
    }
    for (int pred = 0; pred < 6; ++pred) {   // for (i = 0; i PRED n; i += 1) s += i, with a budget that ends some of them
        for (int64_t budget : {5000, 61, 60, 59, 1}) {
            Maker m;
            const uint32_t top = m.block(), body = m.block(), out = m.block();
            m.konst(1, pred == 4 || pred == 5 ? 9 : 0); m.store(-16, 1); m.konst(2, pred == 5 ? 2 : pred == 4 ? 3 : 6); m.store(-24, 2); m.konst(3, 0); m.store(-32, 3); m.jmp(top);
            m.cur = top; m.load(4, -16); m.load(5, -24); m.cmp(6, pred, 4, 5); m.konst(7, 0); m.op(ThinOp::Cmp, 8, 6, 7, &type_bool()).meta.cmp = 0; m.br(8, out, body);
            m.cur = body; m.load(9, -32); m.load(10, -16); m.op(ThinOp::Add, 11, 9, 10); m.store(-32, 11); m.load(12, -16);
            m.konst(13, pred == 4 || pred == 5 ? -1 : 1); m.op(ThinOp::Add, 14, 12, 13); m.store(-16, 14); m.budget(7); m.jmp(top);
            m.cur = out; m.load(15, -32); m.load(16, -16); m.konst(17, 1000); m.op(ThinOp::Mul, 18, 15, 17); m.op(ThinOp::Add, 19, 18, 16); m.ret(19);
            const int fault = budget != 5000 ? 0 : pred == 2 ? bc::BF_LoopStep : 0;
            by_hand(("a loop with compare " + std::to_string(pred) + " and budget " + std::to_string(budget)).c_str(), fault, m, budget);
            if (budget == 5000 && pred != 0) by_hand("the sense of a loop's compare", bc::BF_KeepSense, m, budget);
            if (budget == 5000 && pred >= 1) by_hand("the budget of a loop", bc::BF_DropBudget, m, budget);
        }
    }
    {   // a result that does not fit its type
        Maker m;
        m.konst(1, 200, &kU8); m.op(ThinOp::Add, 2, 1, 1, &kU8); m.konst(3, 0); m.op(ThinOp::Add, 4, 2, 3); m.ret(4);
        by_hand("a narrow result", bc::BF_SkipNorm, m);
    }
    // A general handler writes its result into the home that the lowering gave it. Behind a struct whose size is no multiple of eight that home lies at
    // an odd offset, and the decoder keeps the register in the table and fetches it from there. (A global of 3, 5, 6 or 7 bytes is an operation that
    // only the general handler knows; a struct by value as an argument, where games meet this, is in tests/backend_conf/imported/odd_homes.ember.)
    for (int kind = 0; kind < 4; ++kind) {
        Maker m;
        const Type* t = kind == 1 ? &kI16 : &type_i64();
        ThinInstr& g = m.op(ThinOp::LoadGlobal, 1, 0, 0, t);
        g.meta.base_kind = AbsFixup::GlobalsBase; g.meta.addend = 32; g.meta.width = kind == 1 ? 3 : 5; g.meta.frame_off = -27;
        if (kind < 2) { m.konst(2, 100); m.op(ThinOp::Mul, 3, 1, 2); m.op(ThinOp::Add, 4, 3, 1); m.ret(4); }
        else {   // ... a float, in eight bytes and in four
            const Type* ft = kind == 2 ? &type_f64() : &type_f32();
            m.op(ThinOp::Cast, 2, 1, 0, ft).meta.frame_off = -35;
            ThinInstr& x = m.op(ThinOp::FAdd, 3, 2, 2, ft); x.meta.frame_off = -43; x.meta.is_f32 = !x.meta.is_f32;   // (a width that is not its type's: the general handler)
            m.op(ThinOp::FAdd, 4, 3, 2, ft); m.op(ThinOp::Cast, 5, 4, 0); m.ret(5);
        }
        by_hand("a result in a home at an odd offset", bc::BF_NotFetched, m);
        ok(bc::predecode_function(m.f, 64, false).why[0] == 0, "a decoded function has a reason not to be");
        bc::g_bc_fault = bc::BF_NoFetch;
        ok(bc::predecode_function(m.f, 64, false).canonical, "the control: without the fetch the function is not decoded");
        bc::g_bc_fault = bc::BF_None;
    }
    {   // the general handler writes it, a decoded instruction writes it again, a general handler reads it: that one would look in the home
        Maker m;
        ThinInstr& g = m.op(ThinOp::LoadGlobal, 1, 0, 0);
        g.meta.base_kind = AbsFixup::GlobalsBase; g.meta.addend = 32; g.meta.width = 5; g.meta.frame_off = -27;
        m.konst(1, 9); m.f.blocks[0].instrs.back().meta.frame_off = -27;
        ThinInstr& st = m.op(ThinOp::StoreGlobal, 0, 1, 0); st.meta.base_kind = AbsFixup::GlobalsBase; st.meta.addend = 48; st.meta.width = 5;
        m.ret(1);
        const std::vector<ThinFunction> fns{m.f};
        const Outcome want = run(fns, bc::BF_Canonical);
        ok(want == run(fns, bc::BF_None), "a register that both kinds write and a general handler reads");
        ok(!(want == run(fns, bc::BF_StaleHome)), "a register that both kinds write and a general handler reads: the control is not seen");
    }
    {   // the last field of a struct of two bytes: its load takes eight, and behind it lies the home of a result
        Maker m;
        m.konst(1, 1, &type_bool()); m.f.blocks[0].instrs.back().meta.frame_off = -24;
        m.konst(2, -3, &kI8);
        ThinInstr& s1 = m.op(ThinOp::StoreFrame, 0, 2, 0, &kI8); s1.meta.frame_off = -25; s1.meta.field_off = 1;
        m.load(3, -25, &kI8); m.konst(4, 10); m.op(ThinOp::Mul, 5, 3, 4); m.op(ThinOp::Add, 6, 5, 1); m.ret(6);
        by_hand("a narrow field before the home of another register", 0, m);
        bc::g_bc_fault = bc::BF_WideLoad;
        ok(bc::predecode_function(m.f, 64, false).canonical, "the control: with a load of eight bytes the function is not decoded");
        bc::g_bc_fault = bc::BF_None;
    }
    {   // a register written in two blocks and read in a third
        Maker m;
        const uint32_t a = m.block(), b = m.block(), c = m.block();
        m.loadg(1, 8); m.konst(2, 0); m.cmp(3, 2, 1, 2); m.br(3, a, b);
        m.cur = a; m.konst(4, 11); m.jmp(c);
        m.cur = b; m.konst(4, 22); m.jmp(c);
        m.cur = c; for (int i = 0; i < 4; ++i) m.op(ThinOp::Add, 4, 4, 4); m.ret(4);
        by_hand("a register from two blocks", bc::BF_DeadLiveOut, m);
    }
}

// ---- random ThinIR
struct Random {
    std::mt19937_64 g;
    Maker m;
    int n_regs, n_blocks;
    bool with_calls;
    int odd = 0;             // homes at odd offsets, as behind a struct whose size is no multiple of eight, and operations that only the general handlers know
    std::vector<VReg> ints, flts, pairs;   // registers that hold something of the kind (mostly: some reads are of any register)
    explicit Random(uint64_t seed, bool callee) : g(seed * 2 + (callee ? 1 : 0)), m(320), with_calls(!callee) {
        n_regs = 8 + r(20);
        n_blocks = 1 + r(6);
        if (ch(35)) odd = 1 + r(7);
    }
    int r(int n) { return int(g() % uint64_t(n)); }
    bool ch(int pct) { return r(100) < pct; }
    template <class T> T pick(std::initializer_list<T> l) { return *(l.begin() + r(int(l.size()))); }
    VReg reg() { return VReg(1 + r(n_regs)); }
    bool rare() { return r(400) == 0; }
    VReg int_reg() { return ints.empty() || rare() ? reg() : ints[size_t(r(int(ints.size())))]; }
    VReg flt_reg() { return flts.empty() || rare() ? reg() : flts[size_t(r(int(flts.size())))]; }
    std::map<VReg, const Type*> types;   // what a register holds: mostly always the same type
    const Type* type_for(VReg v) { if (rare()) return int_type(); auto it = types.find(v); if (it == types.end()) it = types.emplace(v, int_type()).first; return it->second; }
    const Type* int_type() { return ch(70) ? &type_i64() : pick({&kI32, &kU8, &type_bool(), &kI16, &kU32, &kI8}); }
    const Type* flt_type() { return ch(60) ? &type_f64() : &type_f32(); }
    int32_t slot() { return ch(80) ? -8 * (1 + r(10)) : -(8 + r(90)); }     // some at odd offsets, overlapping their neighbours
    // The home of a register: mostly always the same one, mostly its own and below the places.
    std::map<VReg, int32_t> homes;
    void homed(ThinInstr& i) { i.meta.frame_off = home(i.dst); }
    int32_t home(VReg v) {
        if (rare()) return ch(50) ? 0 : slot();
        auto it = homes.find(v);
        if (it == homes.end()) it = homes.emplace(v, ch(40) ? 0 : ch(92) ? -(96 + 8 * int32_t(homes.size() % 27)) - odd : slot()).first;
        return it->second;
    }
    // A new integer (float) register: mostly one of a part of the numbers that only ever holds that kind.
    VReg new_int() { const VReg v = !rare() ? VReg(1 + r(n_regs * 2 / 3)) : reg(); ints.push_back(v); return v; }
    // ... one without a home, for what a load of a slot gives
    VReg bare_flt() { for (int i = 0; i < 8; ++i) { const VReg v = new_flt(); if (rare() || home(v) == 0) return v; flts.pop_back(); } return new_flt(); }
    VReg bare_int() { for (int i = 0; i < 8; ++i) { const VReg v = new_int(); if (rare() || home(v) == 0) return v; ints.pop_back(); } return new_int(); }
    VReg new_flt() { const VReg v = !rare() ? VReg(1 + n_regs * 2 / 3 + r(n_regs - n_regs * 2 / 3)) : reg(); flts.push_back(v); return v; }
    int64_t number() { return ch(70) ? r(20) - 4 : pick<int64_t>({255, 256, 65536, INT32_MAX, int64_t(INT32_MAX) + 1, INT64_MAX, INT64_MIN, -1, int64_t(1) << 61}); }

    // What only the general handlers know: words of 3, 5, 6 and 7 bytes of the globals, and float operations of another width than their type's.
    void general() {
        const int k = r(100);
        if (k < 80) {
            const bool load = k < 45;
            const VReg v = load ? new_int() : int_reg();
            ThinInstr& i = m.op(load ? ThinOp::LoadGlobal : ThinOp::StoreGlobal, load ? v : 0, load ? 0 : v, 0, load ? type_for(v) : int_type());
            i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.addend = uint32_t(8 * r(60)); i.meta.width = pick({3, 5, 6, 7});
            if (load) homed(i);
        } else {
            const Type* t = flt_type();
            const VReg a = flt_reg(), b = flt_reg(), d = new_flt();
            ThinInstr& i = m.op(pick({ThinOp::FAdd, ThinOp::FMul}), d, a, b, t);
            i.meta.is_f32 = !i.meta.is_f32;
            homed(i);
        }
    }
    void one() {
        if (odd && ch(15)) { general(); return; }
        const int k = r(100);
        if (k < 14) { const VReg d = new_int(); m.konst(d, number(), type_for(d)); homed(last()); }
        else if (k < 16) { const Type* t = flt_type(); ThinInstr& i = m.op(ThinOp::ConstFloat, new_flt(), 0, 0, t); i.imm.f = pick({0.0, 1.5, -2.25, 1e300, 0.1}); homed(i); }
        else if (k < 30) { const VReg d = bare_int(); m.load(d, slot(), type_for(d)); }
        else if (k < 42) {
            m.store(slot(), int_reg(), int_type());
            if (odd && ch(40)) last().meta.field_off = 1;   // (a field of a struct: so many bytes as it has and no more)
        }
        else if (k < 44) { const Type* t = flt_type(); m.load(bare_flt(), slot(), t); }
        else if (k < 46) { const Type* t = flt_type(); m.store(slot(), flt_reg(), t); }
        else if (k < 50) { m.loadg(new_int(), uint32_t(8 * r(64))); homed(last()); }
        else if (k < 53) m.storeg(uint32_t(8 * r(64)), int_reg());
        else if (k < 68) {
            const ThinOp o = pick({ThinOp::Add, ThinOp::Add, ThinOp::Sub, ThinOp::Mul, ThinOp::And, ThinOp::Or, ThinOp::Xor, ThinOp::Shl, ThinOp::Shr, ThinOp::Div, ThinOp::Mod});
            const VReg a = int_reg(), b = ch(70) ? int_reg() : 0;
            const VReg d = new_int();
            ThinInstr& i = m.op(o, d, a, b, type_for(d));
            i.imm.i = number(); homed(i);
        } else if (k < 71) { const ThinOp o = pick({ThinOp::Neg, ThinOp::Not, ThinOp::BitNot, ThinOp::Move}); const VReg a = int_reg(); const VReg d = new_int(); homed(m.op(o, d, a, 0, type_for(d))); }
        else if (k < 78) {
            const VReg a = int_reg(), b = ch(60) ? int_reg() : 0;
            const VReg d = new_int();
            ThinInstr& i = m.op(ThinOp::Cmp, d, a, b, type_for(d));
            i.imm.i = ch(50) ? 0 : number(); i.meta.cmp = uint8_t(r(6)); i.meta.is_unsigned = ch(20); homed(i);
        } else if (k < 80) {
            const Type* t = flt_type();
            const VReg a = flt_reg(), b = flt_reg();
            if (ch(50)) homed(m.op(pick({ThinOp::FAdd, ThinOp::FSub, ThinOp::FMul, ThinOp::FDiv}), new_flt(), a, b, t));
            else { ThinInstr& i = m.op(ThinOp::Cmp, bare_int(), a, b, t); i.meta.cmp = uint8_t(r(6)); }
        } else if (k < 82) {
            if (ch(50)) { const VReg a = int_reg(); const Type* t = flt_type(); homed(m.op(ThinOp::Cast, new_flt(), a, 0, t)); }
            else { const VReg a = ch(50) ? flt_reg() : int_reg(); const VReg d = bare_int(); const Type* t = type_for(d); if (t->prim == Prim::Bool) t = &type_i64(); homed(m.op(ThinOp::Cast, d, a, 0, t)); }
        } else if (k < 92) element();
        else if (k < 94) m.budget(1 + r(30));
        else if (k < 95) { m.op(ThinOp::DepthCheck, 0, 0, 0, nullptr); last().loc = Loc{m.line, 1}; if (with_calls) script(); }
        else if (k < 97) { const VReg a = int_reg(), b = int_reg(), c = int_reg(); homed(m.native("add3", new_int(), {a, b, c})); }
        else if (k < 98) { const VReg a = int_reg(); m.native("poke", 0, {a}, &type_void()); }
        else if (k < 99) { const VReg a = flt_reg(), b = int_reg(); homed(m.native("half", new_flt(), {a, b}, &type_f64(), {&type_f64(), &type_i64()})); }
        else pair();
    }
    ThinInstr& last() { return m.f.blocks[m.cur].instrs.back(); }
    // idx checked against a length that the array really has; then the address, and a load or a store through it (an index register that the address
    // register replaces is used up)
    void element() {
        const VReg idx = bare_int(), addr = VReg(n_regs + 1 + r(3)), val = int_reg();
        m.load(idx, slot());
        if (ch(70)) m.op(ThinOp::And, idx, idx, 0).imm.i = 7;
        const bool in_frame = ch(35);
        const int64_t len = in_frame ? 4 : 16;
        if (ch(50)) m.check(idx, len);
        else { const VReg l = VReg(n_regs + 4); m.konst(l, len); m.op(ThinOp::BoundsCheck, 0, idx, l, nullptr); }
        const Type* t = int_type();
        if (in_frame) { ThinInstr& i = m.op(ThinOp::IndexAddr, addr, 0, idx); i.meta.frame_off = -48; i.meta.width = 8; }
        else m.elem(addr, idx, uint32_t(8 * r(40)), 8);
        if (ch(50)) { const VReg d = new_int(); m.op(ThinOp::LoadFrame, d, addr, 0, type_for(d)).meta.field_off = ch(70) ? 0 : 8; homed(last()); }
        else { m.op(ThinOp::StoreAddr, 0, val, addr, t).meta.frame_off = 0; }
    }
    void pair() {
        const VReg p = VReg(n_regs + 6);
        const int32_t o = slot();
        ThinInstr& ms = m.op(ThinOp::MakeSlice, p, 0, 0, &kSliceI64);
        ms.meta.base_kind = AbsFixup::GlobalsBase; ms.meta.addend = 64; ms.meta.len = 8;
        m.store(o < -16 ? o : -24, p, &kSliceI64);
        m.load(p, o < -16 ? o : -24, &kSliceI64);
        const VReg idx = bare_int();
        m.konst(idx, r(9));
        m.op(ThinOp::BoundsCheck, 0, idx, p + 1, nullptr);
        m.op(ThinOp::IndexAddr, VReg(n_regs + 1), p, idx).meta.width = 8;
        m.op(ThinOp::LoadFrame, bare_int(), VReg(n_regs + 1), 0);
    }
    void script() {
        const VReg a = int_reg(), b = int_reg();
        ThinInstr& c = m.op(ThinOp::CallScript, new_int(), 0, 0);
        c.meta.slot = 1; c.ret_type = &type_i64(); homed(c);
        for (VReg v : {a, b}) { c.args.push_back(v); c.arg_types.push_back(&type_i64()); c.arg_frame_offs.push_back(-1); }
    }
    ThinFunction make() {
        for (int b = 1; b < n_blocks; ++b) m.block();
        if (!with_calls) for (int p = 0; p < 2; ++p) { ThinFramePlan::ParamSpill s; s.name = "p"; s.ty = &type_i64(); s.off = -8 * (p + 1); m.f.frame.params.push_back(s); }
        if (ch(70)) m.f.frame.agg_exts.push_back({-48, 32});
        if (ch(60)) m.f.frame.spill_base = 96;
        for (int i = 0; i < 4; ++i) m.konst(VReg(1 + i), number());   // something to read
        for (int i = 1; i <= 4; ++i) { ints.push_back(VReg(i)); homes[VReg(i)] = 0; types[VReg(i)] = &type_i64(); }
        homes[VReg(n_regs)] = 0;
        m.op(ThinOp::ConstFloat, VReg(n_regs), 0, 0, &type_f64()).imm.f = 2.5;
        flts.push_back(VReg(n_regs));
        for (int b = 0; b < n_blocks; ++b) {
            m.cur = uint32_t(b);
            const size_t ni = ints.size(), nf = flts.size();
            for (int i = 1 + r(14); i > 0; --i) one();
            const VReg c = int_reg();
            const int k = r(10);
            m.budget(3 + r(9));   // (every way back is paid for)
            if (b + 1 == n_blocks || k < 1) m.ret(int_reg());
            else if (k < 4) m.jmp(uint32_t(1 + r(n_blocks - 1)));
            else m.br(c, uint32_t(1 + r(n_blocks - 1)), uint32_t(b + 1));
            if (ch(96)) { ints.resize(std::min(ints.size(), std::max<size_t>(ni, 4))); flts.resize(std::min(flts.size(), std::max<size_t>(nf, 1))); }   // mostly not read by the blocks after it
        }
        return m.f;
    }
};

struct Tally { int differ = 0, trapped = 0, canonical = 0, total = 0; std::map<std::string, int> why; };
Tally random_ir(uint64_t from, int seeds, int fault, bool verbose, int stop_after) {
    Tally t;
    for (uint64_t s = from; s < from + uint64_t(seeds); ++s) {
        const std::vector<ThinFunction> fns{Random(s, false).make(), Random(s, true).make()};
        bool all_fast = true;
        for (const ThinFunction& f : fns) {
            bc::g_bc_fault = fault;
            const bc::BcFunction b = bc::predecode_function(f, 64, false);
            bc::g_bc_fault = bc::BF_None;
            if (b.canonical) { all_fast = false; ++t.why[b.why]; }
            const std::string wrong = bc::audit(b, f);
            if (!wrong.empty() && !fault) { ok(false, "seed " + std::to_string(s) + ": audit: " + wrong); }
        }
        const Outcome want = run(fns, bc::BF_Canonical), got = run(fns, fault);
        ++t.total;
        t.canonical += !all_fast;
        t.trapped += want.trapped;
        if (!(want == got)) {
            if (!fault || verbose) std::printf("%sseed %llu: canonical [%s], decoded [%s]\n", fault ? "  (control) " : "FAIL: ", (unsigned long long)s, want.text().c_str(), got.text().c_str());
            if (!fault) ++g_fail;
            if (++t.differ >= stop_after) break;
        }
    }
    return t;
}

// ---- the audit refuses what is wrong
void audit_controls() {
    Maker m;
    const uint32_t a = m.block(), b = m.block();
    m.konst(1, 3); m.store(-16, 1); m.load(2, -16); m.check(2, 8); m.elem(3, 2, 64); m.op(ThinOp::LoadFrame, 4, 3, 0); m.native("add3", 5, {4, 4, 2}); m.cmp(6, 2, 5, 1); m.br(6, a, b);
    m.cur = a; m.ret(5);
    m.cur = b; m.op(ThinOp::CatchCleanup, 0, 0, 0); m.ret(4);
    const bc::BcFunction good = bc::predecode_function(m.f, 64, false);
    ok(!good.canonical && bc::audit(good, m.f).empty(), "the function the audit is tried on is good: " + bc::audit(good, m.f));
    int tried = 0, refused = 0;
    auto spoil = [&](const char* what, auto&& f) {
        bc::BcFunction x = good;
        if (!f(x)) { ok(false, std::string("nothing to spoil: ") + what); return; }
        ++tried;
        if (!bc::audit(x, m.f).empty()) ++refused; else ok(false, std::string("the audit passes a function with ") + what);
    };
    auto first = [](bc::BcFunction& x, auto&& want) -> bc::BcInstr* { for (size_t pc = 0; pc < x.code.size(); ++pc) { if (want(bc::kBcOps[x.code[pc].op])) return &x.code[pc]; if (bc::kBcOps[x.code[pc].op].p & bc::P_EXT) ++pc; } return nullptr; };
    spoil("an unknown opcode", [&](bc::BcFunction& x) { x.code[0].op = bc::OP_COUNT; return true; });
    for (int32_t l : {0, 4, -4096, 1 << 20}) spoil("a write outside", [&](bc::BcFunction& x) { bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return o.a == bc::M_W; }); if (i) i->a = l; return i != nullptr; });
    spoil("a write to a constant", [&](bc::BcFunction& x) { bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return o.a == bc::M_W; }); if (i) i->a = int32_t(x.n_regs) * 8; return i != nullptr; });
    spoil("a read outside", [&](bc::BcFunction& x) { bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return o.b == bc::M_R; }); if (i) i->b = -4096; return i != nullptr; });
    spoil("a jump outside", [&](bc::BcFunction& x) { bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return o.a == bc::M_J; }); if (i) i->a = int32_t(x.code.size()); return i != nullptr; });
    spoil("a jump into a second word", [&](bc::BcFunction& x) {
        int32_t ext = -1;
        for (size_t pc = 0; pc < x.code.size(); ++pc) if (x.code[pc].op == bc::OP_EXT) ext = int32_t(pc);
        bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return o.a == bc::M_J; });
        if (i && ext >= 0) i->a = ext;
        return i && ext >= 0;
    });
    spoil("a missing second word", [&](bc::BcFunction& x) { for (auto& i : x.code) if (i.op == bc::OP_EXT) { i.op = bc::OP_MOV; return true; } return false; });
    spoil("a length outside", [&](bc::BcFunction& x) { for (auto& i : x.code) if (i.op == bc::OP_EXT) { i.a = 4; return true; } return false; });
    spoil("an argument outside", [&](bc::BcFunction& x) { if (x.args.empty()) return false; x.args[0].loc = 1 << 24; return true; });
    spoil("a site outside", [&](bc::BcFunction& x) { bc::BcInstr* i = first(x, [](const bc::BcOpInfo& o) { return (o.p & bc::P_CALL) != 0; }); if (i) i->b = 99; return i != nullptr; });
    spoil("no end", [&](bc::BcFunction& x) { x.code.back().op = bc::OP_MOV; x.code.back().a = 8; x.code.back().b = 8; return true; });
    spoil("a short source map", [&](bc::BcFunction& x) { x.src_map.pop_back(); return true; });
    spoil("a source outside", [&](bc::BcFunction& x) { x.src_map[0].block = 99; return true; });
    spoil("a handler without tables", [&](bc::BcFunction& x) { x.tables = false; return first(x, [](const bc::BcOpInfo&) { return true; }) != nullptr; });
    std::printf("audit: %d of %d spoilt functions refused\n", refused, tried);
}
}  // namespace

int main(int argc, char** argv) {
    int seeds = 10000;
    uint64_t from = 1;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--seeds" && i + 1 < argc) seeds = std::atoi(argv[++i]);
        else if (a == "--from" && i + 1 < argc) from = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--verbose") verbose = true;
        else if (a == "--show" && i + 1 < argc) {   // one random program: its ThinIR and both outcomes
            const uint64_t seed = std::strtoull(argv[++i], nullptr, 10);
            const std::vector<ThinFunction> fns{Random(seed, false).make(), Random(seed, true).make()};
            for (const ThinFunction& f : fns) std::printf("%s\n", dump(f).c_str());
            std::fflush(stdout);
            std::printf("canonical: %s\n", run(fns, bc::BF_Canonical).text().c_str());
            std::printf("decoded:   %s\n", run(fns, bc::BF_None).text().c_str());
            return 0;
        }
        else { std::fprintf(stderr, "usage: interp_bytecode_test [--seeds N] [--from S] [--verbose] [--show SEED]\n"); return 2; }
    }
    hand_made();
    audit_controls();
    const Tally t = random_ir(from, seeds, bc::BF_None, verbose, 20);
    std::printf("random ThinIR: %d programs, %d end in a trap, %d hold a function the decoder leaves to the canonical handlers, %d differ\n", t.total, t.trapped, t.canonical, t.differ);
    if (verbose) for (const auto& w : t.why) std::printf("  %6d %s\n", w.second, w.first.c_str());
    // the programs must be worth something: not all traps, most of them decoded
    ok(t.trapped < t.total * 8 / 10, "too many of the random programs trap");
    ok(t.canonical < t.total * 6 / 10, "too many of the random programs are not decoded");
    for (int fault : {bc::BF_ForwardPastStore, bc::BF_KeepSense, bc::BF_BoundsOneMore, bc::BF_SkipNorm, bc::BF_TrapPlace, bc::BF_DeadLiveOut, bc::BF_NotFetched}) {
        const Tally c = random_ir(from, std::max(seeds, 3000), fault, verbose, 1);
        ok(c.differ > 0, "control: fault " + std::to_string(fault) + " changes nothing in the random programs");
        std::printf("control: fault %d is seen after %d programs\n", fault, c.total);
    }
    std::printf("interp_bytecode_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
