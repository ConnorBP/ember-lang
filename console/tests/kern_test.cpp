// console/tests/kern_test.cpp: the row routines of console/kern/kern.hpp. Each routine's plain twin and its NEON version (where there is
// one) are compared with an independent reference written here, and so with each other, byte for byte, on random and nasty input:
// lengths 0 to 40 and some long ones, many alignments, both flips, all-clear and all-solid rows, full-range bytes. A buffer sits either
// flush against a no-access page (POSIX: a read or write past the row stops the program) or with guard bytes around it (checked after).
// Under QEMU in CI and on the handheld the NEON side is real; elsewhere both sides are the twin and the test still checks the twin.
#include "kern.hpp"
#include "../display/plane_words.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if !defined(_WIN32) && !defined(KERN_TEST_NO_PAGES)   // KERN_TEST_NO_PAGES: use the guard-byte fallback (what a non-POSIX build gets)
#include <sys/mman.h>
#include <unistd.h>
#define KERN_TEST_PAGES 1
#endif

static int g_checks = 0, g_fails = 0;
static void ok(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        ++g_fails;
        if (g_fails <= 40) std::printf("FAIL: %s\n", what.c_str());
    }
}

static uint32_t g_seed = 0x2545F491u;
static uint32_t rnd() { g_seed = g_seed * 1664525u + 1013904223u; return g_seed >> 8; }

// `bytes` usable bytes at an address that is `align` bytes past a 16 byte boundary. flush_end: the bytes end exactly at a no-access page
// (and the alignment is whatever the size gives); otherwise 32 guard bytes follow and `align` guard bytes precede (the page before is no-access).
struct Buf {
    uint8_t* data = nullptr;
    size_t n = 0;
    bool flush = false;
    uint8_t* raw = nullptr;
    size_t span = 0;
    std::vector<uint8_t> heap;
    size_t pre = 0;
    Buf(size_t bytes, int align, bool flush_end) : n(bytes), flush(flush_end) {
#ifdef KERN_TEST_PAGES
        const size_t pg = size_t(sysconf(_SC_PAGESIZE));
        const size_t body = ((bytes + 16 + 32 + pg - 1) / pg) * pg;
        span = body + 2 * pg;
        void* m = mmap(nullptr, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) { std::printf("mmap failed\n"); std::exit(2); }
        raw = static_cast<uint8_t*>(m);
        mprotect(raw, pg, PROT_NONE);
        mprotect(raw + pg + body, pg, PROT_NONE);
        if (flush) { data = raw + pg + body - bytes; }
        else { data = raw + pg + align; std::memset(raw + pg, 0xA5, size_t(align)); std::memset(data + bytes, 0xA5, 32); }
#else
        (void)flush;
        pre = 64 + size_t(align);
        heap.assign(pre + bytes + 64, 0xA5);
        data = heap.data() + pre;
#endif
    }
    ~Buf() {
#ifdef KERN_TEST_PAGES
        munmap(raw, span);
#endif
    }
    bool guards_ok() const {
#ifdef KERN_TEST_PAGES
        if (flush) return true;
        for (const uint8_t* p = data + n; p < data + n + 32; ++p) if (*p != 0xA5) return false;
        for (const uint8_t* p = data - (data - (raw + size_t(sysconf(_SC_PAGESIZE)))); p < data; ++p) if (*p != 0xA5) return false;
        return true;
#else
        for (size_t i = 0; i < pre; ++i) if (heap[i] != 0xA5) return false;
        for (size_t i = pre + n; i < heap.size(); ++i) if (heap[i] != 0xA5) return false;
        return true;
#endif
    }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
};

enum Fill { kRandom, kAllClear, kAllSolid, kMostlyClear, kFullRange, kFills };
static void fill_row(std::vector<uint8_t>& row, int kind) {
    for (auto& b : row) {
        switch (kind) {
            case kRandom: b = uint8_t(rnd() % 4 == 0 ? 255 : rnd() % 16); break;
            case kAllClear: b = 255; break;
            case kAllSolid: b = uint8_t(rnd() % 255); break;       // never 255: every pixel is drawn, the high nibble is ignored
            case kMostlyClear: b = uint8_t(rnd() % 9 == 0 ? rnd() % 16 : 255); break;
            default: b = uint8_t(rnd()); break;                      // the whole byte range
        }
    }
}

static const int kLens[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30,
                            31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 47, 48, 49, 63, 64, 65, 100, 127, 128, 129, 160, 255, 256};

