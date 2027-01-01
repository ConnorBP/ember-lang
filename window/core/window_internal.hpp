// window_internal.hpp - what the files of the core share: the run, the faults the tests put in, the little helpers.
// Not a contract: the contract is ember_window.hpp. Plan: docs/planning/plan_EMBER_WINDOW.md section 2.2 (what a run owns) and 9 A.
#pragma once
#include "ember_window.hpp"

#include "ast.hpp"
#include "codegen.hpp"
#include "context.hpp"
#include "globals.hpp"
#include "call_layout.hpp"
#include "lifecycle.hpp"
#include "list_store.hpp"
#include "sema.hpp"
#include "store_context.hpp"
#include "thin_interp.hpp"
#include "thin_ir.hpp"
#include "thin_lower.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember::window {

// ---- the faults of the tests -----------------------------------------------------------------------------------------------
// Natively the core is built with EW_TEST_FAULTS (window/CMakeLists.txt); each switch puts one fault in, so that a test can see that it finds
// it ("a guard needs a control"). The module that is given away has none: without the macro every switch is a constant false.
struct Faults {
    bool no_phase_check = false;        // the natives do not look at the phase
    bool no_list_copy = false;          // ew_draw puts the block back, but not the memory of the lists
    bool allow_remove_swap = false;     // __ember_list_remove_swap is let through in @on_draw
    bool shut_put = false;              // __ember_map_put and _put_text trap in @on_draw even for a key that is there
    bool no_name_scope = false;         // sema runs without a NameWorkScope
    bool no_work_run = false;           // the total of a run is not looked at
    bool static_leak = false;           // step() adds a number that a previous run left behind in a static variable
    bool no_repeat_rule = false;        // the log reader accepts two repeats one after the other
    bool no_input_check = false;        // ew_step takes any record
    bool hash_skip_last_field = false;  // the state hash leaves the last field of every struct out
    bool hash_shallow = false;          // the state hash stops at 96 values inside one another
    bool sound_charges = false;         // the music sequencer charges the run for its work, which only happens with sound attached
    bool no_list_memory = false;        // no fault but a state: the engine has no memory for a block of a list or map
    bool no_memory_note = false;        // that such a block was refused is not noted
    bool native_no_memory = false;      // no fault but a state: trace() finds no memory
    bool host_exception_traps = false;  // a C++ exception out of a native is taken for a trap of the game
    bool game_stays = false;            // a compiled run finds in the area whatever the run before it left there
    bool game_no_texts = false;         // the texts of a compiled game are not put into the area
    bool game_fits_all = false;         // a game.wasm of another source, engine or depth is taken
    bool game_sum_unseen = false;       // the sum at the end of the notes is not looked at
    bool texts_unseen = false;          // (compiling) a text inside a structure that is handed to a function which writes into it is not copied first
    bool texts_half = false;            // (compiling) of structures that hold views of each other an answer is kept that was not worked out to the end
    bool long_chains = false;           // (compiling) a game with a very long chain of calls gets no depth checks either
    bool other_names = false;           // (compiling) a trap calls a function by the emitter's name, and its words go past a \0
    bool views_compare = false;         // two views may be compared, by their addresses
    bool warnings_stay = false;         // 50 warnings leave no room for an error or a trap
    bool params_unseen = false;         // a replay does not compare the log's params with the caller's
    bool params_shared = false;         // param() and params() read those of the run that was started last, whoever is playing
    bool param_anywhere = false;        // param(i) outside the list gives 0 and no trap
    bool hash_no_params = false;        // the state hash leaves the params out
    bool kept_dirty = false;            // a run that ends leaves its globals behind as the start of the next run of the same source
    bool kept_any = false;              // the source that was read last is taken for any source
    bool kept_for_good = false;         // the sources that are kept are not let go when memory runs out
    bool kept_no_spare = false;         // a source is kept without the room that its end needs
    bool no_air = false;                // no memory is held back for the way out of a call that found none
    bool draw_half_back = false;        // what @on_draw has changed stays when there is no memory to say why it stopped
};
#ifdef EW_TEST_FAULTS
extern Faults g_faults;
inline const Faults& faults() { return g_faults; }
#else
inline const Faults& faults() { static const Faults none; return none; }
#endif
// Test hooks (not EW_API: not in the module). name as in Faults; false for an unknown one.
bool ew_test_fault(const char* name, bool on);
void ew_test_fault_clear();

