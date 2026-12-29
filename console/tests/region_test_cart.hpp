// region_test_cart.hpp - the cart the region tests run (a flat land, a far rule that says the same, commands from the test through the save slots) and the few
// helpers that talk to it. Shared by vox_region_test.cpp and vox_region_kill_test.cpp.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include "ember_console.hpp"

namespace region_cart {

// the cart: a flat land (stone to 18, earth at 19), a far rule that says the same, and a few commands from the test
// slot 0..: 1 camera x (block), 2 camera z, 11 the number of the command, 12 the command; 4.. its arguments; 30 vox_saved(), 31 the answer of a command
inline const char* const kCart = R"EMB(
global seed: i64 = 777;
global last: i64 = 0;
global bsv: u8[64];
fn rule_body(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, 18, z), 1, -1);
            vox_set(x, 19, z, 2);
        }
    }
}
@land
fn make(x0: i64, z0: i64) { rule_body(x0, z0); }
@far
fn look(x: i64, z: i64) -> i64 { return far(20, 2); }
// the things: an order free hash (the sum over the things of a mix of their kind, place and words; not their ids, not the ticks) and how many
fn things_hash() -> i64 {
    let n: i64 = thing_near(0, 0, 16000000, 0);
    let mut sum: i64 = 0;
    for (let mut i: i64 = 0; i < n; i += 1) {
        let id: i64 = thing_nth(i);
        let mut m: i64 = 7;
        for (let mut f: i64 = 0; f < 8; f += 1) { m = (m * 1000003 + thing_get(id, f)) & 1099511627775; }
        sum = (sum + m) & 1099511627775;
    }
    return (sum * 4099 + n) & 2147483647;
}
fn command() {
    let op: i64 = load(12);
    if (op == 1) { vox_box(at(load(4), load(5), load(6)), at(load(7), load(8), load(9)), load(10), -1); }
    if (op == 2) { vox_set(load(4), load(5), load(6), load(7)); }
    if (op == 3) { save(31, thing_put(load(4), load(5), load(6), load(7), load(8), load(9), load(10), load(13))); }
    if (op == 4) { save(31, things_hash()); save(32, thing_near(0, 0, 16000000, 0)); }
    if (op == 5) { save(31, thing_set(load(4), load(5), load(6))); }
    if (op == 9) { vox_world(load(4)); vox_endless(seed); }
    if (op == 13) { vox_land(load(4)); vox_world(load(5)); vox_endless(seed); }
    if (op == 14) { bsv[0] = 9; save(31, blob_save(bsv[..], 15 + 16 * 8)); save(34, blob_save(bsv[..], 4 + 16 * 8)); save(35, blob_info(15, 0)); save(36, blob_info(5, 0)); }
    if (op == 10) { save(31, vox_world_erase(load(4))); }
    if (op == 12) { vox_set(load(5), load(6), load(7), 7); bsv[0] = (load(4) & 255) as u8; save(31, blob_save(bsv[..], 3 + 16 * 8)); }
    if (op == 11) { for (let mut i: i64 = 0; i < 8; i += 1) { bsv[i] = ((load(4) >> (i * 8)) & 255) as u8; } save(31, blob_save(bsv[..], 3 + 16 * 8)); }
}
@on_tick
fn tick() {
    if (load(11) != last) { last = load(11); command(); }
    vox_cam(load(1) * 256 + 128, 40 * 256, load(2) * 256 + 128);
    vox_look(0, 0, 24, 0);
    save(30, vox_saved());
    save(33, blob_info(3, 0));
}
@entry
fn boot() {
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_block(7, 0, 0, 0);
    vox_block(9, 0, 0, 16 * 12);   // a lamp
    vox_sky(6, 7, 0, 0);
    vox_endless(seed);
}
)EMB";
constexpr int64_t kSeed = 777;

inline std::string g_src_override;   // a test that runs another cart than kCart sets this (empty: kCart)
inline bool load_cart() {
  const std::string src = g_src_override.empty() ? std::string(kCart) : g_src_override;
  ec_log_clear();
  ec_set_backend(std::getenv("REGION_BACKEND") ? std::atoi(std::getenv("REGION_BACKEND")) : 1);   // (1: the interpreter, 0: the compiler; the costs are printed with either)
  char* sb = ec_src_buffer(int(src.size()));
  std::memcpy(sb, src.data(), src.size());
  return ec_load(int(src.size()), 1) >= 0;
}
inline std::string log_text() { return std::string(ec_log_ptr(), size_t(ec_log_len())); }

inline int32_t* S() { return ec_saves(); }
inline int g_seq = 0;
inline void cmd(int op, int64_t a = 0, int64_t b = 0, int64_t c = 0, int64_t d = 0, int64_t e = 0, int64_t f = 0, int64_t g = 0) {
  int32_t* s = S();
  s[12] = op;
  const int64_t v[7] = {a, b, c, d, e, f, g};
  for (int i = 0; i < 7; ++i) s[4 + i] = int32_t(v[i]);
  s[11] = ++g_seq;
}
inline void cam(int64_t bx, int64_t bz) { S()[1] = int32_t(bx); S()[2] = int32_t(bz); }
int g_ticks = 0;

}  // namespace region_cart
