// ShaderGl: see shader_gl.hpp.
#include "shader_gl.hpp"
#include "plane_words.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace { constexpr unsigned kRG32UI = 0x823C, kRGBA32UI = 0x8D70, kRGInteger = 0x8228, kUnsignedInt = 0x1405, kR32F = 0x822E, kRedFmt = 0x1903, kColorBuf = 0x1800; constexpr unsigned kR8UI = 0x8232, kRedInteger = 0x8D94, kLumAlpha = 0x190A; constexpr int kRow = 2048; constexpr unsigned kRGBA8UI = 0x8D7C, kRGBAInteger = 0x8D99; constexpr int kMapW = 256, kMapH = 576; constexpr unsigned kRG8UI = 0x8238; constexpr int kFarW = 256, kFarRows = 288; }
namespace ember::display {

using namespace gl;

namespace {
const char kVS[] =
    "#version 300 es\n"
    "in vec2 a_pos;\n"
    "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

// The planes a frame sends (the core's picture, its light plane, and for the sprites that wait on a shader's distance the two away planes) go up as ONE texture of
// whole numbers, four pixels to a texel: this chip's driver takes its time by the texel, not by the byte (160 x 144 x 1 byte 0.26 ms, x 4 bytes 0.57, the same 92 KB as
// 40 x 144 texels of 16 bytes 0.29; measured on the handheld), and three or four uploads a picture were 1.1 ms. A pixel's word (plane_words):
//   bits 0..7   the picture and the call a sprite waits on: v < 144: colour v & 15, call (v >> 4) - 1 when v >= 16; v >= 144: call v - 144's pixel
//   bits 8..15  the light plane, bits 16..31 the sprite's distance (the away planes)
#define EMBER_PLANES_GLSL "uint e_word(ivec2 c) { return texelFetch(u_planes, ivec2(c.x >> 2, c.y), 0)[c.x & 3]; }\n"

// Merges the cart's picture with what the shaders drew. A framebuffer value of 16 + j means "call j's pixel here".
const char kResolveFS[] =
    "#version 300 es\n"
    "precision highp float;\nprecision highp int;\n"
    "uniform highp usampler2D u_planes;\n" EMBER_PLANES_GLSL
    "uniform sampler2D u_e0, u_e1, u_e2, u_e3, u_e4, u_e5, u_e6, u_e7;\n"
    "uniform int u_plane, u_chan, u_away;\n"
    "uniform vec4 u_under[8];\n"   // per call: the colour and the light beneath it where its shader left the pixel (red 16) and no fix-up pass ran
    "out vec4 o;\n"
    "vec4 fetch_e(int j, ivec2 c) {\n"
    "  vec4 e = vec4(0.0, 1.0, 1.0, 1.0);\n"
    "  if (j == 0) e = texelFetch(u_e0, c, 0);\n"
    "  else if (j == 1) e = texelFetch(u_e1, c, 0);\n"
    "  else if (j == 2) e = texelFetch(u_e2, c, 0);\n"
    "  else if (j == 3) e = texelFetch(u_e3, c, 0);\n"
    "  else if (j == 4) e = texelFetch(u_e4, c, 0);\n"
    "  else if (j == 5) e = texelFetch(u_e5, c, 0);\n"
    "  else if (j == 6) e = texelFetch(u_e6, c, 0);\n"
    "  else if (j == 7) e = texelFetch(u_e7, c, 0);\n"
    "  return e;\n"
    "}\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  uint w = e_word(c);\n"
    "  int f = int(w & 255u), h = 0;\n"
    "  if (f >= 144) f -= 128; else { h = f >> 4; f &= 15; }\n"
    "  float idx = 0.0, lvl = 255.0;\n"
    "  if (h != 0 && u_away != 0) {\n"   // a sprite over a shader's land: it shows where it is nearer than the land (deep())
    "    vec4 e = fetch_e(h - 1, c);\n"
    "    int sd = int(e.b * 255.0 + 0.5) + 256 * int(e.a * 255.0 + 0.5);\n"
    "    if (int(w >> 16) >= sd) f = h + 15;\n"
    "  }\n"
    "  if (f < 16) {\n"
    "    idx = float(f);\n"
    "    if (u_plane != 0) lvl = float((w >> 8) & 255u);\n"
    "  } else {\n"
    "    vec4 e = fetch_e(f - 16, c);\n"
    "    idx = floor(e.r * 255.0 + 0.5);\n"
    "    lvl = floor(e.g * 255.0 + 0.5);\n"
    "    if (idx > 15.5 && f < 24) { idx = u_under[f - 16].x; lvl = u_under[f - 16].y; }\n"   // left by its shader over one flat colour: that colour
    "  }\n"
    "  if (u_chan == 0) o = vec4(idx / 255.0, 0.0, 0.0, 1.0);\n"
    "  else if (u_chan == 1) o = vec4(lvl / 255.0, 0.0, 0.0, 1.0);\n"
    "  else o = vec4(idx / 255.0, lvl / 255.0, 0.0, 1.0);\n"
    "}\n";

// A shader that returned a negative number leaves the pixel as the picture had it: p is the shader's output, s the picture.
const char kFixupFS[] =
    "#version 300 es\n"
    "precision highp float;\nprecision highp int;\n"
    "uniform sampler2D u_p, u_s;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  vec4 p = texelFetch(u_p, c, 0), s = texelFetch(u_s, c, 0);\n"
    "  o = p.r * 255.0 > 15.5 ? vec4(s.r, s.g, 1.0, 1.0) : p;\n"
    "}\n";
// The fused main of a generated shader (console/core/shader_glsl.cpp) reads the four planes as four textures, which is how the web page sends them. Here its reads
// become reads of the one texture above. The word is read again at each place and not kept: a number that lives through the whole of a big shader costs registers.
// False when a read is not found as it is known here: the program then is not fused, which is the same picture in more passes (a test counts the fused pictures).
bool fused_reads_planes(std::string& glsl) {
  static const struct { const char* from; const char* to; } kReads[] = {
      {"uniform sampler2D u_fb, u_lp, u_hu, u_dz;", "uniform highp usampler2D u_planes; " EMBER_PLANES_GLSL},
      {"fb = int(texelFetch(u_fb, p, 0).r * 255.0 + 0.5); if (u_away != 0) hu = int(texelFetch(u_hu, p, 0).r * 255.0 + 0.5);",
       "fb = int(e_word(p) & 255u); if (fb >= 144) fb -= 128; else { hu = u_away != 0 && fb >= 16 ? (fb >> 4) + 15 : 0; fb &= 15; }"},
      {"vec4 z = texelFetch(u_dz, p, 0); if (int(z.r * 255.0 + 0.5) + 256 * int(z.a * 255.0 + 0.5) >= d16) over = false;", "if (int(e_word(p) >> 16) >= d16) over = false;"},
      {"lvl = floor(texelFetch(u_lp, p, 0).r * 255.0 + 0.5);", "lvl = float((e_word(p) >> 8) & 255u);"}};
  std::string out = glsl;
  for (const auto& r : kReads) {
    const size_t at = out.find(r.from);
    if (at == std::string::npos || out.find(r.from, at + 1) != std::string::npos) return false;
    out.replace(at, std::strlen(r.from), r.to);
  }
  glsl = std::move(out);
  return true;
}
}  // namespace

bool ShaderGl::compile(unsigned type, const std::string& src, unsigned& out, std::string& err) {
  const unsigned s = g_.CreateShader(type);
  const GLchar* p = src.c_str();
  g_.ShaderSource(s, 1, &p, nullptr);
  g_.CompileShader(s);
  GLint ok = 0;
  g_.GetShaderiv(s, COMPILE_STATUS, &ok);
  if (!ok) {
    GLchar log[2048] = {};
    g_.GetShaderInfoLog(s, (GLsizei)sizeof log - 1, nullptr, log);
    err = std::string(type == VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
    g_.DeleteShader(s);
    return false;
  }
  out = s;
  return true;
}

ProgramCache::Key ShaderGl::cache_key(const std::string& fs) const {
  auto str = [&](unsigned name) { const GLubyte* v = g_.GetString(name); return std::string(v ? (const char*)v : ""); };
  if (!driver_id_.empty()) return ProgramCache::KeyBuilder().add(fs).add(std::string(kVS)).add(driver_id_).done();
  return ProgramCache::KeyBuilder().add(fs).add(std::string(kVS)).add(str(VERSION)).add(str(RENDERER)).add(str(VENDOR))
      .add(str(SHADING_LANGUAGE_VERSION)).done();
}

// What the saved file must say it was made by: the driver's name (the same words as the key, inside the checked part of the file).
std::string ShaderGl::driver_tag() const {
  auto str = [&](unsigned name) { const GLubyte* v = g_.GetString(name); return std::string(v ? (const char*)v : ""); };
  if (!driver_id_.empty()) return driver_id_;
  return str(VERSION) + "|" + str(RENDERER) + "|" + str(VENDOR) + "|" + str(SHADING_LANGUAGE_VERSION);
}

// A format number the driver itself lists for its program binaries (a saved file with another number is not handed to it).
bool ShaderGl::binary_format_ok(uint32_t format) const {
  GLint n = 0;
  g_.GetIntegerv(NUM_PROGRAM_BINARY_FORMATS, &n);
  if (n <= 0 || n > 64) { g_.GetError(); return false; }
  std::vector<GLint> f((size_t)n, 0);
  g_.GetIntegerv(PROGRAM_BINARY_FORMATS, f.data());
  g_.GetError();
  for (GLint v : f) if ((uint32_t)v == format) return true;
  return false;
}

void ShaderGl::set_program_cache(const std::string& dir) {
  cache_.set_dir(g_.can_save_programs() ? dir : std::string());
  if (cache_.enabled()) {
    GLint n = 0;
    g_.GetIntegerv(NUM_PROGRAM_BINARY_FORMATS, &n);
    if (n <= 0) cache_.set_dir(std::string());
    g_.GetError();
  }
}

bool ShaderGl::link(const std::string& fs, unsigned& id, std::string& err, bool cacheable) {
  ++links_;
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  auto ms = [&]() { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); };
  const bool save = cacheable && cache_.enabled();
  ProgramCache::Key key;
  if (save) {
    key = cache_key(fs);
    uint32_t format = 0;
    std::vector<uint8_t> bin;
    if (cache_.load(key, driver_tag(), format, bin) && binary_format_ok(format)) {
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
      ++cstats_.refused;   // the driver would not take it (an update the key did not see): built again below
    }
  }
  const auto t1 = Clock::now();
  unsigned f = 0;
  if (!compile(FRAGMENT_SHADER, fs, f, err)) return false;
  const unsigned p = g_.CreateProgram();
  g_.AttachShader(p, vs_);
  g_.AttachShader(p, f);
  g_.BindAttribLocation(p, 0, "a_pos");
  if (save) g_.ProgramParameteri(p, PROGRAM_BINARY_RETRIEVABLE_HINT, 1);
  g_.LinkProgram(p);
  g_.DeleteShader(f);
  GLint ok = 0;
  g_.GetProgramiv(p, LINK_STATUS, &ok);
  if (!ok) {
    GLchar log[2048] = {};
    g_.GetProgramInfoLog(p, (GLsizei)sizeof log - 1, nullptr, log);
    err = std::string("link: ") + log;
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
      if (got > 0 && g_.GetError() == NO_ERROR_ && cache_.store(key, driver_tag(), (uint32_t)format, bin.data(), (size_t)got)) ++cstats_.stored;
    }
    g_.GetError();
  }
  id = p;
  return true;
}

