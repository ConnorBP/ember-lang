// console_vox_far.cpp - the far map of an endless block world: what lies beyond the window (docs/guide/40-console/00-ember-pocket.md "Endless worlds", "The far horizon").
//
// 256 x 256 cells of 4 x 4 blocks round the camera, wrapping like the window (the cell (cx, cz) lives at (cx & 255, cz & 255)), four bytes a cell: how high (1 + the y of its
// top block, 0 for none), what block, how much sun reaches it (two nibbles: the horizon's slope in sixteenths toward each way the light can come from) and the light of a lamp
// that stands in it (16 times the light 0 to 15; 128 and over is a lamp for the eye at night). The author's `@far fn(x, z) -> i64` (far(h, block)) is asked for the middle of a cell; where a piece of the window is whole the cell
// takes what the real land is instead (the highest block of its 16 columns, plants left out), so the horizon agrees with the near blocks at the seam and shows what the player
// built and what the land rule put higher than its height. A cell that was made stays when its piece leaves; it is lost only when the camera has gone 128 cells away and the
// slot is wanted by a cell on the other side.
//
// Filling: nearest first, coarse first (one call of the rule for each aligned 4 x 4 cells, all 16 cells take it), then exact; the work of a tick is a budget of
// its own and resumable. `ok` says how far all cells are valid: a ring is ok when every cell in it holds its world cell (a tag per slot) at the wanted quality; when the camera
// moves m cells the radius falls by m and nothing is looked at again that is still known. The shader walks only inside the square of the ok cells.
//
// The exact cells in two parts: first the round of kFarDisc cells that a view of 480 blocks can meet, then the corners of the square, which no ray reaches. Whoever rides sweeps 10 new
// cells a tick at 10 blocks a second in every direction with the round one; with the square it was 11 straight ahead and 15 on the diagonal. And a missing cell is made together with
// the others of its 4 x 4 cells, which are one piece of the land: a rule that finds out once what is near a piece (as Cairnlight's) does that once for 16 cells, not for 1 to 4.
//
// The walk (far_walk) is written to match the GLSL of shader_glsl.cpp (far_glsl) operation for operation; this file is built with -ffp-contract=off.
#include "console_vox_far.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#include "console_vox_flow.hpp"
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"