// ---- helpers ------------------------------------------------------------------------------------------------------------------
inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline bool key_known(int64_t k) {
    switch (k) {
#define X(n, name, code) case n:
        EW_KEY_LIST(X)
#undef X
        return true;
        default: return false;
    }
}

struct Sha256 {
    uint32_t h[8]; uint64_t total = 0; uint8_t buf[64]; size_t n = 0;
    Sha256();
    void update(const void* p, size_t len);
    void finish(uint8_t out[32]);
};
void sha256(const void* p, size_t len, uint8_t out[32]);

// A diagnostic line list ("kind TAB line TAB column TAB text LF"), at most kMaxDiagRecords lines.
struct Diag {
    std::string text;
    uint32_t records = 0;
    bool failed = false;     // an error line (not "warn", "trap" or "draw") was added
    void add(const char* kind, uint32_t line, uint32_t col, const std::string& msg);
};

// What a sprite is: 1 pixels (palette indices 0..15, 255 clear), 2 a picture of the page's (by name; the core never sees it).
struct SpriteSlot {
    uint8_t kind = 0;
    int w = 0, h = 0;
    std::vector<uint8_t> idx;
    std::string name;
    std::vector<uint8_t> rgba;   // made for ew_sprite from idx and the palette
    bool rgba_ok = false;
};

// What drawing keeps from one command to the next: starts afresh with every picture.
struct DrawState {
    int64_t unit = 1, cam_x = 0, cam_y = 0, zoom = 256, pen = 1, scale_x = 256, scale_y = 256, turn = 0, tsize = 1;
    int64_t cur_x = 0, cur_y = 0, cur_x0 = 0;
    uint32_t color = 0xFFFFFFFFu, tint = 0xFFFFFFFFu;   // 0xRRGGBBAA as the game wrote it
    bool clipped = false;
    // camera is kept as the places it was given in, divided by the unit of that moment: units of the view, as a double
    double camf_x = 0, camf_y = 0;
};

struct Snd;                                   // window_sound.cpp
struct SndDelete { void operator()(Snd*) const; };

// A decoded log record: the state of the input after a step, as the log works with it.
struct InCode {
    uint32_t keys[4] = {0, 0, 0, 0};
    int32_t x = 0, y = 0;
    uint8_t buttons = 0, flags = 0;
    int8_t wheel = 0;
};

struct Hashing;   // window_hash.cpp: the walk of the types, made once
struct Params { const int64_t* p = nullptr; uint32_t n = 0; };      // the caller's numbers, until they are copied

// Where the lists and maps of a run get their memory. The language says the same words for "the game has used up its 16 MiB" (the same on every machine, a trap)
// and "the engine has no memory" (it depends on what else this instance holds). The second is noted here: it is EW_R_MEMORY, no verdict on the run.
struct ListMemory : ember::ListBlockAllocator {
    bool ran_out = false;
    void* alloc(size_t bytes) override;
    void release(void* p, size_t bytes) override;
};

