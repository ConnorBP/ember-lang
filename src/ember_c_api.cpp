// ember_c_api.cpp - Stable C ABI implementation (include/ember/ember.h, GA-EMBED-02).
//
// Translates between the pure-C ABI boundary and Ember's internal C++ runtime.
// No C++ exceptions escape any extern "C" entry point.

#include "ember/ember.h"

#include "ast.hpp"
#include "binding_builder.hpp"
#include "codegen.hpp"
#include "context.hpp"
#include "engine.hpp"
#include "globals.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"
#include "safety.hpp"
#include "sema.hpp"
#include "thin_interp.hpp"
#include "thin_ir.hpp"
#include "thin_ir_ser.hpp"
#include "thin_lower.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP) && \
    ((defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))) || \
     (defined(__APPLE__) && defined(__aarch64__)) || \
     (defined(_WIN32) && defined(__x86_64__)))
#  define EMBER_C_API_HAS_JIT 1
#  include "thin_emit.hpp"
#else
#  define EMBER_C_API_HAS_JIT 0
#endif

namespace {

using namespace ember;

// Verify C ABI enum ordinals stay locked to internal enums.
static_assert(EMBER_PERM_CONSOLE     == PERM_CONSOLE,     "PERM_CONSOLE mismatch");
static_assert(EMBER_PERM_FS_READ     == PERM_FS_READ,     "PERM_FS_READ mismatch");
static_assert(EMBER_PERM_FS_WRITE    == PERM_FS_WRITE,    "PERM_FS_WRITE mismatch");
static_assert(EMBER_PERM_PROCESS     == PERM_PROCESS,     "PERM_PROCESS mismatch");
static_assert(EMBER_PERM_NATIVE_CODE == PERM_NATIVE_CODE, "PERM_NATIVE_CODE mismatch");
static_assert(EMBER_PERM_THREAD      == PERM_THREAD,      "PERM_THREAD mismatch");
static_assert(EMBER_PERM_ALL         == PERM_FFI,         "PERM_FFI mismatch");

static_assert(EMBER_TRAP_NONE                   == int(TrapReason::None),                   "TrapReason::None");
static_assert(EMBER_TRAP_BOUNDS_CHECK           == int(TrapReason::BoundsCheck),            "TrapReason::BoundsCheck");
static_assert(EMBER_TRAP_BUDGET_EXCEEDED        == int(TrapReason::BudgetExceeded),         "TrapReason::BudgetExceeded");
static_assert(EMBER_TRAP_STACK_OVERFLOW         == int(TrapReason::StackOverflow),          "TrapReason::StackOverflow");
static_assert(EMBER_TRAP_ILLEGAL_INSTRUCTION    == int(TrapReason::IllegalInstruction),     "TrapReason::IllegalInstruction");
static_assert(EMBER_TRAP_DIV_BY_ZERO            == int(TrapReason::DivByZero),              "TrapReason::DivByZero");
static_assert(EMBER_TRAP_BAD_CALL_TARGET        == int(TrapReason::BadCallTarget),          "TrapReason::BadCallTarget");
static_assert(EMBER_TRAP_UNHANDLED_THROW        == int(TrapReason::UnhandledThrow),         "TrapReason::UnhandledThrow");
static_assert(EMBER_TRAP_KEYED_DISPATCH_PADDING == int(TrapReason::KeyedDispatchPadding),   "TrapReason::KeyedDispatchPadding");
static_assert(EMBER_TRAP_NULL_DEREF             == int(TrapReason::NullDeref),              "TrapReason::NullDeref");
static_assert(EMBER_TRAP_INTEGER_OVERFLOW       == int(TrapReason::IntegerOverflow),        "TrapReason::IntegerOverflow");
static_assert(EMBER_TRAP_DIV_OVERFLOW           == int(TrapReason::DivOverflow),            "TrapReason::DivOverflow");
static_assert(EMBER_TRAP_OUT_OF_MEMORY          == int(TrapReason::OutOfMemory),            "TrapReason::OutOfMemory");
static_assert(EMBER_TRAP_ASSERT_FAILED          == int(TrapReason::AssertFailed),           "TrapReason::AssertFailed");
static_assert(EMBER_TRAP_MISSING_RETURN         == int(TrapReason::MissingReturn),          "TrapReason::MissingReturn");

constexpr size_t kMaxNativeSlots = 64;

struct DiagEntry {
    int32_t severity = EMBER_DIAG_ERROR;
    uint32_t line = 0;
    uint32_t col = 0;
    std::string message;
};

struct RegisteredNative {
    std::string name;
    int32_t argc = 0;
    uint32_t perm_mask = 0;
    ember_native_fn fn = nullptr;
    void* user_data = nullptr;
};

// Thread-local dispatch state for native trampolines. Set before entering
// script code and restored after return (including after trap recovery).
thread_local const std::vector<RegisteredNative>* t_active_natives = nullptr;
thread_local context_t* t_active_ctx = nullptr;

inline void copy_cstr(char* dst, size_t cap, const std::string& src) noexcept {
    if (!dst || cap == 0) return;
    const size_t n = std::min(cap - 1, src.size());
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

int64_t invoke_native_slot(size_t slot, const int64_t* args, int32_t argc) noexcept {
    if (!t_active_natives || slot >= t_active_natives->size()) {
        if (t_active_ctx) {
            raise_pending_trap(t_active_ctx, TrapReason::BadCallTarget, "native slot out of range");
        }
        return 0;
    }
    const RegisteredNative& rn = (*t_active_natives)[slot];
    if (!rn.fn || rn.argc != argc) {
        if (t_active_ctx) {
            raise_pending_trap(t_active_ctx, TrapReason::BadCallTarget, "native callback signature mismatch");
        }
        return 0;
    }
    int32_t trap_code = 0;
    int64_t result = 0;
    try {
        result = rn.fn(rn.user_data, args, argc, &trap_code);
    } catch (...) {
        trap_code = EMBER_TRAP_UNHANDLED_THROW;
    }
    if (trap_code != 0 && t_active_ctx) {
        TrapReason r = TrapReason::UnhandledThrow;
        if (trap_code > 0 && trap_code <= int32_t(TRAP_REASON_LAST)) {
            r = static_cast<TrapReason>(trap_code);
        }
        raise_pending_trap(t_active_ctx, r, ("native '" + rn.name + "' raised a trap").c_str());
        return 0;
    }
    return result;
}

template <size_t Slot>
int64_t tramp0() noexcept {
    return invoke_native_slot(Slot, nullptr, 0);
}
template <size_t Slot>
int64_t tramp1(int64_t a0) noexcept {
    int64_t a[1] = {a0};
    return invoke_native_slot(Slot, a, 1);
}
template <size_t Slot>
int64_t tramp2(int64_t a0, int64_t a1) noexcept {
    int64_t a[2] = {a0, a1};
    return invoke_native_slot(Slot, a, 2);
}
template <size_t Slot>
int64_t tramp3(int64_t a0, int64_t a1, int64_t a2) noexcept {
    int64_t a[3] = {a0, a1, a2};
    return invoke_native_slot(Slot, a, 3);
}
template <size_t Slot>
int64_t tramp4(int64_t a0, int64_t a1, int64_t a2, int64_t a3) noexcept {
    int64_t a[4] = {a0, a1, a2, a3};
    return invoke_native_slot(Slot, a, 4);
}

template <size_t... Is>
void* pick_trampoline_impl(int32_t argc, size_t slot, std::index_sequence<Is...>) noexcept {
    static void* const kT0[] = {reinterpret_cast<void*>(&tramp0<Is>)...};
    static void* const kT1[] = {reinterpret_cast<void*>(&tramp1<Is>)...};
    static void* const kT2[] = {reinterpret_cast<void*>(&tramp2<Is>)...};
    static void* const kT3[] = {reinterpret_cast<void*>(&tramp3<Is>)...};
    static void* const kT4[] = {reinterpret_cast<void*>(&tramp4<Is>)...};
    if (slot >= kMaxNativeSlots) return nullptr;
    switch (argc) {
        case 0: return kT0[slot];
        case 1: return kT1[slot];
        case 2: return kT2[slot];
        case 3: return kT3[slot];
        case 4: return kT4[slot];
        default: return nullptr;
    }
}

void* pick_trampoline(int32_t argc, size_t slot) noexcept {
    return pick_trampoline_impl(argc, slot, std::make_index_sequence<kMaxNativeSlots>{});
}

#if EMBER_C_API_HAS_JIT

// File-scope ABI thunks for 3- and 4-argument JIT calls (0..2 use ember_call_*).
#if defined(__linux__) && defined(__x86_64__)
extern "C" int64_t ember_c_api_call_i64_3_thunk(void* entry, context_t* ctx,
                                                int64_t a0, int64_t a1, int64_t a2);
extern "C" int64_t ember_c_api_call_i64_4_thunk(void* entry, context_t* ctx,
                                                int64_t a0, int64_t a1, int64_t a2, int64_t a3);
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl ember_c_api_call_i64_3_thunk\n"
    ".type ember_c_api_call_i64_3_thunk, @function\n"
    "ember_c_api_call_i64_3_thunk:\n"
    "    endbr64\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %r14\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %r14\n"
    "    movq %rdx, %rdi\n"
    "    movq %rcx, %rsi\n"
    "    movq %r8,  %rdx\n"
    "    xorl %ecx, %ecx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    pxor %xmm0, %xmm0\n"
    "    pxor %xmm1, %xmm1\n"
    "    pxor %xmm2, %xmm2\n"
    "    pxor %xmm3, %xmm3\n"
    "    pxor %xmm4, %xmm4\n"
    "    pxor %xmm5, %xmm5\n"
    "    pxor %xmm6, %xmm6\n"
    "    pxor %xmm7, %xmm7\n"
    "    xorl %eax, %eax\n"
    "    callq *%r11\n"
    "    addq $8, %rsp\n"
    "    popq %r15\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %r14\n"
    "    popq %rbp\n"
    "    retq\n"
    ".size ember_c_api_call_i64_3_thunk, .-ember_c_api_call_i64_3_thunk\n"
    ".p2align 4\n"
    ".globl ember_c_api_call_i64_4_thunk\n"
    ".type ember_c_api_call_i64_4_thunk, @function\n"
    "ember_c_api_call_i64_4_thunk:\n"
    "    endbr64\n"
    "    pushq %rbp\n"
    "    movq %rsp, %rbp\n"
    "    pushq %r14\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r15\n"
    "    subq $8, %rsp\n"
    "    movq %rdi, %r11\n"
    "    movq %rsi, %r14\n"
    "    movq %rdx, %rdi\n"
    "    movq %rcx, %rsi\n"
    "    movq %r8,  %rdx\n"
    "    movq %r9,  %rcx\n"
    "    xorl %r8d, %r8d\n"
    "    xorl %r9d, %r9d\n"
    "    pxor %xmm0, %xmm0\n"
    "    pxor %xmm1, %xmm1\n"
    "    pxor %xmm2, %xmm2\n"
    "    pxor %xmm3, %xmm3\n"
    "    pxor %xmm4, %xmm4\n"
    "    pxor %xmm5, %xmm5\n"
    "    pxor %xmm6, %xmm6\n"
    "    pxor %xmm7, %xmm7\n"
    "    xorl %eax, %eax\n"
    "    callq *%r11\n"
    "    addq $8, %rsp\n"
    "    popq %r15\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbx\n"
    "    popq %r14\n"
    "    popq %rbp\n"
    "    retq\n"
    ".size ember_c_api_call_i64_4_thunk, .-ember_c_api_call_i64_4_thunk\n"
    ".previous\n"
);
#define EMBER_C_API_HAS_34_THUNK 1
#elif defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
extern "C" int64_t ember_c_api_call_i64_3_thunk(void* entry, context_t* ctx,
                                                int64_t a0, int64_t a1, int64_t a2);
extern "C" int64_t ember_c_api_call_i64_4_thunk(void* entry, context_t* ctx,
                                                int64_t a0, int64_t a1, int64_t a2, int64_t a3);
#if defined(__APPLE__)
#  define EMBER_CA_SYM(n) "_" #n
#  define EMBER_CA_TYPE(n) ""
#  define EMBER_CA_SIZE(n) ""
#else
#  define EMBER_CA_SYM(n) #n
#  define EMBER_CA_TYPE(n) ".type " #n ", %function\n"
#  define EMBER_CA_SIZE(n) ".size " #n ", .-" #n "\n"
#endif
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl " EMBER_CA_SYM(ember_c_api_call_i64_3_thunk) "\n"
    EMBER_CA_TYPE(ember_c_api_call_i64_3_thunk)
    EMBER_CA_SYM(ember_c_api_call_i64_3_thunk) ":\n"
    "    hint #34\n"
    "    stp x29, x30, [sp, #-16]!\n"
    "    stp x19, x20, [sp, #-16]!\n"
    "    mov x9,  x0\n"
    "    mov x19, x1\n"
    "    mov x0,  x2\n"
    "    mov x1,  x3\n"
    "    mov x2,  x4\n"
    "    mov x3,  xzr\n"
    "    mov x4,  xzr\n"
    "    mov x5,  xzr\n"
    "    mov x6,  xzr\n"
    "    mov x7,  xzr\n"
    "    mov x8,  xzr\n"
    "    movi v0.2d, #0\n"
    "    movi v1.2d, #0\n"
    "    movi v2.2d, #0\n"
    "    movi v3.2d, #0\n"
    "    movi v4.2d, #0\n"
    "    movi v5.2d, #0\n"
    "    movi v6.2d, #0\n"
    "    movi v7.2d, #0\n"
    "    sub sp, sp, #64\n"
    "    stp xzr, xzr, [sp]\n"
    "    stp xzr, xzr, [sp, #16]\n"
    "    stp xzr, xzr, [sp, #32]\n"
    "    stp xzr, xzr, [sp, #48]\n"
    "    blr x9\n"
    "    add sp, sp, #64\n"
    "    ldp x19, x20, [sp], #16\n"
    "    ldp x29, x30, [sp], #16\n"
    "    ret\n"
    EMBER_CA_SIZE(ember_c_api_call_i64_3_thunk)
    ".p2align 4\n"
    ".globl " EMBER_CA_SYM(ember_c_api_call_i64_4_thunk) "\n"
    EMBER_CA_TYPE(ember_c_api_call_i64_4_thunk)
    EMBER_CA_SYM(ember_c_api_call_i64_4_thunk) ":\n"
    "    hint #34\n"
    "    stp x29, x30, [sp, #-16]!\n"
    "    stp x19, x20, [sp, #-16]!\n"
    "    mov x9,  x0\n"
    "    mov x19, x1\n"
    "    mov x0,  x2\n"
    "    mov x1,  x3\n"
    "    mov x2,  x4\n"
    "    mov x3,  x5\n"
    "    mov x4,  xzr\n"
    "    mov x5,  xzr\n"
    "    mov x6,  xzr\n"
    "    mov x7,  xzr\n"
    "    mov x8,  xzr\n"
    "    movi v0.2d, #0\n"
    "    movi v1.2d, #0\n"
    "    movi v2.2d, #0\n"
    "    movi v3.2d, #0\n"
    "    movi v4.2d, #0\n"
    "    movi v5.2d, #0\n"
    "    movi v6.2d, #0\n"
    "    movi v7.2d, #0\n"
    "    sub sp, sp, #64\n"
    "    stp xzr, xzr, [sp]\n"
    "    stp xzr, xzr, [sp, #16]\n"
    "    stp xzr, xzr, [sp, #32]\n"
    "    stp xzr, xzr, [sp, #48]\n"
    "    blr x9\n"
    "    add sp, sp, #64\n"
    "    ldp x19, x20, [sp], #16\n"
    "    ldp x29, x30, [sp], #16\n"
    "    ret\n"
    EMBER_CA_SIZE(ember_c_api_call_i64_4_thunk)
    ".previous\n"
);
#undef EMBER_CA_SYM
#undef EMBER_CA_TYPE
#undef EMBER_CA_SIZE
#define EMBER_C_API_HAS_34_THUNK 1
#else
#define EMBER_C_API_HAS_34_THUNK 0
#endif

