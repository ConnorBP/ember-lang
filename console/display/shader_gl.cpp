// ShaderGl: see shader_gl.hpp.
#include "shader_gl.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ember::display {

using namespace gl;

namespace {
const char kVS[] =
    "#version 300 es\n"
    "in vec2 a_pos;\n"
    "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

// Merges the cart's picture with what the shaders drew. A framebuffer value of 16 + j means "call j's pixel here".
const char kResolveFS[] =
    "#version 300 es\n"
    "precision highp float;\nprecision highp int;\n"
    "uniform sampler2D u_fb, u_lp, u_e0, u_e1, u_e2, u_e3, u_e4, u_e5, u_e6, u_e7;\n"
    "uniform int u_plane, u_chan;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  int f = int(texelFetch(u_fb, c, 0).r * 255.0 + 0.5);\n"
    "  float idx = 0.0, lvl = 255.0;\n"
    "  if (f < 16) {\n"
    "    idx = float(f);\n"
    "    if (u_plane != 0) lvl = floor(texelFetch(u_lp, c, 0).r * 255.0 + 0.5);\n"
    "  } else {\n"
    "    int j = f - 16;\n"
    "    vec4 e = vec4(0.0, 1.0, 0.0, 1.0);\n"
    "    if (j == 0) e = texelFetch(u_e0, c, 0);\n"
    "    else if (j == 1) e = texelFetch(u_e1, c, 0);\n"
    "    else if (j == 2) e = texelFetch(u_e2, c, 0);\n"
    "    else if (j == 3) e = texelFetch(u_e3, c, 0);\n"
    "    else if (j == 4) e = texelFetch(u_e4, c, 0);\n"
    "    else if (j == 5) e = texelFetch(u_e5, c, 0);\n"
    "    else if (j == 6) e = texelFetch(u_e6, c, 0);\n"
    "    else if (j == 7) e = texelFetch(u_e7, c, 0);\n"
    "    idx = floor(e.r * 255.0 + 0.5);\n"
    "    lvl = floor(e.g * 255.0 + 0.5);\n"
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
    "  o = p.b > 0.5 ? vec4(s.r, s.g, 0.0, 1.0) : vec4(p.r, p.g, 0.0, 1.0);\n"
    "}\n";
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

bool ShaderGl::link(const std::string& fs, unsigned& id, std::string& err) {
  unsigned f = 0;
  if (!compile(FRAGMENT_SHADER, fs, f, err)) return false;
  const unsigned p = g_.CreateProgram();
  g_.AttachShader(p, vs_);
  g_.AttachShader(p, f);
  g_.BindAttribLocation(p, 0, "a_pos");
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
  g_.TexImage2D(TEXTURE_2D, 0, (GLint)fmt, w, h, 0, fmt, UNSIGNED_BYTE, data);
  return t;
}

bool ShaderGl::make_target(Target& t) {
  t.tex = make_tex(kW, kH, RGBA, nullptr);
  g_.GenFramebuffers(1, &t.fbo);
  g_.BindFramebuffer(FRAMEBUFFER, t.fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, t.tex, 0);
  const bool ok = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.BindFramebuffer(FRAMEBUFFER, 0);
  return ok;
}

void ShaderGl::bind(int unit, unsigned tex) {
  g_.ActiveTexture(TEXTURE0 + (unsigned)unit);
  g_.BindTexture(TEXTURE_2D, tex);
}

// Rendering into a target: the viewport is the rectangle drawn; the clear tells a tile-based GPU not to load the old contents.
void ShaderGl::into(const Target& t, int x, int y, int w, int h) {
  g_.BindFramebuffer(FRAMEBUFFER, t.fbo);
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
  if (!compile(VERTEX_SHADER, kVS, vs_, e)) { err = e; return false; }
  if (!link(kResolveFS, resolve_.id, e) || !link(kFixupFS, fixup_.id, e)) {
    err = e;
    g_.DeleteShader(vs_);
    vs_ = 0;
    return false;
  }
  auto U = [&](unsigned p, const char* n) { return (int)g_.GetUniformLocation(p, n); };
  resolve_.u_fb = U(resolve_.id, "u_fb");
  resolve_.u_lp = U(resolve_.id, "u_lp");
  resolve_.u_plane = U(resolve_.id, "u_plane");
  resolve_.u_chan = U(resolve_.id, "u_chan");
  for (int i = 0; i < kMaxCalls; ++i) resolve_.u_e[i] = U(resolve_.id, (std::string("u_e") + std::to_string(i)).c_str());
  fixup_.u_p = U(fixup_.id, "u_p");
  fixup_.u_s = U(fixup_.id, "u_s");
  g_.GenBuffers(1, &quad_);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
  g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)sizeof quad, quad, STATIC_DRAW);
  t_fb_ = make_tex(kW, kH, LUMINANCE, nullptr);
  t_lp_ = make_tex(kW, kH, LUMINANCE, nullptr);
  t_sfb_ = make_tex(kW, kH, LUMINANCE, nullptr);
  t_slp_ = make_tex(kW, kH, LUMINANCE, nullptr);
  bool ok = true;
  for (Target& t : e_) ok = make_target(t) && ok;
  ok = make_target(p_tmp_) && ok;
  ok = make_target(s_) && ok;
  ok = make_target(o_idx_) && ok;
  ok = make_target(o_lvl_) && ok;
  if (!ok) {
    err = "a 160x144 render target is not complete";
    free_all();
    return false;
  }
  ready_ = true;
  return true;
}