// A game as it was read from its source: everything that is the same for every run of it. Runs hold it together and never change it (it is const for them): what a run
// can write is its own block, its own lists and copies of texts. So the next run of the same source can take it over instead of reading again (window_kept.cpp).
struct Lowered {      // the code for the interpreter and for ew_compile; a run of a game compiled ahead of time never needs it
    std::vector<ThinFunction> thfs;
    InterpDispatch dispatch;
    std::vector<uint8_t> allow;
    std::unique_ptr<FnLayoutTable> fn_layouts;
    CodeGenCtx cg;                                // globals_base 0: a run has a copy with the address of its own block
};
struct Reading {
    std::string source;
    uint8_t sha[32] = {};
    Diag diag;                                    // its warnings
    Program prog;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    StructLayoutTable layouts;
    OpOverloadTable overloads;
    GlobalsBlock gb;                              // base 0
    std::vector<uint8_t> first;                   // the globals block as a run finds it at its start; no address is in it
    std::vector<ListPlace> places;
    int entry_slot = -1, step_slot = -1, draw_slot = -1;
    std::shared_ptr<const Hashing> hashing;
    std::unique_ptr<Lowered> code;                // null until the first run that is interpreted
    void* spare = nullptr;                        // while it is kept: the memory that taking the tree apart needs (window_kept.cpp)
    Reading() = default;
    ~Reading() { std::free(spare); }              // (before the tree, which goes after this)
    Reading(const Reading&) = delete;             // (the code points into it)
    Reading& operator=(const Reading&) = delete;
};

struct EwRun {
    using Limits = ember::window::EwLimits;
    // ---- what the caller gave
    ember::window::EwLimits limits{};
    uint32_t flags = 0, seed = 0;
    std::vector<int64_t> params;                  // never changed after the start
    uint8_t source_sha[32] = {};
    // ---- the game
    std::shared_ptr<const ember::window::Reading> read;      // null: the source did not compile, or nobody came to read it
    ember::CodeGenCtx cg;
    std::vector<uint8_t> store;                   // the globals block
    int64_t base = 0;                             // the address the globals have for the game: that of `store`, or their place in the area
    std::shared_ptr<ember::StoreQuota> quota;
    ember::window::ListMemory list_memory;        // before `lists`, which gives its blocks back to it at the end
    std::unique_ptr<ember::ListStore> lists;
    // ---- a game compiled ahead of time (window_game.cpp)
    const ember::window::EwGame* game = nullptr;  // null: the run is interpreted, and `store` is its globals block. Else the block lies in the area while this
                                                  // run is the one in it, and `store` keeps it for the rest of the time: always go through block()
    std::vector<uint8_t> module;                  // what ew_compile made
    // ---- state of the run (what the hash covers)
    int32_t status = ember::window::EW_NOT_STARTED;
    int32_t reason = 0;
    uint32_t steps = 0;
    uint64_t rng_rules = 0, rng_draw = 0;
    int64_t results[16] = {};
    bool finished = false;
    int32_t finish_reason = 0;
    int32_t view_w = ember::window::kViewDefaultW, view_h = ember::window::kViewDefaultH, view_mode = 0;
    bool view_set = false;
    EwInput in_now{}, in_prev{}, in_next{};
    // ---- bookkeeping
    uint32_t phase = 0;                           // what is running now: EwPhase, 0 none
    ember::context_t* active = nullptr;
    uint32_t units_last = 0;
    uint64_t units_run = 0;
    std::string diag_out;                         // what ew_diag hands out
    ember::window::Diag diag;
    std::string draw_line;                        // the last "draw" line (a trap of @on_draw)
    std::string trace;
    bool entry_trap = false;
    bool memory_trap = false;                     // the trap was the engine running out of memory
    // ---- the log
    std::vector<uint8_t> body;
    ember::window::InCode log_prev;
    uint64_t log_repeat = 0;
    std::vector<uint8_t> log_out;
    // ---- drawing
    ember::window::DrawState ds;
    std::vector<uint32_t> list;
    uint32_t cut = 0;
    int32_t alpha_now = 0, draw_w = 0, draw_h = 0;
    bool in_draw_trap = false;
    std::vector<uint8_t> draw_block, draw_bytes;     // what ew_draw puts back
    struct Span { uint8_t* p; size_t off, len; };
    std::vector<Span> draw_spans;
    // ---- sprites
    ember::window::SpriteSlot sprites[ember::window::kSprites];
    uint32_t palette[ember::window::kPalette];
    // ---- sound
    std::unique_ptr<ember::window::Snd, ember::window::SndDelete> snd;
    bool sound_on = false;
    ~EwRun();
    EwRun();
};

