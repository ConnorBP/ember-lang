// window_game.cpp - running a game that was compiled ahead of time: the notes that tie a game.wasm to its source and its engine (ew_game), the area in which its
// globals lie, and calling it. docs/planning/plan_EMBER_WINDOW_COMPILED.md; the layouts are in ember_window.hpp. Making one: window/compile.
#include "window_internal.hpp"

#include <new>

namespace ember::window {

struct EwGame {
    uint32_t number = 0;
    std::string misfit;                 // why it does not belong to this engine; empty: it does
    std::string answer;                 // what ew_game_misfit gave last
    uint8_t source_sha[32] = {};
    uint32_t stack_bytes = 0, texts_at = 0, globals_at = 0, globals_bytes = 0, least_depth = 0, most_depth = 0;
    int32_t slots[3] = {-1, -1, -1};
    std::vector<std::string> details;
    struct Site { uint8_t reason; uint16_t detail; uint32_t line, col; };
    std::vector<Site> sites;
    std::vector<uint8_t> texts;
};

// ---- the area --------------------------------------------------------------------------------------------------------------------
// One place in the engine's memory whose address the linker fixes, the same in every instance of this build: the compiled code has it built in. The work counter
// and the depth limit it reads are those of g_context, so the natives charge the very counter that the compiled code looks at.
namespace {
alignas(16) uint8_t g_area[kGameArea];
context_t g_context;
EwRun* g_in_area = nullptr;             // whose globals lie there; null: nobody's
const EwGame* g_texts_of = nullptr;     // whose texts lie there

uint32_t address(const void* p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); }     // (natively only the low half: nothing is run from it there)
}  // namespace

int64_t game_globals(const EwGame& g) { return int64_t(reinterpret_cast<intptr_t>(g_area)) + g.globals_at; }

bool game_is_of(const EwGame& g, const Reading& r) {
    return (g.globals_bytes == r.first.size() || faults().game_fits_all) && g.slots[0] == r.entry_slot && g.slots[1] == r.step_slot && g.slots[2] == r.draw_slot;
}

uint8_t* block(EwRun& r) {
    if (!r.game) return r.store.data();
    const EwGame& g = *r.game;
    uint8_t* const at = g_area + g.globals_at;
    if (g_in_area == &r) return at;
    if (g_in_area && !faults().game_stays) std::memcpy(g_in_area->store.data(), g_area + g_in_area->game->globals_at, g_in_area->store.size());
    if (g_texts_of != &g) {
        if (!g.texts.empty() && !faults().game_no_texts) std::memcpy(g_area + g.texts_at, g.texts.data(), g.texts.size());
        g_texts_of = &g;
    }
    if (!r.store.empty() && !(faults().game_stays && g_in_area)) std::memcpy(at, r.store.data(), r.store.size());
    g_in_area = &r;
    return at;
}
void leave_area(EwRun& r) {
    if (g_in_area == &r) g_in_area = nullptr;
}

// ---- calling -----------------------------------------------------------------------------------------------------------------------
#if !defined(__EMSCRIPTEN__)
static int32_t ew_game_call(uint32_t, int32_t, uint32_t*) { return 2; }
#endif

