// DisplayGl: the native Ember Pocket screen pipeline on OpenGL ES 2.0, a call-for-call port of tools/display/display.js
// (EPD.create / draw) running the SAME GLSL (display_glsl.inc, generated from display.js). No SDL, EGL or GL header: every GL
// call goes through the Gles2 table (gles2_lite.hpp), so a frontend (SDL/kmsdrm today; ANGLE, desktop GL with a #version
// preamble, macOS and iOS later) supplies a context and a loader, and a test supplies a recording table.
//
// What it owns:
//   draw(), draw_gpu()
//              the small passes, from a picture in memory or one already on the GPU: P1 the cells (160x144) and, when something glows, the emission beside them, P2 and P3 the halo (80x72). They keep their
//              contents, so present() may be called again without a draw().
//   present()  clears a target framebuffer to the bare colour, draws the border texture (if any) where the picture is not, and P4,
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
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include "display_core.hpp"
#include "gles2_lite.hpp"
#include "halo_cpu.hpp"
#include "halo_trial.hpp"
#include "program_cache.hpp"

namespace ember::display {

// The halo on the processor is opt-in (EMBER_HALO=cpu) until the look gate of plan_ARM_SPEED.md step 2 has the user's yes on the picture pairs;
// anything else (unset, "gpu", "compute", any other word) keeps it on the GPU: in passes, or in one dispatch where the host asks for that (set_halo_compute).
inline bool halo_cpu_from_env(const char* e) { return e && std::strcmp(e, "cpu") == 0; }
inline bool halo_cpu_default() { return halo_cpu_from_env(std::getenv("EMBER_HALO")); }
// Where a host takes the halo in one compute dispatch without trying it first: the chip and driver it was measured and looked at on, a Mali-G31 with the r13p0 driver. Another Mali (an older
// or newer driver, another core, the free driver that also names the chip) is tried once by the program itself (DisplayGl::choose_halo): the comparison sees a wrong halo, the clock a
// slow one, and the note on the card a driver that stops in its compiler.
// EMBER_HALO=compute asks for it on any chip, any other word (gpu, cpu) for none.
inline bool halo_compute_wanted(const char* env, const std::string& renderer, const std::string& version) {
  if (env && *env) return std::strcmp(env, "compute") == 0;
  return renderer.find("Mali-G31") != std::string::npos && version.find(".r13p0-") != std::string::npos;
}
// May the program try the dispatch here? Not where a word was given (EMBER_HALO=try asks for a trial on any chip, also the known one), and not where the processor draws (nothing to win,
// and the tests' pictures must not hang on a measured time).
inline bool halo_trial_wanted(const char* env, const std::string& renderer) {
  if (env && *env) return std::strcmp(env, "try") == 0;
  for (const char* soft : {"llvmpipe", "softpipe", "swrast", "SwiftShader"}) if (renderer.find(soft) != std::string::npos) return false;
  return true;
}

class DisplayGl : public Sink {
 public:
  struct Info {
    std::string renderer, version;
    bool highp = false;     // the fragment shader has highp floats (GL_FRAGMENT_PRECISION_HIGH)
    int max_tex = 0;
    bool bloom_ok = false;  // the halo's targets are framebuffer-complete
    unsigned init_gl_error = 0;  // a GL error left over after init (not fatal), 0 = none
  };

  DisplayGl() = default;
  ~DisplayGl() override = default;  // destroy() needs a live context, so the owner calls it explicitly
  DisplayGl(const DisplayGl&) = delete;
  DisplayGl& operator=(const DisplayGl&) = delete;

