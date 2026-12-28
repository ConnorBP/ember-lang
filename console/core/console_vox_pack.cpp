// console_vox_pack.cpp - the changes to the block world, kept in chunks and packed for saving (plan_BLOCK_GAME_FULL 2.2, 4.2).
// After base() every cell the cart writes is noted (one bit a cell, a dirty flag a chunk of 16 x 16 columns). tidy() packs one
// dirty chunk: its changed cells in layer order (y, x, z) as runs of the same block, each run a gap, a block and a length, all
// numbers in 7-bit groups. pack() writes the header and every chunk's bytes; unpack() checks every number before it changes
// one cell. Light is not stored: it is made again after a load.
#include "console_vox_flow.hpp"
#include "console_vox_internal.hpp"

#include <algorithm>
#include <vector>

namespace ember::console::vox {

namespace {

struct Pack {
    bool rec = false;
    int nchx = 0, nchz = 0, cursor = 0;
    std::vector<uint8_t> chg;                 // one bit a cell
    std::vector<uint8_t> dirty;               // a chunk has changes not yet packed
    std::vector<uint8_t> has;                 // a chunk has packed bytes
    std::vector<std::vector<uint8_t>> store;  // the packed runs of each chunk
    int64_t ndirty = 0;
};
Pack P;

void put_var(std::vector<uint8_t>& o, uint64_t v) {
    while (v >= 128) { o.push_back(uint8_t(v | 128)); v >>= 7; }
    o.push_back(uint8_t(v));
}
// Reads a number; false when it runs off the end or is too long.
bool get_var(const uint8_t* p, int64_t end, int64_t* at, uint64_t* out) {
    uint64_t v = 0;
    for (int sh = 0; sh < 56; sh += 7) {
        if (*at >= end) return false;
        const uint8_t b = p[(*at)++];
        v |= uint64_t(b & 127) << sh;
        if (!(b & 128)) { *out = v; return true; }
    }
    return false;
}

inline int chunk_of(int x, int z) { return (z >> 4) * P.nchx + (x >> 4); }

struct Dim { int x0, x1, z0, z1; };   // the columns of a chunk, end exclusive
Dim dim_of(int ci) {
    const State& S = mut();
    const int cx = ci % P.nchx, cz = ci / P.nchx;
    Dim d{cx * 16, cx * 16 + 16, cz * 16, cz * 16 + 16};
    if (d.x1 > S.sx) d.x1 = S.sx;
    if (d.z1 > S.sz) d.z1 = S.sz;
    return d;
}

void pack_chunk(int ci) {
    State& S = mut();
    const Dim d = dim_of(ci);
    std::vector<uint8_t>& o = P.store[size_t(ci)];
    o.clear();
    int64_t i = 0, last_end = 0, run_start = -1, run_len = 0;
    int run_blk = -1;
    auto flush = [&]() {
        if (run_len == 0) return;
        put_var(o, uint64_t(run_start - last_end));
        put_var(o, uint64_t(run_blk));
        put_var(o, uint64_t(run_len));
        last_end = run_start + run_len;
        run_len = 0;
    };
    for (int y = 0; y < S.sy; ++y)
        for (int x = d.x0; x < d.x1; ++x)
            for (int z = d.z0; z < d.z1; ++z, ++i) {
                const int64_t ci_ = (int64_t(x) * S.sz + z) * S.sy + y;
                if (!(P.chg[size_t(ci_ >> 3)] & (1 << (ci_ & 7)))) continue;
                const int v = S.cells[ci_];
                const int blk = is_air(v) ? 0 : v;
                if (run_len > 0 && blk == run_blk && run_start + run_len == i) { ++run_len; continue; }
                flush();
                run_start = i;
                run_len = 1;
                run_blk = blk;
            }
    flush();
    P.has[size_t(ci)] = o.empty() ? 0 : 1;
    if (P.dirty[size_t(ci)]) { P.dirty[size_t(ci)] = 0; --P.ndirty; }
}

}  // namespace

void pack_reset() { P = Pack(); }

void base() {
    State& S = mut();
    P = Pack();
    if (!S.cells || S.endless) return;   // an endless world keeps its changes by piece (console_vox_window.cpp), not in this one save
    P.rec = true;
    P.nchx = (S.sx + 15) >> 4;
    P.nchz = (S.sz + 15) >> 4;
    const size_t nch = size_t(P.nchx) * size_t(P.nchz);
    P.chg.assign(size_t((int64_t(S.sx) * S.sy * S.sz + 7) >> 3), 0);
    P.dirty.assign(nch, 0);
    P.has.assign(nch, 0);
    P.store.assign(nch, std::vector<uint8_t>());
}

void note_change(int x, int y, int z) {
    if (mut().endless) { win_note(x, y, z); return; }
    if (!P.rec) return;
    const State& S = mut();
    const int64_t i = (int64_t(x) * S.sz + z) * S.sy + y;
    P.chg[size_t(i >> 3)] |= uint8_t(1 << (i & 7));
    const int ci = chunk_of(x, z);
    if (!P.dirty[size_t(ci)]) { P.dirty[size_t(ci)] = 1; ++P.ndirty; }
}

int64_t tidy(int64_t* units) {
    *units = 1;
    if (!P.rec || P.ndirty == 0) return 0;
    const int nch = P.nchx * P.nchz;
    for (int k = 0; k < nch; ++k) {
        const int ci = (P.cursor + k) % nch;
        if (!P.dirty[size_t(ci)]) continue;
        pack_chunk(ci);
        P.cursor = (ci + 1) % nch;
        *units += 5000;
        break;
    }
    return P.ndirty;
}

int64_t pack(uint8_t* dst, int64_t cap, int64_t at, int64_t* units) {
    *units = 1;
    const State& S = mut();
    if (!S.cells || !P.rec || at < 0 || at > (int64_t(1) << 32)) return -1;   // no buffer is that large; keeps at + total from wrapping
    // chunks not yet packed: a few here, then the cart calls tidy() again
    int done = 0;
    const int nch = P.nchx * P.nchz;
    for (int ci = 0; ci < nch && P.ndirty > 0; ++ci)
        if (P.dirty[size_t(ci)]) {
            if (done >= 24) return kPackBusy;
            pack_chunk(ci);
            *units += 5000;
            ++done;
        }
    std::vector<uint8_t> head;
    uint64_t nrec = 0;
    int64_t total = 0;
    for (int ci = 0; ci < nch; ++ci)
        if (P.has[size_t(ci)]) {
            ++nrec;
            std::vector<uint8_t> t;
            put_var(t, uint64_t(ci));
            put_var(t, uint64_t(P.store[size_t(ci)].size()));
            total += int64_t(t.size() + P.store[size_t(ci)].size());
        }
    put_var(head, uint64_t(S.sx));
    put_var(head, uint64_t(S.sy));
    put_var(head, uint64_t(S.sz));
    put_var(head, nrec);
    total += int64_t(head.size());
    *units += total >> 3;
    if (!dst || at > cap || total > cap - at) return -(at + total);
    uint8_t* o = dst + at;
    for (const uint8_t b : head) *o++ = b;
    for (int ci = 0; ci < nch; ++ci)
        if (P.has[size_t(ci)]) {
            std::vector<uint8_t> t;
            put_var(t, uint64_t(ci));
            put_var(t, uint64_t(P.store[size_t(ci)].size()));
            for (const uint8_t b : t) *o++ = b;
            for (const uint8_t b : P.store[size_t(ci)]) *o++ = b;
        }
    return at + total;
}

int64_t unpack(const uint8_t* src, int64_t len, int64_t at, int64_t* units) {
    *units = 1;
    State& S = mut();
    if (!S.cells || S.endless || !src || at < 0 || at > len) return -1;
    const int nchx = (S.sx + 15) >> 4, nchz = (S.sz + 15) >> 4;
    int64_t pos = at;
    uint64_t v = 0;
    // pass 1: check every number
    if (!get_var(src, len, &pos, &v) || int64_t(v) != S.sx) return -1;
    if (!get_var(src, len, &pos, &v) || int64_t(v) != S.sy) return -1;
    if (!get_var(src, len, &pos, &v) || int64_t(v) != S.sz) return -1;
    uint64_t nrec = 0;
    if (!get_var(src, len, &pos, &nrec) || nrec > uint64_t(nchx) * uint64_t(nchz)) return -1;
    const int64_t body = pos;
    int64_t changed = 0, prev = -1;
    for (uint64_t r = 0; r < nrec; ++r) {
        uint64_t ci = 0, plen = 0;
        if (!get_var(src, len, &pos, &ci) || ci >= uint64_t(nchx) * uint64_t(nchz) || int64_t(ci) <= prev) return -1;
        prev = int64_t(ci);
        if (!get_var(src, len, &pos, &plen) || plen > uint64_t(len - pos)) return -1;
        const int cxw = std::min(16, S.sx - int(ci % uint64_t(nchx)) * 16), czw = std::min(16, S.sz - int(ci / uint64_t(nchx)) * 16);
        const int64_t ncell = int64_t(cxw) * czw * S.sy;
        const int64_t pend = pos + int64_t(plen);
        int64_t cur = 0;
        while (pos < pend) {
            uint64_t gap = 0, blk = 0, run = 0;
            if (!get_var(src, pend, &pos, &gap) || !get_var(src, pend, &pos, &blk) || !get_var(src, pend, &pos, &run)) return -1;
            if (blk >= uint64_t(kBlocks) || run == 0 || gap > uint64_t(ncell) || run > uint64_t(ncell)) return -1;
            cur += int64_t(gap);
            if (cur + int64_t(run) > ncell) return -1;
            cur += int64_t(run);
            changed += int64_t(run);
        }
    }
    const int64_t end = pos;
    // pass 2: apply
    pos = body;
    *units += (end - at) >> 3;
    const bool small = changed <= 64;
    for (uint64_t r = 0; r < nrec; ++r) {
        uint64_t ci = 0, plen = 0;
        get_var(src, len, &pos, &ci);
        get_var(src, len, &pos, &plen);
        const int64_t pend = pos + int64_t(plen);
        const int cx0 = int(ci % uint64_t(nchx)) * 16, cz0 = int(ci / uint64_t(nchx)) * 16;
        const int cxw = std::min(16, S.sx - cx0), czw = std::min(16, S.sz - cz0);
        int64_t cur = 0;
        while (pos < pend) {
            uint64_t gap = 0, blk = 0, run = 0;
            get_var(src, pend, &pos, &gap);
            get_var(src, pend, &pos, &blk);
            get_var(src, pend, &pos, &run);
            cur += int64_t(gap);
            for (uint64_t k = 0; k < run; ++k, ++cur) {
                const int y = int(cur / (int64_t(cxw) * czw));
                const int rem = int(cur % (int64_t(cxw) * czw));
                const int x = cx0 + rem / czw, z = cz0 + rem % czw;
                if (small) {
                    int64_t u = 0;
                    write_cell(x, y, z, int64_t(blk), &u);
                    *units += u;
                } else {
                    S.cells[(int64_t(x) * S.sz + z) * S.sy + y] = blk == 0 ? uint8_t(0x80) : uint8_t(blk);
                    touch_idx((int64_t(x) * S.sz + z) * S.sy + y);
                    note_change(x, y, z);
                }
            }
        }
    }
    if (!small) {
        *units += 2 * changed;
        rebuild_columns(units);
        light_restart();
        flow_unpacked();
    }
    return end;
}

}  // namespace ember::console::vox