unsigned ShaderGl::make_tex(int w, int h, unsigned fmt, const void* data) {
  unsigned t = 0;
  g_.ActiveTexture(TEXTURE0);
  g_.GenTextures(1, &t);
  g_.BindTexture(TEXTURE_2D, t);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
  g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  g_.tex_image(TEXTURE_2D, 0, (GLint)fmt, w, h, 0, fmt, UNSIGNED_BYTE, data);
  return t;
}

bool ShaderGl::make_target(Target& t) {
  t.tex = make_tex(kW, kH, RGBA, nullptr);
  g_.GenFramebuffers(1, &t.fbo);
  g_.bind_fbo(FRAMEBUFFER, t.fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, t.tex, 0);
  const bool ok = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.bind_fbo(FRAMEBUFFER, 0);
  return ok;
}

void ShaderGl::bind(int unit, unsigned tex) {
  g_.ActiveTexture(TEXTURE0 + (unsigned)unit);
  g_.BindTexture(TEXTURE_2D, tex);
}

// Rendering into a target: the viewport is the rectangle drawn; the clear tells a tile-based GPU not to load the old contents.
void ShaderGl::into(const Target& t, int x, int y, int w, int h) {
  g_.bind_fbo(FRAMEBUFFER, t.fbo);
  g_.Viewport(x, y, w, h);
  g_.Clear(COLOR_BUFFER_BIT);
}

bool ShaderGl::init(const Gles2& gl, std::string& err) {
  err.clear();
  if (ready_) destroy();
  g_ = gl;
  if (!g_.complete()) { err = "the GL function table is incomplete"; return false; }
  g_.GetError();
  const GLubyte* v = g_.GetString(VERSION);
  version_ = v ? (const char*)v : "";
  if (version_.find("OpenGL ES 3") == std::string::npos) { err = "not an OpenGL ES 3.0 context (" + version_ + ")"; return false; }
  GLint mt = 0;
  g_.GetIntegerv(MAX_TEXTURE_SIZE, &mt);
  if (mt < kW || mt < kH) { err = "GL_MAX_TEXTURE_SIZE is " + std::to_string(mt); return false; }
  std::string e;
  if (!want_cache_dir_.empty()) set_program_cache(want_cache_dir_);
  if (!compile(VERTEX_SHADER, kVS, vs_, e)) { err = e; return false; }
  if (!link(kResolveFS, resolve_.id, e, true) || !link(kFixupFS, fixup_.id, e, true)) {
    err = e;
    g_.DeleteShader(vs_);
    vs_ = 0;
    return false;
  }
  auto U = [&](unsigned p, const char* n) { return (int)g_.GetUniformLocation(p, n); };
  resolve_.u_planes = U(resolve_.id, "u_planes");
  resolve_.u_plane = U(resolve_.id, "u_plane");
  resolve_.u_chan = U(resolve_.id, "u_chan");
  resolve_.u_away = U(resolve_.id, "u_away");
  for (int i = 0; i < kMaxCalls; ++i) resolve_.u_under[i] = U(resolve_.id, ("u_under[" + std::to_string(i) + "]").c_str());
  flat_under_ = std::getenv("EMBER_NO_FLAT_UNDER") == nullptr;
  for (int i = 0; i < kMaxCalls; ++i) resolve_.u_e[i] = U(resolve_.id, (std::string("u_e") + std::to_string(i)).c_str());
  fixup_.u_p = U(fixup_.id, "u_p");
  fixup_.u_s = U(fixup_.id, "u_s");
  g_.GenBuffers(1, &quad_);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
  g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)sizeof quad, quad, STATIC_DRAW);
  for (PlaneTex& t : planes_) t = PlaneTex();
  planes_at_ = 0;
  plane_words_.clear();
  t_sfb_ = make_tex(kW, kH, kLumAlpha, nullptr);   // r the game's colour at the call, a its light
  t_slp_ = make_tex(kW, kH, LUMINANCE, nullptr);       // the game's colour at the call when it has no light plane
  snap_sent_ = false;
  bool ok = true;
  for (Target& t : e_) ok = make_target(t) && ok;
  ok = make_target(p_tmp_) && ok;
  ok = make_target(s_) && ok;
  ok = make_target(o_idx_) && ok;
  ok = make_target(o_lvl_) && ok;
  ok = make_target(last_) && ok;
  if (!ok) {
    err = "a 160x144 render target is not complete";
    free_all();
    return false;
  }
  // vox_see's walk pass: a complete RG32UI target and glClearBufferuiv (the walk is then drawn first; else the shader walks itself)
  see_ok_ = false;
  if (g_.can_clear_uint()) {
    HitT& h = hit_[0];
    g_.GenTextures(1, &h.tex);
    bind(5, h.tex);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
    g_.tex_image(TEXTURE_2D, 0, (GLint)kRG32UI, kW, kH, 0, kRGInteger, kUnsignedInt, nullptr);
    g_.GenFramebuffers(1, &h.fbo);
    g_.bind_fbo(FRAMEBUFFER, h.fbo);
    g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, h.tex, 0);
    see_ok_ = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE && g_.GetError() == NO_ERROR_;
    g_.bind_fbo(FRAMEBUFFER, 0);
    if (!see_ok_) { g_.DeleteFramebuffers(1, &h.fbo); g_.DeleteTextures(1, &h.tex); h = HitT(); }
    g_.GetError();
  }
  last_epoch_ = -1;   // the first frame clears the picture before (a context that came back has none)
  for (int s = 0; s < kMaxCalls; ++s) { slot_serial_[s] = 0; slot_frozen_[s] = false; slot_of_[s] = s; }
  ready_ = true;
  return true;
}

// GL ES 3.0 enums the lite table does not name.

void ShaderGl::upload_array(int id, const uint8_t* data, int len) {
  ArrTex& a = arrays_[id];
  const int rows = (len + kRow - 1) / kRow;
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  if (!a.tex[0] || a.rows != rows || a.len != len) {
    for (int k = 0; k < 3; ++k) {
      if (a.tex[k]) g_.DeleteTextures(1, &a.tex[k]);
      a.tex[k] = 0;
      g_.ActiveTexture(TEXTURE0 + 10);
      g_.GenTextures(1, &a.tex[k]);
      g_.BindTexture(TEXTURE_2D, a.tex[k]);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
      a.shadow[k].assign(size_t(rows) * kRow, 0);
      std::memcpy(a.shadow[k].data(), data, size_t(len));
      g_.tex_image(TEXTURE_2D, 0, (GLint)kR8UI, kRow, rows, 0, kRedInteger, UNSIGNED_BYTE, a.shadow[k].data());
    }
    a.rows = rows;
    a.len = len;
    a.cur = 0;
    a.stamp = frame_no_;
    return;
  }
  if (a.stamp == frame_no_) return;   // a second shade call of the same frame draws from the copy the first one prepared
  a.stamp = frame_no_;
  a.cur = (a.cur + 1) % 3;
  std::vector<uint8_t>& sh = a.shadow[a.cur];
  bind(10, a.tex[a.cur]);   // unit 10 is free of the picture and merge units while uploading
  // rows that differ from what this copy holds, in runs (a gap of up to 3 rows is sent too: fewer calls)
  int r = 0;
  while (r < rows) {
    const size_t n_here = size_t(std::min(kRow, len - r * kRow));
    if (std::memcmp(sh.data() + size_t(r) * kRow, data + size_t(r) * kRow, n_here) == 0) { ++r; continue; }
    int r1 = r + 1, last = r;
    while (r1 < rows && r1 - last <= 3) {
      const size_t n2 = size_t(std::min(kRow, len - r1 * kRow));
      if (std::memcmp(sh.data() + size_t(r1) * kRow, data + size_t(r1) * kRow, n2) != 0) last = r1;
      ++r1;
    }
    const int cnt = last - r + 1;
    const size_t bytes = std::min(size_t(cnt) * kRow, size_t(len) - size_t(r) * kRow);
    std::memcpy(sh.data() + size_t(r) * kRow, data + size_t(r) * kRow, bytes);
    if (arrays_send_) g_.tex_sub(TEXTURE_2D, 0, 0, r, kRow, cnt, kRedInteger, UNSIGNED_BYTE, sh.data() + size_t(r) * kRow);
    r = last + 1;
  }
}

// The map of heights of one copy: every texel 0, 0, 255, 0 (outside the world: no block, nothing hangs), until its rows arrive.
void ShaderGl::make_map(int copy) {
  static const std::vector<uint8_t> blank = [] { std::vector<uint8_t> v(size_t(kMapW) * kMapH * 4, 0); for (size_t i = 2; i < v.size(); i += 4) v[i] = 255; return v; }();
  for (int k = 0; k < 1; ++k) {
    unsigned& t = map_tex_[copy];
    if (t) g_.DeleteTextures(1, &t);
    t = 0;
    g_.ActiveTexture(TEXTURE0 + 10);
    g_.GenTextures(1, &t);
    g_.BindTexture(TEXTURE_2D, t);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.TexImage2D(TEXTURE_2D, 0, (GLint)kRGBA8UI, kMapW, kMapH, 0, kRGBAInteger, UNSIGNED_BYTE, blank.data());
  }
}

