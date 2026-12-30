// GA-DIAG-04: see trap_locs.hpp.
#include "trap_locs.hpp"
#include <atomic>
#include <map>
#include <mutex>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace ember {

// ---------------------------------------------------------------- tables
void FnDebugLocs::note(uint32_t off, uint32_t line, uint32_t col) {
    if (line == 0) return;
    if (!entries.empty()) {
        DebugLocEntry& last = entries.back();
        if (last.line == line && last.col == col) return;
        if (last.off == off) { last.line = line; last.col = col; return; }
    }
    entries.push_back({off, line, col});
}

bool FnDebugLocs::lookup(uint32_t off, uint32_t& line, uint32_t& col) const {
    if (entries.empty()) return false;
    size_t lo = 0, hi = entries.size();   // first entry with e.off > off
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (entries[mid].off <= off) lo = mid + 1; else hi = mid;
    }
    const DebugLocEntry& e = entries[lo ? lo - 1 : 0];
    line = e.line; col = e.col;
    return true;
}

// ---------------------------------------------------------------- registry
namespace {
struct Range { size_t size; std::shared_ptr<const FnDebugLocs> t; };
std::mutex& mu_ref() { static auto* m = new std::mutex; return *m; }  // immortal
// Immortal: a Module (and its executable pages) can outlive static destruction order, e.g. a runtime held in a
// function-local static or a global created after this registry. Unregistering into a destroyed map was a double
// free / SIGSEGV at exit.
std::map<uintptr_t, Range>& ranges() { static auto* m = new std::map<uintptr_t, Range>(); return *m; }
std::atomic<size_t> g_count{0};
}

void debug_locs_register(const void* code, size_t size, std::shared_ptr<const FnDebugLocs> t) {
    if (!code || !t) return;
    std::lock_guard<std::mutex> lk(mu_ref());
    ranges()[reinterpret_cast<uintptr_t>(code)] = Range{size, std::move(t)};
    g_count.store(ranges().size(), std::memory_order_relaxed);
}

size_t debug_locs_count() { return g_count.load(std::memory_order_relaxed); }

void debug_locs_unregister(const void* code) {
    if (g_count.load(std::memory_order_relaxed) == 0) return;
    std::lock_guard<std::mutex> lk(mu_ref());
    ranges().erase(reinterpret_cast<uintptr_t>(code));
    g_count.store(ranges().size(), std::memory_order_relaxed);
}

std::shared_ptr<const FnDebugLocs> debug_locs_find(const void* pc, uint32_t* off) {
    if (g_count.load(std::memory_order_relaxed) == 0) return nullptr;
    const uintptr_t p = reinterpret_cast<uintptr_t>(pc);
    std::lock_guard<std::mutex> lk(mu_ref());
    auto& m = ranges();
    auto it = m.upper_bound(p);
    if (it == m.begin()) return nullptr;
    --it;
    if (p - it->first >= it->second.size) return nullptr;
    if (off) *off = uint32_t(p - it->first);
    return it->second.t;
}

// ---------------------------------------------------------------- frames
TrapFrame make_trap_frame(const SourceMap* smap, const std::string& fn, uint32_t line, uint32_t col) {
    TrapFrame f;
    f.fn = fn;
    f.col = col;
    if (smap && line) {
        SourceMap::Pos p = smap->map(line);
        f.file = smap->file_name(p.file);
        f.line = p.line;
    } else {
        f.file = "<script>";
        f.line = line;
    }
    if (f.file.empty()) f.file = "<script>";
    return f;
}

TrapFrame make_trap_frame(const FnDebugLocs& t, uint32_t line, uint32_t col) {
    return make_trap_frame(t.smap.get(), t.fn, line, col);
}

