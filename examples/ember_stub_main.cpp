// ember_stub_main - standalone ember runtime stub (docs/planning/plan_STANDALONE_BUNDLER.md).
//
// The `ember bundle` command copies this exe to <output.exe> + appends a
// .em blob + a 12-byte footer. At runtime this main() reads its own file,
// finds the appended .em via the footer, loads it via `load_em_bytes`, and
// calls the entry function — the script runs as a self-contained exe with
// no separate ember install.
//
// This is the CLI's `--load-em` path (examples/ember_cli.cpp lines 912-922)
// with the .em source swapped from `load_em_file(path)` to
// `load_em_bytes(embedded_ptr, embedded_len)`. No lexer, no parser, no sema,
// no codegen-tree-walker at runtime — the .em is pre-compiled; load is
// memcpy + reloc patch + native binding resolution.
//
// Links: ember + ember_frontend + the standard extension libs (the same
// native allowlist the CLI registers, so any CLI-compiled .em loads). Does
// NOT link ember_import (no source imports at runtime). Does NOT parse/sema/
// codegen (the .em is pre-compiled — the v4 raw-x86 load path is memcpy +
// reloc patch, no re-emit).
//
// Footer format (12 bytes, little-endian, appended AFTER the .em at the very
// end of the file):
//   magic      : u32 = 0x454D4244  ("EMBD" — ember bundle, appended)
//   em_length  : u64              (byte length of the .em just appended)
//
// The stub reads the last 12 bytes of its own file, checks the magic, reads
// em_length, seeks back 12 + em_length bytes from the end, reads the .em.

#include "../src/engine.hpp"          // ember_call_void
#include "../src/em_loader.hpp"       // load_em_bytes, LoadedModule
#include "../src/em_file.hpp"         // EM_MAGIC etc. (for reference)
#include "../src/context.hpp"         // context_t, EMBER_SETJMP
#include "../src/trap_locs.hpp"       // GA-DIAG-04: format_trap_message / format_trap_callers
#include "../src/lifecycle.hpp"       // host_signature_ok (K5)
#include "../src/platform.hpp"        // platform::executable_path

#include "ext_vec.hpp"
#include "ext_quat.hpp"
#include "ext_mat.hpp"
#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_math.hpp"
#include "ext_map.hpp"
#include "ext_sync.hpp"
#include "ext_lifecycle.hpp"
#include "ext_io.hpp"
#include "ext_call_raw.hpp"     // self-hosting Stage 4 gap: call_raw(fn_ptr,arg)->i64

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#  include <signal.h>
#  include <unistd.h>
#  include "../src/safety.hpp"           // stack_headroom_bytes (the stack-overflow guard below)
#  define EMBER_STUB_STACK_GUARD 1
#endif
#if defined(_WIN32)
#  include <windows.h>
#endif

// The appended-bundle footer magic ("EMBD" — ember bundle, appended).
// Distinct from EM_MAGIC ("EMBL" = 0x454D424C) and EM_SIG_MAGIC ("EMSG" =
// 0x454D5347) so the stub can tell "I have an embedded module" from "I'm a
// plain stub with no .em" and from a coincidental byte pattern.
constexpr uint32_t EM_BUNDLE_MAGIC          = 0x454D4244u;  // "EMBD" (v1, 12 bytes)
constexpr uint32_t EM_BUNDLE_MAGIC_V2       = 0x454D4232u;  // "EMB2" (v2, 20 bytes with mem_limit)
constexpr uint32_t EM_BUNDLE_FOOTER_SIZE    = 12u;          // u32 magic + u64 em_length
constexpr uint32_t EM_BUNDLE_FOOTER_V2_SIZE = 20u;          // u64 mem_limit + u32 magic + u64 em_length

