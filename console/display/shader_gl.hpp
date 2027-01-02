// ShaderGl: draws the cart's @shader functions on the GPU (docs/planning/plan_GPU_SHADERS.md 4.2). No SDL, EGL or GL header: every
// call goes through the Gles2 table, so the native frontend, the offscreen tests and the recorder all use it the same way.
//
// It needs an OpenGL ES 3.0 context (GLSL ES 3.00 for the generated shaders); init() reports false on an ES 2.0 one and the
// caller keeps the core's CPU version. The result of render() is two textures with the colour index and the light of every
// pixel (RGBA8, the value in the red channel), exactly what DisplayGl reads for the cart's own picture (DisplayGl::set_override).
#pragma once
#include <cstring>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "gles2_lite.hpp"
#include "program_cache.hpp"
#include "shader_pace.hpp"

namespace ember::display {

class ShaderGl {
 public:
  static constexpr int kW = 160, kH = 144, kMaxCalls = 8;

  struct CallDesc {
    int prog = -1;                          // from add_program
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;     // the rectangle, screen pixels, y down
    int cam_x = 0, cam_y = 0;
    int frame = 0;
    int dl = 255;                           // draw light for a pixel without `lit`
    int pal0 = 0, pal1 = 0;                 // the `pal` table, 8 entries of 4 bits each
    const uint32_t* uniforms = nullptr;     // one value per uniform of the program (float bits or int)
    int n_uniforms = 0;
    const uint8_t* snap_fb = nullptr;       // the picture at the call, when the shader reads it
    const uint8_t* snap_lp = nullptr;
    bool plane = false;
    // The u8 arrays the shader reads (ec_shader_array_*), in the program's order. Their bytes are the cart's live globals: they are
    // compared with what the GPU holds and only the rows that changed are sent.
    static constexpr int kMaxArrays = 4;
    int n_arrays = 0;
    int arr_id[kMaxArrays] = {};
    const uint8_t* arr_data[kMaxArrays] = {};
    int arr_len[kMaxArrays] = {};
    const char* see = nullptr; float see_reach = 0;   // ec_see_glsl and the reach of vox_see (null: the shader does not call it)
    const char* see_boxes = nullptr; bool see_alone = false; bool see_clear = false;   // ec_see_glsl_boxes while ec_vox_boxes() is not 0, else null: the second pass of vox_see; see_alone: ec_vox_boxes() is 2, the first is not drawn
    const float* aim = nullptr;             // ec_shade_aim: 20 x 18 floats (vox_see); all 0 while the aim is off
    const float* sun = nullptr;             // ec_shade_sun: the 9 floats of the sun map the call kept (null: none); its buffer is ec_shade_info(i, 17)
    int sun_buf = -1;
    const float* vcam = nullptr;            // ec_shade_vcam: the camera of a shader that reads `vox` (24 floats)
    const int* vend = nullptr;              // ec_shade_vend: the 8 ints of an endless world's call (null: a bounded world)
    bool see_endless = false;               // the walk pass is the one for an endless world (ec_see_glsl_endless; ec_shader_info(k, 9) is 1 or 2)
    bool see_far = false;                   // the one for an endless world with a far map (ec_see_glsl_far; ec_shader_info(k, 9) is 2): it reads u_far
    bool fuse_ok = false;                   // the shader neither reads the picture nor may leave a pixel (ec_shader_info(k, 1) & 3 == 0): it may be fused
    // before() (plan_GPU_SHADERS 10.11): the call's own number (ec_shade_info(i, 16)) and whether its shader reads the picture of the tick before (ec_shader_info(k, 1) & 64).
    // Such a call is drawn once, in the picture it was made for, and what it drew is kept under its number while it shows.
    int serial = 0;
    bool reads_last = false;
  };

