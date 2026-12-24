// DisplayGl: the native Ember Pocket screen pipeline on OpenGL ES 2.0, a call-for-call port of tools/display/display.js
// (EPD.create / draw) running the SAME GLSL (display_glsl.inc, generated from display.js). No SDL, EGL or GL header: every GL
// call goes through the Gles2 table (gles2_lite.hpp), so a frontend (SDL/kmsdrm today; ANGLE, desktop GL with a #version
// preamble, macOS and iOS later) supplies a context and a loader, and a test supplies a recording table.
//
// What it owns:
//   draw(), draw_gpu()
//              the small passes, from a picture in memory or one already on the GPU: P0 the cells (160x144) and, when something glows, P1..P6 the halo (80x72 / 40x36). They keep their
//              contents, so present() may be called again without a draw().
//   present()  clears a target framebuffer to the bare colour, draws the border texture (if any) where the picture is not, and P7,
//              the picture, straight into the screen rect. Only a rect that is not 160s x 144s (--fit) goes through a composite FBO
//              of that size, blitted LINEAR. The border stays CPU-rasterised by the caller and arrives through set_border /
//              update_border_rect.
// draw() and present() each set every piece of state they need (framebuffer, viewport, program, texture units, vertex buffer)
// and assume nothing left behind by the other. All calls must be made on the thread that owns the GL context.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "display_core.hpp"
#include "gles2_lite.hpp"
#include "halo_cpu.hpp"

namespace ember::display {

// The halo on the processor is opt-in (EMBER_HALO=cpu) until the look gate of plan_ARM_SPEED.md step 2 has the user's yes on the picture pairs;
// anything else (unset, "gpu", any other word) keeps the GPU passes.
inline bool halo_cpu_from_env(const char* e) { return e && std::strcmp(e, "cpu") == 0; }
inline bool halo_cpu_default() { return halo_cpu_from_env(std::getenv("EMBER_HALO")); }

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
  void set_palette(const uint8_t pal64[64], const uint8_t glow32[32] = nullptr, bool rebuild = true) override;
  void set_look(const PresetDef& P_eff, int floor, const uint8_t* lut = nullptr) override;
  void draw(const DrawState& st, const uint8_t* fb, const uint8_t* plane) override;

