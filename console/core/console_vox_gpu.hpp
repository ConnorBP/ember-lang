// console_vox_gpu.hpp - the block world as seen by a shader (docs/planning/plan_GPU_SHADERS.md 2.6, 4.3, stage 5).
// Pure core code, no GL. It holds: the ray walk and the block's drawing (paint) and light, written once here in C++ (the CPU version of a shader
// that reads `vox`) and once in GLSL (shader_glsl.cpp); the camera a shader takes from vox_cam / vox_look; the 256 x 176 byte "look" table of
// textures and blocks a GPU needs; and the planner that decides which rows of the world go to which of three GPU copies.
#pragma once
#include <cstdint>

namespace ember::console::vox {

constexpr int kLookFx = 173;                // row 173: a block's look (shapes 32, 36 .. 43): bit 0 the picture on top slides, bits 1..2 toward which side, bit 3 only glowing texels are at full strength
constexpr int kKindGlowTex = 128;           // block_flags: shape 32 or 40 + q, only the texels of glowing colours are at full strength
constexpr int kLookSlide = 174;             // row 174: how many frames a sliding picture takes for a texel (console_vox.hpp Block::slide, never 0)
constexpr int kLookW = 256, kLookH = 560;   // rows 0..159 a texture's 64 pixels, 160 its main colour, 161 a block's side texture, 162 its top texture,
                                            // 163 its kind (block_flags), 167 .. 172 the boxes of its shape (kLookBoxes), 164 and 166 the box of a texture's texels that are not clear (rows, columns: see State::texrows), 165 1 for a texture that was made;
                                            // for a cart that calls vox_skin: 176 .. 335 the smaller pictures of built things, 336 .. 495 the four sheets of loose stuff and plants, 496 .. 559 the large soft patches (see look_pack)
constexpr int kLookBoxes = 167;             // rows 167 .. 169 the first box of a shaped block's x, y, z: the low end in sixteenths in bits 0..3, the high end less one in bits 4..7; rows 170 .. 172 the second, 15 in its first byte: none
constexpr int kKindBoxes = 64;              // block_flags: a shape of boxes (console_vox.hpp kShapes)
constexpr float kInnerNormal = 0.998f;      // how long the normal of a hit's face is when the face lies inside its cell (a slab's top), else 1: its whole part is 0, so the light is read from the block's own cell, not from the one in front
constexpr int kKindClear = 192;             // block_flags: shape 33 or 34, a clear block (glass, ice): the bits of boxes and of glowing texels together, which no other block has. The first walk takes it as a cube and marks it as a shape; the second pass bends the ray (kLookFx bit 16; bit 32: ice)
constexpr int kKindLoose = 32;              // block_flags: shape 2, a cube of loose stuff (vox_skin shifts its picture from block to block), and shape 40 + q (what glows and flows is molten stuff, no thing with lines)
int skin(int id, int side, int x, int y, int z, float u, float v, float far, const float* d, float focal, float calm, int frame = 0);   // vox_skin: the block's picture at every distance (the GLSL's e_vox_skin)
// The rule for frame or hole of a built thing's picture at every distance, for a walk that must know what it hits: skin_wide says how wide a texel is, built_texel gives the texel, 255 for a hole (GLSL: e_vox_wide,
// e_vox_built). x, y, z may be the window's place (home is a multiple of 16). The look table has the sheets only after want_skin().
void skin_wide(int side, const float* d, float far, float focal, float calm, int x, int y, int z, float* ku, float* kv);
int built_texel(int ti, int bu, int bv, int uu, int vv, float ku, float kv);   // bu, bv: the block's place along u and v (v runs down a wall: -y); uu, vv the texel 0..7
constexpr int kWalkSteps = 192;             // cells one walk may visit (reach 64 is about 111 on the worst slant)
constexpr int kCamValues = 24;              // see camera()
constexpr int kVoxRow = 2048;               // bytes of the world in a texture row
constexpr int kMapW = 256, kMapH = 576, kMapRow = kMapW * 4;   // the map of heights: 256 texels of 4 bytes a row, 320 rows (heights_sync), and 256 rows of running liquid (console_vox_flow.hpp kFlowRow0; only sent when some runs)

// The first block hit by a walk (id 0: none, far = reach).
struct WalkHit {
    int id = 0, x = 0, y = 0, z = 0, side = 0, kind = 0;   // kind: the block's flags & 255
    int inner = 0;  // 1: the face lies inside the cell (a shape of boxes)
    int farx = 0;   // for a far cell: its sun byte (bits 0..7) and a lamp bit (bit 8)
    int land = 0;   // vox_see in a world with a far map: 1 when the hit is a cell of the far map (x, z the cell's first block, y its top block; u, v and side as for a face of that cell)
    float far = 0, u = 0, v = 0;
    // glass and ice (plan_LONG_LAND 5.7): when the ray went through a clear block, `pane` says how (the word the chip's second pass writes: the first block's id in bits 0..6, its side 7..9, how many blocks were
    // entered 10..11, the first face's texel 12..17, the signs of the direction at the end 18..20, an outer edge 21, the texel's colour 22..25, exact while 26, the top row of a pane 27, the block's place
    // along the diagonal 28..29: see_clear_glsl), `at` where the hit is (it no longer follows from the look) and `dir` the direction there. 0: none
    unsigned pane = 0;
    float at[3] = {0, 0, 0}, dir[3] = {0, 0, 0};
};
// Cell value as a block id: 0 for air, for a column outside the world and for the world's floor and sides.
int cell_id(int64_t x, int64_t y, int64_t z);
// What the shader sees of the cell: its raw byte (air carries its light), 0 beside and below the world, 0x87 above it.
int cell_raw(int64_t x, int64_t y, int64_t z);
// The highest block of any kind in the world, as y + 1 (worked out from the cells, whether or not the light is made).
int world_top();
constexpr int kSeeGroups = 64;   // vox_see (the walk pass, shader_glsl.cpp pass_walk) crosses 64 groups, a walk in a shader 48: 160 blocks along the diagonal are 57
// Walks from `from` along `dir` (one long) for at most `reach` blocks through the world; liquid is passed from inside liquid and a cut-out
// block passes the ray where its texel is clear. Same results as the GLSL e_vox_walk.
void walk(float fx, float fy, float fz, float dx, float dy, float dz, float reach, WalkHit* h, float start = 0.0f, int groups = 48, bool boxes = false);   // start: the ray is known to be free up to here; groups: of 4 x 4 columns it may cross
// vox_see of a world with a far map: the near blocks as far as they are ready (and to the near view, cut short by `dth` (0..1) times kFarBand: the seam is sprinkled), then the far map to `reach`.
extern int g_far_near;
void far_set_near(int blocks);   // the near view of vox_see with a far map, 8 to 127 blocks (default kFarNear)
void see_far(float fx, float fy, float fz, float dx, float dy, float dz, float reach, float dth, WalkHit* h);
// The aim (vox_see): for each 8 x 8 pixels of the screen the view depth up to which every ray of the square is surely free, -1 where all of them see only sky (kAimFar blocks).
// Worked out from the map of heights, once a shade call; the GPU gets it as a 20 x 18 texture, the CPU reads the same numbers.
constexpr int kAimW = 20, kAimH = 18;
constexpr float kAimFar = 176.0f;
void aim(const float* cam, float* out);
float aim_start(const float* cam, const float* table, float x, float y);   // the distance along the ray of pixel (x, y); -1 for sky
// The block's own drawing at a hit: the texel (0..15) at (u, v) of the face; `main` the texture's main colour. 6 for a block without a texture.
// near: a texture is drawn while a texel looks big enough (the hit's distance is under 9 blocks times the cosine of the angle to the face's normal); beyond
// that the block is its texture's main colour, as vox_draw draws it. near_face() is the rule.
bool near_face(float t, float dx, float dy, float dz, int side);
int paint(int id, int side, float u, float v, bool near = true);
int paint_main(int id, int side);
constexpr int kKindCross = 16;   // in block_flags(): the block is a cross (vox_block shape 1); its hit has side kSideCross
constexpr int kSideCross = 4;    // the side of a hit on a cross block's plane: the normal is up, the picture is the block's side texture, the light that of its own cell
int box_cells();   // how many cells of the world hold a shape made of boxes
bool boxes_in_view(bool clear = false);   // clear: the cells of glass and ice
int block_flags(int id);   // the kind of a block as a shader reads it: bit 0 liquid, 1 glows, 2 cut-out, 3 not a target, 4 a cross (the light a block gives off is not in it)
// The light of the air cell (ax, ay, az) in front of face `side` at (u, v) of that face, blended with the cells beside it (soft corners), 0..1.
// which 0 sky light (a cell's 0..7), 1 lamp light (0..15).
float light(int64_t ax, int64_t ay, int64_t az, int side, float u, float v, int which);
// 1.0 when nothing stands in the way of a climbing ray (dy > 0) within `reach`, exactly when walk(...).id == 0 (also from inside liquid); 0.0 for a ray
// that does not climb. Same results as the GLSL e_vox_clear.
float clear(float fx, float fy, float fz, float dx, float dy, float dz, float reach);
// A ray whose start is outside the world's columns or under its floor finds nothing (the GLSL as well; the old cell walk let it come in).
// Reads of a cell outside its column the walks made since the start (a bug if not 0; the fuzz tests it).
int64_t walk_oob_reads();
int64_t walk_map_oob_reads();   // reads of the map texture outside its 256 x 320 (they give zeros; at the edge of a 256 wide world a walk may step one column past its group)
int64_t walk_turns();   // all turns of the group, column and cell loops of every walk and clear since the start (a test takes the difference round one call)
// The light of the four cells in front of a face (sky, lamps, corner shade), as the GLSL e_vox_light3. cs = light_cs(air cell, side); soft1 and soft2: blocks
// (0: none) that cast no corner shade, liquid casts none either. out[0] is exactly light(.., which 0), out[1] light(.., which 1).
int light_cs(int64_t ax, int64_t ay, int64_t az, int side);
void light3(int cs, int soft1, int soft2, float u, float v, float* out);
// The frame's camera, for a shader (and its ray): eye, three axes, focal, view distance, mark, sky. 24 floats.
// In an endless world (docs/guide/40-console/00-ember-pocket.md "Endless worlds") the places a shader sees are counted from `home`, the corner of the
// window (16 * (the camera's piece - 8), x and z), so they are small whole numbers and f32 stays exact however far the player is: the eye, the cells of a
// hit and the marked cell are all relative to home. The column of the place (x, z) is (x + home_x) & 255, (z + home_z) & 255 in the cells.
constexpr int kEndInts = 8;   // the ints a shader of an endless world is given with its camera (end_frame): 0 and 1 home x and z modulo 256, 2 and 3 home x and z (the low 32 bits,
                              // the number vox_home gives), 4 how many blocks round the eye are ready (a square: the cells from eye - ready + 1 to eye + ready - 1), 5 and 6 the eye's block
                              // (x and z, counted from home), 7 with a far map (else 0): its ok cells + 1 in the low 8 bits, the near view in blocks above them
void end_frame(int* out);                // the ints of the live camera and window (the ready count is the core's, vox_ready)
void end_limit(int* out, int64_t cam_x, int64_t cam_z, uint32_t gen);   // the ready count of `out` (as end_frame made it for the eye at cam_x, cam_z in 1/256 block) cut to the pieces a copy made at stamp `gen` holds (the chip draws from a copy that may be behind)
void shade_limit_ready(uint32_t gen);   // (console_shader.cpp) every call of an endless world waiting to be drawn gets its ready count cut by end_limit
void set_frame(const int* ints);          // the ints the walks, light reads and cell reads of a shader's pixels use (null: the live ones); the call being worked out sets them
void window_home(int64_t* hx, int64_t* hz);
int64_t column_top(int64_t x, int64_t z);   // the y of the highest block of the column (x, z) as the shader counts places, -1 for none or beside a bounded world (vox_top)
int run_bits(int64_t x, int64_t y, int64_t z);   // vox_run: running liquid in the cell, its height in eighths | its way << 4 (the GLSL e_vrun)
int column_over(int64_t x, int64_t z);      // the map of heights' byte b of the column (x, z) as the shader counts places: the y of the block over its largest free run, 255 none (vox_sunlit; outside a world with edges the nearest column of the map)
int64_t home_low(int which);                // the low 32 bits of home's x (0) or z (1) as a signed whole number; 0 in a bounded world (vox_home)
void camera(float* out);
// vox_view: the camera of this tick is known without a vox_draw (a shader draws the world), so vox_spr and vox_pick work.
void latch_frame();
// Fills the 256 x 176 look table.
void look_pack(uint8_t* out);
uint32_t look_version();
void want_skin();     // a cart's shader calls vox_skin: the look table carries the smaller pictures from now on
void unwant_skin();

// ---- the map of heights (plan_GPU_SHADERS 7.3 A) ----
// Texel (z, x), x and z 0..255: the column (x, z). Texel (gz, 256 + gx), 0..63: the group of 4 x 4 columns gx = x >> 2, gz = z >> 2. Bytes r g b a (a is 0):
//   column: r h = 1 + the y of its highest block of any kind, 0 for none; g the top of the ground (y + 1 of a block, 0 for the floor) under the largest run of free cells
//           below h (the lowest of equal runs), h when there is none; b k = the y of the block over that run, 255 when there is none.
//   group:  r the largest h, g the largest g, b the smallest k of its columns. Outside the world every column is 0, 0, 255.
// A cell is free when its byte is 0 or has bit 7 (air). The core keeps it by itself on every change of a cell: this brings it up to date from the cell rows whose stamp
// is newer than the last sync. A host never calls it: ec_vox_heights() and the planner (kind 2) do, and so does the CPU walk.
void heights_sync();
void heights_reset();                  // a new world, a load: every row is owed to every copy
const uint8_t* heights_data();         // kMapRow * kMapH bytes, after a sync
uint32_t heights_row_stamp(int row);   // the sync stamp at which a map row last changed

// ---- the planner (3 copies of the world in GPU textures, used in turn) ----
struct VoxOp { int kind = 0, copy = 0, row = 0, rows = 0; };   // kind 0: make copy `copy` with `rows` rows (no data) and its map, 1: upload cell rows, 2: upload map rows,
                                                               // 3: (an endless world only) upload one piece: row = its slot (x >> 4) << 4 | z >> 4 of the physical columns, rows = 0 its cells, 1 their light plane.
                                                               // A piece is a rectangle of 1,024 x 16 texels at texel x = (z >> 4 & 1) * 1,024, texel row = (x >> 4) * 128 + (z >> 5) * 16 (+ 2,048 in the light plane),
                                                               // taken from the cells at byte (px0 * 256 + pz0) * 64 (+ the light plane's start, 4,194,304) with 16,384 bytes between rows (UNPACK_ROW_LENGTH).
                                                               // 4: a part of a piece: row = its slot | the plane << 8, rows = x0 | x1 << 4 | z0 << 8 | z1 << 12 (its columns x0 .. x1 and z0 .. z1, all 64 cells each)
                                                               // 5: a part of the map's rows: row the first, rows = their number | k << 16 | n << 24 (the texels k * 16 .. (k + n) * 16 - 1 of each). 4 and 5 only for a host that said gpu_rects(true)
                                                               // Row y of the rectangle is the column x = px0 + y, and along it z = pz0 .. + 15 with 64 cells each: texel x = (z & 31) * 64 + cell y
// Decides what a GPU host must do this frame, at most `budget` bytes of rows. The result stays until the next call.
int gpu_rows();   // rows of 2,048 bytes of the texture: the cells, and after them the light of the cross blocks when a block is defined as one (State::xl)
int gpu_plan(int budget);
void gpu_rects(bool on);    // the host can carry out ops of kinds 4 and 5
int gpu_op_count();
VoxOp gpu_op(int i);
int gpu_display();          // the copy to draw from, -1 when none is complete yet
uint32_t gpu_display_gen();   // the stamp up to which that copy holds every change (1 when there is none)
bool gpu_ready();           // the copy drawn from holds every change made before the last plan
bool gpu_settled();         // gpu_ready and each of the three copies has been complete once: the first start has sent the world three times, so no frame after it carries that load (gpu() answers 2 until then)
void gpu_reset();           // the host lost its textures
int64_t gpu_stat(int which);   // 0 calls in the last plan, 1 bytes in the last plan, 2 calls in all, 3 bytes in all, 4 plans, 5 rows
}  // namespace ember::console::vox
