// ext_string.cpp - ember extension: mutable string host-store type + overloads.
// Relocated from prism/src/prism/prism_script_host.cpp (string block) during
// the restructure Section 6 audit. The host-sink-coupled `print_string` native
// STAYED in prism (it routes through the host's print sink); this extension
// exposes slot() so that native can read a string handle's content. The
// type, handle ABI, from_* converters, concat/eq overloads are unchanged.
#include "ext_string.hpp"
#include "ast.hpp"
#include "binding_builder.hpp"  // BindingBuilder: deduped I/H/add registration
#include "../gc/ext_gc.hpp"     // c1 GC trace-callback facade (leaf registration)
#include "handle_table.hpp"     // generation-tagged handles (GA-SAFE-03)
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ember;  // bind_handle, BindingBuilder, type_* singletons

namespace ember::ext_string {

// --- string host store: generation-tagged handles (see src/handle_table.hpp).
// The table owns the mutex that serializes every store operation, so concurrent
// context_t's calling string natives cannot race on growth (Sec-5). The strings
// never block or run script code, so natives hold one table lock for their
// whole body (lock rule c: two-handle natives get() both from ONE lock).
static HandleTable<std::string> g_strings;
using SLock = HandleTable<std::string>::Locked;
// Match the other host containers: one string may own at most 1 GiB.
static constexpr size_t MAX_STRING_BYTES = size_t(1) << 30;

// ===========================================================================
// c1 GC trace-callback integration (LEAF).
//
// A `string` holds chars (1-byte std::string bytes) -- it contains NO GC-
// managed children. We therefore register a no-op LEAF trace callback (it
// reports nothing) rather than scanning the character bytes as pointers: a
// char sequence could otherwise look like a live heap address and create a
// FALSE ROOT, keeping an unrelated object alive. Registering the leaf callback
// marks the extension as a known GC-aware leaf so the no-child layout is
// explicit + guarded against a future regression that might (incorrectly)
// reinterpret the char bytes. The callback reports nothing, so it can never
// root or false-root any object.
//
// The token is THREAD-LOCAL (the GC runtime is thread-local). Registered lazily
// on the first string creation, only when the GC runtime is already initialized
// on this thread (gc_runtime_initialized), so a thread that never uses the GC
// stays in pure non-GC mode. gc_reset() invalidates tokens; the next creation
// re-registers. reset() unregisters. No write barrier (no pointer stores). See
// ext_array.cpp for the synchronization / deadlock rationale (identical).
static thread_local ember::gc::GcTraceToken g_trace_token = 0;

// The leaf trace callback: reports nothing (string holds chars, not GC ptrs).
// No mutex is needed: the body is empty, so the callback never touches the
// process-wide store (unlike array/map, whose callbacks walk g_arrays/g_maps
// under the string table lock). Intentionally reports nothing so char bytes are never
// reinterpreted as pointers (no false roots).
static void string_leaf_trace_cb(void* /*user_data*/, ember::gc::GcTraceVisitor& /*visitor*/) {
    // Leaf: no GC-managed children. Intentionally reports nothing so char
    // bytes are never reinterpreted as pointers (no false roots).
}

// Ensure exactly one leaf trace callback is registered on this thread's GC
// runtime, re-registering if the previous token was invalidated by gc_reset().
// Called UNDER the string table lock by str_new. No-op when the GC runtime is not
// initialized on this thread (pure non-GC mode).
static void ensure_gc_leaf_cb() {
    if (!ember::ext_gc::gc_runtime_initialized()) return;
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);  // no-op if stale
    }
    g_trace_token = ember::ext_gc::gc_register_trace_callback(nullptr, &string_leaf_trace_cb);
}

