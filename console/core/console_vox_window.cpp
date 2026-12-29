// console_vox_window.cpp - the endless block world: a window of 256 x 256 columns that follows the camera (docs/guide/40-console/00-ember-pocket.md,
// "Endless worlds"). The cells are laid out as in any 256 x 64 x 256 world, and the column of the world place (x, z) is the physical column
// (x & 255, z & 255), so nothing is ever moved when the player walks: a piece of 16 x 16 columns that leaves is cleared, the piece that comes
// takes its slot. The window holds 16 x 16 pieces; the wanted ones are the piece of the camera and 8 each way west and north, 7 east and south.
//
// Every tick (land_pump): the pieces that are no longer wanted are forgotten (the player's changes to them are kept, the light they gave to their
// neighbours is taken out), then the nearest missing wanted piece is made until the tick's budget is spent. A piece is made by the land rule (the
// author's Ember function, run by the host), written raw and clipped to the piece, so the order the pieces come in can never matter; then the
// player's kept changes are put back, the heights are made, and the light is made, both ways over the borders (console_vox_light.cpp). All whole
// numbers: the same window on every platform.
#include "console_vox_internal.hpp"
#include "console_vox_region.hpp"
#include "console_vox_flow.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ember::console::vox {

uint8_t g_win_nbr[256];
static uint64_t g_order_rng = 0;   // the shuffled order of the control
int g_vox_knob[8];   // tests only (vox::test_knob): 1 no light exchange over a border, 2 no removal of light at a leaving piece, 3 the order of pieces (1 farthest first, 2 and up random), 4 changes are forgotten, 5 the most pieces with kept changes, 6 an endless world's wraps left out (1 columns, 2 groups, 4 cells; the chip is a text edit), 7 (1) the chip's ready count is not cut to its copy, (2) a slice of a piece's light forgets what it had not spread, (4) light_change_many forgets the lamps it found on the way

