// window_abi.cpp - the C interface of ember_window.hpp. No function throws: an exception becomes a trap of the run, or null from the ones that make one.
#include "window_internal.hpp"

#include <cstdlib>
#include <new>

using namespace ember::window;

// The engine hash: the build puts the SHA-256 of the file, with these 32 bytes as 0xEE, in their place (stamp_hash.mjs). Defined here and nowhere else, so
// that the mark stands exactly once in the file. Natively nobody stamps it: all 0xEE.
#define E8 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE
namespace {
struct EwMark { char name[33]; uint8_t hash[32]; };
__attribute__((used)) volatile const EwMark ew_mark = {EW_ENGINE_MARK, {E8, E8, E8, E8}};
}
#undef E8

EW_API uint32_t ew_abi_version(void) { return kAbiVersion; }
EW_API const uint8_t* ew_engine_hash(void) { return const_cast<const uint8_t*>(ew_mark.hash); }
EW_API void* ew_alloc(uint32_t bytes) {
    void* p = std::malloc(bytes ? bytes : 1);
    return p || !forget_readings(false) ? p : std::malloc(bytes ? bytes : 1);
}
EW_API void ew_free(void* p) { std::free(p); }

EW_API EwRun* ew_start(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const int64_t* params, uint32_t n_params) {
    try {
        return make_run(src, len, seed, limits, flags, {params, n_params});
    } catch (...) {
        return nullptr;
    }
}
EW_API void ew_destroy(EwRun* run) {
    try { delete run; } catch (...) {}
}
EW_API int32_t ew_status(const EwRun* run) { return run ? run->status : int32_t(EW_NOT_STARTED); }
EW_API EwInput* ew_input(EwRun* run) { return run ? &run->in_next : nullptr; }

EW_API int32_t ew_step(EwRun* run) {
    if (!run || run->status != EW_RUNNING) return EW_RUN_IS_OVER;
    take_air();
    try {
        const EwInput in = run->in_next;
        if (!input_valid(*run, in)) return EW_BAD_INPUT;
        if ((run->flags & EW_RECORD) && log_size_with(*run, in) > run->limits.log_bytes) { run->status = EW_LOG_LIMIT; return run->status; }
        play_step(*run);
    } catch (...) {
        run->status = EW_TRAPPED;
        run->memory_trap = true;
        try { run->diag.add("internal", 0, 0, "@on_step: out of memory"); } catch (...) {}
    }
    return run->status;
}
EW_API uint32_t ew_steps(const EwRun* run) { return run ? run->steps : 0; }
EW_API uint32_t ew_units(const EwRun* run) { return run ? run->units_last : 0; }
EW_API uint64_t ew_units_run(const EwRun* run) { return run ? run->units_run : 0; }
EW_API const int64_t* ew_results(const EwRun* run) {
    static const int64_t zero[kResultSlots] = {};
    return run ? run->results : zero;
}
EW_API int32_t ew_finish_reason(const EwRun* run) { return run && run->finished ? run->finish_reason : 0; }
EW_API uint64_t ew_state_hash(const EwRun* run) {
    if (!run || run->status == EW_NOT_STARTED) return 0;
    try { RunScope s(const_cast<EwRun*>(run)); return compute_state_hash(*run); } catch (...) { return 0; }
}
EW_API const char* ew_diag(EwRun* run, uint32_t* len) {
    static const char empty[] = "";
    if (!run) { if (len) *len = 0; return empty; }
    try {
        run->diag_out = run->diag.text + run->draw_line;
    } catch (...) {}
    if (len) *len = uint32_t(run->diag_out.size());
    return run->diag_out.c_str();
}
EW_API const char* ew_trace(EwRun* run, uint32_t* len) {
    static const char empty[] = "";
    if (!run) { if (len) *len = 0; return empty; }
    if (len) *len = uint32_t(run->trace.size());
    return run->trace.c_str();
}
EW_API void ew_trace_clear(EwRun* run) { if (run) run->trace.clear(); }
EW_API const uint8_t* ew_log(EwRun* run, uint32_t* len) {
    uint32_t scratch = 0;
    if (!len) len = &scratch;
    *len = 0;
    if (!run || !(run->flags & EW_RECORD) || run->status == EW_NOT_STARTED) return nullptr;
    try { return build_log(*run, len); } catch (...) { *len = 0; return nullptr; }
}

EW_API EwRun* ew_replay(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags,
                        const int64_t* params, uint32_t n_params) {
    try {
        return replay_log(src, len, seed, limits, log, log_len, flags, {params, n_params});
    } catch (...) {
        return nullptr;
    }
}
EW_API EwRun* ew_start_game(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const EwGame* game,
                            const int64_t* params, uint32_t n_params) {
    try {
        return make_run(src, len, seed, limits, flags, {params, n_params}, game);
    } catch (...) {
        return nullptr;
    }
}
EW_API EwRun* ew_replay_game(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags,
                             const EwGame* game, const int64_t* params, uint32_t n_params) {
    try {
        return replay_log(src, len, seed, limits, log, log_len, flags, {params, n_params}, game);
    } catch (...) {
        return nullptr;
    }
}
EW_API int32_t ew_reason(const EwRun* run) { return run ? run->reason : int32_t(EW_R_MEMORY); }

EW_API int32_t ew_draw(EwRun* run, int32_t alpha, int32_t view_w, int32_t view_h) {
    if (!run || run->status == EW_NOT_STARTED) return 1;
    take_air();
    try {
        return draw_run(*run, alpha, view_w, view_h);
    } catch (...) {
        run->list.clear();
        run->cut = 0;
        return 1;
    }
}
EW_API const uint32_t* ew_draw_list(EwRun* run, uint32_t* words) {
    static const uint32_t none[1] = {0};
    if (!run) { if (words) *words = 0; return none; }
    if (words) *words = uint32_t(run->list.size());
    return run->list.empty() ? none : run->list.data();
}
EW_API uint32_t ew_draw_cut(const EwRun* run) { return run ? run->cut : 0; }
EW_API void ew_view(const EwRun* run, int32_t out[3]) {
    out[0] = run ? run->view_w : kViewDefaultW;
    out[1] = run ? run->view_h : kViewDefaultH;
    out[2] = run ? run->view_mode : 0;
}
EW_API const uint8_t* ew_sprite(const EwRun* run_c, uint32_t id, uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0;
    if (!run_c || id >= uint32_t(kSprites)) return nullptr;
    EwRun* run = const_cast<EwRun*>(run_c);
    SpriteSlot& s = run->sprites[id];
    if (s.kind == 1) {
        try {
            if (!s.rgba_ok) {
                s.rgba.assign(size_t(s.w) * size_t(s.h) * 4, 0);
                for (size_t i = 0; i < s.idx.size(); ++i) {
                    if (s.idx[i] >= kPalette) continue;     // clear
                    const uint32_t c = run->palette[s.idx[i]];
                    s.rgba[i * 4] = uint8_t(c >> 24); s.rgba[i * 4 + 1] = uint8_t(c >> 16); s.rgba[i * 4 + 2] = uint8_t(c >> 8); s.rgba[i * 4 + 3] = uint8_t(c);
                }
                s.rgba_ok = true;
            }
        } catch (...) { return nullptr; }
        out[0] = 1; out[1] = uint32_t(s.w); out[2] = uint32_t(s.h); out[3] = uint32_t(s.rgba.size());
        return s.rgba.data();
    }
    if (s.kind == 2) {
        out[0] = 2; out[3] = uint32_t(s.name.size());
        return reinterpret_cast<const uint8_t*>(s.name.data());
    }
    return nullptr;
}
