// load_timing.hpp - EMBER_LOAD_TIMING=1: nanoseconds per phase of loading a cart (parse, sema, lowering, emission, mapping).
// Off (the default) a scope costs one load of a cached flag and a branch; nothing is printed. The sums are process-wide and printed
// to stderr by lt_report() (the console calls it after every load).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace ember {

enum class LtPhase : int {
    Lex, Parse, Prep, LandPrep, Prep2, GlobInit, Sema, Layouts, Lower, Nodepth, Verify, CopyFn, Counts, PlanFrame, PfScan, PfIndex, PfDefs, PfRegOnly, PfOut, PlanRegs, Prologue, PreSeed, Body, Finish,
    Fixups, Emit, EmitDtor, NativeCheck, ImageCopy, MapPage, MemCheck, AllocRw, Seal, DbgLocs, EcLoad, ShPrepass, ShReach, ShWrap, ShRename, ShTail, Other, kCount
};

inline const char* lt_name(LtPhase p) {
    static const char* const n[] = {"lex", "parse", "prep", "land_prep", "prep2", "glob_init", "sema", "layouts", "lower", "nodepth", "verify", "copy_fn", "counts", "plan_frame", "pf_scan", "pf_index", "pf_defs", "pf_regonly", "pf_out",
                                    "plan_regs", "prologue", "preseed", "body", "finish", "fixups", "emit_total", "emit_dtor", "native_check", "image_copy",
                                    "map_page", "mem_check", "alloc_rw", "seal", "dbg_locs", "ec_load", "sh_prepass", "sh_reach", "sh_wrap", "sh_rename", "sh_tail", "other"};
    return n[int(p)];
}

struct LtState {
    int on = -1;
    uint64_t ns[int(LtPhase::kCount)] = {};
    uint64_t calls[int(LtPhase::kCount)] = {};
};
inline LtState& lt_state() { static LtState s; return s; }
inline bool lt_on() {
    LtState& s = lt_state();
    if (s.on < 0) { const char* e = std::getenv("EMBER_LOAD_TIMING"); s.on = (e && *e && *e != '0') ? 1 : 0; }
    return s.on == 1;
}
inline uint64_t lt_now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
}
struct LtScope {
    LtPhase p; uint64_t t0;
    explicit LtScope(LtPhase ph) : p(ph), t0(lt_on() ? lt_now() : 0) {}
    ~LtScope() { if (t0) { LtState& s = lt_state(); s.ns[int(p)] += lt_now() - t0; ++s.calls[int(p)]; } }
    LtScope(const LtScope&) = delete;
    LtScope& operator=(const LtScope&) = delete;
};
// A chain: mk.to(Phase) charges the time since the previous mark (or the construction) to Phase. One line per boundary.
struct LtMark {
    uint64_t t;
    LtMark() : t(lt_on() ? lt_now() : 0) {}
    void to(LtPhase ph) {
        if (!t) return;
        const uint64_t n = lt_now();
        LtState& s = lt_state();
        s.ns[int(ph)] += n - t; ++s.calls[int(ph)];
        t = n;
    }
};
// Prints "LOADTIME label phase=ms ..." and zeroes the sums. No-op when off.
inline void lt_report(const char* label) {
    if (!lt_on()) return;
    LtState& s = lt_state();
    std::fprintf(stderr, "LOADTIME %s", label ? label : "");
    for (int i = 0; i < int(LtPhase::kCount); ++i)
        if (s.calls[i]) std::fprintf(stderr, " %s=%.2f/%llu", lt_name(LtPhase(i)), double(s.ns[i]) / 1e6, (unsigned long long)s.calls[i]);
    std::fprintf(stderr, "\n");
    for (int i = 0; i < int(LtPhase::kCount); ++i) { s.ns[i] = 0; s.calls[i] = 0; }
}

}  // namespace ember
#define EMBER_LT_CAT2(a, b) a##b
#define EMBER_LT_CAT(a, b) EMBER_LT_CAT2(a, b)
#define EMBER_LT(phase) ::ember::LtScope EMBER_LT_CAT(ember_lt_, __LINE__)(::ember::LtPhase::phase)