namespace {

constexpr int kLocalBits = 14;          // 16 x 16 columns of 64 cells

struct Win {
    bool res[256] = {};
    int64_t rcx[256] = {}, rcz[256] = {};
    uint32_t stamp[256] = {};
    std::vector<uint8_t> touched[256];                                    // a bit for each cell of the piece that the cart wrote while the piece was here
    std::vector<uint8_t> flowed[256];                                     // of these, the cells only running liquid changed (the land rule's own air): dry again they are no change any more
    bool active = false;                                                  // a land rule runs
    int64_t lcx = 0, lcz = 0, lrule = 1;
    int lslot = 0;
    int64_t stray = 0;                                                    // cells the rule tried to write outside its piece
    int64_t est[4] = {110000, 60000, 13000, 140000};                      // land_step: what the next stage of each kind will cost, a running mean of the last ones
    int64_t carry = 0;                                                    // land_step: what a tick left unspent (or went over), carried to the next
    bool busy[256] = {};                                                  // land_step: the piece has its cells but its light is not made yet (it is not ready)
    struct Job { LightSeeds* seeds = nullptr; bool on = false, lit_started = false; int s = 0, stage = 0; int64_t cx = 0, cz = 0; } job;   // land_step: the piece being made, and the stage it is at
};
Win W;

inline int slot_of_piece(int64_t cx, int64_t cz) { return int(((cx & 15) << 4) | (cz & 15)); }
inline int64_t cell_at_phys(int px, int y, int pz) { return (int64_t(px) * 256 + pz) * 64 + y; }

void update_nbr(int s) {
    const int sx = s >> 4, sz = s & 15;
    static const int dx[4] = {1, -1, 0, 0}, dz[4] = {0, 0, 1, -1};
    uint8_t m = 0;
    if (W.res[s])
        for (int d = 0; d < 4; ++d) {
            const int n = (((sx + dx[d]) & 15) << 4) | ((sz + dz[d]) & 15);
            if (W.res[n] && W.rcx[n] == W.rcx[s] + dx[d] && W.rcz[n] == W.rcz[s] + dz[d]) m |= uint8_t(1 << d);
        }
    g_win_nbr[s] = m;
}
// the residency of a slot changed: its flags and the flags of the four slots round it
void update_around(int s) {
    const int sx = s >> 4, sz = s & 15;
    update_nbr(s);
    update_nbr((((sx + 1) & 15) << 4) | sz);
    update_nbr((((sx + 15) & 15) << 4) | sz);
    update_nbr((sx << 4) | ((sz + 1) & 15));
    update_nbr((sx << 4) | ((sz + 15) & 15));
}

// the 16 stripes of 1,024 bytes of a piece: what a GPU host sends as one rectangle (1,024 x 16 when the cells are read as rows of 16,384)
void touch_piece(int s) {
    const int px0 = (s >> 4) * 16, pz0 = (s & 15) * 16;
    for (int i = 0; i < 16; ++i) touch_range(cell_at_phys(px0 + i, 0, pz0), 1024);
    W.stamp[s] = g_stamp;
}

void clear_cells(int s) {
    State& S = mut();
    const int px0 = (s >> 4) * 16, pz0 = (s & 15) * 16;
    for (int i = 0; i < 16; ++i) {
        const int64_t at = cell_at_phys(px0 + i, 0, pz0);
        std::memset(S.cells + at, 0x87, 1024);
        std::memset(S.xl + at, 0, 1024);
        for (int k = 0; k < 16; ++k) {
            S.top[int64_t(px0 + i) * 256 + pz0 + k] = 0;
            S.cover[int64_t(px0 + i) * 256 + pz0 + k] = 0;
        }
    }
}

inline int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace
namespace {
// the cells the cart wrote while the piece was here, with what they hold now: local cell, block (0 air)
bool collect_edits(int s, Edits* v) {
    const std::vector<uint8_t>& tb = W.touched[s];
    v->clear();
    if (tb.empty()) return false;
    State& S = mut();
    const int px0 = (s >> 4) * 16, pz0 = (s & 15) * 16;
    for (int local = 0; local < (1 << kLocalBits); ++local) {
        if (!(tb[size_t(local >> 3)] & (1 << (local & 7)))) continue;
        const int lx = local >> 10, lz = (local >> 6) & 15, y = local & 63;
        const int c = S.cells[cell_at_phys(px0 + lx, y, pz0 + lz)];
        uint16_t code = uint16_t(is_air(c) ? 0 : c);
        if (code && flow_run_id(c) && !g_flow_knob[5]) {   // running liquid: its state goes with it (console_vox_region.hpp, format 3)
            const std::vector<uint8_t>& fb = W.flowed[s];
            code = uint16_t(code | S.xl[cell_at_phys(px0 + lx, y, pz0 + lz)] << 7 | (!fb.empty() && (fb[size_t(local >> 3)] >> (local & 7) & 1) ? 1 << 15 : 0));
        }
        v->emplace_back(uint16_t(local), code);
    }
    return !v->empty();
}
// defer: the light's removal is left to the caller (light_piece_remove_run) and the seeds are returned in *deferred
int64_t evict(int s, LightSeeds** deferred = nullptr) {
    State& S = mut();
    if (!W.res[s]) return 0;
    // the player's changes: what is in the touched cells now is kept for the day the piece comes back (in the region of the piece, console_vox_region.cpp)
    std::vector<uint8_t>& tb = W.touched[s];
    if (g_vox_knob[4]) { std::vector<uint8_t>().swap(W.touched[s]); }
    flow_piece_out(s);
    {
        Edits v;
        collect_edits(s, &v);
        if (!v.empty() && !reg_put(W.rcx[s], W.rcz[s], v, s)) { /* beyond the cap the changes are lost; the piece comes back as the land rule makes it */ }
        things_sleep(W.rcx[s], W.rcz[s]);   // the things standing on the piece go to sleep in its region (console_vox_things.inc)
        tb.clear();
        tb.shrink_to_fit();
        std::vector<uint8_t>().swap(W.flowed[s]);
    }
    const int64_t e0 = now_ns();
    LightSeeds* seeds = light_piece_seeds(s);
    W.res[s] = false;
    update_around(s);
    clear_cells(s);
    const int64_t e1 = now_ns();
    int64_t u = 0;
    if (deferred) { *deferred = seeds; return 0; }
    light_piece_remove(seeds, &u);
    light_piece_drop(seeds);
    touch_piece(s);
    const int64_t e2 = now_ns();
    g_light_prof_ns[6] += e1 - e0; g_light_prof_ns[7] += e2 - e1;
    W.busy[s] = false;
    return u;
}

// The piece (cx, cz) whose cells the land rule has written (the rest of the slot is empty air): the changes come back, the heights, the light.
Prof g_prof;
// the stored changes, the heights (the piece is here from now on, not ready until its light is made: finish_light)
int64_t finish_cells(int s, int64_t cx, int64_t cz) {
    State& S = mut();
    const int64_t t0 = now_ns();
    const int px0 = (s >> 4) * 16, pz0 = (s & 15) * 16;
    int64_t units = 1500;   // 256 columns
    {
        Edits kept;
        things_wake(cx, cz);   // the things that slept in the region of this piece are awake from now on (before the first tick that sees the piece)
        if (reg_take(cx, cz, &kept)) {
            std::vector<uint8_t>& tb = W.touched[s];
            tb.assign(size_t(1) << (kLocalBits - 3), 0);
            for (const auto& e : kept) {
                const int local = e.first, lx = local >> 10, lz = (local >> 6) & 15, y = local & 63;
                S.cells[cell_at_phys(px0 + lx, y, pz0 + lz)] = (e.second & 127) == 0 ? uint8_t(0x80) : uint8_t(e.second & 127);
                if (e.second >= 128 && flow_run_id(e.second & 127)) {
                    S.xl[cell_at_phys(px0 + lx, y, pz0 + lz)] = uint8_t(e.second >> 7);
                    if (e.second >> 15) { std::vector<uint8_t>& fb = W.flowed[s]; if (fb.empty()) fb.assign(size_t(1) << (kLocalBits - 3), 0); fb[size_t(local >> 3)] |= uint8_t(1 << (local & 7)); }
                }
                tb[size_t(local >> 3)] |= uint8_t(1 << (local & 7));
            }
            units += int64_t(kept.size()) >> 2;
        }
    }
    W.res[s] = true;
    W.rcx[s] = cx;
    W.rcz[s] = cz;
    update_around(s);
    int64_t scanned = 0;
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 16; ++k) {
            const int64_t col = int64_t(px0 + i) * 256 + pz0 + k;
            S.top[col] = uint8_t(rescan_col(col, S.sy - 1, &scanned));
        }
    units += scanned >> 3;
    const int64_t t1 = now_ns();
    g_prof.ns[1] += t1 - t0; g_prof.worst_ns[1] = std::max(g_prof.worst_ns[1], t1 - t0);
    return units;
}
int64_t finish_light(int s) {
    const int64_t t1 = now_ns();
    int64_t lu = 0;
    light_piece_add(s, &lu);
    touch_piece(s);
    const int64_t t2 = now_ns();
    g_prof.ns[2] += t2 - t1; g_prof.worst_ns[2] = std::max(g_prof.worst_ns[2], t2 - t1);
    return lu;
}
// The place where a piece is ready (its cells, its things and its light are in): the later `@wake` call of a thing's function goes here (it is called once for each thing that
// woke with the piece, with the ticks it slept). Nothing runs here yet: a thing without a wake function wakes unchanged and the cart asks for the ticks (thing_get field 8).
void piece_ready(int, int64_t cx, int64_t cz) { things_ready(cx, cz); }
int64_t finish(int s, int64_t cx, int64_t cz) { const int64_t u = finish_cells(s, cx, cz) + finish_light(s); piece_ready(s, cx, cz); flow_piece_in(s); return u; }

int64_t piece_of_cam(int64_t v) { return fl_shr(v, 12); }   // 1/256 block -> piece

}  // namespace