extern "C" void c_api_jit_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason & 0xFF);
        try {
            ctx->last_error = detail ? detail : "";
        } catch (...) {
            // Do not let allocation failures escape the trap stub.
        }
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

// Keep all locals touched across EMBER_SETJMP volatile PODs with no destructors.
bool jit_invoke(void* entry, context_t& ctx, const int64_t* args, int32_t argc, int64_t* out_val) noexcept {
    volatile bool trapped = false;
    volatile int64_t v = 0;
    ctx.stack_limit = safety::script_stack_floor(kHostScriptFrameBoundBytes + kHostNativeReserveBytes);
    ctx.has_checkpoint = true;
    if (EMBER_SETJMP(ctx.checkpoint)) {
        trapped = true;
    } else {
        switch (argc) {
            case 0: v = ember_call_void(entry, &ctx); break;
            case 1: v = ember_call_i64(entry, &ctx, args[0]); break;
            case 2: v = ember_call_i64_i64(entry, &ctx, args[0], args[1]); break;
#if EMBER_C_API_HAS_34_THUNK
            case 3: v = ember_c_api_call_i64_3_thunk(entry, &ctx, args[0], args[1], args[2]); break;
            case 4: v = ember_c_api_call_i64_4_thunk(entry, &ctx, args[0], args[1], args[2], args[3]); break;
#endif
            default: trapped = true; break;
        }
    }
    ctx.has_checkpoint = false;
    if (!trapped && out_val) *out_val = v;
    return trapped;
}

