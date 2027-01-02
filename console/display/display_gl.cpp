// DisplayGl: see display_gl.hpp. A call-for-call port of EPD.create / draw in tools/display/display.js over the Gles2 table.
#include "display_gl.hpp"
#include <chrono>
#include <cstdlib>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "display_seven.inc"

namespace ember::display {

using namespace gl;

namespace {
constexpr int kW = ScreenModel::W, kH = ScreenModel::H;
constexpr int kTexUnitIdx = 0, kTexUnitLut = 1, kTexUnitLvl = 2;   // display.js units of P1

// The native-only present shaders. The fragment shader takes display.js's precision header (highp where the driver has it): a bare
// `precision mediump float` is fp16 on some GPUs and cannot address texels exactly at 1920 px.
const char kBlitVS[] =
    "attribute vec2 a_pos; uniform vec4 u_xf; varying vec2 v;"
    " void main() { v = (a_pos * 0.5 + 0.5) * u_xf.xy + u_xf.zw; gl_Position = vec4(a_pos, 0.0, 1.0); }";
// The halo in ONE compute dispatch, for a tile chip whose driver takes half a millisecond of the processor for every small pass (display_gl.hpp,
// set_halo_compute). The sums of ref.py step by step, rounded to 8 bits where it writes a target (q8): the emission of 2 x 2 cells, the level 1 blur sideways and down, the
// level 2 blur of the means of 2 x 2, both levels as one. u_mode.w: also the cells. One work group of 80, a thread for
// each column of the halo (four neighbours read what lies side by side); the steps wait for each other at sync().
// ga .. gd are the targets A to D. They hold numbers and not bytes, because unpacking is dear here; where the next step wants light (a tap squared) the square is stored.
// gm holds the squared means of 2 x 2 texels of A with four columns more on either side (the edge texel twice, as CLAMP_TO_EDGE reads it).
// What is dark is not worked out: u_glow has a bit for each colour that gives off light at any level (the table is read only for those), lit1 and lit2 say which rows of
// A and of the means hold light, near1 and near2 which rows a light four rows away can reach.
const char kHaloCS[] = R"(#version 310 es
precision highp float; precision highp int; precision highp sampler2D;
layout(local_size_x = 80) in;
layout(binding = 0) uniform sampler2D u_idx;
layout(binding = 1) uniform sampler2D u_lut;
layout(binding = 2) uniform sampler2D u_lvl;
layout(rgba8, binding = 0) uniform writeonly highp image2D o_halo;
layout(rgba8, binding = 1) uniform writeonly highp image2D o_cells;
layout(std430, binding = 0) coherent buffer Work { vec4 ga[5760]; vec4 gb[5760]; vec4 gm[1728]; vec4 gc[1440]; vec4 gd[1440]; };
shared uint lit1[72], near1[72], lit2[36], near2[36];
uniform ivec4 u_mode;      // the backlight level; 1 with a light plane; 1 with level 2; 1 with the cells
uniform int u_glow;
uniform float u_w1[5], u_w2[5];
uniform vec2 u_k;
vec3 ra(int i) { vec3 v = ga[i].rgb; return v; }   // (a member of a coherent buffer may not be an argument itself)
vec3 rb(int i) { vec3 v = gb[i].rgb; return v; }
vec3 rc(int i) { vec3 v = gc[i].rgb; return v; }
vec3 rd(int i) { vec3 v = gd[i].rgb; return v; }
vec3 rm(int i) { vec3 v = gm[i].rgb; return v; }
vec3 q8(vec3 s) { return floor(sqrt(s) * 255.0 + 0.5) * (1.0 / 255.0); }   // what a target of 8 bits keeps of sqrt(s)
vec3 em(int i, int l) { vec3 e = texelFetch(u_lut, ivec2(i, 128 + l), 0).rgb; return e * e; }
#define sync() memoryBarrierBuffer(); memoryBarrierShared(); barrier()
void main() {
  int x = int(gl_LocalInvocationID.x);
  if (x < 72) lit1[x] = 0u;
  if (x < 36) lit2[x] = 0u;
  sync();
  for (int y = 0; y < 72; ++y) {
    vec2 uv = (vec2(x, y) * 2.0 + 1.0) / vec2(160.0, 144.0);   // the corner the four cells share: 0 1, 1 1, 1 0, 0 0
    ivec4 i = min(ivec4(textureGather(u_idx, uv) * 255.0 + 0.5), 15), g = (ivec4(u_glow) >> i) & 1, l = ivec4(u_mode.x);
    bool glows = (g.x | g.y | g.z | g.w) != 0;
    if (u_mode.y != 0 && (glows || u_mode.w != 0)) { ivec4 q = ivec4(textureGather(u_lvl, uv) * 255.0 + 0.5); l = mix(q, l, greaterThan(q, ivec4(100))); }
    vec3 t = vec3(0.0);
    if (glows) {
      vec3 s = vec3(0.0);
      if (g.x != 0) s += em(i.x, l.x);
      if (g.y != 0) s += em(i.y, l.y);
      if (g.z != 0) s += em(i.z, l.z);
      if (g.w != 0) s += em(i.w, l.w);
      t = q8(0.25 * s);
      if (t.r + t.g + t.b > 0.0) { lit1[y] = 1u; lit2[y >> 1] = 1u; }
    }
    ga[y * 80 + x] = vec4(t * t, 0.0);
    if (u_mode.w != 0) {
      ivec2 c = ivec2(x, y) * 2;
      imageStore(o_cells, c + ivec2(0, 1), texelFetch(u_lut, ivec2(i.x, l.x), 0));
      imageStore(o_cells, c + ivec2(1, 1), texelFetch(u_lut, ivec2(i.y, l.y), 0));
      imageStore(o_cells, c + ivec2(1, 0), texelFetch(u_lut, ivec2(i.z, l.z), 0));
      imageStore(o_cells, c, texelFetch(u_lut, ivec2(i.w, l.w), 0));
    }
  }
  sync();
  if (x < 72) { uint n = 0u; for (int y = max(x - 4, 0); y <= min(x + 4, 71); ++y) n |= lit1[y]; near1[x] = n; }
  int l1 = max(x - 1, 0), l2 = max(x - 2, 0), l3 = max(x - 3, 0), l4 = max(x - 4, 0), r1 = min(x + 1, 79), r2 = min(x + 2, 79), r3 = min(x + 3, 79), r4 = min(x + 4, 79);
  for (int y = 0; y < 72; ++y) {
    int o = y * 80;
    vec3 t = vec3(0.0);
    if (lit1[y] != 0u) t = q8(u_w1[0] * ra(o + x) + u_w1[1] * (ra(o + r1) + ra(o + l1)) + u_w1[2] * (ra(o + r2) + ra(o + l2)) + u_w1[3] * (ra(o + r3) + ra(o + l3)) + u_w1[4] * (ra(o + r4) + ra(o + l4)));
    gb[o + x] = vec4(t * t, 0.0);
  }
  sync();
  if (x < 36) lit2[x] = near1[x * 2] | near1[x * 2 + 1];
  int end = 5680 + x;
  for (int y = 0; y < 72; ++y) {   // (a row no light reaches holds 0 from the first step)
    int i = y * 80 + x;
    if (near1[y] != 0u) ga[i] = vec4(q8(u_w1[0] * rb(i) + u_w1[1] * (rb(min(i + 80, end)) + rb(max(i - 80, x))) + u_w1[2] * (rb(min(i + 160, end)) + rb(max(i - 160, x)))
                                        + u_w1[3] * (rb(min(i + 240, end)) + rb(max(i - 240, x))) + u_w1[4] * (rb(min(i + 320, end)) + rb(max(i - 320, x)))), 0.0);
  }
  sync();
  if (u_mode.z != 0) {
    if (x < 36) { uint n = 0u; for (int y = max(x - 4, 0); y <= min(x + 4, 35); ++y) n |= lit2[y]; near2[x] = n; }
    int hx = x < 40 ? x : x - 40, h0 = x < 40 ? 0 : 18;   // two threads a column of the 40 x 36 targets, each half of its rows
    for (int y = h0; y < h0 + 18; ++y) {
      if (lit2[y] == 0u) continue;
      int i = y * 160 + hx * 2, o = y * 48 + 4;
      vec3 a = ra(i) + ra(i + 80), b = ra(i + 1) + ra(i + 81), t = 0.25 * (a + b);
      gm[o + hx] = vec4(t * t, 0.0);
      if (hx == 0) { t = 0.5 * a; for (int k = 1; k <= 4; ++k) gm[o - k] = vec4(t * t, 0.0); }
      if (hx == 39) { t = 0.5 * b; for (int k = 40; k <= 43; ++k) gm[o + k] = vec4(t * t, 0.0); }
    }
    sync();
    for (int y = h0; y < h0 + 18; ++y) {
      int i = y * 48 + 4 + hx;
      vec3 t = vec3(0.0);
      if (lit2[y] != 0u) t = q8(u_w2[0] * rm(i) + u_w2[1] * (rm(i + 1) + rm(i - 1)) + u_w2[2] * (rm(i + 2) + rm(i - 2)) + u_w2[3] * (rm(i + 3) + rm(i - 3)) + u_w2[4] * (rm(i + 4) + rm(i - 4)));
      gc[y * 40 + hx] = vec4(t * t, 0.0);
    }
    sync();
    int low = 1400 + hx;
    for (int y = h0; y < h0 + 18; ++y) {
      int i = y * 40 + hx;
      vec3 t = vec3(0.0);
      if (near2[y] != 0u) t = q8(u_w2[0] * rc(i) + u_w2[1] * (rc(min(i + 40, low)) + rc(max(i - 40, hx))) + u_w2[2] * (rc(min(i + 80, low)) + rc(max(i - 80, hx)))
                                 + u_w2[3] * (rc(min(i + 120, low)) + rc(max(i - 120, hx))) + u_w2[4] * (rc(min(i + 160, low)) + rc(max(i - 160, hx))));
      gd[i] = vec4(t, 0.0);
    }
    sync();
  }
  int x0 = max((x - 1) >> 1, 0), x1 = min((x + 1) >> 1, 39);   // level 2 stretched to 80 x 72 as LINEAR does: 3/4 and 1/4
  float fx = (x & 1) == 0 ? 0.75 : 0.25;
  for (int y = 0; y < 72; ++y) {
    vec3 s = vec3(0.0);
    if (near1[y] != 0u) { vec3 t = ra(y * 80 + x); s = u_k.x * t * t; }
    int y0 = max((y - 1) >> 1, 0), y1 = min((y + 1) >> 1, 35);
    if (u_mode.z != 0 && (near2[y0] | near2[y1]) != 0u) {
      y0 *= 40; y1 *= 40;
      vec3 d = mix(mix(rd(y0 + x0), rd(y0 + x1), fx), mix(rd(y1 + x0), rd(y1 + x1), fx), (y & 1) == 0 ? 0.75 : 0.25);
      s += u_k.y * d * d;
    }
    imageStore(o_halo, ivec2(x, y), vec4(sqrt(s), 1.0));
  }
}
)";
const char kBlitFSBody[] = "uniform sampler2D u_tex; varying vec2 v; void main() { gl_FragColor = texture2D(u_tex, v); }";
}  // namespace

