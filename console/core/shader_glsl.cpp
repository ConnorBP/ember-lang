// shader_glsl.cpp - see shader_glsl.hpp. The checker and the writer are one pass over the checked AST: every construct a
// shader may use has a GLSL spelling here, every other one stops with a message in the cart's own words and line.
#include "console_vox_sun.hpp"
#include "shader_glsl.hpp"
#include "shader_ast.hpp"
#include "shader_text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
#include <unordered_set>
#include "ast_cast.hpp"

namespace ember::console {
namespace {

// The `#line` directives of the generated text (one a statement: about a tenth of a long shader) are for a person reading a driver's log; no host reads them. They are
// written only when EMBER_GLSL_LINES is set in the environment (the text is then the long one, not the one pinned in shader_pins.txt).
bool glsl_lines() {
    static const bool on = std::getenv("EMBER_GLSL_LINES") != nullptr;
    return on;
}

struct Stop {};   // thrown after the first error of a construct is recorded

// Cost is kept in tenths of a nanosecond (1.1 ns a step = 11).
constexpr int64_t kCostStep = 11, kCostSin = 22, kCostRead = 19, kCostFar = 200, kCostArray = 60;

const char kPrelude[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform vec4 u_view;\n"                // x, y of the camera, frame number, draw light
    "uniform int u_pal0, u_pal1;\n"         // the `pal` table: 16 entries of 4 bits
    "precision highp usampler2D;\n"
    // the fused pass (plan_GPU_SHADERS 7.3 D): the shader's pass, the merge with the cart's picture and the display's first pass in one pass with three
    // attachments; with u_fuse 0 it draws today's one number (o_idx and o_lvl then have no attachment)
    "layout(location = 0) out vec4 o_col;\n"
    "layout(location = 1) out mediump vec4 o_idx;\n"
    "layout(location = 2) out mediump vec4 o_lvl;\n"
    "uniform sampler2D u_fb, u_lp, u_hu, u_dz;      // the core's picture, its light plane, and the two away planes, as the merge pass has them\n"
    "uniform mediump sampler2D u_lut;               // the display's 16 x 256 table\n"
    "uniform int u_fuse, u_plane, u_away;\n"
    "uniform float u_level;                         // the backlight level the display's first pass would get\n"
    "int e_idiv(int a, int b) { return b == 0 ? 0 : (b == -1 ? -a : a / b); }\n"
    "int e_imod(int a, int b) { return b == 0 ? 0 : a - b * e_idiv(a, b); }\n"
    "int e_f2i(float x) { return int(clamp(x, -2147483648.0, 2147483520.0)); }\n"
    "int e_lit(int c, int b) { return (c & 15) | ((clamp(b, 0, 100) + 1) << 8); }\n"
    "float e_dither(float x, float y) {      // the ordered dither's number: the bits of y and of x ^ y, interleaved (the console's dither_value)\n"
    "  int yi = int(y), xx = int(x) ^ yi;\n"
    "  int v = ((yi & 4) << 3) | ((xx & 4) << 2) | ((yi & 2) << 2) | ((xx & 2) << 1) | ((yi & 1) << 1) | (xx & 1);\n"
    "  return (float(v) + 0.5) / 64.0;\n"
    "}\n";

const char kPicGlsl[] =
    "uniform sampler2D u_pic;\n";           // the picture as it was at `shade` (r colour, a light in the fused pass)

const char kPgetGlsl[] =
    "int e_pget(int x, int y) {\n"
    "  x -= int(u_view.x); y -= int(u_view.y);\n"
    "  if (x < 0 || y < 0 || x >= 160 || y >= 144) return 0;\n"
    "  return int(texelFetch(u_pic, ivec2(x, y), 0).r * 255.0 + 0.5);\n"
    "}\n";


// The notes in the texts above are for who reads this file. The driver gets none: they took 4,500 of the 60,600 bytes of the block game's land, and a program's bytes are limited (kShaderTextLimit).
void drop_comments(std::string& g) {
    std::string out;
    out.reserve(g.size());
    for (size_t i = 0; i < g.size();) {
        const size_t e = std::min(g.find('\n', i), g.size()), c = std::min(g.find("//", i), e);
        size_t n = c;
        if (c < e) while (n > i && g[n - 1] == ' ') --n;
        if (n > i || c == e) { out.append(g, i, n - i); if (e < g.size()) out += '\n'; }   // (a line of notes alone goes whole)
        i = e + 1;
    }
    g = std::move(out);
}

// What the driver gets of a text: the limit counts these bytes.
void shorten(std::string& g) {
    drop_comments(g);
    glsl_shorten(g);
}

// Noise and hashes made of whole numbers, the same on every chip (plan 10.4). The C++ twin of each is in console_noise.hpp: keep them equal.
// layers(n, noise(x, y, z)) takes four floats in the C++ twin's native (the JIT passes 3 at most): one function for each n
std::string noise_layers3_glsl() {
    std::string r;
    for (int n = 1; n <= 6; ++n)
        for (int w = 0; w < 2; ++w)
            r += "float e_layers3" + std::string(w ? "p" : "n") + std::to_string(n) + "(float x, float y, float z) { return e_layers(" + std::to_string(n) + ", " + (w ? "3" : "1") + ", x, y, z); }\n";
    return r;
}

// before / before_light (plan 10.11): the picture that was shown at the end of the tick before, one texel a pixel (r colour, g light; the same orientation as u_pic).
// Only in a shader that asks (the text of the others is pinned). Nothing shown yet (the first tick) is colour 0 at light 0.
const char kLastGlsl[] =
    "uniform sampler2D u_last;\n"
    "int e_before(int x, int y) {\n"
    "  x -= int(u_view.x); y -= int(u_view.y);\n"
    "  if (x < 0 || y < 0 || x >= 160 || y >= 144) return 0;\n"
    "  return int(texelFetch(u_last, ivec2(x, y), 0).r * 255.0 + 0.5);\n"
    "}\n"
    "int e_before_light(int x, int y) {\n"
    "  x -= int(u_view.x); y -= int(u_view.y);\n"
    "  if (x < 0 || y < 0 || x >= 160 || y >= 144) return 0;\n"
    "  return min(int(texelFetch(u_last, ivec2(x, y), 0).g * 255.0 + 0.5), 100);\n"
    "}\n";

// vox_top (plan 10.3): the map of heights, texel (z, x), r = 1 + the y of the highest block. Only in a shader that asks (the text of the others is pinned).
// vox_run (running liquid, console_vox_flow.hpp): how high it stands in the cell, 1 to 8 eighths, | the way it runs << 4 (0 none, 1 to 8 in eighths of a turn from +z toward +x); 8 where the map says nothing
const char kVoxRunGlsl[] =
    "int e_vrun(int x, int y, int z) { if (!E_VR_OK(x, z)) return 8; uvec4 t = texelFetch(u_vh, ivec2(E_RC(z, 1), 320 + E_RC(x, 0)), 0); int a = int(t.r | t.g << 8), b = int(t.b | t.a << 8), k = 32768 | y;\n"
    "  if ((a & 32831) != k) { a = b; if ((a & 32831) != k) return 8; } return ((a >> 6) & 7) + 1 | ((a >> 9) & 15) << 4; }\n";
const char kVoxTopGlsl[] =
    "int e_vtop(int x, int z) { if (x < 0 || z < 0 || x >= u_vdx || z >= u_vdz) return -1; return int(texelFetch(u_vh, ivec2(z, x), 0).r) - 1; }\n";

// vox_skin: the block's picture at every distance (console_vox_gpu.cpp skin is the C++ twin: keep every expression equal). Rows 176 .. 335 of the look table: a sheet of 15 x 15 texels for each texture,
// sizes 8, 4, 2, 1 along u and along v, for built things. Rows 336 .. 495: four sheets of 8 x 8 for loose stuff and plants, whose texel is picked by the spot's own block. Rows 496 .. 559: soft patches.
// e_vox_wide: how many of the least width (`cm` thousandths) a texel has along u and v, seen along d from `far`; e_vox_built: the texel of a built thing's picture there, 255 where it is a hole (the C++ built_texel).
// A walk that must know whether a pane's frame or its glass is hit asks these two: the same answer as vox_skin's at every distance. (The block's place may be the window's: home is a multiple of 16.)
const char kVoxBuiltGlsl[] = R"GLSL(vec2 e_vox_wide(int side, vec3 d, float far, int cm, ivec3 b) {
  vec3 a = side == 4 ? vec3(1.0) : abs(d);
  float c = max(side == 1 ? a.x : (side == 2 ? a.z : a.y), 0.0001);
  return max(side == 1 ? a.zy : (side == 2 ? a.xy : a.xz), vec2(c)) * (far * 16.0 / u_vcam[12] * (float(cm) * 0.001) * (0.8 + float((b.x * 7 ^ b.y * 5 ^ b.z * 13) & 15) * 0.025) / c);
}
int e_vox_built(int ti, int side, ivec3 b, ivec2 q, vec2 k) {
  ivec2 l = max((floatBitsToInt(max(k, k * 1.5 - 0.5)) >> 23) - 126, 0);
  l = min(l - ivec2(greaterThan(l, ivec2(1))), 4);
  ivec2 z = ivec2(8) >> (l - ivec2(greaterThan(l, ivec2(2))));
  q += (ivec2(side == 1 ? b.z : b.x, side == 1 || side == 2 ? -b.y : b.z) & 1) * 8 + ((ivec2(1) << l) >> 1);
  q = (((q & 15) >> l) & (z - 1)) + 16 - z * 2;
  return e_vlook(176 + ti, q.y * 16 + q.x);
}
)GLSL";
const char kVoxSkinGlsl[] = R"GLSL(int e_vox_skin(int pk, int x, int z, int cm) {
  int id = pk & 127, side = (pk >> 8) & 7, y = (pk >> 16) & 65535, ti = e_vox_tex(id, side), kind = e_vox_kind(id);
  if (ti >= 160) return 134;
  vec2 k = e_vox_wide(side, e_vdir, e_vfar, cm, ivec3(x, y, z));
  ivec2 q = clamp(ivec2(e_vuv * 8.0), 0, 7);
  int fx = side == 0 ? e_vlook(173, id) : 0;
  if ((fx & 1) != 0) {
    int sl = int(u_view.z) / e_vlook(174, id); if ((fx & 4) != 0) sl = -sl;
    if ((fx & 2) != 0) { sl = q.x - sl; q.x = sl & 7; x += sl >> 3; } else { sl = q.y - sl; q.y = sl & 7; z += sl >> 3; }
  }
  bool wall = side == 1 || side == 2, plant = side == 4;
  if (plant || (kind & 32) != 0) {
    int t = wall ? (x + z) >> 1 & 127 | (y * 5 & 127) << 7 : x & 127 | (z & 127) << 7;
    t = e_vlook(496 + (t >> 8), t & 255) << 8;
    ivec2 l = max((floatBitsToInt(max(k, k * 2.0 - 1.0)) >> 23) - 126, 0);
    int lo = min(l.x, l.y), hi = min(max(l.x, l.y), 8), n = min((lo + min(hi, 1) * 2) >> 1, plant || (kind & 4) != 0 ? 2 : 3);
    l = min(max(min(l, 8) - ivec2(greaterThan(l, ivec2(lo + 1))), hi - 3) + (n >> 1 & n), plant ? 2 : 8);
    ivec2 m = (ivec2(1) << l) - 1, b = ~(m >> 3);
    if (side == 1) z &= b.x; else x &= b.x;
    if (wall) y &= b.y; else z &= b.y;
    uint r = uint(x) * 73856093u ^ uint(y) * 19349663u ^ uint(z) * 83492791u; r = ((r ^ (r >> 13)) * 625341585u) >> 16;
    if ((kind & 4) != 0 && hi == 0) r = 0u;
    ivec2 s = ivec2(r >> 4, r >> 8) & 7, o = s & m;
    q &= ~m;
    q = ivec2(q.x + (plant ? o.x : s.x), q.y + (plant || wall ? o.y : s.y)) & 7;
    return t | e_vlook(336 + ti, n * 64 + q.y * 8 + q.x);
  }
  int b = e_vox_built(ti, side, ivec3(x, y, z), q, k);
  return 32768 | (b == 255 ? e_vlook(160, ti) | 64 : b);
}
)GLSL";
// vox_sunlit: the sun map (console_vox_sun.cpp sunlit is the C++ twin: keep every expression equal). u_sun: row = the row of blocks counted towards the light, texel = line id modulo 512; bits 20.. the
// shadow's height (1/64 block), 10.. and 0.. a band (1/16). u_sunp: on, axis, step, offset, sideways step a row, climb a row, rows, and (endless worlds) the call's home minus the map's home, x and z.
const char kVoxSunGlsl[] = R"GLSL(uniform highp usampler2D u_sun;
uniform float u_sunp[9];
vec3 e_sunn = vec3(0.0, 1.0, 0.0);
float e_vox_sunn(float nx, float ny, float nz) { e_sunn = vec3(nx, ny, nz); return 0.0; }   // the face's normal first (the processor's natives take three numbers at most), then the point
float e_vox_sunlit(float x, float y, float z) {
  float nx = e_sunn.x, ny = e_sunn.y, nz = e_sunn.z;
  if (abs(nx) + abs(ny) + abs(nz) < 0.9995) { if (ny > 0.0) y = floor(y) + 1.0; x += nx * 0.5; z += nz * 0.5; }   // a face inside its cell (a slab, a step): lit as the whole block's
  if (u_sunp[0] < 0.5) return 1.0;
  vec2 q = vec2(x, z) SUNHOME, m = vec2(nx, nz);
  if (u_sunp[1] >= 0.5) { q = q.yx; m = m.yx; }
  q += m * vec2(0.01, SUNOFF);
  float a = u_sunp[2] * q.x + u_sunp[3], k = floor(a), h = y + ny * 0.01 + u_sunp[5] * (k + 1.0 - a);
  if (!(a >= 0.0 && a < u_sunp[6])) return 1.0;SUNSIDE
  float w = (q.y - u_sunp[4] * a) * SUNLINES - 0.5, wi = floor(w);
  int i = int(wi), j = i + 1, r = int(k);
  uvec2 t = uvec2(texelFetch(u_sun, ivec2(SUNTEX(i), r), 0).r, texelFetch(u_sun, ivec2(SUNTEX(j), r), 0).r);
  vec2 s = vec2(t >> 20u) * 0.015625, b0 = vec2((t >> 10u) & 1023u) * 0.0625, b1 = vec2(t & 1023u) * 0.0625;
  vec2 l = clamp((h - s) * SUNSOFT + 1.0, 0.0, 1.0) * (1.0 - clamp(min(h - b0, b1 - h) * SUNSOFT, 0.0, 1.0));
  float e = clamp((w - wi - 0.5) * SUNSHARP + 0.5, 0.0, 1.0);
  float o = float(texelFetch(u_vh, SUNOVER, 0).b);   // what hangs over this very column: a steep ray meets it before it leaves
  float under = y + ny * 0.01 < o ? clamp((h - o) * SUNSOFT, 0.0, 1.0) : 0.0;
  return (l.x * (1.0 - e) + l.y * e) * (1.0 - under);
}
)GLSL";
std::string sun_glsl(bool endless) {
    std::string s; s.append(kVoxSunGlsl); auto r = [&](const std::string& a, const std::string& b) { for (size_t p; (p = s.find(a)) != std::string::npos;) s.replace(p, a.size(), b); };
    auto f = [](float v) { char b[32]; std::snprintf(b, sizeof b, "%.6f", double(v)); return std::string(b); };
    r("SUNOFF", f(0.5f / float(vox::kSunLines))); r("SUNLINES", f(float(vox::kSunLines))); r("SUNSOFT", f(vox::kSunSoft)); r("SUNSHARP", f(vox::kSunSharp));
    r("SUNTEX(i)", vox::kSunLines == 2 ? "((i & 1) << 8) | ((i >> 1) & 255)" : "i & 255"); r("SUNTEX(j)", vox::kSunLines == 2 ? "((j & 1) << 8) | ((j >> 1) & 255)" : "j & 255");
    if (endless) {   // the map was swept from another home: places are moved by the difference, and the column over the point is the physical one
        r("SUNHOME", " + vec2(u_sunp[7], u_sunp[8])");
        r("SUNSIDE", "\n  if (!(q.y >= 0.0 && q.y < 256.0)) return 1.0;");
        r("SUNOVER", "ivec2((int(floor(z + nz * 0.01)) + u_ve[1]) & 255, (int(floor(x + nx * 0.01)) + u_ve[0]) & 255)");
    } else {
        r("SUNHOME", ""); r("SUNSIDE", "");
        r("SUNOVER", "ivec2(clamp(int(floor(z + nz * 0.01)), 0, 255), clamp(int(floor(x + nx * 0.01)), 0, 255))");
    }
    return s;
}

// Counting bits (plan 10.6): GLSL ES 3.00 has no bit count, so it is written out. The C++ twin is n_bits / n_low_bit in console_shader.cpp.
const char kBitsGlsl[] =
    "int e_bits(int a) { uint v = uint(a); v -= (v >> 1) & 0x55555555u; v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u); return int((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24); }\n"
    "int e_low_bit(int a) { uint v = uint(a); return v == 0u ? -1 : (floatBitsToInt(float(v & (~v + 1u))) >> 23) - 127; }\n";

const char kNoiseGlsl[] =
    "uint e_hh(int x, int y) { uint h = uint(x) * 0x9E3779B1u ^ uint(y) * 0x85EBCA77u; h = (h ^ (h >> 15)) * 0x2C1B3C6Du; return h ^ (h >> 13); }\n"
    "uint e_hh3(int x, int y, int z) { uint h = uint(x) * 0x9E3779B1u ^ uint(y) * 0x85EBCA77u ^ uint(z) * 0xC2B2AE3Du; h = (h ^ (h >> 15)) * 0x2C1B3C6Du; return h ^ (h >> 13); }\n"
    "int e_hash2(int a, int b) { return int(e_hh(a, b) >> 16); }\n"
    "int e_hash3(int a, int b, int c) { return int(e_hh3(a, b, c) >> 16); }\n"
    "int e_nfl(float x) { return int(clamp(floor(x), -1073741824.0, 1073741824.0)); }\n"
    "int e_nsm(int w) { return ((w * w >> 12) * (12288 - 2 * w)) >> 12; }\n"
    "int e_nlp(int a, int b, int w) { return a + (((b - a) * w) >> 12); }\n"
    "int e_nfx(float v) { return int((v - floor(v)) * 4096.0); }\n"
    "int e_nc3(int x, int y, int z) { return int(e_hh3(x, y, z) >> 16); }\n"
    "float e_noise2(float x, float y) {\n"
    "  int ix = e_nfl(x), iy = e_nfl(y), wx = e_nsm(e_nfx(x)), wy = e_nsm(e_nfx(y));\n"
    "  return float(e_nlp(e_nlp(int(e_hh(ix, iy) >> 16), int(e_hh(ix + 1, iy) >> 16), wx), e_nlp(int(e_hh(ix, iy + 1) >> 16), int(e_hh(ix + 1, iy + 1) >> 16), wx), wy)) * (1.0 / 65536.0);\n"
    "}\n"
    "float e_noise3(float x, float y, float z) {\n"
    "  int ix = e_nfl(x), iy = e_nfl(y), iz = e_nfl(z), wx = e_nsm(e_nfx(x)), wy = e_nsm(e_nfx(y)), wz = e_nsm(e_nfx(z));\n"
    "  int a = e_nlp(e_nlp(e_nc3(ix, iy, iz), e_nc3(ix + 1, iy, iz), wx), e_nlp(e_nc3(ix, iy + 1, iz), e_nc3(ix + 1, iy + 1, iz), wx), wy);\n"
    "  int b = e_nlp(e_nlp(e_nc3(ix, iy, iz + 1), e_nc3(ix + 1, iy, iz + 1), wx), e_nlp(e_nc3(ix, iy + 1, iz + 1), e_nc3(ix + 1, iy + 1, iz + 1), wx), wy);\n"
    "  return float(e_nlp(a, b, wz)) * (1.0 / 65536.0);\n"
    "}\n"
    "int e_g2(uint h, int dx, int dy) { int k = int((h >> 16) & 7u); int u = k < 6 ? dx : dy, v = k < 4 ? dy : 0; return ((k & 1) != 0 ? -u : u) + ((k & 2) != 0 ? -v : v); }\n"
    "int e_g3(uint h, int dx, int dy, int dz) { int k = int((h >> 16) & 15u); int u = k < 8 ? dx : dy, v = k < 4 ? dy : ((k == 12 || k == 14) ? dx : dz); return ((k & 1) != 0 ? -u : u) + ((k & 2) != 0 ? -v : v); }\n"
    "float e_pn(int v) { return float(clamp(v * 2 + 8192, 0, 16384)) * (1.0 / 16384.0); }\n"
    "float e_perlin2(float x, float y) {\n"
    "  int ix = e_nfl(x), iy = e_nfl(y), fx = e_nfx(x), fy = e_nfx(y), wx = e_nsm(fx), wy = e_nsm(fy);\n"
    "  int a = e_nlp(e_g2(e_hh(ix, iy), fx, fy), e_g2(e_hh(ix + 1, iy), fx - 4096, fy), wx);\n"
    "  int b = e_nlp(e_g2(e_hh(ix, iy + 1), fx, fy - 4096), e_g2(e_hh(ix + 1, iy + 1), fx - 4096, fy - 4096), wx);\n"
    "  return e_pn(e_nlp(a, b, wy));\n"
    "}\n"
    "float e_perlin3(float x, float y, float z) {\n"
    "  int ix = e_nfl(x), iy = e_nfl(y), iz = e_nfl(z), fx = e_nfx(x), fy = e_nfx(y), fz = e_nfx(z), wx = e_nsm(fx), wy = e_nsm(fy), wz = e_nsm(fz);\n"
    "  int a = e_nlp(e_nlp(e_g3(e_hh3(ix, iy, iz), fx, fy, fz), e_g3(e_hh3(ix + 1, iy, iz), fx - 4096, fy, fz), wx),\n"
    "                e_nlp(e_g3(e_hh3(ix, iy + 1, iz), fx, fy - 4096, fz), e_g3(e_hh3(ix + 1, iy + 1, iz), fx - 4096, fy - 4096, fz), wx), wy);\n"
    "  int b = e_nlp(e_nlp(e_g3(e_hh3(ix, iy, iz + 1), fx, fy, fz - 4096), e_g3(e_hh3(ix + 1, iy, iz + 1), fx - 4096, fy, fz - 4096), wx),\n"
    "                e_nlp(e_g3(e_hh3(ix, iy + 1, iz + 1), fx, fy - 4096, fz - 4096), e_g3(e_hh3(ix + 1, iy + 1, iz + 1), fx - 4096, fy - 4096, fz - 4096), wx), wy);\n"
    "  return e_pn(e_nlp(a, b, wz));\n"
    "}\n"
    "float e_layers(int n, int which, float x, float y, float z) {\n"
    "  n = clamp(n, 1, 6);\n"
    "  float sum = 0.0, amp = 1.0, s = 1.0;\n"
    "  for (int k = 0; k < n; k++) {\n"
    "    float v = which == 0 ? e_noise2(x * s, y * s) : (which == 1 ? e_noise3(x * s, y * s, z * s) : (which == 2 ? e_perlin2(x * s, y * s) : e_perlin3(x * s, y * s, z * s)));\n"
    "    sum += v * amp; amp *= 0.5; s *= 2.0;\n"
    "  }\n"
    "  float inv[7] = float[7](0.0, 1.0, 0.666666687, 0.571428597, 0.533333361, 0.516129017, 0.507936537);\n"
    "  return sum * inv[n];\n"
    "}\n"
    "float e_layers2n(float n, float x, float y) { return e_layers(int(n), 0, x, y, 0.0); }\n"

    "float e_layers2p(float n, float x, float y) { return e_layers(int(n), 2, x, y, 0.0); }\n"

    "uint e_nmix(uint h) { h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15; return h; }\n"
    "uint e_sh2(uint s, int x, int z) { return e_nmix(s + uint(x) * 0x9E3779B1u + uint(z) * 0x85EBCA77u); }\n"
    "uint e_sh3(uint s, int x, int y, int z) { return e_nmix(s + uint(x) * 0x9E3779B1u + uint(z) * 0x85EBCA77u + uint(y) * 0xC2B2AE3Du); }\n"
    "int e_nfade8(int i) { return (i * i * (768 - 2 * i)) >> 16; }\n"
    "int e_nfrac8(int v, int s) { int m = (1 << s) - 1; return s >= 8 ? (v & m) >> (s - 8) : (v & m) << (8 - s); }\n"
    "int e_nl8(int a, int b, int f) { return a + (((b - a) * f) >> 8); }\n"
    "int e_hills(int seed, int s, int x, int z) {\n"
    "  s = clamp(s, 0, 16);\n"
    "  int i = x >> s, k = z >> s, fx = e_nfade8(e_nfrac8(x, s)), fz = e_nfade8(e_nfrac8(z, s));\n"
    "  int a = int(e_sh2(uint(seed), i, k) & 65535u), b = int(e_sh2(uint(seed), i + 1, k) & 65535u);\n"
    "  int c = int(e_sh2(uint(seed), i, k + 1) & 65535u), d = int(e_sh2(uint(seed), i + 1, k + 1) & 65535u);\n"
    "  return e_nl8(e_nl8(a, b, fx), e_nl8(c, d, fx), fz);\n"
    "}\n"
    "int e_nh3(int seed, int a, int b, int c) { return int(e_sh3(uint(seed), a, b, c) & 65535u); }\n"
    "int e_hills3(int sd, int x, int y, int z) {   // the seed and the size come in one number: seed * 32 + size (a native takes 4 whole numbers at most)\n"
    "  int seed = sd >> 5, s = clamp(sd & 31, 0, 16);\n"
    "  int i = x >> s, j = y >> s, k = z >> s, fx = e_nfade8(e_nfrac8(x, s)), fy = e_nfade8(e_nfrac8(y, s)), fz = e_nfade8(e_nfrac8(z, s));\n"
    "  int p = e_nl8(e_nl8(e_nh3(seed, i, j, k), e_nh3(seed, i + 1, j, k), fx), e_nl8(e_nh3(seed, i, j, k + 1), e_nh3(seed, i + 1, j, k + 1), fx), fz);\n"
    "  int q = e_nl8(e_nl8(e_nh3(seed, i, j + 1, k), e_nh3(seed, i + 1, j + 1, k), fx), e_nl8(e_nh3(seed, i, j + 1, k + 1), e_nh3(seed, i + 1, j + 1, k + 1), fx), fz);\n"
    "  return e_nl8(p, q, fy);\n"
    "}\n";