void ShaderGl::vox_frame(const VoxFrame& f) {
  if (!ready_) return;
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  auto set_params = [&]() {
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
  };
  for (int i = 0; i < f.n_ops; ++i) {
    const VoxOp& o = f.ops[i];
    if (o.copy < 0 || o.copy > 2) continue;
    ++see_gen_;   // (any op may change what the walk pass reads)
    if (o.kind == 0) {
      if (vox_tex_[o.copy]) g_.DeleteTextures(1, &vox_tex_[o.copy]);
      vox_tex_[o.copy] = 0;
      g_.ActiveTexture(TEXTURE0 + 10);
      g_.GenTextures(1, &vox_tex_[o.copy]);
      g_.BindTexture(TEXTURE_2D, vox_tex_[o.copy]);
      set_params();
      g_.TexImage2D(TEXTURE_2D, 0, (GLint)kR8UI, kRow, o.rows, 0, kRedInteger, UNSIGNED_BYTE, nullptr);
      vox_rows_[o.copy] = o.rows;
      make_map(o.copy);
    } else if (o.kind == 2) {
      if (f.heights && map_tex_[o.copy] && o.row >= 0 && o.rows > 0 && o.row + o.rows <= kMapH) {
        const uint8_t* src = f.heights + size_t(o.row) * kMapW * 4;
        g_.ActiveTexture(TEXTURE0 + 10);
        g_.BindTexture(TEXTURE_2D, map_tex_[o.copy]);
        g_.TexSubImage2D(TEXTURE_2D, 0, 0, o.row, kMapW, o.rows, kRGBAInteger, UNSIGNED_BYTE, src);
        ++vox_calls_;
        vox_bytes_ += (long long)o.rows * kMapW * 4;
      }
    } else if (o.kind == 3) {   // a piece of an endless world: one rectangle of 1,024 x 16 texels, read straight out of the window's cells (rows of 16,384 bytes)
      const int qx = (o.row >> 4) & 15, qz = o.row & 15, plane = o.rows != 0 ? 1 : 0;
      if (f.cells && vox_tex_[o.copy] && vox_rows_[o.copy] >= 2048 * (plane + 1)) {
        bind(10, vox_tex_[o.copy]);
        g_.PixelStorei(UNPACK_ROW_LENGTH, 16384);
        g_.TexSubImage2D(TEXTURE_2D, 0, (qz & 1) * 1024, qx * 128 + (qz >> 1) * 16 + plane * 2048, 1024, 16, kRedInteger, UNSIGNED_BYTE,
                         f.cells + size_t(qx * 16 * 256 + qz * 16) * 64 + (plane ? size_t(4194304) : size_t(0)));
        g_.PixelStorei(UNPACK_ROW_LENGTH, 0);
        ++vox_calls_;
        vox_bytes_ += 16384;
      }
    } else if (o.kind == 4) {   // the columns x0 .. x1 and z0 .. z1 of a piece: a smaller rectangle out of the same one
      const int slot = o.row & 255, plane = (o.row >> 8) & 1, x0 = o.rows & 15, x1 = (o.rows >> 4) & 15, z0 = (o.rows >> 8) & 15, z1 = (o.rows >> 12) & 15;
      const int qx = slot >> 4, qz = slot & 15;
      if (f.cells && x0 <= x1 && z0 <= z1 && vox_tex_[o.copy] && vox_rows_[o.copy] >= 2048 * (plane + 1)) {
        bind(10, vox_tex_[o.copy]);
        g_.PixelStorei(UNPACK_ROW_LENGTH, 16384);
        g_.TexSubImage2D(TEXTURE_2D, 0, (qz & 1) * 1024 + z0 * 64, qx * 128 + (qz >> 1) * 16 + plane * 2048 + x0, (z1 - z0 + 1) * 64, x1 - x0 + 1, kRedInteger, UNSIGNED_BYTE,
                         f.cells + size_t((qx * 16 + x0) * 256 + qz * 16 + z0) * 64 + (plane ? size_t(4194304) : size_t(0)));
        g_.PixelStorei(UNPACK_ROW_LENGTH, 0);
        ++vox_calls_;
        vox_bytes_ += (long long)(z1 - z0 + 1) * (x1 - x0 + 1) * 64;
      }
    } else if (o.kind == 5) {   // some rows of the map of heights, of each the same run of 16 texels (or more)
      const int n = o.rows & 0xFFFF, k = (o.rows >> 16) & 15, m = (o.rows >> 24) & 31;
      if (f.heights && map_tex_[o.copy] && o.row >= 0 && n > 0 && o.row + n <= kMapH && m > 0 && k + m <= 16) {
        g_.ActiveTexture(TEXTURE0 + 10);
        g_.BindTexture(TEXTURE_2D, map_tex_[o.copy]);
        g_.PixelStorei(UNPACK_ROW_LENGTH, kMapW);
        g_.TexSubImage2D(TEXTURE_2D, 0, k * 16, o.row, m * 16, n, kRGBAInteger, UNSIGNED_BYTE, f.heights + (size_t(o.row) * kMapW + size_t(k) * 16) * 4);
        g_.PixelStorei(UNPACK_ROW_LENGTH, 0);
        ++vox_calls_;
        vox_bytes_ += (long long)n * m * 64;
      }
    } else if (o.kind == 1 && f.cells && vox_tex_[o.copy] && o.row >= 0 && o.row + o.rows <= vox_rows_[o.copy]) {
      bind(10, vox_tex_[o.copy]);
      g_.TexSubImage2D(TEXTURE_2D, 0, 0, o.row, kRow, o.rows, kRedInteger, UNSIGNED_BYTE, f.cells + size_t(o.row) * kRow);
      ++vox_calls_;
      vox_bytes_ += (long long)o.rows * kRow;
    }
  }
  if (f.far_data) {   // the far map: one texture, only the rows that changed (the stamp says when; a new texture takes them all)
    if (!far_tex_) {
      g_.ActiveTexture(TEXTURE0 + 10);
      g_.GenTextures(1, &far_tex_);
      g_.BindTexture(TEXTURE_2D, far_tex_);
      set_params();
      g_.TexImage2D(TEXTURE_2D, 0, (GLint)kRGBA8UI, kFarW, kFarRows, 0, kRGBAInteger, UNSIGNED_BYTE, f.far_data);
      far_seen_ = f.far_stamp;
      ++see_gen_;
    } else if (f.far_stamp != far_seen_) {
      bind(10, far_tex_);
      if (f.far_n < 0 || !f.far_rects) {   // the whole map (a stamp the core cannot answer, or too many rectangles)
        g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kFarW, kFarRows, kRGBAInteger, UNSIGNED_BYTE, f.far_data);
        ++vox_calls_;
        vox_bytes_ += (long long)kFarW * kFarRows * 4;
      } else if (f.far_n > 0) {   // thin rectangles: a row, a column of one texel's width, single runs (the map's rows are 1,024 bytes apart)
        g_.PixelStorei(UNPACK_ROW_LENGTH, kFarW);
        for (int i = 0; i < f.far_n; ++i) {
          const int x = f.far_rects[i * 4], y = f.far_rects[i * 4 + 1], w = f.far_rects[i * 4 + 2], h = f.far_rects[i * 4 + 3];
          if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > kFarW || y + h > kFarRows) continue;
          g_.TexSubImage2D(TEXTURE_2D, 0, x, y, w, h, kRGBAInteger, UNSIGNED_BYTE, f.far_data + (size_t(y) * kFarW + size_t(x)) * 4);
          ++vox_calls_;
          vox_bytes_ += (long long)w * h * 4;
        }
        g_.PixelStorei(UNPACK_ROW_LENGTH, 0);
      }
      far_seen_ = f.far_stamp;
      ++see_gen_;
    }
  }
  if (f.look && f.look_ver != look_ver_) {
    if (!look_tex_) {
      g_.ActiveTexture(TEXTURE0 + 10);
      g_.GenTextures(1, &look_tex_);
      g_.BindTexture(TEXTURE_2D, look_tex_);
      set_params();
      g_.TexImage2D(TEXTURE_2D, 0, (GLint)kR8UI, 256, f.look_h, 0, kRedInteger, UNSIGNED_BYTE, f.look);
    } else {
      bind(10, look_tex_);
      g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, 256, f.look_h, kRedInteger, UNSIGNED_BYTE, f.look);
    }
    look_ver_ = f.look_ver;
    ++see_gen_;
  }
  if (!blank_tex_) {   // what a shader sees while no copy of the world is complete: no blocks
    static const uint8_t zero[2048] = {};
    g_.ActiveTexture(TEXTURE0 + 10);
    g_.GenTextures(1, &blank_tex_);
    g_.BindTexture(TEXTURE_2D, blank_tex_);
    set_params();
    g_.TexImage2D(TEXTURE_2D, 0, (GLint)kR8UI, kRow, 1, 0, kRedInteger, UNSIGNED_BYTE, zero);
  }
  if (!blank_map_) {   // what a shader sees of the map while no copy is complete
    for (int k = 0; k < 1; ++k) {
      unsigned& t = blank_map_;
      g_.ActiveTexture(TEXTURE0 + 10);
      g_.GenTextures(1, &t);
      g_.BindTexture(TEXTURE_2D, t);
      set_params();
      static const std::vector<uint8_t> bm = [] { std::vector<uint8_t> v(size_t(kMapW) * kMapH * 4, 0); for (size_t i = 2; i < v.size(); i += 4) v[i] = 255; return v; }();
      g_.TexImage2D(TEXTURE_2D, 0, (GLint)kRGBA8UI, kMapW, kMapH, 0, kRGBAInteger, UNSIGNED_BYTE, bm.data());
    }
  }
  const int old_display = vox_display_;
  int old_dims[4]; std::memcpy(old_dims, vox_dims_, sizeof old_dims);
  vox_display_ = (f.display >= 0 && f.display <= 2 && vox_tex_[f.display] && map_tex_[f.display]) ? f.display : -1;
  for (int i = 0; i < 4; ++i) vox_dims_[i] = vox_display_ >= 0 ? f.dims[i] : 0;
  if (old_display != vox_display_ || std::memcmp(old_dims, vox_dims_, sizeof old_dims) != 0) ++see_gen_;
}

// The sun map (vox_sunlit): three R32UI textures of 512 x 256 texels, one row of the map a texture row. A host sends the rows the core says it does not have (ec_sun_rows); when sun_has()
// is false (a new context) it asks for every row first (ec_sun_resend). A call reads the buffer it kept at its call (CallDesc::sun_buf), so a sweep going on in another buffer does not show.
void ShaderGl::sun_upload(int buf, const uint32_t* data, int row, int rows) {
  if (!ready_ || buf < 0 || buf > 2 || rows <= 0 || row < 0 || row + rows > kSunRows) return;
  if (!sun_tex_[0]) for (unsigned& t : sun_tex_) { g_.ActiveTexture(TEXTURE0 + 10); g_.GenTextures(1, &t); g_.BindTexture(TEXTURE_2D, t); g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE); g_.TexImage2D(TEXTURE_2D, 0, 0x8236 /*R32UI*/, kSunW, kSunRows, 0, kRedInteger, 0x1405 /*UNSIGNED_INT*/, nullptr); }
  g_.PixelStorei(UNPACK_ALIGNMENT, 4);
  bind(10, sun_tex_[buf]);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, row, kSunW, rows, kRedInteger, 0x1405, data + size_t(row) * size_t(kSunW));
  ++sun_uploads_; sun_bytes_ += (long long)rows * kSunW * 4;
}
bool ShaderGl::read_vox_copy(int copy, std::vector<uint8_t>& out) {
  out.clear();
  if (!ready_ || copy < 0 || copy > 2 || !vox_tex_[copy] || vox_rows_[copy] <= 0) return false;
  // an integer colour buffer is read as RGBA_INTEGER / UNSIGNED_INT, a few rows at a time
  unsigned fbo = 0;
  g_.GenFramebuffers(1, &fbo);
  g_.bind_fbo(FRAMEBUFFER, fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, vox_tex_[copy], 0);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  out.resize(size_t(kRow) * size_t(vox_rows_[copy]));
  std::vector<uint32_t> px(size_t(kRow) * 16 * 4);
  bool ok = true;
  for (int r = 0; r < vox_rows_[copy] && ok; r += 16) {
    const int n = std::min(16, vox_rows_[copy] - r);
    g_.ReadPixels(0, r, kRow, n, 0x8D99 /* RGBA_INTEGER */, 0x1405 /* UNSIGNED_INT */, px.data());
    ok = g_.GetError() == NO_ERROR_;
    for (int i = 0; ok && i < kRow * n; ++i) out[size_t(r) * kRow + size_t(i)] = uint8_t(px[size_t(i) * 4]);
  }
  g_.bind_fbo(FRAMEBUFFER, 0);
  g_.DeleteFramebuffers(1, &fbo);
  if (!ok) { out.clear(); return false; }
  return true;
}

