// ember_window.hpp - Ember Window: the contract between the core, the WebAssembly module and the browser host.
// Plan and reasons: docs/planning/plan_EMBER_WINDOW.md. This file is the only place where the numbers are written down;
// window/web/ember_window_const.mjs repeats the ones JavaScript needs and window/tests/contract/const_test.mjs compares them.
//
// What has been released never changes its number: keys, buttons, reasons, statuses, draw operations, limits' meaning, the log.
// New ones are added at the end. All binary layouts are little-endian.
#pragma once
#include <cstddef>
#include <cstdint>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#define EW_API extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define EW_API extern "C"
#endif

namespace ember::window {

constexpr uint32_t kAbiVersion = 3;    // 2: games compiled ahead of time (the functions at the end, the import game_call); 3: params, log version 2
constexpr int kStepsPerSecond = 60;

// ---- limits ---------------------------------------------------------------------------------------------------------------
// The caller sets them; the browser and the server must use the same ones. work_step, work_entry and depth can change a result,
// so they stand in the head of the log and a replay with other ones is refused. steps, log_bytes and work_run can only end a run
// early, never change one that finished: they are the caller's own, and work_run is the price of a replay (2 to 9 ns a unit, plan
// section 7). A value outside [least, most] refuses the start.
// Work is counted in units: one lowered instruction, plus what a native charges.
struct EwLimits {
    uint32_t steps;        // steps a run may have
    uint32_t log_bytes;    // bytes a log may have, head included
    uint32_t work_step;    // units one @on_step may use
    uint32_t work_entry;   // units @entry may use
    uint32_t depth;        // calls inside calls
    uint32_t work_draw;    // units one @on_draw may use: never part of a result, not in the log
    uint64_t work_run;     // units @entry and all steps may use together
};
static_assert(sizeof(EwLimits) == 32 && offsetof(EwLimits, work_run) == 24, "EwLimits");
constexpr EwLimits kDefaultLimits = {36000, 262144, 1000000, 10000000, 256, 2000000, 3000000000};   // ten minutes, 256 KiB, 83,000 units a step
constexpr EwLimits kLeastLimits   = {1, 100, 1000, 1000, 8, 1000, 1000};       // (log_bytes: the head)
// depth 512: V8's own stack ended at 1,280 levels (Node), 1,413 (a worker in Chromium), 2,608 (workerd), 2,779 (a page), optimised code
constexpr EwLimits kMostLimits    = {10000000, 16777216, 2000000000, 2000000000, 512, 2000000000, 9007199254740991};

constexpr uint32_t kMaxSourceBytes  = 1048576;    // a longer source is a "load" line and EW_NOT_STARTED
constexpr uint32_t kMaxGlobalsBytes = 1048576;
constexpr uint32_t kMaxListBytes    = 16777216;   // the memory of all growable lists and maps of one run
constexpr uint32_t kMaxDiagRecords  = 50;
constexpr uint32_t kMaxTraceBytes   = 8192;       // trace() and tracen(); older lines stay, newer ones are dropped
constexpr int      kResultSlots     = 16;
constexpr int64_t  kMaxResult       = 9007199254740991;   // 2^53 - 1: JavaScript reads a result as a plain number without loss.
                                                          // result() traps for a value below -kMaxResult or above kMaxResult
constexpr int64_t  kMaxFinishReason = 2147483647;         // finish() traps for a value below 0 or above this
constexpr int      kViewLeast = 16, kViewMost = 4096;     // view(w, h, mode); without a call 640 x 360, fit
constexpr int      kViewDefaultW = 640, kViewDefaultH = 360;
enum EwViewMode : int32_t { EW_VIEW_FIT = 0, EW_VIEW_EXPAND = 1 };
constexpr int      kSprites = 256, kSpriteMost = 256;     // ids 0..255; 1 to 256 pixels each way
constexpr int      kPalette = 16;                         // the colours of sprites written as text; starts as Ember Pocket's
constexpr uint32_t kMaxImageName = 255;                   // bytes of the name in image("name", id), at least 1; else it traps

// ---- params ---------------------------------------------------------------------------------------------------------------
// Whole numbers that the caller gives a run beside the seed (which enemies, which doors): the game reads them with param(i) and params() in every phase, and they
// never change during a run. They are part of what a run depends on, like the seed: the log records them, a replay compares them with the caller's, the state
// hash has them. A run without any is what it was before there were params: the same state hash, the same log but for the version and the count.
// More than these are a "load" line and EW_NOT_STARTED (in a replay EW_R_COMPILE), like a limit outside its range.
constexpr uint32_t kMaxParams = 4096;

// ---- phases ---------------------------------------------------------------------------------------------------------------
enum EwPhase : uint32_t { EW_IN_ENTRY = 1, EW_IN_STEP = 2, EW_IN_DRAW = 4 };

// Every native of the host: X(name, "parameters", "result", phases). i = i64, t = text (u8[]), b = bool, v = nothing.
// Called in another phase it traps, wherever the call stands: the native itself looks at the phase when it runs, so a shared
// helper, a function handle or a lambda is no way around it. A game's own function of the same name replaces the native.
// ext_math's natives come on top (f64_bits and f32_bits give one fixed pattern for every NaN), and the ones behind T[..] and
// map[K]V (EW_HIDDEN_NATIVE_LIST below).
#define EW_NATIVE_LIST(X) \
    X("rnd", "i", "i", 7) X("step", "", "i", 7) X("trace", "t", "v", 7) X("tracen", "i", "v", 7) \
    X("view", "iii", "v", 1) X("sprite", "ti", "v", 1) X("image", "ti", "v", 1) X("palette_set", "ii", "v", 1) \
    X("key", "i", "b", 2) X("keyp", "i", "b", 2) X("keyr", "i", "b", 2) \
    X("mouse_x", "", "i", 2) X("mouse_y", "", "i", 2) X("mouse", "i", "b", 2) X("mousep", "i", "b", 2) X("mouser", "i", "b", 2) \
    X("wheel", "", "i", 2) X("mouse_in", "", "b", 2) X("focused", "", "b", 2) \
    X("result", "ii", "v", 2) X("finish", "i", "v", 2) \
    X("voice", "ii", "v", 3) X("tone", "iii", "v", 3) X("beep", "ii", "v", 3) \
    X("music", "t", "v", 3) X("music_stop", "", "v", 3) X("music_pause", "i", "v", 3) X("music_volume", "i", "v", 3) \
    X("music_duck", "i", "v", 3) X("music_lane", "ii", "v", 3) X("music_filter", "iii", "v", 3) X("music_tempo", "i", "v", 3) \
    X("music_transpose", "ii", "v", 3) X("music_vary", "iiii", "v", 3) X("music_section", "ti", "v", 3) \
    X("music_queue", "t", "v", 3) X("music_cue", "ti", "v", 3) \
    X("alpha", "", "i", 4) X("view_w", "", "i", 4) X("view_h", "", "i", 4) \
    X("cls", "i", "v", 4) X("color", "i", "v", 4) X("tint", "i", "v", 4) X("unit", "i", "v", 4) X("pen", "i", "v", 4) \
    X("rect", "iiii", "v", 4) X("rectb", "iiii", "v", 4) X("line", "iiii", "v", 4) X("circ", "iii", "v", 4) X("circb", "iii", "v", 4) \
    X("spr", "iiii", "v", 4) X("scale", "ii", "v", 4) X("turn", "i", "v", 4) \
    X("camera", "ii", "v", 4) X("zoom", "i", "v", 4) X("clip", "iiii", "v", 4) X("noclip", "", "v", 4) \
    X("cursor", "ii", "v", 4) X("textsize", "i", "v", 4) X("text", "t", "v", 4) X("num", "i", "v", 4) X("numz", "ii", "v", 4) \
    X("textw", "t", "i", 4) \
    X("param", "i", "i", 7) X("params", "", "i", 7)

// The natives behind T[..] and map[K]V, which sema puts in for push(xs, v), m[k] = v and the like: X(name, in @on_draw). In @entry and
// @on_step they work as in every Ember program. In @on_draw
//   0  traps before it touches the store
//   1  works: it only reads
//   2  looks the key up (__ember_map_find): the place of a key that is there, a trap for a new one. sema makes a put of EVERY m[k] = v
// A name that begins with __ember_ and is not in this list traps in @on_draw, so what the language adds later is shut until looked at.
// For a game that means: in @on_draw xs[i] = v, m[k] = v for a key that is there and m[k].f = v work and are put back afterwards; push,
// pop, insert, remove, remove_swap, clear, resize, reserve, xs = ys, a new key, a text as the value of a map, and a local T[..] or
// map (a hidden global that its `let` empties) trap. Arrays and bounded lists T[..N] are free.
#define EW_HIDDEN_NATIVE_LIST(X) \
    X("__ember_list_push", 0) X("__ember_list_insert", 0) X("__ember_list_pop", 0) X("__ember_list_remove", 0) \
    X("__ember_list_remove_swap", 0) X("__ember_list_set_len", 0) X("__ember_list_reserve", 0) \
    X("__ember_map_find", 1) X("__ember_map_at", 1) X("__ember_map_found", 1) X("__ember_map_find_text", 1) X("__ember_map_at_text", 1) \
    X("__ember_text_eq", 1) X("__ember_text_cmp", 1) X("__ember_map_put", 2) X("__ember_map_put_text", 2) \
    X("__ember_map_remove", 0) X("__ember_map_remove_text", 0) X("__ember_map_set_text", 0)

// ---- one step's input ----------------------------------------------------------------------------------------------------
struct EwInput {
    uint32_t keys[4];      // bit k % 32 of word k / 32: key k is held
    int16_t mouse_x;       // 1/8 units from the middle of the view, x to the right, y down; clamped to the view (fit) or to
    int16_t mouse_y;       //   +-32767 (expand)
    uint8_t buttons;       // EwButton bits
    int8_t wheel;          // whole notches since the step before, up (away from the player) is positive
    uint8_t flags;         // EwInputFlag bits
    uint8_t zero;          // 0
    // EW_BAD_INPUT: a key that is not in EW_KEY_LIST, a button or flag bit beyond the known ones, zero != 0, wheel -128, a mouse place
    // of -32768, or in fit mode one beyond +- 4 w, +- 4 h (half the view in 1/8 units).
};
static_assert(sizeof(EwInput) == 24 && offsetof(EwInput, mouse_x) == 16 && offsetof(EwInput, buttons) == 20, "EwInput");
// The numbers of the bits, as mouse(b) and MOUSE_* use them. The order is that of MouseEvent.buttons, not of MouseEvent.button (where 1 is
// the middle one). JavaScript has the bits themselves: BUTTON_MASK.
enum EwButton : uint8_t { EW_LEFT = 0, EW_RIGHT = 1, EW_MIDDLE = 2, EW_BACK = 3, EW_FORWARD = 4, EW_BUTTONS = 5 };
enum EwInputFlag : uint8_t { EW_MOUSE_IN = 1, EW_FOCUSED = 2, EW_FLAGS_ALL = 3 };

// The keys, by place on the keyboard (KeyboardEvent.code). X(number, constant in the language, code). The numbers are the USB HID
// usage numbers of the keyboard page (which name places, not letters); the modifiers 224..231 stand at 112..119. Numbers not listed
// are refused in a record. The browser host leaves Tab, the function keys and the Meta keys to the browser, so they are not here.
#define EW_KEY_LIST(X) \
    X(4, "KEY_A", "KeyA") X(5, "KEY_B", "KeyB") X(6, "KEY_C", "KeyC") X(7, "KEY_D", "KeyD") X(8, "KEY_E", "KeyE") X(9, "KEY_F", "KeyF") \
    X(10, "KEY_G", "KeyG") X(11, "KEY_H", "KeyH") X(12, "KEY_I", "KeyI") X(13, "KEY_J", "KeyJ") X(14, "KEY_K", "KeyK") X(15, "KEY_L", "KeyL") \
    X(16, "KEY_M", "KeyM") X(17, "KEY_N", "KeyN") X(18, "KEY_O", "KeyO") X(19, "KEY_P", "KeyP") X(20, "KEY_Q", "KeyQ") X(21, "KEY_R", "KeyR") \
    X(22, "KEY_S", "KeyS") X(23, "KEY_T", "KeyT") X(24, "KEY_U", "KeyU") X(25, "KEY_V", "KeyV") X(26, "KEY_W", "KeyW") X(27, "KEY_X", "KeyX") \
    X(28, "KEY_Y", "KeyY") X(29, "KEY_Z", "KeyZ") \
    X(30, "KEY_1", "Digit1") X(31, "KEY_2", "Digit2") X(32, "KEY_3", "Digit3") X(33, "KEY_4", "Digit4") X(34, "KEY_5", "Digit5") \
    X(35, "KEY_6", "Digit6") X(36, "KEY_7", "Digit7") X(37, "KEY_8", "Digit8") X(38, "KEY_9", "Digit9") X(39, "KEY_0", "Digit0") \
    X(40, "KEY_ENTER", "Enter") X(41, "KEY_ESCAPE", "Escape") X(42, "KEY_BACKSPACE", "Backspace") X(44, "KEY_SPACE", "Space") \
    X(45, "KEY_MINUS", "Minus") X(46, "KEY_EQUAL", "Equal") X(47, "KEY_BRACKET_LEFT", "BracketLeft") X(48, "KEY_BRACKET_RIGHT", "BracketRight") \
    X(49, "KEY_BACKSLASH", "Backslash") X(51, "KEY_SEMICOLON", "Semicolon") X(52, "KEY_QUOTE", "Quote") X(53, "KEY_BACKQUOTE", "Backquote") \
    X(54, "KEY_COMMA", "Comma") X(55, "KEY_PERIOD", "Period") X(56, "KEY_SLASH", "Slash") X(57, "KEY_CAPS_LOCK", "CapsLock") \
    X(73, "KEY_INSERT", "Insert") X(74, "KEY_HOME", "Home") X(75, "KEY_PAGE_UP", "PageUp") X(76, "KEY_DELETE", "Delete") \
    X(77, "KEY_END", "End") X(78, "KEY_PAGE_DOWN", "PageDown") X(79, "KEY_RIGHT", "ArrowRight") X(80, "KEY_LEFT", "ArrowLeft") \
    X(81, "KEY_DOWN", "ArrowDown") X(82, "KEY_UP", "ArrowUp") \
    X(84, "KEY_PAD_DIVIDE", "NumpadDivide") X(85, "KEY_PAD_MULTIPLY", "NumpadMultiply") X(86, "KEY_PAD_SUBTRACT", "NumpadSubtract") \
    X(87, "KEY_PAD_ADD", "NumpadAdd") X(88, "KEY_PAD_ENTER", "NumpadEnter") X(89, "KEY_PAD_1", "Numpad1") X(90, "KEY_PAD_2", "Numpad2") \
    X(91, "KEY_PAD_3", "Numpad3") X(92, "KEY_PAD_4", "Numpad4") X(93, "KEY_PAD_5", "Numpad5") X(94, "KEY_PAD_6", "Numpad6") \
    X(95, "KEY_PAD_7", "Numpad7") X(96, "KEY_PAD_8", "Numpad8") X(97, "KEY_PAD_9", "Numpad9") X(98, "KEY_PAD_0", "Numpad0") \
    X(99, "KEY_PAD_DECIMAL", "NumpadDecimal") X(100, "KEY_INTL_BACKSLASH", "IntlBackslash") \
    X(112, "KEY_CONTROL_LEFT", "ControlLeft") X(113, "KEY_SHIFT_LEFT", "ShiftLeft") X(114, "KEY_ALT_LEFT", "AltLeft") \
    X(116, "KEY_CONTROL_RIGHT", "ControlRight") X(117, "KEY_SHIFT_RIGHT", "ShiftRight") X(118, "KEY_ALT_RIGHT", "AltRight")
// Further constants of the language, put in front of the game like the keys (a game's own global of the same name wins).
#define EW_CONST_LIST(X) \
    X("MOUSE_LEFT", 0) X("MOUSE_RIGHT", 1) X("MOUSE_MIDDLE", 2) X("MOUSE_BACK", 3) X("MOUSE_FORWARD", 4) \
    X("VIEW_FIT", 0) X("VIEW_EXPAND", 1) X("FLIP_X", 1) X("FLIP_Y", 2)

// ---- a run ---------------------------------------------------------------------------------------------------------------
enum EwStatus : int32_t {
    EW_RUNNING = 0,
    EW_FINISHED = 1,       // finish() was called; the only status with a valid result
    EW_TRAPPED = 2,        // a trap in @entry or @on_step: the run is invalid (ew_diag says where)
    EW_NOT_STARTED = 3,    // the source does not compile, or a limit is out of range (ew_diag)
    EW_STEP_LIMIT = 4,     // limits.steps were played without a finish
    EW_LOG_LIMIT = 5,      // with EW_RECORD: the log with the step asked for would pass limits.log_bytes; that step was not played
    EW_WORK_LIMIT = 6      // @entry and the steps have used limits.work_run units or more together, without a finish
};
// After a step (and after @entry) the first of these that fits: trapped, finished, step limit, work limit. Memory that ran out in
// @entry or a step counts as a trap ("internal" line in ew_diag).
// What ew_step answers besides a status, in this order, before anything has happened: the run is over, the record is not allowed.
constexpr int32_t EW_RUN_IS_OVER = -1, EW_BAD_INPUT = -2;

// Why a replay is no valid finished run. Checked in the order: 1 2 3 4 5 6 7 8 9 11 10 23, then the whole body (12 to 15), then the
// source is compiled (19) and @entry runs (18, 20, 21), then 14 for a mouse outside the view anywhere in the log, then the steps (16,
// 18, 20, 21), at the end 17. 22 can come at any point.
enum EwReason : int32_t {
    EW_OK = 0,
    EW_R_TOO_BIG = 1,      // more bytes than limits.log_bytes
    EW_R_SHORT = 2,        // fewer bytes than the head
    EW_R_MAGIC = 3,
    EW_R_VERSION = 4,
    EW_R_HEAD = 5,         // a reserved bit, or another head size
    EW_R_LENGTH = 6,       // params and body are not as long as the head says: cut off, or bytes behind them
    EW_R_STEP_LIMIT = 7,   // more steps than limits.steps
    EW_R_LIMITS = 8,       // recorded with another work_step, work_entry or depth
    EW_R_ENGINE = 9,       // recorded with another build
    EW_R_SOURCE = 10,      // recorded with another game source
    EW_R_SEED = 11,
    EW_R_CUT = 12,         // the body ends inside a record
    EW_R_CODING = 13,      // a record is not written in the one allowed way
    EW_R_RANGE = 14,       // an unknown key, button or flag, a mouse outside the view
    EW_R_STEP_COUNT = 15,  // the body holds fewer or more steps than the head says
    EW_R_AFTER_FINISH = 16,// steps after finish()
    EW_R_NOT_FINISHED = 17,// all steps played, finish() never called
    EW_R_TRAP = 18,        // the run trapped (also in @entry)
    EW_R_COMPILE = 19,     // the source does not compile, or a limit is out of range
    EW_R_MEMORY = 20,      // the engine ran out of memory; also what JavaScript says when ew_replay gives null
    EW_R_WORK = 21,        // the run used limits.work_run units without a finish: longer or dearer than the caller allows
    EW_R_ENGINE_STOPPED = 22,  // only from ember_window.mjs, never from the core: the JavaScript engine stopped the module (its stack was full,
                           // an unreachable). It says nothing about the run: check it again or look at it, do not call it false
    EW_R_PARAMS = 23       // recorded with other params: another count, another value, another order
};

// ---- the log, version 2 ----------------------------------------------------------------------------------------------------
// head, 100 bytes: "EWLG", u8 version, u8 flags, u16 head size, u32 steps, u32 body bytes, u32 seed, u32 work_step, u32 work_entry,
// u32 depth, 32 bytes engine hash, 32 bytes SHA-256 of the source, u32 number of params. Then the params, i64 each, in their order, then
// the body, nothing after it. (Version 1 had no params: a head of 96 bytes, and the body behind it. It is refused.)
// A reader compares the number of params with its caller's before it looks at one, and then one after the other: nothing in it is as large as the log says.
// The body is a row of records against "the step before" (before step 1: all zero, mouse 0,0, no focus):
//   1nnnnnnn          the step before once more, n + 1 times (1 to 127)
//   11111111 V        the step before once more, 128 + V times
//   000wfbkm ...      one step with changes, in this order:
//        m  zigzag V dx, zigzag V dy (not both 0)
//        k  u8 count (1..), then the numbers of the keys that changed, rising
//        b  u8 the new buttons   f  u8 the new flags   w  i8 the new wheel
// V is a LEB128 number without needless bytes: at most 5 bytes for a repeat, 3 for a mouse difference.
// There is exactly one way to write a run: two repeats never follow each other, a step equal to the one before is always a repeat,
// a named field has changed. A reader refuses everything else, so what a reader accepts it would write again byte for byte.
constexpr uint32_t kLogHead = 100;
constexpr uint32_t kLogParamBytes = 8;
constexpr uint8_t  kLogVersion = 2;
constexpr uint8_t  kLogFlagCompiled = 1;   // reserved, never set, refused: a game compiled ahead of time plays the same run, so its log says nothing about it
constexpr uint8_t  kLogMouse = 1, kLogKeys = 2, kLogButtons = 4, kLogFlags = 8, kLogWheel = 16, kLogRepeat = 128;
enum EwLogAt : uint32_t { EW_L_MAGIC = 0, EW_L_VERSION = 4, EW_L_FLAGS = 5, EW_L_HEAD = 6, EW_L_STEPS = 8, EW_L_BODY = 12, EW_L_SEED = 16,
                          EW_L_WORK_STEP = 20, EW_L_WORK_ENTRY = 24, EW_L_DEPTH = 28, EW_L_ENGINE = 32, EW_L_SOURCE = 64,
                          EW_L_PARAMS = 96 };

// ---- random numbers --------------------------------------------------------------------------------------------------------
// next(s): s += 0x9e3779b97f4a7c15; z = s; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9; z = (z ^ z >> 27) * 0x94d049bb133111eb; z ^ z >> 31
// rnd(n): n <= 0 gives 0 and draws nothing; n <= 2^32: ((next >> 32) * n) >> 32; else next % n.
// The rules' stream starts at the seed, the stream of @on_draw at the seed ^ kDrawStream.
constexpr uint64_t kDrawStream = 0xd1b54a32d192ed03ull;

// ---- the state hash --------------------------------------------------------------------------------------------------------
// FNV-1a 64 (start 0xcbf29ce484222325, factor 0x100000001b3) over these bytes, numbers little-endian:
//   "EWS1", u32 step, u8 finished, i32 finish reason, u64 state of the rules' stream, 16 x i64 results, i32 view w, i32 view h,
//   i32 view mode, the 24 bytes of the last step's EwInput, u32 count of the globals that follow, then every global that is not
//   const, in the order of Program::globals after sema (the source's order, then the hidden ones of local lists); and last, only when the
//   run has params: u32 their number, then each as i64.
// A value by its type: whole numbers, typed enums and fn handles their 1, 2, 4 or 8 bytes; bool one byte 0 or 1; f32 and f64 their
// bits, every NaN as 0x7fc00000 or 0x7ff8000000000000; T[N] its elements; a struct (also T[..N]) its fields in order, never bytes
// between them; an enum with payload its tag and the fields of that variant; T[] u64 its place in the globals block, i64 length,
// the elements (place 2^64 - 1 and no elements if it should ever point outside); T[..] i64 length, the elements; a map i64 length,
// then key and value in the map's order; a text in a map i64 length and its bytes. No address is ever part of it.
// After a trap: the state as the trap left it, step and input those of the step that trapped.
constexpr uint64_t kHashStart = 0xcbf29ce484222325ull, kHashFactor = 0x100000001b3ull;

// ---- the draw list ---------------------------------------------------------------------------------------------------------
// 32-bit words. Word 0 of a command is op | words << 8 (word 0 counted), so a reader can step over an op it does not know. Numbers
// are f32 bits unless said otherwise. Places are units of the view from its middle, x to the right, y down; unit(), camera() and
// zoom() are already worked in (zoom also in w h r t s sx sy), so a command needs nothing from the ones before it, the clip excepted.
// Later commands cover earlier ones. Colours are the bytes r, g, b, a in memory, not multiplied with a. unit(), camera(), zoom(), color(), tint(), scale(), turn(), pen(), cursor(), textsize() and the clip start
// afresh with every @on_draw: 1, (0,0), 256, white, white, (256,256), 0, 1, (0,0), 1, none.
enum EwDrawOp : uint32_t {
    EW_D_CLEAR = 1,     // color: the view (fit) or the whole canvas (expand), its alpha counts as 255
    EW_D_RECT = 2,      // x y w h color            top left corner, w and h >= 0
    EW_D_FRAME = 3,     // x y w h t color          the outline, t thick, inside the rectangle
    EW_D_LINE = 4,      // x0 y0 x1 y1 t color      round ends
    EW_D_DISC = 5,      // x y r color
    EW_D_RING = 6,      // x y r t color            t thick, inside r
    EW_D_SPRITE = 7,    // id|flags<<16 x y sx sy a tint   x y is the MIDDLE, sx sy the size of one pixel, a the turn in radians, clockwise;
                        //                          first flipped (flags 1 x, 2 y), then turned; every pixel times tint / 255
    EW_D_TEXT = 8,      // x y s color n(u32) bytes...     x y the top left corner, s the size of one font pixel, 4 s from letter to letter, 5 s
                        //                          high; one line (a new line in text() is a new command); bytes filled up with 0; a byte
                        //                          outside 32 to 126 shows as '?'
    EW_D_CLIP = 9,      // x y w h                  whatever follows shows only here; unit() counts, camera() and zoom() do not
    EW_D_NOCLIP = 10    //
};
constexpr uint32_t kMaxDrawWords = 262144;   // 1 MiB. What does not fit any more is dropped and ew_draw_cut() says so; no trap.
constexpr uint32_t kMaxTextBytes = 1024;     // of one text() call; the rest is not drawn
constexpr int64_t  kDrawPlace = 1000000;     // places and sizes are clamped to +- this before unit() divides them
// No command is made for: a width, height or radius of 0 or less, an empty text, spr() of an id nothing was put in.

// ---- sound ----------------------------------------------------------------------------------------------------------------
// The records of Ember Pocket (console/core/ember_console.hpp, 5 x i32: wave and flags, f0, f1, ms, volume), so that its player can
// play them. At most 32 from the game and 12 from the music a step; more are dropped. What a game does with sound never comes back to
// it: every sound native returns nothing, and its work is charged alike whether sound is on or not.
constexpr int kSoundFields = 5, kMaxSounds = 32, kMaxMusicSounds = 12, kSoundFilterWords = 24, kSoundMixWords = 16;

struct EwRun;   // everything one run owns

// ---- a game compiled ahead of time (docs/planning/plan_EMBER_WINDOW_COMPILED.md) ------------------------------------------------
// ew_compile turns a source into a WebAssembly module of its own, game.wasm: the same lowered code that the interpreter runs, for exactly this build of
// the engine. A run that uses it gives the same results, traps, units, state hash and log as the interpreter, only faster; nothing in a log says which it was.
// The module takes the engine's memory (env.memory) and natives (ember.<name>), holds no data and writes nothing when it is instantiated. It gives a function
// "@<slot>" for each of @entry, @on_step, @on_draw, and its two counters ember_depth and ember_sp. Its custom section "ember_window.game" holds the notes:
//   "EWGM", u8 version, u8 0, u16 0, 32 bytes engine hash, 32 bytes SHA-256 of the source, u32 address of the area, u32 bytes used of it, u32 bytes of
//   shadow stack, u32 place and u32 size of the texts, u32 place and u32 size of the globals (places from the start of the area), u32 least and u32 most
//   limits.depth it is good for, 3 x i32 slots (@entry, @on_step, @on_draw; -1 none), u32 n and n texts (u32 length, bytes), u32 n and n places that can trap (u8 reason, u8 0, u16 text, u32
//   line, u32 column), then the bytes of the texts of the game, then the SHA-256 of all of the notes before it. Nothing behind it.
// The area is a part of the engine's memory at a fixed address: 64 bytes for the trap, then the shadow stack, the texts, the globals. One run lies in it at
// a time; the core moves another one in when that one is called (a copy of two globals blocks), so any number of runs may be played in turns.
constexpr uint32_t kGameArea = 2097152;
constexpr uint8_t  kGameVersion = 1;
constexpr uint32_t kGameTrapBytes = 64;         // before the shadow stack: u32 number of the place (from 1; 0 none), i64 a at +8, i64 b at +16
constexpr uint32_t kGameNativeStack = 524288;   // bytes of the JavaScript engine's own stack that a compiled game may need at the most; a game that could need more is refused
#define EW_GAME_SECTION "ember_window.game"

struct EwGame;   // the notes of a game.wasm that this engine has been told of

}  // namespace ember::window

