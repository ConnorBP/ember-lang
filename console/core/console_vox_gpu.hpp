// console_vox_gpu.hpp - the block world as seen by a shader (docs/planning/plan_GPU_SHADERS.md 2.6, 4.3, stage 5).
// Pure core code, no GL. It holds: the ray walk and the block's drawing (paint) and light, written once here in C++ (the CPU version of a shader
// that reads `vox`) and once in GLSL (shader_glsl.cpp); the camera a shader takes from vox_cam / vox_look; the 256 x 176 byte "look" table of
// textures and blocks a GPU needs; and the planner that decides which rows of the world go to which of three GPU copies.
#pragma once
#include <cstdint>

namespace ember::console::vox {

constexpr int kLookW = 256, kLookH = 176;   // rows 0..159 a texture's 64 pixels, 160 its main colour, 161 a block's side texture, 162 its top texture,
                                            // 163 its flags & 255, 165 1 for a texture that was made (see look_pack)
constexpr int kWalkSteps = 192;             // cells one walk may visit (reach 64 is about 111 on the worst slant)
constexpr int kCamValues = 24;              // see camera()
constexpr int kVoxRow = 2048;               // bytes of the world in a texture row

// The first block hit by a walk (id 0: none, far = reach).
struct WalkHit {
    int id = 0, x = 0, y = 0, z = 0, side = 0;
    float far = 0, u = 0, v = 0;
};
// Cell value as a block id: 0 for air, for a column outside the world and for the world's floor and sides.
int cell_id(int64_t x, int64_t y, int64_t z);
// What the shader sees of the cell: its raw byte (air carries its light), 0 beside and below the world, 0x87 above it.
int cell_raw(int64_t x, int64_t y, int64_t z);
// The highest block of any kind in the world, as y + 1 (the world's height while the light is not made yet).
int world_top();
// Walks from `from` along `dir` (one long) for at most `reach` blocks through the world; liquid is passed from inside liquid and a cut-out
// block passes the ray where its texel is clear. Same results as the GLSL e_vox_walk.
void walk(float fx, float fy, float fz, float dx, float dy, float dz, float reach, WalkHit* h);
// The block's own drawing at a hit: the texel (0..15) at (u, v) of the face; `main` the texture's main colour. 6 for a block without a texture.
// near: a texture is drawn while a texel looks big enough (the hit's distance is under 9 blocks times the cosine of the angle to the face's normal); beyond
// that the block is its texture's main colour, as vox_draw draws it. near_face() is the rule.
bool near_face(float t, float dx, float dy, float dz, int side);
int paint(int id, int side, float u, float v, bool near = true);
int paint_main(int id, int side);
int block_flags(int id);   // vox_block flags & 255: bit 0 liquid, 1 glows, 2 cut-out, 3 not a target, 4..7 the light it gives off
// The light of the air cell (ax, ay, az) in front of face `side` at (u, v) of that face, blended with the cells beside it (soft corners), 0..1.
// which 0 sky light (a cell's 0..7), 1 lamp light (0..15).
float light(int64_t ax, int64_t ay, int64_t az, int side, float u, float v, int which);
// The frame's camera, for a shader (and its ray): eye, three axes, focal, view distance, mark, sky. 24 floats.
void camera(float* out);
// vox_view: the camera of this tick is known without a vox_draw (a shader draws the world), so vox_spr and vox_pick work.
void latch_frame();
// Fills the 256 x 176 look table.
void look_pack(uint8_t* out);
uint32_t look_version();

// ---- the planner (3 copies of the world in GPU textures, used in turn) ----
struct VoxOp { int kind = 0, copy = 0, row = 0, rows = 0; };   // kind 0: make copy `copy` with `rows` rows (no data), 1: upload rows
// Decides what a GPU host must do this frame, at most `budget` bytes of rows. The result stays until the next call.
int gpu_plan(int budget);
int gpu_op_count();
VoxOp gpu_op(int i);
int gpu_display();          // the copy to draw from, -1 when none is complete yet
bool gpu_ready();           // the copy drawn from holds every change made before the last plan
void gpu_reset();           // the host lost its textures
int64_t gpu_stat(int which);   // 0 calls in the last plan, 1 bytes in the last plan, 2 calls in all, 3 bytes in all, 4 plans, 5 rows
}  // namespace ember::console::vox