  // Compile and link the programs, create the textures, targets and vertex buffer. A palette/look set before init is kept and
  // uploaded here. On failure err says why and nothing is left allocated.
  bool init(const gl::Gles2& gl, std::string& err);
  // Saved programs (the same files as ShaderGl's, program_cache.hpp): call BEFORE init, which then loads each of its programs from a saved
  // binary when one fits (this driver, this build, this text) and else builds it and saves it. An empty dir, or a driver that cannot save
  // programs, leaves things as they were. Nothing here touches GL until init.
  void set_program_cache(const std::string& dir) { want_cache_dir_ = dir; }
  // tests: replaces the driver's three strings in the key (another driver without another machine); empty = the real ones
  void test_driver_id(const std::string& id) { driver_id_ = id; }
  std::string driver_tag() const;                // the driver's name as the saved programs keep it
  bool binary_format_ok(uint32_t format) const;   // a format the driver lists for its program binaries
  struct CacheStats { int loaded = 0, built = 0, stored = 0, refused = 0; double load_ms = 0, build_ms = 0; };
  const CacheStats& cache_stats() const { return cstats_; }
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
  //   - glows = false when the caller knows that nothing on the picture gives off light: the halo passes (P2, P3) are left out. The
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
  // when the display is made; the default is the GPU passes until the look gate has the user's yes): on the processor, plain C++ in halo_cpu.hpp, two small uploads and no small pass. false: the GPU passes P1..P3. A picture that
  // only exists on the GPU (draw_gpu, a cart with a shader: set_force_bloom) always takes the passes. The two ways make the same picture to within the limits
  // of pocket_display_gl_test; the passes stay as the way for shader pictures and as the fallback.
  void set_halo_cpu(bool on) { halo_cpu_ = on; }
  bool halo_cpu() const { return halo_cpu_; }
  // The halo (and the cells when nobody else made them) in one compute dispatch instead of up to three small passes: the same picture (on the handheld up to 1.8 percent
  // of the window's bytes differ, by 1, a few by 2 or 3 of 255; it is nearer to the reference than the passes, which take LINEAR's rounding).
  // Off unless a host turns it on (with the context current, before or after init): every small pass costs the Mali's driver half a millisecond of the processor, elsewhere passes are
  // cheap. A context without compute shaders (under ES 3.1), one that will not build the program, or one whose dispatch does not draw what its passes draw (compared
  // once, on a made-up picture) keeps the passes: halo_compute_on() says which way it went.
  void set_halo_compute(bool on);
  // The same decided by this chip itself, called once after init. Passes: no dispatch. Known: it was measured on this chip and driver (halo_compute_wanted): compared with the passes at the
  // first start. Try: a chip nobody has tried. One start there tries it: the picture against the passes', then the time of both ways, and takes it only when it is the same picture and
  // clearly cheaper. `dir`: the folder of the saved programs, where the answer is noted for this driver and these programs, so that every later start only reads it, and where "trying" stands
  // while it goes on and until the first pictures of the game are drawn: a start that finds that (the driver hung, the program was ended) keeps the passes for good (halo_trial.hpp). No folder, no room: no trial. True: the dispatch draws.
  enum class HaloWay { Passes, Known, Try };
  bool choose_halo(HaloWay way, const std::string& dir);
  // The dispatch is new here (its first kTrialPictures pictures) and something happened that it may have caused, a lost context: the passes from the next start on.
  void give_up_halo(const char* why);
  static constexpr int kTrialPictures = 60;
  const std::string& halo_why() const { return halo_why_; }                                    // why, in words for the log
  void test_halo_clock(std::function<double(bool cpu)> ms) { halo_clock_ = std::move(ms); }    // tests: the trial's clocks in ms, the wall's and this thread's
  bool halo_compute_on() const { return halo_cs_ && cs_state_ > 0; }
  // The context has compute shaders, and the dispatch still is not used: its program was not built, a GL error, or the comparison at the start found it apart from
  // the passes (halo_compute_apart(): by how much of 255; -1 before any comparison). A test must not take that for a context without compute shaders.
  bool halo_compute_refused() const { return cs_state_ == -2; }
  int halo_compute_apart() const { return cs_apart_; }
  void test_halo_fault(bool on) { cs_fault_ = on; }   // tests only, before set_halo_compute: a wrong weight in the dispatch, which the comparison must see
  // The cells of a picture that is already on the GPU (draw_gpu) may be made by someone else, in one pass with the shader that drew
  // the picture (ShaderGl::draw_fused): the hook is called with this frame's colour table and backlight level where P1 would run, after the look and
  // the palette of this frame are in; it returns the texture it drew the cells into (what P1 writes: the shown colour in RGB, the glow in A), or 0 when it
  // did not, and then P1 makes them. It must draw into the idx and lvl textures given to draw_gpu too (the halo passes read them) and must leave no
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