// ---- sprite rows ----
using SprFn = int (*)(uint8_t*, uint8_t*, const uint8_t*, int, bool, const uint8_t*, uint8_t);

// The reference: one pixel at a time, the stored row `m` (memory order). Forwards pixel i is m[i]; reversed it is m[n-1-i] (src points at m[n-1]).
static int ref_spr(std::vector<uint8_t>& fb, std::vector<uint8_t>* lp, const std::vector<uint8_t>& m, bool rev, const uint8_t* pal, uint8_t level, int dbl) {
    const int n = int(m.size());
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t v = rev ? m[size_t(n - 1 - i)] : m[size_t(i)];
        if (v == 255) continue;
        ++count;
        for (int d = 0; d <= dbl; ++d) {
            fb[size_t(dbl ? 2 * i + d : i)] = pal[v & 15];
            if (lp) (*lp)[size_t(dbl ? 2 * i + d : i)] = level;
        }
    }
    return count;
}

static void check_spr(const char* name, SprFn fn, int dbl) {
    const int mul = dbl ? 2 : 1;
    int rounds = 0;
    for (int n : kLens) {
        // rows of up to 40 pixels: every alignment 0..15 with every combination of flip, light plane and flush edge; longer rows: random alignments
        const int rounds_n = n <= 40 ? 16 * 8 : 24;
        for (int round = 0; round < rounds_n; ++round) {
            const bool rev = (round & 1) != 0, lit = (round & 2) != 0, flush = (round & 4) != 0;
            const int align = n <= 40 ? (round >> 3) : int(rnd() % 16), kind = int(rnd() % kFills);
            std::vector<uint8_t> row(static_cast<size_t>(n));
            fill_row(row, kind);
            uint8_t pal[16];
            for (auto& b : pal) b = uint8_t(rnd());
            const uint8_t level = uint8_t(rnd());
            Buf src(size_t(n), align, flush), fb(size_t(n * mul), align, flush), lp(size_t(n * mul), (align * 7) & 15, flush);
            if (n > 0) std::memcpy(src.data, row.data(), size_t(n));
            std::vector<uint8_t> rfb(size_t(n * mul)), rlp(size_t(n * mul));
            for (size_t i = 0; i < rfb.size(); ++i) { rfb[i] = uint8_t(rnd()); rlp[i] = uint8_t(rnd()); }
            if (n > 0) { std::memcpy(fb.data, rfb.data(), rfb.size()); std::memcpy(lp.data, rlp.data(), rlp.size()); }
            const int want = ref_spr(rfb, lit ? &rlp : nullptr, row, rev, pal, level, dbl);
            const int got = fn(fb.data, lit ? lp.data : nullptr, n > 0 && rev ? src.data + n - 1 : src.data, n, rev, pal, level);
            const bool same = got == want && (n == 0 || (std::memcmp(fb.data, rfb.data(), rfb.size()) == 0 && std::memcmp(lp.data, rlp.data(), rlp.size()) == 0));
            ok(same && fb.guards_ok() && lp.guards_ok() && src.guards_ok(),
               std::string(name) + ": n=" + std::to_string(n) + " align=" + std::to_string(align) + " rev=" + std::to_string(rev) + " lit=" + std::to_string(lit) +
                   " fill=" + std::to_string(kind) + " count " + std::to_string(got) + " want " + std::to_string(want));
            ++rounds;
        }
    }
    ok(rounds > 5000, std::string(name) + ": rounds run");
}

// ---- palette rows ----
using PalFn = void (*)(const uint8_t*, uint32_t*, int, const uint32_t*);
using PlaneFn = void (*)(const uint8_t*, const uint8_t*, uint32_t*, int, int, const uint32_t (*)[16]);

static void check_pal(const char* name, PalFn fn) {
    for (int n : kLens) {
        for (int round = 0; round < (n <= 40 ? 32 : 12); ++round) {
            const int align = n <= 40 ? (round >> 1) : int(rnd() % 16);
            const bool flush = (round & 1) != 0;
            std::vector<uint8_t> row(static_cast<size_t>(n));
            fill_row(row, round % kFills);
            uint32_t colours[16];
            for (auto& c : colours) c = rnd() * 2654435761u ^ rnd();
            Buf src(size_t(n), align, flush), dst(size_t(n) * 4, 0, flush);
            if (n > 0) std::memcpy(src.data, row.data(), size_t(n));
            fn(src.data, reinterpret_cast<uint32_t*>(dst.data), n, colours);
            bool same = true;
            for (int i = 0; i < n; ++i) {
                uint32_t got;
                std::memcpy(&got, dst.data + 4 * i, 4);
                same = same && got == colours[row[size_t(i)] & 15];
            }
            ok(same && src.guards_ok() && dst.guards_ok(), std::string(name) + ": n=" + std::to_string(n) + " round=" + std::to_string(round));
        }
    }
}

