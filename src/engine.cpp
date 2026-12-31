#include "engine.hpp"
#include "load_timing.hpp"
#include "module_instance.hpp"
#include "trap_locs.hpp"         // GA-DIAG-04: debug_locs_register
#include "lifecycle.hpp"          // kHostScriptFrameBoundBytes, kHostNativeReserveBytes (stack_limit)
#include "hot_reload_domain.hpp"  // Red 8: HotReloadDomain::ExecutionGuard (generation guard, no frontend dep)
#include <optional>
#include <stdexcept>
#include <cstring>
#include <mutex>

#if defined(_MSC_VER) && defined(_M_X64)
#error "MSVC x64 not yet supported; use MinGW"
#endif

namespace ember {

// GA-SAFE-06: arm the byte-based stack limit for the stack this entry runs on (0 when its bounds are unknown).
static inline void engine_arm_stack_limit(context_t* ctx) {
    ctx->stack_limit = safety::script_stack_floor(kHostScriptFrameBoundBytes + kHostNativeReserveBytes);
}

void X64Emitter::resolve_fixups() {
    for (const auto& f : pending) {
        auto it = bound.find(f.label_id);
        if (it == bound.end()) {
            throw std::runtime_error("ember: unbound label " + std::to_string(f.label_id));
        }
        uint32_t target = it->second;
        // rel32 = target - (fixup_offset + 4)
        int32_t rel = int32_t(int64_t(target) - int64_t(f.code_offset + 4));
        code[f.code_offset + 0] = uint8_t(rel);
        code[f.code_offset + 1] = uint8_t(rel >> 8);
        code[f.code_offset + 2] = uint8_t(rel >> 16);
        code[f.code_offset + 3] = uint8_t(rel >> 24);
    }
    pending.clear();
}

namespace {
#if defined(__linux__) && defined(__x86_64__)
constexpr Reg kEngineArg0 = Reg::rdi;
constexpr Reg kEngineArg1 = Reg::rsi;
#else
constexpr Reg kEngineArg0 = Reg::rcx;
constexpr Reg kEngineArg1 = Reg::rdx;
#endif
} // namespace

CompiledFn compile_add_i64() {
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);   // mov rbp, rsp
    e.mov_reg_reg(Reg::rax, kEngineArg0); // a
    e.add_reg_reg(Reg::rax, kEngineArg1); // b
    e.mov_reg_reg(Reg::rsp, Reg::rbp);   // mov rsp, rbp
    e.pop(Reg::rbp);
    e.ret();
    return CompiledFn{"add", std::move(e.code), nullptr, nullptr};
}

CompiledFn compile_sub_i64() {
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
    e.mov_reg_reg(Reg::rax, kEngineArg0);
    e.sub_reg_reg(Reg::rax, kEngineArg1);
    e.mov_reg_reg(Reg::rsp, Reg::rbp);
    e.pop(Reg::rbp);
    e.ret();
    return CompiledFn{"sub", std::move(e.code), nullptr, nullptr};
}

CompiledFn compile_mul_i64() {
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
    e.mov_reg_reg(Reg::rax, kEngineArg0);
    e.imul_reg_reg(Reg::rax, kEngineArg1);
    e.mov_reg_reg(Reg::rsp, Reg::rbp);
    e.pop(Reg::rbp);
    e.ret();
    return CompiledFn{"mul", std::move(e.code), nullptr, nullptr};
}

CompiledFn compile_ret_const(int64_t imm) {
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
    e.mov_reg_imm64(Reg::rax, imm);
    e.mov_reg_reg(Reg::rsp, Reg::rbp);
    e.pop(Reg::rbp);
    e.ret();
    return CompiledFn{"ret_const", std::move(e.code), nullptr, nullptr};
}

CompiledFn compile_max_i64() {
    // fn max(a: i64, b: i64) -> i64 { if (a > b) return a; return b; }
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
    e.cmp_reg_reg(kEngineArg0, kEngineArg1);
    Label else_l = e.alloc_label();
    Label end_l  = e.alloc_label();
    e.jcc(Cond::le, else_l);          // if a <= b, go to else (return b)
    e.mov_reg_reg(Reg::rax, kEngineArg0); // return a
    e.jmp(end_l);
    e.bind(else_l);
    e.mov_reg_reg(Reg::rax, kEngineArg1); // return b
    e.bind(end_l);
    e.mov_reg_reg(Reg::rsp, Reg::rbp);
    e.pop(Reg::rbp);
    e.ret();
    e.resolve_fixups();
    return CompiledFn{"max", std::move(e.code), nullptr, nullptr};
}

CompiledFn compile_fib_i64(int64_t table_base, uint32_t slot) {
    // fn fib(n: i64) -> i64 { if (n <= 1) return n; return fib(n-1)+fib(n-2); }
    // Callee-saved rbx=n, r12=fib(n-1).
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
    // (use rbx/r12 as callee-saved across the recursive calls)
    e.cmp_reg_imm32(kEngineArg0, 1);
    Label base_l = e.alloc_label();
    Label ret_l  = e.alloc_label();
    e.jcc(Cond::le, base_l);
    // n > 1 path
    e.push(Reg::rbx);
    e.push(Reg::r12);
    e.mov_reg_reg(Reg::rbx, kEngineArg0);    // rbx = n
    // fib(n-1)
    e.mov_reg_reg(kEngineArg0, Reg::rbx);
    e.sub_reg_imm32(kEngineArg0, 1);
    e.mov_reg_imm64(Reg::r11, table_base);
    e.call_mem(Reg::r11, int32_t(slot * 8));
    e.mov_reg_reg(Reg::r12, Reg::rax);       // r12 = fib(n-1)
    // fib(n-2)
    e.mov_reg_reg(kEngineArg0, Reg::rbx);
    e.sub_reg_imm32(kEngineArg0, 2);
    e.mov_reg_imm64(Reg::r11, table_base);
    e.call_mem(Reg::r11, int32_t(slot * 8));
    e.add_reg_reg(Reg::rax, Reg::r12);       // rax = fib(n-2) + fib(n-1)
    e.pop(Reg::r12);
    e.pop(Reg::rbx);
    e.jmp(ret_l);
    // base case
    e.bind(base_l);
    e.mov_reg_reg(Reg::rax, kEngineArg0);    // return n
    e.bind(ret_l);
    e.mov_reg_reg(Reg::rsp, Reg::rbp);
    e.pop(Reg::rbp);
    e.ret();
    e.resolve_fixups();
    return CompiledFn{"fib", std::move(e.code), nullptr, nullptr};
}

bool native_fixups_bound(const CompiledFn& fn) {
    for (const CompiledNativeBinding& nf : fn.native_fixups) {
        if (uint64_t(nf.code_offset) + 8 > fn.bytes.size()) continue;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(fn.bytes[nf.code_offset + i]) << (8 * i);
        if (v == 0) return false;
    }
    return true;
}

bool finalize(CompiledFn& fn) {
    // A native call whose target cell holds 0 would call address 0 (a crash, not an error): the host never bound the
    // native. Refuse before anything is mapped. The cell is the 8-byte immediate at the fixup's code offset.
    { EMBER_LT(NativeCheck); if (!native_fixups_bound(fn)) return false; }
    std::vector<uint8_t> image = fn.bytes;
    image.insert(image.end(), fn.rodata.begin(), fn.rodata.end());
    if (!fn.rodata.empty()) {
        for (const auto& af : fn.abs_fixups) if (af.kind == AbsFixup::FunctionRodataBase && uint64_t(af.code_offset)+8 <= image.size()) {
            uint64_t v = 0; // patched after RW allocation below
            for(int i=0;i<8;++i) image[af.code_offset+i]=uint8_t(v>>(8*i));
        }
        // RAII: the RW page is restored to W^X and freed on every early exit
        // (including an exception) until it is sealed and released.
        ScopedExecPage page(image);
        if (!page) return false;
        uint8_t* bytes=static_cast<uint8_t*>(page.get());
        // Bounds-check symmetric with pass 1 above: a malformed fixup with
        // code_offset+8 > image.size() must not write past the allocated page.
        for(const auto& af:fn.abs_fixups) if(af.kind==AbsFixup::FunctionRodataBase && uint64_t(af.code_offset)+8 <= image.size() && uint64_t(af.addend) <= fn.rodata.size()) {
            uint64_t v=reinterpret_cast<uintptr_t>(bytes+fn.bytes.size()+af.addend);
            for(int i=0;i<8;++i)bytes[af.code_offset+i]=uint8_t(v>>(8*i));
        }
        if(!page.seal()) return false;
        fn.exec=fn.entry=page.release();
        if (fn.debug_locs) { EMBER_LT(DbgLocs); debug_locs_register(fn.exec, fn.bytes.size(), fn.debug_locs); }
        return true;
    }
    fn.exec = alloc_executable(fn.bytes);
    fn.entry = fn.exec;
    if (fn.exec && fn.debug_locs) { EMBER_LT(DbgLocs); debug_locs_register(fn.exec, fn.bytes.size(), fn.debug_locs); }
    return fn.exec != nullptr;
}

