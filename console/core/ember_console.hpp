// ember_console.hpp - the Ember Pocket console core: constants, the C ABI and the test helpers.
// Contract: docs/planning/plan_RETRO_CONSOLE.md (section 2). One device and one current module live
// in file-static state of the core; the `ec_*` ABI below is the only API the page and the tests use.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#define EC_API extern "C" EMSCRIPTEN_KEEPALIVE
// Native-only entry points: on the web they are plain C functions, NOT kept alive, so the module does not export
// them (the export list is pinned in CMakeLists.txt EC_EXPORTS and the page has nothing to select).
#define EC_NATIVE_API extern "C"
#else
#define EC_API extern "C"
#define EC_NATIVE_API extern "C"
#endif

#define EMBER_POCKET_VERSION_MAJOR 1
#define EMBER_POCKET_VERSION_MINOR 3
#define EMBER_POCKET_VERSION_PATCH 0

namespace ember::console {

// ---- 2.1 constants ----
constexpr int kRuntimeVersionMajor = EMBER_POCKET_VERSION_MAJOR;
constexpr int kRuntimeVersionMinor = EMBER_POCKET_VERSION_MINOR;
constexpr int kRuntimeVersionPatch = EMBER_POCKET_VERSION_PATCH;
constexpr int kRuntimeVersion = kRuntimeVersionMajor * 10000 + kRuntimeVersionMinor * 100 + kRuntimeVersionPatch;
constexpr const char* kRuntimeVersionStr = "1.3.0";

constexpr int kScreenW = 160;
constexpr int kScreenH = 144;
constexpr int kFbBytes = kScreenW * kScreenH;     // 23,040
constexpr int kPaletteSize = 16;
constexpr int kMaxSprites = 64;
constexpr int kMaxSpriteDim = 32;
constexpr int kMaxAudioEvents = 32;   // records a cart may queue per call window
constexpr int kMusicEvents = 12;      // slots after them for the music sequencer (up to 9 per tick with a pad triad)
constexpr int kAudioFields = 5;
// Audio record field 0 (plan_MUSIC_SLIDE 5.1, plan_MUSIC_MIX): bits 0-2 the wave (0..4); the music sequencer's lead records may add
// slide flags above it. Cart tone/beep records carry none but kAudioSoft. Every reader masks the wave with kAudioWaveMask.
constexpr int kAudioWaveMask = 7;
constexpr int kAudioHold = 8;                       // slurred onward: hold the peak past ms until continued, else release at ms + 60 ms
constexpr int kAudioSlide = 16;                     // continue the held lead voice (legato), gliding f0 -> f1 over the glide time
// Mix lane bits (plan_MUSIC_MIX S4/S5): bits 5-7 identify the music lane (1 lead, 2 bass, 3 arp, 4 pad, 5 kick, 6 snare/hat)
// ONLY when a tune has reverb/glue/duck active; dry/legacy tunes keep them 0 (byte-for-byte identical streams).
constexpr int kAudioMixLaneShift = 5;
constexpr int kAudioMixLaneMask = 7 << kAudioMixLaneShift;
constexpr int kAudioPad = 1 << 11;                  // sustained triad pad voice (dedicated 3-slot pool, never cuts SFX)
constexpr int kAudioSoft = 1 << 8;                  // a cart's soft tone, voice(wave + 8, vol): it swells and fades over its whole length (pool of its own, never cuts a note)
constexpr int kSoftMaxMs = 10000;                   // the longest soft tone; every other note ends at 2000 ms
constexpr int kAudioGlideShift = 12;                // bits 12-21: the glide in ms (0..1000), on SLIDE records only
constexpr int kAudioFlagMask = ~kAudioWaveMask & ((1 << 22) - 1);
// Lane bits (plan_FILTER_LAB 6.1): bits 22-23 of a MUSIC record's field 0 hold lane + 1 (1 lead, 2 bass, 3 arpeggio) when that
// lane has a filter this tick, else 0; a cart record and every record of a tune without a filter keeps them 0, so those
// streams are byte for byte what they were. ec_audio_filters() carries the settings of the three lanes.
constexpr int kAudioLaneShift = 22;
constexpr int kAudioLaneMask = 3 << kAudioLaneShift;
// The sound a filtered bass has while its filter is not running (not ready, cut for the safety of the audio, no AudioWorklet): bits 24-26
// hold the wave + 1 (1..4; 0 = none), bits 27-30 the volume 0..15, scaled like the record's own (field 4). Only a filtered bass record whose
// tune says another wave or volume than the filtered one carries them (the tune's `fallback`, default triangle 10: the sound the bass
// had before filters existed). A voice that does not join a lane plays this instead of the filtered wave, from its first sample.
constexpr int kAudioDryShift = 24;
constexpr int kAudioDryVolShift = 27;
constexpr int kAudioDryMask = 0x7F << kAudioDryShift;
constexpr int kFilterLanes = 3;                     // lead, bass, arpeggio (drums take no filter)
constexpr int kFilterFields = 8;                    // type (0 off, 1..8), cut Hz, res, env, dec ms, drive, key, 0
constexpr int kFilterTypes = 8;                     // howl howl_hp howl_late cascade cascade12 prism prism_bp squelch
constexpr int kMixFields = 16;                      // ec_audio_mix(): reverb[0..2], sends[3..7], glue[8..10], duck[11..12], kick_trig[13], reserved[14..15]
constexpr int kGlideDefaultMs = 60;
constexpr int kSaveSlots = 64;
constexpr int kMaxSourceBytes = 1048576;
constexpr int64_t kMaxGlobalsBytes = 1048576;
// The work limit of one @on_tick: a safety net against runaway loops, not a target. It is the same on every backend and
// platform, so a cart never traps in one place and runs in another. Measured 2026-12-22 on the ANS13 (RK3326, Cortex-A35,
// native JIT): a per-pixel raycaster written in Ember costs 5.4 ns a unit; a frame is 16.7 ms, of which showing the picture
// and drawing it took about 3 ms in 172 s of real play; keeping 2.7 ms free for sound, the system and slow moments leaves
// 11 ms for the game, and 11 ms / 5.4 ns = 2,000,000 units (it was 1,000,000). Re-measure with tools/perf/calibrate_units.sh
// whenever the JIT gets faster (float registers, better code) and raise it then.
constexpr int64_t kDefaultTickBudget = 2000000;
// What a unit costs, for the "about N ms" the IDE's meter and console_run's summary print (kept beside the budget; the web
// IDE mirrors them in web/console/editor.js, a test keeps the two in step). The handheld figure is the raycaster's rate on
// the ANS13's JIT; the browser figure is the interpreter the web builds still run (about 22 ns a unit).
constexpr double kHandheldNsPerUnit = 5.4;
constexpr double kBrowserNsPerUnit = 22.0;
// The same in the browser when the cart runs as WebAssembly (plan_WASM_BACKEND.md 12, J1e): 0.2 to 0.9 ns a unit on the bundled
// carts (tools: web_perf.cjs), 1.3 on Cairnlight, because drawing is undercharged. This is the worst of them, so the meter's
// p99 stays a safe estimate; a cart still on the interpreter keeps kBrowserNsPerUnit.
constexpr double kBrowserCompiledNsPerUnit = 1.3;
constexpr double kFrameMs = 1000.0 / 60.0;
constexpr int64_t kDefaultSetupBudget = 10000000;
constexpr int kDefaultMaxDepth = 256;
constexpr int kLogCapacity = 8192;
constexpr int kLogLineMax = 200;
constexpr int kMaxErrorRecords = 50;
constexpr uint32_t kDefaultSeed = 0xC0FFEEu;

// ---- test / tool helpers (ember::console::debug) ----
namespace debug {
// The image of the current module (cart_image.hpp) as a host would store it, and whether that module itself came from one.
bool cart_image(std::vector<uint8_t>* out, std::string* why);
bool loaded_from_image();
bool image_readable(const std::string& src, const std::vector<uint8_t>& bytes);   // could a module be made of these bytes? (it is thrown away, never run)
// True while the 16 colours shown and their glow are the console palette's.
bool palette_is_console();
// Test hooks. The name rule (a cart's own function replaces a native added after runtime 1.2.0) is on; a test turns it off to
// show what it prevents. palette_ui runs the native on the colours the device shows now, with no cart.
void set_name_rule(bool on);
int palette_ui(int slot);
// The natives a cart's own function of the same name replaces (the ones added after the published runtime 1.2.0).
std::vector<std::string> overridable_native_names();
// Reads an integer/bool scalar global of the current module (qualified name). false if absent or not scalar.
bool read_global_i64(const char* qualified_name, int64_t* out);
// Reads 8 bytes at byte offset `off` inside the global `qualified_name` (e.g. a struct field of an array element).
bool read_global_field_i64(const char* qualified_name, int64_t off, int64_t* out);
// Tests only: writes an 8-byte integer or function-handle global of the current module (what a hostile host or a forged
// handle would do). false if absent or not 8 bytes.
bool write_global_i64(const char* qualified_name, int64_t value);
// The dispatch slot (the value of a function handle) of the script function `name` in the current module, or -1.
int function_slot(const char* name);
// Tests only: leave out the layout check of indirect calls (FnLayoutTable) in the NEXT compile, to prove a probe reaches the callee
// without it. true = checked, the default.
void set_jit_layout_check(bool on);
// --watch of a growable list or map global (plan_MAP_STRING_KEYS.md 4): `nums` is `5[0,11,22]`, `stock` is `3{0:0,7:1}`, `ages` is
// `1{"Romi":7}`, `nums[2]` / `stock[7]` / `ages[Romi]` is the value or `none`. False when `name` is not a list or a map.
bool watch_value(const char* name, std::string* out);
// The functions of the current module that the interpreter does not decode (`name: why`), whether they run or not; the number of all functions.
std::vector<std::string> interp_canonical(int* functions);
// What ec_watch reads: a scalar global (`score`: an integer or enum in decimal, a bool as 0 or 1, a float as %g), an element `grid[3]` of a fixed array,
// a whole fixed array (`16[0,0,1,..]`), and what watch_value reads. Read only. False when the name is none of those or the index is out of range.
bool watch_any(const char* name, std::string* out);
// Number of non-const globals of the current module (what a clean hot swap keeps).
int mutable_global_count();
// Checks every registered native against the call shapes thin_interp.cpp's call_native_typed supports.
bool validate_native_shapes(std::string* why);
// Every native name of the sandbox table (console natives plus ext_math) / the console natives only.
std::vector<std::string> registered_native_names();
std::vector<std::string> console_native_names();
// Natives of the table whose entry point is not a NativeShim (must be exactly the ext_math names: pure C-linkage
// <cmath> and integer wrappers that cannot throw or allocate).
std::vector<std::string> unshimmed_native_names();
// Tests only: also register `debug_throw(mode: i64) -> i64` in the native table of the NEXT compile. Mode 0 throws
// std::runtime_error("test throw"), 1 throws an int, 2 throws std::bad_alloc, 3 charges 5000 units and raises an
// OutOfMemory pending trap "test pending" without throwing. Off by default; carts cannot reach it while it is off.
void set_test_natives(bool on);
// Loads `len` bytes of `src` without the ec_src_buffer cap (so tests can exercise the core's own size check).
int load_source(const char* src, size_t len, int flags);
// "ADDR_HEX SIZE NAME" per JIT function of the current module (empty on the interpreter): the symbol map of
// console_run --prof.
std::string jit_code_map();
// Tests only: what the native emitter writes for the loaded module, for another architecture than the host's if asked (arch 1 =
// x86-64, 2 = AArch64; the same call on any host). The code is made at the level `spec` names (codegen.hpp: 0, 1, 2 or option words;
// null or empty is today's default, level 0) with every address the module bakes in replaced by a fixed one, and the words that hold
// an address (the fixup cells) zeroed, so the digest is the same in every run and on every host. First line "fns=N bytes=B
// hash=H" (FNV-1a 64 over every function's name, code and read-only data), then "fn NAME BYTES HASH" per function. Empty when no
// module is loaded or on the web; "error: ..." when the emitter refuses a function or the spec is bad.
std::string jit_emit_digest(int arch, const char* spec);
// Tests only: FNV-1a over the printed form (dump) of every lowered function of the current module and what the print leaves out of it (frame,
// source places, scopes), in slot order: "fns=N instrs=I hash=H". Empty when no module is loaded. With `shift` (shift[i]: the spaces line i + 1
// of the text lost, console/native/cart_lines.hpp) every place counts as the one in the text with its spaces.
std::string lowered_digest(const std::vector<uint8_t>* shift = nullptr);
// How many threads the NEXT load (and jit_emit_digest) may use for its per-function work, the calling thread among them; 0 is the default
// (EMBER_LOAD_THREADS, else all cores, 4 at most). The module, its code and its messages are the same for every number.
void set_load_threads(int n);
// The number the next load uses. (EMBER_LOAD_THREADS is read once, when the program starts.)
int load_threads_used();
// JIT code ranges registered process-wide (the trap-location registry) and JIT functions of the current module:
// equal when nothing leaked (every page of an unloaded or swapped-out module was freed). 0 on the web.
int jit_live_ranges();
int jit_module_functions();
// Tests only: turn CodeGenCtx::native_budget_recheck off (true = on, the default) for the NEXT JIT compile, to prove the
// RC58 fixtures exercise the check and that run_slot's pending-trap backstop still traps without it. No-op on the web.
void set_jit_native_recheck(bool on);
// Per-call interpreter fallbacks: how many calls of a JIT module ran on the interpreter because the per-call stack check
// failed (a host calling from a private or much deeper stack), and the first reason. Not an ec_stat selector (17 is
// pinned as unknown). 0 and "" on the web.
uint64_t jit_call_fallbacks();
const char* jit_call_fallback_reason();
void reset_jit_call_fallbacks();
// The native-stack rule of the JIT (plan 4.6.3), pure: a call tree of `depth` calls of at most `max_stack_bytes`
// each, the host native reserve and (at load only) a 64 KiB slack must fit `headroom` bytes. false with `reason` =
// "stack: headroom unknown" for SIZE_MAX, else "stack: need N KiB, headroom M KiB". false with "built without a JIT"
// on builds with no JIT.
bool jit_stack_rule(size_t headroom, uint32_t max_stack_bytes, int depth, bool at_load, std::string* reason);
// The slack the most recent real stack check used: after a JIT load it is the load-time slack (64 KiB), after a per-call
// check 0. 0 on builds with no JIT.
size_t jit_last_stack_slack();
}  // namespace debug

}  // namespace ember::console