#endif // EMBER_C_API_HAS_JIT

bool plain_type(const Type* t, const StructLayoutTable& layouts,
                std::unordered_set<std::string>& visiting, int depth) {
    if (!t || depth > 64) return false;
    if (t->is_slice || t->is_lambda || t->is_fn_handle || t->is_cross_module_handle) return false;
    if (t->array_len > 0) return t->elem && plain_type(t->elem.get(), layouts, visiting, depth + 1);
    if (!t->struct_name.empty()) {
        // Opaque host handles (e.g. string) carry prim != Void and are not plain bytes.
        if (t->prim != Prim::Void) return false;
        if (!visiting.insert(t->struct_name).second) return false;
        auto it = layouts.find(t->struct_name);
        if (it == layouts.end()) { visiting.erase(t->struct_name); return false; }
        for (const auto& [fname, fl] : it->second.fields) {
            (void)fname;
            if (!plain_type(fl.ty, layouts, visiting, depth + 1)) {
                visiting.erase(t->struct_name);
                return false;
            }
        }
        visiting.erase(t->struct_name);
        return true;
    }
    return t->is_int() || t->is_float() || t->is_bool();
}

struct ModuleState {
    Program prog;
    StructLayoutTable layouts;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> native_sigs;
    std::vector<RegisteredNative> natives;
    GlobalsBlock gb;
    std::vector<uint8_t> gb_store;
    std::vector<uint8_t> fn_allowlist;
    CodeGenCtx ctx;
    std::vector<ThinFunction> thfs;
    InterpDispatch dispatch;
    std::string name;

#if EMBER_C_API_HAS_JIT
    bool has_jit = false;
    std::vector<void*> jit_table;
    std::vector<CompiledFn> jit_fns;
    void* jit_image = nullptr;
    uint32_t jit_max_stack_bytes = 0;
#endif

