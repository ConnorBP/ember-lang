// console_vox_things.inc - the things that sleep with their land (docs/planning/design_SLEEPING_THINGS.md), part of console_vox_region.cpp (it is included twice: the state and
// the helpers inside the anonymous namespace, EC_THINGS_PART 1; the calls after it, EC_THINGS_PART 2).
//
// A thing is a record of a kind (1..255), a block (x, y, z) and four words (a, b, c, d), owned by the piece it stands in. While its piece is in the window it is awake: it lives in
// the table below, by id. When the piece leaves the window it goes to sleep in the region of the piece (Reg::things, the same region as the blocks, so the file keeps both); when the
// piece comes back the things are awake again, with new ids (an id is never used twice in a session: a cart that holds the old id finds thing_get answering 0).
// Moving a thing into another piece takes it out of one list and puts it into the other in one step, or does nothing: it is never lost and never twice.
// Time: the world's clock counts the ticks of the endless world (it goes on from the newest clock a loaded region was written at), `last` is the clock when the thing last ran; the
// same number whether the thing sleeps or not, so thing_get field 8 (clock - last) is "the ticks slept" with nothing to correct at waking.
#if EC_THINGS_PART == 1

constexpr int64_t kThingCoord = int64_t(1) << 40;   // a block's coordinate in a call, at most (the world is far smaller: 100 million blocks is 2^27)

// (The tables are made on first use: the device is reset by code that runs before the globals of this file are made, and an unmade std::map must not be looked into.)
struct Here { int64_t id; uint8_t kind; };   // (the kind beside the id: a look for one kind passes the others without asking the table of all things)
struct ThState {
    std::map<int64_t, Th> th;                                      // the awake things, by id
    std::map<std::pair<int64_t, int64_t>, std::vector<Here>> thp;   // the awake things of each piece (cx, cz), in the order they came
    int64_t nkind[256] = {};                                       // how many awake things of each kind there are: a look for a kind nobody has (the boats, in a village of crates) costs nothing
    std::map<Key, int64_t> thr;                                    // how many awake things each region has
    std::vector<int64_t> near;                                     // the last thing_near
    std::deque<int64_t> wq;                                        // the things whose @wake is to run, oldest first (ids; an id that is gone or no longer waiting is skipped)
    bool wake_on = false;                                          // the cart has a @wake function
};
ThState& th_state() { static ThState s; return s; }
#define g_th (th_state().th)
#define g_thp (th_state().thp)
#define g_thr (th_state().thr)
#define g_near (th_state().near)
#define g_wq (th_state().wq)
#define g_wake_on (th_state().wake_on)
#define g_nkind (th_state().nkind)
int64_t g_th_next = 0, g_sleep_total = 0, g_clock = 0;

void things_reset_awake() { g_th.clear(); g_thp.clear(); g_thr.clear(); g_near.clear(); g_wq.clear(); std::fill(std::begin(g_nkind), std::end(g_nkind), 0); }
void drop_here(std::vector<Here>& l, int64_t id) { l.erase(std::remove_if(l.begin(), l.end(), [id](const Here& h) { return h.id == id; }), l.end()); }
void regs_clear() { g_regs.clear(); g_sleep_total = 0; }
inline bool same_key(const Key& a, const Key& b) { return a.rx == b.rx && a.rz == b.rz; }