// ---------------------------------------------------------------- capture
#if defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP) || defined(__EMSCRIPTEN__)
const void* debug_trap_capture_fn(TrapCaptureAbi, bool) { return nullptr; }
const void* debug_trap_capture_ex_fn(TrapCaptureAbi) { return nullptr; }
#else
namespace {

#if defined(__GNUC__) || defined(__clang__)
#define EMBER_NOINLINE __attribute__((noinline))
#define EMBER_NO_ASAN __attribute__((no_sanitize("address")))
#elif defined(_MSC_VER)
#define EMBER_NOINLINE __declspec(noinline)
#define EMBER_NO_ASAN
#else
#define EMBER_NOINLINE
#define EMBER_NO_ASAN
#endif

// Reads JIT frames (no unwind info, not ASan-instrumented memory): swallows
// every exception, never throws across the JIT frame.
EMBER_NOINLINE EMBER_NO_ASAN void capture_impl(context_t* ctx, void* fp, const void* pc,
                                              TrapOpMode mode, int64_t op0, int64_t op1, int64_t op2) noexcept {
    if (!ctx) return;
    try {
        uint32_t off = 0;
        auto t = debug_locs_find(static_cast<const char*>(pc) - 1, &off);
        if (!t) { ctx->last_trap_loc = TrapLocation{}; return; }
        TrapLocation L;
        uint32_t line = 0, col = 0;
        t->lookup(off, line, col);
        L.known = true;
        L.site = make_trap_frame(*t, line, col);
        switch (mode) {
            case TrapOpMode::Pair:
                L.operand_count = 2; L.operands[0] = op0; L.operands[1] = op1; break;
            case TrapOpMode::PairUnsigned:
                L.operand_count = 2; L.operands_unsigned = true;
                L.operands[0] = op0; L.operands[1] = op1; break;
            case TrapOpMode::Single:
                L.operand_count = 1; L.operands[0] = op0; break;
            case TrapOpMode::Triple:
                L.operand_count = 3; L.operands[0] = op0; L.operands[1] = op1; L.operands[2] = op2; break;
            default: break;
        }
        L.thrown_value = ctx->thrown_value;
        // Frame-pointer walk: only frames whose return address lies in
        // registered JIT code are followed, so a non-JIT frame is never read.
        uintptr_t* f = static_cast<uintptr_t*>(fp);
        while (f && (reinterpret_cast<uintptr_t>(f) % 8) == 0) {
            const uintptr_t ret = f[1];
            uint32_t roff = 0;
            auto ct = debug_locs_find(reinterpret_cast<const void*>(ret - 1), &roff);
            if (!ct) break;
            if (L.callers.size() == kMaxTrapCallers) { L.callers_truncated = true; break; }
            uint32_t cl = 0, cc = 0;
            ct->lookup(roff, cl, cc);
            L.callers.push_back(make_trap_frame(*ct, cl, cc));
            uintptr_t* nf = reinterpret_cast<uintptr_t*>(f[0]);
            if (nf <= f) break;
            f = nf;
        }
        ctx->last_trap_loc = std::move(L);
    } catch (...) {
    }
}

#if defined(_MSC_VER)
#define EMBER_RETADDR() _ReturnAddress()
#else
#define EMBER_RETADDR() __builtin_return_address(0)
#endif

} // namespace

inline TrapOpMode sanitize_trap_op_mode(uint64_t m) {
    return (m <= uint64_t(TrapOpMode::Triple)) ? TrapOpMode(m) : TrapOpMode::None;
}

extern "C" {
EMBER_NOINLINE void ember_debug_trap_capture(context_t* ctx, void* fp) {
    capture_impl(ctx, fp, EMBER_RETADDR(), TrapOpMode::None, 0, 0, 0);
}
EMBER_NOINLINE void ember_debug_trap_capture_ops(context_t* ctx, void* fp, int64_t a, int64_t b) {
    capture_impl(ctx, fp, EMBER_RETADDR(), TrapOpMode::Pair, a, b, 0);
}
EMBER_NOINLINE void ember_debug_trap_capture_ex(context_t* ctx, void* fp, int64_t a, int64_t b, int64_t c, uint64_t mode) {
    capture_impl(ctx, fp, EMBER_RETADDR(), sanitize_trap_op_mode(mode), a, b, c);
}
#if defined(__x86_64__) && !defined(_WIN32)
__attribute__((ms_abi, noinline)) void ember_debug_trap_capture_w64(context_t* ctx, void* fp) {
    capture_impl(ctx, fp, EMBER_RETADDR(), TrapOpMode::None, 0, 0, 0);
}
__attribute__((ms_abi, noinline)) void ember_debug_trap_capture_ops_w64(context_t* ctx, void* fp, int64_t a, int64_t b) {
    capture_impl(ctx, fp, EMBER_RETADDR(), TrapOpMode::Pair, a, b, 0);
}
__attribute__((ms_abi, noinline)) void ember_debug_trap_capture_ex_w64(context_t* ctx, void* fp, int64_t a, int64_t b, int64_t c, uint64_t mode) {
    capture_impl(ctx, fp, EMBER_RETADDR(), sanitize_trap_op_mode(mode), a, b, c);
}
#endif
}

