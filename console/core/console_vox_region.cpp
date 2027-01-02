// console_vox_region.cpp - the changes of an endless block world, kept by region (console_vox_region.hpp has the format and the conversation with a host).
//
// Inside the core a region is a map of pieces, each piece its changes as packed runs (never decoded until its piece is made: a hostile file cannot inflate
// memory) and, for the far map, what the 4 x 4 columns of each far cell that holds a change look like (so a dug hole counts as much as a built block there).
// A piece that is in the window keeps its changes in the cells and the "touched" bits (console_vox_window.cpp); they are packed when the piece leaves or
// when a save is made. Only the player's writes (win_note) make a region dirty: a piece that comes and goes, or a region that is loaded, never does.
#include "console_vox_region.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>

#include "console_blob.hpp"
#include "console_vox_internal.hpp"

namespace ember::console::vox {

namespace {

constexpr int kLocalCells = 16384;                  // cells of a piece: 16 x 16 columns of 64
constexpr int64_t kMaxCellsLoose = 262144;          // without a host: the changes kept for pieces that are not here, at most (as always)
constexpr size_t kMaxPiecesLoose = 4096;
constexpr int64_t kMaxPackedBytes = 24 * 1024 * 1024;   // with a host: the packed changes of all loaded regions, at most
constexpr int kRetryTicks = 300;                    // a write that failed is tried again after this many ticks
constexpr int kLoadMargin = 576;                    // regions this many blocks round the camera are loaded (the far map reaches 512)
constexpr int kUnloadMargin = 1400;                 // a region that has no changes to save and is this far away is dropped from memory
// the work of a save in slices in one tick, all the regions together (about 4 ms on the handheld), counted in changes read from the window. The rest is counted in the same measure:
constexpr int64_t kSliceWork = 10000;
constexpr int64_t kWorkPiece = 40, kWorkFarCell = 36;   // a piece of the window with changes, and each of its far cells that holds one (its 16 columns are looked at)
constexpr int64_t kWorkKeptPiece = 5;                    // a piece that is not in the window: copied when the save begins, written when it ends
constexpr int64_t kWorkBytes = 120;                      // this many bytes copied or written are one
constexpr int kMaxLoads = 2;
constexpr int64_t kMomentGap = 60;                 // ticks between the beginnings of two moments (blob_save): a cart that saves in every tick wears the card at this pace, not at its own
constexpr int64_t kClockMax = (int64_t(1) << 48) - 1;   // the largest clock a region file may hold (148,000 years of ticks: only a file made by hand comes near it)

// a thing (console_vox_things.inc). Awake: x, y, z are the block's world place. Asleep (kept in a region): x and z are inside the piece (0..15), y 0..127, id 0.
// `last` is the world tick at which it last ran (thing_get field 8 is the clock minus this); the same number whether it is awake or asleep, so sleeping changes nothing.
struct Th {
    int64_t id = 0, x = 0, y = 0, z = 0;
    int64_t w[4] = {0, 0, 0, 0};
    int64_t last = 0;
    uint8_t kind = 0;
    bool pend = false;   // awake, its piece is not ready (or the cart's @wake has not run for it yet): the cart does not see it. Not stored.
    bool here = false;   // `last` was set in this run of the program (a put, or the cart set the ticks): it is on this run's clock, and moves with the clock when a newer file raises it. A thing as a file gave it keeps the file's time. Not stored.
};
typedef std::map<int, std::vector<Th>> ThingMap;   // by piece index in the region; every vector holds 1..64 things

struct PieceRec {
    std::vector<uint8_t> runs;
    uint32_t ncells = 0;
    bool flows = false;     // some of its changes are running liquid (format 3)
    uint16_t farmask = 0;
    uint8_t far[32] = {};   // per set bit of farmask: h, block
};
// a periodic save in slices: the pieces of the window are read in a few ticks (a region full of changes took 24 ms in one tick on the handheld)
struct Slice {
    bool on = false;
    uint64_t gen = 0;
    int64_t at = 0;   // the tick it began
    size_t next = 0;
    std::map<int, PieceRec> all;
    ThingMap tall;   // the things as they were when the save began (one look, so a thing that moves meanwhile is neither lost nor twice in the file)
    std::vector<std::pair<int, std::pair<int64_t, int64_t>>> todo;   // (window slot, piece) as they were when the save began
};
struct Reg {
    Slice sl;
    int state = 0;   // 0 not asked, 1 asked, 2 here
    bool dirty = false, damaged = false, on_disk = false, wr_busy = false, ld_busy = false, too_big = false;
    uint64_t gen = 0, sent_gen = 0;
    int64_t since = 0, sent_at = 0;   // the tick of the oldest change the store does not hold (while dirty or wr_busy); the tick the bytes of the write on its way were looked at: what it does not hold came then or later
    int64_t counter = 0, retry_at = 0;
    int fail = 0;   // the last failed write's status (0 none, else the host's)
    uint64_t acked_gen = 0, mom_gen = 0;   // the newest generation that is safe (written and answered, or what the store holds); the generation a blob_save moment needs safe
    bool mom = false;   // a blob_save is waiting for this region
    bool due = false;   // the periodic save has asked for it: it is begun when a tick has room
    int land = 0;   // the land rule the region was built in under: 0 not yet (nothing changed in it: it takes the newest), 1 a file of format 1 to 3 or a rule 1 world, else the number a format 4 file holds
    std::map<int, PieceRec> pieces;
    ThingMap things;          // the things asleep in pieces that are not in the window
    int64_t nsleep = 0;       // how many
    std::vector<uint8_t> last, sent, raw;
};
struct Key {
    int64_t rx, rz;
    bool operator<(const Key& o) const { return rx != o.rx ? rx < o.rx : rz < o.rz; }
};
struct Job {
    int kind = 0;
    int64_t world = 0, rx = 0, rz = 0, counter = 0;
    std::vector<uint8_t> bytes;
};

bool g_lock_said = false;
bool g_att = false;
int64_t g_world = 0, g_world_over = 0;
bool g_world_set = false;
std::map<Key, Reg> g_regs;
std::deque<Job> g_out;
// the list of the worlds the host has stored (vox_world_count, vox_world_nth): asked once, kept until an erase or a first write of a new world
int g_wl_state = 0;                  // 0 not asked (or to be asked again), 1 asked, 2 here
std::vector<int64_t> g_wl;           // ascending, no number twice
int64_t g_wl_retry = 0;              // a failed list is asked again at this tick
int g_wl_old = 0;                    // lists asked for before an erase and not answered yet: their answers are from before it and are not taken
Job g_cur;
std::vector<uint8_t> g_buf;
int64_t g_tick = 0, g_last_save = -(int64_t(1) << 40), g_counter = 0;
int64_t g_nedits = 0, g_bytes = 0;
int64_t g_erases_open = 0;
std::set<int64_t> g_gone;   // the numbers of the writes of a world that has gone (queued at its end, or on their way then) that are not answered yet
int g_newest = 1;   // the newest land rule of the cart (@land(2)): 1 when the cart has no number
int g_cap_raw = 0;     // the newest rule the world in play may use for land nobody has changed (vox_land): 0 the cart's newest
int g_cap_pend = 0;    // the number vox_land named for the next vox_endless
bool g_cap_pset = false;
int g_over_said = 0;   // the greatest number above the newest that the log has named (two such numbers seen in turns are not a line a tick)
int64_t g_tick_work = 0;   // the work of the saves in this tick (kSliceWork)
// the moments (blob_save, below): numbered. The one that runs is g_mom_no when g_mom_done is behind it
uint64_t g_mom_no = 0, g_mom_done = 0;
bool g_mom_next = false;                            // a blob_save waits for the moment after g_mom_no
int64_t g_mom_ask = -(int64_t(1) << 40);             // the tick of the last blob_save: a cart that saves at least once a minute has its regions written with its saves alone, never between two of them
int64_t g_mom_at = -(int64_t(1) << 40);             // the tick it began
int64_t g_mom_upto = 0;                             // it also waits for the writes in g_gone up to this number
bool g_lost = false, g_full_said = false, g_dmg_said = false, g_limit_said = false;
int g_knob[16] = {};   // 8 and 9 (tests): @wake calls each thing twice, and at the moment the things are made (before the piece's blocks and light are in)
RegStats g_stats;
std::string g_msg;
bool g_msg_ready = false;

inline int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void say(const std::string& s) { if (!g_msg_ready) { g_msg = s; g_msg_ready = true; } }

inline Key key_of_piece(int64_t cx, int64_t cz) { return Key{fl_shr(cx, 5), fl_shr(cz, 5)}; }
inline int idx_of_piece(int64_t cx, int64_t cz) { return int((cz & 31) * 32 + (cx & 31)); }

// ---- numbers
void put_var(std::vector<uint8_t>& o, uint64_t v) {
    while (v >= 128) { o.push_back(uint8_t(v | 128)); v >>= 7; }
    o.push_back(uint8_t(v));
}
bool get_var(const uint8_t* p, size_t end, size_t* at, uint64_t* out) {
    uint64_t v = 0;
    for (int sh = 0; sh < 56; sh += 7) {
        if (*at >= end) return false;
        const uint8_t b = p[(*at)++];
        v |= uint64_t(b & 127) << sh;
        if (!(b & 128)) { *out = v; return true; }
    }
    return false;
}
bool get_var64(const uint8_t* p, size_t end, size_t* at, uint64_t* out) {   // up to 10 bytes (a whole 64 bit word)
    uint64_t v = 0;
    for (int i = 0; i < 10; ++i) {
        if (*at >= end) return false;
        const uint8_t b = p[(*at)++];
        if (i == 9 && b > 1) return false;
        v |= uint64_t(b & 127) << (7 * i);
        if (!(b & 128)) { *out = v; return true; }
    }
    return false;
}
inline uint64_t zig(int64_t v) { return (uint64_t(v) << 1) ^ uint64_t(v >> 63); }
inline int64_t unzig(uint64_t v) { return int64_t(v >> 1) ^ -int64_t(v & 1); }
void put_u32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i))); }
void put_u64(std::vector<uint8_t>& o, uint64_t v) { for (int i = 0; i < 8; ++i) o.push_back(uint8_t(v >> (8 * i))); }
uint64_t rd_u64(const uint8_t* p) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i); return v; }
uint32_t rd_u32(const uint8_t* p) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= uint32_t(p[i]) << (8 * i); return v; }