    ~ModuleState() {
#if EMBER_C_API_HAS_JIT
        if (jit_image) {
            free_image(jit_image, jit_fns);
            jit_image = nullptr;
        }
#endif
    }
};

void preserve_plain_globals(const ModuleState& old_s, ModuleState& new_s) {
    for (const GlobalDecl& g : new_s.prog.globals) {
        const std::string key = g.key();
        auto no = new_s.gb.offsets.find(key);
        auto oo = old_s.gb.offsets.find(key);
        auto nt = new_s.gb.types.find(key);
        auto ot = old_s.gb.types.find(key);
        auto ns = new_s.gb.sizes.find(key);
        auto os = old_s.gb.sizes.find(key);
        if (no == new_s.gb.offsets.end() || oo == old_s.gb.offsets.end() ||
            nt == new_s.gb.types.end() || ot == old_s.gb.types.end() ||
            ns == new_s.gb.sizes.end() || os == old_s.gb.sizes.end()) {
            continue;
        }
        if (!nt->second || !ot->second || ns->second != os->second) continue;
        if (nt->second->to_string() != ot->second->to_string()) continue;
        const size_t sz = ns->second;
        if (size_t(no->second) + sz > new_s.gb_store.size() ||
            size_t(oo->second) + sz > old_s.gb_store.size()) {
            continue;
        }
        std::unordered_set<std::string> v_new, v_old;
        if (!plain_type(nt->second, new_s.layouts, v_new, 0) ||
            !plain_type(ot->second, old_s.layouts, v_old, 0)) {
            continue;
        }
        const Type* ni = nt->second;
        const Type* oi = ot->second;
        bool match = true;
        while (ni->array_len > 0 && ni->elem && oi->array_len > 0 && oi->elem) {
            if (ni->array_len != oi->array_len) { match = false; break; }
            ni = ni->elem.get();
            oi = oi->elem.get();
        }
        if (!match || ni->array_len != oi->array_len) continue;
        if (ni->prim != oi->prim || ni->enum_name != oi->enum_name || ni->struct_name != oi->struct_name) {
            continue;
        }
        if (!ni->struct_name.empty()) {
            if (struct_layout_fingerprint(ni->struct_name, new_s.layouts) !=
                struct_layout_fingerprint(oi->struct_name, old_s.layouts)) {
                continue;
            }
        }
        if (sz > 0) {
            std::memcpy(new_s.gb_store.data() + no->second, old_s.gb_store.data() + oo->second, sz);
        }
    }
}

#if EMBER_C_API_HAS_JIT
bool jit_stack_ok(uint32_t max_stack_bytes, int32_t max_depth) noexcept {
    const size_t headroom = safety::stack_headroom_bytes();
    if (headroom == SIZE_MAX) return false;
    const size_t need = size_t(max_depth > 0 ? max_depth : 0) * size_t(max_stack_bytes) +
                        kHostNativeReserveBytes;
    return need <= headroom;
}
#endif

} // namespace

struct ember_engine {
    uint32_t requested_backend = EMBER_BACKEND_AUTO;
    uint32_t resolved_backend = EMBER_BACKEND_INTERP;
    uint32_t perm_mask = EMBER_PERM_NONE;
    int32_t max_call_depth = DEFAULT_MAX_CALL_DEPTH;
    uint64_t step_budget = 0;

    std::vector<RegisteredNative> natives;

    mutable std::mutex diag_mutex;
    std::vector<DiagEntry> diags;
    std::string last_error;

    void clear_diags_locked() {
        diags.clear();
        last_error.clear();
    }

    void set_error(const std::string& msg) {
        std::lock_guard<std::mutex> lock(diag_mutex);
        last_error = msg;
    }

    void add_diag(int32_t severity, uint32_t line, uint32_t col, std::string msg) {
        diags.push_back(DiagEntry{severity, line, col, std::move(msg)});
    }
};

struct ember_module {
    ember_engine* engine = nullptr;
    std::string name;
    mutable std::mutex state_mutex;
    std::shared_ptr<ModuleState> state;
};

