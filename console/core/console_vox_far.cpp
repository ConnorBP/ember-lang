// console_vox_far.cpp - the far map of an endless block world: what lies beyond the window (docs/guide/40-console/00-ember-pocket.md "Endless worlds", "The far horizon").
//
// 256 x 256 cells of 4 x 4 blocks round the camera, wrapping like the window (the cell (cx, cz) lives at (cx & 255, cz & 255)), two bytes a cell: how high (1 + the y of its
// top block, 0 for none) and what block. The author's `@far fn(x, z) -> i64` (far(h, block)) is asked for the middle of a cell; where a piece of the window is whole the cell
// takes what the real land is instead (the highest block of its 16 columns, plants left out), so the horizon agrees with the near blocks at the seam and shows what the player
// built and what the land rule put higher than its height. A cell that was made stays when its piece leaves; it is lost only when the camera has gone 128 cells away and the
// slot is wanted by a cell on the other side.
//
// Filling: nearest first in rings of cells, coarse first (one call of the rule for each aligned 4 x 4 cells, all 16 cells take it), then exact; the work of a tick is a budget of
// its own and resumable. `ok` says how far all cells are valid: a ring is ok when every cell in it holds its world cell (a tag per slot) at the wanted quality; when the camera
// moves m cells the radius falls by m and nothing is looked at again that is still known. The shader walks only inside the square of the ok cells.
//
// The walk (far_walk) is written to match the GLSL of shader_glsl.cpp (far_glsl) operation for operation; this file is built with -ffp-contract=off.
#include "console_vox_far.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"

