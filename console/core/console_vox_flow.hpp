// console_vox_flow.hpp - liquids that run (docs/planning/plan_FLOW.md): nothing runs until a cart calls vox_flow.
//
// A liquid is two block numbers of the cart: the SOURCE (the still water of the land, a bucket poured out: only the cart and the land rule write it) and the RUNNING one, which
// only the console writes. What runs is worked out from the sources and the solid blocks alone; whatever way it came about, the state it settles in is the same one:
//   value       64 where water stands or runs over a free cell (it falls); else the best of what the four neighbours give, less `cost` (64 / (reach + 1)) on open ground, half of it
//               along one bank (one side of the cell is solid), `chan` in a channel (at most two sides are not solid)
//   who gives   a source or running water that rests: on a solid block, on a full hollow, a source also on a source. It gives toward the nearest places within four steps where it can fall and that
//               lead on, and to every free side where there is none
//   hollows     every cell the water in c could come to, sideways and down, is its basin. A basin of at most `fill` cells that fits into 32 x 32 blocks is a hollow: it leads nowhere. A layer of a hollow
//               that has running water in it is full, and all of the hollow under it; it fills from the lowest layer up
// The state of a running cell is one byte, State::xl (the cell is shut to the light, so the byte is free): bits 0..6 the value, bit 7 full.
#pragma once
#include <cstdint>

namespace ember::console::vox {

constexpr int kFlowKinds = 2;
constexpr int kFlowRow0 = 320;          // the first of the 256 rows of the map of heights that say how high running liquid stands (row 320 + x, texel z: two surfaces of 16 bits)
constexpr int kFlowBasinMost = 1024;    // `fill` at most
constexpr int kHollowWide = 32;         // a hollow fits into so many blocks each way (so a change of a block matters within 48)
constexpr int kFlowWavePieces = 6;      // pieces that are looked through in one wave
constexpr int64_t kFlowTickUnits = 200000;   // the work of one tick, in units of a cart's tick (5.4 ns on the handheld, so 1.1 ms): nothing new is started beyond it (a basin that has begun is finished)
constexpr int64_t kFlowFreeUnits = 100000;   // what a tick may use without the cart paying for it: the rest is taken from the cart's next tick
constexpr int kFlowTickLooks = 256;     // cells one tick looks at
constexpr int kFlowTickNotes = 512, kFlowTickBoxes = 16;   // single cells and boxes the cart writes in a tick that are looked at by themselves; more: their pieces are looked through instead
constexpr int kFlowTickLamps = 2;       // cells a liquid that gives light comes to or leaves in one tick

bool flow_on();                         // some liquid runs in this cart
bool flow_run_id(int id);               // the block is a running liquid
bool flow_live();                       // running liquid is somewhere in the window
void flow_block_changed(int id);        // vox_block was called: whether it is a wall, a plant, a liquid
void flow_reset();                      // another cart
void flow_new_world(bool same);         // another world: nothing runs there until the cart calls vox_flow again (same: it is the world that was there, made again: its liquids stay)
// vox_flow: src runs as run. how: bits 0..3 the blocks it reaches on flat ground (1..7), bits 4..11 the ticks a block takes (4..255), bits 12..22 the largest hollow it fills (0..1,024 cells),
// bits 24..27 how much thinner a block of channel makes it, of 64 (0: as open ground), bits 28..39 the largest still body of the land (of cells no player changed) that runs out when something
// runs away from it (0: none does; endless worlds only), bit 40: flow_next tells every place it comes to. meets: a source it does not bear | the block both make << 8 (0: none; a block that is no part of a liquid).
// The same call again changes nothing; other numbers for the same two blocks count from now on
bool flow_define(int64_t src, int64_t run, int64_t how, int64_t meets);
int64_t flow_wrote(int x, int y, int z);   // (returns its price in units, which the write adds to its own) a cell (of the physical columns) was written by the cart: look at what is round it
int64_t flow_box(int x0, int y0, int z0, int x1, int y1, int z1);   // (price in units) the same for many cells at once
void flow_piece_in(int slot);           // an endless world: the piece is here with its cells and the player's changes
void flow_piece_out(int slot);          // it is about to leave
int64_t flow_tick();                    // one tick of the running; returns its units
// what stands at a place: 0 none, else the height in eighths (1..8) | 16 it falls | 32 a source | the way it runs << 8 (0 none, 1..8: +z, +z+x, +x, +x-z, -z, -z-x, -x, -x+z)
int flow_level(int64_t x, int64_t y, int64_t z);
int flow_level_phys(int px, int y, int pz);
int flow_dip(int64_t x, int64_t y, int64_t z, int64_t* units);   // (*units grows by the cells it walked over) a bucket is dipped in: the source's block, 0 for nothing. A source with two sources beside or under it stays, else it is gone
int64_t flow_next();                    // the next place where running liquid washed something away, two liquids made a block or (bit 40) it came to (-1: none); flow_was() what stood there, 0 for free air
int flow_was();
void flow_unpacked();                   // a bounded world was read from a pack: its running cells know nothing yet, all of it is looked at
void flow_draw_all();                   // the map's rows again, at once (heights_reset): a picture is made right after it, and without them all that runs would stand there as whole blocks
struct FlowStat { int64_t looks = 0, waves = 0, wrote = 0, levels = 0, basin = 0, ways = 0, worst_ns = 0, ns = 0, ticks = 0, wet = 0, list = 0, dropped = 0, light_ns = 0, look_ns = 0, hollow_ns = 0, map_ns = 0, note_ns = 0, scan_ns = 0, box_ns = 0, units = 0, worst_units = 0; };
FlowStat& flow_stat();
extern int g_flow_knob[8];              // tests only: 0 the most cells on a list (0: as ever); each of these breaks the engine on purpose: 1 what runs near a change is not looked at again, 2 what was known of
                                        // the hollows is kept over a change, 3 nothing is looked at when a piece comes in beside it, 4 a cell of land that is not here counts as a wall, 5 the state is not stored, 6 a tick has no budget, 7 a layer that rises overwrites what was put there meanwhile

}  // namespace ember::console::vox
