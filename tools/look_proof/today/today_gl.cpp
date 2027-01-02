// The display as it was before the cheaper look (origin/master 4fdf13db), kept by look_proof to compare against. Do not edit.
// DisplayGl: see display_gl.hpp. A call-for-call port of EPD.create / draw in tools/display/display.js over the Gles2 table.
#include "today_gl.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ember::display::today {

using namespace gl;

namespace {
constexpr int kW = ScreenModel::W, kH = ScreenModel::H;
constexpr int kTexUnitIdx = 0, kTexUnitLut = 1, kTexUnitLvl = 2, kTexUnitB1 = 3, kTexUnitB2 = 4;   // display.js units

// The native-only present shaders. The fragment shader takes display.js's precision header (highp where the driver has it): a bare
// `precision mediump float` is fp16 on some GPUs and cannot address texels exactly at 1920 px.
const char kBlitVS[] =
    "attribute vec2 a_pos; uniform vec4 u_xf; varying vec2 v;"
    " void main() { v = (a_pos * 0.5 + 0.5) * u_xf.xy + u_xf.zw; gl_Position = vec4(a_pos, 0.0, 1.0); }";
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
    err = std::string(type == VERTEX_SHADER ? "vertex" : "fragment") + " shader: " + log;
    g_.DeleteShader(s);
    return false;
  }
  out = s;
  return true;
}

bool DisplayGl::make_prog(const char* what, const std::string& vs, const std::string& fs, Prog& p, std::string& err) {
  unsigned v = 0, f = 0;
  if (!compile(VERTEX_SHADER, vs, v, err)) { err = std::string(what) + ": " + err; return false; }
  if (!compile(FRAGMENT_SHADER, fs, f, err)) { g_.DeleteShader(v); err = std::string(what) + ": " + err; return false; }
  const unsigned id = g_.CreateProgram();
  g_.AttachShader(id, v);
  g_.AttachShader(id, f);
  g_.BindAttribLocation(id, 0, "a_pos");
  g_.LinkProgram(id);
  g_.DeleteShader(v);
  g_.DeleteShader(f);
  GLint ok = 0;
  g_.GetProgramiv(id, LINK_STATUS, &ok);
  if (!ok) {
    GLchar log[1024] = {};
    g_.GetProgramInfoLog(id, (GLsizei)sizeof log - 1, nullptr, log);
    err = std::string(what) + ": link: " + log;
    g_.DeleteProgram(id);
    return false;
  }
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
  g_.TexImage2D(TEXTURE_2D, 0, (GLint)fmt, w, h, 0, fmt, UNSIGNED_BYTE, data);
  return t;
}

void DisplayGl::make_target(Target& t, int w, int h) {
  t.w = w;
  t.h = h;
  t.tex = make_tex(w, h, RGBA, LINEAR, nullptr);
  g_.GenFramebuffers(1, &t.fbo);
  g_.BindFramebuffer(FRAMEBUFFER, t.fbo);
  g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, t.tex, 0);
  t.ok = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.BindFramebuffer(FRAMEBUFFER, 0);
}

void DisplayGl::bind(int unit, unsigned tex) {
  g_.ActiveTexture(TEXTURE0 + (unsigned)unit);
  g_.BindTexture(TEXTURE_2D, tex);
}

// display.js into(): every pass overwrites its whole target, so the clear changes no output; it tells a tile-based GPU (Mali) not
// to load the target's old contents.
void DisplayGl::into(unsigned fbo, int w, int h) {
  g_.BindFramebuffer(FRAMEBUFFER, fbo);
  g_.Viewport(0, 0, w, h);
  g_.Clear(COLOR_BUFFER_BIT);
}

void DisplayGl::bind_quad() {
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  g_.EnableVertexAttribArray(0);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 0, nullptr);
}

