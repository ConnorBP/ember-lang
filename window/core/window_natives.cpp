// window_natives.cpp - the natives of the rules: random numbers, input, results, finishing, tracing, the view; the phase check every
// native makes; the wrapping of the natives behind lists and maps. Plan sections 2.3 and 3.
#include "window_internal.hpp"

#include "../../extensions/math/ext_math.hpp"

#include <cmath>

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
    register_draw_natives(m);
    register_sound_natives(m);
    if (auto it = m.find("f64_bits"); it != m.end()) it->second.fn_ptr = (void*)&n_f64_bits;
    if (auto it = m.find("f32_bits"); it != m.end()) it->second.fn_ptr = (void*)&n_f32_bits;
}

// ---- the natives behind T[..] and map[K]V (plan 2.3, point 2) ------------------------------------------------------------------
namespace {
struct Hid { const char* name; int rule; void* orig; };
Hid g_hid[] = {
#define X(n, r) {n, r, nullptr},
    EW_HIDDEN_NATIVE_LIST(X)
#undef X
};
constexpr int kHid = int(sizeof g_hid / sizeof g_hid[0]);
int64_t (*g_find)(uint8_t*, int64_t, int64_t) = nullptr;
int64_t (*g_find_text)(uint8_t*, int64_t, uint8_t*, int64_t) = nullptr;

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
    return reinterpret_cast<int64_t (*)(uint8_t*, int64_t)>(g_hid[I].orig)(p, n);
}
template <int I> int64_t h2(uint8_t* p, int64_t n, int64_t k) {
    if (shut(I)) return -1;
    EwRun* r = current();
    if (r && r->phase == EW_IN_DRAW && g_hid[I].rule == 2) {
        const int64_t at = g_find(p, n, k);
        if (at < 0) native_trap("a new key of a map in @on_draw");
        return at;
    }
    return reinterpret_cast<int64_t (*)(uint8_t*, int64_t, int64_t)>(g_hid[I].orig)(p, n, k);
}
template <int I> int64_t h3(uint8_t* p, int64_t n, uint8_t* k, int64_t m) {
    if (shut(I)) return -1;
    EwRun* r = current();
    if (r && r->phase == EW_IN_DRAW && g_hid[I].rule == 2) {
        const int64_t at = g_find_text(p, n, k, m);
        if (at < 0) native_trap("a new key of a map in @on_draw");
        return at;
    }
    return reinterpret_cast<int64_t (*)(uint8_t*, int64_t, uint8_t*, int64_t)>(g_hid[I].orig)(p, n, k, m);
}
template <int I> void wrap_from(std::unordered_map<std::string, NativeSig>& m, std::string& bad) {
    if constexpr (I < kHid) {
        auto it = m.find(g_hid[I].name);
        if (it == m.end()) bad += std::string(" missing ") + g_hid[I].name;
        else {
            NativeSig& s = it->second;
            if (!g_hid[I].orig) g_hid[I].orig = s.fn_ptr;       // the language's own, taken once: it never changes
            const void* now = g_hid[I].orig;
            (void)now;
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
    // the lookups that put and the like use; taken from the table before it is wrapped (the pointers are the language's, the same every time)
    static int64_t (*find)(uint8_t*, int64_t, int64_t) = nullptr;
    static int64_t (*find_text)(uint8_t*, int64_t, uint8_t*, int64_t) = nullptr;
    if (!find) { auto a = m.find("__ember_map_find"); if (a != m.end()) find = reinterpret_cast<decltype(find)>(a->second.fn_ptr); }
    if (!find_text) { auto a = m.find("__ember_map_find_text"); if (a != m.end()) find_text = reinterpret_cast<decltype(find_text)>(a->second.fn_ptr); }
    g_find = find; g_find_text = find_text;
    wrap_from<0>(m, bad);
    return bad;
}

}  // namespace ember::window
