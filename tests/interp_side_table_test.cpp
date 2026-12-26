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

#include <cstdio>
#include <cstdint>
#include <memory>
#include <new>
#include <string>

using namespace ember;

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

    // the control: the old table kept over the swap must not work (it was made for VReg numbers up to 3)
    ThinFunction g = make_fn(40, 100, 23);
    g.interp_side.p = stale;
    tr = false;
    const int64_t r = run(g, &tr);
    ok(tr || r != 123, "control: a table kept over a swap gives a wrong run or a trap (it did: " + std::string(tr ? "trap" : "wrong value") + ")");
    std::printf("control: stale table -> %s\n", tr ? "trap" : "wrong value");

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
    std::printf("interp_side_table: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
