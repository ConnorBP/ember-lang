// ember `.em` loader impl (docs/BUNDLING_AND_EM_MODULES.md Section 2.5)
//
// v1 `.em` contains native x86-64. In addition to the three relocations the
// format records, generated code may contain process-local native/trap/
// allowlist/string pointers. Loading is therefore an ABI/process-trusted
// operation, not validation of an untrusted or portable code container.

#include "em_loader.hpp"
#include "em_type_codec.hpp"  // shared .em canonical-type codec (parse_type/canonical_type_same/parse_signature)
#include "binding_builder.hpp"  // PERM_FFI constant (Finding B: load-side permission gate)
#include "thin_ir_memory.hpp"
#include "thin_ir_ser.hpp"  // Stage B: deserialize_thin_function / validate_thin_function
#include "thin_emit.hpp"    // Stage B: emit_x64 (re-emit deserialized IR -> x64)
#include "codegen.hpp"      // Stage B: CodeGenCtx (the load-time re-emit context)
#include "dispatch_table.hpp" // Stage B: DispatchTable (for the load-time dispatch base)
#include "keyed_dispatch.hpp"  // Red 9: keyed_dispatch_permute_runtime (V6 keyed resolve)
#include "module_layout.hpp"   // Red 9: ModuleDispatchRecord / validate_dispatch_record / ember_keyed_padding_trap_target / ember_resolve_keyed_dispatch
#include "context.hpp"         // R1: context_t::MAX_CATCH_DEPTH (loaded try/catch balance)
#include "trap_locs.hpp"       // GA-DIAG-04: FnDebugLocs / debug_locs_register

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../thirdparty/ed25519/ed25519_ember.hpp"

// F67: keyed same-module call lowering (ember_resolve_keyed_dispatch called
// from JIT code with the route word in r15) exists in the x86-64 IR emitter
// (Win64 and Linux SysV). Everywhere else a keyed V6 module whose IR makes
// intra-module calls is rejected at load instead of being miscompiled against
// the permuted table.
#if (defined(_WIN32) || defined(__linux__)) && (defined(__x86_64__) || defined(_M_X64)) && !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP)
#define EMBER_LOADER_KEYED_CALLS 1
#else
#define EMBER_LOADER_KEYED_CALLS 0
#endif

namespace ember {
namespace {

// RC59: both lowerings encode `yield` as a call to this native (thin_lower's
// CallNative / the tree-walker's named native fixup; ext_coroutine binds it).
constexpr const char* kCoroYieldNative = "__ember_coro_yield";

// B-L11: compiler-internal `__ember_*` natives (such as `__ember_gc_alloc_env`
// and `__ember_gc_write_barrier`) rely on compiler/emitter invariants (e.g. GC
// frame-root maps) that loaded .em modules do not establish. Only
// `__ember_coro_yield` (the lowering of `yield`, tracked via
// `coroutine_body_slots`) is allowed in loaded modules, and the two behind
// `a == b` and `a < b` of texts: they read two u8[] like any native that takes
// a text, keep nothing and need nothing from the compiler.
bool is_forbidden_internal_native(const std::string& name) {
    if (name == "__ember_text_eq" || name == "__ember_text_cmp") return false;
    static constexpr const char kPrefix[] = "__ember_";
    static constexpr size_t kPrefixLen = sizeof(kPrefix) - 1;
    return name.size() >= kPrefixLen &&
           name.compare(0, kPrefixLen, kPrefix) == 0 &&
           name != kCoroYieldNative;
}

void set_error(std::string* err, const std::string& message) noexcept {
    if (!err) return;
    try { *err = message; } catch (...) {}
}

// Exact-match overload used from catch handlers: constructing a temporary
// std::string while already handling allocation failure could itself throw.
void set_error(std::string* err, const char* message) noexcept {
    if (!err) return;
    try { *err = message; } catch (...) {}
}

bool checked_add(uint64_t a, uint64_t b, uint64_t& out) {
    if (a > std::numeric_limits<uint64_t>::max() - b) return false;
    out = a + b;
    return true;
}

bool checked_mul(uint64_t a, uint64_t b, uint64_t& out) {
    if (a != 0 && b > std::numeric_limits<uint64_t>::max() / a) return false;
    out = a * b;
    return true;
}

struct Reader {
    const std::vector<uint8_t>& bytes;
    uint64_t pos = 0;

    uint64_t remaining() const { return uint64_t(bytes.size()) - pos; }

    bool take(uint64_t n, const uint8_t*& p) {
        uint64_t end = 0;
        if (!checked_add(pos, n, end) || end > bytes.size()) return false;
        p = bytes.data() + static_cast<size_t>(pos);
        pos = end;
        return true;
    }

    bool u8(uint8_t& v) {
        const uint8_t* p = nullptr;
        if (!take(1, p)) return false;
        v = p[0];
        return true;
    }

    bool u16(uint16_t& v) {
        const uint8_t* p = nullptr;
        if (!take(2, p)) return false;
        v = static_cast<uint16_t>(p[0]) |
            static_cast<uint16_t>(p[1]) << 8;
        return true;
    }

    bool u32(uint32_t& v) {
        const uint8_t* p = nullptr;
        if (!take(4, p)) return false;
        v = static_cast<uint32_t>(p[0]) |
            static_cast<uint32_t>(p[1]) << 8 |
            static_cast<uint32_t>(p[2]) << 16 |
            static_cast<uint32_t>(p[3]) << 24;
        return true;
    }

