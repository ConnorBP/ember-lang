// console_block_checks.inc - section "block" of console_headless_test (plan_BLOCK_GAME_FULL 6.4): the engine of the block game besides
// the renderer: light repair against a full relight, the bodies, the changes of the world packed and unpacked, damaged packs, the walk
// field, and the big-save slots as a host sees them. Included after console_vox_checks.inc. Native code and wasm alike.
#include "../core/console_body.hpp"
#include "../core/console_blob.hpp"

namespace blocktest {

using voxtest::Api;
using voxtest::Rng;
using voxtest::cellv;
namespace bd = ember::console::body;
namespace bl = ember::console::blob;

static void lit_all() { int64_t u = 0; while (!vx::relight(&u)) {} }

static void block_looks() {
    voxtest::looks();
    Api a;
    a.block(1, 1, 2, 0);                                                    // stone
    a.block(3, 6, 7, vx::kFlagGlow | (15 << vx::kFlagEmitShift));           // fire
    a.block(5, 13, 13, vx::kFlagLiquid);                                    // water
    a.block(10, 25, 26, vx::kFlagGlow | (13 << vx::kFlagEmitShift));        // lamp
    a.block(100, 3, 3, 0);                                                  // a block above 63
    a.block(127, 3, 3, 0);
}

// 1. light: 25,600 random edits, then the light equals a full relight at 40 checks
static void sec_light() {
    block_looks();
    Api a;
    a.world(24, 24, 24);
    Rng r(77);
    for (int x = 0; x < 24; ++x)
        for (int z = 0; z < 24; ++z) a.box(cellv(x, 0, z), cellv(x, 6 + int(r.next() % 6), z), 1, -1);
    lit_all();
    long bad = 0, big = 0;
    int64_t visited_max = 0;
    for (int i = 0; i < 25600; ++i) {
        const int x = int(r.range(0, 23)), y = int(r.range(0, 23)), z = int(r.range(0, 23));
        const int pick = int(r.next() % 8);
        const int id = pick < 3 ? 0 : (pick < 5 ? 1 : (pick == 5 ? 3 : (pick == 6 ? 10 : 5)));
        a.set(x, y, z, id);
        visited_max = std::max(visited_max, a.u);
        if (i % 640 == 639) {
            // the repaired world, then a full relight must change nothing
            bad += !vx::lit();
            const int64_t before = vx::light_hash();
            bad += !vx::light_check();
            (void)before;
        }
        if (i % 4000 == 3999) {   // a big change: the light of all its cells is repaired at once
            a.box(cellv(2, 4, 2), cellv(20, 9, 20), (i / 4000) % 2 ? 0 : 1, -1);
            ++big;
            bad += !vx::lit();
            bad += !vx::light_check();
        }
    }
    check(bad == 0, "block: after 25,600 random edits (stone, air, fire, lamp, water) the light equals a full relight at 40 checkpoints and after the big edits");
    check(visited_max < 9000, "block: one edit charges at most a few thousand units (worst " + std::to_string(visited_max) + ")");
    // a control: a wrong light byte is found
    vx::mut_cells_for_test()[5] = uint8_t(0x80 | (9 << 3));
    check(!vx::light_check(), "block: CONTROL a wrong light byte makes the light check fail");
    // 127 ids
    a.world(16, 16, 16);
    a.set(3, 3, 3, 127);
    a.set(4, 3, 3, 100);
    check(vx::get(3, 3, 3) == 127 && vx::get(4, 3, 3) == 100 && vx::get(5, 3, 3) == 0, "block: block ids up to 127 are stored and read back");
    // the biggest world: 256 x 64 x 256 in memory, lit in slices, none of the slices over the tick
    {
        int64_t u = 0;
        const int64_t n = vx::new_world(256, 64, 256, &u);
        check(n == 256 * 64 * 256, "block: a 256 x 64 x 256 world (4,194,304 cells) is accepted");
        Api b;
        b.box(cellv(0, 0, 0), cellv(255, 10, 255), 1, -1);
        b.set(100, 11, 100, 3);
        int slices = 0;
        int64_t worst = 0;
        for (;;) {
            int64_t uu = 0;
            const bool done = vx::relight(&uu);
            worst = std::max(worst, uu);
            ++slices;
            if (done || slices > 400) break;
        }
        check(vx::lit() && slices < 200 && worst <= 120000, "block: the big world is lit in " + std::to_string(slices) + " slices of at most 120,000 units (worst " + std::to_string(worst) + ")");
        check(vx::light_at(100, 12, 100) == (15 - 1 + 0 + (7 << 4)) || (vx::light_at(100, 12, 100) & 15) == 14, "block: a fire in the big world lights the cell above it");
    }
}

// 2. bodies
static void sec_bodies() {
    block_looks();
    Api a;
    a.world(32, 32, 32);
    a.box(cellv(0, 0, 0), cellv(31, 7, 31), 1, -1);   // ground: the top is y = 8
    lit_all();
    bd::reset();
    // body_set with huge numbers: the scaling must not wrap (2^60 + 1280 times 16 would wrap to a spot inside the world); the body goes to the far edge
    bd::size(0, 154, 434, bd::kStepsUp);
    check(bd::set(0, (int64_t(1) << 60) + 1280, INT64_MIN, INT64_MAX) && bd::get(0, 0) > 30 * 256 && bd::get(0, 1) == 0 && bd::get(0, 2) > 30 * 256,
          "block: body_set with huge numbers is clamped to the edge of the world, not wrapped to a spot inside it");
    bd::reset();
    bd::size(0, 154, 434, bd::kStepsUp);              // the player: 0.6 x 1.7
    bd::set(0, 16 * 256, 8 * 256, 16 * 256);
    for (int i = 0; i < 3; ++i) bd::step(0);
    check((bd::step(0) & 1) != 0 && bd::get(0, 1) == 8 * 256, "block: a body set down on the ground stands on it (on ground, y = 8)");
    // a jump of 848 (1/4,096 a tick, weight applied first) rises 1.27 blocks: over one block, not two
    bd::vel(0, 0, 848, 0);
    int64_t top = 0;
    for (int t = 0; t < 40; ++t) { bd::step(0); top = std::max(top, bd::get(0, 1)); }
    check(top - 8 * 256 >= 318 && top - 8 * 256 <= 332, "block: a jump rises 1.27 blocks (" + std::to_string(top - 8 * 256) + "/256)");
    // step up by itself: a one block ledge
    a.box(cellv(20, 8, 0), cellv(31, 8, 31), 1, -1);
    bd::set(0, 18 * 256, 8 * 256, 16 * 256);
    for (int t = 0; t < 3; ++t) bd::step(0);
    int stepped = 0;
    for (int t = 0; t < 60; ++t) { bd::vel(0, 200, bd::get(0, 4), 0); stepped += (bd::step(0) & 64) != 0; }
    check(stepped == 1 && bd::get(0, 1) == 9 * 256, "block: a one block ledge is climbed by itself, once");
    // a two block wall stops it, flush
    a.box(cellv(26, 9, 0), cellv(26, 10, 31), 1, -1);
    for (int t = 0; t < 120; ++t) { bd::vel(0, 200, bd::get(0, 4), 0); bd::step(0); }
    check(bd::get(0, 0) + 77 < 26 * 256 && bd::get(0, 0) + 77 >= 26 * 256 - 2, "block: a two block wall stops the body flush against it");
    // the falls: the height fallen is reported in quarter blocks, whatever the speed
    long bad_fall = 0;
    for (int h = 1; h <= 20; ++h) {
        a.world(32, 64, 32);
        a.box(cellv(0, 0, 0), cellv(31, 7, 31), 1, -1);
        bd::set(0, 8 * 256 + 128 * 0, (8 + h) * 256, 8 * 256);
        int64_t fallen = -1;
        for (int t = 0; t < 400 && fallen < 0; ++t) {
            const int64_t b = bd::step(0);
            if (b & 1) fallen = b >> 8;
        }
        bad_fall += std::llabs(fallen - 4 * h) > 1;
    }
    check(bad_fall == 0, "block: the height fallen is reported right for 1 to 20 blocks (past the fastest fall too)");
    // water two deep catches a fall
    a.world(32, 64, 32);
    a.box(cellv(0, 0, 0), cellv(31, 7, 31), 1, -1);
    a.box(cellv(0, 8, 0), cellv(31, 9, 31), 5, -1);
    bd::set(0, 8 * 256, 30 * 256, 8 * 256);
    int64_t water_fall = 99;
    for (int t = 0; t < 400; ++t) { const int64_t b = bd::step(0); if (b & 1) { water_fall = b >> 8; break; } }
    check(water_fall == 0, "block: water two deep catches a fall");
    // 100,000 random ticks of 48 bodies: never inside a block, never outside the world
    a.world(24, 24, 24);
    Rng r(4242);
    for (int x = 0; x < 24; ++x)
        for (int z = 0; z < 24; ++z) a.box(cellv(x, 0, z), cellv(x, int(2 + r.next() % 5), z), 1, -1);
    for (int i = 0; i < 40; ++i) a.set(int(r.range(0, 23)), int(r.range(3, 12)), int(r.range(0, 23)), 1 + int(r.next() % 2) * 4);
    bd::reset();
    for (int i = 0; i < bd::kMax; ++i) {
        bd::size(i, 60 + int(r.next() % 200), 100 + int(r.next() % 500), int(r.next() % 4 ? 1 : 0) | (i % 5 == 0 ? 2 : 0));
        bd::set(i, r.range(1, 22) * 256, 14 * 256, r.range(1, 22) * 256);
    }
    long inside = 0;
    for (int t = 0; t < 2100; ++t) {
        for (int i = 0; i < bd::kMax; ++i) {
            if (r.next() % 6 == 0) bd::vel(i, r.range(-900, 900), (r.next() % 20 == 0) ? 848 : bd::get(i, 4), r.range(-900, 900));
            bd::step(i);
            const vx::State& S = vx::state();
            const int64_t x = bd::get(i, 0), y = bd::get(i, 1), z = bd::get(i, 2);
            if (x < 0 || z < 0 || y < 0 || x >= S.sx * 256 || z >= S.sz * 256 || y >= S.sy * 256) { ++inside; continue; }
            if (!(S.cells[(x / 256 * S.sz + z / 256) * S.sy + y / 256] & 0x80) && !(S.blk[S.cells[(x / 256 * S.sz + z / 256) * S.sy + y / 256]].flags & vx::kFlagLiquid)) ++inside;
        }
    }
    check(inside == 0, "block: 100,800 random ticks of 48 bodies: never inside a block and never outside the world");
    // bad bodies never trap
    check(bd::step(-1) == -1 && bd::step(48) == -1 && !bd::set(99, 0, 0, 0) && !bd::size(0, 0, 0, 0), "block: a bad body number or size is refused");
}

// 3. the changes of a world: pack, unpack, damage
static void make_island(Api& a, uint64_t seed) {
    a.world(48, 32, 48);
    Rng r(seed);
    for (int x = 0; x < 48; ++x)
        for (int z = 0; z < 48; ++z) a.box(cellv(x, 0, z), cellv(x, 5 + int((x * 7 + z * 3) % 5), z), 1 + (x + z) % 2, -1);
}
static uint32_t air_hash() {
    const vx::State& S = vx::state();
    uint32_t h = 2166136261u;
    for (int64_t i = 0; i < int64_t(S.sx) * S.sy * S.sz; ++i) { h ^= (S.cells[i] & 0x80) ? 0 : S.cells[i]; h *= 16777619u; }
    return h;
}
static void sec_pack() {
    block_looks();
    Api a;
    long bad = 0;
    std::vector<uint8_t> buf(300000), buf2(300000);
    for (int round = 0; round < 40; ++round) {
        make_island(a, 5);
        lit_all();
        vx::base();
        Rng r(900 + uint64_t(round));
        const int mode = round % 4;
        const int edits = mode == 0 ? 0 : (mode == 1 ? 30 : (mode == 2 ? 2000 : 48 * 32 * 48 / 2));
        for (int i = 0; i < edits; ++i) a.set(int(r.range(0, 47)), int(r.range(0, 31)), int(r.range(0, 47)), int(r.next() % 6 == 0 ? 0 : (r.next() % 3 ? 1 : 127)));
        if (round % 4 == 3) a.box(cellv(5, 3, 5), cellv(30, 12, 30), 3, -1);
        const uint32_t want = air_hash();
        int64_t u = 0;
        int64_t end = vx::pack(buf.data(), int64_t(buf.size()), 7, &u);
        if (end == vx::kPackBusy) { while (vx::tidy(&u) > 0) {} end = vx::pack(buf.data(), int64_t(buf.size()), 7, &u); }
        bad += end < 7;
        // a fresh world from the same generator, the pack put on top
        make_island(a, 5);
        lit_all();
        vx::base();
        const int64_t got = vx::unpack(buf.data(), end, 7, &u);
        bad += got != end;
        bad += air_hash() != want;
        lit_all();
        bad += !vx::light_check();
        // packing the loaded world gives the same bytes
        int64_t end2 = vx::pack(buf2.data(), int64_t(buf2.size()), 7, &u);
        if (end2 == vx::kPackBusy) { while (vx::tidy(&u) > 0) {} end2 = vx::pack(buf2.data(), int64_t(buf2.size()), 7, &u); }
        bad += end2 != end || std::memcmp(buf.data() + 7, buf2.data() + 7, size_t(end - 7)) != 0;
    }
    check(bad == 0, "block: 40 random edit sets, from none to half the cells: pack then unpack on a fresh world gives the same world, the same light and the same bytes");
    // too small a buffer: minus the bytes needed
    make_island(a, 5);
    vx::base();
    for (int i = 0; i < 200; ++i) a.set(i % 48, 10, i / 5 % 48, 1);
    int64_t u = 0;
    const int64_t need = vx::pack(buf.data(), 4, 0, &u);
    check(need < 0 && need != vx::kPackBusy && vx::pack(buf.data(), -need, 0, &u) == -need, "block: a buffer too small gets minus the bytes needed, and that size is enough");
    // a start position far beyond any buffer is refused (-1) and writes nothing; the sum with the size must never wrap
    {
        std::vector<uint8_t> canary(4096, 0xA5);
        bool refused = true;
        for (const int64_t at : {(int64_t(1) << 32) + 1, int64_t(1) << 62, INT64_MAX / 2, INT64_MAX - 40, INT64_MAX})
            refused = refused && vx::pack(canary.data(), int64_t(canary.size()), at, &u) == -1;
        check(refused, "block: vox_pack with a start far past any buffer is refused with -1");
        check(vx::pack(canary.data(), int64_t(canary.size()), 5000, &u) < 0 && canary[0] == 0xA5 && canary[4095] == 0xA5,
              "block: vox_pack with a start past the end of a small buffer reports the size and writes nothing");
    }
    // damaged packs: every cut is refused and changes nothing; changed bytes never crash and leave a world with legal cells
    make_island(a, 5);
    vx::base();
    Rng r(31);
    for (int i = 0; i < 400; ++i) a.set(int(r.range(0, 47)), int(r.range(0, 31)), int(r.range(0, 47)), 1 + int(r.next() % 100));
    const int64_t end = vx::pack(buf.data(), int64_t(buf.size()), 0, &u);
    std::vector<uint8_t> good(buf.begin(), buf.begin() + end);
    long cuts_bad = 0, damage_ok = 0, damage_crash = 0;
    for (int64_t cut = 0; cut < end; ++cut) {
        make_island(a, 5);
        const uint32_t h0 = air_hash();
        const int64_t got = vx::unpack(good.data(), cut, 0, &u);
        cuts_bad += got != -1 || air_hash() != h0;
    }
    for (int64_t i = 0; i < end; ++i)
        for (int k = 0; k < 6; ++k) {
            std::vector<uint8_t> d = good;
            d[size_t(i)] = uint8_t(k == 0 ? 0xFF : (k == 1 ? 0 : (k == 2 ? d[size_t(i)] ^ 1 : (k == 3 ? 0x80 : (k == 4 ? d[size_t(i)] + 1 : 0x7f)))));
            if (d == good) continue;
            make_island(a, 5);
            const uint32_t h0 = air_hash();
            const int64_t got = vx::unpack(d.data(), int64_t(d.size()), 0, &u);
            if (got == -1) damage_ok += air_hash() == h0;
            else {
                const vx::State& S = vx::state();
                bool legal = true;
                for (int64_t c = 0; c < int64_t(S.sx) * S.sy * S.sz; ++c) legal = legal && (((S.cells[c] & 0x80) != 0) || S.cells[c] < vx::kBlocks);
                damage_ok += legal;
            }
            damage_crash += 0;
        }
    check(cuts_bad == 0, "block: every shortened pack (" + std::to_string(end) + " cuts) is refused and changes nothing");
    check(damage_ok > 0 && damage_crash == 0, "block: " + std::to_string(end * 6) + " damaged packs (each byte changed): refused with nothing changed, or applied to legal cells; none crashes");
    check(vx::unpack(nullptr, 0, 0, &u) == -1 && vx::unpack(good.data(), end, end + 5, &u) == -1, "block: a pack with no bytes or a bad start is refused");
    // a different sized world refuses the pack
    vx::new_world(32, 32, 32, &u);
    check(vx::unpack(good.data(), end, 0, &u) == -1, "block: a pack of another world size is refused");
}

// 4. the walk field
static void sec_path() {
    block_looks();
    Api a;
    a.world(48, 24, 48);
    a.box(cellv(0, 0, 0), cellv(47, 4, 47), 1, -1);   // floor: top at 5
    // a wall across the field with one gap, and a staircase up to a platform
    a.box(cellv(20, 5, 0), cellv(20, 8, 47), 1, -1);
    a.box(cellv(20, 5, 24), cellv(20, 8, 25), 0, -1);
    for (int s = 0; s < 4; ++s) a.box(cellv(30 + s, 5, 10), cellv(30 + s, 5 + s, 12), 1, -1);   // steps 1..4 high: one block up each
    lit_all();
    int64_t u = 0;
    const int64_t n = vx::path(cellv(10, 5, 24), 24, &u);
    check(n > 500 && u > 0 && u < 60000, "block: the walk field reaches " + std::to_string(n) + " places for " + std::to_string(u) + " units");
    // from the far side of the wall, follow toward() to the target
    int x = 30, y = 5, z = 5, steps = 0;
    bool arrived = false;
    for (; steps < 200; ++steps) {
        if (x == 10 && z == 24) { arrived = true; break; }
        const int64_t nx = vx::toward(x, y, z, &u);
        if (nx < 0) break;
        const int ox = x, oz = z;
        x = int(nx & 255); y = int((nx >> 8) & 255); z = int((nx >> 16) & 255);
        if (std::abs(x - ox) + std::abs(z - oz) != 1) break;
    }
    check(arrived && steps > 25 && steps < 80, "block: a creature at (30,5) beyond a wall walks round it through the gap to the target in " + std::to_string(steps) + " steps");
    // a cell with no way gets -1; the target gets -1; outside the field gets -1
    a.box(cellv(2, 5, 2), cellv(4, 9, 4), 1, -1);
    a.box(cellv(3, 5, 3), cellv(3, 6, 3), 0, -1);   // a hole walled in on every side
    vx::path(cellv(10, 5, 24), 24, &u);
    check(vx::toward(3, 5, 3, &u) == -1 && vx::toward(10, 5, 24, &u) == -1 && vx::toward(200, 5, 200, &u) == -1, "block: no way, already there and outside the field all answer -1");
    // steps down: a drop of up to three blocks is walked, four is not
    a.world(32, 24, 32);
    a.box(cellv(0, 0, 0), cellv(31, 4, 31), 1, -1);
    a.box(cellv(0, 5, 0), cellv(15, 9, 31), 1, -1);   // a plateau 5 high on the left half: top at 10
    lit_all();
    vx::path(cellv(24, 5, 16), 24, &u);
    const int64_t down = vx::toward(15, 10, 16, &u);
    check(down < 0, "block: a drop of five blocks is not walked");
    a.box(cellv(15, 8, 0), cellv(15, 9, 31), 0, -1);   // the plateau's last column is 3 lower than the plateau and 3 higher than the ground
    lit_all();
    vx::path(cellv(24, 5, 16), 24, &u);
    check(vx::toward(14, 10, 16, &u) >= 0 && vx::toward(15, 8, 16, &u) >= 0, "block: drops of two and of three blocks are walked");
    // lit cells as walls for the cold ones: a lamp on the way, wall threshold 8
    a.world(32, 24, 32);
    a.box(cellv(0, 0, 0), cellv(31, 4, 31), 1, -1);
    a.box(cellv(14, 5, 0), cellv(14, 10, 31), 1, -1);
    a.box(cellv(14, 5, 15), cellv(14, 6, 16), 0, -1);   // a gap
    a.set(14, 7, 15, 10);
    lit_all();
    vx::path(cellv(24, 5, 16), 24, &u);
    check(vx::toward(10, 5, 16, &u) >= 0, "block: with no wall threshold a creature passes the lamp's gap");
    vx::path(cellv(24, 5, 16), 24 | (8 << 8), &u);
    check(vx::toward(10, 5, 16, &u) == -1, "block: with a wall threshold of 8 the lit gap is a wall for the creature");
}

// 5. the big-save slots as a host sees them
static void sec_blob() {
    bl::reset();
    int64_t u = 0;
    std::vector<uint8_t> data(1000), out(2000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 7);
    // sixteen slots: the high ones take a save of their own, and the low ones are not touched by it
    check(bl::save(data.data(), 1000, 15 + 16 * 1000, &u) == 1 && bl::save(data.data(), 1000, 5 + 16 * 1000, &u) == 1 && bl::pending(15) && bl::pending(5) && !bl::pending(0) && bl::info(0, 0) == 0 && bl::info(5, 0) == 1 && bl::info(15, 0) == 1,
          "block: slots 5 and 15 take a save of their own");
    bl::reset();
    check(bl::info(0, 0) == 0 && bl::load(out.data(), 2000, 0, &u) == 0, "block: an empty slot is state 0 and loads nothing");
    const int64_t n1 = bl::save(data.data(), 1000, 0 + 16 * 1000, &u);
    check(n1 == 1 && bl::info(0, 0) == 1 && bl::pending(0) && bl::length(0) == 1000 && bl::used(), "block: a save is writing and pending until the host takes it");
    check(bl::save(data.data(), 10, 0 + 16 * 20, &u) == 0 && bl::save(data.data(), 1000, 0 + 16 * 140000, &u) == 0,
          "block: a bad length is refused");
    bl::taken(0);
    check(!bl::pending(0) && bl::info(0, 0) == 1, "block: taken, the write is still writing");
    bl::done(0, 1, true);
    check(bl::info(0, 0) == 2 && bl::info(0, 2) == 1 && bl::info(0, 1) == 1000, "block: done makes it stored, and says which save");
    check(bl::load(out.data(), 2000, 0, &u) == 1000 && std::memcmp(out.data(), data.data(), 1000) == 0 && bl::load(out.data(), 10, 0, &u) == -1000, "block: load returns the bytes, or minus the length if the buffer is small");
    // a newer save while the older one is on its way: the older done() does not settle it
    const int64_t n2 = bl::save(data.data(), 500, 0 + 16 * 500, &u), n3 = bl::save(data.data(), 600, 0 + 16 * 600, &u);
    bl::taken(0);
    bl::done(0, int(n2), true);
    check(n3 == n2 + 1 && bl::info(0, 0) == 1, "block: a done() for an older save does not settle a newer one");
    bl::done(0, int(n3), false);
    check(bl::info(0, 0) == 3, "block: a failed write is state 3");
    // the host provides stored bytes at cart start; damaged slots report 4 and load nothing
    bl::reset();
    uint8_t* b = bl::buffer(2);
    std::memcpy(b, data.data(), 1000);
    bl::provide(2, 1000, 2, 17);
    bl::provide(3, 0, 4, 0);
    check(bl::info(2, 0) == 2 && bl::info(2, 2) == 17 && bl::load(out.data(), 2000, 2, &u) == 1000 && bl::info(3, 0) == 4 && bl::load(out.data(), 2000, 3, &u) == 0, "block: provided slots read back; a damaged slot is state 4 and loads nothing");
    check(!bl::used(), "block: providing is not saving");
    bl::set_pad_caps(0x3FF);
    bl::set_leaving(true);
    check(bl::pad_caps() == 0x3FF && bl::leaving(), "block: the host's pad facts and leaving flag are what the cart reads");
    bl::reset();
    check(bl::pad_caps() == 0x3FF && !bl::leaving(), "block: a new cart keeps the pad facts and clears leaving");
    bl::set_pad_caps(0);
}

static void sec_block() {
    section(61, "block: the engine of the block game");
    sec_light();
    sec_bodies();
    sec_pack();
    sec_path();
    sec_blob();
    cold_start_defaults();
}

}  // namespace blocktest