// ---- 2.15 the C ABI (every parameter and return is int or a pointer) ----
EC_API int ec_abi_version(void);
EC_API int ec_width(void);
EC_API int ec_height(void);
// The 16 colours the screen shows now (RGBA, 64 bytes): the console palette until the cart sets its own (palette(),
// palette_fade(), palette_set()); read it every frame.
EC_API const uint8_t* ec_palette_rgba(void);
// 32 bytes: 16 glow values (0 none .. 96, sixteen per mark *1..*6) then 16 warmth values (0..255) of the shown colours.
EC_API const uint8_t* ec_palette_glow(void);
EC_API const uint8_t* ec_framebuffer(void);
EC_API char* ec_src_buffer(int len);
EC_API int ec_load(int len, int flags);
EC_API int ec_tick(int buttons);
// One tick with the full input: buttons bits 0..13, then left and right stick X/Y (each clamped to -127..127).
EC_API int ec_tick_ex(int buttons, int lx, int ly, int rx, int ry);
EC_API int ec_resume(void);
EC_API int ec_reset(void);
// A host that keeps big saves: with ec_hold_start(1) every cold start (ec_load, ec_reset: the result is 0) stands before the game's @entry. The host hands the stored saves over
// (ec_blob_provide), attaches the regions (ec_reg_attach) and calls ec_begin(), which runs @entry: 0, or -2 when it trapped or declined to start, as ec_load gives it without the hold
// (0 when nothing waits). So blob_load works in @entry. The first tick of a game that still waits begins it.
EC_API void ec_hold_start(int on);
EC_API int ec_begin(void);
EC_API void ec_set_seed(int seed);
EC_API void ec_set_limits(int tick_budget, int setup_budget, int max_depth);
EC_API const char* ec_diag_ptr(void);
EC_API int ec_diag_len(void);
EC_API const char* ec_log_ptr(void);
EC_API int ec_log_len(void);
EC_API void ec_log_clear(void);
EC_API const int32_t* ec_audio_ptr(void);
EC_API int ec_audio_count(void);
EC_API const int32_t* ec_audio_filters(void);   // kFilterLanes rows of kFilterFields int32: the music's filter settings this tick (all 0 when none)
EC_API const int32_t* ec_audio_mix(void);       // kMixFields (16) int32: shared reverb, lane sends, glue compressor, kick ducking (all 0 when none; mixtab[0] == -1 when glue/duck runs without reverb)
EC_API int ec_audio_music(void);   // cart records at the front of the current window; [ec_audio_music(), ec_audio_count()) are the music's
EC_API int32_t* ec_saves(void);
EC_API int ec_saves_dirty(void);
EC_API int ec_save_count(void);   // number of int32 slots at ec_saves(): kSaveSlots (64)
// Big saves (console_blob.hpp): the host puts stored bytes in ec_blob_buffer(slot) and calls ec_blob_provide (state 0 none,
// 2 stored, 4 damaged); after each tick it takes what ec_blob_pending(slot) reports (ec_blob_data/len/counter), calls
// ec_blob_taken, and calls ec_blob_done(slot, counter, ok) when the bytes are safe (1) or could not be stored (0).
EC_API uint8_t* ec_blob_buffer(int slot);
EC_API void ec_blob_provide(int slot, int len, int state, int counter);
EC_API int ec_blob_pending(int slot);
EC_API const uint8_t* ec_blob_data(int slot);
EC_API int ec_blob_len(int slot);
EC_API int ec_blob_counter(int slot);
EC_API void ec_blob_taken(int slot);
EC_API void ec_blob_done(int slot, int counter, int ok);
EC_API int ec_blob_used(void);              // 1 once the cart has called blob_save
EC_API int ec_blob_asks(void);              // 1 when a game that is being closed may be asked to save (ec_set_leaving, then ticks): it has saved in this run, blob_load has given it bytes, or nothing is stored for it
// The regions of an endless block world (console_vox_region.hpp): the host calls ec_reg_attach(1) after loading a cart, then after each tick takes the core's requests with
// ec_reg_next(int out[6]) (returns 0 none, 1 load, 2 write, 3 erase, 4 list the worlds; out: world low, world high, rx, rz, counter, length; a write's bytes are ec_reg_data()) and answers:
// ec_reg_loaded (bytes first in ec_reg_buffer(); status 0 none stored, 1 stored, 2 damaged, 3 unreadable), ec_reg_written (1 safe, 0 failed, 2 store full, 3 refused: damaged, 4 another window writes this world, 5 no store in this browser),
// ec_reg_erased. ec_reg_flush() asks for all changes to be written at once (the game stops, pauses, goes to the background); ec_reg_busy() is 1 until they are safe.
EC_API void ec_reg_attach(int on);
EC_API int ec_reg_next(int* out);
EC_API int ec_reg_pull(void);                        // as ec_reg_next, the six ints are then at ec_reg_req()
EC_API const int* ec_reg_req(void);
EC_API const uint8_t* ec_reg_data(void);
EC_API uint8_t* ec_reg_buffer(void);
EC_API void ec_reg_loaded(int wlo, int whi, int rx, int rz, int status, int len);
EC_API void ec_reg_written(int wlo, int whi, int rx, int rz, int counter, int status);
EC_API void ec_reg_erased(int wlo, int whi, int ok);
EC_API void ec_reg_listed(int status, int count);   // the answer to request 4 (list the worlds): status 1 and `count` world numbers as little endian 64 bit words at the start of ec_reg_buffer(); 0 failed
EC_API void ec_reg_flush(void);
EC_API int ec_reg_busy(void);
EC_API int ec_reg_saved(void);
EC_API void ec_set_leaving(int on);         // 1: the host is waiting to close the cart (the cart's leaving() native)
EC_API void ec_set_pad_caps(int bits);      // what the player's pad has (the cart's pad_caps() native), see plan_BLOCK_GAME_FULL 3
// Read a global of the game (tests, tools and the agent kit): put the name in ec_watch_buffer(len), then ec_watch(len) returns the value as text
// (NUL ended, valid until the next call) or null when the name cannot be read. Formats: see debug::watch_any. Never changes the game.
EC_API char* ec_watch_buffer(int len);
EC_API const char* ec_watch(int len);
EC_API int ec_stat(int which);   // 17: the block world's hash (0 without a world), see console_vox.hpp
// 19: the code generation level of the current module's JIT code (ec_set_codegen_level below)
// Backend selection (docs/planning/plan_CONSOLE_JIT.md 4.8, plan_WASM_BACKEND.md 12). ec_set_backend: 0 = auto (the native
// JIT, whole module falling back to the interpreter on any refusal; on the web, the cart compiled to WebAssembly in the
// background once ec_wasm_step has built it), 1 = interpreter (the core's default). Native: picks the backend of the NEXT load.
// Web: read at every call, so 1 takes effect at the next tick and 0 uses a module that is already built. ec_stat(16) is the
// backend in use for the current module (0 interpreter, 1 JIT x86-64, 2 JIT AArch64, 3 WebAssembly);
// ec_backend_reason() is why it is not on a compiled backend ("" when it is).
EC_API void ec_set_backend(int backend);
// The code generation level of the native JIT (docs/planning/plan_ARM_SPEED.md section 4): 0 plain (today's code, the default), 1 tidy,
// 2 lean. Like ec_set_backend it applies from the NEXT load on and is sticky; a level outside 0..2 is ignored. Until a host calls it
// the level is the environment variable EMBER_JIT_LEVEL, else the build's default (CMake EMBER_JIT_LEVEL_DEFAULT).
// ec_set_codegen_spec takes the same or a comma list of option words to hunt a fault (forward, operands, cmpbr, index, layout,
// framesp): 0, or -1 with a message on stderr when the spec is bad (the setting is then unchanged). ec_stat(19) is the level of the
// current module's JIT code (0, 1, 2; 3 for a list of words; 0 on the interpreter). Native only: the web has no JIT.
EC_NATIVE_API void ec_set_codegen_level(int level);
EC_NATIVE_API int ec_set_codegen_spec(const char* spec);
EC_API const char* ec_backend_reason(void);
// Web only (a no-op returning 0 elsewhere and on the pure-JavaScript build): one slice of the background WebAssembly build of the
// loaded cart, to be called between ticks. It starts after the cart has run 30 ticks, emits, hands the module to the browser's
// compiler, links it, warms it up (about max_ms of work per call) and switches the cart over at the tick boundary. Returns the
// state: 0 nothing to do, 1 working, 2 compiled and in use, 3 refused (ec_backend_reason says why). max_ms < 0 builds all at
// once, without the settling wait (tests). ec_wasm_stat(which): 0 state (0 none, 1 compiling, 2 warming, 3 ready, 4 refused),
// 1 module bytes, 2 emit microseconds, 3 compile microseconds, 4 depth checks left out, 5 smallest call-depth limit it runs at,
// 6 functions, 7 live compiled carts.
EC_API int ec_wasm_step(int max_ms);
EC_API int ec_wasm_stat(int which);
// What the WebAssembly emitter makes of the loaded cart (plan_WASM_BACKEND.md 12, J1a): "COMPILED ..." or "REFUSED n" and one line per reason.
// With a path the module's bytes are written there. Native only, for tests and the census of the bundled carts.
EC_NATIVE_API const char* ec_wasm_check(const char* out_path);
EC_API int ec_cart_count(void);
EC_API const char* ec_cart_name_ptr(int i);
EC_API int ec_cart_name_len(int i);
// The text of the shipped cart i. The web module holds the whole text of the launcher only: for every other game these answer an empty text (length 0) and
// the page fetches carts/<name>.ember (the name and the icon are still here). A native program holds every text.
EC_API const char* ec_cart_src_ptr(int i);
EC_API int ec_cart_src_len(int i);
EC_API const uint8_t* ec_display(void);   // 16-byte block owned by the core: [0] layout 1, [1] backlight 0..100, [2] light plane on, rest 0
EC_API const uint8_t* ec_light_plane(void);   // 23,040 bytes, 0..100 or 255 = ambient; read only while ec_display()[2] == 1

