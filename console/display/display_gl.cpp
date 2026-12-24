// DisplayGl: see display_gl.hpp. A call-for-call port of EPD.create / draw in tools/display/display.js over the Gles2 table.
#include "display_gl.hpp"
#include <chrono>
#include <cstdlib>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ember::display {

using namespace gl;

namespace {
constexpr int kW = ScreenModel::W, kH = ScreenModel::H;
constexpr int kTexUnitIdx = 0, kTexUnitLut = 1, kTexUnitLvl = 2;   // display.js units of P0 and P1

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
  g_.BindAttribLocation(id, 1, "a_loc");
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

void DisplayGl::make_target(Target& t, int w, int h, unsigned filter) {
  t.w = w;
  t.h = h;
  t.tex = make_tex(w, h, RGBA, filter, nullptr);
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

void DisplayGl::bind_vertices() {
  g_.BindBuffer(ARRAY_BUFFER, verts_);
  g_.EnableVertexAttribArray(0);
  g_.EnableVertexAttribArray(1);
  g_.VertexAttribPointer(0, 2, FLOAT, FALSE_, 16, nullptr);
  g_.VertexAttribPointer(1, 2, FLOAT, FALSE_, 16, reinterpret_cast<const void*>(8));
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
  const std::string win = glsl::kVS_WIN;
  if (!make_prog("cells", vs, glsl::kFS_CELLS, cells_p_, e) || !make_prog("emit", vs, glsl::kFS_EMIT, emit_, e) ||
      !make_prog("blur", vs, glsl::kFS_BLUR, blur_, e) || !make_prog("halo", vs, glsl::kFS_HALO, halo_p_, e) ||
      !make_prog("window", win, glsl::kFS_WIN, win_, e) || !make_prog("window without halo", win, glsl::kFS_FLAT, flat_, e) ||
      !make_prog("blit", kBlitVS, std::string(glsl::kHEAD) + kBlitFSBody, blit_, e)) {
    err = e;
    free_all();
    return false;
  }
  // uniform locations, looked up once
  auto U = [&](const Prog& p, const char* n) { return (int)g_.GetUniformLocation(p.id, n); };
  for (Prog* p : {&cells_p_, &emit_}) {
    p->u_idx = U(*p, "u_idx"); p->u_lut = U(*p, "u_lut"); p->u_lvl = U(*p, "u_lvl");
    p->u_level = U(*p, "u_level"); p->u_plane = U(*p, "u_plane");
  }
  blur_.u_tex = U(blur_, "u_tex"); blur_.u_dst = U(blur_, "u_dst"); blur_.u_off = U(blur_, "u_off");
  blur_.u_w0 = U(blur_, "u_w0"); blur_.u_w = U(blur_, "u_w");
  halo_p_.u_b1 = U(halo_p_, "u_b1"); halo_p_.u_b2 = U(halo_p_, "u_b2"); halo_p_.u_k = U(halo_p_, "u_k");
  for (Prog* p : {&win_, &flat_}) { p->u_cells = U(*p, "u_cells"); p->u_v = U(*p, "u_v"); p->u_gap = U(*p, "u_gap"); }
  win_.u_halo = U(win_, "u_halo");
  blit_.u_tex = U(blit_, "u_tex"); blit_.u_xf = U(blit_, "u_xf");

  const std::vector<float> vtx = vertices();
  n_verts_ = (int)(vtx.size() / 4);
  g_.GenBuffers(1, &verts_);
  g_.BindBuffer(ARRAY_BUFFER, verts_);
  g_.BufferData(ARRAY_BUFFER, (GLsizeiptr)(vtx.size() * sizeof(float)), vtx.data(), STATIC_DRAW);
  bind_vertices();

  t_idx_ = make_tex(kW, kH, LUMINANCE, NEAREST, nullptr);
  t_lvl_ = make_tex(kW, kH, LUMINANCE, NEAREST, nullptr);
  t_lut_ = make_tex(16, 256, RGBA, NEAREST, nullptr);
  make_target(A_, 80, 72, LINEAR);
  make_target(B_, 80, 72, LINEAR);
  make_target(C_, 40, 36, LINEAR);
  make_target(D_, 40, 36, LINEAR);
  make_target(halo_, 80, 72, LINEAR);
  make_target(cells_, kW, kH, NEAREST);
  info_.bloom_ok = A_.ok && B_.ok && C_.ok && D_.ok && halo_.ok;   // incomplete: no bloom
  if (!cells_.ok) {
    err = "the 160x144 framebuffer is incomplete";
    free_all();
    return false;
  }
  const uint8_t black[4] = {0, 0, 0, 255};
  t_black_ = make_tex(1, 1, RGBA, NEAREST, black);

  ready_ = true;
  lut_.assign(kLutBytes, 0);
  if (have_look_) upload_lut(nullptr);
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
  for (Target* t : {&A_, &B_, &C_, &D_, &halo_, &cells_, &comp_t_}) del_target(*t);
  if (rb_pbo_[0]) { g_.DeleteBuffers(2, rb_pbo_); g_.DeleteFramebuffers(2, rb_fbo_); for (int i = 0; i < 2; ++i) rb_pbo_[i] = rb_fbo_[i] = rb_tex_[i] = 0; }
  rb_have_ = false;
  for (unsigned* t : {&t_idx_, &t_lvl_, &t_lut_, &t_black_, &border_tex_, &cpu_cells_[0], &cpu_cells_[1], &cpu_halo_[0], &cpu_halo_[1]}) del_tex(*t);
  cells_src_ = halo_src_ = 0;
  if (verts_) { g_.DeleteBuffers(1, &verts_); verts_ = 0; }
  for (Prog* p : {&cells_p_, &emit_, &blur_, &halo_p_, &win_, &flat_, &blit_}) {
    if (p->id) g_.DeleteProgram(p->id);
    *p = Prog();
  }
  comp_s_ = 0;
  comp_ok_ = false;
  drawn_ = false;
  has_border_ = false;
  border_w_ = border_h_ = 0;
  ready_ = false;
}

void DisplayGl::destroy() {
  if (g_.complete()) free_all();
  ready_ = false;
}

void DisplayGl::upload_lut(const uint8_t* lut) {
  if (!ready_) return;
  if (lut) std::memcpy(lut_.data(), lut, kLutBytes);
  else build_lut(pal_, P_, floor_, lut_.data(), glow_);
  lut_glow_ = false;
  for (const uint8_t* e = lut_.data() + 128 * 16 * 4, *end = e + 101 * 16 * 4; e < end && !lut_glow_; e += 4) lut_glow_ = (e[0] | e[1] | e[2]) != 0;
  bind(kTexUnitIdx, t_lut_);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, 16, 256, RGBA, UNSIGNED_BYTE, lut_.data());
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
  if (ov_idx_) {
    // A shader frame has no bytes to look at, so whether a cell glows (the halo passes P1..P6) is not known without reading the picture back, and the
    // look must not change: the halo is drawn. EMBER_SHADER_NOHALO=1 leaves it out, to measure what it costs (that changes the look).
    static const bool no_halo = std::getenv("EMBER_SHADER_NOHALO") != nullptr;
    if (!no_halo && map_range_ && unmap_buffer_ && ready_ && fb && st_in.s >= 1 && draw_shader_cpu_halo(st_in, fb, plane)) return;
    rb_have_ = false;   // a frame the passes drew: the next one has no picture right before it
    draw_gpu(st_in, ov_idx_, ov_lvl_, !no_halo && lut_glow_);
    return;
  }
  rb_have_ = false;   // a frame without the shader's picture: the next one has no picture before it
  if (!ready_ || !fb || st_in.s < 1) return;
  DrawState st = st_in;
  st.plane = st.plane && plane != nullptr;
  st.level = std::max(0, std::min(100, st.level));
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  if (halo_cpu_ && !force_bloom_) { draw_cpu(st, fb, plane); return; }
  bind(kTexUnitIdx, t_idx_);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, fb);
  if (st.plane) {
    bind(kTexUnitLvl, t_lvl_);
    g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, LUMINANCE, UNSIGNED_BYTE, plane);
  }
  passes(st, t_idx_, t_lvl_, st.fx && (force_bloom_ ? lut_glow_ : glows(lut_.data(), fb, st.level, st.plane ? plane : nullptr)));
}

