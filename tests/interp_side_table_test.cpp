// interp_side_table_test: the interpreter's per-function side tables (dense VReg tables, entry charge, GC map) live on the
// ThinFunction, so a swapped or dropped function takes them along.
//
//  1. a function, interpreted, replaced by another one built in the SAME storage (the address a stale table keyed by the
//     function's address would be found at) with the same shape but other VReg numbers, runs correctly;
//  2. the control: the first function's table handed over to the second (a table kept over the swap) makes the run fail,
//     which is what the test then reports as "the control failed as it must";
//  3. a copy of a function does not carry the table (it builds its own).
#include "../src/thin_interp.hpp"
#include "../src/thin_ir.hpp"
#include "../src/codegen.hpp"
#include "../src/context.hpp"
#include "../src/ast.hpp"
#include "../src/ember_pass.hpp"

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

using namespace ember;

// The control for the arena test below: a big array allocation can be made to fail (a host that is out of memory).
static bool g_fail_big_new = false;
void* operator new[](size_t n) {
    if (g_fail_big_new && n >= (size_t(8) << 20)) throw std::bad_alloc();
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

namespace {
int g_fail = 0;
void ok(bool c, const std::string& what) { if (!c) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; } }

// return (a + b) with the three registers numbered base, base + 1, base + 2
ThinFunction make_fn(VReg base, int64_t a, int64_t b) {
    ThinFunction f;
    f.name = "f";
    f.ret_type = &type_i64();
    ThinBlock blk;
    auto konst = [&](VReg d, int64_t v) {
        ThinInstr in; in.op = ThinOp::ConstInt; in.dst = d; in.imm.i = v; in.meta.type = &type_i64(); in.meta.width = 8; return in;
    };
    blk.instrs.push_back(konst(base, a));
    blk.instrs.push_back(konst(base + 1, b));
    ThinInstr add; add.op = ThinOp::Add; add.dst = base + 2; add.src1 = base; add.src2 = base + 1; add.meta.type = &type_i64(); add.meta.width = 8;
    blk.instrs.push_back(add);
    blk.term.kind = TermKind::Return;
    blk.term.ret = base + 2;
    f.blocks.push_back(blk);
    return f;
}

int64_t run(const ThinFunction& f, bool* trapped) {
    CodeGenCtx ctx;
    ctx.emit_budget_checks = false;
    ctx.emit_depth_checks = false;
    InterpDispatch d;
    context_t ectx;
    return interpret_thin_i64_safe(f, d, ctx, &ectx, nullptr, 0, trapped);
}
}  // namespace

// (for the in-place edit test) a pass that renames a register in the middle of the first block
struct RenamePass : EmberPassInfoMixin<RenamePass> {
    static constexpr const char* pass_name = "rename_mid";
    EmberPreserved run(ThinFunction& f, EmberAnalysisManager&) { f.blocks[0].instrs[2].dst = 900; f.blocks[0].instrs[3].src1 = 900; return EmberPreserved::none(); }
};