bool DisplayGl::init(const Gles2& gl, std::string& err) {
  err.clear();
  if (ready_) destroy();
  g_ = gl;
  if (!g_.complete()) { err = "the GL function table is incomplete"; return false; }
  g_.GetError();   // drop whatever the frontend left behind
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

  std::string e;
  const std::string vs = glsl::kVS;
  if (!make_prog("emit", vs, glsl::kFS_EMIT, emit_, e) || !make_prog("blur", vs, glsl::kFS_BLUR, blur_, e) ||
      !make_prog("composite", vs, glsl::kFS_COMP, comp_, e) ||
      !make_prog("blit", kBlitVS, std::string(glsl::kHEAD) + kBlitFSBody, blit_, e)) {
    err = e;
    free_all();
    return false;
  }
  // uniform locations, looked up once
  auto U = [&](const Prog& p, const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  for (Prog* p : {&emit_, &comp_}) {
    p->u_idx = U(*p, "u_idx"); p->u_lut = U(*p, "u_lut"); p->u_lvl = U(*p, "u_lvl");
    p->u_level = U(*p, "u_level"); p->u_plane = U(*p, "u_plane");
  }
  comp_.u_b1 = U(comp_, "u_b1"); comp_.u_b2 = U(comp_, "u_b2"); comp_.u_s = U(comp_, "u_s"); comp_.u_h = U(comp_, "u_h");
  comp_.u_fx = U(comp_, "u_fx"); comp_.u_gap = U(comp_, "u_gap"); comp_.u_k1 = U(comp_, "u_k1"); comp_.u_k2 = U(comp_, "u_k2");
  comp_.u_vig = U(comp_, "u_vig"); comp_.u_gain = U(comp_, "u_gain");
  blur_.u_tex = U(blur_, "u_tex"); blur_.u_dst = U(blur_, "u_dst"); blur_.u_off = U(blur_, "u_off");
  blur_.u_w0 = U(blur_, "u_w0"); blur_.u_w = U(blur_, "u_w");
  blit_.u_tex = U(blit_, "u_tex"); blit_.u_xf = U(blit_, "u_xf");

  g_.GenBuffers(1, &quad_);
  g_.BindBuffer(ARRAY_BUFFER, quad_);
  const float quad[8] = {-1, -1, 1, -1, -1, 1, 1, 1};   // a_pos at location 0, a TRIANGLE_STRIP over the whole target
  g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)sizeof quad, quad, STATIC_DRAW);
  bind_quad();

  t_idx_ = make_tex(kW, kH, LUMINANCE, NEAREST, nullptr);
  t_lvl_ = make_tex(kW, kH, LUMINANCE, NEAREST, nullptr);
  t_lut_ = make_tex(16, 256, RGBA, NEAREST, nullptr);
  make_target(A_, 80, 72);
  make_target(B_, 80, 72);
  make_target(C_, 40, 36);
  make_target(D_, 40, 36);
  info_.bloom_ok = A_.ok && B_.ok && C_.ok && D_.ok;   // incomplete: composite without bloom
  const uint8_t black[4] = {0, 0, 0, 255};
  t_black_ = make_tex(1, 1, RGBA, NEAREST, black);

  ready_ = true;
  lut_.assign(kLutBytes, 0);
  if (have_look_) upload_lut();
  info_.init_gl_error = g_.GetError();
  return true;
}

void DisplayGl::free_all() {
  auto del_tex = [&](unsigned& t) { if (t) { g_.DeleteTextures(1, &t); t = 0; } };
  auto del_target = [&](Target& t) {
    del_tex(t.tex);
    if (t.fbo) { g_.DeleteFramebuffers(1, &t.fbo); t.fbo = 0; }
    t = Target();
  };
  for (Target* t : {&A_, &B_, &C_, &D_, &comp_t_}) del_target(*t);
  for (unsigned* t : {&t_idx_, &t_lvl_, &t_lut_, &t_black_, &border_tex_}) del_tex(*t);
  if (quad_) { g_.DeleteBuffers(1, &quad_); quad_ = 0; }
  for (Prog* p : {&emit_, &blur_, &comp_, &blit_}) {
    if (p->id) g_.DeleteProgram(p->id);
    *p = Prog();
  }
  comp_s_ = 0;
  comp_ok_ = false;
  has_border_ = false;
  border_w_ = border_h_ = 0;
  ready_ = false;
}

void DisplayGl::destroy() {
  if (g_.complete()) free_all();
  ready_ = false;
}