bool DisplayGl::compile(unsigned type, const std::string& src, unsigned& out, std::string& err) {
  const unsigned s = g_.CreateShader(type);
  const GLchar* p = src.c_str();
  g_.ShaderSource(s, 1, &p, nullptr);
  g_.CompileShader(s);
  GLint ok = 0;
  g_.GetShaderiv(s, COMPILE_STATUS, &ok);
  if (!ok) {
    GLchar log[1024] = {};
    g_.GetShaderInfoLog(s, (GLsizei)sizeof log - 1, nullptr, log);
    err = std::string(type == VERTEX_SHADER ? "vertex" : type == COMPUTE_SHADER ? "compute" : "fragment") + " shader: " + log;
    g_.DeleteShader(s);
    return false;
  }
  out = s;
  return true;
}

ProgramCache::Key DisplayGl::cache_key(const std::string& vs, const std::string& fs) const {
  auto str = [&](unsigned name) { const GLubyte* v = g_.GetString(name); return std::string(v ? (const char*)v : ""); };
  if (!driver_id_.empty()) return ProgramCache::KeyBuilder().add("display").add(vs).add(fs).add(driver_id_).done();
  return ProgramCache::KeyBuilder().add("display").add(vs).add(fs).add(str(VERSION)).add(str(RENDERER)).add(str(VENDOR))
      .add(str(SHADING_LANGUAGE_VERSION)).done();
}

// What the saved file must say it was made by: the driver's name (the same words as the key, inside the checked part of the file).
std::string DisplayGl::driver_tag() const {
  auto str = [&](unsigned name) { const GLubyte* v = g_.GetString(name); return std::string(v ? (const char*)v : ""); };
  if (!driver_id_.empty()) return driver_id_;
  return str(VERSION) + "|" + str(RENDERER) + "|" + str(VENDOR) + "|" + str(SHADING_LANGUAGE_VERSION);
}

// A format number the driver itself lists for its program binaries (a saved file with another number is not handed to it).
bool DisplayGl::binary_format_ok(uint32_t format) const {
  GLint n = 0;
  g_.GetIntegerv(NUM_PROGRAM_BINARY_FORMATS, &n);
  if (n <= 0 || n > 64) { g_.GetError(); return false; }
  std::vector<GLint> f((size_t)n, 0);
  g_.GetIntegerv(PROGRAM_BINARY_FORMATS, f.data());
  g_.GetError();
  for (GLint v : f) if ((uint32_t)v == format) return true;
  return false;
}

// One program: from a saved binary when the cache has one that fits and the driver takes it, else compiled and linked (and then saved).
// (vs empty: fs is a compute shader)
bool DisplayGl::link_cached(const std::string& vs, const std::string& fs, unsigned& id, std::string& err, const char* what) {
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  auto ms = [&]() { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); };
  const bool save = cache_.enabled();
  ProgramCache::Key key;
  if (save) {
    key = cache_key(vs, fs);
    uint32_t format = 0;
    std::vector<uint8_t> bin;
    if (on_card([&] { return cache_.load(key, driver_tag(), format, bin); }) && binary_format_ok(format)) {
      const unsigned p = g_.CreateProgram();
      g_.GetError();
      g_.ProgramBinary(p, format, bin.data(), (GLsizei)bin.size());
      GLint ok = 0;
      g_.GetProgramiv(p, LINK_STATUS, &ok);
      if (ok && g_.GetError() == NO_ERROR_) {
        id = p;
        ++cstats_.loaded;
        cstats_.load_ms += ms();
        return true;
      }
      g_.GetError();
      g_.DeleteProgram(p);
      ++cstats_.refused;   // the driver would not take it: built again below
    }
  }
  const auto t1 = Clock::now();
  unsigned v = 0, f = 0;
  if (!vs.empty() && !compile(VERTEX_SHADER, vs, v, err)) { err = std::string(what) + ": " + err; return false; }
  if (!compile(vs.empty() ? COMPUTE_SHADER : FRAGMENT_SHADER, fs, f, err)) { if (v) g_.DeleteShader(v); err = std::string(what) + ": " + err; return false; }
  const unsigned p = g_.CreateProgram();
  if (v) g_.AttachShader(p, v);
  g_.AttachShader(p, f);
  g_.BindAttribLocation(p, 0, "a_pos");
  g_.BindAttribLocation(p, 1, "a_loc");
  if (save) g_.ProgramParameteri(p, PROGRAM_BINARY_RETRIEVABLE_HINT, 1);
  g_.LinkProgram(p);
  if (v) g_.DeleteShader(v);
  g_.DeleteShader(f);
  GLint ok = 0;
  g_.GetProgramiv(p, LINK_STATUS, &ok);
  if (!ok) {
    GLchar log[1024] = {};
    g_.GetProgramInfoLog(p, (GLsizei)sizeof log - 1, nullptr, log);
    err = std::string(what) + ": link: " + log;
    g_.DeleteProgram(p);
    return false;
  }
  if (save) {
    ++cstats_.built;
    cstats_.build_ms += std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
    GLint len = 0;
    g_.GetProgramiv(p, PROGRAM_BINARY_LENGTH, &len);
    if (len > 0 && g_.GetError() == NO_ERROR_) {
      std::vector<uint8_t> bin((size_t)len);
      GLsizei got = 0;
      GLenum format = 0;
      g_.GetProgramBinary(p, len, &got, &format, bin.data());
      if (got > 0 && g_.GetError() == NO_ERROR_ && on_card([&] { return cache_.store(key, driver_tag(), (uint32_t)format, bin.data(), (size_t)got); })) ++cstats_.stored;
    }
    g_.GetError();
  }
  id = p;
  return true;
}

bool DisplayGl::make_prog(const char* what, const std::string& vs, const std::string& fs, Prog& p, std::string& err) {
  unsigned id = 0;
  if (in_step_) step(what);   // (each program is a step of its own for the watch)
  if (!link_cached(vs, fs, id, err, what)) return false;
  p.id = id;
  return true;
}

unsigned DisplayGl::make_tex(int w, int h, unsigned fmt, unsigned filter, const void* data) {
  unsigned t = 0;
  g_.ActiveTexture(TEXTURE0);
  g_.GenTextures(1, &t);
  g_.BindTexture(TEXTURE_2D, t);
  // every texture here is non-power-of-two: CLAMP_TO_EDGE on S and T and a non-mipmap filter are what GLES2 requires to sample it
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)filter);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)filter);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  g_.tex_image(TEXTURE_2D, 0, (GLint)fmt, w, h, 0, fmt, UNSIGNED_BYTE, data);
  return t;
}

void DisplayGl::make_target(Target& t, int w, int h, unsigned filter) {
  t.w = w;
  t.h = h;
  t.tex = make_tex(w, h, RGBA, filter, nullptr);
  g_.GenFramebuffers(1, &t.fbo);
  g_.bind_fbo(FRAMEBUFFER, t.fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, t.tex, 0);
  t.ok = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.bind_fbo(FRAMEBUFFER, 0);
}

void DisplayGl::bind(int unit, unsigned tex) {
  g_.ActiveTexture(TEXTURE0 + (unsigned)unit);
  g_.BindTexture(TEXTURE_2D, tex);
}

// display.js into(): every pass overwrites its whole target, so the clear changes no output; it tells a tile-based GPU (Mali) not
// to load the target's old contents.
void DisplayGl::into(unsigned fbo, int w, int h) {
  g_.bind_fbo(FRAMEBUFFER, fbo);
  g_.Viewport(0, 0, w, h);
  g_.Clear(COLOR_BUFFER_BIT);
}

void DisplayGl::bind_vertices() {
  g_.BindBuffer(ARRAY_BUFFER, verts_);
  g_.EnableVertexAttribArray(0);
  g_.EnableVertexAttribArray(1);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 16, nullptr);
  g_.VertexAttribPointer(1, 2, FLOAT, FALSE_, 16, reinterpret_cast<const void*>(8));
}

