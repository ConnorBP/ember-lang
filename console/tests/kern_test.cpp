// console/tests/kern_test.cpp: the row routines of console/kern/kern.hpp. Each routine's plain twin and its NEON version (where there is
// one) are compared with an independent reference written here, and so with each other, byte for byte, on random and nasty input:
// lengths 0 to 40 and some long ones, many alignments, both flips, all-clear and all-solid rows, full-range bytes. A buffer sits either
// flush against a no-access page (POSIX: a read or write past the row stops the program) or with guard bytes around it (checked after).
// Under QEMU in CI and on the handheld the NEON side is real; elsewhere both sides are the twin and the test still checks the twin.
#include "kern.hpp"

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

int main() {
    check_spr("spr_row_plain", kern::spr_row_plain, 0);
    check_spr("spr_row2_plain", kern::spr_row2_plain, 1);
    check_spr("spr_row", kern::spr_row, 0);
    check_spr("spr_row2", kern::spr_row2, 1);
    check_pal("pal_rgba_plain", kern::pal_rgba_plain);
    check_pal("pal_rgba", kern::pal_rgba);
    check_plane("pal_rgba_plane_plain", kern::pal_rgba_plane_plain);
    check_plane("pal_rgba_plane", kern::pal_rgba_plane);
#ifdef KERN_NEON
    check_spr("spr_row_neon", kern::spr_row_neon, 0);
    check_spr("spr_row2_neon", kern::spr_row2_neon, 1);
    check_pal("pal_rgba_neon", kern::pal_rgba_neon);
    check_plane("pal_rgba_plane_neon", kern::pal_rgba_plane_neon);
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