namespace {

std::shared_ptr<ModuleState> compile_module_state(ember_engine* eng,
                                                  const char* source,
                                                  size_t source_len,
                                                  const char* mod_name,
                                                  std::vector<DiagEntry>& out_diags,
                                                  std::string& out_error) {
    out_diags.clear();
    out_error.clear();

    const std::string label = (mod_name && mod_name[0] != '\0') ? mod_name : "<script>";
    std::string_view sv(source ? source : "", source_len);

    auto lr = tokenize(sv, label.c_str());
    if (!lr.ok) {
        out_error = lr.error.empty() ? "lex error" : lr.error;
        out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, lr.err_line, lr.err_col, out_error});
        return nullptr;
    }

    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        if (!pr.errors.empty()) {
            for (const auto& e : pr.errors) {
                out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, e.line, e.col, e.msg});
            }
            out_error = pr.errors[0].msg;
        } else {
            out_error = pr.error.empty() ? "parse error" : pr.error;
            out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, pr.err_line, pr.err_col, out_error});
        }
        return nullptr;
    }

    auto st = std::make_shared<ModuleState>();
    st->name = label;
    st->prog = std::move(pr.program);
    st->natives = eng->natives;

    for (size_t i = 0; i < st->natives.size(); ++i) {
        const RegisteredNative& rn = st->natives[i];
        void* tramp = pick_trampoline(rn.argc, i);
        if (!tramp) {
            out_error = "failed to allocate native trampoline for '" + rn.name + "'";
            out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, 0, 0, out_error});
            return nullptr;
        }
        NativeSig sig;
        sig.name = rn.name;
        sig.fn_ptr = tramp;
        sig.ret = bind_prim(Prim::I64);
        sig.params.reserve(size_t(rn.argc));
        for (int32_t a = 0; a < rn.argc; ++a) sig.params.push_back(bind_prim(Prim::I64));
        sig.permission = rn.perm_mask;
        st->native_sigs[rn.name] = std::move(sig);
    }

    st->layouts = build_struct_layouts(st->prog);
    st->slots = assign_script_slots(st->prog);

    auto sr = sema(st->prog, st->native_sigs, st->slots, eng->perm_mask, nullptr, &st->layouts);
    for (const auto& w : sr.warnings) {
        out_diags.push_back(DiagEntry{EMBER_DIAG_WARNING, w.line, w.col, w.msg});
    }
    if (!sr.ok) {
        for (const auto& e : sr.errors) {
            out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, e.line, e.col, e.msg});
        }
        out_error = sr.errors.empty() ? "semantic analysis failed" : sr.errors[0].msg;
        return nullptr;
    }

    HostGlobalsLayout layout;
    std::string lerr;
    if (!compute_host_globals_layout(st->prog, st->layouts, layout, &lerr)) {
        out_error = lerr.empty() ? "globals layout failed" : lerr;
        out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, 0, 0, out_error});
        return nullptr;
    }
    if (!register_host_globals(st->prog, layout, st->gb, &lerr)) {
        out_error = lerr.empty() ? "globals registration failed" : lerr;
        out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, 0, 0, out_error});
        return nullptr;
    }
    st->gb_store.assign(static_cast<size_t>(layout.total_size), 0);
    st->gb.base = st->gb_store.empty() ? 0 : int64_t(reinterpret_cast<uintptr_t>(st->gb_store.data()));

    GlobalInitCtx gic{st->gb_store, st->gb.index, st->gb.types};
    gic.offsets = &st->gb.offsets;
    gic.sizes = &st->gb.sizes;
    gic.backing_offsets = &layout.backing_offsets;
    gic.structs = &st->layouts;
    eval_global_initializers(st->prog, gic);

    const int slot_count = int(st->prog.funcs.size());
    st->fn_allowlist = build_fn_allowlist(st->slots, slot_count);

    st->ctx.globals_base = st->gb.base;
    st->ctx.globals_index = &st->gb.index;
    st->ctx.globals_offsets = &st->gb.offsets;
    st->ctx.globals_types = &st->gb.types;
    st->ctx.natives = &st->native_sigs;
    st->ctx.script_slots = &st->slots;
    st->ctx.structs = &st->layouts;
    st->ctx.fn_allowlist_base = st->fn_allowlist.empty()
                                    ? 0
                                    : int64_t(reinterpret_cast<uintptr_t>(st->fn_allowlist.data()));
    st->ctx.fn_slot_count = int64_t(slot_count);
    st->ctx.safe_defaults();
    st->ctx.max_call_depth = eng->max_call_depth;
    st->ctx.use_context_reg = true;
    st->ctx.native_budget_recheck = true;
    st->ctx.debug_trap_locs = true;
    st->ctx.enable_ir_backend = true;

    st->thfs.reserve(st->prog.funcs.size());
    st->dispatch.assign(st->prog.funcs.size(), nullptr);
    for (const FuncDecl& fn : st->prog.funcs) {
        if (fn.slot < 0 || size_t(fn.slot) >= st->dispatch.size()) {
            out_error = "invalid function slot for '" + fn.name + "'";
            out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, fn.loc.line, fn.loc.col, out_error});
            return nullptr;
        }
        ThinFunction thf = lower_function(fn, st->ctx);
        if (thf.blocks.empty()) {
            out_error = thf.non_serializable_reason.empty()
                            ? ("failed to lower function '" + fn.name + "'")
                            : thf.non_serializable_reason;
            out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, fn.loc.line, fn.loc.col, out_error});
            return nullptr;
        }
        st->thfs.push_back(std::move(thf));
        st->dispatch[size_t(fn.slot)] = &st->thfs.back();
    }