void* finalize_image(std::vector<CompiledFn>& fns, size_t* refused) {
    size_t none = 0;
    size_t& bad = refused ? *refused : none;
    bad = fns.size();
    constexpr size_t kAlign = 64, kPageStart = 4096;
    std::vector<size_t> at(fns.size());
    size_t total = 0;
    for (size_t i = 0; i < fns.size(); ++i) {
        const CompiledFn& fn = fns[i];
        if (fn.bytes.empty() || !native_fixups_bound(fn)) { bad = i; return nullptr; }   // as finalize(): never a call to address 0
        const size_t n = fn.bytes.size() + fn.rodata.size();
        if (n > SIZE_MAX / 2 - kAlign - kPageStart - total) return nullptr;
        if (fn.page_start) total = (total + (kPageStart - 1)) & ~(kPageStart - 1);   // (the mapping itself starts on a page)
        at[i] = total;
        total = (total + n + (kAlign - 1)) & ~(kAlign - 1);
    }
    if (total == 0) return nullptr;
    ScopedExecPage page(alloc_executable_image(total), total);   // writable until it is sealed; freed on every early way out
    if (!page) return nullptr;
    uint8_t* const base = static_cast<uint8_t*>(page.get());
    for (size_t i = 0; i < fns.size(); ++i) {
        const CompiledFn& fn = fns[i];
        uint8_t* const p = base + at[i];
        const size_t code = fn.bytes.size(), n = code + fn.rodata.size();
        std::memcpy(p, fn.bytes.data(), code);
        if (!fn.rodata.empty()) {
            std::memcpy(p + code, fn.rodata.data(), fn.rodata.size());
            for (const AbsFixup& af : fn.abs_fixups)
                if (af.kind == AbsFixup::FunctionRodataBase && uint64_t(af.code_offset) + 8 <= n && uint64_t(af.addend) <= fn.rodata.size()) {
                    const uint64_t v = reinterpret_cast<uintptr_t>(p + code + af.addend);
                    for (int k = 0; k < 8; ++k) p[af.code_offset + size_t(k)] = uint8_t(v >> (8 * k));
                }
        }
#if defined(__x86_64__) || defined(_M_X64)
        const size_t end = i + 1 < fns.size() ? at[i + 1] : total;
        std::memset(p + n, 0xCC, end - at[i] - n);   // int3; on AArch64 the zeros of a fresh mapping are `udf #0`
#endif
    }
    if (!page.seal()) return nullptr;
    for (size_t i = 0; i < fns.size(); ++i) fns[i].entry = base + at[i];
    try {
        for (const CompiledFn& fn : fns)
            if (fn.debug_locs) debug_locs_register(fn.entry, fn.bytes.size(), fn.debug_locs);
    } catch (...) {   // no memory for the registry: no table may stay for code that is about to be unmapped
        for (CompiledFn& fn : fns) { debug_locs_unregister(fn.entry); fn.entry = nullptr; }
        throw;
    }
    return page.release();
}

void free_image(void* image, const std::vector<CompiledFn>& fns) {
    if (!image) return;
    for (const CompiledFn& fn : fns)
        if (fn.entry && fn.debug_locs) debug_locs_unregister(fn.entry);
    free_executable(image);
}

int64_t call_i64_i64_i64(void* entry, int64_t a, int64_t b) {
    using F = int64_t(*)(int64_t, int64_t);
    return reinterpret_cast<F>(entry)(a, b);
}

int64_t call_i64_i64(void* entry) {
    using F = int64_t(*)();
    return reinterpret_cast<F>(entry)();
}

CompiledFn compile_native_passthrough_2arg(void* native_fn) {
    // fn(p: i64, a: i64) -> i64 { return native(p, a); }
    // Win64: p=rcx, a=rdx, 32B shadow space.
    // SysV:  p=rdi, a=rsi, 0 shadow space, %rsp 16B aligned after push rbp.
    X64Emitter e;
#if defined(__linux__) && defined(__x86_64__)
    e.endbr64();
#endif
    e.push(Reg::rbp);
    e.mov_reg_reg(Reg::rbp, Reg::rsp);
#if defined(__linux__) && defined(__x86_64__)
    e.mov_reg_imm64(Reg::r11, int64_t(native_fn));
    e.xor_eax_eax();                            // %al = 0 (no XMM args)
    e.call_reg(Reg::r11);
#else
    e.sub_reg_imm32(Reg::rsp, 32);              // shadow space
    e.mov_reg_imm64(Reg::rax, int64_t(native_fn));
    e.call_reg(Reg::rax);
#endif
    e.mov_reg_reg(Reg::rsp, Reg::rbp);          // restore
    e.pop(Reg::rbp);
    e.ret();
    return CompiledFn{"native_call2", std::move(e.code), nullptr, nullptr};
}

// ─── K5: host-entry shape of a script function (portable) ──────────────────
// Field reads only (no out-of-line Type methods), so the core lib does not
// pick up a frontend link dependency. The rules are the hosts' K5 rules
// (lifecycle.hpp host_param_ok / host_return_ok) so the safe keyed API and
// the hosts accept exactly the same signatures:
//   param:  a full-width plain i64/u64 (never bool / a narrow integer /
//           typed enum / float / slice / array / struct / lambda / fn handle):
//           the thunk hands over a raw 64-bit host word, which a narrow or
//           bool param would carry out of its declared range;
//   return: void, bool, or an integer (a typed enum is an integer here) —
//           one GP word; float / struct / slice / lambda / fn-handle returns
//           are not returned in the GP register the thunk reads.
namespace {
bool entry_type_aggregate_or_handle(const Type& t) {
    return !t.struct_name.empty() || t.is_slice || t.array_len != 0 ||
           t.is_fn_handle || t.is_cross_module_handle || t.is_lambda;
}
bool entry_param_host_ok(const Type* t) {
    if (!t || entry_type_aggregate_or_handle(*t) || !t->enum_name.empty()) return false;
    return t->prim == Prim::I64 || t->prim == Prim::U64;
}
EntryRetKind entry_ret_kind(const Type* t) {
    if (!t) return EntryRetKind::Void;
    if (entry_type_aggregate_or_handle(*t)) return EntryRetKind::Other;
    switch (t->prim) {
    case Prim::Void:
        return EntryRetKind::Void;
    case Prim::Bool:
    case Prim::I8: case Prim::I16: case Prim::I32: case Prim::I64:
    case Prim::U8: case Prim::U16: case Prim::U32: case Prim::U64:
        return EntryRetKind::GpScalar;   // typed enums included
    default:
        return EntryRetKind::Other;      // f32 / f64
    }
}
} // namespace

EntryShape entry_shape_of(const FuncDecl& fn) {
    EntryShape s;
    s.recorded = 1;
    s.param_count = uint8_t(fn.params.size() > 255 ? 255 : fn.params.size());
    // A lambda body's params[0] is the hidden __env pointer and a coroutine
    // body is entered through its own resume path: neither is a host entry.
    bool all = !fn.is_lambda && !fn.is_coroutine;
    for (const auto& p : fn.params)
        if (!entry_param_host_ok(p.ty.get())) { all = false; break; }
    s.all_gp_scalar = all ? 1 : 0;
    s.ret = entry_ret_kind(fn.ret.get());
    return s;
}

bool record_entry_shapes(ModuleInstance& inst, const std::vector<FuncDecl>& funcs) {
    size_t n = inst.logical_slot_count;
    for (const auto& f : funcs) {
        if (f.slot < 0 || f.slot >= (1 << 24)) return false;
        if (size_t(f.slot) + 1 > n) n = size_t(f.slot) + 1;
    }
    std::vector<EntryShape> shapes(n);   // unrecorded by default
    for (const auto& f : funcs) shapes[size_t(f.slot)] = entry_shape_of(f);
    inst.record_storage.entry_shapes = std::move(shapes);
    // An identity record already assembled over this instance's own storage
    // picks the shapes up in place (the host calls this before first use).
    if (inst.record.mode == DispatchMode::Identity && inst.record.logical_routes &&
        inst.record.logical_routes == inst.record_storage.routes.data()) {
        const auto& es = inst.record_storage.entry_shapes;
        for (size_t i = 0; i < inst.record_storage.routes.size(); ++i)
            inst.record_storage.routes[i].host_shape = i < es.size() ? es[i] : EntryShape{};
    }
    return true;
}

ExtensionResult<uint64_t> keyed_dispatch_route_word(const DispatchKeyAdapter& adapter,
                                                    const std::string& module_id,
                                                    uint32_t strategy_version) {
    // ModuleInstance carries no layout version today, so the version folded
    // into the word is the literal 1 on both the build (via this helper) and
    // the runtime (derive_route_word below) side.
    return adapter.route_word(ModuleId{module_id, 1}, strategy_version, "ember/dispatch");
}

// v1.0 thread-safety (Option B1): raw calls into JIT'd entries with context_t*
// installed in r14.  These are deliberately out-of-line ABI thunks: as normal
// exported Win64 functions they preserve the caller's incoming nonvolatile r14,
// reserve 32 bytes of shadow space, and keep rsp 16-byte aligned at the JIT call.
// They do NOT reset context state or establish a setjmp checkpoint.
//
// F190: the x86-64 JIT and these thunks use the Win64 convention (args in
// rcx/rdx/r8/r9, natives called Win64-style). On a SysV x86-64 host (Linux)
// the C++ caller passes args in rdi/rsi, so the thunk would jump through a
// stale rcx. Linux x86-64 therefore takes the fail-closed stub branch below
// (every execution entry point throws / reports "not supported"). Intel macOS
// links only with the asm-label patch the x86 test mirror applies (it is a
// test harness, not a supported host).
//
// Defence in depth (F58): every unused GENERAL-PURPOSE argument register
// (rcx/rdx/r8/r9) is zeroed before the JIT call, so a callee whose declared
// signature does not match the thunk reads 0 instead of the entry address, the
// context pointer or the route word. KNOWN GAP (RV18, round 3; not parity with
// darwin_arm64_thunks.S, which also zeroes v0..v7, and linux_x64_thunks.S, which
// zeroes xmm0..xmm7): all nine Win64 thunks below scrub xmm0..xmm3 before
// entering script code so a host that bypasses K5 cannot leak FP/SIMD arg
// state into f32/f64 entry parameters.
#if defined(__GNUC__) && defined(__x86_64__) && !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP)
#if !defined(__linux__)
extern "C" int64_t ember_call_void_thunk(void*, context_t*);
extern "C" int64_t ember_call_i64_thunk(void*, context_t*, int64_t);
extern "C" int64_t ember_call_i64_i64_thunk(void*, context_t*, int64_t, int64_t);

