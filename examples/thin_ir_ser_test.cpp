// thin_ir_ser_test.cpp — Stage B c1b: the IR serializer/deserializer unit test.
//
// Pins the ir_blob round-trip: hand-build a small ThinFunction (no
// parser/sema/lowering), serialize it, deserialize it, and assert structural
// equality. Then build a SECOND ThinFunction via the real lowering path
// (lower_function on a parsed+sema'd fib) and assert its round-trip too —
// this proves the serializer works on real lowered IR, not just hand-built
// fixtures. Finally, malformed-blob rejection: bad magic, truncated, invalid
// ThinOp ordinal, out-of-range VReg — each must return false with no partial
// ThinFunction published.
//
// Links the core `ember` lib (thin_ir_ser.cpp / em_type_codec.cpp / thin_ir.cpp
// live there) + ember_frontend (for the lower_function path). Modeled on
// thin_ir_struct_test (the hand-built struct pin) + thin_ir_test (the lowered
// value-equivalence gate).

#include "../src/thin_ir.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_lower.hpp"   // lower_function
#include "../src/thin_emit.hpp"    // emit_x64 (for the lowered round-trip)
#include "../src/codegen.hpp"      // CodeGenCtx, compile_func, finalize
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/jit_memory.hpp"
#include "../src/engine.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

// ─── little-endian writers for hand-built v1 blobs (the v2 writer is in
//     thin_ir_ser.cpp's anonymous namespace; these local copies let the test
//     construct a v1 blob byte-by-byte) ───
static void put_u8(std::vector<uint8_t>& o, uint8_t v) { o.push_back(v); }
static void put_u16(std::vector<uint8_t>& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>(v & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}
static void put_u32(std::vector<uint8_t>& o, uint32_t v) {
    o.push_back(static_cast<uint8_t>(v & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    o.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}
static void put_i32(std::vector<uint8_t>& o, int32_t v) { put_u32(o, static_cast<uint32_t>(v)); }
static void put_u64(std::vector<uint8_t>& o, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        o.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFu));
}
static void put_i64(std::vector<uint8_t>& o, int64_t v) { put_u64(o, static_cast<uint64_t>(v)); }
static void put_f64(std::vector<uint8_t>& o, double v) {
    uint64_t raw;
    std::memcpy(&raw, &v, sizeof(raw));
    put_u64(o, raw);
}

static int failures = 0;
static void check(bool ok, const char* msg) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", msg);
    if (!ok) failures++;
}

// ─── Part 1: hand-built ThinFunction round-trip ───
//
// Build a tiny function by hand:
//   fn add_one(x: i64) -> i64 { return x + 1; }
// Two instrs in one block: ConstInt(1) -> v2; Add(v1, v2) -> v3; Return v3.
// This exercises: ConstInt, Add, Return, one param, no rodata, no natives.

static ThinFunction build_hand_thinfn() {
    ThinFunction thf;
    thf.name = "add_one";
    thf.slot = 3;
    thf.ret_type = nullptr;  // i64 — use a real Type
    // Make ret_type a real i64 Type in owned_types.
    auto i64_ty = std::make_shared<Type>();
    i64_ty->prim = Prim::I64;
    thf.ret_type = i64_ty.get();
    thf.owned_types.push_back(std::move(i64_ty));

    // Frame plan (minimal: just the rbx save slot).
    thf.frame.frame_size = 16;
    thf.frame.rbx_save_offset = -8;
    thf.frame.struct_ret_ptr_offset = 0;
    thf.frame.arg_temps_base = 0;
    thf.frame.next_local_off = 8;
    thf.frame.returns_struct_by_ptr = false;
    // One param: x: i64 at frame off -16, word 0, 1 word.
    auto p_i64 = std::make_shared<Type>();
    p_i64->prim = Prim::I64;
    ThinFramePlan::ParamSpill p;
    p.name = "x";
    p.ty = p_i64.get();
    p.off = -16;
    p.word0 = 0;
    p.nwords = 1;
    thf.frame.params.push_back(std::move(p));
    thf.owned_types.push_back(std::move(p_i64));

    // Block 0: entry
    ThinBlock blk0;
    blk0.id = 0;
    // v1 = x (param, frame off -16); v2 = ConstInt(1); v3 = Add(v1, v2)
    ThinInstr c1;
    c1.op = ThinOp::ConstInt;
    c1.dst = 2;
    c1.imm.i = 1;
    c1.meta.width = 8;
    blk0.instrs.push_back(c1);

    ThinInstr add;
    add.op = ThinOp::Add;
    add.dst = 3;
    add.src1 = 1;  // param x
    add.src2 = 2;  // const 1
    add.meta.width = 8;
    blk0.instrs.push_back(add);

    // StoreAddr is the append-only final ThinOp. Keep it in the hand-built
    // round-trip so the deserializer's ordinal ceiling cannot accidentally
    // remain stuck at the older CallTargetGuard value.
    ThinInstr store_addr;
    store_addr.op = ThinOp::StoreAddr;
    store_addr.src1 = 2;
    store_addr.src2 = 1;
    store_addr.meta.width = 8;
    blk0.instrs.push_back(store_addr);

    blk0.term.kind = TermKind::Return;
    blk0.term.ret = 3;
    thf.blocks.push_back(std::move(blk0));

    thf.non_serializable = false;
    return thf;
}

// Structural equality of two ThinFunctions (the fields the serializer
// round-trips). Compares op, dst/src1/src2, imm, key meta fields, term, and
// block count. Does NOT compare owned_types (they're reconstruction storage)
// or abs_fixups (empty at serialize time) or native_fn (rebound by name).
static bool thinfn_equal(const ThinFunction& a, const ThinFunction& b) {
    if (a.slot != b.slot) return false;
    if (a.name != b.name) return false;
    if (a.blocks.size() != b.blocks.size()) return false;
    for (size_t bi = 0; bi < a.blocks.size(); ++bi) {
        const auto& ba = a.blocks[bi];
        const auto& bb = b.blocks[bi];
        if (ba.id != bb.id) return false;
        if (ba.instrs.size() != bb.instrs.size()) return false;
        for (size_t ii = 0; ii < ba.instrs.size(); ++ii) {
            const auto& ia = ba.instrs[ii];
            const auto& ib = bb.instrs[ii];
            if (ia.op != ib.op) return false;
            if (ia.dst != ib.dst || ia.src1 != ib.src1 || ia.src2 != ib.src2) return false;
            if (ia.imm.i != ib.imm.i) return false;
            if (ia.meta.width != ib.meta.width) return false;
            if (ia.meta.frame_off != ib.meta.frame_off) return false;
            if (ia.meta.data_temp_off != ib.meta.data_temp_off) return false;
            if (ia.meta.len != ib.meta.len) return false;
            if (ia.meta.addend != ib.meta.addend) return false;
            if (ia.meta.native_name != ib.meta.native_name) return false;
            if (ia.args.size() != ib.args.size()) return false;
            for (size_t k = 0; k < ia.args.size(); ++k)
                if (ia.args[k] != ib.args[k]) return false;
        }
        if (ba.term.kind != bb.term.kind) return false;
        if (ba.term.cond != bb.term.cond) return false;
        if (ba.term.target != bb.term.target) return false;
        if (ba.term.false_target != bb.term.false_target) return false;
        if (ba.term.ret != bb.term.ret) return false;
    }
    if (a.frame.frame_size != b.frame.frame_size) return false;
    if (a.frame.params.size() != b.frame.params.size()) return false;
    for (size_t i = 0; i < a.frame.params.size(); ++i) {
        if (a.frame.params[i].name != b.frame.params[i].name) return false;
        if (a.frame.params[i].off != b.frame.params[i].off) return false;
        if (a.frame.params[i].nwords != b.frame.params[i].nwords) return false;
    }
    // Precise GC frame-plan fields (v3): the GC-pointer slot offsets + the
    // 24-byte GcFrameRecord region offsets must round-trip so a deserialized
    // blob's emit links a valid frame record + the collector walks the right
    // slots. Without this, a v3 blob whose GC fields were silently zeroed would
    // pass the structural compare (the fields were never checked) -> a latent
    // metadata-invalidion-after-serialization gap.
    if (a.frame.gc_ptr_frame_offs != b.frame.gc_ptr_frame_offs) return false;
    if (a.frame.gc_rec_off != b.frame.gc_rec_off) return false;
    if (a.frame.gc_rec_base_off != b.frame.gc_rec_base_off) return false;
    if (a.frame.gc_rec_map_off != b.frame.gc_rec_map_off) return false;
    if (a.rodata != b.rodata) return false;
    return true;
}

// ─── Part 2: real lowered ThinFunction round-trip ───
//
// Parse + sema + lower_function a real fib, serialize the ThinFunction,
// deserialize it, validate it, re-emit via emit_x64, and assert the re-emitted
// code executes correctly (fib(10) == 55). This proves the serializer works
// on real lowered IR AND that the deserialized IR is re-emittable.

static bool lowered_roundtrip() {
    const std::string src =
        "fn fib(n: i64) -> i64 { if (n <= 1) { return n; } return fib(n - 1) + fib(n - 2); }\n";
    auto lr = tokenize(src, "<ser_test>");
    if (!lr.ok) { std::printf("  lex fail\n"); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("  parse fail\n"); return false; }
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
    std::unordered_map<std::string, NativeSig> natives;
    auto layouts = build_struct_layouts(pr.program);
    auto sr = sema(pr.program, natives, slots, 0, nullptr, &layouts);
    if (!sr.ok) { std::printf("  sema fail\n"); return false; }

    // Lower to ThinFunction (the IR path).
    CodeGenCtx ctx;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.enable_ir_backend = true;
    ThinFunction thf = lower_function(pr.program.funcs[0], ctx);
    if (thf.blocks.empty()) { std::printf("  lower gave empty blocks\n"); return false; }

    // Serialize.
    std::vector<uint8_t> blob;
    std::string serr;
    if (!serialize_thin_function(thf, blob, &serr)) {
        std::printf("  serialize fail: %s\n", serr.c_str());
        return false;
    }
    if (blob.empty()) { std::printf("  empty blob\n"); return false; }

    // Deserialize.
    ThinFunction thf2;
    const uint8_t* cur = blob.data();
    const uint8_t* end = blob.data() + blob.size();
    std::string derr;
    if (!deserialize_thin_function(cur, end, thf.name, thf.slot, thf2, &derr)) {
        std::printf("  deserialize fail: %s\n", derr.c_str());
        return false;
    }
    // Cursor should have consumed exactly the blob.
    if (cur != end) { std::printf("  deserialize did not consume full blob\n"); return false; }

    // Validate.
    std::string verr;
    if (!validate_thin_function(thf2, &verr)) {
        std::printf("  validate fail: %s\n", verr.c_str());
        return false;
    }

    // Structural equality (the IR round-trips).
    if (!thinfn_equal(thf, thf2)) {
        std::printf("  structural equality fail\n");
        return false;
    }

    // Re-emit the deserialized IR and execute it. ARM64 uses emit_arm64
    // (plan_MACOS_ARM64.md Phase 7); x86 uses emit_x64.
    DispatchTable table(1);
    ctx.dispatch_base = int64_t(table.base());
    ctx.globals_base = 0;
#if defined(__aarch64__) || defined(_M_ARM64)
    CompiledFn cf = emit_arm64(thf2, ctx);
#else
    CompiledFn cf = emit_x64(thf2, ctx);
#endif
    if (cf.bytes.empty()) { std::printf("  re-emit gave empty bytes\n"); return false; }
    if (!finalize(cf)) { std::printf("  finalize fail\n"); return false; }
    table.set(0, cf.entry);
    // fib(n:i64) takes n in rcx (the first Win64 arg reg). call_i64_i64_i64
    // passes (a,b) in (rcx,rdx); rdx is unused by fib, so the second arg is a
    // dummy. There is no 1-arg call helper in engine.hpp.
    int64_t result = call_i64_i64_i64(table.get(0), 10, 0);
    free_executable(cf.exec);
    if (result != 55) { std::printf("  fib(10) = %lld (expected 55)\n", (long long)result); return false; }

    return true;
}

// ─── Part 3: malformed-blob rejection ───

static bool malformed_rejection() {
    // Build a valid blob first, then corrupt it in several ways.
    auto thf = build_hand_thinfn();
    std::vector<uint8_t> blob;
    std::string err;
    if (!serialize_thin_function(thf, blob, &err)) return false;

    ThinFunction out;
    std::string derr;

    // (a) bad magic: flip the first byte.
    {
        auto bad = blob;
        bad[0] ^= 0xFF;
        const uint8_t* cur = bad.data();
        const uint8_t* end = bad.data() + bad.size();
        if (deserialize_thin_function(cur, end, "x", 0, out, &derr)) return false;
        if (derr.find("magic") == std::string::npos) return false;
    }
    // (b) truncated: cut the blob in half.
    {
        auto bad = blob;
        bad.resize(bad.size() / 2);
        const uint8_t* cur = bad.data();
        const uint8_t* end = bad.data() + bad.size();
        if (deserialize_thin_function(cur, end, "x", 0, out, &derr)) return false;
        // Should report a truncation error.
    }
    // (c) invalid ThinOp: corrupt the first instr's op to a value > CallTargetGuard.
    {
        // The op is at a known offset after the header + frame plan. Rather
        // than compute it, scan for the pattern: we know op=ConstInt(1)=0,
        // dst=2, src1=0, src2=0. Find the first u16==0 that's followed by
        // u32(2), u32(0), u32(0) and bump it to 0xFFFF.
        auto bad = blob;
        bool found = false;
        for (size_t i = 0; i + 18 <= bad.size(); ++i) {
            if (bad[i] == 0 && bad[i+1] == 0 &&
                bad[i+2] == 2 && bad[i+3] == 0 && bad[i+4] == 0 && bad[i+5] == 0 &&
                bad[i+6] == 0 && bad[i+7] == 0 && bad[i+8] == 0 && bad[i+9] == 0 &&
                bad[i+10] == 0 && bad[i+11] == 0 && bad[i+12] == 0 && bad[i+13] == 0) {
                // Set op to 0xFFFF (way past CallTargetGuard).
                bad[i] = 0xFF; bad[i+1] = 0xFF;
                found = true;
                break;
            }
        }
        if (!found) return false;  // test setup bug
        const uint8_t* cur = bad.data();
        const uint8_t* end = bad.data() + bad.size();
        if (deserialize_thin_function(cur, end, "x", 0, out, &derr)) return false;
        if (derr.find("ThinOp") == std::string::npos) return false;
    }
    // (d) out-of-range VReg: bump the Add's dst to a huge value, then validate.
    {
        auto thf_bad = build_hand_thinfn();
        // The Add instr (block 0, instr 1) has dst=3. Bump to 999999 so
        // validate_thin_function catches it (max_vreg will be 1000000, but
        // src1=1 which is < max_vreg, so this passes...). Instead, bump src1
        // to a value > max_vreg. max_vreg = max(2,3,999999)+1 = 1000000.
        // src1=1 < 1000000, so it passes. We need a VReg that's NOT in the
        // max computation. Use a different approach: add a block with a
        // bogus target.
        thf_bad.blocks[0].term.kind = TermKind::Jmp;
        thf_bad.blocks[0].term.target = 99;  // only 1 block
        thf_bad.blocks[0].term.ret = 0;
        std::string verr;
        if (validate_thin_function(thf_bad, &verr)) return false;
        if (verr.find("target") == std::string::npos) return false;
    }
    // (e) no terminator: clear block 0's term kind.
    {
        auto thf_bad = build_hand_thinfn();
        thf_bad.blocks[0].term.kind = TermKind::None;
        std::string verr;
        if (validate_thin_function(thf_bad, &verr)) return false;
        if (verr.find("terminator") == std::string::npos) return false;
    }
    // (f) empty blob (zero bytes).
    {
        std::vector<uint8_t> empty;
        const uint8_t* cur = empty.data();
        const uint8_t* end = empty.data();
        if (deserialize_thin_function(cur, end, "x", 0, out, &derr)) return false;
    }
    // (g) trap_reason beyond TRAP_REASON_LAST is rejected (term and instruction
    // meta); the last valid ordinal still loads.
    {
        auto roundtrip = [&](ThinFunction f, std::string* why) {
            std::vector<uint8_t> b2; std::string e2;
            if (!serialize_thin_function(f, b2, &e2)) { *why = "serialize: " + e2; return false; }
            const uint8_t* cur = b2.data();
            const uint8_t* end = b2.data() + b2.size();
            ThinFunction o2;
            return deserialize_thin_function(cur, end, "x", 0, o2, why);
        };
        std::string why;
        auto term_trap = build_hand_thinfn();
        term_trap.blocks[0].term.kind = TermKind::Trap;
        term_trap.blocks[0].term.trap_reason = uint8_t(TRAP_REASON_LAST + 1);
        if (roundtrip(term_trap, &why)) return false;
        if (why.find("invalid trap_reason ordinal") == std::string::npos) return false;
        auto meta_trap = build_hand_thinfn();
        meta_trap.blocks[0].instrs[0].meta.trap_reason = uint8_t(TRAP_REASON_LAST + 1);
        why.clear();
        if (roundtrip(meta_trap, &why)) return false;
        if (why.find("invalid trap_reason ordinal") == std::string::npos) return false;
        auto ok_trap = build_hand_thinfn();
        ok_trap.blocks[0].term.kind = TermKind::Trap;
        ok_trap.blocks[0].term.trap_reason = TRAP_REASON_LAST;
        why.clear();
        if (!roundtrip(ok_trap, &why)) { std::printf("    (TRAP_REASON_LAST rejected: %s)\n", why.c_str()); return false; }
    }
    return true;
}

// ─── Part 4: validation edge cases (the audit-found checks) ───
//
// Each case builds a hand-constructed ThinFunction that is structurally
// deserializable (it never goes through the blob) but fails a specific
// validate_thin_function check. This pins each audit fix.

// RC51 / RX2(b) (round 3): no frame access may overlap the callee-saved
// rbx/x20 save slot [rbx_save_offset, +8). build_hand_thinfn keeps the slot
// at the lowering's -8 (the TOP frame word) with its param at -16. The
// boundary controls below probe that same top word (a span ending exactly at
// rbp+0), so they move the save slot below the param first: the frame grows
// to (at least) 32 bytes and the slot sits at [-24, -16). The control still
// tests the top-of-frame boundary; it no longer shares a word with the slot.
static void move_save_slot_low(ThinFunction& f) {
    if (f.frame.frame_size < 32) f.frame.frame_size = 32;
    f.frame.rbx_save_offset = -24;
}