    bool u64(uint64_t& v) {
        const uint8_t* p = nullptr;
        if (!take(8, p)) return false;
        v = 0;
        for (int i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(p[i]) << (8 * i);
        return true;
    }
};

void write_u64_le(uint8_t* p, uint64_t v) {
    for (unsigned i = 0; i < 8; ++i)
        p[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xffu);
}

uint32_t read_u32_le_at(const std::vector<uint8_t>& b, size_t off) {
    return static_cast<uint32_t>(b[off]) |
           static_cast<uint32_t>(b[off + 1]) << 8 |
           static_cast<uint32_t>(b[off + 2]) << 16 |
           static_cast<uint32_t>(b[off + 3]) << 24;
}

uint64_t read_u64_le_at(const std::vector<uint8_t>& b, size_t off) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[off + i]) << (8 * i);
    return v;
}

// F138: delegate to the shared canonical/on-curve/large-order check in em_writer.cpp.
bool trusted_key_valid(const std::array<uint8_t, 32>& k) {
    return em_pubkey_is_valid(k);
}

bool file_has_trailing_emsg(const std::vector<uint8_t>& file) {
    if (file.size() < uint64_t(EM_HEADER_SIZE) + EM_SIG_BLOCK_SIZE) return false;
    return read_u32_le_at(file, file.size() - EM_SIG_BLOCK_SIZE) == EM_SIG_MAGIC;
}

const ed25519::PubKey* match_trusted_key(const ed25519::PubKey& pk,
                                         const EmVerifyPolicy* verify,
                                         const ed25519::PubKey* required_pk,
                                         std::string* err) {
    if (required_pk) {
        if (std::memcmp(required_pk->data(), pk.data(), EM_SIG_PUBKEY_SIZE) != 0) {
            set_error(err, "em_loader: signature: module signed by a different key than required_pubkey");
            return nullptr;
        }
        if (verify && verify->signed_only()) {
            for (const auto& k : verify->trusted_keys) {
                if (std::memcmp(k.data(), pk.data(), EM_SIG_PUBKEY_SIZE) == 0) return &k;
            }
            set_error(err, "em_loader: signature: module signed by a key not in the host's trusted keyring");
            return nullptr;
        }
        return required_pk;
    }
    if (verify && verify->signed_only()) {
        for (const auto& k : verify->trusted_keys) {
            if (std::memcmp(k.data(), pk.data(), EM_SIG_PUBKEY_SIZE) == 0) return &k;
        }
    }
    set_error(err, "em_loader: signature: module signed by a key not in the host's trusted keyring");
    return nullptr;
}

std::string raw_x86_rejection_message(uint32_t version) {
    return "em_loader: format: raw x86 format v" + std::to_string(version) +
           " rejected by default; " +
           "pass EmLoadPolicy{allow_raw_x86=true} for back-compat";
}

std::string unsigned_ir_rejection_message(uint32_t version) {
    return "em_loader: signature: unsigned v" + std::to_string(version) +
           " module refused by default; sign it and give the loader the public key, or pass "
           "EmLoadPolicy{allow_unsigned_ir=true} if you trust who made it";
}

// F141: signed-only mode authenticates BEFORE parsing. Only the 8-byte
// magic/version prefix and the fixed-position trailing signature block are
// read here; parse_file (header, V6 metadata, function records, relocations,
// native-binding resolution) and the V6 capability/topology validation never
// see unauthenticated bytes. Returns false + *err when the module must be
// rejected; true when parsing may proceed (a verified v4/v5/v6 module, or a
// header too malformed to classify, which parse_file then rejects with its own
// format error before touching anything else).
bool signed_only_precheck(const std::vector<uint8_t>& file, const EmVerifyPolicy* verify,
                          const ed25519::PubKey* required_pk,
                          bool allow_raw_x86, std::string* err) {
    if (file.size() < 8) return true;                 // parse_file: truncated header
    const uint32_t magic = read_u32_le_at(file, 0);
    const uint32_t version = read_u32_le_at(file, 4);
    if (magic != EM_MAGIC) return true;               // parse_file: bad magic
    const bool known = version == EM_VERSION_V1 || version == EM_VERSION_V2 ||
                       version == EM_VERSION_V3 || version == EM_VERSION ||
                       version == EM_VERSION_V5 || version == EM_VERSION_V6;
    if (!known) return true;                          // parse_file: unsupported version
    // The raw-x86 gate keeps its historical precedence over the signature
    // policy (a raw-x86 module is rejected regardless of signature status).
    const bool raw_format = version != EM_VERSION_V5 && version != EM_VERSION_V6;
    if (raw_format && !allow_raw_x86) {
        set_error(err, raw_x86_rejection_message(version));
        return false;
    }
    const bool version_may_be_signed =
        (version == EM_VERSION || version == EM_VERSION_V5 || version == EM_VERSION_V6);
    if (!version_may_be_signed) {
        // v1/v2/v3 are unsigned legacy formats.
        set_error(err, "em_loader: signature: host mandates signed modules; this is an unsigned v" +
                       std::to_string(version) + " module");
        return false;
    }
    if (version == EM_VERSION_V5 || version == EM_VERSION_V6) {
        if (!file_has_trailing_emsg(file)) {
            set_error(err, "em_loader: signature: host mandates signed modules; this is an unsigned v" +
                           std::to_string(version) + " module");
            return false;
        }
    } else if (file.size() < uint64_t(EM_HEADER_SIZE) + EM_SIG_BLOCK_SIZE) {
        set_error(err, "em_loader: format: v4 module has a malformed signature block (wrong trailing size)");
        return false;
    }
    const size_t blk = file.size() - EM_SIG_BLOCK_SIZE;
    if (read_u32_le_at(file, blk) != EM_SIG_MAGIC) {
        set_error(err, "em_loader: format: bad signature-block sentinel");
        return false;
    }
    if (read_u32_le_at(file, blk + 4) != blk) {
        set_error(err, "em_loader: format: signature payload length does not match content length");
        return false;
    }
    ed25519::PubKey pk{};
    ed25519::Sig sig{};
    std::memcpy(pk.data(), file.data() + blk + 8, EM_SIG_PUBKEY_SIZE);
    std::memcpy(sig.data(), file.data() + blk + 8 + EM_SIG_PUBKEY_SIZE, EM_SIG_SIGNATURE_SIZE);
    const ed25519::PubKey* trusted = match_trusted_key(pk, verify, required_pk, err);
    if (!trusted) return false;
    if (!ed25519::verify(sig, file.data(), blk, *trusted)) {
        set_error(err, "em_loader: signature: Ed25519 verification FAILED (module content does not match its signature; possible tampering)");
        return false;
    }
    return true;
}

bool is_depth_paired_call(ThinOp op) {
    // The calls both emitters follow with emit_depth_leave().
    return op == ThinOp::CallNative || op == ThinOp::CallScript ||
           op == ThinOp::CallIndirect || op == ThinOp::CallCrossModule;
}

// F124: when the host supplies runtime guard storage (EmLoadPolicy::
// context_reg_guards), the re-emitted code must not depend on the untrusted
// IR having placed its own guard ops. Normalize them so every execution path
// is metered no matter what the blob carried:
//   - depth: strip every DepthCheck and insert exactly one immediately before
//     each call the emitters pair with a depth leave. (A hostile IR that
//     omitted DepthCheck would otherwise drive the host context's depth
//     NEGATIVE through the unconditional leaves, and one that duplicated it
//     would leak depth.) This is exactly where the lowering places them.
//   - budget: a non-positive BudgetCheck emits nothing (and in block 0 it
//     suppresses the emitter's synthesized entry charge), so clamp every
//     BudgetCheck cost to >= 1. Then every backward CFG edge (target laid out
//     at or before its source — every cycle has one) and every try/catch
//     landing block gets a cost-1 charge unless the edge's source or target
//     block already carries a positive BudgetCheck. Together with the
//     per-function entry charge this bounds loops, recursion fan-out and
//     throw/catch cycles.
void canonicalize_guards(ThinFunction& thf) {
    for (auto& blk : thf.blocks) {
        std::vector<ThinInstr> out;
        out.reserve(blk.instrs.size() + 4);
        for (auto& in : blk.instrs) {
            if (in.op == ThinOp::DepthCheck) continue;
            if (in.op == ThinOp::BudgetCheck && in.imm.i <= 0) in.imm.i = 1;
            if (is_depth_paired_call(in.op)) {
                ThinInstr dc;
                dc.op = ThinOp::DepthCheck;
                dc.meta.trap_reason = uint8_t(TrapReason::StackOverflow);
                dc.loc = in.loc;
                out.push_back(std::move(dc));
            }
            out.push_back(std::move(in));
        }
        blk.instrs = std::move(out);
    }
    const size_t n = thf.blocks.size();
    std::unordered_map<uint32_t, size_t> index_of;
    index_of.reserve(n);
    for (size_t i = 0; i < n; ++i) index_of.emplace(thf.blocks[i].id, i);
    auto charges = [&](size_t i) {
        for (const auto& in : thf.blocks[i].instrs)
            if (in.op == ThinOp::BudgetCheck && in.imm.i > 0) return true;
        return false;
    };
    std::vector<uint8_t> need(n, 0);
    for (size_t i = 0; i < n; ++i) {
        const ThinTerm& t = thf.blocks[i].term;
        uint32_t targets[2];
        int nt = 0;
        if (t.kind == TermKind::Jmp) targets[nt++] = t.target;
        else if (t.kind == TermKind::Branch) { targets[nt++] = t.target; targets[nt++] = t.false_target; }
        for (int k = 0; k < nt; ++k) {
            auto it = index_of.find(targets[k]);
            if (it == index_of.end()) continue;  // validate_thin_function rejects it
            if (it->second <= i && !charges(i) && !charges(it->second)) need[it->second] = 1;
        }
        for (const auto& in : thf.blocks[i].instrs) {
            if (in.op != ThinOp::TryCatch || in.meta.slot < 0) continue;
            auto it = index_of.find(uint32_t(in.meta.slot));
            if (it != index_of.end() && !charges(it->second)) need[it->second] = 1;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (!need[i]) continue;
        auto& instrs = thf.blocks[i].instrs;
        size_t pos = 0;  // after any landing-pad CatchEntry (it must stay first)
        while (pos < instrs.size() && instrs[pos].op == ThinOp::CatchEntry) ++pos;
        ThinInstr bc;
        bc.op = ThinOp::BudgetCheck;
        bc.imm.i = 1;
        bc.meta.trap_reason = uint8_t(TrapReason::BudgetExceeded);
        instrs.insert(instrs.begin() + std::ptrdiff_t(pos), std::move(bc));
    }
}

// R1 (F124 follow-up): loaded IR re-emitted with the context register gets
// live try/catch machinery (TryCatch pushes a catch buffer holding this
// frame's SP/FP/LR + landing PC into context_t, CatchCleanup pops, Throw
// longjmps to the innermost buffer). Untrusted IR must therefore keep the
// handler stack balanced: an unmatched CatchCleanup drives catch_depth below
// the caller's handlers (AArch64 Throw then restores SP/PC from
// catch_bufs[-2]), and a Return with a handler still open leaves a buffer
// that points into a dead frame (a later throw longjmps into it).
//
// Abstract interpretation over the CFG from the entry block, tracking the
// number of handlers THIS function has open (relative depth d):
//   - TryCatch: the landing block (meta.slot) is entered at d (a throw pops
//     the handler before jumping), then d + 1 (capped at MAX_CATCH_DEPTH);
//   - CatchCleanup: pops imm (the emitters read imm <= 0 as 1); it must not
//     pop handlers this function did not open (pops <= d);
//   - Throw: never falls through (it lands in a handler, an edge already
//     modelled by that handler's TryCatch, or traps);
//   - every block must be entered at one consistent depth (merge points,
//     loop back-edges, landing pads), and every Return must be at d == 0.
// Runs after validate_thin_function (block ids are a permutation, every
// Jmp/Branch/TryCatch target is in range, landing pads start with CatchEntry
// and are never jumped to).
bool validate_catch_balance(const ThinFunction& thf, std::string& why) {
    const size_t n = thf.blocks.size();
    std::vector<size_t> index_of(n, 0);
    for (size_t i = 0; i < n; ++i) index_of[thf.blocks[i].id] = i;
    std::vector<int32_t> depth_in(n, -1);
    std::vector<size_t> work;
    auto enter = [&](uint32_t id, int32_t d) -> bool {
        const size_t bi = index_of[id];
        if (depth_in[bi] < 0) { depth_in[bi] = d; work.push_back(bi); return true; }
        if (depth_in[bi] == d) return true;
        why = "block " + std::to_string(id) + " is reached with " + std::to_string(depth_in[bi]) +
              " and with " + std::to_string(d) + " open try handlers";
        return false;
    };
    if (!enter(0, 0)) return false;
    while (!work.empty()) {
        const size_t bi = work.back();
        work.pop_back();
        const ThinBlock& blk = thf.blocks[bi];
        int32_t d = depth_in[bi];
        bool falls_through = true;
        for (const auto& in : blk.instrs) {
            if (in.op == ThinOp::TryCatch) {
                if (d >= context_t::MAX_CATCH_DEPTH) {
                    why = "try handlers nested deeper than MAX_CATCH_DEPTH in block " + std::to_string(blk.id);
                    return false;
                }
                if (!enter(uint32_t(in.meta.slot), d)) return false;
                ++d;
            } else if (in.op == ThinOp::CatchCleanup) {
                const int64_t pops = in.imm.i > 0 ? in.imm.i : 1;
                if (pops > d) {
                    why = "CatchCleanup in block " + std::to_string(blk.id) + " pops " +
                          std::to_string(pops) + " handler(s) with only " + std::to_string(d) +
                          " opened by this function";
                    return false;
                }
                d -= int32_t(pops);
            } else if (in.op == ThinOp::Throw) {
                falls_through = false;
                break;
            }
        }
        if (!falls_through) continue;
        const ThinTerm& t = blk.term;
        if (t.kind == TermKind::Jmp) {
            if (!enter(t.target, d)) return false;
        } else if (t.kind == TermKind::Branch) {
            if (!enter(t.target, d) || !enter(t.false_target, d)) return false;
        } else if (t.kind == TermKind::Return && d != 0) {
            why = "block " + std::to_string(blk.id) + " returns with " + std::to_string(d) +
                  " try handler(s) still open";
            return false;
        }
    }
    return true;
}

// R6 / R2 (K5, XK-IR-CALL-LAYOUT): the recorded per-function signature is
// what hosts check before calling an entry (signatures_by_slot), what
// cross-module callers marshal against (build_em_exports) and what this
// module's own call sites were compiled for. For an IR function it is only
// file metadata until it is bound to the deserialized IR: the IR's parameter
// list, return type and struct-return shape are what the re-emitted code
// actually reads.
bool ir_void_type(const Type* t) { return t == nullptr || t->is_void(); }

bool ir_same_type(const Type* a, const Type& b) {
    if (ir_void_type(a) || b.is_void()) return ir_void_type(a) && b.is_void();
    return canonical_type_same(*a, b);
}

// A by-value struct return (the lowering's returns_struct_by_ptr case: a
// registered struct; struct types carry Prim::Void, opaque handles such as
// `string` carry a scalar prim).
bool ir_by_value_struct(const Type& t) {
    return (!t.struct_name.empty() && t.prim == Prim::Void && !t.is_slice &&
            t.array_len == 0 && !t.is_fn_handle) ||
           (t.array_len > 0 && !t.is_slice);
}

bool ir_signature_matches(const ThinFunction& thf, const EmSignature& sig, std::string& why) {
    size_t n = 0;
    for (const auto& p : thf.frame.params) {
        if (p.ty == nullptr) continue;  // the __struct_ret_ptr sentinel (never spilled as a param)
        if (n >= sig.params.size()) {
            why = "the IR takes more parameters than its recorded signature (" +
                  std::to_string(sig.params.size()) + ")";
            return false;
        }
        if (!canonical_type_same(*p.ty, sig.params[n])) {
            why = "IR parameter " + std::to_string(n) + " has type " + p.ty->to_string() +
                  ", recorded signature says " + sig.params[n].to_string();
            return false;
        }
        ++n;
    }
    if (n != sig.params.size()) {
        why = "the IR takes " + std::to_string(n) + " parameter(s), recorded signature says " +
              std::to_string(sig.params.size());
        return false;
    }
    if (!ir_same_type(thf.ret_type, sig.ret)) {
        why = "the IR returns " + (thf.ret_type ? thf.ret_type->to_string() : std::string("void")) +
              ", recorded signature says " + sig.ret.to_string();
        return false;
    }
    if (thf.frame.returns_struct_by_ptr && !ir_by_value_struct(sig.ret)) {
        why = "the IR returns through a hidden struct pointer but the recorded return type is " +
              sig.ret.to_string();
        return false;
    }
    return true;
}

// An argument of type `arg` may bind a parameter of type `param`: the same
// canonical type, or any function handle passed to a BARE `fn` parameter (no
// recorded signature: the K1 "any fn" escape hatch — both are one handle
// word, and every call through the bare fn is still checked by the callee's
// own CallIndirect allowlist).
bool arg_binds_param(const Type& arg, const Type& param) {
    if (canonical_type_same(arg, param)) return true;
    return param.is_fn_handle && !param.has_recorded_sig && arg.is_fn_handle;
}

// A CallScript's argument list (in.args / in.arg_types, parallel; a slice or
// lambda argument is two entries, {ptr, len} / {slot, env}; a struct-
// returning callee takes the hidden destination as entry 0) and its declared
// return type must match the callee's bound signature exactly. Otherwise
// e.g. two integers become a slice {ptr, len} in the callee.
// `why` may be null: the CallIndirect allowlist (Phase 2b) evaluates this
// for many (site, target) pairs and only needs the verdict; formatting the
// Type::to_string reasons there dominated load time (CX-20, round 3b).
bool call_site_matches_impl(const ThinInstr& in, const EmSignature& callee, bool callee_ret_struct,
                            std::string* why) {
    if (in.arg_types.size() != in.args.size()) {
        if (why) *why = "call site carries " + std::to_string(in.arg_types.size()) + " argument type(s) for " +
                        std::to_string(in.args.size()) + " argument word(s)";
        return false;
    }
    size_t i = 0;
    if (callee_ret_struct) {
        if (in.args.empty()) { if (why) *why = "struct-returning callee but the call passes no destination"; return false; }
        i = 1;  // hidden destination
    }
    size_t n = 0;
    while (i < in.args.size()) {
        const Type* t = in.arg_types[i];
        if (t == nullptr) { if (why) *why = "argument " + std::to_string(n) + " has no type"; return false; }
        if (n >= callee.params.size()) {
            if (why) *why = "call passes more arguments than the callee's " + std::to_string(callee.params.size());
            return false;
        }
        if (!arg_binds_param(*t, callee.params[n])) {
            if (why) *why = "argument " + std::to_string(n) + " is " + t->to_string() + ", callee parameter is " +
                            callee.params[n].to_string();
            return false;
        }
        const size_t words = (t->is_slice || t->is_lambda) ? 2 : 1;
        if (in.args.size() - i < words) { if (why) *why = "pair argument " + std::to_string(n) + " is missing its second word"; return false; }
        i += words;
        ++n;
    }
    if (n != callee.params.size()) {
        if (why) *why = "call passes " + std::to_string(n) + " argument(s), callee takes " +
                        std::to_string(callee.params.size());
        return false;
    }
    if (!ir_same_type(in.ret_type, callee.ret)) {
        if (why) *why = "call expects " + (in.ret_type ? in.ret_type->to_string() : std::string("void")) +
                        ", callee returns " + callee.ret.to_string();
        return false;
    }
    return true;
}
bool call_site_matches(const ThinInstr& in, const EmSignature& callee, bool callee_ret_struct,
                       std::string& why) {
    return call_site_matches_impl(in, callee, callee_ret_struct, &why);
}

// R2 (CallIndirect): the K1 bare-fn scalar class — at most 4 parameters, each
// a plain integer/bool/float (no handles, slices, strings, structs, arrays),
// and a plain scalar or void return with no hidden struct pointer. Within the
// class a word-layout mismatch can only misread scalars, never forge a
// pointer.
bool ir_plain_scalar(const Type* t) {
    return t && !t->is_slice && !t->is_lambda && !t->is_gc_ref && t->array_len == 0 && t->struct_name.empty() &&
           !t->is_fn_handle && (t->is_int() || t->is_bool() || t->is_float());
}

bool sig_scalar_safe(const EmSignature& sig, bool ret_struct) {
    if (ret_struct || sig.params.size() > 4) return false;
    for (const Type& p : sig.params)
        if (!ir_plain_scalar(&p)) return false;
    return sig.ret.is_void() || ir_plain_scalar(&sig.ret);
}

bool site_scalar_safe(const ThinInstr& in) {
    if (in.args.size() > 4 || in.arg_types.size() != in.args.size()) return false;
    for (const Type* t : in.arg_types)
        if (!ir_plain_scalar(t)) return false;
    return ir_void_type(in.ret_type) || ir_plain_scalar(in.ret_type);
}

// CX-20 (round 3b): structural class keys for the CallIndirect allowlist.
// Phase 2b used to evaluate call_site_matches (with Type::to_string reason
// strings) for every (function with sites) x (target) x (site) triple: 13 s
// to load a 7,001-function handle-heavy module. The allowlist only depends on
// the STRUCTURE of each site (args.size(), arg_types, ret_type) and of each
// target (signature, ret_struct), so sites and targets are bucketed by an
// injective encoding of every field the compatibility predicates read —
// call_site_matches_impl (arg_binds_param / canonical_type_same /
// ir_same_type / the pair word count), site_scalar_safe and sig_scalar_safe
// (ir_plain_scalar / ir_void_type: prim, struct_name, is_slice, is_lambda,
// array_len, is_fn_handle) — plus the remaining Type fields (enum_name,
// is_cross_module_handle), so a finer split can only cost time, never change
// a verdict. Equal keys therefore get identical answers from every predicate,
// and each (site class, target class) verdict is computed once.
void key_u64(std::string& k, uint64_t v) {
    for (int b = 0; b < 8; ++b) k.push_back(char(uint8_t(v >> (8 * b))));
}
void key_str(std::string& k, const std::string& v) {
    key_u64(k, v.size());
    k.append(v);
}
// false: nesting deeper than any parseable type (the caller then gives the
// site / target a class of its own).
bool key_type(std::string& k, const Type* t, int depth) {
    if (!t) { k.push_back('\0'); return true; }
    if (depth > 64) return false;
    k.push_back('\1');
    key_u64(k, uint64_t(t->prim));
    k.push_back(char(uint8_t((t->is_slice ? 1 : 0) | (t->is_lambda ? 2 : 0) | (t->is_fn_handle ? 4 : 0) |
                             (t->has_recorded_sig ? 8 : 0) | (t->is_cross_module_handle ? 16 : 0))));
    key_u64(k, uint64_t(t->array_len));
    key_str(k, t->struct_name);
    key_str(k, t->enum_name);
    if (!key_type(k, t->elem.get(), depth + 1)) return false;
    key_u64(k, t->recorded_params.size());
    for (const auto& p : t->recorded_params)
        if (!key_type(k, p.get(), depth + 1)) return false;
    return key_type(k, t->recorded_ret.get(), depth + 1);
}
bool site_class_key(const ThinInstr& in, std::string& k) {
    k.push_back('S');
    key_u64(k, in.args.size());
    key_u64(k, in.arg_types.size());
    for (const Type* t : in.arg_types)
        if (!key_type(k, t, 0)) return false;
    return key_type(k, in.ret_type, 0);
}
bool target_class_key(const EmSignature& sig, bool ret_struct, std::string& k) {
    k.push_back('T');
    k.push_back(ret_struct ? '\1' : '\0');
    if (!key_type(k, &sig.ret, 0)) return false;
    key_u64(k, sig.params.size());
    for (const Type& p : sig.params)
        if (!key_type(k, &p, 0)) return false;
    return true;
}
// Fail-closed work budgets for the bucketed allowlist build (untrusted
// input). Honest modules have a handful of indirect-call signatures (the
// 7,001-function stress module: 1 site class x 3 target classes).
//  - kIndirectAllowlistVerdictBudget bounds (site classes) x (target
//    classes): caps the compatibility predicate evaluations.
//  - kIndirectAllowlistByteBudget bounds total per-site bitmap storage
//    ((site classes) x ceil(call_slot_count / 8) <= 16 MiB).
constexpr uint64_t kIndirectAllowlistVerdictBudget = uint64_t(1) << 24;
constexpr uint64_t kIndirectAllowlistByteBudget = uint64_t(1) << 24;

// A synthetic lambda body takes its capture environment as a hidden first
// parameter (`__env`) and dereferences it. Loaded code never reaches one
// through CallIndirect (lambda values are not serializable, and a plain
// handle call would hand it an attacker-chosen integer as the env pointer).
bool ir_lambda_body(const ThinFunction& thf) {
    for (const auto& p : thf.frame.params) {
        if (p.ty == nullptr) continue;
        return p.name == "__env";
    }
    return false;
}

// RX4 (round 3): the compiler names a synthetic lambda body `__lambda_N`
// (optionally namespace-qualified). Sema rejects a user function or param
// with a compiler-reserved name, so in an honest module this name marks a
// lambda body even when its code is raw (a v3 module, or a v5 per-function
// raw fallback) and carries no `__env` param list to inspect.
bool synthetic_lambda_name(const std::string& name) {
    const size_t colon = name.rfind("::");
    const size_t base = (colon == std::string::npos) ? 0 : colon + 2;
    static const char kPrefix[] = "__lambda_";
    const size_t plen = sizeof(kPrefix) - 1;
    if (name.compare(base, plen, kPrefix) != 0) return false;
    if (base + plen >= name.size()) return false;
    for (size_t i = base + plen; i < name.size(); ++i)
        if (name[i] < '0' || name[i] > '9') return false;
    return true;
}

// F174 (K2 loader side): a TOP-LEVEL slice/lambda global addressed by a
// pair-typed LoadGlobal/StoreGlobal. Its header in the serialized globals
// image is untrusted file data: honest bounds-checked `s[k]` IR indexes the
// region the header names, so the header must be validated before the module
// can run. `elem_size` is the canonical element size (0 = unknown).
struct GlobalPairRef {
    uint32_t addend = 0;
    bool is_slice = false;
    uint64_t elem_size = 0;
};

bool validate_global_pair_headers(const std::vector<uint8_t>& image,
                                  const std::vector<GlobalPairRef>& refs, std::string* err) {
    const uint64_t size = image.size();
    struct Range { uint64_t lo, hi; };
    std::vector<Range> headers;
    headers.reserve(refs.size());
    for (const auto& r : refs) {
        // validate_thin_function already bounded addend + 16 <= size.
        if (uint64_t(r.addend) + 16 > size) {
            set_error(err, "em_loader: globals: slice/lambda header outside the globals block");
            return false;
        }
        headers.push_back({r.addend, uint64_t(r.addend) + 16});
    }
    for (const auto& r : refs) {
        const uint64_t w0 = read_u64_le_at(image, r.addend);
        const uint64_t w1 = read_u64_le_at(image, size_t(r.addend) + 8);
        if (!r.is_slice) {
            // A lambda global's env word is an ABSOLUTE GC heap pointer; no
            // honest serialized image carries one (captureless lambdas fold to
            // {slot, 0}), and a forged one aims the callee's capture accesses
            // at arbitrary memory.
            if (w1 != 0) {
                set_error(err, "em_loader: globals: lambda global at offset " + std::to_string(r.addend) +
                               " carries a non-zero env pointer in the serialized image");
                return false;
            }
            continue;
        }
        if (w0 == 0 && w1 == 0) continue;  // the empty slice
        if (r.elem_size == 0) {
            set_error(err, "em_loader: globals: slice global at offset " + std::to_string(r.addend) +
                           " has an initialized header but its element size is unknown at load "
                           "(cannot validate the backing region)");
            return false;
        }
        // word0 is the block-RELATIVE backing offset (K2); word1 the length.
        if (w0 > size || w1 > (size - w0) / r.elem_size) {
            set_error(err, "em_loader: globals: slice header at offset " + std::to_string(r.addend) +
                           " names a backing region outside the globals block");
            return false;
        }
        const uint64_t lo = w0, hi = w0 + w1 * r.elem_size;
        if (hi > lo) {
            for (const auto& h : headers) {
                if (lo < h.hi && h.lo < hi) {
                    set_error(err, "em_loader: globals: slice backing region at offset " +
                                   std::to_string(lo) + " overlaps a slice/lambda header");
                    return false;
                }
            }
        }
    }
    return true;
}

struct ParsedFn {
    std::string name;
    uint32_t slot_index = 0;
    EmSignature signature;
    std::vector<uint8_t> code;
    std::vector<uint8_t> rodata;
    std::vector<EmReloc> relocs;
    std::vector<EmNativeBinding> native_bindings;
    // v5 (Stage B): the explicit per-function IR/raw marker, read from the
    // on-disk `is_ir` byte. `is_ir == true` -> this is an IR function: ir_blob
    // is the output of serialize_thin_function (opaque to parse_file;
    // deserialized + validated + re-emitted in load_em_bytes_impl) and
    // code/rodata/relocs/native_bindings stay empty. `is_ir == false` -> this
    // is a raw-x86 fallback: code/rodata/relocs/native_bindings are populated
    // as in v3/v4 and ir_blob stays empty. This is the SECURE-DEFAULT
    // discriminator: load_em_bytes_impl rejects any v5 function with
    // is_ir == false under the secure default (allow_raw_x86 == false) before
    // any executable allocation — a raw-x86 function is an arbitrary-code-
    // execution surface by construction (FIX 3 extended from v1-v4 to the v5
    // per-function level). `ir_blob.empty()` tracks is_ir for v5 (an is_ir=1
    // function must carry a non-empty blob, enforced in parse_file as the P6
    // fix), but the explicit `is_ir` marker is the load-side gate so the
    // secure-default rejection does not lean on an empty-blob side effect.
    bool is_ir = false;
    std::vector<uint8_t> ir_blob;
    std::shared_ptr<const FnDebugLocs> debug_locs;
};

struct ParsedV6Meta {
    std::string strategy_id;
    uint32_t strategy_version = 1;
    uint8_t  dispatch_mode = 0;
    uint32_t logical_slot_count = 0;
    uint32_t physical_slot_count = 0;
    std::vector<EmV6Capability> capabilities;
    std::vector<EmV6DomainDescriptor> domains;
    std::vector<EmV6LogicalRoute> logical_routes;
    std::vector<EmV6PhysicalEntry> physical_entries;
    std::vector<EmV6PaddingDescriptor> padding_descriptors;
};

struct ParsedModule {
    std::vector<ParsedFn> functions;
    std::vector<uint8_t> globals;
    std::vector<std::pair<std::string, uint32_t>> names;
    uint32_t entry_slot = EM_NO_ENTRY;
    size_t dispatch_size = 0;
    uint32_t version = EM_VERSION_V1;
    bool checked_arith = false;   // header EM_FLAG_CHECKED_ARITH
    bool portable_ir = false;     // header v2_target_abi == EM_ABI_IR_PORTABLE
    // F2 v4 signature block (parsed but NOT yet verified; verification runs in
    // load_em_file_impl BEFORE alloc_executable_rw). `sig_payload_len` is the
    // byte length of the SIGNED payload (offset 0 .. sig block start); it is
    // cross-checked against the position the parser reached at the end of the
    // name directory, so a lying/truncated block is rejected here. `signature`
    // and `pubkey_id` are the block's 64- and 32-byte fields. All three stay
    // zero/default for v1/v2/v3 (unsigned modules).
    uint64_t sig_payload_len = 0;
    std::array<uint8_t, EM_SIG_PUBKEY_SIZE>  pubkey_id{};
    std::array<uint8_t, EM_SIG_SIGNATURE_SIZE> signature{};
    bool has_signature_block = false;
    bool present_v6 = false;
    std::shared_ptr<ParsedV6Meta> v6;
    std::shared_ptr<EmDebugInfo> debug_info;
};

// Owns pages until the complete module has been sealed and committed to `out`.
// No dispatch entry or page is published through LoadedModule on failure.
struct StagedModule {
    std::vector<void*> dispatch;
    std::vector<uint8_t> globals;
    std::vector<void*> pages;
    std::vector<std::pair<std::string, uint32_t>> names;
    uint32_t entry_slot = EM_NO_ENTRY;
    uint32_t version = EM_VERSION_V1;
    std::vector<EmSignature> signatures_by_slot;
    bool checked_arith = false;
    bool is_v6 = false;
    bool v6_keyed = false;
    uint8_t v6_dispatch_mode = 0;
    uint32_t v6_logical_slot_count = 0;
    uint32_t v6_physical_slot_count = 0;
    std::shared_ptr<EmV6Metadata> v6_metadata;
    std::shared_ptr<RecordBuilderStorage> v6_record_storage;
    std::shared_ptr<ModuleDispatchRecord> v6_record;
    std::vector<uint8_t> fn_allowlist;
    std::vector<std::vector<uint8_t>> indirect_allowlists;
    std::vector<uint32_t> coroutine_body_slots;  // RC59 (sorted, unique)
    std::vector<uint32_t> lambda_body_slots;     // RX4 (sorted, unique)

    ~StagedModule() {
        for (void* page : pages) free_executable(page);
    }

    void commit(LoadedModule& out) {
        dispatch.swap(out.dispatch);
        globals.swap(out.globals);
        pages.swap(out.pages);
        names.swap(out.name_table);
        signatures_by_slot.swap(out.signatures_by_slot);
        std::swap(entry_slot, out.entry_slot);
        std::swap(version, out.format_version);
        std::swap(checked_arith, out.checked_arith);
        std::swap(is_v6, out.is_v6);
        std::swap(v6_keyed, out.v6_keyed);
        std::swap(v6_dispatch_mode, out.v6_dispatch_mode);
        std::swap(v6_logical_slot_count, out.v6_logical_slot_count);
        std::swap(v6_physical_slot_count, out.v6_physical_slot_count);
        v6_metadata.swap(out.v6_metadata);
        v6_record_storage.swap(out.v6_record_storage);
        v6_record.swap(out.v6_record);
        fn_allowlist.swap(out.fn_allowlist);
        indirect_allowlists.swap(out.indirect_allowlists);
        coroutine_body_slots.swap(out.coroutine_body_slots);
        lambda_body_slots.swap(out.lambda_body_slots);
        // This object now owns the old contents of `out`; its destructor frees
        // any old pages after the new module has been atomically assembled.
    }
};

bool parse_name(Reader& rd, std::string& out, const char* field,
                std::string* err) {
    uint16_t len = 0;
    if (!rd.u16(len)) {
        set_error(err, std::string("em_loader: format: truncated ") + field + " length");
        return false;
    }
    if (len > MAX_NAME_SIZE) {
        set_error(err, std::string("em_loader: limit: ") + field + " exceeds MAX_NAME_SIZE");
        return false;
    }
    const uint8_t* p = nullptr;
    if (!rd.take(len, p)) {
        set_error(err, std::string("em_loader: format: truncated ") + field);
        return false;
    }
    out.assign(reinterpret_cast<const char*>(p), len);
    return true;
}

// parse_type / canonical_type_same / parse_signature live in em_type_codec
// (the shared .em canonical-type codec) and operate on a raw (cur, end) cursor
// pair. The loader keeps a Reader-based adapter here so its call sites in
// parse_file stay unchanged; the adapter bridges Reader <-> cursor and then
// delegates to ember::parse_signature. canonical_type_same is a pure
// Type-vs-Type comparison with no cursor, so parse_file calls it directly
// (unqualified lookup resolves to ember::canonical_type_same).
bool parse_signature(Reader& rd, EmSignature& sig, std::string* err) {
    const uint8_t* cur = rd.bytes.data() + rd.pos;
    const uint8_t* end = rd.bytes.data() + rd.bytes.size();
    if (!::ember::parse_signature(cur, end, sig, err)) {
        // Advance pos to wherever the cursor stopped so a follow-on diagnostic
        // or a caller inspecting position sees a best-effort offset. The parse
        // has already failed; the exact pos does not affect the reject path.
        rd.pos = static_cast<uint64_t>(cur - rd.bytes.data());
        return false;
    }
    rd.pos = static_cast<uint64_t>(cur - rd.bytes.data());
    return true;
}

namespace {
bool v6_parse_name(Reader& rd, std::string& out, const char* field, std::string* err) {
    uint16_t len = 0;
    if (!rd.u16(len)) { set_error(err, std::string("em_loader: v6: truncated ") + field + " length"); return false; }
    if (len > MAX_NAME_SIZE) { set_error(err, std::string("em_loader: v6: ") + field + " exceeds MAX_NAME_SIZE"); return false; }
    const uint8_t* p = nullptr;
    if (!rd.take(len, p)) { set_error(err, std::string("em_loader: v6: truncated ") + field); return false; }
    out.assign(reinterpret_cast<const char*>(p), len);
    return true;
}
// Memory-exhaustion guard: a tiny file must not be able to make the parser
// allocate `count` records it cannot possibly back with bytes. Every record of
// a counted array occupies at least `min_record_size` bytes on disk, so reject
// before resize() when count * min_record_size exceeds what remains.
bool v6_count_fits(const Reader& rd, uint32_t count, uint64_t min_record_size,
                   const char* field, std::string* err) {
    uint64_t need = 0;
    if (!checked_mul(count, min_record_size, need) || need > rd.remaining()) {
        set_error(err, std::string("em_loader: v6: ") + field + " records cannot fit in file");
        return false;
    }
    return true;
}
} // namespace

constexpr uint32_t EM_V6_MAX_CAPS = 64u;
constexpr uint32_t EM_V6_MAX_DOMAINS = MAX_SLOTS;
constexpr uint32_t EM_V6_MAX_ROUTES = MAX_SLOTS;
constexpr uint32_t EM_V6_MAX_PHYS = MAX_SLOTS;
constexpr uint32_t EM_V6_MAX_PADDING = MAX_SLOTS;
constexpr uint32_t EM_V6_MAX_DOM_SLOTS = MAX_SLOTS;

bool parse_v6_metadata(Reader& rd, ParsedV6Meta& m, std::string* err) {
    uint32_t magic = 0, layout = 0;
    if (!rd.u32(magic) || !rd.u32(layout)) { set_error(err, "em_loader: v6: truncated metadata magic/layout"); return false; }
    if (magic != EM_V6_META_MAGIC) { set_error(err, "em_loader: v6: bad metadata magic"); return false; }
    if (layout != EM_V6_META_LAYOUT) { set_error(err, "em_loader: v6: unsupported metadata layout version " + std::to_string(layout)); return false; }
    if (!v6_parse_name(rd, m.strategy_id, "strategy id", err)) return false;
    if (!rd.u32(m.strategy_version)) { set_error(err, "em_loader: v6: truncated strategy_version"); return false; }
    if (!rd.u8(m.dispatch_mode)) { set_error(err, "em_loader: v6: truncated dispatch_mode"); return false; }
    if (m.dispatch_mode != EM_V6_DISPATCH_IDENTITY && m.dispatch_mode != EM_V6_DISPATCH_KEYED) { set_error(err, "em_loader: v6: invalid dispatch_mode " + std::to_string(unsigned(m.dispatch_mode))); return false; }
    if (!rd.u32(m.logical_slot_count) || !rd.u32(m.physical_slot_count)) { set_error(err, "em_loader: v6: truncated logical/physical counts"); return false; }
    if (m.logical_slot_count > MAX_SLOTS || m.physical_slot_count > MAX_SLOTS) { set_error(err, "em_loader: v6: counts exceed MAX_SLOTS"); return false; }
    if (m.logical_slot_count > m.physical_slot_count) { set_error(err, "em_loader: v6: logical_slot_count > physical_slot_count"); return false; }
    uint32_t cap_count = 0;
    if (!rd.u32(cap_count)) { set_error(err, "em_loader: v6: truncated capability count"); return false; }
    if (cap_count > EM_V6_MAX_CAPS) { set_error(err, "em_loader: v6: capability count exceeds limit"); return false; }
    if (!v6_count_fits(rd, cap_count, 6u, "capability", err)) return false;  // u16 id + u32 value
    m.capabilities.resize(cap_count);
    for (auto& c : m.capabilities) { if (!rd.u16(c.capability_id) || !rd.u32(c.required_value)) { set_error(err, "em_loader: v6: truncated capability entry"); return false; } }
    uint32_t domain_count = 0;
    if (!rd.u32(domain_count)) { set_error(err, "em_loader: v6: truncated domain count"); return false; }
    if (domain_count > EM_V6_MAX_DOMAINS) { set_error(err, "em_loader: v6: domain count exceeds limit"); return false; }
    if (!v6_count_fits(rd, domain_count, 48u, "domain", err)) return false;  // 42 fixed + u16 name len + u32 slot count
    m.domains.resize(domain_count);
    for (auto& d : m.domains) {
        if (!rd.u8(d.visibility) || !rd.u8(d.calling_mode) || !rd.u64(d.abi_fingerprint) || !rd.u64(d.domain_salt) ||
            !rd.u32(d.strategy_version) || !rd.u32(d.physical_base) || !rd.u32(d.physical_count) ||
            !rd.u32(d.logical_count) || !rd.u32(d.padding_count) || !rd.u32(d.padding_ordinal)) { set_error(err, "em_loader: v6: truncated domain descriptor"); return false; }
        if (d.visibility > 1 || d.calling_mode > 1) { set_error(err, "em_loader: v6: invalid domain visibility/calling_mode"); return false; }
        if (d.physical_base > m.physical_slot_count || uint64_t(d.physical_base) + d.physical_count > m.physical_slot_count) { set_error(err, "em_loader: v6: domain physical range out of bounds"); return false; }
        if (d.logical_count + d.padding_count != d.physical_count) { set_error(err, "em_loader: v6: domain logical+padding != physical_count"); return false; }
        if (!v6_parse_name(rd, d.dispatch_domain, "domain dispatch_domain", err)) return false;
        uint32_t ls_count = 0;
        if (!rd.u32(ls_count)) { set_error(err, "em_loader: v6: truncated domain logical_slots count"); return false; }
        if (ls_count > EM_V6_MAX_DOM_SLOTS || ls_count != d.logical_count) { set_error(err, "em_loader: v6: domain logical_slots count mismatch"); return false; }
        if (!v6_count_fits(rd, ls_count, 4u, "domain logical_slot", err)) return false;
        d.logical_slots.resize(ls_count);
        for (auto& s : d.logical_slots) { if (!rd.u32(s)) { set_error(err, "em_loader: v6: truncated domain logical_slot"); return false; } }
    }
    uint32_t route_count = 0;
    if (!rd.u32(route_count)) { set_error(err, "em_loader: v6: truncated route count"); return false; }
    if (route_count > EM_V6_MAX_ROUTES || route_count != m.logical_slot_count) { set_error(err, "em_loader: v6: route count != logical_slot_count"); return false; }
    if (!v6_count_fits(rd, route_count, 24u, "route", err)) return false;  // 22 fixed + u16 name len
    m.logical_routes.resize(route_count);
    for (auto& r : m.logical_routes) {
        if (!rd.u32(r.logical_slot) || !rd.u32(r.domain_index) || !rd.u32(r.ordinal) ||
            !rd.u64(r.abi_fingerprint) || !rd.u8(r.visibility) || !rd.u8(r.calling_mode)) { set_error(err, "em_loader: v6: truncated route descriptor"); return false; }
        if (!v6_parse_name(rd, r.dispatch_domain, "route dispatch_domain", err)) return false;
    }
    uint32_t phys_count = 0;
    if (!rd.u32(phys_count)) { set_error(err, "em_loader: v6: truncated physical entry count"); return false; }
    if (phys_count > EM_V6_MAX_PHYS || phys_count != m.physical_slot_count) { set_error(err, "em_loader: v6: physical entry count != physical_slot_count"); return false; }
    if (!v6_count_fits(rd, phys_count, 31u, "physical entry", err)) return false;  // 27 fixed + 2x u16 name len
    m.physical_entries.resize(phys_count);
    for (auto& p : m.physical_entries) {
        if (!rd.u32(p.physical_slot) || !rd.u64(p.abi_fingerprint) || !rd.u8(p.visibility) || !rd.u8(p.calling_mode)) { set_error(err, "em_loader: v6: truncated physical entry"); return false; }
        if (!v6_parse_name(rd, p.dispatch_domain, "physical dispatch_domain", err)) return false;
        if (!v6_parse_name(rd, p.name, "physical name", err)) return false;
        uint8_t is_pad = 0;
        if (!rd.u8(is_pad)) { set_error(err, "em_loader: v6: truncated physical is_padding"); return false; }
        p.is_padding = (is_pad != 0);
        if (!rd.u32(p.logical_slot) || !rd.u32(p.domain_index) || !rd.u32(p.ordinal)) { set_error(err, "em_loader: v6: truncated physical entry tail"); return false; }
    }
    uint32_t pad_count = 0;
    if (!rd.u32(pad_count)) { set_error(err, "em_loader: v6: truncated padding count"); return false; }
    if (pad_count > EM_V6_MAX_PADDING) { set_error(err, "em_loader: v6: padding count exceeds limit"); return false; }
    if (!v6_count_fits(rd, pad_count, 24u, "padding descriptor", err)) return false;  // 22 fixed + u16 name len
    m.padding_descriptors.resize(pad_count);
    for (auto& pd : m.padding_descriptors) {
        if (!rd.u32(pd.domain_index) || !rd.u32(pd.ordinal) || !rd.u32(pd.physical_slot) ||
            !rd.u64(pd.abi_fingerprint) || !rd.u8(pd.visibility) || !rd.u8(pd.calling_mode)) { set_error(err, "em_loader: v6: truncated padding descriptor"); return false; }
        if (!v6_parse_name(rd, pd.dispatch_domain, "padding dispatch_domain", err)) return false;
    }
    return true;
}

bool peek_u32_le(const Reader& rd, uint32_t& out) {
    if (rd.remaining() < 4) return false;
    out = read_u32_le_at(rd.bytes, static_cast<size_t>(rd.pos));
    return true;
}

bool parse_debug_section(Reader& rd, uint64_t section_end,
                         const std::vector<uint8_t>& slot_seen,
                         std::shared_ptr<EmDebugInfo>& out,
                         std::string* err) {
    if (section_end < rd.pos || section_end > rd.bytes.size()) {
        set_error(err, "em_loader: debug: invalid section boundary");
        return false;
    }
    const uint64_t avail = section_end - rd.pos;
    if (avail < 12) {
        set_error(err, "em_loader: debug: truncated debug section header");
        return false;
    }
    uint32_t magic = 0, version = 0, debug_len = 0;
    if (!rd.u32(magic) || !rd.u32(version) || !rd.u32(debug_len)) {
        set_error(err, "em_loader: debug: truncated debug section header");
        return false;
    }
    if (magic != EM_DEBUG_MAGIC) {
        set_error(err, "em_loader: debug: bad debug section magic");
        return false;
    }
    if (version != EM_DEBUG_VERSION) {
        set_error(err, "em_loader: debug: unsupported debug section version " + std::to_string(version));
        return false;
    }
    if (debug_len > MAX_FILE_SIZE) {
        set_error(err, "em_loader: debug: debug_len exceeds MAX_FILE_SIZE");
        return false;
    }
    if (uint64_t(debug_len) != section_end - rd.pos) {
        set_error(err, "em_loader: debug: debug_len does not match remaining section bytes");
        return false;
    }
    auto sec_rem = [&]() -> uint64_t { return section_end - rd.pos; };
    auto count_fits = [&](uint32_t count, uint64_t min_bytes, const char* what) -> bool {
        uint64_t need = 0;
        if (!checked_mul(count, min_bytes, need) || need > sec_rem()) {
            set_error(err, std::string("em_loader: debug: ") + what + " cannot fit in debug section");
            return false;
        }
        return true;
    };

    auto smap = std::make_shared<SourceMap>();
    uint32_t file_count = 0;
    if (sec_rem() < 4 || !rd.u32(file_count)) {
        set_error(err, "em_loader: debug: truncated source-map file_count");
        return false;
    }
    if (file_count > MAX_DEBUG_FILES) {
        set_error(err, "em_loader: debug: file_count exceeds MAX_DEBUG_FILES");
        return false;
    }
    if (!count_fits(file_count, 2u, "file entries")) return false;
    smap->files.reserve(file_count);
    for (uint32_t i = 0; i < file_count; ++i) {
        std::string fname;
        if (sec_rem() < 2 || !parse_name(rd, fname, "debug file name", err)) return false;
        if (rd.pos > section_end) {
            set_error(err, "em_loader: debug: file name overruns debug section");
            return false;
        }
        smap->files.push_back(std::move(fname));
    }

    uint32_t seg_count = 0;
    if (sec_rem() < 4 || !rd.u32(seg_count)) {
        set_error(err, "em_loader: debug: truncated source-map seg_count");
        return false;
    }
    if (seg_count > MAX_DEBUG_SEGS) {
        set_error(err, "em_loader: debug: seg_count exceeds MAX_DEBUG_SEGS");
        return false;
    }
    if (!count_fits(seg_count, 16u, "segment entries")) return false;
    smap->segs.resize(seg_count);
    for (auto& s : smap->segs) {
        if (!rd.u32(s.out_first) || !rd.u32(s.count) || !rd.u32(s.file) || !rd.u32(s.src_first)) {
            set_error(err, "em_loader: debug: truncated source-map segment");
            return false;
        }
        if (file_count == 0 || s.file >= file_count) {
            set_error(err, "em_loader: debug: source-map segment references out-of-range file");
            return false;
        }
    }

    uint32_t fn_count = 0;
    if (sec_rem() < 4 || !rd.u32(fn_count)) {
        set_error(err, "em_loader: debug: truncated debug fn_count");
        return false;
    }
    if (fn_count > MAX_FUNCTIONS) {
        set_error(err, "em_loader: debug: fn_count exceeds MAX_FUNCTIONS");
        return false;
    }
    if (!count_fits(fn_count, 8u, "function debug tables")) return false;

    auto di = std::make_shared<EmDebugInfo>();
    di->smap = std::move(smap);
    di->fns.reserve(fn_count);
    std::vector<uint8_t> debug_slot_seen(MAX_SLOTS, 0);
    uint64_t total_entries = 0;
    for (uint32_t i = 0; i < fn_count; ++i) {
        EmFnDebugLocs tbl;
        uint32_t entry_count = 0;
        if (sec_rem() < 8 || !rd.u32(tbl.slot_index) || !rd.u32(entry_count)) {
            set_error(err, "em_loader: debug: truncated function debug header");
            return false;
        }
        if (tbl.slot_index >= MAX_SLOTS || !slot_seen[tbl.slot_index]) {
            set_error(err, "em_loader: debug: function debug table references invalid slot");
            return false;
        }
        if (debug_slot_seen[tbl.slot_index]) {
            set_error(err, "em_loader: debug: duplicate debug table for slot " + std::to_string(tbl.slot_index));
            return false;
        }
        debug_slot_seen[tbl.slot_index] = 1;
        if (entry_count > MAX_DEBUG_ENTRIES_PER_FN) {
            set_error(err, "em_loader: debug: entry_count exceeds MAX_DEBUG_ENTRIES_PER_FN");
            return false;
        }
        if (!checked_add(total_entries, entry_count, total_entries) ||
            total_entries > MAX_DEBUG_ENTRIES_TOTAL) {
            set_error(err, "em_loader: debug: total debug entries exceed MAX_DEBUG_ENTRIES_TOTAL");
            return false;
        }
        if (!count_fits(entry_count, 12u, "debug loc entries")) return false;
        tbl.entries.resize(entry_count);
        for (uint32_t j = 0; j < entry_count; ++j) {
            auto& e = tbl.entries[j];
            if (!rd.u32(e.off) || !rd.u32(e.line) || !rd.u32(e.col)) {
                set_error(err, "em_loader: debug: truncated debug loc entry");
                return false;
            }
            if (j > 0 && e.off <= tbl.entries[j - 1].off) {
                set_error(err, "em_loader: debug: debug loc offsets are not strictly increasing");
                return false;
            }
        }
        di->fns.push_back(std::move(tbl));
    }

    if (rd.pos != section_end) {
        set_error(err, "em_loader: debug: trailing bytes inside debug section");
        return false;
    }
    out = std::move(di);
    return true;
}

bool parse_file(const std::vector<uint8_t>& file, ParsedModule& mod,
                ModuleRegistry* registry,
                const std::unordered_map<std::string, NativeSig>* natives,
                uint32_t module_permissions,
                std::string* err) {
    Reader rd{file};
    uint32_t magic = 0, version = 0, flags = 0, function_count = 0;
    uint32_t global_size = 0, rodata_total = 0;
    uint32_t reserved[3] = {};

    if (!rd.u32(magic) || !rd.u32(version) || !rd.u32(flags) ||
        !rd.u32(function_count) || !rd.u32(global_size) ||
        !rd.u32(rodata_total) || !rd.u32(mod.entry_slot) ||
        !rd.u32(reserved[0]) || !rd.u32(reserved[1]) || !rd.u32(reserved[2])) {
        set_error(err, "em_loader: format: truncated header");
        return false;
    }
    if (magic != EM_MAGIC) {
        set_error(err, "em_loader: format: bad magic");
        return false;
    }
    if (version != EM_VERSION_V1 && version != EM_VERSION_V2 &&
        version != EM_VERSION_V3 && version != EM_VERSION &&
        version != EM_VERSION_V5 && version != EM_VERSION_V6) {
        set_error(err, "em_loader: format: unsupported version " + std::to_string(version)); return false;
    }
    mod.version = version;
    if(flags&~EM_FLAG_CHECKED_ARITH){set_error(err,"em_loader: format: unsupported flags");return false;}
    mod.checked_arith=(flags&EM_FLAG_CHECKED_ARITH)!=0;
    if(version==EM_VERSION_V1) {
        if(reserved[0]||reserved[1]||reserved[2]){set_error(err,"em_loader: format: unsupported v1 reserved fields");return false;}
    } else {
        uint64_t build=uint64_t(reserved[0])|(uint64_t(reserved[1])<<32);
        if (reserved[2] == EM_ABI_IR_PORTABLE) {
            if (version != EM_VERSION_V5 && version != EM_VERSION_V6) {
                set_error(err, "em_loader: compatibility: EM_ABI_IR_PORTABLE is only valid for v5/v6 IR modules");
                return false;
            }
            mod.portable_ir = true;
        } else if (build != EM_BUILD_ID || reserved[2] != EM_TARGET_ABI_HASH) {
            set_error(err, "em_loader: compatibility: compiler/build ID or target ABI hash mismatch");
            return false;
        }
    }
    if (function_count > MAX_FUNCTIONS) {
        set_error(err, "em_loader: limit: function_count exceeds MAX_FUNCTIONS");
        return false;
    }
    if (global_size > MAX_GLOBALS) {
        set_error(err, "em_loader: limit: global_size exceeds MAX_GLOBALS");
        return false;
    }
    if (rodata_total > MAX_FILE_SIZE) {
        set_error(err, "em_loader: limit: rodata_total exceeds file limit");
        return false;
    }

    if (version == EM_VERSION_V6) {
        auto v6m = std::make_shared<ParsedV6Meta>();
        if (!parse_v6_metadata(rd, *v6m, err)) return false;
        mod.present_v6 = true;
        mod.v6 = std::move(v6m);
    }

    // Even zero-length records need 18 fixed bytes. Check multiplication and
    // remaining bytes before reserve or per-record work.
    uint64_t min_functions_bytes = 0;
    if (!checked_mul(function_count, 18u, min_functions_bytes) ||
        min_functions_bytes > rd.remaining()) {
        set_error(err, "em_loader: format: function records cannot fit in file");
        return false;
    }
    mod.functions.reserve(function_count);
    std::vector<uint8_t> slot_seen(MAX_SLOTS, 0);
    uint32_t max_slot = 0;
    uint64_t actual_rodata = 0;

    for (uint32_t i = 0; i < function_count; ++i) {
        ParsedFn f;
        if (!parse_name(rd, f.name, "function name", err)) return false;

        uint32_t code_size = 0, rodata_size = 0;
        if (!rd.u32(f.slot_index)) {
            set_error(err, "em_loader: format: truncated function metadata (slot_index)");
            return false;
        }
        if (f.slot_index >= MAX_SLOTS) {
            set_error(err, "em_loader: limit: slot_index exceeds MAX_SLOTS");
            return false;
        }
        if (slot_seen[f.slot_index]) {
            set_error(err, "em_loader: format: duplicate function slot " +
                           std::to_string(f.slot_index));
            return false;
        }
        slot_seen[f.slot_index] = 1;
        max_slot = std::max(max_slot, f.slot_index);

        // v5 per-function record: is_ir byte + hoisted signature, then either
        // the IR blob (is_ir=1) or the v4 raw-x86 body (is_ir=0).
        if (version == EM_VERSION_V5 || version == EM_VERSION_V6) {
            uint8_t is_ir = 0;
            if (!rd.u8(is_ir)) {
                set_error(err, "em_loader: format: truncated is_ir byte");
                return false;
            }
            if (is_ir != 0 && is_ir != 1) {
                set_error(err, "em_loader: format: invalid is_ir byte (must be 0 or 1)");
                return false;
            }
            // Record the explicit per-function IR/raw marker. This is the
            // SECURE-DEFAULT discriminator load_em_bytes_impl gates on (a
            // raw-x86 v5 function, is_ir=0, is rejected under the secure
            // default before any executable allocation).
            f.is_ir = (is_ir != 0);
            if (mod.portable_ir && !f.is_ir) {
                set_error(err, "em_loader: format: EM_ABI_IR_PORTABLE module cannot contain raw x86 function \"" +
                               f.name + "\"");
                return false;
            }
            if (!parse_signature(rd, f.signature, err)) return false;
            if (is_ir) {
                // IR function: read the opaque ir_blob. parse_file does NOT
                // interpret it — deserialization + validation + re-emit happen
                // in load_em_file_impl BEFORE alloc_executable_rw.
                uint32_t ir_blob_len = 0;
                if (!rd.u32(ir_blob_len)) {
                    set_error(err, "em_loader: format: truncated v5 ir_blob_len");
                    return false;
                }
                if (ir_blob_len > MAX_FILE_SIZE) {
                    set_error(err, "em_loader: limit: v5 ir_blob_len exceeds file limit");
                    return false;
                }
                if (ir_blob_len > rd.remaining()) {
                    set_error(err, "em_loader: format: v5 ir_blob cannot fit in file");
                    return false;
                }
                const uint8_t* blob = nullptr;
                if (!rd.take(ir_blob_len, blob)) {
                    set_error(err, "em_loader: format: truncated v5 ir_blob");
                    return false;
                }
                // P6 fix: is_ir=1 with ir_blob_len=0 is malformed (an IR
                // function must carry a non-empty blob).
                if (ir_blob_len == 0) {
                    set_error(err, "em_loader: format: v5 is_ir=1 with empty ir_blob");
                    return false;
                }
                f.ir_blob.assign(blob, blob + ir_blob_len);
                mod.functions.push_back(std::move(f));
                continue;  // NO code/rodata/relocs/native_bindings follow.
            }
            // is_ir == 0: fall through to the raw-x86 body (code_size +
            // rodata_size follow, same as v3/v4 after the hoisted signature).
        }

        if (!rd.u32(code_size) || !rd.u32(rodata_size)) {
            set_error(err, "em_loader: format: truncated function metadata (code/rodata size)");
            return false;
        }

        if (code_size == 0 || code_size > MAX_CODE_PER_FN) {
            set_error(err, "em_loader: limit: invalid/excessive code_size in \"" + f.name + "\"");
            return false;
        }
        if (rodata_size > MAX_RODATA_PER_FN) {
            set_error(err, "em_loader: limit: rodata_size exceeds MAX_RODATA_PER_FN");
            return false;
        }
        uint64_t payload_size = 0;
        if (!checked_add(code_size, rodata_size, payload_size) ||
            payload_size > rd.remaining()) {
            set_error(err, "em_loader: format: function code/rodata cannot fit in file");
            return false;
        }
        const uint8_t* code = nullptr;
        const uint8_t* rodata = nullptr;
        if (!rd.take(code_size, code) || !rd.take(rodata_size, rodata)) {
            set_error(err, "em_loader: format: truncated function payload");
            return false;
        }
        f.code.assign(code, code + code_size);
        f.rodata.assign(rodata, rodata + rodata_size);
        if (!checked_add(actual_rodata, rodata_size, actual_rodata)) {
            set_error(err, "em_loader: format: rodata_total overflow");
            return false;
        }

        uint32_t reloc_count = 0;
        if (!rd.u32(reloc_count)) {
            set_error(err, "em_loader: format: truncated reloc_count");
            return false;
        }
        if (reloc_count > MAX_RELOCS_PER_FN) {
            set_error(err, "em_loader: limit: reloc_count exceeds MAX_RELOCS_PER_FN");
            return false;
        }
        uint64_t reloc_bytes = 0;
        const uint64_t reloc_record_size = version == EM_VERSION_V1 ? 5u : 9u;
        if (!checked_mul(reloc_count, reloc_record_size, reloc_bytes) || reloc_bytes > rd.remaining()) {
            set_error(err, "em_loader: format: relocation records cannot fit in file");
            return false;
        }
        f.relocs.resize(reloc_count);
        for (EmReloc& r : f.relocs) {
            if (!rd.u32(r.offset) || !rd.u8(r.kind) || (version != EM_VERSION_V1 && !rd.u32(r.addend))) {
                set_error(err, "em_loader: format: truncated relocation");
                return false;
            }
            // Use subtraction in 64-bit space: r.offset + 8 must never wrap.
            if (!(f.code.size() >= 8 &&
                  uint64_t(r.offset) <= uint64_t(f.code.size()) - 8)) {
                set_error(err, "em_loader: format: relocation offset out of range in \"" +
                               f.name + "\"");
                return false;
            }
            const uint8_t max_kind = version == EM_VERSION_V1 ? EmReloc::ModuleRegistryBase : EmReloc::FunctionRodataBase;
            if (r.kind > max_kind) {
                set_error(err, "em_loader: format: invalid relocation kind " +
                               std::to_string(static_cast<unsigned>(r.kind)));
                return false;
            }
            if(r.kind!=EmReloc::FunctionRodataBase&&r.addend!=0){set_error(err,"em_loader: format: relocation addend only valid for function rodata");return false;}
            if(r.kind==EmReloc::FunctionRodataBase&&r.addend>f.rodata.size()){set_error(err,"em_loader: format: rodata relocation addend out of range");return false;}
            if (r.kind == EmReloc::ModuleRegistryBase && !registry) {
                set_error(err, "em_loader: binding: ModuleRegistryBase relocation requires a registry");
                return false;
            }
        }
        // v2+ records carry a canonical export signature + symbolic native
        // bindings (v3 keeps the v2 per-function layout byte-identical; only
        // the name directory's contents differ - F1 visibility). v5 hoisted
        // the signature above the is_ir branch, so it is NOT re-read here.
        if(version >= EM_VERSION_V2) {
            if (version != EM_VERSION_V5 && version != EM_VERSION_V6) {
                if(!parse_signature(rd,f.signature,err))return false;
            }
            uint32_t binding_count=0;if(!rd.u32(binding_count)){set_error(err,"em_loader: format: truncated native binding count");return false;}
            if(binding_count>MAX_RELOCS_PER_FN){set_error(err,"em_loader: limit: native binding count");return false;}
            // Each binding needs >= 18 bytes on disk (u32 offset + u16 name len
            // + 8-byte canonical ret type + u32 param count); reject before
            // resize() so a tiny file cannot force a large allocation.
            {uint64_t min_binding_bytes=0;if(!checked_mul(binding_count,18u,min_binding_bytes)||min_binding_bytes>rd.remaining()){set_error(err,"em_loader: format: native binding records cannot fit in file");return false;}}
            f.native_bindings.resize(binding_count);
            for(auto& b:f.native_bindings){
                if(!rd.u32(b.offset)||!parse_name(rd,b.name,"native binding name",err)||!parse_signature(rd,b.signature,err))return false;
                if(uint64_t(b.offset)+8>f.code.size()){set_error(err,"em_loader: format: native binding offset out of range");return false;}
                if(!natives){set_error(err,"em_loader: binding: v2 module requires a host native allowlist");return false;}
                if(is_forbidden_internal_native(b.name)){set_error(err,"em_loader: binding: compiler-internal native \""+b.name+"\" is not permitted in loaded module");return false;}
                auto it=natives->find(b.name);if(it==natives->end()||!it->second.fn_ptr){set_error(err,"em_loader: binding: missing native \""+b.name+"\"");return false;}
                if(!canonical_type_same(it->second.ret,b.signature.ret)||it->second.params.size()!=b.signature.params.size()){set_error(err,"em_loader: binding: signature mismatch for native \""+b.name+"\"");return false;}
                for(size_t pi=0;pi<b.signature.params.size();++pi)if(!canonical_type_same(it->second.params[pi],b.signature.params[pi])){set_error(err,"em_loader: binding: signature mismatch for native \""+b.name+"\"");return false;}
                // Finding B (EM_FORMAT_RED_TEAM 2026-07-11): PERM_FFI load-side
                // enforcement. A hand-crafted .em bypasses sema's compile-time
                // PERM_FFI gate, so the loader must check NativeSig::permission
                // here. A native flagged PERM_FFI is rejected if the loading
                // module's permissions lack the FFI bit. This mirrors sema's
                // compile-time check (sema.cpp:1954) at the load boundary.
                if (!has_required_perms(module_permissions, it->second.permission)) {
                    set_error(err, "em_loader: binding: native \"" + b.name + "\" requires " +
                                   missing_perms_name(module_permissions, it->second.permission) +
                                   " permission (module lacks it)");
                    return false;
                }
            }
        }
        mod.functions.push_back(std::move(f));
    }

    if (actual_rodata != rodata_total) {
        set_error(err, "em_loader: format: rodata_total does not match function records");
        return false;
    }

    const uint8_t* globals = nullptr;
    if (!rd.take(global_size, globals)) {
        set_error(err, "em_loader: format: truncated globals block");
        return false;
    }
    // Preserve serialized initialized bytes exactly; do not substitute a new
    // zero-filled block on this path.
    mod.globals.assign(globals, globals + global_size);

    uint32_t name_count = 0;
    if (!rd.u32(name_count)) {
        set_error(err, "em_loader: format: missing name directory");
        return false;
    }
    if (name_count > MAX_NAMES) {
        set_error(err, "em_loader: limit: name_table_count exceeds MAX_NAMES");
        return false;
    }
    uint64_t min_name_bytes = 0;
    if (!checked_mul(name_count, 6u, min_name_bytes) || min_name_bytes > rd.remaining()) {
        set_error(err, "em_loader: format: name directory cannot fit in file");
        return false;
    }
    mod.names.reserve(name_count);
    for (uint32_t i = 0; i < name_count; ++i) {
        std::string name;
        if (!parse_name(rd, name, "directory name", err)) return false;
        uint32_t slot = 0;
        if (!rd.u32(slot)) {
            set_error(err, "em_loader: format: truncated name-directory slot");
            return false;
        }
        if (slot >= MAX_SLOTS || !slot_seen[slot]) {
            set_error(err, "em_loader: format: name directory references an impossible slot");
            return false;
        }
        mod.names.emplace_back(std::move(name), slot);
    }

    // Optional trailing debug section ("EMDB"), emitted only under --debug.
    // For v4, an EMSG signature block is mandatory at EOF (after any EMDB).
    // For v5/v6, an EMSG signature block is optional at EOF (after any EMDB).
    // In all cases, the signed payload covers bytes[0 .. sig_block_start),
    // including any EMDB debug section.
    auto parse_emsg_trailer = [&]() -> bool {
        if (rd.remaining() != EM_SIG_BLOCK_SIZE) {
            set_error(err, "em_loader: format: v" + std::to_string(version) +
                           " module has a malformed signature block (wrong trailing size)");
            return false;
        }
        const uint64_t payload_end = rd.pos;
        uint32_t sig_magic = 0;
        uint32_t sig_payload_len = 0;
        if (!rd.u32(sig_magic) || !rd.u32(sig_payload_len)) {
            set_error(err, "em_loader: format: truncated signature block header");
            return false;
        }
        if (sig_magic != EM_SIG_MAGIC) {
            set_error(err, "em_loader: format: bad signature-block sentinel");
            return false;
        }
        // The block's payload_len MUST equal the position the parser reached at
        // the end of the name directory / optional debug section (otherwise the
        // signed range is a lie — a truncated or padded file would verify
        // against a different byte range than the loader actually parsed). This
        // is a structural cross-check; cryptographic verification happens in
        // load_em_bytes_impl.
        if (sig_payload_len != payload_end) {
            set_error(err, "em_loader: format: signature payload length does not match content length");
            return false;
        }
        const uint8_t* pk = nullptr;
        const uint8_t* sg = nullptr;
        if (!rd.take(EM_SIG_PUBKEY_SIZE, pk) || !rd.take(EM_SIG_SIGNATURE_SIZE, sg)) {
            set_error(err, "em_loader: format: truncated signature block payload");
            return false;
        }
        std::memcpy(mod.pubkey_id.data(), pk, EM_SIG_PUBKEY_SIZE);
        std::memcpy(mod.signature.data(), sg, EM_SIG_SIGNATURE_SIZE);
        mod.sig_payload_len = sig_payload_len;
        mod.has_signature_block = true;
        return true;
    };
    if (version == EM_VERSION) {
        if (rd.remaining() > EM_SIG_BLOCK_SIZE) {
            uint32_t next_magic = 0;
            if (!peek_u32_le(rd, next_magic) || next_magic != EM_DEBUG_MAGIC) {
                set_error(err, "em_loader: format: v4 module has a malformed signature block (wrong trailing size)");
                return false;
            }
            if (!parse_debug_section(rd, uint64_t(file.size()) - EM_SIG_BLOCK_SIZE, slot_seen, mod.debug_info, err))
                return false;
        }
        if (!parse_emsg_trailer()) return false;
    } else if (version == EM_VERSION_V5 || version == EM_VERSION_V6) {
        if (rd.remaining() > 0) {
            uint32_t next_magic = 0;
            if (!peek_u32_le(rd, next_magic)) {
                set_error(err, "em_loader: format: trailing bytes after name directory");
                return false;
            }
            if (next_magic == EM_DEBUG_MAGIC) {
                if (rd.remaining() < 12) {
                    set_error(err, "em_loader: debug: truncated debug section header");
                    return false;
                }
                const uint32_t debug_len = read_u32_le_at(file, static_cast<size_t>(rd.pos) + 8);
                uint64_t dbg_hdr_end = 0, dbg_end = 0;
                if (!checked_add(rd.pos, 12u, dbg_hdr_end) ||
                    !checked_add(dbg_hdr_end, debug_len, dbg_end) ||
                    dbg_end > uint64_t(file.size())) {
                    set_error(err, "em_loader: debug: debug_len does not match remaining section bytes");
                    return false;
                }
                const bool has_sig_after = dbg_end < uint64_t(file.size());
                if (has_sig_after && uint64_t(file.size()) - dbg_end != EM_SIG_BLOCK_SIZE) {
                    set_error(err, "em_loader: format: v" + std::to_string(version) +
                                   " module has a malformed signature block (wrong trailing size)");
                    return false;
                }
                if (!parse_debug_section(rd, dbg_end, slot_seen, mod.debug_info, err))
                    return false;
                if (has_sig_after && !parse_emsg_trailer())
                    return false;
            } else if (next_magic == EM_SIG_MAGIC) {
                if (!parse_emsg_trailer()) return false;
            } else {
                set_error(err, "em_loader: format: trailing bytes after name directory");
                return false;
            }
        }
    } else {
        if (rd.remaining() > 0) {
            uint32_t next_magic = 0;
            if (!peek_u32_le(rd, next_magic) || next_magic != EM_DEBUG_MAGIC) {
                set_error(err, "em_loader: format: trailing bytes after name directory");
                return false;
            }
            if (!parse_debug_section(rd, uint64_t(file.size()), slot_seen, mod.debug_info, err))
                return false;
        }
    }
    if (rd.remaining() != 0) {
        set_error(err, "em_loader: format: trailing bytes after signature block");
        return false;
    }
    if (mod.entry_slot != EM_NO_ENTRY &&
        (mod.entry_slot >= MAX_SLOTS || !slot_seen[mod.entry_slot])) {
        set_error(err, "em_loader: format: entry_slot does not name a function");
        return false;
    }

    if (mod.version == EM_VERSION_V6 && mod.present_v6 && mod.v6) {
        mod.dispatch_size = mod.v6->physical_slot_count;
    } else {
        mod.dispatch_size = function_count == 0
            ? 0
            : std::max<size_t>(static_cast<size_t>(max_slot) + 1, function_count);
    }
    return true;
}

// ─── v6 (Red 9) V6-metadata -> ModuleLayoutPlan adapter ─────────────────────
ModuleLayoutPlan v6_metadata_as_plan(const ParsedV6Meta& m) {
    ModuleLayoutPlan plan;
    plan.module_id = "<v6-loaded>";
    plan.keyed = (m.dispatch_mode == EM_V6_DISPATCH_KEYED);
    plan.logical_slot_count = m.logical_slot_count;
    plan.physical_slot_count = m.physical_slot_count;
    plan.domains.reserve(m.domains.size());
    for (const auto& d : m.domains) {
        DispatchDomain dd;
        dd.module_id = "<v6-loaded>";
        dd.visibility = static_cast<Visibility>(d.visibility);
        dd.calling_mode = static_cast<CallingMode>(d.calling_mode);
        dd.abi_fingerprint = d.abi_fingerprint;
        dd.dispatch_domain = d.dispatch_domain;
        dd.domain_salt = d.domain_salt;
        dd.strategy_version = d.strategy_version;
        dd.physical_base = d.physical_base;
        dd.physical_count = d.physical_count;
        dd.logical_count = d.logical_count;
        dd.padding_count = d.padding_count;
        dd.padding_ordinal = d.padding_ordinal;
        dd.logical_slots = d.logical_slots;
        plan.domains.push_back(std::move(dd));
    }
    plan.logical_routes.reserve(m.logical_routes.size());
    for (const auto& r : m.logical_routes) {
        LogicalRoute lr;
        lr.logical_slot = r.logical_slot;
        lr.domain_index = r.domain_index;
        lr.ordinal = r.ordinal;
        lr.abi_fingerprint = r.abi_fingerprint;
        lr.visibility = static_cast<Visibility>(r.visibility);
        lr.calling_mode = static_cast<CallingMode>(r.calling_mode);
        lr.dispatch_domain = r.dispatch_domain;
        plan.logical_routes.push_back(std::move(lr));
    }
    plan.physical_entries.reserve(m.physical_entries.size());
    for (const auto& p : m.physical_entries) {
        PhysicalEntry pe;
        pe.physical_slot = p.physical_slot;
        pe.abi_fingerprint = p.abi_fingerprint;
        pe.visibility = static_cast<Visibility>(p.visibility);
        pe.calling_mode = static_cast<CallingMode>(p.calling_mode);
        pe.dispatch_domain = p.dispatch_domain;
        pe.name = p.name;
        pe.is_padding = p.is_padding;
        pe.logical_slot = p.logical_slot;
        pe.domain_index = p.domain_index;
        pe.ordinal = p.ordinal;
        plan.physical_entries.push_back(std::move(pe));
    }
    plan.padding_descriptors.reserve(m.padding_descriptors.size());
    for (const auto& pd : m.padding_descriptors) {
        PaddingDescriptor pdd;
        pdd.domain_index = pd.domain_index;
        pdd.ordinal = pd.ordinal;
        pdd.physical_slot = pd.physical_slot;
        pdd.abi_fingerprint = pd.abi_fingerprint;
        pdd.visibility = static_cast<Visibility>(pd.visibility);
        pdd.calling_mode = static_cast<CallingMode>(pd.calling_mode);
        pdd.dispatch_domain = pd.dispatch_domain;
        plan.padding_descriptors.push_back(std::move(pdd));
    }
    return plan;
}

// The post-file-read tail of `load_em_file_impl`: parse the in-memory buffer,
// verify the signature (v4), stage + publish the exec pages. Shared by the
// file-path entry (`load_em_file_impl` reads the file then calls this) and the
// byte-buffer entry (`load_em_bytes_impl` takes the buffer directly). The
// `file` vector is the full .em content (the signed-payload bytes are its
// leading `parsed.sig_payload_len` bytes, which parse_file cross-checked).
bool load_em_bytes_impl(const std::vector<uint8_t>& file, LoadedModule& out,
                        std::string* err, ModuleRegistry* registry,
                        const std::unordered_map<std::string, NativeSig>* natives,
                        const EmVerifyPolicy* verify,
                        const EmLoadPolicy* load_policy,
                        const EmV6HostCaps* v6_caps,
                        LoadedPortableModule* portable_out = nullptr) {
    // EmLoadPolicy: null == the SECURE DEFAULT (module_permissions = 0,
    // allow_raw_x86 = false, allow_unsigned_ir = false). Resolve the effective values once so every
    // check below uses the same policy.
    const bool portable_mode = (portable_out != nullptr);
    const uint32_t module_permissions = load_policy ? load_policy->module_permissions : 0u;
    const bool allow_raw_x86 = (!portable_mode && load_policy) ? load_policy->allow_raw_x86 : false;
    // F124: runtime guard storage for re-emitted IR (opt-in; see EmLoadPolicy).
    // On the portable interpreter path traps raise InterpTrap, so trap_stub
    // is not required and guards are always canonicalized.
    const bool context_guards = portable_mode || (load_policy && load_policy->context_reg_guards);
    if (context_guards && !portable_mode && !load_policy->trap_stub) {
        set_error(err, "em_loader: policy: context_reg_guards requires a trap_stub "
                       "(a guard trap without one would kill the host process)");
        return false;
    }

    const bool signed_only = verify && verify->signed_only();
    const bool has_required_pubkey = load_policy && load_policy->required_pubkey != nullptr;
    const bool require_sig_flag = load_policy && load_policy->require_signature;
    ed25519::PubKey required_pk_val{};
    const ed25519::PubKey* required_pk = nullptr;
    if (has_required_pubkey) {
        std::memcpy(required_pk_val.data(), load_policy->required_pubkey, EM_SIG_PUBKEY_SIZE);
        if (!trusted_key_valid(required_pk_val)) {
            set_error(err, "em_loader: signature: invalid required_pubkey "
                           "(non-canonical, not on the curve, or of small order)");
            return false;
        }
        required_pk = &required_pk_val;
    }
    if (signed_only) {
        // F138: every trusted key must be a canonical, large-order point. A
        // small-order key (all-zero, identity, ...) makes signatures forgeable
        // by anyone; fail the whole load so the host learns its keyring is bad
        // instead of running "signed-only" with a forgeable key.
        for (size_t i = 0; i < verify->trusted_keys.size(); ++i) {
            if (!trusted_key_valid(verify->trusted_keys[i])) {
                set_error(err, "em_loader: signature: invalid trusted key in keyring (entry " +
                               std::to_string(i) + " is non-canonical, not on the curve, or of small order)");
                return false;
            }
        }
        if (required_pk) {
            bool found = false;
            for (const auto& k : verify->trusted_keys) {
                if (std::memcmp(k.data(), required_pk->data(), EM_SIG_PUBKEY_SIZE) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                set_error(err, "em_loader: signature: required_pubkey is not in the host's trusted keyring");
                return false;
            }
        }
    }
    const bool need_sig = signed_only || has_required_pubkey;
    if (require_sig_flag && !need_sig) {
        set_error(err, "em_loader: signature: require_signature is set but no verification key was provided");
        return false;
    }
    if (need_sig) {
        // F141: authenticate before parsing (see signed_only_precheck).
        if (!signed_only_precheck(file, verify, required_pk, allow_raw_x86, err)) return false;
    }
    // Without a key only the host's word lets an IR module in (allow_raw_x86
    // is the stronger grant and implies it, on the interpreter path too).
    // Asked before parsing, so that under the default policy no byte behind
    // the version word of such a module is looked at; asked once more below.
    const bool unsigned_ir_ok = load_policy &&
                                (load_policy->allow_unsigned_ir || load_policy->allow_raw_x86);
    if (!need_sig && !unsigned_ir_ok && file.size() >= 8 && read_u32_le_at(file, 0) == EM_MAGIC) {
        const uint32_t version = read_u32_le_at(file, 4);
        if (version == EM_VERSION_V5 || version == EM_VERSION_V6) {
            set_error(err, file_has_trailing_emsg(file)
                ? "em_loader: signature: v" + std::to_string(version) +
                  " module requires a verification key; host provided none (dev mode cannot run signed code unverified)"
                : unsigned_ir_rejection_message(version));
            return false;
        }
    }

    ParsedModule parsed;
    if (!parse_file(file, parsed, registry, natives, module_permissions, err)) return false;

    // Arithmetic-mode policy (--debug): refuse a mismatch before any code is
    // published. A null policy means ReleaseOnly.
    {
        const EmArithMode am = load_policy ? load_policy->arith_mode : EmArithMode::ReleaseOnly;
        if (parsed.checked_arith && am == EmArithMode::ReleaseOnly) {
            set_error(err, "em_loader: module was compiled with --debug (checked arithmetic) "
                           "but the host accepts release modules only");
            return false;
        }
        if (!parsed.checked_arith && am == EmArithMode::DebugOnly) {
            set_error(err, "em_loader: module was compiled without --debug (release arithmetic) "
                           "but the host accepts debug modules only");
            return false;
        }
    }

    // FIX 3 (EM_FORMAT_RED_TEAM 2026-07-11): reject raw-x86 formats (v1-v4)
    // by default. v1-v4 store raw x86 machine code — an arbitrary-code-
    // execution surface by construction (the loader maps the bytes executable
    // with no validation). A host that needs to load
    // existing v1-v4 artifacts passes EmLoadPolicy{allow_raw_x86=true} for
    // back-compat. This check runs BEFORE the signature/dev-mode policy so a
    // raw-x86 module is rejected regardless of its signature status.
    if (portable_mode) {
        if (parsed.version != EM_VERSION_V5 && parsed.version != EM_VERSION_V6) {
            set_error(err, "em_loader: portable: raw x86 format v" +
                           std::to_string(parsed.version) +
                           " cannot be loaded by the interpreter (only all-IR v5/v6 accepted)");
            return false;
        }
        for (const auto& pf : parsed.functions) {
            if (!pf.is_ir) {
                set_error(err, "em_loader: portable: function \"" + pf.name +
                               "\" ships raw x86 (is_ir=0); interpreter load requires all-IR");
                return false;
            }
        }
        if (parsed.version == EM_VERSION_V6 && parsed.present_v6 && parsed.v6 &&
            parsed.v6->dispatch_mode == EM_V6_DISPATCH_KEYED) {
            set_error(err, "em_loader: portable: keyed V6 modules are not supported on the interpreter path");
            return false;
        }
    } else if (parsed.version != EM_VERSION_V5 && parsed.version != EM_VERSION_V6 &&
        !allow_raw_x86) {
        set_error(err, raw_x86_rejection_message(parsed.version));
        return false;
    }

    // v5 mixed-mode secure default (EM_FORMAT_RED_TEAM 2026-07-11, D8
    // follow-up / MAINTENANCE_LOG 2026-07-12 candidate #1): a v5 module may
    // MIX IR and raw-x86 functions per-function (the on-disk is_ir byte). The
    // IR functions (is_ir=1) are re-emitted from validated IR (safe). The
    // raw-x86 fallback functions (is_ir=0) are an arbitrary-code-execution
    // surface by construction — exactly the surface FIX 3 rejects for v1-v4.
    // The secure default therefore rejects a v5 module that contains ANY
    // raw-x86 function, BEFORE any executable allocation and BEFORE the
    // signature/dev-mode policy, so a raw-x86-bearing v5 module is rejected
    // regardless of its signature status. A host that needs
    // to load mixed/raw v5 artifacts passes EmLoadPolicy{allow_raw_x86=true}
    // for back-compat (the explicit opt-in; under it the raw-x86 functions
    // load as raw x86 and the IR functions re-emit as usual). The explicit
    // ParsedFn::is_ir marker is the discriminator (not ir_blob.empty()) so
    // the gate does not lean on an empty-blob side effect.
    if (parsed.version == EM_VERSION_V5 && !allow_raw_x86) {
        for (const auto& pf : parsed.functions) {
            if (!pf.is_ir) {
                set_error(err, "em_loader: format: v5 function \"" + pf.name +
                               "\" ships raw x86 (is_ir=0), rejected by default " +
                               "(only v5 IR functions accepted); pass " +
                               "EmLoadPolicy{allow_raw_x86=true} for back-compat");
                return false;
            }
        }
    }

    // ─── v6 (Red 9, §11.3, §11.4, §11.6) capability-matrix validation ───────
    bool v6_keyed_mode = false;
    if (parsed.version == EM_VERSION_V6) {
        if (!parsed.present_v6 || !parsed.v6) { set_error(err, "em_loader: v6: missing parsed metadata"); return false; }
        const ParsedV6Meta& m = *parsed.v6;
        const bool host_keyed_runtime = v6_caps ? v6_caps->keyed_dispatch_runtime : false;
        const bool host_blob_v2 = v6_caps ? v6_caps->blob_v2_re_emit : false;
        const bool host_allow_identity = v6_caps ? v6_caps->allow_identity_mode : false;
        const bool host_allow_keyed = v6_caps ? v6_caps->allow_keyed_mode : false;
        const bool host_allow_raw = v6_caps ? v6_caps->allow_raw_x86 : false;
        const auto* host_strategies = v6_caps ? &v6_caps->registered_strategies : nullptr;
        const bool host_abi_all = v6_caps ? v6_caps->supports_all_abi_domains : false;
        const auto* host_abi_set = v6_caps ? &v6_caps->supported_abi_domains : nullptr;
        v6_keyed_mode = (m.dispatch_mode == EM_V6_DISPATCH_KEYED);
        if (!host_allow_raw) {
            for (const auto& pf : parsed.functions) {
                if (!pf.is_ir) { set_error(err, "em_loader: v6: function \"" + pf.name + "\" ships raw x86 (is_ir=0), rejected by default (V6 raw code requires EmV6HostCaps{allow_raw_x86=true})"); return false; }
            }
        }
        std::vector<bool> cap_seen(EM_V6_CAP_MAX_KNOWN + 1, false);
        for (const auto& c : m.capabilities) {
            if (c.capability_id == 0 || c.capability_id > EM_V6_CAP_MAX_KNOWN) { set_error(err, "em_loader: v6: unrecognized capability id " + std::to_string(c.capability_id)); return false; }
            if (cap_seen[c.capability_id]) { set_error(err, "em_loader: v6: duplicate capability id " + std::to_string(c.capability_id)); return false; }
            cap_seen[c.capability_id] = true;
            switch (c.capability_id) {
                case EM_V6_CAP_KEYED_DISPATCH_RUNTIME:
                    if (c.required_value == 0) { set_error(err, "em_loader: v6: CapKeyedDispatchRuntime required_value == 0 (contradictory)"); return false; }
                    if (!host_keyed_runtime) { set_error(err, "em_loader: v6: module requires keyed-dispatch runtime; host provides none"); return false; }
                    break;
                case EM_V6_CAP_BLOB_V2_RE_EMIT:
                    if (c.required_value == 0) { set_error(err, "em_loader: v6: CapBlobV2ReEmit required_value == 0 (contradictory)"); return false; }
                    if (!host_blob_v2) { set_error(err, "em_loader: v6: module requires blob-v2 Thin IR re-emit; host deserializer does not support it"); return false; }
                    break;
                case EM_V6_CAP_DISPATCH_STRATEGY: {
                    if (c.required_value != m.strategy_version) { set_error(err, "em_loader: v6: CapDispatchStrategy value != strategy_version (contradictory)"); return false; }
                    bool found = false;
                    if (host_strategies) { for (const auto& [sid, sv] : *host_strategies) if (sid == m.strategy_id && sv == m.strategy_version) { found = true; break; } }
                    if (!found) { set_error(err, "em_loader: v6: module strategy \"" + m.strategy_id + "\" v" + std::to_string(m.strategy_version) + " not registered with the host"); return false; }
                    break;
                }
                case EM_V6_CAP_DISPATCH_MODE:
                    if (c.required_value != m.dispatch_mode) { set_error(err, "em_loader: v6: CapDispatchMode value != dispatch_mode (contradictory)"); return false; }
                    if (m.dispatch_mode == EM_V6_DISPATCH_KEYED && !host_allow_keyed) { set_error(err, "em_loader: v6: module dispatch mode is Keyed; host did not opt into keyed V6"); return false; }
                    if (m.dispatch_mode == EM_V6_DISPATCH_IDENTITY && !host_allow_identity) { set_error(err, "em_loader: v6: module dispatch mode is Identity; host did not opt into identity V6"); return false; }
                    break;
                case EM_V6_CAP_ABI_DOMAIN_SET:
                    if (c.required_value != m.domains.size()) { set_error(err, "em_loader: v6: CapAbiDomainSet value != domain count (contradictory)"); return false; }
                    if (!host_abi_all) {
                        for (const auto& d : m.domains) {
                            bool supported = false;
                            if (host_abi_set) { for (uint64_t fp : *host_abi_set) if (fp == d.abi_fingerprint) { supported = true; break; } }
                            if (!supported) { set_error(err, "em_loader: v6: module declares ABI domain fingerprint " + std::to_string(d.abi_fingerprint) + " not in the host's supported ABI-domain set"); return false; }
                        }
                    }
                    break;
                default: set_error(err, "em_loader: v6: unrecognized capability id " + std::to_string(c.capability_id)); return false;
            }
        }
        if (v6_keyed_mode && !cap_seen[EM_V6_CAP_KEYED_DISPATCH_RUNTIME]) { set_error(err, "em_loader: v6: keyed module missing CapKeyedDispatchRuntime (contradictory)"); return false; }
        if (!cap_seen[EM_V6_CAP_BLOB_V2_RE_EMIT]) { set_error(err, "em_loader: v6: module missing CapBlobV2ReEmit (V6 IR requires blob-v2)"); return false; }
        if (!cap_seen[EM_V6_CAP_DISPATCH_MODE]) { set_error(err, "em_loader: v6: module missing CapDispatchMode (contradictory)"); return false; }
        if (!cap_seen[EM_V6_CAP_DISPATCH_STRATEGY]) { set_error(err, "em_loader: v6: module missing CapDispatchStrategy (contradictory)"); return false; }
        if (!cap_seen[EM_V6_CAP_ABI_DOMAIN_SET]) { set_error(err, "em_loader: v6: module missing CapAbiDomainSet (contradictory)"); return false; }
        std::vector<bool> ls_seen(m.logical_slot_count, false);
        for (const auto& r : m.logical_routes) {
            if (r.logical_slot >= m.logical_slot_count || ls_seen[r.logical_slot]) { set_error(err, "em_loader: v6: logical route slot out of range or duplicate"); return false; }
            ls_seen[r.logical_slot] = true;
            if (r.domain_index >= m.domains.size()) { set_error(err, "em_loader: v6: route domain_index out of range"); return false; }
            const auto& d = m.domains[r.domain_index];
            if (r.abi_fingerprint != d.abi_fingerprint || r.visibility != d.visibility || r.calling_mode != d.calling_mode || r.dispatch_domain != d.dispatch_domain) { set_error(err, "em_loader: v6: route/domain ABI/visibility/mode/domain mismatch"); return false; }
            if (r.ordinal >= d.logical_count) { set_error(err, "em_loader: v6: route ordinal >= domain logical_count"); return false; }
            if (d.logical_slots.size() != d.logical_count || d.logical_slots[r.ordinal] != r.logical_slot) { set_error(err, "em_loader: v6: route logical slot != domain logical_slots[ordinal]"); return false; }
        }
        std::vector<bool> ps_seen(m.physical_slot_count, false);
        std::vector<uint32_t> slot_domain(m.physical_slot_count, UINT32_MAX);
        for (uint32_t di = 0; di < m.domains.size(); ++di) {
            const auto& d = m.domains[di];
            for (uint32_t s = d.physical_base; s < d.physical_base + d.physical_count; ++s) {
                if (s >= m.physical_slot_count || ps_seen[s]) { set_error(err, "em_loader: v6: physical domain overlap or out of range"); return false; }
                ps_seen[s] = true; slot_domain[s] = di;
            }
        }
        // Exactly one physical entry per physical slot (phys_count ==
        // physical_slot_count, so uniqueness makes it a bijection). The index
        // also turns the padding-descriptor lookup below into O(1) (it was a
        // padding_descriptors x physical_entries scan).
        std::vector<uint32_t> entry_at_slot(m.physical_slot_count, UINT32_MAX);
        for (uint32_t ei = 0; ei < m.physical_entries.size(); ++ei) {
            const auto& p = m.physical_entries[ei];
            if (p.physical_slot >= m.physical_slot_count || !ps_seen[p.physical_slot]) { set_error(err, "em_loader: v6: physical entry out of range or uncovered"); return false; }
            if (entry_at_slot[p.physical_slot] != UINT32_MAX) { set_error(err, "em_loader: v6: duplicate physical entry for physical slot " + std::to_string(p.physical_slot)); return false; }
            entry_at_slot[p.physical_slot] = ei;
            // F67: identity dispatch indexes dispatch[logical] directly
            // (CallScript, CallIndirect, resolve_entry_by_name, entry()), so
            // an identity module must place every function at its own logical
            // slot and carry no padding.
            if (m.dispatch_mode == EM_V6_DISPATCH_IDENTITY && (p.is_padding || p.physical_slot != p.logical_slot)) {
                set_error(err, "em_loader: v6: identity-mode physical entry for slot " + std::to_string(p.physical_slot) +
                               " is not placed at its logical slot (identity requires physical_slot == logical_slot, no padding)");
                return false;
            }
            const uint32_t di = slot_domain[p.physical_slot];
            const auto& d = m.domains[di];
            if (p.domain_index != di || p.abi_fingerprint != d.abi_fingerprint || p.visibility != d.visibility || p.calling_mode != d.calling_mode || p.dispatch_domain != d.dispatch_domain) { set_error(err, "em_loader: v6: physical entry domain/ABI/visibility/mode/domain mismatch"); return false; }
            if (p.is_padding) {
                if (p.ordinal != d.padding_ordinal) { set_error(err, "em_loader: v6: padding physical entry ordinal != padding_ordinal"); return false; }
                if (p.logical_slot != 0xFFFFFFFFu) { set_error(err, "em_loader: v6: padding physical entry logical_slot != sentinel"); return false; }
            } else {
                if (p.ordinal >= d.logical_count) { set_error(err, "em_loader: v6: real physical entry ordinal >= domain logical_count"); return false; }
                if (d.logical_slots.size() != d.logical_count || d.logical_slots[p.ordinal] != p.logical_slot) { set_error(err, "em_loader: v6: real physical entry logical_slot != domain logical_slots[ordinal]"); return false; }
            }
        }
        for (uint32_t s = 0; s < m.physical_slot_count; ++s) { if (!ps_seen[s]) { set_error(err, "em_loader: v6: physical slot not covered by any domain"); return false; } }
        // R10 (F29/F69/F182 b): each domain carries exactly padding_count
        // padding entries (none when padding_count == 0), so its real entries
        // fill exactly logical_count physical slots. A padding entry where the
        // domain declares none would publish the padding stub in place of a
        // function slot the plan says is real.
        {
            std::vector<uint32_t> pad_in_domain(m.domains.size(), 0);
            for (const auto& p : m.physical_entries)
                if (p.is_padding) ++pad_in_domain[slot_domain[p.physical_slot]];
            for (uint32_t di = 0; di < m.domains.size(); ++di) {
                if (pad_in_domain[di] != m.domains[di].padding_count) {
                    set_error(err, "em_loader: v6: domain " + std::to_string(di) + " has " +
                                   std::to_string(pad_in_domain[di]) + " padding physical entries, declares " +
                                   std::to_string(m.domains[di].padding_count));
                    return false;
                }
            }
        }
        // Every function record names a LOGICAL slot. parse_file only bounded
        // it by MAX_SLOTS, but the V6 dispatch/signature storage is sized by
        // physical_slot_count, so an unchecked slot_index indexes past it
        // (heap OOB write in signatures_by_slot). Require each function's slot
        // to be < logical_slot_count (<= physical_slot_count) AND to have a
        // real (non-padding) physical placement.
        {
            std::vector<bool> ls_placed(m.logical_slot_count, false);
            for (const auto& p : m.physical_entries) {
                if (p.is_padding || p.logical_slot >= m.logical_slot_count) continue;
                if (ls_placed[p.logical_slot]) { set_error(err, "em_loader: v6: logical slot " + std::to_string(p.logical_slot) + " has more than one physical placement"); return false; }
                ls_placed[p.logical_slot] = true;
            }
            for (const auto& pf : parsed.functions) {
                if (pf.slot_index >= m.logical_slot_count || !ls_placed[pf.slot_index]) {
                    set_error(err, "em_loader: v6: function \"" + pf.name + "\" slot " + std::to_string(pf.slot_index) +
                                   " is out of the logical slot range or has no real physical placement");
                    return false;
                }
            }
        }
        uint32_t keyed_domains = 0;
        for (const auto& d : m.domains) if (d.padding_count > 0) ++keyed_domains;
        if (m.padding_descriptors.size() != keyed_domains) { set_error(err, "em_loader: v6: padding descriptor count != keyed domain count"); return false; }
        if (m.dispatch_mode == EM_V6_DISPATCH_IDENTITY && !m.padding_descriptors.empty()) { set_error(err, "em_loader: v6: identity mode must have no padding descriptors"); return false; }
        for (const auto& pd : m.padding_descriptors) {
            if (pd.domain_index >= m.domains.size()) { set_error(err, "em_loader: v6: padding descriptor domain_index out of range"); return false; }
            const auto& d = m.domains[pd.domain_index];
            if (pd.abi_fingerprint != d.abi_fingerprint || pd.visibility != d.visibility || pd.calling_mode != d.calling_mode || pd.dispatch_domain != d.dispatch_domain) { set_error(err, "em_loader: v6: padding descriptor ABI/visibility/mode/domain mismatch"); return false; }
            if (pd.ordinal != d.padding_ordinal) { set_error(err, "em_loader: v6: padding descriptor ordinal != domain padding_ordinal"); return false; }
            if (pd.physical_slot >= m.physical_slot_count || slot_domain[pd.physical_slot] != pd.domain_index) { set_error(err, "em_loader: v6: padding descriptor physical slot out of range or not in its domain"); return false; }
            const uint32_t pei = entry_at_slot[pd.physical_slot];
            if (pei == UINT32_MAX) { set_error(err, "em_loader: v6: padding descriptor physical slot has no physical entry"); return false; }
            if (!m.physical_entries[pei].is_padding) { set_error(err, "em_loader: v6: padding descriptor points at a non-padding physical entry"); return false; }
        }
    }

    // F2 (docs/spec/SPEC_AUDIT_2026-07-10.md F2): verify the .em CONTENT
    // authentication BEFORE any executable page is allocated. This is the
    // load-bearing security fix — a maliciously-modified `.em` is rejected
    // here, not executed. parse_file already cross-checked the v4 payload
    // length against the name-directory end; here we do the cryptographic
    // verify against the host's trusted keyring and the dev/signed-only policy.
    // In signed-only mode signed_only_precheck already authenticated the raw
    // bytes BEFORE parse_file (F141); this post-parse check is kept as a
    // backstop (it also re-binds the verified range to the parsed payload_end).
    if (parsed.version == EM_VERSION || parsed.has_signature_block) {
        // Signed module (mandatory v4, or optional EMSG on v5/v6). Requires a
        // verification key.
        if (!need_sig) {
            set_error(err, "em_loader: signature: v" + std::to_string(parsed.version) +
                           " module requires a verification key; host provided none (dev mode cannot run signed code unverified)");
            return false;
        }
        const ed25519::PubKey* trusted = match_trusted_key(parsed.pubkey_id, verify, required_pk, err);
        if (!trusted) return false;
        // Verify the Ed25519 signature over the content bytes (0 .. payload_len).
        // `file` holds the full file; the signed payload is the leading
        // `sig_payload_len` bytes (header -> name directory / optional EMDB),
        // which parse_file cross-checked against the parser position.
        if (!ed25519::verify(parsed.signature, file.data(), parsed.sig_payload_len, *trusted)) {
            set_error(err, "em_loader: signature: Ed25519 verification FAILED (module content does not match its signature; possible tampering)");
            return false;
        }
    } else {
        // Unsigned module (v1/v2/v3 or unsigned v5/v6). In signed-only /
        // required_pubkey mode the host mandated signed modules, so reject
        // (signed_only_precheck already did, before parsing; this is the
        // backstop). In dev mode (no keys) the load policy decides: raw code
        // was asked above, IR here. INVARIANT: no
        // version-specific staging/publish path may be added above this gate.
        if (need_sig) {
            set_error(err, "em_loader: signature: host mandates signed modules; this is an unsigned v" +
                           std::to_string(parsed.version) + " module");
            return false;
        }
        if (!unsigned_ir_ok && (parsed.version == EM_VERSION_V5 || parsed.version == EM_VERSION_V6)) {
            set_error(err, unsigned_ir_rejection_message(parsed.version));
            return false;
        }
    }

#if defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP)
    if (!portable_mode) {
        set_error(err, "em_loader: policy: executable memory unavailable in EMBER_NO_JIT build; "
                       "use load_em_bytes_portable");
        return false;
    }
#endif

    // All structure, all functions, and all relocations are validated above.
    // Only now establish the stable dispatch/globals backing stores and begin
    // executable allocation. They never resize after an address is patched.
    StagedModule staged;
    staged.dispatch.assign(parsed.dispatch_size, nullptr);
    staged.globals = std::move(parsed.globals);
    staged.names = std::move(parsed.names);
    staged.entry_slot = parsed.entry_slot;
    staged.version = parsed.version;
    staged.checked_arith = parsed.checked_arith;
    // RC59 / R8 (K5): a raw-code function that binds the coroutine-yield
    // native is a coroutine body (IR functions are scanned in the re-emit
    // loop below; their native_bindings are still empty here).
    for (const auto& pf : parsed.functions) {
        if (pf.is_ir) continue;
        for (const auto& nb : pf.native_bindings)
            if (nb.name == kCoroYieldNative) { staged.coroutine_body_slots.push_back(pf.slot_index); break; }
        // RX4: a raw lambda body is recognised by its synthetic name only.
        if (synthetic_lambda_name(pf.name)) staged.lambda_body_slots.push_back(pf.slot_index);
    }
    if(parsed.version >= EM_VERSION_V2) {
        staged.signatures_by_slot.resize(parsed.dispatch_size);
        for(const auto& f:parsed.functions) {
            if (f.slot_index >= staged.signatures_by_slot.size()) {
                set_error(err, "em_loader: format: function slot exceeds dispatch size");
                return false;
            }
            staged.signatures_by_slot[f.slot_index]=f.signature;
        }
    }
    if (parsed.version == EM_VERSION_V6 && parsed.present_v6 && parsed.v6) {
        staged.is_v6 = true;
        staged.v6_keyed = (parsed.v6->dispatch_mode == EM_V6_DISPATCH_KEYED);
        staged.v6_dispatch_mode = parsed.v6->dispatch_mode;
        staged.v6_logical_slot_count = parsed.v6->logical_slot_count;
        staged.v6_physical_slot_count = parsed.v6->physical_slot_count;
        auto meta = std::make_shared<EmV6Metadata>();
        meta->strategy_id = parsed.v6->strategy_id;
        meta->strategy_version = parsed.v6->strategy_version;
        meta->dispatch_mode = parsed.v6->dispatch_mode;
        meta->logical_slot_count = parsed.v6->logical_slot_count;
        meta->physical_slot_count = parsed.v6->physical_slot_count;
        meta->capabilities = parsed.v6->capabilities;
        meta->domains = parsed.v6->domains;
        meta->logical_routes = parsed.v6->logical_routes;
        meta->physical_entries = parsed.v6->physical_entries;
        meta->padding_descriptors = parsed.v6->padding_descriptors;
        staged.v6_metadata = std::move(meta);
    }
    staged.pages.reserve(parsed.functions.size());
    std::vector<void*> entries(parsed.functions.size(), nullptr);

    // v5 (Stage B): for IR functions (ir_blob non-empty), deserialize +
    // validate + re-emit to x64 HERE, BEFORE any alloc_executable_rw. This is
    // the v5 SECURITY MODEL: a tampered/malformed v5 .em is REJECTED at IR
    // validation with NO executable page allocated. The re-emitted code/rodata/
    // relocs/native_bindings replace the ParsedFn's empty fields so the
    // existing exec-page loop below handles them uniformly.
    // F67: keyed V6 dispatch record, allocated before re-emit (address-stable).
    std::shared_ptr<RecordBuilderStorage> keyed_rec_storage;
    std::shared_ptr<ModuleDispatchRecord> keyed_rec;
    if (parsed.version == EM_VERSION_V5 || parsed.version == EM_VERSION_V6) {
        // Build the load-time CodeGenCtx for re-emit. The dispatch + globals
        // bases are the staged backing stores (stable — never resize after
        // an address is patched). natives is the host table. script_slots is
        // built from the parsed functions. structs is empty (the passing IR
        // cases — scalar/control-flow/calls — don't need struct layouts; the
        // known-gap cases ship raw-x86 fallback via is_ir=0).
        std::unordered_map<std::string, int> slot_map;
        for (const auto& pf : parsed.functions)
            slot_map[pf.name] = int(pf.slot_index);
        StructLayoutTable loaded_structs;
        // Which dispatch slots will hold a published function. For v5 only the
        // function slots are published (the rest stay nullptr); for v6 every
        // physical slot is published (functions or the padding trap stub) and
        // the publish loop rejects any slot left null.
        //
        // F67: IR call slots (CallScript meta.slot, fn-handle / lambda slot
        // values reaching CallIndirect) are LOGICAL. For v5 and identity V6
        // logical == physical (identity placement is enforced above), so the
        // call space is the dispatch table. For keyed V6 the call space is
        // [0, logical_slot_count) and dispatch[] is the PERMUTED physical
        // table: indexing it with a logical id reaches another function, the
        // caller itself, or the padding stub. Only real function slots are
        // ever "populated" (never padding).
        const bool v6_mod = parsed.version == EM_VERSION_V6 && parsed.present_v6 && parsed.v6;
        const uint32_t call_slot_count = v6_mod ? parsed.v6->logical_slot_count
                                                : uint32_t(staged.dispatch.size());
        std::vector<bool> slot_populated(call_slot_count, false);
        for (const auto& pf : parsed.functions)
            if (pf.slot_index < slot_populated.size()) slot_populated[pf.slot_index] = true;
        // Call-target provenance for CallIndirect: a loaded module's runtime fn
        // handle indexes the dispatch table, so bind the registered-fn
        // allowlist (one bit per function slot) + its range so the emitter's
        // emit_call_target_guard validates the handle instead of calling
        // through dispatch[handle] unchecked. The bitset is owned by the
        // LoadedModule (its heap buffer is stable across the move into `out`).
        // It is over LOGICAL slots (the handle space), sized to the call space.
        staged.fn_allowlist = build_fn_allowlist(slot_map, int(call_slot_count));
        CodeGenCtx ictx;
        ictx.dispatch_base = reinterpret_cast<int64_t>(staged.dispatch.data());
        ictx.globals_base  = reinterpret_cast<int64_t>(staged.globals.data());
        ictx.natives = natives;
        ictx.script_slots = &slot_map;
        ictx.structs = &loaded_structs;
        ictx.enable_ir_backend = true;  // emit_x64 is the IR-path emitter
        // Never strip serialized budget/depth guard instructions while
        // re-emitting v5 IR. safe_defaults() only turns the guard EMISSION on;
        // the guards are live only when the host also supplies runtime guard
        // storage via EmLoadPolicy::context_reg_guards (+ trap_stub), which
        // makes the re-emitted code meter budget/depth through the context
        // register (r14 / x19) — the host must then enter loaded code through
        // the ember_call_* thunks with a live context_t and checkpoint. In
        // that mode the IR's own guard ops are normalized first
        // (canonicalize_guards), so a blob that omits them is still metered.
        // Without guard storage the checks are no-ops (F124).
        ictx.safe_defaults();
        if (context_guards) {
            ictx.use_context_reg = true;
            ictx.trap_stub = load_policy ? load_policy->trap_stub : nullptr;
            if (parsed.debug_info) {
                ictx.debug_trap_locs = true;
                ictx.debug_source_map = parsed.debug_info->smap;
            }
        }
        if (call_slot_count != 0 && !staged.fn_allowlist.empty()) {
            ictx.fn_allowlist_base = reinterpret_cast<int64_t>(staged.fn_allowlist.data());
            ictx.fn_slot_count = int64_t(call_slot_count);
        }
        // F67 (keyed V6): re-emit same-module calls through the module's keyed
        // dispatch record — ember_resolve_keyed_dispatch(record, logical,
        // route word in r15) — exactly like the JIT keyed path. The record is
        // allocated NOW so its address (baked into the code) is stable; it is
        // filled + validated after the physical slots are published below.
        // Only Win64 x86-64 has keyed same-module call lowering (and keyed
        // re-entry thunks); on every other target (AArch64, SysV x86-64, WASM)
        // a keyed module whose IR makes intra-module calls is rejected rather
        // than miscompiled (see EMBER_LOADER_KEYED_CALLS).
        [[maybe_unused]] KeyedDispatchCodegen keyed_cg;  // Win64 x86-64 only
        if (v6_keyed_mode) {
            keyed_rec_storage = std::make_shared<RecordBuilderStorage>();
            keyed_rec = std::make_shared<ModuleDispatchRecord>();
#if EMBER_LOADER_KEYED_CALLS
            keyed_cg.module_record = keyed_rec.get();
            ictx.keyed_dispatch = &keyed_cg;
#endif
        }
        // F174 (K2): top-level slice/lambda globals the IR addresses as pairs;
        // their serialized headers are validated after the loop.
        std::vector<GlobalPairRef> global_pair_refs;

        // X1 redesign (SANDBOX_REVALIDATION_2026-07-12_ROUND2 / EM_FORMAT_RED
        // _TEAM_2026-07-11): build the per-module dispatch-slot counts ONCE
        // before the re-emit loop so every validate_thin_function call can
        // range-check each CallCrossModule's meta.slot against the TARGET
        // module's actual dispatch-table size (not the prior arbitrary 10000
        // ceiling, which accepted slots 1..9999 against a one-slot target ->
        // OOB dispatch read -> wild call). The registry is stable during a load
        // (no registration happens inside the loop), so the snapshot is valid
        // for every function. With no registry the vector stays empty and the
        // validator fails closed on CallCrossModule (registry_size == 0).
        //
        // Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §9.7): use the
        // published LOGICAL slot count (registry->logical_slot_count), not the
        // physical dispatch-slot count. A cross-module caller speaks LOGICAL
        // identity (§2.3, §9.7), so the valid range is [0, logical_count). For
        // an identity module logical == physical (no weakening of the V5 X1
        // check — the bound is identical). For a keyed module logical_count <=
        // physical_count (padding), so the check is STRICTER (correct: the
        // caller's logical slot must be < the target's logical identity range;
        // the keyed strategy then maps it into the physical domain). This does
        // NOT weaken V5 identity checks: an identity target's logical_count ==
        // its dispatch_slot_count, so the accepted slot range is unchanged.
        std::vector<int64_t> cross_module_slot_counts;
        if (registry) {
            cross_module_slot_counts.reserve(registry->count());
            // For an identity target (no published record) logical_slot_count
            // IS its published dispatch_slot_count, so the bound is the real
            // table size; a keyed target's calls resolve through its record.
            for (uint32_t i = 0; i < registry->count(); ++i)
                cross_module_slot_counts.push_back(int64_t(registry->logical_slot_count(i)));
        }

        // Phase 1: deserialize + rebind + validate every IR function (kept in
        // ir_fns, index-parallel to parsed.functions) so call sites can be
        // checked against their callees (R2) before anything is emitted.
        std::vector<ThinFunction> ir_fns(parsed.functions.size());
        ThinModuleFacts module_facts;
        module_facts.native_reads_only = [natives](const std::string& name) {
            if (!natives) return false;
            auto it = natives->find(name);
            if (it == natives->end()) return false;
            // The same two cases in which the lowering hands on a literal itself: the native only reads, or it is the one that makes
            // a `string` of it (sema finds that one by its name).
            return (it->second.slice_readonly && !it->second.slice_written) || name == "string_from_slice";
        };
        for (const auto& pf : parsed.functions)
            if (!pf.is_ir) module_facts.plain_functions.insert(pf.slot_index);      // raw code is trusted as it is
        for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
            ParsedFn& pf = parsed.functions[fi];
            if (!pf.is_ir) continue;  // raw-x86 fallback — skip (re-emit IR only)
            if (parsed.version == EM_VERSION_V6) {
                if (pf.ir_blob.size() < 6) { set_error(err, "em_loader: v6 IR: function \"" + pf.name + "\" blob too short to carry a version"); return false; }
                const uint16_t bv = static_cast<uint16_t>(pf.ir_blob[4]) | static_cast<uint16_t>(pf.ir_blob[5]) << 8;
                if (bv != IR_BLOB_VERSION) { set_error(err, "em_loader: v6 IR: function \"" + pf.name + "\" carries blob version " + std::to_string(bv) + " (V6 requires the current blob version " + std::to_string(IR_BLOB_VERSION) + ")"); return false; }
            }
            ThinFunction& thf = ir_fns[fi];
            const uint8_t* cur = pf.ir_blob.data();
            const uint8_t* end = pf.ir_blob.data() + pf.ir_blob.size();
            std::string derr;
            if (!deserialize_thin_function(cur, end, pf.name,
                                           int32_t(pf.slot_index), thf, &derr)) {
                set_error(err, "em_loader: v5 IR: deserialization failed for \"" +
                               pf.name + "\": " + derr);
                return false;
            }
            if (cur != end) {
                set_error(err, "em_loader: v5 IR: trailing bytes after IR blob for \"" +
                               pf.name + "\"");
                return false;
            }
            // D2: the header's checked-arithmetic bit and the IR must agree. A
            // module that carries IntOverflowCheck guards but whose header says
            // "release" (a cleared bit, a hand-edited file) is refused rather than
            // trapping under a mode the host never accepted.
            if (!parsed.checked_arith) {
                for (const auto& blk : thf.blocks)
                    for (const auto& in : blk.instrs)
                        if (in.op == ThinOp::IntOverflowCheck) {
                            set_error(err, "em_loader: v5 IR: \"" + pf.name + "\" contains "
                                           "IntOverflowCheck but the module header is not marked --debug "
                                           "(checked arithmetic)");
                            return false;
                        }
            }
            // Efficiency: the blob is consumed by deserialize; clear it now to
            // free memory before the re-emit (the blob is never read again).
            pf.ir_blob.clear();
            pf.ir_blob.shrink_to_fit();
            // Native rebind: for every CallNative instr, look up
            // meta.native_name in the host table and set native_fn. An IR
            // module referencing a native the host didn't register is
            // REJECTED — the core v5 security gate (no exec page allocated).
            // Finding B (EM_FORMAT_RED_TEAM 2026-07-11): also enforce
            // PERM_FFI at rebind — a native flagged PERM_FFI is rejected if
            // the loading module's permissions lack the FFI bit. This mirrors
            // the v2-v4 check in parse_file and sema's compile-time gate.
            if (natives) {
                for (auto& blk : thf.blocks) {
                    for (auto& in : blk.instrs) {
                        if (in.op == ThinOp::CallNative && !in.meta.native_name.empty()) {
                            if (is_forbidden_internal_native(in.meta.native_name)) {
                                set_error(err, "em_loader: v5 IR: compiler-internal native \"" +
                                               in.meta.native_name + "\" is not permitted in loaded IR (\"" +
                                               pf.name + "\")");
                                return false;
                            }
                            auto it = natives->find(in.meta.native_name);
                            if (it == natives->end() || !it->second.fn_ptr) {
                                set_error(err, "em_loader: v5 IR: unknown native \"" +
                                               in.meta.native_name + "\" in \"" +
                                               pf.name + "\"");
                                return false;
                            }
                            if (!has_required_perms(module_permissions, it->second.permission)) {
                                set_error(err, "em_loader: v5 IR: native \"" +
                                               in.meta.native_name + "\" in \"" +
                                               pf.name + "\" requires " +
                                               missing_perms_name(module_permissions, it->second.permission) +
                                               " permission (module lacks it)");
                                return false;
                            }
                            // The emitter marshals arguments and stamps the
                            // native binding from the IR's ret_type/arg_types,
                            // so they must match the HOST NativeSig exactly
                            // (the same canonical check parse_file applies to
                            // v2-v4 native bindings). A null type entry is
                            // also rejected (the emitter dereferences it).
                            const NativeSig& ns = it->second;
                            bool sig_ok = in.ret_type != nullptr &&
                                          in.arg_types.size() == ns.params.size() &&
                                          canonical_type_same(ns.ret, *in.ret_type);
                            for (size_t ai = 0; sig_ok && ai < in.arg_types.size(); ++ai)
                                sig_ok = in.arg_types[ai] != nullptr &&
                                         canonical_type_same(ns.params[ai], *in.arg_types[ai]);
                            if (!sig_ok) {
                                set_error(err, "em_loader: v5 IR: signature mismatch for native \"" +
                                               in.meta.native_name + "\" in \"" + pf.name + "\"");
                                return false;
                            }
                            in.native_fn = it->second.fn_ptr;
                        }
                    }
                }
            } else {
                // No host native table provided. An IR function with any
                // CallNative instr is REJECTED — the native_fn would stay
                // null and the generated x64 would call through null. This
                // scan uses thf.blocks (NOT pf.ir_blob, which was cleared
                // above for efficiency) so the guard is NOT dead code.
                bool has_native_call = false;
                for (const auto& blk : thf.blocks)
                    for (const auto& in : blk.instrs)
                        if (in.op == ThinOp::CallNative) { has_native_call = true; break; }
                if (has_native_call) {
                    set_error(err, "em_loader: v5 IR: function \"" + pf.name +
                                   "\" calls a native but host provided no native table");
                    return false;
                }
            }
            // CallScript indexes this module's dispatch table directly
            // (dispatch[meta.slot]). Check it here unconditionally against the
            // REAL table — validate_thin_function treats dispatch_size == 0 as
            // "unknown" and skips the check, so an empty table must not let
            // any CallScript through — and require the target slot to be
            // populated (a v5 slot with no function stays nullptr: a call
            // through it would jump to address 0). The slot is LOGICAL (F67):
            // bounded by the logical slot count for V6, and "populated" means
            // a real function lives there (never a padding slot).
            for (const auto& blk : thf.blocks) {
                for (const auto& in : blk.instrs) {
#if !EMBER_LOADER_KEYED_CALLS
                    if (v6_keyed_mode && (in.op == ThinOp::CallScript || in.op == ThinOp::CallIndirect)) {
                        set_error(err, "em_loader: v6: keyed module function \"" + pf.name +
                                       "\" makes intra-module calls; keyed same-module call "
                                       "dispatch is not supported on this target (rejected rather "
                                       "than indexing the permuted physical table with logical slots)");
                        return false;
                    }
#endif
                    if (in.op != ThinOp::CallScript) continue;
                    if (in.meta.slot < 0 || uint32_t(in.meta.slot) >= call_slot_count ||
                        !slot_populated[uint32_t(in.meta.slot)]) {
                        set_error(err, "em_loader: v5 IR: CallScript in \"" + pf.name +
                                       "\" targets slot " + std::to_string(in.meta.slot) +
                                       " which is out of range or holds no function");
                        return false;
                    }
                }
            }
            // Semantic validation (block id bounds, VReg bounds, block-target
            // bounds, rodata bounds, CallScript/CallCrossModule slot range,
            // Cmp predicate range, CallNative non-empty name, frame plan sanity).
            // Pass dispatch_size and registry_size so CallScript/CallCrossModule
            // slots can be range-checked against the host's tables.
            // F124: normalize the guard ops before validation/emit when the
            // host supplied guard storage (the IR may omit or forge them).
            if (context_guards) canonicalize_guards(thf);
            // F119 / K2: also range-check every globals-relative displacement
            // against the module's real globals block.
            std::string verr;
            if (!validate_thin_function(thf, &verr, call_slot_count,
                                        registry ? registry->count() : 0u,
                                        cross_module_slot_counts.data(),
                                        /*skip_cross_module_range=*/false,
                                        uint64_t(staged.globals.size()))) {
                set_error(err, "em_loader: v5 IR: validation failed for \"" +
                               pf.name + "\": " + verr);
                return false;
            }
            // R6 (K5): bind the recorded signature to the IR. Hosts check
            // signatures_by_slot (filled from pf.signature) before calling an
            // entry; an IR whose real parameters differ (e.g. a slice where
            // the record says `() -> i64`) would read the thunk's registers as
            // a forged {ptr, len}.
            if (!ir_signature_matches(thf, pf.signature, verr)) {
                set_error(err, "em_loader: v5 IR: function \"" + pf.name +
                               "\" does not match its recorded signature: " + verr);
                return false;
            }
            // R1: open/close of try handlers must balance on every path (the
            // handler stack is live once re-emitted with the context register).
            if (!validate_catch_balance(thf, verr)) {
                set_error(err, "em_loader: v5 IR: unbalanced try/catch in \"" + pf.name +
                               "\": " + verr);
                return false;
            }
            // F174 (K2): remember every top-level slice/lambda pair the IR
            // reads or writes as a pair; the serialized headers are checked
            // once all functions are known (before any executable page).
            bool coroutine_body = false;
            for (const auto& blk : thf.blocks) {
                for (const auto& in : blk.instrs) {
                    // RC59 / R8 (K5): `yield` lowers to a CallNative of the
                    // coroutine-yield native; such a function is a coroutine
                    // body and never a host entry (see coroutine_body_slots).
                    if (in.op == ThinOp::CallNative && in.meta.native_name == kCoroYieldNative)
                        coroutine_body = true;
                    // K2 / R5: the elements of a GLOBAL fixed array of slices
                    // (or lambdas) are embedded pair headers holding ABSOLUTE
                    // pointers, which no honest serialized image can carry and
                    // the loader cannot locate to validate. Indexing one would
                    // hand the image's words to the bounds-checked element
                    // access as a {ptr, len}: refuse the module instead.
                    if (in.op == ThinOp::IndexAddr && in.src1 == 0 &&
                        in.meta.base_kind == AbsFixup::GlobalsBase && in.meta.type &&
                        (in.meta.type->is_slice || in.meta.type->is_lambda)) {
                        set_error(err, "em_loader: v5 IR: \"" + pf.name + "\" indexes a global array "
                                       "of slices/lambdas; its element headers are absolute pointers a "
                                       "loaded globals image cannot carry (K2), not supported in loaded IR");
                        return false;
                    }
                    if (in.op != ThinOp::LoadGlobal && in.op != ThinOp::StoreGlobal) continue;
                    const Type* t = in.meta.type;
                    if (!t || !(t->is_slice || t->is_lambda)) continue;
                    GlobalPairRef r;
                    r.addend = in.meta.addend;
                    r.is_slice = t->is_slice;
                    r.elem_size = t->is_slice ? ir_canonical_value_bytes(t->elem.get()) : 0;
                    global_pair_refs.push_back(r);
                }
            }
            // GA-SAFE-07 / D1 / RV10: what the memory check below has to know of every function.
            if (!add_module_facts(thf, module_facts, &verr)) {
                set_error(err, "em_loader: v5 IR: provenance verification failed for \"" + pf.name + "\": " + verr);
                return false;
            }
            if (coroutine_body) staged.coroutine_body_slots.push_back(pf.slot_index);
            // RX4: an IR lambda body (hidden `__env` first param, or the
            // synthetic `__lambda_N` name) dereferences its first argument as
            // the capture environment; it is never a host entry.
            if (ir_lambda_body(thf) || synthetic_lambda_name(pf.name))
                staged.lambda_body_slots.push_back(pf.slot_index);

            // F-struct (blob v4): merge this function's validated struct layouts
            // into the module-wide StructLayoutTable used by load-time re-emit.
            // If two functions define the same struct name, require identical
            // ABI layout (size, alignment, ordered field names/offsets/types).
            for (const auto& tsl : thf.struct_layouts) {
                auto existing = loaded_structs.find(tsl.name);
                if (existing != loaded_structs.end()) {
                    const StructLayout& cur_sl = existing->second;
                    bool same = (cur_sl.size == tsl.size &&
                                 cur_sl.alignment == tsl.alignment &&
                                 cur_sl.field_names.size() == tsl.fields.size());
                    for (size_t i = 0; same && i < tsl.fields.size(); ++i) {
                        const auto& fn = cur_sl.field_names[i];
                        const auto& tf = tsl.fields[i];
                        auto fit = cur_sl.fields.find(fn);
                        same = (fn == tf.name && fit != cur_sl.fields.end() &&
                                fit->second.offset == tf.offset &&
                                fit->second.ty != nullptr && tf.ty != nullptr &&
                                canonical_type_same(*fit->second.ty, *tf.ty));
                    }
                    if (!same) {
                        set_error(err, "em_loader: v5 IR: conflicting struct layout for \"" +
                                       tsl.name + "\" in \"" + pf.name + "\"");
                        return false;
                    }
                    continue;
                }
                StructLayout sl;
                sl.size = tsl.size;
                sl.alignment = tsl.alignment;
                sl.field_names.reserve(tsl.fields.size());
                // Deep-clone field Types into sl.owned_field_types so loaded_structs
                // stays valid after Phase 3 clears ir_fns[fi] per function.
                std::function<std::shared_ptr<Type>(const Type*)> clone_ty =
                    [&](const Type* t) -> std::shared_ptr<Type> {
                        if (!t) return nullptr;
                        auto cp = std::make_shared<Type>(*t);
                        if (t->elem) cp->elem = clone_ty(t->elem.get());
                        return cp;
                    };
                for (const auto& tf : tsl.fields) {
                    auto owned = clone_ty(tf.ty);
                    const Type* ty_ptr = owned.get();
                    sl.owned_field_types.push_back(std::move(owned));
                    sl.field_names.push_back(tf.name);
                    sl.fields[tf.name] = StructFieldLayout{ty_ptr, tf.offset};
                }
                loaded_structs.emplace(tsl.name, std::move(sl));
            }
        }

        // Phase 2 — R2 (XK-IR-CALL-LAYOUT): every CallScript must pass exactly
        // the callee's bound parameter types and expect its return type. The
        // emitters marshal the call from the CALLER's arg list and the callee
        // spills from ITS parameter list, with no runtime check: a mismatch
        // turns integers into a slice {ptr, len}, a slice into a struct
        // pointer, or omits a struct-return destination. The callee of a
        // CallScript is the function at that (logical) slot, already proved
        // populated above; an IR callee's signature is bound to its IR (R6),
        // a raw-x86 callee (allow_raw_x86 only) is trusted at its record.
        {
            std::unordered_map<uint32_t, size_t> fn_at_slot;
            fn_at_slot.reserve(parsed.functions.size());
            for (size_t fi = 0; fi < parsed.functions.size(); ++fi)
                fn_at_slot.emplace(parsed.functions[fi].slot_index, fi);
            for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
                if (!parsed.functions[fi].is_ir) continue;
                for (const auto& blk : ir_fns[fi].blocks) {
                    for (const auto& in : blk.instrs) {
                        if (in.op != ThinOp::CallScript) continue;
                        auto it = fn_at_slot.find(uint32_t(in.meta.slot));
                        if (it == fn_at_slot.end()) {
                            set_error(err, "em_loader: v5 IR: CallScript in \"" + parsed.functions[fi].name +
                                           "\" targets slot " + std::to_string(in.meta.slot) + " which holds no function");
                            return false;
                        }
                        const ParsedFn& callee = parsed.functions[it->second];
                        const bool ret_struct = callee.is_ir ? ir_fns[it->second].frame.returns_struct_by_ptr
                                                             : ir_by_value_struct(callee.signature.ret);
                        std::string why;
                        if (!call_site_matches(in, callee.signature, ret_struct, why)) {
                            set_error(err, "em_loader: v5 IR: call from \"" + parsed.functions[fi].name +
                                           "\" to \"" + callee.name + "\" does not match the callee's signature: " + why);
                            return false;
                        }
                    }
                }
            }
        }

        // GA-SAFE-07 / D1 / RV10: every memory access of every IR function is
        // shown to stay inside what the function may touch. Needs the whole
        // module (the slice globals) and the call sites checked above: a
        // function takes its parameters for good because every caller had to
        // prove what it passes.
        for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
            if (!parsed.functions[fi].is_ir) continue;
            std::string why;
            if (!verify_thin_ir_memory(ir_fns[fi], module_facts, &why, uint64_t(staged.globals.size()))) {
                set_error(err, "em_loader: v5 IR: provenance verification failed for \"" +
                               parsed.functions[fi].name + "\": " + why);
                return false;
            }
        }

        // Phase 2b -- R2 / CX-20 / B-L9 (CallIndirect): an indirect call's
        // target is a runtime handle, so its callee cannot be checked
        // statically, and the emitters have no runtime signature check (only
        // the interpreter does). Each distinct CallIndirect signature class
        // gets its own call-target allowlist bitmap: a slot is allowed only
        // when its function is compatible with THAT call site -- the exact
        // signature, or both caller and callee in the K1 bare-fn scalar class.
        // Lambda bodies are never allowed. Each CallIndirect instruction gets
        // its own site-class bitmap address baked into its emitted guard, so a
        // function with multiple indirect call sites of different signatures
        // validates each site against its own class (rather than ANDing all
        // sites in the function together).
        if (call_slot_count != 0) {
            struct TargetClass { const EmSignature* sig; bool ret_struct; bool scalar; std::vector<uint32_t> slots; };
            std::vector<TargetClass> tclasses;
            std::unordered_map<std::string, uint32_t> tclass_of;
            uint64_t unique_keys = 0;
            for (size_t fj = 0; fj < parsed.functions.size(); ++fj) {
                const ParsedFn& tgt = parsed.functions[fj];
                if (tgt.slot_index >= call_slot_count) continue;
                if (tgt.is_ir && ir_lambda_body(ir_fns[fj])) continue;
                const bool ret_struct = tgt.is_ir ? ir_fns[fj].frame.returns_struct_by_ptr
                                                  : ir_by_value_struct(tgt.signature.ret);
                std::string key;
                if (!target_class_key(tgt.signature, ret_struct, key)) {
                    key.assign("U"); key_u64(key, unique_keys++);
                }
                auto ins = tclass_of.emplace(std::move(key), uint32_t(tclasses.size()));
                if (ins.second)
                    tclasses.push_back({&tgt.signature, ret_struct,
                                        sig_scalar_safe(tgt.signature, ret_struct), {}});
                tclasses[ins.first->second].slots.push_back(tgt.slot_index);
            }
            struct SiteClass { const ThinInstr* rep; bool scalar; };
            std::vector<SiteClass> sclasses;
            std::unordered_map<std::string, uint32_t> sclass_of;
            struct SiteRef { ThinInstr* instr; uint32_t sc; size_t fi; };
            std::vector<SiteRef> site_refs;
            for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
                if (!parsed.functions[fi].is_ir) continue;
                for (auto& blk : ir_fns[fi].blocks)
                    for (auto& in : blk.instrs) {
                        if (in.op != ThinOp::CallIndirect) continue;
                        std::string key;
                        if (!site_class_key(in, key)) { key.assign("U"); key_u64(key, unique_keys++); }
                        auto ins = sclass_of.emplace(std::move(key), uint32_t(sclasses.size()));
                        if (ins.second) sclasses.push_back({&in, site_scalar_safe(in)});
                        site_refs.push_back({&in, ins.first->second, fi});
                    }
            }
            const uint64_t nT = tclasses.size();
            const uint64_t bm_bytes = (uint64_t(call_slot_count) + 7) / 8;
            if (uint64_t(sclasses.size()) * nT > kIndirectAllowlistVerdictBudget ||
                uint64_t(sclasses.size()) * bm_bytes > kIndirectAllowlistByteBudget) {
                set_error(err, "em_loader: v5 IR: too many distinct indirect-call signatures (" +
                               std::to_string(sclasses.size()) + " call-site classes x " +
                               std::to_string(nT) + " target classes exceeds the CallIndirect "
                               "allowlist budget)");
                return false;
            }
            staged.indirect_allowlists.reserve(sclasses.size());
            for (uint32_t sc = 0; sc < uint32_t(sclasses.size()); ++sc) {
                std::vector<uint8_t> bm(size_t(bm_bytes), 0);
                for (uint32_t tc = 0; tc < uint32_t(nT); ++tc) {
                    const TargetClass& T = tclasses[tc];
                    const bool ok =
                        call_site_matches_impl(*sclasses[sc].rep, *T.sig, T.ret_struct, nullptr) ||
                        (T.scalar && sclasses[sc].scalar);
                    if (ok)
                        for (uint32_t slot : T.slots) bm[slot / 8] |= uint8_t(1u << (slot % 8));
                }
                staged.indirect_allowlists.push_back(std::move(bm));
            }
            // staged.indirect_allowlists no longer changes, so each bitmap's
            // data() address is final and stable across swap into LoadedModule.
            for (const SiteRef& sr : site_refs) {
                sr.instr->call_allowlist_base =
                    reinterpret_cast<int64_t>(staged.indirect_allowlists[sr.sc].data());
            }
#ifdef EMBER_ALLOWLIST_DIFFCHECK
            for (const SiteRef& sr : site_refs) {
                std::vector<uint8_t> ref(size_t(bm_bytes), 0);
                for (size_t fj = 0; fj < parsed.functions.size(); ++fj) {
                    const ParsedFn& tgt = parsed.functions[fj];
                    if (tgt.slot_index >= call_slot_count) continue;
                    if (tgt.is_ir && ir_lambda_body(ir_fns[fj])) continue;
                    const bool rs = tgt.is_ir ? ir_fns[fj].frame.returns_struct_by_ptr
                                              : ir_by_value_struct(tgt.signature.ret);
                    const bool ts = sig_scalar_safe(tgt.signature, rs);
                    std::string ignored;
                    if (call_site_matches(*sr.instr, tgt.signature, rs, ignored) ||
                        (ts && site_scalar_safe(*sr.instr))) {
                        ref[tgt.slot_index / 8] |= uint8_t(1u << (tgt.slot_index % 8));
                    }
                }
                if (ref != staged.indirect_allowlists[sr.sc]) {
                    std::fprintf(stderr, "allowlist-diffcheck: MISMATCH in \"%s\"\n",
                                 parsed.functions[sr.fi].name.c_str());
                    std::abort();
                }
            }
            std::fprintf(stderr, "allowlist-diffcheck: OK checked_sites=%zu site_classes=%zu "
                         "target_classes=%zu bitmaps=%zu\n", site_refs.size(), sclasses.size(),
                         tclasses.size(), staged.indirect_allowlists.size());
#endif
        }

