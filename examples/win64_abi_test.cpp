// Focused Win64 ABI regressions for audit H3-H5.
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "codegen.hpp"
#include "engine.hpp"
#include "context.hpp"
#include "dispatch_table.hpp"
#include "jit_memory.hpp"

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;

static int g_fail = 0;
static void check(bool cond, const char* msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (!cond) g_fail = 1;
}

struct Module {
    std::vector<CompiledFn> fns;
    DispatchTable table;
    std::unordered_map<std::string, int> slots;
    std::vector<uint8_t> globals;
    void* main_entry = nullptr;
    ~Module() { for (auto& fn : fns) if (fn.exec) free_executable(fn.exec); }
};

static bool compile_source(const std::string& source, Module& m,
                           void* trap_stub = nullptr, bool b1 = false,
                           bool keyed_mismatch = false) {
    auto lr = tokenize(source, "<win64-abi-test>");
    if (!lr.ok) return false;
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) return false;
    int slot = 0;
    for (auto& fn : pr.program.funcs) { fn.slot = slot; m.slots[fn.name] = slot++; }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0;
    if (!sema(pr.program, natives, m.slots, 0, &overloads, &layouts).ok) return false;

    m.table = DispatchTable(pr.program.funcs.size());
    m.globals.assign(pr.program.globals.size() * 8, 0);
    std::unordered_map<std::string, uint32_t> globals_index;
    std::unordered_map<std::string, const Type*> globals_types;
    uint32_t gi = 0;
    for (auto& g : pr.program.globals) {
        globals_index[g.name] = gi++;
        globals_types[g.name] = g.ty.get();
    }
    CodeGenCtx ctx;
    ctx.globals_base = int64_t(m.globals.data());
    ctx.dispatch_base = int64_t(m.table.base());
    ctx.natives = &natives;
    ctx.script_slots = &m.slots;
    ctx.structs = &layouts;
    ctx.globals_index = &globals_index;
    ctx.globals_types = &globals_types;
    ctx.trap_stub = trap_stub;
    ctx.use_context_reg = b1;
    if (keyed_mismatch) {
        ctx.obf.keyed = true;
        ctx.obf.cpuid_key = current_cpuid_signature() ^ 1;
    }

    for (auto& fn : pr.program.funcs) {
        auto compiled = compile_func(fn, ctx);
        if (!finalize(compiled)) return false;
        m.table.set(fn.slot, compiled.entry);
        m.fns.push_back(std::move(compiled));
    }
    auto it = m.slots.find("main");
    if (it == m.slots.end()) return false;
    m.main_entry = m.table.get(it->second);
    return m.main_entry != nullptr;
}

#if defined(__GNUC__) && defined(__x86_64__)
extern "C" int64_t call_seed_r13(void*, uint64_t, uint64_t*);
extern "C" int64_t call_seed_r14_void(void*, context_t*, uint64_t, uint64_t*);
extern "C" int64_t call_seed_r14_i64(void*, context_t*, int64_t, uint64_t, uint64_t*);
extern "C" void aligned_trap(context_t*, int, const char*);
extern "C" int64_t call_i64_aligned(void*, int64_t);

// H5 trap exit. F163: the JIT emits `ud2` right after the trap-stub call (a
// returning stub fails closed with #UD), so the stub must leave without
// returning, exactly like a real host stub: aligned_trap keeps its movaps
// alignment probe, then tail-jumps here; this records the reason and
// longjmps to the checkpoint armed by run_aligned_trap. __builtin_setjmp /
// __builtin_longjmp (EMBER_SETJMP on MinGW) restore rsp/rbp/rip without an
// SEH unwind through the JIT frames, and the receiver treats every
// callee-saved register as clobbered.
static void* g_trap_jb[5];
static int g_trap_reason = -1;
extern "C" __attribute__((used, noinline, ms_abi))
void aligned_trap_exit(context_t*, int reason, const char*) {
    g_trap_reason = reason;
    __builtin_longjmp(g_trap_jb, 1);
}
// Calls entry(arg) through the aligned harness. Returns the TrapReason the
// stub observed, or -1 when the function returned without trapping.
static __attribute__((noinline)) int run_aligned_trap(void* entry, int64_t arg) {
    g_trap_reason = -1;
    if (__builtin_setjmp(g_trap_jb) == 0) {
        (void)call_i64_aligned(entry, arg);
        return -1;
    }
    return g_trap_reason;
}