// ---- the C interface ------------------------------------------------------------------------------------------------------
// One thread at a time per process (the frontend keeps process-wide tables); any number of runs, one after another or side by side.
// A pointer that a function gives stays good until the next call with the same run. A source or log that is handed in is copied or done
// with when the call returns. No function throws. What was read from the last sources (four at most, 256 KiB of text together, a longer one alone) is kept for the next run of
// the same source, and given back when there is no memory for something else: no run can notice it (window_kept.cpp).
using ember::window::EwInput;
using ember::window::EwLimits;
using ember::window::EwRun;
using ember::window::EwGame;

enum EwStartFlag : uint32_t {
    EW_RECORD = 1,       // keep the log
    EW_SOUND = 2,        // make sound records; without it the sound natives only charge their work
    EW_ANY_ENGINE = 4    // ew_replay: take a log of another build (tests and tools; never for a ranked run)
};

EW_API uint32_t ew_abi_version(void);
// 32 bytes: SHA-256 of the .wasm file with these 32 bytes as 0xEE; natively all 0xEE. In the file they stand behind the 32 letters of
// EW_ENGINE_MARK and a 0. The core defines them once, volatile const, all 0xEE; the build puts the hash there and refuses a file in
// which the mark does not stand exactly once.
#define EW_ENGINE_MARK "EMBER-WINDOW-ENGINE-HASH-FOLLOWS"
EW_API const uint8_t* ew_engine_hash(void);
// 95 letters from ' ', the console's font (console_font.inc): row r from the top, column c from the left is bit 3 * (4 - r) + 2 - c. a to z
// have the pictures of A to Z.
EW_API const uint16_t* ew_font(void);
EW_API void* ew_alloc(uint32_t bytes);            // null when there is no memory
EW_API void ew_free(void* p);