bool ShaderGl::read_far(std::vector<uint8_t>& out) {
  out.clear();
  if (!ready_ || !far_tex_) return false;
  unsigned fbo = 0;
  g_.GenFramebuffers(1, &fbo);
  g_.bind_fbo(FRAMEBUFFER, fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, far_tex_, 0);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  out.resize(size_t(kFarW) * kFarRows * 4);
  std::vector<uint32_t> px(size_t(kFarW) * 16 * 4);
  bool ok = true;
  for (int r = 0; r < kFarRows && ok; r += 16) {
    const int n = std::min(16, kFarRows - r);
    g_.ReadPixels(0, r, kFarW, n, 0x8D99 /* RGBA_INTEGER */, 0x1405 /* UNSIGNED_INT */, px.data());
    ok = g_.GetError() == NO_ERROR_;
    for (int i = 0; ok && i < kFarW * n; ++i) { for (int k = 0; k < 4; ++k) out[(size_t(r) * kFarW + size_t(i)) * 4 + size_t(k)] = uint8_t(px[size_t(i) * 4 + size_t(k)]); }
  }
  g_.bind_fbo(FRAMEBUFFER, 0);
  g_.DeleteFramebuffers(1, &fbo);
  if (!ok) { out.clear(); return false; }
  return true;
}

bool ShaderGl::read_vox_map(int copy, std::vector<uint8_t>& out) {
  out.clear();
  const unsigned tex = copy >= 0 && copy <= 2 ? map_tex_[copy] : 0;
  if (!ready_ || !tex) return false;
  unsigned fbo = 0;
  g_.GenFramebuffers(1, &fbo);
  g_.bind_fbo(FRAMEBUFFER, fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, tex, 0);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  std::vector<uint32_t> px(size_t(kMapW) * kMapH * 4);
  g_.ReadPixels(0, 0, kMapW, kMapH, 0x8D99 /* RGBA_INTEGER */, 0x1405 /* UNSIGNED_INT */, px.data());
  const bool ok = g_.GetError() == NO_ERROR_;
  g_.bind_fbo(FRAMEBUFFER, 0);
  g_.DeleteFramebuffers(1, &fbo);
  if (!ok) return false;
  out.resize(px.size());
  for (size_t i = 0; i < px.size(); ++i) out[i] = uint8_t(px[i]);
  return true;
}

void ShaderGl::clear_programs() {
  for (Prog& p : progs_) if (p.id) g_.DeleteProgram(p.id);
  progs_.clear();
  by_hash_.clear(); see_box_[0] = see_box_[1] = see_box_[2] = -1; see_clr_[0] = see_clr_[1] = see_clr_[2] = -1; see_prog_ = -1; see_prog_e_ = -1; see_prog_f_ = -1; for (int k = 0; k < 3; ++k) aimc_prog_[k] = aimed_prog_[k] = -1; see_key_valid_ = false;
  pend_valid_ = false; pend_plane_ = false; pend_away_ = false; pend_snap_ = false; pend_snap_tex_ = 0;
}

void ShaderGl::free_all() {
  clear_programs();
  auto del_t = [&](Target& t) {
    if (t.fbo) g_.DeleteFramebuffers(1, &t.fbo);
    if (t.tex) g_.DeleteTextures(1, &t.tex);
    t = Target();
  };
  for (auto& kv : arrays_) for (unsigned& t : kv.second.tex) if (t) { g_.DeleteTextures(1, &t); t = 0; }
  arrays_.clear();
  for (unsigned& t : vox_tex_) if (t) { g_.DeleteTextures(1, &t); t = 0; }
  for (HitT& h : hit_) { if (h.fbo) g_.DeleteFramebuffers(1, &h.fbo); if (h.fbo2) g_.DeleteFramebuffers(1, &h.fbo2); if (h.tex) g_.DeleteTextures(1, &h.tex); if (h.tex2) g_.DeleteTextures(1, &h.tex2); h = HitT(); }
  if (blank_hitb_) { g_.DeleteTextures(1, &blank_hitb_); blank_hitb_ = 0; }
  seen_clear_ = false;
  for (unsigned& t : aim_tex_) if (t) { g_.DeleteTextures(1, &t); t = 0; }
  for (unsigned& t : sun_tex_) if (t) { g_.DeleteTextures(1, &t); t = 0; }
  if (blank_sun_) { g_.DeleteTextures(1, &blank_sun_); blank_sun_ = 0; }
  for (AimT& h : aimc_) { if (h.fbo) g_.DeleteFramebuffers(1, &h.fbo); if (h.tex) g_.DeleteTextures(1, &h.tex); h = AimT(); }
  aim_have_ = false;
  see_ok_ = false;
  for (unsigned& t : map_tex_) if (t) { g_.DeleteTextures(1, &t); t = 0; }
  for (unsigned* t : {&look_tex_, &blank_tex_, &blank_map_, &far_tex_}) if (*t) { g_.DeleteTextures(1, t); *t = 0; }
  far_seen_ = 0;
  for (int& r : vox_rows_) r = 0;
  look_ver_ = -1; vox_display_ = -1; see_key_valid_ = false;
  for (Target& t : e_) del_t(t);
  del_t(p_tmp_); del_t(s_); del_t(o_idx_); del_t(o_lvl_); del_t(last_);
  for (GridT& gt : grids_) grid_free(gt);
  grid_epoch_ = -1;
  if (f_fbo_) { g_.DeleteFramebuffers(1, &f_fbo_); f_fbo_ = 0; }
  if (f_cells_.tex) { g_.DeleteTextures(1, &f_cells_.tex); f_cells_.tex = 0; }
  fuse_failed_ = false; pend_valid_ = false; snap_sent_ = false;
  for (unsigned* t : {&t_sfb_, &t_slp_}) if (*t) { g_.DeleteTextures(1, t); *t = 0; }
  for (PlaneTex& t : planes_) { if (t.tex) g_.DeleteTextures(1, &t.tex); t = PlaneTex(); }
  if (quad_) { g_.DeleteBuffers(1, &quad_); quad_ = 0; }
  if (resolve_.id) g_.DeleteProgram(resolve_.id);
  if (fixup_.id) g_.DeleteProgram(fixup_.id);
  resolve_ = Fixed();
  fixup_ = Fixed();
  if (vs_) { g_.DeleteShader(vs_); vs_ = 0; }
  ready_ = false;
}

void ShaderGl::destroy() {
  if (g_.complete()) free_all();
  ready_ = false;
}