// ------------------------------------------------------------------ the window's geometry
bool win_locate(int64_t x, int64_t z, int* px, int* pz) {
    const int64_t cx = fl_shr(x, 4), cz = fl_shr(z, 4);
    const int s = slot_of_piece(cx, cz);
    if (!W.res[s] || W.rcx[s] != cx || W.rcz[s] != cz) return false;
    *px = int(x & 255);
    *pz = int(z & 255);
    return true;
}
bool win_resident_slot(int slot) { return slot >= 0 && slot < 256 && W.res[slot]; }
bool win_slot_whole(int slot) { return slot >= 0 && slot < 256 && W.res[slot] && !W.busy[slot]; }   // the piece is here with its cells and its light made
bool win_piece_at(int slot, int64_t* cx, int64_t* cz) {
    if (slot < 0 || slot > 255 || !W.res[slot]) return false;
    *cx = W.rcx[slot];
    *cz = W.rcz[slot];
    return true;
}
void test_knob(int which, int value) {
    if (which >= 0 && which < 8) g_vox_knob[which] = value;
    if (which == 3) g_order_rng = 0;
}
int win_pieces() {
    int n = 0;
    for (int s = 0; s < 256; ++s) n += W.res[s] ? 1 : 0;
    return n;
}
uint32_t win_piece_stamp(int slot) { return slot >= 0 && slot < 256 ? W.stamp[slot] : 0; }
int64_t win_edit_count() { return reg_edit_count(); }
bool win_collect_edits(int slot, Edits* v) { return slot >= 0 && slot < 256 && W.res[slot] && collect_edits(slot, v); }

