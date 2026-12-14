// regalloc_save_slot_test — run_regalloc's callee-saved save slots must sit
// BELOW every frame slot the IR references (F88 defence in depth, x86ir R7).
//
// run_regalloc used to start the save area at frame.next_local_off. A pass
// (or a deserialized / hand-built function) whose next_local_off undercounts
// its slots then got a save slot on top of a live local: the prologue's
// register save and the local's stores overwrite each other. The save area
// now starts below the deepest rbp-relative slot actually referenced, and the
// frame is grown to cover it. Computed-address displacements (StoreAddr, a
// LoadFrame/StoreFrame through a pointer) are not frame slots and must not
// inflate the frame.
//
// Host-independent: run_regalloc is a pure IR -> allocation-map transform.

#include "../src/regalloc.hpp"
#include "../src/thin_ir.hpp"
#include "../src/ast.hpp"

#include <cstdint>
#include <cstdio>
#include <limits>

using namespace ember;

static int g_fail = 0;
static void ck(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static ThinInstr cint(VReg dst, int64_t v, int32_t off) {
    ThinInstr in;
    in.op = ThinOp::ConstInt; in.dst = dst; in.imm.i = v;
    in.meta.type = &type_i64(); in.meta.width = 8; in.meta.frame_off = off;
    return in;
}
static ThinInstr add(VReg dst, VReg a, VReg b, int32_t off) {
    ThinInstr in;
    in.op = ThinOp::Add; in.dst = dst; in.src1 = a; in.src2 = b;
    in.meta.type = &type_i64(); in.meta.width = 8; in.meta.frame_off = off;
    return in;
}
static ThinInstr store(VReg src, int32_t off, VReg addr = 0) {
    ThinInstr in;
    in.op = ThinOp::StoreFrame; in.src1 = src; in.src2 = addr;
    in.meta.type = &type_i64(); in.meta.width = 8; in.meta.frame_off = off;
    return in;
}

// Four simultaneously-live candidates force pool registers beyond rbx, so
// run_regalloc must allocate save slots.
static ThinFunction make_fn(int32_t deep_slot, int32_t next_local_off, int32_t frame_size,
                            bool deep_is_displacement) {
    ThinFunction f;
    f.name = "f";
    f.ret_type = &type_i64();
    f.frame.frame_size = frame_size;
    f.frame.next_local_off = next_local_off;
    ThinBlock b;
    b.id = 0;
    b.instrs.push_back(cint(1, 1, -16));
    b.instrs.push_back(cint(2, 2, -24));
    b.instrs.push_back(cint(3, 3, -32));
    b.instrs.push_back(cint(4, 4, -40));
    b.instrs.push_back(add(5, 1, 2, -48));
    b.instrs.push_back(add(6, 3, 4, -56));
    b.instrs.push_back(add(7, 5, 6, -64));
    if (deep_is_displacement) {
        // [v7 + deep_slot] = v7 : a computed-address store, NOT a frame slot
        b.instrs.push_back(store(7, deep_slot, /*addr=*/7));
    } else {
        b.instrs.push_back(store(7, deep_slot));   // a real (deep) frame slot
    }
    b.term.kind = TermKind::Return;
    b.term.ret = 7;
    f.blocks.push_back(std::move(b));
    return f;
}

int main() {
    // 1. next_local_off undercounts: a live slot at -200 lies below it.
    {
        ThinFunction f = make_fn(-200, /*next_local_off=*/72, /*frame_size=*/96, false);
        run_regalloc(f);
        ck(f.ra.enabled, "[1] regalloc ran");
        bool extra_saved = false, all_below = true;
        for (size_t i = 0; i < f.ra.used_reg_ids.size(); ++i) {
            if (f.ra.save_offsets[i] == f.frame.rbx_save_offset) continue;  // rbx: fixed slot
            extra_saved = true;
            // a save slot [off, off+8) must not overlap [-200, -192)
            if (!(f.ra.save_offsets[i] + 8 <= -200)) all_below = false;
        }
        ck(extra_saved, "[1] a non-rbx callee-saved register needed a save slot");
        ck(all_below, "[1] every save slot is below the deepest referenced frame slot (-200)");
        int32_t lowest = 0;
        for (int32_t o : f.ra.save_offsets) lowest = o < lowest ? o : lowest;
        ck(f.frame.frame_size >= -lowest, "[1] frame_size covers the lowest save slot");
        ck(f.frame.frame_size % 16 == 0, "[1] frame_size stays 16-byte aligned");
    }
    // 2. A computed-address displacement is not a frame slot: the save area
    //    starts at next_local_off as before (no frame inflation).
    {
        ThinFunction f = make_fn(4096, /*next_local_off=*/72, /*frame_size=*/96, true);
        ThinFunction g = make_fn(-8000, /*next_local_off=*/72, /*frame_size=*/96, true);
        run_regalloc(f);
        run_regalloc(g);
        bool f_ok = true, g_ok = true;
        for (size_t i = 0; i < f.ra.save_offsets.size(); ++i)
            if (f.ra.save_offsets[i] != f.frame.rbx_save_offset && f.ra.save_offsets[i] < -(72 + 8 * 6)) f_ok = false;
        for (size_t i = 0; i < g.ra.save_offsets.size(); ++i)
            if (g.ra.save_offsets[i] != g.frame.rbx_save_offset && g.ra.save_offsets[i] < -(72 + 8 * 6)) g_ok = false;
        ck(f.ra.enabled && f_ok, "[2] a positive StoreFrame-through-pointer displacement does not move the save area");
        ck(g.ra.enabled && g_ok, "[2] a negative displacement through a pointer does not move the save area either");
        ck(g.frame.frame_size < 1024, "[2] no frame inflation from a computed-address displacement");
    }
    // 3. A well-formed function (next_local_off already below every slot) is
    //    unchanged: the first non-rbx save slot is -(next_local_off + 8).
    {
        ThinFunction f = make_fn(-72, /*next_local_off=*/72, /*frame_size=*/96, false);
        run_regalloc(f);
        int32_t hi = std::numeric_limits<int32_t>::min();   // the highest (first) non-rbx save slot
        for (size_t i = 0; i < f.ra.save_offsets.size(); ++i)
            if (f.ra.save_offsets[i] != f.frame.rbx_save_offset && f.ra.save_offsets[i] > hi)
                hi = f.ra.save_offsets[i];
        ck(hi == -80, "[3] well-formed frame: first save slot is next_local_off + 8 (unchanged layout)");
    }
    std::printf("%s: %d failure(s)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
