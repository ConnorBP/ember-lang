// x18_avoidance_test — verify the ARM64 JIT (emit_arm64) + the Darwin
// coroutine context switch (darwin_arm64_ctx_switch.S) NEVER reference x18.
//
// x18 is Apple's PLATFORM register (reserved for the OS thread TSD base on
// macOS/iOS). The JIT must NEVER allocate or touch x18 — corrupting it would
// break Apple runtime state. The regalloc pool excludes x18, but emit_arm64
// is frame-only (no regalloc) and hand-selects scratch regs (x9/x10/x11 +
// x19 as the context reg). This test scans the EMITTED BYTES of a
// representative JIT'd function (arithmetic, calls, loads/stores, control
// flow, struct access, returns) for any instruction whose register fields
// encode x18 (register 18) — in every common AArch64 instruction format the
// emitter uses — + asserts NONE found. It also scans the bytes of
// darwin_arm64_ctx_switch.S (macOS: assembled with clang -x assembler-with-cpp;
// Linux AArch64: the linked ember_ctx_switch symbol, scanned in-process) (the switch
// saves/restores x19-x28 + x29/x30 + SP; by design it does NOT touch x18 —
// this pins that invariant at the byte level).
//
// This is the SAFE option from audit M3 (a runtime probe that reads x18 is
// unsafe: x18 holds OS TSD state; even reading it is reserved, and a JIT'd
// fn that WROTE x18 would corrupt the platform register before any assertion
// could fire). The byte-scan is deterministic + needs no x18 access.
//
// Build & run (macOS arm64 and Linux aarch64): built as a CTest in CMakeLists.txt.
#include <cstdlib>
#include <cstring>
#if defined(__linux__)
extern "C" void ember_ctx_switch(void* from, void* to);  // src/darwin_arm64_ctx_switch.S
#endif
#include "../src/thin_emit.hpp"       // emit_arm64
#include "../src/thin_lower.hpp"      // lower_function
#include "../src/thin_ir.hpp"
#include "../src/engine.hpp"          // CompiledFn, finalize, free_executable
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"         // CodeGenCtx, g_globals_for_codegen
#include "../src/globals.hpp"
#include "../src/ast.hpp"
#include "../extensions/array/ext_array.hpp"
#include "../extensions/string/ext_string.hpp"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// A non-null trap-stub placeholder (never called: the test only scans bytes,
// it does not RUN the JIT'd code). Baked as an imm64 into the trap marshaling
// so that instruction form is exercised; its address bits land in the movz/
// movk imm16 fields (not the register fields), so they do not collide with the
// x18 register-field scan.
extern "C" void x18_test_trap(ember::context_t*, int, const char*) {}

