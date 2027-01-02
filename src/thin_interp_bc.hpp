// thin_interp_bc.hpp: the instructions the ThinIR interpreter really runs, and the decoder that makes them.
//
// A ThinFunction is decoded once (the result is kept in ThinFunction::InterpSide) into a flat vector of 16-byte BcInstr records.
//
// ONE ADDRESS SPACE FOR OPERANDS. A call's frame, its registers and its constants lie in one block, and an operand is a byte offset from the
// top of the frame ("loc"): below 0 a slot of the frame, 0 a word that is always 0, above it the registers (register v at 8 * v) and after
// them the constants. So an instruction reads `a local + a constant` and writes another local without a move, whatever they are.
//
// THE DECODER works in four steps (struct Decoder):
//   1. facts: what every operation of the ThinIR function writes and reads, and whether every read comes after a write of the same kind on
//      every path. A function of which that cannot be shown (only hand-made or damaged IR) is decoded into FALLBACK instructions alone: each
//      runs the canonical handler (exec_fallback_instr), which keeps a tag for every register and traps on a read of an undefined one.
//   2. every ThinIR operation becomes one or a few instructions, or a FALLBACK to its canonical handler where it is rare or odd.
//   3. per block: a value that is only loaded is read where it lies, a result goes straight to where it is stored, what nobody reads goes,
//      and the pairs and triples that the carts run most are one instruction (bounds check + address + load, compare + branch, ...).
//      A small block that only tests something is copied into the blocks that jump to it.
//   4. layout: jump targets, the map from instruction to source operation.
//
// WHAT IS TAKEN FOR GRANTED, and who keeps it. The lowering and the passes always do; of a loaded module the memory check
// (thin_ir_memory.cpp) asks for it, or the decoder gives the function up and runs its canonical handlers:
//   * the number of a block is its place in ThinFunction::blocks (jump targets and catch blocks are taken as places): the memory check.
//     A place beyond the function: reads_ok.
//   * an address in the frame only goes up from where IndexAddr, FieldAddr or MakeSlice took it. What lies below is not exposed: a word there
//     may live in a register, and a home nobody names is not written at all (addressed, needs_no_home): the memory check.
//   * agg_exts holds every byte an address into a described aggregate can reach. It is not serialized; a loaded function has none, and then
//     everything from the address to the top counts as reached (aggregate).
//   * a place may be written while another word is still read from it: two words are read before either is written (ahead_of).
//   * every register is written before it is read, holds one kind of value and has one home; a pair lies in two neighbours: facts, reads_ok,
//     place. Otherwise the function runs canonically.
//   * an operation whose meaning hangs on a type has one: thin_defs for those with a target register, step for the others.
//   * a width of a number behind an address is 1, 2, 4 or 8 and the step of an index at least 1: the memory check (the canonical handlers take
//     0 as "no byte" and "no step", native code as 8 and 1, so here step leaves it to them).
//   * offsets of places lie in the frame: every one is clamped or asked (mark, whole, is_place, frame_slot_ok), and validate_thin_function has
//     looked at them before.
//   * a call passes what its callee takes: callee_fits at the first call from a site; for natives the loader compares the signatures.
//   * the text of a literal lies in the function's data: make_literal, each time.
//
// WHAT NEVER CHANGES: a value to the last bit, the units (the budget checks stay where the lowering put them, and the charge at a function's
// entry is counted on the ThinIR), which operation traps first, and the source operation a trap is reported at: an instruction that stands for
// several operations holds at most one that can trap, and the map names that one. docs/planning/plan_INTERP_SPEED.md has the counts behind the
// choice of instructions; tests/interp_bytecode_test.cpp checks the decoder's output with audit() below.
#pragma once

