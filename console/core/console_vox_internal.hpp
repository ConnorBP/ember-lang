// console_vox_internal.hpp - what the files of the block renderer share (console_vox.cpp, console_vox_light.cpp,
// console_vox_pack.cpp, console_vox_path.cpp, console_body.cpp). Not for the natives or the tests.
#pragma once
#include "console_vox.hpp"

namespace ember::console::vox {

State& mut();                                  // the one State
inline bool is_air(int v) { return (v & 0x80) != 0; }
inline int emit_of(int id) { return (mut().blk[id].flags >> kFlagEmitShift) & 15; }
inline bool liquid_id(int id) { return (mut().blk[id].flags & kFlagLiquid) != 0; }
inline int64_t cell_index(int64_t x, int64_t y, int64_t z) { return (x * mut().sz + z) * mut().sy + y; }

// ---- light (console_vox_light.cpp) ----
void light_new_world();                        // everything is sky, the world needs a relight
void light_restart();                          // cells were written without repair: relight everything
bool light_fresh();
// Writes block `id` (0 = air) at the cell, repairing the light and the column covers when the world is lit. Returns the cells
// the repair visited (the caller charges 2 each).
int64_t light_change(int x, int y, int z, int id);
void light_recover(int64_t col);               // recompute the cover of one column
void light_rebuild_covers();                   // recompute every cover
void light_free();
// the darkness of an air cell value (0x80 | lamp << 3 | sky) at the current night, in 1/64 steps of the light table
int dark_of(int cellv);
uint8_t level_of(int darkness);                // the light plane level 0..100 for a darkness (clamped)
void light_set_night(int night);               // rebuilds the 128-entry table when it changes

// ---- changes (console_vox_pack.cpp) ----
void pack_reset();                             // new world: forget everything recorded
void note_change(int x, int y, int z);         // a cell was written by the cart (cheap when nothing is recorded)

// the cell writer the natives and unpack share: sets block `id`, keeps the column heights and the light. Returns the old
// block (0 for air), or -1 if the cell is outside the world. `*units` gets the charge.
void rebuild_columns(int64_t* units);          // after raw writes: every column height and cover again
int64_t write_cell(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units);

}  // namespace ember::console::vox
