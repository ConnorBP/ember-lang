// thin_emit_wasm.cpp - ThinIR to WebAssembly. See thin_emit_wasm.hpp and docs/planning/plan_WASM_BACKEND.md.
//
// Layout of the work:
//   1. value classes and normalisation helpers
//   2. the module emitter: native classification, helper functions (the audio and math natives as module code), sections
//   3. one function: analysis (classes, frame slots), control-flow structuring (Ramsey, "Beyond Relooper"), instructions
#include "thin_emit_wasm.hpp"

#include "audio_abi.hpp"
#include "context.hpp"
#include "globals.hpp"
#include "thin_effects.hpp"
#include "thin_lower.hpp"
#include "wasm_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

namespace ember {

#ifdef EMBER_WASM_MUTANTS
static int g_mutant = 0;
#define MUT(n) (g_mutant == (n))
#else
#define MUT(n) false
#endif

namespace {
using namespace wasm;

// ---------------------------------------------------------------------------------------------------------------------
// 1. value classes
// ---------------------------------------------------------------------------------------------------------------------
enum VC : uint8_t { C_I64 = 0, C_F32 = 1, C_F64 = 2, C_NONE = 255 };
constexpr uint8_t valtype_of(VC c) { return c == C_I64 ? I64 : (c == C_F32 ? F32 : F64); }

int int_bits(const Type* t) {
    if (!t) return 64;
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}
bool is_plain_bool(const Type* t) {
    return t && t->prim == Prim::Bool && !t->is_slice && !t->is_lambda && t->array_len == 0 && t->struct_name.empty() && !t->is_fn_handle;
}
bool is_plain_int(const Type* t) { return t && t->is_int() && !t->is_fn_handle && t->struct_name.empty(); }
bool is_aggregate(const Type* t) { return t && (t->is_slice || t->is_lambda || t->array_len > 0 || (t->prim == Prim::Void && !t->struct_name.empty())); }
// The class a value of type t has in a wasm local, or C_NONE for void and aggregates.
VC class_of_type(const Type* t) {
    if (!t) return C_I64;
    if (t->is_float()) return t->prim == Prim::F32 ? C_F32 : C_F64;
    if (t->is_void() || is_aggregate(t)) return C_NONE;
    return C_I64;
}
// Two types normalise a value identically when their keys are equal (0 = no normalisation).
int norm_key(const Type* t) {
    if (!t) return 0;
    if (is_plain_bool(t)) return 1;
    if (!is_plain_int(t)) return 0;
    const int bits = int_bits(t);
    if (bits >= 64) return 0;
    return 2 + bits * 2 + (t->is_uint() ? 1 : 0);
}

// A call through a function handle (&f) may reach any function of the module whose parameter and result shapes match the call
// site's: the same words in the same order (a struct by value of the same name, a slice of the same element, a scalar of the
// same value class), the same result shape, and not a lambda body. This is the interpreter's signature rule (thin_interp.cpp,
// call_words_match / call_rets_match); a handle whose target is outside the set traps BadCallTarget.
bool is_struct_value_type(const Type* t) { return t && !t->is_slice && !t->is_lambda && t->array_len == 0 && t->prim == Prim::Void && !t->struct_name.empty(); }
bool is_by_value_agg_type(const Type* t) { return is_struct_value_type(t) || (t && t->array_len > 0 && !t->is_slice && !t->is_lambda); }
bool indirect_matches(const ThinInstr& in, const ThinFunction& callee) {
    const Type* rt = in.ret_type;
    const bool ret_struct = is_by_value_agg_type(rt);
    if (ret_struct != callee.frame.returns_struct_by_ptr) return false;
    // a lambda body takes its environment first: only a lambda value reaches it
    for (const auto& p : callee.frame.params) { if (!p.ty) continue; if (p.name == "__env") return false; break; }
    if (ret_struct) { if (!is_by_value_agg_type(callee.ret_type) || !rt->same(*callee.ret_type)) return false; }
    else if (rt && rt->is_slice) { if (!callee.ret_type || !callee.ret_type->is_slice || !rt->same(*callee.ret_type)) return false; }
    else {
        const Type* ct = callee.ret_type;
        const bool av = !rt || rt->is_void(), bv = !ct || ct->is_void();
        if (av != bv) return false;
        if (!av && (is_aggregate(ct) || class_of_type(rt) != class_of_type(ct))) return false;
    }
    size_t a = ret_struct ? 1 : 0;
    for (const auto& p : callee.frame.params) {
        if (!p.ty) continue;
        if (a >= in.args.size()) return false;
        const int32_t afo = a < in.arg_frame_offs.size() ? in.arg_frame_offs[a] : -1;
        const Type* at = a < in.arg_types.size() ? in.arg_types[a] : nullptr;
        if (p.ty->is_lambda) return false;
        if (p.ty->is_slice) {
            if (!at || !at->is_slice || !at->same(*p.ty)) return false;
            a += 2; continue;
        }
        if (is_aggregate(p.ty)) {
            if (!(in.args[a] == 0 && afo != -1) || !is_by_value_agg_type(p.ty) || !at || !at->same(*p.ty)) return false;
            ++a; continue;
        }
        if ((in.args[a] == 0 && afo != -1) || (at && is_aggregate(at))) return false;
        if (class_of_type(at) != class_of_type(p.ty)) return false;
        ++a;
    }
    return a == in.args.size();
}
std::vector<uint32_t> indirect_candidates(const std::vector<const ThinFunction*>& fns, const ThinInstr& in) {
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < fns.size(); ++i) if (fns[i]->slot >= 0 && indirect_matches(in, *fns[i])) out.push_back(i);
    return out;
}

std::string json_escape(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

// ---------------------------------------------------------------------------------------------------------------------
// 2. module-level state
// ---------------------------------------------------------------------------------------------------------------------
enum class NK { Inline, Helper, Import, Unsupported };
struct NativeInfo {
    NK kind = NK::Unsupported;
    std::string name;
    FuncType ft;
    std::string why;     // for Unsupported
    uint8_t opcode = 0;  // for Inline
    uint32_t index = 0;  // function index, for Helper and Import
    bool charges = false; // imported memory: a console native may spend budget, so one is checked after it
};

struct Helper {
    std::string name;
    FuncType ft;
    std::vector<uint8_t> extra_locals;
    std::function<void(Code&)> body;
};

// The host block of the audio profile: AudioContext, the state descriptor, the state scratch (a script's save_state writes up to
// kScratchCap bytes there; the filters need 8,240), the channel pointer tables, the parameter vector, the change and event arrays and
// the two sample buffers. Every address is exported as a global, so a host never hardcodes one.
constexpr uint32_t kMaxFrames = 512, kMaxParams = 64, kMaxChanges = 256, kMaxEvents = 64, kChannelStride = 4096;
constexpr uint32_t kCtxAddr = 1024, kDescAddr = 1216, kScratchAddr = 1232, kScratchCap = 65536,
                   kInPtrs = kScratchAddr + kScratchCap, kOutPtrs = kInPtrs + 16, kParamsAddr = kOutPtrs + 16,
                   kChangesAddr = kParamsAddr + kMaxParams * 4, kEventsAddr = kChangesAddr + kMaxChanges * 24,
                   kInBuf = (kEventsAddr + kMaxEvents * 40 + 15) & ~15u, kOutBuf = kInBuf + 2 * kChannelStride,
                   kHostEnd = kOutBuf + 2 * kChannelStride;

// Does a value of this type hold a view of bytes (a text) anywhere inside it: a byte slice, or an array, a structure or an enum's value with one? The look is
// exact and keeps no answer between questions (structures may hold views of each other; a kept half answer for a structure met on the way would be wrong).
static bool holds_text(const Type* t, const StructLayoutTable* structs, std::set<std::string>& seen) {
    if (!t) return false;
    if (t->is_slice || t->array_len > 0) return (t->is_slice && t->elem && t->elem->byte_size() == 1) || holds_text(t->elem.get(), structs, seen);
    if (t->struct_name.empty() || !structs) return false;
    if (!seen.insert(t->struct_name).second) return false;
    const auto it = structs->find(t->struct_name);
    if (it == structs->end()) return false;
    for (const auto& f : it->second.fields) if (holds_text(f.second.ty, structs, seen)) return true;
    for (const auto& v : it->second.variants) for (const auto& f : v.fields) if (holds_text(f.ty, structs, seen)) return true;
    return false;
}
static bool holds_text(const Type* t, const StructLayoutTable* structs) { std::set<std::string> seen; return holds_text(t, structs, seen); }

struct Module {
    const CodeGenCtx& ctx;
    const WasmEmitOptions& opt;
    WasmEmitResult res;
    TypeTable types;
    std::vector<std::string> import_names;               // sorted; function indices 0..n-1
    std::map<std::string, NativeInfo> natives;           // by name, only those used
    std::vector<Helper> helpers;                         // function indices follow the script functions
    std::map<std::string, uint32_t> helper_index;        // name -> index into helpers
    std::vector<const ThinFunction*> fns;
    std::unordered_map<int32_t, uint32_t> slot_to_fn;    // dispatch slot -> position in fns
    uint32_t n_imports = 0;
    uint32_t globals_base = 0, globals_size = 0, stack_limit = 0, stack_top = 0, max_frame_R = 0, pages = 0;
    bool audio = false;
    bool elide_depth = false;
    // imported memory (WasmEmitOptions::Memory::Imported)
    bool imp = false;
    uint32_t budget_addr = 0, dlim_addr = 0, trap_addr = 0;
    std::vector<uint8_t> lit_copy;                       // per function: a string literal must be copied to the frame
    std::vector<uint32_t> rod_pos;                       // embed_data: address of each function's literals
    uint32_t rod_end = 0;
    int32_t min_depth = 0;
    uint32_t fmod_import = UINT32_MAX;                   // index of ember.fmod when a function uses FMod
    // wasm globals: 0 budget (i64), 1 depth (i32), 2 sp (i32)
    static constexpr uint32_t G_BUDGET = 0, G_DEPTH = 1, G_SP = 2;
    // try handlers (see plan_handlers): nothing in the module can throw, so a handler is never used and only its count matters
    bool handlers_idle = false;
    uint32_t g_handlers = UINT32_MAX;                    // the wasm global (i32, number 3) that counts the open handlers, when it has to
    uint32_t trap_helper = 0;                            // index of $trap

    Module(const CodeGenCtx& c, const WasmEmitOptions& o) : ctx(c), opt(o) {}

    void refuse(const std::string& fn, uint32_t line, const std::string& what, const std::string& msg) {
        res.refusals.push_back(fn + (line ? ":" + std::to_string(line) : std::string()) + ": " + msg);
        res.refused_ops.push_back(what);
    }
    uint32_t add_site(uint8_t reason, const std::string& detail, const std::string& fn, Loc loc, bool ops) {
        WasmTrapSite s;
        s.reason = reason; s.detail = detail; s.fn = fn; s.line = loc.line; s.col = loc.col; s.has_operands = ops;
        res.sites.push_back(std::move(s));
        return uint32_t(res.sites.size());
    }
    uint32_t type_index(const FuncType& t) { return types.intern(t); }
    uint32_t script_index(uint32_t pos) const { return n_imports + pos; }
    uint32_t helper_fn_index(uint32_t h) const { return n_imports + uint32_t(fns.size()) + h; }
    uint32_t add_helper(Helper h) {
        auto it = helper_index.find(h.name);
        if (it != helper_index.end()) return it->second;
        uint32_t i = uint32_t(helpers.size());
        helper_index.emplace(h.name, i);
        helpers.push_back(std::move(h));
        return i;
    }
};

FuncType sig_type(const NativeSig& s, std::string& why, bool imp = false) {
    FuncType ft;
    for (const Type& p : s.params) {
        if (imp && p.is_slice) { ft.params.push_back(I32); ft.params.push_back(I64); continue; }   // pointer, length
        VC c = class_of_type(&p);
        if (c == C_NONE) { why = "a parameter of type " + p.to_string() + " has no wasm form"; return ft; }
        ft.params.push_back(valtype_of(c));
    }
    if (!s.ret.is_void()) {
        VC c = class_of_type(&s.ret);
        if (c == C_NONE) { why = "its result type " + s.ret.to_string() + " has no wasm form"; return ft; }
        ft.results.push_back(valtype_of(c));
    }
    return ft;
}

// ----- the natives written as module code -----
struct Gen {
    // Builders for the audio and math natives. Each one is the same function as the C++ native, guard for guard.
    Module& M;
    explicit Gen(Module& m) : M(m) {}

    static FuncType ft(std::initializer_list<uint8_t> p, std::initializer_list<uint8_t> r) { return FuncType{std::vector<uint8_t>(p), std::vector<uint8_t>(r)}; }

    // i64 pointer in local `p` -> i32 address on the stack
    static void addr(Code& c, uint32_t p) { c.local_get(p); c.op(op::i32_wrap_i64); }
    // [ctx + off] as i64 / f64 (ctx in local 0); the reserved zero page makes a null context read zeros
    static void ctx_i64(Code& c, uint32_t p, int32_t off) { addr(c, p); c.mem(op::i64_load, 3, uint32_t(off)); }

    void math_helpers(const std::string& n) {
        // all of: a (op) pattern on f64 or f32, selected by the name
        const bool f32 = (n == "min_f32" || n == "max_f32" || n == "clamp_f32" || n == "lerp_f32" || n == "round");
        const uint8_t T = f32 ? F32 : F64;
        const uint8_t lt = f32 ? op::f32_lt : op::f64_lt, gt = f32 ? op::f32_gt : op::f64_gt, ge = f32 ? op::f32_ge : op::f64_ge;
        const uint8_t add = f32 ? op::f32_add : op::f64_add, sub = f32 ? op::f32_sub : op::f64_sub, mul = f32 ? op::f32_mul : op::f64_mul;
        if (n == "min_f64" || n == "min_f32") {
            M.add_helper({n, ft({T, T}, {T}), {}, [=](Code& c) {
                if (MUT(5) && !f32) { c.local_get(0); c.local_get(1); c.op(op::f64_min); return; }
                // a < b ? a : b. wasm's f64.min differs for NaN and for -0.
                c.local_get(0); c.local_get(1); c.local_get(0); c.local_get(1); c.op(lt); c.op(op::select);
            }});
        } else if (n == "max_f64" || n == "max_f32") {
            M.add_helper({n, ft({T, T}, {T}), {}, [=](Code& c) {
                c.local_get(0); c.local_get(1); c.local_get(0); c.local_get(1); c.op(gt); c.op(op::select);
            }});
        } else if (n == "clamp_f64" || n == "clamp_f32") {
            M.add_helper({n, ft({T, T, T}, {T}), {}, [=](Code& c) {
                // v < lo ? lo : (v > hi ? hi : v)
                c.local_get(1);
                c.local_get(2); c.local_get(0); c.local_get(0); c.local_get(2); c.op(gt); c.op(op::select);
                c.local_get(0); c.local_get(1); c.op(lt); c.op(op::select);
            }});
        } else if (n == "lerp_f64" || n == "lerp_f32") {
            M.add_helper({n, ft({T, T, T}, {T}), {}, [=](Code& c) {
                // a + (b - a) * t, never fused
                c.local_get(0); c.local_get(1); c.local_get(0); c.op(sub); c.local_get(2); c.op(mul); c.op(add);
            }});
        } else if (n == "round_f64" || n == "round") {
            M.add_helper({n, ft({T}, {T}), {T}, [=](Code& c) {
                if (MUT(6) && !f32) { c.local_get(0); c.op(op::f64_nearest); return; }
                // C round(): halves away from zero. t = trunc(x); |x - t| >= 0.5 ? t + copysign(1, x) : t
                c.local_get(0); c.op(f32 ? op::f32_trunc : op::f64_trunc); c.local_set(1);
                c.local_get(0); c.local_get(1); c.op(sub); c.op(f32 ? op::f32_abs : op::f64_abs);
                if (f32) c.f32c(0.5f); else c.f64c(0.5);
                c.op(ge);
                c.op(op::if_); c.u8(T);
                c.local_get(1);
                if (f32) c.f32c(1.0f); else c.f64c(1.0);
                c.local_get(0); c.op(f32 ? op::f32_copysign : op::f64_copysign); c.op(add);
                c.else_(); c.local_get(1); c.end();
            }});
        } else if (n == "abs_i64") {
            M.add_helper({n, ft({I64}, {I64}), {}, [](Code& c) {
                c.i64c(0); c.local_get(0); c.op(op::i64_sub); c.local_get(0); c.local_get(0); c.i64c(0); c.op(op::i64_lt_s); c.op(op::select);
            }});
        } else if (n == "min_i64" || n == "max_i64") {
            const bool mn = n == "min_i64";
            M.add_helper({n, ft({I64, I64}, {I64}), {}, [=](Code& c) {
                c.local_get(0); c.local_get(1); c.local_get(0); c.local_get(1); c.op(mn ? op::i64_lt_s : op::i64_gt_s); c.op(op::select);
            }});
        } else if (n == "clamp_i64") {
            M.add_helper({n, ft({I64, I64, I64}, {I64}), {}, [](Code& c) {
                c.local_get(1);
                c.local_get(2); c.local_get(0); c.local_get(0); c.local_get(2); c.op(op::i64_gt_s); c.op(op::select);
                c.local_get(0); c.local_get(1); c.op(op::i64_lt_s); c.op(op::select);
            }});
        } else if (n == "sign_i64") {
            M.add_helper({n, ft({I64}, {I64}), {}, [](Code& c) {
                c.local_get(0); c.i64c(0); c.op(op::i64_gt_s); c.op(op::i64_extend_i32_u);
                c.local_get(0); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i64_extend_i32_u); c.op(op::i64_sub);
            }});
        }
    }

    // ----- audio natives -----
    void ctx_getter(const std::string& n, int32_t off, uint8_t rt) {
        M.add_helper({n, ft({I64}, {rt}), {}, [=](Code& c) {
            c.local_get(0); c.op(op::i64_eqz);
            c.op(op::if_); c.u8(rt);
            if (rt == I64) c.i64c(0); else c.f64c(0.0);
            c.else_(); addr(c, 0); c.mem(rt == I64 ? op::i64_load : op::f64_load, 3, uint32_t(off)); c.end();
        }});
    }
    // sample load: (ctx, ch, idx) -> f32 | f64 over the input table (or the sidechain table)
    void load_sample(const std::string& n, bool f64, int32_t chan_count_off, int32_t table_off) {
        const uint8_t T = f64 ? F64 : F32;
        M.add_helper({n, ft({I64, I64, I64}, {T}), {I64}, [=](Code& c) {
            c.op(op::block); c.u8(T);
            // bad = ctx == 0 | precision != P | ch < 0 | ch >= count | idx < 0 | idx >= block | table == 0
            c.local_get(0); c.op(op::i64_eqz);
            ctx_i64(c, 0, audio_abi::kSamplePrecision); c.i64c(f64 ? 64 : 32); c.op(op::i64_ne); c.op(op::i32_or);
            c.local_get(1); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
            c.local_get(1); ctx_i64(c, 0, chan_count_off); c.op(op::i64_ge_s); c.op(op::i32_or);
            c.local_get(2); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
            c.local_get(2); ctx_i64(c, 0, audio_abi::kBlockSize); c.op(op::i64_ge_s); c.op(op::i32_or);
            ctx_i64(c, 0, table_off); c.op(op::i64_eqz); c.op(op::i32_or);
            c.op(op::if_); c.u8(0x40); if (f64) c.f64c(0.0); else c.f32c(0.0f); c.br(1); c.end();
            // p = table[ch]; p == 0 ? 0 : p[idx]
            ctx_i64(c, 0, table_off); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add);
            c.op(op::i32_wrap_i64); c.mem(op::i64_load, 3, 0); c.local_tee(3);
            c.op(op::i64_eqz);
            c.op(op::if_); c.u8(0x40); if (f64) c.f64c(0.0); else c.f32c(0.0f); c.br(1); c.end();
            c.local_get(3); c.local_get(2); c.i64c(f64 ? 3 : 2); c.op(op::i64_shl); c.op(op::i64_add);
            c.op(op::i32_wrap_i64); c.mem(f64 ? op::f64_load : op::f32_load, f64 ? 3 : 2, 0);
            c.end();
        }});
    }
    void store_sample(const std::string& n, bool f64) {
        const uint8_t T = f64 ? F64 : F32;
        M.add_helper({n, ft({I64, I64, I64, T}, {}), {I64}, [=](Code& c) {
            c.op(op::block); c.u8(0x40);
            c.local_get(0); c.op(op::i64_eqz);
            ctx_i64(c, 0, audio_abi::kSamplePrecision); c.i64c(f64 ? 64 : 32); c.op(op::i64_ne); c.op(op::i32_or);
            c.local_get(1); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
            c.local_get(1); ctx_i64(c, 0, audio_abi::kNumOutputChannels); c.op(op::i64_ge_s); c.op(op::i32_or);
            c.local_get(2); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
            c.local_get(2); ctx_i64(c, 0, audio_abi::kBlockSize); c.op(op::i64_ge_s); c.op(op::i32_or);
            ctx_i64(c, 0, audio_abi::kOutputBufferPtr); c.op(op::i64_eqz); c.op(op::i32_or);
            c.br_if(0);
            ctx_i64(c, 0, audio_abi::kOutputBufferPtr); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add);
            c.op(op::i32_wrap_i64); c.mem(op::i64_load, 3, 0); c.local_tee(4);
            c.op(op::i64_eqz); c.br_if(0);
            c.local_get(4); c.local_get(2); c.i64c(f64 ? 3 : 2); c.op(op::i64_shl); c.op(op::i64_add);
            c.op(op::i32_wrap_i64); c.local_get(3); c.mem(f64 ? op::f64_store : op::f32_store, f64 ? 3 : 2, 0);
            c.end();
        }});
    }
    // an element of a host array: (ctx, index) -> field; array described by (count_off, ptr_off, elem_size, field_off)
    void array_field(const std::string& n, int32_t count_off, int32_t ptr_off, int32_t esize, int32_t foff, uint8_t kind) {
        // kind: 0 i64 field, 1 f32 field
        const uint8_t rt = kind == 0 ? I64 : F32;
        M.add_helper({n, ft({I64, I64}, {rt}), {}, [=](Code& c) {
            c.local_get(0); c.op(op::i64_eqz);
            c.local_get(1); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
            c.local_get(1); ctx_i64(c, 0, count_off); c.op(op::i64_ge_s); c.op(op::i32_or);
            ctx_i64(c, 0, ptr_off); c.op(op::i64_eqz); c.op(op::i32_or);
            c.op(op::if_); c.u8(rt); if (kind == 0) c.i64c(0); else c.f32c(0.0f);
            c.else_();
            ctx_i64(c, 0, ptr_off); c.local_get(1); c.i64c(esize); c.op(op::i64_mul); c.op(op::i64_add); c.op(op::i32_wrap_i64);
            c.mem(kind == 0 ? op::i64_load : op::f32_load, kind == 0 ? 3 : 2, uint32_t(foff));
            c.end();
        }});
    }

    bool audio_helper(const std::string& n) {
        using namespace audio_abi;
        if (n == "audio_get_sample_rate") ctx_getter(n, kSampleRate, I64);
        else if (n == "audio_get_block_size") ctx_getter(n, kBlockSize, I64);
        else if (n == "audio_get_num_input_channels") ctx_getter(n, kNumInputChannels, I64);
        else if (n == "audio_get_num_output_channels") ctx_getter(n, kNumOutputChannels, I64);
        else if (n == "audio_get_num_sidechain_channels") ctx_getter(n, kNumSidechainChannels, I64);
        else if (n == "audio_is_playing") {
            M.add_helper({n, ft({I64}, {I64}), {}, [](Code& c) {
                c.local_get(0); c.op(op::i64_eqz);
                c.op(op::if_); c.u8(I64); c.i64c(0);
                c.else_(); addr(c, 0); c.mem(op::i64_load, 3, uint32_t(kTransportPlaying)); c.i64c(0); c.op(op::i64_ne); c.op(op::i64_extend_i32_u); c.end();
            }});
        }
        else if (n == "audio_get_bpm") ctx_getter(n, kTransportBpm, F64);
        else if (n == "audio_get_ppq") ctx_getter(n, kTransportPpq, F64);
        else if (n == "audio_get_param_change_count") ctx_getter(n, kParameterChangeCount, I64);
        else if (n == "audio_get_event_count") ctx_getter(n, kEventCount, I64);
        else if (n == "audio_load_sample") load_sample(n, false, kNumInputChannels, kInputBufferPtr);
        else if (n == "audio_load_sample_f64") load_sample(n, true, kNumInputChannels, kInputBufferPtr);
        else if (n == "audio_load_sidechain") load_sample(n, false, kNumSidechainChannels, kSidechainBufferPtr);
        else if (n == "audio_load_sidechain_f64") load_sample(n, true, kNumSidechainChannels, kSidechainBufferPtr);
        else if (n == "audio_store_sample") store_sample(n, false);
        else if (n == "audio_store_sample_f64") store_sample(n, true);
        else if (n == "audio_get_parameter") {
            M.add_helper({n, ft({I64, I64}, {F32}), {}, [](Code& c) {
                c.local_get(0); c.op(op::i64_eqz);
                c.local_get(1); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                c.local_get(1); ctx_i64(c, 0, kParameterCount); c.op(op::i64_ge_s); c.op(op::i32_or);
                ctx_i64(c, 0, kParameterValuesPtr); c.op(op::i64_eqz); c.op(op::i32_or);
                c.op(op::if_); c.u8(F32); c.f32c(0.0f);
                c.else_();
                ctx_i64(c, 0, kParameterValuesPtr); c.local_get(1); c.i64c(2); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64);
                c.mem(op::f32_load, 2, 0);
                c.end();
            }});
        }
        else if (n == "audio_get_param_change_id") array_field(n, kParameterChangeCount, kParameterChangesPtr, kChangeSize, kChangeId, 0);
        else if (n == "audio_get_param_change_offset") array_field(n, kParameterChangeCount, kParameterChangesPtr, kChangeSize, kChangeOffset, 0);
        else if (n == "audio_get_param_change_value") array_field(n, kParameterChangeCount, kParameterChangesPtr, kChangeSize, kChangeValue, 1);
        else if (n == "audio_get_event_type") array_field(n, kEventCount, kEventsPtr, kEventSize, kEventType, 0);
        else if (n == "audio_get_event_channel") array_field(n, kEventCount, kEventsPtr, kEventSize, kEventChannel, 0);
        else if (n == "audio_get_event_note") array_field(n, kEventCount, kEventsPtr, kEventSize, kEventNote, 0);
        else if (n == "audio_get_event_velocity") array_field(n, kEventCount, kEventsPtr, kEventSize, kEventVelocity, 0);
        else if (n == "audio_get_event_offset") array_field(n, kEventCount, kEventsPtr, kEventSize, kEventOffset, 0);
        else if (n == "audio_add_event") {
            M.add_helper({n, ft({I64, I64, I64, I64, I64, I64}, {}), {I32}, [](Code& c) {
                // params: 0 ctx, 1 type, 2 channel, 3 note, 4 velocity, 5 offset; local 6 = the event's address
                c.op(op::block); c.u8(0x40);
                c.local_get(0); c.op(op::i64_eqz);
                ctx_i64(c, 0, kOutputEventsPtr); c.op(op::i64_eqz); c.op(op::i32_or);
                ctx_i64(c, 0, kOutputEventCount); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                ctx_i64(c, 0, kOutputEventCount); ctx_i64(c, 0, kOutputEventCapacity); c.op(op::i64_ge_s); c.op(op::i32_or);
                c.local_get(1); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);        // type < kNoteOn
                c.local_get(1); c.i64c(3); c.op(op::i64_gt_s); c.op(op::i32_or);        // type > kController
                c.local_get(2); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                c.local_get(2); c.i64c(15); c.op(op::i64_gt_s); c.op(op::i32_or);
                c.local_get(3); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                c.local_get(3); c.i64c(127); c.op(op::i64_gt_s); c.op(op::i32_or);
                c.local_get(4); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                c.local_get(4); c.i64c(127); c.op(op::i64_gt_s); c.op(op::i32_or);
                c.local_get(5); c.i64c(0); c.op(op::i64_lt_s); c.op(op::i32_or);
                c.local_get(5); ctx_i64(c, 0, kBlockSize); c.op(op::i64_ge_s); c.op(op::i32_or);
                c.br_if(0);
                ctx_i64(c, 0, kOutputEventsPtr); ctx_i64(c, 0, kOutputEventCount); c.i64c(kEventSize); c.op(op::i64_mul); c.op(op::i64_add);
                c.op(op::i32_wrap_i64); c.local_set(6);
                for (int i = 0; i < 5; ++i) { c.local_get(6); c.local_get(uint32_t(i + 1)); c.mem(op::i64_store, 3, uint32_t(i * 8)); }
                addr(c, 0); ctx_i64(c, 0, kOutputEventCount); c.i64c(1); c.op(op::i64_add); c.mem(op::i64_store, 3, uint32_t(kOutputEventCount));
                c.end();
            }});
        }
        else if (n == "audio_state_buffer") {
            M.add_helper({n, ft({I64}, {I64}), {}, [](Code& c) {
                // len <= 0 || len > cap: descriptor = {0, 0}; return 0
                c.local_get(0); c.i64c(0); c.op(op::i64_le_s); c.local_get(0); c.i64c(kScratchCap); c.op(op::i64_gt_s); c.op(op::i32_or);
                c.op(op::if_); c.u8(I64);
                c.i32c(kDescAddr); c.i64c(0); c.mem(op::i64_store, 3, 0);
                c.i32c(kDescAddr); c.i64c(0); c.mem(op::i64_store, 3, 8);
                c.i64c(0);
                c.else_();
                c.i32c(kDescAddr); c.i64c(kScratchAddr); c.mem(op::i64_store, 3, 0);
                c.i32c(kDescAddr); c.local_get(0); c.mem(op::i64_store, 3, 8);
                c.i64c(kScratchAddr);
                c.end();
            }});
        }
        else if (n == "audio_state_commit") {
            M.add_helper({n, ft({}, {I64}), {}, [](Code& c) {
                c.i32c(kDescAddr); c.mem(op::i64_load, 3, 0); c.op(op::i64_eqz);
                c.i32c(kDescAddr); c.mem(op::i64_load, 3, 8); c.i64c(0); c.op(op::i64_le_s); c.op(op::i32_or);
                c.op(op::if_); c.u8(I64); c.i64c(0); c.else_(); c.i64c(kDescAddr); c.end();
            }});
        }
        else return false;
        return true;
    }

    // raw buffer natives (pure memory, valid in any profile): load_f32 etc.
    bool buffer_helper(const std::string& n) {
        if (n == "load_f32") M.add_helper({n, ft({I64, I64}, {F32}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(2); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.mem(op::f32_load, 2, 0); }});
        else if (n == "load_f64") M.add_helper({n, ft({I64, I64}, {F64}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.mem(op::f64_load, 3, 0); }});
        else if (n == "load_i32") M.add_helper({n, ft({I64, I64}, {I64}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(2); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.mem(op::i32_load, 2, 0); c.op(op::i64_extend_i32_s); }});
        else if (n == "load_i64") M.add_helper({n, ft({I64, I64}, {I64}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.mem(op::i64_load, 0, 0); }});
        else if (n == "store_f32") M.add_helper({n, ft({I64, I64, F32}, {}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(2); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.local_get(2); c.mem(op::f32_store, 2, 0); }});
        else if (n == "store_f64") M.add_helper({n, ft({I64, I64, F64}, {}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.local_get(2); c.mem(op::f64_store, 3, 0); }});
        else if (n == "store_i32") M.add_helper({n, ft({I64, I64, I64}, {}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(2); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.local_get(2); c.op(op::i32_wrap_i64); c.mem(op::i32_store, 2, 0); }});
        else if (n == "store_i64") M.add_helper({n, ft({I64, I64, I64}, {}), {}, [](Code& c) { c.local_get(0); c.local_get(1); c.i64c(3); c.op(op::i64_shl); c.op(op::i64_add); c.op(op::i32_wrap_i64); c.local_get(2); c.mem(op::i64_store, 0, 0); }});
        else return false;
        return true;
    }
};