  // The picture of the tick before (plan 10.11): a host whose cart reads it (ec_shade_each_tick) calls last_frame() before every render() and keep_plain() for a frame
  // with no shade call, and draws after EVERY tick. `epoch` is ec_shade_epoch(): when it changes (a load, a hot swap, a reset) the picture before is forgotten
  // (colour 0, light 0) and so is what the calls kept. The fused pass is off while it is kept.
  void last_frame(bool keep, int epoch);
  void keep_plain(const uint8_t* fb, const uint8_t* lp, bool plane);   // a frame with no call: the cart's own picture is the one shown
  unsigned last_tex() const { return last_.tex; }
  void set_array_control(bool send) { arrays_send_ = send; }   // tests only: false = the rows of an array (and of the sprite sheet) that changed are never sent (a control that must differ from the processor)
  void set_last_control(bool update) { last_update_ = update; }   // tests only: false = the copy of the picture is never made (a control that must differ from the processor)
  bool last_read_back(uint8_t* idx, uint8_t* lvl);                 // tests: the picture before as the chip holds it

  // Grids a shader fills (plan_GPU_SHADERS 10.12): each is two R32UI textures of exactly w x h cells (one is read while the other is drawn into, then they swap), 0 at the
  // start. Every frame, before the picture's calls: grid_frame(epoch, n, widths, heights) (ec_shade_grid_*; a change of `epoch` or of a size makes the grid new and zero),
  // then fill_grid() for each fill of the tick in order, and the core's ec_shade_fills_done. The shaders of the picture read the grids through u_grid<k> (units 1 to 4).
  static constexpr int kMaxGrids = 4;
  bool grid_frame(int epoch, int n, const int* w, const int* h, std::string& err);
  bool fill_grid(int grid, const CallDesc& c, std::string& err);
  void set_grid_control(bool swap) { grid_swap_ = swap; }          // tests only: false = the two copies of a grid are never swapped (a control that must differ from the processor)
  bool read_grid(int k, std::vector<uint32_t>& out);               // tests: the cells as the chip holds them

  // The block world (ec_vox_*; plan_GPU_SHADERS stage 5). The core plans what to upload (ec_vox_plan); the host carries the ops out here, once
  // a frame before render(), and the shaders that read `vox` draw from copy `display`.
  // kind 0 make the copy's textures (the cells: 2,048 x rows R8UI, no data; the map of heights, 256 x 320 RGBA8UI, blank) and, 1 upload cell rows,
  // 2 upload rows of the map of heights (1,024 bytes a row of ec_vox_heights()), 3 (an endless world) upload a piece of 16 x 16 columns as one
  // rectangle of 1,024 x 16 texels: `row` is the piece (qx * 16 + qz), `rows` the plane (0 the cells, 1 their light), its bytes `cells` + (qx * 4096 + qz * 16) * 64 (+ 4,194,304 for the light)
  struct VoxOp { int kind = 0, copy = 0, row = 0, rows = 0; };
  struct VoxFrame {
    const VoxOp* ops = nullptr;
    int n_ops = 0;
    const uint8_t* cells = nullptr;   // ec_vox_cells (whole rows)
    const uint8_t* heights = nullptr; // ec_vox_heights (256 x 320 RGBA8UI texels), taken after ec_vox_plan
    int display = -1;                 // ec_vox_info(7)
    const uint8_t* look = nullptr;    // ec_vox_look (256 x look_h)
    int look_ver = 0;
    int look_h = 176;                 // rows of the look table (ec_vox_info(12); 176 for a core that does not say)
    int dims[4] = {0, 0, 0, 0};       // sx, sy, sz, highest block
    // the far map of an endless world (ec_far_*): its texels (256 x 288 RGBA8UI, ec_far_data), the stamp (ec_far_info(1)) and the rectangles that changed since far_seen() (ec_far_rects: far_n of them, -1 the whole map, ec_far_rect_data); null: none
    const uint8_t* far_data = nullptr;
    uint32_t far_stamp = 0;
    const int* far_rects = nullptr;   // x, y, w, h of each
    int far_n = -1;
  };
  uint32_t far_seen() const { return far_seen_; }   // the stamp of the far map as this host holds it (ask ec_far_rects with it)
  bool read_far(std::vector<uint8_t>& out);         // the far texture as the GPU holds it (for tests): 256 x 288 x 4 bytes
  void vox_frame(const VoxFrame& f);
  // The sun map (console_vox_sun.hpp): rows of buffer buf (kSunRows x kSunW R32UI texels) the chip does not have; sun_has() is false until the first upload and after a lost context (then ask the core for every row: ec_sun_resend)
  static constexpr int kSunRows = 256, kSunW = 512;
  void sun_upload(int buf, const uint32_t* data, int row, int rows);
  bool sun_has() const { return sun_tex_[0] != 0; }
  long long sun_uploads() const { return sun_uploads_; }
  long long sun_bytes() const { return sun_bytes_; }
  // The walk pass of vox_see: how many times it was drawn and how many times it was left out because nothing it reads had changed (for tests)
  long long see_draws() const { return see_draws_; }
  long long see_skips() const { return see_skips_; }
  // The walk of the next picture, handed to the chip before that picture is drawn, while the one before is still on its way: render() then finds it drawn (the same key) and leaves it out. False, and
  // nothing drawn, while a program it needs is not built.
  bool see_ahead(const CallDesc& c);
  void set_chip_aim(const char* (*aim)(int), const char* (*aimed)(int)) { aim_text_ = aim; aimed_text_ = aimed; see_key_valid_ = false; }   // ec_aim_glsl, ec_see_glsl_aimed (null: off)
  long long aim_uploads() const { return aim_uploads_; }   // how many times the aim table went up (it is sent when it changed)
  void set_see_skip(bool on) { see_skip_on_ = on; see_key_valid_ = false; }
  void set_see_clear(bool on) { see_clear_ = on; }   // measuring: the walk pass clears its target before the draw (default on)
  long long vox_calls() const { return vox_calls_; }    // TexSubImage2D calls made for the world so far (the ops of the plans)
  long long vox_bytes() const { return vox_bytes_; }    // and the bytes in them
  // The bytes of a world copy as the GPU holds them (a synchronous read, for tests): rows x 2048, empty when there is no such copy.
  bool read_vox_copy(int copy, std::vector<uint8_t>& out);
  // The map of heights of a copy as the GPU holds it: 256 x 320 x 4 bytes (u_vh).
  bool read_vox_map(int copy, std::vector<uint8_t>& out);