        // Phase 3 (portable interpreter path, GA-IOS-04): commit validated
        // ThinFunctions directly without calling JIT emitters or
        // alloc_executable / seal_executable.
        if (portable_mode) {
            if (!validate_global_pair_headers(staged.globals, global_pair_refs, err)) return false;
            LoadedPortableModule p;
            p.functions = std::move(ir_fns);
            p.dispatch.assign(parsed.dispatch_size, nullptr);
            for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
                p.dispatch[parsed.functions[fi].slot_index] = &p.functions[fi];
            }
            p.globals = std::move(staged.globals);
            p.name_table = std::move(staged.names);
            p.signatures_by_slot = std::move(staged.signatures_by_slot);
            p.structs = std::move(loaded_structs);
            p.slot_map = std::move(slot_map);
            p.fn_allowlist = std::move(staged.fn_allowlist);
            p.indirect_allowlists = std::move(staged.indirect_allowlists);
            p.coroutine_body_slots = std::move(staged.coroutine_body_slots);
            p.lambda_body_slots = std::move(staged.lambda_body_slots);
            std::sort(p.coroutine_body_slots.begin(), p.coroutine_body_slots.end());
            p.coroutine_body_slots.erase(std::unique(p.coroutine_body_slots.begin(),
                                                     p.coroutine_body_slots.end()),
                                         p.coroutine_body_slots.end());
            std::sort(p.lambda_body_slots.begin(), p.lambda_body_slots.end());
            p.lambda_body_slots.erase(std::unique(p.lambda_body_slots.begin(),
                                                  p.lambda_body_slots.end()),
                                      p.lambda_body_slots.end());
            p.debug_info = std::move(parsed.debug_info);
            p.entry_slot = staged.entry_slot;
            p.format_version = staged.version;
            p.portable_ir = parsed.portable_ir;
            p.checked_arith = staged.checked_arith;
            p.is_v6 = staged.is_v6;
            p.v6_keyed = staged.v6_keyed;
            p.v6_dispatch_mode = staged.v6_dispatch_mode;
            p.v6_logical_slot_count = staged.v6_logical_slot_count;
            p.v6_physical_slot_count = staged.v6_physical_slot_count;
            p.v6_metadata = std::move(staged.v6_metadata);
            *portable_out = std::move(p);
            return true;
        }

        // Phase 3: re-emit. Each CallIndirect carries its per-site-class
        // allowlist bitmap address in call_allowlist_base; ictx.fn_allowlist_base
        // remains the module-wide allowlist for CallTargetGuard.
        for (size_t fi = 0; fi < parsed.functions.size(); ++fi) {
            ParsedFn& pf = parsed.functions[fi];
            if (!pf.is_ir) continue;
            const ThinFunction& thf = ir_fns[fi];
            // Re-emit the deserialized IR to native code. ARM64 uses emit_arm64
            // (plan_MACOS_ARM64.md Phase 7); x86 uses emit_x64.
#if defined(__aarch64__) || defined(_M_ARM64)
            CompiledFn cf = emit_arm64(thf, ictx);
#else
            CompiledFn cf = emit_x64(thf, ictx);
#endif
            if (cf.bytes.empty()) {
                set_error(err, "em_loader: v5 IR: re-emit produced empty code for \"" +
                               pf.name + "\"");
                return false;
            }
            // Replace the ParsedFn's fields with the re-emitted code so the
            // existing exec-page loop handles it uniformly.
            pf.code = std::move(cf.bytes);
            pf.rodata = std::move(cf.rodata);
            pf.relocs.clear();
            pf.relocs.reserve(cf.abs_fixups.size());
            for (const auto& af : cf.abs_fixups) {
                EmReloc r;
                r.offset = af.code_offset;
                r.kind = static_cast<uint8_t>(af.kind);
                r.addend = af.addend;
                pf.relocs.push_back(r);
            }
            pf.native_bindings.clear();
            pf.native_bindings.reserve(cf.native_fixups.size());
            for (const auto& nf : cf.native_fixups) {
                EmNativeBinding b;
                b.offset = nf.code_offset;
                b.name = nf.name;
                b.signature.ret = nf.ret;
                b.signature.params = nf.params;
                pf.native_bindings.push_back(std::move(b));
            }
            pf.debug_locs = std::move(cf.debug_locs);
            // pf.ir_blob was already cleared after deserialize (efficiency);
            // no second clear needed. The IR itself is no longer needed either.
            ir_fns[fi] = ThinFunction();
        }
        // F174 (K2 loader side): every top-level slice header the IR
        // addresses must name a backing region inside the block (or be the
        // empty slice) and must not overlap any pair header; lambda env words
        // must be null. Runs before any executable allocation.
        //
        // RESIDUAL (not closed here): slice/lambda words EMBEDDED in a global
        // aggregate are read as two plain i64 words (K2) and cannot be told
        // apart from integer data without a serialized globals layout; honest
        // images keep them zero. Closing that needs the planned IR provenance
        // check (an IndexAddr / StoreAddr / LoadFrame base must come from a
        // slice/pointer value, not from integer globals) — FINAL_EM_REDTEAM §8.
        if (!validate_global_pair_headers(staged.globals, global_pair_refs, err)) return false;
    }

    // Attach serialized debug location tables to raw-code functions (IR
    // functions already received fresh relocated tables during re-emit above).
    if (parsed.debug_info) {
        std::unordered_map<uint32_t, const EmFnDebugLocs*> dbg_by_slot;
        dbg_by_slot.reserve(parsed.debug_info->fns.size());
        for (const auto& tbl : parsed.debug_info->fns)
            dbg_by_slot.emplace(tbl.slot_index, &tbl);
        for (auto& f : parsed.functions) {
            if (f.is_ir) continue;
            auto it = dbg_by_slot.find(f.slot_index);
            if (it == dbg_by_slot.end()) continue;
            const EmFnDebugLocs& src = *it->second;
            if (!src.entries.empty() && src.entries.back().off > f.code.size()) {
                set_error(err, "em_loader: debug: loc offset out of range for \"" + f.name + "\"");
                return false;
            }
            auto tbl = std::make_shared<FnDebugLocs>();
            tbl->fn = f.name;
            tbl->smap = parsed.debug_info->smap;
            tbl->entries.reserve(src.entries.size());
            for (const auto& e : src.entries) tbl->entries.push_back({e.off, e.line, e.col});
            f.debug_locs = std::move(tbl);
        }
    }

    for (size_t i = 0; i < parsed.functions.size(); ++i) {
        const ParsedFn& f = parsed.functions[i];
        uint64_t combined_size = 0;
        if (!checked_add(f.code.size(), f.rodata.size(), combined_size)) {
            set_error(err, "em_loader: format: combined function size overflow");
            return false;
        }
        std::vector<uint8_t> combined;
        combined.reserve(static_cast<size_t>(combined_size));
        combined.insert(combined.end(), f.code.begin(), f.code.end());
        combined.insert(combined.end(), f.rodata.begin(), f.rodata.end());

        void* page = alloc_executable_rw(combined); // RW, never RWX
        if (!page) {
            set_error(err, "em_loader: allocation: executable page allocation failed");
            return false;
        }
        staged.pages.push_back(page);
        uint8_t* bytes = static_cast<uint8_t*>(page);
        for (const EmReloc& r : f.relocs) {
            uint64_t address = 0;
            switch (r.kind) {
                case EmReloc::DispatchTableBase:
                    address = reinterpret_cast<uintptr_t>(staged.dispatch.data());
                    break;
                case EmReloc::GlobalsBase:
                    address = reinterpret_cast<uintptr_t>(staged.globals.data());
                    break;
                case EmReloc::ModuleRegistryBase:
                    address = reinterpret_cast<uintptr_t>(registry->base());
                    break;
                case EmReloc::FunctionRodataBase:
                    address = reinterpret_cast<uintptr_t>(bytes + f.code.size() + r.addend);
                    break;
                default: // validated before allocation
                    set_error(err, "em_loader: internal: unvalidated relocation kind");
                    return false;
            }
            write_u64_le(bytes + r.offset, address);
        }
        for(const auto& b:f.native_bindings) {
            const auto it=natives->find(b.name); // validated before allocation
            write_u64_le(bytes+b.offset,reinterpret_cast<uintptr_t>(it->second.fn_ptr));
        }
        if (!seal_executable(page, static_cast<size_t>(combined_size))) {
            set_error(err, "em_loader: allocation: executable page sealing failed");
            return false;
        }
        if (f.debug_locs) debug_locs_register(page, f.code.size(), f.debug_locs);
        entries[i] = page;
    }

    // Publish only after every page is patched and RX-sealed.
    //
    // v6 (Red 9, §11.4 step 7-11): for a V6 module the dispatch storage is the
    // PHYSICAL topology. Each function is published at its PHYSICAL slot
    // (derived from the V6 metadata's physical_entries). Padding physical
    // slots are filled with the ABI-compatible padding-trap stub
    // (ember_keyed_padding_trap) so a wrong route word that lands on a padding
    // ordinal is memory-safe and fires the recoverable keyed-padding trap. The
    // loader loads the serialized physical topology AS-IS and NEVER derives a
    // local runtime key to reorder it (§11.4). For an identity V6 module
    // physical == logical. For a non-V6 module the legacy logical publish is
    // unchanged.
    if (parsed.version == EM_VERSION_V6 && parsed.present_v6 && parsed.v6) {
        const ParsedV6Meta& m = *parsed.v6;
        std::unordered_map<uint32_t, uint32_t> logical_to_physical;
        logical_to_physical.reserve(parsed.functions.size());
        for (const auto& pe : m.physical_entries) { if (!pe.is_padding) logical_to_physical[pe.logical_slot] = pe.physical_slot; }
        // Attach serialized debug location tables to raw-code functions (IR
    // functions already received fresh relocated tables during re-emit above).
    if (parsed.debug_info) {
        std::unordered_map<uint32_t, const EmFnDebugLocs*> dbg_by_slot;
        dbg_by_slot.reserve(parsed.debug_info->fns.size());
        for (const auto& tbl : parsed.debug_info->fns)
            dbg_by_slot.emplace(tbl.slot_index, &tbl);
        for (auto& f : parsed.functions) {
            if (f.is_ir) continue;
            auto it = dbg_by_slot.find(f.slot_index);
            if (it == dbg_by_slot.end()) continue;
            const EmFnDebugLocs& src = *it->second;
            if (!src.entries.empty() && src.entries.back().off > f.code.size()) {
                set_error(err, "em_loader: debug: loc offset out of range for \"" + f.name + "\"");
                return false;
            }
            auto tbl = std::make_shared<FnDebugLocs>();
            tbl->fn = f.name;
            tbl->smap = parsed.debug_info->smap;
            tbl->entries.reserve(src.entries.size());
            for (const auto& e : src.entries) tbl->entries.push_back({e.off, e.line, e.col});
            f.debug_locs = std::move(tbl);
        }
    }

    for (size_t i = 0; i < parsed.functions.size(); ++i) {
            auto it = logical_to_physical.find(parsed.functions[i].slot_index);
            if (it == logical_to_physical.end()) { set_error(err, "em_loader: v6: function \"" + parsed.functions[i].name + "\" has no physical placement"); return false; }
            uint32_t phys = it->second;
            if (phys >= staged.dispatch.size()) { set_error(err, "em_loader: v6: physical slot out of range"); return false; }
            staged.dispatch[phys] = entries[i];
        }
        // Padding exists only in keyed mode (identity modules with a padding
        // entry were rejected above); never install the stub otherwise.
        const void* pad_stub = ember_keyed_padding_trap_target();
        for (const auto& pe : m.physical_entries) {
            if (!pe.is_padding || m.dispatch_mode != EM_V6_DISPATCH_KEYED) continue;
            if (pe.physical_slot >= staged.dispatch.size()) { set_error(err, "em_loader: v6: padding physical slot out of range"); return false; }
            staged.dispatch[pe.physical_slot] = const_cast<void*>(pad_stub);
        }
        for (size_t s = 0; s < staged.dispatch.size(); ++s) {
            if (!staged.dispatch[s]) { set_error(err, "em_loader: v6: physical slot " + std::to_string(s) + " is null/unfinalized (no publication)"); return false; }
        }
        if (m.dispatch_mode == EM_V6_DISPATCH_KEYED) {
            // F67: fill the record whose address the re-emitted code already
            // baked (allocated before the re-emit loop). Until this point the
            // record is empty and the resolver fails closed (null -> trap).
            auto rec_st = keyed_rec_storage ? keyed_rec_storage : std::make_shared<RecordBuilderStorage>();
            auto rec = keyed_rec ? keyed_rec : std::make_shared<ModuleDispatchRecord>();
            auto build_res = build_module_dispatch_record(*rec_st, v6_metadata_as_plan(m),
                [&](uint32_t physical_slot) -> void* { if (physical_slot >= staged.dispatch.size()) return nullptr; return staged.dispatch[physical_slot]; });
            if (!build_res) { set_error(err, "em_loader: v6: build_module_dispatch_record failed: " + (build_res.error.has_value() ? build_res.error->message : std::string("(no diag)"))); return false; }
            *rec = *build_res.value;
            auto vs = validate_dispatch_record(*rec);
            if (!vs) { set_error(err, "em_loader: v6: validate_dispatch_record failed: " + (vs.error.has_value() ? vs.error->message : std::string("(no diag)"))); return false; }
            staged.v6_record_storage = std::move(rec_st);
            staged.v6_record = std::move(rec);
        }
    } else {
        for (size_t i = 0; i < parsed.functions.size(); ++i)
            staged.dispatch[parsed.functions[i].slot_index] = entries[i];
    }
    // RC59: sorted + unique so LoadedModule::is_coroutine_body can search it.
    std::sort(staged.coroutine_body_slots.begin(), staged.coroutine_body_slots.end());
    staged.coroutine_body_slots.erase(std::unique(staged.coroutine_body_slots.begin(),
                                                  staged.coroutine_body_slots.end()),
                                      staged.coroutine_body_slots.end());
    // RX4: same for LoadedModule::is_lambda_body.
    std::sort(staged.lambda_body_slots.begin(), staged.lambda_body_slots.end());
    staged.lambda_body_slots.erase(std::unique(staged.lambda_body_slots.begin(),
                                               staged.lambda_body_slots.end()),
                                   staged.lambda_body_slots.end());
    staged.commit(out);
    return true;
}

} // namespace