asm(
    ".text\n"
    ".p2align 4\n"
    ".globl ember_call_void_thunk\n"
    "ember_call_void_thunk:\n"
    "  pushq %r14\n"             // entry rsp%16=8; push -> aligned
    "  subq $32, %rsp\n"         // mandatory Win64 shadow space
    "  movq %rcx, %r11\n"        // entry
    "  movq %rdx, %r14\n"        // B1 context
    "  xorl %ecx, %ecx\n"        // no JIT args: zero all four arg registers
    "  xorl %edx, %edx\n"
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  addq $32, %rsp\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_call_i64_thunk\n"
    "ember_call_i64_thunk:\n"
    "  pushq %r14\n"
    "  subq $32, %rsp\n"
    "  movq %rcx, %r11\n"        // entry
    "  movq %rdx, %r14\n"        // B1 context
    "  movq %r8, %rcx\n"         // JIT arg 0
    "  xorl %edx, %edx\n"        // unused arg registers
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  addq $32, %rsp\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_call_i64_i64_thunk\n"
    "ember_call_i64_i64_thunk:\n"
    "  pushq %r14\n"
    "  subq $32, %rsp\n"
    "  movq %rcx, %r11\n"        // entry
    "  movq %rdx, %r14\n"        // B1 context
    "  movq %r8, %rcx\n"         // JIT arg 0
    "  movq %r9, %rdx\n"         // JIT arg 1
    "  xorl %r8d, %r8d\n"        // unused arg registers
    "  xorl %r9d, %r9d\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  addq $32, %rsp\n"
    "  popq %r14\n"
    "  retq\n"
);

int64_t ember_call_void(void* entry, context_t* ctx) {
    engine_arm_stack_limit(ctx);
    return ember_call_void_thunk(entry, ctx);
}
int64_t ember_call_i64(void* entry, context_t* ctx, int64_t a) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_thunk(entry, ctx, a);
}
int64_t ember_call_i64_i64(void* entry, context_t* ctx, int64_t a, int64_t b) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_i64_thunk(entry, ctx, a, b);
}

// ============================================================================
// Red 5 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §6.3, §6.4, §6.5,
//   §9.8): the keyed outer thunks + keyed re-entry thunks + test asm helpers.
//
// The keyed thunks install r14 = context_t* and r15 = transient route word,
// invoke the JIT'd entry, clear the transient r15 (xor r15,r15) BEFORE restoring
// the caller's original r14/r15, and return. They are out-of-line Win64
// functions: as exported Win64 callees they preserve the caller's incoming
// nonvolatile r14/r15 (pushed/popped), reserve 32 bytes of shadow space below
// the JIT call, and keep rsp 16-byte aligned at the JIT call. Two pushes (r14,
// r15) + sub $40 (32 shadow + 8 align pad) keeps rsp%16==0 at the call: entry
// rsp%16==8 (after `call`), push r14 -> 0, push r15 -> 8, sub 40 -> 0.
//
// The re-entry thunks (ember_keyed_reentry_*) share the exact same install/
// clean/restore sequence but take the route word as an explicit argument
// (the outer thunk's route word, captured by a re-entrant native). They do NOT
// derive or checkpoint — the enclosing outer call's checkpoint is still live.
//
// Argument mapping (Win64):
//   void_thunk(entry, ctx, route_word):       rcx=entry rdx=ctx r8=route_word
//   i64_thunk(entry, ctx, a, route_word):    rcx=entry rdx=ctx r8=a r9=route_word
//   i64_i64_thunk(entry, ctx, a, b, rw):     rcx=entry rdx=ctx r8=a r9=b rw=[rsp+0x28]
//
// After push r14; push r15; sub $40: rsp = entry - 56, so the 5th arg (rw) is
// at [rsp + 0x60] for the i64_i64 form (entry+0x28 = rsp+56+0x28 = rsp+0x60).
//
// F58 defence in depth: unused argument registers are zeroed (a mismatched
// callee never sees &ctx or the transient route word as an argument) and the
// 8-byte alignment pad — the callee's 5th argument word — is zeroed too.
// ============================================================================
extern "C" int64_t ember_keyed_void_thunk(void*, context_t*, uint64_t);
extern "C" int64_t ember_keyed_i64_thunk(void*, context_t*, int64_t, uint64_t);
extern "C" int64_t ember_keyed_i64_i64_thunk(void*, context_t*, int64_t, int64_t, uint64_t);
extern "C" int64_t ember_keyed_reentry_void_thunk(void*, context_t*, uint64_t);
extern "C" int64_t ember_keyed_reentry_i64_thunk(void*, context_t*, int64_t, uint64_t);
extern "C" int64_t ember_keyed_reentry_i64_i64_thunk(void*, context_t*, int64_t, int64_t, uint64_t);

asm(
    ".text\n"
    ".p2align 4\n"
    ".globl ember_keyed_void_thunk\n"
    "ember_keyed_void_thunk:\n"
    "  pushq %r14\n"                  // caller r14
    "  pushq %r15\n"                  // caller r15
    "  subq $40, %rsp\n"              // 32 shadow + 8 align (rsp%16==0 at call)
    "  movq %rcx, %r11\n"             // entry
    "  movq %rdx, %r14\n"             // context_t*
    "  movq %r8, %r15\n"              // transient route word
    "  xorl %ecx, %ecx\n"             // no JIT args: zero the arg registers
    "  xorl %edx, %edx\n"
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"           // zero the align pad (callee's 5th arg word)
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"             // §6.3 step 5: clear transient r15 BEFORE restore
    "  addq $40, %rsp\n"
    "  popq %r15\n"                   // restore caller r15
    "  popq %r14\n"                   // restore caller r14
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_keyed_i64_thunk\n"
    "ember_keyed_i64_thunk:\n"
    "  pushq %r14\n"
    "  pushq %r15\n"
    "  subq $40, %rsp\n"
    "  movq %rcx, %r11\n"             // entry
    "  movq %rdx, %r14\n"             // context_t*
    "  movq %r9, %r15\n"              // transient route word (4th arg)
    "  movq %r8, %rcx\n"              // JIT arg 0 (a)
    "  xorl %edx, %edx\n"             // unused arg registers
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"
    "  addq $40, %rsp\n"
    "  popq %r15\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_keyed_i64_i64_thunk\n"
    "ember_keyed_i64_i64_thunk:\n"
    "  pushq %r14\n"
    "  pushq %r15\n"
    "  subq $40, %rsp\n"
    // 5th arg (route_word) was at entry [rsp+0x28]; now at [rsp+0x60].
    "  movq 0x60(%rsp), %r15\n"       // transient route word
    "  movq %rcx, %r11\n"             // entry
    "  movq %rdx, %r14\n"             // context_t*
    "  movq %r8, %rcx\n"              // JIT arg 0 (a)
    "  movq %r9, %rdx\n"              // JIT arg 1 (b)
    "  xorl %r8d, %r8d\n"             // unused arg registers
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"
    "  addq $40, %rsp\n"
    "  popq %r15\n"
    "  popq %r14\n"
    "  retq\n"
    // ─── Re-entry thunks (§6.5): same install/clean/restore, route word as arg. ──
    ".p2align 4\n"
    ".globl ember_keyed_reentry_void_thunk\n"
    "ember_keyed_reentry_void_thunk:\n"
    "  pushq %r14\n"
    "  pushq %r15\n"
    "  subq $40, %rsp\n"
    "  movq %rcx, %r11\n"
    "  movq %rdx, %r14\n"
    "  movq %r8, %r15\n"
    "  xorl %ecx, %ecx\n"
    "  xorl %edx, %edx\n"
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"
    "  addq $40, %rsp\n"
    "  popq %r15\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_keyed_reentry_i64_thunk\n"
    "ember_keyed_reentry_i64_thunk:\n"
    "  pushq %r14\n"
    "  pushq %r15\n"
    "  subq $40, %rsp\n"
    "  movq %rcx, %r11\n"
    "  movq %rdx, %r14\n"
    "  movq %r9, %r15\n"
    "  movq %r8, %rcx\n"
    "  xorl %edx, %edx\n"
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"
    "  addq $40, %rsp\n"
    "  popq %r15\n"
    "  popq %r14\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_keyed_reentry_i64_i64_thunk\n"
    "ember_keyed_reentry_i64_i64_thunk:\n"
    "  pushq %r14\n"
    "  pushq %r15\n"
    "  subq $40, %rsp\n"
    "  movq 0x60(%rsp), %r15\n"
    "  movq %rcx, %r11\n"
    "  movq %rdx, %r14\n"
    "  movq %r8, %rcx\n"
    "  movq %r9, %rdx\n"
    "  xorl %r8d, %r8d\n"
    "  xorl %r9d, %r9d\n"
    "  movq $0, 32(%rsp)\n"
    "  pxor %xmm0, %xmm0\n"
    "  pxor %xmm1, %xmm1\n"
    "  pxor %xmm2, %xmm2\n"
    "  pxor %xmm3, %xmm3\n"
    "  callq *%r11\n"
    "  xorq %r15, %r15\n"
    "  addq $40, %rsp\n"
    "  popq %r15\n"
    "  popq %r14\n"
    "  retq\n"
    // ─── Test asm helpers: read/set the caller's r15. ────────────────────
    ".p2align 4\n"
    ".globl ember_read_r15\n"
    "ember_read_r15:\n"
    "  movq %r15, %rax\n"
    "  retq\n"
    ".p2align 4\n"
    ".globl ember_set_r15\n"
    "ember_set_r15:\n"
    "  movq %rcx, %r15\n"
    "  retq\n"
);
#else
// Linux x86-64 (SysV AMD64): out-of-line thunks in src/linux_x64_thunks.S.
extern "C" int64_t ember_call_void_thunk(void*, context_t*);
extern "C" int64_t ember_call_i64_thunk(void*, context_t*, int64_t);
extern "C" int64_t ember_call_i64_i64_thunk(void*, context_t*, int64_t, int64_t);
extern "C" int64_t ember_keyed_void_thunk(void*, context_t*, uint64_t);
extern "C" int64_t ember_keyed_i64_thunk(void*, context_t*, int64_t, uint64_t);
extern "C" int64_t ember_keyed_i64_i64_thunk(void*, context_t*, int64_t, int64_t, uint64_t);
extern "C" int64_t ember_keyed_reentry_void_thunk(void*, context_t*, uint64_t);
extern "C" int64_t ember_keyed_reentry_i64_thunk(void*, context_t*, int64_t, uint64_t);
extern "C" int64_t ember_keyed_reentry_i64_i64_thunk(void*, context_t*, int64_t, int64_t, uint64_t);