void DisplayGl::set_halo_compute(bool on) {
  halo_cs_ = on;
  if (on && ready_) make_halo_compute(true);
  way_why_ = on ? "asked for" : "";
}

// Compute shaders are there, and groups of 80: nothing is made or built here.
bool DisplayGl::can_dispatch() {
  const char* v = std::strstr(info_.version.c_str(), "OpenGL ES 3.");
  if (!info_.bloom_ok || !g_.can_compute() || !g_.Uniform1fv || !g_.Uniform4iv || !v || v[12] < '1' || v[12] > '9') return false;
  g_.GetError();
  GLint most = 0;
  g_.GetIntegerv(MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &most);
  return most >= 80;
}

// The halo's compute program, its buffer and its textures, made once and (with `compare`) held against the passes. False: this context cannot, and the passes draw the halo for good.
bool DisplayGl::make_halo_compute(bool compare) {
  if (cs_state_ != 0) return cs_state_ > 0;
  cs_state_ = -1;
  if (!can_dispatch()) return false;
  cs_state_ = -2;            // from here on the context could: what stops the dispatch now is a fault, not a lack
  cs_apart_ = -1;
  std::string e;
  if (!make_prog("halo in one dispatch", std::string(), kHaloCS, cs_p_, e)) { std::fprintf(stderr, "display: %s\n", e.c_str()); g_.GetError(); return false; }
  cs_mode_ = g_.GetUniformLocation(cs_p_.id, "u_mode");
  cs_glow_ = g_.GetUniformLocation(cs_p_.id, "u_glow");
  cs_w1_ = g_.GetUniformLocation(cs_p_.id, "u_w1");
  cs_w2_ = g_.GetUniformLocation(cs_p_.id, "u_w2");
  cs_p_.u_k = g_.GetUniformLocation(cs_p_.id, "u_k");
  g_.GenBuffers(1, &cs_buf_);
  g_.BindBuffer(SHADER_STORAGE_BUFFER, cs_buf_);
  g_.BufferData(SHADER_STORAGE_BUFFER, (5760 * 2 + 1728 + 1440 * 2) * 16, nullptr, DYNAMIC_COPY);
  auto image = [&](int w, int h, unsigned filter) {   // (an image a shader stores into must be of a fixed format: glTexStorage2D)
    unsigned t = 0;
    g_.ActiveTexture(TEXTURE0);
    g_.GenTextures(1, &t);
    g_.BindTexture(TEXTURE_2D, t);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)filter);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)filter);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.TexStorage(TEXTURE_2D, 1, RGBA8, w, h);
    return t;
  };
  for (int i = 0; i < 2; ++i) {
    cs_halo_[i] = image(80, 72, LINEAR);
    cs_cells_[i] = image(kW, kH, NEAREST);
  }
  if (g_.GetError() != NO_ERROR_) return false;
  if (compare) {
    const int off = halo_compute_off();
    cs_apart_ = off;
    if (off > 4) { std::fprintf(stderr, "display: the halo in one dispatch is not the passes' on this chip (%d of 255 apart): the passes draw it\n", off); return false; }
  }
  cs_state_ = 1;
  return true;
}

// One made-up picture (every colour and level, a dark band across the middle) with a made-up table, for the comparison and the timing at the start; f gets its plan. The look's own table is
// put back after it.
void DisplayGl::made_up_picture(const std::function<void(const PassPlan&)>& f) {
  const std::vector<uint8_t> look = lut_;
  const int mask = glow_mask_;
  std::vector<uint8_t> idx((size_t)kW * kH), lvl(idx.size());
  uint32_t r = 1;
  auto next = [&]() { r = r * 1664525u + 1013904223u; return r >> 16; };
  for (size_t i = 0; i < idx.size(); ++i) { const size_t y = i / kW; idx[i] = (uint8_t)(y >= 40 && y < 110 ? next() % 8 : next() % 16); lvl[i] = (uint8_t)(next() % 3 == 0 ? 255 : next() % 101); }
  for (size_t i = 0; i < lut_.size(); ++i) lut_[i] = (uint8_t)((i / 4 & 15) < 8 && i >= 128 * 16 * 4 ? 0 : next());   // colours 0 to 7 give off no light
  glow_mask_ = 0xff00;
  send_plane(idx_, kTexUnitIdx, idx.data());
  send_plane(lvl_, kTexUnitLvl, lvl.data());
  bind(kTexUnitLut, t_lut_);
  g_.tex_sub(TEXTURE_2D, 0, 0, 0, 16, 256, RGBA, UNSIGNED_BYTE, lut_.data());
  const PresetDef& P = kPresets[kPresetCount - 1];   // the strongest halo
  upload_table(P);
  DrawState st;
  st.level = 70; st.plane = true; st.s = 1; st.fx = true;
  f(plan_passes(st, P, 0, true));
  if (have_look_) upload_table(P_);
  cells_src_ = halo_src_ = 0;
  lut_ = look;
  glow_mask_ = mask;
  bind(kTexUnitIdx, t_lut_);
  g_.tex_sub(TEXTURE_2D, 0, 0, 0, 16, 256, RGBA, UNSIGNED_BYTE, lut_.data());
}

// How far the dispatch is from the passes on this very chip and driver, for the made-up picture, 256 after a GL error. Some small read-backs: no other driver than the one handheld's
// could be tried, and a wrong halo has nothing else that would notice it.
int DisplayGl::halo_compute_off() {
  std::vector<uint8_t> a, b, c, d;
  bool ok = false;
  made_up_picture([&](const PassPlan& pl) {
    small_passes(pl, idx_.now(), lvl_.now());
    ok = read_pixels(down_.fbo, 0, 0, 80, 72, a) && read_pixels(first_.fbo, 0, 0, kW, kH, c);
    unsigned fbo = 0;
    g_.GenFramebuffers(1, &fbo);
    auto read = [&](unsigned tex, int w, int h, std::vector<uint8_t>& to) {
      g_.bind_fbo(FRAMEBUFFER, fbo);
      g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, tex, 0);
      return read_pixels(fbo, 0, 0, w, h, to);
    };
    halo_compute(pl, idx_.now(), lvl_.now(), true);
    ok = ok && read(cs_halo_[cs_at_], 80, 72, b) && read(cs_cells_[cs_at_], kW, kH, d);
    g_.bind_fbo(FRAMEBUFFER, 0);
    g_.DeleteFramebuffers(1, &fbo);
    ok = g_.GetError() == NO_ERROR_ && ok;
  });
  if (!ok) return 256;
  int worst = c == d ? 0 : 255;   // (the cells are copied out of the table: equal or wrong)
  for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs((int)a[i] - (int)b[i]));
  return worst;
}

// This thread's own processor time in ms (0 where the system does not say).
static double thread_cpu_ms() {
#if defined(CLOCK_THREAD_CPUTIME_ID) && !defined(_WIN32)
  timespec t;
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0) return double(t.tv_sec) * 1e3 + double(t.tv_nsec) * 1e-6;
#endif
  return 0;
}