// ---- the runs of a piece
void pack_runs(const Edits& e, std::vector<uint8_t>& out) {
    out.clear();
    int64_t last_end = 0, rs = -1, rl = 0;
    int rb = -1;
    auto flush = [&]() {
        if (rl == 0) return;
        put_var(out, uint64_t(rs - last_end));
        put_var(out, uint64_t(rb));
        put_var(out, uint64_t(rl));
        last_end = rs + rl;
        rl = 0;
    };
    for (const auto& c : e) {
        if (rl > 0 && c.second == rb && rs + rl == c.first) { ++rl; continue; }
        flush();
        rs = c.first; rl = 1; rb = c.second;
    }
    flush();
}
// Checks the runs: ascending, inside the piece, blocks 0..127. Counts the cells.
bool check_runs(const uint8_t* p, size_t n, uint32_t* ncells, bool flows = false) {
    size_t at = 0;
    int64_t cur = 0, cnt = 0;
    while (at < n) {
        uint64_t gap = 0, blk = 0, run = 0;
        if (!get_var(p, n, &at, &gap) || !get_var(p, n, &at, &blk) || !get_var(p, n, &at, &run)) return false;
        if (g_knob[2]) { cur += int64_t(gap); cnt += int64_t(run); continue; }   // (the control: no checks)
        if (blk >= uint64_t(flows ? 65536 : kBlocks) || run == 0 || gap > uint64_t(kLocalCells) || run > uint64_t(kLocalCells)) return false;
        cur += int64_t(gap);
        if (cur + int64_t(run) > kLocalCells) return false;
        cur += int64_t(run);
        cnt += int64_t(run);
    }
    *ncells = uint32_t(std::min<int64_t>(cnt, 0x7fffffff));
    return true;
}
void unpack_runs(const std::vector<uint8_t>& r, Edits* out) {
    size_t at = 0;
    int64_t cur = 0;
    out->clear();
    while (at < r.size()) {
        uint64_t gap = 0, blk = 0, run = 0;
        if (!get_var(r.data(), r.size(), &at, &gap) || !get_var(r.data(), r.size(), &at, &blk) || !get_var(r.data(), r.size(), &at, &run)) break;
        cur += int64_t(gap);
        for (uint64_t k = 0; k < run && cur < kLocalCells; ++k, ++cur) out->emplace_back(uint16_t(cur), uint16_t(blk));
    }
}

bool has_flows(const Edits& e) { for (const auto& c : e) if (c.second >= 128) return true; return false; }

// ---- the far cells of a piece in the window: the highest block of each 4 x 4 columns (a plant is not the horizon), for the cells that hold a change
void far_summary(int slot, const Edits& e, PieceRec* r) {
    const State& S = state();
    const int px0 = (slot >> 4) * 16, pz0 = (slot & 15) * 16;
    uint16_t mask = 0;
    for (const auto& c : e) {
        const int lx = c.first >> 10, lz = (c.first >> 6) & 15;
        mask = uint16_t(mask | (1u << ((lx >> 2) * 4 + (lz >> 2))));
    }
    r->farmask = mask;
    std::memset(r->far, 0, sizeof r->far);
    int n = 0;
    for (int f = 0; f < 16; ++f) {
        if (!(mask & (1u << f))) continue;
        const int i0 = (f >> 2) * 4, k0 = (f & 3) * 4;
        int bh = 0, bid = 0, em = 0;
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k) {
                const uint8_t* c = S.cells + (int64_t(px0 + i0 + i) * 256 + (pz0 + k0 + k)) * 64;
                int ct = -1;
                for (int y = S.sy - 1; y >= 0; --y) {
                    const int v = c[y];
                    if (v == 0 || (v & 0x80)) continue;
                    if (S.blk[v].thin && !S.blk[v].clear) continue;
                    ct = y;
                    if (y + 1 > bh) { bh = y + 1; bid = v; }
                    break;
                }
                if (ct >= 0) em = std::max(em, column_emit_top(c, ct));
            }
        r->far[n * 2] = uint8_t(bh);
        r->far[n * 2 + 1] = uint8_t(bid | (em >= 8 ? 128 : 0));   // (the block is 7 bits: bit 7 says a lamp stands in the cell, with the changes it is kept and saved like the two bytes)
        ++n;
    }
}