namespace ember::console::vox {

namespace {
constexpr int N = kFarW;            // 256
constexpr int kMaxRing = 127;       // cells at most this far (Chebyshev) from the camera cell are kept
struct Far {
    uint8_t data[size_t(kFarW) * kFarRows * 2];   // texel (col = z slot, row = x slot): r height, g block; rows 256..287 the largest height of each 8 x 8 cells
    uint16_t tag[N * N];                          // which world cell the slot holds: (cx >> 8) & 255 | ((cz >> 8) & 255) << 8
    uint8_t st[N * N];                            // 0 nothing, 1 coarse, 2 exact (made by the rule or by the real land)
    uint32_t row_stamp[kFarRows];
    uint32_t stamp = 1;
    uint32_t piece_seen[256];
    bool active = false, have_cam = false;
    int64_t ccx = 0, ccz = 0;
    int ok_c = -1, ok_e = -1;                     // all cells within this many cells of the camera cell are coarse (or better), exact
    int cur_r[2] = {0, 0}, cur_i[2] = {0, 0};     // the cursor of each pass: the ring and the place in it
    int rr = 0;
    FarProf prof;
};
Far* g_far = nullptr;
int g_far_knob = 0;
int64_t g_rule_x = 0, g_rule_z = 0;
bool g_rule_on = false;   // the author's @far function runs: its block (what __far_x and __far_z answer)
bool call_rule(FarRule rule, void* ctx, int64_t x, int64_t z, int64_t* u, int64_t* out) {
    g_rule_x = x; g_rule_z = z; g_rule_on = true;
    const bool ok = rule(ctx, x, z, u, out);
    g_rule_on = false;
    return ok;
}

inline uint16_t tag_of(int64_t cx, int64_t cz) { return uint16_t((cx >> 8) & 255) | uint16_t(((cz >> 8) & 255) << 8); }
inline int slot_of(int64_t cx, int64_t cz) { return int(cx & 255) * N + int(cz & 255); }
inline int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Far& F() {
    if (!g_far) { g_far = new Far(); std::memset(g_far->data, 0, sizeof g_far->data); std::memset(g_far->tag, 0, sizeof g_far->tag); std::memset(g_far->st, 0, sizeof g_far->st); std::memset(g_far->row_stamp, 0, sizeof g_far->row_stamp); std::memset(g_far->piece_seen, 0, sizeof g_far->piece_seen); g_far->prof = FarProf(); }
    return *g_far;
}

void touch_row(Far& f, int row) { f.row_stamp[row] = f.stamp; }

// the largest height of the 8 x 8 cells of the group of slot (sx, sz)
void group_update(Far& f, int sx, int sz) {
    const int gx = sx >> 3, gz = sz >> 3;
    int m = 0;
    for (int i = 0; i < 8; ++i)
        for (int k = 0; k < 8; ++k) m = std::max<int>(m, f.data[(size_t(gx * 8 + i) * kFarW + gz * 8 + k) * 2]);
    uint8_t* g = &f.data[(size_t(kFarW + gx) * kFarW + gz) * 2];
    if (g[0] != m) { g[0] = uint8_t(m); touch_row(f, kFarW + gx); }
}

// sets a cell; returns true when the texel changed
bool put_cell(Far& f, int64_t cx, int64_t cz, int h, int id, int st) {
    const int sx = int(cx & 255), sz = int(cz & 255), s = sx * N + sz;
    uint8_t* t = &f.data[size_t(s) * 2];
    const uint8_t nh = uint8_t(std::min(std::max(h, 0), 64)), nb = uint8_t(h > 0 ? id & 127 : 0);
    const bool changed = t[0] != nh || t[1] != nb;
    f.tag[s] = tag_of(cx, cz);
    f.st[s] = uint8_t(st);
    if (changed) {
        const uint8_t old = t[0];
        t[0] = nh; t[1] = nb;
        ++f.stamp;   // (first: a row is marked with a stamp above the one a host saw before the change, so `row_stamp > seen` finds it)
        touch_row(f, sx);
        if (old != nh) group_update(f, sx, sz);
    }
    return changed;
}

inline bool cell_valid(const Far& f, int64_t cx, int64_t cz, int need) {
    const int s = slot_of(cx, cz);
    return f.st[s] >= need && f.tag[s] == tag_of(cx, cz);
}

// the world cell of ring r, place i (0 .. 8r - 1; the ring 0 has one): offsets from the camera cell
inline void ring_at(int r, int i, int* dx, int* dz) {
    if (r == 0) { *dx = 0; *dz = 0; return; }
    const int side = 2 * r;
    const int k = i / side, j = i % side;
    switch (k) {
    case 0: *dx = -r + j; *dz = -r; break;      // north edge, west to east
    case 1: *dx = r; *dz = -r + j; break;       // east edge
    case 2: *dx = r - j; *dz = r; break;        // south edge
    default: *dx = -r; *dz = r - j; break;      // west edge
    }
}

// the real land: the cell (cx, cz) from the window's cells when its piece is whole there. Returns false when it is not.
bool real_cell(int64_t cx, int64_t cz, int* h, int* id) {
    const State& S = state();
    int px, pz;
    // the cell's first block is (cx * 4, cz * 4): its four columns are in the same piece (a piece is 16 blocks, a cell 4, both aligned)
    if (!win_locate(cx * 4, cz * 4, &px, &pz)) return false;
    if (!win_slot_whole(win_slot(px, pz))) return false;
    int bh = 0, bid = 0;
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            const uint8_t* c = S.cells + (int64_t(px + i) * 256 + (pz + k)) * 64;
            for (int y = S.sy - 1; y >= bh; --y) {
                const int v = c[y];
                if (v == 0 || (v & 0x80)) continue;
                if (S.blk[v].thin) continue;   // a plant, a post or an open door is not the horizon
                if (y + 1 > bh) { bh = y + 1; bid = v; }
                break;
            }
        }
    *h = bh;
    *id = bid;
    return true;
}

// what the player changed in a piece that is not in the window is on the horizon too: the cell of a piece with changes is what the real land was when the piece
// left (the highest block of its 4 x 4 columns), a block taken away as much as a block built (console_vox_region.cpp keeps it with the piece's changes)
void keep_built(int64_t cx, int64_t cz, int* h, int* id) {
    if (g_far_knob & 4) return;   // (tests only: the control that leaves the player's changes out)
    int bh = 0, bid = 0;
    if (reg_far_override(cx, cz, &bh, &bid)) {
        if (g_far_knob & 8) { if (bh > *h) { *h = bh; *id = bid; } return; }   // (tests only: the old rule, a higher block only)
        *h = bh; *id = bid;
    }
}

// the pieces that are whole now take their cells from the real land (those whose stamp moved since), at most `cap` of them
void sync_pieces(Far& f, int cap, int64_t* cost) {
    for (int n = 0; n < 256 && cap > 0; ++n) {
        const int s = (f.rr + n) & 255;
        int64_t pcx, pcz;
        if (!win_piece_at(s, &pcx, &pcz) || !win_slot_whole(s)) continue;
        if (f.piece_seen[s] == g_piece_stamp[s] + 1) continue;   // (+ 1: 0 means never)
        f.piece_seen[s] = g_piece_stamp[s] + 1;
        --cap;
        f.rr = s + 1;
        *cost += 2000;
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) {
                int h = 0, id = 0;
                const int64_t cx = pcx * 4 + i, cz = pcz * 4 + k;
                if (!real_cell(cx, cz, &h, &id)) continue;
                const bool within = f.have_cam && std::max(std::llabs(cx - f.ccx), std::llabs(cz - f.ccz)) <= kMaxRing;
                if (!within) continue;   // not a cell the map keeps (its slot belongs to a cell on the other side)
                put_cell(f, cx, cz, h, id, 2);
            }
    }
}

}  // namespace