  // Make the chip begin with everything drawn so far, the window's picture too, and return at once: called when the program has something else to do (the next tick)
  // before it swaps. glFlush does not do that on the Mali's driver: the passes into textures begin, the window's own pass waits for the swap (measured on the
  // handheld: 6 ms after a flush the swap still took 2.4 ms, after this 0.4). A sync object that is asked with the flush bit does. False without sync objects (ES 2.0).
  bool begin_now();
  // Is the chip through with what begin_now() started? Waits for it at most wait_s seconds (0: asks once and does not wait); true when it is, or when nothing
  // was started. The caller swaps next, which waits for the chip anyway: the wait here only tells how long the chip's rest was.
  bool begun_done(double wait_s = 0.0);

  // Read a rect back from fbo. x, y are GL coordinates (origin bottom-left); rgba receives w*h*4 bytes, rows flipped to
  // top-down. False on a bad size or a GL error.
  bool read_pixels(unsigned fbo, int x, int y, int w, int h, std::vector<uint8_t>& rgba);

 private:
  struct Target { unsigned tex = 0, fbo = 0; int w = 0, h = 0; bool ok = false; };
  struct Prog {
    unsigned id = 0;
    int u_idx = -1, u_lut = -1, u_lvl = -1, u_level = -1, u_plane = -1;   // first
    int u_src = -1, u_tab = -1, u_w0 = -1, u_w = -1, u_k = -1;             // across, down (u_k: down, and the dispatch)
    int u_cells = -1, u_halo = -1, u_wide = -1, u_v = -1, u_gap = -1;      // win, flat
    int u_tex = -1;                                                        // blit
    int u_xf = -1;                                                         // blit
    struct Held { int loc = -1; size_t n = 0; uint8_t v[20] = {}; };
    std::vector<Held> held;                                                // what its uniforms hold
    bool stands(int loc, const void* v, size_t n);                         // true when it holds v already; else it is noted
  };
  void set_i(Prog& p, int loc, int v);                                     // (the program is the one in use)
  void set_f(Prog& p, int loc, std::initializer_list<float> v);
  bool compile(unsigned type, const std::string& src, unsigned& out, std::string& err);
  bool make_prog(const char* what, const std::string& vs, const std::string& fs, Prog& p, std::string& err);
  ProgramCache::Key cache_key(const std::string& vs, const std::string& fs) const;
  bool link_cached(const std::string& vs, const std::string& fs, unsigned& id, std::string& err, const char* what);
  unsigned make_tex(int w, int h, unsigned fmt, unsigned filter, const void* data);
  void make_target(Target& t, int w, int h, unsigned filter);
  void bind(int unit, unsigned tex);
  void into(unsigned fbo, int x, int w, int h);   // the whole target, or from column x on
  void bind_vertices();
  void upload_lut(const uint8_t* lut);
  void upload_table(const PresetDef& P);
  void cell_uniforms(Prog& p, double level, double plane);
  void sum_uniforms(Prog& p, unsigned src, const PassPlan& pl);
  void blit(unsigned tex, const float xf[4]);
  bool can_dispatch();
  bool make_halo_compute(bool compare);
  void made_up_picture(const std::function<void(const PassPlan&)>& f);
  int halo_compute_off();
  void time_halo_ways(HaloTrial::Cost& passes, HaloTrial::Cost& dispatch);
  struct Owed { int first = 144, last = -1; };
  struct Plane {               // the colours or the light of a picture in memory
    unsigned tex[2] = {0, 0};
    Owed owed[2];              // the rows that changed since each of them was written lie between these
    std::vector<uint8_t> have; // the plane that was sent last
    int at = 0;
    unsigned now() const { return tex[at]; }
  };
  void send_plane(Plane& p, int unit, const uint8_t* rows);
  void halo_compute(const PassPlan& pl, unsigned idx, unsigned lvl, bool cells);
  void small_passes(const PassPlan& pl, unsigned idx, unsigned lvl, bool have_cells);
  void passes(const DrawState& st, unsigned idx, unsigned lvl, bool glows, bool hook = false);
  void draw_cpu(const DrawState& st, const uint8_t* fb, const uint8_t* plane);
  void draw_window();
  void draw_border(int W, int H, int x, int y, int w, int h);
  void free_all();