// ---- the payload
bool has_things(const ThingMap& t) { for (const auto& p : t) if (!p.second.empty()) return true; return false; }
// `land`: the rule the region was built in under; a region with a rule other than 1 is written as format 4 (the bytes of format 3 after a number of the land and a flag byte), every
// other region exactly as before.
void encode(int64_t world, int64_t rx, int64_t rz, const std::map<int, PieceRec>& pieces, std::vector<uint8_t>* out, const ThingMap* things = nullptr, int64_t clock = 0, int land = 1) {
    out->clear();
    bool flows = false;
    for (const auto& p : pieces) flows = flows || p.second.flows;
    const bool four = land > 1;
    const bool two = flows || (things && has_things(*things));
    static const ThingMap kNoThings;
    if (!things) things = &kNoThings;
    out->push_back('E'); out->push_back('R'); out->push_back(four ? 4 : flows ? 3 : two ? 2 : 1);
    put_u64(*out, uint64_t(world));
    put_u32(*out, uint32_t(int32_t(rx)));
    put_u32(*out, uint32_t(int32_t(rz)));
    const bool with_things = things && has_things(*things);
    { size_t est = 64; for (const auto& p : pieces) est += p.second.runs.size() + 40; if (with_things) for (const auto& t : *things) est += t.second.size() * 24 + 8; out->reserve(est + 19); }
    if (four) { put_var(*out, uint64_t(land)); out->push_back(uint8_t((flows ? 1 : 0) | (with_things ? 2 : 0))); }
    uint64_t n = 0;
    for (const auto& p : pieces) n += p.second.ncells > 0 ? 1 : 0;
    put_var(*out, n);
    int last = -1;
    for (const auto& p : pieces) {
        if (p.second.ncells == 0) continue;
        put_var(*out, uint64_t(p.first - last - 1));
        last = p.first;
        put_var(*out, p.second.runs.size());
        out->insert(out->end(), p.second.runs.begin(), p.second.runs.end());
        put_var(*out, p.second.farmask);
        int k = 0;
        for (int f = 0; f < 16; ++f)
            if (p.second.farmask & (1u << f)) { out->push_back(p.second.far[k * 2]); out->push_back(p.second.far[k * 2 + 1]); ++k; }
    }
    if (four ? !with_things : !two) return;
    put_var(*out, uint64_t(clock));
    uint64_t nt = 0;
    for (const auto& p : *things) nt += p.second.empty() ? 0 : 1;
    put_var(*out, nt);
    int lt = -1;
    for (const auto& p : *things) {
        if (p.second.empty()) continue;
        put_var(*out, uint64_t(p.first - lt - 1));
        lt = p.first;
        put_var(*out, p.second.size());
        for (const Th& t : p.second) {
            out->push_back(t.kind);
            const uint32_t pos = uint32_t(t.x & 15) | uint32_t(t.z & 15) << 4 | uint32_t(t.y & 127) << 8;
            out->push_back(uint8_t(pos)); out->push_back(uint8_t(pos >> 8));
            for (int i = 0; i < 4; ++i) put_var(*out, zig(t.w[i]));
            put_var(*out, uint64_t(clock > t.last ? clock - t.last : 0));
        }
    }
}
// Checks everything before anything is kept; with `out` the pieces are returned.
bool parse(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::map<int, PieceRec>* out, ThingMap* tout = nullptr, int64_t* clock_out = nullptr, int* land_out = nullptr) {
    if (!p || n < 19 || n > size_t(kRegMaxBytes) || p[0] != 'E' || p[1] != 'R' || p[2] < 1 || p[2] > 4) return false;
    if (int64_t(rd_u64(p + 3)) != world || int64_t(int32_t(rd_u32(p + 11))) != rx || int64_t(int32_t(rd_u32(p + 15))) != rz) return false;
    size_t at = 19;
    int land = 1;
    bool flows_all = p[2] == 3, things_part = p[2] >= 2;
    if (p[2] == 4) {   // format 4: the rule the region was built in under (2 or more: a region of rule 1 is never written so), and what the rest holds
        uint64_t l = 0;
        if (!get_var(p, n, &at, &l) || l < 2 || l > 9999 || at >= n) return false;
        const uint8_t fl = p[at++];
        if (fl > 3) return false;
        land = int(l);
        flows_all = (fl & 1) != 0;
        things_part = (fl & 2) != 0;
    }
    if (land_out) *land_out = land;
    uint64_t np = 0;
    if (!get_var(p, n, &at, &np) || np > 1024) return false;
    int last = -1;
    for (uint64_t k = 0; k < np; ++k) {
        uint64_t d = 0, len = 0, mask = 0;
        if (!get_var(p, n, &at, &d) || d > 1023) return false;
        const int64_t idx = int64_t(last) + 1 + int64_t(d);
        if (idx > 1023) return false;
        last = int(idx);
        if (!get_var(p, n, &at, &len) || len == 0 || len > n - at) return false;
        PieceRec rec;
        if (!check_runs(p + at, size_t(len), &rec.ncells, flows_all) || rec.ncells == 0) return false;
        rec.flows = flows_all;
        if (out) rec.runs.assign(p + at, p + at + len);
        at += size_t(len);
        if (!get_var(p, n, &at, &mask) || mask > 0xFFFF) return false;
        rec.farmask = uint16_t(mask);
        int cnt = 0;
        for (int f = 0; f < 16; ++f) cnt += (mask >> f) & 1;
        if (size_t(cnt) * 2 > n - at) return false;
        for (int j = 0; j < cnt; ++j) {
            const uint8_t h = p[at], id = p[at + 1];
            at += 2;
            if (!g_knob[2] && (h > 64 || (id & 127) >= kBlocks)) return false;   // (bit 7: a lamp stands in the cell)
            rec.far[j * 2] = h; rec.far[j * 2 + 1] = id;
        }
        if (out) out->emplace(int(idx), std::move(rec));
    }
    if (!things_part) return at == n;
    // format 2: the things
    uint64_t clock = 0, nt = 0;
    if (!get_var(p, n, &at, &clock) || clock > uint64_t(kClockMax)) return false;
    if (!get_var(p, n, &at, &nt) || (nt == 0 && p[2] != 3) || nt > 1024) return false;
    int lt = -1;
    int64_t total = 0;
    for (uint64_t k = 0; k < nt; ++k) {
        uint64_t d = 0, cnt = 0;
        if (!get_var(p, n, &at, &d) || d > 1023) return false;
        const int64_t idx = int64_t(lt) + 1 + int64_t(d);
        if (idx > 1023) return false;
        lt = int(idx);
        if (!get_var(p, n, &at, &cnt) || cnt == 0 || cnt > uint64_t(kThingsPiece)) return false;
        total += int64_t(cnt);
        if (total > kThingsRegion) return false;
        if (cnt * 8 > n - at) return false;   // a thing is 8 bytes at the least
        std::vector<Th> v;
        for (uint64_t j = 0; j < cnt; ++j) {
            if (n - at < 3) return false;
            Th t;
            t.kind = p[at];
            const uint32_t pos = uint32_t(p[at + 1]) | uint32_t(p[at + 2]) << 8;
            at += 3;
            if (!g_knob[7] && (t.kind == 0 || pos >= 0x8000)) return false;
            t.x = pos & 15; t.z = (pos >> 4) & 15; t.y = (pos >> 8) & 127;
            for (int i = 0; i < 4; ++i) {
                uint64_t z = 0;
                if (!get_var64(p, n, &at, &z)) return false;
                t.w[i] = unzig(z);
            }
            uint64_t ago = 0;
            if (!get_var64(p, n, &at, &ago)) return false;
            if (!g_knob[7] && ago > clock) return false;
            t.last = int64_t(clock) - int64_t(ago);
            v.push_back(t);
        }
        if (tout) (*tout)[int(idx)] = std::move(v);
    }
    if (clock_out) *clock_out = int64_t(clock);
    return at == n;
}

// ---- the regions in memory
Reg& region(const Key& k) { return g_regs[k]; }
void count_in(const PieceRec& r) { g_nedits += r.ncells; g_bytes += int64_t(r.runs.size()) + 40; }
void count_out(const PieceRec& r) { g_nedits -= r.ncells; g_bytes -= int64_t(r.runs.size()) + 40; }
void drop_region_pieces(Reg& r);
#define EC_THINGS_PART 1
#include "console_vox_things.inc"
#undef EC_THINGS_PART
void drop_region_pieces(Reg& r) { for (auto& p : r.pieces) count_out(p.second); r.pieces.clear(); g_sleep_total -= r.nsleep; r.nsleep = 0; r.things.clear(); }

// the bytes of a region as they are now: the pieces that are not here, and the pieces in the window from their cells
void gather(const Key& k, Reg& r, std::map<int, PieceRec>* all) {
    *all = r.pieces;
    for (int s = 0; s < 256; ++s) {
        int64_t cx, cz;
        if (!win_piece_at(s, &cx, &cz)) continue;
        const Key pk = key_of_piece(cx, cz);
        if (pk.rx != k.rx || pk.rz != k.rz) continue;
        Edits e;
        if (!win_collect_edits(s, &e) || e.empty()) { all->erase(idx_of_piece(cx, cz)); continue; }
        PieceRec rec;
        pack_runs(e, rec.runs);
        rec.ncells = uint32_t(e.size());
        rec.flows = has_flows(e);
        far_summary(s, e, &rec);
        (*all)[idx_of_piece(cx, cz)] = std::move(rec);
    }
}

