// console_vox_region.hpp - what the player built in an endless block world, kept by region (docs/guide/40-console/00-ember-pocket.md "Endless worlds", "Remembering").
//
// A region is 32 x 32 pieces = 512 x 512 blocks. The core owns the bytes and the checks; a host only stores opaque bytes under a key (world, rx, rz), two copies
// and a check sum, and answers. The same bytes are written on every host. The conversation (nothing here touches a file):
//
//   host:  ec_reg_attach(1) after the cart is loaded (without it the changes are kept in memory only, as always)
//   core:  asks (ec_reg_next) for a load of a region, a write of a region (bytes), or the erasing of a world
//   host:  ec_reg_loaded(world, rx, rz, status, len) with the bytes in ec_reg_buffer(); ec_reg_written(world, rx, rz, counter, status); ec_reg_erased(world, ok)
//
// A region is loaded before the window needs a piece in it (the piece is not made until then, so vox_ready tells the truth). Only a region with changes the
// player made is written, at most every 30 seconds (1,800 ticks) and when the host says flush (the game stops, pauses, goes to the background).
// Payload of a region (all numbers little endian, v = a number in 7 bit groups):
//   "ER" 1 | world i64 | rx i32 | rz i32 | v pieces | per piece (ascending index = (cz & 31) * 32 + (cx & 31)): v index delta (index - last - 1),
//   v length, runs, v farmask (16 bits), per set bit h (0..64) and block (0..127)
// runs: per run v gap, v block (0 air, 1..127), v length; the cell number is (x * 16 + z) * 64 + y of the piece, strictly ascending.
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ember::console::vox {

constexpr int kRegSide = 32;                    // pieces a region is wide
constexpr int kRegMaxBytes = 2 * 1024 * 1024;   // the most a region's bytes may be (also the most the core takes from a host)
constexpr int64_t kRegTotalBytes = int64_t(64) * 1024 * 1024;   // the most all the regions of one cart may take on the card or in the browser's store (both copies of every region, all worlds; the same number on every host)
constexpr int kRegSaveTicks = 1800;             // at most one save of changed regions in this many ticks (30 seconds at 60 ticks a second)

// request kinds (ec_reg_next)
enum { kRegNone = 0, kRegLoad = 1, kRegWrite = 2, kRegErase = 3 };
// vox_saved bits
enum { kSavedOpen = 1, kSavedFull = 2, kSavedDamaged = 4, kSavedLost = 8, kSavedLimit = 16 };
// the status of reg_written that means the cart's total (kRegTotalBytes) is reached: a region that is not stored yet is not stored (what is stored is never touched)
constexpr int kRegWroteLimit = 6;

typedef std::vector<std::pair<uint16_t, uint8_t>> Edits;   // cell number in the piece, block (0 air)

// the core's side
void reg_attach(bool on);
bool reg_attached();
void reg_cold_start();                                     // a cart starts: a world number the cart before named and never used is not this cart's
void reg_tick();                                           // every tick: loads, saves, unloads
void reg_set_world(int64_t id);                            // the world number the next vox_endless uses (default: the seed)
void reg_open_world(int64_t seed);                         // an endless world was made
void reg_close_world();                                    // before the window is freed: changed regions are queued for writing
int64_t reg_erase_world(int64_t id);
int64_t reg_saved();
bool reg_piece_ok(int64_t cx, int64_t cz);                 // the piece's region is here (a piece is not made before)
bool reg_cell_ok(int64_t fx, int64_t fz);                  // the same for far cell (fx, fz)
void reg_note(int64_t cx, int64_t cz);                     // the cart wrote a cell of this piece
bool reg_take(int64_t cx, int64_t cz, Edits* out);         // the changes kept for a piece that is not here (they are the window's from now on)
bool reg_put(int64_t cx, int64_t cz, const Edits& e, int slot);   // a piece that is leaving: its changes (and what its far cells look like) are kept
bool reg_far_override(int64_t fx, int64_t fz, int* h, int* id);   // far cell of a piece with changes that is not in the window
int64_t reg_edit_count();                                  // changed cells kept for pieces that are not in the window
const char* reg_take_message();                            // a line for the log (or null)
void reg_flush();                                          // save everything that changed now (the game stops, pauses, goes away)
bool reg_busy();                                           // something is queued, being written, or waiting to be written
// the host's side
int reg_next(int64_t out[6]);                              // 0 nothing; else the kind; out: world, rx, rz, counter, length, 0
const uint8_t* reg_req_data();                             // the bytes of the write just returned by reg_next (valid until the next call)
uint8_t* reg_buffer();                                     // kRegMaxBytes of room for a load
void reg_loaded(int64_t world, int64_t rx, int64_t rz, int status, int len);   // 0 none stored, 1 stored, 2 damaged, 3 could not be read (asked again later)
void reg_written(int64_t world, int64_t rx, int64_t rz, int64_t counter, int status);   // 1 safe, 0 failed, 2 the store is full, 3 refused (the region is damaged), 6 the cart's total is reached
void reg_erased(int64_t world, int ok);
// for the tests
struct RegStats { int64_t loads = 0, writes = 0, bytes_written = 0, regions = 0, dirty = 0, decoded = 0, rejected = 0, worst_decode_ns = 0, worst_save_ns = 0, worst_tick_ns = 0; };
RegStats reg_stats();
void reg_test_knob(int which, int value);   // 1 a changed region is saved whatever (and a looked-at one too): the control of "land that was only looked at writes nothing"; 2 the loader does not check; 3 the interval in ticks; 4 every loaded region is written at each save, changed or not: control; 5 the most packed bytes kept in memory (a small number: the control of the cap)
bool reg_test_has(int64_t rx, int64_t rz);   // the region is in memory
bool reg_parse_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::vector<std::pair<int, Edits>>* out);
// the codec, for the tests and the fuzz
bool reg_validate(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz);
void reg_encode_for_test(int64_t world, int64_t rx, int64_t rz, const std::vector<std::pair<int, Edits>>& pieces, std::vector<uint8_t>* out);

}  // namespace ember::console::vox