#include "thin_ir.hpp"
#include "ast.hpp"
#include "context.hpp"   // context_t::MAX_THROWN_PAYLOAD_BYTES

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ember {
namespace interp_bc {

// Compact VReg storage tag (1 byte per VReg; paired with uint64_t vraw[]): only the canonical handlers look at it.
//   VT_NONE  = 0: undefined (v == 0 reads as 0; anything else traps)
//   VT_INT   = 1: unhomed int/bool, ALREADY normalized in vraw[v]
//   VT_FLT   = 2: unhomed float (f32 already rounded), double bits in vraw[v]
//   VT_HOMED = 3: lives in frame slot vinfo[v].frame_off (or slice/lambda)
enum VTag : uint8_t {
    VT_NONE  = 0,
    VT_INT   = 1,
    VT_FLT   = 2,
    VT_HOMED = 3,
};

// Pre-classified integer normalization (avoids chasing const Type* on hot ops).
enum NormKind : uint8_t {
    NORM_NONE = 0, // i64, u64, ptr, fn_handle, void, null
    NORM_I8   = 1,
    NORM_U8   = 2,
    NORM_I16  = 3,
    NORM_U16  = 4,
    NORM_I32  = 5,
    NORM_U32  = 6,
    NORM_BOOL = 7, // plain bool: mask 0xFF
};

inline bool is_plain_bool_bc(const Type* t) {
    return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda &&
           t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
}

inline NormKind classify_norm(const Type* t) {
    if (!t) return NORM_NONE;
    if (t->is_fn_handle || t->is_slice || t->is_lambda ||
        t->array_len != 0 || !t->struct_name.empty())
        return NORM_NONE;
    switch (t->prim) {
    case Prim::I8:   return NORM_I8;
    case Prim::U8:   return NORM_U8;
    case Prim::I16:  return NORM_I16;
    case Prim::U16:  return NORM_U16;
    case Prim::I32:  return NORM_I32;
    case Prim::U32:  return NORM_U32;
    case Prim::Bool: return is_plain_bool_bc(t) ? NORM_BOOL : NORM_NONE;
    default:         return NORM_NONE;
    }
}

inline int64_t apply_norm(int64_t v, uint8_t nk) {
    switch (nk) {
    case NORM_NONE: return v;
    case NORM_I8:   return int64_t(int8_t(uint8_t(v)));
    case NORM_U8:
    case NORM_BOOL: return int64_t(uint64_t(v) & 0xFFu);
    case NORM_I16:  return int64_t(int16_t(uint16_t(v)));
    case NORM_U16:  return int64_t(uint64_t(v) & 0xFFFFu);
    case NORM_I32:  return int64_t(int32_t(uint32_t(v)));
    case NORM_U32:  return int64_t(uint64_t(v) & 0xFFFFFFFFu);
    default:        return v;
    }
}


// How an instruction uses its three operand fields.
enum OpMode : uint8_t {
    M_N = 0,   // not used
    M_W = 1,   // a loc: eight bytes are written
    M_R = 2,   // a loc: eight bytes are read
    M_I = 3,   // a number (a distance, a cost, an index of a table)
    M_F = 4,   // an offset of frame bytes that need not be a whole slot (in `a` written, in `b` read)
    M_J = 5,   // a jump target
    M_U = 6,   // a loc: eight bytes are read and written
};
enum OpProp : uint8_t {
    P_TRAP  = 1,    // can trap, or changes what the next budget or depth check sees: never dropped
    P_LOAD  = 2,    // reads the globals or memory behind an address
    P_STORE = 4,    // writes memory behind an address
    P_CALL  = 8,    // runs other code
    P_END   = 16,   // ends a block (nothing follows)
    P_EXT   = 32,   // takes a second word: x = a loc that is read, y = a number
    P_GLOB  = 64,   // writes the globals
};

// Every opcode once: the enum, the table of operand modes, the computed-goto table in thin_interp.cpp and the names of the counting build
// (EMBER_INTERP_STATS) are all made from this list, so they cannot run out of step. [x] is the word at loc x, g the globals, fp the frame top.
#define EMBER_BC_OPS(X) \
    X(FALLBACK,      I, I, N, P_TRAP)           /* the canonical handler of block a, operation b */ \
    X(TERM_FALLBACK, I, N, N, P_TRAP | P_END)   /* the canonical terminator of block a */ \
    X(EXT,           N, N, N, 0)                /* the second word of a P_EXT instruction (a = x, b = y); never run */ \
    /* moves */ \
    X(MOV,    W, R, N, 0) \
    X(NORM,   W, R, N, 0)                       /* narrowed to flags = NormKind */ \
    X(F2F32,  W, R, N, 0)                       /* a float rounded to f32 */ \
    X(LDFW,   W, F, N, 0)                       /* eight frame bytes at any offset, narrowed to flags */ \
    X(LDF32,  W, F, N, 0)                       /* an f32 in the frame */ \
    X(STFW,   F, R, N, 0)                       /* the low aux bytes */ \
    X(STF32,  F, R, N, 0) \
    /* globals: c = the distance */ \
    X(LDG,    W, N, I, P_LOAD) \
    X(LDGW,   W, N, I, P_LOAD)                  /* aux bytes, narrowed to flags */ \
    X(LDGF32, W, N, I, P_LOAD) \
    X(LDGP,   W, N, I, P_LOAD)                  /* a pointer that is stored as a distance from g */ \
    X(STG,    N, R, I, P_GLOB) \
    X(STGW,   N, R, I, P_GLOB) \
    X(STGF32, N, R, I, P_GLOB) \
    X(STGP,   N, R, I, P_GLOB) \
    /* memory behind an address: [b] + c (loads), [a] + c (stores of [b]) */ \
    X(LDA,    W, R, I, P_LOAD) \
    X(LDAW,   W, R, I, P_LOAD) \
    X(LDAF32, W, R, I, P_LOAD) \
    X(STA,    R, R, I, P_STORE) \
    X(STAW,   R, R, I, P_STORE) \
    X(STAF32, R, R, I, P_STORE) \
    X(LIT,    W, I, I, P_TRAP)                  /* [a], [a + 8] = pointer and length of a fresh copy of the text of operation c in block b */ \
    /* addresses: aux = the size of an element */ \
    X(ADDRG,  W, N, I, 0)                       /* g + c */ \
    X(ADDRF,  W, N, I, 0)                       /* fp + c */ \
    X(IDXG,   W, R, I, 0)                       /* g + c + [b] * aux */ \
    X(IDXF,   W, R, I, 0)                       /* fp + c + [b] * aux */ \
    X(IDXR,   W, R, R, 0)                       /* [b] + [c] * aux */ \
    /* whole numbers */ \
    X(ADD,    W, R, R, 0) \
    X(MADD,   W, R, R, P_EXT)                   /* [b] * [c] + [x] */ \
    X(SUB,    W, R, R, 0) \
    X(MUL,    W, R, R, 0) \
    X(AND,    W, R, R, 0) \
    X(OR,     W, R, R, 0) \
    X(XOR,    W, R, R, 0) \
    X(SHL,    W, R, R, 0) \
    X(SHR,    W, R, R, 0)                       /* unsigned */ \
    X(SAR,    W, R, R, 0) \
    X(DIV,    W, R, R, P_TRAP)                  /* flags = NormKind | unsigned << 7, aux = bits */ \
    X(MOD,    W, R, R, P_TRAP) \
    X(NEG,    W, R, N, 0) \
    X(NOT,    W, R, N, 0)                       /* [b] == 0 */ \
    X(BITNOT, W, R, N, 0) \
    X(EQ,     W, R, R, 0) \
    X(NE,     W, R, R, 0) \
    X(LT,     W, R, R, 0) \
    X(LE,     W, R, R, 0) \
    X(LTU,    W, R, R, 0) \
    X(LEU,    W, R, R, 0) \
    X(LAND,   W, R, R, 0) \
    X(LOR,    W, R, R, 0) \
    /* floats: flags = f32 */ \
    X(FADD,   W, R, R, 0) \
    X(FSUB,   W, R, R, 0) \
    X(FMUL,   W, R, R, 0) \
    X(FDIV,   W, R, R, 0) \
    X(FMOD,   W, R, R, 0) \
    X(FCMP,   W, R, R, 0)                       /* flags = predicate */ \
    X(I2F,    W, R, N, 0)                       /* flags: 1 = the source is u64, 2 = to f32 */ \
    X(F2I,    W, R, N, 0)                       /* flags: 1 = unsigned; aux = bits */ \
    /* guards */ \
    X(BUDGET, N, I, N, P_TRAP)                  /* b = the cost */ \
    X(DEPTH,  N, N, N, P_TRAP) \
    X(BCK,    N, R, R, P_TRAP)                  /* [b] below [c], unsigned; flags = range check */ \
    /* calls: b = the call site; flags: 1 = with the depth check before it, 2 = the result is a pair ([a], [a + 8]) */ \
    X(CALLN,  W, I, N, P_TRAP | P_CALL) \
    X(CALLS,  W, I, N, P_TRAP | P_CALL) \
    /* an element, with the bounds check of its index [b] against the length [x]; aux = the size of an element */ \
    X(ELG,    W, R, I, P_TRAP | P_LOAD | P_EXT) /* [a] = the word at g + c + [b] * aux */ \
    X(ELGW,   W, R, I, P_TRAP | P_LOAD | P_EXT) /* as ELG, 1 << (flags >> 4) bytes narrowed to flags & 7 */ \
    X(ELGA,   W, R, I, P_TRAP | P_EXT)          /* [a] = g + c + [b] * aux */ \
    X(ELR,    W, R, R, P_TRAP | P_LOAD | P_EXT) /* [a] = the word at [c] + [b] * aux + y */ \
    X(ELRW,   W, R, R, P_TRAP | P_LOAD | P_EXT) /* as ELR, 1 << (flags >> 4) bytes narrowed to flags & 7 */ \
    X(ELRA,   W, R, R, P_TRAP | P_EXT)          /* [a] = [c] + [b] * aux */ \
    /* jumps */ \
    X(JMP,    J, N, N, P_END) \
    X(BUDGET_JMP, J, I, N, P_TRAP | P_END) \
    X(BEQ,    J, R, R, 0)                       /* to a if [b] == [c], else on */ \
    X(BNE,    J, R, R, 0) \
    X(BLT,    J, R, R, 0) \
    X(BLE,    J, R, R, 0) \
    X(BLTU,   J, R, R, 0) \
    X(BLEU,   J, R, R, 0) \
    X(BEQG,   J, R, I, P_LOAD)                  /* to a if [b] == the word at g + c, else on */ \
    X(BNEG,   J, R, I, P_LOAD) \
    X(BLTG,   J, R, I, P_LOAD) \
    X(BGEG,   J, R, I, P_LOAD) \
    /* the end of a loop: [b] += [x]; the budget check for y; to a if [b] is below [c], or below the word at g + c */ \
    X(FORLT,  J, U, R, P_TRAP | P_EXT) \
    X(FORLTG, J, U, I, P_TRAP | P_LOAD | P_EXT) \
    X(BFC,    J, R, R, 0)                       /* floats: flags = predicate | (jump if it does not hold) << 3 */ \
    X(RET_VOID, N, N, N, P_END) \
    X(RET_INT,  N, R, N, P_END) \
    X(RET_FLT,  N, R, N, P_END) \
    X(TERM_TRAP, I, N, N, P_TRAP | P_END)       /* a = the block */

enum BcOp : uint8_t {
#define EMBER_BC_ENUM(n, a, b, c, p) OP_##n,
    EMBER_BC_OPS(EMBER_BC_ENUM)
#undef EMBER_BC_ENUM
    OP_COUNT
};
struct BcOpInfo { uint8_t a, b, c, p; };
inline constexpr BcOpInfo kBcOps[OP_COUNT] = {
#define EMBER_BC_INFO(n, a, b, c, p) {M_##a, M_##b, M_##c, uint8_t(p)},
    EMBER_BC_OPS(EMBER_BC_INFO)
#undef EMBER_BC_INFO
};

struct BcInstr {
    uint8_t op = OP_FALLBACK;
    uint8_t flags = 0;
    uint16_t aux = 0;
    int32_t a = 0;
    int32_t b = 0;
    int32_t c = 0;
};
static_assert(sizeof(BcInstr) == 16, "BcInstr must be 16 bytes");

// Cold parallel source mapping for exact trap location & caller attribution.
constexpr uint32_t kSrcTerm = 0xFFFFFFFFu;
struct BcSrc {
    uint32_t block = 0;
    uint32_t instr = 0; // kSrcTerm for block terminators
};

// A call site (CALLN, CALLS): where the words of its arguments lie, and how they travel. What the callee makes of them is found out at the
// first call and kept as a plan (thin_interp.cpp).
enum class BcWord : uint8_t { Int, F32, F64, SlicePtr, SliceLen, LamSlot, LamEnv };
struct BcArg {
    int32_t loc = 0;
    bool global = false;            // the word lies in the globals, at g + loc
    BcWord k = BcWord::Int;
    const Type* t = nullptr;
};
enum class BcRet : uint8_t { None, Int, F32, F64, Pair };
struct BcSite {
    BcSrc src;
    uint32_t first = 0, n = 0;      // the arguments: BcFunction::args[first, first + n)
    int32_t slot = -1;              // CallScript: the function's place in the dispatch table (-1: found the long way, resolve_callee)
    int32_t handle = 0;             // CallIndirect: the loc of the handle
    bool caller_lambda = false;     // CallIndirect: the handle came from a lambda value
    BcRet ret = BcRet::None;
    uint8_t ret_norm = NORM_NONE;
};

struct BcReg { int32_t frame_off; const Type* type; };   // what the canonical handlers know of a register (as InterpCtx::vinfo)

struct BcFunction {
    std::vector<BcInstr> code;
    std::vector<BcSrc> src_map;
    std::vector<uint32_t> block_pc;      // of blocks that a FALLBACK can jump to (catch blocks, TERM_FALLBACK); kNoPc for a block that is gone
    std::vector<int64_t> consts;
    std::vector<BcSite> sites;
    std::vector<BcArg> args;
    uint32_t n_regs = 1;                 // registers (the constants follow them)
    int32_t zero_bytes = 0;              // so much of the frame, from its top down, is cleared at a call
    int32_t zero_from = 0, zero_to = 0;  // and these registers (locs)
    bool canonical = false;              // FALLBACK only: the registers and their tags start cleared
    const char* why = "";                // (canonical) what the decoder could not show
    bool tables = false;                 // some instruction is a FALLBACK: tags and register facts are needed
    std::vector<uint8_t> tags;           // (tables) the tag of every register, the same for the whole call
    std::vector<BcReg> regs;             // (tables)
};
constexpr uint32_t kNoPc = 0xFFFFFFFFu;

inline bool frame_slot_ok(int32_t frame_size, int32_t off, int64_t len) {
    return len >= 0 && int64_t(off) >= -int64_t(frame_size) &&
           int64_t(off) + len <= 0;
}

inline int int_bits_bc(const Type* t) {
    if (!t) return 64;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}

// Faults for the tests: each makes the decoder wrong in one place, and the comparison of the back ends (or audit) must then fail.
enum BcFault : int {
    BF_None = 0,
    BF_ForwardPastStore = 1,   // a value is still read in its slot after the slot was written
    BF_ForwardPastCall = 2,    // ... after a call that can write the slot through a pointer
    BF_KeepSense = 3,          // a branch that is turned round keeps its condition
    BF_BoundsOneMore = 4,      // the length of a fused element access is one too large
    BF_DropBudget = 5,         // the budget check of a copied loop head is lost
    BF_SkipNorm = 6,           // a narrow result is not narrowed
    BF_TrapPlace = 7,          // a fused element access is reported at its load, not at its bounds check
    BF_DeadLiveOut = 8,        // a register that another block reads counts as dead
    BF_GlobalPastStore = 9,    // a call fetches an argument from the globals after they were written
    BF_LoopStep = 10,          // the fused end of a loop steps one too far
    BF_NotFetched = 11,        // a register that stays in the table is not fetched from the home where a canonical handler wrote it
    BF_StaleHome = 12,         // ... is fetched also when a canonical handler reads it after a decoded instruction wrote it
    BF_Canonical = 100,        // (no fault: every function runs on its canonical handlers; what the others are compared with)
    BF_NoFetch = 101,          // (no fault: no register is fetched, so a function with a home at an odd offset stays canonical; control of the counts)
    BF_WideLoad = 102,         // (no fault: the load of a narrow field counts as a use of eight bytes, so one with a home behind it stays canonical)
};
#if defined(__EMSCRIPTEN__) && !EMBER_INTERP_FAULTS   // (not in the web modules; a test built for the web sets EMBER_INTERP_FAULTS)
constexpr int bc_fault() { return BF_None; }
#else
inline int g_bc_fault = BF_None;   // (set before anything is decoded)
inline int bc_fault() { return g_bc_fault; }
#endif

// ─── what the canonical handlers write and read ───

inline bool is_pair_bc(const Type* t) { return t && (t->is_slice || t->is_lambda); }
inline bool is_float_bc(const Type* t) { return t && t->is_float(); }
inline bool is_f32_bc(const Type* t) { return t && t->prim == Prim::F32; }
inline bool is_call_bc(ThinOp op) {
    return op == ThinOp::CallNative || op == ThinOp::CallScript || op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
}
// A by-value struct or array in the call's result: the callee may write it through a pointer into the caller's frame.
inline bool ret_by_ptr_bc(const ThinInstr& in) {
    const Type* t = in.ret_type;
    return t && (t->array_len > 0 || (t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice && !t->is_lambda && !t->is_fn_handle));
}
inline bool struct_arg_bc(const ThinInstr& in) {
    for (size_t i = 0; i < in.args.size(); ++i)
        if (in.args[i] == 0 && i < in.arg_frame_offs.size() && in.arg_frame_offs[i] != -1) return true;
    return false;
}

// A function to call, without a copy of the caller for every one that is passed (these walkers are long and have many callers: as templates they
// made the web module nearly 40 KB larger). It lives only as long as the call it is passed to.
template <class S> struct FnRef;
template <class R, class... A> struct FnRef<R(A...)> {
    template <class F, class = std::enable_if_t<!std::is_same_v<std::decay_t<F>, FnRef>>>
    FnRef(F&& f) : at(const_cast<void*>(static_cast<const void*>(std::addressof(f)))), run([](void* p, A... a) -> R { return (*static_cast<std::remove_reference_t<F>*>(p))(a...); }) {}
    R operator()(A... a) const { return run(at, a...); }
    void* at;
    R (*run)(void*, A...);
};

// What a register holds: a whole number (or one word of a pair), a float, or nothing that an instruction may read.
enum VKind : uint8_t { VK_NONE = 0, VK_INT, VK_FLT, VK_ODD };

// Calls f(register, kind, home, type) for everything the canonical handler of `in` writes into the register table: home = the frame slot where it
// puts the value (0 = the table itself). Returns false when that cannot be told from the instruction alone.
inline bool thin_defs(const ThinInstr& in, const ThinFunction& thf, bool gc, FnRef<void(VReg, uint8_t, int32_t, const Type*)> f) {
    const VReg d = in.dst;
    const int32_t off = in.meta.frame_off;
    const Type* ty = in.meta.type;
    auto root = [&](int32_t o) { for (int32_t g : thf.frame.gc_ptr_frame_offs) if (g == o) return true; return false; };
    auto value = [&](const Type* t, int32_t home) {
        if (is_pair_bc(t)) { f(d, VK_INT, home, t); f(d + 1, VK_INT, home ? home + 8 : 0, t); }
        else f(d, is_float_bc(t) ? VK_FLT : VK_INT, home, t);
    };
    if (d == 0) return true;
    switch (in.op) {
    case ThinOp::ConstInt: case ThinOp::ConstBool:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::Div: case ThinOp::Mod:
    case ThinOp::And: case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
    case ThinOp::Neg: case ThinOp::BitNot:
        f(d, VK_INT, off, ty);
        return true;
    case ThinOp::Not: case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr:
        f(d, VK_INT, off, ty ? ty : &type_bool());
        return true;
    case ThinOp::ConstFloat:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
        f(d, VK_FLT, off, ty);
        return true;
    case ThinOp::ConstStringRef: case ThinOp::StringDecrypt:
        f(d, VK_INT, off, ty); f(d + 1, VK_INT, off ? off + 8 : 0, ty);
        return true;
    case ThinOp::Move:
        if (!ty) return false;
        value(ty, off);
        return true;
    case ThinOp::LoadFrame:
        if (in.src1 != 0) value(ty, off);
        else if (is_float_bc(ty)) value(ty, 0);
        else if (is_pair_bc(ty)) value(ty, gc && (ty->is_lambda || root(off + 8)) ? off : 0);
        else value(ty, gc && off != 0 && root(off) ? off : 0);
        return true;
    case ThinOp::LoadGlobal:
        value(ty, off);
        return true;
    case ThinOp::Cast:
        if (!ty) return false;
        if (is_pair_bc(ty)) return false;
        f(d, is_float_bc(ty) ? VK_FLT : VK_INT, off, ty);
        return true;
    case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        if (ret_by_ptr_bc(in)) { f(d, VK_ODD, 0, in.ret_type); return true; }
        if (in.ret_type && in.ret_type->is_void()) return true;
        if (in.op == ThinOp::CallNative && is_pair_bc(in.ret_type)) f(d, VK_INT, off, in.ret_type);
        else value(in.ret_type, off);
        return true;
    case ThinOp::FieldAddr:
        f(d, VK_INT, off, ty ? ty : &type_i64());
        return true;
    case ThinOp::IndexAddr:
        f(d, VK_INT, 0, &type_i64());
        return true;
    case ThinOp::MakeSlice:
        f(d, VK_INT, 0, ty); f(d + 1, VK_INT, 0, ty);
        return true;
    case ThinOp::CatchEntry:
        if (off != 0) f(d, VK_INT, off, &type_i64());
        return true;
    case ThinOp::CopyBytes:   // (its dst is an address it reads)
    default:
        return true;
    }
}

// Calls f(register, as_pair, kind it is read as) for every register the canonical handler of `in` may read. `type_of(register)` is the type it has
// there.
inline void thin_uses(const ThinInstr& in, FnRef<const Type*(VReg)> type_of, FnRef<void(VReg, bool, uint8_t)> f) {
    auto one = [&](VReg v, bool pair = false, uint8_t as = VK_INT) { if (v != 0) f(v, pair, as); };
    auto value = [&](VReg v, const Type* t) { one(v, is_pair_bc(t), is_float_bc(t) ? VK_FLT : VK_INT); };
    const Type* ty = in.meta.type;
    switch (in.op) {
    case ThinOp::CopyBytes:   // (src1 is a mark, not a register)
        one(in.dst);
        return;
    case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
        if (in.op == ThinOp::CallIndirect) one(in.src1);
        for (size_t i = 0; i < in.args.size(); ++i) {
            const Type* t = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
            value(in.args[i], t);
            if (in.args[i] != 0 && is_pair_bc(t)) ++i;   // (the length is the next entry)
        }
        return;
    case ThinOp::Move: case ThinOp::StoreFrame: case ThinOp::StoreAddr: case ThinOp::StoreGlobal:
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
        if (in.src1 != 0) value(in.src1, ty ? ty : type_of(in.src1));
        one(in.src2);
        return;
    case ThinOp::IndexAddr:
        if (in.src1 != 0) one(in.src1, is_pair_bc(type_of(in.src1)));
        one(in.src2);
        return;
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
        one(in.src1, false, VK_FLT);
        one(in.src2, false, VK_FLT);
        return;
    case ThinOp::Cmp: {
        const uint8_t as = in.meta.is_f32 != 0 || is_float_bc(ty) ? VK_FLT : VK_INT;
        one(in.src1, false, as);
        one(in.src2, false, as);
        return;
    }
    case ThinOp::Cast: {
        const Type* from = in.src1 != 0 ? type_of(in.src1) : nullptr;
        one(in.src1, false, is_float_bc(from) && ty && !from->same(*ty) ? VK_FLT : VK_INT);
        return;
    }
    default:
        one(in.src1);
        one(in.src2);
        for (VReg a : in.args) one(a);
        return;
    }
}

// ─── the decoder ───

struct Decoder {
    // An instruction while it is worked on. Constants are not numbered yet (loc >= kConst).
    struct MOp {
        uint8_t op = OP_FALLBACK, flags = 0;
        uint16_t aux = 0;
        int32_t a = 0, b = 0, c = 0, x = 0, y = 0;
        BcSrc src;
        uint32_t uses = 0;      // how often its result register is read before it is written again (kMany: also by another block)
    };
    struct MTerm {
        enum K : uint8_t { Jump, Branch, End } k = End;
        MOp op;                 // Branch: B.. with b, c, flags; End: the closing instruction
        uint32_t t = 0, f = 0;  // blocks
    };
    struct MBlock { std::vector<MOp> ops; MTerm term; bool live = false; };

    static constexpr int32_t kConst = int32_t(1) << 30;
    static constexpr uint32_t kMany = 1u << 20;
    static bool is_const(int32_t l) { return l >= kConst; }
    static bool is_reg(int32_t l) { return l > 0 && l < kConst; }
    static uint32_t reg_of(int32_t l) { return uint32_t(l) >> 3; }

    const ThinFunction& thf;
    const uint32_t nv;
    const bool gc;
    BcFunction& bc;
    const int32_t fs;
    bool has_try = false;
    const char* why = "";               // what made run() give up
    bool no(const char* w) { why = w; return false; }

    std::vector<uint8_t> kind, norm, f32;     // per register
    std::vector<const Type*> type;
    std::vector<uint8_t> type_clash;
    std::vector<VReg> read_as_other;          // registers that some operation reads as the other kind: it traps, or reads the bits if they lie in a home
    std::vector<int32_t> loc;
    uint32_t n_regs;                          // with the scratch registers
    std::unordered_map<int64_t, int32_t> const_ix;
    std::vector<MBlock> blk;

    Decoder(const ThinFunction& f, uint32_t n, bool g, BcFunction& out)
        : thf(f), nv(n), gc(g), bc(out), fs(f.frame.frame_size > 0 ? f.frame.frame_size : 0), n_regs(n) {}

    // ── constants, locs ──
    int32_t k(int64_t v) {
        if (v == 0) return 0;
        auto it = const_ix.emplace(v, int32_t(bc.consts.size()));
        if (it.second) bc.consts.push_back(v);
        return kConst + it.first->second * 8;
    }
    int32_t kf(double d) { int64_t v; std::memcpy(&v, &d, 8); return k(v); }
    bool const_val(int32_t l, int64_t* v) const {
        if (l == 0) { *v = 0; return true; }
        if (!is_const(l)) return false;
        *v = bc.consts[size_t(l - kConst) / 8];
        return true;
    }
    int32_t scratch() { return int32_t(8 * n_regs++); }
    bool slot8(int32_t off) const { return off % 8 == 0 && frame_slot_ok(fs, off, 8); }
    bool is_root(int32_t off) const { for (int32_t o : thf.frame.gc_ptr_frame_offs) if (o == off) return true; return false; }

    // ── the frame: which bytes are places ──
    // A PLACE is what some operation loads, stores or addresses in the frame: locals, parameters, aggregates. The HOME of a register (meta.frame_off of
    // the operation that makes its value) is where the machine code keeps it; unless it is also a place, nobody but that register looks there, and the
    // value stays in the register table.
    // (A function can name large pieces of its frame many thousand times; every byte is marked only once.)
    struct Marks {
        std::vector<int32_t> next;   // the next byte at or after this one that is not marked
        void clear(size_t n) { next.resize(n + 2); for (size_t i = 0; i < next.size(); ++i) next[i] = int32_t(i); }
        int32_t find(int32_t i) { while (next[size_t(i)] != i) { next[size_t(i)] = next[size_t(next[size_t(i)])]; i = next[size_t(i)]; } return i; }
        bool has(int32_t i) const { return next[size_t(i)] != i; }
        void add(int32_t lo, int32_t hi) { for (int32_t i = find(lo); i <= hi; i = find(i)) next[size_t(i)] = i + 1; }
    };
    Marks odd;                          // by -offset: bytes that are used in any other way than as one whole word
    Marks open;                         // by -offset: bytes whose address is taken
    std::vector<int32_t> own;           // by -offset: the offset of the whole word that the byte was used as (0 = none)
    std::vector<uint8_t> narrow_as;     // by the slot's -offset: NormKind + 1 of every whole store into it, 255 = several; 0 = none (a cleared slot)
    std::vector<int32_t> ext_of;        // by -offset: the described aggregate (1 + its index) that the byte lies in
    std::unordered_map<int32_t, int32_t> moved;   // a word at an odd offset that only whole loads and stores use lives in a register
    void mark(Marks& m, int64_t off, int64_t len) {
        const int64_t lo = std::max<int64_t>(1, 1 - (off + len)), hi = std::min<int64_t>(fs, -off);
        if (len > 0 && lo <= hi) m.add(int32_t(lo), int32_t(hi));
    }
    void shared(int64_t off, int64_t len) { mark(odd, off, len); }
    void whole(int32_t off) {
        for (int32_t o = off; o < off + 8; ++o) {
            if (o >= 0 || o < -fs) continue;
            int32_t& w = own[size_t(-o)];
            if (w == 0 || w == off) w = off; else odd.add(-o, -o);
        }
    }
    void stored_as(int32_t off, uint8_t what) {
        if (off >= 0 || off < -fs) return;
        uint8_t& w = narrow_as[size_t(-off)];
        w = (w == 0 || w == what) ? what : uint8_t(255);
    }
    // The aggregate at `off`; where none is described, everything from there to the top (addresses only go up).
    ThinFramePlan::Ext aggregate(int32_t off) const {
        if (off < 0 && off >= -fs && ext_of[size_t(-off)] != 0) return thf.frame.agg_exts[size_t(ext_of[size_t(-off)] - 1)];
        return ThinFramePlan::Ext{off, -off};
    }
    void addressed(int32_t off) {
        const ThinFramePlan::Ext x = aggregate(off);
        mark(open, x.off, x.size);
        shared(x.off, x.size);
    }
    bool is_place(int32_t off, int32_t len) const {
        for (int32_t o = off; o < off + len; ++o) if (o >= 0 || o < -fs || own[size_t(-o)] != 0 || odd.has(-o)) return true;
        return false;
    }
    bool is_word(int32_t off) const {   // is [off, off + 8) always used as one word?
        for (int32_t o = off; o < off + 8; ++o) if (o >= 0 || o < -fs || own[size_t(-o)] != off || odd.has(-o)) return false;
        return true;
    }
    bool is_exposed(int32_t off, int32_t len) const {
        for (int32_t o = off; o < off + len; ++o) if (o < 0 && o >= -fs && open.has(-o)) return true;
        return false;
    }
    bool stays_narrow(int32_t slot, uint8_t nk) const {
        if (!is_word(slot) && is_place(slot, 8)) return false;
        const uint8_t w = narrow_as[size_t(-slot)];
        return w == 0 || w == nk + 1;
    }
    void find_places() {
        std::vector<std::pair<int32_t, int32_t>> narrow_loads;
        odd.clear(size_t(fs));
        open.clear(size_t(fs));
        own.assign(size_t(fs) + 1, 0);
        narrow_as.assign(size_t(fs) + 1, 0);
        ext_of.assign(size_t(fs) + 1, 0);
        for (size_t n = 0; n < thf.frame.agg_exts.size(); ++n) {
            const ThinFramePlan::Ext& e = thf.frame.agg_exts[n];
            for (int64_t o = std::max<int64_t>(e.off, -int64_t(fs)); o < int64_t(e.off) + e.size && o < 0; ++o) ext_of[size_t(-o)] = int32_t(n + 1);
        }
        for (const auto& p : thf.frame.params) {
            if (p.ty && p.nwords <= 1 && p.off % 8 == 0 && p.ty->array_len == 0 && !is_f32_bc(p.ty) && p.ty->prim != Prim::Void) whole(p.off);
            else shared(p.off, int64_t(std::max<int32_t>(2, p.nwords)) * 8);
            stored_as(p.off, 255);   // (the caller's word, narrowed when it is read)
        }
        if (thf.frame.struct_ret_ptr_offset != 0) shared(thf.frame.struct_ret_ptr_offset, 8);
        if (gc) for (int32_t o : thf.frame.gc_ptr_frame_offs) shared(o, 8);
        for (const ThinBlock& b : thf.blocks)
            for (const ThinInstr& in : b.instrs) {
                const ThinMeta& m = in.meta;
                const Type* ty = m.type;
                switch (in.op) {
                case ThinOp::LoadFrame:
                    if (in.src1 != 0) break;
                    if (is_f32_bc(ty) && ty->is_float()) shared(m.frame_off, 4);
                    else if (classify_norm(ty) != NORM_NONE) narrow_loads.push_back({m.frame_off, int_bits_bc(ty) / 8});
                    else { whole(m.frame_off); if (is_pair_bc(ty)) whole(m.frame_off + 8); }
                    break;
                case ThinOp::StoreFrame:
                    if (in.src2 != 0) break;
                    if (!ty || (m.field_off != 0 && !is_pair_bc(ty) && !is_float_bc(ty)) || (is_f32_bc(ty) && ty->is_float())) {
                        shared(m.frame_off, !ty ? 16 : is_f32_bc(ty) ? 4 : width_ok(m.width) ? m.width : 16);
                        break;
                    }
                    whole(m.frame_off);
                    stored_as(m.frame_off, is_float_bc(ty) ? uint8_t(NORM_NONE + 1) : uint8_t(classify_norm(ty) + 1));
                    if (is_pair_bc(ty)) { whole(m.frame_off + 8); stored_as(m.frame_off + 8, NORM_NONE + 1); }
                    break;
                case ThinOp::StructLitInit: case ThinOp::ArrayLitInit:
                    shared(int64_t(m.frame_off) + m.field_off, !ty || is_pair_bc(ty) ? 16 : ty->array_len == 0 && ty->struct_name.empty() ? int_bits_bc(ty) / 8 : 8);
                    break;
                case ThinOp::CopyBytes: shared(m.frame_off, m.len); shared(m.field_off, m.len); break;
                case ThinOp::MakeSlice:
                    if (m.base_kind != AbsFixup::GlobalsBase) addressed(m.frame_off);
                    break;
                case ThinOp::FieldAddr:
                    addressed(m.frame_off + m.field_off);
                    if (m.frame_off != 0 && m.field_off != 0) addressed(m.frame_off);
                    break;
                case ThinOp::IndexAddr:
                    if (in.src1 == 0 && m.base_kind != AbsFixup::GlobalsBase) addressed(m.frame_off);
                    break;
                case ThinOp::CatchEntry:
                    for (int32_t o : {m.frame_off, m.field_off}) if (o != 0) { shared(o, 8); stored_as(o, 255); }
                    if (m.data_temp_off != 0) shared(m.data_temp_off, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES);
                    break;
                case ThinOp::Throw:
                    if (m.frame_off != 0) shared(m.frame_off, std::max<int64_t>(m.len, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES));
                    break;
                default: break;
                }
                for (int32_t ao : in.arg_frame_offs) {
                    if (ao == -1) continue;
                    const ThinFramePlan::Ext e = aggregate(ao);
                    shared(e.off, e.size);
                }
            }
        // A narrow load takes eight bytes and keeps the low ones. Of a slot that is stored whole that is the whole word; of a field of a struct it
        // is the field, and the bytes behind it may be anybody's.
        for (const auto& l : narrow_loads) {
            if (l.first < 0 && l.first >= -fs && (own[size_t(-l.first)] == l.first || bc_fault() == BF_WideLoad)) whole(l.first); else shared(l.first, l.second);
        }
    }
    // Where the word at `off` is: the slot itself, or the register it was moved to; 0 = it has to be read and written by its bytes.
    int32_t slot_loc(int32_t off) {
        if (off % 8 == 0) return off;
        if (!is_word(off)) return 0;
        auto it = moved.emplace(off, 0);
        if (it.second) it.first->second = scratch();
        return it.first->second;
    }

    bool needs_no_home(int32_t off) const { return off == 0 || !is_place(off, 8); }

    // ── step 1: facts ──
    bool facts() {
        kind.assign(nv, VK_NONE); norm.assign(nv, 0); f32.assign(nv, 0); type.assign(nv, nullptr); type_clash.assign(nv, 0); loc.assign(nv, 0);
        bool ok = true;
        for (const ThinBlock& b : thf.blocks)
            for (const ThinInstr& in : b.instrs) {
                if (in.op == ThinOp::TryCatch) has_try = true;
                if (!thin_defs(in, thf, gc, [&](VReg v, uint8_t kd, int32_t, const Type* t) {
                    if (v >= nv) { ok = no("a register beyond the table"); return; }
                    const uint8_t nk = kd == VK_INT ? uint8_t(classify_norm(t)) : uint8_t(NORM_NONE), sf = kd == VK_FLT && is_f32_bc(t);
                    if (kind[v] == VK_NONE) { kind[v] = kd; norm[v] = nk; f32[v] = sf; type[v] = t; return; }
                    if (kind[v] != kd) kind[v] = VK_ODD;
                    if (norm[v] != nk || f32[v] != sf) type_clash[v] |= 2;
                    else if (type[v] != t && !(type[v] && t && type[v]->same(*t))) type_clash[v] |= 1;
                })) ok = no("an operation without its type");
            }
        return ok && reads_ok();
    }
    // Calls f(block) for every block control can go to from block b (an exception goes from a TryCatch to its catch block).
    template <class F> void successors(size_t b, F&& f) const {
        const ThinTerm& t = thf.blocks[b].term;
        if (t.kind == TermKind::Jmp) f(t.target);
        else if (t.kind == TermKind::Branch) { f(t.target); f(t.false_target); }
        else if (t.kind == TermKind::None) f(uint32_t(b + 1));
    }
    template <class F> void catch_blocks(size_t b, F&& f) const {
        if (!has_try) return;
        for (const ThinInstr& in : thf.blocks[b].instrs) if (in.op == ThinOp::TryCatch) f(uint32_t(in.meta.slot));
    }
    template <class F> void term_uses(const ThinBlock& b, F&& f) const {
        if (b.term.kind == TermKind::Branch && b.term.cond != 0) f(b.term.cond, false, VK_INT);
        if (b.term.kind == TermKind::Return && !thf.frame.returns_struct_by_ptr && b.term.ret != 0 && thf.ret_type && !thf.ret_type->is_void())
            f(b.term.ret, is_pair_bc(thf.ret_type), is_float_bc(thf.ret_type) ? VK_FLT : VK_INT);
    }

    // Is every read of a register after a write of it, on every path, and does every register hold one kind of value?
    bool reads_ok() {
        const size_t nb = thf.blocks.size();
        auto type_of = [&](VReg v) { return v < nv ? type[v] : nullptr; };
        std::vector<uint32_t> seen(nv, 0), cross_ix(nv, 0);
        std::vector<VReg> cross;
        bool ok = true;
        auto use = [&](VReg v, uint32_t stamp) {
            if (v >= nv || (kind[v] != VK_INT && kind[v] != VK_FLT)) { ok = no("a read of a register that holds nothing readable"); return; }
            if (seen[v] != stamp && cross_ix[v] == 0) { cross.push_back(v); cross_ix[v] = uint32_t(cross.size()); }
        };
        auto use_pair = [&](VReg v, bool pair, uint8_t as, uint32_t stamp) {
            use(v, stamp);
            if (ok && kind[v] != as) read_as_other.push_back(v);
            if (pair) { if (ok) use(v + 1, stamp); if (ok && (kind[v] != VK_INT || kind[v + 1] != VK_INT)) ok = no("a pair that is not two words"); }
        };
        for (size_t b = 0; b < nb && ok; ++b) {
            const uint32_t stamp = uint32_t(b + 1);
            for (const ThinInstr& in : thf.blocks[b].instrs) {
                // an operation that finds out what it does from the type of its operand: that type must be the same at every write
                const bool asks = in.op == ThinOp::Cast || in.op == ThinOp::CallIndirect || in.op == ThinOp::IndexAddr ||
                                  (!in.meta.type && (in.op == ThinOp::StoreFrame || in.op == ThinOp::StoreAddr || in.op == ThinOp::StoreGlobal));
                if (asks && in.src1 != 0 && in.src1 < nv && type_clash[in.src1]) ok = no("a type that depends on the path");
                thin_uses(in, type_of, [&](VReg v, bool pair, uint8_t as) { use_pair(v, pair, as, stamp); });
                if (!ok) return false;
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t, const Type*) { seen[v] = stamp; });
            }
            term_uses(thf.blocks[b], [&](VReg v, bool pair, uint8_t as) { use_pair(v, pair, as, stamp); });
            const ThinTerm& t = thf.blocks[b].term;
            if (ok && t.kind == TermKind::Branch && t.cond != 0 && kind[t.cond] != VK_INT) return no("a branch on a float");
            bool in_range = true;
            successors(b, [&](uint32_t s) { in_range &= s < nb || (thf.blocks[b].term.kind == TermKind::None && s == nb); });
            catch_blocks(b, [&](uint32_t s) { in_range &= s < nb; });
            if (!in_range) return no("a jump out of the function");
        }
        if (!ok) return false;
        if (cross.empty()) return true;
        // registers that are read in another block than they were written in: written on every path that leads there?
        const size_t words = (cross.size() + 63) / 64;
        if (words * nb > (size_t(1) << 20)) return no("too many registers read across blocks");
        std::vector<uint64_t> in_set(words * nb, ~uint64_t(0)), gen(words * nb, 0);
        for (size_t w = 0; w < words; ++w) in_set[w] = 0;
        for (size_t b = 0; b < nb; ++b)
            for (const ThinInstr& in : thf.blocks[b].instrs)
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t, const Type*) {
                    if (cross_ix[v]) gen[b * words + (cross_ix[v] - 1) / 64] |= uint64_t(1) << ((cross_ix[v] - 1) % 64);
                });
        bool changed = true;
        for (int round = 0; changed; ++round) {
            if (round > 60) return no("the flow of registers does not settle");
            changed = false;
            for (size_t b = 0; b < nb; ++b) {
                auto flow = [&](uint32_t s, bool with_gen) {
                    if (s >= nb) return;
                    for (size_t w = 0; w < words; ++w) {
                        const uint64_t v = in_set[b * words + w] | (with_gen ? gen[b * words + w] : 0), o = in_set[s * words + w];
                        if ((o & v) != o) { in_set[s * words + w] = o & v; changed = true; }
                    }
                };
                successors(b, [&](uint32_t s) { flow(s, true); });
                catch_blocks(b, [&](uint32_t s) { flow(s, false); });
            }
        }
        for (size_t b = 0; b < nb && ok; ++b) {
            const uint32_t stamp = uint32_t(nb + b + 1);
            auto check = [&](VReg v, bool pair, uint8_t) {
                for (VReg r = v; r <= v + (pair ? 1 : 0); ++r)
                    if (seen[r] != stamp && !((in_set[b * words + (cross_ix[r] - 1) / 64] >> ((cross_ix[r] - 1) % 64)) & 1)) ok = no("a read that a path reaches before any write");
            };
            for (const ThinInstr& in : thf.blocks[b].instrs) {
                thin_uses(in, type_of, check);
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t, const Type*) { seen[v] = stamp; });
            }
            term_uses(thf.blocks[b], check);
        }
        return ok;
    }

    // Several registers may have the same home (the lowering gives those of two statements one place). That is no matter as long as each is read
    // only while it was the last one to be written there, on every path; if not, the home is a place.
    void shared_homes() {
        constexpr uint32_t kOpen = 0xFFFFFFFFu, kMixed = 0xFFFFFFFEu;   // as the owner of a home: no path known yet; more than one
        const size_t nb = thf.blocks.size();
        std::vector<VReg> of(size_t(fs) + 1, 0);       // by -offset: the first register whose home this byte is
        std::vector<int32_t> home(nv, 0), several;     // homes of more than one register
        std::sort(read_as_other.begin(), read_as_other.end());
        read_as_other.erase(std::unique(read_as_other.begin(), read_as_other.end()), read_as_other.end());
        for (const ThinBlock& b : thf.blocks)
            for (const ThinInstr& in : b.instrs)
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t h, const Type*) {
                    if (h == 0 || v >= nv || is_place(h, 8)) return;
                    if (std::binary_search(read_as_other.begin(), read_as_other.end(), v)) { whole(h); return; }
                    home[v] = h;
                    for (int32_t o = h; o < h + 8; ++o) {
                        VReg& w = of[size_t(-o)];
                        if (w == 0) w = v;
                        else if (w != v) { if (home[w] != h) { whole(h); whole(home[w]); return; } several.push_back(h); }   // (homes that overlap without being the same)
                    }
                });
        std::sort(several.begin(), several.end());
        several.erase(std::unique(several.begin(), several.end()), several.end());
        if (several.empty()) return;
        const size_t ns = several.size();
        if (ns * nb > (size_t(1) << 20)) { for (int32_t h : several) whole(h); return; }
        auto index = [&](int32_t h) { auto it = std::lower_bound(several.begin(), several.end(), h); return it != several.end() && *it == h ? size_t(it - several.begin()) : ns; };
        std::vector<uint32_t> at_start(ns * nb, kOpen), last(ns * nb, 0);   // the owner when a block starts; the last one written in it (0 = none)
        auto meet = [&](size_t b, size_t n, uint32_t v) { uint32_t& w = at_start[b * ns + n]; const uint32_t was = w; w = w == kOpen || w == v ? v : kMixed; return w != was; };
        for (size_t n = 0; n < ns; ++n) meet(0, n, 0);
        for (size_t b = 0; b < nb; ++b) {
            for (const ThinInstr& in : thf.blocks[b].instrs)
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t h, const Type*) { if (h != 0) { const size_t n = index(h); if (n < ns) last[b * ns + n] = v; } });
            catch_blocks(b, [&](uint32_t c) { for (size_t n = 0; n < ns; ++n) at_start[c * ns + n] = kMixed; });
        }
        bool changed = true;
        for (int round = 0; changed; ++round) {
            if (round > 60) { for (int32_t h : several) whole(h); return; }
            changed = false;
            for (size_t b = 0; b < nb; ++b)
                successors(b, [&](uint32_t t) {
                    if (t >= nb) return;
                    for (size_t n = 0; n < ns; ++n) {
                        const uint32_t v = last[b * ns + n] != 0 ? last[b * ns + n] : at_start[b * ns + n];
                        if (v != kOpen && meet(t, n, v)) changed = true;
                    }
                });
        }
        auto type_of = [&](VReg v) { return v < nv ? type[v] : nullptr; };
        for (size_t b = 0; b < nb; ++b) {
            uint32_t* const now = &at_start[b * ns];   // (from here on: the owner at this point of the block)
            auto read = [&](VReg v, bool pair, uint8_t) {
                for (VReg r = v; r <= v + (pair ? 1 : 0); ++r) {
                    const size_t n = home[r] != 0 ? index(home[r]) : ns;
                    if (n < ns && now[n] != r && now[n] != kOpen) whole(home[r]);
                }
            };
            for (const ThinInstr& in : thf.blocks[b].instrs) {
                thin_uses(in, type_of, read);
                thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t h, const Type*) { if (h != 0) { const size_t n = index(h); if (n < ns) now[n] = v; } });
            }
            term_uses(thf.blocks[b], read);
        }
    }
    // Where every register lives. An operation that stays with its canonical handler writes its result where that handler does. When that is no
    // whole slot (behind a struct whose size is no multiple of eight every home lies at an odd offset), the register stays in the table and is
    // fetched from there after each such operation (`fetched`, take_results). Two things must hold for that: nothing else uses the home, and no
    // canonical handler reads the register after a decoded instruction wrote it (it would look in the home, where its last write was).
    std::vector<uint8_t> fetched;        // per register
    bool can_fetch(int32_t home, uint8_t state) const {
        return !is_place(home, 8) && frame_slot_ok(fs, home, 8) && ((state & 12) != 12 || bc_fault() == BF_StaleHome) && bc_fault() != BF_NoFetch;
    }
    bool place(const std::vector<uint8_t>& fast) {
        std::vector<uint8_t> state(nv, 0);   // 1: some write leaves it in the table, 2: some write needs the home, 4: a decoded one writes it, 8: a canonical one reads it
        std::vector<int32_t> home(nv, 0);
        bool ok = true;
        size_t n = 0;
        for (const ThinBlock& b : thf.blocks)
            for (const ThinInstr& in : b.instrs) {
                const bool is_fast = fast[n++] != 0;
                thin_defs(in, thf, gc, [&](VReg v, uint8_t kd, int32_t h, const Type*) {
                    if (kd == VK_ODD) return;
                    if (h == 0) { state[v] |= 1; return; }
                    if (home[v] != 0 && home[v] != h) ok = no("two homes for one register");
                    home[v] = h;
                    if (!is_fast || !needs_no_home(h)) state[v] |= 2;
                });
            }
        fetched.assign(nv, 0);
        auto type_of = [&](VReg v) { return v < nv ? type[v] : nullptr; };
        {
            auto read = [&](VReg v, bool pair, uint8_t) { state[v] |= 8; if (pair) state[v + 1] |= 8; };
            n = 0;
            for (const ThinBlock& b : thf.blocks) {
                for (const ThinInstr& in : b.instrs) {
                    if (fast[n++]) thin_defs(in, thf, gc, [&](VReg v, uint8_t, int32_t, const Type*) { state[v] |= 4; });
                    else thin_uses(in, type_of, read);
                }
                if (b.term.kind == TermKind::Return) term_uses(b, read);
            }
            for (VReg v = 1; v < nv && ok; ++v) fetched[v] = (state[v] & 2) && ((state[v] & 1) || !slot8(home[v])) && can_fetch(home[v], state[v]);
        }
        for (VReg v = 1; v < nv && ok; ++v)
            if ((state[v] & 2) && !fetched[v]) { whole(home[v]); stored_as(home[v], uint8_t(norm[v] + 1)); }
        for (VReg v = 1; v < nv && ok; ++v) {
            loc[v] = int32_t(8 * v);
            if (!(state[v] & 2) || fetched[v]) continue;
            if ((state[v] & 1) || !slot8(home[v])) return no("a register with and without a home");   // (two places for one register, or none)
            loc[v] = home[v];
            if (type_clash[v] & 2) return no("a home for two widths");
            if (norm[v] != NORM_NONE && !stays_narrow(home[v], norm[v])) return no("a narrow home that others write");   // (the handlers narrow it at every read)
        }
        if (!ok) return false;
        // a pair is read as two neighbours, in the table or in the frame
        auto check = [&](VReg v, bool pair, uint8_t) { if (pair && loc[v + 1] != loc[v] + 8) ok = no("a pair in two places"); };
        for (const ThinBlock& b : thf.blocks) {
            for (const ThinInstr& in : b.instrs) thin_uses(in, type_of, check);
            term_uses(b, check);
        }
        return ok;
    }
    // After an operation with its canonical handler: its results into the table, for the registers that live there and that it wrote into their homes.
    void take_results(const ThinInstr& in) {
        thin_defs(in, thf, gc, [&](VReg v, uint8_t kd, int32_t h, const Type* t) {
            if (kd == VK_ODD || h == 0 || !fetched[v] || bc_fault() == BF_NotFetched) return;
            if (kd == VK_FLT && is_f32_bc(t)) put(OP_LDF32, loc[v], h);
            else put(OP_LDFW, loc[v], h, 0, kd == VK_FLT ? uint8_t(NORM_NONE) : uint8_t(classify_norm(t)));
        });
    }
    // ── step 2: one operation at a time ──
    // `out` is null in the first round, which only finds out what is possible: the answer may not depend on where a register lives.
    std::vector<MOp>* out = nullptr;
    BcSrc src;
    bool dry() const { return out == nullptr; }
    void put(uint8_t op, int32_t a, int32_t b = 0, int32_t c = 0, uint8_t flags = 0, uint16_t aux = 0) {
        if (dry()) return;
        MOp m; m.op = op; m.flags = flags; m.aux = aux; m.a = a; m.b = b; m.c = c; m.src = src;
        out->push_back(m);
    }
    bool is_int(VReg v) const { return v == 0 || (v < nv && kind[v] == VK_INT); }
    bool is_flt(VReg v) const { return v == 0 || (v < nv && kind[v] == VK_FLT); }
    bool is_two(VReg v) const { return v != 0 && is_int(v) && is_int(v + 1); }
    int32_t at(VReg v) const { return v == 0 ? 0 : loc[v]; }
    int32_t at2(VReg v) const { return loc[v] + 8; }   // the second word of a pair (registers are neighbours in the table, slots in the frame)
    int32_t to(VReg v) { return v == 0 ? (dry() ? 8 : scratch()) : loc[v]; }
    // Two words move as one: both are read before either is written. They move one after the other, so where the first write meets what is still
    // to be read (places of loaded code may overlap; the lowering never makes them so), that is taken into a scratch register before.
    int32_t ahead_of(int32_t written, int32_t l) {
        if (is_const(l) || l == 0 || written >= l + 8 || l >= written + 8) return l;
        const int32_t t = scratch();
        put(l % 8 == 0 ? OP_MOV : OP_LDFW, t, l);
        return t;
    }
    int32_t out_of_frame(int32_t l) {   // ... and the first write may go anywhere in the frame
        if (l >= 0) return l;
        const int32_t t = scratch();
        put(OP_MOV, t, l);
        return t;
    }
    // A float register in the frame holds an f32 there as four bytes: it is read into and written from a scratch register.
    int32_t at_flt(VReg v) {
        if (dry() || v == 0 || loc[v] >= 0 || !f32[v]) return at(v);
        const int32_t t = scratch();
        put(OP_LDF32, t, loc[v]);
        return t;
    }
    // Writes of a float result: make(loc) puts the instruction.
    template <class F> void flt_result(VReg v, F&& make) {
        if (dry()) return;
        if (v != 0 && loc[v] < 0 && f32[v]) { const int32_t t = scratch(); make(t); put(OP_STF32, loc[v], t); }
        else make(to(v));
    }
    // [a] narrowed to nk, unless it is known to be (from: what the value is already narrow to; 255 = unknown)
    static bool fits_in(uint8_t from, uint8_t nk) {
        if (nk == NORM_NONE || from == nk) return true;
        if (from == NORM_BOOL || from == NORM_U8) return nk != NORM_I8;
        if (from == NORM_I8) return nk == NORM_I16 || nk == NORM_I32;
        if (from == NORM_U16) return nk == NORM_I32 || nk == NORM_U32;
        if (from == NORM_I16) return nk == NORM_I32;
        return false;
    }
    uint8_t norm_of(VReg v) const { return v == 0 ? uint8_t(NORM_BOOL) : (type_clash[v] & 2) || norm[v] == NORM_NONE ? uint8_t(255) : norm[v]; }
    void narrow(int32_t a, int32_t b, uint8_t from, uint8_t nk) {
        if (fits_in(from, nk) || bc_fault() == BF_SkipNorm) put(OP_MOV, a, b);
        else put(OP_NORM, a, b, 0, nk);
    }
    // the value of an integer store: register v narrowed to nk
    int32_t stored(VReg v, uint8_t nk) {
        if (fits_in(norm_of(v), nk)) return at(v);
        const int32_t t = dry() ? 8 : scratch();
        narrow(t, at(v), norm_of(v), nk);
        return t;
    }
    static bool width_ok(int32_t w) { return w == 1 || w == 2 || w == 4 || w == 8; }

    // the result of an integer operation that may leave the type's width
    void int_result(VReg d, uint8_t op, int32_t b, int32_t c, uint8_t nk, bool stays) {
        const int32_t a = to(d);
        put(op, a, b, c);
        if (nk != NORM_NONE && !stays && bc_fault() != BF_SkipNorm) put(OP_NORM, a, a, 0, nk);
    }

    bool step(const ThinInstr& in) {
        const ThinMeta& m = in.meta;
        const Type* ty = m.type;
        const VReg d = in.dst;
        const uint8_t nk = classify_norm(ty);
        switch (in.op) {
        case ThinOp::ConstInt: put(OP_MOV, to(d), dry() ? 0 : k(apply_norm(in.imm.i, nk))); return true;
        case ThinOp::ConstBool: put(OP_MOV, to(d), dry() ? 0 : k(in.imm.i ? 1 : 0)); return true;
        case ThinOp::ConstFloat: {
            const double v = (m.is_f32 || is_f32_bc(ty)) ? double(float(in.imm.f)) : in.imm.f;
            if (!dry()) flt_result(d, [&](int32_t a) { put(OP_MOV, a, kf(v)); });
            return true;
        }
        case ThinOp::Move:
            if (is_pair_bc(ty)) {
                if (!is_two(in.src1) || d == 0 || d == in.src1 + 1) return false;
                if (!dry()) { const int32_t second = ahead_of(at(d), at2(in.src1)); put(OP_MOV, at(d), at(in.src1)); put(OP_MOV, at2(d), second); }
            } else if (is_float_bc(ty)) {
                if (!is_flt(in.src1)) return false;
                if (!dry()) {
                    const int32_t b = at_flt(in.src1);
                    const bool same = !is_f32_bc(ty) || in.src1 == 0 || (f32[in.src1] && !(type_clash[in.src1] & 2));
                    flt_result(d, [&](int32_t a) { put(same ? OP_MOV : OP_F2F32, a, b); });
                }
            } else {
                if (!is_int(in.src1)) return false;
                narrow(to(d), dry() ? 0 : at(in.src1), dry() ? 0 : norm_of(in.src1), nk);
            }
            return true;
        case ThinOp::LoadFrame: return in.src1 != 0 ? load_behind(in) : load_slot(in);
        case ThinOp::StoreFrame:
            if (!ty) return false;
            return in.src2 != 0 ? store_behind(in) : store_slot(in, m.frame_off, m.field_off != 0 ? m.width : 0);
        case ThinOp::StoreAddr: return ty && in.src2 != 0 && store_behind(in);
        case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: {
            if (!ty || ty->array_len > 0 || (ty->prim == Prim::Void && !is_pair_bc(ty))) return false;
            const int64_t o = int64_t(m.frame_off) + m.field_off;
            if (o < INT32_MIN || o > 0) return false;
            return store_slot(in, int32_t(o), int_bits_bc(ty) / 8);
        }
        case ThinOp::LoadGlobal: {
            if (m.addend > uint32_t(INT32_MAX - 8)) return false;
            const int32_t g = int32_t(m.addend);
            if (is_pair_bc(ty)) {
                if (d == 0) return true;
                if (!dry()) { put(ty->is_slice ? OP_LDGP : OP_LDG, at(d), 0, g); put(OP_LDG, at2(d), 0, g + 8); }
            } else if (is_float_bc(ty)) {
                if (!dry()) flt_result(d, [&](int32_t a) { put(is_f32_bc(ty) ? OP_LDGF32 : OP_LDG, a, 0, g); });
            } else {
                const int32_t w = m.width > 0 && m.width < 8 ? m.width : 8;
                if (!width_ok(w)) return false;
                if (w == 8 && nk == NORM_NONE) put(OP_LDG, to(d), 0, g);
                else put(OP_LDGW, to(d), 0, g, nk, uint16_t(w));
            }
            return true;
        }
        case ThinOp::StoreGlobal: {
            if (!ty || m.addend > uint32_t(INT32_MAX - 8)) return false;
            const int32_t g = int32_t(m.addend);
            if (is_pair_bc(ty)) {
                if (!is_two(in.src1)) return false;
                if (!dry()) { put(ty->is_slice ? OP_STGP : OP_STG, 0, at(in.src1), g); put(OP_STG, 0, at2(in.src1), g + 8); }
            } else if (is_float_bc(ty)) {
                if (!is_flt(in.src1)) return false;
                if (!dry()) { const int32_t b = at_flt(in.src1); put(is_f32_bc(ty) ? OP_STGF32 : OP_STG, 0, b, g); }
            } else {
                const int32_t w = m.width > 0 && m.width < 8 ? m.width : 8;
                if (!is_int(in.src1) || !width_ok(w)) return false;
                if (!dry()) {
                    const int32_t b = needs_norm_before(nk, w) ? stored(in.src1, nk) : at(in.src1);
                    if (w == 8) put(OP_STG, 0, b, g); else put(OP_STGW, 0, b, g, 0, uint16_t(w));
                }
            }
            return true;
        }
        case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
        case ThinOp::Shl: case ThinOp::Shr: {
            if (!is_int(in.src1) || !is_int(in.src2)) return false;
            if (dry()) return true;
            uint8_t op = OP_ADD;
            switch (in.op) {
            case ThinOp::Add: op = OP_ADD; break;
            case ThinOp::Sub: op = OP_SUB; break;
            case ThinOp::Mul: op = OP_MUL; break;
            case ThinOp::And: op = OP_AND; break;
            case ThinOp::Or:  op = OP_OR;  break;
            case ThinOp::Xor: op = OP_XOR; break;
            case ThinOp::Shl: op = OP_SHL; break;
            default:          op = m.is_unsigned ? OP_SHR : OP_SAR; break;
            }
            const bool same = norm_of(in.src1) == nk && in.src2 != 0 && norm_of(in.src2) == nk;
            const bool stays = (op == OP_AND || op == OP_OR || op == OP_XOR) && same;
            int_result(d, op, at(in.src1), in.src2 != 0 ? at(in.src2) : k(in.imm.i), nk, stays);
            return true;
        }
        case ThinOp::Div: case ThinOp::Mod: {
            if (!is_int(in.src1) || !is_int(in.src2)) return false;
            const int bits = (ty && ty->is_int()) ? int_bits_bc(ty) : 64;
            if (!dry()) put(in.op == ThinOp::Div ? OP_DIV : OP_MOD, to(d), at(in.src1), in.src2 != 0 ? at(in.src2) : k(in.imm.i),
                            uint8_t(nk | (m.is_unsigned ? 0x80 : 0)), uint16_t(bits));
            return true;
        }
        case ThinOp::Neg: case ThinOp::BitNot:
            if (!is_int(in.src1)) return false;
            if (!dry()) int_result(d, in.op == ThinOp::Neg ? OP_NEG : OP_BITNOT, at(in.src1), 0, nk, false);
            return true;
        case ThinOp::Not:
            if (!is_int(in.src1)) return false;
            put(OP_NOT, to(d), dry() ? 0 : at(in.src1));
            return true;
        case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod: {
            if (!is_flt(in.src1) || !is_flt(in.src2) || (m.is_f32 != 0) != is_f32_bc(ty)) return false;
            if (dry()) return true;
            const uint8_t op = in.op == ThinOp::FAdd ? OP_FADD : in.op == ThinOp::FSub ? OP_FSUB : in.op == ThinOp::FMul ? OP_FMUL
                             : in.op == ThinOp::FDiv ? OP_FDIV : OP_FMOD;
            const int32_t b = at_flt(in.src1), c = in.src2 != 0 ? at_flt(in.src2) : kf(in.imm.f);
            flt_result(d, [&](int32_t a) { put(op, a, b, c, m.is_f32 ? 1 : 0); });
            return true;
        }
        case ThinOp::Cmp: {
            if (m.cmp > 5) return false;
            if (m.is_f32 != 0 || is_float_bc(ty)) {
                if (!is_flt(in.src1) || !is_flt(in.src2)) return false;
                if (dry()) return true;
                const int32_t b = at_flt(in.src1), c = in.src2 != 0 ? at_flt(in.src2) : kf(in.imm.f);
                put(OP_FCMP, to(d), b, c, m.cmp);
                return true;
            }
            if (!is_int(in.src1) || !is_int(in.src2)) return false;
            if (dry()) return true;
            const int32_t b = at(in.src1), c = in.src2 != 0 ? at(in.src2) : k(in.imm.i), a = to(d);
            const uint8_t lt = m.is_unsigned ? OP_LTU : OP_LT, le = m.is_unsigned ? OP_LEU : OP_LE;
            switch (m.cmp) {
            case 0: put(OP_EQ, a, b, c); break;
            case 1: put(OP_NE, a, b, c); break;
            case 2: put(lt, a, b, c); break;
            case 3: put(le, a, b, c); break;
            case 4: put(lt, a, c, b); break;
            default: put(le, a, c, b); break;
            }
            return true;
        }
        case ThinOp::LAnd: case ThinOp::LOr:
            if (!is_int(in.src1) || !is_int(in.src2)) return false;
            if (!dry()) put(in.op == ThinOp::LAnd ? OP_LAND : OP_LOR, to(d), at(in.src1), at(in.src2));
            return true;
        case ThinOp::Cast: return cast(in);
        case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule: return call(in);
        case ThinOp::IndexAddr: {
            if (!is_int(in.src1) || !is_int(in.src2) || m.width < 0 || m.width > 65535) return false;
            const uint16_t w = uint16_t(m.width);
            if (in.src1 == 0 && m.base_kind == AbsFixup::GlobalsBase && m.addend > uint32_t(INT32_MAX)) return false;
            if (dry()) return true;
            const int32_t ix = in.src2 != 0 ? at(in.src2) : k(in.imm.i);
            if (in.src1 != 0) put(OP_IDXR, to(d), at(in.src1), ix, 0, w);
            else if (m.base_kind == AbsFixup::GlobalsBase) put(OP_IDXG, to(d), ix, int32_t(m.addend), 0, w);
            else put(OP_IDXF, to(d), ix, m.frame_off, 0, w);
            return true;
        }
        case ThinOp::ConstStringRef: case ThinOp::StringDecrypt:
            if (d == 0) return false;
            if (!dry()) put(OP_LIT, at(d), int32_t(src.block), int32_t(src.instr));
            return true;
        case ThinOp::MakeSlice:
            if (m.base_kind == AbsFixup::GlobalsBase && m.addend > uint32_t(INT32_MAX)) return false;
            if (d == 0 || dry()) return true;
            if (m.base_kind == AbsFixup::GlobalsBase) put(OP_ADDRG, at(d), 0, int32_t(m.addend));
            else put(OP_ADDRF, at(d), 0, m.frame_off);
            put(OP_MOV, at2(d), k(m.len));
            return true;
        case ThinOp::BoundsCheck:
            if (in.args.size() == 3 || !is_int(in.src1) || !is_int(in.src2)) return false;
            if (!dry()) put(OP_BCK, 0, at(in.src1), in.src2 != 0 ? at(in.src2) : k(in.imm.i), m.range_check ? 1 : 0);
            return true;
        case ThinOp::DivOverflowCheck: return true;   // Div and Mod check for themselves
        case ThinOp::DepthCheck: put(OP_DEPTH, 0); return true;
        case ThinOp::BudgetCheck:
            if (in.imm.i > INT32_MAX) return false;
            if (in.imm.i > 0) put(OP_BUDGET, 0, int32_t(in.imm.i));
            return true;
        default: return false;
        }
    }
    // Do the low w bytes of a value depend on its narrowing to nk? (only if nk is narrower than they are)
    static bool needs_norm_before(uint8_t nk, int32_t w) {
        switch (nk) {
        case NORM_NONE: return false;
        case NORM_I8: case NORM_U8: case NORM_BOOL: return w > 1;
        case NORM_I16: case NORM_U16: return w > 2;
        default: return w > 4;
        }
    }

    bool load_slot(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        const VReg d = in.dst;
        const int32_t o = in.meta.frame_off;
        if (d == 0) return false;
        if (is_float_bc(ty)) {
            if (!frame_slot_ok(fs, o, is_f32_bc(ty) ? 4 : 8)) return false;
            if (dry()) return true;
            flt_result(d, [&](int32_t a) {
                if (is_f32_bc(ty)) put(OP_LDF32, a, o);
                else if (const int32_t l = slot_loc(o)) put(OP_MOV, a, l);
                else put(OP_LDFW, a, o);
            });
            return true;
        }
        if (is_pair_bc(ty)) {
            if (gc && (ty->is_lambda || is_root(o + 8))) return false;
            if (!frame_slot_ok(fs, o, 16)) return false;
            if (dry()) return true;
            const int32_t l0 = slot_loc(o), l1 = slot_loc(o + 8), second = ahead_of(at(d), l1 ? l1 : o + 8);
            if (l0) put(OP_MOV, at(d), l0); else put(OP_LDFW, at(d), o);
            if (second % 8 == 0) put(OP_MOV, at2(d), second); else put(OP_LDFW, at2(d), second);
            return true;
        }
        if ((gc && o != 0 && is_root(o)) || !frame_slot_ok(fs, o, 8)) return false;
        if (dry()) return true;
        const uint8_t nk = classify_norm(ty);
        if (const int32_t l = slot_loc(o)) narrow(at(d), l, stays_narrow(o, nk) ? nk : 255, nk);
        else put(OP_LDFW, at(d), o, 0, nk);
        return true;
    }
    // w = 0: the whole slot, else exactly so many bytes
    bool store_slot(const ThinInstr& in, int32_t o, int32_t w) {
        const Type* ty = in.meta.type;
        if (is_float_bc(ty)) {
            const bool sf = is_f32_bc(ty);
            if (!is_flt(in.src1) || !frame_slot_ok(fs, o, sf ? 4 : 8)) return false;
            if (dry()) return true;
            const int32_t b = at_flt(in.src1);
            if (sf) put(OP_STF32, o, b);
            else if (const int32_t l = slot_loc(o)) put(OP_MOV, l, b);
            else put(OP_STFW, o, b, 0, 0, 8);
            return true;
        }
        if (is_pair_bc(ty)) {
            if (!is_two(in.src1) || !frame_slot_ok(fs, o, 16)) return false;
            if (dry()) return true;
            const int32_t l0 = slot_loc(o), l1 = slot_loc(o + 8), second = ahead_of(l0 ? l0 : o, at2(in.src1));
            if (l0) put(OP_MOV, l0, at(in.src1)); else put(OP_STFW, o, at(in.src1), 0, 0, 8);
            if (l1) put(OP_MOV, l1, second); else put(OP_STFW, o + 8, second, 0, 0, 8);
            return true;
        }
        if (!is_int(in.src1)) return false;
        const uint8_t nk = classify_norm(ty);
        if (w == 0) {
            if (!frame_slot_ok(fs, o, 8)) return false;
            if (dry()) return true;
            if (const int32_t l = slot_loc(o)) narrow(l, at(in.src1), norm_of(in.src1), nk);
            else put(OP_STFW, o, stored(in.src1, nk), 0, 0, 8);
            return true;
        }
        if (!width_ok(w) || !frame_slot_ok(fs, o, w)) return false;
        if (dry()) return true;
        const int32_t b = needs_norm_before(nk, w) ? stored(in.src1, nk) : at(in.src1);
        if (w == 8 && o % 8 == 0) put(OP_MOV, o, b); else put(OP_STFW, o, b, 0, 0, uint16_t(w));
        return true;
    }
    bool load_behind(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        const VReg d = in.dst;
        const int32_t o = in.meta.field_off;
        if (!is_int(in.src1)) return false;
        if (is_float_bc(ty)) {
            if (!dry()) { const int32_t b = at(in.src1); flt_result(d, [&](int32_t a) { put(is_f32_bc(ty) ? OP_LDAF32 : OP_LDA, a, b, o); }); }
            return true;
        }
        if (is_pair_bc(ty)) {
            if (d == 0 || d == in.src1 || o > INT32_MAX - 8) return false;
            if (!dry()) { const int32_t b = ahead_of(at(d), at(in.src1)); put(OP_LDA, at(d), b, o); put(OP_LDA, at2(d), b, o + 8); }
            return true;
        }
        const int32_t w = in.meta.width;
        if (!width_ok(w)) return false;
        const uint8_t nk = classify_norm(ty);
        if (!dry()) {
            if (w == 8 && nk == NORM_NONE) put(OP_LDA, to(d), at(in.src1), o);
            else put(OP_LDAW, to(d), at(in.src1), o, nk, uint16_t(w));
        }
        return true;
    }
    bool store_behind(const ThinInstr& in) {
        const Type* ty = in.meta.type;
        const int32_t o = in.meta.frame_off;
        if (!is_int(in.src2)) return false;
        if (is_float_bc(ty)) {
            if (!is_flt(in.src1)) return false;
            if (!dry()) { const int32_t b = at_flt(in.src1); put(is_f32_bc(ty) ? OP_STAF32 : OP_STA, at(in.src2), b, o); }
            return true;
        }
        if (is_pair_bc(ty)) {
            if (!is_two(in.src1) || o > INT32_MAX - 8) return false;
            if (!dry()) {
                const int32_t to_ = out_of_frame(at(in.src2)), second = out_of_frame(at2(in.src1));
                put(OP_STA, to_, at(in.src1), o); put(OP_STA, to_, second, o + 8);
            }
            return true;
        }
        const int32_t w = in.meta.width;
        if (!is_int(in.src1) || !width_ok(w)) return false;
        const uint8_t nk = classify_norm(ty);
        if (!dry()) {
            const int32_t b = needs_norm_before(nk, w) ? stored(in.src1, nk) : at(in.src1);
            if (w == 8) put(OP_STA, at(in.src2), b, o); else put(OP_STAW, at(in.src2), b, o, 0, uint16_t(w));
        }
        return true;
    }
    bool cast(const ThinInstr& in) {
        const Type* to_t = in.meta.type;
        if (!to_t) return false;   // (without a target register thin_defs does not ask for the type; the canonical handler traps)
        const Type* from = in.src1 != 0 && in.src1 < nv ? type[in.src1] : nullptr;
        if (!from) from = to_t;
        const VReg d = in.dst;
        const bool from_int = from->is_int() && !from->is_fn_handle && from->struct_name.empty();
        const bool to_int = to_t->is_int() && !to_t->is_fn_handle && to_t->struct_name.empty();
        if (from->same(*to_t)) {
            if (is_float_bc(to_t) || !is_int(in.src1)) return false;
            if (!dry()) narrow(to(d), at(in.src1), norm_of(in.src1), classify_norm(to_t));
            return true;
        }
        if (from_int && to_int) {
            if (!is_int(in.src1)) return false;
            if (!dry()) {
                const uint8_t fk = classify_norm(from), tk = classify_norm(to_t);
                const int32_t b = stored(in.src1, fk);
                narrow(to(d), b, fk == NORM_NONE ? 255 : fk, tk);
            }
            return true;
        }
        if (from->is_float() && to_t->is_float()) {
            if (!is_flt(in.src1)) return false;
            if (!dry()) { const int32_t b = at_flt(in.src1); flt_result(d, [&](int32_t a) { put(is_f32_bc(to_t) ? OP_F2F32 : OP_MOV, a, b); }); }
            return true;
        }
        if (from_int && to_t->is_float()) {
            if (!is_int(in.src1)) return false;
            if (!dry()) {
                const int32_t b = stored(in.src1, classify_norm(from));
                const uint8_t fl = uint8_t((from->is_uint() && from->byte_size() >= 8 ? 1 : 0) | (is_f32_bc(to_t) ? 2 : 0));
                flt_result(d, [&](int32_t a) { put(OP_I2F, a, b, 0, fl); });
            }
            return true;
        }
        if (from->is_float() && to_int) {
            if (!is_flt(in.src1)) return false;
            if (!dry()) {
                const int32_t b = at_flt(in.src1);
                const int32_t a = to(d);
                put(OP_F2I, a, b, 0, to_t->is_uint() ? 1 : 0, uint16_t(int_bits_bc(to_t)));
            }
            return true;
        }
        return false;
    }
    bool call(const ThinInstr& in) {
        if (ret_by_ptr_bc(in) || struct_arg_bc(in)) return false;
        const bool native = in.op == ThinOp::CallNative;
        if (native && is_pair_bc(in.ret_type)) return false;
        if (!is_int(in.op == ThinOp::CallIndirect ? in.src1 : 0)) return false;
        BcSite s;
        s.src = src;
        s.first = uint32_t(bc.args.size());
        std::vector<BcArg> words;
        for (size_t i = 0; i < in.args.size(); ++i) {
            const VReg v = in.args[i];
            const Type* t = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
            if (is_pair_bc(t)) {
                if (!is_two(v)) return false;
                words.push_back({at(v), false, t->is_slice ? BcWord::SlicePtr : BcWord::LamSlot, t});
                words.push_back({at2(v), false, t->is_slice ? BcWord::SliceLen : BcWord::LamEnv, t});
                ++i;
            } else if (is_float_bc(t)) {
                if (!is_flt(v)) return false;
                words.push_back({at_flt(v), false, is_f32_bc(t) ? BcWord::F32 : BcWord::F64, t});
            } else {
                if (!is_int(v)) return false;
                words.push_back({at(v), false, BcWord::Int, t});
            }
        }
        if (dry()) return true;
        bc.args.insert(bc.args.end(), words.begin(), words.end());
        s.n = uint32_t(words.size());
        if (in.op == ThinOp::CallScript) s.slot = in.meta.slot;
        if (in.op == ThinOp::CallIndirect) {
            s.handle = at(in.src1);
            const Type* ct = in.src1 != 0 ? type[in.src1] : nullptr;
            s.caller_lambda = ct && ct->is_lambda;
        }
        const Type* rt = in.ret_type;
        if (in.dst != 0 && !(rt && rt->is_void())) {
            s.ret = is_pair_bc(rt) ? BcRet::Pair : is_f32_bc(rt) && rt->is_float() ? BcRet::F32 : is_float_bc(rt) ? BcRet::F64 : BcRet::Int;
            s.ret_norm = classify_norm(rt);
        }
        bc.sites.push_back(s);
        const int32_t site = int32_t(bc.sites.size() - 1);
        const uint8_t op = native ? OP_CALLN : OP_CALLS;
        if (s.ret == BcRet::F32 || s.ret == BcRet::F64) flt_result(in.dst, [&](int32_t a) { put(op, a, site); });
        else put(op, s.ret == BcRet::None ? scratch() : at(in.dst), site, 0, s.ret == BcRet::Pair ? 2 : 0);
        return true;
    }

    // ── step 3: blocks ──
    struct Mark { uint32_t ep = 0; int32_t v = 0; };
    std::vector<Mark> alias, count;        // per register: what it is a copy of; how often it is read further down
    std::vector<uint8_t> cross;            // per register: another block reads it
    std::vector<uint32_t> active;          // registers that are copies of something that can change
    std::vector<std::pair<int32_t, int32_t>> in_globals;   // registers (locs) that hold a word of the globals as it still is, and its distance
    uint32_t ep = 0;

    const ThinInstr& thin_of(const MOp& m) const { return thf.blocks[size_t(m.a)].instrs[size_t(m.b)]; }
    static bool two_words(const MOp& m) { return m.op == OP_LIT || ((kBcOps[m.op].p & P_CALL) && (m.flags & 2)); }
    // Every loc the instruction reads and that may be replaced by another one.
    template <class F> void each_read(MOp& m, F&& f) {
        const BcOpInfo& i = kBcOps[m.op];
        if (i.a == M_R) f(m.a);
        if (i.b == M_R) f(m.b);
        if (i.c == M_R) f(m.c);
        if (i.p & P_EXT) f(m.x);
        if (i.p & P_CALL) {
            const BcSite& s = bc.sites[size_t(m.b)];
            for (uint32_t n = 0; n < s.n; ++n) if (!bc.args[s.first + n].global) f(bc.args[s.first + n].loc);
            f(bc.sites[size_t(m.b)].handle);
        }
    }
    // The registers a canonical handler reads (they must lie where the tables say).
    template <class F> void each_fixed_read(const MOp& m, F&& f) {
        auto type_of = [&](VReg v) { return v < nv ? type[v] : nullptr; };
        auto use = [&](VReg v, bool pair, uint8_t) { f(loc[v]); if (pair) f(loc[v + 1]); };
        if (m.op == OP_FALLBACK) thin_uses(thin_of(m), type_of, use);
        else if (m.op == OP_TERM_FALLBACK) term_uses(thf.blocks[size_t(m.a)], use);
    }
    template <class F> void each_write(const MOp& m, F&& f) {
        if (m.op == OP_FALLBACK) { thin_defs(thin_of(m), thf, gc, [&](VReg v, uint8_t kd, int32_t, const Type*) { if (kd != VK_ODD) f(loc[v]); }); return; }
        if (kBcOps[m.op].a != M_W) return;
        f(m.a);
        if (two_words(m)) f(m.a + 8);
    }
    // What of the frame a canonical handler may write beside its result: 0 nothing, 1 what an address can reach, 2 anything.
    static int spoils(const ThinInstr& in) {
        switch (in.op) {
        case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool: case ThinOp::Move: case ThinOp::LoadFrame: case ThinOp::LoadGlobal:
        case ThinOp::StoreGlobal: case ThinOp::Cast: case ThinOp::IndexAddr: case ThinOp::BoundsCheck: case ThinOp::CallTargetGuard:
        case ThinOp::DepthCheck: case ThinOp::BudgetCheck: case ThinOp::GcDerefCheck: case ThinOp::IntOverflowCheck:
            return 0;
        case ThinOp::StoreAddr: return 1;
        case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
            return ret_by_ptr_bc(in) ? 2 : 1;
        default: return 2;
        }
    }
    void forget(size_t i) { alias[active[i]].ep = 0; active[i] = active.back(); active.pop_back(); }
    void written(int32_t l, int32_t len) {   // the bytes [l, l + len) changed
        if (is_reg(l)) alias[reg_of(l)].ep = 0;
        else if (bc_fault() == BF_ForwardPastStore) return;
        for (size_t i = active.size(); i-- > 0;) {
            const Mark& m = alias[active[i]];
            if (m.ep != ep || (m.v < l + len && l < m.v + 8)) forget(i);
        }
    }
    void reached_by_address() {
        for (size_t i = active.size(); i-- > 0;) {
            const Mark& m = alias[active[i]];
            if (m.ep != ep || (m.v < 0 && is_exposed(m.v, 8))) forget(i);
        }
    }

    // Reads go to where the value came from, as long as it is still there.
    void forward(MBlock& B) {
        ++ep;
        active.clear();
        in_globals.clear();
        auto look = [&](int32_t& l) { if (is_reg(l) && alias[reg_of(l)].ep == ep) l = alias[reg_of(l)].v; };
        for (MOp& m : B.ops) {
            if (m.op == OP_FALLBACK) {
                const ThinInstr& in = thin_of(m);
                const int sp = spoils(in);
                if (sp == 2) while (!active.empty()) forget(active.size() - 1);
                else if (sp == 1) reached_by_address();
                each_write(m, [&](int32_t l) { written(l, 8); });
                in_globals.clear();
                continue;
            }
            each_read(m, look);
            simpler(m);
            const BcOpInfo& i = kBcOps[m.op];
            if (i.p & P_CALL) {   // (an argument is fetched from the globals by the call itself)
                const BcSite& s = bc.sites[size_t(m.b)];
                for (uint32_t n = 0; n < s.n; ++n) {
                    BcArg& w = bc.args[s.first + n];
                    if (w.global || w.k == BcWord::F32) continue;
                    for (const auto& e : in_globals) if (e.first == w.loc) { w.global = true; w.loc = e.second; break; }
                }
            }
            if (i.p & (P_CALL | P_STORE)) { if (bc_fault() != BF_GlobalPastStore) in_globals.clear(); }
            else if (i.p & P_GLOB) {
                for (size_t n = in_globals.size(); n-- > 0;)
                    if (in_globals[n].second < m.c + 8 && m.c < in_globals[n].second + 8) { in_globals[n] = in_globals.back(); in_globals.pop_back(); }
            }
            if (((i.p & P_CALL) && bc_fault() != BF_ForwardPastCall) || (i.p & P_STORE)) reached_by_address();
            if (i.a == M_F) written(m.a, m.op == OP_STF32 ? 4 : m.aux);
            each_write(m, [&](int32_t l) {
                written(l, 8);
                for (size_t n = in_globals.size(); n-- > 0;) if (in_globals[n].first == l) { in_globals[n] = in_globals.back(); in_globals.pop_back(); }
            });
            if (m.op == OP_LDG && is_reg(m.a) && in_globals.size() < 16) in_globals.push_back({m.a, m.c});
            if (m.op == OP_MOV && is_reg(m.a) && m.a != m.b) {
                alias[reg_of(m.a)] = Mark{ep, m.b};
                if (m.b != 0 && !is_const(m.b)) {
                    if (active.size() >= 48) forget(0);
                    active.push_back(reg_of(m.a));
                }
            }
        }
        if (B.term.k == MTerm::Branch || B.term.op.op != OP_TERM_FALLBACK) each_read(B.term.op, look);
    }
    // An instruction whose operand turned out to be a constant.
    void simpler(MOp& m) {
        int64_t v = 0;
        switch (m.op) {
        case OP_NORM:
            if (const_val(m.b, &v)) { m.op = OP_MOV; m.b = k(apply_norm(v, m.flags)); m.flags = 0; }
            return;
        case OP_IDXG: case OP_IDXF:
            if (const_val(m.b, &v) && v >= 0 && v <= INT32_MAX) {
                const int64_t c = int64_t(m.c) + v * m.aux;
                if (c > INT32_MAX) return;
                m.op = m.op == OP_IDXG ? OP_ADDRG : OP_ADDRF; m.b = 0; m.c = int32_t(c); m.aux = 0;
            }
            return;
        case OP_IDXR:
            if (const_val(m.c, &v)) {
                v = int64_t(uint64_t(v) * uint64_t(m.aux));
                m.aux = 0;
                if (v == 0) { m.op = OP_MOV; m.c = 0; } else { m.op = OP_ADD; m.c = k(v); }
            }
            return;
        default: return;
        }
    }

    // What nobody reads goes; how often the rest is read.
    void backward(MBlock& B) {
        ++ep;
        auto reads = [&](int32_t l) -> int32_t& {
            Mark& c = count[reg_of(l)];
            if (c.ep != ep) c = Mark{ep, cross[reg_of(l)] && bc_fault() != BF_DeadLiveOut ? int32_t(kMany) : 0};
            return c.v;
        };
        auto read = [&](int32_t l) { if (is_reg(l)) ++reads(l); };
        each_read(B.term.op, read);
        each_fixed_read(B.term.op, read);
        size_t w = B.ops.size();
        for (size_t i = B.ops.size(); i-- > 0;) {
            MOp& m = B.ops[i];
            const BcOpInfo& o = kBcOps[m.op];
            if (o.a == M_W) {
                if (!(o.p & P_TRAP) && is_reg(m.a) && reads(m.a) == 0) continue;
                m.uses = is_reg(m.a) ? uint32_t(reads(m.a)) : kMany;
            }
            if (m.op == OP_MOV && m.a == m.b) continue;
            each_write(m, [&](int32_t l) { if (is_reg(l) && !(has_try && cross[reg_of(l)])) reads(l) = 0; });
            each_read(m, read);
            each_fixed_read(m, read);
            if (--w != i) B.ops[w] = m;
        }
        B.ops.erase(B.ops.begin(), B.ops.begin() + long(w));
    }

    // Neighbours become one instruction.
    static bool same_loc(const Loc& a, const Loc& b) { return a.line == b.line && a.col == b.col; }
    bool join(MOp& p, const MOp& m) {
        const BcOpInfo& o = kBcOps[p.op];
        const bool mine = o.a == M_W && is_reg(p.a) && p.uses == 1 && !two_words(p);   // p makes a value that only m reads
        const int64_t off = int64_t(p.c) + m.c;
        switch (m.op) {
        case OP_MOV:
            if (!mine || m.b != p.a) return false;
            p.a = m.a; p.uses = m.uses;
            return true;
        case OP_LDA: case OP_LDAW: case OP_LDAF32:
            if (!mine || m.b != p.a) return false;
            if (p.op == OP_ADDRG && off >= 0 && off <= INT32_MAX) {
                p.op = m.op == OP_LDA ? OP_LDG : m.op == OP_LDAW ? OP_LDGW : OP_LDGF32;
                p.a = m.a; p.c = int32_t(off); p.flags = m.flags; p.aux = m.aux; p.uses = m.uses;
                return true;
            }
            if (m.op == OP_LDAW && (p.op == OP_ELGA || p.op == OP_ELRA)) {
                const uint8_t how = uint8_t(m.flags | (m.aux == 1 ? 0 : m.aux == 2 ? 0x10 : m.aux == 4 ? 0x20 : 0x30));
                if (p.op == OP_ELGA) { if (off < INT32_MIN || off > INT32_MAX) return false; p.op = OP_ELGW; p.c = int32_t(off); }
                else { p.op = OP_ELRW; p.y = m.c; }
                p.a = m.a; p.flags = how; p.uses = m.uses;
                if (bc_fault() == BF_TrapPlace) p.src = m.src;
                return true;
            }
            if (m.op != OP_LDA) return false;
            if (p.op == OP_ELGA && off >= INT32_MIN && off <= INT32_MAX) { p.op = OP_ELG; p.a = m.a; p.c = int32_t(off); p.uses = m.uses; }
            else if (p.op == OP_ELRA) { p.op = OP_ELR; p.a = m.a; p.y = m.c; p.uses = m.uses; }
            else if (p.op == OP_ADDRF && off <= 0 && off >= INT32_MIN && slot8(int32_t(off))) { p.op = OP_MOV; p.a = m.a; p.b = int32_t(off); p.c = 0; p.uses = m.uses; }
            else return false;
            if (bc_fault() == BF_TrapPlace) p.src = m.src;
            return true;
        case OP_IDXG: case OP_IDXR: {
            const int32_t ix = m.op == OP_IDXG ? m.b : m.c;
            if (p.op != OP_BCK || p.flags != 0 || p.b != ix) return false;
            p.op = m.op == OP_IDXG ? OP_ELGA : OP_ELRA;
            p.x = p.c; p.y = 0;
            p.a = m.a; p.c = m.op == OP_IDXG ? m.c : m.b; p.aux = m.aux; p.uses = m.uses;
            if (bc_fault() == BF_BoundsOneMore) { int64_t v; if (const_val(p.x, &v)) p.x = k(v + 1); }
            return true;
        }
        case OP_ADD:
            if (!mine || p.op != OP_MUL || (m.b == p.a) == (m.c == p.a)) return false;
            p.op = OP_MADD; p.x = m.b == p.a ? m.c : m.b; p.a = m.a; p.uses = m.uses;
            return true;
        case OP_CALLN: case OP_CALLS:
            if (p.op != OP_DEPTH || !same_loc(thf.blocks[p.src.block].instrs[p.src.instr].loc, thf.blocks[m.src.block].instrs[m.src.instr].loc)) return false;
            p = m; p.flags |= 1;
            return true;
        default: return false;
        }
    }
    static uint8_t turned(uint8_t op) {   // the branch for the opposite condition (the operands of an ordering change places)
        switch (op) {
        case OP_BEQ: return OP_BNE;
        case OP_BNE: return OP_BEQ;
        case OP_BLT: return OP_BLE;
        case OP_BLE: return OP_BLT;
        case OP_BLTU: return OP_BLEU;
        case OP_BLEU: return OP_BLTU;
        case OP_BEQG: return OP_BNEG;
        case OP_BNEG: return OP_BEQG;
        case OP_BLTG: return OP_BGEG;
        default: return OP_BLTG;
        }
    }
    static void turn(MOp& t) {
        if (bc_fault() == BF_KeepSense) return;
        if (t.op == OP_BFC) { t.flags ^= 8; return; }
        if (t.op == OP_BLT || t.op == OP_BLE || t.op == OP_BLTU || t.op == OP_BLEU) std::swap(t.b, t.c);
        t.op = turned(t.op);
    }
    void closing(MBlock& B) {
        MTerm& T = B.term;
        while (T.k == MTerm::Branch && (T.op.op == OP_BNE || T.op.op == OP_BEQ) && T.op.c == 0 && is_reg(T.op.b) && !B.ops.empty()) {
            const MOp& l = B.ops.back();
            if (kBcOps[l.op].a != M_W || l.a != T.op.b || l.uses != 1) break;
            MOp n = T.op;
            n.b = l.b; n.c = l.c;
            switch (l.op) {
            case OP_EQ: n.op = OP_BEQ; break;
            case OP_NE: n.op = OP_BNE; break;
            case OP_LT: n.op = OP_BLT; break;
            case OP_LE: n.op = OP_BLE; break;
            case OP_LTU: n.op = OP_BLTU; break;
            case OP_LEU: n.op = OP_BLEU; break;
            case OP_FCMP: n.op = OP_BFC; n.flags = l.flags; break;
            case OP_NOT: n.op = OP_BEQ; n.c = 0; break;
            case OP_MOV: n.op = OP_BNE; n.c = 0; break;
            default: n.op = OP_FALLBACK; break;
            }
            if (n.op == OP_FALLBACK) break;
            if (T.op.op == OP_BEQ) turn(n);
            T.op = n;
            if (T.op.op == OP_BNE || T.op.op == OP_BEQ) { if (T.op.b == 0) std::swap(T.op.b, T.op.c); }
            B.ops.pop_back();
        }
        int64_t x = 0, y = 0;
        if (T.k == MTerm::Branch && T.op.op != OP_BFC && const_val(T.op.b, &x) && const_val(T.op.c, &y)) {
            bool yes = false;
            switch (T.op.op) {
            case OP_BEQ: yes = x == y; break;
            case OP_BNE: yes = x != y; break;
            case OP_BLT: yes = x < y; break;
            case OP_BLE: yes = x <= y; break;
            case OP_BLTU: yes = uint64_t(x) < uint64_t(y); break;
            default: yes = uint64_t(x) <= uint64_t(y); break;
            }
            T.k = MTerm::Jump;
            if (!yes) T.t = T.f;
        }
        if (T.k == MTerm::Branch && T.t == T.f) T.k = MTerm::Jump;
        if (T.k == MTerm::Jump) { const BcSrc s = T.op.src; T.op = MOp(); T.op.op = OP_JMP; T.op.src = s; }
    }
    void better(MBlock& B) {
        if (alias.size() < n_regs) { alias.resize(n_regs); count.resize(n_regs); cross.resize(n_regs, 0); }
        forward(B);
        backward(B);
        size_t w = 0;
        for (size_t i = 0; i < B.ops.size(); ++i) {
            if (w > 0 && join(B.ops[w - 1], B.ops[i])) continue;
            if (w != i) B.ops[w] = B.ops[i];
            ++w;
        }
        B.ops.resize(w);
        closing(B);
    }

    void find_live() {
        std::vector<uint32_t> todo;
        auto reach = [&](uint32_t b) { if (!blk[b].live) { blk[b].live = true; todo.push_back(b); } };
        for (MBlock& b : blk) b.live = false;
        reach(0);
        if (has_try) for (size_t b = 0; b < blk.size(); ++b) catch_blocks(b, reach);
        while (!todo.empty()) {
            const MTerm& t = blk[todo.back()].term;
            todo.pop_back();
            if (t.k != MTerm::End) reach(t.t);
            if (t.k == MTerm::Branch) reach(t.f);
        }
    }
    void find_cross() {
        cross.assign(n_regs, 0);
        alias.assign(n_regs, Mark{}); count.assign(n_regs, Mark{});
        ep = 0;
        for (MBlock& B : blk) {
            if (!B.live) continue;
            ++ep;
            auto read = [&](int32_t l) { if (is_reg(l) && count[reg_of(l)].ep != ep) cross[reg_of(l)] = 1; };
            for (MOp& m : B.ops) {
                each_read(m, read);
                each_fixed_read(m, read);
                each_write(m, [&](int32_t l) { if (is_reg(l)) count[reg_of(l)].ep = ep; });
            }
            each_read(B.term.op, read);
            each_fixed_read(B.term.op, read);
        }
    }
    // A block that only tests something (the join of `a && b`, the head of a loop) or returns is copied into the blocks that jump to it.
    void copy_small_blocks() {
        size_t room = 64;
        for (const MBlock& b : blk) room += b.ops.size();
        for (int round = 0; round < 3; ++round) {
            std::vector<uint32_t> changed;
            for (size_t b = 0; b < blk.size(); ++b) {
                MBlock& B = blk[b];
                if (!B.live || B.term.k != MTerm::Jump || B.term.t == b) continue;
                const MBlock& J = blk[B.term.t];
                if (J.term.k == MTerm::Jump || J.ops.size() > 3 || J.ops.size() > room) continue;
                if (J.term.k == MTerm::End && J.term.op.op != OP_RET_VOID && J.term.op.op != OP_RET_INT && J.term.op.op != OP_RET_FLT) continue;
                bool plain = true;
                for (const MOp& m : J.ops) plain &= m.op != OP_FALLBACK && !(kBcOps[m.op].p & P_CALL);
                if (!plain) continue;
                room -= J.ops.size();
                const std::vector<MOp> more = J.ops;
                if (bc_fault() == BF_DropBudget) while (!B.ops.empty() && B.ops.back().op == OP_BUDGET) B.ops.pop_back();
                B.ops.insert(B.ops.end(), more.begin(), more.end());
                B.term = J.term;
                changed.push_back(uint32_t(b));
            }
            if (changed.empty()) return;
            find_live();
            find_cross();
            for (uint32_t b : changed) if (blk[b].live) better(blk[b]);
            find_live();
        }
    }

    // ── step 4: layout ──
    uint32_t through(uint32_t t) const {   // past blocks that only jump on
        for (int hops = 0; hops < 8 && blk[t].ops.empty() && blk[t].term.k == MTerm::Jump; ++hops) t = blk[t].term.t;
        return t;
    }
    void emit(const MOp& m) {
        auto fin = [&](uint8_t mode, int32_t l) { return mode == M_R && is_const(l) ? l - kConst + int32_t(8 * n_regs) : l; };
        const BcOpInfo& o = kBcOps[m.op];
        BcInstr i;
        i.op = m.op; i.flags = m.flags; i.aux = m.aux;
        i.a = fin(o.a, m.a); i.b = fin(o.b, m.b); i.c = fin(o.c, m.c);
        bc.code.push_back(i);
        bc.src_map.push_back(m.src);
        if (o.p & P_EXT) {
            BcInstr e;
            e.op = OP_EXT; e.a = fin(M_R, m.x); e.b = m.y;
            bc.code.push_back(e);
            bc.src_map.push_back(m.src);
        }
    }
    // The last compare of a block: with a word of the globals, and together with the step of the loop before it.
    void closing_forms(MBlock& B) {
        MOp& t = B.term.op;
        if (B.ops.empty() || t.op < OP_BEQ || t.op > OP_BLE || t.b == t.c) return;
        const MOp& l = B.ops.back();
        if (l.op != OP_LDG || l.uses != 1 || (l.a != t.b && l.a != t.c)) return;
        const bool left = l.a == t.b;
        if ((t.op == OP_BLT && left) || (t.op == OP_BLE && !left)) return;   // (g < [b], [b] <= g: together one in three hundred)
        const int32_t other = left ? t.c : t.b;
        t.op = t.op == OP_BEQ ? OP_BEQG : t.op == OP_BNE ? OP_BNEG : t.op == OP_BLT ? OP_BLTG : OP_BGEG;
        t.b = other;
        t.c = l.c;
        B.ops.pop_back();
    }
    bool closing_loop(MBlock& B) {
        MOp& t = B.term.op;
        const size_t n = B.ops.size();
        if (n < 2 || (t.op != OP_BLT && t.op != OP_BLTG)) return false;
        const MOp &add = B.ops[n - 2], &bud = B.ops[n - 1];
        if (bud.op != OP_BUDGET || add.op != OP_ADD || add.a != t.b || (add.b != t.b && add.c != t.b) || (t.op != OP_BLTG && t.c == t.b)) return false;
        t.x = add.b == t.b ? add.c : add.b;
        t.y = bud.b;
        t.op = t.op == OP_BLT ? OP_FORLT : OP_FORLTG;
        int64_t step;
        if (bc_fault() == BF_LoopStep && const_val(t.x, &step)) t.x = k(step + 1);
        t.src = bud.src;
        B.ops.resize(n - 2);
        return true;
    }
    // The order of the blocks: each is followed by one it goes to, if there is one that has no place yet.
    std::vector<uint32_t> order() const {
        std::vector<uint32_t> o;
        std::vector<uint8_t> placed(blk.size(), 0);
        for (size_t s = 0; s < blk.size(); ++s) {
            uint32_t b = uint32_t(s);
            while (blk[b].live && !placed[b]) {
                placed[b] = 1;
                o.push_back(b);
                const MTerm& t = blk[b].term;
                if (t.k == MTerm::End) break;
                if (t.k == MTerm::Jump) { b = t.t; continue; }
                const bool pt = placed[t.t] != 0, pf = placed[t.f] != 0;
                b = pt ? t.f : pf ? t.t : std::min(t.t, t.f);
            }
        }
        return o;
    }
    void layout() {
        for (MBlock& B : blk) {
            if (!B.live) continue;
            if (B.term.k != MTerm::End) B.term.t = through(B.term.t);
            if (B.term.k == MTerm::Branch) { B.term.f = through(B.term.f); if (B.term.f == B.term.t) { B.term.k = MTerm::Jump; } }
        }
        find_live();
        struct Fix { size_t pc; uint32_t block; };
        std::vector<Fix> fixes;
        bc.block_pc.assign(blk.size(), kNoPc);
        auto jump = [&](const BcSrc& src_, uint32_t t, size_t start) {
            if (bc.code.size() > start && bc.code.back().op == OP_BUDGET) { bc.code.back().op = OP_BUDGET_JMP; fixes.push_back({bc.code.size() - 1, t}); return; }
            MOp j; j.op = OP_JMP; j.src = src_;
            emit(j);
            fixes.push_back({bc.code.size() - 1, t});
        };
        const std::vector<uint32_t> o = order();
        for (size_t n = 0; n < o.size(); ++n) {
            MBlock& B = blk[o[n]];
            const uint32_t next = n + 1 < o.size() ? o[n + 1] : kNoPc;
            const size_t start = bc.code.size();
            bc.block_pc[o[n]] = uint32_t(start);
            MTerm& T = B.term;
            bool loop = false;
            if (T.k == MTerm::Branch) {
                closing_forms(B);
                // what follows is where the condition does not lead; if neither follows, the way back to the head of a loop is the shorter one
                const uint32_t pt = bc.block_pc[T.t], pf = bc.block_pc[T.f];   // (kNoPc: further down)
                if (T.t == next || (T.f != next && pf != kNoPc && (pt == kNoPc || pf > pt))) { turn(T.op); std::swap(T.t, T.f); }
                loop = closing_loop(B);
            }
            for (const MOp& m : B.ops) emit(m);
            if (T.k == MTerm::End) { emit(T.op); continue; }
            if (T.k == MTerm::Jump) { if (T.t != next) jump(T.op.src, T.t, start); continue; }
            emit(T.op);
            fixes.push_back({bc.code.size() - (loop ? 2 : 1), T.t});
            if (T.f != next) { MOp at_end = T.op; at_end.src = BcSrc{o[n], kSrcTerm}; jump(at_end.src, T.f, bc.code.size()); }
        }
        for (const Fix& f : fixes) bc.code[f.pc].a = int32_t(bc.block_pc[f.block]);
        for (BcArg& a : bc.args) if (!a.global && is_const(a.loc)) a.loc = a.loc - kConst + int32_t(8 * n_regs);
        for (BcSite& s : bc.sites) if (is_const(s.handle)) s.handle = s.handle - kConst + int32_t(8 * n_regs);
    }

    bool run() {
        const size_t nb = thf.blocks.size();
        size_t total = 0;
        for (const ThinBlock& b : thf.blocks) total += b.instrs.size();
        if (total > size_t(1) << 24) return no("too many operations");
        find_places();
        if (!facts()) return false;
        shared_homes();
        std::vector<uint8_t> fast(total, 0);
        size_t n = 0;
        for (const ThinBlock& b : thf.blocks)
            for (const ThinInstr& in : b.instrs) {
                fast[n] = step(in) ? 1 : 0;
                // a canonical handler looks for a slot in the frame, never in the register it may have moved to
                if (!fast[n++] && ((in.op == ThinOp::LoadFrame && in.src1 == 0) || (in.op == ThinOp::StoreFrame && in.src2 == 0))) shared(in.meta.frame_off, 16);
            }
        if (!place(fast)) return false;
        blk.resize(nb);
        n = 0;
        for (size_t b = 0; b < nb; ++b) {
            MBlock& B = blk[b];
            out = &B.ops;
            const ThinBlock& T = thf.blocks[b];
            for (size_t i = 0; i < T.instrs.size(); ++i) {
                src = BcSrc{uint32_t(b), uint32_t(i)};
                if (fast[n++] && step(T.instrs[i])) continue;
                put(OP_FALLBACK, int32_t(b), int32_t(i));
                bc.tables = true;
                take_results(T.instrs[i]);
            }
            src = BcSrc{uint32_t(b), kSrcTerm};
            finish(B, T, b, nb);
        }
        out = nullptr;
        find_live();
        find_cross();
        for (MBlock& B : blk) if (B.live) better(B);
        find_live();
        copy_small_blocks();
        layout();
        bc.n_regs = n_regs;
        bc.zero_bytes = 0;   // down to the lowest place (homes that are used count as places since place())
        for (size_t i = size_t(fs); i > 0 && bc.zero_bytes == 0; --i) if (own[i] != 0 || odd.has(int32_t(i))) bc.zero_bytes = int32_t((i + 7) / 8 * 8);
        if (bc.zero_bytes > fs) bc.zero_bytes = fs;
        if (!moved.empty()) {   // (a moved word starts as 0, as its slot did)
            bc.zero_from = INT32_MAX;
            for (const auto& e : moved) { bc.zero_from = std::min(bc.zero_from, e.second); bc.zero_to = std::max(bc.zero_to, e.second + 8); }
        }
        if (bc.tables) {
            bc.tags.assign(nv, VT_NONE);
            bc.regs.assign(nv, BcReg{0, nullptr});
            for (VReg v = 1; v < nv; ++v) {
                if (kind[v] != VK_INT && kind[v] != VK_FLT) continue;
                bc.tags[v] = loc[v] < 0 ? VT_HOMED : kind[v] == VK_FLT ? VT_FLT : VT_INT;
                bc.regs[v] = BcReg{loc[v] < 0 ? loc[v] : 0, type[v]};
            }
        }
        return true;
    }
    void finish(MBlock& B, const ThinBlock& T, size_t b, size_t nb) {
        MOp e;
        e.src = src;
        e.a = int32_t(b);
        switch (T.term.kind) {
        case TermKind::None:
            if (b + 1 < nb) { B.term.k = MTerm::Jump; B.term.t = uint32_t(b + 1); e = MOp(); e.op = OP_JMP; e.src = src; }
            else { e.a = 0; e.op = OP_RET_VOID; }
            break;
        case TermKind::Jmp:
            B.term.k = MTerm::Jump; B.term.t = T.term.target; e.a = 0; e.op = OP_JMP;
            break;
        case TermKind::Branch:
            B.term.k = MTerm::Branch; B.term.t = T.term.target; B.term.f = T.term.false_target;
            e.a = 0; e.op = OP_BNE; e.b = at(T.term.cond);   // (a whole number: reads_ok)
            break;
        case TermKind::Return: {
            const VReg r = T.term.ret;
            const Type* rt = thf.ret_type;
            if (thf.frame.returns_struct_by_ptr) { e.op = OP_TERM_FALLBACK; bc.tables = true; }
            else if (r == 0 || !rt || rt->is_void()) { e.a = 0; e.op = OP_RET_VOID; }
            else if (is_float_bc(rt) && is_flt(r)) { e.a = 0; e.op = OP_RET_FLT; e.b = at_flt(r); }
            else if (!is_float_bc(rt) && !is_pair_bc(rt) && is_int(r)) {
                e.a = 0; e.op = OP_RET_INT; e.b = at(r);
                e.flags = fits_in(norm_of(r), classify_norm(rt)) ? uint8_t(NORM_NONE) : uint8_t(classify_norm(rt));
            } else { e.op = OP_TERM_FALLBACK; bc.tables = true; }
            break;
        }
        case TermKind::Trap: e.op = OP_TERM_TRAP; break;
        }
        B.term.op = e;
    }
};