void queue_write(Reg& r, const Key& k, std::vector<uint8_t>&& bytes, bool orphan) {
    Job j;
    j.kind = kRegWrite;
    j.world = g_world;
    j.rx = k.rx;
    j.rz = k.rz;
    j.counter = ++g_counter;
    j.bytes = std::move(bytes);
    if (orphan) g_gone.insert(j.counter);
    else { if (r.wr_busy) r.last.clear(); r.wr_busy = true; r.counter = j.counter; r.sent = j.bytes; r.sent_gen = r.gen; r.sent_at = g_tick; }
    g_out.push_back(std::move(j));
    ++g_stats.writes;
}

// The end of a save: the bytes of `all` as they were at generation `gen` are queued, unless they are what the store holds.
// `orphan`: the world is going away, nothing will report back to the region.
// `at`: the tick the region was looked at.
void finish_save(const Key& k, Reg& r, std::map<int, PieceRec>& all, const ThingMap& tall, uint64_t gen, int64_t at, bool orphan) {
    std::vector<uint8_t> bytes;
    encode(g_world, k.rx, k.rz, all, &bytes, &tall, g_clock, r.land > 0 ? r.land : reg_cap());
    bool empty = !has_things(tall);
    for (const auto& p : all) empty = empty && p.second.ncells == 0;
    if (!r.wr_busy && !g_knob[1] && !g_knob[4] && (bytes == r.last || (empty && !r.on_disk))) { if (r.gen == gen) r.dirty = false; r.since = at; r.sent_gen = gen; r.acked_gen = std::max(r.acked_gen, gen); return; }   // nothing differs from the store
    if (bytes.size() > size_t(kRegMaxBytes)) {
        r.too_big = true;
        g_lost = true;
        say("saving: a region of the world has more changes than can be kept (" + std::to_string(bytes.size()) + " bytes); its newest changes are not saved");
        if (r.gen == gen) r.dirty = false;
        r.sent_gen = gen;
        r.acked_gen = std::max(r.acked_gen, gen);   // (it cannot be stored: the blob does not wait for it for ever; vox_saved says kSavedLost)
        return;
    }
    r.too_big = false;
    queue_write(r, k, std::move(bytes), orphan);
    if (!orphan) { r.sent_gen = gen; r.sent_at = at; }
}

// Saves one changed region at once (unless it is already as it is on the store).
void save_region(const Key& k, Reg& r, bool orphan) {
    r.sl = Slice();   // a save in slices that was under way is replaced by this one
    std::map<int, PieceRec> all;
    const uint64_t gen = r.gen;
    gather(k, r, &all);
    ThingMap tall;
    gather_things(k, r, &tall);
    finish_save(k, r, all, tall, gen, g_tick, orphan);
}

struct WorstOf { int64_t t0; int64_t* to; explicit WorstOf(int64_t* p) : t0(now_ns()), to(p) {} ~WorstOf() { *to = std::max(*to, now_ns() - t0); } };
int64_t work_kept(const std::map<int, PieceRec>& m) { size_t b = 0; for (const auto& p : m) b += p.second.runs.size(); return int64_t(m.size()) * kWorkKeptPiece + int64_t(b) / kWorkBytes; }
void begin_slice(const Key& k, Reg& r) {
    WorstOf timer(&g_stats.worst_begin_ns);
    Slice& sl = r.sl;
    sl = Slice();
    sl.on = true;
    r.due = false;
    sl.gen = r.gen;
    sl.at = g_tick;
    sl.all = r.pieces;
    g_tick_work += work_kept(r.pieces);
    gather_things(k, r, &sl.tall);
    for (int s = 0; s < 256; ++s) {
        int64_t cx, cz;
        if (!win_piece_at(s, &cx, &cz)) continue;
        const Key pk = key_of_piece(cx, cz);
        if (pk.rx == k.rx && pk.rz == k.rz) sl.todo.emplace_back(s, std::make_pair(cx, cz));
    }
}

// Reads pieces of the window until the tick's work is done (kSliceWork); at the end the bytes are made and queued, in a tick that has room for it. A piece that left the window meanwhile is in the
// region's own pieces by then (reg_put); a change made after the save began keeps the region dirty (the generation), so it is written by the next save.
void step_slice(const Key& k, Reg& r) {
    Slice& sl = r.sl;
    while (sl.next < sl.todo.size() && g_tick_work < kSliceWork) {
        const int s = sl.todo[sl.next].first;
        const int64_t cx = sl.todo[sl.next].second.first, cz = sl.todo[sl.next].second.second;
        ++sl.next;
        int64_t ax, az;
        const int idx = idx_of_piece(cx, cz);
        if (win_piece_at(s, &ax, &az) && ax == cx && az == cz) {
            Edits e;
            if (!win_collect_edits(s, &e) || e.empty()) { sl.all.erase(idx); continue; }
            PieceRec rec;
            pack_runs(e, rec.runs);
            rec.ncells = uint32_t(e.size());
            rec.flows = has_flows(e);
            far_summary(s, e, &rec);
            int cells = 0;
            for (int f = 0; f < 16; ++f) cells += (rec.farmask >> f) & 1;
            g_tick_work += int64_t(e.size()) + kWorkPiece + kWorkFarCell * cells;
            sl.all[idx] = std::move(rec);
        } else {
            const auto q = r.pieces.find(idx);
            if (q != r.pieces.end()) { g_tick_work += kWorkKeptPiece + int64_t(q->second.runs.size()) / kWorkBytes; sl.all[idx] = q->second; }
            else sl.all.erase(idx);
        }
    }
    if (sl.next < sl.todo.size()) return;
    const int64_t end_work = work_kept(sl.all);
    if (g_tick_work > 0 && g_tick_work + end_work > kSliceWork) return;   // the end of the save has a tick of its own
    g_tick_work += end_work;
    WorstOf timer(&g_stats.worst_finish_ns);
    std::map<int, PieceRec> all = std::move(sl.all);
    const uint64_t gen = sl.gen;
    const int64_t at = sl.at;
    const ThingMap tall = std::move(sl.tall);
    sl = Slice();
    finish_save(k, r, all, tall, gen, at, false);
}

void save_dirty(bool all) {
    const int64_t t0 = now_ns();
    struct Timer { int64_t t0; ~Timer() { g_stats.worst_save_ns = std::max(g_stats.worst_save_ns, now_ns() - t0); } } timer{t0};
    for (auto& e : g_regs) {
        Reg& r = e.second;
        const bool want = r.dirty || (g_knob[4] && r.state == 2);
        if (!want || r.state != 2 || r.damaged) continue;   // (a region the core could not read, also one that a newer program wrote, is never written over, whatever the store says of its copies)
        if (r.wr_busy && !(all && r.gen != r.sent_gen)) continue;   // (one write of a region at a time; but the host that says flush may never tick again (a page that goes away): what changed since the write on its way goes after it)
        if (!all && r.retry_at > g_tick) continue;
        if (all) save_region(e.first, r, false);
        else if (!r.sl.on) r.due = true;   // the periodic save: read in slices (slices_begin, step_slice)
    }
    g_last_save = g_tick;
}

bool any_dirty() {
    for (const auto& e : g_regs) if (e.second.dirty || e.second.wr_busy) return true;
    return false;
}