// Native classification: inline opcode, module helper, import, or unsupported.
const NativeInfo& classify_native(Module& M, const std::string& name, const char* fn, uint32_t line) {
    auto it = M.natives.find(name);
    if (it != M.natives.end()) return it->second;
    NativeInfo ni;
    ni.name = name;
    const NativeSig* sig = nullptr;
    if (M.ctx.natives) {
        auto s = M.ctx.natives->find(name);
        if (s != M.ctx.natives->end()) sig = &s->second;
    }
    if (!sig) {
        ni.why = "native '" + name + "' is not registered";
        return M.natives.emplace(name, std::move(ni)).first->second;
    }
    std::string why;
    ni.ft = sig_type(*sig, why, M.imp);
    if (!why.empty()) {
        ni.why = "native '" + name + "' has no wasm form: " + why;
        return M.natives.emplace(name, std::move(ni)).first->second;
    }
    static const std::map<std::string, uint8_t> inl = {
        {"sqrt_f64", op::f64_sqrt}, {"floor_f64", op::f64_floor}, {"ceil_f64", op::f64_ceil}, {"abs_f64", op::f64_abs}, {"trunc_f64", op::f64_trunc},
        {"sqrt", op::f32_sqrt}, {"floor", op::f32_floor}, {"ceil", op::f32_ceil}, {"abs", op::f32_abs}};
    static const std::set<std::string> math_helpers = {"min_f64", "max_f64", "clamp_f64", "lerp_f64", "round_f64", "min_f32", "max_f32",
                                                       "clamp_f32", "lerp_f32", "round", "abs_i64", "min_i64", "max_i64", "clamp_i64", "sign_i64"};
    static const std::set<std::string> imports_ok = {"sin", "cos", "tan", "atan", "atan2", "exp", "log", "pow", "fmod", "sin_f64", "cos_f64", "tan_f64",
                                                     "atan_f64", "atan2_f64", "exp_f64", "log_f64", "log2_f64", "log10_f64", "pow_f64", "fmod_f64",
                                                     "asin_f64", "acos_f64", "hypot_f64"};
    Gen g(M);
    if (auto i = inl.find(name); i != inl.end()) {
        ni.kind = NK::Inline; ni.opcode = i->second;
    } else if (math_helpers.count(name)) {
        g.math_helpers(name);
        ni.kind = NK::Helper; ni.index = M.helper_index[name];
    } else if (name.rfind("audio_", 0) == 0 || name == "load_f32" || name == "load_f64" || name == "load_i32" || name == "load_i64" ||
               name == "store_f32" || name == "store_f64" || name == "store_i32" || name == "store_i64") {
        bool ok = false;
        if (name.rfind("audio_", 0) == 0) {
            if (!M.audio) { ni.why = "native '" + name + "' needs the audio profile (it reads the host's AudioContext)"; }
            else ok = g.audio_helper(name);
        } else ok = g.buffer_helper(name);
        if (ok) { ni.kind = NK::Helper; ni.index = M.helper_index[name]; }
        else if (ni.why.empty()) ni.why = "native '" + name + "' has no wasm form";
    } else if (imports_ok.count(name)) {
        if (M.opt.allow_imports) ni.kind = NK::Import;
        else ni.why = "native '" + name + "' is a library function: its last bit differs between platforms, so it has no module form here";
    } else if (M.imp && (M.opt.import_all_natives ||
                         std::find(M.opt.importable_natives.begin(), M.opt.importable_natives.end(), name) != M.opt.importable_natives.end())) {
        ni.kind = NK::Import; ni.charges = true;   // a native of the host: it may spend budget
    } else {
        ni.why = "native '" + name + "' has no wasm form";
    }
    (void)fn; (void)line;
    return M.natives.emplace(name, std::move(ni)).first->second;
}

// ---------------------------------------------------------------------------------------------------------------------
// 3. one function
// ---------------------------------------------------------------------------------------------------------------------
struct CE { enum K { Block, Loop, If } k; uint32_t target; };

constexpr const char* kThrows = "the program throws: `throw` (and with it every `try`, and `defer` in a block that calls a function) has no WebAssembly form";

struct FnEmit {
    Module& M;
    const ThinFunction& f;
    uint32_t fn_pos = 0;
    std::string name;
    bool ok = true;
    uint32_t cur_line = 0;

    // classes
    uint32_t nv = 0;
    std::vector<uint8_t> vcls;
    std::vector<const Type*> vty;
    std::vector<uint8_t> vty_conflict;
    std::vector<uint8_t> zero_of;        // the vreg is only ever the constant 0: written to a frame slot it is also 0.0 (the start of a `let x: f32;`)
    std::vector<uint32_t> vloc;

    // frame slots
    struct Slot { int32_t off; VC cls; uint32_t local; uint32_t size; };
    std::map<int32_t, Slot> slots;
    bool mem_mode = false;
    uint32_t frame_R = 0;
    uint32_t fp_local = 0;

    // signature
    std::vector<VC> param_cls;
    std::vector<int32_t> param_off;
    std::vector<const Type*> param_ty;
    bool ret_void = true;
    VC ret_cls = C_NONE;
    FuncType ftype;

    // imported memory: aggregate locals live in a shadow frame at fp32, everything else in wasm locals
    struct Range { int32_t off, size; uint32_t pos; bool used; };
    std::vector<Range> ranges;
    uint32_t fp32 = 0;
    bool ret_pair = false;
    std::vector<uint32_t> param_agg;     // a struct passed by value: its size in bytes (the parameter is its address), else 0
    std::vector<uint8_t> pairv;          // the vreg is the first half of a slice's (pointer, length) pair

    // locals
    uint32_t n_params = 0, n_i64 = 0, n_f32 = 0, n_f64 = 0;
    uint32_t first_i64 = 0, first_f32 = 0, first_f64 = 0;
    uint32_t tmp_i64[4] = {}, tmp_f64[2] = {}, tmp_f32[2] = {};
    uint32_t tmp_i32 = 0;
    uint32_t n_i32 = 1;

    // control flow
    std::unordered_map<uint32_t, uint32_t> id_to_idx;
    std::vector<std::vector<uint32_t>> succ;
    std::vector<int32_t> rpo_num;
    std::vector<uint32_t> rpo;
    std::vector<int32_t> idom;
    std::vector<std::vector<uint32_t>> dom_children;
    std::vector<uint8_t> is_merge, is_loop_header;
    std::vector<CE> ctxs;
    Code code;
    bool elide_depth = false;

    FnEmit(Module& m, const ThinFunction& fn, uint32_t pos) : M(m), f(fn), fn_pos(pos), name(fn.report_name()) {}

    void refuse(uint32_t line, const std::string& what, const std::string& msg) { ok = false; M.refuse(name, line, what, msg); }

    // ----- analysis -----
    VC float_class(const ThinInstr& in) const {
        if (in.meta.type && in.meta.type->is_float()) return in.meta.type->prim == Prim::F32 ? C_F32 : C_F64;
        return in.meta.is_f32 ? C_F32 : C_F64;
    }

    // class defined by an instruction; C_NONE = defines nothing; 254 = depends on an unknown source
    uint8_t def_class(const ThinInstr& in) const {
        switch (in.op) {
        case ThinOp::ConstInt: case ThinOp::ConstBool: case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::Div: case ThinOp::Mod:
        case ThinOp::And: case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Neg: case ThinOp::Not:
        case ThinOp::BitNot: case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::IndexAddr: case ThinOp::FieldAddr:
            return C_I64;
        case ThinOp::ConstFloat: case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
            return float_class(in);
        case ThinOp::Move:
            return in.src1 < vcls.size() && vcls[in.src1] != C_NONE ? vcls[in.src1] : 254;
        case ThinOp::LoadFrame: case ThinOp::LoadGlobal: {
            VC c = class_of_type(in.meta.type);
            return c;
        }
        case ThinOp::Cast: return class_of_type(in.meta.type);
        case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule:
            return in.ret_type ? class_of_type(in.ret_type) : C_NONE;
        default: return C_NONE;
        }
    }
    const Type* def_type(const ThinInstr& in) const {
        switch (in.op) {
        case ThinOp::Not: case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr: return &type_bool();
        case ThinOp::IndexAddr: return &type_i64();
        case ThinOp::FieldAddr: return in.meta.type ? in.meta.type : &type_i64();
        case ThinOp::Move: return in.meta.type ? in.meta.type : (in.src1 < vty.size() ? vty[in.src1] : nullptr);
        case ThinOp::CallNative: case ThinOp::CallScript: return in.ret_type;
        case ThinOp::ConstFloat: case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
            return float_class(in) == C_F32 ? &type_f32() : &type_f64();
        default: return in.meta.type;
        }
    }