  // The same for a picture that is already on this GPU, because a shader drew it (display.js st.tex; feat/gpu-shaders). Nothing is
  // uploaded and nothing is read back. How to use it:
  //   - idx and lvl are 160x144 textures of this context (R8, LUMINANCE or any format whose red channel is a byte), NEAREST and
  //     CLAMP_TO_EDGE, row 0 = the top row (a pass that draws them with gl_FragCoord.y = 0 as the top row gives that).
  //   - idx: the palette index 0..15 in red, as a byte (index / 255). lvl: the light plane in red, 0..100, 255 = follow the
  //     backlight st.level; 0 for lvl = there is no light plane (st.plane is not looked at).
  //   - glows = false when the caller knows that nothing on the picture gives off light: the halo passes (P1..P6) are left out. The
  //     display cannot look by itself; true is always right, only dearer.
  //   - then present() as usual. The textures may be drawn into again after draw_gpu(); present() does not read them.
  //   - BLEND, SCISSOR_TEST, DEPTH_TEST, CULL_FACE and DITHER must be off again, and in an ES 3 context no vertex array, sampler or
  //     pixel buffer object bound. Everything else draw() and present() set themselves.
  // ScreenModel does not know such a picture: whoever feeds one also decides when a frame is new, and works out the Calm gain.
  void draw_gpu(const DrawState& st, unsigned idx, unsigned lvl, bool glows);
  // The cart's shader picture (ShaderGl::render) as a standing order: while set, draw() (what ScreenModel calls) draws these two textures through
  // draw_gpu() instead of uploading fb and plane. 0, 0 goes back to the uploads.
  void set_override(unsigned idx_tex, unsigned lvl_tex) { ov_idx_ = idx_tex; ov_lvl_ = lvl_tex; }
  // A cart with a shader always draws the halo while its look has any glow (whether a shader's picture is on the GPU or the core drew it on the
  // CPU): the GPU cannot tell without a read-back whether a cell glows, and the halo pass with nothing to spread is not bit for bit the plain pass.
  // Set once the cart is known (ec_shader_count() > 0); a cart without a shader keeps the exact test (glows()).
  void set_force_bloom(bool on) { force_bloom_ = on; }
  // Where the cells and the halo of a picture in memory (draw() with an fb) are worked out. true (only when EMBER_HALO=cpu is in the environment
  // when the display is made; the default is the GPU passes until the look gate has the user's yes): on the processor, plain C++ in halo_cpu.hpp, two small uploads and no small pass. false: the GPU passes P0..P6. A picture that
  // only exists on the GPU (draw_gpu, a cart with a shader: set_force_bloom) always takes the passes. The two ways make the same picture to within the limits
  // of pocket_display_gl_test; the passes stay as the way for shader pictures and as the fallback.
  void set_halo_cpu(bool on) { halo_cpu_ = on; }
  // The halo of a shader picture on the processor (its own switch, EMBER_SHADER_HALO=cpu in the native frontend, off; an ES 3 context; independent of EMBER_HALO): after the joined pass, the index and
  // light textures are read into pixel buffers (no waiting), the buffer of the frame before is mapped, and HaloCpu works the halo out from that picture, with
  // the pixels the game drew itself taken from this frame. So the halo of what the shader draws trails by one frame (a still scene: at most 2 of 255 off;
  // a moving shader light: more, in few values). Without the joined pass (several calls, a picture under the call, Calm) the passes draw as before.
  // map(target, offset, length, access) and unmap(target) are glMapBufferRange and glUnmapBuffer of the context; null (the default) leaves it off.
  // The pixels a sprite waits on (ec_away_hu, null when unused): the shader may still show through them, so the processor's halo takes them from the frame before.
  void set_shader_away(const uint8_t* hu) { away_hu_ = hu; }
  void set_async_halo(void* (*map)(unsigned, long, long, unsigned), unsigned char (*unmap)(unsigned)) { map_range_ = map; unmap_buffer_ = unmap; }
  bool halo_cpu() const { return halo_cpu_; }
  // The first pass (P0, the cells) of a picture that is already on the GPU (draw_gpu) may be made by someone else, in one pass with the shader that drew
  // the picture (ShaderGl::draw_fused): the hook is called with this frame's colour table and backlight level where P0 would run, after the look and
  // the palette of this frame are in; it returns the texture it drew the cells into (what P0 writes: the shown colour in RGB, the glow in A), or 0 when it
  // did not, and then P0 runs. It must draw into the idx and lvl textures given to draw_gpu too (the halo passes read them) and must leave no
  // framebuffer, program or vertex state the display relies on: the display sets its own again after the call.
  void set_p0_hook(std::function<unsigned(unsigned lut_tex, double level)> h) { p0_hook_ = std::move(h); }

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
  void upload_lut(const uint8_t* lut);
  void cell_uniforms(const Prog& p, double level, double plane);
  void blur(const Target& src, const Target& dst, const BlurPass& b);
  void blit(unsigned tex, const float xf[4]);
  void passes(const DrawState& st, unsigned idx, unsigned lvl, bool glows, bool hook = false);
  void draw_cpu(const DrawState& st, const uint8_t* fb, const uint8_t* plane);
  bool draw_shader_cpu_halo(const DrawState& st, const uint8_t* fb, const uint8_t* plane);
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
  unsigned ov_idx_ = 0, ov_lvl_ = 0;
  std::function<unsigned(unsigned, double)> p0_hook_;
  unsigned cells_src_ = 0;   // the texture P7 reads: the cells target, or what the hook drew, or the processor's cells
  unsigned halo_src_ = 0;    // the halo texture P7 reads: the halo target, or the processor's
  bool halo_cpu_ = halo_cpu_default();
  std::unique_ptr<HaloCpu> hc_;   // made at the first picture of the processor's halo (about 200 KB)
  unsigned cpu_cells_[2] = {}, cpu_halo_[2] = {};   // the uploads, one pair for each of two frames
  int cpu_at_ = 0;
  void* (*map_range_)(unsigned, long, long, unsigned) = nullptr;
  unsigned char (*unmap_buffer_)(unsigned) = nullptr;
  unsigned rb_pbo_[2] = {}, rb_fbo_[2] = {}, rb_tex_[2] = {};   // the read-back of the shader's picture: two buffers take turns
  const uint8_t* away_hu_ = nullptr;
  int rb_at_ = 0;
  bool rb_have_ = false;                          // the buffer of the frame before holds a picture of this shader
  std::vector<uint8_t> rb_idx_, rb_lvl_, mix_idx_, mix_lvl_;
  std::vector<uint32_t> cpu_cells_buf_, cpu_halo_buf_;
  bool force_bloom_ = false, lut_glow_ = false;   // the look has a lit entry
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
  uint8_t glow_[32] = {};
  bool have_look_ = false;
  PresetDef P_ = kPresets[kDefaultPreset];
  int floor_ = 0;
  std::vector<uint8_t> lut_;
};

}  // namespace ember::display