  ShaderGl() = default;
  ShaderGl(const ShaderGl&) = delete;
  ShaderGl& operator=(const ShaderGl&) = delete;

  // Compile the fixed programs and make the targets. False (with err) when the context is not ES 3.0 or lacks something.
  bool init(const gl::Gles2& gl, std::string& err);
  void destroy();
  bool ready() const { return ready_; }
  // The walk pass of vox_see needs a whole number target (RG32UI) and glClearBufferuiv: true when this context has both. When false the host calls
  // ec_shader_see(0) before a cart loads and vox_see walks inside the shader (today's single program).
  bool see_ok() const { return see_ok_; }
  const std::string& version() const { return version_; }

  // Compile a generated fragment shader. Returns its number, -1 with err on failure (the driver's log, with the cart's lines).
  // The same hash is never compiled twice. `uniform_names` and `kinds` (0 float, 1 int/bool) are the shader's own uniforms.
  int add_program(uint64_t hash, const std::string& glsl, const std::vector<std::string>& uniform_names, const std::vector<int>& kinds,
                  std::string& err, const std::vector<std::string>& array_names = {});
  // Saved programs (plan_GPU_SHADERS 10.2): linked programs are kept as files in `dir` and loaded again by the next start. The key is the
  // text, the driver's name and version and `build_id` (the console's build); a file that does not match, or does not link, is ignored and
  // the program is built again. Does nothing when the driver has no program binaries. Call before add_program.
  void set_program_cache(const std::string& dir);
  // tests: replaces the driver's three strings in the key (another driver without another machine); empty = the real ones
  void test_driver_id(const std::string& id) { driver_id_ = id; }
  std::string driver_tag() const;                // the driver's name as the saved programs keep it
  bool binary_format_ok(uint32_t format) const;   // a format the driver lists for its program binaries
  // The same, but before init: init then loads its own two programs from the cache too (nothing here touches GL until init).
  void preset_program_cache(const std::string& dir) { want_cache_dir_ = dir; }
  struct CacheStats { int loaded = 0, built = 0, stored = 0, refused = 0; double load_ms = 0, build_ms = 0; };
  const CacheStats& cache_stats() const { return cstats_; }
  // The run time limit (plan_GPU_SHADERS 10.1): off until pace_start. A fence after each picture (never waited for) tells how long the chip
  // took; ShaderPace turns that into a step (coarser, every other picture, off). `dir` holds the marker, the record and the quarantine, `key`
  // names this cart on this driver and build. render() then answers false with err "locked" / "off" and the caller draws the CPU version.
  // coarse pixels (B6) are not built yet: a step goes straight to every other picture.
  void pace_start(const std::string& dir, const std::string& key, const ShaderPace::Limits& lim = ShaderPace::Limits());
  void pace_stop();                  // a clean end of the cart: the marker goes
  void pace_frame_end();             // after render() (before the swap): the fence
  void pace_poll();                  // before and after the swap, before any upload and at the start of render(): reads a fence that is done
  void pace_leave();                 // the host does something of its own now (a tick, a load, a pause, sleep) until the next pace_poll(): that time is not the chip's
  bool pace_active() const { return pace_on_; }
  const ShaderPace& pace() const { return pace_; }
  ShaderGuard& guard() { return guard_; }
  void test_judge_all(bool on) { judge_all_ = on; }
  // (tests) the time the pace reads, and a fence that is held back: the judgement of a picture then goes by the numbers a test gives it, not by the clock of a busy machine
  void test_clock(double (*fn)()) { clock_ = fn; }
  void test_hold_fence(bool on) { hold_fence_ = on; }   // while on, a look finds the chip still at work
  bool pace_waiting() const { return fence_ != nullptr; }   // a fence is out (no look has found it done yet)
  void test_finish_fence() { if (fence_) g_.ClientWaitSync(fence_, 1u /* GL_SYNC_FLUSH_COMMANDS_BIT */, 10000000000ull); }   // the chip is done (real time, as long as it takes); no look is made
  const std::string& pace_key() const { return pace_key_; }   // the key of this cart on this driver (what the guard files name)
  int pace_skipped() const { return pace_skipped_; }
  // Forget every program (a new cart); the textures stay.
  bool has_program(uint64_t hash) const { return by_hash_.count(hash) != 0; }   // (built already: asked again it costs nothing)
  void clear_programs();