#if EMBER_C_API_HAS_JIT
    if (eng->resolved_backend == EMBER_BACKEND_JIT) {
        const bool strict_jit = (eng->requested_backend == EMBER_BACKEND_JIT);
        st->jit_table.assign(st->dispatch.size(), nullptr);
        CodeGenCtx jctx = st->ctx;
        jctx.dispatch_base = st->jit_table.empty()
                                 ? 0
                                 : int64_t(reinterpret_cast<uintptr_t>(st->jit_table.data()));
        jctx.trap_stub = reinterpret_cast<void*>(&c_api_jit_trap);

        std::vector<size_t> active_slots;
        active_slots.reserve(st->dispatch.size());
        for (size_t s = 0; s < st->dispatch.size(); ++s) {
            if (st->dispatch[s]) active_slots.push_back(s);
        }

        std::string jit_err;
        st->jit_fns.resize(active_slots.size());
        for (size_t k = 0; k < active_slots.size(); ++k) {
            const ThinFunction& thf = *st->dispatch[active_slots[k]];
            std::string verr;
            if (!verify_thin_function_for_codegen(thf, &verr)) {
                jit_err = "verify " + thf.name + ": " + verr;
                break;
            }
#if defined(__aarch64__)
            CompiledFn cf = emit_arm64(thf, jctx);
#else
            CompiledFn cf = emit_x64(thf, jctx);
#endif
            if (cf.bytes.empty()) {
                jit_err = "emit " + thf.name + ": emitter produced no code";
                break;
            }
            cf.name = thf.name;
            st->jit_fns[k] = std::move(cf);
        }

        if (jit_err.empty() && !active_slots.empty()) {
            size_t bad = 0;
            st->jit_image = finalize_image(st->jit_fns, &bad);
            if (!st->jit_image) {
                const std::string bad_name =
                    bad < active_slots.size() ? st->dispatch[active_slots[bad]]->name : label;
                jit_err = "executable memory allocation failed for '" + bad_name + "'";
            }
        }

        if (!jit_err.empty()) {
            if (strict_jit) {
                out_error = jit_err;
                out_diags.push_back(DiagEntry{EMBER_DIAG_ERROR, 0, 0, out_error});
                return nullptr;
            }
            // AUTO mode falls back cleanly to the interpreter.
            st->jit_fns.clear();
            st->jit_table.clear();
            out_diags.push_back(DiagEntry{EMBER_DIAG_WARNING, 0, 0,
                                          "JIT unavailable for module; using interpreter: " + jit_err});
        } else {
            for (size_t k = 0; k < active_slots.size(); ++k) {
                st->jit_table[active_slots[k]] = st->jit_fns[k].entry;
                st->jit_max_stack_bytes = std::max(st->jit_max_stack_bytes, st->jit_fns[k].stack_bytes);
            }
            st->has_jit = true;
        }
    }
#endif

    return st;
}

bool check_call_signature(const FuncDecl& fn, int32_t argc, bool* out_ret_void, std::string& out_err) {
    if (fn.is_lambda) {
        out_err = "function '" + fn.name + "' is a compiler-generated lambda body";
        return false;
    }
    if (fn.is_coroutine) {
        out_err = "function '" + fn.name + "' is a coroutine body";
        return false;
    }
    if (int32_t(fn.params.size()) != argc) {
        out_err = "function '" + fn.name + "' expects " + std::to_string(fn.params.size()) +
                  " argument(s), got " + std::to_string(argc);
        return false;
    }
    for (size_t i = 0; i < fn.params.size(); ++i) {
        const Type t = fn.params[i].ty ? *fn.params[i].ty : Type{};
        if (!host_param_ok(t)) {
            out_err = "function '" + fn.name + "' parameter " + std::to_string(i + 1) +
                      " must be i64 or u64, got '" + t.to_string() + "'";
            return false;
        }
    }
    const Type ret = fn.ret ? *fn.ret : Type{};
    if (!host_return_ok(ret, false)) {
        out_err = "function '" + fn.name + "' return type '" + ret.to_string() +
                  "' is not supported by ember_call_i64";
        return false;
    }
    if (out_ret_void) *out_ret_void = (ret.prim == Prim::Void);
    return true;
}

void fill_trap_info(ember_trap_info* out_trap, const context_t& ectx,
                    const char* fallback_fn, bool from_interp) noexcept {
    if (!out_trap) return;
    std::memset(out_trap, 0, sizeof(*out_trap));
    const TrapReason reason = effective_trap(ectx);
    out_trap->code = static_cast<int32_t>(reason);
    if (ectx.last_trap_loc.known) {
        out_trap->line = ectx.last_trap_loc.site.line;
        out_trap->col = ectx.last_trap_loc.site.col;
        if (!ectx.last_trap_loc.site.fn.empty()) {
            copy_cstr(out_trap->function, sizeof(out_trap->function), ectx.last_trap_loc.site.fn);
        }
    }
    if (from_interp && out_trap->line == 0) {
        const Loc l = interp_last_trap_loc();
        out_trap->line = l.line;
        out_trap->col = l.col;
    }
    if (out_trap->function[0] == '\0' && fallback_fn) {
        copy_cstr(out_trap->function, sizeof(out_trap->function), fallback_fn);
    }
    std::string detail = effective_trap_detail(ectx);
    if (detail.empty()) detail = trap_reason_str(reason);
    copy_cstr(out_trap->message, sizeof(out_trap->message), detail);
}

} // namespace