  gl::Gles2 g_;
  bool ready_ = false;
  ProgramCache cache_;
  std::string want_cache_dir_, driver_id_;
  CacheStats cstats_;
  Info info_;
  Prog first_p_, across_p_, down_p_, win_, flat_, blit_;
  unsigned verts_ = 0, t_lut_ = 0, t_tab_ = 0;
  Plane idx_, lvl_;
  double tab_sig_[2] = {-1, -1};   // the blurs t_tab_ was made for
  int n_verts_ = 0;
  Target first_, across_, down_, halo_, comp_t_;
  unsigned ov_idx_ = 0, ov_lvl_ = 0;
  std::function<unsigned(unsigned, double)> p0_hook_;
  unsigned cells_src_ = 0;   // the cells P4 reads, 160x144: what the hook drew, the dispatch's, the processor's; 0: the left of first_
  unsigned halo_src_ = 0;    // the halo P4 reads, 80x72; 0: the left of down_
  bool halo_cpu_ = halo_cpu_default();
  std::unique_ptr<HaloCpu> hc_;   // made at the first picture of the processor's halo (about 200 KB)
  unsigned cpu_cells_[2] = {}, cpu_halo_[2] = {};   // the uploads, one pair for each of two frames
  int cpu_at_ = 0;
  bool halo_cs_ = false;     // the halo in one dispatch is wanted
  int cs_state_ = 0;         // 0 not tried yet, 1 ready, -1 this context has no compute shaders, -2 it has, and the dispatch was refused
  int cs_apart_ = -1;        // what the comparison at the start found
  bool cs_fault_ = false;
  Prog cs_p_;
  int cs_mode_ = -1, cs_glow_ = -1, cs_w1_ = -1, cs_w2_ = -1;
  unsigned cs_buf_ = 0, cs_halo_[2] = {}, cs_cells_[2] = {};   // the work buffer; what the dispatch writes, one pair for each of two frames
  int cs_at_ = 0;
  std::unique_ptr<HaloTrial> trial_;   // a trial that went well and is not noted yet
  int trial_left_ = 0;                 // the pictures until it is
  std::function<double(bool)> halo_clock_;
  std::string halo_why_;
  std::vector<uint32_t> cpu_cells_buf_, cpu_halo_buf_;
  bool force_bloom_ = false, lut_glow_ = false;   // the look has a lit entry
  int glow_mask_ = 0;        // which colours have one, a bit each
  int comp_s_ = 0;
  bool comp_ok_ = false;
  PassPlan last_;            // what the last draw() drew, for present()
  bool drawn_ = false;
  gl::GLsync begun_ = nullptr;   // begin_now's, until begun_done asks
  unsigned border_tex_ = 0, border_verts_ = 0;
  int border_w_ = 0, border_h_ = 0;
  int n_border_verts_ = 0, border_at_[6] = {};   // the strips' corners: how many, and the window and picture rect they were made for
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