// The console's block world. u_vox holds the cells (R8UI, 2048 to a row, index (x * sz + z) * sy + y, an air cell carries its light), u_vlook the
// textures and blocks (256 x 176), u_vdim = (sx, sy, sz, highest block). The C++ twin of every function is in console_vox_gpu.cpp: keep them equal.
const char kVoxGlsl[] =
    "uniform highp usampler2D u_vox;\n"
    "uniform highp usampler2D u_vlook;\n"
    "uniform highp usampler2D u_vh;\n"
    "uniform int u_vdx, u_vdy, u_vdz, u_vdt;\n"
    "#define u_vdim ivec4(u_vdx, u_vdy, u_vdz, u_vdt)\n"
    "uniform float u_vcam[24];\n"
    "vec3 e_vdir = vec3(0.0, 0.0, 1.0), e_vfrom = vec3(0.0);\n"
    "vec2 e_vuv = vec2(0.0);\n"
    "float e_vfar = 0.0;\n"
    "int e_vox_rawo(int x, int y, int z, int lo) {\n"
    "  if (x < 0 || z < 0 || x >= u_vdim.x || z >= u_vdim.z || y < 0) return 0;\n"
    "  if (y >= u_vdim.y) return 135;\n"
    "  int i = (x * u_vdim.z + z) * u_vdim.y + y + lo;\n"
    "  return int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r);\n"
    "}\n"
    "int e_vox_raw(int x, int y, int z) { return e_vox_rawo(x, y, z, 0); }\n"
    // the light plane: after the cells, when a block is defined as a cross (the texture is taller than the cells): the cells as the light sees them (a cross cell as the air it is)
    "int e_vox_lo() { int rn = (u_vdim.x * u_vdim.y * u_vdim.z + 2047) >> 11; return textureSize(u_vox, 0).y > rn ? rn << 11 : 0; }\n"
    "int e_vox_get(int x, int y, int z) { int r = e_vox_raw(x, y, z); return (r & 128) != 0 ? 0 : r; }\n"
    "int e_vox_dim(int i) { return i == 0 ? u_vdim.x : (i == 1 ? u_vdim.y : (i == 2 ? u_vdim.z : u_vdim.w)); }\n"
    "float e_vox_cam(int i) { return (i >= 0 && i < 24) ? u_vcam[i] : 0.0; }\n"
    "float e_vox_dir(float x, float y, float z) { e_vdir = vec3(x, y, z); return 0.0; }\n"
    "float e_vox_from(float x, float y, float z) { e_vfrom = vec3(x, y, z); return 0.0; }\n"
    "float e_vox_uv(float u, float v) { e_vuv = vec2(u, v); return 0.0; }\n"
    "int e_vlook(int row, int col) { return int(texelFetch(u_vlook, ivec2(col, row), 0).r); }\n"
    "int e_vox_kind(int id) { return e_vlook(163, id & 127); }\n"
    "int e_vox_tex(int id, int side) { return e_vlook(side == 0 ? 162 : 161, id & 127); }\n"
    "bool e_vox_near(float t, vec3 d, int side) { return side == 4 ? t < 9.0 : t * dot(d, d) < 9.0 * abs(side == 1 ? d.x : (side == 2 ? d.z : d.y)); }\n"
    "float e_vox_far(float f) { e_vfar = f; return 0.0; }\n"
    "float e_vox_dirc(int i) { return i == 0 ? e_vdir.x : (i == 1 ? e_vdir.y : (i == 2 ? e_vdir.z : 0.0)); }\n"
    "int e_vox_paint(int id, int side) {\n"
    "  float u = e_vuv.x, v = e_vuv.y;\n"
    "  int ti = e_vox_tex(id, side);\n"
    "  if (ti >= 160) return 6;\n"
    "  if (!e_vox_near(e_vfar, e_vdir, side)) return e_vlook(160, ti);\n"
    "  int t = e_vlook(ti, clamp(int(v * 8.0), 0, 7) * 8 + clamp(int(u * 8.0), 0, 7));\n"
    "  return t == 255 ? e_vlook(160, ti) : t;\n"
    "}\n"
    "int e_vox_main(int id, int side) { int ti = e_vox_tex(id, side); return ti >= 160 ? 6 : e_vlook(160, ti); }\n"
    R"GLSL(// ---- the block world's walk by heights (CPU twin: console_vox_gpu.cpp; keep them equal operation for operation) ----
// u_vh: the map, one read a turn: r the top, g and b the gap. Texel (z, x): column (x, z); texel (gz, 256 + gx): the group of 4 x 4 columns.
// r: 1 + the highest block; g: the top of the ground under the largest air gap; b: the underside of what hangs over it. (one RGBA read a turn measured
// faster.) The text follows the measured one (v_n4) and is not to be tidied without measuring on the handheld.
struct VHit { ivec3 c; int side, id; float t, u, v; };   // id: the block | its flags << 8
VHit e_vh;                                        // the last walk's hit for the natives (__vox_hi, __vox_h); the cart's own walk does not write it
int e_vox_cell(int i) { return int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r); }
bool e_vox_nearf(float t, vec3 d, int side) { return t < 9.0 * abs(side == 1 ? d.x : (side == 2 ? d.z : d.y)); }   // for a unit direction
bool e_vox_try(int i, ivec3 c, float t, int side, vec3 f, vec3 d, bool wet, inout VHit h) {
  int id = int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r);
  if (id == 0 || id >= 128) return false;
  int kind = e_vlook(163, id);
  if (wet && (kind & 1) != 0) return false;
  if ((kind & 16) != 0) {   // a cross: two planes, x = z and x + z = 1, from corner to corner of the cell; the nearer first; a clear texel lets the ray through (the twin: try_cell)
    vec3 o = f - vec3(c);
    float b1 = d.x - d.z, b2 = d.x + d.z;
    float t1 = abs(b1) > 1.0e-6 ? (o.z - o.x) * (1.0 / b1) : 3.0e38, t2 = abs(b2) > 1.0e-6 ? (1.0 - o.x - o.z) * (1.0 / b2) : 3.0e38;   // a product with the reciprocal: a chip's division is not always the exact one
    int ti = e_vlook(161, id);
    for (int k = 0; k < 2; k++) {
      float tp = (k == 0) == (t1 <= t2) ? t1 : t2;
      if (!(tp >= t && tp <= h.t)) continue;
      float px = o.x + d.x * tp, py = o.y + d.y * tp;
      if (!(px >= 0.0 && px < 1.0 && py >= 0.0 && py < 1.0)) continue;
      float u = clamp(px, 0.0, 0.999), v = clamp(0.999 - py, 0.0, 0.999);
      if (ti < 160) {
        int vr = int(v * 8.0), uc = int(u * 8.0);
        if (tp < 9.0) { if (e_vlook(ti, vr * 8 + uc) == 255) continue; }
        else { int rb = e_vlook(164, ti), cb = e_vlook(166, ti); if ((rb & 128) == 0 || vr < (rb & 7) || vr > ((rb >> 3) & 7) || uc < (cb & 7) || uc > ((cb >> 3) & 7)) continue; }
      }
      h.c = c; h.side = 4; h.id = id | (kind << 8); h.t = tp; h.u = u; h.v = v;
      return true;
    }
    return false;
  }
  vec3 q = f + d * t - vec3(c);
  h.u = clamp(side == 1 ? q.z : q.x, 0.0, 0.999);
  h.v = clamp((side == 1 || side == 2) ? 0.999 - q.y : q.z, 0.0, 0.999);
  if ((kind & 4) != 0 && e_vox_nearf(t, d, side)) {
    int ti = e_vlook(side == 0 ? 162 : 161, id);
    if (ti < 160 && e_vlook(ti, int(h.v * 8.0) * 8 + int(h.u * 8.0)) == 255) return false;
  }
  h.c = c; h.side = side; h.id = id | (kind << 8); h.t = t;
  return true;
}
// the first block of a ray: f and d finite, f.x f.z inside the world's columns, f.y >= 0, reach < 1e5 (the callers test that)
void e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {
  h.id = 0; h.c = ivec3(0); h.side = 0; h.t = reach; h.u = 0.0; h.v = 0.0;
  ivec3 c = ivec3(floor(f));
  vec3 q = step(0.0, d), inv = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0));
  ivec2 st = ivec2(q.xz) * 2 - 1;
  bool up = d.y >= 0.0;
  float far = up ? min(reach, (float(u_vdt) - f.y) * inv.y) : reach;
  bool wet = (e_vox_kind(e_vox_get(c.x, c.y, c.z)) & 1) != 0;
  ivec2 g = c.xz >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;
  vec2 tg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * inv.xz, dg = 4.0 * abs(inv.xz);
  float t = 0.0;
  int side = -1;                                  // -1: still in the cell the ray starts in, which is never a hit
  for (int i = 0; i < 48; i++) {                  // group by group, then column by column, then cell by cell
    float te = min(tg.x, tg.y);
    uvec4 m4 = texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0); float hh = float(m4.r);
    float tH = (hh - f.y) * inv.y;
    bool in4 = up ? (tH > t || (tH == t && t > 0.0)) : tH <= te;
    if (in4) { vec2 k = (vec2(m4.gb) - f.y) * inv.y; in4 = up ? !(k.x < t && k.y > te) : !(k.y < t && k.x > te); }
    if (in4) {
      float tc = up ? t : max(t, tH);
      ivec2 lo = g << 2;
      ivec2 p = clamp(ivec2(floor(f.xz + d.xz * tc)), lo, lo + 3);
      vec2 tx = (vec2(p) + q.xz - f.xz) * inv.xz, dx = abs(inv.xz);
      for (int j = 0; j < 8; j++) {
        float tn = min(tx.x, tx.y);
        uvec4 m1 = texelFetch(u_vh, p.yx, 0); float hc = float(m1.r);
        float th = (hc - f.y) * inv.y;
        bool in1 = up ? (th > tc || (th == tc && tc > 0.0)) : th <= tn;
        if (in1) { vec2 k = (vec2(m1.gb) - f.y) * inv.y; in1 = up ? !(k.x < tc && k.y > tn) : !(k.y < tc && k.x > tn); }
        if (in1) {
          float yv = f.y + d.y * tc; int yi = int(floor(yv)); if (tc > 0.0 && (float(yi) - f.y) * inv.y == tc && (up ? side == 2 : side == 1)) yi--;   // exactly on a y plane: after a z step the cell before the y step, after an x step the one after it (the old order z, y, x)
          int y = min(yi, int(hc) - 1), s = side; float tt = tc;
          if (!up && th >= tc && c.y >= int(hc)) { y = int(hc) - 1; tt = th; s = 0; }
          if (s < 0) y = c.y;
          int base = (p.x * u_vdz + p.y) * u_vdy;
          for (int k = 0; k < 64; k++) {
            if (tt > far || y < 0) break;                 // y < 0: a column without a block, or beyond the world, with a ray going down: nothing to read
            if (s >= 0 && e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, wet, h)) return;
            if (up) { y++; tt = (float(y) - f.y) * inv.y; s = 3; if (float(y) >= hc) break; }
            else { tt = (float(y) - f.y) * inv.y; y--; s = 0; if (y < 0) break; }
            if (tt > tn || (tt == tn && !(tx.x == tn && tx.y > tn))) break;   // a cell the ray reaches exactly where it leaves through an x plane is tried first (the old order: y before x)
          }
        }
        if (tn >= te || tn > far) break;
        tc = tn;
        if (tx.x < tx.y) { p.x += st.x; tx.x += dx.x; side = 1; } else { p.y += st.y; tx.y += dx.y; side = 2; }
      }
    }
    if (te > far) break;
    t = te;
    if (tg.x < tg.y) { g.x += st.x; tg.x += dg.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += dg.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }
  }
}
// 1.0 when nothing stands in the way of a climbing ray: walk(...).id == 0. Tests its numbers once; a ray with broken numbers (not below 1e6 in all), one that
// does not climb or starts under the floor finds nothing to hide it from: 0.0 (no light from below), 1.0 beside the world
float e_vox_clear(vec3 f, vec3 d, float reach) {
  ivec2 p = ivec2(floor(f.xz));
  reach = min(reach, 1.0e5);
  vec3 e_g = abs(f) + abs(d); if (!(e_g.x + e_g.y + e_g.z + abs(reach) < 1.0e6 && d.y > 0.0)) return 0.0;
  if (p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz || f.y < 0.0) return 1.0;
  int sx = p.x, sz = p.y;
  vec2 q = step(vec2(0.0), d.xz), inv = 1.0 / (max(abs(d.xz), vec2(0.000001)) * (q * 2.0 - 1.0)), dx = abs(inv);
  ivec2 st = ivec2(q) * 2 - 1, g = p >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;
  float ivy = 1.0 / max(d.y, 0.000001), far = min(reach, (float(u_vdt) - f.y) * ivy), t = 0.0;
  vec2 tg = (vec2(g << 2) + 4.0 * q - f.xz) * inv;
  int side = -1;
  VHit h; h.t = -1.0; int oy = int(floor(f.y));   // h.t < 0: a cross block is never in the way of a sun ray
  for (int i = 0; i < 48; i++) {
    float te = min(tg.x, tg.y);
    uvec4 m4 = texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0); float tH = (float(m4.r) - f.y) * ivy; bool in4 = tH > t || (tH == t && t > 0.0);
    if (in4) { vec2 k = (vec2(m4.gb) - f.y) * ivy; in4 = !(k.x < t && k.y > te); }
    if (in4) {
      float tc = t;
      ivec2 lo = g << 2; p = clamp(ivec2(floor(f.xz + d.xz * tc)), lo, lo + 3);
      vec2 tx = (vec2(p) + q - f.xz) * inv;
      for (int j = 0; j < 8; j++) {
        uvec4 m1 = texelFetch(u_vh, p.yx, 0); float tn = max(min(tx.x, tx.y), tc), hc = float(m1.r);
        float th = (hc - f.y) * ivy; bool in1 = th > tc || (th == tc && tc > 0.0);
        if (in1) { vec2 k = (vec2(m1.gb) - f.y) * ivy; in1 = !(k.x < tc && k.y > tn); }
        if (in1) {
          int yi = int(floor(f.y + d.y * tc)); if (tc > 0.0 && (float(yi) - f.y) * ivy == tc && side == 2) yi--;   // as in e_vox_go
          int y = side < 0 ? oy : yi, base = (p.x * u_vdz + p.y) * u_vdy, s = side; float tt = tc;
          for (int k = 0; k < 64; k++) {
            if (tt > far) break;
            if (s >= 0 && e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, false, h)) { if (((h.id >> 8) & 1) == 0 || (e_vox_kind(e_vox_get(sx, oy, sz)) & 1) == 0) return 0.0; }   // from inside liquid, liquid does not stand in the way (as in the walk): asked only when liquid is hit
            y++; tt = (float(y) - f.y) * ivy; s = 3;
            if (float(y) >= hc || tt > tn || (tt == tn && !(tx.x == tn && tx.y > tn))) break;
          }
        }
        if (tn >= te || tn > far) break;
        tc = tn;
        if (tx.x < tx.y) { p.x += st.x; tx.x += dx.x; side = 1; } else { p.y += st.y; tx.y += dx.y; side = 2; }
      }
    }
    if (te > far) break;
    t = te;
    if (tg.x < tg.y) { g.x += st.x; tg.x += 4.0 * dx.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += 4.0 * dx.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }
  }
  return 1.0;
}
// the natives' side of it (the CPU's staged way; the writer's own vox_walk and vox_clear call e_vox_go and e_vox_clear directly)
int e_vox_walk(float reach) {
  vec3 f = e_vfrom, d = e_vdir;
  vec3 e_g = abs(f) + abs(d); reach = min(reach, 1.0e5); ivec2 p = ivec2(floor(f.xz));
  VHit h; h.id = 0; h.c = ivec3(0); h.side = 0; h.t = reach; h.u = 0.0; h.v = 0.0;
  if (!(e_g.x + e_g.y + e_g.z + abs(reach) < 1.0e6) || p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz || f.y < 0.0) { e_vh = h; return 0; }   // broken numbers, a start beside the world's columns or under its floor: nothing
  e_vox_go(f, d, reach, h);
  e_vh = h;
  return h.id & 255;
}
vec3 e_cfrom = vec3(0.0), e_cdir = vec3(0.0, 1.0, 0.0);   // what vox_clear stages: apart from e_vfrom and e_vdir, which belong to the last walk's hit
float e_vox_cfrom(float x, float y, float z) { e_cfrom = vec3(x, y, z); return 0.0; }
float e_vox_cdir(float x, float y, float z) { e_cdir = vec3(x, y, z); return 0.0; }
float e_vox_clearr(float reach) { return e_vox_clear(e_cfrom, e_cdir, reach); }
int e_vox_hi(int i) { return i == 0 ? e_vh.c.x : (i == 1 ? e_vh.c.y : (i == 2 ? e_vh.c.z : (i == 3 ? e_vh.side : (i == 4 ? (e_vh.id & 255) : (e_vh.id >> 8))))); }
float e_vox_h(int i) { return i == 3 ? e_vh.t : (i == 5 ? e_vh.u : (i == 6 ? e_vh.v : 0.0)); }
)GLSL"
    "float e_vchan(int raw, int which) {\n"
    "  if ((raw & 128) == 0) return 0.0;\n"
    "  return which != 0 ? float((raw >> 3) & 15) * (1.0 / 15.0) : float(raw & 7) * (1.0 / 7.0);\n"
    "}\n"
    "float e_vox_light(int cs, int which) {\n"
    "  float u = e_vuv.x, v = e_vuv.y;\n"
    "  int ax = (cs & 511) - 1, ay = ((cs >> 9) & 511) - 1, az = ((cs >> 18) & 511) - 1, side = (cs >> 27) & 7;\n"
    "  int lo = e_vox_lo();\n"
    "  float own = e_vchan(e_vox_rawo(ax, ay, az, lo), which);\n"
    "  ivec3 sa = ivec3(1, 0, 0), sb = ivec3(0, 0, 1);\n"
    "  float fa = u, fb = v;\n"
    "  if (side == 4) { fa = 0.5; fb = 0.5; }\n"
    "  else if (side == 1) { sa = ivec3(0, 0, 1); sb = ivec3(0, 1, 0); fb = 1.0 - v; }\n"
    "  else if (side == 2) { sa = ivec3(1, 0, 0); sb = ivec3(0, 1, 0); fb = 1.0 - v; }\n"
    "  int da = fa < 0.5 ? -1 : 1, db = fb < 0.5 ? -1 : 1;\n"
    "  ivec3 p = ivec3(ax, ay, az);\n"
    "  ivec3 pa = p + da * sa, pb = p + db * sb, pd = p + da * sa + db * sb;\n"
    "  int ra = e_vox_rawo(pa.x, pa.y, pa.z, lo), rb = e_vox_rawo(pb.x, pb.y, pb.z, lo), rd = e_vox_rawo(pd.x, pd.y, pd.z, lo);\n"
    "  float la = (ra & 128) != 0 ? e_vchan(ra, which) : own * 0.8;\n"
    "  float lb = (rb & 128) != 0 ? e_vchan(rb, which) : own * 0.8;\n"
    "  float ld = ((ra & 128) == 0 && (rb & 128) == 0) ? la : ((rd & 128) != 0 ? e_vchan(rd, which) : own * 0.8);\n"
    "  float wa = fa < 0.5 ? 0.5 - fa : fa - 0.5, wb = fb < 0.5 ? 0.5 - fb : fb - 0.5;\n"
    "  return own * (1.0 - wa) * (1.0 - wb) + la * wa * (1.0 - wb) + lb * (1.0 - wa) * wb + ld * wa * wb;\n"
    "}\n"
    R"GLSL(// the light in front of a face from four cells: x the sky's, y the lamps' (as e_vox_light), z the corner shade 0..1. cs: x + 1, y + 1, z + 1 of the air cell in 9 bits each, its side from bit 27.
// Two blocks (0: none) and liquid cast no shade.
vec3 e_vox_light3(int cs, int soft1, int soft2) {
  float u = e_vuv.x, v = e_vuv.y;
  ivec3 p = ivec3((cs & 511) - 1, ((cs >> 9) & 511) - 1, ((cs >> 18) & 511) - 1), sa = ivec3(1, 0, 0), sb = ivec3(0, 0, 1);
  int side = (cs >> 27) & 7;
  float fa = u, fb = v;
  if (side == 4) { fa = 0.5; fb = 0.5; }   // a cross: the light of its own cell, no blend
  else if (side == 1) { sa = ivec3(0, 0, 1); sb = ivec3(0, 1, 0); fb = 1.0 - v; }
  else if (side == 2) { sb = ivec3(0, 1, 0); fb = 1.0 - v; }
  if (fa < 0.5) sa = -sa;
  if (fb < 0.5) sb = -sb;
  int r0, ra, rb, rd, lo = e_vox_lo();
  if (p.x > 0 && p.z > 0 && p.y > 0 && p.x < u_vdx - 1 && p.z < u_vdz - 1 && p.y < u_vdy - 1) {   // away from the world's walls: neighbours by offsets
    int i = (p.x * u_vdz + p.z) * u_vdy + p.y + lo, oa = (sa.x * u_vdz + sa.z) * u_vdy + sa.y, ob = (sb.x * u_vdz + sb.z) * u_vdy + sb.y;
    r0 = e_vox_cell(i); ra = e_vox_cell(i + oa); rb = e_vox_cell(i + ob); rd = e_vox_cell(i + oa + ob);
  } else {
    ivec3 a = p + sa, b = p + sb, e = a + sb;
    r0 = e_vox_rawo(p.x, p.y, p.z, lo); ra = e_vox_rawo(a.x, a.y, a.z, lo); rb = e_vox_rawo(b.x, b.y, b.z, lo); rd = e_vox_rawo(e.x, e.y, e.z, lo);
  }
  bool aa = ra >= 128, ab = rb >= 128, ad = rd >= 128;
  vec2 own = r0 >= 128 ? vec2(e_vchan(r0, 0), e_vchan(r0, 1)) : vec2(0.0), dim = own * 0.8;
  vec2 la = aa ? vec2(e_vchan(ra, 0), e_vchan(ra, 1)) : dim, lb = ab ? vec2(e_vchan(rb, 0), e_vchan(rb, 1)) : dim;
  vec2 ld = (!aa && !ab) ? la : (ad ? vec2(e_vchan(rd, 0), e_vchan(rd, 1)) : dim);
  float wa = abs(fa - 0.5), wb = abs(fb - 0.5);
  vec2 l = own * (1.0 - wa) * (1.0 - wb) + la * wa * (1.0 - wb) + lb * (1.0 - wa) * wb + ld * wa * wb;
  bool ba = !aa && ra != 0 && ra != soft1 && ra != soft2 && (e_vox_kind(ra) & 17) == 0, bb = !ab && rb != 0 && rb != soft1 && rb != soft2 && (e_vox_kind(rb) & 17) == 0;
  bool bd = (ba && bb) || (!ad && rd != 0 && rd != soft1 && rd != soft2 && (e_vox_kind(rd) & 17) == 0);
  return vec3(l, (ba ? wa * (1.0 - wb) : 0.0) + (bb ? (1.0 - wa) * wb : 0.0) + (bd ? wa * wb : 0.0));
}
vec3 e_vl = vec3(0.0);
int e_vox_l3(int cs, int soft1, int soft2) { e_vl = e_vox_light3(cs, soft1, soft2); return 0; }
float e_vox_l(int i) { return i == 0 ? e_vl.x : (i == 1 ? e_vl.y : e_vl.z); }
)GLSL"
    "float e_vox_sky(int cs) { return e_vox_light(cs, 0); }\n"
    "float e_vox_lamp(int cs) { return e_vox_light(cs, 1); }\n";

// The prelude of an endless world (docs/guide/40-console/00-ember-pocket.md, "Endless worlds"): kVoxGlsl, which stays as it is, byte for byte, with the walls of the bounded
// world turned into wraps. A shader counts places from home, the window's corner: the column (x, z) of the shader is the physical column ((x + u_ve[0]) & 255, (z + u_ve[1]) & 255),
// its group of 4 x 4 is ((g + (u_ve[0] >> 2)) & 63, ...), and the cells of a piece of 16 x 16 columns lie in the texture as one rectangle of 1,024 x 16 texels (a column's 64
// cells along x, e_vox_tx). u_ve (the ints of console_vox_gpu.hpp end_frame): 0 and 1 home modulo 256, 2 and 3 home (vox_home), 4 the ready cells round the eye (the walks end at
// their square), 5 and 6 the eye's cell. CPU twin: the `endless` branches of console_vox_gpu.cpp. Made once, from the text above: a text that a piece no longer finds gives an
// empty prelude and the shader is refused (shader_endless_test sees that).
std::string endless_vox_glsl() {
    static const std::string text = [] {
        std::string v; v += kVoxGlsl;
        bool good = true;
        auto sub = [&](const std::string& a, const std::string& b) {
            const size_t i = v.find(a);
            if (i == std::string::npos || v.find(a, i + 1) != std::string::npos) { good = false; return; }
            v.replace(i, a.size(), b);
        };
        sub("uniform float u_vcam[24];\n", "uniform float u_vcam[24];\nuniform int u_ve[8];                               // an endless world: home modulo 256 (x, z), home (x, z), ready cells, the eye's cell (x, z)\n");
        sub(R"E(int e_vox_rawo(int x, int y, int z, int lo) {
  if (x < 0 || z < 0 || x >= u_vdim.x || z >= u_vdim.z || y < 0) return 0;
  if (y >= u_vdim.y) return 135;
  int i = (x * u_vdim.z + z) * u_vdim.y + y + lo;
  return int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r);
}
)E", R"E(ivec2 e_vox_tx(int px, int pz) { return ivec2((pz & 31) << 6, ((px & 240) << 3) | ((pz >> 5) << 4) | (px & 15)); }   // the texel of cell y = 0 of the physical column (px, pz): a piece is a rectangle, y adds to x
int e_vox_rawo(int x, int y, int z, int lo) {   // lo: the rows of the light plane
  if (y < 0) return 0;
  if (y >= 64) return 135;
  ivec2 t = e_vox_tx((x + u_ve[0]) & 255, (z + u_ve[1]) & 255);
  return int(texelFetch(u_vox, ivec2(t.x + y, t.y + lo), 0).r);
}
)E");
        sub("int e_vox_lo() { int rn = (u_vdim.x * u_vdim.y * u_vdim.z + 2047) >> 11; return textureSize(u_vox, 0).y > rn ? rn << 11 : 0; }", "int e_vox_lo() { return textureSize(u_vox, 0).y > 2048 ? 2048 : 0; }");
        sub("int e_vox_cell(int i) {", R"E(float e_vox_sq(vec3 f, vec2 q, vec2 inv) {   // where the ray leaves the square of the ready cells, a little short of it (the first cell beyond is entered exactly there)
  vec2 p = mix(vec2(u_ve[5] - u_ve[4] + 1, u_ve[6] - u_ve[4] + 1), vec2(u_ve[5] + u_ve[4], u_ve[6] + u_ve[4]), q);
  vec2 t = (p - f.xz) * inv;
  return min(t.x, t.y) - 0.001;
}
int e_vox_cell(int i) {)E");
        sub("bool e_vox_try(int i, ivec3 c, float t, int side, vec3 f, vec3 d, bool wet, inout VHit h) {\n  int id = int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r);",
            "bool e_vox_try(ivec2 i, ivec3 c, float t, int side, vec3 f, vec3 d, bool wet, inout VHit h) {\n  int id = int(texelFetch(u_vox, ivec2(i.x + c.y, i.y), 0).r);");
        // the walk
        sub("  float far = up ? min(reach, (float(u_vdt) - f.y) * inv.y) : reach;\n", "  float far = up ? min(reach, (float(u_vdt) - f.y) * inv.y) : reach;\n  far = min(far, e_vox_sq(f, q.xz, inv.xz));\n");
        sub("  ivec2 g = c.xz >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;\n  vec2 tg = (vec2(g << 2) + 4.0 * q.xz", "  ivec2 g = c.xz >> 2, ge = ivec2(u_ve[0], u_ve[1]) >> 2;\n  vec2 tg = (vec2(g << 2) + 4.0 * q.xz");
        sub("    uvec4 m4 = texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0); float hh = float(m4.r);", "    ivec2 gp = (g + ge) & 63; uvec4 m4 = texelFetch(u_vh, ivec2(gp.y, 256 + gp.x), 0); float hh = float(m4.r);");
        sub("        uvec4 m1 = texelFetch(u_vh, p.yx, 0); float hc = float(m1.r);", "        ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float hc = float(m1.r);");
        sub("          int base = (p.x * u_vdz + p.y) * u_vdy;\n", "          ivec2 base = e_vox_tx(pp.x, pp.y);\n");
        sub("e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, wet, h)", "e_vox_try(base, ivec3(p.x, y, p.y), tt, s, f, d, wet, h)");
        sub("if (tg.x < tg.y) { g.x += st.x; tg.x += dg.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += dg.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }",
            "if (tg.x < tg.y) { g.x += st.x; tg.x += dg.x; side = 1; } else { g.y += st.y; tg.y += dg.y; side = 2; }");
        // the sun walk
        sub("  if (p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz || f.y < 0.0) return 1.0;\n", "  if (f.y < 0.0) return 1.0;\n");
        sub("  ivec2 st = ivec2(q) * 2 - 1, g = p >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;\n", "  ivec2 st = ivec2(q) * 2 - 1, g = p >> 2, ge = ivec2(u_ve[0], u_ve[1]) >> 2;\n");
        sub("far = min(reach, (float(u_vdt) - f.y) * ivy), t = 0.0;\n", "far = min(reach, (float(u_vdt) - f.y) * ivy), t = 0.0;\n  far = min(far, e_vox_sq(f, q, inv));\n");
        sub("    uvec4 m4 = texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0); float tH = ", "    ivec2 gp = (g + ge) & 63; uvec4 m4 = texelFetch(u_vh, ivec2(gp.y, 256 + gp.x), 0); float tH = ");
        sub("        uvec4 m1 = texelFetch(u_vh, p.yx, 0); float tn = max(", "        ivec2 pp = (p + ivec2(u_ve[0], u_ve[1])) & 255; uvec4 m1 = texelFetch(u_vh, pp.yx, 0); float tn = max(");
        sub("          int y = side < 0 ? oy : yi, base = (p.x * u_vdz + p.y) * u_vdy, s = side; float tt = tc;", "          int y = side < 0 ? oy : yi, s = side; float tt = tc; ivec2 base = e_vox_tx(pp.x, pp.y);");
        sub("e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, false, h)", "e_vox_try(base, ivec3(p.x, y, p.y), tt, s, f, d, false, h)");
        sub("if (tg.x < tg.y) { g.x += st.x; tg.x += 4.0 * dx.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += 4.0 * dx.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }",
            "if (tg.x < tg.y) { g.x += st.x; tg.x += 4.0 * dx.x; side = 1; } else { g.y += st.y; tg.y += 4.0 * dx.y; side = 2; }");
        // the staged walk, the corner shade (its neighbours by offsets are bounded-world arithmetic: always by rows of the window), the heights
        sub("|| p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz || f.y < 0.0) { e_vh = h; return 0; }", "|| f.y < 0.0) { e_vh = h; return 0; }");
        sub("  if (p.x > 0 && p.z > 0 && p.y > 0 && p.x < u_vdx - 1 && p.z < u_vdz - 1 && p.y < u_vdy - 1) {", "  if (false) {");
        return good ? v : std::string();
    }();
    return text;
}
const char kVoxTopEndlessGlsl[] =
    "int e_vtop(int x, int z) { ivec2 p = (ivec2(x, z) + ivec2(u_ve[0], u_ve[1])) & 255; return int(texelFetch(u_vh, ivec2(p.y, p.x), 0).r) - 1; }\n";