void win_free() {
    if (W.job.seeds) light_piece_drop(W.job.seeds);
    W = Win();
    std::memset(g_win_nbr, 0, sizeof g_win_nbr);
}

void win_note(int px, int y, int pz) {
    if (W.active) return;   // the land rule's own writes are the piece, not a change
    const int s = win_slot(px, pz);
    if (!W.res[s]) return;
    reg_note(W.rcx[s], W.rcz[s]);
    std::vector<uint8_t>& tb = W.touched[s];
    if (tb.empty()) tb.assign(size_t(1) << (kLocalBits - 3), 0);
    const int local = (((px & 15) * 16 + (pz & 15)) << 6) | y;
    tb[size_t(local >> 3)] |= uint8_t(1 << (local & 7));
    if (!W.flowed[s].empty()) W.flowed[s][size_t(local >> 3)] &= uint8_t(~(1 << (local & 7)));
}
// Running liquid wrote a cell. mode 0: its state only; 1: it came into free air; 2: it took the place of something (a plant, or a block was made); 3: the cell is dry again
void win_flow_note(int px, int y, int pz, int mode) {
    const int s = win_slot(px, pz);
    if (!W.res[s]) return;
    reg_note(W.rcx[s], W.rcz[s]);
    if (mode == 0) return;
    std::vector<uint8_t>& tb = W.touched[s];
    std::vector<uint8_t>& fb = W.flowed[s];
    if (tb.empty()) tb.assign(size_t(1) << (kLocalBits - 3), 0);
    if (fb.empty()) fb.assign(size_t(1) << (kLocalBits - 3), 0);
    const int local = (((px & 15) * 16 + (pz & 15)) << 6) | y;
    uint8_t& t = tb[size_t(local >> 3)];
    uint8_t& f = fb[size_t(local >> 3)];
    const uint8_t b = uint8_t(1 << (local & 7));
    if (mode == 1) { if (!(t & b)) f |= b; t |= b; }
    else if (mode == 2) { t |= b; f &= uint8_t(~b); }
    else if (f & b) { f &= uint8_t(~b); t &= uint8_t(~b); }   // the land's own air again: no change
}
bool win_cell_edited(int px, int y, int pz) {
    const int s = win_slot(px, pz), local = (((px & 15) * 16 + (pz & 15)) << 6) | y;
    return W.res[s] && !W.touched[s].empty() && (W.touched[s][size_t(local >> 3)] >> (local & 7) & 1);
}
bool win_edited_cells(int s, std::vector<uint32_t>* out) {
    out->clear();
    if (s < 0 || s > 255 || !W.res[s] || W.touched[s].empty()) return false;
    const int px0 = (s >> 4) * 16, pz0 = (s & 15) * 16;
    for (int b = 0; b < (1 << (kLocalBits - 3)); ++b) {
        if (!W.touched[s][size_t(b)]) continue;
        for (int i = b * 8; i < b * 8 + 8; ++i) if (W.touched[s][size_t(b)] >> (i & 7) & 1) out->push_back(uint32_t(px0 + (i >> 10)) | uint32_t(pz0 + ((i >> 6) & 15)) << 8 | uint32_t(i & 63) << 16);
    }
    return !out->empty();
}