// ---- shaders (docs/planning/plan_GPU_SHADERS.md 4.1) ----
// A host that draws shaders on a GPU itself calls ec_shade_host(1) once. Then ec_framebuffer() and ec_light_plane() are the raw
// pictures: a pixel a shader draws holds 16 + the number of its `shade` call (0..7) in the framebuffer, and the host works the
// pixel out from the list below. Without that call the core runs the shaders itself and the pictures are complete.
EC_API void ec_shade_host(int on);
EC_API int ec_shader_count(void);                       // the @shader functions of the current module
EC_API const char* ec_shader_glsl(int k);               // GLSL ES 3.00 fragment shader of shader k (NUL ended)
EC_API int ec_shader_glsl_len(int k);
EC_API int ec_shade_limits(void);                       // what the picture's work limit did since the last call: 1 a call drawn in 2 x 2, 2 a call left out; clears (plan 10.1)
EC_API int ec_shader_info(int k, int which);            // 0 uniform count, 1 flags (1 reads the picture, 2 may leave a pixel, 4 lit, 8 frame), 2 3 hash low high, 4 worst case ns a pixel
EC_API const char* ec_shader_uniform_name(int k, int u);
EC_API int ec_shader_uniform_kind(int k, int u);        // 0 float, 1 int, 2 bool (sent as int 0 or 1)
EC_API int ec_shader_array_count(int k);                // the u8 global arrays shader k reads with name[i]: each is a texture, 2048 cells to a row
EC_API const char* ec_shader_array_name(int k, int a);  // the sampler's name in the GLSL
EC_API int ec_shader_array_len(int k, int a);           // cells
EC_API int ec_shader_array_id(int k, int a);            // the same number for the same array in every shader
EC_API const uint8_t* ec_shader_array_data(int k, int a);   // the cells now (the live globals), valid until the cart's next tick
EC_API int ec_shade_count(void);                        // the `shade` calls whose pixels show in the picture
EC_API int ec_shade_each_tick(void);                    // 1 when a shader reads before() (the picture of the tick before): a host that draws shaders then draws after EVERY tick, keeps that picture, and clears it when ec_shade_epoch changes
EC_API void ec_shade_forget(void);                      // the host lost its graphics context: the picture before (and what the live calls saw of it) is empty on both sides
EC_API int ec_shade_has_last(void);                     // 1 once a tick has ended since the epoch changed: a frame with no shade call then still has a picture before (the cart's own)
EC_API int ec_shade_grid_count(void);                    // grids that shaders fill (`@grid(w, h) @shader`, plan_GPU_SHADERS 10.12): a texture each on a chip; the game cannot read them
EC_API int ec_shade_grid_info(int k, int which);         // grid k: 0 width, 1 height, 2 the cell is an f32 (else a whole number), 3 the shader (index for ec_shader_glsl) that fills it
EC_API const uint32_t* ec_shade_grid_cells(int k);       // the processor's copy of the cells (tests)
EC_API int ec_shade_fill_count(void);                    // the fills of the tick(s) not yet drawn; per-call functions (ec_shade_info, ec_shade_uniforms) take 1048576 + i for fill i
EC_API void ec_shade_fills_done(void);                   // the host drew them (in order, before the picture's calls)
EC_API int ec_shade_reads_before(void);                  // 1 when a shader of the cart reads before(): the host then keeps the picture before (ec_shade_each_tick is also 1 for a cart with grids)
EC_API int ec_shade_epoch(void);                        // goes up whenever the picture before is forgotten: a load, a hot swap, a reset
EC_API int ec_shade_info(int i, int which);             // 0 shader, 1..4 x0 y0 x1 y1, 5 6 camera, 7 tick, 8 draw light, 9 light plane on, 10 has snapshot, 11 12 pal, 13 uniform count, 14 15 pixel size, 16 the call's own number (never used twice in a run), 17 the sun map buffer the call keeps (-1 none)
EC_API const uint32_t* ec_shade_uniforms(int i);        // one 32-bit value (float bits or int) for each uniform of the call's shader
EC_API const uint8_t* ec_shade_snap_fb(int i);          // the picture at the call (holes of earlier calls inside), or null
EC_API const uint8_t* ec_shade_snap_lp(int i);          // its light plane, or null
// The block world in a shader (plan_GPU_SHADERS stage 5; console_vox_gpu.cpp). A host calls ec_vox_plan once a frame before it draws a shader that
// uses `vox` (ec_shader_info flag 16), carries out the ops it returns on three textures of its own, and draws from copy ec_vox_info(7).
EC_API int ec_vox_info(int which);                      // 0 a world exists, 1 2 3 its sides, 4 highest block (y + 1), 5 rows of 2,048 bytes, 6 look version, 7 copy to draw from (-1 none), 8 drawn copy is current, 12 rows of the look table (its width is 256), 11 every one of the three copies has been complete once (what gpu() waits for), 9 an endless world's ready cells round the eye (vox_ready, at most 128; 0 otherwise)
EC_API const uint8_t* ec_vox_cells(void);               // the cells, whole rows of 2,048 bytes: (x * sz + z) * sy + y, an air cell carries its light
EC_API const uint8_t* ec_vox_heights(void);             // the map of heights, 256 x 320 RGBA8UI texels = 327,680 bytes (console_vox_gpu.hpp); upload with the plan's kind 2 ops
EC_API const uint8_t* ec_vox_look(void);                // 256 x ec_vox_info(12) bytes: the textures and the block table (console_vox_gpu.hpp), re-made when ec_vox_info(6) changes
EC_API int ec_vox_plan(int budget);                     // what to upload this frame, at most `budget` bytes; returns the number of ops
EC_API int ec_vox_op(int i, int which);                 // 0 kind (0 make a copy's textures: 2,048 x rows R8UI and the maps 256 x 320 RGBA8UI, no data; 1 upload cell rows; 2 upload rows of ec_vox_heights(), 1,024 bytes a row), 1 copy 0..2, 2 first row, 3 rows
EC_API void ec_vox_rects(int on);                       // 1: this host carries out the ops of kinds 4 and 5, too (console_vox_gpu.hpp VoxOp): only what changed of a piece and of the map's rows is sent
EC_API void ec_vox_gpu_reset(void);                     // the host lost its textures (context loss): every copy is made again
EC_API int ec_vox_stat(int which);                      // 0 calls in the last plan, 1 bytes in it, 2 calls in all, 3 bytes in all, 4 plans, 5 rows
EC_API const uint8_t* ec_away_hu();      // the away planes (160 x 144): the call under a sprite (16 + n, 0 none) ...
EC_API const uint16_t* ec_away_dist();   // ... and the sprite's view depth (1/128 block); null until a cart used away() or vox_spr over a shader
EC_API const uint8_t* ec_away_hu();      // the away planes (160 x 144): the call under a sprite (16 + n, 0 none) ...
EC_API const uint16_t* ec_away_dist();   // ... and the sprite's view depth (1/128 block); null until a cart used away() or vox_spr over a shader
EC_API const char* ec_see_glsl(void);                    // the walk pass of vox_see (the same text for every cart); empty when the writer's text changed under it
EC_API const char* ec_see_glsl_boxes(int kind);          // the second pass of vox_see for the shapes made of boxes (kind as ec_shader_info(k, 9): 0 bounded, 1 endless, 2 endless with the far map): reads the first pass's hits (u_hit), writes the final ones. Drawn only while ec_vox_boxes() is 1
EC_API const char* ec_see_glsl_clear(int kind);          // the second pass with glass and ice in view (kind as above): ec_see_glsl_boxes' text with the bend; it writes two targets (the hit, RG32UI, and the pane and the place of the hit, RGBA32UI: u_hitb). Drawn instead of the boxes' pass while ec_vox_clear() is 1
EC_API int ec_vox_clear(void);                           // 1 while a clear block (glass, ice) may be in view and the shader reads vox_behind: the second pass takes ec_see_glsl_clear's text; else 0
EC_API int ec_vox_boxes(void);                           // 1 while a cell with a shape made of boxes may be in view: the second pass is drawn after the first; 2 with the eye in such a cell: it is drawn alone; else 0
EC_API const char* ec_see_glsl_endless(void);            // the same for a shader whose text is the one for an endless world (ec_shader_info(k, 9) is 1): no aim, places counted from home
EC_API const char* ec_see_glsl_far(void);               // the same for a cart with an @far function (ec_shader_info(k, 9) is 2): after the near walk the walk over the far map (u_far), the seam sprinkled
EC_API const char* ec_aim_glsl(int kind);               // a trial: the pass of 20 x 18 that works out the coarse start of the walk on the chip (0 bounded, 1 endless, 2 with a far map)
EC_API const char* ec_see_glsl_aimed(int kind);         // the walk pass that starts there (u_aim is R32UI, the bits of a float)
EC_API int ec_far_info(int which);                      // the far map (console_vox_far.hpp): 0 kept, 1 stamp, 2 ok cells round the eye (-1 none), 3 of them exact, 4 bytes of ec_far_data, 5 near view in blocks, 6 the worst tick's work in microseconds
EC_API const uint8_t* ec_far_data(void);                // 256 x 288 RGBA8UI texels (r height, g block, b sun, a lamp; rows 256.. the largest height of each 8 x 8 cells, r only): the texture u_far, after a plan
EC_API int ec_far_rects(int seen);                       // the thin rectangles that changed since the stamp `seen`: how many (0 none, -1 send the whole map); upload them, then remember ec_far_info(1)
EC_API const int* ec_far_rect_data(void);                // x, y, width, height (texels) of each, four ints apiece (a row of the map is 256 texels of 4 bytes)
EC_API int ec_far_rows(int seen, int which);            // for a page of before the rectangles only: the rows that changed since the stamp `seen`, which 0 the first, 1 how many (0: none). Asking it turns ec_far_data and ec_far_info(4) to that page's two bytes a cell, until ec_far_rects is asked
EC_API void ec_far_set(int which, int value);           // 0 the near view in blocks (8 to 127), 1 tests only: a control that breaks the walk on purpose
EC_API int ec_shader_see_info(int k);                   // vox_see of shader k: 0 not used, 1 used (the walk goes as far as the aim), else 2 + the uniform that holds its reach
EC_API void ec_shader_see(int on);                      // before a cart loads: 0 = the host cannot draw the walk pass into an RG32UI target; vox_see then walks inside the shader (1 is the default)
EC_API void ec_vox_aim(int on);                         // vox_see's aim table (how far each 8 x 8 squares's rays are free), worked out by the processor at each shade call: default off
EC_API const float* ec_shade_aim(int i);                // the aim table of shade call i, 20 x 18 floats (all 0 while the aim is off)
EC_API const float* ec_shade_vcam(int i);               // the camera of shade call i (24 floats: eye, axes, focal, view distance, mark, sky), null when it does not use vox
EC_API const float* ec_shade_sun(int i);                  // the sun map as the call kept it: 9 floats (on, axis, step, offset, sideways step, climb a row, rows, home dx, home dz), null when the call does not read `vox`; its buffer is ec_shade_info(i, 17)
EC_API int ec_sun_rows(int buf, int which);               // the sun map's buffer buf (0..2): the rows the host does not have (which 0 the first, 1 how many); 256 rows of 512 R32UI texels in ec_sun_data
EC_API const uint32_t* ec_sun_data(int buf);
EC_API void ec_sun_sent(int buf);                         // the host has those rows
EC_API void ec_sun_resend(void);                         // the host lost its textures: every row of every buffer is owed again
EC_API double ec_sun_ms(void);                            // the mean time of one sweep of the sun map in ms on the processor since the start (a measure for EMBER_POCKET_PERF)
EC_API const int* ec_shade_vend(int i);                  // an endless world's call: 8 ints (home modulo 256 x z, home x z, ready cells, the eye's cell x z; console_vox_gpu.hpp end_frame), null otherwise

