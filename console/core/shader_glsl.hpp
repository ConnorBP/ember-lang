// shader_glsl.hpp - the @shader checker and the Ember to GLSL ES 3.00 writer (docs/planning/plan_GPU_SHADERS.md 3).
// Input: the checked Program (after sema) and one @shader function. Output: GLSL text, what the shader reads, a cost,
// or errors with the cart's own line numbers. No GL and no console state: tests and tools can call it directly.
#pragma once
#include "ast.hpp"
#include "codegen.hpp"   // GlobalsBlock
#include "sema.hpp"      // StructLayoutTable

#include <cstdint>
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

struct GlslOut {
    std::string glsl;                      // a complete #version 300 es fragment shader
    std::vector<ShaderUniform> uniforms;   // uniform e_<key> in this order
    std::vector<ShaderArray> arrays;       // u8 globals read with [i]
    bool reads_pict = false;               // calls pget: needs the picture as it was at `shade`
    bool can_leave = false;                // can return a negative number: leave the pixel as it was
    bool uses_lit = false;
    bool uses_frame = false;
    bool uses_vox = false;                 // reads the console's block world (`vox`): the host supplies u_vox, u_vlook, u_vdim and u_vcam
    bool uses_see = false;                 // calls vox_see: the host draws the engine's walk (see_glsl()) into u_hit first
    std::string see_reach;                 // the f32 global given as its reach ("" : a number or something worked out: the walk then goes as far as the aim)
    bool uses_deep = false;                // returns deep(): a distance for sprites to hide behind
    int64_t cost = 0;                      // worst case for one pixel, in ns of the ANS13's GPU (plan 6.2)
    std::vector<ShaderDiag> errs;
    std::vector<ShaderDiag> warns;
};

// The worst-case limits of plan 6.2 (first values).
constexpr int64_t kShaderPixelCostLimit = 8000;   // raised from 5000 for the voxel cart (a ray walk, a sun march and four lamps is about 5,300)
constexpr int64_t kShaderPixelCostHint = 600;
constexpr int64_t kShaderFrameCostLimit = 120000000;

// vox_see: true (the default) = the host draws the engine's walk first (see_glsl) and the cart's shader reads where the ray ended; false = the shader walks
// itself, as `walk(vox, ...)` does (a host whose context cannot draw into RG32UI says so before the cart loads: ec_shader_see(0)). Read when a cart is loaded.
extern bool g_shader_see_gpu;
// The walk pass of vox_see: where the ray of each pixel ends, 64 bits a pixel (RG32UI). The same text for every cart.
std::string see_glsl();
// True and `out.glsl` filled when the shader is inside the subset; otherwise false and out.errs says why.
bool shader_to_glsl(const Program& prog, const FuncDecl& root, const GlobalsBlock& gb, const StructLayoutTable& layouts, GlslOut& out);

}  // namespace ember::console
