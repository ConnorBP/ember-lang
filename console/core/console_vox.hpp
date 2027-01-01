// console_vox.hpp - the vox_* block renderer of the Ember Pocket console (docs/planning/plan_BLOCK_GAME.md section 1).
//
// The core holds a voxel world (one byte a cell: a block id 1..127, or bit 7 set for air, which then also holds its light:
// lamp light in bits 3..6, sky light in bits 0..2), 160 textures of 8x8 pixels, the look of 127 block kinds, a camera, a sky and
// one marked cell. The light (sky and lamps, repaired round every change) shades the picture through the console's light plane. vox_draw casts one ray a pixel over 160x72 (each ray fills two rows of the
// 160x144 screen) with integer arithmetic only, so every platform draws the same pixels. This header is the pure part:
// no framebuffer, no budget, no log. console_device.cpp registers the 16 natives (91 to 106) and calls these functions.
//
// Units: positions and sizes are 1/256 block, angles 4,096 to a turn (yaw 0 looks along +z, 1,024 along +x, positive
// pitch looks up), y is up. A cell is x | y << 8 | z << 16 (a world made by vox_new) or a wide place (a world made by vox_endless, see
// "places" below).
#pragma once
#include <cstdint>

namespace ember::console::vox {

constexpr int kViewW = 160;                 // rays across
constexpr int kViewRows = 72;               // rays down (each is two screen rows)
constexpr int kRays = kViewW * kViewRows;   // 11,520
constexpr int kTextures = 160;
constexpr int kBlocks = 128;
constexpr int kPics = 256;                  // vox_block and vox_icon also take the numbers 128 to 255: a picture alone (a thing of a satchel), never a block of the world
constexpr int kNoTex = 255;
constexpr int kFlagLiquid = 1, kFlagGlow = 2, kFlagHoles = 4, kFlagNoTarget = 8;
// vox_block flags: bits 4..7 are the light the block gives off (0..15), bits 8..13 its shape (kShape*: 0 a cube, 1 a cross, see below), bit 14 climbable, bits 16..19 how fast a sliding picture goes
// (the shapes 36..43: one texel every so many ticks, 0 the usual kSlideTicks).
constexpr int kFlagEmitShift = 4, kFlagShapeShift = 8, kFlagMask = 0x3FFF, kFlagSlideShift = 16;
constexpr int kSlideTicks = 12;             // a sliding picture that says nothing else moves one texel every this many frames
// The shape 1, a cross (flags | 256): in its cell stand two upright flat planes from corner to corner, each with the block's side picture (a clear texel lets the ray
// through, both sides show it); nothing on the top and the bottom. The block casts no hard shadow and no corner shade, and its picture is lit by its own cell. It is air to the light: sky light and lamp light go through it, and its cell holds the light that is there (State::xl).
constexpr int kShapeCross = 1;
inline bool flags_cross(int flags) { return ((flags >> kFlagShapeShift) & 63) == kShapeCross; }
// The shapes made of boxes: ONE table (console_vox.cpp kShapes, one or two boxes each, in sixteenths of a block) that both walks of the shaders, vox_draw, vox_pick, the bodies, the
// light and the sun read. q is a side in the order the look turns: 0 +z, 1 +x, 2 -z, 3 -x (yaw 0, 1024, 2048, 3072), so a cart places by q = ((yaw + 512) >> 10) & 3.
constexpr int kShapeSlabLow = 4, kShapeSlabHigh = 5;   // the lower and the upper half of the cell
constexpr int kShapeStairs = 8;    // + q: the lower half and, on the side q they rise to, the upper one
constexpr int kShapePanel = 12;    // + q: a thin upright panel on the side q (a closed door): to the sun a whole block
constexpr int kShapeLeaf = 16;     // + q: the same panel, but the sun goes through its cell (an open door, a ladder)
constexpr int kShapePost = 20;     // an upright post in the middle: the sun goes past it
// Shape numbers from 21 on are cubes (no boxes), and some of them are LOOKS (plan_LONG_LAND 5.8): 32 only the texels of glowing colours are at full strength (the others are lit like
// any block; the cell's light is the emit bits'), 36 + q the picture on top slides by the clock toward the side q (0 +z, 1 +x, 2 -z, 3 -x), 40 + q both. 33 is kept for clear glass.
// Walks, bodies, paths and light see a plain cube; the shaders' look table (row kLookFx) and vox_kind (bit 128) know the look; vox_draw (no chip) lights a glowing look as the glow it was.
constexpr int kShapeGlowTex = 32, kShapeSlide = 36, kShapeBoth = 40;
// 33 and 34 are CLEAR blocks (plan_LONG_LAND 5.7): glass (33, index 1.5) and ice (34, 1.31). Sky light, lamp light and the sun pass them, their own light lies in xl as for a plant; the shaders see
// a cube (the first walk stops there, a block that already had holes keeps them for a walk that does not know the look) and bend what lies behind it in the second pass (ec_see_glsl_boxes).
constexpr int kShapeClearGlass = 33, kShapeClearIce = 34;
inline int flags_look(int flags) { return (flags & kFlagLiquid) ? 0 : (flags >> kFlagShapeShift) & 63; }
inline bool flags_glowtex(int flags) { const int s = flags_look(flags); return s == kShapeGlowTex || (s >= kShapeBoth && s < kShapeBoth + 4); }
inline bool flags_clear(int flags) { const int s = flags_look(flags); return s == kShapeClearGlass || s == kShapeClearIce; }
inline bool flags_slide(int flags) { const int s = flags_look(flags); return s >= kShapeSlide && s < kShapeBoth + 4; }
inline int flags_slide_side(int flags) { return flags_look(flags) & 3; }
inline bool flags_glows(int flags) { return (flags & kFlagGlow) != 0 || flags_glowtex(flags); }
struct ShapeBox { uint8_t lo[3], hi[3]; };   // x, y, z in sixteenths, hi one past the end
struct Shape {
    uint8_t n = 0;          // boxes, 0: not a shape of boxes (a cube, a cross)
    ShapeBox box[2] = {};
    uint8_t closed = 0;     // the sides of the cell its boxes cover wholly (bit 0 -x, 1 +x, 2 -y, 3 +y, 4 -z, 5 +z: the faces of vox_pick): no light crosses them. Worked out from the boxes
    bool sun = false;       // to the sun map it is a whole block
};
extern const Shape (&kShapes)[64];
inline const Shape& shape_of(int flags) { return kShapes[(flags & kFlagLiquid) ? 0 : (flags >> kFlagShapeShift) & 63]; }   // a liquid has no shape
inline bool flags_boxes(int flags) { return shape_of(flags).n != 0; }
inline bool flags_open(int flags) { return flags_cross(flags) || flags_boxes(flags) || flags_clear(flags); }   // light goes through its cell (but for the closed sides) and lies in xl
constexpr int64_t kMaxCells = 4194304;      // 256 x 64 x 256
// Places. vox_new worlds: x | y << 8 | z << 16, each 0..255, so a place is 0 .. 2^24 - 1 and a negative number is a misuse. vox_endless worlds
// (the window of 256 x 256 columns, see "the endless window" below): a WIDE place, the sign bit set as the mark, then x in bits 0..27 and z
// in bits 35..62 (each a 28 bit whole number with a sign: -134,217,728 .. 134,217,727) and y in bits 28..34 (0..126; 127 is never made, so
// no place equals -1, which means "none"). The native at(x, y, z) makes the right one for the world there is. The two never meet: the
// old form is never negative, the wide form always is, and a world takes one of them.
constexpr int64_t kWideMin = -(int64_t(1) << 27), kWideMax = (int64_t(1) << 27) - 1;   // a wide place's x and z
constexpr int64_t kWinCols = 256;                // the window: columns each way (= pieces of 16 x 16 columns, 16 each way)
constexpr int64_t kPieceCols = 16;
constexpr int64_t kCamLimit = int64_t(1) << 36;  // the camera and the sprite anchor in 1/256 block: 2^28 blocks, the edge of the wide place
// The wide place of (x, y, z): x and z are clamped to the wide range, y to 0..126.
int64_t wide_place(int64_t x, int64_t y, int64_t z);
// Decodes a wide place (negative, not -1) into world coordinates; false for anything else.
bool wide_decode(int64_t v, int64_t* x, int64_t* y, int64_t* z);
constexpr int64_t kSky = 65535;             // depth16 of a pixel that shows sky or the far layer
constexpr int kFocal = 228;                 // focal length in half pixels: a 70 degree field of view across 160 (the default)
constexpr int kFocals[3] = {228, 305, 173};   // field of view 70, 55 and 85 degrees (vox_look flags bits 4..5)
constexpr int kRange = 128;                 // light: the darkness of an unlit cell, in 1/64 steps (each 16 is a step of x0.78)
constexpr int kSkyRange = 96;               // the same for the sky at the darkest night
constexpr int kTexRange = 8 * 256;          // textures within this euclid distance (1/256 block); beyond it the main colour

// Which native misused its arguments first (one log line each, reset with the device).
enum Misuse { kMNew, kMGet, kMSet, kMBox, kMBall, kMTex, kMBlock, kMMark, kMSpr, kMIcon, kMBody, kMPack, kMPath, kMLand, kMWindow, kMFlow, kMCount };

struct Block {
    uint8_t side = kNoTex, top = kNoTex;
    uint16_t flags = 0;
    uint8_t slide = kSlideTicks;   // ticks a texel of a sliding picture (flags bits 16..19)
    bool set = false;
    bool open = false;      // flags_open(flags)
    bool thin = false;      // the sun goes past it: a cross, a leaf, a post, glass
    bool clear = false;     // flags_clear(flags): light goes through; the horizon and the walks see a cube
    uint8_t closed = 0;     // shape_of(flags).closed
};

struct State {
    // the world
    int sx = 0, sy = 0, sz = 0;
    uint8_t* cells = nullptr;   // (x * sz + z) * sy + y
    uint8_t* top = nullptr;     // per column x * sz + z: 1 + the y of its highest block that is not liquid, 0 for none
    uint8_t* cover = nullptr;   // per column: 1 + the y of its highest block of any kind (what keeps the sky off), 0 for none
    // The light of a cross block (a plant) lets light through like air, so its cell has a light as an air cell has. The cell byte holds the block, so the
    // light is beside it: xl[i], a whole air byte (0x80 | lamp << 3 | sky), for the cells that hold a cross (a separate array). For the GPU there is a second
    // plane after the cells, xl_off bytes on (a whole number of texture rows; the same texture): the light plane, the cells as the light sees them (a cross
    // cell as the air it is, with xl's light), made at the time a row is sent (console_vox_gpu.cpp). xl_on: some block is defined as a cross (the texture has
    // the second plane then); a world without one is laid out as it always was.
    uint8_t* xl = nullptr;
    int64_t xl_off = 0;
    bool xl_on = false;
    bool closed_on = false;     // some block is defined with a shape that has a closed side: the light asks at every step
    bool boxes_on = false;      // some block is defined as a shape of boxes
    bool clear_on = false;      // some block is defined as a clear block (glass, ice)
    // textures and block looks
    uint8_t tex[kTextures][64];
    uint8_t texmain[kTextures];  // most common colour (ties: the lowest), 6 (MIST) for an empty texture
    uint8_t texrows[kTextures];  // the box of the texture's texels that are not clear, rows: bit 7 set when there is any, bits 0..2 the first row, bits 3..5 the last (what a cross shows beyond 9 blocks)
    uint8_t texcols[kTextures];  // the same box, columns: bits 0..2 the first, bits 3..5 the last
    bool texset[kTextures];
    Block blk[kBlocks];
    Block pic[kPics - kBlocks];         // the numbers 128 to 255: only vox_icon reads them (no cell can hold one, so nothing of the world asks)
    // camera, sky, mark
    int64_t cx = 0, cy = 0, cz = 0;
    int64_t yaw = 0, pitch = 0, dist = 16, look_flags = 0;
    int64_t sprite_dist = 16;           // what vox_look asked, 4 to 128: how far a sprite of a shader frame shows (dist, 4 to 32, is for the CPU renderer)
    int sky_high = 6, sky_low = 7, night = 0;   // night 0 (day) .. 15 (darkest)
    int focal = kFocal;
    int64_t lamp = 0;
    int64_t mark_cell = -1;             // the marked cell as the graphics side reads it: x | y << 8 | z << 16 of the PHYSICAL column (the window's), -1 for none
    int64_t mark_x = 0, mark_y = 0, mark_z = 0;   // the same in world places (set when the world is endless)
    bool mark_abs = false;              // an endless world has a mark (mark_cell is -1 while that place is outside the window)
    int mark_crack = 0, mark_col = 7;
    // the last vox_draw (vox_spr and vox_pick read it)
    bool drawn = false;                 // a vox_draw ran this tick
    bool shaded = false;                // vox_view ran this tick: the frame's camera is known, a shader draws the world (no depth row; sprites carry their distance)
    int64_t f_ex = 0, f_ey = 0, f_ez = 0, f_dist256 = 0;
    int64_t f_fx = 0, f_fy = 0, f_fz = 0, f_rx = 0, f_rz = 0, f_ux = 0, f_uy = 0, f_uz = 0;   // Q14 axes
    int f_night = 0, f_high = 6, f_low = 7, f_focal = kFocal;
    int64_t f_lamp = 0;
    uint16_t depth[kRays];              // view depth (1/256 block) of what each ray hit, kSky for none
    // the sprite anchor
    int64_t at_x = 0, at_y = 0, at_z = 0;
    // the endless window (vox_endless): the world is 256 x 64 x 256 cells laid out as any 256 x 64 x 256 world, and the cell of the world place (x, y, z)
    // lives at (x & 255, y, z & 255); console_vox_window.cpp keeps which pieces of 16 x 16 columns are in it
    bool endless = false;
    int64_t seed = 0;                   // what the cart gave vox_endless
    int last_face = 0;                  // the face the last vox_pick found (vox_face)
    bool misused[kMCount];
};

const State& state();   // read only, for the tests
uint8_t* mut_cells_for_test();   // the cells, writable: only for the tests that break the light on purpose

void reset();           // frees the world, forgets textures, looks, camera, mark (device_reset)
void begin_tick();      // clears `drawn` (device_begin_tick)
bool has_world();
int64_t world_hash();   // FNV-1a over the size and every cell, masked to 31 bits (ec_stat 17); 0 without a world
bool take_misuse(Misuse m);   // true the first time native m reports misuse since reset

// ---- world ----
// Returns the cell count, or 0 when the size is refused (and the old world stays).
int64_t new_world(int64_t sx, int64_t sy, int64_t sz, int64_t* units, bool same = false);
int64_t get(int64_t x, int64_t y, int64_t z);                    // block; 0 above the world; -1 beside or below it
int64_t set(int64_t x, int64_t y, int64_t z, int64_t id, int64_t* units, bool* bad);   // old block, or -1 if nothing was written
int64_t box(int64_t a, int64_t b, int64_t id, int64_t over, int64_t* units, bool* bad);
int64_t ball(int64_t c, int64_t r, int64_t id, int64_t over, int64_t* units, bool* bad);

// ---- light ----
// The light at a cell: lamp light in bits 0..3, sky light in bits 4..6; 0 for a block; -1 outside the world.
int64_t light_at(int64_t x, int64_t y, int64_t z);
// Advances a full relight by one slice (at most about 100,000 units). Returns true when the world is lit. The world is
// unlit after vox_new, after a big vox_box / vox_ball and after vox_unpack of many cells; vox_draw also advances it.
bool relight(int64_t* units);
bool lit();
// Light repair counters for the tests.
int64_t light_hash();                 // FNV-1a over every cell byte including the light
bool light_check();                   // true when a full relight would change nothing (finishes any pending relight first)

// ---- changes and saves (plan_BLOCK_GAME_FULL 4.2, 4.4) ----
// base(): from now on changes are recorded in chunks of 16 x 16 columns. tidy(): packs one changed chunk, returns how many
// are left. pack(): writes the packed changes at dst[at...]; returns the end, or minus the bytes needed, or kPackBusy when
// more than a few chunks are untidy. unpack(): checks everything, then applies it; returns the cells applied or -1.
constexpr int64_t kPackBusy = -(int64_t(1) << 40);
void base();
int64_t tidy(int64_t* units);
int64_t pack(uint8_t* dst, int64_t cap, int64_t at, int64_t* units);
int64_t unpack(const uint8_t* src, int64_t len, int64_t at, int64_t* units);

// ---- walking for creatures (plan_BLOCK_GAME_FULL 4.5) ----
// path(): breadth-first from the cell (x | y << 8 | z << 16) over standing places within r columns (r 1..24, bits 8..11 of
// r: lamp light at or above which a cell is a wall, 0 for none). toward(): the cell to step to from (x, y, z) to come
// closer, or -1. Returns the places reached and charges its units.
int64_t path(int64_t cell, int64_t r, int64_t* units);
void path_reset();   // the walk field belongs to one world: a new world or cart starts without one
int64_t toward(int64_t x, int64_t y, int64_t z, int64_t* units);

// ---- the endless window (console_vox_window.cpp; docs/guide/40-console/00-ember-pocket.md "Endless worlds") ----
// vox_endless(seed): a world without edges. Returns the cell count (always 256 x 64 x 256), 0 if memory is short. The camera chooses the 16 x 16
// pieces that are wanted (the piece of the eye and 8 each way west and north, 7 east and south); a piece is made when it is the nearest missing
// one, by the land rule, and forgotten when it leaves; the player's changes to it are kept (in memory) and put back when it returns.
int64_t endless_new(int64_t seed, int64_t* units, bool same = false);   // same: the world that is there is made again (its store was erased): what the cart said of it holds
// The land rule: called for a piece whose first column is (x0, z0); it writes with vox_set, vox_box, vox_ball inside that piece only. Returns
// false when the rule failed (the piece stays empty). *units is what it cost.
typedef bool (*LandRule)(void* ctx, int64_t x0, int64_t z0, int64_t* units);
// One tick's work: forgets the pieces that left, then makes the nearest missing wanted pieces until `budget` units are spent (at least one when
// any is missing). Returns the units spent; *made the pieces made. The caller's rule names a piece that costs over kLandSlow in the log.
constexpr int64_t kLandSlow = 1000000;
int64_t land_pump(int64_t budget, LandRule rule, void* ctx, int* made);
int64_t land_step(int64_t budget, LandRule rule, void* ctx, int* made);
constexpr int64_t kLandTickBudget = 150000;   // units a tick for making pieces: about 1 ms on the handheld (a sprint of 0.7 blocks a tick needs 0.7 pieces a tick at about 147,000 units for the example); one stage always runs when a piece is missing
int64_t land_step_worst_ns_take();   // the longest land_step call since the last call of this, in ns
bool land_busy();   // land_step is in the middle of a piece   // the same in stages (see console_vox_window.cpp): what the tick runs
// Where the time of making pieces goes (nanoseconds, summed since prof_reset; the worst piece's too): 0 the land rule, 1 the stored changes and the heights, 2 light, 3 evictions,
// 4 pieces made, 5 the worst piece in all (rule + heights + light)
struct Prof { int64_t ns[4] = {0, 0, 0, 0}, pieces = 0, worst_piece_ns = 0, worst_ns[3] = {0, 0, 0}, evict_worst = 0, evicted = 0, rule_units = 0, spent = 0, ev_visits = 0, add_visits = 0; double est[4] = {0, 0, 0, 0}; };
const Prof& prof();
struct LightSeeds;
LightSeeds* light_piece_seeds(int slot);
void light_piece_drop(LightSeeds* sd);
bool light_piece_remove_run(LightSeeds* sd, bool first, int64_t visits, int64_t* used);   // the removal of a leaving piece's light, in slices
bool light_piece_run(int sl, bool first, int64_t visits, int64_t* used);   // console_vox_light.cpp: a piece's light, `visits` cells at most a call; true when whole
extern int64_t g_light_prof_ns[8];   // light_piece_add: 0 resetting the columns, 1 the sky's seeds, 2 the sky's spread, 3 the lamps' seeds and borders, 4 the lamps' spread, 5 cells visited
void prof_reset();
bool land_active(int64_t* x0, int64_t* z0);   // a land rule is running: the piece it makes
int64_t land_rule_now();                      // ... and the rule number it is made with (its region's: console_vox_region.hpp), 1 when none runs
int64_t land_strays();                        // cells the last rule tried to write outside its piece (they are dropped)
// How many blocks round the camera are complete: every piece within it is in the window (and lit). 0 when the piece of the eye is missing.
int64_t ready_radius(int64_t* units);
int64_t ready_radius_at(int64_t cam_x, int64_t cam_z, uint32_t gen);   // as ready_radius for an eye at (cam_x, cam_z) in 1/256 block; gen > 0: a piece changed after stamp gen is not ready (a GPU copy made then does not hold it)
int64_t pick_face();                              // the face of the last vox_pick, numbered as in the bounded world's pick (0 -x, 1 +x, 2 bottom, 3 top, 4 -z, 5 +z)
// For the tests and the graphics side: the pieces in the window now, which piece is in a slot, and the slots changed since a stamp.
int win_pieces();
bool win_piece_at(int slot, int64_t* cx, int64_t* cz);   // slot = (x >> 4 & 15) << 4 | (z >> 4 & 15) of the physical column
uint32_t win_piece_stamp(int slot);                      // g_stamp when the piece's cells last changed as a whole (a piece made or forgotten, or a changed row)
int64_t win_edit_count();                                // the changed cells kept for pieces that are not in the window (console_vox_region.cpp)
void test_knob(int which, int value);                    // TESTS ONLY: breaks one rule on purpose so a test can show that it notices (see console_vox_window.cpp)                                // the player's changes kept for pieces that are not in the window
int64_t world_cell(int64_t x, int64_t y, int64_t z);     // the raw cell byte at a world place, -1 outside the world (or outside the pieces in the window)

// ---- looks ----
// art8x8: 64 values, 0..15 or 255 for '.'.
bool set_texture(int64_t t, const uint8_t* art8x8);
bool set_block(int64_t id, int64_t side, int64_t top, int64_t flags, int64_t* units);
void set_cam(int64_t x, int64_t y, int64_t z);
void set_look(int64_t yaw, int64_t pitch, int64_t dist, int64_t flags);
void set_sky(int64_t high, int64_t low, int64_t night, int64_t lamp);
bool set_mark(int64_t cell, int64_t crack, int64_t c);   // false: a bad cell (nothing changed)
void set_at(int64_t x, int64_t y, int64_t z);

// ---- drawing ----
struct DrawResult {
    int64_t steps = 0, lookups = 0, units = 0;
    bool ok = false;
};
// Fills the 72 x 160 colour buffer `cb` (palette indices) and `lv` (the light plane level 0..100 of each pixel). Advances an
// unfinished relight by one slice first.
void draw(uint8_t* cb, uint8_t* lv, DrawResult* r);
// The block the centre of the view points at within `reach` (1/256 block): cell | face << 24, or -1.
int64_t pick(int64_t reach, int64_t* units);

struct Sprite {
    const uint8_t* px = nullptr;   // sw * sh palette indices, 255 = clear
    int sw = 0, sh = 0, stride = 0;
};
// One call per sprite. `put(x, y, colour)` receives screen pixels (palette index 0..15, `lit` for full light).
struct SpriteSink {
    void* ctx;
    void (*put)(void* ctx, int x, int y, int colour, int level);   // level: the light plane level 0..100
    // for a world a shader draws (vox_view without vox_draw): there is no depth row to test against, so the pixel goes out with its own
    // view depth (1/256 block) and the picture decides. Null: put is used and the depth row of vox_draw tests.
    void (*put_z)(void* ctx, int x, int y, int colour, int level, int z) = nullptr;
};
// Returns the screen pixels drawn (0 when hidden or when no vox_draw ran this tick).
int64_t draw_sprite(const Sprite& s, int64_t w, int64_t h, int64_t flags, const SpriteSink& sink, int64_t* units);

// The colour of pixel (x, y) of the icon of block `id`, `big` for 16x16; -1 for none (no such block).
int icon_pixel(int64_t id, int x, int y, bool big);

// The 16 colours the cart shows, for the one place the renderer shades a colour itself (the sides of a block icon): rgb48 is 16
// x RGB, glow16 the glow of each slot (0 none), both null for the console palette (the fixed ramp kShade[1]). For any other
// palette the shade of a slot is the nearest colour to 0.62 of it among the darker slots that do not glow (unless it glows
// itself), so a green stays on its green ramp and wood on its brown one. Called by palette() and by every reset.
void set_base_palette(const uint8_t* rgb48, const uint8_t* glow16);
int icon_shade(int c);                   // the colour one step darker than c in the current palette

// Test hooks: helpers that must behave the same everywhere.
int64_t fl_shr(int64_t v, int n);       // floor(v / 2^n), no shift of a negative value
int64_t isqrt(uint64_t v);              // floor(sqrt(v))
void set_many(bool on);                 // measuring: big boxes and balls repair the light of all their cells at once (default on), or light the world again (off)
int16_t sinq(int64_t a);                // sin, 4,096 to a turn, Q14
int16_t cosq(int64_t a);
extern const uint8_t kShade[5][16];     // [level][colour]
extern const uint8_t kCrackRank[64];    // crack stage s breaks the texels with rank < 4 * s
extern const uint8_t kBayer[16];        // fog dither thresholds

}  // namespace ember::console::vox