    void find_zeros() {
        zero_of.assign(nv, 0);
        std::vector<uint8_t> defined(nv, 0);
        for (const auto& b : f.blocks) for (const auto& in : b.instrs)
            for (VReg v : {in.dst, thin_defines_pair(in) ? in.dst + 1 : VReg(0)}) if (v != 0 && v < nv) {
                zero_of[v] = !defined[v] && in.op == ThinOp::ConstInt && in.imm.i == 0;
                defined[v] = 1;
            }
    }
    bool is_zero(VReg v) const { return v < zero_of.size() && zero_of[v]; }
    bool analyse_imp();
    bool emit_imp(const ThinInstr& in);
    Range* find_range(int32_t off) { for (auto& r : ranges) if (off >= r.off && off < r.off + r.size) return &r; return nullptr; }
    uint32_t range_pos(int32_t off) { Range* r = find_range(off); return r->pos + uint32_t(off - r->off); }
    void raddr(int32_t off) { code.local_get(fp32); code.i32c(int32_t(range_pos(off))); code.op(op::i32_add); }   // i32 address
    // A Move typed as a plain scalar copies one register, even when its source is the first half of a slice's (pointer, length) pair:
    // instcombine turns `ptr + 0` into such a Move, and treating it as a pair copy also wrote the vreg after the destination
    // (its length), which a hoisted constant definition of that vreg (licm) never repairs. Moves with no type or a slice type stay pair copies.
    static bool scalar_typed_move(const ThinInstr& in) { return in.meta.type && !in.meta.type->is_slice && !in.meta.type->is_lambda; }
    void pair_dst(const ThinInstr& in);
    void lit_addr(const ThinInstr& in);
    void emit_pair_arg(VReg v, uint32_t line) { get_i(v, line); get_i(MUT(21) ? v - 1 : v + 1, line); }   // the pointer, then the length: the next vreg

    bool analyse() {
        if (M.imp) return analyse_imp();
        if (f.non_serializable) { refuse(0, "non_serializable", "function is not serialisable IR (" + f.non_serializable_reason + ")"); return false; }
        if (f.blocks.empty()) { refuse(0, "empty", "function has no blocks"); return false; }
        if (f.frame.returns_struct_by_ptr) { refuse(0, "struct_return", "returns a struct by pointer"); return false; }
        // signature
        for (const auto& p : f.frame.params) {
            if (!p.ty) { refuse(0, "struct_return", "hidden struct-return parameter"); return false; }
            VC c = class_of_type(p.ty);
            if (c == C_NONE) { refuse(0, "aggregate_param", "parameter '" + p.name + "' has the aggregate type " + p.ty->to_string()); return false; }
            param_cls.push_back(c); param_off.push_back(p.off); param_ty.push_back(p.ty);
            ftype.params.push_back(valtype_of(c));
        }
        if (f.ret_type && !f.ret_type->is_void()) {
            ret_cls = class_of_type(f.ret_type);
            if (ret_cls == C_NONE) { refuse(0, "aggregate_return", "returns the aggregate type " + f.ret_type->to_string()); return false; }
            ret_void = false;
            ftype.results.push_back(valtype_of(ret_cls));
        }
        // vreg classes
        uint32_t maxv = 0;
        for (const auto& b : f.blocks) {
            for (const auto& in : b.instrs) {
                maxv = std::max({maxv, in.dst, in.src1, in.src2});
                for (VReg a : in.args) maxv = std::max(maxv, a);
            }
            maxv = std::max({maxv, b.term.cond, b.term.ret});
        }
        nv = maxv + 1;
        vcls.assign(nv, C_NONE); vty.assign(nv, nullptr); vty_conflict.assign(nv, 0);
        bool changed = true;
        for (int iter = 0; changed && iter < 64; ++iter) {
            changed = false;
            for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
                if (in.dst == 0) continue;
                uint8_t c = def_class(in);
                if (c == C_NONE) {
                    // void call with a destination: nothing defined
                    continue;
                }
                if (c == 254) continue;
                if (vcls[in.dst] == C_NONE) { vcls[in.dst] = c; changed = true; }
                else if (vcls[in.dst] != c) {
                    refuse(in.loc.line, "vreg_two_classes", "v" + std::to_string(in.dst) + " is defined with two value classes");
                    return false;
                }
                const Type* t = def_type(in);
                if (!vty_conflict[in.dst]) {
                    if (vty[in.dst] == nullptr && t) { vty[in.dst] = t; changed = true; }
                    else if (t && vty[in.dst] && norm_key(t) != norm_key(vty[in.dst])) { vty_conflict[in.dst] = 1; vty[in.dst] = nullptr; changed = true; }
                }
            }
        }
        // frame slots
        std::map<int32_t, std::set<uint8_t>> use_cls;
        std::set<int32_t> home_offs, zeroed;
        find_zeros();
        bool need_mem = false;
        for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
            switch (in.op) {
            case ThinOp::LoadFrame:
                if (in.src1 == 0) { VC c = class_of_type(in.meta.type); if (c == C_NONE) { refuse(in.loc.line, "aggregate_slot", "load of an aggregate frame slot"); return false; } use_cls[in.meta.frame_off].insert(c); }
                break;
            case ThinOp::StoreFrame:
                if (in.src2 == 0) {
                    if (in.meta.field_off != 0) { need_mem = true; break; }
                    if (is_zero(in.src1)) { zeroed.insert(in.meta.frame_off); break; }   // 0 fits whatever class the slot has
                    const Type* t = in.meta.type ? in.meta.type : (in.src1 < nv ? vty[in.src1] : nullptr);
                    VC c = C_I64;
                    if (in.src1 < nv && vcls[in.src1] != C_NONE && vcls[in.src1] != C_I64)
                        c = (t && t->is_float()) ? (t->prim == Prim::F32 ? C_F32 : C_F64) : VC(vcls[in.src1]);
                    use_cls[in.meta.frame_off].insert(c);
                }
                break;
            case ThinOp::IndexAddr:
                if (in.src1 == 0 && in.meta.base_kind != AbsFixup::GlobalsBase) need_mem = true;
                break;
            case ThinOp::FieldAddr: case ThinOp::ArrayLitInit: case ThinOp::StructLitInit: case ThinOp::CopyBytes: case ThinOp::MakeSlice:
            case ThinOp::StringDecrypt: case ThinOp::ConstStringRef:
                need_mem = true; break;
            default: break;
            }
            if (in.dst != 0 && in.meta.frame_off != 0 && vcls[in.dst] != C_NONE) home_offs.insert(in.meta.frame_off);
        }
        for (const auto& p : f.frame.params) { use_cls[p.off].insert(class_of_type(p.ty)); }
        for (int32_t off : zeroed) if (!use_cls.count(off)) use_cls[off].insert(C_I64);
        // a def home that aliases a variable slot must write through
        (void)home_offs;
        // consistency and overlap
        std::vector<std::pair<int32_t, uint32_t>> ranges;
        for (auto& kv : use_cls) {
            if (kv.second.size() > 1) need_mem = true;
            const VC c = VC(*kv.second.begin());
            ranges.push_back({kv.first, c == C_F32 ? 4u : 8u});
        }
        std::sort(ranges.begin(), ranges.end());
        for (size_t i = 1; i < ranges.size(); ++i)
            if (int64_t(ranges[i - 1].first) + ranges[i - 1].second > ranges[i].first) need_mem = true;
        mem_mode = need_mem;
        if (mem_mode) {
            int64_t fs = f.frame.frame_size;
            if (fs < 0 || fs > THIN_MAX_FRAME_BYTES) { refuse(0, "frame_size", "frame size out of range"); return false; }
            frame_R = uint32_t((fs + 15) & ~int64_t(15));
            if (frame_R > M.max_frame_R) M.max_frame_R = frame_R;
        }
        for (auto& kv : use_cls) {
            Slot s; s.off = kv.first; s.cls = VC(*kv.second.begin()); s.local = 0; s.size = s.cls == C_F32 ? 4 : 8;
            slots.emplace(kv.first, s);
        }
        return true;
    }

    void assign_locals() {
        n_params = uint32_t(param_cls.size());
        uint32_t c64 = 0, c32 = 0, cf64 = 0;
        std::vector<uint32_t> rel(nv, 0);
        for (uint32_t v = 1; v < nv; ++v) {
            if (vcls[v] == C_I64) rel[v] = c64++;
            else if (vcls[v] == C_F32) rel[v] = c32++;
            else if (vcls[v] == C_F64) rel[v] = cf64++;
        }
        std::map<int32_t, uint32_t> srel;
        if (!mem_mode) for (auto& kv : slots) srel[kv.first] = kv.second.cls == C_I64 ? c64++ : (kv.second.cls == C_F32 ? c32++ : cf64++);
        uint32_t fp_rel = 0;
        if (mem_mode) fp_rel = c64++;
        uint32_t t64[4], t32[2], tf64[2];
        for (int i = 0; i < 4; ++i) t64[i] = c64++;
        for (int i = 0; i < 2; ++i) { t32[i] = c32++; tf64[i] = cf64++; }
        n_i64 = c64; n_f32 = c32; n_f64 = cf64;
        first_i64 = n_params; first_f32 = first_i64 + n_i64; first_f64 = first_f32 + n_f32;
        tmp_i32 = first_f64 + n_f64;
        if (M.imp) { n_i32 = 2; fp32 = tmp_i32 + 1; }
        vloc.assign(nv, 0);
        for (uint32_t v = 1; v < nv; ++v) {
            if (vcls[v] == C_I64) vloc[v] = first_i64 + rel[v];
            else if (vcls[v] == C_F32) vloc[v] = first_f32 + rel[v];
            else if (vcls[v] == C_F64) vloc[v] = first_f64 + rel[v];
        }
        if (!mem_mode) for (auto& kv : slots) kv.second.local = (kv.second.cls == C_I64 ? first_i64 : (kv.second.cls == C_F32 ? first_f32 : first_f64)) + srel[kv.first];
        if (mem_mode) fp_local = first_i64 + fp_rel;
        for (int i = 0; i < 4; ++i) tmp_i64[i] = first_i64 + t64[i];
        for (int i = 0; i < 2; ++i) { tmp_f32[i] = first_f32 + t32[i]; tmp_f64[i] = first_f64 + tf64[i]; }
    }

    // ----- small emitters -----
    void norm(const Type* t) {
        if (!t) return;
        if (is_plain_bool(t)) { code.i64c(0xFF); code.op(op::i64_and); return; }
        if (!is_plain_int(t)) return;
        const int bits = int_bits(t);
        if (bits >= 64) return;
        if (t->is_uint()) { code.i64c(bits == 8 ? 0xFF : (bits == 16 ? 0xFFFF : 0xFFFFFFFFLL)); code.op(op::i64_and); }
        else code.op(bits == 8 ? op::i64_extend8_s : (bits == 16 ? op::i64_extend16_s : op::i64_extend32_s));
    }
    // normalise to `to` unless the value is already normalised the same way
    void norm_from(const Type* from, const Type* to, bool known) {
        if (known && norm_key(from) == norm_key(to)) return;
        norm(to);
    }
    bool known_ty(VReg v) const { return v < nv && vty[v] != nullptr && !vty_conflict[v]; }

    bool check_def(VReg v, uint32_t line, const char* what) {
        if (v == 0) return true;
        if (v >= nv || vcls[v] == C_NONE) { refuse(line, "undefined_vreg", std::string("read of undefined v") + std::to_string(v) + " (" + what + ")"); return false; }
        return true;
    }
    // push an int vreg (or 0)
    void get_i(VReg v, uint32_t line) {
        if (v == 0) { code.i64c(0); return; }
        if (!check_def(v, line, "int")) { code.i64c(0); return; }
        if (vcls[v] != C_I64) { refuse(line, "class_mismatch", "v" + std::to_string(v) + " is a float used as an integer"); code.i64c(0); return; }
        code.local_get(vloc[v]);
    }
    // push a float vreg converted to class `want`
    void get_f(VReg v, VC want, uint32_t line) {
        if (!check_def(v, line, "float") || v == 0) { if (want == C_F32) code.f32c(0); else code.f64c(0); return; }
        const VC have = VC(vcls[v]);
        if (have == C_I64) { refuse(line, "class_mismatch", "v" + std::to_string(v) + " is an integer used as a float"); if (want == C_F32) code.f32c(0); else code.f64c(0); return; }
        code.local_get(vloc[v]);
        convert_f(have, want);
    }
    void convert_f(VC have, VC want) {
        if (have == want) return;
        if (have == C_F64 && want == C_F32) code.op(op::f32_demote_f64);
        else if (have == C_F32 && want == C_F64) code.op(op::f64_promote_f32);
    }
    // store the value on the stack into dst (or drop); also write through to an aliased frame home
    void set_dst(const ThinInstr& in) {
        if (in.dst == 0) { code.op(op::drop); return; }
        code.local_set(vloc[in.dst]);
        if (in.meta.frame_off != 0 && in.op != ThinOp::LoadFrame && !MUT(11)) {
            auto it = slots.find(in.meta.frame_off);
            if (it != slots.end()) {
                // the vreg's home is also a variable slot: keep both in step
                VC c = VC(vcls[in.dst]);
                if (c == it->second.cls) { code.local_get(vloc[in.dst]); slot_set_from_stack(it->second); }
            }
        }
    }
    // frame addressing (memory mode)
    void frame_addr(int32_t off) {
        code.local_get(fp_local); code.i64c(int64_t(frame_R) + off); code.op(op::i64_add); code.op(op::i32_wrap_i64);
    }
    void slot_get(const Slot& s) {
        if (!mem_mode) { code.local_get(s.local); return; }
        frame_addr(s.off);
        code.mem(s.cls == C_I64 ? op::i64_load : (s.cls == C_F32 ? op::f32_load : op::f64_load), s.cls == C_F32 ? 2 : 3, 0);
    }
    // value on stack -> slot
    void slot_set_from_stack(const Slot& s) {
        if (!mem_mode) { code.local_set(s.local); return; }
        const uint32_t t = s.cls == C_I64 ? tmp_i64[3] : (s.cls == C_F32 ? tmp_f32[1] : tmp_f64[1]);
        code.local_set(t);
        frame_addr(s.off); code.local_get(t);
        code.mem(s.cls == C_I64 ? op::i64_store : (s.cls == C_F32 ? op::f32_store : op::f64_store), s.cls == C_F32 ? 2 : 3, 0);
    }
    const Slot* find_slot(int32_t off, uint32_t line) {
        auto it = slots.find(off);
        if (it == slots.end()) { refuse(line, "missing_slot", "frame slot " + std::to_string(off) + " not analysed"); return nullptr; }
        return &it->second;
    }

    void trap_call(uint32_t site) {   // operands already pushed: (a, b) as i64
        // stack: i64 a, i64 b -> call $trap(site, a, b)
        code.local_set(tmp_i64[1]); code.local_set(tmp_i64[0]);
        code.i32c(int32_t(site)); code.local_get(tmp_i64[0]); code.local_get(tmp_i64[1]); code.call(M.trap_helper);
    }
    void trap_plain(uint32_t site) {
        code.i32c(int32_t(site)); code.i64c(0); code.i64c(0); code.call(M.trap_helper);
    }
    uint32_t site_for(const ThinInstr& in, TrapReason r, const char* detail, bool ops) {
        uint32_t line = in.loc.line, col = in.loc.col;
        if (MUT(10)) { line = cur_line_prev; col = cur_col_prev; }
        return M.add_site(uint8_t(r), detail, name, Loc{line, col}, ops);
    }
    uint32_t cur_line_prev = 0, cur_col_prev = 0;

    // ----- control flow analysis -----
    bool build_cfg() {
        const uint32_t n = uint32_t(f.blocks.size());
        for (uint32_t i = 0; i < n; ++i) id_to_idx[f.blocks[i].id] = i;
        succ.assign(n, {});
        for (uint32_t i = 0; i < n; ++i) {
            const ThinTerm& t = f.blocks[i].term;
            auto add = [&](uint32_t target) -> bool {
                auto it = id_to_idx.find(target);
                if (it == id_to_idx.end()) { refuse(0, "bad_target", "branch to unknown block " + std::to_string(target)); return false; }
                succ[i].push_back(it->second);
                return true;
            };
            if (t.kind == TermKind::Jmp) { if (!add(t.target)) return false; }
            else if (t.kind == TermKind::Branch) {
                if (!add(t.target)) return false;
                if (t.false_target != t.target && !add(t.false_target)) return false;
            } else if (t.kind == TermKind::None) { refuse(0, "no_terminator", "block without a terminator"); return false; }
        }
        // reverse postorder by iterative DFS
        std::vector<uint8_t> state(n, 0);
        std::vector<uint32_t> post;
        std::vector<std::pair<uint32_t, uint32_t>> st;
        st.push_back({0, 0}); state[0] = 1;
        while (!st.empty()) {
            auto& [b, k] = st.back();
            if (k < succ[b].size()) {
                uint32_t s = succ[b][k++];
                if (!state[s]) { state[s] = 1; st.push_back({s, 0}); }
            } else { post.push_back(b); state[b] = 2; st.pop_back(); }
        }
        rpo.assign(post.rbegin(), post.rend());
        rpo_num.assign(n, -1);
        for (uint32_t i = 0; i < rpo.size(); ++i) rpo_num[rpo[i]] = int32_t(i);
        // dominators (Cooper, Harvey, Kennedy)
        idom.assign(n, -1);
        idom[0] = 0;
        std::vector<std::vector<uint32_t>> preds(n);
        for (uint32_t b : rpo) for (uint32_t s : succ[b]) preds[s].push_back(b);
        auto intersect = [&](uint32_t a, uint32_t b) {
            while (a != b) {
                while (rpo_num[a] > rpo_num[b]) a = uint32_t(idom[a]);
                while (rpo_num[b] > rpo_num[a]) b = uint32_t(idom[b]);
            }
            return a;
        };
        bool ch = true;
        while (ch) {
            ch = false;
            for (uint32_t b : rpo) {
                if (b == 0) continue;
                int32_t nd = -1;
                for (uint32_t p : preds[b]) {
                    if (idom[p] < 0) continue;
                    nd = nd < 0 ? int32_t(p) : int32_t(intersect(p, uint32_t(nd)));
                }
                if (nd != idom[b]) { idom[b] = nd; ch = true; }
            }
        }
        auto dominates = [&](uint32_t a, uint32_t b) {
            for (;;) { if (a == b) return true; if (b == 0) return false; b = uint32_t(idom[b]); }
        };
        is_merge.assign(n, 0); is_loop_header.assign(n, 0);
        std::vector<uint32_t> fwd_in(n, 0);
        for (uint32_t b : rpo) for (uint32_t s : succ[b]) {
            if (rpo_num[s] <= rpo_num[b]) {
                if (!dominates(s, b)) { refuse(0, "irreducible", "irreducible control flow"); return false; }
                is_loop_header[s] = 1;
            } else fwd_in[s]++;
        }
        for (uint32_t b : rpo) is_merge[b] = fwd_in[b] >= 2;
        dom_children.assign(n, {});
        for (uint32_t b : rpo) if (b != 0) dom_children[uint32_t(idom[b])].push_back(b);
        for (auto& v : dom_children) std::sort(v.begin(), v.end(), [&](uint32_t a, uint32_t b) { return rpo_num[a] < rpo_num[b]; });
        return true;
    }

    uint32_t label_of(CE::K k, uint32_t target) {
        for (size_t i = ctxs.size(); i-- > 0;) {
            if (ctxs[i].k == k && ctxs[i].target == target) {
                uint32_t d = uint32_t(ctxs.size() - 1 - i);
                if (MUT(8) && k == CE::Block && d > 0) d -= 1;   // a br one level too shallow
                return d;
            }
        }
        refuse(0, "label", "internal: no label for block " + std::to_string(target));
        return 0;
    }

    void do_branch(uint32_t x, uint32_t t) {
        if (rpo_num[t] <= rpo_num[x]) code.br(label_of(CE::Loop, t));
        else if (is_merge[t]) code.br(label_of(CE::Block, t));
        else do_tree(t);
    }
    void do_tree(uint32_t x) {
        std::vector<uint32_t> ys;
        for (uint32_t c : dom_children[x]) if (is_merge[c]) ys.push_back(c);
        if (is_loop_header[x]) {
            code.loop_void(); ctxs.push_back({CE::Loop, x});
            node_within(x, ys);
            ctxs.pop_back(); code.end();
        } else node_within(x, ys);
    }
    void node_within(uint32_t x, std::vector<uint32_t> ys) {
        if (ys.empty()) { emit_block(x); return; }
        const uint32_t y = ys.back(); ys.pop_back();
        code.block_void(); ctxs.push_back({CE::Block, y});
        node_within(x, ys);
        ctxs.pop_back(); code.end();
        do_tree(y);
    }

    // ----- block and terminator -----
    void emit_return_value(const ThinTerm& t) {
        if (ret_void) { /* nothing */ }
        else if (ret_pair) { if (t.ret == 0) { code.i64c(0); code.i64c(0); } else emit_pair_arg(t.ret, 0); }
        else if (t.ret == 0) { if (ret_cls == C_I64) code.i64c(0); else if (ret_cls == C_F32) code.f32c(0); else code.f64c(0); }
        else if (ret_cls == C_I64) { get_i(t.ret, 0); norm(f.ret_type); }
        else get_f(t.ret, ret_cls, 0);
        if (M.imp) {
            if (frame_R && !MUT(18)) { code.local_get(fp32); code.i32c(int32_t(frame_R)); code.op(op::i32_add); code.global_set(Module::G_SP); }
        } else if (mem_mode) { code.local_get(fp_local); code.i64c(frame_R); code.op(op::i64_add); code.op(op::i32_wrap_i64); code.global_set(Module::G_SP); }
        code.op(op::return_);
    }
    void emit_block(uint32_t bi) {
        const ThinBlock& b = f.blocks[bi];
        for (const ThinInstr& in : b.instrs) {
            emit_instr(in);
            cur_line_prev = in.loc.line; cur_col_prev = in.loc.col;
        }
        const ThinTerm& t = b.term;
        switch (t.kind) {
        case TermKind::Return: emit_return_value(t); break;
        case TermKind::Trap: {
            uint32_t site = M.add_site(t.trap_reason, t.trap_text ? trap_text_of(t.trap_text) : (t.trap_reason == uint8_t(TrapReason::MissingReturn) ? trap_term_detail(t.trap_reason, name) : std::string("trap terminator")), name, t.loc.line != 0 ? t.loc : Loc{cur_line_prev, cur_col_prev}, false);
            trap_plain(site); code.op(op::unreachable);
            break;
        }
        case TermKind::Jmp: do_branch(bi, succ[bi][0]); break;
        case TermKind::Branch: {
            if (succ[bi].size() == 1) { do_branch(bi, succ[bi][0]); break; }
            get_i(t.cond, 0); code.i64c(0); code.op(op::i64_ne);
            code.if_void(); ctxs.push_back({CE::If, 0});
            do_branch(bi, succ[bi][0]);
            code.else_();
            do_branch(bi, succ[bi][1]);
            ctxs.pop_back(); code.end();
            break;
        }
        case TermKind::None: break;
        }
    }

    // ----- instructions -----
    void emit_instr(const ThinInstr& in);
    void emit_binop_int(const ThinInstr& in);
    void emit_divmod(const ThinInstr& in);
    void emit_cmp(const ThinInstr& in);
    void emit_cast(const ThinInstr& in);
    void emit_call_script(const ThinInstr& in);
    void emit_call_imp(const ThinInstr& in, uint32_t callee_idx);
    void emit_call_indirect(const ThinInstr& in);
    void emit_call_native(const ThinInstr& in);
    void emit_mem_load(const ThinInstr& in);
    void emit_mem_store(const ThinInstr& in, bool store_addr);
    void emit_budget(int64_t cost, const ThinInstr* in, const char* detail);
    void depth_leave();

    // ----- the function -----
    bool emit(Code& out_body, std::vector<uint8_t>& locals_decl) {
        if (!analyse()) return false;
        if (!build_cfg()) return false;
        assign_locals();
        // does any call graph cycle matter? decided by the module (elide_depth)
        elide_depth = M.elide_depth;
        // prologue
        if (mem_mode) {
            // compare before subtracting: sp - frame_R must not wrap past zero (sp >= stack_limit always holds)
            code.global_get(Module::G_SP); code.i32c(int32_t(M.stack_limit)); code.op(op::i32_sub); code.i32c(int32_t(frame_R)); code.op(op::i32_lt_u);
            code.if_void();
            { uint32_t site = M.add_site(uint8_t(TrapReason::StackOverflow), "stack overflow: call depth exceeded", name, Loc{0, 0}, false); trap_plain(site); }
            code.end();
            code.global_get(Module::G_SP); code.i32c(int32_t(frame_R)); code.op(op::i32_sub); code.op(op::i64_extend_i32_u); code.local_set(fp_local);
            code.local_get(fp_local); code.op(op::i32_wrap_i64); code.global_set(Module::G_SP);
            code.local_get(fp_local); code.op(op::i32_wrap_i64); code.i32c(0); code.i32c(int32_t(frame_R)); code.fc(kMemFill); code.u8(0);
        }
        if (M.imp && frame_R) {
            // compare before subtracting: sp - frame_R must not wrap past zero (sp >= stack_limit always holds)
            code.global_get(Module::G_SP); code.i32c(int32_t(M.stack_limit)); code.op(op::i32_sub); code.i32c(int32_t(frame_R)); code.op(op::i32_lt_u);
            code.if_void();
            { uint32_t site = M.add_site(uint8_t(TrapReason::StackOverflow), "stack overflow: call depth exceeded", name, Loc{0, 0}, false); trap_plain(site); }
            code.end();
            code.global_get(Module::G_SP); code.i32c(int32_t(frame_R)); code.op(op::i32_sub); code.local_tee(fp32); code.global_set(Module::G_SP);
            if (!MUT(19)) { code.local_get(fp32); code.i32c(0); code.i32c(int32_t(frame_R)); code.fc(kMemFill); code.u8(0); }
        }
        if (M.g_handlers != UINT32_MAX && !MUT(26)) {   // called by the host: no handler is open, whatever a call before this one left
            code.global_get(Module::G_DEPTH); code.op(op::i32_eqz); code.if_void(); code.i32c(0); code.global_set(M.g_handlers); code.end();
        }
        for (size_t i = 0; i < param_cls.size(); ++i) {
            if (M.imp && param_agg[i]) {   // a struct by value: the callee copies it, as the interpreter does
                if (!MUT(20)) { raddr(param_off[i]); code.local_get(uint32_t(i)); code.op(op::i32_wrap_i64); code.i32c(int32_t(param_agg[i])); code.fc(kMemCopy); code.u8(0); code.u8(0); }
                continue;
            }
            const Slot* s = find_slot(param_off[i], 0);
            if (!s) continue;
            code.local_get(uint32_t(i));
            slot_set_from_stack(*s);
        }
        if (M.ctx.emit_budget_checks) {
            bool explicit_check = false;
            for (const auto& in : f.blocks[0].instrs) if (in.op == ThinOp::BudgetCheck) { explicit_check = true; break; }
            if (!explicit_check) {
                int64_t cost = 0;
                for (const auto& b : f.blocks) cost += int64_t(b.instrs.size()) + 1;
                emit_budget(cost, nullptr, "budget exceeded at function entry");
            }
        }
        do_tree(0);
        code.op(op::unreachable);
        code.end();
        if (!ok) return false;
        out_body = std::move(code);
        // locals declaration: i64 group, f32 group, f64 group, i32 group
        std::vector<std::pair<uint32_t, uint8_t>> groups;
        if (n_i64) groups.push_back({n_i64, I64});
        if (n_f32) groups.push_back({n_f32, F32});
        if (n_f64) groups.push_back({n_f64, F64});
        groups.push_back({n_i32, I32});
        put_uleb(locals_decl, groups.size());
        for (auto& g : groups) { put_uleb(locals_decl, g.first); put_u8(locals_decl, g.second); }
        return true;
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// imported memory (WasmEmitOptions::Memory::Imported): the cart and test hosts. Aggregate locals live in a shadow frame in
// the host's memory, every other frame slot is a wasm local, a slice is two i64 locals (pointer, length), natives are
// imports named ember.<name>. Anything the analysis cannot place is a named refusal, never a guess.
// ---------------------------------------------------------------------------------------------------------------------
bool FnEmit::analyse_imp() {
    if (f.non_serializable) { refuse(0, "non_serializable", "function is not serialisable IR (" + f.non_serializable_reason + ")"); return false; }
    if (f.blocks.empty()) { refuse(0, "empty", "function has no blocks"); return false; }
    auto addp = [&](VC c, int32_t off, const Type* t, uint32_t agg) {
        param_cls.push_back(c); param_off.push_back(off); param_ty.push_back(t); param_agg.push_back(agg); ftype.params.push_back(valtype_of(c));
    };
    for (const auto& p : f.frame.params) {
        if (!p.ty) { addp(C_I64, f.frame.struct_ret_ptr_offset, &type_i64(), 0); continue; }   // the hidden struct-return pointer
        if (p.ty->is_lambda) { refuse(0, "lambda", "parameter '" + p.name + "' is a lambda"); return false; }
        if (p.ty->is_slice) { addp(C_I64, p.off, &type_i64(), 0); addp(C_I64, p.off + 8, &type_i64(), 0); continue; }
        if (is_aggregate(p.ty)) {
            const size_t sz = global_value_bytes(p.ty, M.ctx.structs);
            if (sz == 0) { refuse(0, "aggregate_param", "parameter '" + p.name + "' has the aggregate type " + p.ty->to_string()); return false; }
            addp(C_I64, p.off, &type_i64(), uint32_t(sz)); continue;   // passed as the address of the caller's bytes
        }
        addp(class_of_type(p.ty), p.off, p.ty, 0);
    }
    if (f.ret_type && !f.ret_type->is_void() && !f.frame.returns_struct_by_ptr) {
        if (f.ret_type->is_slice) { ret_pair = true; ret_void = false; ftype.results = {I64, I64}; }
        else {
            ret_cls = class_of_type(f.ret_type);
            if (ret_cls == C_NONE) { refuse(0, "aggregate_return", "returns the aggregate type " + f.ret_type->to_string()); return false; }
            ret_void = false; ftype.results.push_back(valtype_of(ret_cls));
        }
    }
    uint32_t maxv = 0;
    for (const auto& b : f.blocks) {
        for (const auto& in : b.instrs) {
            maxv = std::max({maxv, in.dst + (thin_defines_pair(in) ? 1u : 0u), in.src1, in.src2});
            for (VReg a : in.args) maxv = std::max(maxv, a + 1);
        }
        maxv = std::max({maxv, b.term.cond, b.term.ret + (ret_pair ? 1u : 0u)});
    }
    nv = maxv + 2;
    vcls.assign(nv, C_NONE); vty.assign(nv, nullptr); vty_conflict.assign(nv, 0); pairv.assign(nv, 0);
    bool changed = true;
    for (int iter = 0; changed && iter < 64; ++iter) {
        changed = false;
        for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
            if (in.dst == 0 || in.op == ThinOp::CopyBytes) continue;
            const bool pair = thin_defines_pair(in) || (in.op == ThinOp::Move && in.src1 < nv && pairv[in.src1] && !scalar_typed_move(in));
            if (pair) {
                if (in.meta.type && in.meta.type->is_lambda) { refuse(in.loc.line, "lambda", "a lambda value"); return false; }
                if (!pairv[in.dst]) { pairv[in.dst] = 1; changed = true; }
                for (VReg v : {in.dst, in.dst + 1}) {
                    if (vcls[v] == C_NONE) { vcls[v] = C_I64; changed = true; }
                    else if (vcls[v] != C_I64) { refuse(in.loc.line, "vreg_two_classes", "v" + std::to_string(v) + " is defined with two value classes"); return false; }
                }
                continue;
            }
            const uint8_t c = def_class(in);
            if (c == C_NONE || c == 254) continue;
            if (vcls[in.dst] == C_NONE) { vcls[in.dst] = c; changed = true; }
            else if (vcls[in.dst] != c) { refuse(in.loc.line, "vreg_two_classes", "v" + std::to_string(in.dst) + " is defined with two value classes"); return false; }
            const Type* t = def_type(in);
            if (!vty_conflict[in.dst]) {
                if (vty[in.dst] == nullptr && t) { vty[in.dst] = t; changed = true; }
                else if (t && vty[in.dst] && norm_key(t) != norm_key(vty[in.dst])) { vty_conflict[in.dst] = 1; vty[in.dst] = nullptr; changed = true; }
            }
        }
    }
    if (f.frame.frame_size < 0 || f.frame.frame_size > THIN_MAX_FRAME_BYTES) { refuse(0, "frame_size", "frame size out of range"); return false; }
    for (const auto& e : f.frame.agg_exts) ranges.push_back({e.off, e.size, 0, false});
    std::map<int32_t, std::set<uint8_t>> use_cls;
    std::set<int32_t> zeroed;
    find_zeros();
    auto touch = [&](int32_t off) { if (Range* r = find_range(off)) { r->used = true; return true; } return false; };
    auto slot_use = [&](int32_t off, VC c) { use_cls[off].insert(c); };
    for (const auto& b : f.blocks) for (const auto& in : b.instrs) {
        const Type* t = in.meta.type;
        const bool pair = t && t->is_slice;
        switch (in.op) {
        case ThinOp::LoadFrame:
            if (in.src1 != 0 || touch(in.meta.frame_off)) break;
            if (pair) { slot_use(in.meta.frame_off, C_I64); slot_use(in.meta.frame_off + 8, C_I64); break; }
            { VC c = class_of_type(t); if (c == C_NONE) { refuse(in.loc.line, "aggregate_slot", "load of an aggregate frame slot"); return false; } slot_use(in.meta.frame_off, c); }
            break;
        case ThinOp::StoreFrame:
            if (in.src2 != 0 || touch(in.meta.frame_off)) break;
            if (in.meta.field_off != 0) { refuse(in.loc.line, "field_store", "a field store outside every aggregate local"); return false; }
            if (pair) { slot_use(in.meta.frame_off, C_I64); slot_use(in.meta.frame_off + 8, C_I64); break; }
            if (is_zero(in.src1)) { zeroed.insert(in.meta.frame_off); break; }   // 0 fits whatever class the slot has
            {
                const Type* ty = t ? t : (in.src1 < nv ? vty[in.src1] : nullptr);
                VC c = C_I64;
                if (in.src1 < nv && vcls[in.src1] != C_NONE && vcls[in.src1] != C_I64)
                    c = (ty && ty->is_float()) ? (ty->prim == Prim::F32 ? C_F32 : C_F64) : VC(vcls[in.src1]);
                slot_use(in.meta.frame_off, c);
            }
            break;
        case ThinOp::IndexAddr: if (in.src1 == 0 && in.meta.base_kind != AbsFixup::GlobalsBase) touch(in.meta.frame_off); break;
        case ThinOp::MakeSlice: if (in.meta.base_kind != AbsFixup::GlobalsBase) touch(in.meta.frame_off); break;
        case ThinOp::FieldAddr: case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: touch(in.meta.frame_off + in.meta.field_off); break;
        case ThinOp::StringDecrypt: if (M.lit_copy[fn_pos] && in.meta.len > 0) touch(in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off); break;
        case ThinOp::CopyBytes: touch(in.meta.frame_off); touch(in.meta.field_off); break;
        case ThinOp::CallScript: case ThinOp::CallIndirect: for (int32_t o : in.arg_frame_offs) if (o != -1) touch(o); break;
        default: break;
        }
    }
    for (size_t i = 0; i < param_cls.size(); ++i) {
        if (param_agg[i]) { if (!touch(param_off[i])) { refuse(0, "aggregate_param", "a struct parameter outside every aggregate local"); return false; } }
        else slot_use(param_off[i], param_cls[i]);
    }
    for (int32_t off : zeroed) if (!use_cls.count(off)) slot_use(off, C_I64);
    // scalar slots: one local each; a slot with two classes, or two slots that overlap, cannot be a pair of locals
    int64_t prev_end = INT64_MIN;
    for (auto& kv : use_cls) {
        const VC c = VC(*kv.second.begin());
        if (kv.second.size() > 1 || kv.first < prev_end) { refuse(0, "slot_overlap", "overlapping frame slots at offset " + std::to_string(kv.first)); return false; }
        prev_end = int64_t(kv.first) + (c == C_F32 ? 4 : 8);
        Slot s; s.off = kv.first; s.cls = c; s.local = 0; s.size = c == C_F32 ? 4 : 8;
        slots.emplace(kv.first, s);
    }
    // the shadow frame: only the aggregates that are used, 16-byte aligned, with 8 spare bytes (the interpreter reads and writes 8 at a slot)
    uint32_t pos = 0;
    for (auto& r : ranges) if (r.used) { if (r.size < 0) { refuse(0, "agg_ext", "bad aggregate extent"); return false; } r.pos = pos; pos += MUT(17) ? uint32_t(r.size) - 8 : (uint32_t(r.size) + 8 + 15) & ~15u; }
    frame_R = pos;
    if (frame_R > M.max_frame_R) M.max_frame_R = frame_R;
    return true;
}