int ShaderGl::add_program(uint64_t hash, const std::string& glsl, const std::vector<std::string>& names, const std::vector<int>& kinds,
                          std::string& err, const std::vector<std::string>& array_names) {
  if (!ready_) { err = "ShaderGl is not ready"; return -1; }
  auto it = by_hash_.find(hash);
  if (it != by_hash_.end()) return it->second;
  Prog p;
  std::string planes_text;   // (only a shader of the picture has the fused main)
  const bool planes = glsl.find("uniform int u_fuse") != std::string::npos && fused_reads_planes(planes_text = glsl);
  if (!link(planes ? planes_text : glsl, p.id, err, true)) return -1;
  auto U = [&](const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  p.u_view = U("u_view");
  p.u_pal0 = U("u_pal0");
  p.u_pal1 = U("u_pal1");
  p.u_pic = U("u_pic");
  for (const std::string& n : names) p.locs.push_back(U(n.c_str()));
  p.kinds = kinds;
  for (const std::string& n : array_names) p.aloc.push_back(U(n.c_str()));
  p.u_vox = U("u_vox");
  p.u_fuse = U("u_fuse"); p.planes_ok = planes; p.u_snap = U("u_snap");
  p.reads_pic = p.u_pic >= 0 && glsl.find("texelFetch(u_pic, ivec2(") != std::string::npos;
  p.snap_ok = glsl.find("texelFetch(u_snap") != std::string::npos || glsl.find("texelFetch(u_pic, p, 0)") != std::string::npos ||
              (p.reads_pic && glsl.find("if (v < 0)") == std::string::npos);   // (the read itself, not the letters: a cart's name such as `menu_snap` is written `e_menu_snap`)
  p.u_plane = U("u_plane"); p.u_away = U("u_away"); p.u_level = U("u_level");
  p.u_planes = U("u_planes"); p.u_lut = U("u_lut");
  p.u_vh = U("u_vh");
  p.u_last = U("u_last");
  p.u_grid[0] = U("u_grid0"); p.u_grid[1] = U("u_grid1"); p.u_grid[2] = U("u_grid2"); p.u_grid[3] = U("u_grid3");
  p.u_ve = U("u_ve[0]");
  p.u_vlook = U("u_vlook"); p.u_aim = U("u_aim"); p.u_hit = U("u_hit"); p.u_hitb = U("u_hitb"); p.u_reach = U("u_reach"); p.u_far = U("u_far");
  p.u_sun = U("u_sun"); p.u_sunp = U("u_sunp[0]");
  p.u_vd[0] = U("u_vdx"); p.u_vd[1] = U("u_vdy"); p.u_vd[2] = U("u_vdz"); p.u_vd[3] = U("u_vdt");
  if (p.u_vox >= 0)
    for (int i = 0; i < 24; ++i) p.u_vcam[i] = U((std::string("u_vcam[") + std::to_string(i) + "]").c_str());
  progs_.push_back(std::move(p));
  const int id = int(progs_.size()) - 1;
  by_hash_[hash] = id;
  return id;
}

// One merge: the cart's framebuffer (or a snapshot of it) with the effective pictures of the first n_valid calls, into dst.
// chan 0 writes the colour index in red, 1 the light in red, 2 both in red and green.
void ShaderGl::resolve(const uint8_t* fb, const uint8_t* lp, bool plane, int n_valid, int chan, const Target& dst, bool away) {
  (void)n_valid;
  g_.UseProgram(resolve_.id);
  bind(0, planes_[planes_at_].tex);
  g_.Uniform1i(resolve_.u_planes, 0);
  for (int i = 0; i < kMaxCalls; ++i) {
    bind(2 + i, e_[slot_of_[i]].tex);   // (call i's picture: its own slot while a before() call is kept, else slot i)
    g_.Uniform1i(resolve_.u_e[i], 2 + i);
    if (resolve_.u_under[i] >= 0) g_.Uniform4f(resolve_.u_under[i], under_[slot_of_[i]][0], under_[slot_of_[i]][1], 0.0f, 0.0f);
  }
  g_.Uniform1i(resolve_.u_plane, plane ? 1 : 0);
  g_.Uniform1i(resolve_.u_chan, chan);
  const bool use_away = away && away_hu_ && away_dz_;
  g_.Uniform1i(resolve_.u_away, use_away ? 1 : 0);
  into(dst, 0, 0, kW, kH);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  (void)lp;
}

// The planes of a picture into one texture (plane_words: a pixel's word). Three copies in turn, so that none is written while the chip still draws from it;
// a copy is sent only the rows that changed since it was last written, and a picture whose planes are those of the picture before sends nothing.
void ShaderGl::send_planes(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz) {
  const bool fresh = plane_words_.empty();
  if (fresh) plane_words_.assign(size_t(kW) * kH, 0);
  bool any = fresh || !planes_[planes_at_].tex;
  for (int y = 0; y < kH; ++y) {
    const size_t at = size_t(y) * kW;
    if (!plane_words(fb + at, lp ? lp + at : nullptr, hu ? hu + at : nullptr, dz ? dz + at : nullptr, kW, plane_words_.data() + at)) continue;
    any = true;
    for (PlaneTex& t : planes_) t.owed[y] = true;
  }
  if (!any) return;
  planes_at_ = (planes_at_ + 1) % 3;
  PlaneTex& t = planes_[planes_at_];
  if (!t.tex) {
    g_.ActiveTexture(TEXTURE0);
    g_.GenTextures(1, &t.tex);
    g_.BindTexture(TEXTURE_2D, t.tex);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.tex_image(TEXTURE_2D, 0, (GLint)kRGBA32UI, kW / 4, kH, 0, kRGBAInteger, kUnsignedInt, plane_words_.data());
    std::fill(t.owed, t.owed + kH, false);
    return;
  }
  bind(0, t.tex);
  for (int y = 0; y < kH;) {
    if (!t.owed[y]) { ++y; continue; }
    int last = y;
    for (int y1 = y + 1; y1 < kH && y1 - last <= 32; ++y1) if (t.owed[y1]) last = y1;   // (a call costs as much as 32 rows)
    g_.tex_sub(TEXTURE_2D, 0, 0, y, kW / 4, last - y + 1, kRGBAInteger, kUnsignedInt, plane_words_.data() + size_t(y) * kW);
    std::fill(t.owed + y, t.owed + last + 1, false);
    y = last + 1;
  }
}

// The program, its uniforms and the textures of the world, the arrays and the camera for one call (the arrays are uploaded before).
void ShaderGl::set_call_state(const Prog& pr, const CallDesc& c) {
  g_.UseProgram(pr.id);
  g_.Uniform4f(pr.u_view, (float)c.cam_x, (float)c.cam_y, (float)c.frame, (float)c.dl);
  g_.Uniform1i(pr.u_pal0, c.pal0);
  g_.Uniform1i(pr.u_pal1, c.pal1);
  for (int a = 0; a < c.n_arrays && a < int(pr.aloc.size()); ++a) {
    if (pr.aloc[size_t(a)] < 0 || !c.arr_data[a]) continue;
    { ArrTex& at = arrays_[c.arr_id[a]]; bind(11 + a, at.tex[at.cur]); }
    g_.Uniform1i(pr.aloc[size_t(a)], 11 + a);
  }
  if (pr.u_vox >= 0 || pr.u_vh >= 0 || pr.u_vlook >= 0) {   // (a shader that only reads the map of heights, vox_top, has no u_vox left) the block world: the copy the core named, the look table, the sizes, the camera of this call
    bind(8, vox_display_ >= 0 ? vox_tex_[vox_display_] : blank_tex_);
    g_.Uniform1i(pr.u_vox, 8);
    bind(9, look_tex_);
    if (pr.u_vlook >= 0) g_.Uniform1i(pr.u_vlook, 9);
    if (pr.u_vh >= 0) { bind(6, vox_display_ >= 0 ? map_tex_[vox_display_] : blank_map_); g_.Uniform1i(pr.u_vh, 6); }
    for (int i = 0; i < 4; ++i) if (pr.u_vd[i] >= 0) g_.Uniform1i(pr.u_vd[i], vox_dims_[i]);
    if (c.vend && pr.u_ve >= 0 && g_.Uniform1iv) g_.Uniform1iv(pr.u_ve, 8, c.vend);   // an endless world: home, the ready cells, the eye's cell
    if (c.vcam && pr.u_vox >= 0) {   // (the camera's locations are looked up only for a shader that has u_vox) one call for the 24 numbers (J14: 24 driver calls a pass)
      if (pr.u_vcam[0] >= 0 && g_.Uniform1fv) g_.Uniform1fv(pr.u_vcam[0], 24, c.vcam);
      else for (int i = 0; i < 24; ++i) if (pr.u_vcam[i] >= 0) g_.Uniform1f(pr.u_vcam[i], c.vcam[i]);   // (element 0 unused: the others one by one)
    }
  }
  if (pr.u_sun >= 0) {   // the map the call kept (unit 15 is the far map's, which only the walk pass reads: no program has both)
    const bool have = c.sun && c.sun_buf >= 0 && c.sun_buf <= 2 && sun_tex_[c.sun_buf] && c.sun[0] >= 0.5f;
    if (!blank_sun_) { g_.ActiveTexture(TEXTURE0 + 10); g_.GenTextures(1, &blank_sun_); g_.BindTexture(TEXTURE_2D, blank_sun_); g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE); g_.tex_image(TEXTURE_2D, 0, 0x8236, 1, 1, 0, kRedInteger, 0x1405, nullptr); }
    bind(15, have ? sun_tex_[c.sun_buf] : blank_sun_);
    g_.Uniform1i(pr.u_sun, 15);
    if (pr.u_sunp >= 0) { static const float off[9] = {}; g_.Uniform1fv(pr.u_sunp, 9, have ? c.sun : off); }
  }
  {   // vox_see: the walk pass's result (the colour pass) and the aim table (the walk pass); neither needs the block world's other names
    if (pr.u_hit >= 0 && hit_[hit_at_].tex) { bind(5, hit_[hit_at_].tex); g_.Uniform1i(pr.u_hit, 5); }
    if (pr.u_hitb >= 0) {   // vox_behind: the pane and the place the pass with clear blocks wrote (unit 7 is the coarse start's, which only the walk pass reads); zeros when that pass was not drawn
      if (!(seen_clear_ && hit_[hit_at_].tex2) && !blank_hitb_) {
        g_.GenTextures(1, &blank_hitb_); bind(7, blank_hitb_);
        g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
        const std::vector<unsigned> zero(size_t(kW) * kH * 4, 0u);
        g_.tex_image(TEXTURE_2D, 0, (GLint)kRGBA32UI, kW, kH, 0, kRGBAInteger, kUnsignedInt, zero.data());
      }
      bind(7, seen_clear_ && hit_[hit_at_].tex2 ? hit_[hit_at_].tex2 : blank_hitb_); g_.Uniform1i(pr.u_hitb, 7);
    }
    if (pr.u_far >= 0 && far_tex_) { bind(15, far_tex_); g_.Uniform1i(pr.u_far, 15); }   // the far map (an endless world with an @far function)
    if (pr.u_aim >= 0 && c.aim) {   // the aim table (an R32F texture of 20 x 18, four copies in turn)
      if (!aim_tex_[0]) for (unsigned& t : aim_tex_) { g_.GenTextures(1, &t); bind(7, t); g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, CLAMP_TO_EDGE); g_.tex_image(TEXTURE_2D, 0, kR32F, 20, 18, 0, kRedFmt, FLOAT, nullptr); }
      // the table is sent only when it changed (it is all 0 while the aim is off, and a picture's 360 numbers went up every time): the copy in the ring stays
      if (!aim_have_ || std::memcmp(aim_last_, c.aim, sizeof aim_last_) != 0) {
        aim_at_ = (aim_at_ + 1) & 3; bind(7, aim_tex_[aim_at_]); g_.tex_sub(TEXTURE_2D, 0, 0, 0, 20, 18, kRedFmt, FLOAT, c.aim);
        std::memcpy(aim_last_, c.aim, sizeof aim_last_); aim_have_ = true; ++aim_uploads_;
      } else bind(7, aim_tex_[aim_at_]);
      g_.Uniform1i(pr.u_aim, 7);
    }
  }
  for (int k = 0; k < kMaxGrids; ++k)   // the grids (units 1 to 4: no pass of a call binds anything else there)
    if (pr.u_grid[k] >= 0 && grids_[k].tex[grids_[k].cur]) { bind(1 + k, grids_[k].tex[grids_[k].cur]); g_.Uniform1i(pr.u_grid[k], 1 + k); }
  if (pr.u_last >= 0 && last_.tex) { bind(10, last_.tex); g_.Uniform1i(pr.u_last, 10); }   // the picture of the tick before (before / before_light)
  const int n = int(pr.locs.size()) < c.n_uniforms ? int(pr.locs.size()) : c.n_uniforms;
  for (int i = 0; i < n; ++i) {
    if (pr.locs[size_t(i)] < 0) continue;
    uint32_t v = c.uniforms[i];
    if (pr.kinds[size_t(i)] == 0) { float f; std::memcpy(&f, &v, 4); g_.Uniform1f(pr.locs[size_t(i)], f); }
    else g_.Uniform1i(pr.locs[size_t(i)], (GLint)(int32_t)v);
  }
}

static double pace_now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double ShaderGl::pace_now() const { return clock_ ? clock_() : pace_now_ms(); }

void ShaderGl::pace_start(const std::string& dir, const std::string& key, const ShaderPace::Limits& lim) {
  pace_stop();
  if (!ready_ || !g_.can_fence()) return;
  auto str = [&](unsigned name) { const GLubyte* v = g_.GetString(name); return std::string(v ? (const char*)v : ""); };
  const ProgramCache::Key k = ProgramCache::KeyBuilder().add(key).add(str(VERSION)).add(str(RENDERER)).add(str(VENDOR)).done();
  char b[40];
  std::snprintf(b, sizeof b, "%016llx%016llx", (unsigned long long)k.a, (unsigned long long)k.b);
  pace_key_ = b;
  guard_.init(dir);
  const bool locked = guard_.locked(pace_key_);
  ShaderPace::Limits l = lim;
  l.coarse = false;   // coarser pixels (B6) are not built: a step goes straight to every other picture
  pace_ = ShaderPace(l);
  pace_.start(guard_.known_good(pace_key_), locked);
  if (pace_.needs_marker()) guard_.arm(pace_key_);
  pace_on_ = true;
  fence_n_ = 0;
  pace_skipped_ = 0;
  pace_left_ = pace_away_ms_ = 0;
}

void ShaderGl::pace_stop() {
  if (fence_) { g_.DeleteSync(fence_); fence_ = nullptr; }
  if (pace_on_) {
    guard_.disarm();   // a clean end: the marker goes (a run that was off is not locked; only a run that stopped the machine is)
  }
  pace_on_ = false;
}

// A picture in which a program was built says nothing about how long pictures take: the driver builds it in front of the draw (4 to 7 s for a large shader on a small chip, once),
// and may finish the work in the first draw. Counted, that one picture sent the cart to "every other picture" for the seconds after every first start (and for as long as its
// pictures stayed over half the limit), and a second program built later on, for a pass that came into view, could turn the cart's shaders off. So neither that picture nor one
// before it whose fence is still out is judged; the next picture is, so a shader that is really too slow is found one picture later.
bool ShaderGl::pace_void() {
  if (judge_all_ || links_ == pace_links_) return false;
  if (fence_) { g_.DeleteSync(fence_); fence_ = nullptr; }
  return true;
}

void ShaderGl::pace_frame_end() {
  if (!pace_on_) return;
  if (pace_void()) { pace_links_ = links_; return; }
  if (fence_ || !g_.can_fence() || pace_.off()) return;
  // a good shader is asked once in 16 pictures (0.14 ms a fence); an unproven or slowed one every time
  if (pace_.state() == ShaderPace::kGood && pace_.level() == 0 && (++fence_n_ & 15) != 0) return;
  fence_ = g_.FenceSync(SYNC_GPU_COMMANDS_COMPLETE, 0);
  pace_left_ = pace_away_ms_ = 0;
  fence_t_ = render_t0_;   // from the start of render(): a driver that blocks in the draw (Mesa's rasteriser) counts, too
}