// The run that is being called into: set by a scope object around every call of the core into a game, cleared after.
EwRun* current();
struct RunScope {
    EwRun* before;
    explicit RunScope(EwRun* r);
    ~RunScope();
    RunScope(const RunScope&) = delete;
    RunScope& operator=(const RunScope&) = delete;
};

// Charges units to the call that is running (saturating at 0).
void charge(int64_t units);

// ---- the natives (window_natives.cpp, window_draw.cpp, window_sound.cpp)
enum NativeIndex : int {
    N_rnd, N_step, N_trace, N_tracen, N_view, N_sprite,
    N_image, N_palette_set, N_key, N_keyp, N_keyr, N_mouse_x,
    N_mouse_y, N_mouse, N_mousep, N_mouser, N_wheel, N_mouse_in,
    N_focused, N_result, N_finish, N_voice, N_tone, N_beep,
    N_music, N_music_stop, N_music_pause, N_music_volume, N_music_duck, N_music_lane,
    N_music_filter, N_music_tempo, N_music_transpose, N_music_vary, N_music_section, N_music_queue,
    N_music_cue, N_alpha, N_view_w, N_view_h, N_cls, N_color,
    N_tint, N_unit, N_pen, N_rect, N_rectb, N_line,
    N_circ, N_circb, N_spr, N_scale, N_turn, N_camera,
    N_zoom, N_clip, N_noclip, N_cursor, N_textsize, N_text,
    N_num, N_numz, N_textw, N_param, N_params,
    N_COUNT
};
// the names in the order of EW_NATIVE_LIST: a start-up check (and a test) compares them with kNativeNames
#define EW_NATIVE_ENUM_NAMES \
    "rnd", "step", "trace", "tracen", "view", "sprite", \
    "image", "palette_set", "key", "keyp", "keyr", "mouse_x", \
    "mouse_y", "mouse", "mousep", "mouser", "wheel", "mouse_in", \
    "focused", "result", "finish", "voice", "tone", "beep", \
    "music", "music_stop", "music_pause", "music_volume", "music_duck", "music_lane", \
    "music_filter", "music_tempo", "music_transpose", "music_vary", "music_section", "music_queue", \
    "music_cue", "alpha", "view_w", "view_h", "cls", "color", \
    "tint", "unit", "pen", "rect", "rectb", "line", \
    "circ", "circb", "spr", "scale", "turn", "camera", \
    "zoom", "clip", "noclip", "cursor", "textsize", "text", \
    "num", "numz", "textw", "param", "params",
extern const uint32_t kNativePhases[N_COUNT];
bool native_table_ok();    // the enum above is in the order of EW_NATIVE_LIST (checked by the tests)
extern const char* const kNativeNames[N_COUNT];
// true when the phase of the running call is one the native allows; else the call is trapped (message) and false comes back
bool enter(NativeIndex n);
// a trap of a native that is not about the phase
void native_trap(const std::string& msg);

// registers the natives of the window into the table of one run (every name is new)
void register_window_natives(std::unordered_map<std::string, NativeSig>& m);
// the pieces of it, each in its file
void register_draw_natives(std::unordered_map<std::string, NativeSig>& m);
void register_sound_natives(std::unordered_map<std::string, NativeSig>& m);
// puts native n (its name, parameters and result as EW_NATIVE_LIST says) into the table
void add_native(std::unordered_map<std::string, NativeSig>& m, NativeIndex n, void* fn);
// wraps the natives behind T[..] and map[K]V (EW_HIDDEN_NATIVE_LIST); the text says what is wrong, empty when all is well
std::string wrap_hidden_natives(std::unordered_map<std::string, NativeSig>& m);