// GL ES 3.0 enums the lite table does not name.
namespace { constexpr unsigned kR8UI = 0x8232, kRedInteger = 0x8D94; constexpr int kRow = 2048; }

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
      g_.TexImage2D(TEXTURE_2D, 0, (GLint)kR8UI, kRow, rows, 0, kRedInteger, UNSIGNED_BYTE, a.shadow[k].data());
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
    g_.TexSubImage2D(TEXTURE_2D, 0, 0, r, kRow, cnt, kRedInteger, UNSIGNED_BYTE, sh.data() + size_t(r) * kRow);
    r = last + 1;
  }
}

void ShaderGl::clear_programs() {
  for (Prog& p : progs_) if (p.id) g_.DeleteProgram(p.id);
  progs_.clear();
  by_hash_.clear();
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
  for (Target& t : e_) del_t(t);
  del_t(p_tmp_); del_t(s_); del_t(o_idx_); del_t(o_lvl_);
  for (unsigned* t : {&t_fb_, &t_lp_, &t_sfb_, &t_slp_}) if (*t) { g_.DeleteTextures(1, t); *t = 0; }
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
  if (!link(glsl, p.id, err)) return -1;
  auto U = [&](const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  p.u_view = U("u_view");
  p.u_pal0 = U("u_pal0");
  p.u_pal1 = U("u_pal1");
  p.u_pic = U("u_pic");
  for (const std::string& n : names) p.locs.push_back(U(n.c_str()));
  p.kinds = kinds;
  for (const std::string& n : array_names) p.aloc.push_back(U(n.c_str()));
  progs_.push_back(std::move(p));
  const int id = int(progs_.size()) - 1;
  by_hash_[hash] = id;
  return id;
}

// One merge: the cart's framebuffer (or a snapshot of it) with the effective pictures of the first n_valid calls, into dst.
// chan 0 writes the colour index in red, 1 the light in red, 2 both in red and green.
void ShaderGl::resolve(const uint8_t* fb, const uint8_t* lp, bool plane, int n_valid, int chan, const Target& dst) {
  (void)n_valid;
  g_.UseProgram(resolve_.id);
  bind(0, fb == nullptr ? t_fb_ : t_fb_);
  g_.Uniform1i(resolve_.u_fb, 0);
  bind(1, t_lp_);
  g_.Uniform1i(resolve_.u_lp, 1);
  for (int i = 0; i < kMaxCalls; ++i) {
    bind(2 + i, e_[i].tex);
    g_.Uniform1i(resolve_.u_e[i], 2 + i);
  }
  g_.Uniform1i(resolve_.u_plane, plane ? 1 : 0);
  g_.Uniform1i(resolve_.u_chan, chan);
  into(dst, 0, 0, kW, kH);
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
  (void)lp;
}

bool ShaderGl::render(const uint8_t* fb, const uint8_t* lp, bool plane, const CallDesc* calls, int n_calls, std::string& err) {
  ++frame_no_;
  if (!ready_ || !fb) { err = "ShaderGl is not ready"; return false; }
  if (n_calls > kMaxCalls) n_calls = kMaxCalls;
  g_.GetError();
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  for (unsigned cap : {DITHER, BLEND, DEPTH_TEST, SCISSOR_TEST, CULL_FACE}) g_.Disable(cap);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
  g_.ClearColor(0, 0, 0, 1);

  for (int j = 0; j < n_calls; ++j) {
    const CallDesc& c = calls[j];
    if (c.prog < 0 || size_t(c.prog) >= progs_.size()) continue;
    const Prog& pr = progs_[size_t(c.prog)];
    const bool leaves = c.snap_fb != nullptr;
    if (leaves) {
      // the picture as it was at this call: the snapshot, with the earlier calls' pixels in it merged in
      bind(0, t_fb_);
      g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, c.snap_fb);
      if (c.plane && c.snap_lp) {
        bind(1, t_lp_);
        g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, c.snap_lp);
      }
      resolve(c.snap_fb, c.snap_lp, c.plane && c.snap_lp, j, 2, s_);
    }
    g_.UseProgram(pr.id);
    g_.Uniform4f(pr.u_view, (float)c.cam_x, (float)c.cam_y, (float)c.frame, (float)c.dl);
    g_.Uniform1i(pr.u_pal0, c.pal0);
    g_.Uniform1i(pr.u_pal1, c.pal1);
    if (pr.u_pic >= 0) {
      bind(0, s_.tex);
      g_.Uniform1i(pr.u_pic, 0);
    }
    for (int a = 0; a < c.n_arrays && a < int(pr.aloc.size()); ++a) {
      if (pr.aloc[size_t(a)] < 0 || !c.arr_data[a]) continue;
      upload_array(c.arr_id[a], c.arr_data[a], c.arr_len[a]);
      { ArrTex& at = arrays_[c.arr_id[a]]; bind(11 + a, at.tex[at.cur]); }
      g_.Uniform1i(pr.aloc[size_t(a)], 11 + a);
    }
    const int n = int(pr.locs.size()) < c.n_uniforms ? int(pr.locs.size()) : c.n_uniforms;
    for (int i = 0; i < n; ++i) {
      if (pr.locs[size_t(i)] < 0) continue;
      uint32_t v = c.uniforms[i];
      if (pr.kinds[size_t(i)] == 0) { float f; std::memcpy(&f, &v, 4); g_.Uniform1f(pr.locs[size_t(i)], f); }
      else g_.Uniform1i(pr.locs[size_t(i)], (GLint)(int32_t)v);
    }
    const int w = c.x1 - c.x0, h = c.y1 - c.y0;
    if (w <= 0 || h <= 0) continue;
    into(leaves ? p_tmp_ : e_[j], c.x0, c.y0, w, h);
    g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
    if (leaves) {
      g_.UseProgram(fixup_.id);
      bind(0, p_tmp_.tex);
      g_.Uniform1i(fixup_.u_p, 0);
      bind(1, s_.tex);
      g_.Uniform1i(fixup_.u_s, 1);
      into(e_[j], c.x0, c.y0, w, h);
      g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
    }
  }
  // the final merge, once for the colour and once for the light
  bind(0, t_fb_);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, fb);
  if (plane && lp) {
    bind(1, t_lp_);
    g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, lp);
  }
  resolve(fb, lp, plane && lp, n_calls, 0, o_idx_);
  resolve(fb, lp, plane && lp, n_calls, 1, o_lvl_);
  g_.BindFramebuffer(FRAMEBUFFER, 0);
  const unsigned e = g_.GetError();
  if (e != NO_ERROR_) {
    char b[64];
    std::snprintf(b, sizeof b, "GL error 0x%x while drawing shaders", e);
    err = b;
    return false;
  }
  return true;
}

bool ShaderGl::read_back(uint8_t* idx, uint8_t* lvl) {
  if (!ready_) return false;
  rb_.resize(size_t(kW) * kH * 4);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  for (int k = 0; k < 2; ++k) {
    g_.BindFramebuffer(FRAMEBUFFER, (k == 0 ? o_idx_ : o_lvl_).fbo);
    g_.ReadPixels(0, 0, kW, kH, RGBA, UNSIGNED_BYTE, rb_.data());
    uint8_t* o = k == 0 ? idx : lvl;
    for (int i = 0; i < kW * kH; ++i) o[i] = rb_[size_t(i) * 4];
  }
  g_.BindFramebuffer(FRAMEBUFFER, 0);
  return g_.GetError() == NO_ERROR_;
}

}  // namespace ember::display