const void* debug_trap_capture_fn(TrapCaptureAbi abi, bool with_ops) {
#if defined(_WIN32)
    // Windows: the native convention IS Win64; there is no SysV code.
    if (abi != TrapCaptureAbi::Win64) return nullptr;
    return with_ops ? reinterpret_cast<const void*>(&ember_debug_trap_capture_ops)
                    : reinterpret_cast<const void*>(&ember_debug_trap_capture);
#elif defined(__x86_64__)
    if (abi == TrapCaptureAbi::Native)
        return with_ops ? reinterpret_cast<const void*>(&ember_debug_trap_capture_ops)
                        : reinterpret_cast<const void*>(&ember_debug_trap_capture);
    return with_ops ? reinterpret_cast<const void*>(&ember_debug_trap_capture_ops_w64)
                    : reinterpret_cast<const void*>(&ember_debug_trap_capture_w64);
#else
    // aarch64 (and others): only the native AAPCS64 convention exists.
    if (abi != TrapCaptureAbi::Native) return nullptr;
    return with_ops ? reinterpret_cast<const void*>(&ember_debug_trap_capture_ops)
                    : reinterpret_cast<const void*>(&ember_debug_trap_capture);
#endif
}

const void* debug_trap_capture_ex_fn(TrapCaptureAbi abi) {
#if defined(_WIN32)
    if (abi != TrapCaptureAbi::Win64) return nullptr;
    return reinterpret_cast<const void*>(&ember_debug_trap_capture_ex);
#elif defined(__x86_64__)
    return (abi == TrapCaptureAbi::Native)
        ? reinterpret_cast<const void*>(&ember_debug_trap_capture_ex)
        : reinterpret_cast<const void*>(&ember_debug_trap_capture_ex_w64);
#else
    if (abi != TrapCaptureAbi::Native) return nullptr;
    return reinterpret_cast<const void*>(&ember_debug_trap_capture_ex);
#endif
}
#endif  // native capture

// ---------------------------------------------------------------- report
namespace {
std::string pos_str(const TrapFrame& f) {
    std::string s;
    if (f.line) {
        s = f.file + ":" + std::to_string(f.line);
        if (f.col) s += ":" + std::to_string(f.col);
        s += " in " + f.fn;
    } else {
        s = "in " + f.fn;
    }
    return s;
}
}

std::string trap_detail_with_reason(const std::string& detail, TrapReason reason) {
    const std::string r = trap_reason_str(reason);
    if (detail == r) return detail;
    if (reason == TrapReason::AssertFailed && detail.compare(0, r.size(), r) == 0) return detail;
    return detail + " (" + r + ")";
}

std::string format_trap_message(const std::string& detail, TrapReason reason, const TrapLocation& loc) {
    std::string msg = trap_detail_with_reason(detail, reason);
    if (!loc.known) return msg;
    // D7: a pending trap's site is where the next budget check noticed it.
    std::string out = loc.via_pending
        ? "noticed at " + pos_str(loc.site) + " (raised earlier by a native call): " + msg
        : pos_str(loc.site) + ": " + msg;
    if (reason == TrapReason::BoundsCheck && loc.operand_count == 2)
        out += " [index " + std::to_string(loc.operands[0]) + ", length " + std::to_string(loc.operands[1]) + "]";
    else if (reason == TrapReason::BoundsCheck && loc.operand_count == 3)
        out += " [range " + std::to_string(loc.operands[0]) + ".." + std::to_string(loc.operands[1]) + ", length " + std::to_string(loc.operands[2]) + "]";
    else if ((reason == TrapReason::DivByZero || reason == TrapReason::DivOverflow) && loc.operand_count == 2) {
        if (loc.operands_unsigned)
            out += " [dividend " + std::to_string(static_cast<uint64_t>(loc.operands[0])) +
                   ", divisor " + std::to_string(static_cast<uint64_t>(loc.operands[1])) + "]";
        else
            out += " [dividend " + std::to_string(loc.operands[0]) +
                   ", divisor " + std::to_string(loc.operands[1]) + "]";
    } else if (reason == TrapReason::IntegerOverflow && loc.operand_count == 2)
        out += " [lhs " + std::to_string(loc.operands[0]) + ", rhs " + std::to_string(loc.operands[1]) + "]";
    else if (reason == TrapReason::IntegerOverflow && loc.operand_count == 1)
        out += " [operand " + std::to_string(loc.operands[0]) + "]";
    else if (reason == TrapReason::UnhandledThrow)
        out += " [thrown " + std::to_string(loc.thrown_value) + "]";
    return out;
}

std::vector<std::string> format_trap_callers(const TrapLocation& loc) {
    std::vector<std::string> out;
    if (!loc.known) return out;
    for (const TrapFrame& f : loc.callers) out.push_back("called from " + pos_str(f));
    if (loc.callers_truncated) out.push_back("called from ... (more frames omitted)");
    return out;
}

} // namespace ember
