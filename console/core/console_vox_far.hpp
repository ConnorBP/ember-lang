// console_vox_far.hpp - the far map of an endless block world (console_vox_far.cpp). Pure core code, no GL.
#pragma once
#include <cstdint>

namespace ember::console::vox {

constexpr int kFarW = 256;            // cells each way (a cell is 4 x 4 blocks: the map covers 1,024 blocks, wrapping like the window)
constexpr int kFarRows = 288;         // texture rows: 256 of cells (x), then 32 of the largest height of each 8 x 8 cells
constexpr int kFarTurns = 160;        // turns of the walk over the far map (the GLSL has the same)
constexpr int kFarNear = 96;          // blocks of real blocks before the far map takes over (the seam lies in the last kFarBand of them)
constexpr int kFarBand = 12;
constexpr int kFarStepCells = 64;   // cells (or coarse calls) a tick at most, besides the budget: a cheap rule bought thousands of cells in a tick (51 ms on the handheld at a start or after a long jump)
constexpr int kFarDisc = 123;            // cells: what a ray of 480 blocks can meet (120 cells, and 1.4 for where the eye stands in its cell and the ray's end in the last one; the rest is the time the next cells take): made exact before the corners of the square
constexpr int64_t kFarTickBudget = 50000;   // units a tick for the far map (about 0.25 ms on the handheld); twice that while the first rings are made
constexpr int64_t kFarRideBudget = 70000;   // ... and the most while the camera goes fast and the rule is dear (far_step): about 0.35 ms on the handheld
constexpr int64_t kFarSlow = 205;           // 1/4,096 block a tick, 3 blocks a second: a camera that goes faster gets no exact cells beyond the round view
constexpr int kFarBytes = kFarW * kFarRows * 4;
constexpr int kFarLog = 16384;        // texels that changed, remembered for the hosts (a power of two)
constexpr int kFarRowMin = 24, kFarColMin = 24;   // a row (a column) with more changed texels than this is sent whole

// What the author's `@far fn(x, z) -> i64` is asked: the block (x, z) in the middle of a cell. *out = far(h, block); false when it failed.
typedef bool (*FarRule)(void* ctx, int64_t x, int64_t z, int64_t* units, int64_t* out);
struct FarProf { int64_t units = 0, calls = 0, steps = 0, ns = 0, worst_ns = 0, worst_take = 0, sync_ns = 0, sun_ns = 0; };   // sync_ns: the cells taken from the real land, sun_ns: the sweep of the sun's byte (both in ns)

void far_free();                          // the world goes
void far_set_active(bool on);             // the cart has an @far function (the runtime sets it at load, endless worlds only)
bool far_active();
bool far_active_xz(int64_t* x, int64_t* z);   // the author's rule is running: the block it is asked for
int64_t far_rule_now();                       // ... and the rule number of the region of its cell
// The tick's work: the pieces that are whole give their cells, then the rings, nearest first, coarse first, until `budget` units are spent (a call of the rule may pass it).
// Returns the units spent. Resumable: the cursor is kept.
int64_t far_step(int64_t budget, FarRule rule, void* ctx);
int far_ok_cells();                       // all cells within this many cells (Chebyshev) of the camera cell hold a world cell (-1: none)
int far_ok_exact();                       // ... and are not coarse
int far_ok_round();                       // all cells at most this far from the camera cell, as the crow flies, are exact (kFarDisc: the whole view; -1: none)
int far_round_looked();                   // tests: the same, looked at cell by cell
int far_sun_wrong(int* looked);           // tests: cells in swept rows whose sun's byte is not the one worked out cell by cell (looked: how many were compared)
const uint8_t* far_data();                // kFarW x kFarRows texels of 4 bytes (r height, g block, b sun, a lamp), row = the cell's x & 255, texel = z & 255; rows 256.. the groups of 8 x 8
uint32_t far_stamp();                     // raised whenever a texel changes
struct FarRect { int x, y, w, h; };      // texels of the map: x the column (z slot), y the row (x slot or 256 and on), w, h their number
// What a host that holds the map as it was at stamp `seen` is owed, as rectangles: a row (a new row of cells), a column of the cell rows (one texel wide, 256 high), runs of single texels.
// Returns their number (0: none); -1 when it must send the whole map (the stamp is too old for the log, or more than `max` rectangles).
int far_rects(uint32_t seen, FarRect* out, int max);
int far_dirty_rows(uint32_t seen, int* first);   // the rows (from *first, that many) that changed since stamp `seen`; 0 when none
int64_t far_pack(int64_t h, int64_t block);      // what `far(h, block)` returns
const FarProf& far_prof();
void far_prof_reset();
int64_t far_worst_ns_take();
void far_forget();                        // tests: every cell is forgotten
void far_test_knob(int value);            // TESTS ONLY: 1 the map is read one cell to the east, 2 the wrap of the cells is left out

// The walk over the far map (the GLSL twin is in shader_glsl.cpp far_glsl). from, dir: counted from home as the near walk's; t0 where it starts, tend where it must stop; E the ints
// of end_frame (7: the ok cells in the low 8 bits, the near view in blocks above them).
struct FarHit { bool hit = false; int side = 0, id = 0, y = 0, cx = 0, cz = 0, dcx = 0, dcz = 0, sun = 0, lamp = 0; float t = 0; };   // cx, cz: the cell counted from home; dcx, dcz: 128 + cell - the eye's cell
bool far_walk(float fx, float fy, float fz, float dx, float dy, float dz, float t0, float tend, const int* E, FarHit* h);
float far_square_exit(const int* E, float fx, float fz, float qx, float qz, float ix, float iz);

}  // namespace ember::console::vox
