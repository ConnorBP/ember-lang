// standin.cpp - the C interface of ember_window.hpp without a language behind it, for the loader's tests (engine_stop_test.mjs): the "source" of a game is one
// word that says where the module is to stop the JavaScript engine or to have no memory. Built beside the real module, never given away.
#include "ember_window.hpp"

#include <cstdlib>
#include <cstring>
#include <string>

using namespace ember::window;

// The test changes the byte behind the mark to get a module that speaks another version.
struct Abi { char mark[20]; uint8_t version; };
__attribute__((used)) volatile const Abi g_abi = {"STANDIN-ABI-VERSION", uint8_t(kAbiVersion)};
static uint8_t g_hash[32] = {0xEE};
static int64_t g_results[kResultSlots];
static int32_t g_numbers[64];

struct ember::window::EwRun { std::string word; EwInput in{}; uint32_t steps = 0; };

static bool stops(const EwRun* r, const char* where) {
    if (r->word == where) __builtin_trap();
    return false;
}

EW_API uint32_t ew_abi_version(void) { return g_abi.version; }
EW_API const uint8_t* ew_engine_hash(void) { return g_hash; }
EW_API const uint16_t* ew_font(void) { return reinterpret_cast<const uint16_t*>(g_numbers); }
EW_API void* ew_alloc(uint32_t n) { return std::malloc(n ? n : 1); }
EW_API void ew_free(void* p) { std::free(p); }
EW_API EwRun* ew_start(const uint8_t* src, uint32_t len, uint32_t, const EwLimits*, uint32_t, const int64_t*, uint32_t) {
    EwRun* r = new EwRun;
    r->word.assign(reinterpret_cast<const char*>(src), len);
    if (r->word == "no memory") { delete r; return nullptr; }
    stops(r, "start");
    return r;
}
EW_API void ew_destroy(EwRun* r) { stops(r, "destroy"); delete r; }
EW_API int32_t ew_status(const EwRun*) { return EW_RUNNING; }
EW_API EwInput* ew_input(EwRun* r) { return &r->in; }
EW_API int32_t ew_step(EwRun* r) { stops(r, "step"); r->steps++; return EW_RUNNING; }
EW_API uint32_t ew_steps(const EwRun* r) { return r->steps; }
EW_API uint32_t ew_units(const EwRun*) { return 0; }
EW_API uint64_t ew_units_run(const EwRun*) { return 0; }
EW_API const int64_t* ew_results(const EwRun* r) { stops(r, "results"); return g_results; }
EW_API int32_t ew_finish_reason(const EwRun*) { return 0; }
EW_API uint64_t ew_state_hash(const EwRun* r) { return 1 + r->steps; }
EW_API const char* ew_diag(EwRun*, uint32_t* len) { *len = 0; return ""; }
EW_API const char* ew_trace(EwRun*, uint32_t* len) { *len = 0; return ""; }
EW_API void ew_trace_clear(EwRun*) {}
EW_API const uint8_t* ew_log(EwRun* r, uint32_t* len) { *len = 0; return r->word == "no memory for the log" ? nullptr : g_hash; }
EW_API EwRun* ew_replay(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t*, uint32_t, uint32_t flags, const int64_t*, uint32_t) {
    EwRun* r = ew_start(src, len, seed, limits, flags);
    if (r) stops(r, "replay");
    return r;
}
EW_API int32_t ew_reason(const EwRun*) { return EW_OK; }
EW_API int32_t ew_draw(EwRun* r, int32_t, int32_t, int32_t) { stops(r, "draw"); return 0; }
EW_API const uint32_t* ew_draw_list(EwRun*, uint32_t* words) { *words = 0; return reinterpret_cast<const uint32_t*>(g_numbers); }
EW_API uint32_t ew_draw_cut(const EwRun*) { return 0; }
EW_API void ew_view(const EwRun*, int32_t out[3]) { out[0] = kViewDefaultW; out[1] = kViewDefaultH; out[2] = 0; }
EW_API const uint8_t* ew_sprite(const EwRun*, uint32_t, uint32_t out[4]) { std::memset(out, 0, 16); return nullptr; }
EW_API const int32_t* ew_sounds(const EwRun*, uint32_t out[2]) { out[0] = out[1] = 0; return g_numbers; }
EW_API const int32_t* ew_sound_filters(const EwRun*) { return g_numbers; }
EW_API const int32_t* ew_sound_mix(const EwRun*) { return g_numbers; }
// (no word of the tests has to do with a game compiled ahead of time: these are there because the loader asks for all of them)
EW_API void ew_game_places(uint32_t out[3]) { out[0] = out[1] = out[2] = 0; }
EW_API EwGame* ew_game(const uint8_t*, uint32_t, uint32_t) { return nullptr; }
EW_API void ew_game_free(EwGame*) {}
EW_API const char* ew_game_misfit(EwGame*, const uint8_t*, uint32_t, const EwLimits*, uint32_t* len) { *len = 0; return ""; }
EW_API uint32_t ew_native(const char*, uint32_t) { return 0; }
EW_API EwRun* ew_start_game(const uint8_t*, uint32_t, uint32_t, const EwLimits*, uint32_t, const EwGame*, const int64_t*, uint32_t) { return nullptr; }
EW_API EwRun* ew_replay_game(const uint8_t*, uint32_t, uint32_t, const EwLimits*, const uint8_t*, uint32_t, uint32_t, const EwGame*, const int64_t*, uint32_t) { return nullptr; }