// ---- bootloader / catalog / scoped FS / cart-launch handoff ----
EC_API int ec_set_scripts_dir(const char* path);
EC_API int ec_catalog_count(void);
EC_API const char* ec_catalog_name_ptr(int i);
EC_API int ec_catalog_name_len(int i);
EC_API const char* ec_catalog_title_ptr(int i);
EC_API int ec_catalog_title_len(int i);
EC_API const char* ec_catalog_src_ptr(int i);
EC_API int ec_catalog_src_len(int i);
EC_API int ec_register_cart_icon(const char* name, const uint8_t* bmp_data, int bmp_len);
EC_API int ec_has_pending_launch(void);
EC_API int ec_take_pending_launch(char* name_buf, int buf_cap);
EC_API const char* ec_pending_launch_ptr(void);
EC_API int ec_pending_launch_len(void);

// ---- runtime version, bootloader mode, catalog upsert & cart market ABI ----
EC_API int ec_runtime_version(void);
EC_API const char* ec_runtime_version_ptr(void);
EC_API int ec_runtime_version_len(void);
EC_API void ec_set_bootloader_mode(int enabled);
EC_API int ec_bootloader_mode(void);
EC_API int ec_bootloader_version_code(void);
EC_API void ec_set_bootloader_version_code(int version_code);
EC_API int ec_catalog_upsert_cart(const char* name, const char* title, const char* src, int src_len,
                                  int version_code, const uint8_t* icon_bmp, int icon_len);