const char kVoxHomeGlsl[] = "int e_vhome(int i) { return i == 0 ? u_ve[2] : u_ve[3]; }\n";
const char kVoxHomeBoundedGlsl[] = "int e_vhome(int i) { return 0; }\n";

// The fewest digits that read back as the same f32, whether the reader goes by way of an f64 or not: 0.6 and not 0.600000024.
std::string fmt_float(double v) {
    const float f = float(v);
    std::string s(64, '\0');
    for (int digits = glsl_text_kind() == GlslText::Short ? 6 : 9;; ++digits) {
        s.resize(64);
        s.resize(size_t(std::snprintf(&s[0], s.size(), "%.*g", digits, double(f))));   // at most 16 characters
        if (digits >= 9 || (std::strtof(s.c_str(), nullptr) == f && float(std::strtod(s.c_str(), nullptr)) == f)) break;
    }
    // GLSL wants a point whatever the C locale is: a windowed host loads the first cart while its window library may switch the locale
    // for a moment (SDL's X11 start does), and "0,5" would be two arguments. Everything that is not a digit, a sign or the exponent's e
    // is the locale's decimal mark (one or more bytes); "inf" and "nan" stay as they are.
    if (s.find("inf") == std::string::npos && s.find("nan") == std::string::npos) {
        std::string t;
        bool mark = false;
        for (char c : s) {
            const bool plain = (c >= '0' && c <= '9') || c == '+' || c == '-' || c == 'e';
            if (plain) { t += c; mark = false; }
            else if (!mark) { t += '.'; mark = true; }
        }
        s.swap(t);
    }
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find("inf") == std::string::npos &&
        s.find("nan") == std::string::npos)
        s += ".0";
    return s;
}

// What the native table's binding names become in GLSL: {glsl spelling, cost in tenths of ns}.
struct NativeMap { const char* glsl; int64_t cost; int args; };
const std::map<std::string, NativeMap>& native_map() {
    static const std::map<std::string, NativeMap> m = {
        {"sqrt", {"sqrt", 30, 1}},        {"floor", {"floor", kCostStep, 1}}, {"ceil", {"ceil", kCostStep, 1}},
        {"abs", {"abs", kCostStep, 1}},   {"abs_i64", {"abs", kCostStep, 1}}, {"round", {"floor(0.5 + ", kCostStep, 1}},
        {"min_f32", {"min", kCostStep, 2}}, {"max_f32", {"max", kCostStep, 2}}, {"clamp_f32", {"clamp", kCostStep, 3}},
        {"min_i64", {"min", kCostStep, 2}}, {"max_i64", {"max", kCostStep, 2}}, {"clamp_i64", {"clamp", kCostStep, 3}},
        {"lerp_f32", {"mix", kCostStep, 3}},
        {"__sin", {"sin", kCostSin, 1}},   {"__cos", {"cos", kCostSin, 1}},   {"__tan", {"tan", 40, 1}},
        {"__atan2", {"atan", 60, 2}},      {"__exp", {"exp", kCostSin, 1}},   {"__log", {"log", kCostSin, 1}},
        {"__pow", {"pow", 44, 2}},         {"__fract", {"fract", kCostStep, 1}},
        {"__lit", {"e_lit", kCostStep, 2}}, {"__dither", {"e_dither", 40, 2}},
        // the console's block world (console_vox_gpu.cpp is the CPU twin of each). A walk is counted as its worst case, 192 cells.
        {"__vox_top", {"e_vtop", 30, 2}},      {"__vox_run", {"e_vrun", 40, 3}},      {"__vox_home", {"e_vhome", kCostStep, 1}},
        {"__vox_get", {"e_vox_get", 60, 3}},   {"__vox_dim", {"e_vox_dim", kCostStep, 1}}, {"__vox_cam", {"e_vox_cam", kCostStep, 1}},
        {"__vox_dir", {"e_vox_dir", kCostStep, 3}}, {"__vox_from", {"e_vox_from", kCostStep, 3}}, {"__vox_uv", {"e_vox_uv", kCostStep, 2}},
        {"__vox_far", {"e_vox_far", kCostStep, 1}}, {"__vox_dirc", {"e_vox_dirc", kCostStep, 1}}, {"__vox_walk", {"e_vox_walk", 12000, 1}}, {"__vox_start", {"e_vox_start", 200, 2}}, {"__vox_h", {"e_vox_h", kCostStep, 1}},
        {"__vox_hi", {"e_vox_hi", kCostStep, 1}}, {"__vox_clear", {"e_vox_clearr", 12000, 1}}, {"__vox_cfrom", {"e_vox_cfrom", kCostStep, 3}}, {"__vox_cdir", {"e_vox_cdir", kCostStep, 3}}, {"__vox_l3", {"e_vox_l3", 2500, 3}}, {"__vox_l", {"e_vox_l", kCostStep, 1}},
        {"__vox_kind", {"e_vox_kind", 60, 1}}, {"__vox_paint", {"e_vox_paint", 150, 2}}, {"__vox_main", {"e_vox_main", 100, 2}}, {"__vox_skin", {"e_vox_skin", 200, 4}},
        {"__vox_sky", {"e_vox_sky", 250, 1}},  {"__vox_lamp", {"e_vox_lamp", 250, 1}},
        {"__vox_sunlit", {"e_vox_sunlit", 300, 3}}, {"__vox_sunn", {"e_vox_sunn", 5, 3}},
        // whole-number noise and hashes (plan 10.4; console_noise.hpp is the CPU twin). Measured on the G31: noise 11 ns, 3D and perlin 19, a layer more each time
        {"__hash2", {"e_hash2", 20, 2}},       {"__hash3", {"e_hash3", 25, 3}},
        {"__noise2", {"e_noise2", 110, 2}},    {"__noise3", {"e_noise3", 190, 3}},   {"__perlin2", {"e_perlin2", 190, 2}}, {"__perlin3", {"e_perlin3", 330, 3}},
        {"__layers2n", {"e_layers2n", 110, 3}}, {"__layers2p", {"e_layers2p", 190, 3}},
        {"__bits", {"e_bits", 19, 1}},         {"__low_bit", {"e_low_bit", 10, 1}},
        {"__hills", {"e_hills", 120, 4}},      {"__hills3", {"e_hills3", 200, 4}},
    };
    return m;
}
const std::map<std::string, NativeMap>& native_map_all() {
    static const std::map<std::string, NativeMap> m = [] {
        std::map<std::string, NativeMap> r = native_map();
        static std::vector<std::string> names;   // the strings the entries point to
        names.reserve(16);
        for (int n = 1; n <= 6; ++n)
            for (int w = 0; w < 2; ++w) {
                names.push_back("e_layers3" + std::string(w ? "p" : "n") + std::to_string(n));
                r["__layers3" + std::string(w ? "p" : "n") + std::to_string(n)] = {names.back().c_str(), (w ? 330 : 190) * n, 3};
            }
        return r;
    }();
    return m;
}

bool is_draw_native(const std::string& n) {
    static const std::unordered_set<std::string> s = {
        "cls", "pset", "rect", "rectb", "line", "circ", "circb", "spr", "spr_fit", "sprite", "text", "num", "cursor", "color", "pal",
        "palr", "tscale", "cam", "camera", "zsprite", "light", "backlight", "tile", "map", "shade", "__shade"};
    return s.count(n) != 0;
}

struct Bounds {
    int64_t lo = 0;
    int64_t hi = 0;
    bool ok = false;
    static Bounds any() { return {0, 0, false}; }
    static Bounds make(int64_t l, int64_t h, int64_t top) {
        if (l > h || l < -top || h > top) return any();
        return {l, h, true};
    }
    static Bounds join(Bounds a, Bounds b) {
        if (!a.ok || !b.ok) return any();
        return {std::min(a.lo, b.lo), std::max(a.hi, b.hi), true};
    }
};

struct FnState {
    const FuncDecl* fn = nullptr;
    std::string glsl;      // the function's own text
    int64_t cost = 0;
    int64_t size = 0;                       // tenths of a step: the text written out in full (plan 10.1)
    int64_t counted = 0;                    // steps the counted loops of this function may take (turns times the cost of a turn), the helpers' included
    std::map<int, int64_t> uses;            // every helper this one reaches, how many places it is written in
    Bounds bounds = Bounds::any();          // the range of values it can return when known (Writer::bounds)
    bool done = false;
};

class Writer {
public:
    Writer(const Program& p, const GlobalsBlock& gb, const StructLayoutTable& lay, GlslOut& o, const std::set<std::string>& marked) : prog_(p), gb_(gb), lay_(lay), out_(o), marked_(marked) {}

    // The things of the game (GameName::id) whose names met another name in the text just written. Empty: every name is its own.
    const std::set<std::string>& clashes() const { return clashes_; }

    bool run(const FuncDecl& root) {
        root_ = &root;
        std::string root_name;
        try {
            root_name = emit_fn(root);
        } catch (Stop&) {
            return false;
        }
        if (!out_.errs.empty()) return false;
        // work limit (plan 6.2): the worst case of one pixel
        const int64_t ns = fns_[root.slot].cost / 10;
        out_.cost = sat_add(ns, std::min<int64_t>(kShaderTurnBudget, fns_[root.slot].counted));   // the counted loops are bounded by the budget, not free
        out_.size = fns_[root.slot].size / 10;
        if (ns > kShaderPixelCostLimit) {
            too_much(ns);
            return false;
        }
        if (ns > kShaderPixelCostHint && !out_.uses_vox)   // a block-world shader is a ray walk (1,200 ns before anything else): the hint would fire for every one
            out_.warns.push_back({root.loc.line, root.loc.col,
                                  "this shader may take " + std::to_string(ns) + " ns a pixel in the worst case; the handheld may need coarser pixels"});
        const bool can_fuse = out_.grid_w == 0 && !out_.reads_last && out_.grid_reads == 0;
        const bool may_leave = out_.can_leave || out_.ret_dyn;
        std::string g; g += kPrelude;
        if (out_.grid_w > 0) {   // a grid's pass draws one whole number (an f32's bits) a cell into an R32UI target: the picture's three outputs go
            for (size_t at; (at = g.find("layout(location")) != std::string::npos;) g.erase(at, g.find('\n', at) - at + 1);
            for (const char* drop : {"uniform sampler2D u_fb", "uniform mediump sampler2D u_lut", "uniform int u_fuse", "uniform float u_level"})
                if (size_t at = g.find(drop); at != std::string::npos) g.erase(at, g.find('\n', at) - at + 1);
            g += "layout(location = 0) out highp uvec4 o_grid;\n";
        } else if (!can_fuse) {  // a shader that reads before() or a grid is never fused: omit the fused outputs and samplers
            for (const char* drop : {"layout(location = 1)", "layout(location = 2)", "uniform sampler2D u_fb", "uniform mediump sampler2D u_lut", "uniform int u_fuse", "uniform float u_level"})
                if (size_t at = g.find(drop); at != std::string::npos) g.erase(at, g.find('\n', at) - at + 1);
        }
        if (out_.reads_pict || (can_fuse && may_leave)) {
            g += kPicGlsl;
            if (out_.reads_pict) g += kPgetGlsl;
        }
        if (out_.uses_vox) {
            if (out_.endless) {
                const std::string& ev = endless_vox_glsl();
                if (ev.empty()) fail(root.loc, "internal: the endless prelude no longer matches the bounded one");
                g += ev;
            } else g += kVoxGlsl;
        }
        if (out_.uses_see) g += "uniform highp usampler2D u_hit;                   // vox_see: where each ray ended, from the walk pass (see_glsl)\n";
        if (out_.uses_behind) g += "uniform highp usampler2D u_hitb;                  // vox_see with panes: what the pass with clear blocks did to each ray: the pane and the place (RGBA32UI)\n";
        if (uses_skin_) { g += kVoxBuiltGlsl; g += kVoxSkinGlsl; }
        if (uses_sun_) g += sun_glsl(out_.endless);
        if (uses_vox_run_) {
            g += out_.endless ? "#define E_RC(v, i) (((v) + u_ve[i]) & 255)\n#define E_VR_OK(x, z) (true)\n"
                              : "#define E_RC(v, i) (v)\n#define E_VR_OK(x, z) ((x) >= 0 && (z) >= 0 && (x) < u_vdx && (z) < u_vdz)\n";
            g += kVoxRunGlsl;
        }
        if (uses_vox_top_) g += out_.endless ? kVoxTopEndlessGlsl : kVoxTopGlsl;
        if (out_.reads_last) g += kLastGlsl;
        for (unsigned k = 0; k < 8; ++k)
            if (out_.grid_reads & (1u << k)) {
                const std::string n = std::to_string(k);
                g += "uniform highp usampler2D u_grid" + n + ";   // a grid a shader fills: exactly its cells\n";
                g += "uint e_g" + n + "(int x, int y) { ivec2 s = textureSize(u_grid" + n + ", 0); if (x < 0 || y < 0 || x >= s.x || y >= s.y) return 0u; return texelFetch(u_grid" + n + ", ivec2(x, y), 0).r; }\n";
            }
        if (uses_vox_home_) g += out_.endless ? kVoxHomeGlsl : kVoxHomeBoundedGlsl;
        if (uses_bits_) g += kBitsGlsl;
        if (uses_udiv_) g += "uint e_udiv(uint a, uint b) { return b == 0u ? 0u : a / b; }\n";
        if (uses_umod_) g += "uint e_umod(uint a, uint b) { return b == 0u ? 0u : a % b; }\n";
        if (uses_noise_) { g += kNoiseGlsl; g += noise_layers3_glsl(); }
        if (!out_.turn_cost.empty()) g += "int e_left = " + std::to_string(kShaderTurnBudget) + ";   // the steps the loops with an exit may still take (plan 10.1)\n";
        find_clashes(g);   // (all of the console's own text stands in g now, and nothing of the game yet)
        for (const ShaderArray& a : out_.arrays) {
            g += "uniform usampler2D " + a.glsl_name + ";\n";
            g += "uint " + cells_name(a.key) + "(int i) { return (i >= 0 && i < " + std::to_string(a.len) + ") ? texelFetch(" + a.glsl_name +
                 ", ivec2(i & " + std::to_string(kArrayRow - 1) + ", i >> 11), 0).r : 0u; }\n";
        }
        if (uses_sget_)   // a pixel of sprite id: 0 to 15, -1 where it is clear or outside the sprite (the sheet holds 255 there), as the game's own sget
            g += "int e_sget(int id, int x, int y) {\n  if (id < 0 || id >= 64 || x < 0 || y < 0 || x >= 32 || y >= 32) return -1;\n  uint v = e_a_0sheet(id * 1024 + y * 32 + x);\n  return v < 16u ? int(v) : -1;\n}\n";
        for (const ShaderUniform& u : out_.uniforms)
            g += std::string("uniform ") + (u.kind == 0 ? "float" : "int") + " " + u.glsl_name + ";\n";
        g += struct_text_;
        for (const int slot : order_) g += fns_[slot].glsl;
        if (out_.grid_w > 0) {
            g += "void main() {\n";
            g += "  ivec2 p = ivec2(gl_FragCoord.xy);\n";
            g += std::string("  o_grid = uvec4(") + (out_.grid_float ? "floatBitsToUint(" : "uint(") + root_name + "(p.x, p.y)), 0u, 0u, 1u);\n";
            g += "}\n";
            shorten(g);
            if (int64_t(g.size()) > kShaderTextLimit) {
                refuse(root.loc, "written out, this shader is " + commas(int64_t(g.size())) + " bytes of program; the limit is " + commas(kShaderTextLimit) + ". Use fewer helpers, or fewer places that call them");
                return false;
            }
            out_.glsl = std::move(g);
            return true;
        }
        if (!can_fuse) {
            g += "void main() {\n";
            if (out_.pw == 1 && out_.ph == 1)
                g += "  float e_px = floor(gl_FragCoord.x) + u_view.x, e_py = floor(gl_FragCoord.y) + u_view.y;\n";
            else
                g += "  float e_px = float(int(gl_FragCoord.x) / " + std::to_string(out_.pw) + " * " + std::to_string(out_.pw) + ") + u_view.x, e_py = float(int(gl_FragCoord.y) / " +
                     std::to_string(out_.ph) + " * " + std::to_string(out_.ph) + ") + u_view.y;\n";
            g += "  int v = " + root_name + "(e_px, e_py);\n";
            if (may_leave)
                g += "  if (v < 0) { o_col = vec4(16.0 / 255.0, 1.0, 1.0, 1.0); return; }\n";
            g += "  int dp = (v >> 16) & 32767, lb = (v >> 8) & 127, c = v & 15;\n";
            g += "  int d16 = dp == 0 ? 65535 : dp - 1;\n";
            g += "  int idx = ((c < 8 ? u_pal0 : u_pal1) >> (4 * (c & 7))) & 15; float lvl = lb > 0 ? float(lb - 1) : u_view.w;\n";
            g += "  o_col = vec4(float(idx) / 255.0, lvl / 255.0, float(d16 & 255) / 255.0, float(d16 >> 8) / 255.0);\n";
            g += "}\n";
        } else {
        g += "void main() {\n";
        g += "  ivec2 p = ivec2(gl_FragCoord.xy);\n";
        g += "  int fb = 16, hu = 0;\n";
        g += "  if (u_fuse != 0) { fb = int(texelFetch(u_fb, p, 0).r * 255.0 + 0.5); if (u_away != 0) hu = int(texelFetch(u_hu, p, 0).r * 255.0 + 0.5); }\n";
        g += "  bool over = fb < 16;                         // the cart drew over the shader here: HUD, text, a sprite\n";
        g += "  int idx = fb, d16 = 65535, sidx = 0; float lvl = 255.0, slvl = 255.0;\n";
        g += "  if (!over || hu >= 16) {                     // under an opaque HUD pixel the shader is not worked out at all\n";
        if (out_.pw == 1 && out_.ph == 1)
            g += "    float e_px = floor(gl_FragCoord.x) + u_view.x, e_py = floor(gl_FragCoord.y) + u_view.y;\n";
        else   // `@shader(w, h)`: every w x h block of the screen takes the value worked out at its corner (the CPU version does the same)
            g += "    float e_px = float(int(gl_FragCoord.x) / " + std::to_string(out_.pw) + " * " + std::to_string(out_.pw) + ") + u_view.x, e_py = float(int(gl_FragCoord.y) / " +
                 std::to_string(out_.ph) + " * " + std::to_string(out_.ph) + ") + u_view.y;\n";
        g += "    int v = " + root_name + "(e_px, e_py);\n";
        if (may_leave) {
            g += "    if (v < 0) {                                 // leave the pixel: the game's own, whatever it drew beneath the call\n";
            g += "      if (u_fuse == 0) { o_col = vec4(16.0 / 255.0, 1.0, 1.0, 1.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }   // the long way: red 16 (colours are 0..15), and the fix-up pass puts the pixel back\n";
            g += "      vec4 sn = texelFetch(u_pic, p, 0);           // the fused pass reads it from the snapshot (reusing u_pic: r colour, a light; no distance: 65535)\n";
            g += "      sidx = int(sn.r * 255.0 + 0.5); slvl = floor(sn.a * 255.0 + 0.5);\n";
            g += "    } else {\n";
        }
        // blue and alpha: the pixel's distance for deep() (1/128 block, 16 bits; 65535 for none), so that sprites can hide behind it
        g += "    int dp = (v >> 16) & 32767, lb = (v >> 8) & 127, c = v & 15;\n";
        g += "    d16 = dp == 0 ? 65535 : dp - 1;\n";
        g += "    sidx = ((c < 8 ? u_pal0 : u_pal1) >> (4 * (c & 7))) & 15; slvl = lb > 0 ? float(lb - 1) : u_view.w;\n";
        if (may_leave) g += "    }\n";
        g += "    if (over) { vec4 z = texelFetch(u_dz, p, 0); if (int(z.r * 255.0 + 0.5) + 256 * int(z.a * 255.0 + 0.5) >= d16) over = false; }   // the sprite stands behind the land\n";
        g += "  }\n";
        g += "  if (over) { if (u_plane != 0) lvl = floor(texelFetch(u_lp, p, 0).r * 255.0 + 0.5); }\n";
        g += "  else { idx = sidx; lvl = slvl; }\n";
        g += "  if (u_fuse == 0) { o_col = vec4(float(idx) / 255.0, lvl / 255.0, float(d16 & 255) / 255.0, float(d16 >> 8) / 255.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }   // today's output\n";
        g += "  o_idx = vec4(float(idx) / 255.0, 0.0, 0.0, 1.0);\n";
        g += "  o_lvl = vec4(lvl / 255.0, 0.0, 0.0, 1.0);\n";
        g += "  o_col = texture(u_lut, vec2((float(idx) + 0.5) / 16.0, ((lvl > 100.5 ? u_level : lvl) + 0.5) / 256.0));\n";
        g += "}\n";
        }
        shorten(g);
        if (int64_t(g.size()) > kShaderTextLimit) {
            refuse(root.loc, "written out, this shader is " + commas(int64_t(g.size())) + " bytes of program; the limit is " + commas(kShaderTextLimit) +
                                 ". Use fewer helpers, or fewer places that call them");
            return false;
        }
        out_.glsl = std::move(g);
        return true;
    }

private:
    const Program& prog_;
    const GlobalsBlock& gb_;
    const StructLayoutTable& lay_;
    GlslOut& out_;
    std::string struct_text_;                     // the GLSL structs, dependencies first
    std::set<std::string> struct_done_;
    const FuncDecl* root_ = nullptr;
    std::map<int, FnState> fns_;
    std::vector<int> order_;
    std::vector<int> stack_;                      // slots being written (recursion check)
    std::vector<std::map<std::string, Bounds>> scopes_;   // the names a line can see, innermost last; with each the range it can hold when known (see bounds())
    std::set<std::string> uniform_seen_;
    const FuncDecl* cur_ = nullptr;
    std::vector<Loc> call_locs_;   // the lines of the calls that led to the function being written (for messages)
    int64_t cost_ = 0;                            // tenths of ns of the function being written
    int64_t size_ = 0;                            // the same function written out in full: both sides of every branch, every helper at each call (tenths of a step)
    int64_t counted_ = 0;                         // steps of the counted loops of the function being written (plan 10.1)
    std::map<int, int64_t> uses_;                 // helpers this function reaches and in how many places
    bool uses_skin_ = false;
    bool uses_sun_ = false;
    bool uses_sget_ = false;                      // sget: the sprite sheet is one of the arrays
    bool uses_vox_top_ = false;                   // vox_top
    bool uses_vox_run_ = false;                   // vox_run
    bool uses_vox_home_ = false;                  // vox_home
    bool uses_bits_ = false;                      // bits or low_bit
    bool uses_udiv_ = false;                      // compound /= on an unsigned local
    bool uses_umod_ = false;                      // compound %= on an unsigned local
    bool uses_noise_ = false;                     // noise, hash or hills: the prelude gets the whole-number noise
    bool saw_exit_loop_ = false;                  // a loop with `break` or `return` was met (the pass without the turn counter)
    std::vector<uint32_t> loop_lines_;            // the lines of the loops that run more than once

    static std::string sanitize(const std::string& s) {
        std::string r;
        for (char c : s) r += (std::isalnum((unsigned char)c) || c == '_') ? c : '_';
        for (size_t i; (i = r.find("__")) != std::string::npos;) r.replace(i, 2, "_u");   // GLSL reserves names with two underscores
        if (!r.empty() && r[0] == '_') r.insert(0, 1, 'u');                                 // (what stands before the name ends in one)
        return r;
    }

    // ---- the names of the game in the chip's text ----
    // A name of the game is "e_" and the name, as the console's own are. So it can meet one of those (a function `imod`, a local `lit`) or another of the game: functions of one name in two
    // namespaces, `a__b` beside `a_ub`, a local `hero_x` beside the field `hero.x`. The writer notes who has which name; what has met another is written once more with a mark made of its
    // whole name (shader_to_glsl). A shader whose names are all different, nearly every one, keeps its text to the letter, and the handheld the programs it has built.
    struct GameName { std::string id, types; bool fn = false, global = false; };   // id: what it is in the game; types: of a function's parameters (GLSL tells functions of one name apart by them)
    std::string marked(const std::string& base, const std::string& id) const {
        if (!marked_.count(id)) return base;
        uint32_t h = 2166136261u;
        for (char c : id) h = (h ^ uint8_t(c)) * 16777619u;
        char mark[16];
        std::snprintf(mark, sizeof mark, "%sx%08x", base.back() == '_' ? "" : "_", unsigned(h));
        return base + mark;
    }
    void note_name(const std::string& name, const GameName& who) {
        std::vector<GameName>& v = names_[name];
        for (GameName& o : v) if (o.id == who.id) { o.global = o.global || who.global; return; }
        v.push_back(who);
    }
    std::string var_name(const std::string& key, bool global = false) {   // a local, a parameter, a global (by its key)
        const std::string id = "v " + key, r = marked("e_" + sanitize(key), id);
        note_name(r, {id, "", false, global});
        return r;
    }
    std::string cells_name(const std::string& key) {   // the function that reads a cell of the array
        const std::string id = "a " + key, r = marked("e_a_" + sanitize(key), id);
        note_name(r, {id, "int,", true});
        return r;
    }
    static std::string fn_id(const FuncDecl& fn) { return "f " + std::to_string(fn.slot) + " " + fn.name; }
    // the library's vox_clear is a function of the console's own text, and so is its name (special_vox)
    static bool is_library_clear(const FuncDecl& fn) {
        if (fn.name != "vox_clear" || fn.params.size() != 3 || fn.body.stmts.empty()) return false;
        auto* first = ast_as<const ExprStmt*>(static_cast<const Stmt*>(fn.body.stmts[0].get()));
        auto* call = first ? ast_as<const CallExpr*>(static_cast<const Expr*>(first->expr.get())) : nullptr;
        return call && call->name == "__vox_cfrom";
    }
    std::string fn_name(const FuncDecl& fn) const { return is_library_clear(fn) ? std::string("e_vox_clear") : marked("e_" + sanitize(fn.name), fn_id(fn)); }