// The picture of a frame in memory without a small pass: the cells (160x144) and, when something glows, the halo (80x72) are worked out by HaloCpu and
// uploaded, and P7 reads them. What P0..P6 would make, to within the limits of pocket_display_gl_test. Two pairs of textures take turns, so an upload does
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
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, kW, kH, RGBA, UNSIGNED_BYTE, cpu_cells_buf_.data());
  cells_src_ = cpu_cells_[cpu_at_];
  halo_src_ = 0;
  if (pl.bloom) {
    bind(0, cpu_halo_[cpu_at_]);
    g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, 80, 72, RGBA, UNSIGNED_BYTE, cpu_halo_buf_.data());
    halo_src_ = cpu_halo_[cpu_at_];
  }
  last_ = pl;
  drawn_ = true;
}

// The halo of a shader picture on the processor, from the picture of the frame before (see set_async_halo). true: the frame is drawn. false: nothing was
// done that the passes do not repeat (the caller draws it with them): no halo needed, or the joined pass did not take the frame.
bool DisplayGl::draw_shader_cpu_halo(const DrawState& st_in, const uint8_t* fb, const uint8_t* plane) {
  if (!p0_hook_ || !lut_glow_ || !ov_lvl_) { rb_have_ = false; return false; }
  DrawState st = st_in;
  st.plane = true;
  st.level = std::max(0, std::min(100, st.level));
  g_.PixelStorei(UNPACK_ALIGNMENT, 1);
  const PassPlan pl = plan_passes(st, P_, floor_, info_.bloom_ok);
  if (!pl.bloom) { rb_have_ = false; return false; }
  const unsigned fused = p0_hook_(t_lut_, pl.u_level);   // the cells, the colour index and the light, in one pass
  if (!fused) { rb_have_ = false; return false; }                                // (the passes then draw P0 from the textures; nothing was consumed twice)
  constexpr unsigned kPackBuffer = 0x88EB, kStreamRead = 0x88E1, kReadOnly = 1;   // PIXEL_PACK_BUFFER, STREAM_READ, MAP_READ_BIT
  const size_t n = (size_t)kW * kH;
  if (!rb_pbo_[0]) {
    g_.GenBuffers(2, rb_pbo_);
    g_.GenFramebuffers(2, rb_fbo_);
    for (int i = 0; i < 2; ++i) {
      g_.BindBuffer(kPackBuffer, rb_pbo_[i]);
      g_.BufferData(kPackBuffer, (long)(n * 8), nullptr, kStreamRead);
    }
    g_.BindBuffer(kPackBuffer, 0);
    rb_idx_.assign(n, 0);
    rb_lvl_.assign(n, 255);
    mix_idx_.assign(n, 0);
    mix_lvl_.assign(n, 255);
  }
  if (!cpu_cells_[0]) {
    for (int i = 0; i < 2; ++i) {
      cpu_cells_[i] = make_tex(kW, kH, RGBA, NEAREST, nullptr);
      cpu_halo_[i] = make_tex(80, 72, RGBA, LINEAR, nullptr);
    }
  }
  if (!hc_) {
    hc_ = std::make_unique<HaloCpu>();
    cpu_cells_buf_.resize(n);
    cpu_halo_buf_.resize(80 * 72);
  }
  // this frame's picture goes into one buffer without waiting; the buffer of the frame before is read now
  const unsigned tex[2] = {ov_idx_, ov_lvl_};
  g_.PixelStorei(PACK_ALIGNMENT, 1);
  g_.BindBuffer(kPackBuffer, rb_pbo_[rb_at_]);
  for (int k = 0; k < 2; ++k) {
    g_.BindFramebuffer(FRAMEBUFFER, rb_fbo_[k]);
    if (rb_tex_[k] != tex[k]) {
      g_.FramebufferTexture2D(FRAMEBUFFER, COLOR_ATTACHMENT0, TEXTURE_2D, tex[k], 0);
      rb_tex_[k] = tex[k];
    }
    g_.ReadPixels(0, 0, kW, kH, RGBA, UNSIGNED_BYTE, reinterpret_cast<void*>((size_t)k * n * 4));
  }
  g_.BindFramebuffer(FRAMEBUFFER, 0);
  const int prev = rb_at_ ^ 1;
  bool got = false;
  if (rb_have_) {
    g_.BindBuffer(kPackBuffer, rb_pbo_[prev]);
    const uint8_t* m = static_cast<const uint8_t*>(map_range_(kPackBuffer, 0, (long)(n * 8), kReadOnly));
    if (m) {
      for (size_t i = 0; i < n; ++i) rb_idx_[i] = m[i * 4];
      m += n * 4;
      for (size_t i = 0; i < n; ++i) rb_lvl_[i] = m[i * 4];
      unmap_buffer_(kPackBuffer);
      got = true;
    }
  }
  g_.BindBuffer(kPackBuffer, 0);
  rb_at_ = prev;
  rb_have_ = true;
  cells_src_ = fused;
  halo_src_ = 0;
  drawn_ = true;
  last_ = pl;
  if (!got) {   // the first frame of this shader (or a lost mapping): the halo from the GPU passes (the joined pass is spent: P0 runs from the textures it drew)
    passes(st, ov_idx_, ov_lvl_, true, true);
    return true;
  }
  // what the game drew itself is known now (a pixel below 16 in its picture); only the shader's own pixels are the frame before
  for (size_t i = 0; i < n; ++i) {
    const bool own = fb[i] < 16 && !(away_hu_ && away_hu_[i] >= 16);
    mix_idx_[i] = own ? fb[i] : rb_idx_[i];
    mix_lvl_[i] = own ? (plane ? plane[i] : 255) : rb_lvl_[i];
  }
  const bool any = hc_->cells(lut_.data(), mix_idx_.data(), st.level, mix_lvl_.data(), cpu_cells_buf_.data(), true);
  if (!any) {
    last_ = plan_passes(st, P_, floor_, false);
    return true;
  }
  hc_->halo(P_, pl.u_k1, pl.u_k2, reinterpret_cast<uint8_t*>(cpu_halo_buf_.data()));
  cpu_at_ ^= 1;
  bind(0, cpu_halo_[cpu_at_]);
  g_.TexSubImage2D(TEXTURE_2D, 0, 0, 0, 80, 72, RGBA, UNSIGNED_BYTE, cpu_halo_buf_.data());
  halo_src_ = cpu_halo_[cpu_at_];
  return true;
}

