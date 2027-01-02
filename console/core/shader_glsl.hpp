// shader_glsl.hpp - the @shader checker and the Ember to GLSL ES 3.00 writer (docs/planning/plan_GPU_SHADERS.md 3).
// Input: the checked Program (after sema) and one @shader function. Output: GLSL text, what the shader reads, a cost,
// or errors with the cart's own line numbers. No GL and no console state: tests and tools can call it directly.
#pragma once
#include "ast.hpp"
#include "codegen.hpp"   // GlobalsBlock
#include "sema.hpp"      // StructLayoutTable

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember::console {

struct ShaderDiag {
    uint32_t line = 0, col = 0;
    std::string msg;
};

// One global a shader reads. It is sent along by itself: kind 0 f32 (a float), 1 whole number (32 bits, clamped), 2 bool.
struct ShaderUniform {
    std::string key;       // the global's key
    std::string glsl_name; // its uniform in the GLSL
    int kind = 0;
    uint32_t off = 0;      // byte offset in the globals block
    uint32_t size = 4;     // bytes in the block (4 f32, 1/2/4/8 ints, 1 bool)
    bool is_signed = true;
};

// A global array of u8 a shader reads with `name[i]`: the host puts it in a texture (a row of kArrayRow bytes per texture row).
struct ShaderArray {
    std::string key;
    std::string glsl_name; // u_a_<key>, a usampler2D
    uint32_t off = 0;      // byte offset in the globals block (also the array's id)
    uint32_t len = 0;      // elements (bytes)
};
constexpr int kArrayRow = 2048;
constexpr int kMaxShaderArrays = 4;
// The sprite sheet that `sget` reads is one of these arrays (it counts as one of the 4): its key, its id (not a place in the globals) and its length, 64 sprites of 32 x 32 bytes.
constexpr uint32_t kSpriteSheetOff = 0x7FFFFF00u;
constexpr uint32_t kSpriteSheetLen = 64u * 32u * 32u;

struct GlslOut {
    std::string glsl;                      // a complete #version 300 es fragment shader
    std::vector<ShaderUniform> uniforms;   // uniform e_<key> in this order
    std::vector<ShaderArray> arrays;       // u8 globals read with [i]
    bool reads_pict = false;               // calls pget: needs the picture as it was at `shade`
    bool ret_dyn = false;                  // a returned value that is not known to be 0 or more (`0 - 1`, a variable): the chip leaves the pixel for any negative number, so the processor keeps the picture there too
    bool can_leave = false;                // can return a negative number: leave the pixel as it was
    bool reads_last = false;               // calls before() or before_light(): the host supplies u_last, the picture of the tick before (plan 10.11)
    int grid_w = 0, grid_h = 0;            // input: this shader fills a grid of that many cells (`@grid(w, h)`, plan 10.12); its text is a pass into an R32UI target, not a picture
    bool grid_float = false;               // input: its cell is an f32 (the bits are stored)
    unsigned grid_reads = 0;               // output: bit k set when the shader reads grid k (`name[x, y]`): the host binds u_grid<k>
    bool uses_lit = false;
    bool uses_frame = false;
    bool uses_vox = false;                 // reads the console's block world (`vox`): the host supplies u_vox, u_vlook, u_vdim and u_vcam
    bool uses_skin = false;                // calls vox_skin: the look table must carry the smaller pictures, the loose sheets and the patches (rows 176 and on)
    bool uses_see = false;                 // calls vox_see: the host draws the engine's walk (see_glsl()) into u_hit first
    bool uses_behind = false;              // its Hit has a field `panes`: the host binds u_hitb, what the pass with clear blocks wrote (glass, ice)
    std::string see_reach;                 // the f32 global given as its reach ("" : a number or something worked out: the walk then goes as far as the aim)
    bool uses_deep = false;                // returns deep(): a distance for sprites to hide behind
    int64_t cost = 0;                      // worst case for one pixel, in ns of the ANS13's GPU (plan 6.2)
    int64_t size = 0;                      // the program written out in full, in steps (plan 10.1): both sides of every branch, a helper at each call
    int pw = 1, ph = 1;                    // `@shader(w, h)`: the size of one drawn pixel, in screen pixels (input of the writer)
    bool far = false;                      // input: the cart has an @far function and this is the text for its endless world: vox_see may return a hit on the far map (`land`)
    bool endless = false;                  // input: the prelude of an endless world (places counted from home, console_vox_gpu.hpp end_frame; see endless_vox_glsl)
    bool turns_pass = false;               // input: the cart was prepared with a `__turn` in each loop that has an exit (plan 10.1)
    int turn_count = 0;                    // input: how many turn counters the pre-pass put in: a loop's id is below it
    bool needs_turns = false;              // output: refused for its work, but loops with an exit exist: prepare the cart again with the turn counter
    std::map<int, int> turn_cost;          // output: loop id -> steps one turn takes off the budget (the CPU version takes the same)
    std::vector<ShaderDiag> errs;
    std::vector<ShaderDiag> warns;
};

// The worst-case limits of plan 6.2 (first values).
constexpr int64_t kShaderPixelCostLimit = 8000;   // raised from 5000 for the voxel cart (a ray walk, a sun march and four lamps is about 5,300)
constexpr int64_t kShaderPixelCostHint = 600;
constexpr int64_t kShaderFrameCostLimit = 800000000;   // all calls of one picture, in ns by count (plan 10.1); what goes over is drawn in pixels of 2 x 2, else left out
constexpr int64_t kShaderTurnBudget = 32000;           // steps a pixel's loops with an exit may take together (plan 10.1)
constexpr int64_t kShaderSizeLimit = 20000;            // steps of the program written out in full: bounds the driver's compile time (plan 10.1)
constexpr int64_t kShaderTextLimit = 65536;            // bytes of GLSL
constexpr int64_t kCartShaderTextLimit = 1048576;      // bytes of GLSL of all shaders of a cart together (the largest cart of the console has 125,000)

// vox_see: true (the default) = the host draws the engine's walk first (see_glsl) and the cart's shader reads where the ray ended; false = the shader walks
// itself, as `walk(vox, ...)` does (a host whose context cannot draw into RG32UI says so before the cart loads: ec_shader_see(0)). Read when a cart is loaded.
extern bool g_shader_see_gpu;
// The walk pass of vox_see: where the ray of each pixel ends, 64 bits a pixel (RG32UI). The same text for every cart.
std::string see_glsl();
// The same pass for an endless world (no aim; the hit's cell is its place counted from home).
std::string see_boxes_glsl();   // the second pass: the shapes made of boxes
std::string see_clear_glsl(int kind);   // the second pass with clear blocks (glass, ice) in view: it bends the rays, and has two targets (0 bounded, 1 endless, 2 endless with the far map)
std::string see_boxes_glsl_endless(bool with_far);   // the same for an endless world, and for one with a far map (after a miss the walk goes on over it)
std::string see_glsl_endless();
// And for a cart with a far map: the walk of the endless pass, then the walk over the far map (u_far, console_vox_far.hpp), the seam sprinkled by the pixel's dither.
std::string see_glsl_far();
// A trial: the coarse start of the walk made by the chip, and the walk that reads it (kind 0 bounded, 1 endless, 2 with a far map).
std::string aim_glsl(int kind);
std::string see_glsl_aimed(int kind);
// True and `out.glsl` filled when the shader is inside the subset; otherwise false and out.errs says why.
bool shader_to_glsl(const Program& prog, const FuncDecl& root, const GlobalsBlock& gb, const StructLayoutTable& layouts, GlslOut& out);

}  // namespace ember::console
