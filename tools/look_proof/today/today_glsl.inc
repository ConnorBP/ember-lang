// The shaders as they were before the cheaper look (origin/master 4fdf13db), kept by look_proof to compare against. Do not edit.
// GLSL ES 1.00, byte for byte what the web console compiles. The *Fnv values are FNV-1a 32 over the bytes.
#pragma once
#include <cstdint>

namespace ember::display::today::glsl {

constexpr const char kHEAD[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "const vec2 R = vec2(160.0, 144.0);\n";
constexpr unsigned kHEADLen = 130;
constexpr uint32_t kHEADFnv = 0xfcdb2db2u;

constexpr const char kVS[] =
    "attribute vec2 a_pos; void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }";
constexpr unsigned kVSLen = 74;
constexpr uint32_t kVSFnv = 0x5dbd7adbu;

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

constexpr const char kFS_COMP[] =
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
    "uniform sampler2D u_b1, u_b2;\n"
    "uniform float u_s, u_h, u_fx, u_gap, u_k1, u_k2, u_vig, u_gain;\n"
    "void main() {\n"
    "  vec2 dp = vec2(gl_FragCoord.x, u_h - gl_FragCoord.y);\n"
    "  vec2 gp = dp / u_s;\n"
    "  vec2 cell = floor(gp);\n"
    "  vec4 base = lut(idxAt(cell), levelAt(cell));\n"
    "  if (u_fx < 0.5) { gl_FragColor = vec4(base.rgb * (u_gain < 1.0 ? sqrt(u_gain) : 1.0), 1.0); return; }\n"
    "  vec3 c = base.rgb * base.rgb;\n"
    "  vec2 k = floor(dp) - cell * u_s;\n"
    "  c *= (k.x < 0.5 ? 1.0 - u_gap : 1.0) * (k.y < 0.5 ? 1.0 - u_gap : 1.0);\n"
    "  vec2 uv = gp / R;\n"
    "  vec3 b1 = texture2D(u_b1, uv).rgb, b2 = texture2D(u_b2, uv).rgb;\n"
    "  vec3 b = min((u_k1 * b1 * b1 + u_k2 * b2 * b2) * base.a, 1.0);\n"
    "  c = 1.0 - (1.0 - c) * (1.0 - b);\n"
    "  vec2 d = uv - 0.5;\n"
    "  c *= 1.0 - u_vig * dot(d, d);\n"
    "  gl_FragColor = vec4(sqrt(c * u_gain), 1.0);\n"
    "}";
constexpr unsigned kFS_COMPLen = 1358;
constexpr uint32_t kFS_COMPFnv = 0xaeb4b387u;

}  // namespace ember::display::today::glsl