// the clock of a region that was written later than this world's clock: the world goes on from there. A thing whose time was set in this run (a put, the cart's own
// thing_set of field 8) did not sleep the jump: it moves with the clock, awake or asleep in memory. A thing as its file gave it keeps the file's time: it has slept since then,
// and so the answer does not depend on which region's file came first (a slow store and a fast one give the same ticks).
void clock_raise(int64_t c) {
    if (c <= g_clock) return;
    const int64_t j = c - g_clock;
    g_clock = c;
    for (auto& e : g_th) if (e.second.here) e.second.last += j;
    for (auto& r : g_regs)
        for (auto& p : r.second.things)
            for (Th& t : p.second) if (t.here) t.last += j;
}
// a piece of this region is in the window (also a piece the camera has jumped away from and that has not gone yet)
bool region_in_window(const Key& k) {
    for (int s = 0; s < 256; ++s) {
        int64_t cx, cz;
        if (win_piece_at(s, &cx, &cz) && same_key(key_of_piece(cx, cz), k)) return true;
    }
    return false;
}
int64_t awake_in_region(const Key& k) { const auto f = g_thr.find(k); return f == g_thr.end() ? 0 : f->second; }
int64_t asleep_in_region(const Key& k) { const auto f = g_regs.find(k); return f == g_regs.end() ? 0 : f->second.nsleep; }
void thr_add(const Key& k, int64_t n) {
    int64_t& v = g_thr[k];
    v += n;
    if (v <= 0) g_thr.erase(k);
}
Th local_of(const Th& t) {   // the sleeping form: place inside the piece, no id
    Th s = t;
    s.id = 0;
    s.pend = false;
    s.x = t.x & 15;
    s.z = t.z & 15;
    return s;
}

// the things of a region as a file holds them: the sleepers and the awake things of the pieces of the region that are in the window
void gather_things(const Key& k, const Reg& r, ThingMap* out) {
    *out = r.things;
    for (const auto& e : g_thp) {
        if (!same_key(key_of_piece(e.first.first, e.first.second), k)) continue;
        const int idx = idx_of_piece(e.first.first, e.first.second);
        std::vector<Th> v;
        for (const Here& h : e.second) { const auto f = g_th.find(h.id); if (f != g_th.end()) v.push_back(local_of(f->second)); }
        if (v.empty()) out->erase(idx); else (*out)[idx] = std::move(v);
    }
}

#else   // ------------------------------------------------------------------ part 2: the calls

// ---- the window's two moments
void things_sleep(int64_t cx, int64_t cz) {
    const auto it = g_thp.find({cx, cz});
    if (it == g_thp.end()) return;
    const Key k = key_of_piece(cx, cz);
    const int idx = idx_of_piece(cx, cz);
    const std::vector<Here> ids = it->second;
    g_thp.erase(it);
    auto rg = g_regs.find(k);
    if (rg == g_regs.end() && !g_knob[6]) {   // the region was let go of while its piece was still here (a jump of the camera): it is made again, and merged with the file when it is loaded (decode_one), as the blocks are
        Reg& nr = region(k);
        if (!g_att) nr.state = 2;   // without a host it is in memory only
        rg = g_regs.find(k);
    }
    int64_t n = 0;
    for (const Here& h : ids) {
        const auto f = g_th.find(h.id);
        if (f == g_th.end()) continue;
        --g_nkind[f->second.kind];
        if (rg != g_regs.end() && !g_knob[6]) { rg->second.things[idx].push_back(local_of(f->second)); ++n; }
        else { g_lost = true; say("saving: things could not be kept (their region is not here)"); }
        g_th.erase(f);
    }
    thr_add(k, -int64_t(ids.size()));
    if (rg != g_regs.end()) { rg->second.nsleep += n; g_sleep_total += n; }
}
void things_wake(int64_t cx, int64_t cz) {
    const Key k = key_of_piece(cx, cz);
    const auto rg = g_regs.find(k);
    if (rg == g_regs.end()) return;
    const auto f = rg->second.things.find(idx_of_piece(cx, cz));
    if (f == rg->second.things.end()) return;
    std::vector<Here>& list = g_thp[{cx, cz}];
    const int64_t n = int64_t(f->second.size());
    for (Th t : f->second) {
        t.id = ++g_th_next;
        t.pend = g_wake_on;
        t.x += cx * 16;
        t.z += cz * 16;
        list.push_back({t.id, t.kind});
        ++g_nkind[t.kind];
        g_th[t.id] = t;
        if (t.pend && g_knob[9]) g_wq.push_back(t.id);   // (the control: asked for at once, before the piece's blocks and light are in)
    }
    thr_add(k, n);
    rg->second.nsleep -= n;
    g_sleep_total -= n;
    rg->second.things.erase(f);
    if (!g_att && rg->second.pieces.empty() && rg->second.things.empty()) g_regs.erase(rg);
}