#ifdef EMBER_STUB_STACK_GUARD
// A bundle is raw native code with no depth or stack checks (F118), so a runaway or very deep recursion would run into the
// guard page and kill the process with SIGSEGV. The stub turns that one fault into the clean trap the other hosts give
// (GA-SAFE-06): a handler on its own stack tells "the fault lies at the stack's lower edge" from any other fault, prints the
// trap and exits 70, as ember_stub_trap does. Any other fault keeps its default action.
static uintptr_t g_stub_stack_low = 0;
static void stub_stack_fault(int sig, siginfo_t* si, void*) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(si->si_addr);
    if (g_stub_stack_low && a + (uintptr_t(8) << 20) >= g_stub_stack_low && a < g_stub_stack_low + (uintptr_t(64) << 10)) {
        static const char msg[] = "ember_stub: RUNTIME TRAP: stack overflow: call depth exceeded (stack overflow)\n";
        if (write(2, msg, sizeof msg - 1) < 0) {}
        _exit(70);
    }
    signal(sig, SIG_DFL);   // not ours: run the faulting instruction again under the default action
}
static void stub_install_stack_guard() {
    const size_t head = ember::safety::stack_headroom_bytes();
    if (head == SIZE_MAX) return;
    g_stub_stack_low = reinterpret_cast<uintptr_t>(__builtin_frame_address(0)) - head;
    static char alt[64 * 1024];
    stack_t ss{}; ss.ss_sp = alt; ss.ss_size = sizeof alt;
    if (sigaltstack(&ss, nullptr) != 0) return;
    struct sigaction sa{}; sa.sa_sigaction = stub_stack_fault; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
}
#endif

// Trap stub for guards in re-emitted .em IR (F124): record the trap and
// longjmp to the entry checkpoint; never return into JIT code.
extern "C" void ember_stub_trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        ctx->last_error = detail ? detail : "<no detail>";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::fprintf(stderr, "ember_stub: unhandled trap (no checkpoint): %s\n", detail ? detail : "?");
    std::abort();
}

// Mirror the CLI's register_standard_bindings (same native allowlist). The
// stub must register every native the script uses so the loader can resolve
// the .em's symbolic native bindings by name. Registering all standard
// extensions means any script that compiles with the CLI loads with the stub.
static void register_standard_bindings(
        std::unordered_map<std::string, ember::NativeSig>& natives) {
    using namespace ember;
    ext_vec::register_natives(natives); ext_quat::register_natives(natives);
    ext_mat::register_natives(natives); ext_string::register_natives(natives);
    ext_array::register_natives(natives); ext_math::register_natives(natives);
    ext_map::register_natives(natives);
    ext_sync::register_natives(natives); ext_lifecycle::register_natives(natives);
    ext_io::register_natives(natives, /*console_free=*/true);
    ext_call_raw::register_natives(natives);
    // Publish overload names into the allowlist (same as the CLI: the .em
    // loader resolves overloads by their sema-resolved fn_name).
    OpOverloadTable overloads;
    ext_vec::register_overloads(overloads); ext_quat::register_overloads(overloads);
    ext_mat::register_overloads(overloads); ext_string::register_overloads(overloads);
    for (const auto& item : overloads.entries) {
        const OpOverload& o = item.second;
        NativeSig sig; sig.name = o.fn_name; sig.fn_ptr = o.fn_ptr;
        sig.ret = o.ret; sig.params = o.params;
        natives[o.fn_name] = std::move(sig);
    }
}