bool far_active_xz(int64_t* x, int64_t* z) {
    if (!g_rule_on) return false;
    *x = g_rule_x; *z = g_rule_z;
    return true;
}
void far_free() {
    delete g_far;
    g_far = nullptr;
}
void far_set_active(bool on) {
    if (!on && !g_far) return;
    Far& f = F();
    if (f.active != on) { f.active = on; f.have_cam = false; f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = 0; }
}
bool far_active() { return g_far && g_far->active; }
void far_test_knob(int value) { g_far_knob = value; }
const FarProf& far_prof() { return F().prof; }
void far_prof_reset() { F().prof = FarProf(); }
int far_ok_cells() { return g_far ? std::max(g_far->ok_c, -1) : -1; }
int far_ok_exact() { return g_far ? g_far->ok_e : -1; }
const uint8_t* far_data() { return F().data; }
uint32_t far_stamp() { return F().stamp; }
int far_dirty_rows(uint32_t seen, int* first) {
    const Far& f = F();
    int a = -1, b = -1;
    for (int r = 0; r < kFarRows; ++r)
        if (f.row_stamp[r] > seen) { if (a < 0) a = r; b = r; }
    if (a < 0) { *first = 0; return 0; }
    *first = a;
    return b - a + 1;
}
int64_t far_pack(int64_t h, int64_t block) {
    const int64_t hh = std::min<int64_t>(std::max<int64_t>(h, 0), 64);
    const int64_t bb = std::min<int64_t>(std::max<int64_t>(block, 0), 127);
    return hh | (bb << 8);
}
void far_forget() {
    if (!g_far) return;
    Far& f = *g_far;
    std::memset(f.st, 0, sizeof f.st);
    f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = 0;
    std::memset(f.piece_seen, 0, sizeof f.piece_seen);
}