int64_t ember_call_void(void* entry, context_t* ctx) {
    engine_arm_stack_limit(ctx);
    return ember_call_void_thunk(entry, ctx);
}
int64_t ember_call_i64(void* entry, context_t* ctx, int64_t a) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_thunk(entry, ctx, a);
}
int64_t ember_call_i64_i64(void* entry, context_t* ctx, int64_t a, int64_t b) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_i64_thunk(entry, ctx, a, b);
}
#endif

int64_t ember_keyed_reentry_void(void* entry, context_t* ctx, uint64_t route_word) {
    engine_arm_stack_limit(ctx);
    return ember_keyed_reentry_void_thunk(entry, ctx, route_word);
}
int64_t ember_keyed_reentry_i64(void* entry, context_t* ctx, int64_t a, uint64_t route_word) {
    engine_arm_stack_limit(ctx);
    return ember_keyed_reentry_i64_thunk(entry, ctx, a, route_word);
}
int64_t ember_keyed_reentry_i64_i64(void* entry, context_t* ctx, int64_t a, int64_t b,
                                    uint64_t route_word) {
    engine_arm_stack_limit(ctx);
    return ember_keyed_reentry_i64_i64_thunk(entry, ctx, a, b, route_word);
}

uint64_t ember_read_r15() {
    uint64_t v;
    __asm__ ("movq %%r15, %0" : "=r"(v));
    return v;
}
void ember_set_r15(uint64_t v) {
    __asm__ ("movq %0, %%r15" : : "r"(v));
}

// ─── Safe keyed host-to-script call APIs (§9.8, §6.3) ───────────────────────
//
// Red 8: the C++ wrappers now (a) resolve the logical entry through the
// instance's CURRENT immutable ModuleDispatchRecord + the transient provider-
// derived route word via the Red 4 resolver (NOT raw entry_table[logical_slot],
// §9.8); (b) hold the applicable hot-reload/generation guard from resolution
// through return or trap (§9.8, §12.4) — the guard is acquired BEFORE
// resolution and released on every normal AND trapped exit (longjmp skips
// destructors, so the guard is manually reset(), not plain RAII across a trap);
// and (c) set the current-keyed-runtime TLS on entry and clear it on every
// normal AND trapped exit so extension natives running under the thunk find
// THIS runtime's per-runtime state (§6.6, §10.3). The caller's r14/r15 are
// restored by the thunk (normal) or by this wrapper's own callee-saved
// prologue/epilogue (trap — the longjmp lands here, and the C++ epilogue
// restores the wrapper's callee-saved r14/r15, which are the caller's values).
//
// Fix round (engine group):
//   - K5/F58: before deriving the route word or resolving, the logical slot's
//     recorded host-entry shape (record.logical_routes[slot].host_shape) must
//     match the thunk arity. An UNRECORDED shape is refused (fail closed): the
//     host records shapes with record_entry_shapes (identity instances) or
//     ModuleCallable::host_shape (plan-built keyed records).
//   - F130: an Identity instance with no record gets one assembled lazily,
//     exactly once, under a lock, and published with a release store; a Keyed
//     instance without a record (or a record whose mode differs from
//     inst.mode) is refused — never silently resolved as identity over a
//     permuted table.
//   - F181: the checkpoint is installed on EVERY call (not gated on
//     inst.trap_stub, a host field unrelated to how the code was compiled);
//     a host checkpoint already armed on ctx is saved and restored on both
//     exits instead of being clobbered / cleared.
//   - F180: a context already inside a script call is refused (busy).
//   - F150: a call that returned normally after running the (returning) keyed
//     padding target reports trapped=true (KeyedDispatchPadding).
//
// `name` resolves against the instance's named_entries map (the host populates
// it from its compiled module's slots); "main" is the conventional entry.
//
// setjmp/longjmp UB note (§6.5, task constraint): no nontrivial C++ object
// with a destructor is allocated BETWEEN the setjmp and the longjmp. The
// generation guard (std::optional<ExecutionGuard>) is constructed BEFORE the
// setjmp (in the caller / before the core's setjmp), so it is not "between"
// setjmp and longjmp; its destructor runs when the frame is normally exited,
// and the manual reset() on the trapped path releases the domain before that.
// The saved jmp_buf / flags / active-context node are trivially destructible
// locals written only BEFORE the setjmp. `out` is a reference to the caller's
// CallResult (lives in the caller's frame, never unwound), so assigning its
// std::string fields after a longjmp is safe.
namespace {

// ─── Red 8: the current keyed-runtime TLS (§6.6, §10.3) ──────────────────────
// thread_local so two concurrently entered OS threads each see their OWN
// current runtime. It identifies a RUNTIME (a ModuleInstance*); it carries NO
// route material (a bare pointer, §6.4). The keyed host boundary sets it on
// entry and clears it on every normal/trapped exit. Extension natives consult
// it (via ember_current_keyed_runtime) to find the current runtime's
// RuntimeExtensionState. Null when no keyed runtime is active on this thread.
thread_local ModuleInstance* g_current_keyed_runtime = nullptr;

// F180: the contexts currently inside a safe keyed outer call on this thread.
// Each node lives in the wrapper's own frame (never in the abandoned script
// frames), so a trap longjmp back into the wrapper still pops its node.
struct ActiveKeyedCtx {
    const context_t* ctx;
    ActiveKeyedCtx* prev;
};
thread_local ActiveKeyedCtx* g_active_keyed_ctxs = nullptr;

// A context is busy when script frames are live on it (call_depth / catch
// stack non-zero — also the state a host leaves when it skipped
// reset_for_call() after a trap) or a safe keyed call on this thread is
// already using it.
bool keyed_context_busy(const context_t& ctx) {
    if (ctx.call_depth != 0 || ctx.catch_depth != 0) return true;
    for (const ActiveKeyedCtx* n = g_active_keyed_ctxs; n; n = n->prev)
        if (n->ctx == &ctx) return true;
    return false;
}
const char* const kBusyContextReason =
    "keyed call: context busy (already inside a script call, or not reset after a "
    "trap); natives re-enter through ember_keyed_reentry_*, never the outer-call APIs";

// F130: serializes lazy identity-record assembly (and explicit
// assemble_identity_dispatch_record calls) across threads.
std::mutex& record_assembly_mutex() {
    static std::mutex mu;
    return mu;
}

// Derive the route word once from the provider via the adapter. Fills `rw`
// and returns true on success; on failure fills `reason` and returns false
// (the thunk is never entered). Used by the call wrappers + the resolvers.
bool derive_route_word(ModuleInstance& inst, const DispatchKeyAdapter& adapter,
                       uint64_t& rw, std::string& reason) {
    auto r = keyed_dispatch_route_word(adapter, inst.module_id, inst.strategy_version);
    if (!r) {
        reason = r.error.has_value() ? r.error->message
                                      : std::string("route word derivation failed");
        return false;
    }
    rw = *r.value;
    return true;
}

// F130: make sure the instance carries a usable dispatch record. Returns null
// on success or a static diagnostic. Only an Identity instance is assembled
// lazily; the check-and-assemble runs once under record_assembly_mutex and the
// record is published by a release store of physical_slots (fast path: one
// acquire load).
bool assemble_identity_record_locked(ModuleInstance& inst);
const char* ensure_dispatch_record(ModuleInstance& inst) {
    if (!inst.entry_table) return "null entry table";
    if (__atomic_load_n(&inst.record.physical_slots, __ATOMIC_ACQUIRE) == nullptr &&
        inst.logical_slot_count > 0) {
        std::lock_guard<std::mutex> lk(record_assembly_mutex());
        if (inst.record.physical_slots == nullptr) {
            if (inst.mode != DispatchMode::Identity)
                return "keyed instance has no keyed dispatch record (install it before the first call)";
            if (!assemble_identity_record_locked(inst))
                return "identity dispatch record assembly failed";
        }
    }
    if (inst.record.mode != inst.mode)
        return "dispatch record mode does not match the instance mode";
    return nullptr;
}

// K5/F58: refuse a logical slot whose declared shape does not match the thunk
// arity (`argc` in [0, kMaxHostThunkArgs], or -1 = any thunk-enterable arity).
// Fail closed: an unrecorded shape (or a record without routes) is refused.
// An out-of-range slot is left to the resolver's structured rejection (it
// never reads past logical_slot_count).
const char* check_entry_shape(const ModuleDispatchRecord& rec, uint32_t slot, int argc) {
    if (argc > kMaxHostThunkArgs)
        return "keyed call: no fixed host thunk passes more than 2 arguments";
    if (slot >= rec.logical_slot_count) return nullptr;
    if (rec.logical_routes == nullptr)
        return "keyed call: dispatch record has no logical routes (no entry shapes)";
    const EntryShape& s = rec.logical_routes[slot].host_shape;
    if (!s.recorded)
        return "keyed call: entry signature not recorded (record_entry_shapes / "
               "ModuleCallable::host_shape); refusing a fixed-shape thunk call";
    if (!entry_shape_host_callable(s, argc))
        return "keyed call: entry's declared signature does not match the thunk "
               "(needs exactly the passed number of full-width i64/u64 params and a "
               "void, bool or integer return)";
    return nullptr;
}

const char* check_abi_fingerprint(const ModuleDispatchRecord& rec, const LogicalCallableId& id) {
    if (id.abi_fingerprint == 0) return nullptr;
    if (id.logical_slot >= rec.logical_slot_count || rec.logical_routes == nullptr) return nullptr;
    if (rec.logical_routes[id.logical_slot].abi_fingerprint != id.abi_fingerprint)
        return "keyed resolve: ABI fingerprint does not match the logical route";
    return nullptr;
}

std::string trap_reason_text(const context_t& ctx) {
    // GA-SAFE-03: effective_trap = the pending trap (OutOfMemory from an
    // extension store) when one was raised, else last_trap/last_error.
    const std::string& detail = effective_trap_detail(ctx);
    return detail.empty()
        ? std::string(trap_reason_str(effective_trap(ctx)))
        : (std::string(trap_reason_str(effective_trap(ctx))) + ": " + detail);
}

// The shared outer-call core. `entry` is a pre-resolved non-null entry pointer;
// `route_word` is the derived transient route word; `a`/`b` are the i64 args
// (0 for the void form); `argc` selects the thunk (0=void, 1=i64, 2=i64_i64).
// `guard` is the generation guard acquired by the caller BEFORE resolution
// (§9.8, §12.4) — the core releases it on every exit (normal + trap). The TLS
// current-keyed-runtime is set on entry and cleared on every exit. The guard
// is constructed in the CALLER's frame (before this core is entered, and before
// any setjmp here), so no nontrivial object is allocated between the setjmp and
// a longjmp in this frame — the setjmp/longjmp UB rule is respected.
int64_t __attribute__((noinline)) keyed_call_core(ModuleInstance& inst, void* entry, context_t& ctx,
                        uint64_t route_word, int64_t a, int64_t b, int argc,
                        CallResult& out,
                        std::optional<HotReloadDomain::ExecutionGuard>& guard) {
    // Red 8 §6.6/§10.3: identify THIS runtime on the TLS so extension natives
    // running under the thunk find the correct per-runtime state. Cleared on
    // every exit below (normal + trap). Carries NO route material.
    ModuleInstance* prev_runtime = g_current_keyed_runtime;
    // F181: keep whatever checkpoint the host armed on ctx; restored on exit.
    jmp_buf saved_checkpoint;
    std::memcpy(&saved_checkpoint, &ctx.checkpoint, sizeof(jmp_buf));
    const bool saved_has_checkpoint = ctx.has_checkpoint;
    // F180: mark ctx as inside a safe keyed call on this thread.
    ActiveKeyedCtx active{&ctx, g_active_keyed_ctxs};
    g_active_keyed_ctxs = &active;
    g_current_keyed_runtime = &inst;
    ctx.last_trap = TrapReason::None;   // F150: no stale reason from a prior call
    ctx.last_error.clear();
    clear_pending_trap(&ctx);   // GA-SAFE-03: nor a stale pending trap
    // GA-SAFE-03: extension stores charge this context's quota for the call.
    // Restored on both exits below (manual: the trap path longjmps back here).
    context_t* const prev_store_ctx = tls_store_context;
    tls_store_context = &ctx;
    // F181: ALWAYS establish the recoverable checkpoint. A module compiled
    // with a trap stub longjmps here on a trap; one compiled with ud2 traps
    // never reaches it (the setjmp is then simply unused).
    ctx.has_checkpoint = true;
    if (EMBER_SETJMP(ctx.checkpoint)) {
        // Trapped exit: the trap stub longjmp'd back here. Clear the TLS +
        // release the guard (longjmp skipped their normal cleanup). The
        // transient r15 was in the abandoned thunk frame; this wrapper's
        // callee-saved r14/r15 are the caller's values (restored by the
        // C++ epilogue at return), so the caller's registers survive and
        // the transient r15 is cleared (it never escaped the thunk frame).
        g_active_keyed_ctxs = active.prev;
        g_current_keyed_runtime = prev_runtime;
        guard.reset();
        out.ok = false;
        out.trapped = true;
        out.value = 0;
        out.reason = trap_reason_text(ctx);
        out.trap = effective_trap(ctx);    // TC42: before reset_for_call()
        out.loc = effective_trap_loc(ctx);        // GA-DIAG-04: before reset_for_call()
        ctx.reset_for_call();
        tls_store_context = prev_store_ctx;
        std::memcpy(&ctx.checkpoint, &saved_checkpoint, sizeof(jmp_buf));
        ctx.has_checkpoint = saved_has_checkpoint;
        return 0;
    }
    int64_t r = 0;
    switch (argc) {
    case 0:
        engine_arm_stack_limit(&ctx);
        r = ember_keyed_void_thunk(entry, &ctx, route_word);
        break;
    case 1:
        engine_arm_stack_limit(&ctx);
        r = ember_keyed_i64_thunk(entry, &ctx, a, route_word);
        break;
    case 2:
        engine_arm_stack_limit(&ctx);
        r = ember_keyed_i64_i64_thunk(entry, &ctx, a, b, route_word);
        break;
    }
    // Normal exit: clear the TLS + release the guard + restore the checkpoint.
    g_active_keyed_ctxs = active.prev;
    g_current_keyed_runtime = prev_runtime;
    guard.reset();
    tls_store_context = prev_store_ctx;
    std::memcpy(&ctx.checkpoint, &saved_checkpoint, sizeof(jmp_buf));
    ctx.has_checkpoint = saved_has_checkpoint;
    if (ctx.last_trap == TrapReason::KeyedDispatchPadding ||
        ctx.pending_trap != TrapReason::None) {
        // F150: the padding target records the reason and RETURNS a neutral
        // value; the call did not compute a real result. GA-SAFE-03: likewise
        // a pending trap (OutOfMemory) that no budget check turned into a trap.
        out.ok = false;
        out.trapped = true;
        out.value = 0;
        out.reason = trap_reason_text(ctx);
        out.trap = effective_trap(ctx);    // TC42
        out.loc = effective_trap_loc(ctx);        // GA-DIAG-04: before reset_for_call()
        ctx.reset_for_call();
        return 0;
    }
    out.ok = true;
    out.trapped = false;
    out.value = r;
    out.reason.clear();
    out.trap = TrapReason::None;
    return r;
}

} // namespace