namespace ember::console::vox {

namespace {
constexpr int N = kFarW;            // 256
constexpr int kMaxRing = 127;       // cells at most this far (Chebyshev) from the camera cell are kept
struct Far {
    uint8_t data[size_t(kFarW) * kFarRows * 4];   // texel (col = z slot, row = x slot): r height, g block, b sun (high nibble the slope of the horizon toward + x, low toward - x), a lamp; rows 256..287 the largest height of each 8 x 8 cells (r only)
    struct Chg { uint32_t stamp; uint16_t row, col; };
    Chg chg[kFarLog];                             // the texels that changed, newest last: a host that holds an older stamp is sent the texels since (far_rects)
    uint32_t chg_n = 0;
    uint8_t mark[size_t(kFarW) * kFarRows];       // far_rects' scratch (always clear between calls)
    uint8_t sun_dirty[kFarW / 2];                 // 1: a slice of two rows must be swept again (a height within 60 rows of it changed)
    int sun_cur = 0;
    uint16_t tag[N * N];                          // which world cell the slot holds: (cx >> 8) & 255 | ((cz >> 8) & 255) << 8
    uint8_t st[N * N];                            // 0 nothing, 1 coarse, 2 exact (made by the rule or by the real land)
    uint32_t row_stamp[kFarRows];
    uint32_t stamp = 1;
    uint32_t life = 1;                            // the stamp this map began with: a host that holds an older one saw another life (far_rects sends it all)
    uint32_t piece_seen[256];
    bool active = false, have_cam = false;
    int64_t ccx = 0, ccz = 0;
    int ok_c = -1, ok_e = -1;                     // all cells within this many cells of the camera cell are coarse (or better), exact
    int cur_r[2] = {0, 0}, cur_i[2] = {0, 0};     // the cursor of each pass: the ring and the place in it
    int rr = 0;
    int disc_i = 0;                               // every entry of the disc's list before this one is exact
    int64_t px = 0, pz = 0, pace = 0;             // where the camera was a tick ago, and how far it goes in one (a running mean, 1/4,096 block)
    int64_t price = 16 * 3500;                    // what a call of the rule costs (a running mean, sixteenths of a unit)
    FarProf prof;
};
// The cells of the round view as offsets from the camera cell: shell by shell outward, each kShell cells thick, and in a shell by the angle. By distance alone the next missing cell lay on the other
// flank of the crescent as often as not, 200 cells away: in another land, and a rule that keeps what is near a place began again there, for every 4 x 4 cells.
struct Disc {
    static constexpr int kShell = 4, kShells = kFarDisc / kShell + 1;
    struct O { int8_t x, z; };
    std::vector<O> o;
    int first[kShells + 1] = {};                  // the first entry of each shell
    Disc() {
        std::vector<O> sh[kShells];
        for (int x = -kFarDisc; x <= kFarDisc; ++x)
            for (int z = -kFarDisc; z <= kFarDisc; ++z) {
                const int d2 = x * x + z * z;
                if (d2 > kFarDisc * kFarDisc) continue;
                int k = 0;
                while ((k + 1) * (k + 1) * kShell * kShell <= d2) ++k;
                sh[k].push_back({int8_t(x), int8_t(z)});
            }
        for (int k = 0; k < kShells; ++k) {       // (by whole numbers, the same order on every platform: which half turn, then the sign of the cross product, then the distance)
            std::sort(sh[k].begin(), sh[k].end(), [](const O& a, const O& b) {
                const int ha = a.z > 0 || (a.z == 0 && a.x > 0) ? 0 : 1, hb = b.z > 0 || (b.z == 0 && b.x > 0) ? 0 : 1;
                if (ha != hb) return ha < hb;
                const int cross = int(a.x) * b.z - int(b.x) * a.z;
                return cross != 0 ? cross > 0 : a.x * a.x + a.z * a.z < b.x * b.x + b.z * b.z;
            });
            first[k] = int(o.size());
            o.insert(o.end(), sh[k].begin(), sh[k].end());
        }
        first[kShells] = int(o.size());
    }
    int radius(int i) const {                     // all cells nearer than this many cells are before entry i
        if (i >= int(o.size())) return kFarDisc;  // (not one more: a cell 123.4 away is not in the list)
        int k = 0;
        while (first[k + 1] <= i) ++k;
        return k * kShell;
    }
    int from(int r) const { return r > 0 ? first[std::min(r, kFarDisc) / kShell] : 0; }   // where to look again when only what is nearer than r is known
};
const Disc& disc() { static const Disc d; return d; }
Far* g_far = nullptr;
uint32_t g_next_stamp = 1;   // the first stamp of the next map (it runs on across far_free)
int g_far_knob = 0;
int64_t g_rule_x = 0, g_rule_z = 0, g_rule_n = 1;
bool g_rule_on = false;   // the author's @far function runs: its block (what __far_x and __far_z answer)
bool call_rule(FarRule rule, void* ctx, int64_t x, int64_t z, int64_t* u, int64_t* out) {
    g_rule_x = x; g_rule_z = z; g_rule_on = true; g_rule_n = reg_rule_of_cell(x >> 2, z >> 2);
    const bool ok = rule(ctx, x, z, u, out);
    g_rule_on = false;
    return ok;
}

inline uint16_t tag_of(int64_t cx, int64_t cz) { return uint16_t((cx >> 8) & 255) | uint16_t(((cz >> 8) & 255) << 8); }
inline int slot_of(int64_t cx, int64_t cz) { return int(cx & 255) * N + int(cz & 255); }
inline int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

Far& F() {
    if (!g_far) { g_far = new Far(); g_far->stamp = g_far->life = g_next_stamp; std::memset(g_far->data, 0, sizeof g_far->data); std::memset(g_far->tag, 0, sizeof g_far->tag); std::memset(g_far->st, 0, sizeof g_far->st); std::memset(g_far->row_stamp, 0, sizeof g_far->row_stamp); std::memset(g_far->piece_seen, 0, sizeof g_far->piece_seen); g_far->prof = FarProf(); }
    return *g_far;
}

void touch_row(Far& f, int row) { f.row_stamp[row] = f.stamp; }
// a texel changed: the stamp moves, the row is marked and the texel is logged (first the stamp: a row is marked with a stamp above the one a host saw before the change)
void bump(Far& f, int row, int col) {
    ++f.stamp;
    touch_row(f, row);
    f.chg[f.chg_n++ & (kFarLog - 1)] = {f.stamp, uint16_t(row), uint16_t(col)};
}

// the largest height of the 8 x 8 cells of the group of slot (sx, sz)
void group_update(Far& f, int sx, int sz) {
    const int gx = sx >> 3, gz = sz >> 3;
    int m = 0;
    for (int i = 0; i < 8; ++i)
        for (int k = 0; k < 8; ++k) m = std::max<int>(m, f.data[(size_t(gx * 8 + i) * kFarW + gz * 8 + k) * 4]);
    uint8_t* g = &f.data[(size_t(kFarW + gx) * kFarW + gz) * 4];
    if (g[0] != m) { g[0] = uint8_t(m); bump(f, kFarW + gx, gz); }
}

// the slices of rows that can see the row sx along the sweep's reach (60 cells each way) are swept again
void mark_sun(Far& f, int sx) {
    for (int d = -60; d <= 60; d += 2) f.sun_dirty[((sx + d) & 255) >> 1] = 1;
    f.sun_dirty[((sx + 60) & 255) >> 1] = 1;
}

// sets a cell; returns true when the texel changed
bool put_cell(Far& f, int64_t cx, int64_t cz, int h, int id, int st, int lamp = 0) {
    const int sx = int(cx & 255), sz = int(cz & 255), s = sx * N + sz;
    uint8_t* t = &f.data[size_t(s) * 4];
    const uint8_t nh = uint8_t(std::min(std::max(h, 0), 64)), nb = uint8_t(h > 0 ? id & 127 : 0), nl = uint8_t(std::min(std::max(lamp, 0), 255));
    const bool changed = t[0] != nh || t[1] != nb || t[3] != nl;
    // a cell that was not valid before (never set, forgotten, or of another world cell) is now a neighbour the sweeps skipped until now: the rows that look at it are swept again
    // even when its height is the old one (the sea's level, a flat plain)
    const bool fresh = f.st[s] == 0 || f.tag[s] != tag_of(cx, cz);
    f.tag[s] = tag_of(cx, cz);
    f.st[s] = uint8_t(st);
    if (fresh) mark_sun(f, sx);
    if (changed) {
        const uint8_t old = t[0];
        t[0] = nh; t[1] = nb; t[3] = nl;
        bump(f, sx, sz);
        if (old != nh) { group_update(f, sx, sz); mark_sun(f, sx); }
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
bool real_cell(int64_t cx, int64_t cz, int* h, int* id, int* lamp = nullptr) {
    const State& S = state();
    int px, pz;
    // the cell's first block is (cx * 4, cz * 4): its four columns are in the same piece (a piece is 16 blocks, a cell 4, both aligned)
    if (!win_locate(cx * 4, cz * 4, &px, &pz)) return false;
    if (!win_slot_whole(win_slot(px, pz))) return false;
    int bh = 0, bid = 0, em = 0, runs = 0, rh = 0, rid = 0;   // rh, rid: the highest running liquid; runs: the columns it stands on
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            const uint8_t* c = S.cells + (int64_t(px + i) * 256 + (pz + k)) * 64;
            int ct = -1;
            bool ran = false;
            for (int y = S.sy - 1; y >= 0; --y) {
                const int v = c[y];
                if (v == 0 || (v & 0x80)) continue;
                if (S.blk[v].thin && !S.blk[v].clear) continue;   // a plant, a post or an open door is not the horizon
                if (ct < 0) ct = y;
                if (flow_run_id(v)) {   // a brook one block wide is not a cell of water four wide: what it runs over is the land, unless it covers half of the cell (below)
                    if (!ran) { ran = true; ++runs; if (y + 1 > rh) { rh = y + 1; rid = v; } }
                    continue;
                }
                if (y + 1 > bh) { bh = y + 1; bid = v; }
                break;
            }
            if (lamp && ct >= 0) em = std::max(em, column_emit_top(c, ct));   // a light block at the top of the four columns: a lamp stands here
        }
    if (runs >= 8 && rh > bh) { bh = rh; bid = rid; }
    *h = bh;
    *id = bid;
    if (lamp) *lamp = em * 16;   // (slag is a lamp also where it is narrow: by night it is a spark on the horizon)
    return true;
}

// what the player changed in a piece that is not in the window is on the horizon too: the cell of a piece with changes is what the real land was when the piece
// left (the highest block of its 4 x 4 columns), a block taken away as much as a block built (console_vox_region.cpp keeps it with the piece's changes)
void keep_built(int64_t cx, int64_t cz, int* h, int* id, int* lamp) {
    if (g_far_knob & 4) return;   // (tests only: the control that leaves the player's changes out)
    int bh = 0, bid = 0, bl = 0;
    if (reg_far_override(cx, cz, &bh, &bid, &bl)) {
        if (g_far_knob & 8) { if (bh > *h) { *h = bh; *id = bid; } return; }   // (tests only: the old rule, a higher block only)
        *h = bh; *id = bid; *lamp = (g_far_knob & 16) ? 0 : bl;   // (16: tests only, the control that leaves the lamp out)
    }
}

// the pieces that are whole now take their cells from the real land (those whose stamp moved since), at most `cap` of them
void sync_pieces(Far& f, int cap, int64_t* cost) {
    for (int n = 0; n < 256 && cap > 0; ++n) {
        const int s = (f.rr + n) & 255;
        int64_t pcx, pcz;
        if (!win_piece_at(s, &pcx, &pcz) || !win_slot_whole(s)) continue;
        const uint32_t now = ((g_far_knob & 64) ? g_piece_stamp[s] : g_piece_blocks[s]) + 1;   // (+ 1: 0 means never; light that comes over a border changes no cell of the map; 64, tests only: looked at again for that, too)
        if (f.piece_seen[s] == now) continue;
        f.piece_seen[s] = now;
        --cap;
        f.rr = s + 1;
        *cost += 2000;
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) {
                int h = 0, id = 0, lamp = 0;
                const int64_t cx = pcx * 4 + i, cz = pcz * 4 + k;
                if (!real_cell(cx, cz, &h, &id, &lamp)) continue;
                const bool within = f.have_cam && std::max(std::llabs(cx - f.ccx), std::llabs(cz - f.ccz)) <= kMaxRing;
                if (!within) continue;   // not a cell the map keeps (its slot belongs to a cell on the other side)
                put_cell(f, cx, cz, h, id, 2, lamp);
            }
    }
}


// The sun's byte of every cell, two rows of the map (512 cells) each tick while a height within reach has moved, nothing else (256 x 256 cells in 128 slices): how steeply the land rises toward the light, as the sine of the angle of the
// horizon in sixteenths (0 to 15), for the light coming from the + side (high nibble) and from the - side (low nibble). The cart's light keeps one fixed azimuth (x : z = 1 : 0.42),
// so the horizon is read along that line: ten samples a side at growing steps, each from a cell of the same world cell (its tag says). The cart compares the nibble with the
// light's own height. The byte of a cell moves only when its horizon does, so a map that lies still costs a host nothing.
void sun_sweep(Far& f) {
    static const int kStep[10] = {1, 2, 3, 5, 8, 12, 18, 27, 40, 60};
    int sl = -1;
    for (int i = 0; i < kFarW / 2; ++i) {
        const int c = (f.sun_cur + i) & (kFarW / 2 - 1);
        if (f.sun_dirty[c]) { sl = c; break; }
    }
    if (sl < 0) return;   // nothing moved: nothing to do
    f.sun_dirty[sl] = 0;
    f.sun_cur = (sl + 1) & (kFarW / 2 - 1);
    const int r0 = sl * 2;
    // A sample is another row of the map at a fixed step, so a row is worked through sample by sample (a run along memory) and not cell by cell (twenty places far apart for each). The cell a slot holds is known by its
    // tag, which is the same for all cells of a row but for the turn of z: a sample counts when its tag is the one the cell's own asks for. What a height difference gives at a step is a table.
    static const uint8_t (*const kRise)[65] = [] {   // [sample][height difference]: the sine in sixteenths
        static uint8_t t[10][65];
        for (int k = 0; k < 10; ++k) for (int h = 0; h <= 64; ++h) t[k][h] = uint8_t(std::min(15, h * 3686 / (kStep[k] * 1000)));
        return t;
    }();
    for (int sx = r0; sx < r0 + 2; ++sx) {
        uint8_t q[2][N] = {};
        const uint8_t* st = &f.st[size_t(sx) * N];
        const uint16_t* tag = &f.tag[size_t(sx) * N];
        const uint8_t* row = &f.data[size_t(sx) * N * 4];
        for (int d = 0; d < 2; ++d) {
            const int sg = d == 0 ? 1 : -1;
            for (int i = 0; i < 10; ++i) {
                const int k = kStep[i], dz = sg * ((k * 42 + 50) / 100), nx = (sx + sg * k) & 255;
                const int turn_x = (sx + sg * k) >> 8;   // -1, 0, 1: the sample lies in the 256 cells before, in the same, after
                const uint8_t* nst = &f.st[size_t(nx) * N];
                const uint16_t* ntag = &f.tag[size_t(nx) * N];
                const uint8_t* nrow = &f.data[size_t(nx) * N * 4];
                const uint8_t* rise = kRise[i];
                uint8_t* out = q[d];
                const auto run = [&](int a, int b, int turn_z) {   // the cells a .. b - 1 of the row, whose samples lie dz on, less the turn
                    const int off = dz - turn_z * 256;
                    const unsigned tx = unsigned(turn_x) & 255u, tz = (unsigned(turn_z) & 255u) << 8;
                    for (int sz = a; sz < b; ++sz) {
                        const int nz = sz + off;
                        const unsigned t = tag[sz], want = ((t + tx) & 255u) | (((t & 0xFF00u) + tz) & 0xFF00u);
                        const int dh = int(nrow[nz * 4]) - int(row[sz * 4]);
                        if (dh <= 0 || nst[nz] == 0 || ntag[nz] != want) continue;
                        const uint8_t v = rise[dh];
                        if (v > out[sz]) out[sz] = v;
                    }
                };
                if (dz >= 0) { run(0, N - dz, 0); run(N - dz, N, 1); } else { run(0, -dz, -1); run(-dz, N, 0); }
            }
        }
        for (int sz = 0; sz < N; ++sz) {
            if (st[sz] == 0) continue;
            uint8_t* t = &f.data[(size_t(sx) * N + size_t(sz)) * 4];
            const uint8_t nb = uint8_t(q[0][sz] << 4 | q[1][sz]);
            if (t[2] != nb) { t[2] = nb; bump(f, sx, sz); }
        }
    }
}
uint8_t sun_of(const Far& f, int sx, int sz) {   // the sun's byte of one cell, worked out by itself (tests: what sun_sweep must give)
    static const int kStep[10] = {1, 2, 3, 5, 8, 12, 18, 27, 40, 60};
    const int s = sx * N + sz, h = f.data[size_t(s) * 4];
    const int cx = ((f.tag[s] & 255) << 8) | sx, cz = ((f.tag[s] >> 8) << 8) | sz;
    int q[2] = {0, 0};
    for (int d = 0; d < 2; ++d) {
        const int sg = d == 0 ? 1 : -1;
        for (int i = 0; i < 10; ++i) {
            const int k = kStep[i];
            const int nx = (sx + sg * k) & 255, nz = (sz + sg * ((k * 42 + 50) / 100)) & 255, ns = nx * N + nz;
            if (f.st[ns] == 0 || f.tag[ns] != tag_of((cx + sg * k) & 0xFFFF, (cz + sg * ((k * 42 + 50) / 100)) & 0xFFFF)) continue;
            const int dh = int(f.data[size_t(ns) * 4]) - h;
            if (dh > 0) q[d] = std::max(q[d], std::min(15, dh * 3686 / (k * 1000)));
        }
    }
    return uint8_t(q[0] << 4 | q[1]);
}

}  // namespace

bool far_active_xz(int64_t* x, int64_t* z) {
    if (!g_rule_on) return false;
    *x = g_rule_x; *z = g_rule_z;
    return true;
}
int64_t far_rule_now() { return g_rule_on ? g_rule_n : 1; }
void far_free() {
    if (g_far) g_next_stamp = g_far->stamp + 2;   // the next map's stamps run on above these: no host's old stamp can look like a recent one of the new map
    delete g_far;
    g_far = nullptr;
}
void far_set_active(bool on) {
    if (!on && !g_far) return;
    Far& f = F();
    if (f.active != on) { f.active = on; f.have_cam = false; f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = f.disc_i = 0; }
}
bool far_active() { return g_far && g_far->active; }
void far_test_knob(int value) { g_far_knob = value; }
const FarProf& far_prof() { return F().prof; }
void far_prof_reset() { F().prof = FarProf(); }
int far_ok_cells() { return g_far ? std::max(g_far->ok_c, -1) : -1; }
int far_ok_exact() { return g_far ? g_far->ok_e : -1; }
int far_sun_wrong(int* looked) {   // the cells whose sun's byte is not what sun_of says, in the rows that wait for no sweep (tests)
    *looked = 0;
    if (!g_far) return 0;
    const Far& f = *g_far;
    int bad = 0;
    for (int sx = 0; sx < N; ++sx) {
        if (f.sun_dirty[sx >> 1]) continue;
        for (int sz = 0; sz < N; ++sz) if (f.st[sx * N + sz] != 0) { ++*looked; bad += f.data[(size_t(sx) * N + size_t(sz)) * 4 + 2] != sun_of(f, sx, sz); }
    }
    return bad;
}
int far_ok_round() { return !g_far ? -1 : g_far->disc_i >= int(disc().o.size()) ? kFarDisc : disc().radius(g_far->disc_i) - 1; }
int far_round_looked() {   // the same, looked at cell by cell (tests)
    if (!g_far || !g_far->have_cam) return -1;
    int best = (kFarDisc + 1) * (kFarDisc + 1);
    for (const Disc::O& q : disc().o) if (!cell_valid(*g_far, g_far->ccx + q.x, g_far->ccz + q.z, 2)) best = std::min(best, int(q.x) * q.x + int(q.z) * q.z);
    int r = 0;
    while ((r + 1) * (r + 1) < best) ++r;   // the nearest missing cell is farther than r
    return std::min(r, kFarDisc);
}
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
int far_rects(uint32_t seen, FarRect* out, int max) {
    Far& f = F();
    if (seen < f.life) return -1;   // (a stamp from another life, or none yet)
    if (f.stamp == seen) return 0;
    const uint32_t have = f.chg_n < uint32_t(kFarLog) ? f.chg_n : uint32_t(kFarLog);
    if (have == 0 || f.stamp - seen > have) return -1;   // (the stamps run one by one: more changes than the log holds, or a stamp from another life)
    const uint32_t n = f.stamp - seen;
    int rc[kFarRows] = {}, cc[kFarW] = {};
    int nr = 0;
    auto at = [&](uint32_t i) -> const Far::Chg& { return f.chg[(f.chg_n - 1 - i) & (kFarLog - 1)]; };
    for (uint32_t i = 0; i < n; ++i) {
        const Far::Chg& c = at(i);
        uint8_t& m = f.mark[size_t(c.row) * kFarW + c.col];
        if (!m) { m = 1; ++rc[c.row]; }
    }
    auto done = [&]() { for (uint32_t i = 0; i < n; ++i) { const Far::Chg& c = at(i); f.mark[size_t(c.row) * kFarW + c.col] = 0; } };
    auto push = [&](int x, int y, int w, int h) { if (nr < max) out[nr] = {x, y, w, h}; ++nr; };
    // a row with many texels changed (a new row of cells): the row; then a column of the cells' rows with many (a new column): a rectangle one texel wide and all the rows high
    for (int r = 0; r < kFarRows; ++r)
        if (rc[r] > kFarRowMin) {
            push(0, r, kFarW, 1);
            for (int c = 0; c < kFarW; ++c) f.mark[size_t(r) * kFarW + c] = 0;
            rc[r] = 0;
        }
    for (uint32_t i = 0; i < n; ++i) { const Far::Chg& c = at(i); if (c.row < kFarW && f.mark[size_t(c.row) * kFarW + c.col] == 1) { f.mark[size_t(c.row) * kFarW + c.col] = 2; ++cc[c.col]; } }
    for (uint32_t i = 0; i < n; ++i) { const Far::Chg& c = at(i); if (c.row < kFarW && f.mark[size_t(c.row) * kFarW + c.col] == 2) f.mark[size_t(c.row) * kFarW + c.col] = 1; }
    for (int c = 0; c < kFarW; ++c)
        if (cc[c] > kFarColMin) {
            push(c, 0, 1, kFarW);
            for (int r = 0; r < kFarW; ++r) { if (f.mark[size_t(r) * kFarW + c]) --rc[r]; f.mark[size_t(r) * kFarW + c] = 0; }
        }
    // what is left: runs of texels along a row
    for (int r = 0; r < kFarRows; ++r) {
        if (rc[r] <= 0) continue;
        for (int c = 0; c < kFarW;) {
            if (!f.mark[size_t(r) * kFarW + c]) { ++c; continue; }
            int e = c;
            while (e + 1 < kFarW && f.mark[size_t(r) * kFarW + e + 1]) ++e;
            push(c, r, e - c + 1, 1);
            for (int k = c; k <= e; ++k) f.mark[size_t(r) * kFarW + k] = 0;
            c = e + 1;
        }
    }
    done();
    return nr > max ? -1 : nr;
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
    f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = f.disc_i = 0;
    std::memset(f.piece_seen, 0, sizeof f.piece_seen);
}

int64_t far_step(int64_t budget, FarRule rule, void* ctx) {
    State& S = mut();
    if (!g_far || !g_far->active || !S.cells || !S.endless) return 0;
    Far& f = *g_far;
    const int64_t t0 = now_ns();
    int64_t spent = 0;
    const int64_t ccx = fl_shr(S.cx, 10), ccz = fl_shr(S.cz, 10);   // the camera's cell: 1/256 block, 4 blocks
    if (!f.have_cam) { f.have_cam = true; f.ccx = ccx; f.ccz = ccz; f.ok_c = f.ok_e = -1; f.cur_r[0] = f.cur_r[1] = f.cur_i[0] = f.cur_i[1] = f.disc_i = 0; }
    else if (ccx != f.ccx || ccz != f.ccz) {
        const int m = int(std::max(std::llabs(ccx - f.ccx), std::llabs(ccz - f.ccz)));
        const int64_t mx = ccx - f.ccx, mz = ccz - f.ccz;
        int way = 0;   // the way the camera went, in whole cells (rounded up)
        while (way <= kFarDisc && int64_t(way) * way < mx * mx + mz * mz) ++way;
        const int r = disc().radius(f.disc_i) - way;   // (what is nearer than r to the new place was nearer than r + way to the old one)
        f.disc_i = disc().from(r);
        f.ccx = ccx; f.ccz = ccz;
        f.ok_c = std::max(-1, f.ok_c - m);
        f.ok_e = std::max(-1, f.ok_e - m);
        for (int p = 0; p < 2; ++p) { f.cur_r[p] = 0; f.cur_i[p] = 0; }
    }
    // Whoever rides wants the cells the round view sweeps, 2 x kFarDisc times the way of a tick, at the rule's measured price (and a quarter more, to catch up): where that is more than the budget, it is the budget, up to kFarRideBudget
    {
        const int64_t wx = S.cx - f.px, wz = S.cz - f.pz;   // 1/256 block
        f.px = S.cx; f.pz = S.cz;
        if (std::max(std::llabs(wx), std::llabs(wz)) < 1024) f.pace += (isqrt(uint64_t((wx * wx + wz * wz) * 256)) - f.pace) / 16;   // (a jump is no ride)
        const int64_t cells = 2 * kFarDisc * f.pace / (4 * 4096) + 1;
        if (!(g_far_knob & 128)) budget = std::max(budget, std::min(kFarRideBudget, cells * f.price / 16 * 5 / 4));   // (128, tests only: the budget stays)
    }
    int64_t cost = 0;
    const int64_t t1 = now_ns();
    sync_pieces(f, 8, &cost);
    spent += cost;
    const int64_t t2 = now_ns();
    sun_sweep(f);
    f.prof.sync_ns += t2 - t1;
    f.prof.sun_ns += now_ns() - t2;
    // First every cell that the view can meet at least coarse, in rings; then the exact cells of the round view, by distance; then the coarse ones at the square's rim, and the exact ones of its corners. Each nearest first.
    int64_t calls = 0;
    int visits = 0;
    const auto within = [&](int64_t cx, int64_t cz) { return std::max(std::llabs(cx - f.ccx), std::llabs(cz - f.ccz)) <= kMaxRing; };
    // the exact cells of the aligned 4 x 4 cells of (cx, cz) that are missing, as long as the tick allows; the real land wins where its piece is whole
    const auto make_exact = [&](int64_t cx, int64_t cz) {
        const int64_t bx = cx & ~int64_t(3), bz = cz & ~int64_t(3);
        const bool alone = (g_far_knob & 32) != 0;   // (tests only: the old way, a cell at a time)
        for (int n = 0; n < 16 && spent < budget; ++n) {
            const int64_t px = alone ? cx : bx + (n >> 2), pz = alone ? cz : bz + (n & 3);
            if (!within(px, pz) || cell_valid(f, px, pz, 2)) continue;
            if (visits >= kFarStepCells) return;
            ++visits;
            spent += 1;
            int h = 0, id = 0, lamp = 0;
            if (real_cell(px, pz, &h, &id, &lamp)) { put_cell(f, px, pz, h, id, 2, lamp); spent += 60; continue; }
            if (!rule) { put_cell(f, px, pz, 0, 0, 2, 0); continue; }
            int64_t u = 0, out = 0;
            const bool ok_rule = call_rule(rule, ctx, px * 4 + 2, pz * 4 + 2, &u, &out);
            spent += u;
            ++calls;
            f.price += (u * 16 - f.price) / 64;
            int ch = ok_rule ? int(out & 255) : 0, ci = ok_rule ? int((out >> 8) & 127) : 0, cl = ok_rule ? int((out >> 16) & 15) * 16 : 0;
            keep_built(px, pz, &ch, &ci, &cl);
            put_cell(f, px, pz, ch, ci, 2, cl);
        }
    };
    const Disc& D = disc();
    const int disc_n = (g_far_knob & 32) ? 0 : int(D.o.size());
    for (int guard = 0; guard < 400000 && spent < budget; ++guard) {
        // (the coarse cells beyond the round view can wait for the exact ones in it: a new row of them costs ten ticks' budget on the diagonal)
        const bool disc_open = f.disc_i < disc_n && f.ok_c >= kFarDisc;
        const int pass = f.ok_c < kMaxRing && !disc_open ? 0 : 1;
        if (disc_open) {
            const int64_t cx = f.ccx + D.o[size_t(f.disc_i)].x, cz = f.ccz + D.o[size_t(f.disc_i)].z;
            if (cell_valid(f, cx, cz, 2)) { ++f.disc_i; continue; }
            if (!reg_cell_ok(cx, cz) || visits >= kFarStepCells) break;   // (as below: its region has not come, or enough cells for one tick)
            make_exact(cx, cz);
            continue;
        }
        int& ok = pass == 0 ? f.ok_c : f.ok_e;
        if (pass == 1 && (f.ok_e >= kMaxRing || (f.pace > kFarSlow && disc_n > 0))) break;   // all exact: nothing to do; and no ray meets the corners: they wait until the camera rests, or nearly
        int& r = f.cur_r[pass];
        int& i = f.cur_i[pass];
        if (r <= ok) { r = ok + 1; i = 0; }
        if (r > kMaxRing) { ok = kMaxRing; break; }
        const int ringn = r == 0 ? 1 : 8 * r;
        if (i >= ringn) { ok = r; ++r; i = 0; continue; }
        int dx, dz;
        ring_at(r, i, &dx, &dz);
        const int64_t cx = f.ccx + dx, cz = f.ccz + dz;
        if (cell_valid(f, cx, cz, pass == 0 ? 1 : 2)) { ++i; continue; }   // (looking is not charged: a cell already made costs a few nanoseconds, and the ring is walked again from the first open one after every step of the camera)
        if (!reg_cell_ok(cx, cz)) break;   // the region of this cell has not come: the ring waits (the cells are made once the changes are known)
        if (visits >= kFarStepCells) break;   // no more cells in one tick, whatever the rule costs: the rings go on in the next tick
        if (pass == 1) { make_exact(cx, cz); continue; }
        ++visits;
        spent += 1;
        // the real land wins where its piece is whole
        int h = 0, id = 0, lamp = 0;
        if (real_cell(cx, cz, &h, &id, &lamp)) { put_cell(f, cx, cz, h, id, 2, lamp); spent += 60; continue; }
        if (!rule) { put_cell(f, cx, cz, 0, 0, 2, 0); continue; }
        // coarse: one call for the aligned 4 x 4 cells, the middle of them; every cell of them within the kept range that is not better takes it
        const int64_t bx = cx & ~int64_t(3), bz = cz & ~int64_t(3);
        int64_t u = 0, out = 0;
        const bool ok_rule = call_rule(rule, ctx, (bx + 2) * 4, (bz + 2) * 4, &u, &out);   // the block between the four middle cells: x = (bx + 2) * 4 .. a corner of the middle cell
        spent += u;
        ++calls;
        f.price += (u * 16 - f.price) / 64;
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b) {
                const int64_t px = bx + a, pz = bz + b;
                if (!within(px, pz) || cell_valid(f, px, pz, 1)) continue;
                int rh = 0, rid = 0, rl = 0;
                if (real_cell(px, pz, &rh, &rid, &rl)) { put_cell(f, px, pz, rh, rid, 2, rl); continue; }
                int ch = ok_rule ? int(out & 255) : 0, ci = ok_rule ? int((out >> 8) & 127) : 0, cl = ok_rule ? int((out >> 16) & 15) * 16 : 0;
                keep_built(px, pz, &ch, &ci, &cl);
                put_cell(f, px, pz, ch, ci, 1, cl);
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
        const float g = float(D[(size_t(kFarW + (gu & 31)) * kFarW + (gw & 31)) * 4]);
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
        const float hh = float(D[(size_t(rx) * kFarW + (sw & 255)) * 4]);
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
            h->id = D[(size_t(rx) * kFarW + (sw & 255)) * 4 + 1];
            h->sun = D[(size_t(rx) * kFarW + (sw & 255)) * 4 + 2];
            h->lamp = D[(size_t(rx) * kFarW + (sw & 255)) * 4 + 3];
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