EC_API int ec_catalog_cart_version_code(int i);
// The web module keeps no text of a shipped game other than the launcher (the page fetches it). The page gives the SHA-256 (64 lower case hex digits) of
// the baseline text of such a game, from the list it checks fetched texts against, so that the Market's unsigned official entries of the shipped games
// still read official. 1 when taken (the game is one of those), else 0. Native builds hold every text: they never need this.
EC_API int ec_catalog_baseline_sha(const char* name, const char* sha256_hex);

EC_API uint8_t* ec_market_buffer(int len);
EC_API void ec_market_reset(void);
EC_API void ec_market_set_enabled(int enabled);
EC_API void ec_market_set_state(int state, int err_code);
EC_API void ec_market_set_progress(int pct);
EC_API void ec_market_set_latest_runtime(int version_code);
EC_API void ec_market_clear_entries(void);
EC_API int ec_market_set_dev_pubkey(const uint8_t* pub32);
EC_API int ec_market_add_entry(int kind, const char* slug, const char* title, const char* author,
                               const char* tag, const char* version, int version_code,
                               int min_runtime_version, int size_bytes, const char* sha256_hex,
                               const char* icon_sha256_hex, const char* pubkey_hex, const char* sig_hex);
EC_API int ec_market_set_entry_icon(int idx, const uint8_t* bmp_data, int bmp_len);
EC_API int ec_market_verify_download(int idx, const char* src, int len);
EC_API int ec_market_take_refresh_request(void);
EC_API int ec_market_take_install_request(void);
EC_API int ec_market_entry_count(void);
EC_API const char* ec_market_entry_slug_ptr(int idx);
EC_API int ec_market_entry_slug_len(int idx);
EC_API int ec_market_entry_kind(int idx);
EC_API int ec_market_entry_official(int idx);
// The words of an entry as delivered and its second signature (see market_set_entry_words): 0 none, 1 right, 2 wrong (an official entry is no longer official), 3 wrong (it was not official)
EC_API int ec_market_set_entry_words(int idx, const char* title, const char* author, const char* tag, const char* summary, const char* changelog, const char* shell, const char* meta_sig_hex);
EC_API const char* ec_market_entry_meta_sig(int idx);   // the second signature that checked out, or ""
EC_API int ec_market_entry_version_code(int idx);