// ─── Red 8: the current keyed-runtime TLS accessor (§6.6, §10.3) ────────────
// g_current_keyed_runtime lives in the anonymous namespace above (inside
// ember); reachable here by unqualified name. Carries NO route material.
struct ModuleInstance* ember_current_keyed_runtime() noexcept {
    return g_current_keyed_runtime;
}

// ─── Red 8: assemble an identity ModuleDispatchRecord on a ModuleInstance ──
// (§9.8, §10.1). Builds a minimal identity record over the instance's borrowed
// entry_table + counts: one identity domain covering [0, logical_slot_count),
// logical routes where route[i].logical_slot == i, an all-set allowlist, and
// the physical slot storage pointing at the instance's entry_table. The keyed
// resolver then resolves a logical slot through the record (identity mode ->
// physical_slots[logical_slot]) instead of raw entry_table[logical_slot].
//
// F130: serialized against the lazy assembly in the safe API; refuses a
// Keyed instance; idempotent (no mutation) when the instance already carries
// the identity record it would build, so a second caller can never free the
// route vectors a concurrent call is reading; publishes physical_slots LAST
// with a release store. Re-assembling over a CHANGED table/count is only valid
// while no call is using the instance.
bool assemble_identity_dispatch_record(ModuleInstance& inst) {
    std::lock_guard<std::mutex> lk(record_assembly_mutex());
    return assemble_identity_record_locked(inst);
}