// Unregister this thread's leaf trace callback (teardown). Called UNDER
// the string table lock by reset().
static void drop_gc_leaf_cb() {
    if (g_trace_token != 0) {
        ember::ext_gc::gc_unregister_trace_callback(g_trace_token);
        g_trace_token = 0;
    }
}
// A null-handle result is a hard failure, never silent: note it so the Locked's
// destructor (or str_flush at the end of a lock-free path) raises OutOfMemory
// after the table mutex is released.
static int64_t str_fail(store_detail::FailKind k) noexcept {
    store_note_failure("string", k);
    return 0;
}
static int64_t str_new(SLock& L, std::string s) noexcept {
    if (s.size() > MAX_STRING_BYTES) return str_fail(store_detail::FailCap);
    try {
        const uint64_t n = s.size();
        int64_t h = L.alloc(std::move(s), n, "string");
        if (h != 0) ensure_gc_leaf_cb();  // c1: register leaf trace cb (idempotent) on this thread
        return h;
    } catch (const std::bad_alloc&) {
        return str_fail(store_detail::FailAlloc);
    } catch (const std::length_error&) {
        return str_fail(store_detail::FailAlloc);
    }
}

// ---------------------------------------------------------------------------
// Worst-case linear substring search (F110).
//
// std::string::find is a first-byte scan + memcmp at every candidate in both
// libc++ and libstdc++: O((n-m+1)*m). Native body time is outside the script
// budget and string_find holds the string table lock, so a script-built 1 MiB
// haystack + 512 KiB needle ran for ~15 s in one call (quadratic in sizes the
// 1 GiB string cap allows). This is the Crochemore-Perrin Two-Way algorithm
// (the one glibc/musl memmem use): O(n + m) time, O(1) extra space (no table
// sized by a script-controlled needle). Platform memmem is not used: macOS /
// MinGW give no complexity guarantee.
static size_t two_way_critical_factorization(const uint8_t* x, size_t m, size_t* period) {
    // m >= 1. Short needles: the trivial factorization.
    if (m < 3) { *period = 1; return m - 1; }
    // Maximal suffix under '<' (unsigned wraparound: SIZE_MAX is "-1").
    size_t ms = SIZE_MAX, j = 0, k = 1, p = 1;
    while (j + k < m) {
        const uint8_t a = x[j + k], b = x[ms + k];
        if (a < b) { j += k; k = 1; p = j - ms; }
        else if (a == b) { if (k != p) ++k; else { j += p; k = 1; } }
        else { ms = j++; k = p = 1; }
    }
    const size_t p_fwd = p;
    // Maximal suffix under the reversed order.
    size_t ms_rev = SIZE_MAX; j = 0; k = p = 1;
    while (j + k < m) {
        const uint8_t a = x[j + k], b = x[ms_rev + k];
        if (b < a) { j += k; k = 1; p = j - ms_rev; }
        else if (a == b) { if (k != p) ++k; else { j += p; k = 1; } }
        else { ms_rev = j++; k = p = 1; }
    }
    // The longer suffix gives the critical factorization (right half start).
    if (ms_rev + 1 < ms + 1) { *period = p_fwd; return ms + 1; }
    *period = p;
    return ms_rev + 1;
}