// Compiles the source and runs @entry. Null only when there is no memory (then nothing is left behind); else look at ew_status:
// EW_NOT_STARTED with lines in ew_diag, EW_TRAPPED for a trap in @entry, EW_WORK_LIMIT, EW_RUNNING. limits: null = kDefaultLimits. params: n_params numbers, copied.
EW_API EwRun* ew_start(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const int64_t* params = nullptr, uint32_t n_params = 0);
EW_API void ew_destroy(EwRun* run);               // null is allowed
EW_API int32_t ew_status(const EwRun* run);
EW_API EwInput* ew_input(EwRun* run);             // the caller writes the next step's record here (all zero at first; it stays as written)
EW_API int32_t ew_step(EwRun* run);               // one step with that record: the new status, EW_RUN_IS_OVER or EW_BAD_INPUT
EW_API uint32_t ew_steps(const EwRun* run);       // steps played, one that trapped included
EW_API uint32_t ew_units(const EwRun* run);       // work of the last @entry, @on_step or @on_draw
EW_API uint64_t ew_units_run(const EwRun* run);   // work of @entry and all steps together: what limits.work_run is compared with
EW_API const int64_t* ew_results(const EwRun* run);   // 16
EW_API int32_t ew_finish_reason(const EwRun* run);    // 0 while finish() was not called
EW_API uint64_t ew_state_hash(const EwRun* run);      // 0 when nothing was started (EW_NOT_STARTED)
EW_API const char* ew_diag(EwRun* run, uint32_t* len);    // lines "kind TAB line TAB column TAB text LF" (kinds: lex parse
                                                          // sema load lower internal warn trap draw, and compiled from ew_compile); a TAB or LF in a text is a space