namespace {
bool assemble_identity_record_locked(ModuleInstance& inst) {
    // Require a borrowed entry table + a nonzero logical count to assemble.
    if (!inst.entry_table) return false;
    if (inst.mode != DispatchMode::Identity) return false;   // F130: never identity-over-keyed
    const uint32_t n = inst.logical_slot_count;
    // Idempotent: already assembled over this very table + count.
    if (n > 0 && inst.record.mode == DispatchMode::Identity &&
        inst.record.physical_slots == inst.entry_table->slots.data() &&
        inst.record.logical_slot_count == n &&
        inst.record.logical_routes == inst.record_storage.routes.data()) {
        return true;
    }
    std::vector<EntryShape> shapes = std::move(inst.record_storage.entry_shapes);
    if (n == 0) {
        // An empty module: an all-zero record (no routes, no domains, no
        // allowlist). Resolution of any logical slot fails cleanly.
        inst.record_storage = RecordBuilderStorage{};
        inst.record_storage.entry_shapes = std::move(shapes);
        inst.record = ModuleDispatchRecord{};
        inst.record.mode = DispatchMode::Identity;
        inst.record.physical_slots = nullptr;
        inst.record.physical_slot_count = 0;
        inst.record.logical_slot_count = 0;
        return true;
    }
    // The record borrows entry_table->slots as its physical table, so the
    // claimed slot count must not exceed it (else the resolver reads past it).
    if (size_t(n) > inst.entry_table->slots.size()) {
        inst.record_storage.entry_shapes = std::move(shapes);
        return false;
    }
    // Unpublish first (a re-assembly over a changed table), then rebuild.
    __atomic_store_n(&inst.record.physical_slots,
                     static_cast<const std::atomic<void*>*>(nullptr), __ATOMIC_RELEASE);
    inst.record_storage = RecordBuilderStorage{};
    inst.record_storage.entry_shapes = std::move(shapes);
    // One identity domain covering every logical slot (identity mode does not
    // permute; the domain is metadata the resolver cross-checks the route
    // against, so a real + complete record is assembled, not a degenerate one).
    DispatchDomain dom{};
    dom.module_id = inst.module_id;
    dom.visibility = Visibility::Public;
    dom.calling_mode = CallingMode::LegacyContext;
    dom.abi_fingerprint = 0;          // identity record: no per-domain ABI gate
    dom.dispatch_domain = "";
    dom.domain_salt = 0;              // identity mode does not permute (no salt)
    dom.strategy_version = inst.strategy_version;
    dom.physical_base = 0;
    dom.physical_count = n;
    dom.logical_count = n;
    dom.padding_count = 0;
    dom.padding_ordinal = n;          // no padding in identity mode
    dom.logical_slots.resize(n);
    for (uint32_t i = 0; i < n; ++i) dom.logical_slots[i] = i;
    inst.record_storage.domains.clear();
    inst.record_storage.domains.push_back(std::move(dom));
    // Logical routes: route[i].logical_slot == i, domain 0, ordinal i.
    const auto& es = inst.record_storage.entry_shapes;
    inst.record_storage.routes.clear();
    inst.record_storage.routes.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        LogicalRoute& r = inst.record_storage.routes[i];
        r.logical_slot = i;
        r.domain_index = 0;
        r.ordinal = i;
        r.abi_fingerprint = 0;
        r.visibility = Visibility::Public;
        r.calling_mode = CallingMode::LegacyContext;
        r.dispatch_domain = "";
        r.host_shape = i < es.size() ? es[i] : EntryShape{};   // K5
    }
    // Allowlist: every logical slot is a registered callable (all-set).
    inst.record_storage.allowlist.assign((size_t(n) + 7) / 8, 0);
    for (uint32_t i = 0; i < n; ++i)
        inst.record_storage.allowlist[size_t(i) / 8] |= uint8_t(1u << (i % 8));
    // Physical slot storage: identity mode borrows the instance's entry_table
    // storage directly (the DispatchTable's public atomic slots vector). The
    // record's physical_slots points at slots.data(); publication semantics
    // are the table's. (record_storage.storage is left empty — the borrowed
    // table owns the atomic slots; the record only borrows the base pointer.)
    ModuleDispatchRecord& rec = inst.record;
    rec.mode = DispatchMode::Identity;
    rec.strategy_version = inst.strategy_version;
    rec.physical_slot_count = n;
    rec.logical_slot_count = n;
    rec.logical_routes = inst.record_storage.routes.data();
    rec.domains = inst.record_storage.domains.data();
    rec.domain_count = 1;
    rec.logical_allowlist = inst.record_storage.allowlist.data();
    rec.logical_allowlist_bytes = uint32_t(inst.record_storage.allowlist.size());
    // Identity mode needs no per-physical-slot descriptors; leave them null.
    rec.physical_descriptors = nullptr;
    rec.physical_descriptor_count = 0;
    rec.padding_trap_target = nullptr;
    // Publish LAST: the fast-path acquire load of physical_slots then sees a
    // fully built record.
    __atomic_store_n(&rec.physical_slots, inst.entry_table->slots.data(), __ATOMIC_RELEASE);
    return true;
}
} // namespace

// ─── Red 8: structured keyed entry resolvers (§9.8) ────────────────────────
// These hold the generation guard for the duration of the resolution ONLY —
// the guard is released before the pointer is returned, so a returned pointer
// that ESCAPES the resolver is NOT protected by it. A host that lets the
// pointer escape MUST use resolve_entry_keyed_leased (which holds the guard
// across body) or take its own guard — never assume this guard outlives the
// call (§12.4, task constraint: do not falsely claim a dropped guard protects
// an escaped pointer).
ExtensionResult<void*> resolve_entry_keyed(ModuleInstance& inst,
                                           const LogicalCallableId& id,
                                           const DispatchKeyAdapter& adapter,
                                           int expected_argc) {
    if (const char* e = ensure_dispatch_record(inst))
        return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve", e);
    // K5: the pointer escapes to the host, which can only enter it through a
    // fixed-shape thunk: refuse a non-thunk-enterable declared signature.
    if (const char* e = check_entry_shape(inst.record, id.logical_slot,
                                          expected_argc < 0 ? -1 : expected_argc))
        return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve", e);
    if (const char* e = check_abi_fingerprint(inst.record, id))
        return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve", e);
    uint64_t rw = 0;
    std::string reason;
    if (!derive_route_word(inst, adapter, rw, reason)) {
        return make_extension_result_error<void*>(
            "ember-keyed-dispatch", "resolve", reason);
    }
    // Hold the generation guard across the resolution (§9.8, §12.4). Acquired
    // before the resolve, released before return. The route word is transient.
    std::optional<HotReloadDomain::ExecutionGuard> guard;
    if (inst.reload_domain) guard.emplace(inst.reload_domain->guard());
    auto sr = resolve_keyed_dispatch(&inst.record, id.logical_slot, rw);
    guard.reset();
    return sr;
}

ExtensionResult<void*> resolve_entry_by_name_keyed(ModuleInstance& inst,
                                                   std::string_view name,
                                                   const DispatchKeyAdapter& adapter,
                                                   int expected_argc) {
    auto it = inst.named_entries.find(std::string(name));
    if (it == inst.named_entries.end()) {
        return make_extension_result_error<void*>(
            "ember-keyed-dispatch", "resolve",
            "keyed call: entry '" + std::string(name) + "' not found in module '" +
            inst.module_id + "'");
    }
    LogicalCallableId id{it->second, 0};
    return resolve_entry_keyed(inst, id, adapter, expected_argc);
}

// ─── Red 8: the lifetime-safe scoped-lease resolver (§9.8, §12.4) ───────────
// Holds the generation guard for the duration of body(lease) and releases it
// on normal return OR a recovered trap inside body. F185: body invokes the
// entry only through the lease, which installs r14/r15 through the keyed thunk
// (a raw call would leave r15 unset) and checks the recorded entry shape.
bool KeyedLease::shape_ok(int argc) {
    // Fail closed: an unrecorded shape is never entered (K5).
    return entry_shape_host_callable(shape_, argc);
}
int64_t KeyedLease::invoke_void() {
    if (!entry_ || !ctx_ || !shape_ok(0)) { rejected_ = true; return 0; }
    engine_arm_stack_limit(ctx_);
    return ember_keyed_void_thunk(entry_, ctx_, route_word_);
}
int64_t KeyedLease::invoke_i64(int64_t a) {
    if (!entry_ || !ctx_ || !shape_ok(1)) { rejected_ = true; return 0; }
    engine_arm_stack_limit(ctx_);
    return ember_keyed_i64_thunk(entry_, ctx_, a, route_word_);
}
int64_t KeyedLease::invoke_i64_i64(int64_t a, int64_t b) {
    if (!entry_ || !ctx_ || !shape_ok(2)) { rejected_ = true; return 0; }
    engine_arm_stack_limit(ctx_);
    return ember_keyed_i64_i64_thunk(entry_, ctx_, a, b, route_word_);
}