// The median cost of one picture each way: each picture is waited for (one pixel is read back), the two ways take turns and the first two of each do not count (a driver puts its
// programs together when they are first used).
void DisplayGl::time_halo_ways(WayCost& passes, WayCost& dispatch) {
  auto wall = [&]() { return halo_clock_ ? halo_clock_(false) : std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  auto cpu = [&]() { return halo_clock_ ? halo_clock_(true) : thread_cpu_ms(); };
  std::vector<double> took[2], worked[2];
  made_up_picture([&](const PassPlan& pl) {
    unsigned fbo = 0;
    std::vector<uint8_t> px;
    g_.GenFramebuffers(1, &fbo);
    for (int i = 0; i < 2 * 10; ++i) {
      const int way = (i ^ (i >> 1)) & 1;   // passes, dispatch, dispatch, passes, ...
      const double t0 = wall(), c0 = cpu();
      if (way == 0) {
        small_passes(pl, idx_.now(), lvl_.now());
        read_pixels(down_.fbo, 0, 0, 1, 1, px);
      } else {
        halo_compute(pl, idx_.now(), lvl_.now(), true);
        g_.bind_fbo(FRAMEBUFFER, fbo);
        g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, cs_halo_[cs_at_], 0);
        read_pixels(fbo, 0, 0, 1, 1, px);
      }
      if (i >= 4) { took[way].push_back(wall() - t0); worked[way].push_back(cpu() - c0); }
    }
    g_.bind_fbo(FRAMEBUFFER, 0);
    g_.DeleteFramebuffers(1, &fbo);
  });
  auto median = [](std::vector<double>& v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
  passes = {median(took[0]), median(worked[0])};
  dispatch = {median(took[1]), median(worked[1])};
}

// The whole way once, before a start that has never drawn a game by it says that it is ready: the made-up picture, and the window with and without a halo, into a texture, and waited for. What
// hangs in it hangs while nothing was shown yet, so that the watch can start the program again. False: a GL error.
bool DisplayGl::first_picture() {
  bool good = false;
  made_up_picture([&](const PassPlan& pl) {
    step("the first picture of this way");
    passes(pl, idx_.now(), lvl_.now());
    Target t;
    make_target(t, kW, kH, NEAREST);
    std::vector<uint8_t> px;
    good = true;
    for (const bool halo : {true, false}) {
      if (!halo) last_.bloom = last_.wide = false;
      bind_vertices();
      into(t.fbo, t.w, t.h);
      draw_window();
      good = read_pixels(t.fbo, 0, 0, 1, 1, px) && good;
    }
    free_target(t);
    g_.bind_fbo(FRAMEBUFFER, 0);
    last_ = PassPlan();
    drawn_ = false;
  });
  return good;
}

// How far the three passes are from the seven on this very chip and driver, for the made-up picture: 256 after a GL error of the three, -1 when the seven cannot be had. From `compare` on what goes
// wrong is the seven's.
int DisplayGl::three_off(std::string& err) {
  std::vector<uint8_t> a, b, c, d;
  int off = 256;
  made_up_picture([&](const PassPlan& pl) {
    step("the picture of the three passes, for the comparison");
    small_passes(pl, idx_.now(), lvl_.now());
    if (!read_pixels(down_.fbo, 0, 0, 80, 72, a) || !read_pixels(first_.fbo, 0, 0, kW, kH, c)) return;
    off = -1;
    if (!on_card([&] { return keeper_.comparing(); })) return;
    step("the seven passes, for the comparison");
    Seven s;
    if (build_seven(s, err) && seven_targets(s)) {
      step("the picture of the seven passes, for the comparison");
      seven_passes(s, pl, idx_.now(), lvl_.now(), true);
      if (read_pixels(s.t_halo.fbo, 0, 0, 80, 72, b) && read_pixels(s.t_cells.fbo, 0, 0, kW, kH, d)) {
        off = c == d ? 0 : 255;
        for (size_t i = 0; i < a.size(); ++i) off = std::max(off, std::abs((int)a[i] - (int)b[i]));
      }
    }
    free_seven(s);
    g_.bind_fbo(FRAMEBUFFER, 0);
    g_.GetError();
  });
  return off;
}

// The programs and targets of this start's way, by the wish (display_gl.hpp) and, on a chip that learns, by the note (display_way.hpp). Each stage is noted before it is touched. A program
// the driver refuses costs nothing: the next surer way is taken in this same start. False: no way is left, or the flat picture is this driver's way.
bool DisplayGl::find_way(std::string& err) {
  counts_ = false;
  halo_cs_ = halo_cs_ || (wish_.mode == WayWish::Pinned && wish_.most == Way::Dispatch);
  way_why_.clear();
  if (wish_.mode != WayWish::Learn) {
    way_ = surer(wish_.most, Way::Three);
    if (way_ == Way::Flat) { err = "the flat picture was asked for"; return false; }
    if (!build_way(way_, err) || !make_things(err)) { free_all(); return false; }
    if (wish_.mode == WayWish::Pinned) {
      if (halo_cs_) make_halo_compute(true);
      way_why_ = wish_.why;
      return true;
    }
    if (!can_dispatch()) { way_why_ = "no compute shaders"; return true; }
    const WayNote n = keeper_.open(wish_.dir, wish_.device, driver_tag(), "known\n" + way_texts());   // (a note of its own: what a trial found here is the trial's)
    const bool told = !keeper_.fresh() && int(n.way) >= int(Way::Three) && (n.good & bit(n.way));
    halo_cs_ = told ? n.way == Way::Dispatch && make_halo_compute(false) : make_halo_compute(true);
    way_why_ = told ? n.why : (halo_cs_ ? "known, " : "") + apart();
    if (!told) on_card([&] { keeper_.record(halo_cs_ ? Way::Dispatch : Way::Three, way_why_); return 0; });
    return true;
  }
  halo_cs_ = false;
  WayNote n = on_card([&] { return lost_ ? keeper_.now() : keeper_.open(wish_.dir, wish_.device, driver_tag(), way_texts(), wish_.build, wish_.anew); });
  n.fails = std::max(n.fails, wish_.fails);
  if (keeper_.others()) leave_trial();
  if (int(n.way) > int(wish_.most)) { n.way = wish_.most; n.why = std::string("the start before this one hung above the way ") + way_name(wish_.most); }
  if (keeper_.others() && !(n.good & bit(n.way))) { n.way = Way::Seven; n.why = "another program is at it with the same folder: nothing is tried"; }
  auto good = [&](Way w) { return (n.good & bit(w)) != 0; };
  auto add = [](const std::string& a, const std::string& b) { return a.empty() ? b : b.empty() ? a : a + "; " + b; };
  auto noted = [&](Way risk) { return on_card([&] { return keeper_.begin(n, risk); }) || (good(n.way) && (keeper_.others() || lost_)); };   // (what is known to be good needs no note to be used)
  auto fault = [&](const std::string& words) { std::fprintf(stderr, "display: %s\n", words.c_str()); n = on_card([&] { return keeper_.fault(WayNote::Refused, words); }); };
  std::string seen;   // what the comparisons and clocks of this start say
  for (;;) {
    way_ = surer(n.way, Way::Three);
    way_why_ = n.why;
    if (way_ == Way::Flat) { on_card([&] { keeper_.flat(); return 0; }); err = "none of the display's programs is used on this driver: " + n.why; return false; }
    // The dispatch stands on the three passes: where it is new here, they are at risk first. Where both have drawn before, one word is enough.
    if (!noted(good(n.way) ? n.way : way_) && int(n.way) > int(Way::Seven)) { n.way = Way::Seven; n.why = "no place for a note, and nothing is tried without one"; leave_trial(); continue; }
    std::string e;
    if (!build_way(way_, e) || !make_things(e)) {
      free_all();
      const bool last = way_ == Way::Seven;
      fault(e);
      if (last) { err = e; return false; }
      continue;
    }
    // The whole way once before anything is shown: where it is new, and after a failure, so that a driver that has given up is found out while the program can still start again by itself.
    const bool seen_here = (n.held & bit(way_)) || lost_ || keeper_.others();
    if ((!seen_here || (n.fails > 0 && !lost_ && !keeper_.others())) && !first_picture() && way_ == Way::Three) { free_all(); fault("a GL error in its first picture"); continue; }
    if (way_ == Way::Seven) n.held |= bit(Way::Seven);
    if (way_ == Way::Three && !seen_here) {   // nobody has seen these passes here
      const int off = three_off(e);
      if (off > kThreeOff) {
        free_all();
        n.way = n.top = Way::Seven;
        n.why = off > 255 ? std::string("the three passes end in a GL error") : "the three passes are " + std::to_string(off) + " of 255 from the seven";
        continue;
      }
      seen = off < 0 ? "three not compared, the seven cannot be had" : "three passes " + std::to_string(off) + " of 255 from the seven";
      n.held |= bit(Way::Three);
      if (n.way == Way::Three) noted(Way::Three);
    }
    break;
  }
  while (n.way == Way::Dispatch) {   // (once more when a dispatch that was good is refused, for that is forgiven once)
    auto stay = [&](const std::string& words) { n.way = n.top = Way::Three; n.why = add(words, seen); };   // a decision, no fault: it is not tried again
    if (!can_dispatch()) { stay("no compute shaders"); break; }
    if (!good(Way::Dispatch) && !noted(Way::Dispatch)) { n.way = Way::Three; n.why = add("no place for a note, and nothing is tried without one", seen); break; }
    step("the halo in one dispatch");
    const bool held = (n.held & bit(Way::Dispatch)) || good(Way::Dispatch) || lost_;
    cs_state_ = 0;
    halo_cs_ = make_halo_compute(!held || (n.fails > 0 && !lost_ && !keeper_.others()));
    if (!halo_cs_) {
      if (cs_apart_ >= 0) { stay("the dispatch: " + apart()); break; }
      fault("the dispatch: not built");
      n.why = add(n.why, seen);
      continue;
    }
    if (!held) {
      step("the clocks of the dispatch and the passes");
      WayCost p, d;
      time_halo_ways(p, d);
      halo_cs_ = clearly_cheaper(p, d) && g_.GetError() == NO_ERROR_;
      char t[128];
      std::snprintf(t, sizeof t, "dispatch %d of 255 from the passes, %.2f ms (%.2f at work), the passes %.2f ms (%.2f)", cs_apart_, d.wall_ms, d.cpu_ms, p.wall_ms, p.cpu_ms);
      if (!halo_cs_) { stay(t); break; }
      n.held |= bit(Way::Dispatch);
      n.why = add(t, seen);
    }
    break;
  }
  if (n.why.empty()) n.why = seen;
  way_why_ = n.why;
  on_card([&] { keeper_.ready(n); return 0; });
  counts_ = !keeper_.others();
  return true;
}

// What the note's answer is good for: every text that can hang a driver.
std::string DisplayGl::way_texts() {
  std::string t = kHaloCS;
  for (const char* p : {glsl::kVS, glsl::kFS_FIRST, glsl::kFS_ACROSS, glsl::kFS_DOWN, glsl::kVS_WIN, glsl::kFS_WIN, glsl::kFS_FLAT, kBlitVS, kBlitFSBody}) { t += '\n'; t += p; }
  return t;
}

std::string DisplayGl::apart() const { return cs_apart_ < 0 ? std::string("not built") : cs_apart_ > 255 ? std::string("a GL error") : std::to_string(cs_apart_) + " of 255 from the passes"; }

void DisplayGl::shown() {
  if (!fresh_picture_) return;
  fresh_picture_ = false;
  if (!counts_) { if (step_) keeper_.picture(); return; }   // (whoever watches has to know that a game is on the screen, whether its pictures count or not)
  if (keeper_.in_hand()) {   // a swap may come back before the chip has drawn what it swaps: one pixel is asked for, which waits
    Step s(*this, "the first picture");
    std::vector<uint8_t> px;
    read_pixels(0, 0, 0, 1, 1, px);
  }
  keeper_.shown(last_.bloom, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
  if (keeper_.settled()) counts_ = false;
}

void DisplayGl::context_lost() {
  if (ready_ && wish_.mode == WayWish::Learn && ++losses_ >= 2) {
    losses_ = 0;
    keeper_.fault(WayNote::Lost, "the second time after " + std::to_string(pictures_) + " pictures");
  }
  lost_ = true;
  drop();
}

void DisplayGl::drop() {
  if (g_.complete()) free_all();
  ready_ = false;
}

// One plane of a picture in memory (the colours, or the light), a byte a cell: the rows from the first to the last that are not what this copy holds, in one call, and no call when it
// holds them all. The Mali's driver takes 0.1 ms of the processor for the call, however little is sent, and as much again for a whole plane's cells. Two copies take turns: a row
// is not written into what the chip may still read.
void DisplayGl::send_plane(Plane& p, int unit, const uint8_t* rows) {
  for (int y = 0; y < kH; ++y) {
    const size_t at = size_t(y) * kW;
    if (std::memcmp(p.have.data() + at, rows + at, kW) == 0) continue;
    std::memcpy(p.have.data() + at, rows + at, kW);
    for (Owed& o : p.owed) { o.first = std::min(o.first, y); o.last = std::max(o.last, y); }
  }
  p.at ^= 1;
  bind(unit, p.now());
  Owed& o = p.owed[p.at];
  if (o.last >= o.first) g_.tex_sub(TEXTURE_2D, 0, 0, o.first, kW, o.last - o.first + 1, LUMINANCE, UNSIGNED_BYTE, p.have.data() + size_t(o.first) * kW);
  o = Owed();
}

// The halo in one dispatch, and with `cells` the cells too, into the next of two pairs of textures.
void DisplayGl::halo_compute(const PassPlan& pl, unsigned idx, unsigned lvl, bool cells) {
  cs_at_ ^= 1;
  g_.UseProgram(cs_p_.id);
  bind(kTexUnitIdx, idx);
  bind(kTexUnitLut, t_lut_);
  bind(kTexUnitLvl, lvl);
  const GLint mode[4] = {(GLint)pl.u_level, pl.u_plane > 0.5 ? 1 : 0, pl.wide ? 1 : 0, cells ? 1 : 0};
  if (!cs_p_.stands(cs_mode_, mode, sizeof mode)) g_.Uniform4iv(cs_mode_, 1, mode);
  set_i(cs_p_, cs_glow_, glow_mask_);
  float w[2][5] = {};
  for (int l = 0; l < (pl.wide ? 2 : 1); ++l) {
    for (int i = 0; i < 5; ++i) w[l][i] = (float)(l ? pl.w2 : pl.w1)[i];
  }
  if (cs_fault_) w[0][0] *= 0.8f;
  if (!cs_p_.stands(cs_w1_, w[0], sizeof w[0])) g_.Uniform1fv(cs_w1_, 5, w[0]);
  if (!cs_p_.stands(cs_w2_, w[1], sizeof w[1])) g_.Uniform1fv(cs_w2_, 5, w[1]);
  const double k = pl.u_k1 + pl.u_k2;
  set_f(cs_p_, cs_p_.u_k, {(float)(pl.u_k1 / k), (float)(pl.u_k2 / k)});
  g_.BindBase(SHADER_STORAGE_BUFFER, 0, cs_buf_);
  g_.BindImage(0, cs_halo_[cs_at_], 0, FALSE_, 0, WRITE_ONLY, RGBA8);
  g_.BindImage(1, cs_cells_[cs_at_], 0, FALSE_, 0, WRITE_ONLY, RGBA8);
  g_.dispatch(1, 1, 1);
  g_.MemBarrier(TEXTURE_FETCH_BARRIER_BIT);
  halo_src_ = cs_halo_[cs_at_];
  if (cells) cells_src_ = cs_cells_[cs_at_];
}

bool DisplayGl::init(const Gles2& gl, std::string& err) {
  err.clear();
  if (ready_) destroy();
  g_ = gl;
  if (!g_.complete()) { err = "the GL function table is incomplete"; return false; }
  Step all(*this, "the driver's first answers");
  g_.GetError();   // drop whatever the frontend left behind
  cstats_ = CacheStats();
  cache_.set_dir(g_.can_save_programs() ? want_cache_dir_ : std::string());
  if (cache_.enabled()) {
    GLint nfmt = 0;
    g_.GetIntegerv(NUM_PROGRAM_BINARY_FORMATS, &nfmt);
    if (nfmt <= 0) cache_.set_dir(std::string());
    g_.GetError();
  }
  const GLubyte* r = g_.GetString(RENDERER);
  const GLubyte* v = g_.GetString(VERSION);
  info_ = Info();
  info_.renderer = r ? (const char*)r : "";
  info_.version = v ? (const char*)v : "";
  GLint mt = 0, range[2] = {0, 0}, prec = 0;
  g_.GetIntegerv(MAX_TEXTURE_SIZE, &mt);
  g_.GetShaderPrecisionFormat(FRAGMENT_SHADER, HIGH_FLOAT, range, &prec);
  info_.max_tex = mt;
  info_.highp = prec != 0;
  if (mt < kW || mt < kH) { err = "GL_MAX_TEXTURE_SIZE is " + std::to_string(mt); return false; }

  // state a 2D blit pipeline never wants
  for (GLenum cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  g_.ClearColor(0, 0, 0, 1);

  lut_.assign(kLutBytes, 0);
  if (!find_way(err)) return false;
  if (have_look_) { upload_lut(nullptr); upload_table(P_); }
  info_.init_gl_error = g_.GetError();
  lost_ = false;
  fresh_picture_ = false;
  pictures_ = 0;
  return true;
}

// The programs of a way, and their uniform locations, looked up once.
bool DisplayGl::build_way(Way w, std::string& err) {
  const std::string vs = glsl::kVS, win = w == Way::Seven ? glsl_seven::kVS_WIN : glsl::kVS_WIN;
  const bool ok = (w == Way::Seven ? build_seven(seven_, err)
                                   : make_prog("first", vs, glsl::kFS_FIRST, first_p_, err) && make_prog("across", vs, glsl::kFS_ACROSS, across_p_, err) && make_prog("down", vs, glsl::kFS_DOWN, down_p_, err)) &&
                  make_prog("window", win, glsl::kFS_WIN, win_, err) && make_prog("window without halo", win, glsl::kFS_FLAT, flat_, err) &&
                  make_prog("blit", kBlitVS, std::string(glsl::kHEAD) + kBlitFSBody, blit_, err);
  if (!ok) return false;
  auto U = [&](const Prog& p, const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  if (w != Way::Seven) {
    first_p_.u_idx = U(first_p_, "u_idx"); first_p_.u_lut = U(first_p_, "u_lut"); first_p_.u_lvl = U(first_p_, "u_lvl");
    first_p_.u_level = U(first_p_, "u_level"); first_p_.u_plane = U(first_p_, "u_plane");
    for (Prog* p : {&across_p_, &down_p_}) { p->u_src = U(*p, "u_src"); p->u_tab = U(*p, "u_tab"); p->u_w0 = U(*p, "u_w0"); p->u_w = U(*p, "u_w"); }
    down_p_.u_k = U(down_p_, "u_k");
  }
  for (Prog* p : {&win_, &flat_}) { p->u_cells = U(*p, "u_cells"); p->u_wide = U(*p, "u_wide"); p->u_v = U(*p, "u_v"); p->u_gap = U(*p, "u_gap"); }   // (the seven's window has no u_wide: -1, which GL ignores)
  win_.u_halo = U(win_, "u_halo");
  blit_.u_tex = U(blit_, "u_tex"); blit_.u_xf = U(blit_, "u_xf");
  return true;
}

// The vertex buffer, the textures and the targets of the way that is built; then it can draw (ready_).
bool DisplayGl::make_things(std::string& err) {
  if (in_step_) step("the display's textures");
  const std::vector<float> vtx = vertices();
  n_verts_ = (int)(vtx.size() / 4);
  g_.GenBuffers(1, &verts_);
  g_.BindBuffer(ARRAY_BUFFER, verts_);
  g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)(vtx.size() * sizeof(float)), vtx.data(), STATIC_DRAW);
  bind_vertices();
  for (Plane* p : {&idx_, &lvl_}) {
    for (int i = 0; i < 2; ++i) { p->tex[i] = make_tex(kW, kH, LUMINANCE, NEAREST, nullptr); p->owed[i].first = 0; p->owed[i].last = kH - 1; }
    p->have.assign((size_t)kW * kH, 0);
  }
  t_lut_ = make_tex(16, 256, RGBA, NEAREST, nullptr);
  if (way_ == Way::Seven) {
    if (!seven_targets(seven_)) { err = "the 160x144 framebuffer is incomplete"; return false; }
    const Seven& s = seven_;
    info_.bloom_ok = s.a.ok && s.b.ok && s.c.ok && s.d.ok && s.t_halo.ok;   // incomplete: no bloom
  } else {
    make_target(first_, 240, kH, NEAREST);
    make_target(across_, 120, 72, LINEAR);
    make_target(down_, 120, 72, LINEAR);
    info_.bloom_ok = across_.ok && down_.ok;
    if (!first_.ok) { err = "the 240x144 framebuffer is incomplete"; return false; }
    t_tab_ = make_tex(kHaloTableW, kHaloTableH, RGBA, NEAREST, nullptr);
  }
  tab_sig_[0] = tab_sig_[1] = -1;
  ready_ = true;
  return true;
}

// ---- the seven passes (display_seven.inc), as display.js drew them until the end of 2026: P0 the cells, P1 the emission, P2 to P5 the blurs of both levels, P6 the halo, P7 the window ----
bool DisplayGl::build_seven(Seven& s, std::string& err) {
  const std::string vs = glsl::kVS;
  if (!make_prog("cells", vs, glsl_seven::kFS_CELLS, s.cells, err) || !make_prog("emission", vs, glsl_seven::kFS_EMIT, s.emit, err) ||
      !make_prog("blur", vs, glsl_seven::kFS_BLUR, s.blur, err) || !make_prog("halo", vs, glsl_seven::kFS_HALO, s.halo, err)) return false;
  auto U = [&](const Prog& p, const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  for (Prog* p : {&s.cells, &s.emit}) { p->u_idx = U(*p, "u_idx"); p->u_lut = U(*p, "u_lut"); p->u_lvl = U(*p, "u_lvl"); p->u_level = U(*p, "u_level"); p->u_plane = U(*p, "u_plane"); }
  s.blur.u_tex = U(s.blur, "u_tex"); s.u_dst = U(s.blur, "u_dst"); s.u_off = U(s.blur, "u_off"); s.blur.u_w0 = U(s.blur, "u_w0"); s.blur.u_w = U(s.blur, "u_w");
  s.u_b1 = U(s.halo, "u_b1"); s.u_b2 = U(s.halo, "u_b2"); s.halo.u_k = U(s.halo, "u_k");
  return true;
}

bool DisplayGl::seven_targets(Seven& s) {
  make_target(s.t_cells, kW, kH, NEAREST);
  make_target(s.a, 80, 72, LINEAR);
  make_target(s.b, 80, 72, LINEAR);
  make_target(s.c, 40, 36, LINEAR);
  make_target(s.d, 40, 36, LINEAR);
  make_target(s.t_halo, 80, 72, LINEAR);
  const uint8_t black[4] = {0, 0, 0, 255};
  s.black = make_tex(1, 1, RGBA, NEAREST, black);
  return s.t_cells.ok;
}

void DisplayGl::free_seven(Seven& s) {
  for (Target* t : {&s.t_cells, &s.a, &s.b, &s.c, &s.d, &s.t_halo}) free_target(*t);
  for (Prog* p : {&s.cells, &s.emit, &s.blur, &s.halo}) free_prog(*p);
  if (s.black) g_.DeleteTextures(1, &s.black);
  s = Seven();
}

void DisplayGl::seven_blur(Seven& s, const Target& from, const Target& to, double ox, double oy, const double* w) {
  into(to.fbo, to.w, to.h);
  g_.UseProgram(s.blur.id);
  bind(0, from.tex);
  set_i(s.blur, s.blur.u_tex, 0);
  set_f(s.blur, s.u_dst, {(float)to.w, (float)to.h});
  set_f(s.blur, s.u_off, {(float)ox, (float)oy});
  set_f(s.blur, s.blur.u_w0, {(float)w[0]});
  set_f(s.blur, s.blur.u_w, {(float)w[1], (float)w[2], (float)w[3], (float)w[4]});
  g_.draw(TRIANGLE_STRIP, 0, 4);
}

// cells: P0 too (else somebody made them: a fused picture).
void DisplayGl::seven_passes(Seven& s, const PassPlan& pl, unsigned idx, unsigned lvl, bool cells) {
  bind_vertices();
  g_.ClearColor(0, 0, 0, 1);
  auto from_cells = [&](const Target& to, Prog& p) {
    into(to.fbo, to.w, to.h);
    g_.UseProgram(p.id);
    bind(kTexUnitIdx, idx);
    bind(kTexUnitLut, t_lut_);
    bind(kTexUnitLvl, lvl);
    cell_uniforms(p, pl.u_level, pl.u_plane);
    g_.draw(TRIANGLE_STRIP, 0, 4);
  };
  if (cells) from_cells(s.t_cells, s.cells);
  if (!pl.bloom) return;
  from_cells(s.a, s.emit);
  seven_blur(s, s.a, s.b, 1.0 / 80, 0, pl.w1);
  seven_blur(s, s.b, s.a, 0, 1.0 / 72, pl.w1);           // level 1 in a
  if (pl.wide) {
    seven_blur(s, s.a, s.c, 2.0 / 80, 0, pl.w2);         // the means of 2 x 2
    seven_blur(s, s.c, s.d, 0, 1.0 / 36, pl.w2);         // level 2 in d
  }
  const double k = pl.u_k1 + pl.u_k2;
  into(s.t_halo.fbo, s.t_halo.w, s.t_halo.h);
  g_.UseProgram(s.halo.id);
  bind(0, s.a.tex);
  bind(1, pl.wide ? s.d.tex : s.black);
  set_i(s.halo, s.u_b1, 0);
  set_i(s.halo, s.u_b2, 1);
  set_f(s.halo, s.halo.u_k, {(float)(pl.u_k1 / k), (float)(pl.u_k2 / k)});
  g_.draw(TRIANGLE_STRIP, 0, 4);
}

void DisplayGl::free_target(Target& t) {
  if (t.tex) g_.DeleteTextures(1, &t.tex);
  if (t.fbo) g_.DeleteFramebuffers(1, &t.fbo);
  t = Target();
}

void DisplayGl::free_prog(Prog& p) {
  if (p.id) g_.DeleteProgram(p.id);
  p = Prog();
}

void DisplayGl::free_all() {
  auto del_tex = [&](unsigned& t) { if (t) { g_.DeleteTextures(1, &t); t = 0; } };
  for (Target* t : {&first_, &across_, &down_, &comp_t_}) free_target(*t);
  free_seven(seven_);
  for (unsigned* t : {&idx_.tex[0], &idx_.tex[1], &lvl_.tex[0], &lvl_.tex[1], &t_lut_, &t_tab_, &border_tex_, &cpu_cells_[0], &cpu_cells_[1], &cpu_halo_[0], &cpu_halo_[1], &cs_halo_[0], &cs_halo_[1], &cs_cells_[0], &cs_cells_[1]}) del_tex(*t);
  cells_src_ = halo_src_ = 0;
  if (verts_) { g_.DeleteBuffers(1, &verts_); verts_ = 0; }
  if (border_verts_) { g_.DeleteBuffers(1, &border_verts_); border_verts_ = 0; }
  n_border_verts_ = 0;
  if (begun_) { g_.DeleteSync(begun_); begun_ = nullptr; }
  if (cs_buf_) { g_.DeleteBuffers(1, &cs_buf_); cs_buf_ = 0; }
  cs_state_ = 0;
  cs_apart_ = -1;
  for (Prog* p : {&first_p_, &across_p_, &down_p_, &win_, &flat_, &blit_, &cs_p_}) free_prog(*p);
  comp_s_ = 0;
  comp_ok_ = false;
  drawn_ = false;
  has_border_ = false;
  border_w_ = border_h_ = 0;
  ready_ = false;
}

void DisplayGl::destroy() {
  keeper_.close();
  counts_ = lost_ = alone_ = false;
  losses_ = 0;
  drop();
}

void DisplayGl::upload_lut(const uint8_t* lut) {
  if (!ready_) return;
  if (lut) std::memcpy(lut_.data(), lut, kLutBytes);
  else build_lut(pal_, P_, floor_, lut_.data(), glow_);
  glow_mask_ = 0;
  for (int k = 128 * 16; k < (128 + 101) * 16; ++k) if ((lut_[size_t(k) * 4] | lut_[size_t(k) * 4 + 1] | lut_[size_t(k) * 4 + 2]) != 0) glow_mask_ |= 1 << (k & 15);
  lut_glow_ = glow_mask_ != 0;
  bind(kTexUnitIdx, t_lut_);
  g_.tex_sub(TEXTURE_2D, 0, 0, 0, 16, 256, RGBA, UNSIGNED_BYTE, lut_.data());
}

// The weights of the halo's level 2 for the passes, made again when a look has other blurs.
void DisplayGl::upload_table(const PresetDef& P) {
  if (!ready_ || !t_tab_ || (tab_sig_[0] == P.sig1 && tab_sig_[1] == P.sig2)) return;
  tab_sig_[0] = P.sig1;
  tab_sig_[1] = P.sig2;
  std::vector<uint8_t> t((size_t)kHaloTableW * kHaloTableH * 4);
  halo_table(P.sig1, P.sig2, t.data());
  bind(0, t_tab_);
  g_.tex_sub(TEXTURE_2D, 0, 0, 0, kHaloTableW, kHaloTableH, RGBA, UNSIGNED_BYTE, t.data());
}

void DisplayGl::set_palette(const uint8_t pal64[64], const uint8_t glow32[32], bool rebuild) {
  std::memcpy(pal_, pal64, 64);
  std::memcpy(glow_, glow32 ? glow32 : kDefaultGlow, 32);
  if (have_look_ && rebuild) upload_lut(nullptr);
}

void DisplayGl::set_look(const PresetDef& P_eff, int floor, const uint8_t* lut) {
  P_ = P_eff;
  floor_ = floor;
  have_look_ = true;
  upload_lut(lut);
  upload_table(P_eff);
}

bool DisplayGl::ensure_composite(int s) {
  if (!ready_) return false;
  if (s < 1 || kW * s > info_.max_tex || kH * s > info_.max_tex) return false;
  if (s == comp_s_) return comp_ok_;
  const int w = kW * s, h = kH * s;
  comp_s_ = s;
  comp_t_.w = w;
  comp_t_.h = h;
  if (!comp_t_.tex) {
    comp_t_.tex = make_tex(w, h, RGBA, NEAREST, nullptr);
    g_.GenFramebuffers(1, &comp_t_.fbo);
    g_.bind_fbo(FRAMEBUFFER, comp_t_.fbo);
    g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, comp_t_.tex, 0);
  } else {
    bind(0, comp_t_.tex);   // the filter and wrap state belong to the texture object and persist
    g_.tex_image(TEXTURE_2D, 0, (GLint)RGBA, w, h, 0, RGBA, UNSIGNED_BYTE, nullptr);
    g_.bind_fbo(FRAMEBUFFER, comp_t_.fbo);
  }
  comp_ok_ = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.bind_fbo(FRAMEBUFFER, 0);
  return comp_ok_;
}

// A uniform belongs to its program, and nobody else sets these: what stands already is not handed to the driver again (it would copy the program's whole block for the next draw).
bool DisplayGl::Prog::stands(int loc, const void* v, size_t n) {
  for (Held& h : held)
    if (h.loc == loc) {
      if (h.n == n && std::memcmp(h.v, v, n) == 0) return true;
      h.n = n;
      std::memcpy(h.v, v, n);
      return false;
    }
  Held h;
  h.loc = loc;
  h.n = n;
  std::memcpy(h.v, v, n);
  held.push_back(h);
  return false;
}
void DisplayGl::set_i(Prog& p, int loc, int v) { if (!p.stands(loc, &v, sizeof v)) g_.Uniform1i(loc, v); }
void DisplayGl::set_f(Prog& p, int loc, std::initializer_list<float> v) {
  if (p.stands(loc, v.begin(), v.size() * sizeof(float))) return;
  const float* f = v.begin();
  if (v.size() == 1) g_.Uniform1f(loc, f[0]);
  else if (v.size() == 2) g_.Uniform2f(loc, f[0], f[1]);
  else g_.Uniform4f(loc, f[0], f[1], f[2], f[3]);
}

void DisplayGl::cell_uniforms(Prog& p, double level, double plane) {
  set_i(p, p.u_idx, kTexUnitIdx);
  set_i(p, p.u_lut, kTexUnitLut);
  set_i(p, p.u_lvl, kTexUnitLvl);
  set_f(p, p.u_level, {(float)level});
  set_f(p, p.u_plane, {(float)plane});
}

// What P2 and P3 have in common: the texture they read, the table, the weights of level 1.
void DisplayGl::sum_uniforms(Prog& p, unsigned src, const PassPlan& pl) {
  g_.UseProgram(p.id);
  bind(0, src);
  set_i(p, p.u_src, 0);
  bind(1, t_tab_);
  set_i(p, p.u_tab, 1);
  set_f(p, p.u_w0, {(float)pl.w1[0]});
  set_f(p, p.u_w, {(float)pl.w1[1], (float)pl.w1[2], (float)pl.w1[3], (float)pl.w1[4]});
}

void DisplayGl::draw(const DrawState& st_in, const uint8_t* fb, const uint8_t* plane) {
  if (ov_idx_) {
    // A shader frame has no bytes to look at, so whether a cell glows (the halo passes P2 and P3) is not known without reading the picture back, and the
    // look must not change: the halo is drawn. EMBER_SHADER_NOHALO=1 leaves it out, to measure what it costs (that changes the look).
    static const bool no_halo = std::getenv("EMBER_SHADER_NOHALO") != nullptr;
    draw_gpu(st_in, ov_idx_, ov_lvl_, !no_halo && lut_glow_);
    return;
  }
  if (!ready_ || !fb || st_in.s < 1) return;
  Step s(*this, "a picture of the display's");
  DrawState st = st_in;
  st.plane = st.plane && plane != nullptr;
  st.level = std::max(0, std::min(100, st.level));
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  if (halo_by_processor()) { draw_cpu(st, fb, plane); return; }
  const PassPlan pl = plan(st, st.fx && (force_bloom_ ? lut_glow_ : glows(lut_.data(), fb, st.level, st.plane ? plane : nullptr)));
  tell(pl);
  send_plane(idx_, kTexUnitIdx, fb);
  if (st.plane) send_plane(lvl_, kTexUnitLvl, plane);
  passes(pl, idx_.now(), lvl_.now());
}

// The picture of a frame in memory without a small pass: the cells (160x144) and, when something glows, the halo (80x72) are worked out by HaloCpu and
// uploaded, and P4 reads them. What P1..P3 would make, to within the limits of pocket_display_gl_test. Two pairs of textures take turns, so an upload does
// not wait for the frame before it. EMBER_HALO_STAT=1 prints the mean time of the cells and of the halo every 120 pictures.
void DisplayGl::draw_cpu(const DrawState& st, const uint8_t* fb, const uint8_t* plane) {
  static const bool stat = std::getenv("EMBER_HALO_STAT") != nullptr;
  if (!hc_) {
    hc_ = std::make_unique<HaloCpu>();
    cpu_cells_buf_.resize((size_t)kW * kH);
    cpu_halo_buf_.resize(80 * 72);
  }
  if (!cpu_cells_[0]) {   // also after the context was made again
    for (int i = 0; i < 2; ++i) {
      cpu_cells_[i] = make_tex(kW, kH, RGBA, NEAREST, nullptr);
      cpu_halo_[i] = make_tex(80, 72, RGBA, LINEAR, nullptr);
    }
  }
  PassPlan pl = plan_passes(st, P_, floor_, info_.bloom_ok);
  using Clock = std::chrono::steady_clock;
  const auto t0 = stat ? Clock::now() : Clock::time_point();
  const bool any = hc_->cells(lut_.data(), fb, st.level, st.plane ? plane : nullptr, cpu_cells_buf_.data(), pl.bloom);
  const auto t1 = stat ? Clock::now() : Clock::time_point();
  if (pl.bloom && any) hc_->halo(P_, pl.u_k1, pl.u_k2, reinterpret_cast<uint8_t*>(cpu_halo_buf_.data()));
  if (stat) {
    static double tc = 0, th = 0;
    static int n = 0, nh = 0;
    tc += std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (pl.bloom && any) { th += std::chrono::duration<double, std::milli>(Clock::now() - t1).count(); ++nh; }
    if (++n == 120) {
      std::fprintf(stderr, "PERF HALO pictures=%d with_halo=%d cells_ms=%.3f halo_ms=%.3f\n", n, nh, tc / n, nh ? th / nh : 0.0);
      n = nh = 0;
      tc = th = 0;
    }
  }
  if (pl.bloom && !any) pl = plan_passes(st, P_, floor_, false);   // nothing glows: the plain pass, as the exact test of glows() decides
  cpu_at_ ^= 1;
  bind(0, cpu_cells_[cpu_at_]);   // the rows are 4-byte pixels: the alignment of 1 that is set already reads them right
  g_.tex_sub(TEXTURE_2D, 0, 0, 0, kW, kH, RGBA, UNSIGNED_BYTE, cpu_cells_buf_.data());
  cells_src_ = cpu_cells_[cpu_at_];
  halo_src_ = 0;
  if (pl.bloom) {
    bind(0, cpu_halo_[cpu_at_]);
    g_.tex_sub(TEXTURE_2D, 0, 0, 0, 80, 72, RGBA, UNSIGNED_BYTE, cpu_halo_buf_.data());
    halo_src_ = cpu_halo_[cpu_at_];
  }
  last_ = pl;
  drawn_ = true;
}

void DisplayGl::draw_gpu(const DrawState& st_in, unsigned idx, unsigned lvl, bool glows) {
  if (!ready_ || !idx || st_in.s < 1) return;
  DrawState st = st_in;
  st.plane = lvl != 0;
  Step s(*this, "a picture of the display's");
  passes(plan(st, glows), idx, lvl ? lvl : idx, lvl != 0);
}

// The note says what is in hand before the driver hears of it.
void DisplayGl::tell(const PassPlan& pl) {
  if (counts_ && keeper_.tells(pl.bloom)) on_card([&] { keeper_.drawing(); return 0; });
}

// What this picture takes.
PassPlan DisplayGl::plan(const DrawState& st, bool glows) {
  const PassPlan pl = plan_passes(st, P_, floor_, info_.bloom_ok && glows);
  fresh_picture_ = true;
  ++pictures_;
  return pl;
}

// The small passes from the index and level textures; present() draws the window from what they leave
void DisplayGl::passes(const PassPlan& pl, unsigned idx, unsigned lvl, bool hook) {
  last_ = pl;
  drawn_ = true;
  unsigned fused = 0;
  if (hook && p0_hook_) {   // the cart's own shader, its build too: what becomes of it is not held against the display's way
    step(nullptr);
    fused = p0_hook_(t_lut_, pl.u_level);
    step("a picture of the display's");
  }
  tell(pl);
  cells_src_ = fused;
  halo_src_ = 0;
  if (way_ == Way::Seven) {
    seven_passes(seven_, pl, idx, lvl, !fused);
    if (!fused) cells_src_ = seven_.t_cells.tex;
    if (pl.bloom) halo_src_ = seven_.t_halo.tex;
    return;
  }
  if (pl.bloom && halo_compute_on()) { halo_compute(pl, idx, lvl, !fused); return; }
  if (fused && !pl.bloom) return;   // a fused picture brings its cells, and nothing else is wanted
  cells_src_ = 0;                   // with a halo P1 is needed anyway, and makes them once more beside the emission, where the window looks for both
  small_passes(pl, idx, lvl);
}

// P1 to P3 (display.js draw()): the cells and, with a halo, the halo, in the left two thirds of first_ and down_.
void DisplayGl::small_passes(const PassPlan& pl, unsigned idx, unsigned lvl) {
  bind_vertices();
  g_.ClearColor(0, 0, 0, 1);
  into(first_.fbo, pl.bloom ? 240 : kW, kH);                                // P1
  g_.UseProgram(first_p_.id);
  bind(kTexUnitIdx, idx);
  bind(kTexUnitLut, t_lut_);
  bind(kTexUnitLvl, lvl);
  cell_uniforms(first_p_, pl.u_level, pl.u_plane);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  if (!pl.bloom) return;
  into(across_.fbo, pl.wide ? 120 : 80, 72);                                // P2
  sum_uniforms(across_p_, first_.tex, pl);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  const double k = pl.u_k1 + pl.u_k2;
  into(down_.fbo, 81, 72);                                                  // P3
  sum_uniforms(down_p_, across_.tex, pl);
  set_f(down_p_, down_p_.u_k, {(float)(pl.u_k1 / k), (float)(kHaloLevel2 * pl.u_k2 / k)});
  g_.draw(TRIANGLE_STRIP, 0, 4);
}

// P4: the picture of the last draw() over the whole viewport in force
void DisplayGl::draw_window() {
  const PassPlan& pl = last_;
  Prog& p = pl.bloom ? win_ : flat_;
  const bool fx = pl.u_fx > 0;
  g_.UseProgram(p.id);
  // Cells and halo lie in textures of their own size (a fused picture's cells, what the dispatch or the processor made), or both in the left two thirds of the passes' targets.
  const bool own = cells_src_ != 0;
  bind(0, own ? cells_src_ : first_.tex);
  set_i(p, p.u_cells, 0);
  set_f(p, p.u_wide, {own ? 1.0f : 2.0f / 3.0f});
  if (pl.bloom) {
    bind(1, halo_src_ ? halo_src_ : down_.tex);
    set_i(p, p.u_halo, 1);
  }
  set_f(p, p.u_v, {fx ? (float)pl.u_vig : 0.0f, (float)pl.u_gain});
  const double lit = 1 - (fx ? pl.u_gap : 0.0);
  set_f(p, p.u_gap, {(float)(1 / pl.u_s), (float)lit, (float)std::sqrt(lit), (float)(pl.u_k1 + pl.u_k2)});
  g_.draw(TRIANGLES, 4, n_verts_ - 4);
}

bool DisplayGl::set_border(const uint32_t* abgr, int W, int H) {
  has_border_ = false;
  if (!ready_ || !abgr || W < 1 || H < 1 || W > info_.max_tex || H > info_.max_tex) return false;
  g_.GetError();
  if (!border_tex_) {
    border_tex_ = make_tex(W, H, RGBA, NEAREST, abgr);
  } else {
    bind(0, border_tex_);
    g_.PixelStorei(UNPACK_ALIGNMENT, 1);
    g_.tex_image(TEXTURE_2D, 0, (GLint)RGBA, W, H, 0, RGBA, UNSIGNED_BYTE, abgr);
  }
  if (g_.GetError() != NO_ERROR_) return false;
  border_w_ = W;
  border_h_ = H;
  has_border_ = true;
  return true;
}

bool DisplayGl::update_border_rect(const uint32_t* abgr, int W, int x0, int y0, int x1, int y1) {
  if (!ready_ || !has_border_ || !abgr || W != border_w_ || x0 < 0 || y0 < 0 || x1 > W || y1 > border_h_ || x0 >= x1 || y0 >= y1) return false;
  const int w = x1 - x0, h = y1 - y0;
  scratch_.resize((size_t)w * h * 4);
  for (int y = 0; y < h; ++y) std::memcpy(&scratch_[(size_t)y * w * 4], abgr + (size_t)(y0 + y) * W + x0, (size_t)w * 4);
  bind(0, border_tex_);
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  g_.tex_sub(TEXTURE_2D, 0, x0, y0, w, h, RGBA, UNSIGNED_BYTE, scratch_.data());
  return true;
}

void DisplayGl::blit(unsigned tex, const float xf[4]) {
  bind(0, tex);
  set_i(blit_, blit_.u_tex, 0);
  set_f(blit_, blit_.u_xf, {xf[0], xf[1], xf[2], xf[3]});
  g_.draw(TRIANGLE_STRIP, 0, 4);
}

// The border texture, only where the picture x, y, w, h is not: four strips in one draw (each draw call is 0.12 ms of the main thread on the Mali's driver), sampled texel for
// pixel. The corners are made when the window or the picture's place changes.
void DisplayGl::draw_border(int W, int H, int x, int y, int w, int h) {
  const int at[6] = {W, H, x, y, w, h};
  if (!border_verts_) g_.GenBuffers(1, &border_verts_);
  g_.BindBuffer(ARRAY_BUFFER, border_verts_);
  if (!n_border_verts_ || std::memcmp(at, border_at_, sizeof at) != 0) {
    const int strip[4][4] = {{0, 0, W, y}, {0, y + h, W, H - y - h}, {0, y, x, h}, {x + w, y, W - x - w, h}};   // y down
    std::vector<float> v;
    for (const auto& r : strip) {
      if (r[2] <= 0 || r[3] <= 0) continue;
      const float l = 2.0f * r[0] / W - 1, t = 1 - 2.0f * r[1] / H, e = 2.0f * (r[0] + r[2]) / W - 1, b = 1 - 2.0f * (r[1] + r[3]) / H;
      for (const float q : {l, b, e, b, l, t, l, t, e, b, e, t}) v.push_back(q);
    }
    g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)(v.size() * sizeof(float)), v.data(), STATIC_DRAW);
    n_border_verts_ = (int)(v.size() / 2);
    std::memcpy(border_at_, at, sizeof at);
  }
  if (n_border_verts_ > 0) {
    g_.VertexAttribPointer(0, 2, FLOAT, 0, 0, nullptr);
    g_.UseProgram(blit_.id);
    bind(0, border_tex_);
    set_i(blit_, blit_.u_tex, 0);
    set_f(blit_, blit_.u_xf, {1, -1, 0, 1});                                    // texture row 0 is the window's top
    g_.draw(TRIANGLES, 0, n_border_verts_);
  }
  g_.BindBuffer(ARRAY_BUFFER, verts_);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 16, nullptr);
}