    // own: the console's part of the text. Its functions (name and the types of their parameters) and its variables, as far as they stand outside every function.
    void find_clashes(const std::string& own) {
        std::map<std::string, std::set<std::string>> fns;
        std::set<std::string> vars, called;
        std::vector<std::string> word;                    // the words since the last `;`, `}` or preprocessor line, outside braces and parentheses
        int brace = 0;
        auto is_word = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
        for (const auto& f : fns_) {   // what the game's functions call: only there can a local hide a function
            const std::string& t = f.second.glsl;
            for (size_t i = t.find('('); i != std::string::npos; i = t.find('(', i + 1)) { size_t b = i; while (b > 0 && is_word(t[b - 1])) --b; if (b < i) called.insert(t.substr(b, i - b)); }
        }
        for (size_t i = 0; i < own.size();) {
            const char c = own[i];
            if (c == '/' && own.compare(i, 2, "//") == 0) { i = std::min(own.find('\n', i), own.size()); continue; }
            if (c == '#') { do { i = std::min(own.find('\n', i), own.size()); } while (i < own.size() && own[i - 1] == '\\' && ++i); word.clear(); continue; }
            if (c == '{') { ++brace; ++i; continue; }
            if (c == '}') { if (brace > 0) --brace; word.clear(); ++i; continue; }
            if (brace > 0) { ++i; continue; }
            if (c == '(') {
                int deep = 0;
                size_t e = i;
                do { if (own[e] == '(') ++deep; if (own[e] == ')') --deep; ++e; } while (e < own.size() && deep > 0);
                size_t n = e;
                while (n < own.size() && std::isspace((unsigned char)own[n])) ++n;
                if (word.size() >= 2 && n < own.size() && own[n] == '{') {   // a function: the word before each parameter's name is its type
                    std::string types;
                    std::vector<std::string> w;
                    for (size_t k = i + 1; k < e; ++k) {
                        if (is_word(own[k])) { size_t z = k; while (is_word(own[z])) ++z; w.push_back(own.substr(k, z - k)); k = z - 1; }
                        else if (own[k] == ',' || k + 1 == e) { if (w.size() >= 2) types += w[w.size() - 2] + ","; w.clear(); }
                    }
                    fns[word.back()].insert(types);
                    word.clear();
                }
                i = e;
                continue;
            }
            if (is_word(c)) {
                size_t e = i;
                while (e < own.size() && is_word(own[e])) ++e;
                word.push_back(own.substr(i, e - i));
                i = e;
                continue;
            }
            if (c == ';' || c == '=' || c == ',' || c == '[') { if (!word.empty()) vars.insert(word.back()); if (c == ';') word.clear(); }
            ++i;
        }
        for (const auto& n : names_) {
            const bool made_up = n.first.size() > 4 && n.first.compare(0, 3, "e_S") == 0 && std::strchr("cvgk", n.first[3]) && std::isdigit((unsigned char)n.first[4]);   // the names a `switch` is written with
            const auto con = fns.find(n.first);
            std::set<std::string> seen;
            size_t variables = 0;
            for (const GameName& g : n.second) variables += g.fn ? 0 : 1;
            for (const GameName& g : n.second) {
                bool met = made_up || vars.count(n.first);
                if (g.fn) met = met || (con != fns.end() && con->second.count(g.types)) || !seen.insert(g.types).second || n.first == "e_px" || n.first == "e_py";   // (main calls them so)
                else met = met || (con != fns.end() && (g.global || called.count(n.first))) || variables > 1 || variables < n.second.size();   // (a variable hides every function of its name)
                if (met) clashes_.insert(g.id);
            }
        }
    }
    const std::set<std::string>& marked_;
    std::map<std::string, std::vector<GameName>> names_;
    std::set<std::string> clashes_;

    [[noreturn]] void fail(const Loc& l, const std::string& m) {
        // a grid's own read and write functions are text the console wrote (shader_prep): what is wrong in one of them is wrong in the author's line that
        // uses the grid, so that line is named (the place in the written text means nothing to the author)
        const Loc at = (cur_ && cur_->name.rfind("ember_grid_", 0) == 0 && !call_locs_.empty()) ? call_locs_.back() : l;
        out_.errs.push_back({at.line, at.col, m});
        throw Stop{};
    }
    // the running cost is a lower bound of the worst case, so a shader is refused as soon as it passes the limit
    static constexpr int64_t kCostCap = int64_t(1) << 60;
    static int64_t sat_add(int64_t a, int64_t b) { return a > kCostCap - b ? kCostCap : a + b; }
    static int64_t sat_mul(int64_t a, int64_t b) {
        if (a <= 0 || b <= 0) return 0;
        return a > kCostCap / b ? kCostCap : a * b;
    }
    // sz: what the step adds to the written-out size (a native's text is one call, however much work it does: the prelude holds it once)
    void add_cost(int64_t v, int64_t sz = -1) {
        cost_ = sat_add(cost_, v);
        size_ = sat_add(size_, sz < 0 ? std::min<int64_t>(v, kCostArray) : sz);
        check_cost();
        check_size();
    }
    void check_size() {
        if (size_ / 10 > kShaderSizeLimit) {
            too_big();
            throw Stop{};
        }
    }
    void too_big() {
        std::string m = "written out in full this shader has more than " + commas(kShaderSizeLimit) + " steps, which is the limit (both sides of every `if` count, and a helper counts once for each place that calls it)";
        const FuncDecl* top = nullptr;
        int64_t most = 1;
        for (const auto& u : uses_)
            if (u.second > most) { most = u.second; top = find_slot(u.first); }
        if (top) m += ". `" + top->name + "` is used in " + commas(most) + " places: call it in fewer places, or call it once and keep the result";
        refuse(cur_ ? cur_->loc : root_->loc, m);
    }
    static std::string commas(int64_t v) { return shaderkit::commas(v); }
    void check_cost() {
        if (cost_ / 10 > kShaderPixelCostLimit) {
            too_much(cost_ / 10);
            throw Stop{};
        }
    }
    void too_much(int64_t ns) {
        auto commas = [](int64_t v) {   // 91000 -> "91,000"
            std::string d = std::to_string(v), r;
            for (size_t i = 0; i < d.size(); ++i) { if (i && (d.size() - i) % 3 == 0) r += ','; r += d[i]; }
            return r;
        };
        // the model counts one step as one nanosecond of a pixel (plan 6.2)
        out_.needs_turns = saw_exit_loop_;
        std::string m = out_.turns_pass ? "outside its loops that can end with `break` or `return` this shader may take " + commas(ns) + " steps for one pixel; the limit is " + commas(kShaderPixelCostLimit) + "."
                                        : "this shader may take " + commas(ns) + " steps for one pixel; the limit is " + commas(kShaderPixelCostLimit) + ".";
        if (loop_lines_.size() >= 2) {
            m += " The loops in lines ";
            for (size_t i = 0; i < loop_lines_.size(); ++i)
                m += (i ? (i + 1 == loop_lines_.size() ? " and " : ", ") : "") + std::to_string(loop_lines_[i]);
            m += " multiply: lower one of them";
        } else if (loop_lines_.size() == 1) {
            m += " The loop in line " + std::to_string(loop_lines_[0]) + " is most of it: lower it";
        }
        refuse(loop_lines_.empty() ? root_->loc : Loc{loop_lines_[0], 1}, m);
    }

    void refuse(const Loc& l, const std::string& m) { out_.errs.push_back({l.line, l.col, m}); }