asm(
    ".text\n"
    ".p2align 4\n"
    ".globl call_seed_r13\n"
    "call_seed_r13:\n"
    "  pushq %r13\n"
    "  pushq %r12\n"
    "  subq $40, %rsp\n"
    "  movq %rcx, %r11\n"
    "  movq %rdx, %r13\n"
    "  movq %r8, %r12\n"
    "  callq *%r11\n"
    "  movq %r13, (%r12)\n"
    "  addq $40, %rsp\n"
    "  popq %r12\n"
    "  popq %r13\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl call_seed_r14_void\n"
    "call_seed_r14_void:\n"
    "  pushq %r14\n"
    "  pushq %r13\n"
    "  subq $40, %rsp\n"
    "  movq %r8, %r14\n"
    "  movq %r9, %r13\n"
    "  callq _ZN5ember15ember_call_voidEPvPNS_9context_tE\n"
    "  movq %r14, (%r13)\n"
    "  addq $40, %rsp\n"
    "  popq %r13\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl call_seed_r14_i64\n"
    "call_seed_r14_i64:\n"
    "  pushq %r14\n"
    "  pushq %r13\n"
    "  subq $40, %rsp\n"
    "  movq %r9, %r14\n"
    "  movq 96(%rsp), %r13\n"
    "  callq _ZN5ember14ember_call_i64EPvPNS_9context_tEx\n"
    "  movq %r14, (%r13)\n"
    "  addq $40, %rsp\n"
    "  popq %r13\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl aligned_trap\n"
    "aligned_trap:\n"
    "  movaps %xmm0, 8(%rsp)\n"  // shadow address aligned iff caller's rsp was aligned
    "  jmp aligned_trap_exit\n"  // never return (F163): record + longjmp out

    ".p2align 4\n"
    ".globl call_i64_aligned\n"
    "call_i64_aligned:\n"
    "  pushq %r12\n"             // entry rsp%16=8; push aligns it
    "  subq $32, %rsp\n"          // mandatory Win64 shadow space
    "  movq %rcx, %r11\n"
    "  movq %rdx, %rcx\n"
    "  callq *%r11\n"
    "  addq $32, %rsp\n"
    "  popq %r12\n"
    "  retq\n"
);
#else
#error "win64_abi_test requires the supported MinGW GNU-assembly x64 path"
#endif

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== Win64 ABI regression (H3-H5) ===\n");
    constexpr uint64_t seed13 = 0x1122334455667788ull;
    constexpr uint64_t seed14 = 0x8877665544332211ull;

    {
        X64Emitter emitter;
        Label target = emitter.alloc_label();
        emitter.jmp(target);
        emitter.byte(0x90);
        emitter.bind(target);
        emitter.resolve_fixups();
        bool normal_ok = emitter.code.size() == 6 && emitter.code[0] == 0xE9 &&
                         emitter.code[1] == 1 && emitter.code[2] == 0 &&
                         emitter.code[3] == 0 && emitter.code[4] == 0;
        check(normal_ok, "emitter label resolves normally");

        bool duplicate_ice = false;
        try {
            emitter.bind(target);
        } catch (const std::logic_error& e) {
            duplicate_ice = std::string(e.what()).find(
                "internal compiler error: duplicate label") != std::string::npos;
        }
        check(duplicate_ice, "emitter duplicate label raises deterministic ICE");
    }

    {
        Module m;
        bool ok = compile_source(
            "fn main() -> i64 { let mut x: i64 = 0; switch (2) { case 1: x = 11; break; case 2: x = 22; break; default: x = 33; break; } switch (9) { case 1: x = 1; break; default: x = x + 100; break; } return x; }\n", m);
        check(ok, "H3: compile switch with default");
        if (ok) {
            uint64_t after = 0;
            int64_t result = call_seed_r13(m.main_entry, seed13, &after);
            check(result == 122, "H3: switch match, default, and break behavior remains correct");
            check(after == seed13, "H3: switch preserves caller r13");
        }
    }

    {
        Module mv, mi;
        bool okv = compile_source("fn main() -> i64 { return 71; }\n", mv, nullptr, true);
        bool oki = compile_source("fn main(x: i64) -> i64 { return x + 1; }\n", mi, nullptr, true);
        check(okv && oki, "H4: compile raw B1 thunk targets");
        context_t ctx;
        if (okv) {
            uint64_t after = 0;
            int64_t result = call_seed_r14_void(mv.main_entry, &ctx, seed14, &after);
            check(result == 71 && after == seed14, "H4: ember_call_void preserves incoming r14");
        }
        if (oki) {
            uint64_t after = 0;
            int64_t result = call_seed_r14_i64(mi.main_entry, &ctx, 41, seed14, &after);
            check(result == 42 && after == seed14, "H4: ember_call_i64 preserves incoming r14");
        }
    }

    {
        Module normal, pushed, keyed, f32_store;
        bool ok1 = compile_source("fn main(i: i64) -> i64 { let a: i64[1]; return a[i]; }\n",
                                  normal, reinterpret_cast<void*>(&aligned_trap));
        bool ok2 = compile_source("fn main(i: i64) -> i64 { let a: i64[1]; return 7 + a[i]; }\n",
                                  pushed, reinterpret_cast<void*>(&aligned_trap));
        bool ok3 = compile_source("fn main(i: i64) -> i64 { return i; }\n",
                                  keyed, reinterpret_cast<void*>(&aligned_trap), false, true);
        bool ok4 = compile_source("fn main(i: i64) -> i64 { let a: f32[1]; a[i] = 1.0f; return 9; }\n",
                                  f32_store, reinterpret_cast<void*>(&aligned_trap));
        check(ok1 && ok2 && ok3 && ok4, "H5: compile tracked trap-edge variants");
        // A misaligned trap call faults on the stub's movaps before any of
        // these checks can run; reaching the checkpoint with the expected
        // reason proves the call was aligned and the stub was reached.
        if (ok1) {
            int r = run_aligned_trap(normal.main_entry, 2);
            check(r == int(TrapReason::BoundsCheck),
                  "H5: aligned trap stub reached at normal parity (BoundsCheck, exits via checkpoint)");
        }
        if (ok2) {
            int r = run_aligned_trap(pushed.main_entry, 2);
            check(r == int(TrapReason::BoundsCheck),
                  "H5: aligned trap stub reached with pushed temporary (BoundsCheck)");
        }
        if (ok3) {
            int r = run_aligned_trap(keyed.main_entry, 0);
            check(r == int(TrapReason::IllegalInstruction),
                  "H5: keyed-gate mismatch reaches the aligned trap stub (IllegalInstruction)");
        }
        if (ok4) {
            int r = run_aligned_trap(f32_store.main_entry, 2);
            check(r == int(TrapReason::BoundsCheck),
                  "H5: OOB f32 indexed store tracks its eight-byte temporary (BoundsCheck)");
        }
    }

    std::printf("\nWin64 ABI test: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail;
}