// ---------------------------------------------------------------------------
// Decode one 32-bit little-endian AArch64 instruction + return the set of
// register numbers (0-31) it references in its register operand fields.
// Covers the instruction formats the Arm64Emitter emits (data-processing
// shifted-register, move-wide, load/store + pairs, branch register, cbz/cbnz,
// conditional branch, fp fmov/arith). For an unrecognized opcode, the three
// common register field positions (Rd/Rt [4:0], Rn [9:5], Rm [20:16]) are
// checked conservatively (a rare immediate-only instruction with 18 in those
// exact bits would false-positive; the assertion below prints every hit so a
// false positive is identifiable + the decoder can be refined).
// ---------------------------------------------------------------------------
static void regs_in_insn(uint32_t w, std::vector<int>& out) {
    auto add = [&](int field) { if (field >= 0 && field <= 31) out.push_back(field); };
    uint32_t op0 = (w >> 24) & 0xFF;   // top byte (rough class)
    uint32_t op_hi = (w >> 22) & 0x3FF; // top 10 bits (load/store class)
    int rd  = int(w & 0x1F);
    int rn  = int((w >> 5) & 0x1F);
    int rm  = int((w >> 16) & 0x1F);
    int rt2 = int((w >> 10) & 0x1F);

    // Move-wide (movz/movk/movn): sf 00 100101 hw imm16 Rd  -> Rd only.
    if ((w & 0x1F800000) == 0x12800000 || (w & 0x1F800000) == 0x1A800000) {
        add(rd); return;
    }
    // Data-processing (shifted register): add/sub/orr/mov (shifted reg).
    // top bits 0x8B/0xCB/0xAA/0xEB etc. Rd[4:0], Rn[9:5], Rm[20:16].
    if ((w & 0x1F000000) == 0x0B000000) {  // data-processing (shifted reg)
        add(rd); add(rn); add(rm); return;
    }
    // Data-processing (immediate): add/sub imm (top 0x11/0x31...). Rd, Rn only.
    if ((w & 0x1F000000) == 0x11000000) { add(rd); add(rn); return; }
    // Load/store register (unsigned immediate): 11 111 0 01 01 size opc ...
    // Rt[4:0], Rn[9:5]. (0xF940xxxx = ldr64, 0xF900xxxx = str64, etc.)
    if ((w & 0x3B000000) == 0x39000000) { add(rd); add(rn); return; }
    // Load/store register (unscaled immediate / pair): ldp/stp/ldur/stur.
    // Pair: 10 1010 0_ etc. Rt[4:0], Rn[9:5], Rt2[14:10].
    if ((w & 0x3A000000) == 0x28000000) {  // load/store pair (various)
        add(rd); add(rn); add(rt2); return;
    }
    // Unconditional branch register: blr/br/ret (bits[31:10] == 0xD63F0 etc).
    if ((w & 0xFE000000) == 0xD6000000) { add(rn); return; }
    // Conditional branch (b.eq etc): uses Rt (the compared reg) at [4:0] + cond [15:12].
    if ((w & 0xFF000010) == 0x54000000) { add(int(w & 0x1F)); return; }
    // cbz/cbnz: sf 011 010 0 imm19 Rt[4:0].
    if ((w & 0x7E000000) == 0x34000000) { add(int(w & 0x1F)); return; }
    // tbz/tbnz: b5/b6... Rt[4:0].
    if ((w & 0x7E000000) == 0x36000000) { add(int(w & 0x1F)); return; }
    // FP load/store + fp arith (fmov/fadd/fcmp): v regs (0-31). The emitter
    // uses v0-v7 only; x18-as-a-vreg (v18) is also forbidden in JIT'd code.
    // Treat the same field positions as register refs (covers v regs too).
    if ((w & 0x1F000000) == 0x0E000000 || (w & 0xFF000000) == 0xFD000000 ||
        (w & 0xFF000000) == 0xFC000000 || (w & 0x1F200000) == 0x0EA00000) {
        add(rd); add(rn); add(rm); return;
    }
    // Unconditional immediate branch (b) / branch (no regs): skip.
    if ((w & 0xFC000000) == 0x14000000) return;
    if ((w & 0xFC000000) == 0x94000000) return;  // bl (no register operands)
    // adrp/adr: Rd only.
    if ((w & 0x1F000000) == 0x10000000) { add(rd); return; }
    // Conservative fallback for anything unrecognized: check the three common
    // register field positions so a new instruction form is not silently
    // skipped (a hit here is printed for review).
    add(rd); add(rn); add(rm);
}