static void check_plane(const char* name, PlaneFn fn) {
    static uint32_t rows[101][16];
    for (auto& r : rows) for (auto& c : r) c = rnd() * 2654435761u ^ rnd();
    for (int n : kLens) {
        for (int round = 0; round < (n <= 40 ? 64 : 16); ++round) {
            const int align = n <= 40 ? (round >> 2) : int(rnd() % 16);
            const bool flush = (round & 1) != 0;
            const int shown = int(rnd() % 101);
            std::vector<uint8_t> row(static_cast<size_t>(n)), pl(static_cast<size_t>(n));
            fill_row(row, round % kFills);
            // the light plane: runs of one level (the fast path), mixed bytes, levels over 100 (take `shown`), all 255
            const int mode = (round >> 1) % 4;
            uint8_t lvl = uint8_t(rnd() % 101);
            for (int i = 0; i < n; ++i) {
                if (mode == 0) { if (i % 24 == 0) lvl = uint8_t(rnd() % 101); pl[size_t(i)] = lvl; }
                else if (mode == 1) pl[size_t(i)] = uint8_t(rnd());
                else if (mode == 2) pl[size_t(i)] = uint8_t(i % 40 == 7 ? rnd() % 101 : 255);
                else pl[size_t(i)] = uint8_t(i % 33 < 16 ? 100 : (i % 33 == 20 ? 101 : 0));
            }
            Buf src(size_t(n), align, flush), plane(size_t(n), (align * 3) & 15, flush), dst(size_t(n) * 4, 0, flush);
            if (n > 0) { std::memcpy(src.data, row.data(), size_t(n)); std::memcpy(plane.data, pl.data(), size_t(n)); }
            fn(src.data, plane.data, reinterpret_cast<uint32_t*>(dst.data), n, shown, rows);
            bool same = true;
            for (int i = 0; i < n; ++i) {
                uint32_t got;
                std::memcpy(&got, dst.data + 4 * i, 4);
                const int l = pl[size_t(i)] > 100 ? shown : pl[size_t(i)];
                same = same && got == rows[l][row[size_t(i)] & 15];
            }
            ok(same && src.guards_ok() && plane.guards_ok() && dst.guards_ok(), std::string(name) + ": n=" + std::to_string(n) + " round=" + std::to_string(round));
        }
    }
}

// ---- the sun map: the step and the packing against the passes as they were first written (one loop for each stage, read and written through the arrays) --------------------
static void ref_sun_step(const int16_t* __restrict g, const int16_t* __restrict k, const int16_t* __restrict t, int dj, int16_t d1, int16_t d2, int M, int16_t* __restrict s, int16_t* __restrict b0, int16_t* __restrict b1) {
    auto one = [&](const int16_t* __restrict G1, const int16_t* __restrict K1, const int16_t* __restrict T1, int16_t up, int16_t low) {   // what stands in a column: the ground up to G - up, a band K - low .. T - up
        for (int j = 0; j < M; ++j) {
            const int16_t c = s[j], p = b0[j], q = b1[j], g2 = int16_t(G1[j] - up), n0 = int16_t(K1[j] - low), n1 = int16_t(T1[j] - up);
            const bool apart = (n0 > q) | (n1 < p), more = int16_t(n1 - n0) > int16_t(q - p);
            const int16_t lo = p < n0 ? p : n0, hi = q > n1 ? q : n1, wp = more ? n0 : p, wq = more ? n1 : q;
            s[j] = c > g2 ? c : g2; b0[j] = apart ? wp : lo; b1[j] = apart ? wq : hi;
        }
    };
    for (int j = 0; j < M; ++j) {
        const int16_t c = int16_t(s[j] - d2), q = int16_t(b1[j] - d2), p = int16_t(b0[j] - d2); const bool no = q <= 0;
        s[j] = c > 0 ? c : int16_t(0); b0[j] = no ? kern::kSunNone0 : p; b1[j] = no ? kern::kSunNone1 : q;
    }
    if (dj != 0) one(g + dj, k + dj, t + dj, d1, d2);
    one(g, k, t, 0, dj != 0 ? d1 : d2);
    for (int j = 0; j < M; ++j) {   // a band that has come down to the ground's shadow is part of it
        const int16_t c = s[j], p = b0[j], q = b1[j]; const bool in = p <= c, up = in & (q > c);
        s[j] = up ? q : c; b0[j] = in ? kern::kSunNone0 : p; b1[j] = in ? kern::kSunNone1 : q;
    }
}