// The same call as the interpreter's in run_call, with the same context, the same natives and the same words for a trap.
CallOutcome run_compiled(EwRun& r, int slot, uint32_t phase, int64_t budget) {
    CallOutcome out;
    if (slot < 0) return out;
    block(r);
    context_t& c = g_context;
    c.reset_for_call();
    c.budget_remaining = budget;
    c.max_call_depth = int32_t(r.limits.depth);
    c.catch_depth = 0;
    c.has_checkpoint = false;
    const uint32_t before_phase = r.phase;
    context_t* before_active = r.active;
    r.phase = phase;
    r.active = &c;
    RunScope scope(&r);
    uint32_t* const trap = reinterpret_cast<uint32_t*>(g_area);
    int32_t how = 0;
    bool no_memory = false;
    try {
        StoreContextScope store_scope(&c);
        how = ew_game_call(r.game->number, slot, trap);
    } catch (const std::exception&) {        // out of a native: the engine had no memory for something (as in run_call)
        how = 1;
        no_memory = !faults().host_exception_traps;
    }
    r.phase = before_phase;
    r.active = before_active;
    const int64_t left = c.pending_trap != TrapReason::None ? c.pending_budget_left : c.budget_remaining;
    out.used = uint64_t(std::max<int64_t>(0, budget - std::max<int64_t>(left, 0)));
    if (how == 0 && c.pending_trap == TrapReason::None) return out;
    out.trapped = true;
    if (how == 1 && !no_memory && *trap >= 1 && *trap <= r.game->sites.size()) {
        const EwGame::Site& s = r.game->sites[*trap - 1];
        c.last_trap = TrapReason(s.reason);
        c.last_error = r.game->details[s.detail];
        out.loc = Loc{s.line, s.col};
    }
    out.memory = no_memory || how == 2 || r.list_memory.ran_out;        // (2: the loader gives this instance up and says so; nothing of this is read)
    out.message = out.memory ? std::string(phase_name(phase)) + ": out of memory" : trap_text(c, phase_name(phase));
    return out;
}

// ---- the notes ------------------------------------------------------------------------------------------------------------------------
namespace {
struct In {      // reading the notes; `bad` once something does not fit
    const uint8_t* p;
    const uint8_t* end;
    bool bad = false;
    In(const uint8_t* d, size_t n) : p(d), end(d + n) {}
    size_t left() const { return size_t(end - p); }
    const uint8_t* take(size_t n) { if (bad || left() < n) { bad = true; return nullptr; } const uint8_t* q = p; p += n; return q; }
    uint32_t u8() { const uint8_t* q = take(1); return q ? *q : 0; }
    uint32_t u16() { const uint32_t a = u8(); return a | u8() << 8; }
    uint32_t u32() { const uint32_t a = u16(); return a | u16() << 16; }
    std::string text(uint32_t n) { const uint8_t* q = take(n); return q ? std::string(reinterpret_cast<const char*>(q), n) : std::string(); }
};

const char kAgain[] = "; make it again with ember_window_compile.mjs";

void read_notes(EwGame& g, const uint8_t* p, uint32_t len) {
    In in(p, len);
    const uint8_t* magic = in.take(4);
    if (!magic || std::memcmp(magic, "EWGM", 4) != 0) { g.misfit = "this is no game compiled for Ember Window"; return; }
    if (in.u8() != kGameVersion) { g.misfit = std::string("this game.wasm was made by another version of the engine") + kAgain; return; }
    in.take(3);
    const uint8_t* eh = in.take(32);
    const volatile uint8_t* mine = ew_engine_hash();
    bool same = eh != nullptr;
    for (int i = 0; same && i < 32; ++i) same = eh[i] == mine[i];
    if (!same && !faults().game_fits_all) { g.misfit = std::string("this game.wasm was made for another build of the engine (ember_window.wasm)") + kAgain; return; }
    // The notes end in a sum of themselves: a changed letter of a text or a line number would show nowhere else. (Of the code nobody can take one here: the engine is
    // given the finished module and never its bytes.)
    uint8_t sum[32];
    if (len >= 32) sha256(p, len - 32, sum);
    if (len < 32 || (std::memcmp(sum, p + len - 32, 32) != 0 && !faults().game_sum_unseen)) { g.misfit = std::string("this game.wasm is damaged") + kAgain; return; }
    in.end -= 32;
    if (const uint8_t* sha = in.take(32)) std::memcpy(g.source_sha, sha, 32);
    const uint32_t area = in.u32(), used = in.u32();
    g.stack_bytes = in.u32(); g.texts_at = in.u32();
    const uint32_t texts = in.u32();
    g.globals_at = in.u32(); g.globals_bytes = in.u32(); g.least_depth = in.u32(); g.most_depth = in.u32();
    for (int32_t& s : g.slots) s = int32_t(in.u32());
    for (uint32_t n = in.u32(); n && !in.bad; --n) { const uint32_t k = in.u32(); g.details.push_back(in.text(k)); }
    for (uint32_t n = in.u32(); n && !in.bad; --n) {
        EwGame::Site s;
        s.reason = uint8_t(in.u8()); in.u8(); s.detail = uint16_t(in.u16()); s.line = in.u32(); s.col = in.u32();
        if (s.detail >= g.details.size()) in.bad = true;
        g.sites.push_back(s);
    }
    if (const uint8_t* t = in.take(texts)) g.texts.assign(t, t + texts);
    const uint64_t end = uint64_t(g.globals_at) + g.globals_bytes;
    if (in.bad || in.left() || area != address(g_area) || used > kGameArea || end > kGameArea || uint64_t(g.texts_at) + texts > g.globals_at ||
        uint64_t(kGameTrapBytes) + g.stack_bytes > g.texts_at || g.globals_at % 16)
        g.misfit = std::string("this game.wasm is damaged") + kAgain;
}
}  // namespace
}  // namespace ember::window

