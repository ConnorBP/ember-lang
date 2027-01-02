// console_shader.hpp - @shader and shade() in the console core (docs/planning/plan_GPU_SHADERS.md 2, 3, 4.1, 5).
// A shader is an ordinary Ember function; the core also writes it as GLSL (shader_glsl) for hosts that draw on the GPU, and
// runs the function itself where no GPU draws it. Not part of the public ABI (the ec_shade_* functions at the end of
// console_shader.cpp are).
#pragma once
#include "ast.hpp"
#include "codegen.hpp"
#include "sema.hpp"
#include "shader_glsl.hpp"

#include <map>
#include <unordered_set>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember::console {

constexpr int kMaxShadeCalls = 8;          // `shade` calls alive in one picture
constexpr int kMaxCartShaders = 32;        // `@shader` functions of a cart: each is a program of its own, with every helper it reaches written into it (plan 10.1)
constexpr int kHoleBase = 16;              // the framebuffer value of a pixel a shader draws: 16 + the call's number

struct ShaderEntry {
    std::string name;
    int fn_slot = -1;      // the @shader function
    int drv_slot = -1;     // the generated driver the CPU path calls for each pixel
    Loc loc{0, 0};
    GlslOut g;
    int pw = 1, ph = 1;    // `@shader(w, h)`: the pixel's size in screen pixels (plan 10.1)
    uint64_t hash = 0;     // FNV-1a 64 of the GLSL, for host caches
    bool needs_pic = false;   // reads the picture or can leave a pixel as it was
    int twin = -1;            // a cart that calls vox_endless has the text of a shader that reads `vox` twice (the entry after the last shader is the second): the index of the one for an endless world, whose places are counted from home
    bool for_endless = false; // this entry is that second text (the first stays byte for byte what a bounded world gets)
    int grid = -1;            // `@grid(w, h) @shader`: this entry fills grid number `grid` (plan 10.12); not a picture shader, `shade` never draws it
    int gw = 0, gh = 0;       // the grid's cells
    bool gfloat = false;      // its cell is an f32 (else a whole number of 32 bits)
};

struct ShaderSet {
    std::vector<ShaderEntry> list;
    std::vector<int> turn_cost;           // loop id -> the steps one turn takes off the pixel's budget (the same numbers as in the GLSL)
};

// ---- compile time ----
struct ShadePrep {
    bool active = false;                  // the cart has a @shader function
    std::vector<std::string> names;       // its @shader functions, in order
    std::vector<std::pair<int, int>> pix; // each one's `@shader(w, h)`, 1 x 1 when it has none
    struct Grid { std::string name; int w = 0, h = 0; bool is_float = false; int entry = 0; };
    std::vector<Grid> grids;              // the shaders marked `@grid(w, h)`: what they fill (the grid's number is its place here)
    std::vector<int> grid_of;             // for each name above: its grid number, -1 for a picture shader
    bool turns = false;                   // prepared a second time, with a `__turn(k)` in each loop that has an exit (plan 10.1)
    int turn_count = 0;
};
// Before slots and sema: finds the shaders, gives the cart's calls of the shader names their hidden spelling (2.8: only in
// a cart that has a shader), turns `shade(name)` into `__shade(__shade_rect(..), index)` and adds the CPU drivers.
// A shader that is over the work limit but has loops with a way out is prepared a second time with the turn counter (plan 10.1):
// shader_build asks for it (shader_take_retry), the caller starts again from the source after shader_force_turns(true).
void shader_force_turns(bool on);
bool shader_take_retry();
bool shader_prepare(Program& prog, ShadePrep& prep, std::vector<ShaderDiag>& errs, const std::string& src);
// The language's own message for a mistake in a cart with a shader, in the words an author needs (J10): the same text, or the text with what to write.
// Only the common ones: a number of one kind where another is wanted, a cell of an array used as a whole number, a word the shader system does not have.
std::string shader_plain_message(const std::string& msg);
// plan 10.12: the grids a shader fills (function name -> grid number, 1 when its cell is f32), for the prepass's `name[x, y]`; null when there are none.
void shader_set_fillers(const std::map<std::string, std::pair<int, bool>>* f);
bool shader_fillers_set();   // for the tests: true while the calling thread has a table of fillers set
// The language part of it (shader_prep.cpp): vec2 and vec3, @grid and grid[x, y, z], functions that take a grid. Before sema.
bool shader_language_prepass(Program& prog, const std::string& src, std::vector<ShaderDiag>& errs);
// Before sema, for the functions a shader reaches: whole numbers wrap to 32 bits as on a graphics chip (see shader_prep.cpp).
void shader_wrap32(Program& prog, const std::unordered_set<std::string>& reach);
// Registers the hidden natives (`__lit`, `__shade`, ...) for a cart that has a shader.
void register_shader_natives(std::unordered_map<std::string, NativeSig>& m);
// After sema and the globals layout: checks each shader and writes it as GLSL. False with errs when one is refused.
bool shader_build(const Program& prog, const std::unordered_map<std::string, int>& slots, const GlobalsBlock& gb, const StructLayoutTable& layouts,
                  const ShadePrep& prep, ShaderSet& out, std::vector<ShaderDiag>& errs, std::vector<ShaderDiag>& warns);

// ---- run time ----
// Calls a CPU driver (a no-argument function returning i64) on the current module. False when it trapped.
using ShaderDriverRunner = bool (*)(int drv_slot, int64_t* value, int64_t* used);   // used: the units the pixel took
// A module with shaders was installed (or none: set == nullptr). Clears the frame list. `globals` is its globals block.
void shade_install(const ShaderSet* set, uint8_t* globals, ShaderDriverRunner runner);
// The runner says why a pixel stopped (the trap's reason and the cart's line, 0 when unknown); the screen and the log then say the real reason.
void shade_note_stop(const std::string& reason, int line);
// A cold start or reset emptied the framebuffer.
void shade_clear();
// After a tick: drops the calls no pixel shows any more and renumbers the rest.
void shade_compact();
// After shade_compact: keeps the picture of this tick for before() in the next one (plan_GPU_SHADERS 10.11); nothing for a cart that never reads it.
void shade_end_tick();
// The picture before and what the live calls saw of it are forgotten (a host lost its graphics context).
void shade_forget_last();
// plan 10.12: the grids shaders fill. Grids are zero after a load, a reset and shade_forget_last; a host that draws forgets them with the chip's copy.
// What ec_framebuffer / ec_light_plane give: the pictures with the shaders' pixels resolved, or the raw ones for a host that
// draws shaders itself (ec_shade_host(1)).
const uint8_t* shade_visible_fb();
const uint8_t* shade_visible_lp();
bool shade_host_draws();

}  // namespace ember::console