// ---- the run (window_runtime.cpp)
struct CallOutcome {
    bool trapped = false;
    uint64_t used = 0;
    std::string message;
    Loc loc{0, 0};
    bool memory = false;   // the engine ran out of memory in the call
};
CallOutcome run_call(EwRun& r, int slot, uint32_t phase, int64_t budget);
// Reads the source, or takes it over from an earlier run of the same source, and gives the run its own globals and lists. false: r.diag says why (status stays EW_NOT_STARTED)
bool compile_game(EwRun& r, const uint8_t* src, uint32_t len);
bool read_source(Reading& g, const uint8_t* src, uint32_t len, Diag& d);      // from the lexer to the first values of the globals
bool lower_source(Reading& g, Diag& d);                                       // and the code for the interpreter
void sha_of_source(const uint8_t* src, uint32_t len, uint8_t out[32]);        // without working it out again for a source that is kept

// ---- the sources that were read last (window_kept.cpp)
std::shared_ptr<Reading> kept_reading(const uint8_t* src, uint32_t len);      // null: this source is not there
void room_for_reading(uint32_t len);                                          // before one of that length is read: what would be too much with it goes first
void keep_reading(const std::shared_ptr<Reading>& g);
void take_air();                     // at the start of every call that plays or reads: some memory nobody uses until there is none
bool forget_readings(bool all);      // the ones that no run uses (all: every one): true when memory was given back
size_t kept_readings(size_t* text);  // how many there are, and the bytes of their sources (for the tests)
void run_entry(EwRun& r);
// plays one step with the record r.in_next, which must have been checked; sets the status
void play_step(EwRun& r);
bool input_valid(const EwRun& r, const EwInput& in);
void update_status_after_call(EwRun& r);
void make_log_head(const EwRun& r, uint8_t* head, uint32_t steps, uint32_t body_bytes);
EwRun* make_run(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const Params& params, const EwGame* game = nullptr);   // null: no memory
bool limits_ok(const EwLimits& l, const Params& params, std::string* why);
uint64_t next_rng(uint64_t& s);
int64_t rnd_from(uint64_t& s, int64_t n);
void draw_reset(EwRun& r);
int32_t draw_run(EwRun& r, int32_t alpha, int32_t vw, int32_t vh);

// ---- the game compiled ahead of time (window_game.cpp)
uint8_t* block(EwRun& r);                 // the globals block of the run, r.store.size() bytes; moves a compiled run into the area
int64_t game_globals(const EwGame& g);    // the address its globals have while a run of it is in the area
bool game_is_of(const EwGame& g, const Reading& r);   // its notes say the same of the globals' size and the three functions as the source does
CallOutcome run_compiled(EwRun& r, int slot, uint32_t phase, int64_t budget);
void leave_area(EwRun& r);                // the run ends
std::string trap_text(const context_t& ectx, const char* phase);
const char* phase_name(uint32_t phase);
void window_natives_of(std::unordered_map<std::string, NativeSig>& m, std::string* bad);   // every native a game can call, wrapped

// ---- the hash (window_hash.cpp)
std::shared_ptr<const Hashing> make_hashing(const Reading& g);   // walks the types of the globals once
bool types_too_deep(const Reading& g, std::string* name);   // a global whose type is nested deeper than the hash goes
uint64_t compute_state_hash(const EwRun& r);

// ---- the log (window_log.cpp)
void log_record_step(EwRun& r, const EwInput& in);                 // appends one step to the body
uint64_t log_size_with(const EwRun& r, const EwInput& in);         // bytes the log would have after one more step
InCode code_of(const EwInput& in);
EwInput input_of(const InCode& c);
const uint8_t* build_log(EwRun& r, uint32_t* len);
EwRun* replay_log(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags, const Params& params, const EwGame* game = nullptr);
const uint8_t* engine_hash();

// ---- the sound (window_sound.cpp)
void sound_begin_step(EwRun& r);                                   // before @on_step: clears what the step before made (not before step 1)
void sound_end_step(EwRun& r);                                     // after @on_step without a trap: the sequencer's records
void sound_reset(EwRun& r);

}  // namespace ember::window