// ------------------------------------------------------------------ a land rule is running
bool land_mode() { return W.active; }
bool land_active(int64_t* x0, int64_t* z0) {
    if (!W.active) return false;
    *x0 = W.lcx * 16;
    *z0 = W.lcz * 16;
    return true;
}
int64_t land_rule_now() { return W.active ? W.lrule : 1; }
int64_t land_get(int64_t x, int64_t y, int64_t z) {
    if (fl_shr(x, 4) != W.lcx || fl_shr(z, 4) != W.lcz || y < 0) return -1;
    if (y >= mut().sy) return 0;
    const int v = mut().cells[cell_at_phys(int(x & 255), int(y), int(z & 255))];
    return is_air(v) ? 0 : v;
}
int64_t land_set(int64_t x, int64_t y, int64_t z, int64_t id, bool* bad) {
    if (y < 0 || y >= mut().sy) {
        *bad = true;
        return -1;
    }
    if (fl_shr(x, 4) != W.lcx || fl_shr(z, 4) != W.lcz) {   // another piece: dropped, so the order can never matter
        ++W.stray;
        return -1;
    }
    uint8_t& c = mut().cells[cell_at_phys(int(x & 255), int(y), int(z & 255))];
    const int old = is_air(c) ? 0 : c;
    c = id == 0 ? uint8_t(0x80) : uint8_t(id);
    return old;
}
int64_t land_fill(const int64_t lo[3], const int64_t hi[3], int id, int over, bool ball, int64_t bc[3], int64_t r, int64_t* units) {
    State& S = mut();
    const int64_t x0 = std::max(lo[0], W.lcx * 16), x1 = std::min(hi[0], W.lcx * 16 + 15);
    const int64_t z0 = std::max(lo[2], W.lcz * 16), z1 = std::min(hi[2], W.lcz * 16 + 15);
    const int64_t y0 = std::max<int64_t>(lo[1], 0), y1 = std::min<int64_t>(hi[1], S.sy - 1);
    if (lo[0] < W.lcx * 16 || hi[0] > W.lcx * 16 + 15 || lo[2] < W.lcz * 16 || hi[2] > W.lcz * 16 + 15) ++W.stray;
    *units = 1;
    if (x0 > x1 || z0 > z1 || y0 > y1) return 0;
    int64_t changed = 0, visited = 0;
    for (int64_t x = x0; x <= x1; ++x)
        for (int64_t z = z0; z <= z1; ++z) {
            uint8_t* c = S.cells + cell_at_phys(int(x & 255), 0, int(z & 255));
            for (int64_t y = y0; y <= y1; ++y) {
                if (ball) {
                    const int64_t dx = x - bc[0], dy = y - bc[1], dz = z - bc[2];
                    if (16 * (dx * dx + dy * dy + dz * dz) > r * r) continue;
                }
                ++visited;
                const int cur = c[y];
                if (over >= 0 && (over == 0 ? !is_air(cur) : cur != over)) continue;
                if (id == 0 ? is_air(cur) : cur == id) continue;
                c[y] = id == 0 ? uint8_t(0x80) : uint8_t(id);
                ++changed;
            }
        }
    *units = 1 + (x1 - x0 + 1) * (z1 - z0 + 1) + (visited >> 4);
    return changed;
}
int64_t land_strays() { return W.stray; }

// ------------------------------------------------------------------ the tick's work
namespace {
bool wanted(int64_t cx, int64_t cz, int64_t pcx, int64_t pcz) { return cx >= pcx - 8 && cx <= pcx + 7 && cz >= pcz - 8 && cz <= pcz + 7; }

int64_t gap(int64_t p, int64_t lo, int64_t hi) { return p < lo ? lo - p : (p > hi ? p - hi : 0); }   // from a block to a range of blocks
}  // namespace

