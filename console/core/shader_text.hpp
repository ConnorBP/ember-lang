// shader_text.hpp - the last step of every GLSL text (docs/planning/plan_GPU_SHADERS.md 10.15): the same program in fewer bytes.
// Both functions leave the meaning of every token alone. A driver builds the same tree from the text before and after, less the functions nobody calls.
#pragma once
#include <string>

namespace ember::console {

enum class GlslText { Long, Reached, Short };
// What the writer hands out. Short unless EMBER_GLSL_TEXT in the environment of a native build says `long` (the text as it is written) or `reached` (only the
// functions nobody calls are left out), for a person who measures or reads a driver's log. EMBER_GLSL_LINES (a `#line` a statement) means `long`.
GlslText& glsl_text_kind();   // (a test may set it before it loads a cart)

// Leaves out every function that `main` does not reach through calls, and the macros, globals and structs that only such functions name. Names count, not
// overloads: a function stays when any function of its name is reached. Uniforms stay, used or not: with them a driver's front end makes the same text of
// both, letter for letter (looked at with ANGLE, tools/gpu_proof/same_program.cjs). A text with `#if` in it is left as it is.
void glsl_drop_unreached(std::string& g);
std::string glsl_reached(std::string g);   // the same as a value; as it was given when the text is to be long

// No indentation, no spaces that separate nothing, no brackets that change nothing; one line for each function. (A macro's arguments lose theirs, too: in a
// `#define` every parameter stands in brackets.) `main`, `e_pget` and the declarations of
// uniforms and outputs stay letter for letter: the hosts look for pieces of them (ShaderGl::add_program, fused_reads_planes, shader.js addProgram).
void glsl_tighten(std::string& g);

// Both in one pass over the text, or less of it, as glsl_text_kind() says: what the writer does to a cart's shader.
void glsl_shorten(std::string& g);

}  // namespace ember::console