void decode_one() {
    const int64_t t0 = now_ns();
    struct Timer { int64_t t0; ~Timer() { g_stats.worst_decode_ns = std::max(g_stats.worst_decode_ns, now_ns() - t0); } } timer{t0};
    for (auto& e : g_regs) {
        Reg& r = e.second;
        if (r.raw.empty() || r.state != 1) continue;
        std::map<int, PieceRec> pieces;
        ThingMap things;
        int64_t wclock = 0;
        int fland = 1;
        const bool ok = parse(r.raw.data(), r.raw.size(), g_world, e.first.rx, e.first.rz, &pieces, &things, &wclock, &fland);
        if (!ok) {
            ++g_stats.rejected;
            r.damaged = true;
            if (r.raw.size() >= 3 && r.raw[0] == 'E' && r.raw[1] == 'R' && r.raw[2] > 4) say("saving: a region of the world was written by a newer program (format " + std::to_string(int(r.raw[2])) + "); the land there is made new and the region is left as it is");
            else say("saving: a region of the world could not be read (it is damaged); the land there is made new and the region is not overwritten");
            r.raw.clear();
        } else {
            for (auto& p : pieces)
                if (!r.pieces.count(p.first)) { count_in(p.second); r.pieces.emplace(p.first, std::move(p.second)); }
            for (auto& t : things)   // piece by piece, as the blocks: a piece that went to sleep in this region before it was loaded again (a jump of the camera) is newer than the file
                if (!r.things.count(t.first)) { r.nsleep += int64_t(t.second.size()); g_sleep_total += int64_t(t.second.size()); r.things.emplace(t.first, std::move(t.second)); }
            clock_raise(wclock);
            r.land = fland;   // (a file of format 1 to 3 holds no number: rule 1, whatever the cart's newest is now)
            r.on_disk = true;
            r.last.swap(r.raw);
            r.raw.clear();
            ++g_stats.decoded;
        }
        r.state = 2;
        r.ld_busy = false;
        return;   // one a tick
    }
}

// ---- one moment for the save: a blob_save makes the regions that have changes safe before the blob goes to the host
// A blob_save asks for a moment and gets its number (moment_ask); its bytes may go when that moment is done (moment_done). A moment waits for the regions that had changes when it
// began and for the writes of a world that has gone (a cart that saves and opens another world). One runs at a time and begins at least kMomentGap ticks after the one before it: a
// save that comes meanwhile, with newer changes, waits for the next one (the older bytes still go when theirs is done: console_blob.cpp), so a cart that saves in every tick neither
// waits for ever nor has its regions written in every tick.
bool moment_runs() { return g_mom_no > g_mom_done; }
// A region whose write failed rests for kRetryTicks, and that long it does not hold the blob: the satchel is not lost for a world that cannot be stored; vox_saved says what is wrong. After that the
// next moment takes it along like any other (so it is tried again with every save of a cart that saves by itself, and its land goes with the block that belongs to it); when it fails again the moment ends.
// A damaged one holds nothing and is never written. (Knob 15, tests only: a region that failed once is left to the periodic save, as it was)
bool rests(const Reg& r) { return r.fail != 0 && !r.wr_busy && (r.retry_at > g_tick || g_knob[15]); }
bool moment_holds(const Reg& r) { return r.state == 2 && !r.damaged && (r.dirty || r.wr_busy) && !rests(r); }
bool moment_play() { const State& S = state(); return S.cells && S.endless; }
void moment_open() {
    ++g_mom_no;
    g_mom_next = false;
    g_mom_at = g_tick;
    g_mom_upto = g_gone.empty() ? 0 : *g_gone.rbegin();
    for (auto& e : g_regs) {
        Reg& r = e.second;
        r.mom = moment_holds(r);
        if (!r.mom) continue;
        r.mom_gen = r.gen;
        if (r.sl.on && r.sl.gen < r.gen) r.sl = Slice();   // a save in slices that began before this moment reads older changes: it is begun again at the next tick
    }
}
// Ends the moment that runs when all it waits for is safe, and begins the next one when it is asked for and it is time.
void moment_look() {
    for (int again = 0; again < 2; ++again) {
        if (moment_runs()) {
            if (!g_gone.empty() && *g_gone.begin() <= g_mom_upto) return;
            for (const auto& e : g_regs) if (e.second.mom && e.second.acked_gen < e.second.mom_gen && moment_holds(e.second)) return;
            g_mom_done = g_mom_no;
        }
        if (!g_mom_next) return;
        bool any = false;
        for (const auto& e : g_regs) any = any || moment_holds(e.second);
        if (any && moment_play() && g_tick - g_mom_at < kMomentGap) return;
        moment_open();
    }
}
uint64_t moment_ask() {
    g_mom_ask = g_tick;
    if (!g_att || g_knob[11] || (blob::leaving() && !g_knob[12])) return 0;   // (while the game is being closed (leaving) the blob is never held: the host waits only for what it has taken. Tests only: knob 11 the blob does not wait, knob 12 it is held while leaving, too)
    moment_look();
    bool any = !g_gone.empty(), covered = moment_runs() && (g_gone.empty() || *g_gone.rbegin() <= g_mom_upto);
    for (const auto& e : g_regs) {
        const Reg& r = e.second;
        if (!moment_holds(r)) continue;
        any = true;
        covered = covered && r.mom && r.mom_gen >= r.gen;
    }
    if (!any) return 0;
    if (covered) return g_mom_no;
    g_mom_next = true;
    const uint64_t next = g_mom_no + 1;
    moment_look();
    return next;
}
uint64_t moment_done() {
    if (blob::leaving() && !g_knob[12]) return UINT64_MAX;
    moment_look();
    return g_mom_done;
}
// The saves in slices that are wanted (by the moment that runs, by the periodic save) begin, as many as the tick has room for.
void slices_begin() {
    moment_look();
    const bool runs = moment_runs();
    for (auto& e : g_regs) {
        Reg& r = e.second;
        if (g_tick_work >= kSliceWork) return;
        if (r.state != 2 || r.damaged || r.wr_busy || r.sl.on) continue;
        if (r.due && !r.dirty && !g_knob[4]) r.due = false;
        if (r.due || (runs && r.mom && r.acked_gen < r.mom_gen && !rests(r))) begin_slice(e.first, r);
    }
}
void moment_reset() {   // nothing waits any more (another cart, another host): a number that was given out is done
    ++g_mom_no;
    g_mom_done = g_mom_no;
    g_mom_next = false;
    g_mom_at = -(int64_t(1) << 40);
    g_mom_ask = -(int64_t(1) << 40);
    g_mom_upto = 0;
}

}  // namespace

#define EC_THINGS_PART 2
#include "console_vox_things.inc"
#undef EC_THINGS_PART