// The host's own time is not the chip's. A fence is only seen to be done when somebody looks, and between two looks the host may tick for a second (a land being made), load a cart,
// stand in a menu or be stopped: the picture was done long before. So the host says when it turns away (pace_leave) and every look ends that. A look that finds the chip still at work
// proves that the time until then was the chip's, too; what the host was away after the last such look is taken off.
void ShaderGl::pace_leave() {
  pace_look(true);   // (sent off: a picture that waits in the driver while the host is away would look like one the chip works on)
  if (fence_ && !judge_all_) pace_left_ = pace_now();
}

void ShaderGl::pace_poll() { pace_look(false); }

void ShaderGl::pace_look(bool send) {
  if (pace_left_ > 0) { pace_away_ms_ += pace_now() - pace_left_; pace_left_ = 0; }
  if (!pace_on_ || !fence_ || pace_void()) return;
  const unsigned r = hold_fence_ ? 0u : g_.ClientWaitSync(fence_, send ? 1u /* GL_SYNC_FLUSH_COMMANDS_BIT */ : 0u, 0);   // (0: not done: neither ALREADY_SIGNALED nor CONDITION_SATISFIED)
  if (r != ALREADY_SIGNALED && r != CONDITION_SATISFIED) { pace_away_ms_ = 0; return; }
  const double now = pace_now();
  g_.DeleteSync(fence_);
  fence_ = nullptr;
  const ShaderPace::State before = pace_.state();
  pace_.picture(now - fence_t_ - pace_away_ms_, now);
  pace_away_ms_ = 0;
  if (pace_.take_made_good()) guard_.record_good(pace_key_);
  else if (before != pace_.state() && !pace_.needs_marker() && !pace_.off()) guard_.disarm();
  // a cart with a good record whose picture now takes over a second: the marker is written again, so a machine it stops is known at the next start
  // (it was written only at the cart's start: a shader that behaved for its first 60 pictures was never caught)
  if (pace_.state() == ShaderPace::kBad && !guard_.armed()) guard_.arm(pace_key_);
  if (pace_.off() && !pace_key_.empty() && pace_.state() != ShaderPace::kLocked) { /* off for this run: locked at the end (pace_stop) */ }
}

// vox_see. The engine's own walk, once a call, before the cart's shader: where the ray of each pixel ends (RG32UI)
// A trial: the coarse start of the walk, 20 x 18 pixels of R32UI, three in turn as the walk's own targets
bool ShaderGl::aim_pass(const CallDesc& c, int kind, std::string& err) {
  if (aimc_prog_[kind] < 0) { aimc_prog_[kind] = add_program(0xA1A1A1A1A1A1A0ull + unsigned(kind), aim_text_(kind), {}, {}, err, {}); if (aimc_prog_[kind] < 0) return false; }
  aimc_at_ = (aimc_at_ + 1) % 3; AimT& h = aimc_[aimc_at_];
  if (!h.tex) {
    g_.GenTextures(1, &h.tex); bind(7, h.tex);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.tex_image(TEXTURE_2D, 0, 0x8236, 20, 18, 0, kRedInteger, 0x1405, nullptr);
    g_.GenFramebuffers(1, &h.fbo); g_.bind_fbo(FRAMEBUFFER, h.fbo); g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, h.tex, 0);
    if (g_.CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) { err = "no whole number target for the coarse start"; return false; }
  }
  CallDesc d = c; d.n_uniforms = 0; d.n_arrays = 0;
  bind(7, 0);
  set_call_state(progs_[size_t(aimc_prog_[kind])], d);
  g_.bind_fbo(FRAMEBUFFER, h.fbo); g_.Viewport(0, 0, 20, 18);
  const unsigned none[4] = {0, 0, 0, 0};
  if (g_.can_clear_uint()) g_.ClearBufferuiv(kColorBuf, 0, none);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  return true;
}

bool ShaderGl::see_pass(const CallDesc& c0, std::string& err) {
  if (!see_ok_ || !c0.see || !*c0.see) { err = "vox_see: this context cannot draw the walk pass"; return false; }
  CallDesc c = c0; const int kind = c.see_far ? 2 : c.see_endless ? 1 : 0; const bool aimed = aim_text_ && aimed_text_ && c.vcam;
  if (aimed) { c.see = aimed_text_(kind); if (!*c.see) { err = "the walk with a coarse start has no text"; return false; } }
  int& sp = aimed ? aimed_prog_[kind] : c.see_far ? see_prog_f_ : (c.see_endless ? see_prog_e_ : see_prog_);   // (an endless world's walk pass is a text of its own, and so is one with a far map)
  if (sp < 0) { sp = add_program(aimed ? 0xA1A1A1A1A1A1B0ull + unsigned(kind) : c.see_far ? 0x5EE5EE5EE5EE5F0ull : (c.see_endless ? 0x5EE5EE5EE5EE5EFull : 0x5EE5EE5EE5EE5EEull), c.see, {}, {}, err, {}); if (sp < 0) return false; }   // the same text for every cart: a saved program keeps it
  const int see_prog = sp;
  SeeKey k;
  k.cam_x = c.cam_x; k.cam_y = c.cam_y; k.display = vox_display_; k.prog = see_prog * 8 + (c.see_boxes && *c.see_boxes ? 1 + c.see_alone + (c.see_clear ? 4 : 0) : 0); k.reach = c.see_reach; k.gen = see_gen_;
  std::memcpy(k.dims, vox_dims_, sizeof k.dims);
  if (c.vcam) std::memcpy(k.vcam, c.vcam, sizeof k.vcam);
  if (c.vend) std::memcpy(k.ve, c.vend, sizeof k.ve);
  if (c.aim) std::memcpy(k.aim, c.aim, sizeof k.aim);
  // The pass is the engine's walk of the whole screen (the colour pass reads the pixel it asks for, wherever the call's rectangle is), so it is the same for
  // every call that has this key: a second call, or the next picture, reads the target of the pass drawn last (`see_key_` always describes `hit_[hit_at_]`).
  if (see_skip_on_ && see_key_valid_ && hit_[hit_at_].tex && k.same(see_key_)) { ++see_skips_; return true; }
  see_key_ = k;
  see_key_valid_ = true;
  ++see_draws_;
  const bool boxes = c.see_boxes && *c.see_boxes;
  if (aimed && (!boxes || !c.see_alone) && !aim_pass(c, kind, err)) return false;
  if (!boxes || !c.see_alone)
    if (!see_draw(see_prog, c, aimed, err)) return false;
  seen_clear_ = false;
  if (boxes) {   // the shapes made of boxes, and clear blocks (glass, ice): a second pass over the hits of the first, into the next target (or alone, with the eye in the cell of a shape)
    const bool two = c.see_clear;   // the text with the bend: it writes the pane and the place, too
    int& sb = two ? see_clr_[kind] : see_box_[kind];   // (a text of its own for a bounded world, an endless one and one with a far map: a game may go from one to the other in one run)
    if (sb < 0) { sb = add_program((two ? 0x5EE5EE5EE5EE5F4ull : 0x5EE5EE5EE5EE5F1ull) + unsigned(kind), c.see_boxes, {}, {}, err, {}); if (sb < 0) return false; }
    if (!see_draw(sb, c, false, err, two)) return false;
    seen_clear_ = two;
  }
  return true;
}
// one pass of vox_see into the next of the three targets (the one before is what the second pass reads as u_hit)
bool ShaderGl::see_draw(int prog, const CallDesc& c, bool aimed, std::string& err, bool two) {
  const unsigned first = hit_[hit_at_].tex;
  hit_at_ = (hit_at_ + 1) % 3; HitT& h = hit_[hit_at_];
  if (!h.tex) {
    g_.GenTextures(1, &h.tex); bind(5, h.tex);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.tex_image(TEXTURE_2D, 0, (GLint)kRG32UI, kW, kH, 0, kRGInteger, kUnsignedInt, nullptr);
    g_.GenFramebuffers(1, &h.fbo); g_.bind_fbo(FRAMEBUFFER, h.fbo); g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, h.tex, 0);
    if (g_.CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) { err = "no whole number target for vox_see"; return false; }
  }
  if (two && !h.tex2) {   // the pass with clear blocks writes a second target: the pane and the place of the hit (RGBA32UI), in a framebuffer of its own
    if (!draw_buffers_) { err = "no second target for the pass with clear blocks"; return false; }
    g_.GenTextures(1, &h.tex2); bind(7, h.tex2);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE); g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
    g_.tex_image(TEXTURE_2D, 0, (GLint)kRGBA32UI, kW, kH, 0, kRGBAInteger, kUnsignedInt, nullptr);
    g_.GenFramebuffers(1, &h.fbo2); g_.bind_fbo(FRAMEBUFFER, h.fbo2); g_.FramebufferTexture2D(FRAMEBUFFER, 0x8CE0, TEXTURE_2D, h.tex, 0); g_.FramebufferTexture2D(FRAMEBUFFER, 0x8CE1, TEXTURE_2D, h.tex2, 0);
    const unsigned bufs[2] = {0x8CE0, 0x8CE1}; draw_buffers_(2, bufs);
    if (g_.CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) { err = "no second target for the pass with clear blocks"; return false; }
  }
  const Prog& pr = progs_[size_t(prog)];
  CallDesc d = c; d.n_uniforms = 0; d.n_arrays = 0; if (aimed) d.aim = nullptr;
  bind(5, 0);
  set_call_state(pr, d);
  if (pr.u_hit >= 0) { bind(5, first); g_.Uniform1i(pr.u_hit, 5); }
  if (aimed && pr.u_aim >= 0) { bind(7, aimc_[aimc_at_].tex); g_.Uniform1i(pr.u_aim, 7); }
  if (pr.u_reach >= 0) g_.Uniform1f(pr.u_reach, c.see_reach);
  g_.bind_fbo(FRAMEBUFFER, two ? h.fbo2 : h.fbo); g_.Viewport(0, 0, kW, kH);
  const unsigned none[4] = {0xffffffffu, 0, 0, 0};
  if (see_clear_ && g_.can_clear_uint()) g_.ClearBufferuiv(kColorBuf, 0, none);   // (a ray that finds nothing writes 0xffffffff; the pass writes every pixel itself, so the clear is for measuring only)
  g_.draw(TRIANGLE_STRIP, 0, 4);
  g_.bind_fbo(FRAMEBUFFER, 0);
  return true;
}