int64_t far_step(int64_t budget, FarRule rule, void* ctx) {
    State& S = mut();
    if (!g_far || !g_far->active || !S.cells || !S.endless) return 0;
    Far& f = *g_far;
    const int64_t t0 = now_ns();
    int64_t spent = 0;
    const int64_t ccx = fl_shr(S.cx, 10), ccz = fl_shr(S.cz, 10);   // the camera's cell: 1/256 block, 4 blocks
    if (!f.have_cam) { f.have_cam = true; f.ccx = ccx; f.ccz = ccz; f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = 0; }
    else if (ccx != f.ccx || ccz != f.ccz) {
        const int m = int(std::max(std::llabs(ccx - f.ccx), std::llabs(ccz - f.ccz)));
        f.ccx = ccx; f.ccz = ccz;
        f.ok_c = std::max(-1, f.ok_c - m);
        f.ok_e = std::max(-1, f.ok_e - m);
        for (int p = 0; p < 2; ++p) { f.cur_r[p] = 0; f.cur_i[p] = 0; }
    }
    int64_t cost = 0;
    sync_pieces(f, 8, &cost);
    spent += cost;
    // the rings: the pass 0 makes every cell at least coarse, then the pass 1 exact, each nearest first
    int64_t calls = 0;
    int visits = 0;
    for (int guard = 0; guard < 400000 && spent < budget; ++guard) {
        const int pass = f.ok_c < kMaxRing ? 0 : 1;
        int& ok = pass == 0 ? f.ok_c : f.ok_e;
        if (pass == 1 && f.ok_e >= kMaxRing) break;   // all exact: nothing to do
        int& r = f.cur_r[pass];
        int& i = f.cur_i[pass];
        if (r <= ok) { r = ok + 1; i = 0; }
        if (r > kMaxRing) { ok = kMaxRing; break; }
        const int ringn = r == 0 ? 1 : 8 * r;
        if (i >= ringn) { ok = r; ++r; i = 0; continue; }
        int dx, dz;
        ring_at(r, i, &dx, &dz);
        ++i;
        const int64_t cx = f.ccx + dx, cz = f.ccz + dz;
        if (cell_valid(f, cx, cz, pass == 0 ? 1 : 2)) continue;   // (looking is not charged: a cell already made costs a few nanoseconds, and the ring is walked again from the first open one after every step of the camera)
        if (!reg_cell_ok(cx, cz)) { --i; break; }   // the region of this cell has not come: the ring waits (the cells are made once the changes are known)
        if (visits >= kFarStepCells) { --i; break; }   // no more cells in one tick, whatever the rule costs: the rings go on in the next tick
        ++visits;
        spent += 1;
        // the real land wins where its piece is whole
        int h = 0, id = 0;
        if (real_cell(cx, cz, &h, &id)) { put_cell(f, cx, cz, h, id, 2); spent += 60; continue; }
        if (!rule) { put_cell(f, cx, cz, 0, 0, 2); continue; }
        if (pass == 0) {
            // coarse: one call for the aligned 4 x 4 cells, the middle of them; every cell of them within the kept range that is not better takes it
            const int64_t bx = cx & ~int64_t(3), bz = cz & ~int64_t(3);
            int64_t u = 0, out = 0;
            const bool ok_rule = call_rule(rule, ctx, (bx + 2) * 4, (bz + 2) * 4, &u, &out);   // the block between the four middle cells: x = (bx + 2) * 4 .. a corner of the middle cell
            spent += u;
            ++calls;
            for (int a = 0; a < 4; ++a)
                for (int b = 0; b < 4; ++b) {
                    const int64_t px = bx + a, pz = bz + b;
                    if (std::max(std::llabs(px - f.ccx), std::llabs(pz - f.ccz)) > kMaxRing) continue;
                    if (cell_valid(f, px, pz, 1)) continue;
                    int rh = 0, rid = 0;
                    if (real_cell(px, pz, &rh, &rid)) { put_cell(f, px, pz, rh, rid, 2); continue; }
                    int ch = ok_rule ? int(out & 255) : 0, ci = ok_rule ? int((out >> 8) & 127) : 0;
                    keep_built(px, pz, &ch, &ci);
                    put_cell(f, px, pz, ch, ci, 1);
                }
        } else {
            int64_t u = 0, out = 0;
            const bool ok_rule = call_rule(rule, ctx, cx * 4 + 2, cz * 4 + 2, &u, &out);
            spent += u;
            ++calls;
            int ch = ok_rule ? int(out & 255) : 0, ci = ok_rule ? int((out >> 8) & 127) : 0;
            keep_built(cx, cz, &ch, &ci);
            put_cell(f, cx, cz, ch, ci, 2);
        }
    }
    f.prof.units += spent;
    f.prof.calls += calls;
    ++f.prof.steps;
    const int64_t dt = now_ns() - t0;
    f.prof.ns += dt;
    f.prof.worst_ns = std::max(f.prof.worst_ns, dt);
    f.prof.worst_take = std::max(f.prof.worst_take, dt);
    return spent;
}
int64_t far_worst_ns_take() { Far& f = F(); const int64_t v = f.prof.worst_take; f.prof.worst_take = 0; return v; }

// ------------------------------------------------------------------ the walk
namespace {
inline int ifl(float v) {
    v = std::floor(v);
    if (!(v > -1.0e9f)) return -1000000000;
    if (v > 1.0e9f) return 1000000000;
    return int(v);
}
}  // namespace

// The reach of the ready square of far cells along the ray: the cells from the eye's cell - ok to + ok, in blocks counted from home. E: the ints of console_vox_gpu.hpp end_frame.
float far_square_exit(const int* E, float fx, float fz, float qx, float qz, float ix, float iz) {
    const int ok = (E[7] & 255) - 1;
    const int ex = E[5] >> 2, ez = E[6] >> 2;
    const float px = qx > 0.0f ? float((ex + ok + 1) * 4) : float((ex - ok) * 4), pz = qz > 0.0f ? float((ez + ok + 1) * 4) : float((ez - ok) * 4);
    return std::min((px - fx) * ix, (pz - fz) * iz) - 0.001f;
}