extern "C" {

uint32_t ember_c_abi_version(void) {
    return EMBER_C_ABI_VERSION;
}

void ember_engine_config_default(ember_engine_config* cfg) {
    if (!cfg) return;
    std::memset(cfg, 0, sizeof(*cfg));
    cfg->struct_size = static_cast<uint32_t>(sizeof(*cfg));
    cfg->backend = EMBER_BACKEND_AUTO;
    cfg->perm_mask = EMBER_PERM_NONE;
    cfg->max_call_depth = 0;
    cfg->step_budget = 0;
}

ember_status ember_engine_create(const ember_engine_config* cfg, ember_engine** out_engine) {
    if (!out_engine) return EMBER_ERR_INVALID_ARG;
    *out_engine = nullptr;

    ember_engine_config eff;
    ember_engine_config_default(&eff);
    if (cfg) {
        if (cfg->struct_size < sizeof(ember_engine_config)) {
            return EMBER_ERR_INVALID_ARG;
        }
        eff.struct_size = cfg->struct_size;
        eff.backend = cfg->backend;
        eff.perm_mask = cfg->perm_mask;
        eff.max_call_depth = cfg->max_call_depth;
        eff.step_budget = cfg->step_budget;
    }

    if (eff.backend > EMBER_BACKEND_JIT) {
        return EMBER_ERR_INVALID_ARG;
    }

    uint32_t resolved = EMBER_BACKEND_INTERP;
    if (eff.backend == EMBER_BACKEND_JIT) {
#if EMBER_C_API_HAS_JIT
        resolved = EMBER_BACKEND_JIT;
#else
        return EMBER_ERR_UNSUPPORTED;
#endif
    } else if (eff.backend == EMBER_BACKEND_AUTO) {
#if EMBER_C_API_HAS_JIT
        resolved = EMBER_BACKEND_JIT;
#else
        resolved = EMBER_BACKEND_INTERP;
#endif
    } else {
        resolved = EMBER_BACKEND_INTERP;
    }

    if (eff.step_budget > static_cast<uint64_t>(INT64_MAX)) {
        return EMBER_ERR_INVALID_ARG;
    }

    try {
        auto eng = std::make_unique<ember_engine>();
        eng->requested_backend = eff.backend;
        eng->resolved_backend = resolved;
        eng->perm_mask = eff.perm_mask;
        eng->max_call_depth = eff.max_call_depth > 0
                                  ? static_cast<int32_t>(std::min<uint32_t>(eff.max_call_depth, uint32_t(INT32_MAX)))
                                  : DEFAULT_MAX_CALL_DEPTH;
        eng->step_budget = eff.step_budget;
        *out_engine = eng.release();
        return EMBER_OK;
    } catch (...) {
        return EMBER_ERR_INTERNAL;
    }
}

void ember_engine_destroy(ember_engine* eng) {
    if (!eng) return;
    try {
        delete eng;
    } catch (...) {
    }
}

uint32_t ember_engine_backend(const ember_engine* eng) {
    if (!eng) return EMBER_BACKEND_INTERP;
    return eng->resolved_backend;
}

const char* ember_engine_last_error(const ember_engine* eng) {
    if (!eng) return "";
    try {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        return eng->last_error.c_str();
    } catch (...) {
        return "";
    }
}

ember_status ember_engine_register_native(ember_engine* eng,
                                          const char* name,
                                          int32_t argc,
                                          uint32_t perm_mask,
                                          ember_native_fn fn,
                                          void* user_data) {
    if (!eng || !name || name[0] == '\0' || !fn) {
        if (eng) eng->set_error("invalid argument to ember_engine_register_native");
        return EMBER_ERR_INVALID_ARG;
    }
    if (argc < 0 || argc > EMBER_C_MAX_ARGS) {
        eng->set_error("native argc must be in range 0..4");
        return EMBER_ERR_INVALID_ARG;
    }
    try {
        for (auto& rn : eng->natives) {
            if (rn.name == name) {
                rn.argc = argc;
                rn.perm_mask = perm_mask;
                rn.fn = fn;
                rn.user_data = user_data;
                return EMBER_OK;
            }
        }
        if (eng->natives.size() >= kMaxNativeSlots) {
            eng->set_error("maximum number of registered natives (64) reached");
            return EMBER_ERR_UNSUPPORTED;
        }
        RegisteredNative rn;
        rn.name = name;
        rn.argc = argc;
        rn.perm_mask = perm_mask;
        rn.fn = fn;
        rn.user_data = user_data;
        eng->natives.push_back(std::move(rn));
        return EMBER_OK;
    } catch (const std::exception& e) {
        eng->set_error(e.what());
        return EMBER_ERR_INTERNAL;
    } catch (...) {
        eng->set_error("internal error registering native");
        return EMBER_ERR_INTERNAL;
    }
}

size_t ember_module_diagnostic_count(const ember_engine* eng) {
    if (!eng) return 0;
    try {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        return eng->diags.size();
    } catch (...) {
        return 0;
    }
}

ember_status ember_module_diagnostic_at(const ember_engine* eng,
                                        size_t idx,
                                        ember_diagnostic* out) {
    if (!eng || !out) return EMBER_ERR_INVALID_ARG;
    std::memset(out, 0, sizeof(*out));
    try {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        if (idx >= eng->diags.size()) return EMBER_ERR_NOT_FOUND;
        const DiagEntry& d = eng->diags[idx];
        out->severity = d.severity;
        out->line = d.line;
        out->col = d.col;
        out->message = d.message.c_str();
        return EMBER_OK;
    } catch (...) {
        return EMBER_ERR_INTERNAL;
    }
}

ember_status ember_compile(ember_engine* eng,
                           const char* source,
                           size_t source_len,
                           const char* name,
                           ember_module** out_mod) {
    if (!out_mod) return EMBER_ERR_INVALID_ARG;
    *out_mod = nullptr;
    if (!eng || (!source && source_len > 0)) {
        if (eng) eng->set_error("invalid argument to ember_compile");
        return EMBER_ERR_INVALID_ARG;
    }
    try {
        std::vector<DiagEntry> diags;
        std::string err;
        auto st = compile_module_state(eng, source, source_len, name, diags, err);
        {
            std::lock_guard<std::mutex> lock(eng->diag_mutex);
            eng->diags = std::move(diags);
            eng->last_error = err;
        }
        if (!st) return EMBER_ERR_COMPILE;

        auto mod = std::make_unique<ember_module>();
        mod->engine = eng;
        mod->name = st->name;
        mod->state = std::move(st);
        *out_mod = mod.release();
        return EMBER_OK;
    } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        eng->clear_diags_locked();
        eng->last_error = e.what();
        eng->add_diag(EMBER_DIAG_ERROR, 0, 0, e.what());
        return EMBER_ERR_INTERNAL;
    } catch (...) {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        eng->clear_diags_locked();
        eng->last_error = "internal error during compile";
        eng->add_diag(EMBER_DIAG_ERROR, 0, 0, eng->last_error);
        return EMBER_ERR_INTERNAL;
    }
}

void ember_module_destroy(ember_module* mod) {
    if (!mod) return;
    try {
        delete mod;
    } catch (...) {
    }
}