void ShaderGl::draw_state() {
  g_.GetError();
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  for (unsigned cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
  g_.ClearColor(0, 0, 0, 1);
}

bool ShaderGl::see_ahead(const CallDesc& c) {
  if (!ready_ || !see_ok_ || !see_skip_on_ || !c.see || !*c.see || (pace_on_ && (pace_.off() || pace_.level() > 0))) return false;
  const int kind = c.see_far ? 2 : c.see_endless ? 1 : 0;
  const bool aimed = aim_text_ && aimed_text_ && c.vcam, boxes = c.see_boxes && *c.see_boxes;
  if ((aimed ? std::min(aimed_prog_[kind], aimc_prog_[kind]) : (c.see_far ? see_prog_f_ : c.see_endless ? see_prog_e_ : see_prog_)) < 0) return false;
  if (boxes && (c.see_clear ? see_clr_[kind] : see_box_[kind]) < 0) return false;
  draw_state();
  std::string err;
  if (see_pass(c, err)) return true;
  see_key_valid_ = false;
  return false;
}

bool ShaderGl::render(const uint8_t* fb, const uint8_t* lp, bool plane, const CallDesc* calls, int n_calls, std::string& err) {
  ++frame_no_;
  if (!ready_ || !fb) { err = "ShaderGl is not ready"; return false; }
  if (pace_on_) {
    render_t0_ = pace_now();
    pace_poll();
    if (pace_.off()) { err = pace_.state() == ShaderPace::kLocked ? "locked: the graphics of this cart stopped the machine last time" : "off: the pictures take too long on this machine"; return false; }
    if (pace_.skip_picture()) { pend_valid_ = false; ++pace_skipped_; return true; }   // the last picture stays (o_idx_, o_lvl_)
  }
  if (n_calls > kMaxCalls) n_calls = kMaxCalls;
  draw_state();

  pend_valid_ = false;
  // before(): a call that reads the picture of the tick before keeps the slot of its number while it shows, and is drawn once; the others take any slot
  // (without before() in the cart: call j draws in slot j, as it always did)
  for (int j = 0; j < kMaxCalls; ++j) slot_of_[j] = j;
  if (keep_last_) {
    bool used[kMaxCalls] = {}, known[kMaxCalls] = {};
    for (int j = 0; j < n_calls; ++j)
      for (int sl = 0; sl < kMaxCalls; ++sl)
        if (calls[j].reads_last && calls[j].serial != 0 && slot_serial_[sl] == calls[j].serial && !used[sl]) { slot_of_[j] = sl; used[sl] = known[j] = true; break; }
    for (int j = 0; j < n_calls; ++j) {
      if (known[j]) continue;
      int sl = 0;
      while (sl < kMaxCalls - 1 && used[sl]) ++sl;
      used[sl] = true; slot_of_[j] = sl;
      slot_serial_[sl] = calls[j].reads_last ? calls[j].serial : 0;
      slot_frozen_[sl] = false;
    }
    for (int sl = 0; sl < kMaxCalls; ++sl) if (!used[sl]) { slot_serial_[sl] = 0; slot_frozen_[sl] = false; }
    // the slots of calls j >= n_calls: whatever is left, so that every sampler of the merge has a texture
    for (int j = n_calls, sl = 0; j < kMaxCalls; ++j) { while (sl < kMaxCalls && used[sl]) ++sl; slot_of_[j] = sl < kMaxCalls ? sl : 0; if (sl < kMaxCalls) used[sl] = true; }
  }
  // (a call with a picture beneath it fuses, too: the fused main reads the game's pixel from the snapshot where the shader returns a negative number)
  if (n_calls == 1 && draw_buffers_ && !keep_last_ && calls[0].fuse_ok && calls[0].prog >= 0 && size_t(calls[0].prog) < progs_.size() &&
      progs_[size_t(calls[0].prog)].u_fuse >= 0 && progs_[size_t(calls[0].prog)].planes_ok && (!calls[0].snap_fb || progs_[size_t(calls[0].prog)].snap_ok) && !reads_grid(progs_[size_t(calls[0].prog)]) && make_fused_target()) {
    // (a rectangle fuses, too: outside it the picture holds plain colours, which the fused main takes as they are)
    // fused: only the uploads now; the display draws the pass (draw_fused) where it draws its first one
    const CallDesc& c = calls[0];
    if (c.see && !see_pass(c, err)) return false;
    const Prog& pr = progs_[size_t(c.prog)];
    for (int a = 0; a < c.n_arrays && a < int(pr.aloc.size()); ++a)
      if (pr.aloc[size_t(a)] >= 0 && c.arr_data[a]) upload_array(c.arr_id[a], c.arr_data[a], c.arr_len[a]);
    pend_plane_ = plane && lp;
    pend_away_ = away_hu_ && away_dz_;
    send_planes(fb, pend_plane_ ? lp : nullptr, pend_away_ ? away_hu_ : nullptr, pend_away_ ? away_dz_ : nullptr);
    pend_snap_ = c.snap_fb != nullptr;
    if (pend_snap_) {
      // The picture as it was at the call. With a light plane: colour and light in one texture, one upload. Without one: the colour alone (a LUMINANCE texture
      // reads as alpha 1, which is light 255, "none"), half the bytes. A picture that is the one sent last is not sent again: a cart that draws the same
      // thing beneath its call in every tick (or nothing at all, and never clears) pays for the snapshot once.
      const size_t n = size_t(kW) * size_t(kH);
      const bool lp = c.plane && c.snap_lp;
      const bool same = snap_sent_ && snap_sent_lp_ == lp && std::memcmp(snap_fb_sent_.data(), c.snap_fb, n) == 0 && (!lp || std::memcmp(snap_lp_sent_.data(), c.snap_lp, n) == 0);
      if (!same) {
        if (lp) {
          snap_il_.resize(n * 2);
          for (size_t i = 0; i < n; ++i) { snap_il_[2 * i] = c.snap_fb[i]; snap_il_[2 * i + 1] = c.snap_lp[i]; }
          bind(10, t_sfb_);
          g_.tex_sub(TEXTURE_2D, 0, 0, 0, kW, kH, kLumAlpha, UNSIGNED_BYTE, snap_il_.data());
          snap_lp_sent_.assign(c.snap_lp, c.snap_lp + n);
        } else {
          bind(10, t_slp_);
          g_.tex_sub(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, c.snap_fb);
        }
        snap_fb_sent_.assign(c.snap_fb, c.snap_fb + n);
        snap_sent_ = true; snap_sent_lp_ = lp;
      }
      pend_snap_tex_ = lp ? t_sfb_ : t_slp_;
    }
    pend_ = c;
    pend_valid_ = true;
    const unsigned e = g_.GetError();
    if (e != NO_ERROR_) { char b[64]; std::snprintf(b, sizeof b, "GL error 0x%x while preparing the fused pass", e); err = b; pend_valid_ = false; return false; }
    return true;
  }

  for (int j = 0; j < n_calls; ++j) {
    const CallDesc& c = calls[j];
    if (c.prog < 0 || size_t(c.prog) >= progs_.size()) continue;
    const int sj = slot_of_[j];
    if (keep_last_ && c.reads_last && slot_frozen_[sj]) continue;   // drawn in its own tick: what it drew stays
    if (c.see && !see_pass(c, err)) return false;
    const Prog& pr = progs_[size_t(c.prog)];
    bool leaves = c.snap_fb != nullptr;
    under_[sj][0] = 0.0f; under_[sj][1] = 255.0f;
    if (leaves && flat_under_ && !pr.reads_pic && c.x1 > c.x0 && c.y1 > c.y0 && c.x0 >= 0 && c.y0 >= 0 && c.x1 <= kW && c.y1 <= kH) {
      // The picture beneath this call is one flat colour (and one light) over the whole of its rectangle, and its shader does not read it: the call is
      // drawn like one with nothing to leave, and the final merge puts that colour where the shader left a pixel (red 16). No snapshot upload, no merge of
      // the picture, no fix-up pass: a call whose value only may be negative costs what it cost before it kept the picture.
      const bool lp = c.plane && c.snap_lp;
      const uint8_t v = c.snap_fb[size_t(c.y0) * kW + size_t(c.x0)], l = lp ? c.snap_lp[size_t(c.y0) * kW + size_t(c.x0)] : uint8_t(255);
      bool flat = v < 16;
      const size_t w = size_t(c.x1 - c.x0);
      for (int y = c.y0; flat && y < c.y1; ++y) {
        const uint8_t* r = c.snap_fb + size_t(y) * kW + size_t(c.x0);
        flat = r[0] == v && std::memcmp(r, r + 1, w - 1) == 0;
        if (flat && lp) { const uint8_t* q = c.snap_lp + size_t(y) * kW + size_t(c.x0); flat = q[0] == l && std::memcmp(q, q + 1, w - 1) == 0; }
      }
      if (flat) { leaves = false; under_[sj][0] = float(v); under_[sj][1] = float(l); }
    }
    if (leaves) {
      // the picture as it was at this call: the snapshot, with the earlier calls' pixels in it merged in
      send_planes(c.snap_fb, c.plane ? c.snap_lp : nullptr, nullptr, nullptr);
      resolve(c.snap_fb, c.snap_lp, c.plane && c.snap_lp, j, 2, s_);
    }
    for (int a = 0; a < c.n_arrays && a < int(pr.aloc.size()); ++a)
      if (pr.aloc[size_t(a)] >= 0 && c.arr_data[a]) upload_array(c.arr_id[a], c.arr_data[a], c.arr_len[a]);
    set_call_state(pr, c);
    if (pr.u_fuse >= 0) g_.Uniform1i(pr.u_fuse, 0);   // today's output (a program of the fused main draws like the old one with this)
    if (pr.u_pic >= 0) {
      bind(0, s_.tex);
      g_.Uniform1i(pr.u_pic, 0);
    }
    const int w = c.x1 - c.x0, h = c.y1 - c.y0;
    if (w <= 0 || h <= 0) continue;
    into(leaves ? p_tmp_ : e_[sj], c.x0, c.y0, w, h);
    g_.draw(TRIANGLE_STRIP, 0, 4);
    if (keep_last_ && c.reads_last) slot_frozen_[sj] = true;
    if (leaves) {
      g_.UseProgram(fixup_.id);
      bind(0, p_tmp_.tex);
      g_.Uniform1i(fixup_.u_p, 0);
      bind(1, s_.tex);
      g_.Uniform1i(fixup_.u_s, 1);
      into(e_[sj], c.x0, c.y0, w, h);
      g_.draw(TRIANGLE_STRIP, 0, 4);
    }
  }
  // the final merge, once for the colour and once for the light
  {
    const bool away = away_hu_ && away_dz_;
    send_planes(fb, plane ? lp : nullptr, away ? away_hu_ : nullptr, away ? away_dz_ : nullptr);
  }
  resolve(fb, lp, plane && lp, n_calls, 0, o_idx_, true);
  resolve(fb, lp, plane && lp, n_calls, 1, o_lvl_, true);
  if (keep_last_ && last_update_) resolve(fb, lp, plane && lp, n_calls, 2, last_, true);   // this picture is the one before for the next tick
  g_.bind_fbo(FRAMEBUFFER, 0);
  const unsigned e = g_.GetError();
  if (e != NO_ERROR_) {
    char b[64];
    std::snprintf(b, sizeof b, "GL error 0x%x while drawing shaders", e);
    err = b;
    return false;
  }
  return true;
}

// ---- grids a shader fills (plan 10.12) ----
// (the fused pass binds its own tables on units 0 to 4, where the grids go: a shader that reads a grid is drawn unfused)
bool ShaderGl::reads_grid(const Prog& p) const { return p.u_grid[0] >= 0 || p.u_grid[1] >= 0 || p.u_grid[2] >= 0 || p.u_grid[3] >= 0; }
namespace { constexpr unsigned kR32UI = 0x8236; }
void ShaderGl::grid_free(GridT& gt) {
  for (int i = 0; i < 2; ++i) {
    if (gt.fbo[i]) g_.DeleteFramebuffers(1, &gt.fbo[i]);
    if (gt.tex[i]) g_.DeleteTextures(1, &gt.tex[i]);
  }
  gt = GridT();
}

void ShaderGl::draw_setup() {
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  for (unsigned cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
}

bool ShaderGl::grid_frame(int epoch, int n, const int* w, const int* h, std::string& err) {
  if (!ready_) { err = "ShaderGl is not ready"; return false; }
  if (n > kMaxGrids) n = kMaxGrids;
  const bool fresh = epoch != grid_epoch_;
  grid_epoch_ = epoch;
  for (int k = 0; k < kMaxGrids; ++k) {
    GridT& gt = grids_[k];
    if (k >= n) { if (gt.tex[0]) grid_free(gt); continue; }
    if (gt.tex[0] && !fresh && gt.w == w[k] && gt.h == h[k]) continue;
    grid_free(gt);
    gt.w = w[k]; gt.h = h[k];
    const std::vector<uint32_t> zero(size_t(gt.w) * size_t(gt.h), 0u);
    g_.GetError();
    for (int i = 0; i < 2; ++i) {
      g_.ActiveTexture(TEXTURE0);
      g_.GenTextures(1, &gt.tex[i]);
      g_.BindTexture(TEXTURE_2D, gt.tex[i]);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)NEAREST);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)NEAREST);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_S, (GLint)CLAMP_TO_EDGE);
      g_.TexParameteri(TEXTURE_2D, TEXTURE_WRAP_T, (GLint)CLAMP_TO_EDGE);
      g_.PixelStorei(UNPACK_ALIGNMENT, 1);
      g_.tex_image(TEXTURE_2D, 0, (GLint)kR32UI, gt.w, gt.h, 0, kRedInteger, kUnsignedInt, zero.data());
      g_.GenFramebuffers(1, &gt.fbo[i]);
      g_.bind_fbo(FRAMEBUFFER, gt.fbo[i]);
      g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, gt.tex[i], 0);
      if (g_.CheckFramebufferStatus(FRAMEBUFFER) != FRAMEBUFFER_COMPLETE) { g_.bind_fbo(FRAMEBUFFER, 0); err = "this context cannot draw into a whole number target (grids)"; return false; }
    }
    g_.bind_fbo(FRAMEBUFFER, 0);
    if (g_.GetError() != NO_ERROR_) { err = "GL error while making a grid"; return false; }
  }
  return true;
}