// ---- C interface -----------------------------------------------------------------------------------------------------------------------
using namespace ember::window;

EW_API void ew_game_places(uint32_t out[3]) {
    out[0] = address(g_area);
    out[1] = address(&g_context.budget_remaining);
    out[2] = address(&g_context.max_call_depth);
}
EW_API EwGame* ew_game(const uint8_t* notes, uint32_t len, uint32_t number) {
    try {
        std::unique_ptr<EwGame> g(new EwGame);
        g->number = number;
        read_notes(*g, notes, len);
        return g.release();
    } catch (...) {
        return nullptr;
    }
}
EW_API void ew_game_free(EwGame* game) {
    if (game && g_texts_of == game) g_texts_of = nullptr;
    delete game;
}
EW_API const char* ew_game_misfit(EwGame* game, const uint8_t* src, uint32_t src_len, const EwLimits* limits, uint32_t* len) {
    static const char none[] = "no game";
    if (!game) { if (len) *len = sizeof none - 1; return none; }
    try {
        game->answer = game->misfit;
        if (game->answer.empty() && src && !faults().game_fits_all) {
            uint8_t sha[32];
            sha_of_source(src, src_len, sha);
            const uint32_t depth = limits ? limits->depth : kDefaultLimits.depth;
            if (std::memcmp(sha, game->source_sha, 32) != 0) game->answer = std::string("this game.wasm was made from another source") + kAgain;
            else if (depth < game->least_depth) game->answer = "compiled, this game needs limits.depth of at least " + std::to_string(game->least_depth) + ", and " + std::to_string(depth) + " was given";
            else if (depth > game->most_depth) game->answer = "compiled, this game allows limits.depth up to " + std::to_string(game->most_depth) + ", and " + std::to_string(depth) + " was given";
        }
    } catch (...) {}
    if (len) *len = uint32_t(game->answer.size());
    return game->answer.c_str();
}
EW_API uint32_t ew_native(const char* name, uint32_t len) {
    try {
        static const std::unordered_map<std::string, ember::NativeSig>* all = nullptr;       // made once, never changed
        if (!all) {
            auto* m = new std::unordered_map<std::string, ember::NativeSig>;
            std::string bad;
            window_natives_of(*m, &bad);
            all = m;
        }
        const std::string want(name, len);
        const auto it = all->find(want == "$fmod" ? std::string("fmod_f64") : want);
        return it == all->end() ? 0 : uint32_t(reinterpret_cast<uintptr_t>(it->second.fn_ptr));
    } catch (...) {
        return 0;
    }
}