LeaseResult resolve_entry_keyed_leased(ModuleInstance& inst,
                                       const LogicalCallableId& id,
                                       context_t& ctx, int64_t arg,
                                       KeyedLeaseBody body,
                                       const DispatchKeyAdapter& adapter) {
    LeaseResult out;
    if (!body) {
        out.reason = "keyed lease: null body"; return out;
    }
    if (keyed_context_busy(ctx)) { out.reason = kBusyContextReason; return out; }
    if (const char* e = ensure_dispatch_record(inst)) {
        out.reason = std::string("keyed lease: ") + e; return out;
    }
    // K5: lease.entry() hands the pointer to host code, so (like
    // resolve_entry_keyed) refuse a slot no fixed thunk can enter; each
    // invoke then checks its exact arity.
    if (const char* e = check_entry_shape(inst.record, id.logical_slot, -1)) {
        out.reason = std::string("keyed lease: ") + e; return out;
    }
    if (const char* e = check_abi_fingerprint(inst.record, id)) { out.reason = e; return out; }
    uint64_t rw = 0;
    std::string reason;
    if (!derive_route_word(inst, adapter, rw, reason)) {
        out.reason = reason; return out;
    }
    // Acquire the generation guard BEFORE resolution (§9.8, §12.4) and hold it
    // across body. Constructed before the setjmp below so no nontrivial object
    // is allocated between the setjmp and a longjmp (UB rule respected).
    std::optional<HotReloadDomain::ExecutionGuard> guard;
    if (inst.reload_domain) guard.emplace(inst.reload_domain->guard());
    auto sr = resolve_keyed_dispatch(&inst.record, id.logical_slot, rw);
    if (!sr) {
        guard.reset();
        out.reason = sr.error.has_value() ? sr.error->message : std::string("resolve failed");
        return out;
    }
    void* entry = *sr.value;
    if (!entry) { guard.reset(); out.reason = "keyed lease: resolved entry is null"; return out; }
    // The lease (trivially destructible; written before the setjmp — body's
    // invokes only flip `rejected_`, read on the normal path).
    KeyedLease lease;
    lease.entry_ = entry;
    lease.ctx_ = &ctx;
    lease.route_word_ = rw;
    if (id.logical_slot < inst.record.logical_slot_count && inst.record.logical_routes)
        lease.shape_ = inst.record.logical_routes[id.logical_slot].host_shape;
    rw = 0;
    // Identify THIS runtime on the TLS for body (extension natives may run).
    ModuleInstance* prev_runtime = g_current_keyed_runtime;
    jmp_buf saved_checkpoint;                       // F181
    std::memcpy(&saved_checkpoint, &ctx.checkpoint, sizeof(jmp_buf));
    const bool saved_has_checkpoint = ctx.has_checkpoint;
    ActiveKeyedCtx active{&ctx, g_active_keyed_ctxs};   // F180
    g_active_keyed_ctxs = &active;
    g_current_keyed_runtime = &inst;
    ctx.last_trap = TrapReason::None;
    ctx.last_error.clear();
    clear_pending_trap(&ctx);                       // GA-SAFE-03
    context_t* const prev_store_ctx = tls_store_context;   // restored on both exits
    tls_store_context = &ctx;
    ctx.has_checkpoint = true;                      // F181: always
    if (EMBER_SETJMP(ctx.checkpoint)) {
        // Trapped inside body: clean TLS + guard (longjmp skipped them).
        g_active_keyed_ctxs = active.prev;
        g_current_keyed_runtime = prev_runtime;
        guard.reset();
        out.ok = false;
        out.trapped = true;
        out.reason = trap_reason_text(ctx);
        out.trap = effective_trap(ctx);    // TC42: before reset_for_call()
        out.loc = effective_trap_loc(ctx);        // GA-DIAG-04: before reset_for_call()
        ctx.reset_for_call();
        tls_store_context = prev_store_ctx;
        std::memcpy(&ctx.checkpoint, &saved_checkpoint, sizeof(jmp_buf));
        ctx.has_checkpoint = saved_has_checkpoint;
        return out;
    }
    int64_t v = body(lease, arg);
    lease.route_word_ = 0;
    lease.entry_ = nullptr;
    g_active_keyed_ctxs = active.prev;
    g_current_keyed_runtime = prev_runtime;
    guard.reset();
    tls_store_context = prev_store_ctx;
    std::memcpy(&ctx.checkpoint, &saved_checkpoint, sizeof(jmp_buf));
    ctx.has_checkpoint = saved_has_checkpoint;
    if (lease.rejected_) {
        out.reason = "keyed lease: invoke refused (entry's declared signature does not "
                     "match the invoke arity / thunk shape)";
        if (ctx.last_trap == TrapReason::KeyedDispatchPadding) ctx.reset_for_call();
        return out;
    }
    if (ctx.last_trap == TrapReason::KeyedDispatchPadding ||
        ctx.pending_trap != TrapReason::None) {   // F150 (+ GA-SAFE-03 pending)
        out.ok = false;
        out.trapped = true;
        out.reason = trap_reason_text(ctx);
        out.trap = effective_trap(ctx);    // TC42
        out.loc = effective_trap_loc(ctx);        // GA-DIAG-04: before reset_for_call()
        ctx.reset_for_call();
        return out;
    }
    out.ok = true;
    out.value = v;
    return out;
}

// ─── Red 8: shared name/slot -> CallResult driver ───────────────────────────
// Checks the context, the record and the entry shape, derives the route word,
// acquires the generation guard BEFORE resolution, resolves through the
// record, and enters the keyed call core. Used by both the retained name forms
// and the by-slot overloads so the guard-acquire-order + cleanup invariants
// are identical across every entry shape.
static CallResult keyed_call_driver(ModuleInstance& inst, uint32_t logical_slot,
                                    context_t& ctx, int64_t a, int64_t b, int argc,
                                    const DispatchKeyAdapter& adapter) {
    CallResult out;
    if (keyed_context_busy(ctx)) { out.ok = false; out.reason = kBusyContextReason; return out; }
    if (const char* e = ensure_dispatch_record(inst)) {
        out.ok = false; out.reason = std::string("keyed call: ") + e; return out;
    }
    if (const char* e = check_entry_shape(inst.record, logical_slot, argc)) {
        out.ok = false; out.reason = e; return out;
    }
    uint64_t rw = 0; std::string reason;
    if (!derive_route_word(inst, adapter, rw, reason)) {
        out.ok = false; out.reason = reason; return out;
    }
    // Acquire the generation guard BEFORE resolution (§9.8, §12.4) and hold it
    // through return or trap. Constructed before keyed_call_core's setjmp so
    // no nontrivial object is allocated between that setjmp and a longjmp.
    std::optional<HotReloadDomain::ExecutionGuard> guard;
    if (inst.reload_domain) guard.emplace(inst.reload_domain->guard());
    auto sr = resolve_keyed_dispatch(&inst.record, logical_slot, rw);
    if (!sr) {
        guard.reset();
        out.ok = false;
        out.reason = sr.error.has_value() ? sr.error->message : std::string("resolve failed");
        return out;
    }
    void* entry = *sr.value;
    if (!entry) { guard.reset(); out.ok = false; out.reason = "keyed call: resolved entry is null"; return out; }
    keyed_call_core(inst, entry, ctx, rw, a, b, argc, out, guard);
    return out;
}

// ─── Retained name forms (§9.8) ────────────────────────────────────────────
CallResult ember_call_keyed_void(ModuleInstance& inst, const std::string& name,
                                 context_t& ctx, const DispatchKeyAdapter& adapter) {
    auto it = inst.named_entries.find(name);
    if (it == inst.named_entries.end()) {
        CallResult out;
        out.ok = false;
        out.reason = "keyed call: entry '" + name + "' not found in module '" + inst.module_id + "'";
        return out;
    }
    return keyed_call_driver(inst, it->second, ctx, 0, 0, 0, adapter);
}

CallResult ember_call_keyed_i64(ModuleInstance& inst, const std::string& name,
                                context_t& ctx, int64_t a,
                                const DispatchKeyAdapter& adapter) {
    auto it = inst.named_entries.find(name);
    if (it == inst.named_entries.end()) {
        CallResult out;
        out.ok = false;
        out.reason = "keyed call: entry '" + name + "' not found";
        return out;
    }
    return keyed_call_driver(inst, it->second, ctx, a, 0, 1, adapter);
}

CallResult ember_call_keyed_i64_i64(ModuleInstance& inst, const std::string& name,
                                    context_t& ctx, int64_t a, int64_t b,
                                    const DispatchKeyAdapter& adapter) {
    auto it = inst.named_entries.find(name);
    if (it == inst.named_entries.end()) {
        CallResult out;
        out.ok = false;
        out.reason = "keyed call: entry '" + name + "' not found";
        return out;
    }
    return keyed_call_driver(inst, it->second, ctx, a, b, 2, adapter);
}

// ─── Red 8: by-logical-slot overloads (§9.8, §12.4) ─────────────────────────
CallResult ember_call_keyed_void_by_slot(ModuleInstance& inst, uint32_t logical_slot,
                                         context_t& ctx,
                                         const DispatchKeyAdapter& adapter) {
    return keyed_call_driver(inst, logical_slot, ctx, 0, 0, 0, adapter);
}

CallResult ember_call_keyed_i64_by_slot(ModuleInstance& inst, uint32_t logical_slot,
                                        context_t& ctx, int64_t a,
                                        const DispatchKeyAdapter& adapter) {
    return keyed_call_driver(inst, logical_slot, ctx, a, 0, 1, adapter);
}

CallResult ember_call_keyed_i64_i64_by_slot(ModuleInstance& inst, uint32_t logical_slot,
                                            context_t& ctx, int64_t a, int64_t b,
                                            const DispatchKeyAdapter& adapter) {
    return keyed_call_driver(inst, logical_slot, ctx, a, b, 2, adapter);
}
#elif defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP)
// ─── No-JIT / WebAssembly stub (GA-IOS-01 / plan_WASM.md W1) ───────────────
// WASM has NO JIT (no user-allocated executable memory, no native thunks). The
// WASM backend is the ThinIR interpreter (src/thin_interp.cpp), which is called
// DIRECTLY as a C++ function (interpret_thin_i64) — NOT via a JIT'd-entry
// thunk. So the ember_call_* / keyed thunk / keyed-driver surface is UNUSED in
// WASM. These stubs exist only so the `ember` core lib LINKS (module loading +
// any host code references them). They are never called by the interpreter.
// The pure-execution stubs return 0 (the interpreter path never reaches them);
// the no-throw/bool/noexcept stubs return a safe empty value so module LOADING
// (platform-independent) is not broken. Coroutines/threads/call_raw/keyed
// dispatch are NOT supported in WASM (see docs/planning/WASM_PROGRESS.md W1).
//
// NOTE: the top-of-file C++ helpers (X64Emitter::resolve_fixups, compile_*
// bench fns, finalize, call_i64_*) are dead code in WASM but compile as pure
// C++ byte-vector emission (no inline asm — the asm is ONLY in the x86 #if
// block above, which is skipped under EMBER_WASM_INTERP). finalize() calls the
// stubbed alloc_executable/seal_executable (jit_memory.cpp's WASM branch) and
// returns false — never called by the interpreter.

// ─── B1 host->JIT thunks — never called (interpreter is called directly) ───
int64_t ember_call_void(void* /*entry*/, context_t* /*ctx*/) { return 0; }
int64_t ember_call_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/) { return 0; }
int64_t ember_call_i64_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, int64_t /*b*/) { return 0; }

// ─── keyed re-entry thunks — not supported in WASM (no JIT'd entries) ───
int64_t ember_keyed_reentry_void(void* /*entry*/, context_t* /*ctx*/, uint64_t /*route_word*/) { return 0; }
int64_t ember_keyed_reentry_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, uint64_t /*route_word*/) { return 0; }
int64_t ember_keyed_reentry_i64_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                    uint64_t /*route_word*/) { return 0; }