int main() {
    alignas(ThinFunction) unsigned char slot[sizeof(ThinFunction)];
    ThinFunction* f1 = new (slot) ThinFunction(make_fn(1, 5, 7));
    bool tr = false;
    ok(run(*f1, &tr) == 12 && !tr, "the first function runs (5 + 7)");
    ok(f1->interp_side.p != nullptr, "the interpreter keeps its table on the function");
    auto stale = f1->interp_side.p;   // what a cache outliving the function would hold
    f1->~ThinFunction();

    // the swap: another function in the same storage, same shape, much larger VReg numbers
    ThinFunction* f2 = new (slot) ThinFunction(make_fn(40, 100, 23));
    ok(f2->interp_side.p == nullptr, "a new function starts without a table");
    tr = false;
    ok(run(*f2, &tr) == 123 && !tr, "the swapped function runs on its own table (100 + 23)");

    // an old table kept over a swap (made for VReg numbers up to 3) does not belong to the function: it is seen (the fingerprint holds the
    // terminator and last instruction) and the tables are built again, so the run is right. (Before the fingerprint saw them, this run gave a
    // wrong value or a trap.)
    ThinFunction g = make_fn(40, 100, 23);
    g.interp_side.p = stale;
    tr = false;
    const int64_t r = run(g, &tr);
    ok(!tr && r == 123, "a table kept over a swap is not taken for the function's own (the run is right)");
    ok(g.interp_side.p != stale, "and the function has a table of its own again");

    // a copy does not take the table along
    ThinFunction c = *f2;
    ok(c.interp_side.p == nullptr, "a copy of a function carries no table");
    tr = false;
    ok(run(c, &tr) == 123 && !tr, "the copy runs");
    f2->~ThinFunction();

    // a malformed function with a huge register number is refused with a trap: its tables are never allocated (they would
    // be gigabytes per call; on a 32-bit target the byte count would wrap and the table would be too small for its index)
    for (VReg base : {VReg(0x30000000), VReg(0x10000001), VReg(0xFFFFFFF0), VReg(0xFFFFFFFD)}) {
        ThinFunction h = make_fn(base, 1, 2);
        tr = false;
        run(h, &tr);
        ok(tr, "a function with register number " + std::to_string(base) + " traps");
        ok(h.interp_side.p == nullptr, "and gets no table");
    }
    // the largest numbers the lowering can reach still run
    {
        ThinFunction h = make_fn(300000, 20, 22);
        tr = false;
        ok(run(h, &tr) == 42 && !tr, "a function with register numbers near 300000 runs");
    }
    // an edit in place that keeps the number of blocks and instructions: the tables follow it (the result register moved to a number
    // beyond the old table)
    {
        ThinFunction h = make_fn(1, 5, 7);
        tr = false;
        ok(run(h, &tr) == 12 && !tr, "an edited function: the first run");
        h.blocks[0].instrs[2].dst = 60;
        h.blocks[0].term.ret = 60;
        tr = false;
        ok(run(h, &tr) == 12 && !tr, "a function edited in place (same counts, its result moved to register 60) runs on new tables, not the old ones");
        h.invalidate_interp_side();
        ok(h.interp_side.p == nullptr, "invalidate_interp_side drops the tables");
        tr = false;
        ok(run(h, &tr) == 12 && !tr && h.interp_side.p != nullptr, "and the function runs and builds them again");
    }
    // the tables of the same new functions built by four threads at once (for the sanitizers: a race is seen there)
    {
        std::vector<ThinFunction> fns;
        for (int i = 0; i < 200; ++i) fns.push_back(make_fn(1 + i % 7, i, 1));
        std::vector<int> bad(4, 0);
        std::vector<std::thread> th;
        for (int t = 0; t < 4; ++t) th.emplace_back([&, t] {
            for (int i = 0; i < 200; ++i) { bool trp = false; if (run(fns[i], &trp) != i + 1 || trp) ++bad[t]; }
        });
        for (auto& x : th) x.join();
        ok(bad[0] + bad[1] + bad[2] + bad[3] == 0, "four threads running the same new functions get right results");
    }
    // a pass that edits a function in place, in the middle of a block (the counts, the last instruction and the terminator stay as they were, so
    // the fingerprint cannot see it): the pass manager drops the interpreter's cached tables and pre-decoded bytecode, and the next run rebuilds them
    // for the edited function.
    // CONTROL: the same edit made behind the manager's back keeps the cached pre-decoded bytecode, so the run still produces the pre-edit result.
    {
        auto five = [] {   // v1 = 5; v2 = 7; v3 = v1 + v2; v4 = v3 + v2; v6 = 1; return v4
            ThinFunction f = make_fn(1, 5, 7);
            ThinBlock& b = f.blocks[0];
            ThinInstr add; add.op = ThinOp::Add; add.dst = 4; add.src1 = 3; add.src2 = 2; add.meta.type = &type_i64(); add.meta.width = 8;
            b.instrs.push_back(add);
            ThinInstr k; k.op = ThinOp::ConstInt; k.dst = 6; k.imm.i = 1; k.meta.type = &type_i64(); k.meta.width = 8;
            b.instrs.push_back(k);
            b.term.ret = 4;
            return f;
        };
        auto edit_mid = [](ThinFunction& f) { f.blocks[0].instrs[2].dst = 900; f.blocks[0].instrs[3].src1 = 900; f.blocks[0].instrs[0].imm.i = 50; };
        ThinFunction f = five();
        tr = false;
        ok(run(f, &tr) == 19 && !tr, "in-place edit: the function runs before the pass (5 + 7 + 7)");
        auto old_f = f.interp_side.p;
        EmberPassManager pm;
        pm.add_pass(RenamePass{});
        EmberAnalysisManager am;
        pm.run(f, am);
        ok(f.interp_side.p == nullptr, "in-place edit: the pass manager drops the cached tables after a pass that changed the function");
        tr = false;
        ok(run(f, &tr) == 19 && !tr && f.interp_side.p != old_f, "in-place edit: after a pass renamed a register in the middle of a block the run rebuilds and is right");
        ThinFunction g = five();
        tr = false;
        ok(run(g, &tr) == 19 && !tr, "in-place edit, control: initial run (5 + 7 + 7)");
        auto old_g = g.interp_side.p;
        edit_mid(g);
        tr = false;
        const int64_t stale_r = run(g, &tr);
        ok(!tr && stale_r == 19 && g.interp_side.p == old_g, "in-place edit, control: the edit without the pass manager keeps running the cached pre-decoded bytecode");
        g.invalidate_interp_side();
        tr = false;
        ok(run(g, &tr) == 64 && !tr && g.interp_side.p != old_g, "in-place edit: invalidate_interp_side() rebuilds for the edited function (50 + 7 + 7)");
        // a function moved from keeps no table
        ThinFunction m1 = five();
        tr = false; run(m1, &tr);
        ThinFunction m2 = std::move(m1);
        ok(m1.interp_side.hot.load() == nullptr && m2.interp_side.hot.load() != nullptr, "a function moved from keeps no pointer to the tables");
    }
    // a failed allocation for the tables gives the arena back: the first array of the call is taken, the second cannot be
    {
        ThinFunction h = make_fn(1u << 20, 1, 2);   // tables of a million registers: far over what a chunk holds
        h.frame.frame_size = 4096;
        tr = false;
        run(h, &tr);   // (a first run: the thread's first chunk exists afterwards)
        ok(!tr && interp_arena_in_use_for_test() == 0, "the arena is empty after a run");
        ThinFunction g = make_fn((1u << 20) + 1, 1, 2);
        g.frame.frame_size = 4096;
        g_fail_big_new = true;
        tr = false;
        run(g, &tr);
        g_fail_big_new = false;
        ok(tr, "a table that cannot be allocated ends the run in a trap");
        ok(interp_arena_in_use_for_test() == 0, "and the frame taken before it is given back (in use: " + std::to_string(interp_arena_in_use_for_test()) + " bytes)");
    }
    // a depth limit of INT32_MIN: `limit - 1` wrapped to the largest number and nothing ever trapped
    {
        ThinFunction h = make_fn(1, 5, 7);
        ThinInstr dc; dc.op = ThinOp::DepthCheck;
        h.blocks[0].instrs.insert(h.blocks[0].instrs.begin(), dc);
        CodeGenCtx cx; cx.emit_budget_checks = false; cx.emit_depth_checks = true;
        InterpDispatch d; context_t ec;
        ec.call_depth = 0; ec.max_call_depth = INT32_MIN;
        bool trp = false;
        interpret_thin_i64_safe(h, d, cx, &ec, nullptr, 0, &trp);
        ok(trp, "a call depth limit of INT32_MIN traps at the depth check");
        ec.call_depth = 0; ec.max_call_depth = 1000;
        trp = false;
        ok(interpret_thin_i64_safe(h, d, cx, &ec, nullptr, 0, &trp) == 12 && !trp, "control: a limit of 1000 lets the function run");
    }
    std::printf("interp_side_table: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