void FnEmit::pair_dst(const ThinInstr& in) {   // stack: i64 pointer, i64 length
    if (in.dst == 0) { code.op(op::drop); code.op(op::drop); return; }
    code.local_set(vloc[in.dst + 1]); code.local_set(vloc[in.dst]);
    if (in.meta.frame_off != 0 && in.op != ThinOp::LoadFrame && in.op != ThinOp::MakeSlice) {   // the vreg's home is also a slot pair: keep both in step
        auto a = slots.find(in.meta.frame_off), b = slots.find(in.meta.frame_off + 8);
        if (a != slots.end() && a->second.cls == C_I64) { code.local_get(vloc[in.dst]); code.local_set(a->second.local); }
        if (b != slots.end() && b->second.cls == C_I64) { code.local_get(vloc[in.dst + 1]); code.local_set(b->second.local); }
    }
}

// The pointer and length of a string literal. Where it lies, unless this function may write through a byte slice: then a copy in the frame.
void FnEmit::lit_addr(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    if (in.op == ThinOp::StringDecrypt && uint8_t(in.imm.i) != 0) { refuse(line, "str_key", "an encrypted string literal"); return; }
    if (in.meta.len < 0 || uint64_t(in.meta.addend) + uint64_t(in.meta.len) > f.rodata.size()) { refuse(line, "lit_range", "string literal outside rodata"); return; }
    const uint32_t src = (M.opt.embed_data ? M.rod_pos[fn_pos] : uint32_t(reinterpret_cast<uintptr_t>(f.rodata.data()))) + in.meta.addend;
    if (in.op != ThinOp::ConstStringRef && M.lit_copy[fn_pos] && in.meta.len > 0 && !MUT(15)) {
        const int32_t off = in.meta.data_temp_off != 0 ? in.meta.data_temp_off : in.meta.frame_off;
        Range* r = find_range(off);
        if (!r || off + in.meta.len > r->off + r->size) { refuse(line, "lit_buffer", "no frame buffer for a string literal that may be written"); return; }
        raddr(off); code.i32c(int32_t(src)); code.i32c(in.meta.len); code.fc(kMemCopy); code.u8(0); code.u8(0);
        raddr(off); code.op(op::i64_extend_i32_u); code.i64c(in.meta.len);
    } else { code.i64c(int64_t(src)); code.i64c(in.meta.len); }
    pair_dst(in);
}