// ---- the calls of the natives
int64_t thing_put(int64_t kind, int64_t x, int64_t y, int64_t z, int64_t a, int64_t b, int64_t c, int64_t d, int64_t* units) {
    *units += 8;
    if (!state().endless || land_mode()) return 0;   // (the land rule makes the land again at every return: it must not make a thing)
    if (kind < 1 || kind > 255 || y < 0 || y > 127 || x < -kThingCoord || x > kThingCoord || z < -kThingCoord || z > kThingCoord) return 0;
    int px = 0, pz = 0;
    if (!win_locate(x, z, &px, &pz)) return 0;   // the piece is not here
    const int64_t cx = fl_shr(x, 4), cz = fl_shr(z, 4);
    const Key k = key_of_piece(cx, cz);
    std::vector<Here>& list = g_thp[{cx, cz}];
    for (const Here& h : list) {   // the same kind at the same block (and the same d, so stacks of a crate are things of their own): replaced
        *units += 8;   // (a look into the table of all things: about that much work)
        const int64_t id = h.id;
        const auto f = h.kind == kind ? g_th.find(id) : g_th.end();
        if (f == g_th.end()) continue;
        Th& t = f->second;
        if (t.kind == kind && t.x == x && t.y == y && t.z == z && t.w[3] == d) {
            // A thing that has not been woken yet (the cart has a @wake function that has not run for it, so thing_near does not list it) is not replaced: the cart
            // cannot see it, and the put of a game that makes its crate once ("none here, so make one") would wipe the stored crate it is about to be handed. The answer is 0.
            if (t.pend) return 0;
            if (t.w[0] != a || t.w[1] != b || t.w[2] != c || t.last != g_clock) { t.w[0] = a; t.w[1] = b; t.w[2] = c; t.last = g_clock; reg_note(cx, cz); }
            t.here = true;
            return id;
        }
    }
    if (int(list.size()) >= kThingsPiece || awake_in_region(k) + asleep_in_region(k) >= kThingsRegion || int64_t(g_th.size()) + g_sleep_total >= kThingsTotal) {
        if (list.empty()) g_thp.erase({cx, cz});
        return 0;
    }
    Th t;
    t.id = ++g_th_next;
    t.kind = uint8_t(kind);
    t.x = x; t.y = y; t.z = z;
    t.w[0] = a; t.w[1] = b; t.w[2] = c; t.w[3] = d;
    t.last = g_clock;
    t.here = true;
    g_th[t.id] = t;
    ++g_nkind[t.kind];
    list.push_back({t.id, t.kind});
    *units += 24;   // a new record
    thr_add(k, 1);
    reg_note(cx, cz);
    return t.id;
}
int64_t thing_get(int64_t id, int64_t field, int64_t* units) {
    *units += 8;   // (a look into the table of all things)
    const auto f = g_th.find(id);
    if (f == g_th.end()) return 0;
    const Th& t = f->second;
    switch (field) {
        case 0: return t.kind;
        case 1: return t.x;
        case 2: return t.y;
        case 3: return t.z;
        case 4: case 5: case 6: case 7: return t.w[field - 4];
        case 8: return g_clock > t.last ? g_clock - t.last : 0;
        default: return 0;
    }
}
int64_t thing_set(int64_t id, int64_t field, int64_t value, int64_t* units) {
    *units += 12;
    const auto f = g_th.find(id);
    if (f == g_th.end()) return 0;
    Th& t = f->second;
    const int64_t cx = fl_shr(t.x, 4), cz = fl_shr(t.z, 4);
    if (field >= 4 && field <= 7) {
        if (t.w[field - 4] != value) { t.w[field - 4] = value; reg_note(cx, cz); }
        return 1;
    }
    if (field == 8) {
        const int64_t want = g_clock - std::min<int64_t>(std::max<int64_t>(value, 0), g_clock);   // it cannot have been quiet for longer than the world is old
        if (t.last != want) { t.last = want; reg_note(cx, cz); }
        t.here = true;
        return 1;
    }
    if (field < 1 || field > 3) return 0;
    int64_t nx = t.x, ny = t.y, nz = t.z;
    (field == 1 ? nx : field == 2 ? ny : nz) = value;
    if (ny < 0 || ny > 127 || nx < -kThingCoord || nx > kThingCoord || nz < -kThingCoord || nz > kThingCoord) return 0;
    if (nx == t.x && ny == t.y && nz == t.z) return 1;
    const int64_t ncx = fl_shr(nx, 4), ncz = fl_shr(nz, 4);
    if (ncx == cx && ncz == cz) { t.x = nx; t.y = ny; t.z = nz; reg_note(cx, cz); return 1; }
    // another piece: it must be here and have room; then one step takes the thing out of the old list and puts it into the new (nothing is lost, nothing is twice)
    int px = 0, pz = 0;
    if (!win_locate(nx, nz, &px, &pz)) return 0;
    const Key k0 = key_of_piece(cx, cz), k1 = key_of_piece(ncx, ncz);
    std::vector<Here>& to = g_thp[{ncx, ncz}];
    if (int(to.size()) >= kThingsPiece || (!same_key(k0, k1) && awake_in_region(k1) + asleep_in_region(k1) >= kThingsRegion)) {
        if (to.empty()) g_thp.erase({ncx, ncz});
        return 0;
    }
    to.push_back({id, t.kind});
    const auto from = g_thp.find({cx, cz});
    if (from != g_thp.end()) {
        std::vector<Here>& l = from->second;
        drop_here(l, id);
        *units += int64_t(l.size());
        if (l.empty()) g_thp.erase(from);
    }
    if (!same_key(k0, k1)) { thr_add(k0, -1); thr_add(k1, 1); }
    t.x = nx; t.y = ny; t.z = nz;
    reg_note(cx, cz);
    reg_note(ncx, ncz);
    return 1;
}
int64_t thing_del(int64_t id, int64_t* units) {
    *units += 12;
    const auto f = g_th.find(id);
    if (f == g_th.end()) return 0;
    const int64_t cx = fl_shr(f->second.x, 4), cz = fl_shr(f->second.z, 4);
    const auto from = g_thp.find({cx, cz});
    if (from != g_thp.end()) {
        std::vector<Here>& l = from->second;
        drop_here(l, id);
        *units += int64_t(l.size());
        if (l.empty()) g_thp.erase(from);
    }
    thr_add(key_of_piece(cx, cz), -1);
    --g_nkind[f->second.kind];
    g_th.erase(f);
    reg_note(cx, cz);
    return 1;
}
int64_t thing_near(int64_t x, int64_t z, int64_t r, int64_t kind, int64_t* units) {
    *units += 4;
    g_near.clear();
    if (r < 0 || x < -kThingCoord || x > kThingCoord || z < -kThingCoord || z > kThingCoord) return 0;
    if (kind < 0 || kind > 255 || (kind != 0 && g_nkind[kind] == 0)) return 0;   // none is awake
    if (r > (int64_t(1) << 24)) r = int64_t(1) << 24;
    const int64_t r2 = r * r;
    std::vector<std::pair<int64_t, int64_t>> hit;   // (squared distance, id)
    int64_t seen = 0, passed = 0, other = 0;
    for (const auto& e : g_thp) {
        ++passed;
        const int64_t x0 = e.first.first * 16, z0 = e.first.second * 16;
        if (x0 + 15 < x - r || x0 > x + r || z0 + 15 < z - r || z0 > z + r) continue;
        for (const Here& h : e.second) {
            if (kind != 0 && h.kind != kind) { ++other; continue; }
            const int64_t id = h.id;
            const auto f = g_th.find(id);
            if (f == g_th.end()) continue;
            ++seen;
            const Th& t = f->second;
            if (t.pend) continue;   // it has not been woken yet: the cart does not see it
            const int64_t dx = t.x - x, dz = t.z - z, d2 = dx * dx + dz * dz;
            if (d2 <= r2) hit.emplace_back(d2, id);
        }
    }
    // the work, as it was done: every piece with things is passed, every thing of the kind in a piece in reach is looked up (the others are passed: eight of them a unit), every thing in reach is sorted (before the list is cut to its length)
    *units += passed * 2 + other / 8 + seen * 16 + int64_t(hit.size()) * 16;
    std::sort(hit.begin(), hit.end());   // nearest first, then the smaller id: every machine makes the same list
    if (hit.size() > size_t(kThingsNear)) hit.resize(size_t(kThingsNear));
    for (const auto& h : hit) g_near.push_back(h.second);
    return int64_t(g_near.size());
}
int64_t thing_nth(int64_t i, int64_t* units) {
    *units += 1;
    return i >= 0 && i < int64_t(g_near.size()) ? g_near[size_t(i)] : 0;
}
// ---- @wake: the queue of the things whose function is to run (console_runtime.cpp takes them, at most 256 a tick)
void wake_set_active(bool on) {
    if (on == g_wake_on) return;
    g_wake_on = on;
    if (!on) {   // the cart has no @wake function (any more): what waits wakes unchanged
        g_wq.clear();
        for (auto& e : g_th) e.second.pend = false;
    }
}
// the piece is ready (its blocks and its light are in): its things are asked for. (Before this the things of the piece are hidden from the cart.)
void things_ready(int64_t cx, int64_t cz) {
    if (!g_wake_on) return;
    const auto it = g_thp.find({cx, cz});
    if (it == g_thp.end()) return;
    for (const Here& h : it->second) {
        const int64_t id = h.id;
        const auto f = g_th.find(id);
        if (f == g_th.end() || !f->second.pend) continue;
        if (!g_knob[9]) g_wq.push_back(id);
        if (g_knob[8]) g_wq.push_back(id);   // (the control: each thing twice)
    }
}
bool wake_take(int64_t* id, int64_t* kind, int64_t* slept) {
    while (!g_wq.empty()) {
        const int64_t i = g_wq.front();
        g_wq.pop_front();
        const auto f = g_th.find(i);
        if (f == g_th.end() || (!f->second.pend && !g_knob[8])) continue;   // gone (its piece went away, or the cart deleted it) or already woken
        Th& t = f->second;
        t.pend = false;
        *id = i;
        *kind = t.kind;
        *slept = g_clock > t.last ? g_clock - t.last : 0;
        return true;
    }
    return false;
}
void wake_done(int64_t id) {   // the function returned: the thing has run now (field 8 counts from here)
    const auto f = g_th.find(id);
    if (f == g_th.end()) return;
    if (f->second.last != g_clock) { f->second.last = g_clock; reg_note(fl_shr(f->second.x, 4), fl_shr(f->second.z, 4)); }
    f->second.here = true;
}
int64_t wake_pending() { return g_wake_on ? int64_t(g_wq.size()) : 0; }   // (entries of things that are gone are taken off by the next wake_take)
void wake_discard() { g_wq.clear(); for (auto& e : g_th) e.second.pend = false; }

void things_sleep_all() {
    std::vector<std::pair<int64_t, int64_t>> pcs;
    for (const auto& e : g_thp) pcs.push_back(e.first);
    for (const auto& pc : pcs) things_sleep(pc.first, pc.second);
}
int64_t things_awake() { return int64_t(g_th.size()); }
int64_t things_asleep() { return g_sleep_total; }
int64_t things_clock() { return g_clock; }

#undef g_th
#undef g_thp
#undef g_nkind
#undef g_thr
#undef g_near
#undef g_wq
#undef g_wake_on
#endif
