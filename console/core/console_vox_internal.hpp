// console_vox_internal.hpp - what the files of the block renderer share (console_vox.cpp, console_vox_light.cpp,
// console_vox_pack.cpp, console_vox_path.cpp, console_body.cpp). Not for the natives or the tests.
#pragma once
#include <utility>
#include <vector>

#include "console_vox.hpp"
#include "console_vox_far.hpp"

namespace ember::console::vox {

extern State g_vox_state;
inline State& mut() { return g_vox_state; }   // the one State (inline: the light's inner loops use it a dozen times a cell)
inline bool is_air(int v) { return (v & 0x80) != 0; }
inline bool open_id(int id) { return id > 0 && id < kBlocks && mut().blk[id].open; }   // a plant or a shape of boxes: light goes through its cell
// The light a column gives to the far map: the strongest emitter within four blocks under its top (the highest block that is not thin) and the top itself. What lies deeper (veins in a hill, buried
// lava) is not a lamp for the horizon. ytop: the y of the top block, -1 for an empty column.
inline int column_emit_top(const uint8_t* c, int ytop);
inline int emit_of(int id) { const Block& b = mut().blk[id]; return b.open ? 0 : (b.flags >> kFlagEmitShift) & 15; }   // a plant and a shape give no light
inline int column_emit_top(const uint8_t* c, int ytop) {
    int em = 0;
    for (int y = ytop; y >= 0 && y >= ytop - 4; --y) { const int v = c[y]; if (v != 0 && !(v & 0x80)) em = em > emit_of(v) ? em : emit_of(v); }
    return em;
}
// The byte that says what light is in a cell: an air cell's own byte, a cross or shaped cell's xl byte (always with bit 7: it is air to the light), a block's own byte.
inline int cell_lb(int64_t i) {
    const State& S = mut();
    const int v = S.cells[i];
    if ((v & 0x80) || v == 0 || !S.xl_on || !S.blk[v].open) return v;
    return S.xl[i] | 0x80;
}
inline bool liquid_id(int id) { return (mut().blk[id].flags & kFlagLiquid) != 0; }
inline int64_t cell_index(int64_t x, int64_t y, int64_t z) { return (x * mut().sz + z) * mut().sy + y; }

// ---- changes for the GPU (console_vox_gpu.cpp) ----
// Every writer of a cell calls touch_*: a 2,048 byte row of the cell array (one texture row) gets the current stamp. The stamp of a
// sync point is handed out by gpu_plan() and then raised, so a row is "changed since" a copy when its stamp is above that copy's.
extern uint32_t g_row_stamp[4096];
extern uint32_t g_piece_stamp[256];   // an endless world: the stamp of the last change of each piece of 16 x 16 columns (slot = (x >> 4) << 4 | z >> 4 of its physical columns); what the chip's copy is owed is sent a piece at a time
extern uint32_t g_piece_cols[256][32];   // ... and of each row of 16 columns in it: [x & 15] the columns x, [16 + (z & 15)] the columns z. What changed lies where a changed x meets a changed z: the chip is sent that rectangle, not the piece
extern uint32_t g_piece_bcols[256][32];  // ... the same for blocks alone. Where the light has a plane of its own (State::xl_on) the cells' plane is only asked which block a cell holds, so light that moves is owed to the light's plane only
extern uint32_t g_piece_blocks[256];  // ... and the last change of anything but light (the far map takes its cells from the blocks)
inline int piece_of_index(int64_t i) { return int((((i >> 14) & 255) >> 4) << 4 | (((i >> 6) & 255) >> 4)); }   // the piece of cell index i = (x * 256 + z) * 64 + y of the 256 x 64 x 256 window
extern uint32_t g_stamp;
extern bool g_world_moved;   // some cell changed since the last look at the highest block
extern bool g_heights_dirty;   // some cell changed since heights_sync() (the map of heights, console_vox_gpu.cpp)
inline void touch_light_idx(int64_t i) { if (mut().endless) { const int p = piece_of_index(i); g_piece_stamp[p] = g_piece_cols[p][(i >> 14) & 15] = g_piece_cols[p][16 + ((i >> 6) & 15)] = g_stamp; } g_row_stamp[(i >> 11) & 4095] = g_stamp; if (mut().xl_on) g_row_stamp[((i >> 11) + (mut().xl_off >> 11)) & 4095] = g_stamp;   // and the same row of the light plane
    g_world_moved = true; g_heights_dirty = true; }
inline void touch_idx(int64_t i) { if (mut().endless) { const int p = piece_of_index(i); g_piece_blocks[p] = g_piece_bcols[p][(i >> 14) & 15] = g_piece_bcols[p][16 + ((i >> 6) & 15)] = g_stamp; } touch_light_idx(i); }   // a block (or anything a writer does not name: only the light's own writers call the one above)
inline void touch_ptr(const uint8_t* p) { const State& S = mut(); touch_idx(S.xl && p >= S.xl && p < S.xl + S.xl_off ? p - S.xl : p - S.cells); }   // a cell, or a cross cell's light (xl)
inline void touch_light_ptr(const uint8_t* p) { const State& S = mut(); touch_light_idx(S.xl && p >= S.xl && p < S.xl + S.xl_off ? p - S.xl : p - S.cells); }   // only the light of an air cell (or of a cross cell, in xl) changed
void touch_range(int64_t i, int64_t n);   // cells i .. i + n - 1
void heights_kinds_changed();             // a block became a liquid or stopped being one (console_vox_gpu.cpp)
void touch_all();                         // a new world, a load: every row
void look_changed();                      // a texture or a block look changed
void unwant_skin();                       // a new world: the look table carries no smaller pictures until a shader asks again (want_skin)

// ---- the endless window (console_vox_window.cpp) ----
// The window keeps 256 pieces of 16 x 16 columns; the piece in the slot of a physical column (x, z) is world piece (rcx, rcz). g_win_nbr[slot] has bit d
// set when the piece across side d (0 +x, 1 -x, 2 +z, 3 -z) is in the window and is the world's neighbour (not a piece of another age in the next slot).
// The light and the walks cross a piece's border only when that bit is set; inside a piece nothing is asked.
extern uint8_t g_win_nbr[256];
extern int g_test_ready_cap;   // tests only: the most ready cells a call of an endless world is given (0: no cap, -1: none ready); knob 7 = 1: the chip's calls keep the live ready count (not cut to its copy)
extern int g_vox_knob[8];   // tests only
inline int win_slot(int px, int pz) { return ((px >> 4) << 4) | (pz >> 4); }
// the world column (x, z) -> its physical column, false when its piece is not in the window
bool win_locate(int64_t x, int64_t z, int* px, int* pz);
bool win_resident_slot(int slot);
bool win_slot_whole(int slot);   // resident and not in the middle of its making (ready)
// A cart's write while a land rule runs: only the piece being made may be written, raw (the light is made when the piece is whole).
bool land_mode();
int64_t land_set(int64_t x, int64_t y, int64_t z, int64_t id, bool* bad);
int64_t land_get(int64_t x, int64_t y, int64_t z);
int64_t land_fill(const int64_t lo[3], const int64_t hi[3], int id, int over, bool ball, int64_t bc[3], int64_t r, int64_t* units);
// a cell was written by the cart (physical column): kept for the piece it is in
void win_note(int px, int y, int pz);
void win_free();
void win_flow_note(int px, int y, int pz, int mode);   // running liquid wrote a cell (console_vox_flow.cpp)
bool win_cell_edited(int px, int y, int pz);
bool win_edited_cells(int slot, std::vector<uint32_t>* out);   // the changed cells of a piece: physical x | z << 8 | y << 16
bool win_collect_edits(int slot, std::vector<std::pair<uint16_t, uint16_t>>* v);   // the cells the cart wrote in the piece in a slot, with what they hold (false when none)

// ---- light (console_vox_light.cpp) ----
void light_new_world();                        // everything is sky, the world needs a relight
void light_restart();                          // cells were written without repair: relight everything
bool light_fresh();
// Writes block `id` (0 = air) at the cell, repairing the light and the column covers when the world is lit. Returns the cells
// the repair visited (the caller charges 2 each).
int64_t light_change(int x, int y, int z, int id);
struct ManyCell { uint8_t x, y, z, old; };      // a cell that was written, and the byte the light saw there before (air and plants: 0x80 | light)
void light_change_many(const std::vector<ManyCell>& list, int64_t* units);   // repairs the light after the cells were written raw
// The window's light (console_vox_light.cpp): a piece that came in (its columns hold cells and nothing else), a piece that goes (the light it gave
// to its neighbours is taken out first), and the whole window again.
void light_piece_add(int slot, int64_t* units);
struct LightSeeds;                              // the light a leaving piece gave across its borders
LightSeeds* light_piece_seeds(int slot);        // call while the piece is still in the window; free with light_piece_drop
void light_piece_remove(LightSeeds* s, int64_t* units);   // after the piece is gone from g_win_nbr
void light_piece_drop(LightSeeds* s);
void light_mark_fresh();                        // the (empty) window needs no relight
void light_column_cover(int64_t col);           // the cover of one column (recover_col)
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
int64_t write_cell(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units);   // world place
int64_t write_cell_phys(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units);   // physical column (the same in a vox_new world)
// the first byte of a column in the cell array, and the column's number for top[] and cover[]
inline int64_t col_index(int64_t x, int64_t z) { return x * mut().sz + z; }
int rescan_col(int64_t col, int from, int64_t* scanned);   // the highest block that is not liquid at or below `from`, as y + 1

}  // namespace ember::console::vox