using SunStepFn = void (*)(const int16_t*, const int16_t*, const int16_t*, int, int16_t, int16_t, int, int16_t*, int16_t*, int16_t*);
using SunPackFn = void (*)(const int16_t*, const int16_t*, const int16_t*, int, uint32_t*);

static int16_t sun_val(int mode, int pos) {   // mode: 0 heights, 1 band values with the "none" ones, 2 the full range
    if (mode == 2) return int16_t(rnd());
    if (mode == 1) { const uint32_t r = rnd() % 8; return r == 0 ? kern::kSunNone0 : r == 1 ? kern::kSunNone1 : int16_t(int(rnd() % 14000) - 1500); }
    return int16_t(((pos & 7) == 3 ? 0 : int(rnd() % 12000)));
}

static void check_sun_step(const char* name, SunStepFn fn) {
    for (int M : kLens) {
        for (int round = 0; round < (M <= 40 ? 36 : 12); ++round) {
            const bool flush = (round & 1) != 0;
            const int dj = round % 3 - 1, mode = (round / 3) % 3;
            const int16_t d2 = int16_t(mode == 2 ? int(rnd()) : int(rnd() % 4000)), d1 = int16_t(mode == 2 ? int(rnd()) : int(rnd() % (unsigned(d2) + 1u)));
            const size_t nb = size_t(M) * 2, ng = size_t(M + 2) * 2;
            Buf g(ng, ((round >> 1) & 3) * 2, flush), k(ng, 0, flush), t(ng, 2, flush), s(nb, 0, flush), b0(nb, 4, flush), b1(nb, 6, flush);
            const size_t um = size_t(M), um2 = um + 2; std::vector<int16_t> rg(um2), rk(um2), rt(um2), rs(um), rb0(um), rb1(um);
            for (int j = 0; j < M + 2; ++j) { rg[size_t(j)] = sun_val(mode == 2 ? 2 : 0, j); rk[size_t(j)] = sun_val(mode == 2 ? 2 : 1, j); rt[size_t(j)] = sun_val(mode == 2 ? 2 : 1, j); }
            for (int j = 0; j < M; ++j) { rs[size_t(j)] = sun_val(mode == 2 ? 2 : 0, j); rb0[size_t(j)] = sun_val(mode == 2 ? 2 : 1, j); rb1[size_t(j)] = sun_val(mode == 2 ? 2 : 1, j); }
            std::memcpy(g.data, rg.data(), ng); std::memcpy(k.data, rk.data(), ng); std::memcpy(t.data, rt.data(), ng);
            if (M > 0) { std::memcpy(s.data, rs.data(), nb); std::memcpy(b0.data, rb0.data(), nb); std::memcpy(b1.data, rb1.data(), nb); }
            fn(reinterpret_cast<const int16_t*>(g.data) + 1, reinterpret_cast<const int16_t*>(k.data) + 1, reinterpret_cast<const int16_t*>(t.data) + 1, dj, d1, d2, M,
               reinterpret_cast<int16_t*>(s.data), reinterpret_cast<int16_t*>(b0.data), reinterpret_cast<int16_t*>(b1.data));
            if (M > 0) ref_sun_step(rg.data() + 1, rk.data() + 1, rt.data() + 1, dj, d1, d2, M, rs.data(), rb0.data(), rb1.data());
            const bool same = M == 0 || (std::memcmp(s.data, rs.data(), nb) == 0 && std::memcmp(b0.data, rb0.data(), nb) == 0 && std::memcmp(b1.data, rb1.data(), nb) == 0);
            ok(same && g.guards_ok() && k.guards_ok() && t.guards_ok() && s.guards_ok() && b0.guards_ok() && b1.guards_ok(),
               std::string(name) + ": M=" + std::to_string(M) + " round=" + std::to_string(round));
        }
    }
}