EW_API const char* ew_trace(EwRun* run, uint32_t* len);
EW_API void ew_trace_clear(EwRun* run);
EW_API const uint8_t* ew_log(EwRun* run, uint32_t* len);  // the log of all steps so far, head filled in; null without EW_RECORD

// Plays a whole log: @entry and @on_step only. The run it gives is over; ew_reason says whether it counts, the other functions read it.
// A log refused by its bytes alone (reasons 1 to 15) gives a run of status EW_NOT_STARTED: no steps, results 0. Null: no memory.
EW_API EwRun* ew_replay(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags,
                        const int64_t* params = nullptr, uint32_t n_params = 0);
EW_API int32_t ew_reason(const EwRun* run);       // EwReason; EW_OK also for a run of ew_start

// ---- a game compiled ahead of time
// The notes of a game.wasm (copied). number: the caller's own number for the instance it has made of the module; the core hands it back when it calls a
// function of the game (the import below). Null: no memory. A game must outlive the runs that use it.
EW_API EwGame* ew_game(const uint8_t* notes, uint32_t len, uint32_t number);
EW_API void ew_game_free(EwGame* game);
// Why this game.wasm cannot be used for this source with these limits: a sentence for whoever builds the page, empty when it fits. Ask before every
// ew_start_game and ew_replay_game: they take a game that fits and say nothing sensible about another. src null: only whether it belongs to this engine.
EW_API const char* ew_game_misfit(EwGame* game, const uint8_t* src, uint32_t src_len, const EwLimits* limits, uint32_t* len);
// The place of a native in the module's table of functions, for the imports ember.<name> of a game.wasm ($fmod is the remainder of floats); 0: unknown.
EW_API uint32_t ew_native(const char* name, uint32_t len);
// Where this build has what a game.wasm is made for: the address of the area, of the work counter (i64) and of the depth limit (i32). For ew_compile.
EW_API void ew_game_places(uint32_t out[3]);
EW_API EwRun* ew_start_game(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, uint32_t flags, const EwGame* game,
                            const int64_t* params = nullptr, uint32_t n_params = 0);