bool ShaderGl::fill_grid(int k, const CallDesc& c, std::string& err) {
  if (!ready_ || k < 0 || k >= kMaxGrids || !grids_[k].tex[0]) { err = "a fill without a grid"; return false; }
  if (c.prog < 0 || size_t(c.prog) >= progs_.size()) { err = "a fill without a program"; return false; }
  GridT& gt = grids_[k];
  g_.GetError();
  {   // the arrays the grid's shader reads (a `u8` global, a game's own `@grid`), as for a call of the picture
    const Prog& pr = progs_[size_t(c.prog)];
    for (int a = 0; a < c.n_arrays && a < int(pr.aloc.size()); ++a)
      if (pr.aloc[size_t(a)] >= 0 && c.arr_data[a]) upload_array(c.arr_id[a], c.arr_data[a], c.arr_len[a]);
  }
  draw_setup();
  set_call_state(progs_[size_t(c.prog)], c);   // binds every grid (this one too: its current cells, which are what the shader reads of its own) and the globals
  g_.bind_fbo(FRAMEBUFFER, gt.fbo[1 - gt.cur]);
  g_.Viewport(0, 0, gt.w, gt.h);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  g_.bind_fbo(FRAMEBUFFER, 0);
  if (grid_swap_) gt.cur = 1 - gt.cur;
  const unsigned e = g_.GetError();
  if (e != NO_ERROR_) { char b[64]; std::snprintf(b, sizeof b, "GL error 0x%x while filling a grid", e); err = b; return false; }
  return true;
}

bool ShaderGl::read_grid(int k, std::vector<uint32_t>& out) {
  if (!ready_ || k < 0 || k >= kMaxGrids || !grids_[k].tex[0]) return false;
  const GridT& gt = grids_[k];
  std::vector<uint32_t> px(size_t(gt.w) * size_t(gt.h) * 4, 0u);   // (ES 3.0 always reads an unsigned integer target as RGBA_INTEGER)
  g_.bind_fbo(FRAMEBUFFER, gt.fbo[gt.cur]);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  g_.ReadPixels(0, 0, gt.w, gt.h, kRGBAInteger, kUnsignedInt, px.data());
  g_.bind_fbo(FRAMEBUFFER, 0);
  out.resize(size_t(gt.w) * size_t(gt.h));
  for (size_t i = 0; i < out.size(); ++i) out[i] = px[i * 4];
  return g_.GetError() == NO_ERROR_;
}

// ---- the picture of the tick before (plan 10.11) ----
void ShaderGl::last_reset() {
  g_.GetError();
  g_.ClearColor(0, 0, 0, 1);
  g_.bind_fbo(FRAMEBUFFER, last_.fbo);
  g_.Viewport(0, 0, kW, kH);
  g_.Clear(COLOR_BUFFER_BIT);
  g_.bind_fbo(FRAMEBUFFER, 0);
  for (int s = 0; s < kMaxCalls; ++s) { slot_serial_[s] = 0; slot_frozen_[s] = false; }
}

void ShaderGl::last_frame(bool keep, int epoch) {
  keep_last_ = keep;
  if (!ready_) return;
  if (!keep) { last_epoch_ = -1; return; }
  if (epoch != last_epoch_) { last_epoch_ = epoch; last_reset(); }
}

void ShaderGl::keep_plain(const uint8_t* fb, const uint8_t* lp, bool plane) {
  if (!ready_ || !keep_last_ || !fb || !last_update_) return;
  g_.GetError();
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  for (unsigned cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
  g_.ClearColor(0, 0, 0, 1);
  send_planes(fb, plane ? lp : nullptr, nullptr, nullptr);
  for (int j = 0; j < kMaxCalls; ++j) slot_of_[j] = j;
  resolve(fb, lp, plane && lp, 0, 2, last_, false);
  g_.bind_fbo(FRAMEBUFFER, 0);
  g_.GetError();
}

bool ShaderGl::last_read_back(uint8_t* idx, uint8_t* lvl) {
  if (!ready_) return false;
  rb_.resize(size_t(kW) * kH * 4);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  g_.bind_fbo(FRAMEBUFFER, last_.fbo);
  g_.ReadPixels(0, 0, kW, kH, RGBA, UNSIGNED_BYTE, rb_.data());
  for (int i = 0; i < kW * kH; ++i) { idx[i] = rb_[size_t(i) * 4]; lvl[i] = rb_[size_t(i) * 4 + 1]; }
  g_.bind_fbo(FRAMEBUFFER, 0);
  return g_.GetError() == NO_ERROR_;
}

// The fused pass's target: three attachments, made once (false: the context cannot, the frame is drawn as before).
bool ShaderGl::make_fused_target() {
  if (fuse_failed_) return false;   // (a pass that gave an error is not tried again, whether or not its target was made)
  if (f_fbo_) return true;
  f_cells_.tex = make_tex(kW, kH, RGBA, nullptr);
  g_.GenFramebuffers(1, &f_fbo_);
  g_.bind_fbo(FRAMEBUFFER, f_fbo_);
  g_.FramebufferTexture2D(FRAMEBUFFER, 0x8CE0 /* COLOR_ATTACHMENT0 */, TEXTURE_2D, f_cells_.tex, 0);
  g_.FramebufferTexture2D(FRAMEBUFFER, 0x8CE1, TEXTURE_2D, o_idx_.tex, 0);
  g_.FramebufferTexture2D(FRAMEBUFFER, 0x8CE2, TEXTURE_2D, o_lvl_.tex, 0);
  const unsigned bufs[3] = {0x8CE0, 0x8CE1, 0x8CE2};
  draw_buffers_(3, bufs);
  const bool ok = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE && g_.GetError() == NO_ERROR_;
  g_.bind_fbo(FRAMEBUFFER, 0);
  if (!ok) {
    fuse_failed_ = true;
    g_.DeleteFramebuffers(1, &f_fbo_); f_fbo_ = 0;
    g_.DeleteTextures(1, &f_cells_.tex); f_cells_.tex = 0;
  }
  return ok;
}

unsigned ShaderGl::draw_fused(unsigned lut_tex, double level) {
  if (!pend_valid_ || !ready_ || !f_fbo_ || !lut_tex) { pend_valid_ = false; return 0; }
  pend_valid_ = false;
  const CallDesc& c = pend_;
  const Prog& pr = progs_[size_t(c.prog)];
  g_.GetError();
  for (unsigned cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
  g_.ClearColor(0, 0, 0, 1);
  set_call_state(pr, c);
  bind(0, planes_[planes_at_].tex);  if (pr.u_planes >= 0) g_.Uniform1i(pr.u_planes, 0);
  bind(4, lut_tex); if (pr.u_lut >= 0) g_.Uniform1i(pr.u_lut, 4);
  g_.Uniform1i(pr.u_fuse, 1);
  if (pend_snap_) {   // (unit 10: the one nothing else of a fused pass uses; set after set_call_state, which may bind others there)
    bind(10, pend_snap_tex_);
    if (pr.u_snap >= 0) g_.Uniform1i(pr.u_snap, 10);
    if (pr.u_pic >= 0) g_.Uniform1i(pr.u_pic, 10);   // pget reads the same picture (its red is the game's colour)
  }
  if (pr.u_plane >= 0) g_.Uniform1i(pr.u_plane, pend_plane_ ? 1 : 0);
  if (pr.u_away >= 0) g_.Uniform1i(pr.u_away, pend_away_ ? 1 : 0);
  if (pr.u_level >= 0) g_.Uniform1f(pr.u_level, (float)level);
  g_.bind_fbo(FRAMEBUFFER, f_fbo_);
  g_.Viewport(0, 0, kW, kH);
  g_.Clear(COLOR_BUFFER_BIT);
  g_.draw(TRIANGLE_STRIP, 0, 4);
  g_.bind_fbo(FRAMEBUFFER, 0);
  if (g_.GetError() != NO_ERROR_ || force_fused_error_) { fuse_failed_ = true; return 0; }   // not tried again every frame (a driver that errors each time would otherwise draw from the frame before)
  ++fused_frames_;
  return f_cells_.tex;
}

bool ShaderGl::read_back(uint8_t* idx, uint8_t* lvl) {
  if (!ready_) return false;
  rb_.resize(size_t(kW) * kH * 4);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  for (int k = 0; k < 2; ++k) {
    g_.bind_fbo(FRAMEBUFFER, (k == 0 ? o_idx_ : o_lvl_).fbo);
    g_.ReadPixels(0, 0, kW, kH, RGBA, UNSIGNED_BYTE, rb_.data());
    uint8_t* o = k == 0 ? idx : lvl;
    for (int i = 0; i < kW * kH; ++i) o[i] = rb_[size_t(i) * 4];
  }
  g_.bind_fbo(FRAMEBUFFER, 0);
  return g_.GetError() == NO_ERROR_;
}

}  // namespace ember::display