static void check_sun_pack(const char* name, SunPackFn fn) {
    for (int n : kLens) {
        for (int round = 0; round < (n <= 40 ? 24 : 8); ++round) {
            const bool flush = (round & 1) != 0;
            const size_t nb = size_t(n) * 2;
            Buf s(nb, ((round >> 1) & 3) * 2, flush), b0(nb, 0, flush), b1(nb, 2, flush), out(size_t(n) * 4, 0, flush);
            const size_t un = size_t(n); std::vector<int16_t> rs(un), rb0(un), rb1(un);
            for (int j = 0; j < n; ++j) { rs[size_t(j)] = int16_t(rnd() & 0x7fff); rb0[size_t(j)] = sun_val(round % 3, j); rb1[size_t(j)] = sun_val((round + 1) % 3, j); }
            if (n > 0) { std::memcpy(s.data, rs.data(), nb); std::memcpy(b0.data, rb0.data(), nb); std::memcpy(b1.data, rb1.data(), nb); }
            fn(reinterpret_cast<const int16_t*>(s.data), reinterpret_cast<const int16_t*>(b0.data), reinterpret_cast<const int16_t*>(b1.data), n, reinterpret_cast<uint32_t*>(out.data));
            bool same = true;
            for (int j = 0; j < n; ++j) {
                const int a = rs[size_t(j)] >> 2, p = rb0[size_t(j)] >> 4, q = rb1[size_t(j)] >> 4;
                const uint32_t want = (uint32_t(a > 4095 ? 4095 : a) << 20) | (uint32_t(p < 0 ? 0 : p > 1023 ? 1023 : p) << 10) | uint32_t(q < 0 ? 0 : q > 1023 ? 1023 : q);
                uint32_t got; std::memcpy(&got, out.data + 4 * j, 4);
                same = same && got == want;
            }
            ok(same && s.guards_ok() && b0.guards_ok() && b1.guards_ok() && out.guards_ok(), std::string(name) + ": n=" + std::to_string(n) + " round=" + std::to_string(round));
        }
    }
}

using PlaneWordsFn = bool (*)(const uint8_t*, const uint8_t*, const uint8_t*, const uint16_t*, int, uint32_t*);
static void check_plane_words(const char* name, PlaneWordsFn fn) {
    for (int n : kLens) {
        for (int round = 0; round < (n <= 40 ? 24 : 12); ++round) {
            const bool flush = (round & 1) != 0, with_lp = (round % 3) != 1, with_away = (round & 2) != 0;
            const size_t un = size_t(n);
            Buf fb(un, (round >> 1) & 3, flush), lp(un, 1, flush), hu(un, 3, flush), dz(un * 2, 2, flush), out(un * 4, 0, flush);
            std::vector<uint32_t> want(un);
            for (size_t j = 0; j < un; ++j) {
                fb.data[j] = uint8_t(rnd() % 3 == 0 ? 16 + rnd() % 8 : rnd() % 16);
                lp.data[j] = uint8_t(rnd() % 4 == 0 ? 255 : rnd() % 101);
                hu.data[j] = uint8_t(rnd() % 3 == 0 ? 16 + rnd() % 8 : rnd() % 5 == 0 ? rnd() % 16 : 0);
                const uint16_t d = uint16_t(rnd() % 7 == 0 ? 65535 : rnd()); std::memcpy(dz.data + 2 * j, &d, 2);
                const bool call = fb.data[j] >= 16, waits = !call && with_away && hu.data[j] >= 16;
                want[j] = call ? uint32_t(fb.data[j]) + 128u
                               : uint32_t(fb.data[j]) + (waits ? 16u * (uint32_t(hu.data[j]) - 15u) + 65536u * d : 0u) + (with_lp ? 256u * lp.data[j] : 0u);
            }
            const auto* z = reinterpret_cast<const uint16_t*>(dz.data);
            auto run = [&] { return fn(fb.data, with_lp ? lp.data : nullptr, with_away ? hu.data : nullptr, with_away ? z : nullptr, n, reinterpret_cast<uint32_t*>(out.data)); };
            if (n > 0) { std::memcpy(out.data, want.data(), un * 4); }
            const bool still = run();                                             // the same words: nothing changed
            bool one = true;
            if (n > 0) { out.data[size_t(rnd()) % (un * 4)] ^= uint8_t(1u << (rnd() % 8)); one = run(); }   // one bit of one word was another
            ok(!still && one && (n == 0 || std::memcmp(out.data, want.data(), un * 4) == 0) && fb.guards_ok() && lp.guards_ok() && hu.guards_ok() && dz.guards_ok() && out.guards_ok(),
               std::string(name) + ": n=" + std::to_string(n) + " round=" + std::to_string(round));
        }
    }
}

