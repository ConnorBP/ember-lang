// The display's seven passes as they were drawn until 2026-12-31 (tools/display/display.js at addd8f96): frozen, never generated again. Every handheld drew with exactly these texts for
// weeks, and the programs saved on their cards still fit them. They are what a start falls back to when a driver hangs on, refuses or loses its context over the newer ways
// (display_way.hpp), and what the newer ways are held against on a driver nobody has tried. Built only then. The window's two fragment shaders are the ones of today (display_glsl.inc).
#pragma once
#include <cstdint>

namespace ember::display::glsl_seven {

constexpr const char kFS_CELLS[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "const vec2 R = vec2(160.0, 144.0);\n"
    "uniform sampler2D u_idx, u_lut, u_lvl;\n"
    "uniform float u_level, u_plane;\n"
    "float idxAt(vec2 cell) { return floor(texture2D(u_idx, (cell + 0.5) / R).r * 255.0 + 0.5); }\n"
    "float levelAt(vec2 cell) {\n"
    "  if (u_plane < 0.5) return u_level;\n"
    "  float l = floor(texture2D(u_lvl, (cell + 0.5) / R).r * 255.0 + 0.5);\n"
    "  return l > 100.5 ? u_level : l;\n"
    "}\n"
    "vec4 lut(float i, float row) { return texture2D(u_lut, vec2((i + 0.5) / 16.0, (row + 0.5) / 256.0)); }\n"
    "void main() { vec2 cell = floor(gl_FragCoord.xy); gl_FragColor = lut(idxAt(cell), levelAt(cell)); }";
constexpr unsigned kFS_CELLSLen = 667;
constexpr uint32_t kFS_CELLSFnv = 0xa3ae854fu;

constexpr const char kFS_EMIT[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "const vec2 R = vec2(160.0, 144.0);\n"
    "uniform sampler2D u_idx, u_lut, u_lvl;\n"
    "uniform float u_level, u_plane;\n"
    "float idxAt(vec2 cell) { return floor(texture2D(u_idx, (cell + 0.5) / R).r * 255.0 + 0.5); }\n"
    "float levelAt(vec2 cell) {\n"
    "  if (u_plane < 0.5) return u_level;\n"
    "  float l = floor(texture2D(u_lvl, (cell + 0.5) / R).r * 255.0 + 0.5);\n"
    "  return l > 100.5 ? u_level : l;\n"
    "}\n"
    "vec4 lut(float i, float row) { return texture2D(u_lut, vec2((i + 0.5) / 16.0, (row + 0.5) / 256.0)); }\n"
    "vec3 em(vec2 c) { vec3 e = lut(idxAt(c), 128.0 + levelAt(c)).rgb; return e * e; }\n"
    "void main() {\n"
    "  vec2 g = floor(gl_FragCoord.xy) * 2.0;\n"
    "  vec3 s = em(g) + em(g + vec2(1.0, 0.0)) + em(g + vec2(0.0, 1.0)) + em(g + vec2(1.0, 1.0));\n"
    "  gl_FragColor = vec4(sqrt(0.25 * s), 1.0);\n"
    "}";
constexpr unsigned kFS_EMITLen = 843;
constexpr uint32_t kFS_EMITFnv = 0x3bed9131u;

constexpr const char kFS_BLUR[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "const vec2 R = vec2(160.0, 144.0);\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_dst, u_off;\n"
    "uniform float u_w0;\n"
    "uniform vec4 u_w;\n"
    "vec3 tap(vec2 uv) { vec3 t = texture2D(u_tex, uv).rgb; return t * t; }\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / u_dst;\n"
    "  vec3 s = u_w0 * tap(uv)\n"
    "         + u_w.x * (tap(uv + u_off) + tap(uv - u_off))\n"
    "         + u_w.y * (tap(uv + 2.0 * u_off) + tap(uv - 2.0 * u_off))\n"
    "         + u_w.z * (tap(uv + 3.0 * u_off) + tap(uv - 3.0 * u_off))\n"
    "         + u_w.w * (tap(uv + 4.0 * u_off) + tap(uv - 4.0 * u_off));\n"
    "  gl_FragColor = vec4(sqrt(s), 1.0);\n"
    "}";
constexpr unsigned kFS_BLURLen = 663;
constexpr uint32_t kFS_BLURFnv = 0x8f918422u;

constexpr const char kFS_HALO[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "const vec2 R = vec2(160.0, 144.0);\n"
    "uniform sampler2D u_b1, u_b2;\n"
    "uniform vec2 u_k;\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / (R * 0.5);\n"
    "  vec3 b1 = texture2D(u_b1, uv).rgb, b2 = texture2D(u_b2, uv).rgb;\n"
    "  gl_FragColor = vec4(sqrt(u_k.x * b1 * b1 + u_k.y * b2 * b2), 1.0);\n"
    "}";
constexpr unsigned kFS_HALOLen = 370;
constexpr uint32_t kFS_HALOFnv = 0x139b3198u;

constexpr const char kVS_WIN[] =
    "attribute vec2 a_pos, a_loc;\n"
    "uniform vec2 u_v;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_loc;\n"
    "void main() {\n"
    "  v_uv = a_pos / vec2(160.0, 144.0);\n"
    "  vec2 d = v_uv - 0.5;\n"
    "  float v = (1.0 - u_v.x * dot(d, d)) * u_v.y;\n"
    "  v_loc = vec4(a_loc, v, sqrt(v));\n"
    "  gl_Position = vec4(v_uv.x * 2.0 - 1.0, 1.0 - v_uv.y * 2.0, 0.0, 1.0);\n"
    "}";
constexpr unsigned kVS_WINLen = 315;
constexpr uint32_t kVS_WINFnv = 0xd9281399u;

}  // namespace ember::display::glsl_seven
