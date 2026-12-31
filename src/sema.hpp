// ember sema - name resolution + type check (docs/spec/COMPILER_PIPELINE.md Section 4).
// Scoped for the first running version: primitives, calls, operators
// with literal-type-adaptation (docs/spec/TYPE_SYSTEM.md Section 6 - literals adopt the
// other operand's type if the value fits; variables stay strict per Section 7).
#pragma once
#include "ast.hpp"
#include "module_layout.hpp"  // Red 7: DispatchMode for ModuleExport (keyed/legacy target classification)
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>

namespace ember {

struct SemaError { std::string msg; uint32_t line; uint32_t col; };

// v0.5 cross-module export entry (docs/MODULES.md §5). A linked module exposes its
// functions by name + signature + slot. The host builds this table from the
// ModuleRegistry's registered modules; sema resolves `mod::fn` against it.
// `module_id` is the registry id (baked into the call site by codegen); `slot`
// is the fn's slot in that module's dispatch table. If a module/fn isn't in the
// table, sema marks the call `cross_module_unresolved` (deferred trap — the
// module may register later, docs/MODULES.md §5 step 1/3).
struct ModuleExport {
    std::string fn_name;
    Type ret;
    std::vector<Type> params;
    uint32_t module_id = 0;
    int slot = -1;
    bool unknown_sig = false;  // v1 .em ABI-trusted export: format has no sigs; sema skips arg/return checks
    // Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.7): the target
    // module's dispatch mode. The linker sets this when building exports from
    // a registered module's published record (Keyed) or its legacy single
    // count (Identity). Sema stamps it on CallExpr/FnHandleExpr so codegen
    // can emit the correct cross-module call path (keyed resolve vs legacy
    // registry-hop) and reject a legacy caller linking to a keyed target.
    // Default Identity (backward compat: pre-Red-7 modules are identity).
    DispatchMode dispatch_mode = DispatchMode::Identity;
    // Security audit F19: struct identity across modules is STRUCTURAL, not
    // nominal. For every by-value struct name mentioned (recursively) in this
    // export's params/ret, the exporting module's layout fingerprint
    // (struct_layout_fingerprint below, computed from ITS StructLayoutTable).
    // Sema rejects a cross-module call/handle whose signature mentions a
    // struct with no fingerprint here or whose fingerprint differs from the
    // importer's own layout of that name - a same-named struct with a
    // different layout would otherwise forge slices / overflow frames.
    std::unordered_map<std::string, uint64_t> struct_fingerprints;
};
// module_alias -> list of exported fns. Host populates from the registry.
using ModuleExportTable = std::unordered_map<std::string, std::vector<ModuleExport>>;

// A registered native function signature (host-side; mirrors NativeFn
// from docs/spec/BINDING_API.md but sema only needs the type info + fn ptr).
//
// `retains` (slice-escape safety Stage 2, C3): does this native RETAIN a slice
// pointer it receives past the call (store it in a host-side data structure
// that outlives the call), or does it COPY/consume the bytes and drop the ptr?
// Default false = copying/consuming (the only shipped slice-taking native,
// string_from_slice, copies the bytes into a host-owned std::string and
// returns a handle — it does NOT retain the ptr). Sema rejects a stack-backed
// slice (a ViewExpr over a fixed array, or an encrypted StringLit temp) passed
// to a `retains=true` native, because the backing frame dies before the
// retained use and the ptr would dangle. A copying native (retains=false) is
// allowed — the bytes are copied out during the call, before the frame dies.
// No shipped native retains a slice ptr today, so C3 is "accidentally safe";
// this field is the annotation surface a future retaining native sets to true
// to get the guard. See demo/SLICE_ESCAPE_SAFETY_INVESTIGATION.md §5.4/§6.3.
// A native the JIT emitters may replace with inline code (only when the compile asks for it: CodeGenCtx::audio). The
// extension that registers the native sets it; a host that binds its own function to the same name replaces the whole
// NativeSig, so the marker never outlives the function it describes.
enum class NativeIntrinsic : uint8_t {
    None = 0,
    AudioLoadF32, AudioStoreF32, AudioLoadF64, AudioStoreF64,   // ext_audio's audio_load_sample / audio_store_sample (+_f64)
    // ext_math's natives that one machine instruction (or two) can replace, with the native's exact result for every input
    // (CodeGenCtx::audio.mathops; ARM64 only: the other emitters call the native as before)
    MathSqrtF32, MathSqrtF64, MathAbsF32, MathAbsF64, MathAbsI64, MathFloorF32, MathFloorF64,
    MathMinF32, MathMaxF32, MathMinF64, MathMaxF64, MathMinI64, MathMaxI64,
};
inline bool is_math_intrinsic(NativeIntrinsic k) { return k >= NativeIntrinsic::MathSqrtF32; }

struct NativeSig {
    std::string name;
    void* fn_ptr = nullptr;
    Type ret;
    std::vector<Type> params;
    uint32_t permission = 0;
    bool retains = false;  // C3: may this native retain a slice ptr past the call?
    NativeIntrinsic intrinsic = NativeIntrinsic::None;   // see NativeIntrinsic
    // True when the native only READS through its slice parameters. A false (the default) means it may write, so a string
    // literal passed to it must be a private copy (the WebAssembly emitter's rule, plan_WASM_BACKEND.md 12.4).
    bool slice_readonly = false;
    // True when the host KNOWS the native writes through a slice parameter (the console's blob_load and vox_pack): passing const data, or
    // the key of a map walk, is then an error and not only a warning.
    bool slice_written = false;
    bool weak = false;     // yields to a script fn of the same name in the caller's namespace (a native added after scripts were published)
    bool no_gc = false;    // provably cannot reach the GC (no alloc, collect, write barrier, or script callback); skips GC roots across calls
};

// Operator-overload registry: (type_name, operator) -> native fn ptr + sig.
// Host registers overloads for a type (e.g. "vec3" + Add -> vec3_add).
// Sema rewrites `v1 + v2` (where v1/v2 are typed as the registered type)
// into a native call to the overload fn. (docs/spec/BINDING_API.md Section 3 / docs/spec/TYPE_SYSTEM.md Section 7)
struct OpOverload {
    void* fn_ptr = nullptr;
    std::string fn_name;
    Type ret;
    std::vector<Type> params;
};
struct OpOverloadTable {
    // key: (type_name, BinExpr::Op as int)
    std::unordered_map<std::string, OpOverload> entries;
    std::string key(const std::string& type_name, int op) const {
        return type_name + "\x01" + std::to_string(op);
    }
    void register_op(const std::string& type_name, int op, OpOverload o) {
        entries[key(type_name, op)] = std::move(o);
    }
    const OpOverload* find(const std::string& type_name, int op) const {
        auto it = entries.find(key(type_name, op));
        return it != entries.end() ? &it->second : nullptr;
    }
};

// Ember struct value types: fields are tightly packed in declaration order
// with no alignment or trailing padding. Nested structs/fixed arrays use their
// recursively computed Ember sizes. These are not host-C aggregate layouts.
// GA-LANG-13: metadata for a payload enum (tagged union) variant and its
// packed fields, stored on its synthetic backing StructLayout
// `{ __tag: <tag_type>, __payload: u8[max_payload] }`.
struct PayloadVariantFieldLayout {
    std::string name;
    const Type* ty = nullptr;
    int32_t rel_offset = 0;   // byte offset relative to payload_off (tag_size)
};
struct PayloadVariantLayout {
    std::string name;
    int64_t tag = 0;          // dense 0..N-1 discriminant
    int32_t payload_size = 0;
    std::vector<PayloadVariantFieldLayout> fields;
    const PayloadVariantFieldLayout* find_field(const std::string& fname) const {
        for (const auto& f : fields) if (f.name == fname) return &f;
        return nullptr;
    }
};

inline std::string payload_variant_basename(const std::string& qualified) {
    size_t pos = qualified.rfind("::");
    return pos == std::string::npos ? qualified : qualified.substr(pos + 2);
}

struct StructFieldLayout { const Type* ty; int32_t offset; };
struct StructLayout {
    int32_t size = 0;
    // The struct's alignment requirement in bytes. Script-declared structs
    // use packed declaration-order layout with alignment 1 (no padding);
    // host-registered structs (register_struct in binding_builder.hpp) carry
    // their computed C++ natural alignment. The ABI classifier
    // (dispatch_abi.hpp) encodes this so two aggregates with identical size
    // but different alignment (packed vs C++-aligned) produce distinct
    // fingerprints. Defaults to 1 so existing script-struct behavior is
    // unchanged; no existing code reads this field.
    uint32_t alignment = 1;
    std::vector<std::string> field_names;   // declaration order
    std::unordered_map<std::string, StructFieldLayout> fields;
    // Host-registered structs own their field Types via shared_ptrs so the
    // const Type* pointers in `fields` remain valid for the table's lifetime.
    // Script-declared structs don't need this (their Types live in Program).
    std::vector<std::shared_ptr<Type>> owned_field_types;
    // GA-LANG-13: synthetic backing layout metadata for payload enums.
    bool is_payload_enum = false;
    int32_t tag_size = 0;
    Prim tag_prim = Prim::I32;
    int32_t payload_off = 0;
    std::vector<PayloadVariantLayout> variants;
    const PayloadVariantLayout* find_variant(const std::string& name_or_qualified) const {
        std::string vname = payload_variant_basename(name_or_qualified);
        for (const auto& v : variants) if (v.name == vname) return &v;
        return nullptr;
    }
};
using StructLayoutTable = std::unordered_map<std::string, StructLayout>;

// Security audit F19: a structural fingerprint of struct `name`'s layout in
// `structs` (size, alignment, ordered field names/offsets/types, recursing
// into nested by-value structs and array elements). 0 if `name` is not in
// the table. Exporters fill ModuleExport::struct_fingerprints with it; sema
// compares against the importer's own table.
uint64_t struct_layout_fingerprint(const std::string& name, const StructLayoutTable& structs);
// Fill `exp.struct_fingerprints` for every by-value struct its signature
// mentions, from the exporting module's table.
void fill_export_struct_fingerprints(ModuleExport& exp, const StructLayoutTable& structs);

// Compute every struct's field layout from Program::structs. Called by the
// host right after parsing - the result feeds both sema (FieldExpr/StructLit
// type-checking) and codegen (frame sizing, field addressing), so it must
// exist before either runs.
//
// `host` (optional, security audit F48): the host's by-value struct table
// (register_struct entries). When given, script layouts are computed against
// it and the returned table is the merge of both - the safe order is
// register_struct into a table FIRST, then build_struct_layouts(prog, &table).
// Without it a script field of a host struct type is sized as an 8-byte
// handle; sema then rejects any script struct whose layout disagrees with
// the final table, so the old build-then-register order fails closed.
StructLayoutTable build_struct_layouts(const Program& prog, const StructLayoutTable* host = nullptr);

// Shared helper (single source of truth for precise GC): append every byte
// offset (relative to `base_off`) within a value of type `t` that holds a
// managed GC heap pointer (`*T` at +0, `lambda` env_ptr at +8, recursively
// traversing by-value structs and fixed arrays). Used for GcFrameMap slots,
// GcGlobalRoots descriptors, and `new T` RefMaps.
void collect_gc_ref_offsets(const Type* t, int32_t base_off,
                            const StructLayoutTable* structs,
                            std::vector<int32_t>& out, int depth = 0);

// Const-expression folders (used by sema's bounds/assert folding; exported for
// global-initializer evaluation at load). Each returns true + sets `out` if `e`
// folds to a literal constant of the matching type; false if it's a genuine
// runtime value (Ident/CallExpr/etc). Mirrors codegen's fold exactly so a
// folded value matches what the runtime path would compute (sema.cpp comment).
// `checked` (D2, --debug): an overflowing signed + - * / neg at the node's type
// is NOT folded (returns false), so the run-time check traps instead.
bool try_eval_const_i64(const Expr& e, int64_t& out, bool checked = false);
bool try_eval_const_f32(const Expr& e, float& out);
bool try_eval_const_f64(const Expr& e, double& out);
bool try_eval_const_bool(const Expr& e, bool& out, bool checked = false);

// Compile-time work limits of sema's whole-program pre-passes. Hosts never
// need to pass this: the defaults ARE the fail-closed limits. A zero field
// keeps its default; tests set a small value to drive the limit path with a
// small program (RV-frontend-0).
struct SemaLimits {
    // Metered step budget of the slice borrow/retain pre-pass (0 = default:
    // the larger of 2^23 steps and 64 steps per AST node of the program's
    // functions; see compute_borrow_retain in sema.cpp). A program needing
    // more is a compile error naming the limit.
    uint64_t borrow_retain_steps = 0;
    // Tier 3 GC: when true (--gc-env / CodeGenCtx::use_gc_env), escaping
    // by-reference lambda captures (`fn[&x]`) are backed by GC-allocated
    // shared mutable cells and are ALLOWED to escape their creating frame
    // (marks FuncDecl::lambda_env_escapes instead of rejecting at sema time).
    // Default false preserves strict stack-env rejection in non-GC builds.
    bool gc_env = false;
    // GA-SAFE-02: `ember_cli --strict-globals`. A non-const global initializer
    // that cannot be folded at load (a call, another mutable global, an
    // expression sema could not fold) starts at zero/null; that is always a
    // warning, and an error under this flag. The default stays a warning until
    // in-tree carts and tests are audited and the default is flipped.
    bool strict_globals = false;
    // --debug: signed + - * neg ++ -- += -= *= trap IntegerOverflow at run
    // time. Sema keeps it so constant evaluation can follow the same policy.
    // EMBEDDERS: this MUST equal CodeGenCtx::checked_arith (codegen.hpp) for the
    // same compile. Setting only one gives mixed semantics (the compile-time
    // folders wrap while run-time code traps, or the reverse). ember_cli sets both
    // from --debug; a host with its own pipeline should copy one bool to both.
    bool checked_arith = false;
    // One type object for every bare number type of the program instead of one for each literal: less memory and time for a large program. Off by
    // default because the IR passes (cse, gvn) take two values for the same only when their type OBJECTS are the same: with it they find more, and
    // what a host keeps of their output (the web console's filter modules) would change. A host that runs no passes sees no difference.
    bool share_number_types = false;
};

struct SemaResult {
    bool ok = true;
    std::vector<SemaError> errors;
    std::vector<SemaError> warnings;  // non-fatal: deprecations, etc. (the CLI prints these)
    // resolved per-function: native calls and script-call slots are stamped
    // onto the AST CallExpr nodes (is_native/native_fn/script_slot) by sema.
    // Diagnostics (RV-frontend-0): the metered steps the slice borrow/retain
    // pre-pass spent, and the budget it ran under.
    uint64_t borrow_retain_steps = 0;
    uint64_t borrow_retain_budget = 0;
    // First resolved call_raw / make_executable native binding name (if any),
    // used by CLI hosts to emit the GA-SAFE-04 --allow-io deprecation warning.
    std::string first_native_code_call;
};

// Run sema over a program. `natives` is the host-registered native table
// (Prism populates it with ru64/rf32/draw_* etc. before compiling).
// `script_fns` is filled with name->slot mapping for script-to-script calls.
// `overloads` is the operator-overload table (vec3_add, mat4_mul, etc.).
// `structs` is the struct-layout table (build_struct_layouts above).
// `limits` (optional) overrides the pre-pass work limits (SemaLimits above).
SemaResult sema(Program& prog,
                const std::unordered_map<std::string, NativeSig>& natives,
                const std::unordered_map<std::string, int>& script_slots,
                uint32_t module_permissions,
                const OpOverloadTable* overloads = nullptr,
                const StructLayoutTable* structs = nullptr,
                const ModuleExportTable* module_exports = nullptr,
                const SemaLimits* limits = nullptr);

} // namespace ember