// First occurrence of y[0..m) in x[0..n), or SIZE_MAX.
static size_t two_way_find(const uint8_t* x, size_t n, const uint8_t* y, size_t m) {
    if (m == 0) return 0;
    if (m > n) return SIZE_MAX;
    if (m == 1) {
        const void* p = std::memchr(x, y[0], n);
        return p ? size_t(static_cast<const uint8_t*>(p) - x) : SIZE_MAX;
    }
    size_t period = 0;
    const size_t suffix = two_way_critical_factorization(y, m, &period);
    size_t i, j = 0;
    if (std::memcmp(y, y + period, suffix) == 0) {
        // Periodic needle: remember how much of the right half is known to
        // match after a period shift, so no byte is rescanned.
        size_t memory = 0;
        while (j <= n - m) {
            i = suffix > memory ? suffix : memory;
            while (i < m && y[i] == x[i + j]) ++i;
            if (m <= i) {
                i = suffix - 1;
                while (memory < i + 1 && y[i] == x[i + j]) --i;
                if (i + 1 < memory + 1) return j;
                j += period;
                memory = m - period;
            } else {
                j += i - suffix + 1;
                memory = 0;
            }
        }
    } else {
        // The halves differ: any mismatch allows a maximal shift.
        period = (suffix > m - suffix ? suffix : m - suffix) + 1;
        while (j <= n - m) {
            i = suffix;
            while (i < m && y[i] == x[i + j]) ++i;
            if (m <= i) {
                i = suffix - 1;
                while (i != SIZE_MAX && y[i] == x[i + j]) --i;
                if (i == SIZE_MAX) return j;
                j += period;
            } else {
                j += i - suffix + 1;
            }
        }
    }
    return SIZE_MAX;
}
extern "C" {
    static int64_t n_string_new() { auto L = g_strings.lock(); return str_new(L, std::string()); }
    static int64_t n_string_from_slice(uint8_t* p, int64_t len) {
        auto L = g_strings.lock();
        if (len < 0 || (!p && len != 0)) return 0;
        if (uint64_t(len) > uint64_t(MAX_STRING_BYTES)) return str_fail(store_detail::FailCap);
        try {
            if (len == 0) return str_new(L, std::string());
            return str_new(L, std::string(reinterpret_cast<const char*>(p), size_t(len)));
        }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_length(int64_t h) { auto L = g_strings.lock(); auto* s = L.get(h); return s ? int64_t(s->size()) : 0; }
    static int64_t n_string_char_at(int64_t h, int64_t i) {
        auto L = g_strings.lock();
        auto* s = L.get(h);
        // F134: compare in 64 bits BEFORE narrowing: on wasm32 size_t(i)
        // wraps an index >= 2^32 onto an in-range one.
        if (!s || i < 0 || uint64_t(i) >= uint64_t(s->size())) return 0;
        return int64_t(uint8_t((*s)[size_t(i)]));
    }
    static int64_t n_string_from_i64(int64_t v) {
        auto L = g_strings.lock();
        try { return str_new(L, std::to_string(v)); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // F136: unsigned decimal (u64 values >= 2^63 printed as negative through
    // string_from_i64). The f-string converter selection for unsigned
    // operands lives in sema (__fstring_to_string).
    static int64_t n_string_from_u64(int64_t v) {
        auto L = g_strings.lock();
        try { return str_new(L, std::to_string(uint64_t(v))); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // A float as text. Every NaN is "nan": with its sign, which the processor chooses, C prints "-nan" on x86-64 and "nan" on AArch64.
    static void float_text(char* buf, size_t size, double v) {
        if (v != v) std::snprintf(buf, size, "nan");
        else std::snprintf(buf, size, "%g", v);
    }
    static int64_t n_string_from_f32(float v) {
        auto L = g_strings.lock();
        char buf[64]; float_text(buf, sizeof buf, v);
        try { return str_new(L, std::string(buf)); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // f-string interpolation converters (Item D). ember's codegen has no
    // real f64 runtime support at all today (no movsd/double-precision
    // emission anywhere) - registering this is safe/forward-compatible, but
    // f64 interpolation isn't exercised by the test suite until that
    // separate gap is closed.
    static int64_t n_string_from_f64(double v) {
        auto L = g_strings.lock();
        char buf[64]; float_text(buf, sizeof buf, v);
        try { return str_new(L, std::string(buf)); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_from_bool(int64_t v) {
        auto L = g_strings.lock();
        try { return str_new(L, v != 0 ? std::string("true") : std::string("false")); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // GA-LANG-16: `{e:?}` in an f-string prints a typed enum value as its variant name. `table` is built by
    // sema: "0=North;1=East;5=South". A value that is no variant prints as its number.
    static int64_t n_string_from_enum(int64_t v, uint8_t* tp, int64_t tlen) {
        auto L = g_strings.lock();
        try {
            if (tlen > 0 && tp) {
                const std::string t(reinterpret_cast<const char*>(tp), size_t(tlen));
                size_t i = 0;
                while (i < t.size()) {
                    size_t semi = t.find(';', i);
                    if (semi == std::string::npos) semi = t.size();
                    const size_t eq = t.find('=', i);
                    if (eq != std::string::npos && eq < semi) {
                        char* endp = nullptr;
                        const long long key = std::strtoll(t.c_str() + i, &endp, 10);
                        if (endp == t.c_str() + eq && key == (long long)v)
                            return str_new(L, t.substr(eq + 1, semi - eq - 1));
                    }
                    i = semi + 1;
                }
            }
            return str_new(L, std::to_string(v));
        }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // interpolating an already-`string`-typed segment needs no conversion -
    // just pass the handle through, so every __fstring_to_string sentinel
    // always resolves to SOME native call (uniform, no codegen special case).
    static int64_t n_string_identity(int64_t h) { return h; }
    static int64_t n_string_concat(int64_t a, int64_t b) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(b);
        if (!x || !y) return 0;
        const size_t xn = x->size(), yn = y->size();
        if (xn > MAX_STRING_BYTES || yn > MAX_STRING_BYTES - xn) return str_fail(store_detail::FailCap);
        try {
            std::string r; r.reserve(xn + yn);
            r += *x;
            r += *y;
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_eq(int64_t a, int64_t b) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(b);
        return (x && y && *x == *y) ? 1 : 0;
    }
    // The order of two strings is that of their bytes, as for two `u8[]` texts: the first byte that differs decides, and the beginning of a
    // longer string comes before it (std::string compares bytes as unsigned). A handle that names no string has no order: false, whatever is asked.
    static bool string_order(int64_t a, int64_t b, int& d) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(b);
        if (!x || !y) return false;
        d = x->compare(*y);
        return true;
    }
    static int64_t n_string_lt(int64_t a, int64_t b) { int d = 0; return string_order(a, b, d) && d < 0 ? 1 : 0; }
    static int64_t n_string_le(int64_t a, int64_t b) { int d = 0; return string_order(a, b, d) && d <= 0 ? 1 : 0; }
    static int64_t n_string_gt(int64_t a, int64_t b) { int d = 0; return string_order(a, b, d) && d > 0 ? 1 : 0; }
    static int64_t n_string_ge(int64_t a, int64_t b) { int d = 0; return string_order(a, b, d) && d >= 0 ? 1 : 0; }
    // string_find: returns the index of the first occurrence of substring b in
    // string a, or -1 if not found. Worst-case linear (two_way_find): the
    // store lock is held for O(len(a) + len(b)), never O(len(a) * len(b)).
    static int64_t n_string_find(int64_t a, int64_t b) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(b);
        if (!x || !y) return -1;
        size_t pos = two_way_find(reinterpret_cast<const uint8_t*>(x->data()), x->size(),
                                  reinterpret_cast<const uint8_t*>(y->data()), y->size());
        return pos == SIZE_MAX ? int64_t(-1) : int64_t(pos);
    }
    // string_substr: returns a new string that is the substring of a starting
    // at index start with length len (clamped to the string's bounds).
    static int64_t n_string_substr(int64_t a, int64_t start, int64_t len) {
        auto L = g_strings.lock();
        auto* x = L.get(a);
        // F134: range checks in 64 bits before any size_t narrowing (wasm32:
        // size_t(start) / size_t(len) would wrap 2^32+k onto k).
        if (!x || start < 0 || uint64_t(start) >= uint64_t(x->size())) return str_new(L, "");
        size_t s = size_t(start);
        const size_t rem = x->size() - s;
        size_t actual_len = (len < 0 || uint64_t(len) >= uint64_t(rem)) ? rem : size_t(len);
        try {
            return str_new(L, x->substr(s, actual_len));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }

    // ---- Tier 0 general manipulation / formatting natives ----
    // Every native holds the string table lock, builds the COMPLETE result in a local
    // std::string, and only then calls str_new (push_back may reallocate
    // g_strings, so no slot pointer is used after that call). Invalid handles
    // yield handle 0; results larger than MAX_STRING_BYTES raise OutOfMemory
    // (same contract as string_concat). Case/whitespace handling is ASCII-only (locale-free).
    static bool ascii_space(char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
    }
    static int64_t n_string_replace(int64_t a, int64_t f, int64_t t) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* from = L.get(f); auto* to = L.get(t);
        if (!x || !from || !to) return 0;
        try {
            if (from->empty()) return str_new(L, std::string(*x));  // nothing to match
            const uint8_t* xd = reinterpret_cast<const uint8_t*>(x->data());
            const uint8_t* fd = reinterpret_cast<const uint8_t*>(from->data());
            const size_t xn = x->size(), fn = from->size(), tn = to->size();
            // Pass 1: count matches (non-overlapping, left to right) so the
            // output size is known and capped BEFORE any allocation.
            uint64_t count = 0; size_t pos = 0;
            while (pos <= xn) {
                size_t r = two_way_find(xd + pos, xn - pos, fd, fn);
                if (r == SIZE_MAX) break;
                ++count; pos += r + fn;
            }
            uint64_t out = uint64_t(xn) - count * uint64_t(fn);
            if (tn != 0 && count > (uint64_t(MAX_STRING_BYTES) + 1) / tn) return str_fail(store_detail::FailCap);
            out += count * uint64_t(tn);
            if (out > uint64_t(MAX_STRING_BYTES)) return str_fail(store_detail::FailCap);
            std::string res; res.reserve(size_t(out));
            pos = 0;
            for (uint64_t i = 0; i < count; ++i) {
                size_t r = two_way_find(xd + pos, xn - pos, fd, fn);
                res.append(*x, pos, r);
                res += *to;
                pos += r + fn;
            }
            res.append(*x, pos, std::string::npos);
            return str_new(L, std::move(res));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_trim(int64_t a) {
        auto L = g_strings.lock();
        auto* x = L.get(a); if (!x) return 0;
        size_t b = 0, e = x->size();
        while (b < e && ascii_space((*x)[b])) ++b;
        while (e > b && ascii_space((*x)[e - 1])) --e;
        try { return str_new(L, x->substr(b, e - b)); }
        catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_starts_with(int64_t a, int64_t p) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(p);
        if (!x || !y || y->size() > x->size()) return 0;
        return std::memcmp(x->data(), y->data(), y->size()) == 0 ? 1 : 0;
    }
    static int64_t n_string_ends_with(int64_t a, int64_t p) {
        auto L = g_strings.lock();
        auto* x = L.get(a); auto* y = L.get(p);
        if (!x || !y || y->size() > x->size()) return 0;
        return std::memcmp(x->data() + (x->size() - y->size()), y->data(), y->size()) == 0 ? 1 : 0;
    }
    static int64_t n_string_to_upper(int64_t a) {
        auto L = g_strings.lock();
        auto* x = L.get(a); if (!x) return 0;
        try {
            std::string r(*x);
            for (char& c : r) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_to_lower(int64_t a) {
        auto L = g_strings.lock();
        auto* x = L.get(a); if (!x) return 0;
        try {
            std::string r(*x);
            for (char& c : r) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // count <= 0 or empty s -> ""; result larger than the string cap -> 0.
    static int64_t n_string_repeat(int64_t a, int64_t count) {
        auto L = g_strings.lock();
        auto* x = L.get(a); if (!x) return 0;
        try {
            if (count <= 0 || x->empty()) return str_new(L, std::string());
            if (uint64_t(count) > uint64_t(MAX_STRING_BYTES) / x->size()) return str_fail(store_detail::FailCap);
            std::string r; r.reserve(x->size() * size_t(count));
            for (int64_t i = 0; i < count; ++i) r += *x;
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // Pad to `width` BYTES with the low byte of `ch`; never truncates.
    static int64_t pad_impl(int64_t a, int64_t width, int64_t ch, bool left) {
        auto L = g_strings.lock();
        auto* x = L.get(a); if (!x) return 0;
        try {
            if (width <= 0 || uint64_t(width) <= uint64_t(x->size())) return str_new(L, std::string(*x));
            if (uint64_t(width) > uint64_t(MAX_STRING_BYTES)) return str_fail(store_detail::FailCap);
            const size_t fill = size_t(width) - x->size();
            const char c = char(uint8_t(uint64_t(ch) & 0xFFu));
            std::string r;
            r.reserve(size_t(width));
            if (left) { r.assign(fill, c); r += *x; }
            else      { r = *x; r.append(fill, c); }
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    static int64_t n_string_pad_left(int64_t a, int64_t w, int64_t ch)  { return pad_impl(a, w, ch, true); }
    static int64_t n_string_pad_right(int64_t a, int64_t w, int64_t ch) { return pad_impl(a, w, ch, false); }
    // Integer formatting: base 2/8/10/16 (anything else -> 0). Hex digits are
    // lowercase. Negative values print '-' + magnitude (computed unsigned, so
    // INT64_MIN is safe). Result is left-padded to `width`: with '0' (after
    // the sign) when zero_pad, else with spaces. Width <= 0 means no padding.
    static int64_t n_string_format_i64(int64_t v, int64_t base, int64_t width, int64_t zero_pad) {
        auto L = g_strings.lock();
        if (base != 2 && base != 8 && base != 10 && base != 16) return 0;
        if (width > int64_t(MAX_STRING_BYTES)) return str_fail(store_detail::FailCap);
        const bool neg = v < 0;
        uint64_t u = neg ? uint64_t(0) - uint64_t(v) : uint64_t(v);
        char tmp[72]; size_t n = 0;
        do { tmp[n++] = "0123456789abcdef"[u % uint64_t(base)]; u /= uint64_t(base); } while (u != 0);
        try {
            std::string digits;
            digits.reserve(n);
            while (n > 0) digits += tmp[--n];
            const size_t body = digits.size() + (neg ? 1 : 0);
            const size_t fill = (width > 0 && uint64_t(width) > body) ? size_t(width) - body : 0;
            std::string r;
            r.reserve(body + fill);
            if (zero_pad != 0) { if (neg) r += '-'; r.append(fill, '0'); }
            else               { r.append(fill, ' '); if (neg) r += '-'; }
            r += digits;
            return str_new(L, std::move(r));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }
    // Fixed-point formatting with decimals clamped to 0..12. NaN -> "nan",
    // +/-Inf -> "inf"/"-inf" (platform-independent). Constant "%.*f" format.
    static int64_t n_string_format_f64(double v, int64_t decimals) {
        auto L = g_strings.lock();
        const int prec = decimals < 0 ? 0 : (decimals > 12 ? 12 : int(decimals));
        try {
            if (v != v) return str_new(L, std::string("nan"));
            if (v > 1.7976931348623157e308)  return str_new(L, std::string("inf"));
            if (v < -1.7976931348623157e308) return str_new(L, std::string("-inf"));
            char buf[400];  // max 309 integer digits + '.' + 12 decimals + sign + NUL
            const int n = std::snprintf(buf, sizeof buf, "%.*f", prec, v);
            if (n < 0 || size_t(n) >= sizeof buf) return 0;
            return str_new(L, std::string(buf, size_t(n)));
        } catch (const std::bad_alloc&) { return str_fail(store_detail::FailAlloc); }
        catch (const std::length_error&) { return str_fail(store_detail::FailAlloc); }
    }

    // ---- printf-style format functions (2026-07-11) ----
    // fmt1(fmt, a) / fmt2(fmt, a, b) / fmt3(fmt, a, b, c) / fmt4(fmt, a, b, c, d)
    // Format specifiers: %d (decimal i64), %x (hex i64), %c (char from i64),
    // %f (reinterpret i64 bits as f64), %s (string handle — dereferenced),
    // %% (literal percent). Returns a string handle.
    static std::string fmt_one_arg(SLock& L, const std::string& fmt, int64_t args[], int n) {
        std::string out;
        int ai = 0;
        for (size_t i = 0; i < fmt.size(); ++i) {
            if (fmt[i] != '%') { out.push_back(fmt[i]); continue; }
            if (i + 1 >= fmt.size()) { out.push_back('%'); break; }
            char spec = fmt[++i];
            if (spec == '%') { out.push_back('%'); continue; }
            if (ai >= n) { out.push_back('%'); out.push_back(spec); continue; }
            int64_t a = args[ai++];
            char buf[64];
            switch (spec) {
            case 'd': std::snprintf(buf, sizeof buf, "%lld", (long long)a); out += buf; break;
            case 'x': std::snprintf(buf, sizeof buf, "%llx", (long long)a); out += buf; break;
            case 'X': std::snprintf(buf, sizeof buf, "%llX", (long long)a); out += buf; break;
            case 'c': out.push_back(char(uint8_t(a))); break;
            case 'f': { double d; std::memcpy(&d, &a, 8); float_text(buf, sizeof buf, d); out += buf; break; }
            case 's': { auto* s = L.get(a); if (s) out += *s; break; }
            default: out.push_back('%'); out.push_back(spec); --ai; break;  // unknown spec: emit as-is, don't consume arg
            }
        }
        return out;
    }
    static int64_t n_fmt1(int64_t fmt_h, int64_t a) {
        auto L = g_strings.lock();
        auto* f = L.get(fmt_h); if (!f) return 0;
        int64_t args[] = {a};
        try { return str_new(L, fmt_one_arg(L, *f, args, 1)); } catch (...) { return 0; }
    }
    static int64_t n_fmt2(int64_t fmt_h, int64_t a, int64_t b) {
        auto L = g_strings.lock();
        auto* f = L.get(fmt_h); if (!f) return 0;
        int64_t args[] = {a, b};
        try { return str_new(L, fmt_one_arg(L, *f, args, 2)); } catch (...) { return 0; }
    }
    static int64_t n_fmt3(int64_t fmt_h, int64_t a, int64_t b, int64_t c) {
        auto L = g_strings.lock();
        auto* f = L.get(fmt_h); if (!f) return 0;
        int64_t args[] = {a, b, c};
        try { return str_new(L, fmt_one_arg(L, *f, args, 3)); } catch (...) { return 0; }
    }
    static int64_t n_fmt4(int64_t fmt_h, int64_t a, int64_t b, int64_t c, int64_t d) {
        auto L = g_strings.lock();
        auto* f = L.get(fmt_h); if (!f) return 0;
        int64_t args[] = {a, b, c, d};
        try { return str_new(L, fmt_one_arg(L, *f, args, 4)); } catch (...) { return 0; }
    }
}

// NOT safe with concurrent contexts: the returned pointer is read after the
// store lock is released, so another thread growing or resetting the store can
// invalidate it. Kept for external hosts; in-tree callers use copy().
const std::string* slot(int64_t handle) {
    auto L = g_strings.lock();
    return L.get(handle);
}

std::optional<std::string> copy(int64_t handle) {
    return g_strings.copy_out(handle);
}

int64_t alloc(std::string s) {
    auto L = g_strings.lock();
    return str_new(L, std::move(s));
}

// Registered surface is byte-identical to the old I/H/add lambda form
// (ext_registration_test asserts string_new -> struct "string" 0 params;
//  string_from_slice -> struct "string" 1 param; string_length -> i64;
//  string_from_i64 / string_identity -> struct "string").
//
// U8S: BindingBuilder has no slice helper (it covers prim + opaque handle,
// the two forms these six extensions use everywhere else), so the one slice
// parameter (string_from_slice's u8[]) is built inline with make_slice - the
// exact same expression the old U8S lambda used. Not a BindingBuilder spec
// change; flagged in the refactor report as the one local helper retained.
void register_natives(std::unordered_map<std::string, NativeSig>& m) {
    auto U8S = [](){ return make_slice(std::make_shared<Type>(make_prim(Prim::U8))); };
    BindingBuilder b;
    b.add("string_new",        bind_handle("string"), {},                   (void*)&n_string_new);
    b.add("string_from_slice", bind_handle("string"), {U8S()},             (void*)&n_string_from_slice);
    b.add("string_length",     type_i64(), {bind_handle("string")},         (void*)&n_string_length);
    b.add("string_char_at",    type_i64(), {bind_handle("string"),type_i64()}, (void*)&n_string_char_at);
    b.add("string_from_i64",   bind_handle("string"), {type_i64()},        (void*)&n_string_from_i64);
    b.add("string_from_u64",   bind_handle("string"), {type_u64()},        (void*)&n_string_from_u64);
    b.add("string_from_f32",   bind_handle("string"), {type_f32()},        (void*)&n_string_from_f32);
    b.add("string_from_f64",   bind_handle("string"), {type_f64()},        (void*)&n_string_from_f64);
    b.add("string_from_bool",  bind_handle("string"), {type_bool()},       (void*)&n_string_from_bool);
    b.add("string_from_enum",  bind_handle("string"), {type_i64(), U8S()}, (void*)&n_string_from_enum);
    b.add("string_identity",   bind_handle("string"), {bind_handle("string")}, (void*)&n_string_identity);
    b.add("string_find",      type_i64(), {bind_handle("string"),bind_handle("string")}, (void*)&n_string_find);
    b.add("string_substr",    bind_handle("string"), {bind_handle("string"),type_i64(),type_i64()}, (void*)&n_string_substr);
    b.add("string_replace",   bind_handle("string"), {bind_handle("string"),bind_handle("string"),bind_handle("string")}, (void*)&n_string_replace);
    b.add("string_trim",      bind_handle("string"), {bind_handle("string")}, (void*)&n_string_trim);
    b.add("string_starts_with", type_bool(), {bind_handle("string"),bind_handle("string")}, (void*)&n_string_starts_with);
    b.add("string_ends_with",   type_bool(), {bind_handle("string"),bind_handle("string")}, (void*)&n_string_ends_with);
    b.add("string_to_upper",  bind_handle("string"), {bind_handle("string")}, (void*)&n_string_to_upper);
    b.add("string_to_lower",  bind_handle("string"), {bind_handle("string")}, (void*)&n_string_to_lower);
    b.add("string_repeat",    bind_handle("string"), {bind_handle("string"),type_i64()}, (void*)&n_string_repeat);
    b.add("string_pad_left",  bind_handle("string"), {bind_handle("string"),type_i64(),type_i64()}, (void*)&n_string_pad_left);
    b.add("string_pad_right", bind_handle("string"), {bind_handle("string"),type_i64(),type_i64()}, (void*)&n_string_pad_right);
    b.add("string_format_i64", bind_handle("string"), {type_i64(),type_i64(),type_i64(),type_bool()}, (void*)&n_string_format_i64);
    b.add("string_format_f64", bind_handle("string"), {type_f64(),type_i64()}, (void*)&n_string_format_f64);
    // printf-style format functions (2026-07-11)
    b.add("fmt1",  bind_handle("string"), {bind_handle("string"),type_i64()}, (void*)&n_fmt1);
    b.add("fmt2",  bind_handle("string"), {bind_handle("string"),type_i64(),type_i64()}, (void*)&n_fmt2);
    b.add("fmt3",  bind_handle("string"), {bind_handle("string"),type_i64(),type_i64(),type_i64()}, (void*)&n_fmt3);
    b.add("fmt4",  bind_handle("string"), {bind_handle("string"),type_i64(),type_i64(),type_i64(),type_i64()}, (void*)&n_fmt4);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
    for (const char* nm : {"string_length", "string_char_at", "string_find", "string_starts_with", "string_ends_with"}) {
        auto it = m.find(nm); if (it != m.end()) it->second.no_gc = true;
    }
    // NOTE: print_string stays in the host (it routes through the host
    // print sink). The host registers it itself, calling ext_string::slot()
    // to read the handle's content.
}

// Overload (type,op) entries preserved exactly. string: `+` concatenates,
// `==` compares content (not handle identity).
void register_overloads(OpOverloadTable& overloads) {
    BindingBuilder b;
    b.add_overload("string", int(BinExpr::Op::Add), bind_handle("string"), (void*)&n_string_concat);
    b.add_overload("string", int(BinExpr::Op::Eq),  type_bool(),           (void*)&n_string_eq);
    b.add_overload("string", int(BinExpr::Op::Lt),  type_bool(),           (void*)&n_string_lt);
    b.add_overload("string", int(BinExpr::Op::Le),  type_bool(),           (void*)&n_string_le);
    b.add_overload("string", int(BinExpr::Op::Gt),  type_bool(),           (void*)&n_string_gt);
    b.add_overload("string", int(BinExpr::Op::Ge),  type_bool(),           (void*)&n_string_ge);
    NativeTable t = b.build();
    for (auto& kv : t.overloads.entries) overloads.entries[kv.first] = std::move(kv.second);
}

void reset() {
    g_strings.reset();
    // c1: drop this thread's leaf trace callback so it does not outlive the store.
    drop_gc_leaf_cb();
}

} // namespace ember::ext_string