using SunGatherFn = void (*)(const uint8_t*, const uint8_t*, const uint8_t*, int, int, bool, int16_t*, int16_t*, int16_t*);
static void check_sun_gather(const char* name, SunGatherFn fn) {
    for (int M : kLens) {
        if (M > 256) continue;
        for (int round = 0; round < (M <= 40 ? 24 : 10); ++round) {
            const bool flush = (round & 1) != 0, bands = (round % 5) != 4;
            const int first = round < 8 ? (M * 7 + round * 31) & 255 : int(rnd() & 255);
            const size_t nb = size_t(M) * 2, un = size_t(M);
            Buf row(768, (round >> 1) & 15, flush), g(nb, 0, flush), k(nb, 2, flush), t(nb, 4, flush);
            for (int i = 0; i < 768; ++i) { const uint32_t r = rnd() % 9; row.data[i] = uint8_t(i >= 512 && r < 3 ? 0 : (r == 3 ? 255 : (r == 4 ? 128 : rnd()))); }
            fn(row.data, row.data + 256, row.data + 512, first, M, bands, reinterpret_cast<int16_t*>(g.data), reinterpret_cast<int16_t*>(k.data), reinterpret_cast<int16_t*>(t.data));
            bool same = true;
            for (size_t j = 0; j < un; ++j) {
                const size_t c = (j + size_t(first)) & 255; const uint8_t q[3] = {row.data[c], row.data[256 + c], row.data[512 + c]};
                const bool no = q[2] == 0 || !bands;
                int16_t gg, kk, tt;
                std::memcpy(&gg, g.data + 2 * j, 2); std::memcpy(&kk, k.data + 2 * j, 2); std::memcpy(&tt, t.data + 2 * j, 2);
                same = same && gg == int16_t(q[0] << 8) && kk == (no ? kern::kSunNone0 : int16_t(q[1] << 8)) && tt == (no ? kern::kSunNone1 : int16_t(q[2] << 8));
            }
            ok(same && row.guards_ok() && g.guards_ok() && k.guards_ok() && t.guards_ok(), std::string(name) + ": M=" + std::to_string(M) + " round=" + std::to_string(round));
        }
    }
}

int main() {
    check_spr("spr_row_plain", kern::spr_row_plain, 0);
    check_spr("spr_row2_plain", kern::spr_row2_plain, 1);
    check_spr("spr_row", kern::spr_row, 0);
    check_spr("spr_row2", kern::spr_row2, 1);
    check_pal("pal_rgba_plain", kern::pal_rgba_plain);
    check_pal("pal_rgba", kern::pal_rgba);
    check_plane("pal_rgba_plane_plain", kern::pal_rgba_plane_plain);
    check_plane("pal_rgba_plane", kern::pal_rgba_plane);
    check_sun_step("sun_step_plain", kern::sun_step_plain);
    check_sun_step("sun_step", kern::sun_step);
    check_sun_pack("sun_pack_plain", kern::sun_pack_plain);
    check_sun_pack("sun_pack", kern::sun_pack);
    check_sun_gather("sun_gather_plain", kern::sun_gather_plain);
    check_sun_gather("sun_gather", kern::sun_gather);
    check_plane_words("plane_words_plain", ember::display::plane_words_plain);
    check_plane_words("plane_words", ember::display::plane_words);
#ifdef KERN_NEON
    check_spr("spr_row_neon", kern::spr_row_neon, 0);
    check_spr("spr_row2_neon", kern::spr_row2_neon, 1);
    check_pal("pal_rgba_neon", kern::pal_rgba_neon);
    check_plane("pal_rgba_plane_neon", kern::pal_rgba_plane_neon);
    check_sun_step("sun_step_neon", kern::sun_step_neon);
    check_sun_pack("sun_pack_neon", kern::sun_pack_neon);
    check_sun_gather("sun_gather_neon", kern::sun_gather_neon);
    check_plane_words("plane_words_neon", ember::display::plane_words_neon);
#endif
    std::printf("kern_test: %s (%d checks, %s)\n", g_fails ? "FAIL" : "PASS", g_checks,
#ifdef KERN_NEON
                "NEON and plain twin"
#else
                "plain twin only: no NEON on this target"
#endif
    );
    return g_fails ? 1 : 0;
}