// ─── x86 r15 test helpers — N/A in WASM (no r15, no keyed route register) ───
uint64_t ember_read_r15() { return 0; }
void ember_set_r15(uint64_t /*v*/) { /* no-op */ }

// ─── keyed host->script call APIs — not supported in WASM (no JIT dispatch) ───
CallResult ember_call_keyed_void(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                 context_t& /*ctx*/, const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_void: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}
CallResult ember_call_keyed_i64(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                context_t& /*ctx*/, int64_t /*a*/,
                                const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}
CallResult ember_call_keyed_i64_i64(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                    context_t& /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                    const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_i64: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}
CallResult ember_call_keyed_void_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                         context_t& /*ctx*/,
                                         const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_void_by_slot: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}
CallResult ember_call_keyed_i64_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                        context_t& /*ctx*/, int64_t /*a*/,
                                        const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_by_slot: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}
CallResult ember_call_keyed_i64_i64_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                            context_t& /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                            const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_i64_by_slot: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}

ExtensionResult<void*> resolve_entry_keyed(ModuleInstance& /*inst*/,
                                           const LogicalCallableId& /*id*/,
                                           const DispatchKeyAdapter& /*adapter*/,
                                           int /*expected_argc*/) {
    return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve",
        "resolve_entry_keyed: keyed dispatch not supported in WASM (interpreter backend)");
}
ExtensionResult<void*> resolve_entry_by_name_keyed(ModuleInstance& /*inst*/,
                                                   std::string_view /*name*/,
                                                   const DispatchKeyAdapter& /*adapter*/,
                                                   int /*expected_argc*/) {
    return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve",
        "resolve_entry_by_name_keyed: keyed dispatch not supported in WASM (interpreter backend)");
}
bool KeyedLease::shape_ok(int /*argc*/) { return false; }
int64_t KeyedLease::invoke_void() { rejected_ = true; return 0; }
int64_t KeyedLease::invoke_i64(int64_t /*a*/) { rejected_ = true; return 0; }
int64_t KeyedLease::invoke_i64_i64(int64_t /*a*/, int64_t /*b*/) { rejected_ = true; return 0; }
LeaseResult resolve_entry_keyed_leased(ModuleInstance& /*inst*/,
                                       const LogicalCallableId& /*id*/,
                                       context_t& /*ctx*/, int64_t /*arg*/,
                                       KeyedLeaseBody /*body*/,
                                       const DispatchKeyAdapter& /*adapter*/) {
    LeaseResult out; out.ok = false;
    out.reason = "resolve_entry_keyed_leased: keyed dispatch not supported in WASM (interpreter backend)";
    return out;
}

// Safe no-throw stubs for the platform-independent pieces so module LOADING is
// not broken in WASM (keyed runtime is never active; no identity record built).
struct ModuleInstance* ember_current_keyed_runtime() noexcept { return nullptr; }
bool assemble_identity_dispatch_record(ModuleInstance& /*inst*/) { return false; }
#else
// ─── Non-JIT-host target stub (Phase 0 of plan_MACOS_ARM64.md) ─────────────
// The x86 path above defines the GNU-asm B1/keyed thunks + the keyed-dispatch
// driver logic. On any other target the keyed asm thunks do not exist:
//   - AArch64 (Darwin and Linux): the raw B1 thunks are real
//     (darwin_arm64_thunks.S, dual Mach-O/ELF); keyed execution is not yet
//     implemented;
//   - any other target: EVERY execution entry point fails closed (throws /
//     reports "not supported") instead of jumping through a stale register.
// The pure-execution stubs throw "not supported on this target"; the
// no-throw/bool/noexcept stubs return a safe empty value so module LOADING
// (which is platform-independent) is not broken.
namespace {
[[noreturn]] void arm64_exec_unimplemented(const char* what) {
    throw std::runtime_error(std::string("ember: ") + what +
        " not supported on this target (keyed execution: x86-64 only)");
}
} // namespace

// ─── B1 host->JIT thunks (raw, no checkpoint) ───
// On AArch64 Darwin/Linux (src/darwin_arm64_thunks.S), the thunks are
// out-of-line assembly: install context_t* (x19), marshal script args, scrub
// unused arg regs, call the JIT entry, restore callee-saved regs, and return
// i64 (x0).
#if (defined(__APPLE__) && (defined(__aarch64__) || defined(_M_ARM64))) || \
    (defined(__linux__) && defined(__aarch64__))
extern "C" int64_t ember_call_void_thunk(void*, context_t*);
extern "C" int64_t ember_call_i64_thunk(void*, context_t*, int64_t);
extern "C" int64_t ember_call_i64_i64_thunk(void*, context_t*, int64_t, int64_t);
int64_t ember_call_void(void* entry, context_t* ctx) {
    engine_arm_stack_limit(ctx);
    return ember_call_void_thunk(entry, ctx);
}
int64_t ember_call_i64(void* entry, context_t* ctx, int64_t a) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_thunk(entry, ctx, a);
}
int64_t ember_call_i64_i64(void* entry, context_t* ctx, int64_t a, int64_t b) {
    engine_arm_stack_limit(ctx);
    return ember_call_i64_i64_thunk(entry, ctx, a, b);
}
#else
int64_t ember_call_void(void* /*entry*/, context_t* /*ctx*/) {
    arm64_exec_unimplemented("ember_call_void (B1 thunk)");
}
int64_t ember_call_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/) {
    arm64_exec_unimplemented("ember_call_i64 (B1 thunk)");
}
int64_t ember_call_i64_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, int64_t /*b*/) {
    arm64_exec_unimplemented("ember_call_i64_i64 (B1 thunk)");
}
#endif

int64_t ember_keyed_reentry_void(void* /*entry*/, context_t* /*ctx*/, uint64_t /*route_word*/) {
    arm64_exec_unimplemented("ember_keyed_reentry_void (keyed re-entry thunk)");
}
int64_t ember_keyed_reentry_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, uint64_t /*route_word*/) {
    arm64_exec_unimplemented("ember_keyed_reentry_i64 (keyed re-entry thunk)");
}
int64_t ember_keyed_reentry_i64_i64(void* /*entry*/, context_t* /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                    uint64_t /*route_word*/) {
    arm64_exec_unimplemented("ember_keyed_reentry_i64_i64 (keyed re-entry thunk)");
}

uint64_t ember_read_r15() { arm64_exec_unimplemented("ember_read_r15 (x86 r15 test helper)"); }
void ember_set_r15(uint64_t /*v*/) { arm64_exec_unimplemented("ember_set_r15 (x86 r15 test helper)"); }

CallResult ember_call_keyed_void(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                 context_t& /*ctx*/, const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_void: keyed execution not supported on this target";
    return out;
}
CallResult ember_call_keyed_i64(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                context_t& /*ctx*/, int64_t /*a*/,
                                const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64: keyed execution not supported on this target";
    return out;
}
CallResult ember_call_keyed_i64_i64(ModuleInstance& /*inst*/, const std::string& /*name*/,
                                    context_t& /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                    const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_i64: keyed execution not supported on this target";
    return out;
}
CallResult ember_call_keyed_void_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                         context_t& /*ctx*/,
                                         const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_void_by_slot: keyed execution not supported on this target";
    return out;
}
CallResult ember_call_keyed_i64_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                        context_t& /*ctx*/, int64_t /*a*/,
                                        const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_by_slot: keyed execution not supported on this target";
    return out;
}
CallResult ember_call_keyed_i64_i64_by_slot(ModuleInstance& /*inst*/, uint32_t /*logical_slot*/,
                                            context_t& /*ctx*/, int64_t /*a*/, int64_t /*b*/,
                                            const DispatchKeyAdapter& /*adapter*/) {
    CallResult out; out.ok = false;
    out.reason = "ember_call_keyed_i64_i64_by_slot: keyed execution not supported on this target";
    return out;
}

ExtensionResult<void*> resolve_entry_keyed(ModuleInstance& /*inst*/,
                                           const LogicalCallableId& /*id*/,
                                           const DispatchKeyAdapter& /*adapter*/,
                                           int /*expected_argc*/) {
    return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve",
        "resolve_entry_keyed: keyed execution not supported on this target");
}
ExtensionResult<void*> resolve_entry_by_name_keyed(ModuleInstance& /*inst*/,
                                                   std::string_view /*name*/,
                                                   const DispatchKeyAdapter& /*adapter*/,
                                                   int /*expected_argc*/) {
    return make_extension_result_error<void*>("ember-keyed-dispatch", "resolve",
        "resolve_entry_by_name_keyed: keyed execution not supported on this target");
}
bool KeyedLease::shape_ok(int /*argc*/) { return false; }
int64_t KeyedLease::invoke_void() { rejected_ = true; return 0; }
int64_t KeyedLease::invoke_i64(int64_t /*a*/) { rejected_ = true; return 0; }
int64_t KeyedLease::invoke_i64_i64(int64_t /*a*/, int64_t /*b*/) { rejected_ = true; return 0; }
LeaseResult resolve_entry_keyed_leased(ModuleInstance& /*inst*/,
                                       const LogicalCallableId& /*id*/,
                                       context_t& /*ctx*/, int64_t /*arg*/,
                                       KeyedLeaseBody /*body*/,
                                       const DispatchKeyAdapter& /*adapter*/) {
    LeaseResult out; out.ok = false;
    out.reason = "resolve_entry_keyed_leased: keyed execution not supported on this target";
    return out;
}

// Safe no-throw stubs for the platform-independent pieces so module LOADING is
// not broken on arm64 before Phase 4 factors the real logic out of the x86 #if.
struct ModuleInstance* ember_current_keyed_runtime() noexcept { return nullptr; }
bool assemble_identity_dispatch_record(ModuleInstance& /*inst*/) { return false; }
#endif

} // namespace ember
