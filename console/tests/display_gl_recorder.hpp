// A recording OpenGL ES 2.0 table for pocket_display_test: every function of ember::display::gl::Gles2 is a stub that writes the call to
// a log and tracks just enough GL state (active unit, bound textures and framebuffer, viewport, current program, per-program uniform
// values, texture parameters) to describe each pass the way the JS oracle does (tools/display/gen_native_display.cjs "passes"), and to
// lint the calls against strict GLES2. No GL context, no GL headers.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "display_core.hpp"
#include "display_seven.inc"
#include "gles2_lite.hpp"

namespace rec {
using namespace ember::display::gl;

struct Up { std::string role, fmt; int w = 0, h = 0; uint32_t fnv = 0; };
struct DrawRec {
  std::string target, prog;       // target: a role, "canvas" (the composite) or "window"
  int vp[4] = {0, 0, 0, 0};
  std::map<std::string, std::pair<int, std::string>> smp;   // sampler -> (unit, role of the texture bound there)
  std::map<std::string, std::vector<float>> f;
  std::vector<Up> up;             // (not the planes of a picture, which are sent in rows: `holds` says what came of them)
  std::map<std::string, uint32_t> holds;   // the fnv of the whole idx and lvl texture bound at this draw
  int step = 0;
};
struct BlitRec {                  // a draw of the native-only blit program
  unsigned fbo = 0;
  int vp[4] = {0, 0, 0, 0};
  std::string tex;                // "canvas" (the composite) or "border"
  float xf[4] = {0, 0, 0, 0};
  int min_filter = 0, mag_filter = 0;
  float clear[4] = {0, 0, 0, 0};  // the clear colour in force
};
struct BorderUp { int x = 0, y = 0, w = 0, h = 0; uint32_t fnv = 0; };

struct Tex {
  int wrap_s = 0, wrap_t = 0, min = 0, mag = 0, w = 0, h = 0;
  unsigned fmt = 0;
  bool sized = false;
  unsigned fbo = 0;   // the framebuffer it is attached to, 0 = none
  std::vector<uint8_t> lum;   // what a LUMINANCE texture holds
};
struct ProgSt {
  std::string role, vs, fs;
  std::map<std::string, int> ints;
  std::map<std::string, std::vector<float>> floats;
  std::vector<unsigned> shaders;
  int attr0 = 0;
};

struct Rec {
  // scripted behaviour
  std::set<int> fail_status;      // CheckFramebufferStatus call indexes (0-based) answering incomplete
  int max_tex = 4096;
  bool compile_ok = true;
  bool error_on_teximage = false; // the next TexImage2D raises GL_INVALID_VALUE (0x501)
  bool keep_log = true;           // false: no line and no count for each call (a test that makes some ten thousand starts)
  // results
  std::vector<std::string> log;                     // one "Name(args)" line per call
  std::vector<std::string> lint;                    // strict-GLES2 violations
  std::vector<DrawRec> draws;
  std::vector<BlitRec> blits;
  std::vector<BorderUp> border_ups;
  std::vector<Up> pending;
  int step = 0, status_calls = 0, clears = 0;
  std::map<std::string, int> counts;                // calls per function
  // state
  unsigned next_tex = 0, next_fbo = 0, next_prog = 0, next_shader = 0, next_buf = 0;
  std::set<unsigned> live_tex, live_fbo, live_prog, live_shader, live_buf;
  std::map<unsigned, Tex> tex;
  std::map<unsigned, std::string> theirs;           // textures the test made itself -> their role
  std::map<unsigned, ProgSt> prog;
  std::map<unsigned, std::string> shader_src;
  std::map<std::string, int> loc_of;
  std::map<int, std::string> name_of;
  int unit = 0;
  unsigned units[8] = {};
  unsigned fbo = 0, cur_prog = 0;
  int vp[4] = {0, 0, 0, 0};
  float clear_color[4] = {0, 0, 0, 0};
  bool need_clear = false;
  unsigned pending_error = 0;
  std::set<unsigned> disabled;
  unsigned buf = 0;                                 // the vertex buffer bound now
  std::map<unsigned, std::vector<uint8_t>> verts;   // what each vertex buffer holds
  std::map<unsigned, std::array<int, 4>> attr;      // location -> size, stride, offset, enabled
  std::map<unsigned, unsigned> attr_buf;            // location -> the buffer it reads
};
inline Rec* g = nullptr;

inline std::string role_of(unsigned t) {
  static const char* fixed[9] = {"idx", "idx", "lvl", "lvl", "lut", "first", "across", "down", "tab"};   // (the colours and the light of a picture: two copies each)
  if (t == 0) return "none";
  if (t <= 9) return fixed[t - 1];   // init creates the first nine textures in this order
  const auto named = g->theirs.find(t);
  if (named != g->theirs.end()) return named->second;
  return g->tex[t].fbo ? "canvas" : "border";
}
inline std::string fbo_role(unsigned f) {
  if (f == 0) return "window";
  for (auto& kv : g->tex) if (kv.second.fbo == f) return role_of(kv.first);
  return "none";
}
inline void lint(const std::string& s) { g->lint.push_back(s); }
inline void L(const char* fn, std::initializer_list<double> a = {}) {
  if (!g->keep_log) return;
  std::string s = fn;
  s += "(";
  bool first = true;
  for (double v : a) { s += (first ? "" : ",") + std::to_string((long long)v); first = false; }
  g->log.push_back(s + ")");
  g->counts[fn]++;
}
inline size_t bpp(unsigned fmt) { return fmt == LUMINANCE ? 1 : 4; }
inline void check_tex_ready(unsigned t, const char* when) {
  const Tex& x = g->tex[t];
  if (x.wrap_s != (int)CLAMP_TO_EDGE || x.wrap_t != (int)CLAMP_TO_EDGE) lint(std::string(when) + ": texture " + std::to_string(t) + " is not CLAMP_TO_EDGE on S and T");
  if ((x.min != (int)NEAREST && x.min != (int)LINEAR) || (x.mag != (int)NEAREST && x.mag != (int)LINEAR))
    lint(std::string(when) + ": texture " + std::to_string(t) + " has no NEAREST/LINEAR MIN and MAG filters");
}

// ---- the stubs ----------------------------------------------------------------------------------------------------------------
inline void s_ActiveTexture(GLenum t) { L("ActiveTexture", {(double)t}); g->unit = (int)(t - TEXTURE0); if (g->unit < 0 || g->unit > 7) lint("ActiveTexture: unit out of range"); }
inline void s_AttachShader(GLuint p, GLuint s) { L("AttachShader", {(double)p, (double)s}); g->prog[p].shaders.push_back(s); }
inline void s_BindAttribLocation(GLuint p, GLuint i, const GLchar* n) { L("BindAttribLocation", {(double)p, (double)i}); if (!std::strcmp(n, "a_pos") && i == 0) g->prog[p].attr0 = 1; }
inline void s_BindBuffer(GLenum, GLuint b) { L("BindBuffer"); g->buf = b; }
inline void s_BindFramebuffer(GLenum, GLuint f) { L("BindFramebuffer", {(double)f}); g->fbo = f; g->need_clear = true; }
inline void s_BindTexture(GLenum t, GLuint id) { L("BindTexture", {(double)id}); if (t != TEXTURE_2D) lint("BindTexture: not TEXTURE_2D"); g->units[g->unit] = id; }
inline void s_BufferData(GLenum, GLsizeiptr n, const void* d, GLenum) { L("BufferData"); g->verts[g->buf].assign((const uint8_t*)d, (const uint8_t*)d + n); }
inline GLenum s_CheckFramebufferStatus(GLenum) {
  L("CheckFramebufferStatus");
  return g->fail_status.count(g->status_calls++) ? 0x8CD6u : (GLenum)FRAMEBUFFER_COMPLETE;
}
inline void s_Clear(GLbitfield m) { L("Clear", {(double)m}); g->need_clear = false; g->clears++; if (m != COLOR_BUFFER_BIT) lint("Clear: more than the colour buffer"); }
inline void s_ClearColor(GLfloat r, GLfloat gg, GLfloat b, GLfloat a) { L("ClearColor"); g->clear_color[0] = r; g->clear_color[1] = gg; g->clear_color[2] = b; g->clear_color[3] = a; }
inline void s_CompileShader(GLuint) { L("CompileShader"); }
inline GLuint s_CreateProgram() { L("CreateProgram"); g->live_prog.insert(++g->next_prog); return g->next_prog; }
inline GLuint s_CreateShader(GLenum) { L("CreateShader"); g->live_shader.insert(++g->next_shader); return g->next_shader; }
inline void s_DeleteBuffers(GLsizei n, const GLuint* b) { L("DeleteBuffers"); for (int i = 0; i < n; ++i) g->live_buf.erase(b[i]); }
inline void s_DeleteFramebuffers(GLsizei n, const GLuint* b) { L("DeleteFramebuffers"); for (int i = 0; i < n; ++i) g->live_fbo.erase(b[i]); }
inline void s_DeleteProgram(GLuint p) { L("DeleteProgram"); g->live_prog.erase(p); }
inline void s_DeleteShader(GLuint s) { L("DeleteShader"); g->live_shader.erase(s); }
inline void s_DeleteTextures(GLsizei n, const GLuint* b) { L("DeleteTextures"); for (int i = 0; i < n; ++i) g->live_tex.erase(b[i]); }
inline void s_Disable(GLenum c) { L("Disable", {(double)c}); g->disabled.insert(c); }
inline void s_DrawArrays(GLenum mode, GLint first, GLsizei count) {
  L("DrawArrays", {(double)mode, (double)first, (double)count});
  ProgSt& p = g->prog[g->cur_prog];
  const bool strips = p.role == "blit" && mode == TRIANGLES;   // the border: rectangles of two triangles in one draw, from a buffer of corners
  const std::vector<uint8_t>& verts = g->verts[g->attr_buf[0]];
  if (strips ? g->attr[0] != std::array<int, 4>{2, 0, 0, 1}
             : g->attr[0] != std::array<int, 4>{2, 16, 0, 1} || g->attr[1] != std::array<int, 4>{2, 16, 8, 1} || g->attr_buf[0] != g->attr_buf[1])
    lint("DrawArrays: the vertex attributes are not x, y, a, b");
  if (g->need_clear) lint("DrawArrays: no Clear since the last BindFramebuffer");
  for (int u = 0; u < 8; ++u) if (g->units[u]) check_tex_ready(g->units[u], "DrawArrays");
  const bool win = p.role == "win" || p.role == "flat";
  if (strips ? first != 0 || count < 6 || count % 6 != 0 || count != (int)(verts.size() / 8)
      : win ? mode != TRIANGLES || first != 4 || count != (int)(verts.size() / 16) - 4 : mode != TRIANGLE_STRIP || first != 0 || count != 4)
    lint("DrawArrays: wrong vertices for " + p.role);
  if (p.role == "blit") {
    BlitRec b;
    b.fbo = g->fbo;
    std::memcpy(b.vp, g->vp, sizeof b.vp);
    b.tex = role_of(g->units[0]);
    const auto it = p.floats.find("u_xf");
    if (it != p.floats.end() && it->second.size() == 4) std::memcpy(b.xf, it->second.data(), sizeof b.xf);
    b.min_filter = g->tex[g->units[0]].min;
    b.mag_filter = g->tex[g->units[0]].mag;
    std::memcpy(b.clear, g->clear_color, sizeof b.clear);
    if (!strips) { g->blits.push_back(b); return; }
    for (size_t at = 0; at + 48 <= verts.size(); at += 48) {   // each rectangle as if it had been drawn alone: its viewport and its part of the texture
      float q[12];
      std::memcpy(q, verts.data() + at, sizeof q);
      float lo[2] = {q[0], q[1]}, hi[2] = {q[0], q[1]};
      for (int k = 0; k < 12; ++k) { lo[k & 1] = std::min(lo[k & 1], q[k]); hi[k & 1] = std::max(hi[k & 1], q[k]); }
      double area = 0;                                         // both triangles together are the rectangle
      for (int t = 0; t < 2; ++t) { const float* v = q + t * 6; area += std::fabs(double(v[2] - v[0]) * (v[5] - v[1]) - double(v[4] - v[0]) * (v[3] - v[1])) / 2; }
      if (std::fabs(area - double(hi[0] - lo[0]) * (hi[1] - lo[1])) > 1e-5) lint("DrawArrays: a border strip is not a rectangle of two triangles");
      BlitRec r = b;
      for (int k = 0; k < 2; ++k) {
        const double a0 = lo[k] * 0.5 + 0.5, a1 = hi[k] * 0.5 + 0.5, p0 = a0 * b.vp[2 + k], p1 = a1 * b.vp[2 + k];
        if (std::fabs(p0 - std::round(p0)) > 1e-3 || std::fabs(p1 - std::round(p1)) > 1e-3) lint("DrawArrays: a border strip that does not end on a pixel's edge");
        r.vp[k] = b.vp[k] + (int)std::lround(p0);
        r.vp[2 + k] = (int)std::lround(p1 - p0);
        r.xf[k] = (float)(b.xf[k] * (a1 - a0));
        r.xf[2 + k] = (float)(b.xf[2 + k] + b.xf[k] * a0);
      }
      g->blits.push_back(r);
    }
    return;
  }
  DrawRec d;
  d.target = g->fbo == 0 ? "window" : fbo_role(g->fbo);
  std::memcpy(d.vp, g->vp, sizeof d.vp);
  d.prog = p.role;
  static const std::map<std::string, std::vector<std::string>> samplers = {{"first", {"u_idx", "u_lut", "u_lvl"}}, {"across", {"u_src", "u_tab"}}, {"down", {"u_src", "u_tab"}}, {"win", {"u_cells", "u_halo"}}, {"flat", {"u_cells"}}};
  const auto used = samplers.find(p.role);
  for (const std::string& s : used == samplers.end() ? std::vector<std::string>() : used->second) {
    const auto it = p.ints.find(s);
    const int u = it == p.ints.end() ? -1 : it->second;
    d.smp[s] = {u, (u >= 0 && u < 8) ? role_of(g->units[u]) : "none"};
    if (u >= 0 && u < 8 && (d.smp[s].second == "idx" || d.smp[s].second == "lvl")) { const std::vector<uint8_t>& v = g->tex[g->units[u]].lum; d.holds[d.smp[s].second] = ember::display::fnv1a32(v.data(), v.size()); }
  }
  d.f = p.floats;
  d.up = g->pending;
  g->pending.clear();
  d.step = g->step;
  g->draws.push_back(d);
}
inline void s_EnableVertexAttribArray(GLuint i) { L("EnableVertexAttribArray"); g->attr[i][3] = 1; }
inline void s_FramebufferTexture2D(GLenum, GLenum att, GLenum tt, GLuint t, GLint lvl) {
  L("FramebufferTexture2D");
  if (att != COLOR_ATTACHMENT0 || tt != TEXTURE_2D || lvl != 0) lint("FramebufferTexture2D: not COLOR_ATTACHMENT0 / TEXTURE_2D / level 0");
  if (g->tex[t].fmt != RGBA) lint("FramebufferTexture2D: a render target that is not RGBA");
  g->tex[t].fbo = g->fbo;
}
inline void s_GenBuffers(GLsizei, GLuint* b) { L("GenBuffers"); g->live_buf.insert(b[0] = ++g->next_buf); }
inline void s_GenFramebuffers(GLsizei, GLuint* b) { L("GenFramebuffers"); g->live_fbo.insert(b[0] = ++g->next_fbo); }
inline void s_GenTextures(GLsizei, GLuint* b) { L("GenTextures"); g->live_tex.insert(b[0] = ++g->next_tex); g->tex[b[0]] = Tex(); }
inline GLenum s_GetError() { L("GetError"); const unsigned e = g->pending_error; g->pending_error = 0; return e; }
inline void s_GetIntegerv(GLenum p, GLint* v) { L("GetIntegerv"); *v = p == MAX_TEXTURE_SIZE ? g->max_tex : 0; }
inline void s_GetProgramiv(GLuint, GLenum p, GLint* v) { L("GetProgramiv"); *v = p == LINK_STATUS ? 1 : 0; }
inline void s_GetProgramInfoLog(GLuint, GLsizei, GLsizei*, GLchar* b) { L("GetProgramInfoLog"); std::strcpy(b, "rec: link log"); }
inline void s_GetShaderiv(GLuint, GLenum p, GLint* v) { L("GetShaderiv"); *v = p == COMPILE_STATUS ? (g->compile_ok ? 1 : 0) : 0; }
inline void s_GetShaderInfoLog(GLuint, GLsizei, GLsizei*, GLchar* b) { L("GetShaderInfoLog"); std::strcpy(b, "rec: bad shader"); }
inline void s_GetShaderPrecisionFormat(GLenum, GLenum, GLint* r, GLint* p) { L("GetShaderPrecisionFormat"); r[0] = r[1] = 127; *p = 23; }
inline const GLubyte* s_GetString(GLenum n) {
  L("GetString");
  return (const GLubyte*)(n == RENDERER ? "rec renderer" : n == VERSION ? "OpenGL ES 2.0 rec" : "");
}
inline GLint s_GetUniformLocation(GLuint, const GLchar* n) {
  L("GetUniformLocation");
  auto it = g->loc_of.find(n);
  if (it != g->loc_of.end()) return it->second;
  const int id = (int)g->loc_of.size() + 1;
  g->loc_of[n] = id;
  g->name_of[id] = n;
  return id;
}
inline void s_LinkProgram(GLuint p) {
  L("LinkProgram");
  ProgSt& s = g->prog[p];
  for (unsigned sh : s.shaders) {
    const std::string& src = g->shader_src[sh];
    if (src.find("gl_Position") != std::string::npos) s.vs = src; else s.fs = src;
  }
  namespace G = ember::display::glsl;
  namespace O = ember::display::glsl_seven;   // (the seven passes of 2026)
  const std::pair<const char*, const char*> roles[] = {{O::kFS_CELLS, "cells"}, {O::kFS_EMIT, "emission"}, {O::kFS_BLUR, "blur"}, {O::kFS_HALO, "halo"}, {G::kFS_FIRST, "first"}, {G::kFS_ACROSS, "across"}, {G::kFS_DOWN, "down"}, {G::kFS_WIN, "win"}, {G::kFS_FLAT, "flat"}};
  s.role = "blit";
  for (const auto& r : roles) if (s.fs == r.first) s.role = r.second;
}
inline void s_PixelStorei(GLenum p, GLint v) {
  L("PixelStorei", {(double)p, (double)v});
  if ((p != UNPACK_ALIGNMENT && p != PACK_ALIGNMENT) || v != 1) lint("PixelStorei: only UNPACK/PACK_ALIGNMENT 1 is GLES2");
}
inline void s_ReadPixels(GLint, GLint, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void* d) {
  L("ReadPixels", {(double)w, (double)h});
  if (fmt != RGBA || type != UNSIGNED_BYTE) lint("ReadPixels: not RGBA / UNSIGNED_BYTE");
  uint8_t* o = (uint8_t*)d;
  for (int r = 0; r < h; ++r) std::memset(o + (size_t)r * w * 4, r + 1, (size_t)w * 4);   // row r (bottom-up) holds r + 1
}
inline void s_ShaderSource(GLuint s, GLsizei n, const GLchar* const* str, const GLint*) {
  L("ShaderSource");
  std::string all;
  for (int i = 0; i < n; ++i) all += str[i];
  g->shader_src[s] = all;
}
inline void s_TexImage2D(GLenum t, GLint lvl, GLint ifmt, GLsizei w, GLsizei h, GLint border, GLenum fmt, GLenum type, const void*) {
  L("TexImage2D", {(double)w, (double)h});
  if (t != TEXTURE_2D || lvl != 0 || border != 0) lint("TexImage2D: not TEXTURE_2D, level 0, border 0");
  if ((fmt != RGBA && fmt != LUMINANCE) || (GLenum)ifmt != fmt || type != UNSIGNED_BYTE) lint("TexImage2D: format must be RGBA or LUMINANCE (= internal format) with UNSIGNED_BYTE");
  const unsigned id = g->units[g->unit];
  check_tex_ready(id, "TexImage2D");
  Tex& x = g->tex[id];
  x.w = w; x.h = h; x.fmt = fmt; x.sized = true;
  if (g->error_on_teximage) { g->error_on_teximage = false; g->pending_error = 0x501; }
}
inline void s_TexParameteri(GLenum t, GLenum p, GLint v) {
  L("TexParameteri", {(double)p, (double)v});
  Tex& x = g->tex[g->units[g->unit]];
  if (t != TEXTURE_2D) lint("TexParameteri: not TEXTURE_2D");
  if (p == TEXTURE_WRAP_S) x.wrap_s = v;
  else if (p == TEXTURE_WRAP_T) x.wrap_t = v;
  else if (p == TEXTURE_MIN_FILTER) x.min = v;
  else if (p == TEXTURE_MAG_FILTER) x.mag = v;
  else lint("TexParameteri: unexpected pname");
  if ((p == TEXTURE_WRAP_S || p == TEXTURE_WRAP_T) && v != (int)CLAMP_TO_EDGE) lint("TexParameteri: wrap is not CLAMP_TO_EDGE");
  if ((p == TEXTURE_MIN_FILTER || p == TEXTURE_MAG_FILTER) && v != (int)NEAREST && v != (int)LINEAR) lint("TexParameteri: filter is not NEAREST/LINEAR");
}
inline void s_TexSubImage2D(GLenum t, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void* d) {
  L("TexSubImage2D", {(double)x, (double)y, (double)w, (double)h});
  if (t != TEXTURE_2D || lvl != 0) lint("TexSubImage2D: not TEXTURE_2D level 0");
  if ((fmt != RGBA && fmt != LUMINANCE) || type != UNSIGNED_BYTE) lint("TexSubImage2D: format must be RGBA or LUMINANCE with UNSIGNED_BYTE");
  const unsigned id = g->units[g->unit];
  const Tex& tx = g->tex[id];
  if (!tx.sized || x < 0 || y < 0 || x + w > tx.w || y + h > tx.h) lint("TexSubImage2D: outside the texture");
  if (tx.fmt != fmt) lint("TexSubImage2D: format differs from the texture's");
  const uint32_t fnv = ember::display::fnv1a32((const uint8_t*)d, (size_t)w * h * bpp(fmt));
  const std::string role = role_of(id);
  if (role == "border") { g->border_ups.push_back({x, y, w, h, fnv}); return; }
  if (role == "idx" || role == "lvl") {
    std::vector<uint8_t>& v = g->tex[id].lum;
    v.resize(size_t(tx.w) * tx.h, 0xEE);   // (a row that was never sent is not a picture's)
    for (int r = 0; r < h; ++r) std::memcpy(&v[size_t(y + r) * tx.w + x], (const uint8_t*)d + size_t(r) * w, (size_t)w);
    return;
  }
  Up u;
  u.role = role; u.fmt = fmt == LUMINANCE ? "lum" : "rgba"; u.w = w; u.h = h; u.fnv = fnv;
  g->pending.push_back(u);
}
inline void s_Uniform1f(GLint l, GLfloat a) { L("Uniform1f"); g->prog[g->cur_prog].floats[g->name_of[l]] = {a}; }
inline void s_Uniform1i(GLint l, GLint a) { L("Uniform1i"); g->prog[g->cur_prog].ints[g->name_of[l]] = a; }
inline void s_Uniform2f(GLint l, GLfloat a, GLfloat b) { L("Uniform2f"); g->prog[g->cur_prog].floats[g->name_of[l]] = {a, b}; }
inline void s_Uniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { L("Uniform4f"); g->prog[g->cur_prog].floats[g->name_of[l]] = {a, b, c, d}; }
inline void s_UseProgram(GLuint p) { L("UseProgram", {(double)p}); g->cur_prog = p; }
inline void s_VertexAttribPointer(GLuint i, GLint n, GLenum type, GLboolean, GLsizei stride, const void* at) {
  L("VertexAttribPointer");
  if (type != FLOAT) lint("VertexAttribPointer: not FLOAT");
  g->attr[i] = {n, stride, (int)(size_t)at, g->attr[i][3]};
  g->attr_buf[i] = g->buf;
}
inline void s_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) { L("Viewport", {(double)x, (double)y, (double)w, (double)h}); g->vp[0] = x; g->vp[1] = y; g->vp[2] = w; g->vp[3] = h; }

inline Gles2 table() {
  Gles2 t;
#define EMBER_REC_SET(name, ret, args) t.name = s_##name;
  EMBER_GLES2_FUNCS(EMBER_REC_SET)
#undef EMBER_REC_SET
  return t;
}
}  // namespace rec