  // Draw the calls and merge them into the cart's picture. fb is the core's framebuffer with 16 + n in the pixels shader n draws;
  // lp its light plane (only read when `plane`). False when something failed: the caller then asks the core for the CPU picture.
  bool render(const uint8_t* fb, const uint8_t* lp, bool plane, const CallDesc* calls, int n_calls, std::string& err);
  // The sprites that wait on the shaders' depth (ec_away_hu / ec_away_dist): set before render(), null for none.
  void set_away(const uint8_t* hu, const uint16_t* dz) { away_hu_ = hu; away_dz_ = dz; }
  // The fused pass (plan_GPU_SHADERS 7.3 D): one pass of 160 x 144 with three attachments (the display's cells, the colour index, the light) draws the one
  // shader (over the whole screen or a rectangle), merges the cart's picture and does the display's first pass. It is used for a frame of exactly one `shade` call with fuse_ok,
  // whose program has `u_fuse` (a generated shader with the new main), when set_draw_buffers() was given the function; every other frame is drawn as
  // before. render() then only prepares (the uploads); the display draws the pass from where it draws its P0 (DisplayGl::set_p0_hook), because the pass
  // needs the table and the level of this frame: draw_fused() does and returns the cells texture, 0 when this frame is not fused.
  void set_draw_buffers(void (*fn)(int, const unsigned*)) { draw_buffers_ = fn; }
  unsigned draw_fused(unsigned lut_tex, double level);
  bool fused_pending() const { return pend_valid_; }
  long long fused_frames() const { return fused_frames_; }
  // A GL error in the fused pass turns the fused pass off (until the context is made again): the display then draws as it does without it, not from last frame's texture.
  bool fuse_failed() const { return fuse_failed_; }
  // For tests: make the fused passes fail as if the driver had given an error; and clear a failure as a new context does.
  void test_force_fused_error(bool on) { force_fused_error_ = on; }
  void test_clear_fuse_failed() { fuse_failed_ = false; }
  long long renders() const { return (long long)frame_no_; }   // the pictures with shader calls drawn so far (render() calls)
  unsigned idx_tex() const { return o_idx_.tex; }
  unsigned lvl_tex() const { return o_lvl_.tex; }
  // The merged picture, 160x144 each, for the Calm model and tests (a synchronous read of the GPU's result).
  bool read_back(uint8_t* idx, uint8_t* lvl);