bool FnEmit::emit_imp(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const Type* t = in.meta.type;
    const bool pair = t && t->is_slice;
    if (t && t->is_lambda && (in.op == ThinOp::LoadFrame || in.op == ThinOp::StoreFrame || in.op == ThinOp::StoreAddr || in.op == ThinOp::Move ||
                              in.op == ThinOp::LoadGlobal || in.op == ThinOp::StoreGlobal)) { refuse(line, "lambda", "a lambda value"); return true; }
    // the second word of a slice behind an address (the control of tools/fuzz's feature "far": a generator that counted it in the wrong unit at a large offset)
    auto second = [&](int32_t disp) { (void)disp; return uint32_t(MUT(27) && (disp > 255 || disp < -256) ? 64 : 8); };
    auto store_pair_at = [&](VReg v, bool via_tmp, uint32_t disp, uint32_t word2 = 8) {   // address: fp32 (frame) or tmp_i32 (computed)
        if (!check_def(v, line, "slice store") || !check_def(v + 1, line, "slice store")) return;
        code.local_get(via_tmp ? tmp_i32 : fp32); get_i(v, line); code.mem(op::i64_store, 3, disp);
        code.local_get(via_tmp ? tmp_i32 : fp32); get_i(v + 1, line); code.mem(op::i64_store, 3, disp + word2);
    };
    auto ptr_addr = [&](VReg base, int32_t disp) {   // computed address into tmp_i32
        get_i(base, line); if (disp != 0) { code.i64c(disp); code.op(op::i64_add); } code.op(op::i32_wrap_i64); code.local_set(tmp_i32);
    };
    switch (in.op) {
    case ThinOp::LoadFrame:
        if (in.src1 == 0) {
            if (find_range(in.meta.frame_off)) {
                const uint32_t p = range_pos(in.meta.frame_off);
                if (pair) { code.local_get(fp32); code.mem(op::i64_load, 3, p); code.local_get(fp32); code.mem(op::i64_load, 3, p + 8); pair_dst(in); return true; }
                const VC c = class_of_type(t);
                if (c == C_NONE) { refuse(line, "aggregate_load", "load of an aggregate"); return true; }
                code.local_get(fp32); code.mem(c == C_I64 ? op::i64_load : (c == C_F32 ? op::f32_load : op::f64_load), c == C_F32 ? 2 : 3, p);
                if (c == C_I64) norm(t);
                set_dst(in); return true;
            }
            if (pair) {
                auto a = slots.find(in.meta.frame_off), b = slots.find(in.meta.frame_off + 8);
                if (a == slots.end() || b == slots.end()) { refuse(line, "missing_slot", "slice slot not analysed"); return true; }
                code.local_get(a->second.local); code.local_get(b->second.local); pair_dst(in); return true;
            }
            return false;
        }
        if (!pair) return false;
        ptr_addr(in.src1, in.meta.field_off);
        code.local_get(tmp_i32); code.mem(op::i64_load, 3, 0); code.local_get(tmp_i32); code.mem(op::i64_load, 3, second(in.meta.field_off)); pair_dst(in);
        return true;
    case ThinOp::StoreFrame: case ThinOp::StoreAddr: {
        const bool ptr = in.op == ThinOp::StoreAddr || in.src2 != 0;
        if (!ptr) {
            if (find_range(in.meta.frame_off)) {
                const uint32_t p = range_pos(in.meta.frame_off);
                if (pair) { store_pair_at(in.src1, false, p); return true; }
                if (!check_def(in.src1, line, "store")) return true;
                const Type* ty = t ? t : (known_ty(in.src1) ? vty[in.src1] : nullptr);
                code.local_get(fp32);
                if (vcls[in.src1] == C_I64) {
                    get_i(in.src1, line); norm_from(known_ty(in.src1) ? vty[in.src1] : nullptr, ty, known_ty(in.src1));
                    const int w = in.meta.field_off != 0 ? in.meta.width : 8;
                    if (w != 1 && w != 2 && w != 4 && w != 8) { refuse(line, "store_width", "store width " + std::to_string(w)); return true; }
                    code.mem(w == 1 ? op::i64_store8 : (w == 2 ? op::i64_store16 : (w == 4 ? op::i64_store32 : op::i64_store)), w == 1 ? 0 : (w == 2 ? 1 : (w == 4 ? 2 : 3)), p);
                } else {
                    const VC w = (ty && ty->prim == Prim::F32) ? C_F32 : C_F64;
                    get_f(in.src1, w, line); code.mem(w == C_F32 ? op::f32_store : op::f64_store, w == C_F32 ? 2 : 3, p);
                }
                return true;
            }
            if (pair) {
                auto a = slots.find(in.meta.frame_off), b = slots.find(in.meta.frame_off + 8);
                if (a == slots.end() || b == slots.end()) { refuse(line, "missing_slot", "slice slot not analysed"); return true; }
                if (!check_def(in.src1, line, "slice store")) return true;
                get_i(in.src1, line); get_i(in.src1 + 1, line); code.local_set(b->second.local); code.local_set(a->second.local); return true;
            }
            return false;
        }
        if (!pair) return false;
        ptr_addr(in.src2, in.meta.frame_off);
        store_pair_at(in.src1, true, 0, second(in.meta.frame_off));
        return true;
    }
    case ThinOp::LoadGlobal:
        if (!pair) return false;
        code.i32c(int32_t(M.globals_base + in.meta.addend)); code.mem(op::i64_load, 3, 0); code.i64c(int64_t(M.globals_base)); code.op(op::i64_add);   // relative -> absolute
        code.i32c(int32_t(M.globals_base + in.meta.addend)); code.mem(op::i64_load, 3, 8);
        pair_dst(in); return true;
    case ThinOp::StoreGlobal:
        if (!pair) return false;
        if (!check_def(in.src1, line, "global store") || !check_def(in.src1 + 1, line, "global store")) return true;
        code.i32c(int32_t(M.globals_base + in.meta.addend)); get_i(in.src1, line); code.i64c(int64_t(M.globals_base)); code.op(op::i64_sub); code.mem(op::i64_store, 3, 0);   // absolute -> relative
        code.i32c(int32_t(M.globals_base + in.meta.addend)); get_i(in.src1 + 1, line); code.mem(op::i64_store, 3, 8);
        return true;
    case ThinOp::Move:
        if (!(pair || (in.src1 < nv && pairv[in.src1] && !scalar_typed_move(in)))) return false;
        if (!check_def(in.src1, line, "move") || !check_def(in.src1 + 1, line, "move")) return true;
        emit_pair_arg(in.src1, line); pair_dst(in); return true;
    case ThinOp::MakeSlice:
        if (in.meta.base_kind == AbsFixup::GlobalsBase) code.i64c(int64_t(M.globals_base) + int64_t(int32_t(in.meta.addend)));
        else {
            Range* r = find_range(in.meta.frame_off);
            if (!r) { refuse(line, "range", "a slice of a local that is not an aggregate"); return true; }
            raddr(in.meta.frame_off); code.op(op::i64_extend_i32_u);
        }
        code.i64c(in.meta.len); pair_dst(in); return true;
    case ThinOp::StringDecrypt: case ThinOp::ConstStringRef: lit_addr(in); return true;
    case ThinOp::CopyBytes: {
        const bool g = in.meta.base_kind == AbsFixup::GlobalsBase, dv = in.dst != 0, sg = g && (dv || in.src1 == 0), dg = g && !dv && in.src1 != 0;
        if (in.meta.len <= 0) return true;
        auto fits = [&](int32_t off) { Range* r = find_range(off); return r && off + in.meta.len <= r->off + r->size; };
        if ((!dv && !dg && !fits(in.meta.frame_off)) || (!sg && !fits(in.meta.field_off))) { refuse(line, "range", "CopyBytes outside the aggregate locals"); return true; }
        if (dv) { if (!check_def(in.dst, line, "copy")) return true; get_i(in.dst, line); code.op(op::i32_wrap_i64); }
        else if (dg) code.i32c(int32_t(M.globals_base + uint32_t(in.meta.frame_off)));
        else raddr(in.meta.frame_off);
        if (sg) code.i32c(int32_t(M.globals_base + uint32_t(in.meta.field_off))); else raddr(in.meta.field_off);
        code.i32c(in.meta.len); code.fc(kMemCopy); code.u8(0); code.u8(0);
        return true;
    }
    case ThinOp::IndexAddr:
        if (in.src1 != 0 || in.meta.base_kind == AbsFixup::GlobalsBase) return false;
        if (!find_range(in.meta.frame_off)) { refuse(line, "range", "IndexAddr on a local that is not an aggregate"); return true; }
        raddr(in.meta.frame_off); code.op(op::i64_extend_i32_u);
        if (in.src2 == 0) code.i64c(int64_t(uint64_t(in.imm.i) * uint64_t(int64_t(in.meta.width)))); else { get_i(in.src2, line); if (in.meta.width != 1) { code.i64c(in.meta.width); code.op(op::i64_mul); } }
        code.op(op::i64_add);
        if (in.dst == 0) code.op(op::drop); else code.local_set(vloc[in.dst]);
        return true;
    case ThinOp::FieldAddr:
        // the lowering only makes FieldAddr with frame_off 0 (the address of a captured local); the interpreter and the JITs write the
        // address back to frame_off when it is not 0, and nothing here does, so that form is refused
        if (in.meta.frame_off != 0) { refuse(line, "field_addr_home", "FieldAddr with a frame home"); return true; }
        if (!find_range(in.meta.frame_off + in.meta.field_off)) { refuse(line, "range", "FieldAddr outside the aggregate locals"); return true; }
        raddr(in.meta.frame_off + in.meta.field_off); code.op(op::i64_extend_i32_u);
        norm(t ? t : &type_i64()); set_dst(in); return true;
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: {
        const int32_t off = in.meta.frame_off + in.meta.field_off;
        if (!find_range(off)) { refuse(line, "range", "a literal initialiser outside the aggregate locals"); return true; }
        const uint32_t p = range_pos(off);
        if (pair) { store_pair_at(in.src1, false, p); return true; }
        if (!check_def(in.src1, line, "initialiser")) return true;
        code.local_get(fp32);
        if (vcls[in.src1] == C_I64) {
            const size_t w = t ? global_value_bytes(t, M.ctx.structs) : 8;
            if (w != 1 && w != 2 && w != 4 && w != 8) { refuse(line, "store_width", "initialiser width " + std::to_string(w)); return true; }
            get_i(in.src1, line); norm(t);
            code.mem(w == 1 ? op::i64_store8 : (w == 2 ? op::i64_store16 : (w == 4 ? op::i64_store32 : op::i64_store)), w == 1 ? 0 : (w == 2 ? 1 : (w == 4 ? 2 : 3)), p);
        } else {
            const VC w = (t && t->prim == Prim::F32) ? C_F32 : C_F64;
            get_f(in.src1, w, line); code.mem(w == C_F32 ? op::f32_store : op::f64_store, w == C_F32 ? 2 : 3, p);
        }
        return true;
    }
    case ThinOp::FMod: {
        const VC c = float_class(in);
        get_f(in.src1, C_F64, line);
        if (in.src2 == 0) code.f64c(in.imm.f); else get_f(in.src2, C_F64, line);
        code.call(M.fmod_import);   // C fmod, exactly: the host's remainder
        convert_f(C_F64, c); set_dst(in);
        return true;
    }
    default: return false;
    }
}

void FnEmit::emit_budget(int64_t cost, const ThinInstr* in, const char* detail) {
    if (cost <= 0) return;
    if (MUT(9)) cost -= 1;
    if (M.imp) {   // the counter is in the host's memory: if (remaining <= cost) trap; remaining -= cost (cost > 0, so this covers <= 0 too)
        code.i32c(int32_t(M.budget_addr)); code.mem(op::i64_load, 3, 0); code.local_tee(tmp_i64[0]);
        code.i64c(cost); code.op(op::i64_le_s);
        code.if_void();
        uint32_t st = in ? site_for(*in, TrapReason::BudgetExceeded, detail, false) : M.add_site(uint8_t(TrapReason::BudgetExceeded), detail, name, Loc{0, 0}, false);
        trap_plain(st);
        code.end();
        code.i32c(int32_t(M.budget_addr)); code.local_get(tmp_i64[0]); code.i64c(cost); code.op(op::i64_sub); code.mem(op::i64_store, 3, 0);
        return;
    }
    // if (remaining <= 0 || remaining <= cost) trap; remaining -= cost
    code.global_get(Module::G_BUDGET); code.i64c(0); code.op(op::i64_le_s);
    code.global_get(Module::G_BUDGET); code.i64c(cost); code.op(op::i64_le_s); code.op(op::i32_or);
    code.if_void();
    uint32_t site;
    if (in) site = site_for(*in, TrapReason::BudgetExceeded, detail, false);
    else site = M.add_site(uint8_t(TrapReason::BudgetExceeded), detail, name, Loc{0, 0}, false);
    trap_plain(site);
    code.end();
    code.global_get(Module::G_BUDGET); code.i64c(cost); code.op(op::i64_sub); code.global_set(Module::G_BUDGET);
}

void FnEmit::depth_leave() {
    if (!M.ctx.emit_depth_checks || elide_depth) return;
    // if (call_depth > 0) --call_depth
    code.global_get(Module::G_DEPTH); code.i32c(0); code.op(op::i32_gt_s);
    code.if_void(); code.global_get(Module::G_DEPTH); code.i32c(1); code.op(op::i32_sub); code.global_set(Module::G_DEPTH); code.end();
}

void FnEmit::emit_binop_int(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const Type* ty = in.meta.type;
    get_i(in.src1, line);
    if (in.src2 == 0) code.i64c(in.imm.i); else get_i(in.src2, line);
    switch (in.op) {
    case ThinOp::Add: code.op(op::i64_add); break;
    case ThinOp::Sub: code.op(op::i64_sub); break;
    case ThinOp::Mul: code.op(op::i64_mul); break;
    case ThinOp::And: code.op(op::i64_and); break;
    case ThinOp::Or: code.op(op::i64_or); break;
    case ThinOp::Xor: code.op(op::i64_xor); break;
    case ThinOp::Shl: code.op(op::i64_shl); break;
    case ThinOp::Shr: code.op((in.meta.is_unsigned || MUT(2)) ? op::i64_shr_u : op::i64_shr_s); break;
    default: break;
    }
    if (!(MUT(3) && in.op == ThinOp::Add && ty && int_bits(ty) == 32)) norm(ty);
    set_dst(in);
}

void FnEmit::emit_divmod(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const bool is_div = in.op == ThinOp::Div;
    const bool uns = in.meta.is_unsigned != 0;
    const Type* dty = in.meta.type;
    const uint32_t ta = tmp_i64[0], tb = tmp_i64[1];
    get_i(in.src1, line);
    if (!uns) norm(dty);
    code.local_set(ta);
    if (in.src2 == 0) { code.i64c(in.imm.i); } else get_i(in.src2, line);
    if (!uns) norm(dty);
    code.local_set(tb);
    const bool b_const = in.src2 == 0;
    // normalised constant divisor for the static checks
    int64_t bc = in.imm.i;
    if (b_const && !uns && dty && is_plain_int(dty) && int_bits(dty) < 64) {
        const int bits = int_bits(dty);
        const uint64_t m = (uint64_t(1) << bits) - 1; int64_t v = int64_t(uint64_t(bc) & m);
        bc = dty->is_uint() ? v : ((v ^ (int64_t(1) << (bits - 1))) - (int64_t(1) << (bits - 1)));
    }
    if (!b_const || bc == 0) {
        code.local_get(tb); code.op(op::i64_eqz);
        code.if_void();
        code.i32c(int32_t(site_for(in, TrapReason::DivByZero, "integer division by zero", true)));
        code.local_get(ta); code.local_get(tb); code.call(M.trap_helper);
        code.end();
    }
    if (!uns && (!b_const || bc == -1) && !(MUT(1) && !is_div)) {
        const int bits = (dty && is_plain_int(dty)) ? int_bits(dty) : 64;
        const int64_t minw = bits >= 64 ? INT64_MIN : -(int64_t(1) << (bits - 1));
        code.local_get(tb); code.i64c(-1); code.op(op::i64_eq);
        code.local_get(ta); code.i64c(minw); code.op(op::i64_eq); code.op(op::i32_and);
        code.if_void();
        code.i32c(int32_t(site_for(in, TrapReason::DivOverflow, "signed division overflow", true)));
        code.local_get(ta); code.local_get(tb); code.call(M.trap_helper);
        code.end();
    }
    code.local_get(ta); code.local_get(tb);
    if (is_div) code.op(uns ? op::i64_div_u : op::i64_div_s);
    else if (!uns && MUT(1)) {
        // mutant: wasm's own rem_s (returns 0 for MIN % -1 instead of trapping)
        code.op(op::i64_rem_s);
    } else code.op(uns ? op::i64_rem_u : op::i64_rem_s);
    norm(in.meta.type);
    set_dst(in);
}

void FnEmit::emit_cmp(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const Type* ty = in.meta.type;
    const bool is_float = in.meta.is_f32 || (ty && ty->is_float());
    const uint8_t pred = in.meta.cmp;
    if (is_float) {
        const VC ca = in.src1 && in.src1 < nv ? VC(vcls[in.src1]) : C_F64;
        const VC cb = in.src2 ? (in.src2 < nv ? VC(vcls[in.src2]) : C_F64) : (in.meta.is_f32 ? C_F32 : C_F64);
        const VC w = (ca == C_F32 && cb == C_F32) ? C_F32 : C_F64;
        get_f(in.src1, w, line);
        if (in.src2 == 0) { if (w == C_F32) code.f32c(float(in.imm.f)); else code.f64c(in.imm.f); } else get_f(in.src2, w, line);
        static const uint8_t f64ops[6] = {op::f64_eq, op::f64_ne, op::f64_lt, op::f64_le, op::f64_gt, op::f64_ge};
        static const uint8_t f32ops[6] = {op::f32_eq, op::f32_ne, op::f32_lt, op::f32_le, op::f32_gt, op::f32_ge};
        if (pred > 5) { refuse(line, "cmp_pred", "bad compare predicate"); code.op(op::drop); code.op(op::drop); code.i32c(0); }
        else code.op(w == C_F32 ? f32ops[pred] : f64ops[pred]);
    } else {
        get_i(in.src1, line);
        if (in.src2 == 0) code.i64c(in.imm.i); else get_i(in.src2, line);
        const bool u = in.meta.is_unsigned != 0;
        static const uint8_t sops[6] = {op::i64_eq, op::i64_ne, op::i64_lt_s, op::i64_le_s, op::i64_gt_s, op::i64_ge_s};
        static const uint8_t uops[6] = {op::i64_eq, op::i64_ne, op::i64_lt_u, op::i64_le_u, op::i64_gt_u, op::i64_ge_u};
        if (pred > 5) { refuse(line, "cmp_pred", "bad compare predicate"); code.op(op::drop); code.op(op::drop); code.i32c(0); }
        else code.op(u ? uops[pred] : sops[pred]);
    }
    code.op(op::i64_extend_i32_u);
    set_dst(in);
}

void FnEmit::emit_cast(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const Type* to = in.meta.type;
    if (!to || !in.src1 || !check_def(in.src1, line, "cast")) { refuse(line, "cast", "cast without a target type"); return; }
    const VC fc = VC(vcls[in.src1]);
    const Type* from = known_ty(in.src1) ? vty[in.src1] : nullptr;
    const bool from_known = from != nullptr;
    if (!from) from = to;
    const bool from_float = fc != C_I64;
    const bool to_float = to->is_float();
    if (from_float != from->is_float() && from_known) { refuse(line, "cast", "cast from a vreg whose class disagrees with its type"); return; }
    const bool from_int = !from_float && is_plain_int(from);
    const bool to_int = is_plain_int(to);
    if (from_known && from->same(*to)) {
        if (fc == C_I64) { get_i(in.src1, line); norm(to); }
        else { get_f(in.src1, class_of_type(to) == C_F32 ? C_F32 : C_F64, line); }
        set_dst(in);
        return;
    }
    if (from_int && to_int) {
        get_i(in.src1, line);
        if (!from_known) norm(from);   // normalise to the source width first (a no-op for a known type)
        norm(to);
        set_dst(in);
    } else if (from_float && to_float) {
        get_f(in.src1, class_of_type(to), line);
        set_dst(in);
    } else if (from_int && to_float) {
        get_i(in.src1, line);
        if (!from_known) norm(from);
        const bool u64src = from->is_uint() && from->byte_size() >= 8;
        const bool f32 = to->prim == Prim::F32;
        code.op(f32 ? (u64src ? op::f32_convert_i64_u : op::f32_convert_i64_s) : (u64src ? op::f64_convert_i64_u : op::f64_convert_i64_s));
        set_dst(in);
    } else if (from_float && to_int) {
        get_f(in.src1, C_F64, line);
        const int bits = int_bits(to);
        const bool uns = to->is_uint();
        if (MUT(4)) code.op(op::i64_trunc_f64_s);   // the trapping form
        else { code.fc(uns && bits == 64 ? kSatI64F64U : kSatI64F64S); }
        if (bits < 64 && !MUT(4)) {
            const int64_t hi = uns ? int64_t((uint64_t(1) << bits) - 1) : (int64_t(1) << (bits - 1)) - 1;
            const int64_t lo = uns ? 0 : -hi - 1;
            const uint32_t t = tmp_i64[2];
            code.local_set(t);
            code.i64c(hi); code.local_get(t); code.local_get(t); code.i64c(hi); code.op(op::i64_gt_s); code.op(op::select);
            code.local_set(t);
            code.i64c(lo); code.local_get(t); code.local_get(t); code.i64c(lo); code.op(op::i64_lt_s); code.op(op::select);
        }
        set_dst(in);
    } else {
        refuse(line, "cast", "unsupported cast");
    }
}