void DisplayGl::upload_lut() {
  if (!ready_) return;
  build_lut(pal_, P_, floor_, lut_.data());
  bind(kTexUnitIdx, t_lut_);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, 16, 256, RGBA, UNSIGNED_BYTE, lut_.data());
}

void DisplayGl::set_palette(const uint8_t pal64[64]) {
  std::memcpy(pal_, pal64, 64);
  if (have_look_) upload_lut();
}

void DisplayGl::set_look(const PresetDef& P_eff, int floor) {
  P_ = P_eff;
  floor_ = floor;
  have_look_ = true;
  upload_lut();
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
    g_.BindFramebuffer(FRAMEBUFFER, comp_t_.fbo);
    g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, comp_t_.tex, 0);
  } else {
    bind(0, comp_t_.tex);   // the filter and wrap state belong to the texture object and persist
    g_.TexImage2D(TEXTURE_2D, 0, (GLint)RGBA, w, h, 0, RGBA, UNSIGNED_BYTE, nullptr);
    g_.BindFramebuffer(FRAMEBUFFER, comp_t_.fbo);
  }
  comp_ok_ = g_.CheckFramebufferStatus(FRAMEBUFFER) == FRAMEBUFFER_COMPLETE;
  g_.BindFramebuffer(FRAMEBUFFER, 0);
  return comp_ok_;
}

void DisplayGl::cell_uniforms(const Prog& p, double level, double plane) {
  g_.Uniform1i(p.u_idx, kTexUnitIdx);
  g_.Uniform1i(p.u_lut, kTexUnitLut);
  g_.Uniform1i(p.u_lvl, kTexUnitLvl);
  g_.Uniform1f(p.u_level, (float)level);
  g_.Uniform1f(p.u_plane, (float)plane);
}

void DisplayGl::blur(const Target& src, const Target& dst, const BlurPass& b) {
  into(dst.fbo, dst.w, dst.h);
  g_.UseProgram(blur_.id);
  bind(0, src.tex);
  g_.Uniform1i(blur_.u_tex, 0);
  g_.Uniform2f(blur_.u_dst, (float)dst.w, (float)dst.h);
  g_.Uniform2f(blur_.u_off, (float)b.off_x, (float)b.off_y);
  g_.Uniform1f(blur_.u_w0, (float)b.w0);
  g_.Uniform4f(blur_.u_w, (float)b.w[0], (float)b.w[1], (float)b.w[2], (float)b.w[3]);
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
}

void DisplayGl::draw(const DrawState& st_in, const uint8_t* fb, const uint8_t* plane) {
  if (!ready_ || !fb) return;
  DrawState st = st_in;
  if (!ensure_composite(st.s)) return;
  st.plane = st.plane && plane != nullptr;
  const PassPlan pl = plan_passes(st, P_, floor_, info_.bloom_ok);

  bind_quad();
  g_.ClearColor(0, 0, 0, 1);
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  bind(kTexUnitIdx, t_idx_);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, fb);
  if (st.plane) {
    bind(kTexUnitLvl, t_lvl_);
    g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, plane);
  }
  bind(kTexUnitIdx, t_idx_);
  bind(kTexUnitLut, t_lut_);
  bind(kTexUnitLvl, t_lvl_);
  if (pl.bloom) {
    into(A_.fbo, A_.w, A_.h);                                               // P1
    g_.UseProgram(emit_.id);
    cell_uniforms(emit_, pl.u_level, pl.u_plane);
    g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
    const BlurPass old[4] = {{1.0 / 80, 0, pl.w1[0], {pl.w1[1], pl.w1[2], pl.w1[3], pl.w1[4]}}, {0, 1.0 / 72, pl.w1[0], {pl.w1[1], pl.w1[2], pl.w1[3], pl.w1[4]}},
                             {2.0 / 80, 0, pl.w2[0], {pl.w2[1], pl.w2[2], pl.w2[3], pl.w2[4]}}, {0, 1.0 / 36, pl.w2[0], {pl.w2[1], pl.w2[2], pl.w2[3], pl.w2[4]}}};
    blur(A_, B_, old[0]);                                               // P2
    blur(B_, A_, old[1]);                                               // P3: level 1 in A
    if (pl.wide) {
      blur(A_, C_, old[2]);                                             // P4: 2x2 block means, 40x36
      blur(C_, D_, old[3]);                                             // P5: level 2 in D
    }
  }
  into(comp_t_.fbo, comp_t_.w, comp_t_.h);                                  // P6
  g_.UseProgram(comp_.id);
  bind(kTexUnitIdx, t_idx_);
  bind(kTexUnitLut, t_lut_);
  bind(kTexUnitLvl, t_lvl_);
  bind(kTexUnitB1, pl.bloom ? A_.tex : t_black_);
  bind(kTexUnitB2, pl.wide ? D_.tex : t_black_);
  cell_uniforms(comp_, pl.u_level, pl.u_plane);
  g_.Uniform1i(comp_.u_b1, kTexUnitB1);
  g_.Uniform1i(comp_.u_b2, kTexUnitB2);
  g_.Uniform1f(comp_.u_s, (float)pl.u_s);
  g_.Uniform1f(comp_.u_h, (float)pl.u_h);
  g_.Uniform1f(comp_.u_fx, (float)pl.u_fx);
  g_.Uniform1f(comp_.u_gain, (float)pl.u_gain);
  g_.Uniform1f(comp_.u_gap, (float)pl.u_gap);
  g_.Uniform1f(comp_.u_vig, (float)pl.u_vig);
  g_.Uniform1f(comp_.u_k1, (float)pl.u_k1);
  g_.Uniform1f(comp_.u_k2, (float)pl.u_k2);
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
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
    g_.TexImage2D(TEXTURE_2D, 0, (GLint)RGBA, W, H, 0, RGBA, UNSIGNED_BYTE, abgr);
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
  g_.TexSubImage2D(TEXTURE_2D, 0, x0, y0, w, h, RGBA, UNSIGNED_BYTE, scratch_.data());
  return true;
}