bool far_walk(float fx, float fy, float fz, float dx, float dy, float dz, float t0, float tend, const int* E, FarHit* h) {
    *h = FarHit();
    if (!g_far) return false;
    const uint8_t* D = g_far->data;
    const int h0 = E[0] + ((E[7] >> 16) & 3) * 256, h1 = E[1] + ((E[7] >> 18) & 3) * 256;   // home modulo 1,024 blocks: the slot is the cell number & 255
    const float bx = float(h0 + 1024), bz = float(h1 + 1024);   // (a multiple of 1,024 is added so that every cell number is positive)
    const float px = fx + bx, pz = fz + bz;
    const float qx = dx >= 0.0f ? 1.0f : 0.0f, qz = dz >= 0.0f ? 1.0f : 0.0f;
    const float ix = 1.0f / (std::max(std::fabs(dx), 0.000001f) * (qx * 2.0f - 1.0f));
    const float iz = 1.0f / (std::max(std::fabs(dz), 0.000001f) * (qz * 2.0f - 1.0f));
    const float iy = 1.0f / std::min(dy, -0.000001f);
    const int stx = int(qx) * 2 - 1, stz = int(qz) * 2 - 1;
    const float ddx = 4.0f * std::fabs(ix), ddz = 4.0f * std::fabs(iz);
    float tmax = std::min(tend, far_square_exit(E, fx, fz, qx, qz, ix, iz));
    float t = t0;
    int u = ifl((px + dx * t) * 0.25f), w = ifl((pz + dz * t) * 0.25f);
    float txx = ((float(u) + qx) * 4.0f - px) * ix, txz = ((float(w) + qz) * 4.0f - pz) * iz;
    int side = 0;
    const int ofc = h0 >> 2, ofz = h1 >> 2;
    const int ecx = E[5] >> 2, ecz = E[6] >> 2;
    const int knob = g_far_knob;
    for (int i = 0; i < kFarTurns; ++i) {
        if (t > tmax) return false;
        const float y0 = fy + dy * t;
        if (dy >= 0.0f && y0 > 64.0f) return false;
        const int gu = u >> 3, gw = w >> 3;
        const float g = float(D[(size_t(kFarW + (gu & 31)) * kFarW + (gw & 31)) * 2]);
        const float tgx = (float(gu << 5) + 32.0f * qx - px) * ix, tgz = (float(gw << 5) + 32.0f * qz - pz) * iz;
        const float ge = std::min(tgx, tgz);
        if (std::min(y0, fy + dy * ge) >= g) {   // all of the 8 x 8 cells lie below the ray: over them in one step
            t = ge;
            if (tgx < tgz) { u = (gu << 3) + (stx > 0 ? 8 : -1); w = std::min(std::max(ifl((pz + dz * t) * 0.25f), gw << 3), (gw << 3) + 7); side = 1; }
            else { w = (gw << 3) + (stz > 0 ? 8 : -1); u = std::min(std::max(ifl((px + dx * t) * 0.25f), gu << 3), (gu << 3) + 7); side = 2; }
            txx = ((float(u) + qx) * 4.0f - px) * ix; txz = ((float(w) + qz) * 4.0f - pz) * iz;
            continue;
        }
        const float te = std::min(txx, txz);
        int su = u, sw = w;
        if (knob & 1) su = u + 1;           // the control: the map read one cell to the east
        int rx = su & 255;
        if (knob & 2) rx = std::min(su, 255);   // the control: the wrap of the cells left out (the last slot is read again beyond it)
        const float hh = float(D[(size_t(rx) * kFarW + (sw & 255)) * 2]);
        int s = -1;
        float th = t;
        if (hh > 0.0f) {
            if (y0 < hh) s = side;   // entered below the top: a side (or the top when the ray starts inside)
            else if (dy < 0.0f) { const float a = (hh - fy) * iy; if (a <= te) { s = 0; th = std::max(a, t); } }
        }
        if (s >= 0) {
            if (th > tmax) return false;
            h->hit = true;
            h->side = s;
            h->t = th;
            h->id = D[(size_t(rx) * kFarW + (sw & 255)) * 2 + 1];
            h->y = int(hh) - 1;
            h->cx = u - ofc;   // the cell counted from home (u was shifted by 1,024 blocks = 256 cells, a multiple of 256)
            h->cz = w - ofz;
            h->cx -= 256; h->cz -= 256;
            h->dcx = h->cx - ecx + 128; h->dcz = h->cz - ecz + 128;
            return true;
        }
        t = te;
        if (txx < txz) { u += stx; txx += ddx; side = 1; } else { w += stz; txz += ddz; side = 2; }
    }
    return false;
}

}  // namespace ember::console::vox