void FnEmit::emit_mem_load(const ThinInstr& in) {
    // LoadFrame with a computed address: [src1 + field_off]
    const uint32_t line = in.loc.line;
    const Type* ty = in.meta.type;
    const VC c = class_of_type(ty);
    if (c == C_NONE) { refuse(line, "aggregate_load", "load of an aggregate"); return; }
    get_i(in.src1, line);
    if (in.meta.field_off != 0) { code.i64c(in.meta.field_off); code.op(op::i64_add); }
    code.op(op::i32_wrap_i64);
    if (c == C_F32) code.mem(op::f32_load, 2, 0);
    else if (c == C_F64) code.mem(op::f64_load, 3, 0);
    else {
        const int w = in.meta.width;
        if (w == 1) code.mem(op::i64_load8_u, 0, 0);
        else if (w == 2) code.mem(op::i64_load16_u, 1, 0);
        else if (w == 4) code.mem(op::i64_load32_u, 2, 0);
        else if (w == 8) code.mem(op::i64_load, 3, 0);
        else { refuse(line, "load_width", "load width " + std::to_string(w)); }
        norm(ty);
    }
    set_dst(in);
}

void FnEmit::emit_mem_store(const ThinInstr& in, bool store_addr) {
    // StoreAddr: [src2 + frame_off] = src1.  StoreFrame with src2: the same shape.
    const uint32_t line = in.loc.line;
    const Type* ty = in.meta.type ? in.meta.type : (known_ty(in.src1) ? vty[in.src1] : nullptr);
    if (!check_def(in.src1, line, "store")) return;
    const bool float_val = vcls[in.src1] != C_I64;
    const bool float_ty = ty && ty->is_float();
    if (float_val != float_ty && !(ty == nullptr && float_val)) { refuse(line, "store_class", "stored value's class disagrees with its type"); return; }
    get_i(in.src2, line);
    if (in.meta.frame_off != 0) { code.i64c(in.meta.frame_off); code.op(op::i64_add); }
    code.op(op::i32_wrap_i64);
    if (float_val) {
        const VC want = (ty && ty->prim == Prim::F32) ? C_F32 : C_F64;
        get_f(in.src1, want, line);
        code.mem(want == C_F32 ? op::f32_store : op::f64_store, want == C_F32 ? 2 : 3, 0);
    } else {
        get_i(in.src1, line);
        const int w = in.meta.width;
        if (w == 1) code.mem(op::i64_store8, 0, 0);
        else if (w == 2) code.mem(op::i64_store16, 1, 0);
        else if (w == 4) code.mem(op::i64_store32, 2, 0);
        else if (w == 8) code.mem(op::i64_store, 3, 0);
        else refuse(line, "store_width", "store width " + std::to_string(w));
    }
    (void)store_addr;
}

void FnEmit::emit_call_imp(const ThinInstr& in, uint32_t callee_idx) {
    const uint32_t line = in.loc.line;
    const ThinFunction& callee = *M.fns[callee_idx];
        size_t a = 0, pi = 0;
        if (callee.frame.returns_struct_by_ptr) {   // the hidden result pointer comes first
            const int32_t afo0 = in.arg_frame_offs.empty() ? -1 : in.arg_frame_offs[0];
            if (in.args.empty() || callee.frame.params.empty() || callee.frame.params[0].ty) { refuse(line, "sret", "a struct result without its hidden pointer"); return; }
            if (in.args[0] != 0 && afo0 == -1) get_i(in.args[0], line);
            else { if (!find_range(afo0)) { refuse(line, "range", "a struct result outside the aggregate locals"); return; } raddr(afo0); code.op(op::i64_extend_i32_u); }
            a = 1; pi = 1;
        }
        for (; a < in.args.size(); ++a) {
            const int32_t afo = a < in.arg_frame_offs.size() ? in.arg_frame_offs[a] : -1;
            const Type* at = a < in.arg_types.size() ? in.arg_types[a] : nullptr;
            if (pi >= callee.frame.params.size()) { refuse(line, "call_arity", "more arguments than parameters"); return; }
            const Type* pt = callee.frame.params[pi++].ty;
            if (in.args[a] == 0 && afo != -1) {   // a struct by value: the address of the caller's bytes
                if (!find_range(afo)) { refuse(line, "range", "a struct argument outside the aggregate locals"); return; }
                raddr(afo); code.op(op::i64_extend_i32_u); continue;
            }
            if (at && at->is_slice) { emit_pair_arg(in.args[a], line); ++a; continue; }
            if (is_aggregate(at) || !pt) { refuse(line, "aggregate_arg", "an aggregate argument"); return; }
            const VC pc = class_of_type(pt);
            if (pc == C_I64) get_i(in.args[a], line); else get_f(in.args[a], pc, line);
        }
        code.call(M.script_index(callee_idx));
        depth_leave();
        if (!callee.ret_type || callee.ret_type->is_void() || callee.frame.returns_struct_by_ptr) return;
        if (callee.ret_type->is_slice) { if (in.dst != 0) pair_dst(in); else { code.op(op::drop); code.op(op::drop); } return; }
        if (in.dst != 0) { if (vcls[in.dst] == C_I64) norm_from(callee.ret_type, in.ret_type, true); set_dst(in); } else code.op(op::drop);
}

// A call through a function handle: the handle is range checked, then a br_table picks one arm per possible target (the functions of
// the module with the call site's shape); an arm is an ordinary call. A handle that selects no arm traps BadCallTarget, as the
// interpreter does. The CallTargetGuard before the call has nothing to add (the table is the allowlist).
void FnEmit::emit_call_indirect(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    if (!M.imp) { refuse(line, "CallIndirect", "an indirect call needs the imported-memory module"); return; }
    if (in.src1 == 0 || in.src1 >= nv || vcls[in.src1] != C_I64 || pairv[in.src1]) { refuse(line, "CallIndirect", "the call target is not a plain handle"); return; }
    const std::vector<uint32_t> cands = indirect_candidates(M.fns, in);
    if (cands.size() > 256) { refuse(line, "indirect_targets", "more than 256 functions can be reached through this handle call"); return; }
    const uint32_t k = uint32_t(cands.size());
    const uint32_t site = site_for(in, TrapReason::BadCallTarget, "call-target provenance: handle not a registered function", false);
    if (k == 0) { trap_plain(site); return; }
    int32_t max_slot = 0;
    for (uint32_t c : cands) max_slot = std::max(max_slot, M.fns[c]->slot);
    std::vector<uint32_t> arm_of(size_t(max_slot) + 1, k);   // k = the bad arm
    for (uint32_t j = 0; j < k; ++j) arm_of[size_t(M.fns[cands[j]]->slot)] = j;
    code.block_void();   // done
    code.block_void();   // bad
    for (uint32_t j = 0; j < k; ++j) code.block_void();   // the arms, the last one outermost
    get_i(in.src1, line); code.i64c(int64_t(max_slot) + 1); code.op(op::i64_ge_u); code.br_if(k);
    get_i(in.src1, line); code.op(op::i32_wrap_i64);
    code.op(0x0E); code.idx(uint32_t(arm_of.size()));
    for (uint32_t t : arm_of) code.idx(t);
    code.idx(k);
    code.end();   // the first arm starts here
    for (uint32_t j = 0; j < k; ++j) {
        emit_call_imp(in, cands[j]);
        code.br(k - j);   // done
        code.end();
    }
    trap_plain(site);
    code.end();   // done
}

void FnEmit::emit_call_script(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    auto it = M.slot_to_fn.find(in.meta.slot);
    if (it == M.slot_to_fn.end()) { refuse(line, "call_target", "call to a function outside the module (slot " + std::to_string(in.meta.slot) + ")"); return; }
    const ThinFunction& callee = *M.fns[it->second];
    if (M.imp) { emit_call_imp(in, it->second); return; }
    // arguments in order, converted to the callee's parameter classes
    size_t pi = 0;
    for (size_t i = 0; i < in.args.size(); ++i) {
        const int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
        if (in.args[i] == 0 && afo != -1) { refuse(line, "struct_arg", "a struct passed by value"); return; }
        const Type* at = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
        if (is_aggregate(at)) { refuse(line, "aggregate_arg", "an aggregate argument"); return; }
        while (pi < callee.frame.params.size() && !callee.frame.params[pi].ty) ++pi;
        if (pi >= callee.frame.params.size()) { refuse(line, "call_arity", "more arguments than parameters"); return; }
        const Type* pt = callee.frame.params[pi++].ty;
        const VC pc = class_of_type(pt);
        if (pc == C_I64) get_i(in.args[i], line); else get_f(in.args[i], pc, line);
    }
    code.call(M.script_index(it->second));
    depth_leave();
    // result
    if (in.dst != 0) {
        const bool callee_void = !callee.ret_type || callee.ret_type->is_void();
        if (callee_void) { /* nothing on the stack; dst stays undefined */ }
        else {
            if (vcls[in.dst] == C_I64) norm_from(callee.ret_type, in.ret_type, true);
            set_dst(in);
        }
    } else if (callee.ret_type && !callee.ret_type->is_void()) code.op(op::drop);
}

void FnEmit::emit_call_native(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    const NativeInfo& ni = classify_native(M, in.meta.native_name, name.c_str(), line);
    if (ni.kind == NK::Unsupported) { refuse(line, "native:" + in.meta.native_name, ni.why); return; }
    const NativeSig* sig = nullptr;
    if (M.ctx.natives) { auto s = M.ctx.natives->find(in.meta.native_name); if (s != M.ctx.natives->end()) sig = &s->second; }
    if (M.imp && sig) {
        depth_leave();
        size_t a = 0;
        for (const Type& p : sig->params) {
            if (a >= in.args.size()) { refuse(line, "native:" + in.meta.native_name, "native '" + in.meta.native_name + "' called with too few arguments"); return; }
            if (p.is_slice) { get_i(in.args[a], line); code.op(op::i32_wrap_i64); get_i(in.args[a] + 1, line); a += 2; continue; }
            const VC pc = class_of_type(&p);
            if (pc == C_I64) get_i(in.args[a], line); else get_f(in.args[a], pc, line);
            ++a;
        }
        if (a != in.args.size()) { refuse(line, "native:" + in.meta.native_name, "native '" + in.meta.native_name + "' argument count differs from its signature"); return; }
        if (ni.kind == NK::Inline) code.op(ni.opcode);
        else if (ni.kind == NK::Helper) code.call(M.helper_fn_index(ni.index));
        else {
            auto idx = std::find(M.import_names.begin(), M.import_names.end(), in.meta.native_name);
            uint32_t target = uint32_t(idx - M.import_names.begin());
            if (MUT(22)) {   // another native of the same shape
                const FuncType& mine = M.natives[in.meta.native_name].ft;
                for (uint32_t j = 0; j < M.import_names.size(); ++j) {
                    if (j == target || M.import_names[j] == "$fmod") continue;
                    const FuncType& other = M.natives[M.import_names[j]].ft;
                    if (other.params == mine.params && other.results == mine.results) { target = j; break; }
                }
            }
            code.call(target);
        }
        const bool has = !sig->ret.is_void();
        if (in.dst != 0 && has) { if (vcls[in.dst] == C_I64) norm(in.ret_type); set_dst(in); } else if (has) code.op(op::drop);
        if (ni.charges && !MUT(13)) {   // the native may have spent the budget, or raised a pending trap (which saturates it at 0)
            code.i32c(int32_t(M.budget_addr)); code.mem(op::i64_load, 3, 0); code.i64c(0); code.op(op::i64_le_s);
            code.if_void();
            trap_plain(site_for(in, TrapReason::BudgetExceeded, ("budget exceeded (work charged by native '" + in.meta.native_name + "')").c_str(), false));
            code.end();
        }
        return;
    }
    if (!sig || sig->params.size() != in.args.size()) { refuse(line, "native:" + in.meta.native_name, "native '" + in.meta.native_name + "' argument count differs from its signature"); return; }
    // the depth leave happens before the native runs (the DepthCheck before the call counted it)
    depth_leave();
    for (size_t i = 0; i < in.args.size(); ++i) {
        const VC pc = class_of_type(&sig->params[i]);
        if (pc == C_I64) get_i(in.args[i], line);
        else if (pc == C_NONE) { refuse(line, "native:" + in.meta.native_name, "aggregate native argument"); return; }
        else get_f(in.args[i], pc, line);
    }
    if (ni.kind == NK::Inline) code.op(ni.opcode);
    else if (ni.kind == NK::Helper) code.call(M.helper_fn_index(ni.index));
    else {
        auto idx = std::find(M.import_names.begin(), M.import_names.end(), in.meta.native_name);
        code.call(uint32_t(idx - M.import_names.begin()));
    }
    const bool has_result = !sig->ret.is_void();
    if (in.dst != 0 && has_result) {
        if (vcls[in.dst] == C_I64) norm(in.ret_type);
        set_dst(in);
    } else if (has_result) code.op(op::drop);
}

void FnEmit::emit_instr(const ThinInstr& in) {
    const uint32_t line = in.loc.line;
    if (M.imp && emit_imp(in)) return;
    switch (in.op) {
    case ThinOp::ConstInt: case ThinOp::ConstBool:
        code.i64c(in.op == ThinOp::ConstBool ? (in.imm.i ? 1 : 0) : in.imm.i);
        norm(in.meta.type);
        set_dst(in);
        break;
    case ThinOp::ConstFloat: {
        const VC c = float_class(in);
        if (c == C_F32) code.f32c(float(in.imm.f)); else code.f64c(in.imm.f);
        set_dst(in);
        break;
    }
    case ThinOp::Move:
        if (in.src1 == 0 || !check_def(in.src1, line, "move")) { if (in.src1 == 0) refuse(line, "move_zero", "Move from the zero vreg"); break; }
        if (vcls[in.src1] == C_I64) { get_i(in.src1, line); norm_from(vty[in.src1], def_type(in), known_ty(in.src1)); }
        else code.local_get(vloc[in.src1]);
        set_dst(in);
        break;
    case ThinOp::LoadFrame:
        if (in.src1 != 0) { emit_mem_load(in); break; }
        else {
            const Slot* s = find_slot(in.meta.frame_off, line);
            if (!s) break;
            const VC c = class_of_type(in.meta.type);
            if (c == C_NONE || c != s->cls) { refuse(line, "slot_class", "frame slot read with another class"); break; }
            slot_get(*s);
            if (c == C_I64) norm(in.meta.type);
            set_dst(in);
        }
        break;
    case ThinOp::StoreFrame:
        if (in.src2 != 0) { emit_mem_store(in, false); break; }
        else if (in.meta.field_off != 0) {
            // exact-width store into an aggregate field (memory mode)
            if (!mem_mode) { refuse(line, "field_store", "field store outside memory mode"); break; }
            if (!check_def(in.src1, line, "store")) break;
            frame_addr(in.meta.frame_off);
            if (vcls[in.src1] == C_I64) {
                get_i(in.src1, line);
                const int w = in.meta.width;
                code.mem(w == 1 ? op::i64_store8 : (w == 2 ? op::i64_store16 : (w == 4 ? op::i64_store32 : op::i64_store)), w == 1 ? 0 : (w == 2 ? 1 : (w == 4 ? 2 : 3)), 0);
            } else {
                const VC w = (in.meta.type && in.meta.type->prim == Prim::F32) ? C_F32 : C_F64;
                get_f(in.src1, w, line); code.mem(w == C_F32 ? op::f32_store : op::f64_store, w == C_F32 ? 2 : 3, 0);
            }
            break;
        } else {
            const Slot* s = find_slot(in.meta.frame_off, line);
            if (!s) break;
            if (!check_def(in.src1, line, "store")) break;
            if (s->cls == C_I64) {
                if (vcls[in.src1] != C_I64) { refuse(line, "slot_class", "integer slot written with a float"); break; }
                get_i(in.src1, line);
                const Type* ty = in.meta.type ? in.meta.type : (known_ty(in.src1) ? vty[in.src1] : nullptr);
                norm_from(known_ty(in.src1) ? vty[in.src1] : nullptr, ty, known_ty(in.src1));
            } else {
                if (is_zero(in.src1)) { if (s->cls == C_F32) code.f32c(0); else code.f64c(0); }
                else if (vcls[in.src1] == C_I64) { refuse(line, "slot_class", "float slot written with an integer"); break; }
                else get_f(in.src1, s->cls, line);
            }
            slot_set_from_stack(*s);
        }
        break;
    case ThinOp::StoreAddr: emit_mem_store(in, true); break;
    case ThinOp::LoadGlobal: case ThinOp::StoreGlobal: {
        const Type* ty = in.meta.type;
        if (in.op == ThinOp::StoreGlobal && !ty && known_ty(in.src1)) ty = vty[in.src1];
        const VC c = in.op == ThinOp::LoadGlobal ? class_of_type(ty) : (check_def(in.src1, line, "global store") ? VC(vcls[in.src1]) : C_NONE);
        if (c == C_NONE || (ty && is_aggregate(ty))) { refuse(line, "global_aggregate", "a global of aggregate type"); break; }
        const uint32_t a = M.globals_base + in.meta.addend;
        if (in.op == ThinOp::LoadGlobal) {
            code.i32c(int32_t(a));
            if (c == C_F32) code.mem(op::f32_load, 0, 0);
            else if (c == C_F64) code.mem(op::f64_load, 0, 0);
            else {
                const int w = (in.meta.width > 0 && in.meta.width < 8) ? in.meta.width : 8;
                code.mem(w == 1 ? op::i64_load8_u : (w == 2 ? op::i64_load16_u : (w == 4 ? op::i64_load32_u : op::i64_load)), 0, 0);
                norm(ty);
            }
            set_dst(in);
        } else {
            code.i32c(int32_t(a));
            if (c == C_I64) {
                get_i(in.src1, line);
                const int w = (in.meta.width > 0 && in.meta.width < 8) ? in.meta.width : 8;
                code.mem(w == 1 ? op::i64_store8 : (w == 2 ? op::i64_store16 : (w == 4 ? op::i64_store32 : op::i64_store)), 0, 0);
            } else {
                const VC w = (ty && ty->is_float()) ? (ty->prim == Prim::F32 ? C_F32 : C_F64) : c;
                get_f(in.src1, w, line);
                code.mem(w == C_F32 ? op::f32_store : op::f64_store, 0, 0);
            }
        }
        break;
    }
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr:
        emit_binop_int(in); break;
    case ThinOp::Div: case ThinOp::Mod: emit_divmod(in); break;
    case ThinOp::Neg: code.i64c(0); get_i(in.src1, line); code.op(op::i64_sub); norm(in.meta.type); set_dst(in); break;
    case ThinOp::Not: get_i(in.src1, line); code.op(op::i64_eqz); code.op(op::i64_extend_i32_u); set_dst(in); break;
    case ThinOp::BitNot: get_i(in.src1, line); code.i64c(-1); code.op(op::i64_xor); norm(in.meta.type); set_dst(in); break;
    case ThinOp::LAnd: case ThinOp::LOr:
        get_i(in.src1, line); code.i64c(0); code.op(op::i64_ne);
        get_i(in.src2, line); code.i64c(0); code.op(op::i64_ne);
        code.op(in.op == ThinOp::LAnd ? op::i32_and : op::i32_or);
        code.op(op::i64_extend_i32_u); set_dst(in);
        break;
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: {
        const VC c = float_class(in);
        if (c == C_F32 && MUT(12) && in.op == ThinOp::FDiv) {
            // mutant: an f32 division done as a multiplication by the reciprocal (off by one ulp for some operands)
            get_f(in.src1, c, line);
            code.f32c(1.0f);
            if (in.src2 == 0) code.f32c(float(in.imm.f)); else get_f(in.src2, c, line);
            code.op(op::f32_div); code.op(op::f32_mul);
            set_dst(in);
            break;
        }
        get_f(in.src1, c, line);
        if (in.src2 == 0) { if (c == C_F32) code.f32c(float(in.imm.f)); else code.f64c(in.imm.f); } else get_f(in.src2, c, line);
        static const uint8_t o64[4] = {op::f64_add, op::f64_sub, op::f64_mul, op::f64_div};
        static const uint8_t o32[4] = {op::f32_add, op::f32_sub, op::f32_mul, op::f32_div};
        code.op((c == C_F32 ? o32 : o64)[int(in.op) - int(ThinOp::FAdd)]);
        set_dst(in);
        break;
    }
    case ThinOp::Cmp: emit_cmp(in); break;
    case ThinOp::Cast: emit_cast(in); break;
    case ThinOp::CallNative: emit_call_native(in); break;
    case ThinOp::CallScript: emit_call_script(in); break;
    case ThinOp::CallIndirect: emit_call_indirect(in); break;
    case ThinOp::CallTargetGuard: if (!M.imp) refuse(line, "CallTargetGuard", "operation CallTargetGuard is not supported"); break;
    case ThinOp::IndexAddr: {
        const int32_t width = in.meta.width;
        if (in.src1 != 0) {
            if (!check_def(in.src1, line, "index base")) break;
            get_i(in.src1, line);
        } else if (in.meta.base_kind == AbsFixup::GlobalsBase) code.i64c(int64_t(M.globals_base) + int64_t(int32_t(in.meta.addend)));
        else if (mem_mode) { code.local_get(fp_local); code.i64c(int64_t(frame_R) + in.meta.frame_off); code.op(op::i64_add); }
        else { refuse(line, "index_local", "local array base outside memory mode"); break; }
        if (in.src2 == 0) code.i64c(int64_t(uint64_t(in.imm.i) * uint64_t(int64_t(width))));
        else { get_i(in.src2, line); if (width != 1) { code.i64c(width); code.op(op::i64_mul); } }
        code.op(op::i64_add);
        // an address is a plain i64: the destination's frame home is not the array
        if (in.dst == 0) code.op(op::drop); else code.local_set(vloc[in.dst]);
        break;
    }
    case ThinOp::FieldAddr: {
        if (!mem_mode) { refuse(line, "field_addr", "FieldAddr outside memory mode"); break; }
        code.local_get(fp_local); code.i64c(int64_t(frame_R) + in.meta.frame_off + in.meta.field_off); code.op(op::i64_add);
        norm(in.meta.type ? in.meta.type : &type_i64());
        set_dst(in);
        break;
    }
    case ThinOp::BoundsCheck: {
        get_i(in.src1, line);
        const uint32_t a = tmp_i64[0], b = tmp_i64[1];
        code.local_set(a);
        if (in.src2 != 0) get_i(in.src2, line); else code.i64c(in.imm.i);
        code.local_set(b);
        code.local_get(a); code.local_get(b);
        code.op(MUT(7) ? op::i64_gt_u : op::i64_ge_u);
        code.if_void();
        {
            uint32_t site = site_for(in, TrapReason::BoundsCheck, "bounds check: index out of range", !in.meta.range_check);
            code.i32c(int32_t(site)); code.local_get(a); code.local_get(b); code.call(M.trap_helper);
        }
        code.end();
        break;
    }
    case ThinOp::DivOverflowCheck: break;
    case ThinOp::DepthCheck: {
        if (!M.ctx.emit_depth_checks || elide_depth) break;
        // if (depth < 0 || depth >= max - 1) trap; ++depth
        code.global_get(Module::G_DEPTH); code.i32c(0); code.op(op::i32_lt_s);
        code.global_get(Module::G_DEPTH);
        if (M.imp && !MUT(14)) { code.i32c(int32_t(M.dlim_addr)); code.mem(op::i32_load, 2, 0); code.i32c(1); code.op(op::i32_sub); }   // the limit can change after a load
        else code.i32c(M.ctx.max_call_depth - 1);
        code.op(op::i32_ge_s); code.op(op::i32_or);
        code.if_void(); trap_plain(site_for(in, TrapReason::StackOverflow, "stack overflow: call depth exceeded", false)); code.end();
        code.global_get(Module::G_DEPTH); code.i32c(1); code.op(op::i32_add); code.global_set(Module::G_DEPTH);
        break;
    }
    case ThinOp::TryCatch:
        if (!M.handlers_idle) { refuse(line, "TryCatch", kThrows); break; }
        if (M.g_handlers == UINT32_MAX) break;   // there are never too many
        code.global_get(M.g_handlers); code.i32c(MUT(24) ? context_t::MAX_CATCH_DEPTH + 1 : context_t::MAX_CATCH_DEPTH); code.op(op::i32_ge_s);
        code.if_void(); trap_plain(site_for(in, TrapReason::StackOverflow, "try/catch nesting exceeded MAX_CATCH_DEPTH", false)); code.end();
        code.global_get(M.g_handlers); code.i32c(1); code.op(op::i32_add); code.global_set(M.g_handlers);
        break;
    case ThinOp::CatchCleanup:
        if (!M.handlers_idle) { refuse(line, "CatchCleanup", kThrows); break; }
        if (M.g_handlers == UINT32_MAX) break;
        if (!MUT(25)) { code.global_get(M.g_handlers); code.i32c(int32_t(in.imm.i > 0 ? in.imm.i : 1)); code.op(op::i32_sub); code.global_set(M.g_handlers); }
        break;
    case ThinOp::Throw: case ThinOp::CatchEntry:
        refuse(line, in.op == ThinOp::Throw ? "Throw" : "CatchEntry", kThrows);
        break;
    case ThinOp::BudgetCheck:
        if (!M.ctx.emit_budget_checks) break;
        emit_budget(in.imm.i, &in, "budget exceeded");
        break;
    default: {
        static const char* names[] = {"ConstInt","ConstFloat","ConstBool","ConstStringRef","Move","LoadFrame","StoreFrame","LoadGlobal","StoreGlobal","CopyBytes","Add","Sub","Mul","Div","Mod","And","Or","Xor","Shl","Shr","Neg","Not","BitNot","FAdd","FSub","FMul","FDiv","FMod","Cmp","LAnd","LOr","Cast","CallNative","CallScript","CallIndirect","CallCrossModule","FieldAddr","IndexAddr","BoundsCheck","DivOverflowCheck","MakeSlice","StructLitInit","ArrayLitInit","StringDecrypt","DepthCheck","BudgetCheck","CallTargetGuard","StoreAddr","TryCatch","CatchCleanup","CatchEntry","Throw","GcDerefCheck","IntOverflowCheck"};
        const size_t k = size_t(in.op);
        const std::string opn = k < sizeof(names) / sizeof(names[0]) ? names[k] : "op" + std::to_string(k);
        refuse(line, opn, std::string("operation ") + opn + " is not supported");
        break;
    }
    }
}