// Find this exe's own path through the shared platform helper
// (GetModuleFileNameW on Windows, _NSGetExecutablePath + realpath on macOS,
// /proc/self/exe on Linux). The stub used to read only /proc/self/exe on
// POSIX, so every bundle built on macOS exited 2 at startup (F148/F175).
// There is deliberately NO argv[0] fallback: argv[0] is chosen by whoever
// exec()s the stub, and would let a caller point it at another file's
// appended EMBD payload. An empty result fails closed.
static std::filesystem::path get_own_exe_path() {
#if defined(_WIN32)
    // Keep the wide-char API on Windows (non-ASCII install paths).
    wchar_t buf[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return std::filesystem::path();
    return std::filesystem::path(buf);
#else
    const std::string p = ember::platform::executable_path();
    return p.empty() ? std::filesystem::path() : std::filesystem::path(p);
#endif
}

int main(int argc, char** argv) {
    // 1. Find this exe's own path.
    std::filesystem::path self = get_own_exe_path();
    if (self.empty()) {
        std::fprintf(stderr, "ember_stub: cannot determine own executable path\n");
        return 2;
    }

    // 2. Read the footer (last 12 bytes) + the appended .em.
    std::ifstream f(self, std::ios::binary | std::ios::ate);
    if (!f) {
        std::fprintf(stderr, "ember_stub: cannot open own executable: %s\n",
                     self.string().c_str());
        return 2;
    }
    std::streampos end_pos = f.tellg();
    if (end_pos < 0) {
        std::fprintf(stderr, "ember_stub: cannot determine file size\n");
        return 2;
    }
    uint64_t file_size = static_cast<uint64_t>(end_pos);
    if (file_size < EM_BUNDLE_FOOTER_SIZE) {
        std::fprintf(stderr, "ember_stub: no embedded module (file too small)\n");
        return 2;
    }

    // Read the footer (12 bytes: u32 magic + u64 em_length) in one read so
    // gcount() reflects the full 12 bytes.
    f.seekg(static_cast<std::streamoff>(file_size - EM_BUNDLE_FOOTER_SIZE));
    if (!f) {
        std::fprintf(stderr, "ember_stub: seek to footer failed\n");
        return 2;
    }
    uint8_t footer[EM_BUNDLE_FOOTER_SIZE] = {};
    f.read(reinterpret_cast<char*>(footer), EM_BUNDLE_FOOTER_SIZE);
    if (!f || f.gcount() < static_cast<std::streamsize>(EM_BUNDLE_FOOTER_SIZE)) {
        std::fprintf(stderr, "ember_stub: short footer read\n");
        return 2;
    }
    uint32_t magic = 0;
    uint64_t em_len = 0;
    for (int i = 0; i < 4; ++i)
        magic |= uint32_t(footer[i]) << (8 * i);
    for (int i = 0; i < 8; ++i)
        em_len |= uint64_t(footer[4 + i]) << (8 * i);
    if (magic != EM_BUNDLE_MAGIC && magic != EM_BUNDLE_MAGIC_V2) {
        std::fprintf(stderr, "ember_stub: no embedded module (bad footer magic)\n");
        return 2;
    }
    uint64_t footer_size = EM_BUNDLE_FOOTER_SIZE;
    bool mem_limit_set = false;
    uint64_t mem_limit = 0;
    if (magic == EM_BUNDLE_MAGIC_V2) {
        if (file_size < EM_BUNDLE_FOOTER_V2_SIZE) {
            std::fprintf(stderr, "ember_stub: no embedded module (v2 footer truncated)\n");
            return 2;
        }
        f.seekg(static_cast<std::streamoff>(file_size - EM_BUNDLE_FOOTER_V2_SIZE));
        if (!f) {
            std::fprintf(stderr, "ember_stub: seek to v2 footer failed\n");
            return 2;
        }
        uint8_t ml_buf[8] = {};
        f.read(reinterpret_cast<char*>(ml_buf), 8);
        if (!f || f.gcount() < 8) {
            std::fprintf(stderr, "ember_stub: short v2 footer read\n");
            return 2;
        }
        for (int i = 0; i < 8; ++i)
            mem_limit |= uint64_t(ml_buf[i]) << (8 * i);
        mem_limit_set = true;
        footer_size = EM_BUNDLE_FOOTER_V2_SIZE;
    }
    // Subtraction form is deliberate: `footer_size + em_len` can wrap for a
    // malicious all-ones u64 footer. file_size is already known >= footer.
    // The ember::MAX_FILE_SIZE cap is enforced BEFORE the allocation below:
    // em_len is attacker-controlled (read straight from the appended footer)
    // and the loader's own parse_file cap would only fire AFTER the stub had
    // already allocated em_len bytes. Without this gate a malicious footer
    // whose em_len is below size_t/streamsize max but far above the .em cap
    // (e.g. 1 GiB vs the 256 MiB cap) drives an allocation-amplification / OOM
    // DoS before load_em_bytes ever runs. Fail closed before the allocation.
    if (em_len == 0 || em_len > file_size - footer_size ||
        em_len > ember::MAX_FILE_SIZE ||
        em_len > uint64_t(std::numeric_limits<size_t>::max()) ||
        em_len > uint64_t(std::numeric_limits<std::streamsize>::max())) {
        std::fprintf(stderr, "ember_stub: bad em_length in footer\n");
        return 2;
    }

    // Read the .em (em_len bytes ending just before the footer). Position the
    // file cursor at the start of the em blob first, then contain the
    // allocation: even after the MAX_FILE_SIZE cap a hostile environment (low
    // virtual memory) can still throw std::bad_alloc from the vector ctor, and
    // std::length_error is not possible here (em_len <= size_t max is checked
    // above) but bad_alloc must surface as a clean exit, not terminate.
    f.seekg(static_cast<std::streamoff>(file_size - footer_size - em_len));
    if (!f) {
        std::fprintf(stderr, "ember_stub: seek to em blob failed\n");
        return 2;
    }
    std::vector<uint8_t> em_bytes;
    try {
        em_bytes.resize(static_cast<size_t>(em_len));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ember_stub: cannot allocate %llu bytes for em blob: %s\n",
                     static_cast<unsigned long long>(em_len), e.what());
        return 2;
    }
    f.read(reinterpret_cast<char*>(em_bytes.data()), static_cast<std::streamsize>(em_len));
    if (!f || static_cast<uint64_t>(f.gcount()) < em_len) {
        std::fprintf(stderr, "ember_stub: short em read\n");
        return 2;
    }
    f.close();

    // 3. Register the native allowlist (same as CLI --load-em).
    std::unordered_map<std::string, ember::NativeSig> natives;
    register_standard_bindings(natives);

    // 4. Load the .em from memory.
    // The stub is a trusted host running its own bundled .em (appended at
    // build time, not loaded from an untrusted source), so it grants PERM_FFI
    // and opts in to raw x86 (the bundler emits v3). FIX 3 + Finding B
    // (EM_FORMAT_RED_TEAM 2026-07-11).
    ember::LoadedModule mod;
    std::string lerr;
    ember::EmLoadPolicy em_policy{ember::PERM_FFI, true};
    // F124: the entry is entered through ember_call_void with a context and a
    // checkpoint (step 7), so re-emitted v5/v6 IR gets context-register
    // depth guards that trap through ember_stub_trap (exit 70) instead of
    // overflowing the native stack. The bundler writes raw v3, which is
    // copied, not re-emitted, so a normal bundle is unaffected.
    em_policy.context_reg_guards = true;
    // The bundle carries its own arithmetic mode (--debug at bundle time); the
    // stub runs the module as built.
    em_policy.arith_mode = ember::EmArithMode::Any;
    em_policy.trap_stub = reinterpret_cast<void*>(&ember_stub_trap);
    if (!ember::load_em_bytes(em_bytes.data(), em_bytes.size(), mod, &lerr,
                              nullptr, &natives, nullptr, &em_policy)) {
        std::fprintf(stderr, "ember_stub: load failed: %s\n", lerr.c_str());
        return 2;
    }

    // 5. Find the entry. The bundler persists --fn as mod.entry_slot. A
    // runtime --fn remains available for diagnostics/manual overrides.
    std::string fn_name;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--fn" && i + 1 < argc) {
            fn_name = argv[++i];
        }
    }
    // The called pointer and the checked slot come from ONE decision (K5 /
    // RC59): no --fn -> the bundled entry slot; --fn NAME -> the first
    // export-table row for NAME (entry_by_name's rule). A coroutine body is
    // never a host entry (the loader hands out none); say so explicitly.
    uint32_t selected_slot = mod.entry_slot;
    bool named = fn_name.empty();
    for (const auto& item : mod.name_table)
        if (!fn_name.empty() && item.first == fn_name) { selected_slot = item.second; named = true; break; }
    if (named && selected_slot != ember::EM_NO_ENTRY && mod.is_coroutine_body(selected_slot)) {
        std::fprintf(stderr, "ember_stub: entry '%s' cannot be called by the host: it is a coroutine body\n",
                     fn_name.empty() ? "<bundled entry>" : fn_name.c_str());
        return 2;
    }
    // CX-26: a lambda body is refused too (entry()/entry_by_name() return
    // nullptr for it); report why instead of "not found".
    if (named && selected_slot != ember::EM_NO_ENTRY && mod.is_lambda_body(selected_slot)) {
        std::fprintf(stderr, "ember_stub: entry '%s' cannot be called by the host: it is a lambda body "
                     "(not a host entry)\n",
                     fn_name.empty() ? "<bundled entry>" : fn_name.c_str());
        return 2;
    }
    void* entry = !named ? nullptr
                         : fn_name.empty() ? mod.entry() : mod.entry_by_name(fn_name.c_str());
    if (!entry) {
        std::fprintf(stderr, "ember_stub: entry '%s' not found\n",
                     fn_name.empty() ? "<bundled entry>" : fn_name.c_str());
        return 2;
    }

    // 6. Check the entry's RECORDED signature (K5 / F120). The stub calls it
    //    through ember_call_void, which leaves the entry address and the
    //    context_t* in the argument registers, so only fn() -> void|int|bool
    //    is callable; a slot with no recorded signature (v1) is refused.
    if (selected_slot >= mod.signatures_by_slot.size()) {
        std::fprintf(stderr, "ember_stub: entry has no recorded signature; refusing to call it\n");
        return 2;
    }
    {
        const ember::EmSignature& sig = mod.signatures_by_slot[selected_slot];
        std::string why;
        if (!ember::host_signature_ok(sig.params, sig.ret, ember::HostThunk::Void, &why)) {
            std::fprintf(stderr, "ember_stub: entry cannot be called by the host: %s\n", why.c_str());
            return 2;
        }
    }
    const bool is_void = mod.signatures_by_slot[selected_slot].ret.is_void();

    // 7. Call + exit code, through the context-aware thunk (the old raw
    //    call_i64_i64(entry) cast passed no context at all). The bundle is a
    //    trusted artifact built with guards off (ember_bundle), so the context
    //    carries no budget limit; it is what a context-register module would
    //    read, and the checkpoint is what a native-raised trap returns to.
    ember::context_t ectx;
    ectx.budget_remaining = INT64_MAX;   // trusted bundle: no CPU budget
    ectx.has_checkpoint = true;
    // GA-SAFE-03 / GA-SAFE-12: extension stores charge this context's quota
    // (runtime default, or the --mem-limit value baked into a v2 footer).
    if (mem_limit_set && ectx.store_quota) {
        ectx.store_quota->set_mem_limit(mem_limit);
    }
    ember::StoreContextScope store_scope(&ectx);
    if (EMBER_SETJMP(ectx.checkpoint)) {
        ectx.has_checkpoint = false;
        const ember::TrapReason reason = ember::effective_trap(ectx);
        const ember::TrapLocation loc = ember::effective_trap_loc(ectx);
        const std::string detail = ember::effective_trap_detail(ectx);
        const char* oom = reason == ember::TrapReason::OutOfMemory ? " (out of memory)" : "";
        if (loc.known) {
            std::fprintf(stderr, "ember_stub: RUNTIME TRAP: %s%s\n",
                         ember::format_trap_message(detail, reason, loc).c_str(), oom);
            for (const std::string& l : ember::format_trap_callers(loc))
                std::fprintf(stderr, "ember_stub:   %s\n", l.c_str());
        } else {
            std::fprintf(stderr, "ember_stub: RUNTIME TRAP: %s%s\n", detail.c_str(), oom);
        }
        return 70;
    }
#ifdef EMBER_STUB_STACK_GUARD
    stub_install_stack_guard();
#endif
    int64_t result = ember::ember_call_void(entry, &ectx);
    ectx.has_checkpoint = false;
    if (ectx.pending_trap != ember::TrapReason::None) {
        const ember::TrapReason reason = ectx.pending_trap;
        const ember::TrapLocation loc = ember::effective_trap_loc(ectx);
        const char* oom = reason == ember::TrapReason::OutOfMemory ? " (out of memory)" : "";
        if (loc.known) {
            std::fprintf(stderr, "ember_stub: RUNTIME TRAP: %s%s\n",
                         ember::format_trap_message(ectx.pending_detail, reason, loc).c_str(), oom);
            for (const std::string& l : ember::format_trap_callers(loc))
                std::fprintf(stderr, "ember_stub:   %s\n", l.c_str());
        } else {
            std::fprintf(stderr, "ember_stub: RUNTIME TRAP: %s%s\n", ectx.pending_detail.c_str(), oom);
        }
        return 70;
    }
    return is_void ? 0 : int(result);
}