 private:
  struct Target { unsigned tex = 0, fbo = 0; };
  struct Prog {
    unsigned id = 0;
    int u_view = -1, u_pal0 = -1, u_pal1 = -1, u_pic = -1;
    std::vector<int> locs;
    std::vector<int> kinds;
    std::vector<int> aloc;   // the samplers of the u8 arrays
    int u_fuse = -1, u_snap = -1, u_plane = -1, u_away = -1, u_level = -1, u_planes = -1, u_lut = -1;   // the fused main (-1: not there)
    bool planes_ok = false;   // its reads of the planes were found and read the one texture (send_planes)
    bool snap_ok = false;   // the text has the fused main that reads the game's pixel from u_pic (or u_snap for older modules), or reads u_pic without a leave branch
    bool reads_pic = false; // the shader calls pget() (reads u_pic at arbitrary coordinates, not only the snapshot pixel)
    int u_vh = -1;   // the map of heights (-1: the shader does not read it)
    int u_last = -1; // the picture of the tick before (before / before_light)
    int u_grid[4] = {-1, -1, -1, -1};   // the grids a shader fills (u_grid0 .. u_grid3)
    int u_aim = -1, u_hit = -1, u_hitb = -1, u_reach = -1, u_far = -1;
    int u_sun = -1, u_sunp = -1;   // the sun map (vox_sunlit)
    int u_ve = -1, u_vox = -1, u_vlook = -1, u_vd[4] = {-1, -1, -1, -1}, u_vcam[24] = {};   // the block world (-1: the shader does not read it)
  };
  struct ArrTex {            // one u8 array on the GPU: 2048 cells to a row, R8UI
    // Three copies, used in turn: a frame draws from one and sub-uploads into the next one, which the GPU finished drawing from two frames ago.
    // (Uploading into the texture that is being drawn from makes the driver wait or copy it: 5.8 ms against 0.12 ms for one changed cell.)
    unsigned tex[3] = {0, 0, 0};
    std::vector<uint8_t> shadow[3];   // what each copy holds (rows x 2048)
    int cur = 0;
    unsigned long long stamp = ~0ull; // the frame this array was last prepared for
    int rows = 0, len = 0;
  };
  unsigned long long frame_no_ = 0;
  void upload_array(int id, const uint8_t* data, int len);
  struct Fixed {
    unsigned id = 0;
    int u_planes = -1, u_e[kMaxCalls] = {-1, -1, -1, -1, -1, -1, -1, -1}, u_plane = -1, u_chan = -1, u_p = -1, u_s = -1, u_away = -1, u_under[kMaxCalls] = {-1, -1, -1, -1, -1, -1, -1, -1};
  };
  bool compile(unsigned type, const std::string& src, unsigned& out, std::string& err);
  bool link(const std::string& fs, unsigned& id, std::string& err, bool cacheable = false);
  ProgramCache::Key cache_key(const std::string& fs) const;
  unsigned make_tex(int w, int h, unsigned fmt, const void* data);
  bool make_target(Target& t);
  void bind(int unit, unsigned tex);
  void into(const Target& t, int x, int y, int w, int h);
  void resolve(const uint8_t* fb, const uint8_t* lp, bool plane, int n_valid, int chan, const Target& dst, bool away = false);
  void free_all();
  void make_map(int copy);
  bool make_fused_target();
  // vox_see: the engine's walk in a pass of its own (RG32UI, one target for each of three frames in turn), the aim table (R32F 20 x 18, four copies)
  unsigned aim_tex_[4] = {}; int aim_at_ = 0; float aim_last_[360] = {}; bool aim_have_ = false; long long aim_uploads_ = 0;
  struct HitT { unsigned tex = 0, fbo = 0, tex2 = 0, fbo2 = 0; } hit_[3];   // tex2, fbo2: the second target (RGBA32UI: the pane and the place) of the pass with clear blocks (glass, ice), made when it is first drawn
  unsigned blank_hitb_ = 0; bool seen_clear_ = false;   // blank_hitb_: what u_hitb reads when the last pass was not the one with clear blocks (no pane anywhere)
  int hit_at_ = 0, see_box_[3] = {-1, -1, -1}, see_clr_[3] = {-1, -1, -1}, see_prog_ = -1, see_prog_e_ = -1, see_prog_f_ = -1;
  unsigned far_tex_ = 0;
  uint32_t far_seen_ = 0;
  bool see_ok_ = false;
  // The walk pass is drawn again only when its input changed (J14): the same camera, aim, reach, rectangle origin, program and world as the pass drawn last
  // (one see call in the picture; with more the passes share the ring and are always drawn). `see_gen_` counts everything that changes what the walk reads.
  struct SeeKey { int cam_x = 0, cam_y = 0, display = -1, prog = -1, dims[4] = {0, 0, 0, 0}, ve[8] = {}; float reach = 0, vcam[24] = {}, aim[360] = {}; unsigned long long gen = 0;
    bool same(const SeeKey& o) const { return cam_x == o.cam_x && cam_y == o.cam_y && display == o.display && prog == o.prog && gen == o.gen && reach == o.reach && !std::memcmp(dims, o.dims, sizeof dims) && !std::memcmp(ve, o.ve, sizeof ve) && !std::memcmp(vcam, o.vcam, sizeof vcam) && !std::memcmp(aim, o.aim, sizeof aim); } };
  SeeKey see_key_;
  unsigned sun_tex_[3] = {}, blank_sun_ = 0; long long sun_uploads_ = 0, sun_bytes_ = 0;
  bool see_key_valid_ = false, see_skip_on_ = true, see_clear_ = true;
  unsigned long long see_gen_ = 1;
  long long see_draws_ = 0, see_skips_ = 0;
  void draw_state();
  bool see_pass(const CallDesc& c, std::string& err);
  bool see_draw(int prog, const CallDesc& c, bool aimed, std::string& err, bool two = false);
  // the coarse start made by the chip in a pass of its own before the first walk pass (see aim_glsl); off until set_chip_aim
  const char* (*aim_text_)(int) = nullptr; const char* (*aimed_text_)(int) = nullptr;
  struct AimT { unsigned tex = 0, fbo = 0; } aimc_[3]; int aimc_at_ = 0, aimc_prog_[3] = {-1, -1, -1}, aimed_prog_[3] = {-1, -1, -1};
  bool aim_pass(const CallDesc& c, int kind, std::string& err);
  void set_call_state(const Prog& pr, const CallDesc& c);