void DisplayGl::blit(unsigned tex, const float xf[4]) {
  bind(0, tex);
  g_.Uniform1i(blit_.u_tex, 0);
  g_.Uniform4f(blit_.u_xf, xf[0], xf[1], xf[2], xf[3]);
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
}

void DisplayGl::present(unsigned target_fbo, int W, int H, int x, int y, int w, int h, bool nearest) {
  if (!ready_) return;
  bind_quad();
  g_.BindFramebuffer(FRAMEBUFFER, target_fbo);
  g_.Viewport(0, 0, W, H);
  g_.ClearColor(11.0f / 255.0f, 14.0f / 255.0f, 20.0f / 255.0f, 1.0f);   // spec::kFixedBare
  g_.Clear(COLOR_BUFFER_BIT);
  g_.UseProgram(blit_.id);
  if (has_border_) {
    static const float flip[4] = {1, -1, 0, 1};    // texture row 0 is the window's top row, GL's v = 0 is the bottom
    blit(border_tex_, flip);
  }
  if (comp_ok_ && w > 0 && h > 0) {
    static const float same[4] = {1, 1, 0, 0};     // the composite was rendered "up" already: no flip
    g_.Viewport(x, H - (y + h), w, h);
    bind(0, comp_t_.tex);
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MIN_FILTER, (GLint)(nearest ? NEAREST : LINEAR));
    g_.TexParameteri(TEXTURE_2D, TEXTURE_MAG_FILTER, (GLint)(nearest ? NEAREST : LINEAR));
    blit(comp_t_.tex, same);
  }
}

bool DisplayGl::read_pixels(unsigned fbo, int x, int y, int w, int h, std::vector<uint8_t>& rgba) {
  if (!ready_ || w < 1 || h < 1) return false;
  g_.GetError();
  g_.BindFramebuffer(FRAMEBUFFER, fbo);
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  std::vector<uint8_t> raw((size_t)w * h * 4);
  g_.ReadPixels(x, y, w, h, RGBA, UNSIGNED_BYTE, raw.data());
  if (g_.GetError() != NO_ERROR_) return false;
  rgba.resize(raw.size());
  for (int r = 0; r < h; ++r) std::memcpy(&rgba[(size_t)r * w * 4], &raw[(size_t)(h - 1 - r) * w * 4], (size_t)w * 4);
  return true;
}

}  // namespace ember::display::today