// Scan a buffer of 4-byte AArch64 instructions for any reference to register
// 18 (x18/v18). Returns the offset of the first hit (or -1). `data` lists byte
// ranges [start, end) that hold DATA, not instructions: emit_arm64's literal
// pool appends 8-byte pointer cells after the code (each one recorded as an
// AbsFixup / native fixup). Decoding a cell as an instruction false-positives
// whenever the pointer's bits happen to hold 18 in a register field, which
// depends on ASLR (a CI run hit `0x00320040`, Rm = 18, in a cell).
using DataRanges = std::vector<std::pair<size_t, size_t>>;
static int scan_for_x18(const uint8_t* bytes, size_t n, const char* who,
                        const DataRanges& data = {}) {
    for (size_t off = 0; off + 4 <= n; off += 4) {
        bool is_data = false;
        for (const auto& r : data)
            if (off >= r.first && off < r.second) { is_data = true; break; }
        if (is_data) continue;
        uint32_t w = uint32_t(bytes[off])
                   | (uint32_t(bytes[off+1]) << 8)
                   | (uint32_t(bytes[off+2]) << 16)
                   | (uint32_t(bytes[off+3]) << 24);
        std::vector<int> regs;
        regs_in_insn(w, regs);
        for (int r : regs) {
            if (r == 18) {
                std::printf("[FAIL] %s: x18/v18 reference at byte offset %zu (insn 0x%08x)\n",
                            who, off, w);
                return int(off);
            }
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Compile a representative ember function through the full JIT pipeline
// (lex/parse/sema/lower_function/emit_arm64) + return its emitted bytes.
// The function exercises arithmetic, a script call, loads/stores, a loop,
// struct field access, + a return — so every common emit_arm64 instruction
// form is covered.
// ---------------------------------------------------------------------------
static bool compile_to_bytes(const std::string& src, std::vector<uint8_t>& out_bytes,
                             DataRanges& out_data) {
    auto lr = tokenize(src, "<x18-scan>");
    if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return false;
    Program prog = std::move(pr.program);
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : prog.funcs) { slots[fn.name] = si++; fn.slot = si - 1; }
    std::unordered_map<std::string, NativeSig> natives;
    ext_string::register_natives(natives);
    ext_array::register_natives(natives);
    OpOverloadTable ov;
    ext_string::register_overloads(ov);
    StructLayoutTable layouts = build_struct_layouts(prog);
    prog.string_xor_key = 0;
    auto sr = sema(prog, natives, slots, 0, &ov, &layouts);
    if (!sr.ok) return false;
    GlobalsBlock gb; gb.base = 0; g_globals_for_codegen = &gb;
    DispatchTable table(prog.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = 0;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.use_context_reg = true;   // B1: x19 = context_t* (the reserved context reg)
    ctx.emit_budget_checks = true;
    ctx.emit_depth_checks = true;
    ctx.max_call_depth = 64;
    ctx.trap_stub = (void*)&x18_test_trap;  // non-null placeholder (bytes-only test)
    for (auto& fn : prog.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) return false;
        CompiledFn cf = emit_arm64(thf, ctx);
        if (cf.bytes.empty()) return false;
        // Accumulate every fn's bytes (all are JIT'd code that must avoid x18),
        // and record its literal-pool cells as data (not decoded).
        const size_t base = out_bytes.size();
        for (const auto& af : cf.abs_fixups)
            out_data.push_back({base + af.code_offset, base + af.code_offset + 8});
        for (const auto& nf : cf.native_fixups)
            out_data.push_back({base + nf.code_offset, base + nf.code_offset + 8});
        out_bytes.insert(out_bytes.end(), cf.bytes.begin(), cf.bytes.end());
    }
    return true;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== x18-avoidance scan (audit M3) ===\n\n");

    // (1) A representative JIT'd fn: arithmetic, a script call, a loop,
    //     loads/stores, struct field access, + a return. Compiles with
    //     safety ON (x19 = context reg, budget/depth checks, a trap stub) so
    //     the trap-stub marshaling + context-reg loads are exercised too.
    {
        const char* src =
            "struct Pair { a: i64; b: i64; }\n"
            "fn helper(n: i64) -> i64 { return n * 3 + 1; }\n"
            "fn main() -> i64 {\n"
            "    let mut s: i64 = 0;\n"
            "    let mut i: i64 = 0;\n"
            "    while (i < 50) { s = s + helper(i); i = i + 1; }\n"
            "    let p: Pair; p.a = s; p.b = s * 2;\n"
            "    return p.a + p.b;\n"
            "}\n";
        std::vector<uint8_t> bytes;
        DataRanges data;
        bool ok = compile_to_bytes(src, bytes, data);
        ck(ok, "[1] representative JIT'd fn compiles (arithmetic/call/loop/struct)");
        if (ok) {
            size_t data_bytes = 0;
            for (const auto& r : data) data_bytes += r.second - r.first;
            std::printf("       (%zu literal-pool cells, %zu of %zu bytes, skipped as data)\n",
                        data.size(), data_bytes, bytes.size());
            int hit = scan_for_x18(bytes.data(), bytes.size(), "JIT'd fn", data);
            char msg[128];
            std::snprintf(msg, sizeof msg, "[1] JIT'd fn (%zu bytes) has NO x18/v18 reference", bytes.size());
            ck(hit < 0, msg);
        }
    }

    // (2) Scan the coroutine context switch (src/darwin_arm64_ctx_switch.S,
    //     shared by Darwin and Linux AArch64) for any x18 reference. The switch
    //     saves/restores x19-x28 + x29/x30 + SP + d8-d15; by design it does NOT
    //     touch x18 (Apple's reserved platform register; an ordinary
    //     caller-saved temporary on Linux, which the switch also must not
    //     clobber for its caller's sake). This pins that invariant at the byte
    //     level.
    //     - Linux: the .S is linked into the binary, so scan the linked
    //       `ember_ctx_switch` bytes in-process, from its address through its
    //       single terminating `ret` (0xd65f03c0).
    //     - macOS: assemble the .S (-x assembler-with-cpp: it uses macros) and
    //       read __TEXT,__text with otool.
    //     Absence of the toolchain on macOS is a SKIP; but if the assembler
    //     runs and yields nothing/garbage that is a FAIL.
#if defined(__linux__)
    {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&ember_ctx_switch);
        std::vector<uint8_t> bytes;
        bool found_ret = false;
        for (size_t i = 0; i < 1024; i += 4) {
            bytes.insert(bytes.end(), p + i, p + i + 4);
            uint32_t w; std::memcpy(&w, p + i, 4);
            if (w == 0xd65f03c0u) { found_ret = true; break; }
        }
        ck(found_ret && bytes.size() >= 40, "[2] linked ember_ctx_switch located (ends in ret)");
        if (found_ret) {
            int hit = scan_for_x18(bytes.data(), bytes.size(), "ctx_switch");
            char msg[128];
            std::snprintf(msg, sizeof msg, "[2] ctx_switch (%zu bytes) has NO x18 reference", bytes.size());
            ck(hit < 0, msg);
        }
    }
#else
    {
        // otool -X suppresses the 2-line header; each remaining line is
        // `address hexbytes...` so sed strips the leading address column before
        // xxd -r -p turns the hex into raw bytes.
        int asm_rc = std::system(
            "clang -c -arch arm64 -x assembler-with-cpp ../src/darwin_arm64_ctx_switch.S "
            "-o /tmp/_x18_ctx_switch.o 2>/dev/null");
        if (asm_rc != 0) {
            std::printf("[SKIP] [2] ctx_switch scan (clang unavailable, rc=%d)\n", asm_rc);
        } else {
            FILE* p = popen(
                "/usr/bin/otool -X -s __TEXT __text /tmp/_x18_ctx_switch.o 2>/dev/null "
                "| sed 's/^[0-9a-f]* //' | /usr/bin/xxd -r -p 2>/dev/null",
                "r");
            std::vector<uint8_t> bytes;
            if (p) {
                unsigned char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), p)) > 0)
                    bytes.insert(bytes.end(), buf, buf + n);
                pclose(p);
            }
            // clang assembled it, so an empty result is a real failure.
            ck(!bytes.empty(), "[2] ctx_switch assembled and extracted (non-empty)");
            if (!bytes.empty()) {
                // otool prints each instruction as a 32-bit hex WORD, so
                // `xxd -r -p` yields the word's bytes most-significant first.
                // scan_for_x18 decodes little-endian: swap each word back.
                for (size_t i = 0; i + 4 <= bytes.size(); i += 4) {
                    std::swap(bytes[i], bytes[i + 3]);
                    std::swap(bytes[i + 1], bytes[i + 2]);
                }
                int hit = scan_for_x18(bytes.data(), bytes.size(), "ctx_switch");
                char msg[128];
                std::snprintf(msg, sizeof msg, "[2] ctx_switch (%zu bytes) has NO x18 reference", bytes.size());
                ck(hit < 0, msg);
            }
        }
    }
#endif

    std::printf("\nx18_avoidance_test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