  gl::Gles2 g_;
  ShaderPace pace_;
  ShaderGuard guard_;
  bool pace_on_ = false;
  std::string pace_key_;
  void* fence_ = nullptr;
  double fence_t_ = 0, render_t0_ = 0;
  unsigned long long fence_n_ = 0;
  int pace_skipped_ = 0;
  int links_ = 0, pace_links_ = 0;   // how many programs were built or loaded, and how many of them at the end of the picture before
  double pace_left_ = 0, pace_away_ms_ = 0;   // when the host turned to something else (0: it has not), and how long it was away since the chip was last seen at work
  bool judge_all_ = false;           // (tests: the fault again, builds and the host's own time counted)
  double (*clock_)() = nullptr;      // (tests) the pace's time in ms; null: the steady clock
  bool hold_fence_ = false;
  double pace_now() const;
  bool pace_void();
  void pace_look(bool send);
  ProgramCache cache_;
  std::string driver_id_;
  std::string want_cache_dir_;
  CacheStats cstats_;
  bool ready_ = false;
  std::string version_;
  unsigned quad_ = 0, vs_ = 0;
  unsigned t_sfb_ = 0, t_slp_ = 0;
  struct PlaneTex { unsigned tex = 0; bool owed[kH] = {}; };   // the picture's planes in one texture: 40 x 144 texels RGBA32UI, a word a pixel; the rows that changed since this copy was written
  PlaneTex planes_[3];
  int planes_at_ = 0;
  std::vector<uint32_t> plane_words_;   // the words sent last (all three copies, but for the rows they are owed)
  void send_planes(const uint8_t* fb, const uint8_t* lp, const uint8_t* hu, const uint16_t* dz);
  const uint8_t* away_hu_ = nullptr;
  const uint16_t* away_dz_ = nullptr;
  Fixed resolve_, fixup_;
  Target e_[kMaxCalls], p_tmp_, s_, o_idx_, o_lvl_;
  // before(): the picture shown after the last render (r colour, g light), and what the calls that read it drew, kept under their numbers (slot_serial_[s] holds e_[s])
  Target last_;
  bool keep_last_ = false, last_update_ = true;
  int last_epoch_ = -1;
  int slot_serial_[kMaxCalls] = {}, slot_of_[kMaxCalls] = {0, 1, 2, 3, 4, 5, 6, 7};
  bool slot_frozen_[kMaxCalls] = {};
  float under_[kMaxCalls][2] = {};   // per slot: the flat colour and light beneath a call that was drawn without a fix-up pass (the merge shows it where the shader left a pixel)
  bool flat_under_ = true;
  void last_reset();
  struct GridT { int w = 0, h = 0; unsigned tex[2] = {0, 0}, fbo[2] = {0, 0}; int cur = 0; };
  GridT grids_[kMaxGrids];
  int grid_epoch_ = -1;
  bool grid_swap_ = true;
  void grid_free(GridT& g);
  bool reads_grid(const Prog& p) const;
  void draw_setup();
  std::vector<Prog> progs_;
  std::unordered_map<uint64_t, int> by_hash_;
  std::vector<uint8_t> rb_;
  std::unordered_map<int, ArrTex> arrays_;
  // the block world: three copies (R8UI, 2,048 wide), the look table, and what the last frame said
  unsigned vox_tex_[3] = {0, 0, 0}, look_tex_ = 0, blank_tex_ = 0;
  unsigned map_tex_[3] = {0, 0, 0}, blank_map_ = 0;   // the map of heights, one for each copy

  void (*draw_buffers_)(int, const unsigned*) = nullptr;
  Target f_cells_;                 // the fused pass's first attachment (the display's cells); its framebuffer carries o_idx_ and o_lvl_ too
  unsigned f_fbo_ = 0;
  bool pend_valid_ = false, pend_plane_ = false, pend_away_ = false, pend_snap_ = false;
  std::vector<uint8_t> snap_il_;   // the snapshot's colour and light, interleaved for one upload (t_sfb_)
  std::vector<uint8_t> snap_fb_sent_, snap_lp_sent_;   // the snapshot as it was sent last (in t_sfb_ with light, in t_slp_ without): the same one is not sent again
  bool snap_sent_ = false, snap_sent_lp_ = false;
  unsigned pend_snap_tex_ = 0;
  CallDesc pend_;
  long long fused_frames_ = 0;
  bool fuse_failed_ = false;
  bool force_fused_error_ = false;
  bool arrays_send_ = true;
  int vox_rows_[3] = {0, 0, 0};
  int look_ver_ = -1, vox_display_ = -1, vox_dims_[4] = {0, 0, 0, 0};
  long long vox_calls_ = 0, vox_bytes_ = 0;
};

}  // namespace ember::display
