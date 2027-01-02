// window_natives.cpp - the natives of the rules: random numbers, input, results, finishing, tracing, the view; the phase check every
// native makes; the wrapping of the natives behind lists and maps. Plan sections 2.3 and 3.
#include "window_internal.hpp"

#include "../../extensions/math/ext_math.hpp"

#include <cmath>
#include <new>

namespace ember::window {

// ---- the table of EW_NATIVE_LIST -----------------------------------------------------------------------------------------------
const uint32_t kNativePhases[N_COUNT] = {
#define X(name, params, ret, phases) phases,
    EW_NATIVE_LIST(X)
#undef X
};
const char* const kNativeNames[N_COUNT] = {
#define X(name, params, ret, phases) name,
    EW_NATIVE_LIST(X)
#undef X
};
static const char* const kNativeParams[N_COUNT] = {
#define X(name, params, ret, phases) params,
    EW_NATIVE_LIST(X)
#undef X
};
static const char* const kNativeRet[N_COUNT] = {
#define X(name, params, ret, phases) ret,
    EW_NATIVE_LIST(X)
#undef X
};

bool native_table_ok() {
    static const char* const e[] = {EW_NATIVE_ENUM_NAMES};
    if (sizeof e / sizeof *e != size_t(N_COUNT)) return false;
    for (int i = 0; i < N_COUNT; ++i) if (std::strcmp(e[i], kNativeNames[i]) != 0) return false;
    return true;
}

void add_native(std::unordered_map<std::string, NativeSig>& m, NativeIndex n, void* fn) {
    NativeSig s;
    s.name = kNativeNames[n];
    s.fn_ptr = fn;
    const char r = kNativeRet[n][0];
    s.ret = r == 'i' ? type_i64() : r == 'b' ? type_bool() : type_void();
    for (const char* p = kNativeParams[n]; *p; ++p)
        s.params.push_back(*p == 'i' ? type_i64() : make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
    s.slice_readonly = std::strchr(kNativeParams[n], 't') != nullptr;     // a text is only read, by every one of them: text(m[k]) is no reason for a warning
    m[s.name] = std::move(s);
}

static const char* phase_list(uint32_t mask, std::string& out) {
    out.clear();
    if (mask & EW_IN_ENTRY) out += "@entry";
    if (mask & EW_IN_STEP) out += std::string(out.empty() ? "" : ", ") + "@on_step";
    if (mask & EW_IN_DRAW) out += std::string(out.empty() ? "" : ", ") + "@on_draw";
    return out.c_str();
}

void native_trap(const std::string& msg) {
    EwRun* r = current();
    if (r && r->active) raise_pending_trap(r->active, TrapReason::IllegalInstruction, msg.c_str());
}

bool enter(NativeIndex n) {
    EwRun* r = current();
    if (!r) return false;
    if (faults().no_phase_check) return true;
    if (r->phase & kNativePhases[n]) return true;
    std::string allowed;
    phase_list(kNativePhases[n], allowed);
    std::string now;
    phase_list(r->phase, now);
    native_trap(std::string(kNativeNames[n]) + "() works only in " + allowed + ", not in " + now);
    return false;
}

namespace {

#define GATE(n, ret) if (!enter(n)) return ret
EwRun& R() { return *current(); }

// ---- rules ----
int64_t n_rnd(int64_t n) {
    GATE(N_rnd, 0);
    EwRun& r = R();
    return rnd_from(r.phase == EW_IN_DRAW ? r.rng_draw : r.rng_rules, n);
}
int64_t n_step() {
    GATE(N_step, 0);
    const int64_t steps = R().steps;
#ifdef EW_TEST_FAULTS
    if (faults().static_leak) {
        static int64_t leaked = 0;     // the fault: a value that outlives the run
        if (steps == 1) ++leaked;
        return steps + (leaked > 1 ? 1 : 0);
    }
#endif
    return steps;
}
void append_trace(EwRun& r, const std::string& line) {
    if (faults().native_no_memory) throw std::bad_alloc();
    if (r.trace.size() + line.size() + 1 > kMaxTraceBytes) return;
    r.trace += line;
    r.trace += '\n';
}
void n_trace(uint8_t* p, int64_t len) {
    GATE(N_trace, );
    append_trace(R(), p && len > 0 ? std::string(reinterpret_cast<const char*>(p), size_t(std::min<int64_t>(len, kMaxTraceBytes))) : std::string());
}
void n_tracen(int64_t v) {
    GATE(N_tracen, );
    append_trace(R(), std::to_string((long long)v));
}
void n_view(int64_t w, int64_t h, int64_t mode) {
    GATE(N_view, );
    EwRun& r = R();
    if (r.view_set) return native_trap("view() was called twice");
    if (w < kViewLeast || w > kViewMost || h < kViewLeast || h > kViewMost)
        return native_trap("view(" + std::to_string((long long)w) + ", " + std::to_string((long long)h) + ") is outside " + std::to_string(kViewLeast) + " to " + std::to_string(kViewMost));
    if (mode != EW_VIEW_FIT && mode != EW_VIEW_EXPAND) return native_trap("view: the mode is VIEW_FIT (0) or VIEW_EXPAND (1)");
    r.view_set = true;
    r.view_w = int32_t(w); r.view_h = int32_t(h); r.view_mode = int32_t(mode);
}

// ---- input ----
inline bool held(const EwInput& in, int64_t k) { return k >= 0 && k < 128 && ((in.keys[k >> 5] >> (k & 31)) & 1u); }
int64_t n_key(int64_t k) { GATE(N_key, 0); return held(R().in_now, k); }
int64_t n_keyp(int64_t k) { GATE(N_keyp, 0); return held(R().in_now, k) && !held(R().in_prev, k); }
int64_t n_keyr(int64_t k) { GATE(N_keyr, 0); return !held(R().in_now, k) && held(R().in_prev, k); }
int64_t n_mouse_x() { GATE(N_mouse_x, 0); return R().in_now.mouse_x; }
int64_t n_mouse_y() { GATE(N_mouse_y, 0); return R().in_now.mouse_y; }
inline bool down(const EwInput& in, int64_t b) { return b >= 0 && b < EW_BUTTONS && ((in.buttons >> b) & 1u); }
int64_t n_mouse(int64_t b) { GATE(N_mouse, 0); return down(R().in_now, b); }
int64_t n_mousep(int64_t b) { GATE(N_mousep, 0); return down(R().in_now, b) && !down(R().in_prev, b); }
int64_t n_mouser(int64_t b) { GATE(N_mouser, 0); return !down(R().in_now, b) && down(R().in_prev, b); }
int64_t n_wheel() { GATE(N_wheel, 0); return R().in_now.wheel; }
int64_t n_mouse_in() { GATE(N_mouse_in, 0); return (R().in_now.flags & EW_MOUSE_IN) != 0; }
int64_t n_focused() { GATE(N_focused, 0); return (R().in_now.flags & EW_FOCUSED) != 0; }

// ---- params ----
const std::vector<int64_t>& params_of(const EwRun& r) {
#ifdef EW_TEST_FAULTS
    if (faults().params_shared) {      // the fault: one place for all runs, filled by the one that began last
        static std::vector<int64_t> last;
        if (r.phase == EW_IN_ENTRY) last = r.params;
        return last;
    }
#endif
    return r.params;
}
int64_t n_params() { GATE(N_params, 0); return int64_t(params_of(R()).size()); }
int64_t n_param(int64_t i) {
    GATE(N_param, 0);
    const std::vector<int64_t>& p = params_of(R());
    if (uint64_t(i) < p.size()) return p[size_t(i)];
    if (faults().param_anywhere) return 0;
    native_trap("param(" + std::to_string((long long)i) + "): the run has " + std::to_string(p.size()) + (p.size() == 1 ? " param" : " params") +
                (p.empty() ? "" : p.size() == 1 ? ", number 0" : ", numbers 0 to " + std::to_string(p.size() - 1)));
    return 0;
}

// ---- results ----
void n_result(int64_t slot, int64_t v) {
    GATE(N_result, );
    if (slot < 0 || slot >= kResultSlots) return native_trap("result: slot " + std::to_string((long long)slot) + " is outside 0 to 15");
    if (v < -kMaxResult || v > kMaxResult) return native_trap("result: the value " + std::to_string((long long)v) + " is outside -(2^53 - 1) to 2^53 - 1");
    R().results[slot] = v;
}
void n_finish(int64_t reason) {
    GATE(N_finish, );
    if (reason < 0 || reason > kMaxFinishReason) return native_trap("finish: the reason " + std::to_string((long long)reason) + " is outside 0 to 2^31 - 1");
    EwRun& r = R();
    if (!r.finished) { r.finished = true; r.finish_reason = int32_t(reason); }
}

// ---- floats: one pattern for every NaN (plan 2.4) ----
uint64_t n_f64_bits(double v) {
    if (v != v) return 0x7ff8000000000000ull;
    uint64_t b = 0; std::memcpy(&b, &v, sizeof b); return b;
}
uint64_t n_f32_bits(float v) {
    if (v != v) return 0x7fc00000u;
    uint32_t b = 0; std::memcpy(&b, &v, sizeof b); return b;
}

}  // namespace

void register_window_natives(std::unordered_map<std::string, NativeSig>& m) {
    add_native(m, N_rnd, (void*)&n_rnd); add_native(m, N_step, (void*)&n_step);
    add_native(m, N_trace, (void*)&n_trace); add_native(m, N_tracen, (void*)&n_tracen);
    add_native(m, N_view, (void*)&n_view);
    add_native(m, N_key, (void*)&n_key); add_native(m, N_keyp, (void*)&n_keyp); add_native(m, N_keyr, (void*)&n_keyr);
    add_native(m, N_mouse_x, (void*)&n_mouse_x); add_native(m, N_mouse_y, (void*)&n_mouse_y);
    add_native(m, N_mouse, (void*)&n_mouse); add_native(m, N_mousep, (void*)&n_mousep); add_native(m, N_mouser, (void*)&n_mouser);
    add_native(m, N_wheel, (void*)&n_wheel); add_native(m, N_mouse_in, (void*)&n_mouse_in); add_native(m, N_focused, (void*)&n_focused);
    add_native(m, N_result, (void*)&n_result); add_native(m, N_finish, (void*)&n_finish);
    add_native(m, N_param, (void*)&n_param); add_native(m, N_params, (void*)&n_params);
    register_draw_natives(m);
    register_sound_natives(m);
    if (auto it = m.find("f64_bits"); it != m.end()) it->second.fn_ptr = (void*)&n_f64_bits;
    if (auto it = m.find("f32_bits"); it != m.end()) it->second.fn_ptr = (void*)&n_f32_bits;
}

// ---- the natives behind T[..] and map[K]V (plan 2.3, point 2) ------------------------------------------------------------------
namespace {
struct Hid { const char* name; int rule; };
const Hid g_hid[] = {
#define X(n, r) {n, r},
    EW_HIDDEN_NATIVE_LIST(X)
#undef X
};
constexpr int kHid = int(sizeof g_hid / sizeof g_hid[0]);

// The language's own functions behind these names find the store of a list by the address of its place (ListStore::find). Here the run that is playing says
// it: the globals of every compiled game lie at the same address (window_game.cpp), so an address does not tell two runs apart. The operation and its
// words are the same. (`p` that is no place of this run's: the store says so itself.)
enum HidOp : int {
    O_push, O_insert, O_pop, O_remove, O_remove_swap, O_set_len, O_reserve, O_map_find, O_map_at, O_found, O_find_text, O_at_text, O_text_eq, O_text_cmp, O_map_put, O_put_text,
    O_map_remove, O_remove_text, O_set_text
};
// in the order of EW_HIDDEN_NATIVE_LIST (checked with the names in wrap_hidden_natives)
const char* const kHidOps[] = {"__ember_list_push", "__ember_list_insert", "__ember_list_pop", "__ember_list_remove", "__ember_list_remove_swap", "__ember_list_set_len",
                               "__ember_list_reserve", "__ember_map_find", "__ember_map_at", "__ember_map_found", "__ember_map_find_text", "__ember_map_at_text",
                               "__ember_text_eq", "__ember_text_cmp", "__ember_map_put", "__ember_map_put_text", "__ember_map_remove", "__ember_map_remove_text", "__ember_map_set_text"};
static_assert(sizeof kHidOps / sizeof *kHidOps == size_t(kHid), "EW_HIDDEN_NATIVE_LIST has another length: give the new name its operation");

ListStore* store_of(const char* what) {
    EwRun* r = current();
    if (r && r->lists) return r->lists.get();
    if (r && r->active) raise_pending_trap(r->active, TrapReason::BoundsCheck, (std::string(what) + ": not a list").c_str());
    return nullptr;
}
int64_t op2(int o, uint8_t* p, int64_t n) {
    ListStore* s = store_of(kHidOps[o]);
    if (!s) return -1;
    switch (o) {
        case O_push: return s->push(p, n);
        case O_pop: return s->pop(p, n);
        case O_found: return s->text_found(p, n);
        default: return -1;
    }
}
int64_t op3(int o, uint8_t* p, int64_t n, int64_t k) {
    ListStore* s = store_of(kHidOps[o]);
    if (!s) return -1;
    switch (o) {
        case O_insert: return s->insert(p, n, k);
        case O_remove: return s->remove(p, n, k);
        case O_remove_swap: return s->remove_swap(p, n, k);
        case O_set_len: return s->set_len(p, n, k);
        case O_reserve: return s->reserve(p, n, k);
        case O_map_find: return s->map_find(p, n, k);
        case O_map_at: return s->map_at(p, n, k);
        case O_map_put: return s->map_put(p, n, k);
        case O_map_remove: return s->map_remove(p, n, k);
        default: return -1;
    }
}
int64_t op4(int o, uint8_t* p, int64_t n, uint8_t* k, int64_t m) {
    if (o == O_text_eq) return ListStore::text_eq(p, n, k, m);
    if (o == O_text_cmp) return faults().views_compare ? (p < k ? -1 : p > k ? 1 : 0) : ListStore::text_cmp(p, n, k, m);
    ListStore* s = store_of(kHidOps[o]);
    if (!s) return -1;
    switch (o) {
        case O_find_text: return s->text_find(p, n, k, m);
        case O_at_text: return s->text_at(p, n, k, m);
        case O_put_text: return s->text_put(p, n, k, m);
        case O_remove_text: return s->text_remove(p, n, k, m);
        case O_set_text: return s->text_set_found(p, n, k, m);
        default: return -1;
    }
}

bool shut(int i) {
    EwRun* r = current();
    if (!r || r->phase != EW_IN_DRAW) return false;
    if (faults().allow_remove_swap && std::strcmp(g_hid[i].name, "__ember_list_remove_swap") == 0) return false;
    if (g_hid[i].rule == 0 || (faults().shut_put && g_hid[i].rule == 2)) {
        native_trap(std::string(g_hid[i].name) + ": a list or map must not change its keys or length in @on_draw");
        return true;
    }
    return false;
}
template <int I> int64_t h1(uint8_t* p, int64_t n) {
    if (shut(I)) return -1;
    return op2(I, p, n);
}
template <int I> int64_t h2(uint8_t* p, int64_t n, int64_t k) {
    if (shut(I)) return -1;
    EwRun* r = current();
    if (r && r->phase == EW_IN_DRAW && g_hid[I].rule == 2) {
        const int64_t at = op3(O_map_find, p, n, k);
        if (at < 0) native_trap("a new key of a map in @on_draw");
        return at;
    }
    return op3(I, p, n, k);
}
template <int I> int64_t h3(uint8_t* p, int64_t n, uint8_t* k, int64_t m) {
    if (shut(I)) return -1;
    EwRun* r = current();
    if (r && r->phase == EW_IN_DRAW && g_hid[I].rule == 2) {
        const int64_t at = op4(O_find_text, p, n, k, m);
        if (at < 0) native_trap("a new key of a map in @on_draw");
        return at;
    }
    return op4(I, p, n, k, m);
}
template <int I> void wrap_from(std::unordered_map<std::string, NativeSig>& m, std::string& bad) {
    if constexpr (I < kHid) {
        auto it = m.find(g_hid[I].name);
        if (it == m.end()) bad += std::string(" missing ") + g_hid[I].name;
        else {
            NativeSig& s = it->second;
            s.fn_ptr = s.params.size() == 1 ? (void*)&h1<I> : s.params[1].is_slice ? (void*)&h3<I> : (void*)&h2<I>;
        }
        wrap_from<I + 1>(m, bad);
    }
}
}  // namespace

std::string wrap_hidden_natives(std::unordered_map<std::string, NativeSig>& m) {
    std::string bad;
    // a name with __ember_ that the list does not know is shut: refused, so that what the language adds is looked at first
    for (const auto& kv : m)
        if (kv.first.compare(0, 8, "__ember_") == 0) {
            bool in = false;
            for (const auto& h : g_hid) in = in || kv.first == h.name;
            if (!in) bad += " unlisted " + kv.first;
        }
    for (int i = 0; i < kHid; ++i) if (std::strcmp(kHidOps[i], g_hid[i].name) != 0) bad += std::string(" out of order ") + g_hid[i].name;
    wrap_from<0>(m, bad);
    return bad;
}

void window_natives_of(std::unordered_map<std::string, NativeSig>& m, std::string* bad) {
    ext_math::register_natives(m);
    register_list_natives(m);
    register_window_natives(m);
    *bad = wrap_hidden_natives(m);
}

}  // namespace ember::window