static bool validation_edge_cases() {
    auto base = build_hand_thinfn();  // a valid 1-block fn: ConstInt(1), Add, Return

    // C1: block.id out of range (>= num_blocks). emit_x64 uses blk.id as a
    // vector index — an OOB id is a heap OOB.
    {
        auto bad = base;
        bad.blocks[0].id = 5;  // only 1 block (id must be 0)
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        // blocks[0].id != 0 is caught by the entry-block check first.
        if (verr.find("id") == std::string::npos) return false;
    }
    // C1 variant: 2 blocks, second block has id=99 (>= 2).
    {
        auto bad = base;
        bad.blocks[0].term.kind = TermKind::Jmp;
        bad.blocks[0].term.target = 1;
        ThinBlock blk1;
        blk1.id = 99;  // should be 1
        blk1.term.kind = TermKind::Return;
        blk1.term.ret = 3;
        bad.blocks.push_back(blk1);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("id out of range") == std::string::npos) return false;
    }
    // C2: CallNative with empty native_name.
    {
        auto bad = base;
        ThinInstr call;
        call.op = ThinOp::CallNative;
        call.dst = 4;
        call.meta.native_name = "";  // empty — must be rejected
        call.ret_type = nullptr;
        bad.blocks[0].instrs.push_back(call);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("empty native_name") == std::string::npos) return false;
    }
    // P2: StringDecrypt with rodata OOB (addend + len > rodata.size()).
    {
        auto bad = base;
        bad.rodata.resize(4);  // 4 bytes of rodata
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.meta.addend = 2;
        sd.meta.len = 10;  // 2 + 10 = 12 > 4
        bad.blocks[0].instrs.push_back(sd);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("rodata") == std::string::npos) return false;
    }
    // P3: CallScript slot >= dispatch_size.
    {
        auto bad = base;
        ThinInstr cs;
        cs.op = ThinOp::CallScript;
        cs.dst = 4;
        cs.meta.slot = 99;  // dispatch_size will be 1
        bad.blocks[0].instrs.push_back(cs);
        std::string verr;
        if (validate_thin_function(bad, &verr, 1, 0)) return false;  // dispatch_size=1
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // P3: CallCrossModule mod_id >= registry_size.
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 99;  // registry_size will be 1
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        if (validate_thin_function(bad, &verr, 0, 1)) return false;  // registry_size=1
        if (verr.find("mod_id out of range") == std::string::npos) return false;
    }
    // X1 redesign (SANDBOX_REVALIDATION_2026-07-12_ROUND2 / EM_FORMAT_RED_TEAM
    // 2026-07-11): CallCrossModule::slot indexes the TARGET module's dispatch
    // table directly, so the real bound is that target's dispatch size — NOT
    // the prior arbitrary 10000 ceiling. The per-module dispatch-slot counts
    // arrive via cross_module_slot_counts (length registry_size).
    // Control: valid mod_id=0, valid slot=0, target publishes 1 dispatch slot
    // -> ACCEPTED (the prior 10000 ceiling also accepted this; the fix must
    // not over-reject a legitimate cross-module direct dispatch).
    {
        auto good = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;   // valid: registry_size will be 1
        cm.meta.slot = 0;     // valid: target_slot_count will be 1
        good.blocks[0].instrs.push_back(cm);
        std::string verr;
        int64_t counts[1] = {1};  // module 0 publishes a 1-slot dispatch table
        if (!validate_thin_function(good, &verr, 0, 1, counts)) return false;
    }
    // X1: valid mod_id=0, slot=1 (>= target's 1-slot dispatch size) -> REJECTED.
    // This is the hole: the prior 10000 ceiling ACCEPTED slot=1 against a
    // one-slot target, emit_cross_module_call read dispatch[1] OOB -> wild call.
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;
        cm.meta.slot = 1;    // >= target_slot_count (1)
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        int64_t counts[1] = {1};
        if (validate_thin_function(bad, &verr, 0, 1, counts)) return false;
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // X1: a large slot (9999) that the prior 10000 ceiling would have ACCEPTED
    // against a one-slot target -> REJECTED with the per-module count.
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;
        cm.meta.slot = 9999;  // < old 10000 ceiling, >= target's 1-slot size
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        int64_t counts[1] = {1};
        if (validate_thin_function(bad, &verr, 0, 1, counts)) return false;
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // X1: a target that published a 0 dispatch size (opted out of being a
    // cross-module dispatch target) rejects every non-negative slot.
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;
        cm.meta.slot = 0;    // non-negative, but target has 0 slots
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        int64_t counts[1] = {0};
        if (validate_thin_function(bad, &verr, 0, 1, counts)) return false;
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // X1: negative slot is never a valid dispatch index.
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;
        cm.meta.slot = -1;
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        int64_t counts[1] = {1};
        if (validate_thin_function(bad, &verr, 0, 1, counts)) return false;
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // X1 fail-closed: a valid mod_id + non-negative slot but NO per-module
    // counts (cross_module_slot_counts == nullptr) -> REJECTED. The slot cannot
    // be range-checked against the real target, so the validator fails closed
    // rather than trusting the old arbitrary 10000 ceiling (the ceiling was
    // the bug — it accepted slots 1..9999 against a one-slot target).
    {
        auto bad = base;
        ThinInstr cm;
        cm.op = ThinOp::CallCrossModule;
        cm.dst = 4;
        cm.meta.mod_id = 0;
        cm.meta.slot = 0;    // non-negative — would be valid IF the target had >=1 slot
        bad.blocks[0].instrs.push_back(cm);
        std::string verr;
        if (validate_thin_function(bad, &verr, 0, 1)) return false;  // no counts
        if (verr.find("slot out of range") == std::string::npos) return false;
    }
    // P4: Cmp predicate out of range (> 5).
    {
        auto bad = base;
        ThinInstr cmp;
        cmp.op = ThinOp::Cmp;
        cmp.dst = 4;
        cmp.src1 = 1;
        cmp.src2 = 2;
        cmp.meta.cmp = 99;  // must be 0..5
        bad.blocks[0].instrs.push_back(cmp);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("predicate") == std::string::npos) return false;
    }
    // P7: frame_size out of range (> 1MB).
    {
        auto bad = base;
        bad.frame.frame_size = (1 << 21);  // 2MB > 1MB limit
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_size") == std::string::npos) return false;
    }
    // P7: rbx_save_offset out of range (>= 0, should be negative).
    {
        auto bad = base;
        bad.frame.rbx_save_offset = 8;  // positive — should be negative
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("rbx_save_offset") == std::string::npos) return false;
    }
    // P1: VReg exceeds the declared max_vreg. Set declared_max_vreg to a small
    // value (e.g. 4) and add an instr with a VReg reference (dst=10) that
    // exceeds it. The recomputed max_vreg would be 11 (tautological), but the
    // declared bound (4) catches it.
    {
        auto bad = base;
        bad.declared_max_vreg = 4;  // only VRegs 1..3 are valid
        ThinInstr extra;
        extra.op = ThinOp::ConstInt;
        extra.dst = 10;  // 10 >= 4 — exceeds declared bound
        extra.imm.i = 0;
        extra.meta.width = 8;
        bad.blocks[0].instrs.push_back(extra);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("VReg out of range") == std::string::npos) return false;
    }
    // Item 11: negative len for ConstStringRef.
    {
        auto bad = base;
        bad.rodata.resize(16);
        ThinInstr sr;
        sr.op = ThinOp::ConstStringRef;
        sr.meta.addend = 0;
        sr.meta.len = -1;  // negative — must be rejected
        bad.blocks[0].instrs.push_back(sr);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("negative len") == std::string::npos) return false;
    }
    // Item 12h: negative len for BoundsCheck.
    {
        auto bad = base;
        ThinInstr bc;
        bc.op = ThinOp::BoundsCheck;
        bc.meta.len = -1;  // negative — disables the bounds check
        bad.blocks[0].instrs.push_back(bc);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("negative len") == std::string::npos) return false;
    }
    // Item 12a: frame_off out of frame bounds (positive — above rbp).
    {
        auto bad = base;
        ThinInstr lf;
        lf.op = ThinOp::LoadFrame;
        lf.dst = 4;
        lf.meta.frame_off = 100;  // positive — above rbp (return address area)
        lf.meta.width = 8;
        bad.blocks[0].instrs.push_back(lf);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // Item 12a: frame_off out of frame bounds (too negative — below frame).
    {
        auto bad = base;
        bad.frame.frame_size = 16;
        ThinInstr sf;
        sf.op = ThinOp::StoreFrame;
        sf.src1 = 1;
        sf.meta.frame_off = -100000;  // way below the 16-byte frame
        sf.meta.width = 8;
        bad.blocks[0].instrs.push_back(sf);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // Finding A (EM_FORMAT_RED_TEAM 2026-07-11): frame_size == 0 must NOT
    // bypass the frame_off bounds check. The prior validator gated the
    // frame_off check on `frame_size > 0`, so frame_size == 0 skipped it
    // entirely — a producing op with frame_off = +8 overwrote the return
    // address (the prologue always does `push rbp; mov rbp, rsp` regardless
    // of frame_size, so [rbp+8] = return addr). The fix: ALWAYS check
    // frame_off regardless of frame_size. When frame_size == 0, any non-zero
    // frame_off is rejected.
    //
    // Case A1: frame_size=0, frame_off=+8 (the return-address overwrite
    // primitive from the audit's PoC). MUST be rejected.
    {
        auto bad = base;
        bad.frame.frame_size = 0;  // zero frame — the bypass condition
        bad.frame.params.clear();  // isolate the instr frame_off check
        ThinInstr ci;
        ci.op = ThinOp::ConstInt;
        ci.dst = 4;
        ci.imm.i = 0x4141414142424242LL;  // the attacker's return addr
        ci.meta.frame_off = 8;  // +8 = return address slot ([rbp+8])
        ci.meta.width = 8;
        bad.blocks[0].instrs.push_back(ci);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // Case A2: frame_size=0, frame_off=-8 (negative, but frame_size is 0 so
    // there's no frame to write to — below rsp, unallocated stack). MUST be
    // rejected. This pins that the fix rejects ANY non-zero frame_off when
    // frame_size == 0, not just positive ones.
    {
        auto bad = base;
        bad.frame.frame_size = 0;
        bad.frame.params.clear();  // isolate the instr frame_off check
        ThinInstr sf;
        sf.op = ThinOp::StoreFrame;
        sf.src1 = 1;
        sf.meta.frame_off = -8;  // negative, but frame_size=0 so still invalid
        sf.meta.width = 8;
        bad.blocks[0].instrs.push_back(sf);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // Case A3 (contrast / negative control): frame_size=0 with NO non-zero
    // frame_off instrs must still validate clean (a leaf function with no
    // frame slots is legitimate — frame_size=0 alone is not malformed, only
    // frame_size=0 + a non-zero frame_off is). rbx_save=-8 is the one frame-
    // plan write a frameless leaf carries. A param spill, however, needs a
    // frame: params/struct-ret offsets must lie inside [-frame_size, 0)
    // (see frame_plan_zero_frame_and_gc), so this leaf has no params.
    {
        auto good = base;
        good.frame.frame_size = 0;
        good.frame.params.clear();
        // base has ConstInt(1) + Add, neither uses frame_off (both are 0).
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // ── Finding C (EM_FORMAT_RED_TEAM 2026-07-11): frame-plan offsets bypass
    // the Finding A fix. The Finding A fix range-checked instr.meta.frame_off
    // but NOT the frame-plan offsets (rbx_save_offset, struct_ret_ptr_offset,
    // params[].off) that emit_x64's prologue/param-spill also write to [rbp+off].
    // A hand-crafted v5 IR can overwrite the return address via any of them.
    // These cases pin the full-span validation added to validate_thin_function.

    // Finding C-1: params[0].off = +8 (the audit's PoC). emit_param_spills
    // writes rcx (the caller-controlled first argument) to [rbp+8] = the
    // return address. MUST be rejected.
    {
        auto bad = base;
        bad.frame.params[0].off = 8;  // +8 = the return-address slot
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
        if (verr.find("out of range") == std::string::npos) return false;
    }
    // Finding C-2: struct_ret_ptr_offset = +8 with returns_struct_by_ptr.
    // emit_param_spills writes the hidden return pointer (rcx) to [rbp+8] =
    // the return address. MUST be rejected.
    {
        auto bad = base;
        bad.frame.returns_struct_by_ptr = true;
        bad.frame.struct_ret_ptr_offset = 8;  // +8 = the return-address slot
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("struct_ret_ptr_offset") == std::string::npos) return false;
    }
    // Finding C — full-span: a 2-word slice param at off=-8. A base-offset-
    // only check (off < 0 && off >= -frame_size) would ACCEPT off=-8 (it is
    // negative and within the frame), but the 16-byte spill spans [-8, +8)
    // and overwrites [rbp+0] (saved rbp) and [rbp+8] (return address). The
    // full-span check (off + span <= 0) MUST reject it. This is the case that
    // distinguishes full-span validation from a base-offset-only check.
    {
        auto bad = base;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;  // slice<u8>
        bad.frame.params[0].ty = slice_ty.get();
        bad.frame.params[0].nwords = 2;  // 2-word slice spill = 16 bytes
        bad.frame.params[0].off = -8;    // span [-8, +8) reaches the return addr
        bad.frame.frame_size = 16;       // -8 is within the frame, but the span is not
        bad.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
    }
    // Finding C — full-span: rbx_save_offset = -4. A sign-only check would
    // accept -4 (it is negative), but the 8-byte prologue spill spans
    // [-4, +4) and overwrites [rbp+0] (saved rbp). The full-span check MUST
    // reject it.
    {
        auto bad = base;
        bad.frame.rbx_save_offset = -4;  // span [-4, +4) reaches saved rbp
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("rbx_save_offset") == std::string::npos) return false;
    }
    // Finding C — overflow-safe / inflated nwords: a scalar param with
    // nwords=1000 and off=-8. The serialized nwords is attacker-controlled;
    // an int32 span computation (nwords*8) would be fine here (8000) but the
    // point of the int64 arithmetic is that a near-INT32_MAX nwords must not
    // wrap. The conservative span = max(8, 8000) = 8000 makes end = -8+8000
    // = 7992 > 0 -> rejected. Pins that an inflated nwords cannot sneak a
    // short-negative off past the span bound.
    {
        auto bad = base;
        bad.frame.params[0].nwords = 1000;  // inflated far past the scalar 1 word
        bad.frame.params[0].off = -8;       // base offset looks innocuous
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
    }
    // Finding C — below-frame write: a param at off=-1000000 with frame_size=16.
    // The span [off, off+8) stays below rbp (end = -999992 <= 0) so it is NOT a
    // return-address overwrite, but the low end is far below the allocated
    // frame -> a below-rsp write into unallocated stack (DoS). The low-end
    // bound (off >= -frame_size) MUST reject it (also when frame_size == 0 —
    // see frame_plan_zero_frame_and_gc).
    {
        auto bad = base;
        bad.frame.frame_size = 16;
        bad.frame.params[0].off = -1000000;  // far below the 16-byte frame
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
    }
    // Finding C — negative control: a LEGITIMATE 2-word slice param at off=-16
    // (span [-16, 0), within a 32-byte frame) MUST validate clean. This proves
    // the full-span check does not over-reject well-formed multi-word params.
    {
        auto good = base;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;
        good.frame.params[0].ty = slice_ty.get();
        good.frame.params[0].nwords = 2;
        good.frame.params[0].off = -16;  // span [-16, 0) — fits the frame
        good.frame.frame_size = 32;      // 32-byte frame holds the 16-byte slice + rbx save
        move_save_slot_low(good);        // ... with the rbx save at [-24,-16), not under the slice
        good.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // Positive: the base function validates clean (sanity check).
    {
        std::string verr;
        if (!validate_thin_function(base, &verr)) return false;
    }
    return true;
}

// ─── Part 5: instr-level frame_off full-span + arg_frame_offs + data_temp_off ───
//
// Finding C closed the frame-plan offsets (rbx_save / struct_ret_ptr /
// params[].off) but the per-INSTRUCTION rbp-relative accesses were only
// base-offset-checked (Finding A: frame_off in [-frame_size, 0)). The actual
// emit write/read SPAN was not validated: a producing op with frame_off = -1
// writes 8 bytes to [rbp-1, rbp+7) and overwrites saved rbp / the return
// address even though the base offset -1 is in range. Likewise:
//   - ThinInstr::arg_frame_offs (struct-by-value call args + struct-return
//     hidden dest) were not validated at all — a malformed afo can read/write
//     outside the frame (info-leak / DoS / return-address overwrite for the
//     hidden dest).
//   - ThinMeta::data_temp_off (StringDecrypt's decrypted-data buffer) was not
//     validated — a short-negative data_temp_off whose len-byte span reaches
//     [rbp+0] overwrites saved rbp.
//   - Computed-address ops (StoreAddr [src2+frame_off], StoreFrame with
//     src2!=0, LoadFrame's computed field_off) use frame_off/field_off as a
//     displacement from a RUNTIME pointer, not as an rbp-relative frame
//     access — they must NOT be rejected by the rbp frame-bounds check.
//
// These cases pin the full-span / arg / data_temp / computed-address
// validation added to validate_thin_function. Each malformed case MUST be
// rejected; each legitimate boundary control MUST validate clean (no
// over-rejection). Spans are derived from the exact emit behavior in
// src/thin_emit.cpp (slice=16, F32=4, F64=8, int=8, narrow=width, copy/
// string=len, StringDecrypt data=len + result=16).
static bool frame_span_arg_validation() {
    auto base = build_hand_thinfn();  // valid 1-block fn, frame_size=16, param@-16

    // ── Full-span: instr.frame_off whose multi-byte span crosses rbp ──

    // FS-1: ConstInt with frame_off=-1, width=8, frame_size=16. The 8-byte
    // store (store_rax_to_rbp -> mov [rbp-1], rax) spans [-1, +7) and
    // overwrites [rbp+0] (saved rbp) and part of [rbp+8] (return addr). The
    // base offset -1 is in [-16, 0), so a base-offset-only check ACCEPTS it;
    // the full-span check (off + span <= 0) MUST reject it.
    {
        auto bad = base;
        ThinInstr ci;
        ci.op = ThinOp::ConstInt;
        ci.dst = 4;
        ci.imm.i = 0x4141414142424242LL;
        ci.meta.frame_off = -1;   // base offset in range, but span reaches rbp
        ci.meta.width = 8;
        bad.blocks[0].instrs.push_back(ci);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-2: StoreFrame (slice) with frame_off=-8, frame_size=16. The 16-byte
    // slice store (ptr to [rbp-8], len to [rbp+0]) spans [-8, +8) and
    // overwrites saved rbp AND the return address. A base-offset-only check
    // accepts -8; the full-span check MUST reject it. This is the slice-sized
    // 16-byte access that distinguishes full-span from base-offset validation.
    {
        auto bad = base;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;
        ThinInstr sf;
        sf.op = ThinOp::StoreFrame;
        sf.src1 = 1;
        sf.meta.frame_off = -8;   // base offset in range, 16-byte span reaches rbp
        sf.meta.type = slice_ty.get();
        sf.meta.width = 8;
        bad.blocks[0].instrs.push_back(sf);
        bad.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-3: ConstFloat (F32) with frame_off=-1, is_f32=1, frame_size=16. The
    // 4-byte movss store spans [-1, +3) and overwrites [rbp+0..2] (saved rbp
    // low bytes). Pins the float-width span (4 for F32).
    {
        auto bad = base;
        auto f32_ty = std::make_shared<Type>();
        f32_ty->prim = Prim::F32;
        ThinInstr cf;
        cf.op = ThinOp::ConstFloat;
        cf.dst = 4;
        cf.imm.f = 1.5;
        cf.meta.frame_off = -1;
        cf.meta.is_f32 = 1;
        cf.meta.type = f32_ty.get();
        bad.blocks[0].instrs.push_back(cf);
        bad.owned_types.push_back(std::move(f32_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-4: CopyBytes with frame_off=-1 (dst), len=8, frame_size=16. The
    // 8-byte copy writes [rbp-1, rbp+7). Pins the copy-length span.
    {
        auto bad = base;
        ThinInstr cb;
        cb.op = ThinOp::CopyBytes;
        cb.meta.frame_off = -1;   // dst, rbp-relative (dst==0, base_kind != Globals)
        cb.meta.field_off = -16; // src, rbp-relative, in range
        cb.meta.len = 8;
        bad.blocks[0].instrs.push_back(cb);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-5: CopyBytes with field_off=-1 (src), len=8, frame_size=16. The
    // 8-byte copy READS [rbp-1, rbp+7) — an info-leak of saved rbp / return
    // addr into the dest. Pins that the SOURCE field_off span is validated
    // too (not just the dest frame_off).
    {
        auto bad = base;
        ThinInstr cb;
        cb.op = ThinOp::CopyBytes;
        cb.meta.frame_off = -16;  // dst, rbp-relative, in range
        cb.meta.field_off = -1;   // src, rbp-relative, 8-byte read reaches rbp
        cb.meta.len = 8;
        bad.blocks[0].instrs.push_back(cb);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-6: StringDecrypt data_temp_off=-1, len=8, frame_size=16. The XOR
    // loop writes 8 bytes to [rbp-1, rbp+7) (the decrypted-data buffer).
    // Pins the StringDecrypt data slot span (len bytes).
    {
        auto bad = base;
        bad.rodata.resize(16);
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.dst = 4;
        sd.meta.data_temp_off = -1;  // data buffer, 8-byte write reaches rbp
        sd.meta.frame_off = 0;        // no slice result spill (keep it isolated)
        sd.meta.addend = 0;
        sd.meta.len = 8;
        sd.imm.i = 0x41;
        bad.blocks[0].instrs.push_back(sd);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }
    // FS-7: StringDecrypt slice result frame_off=-1 (16-byte slice slot),
    // len=4, frame_size=16. The slice result store (ptr to [rbp-1], len to
    // [rbp+7]) spans [-1, +15) and overwrites saved rbp + return addr. Pins
    // the StringDecrypt result slot span (16 bytes), distinct from the data
    // buffer span (len).
    {
        auto bad = base;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;
        bad.rodata.resize(16);
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.dst = 4;
        sd.meta.data_temp_off = -16;  // data buffer, in range (len=4 -> [-16,-12))
        sd.meta.frame_off = -1;       // slice result slot, 16-byte span reaches rbp
        sd.meta.addend = 0;
        sd.meta.len = 4;
        sd.imm.i = 0x41;
        sd.meta.type = slice_ty.get();
        bad.blocks[0].instrs.push_back(sd);
        bad.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("frame_off") == std::string::npos) return false;
    }

    // ── Full-span negative controls (legitimate offsets MUST validate) ──

    // NC-1: ConstInt with frame_off=-8, width=8, frame_size=16. The 8-byte
    // store spans [-8, 0) — entirely within the frame and strictly below rbp.
    // MUST validate clean (proves the full-span check does not over-reject a
    // well-formed 8-byte spill at the frame edge).
    {
        auto good = base;
        ThinInstr ci;
        ci.op = ThinOp::ConstInt;
        ci.dst = 4;
        ci.imm.i = 42;
        ci.meta.frame_off = -8;   // span [-8, 0) — fits the 16-byte frame
        ci.meta.width = 8;
        good.blocks[0].instrs.push_back(ci);
        move_save_slot_low(good);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // NC-2: StoreFrame (slice) with frame_off=-16, frame_size=32. The 16-byte
    // slice store spans [-16, 0) — within the 32-byte frame. MUST validate.
    {
        auto good = base;
        good.frame.frame_size = 32;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;
        ThinInstr sf;
        sf.op = ThinOp::StoreFrame;
        sf.src1 = 1;
        sf.meta.frame_off = -16;  // span [-16, 0) — fits the 32-byte frame
        sf.meta.type = slice_ty.get();
        sf.meta.width = 8;
        good.blocks[0].instrs.push_back(sf);
        move_save_slot_low(good);
        good.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // NC-3: ConstFloat (F32) with frame_off=-4, is_f32=1, frame_size=16. The
    // 4-byte movss spans [-4, 0). MUST validate.
    {
        auto good = base;
        auto f32_ty = std::make_shared<Type>();
        f32_ty->prim = Prim::F32;
        ThinInstr cf;
        cf.op = ThinOp::ConstFloat;
        cf.dst = 4;
        cf.imm.f = 1.5;
        cf.meta.frame_off = -4;
        cf.meta.is_f32 = 1;
        cf.meta.type = f32_ty.get();
        good.blocks[0].instrs.push_back(cf);
        good.owned_types.push_back(std::move(f32_ty));
        move_save_slot_low(good);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // NC-4: CopyBytes frame_off=-8 (dst), field_off=-16 (src), len=8,
    // frame_size=16. Both spans [-8,0) and [-16,-8) are within the frame.
    // MUST validate.
    {
        auto good = base;
        ThinInstr cb;
        cb.op = ThinOp::CopyBytes;
        cb.meta.frame_off = -8;
        cb.meta.field_off = -16;
        cb.meta.len = 8;
        good.blocks[0].instrs.push_back(cb);
        move_save_slot_low(good);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // NC-5: StringDecrypt data_temp_off=-16 (len=16), frame_off=0,
    // frame_size=32. The 16-byte data write spans [-16, 0). MUST validate.
    {
        auto good = base;
        good.frame.frame_size = 32;
        good.rodata.resize(16);
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.dst = 4;
        sd.meta.data_temp_off = -16;
        sd.meta.frame_off = 0;
        sd.meta.addend = 0;
        sd.meta.len = 16;
        sd.imm.i = 0x41;
        good.blocks[0].instrs.push_back(sd);
        move_save_slot_low(good);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }

    // ── Computed-address distinction (must NOT be rejected as rbp-relative) ──

    // CA-1: StoreAddr with frame_off=8 (positive), src2=1. StoreAddr writes
    // [src2(computed addr) + frame_off], NOT [rbp + frame_off]. A positive
    // frame_off is a legitimate element displacement. The rbp frame-bounds
    // check MUST NOT reject it. (The lowerer emits StoreAddr with frame_off=0;
    // a non-zero displacement is unusual but not an rbp-relative access.)
    {
        auto good = base;
        ThinInstr sa;
        sa.op = ThinOp::StoreAddr;
        sa.src1 = 2;
        sa.src2 = 1;          // computed base address in vreg 1
        sa.meta.frame_off = 8;  // displacement from the computed base (NOT rbp)
        sa.meta.width = 8;
        good.blocks[0].instrs.push_back(sa);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // CA-2: LoadFrame with src1=1 (computed base), frame_off=-8 (valid spill
    // slot), field_off=8 (positive computed load displacement). The LOAD uses
    // field_off from the computed base (not rbp); frame_off is the spill slot
    // (rbp-relative, in range). The positive field_off MUST NOT be rejected as
    // an rbp-relative access. (This is the struct-field-via-computed-base shape
    // the lowerer produces for array-of-struct element field loads.)
    {
        auto good = base;
        ThinInstr lf;
        lf.op = ThinOp::LoadFrame;
        lf.dst = 4;
        lf.src1 = 1;            // computed base -> load uses field_off, not frame_off
        lf.meta.frame_off = -8; // spill slot (rbp-relative, in range)
        lf.meta.field_off = 8;  // computed displacement (positive, NOT rbp)
        lf.meta.width = 8;
        good.blocks[0].instrs.push_back(lf);
        move_save_slot_low(good);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }
    // CA-3: StoreFrame with src2=1 (computed base), frame_off=8 (positive
    // displacement). StoreFrame with src2!=0 writes [src2(computed) +
    // frame_off], NOT [rbp + frame_off]. The positive frame_off MUST NOT be
    // rejected as rbp-relative. (The lowerer emits computed stores via
    // StoreAddr, never StoreFrame src2!=0, but the emit supports it and the
    // validator must distinguish it from a real rbp-relative store.)
    {
        auto good = base;
        ThinInstr sf;
        sf.op = ThinOp::StoreFrame;
        sf.src1 = 2;
        sf.src2 = 1;            // computed base -> frame_off is a displacement
        sf.meta.frame_off = 8;  // displacement from the computed base (NOT rbp)
        sf.meta.width = 8;
        good.blocks[0].instrs.push_back(sf);
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }

    // ── arg_frame_offs validation (struct-by-value + struct-return dest) ──

    // AFO-1: struct-by-value call arg with arg_frame_offs = +8. The emit
    // copies struct bytes from [rbp + afo] (copy_bytes src = rbp + afo). A
    // positive afo reads saved rbp / return address as the struct value
    // (info-leak). MUST be rejected.
    {
        auto bad = base;
        auto struct_ty = std::make_shared<Type>();
        struct_ty->struct_name = "Point";
        ThinInstr call;
        call.op = ThinOp::CallNative;
        call.dst = 4;
        call.meta.native_name = "takes_point";
        call.ret_type = nullptr;
        // one struct-by-value arg: args[0]=0 (sentinel) + arg_frame_offs[0]=+8
        call.args.push_back(0);
        call.arg_frame_offs.push_back(8);
        call.arg_types.push_back(struct_ty.get());
        bad.blocks[0].instrs.push_back(call);
        bad.owned_types.push_back(std::move(struct_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("arg_frame_off") == std::string::npos) return false;
    }
    // AFO-2: struct-by-value call arg with arg_frame_offs = -1 and a 2-word
    // (16-byte) struct at load time is impossible (empty StructLayoutTable ->
    // 1 word), so use a slice-typed arg_frame_offs entry to exercise the
    // 16-byte span. A slice-typed struct-by-value arg at off=-8 spans [-8,+8)
    // and the read reaches rbp. (A malformed blob can tag any type on an afo
    // entry.) MUST be rejected by the full-span check.
    {
        auto bad = base;
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::U8;
        ThinInstr call;
        call.op = ThinOp::CallNative;
        call.dst = 4;
        call.meta.native_name = "takes_slice_agg";
        call.ret_type = nullptr;
        call.args.push_back(0);
        call.arg_frame_offs.push_back(-8);  // 16-byte slice span reaches rbp
        call.arg_types.push_back(slice_ty.get());
        bad.blocks[0].instrs.push_back(call);
        bad.owned_types.push_back(std::move(slice_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("arg_frame_off") == std::string::npos) return false;
    }
    // AFO-3: struct-return hidden dest with arg_frame_offs[0] = +8. The emit
    // does `lea rax, [rbp + afo0]` and the callee writes the returned struct
    // there. A positive afo0 makes the callee overwrite saved rbp / the return
    // address. MUST be rejected. (ret_struct is signaled by a struct ret_type;
    // args[0]==0 + arg_frame_offs[0]=afo encodes the frame-slot dest.)
    {
        auto bad = base;
        auto struct_ty = std::make_shared<Type>();
        struct_ty->struct_name = "Point";
        ThinInstr call;
        call.op = ThinOp::CallNative;
        call.dst = 0;  // struct-by-ptr: no VReg result
        call.meta.native_name = "returns_point";
        call.ret_type = struct_ty.get();  // struct ret -> ret_struct
        // hidden dest: args[0]=0 + arg_frame_offs[0]=+8 (the dest frame slot)
        call.args.push_back(0);
        call.arg_frame_offs.push_back(8);
        call.arg_types.push_back(struct_ty.get());
        bad.blocks[0].instrs.push_back(call);
        bad.owned_types.push_back(std::move(struct_ty));
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("arg_frame_off") == std::string::npos) return false;
    }
    // AFO-4 (negative control): struct-by-value call arg with arg_frame_offs
    // = -8, frame_size=16. The 8-byte read spans [-8, 0) — within the frame.
    // MUST validate clean.
    {
        auto good = base;
        auto struct_ty = std::make_shared<Type>();
        struct_ty->struct_name = "Point";
        ThinInstr call;
        call.op = ThinOp::CallNative;
        call.dst = 4;
        call.meta.native_name = "takes_point";
        call.ret_type = nullptr;
        call.args.push_back(0);
        call.arg_frame_offs.push_back(-8);  // 8-byte read, in range
        call.arg_types.push_back(struct_ty.get());
        good.blocks[0].instrs.push_back(call);
        move_save_slot_low(good);
        good.owned_types.push_back(std::move(struct_ty));
        std::string verr;
        if (!validate_thin_function(good, &verr)) return false;
    }

    return true;
}

// ─── Part 5e (RC51 / RX2, round 3): the rbx/x20 save slot ───
//
// The prologue spills the callee-saved rbx (x86-64) / x20 (AArch64) to
// [fp + rbx_save_offset, +8) and the epilogue reloads it. Two gaps:
//  (a) frame_plan_span_ok skipped its low-end bound when frame_size == 0, so
//      frame_size 0 + rbx_save_offset -1048576 validated (a spill 1 MiB
//      below the stack pointer). A frameless leaf now gets one 16-byte unit.
//  (b) every IR frame access was checked against [-frame_size, 0), which
//      CONTAINS the save slot: a loaded StoreFrame at -8 made the epilogue
//      hand x20 = 0x4141414141414141 back to the host (ember_cli --load-em).
//      Any modelled access overlapping the slot is now rejected, reads too.
static bool v_rejects(const ThinFunction& f, const char* needle) {
    std::string verr;
    if (validate_thin_function(f, &verr)) {
        std::printf("    (unexpectedly accepted)\n");
        return false;
    }
    if (verr.find(needle) == std::string::npos) {
        std::printf("    (rejected for another reason: %s)\n", verr.c_str());
        return false;
    }
    return true;
}
static bool v_accepts(const ThinFunction& f) {
    std::string verr;
    if (validate_thin_function(f, &verr)) return true;
    std::printf("    (unexpectedly rejected: %s)\n", verr.c_str());
    return false;
}
static ThinInstr si_const(VReg dst, int64_t v, int32_t frame_off) {
    ThinInstr k; k.op = ThinOp::ConstInt; k.dst = dst; k.imm.i = v;
    k.meta.frame_off = frame_off; k.meta.width = 8;
    return k;
}
static void save_slot_validation() {
    const char* kSlot = "save slot";
    // ── (a) rbx_save_offset bound when frame_size == 0 ──
    {
        auto leaf = build_hand_thinfn();
        leaf.frame.params.clear();
        leaf.frame.frame_size = 0;
        auto f = leaf; f.frame.rbx_save_offset = -1048576;
        check(v_rejects(f, "rbx_save_offset"), "RC51a: frame_size 0 + rbx_save_offset -1048576 rejected");
        f = leaf; f.frame.rbx_save_offset = -24;
        check(v_rejects(f, "rbx_save_offset"), "RC51a: frame_size 0 + rbx_save_offset -24 (below the 16-byte unit) rejected");
        f = leaf; f.frame.rbx_save_offset = -16;
        check(v_accepts(f), "RC51a control: frame_size 0 + rbx_save_offset -16 accepted");
        f = leaf; f.frame.rbx_save_offset = -8;
        check(v_accepts(f), "RC51a control: frame_size 0 + rbx_save_offset -8 accepted (case A3 frameless leaf)");
        auto g = build_hand_thinfn(); g.frame.frame_size = 32; g.frame.rbx_save_offset = -40;
        check(v_rejects(g, "rbx_save_offset"), "RC51a: frame_size 32 + rbx_save_offset -40 still rejected");
    }
    // ── (b) no modelled access may overlap [rso, rso+8) ──
    auto base = build_hand_thinfn();  // param x at [-16,-8), rso -8
    base.frame.frame_size = 32;
    check(v_accepts(base), "RC51b control: 32-byte base frame (rso -8, param -16) accepted");
    {
        // The reviewer's x20 PoC: StoreFrame of a script constant at rso.
        auto i64_ty = std::make_shared<Type>(); i64_ty->prim = Prim::I64;
        auto f = base;
        f.owned_types.push_back(i64_ty);
        f.blocks[0].instrs.push_back(si_const(4, 0x4141414141414141LL, -24));
        ThinInstr st; st.op = ThinOp::StoreFrame; st.src1 = 4; st.meta.frame_off = -8; st.meta.width = 8;
        st.meta.type = i64_ty.get();
        f.blocks[0].instrs.push_back(st);
        check(v_rejects(f, kSlot), "RC51b: StoreFrame i64 at rbx_save_offset (-8) rejected (x20 PoC)");
        std::vector<uint8_t> blob; std::string serr;
        bool sok = serialize_thin_function(f, blob, &serr);
        ThinFunction back; std::string derr;
        const uint8_t* cur = blob.data();
        bool dok = sok && deserialize_thin_function(cur, blob.data() + blob.size(), f.name, f.slot, back, &derr);
        check(sok && dok && v_rejects(back, kSlot),
              "RC51b: the same PoC after serialize+deserialize is rejected by the loader validator");
        auto ok = base;
        ok.owned_types.push_back(i64_ty);
        ok.blocks[0].instrs.push_back(si_const(4, 0x4141414141414141LL, -24));
        ThinInstr st2 = st; st2.meta.frame_off = -32;
        ok.blocks[0].instrs.push_back(st2);
        check(v_accepts(ok), "RC51b control: the same StoreFrame at -32 accepted");
        // An UNTYPED StoreFrame takes the source VReg's type in both emitters
        // (a pair source stores 16 bytes): bounded as 16 bytes, so a narrow
        // "packed field" claim at -1 no longer validates as [-1, 0).
        auto u = base;
        u.blocks[0].instrs.push_back(si_const(4, 1, -24));
        ThinInstr su; su.op = ThinOp::StoreFrame; su.src1 = 4; su.meta.frame_off = -1;
        su.meta.field_off = 1; su.meta.width = 1;   // meta.type == nullptr
        u.blocks[0].instrs.push_back(su);
        check(v_rejects(u, "frame_off"), "round 3: untyped StoreFrame at -1 (claims a 1-byte field) rejected (16-byte bound)");
        auto u2 = base;
        u2.blocks[0].instrs.push_back(si_const(4, 1, -24));
        ThinInstr su2 = su; su2.meta.frame_off = -32;
        u2.blocks[0].instrs.push_back(su2);
        check(v_accepts(u2), "round 3 control: untyped StoreFrame at -32 accepted");
    }
    {
        // Float width (round 3): both emitters store a float def by its TYPE
        // (F64 -> 8 bytes) whatever meta.is_f32 says. An F64 ConstFloat with
        // is_f32 = 1 at -4 was validated as [-4, 0) and stored [-4, +4).
        auto f64_ty = std::make_shared<Type>(); f64_ty->prim = Prim::F64;
        auto f = base;
        f.owned_types.push_back(f64_ty);
        ThinInstr cf; cf.op = ThinOp::ConstFloat; cf.dst = 4; cf.imm.f = 2.5;
        cf.meta.frame_off = -4; cf.meta.is_f32 = 1; cf.meta.type = f64_ty.get();
        f.blocks[0].instrs.push_back(cf);
        f.frame.rbx_save_offset = -24;   // keep the save slot out of the way
        check(v_rejects(f, "frame_off"), "round 3: F64 def with is_f32=1 at -4 rejected (8-byte store reaches fp+4)");
        auto ok = f;
        ok.blocks[0].instrs.back().meta.frame_off = -8;
        check(v_accepts(ok), "round 3 control: the same F64 def at -8 accepted");
    }
    {
        // Narrow reads right under the slot are what honest lowering emits
        // (a 1-byte struct first in the frame at -9; a 12-byte struct whose
        // last i32 field is at -12): the emitters load a qword but keep only
        // the type's low bytes, so the LOAD is not a save-slot read. The
        // loaded VReg is homed at the slot, though, so this relies on every
        // later reload of that home respecting its type (RV-arm64loader-5,
        // round 3b): both emitters fail a raw f64 / pair-word reload of a
        // narrower home closed (emit_arm64_test [42c], x86ir_emit_repair_test
        // [RH]).
        auto bool_ty = std::make_shared<Type>(); bool_ty->prim = Prim::Bool;
        auto i32_ty = std::make_shared<Type>(); i32_ty->prim = Prim::I32;
        auto i64_ty2 = std::make_shared<Type>(); i64_ty2->prim = Prim::I64;
        auto f = base;
        f.owned_types.push_back(bool_ty); f.owned_types.push_back(i32_ty); f.owned_types.push_back(i64_ty2);
        ThinInstr l1; l1.op = ThinOp::LoadFrame; l1.dst = 4; l1.meta.frame_off = -9; l1.meta.width = 1;
        l1.meta.type = bool_ty.get();
        ThinInstr l2; l2.op = ThinOp::LoadFrame; l2.dst = 5; l2.meta.frame_off = -12; l2.meta.width = 4;
        l2.meta.type = i32_ty.get();
        f.blocks[0].instrs.push_back(l1);
        f.blocks[0].instrs.push_back(l2);
        check(v_accepts(f), "RC51b control: bool LoadFrame at -9 and i32 LoadFrame at -12 (honest packed reads) accepted");
        auto g = base;
        g.owned_types.push_back(i64_ty2);
        ThinInstr l3 = l2; l3.meta.frame_off = -12; l3.meta.type = i64_ty2.get(); l3.meta.width = 8;
        g.blocks[0].instrs.push_back(l3);
        check(v_rejects(g, kSlot), "RC51b: i64 LoadFrame at -12 (observes 4 bytes of the slot) rejected");
        auto h = base;
        h.owned_types.push_back(i32_ty);
        ThinInstr l4 = l2; l4.meta.frame_off = -8;
        h.blocks[0].instrs.push_back(l4);
        check(v_rejects(h, kSlot), "RC51b: i32 LoadFrame at the slot (-8) rejected");
    }
    {
        // Params: a layout-less struct param spills ONE 8-byte word at load
        // time. A 12-byte struct at -20 (nwords 2) writes [-20,-12): honest,
        // accepted. A 3-byte struct at -11 writes [-11,-3): over the slot.
        auto s_ty = std::make_shared<Type>(); s_ty->prim = Prim::Void; s_ty->struct_name = "P";
        auto f = base;
        f.owned_types.push_back(s_ty);
        f.frame.params[0].ty = s_ty.get(); f.frame.params[0].off = -20; f.frame.params[0].nwords = 2;
        check(v_accepts(f), "RC51b control: 12-byte struct param at -20 (load-time 8-byte spill) accepted");
        auto g = f;
        g.frame.params[0].off = -11; g.frame.params[0].nwords = 1;
        check(v_rejects(g, kSlot), "RC51b: small struct param at -11 (load-time 8-byte spill over the slot) rejected");
        // The JIT-side codegen verifier does not apply the load-time model.
        std::string verr;
        check(verify_thin_function_for_codegen(g, &verr),
              "RC51b: verify_thin_function_for_codegen (JIT, exact layouts) leaves the save-slot rule to the loader");
    }
    {
        auto f = base;
        ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 4; lf.meta.frame_off = -8; lf.meta.width = 8;
        f.blocks[0].instrs.push_back(lf);
        check(v_rejects(f, kSlot), "RC51b: LoadFrame from rbx_save_offset rejected (host register leak)");
    }
    {
        auto f = base;
        f.blocks[0].instrs.push_back(si_const(4, 7, -8));
        check(v_rejects(f, kSlot), "RC51b: ConstInt def spill at rbx_save_offset rejected");
    }
    {
        // Partial overlap with a non-default slot: rso -24, a 16-byte slice
        // store at -32 spans [-32,-16) and covers [-24,-16).
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true; slice_ty->prim = Prim::U8;
        auto f = base;
        f.frame.rbx_save_offset = -24;
        ThinInstr sf; sf.op = ThinOp::StoreFrame; sf.src1 = 1; sf.meta.frame_off = -32;
        sf.meta.type = slice_ty.get(); sf.meta.width = 8;
        f.blocks[0].instrs.push_back(sf);
        f.owned_types.push_back(slice_ty);
        check(v_rejects(f, kSlot), "RC51b: 16-byte slice store at -32 overlapping rso -24 rejected (partial overlap)");
        auto ok = f;
        ok.blocks[0].instrs.back().meta.frame_off = -16;   // [-16, 0): clear of [-24,-16)
        check(v_accepts(ok), "RC51b control: the same slice store at -16 with rso -24 accepted");
    }
    {
        auto f32_ty = std::make_shared<Type>(); f32_ty->prim = Prim::F32;
        auto f = base;
        ThinInstr cf; cf.op = ThinOp::ConstFloat; cf.dst = 4; cf.imm.f = 1.5;
        cf.meta.frame_off = -4; cf.meta.is_f32 = 1; cf.meta.type = f32_ty.get();
        f.blocks[0].instrs.push_back(cf);
        f.owned_types.push_back(f32_ty);
        check(v_rejects(f, kSlot), "RC51b: 4-byte F32 spill inside the slot (-4) rejected");
    }
    {
        auto f = base;
        ThinInstr cb; cb.op = ThinOp::CopyBytes; cb.meta.frame_off = -16; cb.meta.field_off = -32; cb.meta.len = 16;
        f.blocks[0].instrs.push_back(cb);
        check(v_rejects(f, kSlot), "RC51b: CopyBytes destination [-16,0) over the slot rejected");
        auto g = base;
        ThinInstr cs = cb; cs.meta.frame_off = -32; cs.meta.field_off = -16;
        g.blocks[0].instrs.push_back(cs);
        check(v_rejects(g, kSlot), "RC51b: CopyBytes source [-16,0) over the slot rejected");
    }
    {
        auto f = base;
        f.rodata.assign(16, 0xAA);
        ThinInstr sd; sd.op = ThinOp::StringDecrypt; sd.dst = 4; sd.imm.i = 0x41;
        sd.meta.data_temp_off = -16; sd.meta.frame_off = 0; sd.meta.len = 16; sd.meta.addend = 0;
        f.blocks[0].instrs.push_back(sd);
        check(v_rejects(f, kSlot), "RC51b: StringDecrypt data buffer [-16,0) over the slot rejected");
        auto g = base;
        g.rodata.assign(4, 0xAA);
        ThinInstr sr = sd; sr.meta.data_temp_off = -32; sr.meta.len = 4; sr.meta.frame_off = -16;
        g.blocks[0].instrs.push_back(sr);
        check(v_rejects(g, kSlot), "RC51b: StringDecrypt 16-byte result slot [-16,0) over the slot rejected");
    }
    {
        auto f = base;
        ThinInstr sl; sl.op = ThinOp::StructLitInit; sl.src1 = 1;
        sl.meta.frame_off = -16; sl.meta.field_off = 8; sl.meta.width = 8;
        f.blocks[0].instrs.push_back(sl);
        check(v_rejects(f, kSlot), "RC51b: StructLitInit field write at -16+8 (= the slot) rejected");
    }
    {
        auto f = base;
        ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 4;
        fa.meta.frame_off = -8; fa.meta.field_off = -16; fa.meta.width = 8;
        f.blocks[0].instrs.push_back(fa);
        check(v_rejects(f, kSlot), "RC51b: FieldAddr result spill at the slot rejected");
    }
    {
        auto struct_ty = std::make_shared<Type>();
        struct_ty->struct_name = "Point";
        auto f = base;
        ThinInstr call; call.op = ThinOp::CallNative; call.dst = 4;
        call.meta.native_name = "takes_point"; call.ret_type = nullptr;
        call.args.push_back(0); call.arg_frame_offs.push_back(-8);
        call.arg_types.push_back(struct_ty.get());
        f.blocks[0].instrs.push_back(call);
        f.owned_types.push_back(struct_ty);
        check(v_rejects(f, "arg_frame_off") && v_rejects(f, kSlot),
              "RC51b: by-value call arg read from the slot (arg_frame_offs -8) rejected");
    }
    {
        auto f = base;
        f.frame.params[0].off = -8;
        check(v_rejects(f, "param") && v_rejects(f, kSlot),
              "RC51b: param spill into the slot (params[0].off -8) rejected");
        auto g = base;
        g.frame.returns_struct_by_ptr = true; g.frame.struct_ret_ptr_offset = -8;
        check(v_rejects(g, "struct_ret_ptr_offset") && v_rejects(g, kSlot),
              "RC51b: hidden struct-return pointer spill into the slot rejected");
    }
    {
        auto f = base;
        f.frame.gc_rec_off = -24; f.frame.gc_rec_base_off = -16; f.frame.gc_rec_map_off = -8;
        check(v_rejects(f, "gc_rec_map_off") && v_rejects(f, kSlot),
              "RC51b: GC record word on the slot (gc_rec_map_off -8) rejected");
        auto ok = base;
        ok.frame.frame_size = 48;
        ok.frame.gc_rec_off = -40; ok.frame.gc_rec_base_off = -32; ok.frame.gc_rec_map_off = -24;
        ok.frame.gc_ptr_frame_offs = {-24};
        check(v_accepts(ok), "RC51b control: GC record + slot below the save slot accepted");
        auto g = base;
        g.frame.gc_ptr_frame_offs = {-8};
        check(v_rejects(g, "gc_ptr_frame_off") && v_rejects(g, kSlot),
              "RC51b: gc_ptr_frame_offs naming the slot rejected");
    }
    {
        // Computed-address ops stay excluded (no over-rejection): a StoreAddr
        // displacement is relative to a runtime pointer, not to fp. The
        // provenance of that pointer (FieldAddr on the frame base) is the
        // documented residual that needs a typed provenance verifier.
        auto f = base;
        ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1;
        sa.meta.frame_off = -8; sa.meta.width = 8;
        f.blocks[0].instrs.push_back(sa);
        check(v_accepts(f), "RC51b control: computed StoreAddr displacement -8 is not an fp access (accepted)");
    }
}

// ─── Part 5e repair (round-3 R3-1 / R3-2): spans the emitters really store ───
//
// The validator sized some frame writes from meta alone where the emitters
// store more, so a loaded module could write the rbx/x20 save slot (ARM64:
// the host got x20 = 0x4141414141414141 back) or, on x86-64 (no emitter-side
// span check), the saved rbp:
//  R3-1 ConstStringRef always pins a 16-byte {ptr,len} pair at frame_off,
//       whatever meta.type says (an i64 / null type was sized 8);
//       an untyped Move takes vreg_type(src1): a slice source stores 16;
//       an int-pinning op (ConstInt, Add, Cmp, same-type Cast, CatchEntry...)
//       with an F32 meta.type + is_f32 was sized 4 but stores a qword;
//       a legacy StringDecrypt (data_temp_off == 0) still has emit_arm64 pin
//       its 16-byte result at frame_off (only len bytes were checked).
//  R3-2 StructLitInit / ArrayLitInit int fields: both emitters ignore
//       meta.width and store value_bytes(meta.type) (x86: a qword for any
//       width other than 1/2/4), so i64-typed width-1 at -9 wrote 7 bytes
//       of the slot.
// Every negative was ACCEPTED by the pre-repair validator.
static void save_slot_emit_span_repair() {
    const char* kSlot = "save slot";
    auto base = build_hand_thinfn();  // param x at [-16,-8), rso -8
    base.frame.frame_size = 48;
    auto i64_ty = std::make_shared<Type>(); i64_ty->prim = Prim::I64;
    auto u8_ty = std::make_shared<Type>(); u8_ty->prim = Prim::U8;
    auto i32_ty = std::make_shared<Type>(); i32_ty->prim = Prim::I32;
    auto f32_ty = std::make_shared<Type>(); f32_ty->prim = Prim::F32;
    auto slice_ty = std::make_shared<Type>(); slice_ty->is_slice = true; slice_ty->prim = Prim::U8;
    slice_ty->elem = u8_ty;
    auto arr3_ty = std::make_shared<Type>(); arr3_ty->array_len = 3; arr3_ty->elem = u8_ty;
    auto own = [&](ThinFunction& f) {
        f.owned_types.push_back(i64_ty); f.owned_types.push_back(u8_ty);
        f.owned_types.push_back(i32_ty); f.owned_types.push_back(f32_ty);
        f.owned_types.push_back(slice_ty); f.owned_types.push_back(arr3_ty);
    };
    // a slice VReg pair v4/v5 homed at [-48,-32)
    auto slice_src = [&](ThinFunction& f) {
        f.rodata.assign(16, 'A');
        ThinInstr s; s.op = ThinOp::ConstStringRef; s.dst = 4; s.meta.frame_off = -48;
        s.meta.len = 16; s.meta.addend = 0; s.meta.base_kind = AbsFixup::FunctionRodataBase;
        s.meta.type = slice_ty.get();
        f.blocks[0].instrs.push_back(s);
    };
    // rso moved to [-48,-40) so the frame bound alone decides
    auto slot_low = [](ThinFunction& f) { f.frame.rbx_save_offset = -48; };
    {
        // R3-1: untyped Move of a slice source (the reviewer's M PoC)
        auto f = base; own(f); slice_src(f);
        ThinInstr mv; mv.op = ThinOp::Move; mv.dst = 6; mv.src1 = 4; mv.meta.frame_off = -16;
        f.blocks[0].instrs.push_back(mv);   // meta.type == nullptr
        check(v_rejects(f, kSlot), "R3-1: untyped Move of a slice at -16 (16-byte pair over the slot at -8) rejected");
        auto g = base; own(g); slot_low(g);
        g.rodata.assign(16, 'A');
        ThinInstr s2; s2.op = ThinOp::ConstStringRef; s2.dst = 4; s2.meta.frame_off = -32;
        s2.meta.len = 16; s2.meta.base_kind = AbsFixup::FunctionRodataBase; s2.meta.type = slice_ty.get();
        g.blocks[0].instrs.push_back(s2);
        ThinInstr mv2 = mv; mv2.meta.frame_off = -8;
        g.blocks[0].instrs.push_back(mv2);
        check(v_rejects(g, "frame_off"), "R3-1: untyped Move of a slice at -8 with rso low (x86 saved-rbp write) rejected");
        auto ok = base; own(ok); slice_src(ok);
        ThinInstr mv3 = mv; mv3.meta.frame_off = -32;
        ok.blocks[0].instrs.push_back(mv3);
        check(v_accepts(ok), "R3-1 control: untyped Move of a slice at -32 accepted");
    }
    {
        // R3-1: ConstStringRef with a non-pair meta.type (the reviewer's C PoC)
        for (int k = 0; k < 2; ++k) {
            const Type* t = k == 0 ? i64_ty.get() : nullptr;
            auto f = base; own(f); f.rodata.assign(16, 'A');
            ThinInstr s; s.op = ThinOp::ConstStringRef; s.dst = 4; s.meta.frame_off = -16;
            s.meta.len = 16; s.meta.base_kind = AbsFixup::FunctionRodataBase; s.meta.type = t;
            f.blocks[0].instrs.push_back(s);
            check(v_rejects(f, kSlot), k == 0
                  ? "R3-1: ConstStringRef typed i64 at -16 (pins 16 bytes over the slot) rejected"
                  : "R3-1: ConstStringRef untyped at -16 (pins 16 bytes over the slot) rejected");
            auto g = f; slot_low(g);
            g.blocks[0].instrs.back().meta.frame_off = -8;
            check(v_rejects(g, "frame_off"), k == 0
                  ? "R3-1: ConstStringRef typed i64 at -8 with rso low (x86 saved-rbp write) rejected"
                  : "R3-1: ConstStringRef untyped at -8 with rso low (x86 saved-rbp write) rejected");
            auto ok = f;
            ok.blocks[0].instrs.back().meta.frame_off = -32;
            check(v_accepts(ok), k == 0 ? "R3-1 control: ConstStringRef typed i64 at -32 accepted"
                                        : "R3-1 control: ConstStringRef untyped at -32 accepted");
        }
    }
    {
        // R3-1 sibling: int-pinning ops with an F32 meta.type + is_f32 = 1
        // were sized 4; they store a qword (pin_int_dst / CatchEntry).
        const ThinOp ops[] = {ThinOp::ConstInt, ThinOp::Add, ThinOp::Cmp, ThinOp::CatchEntry, ThinOp::Cast};
        const char* names[] = {"ConstInt", "Add", "Cmp", "CatchEntry", "Cast"};
        for (int k = 0; k < 5; ++k) {
            auto f = base; own(f);
            f.blocks[0].instrs.push_back(si_const(4, 1, -32));
            ThinInstr in; in.op = ops[k]; in.meta.type = f32_ty.get(); in.meta.is_f32 = 1;
            in.meta.frame_off = -12; in.meta.width = 4;
            if (ops[k] != ThinOp::CatchEntry) in.dst = 6;
            if (ops[k] == ThinOp::Add || ops[k] == ThinOp::Cmp) { in.src1 = 4; in.src2 = 4; }
            if (ops[k] == ThinOp::Cast) in.src1 = 4;
            f.blocks[0].instrs.push_back(in);
            std::string m1 = std::string("R3-1: ") + names[k] +
                             " with F32 meta at -12 (qword store reaches the slot at -8) rejected";
            check(v_rejects(f, kSlot), m1.c_str());
            auto g = f; slot_low(g);
            g.blocks[0].instrs.back().meta.frame_off = -4;
            std::string m2 = std::string("R3-1: ") + names[k] +
                             " with F32 meta at -4, rso low (qword store reaches fp+4) rejected";
            check(v_rejects(g, "frame_off"), m2.c_str());
        }
        // Controls: the float-pinning ops really store 4 bytes for an F32, and
        // honest lowering homes an f32 right under the slot.
        auto ok = base; own(ok);
        ThinInstr cf; cf.op = ThinOp::ConstFloat; cf.dst = 4; cf.imm.f = 1.5; cf.meta.frame_off = -12;
        cf.meta.is_f32 = 1; cf.meta.type = f32_ty.get();
        ok.blocks[0].instrs.push_back(cf);
        ThinInstr fa; fa.op = ThinOp::FAdd; fa.dst = 6; fa.src1 = 4; fa.src2 = 4; fa.meta.frame_off = -12;
        fa.meta.is_f32 = 1; fa.meta.type = f32_ty.get();
        ok.blocks[0].instrs.push_back(fa);
        ThinInstr mv; mv.op = ThinOp::Move; mv.dst = 7; mv.src1 = 6; mv.meta.frame_off = -12;
        mv.meta.is_f32 = 1; mv.meta.type = f32_ty.get();
        ok.blocks[0].instrs.push_back(mv);
        check(v_accepts(ok), "R3-1 control: F32 ConstFloat / FAdd / typed Move homed at -12 under the slot accepted");
    }
    {
        // R3-1 sibling: legacy StringDecrypt (data_temp_off == 0): emit_arm64
        // pins the 16-byte result at frame_off over the len-byte buffer.
        auto f = base; own(f); f.rodata.assign(16, 'A');
        ThinInstr sd; sd.op = ThinOp::StringDecrypt; sd.dst = 4; sd.imm.i = 0x11;
        sd.meta.data_temp_off = 0; sd.meta.frame_off = -16; sd.meta.len = 8; sd.meta.addend = 0;
        sd.meta.type = slice_ty.get();
        f.blocks[0].instrs.push_back(sd);
        check(v_rejects(f, kSlot), "R3-1: legacy StringDecrypt len 8 at -16 (16-byte result over the slot) rejected");
        auto ok = f;
        ok.blocks[0].instrs.back().meta.frame_off = -32;
        check(v_accepts(ok), "R3-1 control: legacy StringDecrypt len 8 at -32 accepted");
    }
    {
        // R3-2: StructLitInit / ArrayLitInit int field: type width, not meta.width
        const ThinOp ops[] = {ThinOp::StructLitInit, ThinOp::ArrayLitInit};
        for (int k = 0; k < 2; ++k) {
            const char* nm = k == 0 ? "StructLitInit" : "ArrayLitInit";
            for (int ty = 0; ty < 2; ++ty) {
                auto f = base; own(f);
                f.blocks[0].instrs.push_back(si_const(4, 0x4141414141414141LL, -32));
                ThinInstr sl; sl.op = ops[k]; sl.src1 = 4;
                sl.meta.frame_off = -16; sl.meta.field_off = 7; sl.meta.width = 1;   // -9
                sl.meta.type = ty == 0 ? i64_ty.get() : nullptr;
                f.blocks[0].instrs.push_back(sl);
                std::string m1 = std::string("R3-2: ") + nm + (ty == 0 ? " i64" : " untyped") +
                                 " width 1 at -9 (8-byte store, 7 bytes of the slot) rejected";
                check(v_rejects(f, kSlot), m1.c_str());
                auto g = f; slot_low(g);
                g.blocks[0].instrs.back().meta.frame_off = -8;   // -8 + 7 = -1
                std::string m2 = std::string("R3-2: ") + nm + (ty == 0 ? " i64" : " untyped") +
                                 " width 1 at -1, rso low (x86 saved-rbp write) rejected";
                check(v_rejects(g, "frame_off"), m2.c_str());
            }
            // x86 store_rax_elem stores a full qword for a width other than 1/2/4
            auto h = base; own(h); slot_low(h);
            h.blocks[0].instrs.push_back(si_const(4, 1, -32));
            ThinInstr sa; sa.op = ops[k]; sa.src1 = 4; sa.meta.frame_off = -8; sa.meta.field_off = 5;
            sa.meta.width = 1; sa.meta.type = arr3_ty.get();   // [u8;3] at -3
            h.blocks[0].instrs.push_back(sa);
            std::string m3 = std::string("R3-2: ") + nm +
                             " [u8;3]-typed width 1 at -3, rso low (x86 qword store) rejected";
            check(v_rejects(h, "frame_off"), m3.c_str());
            // controls: an honest packed u8 field at -9 and i32 field at -12
            auto ok = base; own(ok);
            ok.blocks[0].instrs.push_back(si_const(4, 1, -32));
            ThinInstr c1; c1.op = ops[k]; c1.src1 = 4; c1.meta.frame_off = -16; c1.meta.field_off = 7;
            c1.meta.width = 1; c1.meta.type = u8_ty.get();
            ThinInstr c2 = c1; c2.meta.field_off = 4; c2.meta.width = 4; c2.meta.type = i32_ty.get();
            ok.blocks[0].instrs.push_back(c1);
            ok.blocks[0].instrs.push_back(c2);
            std::string m4 = std::string("R3-2 control: ") + nm +
                             " u8 field at -9 and i32 field at -12 under the slot accepted";
            check(v_accepts(ok), m4.c_str());
        }
    }
}

// ─── Part 5g (round 3b, RC-16 / RC-17 / RC-18): frame offset 0 ───
//
// [fp + 0] is the saved frame pointer and [fp + 8] the return address. The
// validator treated an offset of 0 as "not frame-backed" and skipped the
// span check for ops whose emitters access [fp + off] whatever off is:
//  RC-16 a legacy StringDecrypt (frame_off == data_temp_off == 0) XOR-wrote
//        module-chosen bytes over the saved x29/x30 pair (emit_arm64: the
//        loaded function returned to a module-chosen PC, SIGSEGV at it);
//  RC-17 StructLitInit / ArrayLitInit at frame_off + field_off == 0 stored
//        the field over the saved rbp (emit_x64 has no emitter-side check);
//  RC-18 StoreFrame (src2 == 0), LoadFrame (src1 == 0) and CopyBytes with a
//        frame dest at 0 wrote / read [rbp+0], [rbp+8] on x86-64.
// Siblings of the same root cause: a CopyBytes frame SOURCE at 0, a
// struct-by-value arg_frame_offs entry of 0 (only -1 is the emitters'
// sentinel) and returns_struct_by_ptr with struct_ret_ptr_offset 0
// (emit_x64's emit_return reloads [rbp + off] unconditionally). Each case
// goes through serialize -> deserialize -> validate (the loader's path).
// Every negative was ACCEPTED before. Offsets that are a genuine "no frame
// operand" sentinel (every emitter gates the access on off != 0) and
// computed / globals-sided offsets of 0 stay accepted (controls).
static bool rt_validate(const ThinFunction& f, std::string& verr) {
    std::vector<uint8_t> blob; std::string serr;
    if (!serialize_thin_function(f, blob, &serr)) { verr = "serialize: " + serr; return false; }
    ThinFunction back; std::string derr;
    const uint8_t* cur = blob.data();
    if (!deserialize_thin_function(cur, blob.data() + blob.size(), f.name, f.slot, back, &derr)) {
        verr = "deserialize: " + derr; return false;
    }
    return validate_thin_function(back, &verr);
}
static bool rt_rejects(const ThinFunction& f, const char* needle) {
    std::string verr;
    if (rt_validate(f, verr)) { std::printf("    (unexpectedly accepted)\n"); return false; }
    if (verr.find(needle) == std::string::npos ||
        verr.find("serialize: ") == 0 || verr.find("deserialize: ") == 0) {
        std::printf("    (rejected for another reason: %s)\n", verr.c_str());
        return false;
    }
    return true;
}
static bool rt_accepts(const ThinFunction& f) {
    std::string verr;
    if (rt_validate(f, verr)) return true;
    std::printf("    (unexpectedly rejected: %s)\n", verr.c_str());
    return false;
}
static void frame_offset_zero_validation() {
    const char* kFo = "frame_off out of frame bounds";
    auto base = build_hand_thinfn();   // param x at [-16,-8), rso -8; v1..v3
    base.frame.frame_size = 128;
    check(rt_accepts(base), "RC-18 control: base function (StoreAddr at [ptr + 0]) accepted after a round trip");
    auto i64_ty = std::make_shared<Type>(); i64_ty->prim = Prim::I64;
    auto u8_ty = std::make_shared<Type>(); u8_ty->prim = Prim::U8;
    auto slice_ty = std::make_shared<Type>(); slice_ty->is_slice = true; slice_ty->elem = u8_ty;
    auto arr16_ty = std::make_shared<Type>(); arr16_ty->array_len = 16; arr16_ty->elem = u8_ty;
    auto arr64_ty = std::make_shared<Type>(); arr64_ty->array_len = 64; arr64_ty->elem = u8_ty;
    auto own = [&](ThinFunction& f) {
        f.owned_types.push_back(i64_ty); f.owned_types.push_back(u8_ty);
        f.owned_types.push_back(slice_ty); f.owned_types.push_back(arr16_ty);
        f.owned_types.push_back(arr64_ty);
    };
    auto with = [&](std::initializer_list<ThinInstr> ins) {
        auto f = base; own(f);
        for (const ThinInstr& in : ins) f.blocks[0].instrs.push_back(in);
        return f;
    };
    // ── RC-18: LoadFrame (src1 == 0) always reads [fp + frame_off] ──
    {
        ThinInstr l; l.op = ThinOp::LoadFrame; l.dst = 4; l.meta.frame_off = 0; l.meta.width = 8;
        l.meta.type = i64_ty.get();
        check(rt_rejects(with({l}), kFo), "RC-18: i64 LoadFrame at frame_off 0 (reads the saved rbp) rejected");
        ThinInstr ls = l; ls.meta.type = slice_ty.get();
        check(rt_rejects(with({ls}), kFo),
              "RC-18: slice LoadFrame at frame_off 0 ({saved rbp, return address}) rejected");
        ThinInstr ok = l; ok.meta.frame_off = -32;
        check(rt_accepts(with({ok})), "RC-18 control: i64 LoadFrame at -32 accepted");
        // (B) a computed load's frame_off is an optional result home: 0 = none
        ThinInstr lc = l; lc.src1 = 1; lc.meta.field_off = 0; lc.meta.frame_off = 0;
        check(rt_accepts(with({lc})), "RC-18 control: computed LoadFrame (src1 != 0) with no home (frame_off 0) accepted");
    }
    // ── RC-18: StoreFrame (src2 == 0) always writes [fp + frame_off] ──
    {
        ThinInstr s; s.op = ThinOp::StoreFrame; s.src1 = 2; s.meta.frame_off = 0; s.meta.width = 8;
        s.meta.type = i64_ty.get();
        check(rt_rejects(with({s}), kFo), "RC-18: i64 StoreFrame at frame_off 0 (writes the saved rbp) rejected");
        ThinInstr su = s; su.meta.type = nullptr;
        check(rt_rejects(with({su}), kFo), "RC-18: untyped StoreFrame at frame_off 0 rejected");
        ThinInstr sn = s; sn.meta.field_off = 1; sn.meta.width = 1;
        check(rt_rejects(with({sn}), kFo), "RC-18: packed-field StoreFrame (width 1) at frame_off 0 rejected");
        ThinInstr ok = s; ok.meta.frame_off = -32;
        check(rt_accepts(with({ok})), "RC-18 control: i64 StoreFrame at -32 accepted");
        ThinInstr sc = s; sc.src2 = 1;   // [v1 + 0] = v2: computed, not fp-relative
        check(rt_accepts(with({sc})), "RC-18 control: computed StoreFrame (src2 != 0) at displacement 0 accepted");
    }
    // ── RC-18: CopyBytes frame-sided dest AND source are always accessed ──
    {
        ThinInstr c; c.op = ThinOp::CopyBytes; c.meta.len = 16;
        ThinInstr d0 = c; d0.meta.frame_off = 0; d0.meta.field_off = -48;
        check(rt_rejects(with({d0}), kFo),
              "RC-18: frame->frame CopyBytes with dest 0, len 16 (saved rbp + return address) rejected");
        ThinInstr s0 = c; s0.meta.frame_off = -48; s0.meta.field_off = 0;
        check(rt_rejects(with({s0}), kFo),
              "RC-18 sibling: frame->frame CopyBytes with source 0 (copies the return address out) rejected");
        ThinInstr v0 = c; v0.dst = 1; v0.meta.frame_off = 0; v0.meta.field_off = 0; v0.meta.len = 8;
        check(rt_rejects(with({v0}), kFo),
              "RC-18 sibling: frame->[vreg ptr] CopyBytes with source 0 rejected");
        ThinInstr g0 = c; g0.meta.base_kind = AbsFixup::GlobalsBase; g0.meta.frame_off = 0;
        g0.meta.field_off = 0; g0.meta.len = 8;     // global -> frame (src1 == 0)
        check(rt_rejects(with({g0}), kFo), "RC-18: globals->frame CopyBytes with frame dest 0 rejected");
        ThinInstr f0 = g0; f0.src1 = 1;              // frame -> global (src1 != 0)
        check(rt_rejects(with({f0}), kFo), "RC-18 sibling: frame->globals CopyBytes with frame source 0 rejected");
        ThinInstr ok = c; ok.meta.frame_off = -32; ok.meta.field_off = -48;
        check(rt_accepts(with({ok})), "RC-18 control: frame->frame CopyBytes [-48,-32) -> [-32,-16) accepted");
        // globals-sided offsets of 0 are globals-block displacements
        ThinInstr gok = g0; gok.meta.frame_off = -32;           // global[0..8) -> frame
        ThinInstr fok = f0; fok.meta.field_off = -32;           // frame -> global[0..8)
        check(rt_accepts(with({gok})) && rt_accepts(with({fok})),
              "RC-18 control: globals-sided CopyBytes offset 0 (global displacement) accepted");
    }
    // ── RC-16: StringDecrypt's data buffer is always materialized/written ──
    {
        auto f = [&](int32_t fo, int32_t dto, int32_t len, VReg dst) {
            ThinInstr s; s.op = ThinOp::StringDecrypt; s.dst = dst; s.imm.i = 0x11;
            s.meta.frame_off = fo; s.meta.data_temp_off = dto; s.meta.len = len;
            s.meta.addend = 0; s.meta.base_kind = AbsFixup::FunctionRodataBase;
            s.meta.type = slice_ty.get();
            auto g = with({s}); g.rodata.assign(32, uint8_t('A'));
            return g;
        };
        check(rt_rejects(f(0, 0, 16, 4), kFo),
              "RC-16: legacy StringDecrypt frame_off 0 / data_temp_off 0 / len 16 (x29/x30 overwrite) rejected");
        check(rt_rejects(f(0, 0, 16, 0), kFo),
              "RC-16: the same with dst 0 (the buffer write alone) rejected");
        check(rt_rejects(f(0, 0, 0, 0), kFo),
              "RC-16: legacy StringDecrypt frame_off 0, len 0 (emit_x64 throws on data_off >= 0) rejected");
        check(rt_accepts(f(-48, 0, 16, 4)), "RC-16 control: legacy StringDecrypt at -48, len 16 accepted");
        check(rt_accepts(f(0, -48, 8, 4)),
              "RC-16 control: StringDecrypt with data_temp_off -48 and slice slot 0 (emitter home) accepted");
        // RV-arm64loader-4: legacy form, len 8 at -16 with the save slot at
        // -8: emit_arm64 pins the 16-byte result over [-16, 0).
        check(rt_rejects(f(-16, 0, 8, 4), "save slot"),
              "RV-arm64loader-4: legacy StringDecrypt len 8 at -16 (16-byte arm64 pin over the save slot) rejected");
    }
    // ── RC-17: StructLitInit / ArrayLitInit always store at frame_off + field_off ──
    for (ThinOp op : {ThinOp::StructLitInit, ThinOp::ArrayLitInit}) {
        const std::string nm = op == ThinOp::StructLitInit ? "StructLitInit" : "ArrayLitInit";
        ThinInstr s; s.op = op; s.src1 = 2; s.meta.width = 8; s.meta.type = i64_ty.get();
        ThinInstr a = s; a.meta.frame_off = -8; a.meta.field_off = 8;
        ThinInstr b = s; b.meta.frame_off = 0; b.meta.field_off = 0;
        check(rt_rejects(with({a}), kFo), ("RC-17: " + nm + " i64 field at -8 + 8 = fp+0 rejected").c_str());
        check(rt_rejects(with({b}), kFo), ("RC-17: " + nm + " i64 field at 0 + 0 rejected").c_str());
        ThinInstr ok = s; ok.meta.frame_off = -48; ok.meta.field_off = 8;
        check(rt_accepts(with({ok})), ("RC-17 control: " + nm + " i64 field at -48 + 8 accepted").c_str());
    }
    // ── arg_frame_offs: only -1 is a sentinel ──
    {
        ThinInstr c; c.op = ThinOp::CallScript; c.dst = 4; c.ret_type = i64_ty.get(); c.meta.type = i64_ty.get();
        c.meta.slot = 0;
        ThinInstr z = c; z.args = {0}; z.arg_frame_offs = {0}; z.arg_types = {arr16_ty.get()};
        check(rt_rejects(with({z}), "arg_frame_off"),
              "RC-18 sibling: by-value aggregate argument at arg_frame_offs 0 (reads [fp+0]) rejected");
        ThinInstr ok = z; ok.arg_frame_offs = {-48};
        check(rt_accepts(with({ok})), "RC-18 control: by-value u8[16] argument at -48 accepted");
        ThinInstr pl = c; pl.args = {1}; pl.arg_frame_offs = {-1}; pl.arg_types = {i64_ty.get()};
        check(rt_accepts(with({pl})), "RC-18 control: plain VReg argument (arg_frame_offs -1) accepted");
        // AArch64 passes a >16-byte array by reference and the callee copies
        // its full size; a fixed-array RETURN is a hidden-pointer return
        // there (x8 = fp + afo0). Both are sized by the array now (8 before).
        ThinInstr big = z; big.arg_frame_offs = {-40}; big.arg_types = {arr64_ty.get()};
        check(rt_rejects(with({big}), "arg_frame_off"),
              "round 3b: u8[64] by-value argument at -40 (64-byte read reaches fp+24) rejected");
        ThinInstr ret = c; ret.dst = 0; ret.ret_type = arr64_ty.get(); ret.meta.type = arr64_ty.get();
        ret.args = {0}; ret.arg_frame_offs = {-40}; ret.arg_types = {arr64_ty.get()};
        check(rt_rejects(with({ret}), "arg_frame_off"),
              "round 3b: u8[64] hidden-pointer return destination at -40 rejected");
        ThinInstr rok = ret; rok.arg_frame_offs = {-112};
        check(rt_accepts(with({rok})), "round 3b control: u8[64] return destination at -112 accepted");
    }
    // ── returns_struct_by_ptr: the hidden pointer slot is always reloaded ──
    {
        auto f = base; own(f);
        f.frame.returns_struct_by_ptr = true; f.frame.struct_ret_ptr_offset = 0;
        check(rt_rejects(f, "struct_ret_ptr_offset"),
              "RC-18 sibling: returns_struct_by_ptr with struct_ret_ptr_offset 0 (x86 return reads [rbp+0]) rejected");
        auto ok = f; ok.frame.struct_ret_ptr_offset = -24;
        check(rt_accepts(ok), "RC-18 control: returns_struct_by_ptr with struct_ret_ptr_offset -24 accepted");
    }
    // ── genuine "no frame operand" sentinels stay accepted ──
    {
        ThinInstr k; k.op = ThinOp::ConstInt; k.dst = 4; k.imm.i = 9; k.meta.frame_off = 0;
        k.meta.width = 8; k.meta.type = i64_ty.get();
        ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 5; fa.meta.frame_off = 0;
        fa.meta.field_off = -48; fa.meta.type = i64_ty.get();
        check(rt_accepts(with({k})), "RC-18 control: register-only ConstInt (frame_off 0) accepted");
        check(rt_accepts(with({fa})), "RC-18 control: FieldAddr with no address spill (frame_off 0) accepted");
    }
}

// ─── Part 5f (FX25(b), round 3): lambda-typed IR is refused at serialize ───
// The canonical type codec has no lambda encoding: a lambda type (recorded
// signature, not a fn handle) serialized "successfully" and then failed to
// DESERIALIZE ("recorded signature requires function handle"), which made the
// whole `ember emit-em` v5 trial load fail and the entire module ship as raw
// v3 code. The serializer now refuses just that function, with a reason.
static void lambda_type_serialization() {
    auto lam = std::make_shared<Type>();
    lam->prim = Prim::I64; lam->is_lambda = true; lam->has_recorded_sig = true;
    lam->recorded_ret = std::make_shared<Type>(); lam->recorded_ret->prim = Prim::I64;
    auto f = build_hand_thinfn();
    f.owned_types.push_back(lam);
    ThinInstr k; k.op = ThinOp::ConstInt; k.dst = 4; k.imm.i = 0; k.meta.width = 8;
    k.meta.type = lam.get();
    f.blocks[0].instrs.push_back(k);
    std::vector<uint8_t> blob; std::string serr;
    bool ok = serialize_thin_function(f, blob, &serr);
    check(!ok && serr.find("lambda") != std::string::npos,
          "FX25b: a function holding a lambda-typed value is refused by the serializer (clear reason)");
    // A lambda type nested in a slice element / a fn-handle signature too.
    auto sl = std::make_shared<Type>(); sl->is_slice = true; sl->elem = lam;
    auto g = build_hand_thinfn();
    g.owned_types.push_back(sl);
    g.frame.params[0].ty = sl.get(); g.frame.params[0].nwords = 2; g.frame.params[0].off = -16;
    g.frame.frame_size = 32;
    blob.clear(); serr.clear();
    check(!serialize_thin_function(g, blob, &serr) && serr.find("lambda") != std::string::npos,
          "FX25b: a lambda nested in a param's slice element type is refused");
    // CX-25 (round 3b): the codec itself refuses a lambda type explicitly.
    // validate_canonical_type used to fail with the derived-flag error
    // "recorded signature requires function handle", and emit_type wrote the
    // unparseable bytes; now validation names the lambda and emit_type fails
    // the stream without writing.
    {
        std::string verr;
        check(!validate_canonical_type(*lam, &verr) && verr.find("lambda") != std::string::npos,
              "CX-25: validate_canonical_type rejects a lambda type, naming it");
        EmSignature sig; sig.ret = make_prim(Prim::I64); sig.params.push_back(*lam);
        verr.clear();
        check(!validate_signature(sig, &verr) && verr.find("lambda") != std::string::npos,
              "CX-25: validate_signature rejects a lambda-typed parameter, naming it");
        std::ostringstream os;
        emit_type(os, *lam);
        check(os.fail() && os.str().empty(), "CX-25: emit_type refuses a lambda type (failbit, no bytes)");
        std::ostringstream os2;
        emit_type(os2, make_prim(Prim::I64));
        check(!os2.fail() && !os2.str().empty(), "CX-25 control: emit_type still encodes an i64");
    }
    // Control: the plain function still serializes and round-trips.
    blob.clear(); serr.clear();
    auto h = build_hand_thinfn();
    bool sok = serialize_thin_function(h, blob, &serr);
    ThinFunction back; std::string derr;
    const uint8_t* cur = blob.data();
    check(sok && deserialize_thin_function(cur, blob.data() + blob.size(), h.name, h.slot, back, &derr),
          "FX25b control: a lambda-free function serializes and deserializes");
}

// ─── Part 5b: zero-frame param/struct-ret bounds + GC frame-plan fields ───
//
// (1) frame_plan_span_ok skipped its low-end bound when frame_size == 0, so a
//     param spill (or the struct-ret pointer spill) at an arbitrarily negative
//     offset passed validation and emit_param_spills wrote a caller-controlled
//     argument register far below rsp. Params/struct-ret must lie inside
//     [-frame_size, 0) — with no frame there is nowhere to spill.
// (2) The blob-v3 GC frame-plan fields (gc_rec_off / gc_rec_base_off /
//     gc_rec_map_off / gc_ptr_frame_offs) were deserialized but never
//     validated; the prologue stores the GC record words at [rbp+off] and the
//     collector touches [frame_base+gc_ptr_frame_offs[i]]. Each is an 8-byte
//     rbp-relative access that must lie inside the frame.
static bool frame_plan_zero_frame_and_gc() {
    auto base = build_hand_thinfn();  // frame_size 16, param x at -16
    // frame_size=0 + param at -16 (outside the empty frame) -> rejected.
    {
        auto bad = base;
        bad.frame.frame_size = 0;
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
    }
    // The auditor's PoC: frame_size=0 + a huge negative param offset.
    {
        auto bad = base;
        bad.frame.frame_size = 0;
        bad.frame.params[0].off = -0x7FFFFFF0;
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("param") == std::string::npos) return false;
    }
    // struct_ret_ptr_offset with frame_size=0 -> rejected.
    {
        auto bad = base;
        bad.frame.params.clear();
        bad.frame.frame_size = 0;
        bad.frame.returns_struct_by_ptr = true;
        bad.frame.struct_ret_ptr_offset = -0x100000;
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("struct_ret_ptr_offset") == std::string::npos) return false;
    }
    // struct_ret_ptr_offset below a non-zero frame -> rejected.
    {
        auto bad = base;
        bad.frame.returns_struct_by_ptr = true;
        bad.frame.struct_ret_ptr_offset = -1024;  // frame is 16 bytes
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("struct_ret_ptr_offset") == std::string::npos) return false;
    }
    // A legitimate GC plan (record region + one GC slot inside a 48-byte frame).
    auto gc_good = base;
    gc_good.frame.frame_size = 48;
    gc_good.frame.gc_rec_off = -32;
    gc_good.frame.gc_rec_base_off = -24;
    gc_good.frame.gc_rec_map_off = -16;
    gc_good.frame.gc_ptr_frame_offs = {-40};
    gc_good.frame.params[0].off = -48;
    {
        std::string verr;
        if (!validate_thin_function(gc_good, &verr)) {
            std::printf("    gc_good rejected: %s\n", verr.c_str());
            return false;
        }
    }
    // gc_rec_off pointing at the return address -> rejected.
    {
        auto bad = gc_good;
        bad.frame.gc_rec_off = 8;
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("gc_rec_off") == std::string::npos) return false;
    }
    // gc_rec_base_off / gc_rec_map_off out of frame -> rejected.
    {
        auto bad = gc_good;
        bad.frame.gc_rec_base_off = -4;  // span [-4,+4) reaches saved rbp
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("gc_rec_base_off") == std::string::npos) return false;
    }
    {
        auto bad = gc_good;
        bad.frame.gc_rec_map_off = -100000;  // far below the 48-byte frame
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("gc_rec_map_off") == std::string::npos) return false;
    }
    // gc_ptr_frame_offs entry out of frame -> rejected (also with no record).
    {
        auto bad = gc_good;
        bad.frame.gc_ptr_frame_offs.push_back(16);
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("gc_ptr_frame_off") == std::string::npos) return false;
    }
    {
        auto bad = base;
        bad.frame.gc_ptr_frame_offs = {-0x200000};
        std::string verr;
        if (validate_thin_function(bad, &verr)) return false;
        if (verr.find("gc_ptr_frame_off") == std::string::npos) return false;
    }
    return true;
}

// ─── Part 13 (F119 / K2 loader side): globals-relative displacement checks ───
//
// validate_thin_function(…, global_size) bounds every globals-relative access
// against the module's real globals block: LoadGlobal / StoreGlobal (addend +
// access span), and CopyBytes / IndexAddr / MakeSlice with base_kind ==
// GlobalsBase. The JIT-side default (IR_GLOBALS_UNCHECKED) skips the check.
static bool global_displacement_validation() {
    bool all = true;
    auto expect = [&](bool cond, const char* what) {
        std::printf("    [%s] %s\n", cond ? "PASS" : "FAIL", what);
        if (!cond) all = false;
    };
    auto mk_type = [](ThinFunction& f, auto init) {
        auto t = std::make_shared<Type>();
        init(*t);
        const Type* raw = t.get();
        f.owned_types.push_back(std::move(t));
        return raw;
    };
    auto with = [&](ThinInstr in) {
        auto f = build_hand_thinfn();
        f.blocks[0].instrs.insert(f.blocks[0].instrs.begin(), in);
        return f;
    };
    auto ok = [](const ThinFunction& f, uint64_t gsize) {
        std::string verr;
        return validate_thin_function(f, &verr, 0, 0, nullptr, false, gsize);
    };
    auto global_op = [](ThinOp op, uint32_t addend, int32_t width) {
        ThinInstr in;
        in.op = op;
        if (op == ThinOp::LoadGlobal) in.dst = 2; else in.src1 = 2;
        in.meta.base_kind = AbsFixup::GlobalsBase;
        in.meta.addend = addend;
        in.meta.width = width;
        return in;
    };
    // LoadGlobal / StoreGlobal (int, meta.type set on the hand fn below).
    {
        auto f = with(global_op(ThinOp::LoadGlobal, 0, 8));
        const Type* i64 = mk_type(f, [](Type& t) { t.prim = Prim::I64; });
        f.blocks[0].instrs[0].meta.type = i64;
        expect(ok(f, 8), "LoadGlobal i64 @0 in an 8-byte block accepted");
        expect(ok(f, IR_GLOBALS_UNCHECKED), "JIT-side default (unchecked) accepts");
        f.blocks[0].instrs[0].meta.addend = 8;
        expect(!ok(f, 8), "LoadGlobal i64 @8 (== global_size) rejected");
        expect(ok(f, IR_GLOBALS_UNCHECKED), "same IR still passes the unchecked JIT-side verifier");
        f.blocks[0].instrs[0].meta.addend = 1;
        expect(!ok(f, 8), "LoadGlobal i64 @1 (8-byte read straddles the end) rejected");
        f.blocks[0].instrs[0].meta.addend = 0x80000000u;
        expect(!ok(f, 0x80000010ull), "LoadGlobal addend 0x80000000 (int32-negative) rejected");
        f.blocks[0].instrs[0].meta.addend = 0;
        expect(!ok(f, 0), "LoadGlobal with global_size == 0 rejected");
        f.blocks[0].instrs[0].meta.addend = 4;
        f.blocks[0].instrs[0].meta.width = 4;
        expect(ok(f, 8), "narrow (width 4) LoadGlobal @4 in an 8-byte block accepted");
    }
    {
        auto f = with(global_op(ThinOp::LoadGlobal, 4, 0));
        const Type* f32 = mk_type(f, [](Type& t) { t.prim = Prim::F32; });
        f.blocks[0].instrs[0].meta.type = f32;
        expect(ok(f, 8), "LoadGlobal f32 @4 in an 8-byte block accepted (4-byte span)");
        const Type* f64 = mk_type(f, [](Type& t) { t.prim = Prim::F64; });
        f.blocks[0].instrs[0].meta.type = f64;
        expect(!ok(f, 8), "LoadGlobal f64 @4 in an 8-byte block rejected (8-byte span)");
    }
    {
        auto f = with(global_op(ThinOp::StoreGlobal, 0, 8));
        // RC42 (K2-STOREGLOBAL-NULLTYPE): an untyped StoreGlobal is rejected
        // whatever its span (its width / slice rebase would be inferred from
        // the source VReg). It used to be admitted with a 16-byte span.
        expect(!ok(f, 8), "StoreGlobal with no meta.type @0 of 8 rejected");
        expect(!ok(f, 16), "StoreGlobal with no meta.type @0 of 16 rejected (RC42: untyped global store)");
        expect(!ok(f, 4096), "StoreGlobal with no meta.type in a 4 KiB block rejected (RC42)");
        expect(ok(f, IR_GLOBALS_UNCHECKED), "untyped StoreGlobal: JIT-side verifier unchanged (the emitters refuse it)");
        {
            const Type* i64 = mk_type(f, [](Type& t) { t.prim = Prim::I64; });
            f.blocks[0].instrs[0].meta.type = i64;
            expect(ok(f, 8), "typed i64 StoreGlobal @0 of 8 accepted");
            f.blocks[0].instrs[0].meta.type = nullptr;
        }
        const Type* sl = mk_type(f, [](Type& t) { t.is_slice = true; t.elem = std::make_shared<Type>(); t.elem->prim = Prim::I64; });
        f.blocks[0].instrs[0].meta.type = sl;
        expect(!ok(f, 8), "slice StoreGlobal @0 of an 8-byte block rejected (16-byte span)");
        expect(ok(f, 16), "slice StoreGlobal @0 of a 16-byte block accepted");
    }
    // CopyBytes with a globals side.
    {
        ThinInstr cb;
        cb.op = ThinOp::CopyBytes;
        cb.meta.base_kind = AbsFixup::GlobalsBase;
        cb.src1 = 1;              // dst == 0 && src1 != 0 -> DEST is global
        cb.meta.frame_off = 0;    // global dest offset
        cb.meta.field_off = -16;  // rbp-relative source (in the 16-byte frame)
        cb.meta.len = 8;
        auto f = with(cb);
        expect(ok(f, 8), "CopyBytes frame->global [0,8) of 8 accepted");
        f.blocks[0].instrs[0].meta.frame_off = 4;
        expect(!ok(f, 8), "CopyBytes frame->global [4,12) of 8 rejected");
        f.blocks[0].instrs[0].meta.frame_off = -8;
        expect(!ok(f, 64), "CopyBytes frame->global at a negative global offset rejected");
        cb.src1 = 0;              // dst == 0 && src1 == 0 -> SOURCE is global
        cb.meta.frame_off = -16;  // rbp-relative dest
        cb.meta.field_off = 8;    // global source offset
        auto g = with(cb);
        expect(!ok(g, 8), "CopyBytes global->frame [8,16) of 8 rejected");
        expect(ok(g, 16), "CopyBytes global->frame [8,16) of 16 accepted");
        g.blocks[0].instrs[0].meta.len = -1;
        expect(!ok(g, 16), "CopyBytes with a globals side and negative len rejected");
    }
    // IndexAddr / MakeSlice over a global fixed array.
    {
        ThinInstr ia;
        ia.op = ThinOp::IndexAddr;
        ia.dst = 2; ia.src2 = 1;
        ia.meta.base_kind = AbsFixup::GlobalsBase;
        ia.meta.addend = 0; ia.meta.width = 8;
        auto f = with(ia);
        expect(ok(f, 8), "IndexAddr globals base @0 accepted");
        f.blocks[0].instrs[0].meta.addend = 8;
        expect(!ok(f, 8), "IndexAddr globals base @global_size rejected");
        f.blocks[0].instrs[0].meta.addend = 0xFFFFFFF0u;
        expect(!ok(f, 64), "IndexAddr globals base 0xfffffff0 (int32 -16) rejected");
    }
    {
        ThinInstr ms;
        ms.op = ThinOp::MakeSlice;
        ms.dst = 2;
        ms.meta.base_kind = AbsFixup::GlobalsBase;
        ms.meta.addend = 0; ms.meta.len = 1; ms.meta.width = 8;
        auto f = with(ms);
        const Type* sl = mk_type(f, [](Type& t) { t.is_slice = true; t.elem = std::make_shared<Type>(); t.elem->prim = Prim::I64; });
        f.blocks[0].instrs[0].meta.type = sl;
        expect(ok(f, 8), "MakeSlice over globals [0, 1 x i64) of 8 accepted");
        f.blocks[0].instrs[0].meta.len = 2;
        expect(!ok(f, 8), "MakeSlice over globals [0, 2 x i64) of 8 rejected");
        f.blocks[0].instrs[0].meta.len = -1;
        expect(!ok(f, 8), "MakeSlice over globals with negative len rejected");
    }
    return all;
}

// ─── Part 5d: catch landing pads (R7) + IndexAddr stride (R5) ───
//
// A TryCatch's meta.slot must name a block whose FIRST instruction is
// CatchEntry, and no Jmp/Branch may enter such a landing block (it is reached
// only by a throw's longjmp). IndexAddr's meta.width is an element stride
// (16 for an array of slices, a struct's size), not a load width.
static ThinFunction build_try_thinfn() {
    // b0: TryCatch(slot=1) ; CatchCleanup(1) ; Jmp b2
    // b1: CatchEntry ; Jmp b2          (the landing pad)
    // b2: Return
    ThinFunction thf;
    thf.name = "tc";
    thf.slot = 0;
    thf.frame.frame_size = 32;
    thf.frame.rbx_save_offset = -8;
    thf.frame.next_local_off = 16;
    ThinBlock b0; b0.id = 0;
    ThinInstr tc; tc.op = ThinOp::TryCatch; tc.meta.slot = 1; tc.meta.frame_off = -16; tc.meta.width = 8;
    b0.instrs.push_back(tc);
    ThinInstr cc; cc.op = ThinOp::CatchCleanup; cc.imm.i = 1; cc.meta.width = 8;
    b0.instrs.push_back(cc);
    b0.term.kind = TermKind::Jmp; b0.term.target = 2;
    ThinBlock b1; b1.id = 1;
    ThinInstr ce; ce.op = ThinOp::CatchEntry; ce.meta.frame_off = -16; ce.meta.width = 8;
    b1.instrs.push_back(ce);
    b1.term.kind = TermKind::Jmp; b1.term.target = 2;
    ThinBlock b2; b2.id = 2;
    b2.term.kind = TermKind::Return; b2.term.ret = 0;
    thf.blocks.push_back(std::move(b0));
    thf.blocks.push_back(std::move(b1));
    thf.blocks.push_back(std::move(b2));
    return thf;
}

static bool catch_landing_and_stride_validation() {
    bool all = true;
    auto expect = [&](bool cond, const char* what) {
        std::printf("    [%s] %s\n", cond ? "PASS" : "FAIL", what);
        if (!cond) all = false;
    };
    auto ok = [](const ThinFunction& f) { std::string e; return validate_thin_function(f, &e); };
    {
        auto f = build_try_thinfn();
        expect(ok(f), "(control) TryCatch -> CatchEntry landing block accepted");
        expect(verify_thin_function_for_codegen(f, nullptr), "(control) codegen verifier accepts it too");
    }
    {
        auto f = build_try_thinfn();
        f.blocks[0].instrs[0].meta.slot = 2;  // b2 does not start with CatchEntry
        expect(!ok(f), "TryCatch naming a block without a leading CatchEntry rejected");
    }
    {
        auto f = build_try_thinfn();
        ThinInstr z; z.op = ThinOp::ConstInt; z.dst = 1; z.meta.width = 8;
        f.blocks[1].instrs.insert(f.blocks[1].instrs.begin(), z);  // CatchEntry no longer first
        expect(!ok(f), "landing block whose CatchEntry is not the first instruction rejected");
    }
    {
        auto f = build_try_thinfn();
        f.blocks[0].term.target = 1;  // normal control flow into the landing pad
        expect(!ok(f), "Jmp into a catch landing block rejected");
    }
    {
        auto f = build_try_thinfn();
        ThinInstr c; c.op = ThinOp::ConstBool; c.dst = 1; c.imm.i = 1; c.meta.width = 1;
        f.blocks[2].instrs.push_back(c);
        f.blocks[2].term.kind = TermKind::Branch; f.blocks[2].term.cond = 1;
        f.blocks[2].term.target = 2; f.blocks[2].term.false_target = 1;
        expect(!ok(f), "Branch (false edge) into a catch landing block rejected");
    }
    // R5: IndexAddr strides survive a serialize/deserialize round trip.
    auto stride_roundtrip = [](int32_t width) {
        auto f = build_hand_thinfn();
        ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 2; ia.src1 = 1; ia.src2 = 1; ia.meta.width = width;
        f.blocks[0].instrs.insert(f.blocks[0].instrs.begin(), ia);
        std::vector<uint8_t> blob; std::string e;
        if (!serialize_thin_function(f, blob, &e)) return false;
        ThinFunction g; const uint8_t* cur = blob.data();
        return deserialize_thin_function(cur, blob.data() + blob.size(), f.name, f.slot, g, &e) &&
               cur == blob.data() + blob.size() && g.blocks[0].instrs[0].meta.width == width;
    };
    expect(stride_roundtrip(16), "IndexAddr stride 16 (array of slices / 16-byte structs) deserializes");
    expect(stride_roundtrip(12), "IndexAddr stride 12 (12-byte struct elements) deserializes");
    expect(stride_roundtrip(1 << 24), "IndexAddr stride 2^24 (cap) deserializes");
    expect(!stride_roundtrip((1 << 24) + 1), "IndexAddr stride beyond 2^24 rejected");
    expect(!stride_roundtrip(-8), "negative IndexAddr stride rejected");
    {
        // A non-IndexAddr op keeps the 0/1/2/4/8 width rule.
        auto f = build_hand_thinfn();
        f.blocks[0].instrs[0].meta.width = 16;  // ConstInt
        std::vector<uint8_t> blob; std::string e;
        bool ser = serialize_thin_function(f, blob, &e);
        ThinFunction g; const uint8_t* cur = blob.data();
        expect(ser && !deserialize_thin_function(cur, blob.data() + blob.size(), f.name, f.slot, g, &e),
               "ConstInt with meta.width 16 still rejected");
    }
    return all;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== thin_ir_ser_test: Stage B c1b IR serializer ===\n");

    // Part 1: hand-built round-trip.
    std::printf("Part 1: hand-built ThinFunction round-trip\n");
    {
        auto thf = build_hand_thinfn();
        std::vector<uint8_t> blob;
        std::string serr;
        check(serialize_thin_function(thf, blob, &serr), "serialize hand-built");
        check(!blob.empty(), "blob non-empty");

        ThinFunction thf2;
        const uint8_t* cur = blob.data();
        const uint8_t* end = blob.data() + blob.size();
        std::string derr;
        check(deserialize_thin_function(cur, end, thf.name, thf.slot, thf2, &derr),
              "deserialize hand-built");
        check(cur == end, "deserialize consumed full blob");
        std::string verr;
        check(validate_thin_function(thf2, &verr), "validate hand-built");
        check(thinfn_equal(thf, thf2), "structural equality (hand-built round-trip)");
    }

    // Part 2: real lowered round-trip.
    std::printf("Part 2: real lowered ThinFunction round-trip (fib)\n");
    check(lowered_roundtrip(), "lowered serialize+deserialize+validate+re-emit+execute (fib(10)==55)");

    // Part 3: malformed rejection.
    std::printf("Part 3: malformed-blob rejection\n");
    check(malformed_rejection(), "all malformed blobs rejected (bad magic, truncated, bad ThinOp, bad target, no terminator, empty)");

    // Part 4: validation edge cases (the audit-found checks).
    std::printf("Part 4: validation edge cases (C1/C2/P2/P3/P4/P7 + Finding C frame-plan full-span)\n");
    check(validation_edge_cases(), "all validation edge cases rejected (bad block.id, empty native_name, rodata OOB, slot OOB, mod_id OOB, bad cmp, bad frame_size, bad rbx_save_offset, VReg exceeds declared bound, negative len rodata, negative len BoundsCheck, frame_off OOB, Finding C frame-plan offsets [param.off=+8, struct_ret_ptr=+8, slice span reaches rbp, rbx span reaches rbp, inflated nwords, below-frame off], X1 CallCrossModule slot vs target dispatch size [valid slot accepted, slot>=target_count rejected, 9999 vs 1-slot rejected, 0-slot target rejected, negative slot rejected, no-counts fail-closed])");

    // Part 5: instr-level frame_off full-span + arg_frame_offs + data_temp_off
    // + computed-address distinction (the Finding C residual: per-instruction
    // rbp-relative full-span validation c1 deferred as out-of-scope).
    std::printf("Part 5: instr frame_off full-span + arg_frame_offs + data_temp_off + computed-address distinction\n");
    check(frame_span_arg_validation(), "instr full-span / arg_frame_offs / data_temp_off / computed-address validation (slice 16B, F32 4B, int 8B, copy/string len, StringDecrypt data+result, struct-by-value afo, struct-return dest, StoreAddr/LoadFrame/StoreFrame computed distinction, legitimate boundary controls accepted)");

    // Part 5b: frame-plan param/struct-ret offsets are bounded even when
    // frame_size == 0, and the v3 precise-GC frame-plan fields are validated.
    std::printf("Part 5b: zero-frame param/struct-ret bound + GC frame-plan field validation\n");
    check(frame_plan_zero_frame_and_gc(), "frame_size=0 param/struct-ret spills rejected; gc_rec_*/gc_ptr_frame_offs out-of-frame rejected; in-frame GC plan accepted");

    // Part 5e (RC51 / RX2, round 3): the rbx/x20 save slot is bounded for a
    // frameless leaf and no modelled frame access may overlap it.
    std::printf("Part 5e: rbx/x20 save slot bound + no frame access overlapping it (RC51)\n");
    save_slot_validation();
    std::printf("Part 5e repair: frame spans follow what the emitters store (R3-1 / R3-2)\n");
    save_slot_emit_span_repair();

    // Part 5g (round 3b, RC-16 / RC-17 / RC-18): offset 0 is the saved frame
    // pointer, never a frame access; only genuine optional homes keep it as
    // a "no frame operand" sentinel.
    std::printf("Part 5g: frame offset 0 is not a frame access (RC-16 / RC-17 / RC-18)\n");
    frame_offset_zero_validation();

    // Part 5f (FX25(b), round 3): lambda-typed IR is refused at serialize time.
    std::printf("Part 5f: lambda-typed values are refused by the serializer (FX25b)\n");
    lambda_type_serialization();

    // Part 5c (F119 / K2 loader side): globals-relative displacements are
    // range-checked against the module's globals block.
    std::printf("Part 5c: globals-relative displacement validation (F119)\n");
    check(global_displacement_validation(), "LoadGlobal/StoreGlobal/CopyBytes/IndexAddr/MakeSlice globals displacements bounded by global_size");

    // Part 5d (R7 / R5): catch landing pads + IndexAddr element strides.
    std::printf("Part 5d: catch landing-pad validation (R7) + IndexAddr stride (R5)\n");
    check(catch_landing_and_stride_validation(), "TryCatch must name a CatchEntry-first block, no Jmp/Branch into a landing pad; IndexAddr strides 0..2^24");

    // Part 6: ir_blob v2 round-trips meta.data_temp_off (the StringDecrypt
    // decrypted-data buffer offset). Pre-v2 this field was NOT serialized, so a
    // round-trip silently zeroed it. This pins that the v2 blob carries it.
    std::printf("Part 6: ir_blob v2 round-trips meta.data_temp_off\n");
    {
        ThinFunction thf;
        thf.name = "strdec";
        thf.slot = 1;
        thf.frame.frame_size = 32;
        // RC51 (round 3): the rbx/x20 save slot must not share a word with
        // the 16-byte slice result at [-16, 0); keep it at [-24, -16).
        thf.frame.rbx_save_offset = -24;
        thf.frame.next_local_off = 32;
        ThinBlock blk0;
        blk0.id = 0;
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.dst = 1;
        sd.imm.i = 0;
        sd.meta.frame_off = -16;    // slice RESULT slot ({ptr,len})
        sd.meta.data_temp_off = -32;  // decrypted-data buffer (the field under test)
        sd.meta.len = 4;
        sd.meta.addend = 0;
        sd.meta.width = 8;
        // rodata backs the encrypted bytes; addend+len must be in bounds.
        thf.rodata.assign(4, 0xAA);
        blk0.instrs.push_back(sd);
        blk0.term.kind = TermKind::Return;
        blk0.term.ret = 1;
        thf.blocks.push_back(std::move(blk0));
        thf.declared_max_vreg = 2;
        std::string serr;
        std::vector<uint8_t> blob;
        check(serialize_thin_function(thf, blob, &serr), "serialize StringDecrypt (v2)");
        ThinFunction thf2;
        const uint8_t* cur = blob.data();
        const uint8_t* end = blob.data() + blob.size();
        std::string derr;
        check(deserialize_thin_function(cur, end, thf.name, thf.slot, thf2, &derr),
              "deserialize StringDecrypt (v2)");
        check(cur == end, "v2 blob fully consumed");
        std::string verr;
        check(validate_thin_function(thf2, &verr), "validate StringDecrypt (v2)");
        check(!thf2.blocks.empty() &&
              thf2.blocks[0].instrs[0].meta.data_temp_off == -32,
              "data_temp_off round-trips (-32 preserved)");
        check(thf2.blocks[0].instrs[0].meta.frame_off == -16,
              "frame_off still round-trips alongside data_temp_off");
        check(thinfn_equal(thf, thf2), "structural equality (v2 data_temp_off round-trip)");
    }

    // ─── Part 7: StringDecrypt with distinct data_temp_off and frame_off ───
    //
    // Build a hand-constructed ThinFunction that has a StringDecrypt with
    // DISTINCT data_temp_off and frame_off, serialize/deserialize/validate it,
    // then emit and EXECUTE it to verify the decrypted runtime result. This
    // proves the v2 blob carries both offsets correctly and the emitted code
    // decrypts into the right buffer.
    //
    // Function layout:
    //   rodata: 8 bytes encrypted (plaintext "HelloHi\0" XOR 0x41)
    //   block 0: StringDecrypt v1, key=0x41, data_temp_off=-32, frame_off=-16,
    //            len=8, addend=0
    //   block 0: LoadFrame v2 from data_temp_off=-32 (reads first 8 bytes)
    //   return v2
    //
    // At runtime, the XOR decrypt restores "HelloHi\0"; LoadFrame reads the
    // first 8 bytes as a little-endian i64, which should equal
    //   'H' | ('e'<<8) | ('l'<<16) | ('l'<<24) | ('o'<<32) | ('H'<<40) | ('i'<<48) | ('\0'<<56)
    std::printf("Part 7: StringDecrypt distinct data_temp_off + frame_off round-trip + execution\n");
    {
        // Plaintext: "HelloHi\0"
        const uint8_t plaintext[] = {'H','e','l','l','o','H','i',0};
        const uint8_t key = 0x41;
        uint8_t encrypted[8];
        for (int i = 0; i < 8; ++i) encrypted[i] = plaintext[i] ^ key;
        // Expected little-endian i64 of plaintext.
        int64_t expected = 0;
        std::memcpy(&expected, plaintext, 8);

        ThinFunction thf;
        thf.name = "strdec_exec";
        thf.slot = 1;
        thf.frame.frame_size = 48;
        thf.frame.rbx_save_offset = -8;
        thf.frame.next_local_off = 48;
        thf.rodata.assign(encrypted, encrypted + 8);

        // Slice type for the StringDecrypt result (slices carry Prim::Void;
        // the element type is in `elem`).
        auto slice_ty = std::make_shared<Type>();
        slice_ty->is_slice = true;
        slice_ty->prim = Prim::Void;
        auto u8_elem = std::make_shared<Type>();
        u8_elem->prim = Prim::U8;
        slice_ty->elem = u8_elem;  // shared_ptr copy (kept alive by slice_ty)
        thf.ret_type = nullptr;  // returns i64, not slice
        auto i64_ty = std::make_shared<Type>();
        i64_ty->prim = Prim::I64;
        thf.ret_type = i64_ty.get();
        thf.owned_types.push_back(std::move(i64_ty));

        ThinBlock blk0;
        blk0.id = 0;

        // v1 = StringDecrypt: decrypts 8 bytes into data_temp_off=-40,
        // slice result slot at frame_off=-24.
        //
        // Frame layout (the slice result's LEN word lives at frame_off+8; it
        // must NOT collide with the rbx save slot at -8, and the 16-byte slice
        // slot must not overlap the 8-byte data buffer). With frame_off=-24 the
        // slice spans [-24,-8) (ptr@-24, len@-16) and rbx is at [-8,0) — adjacent,
        // no overlap. The data buffer at -40 spans [-40,-32) — distinct from
        // the slice. frame_size=48 covers [-48,0).
        ThinInstr sd;
        sd.op = ThinOp::StringDecrypt;
        sd.dst = 1;
        sd.imm.i = key;
        sd.meta.frame_off = -24;       // slice RESULT slot {ptr,len}
        sd.meta.data_temp_off = -40;   // decrypted-data buffer (DISTINCT from frame_off)
        sd.meta.len = 8;
        sd.meta.addend = 0;
        sd.meta.width = 8;
        sd.meta.base_kind = AbsFixup::FunctionRodataBase;
        sd.meta.type = slice_ty.get();
        blk0.instrs.push_back(sd);

        // v2 = LoadFrame from data_temp_off=-40: reads first 8 bytes of
        // decrypted data as an i64.
        ThinInstr lf;
        lf.op = ThinOp::LoadFrame;
        lf.dst = 2;
        lf.src1 = 0;  // rbp-relative
        lf.meta.frame_off = -40;  // read from the decrypted-data buffer
        lf.meta.width = 8;
        lf.meta.type = thf.ret_type;
        blk0.instrs.push_back(lf);

        blk0.term.kind = TermKind::Return;
        blk0.term.ret = 2;
        thf.blocks.push_back(std::move(blk0));
        thf.declared_max_vreg = 3;
        thf.owned_types.push_back(std::move(slice_ty));  // owns u8_elem via elem

        // Serialize.
        std::vector<uint8_t> blob;
        std::string serr;
        check(serialize_thin_function(thf, blob, &serr), "P7: serialize StringDecrypt (distinct offsets)");

        // Deserialize.
        ThinFunction thf2;
        const uint8_t* cur = blob.data();
        const uint8_t* end = blob.data() + blob.size();
        std::string derr;
        check(deserialize_thin_function(cur, end, thf.name, thf.slot, thf2, &derr),
              "P7: deserialize StringDecrypt (distinct offsets)");
        check(cur == end, "P7: v2 blob fully consumed");

        // Assert both offsets survive.
        check(!thf2.blocks.empty() &&
              thf2.blocks[0].instrs[0].meta.data_temp_off == -40,
              "P7: data_temp_off survives (-40)");
        check(thf2.blocks[0].instrs[0].meta.frame_off == -24,
              "P7: frame_off survives (-24, distinct from data_temp_off)");

        // Validate.
        std::string verr;
        check(validate_thin_function(thf2, &verr), "P7: validate StringDecrypt (distinct offsets)");

        // Structural equality (both offsets preserved).
        check(thinfn_equal(thf, thf2), "P7: structural equality (distinct offsets round-trip)");

        // ── Direct execution: emit the deserialized v2 IR, finalize it, call
        //    it, and assert the decrypted runtime result. The function XOR-
        //    decrypts 8 rodata bytes (key 0x41) into the data_temp_off=-32
        //    buffer, then LoadFrame reads those 8 decrypted bytes as an i64.
        //    The expected return is the little-endian i64 of "HelloHi\0".
        //    This is the required hand-built StringDecrypt emit/execute/
        //    decrypted-result assertion: it proves the v2 blob carries both
        //    offsets to the emitter and the emitted XOR loop writes the
        //    decrypted bytes to the DATA buffer (data_temp_off), not the slice
        //    result slot (frame_off).
        CodeGenCtx ctx;
        ctx.globals_base = 0;
        ctx.dispatch_base = 0;
        ctx.enable_ir_backend = true;
        ctx.use_context_reg = false;
        // ARM64 uses emit_arm64 (plan_MACOS_ARM64.md Phase 7); x86 uses emit_x64.
#if defined(__aarch64__) || defined(_M_ARM64)
        CompiledFn cf = emit_arm64(thf2, ctx);
#else
        CompiledFn cf = emit_x64(thf2, ctx);
#endif
        check(!cf.bytes.empty(), "P7: re-emit produced bytes");
        check(finalize(cf), "P7: finalize ok");
        check(cf.entry != nullptr, "P7: finalized entry non-null");
        int64_t got = call_i64_i64(cf.entry);
        char p7buf[128];
        std::snprintf(p7buf, sizeof(p7buf), "P7: executed decrypted result (%lld == %lld)",
                      (long long)got, (long long)expected);
        check(got == expected, p7buf);
        if (cf.exec) free_executable(cf.exec);
    }

    // ─── Part 8: writer emits the current IR_BLOB_VERSION ───
    // The current serializer must write IR_BLOB_VERSION (= 3 since the
    // precise-GC frame-plan fields were added in v3).
    std::printf("Part 8: writer emits current IR_BLOB_VERSION\n");
    {
        auto thf = build_hand_thinfn();
        std::vector<uint8_t> blob;
        std::string err;
        check(serialize_thin_function(thf, blob, &err), "P8: serialize");
        // Header: u32 magic (offset 0) + u16 version (offset 4)
        check(blob.size() >= 6, "P8: blob has header");
        uint16_t ver = uint16_t(blob[4]) | (uint16_t(blob[5]) << 8);
        check(ver == IR_BLOB_VERSION, "P8: blob version == IR_BLOB_VERSION");
    }

    // ─── Part 9: valid legacy v1 blobs still decode with data_temp_off = 0 ───
    //
    // Build a v1 blob manually (the v1 layout has 6×i32 in the meta block
    // instead of v2's 7×i32 — the 7th field, data_temp_off, was added in v2).
    // Deserialize it and verify data_temp_off defaults to 0 for all instructions,
    // including non-StringDecrypt ones (for which 0 is the correct default).
    std::printf("Part 9: valid legacy v1 blobs decode with data_temp_off = 0\n");
    {
        // Build a valid v2 blob from the hand-built function, then reconstruct
        // a v1 blob by stripping the data_temp_off field from each instruction's
        // meta block and setting the version to 1.
        auto thf = build_hand_thinfn();
        std::vector<uint8_t> v2_blob;
        std::string err;
        check(serialize_thin_function(thf, v2_blob, &err), "P9: serialize v2");

        // The v1 layout is identical to v2 except:
        //   - version field = 1 (instead of 2)
        //   - each instruction's meta block has 6 i32s (frame_off, width, len,
        //     slot, mod_id, field_off) instead of 7 (no data_temp_off)
        //
        // Rather than manually constructing a v1 blob byte-by-byte (fragile),
        // we build one from the v2 blob by removing the data_temp_off i32 from
        // each instruction's meta block. This is complex, so instead we build a
        // minimal v1 blob manually for a simple one-instruction function.
        //
        // Minimal v1 function: add_one from Part 1 but with v1 layout.
        // We'll build the blob manually following the v1 format.
        //
        // Actually, the simplest approach: build a minimal v2 blob that has
        // NO StringDecrypt instructions, then reconstruct it as v1. Non-StringDecrypt
        // instructions all have data_temp_off = 0 in v2, so the v1 interpretation
        // (data_temp_off defaults to 0) is always safe for those.
        //
        // Build a tiny v1 blob manually. Header: magic + version=1 + slot=3 +
        // max_vreg=4 + num_blocks=1 + has_ret_type=0. Frame: 5×i32 +
        // returns_struct_by_ptr=0 + num_params=0 + num_native_fixup_names=0.
        // Rodata: rodata_len=0. Block: block_id=0 + num_instrs=1 +
        // one ConstInt(dst=2, imm=1, width=8) with v1 meta (6×i32) +
        // terminator Return ret=3.
        //
        // v1 meta layout per instruction:
        //   frame_off:i32, width:i32, len:i32, slot:i32, mod_id:i32, field_off:i32
        //   base_kind:u8, addend:u32, native_name_len:u16, [name bytes]
        //   has_type:u8, [type], cmp:u8, is_unsigned:u8, is_f32:u8, trap_reason:u8
        //   num_args:u8, args..., num_afo:u8, afo..., num_at:u8, at..., has_ret:u8, [ret_type]
        //   loc_line:u32, loc_col:u32

        // Build a v1 blob for a simple function with one ConstInt(1) + Return.
        std::vector<uint8_t> v1;
        // Header
        put_u32(v1, IR_BLOB_MAGIC);  // magic
        put_u16(v1, 1);               // version = 1
        put_i32(v1, 3);               // slot
        put_u32(v1, 4);               // max_vreg
        put_u16(v1, 1);               // num_blocks
        put_u8(v1, 0);                // has_ret_type = 0
        // Frame plan
        put_i32(v1, 16);              // frame_size
        put_i32(v1, -8);              // rbx_save_offset
        put_i32(v1, 0);               // struct_ret_ptr_offset
        put_i32(v1, 0);               // arg_temps_base
        put_i32(v1, 8);               // next_local_off
        put_u8(v1, 0);               // returns_struct_by_ptr
        put_u16(v1, 0);               // num_params
        put_u16(v1, 0);               // num_native_fixup_names
        // Rodata
        put_u32(v1, 0);               // rodata_len = 0
        // Block 0
        put_u32(v1, 0);               // block_id
        put_u16(v1, 1);               // num_instrs
        // Instruction 0: ConstInt(1) dst=2
        put_u16(v1, 0);               // op = ConstInt
        put_u32(v1, 2);               // dst
        put_u32(v1, 0);               // src1
        put_u32(v1, 0);               // src2
        put_i64(v1, 1);              // imm_i
        put_f64(v1, 0.0);            // imm_f
        // v1 meta: 6 i32s (no data_temp_off)
        put_i32(v1, 0);               // frame_off
        put_i32(v1, 8);               // width
        put_i32(v1, 0);               // len
        put_i32(v1, -1);              // slot
        put_i32(v1, -1);              // mod_id
        put_i32(v1, 0);              // field_off
        // NO data_temp_off in v1
        put_u8(v1, 0);               // base_kind
        put_u32(v1, 0);              // addend
        put_u16(v1, 0);               // native_name_len
        // (no native_name bytes)
        put_u8(v1, 0);               // has_type = 0
        put_u8(v1, 0);               // cmp
        put_u8(v1, 0);               // is_unsigned
        put_u8(v1, 0);               // is_f32
        put_u8(v1, 0);               // trap_reason
        put_u8(v1, 0);               // num_args
        put_u8(v1, 0);               // num_arg_frame_offs
        put_u8(v1, 0);               // num_arg_types
        put_u8(v1, 0);               // has_ret_type
        put_u32(v1, 0);              // loc_line
        put_u32(v1, 0);              // loc_col
        // Terminator: Return ret=3
        put_u8(v1, static_cast<uint8_t>(TermKind::Return));  // term_kind = Return
        put_u32(v1, 0);              // cond
        put_u32(v1, 0);              // target
        put_u32(v1, 0);              // false_target
        put_u32(v1, 3);              // ret
        put_u8(v1, 0);               // trap_reason

        ThinFunction out;
        const uint8_t* cur = v1.data();
        const uint8_t* end = v1.data() + v1.size();
        std::string derr;
        check(deserialize_thin_function(cur, end, "v1_test", 3, out, &derr),
              "P9: v1 blob deserializes");
        check(!out.blocks.empty() && out.blocks[0].instrs[0].meta.data_temp_off == 0,
              "P9: v1 data_temp_off defaults to 0");
        std::string verr;
        check(validate_thin_function(out, &verr), "P9: v1 blob validates");
    }

    // ─── Part 10: unsafe v1 StringDecrypt layouts rejected with format diagnostic ───
    //
    // A v1 blob containing a StringDecrypt instruction is unsafe: data_temp_off
    // defaults to 0, which means the emit fallback uses frame_off as the data
    // buffer, overlapping the slice result slot. The compatibility safety rule
    // REJECTS such blobs with a format diagnostic rather than allowing them
    // through to emit.
    std::printf("Part 10: unsafe v1 StringDecrypt layouts rejected\n");
    {
        // Build a v1 blob with a StringDecrypt instruction.
        std::vector<uint8_t> v1;
        // Header
        put_u32(v1, IR_BLOB_MAGIC);
        put_u16(v1, 1);               // version = 1
        put_i32(v1, 1);               // slot
        put_u32(v1, 4);               // max_vreg
        put_u16(v1, 1);               // num_blocks
        put_u8(v1, 0);                // has_ret_type = 0
        // Frame plan
        put_i32(v1, 48);              // frame_size
        put_i32(v1, -8);              // rbx_save_offset
        put_i32(v1, 0);               // struct_ret_ptr_offset
        put_i32(v1, 0);               // arg_temps_base
        put_i32(v1, 48);              // next_local_off
        put_u8(v1, 0);               // returns_struct_by_ptr
        put_u16(v1, 0);               // num_params
        put_u16(v1, 0);               // num_native_fixup_names
        // Rodata
        put_u32(v1, 4);               // rodata_len = 4
        v1.insert(v1.end(), 4, 0xAA);  // 4 encrypted bytes
        // Block 0
        put_u32(v1, 0);               // block_id
        put_u16(v1, 1);               // num_instrs
        // Instruction 0: StringDecrypt dst=1, key=0x41, len=4, addend=0,
        //   frame_off=-16 (slice result), data_temp_off defaults to 0 (unsafe!)
        put_u16(v1, static_cast<uint16_t>(ThinOp::StringDecrypt));  // op = StringDecrypt
        put_u32(v1, 1);               // dst
        put_u32(v1, 0);               // src1
        put_u32(v1, 0);               // src2
        put_i64(v1, 0x41);            // imm_i = key
        put_f64(v1, 0.0);            // imm_f
        // v1 meta: 6 i32s
        put_i32(v1, -16);             // frame_off = -16 (slice result slot)
        put_i32(v1, 8);               // width
        put_i32(v1, 4);               // len
        put_i32(v1, -1);              // slot
        put_i32(v1, -1);              // mod_id
        put_i32(v1, 0);              // field_off
        // NO data_temp_off in v1 (will default to 0 -> unsafe overlap)
        put_u8(v1, static_cast<uint8_t>(AbsFixup::FunctionRodataBase));  // base_kind = FunctionRodataBase
        put_u32(v1, 0);              // addend
        put_u16(v1, 0);               // native_name_len
        put_u8(v1, 0);               // has_type = 0
        put_u8(v1, 0);               // cmp
        put_u8(v1, 0);               // is_unsigned
        put_u8(v1, 0);               // is_f32
        put_u8(v1, 0);               // trap_reason
        put_u8(v1, 0);               // num_args
        put_u8(v1, 0);               // num_arg_frame_offs
        put_u8(v1, 0);               // num_arg_types
        put_u8(v1, 0);               // has_ret_type
        put_u32(v1, 0);              // loc_line
        put_u32(v1, 0);              // loc_col
        // Terminator: Return ret=1
        put_u8(v1, static_cast<uint8_t>(TermKind::Return));  // term_kind = Return
        put_u32(v1, 0);              // cond
        put_u32(v1, 0);              // target
        put_u32(v1, 0);              // false_target
        put_u32(v1, 1);              // ret
        put_u8(v1, 0);               // trap_reason

        ThinFunction out;
        const uint8_t* cur = v1.data();
        const uint8_t* end = v1.data() + v1.size();
        std::string derr;
        bool ok = deserialize_thin_function(cur, end, "v1_strdec", 1, out, &derr);
        check(!ok, "P10: v1 StringDecrypt blob rejected");
        if (!ok) {
            check(derr.find("StringDecrypt") != std::string::npos ||
                  derr.find("data_temp_off") != std::string::npos ||
                  derr.find("v1") != std::string::npos ||
                  derr.find("incompatible") != std::string::npos ||
                  derr.find("format") != std::string::npos ||
                  derr.find("unsafe") != std::string::npos,
                  "P10: rejection includes format/StringDecrypt diagnostic");
        }
    }

    // ─── Part 11: malformed/truncated v2 data_temp_off rejected ───
    //
    // The v2 instruction-meta layout adds data_temp_off as the 7th i32
    // (after frame_off, width, len, slot, mod_id, field_off). Truncating a
    // v2 blob so the first instruction's data_temp_off field is missing
    // (entirely or partially) must be rejected with a diagnostic that names
    // data_temp_off — NOT a generic end-of-blob failure. This pins the
    // versioned-location contract: a v2 reader MUST attempt to read that exact
    // field and report its absence by name.
    //
    // Rather than guess the field offset inside a serializer-produced blob,
    // build a minimal v2 blob by hand for a one-instruction function and
    // RECORD the byte offset where the first instruction's data_temp_off i32
    // begins. Then truncate precisely there (and partway into it) and assert
    // the named rejection. A control blob (the full hand-built v2 blob)
    // deserializes successfully, proving the layout is otherwise well-formed
    // and the ONLY thing missing in the truncated variants is data_temp_off.
    std::printf("Part 11: malformed/truncated v2 data_temp_off rejected\n");
    {
        // Build a minimal v2 blob for: ConstInt(1) dst=2 + Return ret=3.
        // Same shape as the Part 9 v1 blob, but version=2 and the meta block
        // carries the 7th i32 (data_temp_off). data_temp_off_pos = the index
        // where the first instr's data_temp_off i32 starts.
        std::vector<uint8_t> v2;
        put_u32(v2, IR_BLOB_MAGIC);   // magic
        put_u16(v2, 2);               // version = 2 (a legacy v2 blob: no v3 GC fields)
        put_i32(v2, 3);               // slot
        put_u32(v2, 4);               // max_vreg
        put_u16(v2, 1);               // num_blocks
        put_u8(v2, 0);                // has_ret_type = 0
        // Frame plan
        put_i32(v2, 16);              // frame_size
        put_i32(v2, -8);              // rbx_save_offset
        put_i32(v2, 0);               // struct_ret_ptr_offset
        put_i32(v2, 0);               // arg_temps_base
        put_i32(v2, 8);               // next_local_off
        put_u8(v2, 0);               // returns_struct_by_ptr
        put_u16(v2, 0);               // num_params
        put_u16(v2, 0);               // num_native_fixup_names
        // Rodata
        put_u32(v2, 0);               // rodata_len = 0
        // Block 0
        put_u32(v2, 0);               // block_id
        put_u16(v2, 1);               // num_instrs
        // Instruction 0: ConstInt(1) dst=2
        put_u16(v2, 0);               // op = ConstInt
        put_u32(v2, 2);               // dst
        put_u32(v2, 0);               // src1
        put_u32(v2, 0);               // src2
        put_i64(v2, 1);              // imm_i
        put_f64(v2, 0.0);            // imm_f
        // v2 meta: 7 i32s — frame_off, width, len, slot, mod_id, field_off,
        // then data_temp_off. Record the position of data_temp_off.
        put_i32(v2, 0);               // frame_off
        put_i32(v2, 8);               // width
        put_i32(v2, 0);               // len
        put_i32(v2, -1);              // slot
        put_i32(v2, -1);              // mod_id
        put_i32(v2, 0);              // field_off
        const size_t data_temp_off_pos = v2.size();  // <-- data_temp_off starts here
        put_i32(v2, 0);               // data_temp_off (v2 field under test)
        put_u8(v2, 0);               // base_kind
        put_u32(v2, 0);              // addend
        put_u16(v2, 0);               // native_name_len
        put_u8(v2, 0);               // has_type = 0
        put_u8(v2, 0);               // cmp
        put_u8(v2, 0);               // is_unsigned
        put_u8(v2, 0);               // is_f32
        put_u8(v2, 0);               // trap_reason
        put_u8(v2, 0);               // num_args
        put_u8(v2, 0);               // num_arg_frame_offs
        put_u8(v2, 0);               // num_arg_types
        put_u8(v2, 0);               // has_ret_type
        put_u32(v2, 0);              // loc_line
        put_u32(v2, 0);              // loc_col
        // Terminator: Return ret=3
        put_u8(v2, static_cast<uint8_t>(TermKind::Return));
        put_u32(v2, 0);              // cond
        put_u32(v2, 0);              // target
        put_u32(v2, 0);              // false_target
        put_u32(v2, 3);              // ret
        put_u8(v2, 0);               // trap_reason

        // Control: the full hand-built v2 blob deserializes cleanly.
        {
            ThinFunction out;
            const uint8_t* cur = v2.data();
            const uint8_t* end = v2.data() + v2.size();
            std::string derr;
            check(deserialize_thin_function(cur, end, "v2_ctrl", 3, out, &derr),
                  "P11: control v2 blob deserializes (layout otherwise well-formed)");
            check(cur == end, "P11: control v2 blob fully consumed");
        }
        // Truncation A: cut exactly at data_temp_off_pos so the whole
        // data_temp_off i32 (and everything after it) is missing.
        {
            std::vector<uint8_t> trunc(v2.begin(), v2.begin() + data_temp_off_pos);
            ThinFunction out;
            const uint8_t* cur = trunc.data();
            const uint8_t* end = trunc.data() + trunc.size();
            std::string derr;
            bool ok = deserialize_thin_function(cur, end, "v2_trunc_a", 3, out, &derr);
            check(!ok, "P11-A: v2 blob truncated at data_temp_off rejected");
            if (!ok) {
                check(derr.find("data_temp_off") != std::string::npos,
                      "P11-A: rejection names data_temp_off");
            }
        }
        // Truncation B: cut 2 bytes into the data_temp_off i32 (a partial
        // field). The reader starts the read but runs out of bytes mid-field.
        {
            std::vector<uint8_t> trunc(v2.begin(), v2.begin() + data_temp_off_pos + 2);
            ThinFunction out;
            const uint8_t* cur = trunc.data();
            const uint8_t* end = trunc.data() + trunc.size();
            std::string derr;
            bool ok = deserialize_thin_function(cur, end, "v2_trunc_b", 3, out, &derr);
            check(!ok, "P11-B: v2 blob truncated mid-data_temp_off rejected");
            if (!ok) {
                check(derr.find("data_temp_off") != std::string::npos,
                      "P11-B: rejection names data_temp_off");
            }
        }
    }

    // ─── Part 12: unknown future versions fail ───
    //
    // A blob with a version ABOVE the current IR_BLOB_VERSION (or any version
    // the deserializer does not recognize) must be rejected.
    std::printf("Part 12: unknown future version rejected\n");
    {
        auto thf = build_hand_thinfn();
        std::vector<uint8_t> blob;
        std::string err;
        check(serialize_thin_function(thf, blob, &err), "P12: serialize");
        // Patch the version to a future unknown version (one past current).
        // Version is at offset 4 (little-endian u16 after the u32 magic).
        check(blob.size() >= 6, "P12: blob has header");
        const uint16_t future = uint16_t(IR_BLOB_VERSION + 1);
        blob[4] = uint8_t(future & 0xff); blob[5] = uint8_t((future >> 8) & 0xff);
        ThinFunction out;
        const uint8_t* cur = blob.data();
        const uint8_t* end = blob.data() + blob.size();
        std::string derr;
        check(!deserialize_thin_function(cur, end, "x", 0, out, &derr),
              "P12: future version rejected");
        check(derr.find("version") != std::string::npos,
              "P12: rejection mentions version");
    }

    // ─── Part 13: v3 precise-GC frame-plan fields round-trip ───
    //
    // The v3 blob carries the precise-GC frame-plan fields (gc_ptr_frame_offs
    // + the 24-byte GcFrameRecord region offsets gc_rec_off / gc_rec_base_off /
    // gc_rec_map_off). A deserialized v3 blob must reconstruct them EXACTLY so
    // the emit links a valid frame record + the collector walks the right GC-
    // pointer slots. This builds a ThinFunction with NON-default GC fields,
    // serializes it, deserializes, and asserts the fields survived (the
    // thinfn_equal compare now checks them, so a silent zeroing would fail).
    std::printf("Part 13: v3 precise-GC frame-plan fields round-trip\n");
    {
        auto thf = build_hand_thinfn();
        // Populate non-default GC frame-plan fields (use_gc_env=true shape).
        thf.frame.gc_ptr_frame_offs = { -24, -40 };
        thf.frame.gc_rec_off = -48;
        thf.frame.gc_rec_base_off = -40;
        thf.frame.gc_rec_map_off = -32;
        std::vector<uint8_t> blob;
        std::string err;
        check(serialize_thin_function(thf, blob, &err), "P13: serialize with GC fields");
        ThinFunction out;
        const uint8_t* cur = blob.data();
        const uint8_t* end = blob.data() + blob.size();
        std::string derr;
        // Deserialize with the SAME name/slot as the source so thinfn_equal's
        // slot/name checks match (the deserializer takes name+slot from the
        // caller, like Part 1 does). The GC fields are reconstructed from the
        // blob body, independent of name/slot.
        check(deserialize_thin_function(cur, end, thf.name, thf.slot, out, &derr),
              "P13: deserialize v3 blob with GC fields");
        check(thinfn_equal(thf, out),
              "P13: GC frame-plan fields round-trip (gc_ptr_frame_offs + gc_rec_*)");
        // Explicit field checks (belt + suspenders): even if thinfn_equal is
        // later narrowed, these pin the exact values.
        check(out.frame.gc_ptr_frame_offs == thf.frame.gc_ptr_frame_offs,
              "P13: gc_ptr_frame_offs preserved");
        check(out.frame.gc_rec_off == -48, "P13: gc_rec_off preserved");
        check(out.frame.gc_rec_base_off == -40, "P13: gc_rec_base_off preserved");
        check(out.frame.gc_rec_map_off == -32, "P13: gc_rec_map_off preserved");
    }

    std::printf("\n%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
