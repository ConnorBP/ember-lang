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
// player made is written, at most every 30 seconds (1,800 ticks), when the cart calls blob_save (at most once a second: the blob waits for them), and when the host says flush (the game stops, pauses, goes to the background).
// Payload of a region (all numbers little endian, v = a number in 7 bit groups):
//   "ER" 1 | world i64 | rx i32 | rz i32 | v pieces | per piece (ascending index = (cz & 31) * 32 + (cx & 31)): v index delta (index - last - 1),
//   v length, runs, v farmask (16 bits), per set bit h (0..64) and block (0..127)
// runs: per run v gap, v block (0 air, 1..127), v length; the cell number is (x * 16 + z) * 64 + y of the piece, strictly ascending.
// A region built in under a land rule other than 1 (@land(2), docs/guide/40-console/00-ember-pocket.md "Changing the land") is written as format 4: "ER" 4 | world | rx | rz | v rule (2 or more) | u8 flags
// (1 the changes hold running liquids as in format 3, 2 the things section follows) | the pieces as above | the things section if flag 2. A region of rule 1 (every file of format 1 to 3 is) is written
// exactly as before, byte for byte. A program that knows formats up to 3 treats a format 4 file as a newer one: it makes the land there new and never writes the file.
// A region gets its rule when the first change or thing is put in it (the cart's newest at that moment); one never changed takes the newest each time.
// A region with things (console_vox_things.inc, docs/planning/design_SLEEPING_THINGS.md) is written as format 2: the same bytes up to the end of the pieces, but with "ER" 2,
// and after the pieces a second section: v clock (the world's tick when the region was written), v pieces with things, per piece (ascending index): v index delta, v count (1..64),
// per thing: u8 kind (1..255), u16 place (x | z << 4 | y << 8: x and z inside the piece, y 0..127), four words as zig-zag varints of 64 bits, v ticks since the thing last ran (at the clock).
// At most 8,192 things a region. A region without things is written as format 1, byte for byte as before; a format 1 file reads as it always did.
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ember::console::vox {

constexpr int kRegSide = 32;                    // pieces a region is wide
constexpr int kRegMaxBytes = 2 * 1024 * 1024;   // the most a region's bytes may be (also the most the core takes from a host)
constexpr int64_t kRegTotalBytes = int64_t(64) * 1024 * 1024;   // the most all the regions of one cart may take on the card or in the browser's store (both copies of every region, all worlds; the same number on every host)
constexpr int kThingsPiece = 64;                // things a piece holds, at most
constexpr int kThingsRegion = 8192;             // things a region holds, at most
constexpr int kThingsTotal = 65536;             // things of one cart in memory (awake and asleep), at most
constexpr int kThingsNear = 1024;               // the longest list thing_near makes
constexpr int kRegSaveTicks = 1800;             // at most one save of changed regions in this many ticks (30 seconds at 60 ticks a second)

// request kinds (ec_reg_next)
enum { kRegNone = 0, kRegLoad = 1, kRegWrite = 2, kRegErase = 3, kRegList = 4 };
constexpr int kWorldsMax = 1024;   // the most worlds a list holds
// vox_saved bits
enum { kSavedOpen = 1, kSavedFull = 2, kSavedDamaged = 4, kSavedLost = 8, kSavedLimit = 16 };
// the status of reg_written that means the cart's total (kRegTotalBytes) is reached: a region that is not stored yet is not stored (what is stored is never touched)
constexpr int kRegWroteLimit = 6;
constexpr int64_t kUnsavedEver = int64_t(1) << 40;   // vox_unsaved of a region that cannot be stored at all (damaged, or too many changes)

typedef std::vector<std::pair<uint16_t, uint16_t>> Edits;   // cell number in the piece, block (0 air); running liquid (format 3): block | its state << 7 | 1 << 15 when the land has air there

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
int64_t reg_unsaved(int64_t x, int64_t z);                 // vox_unsaved: for how many ticks the region of block (x, z) has changes that are not stored (0: all of it is)
void reg_set_newest(int n);                                // the cart's newest land rule (@land(2)); 1 without a number
int reg_newest();
void reg_set_cap(int n);                                  // vox_land(n): the next vox_endless world uses rule n (at most the newest) for all land nobody has changed; 0 or none: the newest
int reg_cap();                                            // the same for the world in play
int reg_rule_of_piece(int64_t cx, int64_t cz);             // the rule the piece is made with: its region's number (a region that was never changed takes the newest; one above the newest gets the newest)
int reg_rule_of_cell(int64_t fx, int64_t fz);              // the same for far cell (fx, fz)
int reg_land_of_region(int64_t rx, int64_t rz);            // for the tests: the number the region holds (0 none yet)
bool reg_piece_ok(int64_t cx, int64_t cz);                 // the piece's region is here (a piece is not made before)
bool reg_cell_ok(int64_t fx, int64_t fz);                  // the same for far cell (fx, fz)
void reg_note(int64_t cx, int64_t cz);                     // the cart wrote a cell of this piece
bool reg_take(int64_t cx, int64_t cz, Edits* out);         // the changes kept for a piece that is not here (they are the window's from now on)
bool reg_put(int64_t cx, int64_t cz, const Edits& e, int slot);   // a piece that is leaving: its changes (and what its far cells look like) are kept
bool reg_far_override(int64_t fx, int64_t fz, int* h, int* id, int* lamp);   // far cell of a piece with changes that is not in the window
int64_t reg_edit_count();                                  // changed cells kept for pieces that are not in the window
const char* reg_take_message();                            // a line for the log (or null)
void reg_flush();                                          // save everything that changed now (the game stops, pauses, goes away)
bool reg_busy();                                           // something is queued, being written, or waiting to be written
// the things (console_vox_things.inc): the calls of the natives (every number is an i64; `*units` gets the work done) and the window's two moments
int64_t thing_put(int64_t kind, int64_t x, int64_t y, int64_t z, int64_t a, int64_t b, int64_t c, int64_t d, int64_t* units);   // id (1 or more), 0 when refused (no piece there, table full)
int64_t thing_get(int64_t id, int64_t field, int64_t* units);              // field 0 kind, 1..3 place, 4..7 words, 8 ticks since it last ran; 0 for an id that is gone
int64_t thing_set(int64_t id, int64_t field, int64_t value, int64_t* units);   // 1 done, 0 refused (field 4..7 words, 8 ticks, 1..3 moves it; a move into a piece that is not here or is full is refused)
int64_t thing_del(int64_t id, int64_t* units);                             // 1 removed, 0 it was gone
int64_t thing_near(int64_t x, int64_t z, int64_t r, int64_t kind, int64_t* units);   // how many awake things of this kind (0: any) are within r blocks; nearest first, then by id
int64_t thing_nth(int64_t i, int64_t* units);                              // the id of the i-th of the last thing_near (0 past the end)
void things_sleep(int64_t cx, int64_t cz);                                 // a piece leaves the window: its things go to sleep in its region
void things_wake(int64_t cx, int64_t cz);                                  // a piece comes into the window: the things that slept in its region are awake (with new ids)
void wake_set_active(bool on);                                             // the cart has a @wake function (set every tick by the runtime); without one things wake unchanged
void things_ready(int64_t cx, int64_t cz);                                 // the piece is ready: its things are asked for (called by the window)
bool wake_take(int64_t* id, int64_t* kind, int64_t* slept);                // the next thing to wake: false when none waits. The ticks it slept are the clock minus when it last ran
void wake_done(int64_t id);                                                // the cart's function for it returned: it has run now (thing_get field 8 is 0)
int64_t wake_pending();                                                    // things that wait for their @wake (they are hidden from thing_near until then)
void wake_discard();                                                       // everything that waits wakes unchanged
void things_sleep_all();                                                   // the world is closing: every awake thing goes to sleep in its region
int64_t things_awake();                                                    // for the tests: things awake
int64_t things_asleep();                                                   // for the tests: things asleep in memory
int64_t things_clock();                                                    // for the tests: the world's tick count
// the host's side
int reg_next(int64_t out[6]);                              // 0 nothing; else the kind; out: world, rx, rz, counter, length, 0
const uint8_t* reg_req_data();                             // the bytes of the write just returned by reg_next (valid until the next call)
uint8_t* reg_buffer();                                     // kRegMaxBytes of room for a load
void reg_loaded(int64_t world, int64_t rx, int64_t rz, int status, int len);   // 0 none stored, 1 stored, 2 damaged, 3 could not be read (asked again later)
void reg_written(int64_t world, int64_t rx, int64_t rz, int64_t counter, int status);   // 1 safe, 0 failed, 2 the store is full, 3 refused (the region is damaged), 6 the cart's total is reached
void reg_erased(int64_t world, int ok);
void reg_listed(int status, int count);                    // the answer to a list (kRegList): status 1 and count world numbers as little endian 64 bit words in reg_buffer(); 0 failed (asked again later)
int64_t reg_world_count();                                 // vox_world_count: the worlds stored (-1 while the host has not answered, 0 without a host)
int64_t reg_world_nth(int64_t i);                          // vox_world_nth: the i-th world number, ascending (0 past the end or while not here)
// for the tests
struct RegStats { int64_t loads = 0, writes = 0, bytes_written = 0, regions = 0, dirty = 0, decoded = 0, rejected = 0, worst_decode_ns = 0, worst_save_ns = 0, worst_tick_ns = 0, worst_begin_ns = 0, worst_finish_ns = 0; };
RegStats reg_stats();
void reg_test_knob(int which, int value);   // 1 a changed region is saved whatever (and a looked-at one too): the control of "land that was only looked at writes nothing"; 2 the loader does not check; 3 the interval in ticks; 4 every loaded region is written at each save, changed or not: control; 5 the most packed bytes kept in memory (a small number: the control of the cap); 6 a piece that leaves forgets its things (the control of \"things survive leaving\"); 7 the loader does not check the things section
bool reg_test_has(int64_t rx, int64_t rz);   // the region is in memory
bool reg_parse_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::vector<std::pair<int, Edits>>* out);
// a thing as the file holds it (for the tests): the piece index, the kind, the place inside the piece, the words, the ticks since it ran
struct StoredThing { int piece = 0; int kind = 0, x = 0, y = 0, z = 0; int64_t w[4] = {0, 0, 0, 0}; int64_t ago = 0; };
bool reg_parse_things_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, std::vector<StoredThing>* out, int64_t* clock);
void reg_encode_things_for_test(int64_t world, int64_t rx, int64_t rz, const std::vector<std::pair<int, Edits>>& pieces, const std::vector<StoredThing>& things, int64_t clock, std::vector<uint8_t>* out);
// the codec, for the tests and the fuzz
bool reg_validate(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz);
void reg_encode_for_test(int64_t world, int64_t rx, int64_t rz, const std::vector<std::pair<int, Edits>>& pieces, std::vector<uint8_t>* out, int land = 1);
bool reg_land_of_bytes_for_test(const uint8_t* p, size_t n, int64_t world, int64_t rx, int64_t rz, int* land);   // the rule a file holds (1 for formats 1 to 3)

}  // namespace ember::console::vox