void DisplayGl::present(unsigned target_fbo, int W, int H, int x, int y, int w, int h, bool nearest) {
  if (!ready_) return;
  Step in(*this, "the window's picture");
  bind_vertices();
  const int s = (int)last_.u_s;
  bool pic = drawn_ && w > 0 && h > 0;
  const bool direct = pic && nearest && w == kW * s && h == kH * s;
  if (pic && !direct) {                            // resampled: the picture at its own size first
    pic = ensure_composite(s);
    if (pic) {
      g_.ClearColor(0, 0, 0, 1);
      into(comp_t_.fbo, comp_t_.w, comp_t_.h);
      draw_window();
    }
  }
  g_.bind_fbo(FRAMEBUFFER, target_fbo);
  g_.Viewport(0, 0, W, H);
  g_.ClearColor(11.0f / 255.0f, 14.0f / 255.0f, 20.0f / 255.0f, 1.0f);   // spec::kFixedBare
  g_.Clear(COLOR_BUFFER_BIT);
  if (has_border_) draw_border(W, H, pic ? x : 0, pic ? y : 0, pic ? w : 0, pic ? h : 0);
  if (!pic) return;
  g_.Viewport(x, H - (y + h), w, h);
  if (direct) { draw_window(); return; }
  static const float same[4] = {1, 1, 0, 0};       // the composite was rendered "up" already: no flip
  g_.UseProgram(blit_.id);
  bind(0, comp_t_.tex);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)(nearest ? NEAREST : LINEAR));
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)(nearest ? NEAREST : LINEAR));
  blit(comp_t_.tex, same);
}