// Every operation with its canonical handler.
inline void decode_canonical(const ThinFunction& thf, uint32_t nv, BcFunction& bc) {
    bc = BcFunction{};
    bc.canonical = true;
    bc.tables = true;
    bc.n_regs = nv;
    bc.zero_bytes = thf.frame.frame_size;
    for (size_t b = 0; b < thf.blocks.size(); ++b) {
        bc.block_pc.push_back(uint32_t(bc.code.size()));
        for (size_t i = 0; i < thf.blocks[b].instrs.size(); ++i) {
            BcInstr f; f.op = OP_FALLBACK; f.a = int32_t(b); f.b = int32_t(i);
            bc.code.push_back(f);
            bc.src_map.push_back(BcSrc{uint32_t(b), uint32_t(i)});
        }
        BcInstr t; t.op = OP_TERM_FALLBACK; t.a = int32_t(b);
        bc.code.push_back(t);
        bc.src_map.push_back(BcSrc{uint32_t(b), kSrcTerm});
    }
    if (bc.code.empty()) { BcInstr r; r.op = OP_RET_VOID; bc.code.push_back(r); bc.src_map.push_back(BcSrc{0, kSrcTerm}); }
}

inline BcFunction predecode_function(const ThinFunction& thf, uint32_t nv, bool use_gc_env) {
    BcFunction bc;
    const char* why = "no blocks or no registers";
    if (!thf.blocks.empty() && nv > 1 && bc_fault() != BF_Canonical) {
        Decoder d(thf, nv, use_gc_env, bc);
        if (d.run()) return bc;
        why = d.why;
    }
    decode_canonical(thf, nv, bc);
    bc.why = why;
    return bc;
}