    const FuncDecl* find_slot(int slot) const {
        for (const FuncDecl& f : prog_.funcs)
            if (f.slot == slot) return &f;
        return nullptr;
    }
    // (by the key, `M::x`: the checker has put it in place of the name. By the bare name the first of two with one name was taken, whichever was meant)
    const GlobalDecl* find_global(const std::string& key) const {
        for (const GlobalDecl& g : prog_.globals)
            if (g.key() == key) return &g;
        return nullptr;
    }
    bool is_local(const std::string& n) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            if (it->count(n)) return true;
        return false;
    }

    std::string gl_type(const Type* t, const Loc& l) {
        if (!t) fail(l, "this value has no type the shader can use");
        if (t->is_slice || t->array_len > 0 || t->is_lambda || t->is_fn_handle || t->is_gc_ref)
            fail(l, "a shader can use numbers, bools, vec2, vec3 and structs of them, not " + t->to_string());
        if (!t->struct_name.empty()) return glsl_struct(t->struct_name, l);
        switch (t->prim) {
        case Prim::Bool: return "bool";
        case Prim::F32: return "float";
        case Prim::F64: fail(l, "a shader works in f32, not f64: write numbers like 0.5 or -1.0f (an f64 value cannot be used here)");
        case Prim::I8: case Prim::I16: case Prim::I32: case Prim::I64: return "int";
        case Prim::U8: case Prim::U16: case Prim::U32: case Prim::U64: return "uint";
        case Prim::Void: return "void";
        }
        return "int";
    }

    // a struct as a GLSL type: vec2 and vec3 are GLSL's own, every other struct is declared once, before the functions
    static std::string sfield(const std::string& st, const std::string& f) { return (st == "vec2" || st == "vec3") ? f : "f_" + sanitize(f); }
    std::string glsl_struct(const std::string& name, const Loc& l) {
        if (name == "vec2" || name == "vec3") return name;
        const std::string gn = "S_" + sanitize(name);
        if (struct_done_.count(gn)) return gn;
        const StructDecl* sd = nullptr;
        for (const StructDecl& d : prog_.structs) if (d.name == name) sd = &d;
        if (!sd) fail(l, "unknown struct `" + name + "`");
        std::string body;
        for (const FieldDecl& f : sd->fields) {
            const std::string ft = gl_type(f.ty.get(), l);
            body += "  " + ft + " " + sfield(name, f.name) + ";\n";
        }
        struct_done_.insert(gn);
        struct_text_ += "struct " + gn + " {\n" + body + "};\n";
        return gn;
    }

    static bool is_uns(const Type* t) { return t && (t->prim == Prim::U8 || t->prim == Prim::U16 || t->prim == Prim::U32 || t->prim == Prim::U64); }
    static bool is_flt(const Type* t) { return t && t->prim == Prim::F32 && t->struct_name.empty() && !t->is_slice && t->array_len == 0; }
    static bool is_vecty(const Type* t) { return t && (t->struct_name == "vec2" || t->struct_name == "vec3"); }
    static bool is_bl(const Type* t) { return t && t->prim == Prim::Bool; }

    // The library's `vox_walk(from, dir, reach) -> Hit` and `vox_clear(p, d, reach) -> f32` are Ember text made by shader_prep.cpp over the staged natives; the CPU runs
    // that text. The GPU gets the same functions written straight in GLSL (the cart's Hit built from the walk's local hit, no global in between: that was 2 to
    // 3 ms on the handheld). Returns false when the function is not the library's, or the cart's Hit has fields the walk does not fill by name and type.
    bool special_vox(const FuncDecl& fn, const Type& rt, std::string& body) {
        const bool see = g_shader_see_gpu && fn.name == "vox_see" && fn.params.size() == 3 && !rt.struct_name.empty() && !fn.body.stmts.empty();
        if (fn.params.size() != 3 || fn.body.stmts.empty()) return false;
        auto* first = ast_as<ExprStmt*>(fn.body.stmts[0].get());
        auto* call = first ? ast_as<CallExpr*>(first->expr.get()) : nullptr;
        if (!call && !see) return false;
        if (call && fn.name == "vox_clear" && call->name == "__vox_cfrom") return true;
        if (!see && (fn.name != "vox_walk" || call->name != "__vox_dir" || rt.struct_name.empty())) return false;
        const StructDecl* sd = nullptr;
        for (const StructDecl& d : prog_.structs) if (d.name == rt.struct_name) sd = &d;
        if (!sd) return false;
        std::string hit, miss;
        bool want_f = false;     // the Hit has a field `panes`: the cart reads how many panes the ray went through and the first one's texel
        for (const FieldDecl& f : sd->fields) if (f.name == "panes" || f.name == "pane") want_f = true;   // (either of the two alone, too)
        if (want_f && !see) return false;
        const bool want_b = see; // every walk of the pass reads the pane word and the true place of its hit (u_hitb): behind a bend they do not follow from the look
        bool has_farx = false;   // the Hit has a field `farx`: for a far cell the sun byte (bits 0..7) and a lamp bit (bit 8), else 0
        bool has_land = false;   // the Hit has a field `land` (a cart with a far map): 1 for a cell of the far map, else 0
        for (const FieldDecl& f : sd->fields) {
            const Type* ty = f.ty.get();
            if (!ty) return false;
            std::string h, m;
            const bool whole = f.name == "id" || f.name == "x" || f.name == "y" || f.name == "z" || f.name == "side" || f.name == "land" || f.name == "farx" || (want_f && (f.name == "panes" || f.name == "pane"));
            if (f.name == "land") has_land = true;
            if (f.name == "farx") has_farx = true;
            const bool real = f.name == "far" || f.name == "u" || f.name == "v";
            const bool vec = f.name == "at" || f.name == "out";
            if (!whole && !real && !vec) return false;
            if (vec) {
                if (ty->struct_name != "vec3") return false;
                h = f.name == "at" ? (want_b ? "e_pt + n * 0.002" : "e_from + e_dir * h.t + n * 0.002") : "n";
                m = f.name == "at" ? (want_b ? "(e_bent ? e_at : e_from)" : "e_from") : (want_b ? "(e_bent ? e_dir : vec3(0.0, 1.0, 0.0))" : "vec3(0.0, 1.0, 0.0)");   // (a miss behind a pane: `out` is the direction the ray has at its end, for the sky)
            } else {
                if (!ty->struct_name.empty() || ty->is_slice || ty->array_len > 0) return false;
                const bool isf = ty->prim == Prim::F32;
                const bool isi = ty->is_int() && !is_uns(ty), isu = is_uns(ty);
                if (real != isf || (whole && !isi && !isu)) return false;
                const std::string cast = isu ? "uint" : "";
                std::string he, me;
                if (f.name == "id") { he = "h.id & 255"; me = "0"; }
                else if (f.name == "x") { he = "h.c.x"; me = "0"; }
                else if (f.name == "y") { he = "h.c.y"; me = "0"; }
                else if (f.name == "z") { he = "h.c.z"; me = "0"; }
                else if (f.name == "side") { he = "h.side"; me = "0"; }
                else if (f.name == "land") { he = see ? "e_land" : "0"; me = "0"; }
                else if (f.name == "farx") { he = see ? "e_farx" : "0"; me = "0"; }
                else if (f.name == "panes") { he = "int((e_pw >> 10) & 3u)"; me = he; }
                else if (f.name == "pane") { he = "int(e_pw)"; me = he; }
                else if (f.name == "far") { he = "h.t"; me = "e_reach"; }
                else if (f.name == "u") { he = "h.u"; me = "0.0"; }
                else { he = "h.v"; me = "0.0"; }
                h = isu ? "uint(" + he + ")" : he;
                m = isu ? "uint(" + me + ")" : me;
            }
            hit += std::string(hit.empty() ? "" : ", ") + h;
            miss += std::string(miss.empty() ? "" : ", ") + m;
        }
        const std::string st = glsl_struct(rt.struct_name, fn.loc);
        if (see && out_.far && !has_land) fail(fn.loc, "a cart with an @far function needs the field `land: i64` in its `Hit`");
        if (see) {   // the first pass has done the walk: read where this pixel's ray ended
            out_.uses_see = true; if (want_b) out_.uses_behind = true;
            const std::string bread = want_b ?
                "  uvec4 wb = uvec4(0u); if (e_p.x >= 0 && e_p.y >= 0 && e_p.x < 160 && e_p.y < 144) wb = texelFetch(u_hitb, e_p, 0);\n"
                "  uint e_pw = wb.x & 0x3fffffffu; bool e_bent = e_pw != 0u; vec3 e_at = e_from;   // behind a pane: the direction at the end of the ray (its signs; the pane's bend keeps the sizes) and the exact place of the hit\n"
                "  if (e_bent) { e_dir = abs(e_dir) * vec3((wb.x & 0x40000u) != 0u ? -1.0 : 1.0, (wb.x & 0x80000u) != 0u ? -1.0 : 1.0, (wb.x & 0x100000u) != 0u ? -1.0 : 1.0); e_vdir = e_dir; e_at = uintBitsToFloat(wb.yzw); }\n" : std::string();
            body =                "  float e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
               "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
               "  e_vdir = e_dir; ivec2 e_p = ivec2(floor(vec2(e_x, e_y) - u_view.xy)); uvec2 w = uvec2(0xffffffffu, 0u); if (e_p.x >= 0 && e_p.y >= 0 && e_p.x < 160 && e_p.y < 144) w = texelFetch(u_hit, e_p, 0).rg;\n"
               + bread + std::string(out_.far ? "  uint e_wy = (w.x >> 31) != 0u && w.x != 0xffffffffu ? (w.y & ~511u) : w.y; float t = uintBitsToFloat(e_wy);" : "  float t = uintBitsToFloat(w.y);") + " if (w.x == 0xffffffffu || !(t <= e_reach)) return " + st + "(" + miss + ");\n"
               + std::string(has_land ? "  int e_land = 0;\n" : "") + std::string(has_farx ? "  int e_farx = 0;\n" : "") +
               std::string(out_.far ? "  VHit h;\n"
               "  if ((w.x >> 31) != 0u) {   // a cell of the far map: the pass packed its side, block, top block and its place beside the eye's cell\n"
               "    e_land = 1; " + std::string(has_farx ? "e_farx = int(w.y & 511u); " : "") + "h.side = int((w.x >> 29) & 3u); h.id = int((w.x >> 22) & 127u); int ly = int((w.x >> 16) & 63u);\n"
               "    h.c = ivec3((int(w.x & 255u) - 128 + (u_ve[5] >> 2)) * 4, ly, (int((w.x >> 8) & 255u) - 128 + (u_ve[6] >> 2)) * 4); h.t = t;\n"
               "    vec3 p = " + std::string(want_b ? "e_bent ? e_at : e_from + e_dir * t" : "e_from + e_dir * t") + "; vec3 r = vec3((p.x - float(h.c.x)) * 0.25, p.y - float(ly), (p.z - float(h.c.z)) * 0.25);\n"
               "    h.u = clamp(h.side == 1 ? r.z : r.x, 0.0, 0.999); h.v = clamp((h.side == 1 || h.side == 2) ? 0.999 - r.y : r.z, 0.0, 0.999);\n"
               "  } else {\n  " : "  VHit h; ") +
               "h.c = ivec3(int(w.x & 1023u), int((w.x >> 20) & 127u), int((w.x >> 10) & 1023u)); h.side = int((w.x >> 27) & 7u); h.t = t; h.id = " + std::string(out_.endless ? "e_vox_rawo(h.c.x, h.c.y, h.c.z, 0)" : "e_vox_cell((h.c.x * u_vdz + h.c.z) * u_vdy + h.c.y)") + ";\n"
               "  vec3 q = " + std::string(want_b ? "(e_bent ? e_at : e_from + e_dir * t)" : "e_from + e_dir * t") + " - vec3(h.c); h.u = clamp(h.side == 1 ? q.z : q.x, 0.0, 0.999); h.v = clamp((h.side == 1 || h.side == 2 || h.side == 4) ? 0.999 - q.y : q.z, 0.0, 0.999);\n"
               + std::string(out_.far ? "  }\n" : "") +
               std::string(want_b ? "  vec3 e_pt = e_bent ? e_at : e_from + e_dir * h.t;\n" : "") +
               "  vec3 n = vec3(0.0); if (h.side == 0) n.y = 1.0; else if (h.side == 3) n.y = -1.0; else if (h.side == 1) n.x = e_dir.x >= 0.0 ? -1.0 : 1.0; else if (h.side == 2) n.z = e_dir.z >= 0.0 ? -1.0 : 1.0; else n.y = 1.0;\n"
               "  if ((w.x >> 30) == 1u) n *= 0.998;                 // a face inside its cell (a slab's top): see kInnerNormal\n"
               "  return " + st + "(" + hit + ");\n";
            return true;
        }
        body = "  e_vdir = e_dir;                                     // the paint and the depth of this hit read the direction of the last walk\n"
               "  vec3 e_g = abs(e_from) + abs(e_dir); float e_rc = min(e_reach, 1.0e5); ivec2 e_p = ivec2(floor(e_from.xz));\n"
               "  if (!(e_g.x + e_g.y + e_g.z + abs(e_rc) < 1.0e6) || " + std::string(out_.endless ? "" : "e_p.x < 0 || e_p.y < 0 || e_p.x >= u_vdx || e_p.y >= u_vdz || ") + "e_from.y < 0.0) return " + st + "(" + miss + ");\n"
               "  VHit h; e_vox_go(e_from, e_dir, e_rc, h);\n"
               "  if (h.id == 0) return " + st + "(" + miss + ");\n"
               "  vec3 n = vec3(0.0); if (h.side == 0) n.y = 1.0; else if (h.side == 3) n.y = -1.0; else if (h.side == 1) n.x = e_dir.x >= 0.0 ? -1.0 : 1.0; else if (h.side == 2) n.z = e_dir.z >= 0.0 ? -1.0 : 1.0; else n.y = 1.0;\n"
               "  return " + st + "(" + hit + ");\n";
        return true;
    }

    // ---- functions ----
    std::string emit_fn(const FuncDecl& fn) {
        const std::string nm = fn_name(fn);
        auto it = fns_.find(fn.slot);
        if (it != fns_.end() && it->second.done) return nm;
        for (size_t i = 0; i < stack_.size(); ++i)
            if (stack_[i] == fn.slot) {
                std::string chain;
                for (size_t k = i; k < stack_.size(); ++k) chain += "`" + find_slot(stack_[k])->name + "`, ";
                chain += "`" + fn.name + "`";
                fail(fn.loc, "`" + fn.name + "` ends up calling itself (" + chain + "), which a graphics chip cannot do");
            }
        if (fn.is_lambda || fn.is_coroutine) fail(fn.loc, "lambdas and coroutines are not available in a shader");
        stack_.push_back(fn.slot);
        const FuncDecl* saved_cur = cur_;
        const int64_t saved_cost = cost_, saved_size = size_, saved_counted = counted_;
        const Bounds saved_bounds = ret_bounds_;
        const bool saved_has_ret = ret_has_;
        counted_ = 0;
        ret_bounds_ = Bounds::any();
        ret_has_ = false;
        auto saved_uses = std::move(uses_);
        uses_.clear();
        auto saved_scopes = std::move(scopes_);
        scopes_.clear();
        cur_ = &fn;
        cost_ = 0;
        size_ = 0;
        scopes_.emplace_back();
        std::string s;
        const Type rt = fn.ret ? *fn.ret : type_void();
        if (glsl_lines()) s += "#line " + std::to_string(fn.loc.line) + "\n";
        s += gl_type(&rt, fn.loc) + " " + nm + "(";
        std::vector<std::string> ptype;
        for (const Param& p : fn.params) ptype.push_back(gl_type(p.ty.get(), p.loc));
        std::string special, types;
        const bool is_special = special_vox(fn, rt, special);   // (its text calls its parameters as the console does)
        for (size_t i = 0; i < fn.params.size(); ++i) {
            const Param& p = fn.params[i];
            if (i) s += ", ";
            s += ptype[i] + " " + (is_special ? "e_" + sanitize(p.name) : var_name(p.name));
            types += ptype[i] + ",";
            scopes_.back()[p.name] = Bounds::any();
        }
        s += ") {\n";
        if (!is_library_clear(fn)) note_name(nm, {fn_id(fn), types, true});
        if (is_special) {   // the library's walk and clear, written straight in GLSL (see special_vox)
            add_cost(12000);
            out_.uses_vox = true;
            if (fn.name == "vox_clear") s = "";   // the prelude's e_vox_clear(vec3, vec3, float) is the function
            else s += special + "}\n";
            FnState st;
            st.fn = &fn;
            st.glsl = std::move(s);
            st.cost = cost_;
            st.size = size_;
            st.counted = counted_;
            st.bounds = Bounds::any();
            st.done = true;
            fns_[fn.slot] = std::move(st);
            order_.push_back(fn.slot);
            stack_.pop_back();
            cur_ = saved_cur;
            cost_ = saved_cost;
            size_ = saved_size;
            counted_ = saved_counted;
            ret_bounds_ = saved_bounds;
            ret_has_ = saved_has_ret;
            uses_ = std::move(saved_uses);
            scopes_ = std::move(saved_scopes);
            return nm;
        }
        const bool is_root = &fn == root_;
        const bool is_filler = is_root && out_.grid_w > 0;   // a shader that fills a grid (plan 10.12): the cell in, one number out
        if (is_filler) {
            if (fn.params.size() != 2 || !fn.params[0].ty || !fn.params[1].ty || fn.params[0].ty->prim != Prim::I64 || fn.params[1].ty->prim != Prim::I64 || !fn.ret ||
                (fn.ret->prim != Prim::I64 && fn.ret->prim != Prim::F32))
                fail(fn.loc, "a shader that fills a grid takes the cell as `(x: i64, y: i64)` and returns one number, `i64` or `f32`");
        } else if (is_root) {
            if (fn.params.size() != 2 || !fn.params[0].ty || !fn.params[1].ty || fn.params[0].ty->prim != Prim::F32 ||
                fn.params[1].ty->prim != Prim::F32 || !fn.ret || fn.ret->prim != Prim::I64)
                fail(fn.loc, "a shader takes the pixel as `(x: f32, y: f32)` and returns `i64`");
        }
        s += block(fn.body, 1, is_root && !is_filler);
        if (!rt.is_void()) {
            if (!rt.struct_name.empty()) s += "  " + gl_type(&rt, fn.loc) + " e_nothing; return e_nothing;\n";
            else s += "  return " + std::string(rt.prim == Prim::F32 ? "0.0" : (rt.prim == Prim::Bool ? "false" : (is_uns(&rt) ? "0u" : "0"))) + ";\n";
        }
        s += "}\n";
        FnState st;
        st.fn = &fn;
        st.glsl = std::move(s);
        st.cost = cost_;
        st.size = size_;
        st.counted = counted_;
        st.uses = uses_;
        st.bounds = is_own_deep(fn) ? Bounds::make(0, 2147483647, 2147483647) : (ret_has_ ? ret_bounds_ : Bounds::make(0, 0, 2147483647));
        st.done = true;
        fns_[fn.slot] = std::move(st);
        order_.push_back(fn.slot);
        stack_.pop_back();
        cur_ = saved_cur;
        cost_ = saved_cost;
        size_ = saved_size;
        counted_ = saved_counted;
        ret_bounds_ = saved_bounds;
        ret_has_ = saved_has_ret;
        uses_ = std::move(saved_uses);
        scopes_ = std::move(saved_scopes);
        return nm;
    }

    // ---- switch (written as an if chain, the language's own rules: the first label that fits, `default` when none does, an empty label shares the next body) ----
    // The bodies sit in a loop of one turn, so that `break` leaves the switch as it does in the language; a `continue` there is carried out of it by a flag
    // (e_Sc<n>), and `for` loops push a marker so that a `continue` inside a loop that is inside a switch is the loop's own.
    std::vector<int> sw_stack_;   // the switches (their numbers) and loops (-1) around the statement being written, innermost last
    std::set<int> sw_cont_;       // switches that had a `continue` written inside them
    int sw_count_ = 0;
    std::string continue_stmt() {
        if (sw_stack_.empty() || sw_stack_.back() < 0) return "continue;";
        sw_cont_.insert(sw_stack_.back());
        return "{ e_Sc" + std::to_string(sw_stack_.back()) + " = true; break; }";
    }
    std::string switch_stmt(SwitchStmt& sw, int d, bool is_root) {
        const int id = sw_count_++;
        const std::string n = std::to_string(id);
        const std::string sv = "e_Sv" + n, sg = "e_Sg" + n, sc = "e_Sc" + n, sk = "e_Sk" + n;
        const bool is_bool = sw.subject->ty && sw.subject->ty->prim == Prim::Bool;
        struct Grp { std::string cond; bool dflt = false; const Block* body = nullptr; };
        std::vector<Grp> groups;
        Grp cur;
        auto add_cond = [&](const std::string& c) { cur.cond += (cur.cond.empty() ? "" : " || ") + c; };
        for (size_t i = 0; i < sw.cases.size(); ++i) {
            SwitchCase& c = sw.cases[i];
            if (c.is_default) cur.dflt = true;
            else {
                auto lit = [&](Expr* x) { return is_bool ? expr(*x) : "int(" + expr(*x) + ")"; };   // (a label of an unsigned subject is written `5u`: an int is compared with an int)
                auto one = [&](Expr* lo, Expr* hi) {
                    if (!hi) add_cond(sv + " == " + lit(lo));
                    else add_cond("(" + sv + " >= " + lit(lo) + " && " + sv + " <= " + lit(hi) + ")");
                };
                one(c.value.get(), c.value_hi.get());
                for (auto& a : c.alts) one(a.lo.get(), a.hi.get());
            }
            if (c.body.stmts.empty() && i + 1 < sw.cases.size()) continue;   // an empty label shares the next body
            cur.body = &c.body;
            groups.push_back(std::move(cur));
            cur = Grp();
        }
        int dflt = -1;
        for (size_t i = 0; i < groups.size(); ++i) if (groups[i].dflt) dflt = int(i);
        const std::string gt = is_bool ? "bool" : "int";
        const std::string subj = expr(*sw.subject);
        add_cost(kCostStep);
        std::string s = ind(d) + "{\n";
        s += ind(d + 1) + gt + " " + sv + " = " + (is_bool ? subj : "int(" + subj + ")") + ";\n";
        s += ind(d + 1) + "int " + sg + " = " + std::to_string(dflt) + ";\n";
        s += ind(d + 1) + "bool " + sc + " = false;\n";
        bool first = true;
        for (size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].cond.empty()) continue;
            s += ind(d + 1) + (first ? "" : "else ") + "if (" + groups[i].cond + ") { " + sg + " = " + std::to_string(i) + "; }\n";
            first = false;
        }
        s += ind(d + 1) + "for (int " + sk + " = 0; " + sk + " < 1; " + sk + "++) {\n";
        sw_stack_.push_back(id);
        const int64_t c0 = cost_;
        int64_t worst = 0;
        for (size_t i = 0; i < groups.size(); ++i) {
            cost_ = c0;
            s += ind(d + 2) + (i ? "else " : "") + "if (" + sg + " == " + std::to_string(i) + ") {\n";
            s += scoped_block(*groups[i].body, d + 3, is_root);
            s += ind(d + 2) + "}\n";
            worst = std::max(worst, cost_ - c0);
        }
        cost_ = c0 + worst;
        sw_stack_.pop_back();
        s += ind(d + 1) + "}\n";
        if (sw_cont_.count(id)) s += ind(d + 1) + "if (" + sc + ") " + continue_stmt() + "\n";
        return s + ind(d) + "}\n";
    }

    // ---- statements ----
    std::string ind(int n) { return std::string(size_t(n) * 2, ' '); }

    std::string block(const Block& b, int depth, bool is_root = false) {
        shaderkit::shader_stack();
        std::string s;
        for (const StmtPtr& sp : b.stmts) s += stmt(*sp, depth, is_root);
        return s;
    }
    std::string scoped_block(const Block& b, int depth, bool is_root) {
        scopes_.emplace_back();
        std::string s = block(b, depth, is_root);
        scopes_.pop_back();
        return s;
    }

    static bool leaves(const Expr* e) {
        if (!e) return false;
        if (auto* c = ast_as<const CastExpr*>(e)) return leaves(c->operand.get());   // sema wraps `-1` in a cast to the result's type
        if (auto* i = ast_as<const IntLit*>(e)) return i->v < 0;
        if (auto* u = ast_as<const UnaryExpr*>(e)) return u->op == UnaryExpr::Op::Neg && ast_as<const IntLit*>(u->operand.get());
        if (auto* t = ast_as<const TernaryExpr*>(e)) return leaves(t->then_e.get()) || leaves(t->else_e.get());
        return false;
    }

    std::string stmt(Stmt& st, int d, bool is_root) {
        shaderkit::shader_stack();
        const std::string line = glsl_lines() ? ind(d) + "#line " + std::to_string(st.loc.line) + "\n" : std::string();
        if (auto* x = ast_as<LetStmt*>(&st)) {
            const Type* t = x->ty ? x->ty.get() : (x->init ? x->init->ty : nullptr);
            if (x->ty && x->ty->is_void() && x->init) t = x->init->ty;
            const std::string gt = gl_type(t, x->loc);
            const std::string nm = var_name(x->name);
            const bool is_struct = t && !t->struct_name.empty();
            std::string init = x->init ? expr(*x->init) : (is_struct ? std::string() : (gt == "float" ? "0.0" : (gt == "bool" ? "false" : (gt == "uint" ? "0u" : "0"))));
            scopes_.back()[x->name] = x->is_const && x->init ? bounds(x->init.get()) : Bounds::any();
            add_cost(kCostStep);
            if (init.empty()) return line + ind(d) + gt + " " + nm + ";\n";
            return line + ind(d) + gt + " " + nm + " = " + init + ";\n";
        }
        if (auto* x = ast_as<ExprStmt*>(&st)) return line + ind(d) + effect(*x->expr) + ";\n";
        if (auto* x = ast_as<ReturnStmt*>(&st)) {
            if (!x->value) return line + ind(d) + "return;\n";
            const std::string value = expr(*x->value);   // (first: a helper it calls has been written then, and what it can return is known)
            const Bounds rb = bounds(x->value.get());
            ret_bounds_ = ret_has_ ? Bounds::join(ret_bounds_, rb) : rb;
            ret_has_ = true;
            if (is_root) {
                if (reads_leaves(*x->value)) out_.can_leave = true;
                else if (!rb.ok || rb.lo < 0) out_.ret_dyn = true;
            }
            add_cost(kCostStep);
            return line + ind(d) + "return " + value + ";\n";
        }
        if (auto* x = ast_as<IfStmt*>(&st)) {
            if (const int id = turn_id(*x); id >= 0) {   // the hidden turn counter of a loop with an exit: the budget falls, at 0 every loop ends
                size_ = sat_add(size_, kCostStep);
                return line + ind(d) + "if ((e_left -= @T" + std::to_string(id) + "@) < 0) { break; }\n";
            }
            std::string s = line + ind(d) + "if (" + expr(*x->cond) + ") {\n";
            add_cost(kCostStep);
            const int64_t c0 = cost_;
            s += scoped_block(x->then_b, d + 1, is_root);
            const int64_t c_then = cost_ - c0;
            cost_ = c0;
            s += ind(d) + "}";
            int64_t c_else = 0;
            if (x->has_else) {
                s += " else {\n";
                s += scoped_block(x->else_b, d + 1, is_root);
                c_else = cost_ - c0;
                s += ind(d) + "}";
            }
            cost_ = c0 + std::max(c_then, c_else);
            return s + "\n";
        }
        if (auto* x = ast_as<ForStmt*>(&st)) return line + for_stmt(*x, d, is_root);
        if (ast_as<BreakStmt*>(&st)) return line + ind(d) + "break;\n";   // (in a switch's one-turn loop it leaves the switch, as in the language)
        if (ast_as<ContinueStmt*>(&st)) return line + ind(d) + continue_stmt() + "\n";
        if (auto* x = ast_as<BlockStmt*>(&st)) return ind(d) + "{\n" + scoped_block(x->block, d + 1, is_root) + ind(d) + "}\n";
        if (ast_as<WhileStmt*>(&st) || ast_as<DoWhileStmt*>(&st))
            fail(st.loc, "a shader's loops need a fixed number of turns. Write `for (let mut i: i64 = 0; i < 64; i += 1)` and `break` when you are done");
        if (ast_as<ForEachStmt*>(&st)) fail(st.loc, "a shader's loops need a fixed number of turns: use `for (let mut i: i64 = 0; i < 8; i += 1)`");
        if (auto* x = ast_as<SwitchStmt*>(&st)) return line + switch_stmt(*x, d, is_root);
        if (ast_as<MatchStmt*>(&st))
            fail(st.loc, "`match` is not in a shader yet: use `switch` or if and else");
        if (ast_as<TryCatchStmt*>(&st) || ast_as<ThrowStmt*>(&st)) fail(st.loc, "try and throw are not available in a shader");
        if (ast_as<DeferStmt*>(&st)) fail(st.loc, "defer is not available in a shader");
        if (ast_as<DeleteStmt*>(&st)) fail(st.loc, "delete is not available in a shader");
        if (ast_as<YieldStmt*>(&st)) fail(st.loc, "yield is not available in a shader");
        if (ast_as<StaticAssertStmt*>(&st)) return "";
        fail(st.loc, "this statement is not available in a shader");
    }

    bool reads_leaves(const Expr& e) { return leaves(&e); }
    // The console's own `deep(colour, brightness, distance)` (shader_prep.cpp): a distance of 1 to 32767 above bit 16 beside a `lit` value, so never below 0;
    // told from a cart's own function of that name by its shape.
    bool is_own_deep(const FuncDecl& fn) const {
        if (fn.name != "deep" || fn.params.size() != 3 || fn.body.stmts.size() != 4) return false;
        auto* q = ast_as<const LetStmt*>(fn.body.stmts[0].get());
        auto* lim = ast_as<const ExprStmt*>(fn.body.stmts[2].get());
        auto* set = lim ? ast_as<const AssignExpr*>(lim->expr.get()) : nullptr;
        auto* low = set ? ast_as<const CallExpr*>(set->value.get()) : nullptr;
        const int64_t top = low && low->args.size() == 2 ? most(low->args[1].get()) : -1;   // the limit of the distance
        auto* ret = ast_as<const ReturnStmt*>(fn.body.stmts[3].get());
        auto* both = ret ? ast_as<const BinExpr*>(ret->value.get()) : nullptr;
        return q && q->name == "q" && top >= 0 && top <= 32766 && both && both->op == BinExpr::Op::Or;
    }

    // The largest value of an expression that cannot be below 0 (rounded up), or -1 when it may be. Known are: a literal, a small unsigned type, a
    // comparison, the words with a fixed range (`lit`, `pget`, `dither`, `fract`, the noises), `min`, `max` and `clamp` where they keep it above, `floor`
    // and the like, a choice, a sum or product (as long as it stays inside the chip's 32 bits: past them it turns negative there), `&`, a quotient,
    // remainder or shift right, a `let` (not `mut`) of such a value and a helper that returns nothing else. Anything else (a parameter, a global, a
    // subtraction, a variable that changes) may be negative, and a returned negative number leaves the pixel on the chip: the processor then keeps the
    // picture under the call, and the chip draws the call in more than one pass. So a value that cannot be negative should be known here.
    Bounds ret_bounds_ = Bounds::any();   // of the function being written: the combined range of its returns so far
    bool ret_has_ = false;
    int64_t most(const Expr* e) const {
        const Bounds b = bounds(e);
        return b.ok && b.lo >= 0 ? b.hi : -1;
    }
    Bounds bounds(const Expr* e) const {
        if (!e) return Bounds::any();
        Bounds b = bounds_of(*e);
        const Type* ty = e->ty;
        if (auto* c = ast_as<const CastExpr*>(e)) if (c->to) ty = c->to.get();
        if (ty && !ty->is_slice && ty->array_len == 0 && ty->struct_name.empty()) switch (ty->prim) {   // what the type itself can hold
            case Prim::Bool: return Bounds::make(0, 1, 2147483647);
            case Prim::U8: return (!b.ok || b.lo < 0) ? Bounds::make(0, 255, 2147483647) : Bounds::make(b.lo, std::min<int64_t>(b.hi, 255), 2147483647);
            case Prim::U16: return (!b.ok || b.lo < 0) ? Bounds::make(0, 65535, 2147483647) : Bounds::make(b.lo, std::min<int64_t>(b.hi, 65535), 2147483647);
            case Prim::I8: return (!b.ok || b.lo < -128 || b.hi > 127) ? Bounds::any() : b;
            case Prim::I16: return (!b.ok || b.lo < -32768 || b.hi > 32767) ? Bounds::any() : b;
            default: break;
        }
        return b;
    }
    static double plain_number(const Expr* e) {   // a number as it is written, also behind `as f32`; else 0
        if (auto* c = ast_as<const CastExpr*>(e)) { const double v = plain_number(c->operand.get()); return c->to && c->to->is_float() ? v : std::floor(v); }
        if (auto* i = ast_as<const IntLit*>(e)) return double(i->v);
        if (auto* f = ast_as<const FloatLit*>(e)) return f->v;
        return 0.0;
    }
    Bounds bounds_of(const Expr& x) const {
        constexpr int64_t kTop = 2147483647, kTopFloat = 2000000000;   // a float near the top may be rounded past it
        const Expr* e = &x;
        const bool fl = e->ty && e->ty->is_float();
        const int64_t top = fl ? kTopFloat : kTop;
        if (auto* c = ast_as<const CastExpr*>(e)) return bounds(c->operand.get());
        if (auto* u = ast_as<const UnaryExpr*>(e)) {
            if (u->op == UnaryExpr::Op::Neg) {
                const Bounds o = bounds(u->operand.get());
                return o.ok ? Bounds::make(-o.hi, -o.lo, top) : Bounds::any();
            }
            return Bounds::any();
        }
        if (auto* i = ast_as<const IntLit*>(e)) return Bounds::make(i->v, i->v, kTop);
        if (auto* f = ast_as<const FloatLit*>(e)) {
            if (!std::isfinite(f->v) || f->v < -double(kTopFloat) || f->v > double(kTopFloat)) return Bounds::any();
            return Bounds::make(int64_t(std::floor(f->v)), int64_t(std::ceil(f->v)), kTopFloat);
        }
        if (ast_as<const BoolLit*>(e)) return Bounds::make(0, 1, kTop);
        if (auto* id = ast_as<const Ident*>(e)) {
            for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
                if (auto f = it->find(id->name); f != it->end()) return f->second;
            return Bounds::any();
        }
        if (auto* t = ast_as<const TernaryExpr*>(e))
            return Bounds::join(bounds(t->then_e.get()), bounds(t->else_e.get()));
        if (auto* c = ast_as<const CallExpr*>(e)) {
            const std::string& bn = c->native_binding_name.empty() ? c->name : c->native_binding_name;
            auto arg = [&](size_t i) { return i < c->args.size() ? bounds(c->args[i].get()) : Bounds::any(); };
            if (bn == "__lit") return Bounds::make(0, (101 << 8) | 15, kTop);
            if ((bn == "__zdiv" || bn == "__zmod") && c->args.size() == 2) {   // `/` and `%` as the processor's version is told to guard them: the same range as the operators
                const Bounds l = arg(0), r = arg(1);
                if (!l.ok || !r.ok || l.lo < 0 || r.lo < 0) return Bounds::any();
                if (bn == "__zmod") return Bounds::make(0, l.hi, top);
                const double q = plain_number(c->args[1].get());
                if (q >= 1.0) return Bounds::make(0, int64_t(std::ceil(double(l.hi) / q)), top);
                return Bounds::make(0, l.hi, top);
            }
            if (bn == "__spget") return Bounds::make(0, 15, kTop);
            if (bn == "__dither" || bn == "__fract" || bn == "__noise2" || bn == "__noise3") return Bounds::make(0, 1, kTopFloat);
            if (bn == "__sin" || bn == "__cos" || bn == "sin" || bn == "cos") return Bounds::make(-1, 1, kTopFloat);
            if (bn == "floor" || bn == "ceil" || bn == "round" || bn == "__sat") return arg(0);   // (rounded already; __sat is `as i64` of an f32)
            if (bn == "__min" || bn == "min_i64" || bn == "min_f32") {
                const Bounds a = arg(0), b = arg(1);
                return (a.ok && b.ok) ? Bounds::make(std::min(a.lo, b.lo), std::min(a.hi, b.hi), top) : Bounds::any();
            }
            if (bn == "__max" || bn == "max_i64" || bn == "max_f32") {
                const Bounds a = arg(0), b = arg(1);
                if (a.ok && b.ok) return Bounds::make(std::max(a.lo, b.lo), std::max(a.hi, b.hi), top);
                if (a.ok && a.lo >= 0) return Bounds::make(a.lo, top, top);
                if (b.ok && b.lo >= 0) return Bounds::make(b.lo, top, top);
                return Bounds::any();
            }
            if (bn == "__clamp" || bn == "clamp_i64" || bn == "clamp_f32") {
                const Bounds v = arg(0), lo = arg(1), hi = arg(2);
                if (c->args.size() == 3 && v.ok) {
                    auto* fl_lo = ast_as<const FloatLit*>(c->args[1].get());
                    auto* fl_hi = ast_as<const FloatLit*>(c->args[2].get());
                    // shader_prep wraps float->int casts in clamp(x, -2147483648.0, 2147483520.0); when v fits strictly inside, preserve v's bounds.
                    if (fl_lo && fl_hi && fl_lo->v <= double(v.lo) && fl_hi->v >= double(v.hi)) return v;
                }
                if (lo.ok && hi.ok && lo.lo <= hi.hi) {
                    int64_t l = lo.lo, h = hi.hi;
                    if (v.ok) { l = std::max(l, std::min(v.lo, hi.hi)); h = std::min(h, std::max(v.hi, lo.lo)); }
                    return Bounds::make(l, h, top);
                }
                return Bounds::any();
            }
            if (c->is_native) return Bounds::any();
            const auto h = fns_.find(c->script_slot);   // a helper of the cart: written before the call is asked about
            return c->script_slot >= 0 && h != fns_.end() && h->second.done ? h->second.bounds : Bounds::any();
        }
        if (auto* b = ast_as<const BinExpr*>(e)) {
            using O = BinExpr::Op;
            switch (b->op) {
                case O::Eq: case O::Neq: case O::Lt: case O::Le: case O::Gt: case O::Ge: case O::LAnd: case O::LOr: return Bounds::make(0, 1, kTop);
                default: break;
            }
            const Bounds l = bounds(b->lhs.get()), r = bounds(b->rhs.get());
            switch (b->op) {
                case O::Add: return (l.ok && r.ok) ? Bounds::make(l.lo + r.lo, l.hi + r.hi, top) : Bounds::any();
                case O::Sub: return (l.ok && r.ok) ? Bounds::make(l.lo - r.hi, l.hi - r.lo, top) : Bounds::any();
                case O::Mul: {
                    if (!l.ok || !r.ok) return Bounds::any();
                    const int64_t p0 = l.lo * r.lo, p1 = l.lo * r.hi, p2 = l.hi * r.lo, p3 = l.hi * r.hi;
                    return Bounds::make(std::min({p0, p1, p2, p3}), std::max({p0, p1, p2, p3}), top);
                }
                case O::And:
                    if (l.ok && l.lo >= 0 && r.ok && r.lo >= 0) return Bounds::make(0, std::min(l.hi, r.hi), top);
                    if (l.ok && l.lo >= 0) return Bounds::make(0, l.hi, top);
                    if (r.ok && r.lo >= 0) return Bounds::make(0, r.hi, top);
                    return Bounds::any();
                case O::Div: {
                    if (!l.ok || !r.ok || l.lo < 0 || r.lo < 0) return Bounds::any();
                    const double q = plain_number(b->rhs.get());
                    if (q >= 1.0) return Bounds::make(0, int64_t(std::ceil(double(l.hi) / q)), top);
                    return fl ? Bounds::any() : Bounds::make(0, l.hi, top);   // (a fraction below 1 makes a float larger)
                }
                case O::Mod: return (l.ok && r.ok && l.lo >= 0 && r.lo >= 0) ? Bounds::make(0, l.hi, top) : Bounds::any();
                case O::Shr: return (!fl && l.ok && l.lo >= 0 && r.ok && r.lo >= 0) ? Bounds::make(0, l.hi, top) : Bounds::any();
                default: return Bounds::any();
            }
        }
        return Bounds::any();
    }

    // `if (__turn(k) != 0) { break; }`: the first statement of a loop body in a cart prepared with the turn counter; k, or -1
    int turn_id(const IfStmt& x) const {
        auto* be = ast_as<const BinExpr*>(x.cond.get());
        auto* ce = be ? ast_as<const CallExpr*>(be->lhs.get()) : nullptr;
        if (!ce || ce->name != "__turn" || ce->args.size() != 1) return -1;
        const Expr* a = ce->args[0].get();
        while (auto* c = ast_as<const CastExpr*>(a)) a = c->operand.get();
        auto* il = ast_as<const IntLit*>(a);
        return il && il->v >= 0 && il->v < out_.turn_count ? int(il->v) : -1;   // (only the pre-pass's own: the number sizes a table)
    }

    // `for (let mut i: i64 = A; i < B; i += C)` with constants.
    std::string for_stmt(ForStmt& f, int d, bool is_root) {
        const Loc l = f.loc;
        auto cint = [&](const Expr* e, int64_t* v) -> bool {
            if (!e) return false;
            if (auto* i = ast_as<const IntLit*>(e)) { *v = i->v; return true; }
            if (auto* u = ast_as<const UnaryExpr*>(e))
                if (u->op == UnaryExpr::Op::Neg)
                    if (auto* i = ast_as<const IntLit*>(u->operand.get())) { *v = -i->v; return true; }
            return false;
        };
        auto not_fixed = [&](const Expr* e) {
            if (auto* id = ast_as<const Ident*>(e)) {
                if (is_local(id->name) || find_global(id->name))
                    fail(l, "`" + id->name + "` can change, so the loop has no fixed limit. Use a number or a `const`");
            }
            fail(l, "a shader's loops need a fixed number of turns. Write `for (let mut i: i64 = 0; i < 64; i += 1)`");
        };
        if (!f.init || !f.init->init || !f.cond || !f.step) fail(l, "a shader's loops need a fixed number of turns. Write `for (let mut i: i64 = 0; i < 64; i += 1)`");
        int64_t a = 0, b = 0, c = 0;
        if (!cint(f.init->init.get(), &a)) not_fixed(f.init->init.get());
        auto* cb = ast_as<BinExpr*>(f.cond.get());
        auto* lhs = cb ? ast_as<Ident*>(cb->lhs.get()) : nullptr;
        if (!cb || !lhs || lhs->name != f.init->name) fail(l, "a shader's loop must test its own counter against a number: `i < 64`");
        if (!cint(cb->rhs.get(), &b)) not_fixed(cb->rhs.get());
        auto* as = ast_as<AssignExpr*>(f.step.get());
        auto* tgt = as ? ast_as<Ident*>(as->target.get()) : nullptr;
        if (!as || !tgt || tgt->name != f.init->name || !as->compound || !cint(as->value.get(), &c) ||
            (*as->compound != BinExpr::Op::Add && *as->compound != BinExpr::Op::Sub))
            fail(l, "a shader's loop must step its counter by a number: `i += 1`");
        if (*as->compound == BinExpr::Op::Sub) c = -c;
        if (c == 0) fail(l, "a shader's loop step cannot be 0");
        int64_t trips = 0;
        const auto op = cb->op;
        if (c > 0 && (op == BinExpr::Op::Lt || op == BinExpr::Op::Le)) {
            const int64_t hi = op == BinExpr::Op::Lt ? b : b + 1;
            trips = hi > a ? (hi - a + c - 1) / c : 0;
        } else if (c < 0 && (op == BinExpr::Op::Gt || op == BinExpr::Op::Ge)) {
            const int64_t lo = op == BinExpr::Op::Gt ? b : b - 1;
            trips = a > lo ? (a - lo + (-c) - 1) / (-c) : 0;
        } else {
            fail(l, "a shader's loop must count towards its limit: `i < 64` with `i += 1`");
        }
        if (a < INT32_MIN || a > INT32_MAX || b < INT32_MIN || b > INT32_MAX)
            fail(l, "a number beyond 32 bits cannot be used in a shader");
        // the counter may not be changed in the body
        bool changed = false;
        shaderkit::visit_block(f.body, [&](Expr& e) {
            if (auto* ae = ast_as<AssignExpr*>(&e))
                if (auto* id = ast_as<Ident*>(ae->target.get()))
                    if (id->name == f.init->name) changed = true;
        });
        if (changed) fail(l, "`" + f.init->name + "` is the loop's counter and may not be changed in the body");
        const std::string gt = gl_type(f.init->ty ? f.init->ty.get() : cb->lhs->ty, l);
        scopes_.emplace_back();
        scopes_.back()[f.init->name] = Bounds::any();
        const std::string v = var_name(f.init->name);
        const char* ops = op == BinExpr::Op::Lt ? "<" : (op == BinExpr::Op::Le ? "<=" : (op == BinExpr::Op::Gt ? ">" : ">="));
        std::string s = ind(d) + "for (" + gt + " " + v + " = " + std::to_string(a) + (gt == "uint" ? "u" : "") + "; " + v + " " + ops + " " +
                        std::to_string(b) + (gt == "uint" ? "u" : "") + "; " + v + " += " + std::to_string(c) + (gt == "uint" ? "u" : "") + ") {\n";
        const bool exit_loop = shaderkit::loop_has_exit(f);
        int tid = -1;   // the loop counts its turns against the pixel's budget (plan 10.1)
        if (!f.body.stmts.empty())
            if (auto* first = ast_as<IfStmt*>(f.body.stmts[0].get())) tid = turn_id(*first);
        if (exit_loop && tid < 0 && !out_.turns_pass) saw_exit_loop_ = true;
        if (trips > 1 && tid < 0) loop_lines_.push_back(l.line);
        const int64_t c0 = cost_;
        sw_stack_.push_back(-1);
        s += block(f.body, d + 1, is_root);
        sw_stack_.pop_back();
        const int64_t body = cost_ - c0 + kCostStep;
        if (tid >= 0) {
            const int64_t per_turn = std::max<int64_t>(1, (body + 9) / 10);   // steps
            const std::string token = "@T" + std::to_string(tid) + "@";
            for (size_t at; (at = s.find(token)) != std::string::npos;) s.replace(at, token.size(), std::to_string(per_turn));
            out_.turn_cost[tid] = int(per_turn);
            const int64_t worst = sat_mul(per_turn, trips);
            if (worst > kShaderTurnBudget)
                out_.warns.push_back({l.line, l.col, "the loop in line " + std::to_string(l.line) + " may need " + commas(worst) + " steps; it ends after " + commas(kShaderTurnBudget)});
            counted_ = sat_add(counted_, worst);
            cost_ = c0;   // the loop pays out of the budget, not out of the pixel's own steps
        } else {
            cost_ = sat_add(c0, sat_mul(body, trips));
            check_cost();
        }
        s += ind(d) + "}\n";
        scopes_.pop_back();
        return s;
    }

    // ---- expressions used as statements ----
    std::string effect(Expr& e) {
        shaderkit::shader_stack();
        if (auto* a = ast_as<AssignExpr*>(&e)) return assign(*a);
        if (auto* c = ast_as<CallExpr*>(&e)) return call(*c);
        fail(e.loc, "this statement does nothing in a shader");
    }

    std::string assign(AssignExpr& a) {
        auto* id = ast_as<Ident*>(a.target.get());
        if (!id) {
            if (auto* fe = ast_as<FieldExpr*>(a.target.get())) {   // h.x = ..., p.pos.y += ... on a local struct
                const Expr* root = fe;
                while (auto* f2 = ast_as<const FieldExpr*>(root)) root = f2->base.get();
                auto* rid = ast_as<const Ident*>(root);
                if (!rid || !is_local(rid->name)) fail(a.loc, "a shader can only change its own variables, not a global: change it in tick, before `shade`");
                const std::string lhs = expr(*a.target);
                add_cost(kCostStep);
                const std::string rhs = expr(*a.value);
                if (!a.compound) return lhs + " = " + rhs;
                switch (*a.compound) {
                case BinExpr::Op::Add: return lhs + " += " + rhs;
                case BinExpr::Op::Sub: return lhs + " -= " + rhs;
                case BinExpr::Op::Mul: return lhs + " *= " + rhs;
                case BinExpr::Op::Div: return lhs + " /= " + rhs;
                default: fail(a.loc, "this assignment is not available in a shader");
                }
            }
            if (ast_as<IndexExpr*>(a.target.get()))
                fail(a.loc, "a shader cannot write to an array or grid; it only reads them");
            fail(a.loc, "this cannot be assigned in a shader");
        }
        if (!is_local(id->name)) {
            if (find_global(id->name))
                fail(a.loc, "a shader can only work out a colour, it cannot change `" + id->name + "`. Change it in tick, before `shade`");
            fail(a.loc, "unknown name `" + id->name + "`");
        }
        const std::string nm = var_name(id->name);
        add_cost(kCostStep);
        const std::string rhs = expr(*a.value);
        if (!a.compound) return nm + " = " + rhs;
        const Type* t = a.target->ty;
        const bool fl = is_flt(t);
        switch (*a.compound) {
        case BinExpr::Op::Add: return nm + " += " + rhs;
        case BinExpr::Op::Sub: return nm + " -= " + rhs;
        case BinExpr::Op::Mul: return nm + " *= " + rhs;
        case BinExpr::Op::Div:
            if (fl) return nm + " /= " + rhs;
            if (is_uns(t)) { uses_udiv_ = true; return nm + " = e_udiv(" + nm + ", " + rhs + ")"; }
            return nm + " = e_idiv(" + nm + ", " + rhs + ")";
        case BinExpr::Op::Mod:
            if (fl) fail(a.loc, "% is for whole numbers in a shader");
            if (is_uns(t)) { uses_umod_ = true; return nm + " = e_umod(" + nm + ", " + rhs + ")"; }
            return nm + " = e_imod(" + nm + ", " + rhs + ")";
        case BinExpr::Op::And: return nm + " &= " + rhs;
        case BinExpr::Op::Or: return nm + " |= " + rhs;
        case BinExpr::Op::Xor: return nm + " ^= " + rhs;
        case BinExpr::Op::Shl: return nm + " = " + nm + " << (" + rhs + " & 31)";
        case BinExpr::Op::Shr: return nm + " = " + nm + " >> (" + rhs + " & 31)";
        default: break;
        }
        fail(a.loc, "this assignment is not available in a shader");
    }

    // ---- expressions ----
    std::string expr(Expr& e) {
        shaderkit::shader_stack();
        if (auto* x = ast_as<IntLit*>(&e)) {
            if (x->v > INT32_MAX || x->v < INT32_MIN) {
                if (!(x->ty && is_uns(x->ty) && x->v >= 0 && x->v <= int64_t(UINT32_MAX)))
                    fail(e.loc, "the number " + std::to_string(x->v) + " does not fit in 32 bits, which is all a shader has");
            }
            if (x->ty && is_flt(x->ty)) return fmt_float(double(x->v));
            if (x->ty && is_uns(x->ty)) return std::to_string(x->v) + "u";
            return x->v < 0 ? "(" + std::to_string(x->v) + ")" : std::to_string(x->v);
        }
        if (auto* x = ast_as<FloatLit*>(&e)) {
            if (x->ty && x->ty->prim == Prim::F64) fail(e.loc, "a shader works in f32: this number is an f64. Write it like -1.0f");
            const std::string s = fmt_float(x->v);
            return x->v < 0 ? "(" + s + ")" : s;
        }
        if (auto* x = ast_as<BoolLit*>(&e)) return x->v ? "true" : "false";
        if (auto* x = ast_as<Ident*>(&e)) return ident(*x);
        if (auto* x = ast_as<UnaryExpr*>(&e)) {
            add_cost(kCostStep);
            const std::string o = expr(*x->operand);
            switch (x->op) {
            case UnaryExpr::Op::Neg: return "(-" + o + ")";
            case UnaryExpr::Op::Not: return "(!" + o + ")";
            case UnaryExpr::Op::BitNot: return "(~" + o + ")";
            }
        }
        if (auto* x = ast_as<BinExpr*>(&e)) return binary(*x);
        if (auto* x = ast_as<CastExpr*>(&e)) return cast(*x);
        if (auto* x = ast_as<CallExpr*>(&e)) return call(*x);
        if (auto* x = ast_as<TernaryExpr*>(&e)) {
            add_cost(kCostStep);
            const std::string c = expr(*x->cond);
            const int64_t c0 = cost_;
            const std::string a = expr(*x->then_e);
            const int64_t ca = cost_ - c0;
            cost_ = c0;
            const std::string b = expr(*x->else_e);
            const int64_t cb = cost_ - c0;
            cost_ = c0 + std::max(ca, cb);
            return "(" + c + " ? " + a + " : " + b + ")";
        }
        if (ast_as<AssignExpr*>(&e)) fail(e.loc, "an assignment is a statement in a shader, not a value");
        if (auto* x = ast_as<IndexExpr*>(&e)) return array_read(*x);
        if (auto* x = ast_as<StructLit*>(&e)) return struct_lit(*x);
        if (auto* x = ast_as<FieldExpr*>(&e)) {
            if (x->is_len) fail(e.loc, "`.len` is not available in a shader");
            const Type* bt = x->base->ty;
            if (!bt || bt->struct_name.empty()) fail(e.loc, "only the fields of a struct are available in a shader");
            return expr(*x->base) + "." + sfield(bt->struct_name, x->field);
        }
        if (ast_as<FieldExpr*>(&e) || ast_as<StructLit*>(&e) || ast_as<ArrayLit*>(&e))
            fail(e.loc, "structs and arrays are not in a shader yet");
        if (ast_as<StringLit*>(&e)) fail(e.loc, "strings are not available in a shader");
        fail(e.loc, "this expression is not available in a shader");
    }

    std::string struct_lit(StructLit& x) {
        const std::string name = x.type_name;
        const StructDecl* sd = nullptr;
        for (const StructDecl& d : prog_.structs) if (d.name == name) sd = &d;
        if (!sd) fail(x.loc, "unknown struct `" + name + "`");
        const Type* st = x.ty;
        std::string gt = name == "vec2" || name == "vec3" ? name : glsl_struct(name, x.loc);
        (void)st;
        std::string s = gt + "(";
        for (size_t i = 0; i < sd->fields.size(); ++i) {
            const ExprPtr* fe = nullptr;
            for (auto& p : x.fields) if (p.first == sd->fields[i].name) fe = &p.second;
            if (!fe) fail(x.loc, "`" + name + "` needs a value for every field: `" + sd->fields[i].name + "` is missing");
            if (i) s += ", ";
            s += expr(**fe);
        }
        add_cost(kCostStep);
        return s + ")";
    }

    // `world[i]` on a global `u8[N]`: a texture read. Outside the array it reads 0.
    std::string array_read(IndexExpr& x) {
        auto* id = ast_as<Ident*>(x.base.get());
        return array_read_of(id ? id->name : std::string(), *x.index, x.loc, id != nullptr);
    }
    // the same for `ember_arr_get_NAME(i)`, the console's helper that the processor's version reads with (0 outside the array, as the chip does; plan 10.13): this text is today's
    std::string array_read_of(const std::string& aname, Expr& index, const Loc& loc, bool named) {
        struct Id { std::string name; } idv{aname};
        Id* id = named ? &idv : nullptr;
        struct X { Loc loc; Expr* index_; } xv{loc, &index};
        X* xp = &xv;
        const GlobalDecl* g = (id && !is_local(id->name)) ? find_global(id->name) : nullptr;
        if (!g || !g->ty || g->ty->array_len == 0 || !g->ty->struct_name.empty() || g->ty->is_slice)
            fail(xp->loc, "a shader can read a global array (`global cells: u8[1000];`) with `cells[i]`; other indexing is not available");
        if (!g->ty->elem || g->ty->elem->prim != Prim::U8 || !g->ty->elem->struct_name.empty() || g->ty->elem->array_len || g->ty->elem->is_slice) fail(xp->loc, "`" + id->name + "` is not a `u8` array: a shader reads arrays of `u8` only for now");
        const std::string key = g->key();
        auto oi = gb_.offsets.find(key);
        if (oi == gb_.offsets.end()) fail(xp->loc, "`" + id->name + "` has no place in the globals");
        bool seen = false;
        for (const ShaderArray& a : out_.arrays) seen = seen || a.key == key;
        if (!seen) {
            if (int(out_.arrays.size()) >= kMaxShaderArrays)
                fail(xp->loc, "a shader can read " + std::to_string(kMaxShaderArrays) + " arrays; `" + id->name + "` is one more");
            if (g->ty->array_len > uint32_t(kArrayRow) * 4096u) fail(xp->loc, "`" + id->name + "` is too long for a shader (8,388,608 cells at most)");
            ShaderArray a;
            a.key = key;
            a.glsl_name = "u" + cells_name(key).substr(1);   // (the sampler is told apart as the function is)
            a.off = oi->second;
            a.len = g->ty->array_len;
            out_.arrays.push_back(a);
        }
        add_cost(kCostArray);
        return cells_name(key) + "(" + expr(*xp->index_) + ")";
    }

    // a global struct, sent as one uniform for each number in it, built back into the struct where it is read
    std::string leaf_uniform(const Type* t, const std::string& key, uint32_t off, const Loc& l) {
        ShaderUniform u;
        u.key = key;
        u.glsl_name = var_name(key, true);
        if (t->prim == Prim::F32) u.kind = 0;
        else if (t->prim == Prim::Bool) u.kind = 2;
        else if (t->is_int()) u.kind = 1;
        else if (t->prim == Prim::F64) fail(l, "`" + key + "` is an f64; a shader works in f32");
        else fail(l, "`" + key + "` cannot be used in a shader");
        u.is_signed = !t->is_uint();
        u.off = off;
        u.size = uint32_t(t->prim == Prim::Bool ? 1 : t->byte_size());
        if (!uniform_seen_.count(key)) { uniform_seen_.insert(key); out_.uniforms.push_back(u); }
        const std::string nm = u.glsl_name;
        if (u.kind == 2) return "(" + nm + " != 0)";
        if (u.kind == 1 && is_uns(t)) return "uint(" + nm + ")";
        return nm;
    }
    std::string struct_uniform(const Type* t, const std::string& key, uint32_t off, const Loc& l) {
        if (t->struct_name.empty()) return leaf_uniform(t, key, off, l);
        if (t->is_slice || t->array_len > 0) fail(l, "`" + key + "` is an array inside a struct: a shader cannot read that yet");
        auto it = lay_.find(t->struct_name);
        if (it == lay_.end()) fail(l, "unknown struct `" + t->struct_name + "`");
        const std::string gt = glsl_struct(t->struct_name, l);
        std::string s = gt + "(";
        bool first = true;
        for (const std::string& fn : it->second.field_names) {
            const auto& fl = it->second.fields.at(fn);
            if (!first) s += ", ";
            first = false;
            s += struct_uniform(fl.ty, key + "." + fn, off + uint32_t(fl.offset), l);
        }
        return s + ")";
    }

    std::string ident(Ident& x) {
        if (is_local(x.name)) return var_name(x.name);
        const GlobalDecl* g = find_global(x.name);
        if (!g) fail(x.loc, "unknown name `" + x.name + "`");
        const std::string key = g->key();
        if (g->ty && !g->ty->struct_name.empty() && !g->ty->is_slice && g->ty->array_len == 0) {
            auto oi0 = gb_.offsets.find(key);
            if (oi0 == gb_.offsets.end()) fail(x.loc, "`" + x.name + "` has no place in the globals");
            add_cost(kCostRead);
            return struct_uniform(g->ty.get(), key, oi0->second, x.loc);
        }
        if (!g->ty || g->ty->is_slice || g->ty->array_len > 0)
            fail(x.loc, "`" + x.name + "` is an array: read it with `" + x.name + "[i]` (an array of `u8`) or mark it @grid and read `" + x.name + "[x, y]`");
        // a `const` with a number for its value is that number in the text, not a uniform: the compiler of the GPU folds it, and a cart's tuning values
        // cost nothing to read (the chip's registers were what the uniforms cost)
        if (g->is_const && g->init) {
            const Expr* e = g->init.get();
            bool neg = false;
            if (auto* u = ast_as<const UnaryExpr*>(e)) if (u->op == UnaryExpr::Op::Neg) { neg = true; e = u->operand.get(); }
            if (g->ty->prim == Prim::F32) {
                double v;
                bool have_v = false;
                if (auto* f = ast_as<const FloatLit*>(e)) { v = f->v; have_v = true; }
                else if (auto* i = ast_as<const IntLit*>(e)) { v = double(i->v); have_v = true; }
                if (have_v) { v = neg ? -v : v; const std::string t = fmt_float(v); return neg || v < 0 ? "(" + t + ")" : t; }
            } else if (g->ty->is_int() && !g->ty->is_uint()) {
                if (auto* i = ast_as<const IntLit*>(e)) {
                    const int64_t v = neg ? -i->v : i->v;
                    if (v >= INT32_MIN && v <= INT32_MAX) return v < 0 ? "(" + std::to_string(v) + ")" : std::to_string(v);
                }
            }
        }
        ShaderUniform u;
        u.key = key;
        u.glsl_name = var_name(key, true);
        if (g->ty->prim == Prim::F32) u.kind = 0;
        else if (g->ty->prim == Prim::Bool) u.kind = 2;
        else if (g->ty->is_int()) u.kind = 1;
        else if (g->ty->prim == Prim::F64) fail(x.loc, "`" + x.name + "` is an f64; a shader works in f32");
        else fail(x.loc, "`" + x.name + "` cannot be used in a shader");
        u.is_signed = !g->ty->is_uint();
        auto oi = gb_.offsets.find(key);
        auto si = gb_.sizes.find(key);
        if (oi == gb_.offsets.end() || si == gb_.sizes.end()) fail(x.loc, "`" + x.name + "` has no place in the globals");
        u.off = oi->second;
        u.size = si->second;
        if (!uniform_seen_.count(key)) {
            uniform_seen_.insert(key);
            out_.uniforms.push_back(u);
        }
        add_cost(kCostRead);
        const std::string nm = u.glsl_name;
        if (u.kind == 2) return "(" + nm + " != 0)";
        return nm;
    }

    std::string binary(BinExpr& b) {
        add_cost(kCostStep);
        if (b.is_overload) fail(b.loc, "this operator is not available in a shader");
        const std::string l = expr(*b.lhs), r = expr(*b.rhs);
        const Type* t = b.lhs->ty;
        const bool fl = is_flt(t);
        auto op = [&](const char* o) { return "(" + l + " " + o + " " + r + ")"; };
        switch (b.op) {
        case BinExpr::Op::Add: return op("+");
        case BinExpr::Op::Sub: return op("-");
        case BinExpr::Op::Mul: return op("*");
        case BinExpr::Op::Div:
            if (fl) return op("/");
            if (is_uns(t)) return "(" + r + " == 0u ? 0u : " + l + " / " + r + ")";
            return "e_idiv(" + l + ", " + r + ")";
        case BinExpr::Op::Mod:
            if (fl) fail(b.loc, "% is for whole numbers in a shader");
            if (is_uns(t)) return "(" + r + " == 0u ? 0u : " + l + " % " + r + ")";
            return "e_imod(" + l + ", " + r + ")";
        case BinExpr::Op::And: return op("&");
        case BinExpr::Op::Or: return op("|");
        case BinExpr::Op::Xor: return op("^");
        case BinExpr::Op::Shl:
        case BinExpr::Op::Shr: {
            if (auto* i = ast_as<IntLit*>(b.rhs.get()))
                if (i->v < 0 || i->v >= 32) fail(b.loc, "a shift of " + std::to_string(i->v) + " is more than a shader's 32 bits");
            const char* o = b.op == BinExpr::Op::Shl ? "<<" : ">>";
            return "(" + l + " " + o + " (" + r + " & " + (is_uns(b.rhs->ty) ? "31u" : "31") + "))";
        }
        case BinExpr::Op::Eq: return op("==");
        case BinExpr::Op::Neq: return op("!=");
        case BinExpr::Op::Lt: return op("<");
        case BinExpr::Op::Le: return op("<=");
        case BinExpr::Op::Gt: return op(">");
        case BinExpr::Op::Ge: return op(">=");
        case BinExpr::Op::LAnd: return op("&&");
        case BinExpr::Op::LOr: return op("||");
        }
        fail(b.loc, "this operator is not available in a shader");
    }

    std::string cast(CastExpr& c) {
        // `(e as i32) as i64` and `(e as u32) as u64` are how the CPU path is told to wrap to 32 bits (shader_prep.cpp): no-ops here, and free
        const bool wide = c.to && c.operand->ty &&
                          (((c.to->prim == Prim::I32 || c.to->prim == Prim::I64) &&
                            (c.operand->ty->prim == Prim::I32 || c.operand->ty->prim == Prim::I64)) ||
                           ((c.to->prim == Prim::U32 || c.to->prim == Prim::U64) &&
                            (c.operand->ty->prim == Prim::U32 || c.operand->ty->prim == Prim::U64)));
        if (!wide) add_cost(kCostStep);
        const std::string o = expr(*c.operand);
        const Type* from = c.operand->ty;
        const Type* to = c.to.get();
        if (!to) fail(c.loc, "this cast is not available in a shader");
        const std::string gt = gl_type(to, c.loc);
        gl_type(from, c.loc);
        const bool ff = is_flt(from), tf = is_flt(to);
        if (ff && tf) return o;
        if (ff) {
            if (to->prim == Prim::Bool) fail(c.loc, "a float cannot be cast to a bool");
            const std::string i = "e_f2i(" + o + ")";
            return mask_to(to, gt == "uint" ? "uint(" + i + ")" : i);
        }
        if (tf) return "float(" + o + ")";
        if (is_bl(to)) return "(" + o + " != 0)";
        if (is_bl(from)) return gt == "uint" ? "(" + o + " ? 1u : 0u)" : "(" + o + " ? 1 : 0)";
        std::string v = o;
        if (gt == "uint" && !is_uns(from)) v = "uint(" + o + ")";
        else if (gt == "int" && is_uns(from)) v = "int(" + o + ")";
        return mask_to(to, v);
    }
    std::string mask_to(const Type* to, const std::string& v) {
        switch (to->prim) {
        case Prim::U8: return "(" + v + " & 255u)";
        case Prim::U16: return "(" + v + " & 65535u)";
        case Prim::I8: return "((" + v + " << 24) >> 24)";
        case Prim::I16: return "((" + v + " << 16) >> 16)";
        default: return v;
        }
    }

    // the calls the pre-pass made from vec2 and vec3 (shader_prep.cpp) go back to GLSL's own operators and functions
    bool vec_call(CallExpr& c, std::string& out) {
        const std::string& n = c.name;
        auto arg = [&](size_t i) { return expr(*c.args[i]); };
        const int dm = n.size() > 7 ? n[7] - '0' : 0;
        if ((n == "ember_vec2" && c.args.size() == 2) || (n == "ember_vec3" && c.args.size() == 3)) {
            out = n.substr(6) + "(";
            for (size_t i = 0; i < c.args.size(); ++i) out += (i ? ", " : "") + arg(i);
            out += ")";
            add_cost(kCostStep);
            return true;
        }
        if (n.compare(0, 7, "ember_v") == 0 && (dm == 2 || dm == 3)) {
            const std::string op = n.substr(8);
            const char* sym = op == "add" ? "+" : op == "sub" ? "-" : (op == "mul" || op == "muls" || op == "smul") ? "*" : (op == "div" || op == "divs") ? "/" : nullptr;
            if (op == "neg" && c.args.size() == 1) { out = "(-" + arg(0) + ")"; add_cost(kCostStep * dm); return true; }
            if (sym && c.args.size() == 2) { const std::string a = arg(0), b = arg(1); out = "(" + a + " " + sym + " " + b + ")"; add_cost(kCostStep * dm); return true; }
        }
        struct F { const char* name; const char* glsl; int args; int64_t cost; };
        static const F fs[] = {{"ember_dot2", "dot", 2, 20}, {"ember_dot3", "dot", 2, 30}, {"ember_len2", "length", 1, 40}, {"ember_len3", "length", 1, 50},
                               {"ember_norm2", "normalize", 1, 60}, {"ember_norm3", "normalize", 1, 70}, {"ember_cross3", "cross", 2, 40}};
        for (const F& f : fs)
            if (n == f.name && int(c.args.size()) == f.args) {
                out = std::string(f.glsl) + "(" + arg(0) + (f.args == 2 ? ", " + arg(1) : std::string()) + ")";
                add_cost(f.cost);
                return true;
            }
        return false;
    }

    std::string call(CallExpr& c) {
        if (c.is_lambda_call || c.is_indirect || c.receiver || !c.module_alias.empty())
            fail(c.loc, "a shader can only call plain functions");
        if (!c.is_native && c.name.compare(0, 14, "ember_arr_get_") == 0 && c.args.size() == 1)
            return array_read_of(c.name.substr(14), *c.args[0], c.loc, true);
        if (!c.is_native && c.name.compare(0, 6, "ember_") == 0) {
            std::string r;
            if (vec_call(c, r)) return r;
        }
        if (!c.is_native) {
            const FuncDecl* f = find_slot(c.script_slot);
            if (!f) fail(c.loc, "`" + c.name + "` is not a function a shader can call");
            // a helper is shader code too: its own checks apply
            if (f->name == "deep") { out_.uses_deep = true; out_.uses_lit = true; }
            call_locs_.push_back(c.loc);
            const std::string nm = emit_fn(*f);
            call_locs_.pop_back();
            if ((f->name == "vox_see" || f->name == "vox_behind") && c.args.size() == 3) if (auto* rid = ast_as<Ident*>(c.args[2].get())) if (!is_local(rid->name)) out_.see_reach = rid->name;
            std::string s = nm + "(";
            int64_t args_cost = 0;
            for (size_t i = 0; i < c.args.size(); ++i) {
                if (i) s += ", ";
                s += expr(*c.args[i]);
            }
            s += ")";
            {   // the helper is written out once more here: its uses and its size join this function's
                const FnState& hs = fns_[f->slot];
                auto bump = [&](int slot, int64_t n) { int64_t& u = uses_[slot]; u = std::min<int64_t>(u + n, int64_t(1) << 40); };
                bump(f->slot, 1);
                for (const auto& u : hs.uses) bump(u.first, u.second);
                counted_ = sat_add(counted_, hs.counted);
                add_cost(hs.cost + kCostStep + args_cost, sat_add(hs.size, kCostStep));
            }
            return s;
        }
        const std::string& bn = c.native_binding_name.empty() ? c.name : c.native_binding_name;
        std::string shown = c.name;
        if (shown.rfind("__", 0) == 0) shown = shown.substr(2);
        if (bn == "__spget") {
            out_.reads_pict = true;
            add_cost(kCostRead);
            return "e_pget(" + expr(*c.args[0]) + ", " + expr(*c.args[1]) + ")";
        }
        if (bn == "__before" || bn == "__before_light") {
            out_.reads_last = true;
            add_cost(kCostRead);
            return std::string(bn == "__before" ? "e_before(" : "e_before_light(") + expr(*c.args[0]) + ", " + expr(*c.args[1]) + ")";
        }
        if (bn == "__gget_i" || bn == "__gget_f") {   // a cell of a grid a shader fills (plan 10.12): the host binds u_grid<k>; outside the grid 0
            const auto* kl = ast_as<const IntLit*>(c.args[0].get());
            if (!kl || kl->v < 0 || kl->v > 7) fail(c.loc, "internal: a grid read without a grid number");
            out_.grid_reads |= 1u << unsigned(kl->v);
            add_cost(kCostRead);
            const std::string rd = "e_g" + std::to_string(kl->v) + "(" + expr(*c.args[1]) + ", " + expr(*c.args[2]) + ")";
            return bn == "__gget_f" ? "uintBitsToFloat(" + rd + ")" : "int(" + rd + ")";
        }
        if (bn == "sget" && c.args.size() == 3) {   // a pixel of a sprite (plan 10.3): the sheet is one of the arrays the host sends
            bool seen = false;
            for (const ShaderArray& a : out_.arrays) seen = seen || a.off == kSpriteSheetOff;
            if (!seen) {
                if (int(out_.arrays.size()) >= kMaxShaderArrays)
                    fail(c.loc, "a shader can read " + std::to_string(kMaxShaderArrays) + " arrays, and the sprites of `sget` are one of them: this is one more");
                ShaderArray a;
                a.key = "0sheet";   // (no global can have a name that starts with a digit: the sampler u_a_0sheet and the reader e_a_0sheet are the sheet's alone)
                a.glsl_name = "u_a_0sheet";
                a.off = kSpriteSheetOff;
                a.len = kSpriteSheetLen;
                out_.arrays.push_back(a);
            }
            uses_sget_ = true;
            add_cost(kCostArray);
            return "e_sget(" + expr(*c.args[0]) + ", " + expr(*c.args[1]) + ", " + expr(*c.args[2]) + ")";
        }
        if ((bn == "__zdiv" || bn == "__zmod") && c.args.size() == 2) {   // the processor's guarded `/` and `%` (0 for a zero divisor): the chip's text is the operator's own
            add_cost(kCostStep);
            const std::string l = expr(*c.args[0]), r = expr(*c.args[1]);
            return std::string(bn == "__zdiv" ? "e_idiv(" : "e_imod(") + l + ", " + r + ")";
        }
        if (bn == "__g32" && c.args.size() == 1) return expr(*c.args[0]);   // the processor's read of a global whole number as the chip gets it
        if (bn == "__sat" && c.args.size() == 1) return expr(*c.args[0]);   // the processor's clamp before a cast: the chip's cast has its own (e_f2i)
        if (bn == "__frame") { out_.uses_frame = true; return "int(u_view.z)"; }
        if (bn == "__lit") out_.uses_lit = true;
        if (bn.rfind("__vox_", 0) == 0) out_.uses_vox = true;
        if (bn == "__bits" || bn == "__low_bit") uses_bits_ = true;
        if (bn == "__vox_skin") { uses_skin_ = true; out_.uses_skin = true; }
        if (bn == "__vox_sunlit" || bn == "__vox_sunn") uses_sun_ = true;
        if (bn == "__vox_top") uses_vox_top_ = true;
        if (bn == "__vox_run") uses_vox_run_ = true;
        if (bn == "__vox_home") uses_vox_home_ = true;
        if (bn.rfind("__hash", 0) == 0 || bn.rfind("__noise", 0) == 0 || bn.rfind("__perlin", 0) == 0 || bn.rfind("__layers", 0) == 0 || bn.rfind("__hills", 0) == 0) uses_noise_ = true;
        auto it = native_map_all().find(bn);
        if (it == native_map_all().end()) {
            if (is_draw_native(shown))
                fail(c.loc, "`" + shown + "` draws, and a shader cannot draw. Return the colour of this pixel instead");
            if (shown == "rnd")
                fail(c.loc, "`rnd` is the game's dice: a shader must give the same picture whenever it is drawn. Use `hash(x as i64, y as i64) % 10`, which is the same on every chip");
            fail(c.loc, "`" + shown + "` is not available in a shader");
        }
        const NativeMap& nm = it->second;
        int64_t ncost = nm.cost;
        if (bn == "__layers2n" || bn == "__layers2p") {   // `layers(n, ...)`: n octaves of the inner call, n is a number written in the source
            const Expr* a0 = c.args.empty() ? nullptr : c.args[0].get();
            while (auto* ce = ast_as<const CastExpr*>(a0)) a0 = ce->operand.get();
            auto* fl = ast_as<const FloatLit*>(a0);
            ncost = nm.cost * (fl ? std::min<int64_t>(std::max<int64_t>(int64_t(fl->v), 1), 6) : 6);
        }
        add_cost(ncost);
        std::string s = nm.glsl;
        const bool is_round = bn == "round";
        s += "(";
        for (size_t i = 0; i < c.args.size(); ++i) {
            if (i) s += ", ";
            s += expr(*c.args[i]);
        }
        s += is_round ? "))" : ")";
        return s;
    }
};

}  // namespace