int64_t land_pump(int64_t budget, LandRule rule, void* ctx, int* made) {
    State& S = mut();
    *made = 0;
    if (!S.cells || !S.endless || W.active) return 0;
    const int64_t pcx = piece_of_cam(S.cx), pcz = piece_of_cam(S.cz);
    const int64_t tv0 = now_ns();
    int nev = 0;
    for (int s = 0; s < 256; ++s)
        if (W.res[s] && !wanted(W.rcx[s], W.rcz[s], pcx, pcz)) { evict(s); ++nev; }
    const int64_t bx = fl_shr(S.cx, 8), bz = fl_shr(S.cz, 8);   // the camera's block
    int64_t spent = 0;
    uint64_t& rng = g_order_rng;
    if (g_vox_knob[3] >= 2 && rng == 0) rng = 0x9E3779B97F4A7C15ull * uint64_t(g_vox_knob[3]);
    while (spent < budget) {
        // the nearest missing wanted piece: by the largest gap on an axis, then the sum of squares, then the place (so the order is the same everywhere)
        int64_t bc = 0, bcx = 0, bcz = 0, bd2 = 0;
        int64_t nmiss = 0;
        bool have = false;
        for (int64_t cx = pcx - 8; cx <= pcx + 7; ++cx)
            for (int64_t cz = pcz - 8; cz <= pcz + 7; ++cz) {
                const int s = slot_of_piece(cx, cz);
                if (W.res[s] && W.rcx[s] == cx && W.rcz[s] == cz) continue;
                if (!reg_piece_ok(cx, cz)) continue;   // its region has not come yet: the land there is not made (and not shown) before
                const int64_t dx = gap(bx, cx * 16, cx * 16 + 15), dz = gap(bz, cz * 16, cz * 16 + 15);
                int64_t d = std::max(dx, dz), d2 = dx * dx + dz * dz;
                if (g_vox_knob[3] == 1) { d = -d; d2 = -d2; }   // the control: the farthest first
                ++nmiss;
                if (g_vox_knob[3] >= 2) {   // the control of the order: any piece (a coin for each, so the order is a shuffle)
                    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
                    if (!have || (rng >> 20) % uint64_t(nmiss) == 0) { have = true; bcx = cx; bcz = cz; }
                    continue;
                }
                if (!have || d < bc || (d == bc && d2 < bd2)) { have = true; bc = d; bd2 = d2; bcx = cx; bcz = cz; }
            }
        if (nmiss == 0) break;
        const int s = slot_of_piece(bcx, bcz);
        if (W.res[s]) evict(s);   // not wanted any more, but the loop above leaves nothing in the way; kept for safety
        int64_t lu = 0;
        bool ok = true;
        W.active = true;
        W.lcx = bcx;
        W.lcz = bcz;
        W.lslot = s;
        W.lrule = reg_rule_of_piece(bcx, bcz);
        W.stray = 0;
        const int64_t tr0 = now_ns();
        if (rule) ok = rule(ctx, bcx * 16, bcz * 16, &lu);
        W.active = false;
        const int64_t tr1 = now_ns();
        g_prof.ns[0] += tr1 - tr0; g_prof.worst_ns[0] = std::max(g_prof.worst_ns[0], tr1 - tr0);
        if (!ok) clear_cells(s);   // a rule that failed leaves an empty piece (the caller says so in the log)
        g_prof.rule_units += lu;
        spent += lu + finish(s, bcx, bcz);
        ++*made;
        ++g_prof.pieces;
        g_prof.worst_piece_ns = std::max(g_prof.worst_piece_ns, now_ns() - tr0);
    }
    return spent;
}