// ---- internal: file-path entry (reads the file, then delegates to the
// byte-buffer impl above) ----
bool load_em_file_impl(const char* path, LoadedModule& out, std::string* err,
                       ModuleRegistry* registry,
                       const std::unordered_map<std::string, NativeSig>* natives,
                       const EmVerifyPolicy* verify,
                       const EmLoadPolicy* load_policy,
                       const EmV6HostCaps* v6_caps,
                       LoadedPortableModule* portable_out = nullptr) {
    if (!path) {
        set_error(err, "em_loader: argument: null path");
        return false;
    }

    std::ifstream ifs(path, std::ios::binary | std::ios::in | std::ios::ate);
    if (!ifs) {
        set_error(err, std::string("em_loader: io: could not open input file: ") + path);
        return false;
    }
    const std::streampos end = ifs.tellg();
    if (end < 0) {
        set_error(err, "em_loader: io: could not determine file length");
        return false;
    }
    const uint64_t file_size = static_cast<uint64_t>(end);
    if (file_size < EM_HEADER_SIZE) {
        set_error(err, "em_loader: format: file shorter than header");
        return false;
    }
    if (file_size > MAX_FILE_SIZE) {
        set_error(err, "em_loader: limit: file exceeds MAX_FILE_SIZE");
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    if (!ifs) {
        set_error(err, "em_loader: io: seek failed");
        return false;
    }
    std::vector<uint8_t> file(static_cast<size_t>(file_size));
    if (!ifs.read(reinterpret_cast<char*>(file.data()),
                  static_cast<std::streamsize>(file.size()))) {
        set_error(err, "em_loader: io: short file read");
        return false;
    }
    return load_em_bytes_impl(file, out, err, registry, natives, verify, load_policy, v6_caps, portable_out);
}

LoadedModule::~LoadedModule() {
    for (void* p : pages) free_executable(p);
}

LoadedModule::LoadedModule(LoadedModule&& other) noexcept
    : dispatch(std::move(other.dispatch)), globals(std::move(other.globals)),
      pages(std::move(other.pages)), name_table(std::move(other.name_table)),
      entry_slot(other.entry_slot), format_version(other.format_version),
      signatures_by_slot(std::move(other.signatures_by_slot)),
      is_v6(other.is_v6), v6_keyed(other.v6_keyed),
      v6_dispatch_mode(other.v6_dispatch_mode),
      v6_logical_slot_count(other.v6_logical_slot_count),
      v6_physical_slot_count(other.v6_physical_slot_count),
      v6_metadata(std::move(other.v6_metadata)),
      v6_record_storage(std::move(other.v6_record_storage)),
      v6_record(std::move(other.v6_record)),
      fn_allowlist(std::move(other.fn_allowlist)),
      indirect_allowlists(std::move(other.indirect_allowlists)),
      coroutine_body_slots(std::move(other.coroutine_body_slots)),
      lambda_body_slots(std::move(other.lambda_body_slots)) {
    other.pages.clear();
    other.entry_slot = EM_NO_ENTRY;
    other.is_v6 = false;
    other.v6_keyed = false;
}

LoadedModule& LoadedModule::operator=(LoadedModule&& other) noexcept {
    if (this == &other) return *this;
    for (void* p : pages) free_executable(p);
    dispatch = std::move(other.dispatch);
    globals = std::move(other.globals);
    pages = std::move(other.pages);
    name_table = std::move(other.name_table);
    entry_slot = other.entry_slot;
    format_version = other.format_version;
    signatures_by_slot = std::move(other.signatures_by_slot);
    is_v6 = other.is_v6;
    v6_keyed = other.v6_keyed;
    v6_dispatch_mode = other.v6_dispatch_mode;
    v6_logical_slot_count = other.v6_logical_slot_count;
    v6_physical_slot_count = other.v6_physical_slot_count;
    v6_metadata = std::move(other.v6_metadata);
    v6_record_storage = std::move(other.v6_record_storage);
    v6_record = std::move(other.v6_record);
    fn_allowlist = std::move(other.fn_allowlist);
    indirect_allowlists = std::move(other.indirect_allowlists);
    coroutine_body_slots = std::move(other.coroutine_body_slots);
    lambda_body_slots = std::move(other.lambda_body_slots);
    other.pages.clear();
    other.entry_slot = EM_NO_ENTRY;
    other.is_v6 = false;
    other.v6_keyed = false;
    return *this;
}

bool LoadedModule::is_coroutine_body(uint32_t slot) const {
    return std::binary_search(coroutine_body_slots.begin(), coroutine_body_slots.end(), slot);
}

bool LoadedModule::is_lambda_body(uint32_t slot) const {
    return std::binary_search(lambda_body_slots.begin(), lambda_body_slots.end(), slot);
}

bool LoadedModule::is_host_entry_refused(uint32_t slot) const {
    return is_coroutine_body(slot) || is_lambda_body(slot);
}

void* LoadedModule::entry_by_name(const char* name) const {
    if (!name) return nullptr;
    if (is_v6 && v6_keyed) return nullptr;  // §11.5: no raw logical indexing for keyed V6
    for (const auto& item : name_table) {
        if (item.first == name) {
            // RC59 (K5) / RX4: a coroutine or lambda body is never a host entry.
            if (is_host_entry_refused(item.second)) return nullptr;
            return item.second < dispatch.size() ? dispatch[item.second] : nullptr;
        }
    }
    return nullptr;
}

void* LoadedModule::resolve_entry_by_name(const char* name, uint64_t transient_route_word) const {
    if (!name) return nullptr;
    uint32_t logical_slot = EM_NO_ENTRY;
    for (const auto& item : name_table) { if (item.first == name) { logical_slot = item.second; break; } }
    if (logical_slot == EM_NO_ENTRY) return nullptr;
    if (is_host_entry_refused(logical_slot)) return nullptr;  // RC59 (K5) / RX4
    if (!(is_v6 && v6_keyed))
        return logical_slot < dispatch.size() ? dispatch[logical_slot] : nullptr;
    if (!v6_record) return nullptr;
    return ember_resolve_keyed_dispatch(v6_record.get(), logical_slot, transient_route_word);
}

void* LoadedModule::entry() const {
    if (is_v6 && v6_keyed) return nullptr;  // §11.5: no raw logical indexing for keyed V6
    if (entry_slot == EM_NO_ENTRY || entry_slot >= dispatch.size()) return nullptr;
    if (is_host_entry_refused(entry_slot)) return nullptr;  // RC59 (K5) / RX4: never a host entry
    return dispatch[entry_slot];
}

bool load_em_file(const char* path, LoadedModule& out, std::string* err,
                  ModuleRegistry* registry,
                  const std::unordered_map<std::string, NativeSig>* native_bindings,
                  const EmVerifyPolicy* verify,
                  const EmLoadPolicy* load_policy,
                  const EmV6HostCaps* v6_caps) {
    // Complete public no-throw boundary: malformed input and allocation/library
    // failures are always reported as false plus a categorized error.
    try {
        return load_em_file_impl(path, out, err, registry, native_bindings, verify, load_policy, v6_caps);
    } catch (const std::bad_alloc&) {
        set_error(err, "em_loader: allocation: std::bad_alloc");
    } catch (const std::length_error&) {
        set_error(err, "em_loader: allocation: std::length_error");
    } catch (const std::exception& e) {
        // e.g. an emitter refusing an IR shape it cannot lower at load time
        try { set_error(err, std::string("em_loader: exception: ") + e.what()); }
        catch (...) { set_error(err, "em_loader: exception: std::exception"); }
    } catch (...) {
        set_error(err, "em_loader: exception: unknown failure");
    }
    return false;
}

bool load_em_bytes(const uint8_t* data, size_t len, LoadedModule& out,
                   std::string* err,
                   ModuleRegistry* registry,
                   const std::unordered_map<std::string, NativeSig>* native_bindings,
                   const EmVerifyPolicy* verify,
                   const EmLoadPolicy* load_policy,
                   const EmV6HostCaps* v6_caps) {
    // Complete public no-throw boundary: malformed input and allocation/library
    // failures are always reported as false plus a categorized error.
    try {
        if (!data) {
            set_error(err, "em_loader: argument: null data");
            return false;
        }
        if (len < EM_HEADER_SIZE) {
            set_error(err, "em_loader: format: buffer shorter than header");
            return false;
        }
        if (len > MAX_FILE_SIZE) {
            set_error(err, "em_loader: limit: buffer exceeds MAX_FILE_SIZE");
            return false;
        }
        std::vector<uint8_t> file(data, data + len);
        return load_em_bytes_impl(file, out, err, registry, native_bindings, verify, load_policy, v6_caps);
    } catch (const std::bad_alloc&) {
        set_error(err, "em_loader: allocation: std::bad_alloc");
    } catch (const std::length_error&) {
        set_error(err, "em_loader: allocation: std::length_error");
    } catch (const std::exception& e) {
        // e.g. an emitter refusing an IR shape it cannot lower at load time
        try { set_error(err, std::string("em_loader: exception: ") + e.what()); }
        catch (...) { set_error(err, "em_loader: exception: std::exception"); }
    } catch (...) {
        set_error(err, "em_loader: exception: unknown failure");
    }
    return false;
}

bool LoadedPortableModule::is_coroutine_body(uint32_t slot) const {
    return std::binary_search(coroutine_body_slots.begin(), coroutine_body_slots.end(), slot);
}

bool LoadedPortableModule::is_lambda_body(uint32_t slot) const {
    return std::binary_search(lambda_body_slots.begin(), lambda_body_slots.end(), slot);
}

bool LoadedPortableModule::is_host_entry_refused(uint32_t slot) const {
    return is_coroutine_body(slot) || is_lambda_body(slot);
}

const ThinFunction* LoadedPortableModule::entry_fn_by_name(const char* name) const {
    if (!name) return nullptr;
    if (is_v6 && v6_keyed) return nullptr;
    for (const auto& item : name_table) {
        if (item.first == name) {
            if (is_host_entry_refused(item.second)) return nullptr;
            return item.second < dispatch.size() ? dispatch[item.second] : nullptr;
        }
    }
    return nullptr;
}

const ThinFunction* LoadedPortableModule::entry_fn() const {
    if (is_v6 && v6_keyed) return nullptr;
    if (entry_slot == EM_NO_ENTRY || entry_slot >= dispatch.size()) return nullptr;
    if (is_host_entry_refused(entry_slot)) return nullptr;
    return dispatch[entry_slot];
}

void LoadedPortableModule::fill_interp_ctx(CodeGenCtx& ctx,
                                           const std::unordered_map<std::string, NativeSig>* natives) const {
    ctx.dispatch_base = 0;
    ctx.globals_base = globals.empty() ? 0 : reinterpret_cast<int64_t>(globals.data());
    ctx.natives = natives;
    ctx.script_slots = &slot_map;
    ctx.structs = &structs;
    ctx.enable_ir_backend = true;
    ctx.safe_defaults();
    ctx.fn_allowlist_base = fn_allowlist.empty() ? 0 : reinterpret_cast<int64_t>(fn_allowlist.data());
    ctx.fn_slot_count = int64_t(dispatch.size());
    if (debug_info) {
        ctx.debug_trap_locs = true;
        ctx.debug_source_map = debug_info->smap;
    }
}

bool load_em_bytes_portable(const uint8_t* data, size_t len,
                            LoadedPortableModule& out,
                            std::string* err,
                            ModuleRegistry* registry,
                            const std::unordered_map<std::string, NativeSig>* native_bindings,
                            const EmVerifyPolicy* verify,
                            const EmLoadPolicy* load_policy,
                            const EmV6HostCaps* v6_caps) {
    try {
        if (!data) {
            set_error(err, "em_loader: argument: null data");
            return false;
        }
        if (len < EM_HEADER_SIZE) {
            set_error(err, "em_loader: format: buffer shorter than header");
            return false;
        }
        if (len > MAX_FILE_SIZE) {
            set_error(err, "em_loader: limit: buffer exceeds MAX_FILE_SIZE");
            return false;
        }
        std::vector<uint8_t> file(data, data + len);
        LoadedModule unused_native;
        return load_em_bytes_impl(file, unused_native, err, registry, native_bindings,
                                  verify, load_policy, v6_caps, &out);
    } catch (const std::bad_alloc&) {
        set_error(err, "em_loader: allocation: std::bad_alloc");
    } catch (const std::length_error&) {
        set_error(err, "em_loader: allocation: std::length_error");
    } catch (const std::exception& e) {
        try { set_error(err, std::string("em_loader: exception: ") + e.what()); }
        catch (...) { set_error(err, "em_loader: exception: std::exception"); }
    } catch (...) {
        set_error(err, "em_loader: exception: unknown failure");
    }
    return false;
}

bool load_em_file_portable(const char* path,
                           LoadedPortableModule& out,
                           std::string* err,
                           ModuleRegistry* registry,
                           const std::unordered_map<std::string, NativeSig>* native_bindings,
                           const EmVerifyPolicy* verify,
                           const EmLoadPolicy* load_policy,
                           const EmV6HostCaps* v6_caps) {
    try {
        LoadedModule unused_native;
        return load_em_file_impl(path, unused_native, err, registry, native_bindings,
                                 verify, load_policy, v6_caps, &out);
    } catch (const std::bad_alloc&) {
        set_error(err, "em_loader: allocation: std::bad_alloc");
    } catch (const std::length_error&) {
        set_error(err, "em_loader: allocation: std::length_error");
    } catch (const std::exception& e) {
        try { set_error(err, std::string("em_loader: exception: ") + e.what()); }
        catch (...) { set_error(err, "em_loader: exception: std::exception"); }
    } catch (...) {
        set_error(err, "em_loader: exception: unknown failure");
    }
    return false;
}

} // namespace ember