// A walk that starts in liquid passes liquid, so for it a column ends at its highest block that is NOT a liquid: the fourth byte of the map (console_vox_gpu.cpp column_bytes).
// Without it every look under water went cell by cell through the whole sea (5 to 8 ms a picture on the handheld). The hit is the same to the bit; only the walk passes ask.
// And a pass may look farther than a walk in a shader: 64 groups of 4 x 4 columns instead of 48, so 160 blocks (181 from corner to corner) are seen along the diagonal, too
// (the processor's vox_see the same: kSeeGroups).
bool pass_walk(std::string& v) {
    for (const auto& [a, b] : {std::pair<const char*, const char*>{"float hh = float(m4.r);", "float hh = float(wet ? m4.a : m4.r);"}, {" float hc = float(m1.r);", " float hc = float(wet ? m1.a : m1.r);"},
                               {"for (int i = 0; i < 48; i++) {                  // group by group", "for (int i = 0; i < 64; i++) {                  // group by group"}}) {
        const size_t i = v.find(a);
        if (i == std::string::npos) return false;
        v.replace(i, std::strlen(a), b);
    }
    return true;
}
// ... and it takes a block made of boxes (console_vox.hpp kShapes) as a cube, says so in bit 30 of the hit, and leaves the boxes to the second pass, see_boxes_glsl. The boxes cannot be
// tested in this text: with the test inside the walk's loops a picture without any shape took 28 ms on the handheld instead of 13.5, with the test behind the loops still 21 (the walk uses just the
// registers a thread has; one more thing kept, and the chip runs half the threads). Do not add to it.
bool pass_marks(std::string& v) {
    const std::string a = "if ((kind & 4) != 0 && e_vox_nearf(t, d, side)) {";
    const size_t i = v.find(a);
    if (i == std::string::npos) return false;
    v.replace(i, a.size(), "if ((kind & 68) == 4 && e_vox_nearf(t, d, side)) {");
    return true;
}