void DisplayGl::draw_gpu(const DrawState& st_in, unsigned idx, unsigned lvl, bool glows) {
  if (!ready_ || !idx || st_in.s < 1) return;
  DrawState st = st_in;
  st.plane = lvl != 0;
  passes(st, idx, lvl ? lvl : idx, glows, lvl != 0);
}

// P0..P6 from the index and level textures; present() draws P7 from what they leave
void DisplayGl::passes(const DrawState& st, unsigned idx, unsigned lvl, bool glows, bool hook) {
  const PassPlan pl = plan_passes(st, P_, floor_, info_.bloom_ok && glows);
  last_ = pl;
  drawn_ = true;
  const unsigned fused = hook && p0_hook_ ? p0_hook_(t_lut_, pl.u_level) : 0;
  cells_src_ = fused ? fused : cells_.tex;
  halo_src_ = 0;
  bind_vertices();
  g_.ClearColor(0, 0, 0, 1);
  bind(kTexUnitIdx, idx);
  bind(kTexUnitLut, t_lut_);
  bind(kTexUnitLvl, lvl);
  if (!fused) {
    into(cells_.fbo, cells_.w, cells_.h);                                   // P0
    g_.UseProgram(cells_p_.id);
    cell_uniforms(cells_p_, pl.u_level, pl.u_plane);
    g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
  }
  if (!pl.bloom) return;
  into(A_.fbo, A_.w, A_.h);                                                 // P1
  g_.UseProgram(emit_.id);
  cell_uniforms(emit_, pl.u_level, pl.u_plane);
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
  blur(A_, B_, pl.blur[0]);                                                 // P2
  blur(B_, A_, pl.blur[1]);                                                 // P3: level 1 in A
  if (pl.wide) {
    blur(A_, C_, pl.blur[2]);                                               // P4: 2x2 block means, 40x36
    blur(C_, D_, pl.blur[3]);                                               // P5: level 2 in D
  }
  const double k = pl.u_k1 + pl.u_k2;
  into(halo_.fbo, halo_.w, halo_.h);                                        // P6
  g_.UseProgram(halo_p_.id);
  bind(0, A_.tex);
  bind(1, pl.wide ? D_.tex : t_black_);
  g_.Uniform1i(halo_p_.u_b1, 0);
  g_.Uniform1i(halo_p_.u_b2, 1);
  g_.Uniform2f(halo_p_.u_k, (float)(pl.u_k1 / k), (float)(pl.u_k2 / k));
  g_.DrawArrays(TRIANGLE_STRIP, 0, 4);
}