EW_API EwRun* ew_replay_game(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags,
                             const EwGame* game, const int64_t* params = nullptr, uint32_t n_params = 0);
#if defined(__EMSCRIPTEN__)
// The one function the core asks of its loader (import ember_window.game_call): sets the game's two counters to their start, writes 0 to the u32 at `trap`, calls
// "@<slot>" of the instance `number` and gives 0 when it returned, 1 when it stopped with a number other than 0 at `trap`. Anything else that stops it (the
// JavaScript engine's stack, a fault of the compiled code) is 2: the instance of the engine is not to be used again. A C++ exception is thrown on as it is.
extern "C" __attribute__((import_module("ember_window"), import_name("game_call"))) int32_t ew_game_call(uint32_t number, int32_t slot, uint32_t* trap);
#endif

// In ember_window_compile.wasm only, the second module, which the developer needs and no page or server loads. It is the engine with the emitter (12 % more to
// download), and the 32 bytes behind its mark are not its own hash but that of the engine of the same build: the one it makes games for.
// ew_compile runs nothing: the "run" it gives has status EW_NOT_STARTED and is there for ew_diag, ew_module and ew_destroy. A source that does not compile has
// the lines ew_start would give; a sound one that uses something compiled code does not have gets lines of the kind "compiled", one for each place: that
// game stays on the interpreter. ew_module: the bytes of game.wasm, null when there are none. places: ew_game_places of the engine.
#define EW_COMPILER_API EW_API
EW_COMPILER_API EwRun* ew_compile(const uint8_t* src, uint32_t len, const uint32_t places[3]);
EW_COMPILER_API const uint8_t* ew_module(EwRun* run, uint32_t* len);