// ------------------------------------------------------------------ the core's side
void reg_attach(bool on) {
    blob::set_moment_hooks(on ? &moment_ask : nullptr, on ? &moment_done : nullptr);
    moment_reset();
    if (on) {
        // anything left from before is not this cart's
        g_out.clear();
        g_gone.clear();
        g_erases_open = 0;
        g_cur = Job();
        g_wl_state = 0; g_wl.clear(); g_wl_retry = 0; g_wl_old = 0;
        regs_clear();
        things_reset_awake();
        g_nedits = g_bytes = 0;
        g_lost = g_full_said = g_dmg_said = g_lock_said = g_limit_said = false;
        const State& S = state();
        if (S.cells && S.endless) {   // a window that was made before the host came: start it again, it has no regions
            int64_t u = 0;
            const int64_t seed = S.seed;
            g_world_set = true;
            g_world_over = g_world;
            g_cap_pset = true; g_cap_pend = g_cap_raw;   // (the same world: the same rule)
            endless_new(seed, &u, true);
        }
    }
    g_att = on;
}
bool reg_attached() { return g_att; }
void reg_cold_start() { g_th_next = 0; g_world_set = false; g_world_over = 0; g_cap_raw = g_cap_pend = 0; g_cap_pset = false; }
void reg_set_cap(int n) { g_cap_pend = n < 1 ? 0 : n > 9999 ? 9999 : n; g_cap_pset = true; }
void reg_set_world(int64_t id) { g_world_over = id; g_world_set = true; }
void reg_open_world(int64_t seed) {
    g_world = g_world_set ? g_world_over : seed;
    g_world_set = false;
    g_cap_raw = g_cap_pset ? g_cap_pend : 0;
    g_cap_pset = false; g_cap_pend = 0;
    regs_clear();
    things_reset_awake();
    g_clock = 0;
    g_nedits = g_bytes = 0;
    g_lost = g_full_said = g_dmg_said = g_lock_said = g_limit_said = false;
    g_over_said = 0;
}
void reg_close_world() {
    things_sleep_all();   // the things that are awake go to sleep in their regions, so they are in the bytes of the save
    if (g_att) {
        for (auto& e : g_regs) {
            if (e.second.wr_busy) g_gone.insert(e.second.counter);   // (a write that is on its way: its answer comes when the region is no longer here)
            if (e.second.state == 2 && e.second.dirty && !e.second.damaged) { save_region(e.first, e.second, true); }
        }
        if (moment_runs() && !g_gone.empty()) g_mom_upto = *g_gone.rbegin();   // a blob that waits for these regions waits for their last writes now
    }
    regs_clear();
    things_reset_awake();
    g_nedits = g_bytes = 0;
}
int64_t reg_erase_world(int64_t id) {
    if (!g_att) {
        if (state().endless && id == g_world) { regs_clear(); things_reset_awake(); g_clock = 0; g_nedits = g_bytes = 0; }
        return 1;
    }
    // writes still waiting for this world are dropped; the ones the host has begun are overtaken by the erase (the host does its jobs in order)
    for (auto it = g_out.begin(); it != g_out.end();) {
        if (it->kind == kRegWrite && it->world == id) { g_gone.erase(it->counter); it = g_out.erase(it); }
        else ++it;
    }
    Job j;
    if (g_wl_state == 1) ++g_wl_old;   // a list that is on its way was asked for before this erase: it may still name the world, so its answer is dropped
    g_wl_state = 0;   // the list is asked for again (after the erase: the host does its jobs in order)
    g_wl.erase(std::remove(g_wl.begin(), g_wl.end(), id), g_wl.end());
    j.kind = kRegErase;
    j.world = id;
    j.counter = ++g_counter;
    g_out.push_back(std::move(j));
    ++g_erases_open;
    if (state().endless && id == g_world) {
        regs_clear();
        things_reset_awake();
        g_clock = 0;
        g_nedits = g_bytes = 0;
        int64_t u = 0;
        const int64_t seed = state().seed;
        const bool keep = g_world_set;
        const int64_t over = g_world_over;
        g_world_set = true;
        g_world_over = id;   // (the window is made again for the same world)
        const bool keep_cap = g_cap_pset; const int cap_over = g_cap_pend;
        g_cap_pset = true; g_cap_pend = g_cap_raw;
        endless_new(seed, &u, true);
        g_cap_pset = keep_cap; g_cap_pend = cap_over;
        g_world_set = keep;
        g_world_over = over;
    }
    return 1;
}
int64_t reg_saved() {
    int64_t v = 0;
    if (g_att) {
        if (!g_gone.empty() || g_erases_open > 0) v |= kSavedOpen;
        for (const Job& j : g_out) if (j.kind != kRegLoad && j.kind != kRegList) v |= kSavedOpen;
        for (const auto& e : g_regs) {
            const Reg& r = e.second;
            if (r.dirty || r.wr_busy) v |= kSavedOpen;
            if (r.fail != 0 && r.fail != 3 && r.fail != kRegWroteLimit && (r.dirty || r.wr_busy)) v |= kSavedFull;
            if (r.fail == kRegWroteLimit && (r.dirty || r.wr_busy)) v |= kSavedLimit;
            if (r.damaged) v |= kSavedDamaged;
        }
    }
    if (g_lost) v |= kSavedLost;
    return v;
}
int64_t reg_unsaved(int64_t x, int64_t z) {
    if (!g_att) return 0;
    const auto it = g_regs.find(Key{fl_shr(x, 9), fl_shr(z, 9)});
    if (it == g_regs.end()) return 0;
    const Reg& r = it->second;
    if (r.damaged || r.too_big) return kUnsavedEver;
    return r.dirty || r.wr_busy ? std::max<int64_t>(g_tick - r.since, 0) + 1 : 0;
}
bool reg_piece_ok(int64_t cx, int64_t cz) {
    if (!g_att) return true;
    const auto it = g_regs.find(key_of_piece(cx, cz));
    return it != g_regs.end() && it->second.state == 2;
}
bool reg_cell_ok(int64_t fx, int64_t fz) { return reg_piece_ok(fx >> 2, fz >> 2); }
void reg_set_newest(int n) { g_newest = n < 1 ? 1 : n > 9999 ? 9999 : n; }
int reg_newest() { return g_newest; }
int reg_cap() { if (g_knob[13]) return g_newest; /* (tests only: the control that does not hold a world at its rule) */ return g_cap_raw > 0 && g_cap_raw < g_newest ? g_cap_raw : g_newest; }
static int rule_of_key(const Key& k) {
    if (g_knob[10]) return g_newest;   // (tests only: the control that does not read the numbers of the regions)
    const auto it = g_regs.find(k);
    int l = (it != g_regs.end() && it->second.land > 0) ? it->second.land : reg_cap();   // (land nobody has changed: the world's own rule, at most the newest)
    if (l > g_newest) {
        if (g_over_said < l) { g_over_said = l; say("land: a region of the world was built under land rule " + std::to_string(l) + ", newer than this game's newest (" + std::to_string(g_newest) + "); rule " + std::to_string(g_newest) + " is used for it"); }
        l = g_newest;
    }
    return l;
}
int reg_rule_of_piece(int64_t cx, int64_t cz) { return rule_of_key(key_of_piece(cx, cz)); }
int reg_rule_of_cell(int64_t fx, int64_t fz) { return rule_of_key(key_of_piece(fx >> 2, fz >> 2)); }
int reg_land_of_region(int64_t rx, int64_t rz) { const auto it = g_regs.find(Key{rx, rz}); return it == g_regs.end() ? 0 : it->second.land; }
void reg_note(int64_t cx, int64_t cz) {
    if (!g_att) return;
    const auto it = g_regs.find(key_of_piece(cx, cz));
    if (it == g_regs.end()) return;
    if (it->second.land == 0) it->second.land = reg_cap();   // the first change in the region: it is built in under the rule its land was made with
    if (!it->second.dirty && !it->second.wr_busy) it->second.since = g_tick;
    it->second.dirty = true;
    ++it->second.gen;
}
bool reg_take(int64_t cx, int64_t cz, Edits* out) {
    const auto it = g_regs.find(key_of_piece(cx, cz));
    if (it == g_regs.end()) return false;
    const auto p = it->second.pieces.find(idx_of_piece(cx, cz));
    if (p == it->second.pieces.end()) return false;
    unpack_runs(p->second.runs, out);
    count_out(p->second);
    it->second.pieces.erase(p);
    if (!g_att && it->second.pieces.empty() && it->second.things.empty()) g_regs.erase(it);
    return true;
}
bool reg_put(int64_t cx, int64_t cz, const Edits& e, int slot) {
    const Key k = key_of_piece(cx, cz);
    const int idx = idx_of_piece(cx, cz);
    const auto found = g_regs.find(k);
    const auto old = (found != g_regs.end()) ? found->second.pieces.find(idx) : std::map<int, PieceRec>::iterator{};
    const bool has_old = (found != g_regs.end()) && (old != found->second.pieces.end());
    if (e.empty()) {
        if (has_old) { count_out(old->second); found->second.pieces.erase(old); }
        return true;
    }
    const int64_t old_cells = has_old ? int64_t(old->second.ncells) : 0;
    const int64_t old_bytes = has_old ? int64_t(old->second.runs.size()) + 40 : 0;
    if (!g_att) {
        size_t npieces = 0;
        for (const auto& r : g_regs) npieces += r.second.pieces.size();
        if (has_old) --npieces;
        if (g_nedits - old_cells + int64_t(e.size()) > kMaxCellsLoose || npieces >= (g_vox_knob[5] ? size_t(g_vox_knob[5]) : kMaxPiecesLoose)) return false;   // beyond the cap the changes are lost (keep old entry)
    } else if (g_bytes - old_bytes > (g_knob[5] ? int64_t(g_knob[5]) : kMaxPackedBytes)) {
        g_lost = true;
        say("saving: too many changes are held in memory; some changes of the world cannot be kept");
        return false;
    }
    if (has_old) { count_out(old->second); found->second.pieces.erase(old); }
    Reg& r = region(k);
    if (!g_att) r.state = 2;
    PieceRec rec;
    pack_runs(e, rec.runs);
    rec.ncells = uint32_t(e.size());
    rec.flows = has_flows(e);
    if (slot >= 0) far_summary(slot, e, &rec);
    count_in(rec);
    r.pieces[idx] = std::move(rec);
    return true;
}
bool reg_far_override(int64_t fx, int64_t fz, int* h, int* id, int* lamp) {
    const int64_t cx = fx >> 2, cz = fz >> 2;
    const auto it = g_regs.find(key_of_piece(cx, cz));
    if (it == g_regs.end()) return false;
    const auto p = it->second.pieces.find(idx_of_piece(cx, cz));
    if (p == it->second.pieces.end()) return false;
    const int f = int(fx & 3) * 4 + int(fz & 3);
    if (!(p->second.farmask & (1u << f))) return false;
    int n = 0;
    for (int j = 0; j < f; ++j) n += (p->second.farmask >> j) & 1;
    *h = p->second.far[n * 2];
    *id = p->second.far[n * 2 + 1] & 127;
    *lamp = (p->second.far[n * 2 + 1] & 128) ? 128 : 0;
    return true;
}
int64_t reg_edit_count() { return g_nedits; }
const char* reg_take_message() {
    if (!g_msg_ready) return nullptr;
    g_msg_ready = false;
    return g_msg.c_str();
}
void reg_flush() {
    if (!g_att) return;
    const State& S = state();
    if (!S.cells || !S.endless) return;
    save_dirty(true);
}
bool reg_busy() {
    if (!g_att) return false;
    if (!g_gone.empty() || g_erases_open > 0) return true;
    for (const Job& j : g_out) if (j.kind != kRegLoad && j.kind != kRegList) return true;
    for (const auto& e : g_regs)
        if (e.second.dirty || e.second.wr_busy) return true;
    return false;
}