// P7: the picture of the last draw() over the whole viewport in force
void DisplayGl::draw_window() {
  const PassPlan& pl = last_;
  const Prog& p = pl.bloom ? win_ : flat_;
  const bool fx = pl.u_fx > 0;
  g_.UseProgram(p.id);
  bind(0, cells_src_ ? cells_src_ : cells_.tex);
  g_.Uniform1i(p.u_cells, 0);
  if (pl.bloom) {
    bind(1, halo_src_ ? halo_src_ : halo_.tex);
    g_.Uniform1i(p.u_halo, 1);
  }
  g_.Uniform2f(p.u_v, fx ? (float)pl.u_vig : 0.0f, (float)pl.u_gain);
  const double lit = 1 - (fx ? pl.u_gap : 0.0);
  g_.Uniform4f(p.u_gap, (float)(1 / pl.u_s), (float)lit, (float)std::sqrt(lit), (float)(pl.u_k1 + pl.u_k2));
  g_.DrawArrays(TRIANGLES, 4, n_verts_ - 4);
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

// The border texture, only where the picture x, y, w, h is not: four strips, each sampled texel for pixel.
void DisplayGl::draw_border(int W, int H, int x, int y, int w, int h) {
  g_.UseProgram(blit_.id);
  const int strip[4][4] = {{0, 0, W, y}, {0, y + h, W, H - y - h}, {0, y, x, h}, {x + w, y, W - x - w, h}};   // y down
  for (const auto& r : strip) {
    if (r[2] <= 0 || r[3] <= 0) continue;
    g_.Viewport(r[0], H - r[1] - r[3], r[2], r[3]);
    const float xf[4] = {(float)r[2] / W, -(float)r[3] / H, (float)r[0] / W, (float)(r[1] + r[3]) / H};   // texture row 0 is the window's top
    blit(border_tex_, xf);
  }
}

void DisplayGl::present(unsigned target_fbo, int W, int H, int x, int y, int w, int h, bool nearest) {
  if (!ready_) return;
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
  g_.BindFramebuffer(FRAMEBUFFER, target_fbo);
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

}  // namespace ember::display