// ------------------------------------------------------------------ the tick's work, in stages
// What a piece costs, in the units of a land rule (about 7 ns each on the handheld; measured with tools vox_walk_bench): the console's own parts count as much as they take.
namespace {
constexpr int64_t kCostEvict = 20000, kCostEvictVisit = 60, kCostCells = 13000, kCostLight = 30000, kCostLightVisit = 75;
int64_t g_step_worst_ns = 0;
inline void learn(int st, int64_t u) { W.est[st] += (u - W.est[st]) / 5; }   // (a stage is not begun when it would pass the budget)
}
// land_pump, a stage at a time: a piece is made in four (it leaves its slot, the land rule runs, the cells and heights, the light), and a call stops
// after the stage that spends the budget, the next call goes on. A piece that is not whole is not ready (ready_radius_at), and what is made is the same as
// land_pump makes, whatever the budget. At least one stage is run when a piece is missing. Pieces are forgotten one at a time as their slots are needed.
int64_t land_step(int64_t budget, LandRule rule, void* ctx, int* made) {
    State& S = mut();
    *made = 0;
    if (!S.cells || !S.endless || W.active) return 0;
    if (!lit()) {   // a change too big for a repair (or a new look of a lamp): the window is lit again, a slice a tick. A cart that draws with vox_draw does that there; one drawn by a shader has nobody else for it
        int64_t u = 0;
        relight(&u);
        return u;
    }
    const int64_t pcx = piece_of_cam(S.cx), pcz = piece_of_cam(S.cz);
    const int64_t bx = fl_shr(S.cx, 8), bz = fl_shr(S.cz, 8);
    // what a tick did not use (or went over) is carried to the next one, so that a stage that does not fit does not waste the tick: the mean is the budget, the most a tick spends is the budget and the carry
    const int64_t ts0 = now_ns();
    const int64_t total = budget + W.carry;
    int64_t spent = 0;
    int stages = 0;
    budget = total;
    while (spent < budget || stages == 0) {
        Win::Job& J = W.job;
        if (!J.on) {
            int64_t bc = 0, bd2 = 0, nmiss = 0;
            bool have = false;
            uint64_t& rng = g_order_rng;
            if (g_vox_knob[3] >= 2 && rng == 0) rng = 0x9E3779B97F4A7C15ull * uint64_t(g_vox_knob[3]);
            for (int64_t cx = pcx - 8; cx <= pcx + 7; ++cx)
                for (int64_t cz = pcz - 8; cz <= pcz + 7; ++cz) {
                    const int s = slot_of_piece(cx, cz);
                    if (W.res[s] && W.rcx[s] == cx && W.rcz[s] == cz && !W.busy[s]) continue;
                    if (!reg_piece_ok(cx, cz)) continue;
                    const int64_t dx = gap(bx, cx * 16, cx * 16 + 15), dz = gap(bz, cz * 16, cz * 16 + 15);
                    int64_t d = std::max(dx, dz), d2 = dx * dx + dz * dz;
                    if (g_vox_knob[3] == 1) { d = -d; d2 = -d2; }   // the controls of the order (tests): the farthest first, any piece
                    ++nmiss;
                    if (g_vox_knob[3] >= 2) {
                        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
                        if (!have || (rng >> 20) % uint64_t(nmiss) == 0) { have = true; J.cx = cx; J.cz = cz; }
                        continue;
                    }
                    if (!have || d < bc || (d == bc && d2 < bd2)) { have = true; bc = d; bd2 = d2; J.cx = cx; J.cz = cz; }
                }
            if (!have) break;
            J.on = true; J.lit_started = false; J.s = slot_of_piece(J.cx, J.cz); J.stage = 0;
        }
        // the piece the camera has left behind while this one was being made: start again with the nearest
        if (J.stage == 0 && !(J.cx >= pcx - 8 && J.cx <= pcx + 7 && J.cz >= pcz - 8 && J.cz <= pcz + 7)) { J.on = false; continue; }
        if (stages > 0 && (J.stage == 3 || J.stage == 5 ? budget - spent < 20000 : double(spent) + double(W.est[J.stage]) * 1.4 > double(budget))) break;   // it would pass the budget: the next call
        const int s = J.s;
        ++stages;
        switch (J.stage) {
        case 0: {   // the piece in the slot goes (its cells and the player's changes now; its light is taken away in slices, stage 5)
            const int64_t t0 = now_ns();
            if (W.res[s]) {
                evict(s, &J.seeds);
                spent += kCostEvict;
                J.stage = 5; J.lit_started = false;
                g_prof.ns[3] += now_ns() - t0;
            } else { spent += 100; J.stage = 1; }
            break;
        }
        case 5: {
            const bool first = !J.lit_started;
            J.lit_started = true;
            const int64_t t0 = now_ns();
            int64_t used = 0;
            const bool done = light_piece_remove_run(J.seeds, first, std::max<int64_t>(200, std::max<int64_t>(budget - spent, 20000) / kCostEvictVisit), &used);
            spent += kCostEvictVisit * used;
            g_prof.ev_visits += used;
            if (done) { light_piece_drop(J.seeds); J.seeds = nullptr; touch_piece(s); W.busy[s] = false; J.stage = 1; J.lit_started = false; ++g_prof.evicted; }
            const int64_t t1 = now_ns();
            g_prof.ns[3] += t1 - t0; g_prof.evict_worst = std::max(g_prof.evict_worst, t1 - t0);
            break;
        }
        case 1: {
            int64_t lu = 0;
            bool ok = true;
            W.active = true; W.lcx = J.cx; W.lcz = J.cz; W.lslot = s; W.lrule = reg_rule_of_piece(J.cx, J.cz); W.stray = 0;
            const int64_t tr0 = now_ns();
            if (rule) ok = rule(ctx, J.cx * 16, J.cz * 16, &lu);
            W.active = false;
            const int64_t tr1 = now_ns();
            g_prof.ns[0] += tr1 - tr0; g_prof.worst_ns[0] = std::max(g_prof.worst_ns[0], tr1 - tr0);
            if (!ok) clear_cells(s);
            g_prof.rule_units += lu;
            lu = lu / 2;   // a rule's units are charged at half: its natives (hills, hash) take about 3.5 ns a unit on the handheld, the console's own work about 7
            learn(1, lu);
            spent += lu; J.stage = 2;
            break;
        }
        case 2:
            W.busy[s] = true;
            { const int64_t u = finish_cells(s, J.cx, J.cz) + kCostCells; learn(2, u); spent += u; }
            J.stage = 3;
            break;
        default: {   // the light, in slices of the budget that is left
            const bool first = !J.lit_started;
            J.lit_started = true;
            const int64_t remain = std::max<int64_t>(budget - spent, 20000) - (first ? kCostLight : 0);
            int64_t used = 0;
            const int64_t t1 = now_ns();
            const bool done = light_piece_run(s, first, std::max<int64_t>(200, remain / kCostLightVisit), &used);
            const int64_t u = (first ? kCostLight : 0) + kCostLightVisit * used;
            g_prof.add_visits += used;
            spent += u;
            if (done) {
                touch_piece(s);
                W.busy[s] = false;
                piece_ready(s, J.cx, J.cz);
                flow_piece_in(s);
                J.on = false;
                ++*made; ++g_prof.pieces;
                learn(3, std::max<int64_t>(u, W.est[3] / 2) );
            }
            const int64_t t2 = now_ns();
            g_prof.ns[2] += t2 - t1; g_prof.worst_ns[2] = std::max(g_prof.worst_ns[2], t2 - t1);
            break;
        }
        }
    }
    W.carry = std::max<int64_t>(-25000, std::min<int64_t>(25000, total - spent));
    g_prof.spent += spent;
    g_step_worst_ns = std::max(g_step_worst_ns, now_ns() - ts0);
    return spent;
}
int64_t land_step_worst_ns_take() { const int64_t v = g_step_worst_ns; g_step_worst_ns = 0; return v; }
bool land_busy() { return W.job.on; }
const Prof& prof() { for (int i = 0; i < 4; ++i) g_prof.est[i] = double(W.est[i]); return g_prof; }
void prof_reset() { g_prof = Prof(); }

