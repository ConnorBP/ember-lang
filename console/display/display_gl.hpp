// DisplayGl: the native Ember Pocket screen pipeline on OpenGL ES 2.0, a call-for-call port of tools/display/display.js
// (EPD.create / draw) running the SAME GLSL (display_glsl.inc, generated from display.js). No SDL, EGL or GL header: every GL
// call goes through the Gles2 table (gles2_lite.hpp), so a frontend (SDL/kmsdrm today; ANGLE, desktop GL with a #version
// preamble, macOS and iOS later) supplies a context and a loader, and a test supplies a recording table.
//
// What it owns:
//   draw()     the small passes: P0 the cells (160x144) and, when something glows, P1..P6 the halo (80x72 / 40x36). They keep their
//              contents, so present() may be called again without a draw().
//   present()  clears a target framebuffer to the bare colour, draws the border texture (if any) where the picture is not, and P7,
//              the picture, straight into the screen rect. Only a rect that is not 160s x 144s (--fit) goes through a composite FBO
//              of that size, blitted LINEAR. The border stays CPU-rasterised by the caller and arrives through set_border /
//              update_border_rect.
// draw() and present() each set every piece of state they need (framebuffer, viewport, program, texture units, vertex buffer)
// and assume nothing left behind by the other. All calls must be made on the thread that owns the GL context.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "display_core.hpp"
#include "gles2_lite.hpp"

namespace ember::display {

class DisplayGl : public Sink {
 public:
  struct Info {
    std::string renderer, version;
    bool highp = false;     // the fragment shader has highp floats (GL_FRAGMENT_PRECISION_HIGH)
    int max_tex = 0;
    bool bloom_ok = false;  // the five bloom targets are framebuffer-complete
    unsigned init_gl_error = 0;  // a GL error left over after init (not fatal), 0 = none
  };

  DisplayGl() = default;
  ~DisplayGl() override = default;  // destroy() needs a live context, so the owner calls it explicitly
  DisplayGl(const DisplayGl&) = delete;
  DisplayGl& operator=(const DisplayGl&) = delete;

  // Compile and link the programs, create the textures, targets and vertex buffer. A palette/look set before init is kept and
  // uploaded here. On failure err says why and nothing is left allocated.
  bool init(const gl::Gles2& gl, std::string& err);
  // Free every GL object. Safe when not initialised; call it while the context is still current.
  void destroy();
  bool ready() const { return ready_; }
  const Info& info() const { return info_; }

  // ---- Sink (display.js setPalette / setLook / draw) ----
  void set_palette(const uint8_t pal64[64]) override;
  void set_look(const PresetDef& P_eff, int floor) override;
  void draw(const DrawState& st, const uint8_t* fb, const uint8_t* plane) override;

  // Size the composite to 160s x 144s: only a present() that has to resample the picture needs it, and makes it itself. False when it
  // cannot be made (s < 1, larger than GL_MAX_TEXTURE_SIZE, or the framebuffer is incomplete); such a present() then leaves the
  // picture out.
  bool ensure_composite(int s);
  int composite_scale() const { return comp_ok_ ? comp_s_ : 0; }

  // The window-sized border, ABGR8888 words (bytes R, G, B, A in memory: GL_RGBA / UNSIGNED_BYTE, no swizzle), row 0 = the
  // window's top row. False (and no border) when W or H exceeds GL_MAX_TEXTURE_SIZE or the upload raised a GL error.
  bool set_border(const uint32_t* abgr, int W, int H);
  void clear_border() { has_border_ = false; }
  bool has_border() const { return has_border_; }
  // Re-upload rows y0..y1-1 and columns x0..x1-1 (exclusive ends) of the same W-wide image. The rect is copied into a tight
  // scratch buffer first: GLES2 has no UNPACK_ROW_LENGTH. False when there is no border or the rect is empty / outside it.
  bool update_border_rect(const uint32_t* abgr, int W, int x0, int y0, int x1, int y1);

  // Draw the window into target_fbo (0 = the default framebuffer): viewport (0, 0, W, H), clear to the bare colour (11, 14, 20),
  // the border if one is set, then the picture of the last draw() into the screen rect x, y, w, h (y down from the window's top; the
  // GL viewport y is H - (y + h)). With nearest and w, h = 160s, 144s it is drawn there directly; otherwise the composite is made and
  // sampled NEAREST or LINEAR.
  void present(unsigned target_fbo, int W, int H, int x, int y, int w, int h, bool nearest);

  // Read a rect back from fbo. x, y are GL coordinates (origin bottom-left); rgba receives w*h*4 bytes, rows flipped to
  // top-down. False on a bad size or a GL error.
  bool read_pixels(unsigned fbo, int x, int y, int w, int h, std::vector<uint8_t>& rgba);

 private:
  struct Target { unsigned tex = 0, fbo = 0; int w = 0, h = 0; bool ok = false; };
  struct Prog {
    unsigned id = 0;
    int u_idx = -1, u_lut = -1, u_lvl = -1, u_level = -1, u_plane = -1;   // cell uniforms (cells, emit)
    int u_b1 = -1, u_b2 = -1, u_k = -1;                                    // halo
    int u_cells = -1, u_halo = -1, u_v = -1, u_gap = -1;                   // win, flat
    int u_tex = -1, u_dst = -1, u_off = -1, u_w0 = -1, u_w = -1;          // blur (u_tex also blit)
    int u_xf = -1;                                                         // blit
  };
  bool compile(unsigned type, const std::string& src, unsigned& out, std::string& err);
  bool make_prog(const char* what, const std::string& vs, const std::string& fs, Prog& p, std::string& err);
  unsigned make_tex(int w, int h, unsigned fmt, unsigned filter, const void* data);
  void make_target(Target& t, int w, int h, unsigned filter);
  void bind(int unit, unsigned tex);
  void into(unsigned fbo, int w, int h);
  void bind_vertices();
  void upload_lut();
  void cell_uniforms(const Prog& p, double level, double plane);
  void blur(const Target& src, const Target& dst, const BlurPass& b);
  void blit(unsigned tex, const float xf[4]);
  void draw_window();
  void draw_border(int W, int H, int x, int y, int w, int h);
  void free_all();

  gl::Gles2 g_;
  bool ready_ = false;
  Info info_;
  Prog cells_p_, emit_, blur_, halo_p_, win_, flat_, blit_;
  unsigned verts_ = 0, t_idx_ = 0, t_lvl_ = 0, t_lut_ = 0, t_black_ = 0;
  int n_verts_ = 0;
  Target A_, B_, C_, D_, halo_, cells_, comp_t_;
  int comp_s_ = 0;
  bool comp_ok_ = false;
  PassPlan last_;            // what the last draw() drew, for present()
  bool drawn_ = false;
  unsigned border_tex_ = 0;
  int border_w_ = 0, border_h_ = 0;
  bool has_border_ = false;
  std::vector<uint8_t> scratch_;
  // the look (display.js `pal`, `look`)
  uint8_t pal_[64] = {};
  bool have_look_ = false;
  PresetDef P_ = kPresets[kDefaultPreset];
  int floor_ = 0;
  std::vector<uint8_t> lut_;
};

}  // namespace ember::display