bool DisplayGl::begin_now() {
  if (!ready_ || !g_.can_fence()) return false;
  Step in(*this, "the window's picture");
  if (begun_) g_.DeleteSync(begun_);
  begun_ = g_.FenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
  if (!begun_) { g_.GetError(); return false; }
  g_.ClientWaitSync(begun_, SYNC_FLUSH_COMMANDS_BIT, 0);
  return true;
}

bool DisplayGl::begun_done(double wait_s) {
  if (!begun_) return true;
  Step in(*this, "the wait for the chip");
  const GLenum r = g_.ClientWaitSync(begun_, 0, wait_s > 0.0 ? (GLuint64)(wait_s * 1e9) : 0);
  g_.DeleteSync(begun_);
  begun_ = nullptr;
  return r == ALREADY_SIGNALED || r == CONDITION_SATISFIED;
}

bool DisplayGl::read_pixels(unsigned fbo, int x, int y, int w, int h, std::vector<uint8_t>& rgba) {
  if (!ready_ || w < 1 || h < 1) return false;
  g_.GetError();
  g_.bind_fbo(FRAMEBUFFER, fbo);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  std::vector<uint8_t> raw((size_t)w * h * 4);
  g_.ReadPixels(x, y, w, h, RGBA, UNSIGNED_BYTE, raw.data());
  if (g_.GetError() != NO_ERROR_) return false;
  rgba.resize(raw.size());
  for (int r = 0; r < h; ++r) std::memcpy(&rgba[(size_t)r * w * 4], &raw[(size_t)(h - 1 - r) * w * 4], (size_t)w * 4);
  return true;
}

}  // namespace ember::display
