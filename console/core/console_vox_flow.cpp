// console_vox_flow.cpp - see console_vox_flow.hpp. Whole numbers only; the plain model it must agree with is in docs/planning/plan_FLOW.md and in vox_flow_test.
//
// A wave (every `period` ticks a liquid): the cells of the list are looked at (sorted, each once), all of them against the state before the wave, at most kFlowTickLooks a tick; then the hollows
// of the wet ones are measured; then the hollows that fill or sink take a step. Every write goes on the list again with its neighbours, so a list that is empty means a state that rests.
#include "console_vox_flow.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"

namespace ember::console::vox {

int g_flow_knob[6];
extern uint8_t g_map[];
extern uint32_t g_map_stamp[];

namespace {

enum Role : uint8_t { kWall, kFree, kWash, kRun, kSrc, kUnknown };
constexpr int kFull = 64, kLook = 4, kNone = 99;
constexpr size_t kListMost = 8192, kJobsMost = 24;
constexpr uint8_t kNoRun[4] = {0, 0, 255, 0};   // a texel that says nothing: what a map is made with
constexpr int kDX[6] = {1, -1, 0, 0, 0, 0}, kDZ[6] = {0, 0, 1, -1, 0, 0}, kDY[6] = {0, 0, 0, 0, -1, 1};

struct Job { bool down = false; int h = 0; int64_t acc = 0; std::vector<uint32_t> cells; uint32_t asker = 0; int64_t wave = 0; };   // wave: the last one in which something asked for it
struct Kind {
    bool on = false;
    int src = 0, run = 0, cost = 8, chan = 1, period = 12, fill = 512, meets = 0, makes = 0, pond = 0;
    bool tell = false;     // every place it comes to is told (flow_next), not only what it washes away
    std::vector<uint32_t> next, cur, wetlist;   // wetlist: the cells of this wave whose hollows are to be measured
    size_t at = 0, wat = 0;
    int stage = 0;
    int64_t wave = 0;
    std::unordered_map<uint32_t, Job> jobs;
    std::vector<std::vector<uint32_t>> dry;   // hollows(): layers to sink, layers to rise (in order: what is written, and told, is the same on every machine)
    std::map<uint32_t, std::pair<std::vector<uint32_t>, uint32_t>> up;
    std::vector<uint32_t> leaks;   // the land's own sources that something runs away from
    size_t lat = 0;
};
Kind K[kFlowKinds];
uint8_t g_role[kFlowKinds][256];
bool g_any = false, g_self = false;          // g_self: the writes are the flow's own
int64_t g_now = 0;
uint8_t g_has[256];                          // the piece (16 x 16 columns) may hold running liquid
uint8_t g_scan[256];                         // its cells have to be looked through (the list was full)
int g_scan_at[256];                          // the column the look through has come to
std::unordered_map<uint32_t, uint8_t> g_h;   // the height shown of cells whose hollow rises or sinks
std::vector<uint32_t> g_cols;                // columns whose rows of the map have to be made again
struct Bx { int x0, y0, z0, x1, y1, z1; };
std::vector<Bx> g_boxes;                     // what the cart wrote since the last flow_tick: boxes, single cells
std::vector<uint32_t> g_notes;
struct Ev { int64_t place; uint8_t was; };
std::vector<Ev> g_ev;
size_t g_ev_at = 0;
int g_was = 0;
FlowStat g_st;

inline int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline uint32_t pk(int x, int y, int z) { return uint32_t(y) << 16 | uint32_t(x) << 8 | uint32_t(z); }   // (sorted: the lowest first)
inline int X(uint32_t p) { return int((p >> 8) & 255); }
inline int Y(uint32_t p) { return int(p >> 16); }
inline int Z(uint32_t p) { return int(p & 255); }
inline int64_t at(uint32_t p) { const State& S = mut(); return (int64_t(X(p)) * S.sz + Z(p)) * S.sy + Y(p); }
inline int slot16(int x, int z) { return (x >> 4) << 4 | (z >> 4); }

void make_roles() {
    const State& S = mut();
    for (int k = 0; k < kFlowKinds; ++k)
        for (int id = 0; id < 256; ++id) {
            if (id >= 128) { g_role[k][id] = kFree; continue; }
            uint8_t r = kWall;
            if (id != 0 && S.blk[id].set && flags_cross(S.blk[id].flags)) r = kWash;   // a plant is washed away
            if (K[k].on && id != 0 && id == K[k].run) r = kRun;
            if (K[k].on && id != 0 && id == K[k].src) r = kSrc;
            g_role[k][id] = r;
        }
}
// the neighbour over side d: true and *q; false: *q is 0 for a wall, 1 for land that is not here
inline bool step(uint32_t p, int d, uint32_t* q) {
    const State& S = mut();
    int x = X(p) + kDX[d], y = Y(p) + kDY[d], z = Z(p) + kDZ[d];
    *q = 0;
    if (y < 0 || y >= S.sy) return false;
    if (S.endless) {
        if (d < 4) {
            const int nb = g_win_nbr[slot16(X(p), Z(p))];
            const bool cross = d == 0 ? (X(p) & 15) == 15 : d == 1 ? (X(p) & 15) == 0 : d == 2 ? (Z(p) & 15) == 15 : (Z(p) & 15) == 0;
            if (cross && !(nb & (1 << d))) { *q = g_flow_knob[4] ? 0 : 1; return false; }
            x &= 255; z &= 255;
        }
    } else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return false;
    *q = pk(x, y, z);
    return true;
}
inline int role(int k, uint32_t p) { return g_role[k][mut().cells[at(p)]]; }
inline int nrole(int k, uint32_t p, int d, uint32_t* q) { if (!step(p, d, q)) return *q == 1 ? kUnknown : kWall; return role(k, *q); }
inline int val(uint32_t p) { return mut().xl[at(p)] & 127; }
inline bool pool(uint32_t p) { return (mut().xl[at(p)] & 128) != 0; }
inline bool isfree(int r) { return r == kFree || r == kWash || r == kRun; }

// may the liquid in p (role r) go sideways?
bool rests(int k, uint32_t p, int r) {
    uint32_t b;
    const int rb = nrole(k, p, 4, &b);
    return rb == kWall || (rb == kRun && pool(b)) || (r == kSrc && rb == kSrc);
}
int cost(int k, uint32_t p) {
    int n = 0;
    uint32_t q;
    for (int d = 0; d < 4; ++d) n += nrole(k, p, d, &q) != kWall;
    return !K[k].chan ? K[k].cost : n <= 2 ? K[k].chan : n == 3 ? K[k].cost >> 1 : K[k].cost;   // the more banks, the farther it goes
}
// the sides the liquid in n goes to (a mask): toward the nearest places where it can fall within kLook steps, all of them up to the nearest that is not full; to every free side where there is none
int ways(int k, uint32_t n) {
    ++g_st.ways;
    static uint32_t seen_at[16][16];
    static uint8_t seen[16][16];
    static uint32_t gen = 0;
    ++gen;
    struct Q { uint32_t p; uint8_t m; };
    Q ring[2][64];
    int cnt = 0, free = 0, a[4] = {kNone, kNone, kNone, kNone}, u = kNone;
    auto mark = [&](uint32_t p) -> uint8_t& { uint32_t& g = seen_at[X(p) & 15][Z(p) & 15]; uint8_t& s = seen[X(p) & 15][Z(p) & 15]; if (g != gen) { g = gen; s = 0; } return s; };
    mark(n) = 15;
    for (int d = 0; d < 4; ++d) {
        uint32_t q;
        if (!isfree(nrole(k, n, d, &q))) continue;
        free |= 1 << d;
        mark(q) |= uint8_t(1 << d);
        ring[0][cnt++] = Q{q, uint8_t(1 << d)};
    }
    for (int s = 1; s <= kLook && cnt > 0; ++s) {
        Q* r = ring[(s - 1) & 1];
        Q* w = ring[s & 1];
        int nw = 0;
        for (int i = 0; i < cnt; ++i) {
            uint32_t b;
            const int rb = nrole(k, r[i].p, 4, &b);
            if (rb != kWall && rb != kUnknown) {
                for (int d = 0; d < 4; ++d) if ((r[i].m >> d & 1) && a[d] > s) a[d] = s;
                if (!(rb == kRun && pool(b))) { u = std::min(u, s); continue; }
            }
            for (int e = 0; e < 4; ++e) {
                uint32_t q;
                if (!isfree(nrole(k, r[i].p, e, &q))) continue;
                uint8_t& m = mark(q);
                const uint8_t add = uint8_t(r[i].m & ~m);
                if (!add) continue;
                m |= add;
                int j = 0;
                while (j < nw && w[j].p != q) ++j;
                if (j < nw) w[j].m |= add; else if (nw < 64) w[nw++] = Q{q, add};
            }
        }
        if (u != kNone) break;
        cnt = nw;
    }
    if (u == kNone) return free;
    int m = 0;
    for (int d = 0; d < 4; ++d) if (a[d] <= u) m |= 1 << d;
    return m;
}
struct WayMemo { uint32_t p = ~0u; int64_t wave = -1; int m = 0; };
constexpr int kMemo = 1024;
WayMemo g_memo[kFlowKinds][kMemo];
int64_t g_epoch = 0;   // raised whenever a block or a full hollow may have changed
bool g_ground = true;  // a block may have changed (not only what is full): which cells have a way out has to be found again
int ways_memo(int k, uint32_t n) {
    WayMemo& w = g_memo[k][(n * 2654435761u) >> 22];
    if (w.p != n || w.wave != g_epoch) { w.p = n; w.wave = g_epoch; w.m = ways(k, n); }
    return w.m;
}
// what runs into the cell; *unk: a side of it is land that is not here
int flow_value(int k, uint32_t p, bool* unk) {
    uint32_t q;
    const int up = nrole(k, p, 5, &q);
    *unk = false;
    if (up == kSrc || (up == kRun && val(q) > 0)) return kFull;
    int best = 0;
    const int c = cost(k, p);
    for (int d = 0; d < 4; ++d) {
        const int r = nrole(k, p, d, &q);
        if (r == kUnknown) *unk = true;
        const int v = r == kSrc ? kFull : r == kRun ? val(q) : 0;
        if (v - c <= best || !rests(k, q, r)) continue;
        if (ways_memo(k, q) >> (d ^ 1) & 1) best = v - c;
    }
    return best;
}

// a set of cells that is empty again at no cost; at most half of its places are used, then it takes no more (whoever asks has a limit of his own far below)
struct Hash {
    static constexpr uint32_t kSize = 16384;
    std::vector<uint32_t> k, g;
    uint32_t gen = 0;
    size_t n = 0;
    void clear() { if (k.empty()) { k.assign(kSize, 0); g.assign(kSize, 0); } ++gen; n = 0; }
    static uint32_t at(uint32_t v) { return (v * 2654435761u) >> 18; }
    bool put(uint32_t v) { uint32_t h = at(v); while (g[h] == gen) { if (k[h] == v) return false; h = (h + 1) & (kSize - 1); } if (n >= kSize / 2) return false; g[h] = gen; k[h] = v; ++n; return true; }
    bool has(uint32_t v) const { if (k.empty()) return false; uint32_t h = at(v); while (g[h] == gen) { if (k[h] == v) return true; h = (h + 1) & (kSize - 1); } return false; }
};
Hash g_ring;   // ring, full_changed

// ---- lists ----
void mark_piece(int s) { g_scan[s] = g_scan_at[s] > 0 ? 2 : 1; }
void look(int k, uint32_t p) {   // a free cell matters only when something wet is beside or over it
    Kind& L = K[k];
    const int r = role(k, p);
    if (!isfree(r)) return;
    if (r != kRun) {
        bool wet = false;
        uint32_t q;
        for (int d = 0; d < 6 && !wet; ++d) { if (d == 4) continue; const int rn = nrole(k, p, d, &q); wet = rn == kSrc || rn == kRun; }
        if (!wet) return;
    }
    const size_t most = g_flow_knob[0] ? size_t(g_flow_knob[0]) : kListMost;
    if (L.next.size() >= most) {
        std::sort(L.next.begin(), L.next.end());
        L.next.erase(std::unique(L.next.begin(), L.next.end()), L.next.end());
        if (L.next.size() >= most * 3 / 4) { mark_piece(slot16(X(p), Z(p))); ++g_st.dropped; return; }   // full: the piece is looked through when there is room (nothing is lost)
    }
    L.next.push_back(p);
}
void around(int k, uint32_t p) {
    look(k, p);
    uint32_t q;
    for (int d = 0; d < 6; ++d) if (step(p, d, &q)) look(k, q);
}
// cells within R steps on the layer of p: what gives there may give another way now
void ring(int k, std::vector<uint32_t> r, int R) {
    if (g_flow_knob[1]) return;
    std::vector<uint32_t> n;
    g_ring.clear();
    for (const uint32_t c : r) g_ring.put(c);
    for (int s = 0; s <= R && !r.empty(); ++s) {
        n.clear();
        for (const uint32_t c : r) {
            look(k, c);
            for (int d = 0; d < 4; ++d) { uint32_t q; const int rq = nrole(k, c, d, &q); if (rq != kWall && rq != kUnknown && g_ring.put(q)) n.push_back(q); }
        }
        r.swap(n);
    }
}
bool running_near(int x, int z) {
    if (!mut().endless) {
        for (int a = std::max(0, (x >> 4) - 2); a <= std::min(15, (x >> 4) + 2); ++a) for (int b = std::max(0, (z >> 4) - 2); b <= std::min(15, (z >> 4) + 2); ++b) if (g_has[a << 4 | b]) return true;
        return false;
    }
    for (int a = -2; a <= 2; ++a) for (int b = -2; b <= 2; ++b) if (g_has[(((x >> 4) + a) & 15) << 4 | (((z >> 4) + b) & 15)]) return true;
    return false;
}

void col_dirty(uint32_t p) {
    const int x = X(p), z = Z(p);
    g_cols.push_back(uint32_t(x << 8 | z));
    uint32_t q;
    for (int d = 0; d < 4; ++d) if (step(p, d, &q)) g_cols.push_back(uint32_t(X(q) << 8 | Z(q)));
}
void event(uint32_t p, int was) {
    if (g_ev.size() - g_ev_at >= 256) ++g_ev_at;
    int64_t place = int64_t(X(p)) | int64_t(Y(p)) << 8 | int64_t(Z(p)) << 16;
    if (mut().endless) { int64_t cx, cz; if (!win_piece_at(slot16(X(p), Z(p)), &cx, &cz)) return; place = wide_place(cx * 16 + (X(p) & 15), Y(p), cz * 16 + (Z(p) & 15)); }
    if (g_ev_at > 512) { g_ev.erase(g_ev.begin(), g_ev.begin() + long(g_ev_at)); g_ev_at = 0; }
    g_ev.push_back(Ev{place, uint8_t(was)});
}

// ---- writes ----
bool g_live[kFlowKinds];   // the liquid has run somewhere in this world
struct Wr { uint32_t p; uint8_t id; };   // id 0: dry again
std::vector<Wr> g_wr;
std::vector<ManyCell> g_mc;
// writes the cells of g_wr raw, repairs the light of all of them at once
void apply() {
    if (g_wr.empty()) return;
    State& S = mut();
    g_mc.clear();
    g_self = true;
    for (const Wr& w : g_wr) {
        const int64_t i = at(w.p);
        const int x = X(w.p), y = Y(w.p), z = Z(w.p), cur = S.cells[i];
        const bool was_open = S.xl_on && !(cur & 0x80) && cur != 0 && S.blk[cur].open;
        g_mc.push_back(ManyCell{uint8_t(x), uint8_t(y), uint8_t(z), was_open ? uint8_t(S.xl[i] | 0x80) : uint8_t(cur)});
        const bool flows = w.id == 0 || flow_run_id(w.id);
        if (was_open) S.xl[i] = 0;
        S.cells[i] = w.id == 0 ? uint8_t(0x80) : w.id;
        if (w.id == 0) S.xl[i] = 0;
        touch_ptr(&S.cells[i]);
        if (S.endless) win_flow_note(x, y, z, w.id == 0 ? 3 : !flows ? 2 : is_air(cur) ? 1 : flow_run_id(cur) ? 0 : 2);
        else note_change(x, y, z);
        const int64_t col = int64_t(x) * S.sz + z;
        const int h = S.top[col];
        if (w.id != 0 && !flows) { if (y + 1 > h) S.top[col] = uint8_t(y + 1); }
        else if (y + 1 == h) { int64_t sc = 0; S.top[col] = uint8_t(rescan_col(col, y, &sc)); }
        light_recover(col);
        col_dirty(w.p);
        if (flows && w.id) { g_has[slot16(x, z)] = 1; g_live[K[1].on && w.id == K[1].run] = true; }
        ++g_st.wrote;
    }
    if (g_live[0] && g_live[1]) { g_ground = true; ++g_epoch; }   // (each liquid is a wall to the other)
    const int64_t t0 = now_ns();
    int64_t u = 0;
    light_change_many(g_mc, &u);
    g_st.light_ns += now_ns() - t0;
    g_self = false;
    g_wr.clear();
}
void set_val(uint32_t p, int v, bool full) {
    State& S = mut();
    const uint8_t b = uint8_t(v | (full ? 128 : 0));
    uint8_t& x = S.xl[at(p)];
    if (x == b) return;
    x = b;
    ++g_st.levels;
    col_dirty(p);
    if (S.endless) win_flow_note(X(p), Y(p), Z(p), 0); else note_change(X(p), Y(p), Z(p));
}

// ---- hollows ----
struct Basin { std::vector<uint32_t> c; };
Hash g_seen, g_open[kFlowKinds], g_dones[kFlowKinds], g_helds[kFlowKinds], g_got;   // g_open: cells known to have a way out, until a block changes (blocks alone decide it)
// the cells on the layer one began on hang together: what is true of one of them is true of all
void layer_open(int k, const std::vector<uint32_t>& c, int y) { for (const uint32_t e : c) if (Y(e) == y) g_open[k].put(e); }
// every cell the liquid in p could come to, sideways and down; false: more than `fill`, or land that is not here (*unk)
bool basin(int k, uint32_t p, std::vector<uint32_t>& out, bool* unk) {
    out.clear();
    *unk = false;
    if (g_open[k].has(p)) return false;
    g_seen.clear();
    g_seen.put(p);
    out.push_back(p);
    const size_t most = size_t(K[k].fill);
    for (size_t h = 0; h < out.size(); ++h) {
        const uint32_t c = out[h];
        ++g_st.basin;
        for (int d = 0; d < 5; ++d) {
            uint32_t e;
            const int r = nrole(k, c, d, &e);
            if (r == kUnknown) { *unk = true; return false; }
            if (!isfree(r)) continue;
            if (g_open[k].has(e)) { layer_open(k, out, Y(p)); return false; }
            if (g_seen.put(e)) out.push_back(e);
        }
        if (out.size() > most) { layer_open(k, out, Y(p)); return false; }
    }
    return true;
}
void layer(int k, uint32_t p, std::vector<uint32_t>& out) {   // (inside a basin, so it ends)
    g_seen.clear();
    g_seen.put(p);
    out.assign(1, p);
    for (size_t h = 0; h < out.size() && out.size() < 2048; ++h)
        for (int d = 0; d < 4; ++d) { uint32_t e; if (isfree(nrole(k, out[h], d, &e)) && g_seen.put(e)) out.push_back(e); }
}
void full_changed(int k, const std::vector<uint32_t>& cells) {   // a hollow became full or stopped being it: what runs over it may go other ways
    ++g_epoch;
    for (const uint32_t c : cells) around(k, c);
    for (const uint32_t c : cells) { uint32_t u; if (step(c, 5, &u)) { look(k, u); for (int d = 0; d < 4; ++d) { uint32_t q; if (step(u, d, &q)) look(k, q); } } }
    uint32_t u;   // running liquid within reach of the hollow's rim on the layer over it
    std::vector<uint32_t> r, n; g_ring.clear();
    for (const uint32_t c : cells) if (step(c, 5, &u) && isfree(role(k, u)) && g_ring.put(u)) r.push_back(u);
    for (int s = 0; s <= kLook + 1 && !r.empty(); ++s) { n.clear(); for (const uint32_t c : r) { look(k, c); for (int d = 0; d < 4; ++d) { uint32_t q; if (isfree(nrole(k, c, d, &q)) && g_ring.put(q)) n.push_back(q); } } r.swap(n); }
}
void fresh_ground() { if (g_ground || g_open[0].n > Hash::kSize / 2 - 2048 || g_open[1].n > Hash::kSize / 2 - 2048) { g_open[0].clear(); g_open[1].clear(); g_ground = false; } }
// A hollow may have grown past its limit by what was dug at `near`, and the layers over the place, which are the ones that sink then, need not touch it: up through what is full, one look a layer
void full_over(int k, const std::vector<uint32_t>& near) {
    if (!K[k].fill || g_flow_knob[2]) return;
    g_ring.clear();
    std::vector<uint32_t> q;
    for (const uint32_t c : near) if (role(k, c) == kRun && pool(c) && g_ring.put(c)) { q.push_back(c); look(k, c); }
    for (size_t h = 0; h < q.size(); ++h) {
        if (h > 4 * size_t(kFlowTickBasin)) { mark_piece(slot16(X(q[h]), Z(q[h]))); return; }
        for (int d = 0; d < 6; ++d) {
            uint32_t e;
            if (d == 4 || nrole(k, q[h], d, &e) != kRun || !pool(e) || !g_ring.put(e)) continue;
            q.push_back(e);
            if (d == 5) look(k, e);
        }
    }
}
// A block has changed at `near`: a hollow may be closed now, of which something wet knows nothing yet. From the free cells beside the change: what is a hollow, what runs in it is looked at, and
// the same for what lies over it, as high as the hollows go
Hash g_upd;
void hollows_near(int k, std::vector<uint32_t> near) {
    if (!K[k].fill || g_flow_knob[2]) return;
    fresh_ground();
    g_upd.clear();
    const int64_t b0 = g_st.basin;
    std::vector<uint32_t> B;
    for (size_t h = 0; h < near.size(); ++h) {
        const uint32_t p = near[h];
        if (g_st.basin - b0 > kFlowTickBasin) { for (; h < near.size(); ++h) mark_piece(slot16(X(near[h]), Z(near[h]))); break; }
        bool unk;
        if (g_upd.has(p) || !isfree(role(k, p)) || !basin(k, p, B, &unk)) continue;
        for (const uint32_t c : B) {
            if (!g_upd.put(c)) continue;
            if (role(k, c) == kRun) look(k, c);
            uint32_t u;
            if (step(c, 5, &u) && !g_upd.has(u) && isfree(role(k, u))) near.push_back(u);
        }
    }
}
int amount_of(uint32_t p) {
    const auto it = g_h.find(p);
    const int v = val(p), own = pool(p) || v == kFull ? 8 : (v + 7) >> 3;
    return it == g_h.end() ? own : std::max<int>(own, it->second);
}
void end_job(int k, uint32_t key) {   // another one takes its place: its cells stand as the rule has them
    const auto it = K[k].jobs.find(key);
    if (it == K[k].jobs.end()) return;
    const std::vector<uint32_t> c = std::move(it->second.cells);
    K[k].jobs.erase(it);
    for (const uint32_t e : c) { g_h.erase(e); col_dirty(e); if (role(k, e) == kRun) look(k, e); }
}
void sink(int k, const std::vector<uint32_t>& cells) {
    std::vector<uint32_t> was;
    for (const uint32_t c : cells) if (role(k, c) == kRun && pool(c)) { set_val(c, val(c), false); was.push_back(c); }
    if (was.empty()) return;
    if (K[k].jobs.size() < kJobsMost) { uint32_t key = was[0]; for (const uint32_t c : was) { key = std::min(key, c); g_h[c] = 7; } end_job(k, key); for (const uint32_t c : was) g_h[c] = 7; Job& J = K[k].jobs[key]; J.down = true; J.h = 7; J.cells = was; J.asker = was[0]; }
    full_changed(k, was);
}

// ---- a wave ----
void looks(int k, size_t n) {
    Kind& L = K[k];
    struct N { uint32_t p; int v; bool unk; };
    static std::vector<N> nv;
    nv.clear();
    const size_t end = std::min(L.cur.size(), L.at + n);
    int lamps = emit_of(L.run) ? kFlowTickLamps : 1 << 30;   // a liquid that gives light repairs light at every cell it comes to or leaves (about 0.6 ms on the handheld): a few a tick
    for (; L.at < end && lamps > 0; ++L.at) {
        const uint32_t p = L.cur[L.at];
        if (!isfree(role(k, p))) continue;
        bool unk;
        const int v = flow_value(k, p, &unk);
        nv.push_back(N{p, v, unk});
        if ((v > 0) != (role(k, p) == kRun)) --lamps;
        ++g_st.looks;
    }
    const State& S = mut();
    static std::vector<uint32_t> ch;
    ch.clear();
    const int o = k ^ 1;
    for (const N& e : nv) {
        const int64_t i = at(e.p);
        const int id = S.cells[i];
        const bool run = g_role[k][id] == kRun;
        int v = e.v;
        if (run && e.unk && v < val(e.p)) v = val(e.p);   // land beside it is not here: it does not run dry before one can see why
        if (L.meets && (v > 0 || (run && val(e.p) > 0))) {   // the other liquid beside it: a block
            uint32_t q; bool hit = false;
            for (int d = 0; d < 6 && !hit; ++d) { const int r = nrole(o, e.p, d, &q); hit = r == kSrc || r == kRun; }
            if (hit) { g_wr.push_back(Wr{e.p, uint8_t(L.makes)}); event(e.p, L.run); ch.push_back(e.p); continue; }
        }
        if (run && v == val(e.p)) { if (v == 0 && !pool(e.p) && !g_h.count(e.p)) { g_wr.push_back(Wr{e.p, 0}); ch.push_back(e.p); } else if (v || pool(e.p)) L.wetlist.push_back(e.p); continue; }
        if (!run && v == 0) continue;
        if (!run) { if (g_role[k][id] == kWash) event(e.p, id); else if (L.tell) event(e.p, 0); g_wr.push_back(Wr{e.p, uint8_t(L.run)}); ++g_st.wet; }
        ch.push_back(e.p);
        if (v == 0 && !pool(e.p) && !g_h.count(e.p)) { g_wr.push_back(Wr{e.p, 0}); continue; }
        set_val(e.p, v, run && pool(e.p));
        L.wetlist.push_back(e.p);
        if (!run && K[o].on && K[o].meets) {   // the other one is what sets
            uint32_t q;
            for (int d = 0; d < 6; ++d) { const int r = nrole(o, e.p, d, &q); if (r == kSrc || r == kRun) { g_wr.push_back(Wr{q, uint8_t(K[o].makes)}); event(q, r == kSrc ? K[o].src : K[o].run); ch.push_back(q); ++g_epoch; } }
        }
    }
    if (L.pond && S.endless) for (const N& e : nv) {   // a source of the land that gives: its pond may be a small one, that runs out
        if (e.v <= 0 || L.leaks.size() >= 64) continue;
        for (int d = 0; d < 6; ++d) {
            if (d == 4) continue;
            uint32_t q;
            if (nrole(k, e.p, d, &q) != kSrc || win_cell_edited(X(q), Y(q), Z(q)) || (d < 4 && (!rests(k, q, kSrc) || !(ways_memo(k, q) >> (d ^ 1) & 1)))) continue;
            if (std::find(L.leaks.begin(), L.leaks.end(), q) == L.leaks.end()) L.leaks.push_back(q);
            break;
        }
    }
    bool solid = false;
    for (const Wr& w : g_wr) solid = solid || (w.id && !flow_run_id(w.id));
    apply();
    if (solid) { ++g_epoch; g_ground = true; }
    for (const uint32_t c : ch) { around(k, c); if (solid && K[o].on) around(o, c); }
    if (solid) for (int j = 0; j < kFlowKinds; ++j) if (K[j].on) { std::vector<uint32_t> g = ch; uint32_t u; for (const uint32_t c : ch) if (step(c, 5, &u)) g.push_back(u); ring(j, g, kLook + 1); for (const uint32_t c : ch) for (int d = 0; d < 6; ++d) if (d != 4 && step(c, d, &u)) g.push_back(u); hollows_near(j, g); }
}
// the hollows of the wet cells of this wave; false: not done, the next tick goes on
bool hollows(int k) {
    Kind& L = K[k];
    static std::vector<uint32_t> B, R;
    Hash &g_done = g_dones[k], &g_held = g_helds[k];
    if (L.wat == 0) { g_done.clear(); g_held.clear(); L.dry.clear(); L.up.clear(); std::sort(L.wetlist.begin(), L.wetlist.end()); L.wetlist.erase(std::unique(L.wetlist.begin(), L.wetlist.end()), L.wetlist.end()); }
    fresh_ground();
    std::vector<std::vector<uint32_t>>& dry = L.dry;
    std::map<uint32_t, std::pair<std::vector<uint32_t>, uint32_t>>& up = L.up;
    const int64_t b0 = g_st.basin;
    bool all = true;
    for (; L.wat < L.wetlist.size(); ++L.wat) {
        if (g_st.basin - b0 > kFlowTickBasin) { all = false; break; }
        const uint32_t p = L.wetlist[L.wat];
        if (g_done.has(p) || role(k, p) != kRun || !(val(p) > 0 || pool(p))) continue;
        bool unk;
        if (!basin(k, p, B, &unk)) {
            if (!pool(p) || unk) continue;
            std::vector<uint32_t> f{p};   // it has a way out now: all of the full layer it hangs together with sinks at once
            g_done.put(p);
            for (size_t h = 0; h < f.size() && f.size() < 4096; ++h) for (int d = 0; d < 4; ++d) { uint32_t e; if (nrole(k, f[h], d, &e) == kRun && pool(e) && !g_done.has(e)) { g_done.put(e); f.push_back(e); } }
            dry.push_back(std::move(f));
            continue;
        }
        layer(k, p, R);
        bool fed = false;
        for (const uint32_t c : R) {
            g_done.put(c);
            const bool run = role(k, c) == kRun;
            uint32_t u;
            if (run && val(c) > 0) fed = true;
            else if (step(c, 5, &u) && role(k, u) == kRun && pool(u)) fed = true;
        }
        if (!fed) { dry.push_back(R); continue; }
        int low = 999;
        for (const uint32_t c : B) { g_held.put(c); if (!(role(k, c) == kRun && pool(c))) low = std::min(low, Y(c)); }
        if (low == 999) continue;
        g_got.clear();
        const std::vector<uint32_t> base = B;
        for (const uint32_t c : base) {
            if (Y(c) != low || g_got.has(c) || (role(k, c) == kRun && pool(c))) continue;
            layer(k, c, R);
            uint32_t key = R[0];
            for (const uint32_t e : R) { g_got.put(e); key = std::min(key, e); }
            if (!up.count(key)) up[key] = {R, p};
        }
    }
    if (!all) return false;   // (what sinks and what rises is known when all of them are measured)
    for (const auto& r : dry) if (!g_held.has(r[0])) sink(k, r); else look(k, r[0]);   // (a deep part of a hollow that is filling, no water runs over it yet: held, and asked again until what lies over it is full)
    for (auto& e : up) {
        const std::vector<uint32_t>& C = e.second.first;
        const auto f = L.jobs.find(e.first);
        if (f != L.jobs.end() && !f->second.down) { f->second.asker = e.second.second; f->second.wave = L.wave; continue; }
        if (f != L.jobs.end()) end_job(k, e.first);
        Job J;
        J.cells = C; J.asker = e.second.second; J.wave = L.wave; J.h = 8;
        for (const uint32_t c : C) J.h = std::min(J.h, role(k, c) == kRun ? amount_of(c) : 0);
        if (L.jobs.size() >= kJobsMost) J.h = 8;
        for (const uint32_t c : C) if (role(k, c) != kRun) { if (role(k, c) == kWash) event(c, mut().cells[at(c)]); g_wr.push_back(Wr{c, uint8_t(L.run)}); }
        apply();
        for (const uint32_t c : C) g_h[c] = uint8_t(std::max(1, J.h));
        L.jobs[e.first] = std::move(J);
    }
    L.wetlist.clear(); L.wat = 0; L.dry.clear(); L.up.clear();
    return true;
}
void run_jobs(int k) {
    Kind& L = K[k];
    std::vector<uint32_t> ended;
    std::vector<uint32_t> keys;
    for (const auto& e : L.jobs) keys.push_back(e.first);
    std::sort(keys.begin(), keys.end());
    for (const uint32_t key : keys) {
        Job& J = L.jobs[key];
        const int64_t n = int64_t(J.cells.size());
        const int h0 = J.h;
        if (!J.down && J.wave != L.wave) J.down = true;   // nothing feeds it any more: it sinks from where it is
        if (J.down) --J.h; else { J.acc += 32; if (J.acc >= n) { J.h = std::min<int64_t>(8, J.h + std::max<int64_t>(1, J.acc / n)); J.acc %= n; } }
        if (J.h != h0) for (const uint32_t c : J.cells) col_dirty(c);
        if (!J.down && J.h < 8) { for (const uint32_t c : J.cells) g_h[c] = uint8_t(std::max(1, J.h)); look(k, J.asker); continue; }
        if (J.down && J.h > 0) { for (const uint32_t c : J.cells) g_h[c] = uint8_t(J.h); continue; }
        ended.push_back(key);
    }
    for (const uint32_t key : ended) {
        Job J = std::move(L.jobs[key]);
        L.jobs.erase(key);
        for (const uint32_t c : J.cells) g_h.erase(c);
        if (J.down) { for (const uint32_t c : J.cells) if (role(k, c) == kRun) look(k, c); continue; }
        for (const uint32_t c : J.cells) if (role(k, c) == kRun) set_val(c, val(c), true);
        full_changed(k, J.cells);
        look(k, J.asker);
    }
}
// Every 30 ticks one of the places where a source of the land gives: when the still body it belongs to holds at most `pond` cells it loses 4 of its highest ones. They go on standing as running
// liquid that the others feed, so the layer sinks as a whole when its last one is gone. A river, a lake: more cells than that, or land that is not here: they give for ever.
bool pond_step(int k) {   // false: this place says nothing any more, the next one may
    Kind& L = K[k];
    if (L.leaks.empty()) return true;
    if (L.lat >= L.leaks.size()) L.lat = 0;
    const uint32_t p = L.leaks[L.lat];
    auto forget = [&]() { L.leaks.erase(L.leaks.begin() + long(L.lat)); };
    if (role(k, p) != kSrc || win_cell_edited(X(p), Y(p), Z(p))) {   // it is gone: one of its neighbours takes its place on the list
        for (int d = 4; d >= 0; --d) { uint32_t q; if (nrole(k, p, d, &q) == kSrc && !win_cell_edited(X(q), Y(q), Z(q)) && std::find(L.leaks.begin(), L.leaks.end(), q) == L.leaks.end()) { L.leaks[L.lat] = q; return false; } }
        forget();
        return false;
    }
    g_seen.clear(); g_seen.put(p);
    static std::vector<uint32_t> body;
    body.assign(1, p);
    int top = 0;
    bool gives = false;
    for (size_t h = 0; h < body.size(); ++h) {
        ++g_st.basin;
        top = std::max(top, Y(body[h]));
        for (int d = 0; d < 6; ++d) {
            uint32_t q;
            const int r = nrole(k, body[h], d, &q);
            if (r == kUnknown) { forget(); return false; }
            if (r == kSrc && g_seen.put(q)) body.push_back(q);
            if (!gives && d != 5 && r == kRun && !pool(q)) gives = d == 4 || (rests(k, body[h], kSrc) && (ways_memo(k, body[h]) >> d & 1));
        }
        if (int(body.size()) > L.pond) { forget(); return false; }
    }
    if (!gives) { forget(); return false; }
    std::vector<uint32_t> hi;
    for (const uint32_t c : body) if (Y(c) == top && !win_cell_edited(X(c), Y(c), Z(c))) hi.push_back(c);
    std::sort(hi.begin(), hi.end());
    if (hi.size() > 4) hi.resize(4);
    if (hi.empty()) { forget(); return false; }
    for (const uint32_t c : hi) g_wr.push_back(Wr{c, uint8_t(L.run)});
    apply();
    ++g_epoch;
    g_ground = true;   // (a source was a floor and a wall)
    for (const uint32_t c : hi) { set_val(c, 0, true); around(k, c); }
    // (one place a pond is enough on the list)
    for (size_t i = L.leaks.size(); i-- > 0;) if (i != L.lat && g_seen.has(L.leaks[i])) { L.leaks.erase(L.leaks.begin() + long(i)); if (i < L.lat) --L.lat; }
    ++L.lat;
    return true;
}
void ponds(int k) { for (int n = 0; n < 6 && !pond_step(k); ++n) {} }
// a piece is looked through: the list was full, or it has just come in
bool scan_piece(int slot, int* from, size_t most) {   // true: all of it; else it goes on at *from when the lists have room again
    const State& S = mut();
    const int x0 = (slot >> 4) * 16, z0 = (slot & 15) * 16;
    for (int c = *from; c < 256; ++c) {
        const int x = x0 + (c >> 4), z = z0 + (c & 15);
        if (x >= S.sx || z >= S.sz) continue;
        for (int k = 0; k < kFlowKinds; ++k) if (K[k].next.size() > most) { *from = c; return false; }
        for (int y = 0; y < S.sy; ++y) {
            const int id = S.cells[(int64_t(x) * S.sz + z) * S.sy + y];
            if (id & 0x80) continue;
            for (int k = 0; k < kFlowKinds; ++k) {
                if (!K[k].on) continue;
                const uint32_t p = pk(x, y, z);
                if (g_role[k][id] == kRun) around(k, p);
                else if (g_role[k][id] == kSrc) {   // (still water of the land beside free cells of the land stays as the land made it)
                    const bool mine = !S.endless || win_cell_edited(x, y, z);
                    for (int d = 0; d < 5; ++d) { uint32_t q; if (step(p, d, &q) && (mine || win_cell_edited(X(q), Y(q), Z(q)))) look(k, q); }
                }
            }
        }
    }
    *from = 0;
    return true;
}

int dir_of(uint32_t p) {
    const int k = K[0].on && role(0, p) == kRun ? 0 : 1, own = val(p);
    if (own == 0 || g_h.count(p)) return 0;
    int v[4];
    for (int d = 0; d < 4; ++d) { uint32_t q; const int r = nrole(k, p, d, &q); v[d] = r == kSrc ? kFull : r == kRun && val(q) > 0 ? val(q) : own; }
    const int sx = v[1] > v[0] ? 1 : v[1] < v[0] ? -1 : 0, sz = v[3] > v[2] ? 1 : v[3] < v[2] ? -1 : 0;
    static const uint8_t oct[3][3] = {{6, 7, 8}, {5, 0, 1}, {4, 3, 2}};   // [sx + 1][sz + 1]
    return oct[sx + 1][sz + 1];
}
// how steep the surface falls the way it runs: sixteenths of a block a block (0..3), from the heights before and behind it
int steep_of(uint32_t p) {
    const int k = K[0].on && role(0, p) == kRun ? 0 : 1, own = amount_of(p);
    int h[4];
    for (int d = 0; d < 4; ++d) { uint32_t q; const int r = nrole(k, p, d, &q); h[d] = r == kSrc ? 8 : r == kRun && (val(q) > 0 || g_h.count(q)) ? amount_of(q) : own; }
    return std::min(3, std::max(std::abs(h[0] - h[1]), std::abs(h[2] - h[3])));
}
void make_col(int x, int z) {
    const State& S = mut();
    uint32_t e[2] = {0, 0};
    int n = 0;
    const uint8_t* c = S.cells + (int64_t(x) * S.sz + z) * S.sy;
    for (int y = int(S.cover[int64_t(x) * S.sz + z]) - 1; y >= 0 && n < 2; --y) {
        if ((c[y] & 0x80) || !flow_run_id(c[y])) continue;
        const uint32_t p = pk(x, y, z);
        const bool h = g_h.count(p) != 0;
        if (!h && (val(p) == kFull || pool(p))) continue;   // it falls, or the hollow is full: a whole block, nothing to say
        const int dir = dir_of(p);
        e[n++] = 0x8000u | uint32_t(y) | uint32_t(std::max(1, amount_of(p)) - 1) << 6 | uint32_t(dir) << 9 | uint32_t(dir ? steep_of(p) : 0) << 13;
    }
    uint8_t* t = &g_map[(size_t(kFlowRow0 + x) * kMapW + size_t(z)) * 4];
    const uint8_t b[4] = {uint8_t(e[0]), uint8_t(e[0] >> 8), uint8_t(n < 2 ? kNoRun[2] : e[1]), uint8_t(e[1] >> 8)};
    if (std::memcmp(t, b, 4) != 0) { std::memcpy(t, b, 4); g_map_stamp[kFlowRow0 + x] = g_stamp; }
}
void make_cols() {
    std::sort(g_cols.begin(), g_cols.end());
    g_cols.erase(std::unique(g_cols.begin(), g_cols.end()), g_cols.end());
    for (const uint32_t c : g_cols) make_col(int(c >> 8), int(c & 255));
    g_cols.clear();
}
}  // namespace

bool flow_on() { return g_any; }
void flow_blocks_changed() { if (g_any) make_roles(); }
bool flow_run_id(int id) { return g_any && id != 0 && ((K[0].on && id == K[0].run) || (K[1].on && id == K[1].run)); }
bool flow_live() { if (g_any) for (const uint8_t h : g_has) if (h) return true; return false; }
FlowStat& flow_stat() { return g_st; }
void flow_new_world() {
    for (Kind& k : K) { k.leaks.clear(); k.lat = 0; k.dry.clear(); k.up.clear(); k.next.clear(); k.cur.clear(); k.wetlist.clear(); k.at = k.wat = 0; k.stage = 0; k.jobs.clear(); }
    std::memset(g_has, 0, sizeof g_has);
    std::memset(g_scan, 0, sizeof g_scan);
    std::memset(g_scan_at, 0, sizeof g_scan_at);
    g_live[0] = g_live[1] = false;
    g_h.clear(); g_cols.clear(); g_ev.clear(); g_ev_at = 0; g_boxes.clear(); g_notes.clear();
    g_ground = true;
    ++g_epoch;
}
void flow_reset() { for (Kind& k : K) k = Kind(); g_any = false; g_now = 0; g_st = FlowStat(); flow_new_world(); }
bool flow_define(int64_t src, int64_t run, int64_t how, int64_t meets) {
    State& S = mut();
    const int reach = int(how & 15), ticks = int((how >> 4) & 255), fill = int((how >> 12) & 2047), chan = int((how >> 24) & 15), pond = int((how >> 28) & 4095);
    if (src < 1 || src >= kBlocks || run < 1 || run >= kBlocks || src == run || reach < 1 || reach > 7 || ticks < 4 || fill > kFlowBasinMost) return false;
    if (!(S.blk[run].flags & kFlagLiquid) || !S.cells) return false;   // (a source may be a solid block: slag one can stand on)
    int k = -1;
    for (int i = 0; i < kFlowKinds; ++i) if (K[i].on && K[i].src == src) k = i;
    for (int i = 0; i < kFlowKinds && k < 0; ++i) if (!K[i].on) k = i;
    if (k < 0) return false;
    Kind& L = K[k];
    L.on = true; L.src = int(src); L.run = int(run); L.cost = 64 / (reach + 1); L.chan = chan; L.period = ticks; L.fill = fill; L.pond = std::min(pond, 3000); L.tell = (how >> 40) & 1;
    L.meets = int(meets & 127); L.makes = int((meets >> 8) & 127);
    if (L.makes == 0) L.meets = 0;
    g_any = true;
    S.xl_on = true;      // the texture has the light plane, and xl holds the running cells' state
    S.boxes_on = true;   // the second walk draws them
    make_roles();
    look_changed();
    return true;
}

struct Note { int64_t t0 = now_ns(); ~Note() { g_st.note_ns += now_ns() - t0; } };
// The cart's writes are noted and looked at once, at the beginning of the next flow_tick: a blast is several calls of vox_ball over the same cells.
void flow_wrote(int x, int y, int z) {
    if (!g_any || g_self || land_mode()) return;
    Note note;
    const uint32_t p = pk(x, y, z);
    State& S = mut();
    const int id = S.cells[at(p)];
    if ((id & 0x80) || (!flow_run_id(id) && !S.blk[id].open)) S.xl[at(p)] = 0;
    if (!g_h.empty()) g_h.erase(p);
    ++g_epoch;
    g_ground = true;
    for (int k = 0; k < kFlowKinds; ++k) {   // slag beside water: sources are not on the lists, so they set here (the one just put, or the ones round the water just put)
        const int o = k ^ 1;
        if (!K[k].on || !K[k].meets || !K[o].on) continue;
        uint32_t u;
        std::vector<uint32_t> set;
        if (role(k, p) == kSrc) { for (int d = 0; d < 6; ++d) { const int r = nrole(o, p, d, &u); if (r == kSrc || r == kRun) { set.push_back(p); break; } } }
        else if (role(o, p) == kSrc) for (int d = 0; d < 6; ++d) if (nrole(k, p, d, &u) == kSrc) set.push_back(u);
        for (const uint32_t c : set) { event(c, S.cells[at(c)]); g_wr.push_back(Wr{c, uint8_t(K[k].makes)}); }
        apply();
        for (const uint32_t c : set) if (c != p) flow_wrote(X(c), Y(c), Z(c));
    }
    bool wet = running_near(x, z);
    if (wet) col_dirty(p);
    for (int k = 0; k < kFlowKinds && !wet; ++k) { if (!K[k].on) continue; wet = role(k, p) == kSrc; uint32_t q; for (int d = 0; d < 6 && !wet; ++d) wet = nrole(k, p, d, &q) == kSrc; }
    if (wet && (g_notes.empty() || g_notes.back() != p)) { if (g_notes.size() < size_t(kFlowTickNotes)) g_notes.push_back(p); else mark_piece(slot16(x, z)); }
}
void flow_box(int x0, int y0, int z0, int x1, int y1, int z1) {
    if (!g_any || g_self || land_mode()) return;
    Note note;
    State& S = mut();
    ++g_epoch;
    g_ground = true;
    const int64_t vol = int64_t(x1 - x0 + 1) * (y1 - y0 + 1) * (z1 - z0 + 1);
    if (vol > 32768) { for (int x = x0 >> 4; x <= x1 >> 4; ++x) for (int z = z0 >> 4; z <= z1 >> 4; ++z) mark_piece((x & 15) << 4 | (z & 15)); return; }
    for (int x = x0; x <= x1; ++x) for (int z = z0; z <= z1; ++z) for (int y = std::max(0, y0); y <= std::min(S.sy - 1, y1); ++y) {
        const uint32_t p = pk(x, y, z);
        const int id = S.cells[at(p)];
        if ((id & 0x80) || (!flow_run_id(id) && !S.blk[id].open)) S.xl[at(p)] = 0;
        if (!g_h.empty()) g_h.erase(p);
    }
    for (Bx& b : g_boxes)   // the same cells again (another kind of block of the same blast)
        if (x0 <= b.x1 && x1 >= b.x0 && z0 <= b.z1 && z1 >= b.z0 && y0 <= b.y1 && y1 >= b.y0) {
            b.x0 = std::min(b.x0, x0); b.x1 = std::max(b.x1, x1); b.y0 = std::min(b.y0, y0); b.y1 = std::max(b.y1, y1); b.z0 = std::min(b.z0, z0); b.z1 = std::max(b.z1, z1);
            return;
        }
    if (g_boxes.size() >= size_t(kFlowTickBoxes)) { for (int x = x0 >> 4; x <= x1 >> 4; ++x) for (int z = z0 >> 4; z <= z1 >> 4; ++z) mark_piece((x & 15) << 4 | (z & 15)); return; }
    g_boxes.push_back(Bx{x0, y0, z0, x1, y1, z1});
}
namespace {
void look_box(const Bx& b) {
    const State& S = mut();
    const int R = kLook + 1;
    const bool E = S.endless;
    std::vector<uint32_t> seeds;
    for (int x = b.x0 - R; x <= b.x1 + R; ++x)
        for (int z = b.z0 - R; z <= b.z1 + R; ++z) {
            if (!E && (x < 0 || z < 0 || x >= S.sx || z >= S.sz)) continue;
            const int px = x & 255, pz = z & 255;
            if (E && !win_resident_slot(slot16(px, pz))) continue;
            const uint8_t* c = S.cells + (int64_t(px) * S.sz + pz) * S.sy;
            const bool in2 = x >= b.x0 - 1 && x <= b.x1 + 1 && z >= b.z0 - 1 && z <= b.z1 + 1;
            for (int y = std::max(0, b.y0 - 1); y <= std::min(S.sy - 1, b.y1 + 1); ++y) {
                if (!(c[y] & 0x80) && !flow_run_id(c[y]) && g_role[0][c[y]] != kWash) continue;
                const uint32_t p = pk(px, y, pz);
                if (in2) seeds.push_back(p);
                for (int k = 0; k < kFlowKinds; ++k) if (K[k].on) look(k, p);
            }
            if (g_has[slot16(px, pz)]) g_cols.push_back(uint32_t(px << 8 | pz));
        }
    if (running_near(b.x0 & 255, b.z0 & 255) || running_near(b.x1 & 255, b.z1 & 255)) for (int k = 0; k < kFlowKinds; ++k) if (K[k].on) { hollows_near(k, seeds); full_over(k, seeds); }
}
void look_notes() {
    if (g_notes.empty() && g_boxes.empty()) return;
    Note note;
    std::vector<Bx> boxes;
    boxes.swap(g_boxes);
    for (const Bx& b : boxes) look_box(b);
    std::vector<uint32_t> n;
    n.swap(g_notes);
    std::sort(n.begin(), n.end());
    n.erase(std::unique(n.begin(), n.end()), n.end());
    for (int k = 0; k < kFlowKinds; ++k) {
        if (!K[k].on || n.empty()) continue;
        std::vector<uint32_t> ground, seeds = n;
        for (const uint32_t p : n) {
            around(k, p);
            uint32_t u;
            ground.push_back(p);
            if (step(p, 5, &u)) ground.push_back(u);
            for (int d = 0; d < 6; ++d) if (step(p, d, &u) && isfree(role(k, u))) { if (d < 4) ground.push_back(u); if (d != 4) seeds.push_back(u); }
        }
        bool wet = false;
        for (const uint32_t p : n) wet = wet || running_near(X(p), Z(p));
        if (!wet) continue;
        ring(k, ground, kLook + 1);
        hollows_near(k, seeds);
        full_over(k, seeds);
    }
}
}  // namespace
void flow_piece_out(int slot) {
    if (!g_any) return;
    look_notes();
    auto in = [&](uint32_t p) { return slot16(X(p), Z(p)) == slot; };
    for (Kind& L : K) {
        if (!L.on) continue;
        L.next.erase(std::remove_if(L.next.begin(), L.next.end(), in), L.next.end());
        if (L.at < L.cur.size()) { L.cur.erase(L.cur.begin(), L.cur.begin() + long(L.at)); L.cur.erase(std::remove_if(L.cur.begin(), L.cur.end(), in), L.cur.end()); } else L.cur.clear();
        L.at = 0;
        L.leaks.erase(std::remove_if(L.leaks.begin(), L.leaks.end(), in), L.leaks.end());
        L.wetlist.erase(std::remove_if(L.wetlist.begin(), L.wetlist.end(), in), L.wetlist.end());
        L.wat = 0; L.dry.clear(); L.up.clear();
        for (auto it = L.jobs.begin(); it != L.jobs.end();) {   // a hollow that reaches into the piece: it is measured again when the piece is back
            bool touch = false;
            for (const uint32_t c : it->second.cells) touch = touch || in(c);
            if (!touch) { ++it; continue; }
            for (const uint32_t c : it->second.cells) { g_h.erase(c); if (!in(c)) { look(int(&L - K), c); col_dirty(c); } }
            it = L.jobs.erase(it);
        }
    }
    if (g_has[slot]) { const int x0 = (slot >> 4) * 16, z0 = (slot & 15) * 16; for (int x = x0; x < x0 + 16; ++x) { for (int z = z0; z < z0 + 16; ++z) std::memcpy(&g_map[(size_t(kFlowRow0 + x) * kMapW + size_t(z)) * 4], kNoRun, 4); g_map_stamp[kFlowRow0 + x] = g_stamp; } }
    g_has[slot] = g_scan[slot] = 0;
    g_scan_at[slot] = 0;
    ++g_epoch;
    g_ground = true;
}
void flow_piece_in(int slot) {
    if (!g_any) return;
    State& S = mut();
    ++g_epoch;
    g_ground = true;
    const int x0 = (slot >> 4) * 16, z0 = (slot & 15) * 16;
    std::vector<uint32_t> cells;
    if (win_edited_cells(slot, &cells))   // what the player changed there (x | z << 8 | y << 16 of the physical columns)
        for (const uint32_t e : cells) {
            const uint32_t p = pk(int(e & 255), int(e >> 16), int((e >> 8) & 255));
            const int id = S.cells[at(p)];
            if (flow_run_id(id & 0x80 ? 0 : id)) { g_has[slot] = 1; g_cols.push_back(uint32_t(X(p) << 8 | Z(p))); }
            for (int k = 0; k < kFlowKinds; ++k) if (K[k].on) around(k, p);
        }
    for (int d = g_flow_knob[3] ? 4 : 0; d < 4; ++d)   // over its borders: running liquid on either side, or a changed free cell beside a source
        for (int i = 0; i < 16; ++i) {
            const int x = d == 0 ? x0 + 15 : d == 1 ? x0 : x0 + i, z = d == 2 ? z0 + 15 : d == 3 ? z0 : z0 + i;
            uint32_t q;
            if (!step(pk(x, 0, z), d, &q)) { if (q == 1) break; continue; }
            if (g_has[slot16(X(q), Z(q))]) for (int t = 1; t <= kLook; ++t) {   // what runs within reach of the border may see a way down now that was not there
                const int tx = (X(q) + (d == 0 ? t : d == 1 ? -t : 0)) & 255, tz = (Z(q) + (d == 2 ? t : d == 3 ? -t : 0)) & 255;
                const uint8_t* c = S.cells + (int64_t(tx) * S.sz + tz) * S.sy;
                for (int y = 0; y < S.sy; ++y) if (!(c[y] & 0x80) && flow_run_id(c[y])) for (int k = 0; k < kFlowKinds; ++k) if (K[k].on && g_role[k][c[y]] == kRun) around(k, pk(tx, y, tz));
            }
            for (int y = 0; y < S.sy; ++y) {
                const uint32_t a = pk(x, y, z), b = pk(X(q), y, Z(q));
                const int ia = S.cells[at(a)], ib = S.cells[at(b)];
                for (int k = 0; k < kFlowKinds; ++k) {
                    if (!K[k].on) continue;
                    const int ra = g_role[k][ia], rb = g_role[k][ib];
                    if (ra == kRun || rb == kRun) { look(k, a); look(k, b); }
                    else if (ra == kSrc && isfree(rb) && win_cell_edited(X(b), y, Z(b))) look(k, b);
                    else if (rb == kSrc && isfree(ra) && win_cell_edited(X(a), y, Z(a))) look(k, a);
                }
            }
        }
}
void flow_draw_all() {
    if (!g_any) return;
    const State& S = mut();
    for (int x = 0; x < S.sx; ++x) for (int z = 0; z < S.sz; ++z) if (g_has[slot16(x, z)]) g_cols.push_back(uint32_t(x << 8 | z));
}

int64_t flow_tick() {
    if (!g_any || !mut().cells) return 0;
    if (!lit()) return 1;   // (the world is being lit from nothing: the running waits)
    const int64_t t0 = now_ns(), b0 = g_st.basin, w0 = g_st.ways, l0 = g_st.looks, r0 = g_st.wrote;
    ++g_now;
    look_notes();
    bool work = false;
    int room = kFlowTickLooks;
    for (int k = 0; k < kFlowKinds; ++k) {
        Kind& L = K[k];
        if (!L.on) continue;
        if (L.stage == 0 && g_now % L.period == 0) {
            if (L.next.size() < (g_flow_knob[0] ? size_t(g_flow_knob[0]) : kListMost) / 4) for (int s = 0; s < 256; ++s) if (g_scan[s]) {
                if (mut().endless && !win_slot_whole(s)) { g_scan[s] = 0; g_scan_at[s] = 0; continue; }
                bool again = g_scan[s] == 2;   // (a cell was left out while the look through was past it: once more from the beginning)
                g_scan[s] = 0;
                const bool all = scan_piece(s, &g_scan_at[s], (g_flow_knob[0] ? size_t(g_flow_knob[0]) : kListMost) / 3);
                again = again || g_scan[s] != 0;
                g_scan[s] = all ? again : again ? 2 : 1;
                break;
            }
            if (!L.next.empty() || !L.jobs.empty()) {
                L.cur.swap(L.next);
                L.next.clear();
                std::sort(L.cur.begin(), L.cur.end());
                L.cur.erase(std::unique(L.cur.begin(), L.cur.end()), L.cur.end());
                L.at = 0; L.wat = 0; L.stage = 1;
                ++L.wave;
                g_st.list = std::max<int64_t>(g_st.list, int64_t(L.cur.size()));
                ++g_st.waves;
            }
        }
        if (L.pond && mut().endless && g_now % 30 == 7 * k) ponds(k);
        if (L.stage == 0) continue;
        work = true;
        if (L.stage == 1) { const size_t a = L.at; const int64_t t1 = now_ns(); looks(k, size_t(std::max(room, 16))); g_st.look_ns += now_ns() - t1; room -= int(L.at - a); if (L.at >= L.cur.size()) { L.cur.clear(); L.at = 0; L.stage = L.fill ? 2 : 0; if (!L.fill) L.wetlist.clear(); else if (room < kFlowTickLooks / 2) continue; } }
        if (L.stage == 2) { const int64_t t1 = now_ns(); if (hollows(k)) { run_jobs(k); L.stage = 0; } g_st.hollow_ns += now_ns() - t1; }
    }
    { const int64_t t1 = now_ns(); make_cols(); g_st.map_ns += now_ns() - t1; }
    if (work) {
        const int64_t dt = now_ns() - t0;
        g_st.ns += dt; ++g_st.ticks;
        g_st.worst_ns = std::max(g_st.worst_ns, dt);
    }
    return 1 + (g_st.looks - l0) * 8 + (g_st.ways - w0) * 60 + (g_st.basin - b0) * 6 + (g_st.wrote - r0) * 40;
}

int flow_level_phys(int px, int y, int pz) {
    const State& S = mut();
    if (!S.cells || y < 0 || y >= S.sy) return 0;
    const uint32_t p = pk(px, y, pz);
    const int id = S.cells[at(p)];
    if ((id & 0x80) || id == 0) return 0;
    if (flow_run_id(id)) return amount_of(p) | (val(p) == kFull && !pool(p) ? 16 : 0) | dir_of(p) << 8;
    return (S.blk[id].flags & kFlagLiquid) || (K[0].on && id == K[0].src) || (K[1].on && id == K[1].src) ? 8 | 32 : 0;
}
int flow_level(int64_t x, int64_t y, int64_t z) {
    const State& S = mut();
    int px = int(x), pz = int(z);
    if (!S.cells || y < 0 || y >= S.sy) return 0;
    if (S.endless) { if (!win_locate(x, z, &px, &pz)) return 0; }
    else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return 0;
    return flow_level_phys(px, int(y), pz);
}
int flow_dip(int64_t x, int64_t y, int64_t z) {
    State& S = mut();
    int px = int(x), pz = int(z);
    if (!g_any || !S.cells || land_mode() || y < 0 || y >= S.sy) return 0;
    if (S.endless) { if (!win_locate(x, z, &px, &pz)) return 0; } else if (x < 0 || z < 0 || x >= S.sx || z >= S.sz) return 0;
    uint32_t p = pk(px, int(y), pz);
    for (int k = 0; k < kFlowKinds; ++k) {
        if (!K[k].on) continue;
        const int r = role(k, p);
        if (r != kSrc && r != kRun) continue;
        if (r == kRun) {
            if (!K[k].fill) return 0;              // (what fills no hollow is taken at its source only)
            if (!pool(p)) return K[k].src;         // from what runs one takes and it goes on running
            std::vector<uint32_t> q{p};            // still water in a hollow: the nearest source in it is taken
            std::unordered_set<uint32_t> seen{p};
            uint32_t s = 0; bool got = false;
            for (size_t h = 0; h < q.size() && h < 1024 && !got; ++h) for (int d = 0; d < 6 && !got; ++d) { uint32_t e; const int re = nrole(k, q[h], d, &e); if (re == kSrc) { s = e; got = true; } else if (re == kRun && seen.insert(e).second) q.push_back(e); }
            if (!got) return K[k].src;
            p = s;
        }
        int n = 0;
        uint32_t q;
        for (int d = 0; d < 5; ++d) n += nrole(k, p, d, &q) == kSrc;
        if (n < 2) { int64_t u = 0; write_cell_phys(X(p), Y(p), Z(p), 0, &u); }   // (two sources beside it: it is full again at once)
        return K[k].src;
    }
    return 0;
}
int64_t flow_next() {
    if (g_ev_at >= g_ev.size()) { g_ev.clear(); g_ev_at = 0; g_was = 0; return -1; }
    const Ev e = g_ev[g_ev_at++];
    g_was = e.was;
    return e.place;
}
int flow_was() { return g_was; }

}  // namespace ember::console::vox