// The picture. alpha is clamped to 0..255; view_w, view_h: what is visible, in units: in fit mode the view's own count whatever stands
// here, in expand mode they are clamped to the view's own size .. 32767. Allowed in every status but EW_NOT_STARTED (then 1).
// 0, or 1 when @on_draw trapped: a "draw" line in ew_diag (one, the last), an empty list, and the run itself unchanged.
EW_API int32_t ew_draw(EwRun* run, int32_t alpha, int32_t view_w, int32_t view_h);
EW_API const uint32_t* ew_draw_list(EwRun* run, uint32_t* words);
EW_API uint32_t ew_draw_cut(const EwRun* run);    // commands dropped because the list was full
EW_API void ew_view(const EwRun* run, int32_t out[3]);    // w, h, mode
// out: kind (0 none, 1 pixels, 2 a picture of the page's), width, height, bytes. kind 1: width * height * 4 bytes r g b a; kind 2: the name.
EW_API const uint8_t* ew_sprite(const EwRun* run, uint32_t id, uint32_t out[4]);

// The sound of the last step (of @entry and step 1 together, after step 1).
EW_API const int32_t* ew_sounds(const EwRun* run, uint32_t out[2]);   // out: records, index of the first music record
EW_API const int32_t* ew_sound_filters(const EwRun* run);             // 3 x 8
EW_API const int32_t* ew_sound_mix(const EwRun* run);                 // 16