// The longest call chain, or -1 when the graph is cyclic or has a call the module cannot see. A call through a handle counts as a call of
// every function the handle may reach (imported-memory modules, which check the handle's shape).
int32_t call_graph_depth(const Module& M) {
    if (!M.imp) return thin_call_graph_depth(M.fns);
    return thin_call_graph_depth(M.fns, [&](const ThinInstr& in) { return indirect_candidates(M.fns, in); });
}
// The blocks of `f` that can run when nothing throws: what the terminators reach from the entry. The landing of a handler is not among them.
std::vector<uint8_t> blocks_without_throw(const ThinFunction& f) {
    std::vector<uint8_t> seen(f.blocks.size(), 0);
    if (f.blocks.empty()) return seen;
    std::unordered_map<uint32_t, uint32_t> at;
    for (uint32_t i = 0; i < f.blocks.size(); ++i) at[f.blocks[i].id] = i;
    std::vector<uint32_t> todo{0};
    seen[0] = 1;
    while (!todo.empty()) {
        const ThinTerm& t = f.blocks[todo.back()].term;
        todo.pop_back();
        auto go = [&](uint32_t id) { auto q = at.find(id); if (q != at.end() && !seen[q->second]) { seen[q->second] = 1; todo.push_back(q->second); } };
        if (t.kind == TermKind::Jmp) go(t.target);
        else if (t.kind == TermKind::Branch) { go(t.target); go(t.false_target); }
    }
    return seen;
}
// WebAssembly has no way back into a function that a throw has left, so a program that throws stays on the interpreter. But a handler also
// stands where nobody wrote one: a block with `defer` that calls a function puts one up, in case that function throws (GA-LANG-01). When no
// code that can run without a throw contains one, there never is a first throw: no handler is ever used, and what is left of it is that the
// other back ends count them and trap above MAX_CATCH_DEPTH. Without recursion the most that can be open is known here; with it the module counts.
void plan_handlers(Module& M, int32_t longest_chain) {
    const size_t n = M.fns.size();
    bool any = false, recursion = longest_chain < 0;
    std::vector<std::vector<uint8_t>> live(n);
    for (size_t i = 0; i < n; ++i) {
        live[i] = blocks_without_throw(*M.fns[i]);
        for (size_t bi = 0; bi < live[i].size(); ++bi) if (live[i][bi])
            for (const auto& in : M.fns[i]->blocks[bi].instrs) {
                if (in.op == ThinOp::Throw || in.op == ThinOp::CallCrossModule) return;
                any = any || in.op == ThinOp::TryCatch;
            }
    }
    M.handlers_idle = true;
    if (!any) return;
    bool count = recursion;
    if (!recursion) {
        struct Call { uint32_t callee; int32_t open; };
        std::vector<std::vector<Call>> calls(n);
        std::vector<int32_t> most(n, 0), open_in(n, 0);
        std::vector<uint32_t> callers(n, 0), ready;
        for (size_t i = 0; i < n; ++i) {
            const ThinFunction& f = *M.fns[i];
            std::unordered_map<uint32_t, uint32_t> at;
            for (uint32_t b = 0; b < f.blocks.size(); ++b) at[f.blocks[b].id] = b;
            std::vector<int32_t> in_open(f.blocks.size(), -1);
            std::vector<uint32_t> todo;
            if (!f.blocks.empty()) { in_open[0] = 0; todo.push_back(0); }
            while (!todo.empty()) {   // every way into a block has the same handlers open (em_loader.cpp checks the same rule)
                const uint32_t b = todo.back(); todo.pop_back();
                int32_t open = in_open[b];
                for (const auto& in : f.blocks[b].instrs) {
                    if (in.op == ThinOp::TryCatch) most[i] = std::max(most[i], ++open);
                    else if (in.op == ThinOp::CatchCleanup) open = std::max<int32_t>(0, open - int32_t(in.imm.i > 0 ? in.imm.i : 1));
                    else if (in.op == ThinOp::CallScript) { auto q = M.slot_to_fn.find(in.meta.slot); if (q != M.slot_to_fn.end()) calls[i].push_back({q->second, open}); }
                    else if (in.op == ThinOp::CallIndirect) for (uint32_t c : indirect_candidates(M.fns, in)) calls[i].push_back({c, open});
                }
                const ThinTerm& t = f.blocks[b].term;
                auto go = [&](uint32_t id) { auto q = at.find(id); if (q != at.end() && in_open[q->second] < 0) { in_open[q->second] = open; todo.push_back(q->second); } };
                if (t.kind == TermKind::Jmp) go(t.target);
                else if (t.kind == TermKind::Branch) { go(t.target); go(t.false_target); }
            }
            for (const Call& c : calls[i]) ++callers[c.callee];
        }
        for (uint32_t i = 0; i < n; ++i) if (callers[i] == 0) ready.push_back(i);
        int32_t worst = 0;
        while (!ready.empty()) {   // callers before the functions they call
            const uint32_t i = ready.back(); ready.pop_back();
            worst = std::max(worst, open_in[i] + most[i]);
            for (const Call& c : calls[i]) {
                open_in[c.callee] = std::max(open_in[c.callee], open_in[i] + c.open);
                if (--callers[c.callee] == 0) ready.push_back(c.callee);
            }
        }
        count = worst > context_t::MAX_CATCH_DEPTH;
    }
    if (!count) return;
    // A call from the host starts at 0, also after one that trapped: the call depth says which call that is, so it has to be counted too.
    M.elide_depth = false;
    if (!M.ctx.emit_depth_checks) { M.handlers_idle = false; return; }
    M.g_handlers = 3;
}
// acyclic and shallow enough that no depth check can fire
bool depth_checks_unneeded(const Module& M) {
    const int32_t worst = call_graph_depth(M);
    return worst >= 0 && worst + 1 < M.ctx.max_call_depth - 1;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// the module
// ---------------------------------------------------------------------------------------------------------------------
// The work in three parts, so that a host can have it done in pieces (WasmEmitJob): what has to be known of all functions, one function after the other (read
// first, then emitted), and the sections around them.
namespace {
struct EmitBody { Code code; Bytes locals; FuncType ft; };
}
struct WasmEmitJob::State {
    const std::vector<const ThinFunction*> fns;
    const CodeGenCtx& ctx;
    const WasmEmitOptions opt;
    Module M;
    int32_t imp_worst = -1;
    std::vector<EmitBody> bodies;
    std::vector<bool> fn_ok;
    uint32_t next = 0;
    int begun = 0;     // 1: it is known who calls whom, 2: what the module as a whole needs, too
    bool planned = false, done = false;
    // what reading the functions finds
    std::set<std::string> imports;
    std::vector<std::vector<uint32_t>> text_from;   // for each function those that hand it a text
    bool has_fmod = false;
    State(const std::vector<const ThinFunction*>& f, const CodeGenCtx& c, const WasmEmitOptions& o) : fns(f), ctx(c), opt(o), M(ctx, opt) {}
    void who_calls();
    bool begin();      // false: refused as a whole
    void read(uint32_t i);
    void plan();
    void function(uint32_t i);
    void finish();
};
WasmEmitJob::WasmEmitJob(const std::vector<const ThinFunction*>& fns, const CodeGenCtx& ctx, const WasmEmitOptions& opt) : s_(std::make_unique<State>(fns, ctx, opt)) {}
WasmEmitJob::~WasmEmitJob() = default;
WasmEmitResult& WasmEmitJob::result() { return s_->M.res; }
bool WasmEmitJob::step(const std::function<bool()>& enough) {
    State& S = *s_;
#ifdef EMBER_WASM_MUTANTS
    g_mutant = S.opt.mutant;
#endif
    if (S.done) return true;
    if (S.begun == 0) {
        S.begun = 1;
        S.who_calls();
        if (enough && enough()) return false;
    }
    if (S.begun == 1) {
        S.begun = 2;
        if (!S.begin()) return S.done = true;
        S.text_from.resize(S.fns.size());
        if (enough && enough()) return false;
    }
    if (!S.planned) {
        while (S.next < S.fns.size()) {
            S.read(S.next++);
            if (enough && enough()) return false;
        }
        S.plan();
        S.planned = true; S.next = 0;
        if (enough && enough()) return false;
    }
    while (S.next < S.fns.size()) {
        S.function(S.next++);
        if (enough && enough()) return false;
    }
    S.finish();
    return S.done = true;
}
WasmEmitResult emit_wasm_module(const std::vector<const ThinFunction*>& fns, const CodeGenCtx& ctx, const WasmEmitOptions& opt) {
    WasmEmitJob job(fns, ctx, opt);
    job.step(nullptr);
    return std::move(job.result());
}

void WasmEmitJob::State::who_calls() {
    M.fns = fns;
    M.audio = opt.profile == WasmEmitOptions::Profile::Audio;
    M.imp = opt.memory == WasmEmitOptions::Memory::Imported;
    for (uint32_t i = 0; i < fns.size(); ++i) M.slot_to_fn[fns[i]->slot] = i;
    // The limit is the host's to change after a load, so a module without depth checks records the smallest limit at which none could fire.
    if (M.imp) imp_worst = call_graph_depth(M);
}
bool WasmEmitJob::State::begin() {
    if (M.imp) {
        M.elide_depth = opt.depth_elision && imp_worst >= 0;
        plan_handlers(M, imp_worst);
        if (M.elide_depth) M.min_depth = imp_worst + 3;
        M.budget_addr = opt.budget_addr; M.dlim_addr = opt.depth_limit_addr; M.trap_addr = opt.trap_addr;
        if (opt.refuse_recursion && imp_worst < 0) { M.refuse("module", 0, "recursion", "the call graph recurses (or is not static): no measured stack rule yet, the cart stays on the interpreter"); return false; }
        if (M.audio) { M.refuse("module", 0, "imported_audio", "the audio profile has its own memory"); return false; }
        if (opt.budget_addr == 0 || opt.trap_addr == 0 || opt.stack_size == 0) { M.refuse("module", 0, "imported_options", "imported memory needs budget_addr, trap_addr and a shadow stack"); return false; }
        if (!M.elide_depth && opt.depth_limit_addr == 0) { M.refuse("module", 0, "imported_options", "depth checks are needed and depth_limit_addr is not set"); return false; }
        M.lit_copy.assign(fns.size(), 0);
        if (opt.embed_data) {
            uint32_t at = (opt.rodata_base + 15u) & ~15u;
            for (const ThinFunction* f : fns) { M.rod_pos.push_back(at); at += (uint32_t(f->rodata.size()) + 15u) & ~15u; }
            M.rod_end = at;
        }
    } else {
        M.elide_depth = opt.depth_elision && depth_checks_unneeded(M);
        plan_handlers(M, call_graph_depth(M));
    }

    // memory plan
    const uint32_t gsize = opt.globals_image ? uint32_t(opt.globals_image->size()) : 0;
    M.globals_size = gsize;
    if (M.imp) {
        M.globals_base = opt.globals_addr ? opt.globals_addr : uint32_t(ctx.globals_base);
        M.stack_limit = opt.stack_base;
    } else {
        M.globals_base = M.audio ? kHostEnd : wasm_layout::kReserved;
        M.globals_base = (M.globals_base + 15u) & ~15u;
        M.stack_limit = (M.globals_base + gsize + 15u) & ~15u;
    }
    M.res.globals_base = M.globals_base;

    // $trap is helper 0
    {
        Helper h;
        h.name = "$trap"; h.ft = FuncType{{I32, I64, I64}, {}};
        const int32_t rec = int32_t(M.imp ? M.trap_addr : wasm_layout::kTrapRecord);
        h.body = [rec](Code& c) {
            c.i32c(rec); c.local_get(0); c.mem(op::i32_store, 2, 0);
            c.i32c(rec); c.local_get(1); c.mem(op::i64_store, 3, 8);
            c.i32c(rec); c.local_get(2); c.mem(op::i64_store, 3, 16);
            c.op(op::unreachable);
        };
        M.add_helper(std::move(h));
    }

    return true;
}

// One function read through before any is emitted: which natives it calls (the imports take the lowest function indices, so all of them have to be known first), and
// whether a string literal of its own may have to be copied: it writes through a pointer, or hands a text to something that may.
void WasmEmitJob::State::read(uint32_t i) {
    const auto text = [&](const Type* t) { return MUT(23) ? (t && t->is_slice && t->elem && t->elem->byte_size() == 1) : holds_text(t, ctx.structs); };
    for (const auto& b : fns[i]->blocks) for (const auto& in : b.instrs) {
        if (in.op == ThinOp::CallNative) {
            const NativeInfo& ni = classify_native(M, in.meta.native_name, fns[i]->name.c_str(), in.loc.line);
            if (ni.kind == NK::Import) imports.insert(in.meta.native_name);
        }
        if (!M.imp) continue;
        if (in.op == ThinOp::FMod) has_fmod = true;   // the remainder of a float division is C's fmod, which the host provides exactly
        if (in.op == ThinOp::StoreAddr || (in.op == ThinOp::StoreFrame && in.src2 != 0) || (in.op == ThinOp::CopyBytes && in.dst != 0)) M.lit_copy[i] = 1;
        else if (in.op == ThinOp::CallNative) {
            const NativeSig* sg = nullptr;
            if (ctx.natives) { auto q = ctx.natives->find(in.meta.native_name); if (q != ctx.natives->end()) sg = &q->second; }
            if (!sg) M.lit_copy[i] = 1;   // unknown: assume it writes
            else if (!sg->slice_readonly && !MUT(16)) for (const Type& p : sg->params) if (MUT(23) ? p.is_slice : holds_text(&p, ctx.structs)) M.lit_copy[i] = 1;
        } else if ((in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect) && std::any_of(in.arg_types.begin(), in.arg_types.end(), text)) {   // it copies when one that it hands a text to does
            if (in.op == ThinOp::CallIndirect) { for (uint32_t c : indirect_candidates(M.fns, in)) text_from[c].push_back(i); continue; }
            const auto q = M.slot_to_fn.find(in.meta.slot);
            if (q != M.slot_to_fn.end()) text_from[q->second].push_back(i);
        }
    }
}

// what has been read, put together
void WasmEmitJob::State::plan() {
    if (M.imp) {
        std::vector<uint32_t> todo;
        for (uint32_t i = 0; i < fns.size(); ++i) if (M.lit_copy[i]) todo.push_back(i);
        while (!todo.empty()) {
            const uint32_t c = todo.back(); todo.pop_back();
            for (uint32_t i : text_from[c]) if (!M.lit_copy[i]) { M.lit_copy[i] = 1; todo.push_back(i); }
        }
        for (auto x : M.lit_copy) M.res.literal_copies += x;
        if (has_fmod) imports.insert("$fmod");
    }
    M.import_names.assign(imports.begin(), imports.end());
    std::sort(M.import_names.begin(), M.import_names.end());
    if (M.imp) { auto q = std::find(M.import_names.begin(), M.import_names.end(), "$fmod"); if (q != M.import_names.end()) M.fmod_import = uint32_t(q - M.import_names.begin()); }
    M.n_imports = uint32_t(M.import_names.size());
    M.trap_helper = M.helper_fn_index(0);   // $trap is the first helper
    for (const auto& n : M.import_names) M.res.imports.push_back("ember." + n);
    M.res.native_imports = M.res.imports;
    // helpers registered by classify_native have final indices only now: the $trap helper is index 0 of the helpers, and the
    // script functions come before every helper. The helper table is complete once every function has been emitted, but a
    // helper's function index depends only on its position, which add_helper fixed in discovery order. Discovery order
    // above is deterministic (IR order), so it is stable.

    bodies.resize(fns.size());
    fn_ok.assign(fns.size(), true);
}

void WasmEmitJob::State::function(uint32_t i) {
    FnEmit fe(M, *fns[i], i);
    Bytes locals;
    Code body;
    if (!fe.emit(body, locals)) { fn_ok[i] = false; return; }
    bodies[i].code = std::move(body); bodies[i].locals = std::move(locals); bodies[i].ft = fe.ftype;
}

void WasmEmitJob::State::finish() {
    Module& M = this->M;
    const uint32_t gsize = M.globals_size;
    if (M.imp) {   // what a host needs to warm each function up (see WasmEmitResult)
        M.res.fn_param_types.resize(fns.size());
        M.res.fn_warm_safe.assign(fns.size(), 0);
        for (uint32_t i = 0; i < fns.size(); ++i) {
            if (!fn_ok[i]) continue;
            for (uint8_t t : bodies[i].ft.params) M.res.fn_param_types[i] += t == I64 ? 'I' : (t == F32 ? 'F' : (t == F64 ? 'D' : 'i'));
            // The entry check comes after the prologue (shadow frame only) unless the first block has its own BudgetCheck: then
            // only operations that touch no memory but the frame may come before it.
            bool safe = M.ctx.emit_budget_checks && !fns[i]->blocks.empty();
            if (safe)
                for (const auto& in : fns[i]->blocks[0].instrs) {
                    if (in.op == ThinOp::BudgetCheck) break;
                    switch (in.op) {
                    case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool: case ThinOp::ConstStringRef: case ThinOp::Move:
                    case ThinOp::LoadFrame: case ThinOp::StoreFrame: case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::And:
                    case ThinOp::Or: case ThinOp::Xor: case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
                    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::Cmp: case ThinOp::Cast: case ThinOp::FieldAddr:
                    case ThinOp::MakeSlice: case ThinOp::StringDecrypt: case ThinOp::DepthCheck:
                        break;
                    default: safe = false; break;
                    }
                    if (!safe) break;
                }
            M.res.fn_warm_safe[i] = safe ? 1 : 0;
        }
    }
    // shadow stack size: the configured size, or enough for max_call_depth frames of the largest function when that is more
    // (so a program the native backends run within the call-depth limit does not fail here), capped at 256 MiB; the prologue
    // check turns anything beyond that into a StackOverflow trap.
    if (M.imp) {
        M.stack_top = (opt.stack_base + opt.stack_size) & ~15u;
        M.res.max_frame = M.max_frame_R;
        M.res.depth_elided = M.elide_depth; M.res.min_call_depth = M.min_depth;
        if (M.elide_depth) {
            M.res.stack_need = M.max_frame_R * uint32_t(imp_worst + 1);
            if (M.res.stack_need > opt.stack_size) M.refuse("module", 0, "stack_size", "the call path needs " + std::to_string(M.res.stack_need) + " bytes of shadow stack and " + std::to_string(opt.stack_size) + " were given");
        } else {
            // depth checks stay: the deepest legal chain is the largest frame times the depth limit
            const uint64_t need = uint64_t(M.max_frame_R) * uint64_t(ctx.max_call_depth > 0 ? ctx.max_call_depth : 0);
            M.res.stack_need = need > 0xffffffffull ? 0xffffffffu : uint32_t(need);
            if (need > opt.stack_size) M.refuse("module", 0, "stack_size", "the call path needs " + std::to_string(need) + " bytes of shadow stack and " + std::to_string(opt.stack_size) + " were given");
        }
        uint32_t top = M.stack_top;
        if (opt.embed_data) { top = std::max(top, M.rod_end); top = std::max(top, M.globals_base + gsize); }
        M.pages = (top + 65535u) / 65536u;
        M.res.memory_pages = M.pages;
    } else {
        uint64_t need = uint64_t(M.max_frame_R) * uint64_t(ctx.max_call_depth > 0 ? ctx.max_call_depth : 0);
        if (need > (256ull << 20)) need = 256ull << 20;
        const uint64_t sb = need > opt.stack_bytes ? need : opt.stack_bytes;
        const uint32_t total = M.stack_limit + ((uint32_t(sb) + 15u) & ~15u);
        M.pages = (total + 65535u) / 65536u;
        M.stack_top = M.pages * 65536u;
        M.res.memory_pages = M.pages;
    }
    // the audio entry points (exported wrappers) need the process functions' types
    auto find_fn = [&](const std::string& n) -> int {
        for (uint32_t i = 0; i < fns.size(); ++i) if (fns[i]->name == n) return int(i);
        return -1;
    };
    if (!M.res.refusals.empty()) return;   // refusal: no bytes, every reason listed

    // helper bodies are generated lazily by classify_native; the wrappers add more
    std::vector<std::pair<std::string, uint32_t>> exports;     // function exports
    std::vector<Helper> wrappers;
    if (M.audio) {
        int p32 = find_fn("process_f32"); if (p32 < 0) p32 = find_fn("process");
        if (p32 < 0) { M.refuse("module", 0, "no_process", "the audio profile needs process_f32(ctx, frames)"); return; }
        auto wrap = [&](const char* nm, int target, bool f64) {
            (void)f64;
            Helper h; h.name = nm; h.ft = FuncType{{I32}, {I32}};
            const uint32_t idx = M.script_index(uint32_t(target));
            h.body = [&M, idx](Code& c) {
                // frames above ember_max_frames would run the sample helpers past the channel buffers: refuse (nonzero return)
                c.local_get(0); c.i32c(int32_t(kMaxFrames)); c.op(op::i32_gt_u); c.if_void(); c.i32c(1); c.op(op::return_); c.end();
                // budget = frames * 200000; depth = 0; sp = top; ctx.block_size = frames; process(ctx, frames)
                c.local_get(0); c.op(op::i64_extend_i32_u); c.i64c(200000); c.op(op::i64_mul); c.global_set(Module::G_BUDGET);
                c.i32c(0); c.global_set(Module::G_DEPTH);
                c.i32c(int32_t(M.stack_top)); c.global_set(Module::G_SP);
                c.i32c(kCtxAddr); c.local_get(0); c.op(op::i64_extend_i32_u); c.mem(op::i64_store, 3, uint32_t(audio_abi::kBlockSize));
                c.i64c(kCtxAddr); c.local_get(0); c.op(op::i64_extend_i32_u); c.call(idx);
                c.i32c(0);
            };
            wrappers.push_back(std::move(h));
        };
        wrap("ember_block", p32, false);
        const int p64 = find_fn("process_f64");
        if (p64 >= 0) wrap("ember_block64", p64, true);
        const int sv = find_fn("save_state");
        if (sv >= 0) {
            Helper h; h.name = "ember_save"; h.ft = FuncType{{}, {I32}};
            const uint32_t idx = M.script_index(uint32_t(sv));
            h.body = [&M, idx](Code& c) {
                c.i64c(200000LL * kMaxFrames); c.global_set(Module::G_BUDGET); c.i32c(0); c.global_set(Module::G_DEPTH);
                c.i32c(int32_t(M.stack_top)); c.global_set(Module::G_SP);
                c.call(idx); c.op(op::i32_wrap_i64);
            };
            wrappers.push_back(std::move(h));
        }
        const int ld = find_fn("load_state");
        if (ld >= 0) {
            Helper h; h.name = "ember_load"; h.ft = FuncType{{I32, I32}, {}};
            const uint32_t idx = M.script_index(uint32_t(ld));
            h.body = [&M, idx](Code& c) {
                c.i64c(200000LL * kMaxFrames); c.global_set(Module::G_BUDGET); c.i32c(0); c.global_set(Module::G_DEPTH);
                c.i32c(int32_t(M.stack_top)); c.global_set(Module::G_SP);
                c.local_get(0); c.op(op::i64_extend_i32_u); c.local_get(1); c.op(op::i64_extend_i32_u); c.call(idx);
            };
            wrappers.push_back(std::move(h));
        }
    }
    const uint32_t n_script = uint32_t(fns.size());
    const uint32_t n_help = uint32_t(M.helpers.size());

    // ----- sections -----
    Bytes out = {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00};
    // types: gather in a deterministic order: imports, script functions, helpers, wrappers
    std::vector<uint32_t> import_types, fn_types, helper_types, wrapper_types;
    for (const auto& n : M.import_names) import_types.push_back(M.type_index(n == "$fmod" ? FuncType{{F64, F64}, {F64}} : M.natives[n].ft));
    for (uint32_t i = 0; i < n_script; ++i) fn_types.push_back(M.type_index(bodies[i].ft));
    for (const auto& h : M.helpers) helper_types.push_back(M.type_index(h.ft));
    for (const auto& h : wrappers) wrapper_types.push_back(M.type_index(h.ft));
    {
        Bytes s; put_uleb(s, M.types.types.size());
        for (const auto& t : M.types.types) {
            put_u8(s, 0x60);
            put_uleb(s, t.params.size()); for (auto p : t.params) put_u8(s, p);
            put_uleb(s, t.results.size()); for (auto r : t.results) put_u8(s, r);
        }
        put_section(out, 1, s);
    }
    if (!M.import_names.empty() || M.imp) {
        Bytes s; put_uleb(s, M.import_names.size() + (M.imp ? 1 : 0));
        for (size_t i = 0; i < M.import_names.size(); ++i) {
            put_name(s, "ember"); put_name(s, M.import_names[i]); put_u8(s, 0x00); put_uleb(s, import_types[i]);
        }
        if (M.imp) { put_name(s, "env"); put_name(s, "memory"); put_u8(s, 0x02); put_u8(s, 0x00); put_uleb(s, 0); }   // the host's memory, no minimum
        put_section(out, 2, s);
    }
    {
        Bytes s; put_uleb(s, n_script + n_help + wrappers.size());
        for (auto t : fn_types) put_uleb(s, t);
        for (auto t : helper_types) put_uleb(s, t);
        for (auto t : wrapper_types) put_uleb(s, t);
        put_section(out, 3, s);
    }
    if (!M.imp) {   // memory: one, fixed size
        Bytes s; put_uleb(s, 1); put_u8(s, 0x01); put_uleb(s, M.pages); put_uleb(s, M.pages);
        put_section(out, 5, s);
    }
    {   // globals: budget i64, depth i32, sp i32, then the audio addresses
        std::vector<std::pair<std::string, uint32_t>> consts;
        if (M.audio) consts = {{"ember_ctx", kCtxAddr}, {"ember_in", kInBuf}, {"ember_out", kOutBuf}, {"ember_params", kParamsAddr},
                               {"ember_changes", kChangesAddr}, {"ember_events", kEventsAddr}, {"ember_max_frames", kMaxFrames},
                               {"ember_channel_stride", kChannelStride}, {"ember_max_params", kMaxParams}, {"ember_max_changes", kMaxChanges},
                               {"ember_max_events", kMaxEvents}, {"ember_desc", kDescAddr}, {"ember_scratch", kScratchAddr},
                               {"ember_scratch_cap", kScratchCap}};
        const uint32_t n_counters = M.g_handlers != UINT32_MAX ? 4 : 3;
        Bytes s; put_uleb(s, n_counters + consts.size());
        put_u8(s, I64); put_u8(s, 0x01); put_u8(s, op::i64_const); put_sleb(s, 0); put_u8(s, op::end);
        put_u8(s, I32); put_u8(s, 0x01); put_u8(s, op::i32_const); put_sleb(s, 0); put_u8(s, op::end);
        put_u8(s, I32); put_u8(s, 0x01); put_u8(s, op::i32_const); put_sleb(s, int32_t(M.stack_top)); put_u8(s, op::end);
        if (n_counters == 4) { put_u8(s, I32); put_u8(s, 0x01); put_u8(s, op::i32_const); put_sleb(s, 0); put_u8(s, op::end); }   // g_handlers
        for (auto& c : consts) { put_u8(s, I32); put_u8(s, 0x00); put_u8(s, op::i32_const); put_sleb(s, int32_t(c.second)); put_u8(s, op::end); }
        put_section(out, 6, s);
        // exports
        Bytes e;
        std::vector<std::pair<std::string, std::pair<uint8_t, uint32_t>>> ex;   // name -> (kind, index)
        if (!M.imp) { ex.push_back({"memory", {0x02, 0}}); ex.push_back({"ember_budget", {0x03, 0}}); }
        ex.push_back({"ember_depth", {0x03, 1}});
        ex.push_back({"ember_sp", {0x03, 2}});
        for (size_t i = 0; i < consts.size(); ++i) ex.push_back({consts[i].first, {0x03, uint32_t(n_counters + i)}});
        if (M.audio) {
            for (size_t i = 0; i < wrappers.size(); ++i) ex.push_back({wrappers[i].name, {0x00, M.n_imports + n_script + n_help + uint32_t(i)}});
        } else {
            for (uint32_t i = 0; i < n_script; ++i) {
                bool want = opt.exports.empty() || std::find(opt.exports.begin(), opt.exports.end(), fns[i]->name) != opt.exports.end();
                if (want) ex.push_back({fns[i]->name, {0x00, M.script_index(i)}});
            }
        }
        put_uleb(e, ex.size());
        for (auto& x : ex) { put_name(e, x.first); put_u8(e, x.second.first); put_uleb(e, x.second.second); }
        put_section(out, 7, e);
    }
    {   // code
        Bytes s; put_uleb(s, n_script + n_help + wrappers.size());
        auto add_body = [&](const Bytes& locals, const Bytes& code_bytes) {
            Bytes b = locals; b.insert(b.end(), code_bytes.begin(), code_bytes.end());
            put_uleb(s, b.size()); s.insert(s.end(), b.begin(), b.end());
        };
        for (uint32_t i = 0; i < n_script; ++i) add_body(bodies[i].locals, bodies[i].code.b);
        auto emit_helper = [&](const Helper& h) {
            Code c; h.body(c); c.end();
            Bytes locals;
            const uint32_t np = uint32_t(h.ft.params.size());
            (void)np;
            std::vector<uint8_t> extra = h.extra_locals;
            put_uleb(locals, extra.size());
            for (uint8_t t : extra) { put_uleb(locals, 1); put_u8(locals, t); }
            add_body(locals, c.b);
        };
        for (const auto& h : M.helpers) emit_helper(h);
        for (const auto& h : wrappers) emit_helper(h);
        put_section(out, 10, s);
    }
    {   // data
        std::vector<std::pair<uint32_t, Bytes>> segs;
        if (M.audio) {
            // the AudioContext skeleton and the channel pointer tables
            Bytes ctxb(audio_abi::kContextSize, 0);
            auto set64 = [&](int32_t off, int64_t v) { for (int i = 0; i < 8; ++i) ctxb[size_t(off) + i] = uint8_t(uint64_t(v) >> (8 * i)); };
            set64(audio_abi::kSamplePrecision, 32); set64(audio_abi::kNumInputChannels, 1); set64(audio_abi::kNumOutputChannels, 1);
            set64(audio_abi::kInputBufferPtr, kInPtrs); set64(audio_abi::kOutputBufferPtr, kOutPtrs);
            set64(audio_abi::kParameterValuesPtr, kParamsAddr); set64(audio_abi::kParameterChangesPtr, kChangesAddr);
            set64(audio_abi::kEventsPtr, kEventsAddr); set64(audio_abi::kSampleRate, 48000);
            segs.push_back({kCtxAddr, ctxb});
            Bytes tabs(32, 0);
            auto setp = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) tabs[at + i] = uint8_t(v >> (8 * i)); };
            setp(0, kInBuf); setp(8, kInBuf + kChannelStride); setp(16, kOutBuf); setp(24, kOutBuf + kChannelStride);
            segs.push_back({kInPtrs, tabs});
        }
        if (opt.globals_image && (!M.imp || opt.embed_data)) {
            // only the non-zero runs; memory starts zeroed
            const auto& g = *opt.globals_image;
            size_t i = 0;
            while (i < g.size()) {
                while (i < g.size() && g[i] == 0) ++i;
                if (i >= g.size()) break;
                size_t j = i, last = i;
                while (j < g.size() && (j - last) < 32) { if (g[j] != 0) last = j; ++j; }
                segs.push_back({M.globals_base + uint32_t(i), Bytes(g.begin() + i, g.begin() + last + 1)});
                i = last + 1;
            }
        }
        if (M.imp && opt.embed_data)   // the string literals, where each function's code expects them
            for (uint32_t i = 0; i < n_script; ++i) if (!fns[i]->rodata.empty()) segs.push_back({M.rod_pos[i], Bytes(fns[i]->rodata.begin(), fns[i]->rodata.end())});
        if (!segs.empty()) {
            Bytes s; put_uleb(s, segs.size());
            for (auto& sg : segs) {
                put_u8(s, 0x00); put_u8(s, op::i32_const); put_sleb(s, int32_t(sg.first)); put_u8(s, op::end);
                put_uleb(s, sg.second.size()); s.insert(s.end(), sg.second.begin(), sg.second.end());
            }
            put_section(out, 11, s);
        }
    }
    if (opt.meta) {   // custom section: the metadata
        std::string j = "{\"profile\":\"" + std::string(M.audio ? "audio" : "script") + "\",\"abi\":1,\"trap_record\":" + std::to_string(M.imp ? M.trap_addr : wasm_layout::kTrapRecord) +
                        ",\"globals_base\":" + std::to_string(M.globals_base) + ",\"globals_size\":" + std::to_string(gsize) +
                        ",\"stack_top\":" + std::to_string(M.stack_top) + ",\"depth_elided\":" + (M.elide_depth ? "true" : "false") +
                        ",\"max_call_depth\":" + std::to_string(ctx.max_call_depth) + ",\"imports\":[";
        for (size_t i = 0; i < M.import_names.size(); ++i) j += (i ? ",\"" : "\"") + json_escape(M.import_names[i]) + "\"";
        j += "],\"sites\":[";
        for (size_t i = 0; i < M.res.sites.size(); ++i) {
            const auto& st = M.res.sites[i];
            if (i) j += ",";
            j += "[" + std::to_string(st.reason) + ",\"" + json_escape(st.detail) + "\",\"" + json_escape(st.fn) + "\"," + std::to_string(st.line) + "," +
                 std::to_string(st.col) + "," + (st.has_operands ? "1" : "0") + "]";
        }
        j += "]";
        if (M.imp) {
            j += ",\"memory\":\"imported\",\"budget_addr\":" + std::to_string(M.budget_addr) + ",\"depth_limit_addr\":" + std::to_string(M.dlim_addr) +
                 ",\"min_call_depth\":" + std::to_string(M.min_depth) + ",\"max_frame\":" + std::to_string(M.max_frame_R) + ",\"pages\":" + std::to_string(M.pages);
        }
        if (!opt.extra_meta.empty()) j += "," + opt.extra_meta;
        j += "}";
        Bytes s; put_name(s, "ember.meta"); s.insert(s.end(), j.begin(), j.end());
        put_section(out, 0, s);
    }
    M.res.bytes = std::move(out);
}

}  // namespace ember