ember_status ember_reload(ember_engine* eng,
                          ember_module* mod,
                          const char* source,
                          size_t source_len) {
    if (!eng || !mod || (!source && source_len > 0)) {
        if (eng) eng->set_error("invalid argument to ember_reload");
        return EMBER_ERR_INVALID_ARG;
    }
    try {
        std::vector<DiagEntry> diags;
        std::string err;
        auto new_state = compile_module_state(eng, source, source_len, mod->name.c_str(), diags, err);
        {
            std::lock_guard<std::mutex> lock(eng->diag_mutex);
            eng->diags = std::move(diags);
            eng->last_error = err;
        }
        if (!new_state) {
            return EMBER_ERR_COMPILE;
        }
        std::shared_ptr<ModuleState> old_state;
        {
            std::lock_guard<std::mutex> lock(mod->state_mutex);
            old_state = mod->state;
            if (old_state) {
                preserve_plain_globals(*old_state, *new_state);
            }
            mod->state = std::move(new_state);
            mod->engine = eng;
        }
        // old_state releases outside the lock.
        return EMBER_OK;
    } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        eng->clear_diags_locked();
        eng->last_error = e.what();
        eng->add_diag(EMBER_DIAG_ERROR, 0, 0, e.what());
        return EMBER_ERR_INTERNAL;
    } catch (...) {
        std::lock_guard<std::mutex> lock(eng->diag_mutex);
        eng->clear_diags_locked();
        eng->last_error = "internal error during reload";
        eng->add_diag(EMBER_DIAG_ERROR, 0, 0, eng->last_error);
        return EMBER_ERR_INTERNAL;
    }
}

ember_status ember_call_i64(ember_module* mod,
                            const char* fn_name,
                            const int64_t* args,
                            int32_t argc,
                            int64_t* out_result,
                            ember_trap_info* out_trap) {
    if (out_trap) std::memset(out_trap, 0, sizeof(*out_trap));
    if (out_result) *out_result = 0;

    if (!mod || !fn_name || fn_name[0] == '\0') {
        return EMBER_ERR_INVALID_ARG;
    }
    if (argc < 0 || argc > EMBER_C_MAX_ARGS || (argc > 0 && !args)) {
        if (mod->engine) mod->engine->set_error("invalid argc or args pointer");
        return EMBER_ERR_INVALID_ARG;
    }

    try {
        std::shared_ptr<ModuleState> st;
        ember_engine* eng = nullptr;
        {
            std::lock_guard<std::mutex> lock(mod->state_mutex);
            st = mod->state;
            eng = mod->engine;
        }
        if (!st || !eng) return EMBER_ERR_INTERNAL;

        auto sit = st->slots.find(fn_name);
        if (sit == st->slots.end()) {
            eng->set_error(std::string("function '") + fn_name + "' not found");
            return EMBER_ERR_NOT_FOUND;
        }
        const int slot = sit->second;
        const FuncDecl* decl = find_func_by_slot(st->prog, slot);
        if (!decl || slot < 0 || size_t(slot) >= st->dispatch.size() || !st->dispatch[size_t(slot)]) {
            eng->set_error(std::string("function '") + fn_name + "' has no compiled body");
            return EMBER_ERR_NOT_FOUND;
        }

        bool ret_void = false;
        std::string sig_err;
        if (!check_call_signature(*decl, argc, &ret_void, sig_err)) {
            eng->set_error(sig_err);
            return EMBER_ERR_INVALID_ARG;
        }

        context_t ectx;
        ectx.budget_remaining = eng->step_budget > 0 ? static_cast<int64_t>(eng->step_budget) : INT64_MAX;
        ectx.max_call_depth = eng->max_call_depth;
        ectx.last_trap = TrapReason::None;
        ectx.catch_depth = 0;
        ectx.has_checkpoint = false;

        int64_t arg_buf[EMBER_C_MAX_ARGS] = {0, 0, 0, 0};
        for (int32_t i = 0; i < argc; ++i) arg_buf[i] = args[i];

        const std::vector<RegisteredNative>* prev_natives = t_active_natives;
        context_t* prev_ctx = t_active_ctx;
        t_active_natives = &st->natives;
        t_active_ctx = &ectx;

        bool trapped = false;
        bool used_interp = true;
        int64_t result = 0;

#if EMBER_C_API_HAS_JIT
        const bool can_jit_arity = (argc <= 2) || (EMBER_C_API_HAS_34_THUNK != 0);
        if (st->has_jit && can_jit_arity && size_t(slot) < st->jit_table.size() &&
            st->jit_table[size_t(slot)] && jit_stack_ok(st->jit_max_stack_bytes, eng->max_call_depth)) {
            used_interp = false;
            trapped = jit_invoke(st->jit_table[size_t(slot)], ectx, arg_buf, argc, &result);
            if (!trapped && effective_trap(ectx) != TrapReason::None) {
                trapped = true;
            }
        }
#endif
        if (used_interp) {
            result = interpret_thin_i64_safe(*st->dispatch[size_t(slot)], st->dispatch, st->ctx, &ectx,
                                             arg_buf, size_t(argc), &trapped);
            if (!trapped && effective_trap(ectx) != TrapReason::None) {
                trapped = true;
            }
        }

        t_active_natives = prev_natives;
        t_active_ctx = prev_ctx;

        if (trapped) {
            fill_trap_info(out_trap, ectx, fn_name, used_interp);
            std::string detail = effective_trap_detail(ectx);
            if (detail.empty()) detail = trap_reason_str(effective_trap(ectx));
            eng->set_error(detail);
            return EMBER_ERR_TRAP;
        }

        if (out_result) *out_result = ret_void ? 0 : result;
        return EMBER_OK;
    } catch (const std::exception& e) {
        if (mod->engine) mod->engine->set_error(e.what());
        return EMBER_ERR_INTERNAL;
    } catch (...) {
        if (mod->engine) mod->engine->set_error("internal error during call");
        return EMBER_ERR_INTERNAL;
    }
}

ember_status ember_call_void(ember_module* mod,
                             const char* fn_name,
                             const int64_t* args,
                             int32_t argc,
                             ember_trap_info* out_trap) {
    return ember_call_i64(mod, fn_name, args, argc, NULL, out_trap);
}

} // extern "C"