// ─── the check of what the decoder made ───
// Empty when every instruction stays inside the function it was made for: operands are whole slots of the frame, registers or constants, nothing
// writes the zero word or a constant, jumps lead to instructions, a block cannot run off the end. (tests/interp_bytecode_test.cpp runs it over
// every function of the carts, the language tests and generated programs; the interpreter itself does not.)
inline std::string audit(const BcFunction& bc, const ThinFunction& thf) {
    const int64_t fs = thf.frame.frame_size, regs = int64_t(bc.n_regs) * 8, top = regs + int64_t(bc.consts.size()) * 8;
    auto at = [&](size_t pc, const char* what) { return "pc " + std::to_string(pc) + " (op " + std::to_string(int(bc.code[pc].op)) + "): " + what; };
    auto read_ok = [&](int32_t l) { return l % 8 == 0 && l < top && l >= -fs; };
    auto write_ok = [&](int32_t l) { return l % 8 == 0 && l < regs && l >= -fs && l != 0; };
    const size_t n = bc.code.size();
    if (bc.src_map.size() != n || n == 0) return "the source map does not fit the code";
    std::vector<uint8_t> start(n + 1, 0);
    for (size_t pc = 0; pc < n; ++pc) {
        start[pc] = 1;
        if (bc.code[pc].op >= OP_COUNT || bc.code[pc].op == OP_EXT) return at(pc, "not an instruction");
        if (kBcOps[bc.code[pc].op].p & P_EXT) { if (pc + 1 >= n || bc.code[pc + 1].op != OP_EXT) return at(pc, "its second word is missing"); ++pc; }
    }
    auto block_ok = [&](int32_t b) { return b >= 0 && size_t(b) < thf.blocks.size(); };
    for (size_t pc = 0; pc < n; ++pc) {
        const BcInstr& i = bc.code[pc];
        const BcOpInfo& o = kBcOps[i.op];
        const BcSrc& s = bc.src_map[pc];
        if (!thf.blocks.empty() && (s.block >= thf.blocks.size() || (s.instr != kSrcTerm && s.instr >= thf.blocks[s.block].instrs.size()))) return at(pc, "source outside the function");
        if (i.op == OP_FALLBACK && (!block_ok(i.a) || i.b < 0 || size_t(i.b) >= thf.blocks[size_t(i.a)].instrs.size())) return at(pc, "no such operation");
        if ((i.op == OP_TERM_FALLBACK || i.op == OP_TERM_TRAP) && !block_ok(i.a)) return at(pc, "no such block");
        if ((i.op == OP_FALLBACK || i.op == OP_TERM_FALLBACK) && !bc.tables) return at(pc, "a canonical handler without tables");
        if (o.a == M_W && !write_ok(i.a)) return at(pc, "writes outside the registers and the frame");
        if (i.op == OP_LIT && (!write_ok(i.a + 8) || !block_ok(i.b) || i.c < 0 || size_t(i.c) >= thf.blocks[size_t(i.b)].instrs.size())) return at(pc, "no such text");
        if (o.a == M_R && !read_ok(i.a)) return at(pc, "reads (a) outside");
        if (o.b == M_R && !read_ok(i.b)) return at(pc, "reads (b) outside");
        if (o.b == M_U && !write_ok(i.b)) return at(pc, "writes (b) outside");
        if (o.c == M_R && !read_ok(i.c)) return at(pc, "reads (c) outside");
        if (o.a == M_F && !frame_slot_ok(int32_t(fs), i.a, i.op == OP_STF32 ? 4 : i.aux)) return at(pc, "writes frame bytes outside");
        if (o.b == M_F && !frame_slot_ok(int32_t(fs), i.b, i.op == OP_LDF32 ? 4 : 8)) return at(pc, "reads frame bytes outside");
        if (o.a == M_J && (i.a < 0 || size_t(i.a) >= n || !start[size_t(i.a)])) return at(pc, "jumps outside or into an instruction");
        if (o.p & P_CALL) {
            if (i.b < 0 || size_t(i.b) >= bc.sites.size()) return at(pc, "no such call site");
            const BcSite& c = bc.sites[size_t(i.b)];
            if (size_t(c.first) + c.n > bc.args.size() || !read_ok(c.handle)) return at(pc, "a call site outside");
            for (uint32_t k = 0; k < c.n; ++k) if (bc.args[c.first + k].global ? bc.args[c.first + k].loc < 0 : !read_ok(bc.args[c.first + k].loc)) return at(pc, "an argument outside");
            if ((i.flags & 2) && !write_ok(i.a + 8)) return at(pc, "the second word of a result outside");
            if (((i.flags & 2) != 0) != (c.ret == BcRet::Pair)) return at(pc, "a pair and no pair");
        }
        if (o.p & P_EXT) { if (!read_ok(bc.code[pc + 1].a)) return at(pc, "its length lies outside"); ++pc; }
        if (!(o.p & P_END) && pc + 1 >= n) return at(pc, "runs off the end");
    }
    if (bc.tables && !bc.canonical && (bc.tags.size() != bc.regs.size() || bc.tags.size() > bc.n_regs)) return "the tables do not fit";
    for (const BcReg& r : bc.regs) if (r.frame_off != 0 && (!read_ok(r.frame_off) || r.frame_off > 0)) return "a register's home is outside the frame";
    return {};
}

} // namespace interp_bc
} // namespace ember