int64_t ready_radius_at(int64_t cam_x, int64_t cam_z, uint32_t gen) {
    State& S = mut();
    if (!S.cells || !S.endless) return 0;
    if (!lit()) return 0;   // a relight is going on: nothing is complete
    const int64_t bx = fl_shr(cam_x, 8), bz = fl_shr(cam_z, 8);
    const int64_t pcx = piece_of_cam(cam_x), pcz = piece_of_cam(cam_z);
    int64_t best = int64_t(1) << 20;
    for (int64_t cx = pcx - 9; cx <= pcx + 8; ++cx)
        for (int64_t cz = pcz - 9; cz <= pcz + 8; ++cz) {
            const int s = slot_of_piece(cx, cz);
            if (wanted(cx, cz, pcx, pcz) && W.res[s] && !W.busy[s] && W.rcx[s] == cx && W.rcz[s] == cz && (gen == 0 || W.stamp[s] <= gen)) continue;
            const int64_t d = std::max(gap(bx, cx * 16, cx * 16 + 15), gap(bz, cz * 16, cz * 16 + 15));
            if (d < best) best = d;
        }
    // the cells inside are made, and lit with what is there; only the light of the last 14 blocks of the radius can still gain from a piece to come
    return best;
}
int64_t ready_radius(int64_t* units) {
    *units = 1;
    State& S = mut();
    if (!S.cells || !S.endless) return 0;
    *units = 1 + 324 / 8;
    if (wake_pending() > 0) return 0;   // things of the pieces are still to be woken (@wake runs for at most 256 a tick): the world is not ready
    return ready_radius_at(S.cx, S.cz, 0);
}

}  // namespace ember::console::vox