void reg_tick() {
    if (g_clock < kClockMax) ++g_clock;   // the world's clock: a tick of an endless world (the things' time); it stops at the largest clock a file may hold, so the world's own files stay files
    if (!g_att) return;
    const State& S = state();
    if (!S.cells || !S.endless) return;
    const int64_t tick_t0 = now_ns();
    struct Timer { int64_t t0; ~Timer() { g_stats.worst_tick_ns = std::max(g_stats.worst_tick_ns, now_ns() - t0); } } tick_timer{tick_t0};
    ++g_tick;
    decode_one();
    // the regions round the camera
    const int64_t bx = fl_shr(S.cx, 8), bz = fl_shr(S.cz, 8);
    int loads = 0;
    for (const auto& e : g_regs) loads += e.second.ld_busy ? 1 : 0;
    if (loads < kMaxLoads) {
        const int64_t rx0 = fl_shr(bx - kLoadMargin, 9), rx1 = fl_shr(bx + kLoadMargin, 9);
        const int64_t rz0 = fl_shr(bz - kLoadMargin, 9), rz1 = fl_shr(bz + kLoadMargin, 9);
        for (int n = loads; n < kMaxLoads; ++n) {
            bool have = false;
            Key best{0, 0};
            int64_t bd = 0;
            for (int64_t rx = rx0; rx <= rx1; ++rx)
                for (int64_t rz = rz0; rz <= rz1; ++rz) {
                    const auto it = g_regs.find(Key{rx, rz});
                    if (it != g_regs.end() && (it->second.state != 0 || it->second.retry_at > g_tick)) continue;
                    const int64_t dx = bx < rx * 512 ? rx * 512 - bx : (bx > rx * 512 + 511 ? bx - (rx * 512 + 511) : 0);
                    const int64_t dz = bz < rz * 512 ? rz * 512 - bz : (bz > rz * 512 + 511 ? bz - (rz * 512 + 511) : 0);
                    const int64_t d = std::max(dx, dz) * 4096 + std::min(dx, dz);
                    if (!have || d < bd) { have = true; bd = d; best = Key{rx, rz}; }
                }
            if (!have) break;
            Reg& r = region(best);
            r.state = 1;
            r.ld_busy = true;
            Job j;
            j.kind = kRegLoad;
            j.world = g_world;
            j.rx = best.rx;
            j.rz = best.rz;
            g_out.push_back(std::move(j));
            ++g_stats.loads;
        }
    }
    // the saves
    g_tick_work = 0;
    slices_begin();
    for (auto& e : g_regs) {
        if (g_tick_work >= kSliceWork) break;
        if (!e.second.sl.on) continue;
        const int64_t t1 = now_ns();
        step_slice(e.first, e.second);
        g_stats.worst_save_ns = std::max(g_stats.worst_save_ns, now_ns() - t1);
    }
    // The periodic save. Between two saves of a cart that saves by itself it would leave the land newer than the cart's block for up to 30 seconds (a battery that dies then doubles what was
    // put down and loses what was dug), so for such a cart it waits twice as long, counted from the cart's last blob_save: it comes only when the cart has stopped saving. (Knob 14, tests only: as it was)
    const bool saves = g_tick - g_mom_ask < 2 * int64_t(kRegSaveTicks) && !g_knob[14];
    const int64_t since = g_tick - (saves ? std::max(g_last_save, g_mom_ask) : g_last_save);
    if ((since >= (g_knob[3] ? g_knob[3] : (saves ? 2 : 1) * int64_t(kRegSaveTicks))) && (any_dirty() || g_knob[4])) save_dirty(false);
    // regions that are far away and have nothing to save are let go
    for (auto it = g_regs.begin(); it != g_regs.end();) {
        const Reg& r = it->second;
        const int64_t dx = bx < it->first.rx * 512 ? it->first.rx * 512 - bx : (bx > it->first.rx * 512 + 511 ? bx - (it->first.rx * 512 + 511) : 0);
        const int64_t dz = bz < it->first.rz * 512 ? it->first.rz * 512 - bz : (bz > it->first.rz * 512 + 511 ? bz - (it->first.rz * 512 + 511) : 0);
        if (r.state == 2 && !r.dirty && !r.wr_busy && !r.damaged && awake_in_region(it->first) == 0 && std::max(dx, dz) > kUnloadMargin && !region_in_window(it->first)) {   // (a region whose things are awake, or that still has a piece in the window after a jump of the camera, is in use: a change there must find it)
            drop_region_pieces(it->second);
            it = g_regs.erase(it);
        } else ++it;
    }
}