std::string see_glsl() {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    // The walk of the block world, started later: from the text every other shader gets (kVoxGlsl stays as it is, byte for byte), with the aim
    // table (u_aim: how far all rays of an 8 x 8 square are surely free) as the start. If the text ever changes so that a piece is not found,
    // the pass is empty and the host falls back to the one program.
    std::string v; v += kVoxGlsl;
    auto sub = [&](const std::string& a, const std::string& b) { const size_t i = v.find(a); if (i == std::string::npos) { v.clear(); return false; } v.replace(i, a.size(), b); return true; };
    const bool ok =
        sub("void e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {",
            "uniform highp sampler2D u_aim;                    // how far every ray of an 8 x 8 square is free (vox::aim), -1 for sky\n"
            "float e_vt0 = 0.0;\n"
            "float e_vox_start(float x, float y) {\n"
            "  ivec2 i = ivec2(floor(vec2(x, y))) >> 3; e_vt0 = 0.0;\n"
            "  if (i.x < 0 || i.y < 0 || i.x >= 20 || i.y >= 18) return 0.0;\n"
            "  vec2 a = vec2(x - 79.5, 71.5 - y) * (2.0 / u_vcam[12]); float s = texelFetch(u_aim, i, 0).r;\n"
            "  if (s <= 0.0) return s;\n"
            "  e_vt0 = s * 0.999 * sqrt(1.0 + a.x * a.x + a.y * a.y); return e_vt0;\n"
            "}\n"
            "void e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {") &&
        sub("  ivec2 g = c.xz >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;\n",
            "  float t = e_vt0; bool e_far0 = t > 0.0; e_vt0 = 0.0;\n"
            "  ivec2 g = ivec2(floor(f.xz + d.xz * t)) >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;\n"
            "  if (g.x < 0 || g.y < 0 || g.x >= gn.x || g.y >= gn.y) return;\n") &&
        sub("  vec2 tg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * inv.xz, dg = 4.0 * abs(inv.xz);\n  float t = 0.0;\n",
            "  vec2 tg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * inv.xz, dg = 4.0 * abs(inv.xz);\n") &&
        sub("          if (s < 0) y = c.y;", "          if (s < 0 && !e_far0) y = c.y;") && pass_walk(v) && pass_marks(v);
    if (!ok) return std::string();
    g += v;
    g += "uniform float u_reach;\nvoid main() {\n  o_hit = uvec2(0xffffffffu, 0u); float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y;\n"
               "  float e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
               "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
         "  vec3 e_g = abs(e_from) + abs(e_dir); ivec2 p = ivec2(floor(e_from.xz)); if (!(e_g.x + e_g.y + e_g.z + abs(u_reach) < 1.0e6) || p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz || e_from.y < 0.0) return;\n"
         "  if (e_vox_start(e_x, e_y) < 0.0) return;\n  VHit h; e_vox_go(e_from, e_dir, u_reach, h); if (h.id == 0) return;\n"
         "  o_hit = uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id & 16384) << 16, floatBitsToUint(h.t));\n}\n";
    return g;
}

// The second pass of vox_see, drawn only while a shaped cell is in view. It reads the hits of the first and copies them; where a ray met a shaped cell (bit 30) it tests the boxes and, past them,
// goes on. In the hit it writes bit 30 says that the face lies inside its cell. Not with the nested loops of the first walk (1 ms dearer in a village): one flat loop, cell by cell, and by the
// column or the group of 4 x 4 where the map of heights says that the ray is free. With the eye in a shaped cell (an open door, a ladder: u_vcam[23]) it does the whole walk from the eye and the
// first pass is not drawn. u_vlook rows 167 .. 172: the boxes (a constant table in this text was 0.4 ms dearer). The C++ twins: box_cell and seek (console_vox_gpu.cpp).
const char kSeeBoxBoxGlsl[] = R"GLSL(// running liquid (console_vox_flow.hpp): a box as high as the rows 320 .. 575 of the map of heights say (two surfaces a column, 16 bits each); whole where they say nothing
int e_vox_run(ivec3 c) {
  uvec4 t = texelFetch(u_vh, ivec2(E_COL(c.z, 1), 320 + E_COL(c.x, 0)), 0); int a = int(t.r | t.g << 8), b = int(t.b | t.a << 8), k = 32768 | c.y;
  return (a & 32831) == k ? a : ((b & 32831) == k ? b : 448);
}
// bits 6..8 its height in eighths less one, 9..12 the way it runs, 13..14 how steep it falls that way, in sixteenths of a block a block (both ways of a slant)
bool e_vox_water(int id, int kind, ivec3 c, vec3 f, vec3 d, float m, inout VHit h) {
  int w = e_vox_run(c); float y = float(((w >> 6) & 7) + 1) * 0.125, an = float(((w >> 9) & 15) - 1) * 0.7853982;
  vec2 g = float((w >> 13) & 3) * 0.0625 * sign(floor(vec2(sin(an), cos(an)) * 2.0 + 0.5));
  vec3 o = f - vec3(c), q = step(0.0, d), v = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0)), a = (1.0 - q - o) * v, e = (q - o) * v;
  float p = max(a.x, max(a.y, a.z)), n = max(p, 0.0), l = min(e.x, min(e.y, e.z)); vec3 r = o + d * n;
  int s = 0;
  if (p >= 0.0 && r.y <= y - dot(g, r.xz - 0.5)) {
    s = p == a.x ? 1 : (p == a.z ? 2 : (q.y > 0.0 ? 3 : 0));
    if (s == 1 || s == 2) {   // a step between two heights of the same water is its surface, not a wall
      ivec3 k = s == 1 ? ivec3(q.x > 0.0 ? -1 : 1, 0, 0) : ivec3(0, 0, q.z > 0.0 ? -1 : 1);
      if ((e_vox_kind(e_vox_get(c.x + k.x, c.y, c.z + k.z)) & 1) != 0) s = 0;
    }
  } else {
    float u = d.y + dot(g, d.xz); if (u >= 0.0) return false;
    n = (y - dot(g, o.xz - 0.5) - o.y) / u; if (n < max(p, 0.0) || n > l) return false;
  }
  if (n >= m) return false;
  h.c = c; h.side = s; h.id = id | (kind << 8); h.t = n;
  return true;
}
bool e_vox_box(int id, int kind, ivec3 c, vec3 f, vec3 d, float m, inout VHit h) {
  if ((kind & 1) != 0) return e_vox_water(id, kind, c, f, d, m, h);
  vec3 o = (f - vec3(c)) * 16.0, q = step(0.0, d), v = 0.0625 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0));
  bool got = false;
  for (int k = 167; k < 173; k += 3) {
    ivec3 b = ivec3(e_vlook(k, id), e_vlook(k + 1, id), e_vlook(k + 2, id));
    if (b.x == 15) break;
    vec3 lo = vec3(b & 15), hi = vec3((b >> 4) + 1), w = mix(hi, lo, q), a = (w - o) * v, e = (mix(lo, hi, q) - o) * v;
    float p = max(a.x, max(a.y, a.z));
    if (p < 0.0 || p >= m || p > min(e.x, min(e.y, e.z))) continue;
    int s = p == a.x ? 1 : (p == a.z ? 2 : (q.y > 0.0 ? 3 : 0));
    float y = s == 1 ? w.x : (s == 2 ? w.z : w.y);
    if ((kind & 4) != 0 && e_vox_nearf(p, d, s)) {   // a clear texel lets the ray through
      vec3 r = f + d * p - vec3(c); int ti = e_vlook(s == 0 ? 162 : 161, id);
      float tu = clamp(s == 1 ? r.z : r.x, 0.0, 0.999), tv = clamp((s == 1 || s == 2) ? 0.999 - r.y : r.z, 0.0, 0.999);
      if (ti < 160 && e_vlook(ti, int(tv * 8.0) * 8 + int(tu * 8.0)) == 255) continue;
    }
    h.c = c; h.side = s; h.id = id | (kind << 8) | (y > 0.0 && y < 16.0 ? 65536 : 0); h.t = p;
    m = p; got = true;
  }
  return got;
}
)GLSL";
const char kSeeBoxSeekGlsl[] = R"GLSL(// from the cell h.c, entered at h.t over side h.side
void e_vox_seek(vec3 f, vec3 d, float reach, inout VHit h) {
  vec3 q = step(0.0, d), v = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0));
  ivec3 c = ivec3(floor(f)), st = ivec3(q) * 2 - 1;
  bool wet = (e_vox_kind(e_vox_get(c.x, c.y, c.z)) & 1) != 0 && u_vcam[23] < 0.5;
  c = h.c; float t = h.t; int s = h.side;
  h.id = 0; h.t = reach;
  for (int i = 0; i < 224; i++) {
    int j = (c.x * u_vdz + c.z) * u_vdy + c.y, id = e_vox_cell(j);
    if (id != 0 && id < 128) {
      int kind = e_vlook(163, id);
      if ((kind & 64) != 0 ? e_vox_box(id, kind, c, f, d, reach, h) : e_vox_try(j, c, t, s, f, d, wet, h)) return;
    }
    vec3 e = (vec3(c) + q - f) * v;
    float tn = min(e.x, e.z), y0 = f.y + d.y * t, y1 = f.y + d.y * tn;
    uvec4 m = texelFetch(u_vh, c.zx, 0);
    if (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b))) {   // the way through the column is free: is the group's?
      ivec2 g = c.xz >> 2; vec2 eg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * v.xz; float tg = min(eg.x, eg.y);
      m = texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0); y1 = f.y + d.y * tg;
      if (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b))) {
        ivec2 p = clamp(ivec2(floor(f.xz + d.xz * tg)), g << 2, (g << 2) + 3); t = tg;
        if (eg.x < eg.y) { c.x = (g.x << 2) + (st.x > 0 ? 4 : -1); c.z = p.y; s = 1; } else { c.z = (g.y << 2) + (st.z > 0 ? 4 : -1); c.x = p.x; s = 2; }
      } else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
      c.y = int(floor(f.y + d.y * t));
    } else if (e.y < tn) { t = e.y; c.y += st.y; s = q.y > 0.0 ? 3 : 0; }
    else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
    if (t > reach || c.x < 0 || c.z < 0 || c.x >= u_vdx || c.z >= u_vdz || c.y < 0 || (c.y >= u_vdt && d.y >= 0.0)) return;
    c.y = min(c.y, u_vdy - 1);
  }
}
)GLSL";
std::string see_boxes_glsl() {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    std::string v; v += kVoxGlsl;
    if (!pass_walk(v) || !pass_marks(v)) return std::string();
    g += v; g += "#define E_COL(v, i) (v)\n"; g += kSeeBoxBoxGlsl; g += kSeeBoxSeekGlsl;
    g += "uniform float u_reach;\nuniform highp usampler2D u_hit;\nvoid main() {\n"
         "  bool alone = u_vcam[23] > 0.5; uvec2 w = uvec2(0u);\n"
         "  if (!alone) { w = texelFetch(u_hit, ivec2(gl_FragCoord.xy), 0).rg; if ((w.x >> 30) != 1u) { o_hit = w; return; } }\n"
         "  float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y, e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
         "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
         "  VHit h; h.id = 0; h.u = 0.0; h.v = 0.0;\n"
         "  if (alone) { h.c = ivec3(floor(e_from)); h.side = 0; h.t = 0.0; }\n"
         "  else { h.c = ivec3(int(w.x & 1023u), int((w.x >> 20) & 127u), int((w.x >> 10) & 1023u)); h.side = int((w.x >> 27) & 7u); h.t = uintBitsToFloat(w.y); }\n"
         "  e_vox_seek(e_from, e_dir, u_reach, h);\n"
         "  o_hit = h.id == 0 ? uvec2(0xffffffffu, 0u) : uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id >> 16) << 30, floatBitsToUint(h.t));\n}\n";
    return g;
}

std::string see_glsl_endless() {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    std::string v; v += endless_vox_glsl();
    if (v.empty() || !pass_walk(v) || !pass_marks(v)) return std::string();
    g += v;
    // (no aim: the walk of an endless world starts at the eye; a place counted from home is below 1,024 in each axis, so it packs as in a bounded world)
    g += "uniform float u_reach;\nvoid main() {\n  o_hit = uvec2(0xffffffffu, 0u); float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y;\n"
               "  float e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
               "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
         "  vec3 e_g = abs(e_from) + abs(e_dir); if (!(e_g.x + e_g.y + e_g.z + abs(u_reach) < 1.0e6) || e_from.y < 0.0) return;\n"
         "  VHit h; e_vox_go(e_from, e_dir, u_reach, h); if (h.id == 0) return;\n"
         "  o_hit = uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id & 16384) << 16, floatBitsToUint(h.t));\n}\n";   // (bit 30: a shaped cell, the second pass tests its boxes)
    return g;
}


// The walk over the far map (console_vox_far.cpp far_walk is the C++ twin: keep every expression equal). A cell is 4 x 4 blocks; u_far holds, row = the cell's x & 255, texel = z & 255, the height (r) and
// the block (g); rows 256 and on the largest height of each 8 x 8 cells. The places are counted from home (u_ve[0], u_ve[1] its place modulo 256, u_ve[5], u_ve[6] the eye's block, u_ve[7] the ok cells + 1).
const char kFarWalkGlsl[] = R"GLSL(
uniform highp usampler2D u_far;
bool e_far_walk(vec3 f, vec3 d, float t0, float tend, out float ht, out int hside, out int hid, out int hy, out ivec2 hc, out uint hx) {
  ht = 0.0; hside = 0; hid = 0; hy = 0; hc = ivec2(0); hx = 0u;
  int h0 = u_ve[0] + ((u_ve[7] >> 16) & 3) * 256, h1 = u_ve[1] + ((u_ve[7] >> 18) & 3) * 256;
  float bx = float(h0 + 1024), bz = float(h1 + 1024);
  float px = f.x + bx, pz = f.z + bz, fy = f.y;
  float qx = d.x >= 0.0 ? 1.0 : 0.0, qz = d.z >= 0.0 ? 1.0 : 0.0;
  float ix = 1.0 / (max(abs(d.x), 0.000001) * (qx * 2.0 - 1.0));
  float iz = 1.0 / (max(abs(d.z), 0.000001) * (qz * 2.0 - 1.0));
  float iy = 1.0 / min(d.y, -0.000001);
  int stx = int(qx) * 2 - 1, stz = int(qz) * 2 - 1;
  float ddx = 4.0 * abs(ix), ddz = 4.0 * abs(iz);
  int ok = (u_ve[7] & 255) - 1, ex = u_ve[5] >> 2, ez = u_ve[6] >> 2;
  float sx = qx > 0.0 ? float((ex + ok + 1) * 4) : float((ex - ok) * 4), sz = qz > 0.0 ? float((ez + ok + 1) * 4) : float((ez - ok) * 4);
  float tmax = min(tend, min((sx - f.x) * ix, (sz - f.z) * iz) - 0.001);
  float t = t0;
  int u = int(floor((px + d.x * t) * 0.25)), w = int(floor((pz + d.z * t) * 0.25));
  float txx = ((float(u) + qx) * 4.0 - px) * ix, txz = ((float(w) + qz) * 4.0 - pz) * iz;
  int side = 0;
  int ofc = h0 >> 2, ofz = h1 >> 2;
  for (int i = 0; i < 160; i++) {
    if (t > tmax) return false;
    float y0 = fy + d.y * t;
    if (d.y >= 0.0 && y0 > 64.0) return false;
    int gu = u >> 3, gw = w >> 3;
    float g = float(texelFetch(u_far, ivec2(gw & 31, 256 + (gu & 31)), 0).r);
    float tgx = (float(gu << 5) + 32.0 * qx - px) * ix, tgz = (float(gw << 5) + 32.0 * qz - pz) * iz;
    float ge = min(tgx, tgz);
    if (min(y0, fy + d.y * ge) >= g) {
      t = ge;
      if (tgx < tgz) { u = (gu << 3) + (stx > 0 ? 8 : -1); w = min(max(int(floor((pz + d.z * t) * 0.25)), gw << 3), (gw << 3) + 7); side = 1; }
      else { w = (gw << 3) + (stz > 0 ? 8 : -1); u = min(max(int(floor((px + d.x * t) * 0.25)), gu << 3), (gu << 3) + 7); side = 2; }
      txx = ((float(u) + qx) * 4.0 - px) * ix; txz = ((float(w) + qz) * 4.0 - pz) * iz;
      continue;
    }
    float te = min(txx, txz);
    uvec4 c = texelFetch(u_far, ivec2(w & 255, u & 255), 0);
    float hh = float(c.r);
    int s = -1;
    float th = t;
    if (hh > 0.0) {
      if (y0 < hh) s = side;
      else if (d.y < 0.0) { float a = (hh - fy) * iy; if (a <= te) { s = 0; th = max(a, t); } }
    }
    if (s >= 0) {
      if (th > tmax) return false;
      ht = th; hside = s; hid = int(c.g); hy = int(hh) - 1; hc = ivec2(u - ofc - 256, w - ofz - 256); hx = c.b | (c.a >= 128u ? 256u : 0u);
      return true;
    }
    t = te;
    if (txx < txz) { u += stx; txx += ddx; side = 1; } else { w += stz; txz += ddz; side = 2; }
  }
  return false;
}
)GLSL";

// The same second pass for an endless world (and one with a far map): the places are the window's (u_ve), a cell is read where its piece lies in the texture (e_vox_tx), the walk ends at the
// square of the ready cells, and where the boxes let the ray through and it finds nothing before the near view's end, it goes on over the far map exactly as the first pass does. The C++ twin
// is the `endless` branch of seek and see_far (console_vox_gpu.cpp). A far hit carries bit 31, so a hit with the top bits 01 is a near shaped cell and every other one is copied.
const char kSeeBoxSeekEndlessGlsl[] = R"GLSL(// from the cell h.c, entered at h.t over side h.side (the window's cells; the walk ends at the square of the ready cells)
void e_vox_seek(vec3 f, vec3 d, float reach, inout VHit h) {
  vec3 q = step(0.0, d), v = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0));
  ivec3 c = ivec3(floor(f)), st = ivec3(q) * 2 - 1;
  bool wet = (e_vox_kind(e_vox_get(c.x, c.y, c.z)) & 1) != 0 && u_vcam[23] < 0.5;
  c = h.c; float t = h.t; int s = h.side;
  h.id = 0; h.t = reach;
  float far = min(reach, e_vox_sq(f, q.xz, v.xz));
  ivec2 w = ivec2(u_ve[0], u_ve[1]), ge = w >> 2;
  for (int i = 0; i < 224; i++) {
    ivec2 pp = (c.xz + w) & 255, base = e_vox_tx(pp.x, pp.y);
    int id = int(texelFetch(u_vox, ivec2(base.x + c.y, base.y), 0).r);
    if (id != 0 && id < 128) {
      int kind = e_vlook(163, id);
      if ((kind & 64) != 0 ? e_vox_box(id, kind, c, f, d, reach, h) : e_vox_try(base, c, t, s, f, d, wet, h)) return;
    }
    vec3 e = (vec3(c) + q - f) * v;
    float tn = min(e.x, e.z), y0 = f.y + d.y * t, y1 = f.y + d.y * tn;
    uvec4 m = texelFetch(u_vh, pp.yx, 0);
    if (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b))) {   // the way through the column is free: is the group's?
      ivec2 g = c.xz >> 2; vec2 eg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * v.xz; float tg = min(eg.x, eg.y);
      ivec2 gp = (g + ge) & 63;
      m = texelFetch(u_vh, ivec2(gp.y, 256 + gp.x), 0); y1 = f.y + d.y * tg;
      if (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b))) {
        ivec2 p = clamp(ivec2(floor(f.xz + d.xz * tg)), g << 2, (g << 2) + 3); t = tg;
        if (eg.x < eg.y) { c.x = (g.x << 2) + (st.x > 0 ? 4 : -1); c.z = p.y; s = 1; } else { c.z = (g.y << 2) + (st.z > 0 ? 4 : -1); c.x = p.x; s = 2; }
      } else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
      c.y = int(floor(f.y + d.y * t));
    } else if (e.y < tn) { t = e.y; c.y += st.y; s = q.y > 0.0 ? 3 : 0; }
    else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
    if (t > far || c.y < 0 || (c.y >= 64 && d.y >= 0.0)) return;
    c.y = min(c.y, 63);
  }
}
)GLSL";
std::string see_boxes_glsl_endless(bool with_far) {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    std::string v; v += endless_vox_glsl();
    if (v.empty() || !pass_walk(v) || !pass_marks(v)) return std::string();
    g += v; g += "#define E_COL(v, i) (((v) + u_ve[i]) & 255)\n"; g += kSeeBoxBoxGlsl; g += kSeeBoxSeekEndlessGlsl;
    if (with_far) g += kFarWalkGlsl;
    g += "uniform float u_reach;\nuniform highp usampler2D u_hit;\nvoid main() {\n"
         "  bool alone = u_vcam[23] > 0.5; uvec2 w = uvec2(0u);\n"
         "  if (!alone) { w = texelFetch(u_hit, ivec2(gl_FragCoord.xy), 0).rg; if ((w.x >> 30) != 1u) { o_hit = w; return; } }\n"
         "  o_hit = uvec2(0xffffffffu, 0u);\n"
         "  float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y, e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
         "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
         "  vec3 e_g = abs(e_from) + abs(e_dir); if (!(e_g.x + e_g.y + e_g.z + abs(u_reach) < 1.0e6) || e_from.y < 0.0) return;\n"
         "  VHit h; h.id = 0; h.u = 0.0; h.v = 0.0;\n"
         "  if (alone) { h.c = ivec3(floor(e_from)); h.side = 0; h.t = 0.0; }\n"
         "  else { h.c = ivec3(int(w.x & 1023u), int((w.x >> 20) & 127u), int((w.x >> 10) & 1023u)); h.side = int((w.x >> 27) & 7u); h.t = uintBitsToFloat(w.y); }\n";
    if (with_far)
        g += "  bool far_on = (u_ve[7] & 255) != 0; float rn = far_on ? min(u_reach, float((u_ve[7] >> 8) & 255) - 12.0 * e_dither(e_x, e_y)) : u_reach;\n"
             "  e_vox_seek(e_from, e_dir, rn, h);\n";
    else
        g += "  e_vox_seek(e_from, e_dir, u_reach, h);\n";
    g += "  if (h.id != 0) { o_hit = uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id >> 16) << 30, floatBitsToUint(h.t)); return; }\n";
    if (with_far)
        g += "  if (!far_on) return;\n"
             "  float qx = e_dir.x >= 0.0 ? 1.0 : 0.0, qz = e_dir.z >= 0.0 ? 1.0 : 0.0;\n"
             "  float ix = 1.0 / (max(abs(e_dir.x), 0.000001) * (qx * 2.0 - 1.0)), iz = 1.0 / (max(abs(e_dir.z), 0.000001) * (qz * 2.0 - 1.0));\n"
             "  float t0 = max(min(rn, e_vox_sq(e_from, vec2(qx, qz), vec2(ix, iz))), 0.0);\n"
             "  float ht; int hside, hid, hy; ivec2 hc; uint hx;\n"
             "  if (!e_far_walk(e_from, e_dir, t0, u_reach, ht, hside, hid, hy, hc, hx)) return;\n"
             "  ivec2 dc = hc - ivec2(u_ve[5] >> 2, u_ve[6] >> 2) + 128; if (dc.x < 0 || dc.y < 0 || dc.x > 255 || dc.y > 255) return;\n"
             "  o_hit = uvec2(0x80000000u | uint(hside) << 29 | uint(hid) << 22 | uint(hy) << 16 | uint(dc.y) << 8 | uint(dc.x), (floatBitsToUint(ht) & ~511u) | hx);\n";
    g += "}\n";
    return g;
}