// ---- the compiled form of a game, kept by the page for the next visit (cart_image.hpp; only the web module has these, see console_abi.cpp) ----
EC_API uint8_t* ec_image_buffer(int n);        // room for a kept form, filled just before the ec_load of the same text
EC_API int ec_image_step(int max_ms);          // makes the form of the running game beside it, at most so long at a time
EC_API const uint8_t* ec_image_made(void);
EC_API void ec_image_drop(void);
EC_API int ec_image_used(void);                // 1: the last ec_load took the kept form

// ---- global leaderboards (market-synced carts, character-limited player IDs) ----
EC_API void ec_lb_reset(void);
EC_API void ec_lb_set_enabled(int enabled);
EC_API int ec_lb_available(void);
EC_API int ec_lb_set_cart(const char* slug, const char* cart_sha256, int version_code);
EC_API void ec_lb_clear_cart(void);
EC_API void ec_lb_set_status(int status);
EC_API void ec_lb_set_my_rank(int rank);
EC_API void ec_lb_clear_entries(void);
EC_API int ec_lb_add_entry(int rank, const char* tag, int score);
EC_API int ec_lb_take_request(void);
EC_API const char* ec_lb_req_slug_ptr(void);
EC_API int ec_lb_req_slug_len(void);
EC_API const char* ec_lb_req_board_ptr(void);
EC_API int ec_lb_req_board_len(void);
EC_API const char* ec_lb_req_tag_ptr(void);
EC_API int ec_lb_req_tag_len(void);
EC_API int ec_lb_req_score(void);
EC_API const char* ec_lb_req_sha256_ptr(void);
EC_API int ec_lb_req_sha256_len(void);
EC_API int ec_lb_req_version_code(void);