// ------------------------------------------------------------------ the host's side
int reg_next(int64_t out[6]) {
    if (g_out.empty()) return kRegNone;
    g_cur = std::move(g_out.front());
    g_out.pop_front();
    out[0] = g_cur.world; out[1] = g_cur.rx; out[2] = g_cur.rz; out[3] = g_cur.counter; out[4] = int64_t(g_cur.bytes.size()); out[5] = 0;
    return g_cur.kind;
}
const uint8_t* reg_req_data() { return g_cur.bytes.empty() ? nullptr : g_cur.bytes.data(); }
uint8_t* reg_buffer() {
    if (g_buf.empty()) g_buf.resize(size_t(kRegMaxBytes));
    return g_buf.data();
}
void reg_loaded(int64_t world, int64_t rx, int64_t rz, int status, int len) {
    if (world != g_world) return;
    const auto it = g_regs.find(Key{rx, rz});
    if (it == g_regs.end() || it->second.state != 1) return;
    Reg& r = it->second;
    if (status == 1 && len > 0 && len <= kRegMaxBytes && !g_buf.empty()) {
        r.raw.assign(g_buf.begin(), g_buf.begin() + len);   // decoded in a tick of the core, not here
        return;
    }
    r.ld_busy = false;
    if (status == 3) { r.state = 0; r.retry_at = g_tick + kRetryTicks; return; }
    if (status == 2 || (status == 1)) {   // damaged (or a stored region of no length)
        r.damaged = true;
        ++g_stats.rejected;
        say("saving: a region of the world could not be read (both copies are damaged); the land there is made new and the region is not overwritten");
    }
    r.state = 2;
}
void reg_written(int64_t world, int64_t rx, int64_t rz, int64_t counter, int status) {
    if (status == 1 && g_wl_state == 2 && !std::binary_search(g_wl.begin(), g_wl.end(), world) && g_wl.size() < size_t(kWorldsMax)) g_wl.insert(std::lower_bound(g_wl.begin(), g_wl.end(), world), world);
    const auto fr = g_regs.find(Key{rx, rz});
    if (status == 1 && world == g_world && fr != g_regs.end()) fr->second.on_disk = true;   // (also a write that a newer one has overtaken)
    if (world != g_world || fr == g_regs.end() || fr->second.counter != counter) {
        // a write of a world that has gone (or an older one)
        g_gone.erase(counter);
        if (status != 1) { g_lost = true; say("saving: the last changes could not be stored"); }
        return;
    }
    Reg& r = fr->second;
    if (!r.wr_busy) return;
    r.wr_busy = false;
    if (status == 1) {
        r.fail = 0;
        r.acked_gen = std::max(r.acked_gen, r.sent_gen);
        r.last.swap(r.sent);
        r.sent.clear();
        r.on_disk = true;
        r.since = r.sent_at;
        if (r.gen == r.sent_gen) r.dirty = false;
        g_stats.bytes_written += int64_t(r.last.size());
    } else {
        r.fail = status == 0 ? 1 : status;
        r.retry_at = g_tick + kRetryTicks;
        r.mom = false;   // (the moment that runs is done with it)
        r.sent.clear();
        if (status == 2 && !g_full_said) { g_full_said = true; say("saving: the store is full; the changes stay in memory and are tried again"); }
        if (status == kRegWroteLimit && !g_limit_said) { g_limit_said = true; say("saving: the world files of this cart reached their total limit; what is stored is kept, regions that are not stored yet are not stored, and the changes stay in memory"); }
        if (status == 3) { r.damaged = true; r.retry_at = g_tick + (int64_t(1) << 40); }
        if (status == 4 || status == 5) {   // 4: another window has this world open and is the one that writes it (this one's view of a region is not the newest, so it never writes it); 5: this browser keeps nothing for the page
            r.retry_at = g_tick + (int64_t(1) << 40);
            if (!g_lock_said) { g_lock_said = true; say(status == 4 ? "saving: this world is open in another window, which stores it; what is built here is not stored" : "saving: this browser keeps no data for this page (a private window?); what is built here is not stored"); }
        }
    }
}
void reg_listed(int status, int count) {
    if (g_wl_old > 0) { --g_wl_old; return; }   // the answer to a list asked for before an erase (the host answers in the order it was asked)
    if (g_wl_state != 1) return;
    if (status == 1 && count >= 0 && count <= kWorldsMax && g_buf.size() >= size_t(count) * 8) {
        std::vector<int64_t> v;
        for (int i = 0; i < count; ++i) { uint64_t u = 0; for (int b = 7; b >= 0; --b) u = (u << 8) | g_buf[size_t(i) * 8 + size_t(b)]; v.push_back(int64_t(u)); }
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
        g_wl.swap(v);
        g_wl_state = 2;
        return;
    }
    g_wl_state = 0;
    g_wl_retry = g_tick + kRetryTicks;
}
int64_t reg_world_count() {
    if (!g_att) return 0;   // nothing is stored without a host
    if (g_wl_state == 2) return int64_t(g_wl.size());
    if (g_wl_state == 0 && g_tick >= g_wl_retry) {
        Job j;
        j.kind = kRegList;
        g_out.push_back(std::move(j));
        g_wl_state = 1;
    }
    return -1;
}
int64_t reg_world_nth(int64_t i) { return g_wl_state == 2 && g_att && i >= 0 && i < int64_t(g_wl.size()) ? g_wl[size_t(i)] : 0; }
void reg_erased(int64_t world, int ok) {
    (void)world;
    (void)ok;
    if (g_erases_open > 0) --g_erases_open;
}

RegStats reg_stats() {
    RegStats s = g_stats;
    s.regions = int64_t(g_regs.size());
    for (const auto& e : g_regs) s.dirty += e.second.dirty ? 1 : 0;
    return s;
}
void reg_test_knob(int which, int value) {
    if (which == 0) {   // forget everything (a new test)
        std::memset(g_knob, 0, sizeof g_knob);
        moment_reset();
        g_gone.clear();
        regs_clear(); things_reset_awake(); th_state().wake_on = false; g_wl_state = 0; g_wl.clear(); g_wl_retry = 0; g_wl_old = 0; g_th_next = 0; g_clock = 0; g_out.clear(); g_stats = RegStats(); g_att = false; g_tick = 0; g_last_save = -(int64_t(1) << 40); g_counter = 0;
        g_nedits = g_bytes = g_erases_open = 0; g_lost = g_full_said = g_dmg_said = g_lock_said = g_limit_said = false; g_world_set = false; g_msg_ready = false; g_cap_raw = g_cap_pend = 0; g_cap_pset = false;
        return;
    }
    if (which > 0 && which < 16) g_knob[which] = value;
}
bool reg_test_has(int64_t rx, int64_t rz) { return g_regs.count(Key{rx, rz}) != 0; }
bool reg_parse_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::vector<std::pair<int, Edits>>* out) {
    std::map<int, PieceRec> m;
    if (!parse(p, n, world, rx, rz, &m)) return false;
    out->clear();
    for (const auto& e : m) { Edits ed; unpack_runs(e.second.runs, &ed); out->emplace_back(e.first, std::move(ed)); }
    return true;
}
bool reg_parse_things_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::vector<StoredThing>* out, int64_t* clock) {
    ThingMap m;
    int64_t c = 0;
    if (!parse(p, n, world, rx, rz, nullptr, &m, &c)) return false;
    out->clear();
    for (const auto& e : m)
        for (const Th& t : e.second) {
            StoredThing s;
            s.piece = e.first; s.kind = t.kind; s.x = int(t.x); s.y = int(t.y); s.z = int(t.z);
            for (int i = 0; i < 4; ++i) s.w[i] = t.w[i];
            s.ago = c - t.last;
            out->push_back(s);
        }
    if (clock) *clock = c;
    return true;
}
void reg_encode_things_for_test(int64_t world, int64_t rx, int64_t rz, const std::vector<std::pair<int, Edits>>& pieces, const std::vector<StoredThing>& things, int64_t clock, std::vector<uint8_t>* out) {
    std::map<int, PieceRec> m;
    for (const auto& p : pieces) {
        PieceRec rec;
        pack_runs(p.second, rec.runs);
        rec.ncells = uint32_t(p.second.size());
        m[p.first] = std::move(rec);
    }
    ThingMap tm;
    for (const StoredThing& s : things) {
        Th t;
        t.kind = uint8_t(s.kind); t.x = s.x; t.y = s.y; t.z = s.z;
        for (int i = 0; i < 4; ++i) t.w[i] = s.w[i];
        t.last = clock - s.ago;
        tm[s.piece].push_back(t);
    }
    encode(world, rx, rz, m, out, &tm, clock);
}
bool reg_validate(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz) { return parse(p, n, world, rx, rz, nullptr); }
void reg_encode_for_test(int64_t world, int64_t rx, int64_t rz, const std::vector<std::pair<int, Edits>>& pieces, std::vector<uint8_t>* out, int land) {
    std::map<int, PieceRec> m;
    for (const auto& p : pieces) {
        PieceRec rec;
        pack_runs(p.second, rec.runs);
        rec.ncells = uint32_t(p.second.size());
        rec.flows = has_flows(p.second);
        m[p.first] = std::move(rec);
    }
    encode(world, rx, rz, m, out, nullptr, 0, land);
}
bool reg_land_of_bytes_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, int* land) { return parse(p, n, world, rx, rz, nullptr, nullptr, nullptr, land); }

}  // namespace ember::console::vox