// ---- glass and ice one sees through (plan_LONG_LAND 5.7) ---------------------------------------------------------------------------------------------------------------------------------------
// The second pass of vox_see with clear blocks in view (ec_vox_clear): the same flat loop as see_boxes_glsl over the pixels whose first pass stopped at a shape or a clear block (kind bits 192).
// GLASS (shape 33). A texel of its frame (its picture's texels that are not clear, when it has clear ones: kind bit 4) is hit like any block, at every distance by the picture vox_skin shows of it (e_vox_built keeps lines), so a pane never loses
//   its frame. Through a clear texel the look goes on: within 10 blocks the first pane bends it by Snell's law (1.5), it goes through the block cell by cell, is mirrored at the block's own
//   sides where it cannot get out and bends back where it can. Farther off, and through the panes after the first, it goes straight on: there the bend is a shift of a pixel or two that nobody sees, and
//   it cost the handheld a fifth of a greenhouse. The look ends 48 blocks behind the first pane, and never reaches the far map.
// ICE (shape 34, look row 173 bit 32). The look ends at its face: what a cart gets is the pane's word, the look's own direction and a place one block deep in the ice, for the light
//   that comes from behind. Going on through it cost the handheld 9 to 20 ms a picture in a cave of ice. Ice behind a pane or a shape is hit like any block.
// A second target (RGBA32UI, u_hitb) holds the PANE and the PLACE: the pane word is the first block's id (bits 0..6), its side (7..9), how many blocks were entered (10..11, at most 3), the texel of the first
// face (12..14 column, 15..17 row, counted along the face's axes), the signs of the ray's direction at the end (18..20), whether a texel is at least a pixel wide (26), the top row of a pane (27: the block
// above is another) and the place of the block along the face's diagonal (28..29: the sum of its two cell numbers & 3, for streaks longer than a block); of ice also an outer edge of the block (21: the pixel
// lies on the block's edge and the block beside it is another) and, while 26 is set, the colour of the picture's texel there (22..25). A pane first met behind a shape has no top row. Then the three
// floats of the place (the bits of x, y, z). A ray that met no clear block writes 0 there.
// The C++ twin is `seek` (console_vox_gpu.cpp): keep every expression equal.
const char kClearIorGlsl[] = R"GLSL(uint e_pane = 0u; vec3 e_pf = vec3(0.0), e_pd = vec3(0.0); float e_pT = 0.0;   // the pane; where the ray ended (from, direction, the way before from)
void e_end(vec3 f, vec3 d, float T) { e_pf = f; e_pd = d; e_pT = T; }
vec3 e_axis(int s) { return s == 1 ? vec3(1.0, 0.0, 0.0) : (s == 2 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0)); }
bool e_ice(int id) { return (e_vlook(173, id) & 32) != 0; }
// glass: the ray meets side s of the cell c at the place r in it, tt from the eye. True where the pixel is the pane's frame: where vox_skin's picture of built things (e_vox_built) has a texel that is
// no hole, near by and far off, so what is frame and which colour it has follow one rule (its `calm` here is 1.3, the one Cairnlight's land gives vox_skin). w: the word's bits 12..17, 26 and 28..29
bool e_pane_frame(int id, int kind, int s, ivec3 c, vec3 r, vec3 d, float tt, out uint w) {
  vec2 lk = clamp(s == 1 ? r.zy : (s == 2 ? r.xy : r.xz), 0.0, 0.999), k = e_vox_wide(s, d, tt, 1300, c); ivec2 lc = s == 1 ? c.zy : (s == 2 ? c.xy : c.xz), t8 = ivec2(lk * 8.0);
  w = uint(t8.x) << 12 | uint(t8.y) << 15 | uint(max(k.x, k.y) < 1.0) << 26 | uint((lc.x + lc.y) & 3) << 28;
  int ti = e_vlook(s == 0 ? 162 : 161, id);
  return (kind & 4) != 0 && ti < 160 && e_vox_built(ti, s, c, ivec2(t8.x, (s == 1 || s == 2) ? int(clamp(0.999 - r.y, 0.0, 0.999) * 8.0) : t8.y), k) != 255;
}
// ice: its whole word but the count. One number for the width of a pixel does here: no frame hangs on it
uint e_ice_word(int id, int s, ivec3 c, vec3 r, vec3 d, float tt) {
  vec2 lk = clamp(s == 1 ? r.zy : (s == 2 ? r.xy : r.xz), 0.0, 0.999); ivec2 lc = s == 1 ? c.zy : (s == 2 ? c.xy : c.xz), t8 = ivec2(lk * 8.0);
  float px = tt * (2.0 / u_vcam[12]) / max(abs(s == 1 ? d.x : (s == 2 ? d.z : d.y)), 0.25), hw = max(px * 0.5, 0.125); bool nr = px <= 0.125, edge = false; int tq = 0;
  if (nr) { int ti = e_vlook(s == 0 ? 162 : 161, id); if (ti < 160) tq = e_vlook(ti, ((s == 1 || s == 2) ? 7 - t8.y : t8.y) * 8 + t8.x) & 15; }
  int ex = lk.x < hw ? -1 : (lk.x >= 1.0 - hw ? 1 : 0), ey = lk.y < hw ? -1 : (lk.y >= 1.0 - hw ? 1 : 0);
  if (ex != 0) edge = (s == 1 ? e_vox_get(c.x, c.y, c.z + ex) : e_vox_get(c.x + ex, c.y, c.z)) != id;
  if (ey != 0 && !edge) edge = ((s == 1 || s == 2) ? e_vox_get(c.x, c.y + ey, c.z) : e_vox_get(c.x, c.y, c.z + ey)) != id;
  bool top = (s == 1 || s == 2) && e_vox_get(c.x, c.y + 1, c.z) != id;
  return uint(id) | uint(s) << 7 | uint(t8.x) << 12 | uint(t8.y) << 15 | uint(edge) << 21 | uint(tq) << 22 | uint(nr) << 26 | uint(top) << 27 | uint((lc.x + lc.y) & 3) << 28;
}
)GLSL";
// from the cell h.c, entered at h.t over side h.side. The first pane is worked out before the loop (straight code: all pixels of a wall do it together). Tags: @FAR@ what the world adds before the loop
// (an endless world: the square of the ready cells), @CELL@ the cell's id and @TRY@ what the plain test is given for it, @COL@ the map of heights' texel of the column, @GRP@ of the group, @END@ the end
// of the walk, @NEWFAR@ the end of the walk again after a bend, @LESS@ after the look's end came nearer
const char kClearSeekGlsl[] = R"GLSL(void e_vox_seek(vec3 f, vec3 d, float reach, bool alone, inout VHit h) {
  ivec3 c = ivec3(floor(f)); bool wet = (e_vox_kind(e_vox_get(c.x, c.y, c.z)) & 1) != 0 && !alone, bent = false;   // (alone: in the cell of a shape, or over running liquid in its own cell)
  c = h.c; float t = h.t, T = 0.0; int s = h.side, gin = 0; e_pane = 0u; uint pw;
  int id0 = e_vox_get(c.x, c.y, c.z), k0 = e_vlook(163, id0);
  if ((k0 & 192) == 192 && !wet && !alone) {   // a clear block first (nearly always): glass, or ice
    vec3 r = f + d * t - vec3(c), ax = e_axis(s);
    if (e_ice(id0)) {
      vec3 w = d * (1.0 / 1.31) * (1.0 - ax); e_pane = e_ice_word(id0, s, c, r, d, t) | 1u << 10;
      e_end(f + d * t + (w + ax * sign(d) * sqrt(1.0 - dot(w, w))), d, t); h.id = 0; return;
    }
    if (e_pane_frame(id0, k0, s, c, r, d, t, pw)) { h.id = id0 | (k0 << 8); e_end(f, d, T); return; }   // the frame: hit as a block
    e_pane = uint(id0) | uint(s) << 7 | 1u << 10 | pw | uint((s == 1 || s == 2) && e_vox_get(c.x, c.y + 1, c.z) != id0) << 27;
    gin = id0; reach = min(reach, t + 48.0);
    if (t < 10.0) { vec3 w = d * (1.0 / 1.5) * (1.0 - ax); f += d * t; T = t; reach -= t; t = 0.0; d = w + ax * sign(d) * sqrt(1.0 - dot(w, w)); bent = true; }
  }
  vec3 q = step(0.0, d), v = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0)); ivec3 st = ivec3(q) * 2 - 1;
  h.id = 0; h.t = reach; h.c = ivec3(0); h.side = 0; h.u = 0.0; h.v = 0.0;
@FAR@  for (int i = 0; i < 224; i++) {
@CELL@    if (id >= 128) id = 0;
    if (gin != 0 && id != gin && !bent) gin = 0;   // out of a block that did not bend it: straight on
    if (gin != 0) {
      if (id != gin) {   // the block the ray is bent in is left
        vec3 ax = e_axis(s); f += d * t; T += t; reach -= t; t = 0.0;
        vec3 w = d * 1.5 * (1.0 - ax); float r = 1.0 - dot(w, w);
        if (id != 0) { gin = 0; bent = false; }
        else if (r > 0.0) { d = w + ax * sign(d) * sqrt(r); gin = 0; bent = false; }
        else { c -= st * ivec3(ax); d -= 2.0 * d * ax; }
        q = step(0.0, d); v = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0)); st = ivec3(q) * 2 - 1; h.t = reach;
@NEWFAR@        continue;
      }
    } else if (id != 0) {
      int kind = e_vlook(163, id);
      if ((kind & 192) == 192 && !wet && !e_ice(id)) {   // glass, after the first pane or behind a shape: its frame, or straight through
        if (e_pane_frame(id, kind, s, c, f + d * t - vec3(c), d, t + T, pw)) { h.c = c; h.side = s; h.id = id | (kind << 8); h.t = t + T; e_end(f, d, T); return; }
        if (e_pane == 0u) { e_pane = uint(id) | uint(s) << 7 | pw; reach = min(reach, t + 48.0); h.t = reach; @LESS@}
        if (((e_pane >> 10) & 3u) < 3u) e_pane += 1u << 10;
        gin = id;
      } else if ((kind & 192) == 64 ? e_vox_box(id, kind, c, f, d, reach, h) : e_vox_try(@TRY@, c, t, s, f, d, wet, h)) { h.t += T; e_end(f, d, T); return; }
    }
    vec3 e = (vec3(c) + q - f) * v;
    float tn = min(e.x, e.z), y0 = f.y + d.y * t, y1 = f.y + d.y * tn;
    uvec4 m = gin == 0 ? texelFetch(u_vh, @COL@, 0) : uvec4(0u);
    if (gin == 0 && (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b)))) {   // the way through the column is free: is the group's?
      ivec2 g = c.xz >> 2; vec2 eg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * v.xz; float tg = min(eg.x, eg.y);
      m = texelFetch(u_vh, @GRP@, 0); y1 = f.y + d.y * tg;
      if (min(y0, y1) >= float(wet ? m.a : m.r) || (min(y0, y1) >= float(m.g) && max(y0, y1) <= float(m.b))) {
        ivec2 p = clamp(ivec2(floor(f.xz + d.xz * tg)), g << 2, (g << 2) + 3); t = tg;
        if (eg.x < eg.y) { c.x = (g.x << 2) + (st.x > 0 ? 4 : -1); c.z = p.y; s = 1; } else { c.z = (g.y << 2) + (st.z > 0 ? 4 : -1); c.x = p.x; s = 2; }
      } else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
      c.y = int(floor(f.y + d.y * t));
    } else if (e.y < tn) { t = e.y; c.y += st.y; s = q.y > 0.0 ? 3 : 0; }
    else { t = tn; if (e.x < e.z) { c.x += st.x; s = 1; } else { c.z += st.z; s = 2; } }
    if (@END@) { e_end(f, d, T); return; }
    c.y = min(c.y, @TOP@);
  }
  e_end(f, d, T);
}
)GLSL";

namespace {
std::string clear_seek(int kind) {
    std::string t = kClearSeekGlsl;
    auto rep = [&](const char* tag, const std::string& by) { const std::string k = tag; for (size_t i; (i = t.find(k)) != std::string::npos;) t.replace(i, k.size(), by); };
    if (kind == 0) {
        rep("@FAR@", ""); rep("@NEWFAR@", ""); rep("@LESS@", "");
        rep("@CELL@", "    int j = (c.x * u_vdz + c.z) * u_vdy + c.y, id = e_vox_cell(j);\n"); rep("@TRY@", "j");
        rep("@COL@", "c.zx"); rep("@GRP@", "ivec2(g.y, 256 + g.x)");
        rep("@END@", "t > reach || c.x < 0 || c.z < 0 || c.x >= u_vdx || c.z >= u_vdz || c.y < 0 || (c.y >= u_vdt && d.y >= 0.0 && gin == 0) || (c.y >= u_vdy && d.y >= 0.0)"); rep("@TOP@", "u_vdy - 1");
    } else {
        rep("@FAR@", "  float far = min(reach, e_vox_sq(f, q.xz, v.xz));\n  ivec2 w0 = ivec2(u_ve[0], u_ve[1]), ge = w0 >> 2;\n"); rep("@NEWFAR@", "        far = min(reach, e_vox_sq(f, q.xz, v.xz));\n"); rep("@LESS@", "far = min(far, reach); ");
        rep("@CELL@", "    ivec2 pp = (c.xz + w0) & 255, base = e_vox_tx(pp.x, pp.y);\n    int id = int(texelFetch(u_vox, ivec2(base.x + c.y, base.y), 0).r);\n"); rep("@TRY@", "base");
        rep("@COL@", "pp.yx"); rep("@GRP@", "ivec2(((g + ge) & 63).y, 256 + ((g + ge) & 63).x)");
        rep("@END@", "t > far || c.y < 0 || (c.y >= 64 && d.y >= 0.0)"); rep("@TOP@", "63");
    }
    return t;
}
// the pixel's part: the same for the three worlds but for what follows a miss
const char kClearMainHead[] = "uniform float u_reach;\nuniform highp usampler2D u_hit;\nvoid main() {\n"
         "  bool alone = u_vcam[23] > 0.5; uvec2 w = uvec2(0u); o_hitb = uvec4(0u);\n"
         "  if (!alone) { w = texelFetch(u_hit, ivec2(gl_FragCoord.xy), 0).rg; if ((w.x >> 30) != 1u) { o_hit = w; return; } }\n"
         "  o_hit = uvec2(0xffffffffu, 0u);\n"
         "  float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y, e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
         "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n";
// what is written when the ray is done (hit h, or none): the pane and the place, and the hit
const char kClearWrite[] =
         "  if (e_pane != 0u) o_hitb = uvec4(e_pane | uint(e_pd.x < 0.0) << 18 | uint(e_pd.y < 0.0) << 19 | uint(e_pd.z < 0.0) << 20, floatBitsToUint(e_pf + e_pd * (h.id != 0 ? h.t - e_pT : 0.0)));\n"
         "  if (h.id != 0) { o_hit = uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id >> 16) << 30, floatBitsToUint(h.t)); return; }\n";
}  // namespace

std::string see_clear_glsl(int kind) {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\nlayout(location = 1) out highp uvec4 o_hitb;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    std::string v; v += kind == 0 ? std::string(kVoxGlsl) : endless_vox_glsl();
    if (v.empty() || !pass_walk(v) || !pass_marks(v)) return std::string();
    g += v; g += kind == 0 ? "#define E_COL(v, i) (v)\n" : "#define E_COL(v, i) (((v) + u_ve[i]) & 255)\n"; g += kSeeBoxBoxGlsl; g += kVoxBuiltGlsl; g += kClearIorGlsl; g += clear_seek(kind);
    if (kind == 2) g += kFarWalkGlsl;
    g += kClearMainHead;
    if (kind == 0)
        g += "  VHit h; h.id = 0; h.u = 0.0; h.v = 0.0;\n"
             "  if (alone) { h.c = ivec3(floor(e_from)); h.side = 0; h.t = 0.0; }\n"
             "  else { h.c = ivec3(int(w.x & 1023u), int((w.x >> 20) & 127u), int((w.x >> 10) & 1023u)); h.side = int((w.x >> 27) & 7u); h.t = uintBitsToFloat(w.y); }\n"
             "  e_vox_seek(e_from, e_dir, u_reach, alone, h);\n"
           + std::string(kClearWrite) + "}\n";
    else {
        g += "  vec3 e_g = abs(e_from) + abs(e_dir); if (!(e_g.x + e_g.y + e_g.z + abs(u_reach) < 1.0e6) || e_from.y < 0.0) return;\n"
             "  VHit h; h.id = 0; h.u = 0.0; h.v = 0.0;\n"
             "  if (alone) { h.c = ivec3(floor(e_from)); h.side = 0; h.t = 0.0; }\n"
             "  else { h.c = ivec3(int(w.x & 1023u), int((w.x >> 20) & 127u), int((w.x >> 10) & 1023u)); h.side = int((w.x >> 27) & 7u); h.t = uintBitsToFloat(w.y); }\n";
        if (kind == 2) g += "  bool far_on = (u_ve[7] & 255) != 0; float rn = far_on ? min(u_reach, float((u_ve[7] >> 8) & 255) - 12.0 * e_dither(e_x, e_y)) : u_reach;\n  e_vox_seek(e_from, e_dir, rn, alone, h);\n";
        else g += "  e_vox_seek(e_from, e_dir, u_reach, alone, h);\n";
        g += kClearWrite;
        if (kind == 2)
            g += "  if (!far_on || e_pane != 0u) return;\n"   // (behind a pane the look has ended long before)
                 "  vec3 e_f = e_pf, e_d = e_pd; float qx = e_d.x >= 0.0 ? 1.0 : 0.0, qz = e_d.z >= 0.0 ? 1.0 : 0.0;\n"
                 "  float ix = 1.0 / (max(abs(e_d.x), 0.000001) * (qx * 2.0 - 1.0)), iz = 1.0 / (max(abs(e_d.z), 0.000001) * (qz * 2.0 - 1.0));\n"
                 "  float t0 = max(min(rn - e_pT, e_vox_sq(e_f, vec2(qx, qz), vec2(ix, iz))), 0.0);\n"
                 "  float ht; int hside, hid, hy; ivec2 hc; uint hx;\n"
                 "  if (!e_far_walk(e_f, e_d, t0, u_reach - e_pT, ht, hside, hid, hy, hc, hx)) return;\n"
                 "  ivec2 dc = hc - ivec2(u_ve[5] >> 2, u_ve[6] >> 2) + 128; if (dc.x < 0 || dc.y < 0 || dc.x > 255 || dc.y > 255) return;\n"
                 "  o_hit = uvec2(0x80000000u | uint(hside) << 29 | uint(hid) << 22 | uint(hy) << 16 | uint(dc.y) << 8 | uint(dc.x), (floatBitsToUint(ht + e_pT) & ~511u) | hx);\n";
        g += "}\n";
    }
    return g;
}

std::string see_glsl_far() {
    std::string g; g += kPrelude;
    auto cut = [&](const std::string& a, const std::string& b) { const size_t i = g.find(a); if (i != std::string::npos) g.replace(i, a.size(), b); };
    cut("layout(location = 0) out vec4 o_col;\n", "layout(location = 0) out highp uvec2 o_hit;\n"); cut("layout(location = 1) out mediump vec4 o_idx;\n", ""); cut("layout(location = 2) out mediump vec4 o_lvl;\n", "");
    std::string v; v += endless_vox_glsl();
    if (v.empty() || !pass_walk(v) || !pass_marks(v)) return std::string();
    g += v;
    g += kFarWalkGlsl;
    // the near walk to the near view (cut short by the pixel's dither: the seam is a sprinkle), the far map from where it ended; the far hit is packed with bit 31 set
    g += "uniform float u_reach;\nvoid main() {\n  o_hit = uvec2(0xffffffffu, 0u); float e_x = floor(gl_FragCoord.x) + u_view.x, e_y = floor(gl_FragCoord.y) + u_view.y;\n"
               "  float e_z = 2.0 / u_vcam[12], e_a = ((e_x + 0.5) - 80.0) * e_z, e_b = (71.5 - e_y) * e_z;\n"
               "  vec3 e_from = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), e_dir = normalize(vec3(((u_vcam[3] + (u_vcam[6] * e_a)) + (u_vcam[9] * e_b)), ((u_vcam[4] + (u_vcam[7] * e_a)) + (u_vcam[10] * e_b)), ((u_vcam[5] + (u_vcam[8] * e_a)) + (u_vcam[11] * e_b))));\n"
         "  vec3 e_g = abs(e_from) + abs(e_dir); if (!(e_g.x + e_g.y + e_g.z + abs(u_reach) < 1.0e6) || e_from.y < 0.0) return;\n"
         "  bool far_on = (u_ve[7] & 255) != 0; float rn = far_on ? min(u_reach, float((u_ve[7] >> 8) & 255) - 12.0 * e_dither(e_x, e_y)) : u_reach;\n"
         "  VHit h; e_vox_go(e_from, e_dir, rn, h);\n"
         "  if (h.id != 0) { o_hit = uvec2(uint(h.c.x) | uint(h.c.z) << 10 | uint(h.c.y) << 20 | uint(h.side) << 27 | uint(h.id & 16384) << 16, floatBitsToUint(h.t)); return; }\n"
         "  if (!far_on) return;\n"
         "  float qx = e_dir.x >= 0.0 ? 1.0 : 0.0, qz = e_dir.z >= 0.0 ? 1.0 : 0.0;\n"
         "  float ix = 1.0 / (max(abs(e_dir.x), 0.000001) * (qx * 2.0 - 1.0)), iz = 1.0 / (max(abs(e_dir.z), 0.000001) * (qz * 2.0 - 1.0));\n"
         "  float t0 = max(min(rn, e_vox_sq(e_from, vec2(qx, qz), vec2(ix, iz))), 0.0);\n"
         "  float ht; int hside, hid, hy; ivec2 hc; uint hx;\n"
         "  if (!e_far_walk(e_from, e_dir, t0, u_reach, ht, hside, hid, hy, hc, hx)) return;\n"
         "  ivec2 dc = hc - ivec2(u_ve[5] >> 2, u_ve[6] >> 2) + 128; if (dc.x < 0 || dc.y < 0 || dc.x > 255 || dc.y > 255) return;\n"
         "  o_hit = uvec2(0x80000000u | uint(hside) << 29 | uint(hid) << 22 | uint(hy) << 16 | uint(dc.y) << 8 | uint(dc.x), (floatBitsToUint(ht) & ~511u) | hx);\n}\n";
    return g;
}

// The coarse start of the walk, made by the chip (a trial, off by default: ShaderGl::set_chip_aim). A pass of 20 x 18 pixels says for each square of 8 x 8 pixels how far (as a view depth) all its
// rays are surely free, from the same map of heights the walk reads: bits of a float in R32UI, -1 for sky. The rule is vox::aim's with the levels of 1 and 4 columns; an endless world ends it at the ready cells.
// With the eye in liquid a column ends at its highest block that is not one (the map's fourth byte), as in the walk. kind: 0 bounded, 1 endless, 2 endless with a far map.
std::string aim_glsl(int kind) {
    std::string g = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2D;\n";
    if (kind) g += "#define ENDLESS\n";
    g += R"GLSL(uniform usampler2D u_vh, u_vox, u_vlook; uniform float u_vcam[24]; uniform int u_vdx, u_vdy, u_vdz, u_vdt; uniform int u_ve[8];
layout(location = 0) out highp uint o_aim;
bool wet;
uvec3 tops(uvec4 q) { return wet ? uvec3(q.a, q.a, 255u) : q.rgb; }
#ifdef ENDLESS
#define E_LOOK(S, ROW) { ivec2 g0 = ivec2(floor(eye.xz + min(s * lo.xz, e * lo.xz) - 0.001)) >> S, g1 = ivec2(floor(eye.xz + max(s * hi.xz, e * hi.xz) + 0.001)) >> S, w0 = ivec2(u_ve[0], u_ve[1]) >> S; int mk = 255 >> S; for (int x = g0.x; x <= g1.x; x++) for (int z = g0.y; z <= g1.y; z++) { uvec3 q = tops(texelFetch(u_vh, ivec2((z + w0.y) & mk, ROW + ((x + w0.x) & mk)), 0)); m = uvec3(max(m.rg, q.rg), min(m.b, q.b)); } }
#else
#define E_LOOK(S, ROW) { ivec2 g0 = max(ivec2(floor(eye.xz + min(s * lo.xz, e * lo.xz) - 0.001)), 0) >> S, g1 = min(ivec2(floor(eye.xz + max(s * hi.xz, e * hi.xz) + 0.001)), ivec2(u_vdx, u_vdz) - 1) >> S; for (int x = g0.x; x <= g1.x; x++) for (int z = g0.y; z <= g1.y; z++) { uvec3 q = tops(texelFetch(u_vh, ivec2(z, ROW + x), 0)); m = uvec3(max(m.rg, q.rg), min(m.b, q.b)); } }
#endif
void main() {
  vec2 n = floor(gl_FragCoord.xy); float z = 2.0 / u_vcam[12], h = 3.55 * z, a = (n.x * 8.0 + 4.0 - 80.0) * z, b = (68.0 - n.y * 8.0) * z;
  vec3 eye = vec3(u_vcam[0], u_vcam[1], u_vcam[2]), R = vec3(u_vcam[6], u_vcam[7], u_vcam[8]), U = vec3(u_vcam[9], u_vcam[10], u_vcam[11]);
  vec3 D = vec3(u_vcam[3], u_vcam[4], u_vcam[5]) + R * a + U * b, w = (abs(R) + abs(U)) * h + 1.0e-6, lo = D - w, hi = D + w;
  o_aim = 0u; if (!(abs(eye.x) + abs(eye.y) + abs(eye.z) < 1.0e6)) return;
  ivec3 c = ivec3(floor(eye)); int id = 0;
#ifdef ENDLESS
  if (c.y >= 0 && c.y < 64) { ivec2 p = (c.xz + ivec2(u_ve[0], u_ve[1])) & 255; id = int(texelFetch(u_vox, ivec2(((p.y & 31) << 6) + c.y, ((p.x & 240) << 3) | ((p.y >> 5) << 4) | (p.x & 15)), 0).r); }
  float top = 64.0, edge = float(u_ve[4] - 1);
#else
  if (c.x >= 0 && c.z >= 0 && c.x < u_vdx && c.z < u_vdz && c.y >= 0 && c.y < u_vdy) { int i = (c.x * u_vdz + c.z) * u_vdy + c.y; id = int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r); }
  float top = float(u_vdt);
#endif
  wet = id > 0 && id < 128 && (texelFetch(u_vlook, ivec2(id, 163), 0).r & 1u) != 0u;
  vec2 mm = max(abs(lo.xz), abs(hi.xz)); float most = max(mm.x, mm.y), inv = 1.0 / most, s = 0.0; int lv = 1;
  for (int it = 0; it < 120; it++) {
    if (lo.y > 0.0 && eye.y + s * lo.y >= top) { s = -1.0; break; }
    float e = s + (lv == 1 ? 4.0 : 1.0) * inv;
#ifdef ENDLESS
    if (e * most > edge) break;             // the edge of the ready cells: from there on the window holds other land
#else
    if (s > 400.0) { s = -1.0; break; }
#endif
    uvec3 m = uvec3(0u, 0u, 255u);
    if (lv == 0) E_LOOK(0, 0) else E_LOOK(2, 256)
    float l = eye.y + min(s * lo.y, e * lo.y) - 0.001, t = eye.y + max(s * hi.y, e * hi.y) + 0.001; vec3 f = vec3(m);
    if (l >= f.r || (l >= f.g && t <= f.b)) { s = e; if (lv == 0 && it % 3 == 2) lv = 1; } else if (lv > 0) lv = 0; else break;
  }
  o_aim = floatBitsToUint(s);
}
)GLSL";
    return g;
}

// The walk pass that starts at aim_glsl's table (u_aim is a whole number texture here). An empty text: a piece was not found.
std::string see_glsl_aimed(int kind) {
    std::string v = kind == 2 ? see_glsl_far() : kind == 1 ? see_glsl_endless() : see_glsl();
    auto sub = [&](const std::string& a, const std::string& b) { const size_t i = v.find(a); if (i == std::string::npos) { v.clear(); return false; } v.replace(i, a.size(), b); return true; };
    if (kind == 0) { sub("uniform highp sampler2D u_aim;", "uniform highp usampler2D u_aim;") && sub("float s = texelFetch(u_aim, i, 0).r;", "float s = uintBitsToFloat(texelFetch(u_aim, i, 0).r);"); return v; }
    sub("void e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {",
        "uniform highp usampler2D u_aim;\nfloat e_vt0 = 0.0;\nfloat e_vox_start(float x, float y) {\n  ivec2 i = ivec2(floor(vec2(x, y))) >> 3; e_vt0 = 0.0;\n"
        "  if (i.x < 0 || i.y < 0 || i.x >= 20 || i.y >= 18) return 0.0;\n"
        "  vec2 a = vec2(x - 79.5, 71.5 - y) * (2.0 / u_vcam[12]); float s = uintBitsToFloat(texelFetch(u_aim, i, 0).r);\n  if (s <= 0.0) return s;\n"
        "  e_vt0 = s * 0.999 * sqrt(1.0 + a.x * a.x + a.y * a.y); return e_vt0;\n}\nvoid e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {") &&
    sub("  ivec2 g = c.xz >> 2, ge = ivec2(u_ve[0], u_ve[1]) >> 2;\n", "  float t = e_vt0; bool e_far0 = t > 0.0; e_vt0 = 0.0;\n  ivec2 g = ivec2(floor(f.xz + d.xz * t)) >> 2, ge = ivec2(u_ve[0], u_ve[1]) >> 2;\n") &&
    sub("dg = 4.0 * abs(inv.xz);\n  float t = 0.0;\n", "dg = 4.0 * abs(inv.xz);\n") && sub("          if (s < 0) y = c.y;", "          if (s < 0 && !e_far0) y = c.y;") &&
    sub("  VHit h; e_vox_go(e_from, e_dir, ", "  if (e_vox_start(e_x, e_y) < 0.0) return;\n  VHit h; e_vox_go(e_from, e_dir, ");
    return v;
}

bool shader_to_glsl(const Program& prog, const FuncDecl& root, const GlobalsBlock& gb, const StructLayoutTable& layouts, GlslOut& out) {
    // A name that meets another (Writer::GameName) is written once more with a mark, which meets nothing in turn.
    const GlslOut start = out;
    std::set<std::string> marked;
    for (int pass = 0;; ++pass) {
        out = start;
        Writer w(prog, gb, layouts, out, marked);
        if (!w.run(root) || !out.errs.empty()) return false;
        if (w.clashes().empty() || pass == 3) return true;
        marked.insert(w.clashes().begin(), w.clashes().end());
    }
}

}  // namespace ember::console
