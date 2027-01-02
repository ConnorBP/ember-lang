#include "sema.hpp"
#include "context.hpp"
#include "checked_arith.hpp"
#include "num_convert.hpp"
#include "binding_builder.hpp"  // PERM_FFI constant (v0.4 sema gating)
#include "safety.hpp"
#include "lifecycle.hpp"     // host_signature_ok (TS6: annotated host entry shapes)
#include "typed_containers.hpp"
#include "ast_visitor.hpp"
#include "suggest.hpp"       // did-you-mean (GA-DIAG-06)
#include <cassert>
#include <mutex>
#include <climits>
#include <cmath>
#include <array>
#include <cstring>
#include <optional>
#include <unordered_set>
#include <set>
#include <map>
#include <queue>
#include <cstdint>
#include <string>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include "ast_cast.hpp"

namespace ember {

// ---- iterable() hook: host iterable registry (map pre-registered) ----------
namespace {
struct HostIterEntry { HostIterable d; Type tag; };  // tag: unique per-descriptor Var tag
std::mutex& host_iter_mu() { static std::mutex m; return m; }
std::vector<std::unique_ptr<HostIterEntry>>& host_iter_tab() {
    static std::vector<std::unique_ptr<HostIterEntry>> t = [] {
        std::vector<std::unique_ptr<HostIterEntry>> v;
        auto e = std::make_unique<HostIterEntry>();
        e->d = HostIterable{"map_new", "map_length", "map_key_at", Prim::I64};
        e->tag = make_prim(Prim::I64);
        v.push_back(std::move(e));
        return v;
    }();
    return t;
}
const HostIterEntry* host_iter_by_tag(const Type* t) {
    if (!t) return nullptr;
    std::lock_guard<std::mutex> l(host_iter_mu());
    for (auto& e : host_iter_tab()) if (&e->tag == t) return e.get();
    return nullptr;
}
const HostIterEntry* host_iter_by_ctor(const std::string& c) {
    std::lock_guard<std::mutex> l(host_iter_mu());
    for (auto& e : host_iter_tab()) if (e->d.ctor_native == c) return e.get();
    return nullptr;
}
} // namespace

bool register_host_iterable(const HostIterable& d) {
    if (d.ctor_native.empty() || d.len_native.empty() || d.get_native.empty()) return false;
    std::lock_guard<std::mutex> l(host_iter_mu());
    for (auto& e : host_iter_tab()) if (e->d.ctor_native == d.ctor_native) { e->d = d; return true; }
    auto e = std::make_unique<HostIterEntry>();
    e->d = d; e->tag = make_prim(d.elem_prim);
    host_iter_tab().push_back(std::move(e));
    return true;
}
const HostIterable* find_host_iterable_by_ctor(const std::string& c) {
    const HostIterEntry* e = host_iter_by_ctor(c);
    return e ? &e->d : nullptr;
}

namespace {
thread_local int sema_prepass_depth = 0;

// name == "word" without a call into the library: the checks for the builtin words run for every call of the program.
template <size_t N> inline bool is_word(const std::string& s, const char (&w)[N]) { return s.size() == N - 1 && std::memcmp(s.data(), w, N - 1) == 0; }
constexpr int MAX_SEMA_PREPASS_DEPTH = 4000;

// An `else if` chain is stored as nested IfStmts: an arm's else_b holds
// exactly one statement, the next arm's IfStmt (the parser builds the chain
// iteratively, see IfStmt in ast.hpp). Every sema walker follows the chain
// with a loop over these arms instead of recursing once per arm, so a long
// chain costs O(1) recursion depth: under the WASM depth cap (256,
// safety::platform_depth_cap) a 600-arm chain used to be rejected, and
// check_stmt's level cap is not platform-clamped at all. Returns the next
// arm, or nullptr when the else branch is absent or is a plain block.
// Visiting the arms in a loop is equivalent to the recursive walk: the
// wrapping else block declares nothing (its only statement is the IfStmt).
inline IfStmt* else_if_next(IfStmt& is) {
    if (!is.has_else || is.else_b.stmts.size() != 1) return nullptr;
    return ast_as<IfStmt*>(is.else_b.stmts[0].get());
}
inline const IfStmt* else_if_next(const IfStmt& is) {
    if (!is.has_else || is.else_b.stmts.size() != 1) return nullptr;
    return ast_as<const IfStmt*>(is.else_b.stmts[0].get());
}
// Calls arm(cur) for every arm of the chain starting at `is` (cond +
// then_b), then tail(else_b) once for a final plain else block, if any.
template <class IfT, class ArmF, class TailF>
inline void for_each_if_arm(IfT& is, ArmF&& arm, TailF&& tail) {
    for (IfT* cur = &is; cur;) {
        arm(*cur);
        IfT* nx = else_if_next(*cur);
        if (!nx && cur->has_else) tail(cur->else_b);
        cur = nx;
    }
}
}

// Bit-preserving uint64_t -> int64_t conversion (L-§10-3 portability):
// `int64_t(uint64_t(x))` for an out-of-range x is implementation-defined per
// [conv.integral]. memcpy reinterprets the bit pattern with defined behavior
// and is identical on every two's-complement target.
static int64_t bit_cast_i64(uint64_t u) {
    int64_t i;
    std::memcpy(&i, &u, sizeof(i));
    return i;
}

// Per-frame byte budget (red-team V6-DoS mitigation): a single local or the
// running frame total must not exceed this, or a script can declare a huge
// fixed array and exhaust the host stack (the confirmed u8[65536] SIGSEGV).
// Host-configurable later (docs/planning/DESIGN.md v0.4 budgets); a fixed default now.
// 32 KB is generous for real game-logic scripts and well under a guard page.
static constexpr int64_t MAX_FRAME_BYTES = 32 * 1024;
// Max fixed-array length (red-team V6-overflow mitigation): array_len is a
// uint32_t set by the parser with no bound; a field/local like i64[1073741824]
// makes byte_size() overflow int32 and wrap to a 0-byte frame slot. Cap the
// declared length so the product length*elem_size cannot overflow int32.
static constexpr int64_t MAX_ARRAY_LEN = INT32_MAX / 8; // any elem <= 8 bytes

// Frame byte width of a local, mirroring codegen's local_width_bytes so the
// sema-time budget check matches the actual emitted frame layout. Returns
// the byte size of one local slot (16 for a slice, N*elem for a fixed array,
// the struct layout size for a registered struct, 8 for a scalar/handle).
// Used only for the per-local frame-budget check (V6-DoS).
static int64_t frame_byte_width(const Type& t, const StructLayoutTable* structs) {
    if (t.is_gc_ref) return 8;
    if (t.is_slice || t.is_lambda) return 16;
    if (t.array_len > 0) {
        if (int64_t(t.array_len) > MAX_ARRAY_LEN || !t.elem) return INT64_MAX;
        int64_t eb = frame_byte_width(*t.elem, structs);
        if (eb < 0) return -1;
        if (eb == 0 || eb > INT64_MAX / int64_t(t.array_len)) return INT64_MAX;
        return int64_t(t.array_len) * eb;
    }
    if (!t.struct_name.empty()) {
        if (structs) {
            auto it = structs->find(t.struct_name);
            if (it != structs->end()) return int64_t(it->second.size);
        }
        return -1;
    }
    size_t n = t.byte_size();
    return n ? int64_t(n) : 0;
}

// Security audit F111: by-value struct nesting cap for layout computation.
// build/size_of recurse once per nesting level with heavy frames; a generated
// 50k-link chain overflowed the stack. Deeper chains are rejected (the struct
// is left out of the table, so sema reports an invalid layout).
static constexpr size_t MAX_STRUCT_NESTING = 256;

static bool is_valid_enum_backing_prim(Prim p) {
    return p == Prim::I8 || p == Prim::I16 || p == Prim::I32 || p == Prim::I64 ||
           p == Prim::U8 || p == Prim::U16 || p == Prim::U32 || p == Prim::U64;
}

static bool struct_decl_has_c_layout(const StructDecl& sd) {
    for (const auto& a : sd.annotations) {
        if (a.name == "layout" && a.args.size() == 1 && a.args[0] == "c" &&
            (a.arg_is_ident.empty() || a.arg_is_ident[0]))
            return true;
    }
    return false;
}

StructLayoutTable build_struct_layouts(const Program& prog, const StructLayoutTable* host) {
    // F48: when the host's by-value struct table is supplied, script layouts
    // are computed against it (a script field of a host struct type gets the
    // host layout's real size) and the result is the merged table. Without
    // it, a host struct registered later would be sized here as an 8-byte
    // handle; sema re-validates every script layout against the final table
    // and rejects that mismatch.
    StructLayoutTable out;
    if (host) out = *host;
    std::unordered_map<std::string, const StructDecl*> decls;
    std::unordered_map<std::string, const EnumDecl*> payload_decls;
    std::unordered_set<std::string> active;
    for (auto& sd : prog.structs) decls[sd.name] = &sd;
    for (auto& ed : prog.enums) if (ed.is_payload()) payload_decls[ed.name] = &ed;

    std::function<int64_t(const Type&, uint32_t&)> size_align_of;
    std::function<bool(const std::string&)> build_payload_enum = [&](const std::string& name) {
        if (out.count(name)) return true;
        auto ei = payload_decls.find(name);
        if (ei == payload_decls.end() || !active.insert(name).second) return false;
        if (active.size() > size_t(safety::platform_depth_cap(int(MAX_STRUCT_NESTING))) ||
            safety::stack_exhausted()) {
            active.erase(name);
            return false;
        }
        const EnumDecl& ed = *ei->second;
        Prim tag_prim = Prim::I32;
        if (ed.backing_type) {
            if (!ed.backing_type->struct_name.empty() || ed.backing_type->is_slice ||
                ed.backing_type->array_len > 0 || ed.backing_type->is_gc_ref ||
                ed.backing_type->is_fn_handle || ed.backing_type->is_lambda ||
                !is_valid_enum_backing_prim(ed.backing_type->prim)) {
                active.erase(name);
                return false;
            }
            tag_prim = ed.backing_type->prim;
        }
        auto tag_ty = std::make_shared<Type>(make_prim(tag_prim));
        const int64_t tag_sz = int64_t(tag_ty->byte_size());
        if (tag_sz <= 0 || tag_sz > 8) {
            active.erase(name);
            return false;
        }
        StructLayout layout;
        layout.is_payload_enum = true;
        layout.alignment = 1;
        layout.tag_prim = tag_prim;
        layout.tag_size = int32_t(tag_sz);
        layout.payload_off = int32_t(tag_sz);
        int64_t max_payload = 0;
        int64_t tag_val = 0;
        for (const auto& v : ed.variants) {
            PayloadVariantLayout vl;
            vl.name = v.name;
            vl.tag = tag_val++;
            int64_t rel = 0;
            for (const auto& fd : v.fields) {
                if (!fd.ty) { active.erase(name); return false; }
                uint32_t ignored_align = 1;
                int64_t sz = size_align_of(*fd.ty, ignored_align);
                if (sz < 0 || sz > INT32_MAX || rel > INT32_MAX - sz) {
                    active.erase(name);
                    return false;
                }
                vl.fields.push_back(PayloadVariantFieldLayout{fd.name, fd.ty.get(), int32_t(rel)});
                rel += sz;
            }
            vl.payload_size = int32_t(rel);
            if (rel > max_payload) max_payload = rel;
            layout.variants.push_back(std::move(vl));
        }
        if (tag_sz > INT32_MAX - max_payload) {
            active.erase(name);
            return false;
        }
        layout.owned_field_types.push_back(tag_ty);
        layout.fields["__tag"] = StructFieldLayout{tag_ty.get(), 0};
        layout.field_names.push_back("__tag");
        if (max_payload > 0) {
            auto pay_ty = std::make_shared<Type>(
                make_array(std::make_shared<Type>(make_prim(Prim::U8)), uint32_t(max_payload)));
            layout.owned_field_types.push_back(pay_ty);
            layout.fields["__payload"] = StructFieldLayout{pay_ty.get(), int32_t(tag_sz)};
            layout.field_names.push_back("__payload");
        }
        active.erase(name);
        layout.size = int32_t(tag_sz + max_payload);
        out[name] = std::move(layout);
        return true;
    };
    std::function<bool(const std::string&)> build = [&](const std::string& name) {
        if (out.count(name)) return true;
        if (payload_decls.count(name) && !decls.count(name)) return build_payload_enum(name);
        auto di = decls.find(name);
        if (di == decls.end() || !active.insert(name).second) return false;
        if (active.size() > size_t(safety::platform_depth_cap(int(MAX_STRUCT_NESTING))) ||
            safety::stack_exhausted()) {
            active.erase(name);   // F111: too deep - leave it out of the table
            return false;
        }
        // GA-LANG-17: opt-in `@layout(c)` computes natural field alignment and
        // trailing struct padding per C ABI rules; default remains packed (align 1).
        const bool c_layout = struct_decl_has_c_layout(*di->second);
        StructLayout layout;
        int64_t off = 0;
        uint32_t struct_align = 1;
        for (auto& fd : di->second->fields) {
            uint32_t fa = 1;
            int64_t sz = size_align_of(*fd.ty, fa);
            if (sz < 0 || sz > INT32_MAX) {
                active.erase(name);
                return false;
            }
            if (c_layout) {
                if (fa == 0 || (fa & (fa - 1)) != 0 || fa > 64u) {
                    active.erase(name);
                    return false;
                }
                if (fa > struct_align) struct_align = fa;
                off = (off + int64_t(fa) - 1) & ~int64_t(fa - 1);
            }
            if (off > INT32_MAX - sz) {
                active.erase(name);
                return false;
            }
            layout.fields[fd.name] = StructFieldLayout{fd.ty.get(), int32_t(off)};
            layout.field_names.push_back(fd.name);
            off += sz;
        }
        if (c_layout) {
            // Trailing padding: round size up to the struct's max field alignment.
            if (off > INT32_MAX - int64_t(struct_align - 1)) {
                active.erase(name);
                return false;
            }
            off = (off + int64_t(struct_align) - 1) & ~int64_t(struct_align - 1);
        }
        active.erase(name);
        layout.size = int32_t(off);
        layout.alignment = c_layout ? struct_align : 1u;  // default script structs are packed (alignment 1)
        out[name] = std::move(layout);
        return true;
    };
    size_align_of = [&](const Type& t, uint32_t& out_align) -> int64_t {
        if (t.is_gc_ref) { out_align = 8; return 8; }      // managed GC reference: 8 bytes (allows recursive structs like `*Node`)
        if (t.is_slice || t.is_lambda) { out_align = 8; return 16; }
        if (t.is_fn_handle) { out_align = 8; return 8; }
        if (t.array_len) {
            if (!t.elem || t.array_len > uint32_t(MAX_ARRAY_LEN)) return -1;
            uint32_t ea = 1;
            int64_t es = size_align_of(*t.elem, ea);
            if (es < 0 || es > INT32_MAX / int64_t(t.array_len)) return -1;
            out_align = ea;
            return es * int64_t(t.array_len);
        }
        if (!t.struct_name.empty()) {
            // If it's a script-declared struct or payload enum, recurse into its layout.
            // If it's NOT in decls/payload_decls (an opaque host handle like "string",
            // "vec3" — not a script struct), treat it as 8 bytes (i64 handle).
            auto di = decls.find(t.struct_name);
            auto ei = payload_decls.find(t.struct_name);
            if (di == decls.end() && ei == payload_decls.end()) {
                // F48: a host-registered by-value struct has its real size and alignment.
                auto hi = out.find(t.struct_name);
                if (hi != out.end()) {
                    out_align = hi->second.alignment ? hi->second.alignment : 1u;
                    return hi->second.size;
                }
                out_align = 8;
                return 8;  // opaque handle
            }
            if (!build(t.struct_name)) return -1;
            const StructLayout& nested = out.at(t.struct_name);
            out_align = nested.alignment ? nested.alignment : 1u;
            return nested.size;
        }
        int64_t size = int64_t(t.byte_size());
        out_align = t.align();
        return size > 0 ? size : -1;
    };
    for (auto& sd : prog.structs) build(sd.name);
    for (auto& ed : prog.enums) if (ed.is_payload()) build_payload_enum(ed.name);
    return out;
}

void collect_gc_ref_offsets(const Type* t, int32_t base_off,
                            const StructLayoutTable* structs,
                            std::vector<int32_t>& out, int depth) {
    if (!t || depth > 64) return;
    if (t->is_gc_ref) {
        out.push_back(base_off);
        return;
    }
    if (t->is_lambda) {
        out.push_back(base_off + 8);
        return;
    }
    if (t->is_slice) return;
    if (t->array_len > 0 && t->elem) {
        int64_t esz = frame_byte_width(*t->elem, structs);
        if (esz <= 0) esz = 8;
        for (uint32_t i = 0; i < t->array_len; ++i) {
            int64_t next_off = int64_t(base_off) + int64_t(i) * esz;
            if (next_off < INT32_MIN || next_off > INT32_MAX) break;
            collect_gc_ref_offsets(t->elem.get(), int32_t(next_off), structs, out, depth + 1);
        }
        return;
    }
    if (!t->struct_name.empty() && t->prim == Prim::Void && structs) {
        auto it = structs->find(t->struct_name);
        if (it == structs->end()) return;
        for (const auto& fname : it->second.field_names) {
            auto fit = it->second.fields.find(fname);
            if (fit == it->second.fields.end()) continue;
            int64_t next_off = int64_t(base_off) + int64_t(fit->second.offset);
            if (next_off < INT32_MIN || next_off > INT32_MAX) continue;
            collect_gc_ref_offsets(fit->second.ty, int32_t(next_off), structs, out, depth + 1);
        }
    }
}

// ---- F19: structural struct-layout fingerprints for cross-module checks ----
static void fp_mix(uint64_t& h, uint64_t v) {
    for (int i = 0; i < 8; ++i) { h ^= (v >> (8 * i)) & 0xFF; h *= 0x100000001b3ULL; }
}
static void fp_mix_str(uint64_t& h, const std::string& s) {
    fp_mix(h, s.size());
    for (unsigned char c : s) { h ^= c; h *= 0x100000001b3ULL; }
}
// The fingerprint is computed over the CLOSURE of structs reachable from the
// root (through fields, elements and recorded signatures): each reachable
// struct is described exactly once, NOMINALLY for the structs its fields name,
// and the descriptions are mixed in name order. That is exact (two layouts
// that differ anywhere in the reachable graph hash differently) and linear in
// the graph, where expanding the struct TREE was exponential on shared
// structs (`struct S1 { a: S0; b: S0; } ...`) and capped by a depth fudge on
// slice cycles. Values are process-local (never persisted), so the scheme is
// free to differ from earlier releases.
static void fp_type(uint64_t& h, const Type* t, std::vector<const std::string*>& pending, int depth) {
    if (!t) { fp_mix(h, 0xA11u); return; }
    if (depth > 64) { fp_mix(h, 0xDEADu); return; }   // pathological type tree
    fp_mix(h, uint64_t(t->prim));
    fp_mix(h, t->is_slice);
    fp_mix(h, t->array_len);
    fp_mix(h, t->is_fn_handle);
    fp_mix(h, t->is_lambda);
    fp_mix(h, t->is_gc_ref);
    fp_mix(h, t->has_recorded_sig);
    fp_mix(h, t->is_cross_module_handle);
    fp_mix_str(h, t->enum_name);
    fp_mix_str(h, t->struct_name);
    // a by-value struct named here is part of the closure; an opaque handle
    // (prim != Void) stays nominal
    if (!t->struct_name.empty() && t->prim == Prim::Void) pending.push_back(&t->struct_name);
    if (t->elem) fp_type(h, t->elem.get(), pending, depth + 1);
    fp_mix(h, t->recorded_params.size());
    for (const auto& p : t->recorded_params) fp_type(h, p.get(), pending, depth + 1);
    if (t->recorded_ret) fp_type(h, t->recorded_ret.get(), pending, depth + 1);
}
uint64_t struct_layout_fingerprint(const std::string& name, const StructLayoutTable& structs) {
    if (!structs.count(name)) return 0;
    std::map<std::string, const StructLayout*> closure;   // name order
    std::vector<const std::string*> pending;
    std::unordered_set<std::string> seen;
    std::vector<std::string> work{name};
    seen.insert(name);
    uint64_t h = 0xcbf29ce484222325ULL;
    fp_mix_str(h, name);   // the root's own name is part of the fingerprint
    while (!work.empty()) {
        std::string cur = std::move(work.back());
        work.pop_back();
        auto it = structs.find(cur);
        if (it == structs.end()) continue;
        closure.emplace(cur, &it->second);
        const StructLayout& L = it->second;
        for (const auto& fname : L.field_names) {
            auto fit = L.fields.find(fname);
            if (fit == L.fields.end()) continue;
            pending.clear();
            uint64_t scratch = 0;
            fp_type(scratch, fit->second.ty, pending, 0);
            for (const std::string* n : pending)
                if (seen.insert(*n).second) work.push_back(*n);
        }
        if (L.is_payload_enum) {
            for (const auto& v : L.variants) {
                for (const auto& vf : v.fields) {
                    pending.clear();
                    uint64_t scratch = 0;
                    fp_type(scratch, vf.ty, pending, 0);
                    for (const std::string* n : pending)
                        if (seen.insert(*n).second) work.push_back(*n);
                }
            }
        }
    }
    for (const auto& kv : closure) {
        const StructLayout& L = *kv.second;
        fp_mix_str(h, kv.first);
        fp_mix(h, uint64_t(uint32_t(L.size)));
        fp_mix(h, L.alignment);
        fp_mix(h, L.field_names.size());
        for (const auto& fname : L.field_names) {
            auto fit = L.fields.find(fname);
            fp_mix_str(h, fname);
            if (fit == L.fields.end()) { fp_mix(h, 0xBADu); continue; }
            fp_mix(h, uint64_t(uint32_t(fit->second.offset)));
            std::vector<const std::string*> ignore;
            fp_type(h, fit->second.ty, ignore, 0);
        }
        if (L.is_payload_enum) {
            // F19: hash payload enum variant names, tag values, field names,
            // relative offsets, and field types so cross-module mismatches fail closed.
            fp_mix(h, 0x50454E55ULL);  // "PENU"
            fp_mix(h, uint64_t(L.tag_prim));
            fp_mix(h, uint64_t(uint32_t(L.tag_size)));
            fp_mix(h, uint64_t(uint32_t(L.payload_off)));
            fp_mix(h, L.variants.size());
            for (const auto& v : L.variants) {
                fp_mix_str(h, v.name);
                fp_mix(h, uint64_t(v.tag));
                fp_mix(h, uint64_t(uint32_t(v.payload_size)));
                fp_mix(h, v.fields.size());
                for (const auto& vf : v.fields) {
                    fp_mix_str(h, vf.name);
                    fp_mix(h, uint64_t(uint32_t(vf.rel_offset)));
                    std::vector<const std::string*> ignore;
                    fp_type(h, vf.ty, ignore, 0);
                }
            }
        }
    }
    std::set<std::string> unresolved;   // sorted: the hash must not depend on hash-map order
    for (const auto& n : seen)
        if (!structs.count(n)) unresolved.insert(n);
    for (const auto& n : unresolved) { fp_mix_str(h, n); fp_mix(h, 0xDEADu); }
    return h ? h : 1;
}
static void collect_by_value_struct_names(const Type* t, std::unordered_set<std::string>& out, int depth) {
    if (!t || depth > 64) return;
    if (!t->struct_name.empty() && t->prim == Prim::Void) out.insert(t->struct_name);
    if (t->elem) collect_by_value_struct_names(t->elem.get(), out, depth + 1);
    for (const auto& p : t->recorded_params) collect_by_value_struct_names(p.get(), out, depth + 1);
    if (t->recorded_ret) collect_by_value_struct_names(t->recorded_ret.get(), out, depth + 1);
}
void fill_export_struct_fingerprints(ModuleExport& exp, const StructLayoutTable& structs) {
    std::unordered_set<std::string> names;
    collect_by_value_struct_names(&exp.ret, names, 0);
    for (const auto& p : exp.params) collect_by_value_struct_names(&p, names, 0);
    // nested structs inside those structs are covered by the recursive
    // fingerprint itself
    for (const auto& n : names) {
        uint64_t fp = struct_layout_fingerprint(n, structs);
        if (fp) exp.struct_fingerprints[n] = fp;
    }
}

namespace {

// Close the anonymous namespace so the three const-folders below are
// ember::-scope (declared in sema.hpp for global-initializer evaluation).
// An anon-namespace function would be a separate symbol from the declared
// one, making the recursive calls inside ambiguous. The rest of sema.cpp's
// internals reopen the anon namespace after the folders.
} // namespace

// literal adaptation: if one side is an IntLit/FloatLit (untyped) and the
// other has a concrete numeric type, the literal adopts the concrete type
// (if its value fits). This is the one ergonomic exception to the strict
// same-type rule (docs/spec/TYPE_SYSTEM.md Section 6: literals are context-influenced).
// Variables never implicitly promote (Section 7).

// --- compile-time integer constant evaluation (used by both the array/slice
// bounds-folding below and assert_eq_* constant folding). Mirrors codegen.cpp's
// CG::eval BinExpr constant-folding EXACTLY (same op set, same uint64_t-wrap
// semantics for Add/Sub/Mul, same 0-63 shift-count masking for Shl/Shr, same
// deliberate exclusion of Div/Mod - a literal-zero divisor is a runtime trap,
// not a fold), so a value this resolves to is guaranteed to match what the
// runtime path would have computed had it not been folded away.
//
// Unlike codegen's fold (deliberately single-level: only a BinExpr whose
// DIRECT operands are literals folds, everything else is left as a genuine
// runtime computation - see constant_folding_edge_cases.ember), this one
// recurses through nested BinExpr/UnaryExpr trees of constants. That's safe
// to do here even though codegen won't fold as deep: this function's result
// is only ever used to (a) decide whether a compile-time bounds/assert check
// applies at all, never to change what codegen emits for the value itself,
// and (b) when it does apply, the "in-range"/"equal" verdict is checked
// against the exact same arithmetic codegen would separately (and
// independently) compute at runtime for that same expression.
// CAVEAT (security audit F6): this folds at full i64 width and ignores each
// node's sema type, so for NARROW-typed operands (enum variants, constexpr
// results typed i8/i32, ...) it CAN disagree with the width-normalized
// runtime value. Never use it to elide a runtime safety check - bounds-check
// elision uses try_eval_const_index_exact below.
// D2 (--debug): the width a checked fold judges node `n` at: 64 for an untyped
// node, 0 when the node is typed but not a plain signed int (never checked).
static bool is_source_int_lit(const Expr* e) {
    const auto* l = ast_as<const IntLit*>(e);
    return l && !l->computed;
}
static int checked_fold_bits(const Expr& n) {
    if (!n.ty) return 64;
    if (!n.ty->is_checked_signed()) return 0;
    switch (n.ty->prim) {
        case Prim::I8: return 8; case Prim::I16: return 16; case Prim::I32: return 32;
        default: return 64;
    }
}
// try_eval_const_i64 folds a cast and a `sizeof` only while this is set (a `static_assert` condition, the constant operand of an
// `n as E`): everywhere else a cast keeps meaning "not a constant", so code such as `x << (3 as u32)` is judged as before.
static thread_local bool g_fold_casts = false;
struct FoldCastsScope { bool prev; FoldCastsScope() : prev(g_fold_casts) { g_fold_casts = true; } ~FoldCastsScope() { g_fold_casts = prev; } };
static int64_t wrap_to_int_type(int64_t v, const Type* ty) {
    if (!ty || !ty->is_int()) return v;
    const size_t bytes = ty->byte_size();
    if (bytes == 0 || bytes >= 8) return v;
    const unsigned bits = unsigned(bytes * 8);
    const uint64_t mask = (uint64_t(1) << bits) - 1;
    uint64_t u = uint64_t(v) & mask;
    if (!ty->is_uint() && ((u >> (bits - 1)) & 1)) u |= ~mask;
    return int64_t(u);
}
static bool try_eval_const_i64_node(const Expr& e, int64_t& out, bool checked);
bool try_eval_const_i64(const Expr& e, int64_t& out, bool checked) {
    if (!try_eval_const_i64_node(e, out, checked)) return false;
    // With casts in play (a static_assert) a sum, a difference, a product or a shift wraps at its own width, as it does when the program runs.
    if (g_fold_casts && e.ty && e.ty->is_int() && e.ty->struct_name.empty() && !e.ty->is_fn_handle &&
        (ast_as<const BinExpr*>(&e) || ast_as<const UnaryExpr*>(&e)))
        out = wrap_to_int_type(out, e.ty);
    return true;
}
static bool try_eval_const_i64_node(const Expr& e, int64_t& out, bool checked) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::try_eval_const_i64");
    if (auto* lit = ast_as<const IntLit*>(&e)) { out = lit->v; return true; }
    if (g_fold_casts) if (auto* sz = ast_as<const SizeofExpr*>(&e)) {
        if (e.ty && e.ty->is_error) return false;
        out = int64_t(sz->resolved); return true;   // set by sema when the type is known
    }
    if (g_fold_casts) if (auto* off = ast_as<const OffsetofExpr*>(&e)) {
        if (e.ty && e.ty->is_error) return false;
        out = int64_t(off->resolved); return true;  // set by sema when struct + field are known
    }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        int64_t v;
        if (!try_eval_const_i64(*u->operand, v, checked)) return false;
        switch (u->op) {
        case UnaryExpr::Op::Neg:
            // D2: a minus applied directly to a literal is exempt (INT64_MIN).
            if (checked && !is_source_int_lit(u->operand.get())) {
                const int bits = checked_fold_bits(e);
                if (bits && checked::signed_overflows(checked::Op::Neg, v, 0, bits)) return false;
            }
            out = bit_cast_i64(uint64_t(0) - uint64_t(v)); return true;
        case UnaryExpr::Op::BitNot: out = ~v; return true;
        default: return false; // Not (!) is bool-only, never reaches an int context
        }
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        int64_t l, r;
        if (!try_eval_const_i64(*b->lhs, l, checked)) return false;
        if (!try_eval_const_i64(*b->rhs, r, checked)) return false;
        if (checked && (b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub || b->op == BinExpr::Op::Mul)) {
            const int bits = checked_fold_bits(e);
            if (bits && checked::signed_overflows(
                    b->op == BinExpr::Op::Add ? checked::Op::Add
                    : b->op == BinExpr::Op::Sub ? checked::Op::Sub : checked::Op::Mul, l, r, bits))
                return false;
        }
        switch (b->op) {
        case BinExpr::Op::Add: out = bit_cast_i64(uint64_t(l) + uint64_t(r)); return true;
        case BinExpr::Op::Sub: out = bit_cast_i64(uint64_t(l) - uint64_t(r)); return true;
        case BinExpr::Op::Mul: out = bit_cast_i64(uint64_t(l) * uint64_t(r)); return true;
        case BinExpr::Op::And: out = l & r; return true;
        case BinExpr::Op::Or:  out = l | r; return true;
        case BinExpr::Op::Xor: out = l ^ r; return true;
        case BinExpr::Op::Shl: out = bit_cast_i64(uint64_t(l) << (r & 63)); return true;
        // Arithmetic right shift as an unsigned shift plus explicit sign fill
        // (L-§10-3): signed `int64_t >> count` of a negative value is
        // implementation-defined per [expr.shift]; computing from the
        // unsigned bit pattern and OR-ing the sign bits is defined behavior
        // and matches x64 sar. (This evaluator never feeds codegen emission -
        // see the comment above - so it needs no normalize_rax, only the
        // portability hardening.)
        case BinExpr::Op::Shr: {
            int sh = int(r & 63);
            uint64_t ur = uint64_t(l) >> sh;
            if (sh != 0 && l < 0) ur |= ~((1ULL << (64 - sh)) - 1);
            out = bit_cast_i64(ur); return true;
        }
        // Div/Mod excluded on purpose (see comment above) - a literal-zero
        // divisor must still hit the real runtime trap, never a compile-time
        // fold that would either misbehave or need to replicate the trap here.
        default: return false;
        }
    }
    // `x as T` between whole numbers (and a typed enum with its backing number): the value
    // wrapped to the target's width, as the back ends compute it.
    if (auto* ce = ast_as<const CastExpr*>(&e); ce && g_fold_casts) {
        if (!e.ty || !e.ty->is_int() || e.ty->is_fn_handle || e.ty->is_gc_ref || !e.ty->struct_name.empty()) return false;
        const Type* ot = ce->operand ? ce->operand->ty : nullptr;
        if (!ot || !ot->is_int() || ot->is_fn_handle || ot->is_gc_ref || !ot->struct_name.empty()) return false;
        int64_t v;
        if (!try_eval_const_i64(*ce->operand, v, checked)) return false;
        if (ce->enum_check && !enum_cast_value_ok(ce->enum_ranges, v, ot->prim == Prim::U64, e.ty->prim == Prim::U64)) return false;
        if (e.ty->prim == Prim::U64 && ot->prim != Prim::U64 && v < 0) return false;   // above i64's largest: not held here
        out = wrap_to_int_type(v, e.ty); return true;
    }
    // `.len` of a fixed array / string literal (checked by sema): the constant N
    if (auto* fl = ast_as<const FieldExpr*>(&e)) {
        if (fl->is_len && fl->len_const >= 0) { out = fl->len_const; return true; }
        return false;
    }
    return false; // Ident/CallExpr/etc: a genuine runtime value, never foldable
}

// Security audit F6: try_eval_const_i64 folds at full i64 width and ignores
// each node's sema type, so for narrow-typed operands (typed/untyped enum
// variants, a constexpr result typed i8/i32, `as` casts) its value can differ
// from the width-normalized value the program computes at runtime - e.g.
// `E::Z + E::V1` with `enum E : i8 { Z = 127, V1 = 1 }` folds to 128 but runs
// as -128. Its header comment's "can never disagree" claim was wrong. A
// fixed-array IndexExpr may only ELIDE its runtime bounds check on a value
// that is unambiguous on every backend, so the elision uses this EXACT fold
// instead: every node must carry an integer sema type (check_expr has run),
// every intermediate value must lie inside its node type's range (so no
// width normalization can change it), shift counts must be within the
// operand width, and an unsigned right shift needs a non-negative operand.
// Anything else returns false and the index keeps its runtime check.
static bool int_type_range(const Type* t, int64_t& lo, int64_t& hi) {
    if (!t || !t->is_int() || t->is_fn_handle || t->is_lambda || t->is_gc_ref ||
        t->is_slice || t->array_len > 0 || !t->struct_name.empty()) return false;
    switch (t->prim) {
    case Prim::I8:  lo = INT8_MIN;  hi = INT8_MAX;  return true;
    case Prim::I16: lo = INT16_MIN; hi = INT16_MAX; return true;
    case Prim::I32: lo = INT32_MIN; hi = INT32_MAX; return true;
    case Prim::I64: lo = INT64_MIN; hi = INT64_MAX; return true;
    case Prim::U8:  lo = 0; hi = UINT8_MAX;  return true;
    case Prim::U16: lo = 0; hi = UINT16_MAX; return true;
    case Prim::U32: lo = 0; hi = int64_t(UINT32_MAX); return true;
    case Prim::U64: lo = 0; hi = INT64_MAX; return true;  // >= 2^63 is ambiguous: refuse
    default: return false;
    }
}
static int int_type_bits(const Type* t) {
    switch (t->prim) {
    case Prim::I8: case Prim::U8: return 8;
    case Prim::I16: case Prim::U16: return 16;
    case Prim::I32: case Prim::U32: return 32;
    default: return 64;
    }
}
struct ConstIndexLookup {
    const void* ctx = nullptr;
    bool (*fn)(const void* ctx, const Ident& id, int64_t& out) = nullptr;
};
static bool try_eval_const_index_exact(const Expr& e, int64_t& out, ConstIndexLookup lookup = {}) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::try_eval_const_index_exact");
    int64_t lo, hi;
    if (!int_type_range(e.ty, lo, hi)) return false;
    int64_t v = 0;
    if (auto* lit = ast_as<const IntLit*>(&e)) {
        v = lit->v;
    } else if (auto* id = ast_as<const Ident*>(&e)) {
        if (!lookup.fn || !lookup.fn(lookup.ctx, *id, v)) return false;
    } else if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        int64_t x;
        if (!try_eval_const_index_exact(*u->operand, x, lookup)) return false;
        if (u->op == UnaryExpr::Op::Neg) {
            if (x == INT64_MIN) return false;
            v = -x;
        } else if (u->op == UnaryExpr::Op::BitNot) {
            v = ~x;
        } else {
            return false;
        }
    } else if (auto* b = ast_as<const BinExpr*>(&e)) {
        int64_t l, r;
        if (!try_eval_const_index_exact(*b->lhs, l, lookup)) return false;
        if (!try_eval_const_index_exact(*b->rhs, r, lookup)) return false;
        switch (b->op) {
        case BinExpr::Op::Add: if (__builtin_add_overflow(l, r, &v)) return false; break;
        case BinExpr::Op::Sub: if (__builtin_sub_overflow(l, r, &v)) return false; break;
        case BinExpr::Op::Mul: if (__builtin_mul_overflow(l, r, &v)) return false; break;
        case BinExpr::Op::And: v = l & r; break;
        case BinExpr::Op::Or:  v = l | r; break;
        case BinExpr::Op::Xor: v = l ^ r; break;
        case BinExpr::Op::Shl:
            if (r < 0 || r >= int_type_bits(e.ty) || l < 0) return false;
            if (r > 0 && l > (INT64_MAX >> r)) return false;
            v = l << r; break;
        case BinExpr::Op::Shr:
            if (r < 0 || r >= int_type_bits(e.ty)) return false;
            if (l < 0) {
                if (e.ty->is_uint()) return false;   // logical vs arithmetic ambiguity
                v = ~((~l) >> r);                    // arithmetic shift, defined form
            } else {
                v = l >> r;
            }
            break;
        default: return false;   // Div/Mod/compare: never folded for elision
        }
    } else if (auto* c = ast_as<const CastExpr*>(&e)) {
        if (!try_eval_const_index_exact(*c->operand, v, lookup)) return false;
    } else {
        return false;
    }
    if (v < lo || v > hi) return false;
    out = v;
    return true;
}

// Same idea for f32/f64 literal constants (assert_eq_f32 folding). Mirrors
// codegen's FloatLit constant-fold exactly (always narrows through f32,
// per CG::eval's FloatLit case and its BinExpr Float fold comment).
bool try_eval_const_f32(const Expr& e, float& out) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::try_eval_const_f32");
    if (auto* lit = ast_as<const FloatLit*>(&e)) { out = float(lit->v); return true; }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        float v;
        if (u->op != UnaryExpr::Op::Neg) return false;
        if (!try_eval_const_f32(*u->operand, v)) return false;
        out = -v; return true;
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        float l, r;
        if (!try_eval_const_f32(*b->lhs, l)) return false;
        if (!try_eval_const_f32(*b->rhs, r)) return false;
        switch (b->op) {
        case BinExpr::Op::Add: out = l + r; return true;
        case BinExpr::Op::Sub: out = l - r; return true;
        case BinExpr::Op::Mul: out = l * r; return true;
        case BinExpr::Op::Div: out = l / r; return true; // well-defined (IEEE754), safe to fold
        default: return false;
        }
    }
    return false;
}

// f64-preserving variant: folds a FloatLit/UnaryExpr/BinExpr at FULL double
// precision without the f32 narrowing try_eval_const_f32 applies. Used by the
// global-initializer path (globals.hpp) so an `f64` global's literal
// initializer (e.g. `global g : f64 = 0.1;`) bakes the exact double bytes into
// the globals block — codegen's FloatLit f64 case already stores the full
// double for an f64 local, so without this the global would hold a
// float-narrowed value and compare unequal to an equal-precision local
// (the C6 defect). Mirrors try_eval_const_f32's shape; the only difference is
// the operand type + the absence of the `float(...)` cast on the literal.
bool try_eval_const_f64(const Expr& e, double& out) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::try_eval_const_f64");
    if (auto* lit = ast_as<const FloatLit*>(&e)) { out = lit->v; return true; }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        double v;
        if (u->op != UnaryExpr::Op::Neg) return false;
        if (!try_eval_const_f64(*u->operand, v)) return false;
        out = -v; return true;
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        double l, r;
        if (!try_eval_const_f64(*b->lhs, l)) return false;
        if (!try_eval_const_f64(*b->rhs, r)) return false;
        switch (b->op) {
        case BinExpr::Op::Add: out = l + r; return true;
        case BinExpr::Op::Sub: out = l - r; return true;
        case BinExpr::Op::Mul: out = l * r; return true;
        case BinExpr::Op::Div: out = l / r; return true; // well-defined (IEEE754), safe to fold
        default: return false;
        }
    }
    return false;
}

bool try_eval_const_bool(const Expr& e, bool& out, bool checked) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::try_eval_const_bool");
    if (auto* lit = ast_as<const BoolLit*>(&e)) { out = lit->v; return true; }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        if (u->op != UnaryExpr::Op::Not) return false;
        bool v;
        if (!try_eval_const_bool(*u->operand, v, checked)) return false;
        out = !v; return true;
    }
    // Comparison operators over compile-time integer constants: fold both
    // sides via try_eval_const_i64 and compare. This is what lets a
    // static_assert condition like `1 + 1 == 2` or `square(7) == 49` (after
    // the constexpr-call pre-pass rewrites square(7) to an IntLit) resolve to
    // a compile-time bool. Safe to add to the shared folder: the only
    // pre-existing caller is assert_eq_bool's constant-operand folding, where
    // this STRICTLY widens what folds (a constant comparison arg now elides
    // instead of leaving a runtime call) — matching assert_eq's existing
    // "a passing constant assertion costs nothing once elided" philosophy.
    // A non-foldable side (Ident, runtime call, etc.) returns false and the
    // expression stays a genuine runtime value, exactly as before.
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        switch (b->op) {
        case BinExpr::Op::Eq: case BinExpr::Op::Neq:
        case BinExpr::Op::Lt: case BinExpr::Op::Le:
        case BinExpr::Op::Gt: case BinExpr::Op::Ge: {
            int64_t l, r;
            if (!try_eval_const_i64(*b->lhs, l, checked)) return false;
            if (!try_eval_const_i64(*b->rhs, r, checked)) return false;
            if (g_fold_casts && b->lhs->ty && b->rhs->ty && b->lhs->ty->prim == Prim::U64 && b->rhs->ty->prim == Prim::U64 &&
                b->lhs->ty->is_uint() && b->rhs->ty->is_uint()) {   // two u64: compared as unsigned, as the program does
                const uint64_t ul = uint64_t(l), ur = uint64_t(r);
                switch (b->op) {
                case BinExpr::Op::Eq: out = (ul == ur); break;
                case BinExpr::Op::Neq: out = (ul != ur); break;
                case BinExpr::Op::Lt: out = (ul <  ur); break;
                case BinExpr::Op::Le: out = (ul <= ur); break;
                case BinExpr::Op::Gt: out = (ul >  ur); break;
                default: out = (ul >= ur); break;
                }
                return true;
            }
            switch (b->op) {
            case BinExpr::Op::Eq: out = (l == r); break;
            case BinExpr::Op::Neq: out = (l != r); break;
            case BinExpr::Op::Lt: out = (l <  r); break;
            case BinExpr::Op::Le: out = (l <= r); break;
            case BinExpr::Op::Gt: out = (l >  r); break;
            case BinExpr::Op::Ge: out = (l >= r); break;
            default: return false; // unreachable (switch above gates these)
            }
            return true;
        }
        case BinExpr::Op::LAnd: case BinExpr::Op::LOr: {
            bool l, r;
            if (!try_eval_const_bool(*b->lhs, l, checked)) return false;
            if (!try_eval_const_bool(*b->rhs, r, checked)) return false;
            out = (b->op == BinExpr::Op::LAnd) ? (l && r) : (l || r);
            return true;
        }
        default: break; // arithmetic/bitwise ops are not bool-producing here
        }
    }
    return false;
}

namespace {  // reopen anonymous namespace for the rest of sema.cpp's internals

struct Checker {
    const std::unordered_map<std::string, NativeSig>* natives;
    const std::unordered_map<std::string, int>* script_slots;
    uint32_t perms;
    std::vector<SemaError> errs;
    std::vector<SemaError> warns;
    Program* prog = nullptr;
    const OpOverloadTable* overloads = nullptr;
    const StructLayoutTable* structs = nullptr;
    const ModuleExportTable* module_exports = nullptr;  // v0.5 cross-module exports (mod::fn resolution)
    bool gc_env_enabled = false;                        // Tier 3: SemaLimits::gc_env (--gc-env / use_gc_env)
    bool strict_globals = false;                        // GA-SAFE-02: SemaLimits::strict_globals (--strict-globals)
    bool checked_arith_ = false;                        // --debug: SemaLimits::checked_arith (D2: checked folds)

    // scope stack for locals/params
    // array_elem_ty: the inferred element type (u8/f32/i64) when this Var holds
    // an array<T> handle from the array extension (set when the let-initializer
    // is array_new(esz, ...) or an alias of one). Null otherwise. Used by the
    // ForEachStmt check (the iterable() hook) to type the loop variable and
    // by codegen to select the array_get_* variant. See ForEachStmt in ast.hpp.
    struct Var { std::string name; const Type* ty; bool is_const; bool local_array_view; const Type* array_elem_ty = nullptr;
        // #20 lambda capture: this Var is a by-value capture living in the
        // lambda's env struct (not a frame slot). env_offset is the byte offset
        // within env. Sema declares captures this way in the synthetic fn's
        // scope; codegen loads them from [env_ptr + env_offset].
        // env_capture_by_ref: a by-REF capture's env slot holds a POINTER to
        // the captured variable's storage (not a copy), so codegen
        // double-dereferences on read and stores-through on write. A by-ref
        // capture is also mutable (is_const=false) so the body can mutate the
        // original through the pointer.
        bool is_env_capture = false; int32_t env_offset = 0; bool env_capture_by_ref = false;
        // Escape provenance for lambda locals. Type alone cannot encode capture
        // mode (all lambdas with the same signature share a compatible Type),
        // so preserve whether this binding may carry a by-ref capture.
        bool lambda_has_by_ref_capture = false;
        // F18 backstop: this Var belongs to a frame ENCLOSING the lambda body
        // being checked (restored from the creation-site snapshot so nested
        // lambdas can collect transitive captures). The body itself may only
        // reach such a name through an env capture; resolving it directly
        // would make lowering find no binding (stale-register call slots).
        bool from_outer_frame = false;
        // Tier 3 GC by-ref shared mutable cells: pointers back to the declaring
        // LetStmt / Param so check_lambda can tag them `is_byref_cell = true`.
        LetStmt* decl_let = nullptr;
        Param* decl_param = nullptr;
        // GA-SAFE-01b: non-empty when this slice local may hold a mutable VIEW of a const
        // aggregate (`let s = C[..]`, an alias of such a local, a ternary of these); holds the
        // const root's name for diagnostics. Flow-insensitive and sticky.
        std::string const_view_of;
        // GA-SAFE-11: const views stored inside fields/elements of a local aggregate
        // (`let a = V { v: C[..], n: 1 }`, `let xs = [C[..]]`, `a.v = C[..]`, `xs[0] = C[..]`).
        // Paths are dot-joined field names with "[]" for array indexing (e.g. "v", "b.v", "[].v").
        std::unordered_map<std::string, std::string> const_view_fields;
        std::string const_view_elem;
        // Exact integer value of a local declared with `const`, when its initializer folded
        // strictly within its type's range (used by try_eval_const_index for bounds/cast checks).
        bool has_const_int = false;
        int64_t const_int_val = 0; };
    std::vector<std::vector<Var>> scopes;

    // #20 nested-lambda capture: a snapshot of the ENCLOSING scope chain at
    // the moment a LambdaExpr is created (saved in check_lambda, keyed by the
    // synthetic fn name). check_lambda_func restores it before pushing the
    // lambda's own scope, so that a NESTED lambda's collect_captures (which
    // runs during the enclosing lambda's body check) can see not only the
    // enclosing lambda's params/captures but ALSO the scopes above it (e.g.
    // main's locals). Without this, check_func's scopes.clear() wipes the
    // outer scopes before the nested lambda is checked, so a capture from a
    // grandparent scope (like main's `base`) is missed.
    std::unordered_map<std::string, std::vector<std::vector<Var>>> lambda_scope_snapshots;

    struct GlobalVar { const Type* ty; bool is_const; };
    std::unordered_map<std::string, GlobalVar> globals;
    // Exact folded integer values of `const` globals (keyed by g.key()), populated by ConstInitPass.
    std::unordered_map<std::string, int64_t> const_global_ints;
    int loop_depth = 0;
    int switch_depth = 0;
    // V6-DoS: running total of local frame bytes in the function being
    // checked (reset by check_func). MAX_FRAME_BYTES bounds the TOTAL, not
    // just each local — 400 x `u8[32000]` locals each pass a per-local check
    // but sum to a 12.8 MB frame that overflows the host stack in JIT code.
    int64_t frame_bytes_total = 0;
    bool frame_budget_reported = false;
    void account_local_frame_bytes(const std::string& name, const Type* t, const Loc& loc) {
        if (!t) return;
        int64_t w = frame_byte_width(*t, structs);
        if (w <= 0) return;
        if (w > MAX_FRAME_BYTES) return;  // already reported by the per-local check
        frame_bytes_total += w;
        if (frame_bytes_total > MAX_FRAME_BYTES && !frame_budget_reported) {
            frame_budget_reported = true;
            if (name.rfind("__tc$", 0) == 0)   // a compiler temp of a list builtin / literal: name the construct
                sema_err("this bounded-list operation (push/insert/remove/pop or a list literal) brings the "
                    "function's total frame size to " + std::to_string(frame_bytes_total) +
                    " bytes, exceeding the per-frame budget (" + std::to_string(MAX_FRAME_BYTES) +
                    " bytes): each struct-valued push/insert/pop call site and list literal element holds a "
                    "temporary copy of the value in the frame; reduce the number or size of locals and "
                    "call sites in this function, or move them into helper functions", loc.line, loc.col);
            else
            sema_err("local '" + name + "' brings the function's total frame size to " +
                std::to_string(frame_bytes_total) + " bytes, exceeding the per-frame budget (" +
                std::to_string(MAX_FRAME_BYTES) + " bytes); reduce the number or size of local arrays/structs",
                loc.line, loc.col);
        }
    }
    // Left-spine pre-check cache for long BinExpr chains (see check_expr's
    // BinExpr case): node -> its already-computed type. Entries are consumed
    // (erased) by the parent BinExpr that owns the node as its lhs.
    std::unordered_map<const Expr*, const Type*> prechecked_lhs;
    int check_depth = 0;  // recursion depth guard (DoS prevention — audit HIGH finding)
    static constexpr int MAX_CHECK_DEPTH = 3000;  // level cap; the real stack-overflow guard is safety::stack_exhausted()
                                                  // (check_expr's Release frame is several KB, so 3000 levels alone
                                                  // could exceed an 8 MB stack — see safety.hpp)
    const Expr* aggregate_cast_init = nullptr;
    // GA-LANG-10: fixed-array ArrayLit directly in a StructLit field initializer
    // (or nested directly in a fixed-array element of one). Kept separate from
    // aggregate_cast_init so same-type aggregate casts and repeat-literal rules
    // keep their existing behavior.
    const Expr* struct_lit_array_init = nullptr;
    // Direct fixed-array literal allowed as a script call argument or return
    // value (GA-LANG-10 Slice B). Separate from aggregate_cast_init so repeat
    // literals remain restricted to let/global positions.
    const Expr* fixed_array_value_init = nullptr;
    // TS2: StructLits that the load-time global initializer (globals.hpp)
    // folds - a global's initializer StructLit and those nested in its
    // fields / ArrayLit elements. Only these may OMIT a slice field: the
    // block starts zeroed and an omitted embedded slice stays the empty
    // slice {0,0}. (Code-generated StructLits must name every field.)
    std::unordered_set<const StructLit*> global_init_structlits;
    void collect_global_init_structlits(const Expr& e) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::collect_global_init_structlits");
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            global_init_structlits.insert(sl);
            for (const auto& kv : sl->fields) if (kv.second) collect_global_init_structlits(*kv.second);
        } else if (auto* al = ast_as<const ArrayLit*>(&e)) {
            global_init_arraylits.insert(al);
            for (const auto& el : al->elements) if (el) collect_global_init_structlits(*el);
        }
    }

    // Tier 1 enums (docs/planning/plan_ENUMS.md Section 4): (enum_name -> (variant -> i32 value)),
    // built by the enum-resolution pass (pass 1.5, before any function body is
    // checked). `enum_names` is the set of registered enum names, used by the
    // type-position enum-name rejection (Section 4.5: `let x: Color = ...` is a
    // clean error in v1 for an UNTYPED enum, the hook the typed-enum upgrade
    // flips to accept for a typed one).
    std::unordered_map<std::string, std::unordered_map<std::string, int64_t>> enum_values;
    std::unordered_set<std::string> enum_names;

    bool is_enum_name(const std::string& n) const { return enum_names.count(n) != 0; }
    // How the enum is declared to make it typed: inside its namespace the name is written bare (`namespace M { enum E : <int> {..} }`).
    static std::string typed_enum_decl_hint(const std::string& qualified) {
        const size_t k = qualified.rfind("::");
        if (k == std::string::npos) return "`enum " + qualified + " : <int>`";
        return "`enum " + qualified.substr(k + 2) + " : <int>` inside `namespace " + qualified.substr(0, k) + "`";
    }

    // Tier 1 typed enums (docs/planning/plan_ENUMS.md §6): `enum E : T { ... }`
    // makes E a real type backed by the integer T. typed_enum_backing maps the
    // enum name to its backing Prim; typed_enum_types caches the interned
    // Type (prim=backing, struct_name="", enum_name=E) handed out to type
    // positions + EnumAccessExpr rewrites. Populated by register_typed_enums
    // (a pre-pass BEFORE resolve_type, so a `let c: Color` annotation resolves
    // to the typed enum type — not the opaque-handle I64 the untyped path
    // would produce). An enum name NOT in this map is untyped (backward compat:
    // variants are plain i32, the name is not a type).
    std::unordered_map<std::string, Prim> typed_enum_backing;
    std::unordered_map<std::string, const Type*> typed_enum_types;
    std::unordered_set<std::string> payload_enum_names;
    bool is_typed_enum(const std::string& n) const { return typed_enum_backing.count(n) != 0; }
    bool is_payload_enum_name(const std::string& n) const { return payload_enum_names.count(n) != 0; }
    bool is_payload_enum_type(const Type* t) const {
        return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
               !t->is_gc_ref && !t->is_lambda && !t->is_fn_handle && t->array_len == 0 &&
               payload_enum_names.count(t->struct_name) != 0;
    }
    static bool split_payload_type_variant(const std::string& qualified,
                                           std::string& out_enum, std::string& out_variant) {
        size_t pos = qualified.rfind("::");
        if (pos == std::string::npos || pos == 0 || pos + 2 >= qualified.size()) return false;
        out_enum = qualified.substr(0, pos);
        out_variant = qualified.substr(pos + 2);
        return true;
    }

    // script function signatures: name -> (ret type, param types)
    //
    // borrowed_params / retained_params (slice-escape safety Stage 2, C5):
    // a per-fn escape analysis computed in a pre-pass BEFORE any function
    // body is checked (so a call to fn F in fn G's body — checked before F's
    // body — sees F's sets). Only SLICE params are tracked (a non-slice param
    // is passed by value and copied; only a slice (ptr+len into a frame) can
    // dangle). Indexing matches call-site arg indexing: param i <-> c->args[i]
    // for a direct named script call.
    //
    //   borrowed_params  — the slice params whose value flows into the fn's
    //     RETURN value (the fn `return s;` / `return s[..];` / `return relay(s);`
    //     where relay borrows its arg). For these the CALL RESULT is itself a
    //     stack-backed slice: is_local_array_view() recognizes such a CallExpr
    //     and tags the result localview, so the caller's OWN escape guards (C1
    //     return / C2a global-store / C2b field-store) catch the escape at the
    //     actual escape point. This is what lets the legitimate synchronous
    //     pattern `return_slice_defer(return_values[..])` (fn returns its slice
    //     arg, caller reads r[0]/r[1] within the caller's own frame) still work:
    //     the call result is tagged localview, but the synchronous reads are not
    //     escape sites, so no guard fires.
    //
    //   retained_params   — the slice params the fn STORES to a GLOBAL inside
    //     its body (`g = s;` / `g = relay(s);` where relay retains). The escape
    //     is INSIDE the fn, invisible to the caller's own guards (the param is
    //     not localview from the fn's perspective — it's declared
    //     local_array_view=false in check_func). So the reject happens at the
    //     CALL SITE: passing a stack-backed slice to a retaining param is a
    //     compile error, because the callee would store the dangling ptr into a
    //     global that outlives the caller's frame.
    //
    // A param can be in BOTH sets (the fn returns it AND stores it to a global):
    // the retained reject at the call site takes precedence (the fn does escape
    // it, regardless of what the caller does with the result). return_slice_defer
    // is borrowed-only (it returns `values`, never stores it) so it is NOT
    // rejected at the call site. See demo/SLICE_ESCAPE_SAFETY_INVESTIGATION.md
    // §6.3 and the ROADMAP's slice-escape Stage 2 entry.
    struct ScriptSig {
        const Type* ret;
        std::vector<const Type*> params;
        std::vector<const DefaultValue*> defaults; // parallel to params; Kind::None = required
        size_t required_count = 0;                 // count of leading non-defaulted params
        std::set<size_t> borrowed_params;  // C5: slice params flowing into the return value
        std::set<size_t> retained_params;  // C5: slice params stored to a global inside the fn
        // GA-SAFE-01b: slice params the fn provably writes through (an element store, compound
        // assignment or ++/-- through the param or an alias, or passing it on to a callee that
        // does), and the ones it MAY write through (reaches a native, fn handle, lambda,
        // indirect / cross-module call, or escapes: stored, returned, handed to a borrower).
        std::set<size_t> written_params, may_write_params;
    };
    std::unordered_map<std::string, ScriptSig> script_sigs;
    std::unordered_set<std::string> namespace_names;  // Tier 1: namespace names (for Foo::bar resolution)
    std::string current_ns;  // Tier 1: the namespace of the fn currently being checked ("" = top-level)
    size_t fn_err_start = 0;   // errs index where the function being checked began (GA-DIAG-03: dedupe_unknown_errors)
    // The first use of an unknown name or function says it; later uses of the same one in the same function stay quiet.
    // Done after the fact, so the checks that look at errs.size() still see every error as it happens.
    void dedupe_unknown_errors() {
        std::unordered_set<std::string> seen;
        size_t w = fn_err_start;
        for (size_t r = fn_err_start; r < errs.size(); ++r) {
            const std::string& m = errs[r].msg;
            if (m.rfind("undefined name '", 0) == 0 || m.rfind("unknown function '", 0) == 0) {
                const size_t q = m.find('\'', m.find('\'') + 1);
                if (q != std::string::npos && !seen.insert(m.substr(0, q)).second) continue;
            }
            if (w != r) errs[w] = std::move(errs[r]);
            ++w;
        }
        errs.resize(w);
        fn_err_start = errs.size();
    }
    FuncDecl* current_func = nullptr;  // #21: the fn currently being checked (for yield->coroutine marking)

    // owning type store (lives on the Program so it outlives sema + codegen;
    // raw `ty` pointers stashed on AST nodes stay valid until codegen finishes).
    const Type* intern(Type t) {
        const Type** plain = nullptr;
        if (share_number_types && t.struct_name.empty() && !t.is_slice && t.array_len == 0 && !t.elem && t.enum_name.empty() && !t.is_fn_handle && !t.has_recorded_sig &&
            !t.is_cross_module_handle && !t.is_lambda && !t.is_gc_ref && !t.is_error && !t.list_ref && size_t(t.prim) < plain_types.size()) {
            plain = &plain_types[size_t(t.prim)];   // a bare i64, f32, ...: one object for the whole program, not one for every literal
            if (*plain) return *plain;
        }
        prog->type_store.push_back(std::make_shared<Type>(std::move(t)));
        if (plain) *plain = prog->type_store.back().get();
        return prog->type_store.back().get();
    }
    bool share_number_types = false;   // SemaLimits::share_number_types
    std::array<const Type*, size_t(Prim::F64) + 1> plain_types{};

    void sema_err(const std::string& m, uint32_t l, uint32_t c) {
        // GA-DIAG-03: a message that names the poisoned type (`<error>`) is only the echo of an expression that
        // already failed and was reported: drop it. (The checks that look at the operator or the type of a failed
        // operand land here; the guards in the operator paths catch the common ones before they get this far.)
        if (m.find("<error>") != std::string::npos) return;
        errs.push_back({m, l, c});
    }
    // GA-DIAG-03: the type of an expression whose error was just reported. It is
    // compatible with every type (types_compatible / contains_void / operator
    // checks all skip it), so one wrong name gives one error, not ten.
    const Type* err_type() {
        Type t = type_void(); t.is_error = true;
        return intern(std::move(t));
    }
    static bool is_err_ty(const Type* t) { return t && t->is_error; }
    // The program has copied more path nodes than one program may (tc::kMaxClonedPathNodes): said once, and every later access is refused unchecked.
    bool tc_path_budget_said = false;
    bool tc_path_budget_spent(Loc loc) {
        if (tc::cloned_path_nodes() <= tc::kMaxClonedPathNodes) return false;
        if (!tc_path_budget_said) {
            tc_path_budget_said = true;
            sema_err("this program has too many list or array accesses with other accesses inside their indexes; compute the inner indexes into locals first", loc.line, loc.col);
        }
        return true;
    }
    // Non-fatal deprecation notice (the CLI prints these to stderr but still runs).
    void sema_warn(const std::string& m, uint32_t l, uint32_t c) {
        warns.push_back({m, l, c});
    }

    // GA-SAFE-01a: walk an assignment target through FieldExpr / IndexExpr bases. Returns true
    // (with the printed chain and the root name) when the chain roots at a `const` local or
    // global aggregate. Stops at a slice element, a GC-ref base or a deref (not the const object).
    bool const_aggregate_root(const Expr& target, std::string& chain, std::string& root) const {
        const Expr* r = &target;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) {
                if (!fe->base || !fe->base->ty || fe->base->ty->is_gc_ref) return false;
                r = fe->base.get(); continue;
            }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                const Type* bt = ix->base ? ix->base->ty : nullptr;
                // A bounded list element `c[i]` is desugared to `c.items[..c.len][i]`: that slice view
                // is the list's own storage, so look through it to the list path (GA-LANG-14).
                if (bt && bt->is_slice) {
                    auto* lv = ast_as<const ViewExpr*>(ix->base.get());
                    auto* itf = lv && !lv->lo && lv->base ? ast_as<const FieldExpr*>(lv->base.get()) : nullptr;
                    if (!itf || !itf->tc_internal) return false;
                    r = itf; continue;
                }
                if (!bt || bt->is_gc_ref || bt->array_len == 0) return false;
                r = ix->base.get(); continue;
            }
            break;
        }
        auto* id = ast_as<const Ident*>(r);
        if (!id) return false;
        bool is_const = false;
        if (const Var* v = lookup_local_var(id->name)) {
            is_const = v->decl_let && v->decl_let->const_kw;
        } else if (const GlobalVar* gi = find_global_in(id->name, current_gns)) {
            is_const = gi->is_const;
        }
        if (!is_const) return false;
        root = id->name;
        chain = expr_chain_text(target);
        return true;
    }
    static std::string expr_chain_text(const Expr& e) {
        if (auto* id = ast_as<const Ident*>(&e)) {
            if (id->name.rfind("__tc$L", 0) == 0)
                if (const size_t d = id->name.find('$', 6); d != std::string::npos) return id->name.substr(d + 1);
            return id->name;
        }
        if (auto* fe = ast_as<const FieldExpr*>(&e)) {
            if (fe->tc_internal) return expr_chain_text(*fe->base);   // a bounded list's synthesized `items`
            return expr_chain_text(*fe->base) + "." + fe->field;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) return expr_chain_text(*ix->base) + "[...]";
        if (auto* ca = ast_as<const CallExpr*>(&e)) {
            if (ca->name.compare(0, 14, "ember_arr_get_") == 0) return ca->name.substr(14) + "[...]";   // the console's zero-outside read of `name[i]` in shader code
            if (ca->name == "__tc$get") {
                if (ca->receiver) return expr_chain_text(*ca->receiver) + ".get(...)";
                if (!ca->args.empty() && ca->args[0]) return "get(" + expr_chain_text(*ca->args[0]) + ", ...)";
                return "get(...)";
            }
            if (!ca->name.empty() && ca->name.compare(0, 2, "__") != 0)
                return ca->name + "(...)";   // `f(x)[0]`: the call the chain starts at, not a bare `?`
        }
        if (auto* v = ast_as<const ViewExpr*>(&e)) {
            auto* bf = v->base ? ast_as<const FieldExpr*>(v->base.get()) : nullptr;
            if (bf && bf->tc_internal && !v->lo) return expr_chain_text(*v->base);   // list element / view desugar
        }
        if (auto* v = ast_as<const ViewExpr*>(&e))
            return v->base ? expr_chain_text(*v->base) + "[" + (v->lo ? "i" : "") + ".." + (v->hi ? "j" : "") + "]" : "?";
        return "?";
    }

    // GA-SAFE-01b: the const root's name when `e` is a mutable slice VIEW of const storage:
    // `C[..]` whose base chain roots at a const binding, a local carrying such a view, or a
    // ternary of these. "" otherwise.
    // A key or a text of a map is a view of the map's letters. It is kept apart from a view of a stack local only for the wording of
    // the messages below: an author who returns `says[who]` has no stack local in sight.
    static constexpr const char* MAP_VIEW = "a key or a text of a map";
    static constexpr const char* MAP_VIEW_WHY =
        ": it looks into the map's letters, which move when the map changes. Keep the key and read the entry again where it is used, "
        "or copy the letters into a buffer of your own (`u8[..N]`)";
    bool is_map_view(const Expr& e) const { return const_view_source(e) == MAP_VIEW; }
    // A const view put into a struct, list, array or field escapes: plain const data only warns, but a key or a text of a map would
    // let the program write into the map's own letters, so that is an error with the way out.
    void warn_const_view_escape(const Expr& v, const char* where) {
        const std::string cv = const_view_source(v);
        if (cv.empty()) return;
        if (cv == MAP_VIEW)
            sema_err(std::string("cannot keep a key or a text of a map in ") + where + MAP_VIEW_WHY, v.loc.line, v.loc.col);
        else
            sema_warn("const data escapes as a mutable slice ('" + cv + "' is const)", v.loc.line, v.loc.col);
    }
    std::string const_view_source(const Expr& e) const {
        if (auto* v = ast_as<const ViewExpr*>(&e)) {
            const Type* bt = v->base ? v->base->ty : nullptr;
            // A sub-slice of a const view (`s[a..b]` with `s` a const view, or
            // `C[..][1..]`) views the same const storage (GA-LANG-04 x GA-SAFE-01b).
            if (bt && bt->is_slice) return const_view_source(*v->base);
            if (!bt || bt->is_gc_ref || bt->array_len == 0) return "";
            std::string chain, root;
            return const_aggregate_root(*v->base, chain, root) ? root : "";
        }
        if (auto* id = ast_as<const Ident*>(&e)) {
            const Var* lv = lookup_local_var(id->name);
            return lv ? lv->const_view_of : "";
        }
        // GA-SAFE-11: const view read back out of a local aggregate field/element (`a.v`, `xs[0]`, `a.b.v`).
        {
            std::string root_name, path;
            if (extract_local_agg_path(e, root_name, path) && !path.empty()) {
                if (const Var* lv = lookup_local_var(root_name)) {
                    if (path == "[]") {
                        if (!lv->const_view_elem.empty()) return lv->const_view_elem;
                    } else {
                        auto it = lv->const_view_fields.find(path);
                        if (it != lv->const_view_fields.end()) return it->second;
                    }
                }
            }
        }
        // the letters of a map's keys: a key is read, never written (a write would make a lookup miss it)
        if (auto* fe = ast_as<const FieldExpr*>(&e); fe && fe->tc_internal && fe->field == "b") return MAP_VIEW;
        // a text value read from a map (`m[k]`, `get(m, k, d)`) is a view of the same letters, built by sema and not swapped in yet
        if (auto* ix = ast_as<const IndexExpr*>(&e); ix && ix->tc_lowered) return const_view_source(*ix->tc_lowered);
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            if (c->tc_lowered) return const_view_source(*c->tc_lowered);
            // GA-SAFE-11: call-result provenance — a slice returned by a known
            // script function that borrows parameter i views the caller's arg i.
            if (c->ty && c->ty->is_slice) {
                const std::string key = resolve_script_call_key(*c, current_ns);
                if (!key.empty()) {
                    auto it = script_sigs.find(key);
                    if (it != script_sigs.end()) {
                        for (size_t idx : it->second.borrowed_params) {
                            if (idx < c->args.size() && c->args[idx]) {
                                const std::string r = const_view_source(*c->args[idx]);
                                if (!r.empty()) return r;
                            }
                        }
                    }
                }
            }
            return "";
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) {
            std::string a = t->then_e ? const_view_source(*t->then_e) : "";
            return !a.empty() ? a : (t->else_e ? const_view_source(*t->else_e) : "");
        }
        return "";
    }
    // A const view `arg` is passed at 1-based position `pos1` to `label` (already formatted,
    // e.g. "'fill'"). `sig` is the callee's ScriptSig, or null when the body is not visible
    // (native, fn handle, lambda, indirect / cross-module call): never an error, a warning.
    void check_const_view_arg(const Expr& arg, const std::string& label, size_t pos1, const ScriptSig* sig) {
        const std::string root = const_view_source(arg);
        if (root.empty() || pos1 == 0) return;
        const std::string n = std::to_string(pos1);
        if (sig && sig->written_params.count(pos1 - 1))
            sema_err(label + " writes through parameter " + n + "; '" + root + "' is const",
                arg.loc.line, arg.loc.col);
        else if (sig && root == MAP_VIEW && sig->may_write_params.count(pos1 - 1))
            // plain const data only warns here; the letters of a map move and are used again, so a view of them goes only to a function that is
            // seen to read it and nothing else (one that returns its parameter would give the letters back as a slice that can be written)
            sema_err(label + " may write through parameter " + n + " or give it back; " + MAP_VIEW + " goes only to a function that just reads it. "
                "Copy the letters into a buffer of your own (`u8[..N]`) first", arg.loc.line, arg.loc.col);
        else if (!sig || sig->may_write_params.count(pos1 - 1))
            sema_warn(label + " may write through parameter " + n + "; '" + root +
                "' is const (cannot be proven read-only)", arg.loc.line, arg.loc.col);
    }
    // GA-SAFE-11: extract (local_var_name, normalized_path) for FieldExpr/IndexExpr chains
    // rooted at a local variable (`a.v` -> ("a","v"), `xs[0]` -> ("xs","[]"), `a.b.v` -> ("a","b.v")).
    bool extract_local_agg_path(const Expr& e, std::string& root_name, std::string& path) const {
        std::vector<std::string> parts;
        const Expr* r = &e;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) {
                if (fe->tc_internal) return false;
                parts.push_back(fe->field);
                r = fe->base.get();
                continue;
            }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                if (ix->tc_lowered) return false;
                parts.push_back("[]");
                r = ix->base.get();
                continue;
            }
            break;
        }
        auto* id = ast_as<const Ident*>(r);
        if (!id || !lookup_local_var(id->name)) return false;
        root_name = id->name;
        path.clear();
        for (size_t i = parts.size(); i > 0; --i) {
            if (!path.empty()) path.push_back('.');
            path += parts[i - 1];
        }
        return true;
    }
    void record_const_view_path(Var& v, const std::string& path, const std::string& cv) {
        if (cv.empty() || (!path.empty() && cv == MAP_VIEW)) return;
        if (path.empty()) {
            if (v.ty && v.ty->is_slice) v.const_view_of = cv;
        } else if (path == "[]") {
            v.const_view_elem = cv;
        } else {
            v.const_view_fields[path] = cv;
        }
    }
    void collect_const_view_agg(Var& v, const Expr& init, const std::string& prefix = "") {
        if (auto* sl = ast_as<const StructLit*>(&init)) {
            for (const auto& f : sl->fields) {
                if (!f.second) continue;
                const std::string p = prefix.empty() ? f.first : (prefix + "." + f.first);
                if (f.second->ty && f.second->ty->is_slice) {
                    record_const_view_path(v, p, const_view_source(*f.second));
                } else {
                    collect_const_view_agg(v, *f.second, p);
                }
            }
            return;
        }
        if (auto* al = ast_as<const ArrayLit*>(&init)) {
            const std::string p = prefix.empty() ? "[]" : (prefix + ".[]");
            for (const auto& el : al->elements) {
                if (!el) continue;
                if (el->ty && el->ty->is_slice) {
                    record_const_view_path(v, p, const_view_source(*el));
                } else {
                    collect_const_view_agg(v, *el, p);
                }
            }
            return;
        }
        if (auto* id = ast_as<const Ident*>(&init)) {
            const Var* src = lookup_local_var(id->name);
            if (!src || src == &v) return;
            if (!src->const_view_of.empty()) record_const_view_path(v, prefix, src->const_view_of);
            if (!src->const_view_elem.empty()) {
                const std::string p = prefix.empty() ? "[]" : (prefix + ".[]");
                record_const_view_path(v, p, src->const_view_elem);
            }
            for (const auto& kv : src->const_view_fields) {
                const std::string p = prefix.empty() ? kv.first : (prefix + "." + kv.first);
                record_const_view_path(v, p, kv.second);
            }
        }
    }
    // A write through a local that holds a const view: `s[i] = v`, `s[i].f += v`, `s[i]++`,
    // `a.v[i] = v`, `xs[0][i] = v`, `C[..][0] = v`, `C[1..][0] = v`, `s[1..][0] = v`.
    bool const_view_write_root(const Expr& target, std::string& root) const {
        const Expr* r = &target;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) { r = fe->base.get(); continue; }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                if (ix->tc_lowered) break;   // a text of a map is the root (handled separately)
                if (ix->base) {
                    const std::string src = const_view_source(*ix->base);
                    if (!src.empty()) { root = src; return true; }
                }
                r = ix->base.get();
                continue;
            }
            break;
        }
        return false;
    }

    // GA-LANG-16: struct field defaults. Appends a synthesized literal for every field the literal leaves
    // out and that has a default, so the normal field checks (type adaptation) and every back end see
    // an ordinary full struct literal.
    std::unordered_map<std::string, const StructDecl*> struct_decl_map_;
    std::unordered_set<std::string> bad_defaults_;   // "Struct.field": the default was already reported at its declaration
    void fill_struct_defaults(const std::string& struct_name, std::vector<std::pair<std::string, ExprPtr>>& fields, Loc at) {
        if (!prog) return;
        if (struct_decl_map_.empty()) for (auto& sd : prog->structs) struct_decl_map_[sd.name] = &sd;
        auto it = struct_decl_map_.find(struct_name);
        if (it == struct_decl_map_.end()) return;
        for (auto& fd : it->second->fields) {
            if (fd.default_val.kind == DefaultValue::Kind::None) continue;
            bool given = false;
            for (auto& kv : fields) if (kv.first == fd.name) { given = true; break; }
            if (given) continue;
            DefaultValue dv = fd.default_val;
            if (bad_defaults_.count(struct_name + "." + fd.name)) {   // a stand-in of the field's own kind: no second message here
                const Type* ft = fd.ty.get();
                dv = DefaultValue{};
                if (ft && ft->is_bool()) { dv.kind = DefaultValue::Kind::Bool; dv.b = false; }
                else if (ft && ft->is_float()) { dv.kind = DefaultValue::Kind::Float; dv.f = 0; dv.f_is_f32 = ft->prim == Prim::F32; }
                else if (ft && ft->is_slice) { dv.kind = DefaultValue::Kind::String; }
                else { dv.kind = DefaultValue::Kind::Int; dv.i = 0; }
            }
            ExprPtr lit;
            switch (dv.kind) {
            case DefaultValue::Kind::Int:    { auto l = std::make_unique<IntLit>(); l->loc = at; l->v = dv.i; l->wide = dv.wide; lit = std::move(l); break; }
            case DefaultValue::Kind::Float:  { auto l = std::make_unique<FloatLit>(); l->loc = at; l->v = dv.f; l->is_f32 = dv.f_is_f32; lit = std::move(l); break; }
            case DefaultValue::Kind::Bool:   { auto l = std::make_unique<BoolLit>(); l->loc = at; l->v = dv.b; lit = std::move(l); break; }
            case DefaultValue::Kind::String: { auto l = std::make_unique<StringLit>(); l->loc = at; l->s = dv.s; lit = std::move(l); break; }
            default: break;
            }
            if (lit) fields.emplace_back(fd.name, std::move(lit));
        }
    }

    // GA-LANG-16: `{value:spec}` in an f-string. spec = [<|>] [0] [width] [.prec] [type], type one of
    // x X b o d (integers) or ? (a typed enum: the variant name). The parser hands the spec over as a
    // second argument (a string literal). The call is rewritten in place into calls of the string
    // extension's existing natives, so a program without a spec pays nothing and every back end
    // sees ordinary native calls.
    const Type* check_fstring_spec(CallExpr& c, Expr& e, const Type* it) {
        auto fail = [&](const std::string& m) { sema_err(m, c.loc.line, c.loc.col); e.ty = err_type(); return e.ty; };
        auto* spec_lit = ast_as<StringLit*>(c.args[1].get());
        const std::string spec = spec_lit ? spec_lit->s : std::string();
        char align = 0, type = 0; bool zero = false; int64_t width = 0, prec = -1;
        size_t k = 0;
        if (k < spec.size() && (spec[k] == '<' || spec[k] == '>' || spec[k] == '^')) align = spec[k++];
        if (align == '^') return fail("f-string `^` (centre) is not available: use `<` or `>` with a width, like `{x:>8}`");
        if (k < spec.size() && spec[k] == '0') { zero = true; ++k; }
        while (k < spec.size() && std::isdigit((unsigned char)spec[k])) { width = width * 10 + (spec[k++] - '0'); if (width > 4096) return fail("f-string width is too large (at most 4096)"); }
        if (k < spec.size() && spec[k] == '.') {
            ++k; prec = 0; bool any = false;
            while (k < spec.size() && std::isdigit((unsigned char)spec[k])) { prec = prec * 10 + (spec[k++] - '0'); any = true; if (prec > 12) return fail("f-string precision is too large (at most 12 decimals)"); }
            if (!any) return fail("f-string precision needs digits: `{x:.2}`");
        }
        if (k < spec.size()) type = spec[k++];
        if (k != spec.size() || (type && !std::strchr("xXbod?", type)))
            return fail("f-string format `{value:" + spec + "}` is not understood: write `[<|>][0][width][.digits][x|X|b|o|d|?]`, like `{x:.2}`, `{n:x}`, `{name:>8}` or `{dir:?}`");
        if (align && width == 0)
            return fail(std::string("f-string `") + align + "` needs a width: write `{value:" + align + "8}`, where 8 is the number of characters to fill");
        auto mk = [&](const char* name, std::vector<ExprPtr> args) -> ExprPtr {
            auto cit = natives->find(name);
            if (cit == natives->end()) { sema_err("f-strings are not available here: this host has no string extension (no native '" + std::string(name) + "'); in a console cart draw the parts one after another with text(\"...\") and num(value)", c.loc.line, c.loc.col); return nullptr; }
            auto call = std::make_unique<CallExpr>();
            call->loc = c.loc; call->name = name; call->is_native = true;
            call->native_fn = cit->second.fn_ptr; call->native_binding_name = cit->first;
            call->args = std::move(args);
            call->ty = intern(cit->second.ret);
            return call;
        };
        auto lit_int = [&](int64_t v) { auto l = std::make_unique<IntLit>(); l->loc = c.loc; l->v = v; l->ty = intern(type_i64()); return ExprPtr(std::move(l)); };
        auto lit_bool = [&](bool v) { auto l = std::make_unique<BoolLit>(); l->loc = c.loc; l->v = v; l->ty = &type_bool(); return ExprPtr(std::move(l)); };
        ExprPtr val = std::move(c.args[0]);
        c.args.clear();
        const bool is_str = it && ((it->prim == Prim::I64 && it->struct_name == "string") || (it->is_slice && it->elem && it->elem->prim == Prim::U8));
        const bool is_int = it && is_num_int(it) && !it->is_bool() && it->enum_name.empty();
        const bool is_enum = it && !it->enum_name.empty();
        const bool is_flt = it && it->is_float();
        ExprPtr out;
        bool numeric_default_right = false;   // numbers align right unless told otherwise; text aligns left
        if (type == '?') {
            if (!is_enum) return fail("`:?` prints the name of an enum variant; this value is " + (it ? it->to_string() : std::string("?")) + " (leave `:?` out)");
            std::string table;
            for (auto& en : prog->enums) {
                if (en.name != it->enum_name) continue;
                for (auto& v : en.variants) table += (table.empty() ? "" : ";") + std::to_string(v.resolved) + "=" + v.name;
                break;
            }
            auto tl = std::make_unique<StringLit>(); tl->loc = c.loc; tl->s = table;
            check_expr(*tl, intern(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))));
            std::vector<ExprPtr> a; a.push_back(std::move(val)); a.push_back(std::move(tl));
            out = mk("string_from_enum", std::move(a));
        } else if (is_int || is_enum) {
            if (prec >= 0) return fail("f-string precision `.N` is for floats; this value is " + it->to_string());
            const int64_t base = (type == 'x' || type == 'X') ? 16 : type == 'b' ? 2 : type == 'o' ? 8 : 10;
            numeric_default_right = true;
            if (is_enum && type) return fail("an enum value prints as a number with `{x}` or as its variant name with `{x:?}`");
            if (base == 10 && !zero && width == 0 && !type) {
                // `{n:d}` alone: the plain conversion
                const bool u = it->is_uint() && natives->count("string_from_u64");
                std::vector<ExprPtr> a; a.push_back(std::move(val));
                out = mk(u ? "string_from_u64" : "string_from_i64", std::move(a));
            } else {
                std::vector<ExprPtr> a; a.push_back(std::move(val)); a.push_back(lit_int(base));
                const bool left = align == '<';
                a.push_back(lit_int(left ? 0 : width)); a.push_back(lit_bool(zero && !left));
                out = mk("string_format_i64", std::move(a));
                if (out && type == 'X') { std::vector<ExprPtr> u; u.push_back(std::move(out)); out = mk("string_to_upper", std::move(u)); }
            }
        } else if (is_flt) {
            if (type) return fail(std::string("f-string type `") + type + "` is for integers; a float takes `.N` for decimals, like `{x:.2}`");
            if (zero) return fail("`0` padding works on integers; pad a float with a width, like `{x:>8.2}` (write `{x:8.2}`)");
            numeric_default_right = true;
            if (prec >= 0) {
                ExprPtr v64 = std::move(val);
                if (it->prim == Prim::F32) {
                    auto cast = std::make_unique<CastExpr>(); cast->loc = c.loc; cast->operand = std::move(v64);
                    cast->to = std::make_shared<Type>(type_f64()); cast->ty = intern(type_f64());
                    v64 = std::move(cast);
                }
                std::vector<ExprPtr> a; a.push_back(std::move(v64)); a.push_back(lit_int(prec));
                out = mk("string_format_f64", std::move(a));
            } else {
                std::vector<ExprPtr> a; a.push_back(std::move(val));
                out = mk(it->prim == Prim::F32 ? "string_from_f32" : "string_from_f64", std::move(a));
            }
        } else if (is_str || (it && it->is_bool())) {
            if (type || prec >= 0 || zero) return fail("a text or bool value takes only an alignment and a width, like `{name:>8}`");
            std::vector<ExprPtr> a; a.push_back(std::move(val));
            out = mk(is_str ? ((it->prim == Prim::I64 && it->struct_name == "string") ? "string_identity" : "string_from_slice") : "string_from_bool", std::move(a));
        } else {
            return fail("cannot interpolate a value of type '" + (it ? it->to_string() : std::string("?")) + "' into an f-string");
        }
        if (!out) { e.ty = err_type(); return e.ty; }
        // width / alignment of the finished text (integers already did their own right alignment)
        const bool padded_by_native = (is_int || is_enum) && type != '?' && align != '<' && (zero || width > 0 || type);
        if (width > 0 && !padded_by_native && !(zero && (is_int || is_enum))) {
            const bool right = align == '>' || (align == 0 && numeric_default_right);
            std::vector<ExprPtr> a; a.push_back(std::move(out)); a.push_back(lit_int(width)); a.push_back(lit_int(' '));
            out = mk(right ? "string_pad_left" : "string_pad_right", std::move(a));
            if (!out) { e.ty = err_type(); return e.ty; }
        }
        auto* oc = static_cast<CallExpr*>(out.get());
        c.name = oc->name; c.is_native = true; c.native_fn = oc->native_fn; c.native_binding_name = oc->native_binding_name;
        c.args = std::move(oc->args);
        e.ty = oc->ty;
        return e.ty;
    }

    // GA-LANG-07 stage 2: checks the items of one switch case / match arm (`v`, `a | b`, `lo..=hi`).
    // `cover` collects the closed intervals the unguarded arms handled so far (for "can never match"
    // and for integer exhaustiveness), `covered` the single values (enum / bool exhaustiveness).
    struct PatCover {   // kept sorted and merged, so that a switch of 40,000 cases does not look at all earlier ones for each (it took 8 s)
        std::map<int64_t, int64_t> iv;   // first -> last, no two touch
        std::unordered_set<int64_t> guarded;   // single values whose arm has a condition: not handled, but named in the message
        bool has(int64_t lo, int64_t hi) const {
            auto it = iv.upper_bound(lo);
            return it != iv.begin() && (--it)->second >= hi;
        }
        void add(int64_t lo, int64_t hi) {
            auto it = iv.upper_bound(lo);
            if (it != iv.begin()) { auto p = std::prev(it); if (p->second >= lo || p->second + 1 == lo) { lo = p->first; hi = std::max(hi, p->second); iv.erase(p); } }
            while (it != iv.end() && (it->first <= hi || it->first - 1 == hi)) { hi = std::max(hi, it->second); it = iv.erase(it); }
            iv[lo] = hi;
        }
    };
    void check_pat_items(ExprPtr& first, ExprPtr& first_hi, std::vector<PatAlt>& alts, const Type* subj_ty,
                         bool guarded, bool is_match, PatCover& cover, std::vector<int64_t>& covered,
                         bool& new_form) {
        const bool is_range_subject = is_num_int(subj_ty) && subj_ty->enum_name.empty() && !subj_ty->is_bool();
        const bool multi = !alts.empty() || first_hi;
        if (multi) new_form = true;
        const char* what = is_match ? "match pattern" : "case value";
        auto lit_of = [&](Expr& e, int64_t& out) {
            if (auto* il = ast_as<IntLit*>(&e)) { out = il->v; return true; }
            if (auto* bl = ast_as<BoolLit*>(&e)) { out = bl->v ? 1 : 0; return true; }
            return false;
        };
        // The name of a constant whose value is a whole number known here stands for that value. False when it was refused.
        auto named = [&](ExprPtr& x) {
            auto* id = ast_as<Ident*>(x.get());
            int64_t v = 0;
            if (!id || !resolve_const_index_ident(*id, v)) return true;
            const Type* ct = lookup_var(id->name);
            if (ct && !ct->enum_name.empty() && ct->enum_name != subj_ty->enum_name) {
                sema_err(std::string(what) + " type mismatch (" + (is_match ? "match" : "switch") + " on " + subj_ty->to_string() + ", '" + id->name + "' is " +
                         ct->to_string() + ")", x->loc.line, x->loc.col);
                return false;
            }
            auto lit = std::make_unique<IntLit>();
            lit->loc = x->loc; lit->v = v; lit->computed = true;
            x = std::move(lit);
            return true;
        };
        auto one = [&](ExprPtr& lo, ExprPtr& hi) {
            int64_t a = 0, b = 0;
            if (!named(lo) || (hi && !named(hi))) return;
            if (!lit_of(*lo, a)) {
                sema_err(std::string(what) + " must be a literal constant (a number, `-number`, true or false" +
                         (is_match ? ", an enum variant" : "") + ") or the name of a const that is a whole number; a variable or an expression is not allowed here",
                         lo->loc.line, lo->loc.col);
                return;
            }
            const Type* pt = check_expr(*lo, subj_ty);
            // GA-DIAG-05: a value outside the switch type's range can never match
            auto out_of_range = [&](Expr& ex) {
                auto* il = ast_as<IntLit*>(&ex);
                if (!il || il->wide || !is_num_int(subj_ty) || !subj_ty->enum_name.empty() ||
                    !subj_ty->struct_name.empty() || int_value_fits(il->v, subj_ty->prim)) return false;
                std::string rlo, rhi; int_range(subj_ty, rlo, rhi);
                sema_err(std::string(is_match ? "pattern " : "case ") + std::to_string(il->v) + " can never match: the " +
                    (is_match ? "match" : "switch") + " value is " + subj_ty->to_string() + " (it holds " + rlo + " to " + rhi +
                    "); remove this " + (is_match ? "pattern or match" : "case or switch") + " on a wider type", ex.loc.line, ex.loc.col);
                return true;
            };
            if (out_of_range(*lo)) return;
            if (!pt->same(*subj_ty) && !(is_num_int(pt) && is_num_int(subj_ty)))
                sema_err(std::string(what) + " type mismatch (" + (is_match ? "match" : "switch") + " on " + subj_ty->to_string() +
                         ", " + (is_match ? "pattern" : "case") + " is " + pt->to_string() + ")", lo->loc.line, lo->loc.col);
            b = a;
            if (hi) {
                if (!is_range_subject) {
                    sema_err("a range pattern needs an integer subject (this one is " + subj_ty->to_string() +
                             "); for an enum or bool list the values with |, like `A | B =>`", hi->loc.line, hi->loc.col);
                    return;
                }
                if (!lit_of(*hi, b)) {
                    sema_err("the end of a range pattern must be a literal constant or the name of a const that is a whole number", hi->loc.line, hi->loc.col);
                    return;
                }
                const Type* ht = check_expr(*hi, subj_ty);
                if (out_of_range(*hi)) return;
                if (!ht->same(*subj_ty) && !(is_num_int(ht) && is_num_int(subj_ty)))
                    sema_err(std::string(what) + " type mismatch (" + (is_match ? "match" : "switch") + " on " + subj_ty->to_string() +
                             ", range end is " + ht->to_string() + ")", hi->loc.line, hi->loc.col);
                if (a > b) {
                    sema_err("this range is empty (" + std::to_string(a) + "..=" + std::to_string(b) +
                             " matches nothing): write the smaller number first, like `" +
                             std::to_string(b) + "..=" + std::to_string(a) + "`", lo->loc.line, lo->loc.col);
                    return;
                }
            }
            if (!guarded && cover.has(a, b)) {
                const std::string desc = hi ? std::to_string(a) + "..=" + std::to_string(b) : std::to_string(a);
                const std::string msg = std::string("this ") + (is_match ? "pattern" : "case") + " can never match: " + desc +
                    " is already handled by an earlier " + (is_match ? "arm" : "case") + " (remove it or reorder the " +
                    (is_match ? "arms" : "cases") + ")";
                if (multi) sema_err(msg, lo->loc.line, lo->loc.col); else sema_warn(msg, lo->loc.line, lo->loc.col);
            }
            if (!guarded) {
                cover.add(a, b);
                if (!hi) covered.push_back(a);
            } else if (!hi) cover.guarded.insert(a);
        };
        one(first, first_hi);
        for (auto& a : alts) one(a.lo, a.hi);
    }
    // The part of an integer type no unguarded arm covers, in words ("" = fully covered / not analysed).
    std::string uncovered_ints(const Type* subj_ty, const PatCover& cover, bool& fully) const {
        fully = false;
        if (!is_num_int(subj_ty) || !subj_ty->enum_name.empty() || subj_ty->is_bool()) return "";
        int64_t tlo = 0, thi = 0;
        switch (subj_ty->prim) {
        case Prim::I8: tlo = -128; thi = 127; break;
        case Prim::I16: tlo = -32768; thi = 32767; break;
        case Prim::I32: tlo = INT32_MIN; thi = INT32_MAX; break;
        case Prim::I64: tlo = INT64_MIN; thi = INT64_MAX; break;
        case Prim::U8: tlo = 0; thi = 255; break;
        case Prim::U16: tlo = 0; thi = 65535; break;
        case Prim::U32: tlo = 0; thi = int64_t(UINT32_MAX); break;
        default: return "other values";   // u64: not analysed
        }
        std::string out; int n = 0;
        auto gap = [&](int64_t a, int64_t b) {
            if (++n > 3) return;
            if (!out.empty()) out += ", ";
            out += (a == b) ? std::to_string(a) : (a == tlo ? "up to " + std::to_string(b)
                   : b == thi ? std::to_string(a) + " and above" : std::to_string(a) + ".." + std::to_string(b));
        };
        int64_t at = tlo; bool done = false;
        for (const auto& iv : cover.iv) {
            if (done) break;
            if (iv.second < at) continue;
            if (iv.first > at) gap(at, iv.first - 1);
            if (iv.second >= thi) { done = true; break; }
            at = iv.second + 1;
        }
        if (!done) gap(at, thi);
        if (out.empty()) fully = true;
        return out;
    }

    // What an arm-returning match/switch leaves unhandled, for "not all paths return a value".
    // Set where the statement is checked, used when the function (or lambda) body ends in it.
    const void* nonret_stmt = nullptr;
    std::string nonret_hint;
    std::string nonret_text(const Type* subj_ty, const std::vector<int64_t>& covered, const PatCover& cover,
                            bool is_match) const {
        const std::unordered_set<int64_t> known(covered.begin(), covered.end());
        auto has = [&](int64_t v) { return known.count(v) != 0; };
        const std::string what = is_match ? "match" : "switch";
        const std::string fix = is_match ? "add the missing arms or a '_' arm" : "add the missing cases or a default";
        std::string missing;
        auto add = [&](const std::string& n) { missing += (missing.empty() ? "" : ", ") + n; };
        if (!subj_ty->enum_name.empty()) {
            bool zero = false;
            for (auto& e : prog->enums) {
                if (e.name != subj_ty->enum_name) continue;
                for (auto& v : e.variants) { if (v.resolved == 0) zero = true; if (!has(v.resolved)) add(cover.guarded.count(v.resolved) ? v.name + " (its arm has a condition)" : v.name); }
                break;
            }
            if (!missing.empty())
                return "the " + what + " on enum '" + subj_ty->enum_name + "' does not handle " + missing + "; " + fix;
            if (!zero)
                return "the " + what + " on enum '" + subj_ty->enum_name + "' handles every variant, but a zeroed value of it is "
                       "no variant; " + std::string(is_match ? "add a '_' arm" : "add a default");
            return "";
        }
        if (subj_ty->is_bool()) {
            if (!has(0)) add("false");
            if (!has(1)) add("true");
            if (missing.empty()) return "";
            return "the " + what + " on bool does not handle " + missing + "; " + fix;
        }
        bool full = false;
        const std::string gaps = uncovered_ints(subj_ty, cover, full);
        if (gaps.empty()) return "";
        return "the " + what + " on " + subj_ty->to_string() + " does not handle " + gaps + "; " +
               (is_match ? "add a '_' arm" : "add a default");
    }
    // GA-LANG-07 stage 1: a switch/match on a typed enum or bool with no
    // default / '_' arm that leaves variants uncovered gets a WARNING (never an
    // error). `covered` holds the literal values of the unguarded arms.
    void warn_nonexhaustive(const Type* subj_ty, const std::vector<int64_t>& covered,
                            bool is_match, uint32_t line, uint32_t col) {
        const std::unordered_set<int64_t> known(covered.begin(), covered.end());
        auto has = [&](int64_t v) { return known.count(v) != 0; };
        std::string missing;
        auto add = [&](const std::string& n) { missing += (missing.empty() ? "" : ", ") + n; };
        const bool is_enum = !subj_ty->enum_name.empty();
        std::string subject;
        if (is_enum) {
            for (auto& e : prog->enums) {
                if (e.name != subj_ty->enum_name) continue;
                for (auto& v : e.variants) if (!has(v.resolved)) add(v.name);
                break;
            }
            subject = "enum '" + subj_ty->enum_name + "'";
        } else if (subj_ty->is_bool()) {
            if (!has(0)) add("false");
            if (!has(1)) add("true");
            subject = "bool";
        } else {
            return;
        }
        if (missing.empty()) return;
        const bool multi = missing.find(',') != std::string::npos;
        if (is_match) {
            sema_warn("match on " + subject + " is not exhaustive: missing " +
                 (is_enum ? "variant(s) " : "") + missing + "; add the " +
                 (is_enum ? "arm(s)" : (multi ? "arms" : "arm")) + " or a '_' arm", line, col);
        } else {
            sema_warn("switch on " + subject + " has no default and does not cover " +
                 (is_enum ? "variant(s) " : "") + missing + "; add the " +
                 (is_enum ? "case(s)" : (multi ? "cases" : "case")) + " or a default", line, col);
        }
    }

    // The place of a name in the scope of that depth, or -1. A scope with many names gets an index (a function with 50,000 variables took 6 s to look
    // through them); names are only ever added to a scope, and push_scope empties the index of its depth, as does whoever puts other scopes in their place.
    struct BigScope { std::unordered_map<std::string, uint32_t> at; size_t done = 0; };
    mutable std::vector<BigScope> big_scopes;
    int find_in_scope(size_t depth, const std::string& n) const {
        const auto& sc = scopes[depth];
        if (sc.size() <= 64) {
            for (size_t i = 0; i < sc.size(); ++i) if (sc[i].name == n) return int(i);
            return -1;
        }
        if (big_scopes.size() <= depth) big_scopes.resize(depth + 1);
        BigScope& b = big_scopes[depth];
        for (; b.done < sc.size(); ++b.done) b.at.emplace(sc[b.done].name, uint32_t(b.done));
        const auto it = b.at.find(n);
        return it == b.at.end() ? -1 : int(it->second);
    }
    // Returns the scope-stack record itself (type, constness, provenance), or
    // nullptr if `n` isn't a local/param.
    const Var* lookup_local_var(const std::string& n) const {
        for (size_t i = scopes.size(); i-- > 0;)
            if (const int at = find_in_scope(i, n); at >= 0) return &scopes[i][size_t(at)];
        return nullptr;
    }
    Var* lookup_local_var(const std::string& n) { return const_cast<Var*>(static_cast<const Checker*>(this)->lookup_local_var(n)); }

    // GA-DIAG-03: the names an author could have meant, for "did you mean". All searches of one compile share one allowance (suggest.hpp).
    ember::NameSearch name_search;
    std::string found_near() {   // "; did you mean 'x'?" or "", after the known names were offered
        std::sort(name_search.near.begin(), name_search.near.end());
        name_search.near.erase(std::unique(name_search.near.begin(), name_search.near.end()), name_search.near.end());
        const std::string n = name_search.near.empty() ? std::string() : ember::suggest_nearest(name_search.name, name_search.near);
        return n.empty() ? std::string() : "; did you mean '" + n + "'?";
    }
    // Among the locals and globals in scope.
    std::string did_you_mean_var(const std::string& name) {
        if (!name_search.start(name)) return std::string();
        for (const auto& sc : scopes) for (const auto& v : sc)
            if (v.name.rfind("__", 0) != 0 && !v.from_outer_frame) name_search.offer(v.name);
        const std::string ns = current_gns.empty() ? std::string() : current_gns + "::";
        for (const auto& kv : globals) {
            const std::string_view k = kv.first;
            if (!ns.empty() && k.substr(0, ns.size()) == ns) name_search.offer(k.substr(ns.size()));
            else if (k.find("::") == std::string_view::npos) name_search.offer(k);
        }
        return found_near();
    }
    // Among the functions (script, then natives) callable by a bare name from the current namespace.
    std::string did_you_mean_fn(const std::string& name) {
        if (!name_search.start(name)) return std::string();
        const std::string ns = current_ns.empty() ? std::string() : current_ns + "::";
        if (script_slots) for (const auto& kv : *script_slots) {
            const std::string_view k = kv.first;
            if (k.substr(0, 2) == "__") continue;
            if (!ns.empty() && k.substr(0, ns.size()) == ns) name_search.offer(k.substr(ns.size()));
            else if (k.find("::") == std::string_view::npos) name_search.offer(k);
        }
        if (natives) for (const auto& kv : *natives)
            if (kv.first.rfind("__", 0) != 0 && kv.first.find("::") == std::string::npos) name_search.offer(kv.first);
        for (const auto& sc : scopes) for (const auto& v : sc)    // a local that holds a function
            if (v.ty && (v.ty->is_fn_handle || v.ty->is_lambda) && !v.from_outer_frame) name_search.offer(v.name);
        name_search.offer("assert");   // the built-in statement form (`asert(x)` -> did you mean 'assert'?)
        return found_near();
    }
    // Among the names of a list (the fields of a structure, the variants of an enum).
    std::string did_you_mean(const std::string& name, const std::vector<std::string>& cands) {
        if (!name_search.start(name)) return std::string();
        for (const auto& c : cands) name_search.offer(c);
        return found_near();
    }
    const Type* lookup_var(const std::string& n) {
        if (const Var* v = lookup_local_var(n)) return v->ty;
        const std::string gk = global_key_in(n, current_gns);
        if (!gk.empty()) return globals.find(gk)->second.ty;
        return nullptr;
    }

    // Does a bare call `name(...)` made inside namespace `ns` reach the native of that name? A weak native yields to `ns::name`.
    // Every place that resolves a bare call asks here, so that they all agree.
    bool bare_call_is_native(const std::string& name, const std::string& ns) const {
        const auto it = natives->find(name);
        if (it == natives->end()) return false;
        return !(it->second.weak && !ns.empty() && script_slots->count(ns + "::" + name));
    }
    // Security repair (K1-NS-HANDLE / lambda decoy / XK-NS-RETAIN /
    // K1-NS-UPGRADE): script fns are keyed by QUALIFIED name everywhere that
    // matters at runtime (script_slots, script_sigs, dispatch). Every lookup of
    // a FuncDecl must use the same key - a bare-name match picks whichever of
    // `N::f` / `f` was declared first and pairs one fn's slot with another's
    // signature, body or borrow/retain facts.
    static std::string fn_key(const FuncDecl& f) {
        return f.ns.empty() ? f.name : f.ns + "::" + f.name;
    }
    // Both lookups go through an index built on first use (sema never adds or
    // removes FuncDecls, so the pointers stay valid). A linear scan here ran
    // once per call / `&f` / lambda in the lambda-upgrade and check passes,
    // quadratic in the number of fns (round 3, RV1 class: ~1 s of compile
    // time at 20,000 one-line fns). The index keeps the scan's FIRST match.
    mutable std::unordered_map<std::string, FuncDecl*> fn_key_index, lambda_body_index;
    mutable bool fn_indexes_built = false;
    void build_fn_indexes() const {
        if (fn_indexes_built) return;
        for (auto& f : prog->funcs) {
            fn_key_index.emplace(fn_key(f), &f);
            if (f.is_lambda && f.ns.empty()) lambda_body_index.emplace(f.name, &f);
        }
        fn_indexes_built = true;
    }
    FuncDecl* find_fn_by_key(const std::string& key) const {
        build_fn_indexes();
        auto it = fn_key_index.find(key);
        return it == fn_key_index.end() ? nullptr : it->second;
    }
    // A LambdaExpr's synthetic body: the parser-generated, top-level is_lambda
    // fn. (validate_declarations also rejects user fn names starting "__".)
    FuncDecl* find_lambda_body(const std::string& synthetic_name) const {
        build_fn_indexes();
        auto it = lambda_body_index.find(synthetic_name);
        return it == lambda_body_index.end() ? nullptr : it->second;
    }
    // The namespace of the fn a pre-pass (borrow/retain, lambda upgrade,
    // constexpr folding, taint pre-scan) is currently walking. Pre-passes run
    // before check_expr rewrites `N::f(...)` / in-namespace bare calls to
    // their qualified names, so they resolve call targets with this context.
    std::string prepass_ns;
    // Namespace used to resolve BARE global names (a global is keyed by its
    // qualified name `Ns::v`; bare `v` in namespace Ns means `Ns::v`, falling
    // back to a top-level `v`). Differs from *_ns only for lambda bodies,
    // whose FuncDecl::ns is empty but which are lexically inside a namespace.
    std::string prepass_gns;
    std::string current_gns;
    static const std::string& gns_of(const FuncDecl& f) { return f.ns.empty() ? f.lex_ns : f.ns; }
    // Canonical globals-map key for the name `n` seen from namespace `ns`:
    // an already-qualified `Ns::v` (or a top-level `v`) is its own key; a bare
    // name inside a namespace resolves to `ns::n` first, then to top-level `n`.
    // Returns "" when no such global exists.
    std::string global_key_in(const std::string& n, const std::string& ns) const {
        if (n.find("::") == std::string::npos && !ns.empty()) {
            std::string q = ns + "::" + n;
            if (globals.count(q)) return q;
        }
        return globals.count(n) ? n : std::string();
    }
    const GlobalVar* find_global_in(const std::string& n, const std::string& ns) const {
        const std::string k = global_key_in(n, ns);
        return k.empty() ? nullptr : &globals.find(k)->second;
    }
    bool is_global_in(const std::string& n, const std::string& ns) const {
        return !global_key_in(n, ns).empty();
    }
    // Resolve a direct same-module script call to its qualified script_slots
    // key, mirroring check_expr's order exactly: `Ns::f` through a namespace
    // alias; otherwise a native wins, then a top-level script fn, then
    // `<ns>::f` for a call made inside namespace `ns`. Returns "" for natives,
    // cross-module / indirect / lambda calls and unknown names. Works both
    // before check_expr (raw parser names) and after it (already-qualified
    // names, is_native set).
    std::string resolve_script_call_key(const CallExpr& c, const std::string& ns) const {
        if (c.is_native || c.is_indirect || c.is_lambda_call || c.name.empty()) return "";
        if (!c.module_alias.empty()) {
            if (!namespace_names.count(c.module_alias)) return "";   // cross-module
            std::string q = c.module_alias + "::" + c.name;
            return script_slots->count(q) ? q : "";
        }
        if (c.root_qualified) {
            if (natives->count(c.name)) return "";
            return script_slots->count(c.name) ? c.name : "";
        }
        if (bare_call_is_native(c.name, ns)) return "";
        // inside namespace M, `f` means M::f first, then the top-level f
        if (!ns.empty() && c.name.find("::") == std::string::npos) {
            std::string q = ns + "::" + c.name;
            if (natives->count(q)) return "";
            if (script_slots->count(q)) return q;
        }
        if (script_slots->count(c.name)) return c.name;
        return "";
    }

    // true iff `t` names a script-declared `struct Name {...}` (as opposed to
    // a built-in handle type like vec3/string, which is also prim=I64 with a
    // struct_name but isn't in `structs` - only script structs go through the
    // by-value calling convention below).
    bool is_registered_struct(const Type* t) const {
        // F32: a by-value struct type is always prim=Void (resolve_type /
        // bind_struct / StructLit all leave it Void); an opaque native handle
        // is prim=I64 with a struct_name. Classify by BOTH so a handle can
        // never take the by-value convention or field access, whatever names
        // a script declares.
        return structs && t && t->prim == Prim::Void && !t->is_slice && t->array_len == 0 &&
               !t->struct_name.empty() && structs->count(t->struct_name) != 0;
    }

    // Opaque named handles and function handles use an integer machine word,
    // but are nominal types.  Only actual, untagged integer types participate
    // in v1's integer compatibility rule.
    static bool is_plain_integer(const Type* t) {
        return t && t->is_int() && !t->is_fn_handle && !t->is_gc_ref && t->struct_name.empty() && t->enum_name.empty();
    }
    // Security audit K1/F3: a fn handle is Prim::I64 (so Type::is_int() is
    // true for it - the emitters rely on that for register class/width), but
    // it is NEVER an integer value at the type level. Every sema gate that
    // means "an integer value" (literal adaptation, arithmetic/bitwise/shift,
    // unary -/~, compound assignment, index, switch/match subjects, constexpr
    // eligibility, param defaults) goes through is_num_int, which excludes
    // fn handles. Typed enums ARE numeric integers here (unlike
    // is_plain_integer, which also excludes them for the widening matrix).
    static bool is_num_int(const Type* t) { return t && t->is_int() && !t->is_fn_handle && !t->is_lambda && !t->is_gc_ref; }
    static bool is_num_int(const std::shared_ptr<Type>& t) { return is_num_int(t.get()); }
    // K1: a "plain scalar" is an integer (including a typed enum), bool or
    // float value - never a fn handle, lambda, slice, fixed array, struct or
    // opaque native handle. These are the only value shapes that may cross a
    // bare `fn` call boundary: with at most MAX_BARE_FN_ARGS of them, a
    // caller/callee arity or int/float disagreement can only produce garbage
    // scalar values, never a forged {ptr,len} slice, env pointer or hidden
    // struct-return pointer.
    static constexpr size_t MAX_BARE_FN_ARGS = 4;
    static bool is_plain_scalar(const Type* t) {
        if (!t || t->is_fn_handle || t->is_lambda || t->is_gc_ref || t->is_slice || t->array_len > 0 ||
            !t->struct_name.empty())
            return false;
        return t->is_int() || t->is_bool() || t->is_float();
    }
    // K1: may a handle of type `t` be coerced INTO a bare `fn` slot? Only a
    // fn handle (never a 16-byte lambda) whose recorded signature is
    // scalar-safe: <= MAX_BARE_FN_ARGS params, each a plain scalar, and a
    // plain-scalar or void return (no struct return = no hidden result
    // pointer). A bare handle stays bare (it was already gated on entry).
    static bool is_scalar_safe_fn_sig(const Type* t) {
        if (!t || !t->is_fn_handle || t->is_lambda) return false;
        if (!t->has_recorded_sig) return true;
        if (t->recorded_params.size() > MAX_BARE_FN_ARGS) return false;
        for (const auto& p : t->recorded_params)
            if (!is_plain_scalar(p.get())) return false;
        if (!t->recorded_ret) return false;
        return t->recorded_ret->is_void() || is_plain_scalar(t->recorded_ret.get());
    }
    bool is_by_value_aggregate(const Type* t) const {
        return t && (t->array_len > 0 || is_registered_struct(t));
    }
    static int int_width(const Type* t) {
        if (!t) return 0;
        switch (t->prim) {
        case Prim::I8: case Prim::U8: return 8;
        case Prim::I16: case Prim::U16: return 16;
        case Prim::I32: case Prim::U32: return 32;
        case Prim::I64: case Prim::U64: return 64;
        default: return 0;
        }
    }
    static bool can_implicitly_convert(const Type* want, const Type* got) {
        if (!want || !got) return false;
        if (want->same(*got)) return true;
        // Tier 1 typed enums (§6.3): enum->backing-int implicit widening. A
        // typed-enum value (enum_name set) flows to a plain integer target
        // when the backing prim widens to (or exactly matches) the target —
        // same signedness, backing width <= target width. The reverse
        // (int->enum) is NOT implicit: is_plain_integer(want) is false for a
        // typed-enum target, so the plain-int matrix below does not accept it.
        if (!got->enum_name.empty() && got->struct_name.empty() && is_plain_integer(want)) {
            return got->is_uint() == want->is_uint() && int_width(got) <= int_width(want);
        }
        // Float widening (docs/spec/TYPE_SYSTEM.md Section 6): f32->f64 is the
        // one lossless implicit float conversion (matches C/Rust). The reverse
        // (f64->f32) is narrowing and stays explicit (`as`); int<->float is
        // never implicit either. Codegen already emits cvtss2sd for the
        // CastExpr this synthesizes (the explicit `f32 as f64` path), so this
        // is purely the sema gate.
        if (got->is_float() && want->is_float() &&
            got->prim == Prim::F32 && want->prim == Prim::F64)
            return true;
        return is_plain_integer(want) && is_plain_integer(got) &&
               want->is_uint() == got->is_uint() && int_width(got) < int_width(want);
    }
    // Migration hints appended to diagnostics (docs/MIGRATING_AUDIT_2026-12.md).
    // Every message that carries one keeps its original text as the prefix.
    static constexpr const char* HINT_STACK_SLICE =
        "; pass a caller-owned buffer (fn fill(out: i64[]) ... let b: i64[3]; fill(b[..])) "
        "or return a slice of a global array or a slice global";
    static constexpr const char* HINT_XMOD_CALLABLE =
        "; compile the modules together with import so handles and lambdas stay in one module, "
        "or pass data (an op code) and match on it inside the callee module";
    // A mismatch between two types of which at least one is a fn handle or
    // lambda: names the declared form that fixes it. "" for any other pair.
    static std::string fn_mismatch_hint(const Type* want, const Type* got) {
        if (!want || !got) return "";
        const bool wf = want->is_fn_handle || want->is_lambda;
        const bool gf = got->is_fn_handle || got->is_lambda;
        if (!wf || !gf) return "";
        if (want->is_lambda && !got->is_lambda)
            return "; a plain function and a lambda are different types: wrap the function in a lambda "
                   "(fn(x: i64) -> i64 { return f(x); }) or make every use the same kind";
        if (want->is_lambda != got->is_lambda)
            return "; a plain function and a lambda are different types: pass &f of a named function "
                   "here, or make every use of this slot a lambda";
        if (want->is_fn_handle && !want->has_recorded_sig && got->has_recorded_sig)
            return "; declare the parameter as " + got->to_string() + " instead of bare fn";
        if (got->is_fn_handle && !got->has_recorded_sig && want->has_recorded_sig)
            return "; a bare fn cannot flow into " + want->to_string() +
                   ": declare the value as " + want->to_string() + " instead of bare fn";
        return "";
    }
    // GA-DIAG-03/-04: "what to write" for a plain number/bool mismatch. Names the
    // conversion an author needs (`as T`, a float spelling, a comparison).
    static std::string conv_hint(const Type* want, const Type* got, const Expr* ex) {
        if (!want || !got || want->is_error || got->is_error) return "";
        auto plain = [](const Type* t) {
            return t->struct_name.empty() && t->enum_name.empty() && !t->is_slice && !t->is_gc_ref &&
                   !t->is_lambda && !t->is_fn_handle && t->array_len == 0 && !t->elem;
        };
        if (!plain(want) || !plain(got)) return "";
        auto num = [](const Type* t) { return t->is_int() || t->is_float(); };
        std::string src = "value";
        if (ex) {
            const std::string t = expr_chain_text(*ex);
            if (t != "?") src = t;
            else if (ast_as<const IntLit*>(ex) || ast_as<const FloatLit*>(ex)) src = "";
            else src = "";   // no short text for it: the hints below use a generic word
        }
        const std::string w = want->to_string();
        if (num(want) && num(got)) {
            if (want->is_float() && got->is_int() && src.empty()) {
                const auto* il = ast_as<const IntLit*>(ex);
                return "; an integer literal is not a float: write it with a decimal point (e.g. " +
                       (il ? std::to_string(il->v) : std::string("3")) + ".0)";
            }
            if (want->is_float() && got->prim == Prim::F64 && got->is_float() && src.empty())
                return "; a float literal is f64 by default: write it with the f suffix (e.g. 0.5f)";
            if (src.empty()) return "; write `(the value) as " + w + "` to convert";
            if (want->is_int() && got->is_float())
                return "; write `" + src + " as " + w + "` (a float is cut toward zero when it becomes an integer)";
            return "; write `" + src + " as " + w + "` to convert (only a widening of the same signedness is implicit)";
        }
        if (want->is_bool() && got->is_int())
            return "; an integer is not a bool: write `" + (src.empty() ? std::string("(the value)") : src) + " != 0`";
        if (want->is_int() && got->is_bool())
            return "; a bool is not a number: write `(" + (src.empty() ? std::string("the condition") : src) + " ? 1 : 0)`";
        return "";
    }
    // Operands of one binary operator have two different types: say which side to convert.
    static std::string operands_hint(const Type* lt, const Type* rt, const BinExpr& b) {
        std::string h = conv_hint(lt, rt, b.rhs.get());
        if (h.empty()) h = conv_hint(rt, lt, b.lhs.get());
        return h;
    }
    static std::string mismatch_hint(const Type* want, const Type* got, const Expr* ex) {
        std::string h = fn_mismatch_hint(want, got);
        // "A" where a character is wanted, 'A' where a text is wanted (GA-LANG-16 character literals)
        if (h.empty() && want && got && ex) {
            const bool got_text = got->is_slice && got->elem && got->elem->prim == Prim::U8;
            const bool want_text = want->is_slice && want->elem && want->elem->prim == Prim::U8;
            if (auto* sl = ast_as<const StringLit*>(ex); sl && got_text && is_num_int(want) && !want->is_bool() && sl->s.size() == 1)
                return "; a text in double quotes is not a character: write it in single quotes, like 'A'";
            if (auto* il = ast_as<const IntLit*>(ex); il && il->is_char && want_text)
                return "; a character in single quotes is not a text: write it in double quotes, like \"A\"";
        }
        if (h.empty() && want && got && want->to_string() == "string" && got->is_slice && got->elem && got->elem->prim == Prim::U8)
            return "; a text of a map (or a `u8[]` buffer) is a `u8[]`, a view of letters, and not a `string` handle: write the "
                   "variable or the parameter as `u8[]`";
        return h.empty() ? conv_hint(want, got, ex) : h;
    }
    static bool types_compatible(const Type* want, const Type* got) {
        if (!want || !got) return false;
        if (want->is_error || got->is_error) return true;   // already reported (GA-DIAG-03)
        if (want->same(*got)) return true;
        // Tier 3 GC refs: untyped `null` (is_gc_ref && !elem) flows into any `*T`.
        if (want->is_gc_ref && got->is_gc_ref && !got->elem) return true;
        if ((want->is_lambda || want->is_fn_handle) && (got->is_lambda || got->is_fn_handle)) {
            // Security audit K1 (F5/F10/F17/F20): a lambda is a 16-byte
            // {slot, env_ptr} value and a fn handle an 8-byte slot. No
            // conversion is ever lowered between them, so they are NEVER
            // interchangeable in a value-flow context (call args, let,
            // assignment, return, struct fields, globals): bridging them
            // shifted every later call argument by one word and let the
            // caller's first argument become the lambda body's env pointer
            // (arbitrary read/write). The legitimate lambda flows are made
            // lambda<->lambda by the upgrade pre-passes (let/global/param).
            if (want->is_lambda != got->is_lambda) return false;
            // K1 bare `fn`: a recorded handle may flow INTO a bare `fn` slot
            // only when its signature is scalar-safe (see
            // is_scalar_safe_fn_sig), whatever module it targets. The
            // reverse (bare -> recorded) is never allowed: it would launder
            // an unchecked target into a checked call site.
            if (want->is_fn_handle && !want->has_recorded_sig)
                return got->is_fn_handle && is_scalar_safe_fn_sig(got);
            if (!want->has_recorded_sig || !got->has_recorded_sig) return false;
            // Cross-module handles are a distinct space from intra-module —
            // don't bridge across that boundary (the cross_module_handles
            // test expects cross != intra even with matching sigs).
            if (want->is_cross_module_handle != got->is_cross_module_handle)
                return false;
            if (want->recorded_params.size() != got->recorded_params.size()) return false;
            for (size_t i = 0; i < want->recorded_params.size(); ++i)
                if (!want->recorded_params[i]->same(*got->recorded_params[i])) return false;
            if (want->recorded_ret && got->recorded_ret)
                return want->recorded_ret->same(*got->recorded_ret);
            return !want->recorded_ret && !got->recorded_ret;
        }
        return false;
    }

    // F19: does every by-value struct the export's signature mentions carry
    // a layout fingerprint equal to the importer's own layout of that name?
    // Returns false (with the offending name) otherwise - including when the
    // importer does not declare the struct at all, or the exporter supplied
    // no fingerprints (e.g. a .em export: the format has no layouts yet).
    bool xmod_struct_identity_ok(const ModuleExport& exp, std::string& bad) const {
        std::unordered_set<std::string> names;
        collect_by_value_struct_names(&exp.ret, names, 0);
        for (const auto& p : exp.params) collect_by_value_struct_names(&p, names, 0);
        for (const auto& n : names) {
            auto it = exp.struct_fingerprints.find(n);
            if (it == exp.struct_fingerprints.end() || !structs ||
                struct_layout_fingerprint(n, *structs) != it->second) {
                bad = n;
                return false;
            }
        }
        return true;
    }

    // K1: arguments of a call through a bare `fn` handle (no recorded
    // signature). Every handle that can reach a bare slot was gated to a
    // scalar-safe signature, so the call site may only pass <= 4 plain
    // scalar arguments: no slice/lambda/struct/handle words can be
    // reinterpreted by the (unknown) callee.
    void check_bare_fn_call_args(CallExpr& c, const char* what) {
        size_t nargs = c.args.size() + (c.receiver ? 1 : 0);
        if (nargs > MAX_BARE_FN_ARGS) {
            std::string form = "fn(";
            for (size_t k = 0; k < nargs; ++k) form += (k ? ", i64" : "i64");
            form += ") -> i64";
            sema_err(std::string("call through ") + what + " passes " + std::to_string(nargs) +
                " args; a call through a bare `fn` handle may pass at most " +
                std::to_string(MAX_BARE_FN_ARGS) + " scalar args (declare the handle as "
                "fn(Args)->Ret to call it with a checked signature); declare the parameter as " +
                form + " (the full signature) instead of bare fn",
                c.loc.line, c.loc.col);
        }
        std::vector<const Type*> arg_types;
        arg_types.reserve(nargs);
        if (c.receiver) arg_types.push_back(check_expr(*c.receiver));
        for (auto& a : c.args) arg_types.push_back(check_expr(*a));
        std::string form = "fn(";
        for (size_t k = 0; k < arg_types.size(); ++k) {
            if (k) form += ", ";
            form += arg_types[k] ? arg_types[k]->to_string() : std::string("?");
        }
        form += ") -> i64";
        auto check_one = [&](ExprPtr& a, const Type* t) {
            if (!is_plain_scalar(t))
                sema_err(std::string("argument of type '") + (t ? t->to_string() : std::string("?")) +
                    "' cannot be passed through " + what + " (only plain integer/bool/float "
                    "arguments may cross a bare `fn` call; declare the handle as fn(Args)->Ret); "
                    "declare the parameter as " + form + " instead of bare fn",
                    a->loc.line, a->loc.col);
            reject_by_ref_lambda_escape(*a);
        };
        size_t idx = 0;
        if (c.receiver) check_one(c.receiver, arg_types[idx++]);
        for (auto& a : c.args) check_one(a, arg_types[idx++]);
    }

    // The single implicit-conversion gate for value-flow contexts.  Legal
    // same-signedness widening is represented by the ordinary typed CastExpr
    // so codegen sees the conversion explicitly; narrowing/signedness changes
    // remain available only through source-level `as`.
    // GA-LANG-06: an expression built only from untyped integer literals with
    // unary - / ~ and the binary operators + - * & | ^ << >> takes the narrow
    // integer type it is used with. The whole tree is folded in i64 first
    // (so `-2147483648` works although 2147483648 alone does not fit i32) and
    // checked against `want`; it then becomes ONE IntLit of that type. A tree
    // that cannot be folded (division, a named const, a typed operand) is
    // left to the ordinary rules. Idempotent: the result is a typed IntLit.
    static bool is_untyped_int_const_tree(const Expr& e, bool& has_op) {
        if (auto* l = ast_as<const IntLit*>(&e))
            return !l->computed && !l->wide && (!l->ty || (l->ty->prim == Prim::I64 && l->ty->enum_name.empty()));
        if (auto* u = ast_as<const UnaryExpr*>(&e)) {
            if (u->op != UnaryExpr::Op::Neg && u->op != UnaryExpr::Op::BitNot) return false;
            has_op = true;
            return is_untyped_int_const_tree(*u->operand, has_op);
        }
        if (auto* b = ast_as<const BinExpr*>(&e)) {
            switch (b->op) {
            case BinExpr::Op::Add: case BinExpr::Op::Sub: case BinExpr::Op::Mul:
            case BinExpr::Op::And: case BinExpr::Op::Or: case BinExpr::Op::Xor:
            case BinExpr::Op::Shl: case BinExpr::Op::Shr:
            case BinExpr::Op::Div: case BinExpr::Op::Mod: break;   // GA-LANG-06: `let d: i8 = 6 / 2`
            default: return false;
            }
            if (b->is_overload) return false;
            has_op = true;
            return is_untyped_int_const_tree(*b->lhs, has_op) && is_untyped_int_const_tree(*b->rhs, has_op);
        }
        return false;
    }
    static bool int_value_fits(int64_t v, Prim p) {
        switch (p) {
        case Prim::U8:  return v >= 0 && v <= 0xFF;
        case Prim::U16: return v >= 0 && v <= 0xFFFF;
        case Prim::U32: return v >= 0 && v <= 0xFFFFFFFFLL;
        case Prim::U64: return v >= 0;
        case Prim::I8:  return v >= -128 && v <= 127;
        case Prim::I16: return v >= -32768 && v <= 32767;
        case Prim::I32: return v >= -2147483648LL && v <= 2147483647LL;
        default: return true;
        }
    }
    static bool tree_has_bitnot(const Expr& e) {
        if (auto* u = ast_as<const UnaryExpr*>(&e))
            return u->op == UnaryExpr::Op::BitNot || tree_has_bitnot(*u->operand);
        if (auto* b = ast_as<const BinExpr*>(&e)) return tree_has_bitnot(*b->lhs) || tree_has_bitnot(*b->rhs);
        return false;
    }
    static int int_bits(const Type* t) {
        switch (t->prim) {
        case Prim::U8: case Prim::I8: return 8;
        case Prim::U16: case Prim::I16: return 16;
        case Prim::U32: case Prim::I32: return 32;
        default: return 64;
        }
    }
    static void int_range(const Type* t, std::string& lo, std::string& hi) {
        const int bits = int_bits(t);
        if (t->is_uint()) { lo = "0"; hi = bits == 64 ? "18446744073709551615" : std::to_string((1ULL << bits) - 1); }
        else { lo = bits == 64 ? "-9223372036854775808" : std::to_string(-(int64_t(1) << (bits - 1)));
               hi = bits == 64 ? "9223372036854775807" : std::to_string((int64_t(1) << (bits - 1)) - 1); }
    }
    // GA-DIAG-04: "300 does not fit u8 (u8 holds 0 to 255); ..." with what to write instead.
    static std::string fit_message(int64_t v, const Type* want, bool bitnot) {
        const Prim p = want->prim;
        const bool uns = want->is_uint();
        int bits = (p == Prim::U8 || p == Prim::I8) ? 8 : (p == Prim::U16 || p == Prim::I16) ? 16 :
                   (p == Prim::U32 || p == Prim::I32) ? 32 : 64;
        const std::string t = want->to_string();
        std::string lo, hi;
        if (uns) { lo = "0"; hi = bits == 64 ? "18446744073709551615" : std::to_string((1ULL << bits) - 1); }
        else { lo = std::to_string(-(int64_t(1) << (bits - 1))); hi = std::to_string((int64_t(1) << (bits - 1)) - 1); }
        std::string m = std::to_string(v) + " does not fit " + t + " (" + t + " holds " + lo + " to " + hi + ")";
        if (bitnot && uns)
            m += "; `~` flips all 64 bits of a plain number, so ~0 is -1 here: write " + hi +
                 " (or `(~0) as " + t + "` to cut it to " + t + ")";
        else if (v < 0 && uns)
            m += "; " + t + " has no negative numbers: use " + lo + " or more, or `(" + std::to_string(v) + ") as " + t + "` to wrap on purpose";
        else if (bits < 64) {
            const uint64_t mask = (1ULL << bits) - 1;
            int64_t w = int64_t(uint64_t(v) & mask);
            if (!uns && (uint64_t(w) >> (bits - 1))) w -= int64_t(1) << bits;
            m += "; use a value from " + lo + " to " + hi + ", or write `(" + std::to_string(v) + ") as " + t +
                 "` to wrap it on purpose (gives " + std::to_string(w) + ")";
        }
        return m;
    }
    // Folds an untyped-literal tree in i64 (one pass), like try_eval_const_i64 but also / and %, and with
    // the counts of << and >> held to 0..63 (a count outside is not folded: the shift check reports it).
    // A divisor of 0 is NOT folded (it must still trap at run time); -1 is, except for MIN / -1.
    static bool fold_untyped_tree(const Expr& e, int64_t& out) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::fold_untyped_tree");
        if (auto* lit = ast_as<const IntLit*>(&e)) { out = lit->v; return true; }
        if (auto* u = ast_as<const UnaryExpr*>(&e)) {
            int64_t v;
            if (!fold_untyped_tree(*u->operand, v)) return false;
            if (u->op == UnaryExpr::Op::Neg) { out = int64_t(uint64_t(0) - uint64_t(v)); return true; }
            if (u->op == UnaryExpr::Op::BitNot) { out = ~v; return true; }
            return false;
        }
        auto* b = ast_as<const BinExpr*>(&e);
        if (!b) return false;
        int64_t l, r;
        if (!fold_untyped_tree(*b->lhs, l) || !fold_untyped_tree(*b->rhs, r)) return false;
        switch (b->op) {
        case BinExpr::Op::Add:
            if (checked::signed_overflows(checked::Op::Add, l, r, 64)) return false;
            out = int64_t(uint64_t(l) + uint64_t(r)); return true;
        case BinExpr::Op::Sub:
            if (checked::signed_overflows(checked::Op::Sub, l, r, 64)) return false;
            out = int64_t(uint64_t(l) - uint64_t(r)); return true;
        case BinExpr::Op::Mul:
            if (checked::signed_overflows(checked::Op::Mul, l, r, 64)) return false;
            out = int64_t(uint64_t(l) * uint64_t(r)); return true;
        case BinExpr::Op::And: out = l & r; return true;
        case BinExpr::Op::Or:  out = l | r; return true;
        case BinExpr::Op::Xor: out = l ^ r; return true;
        case BinExpr::Op::Shl:
            if (r < 0 || r > 63) return false;
            out = int64_t(uint64_t(l) << r); return true;
        case BinExpr::Op::Shr:
            if (r < 0 || r > 63) return false;
            out = (l < 0 && r) ? int64_t(~(~uint64_t(l) >> r)) : int64_t(uint64_t(l) >> r); return true;
        case BinExpr::Op::Div:
        case BinExpr::Op::Mod:
            if (r == 0 || (r == -1 && l == INT64_MIN)) return false;
            out = b->op == BinExpr::Op::Div ? l / r : l % r; return true;
        default: return false;
        }
    }
    // The `/` or `%` node of an untyped literal tree whose divisor folds to 0 (nullptr if none).
    static const Expr* zero_divisor_node(const Expr& e) {
        if (auto* u = ast_as<const UnaryExpr*>(&e)) return zero_divisor_node(*u->operand);
        auto* b = ast_as<const BinExpr*>(&e);
        if (!b) return nullptr;
        if (auto* z = zero_divisor_node(*b->lhs)) return z;
        if (auto* z = zero_divisor_node(*b->rhs)) return z;
        int64_t r;
        if ((b->op == BinExpr::Op::Div || b->op == BinExpr::Op::Mod) && fold_untyped_tree(*b->rhs, r) && r == 0) return b;
        return nullptr;
    }
    // `demand_bare`: a lone literal that does not fit is an error too (check_value
    // is a demand; a BinExpr operand is only a hint, its bare literal keeps the old rules).
    void fold_narrow_const(ExprPtr& slot, const Type* want, bool demand_bare = true) {
        if (!slot || !want || !is_num_int(want) || !want->enum_name.empty() || !want->struct_name.empty() ||
            want->prim == Prim::I64) return;
        bool has_op = false;
        if (!is_untyped_int_const_tree(*slot, has_op)) return;
        if (!has_op && !demand_bare) return;
        int64_t v;
        if (!fold_untyped_tree(*slot, v)) {
            if (const Expr* z = zero_divisor_node(*slot)) {
                sema_err("division by zero in a constant: this always traps; use a divisor other than 0",
                    z->loc.line, z->loc.col);
                auto lit = std::make_unique<IntLit>();      // quiet afterwards: one error, not a type mismatch too
                lit->loc = slot->loc; lit->v = 0; lit->computed = true; lit->ty = want;
                slot = std::move(lit);
            }
            return;
        }
        if (!int_value_fits(v, want->prim)) {
            if (want->prim == Prim::U64 && !has_op) return;   // a bare literal: adapt_int_lit's rule
            sema_err(fit_message(v, want, tree_has_bitnot(*slot)), slot->loc.line, slot->loc.col);
        } else if (!has_op) return;   // a bare literal that fits: adapt_int_lit does it
        // fits: ONE typed literal; does not fit: the same, so no second "type mismatch" follows
        auto lit = std::make_unique<IntLit>();
        lit->loc = slot->loc; lit->v = v; lit->computed = true; lit->ty = want;
        slot = std::move(lit);
    }

    const Type* check_value(ExprPtr& slot, const Type* want, bool allow_struct_ret_call = false) {
        fold_narrow_const(slot, want);
        const Type* got = check_expr(*slot, want, allow_struct_ret_call);
        tc_swap(slot);   // GA-LANG-14: a handled len / cap builtin call becomes its lowered node
        // Integer literals retain contextual adaptation (including a fitting
        // literal's signedness); non-literal values obey widening-only.
        if (ast_as<IntLit*>(slot.get()) && want && want->same(*got)) return got;
        if (!can_implicitly_convert(want, got)) return got;
        if (!want->same(*got)) {
            auto cast = std::make_unique<CastExpr>();
            cast->loc = slot->loc; cast->operand = std::move(slot);
            cast->to = std::make_shared<Type>(*want); cast->ty = intern(*want);
            slot = std::move(cast);
            return slot->ty;
        }
        return got;
    }

    // A struct-by-value call argument may be (a) a bare local variable, (b)
    // a struct literal of the matching struct type, or (c) a call whose own
    // return type is the matching struct (a struct-returning call used
    // directly as an argument). Cases (b)/(c) have no single source frame
    // address, so codegen (CG::eval's CallExpr struct-arg stash) materializes
    // them into a compiler-hidden temp frame slot first, then copies that
    // temp's bytes into the arg stash - reusing the existing hidden-pointer /
    // arg-copy machinery. A genuinely-mismatched shape (wrong struct, scalar
    // where a struct is expected) is still rejected - by types_compatible for
    // the wrong struct / scalar case above, and here for any other aggregate
    // expression (e.g. a field access) that isn't one of the three allowed
    // forms. arg.ty is already populated by the check_value(arg, want) call
    // that runs immediately before this.
    void check_struct_arg_shape(const Expr& arg, const Type* want) {
        if (!is_registered_struct(want)) return;
        // Any expression whose type is the wanted struct: a local, a field, an
        // element, a call, a ternary, a struct literal. The backends copy any
        // struct-valued place or call into the argument stash (a value, never
        // an alias), so the callee writing its parameter cannot touch the source.
        if (arg.ty && is_registered_struct(arg.ty) && arg.ty->struct_name == want->struct_name) return;
        sema_err("a struct-by-value argument (type '" + want->struct_name + "') must be a value of type '" +
            want->struct_name + "'", arg.loc.line, arg.loc.col);
    }

    void reject_large_native_aggregate(const Type* want, const Loc& loc) {
        if (!is_registered_struct(want)) return;
        auto it = structs->find(want->struct_name);
        // The Win64 ABI passes structs >8 bytes by hidden pointer (caller
        // allocates, passes ptr in first arg slot, callee fills). Ember's
        // codegen already implements this for script structs. Host-registered
        // structs (registered via register_struct) also use this path.
        // Limit: 128 bytes (enough for Mat4 = 64 bytes, with room for larger).
        if (it != structs->end() && it->second.size > 128)
            sema_err("native by-value argument '" + want->struct_name + "' is " +
                std::to_string(it->second.size) + " bytes; maximum is 128 bytes",
                loc.line, loc.col);
    }

    // --- Tier 1 enums (docs/planning/plan_ENUMS.md) ---
    //
    // Pass 1.4 (typed-enum registration, §6): BEFORE resolve_type runs, scan
    // every enum and register the typed ones (those with a `: type` backing
    // declaration). For each typed enum we validate the backing type is an
    // integer primitive, then cache (name -> backing Prim) and the interned
    // typed-enum Type (prim=backing, struct_name="", enum_name=name). This
    // MUST precede resolve_type so a `let c: Color` annotation resolves to
    // the typed enum type instead of the opaque-handle I64 the untyped path
    // would produce (a typed enum name is not in the StructLayoutTable).
    void register_typed_enums() {
        for (auto& e : prog->enums) {
            if (e.is_payload()) {
                // GA-LANG-13: payload enum (tagged union). Tag defaults to i32.
                if (e.backing_type) {
                    const Type* bt = e.backing_type.get();
                    if (!bt || !is_num_int(bt) || !bt->struct_name.empty() ||
                        bt->is_slice || bt->array_len > 0 || bt->is_gc_ref ||
                        bt->is_fn_handle || bt->is_lambda) {
                        sema_err("payload enum '" + e.name + "' backing type must be an integer (i8/i16/i32/i64/u8/u16/u32/u64)",
                            e.loc.line, e.loc.col);
                    }
                }
                payload_enum_names.insert(e.name);
                continue;
            }
            if (!e.is_typed()) continue;
            const Type* bt = e.backing_type.get();
            if (!bt || !is_num_int(bt) || !bt->struct_name.empty()) {
                sema_err("enum '" + e.name + "' backing type must be an integer (i8/i16/i32/i64/u8/u16/u32/u64)",
                    e.loc.line, e.loc.col);
                continue;
            }
            typed_enum_backing[e.name] = bt->prim;
            Type t = make_prim(bt->prim);
            t.enum_name = e.name;
            typed_enum_types[e.name] = intern(std::move(t));
        }
    }
    // Range (min,max) for a signed/unsigned integer Prim, used to range-check
    // enum variant values against the enum's backing type (i32 for untyped,
    // the declared backing for typed). Returns true iff `v` fits.
    // A decimal literal above INT64_MAX (`wide`) holds its unsigned bits in `v`, so
    // `try_eval_const_i64` alone would wrap it for non-u64 enum backing types.
    // Permit `-9223372036854775808` (exact INT64_MIN) for `i64`, and bare wide
    // literals for `u64`.
    static const IntLit* find_bad_wide_lit(const Expr& e, Prim backing) {
        if (auto* u = ast_as<const UnaryExpr*>(&e)) {
            if (u->op == UnaryExpr::Op::Neg) {
                if (auto* il = ast_as<const IntLit*>(u->operand.get()); il && il->wide) {
                    if (backing == Prim::I64 && il->v == INT64_MIN) return nullptr;
                    return il;
                }
            }
            return find_bad_wide_lit(*u->operand, backing);
        }
        if (auto* b = ast_as<const BinExpr*>(&e)) {
            if (const IntLit* l = find_bad_wide_lit(*b->lhs, backing)) return l;
            return find_bad_wide_lit(*b->rhs, backing);
        }
        if (auto* il = ast_as<const IntLit*>(&e)) {
            if (il->wide && backing != Prim::U64) return il;
            return nullptr;
        }
        return nullptr;
    }
    static bool int_fits(Prim p, int64_t v) {
        switch (p) {
        case Prim::I8:  return v >= -128 && v <= 127;
        case Prim::U8:  return v >= 0 && v <= 0xFF;
        case Prim::I16: return v >= -32768 && v <= 32767;
        case Prim::U16: return v >= 0 && v <= 0xFFFF;
        case Prim::I32: return v >= -2147483648LL && v <= 2147483647LL;
        case Prim::U32: return v >= 0 && v <= 0xFFFFFFFFLL;
        case Prim::I64: return true;  // full int64_t range
        case Prim::U64: return true;  // the lexer bit-casts full u64 into int64_t
        default: return false;
        }
    }
    static const char* prim_name(Prim p) {
        switch (p) {
        case Prim::I8: return "i8";  case Prim::U8: return "u8";
        case Prim::I16: return "i16"; case Prim::U16: return "u16";
        case Prim::I32: return "i32"; case Prim::U32: return "u32";
        case Prim::I64: return "i64"; case Prim::U64: return "u64";
        default: return "?";
        }
    }
    //
    // Pass 1.5 (Section 4.1): resolve every enum variant's value. First
    // variant defaults to 0; each variant without an explicit `= value` is
    // prev+1; an explicit `= constexpr_int` sets the next base. Explicit
    // values are restricted to what try_eval_const_i64 already folds
    // (IntLit / -IntLit / BinExpr-of-literals) - no new evaluator - EXCEPT a
    // constexpr fn call is ALSO accepted: lower_constexpr_calls_expr folds it
    // to an IntLit first (the enum-from-constexpr-expr feature, §6.2), so a
    // variant value like `X = base()` where base is a `constexpr fn` works.
    // Values are range-checked against the backing type (i32 for untyped, the
    // declared backing for typed) and duplicate values / duplicate variant
    // names within one enum are errors (stricter than C). Builds the
    // (enum_name -> (variant -> value)) table for EnumAccessExpr resolution
    // and the enum_names set for the type-position rejection (Section 4.5,
    // untyped-only now that typed enums are real types).
    void resolve_enums() {
        std::unordered_set<std::string> seen_enum_names;
        for (auto& e : prog->enums) {
            if (!seen_enum_names.insert(e.name).second)
                sema_err("duplicate enum declaration '" + e.name + "'", e.loc.line, e.loc.col);
            enum_names.insert(e.name);
            if (e.is_payload()) {
                int64_t next = 0;
                std::unordered_set<std::string> seen_variant_names;
                for (auto& v : e.variants) {
                    if (!seen_variant_names.insert(v.name).second)
                        sema_err("enum '" + e.name + "' has duplicate variant '" + v.name + "'",
                            v.loc.line, v.loc.col);
                    if (v.explicit_value)
                        sema_err("explicit discriminant values are not supported on payload enum '" + e.name + "'",
                            v.loc.line, v.loc.col);
                    std::unordered_set<std::string> seen_fields;
                    for (auto& fd : v.fields) {
                        if (!seen_fields.insert(fd.name).second)
                            sema_err("duplicate field '" + fd.name + "' in payload enum variant '" + e.name + "::" + v.name + "'",
                                fd.loc.line, fd.loc.col);
                    }
                    v.resolved = next;
                    enum_values[e.name][v.name] = next;
                    ++next;
                }
                continue;
            }
            Prim backing = is_typed_enum(e.name) ? typed_enum_backing[e.name] : Prim::I32;
            int64_t next = 0;
            std::unordered_set<int64_t> seen_values;
            std::unordered_set<std::string> seen_variant_names;
            for (auto& v : e.variants) {
                if (!seen_variant_names.insert(v.name).second)
                    sema_err("enum '" + e.name + "' has duplicate variant '" + v.name + "'",
                        v.loc.line, v.loc.col);
                if (v.explicit_value) {
                    // enum-from-constexpr-expr (§6.2): fold any constexpr fn
                    // call in the variant value to an IntLit BEFORE the const
                    // check, so `X = base()` (base a constexpr fn) resolves.
                    lower_constexpr_calls_expr(v.explicit_value);
                    int64_t ev = 0;
                    if (!try_eval_const_i64(*v.explicit_value, ev, checked_arith_)) {
                        sema_err("enum variant '" + e.name + "::" + v.name +
                            "' explicit value must be a compile-time integer constant",
                            v.loc.line, v.loc.col);
                    } else if (const IntLit* wl = find_bad_wide_lit(*v.explicit_value, backing)) {
                        sema_err(std::to_string(uint64_t(wl->v)) + " does not fit " +
                            prim_name(backing) + " (a decimal literal above 9223372036854775807 is only legal as u64)",
                            wl->loc.line, wl->loc.col);
                    } else if (!int_fits(backing, ev)) {
                        sema_err("enum variant '" + e.name + "::" + v.name +
                            "' value " + std::to_string(ev) + " out of " +
                            prim_name(backing) + " range",
                            v.loc.line, v.loc.col);
                    } else {
                        next = ev;
                    }
                }
                v.resolved = next;
                if (!seen_values.insert(next).second)
                    sema_err("enum '" + e.name + "' has duplicate value " + std::to_string(next) +
                        " (variant '" + v.name + "')", v.loc.line, v.loc.col);
                enum_values[e.name][v.name] = next;
                next = static_cast<int64_t>(static_cast<uint64_t>(next) + 1u);
            }
        }
    }

    // Pass 1.6 (Section 4.5 follow-through): reject an UNTYPED enum name used
    // in a type position (`let x: Color = ...`, `fn f(p: Color)`, a struct
    // field, a global, a return type). A TYPED enum name (`enum Color : i32`)
    // IS a real type and is accepted (resolve_type already rewrote it to the
    // backing-prim + enum_name form by this point, so its struct_name is
    // empty and this check is a no-op for typed enums — the explicit
    // is_typed_enum guard is defensive).
    void check_type_not_enum(const Type* t, const Loc& loc) {
        tc_check_callable_type(t, loc);   // GA-LANG-14 D4: fn types may not carry bounded lists by value
        if (t && !t->struct_name.empty() && is_enum_name(t->struct_name) &&
            !is_typed_enum(t->struct_name) && !is_payload_enum_name(t->struct_name))
            sema_err("enum '" + t->struct_name + "' is untyped; declare the binding with an integer type, or declare the enum as " + typed_enum_decl_hint(t->struct_name),
                loc.line, loc.col);
    }
    // Walk every declared type in the program (struct fields, func params,
    // func returns, globals) and reject enum-named ones. `let` types live in
    // function bodies and are checked lazily in check_stmt's LetStmt.
    void check_declared_types_not_enum() {
        for (auto& sd : prog->structs)
            if (!sd.synthesized)   // GA-LANG-14: the parser-made backing decls are validated by tc_validate_synth_decls
                for (auto& fd : sd.fields) {
                    check_type_not_enum(fd.ty.get(), sd.loc);  // FieldDecl carries no Loc; report at the struct
                    // GA-LANG-16: a field default must fit the field's own type (a bare literal of the right kind)
                    if (fd.default_val.kind != DefaultValue::Kind::None && fd.ty) {
                        const Type* t = fd.ty.get();
                        const auto k = fd.default_val.kind;
                        const bool plain = t->struct_name.empty() || !t->enum_name.empty();
                        const bool ok = (k == DefaultValue::Kind::Int && is_num_int(t) && !t->is_bool() && plain && !t->is_slice && !t->array_len) ||
                                        (k == DefaultValue::Kind::Float && t->is_float()) ||
                                        (k == DefaultValue::Kind::Bool && t->is_bool()) ||
                                        (k == DefaultValue::Kind::String && t->is_slice);
                        const uint32_t dl = fd.loc.line ? fd.loc.line : sd.loc.line, dc = fd.loc.line ? fd.loc.col : sd.loc.col;
                        if (!ok) {
                            sema_err("default for field '" + fd.name + "' of '" + sd.name + "' does not match its type (" +
                                     t->to_string() + "): a field default is a literal of that type, like `x: i64 = 3;`", dl, dc);
                            bad_defaults_.insert(sd.name + "." + fd.name);
                        } else if (k == DefaultValue::Kind::Int && fd.default_val.wide &&
                                   (t->prim != Prim::U64 || !t->enum_name.empty())) {
                            const uint64_t mag = fd.default_val.neg ? (uint64_t(0) - uint64_t(fd.default_val.i)) : uint64_t(fd.default_val.i);
                            sema_err("default for field '" + fd.name + "' of '" + sd.name + "': " +
                                     (fd.default_val.neg ? "-" : "") + std::to_string(mag) +
                                     " does not fit i64 (a decimal literal above 9223372036854775807 is only legal as u64)", dl, dc);
                            bad_defaults_.insert(sd.name + "." + fd.name);
                        } else if (k == DefaultValue::Kind::Int && t->enum_name.empty() && t->prim != Prim::U64 &&
                                   !int_value_fits(fd.default_val.i, t->prim)) {
                            // said here, once, and not again at every `P {}` that takes the default
                            sema_err("default for field '" + fd.name + "' of '" + sd.name + "': " + fit_message(fd.default_val.i, t, false), dl, dc);
                            bad_defaults_.insert(sd.name + "." + fd.name);
                        }
                    }
                }
        for (auto& f : prog->funcs) {
            for (auto& p : f.params) check_type_not_enum(p.ty.get(), p.loc);
            check_type_not_enum(f.ret.get(), f.loc);
        }
        for (auto& g : prog->globals) check_type_not_enum(g.ty.get(), g.loc);
    }

    static bool contains_void(const Type* t) {
        if (!t) return true;
        if (t->is_error) return false;
        if (t->is_gc_ref) return t->elem ? contains_void(t->elem.get()) : false;
        if (t->is_slice || t->array_len) return !t->elem || contains_void(t->elem.get());
        return t->is_void();
    }

    // F32: every struct_name a native binding / operator overload uses for a
    // NON-aggregate (prim != Void) type - i.e. the opaque handle names.
    std::unordered_set<std::string> native_handle_type_names() const {
        std::unordered_set<std::string> out;
        std::function<void(const Type&, int)> visit = [&](const Type& t, int depth) {
            if (depth > 64) return;
            if (!t.struct_name.empty() && t.prim != Prim::Void) out.insert(t.struct_name);
            if (t.elem) visit(*t.elem, depth + 1);
            for (const auto& p : t.recorded_params) if (p) visit(*p, depth + 1);
            if (t.recorded_ret) visit(*t.recorded_ret, depth + 1);
        };
        if (natives)
            for (const auto& kv : *natives) {
                visit(kv.second.ret, 0);
                for (const auto& p : kv.second.params) visit(p, 0);
            }
        if (overloads)
            for (const auto& kv : overloads->entries) {
                auto sep = kv.first.find('\x01');
                if (sep != std::string::npos && sep > 0) {
                    const std::string tn = kv.first.substr(0, sep);
                    // a host by-value struct may have overloads too; only
                    // non-aggregate (handle) names are reserved
                    if (!structs || !structs->count(tn)) out.insert(tn);
                }
                visit(kv.second.ret, 0);
                for (const auto& p : kv.second.params) visit(p, 0);
            }
        return out;
    }
    // F48/F99: the byte size lowering uses for a value of type `t`, resolved
    // through the FINAL struct table (mirrors CG::value_bytes / host
    // value_bytes: slice/lambda 16, array len*elem, by-value struct its
    // layout size, scalars/handles their width). -1 = unknown.
    // VB_TOO_LARGE (K6): a fixed array whose byte size exceeds INT32_MAX
    // saturates to this value instead of -1, so the globals budget can never
    // mistake an oversized/wrapping declaration for an "unknown" (8-byte) one.
    static constexpr int64_t VB_TOO_LARGE = INT64_MAX / 4;
    int64_t final_value_bytes(const Type* t, int depth = 0) const {
        if (!t || depth > 64) return -1;
        if (t->is_gc_ref) return 8;
        if (t->is_slice || t->is_lambda) return 16;
        if (t->array_len > 0) {
            int64_t e = final_value_bytes(t->elem.get(), depth + 1);
            if (e < 0) return -1;
            if (e >= VB_TOO_LARGE || e > INT32_MAX / int64_t(t->array_len)) return VB_TOO_LARGE;
            return e * int64_t(t->array_len);
        }
        if (!t->struct_name.empty() && t->prim == Prim::Void) {
            if (!structs) return -1;
            auto it = structs->find(t->struct_name);
            return it == structs->end() ? 8 /* unresolved: becomes an opaque handle */ : int64_t(it->second.size);
        }
        if (!t->struct_name.empty()) return 8;   // opaque handle
        int64_t n = int64_t(t->byte_size());
        return n > 0 ? n : -1;
    }
    bool layout_is_consistent(const StructLayout& L, std::string& why) const {
        if (L.size < 0) { why = "negative size"; return false; }
        if (L.alignment < 1u || L.alignment > 64u || (L.alignment & (L.alignment - 1u)) != 0u) {
            why = "invalid alignment"; return false;
        }
        if (L.size % int32_t(L.alignment) != 0) {
            why = "size is not a multiple of alignment"; return false;
        }
        std::vector<std::pair<int64_t, int64_t>> extents;
        for (const auto& kv : L.fields) {
            int64_t sz = final_value_bytes(kv.second.ty);
            int64_t off = kv.second.offset;
            if (sz < 0) { why = "field '" + kv.first + "' has an unknown size"; return false; }
            if (off < 0 || off > int64_t(L.size) - sz) {
                why = "field '" + kv.first + "' (" + std::to_string(sz) + " bytes at offset " +
                      std::to_string(off) + ") overruns the " + std::to_string(L.size) + "-byte struct";
                return false;
            }
            if (sz > 0) extents.push_back({off, off + sz});
        }
        std::sort(extents.begin(), extents.end());
        for (size_t i = 1; i < extents.size(); ++i)
            if (extents[i].first < extents[i - 1].second) { why = "fields overlap"; return false; }
        return true;
    }

    // K1: does a value of type `t` hold a fn handle or lambda anywhere?
    //
    // A reachability question on the type GRAPH: a callable type is reachable
    // from `t` through elem (slice/array) and struct-field edges. It is
    // answered by ONE linear pass over the struct table, done on first use:
    // seed every struct that has a field whose elem-stripped type is a fn
    // handle or lambda, then walk the REVERSED struct-field edges from the
    // seeds; every struct reached holds a callable, every other struct does
    // not. A query is then strip + a set lookup. The answer does not depend on
    // query order and there are no open-ancestor cases to reason about (this
    // replaces a per-query DFS plus a partial memo that re-walked shared
    // callable-free regions once per root). The old tree walk was exponential
    // on shared structs and answered a conservative `true` once it hit depth
    // 64: any type with NO reachable callable now answers false, whether it is
    // recursive or just deep (a 70-deep by-value chain, a 40-deep slice chain).
    //
    // Validity: `structs` is a const table fixed for the whole sema() call (the
    // Checker is built per call and never sees a mutation), so the result set
    // lives and dies with the Checker; the size check is a defensive
    // invalidation should that ever change.
    mutable std::unordered_set<std::string> callable_structs;
    mutable size_t callable_structs_n = size_t(-1);

    // Peel slice/array elems; true if a callable is met on the way, else
    // `sname` is the registered struct the chain ends at (or null).
    bool strip_to_struct(const Type* x, const std::string*& sname) const {
        sname = nullptr;
        for (size_t guard = 0; x && guard < 4096; ++guard) {
            if (x->is_fn_handle || x->is_lambda) return true;
            if ((x->is_slice || x->array_len > 0) && x->elem) { x = x->elem.get(); continue; }
            if (is_registered_struct(x)) sname = &x->struct_name;
            return false;
        }
        return x != nullptr;   // elem chain absurdly long: conservative
    }
    void build_callable_structs() const {
        callable_structs.clear();
        callable_structs_n = structs ? structs->size() : 0;
        if (!structs) return;
        std::unordered_map<const std::string*, std::vector<const std::string*>> rev;   // target -> sources
        std::vector<const std::string*> work;
        for (const auto& kv : *structs) {
            bool seed = false;
            for (const auto& fe : kv.second.fields) {
                const std::string* sn = nullptr;
                if (strip_to_struct(fe.second.ty, sn)) { seed = true; break; }
                if (sn) rev[&structs->find(*sn)->first].push_back(&kv.first);
            }
            if (seed && callable_structs.insert(kv.first).second) work.push_back(&kv.first);
        }
        while (!work.empty()) {
            const std::string* cur = work.back();
            work.pop_back();
            auto it = rev.find(cur);
            if (it == rev.end()) continue;
            for (const std::string* src : it->second)
                if (callable_structs.insert(*src).second) work.push_back(src);
        }
    }
    bool type_contains_callable(const Type* t) const {
        if (!t) return false;
        const std::string* root = nullptr;
        if (strip_to_struct(t, root)) return true;
        if (!root) return false;
        if (callable_structs_n != structs->size()) build_callable_structs();
        return callable_structs.count(*root) != 0;
    }
    // K1: globals are initialized only by the load-time folder
    // (globals.hpp); a handle/lambda word it cannot bake stays ZERO, i.e. a
    // forged handle to slot 0. Every handle position in a global initializer
    // must therefore be a bakeable `&fn` (or a capture-free lambda literal for
    // a lambda-typed global, baked as {slot, env = 0}).
    void check_global_init_callables(const Expr& e, const Type* t, Loc loc) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::check_global_init_callables");
        if (!t || !type_contains_callable(t)) return;
        auto bad = [&]() {
            sema_err("a function-handle / lambda value in a global initializer must be `&fn` of this "
                "module (or a capture-free lambda literal); anything else would start as a zero "
                "(forged) handle",
                e.loc.line ? e.loc.line : loc.line, e.loc.line ? e.loc.col : loc.col);
        };
        if (t->is_fn_handle) {
            // intra-module `&fn` only: a cross-module handle embeds a
            // process-local module id that cannot be baked into the block.
            auto* h = ast_as<const FnHandleExpr*>(&e);
            if (!h || h->is_cross_module || h->slot < 0) bad();
            return;
        }
        if (t->is_lambda) {
            auto* le = ast_as<const LambdaExpr*>(&e);
            if (!le || le->slot < 0 || !le->captures.empty()) bad();
            return;
        }
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            if (!structs) return;
            auto it = structs->find(sl->type_name);
            if (it == structs->end()) return;
            for (const auto& kv : sl->fields) {
                auto fit = it->second.fields.find(kv.first);
                if (fit != it->second.fields.end() && kv.second)
                    check_global_init_callables(*kv.second, fit->second.ty, loc);
            }
            return;
        }
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            if (!t->elem) return;
            for (const auto& el : al->elements)
                if (el) check_global_init_callables(*el, t->elem.get(), loc);
            return;
        }
        bad();
    }

    // K2 helper (see the global-initializer loop in sema()).
    void check_global_init_embedded_slices(const Expr& e, const Type* t, bool top, Loc loc) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::check_global_init_embedded_slices");
        if (!t) return;
        if (t->is_slice && !top) {
            // K2-SEMA-GLOBAL-AGG-DECL: an EMPTY string literal is the empty
            // slice, which is exactly what the load-time initializer leaves in
            // the block ({0,0}); it is the only way to spell an embedded slice
            // field in a global struct literal (every field must be named).
            if (auto* lit = ast_as<const StringLit*>(&e); lit && lit->s.empty()) return;
            sema_err("a slice nested inside a global's aggregate initializer cannot be initialized "
                "at load (it has no backing storage in the globals block); leave it out of the "
                "initializer and assign it at runtime; omit the slice field (or initialize u8[] "
                "with \"\") and assign a slice global or global-array view in your @entry "
                "function, or use a fixed-array field",
                e.loc.line ? e.loc.line : loc.line,
                e.loc.line ? e.loc.col : loc.col);
            return;
        }
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            if (!structs) return;
            auto it = structs->find(sl->type_name);
            if (it == structs->end()) return;
            for (const auto& kv : sl->fields) {
                auto fit = it->second.fields.find(kv.first);
                if (fit != it->second.fields.end() && kv.second)
                    check_global_init_embedded_slices(*kv.second, fit->second.ty, false, loc);
            }
        } else if (auto* al = ast_as<const ArrayLit*>(&e)) {
            if (!t->elem) return;
            for (const auto& el : al->elements)
                if (el) check_global_init_embedded_slices(*el, t->elem.get(), false, loc);
        }
    }

    void validate_declarations() {
        std::unordered_set<std::string> struct_names;
        for (auto& sd : prog->structs) {
            if (!struct_names.insert(sd.name).second)
                sema_err("duplicate struct declaration '" + sd.name + "'", sd.loc.line, sd.loc.col);
            std::unordered_set<std::string> fields;
            for (auto& fd : sd.fields) {
                if (!fields.insert(fd.name).second)
                    sema_err("duplicate field '" + fd.name + "' in struct '" + sd.name + "'", sd.loc.line, sd.loc.col);
                if (!sd.synthesized && contains_void(fd.ty.get()))
                    sema_err("struct field '" + sd.name + "." + fd.name + "' cannot have void type", sd.loc.line, sd.loc.col);
            }
        }
        // F32: a script struct must not reuse the name of a native opaque
        // handle type (string, vec3, atomic, ...). Sema/lowering would then
        // classify every native-returned handle of that name as a by-value
        // struct: hidden-pointer returns of uninitialized stack, and field
        // writes that forge the handle word passed back to natives.
        std::unordered_set<std::string> handle_names = native_handle_type_names();
        for (auto& sd : prog->structs) {
            // A host-registered struct (owned field types) of the same name
            // would silently replace the script declaration's layout.
            if (structs) {
                auto it = structs->find(sd.name);
                if (it != structs->end() && !it->second.owned_field_types.empty())
                    sema_err("struct '" + sd.name + "' conflicts with a host-registered struct of the same name",
                        sd.loc.line, sd.loc.col);
            }
            if (handle_names.count(sd.name))
                sema_err("struct '" + sd.name + "' conflicts with the built-in handle type '" + sd.name +
                    "' (a script type may not reuse a native type's name)", sd.loc.line, sd.loc.col);
        }
        for (auto& en : prog->enums) {
            if (handle_names.count(en.name))
                sema_err("enum '" + en.name + "' conflicts with the built-in handle type '" + en.name + "'",
                    en.loc.line, en.loc.col);
            if (en.is_payload()) {
                for (auto& sd : prog->structs) {
                    if (sd.name == en.name) {
                        sema_err("payload enum '" + en.name + "' conflicts with a struct of the same name",
                            en.loc.line, en.loc.col);
                        break;
                    }
                }
                if (!structs || !structs->count(en.name)) {
                    sema_err("payload enum '" + en.name + "' has a recursive, unknown, or invalid by-value layout",
                        en.loc.line, en.loc.col);
                } else {
                    // Reject GC refs and lambdas (recursively) inside payload enum variants in Slice 1.
                    std::unordered_set<std::string> visited_types;
                    std::function<bool(const Type*)> has_gc_or_lambda = [&](const Type* t) -> bool {
                        if (!t) return false;
                        if (t->is_gc_ref || t->is_lambda) return true;
                        if (t->elem && has_gc_or_lambda(t->elem.get())) return true;
                        if (t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
                            !t->is_fn_handle && t->array_len == 0 && structs && structs->count(t->struct_name)) {
                            if (!visited_types.insert(t->struct_name).second) return false;
                            const auto& sl = structs->at(t->struct_name);
                            if (sl.is_payload_enum) {
                                for (const auto& pv : sl.variants)
                                    for (const auto& pf : pv.fields)
                                        if (has_gc_or_lambda(pf.ty)) return true;
                            } else {
                                for (const auto& fn : sl.field_names) {
                                    auto fit = sl.fields.find(fn);
                                    if (fit != sl.fields.end() && has_gc_or_lambda(fit->second.ty)) return true;
                                }
                            }
                        }
                        return false;
                    };
                    for (const auto& v : en.variants) {
                        for (const auto& fd : v.fields) {
                            visited_types.clear();
                            if (!fd.ty || fd.ty->is_void()) {
                                sema_err("payload enum variant '" + en.name + "::" + v.name + "' field '" +
                                    fd.name + "' cannot have void type", fd.loc.line, fd.loc.col);
                            } else if (has_gc_or_lambda(fd.ty.get())) {
                                sema_err("payload enum variant cannot contain GC reference or lambda yet",
                                    fd.loc.line, fd.loc.col);
                            }
                            check_type_not_enum(fd.ty.get(), fd.loc);
                        }
                    }
                }
            }
        }
        for (auto& sd : prog->structs) {
            if (sd.synthesized) continue;   // reported once by tc_validate_synth_decls
            if (!structs || !structs->count(sd.name)) {
                sema_err("struct '" + sd.name + "' has a recursive, unknown, or invalid by-value layout", sd.loc.line, sd.loc.col);
                continue;
            }
            // F48: build_struct_layouts may have run before the host
            // registered its by-value structs (the documented
            // register_struct-after-build flow), sizing a host-struct field
            // as an 8-byte handle while lowering copies it at the real layout
            // size. Re-derive every field's extent from the FINAL table and
            // reject a layout whose fields overlap or overrun the struct.
            std::string why;
            if (!layout_is_consistent(structs->at(sd.name), why))
                sema_err("struct '" + sd.name + "' has an inconsistent layout (" + why + "); a host "
                    "struct it embeds was registered after the script layouts were built",
                    sd.loc.line, sd.loc.col);
        }
        std::unordered_set<std::string> fn_names;
        for (auto& f : prog->funcs) {
            std::string decl_key = f.ns.empty() ? f.name : (f.ns + "::" + f.name);
            if (!fn_names.insert(decl_key).second)
                sema_err("duplicate function declaration '" + decl_key + "'", f.loc.line, f.loc.col);
            // K1-LAMBDA-DECOY: names starting with "__" are reserved for
            // compiler-generated entities (`__lambda_N` bodies, the hidden
            // `__env` param). A user `N::__lambda_0` or a param named `__env`
            // could be mistaken for them by name-keyed machinery (sema's
            // lambda lookup, the interpreter's lambda-body detection).
            if (!f.is_lambda && f.name.compare(0, 2, "__") == 0)
                sema_err("function name '" + f.name + "' is reserved (names starting with '__' are "
                    "compiler-generated)", f.loc.line, f.loc.col);
            if (f.ret) tc_reject_by_value(*f.ret, true, f.is_lambda ? std::string("lambda") : decl_key, f.loc);   // GA-LANG-14 D4
            if (f.ret && tc_holds_list(f.ret.get()))
                sema_err("a function cannot return a list: take it as a parameter and fill it (the list is a place of the program, "
                    "never copied)", f.loc.line, f.loc.col);
            std::unordered_set<std::string> params;
            for (size_t pi = 0; pi < f.params.size(); ++pi) {
                auto& p = f.params[pi];
                if (p.ty) tc_reject_by_value(*p.ty, false, p.name, p.loc);   // GA-LANG-14 D4
                if (p.ty && tc_holds_list(p.ty.get()))
                    sema_err("parameter '" + p.name + "' has type " + p.ty->to_string() + ", which holds a list or map: a list is never "
                        "copied along with a struct, so such a struct cannot be passed; pass the list or map itself (`fn f(l: T[..])`)",
                        p.loc.line, p.loc.col);
                if (p.ty && p.ty->list_ref && f.is_lambda)
                    sema_err("a lambda cannot take the list parameter '" + p.name + "': use a function, or make the list a global",
                        p.loc.line, p.loc.col);
                if (p.name.compare(0, 2, "__") == 0 && !(pi == 0 && f.env_param_prepended))
                    sema_err("parameter name '" + p.name + "' is reserved (names starting with '__' "
                        "are compiler-generated)", p.loc.line, p.loc.col);
                if (!params.insert(p.name).second)
                    sema_err("duplicate parameter '" + p.name + "'", p.loc.line, p.loc.col);
                if (contains_void(p.ty.get()))
                    sema_err("parameter '" + p.name + "' cannot have void type", p.loc.line, p.loc.col);
            }
        }
        std::unordered_set<std::string> global_names;
        for (auto& g : prog->globals) {
            std::string gkey = g.key();
            if (!global_names.insert(gkey).second)
                sema_err("duplicate global declaration '" + gkey + "'", g.loc.line, g.loc.col);
            if (contains_void(g.ty.get()))
                sema_err("global '" + g.name + "' cannot have void type", g.loc.line, g.loc.col);
            // Aggregate globals (struct / fixed-array / slice) are accepted in
            // v1 (chunk c3): a typed globals-block layout + load-time const
            // folding of aggregate initializers backs them. A global with NO
            // initializer stays zero (as for scalars). When an initializer IS
            // present it is validated below (after signatures are registered)
            // by the same check_value -> check_expr path fn bodies use, so
            // the StructLit/ArrayLit field/element shape checks fire there.
        }
    }

    // Pass 1.7 (Section 5, the central design move): rewrite every
    // EnumAccessExpr node IN PLACE to an IntLit carrying the variant's i32
    // value, so that by the time check_expr runs there are NO EnumAccessExpr
    // nodes left anywhere in the program. This is what lets codegen, the
    // const-folder (try_eval_const_i64), the switch case-value literal-check
    // (sema.cpp's SwitchStmt `ast_as<IntLit*>`), and globals.hpp's
    // initializer evaluator all treat an enum variant as an ordinary i32
    // literal - they never see an EnumAccessExpr. Running this as a sema-
    // internal pass (NOT deferred to codegen) is what makes the rewrite visible
    // to sema's own switch check (docs/planning/plan_ENUMS.md Section 5 point 1), and is
    // why codegen stays untouched (codegen's eval() has no EnumAccessExpr
    // case and silently emits nothing for one - Section 5 point 3).
    void lower_enum_access_node(ExprPtr& slot, EnumAccessExpr* ea) {
        // Tier 1 namespaces: Foo::x where Foo is a namespace (not an enum)
        // is a namespace-global access. Rewrite to an Ident with the
        // qualified name so check_expr resolves it as a global.
        if (namespace_names.count(ea->enum_name)) {
            std::string qualified = ea->enum_name + "::" + ea->variant;
            // check if the qualified global exists
            auto git = std::find_if(prog->globals.begin(), prog->globals.end(),
                [&](const GlobalDecl& g) { return g.ns == ea->enum_name && g.name == ea->variant; });
            if (git != prog->globals.end()) {
                auto id = std::make_unique<Ident>();
                id->loc = ea->loc;
                id->name = qualified;
                slot = std::move(id);
                return;
            }
            sema_err("namespace '" + ea->enum_name + "' has no global '" + ea->variant + "'",
                ea->loc.line, ea->loc.col);
            auto lit = std::make_unique<IntLit>();
            lit->loc = ea->loc; lit->v = 0;
            lit->ty = intern(type_i64());
            slot = std::move(lit);
            return;
        }
        auto eit = enum_values.find(ea->enum_name);
        if (eit == enum_values.end()) {
            sema_err("unknown enum '" + ea->enum_name + "'", ea->loc.line, ea->loc.col);
            // rewrite to a placeholder IntLit anyway so check_expr doesn't
            // double-report via its catch-all (the error is already recorded).
            auto lit = std::make_unique<IntLit>();
            lit->loc = ea->loc; lit->v = 0;
            lit->ty = intern(make_prim(Prim::I32));
            slot = std::move(lit);
            return;
        }
        auto vit = eit->second.find(ea->variant);
        if (vit == eit->second.end()) {
            sema_err("enum '" + ea->enum_name + "' has no variant '" + ea->variant + "'",
                ea->loc.line, ea->loc.col);
            auto lit = std::make_unique<IntLit>();
            lit->loc = ea->loc; lit->v = 0;
            lit->ty = intern(make_prim(Prim::I32));
            slot = std::move(lit);
            return;
        }
        if (payload_enum_names.count(ea->enum_name)) {
            // GA-LANG-13: unit variant of a payload enum rewrites to an empty StructLit
            // so construction, type checking, and lowering share one path.
            const EnumVariant* ev = nullptr;
            for (const auto& en : prog->enums) {
                if (en.name != ea->enum_name) continue;
                for (const auto& v : en.variants)
                    if (v.name == ea->variant) { ev = &v; break; }
                break;
            }
            if (ev && !ev->fields.empty()) {
                sema_err("payload enum variant '" + ea->enum_name + "::" + ea->variant +
                    "' requires field initializer '{ ... }'", ea->loc.line, ea->loc.col);
                auto lit = std::make_unique<IntLit>();
                lit->loc = ea->loc; lit->v = 0;
                lit->ty = err_type();
                slot = std::move(lit);
                return;
            }
            auto sl = std::make_unique<StructLit>();
            sl->loc = ea->loc;
            sl->type_name = ea->enum_name + "::" + ea->variant;
            slot = std::move(sl);
            return;
        }
        auto lit = std::make_unique<IntLit>();
        lit->loc = ea->loc;
        lit->computed = true;
        lit->v = vit->second;       // the resolved value, sign-extended into i64
        // Tier 1 typed enums (§6): a typed enum's variant literal carries
        // the typed-enum type (prim=backing, enum_name=enum) so a
        // `let c: Color = Color::Red` binding type-checks (Color==Color)
        // and a raw `let c: Color = 5` is rejected (5 stays a plain int,
        // see adapt_int_lit's typed-enum guard). An untyped enum's variant
        // stays a plain i32 (backward compat: `let x: i64 = Color::Blue`
        // + arithmetic on variants keep working exactly as before). ty is
        // still refinable by check_expr's IntLit case for a plain-int
        // expected context (adapt_int_lit re-types to the target int).
        auto tit = typed_enum_types.find(ea->enum_name);
        lit->ty = (tit != typed_enum_types.end()) ? tit->second
                                                  : intern(make_prim(Prim::I32));
        slot = std::move(lit);
    }
    const char* enum_walk_depth_ctx = nullptr;
    void lower_enum_access_expr(ExprPtr& root) {
        if (enum_walk_depth_ctx) return;
        if (!root) return;
        // Iterative DFS with explicit worklist so deep expression chains
        // (e.g. flat sum 20000 terms / sema_invalid_deep_nesting.ember) use
        // O(1) native stack frames even under unoptimized Win64 builds.
        const int base_depth = sema_prepass_depth;
        const int cap = safety::platform_depth_cap(MAX_SEMA_PREPASS_DEPTH);
        std::vector<std::pair<ExprPtr*, int>> work;
        work.reserve(64);
        work.push_back({&root, base_depth + 1});
        auto push = [&](ExprPtr& child, int d) {
            if (child) work.push_back({&child, d});
        };
        while (!work.empty()) {
            auto [slotp, d] = work.back();
            work.pop_back();
            ExprPtr& slot = *slotp;
            if (!slot) continue;
            if (d > cap || safety::stack_exhausted()) {
                enum_walk_depth_ctx = "sema::lower_enum_access_expr";
                return;
            }
            if (len_pass) rewrite_len_slot(slot);   // Pass 1.8 shares this slot walker
            if (tc_pass) tc_swap(slot);             // GA-LANG-14: handled len / cap builtins
            if (auto* ea = (len_pass || tc_pass) ? nullptr : ast_as<EnumAccessExpr*>(slot.get())) {
                lower_enum_access_node(slot, ea);
                continue;
            }
            const int nd = d + 1;
            // Push children in reverse order to preserve exact left-to-right pre-order DFS.
            if (auto* b = ast_as<BinExpr*>(slot.get())) {
                push(b->rhs, nd); push(b->lhs, nd);
            } else if (auto* u = ast_as<UnaryExpr*>(slot.get())) {
                push(u->operand, nd);
            } else if (auto* c = ast_as<CastExpr*>(slot.get())) {
                push(c->operand, nd);
            } else if (auto* c = ast_as<CallExpr*>(slot.get())) {
                walk_saw_len = walk_saw_len || is_word(c->name, "len");
                for (size_t i = c->args.size(); i-- > 0;) push(c->args[i], nd);
                push(c->lambda_target, nd);
                push(c->indirect_target, nd);
                push(c->receiver, nd);
            } else if (auto* ix = ast_as<IndexExpr*>(slot.get())) {
                push(ix->index, nd); push(ix->base, nd);
            } else if (auto* fl = ast_as<FieldExpr*>(slot.get())) {
                push(fl->base, nd);
            } else if (auto* v = ast_as<ViewExpr*>(slot.get())) {
                push(v->hi, nd); push(v->lo, nd); push(v->base, nd);
            } else if (auto* a = ast_as<AssignExpr*>(slot.get())) {
                push(a->value, nd); push(a->target, nd);
            } else if (auto* t = ast_as<TernaryExpr*>(slot.get())) {
                push(t->else_e, nd); push(t->then_e, nd); push(t->cond, nd);
            } else if (auto* sl = ast_as<StructLit*>(slot.get())) {
                for (size_t i = sl->fields.size(); i-- > 0;) push(sl->fields[i].second, nd);
            } else if (auto* ne = ast_as<NewExpr*>(slot.get())) {
                for (size_t i = ne->args.size(); i-- > 0;) push(ne->args[i], nd);
                for (size_t i = ne->fields.size(); i-- > 0;) push(ne->fields[i].second, nd);
            } else if (auto* d_ = ast_as<DerefExpr*>(slot.get())) {
                push(d_->operand, nd);
            } else if (auto* al = ast_as<ArrayLit*>(slot.get())) {
                for (size_t i = al->elements.size(); i-- > 0;) push(al->elements[i], nd);
            } else if (auto* le = ast_as<LambdaExpr*>(slot.get())) {
                walk_saw_lambda = true;
                if (len_scope_active()) {
                    auto it = lambda_len_vis.find(le->synthetic_fn_name);
                    if (it == lambda_len_vis.end())
                        lambda_len_vis[le->synthetic_fn_name] = { len_visible, len_recv_visible };
                    else {
                        it->second.first = it->second.first && len_visible;
                        it->second.second = it->second.second && len_recv_visible;
                    }
                }
            }
            // leaves (IntLit/FloatLit/BoolLit/StringLit/Ident/SizeofExpr): no children
        }
    }
    void lower_enum_access_block(Block& b);
    void lower_enum_access_stmt(Stmt& s);

    // ---- Pass 1.8: `len(x)` / `x.len()` -> FieldExpr{x, "len", from_len_call} ----
    // Runs through the Pass 1.7 slot walker (len_pass) BEFORE constexpr folding
    // and every borrow/retain pre-pass, so none of them sees an "unknown" call
    // named len. User definitions shadow the builtin: a native / script fn named
    // len, a fn-typed global, or a possibly callable local binding named len
    // leaves the CallExpr alone (it then resolves exactly as before).
    bool walk_saw_len = false;          // the slot walker came past a call named len
    bool walk_saw_lambda = false;       // the slot walker came past a LambdaExpr
    std::vector<char> fn_calls_len;     // per function: its body has a call named len (found by the enum pass; empty: not known)
    std::vector<char> fn_has_lambda;    // per function: its body contains a LambdaExpr
    bool len_pass = false;
    bool len_post = false;              // post-check resolution of pending x.len() calls
    bool len_scope_active() const { return len_pass && !len_post; }
    std::unordered_map<std::string, std::pair<bool, bool>> lambda_len_vis;
    std::unordered_set<const CallExpr*> hidden_calls;   // calls of a `__ember_*` name the author wrote
    // `n as E` at run time: the limits on the compare chains one program may ask for (see the cast in check_expr)
    static constexpr size_t MAX_ENUM_CAST_RUNS = 64, MAX_ENUM_CAST_TESTS = 20000;
    size_t enum_cast_tests_total = 0;
    bool enum_cast_tests_reported = false;
    bool len_visible = false;           // the builtin applies in the function being walked
    bool len_recv_visible = false;      // `x.len()` is still the builtin: a script's own `fn len` does not take it over (a native, a fn-typed global or a local fn-typed `len` does)
    bool len_struct_callable = false;   // some struct has a fn-typed field named len
    static bool len_callable_type(const Type* t) { return t && (t->is_lambda || t->is_fn_handle); }
    static bool len_init_not_callable(const Expr* e, bool struct_callable) {
        if (!e) return false;
        if (ast_as<const IntLit*>(e) || ast_as<const FloatLit*>(e) ||
            ast_as<const BoolLit*>(e) || ast_as<const StringLit*>(e) ||
            ast_as<const BinExpr*>(e) || ast_as<const UnaryExpr*>(e)) return true;
        if (auto* c = ast_as<const CallExpr*>(e))
            return c->name == "len" && c->module_alias.empty() && !c->indirect_target && !c->lambda_target &&
                   ((!c->receiver && c->args.size() == 1) || (c->receiver && c->args.empty()));
        if (auto* f = ast_as<const FieldExpr*>(e)) return f->field == "len" && !struct_callable;
        if (auto* ca = ast_as<const CastExpr*>(e)) return !len_callable_type(ca->to.get());
        return false;
    }
    bool len_let_shadows(const LetStmt& ls) const {
        return ls.name == "len" &&
               (ls.is_auto ? !len_init_not_callable(ls.init.get(), len_struct_callable)
                           : len_callable_type(ls.ty.get()));
    }
    bool len_param_shadows(const FuncDecl& f) const {
        for (auto& p : f.params)
            if (p.name == "len" && len_callable_type(p.ty.get())) return true;
        return false;
    }
    // Is a native / script fn / fn-typed global named len (or <ns>::len) visible
    // from namespace `ns`? Then the user's definition wins over the builtin.
    bool len_user_definition_visible(const std::string& ns) const {
        if (natives->count("len") || script_slots->count("len")) return true;
        if (!ns.empty() && (natives->count(ns + "::len") || script_slots->count(ns + "::len"))) return true;
        return len_callable_global_root || len_callable_global_ns.count(ns) != 0;   // (collected once by lower_len_calls: a walk over every global per question made loading quadratic)
    }
    // A native named len, or a fn-typed global named len: these (unlike a script fn) keep the receiver form `x.len()` out of the rewrite.
    bool len_nonscript_definition_visible(const std::string& ns) const {
        if (natives->count("len")) return true;
        if (!ns.empty() && natives->count(ns + "::len")) return true;
        return len_callable_global_root || len_callable_global_ns.count(ns) != 0;
    }
    bool len_callable_global_root = false;                  // a fn-typed global named len outside every namespace
    std::unordered_set<std::string> len_callable_global_ns;   // ... and the namespaces that hold one
    void rewrite_len_slot(ExprPtr& slot) {
        auto* c = ast_as<CallExpr*>(slot.get());
        if (!c || c->name != "len" || !c->module_alias.empty() || c->indirect_target || c->lambda_target) return;
        if (len_post) {
            // After type-checking: resolve a receiver-form `x.len()` the checker
            // left pending (a struct somewhere has a callable `len` field, so the
            // syntactic rewrite below was skipped) into the length read.
            if (!c->len_pending || !c->receiver) return;
            auto fe = std::make_unique<FieldExpr>();
            fe->loc = c->loc; fe->field = "len"; fe->from_len_call = true; fe->is_len = true;
            fe->base = std::move(c->receiver);
            const Type* bt = fe->base->ty;
            if (auto* slit = ast_as<const StringLit*>(fe->base.get())) fe->len_const = int64_t(slit->s.size());
            else if (bt && !bt->is_slice && bt->array_len > 0) fe->len_const = int64_t(bt->array_len);
            fe->ty = intern(type_i64());
            slot = std::move(fe);
            return;
        }
        if (!len_visible && !(len_recv_visible && c->receiver && c->args.empty())) return;
        // `x.len(args)` is never the builtin (it can only be a call of a struct
        // field named len); leave it for the normal call resolution.
        if (c->receiver && !c->args.empty()) return;
        // `x.len()` with a callable struct `len` field somewhere: the receiver's
        // type decides (field call vs length), so resolve at type-check time.
        if (c->receiver && len_struct_callable) return;
        const bool ok = c->receiver ? c->args.empty() : c->args.size() == 1;
        if (!ok) {
            sema_err("len expects one slice or array argument", c->loc.line, c->loc.col);
            auto lit = std::make_unique<IntLit>();
            lit->loc = c->loc; lit->v = 0; lit->ty = intern(type_i64());
            slot = std::move(lit);
            return;
        }
        auto fe = std::make_unique<FieldExpr>();
        fe->loc = c->loc;
        fe->field = "len";
        fe->from_len_call = true;
        fe->base = c->receiver ? std::move(c->receiver) : std::move(c->args[0]);
        slot = std::move(fe);   // frees the CallExpr; the walker continues into fe->base
    }
    void lower_len_calls();
    void resolve_pending_len_calls();

    // GA-LANG-14 / GA-LANG-16 (typed containers phase 1); defined at the end of this file.
    std::unordered_set<const ArrayLit*> global_init_arraylits;   // ArrayLits baked by the global initializer
    int tc_counter = 0;                                          // unique suffix for `__tc$` temps
    void tc_rewrite_stmt(Block& b, size_t si);
    void tc_rewrite_blist_let(Block& b, size_t si, LetStmt& ls, ArrayLit& al, const Type& items);
    void tc_rewrite_list_call(Block& b, size_t si, ExprStmt& es);
    bool tc_rewrite_assert(Block& b, size_t si, ExprStmt& es);   // GA-LANG-08
    bool tc_rewrite_foreach(Block& b, size_t si, ForEachStmt& fe);
    // A `for (x in xs)` whose body removes from, clears or pops the very list or map it walks.
    void tc_warn_changing_walked(const Block& body, const std::string& walked, bool& warned);
    bool tc_try_pop(CallExpr& c);
    // ---- growable lists T[..] (phase 2) ----
    bool tc_is_glist(const Type* t) const { return tc::is_growable(t) && structs && structs->count(t->struct_name); }
    // a reference parameter `l: T[..]`: the one-element slice of the core struct (marked list_ref by the parser)
    bool tc_is_listref(const Type* t) const {
        return t && t->is_slice && t->list_ref && t->elem && structs && structs->count(t->elem->struct_name) &&
               structs->at(t->elem->struct_name).fields.count("v");
    }
    bool tc_is_list(const Type* t) const { return tc_is_glist(t) || tc_is_listref(t); }   // a list OR a map (a growable place, or a reference to one)
    // maps (phase 3): the core struct of a map has a key slice `k` next to `v`
    bool tc_is_gmap(const Type* t) const { return tc::is_map(t) && structs && structs->count(t->struct_name); }
    bool tc_is_mapref(const Type* t) const {
        return tc_is_listref(t) && structs->at(t->elem->struct_name).fields.count("k");
    }
    bool tc_is_map(const Type* t) const { return tc_is_gmap(t) || tc_is_mapref(t); }
    const Type* tc_gmap_key(const Type* mt) const;       // the key type K of a map
    // Program::index_names: the list an index position belongs to, for "index 10 is outside the list 'nums' (7 elements)"
    void note_index_name(Loc l, const Expr& pure_path) {
        if (!prog) return;
        const uint64_t key = (uint64_t(l.line) << 32) | uint64_t(l.col);
        const std::string name = expr_chain_text(pure_path);
        auto it = prog->index_names.find(key);
        if (it == prog->index_names.end()) prog->index_names.emplace(key, name);
        else if (it->second != name) it->second.clear();   // two lists at one position: the old text stays
    }
    // An index position whose stop must keep the plain text: `pool[f()]` is checked as element 0 of the view `items[i..len]`, so the
    // numbers of its stop (index 0, length len - i) are not the ones the author wrote.
    void forget_index_name(Loc l) {
        if (!prog) return;
        prog->index_names[(uint64_t(l.line) << 32) | uint64_t(l.col)].clear();
    }
    // maps with words as keys (`map[string]V`): the key entries are `map$key { a, e, h }` and the core has a third slice `b` (the letters)
    static bool tc_is_textkey(const Type* K) { return K && K->prim == Prim::Void && K->struct_name == "map$key"; }
    // maps with words as values (`map[K]string`): the value entries are `map$text { a, e }`, the letters are the core's `b`, as for keys.
    // The user sees a text as a `u8[]` that looks into the letters (the rules of a walk's key).
    static bool tc_is_textval(const Type* V) { return V && V->prim == Prim::Void && V->struct_name == "map$text"; }
    const Type* tc_u8s() { return intern(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))); }
    ExprPtr tc_map_text_read(const Expr& path, const Type* mt, const Type* K, ExprPtr key, Loc l);   // m[k] of a text-value map: the view of its letters
    ExprPtr tc_map_text_found(const Expr& path, const Type* mt, Loc l);                               // the view of the entry the last find / at / put named
    bool tc_check_map_key(ExprPtr& key, const Type* K);   // the key against the key type (a text key is a u8[]); false after reporting
    ExprPtr tc_text_key_at(ExprPtr letters, std::function<ExprPtr()> entries, std::function<ExprPtr()> idx, Loc l);   // letters[entries[i].a .. entries[i].e]
    ExprPtr tc_gmap_text_key(const Expr& pure_path, const Type* mt, std::function<ExprPtr()> idx, Loc l);   // the key at an index of a map
    ExprPtr tc_gmap_letters_view(const Expr& pure_path, const Type* mt, Loc l);   // P.s[0].b, unchecked
    std::string tc_word(const Type* t) const { return tc_is_map(t) ? "map" : "list"; }
    ExprPtr tc_gmap_keys_view(const Expr& pure_path, const Type* mt, Loc l);   // P.s[0].k, unchecked
    ExprPtr tc_gmap_values_view(const Expr& pure_path, const Type* mt, Loc l); // P.s[0].v, unchecked
    std::vector<ExprPtr> tc_gmap_place_args(const Expr& pure_path, const Type* mt, ExprPtr key, Loc l);   // (P.s[..], key)
    ExprPtr tc_gmap_key_arg(ExprPtr key, const Type* K, Loc l);                // the key as the i64 the natives take, unchecked
    bool tc_gmap_rewrite_assign(Block& b, size_t si, ExprStmt& es);            // `m[k] = v;` as a statement
    const Type* tc_glist_core(const Type* lt) const;     // the Core struct type of a list
    const Type* tc_glist_elem(const Type* lt) const;     // the element type
    ExprPtr tc_glist_core_view(ExprPtr checked_base, const Type* lt, Loc l);   // C.v (a slice), typed
    ExprPtr tc_glist_place(ExprPtr checked_base, const Type* lt, Loc l);       // P.s[..] (Core[], one element), typed
    bool tc_glist_rewrite_call(Block& b, size_t si, ExprStmt& es, CallExpr& c, ExprPtr& a1, const Type* lt);
    bool tc_glist_expr_call(CallExpr& c, const Type* lt);
    void tc_validate_glists();
    bool tc_holds_list(const Type* t, int depth = 0);
    void tc_reject_list_holder(const Type* t, const std::string& what, const Loc& loc);
    bool tc_may_run_code(const Expr& e) const;
    // `es[0].pool[f()]`: the element of the list is found before f() runs. When f() makes the list longer the element lies somewhere else by then, and the
    // write is lost. Whether f() can do that is known when every function has been checked: the places are noted here, and tc_check_moving_elements decides.
    // A list is known by its type and by where it lives: the global that holds it, "#2" for the third parameter of the function, "~" for what is seen
    // through a view (any list inside a struct or an array, never one that is a variable by itself), "*" when that is not plain.
    struct TcListKey { std::string core, root; };
    struct TcCalls {   // what an expression or a function can run
        struct Script { int slot; std::vector<std::pair<size_t, std::string>> lists; };   // a script function, and where the lists live that it is handed
        std::vector<Script> scripts;
        struct Handle { size_t args; std::string local; };   // a call through a handle or a lambda; local: the name of the variable that holds it, if one does
        std::vector<Handle> handles;
        bool any_handle = false;       // coroutine_next and the like: whatever function was handed over
    };
    struct TcMovingIndex { Loc loc; int slot; std::vector<TcListKey> lists; TcCalls calls; };   // slot: of the function it stands in
    std::vector<TcMovingIndex> tc_moving_indexes;
    void tc_add_call(const CallExpr& c, const FuncDecl* f, TcCalls& out) const;
    void tc_list_keys(const Expr& path, const FuncDecl* f, bool innermost, std::vector<TcListKey>& out) const;
    void tc_note_moving_index(const Expr& base, const Expr& index);
    void tc_check_moving_elements();
    bool tc_empty_value(const Type& t) const;
    std::unordered_map<std::string, bool> tc_holds_cache;
    bool tc_any_map_known = false, tc_any_map_val = false;
    bool tc_any_map() {   // the program spells a map type somewhere: every map rewrite is skipped (and costs nothing) otherwise
        if (!tc_any_map_known) {
            tc_any_map_known = true;
            if (prog) for (const auto& sd : prog->structs) if (sd.synthesized && tc::is_map_name(sd.name)) { tc_any_map_val = true; break; }
        }
        return tc_any_map_val;
    }
    // local lists: each `let xs: T[..]` is a reference to a hidden global (added to the program after the last function is checked)
    struct TcLocalList { std::string fn, name, hidden, tname; Loc loc; const FuncDecl* func; bool is_map = false; };
    std::vector<TcLocalList> tc_local_lists;
    std::vector<GlobalDecl> tc_hidden_globals;
    void tc_rewrite_list_let(Block& b, size_t si, LetStmt& ls);
    bool tc_rewrite_list_assign(Block& b, size_t si, ExprStmt& es);
    // `keys(m)` / `values(m)` as the source of a list copy: 0 = not that call, 1 = keys, 2 = values (src = the map's path, mt its type),
    // -1 = refused (reported). dst is the list the entries are copied into.
    int tc_take_kv_source(ExprPtr& init, const Type* dst, ExprPtr& src, const Type*& mt);
    void tc_check_list_reentry();
    const Type* tc_items(const Type* t) const;                 // bounded list -> its `items` fixed-array type
    const Type* tc_items_deref(const Type* t) const {          // ... through one `*T` auto-deref
        return tc_items((t && t->is_gc_ref && t->elem) ? t->elem.get() : t);
    }
    bool tc_plain_data(const Type& t, std::unordered_set<std::string>& visiting) const;
    void tc_validate_synth_decls();
    void tc_reject_by_value(const Type& t, bool is_ret, const std::string& who, const Loc& loc);
    void tc_check_callable_type(const Type* t, const Loc& loc, int depth = 0);
    // element access, views and the len / cap builtins (step 3)
    std::vector<ExprPtr> tc_probes;                            // peek clones kept alive until sema ends
    bool tc_pass = false;                                      // slot-walker mode: swap handled builtin calls
    bool tc_calls_made = false;                                // any CallExpr got a tc_lowered
    std::unordered_set<const FuncDecl*> tc_call_funcs;         // the functions whose body holds one (resolve_tc_calls walks only these)
    void tc_note_call() { tc_calls_made = true; if (current_func) tc_call_funcs.insert(current_func); }
    std::unordered_set<const CallExpr*> tc_refused_;           // has / get calls an error was reported for: not checked (and not reported) again
    const Type* tc_peek(const Expr& path);
    ExprPtr tc_view_of(ExprPtr base, ExprPtr pristine, const Type* items, Loc l);
    bool tc_gc_storage(const Expr& checked_base) const;
    bool tc_list_storage(const Expr& checked_base) const;
    // `resize` is a word of phase 4: a program written before it may have its own `resize` (a function, a native, a variable), and
    // that one keeps its meaning, as for `keys` and `values`.
    bool tc_own_resize() {
        if (natives->count("resize") || script_slots->count("resize") || lookup_var("resize")) return true;
        return !current_ns.empty() && (natives->count(current_ns + "::resize") || script_slots->count(current_ns + "::resize"));
    }   // the place lies in an element of a growable list or in a value of a map (it moves when that grows)
    bool tc_arg_is_list(CallExpr& c);
    bool tc_try_builtin_call(CallExpr& c);
    void tc_swap(ExprPtr& slot);
    void tc_resolve_slot(ExprPtr& slot);
    void resolve_tc_calls();

    void push_scope() {
        scopes.emplace_back();
        if (big_scopes.size() >= scopes.size()) big_scopes[scopes.size() - 1] = BigScope{};
    }
    void pop_scope()  { scopes.pop_back(); }
    void declare(const std::string& n, const Type* t, bool is_const,
                 bool local_array_view = false, Loc loc = {0, 0},
                 const Type* array_elem_ty = nullptr,
                 bool lambda_has_by_ref_capture = false,
                 LetStmt* decl_let = nullptr,
                 Param* decl_param = nullptr) {
        if (scopes.empty()) return;
        if (find_in_scope(scopes.size() - 1, n) >= 0) {
            sema_err("redeclaration of '" + n + "' in the same scope", loc.line, loc.col);
            return;
        }
        // F7 (loop/defer order): a local that may hold a stack view anywhere
        // in this fn is tainted from its declaration (compute_preseed_taint).
        if (preseed_taint && preseed_taint->count(n)) local_array_view = true;
        scopes.back().push_back({n, t, is_const, local_array_view, array_elem_ty,
                                 false, 0, false, lambda_has_by_ref_capture,
                                 false, decl_let, decl_param});
        // GA-SAFE-01b: a slice local that may hold a const view anywhere in this fn is
        // marked from its declaration (compute_preseed_const_views).
        if (preseed_const_views && t && t->is_slice) {
            auto it = preseed_const_views->find(n);
            if (it != preseed_const_views->end()) scopes.back().back().const_view_of = it->second;
        }
    }

    // A by-reference lambda env contains pointers into its creating frame.
    // Track direct lambdas and aliases so escape sites can reject them while
    // still allowing synchronous by-value lambda arguments.
    bool is_by_ref_capturing_lambda(const Expr& e) const {
        if (auto* le = ast_as<const LambdaExpr*>(&e)) {
            return !le->ref_capture_names.empty() ||
                   std::any_of(le->capture_by_ref.begin(), le->capture_by_ref.end(),
                               [](bool v) { return v; });
        }
        if (auto* id = ast_as<const Ident*>(&e)) {
            const Var* v = lookup_local_var(id->name);
            return v && v->ty && v->ty->is_lambda && v->lambda_has_by_ref_capture;
        }
        if (auto* cast = ast_as<const CastExpr*>(&e))
            return is_by_ref_capturing_lambda(*cast->operand);
        if (auto* t = ast_as<const TernaryExpr*>(&e))
            return is_by_ref_capturing_lambda(*t->then_e) ||
                   is_by_ref_capturing_lambda(*t->else_e);
        if (auto* a = ast_as<const AssignExpr*>(&e))
            return !a->compound && a->value && is_by_ref_capturing_lambda(*a->value);
        return false;
    }
    void reject_by_ref_lambda_escape(const Expr& e) {
        if (!e.ty || !e.ty->is_lambda || !is_by_ref_capturing_lambda(e)) return;
        // Tier 3 GC shared mutable cells: when GC environments are enabled
        // (`--gc-env` / `SemaLimits::gc_env`), by-ref captures live in
        // GcHeap-allocated cells traced from the lambda env's RefMap, so
        // escaping their creating frame is memory-safe.
        if (gc_env_enabled || (prog && prog->uses_gc_heap)) {
            if (current_func) current_func->lambda_env_escapes = true;
            if (prog) prog->uses_gc_heap = true;
            return;
        }
        sema_err("by-ref capture escapes creating frame — use by-value capture or GC env",
            e.loc.line, e.loc.col);
    }

    // The default closure backend stores captured values in the creating
    // function's stack frame.  Consequently, even a by-value closure has a
    // dangling env_ptr if it is returned, stored globally, or handed to an API
    // that retains it.  Sema cannot know whether a particular host will later
    // select CodeGenCtx::use_gc_env, so preserve the GC-supported program but
    // make every definite escape visible.  By-ref escapes remain hard errors
    // unless GC environments are enabled (gc_env_enabled), in which case
    // captured locals are boxed into GC-managed shared mutable cells.
    void report_lambda_env_escape(const Expr& e, const std::string& destination) {
        if (!e.ty || !e.ty->is_lambda) return;
        if (is_by_ref_capturing_lambda(e)) {
            if (!gc_env_enabled && !(prog && prog->uses_gc_heap)) {
                reject_by_ref_lambda_escape(e);
                return;
            }
            if (current_func) current_func->lambda_env_escapes = true;
            if (prog) prog->uses_gc_heap = true;
            return;
        }
        // K1-LAMBDA-ENV-UAR: without GC lambda environments the env is a
        // temp in the creating frame; once that frame returns, the lambda's
        // own call frame overlays it and every captured word (a captured fn
        // handle included) reads back attacker-shaped stack data. Sema cannot
        // see CodeGenCtx::use_gc_env, so it marks the fn and lowering/codegen
        // refuse to compile a marked fn without GC envs. Only a lambda LITERAL
        // with no captures is provably env-free; any other source (a local,
        // a param, an alias, a ternary) is assumed to carry captures.
        const auto* lit = ast_as<const LambdaExpr*>(&e);
        if (!(lit && lit->captures.empty()) && current_func)
            current_func->lambda_env_escapes = true;
        sema_warn("lambda " + destination +
             " may outlive its stack-allocated capture environment; compile with "
             "GC lambda environments or keep the lambda within its creating frame",
             e.loc.line, e.loc.col);
    }

    // iterable() hook (Tier 1, array case): infer the element type of an
    // array<T> handle from its creation expression. `array_new(elem_size, n)`
    // is the only way a handle is minted in script, and elem_size statically
    // determines the typed get/set family (1 -> u8, 4 -> f32, 8 -> i64). Used
    // both at the `let a = array_new(...)` declaration (to tag the Var) and at
    // the ForEachStmt iterable (for an inline `for (x in array_new(...))`).
    // Returns nullptr when the expression is not a (possibly cast-wrapped)
    // array_new call with a compile-time-constant elem_size.
    const Type* infer_array_elem_ty_from_call(const CallExpr* c) {
        if (c && c->is_native) {
            if (const HostIterEntry* he = host_iter_by_ctor(c->native_binding_name)) return &he->tag;
        }
        if (!c || !c->is_native || c->native_binding_name != "array_new") return nullptr;
        if (c->args.size() < 1) return nullptr;
        int64_t esz = 0;
        if (!try_eval_const_i64(*c->args[0], esz, checked_arith_)) return nullptr;
        if (esz == 1) return intern(make_prim(Prim::U8));
        if (esz == 4) return &type_f32();
        if (esz == 8) return &type_i64();
        return nullptr;  // unsupported elem size for typed for-each
    }
    // Unwrap a (possibly CastExpr-wrapped) initializer to find an array_new
    // call; returns the inferred element type or nullptr.
    const Type* infer_array_elem_ty_from_init(const Expr* init) {
        if (!init) return nullptr;
        if (auto* c = ast_as<const CallExpr*>(init)) return infer_array_elem_ty_from_call(c);
        if (auto* cast = ast_as<const CastExpr*>(init)) return infer_array_elem_ty_from_init(cast->operand.get());
        return nullptr;
    }
    // Infer the element type for a for-each iterable expression: an inline
    // array_new call, or a variable that was declared from one (tracked via
    // the Var::array_elem_ty tag, including aliases through a bare Ident
    // assignment). Returns nullptr if the iterable is not a provable array
    // handle (the caller then rejects it as a non-iterable).
    const Type* infer_iterable_array_elem_ty(const Expr& iter) {
        if (auto* c = ast_as<const CallExpr*>(&iter)) {
            if (const Type* t = infer_array_elem_ty_from_call(c)) return t;
        }
        if (auto* id = ast_as<const Ident*>(&iter)) {
            if (const Var* v = lookup_local_var(id->name)) {
                if (v->array_elem_ty) return v->array_elem_ty;
            }
        }
        return nullptr;
    }

    // NOTE (slice-escape safety, stage 1 vs stage 2): this function tracks
    // stack-backed slices (ViewExpr over a non-global fixed array, a StringLit
    // that resolved to slice<u8>, and aliases through Ident/Ternary). The escape
    // GUARDS that consume it are: return (ReturnStmt), global-Ident-store
    // (AssignExpr Ident target), and global-rooted FieldExpr/IndexExpr-store
    // (AssignExpr else-if branch) — these close C1/C2a/C2b for both the
    // local_array_view class and the StringLit class.
    //
    // STAGE 2 (this pass): C3 + C5 are closed with a borrow/escape analysis
    // instead of a blanket call-site reject:
    //   - C3 (native retain): NativeSig gains a `retains` bool. A stack-backed
    //     slice passed to a `retains=true` native is rejected at the call site
    //     (the native stores the ptr past the call -> it dangles). A copying
    //     native (retains=false, the default; string_from_slice copies) is
    //     allowed. No shipped native retains, so C3 is "accidentally safe";
    //     the field + guard are the annotation surface for a future retaining
    //     native.
    //   - C5 (script fn / fn-handle / cross-module): for a direct named script
    //     call, a pre-pass computes per-fn `borrowed_params` (slice params that
    //     flow into the return) and `retained_params` (slice params stored to a
    //     global inside the fn). A RETAINED param rejects at the call site (the
    //     escape is inside the fn, invisible to the caller's guards). A BORROWED
    //     param does NOT reject at the call site — instead is_local_array_view()
    //     (below) recognizes the CallExpr as itself a stack-backed slice, so the
    //     call RESULT is tagged localview and the caller's OWN C1/C2a/C2b
    //     guards catch the escape at the actual escape point (return / global-
    //     store). This is what keeps return_slice_defer working: the result is
    //     tagged localview, but synchronous reads (r[0], r[1]) are not escape
    //     sites. Indirect (fn-handle) and cross-module calls can't see the
    //     callee body, so a stack-backed slice arg is conservatively rejected
    //     at the call site (sound; no existing test passes a slice to either).
    // See demo/SLICE_ESCAPE_SAFETY_INVESTIGATION.md §6.3/§8 and the ROADMAP's
    // slice-escape Stage 2 entry.
    // Security audit F7: does type `t` hold a slice anywhere inside it (a
    // slice itself, a struct with a slice field, a fixed array of either,
    // recursively)? Such a value can carry a {ptr,len} into a stack frame, so
    // every escape guard applies to it, not only to bare slice values.
    //
    // Answered from a per-struct memo (RV-frontend-0, round 3b): the plain
    // recursive walk visited every PATH of the struct-type DAG, exponential
    // in its nesting (struct S{k} { a: S{k-1}; b: S{k-1}; c: S{k-1}; } made
    // each query on S17 3^17 calls; the borrow/retain pre-pass asks once per
    // alias-closure step, so a 2 KB program ran for minutes). The answer is
    // the same as the depth-capped walk's: a slice anywhere in the type
    // tree, or a tree reaching past depth 64 from the query (fail closed).
    //
    // A TypeShape is (does the predicate hit some node, how deep the tree
    // goes below its root), the height saturated at TYPE_SHAPE_CAP: every
    // depth from 65 on gives the same answer (true), so the saturated
    // height is a property of the type alone and memoizable per struct.
    // No recursion: an element chain is followed in a loop (at most
    // TYPE_SHAPE_CAP levels), and the struct memo is filled by an explicit
    // post-order DFS, so neither deep array nesting nor a 256-level struct
    // chain touches the native stack or a frontend depth counter (the old
    // walk never went past 65 frames either).
    static constexpr int TYPE_SHAPE_CAP = 65;
    struct TypeShape {
        bool hit;     // the predicate holds at some node of the type tree
        int height;   // deepest node below the root, saturated at TYPE_SHAPE_CAP
    };
    mutable std::unordered_map<std::string, TypeShape> slice_shape_memo;
    static int type_shape_add(int h, int d) { return std::min(TYPE_SHAPE_CAP, h + d); }
    // The shape of `t` (non-null) down to its first struct node, which is
    // returned in `pending` (with its depth) when it is not memoized yet.
    // `hit(t)`: the predicate at one node; `elem(t, e)`: true when the walk
    // descends into an element type (e may be null: no deeper node) instead
    // of the struct fields.
    template <class Hit, class Elem>
    TypeShape type_shape_chain(const Type* t, const std::unordered_map<std::string, TypeShape>& memo, Hit hit,
                               Elem elem, const Type*& pending) const {
        pending = nullptr;
        for (int level = 0;; ++level) {
            if (level >= TYPE_SHAPE_CAP) return {false, TYPE_SHAPE_CAP};
            if (hit(t)) return {true, level};
            const Type* e = nullptr;
            if (elem(t, e)) {
                if (!e) return {false, level};
                t = e;
                continue;
            }
            if (!is_registered_struct(t)) return {false, level};
            br_tick(t->struct_name.size() >> 6);   // the memo lookup hashes the name
            auto it = memo.find(t->struct_name);
            if (it == memo.end()) { pending = t; return {false, level}; }
            return {it->second.hit, type_shape_add(it->second.height, level)};
        }
    }
    template <class Hit, class Elem>
    TypeShape type_shape(const Type* t, std::unordered_map<std::string, TypeShape>& memo, Hit hit,
                         Elem elem) const {
        const Type* pending = nullptr;
        const TypeShape s = type_shape_chain(t, memo, hit, elem, pending);
        if (!pending) return s;
        // Fill the memo for `pending` and every struct it reaches: post-order
        // DFS. A struct met again while still on the stack is a by-value
        // cycle - an unbounded tree, which the capped walk always cut (true).
        // (Walks `fields` itself, as the old walk did: a host-built table
        // may fill it without `field_names`.)
        using FieldIt = std::unordered_map<std::string, StructFieldLayout>::const_iterator;
        struct Frame { const std::string* name; FieldIt next, end; TypeShape acc; };
        std::vector<Frame> stack;
        std::unordered_set<std::string> on_stack;
        auto open = [&](const std::string& n) {
            on_stack.insert(n);
            const StructLayout& L = structs->at(n);
            stack.push_back({&n, L.fields.begin(), L.fields.end(), {false, 0}});
        };
        open(pending->struct_name);
        while (!stack.empty()) {
            Frame& fr = stack.back();
            if (fr.next != fr.end) {
                const Type* ft = fr.next->second.ty;
                if (!ft) { ++fr.next; continue; }
                const Type* sub = nullptr;
                TypeShape fs = type_shape_chain(ft, memo, hit, elem, sub);
                if (sub) {
                    if (!on_stack.count(sub->struct_name)) { open(sub->struct_name); continue; }   // revisit this field after
                    fs = {false, TYPE_SHAPE_CAP};   // by-value cycle
                }
                ++fr.next;
                fr.acc.hit = fr.acc.hit || fs.hit;
                fr.acc.height = std::max(fr.acc.height, type_shape_add(fs.height, 1));
                continue;
            }
            const std::string& done = *fr.name;
            memo.emplace(done, fr.acc);
            on_stack.erase(done);
            stack.pop_back();
        }
        return type_shape_chain(t, memo, hit, elem, pending);
    }
    bool type_contains_slice(const Type* t, int depth = 0) const {
        if (!t) return false;
        if (depth > 64) return true;   // fail closed on absurd nesting
        const TypeShape s = type_shape(t, slice_shape_memo,
            [](const Type* x) { return x->is_slice; },
            [](const Type* x, const Type*& e) { e = x->elem.get(); return x->array_len > 0; });
        return s.hit || s.height > 64 - depth;
    }
    // Does the view `base[..]` point into the globals block? True only when
    // `base` is a by-value fixed array reached from a GLOBAL root through
    // struct fields and fixed-array elements (and elements of a view that is
    // itself over such storage, `G[..][i][..]`): that storage lives in the
    // module's globals block, which outlives every frame, so the slice may
    // be returned or stored in a global. Everything else stays a frame view:
    // a local, a by-value parameter (a copy in the callee's frame), a lambda
    // capture, an element behind a slice (its backing store is unknown),
    // and any root that is not a plain name (a call result, a literal).
    // `type_of(expr)` gives the static type of a path node (the checked type
    // after check_expr, the declared type in the pre-pass) and
    // `is_global(name)` whether a bare name resolves to a global at the point
    // of the view (not shadowed by a local, a parameter or a capture); both
    // answer null/false when unknown, which keeps the view local.
    template <class TypeOf, class IsGlobal>
    bool view_base_in_globals(const Expr& base, TypeOf type_of, IsGlobal is_global) const {
        const Type* top = type_of(base);
        if (!top || top->is_slice || top->array_len == 0) return false;
        const Expr* r = &base;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) {
                const Type* st = type_of(*fe->base);
                if (!st || st->is_slice || st->array_len > 0 || !is_registered_struct(st)) return false;
                r = fe->base.get();
                continue;
            }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                if (auto* inner = ast_as<const ViewExpr*>(ix->base.get())) {
                    const Type* at = type_of(*inner->base);
                    if (!at || at->is_slice || at->array_len == 0) return false;
                    r = inner->base.get();   // element of a view = element of the viewed array
                    continue;
                }
                const Type* at = type_of(*ix->base);
                if (!at || at->is_slice || at->array_len == 0) return false;
                r = ix->base.get();
                continue;
            }
            auto* id = ast_as<const Ident*>(r);
            return id && is_global(id->name);
        }
    }
    // F7: is_local_array_view answers "may this VALUE (a slice, or an
    // aggregate containing slices) reference this frame's stack?". Beyond the
    // original ViewExpr/StringLit/tagged-Ident/ternary/borrowing-call shapes it
    // now covers slice ArrayLits (backed by a frame temp), struct/fixed-array
    // literals with a local-view element, field/element reads of a tainted
    // aggregate, casts, and script calls returning a slice-holding aggregate
    // from local-view arguments. A view `X[..]` is a frame view unless X is
    // global storage (view_base_in_globals); an ArrayLit never is.
    bool is_local_array_view(const Expr& e) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::is_local_array_view");
        if (auto* vw = ast_as<const ViewExpr*>(&e)) {
            // GA-LANG-04: a sub-slice / `s[..]` of a SLICE borrows whatever the
            // slice borrows: answer for the base value itself.
            if (vw->base->ty && vw->base->ty->is_slice) return is_local_array_view(*vw->base);
            return !view_base_in_globals(
                *vw->base, [](const Expr& x) { return x.ty; },
                [this](const std::string& n) { return !lookup_local_var(n) && is_global_in(n, current_gns); });
        }
        // A slice-typed ArrayLit materializes into a compiler frame temp
        // (alloc_arr_temp + MakeSlice): `return [1,2,3];` would dangle.
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            if (al->ty && al->ty->is_slice) return true;
            for (const auto& el : al->elements)
                if (el && is_local_array_view(*el)) return true;
            return false;
        }
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            for (const auto& kv : sl->fields)
                if (kv.second && is_local_array_view(*kv.second)) return true;
            return false;
        }
        if (auto* cast = ast_as<const CastExpr*>(&e))
            return is_local_array_view(*cast->operand);
        // A field/element read of a tainted aggregate (or of a slice that
        // points at this frame) may itself be a stack-backed slice.
        if (auto* fe = ast_as<const FieldExpr*>(&e)) {
            // GA-LANG-14 phase 2: `xs[..]` of a growable list is the slice `xs.s[0].v`; the list can move when it grows, so the
            // view stays in the frame (it may go down into calls and locals, never into a return, a global or a field).
            if (fe->tc_internal && (fe->field == "v" || fe->field == "b")) return true;
            return type_contains_slice(e.ty) && is_local_array_view(*fe->base);
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) {
            if (ix->tc_lowered) return is_local_array_view(*ix->tc_lowered);   // a text of a map: a view of its letters
            return type_contains_slice(e.ty) && is_local_array_view(*ix->base);
        }
        // A StringLit that resolved to slice<u8> (NOT promoted to a `string`
        // handle via implicit_to_string) backs into a compiler-hidden stack
        // temp frame slot (codegen's alloc_str_temp) — the same lifetime shape
        // as a ViewExpr over a fixed array. Track it so the existing escape
        // guards (return, global-store) and the FieldExpr-global-store guard
        // below cover StringLit-derived slices too. A StringLit promoted to a
        // `string` handle has ty->is_slice == false (its ty is the `string`
        // struct type), so this returns false for it — correct (the handle is
        // owned and persistent). sl->ty is set in the StringLit check_expr
        // case before any guard can run.
        if (auto* sl = ast_as<const StringLit*>(&e))
            return sl->ty && sl->ty->is_slice;
        if (auto* id = ast_as<const Ident*>(&e)) {
            for (int i = int(scopes.size()) - 1; i >= 0; --i)
                for (const auto& v : scopes[size_t(i)])
                    if (v.name == id->name) return v.local_array_view;
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e))
            return is_local_array_view(*t->then_e) || is_local_array_view(*t->else_e);
        if (auto* a = ast_as<const AssignExpr*>(&e))
            return !a->compound && a->value && is_local_array_view(*a->value);
        // C5 propagation (Stage 2): a direct named script call whose callee
        // BORROWS one of its slice params into the return value, called with a
        // stack-backed slice in that arg position, is ITSELF a stack-backed
        // slice — the returned slice aliases the caller's frame-local backing
        // store. Tag it so the caller's own C1 (return) / C2a (global-store) /
        // C2b (field-store) guards fire at the actual escape point, NOT at this
        // call. This is the key to keeping the synchronous pattern
        // `let r = return_slice_defer(s); r[0];` valid: r is tagged localview,
        // but r[0] is a read (not an escape), so no guard fires. A NATIVE call
        // is never localview here — a native's return value is host-owned (a
        // handle or a host slice), never an alias of the caller's frame. Only
        // direct named script calls (not indirect / cross-module — those can't
        // be proven to borrow) propagate.
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            if (c->tc_lowered) return is_local_array_view(*c->tc_lowered);   // get(m, k, d) of a text-value map
            // Resolved by qualified key (XK-NS-RETAIN): after check_expr the
            // name is already qualified; the namespace context covers a call
            // inspected before its own check.
            auto ssi = script_sigs.find(resolve_script_call_key(*c, current_ns));
            if (ssi != script_sigs.end()) {
                for (size_t j : ssi->second.borrowed_params) {
                    const Expr* a = call_arg_for_param(*c, j);
                    if (a && is_local_array_view(*a)) return true;
                }
            }
        }
        return false;
    }
    // The argument expression bound to callee param `j` (a method-call
    // receiver is param 0), or nullptr.
    static const Expr* call_arg_for_param(const CallExpr& c, size_t j) {
        if (c.receiver) {
            if (j == 0) return c.receiver.get();
            --j;
        }
        return j < c.args.size() ? c.args[j].get() : nullptr;
    }
    // F7: escape guard predicate for a value of type `t` produced by `e`.
    bool is_local_view_value(const Type* t, const Expr& e) const {
        return t && type_contains_slice(t) && is_local_array_view(e);
    }

    // --- slice-escape Stage 2 pre-pass: per-fn borrow/retain analysis ---
    //
    // Security repair (F7 / K2-SEMA-RETAIN-ALIAS / XK-NS-RETAIN): the
    // borrow/retain facts used to be computed from the RAW syntax of each
    // return value / global store - `return p` or `g = p` - so any alias of a
    // slice param through a callee local (`let t = p; g = t;`,
    // `let l = S{ s: p }; ga[0] = l;`, `l.s = p; return l;`) was invisible and
    // a caller's stack slice escaped into a global or out of its frame. The
    // pre-pass now runs a per-fn, name-based, flow-insensitive alias closure:
    // every local that is ever bound (let, assignment to it or to a field /
    // element of it, for-each var, match binding) from a value that may carry
    // the param's slice data joins the param's alias set; the facts are then
    // computed against the whole set. Pre-passes run before check_expr, so
    // there are no expression types: a small environment of DECLARED types
    // (params, annotated / simply-inferred lets, globals) filters out reads
    // that provably yield no slice (`s[0]` of an i64[]); unknown types are
    // treated as possibly slice-carrying (conservative).
    struct PrepassEnv {
        std::unordered_map<std::string, const Type*> types;   // nullptr = unknown
        std::unordered_set<std::string> locals;               // params + every local binding name
        std::unordered_set<std::string> captures;             // a lambda body's capture names (they shadow globals)
        void bind(const std::string& n, const Type* t) {
            locals.insert(n);
            auto it = types.find(n);
            if (it == types.end()) types.emplace(n, t);
            else if (it->second && (!t || !it->second->same(*t))) it->second = nullptr;  // shadowed: unknown
        }
    };
    // Borrow/retain step meter (RV-frontend-0, round 3b; the budget and its
    // guarantee are described at compute_borrow_retain). br_tick charges
    // `units` steps and throws BorrowRetainBudgetExceeded once the total
    // passes br_limit, which is UINT64_MAX (no limit) outside that pass.
    struct BorrowRetainBudgetExceeded {};
    mutable uint64_t br_steps = 0;
    mutable uint64_t br_limit = UINT64_MAX;
    void br_tick(uint64_t units = 1) const {
        br_steps += units;
        if (br_steps > br_limit) throw BorrowRetainBudgetExceeded{};
    }
    // A name lookup hashes the whole name: a name of 64 bytes or more costs
    // one more step per 64 bytes, so a long identifier cannot make one step
    // arbitrarily expensive.
    static uint64_t br_name_units(size_t bytes) { return 1 + (bytes >> 6); }
    // The bytes call resolution hashes for one call (its name, module alias
    // and the caller's namespace prefix).
    static size_t br_call_name_bytes(const CallExpr& c, const std::string& ns) {
        return c.name.size() + c.module_alias.size() + ns.size();
    }
    bool resolve_const_index_ident(const Ident& id, int64_t& out) const {
        if (const Var* v = lookup_local_var(id.name)) {
            if (v->from_outer_frame || !v->has_const_int) return false;
            out = v->const_int_val;
            return true;
        }
        const std::string gk = global_key_in(id.name, current_gns);
        if (gk.empty()) return false;
        auto it = const_global_ints.find(gk);
        if (it == const_global_ints.end()) return false;
        out = it->second;
        return true;
    }
    bool try_eval_const_index(const Expr& e, int64_t& out) const {
        ConstIndexLookup lookup{this, [](const void* ctx, const Ident& id, int64_t& v) {
            return static_cast<const Checker*>(ctx)->resolve_const_index_ident(id, v);
        }};
        return try_eval_const_index_exact(e, out, lookup);
    }
    mutable std::unordered_map<const Type*, const Type*> prepass_slice_cache;
    const Type* prepass_slice_of(const std::shared_ptr<Type>& elem) const {
        auto it = prepass_slice_cache.find(elem.get());
        if (it != prepass_slice_cache.end()) return it->second;
        prog->type_store.push_back(std::make_shared<Type>(make_slice(elem)));
        const Type* res = prog->type_store.back().get();
        prepass_slice_cache.emplace(elem.get(), res);
        return res;
    }
    // The statically known type of a path expression (Ident / field / element
    // chain), or nullptr. (Each level charges the step meter: a path read
    // walks up to 64 levels per node an expression walk visits.)
    const Type* prepass_path_type(const Expr& e, const PrepassEnv& env, int depth = 0) const {
        if (depth > 64) return nullptr;
        if (auto* id = ast_as<const Ident*>(&e)) {
            br_tick(br_name_units(id->name.size()));
            if (env.locals.count(id->name)) {
                auto it = env.types.find(id->name);
                return it != env.types.end() ? it->second : nullptr;
            }
            const std::string gk = global_key_in(id->name, prepass_gns);
            return !gk.empty() ? globals.find(gk)->second.ty : nullptr;
        }
        if (auto* fe = ast_as<const FieldExpr*>(&e)) {
            br_tick(br_name_units(fe->field.size()));
            const Type* bt = prepass_path_type(*fe->base, env, depth + 1);
            if (bt) br_tick(bt->struct_name.size() >> 6);   // the layout lookup hashes it
            // `.len` of a slice / fixed array is an i64 (holds no slice)
            if (bt && fe->field == "len" && (bt->is_slice || (bt->array_len > 0 && !bt->is_gc_ref)))
                return &type_i64();
            if (!bt || !is_registered_struct(bt)) return nullptr;
            const auto& L = structs->at(bt->struct_name);
            auto f = L.fields.find(fe->field);
            return f != L.fields.end() ? f->second.ty : nullptr;
        }
        if (auto* vw = ast_as<const ViewExpr*>(&e)) {
            br_tick();
            // A view of a slice is that same slice type; a view of a fixed
            // array is its interned (cached) slice type.
            const Type* bt = prepass_path_type(*vw->base, env, depth + 1);
            if (!bt) return nullptr;
            if (bt->is_slice) return bt;
            if (!bt->is_gc_ref && bt->array_len > 0 && bt->elem)
                return prepass_slice_of(bt->elem);
            return nullptr;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) {
            br_tick();
            if (auto* inner = ast_as<const ViewExpr*>(ix->base.get())) {
                const Type* bt = prepass_path_type(*inner->base, env, depth + 1);
                if (bt && bt->is_slice && bt->elem) return bt->elem.get();
                if (bt && !bt->is_slice && bt->array_len > 0 && bt->elem) return bt->elem.get();
                return nullptr;
            }
            const Type* bt = prepass_path_type(*ix->base, env, depth + 1);
            if (bt && (bt->is_slice || bt->array_len > 0) && bt->elem) return bt->elem.get();
            return nullptr;
        }
        return nullptr;
    }
    bool prepass_may_hold_slice(const Type* t) const { return !t || type_contains_slice(t); }

    // Does `e` evaluate to a value that may carry slice data from any name in
    // `names` (a slice-holding param and its aliases)? Directly as an Ident,
    // through a view / field / element read (unless the read's static type
    // holds no slice), a struct / array literal, a ternary branch, a cast, an
    // assignment's value, or transitively via a script call that BORROWS the
    // argument position (the fixed point in compute_borrow_retain converges).
    bool expr_refs_alias(const Expr& e, const std::unordered_set<std::string>& names,
                         const PrepassEnv& env) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::expr_refs_alias");
        br_tick();   // one metered step per node visited (compute_borrow_retain)
        if (auto* id = ast_as<const Ident*>(&e)) {
            br_tick(id->name.size() >> 6);
            return names.count(id->name) != 0;
        }
        if (auto* v = ast_as<const ViewExpr*>(&e))
            return expr_refs_alias(*v->base, names, env);
        if (auto* fe = ast_as<const FieldExpr*>(&e)) {
            if (!prepass_may_hold_slice(prepass_path_type(e, env))) return false;
            return expr_refs_alias(*fe->base, names, env);
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) {
            if (!prepass_may_hold_slice(prepass_path_type(e, env))) return false;
            return expr_refs_alias(*ix->base, names, env);
        }
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            for (const auto& kv : sl->fields)
                if (kv.second && expr_refs_alias(*kv.second, names, env)) return true;
            return false;
        }
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            for (const auto& el : al->elements)
                if (el && expr_refs_alias(*el, names, env)) return true;
            return false;
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e))
            return expr_refs_alias(*t->then_e, names, env) || expr_refs_alias(*t->else_e, names, env);
        if (auto* cast = ast_as<const CastExpr*>(&e))
            return expr_refs_alias(*cast->operand, names, env);
        if (auto* a = ast_as<const AssignExpr*>(&e))
            return !a->compound && a->value && expr_refs_alias(*a->value, names, env);
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            // RC44: the result of a call whose body is not resolved here (a
            // fn handle / lambda value, cross-module, retaining native) may
            // be one of its slice arguments: borrowed if any possible target
            // borrows that position, or - target set unknown - if any
            // argument refers to the alias set at all.
            br_tick(br_call_name_bytes(*c, prepass_ns) >> 6);
            if (call_body_is_opaque(*c, prepass_ns, &env)) {
                const ArityFacts* cands = nullptr;
                const bool precise = opaque_call_facts(*c, env, cands);
                const size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
                for (size_t j = 0; j < nargs; ++j) {
                    br_tick();
                    const Expr* a = call_arg_for_param(*c, j);
                    if (!a || !expr_refs_alias(*a, names, env)) continue;
                    if (!precise || cands->borrowed.count(j)) return true;
                }
                return false;
            }
            const ScriptSig* callee = prepass_find_sig(*c, prepass_ns);
            if (!callee) return false;
            for (size_t j : callee->borrowed_params) {
                br_tick();
                const Expr* a = call_arg_for_param(*c, j);
                if (a && expr_refs_alias(*a, names, env)) return true;
            }
            return false;
        }
        return false;
    }

    // Scan a fn body for the shapes the pre-passes need:
    //   - return_values: every `return <expr>` / `yield <expr>` value.
    //   - stores: every non-compound assignment (target, value), anywhere.
    //   - lets: every let (name, declared type, init), including for-inits.
    //   - binds: for-each vars (bound to an ELEMENT of the iterable) and match
    //     struct-pattern bindings (bound to a field of the subject).
    //   - script_calls: every direct CallExpr (filtered by resolution later).
    //   - names: every local binding name (lets, for-each, match, catch).
    struct BorrowScan {
        std::vector<const Expr*> return_values;
        std::vector<std::pair<const Expr*, const Expr*>> stores;
        struct Let { std::string name; const Type* ty; const Expr* init; bool is_const = false; };
        std::vector<Let> lets;
        std::vector<std::pair<std::string, const Expr*>> binds;
        std::vector<bool> bind_is_foreach;   // parallel to binds: a for-each variable (its element type is that of the iterable)
        std::vector<const CallExpr*> script_calls;
        std::vector<const Expr*> write_targets;   // every assignment target (plain, compound, ++/--)
        std::vector<std::string> names;
        uint64_t nodes = 0;   // statements + expressions scanned (sizes the borrow/retain budget)
        bool has_view = false;      // a view `x[..]` stands somewhere in the body
        bool has_literal = false;   // an array or string literal does (as a slice it lives in the frame)
    };
    void scan_body_for_escapes(const Block& b, BorrowScan& out) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::scan_body_for_escapes");
        for (const auto& s : b.stmts) scan_stmt_for_escapes(*s, out);
    }
    void scan_stmt_for_escapes(const Stmt& st, BorrowScan& out) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::scan_stmt_for_escapes");
        ++out.nodes;
        const Stmt* s = &st;
        if (auto* rs = ast_as<const ReturnStmt*>(s)) {
            if (rs->value) {
                out.return_values.push_back(rs->value.get());
                // F65: a retaining call INSIDE the return value
                // (`return store(s);`) is a retain source too.
                scan_expr_for_escapes(*rs->value, out);
            }
            return;
        }
        // F65: try/catch bodies, throw and yield values.
        if (auto* tc = ast_as<const TryCatchStmt*>(s)) {
            scan_body_for_escapes(tc->try_body, out);
            for (const auto& cc : tc->catches) {
                if (!cc.name.empty()) out.names.push_back(cc.name);
                scan_body_for_escapes(cc.body, out);
            }
            return;
        }
        if (auto* th = ast_as<const ThrowStmt*>(s)) {
            if (th->value) scan_expr_for_escapes(*th->value, out);
            return;
        }
        if (auto* ys = ast_as<const YieldStmt*>(s)) {
            if (ys->value) {
                out.return_values.push_back(ys->value.get());   // a yield hands the value out
                scan_expr_for_escapes(*ys->value, out);
            }
            return;
        }
        if (auto* es = ast_as<const ExprStmt*>(s)) { scan_expr_for_escapes(*es->expr, out); return; }
        if (auto* ls = ast_as<const LetStmt*>(s)) {
            out.lets.push_back({ls->name, ls->ty.get(), ls->init.get(), ls->const_kw});
            out.names.push_back(ls->name);
            if (ls->init) scan_expr_for_escapes(*ls->init, out);
            return;
        }
        // A defer may carry an AssignExpr (defer g = s;) that stores at
        // block exit, or a retaining call.
        if (auto* ds = ast_as<const DeferStmt*>(s)) { if (ds->expr) scan_expr_for_escapes(*ds->expr, out); return; }
        if (auto* dl = ast_as<const DeleteStmt*>(s)) { if (dl->expr) scan_expr_for_escapes(*dl->expr, out); return; }
        if (auto* is = ast_as<const IfStmt*>(s)) {
            for_each_if_arm(*is, [&](const IfStmt& arm) {
                if (arm.cond) scan_expr_for_escapes(*arm.cond, out);
                scan_body_for_escapes(arm.then_b, out);
            }, [&](const Block& eb) { scan_body_for_escapes(eb, out); });
            return;
        }
        if (auto* ws = ast_as<const WhileStmt*>(s)) {
            if (ws->cond) scan_expr_for_escapes(*ws->cond, out);
            scan_body_for_escapes(ws->body, out);
            return;
        }
        if (auto* fs = ast_as<const ForStmt*>(s)) {
            if (fs->init) scan_stmt_for_escapes(*fs->init, out);
            if (fs->cond) scan_expr_for_escapes(*fs->cond, out);
            if (fs->step) scan_expr_for_escapes(*fs->step, out);
            scan_body_for_escapes(fs->body, out);
            return;
        }
        if (auto* dw = ast_as<const DoWhileStmt*>(s)) {
            scan_body_for_escapes(dw->body, out);
            if (dw->cond) scan_expr_for_escapes(*dw->cond, out);
            return;
        }
        if (auto* fe = ast_as<const ForEachStmt*>(s)) {
            if (fe->iter) {
                scan_expr_for_escapes(*fe->iter, out);
                if (fe->var2.empty()) {
                    out.binds.push_back({fe->var, fe->iter.get()});
                    out.bind_is_foreach.push_back(true);
                } else {   // `for (i, x in xs)`, `for (k, v in m)`: the element (the value) is the second name; the first is an index or a key
                    out.binds.push_back({fe->var, fe->iter.get()});
                    out.bind_is_foreach.push_back(false);
                    out.binds.push_back({fe->var2, fe->iter.get()});
                    out.bind_is_foreach.push_back(true);
                }
            }
            out.names.push_back(fe->var);
            if (!fe->var2.empty()) out.names.push_back(fe->var2);
            scan_body_for_escapes(fe->body, out);
            return;
        }
        if (auto* bs = ast_as<const BlockStmt*>(s)) { scan_body_for_escapes(bs->block, out); return; }
        if (auto* sw = ast_as<const SwitchStmt*>(s)) {
            if (sw->subject) scan_expr_for_escapes(*sw->subject, out);
            for (const auto& c : sw->cases) scan_body_for_escapes(c.body, out);
            return;
        }
        if (auto* ms = ast_as<const MatchStmt*>(s)) {
            if (ms->subject) scan_expr_for_escapes(*ms->subject, out);
            for (const auto& arm : ms->arms) {
                if (arm.has_struct_pat)
                    for (const auto& pf : arm.struct_pat.fields) {
                        if (pf.literal) continue;   // a literal field is matched, not bound
                        out.names.push_back(pf.name);
                        if (ms->subject) { out.binds.push_back({pf.name, ms->subject.get()}); out.bind_is_foreach.push_back(false); }
                    }
                if (arm.guard) scan_expr_for_escapes(*arm.guard, out);
                scan_body_for_escapes(arm.body, out);
            }
            return;
        }
        // BreakStmt / ContinueStmt / StaticAssertStmt: no escape shapes.
    }
    // Scan a single expression tree for nested assignments, direct script
    // calls, and recurse through compound expressions.
    void scan_expr_for_escapes(const Expr& e, BorrowScan& out) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::scan_expr_for_escapes");
        ++out.nodes;
        if (auto* a = ast_as<const AssignExpr*>(&e)) {
            if (a->target) out.write_targets.push_back(a->target.get());
            if (!a->compound && a->target && a->value)
                out.stores.push_back({a->target.get(), a->value.get()});
            // (F65) recurse into the target too: `t[store(s)] = 5`.
            if (a->value) scan_expr_for_escapes(*a->value, out);
            if (a->target) scan_expr_for_escapes(*a->target, out);
            return;
        }
        if (auto* b = ast_as<const BinExpr*>(&e)) {
            scan_expr_for_escapes(*b->lhs, out);
            scan_expr_for_escapes(*b->rhs, out);
            return;
        }
        if (auto* u = ast_as<const UnaryExpr*>(&e)) { scan_expr_for_escapes(*u->operand, out); return; }
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            out.script_calls.push_back(c);
            if (c->receiver) scan_expr_for_escapes(*c->receiver, out);
            for (const auto& a : c->args) scan_expr_for_escapes(*a, out);
            if (c->indirect_target) scan_expr_for_escapes(*c->indirect_target, out);
            if (c->lambda_target) scan_expr_for_escapes(*c->lambda_target, out);
            return;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) {
            scan_expr_for_escapes(*ix->base, out);
            scan_expr_for_escapes(*ix->index, out);
            return;
        }
        if (auto* fe = ast_as<const FieldExpr*>(&e)) { scan_expr_for_escapes(*fe->base, out); return; }
        if (auto* v = ast_as<const ViewExpr*>(&e)) { out.has_view = true; scan_expr_for_escapes(*v->base, out); if (v->lo) scan_expr_for_escapes(*v->lo, out); if (v->hi) scan_expr_for_escapes(*v->hi, out); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) {
            if (t->cond) scan_expr_for_escapes(*t->cond, out);
            scan_expr_for_escapes(*t->then_e, out);
            scan_expr_for_escapes(*t->else_e, out);
            return;
        }
        if (auto* cast = ast_as<const CastExpr*>(&e)) { scan_expr_for_escapes(*cast->operand, out); return; }
        // F65: struct/array literal fields can hold retaining calls.
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            for (const auto& kv : sl->fields) if (kv.second) scan_expr_for_escapes(*kv.second, out);
            return;
        }
        if (auto* ne = ast_as<const NewExpr*>(&e)) {
            for (const auto& kv : ne->fields) if (kv.second) scan_expr_for_escapes(*kv.second, out);
            for (const auto& a : ne->args) if (a) scan_expr_for_escapes(*a, out);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&e)) {
            if (d->operand) scan_expr_for_escapes(*d->operand, out);
            return;
        }
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            out.has_literal = true;
            for (const auto& el : al->elements) if (el) scan_expr_for_escapes(*el, out);
            return;
        }
        if (ast_as<const StringLit*>(&e)) { out.has_literal = true; return; }
        // IntLit/FloatLit/BoolLit/StringLit/Ident/SizeofExpr/OffsetofExpr/
        // EnumAccessExpr/FnHandleExpr: no nested shapes. (A LambdaExpr body is
        // its own synthetic fn, scanned on its own.)
    }
    // The root Ident name of an assignment target (through field / element
    // hops), or "".
    static std::string assign_root_name(const Expr& target) {
        const Expr* r = &target;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) { r = fe->base.get(); continue; }
            if (auto* ix = ast_as<const IndexExpr*>(r)) { r = ix->base.get(); continue; }
            break;
        }
        auto* id = ast_as<const Ident*>(r);
        return id ? id->name : std::string();
    }
    // May a store to `target` write memory that outlives this call? True for a
    // global-rooted target (even when a local of the same name exists
    // somewhere in the fn - conservative), a target that dereferences a slice
    // (or a value of unknown type) on the way, or a non-Ident root.
    // `says[who] = what;` of a map of texts: the map takes a copy of the letters, so neither the map nor anything else keeps the value's
    // memory. Such a store binds nothing (a helper `fn say(who: u8[], what: u8[])` may be given a literal, a view of a local buffer or
    // the text of a map, and a map that was given such a text is no holder of a stack view).
    bool store_copies_text(const Expr& target, const PrepassEnv& env) const {
        auto* ix = ast_as<const IndexExpr*>(&target);
        return ix && ix->base && tc::is_text_value_map(prepass_path_type(*ix->base, env));
    }
    bool store_target_may_escape(const Expr& target, const PrepassEnv& env) const {
        const Expr* r = &target;
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(r)) { r = fe->base.get(); continue; }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                const Type* bt = prepass_path_type(*ix->base, env);
                if (r == &target && tc::is_text_value_map(bt)) return false;   // the map copies the letters: store_copies_text
                if (!bt || bt->is_slice) return true;
                r = ix->base.get(); continue;
            }
            break;
        }
        auto* id = ast_as<const Ident*>(r);
        if (!id) return true;
        if (is_global_in(id->name, prepass_gns)) return true;
        return false;
    }
    PrepassEnv build_prepass_env(const FuncDecl& f, const BorrowScan& scan) const {
        PrepassEnv env;
        for (const auto& p : f.params) env.bind(p.name, p.ty.get());
        for (const auto& n : scan.names) env.locals.insert(n);
        for (const auto& c : f.lambda_captures) env.captures.insert(c);
        // two passes so a let inferred from an earlier-declared local resolves
        for (int pass = 0; pass < 2; ++pass)
            for (const auto& l : scan.lets)
                env.bind(l.name, l.ty ? l.ty : (l.init ? prepass_path_type(*l.init, env) : nullptr));
        // A for-each variable over a slice or array has the element type: `for (c in text)` binds a u8, which holds no slice, so it can
        // never carry the borrowed data of `text` (a false alarm for every copy loop). Only when every binding of the name is of that
        // kind and no let reuses it (the analysis is flow-insensitive).
        std::unordered_map<std::string, const Type*> fe_elem;
        std::unordered_set<std::string> fe_bad;
        for (const auto& l : scan.lets) fe_bad.insert(l.name);
        for (const auto& p : f.params) fe_bad.insert(p.name);
        for (const auto& c : f.lambda_captures) fe_bad.insert(c);
        for (size_t i = 0; i < scan.binds.size(); ++i) {
            const auto& b = scan.binds[i];
            const Type* et = nullptr;
            if (i < scan.bind_is_foreach.size() && scan.bind_is_foreach[i] && b.second) {
                const Type* it = prepass_path_type(*b.second, env);
                if (it && (it->is_slice || (it->array_len > 0 && !it->is_gc_ref)) && it->elem && !prepass_may_hold_slice(it->elem.get())) et = it->elem.get();
            }
            auto f = fe_elem.find(b.first);
            if (!et || (f != fe_elem.end() && f->second != et && !f->second->same(*et)) || (f == fe_elem.end() && fe_bad.count(b.first))) fe_bad.insert(b.first);
            else if (f == fe_elem.end()) fe_elem[b.first] = et;
        }
        for (const auto& b : scan.binds) env.bind(b.first, (!fe_bad.count(b.first) && fe_elem.count(b.first)) ? fe_elem[b.first] : nullptr);
        return env;
    }
    // Flow-insensitive closure machinery shared by the alias pre-pass and the
    // taint pre-scan. Every binding fact of a fn body (let init, assignment to
    // a local or a field / element of it, for-each var, match binding) becomes
    // an edge `target <- value`; `users` indexes, per name, the bindings whose
    // value mentions it, so a worklist re-evaluates only the bindings a newly
    // joined name can affect (linear in practice, no rescans of the body).
    struct PrepassBinding { std::string target; const Expr* value; const Type* want; };
    struct PrepassGraph {
        std::vector<PrepassBinding> binds;
        std::unordered_map<std::string, std::vector<size_t>> users;
    };
    void collect_ident_names(const Expr& e, std::unordered_set<std::string>& out) const {
        // DepthGuard fails the compile on absurd nesting: a missed name would
        // make the closure unsound, so never silently truncate.
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::collect_ident_names");
        if (auto* id = ast_as<const Ident*>(&e)) { out.insert(id->name); return; }
        if (auto* b = ast_as<const BinExpr*>(&e)) { collect_ident_names(*b->lhs, out); collect_ident_names(*b->rhs, out); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&e)) { collect_ident_names(*u->operand, out); return; }
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            if (c->receiver) collect_ident_names(*c->receiver, out);
            for (const auto& a : c->args) if (a) collect_ident_names(*a, out);
            if (c->indirect_target) collect_ident_names(*c->indirect_target, out);
            if (c->lambda_target) collect_ident_names(*c->lambda_target, out);
            return;
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) { collect_ident_names(*ix->base, out); collect_ident_names(*ix->index, out); return; }
        if (auto* fe = ast_as<const FieldExpr*>(&e)) { collect_ident_names(*fe->base, out); return; }
        if (auto* v = ast_as<const ViewExpr*>(&e)) { collect_ident_names(*v->base, out); if (v->lo) collect_ident_names(*v->lo, out); if (v->hi) collect_ident_names(*v->hi, out); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) {
            if (t->cond) collect_ident_names(*t->cond, out);
            collect_ident_names(*t->then_e, out); collect_ident_names(*t->else_e, out); return;
        }
        if (auto* cast = ast_as<const CastExpr*>(&e)) { collect_ident_names(*cast->operand, out); return; }
        if (auto* a = ast_as<const AssignExpr*>(&e)) {
            if (a->target) collect_ident_names(*a->target, out);
            if (a->value) collect_ident_names(*a->value, out);
            return;
        }
        if (auto* sl = ast_as<const StructLit*>(&e)) { for (const auto& kv : sl->fields) if (kv.second) collect_ident_names(*kv.second, out); return; }
        if (auto* ne = ast_as<const NewExpr*>(&e)) {
            for (const auto& kv : ne->fields) if (kv.second) collect_ident_names(*kv.second, out);
            for (const auto& a : ne->args) if (a) collect_ident_names(*a, out);
            return;
        }
        if (auto* d = ast_as<const DerefExpr*>(&e)) { if (d->operand) collect_ident_names(*d->operand, out); return; }
        if (auto* al = ast_as<const ArrayLit*>(&e)) { for (const auto& el : al->elements) if (el) collect_ident_names(*el, out); return; }
    }
    PrepassGraph build_prepass_graph(const BorrowScan& scan, const PrepassEnv& env) const {
        PrepassGraph g;
        for (const auto& l : scan.lets)
            if (l.init) g.binds.push_back({l.name, l.init, l.ty});
        for (const auto& st : scan.stores) {
            std::string root = assign_root_name(*st.first);
            if (root.empty() || !env.locals.count(root)) continue;
            if (store_copies_text(*st.first, env)) continue;
            const Type* want = nullptr;
            if (ast_as<const Ident*>(st.first)) {
                auto it = env.types.find(root);
                if (it != env.types.end()) want = it->second;
            } else {
                want = prepass_path_type(*st.first, env);
            }
            g.binds.push_back({root, st.second, want});
        }
        for (const auto& bd : scan.binds) g.binds.push_back({bd.first, bd.second, nullptr});
        for (size_t i = 0; i < g.binds.size(); ++i) {
            std::unordered_set<std::string> names;
            collect_ident_names(*g.binds[i].value, names);
            for (const auto& n : names) g.users[n].push_back(i);
        }
        return g;
    }
    // `tick(binding)` is called once per worklist pop (the borrow/retain
    // pre-pass meters it; the taint pre-scan passes a no-op).
    template <class Joins, class Tick>
    static void run_prepass_closure(std::unordered_set<std::string>& set, const PrepassGraph& g, Joins joins,
                                    Tick tick) {
        std::vector<size_t> work;
        work.reserve(g.binds.size());
        for (size_t i = g.binds.size(); i-- > 0;) work.push_back(i);
        while (!work.empty()) {
            const size_t i = work.back();
            work.pop_back();
            const PrepassBinding& b = g.binds[i];
            tick(b);
            if (set.count(b.target) || !joins(b)) continue;
            set.insert(b.target);
            auto u = g.users.find(b.target);
            if (u != g.users.end()) work.insert(work.end(), u->second.begin(), u->second.end());
        }
    }
    // Flow-insensitive alias closure: every local that may ever hold slice
    // data from a name in `set` joins it.
    void close_alias_set(std::unordered_set<std::string>& set, const PrepassGraph& g,
                         const PrepassEnv& env) const {
        run_prepass_closure(set, g, [&](const PrepassBinding& b) {
            auto it = env.types.find(b.target);
            const bool may_hold = it == env.types.end() || prepass_may_hold_slice(it->second);
            return may_hold && expr_refs_alias(*b.value, set, env);
        }, [this](const PrepassBinding& b) { br_tick(br_name_units(b.target.size())); });
    }

    // Compute per-fn borrowed_params / retained_params for every script fn via
    // a fixed point:
    //   - BORROWED: a return / yield value may carry the param's slice data
    //     (directly, through an alias local, or through a borrowing call).
    //   - RETAINED: a store whose target may outlive the call (global-rooted
    //     or through a slice) has a value that may carry the param's data.
    //   - TRANSITIVE: a call to a borrowing / retaining fn with an argument
    //     that may carry the param's data.
    // The fn is keyed by its QUALIFIED name and every call is resolved the way
    // check_expr will resolve it (XK-NS-RETAIN: the bare-name lookup recorded
    // `N::keep`'s retain fact on a top-level `keep`). Runs BEFORE any function
    // body is checked so a forward call already sees the callee's sets.
    // Pre-pass view of a call (raw parser names, before check_expr): true
    // when the callee's body is not a script fn sema can see from here -
    // an explicit indirect / lambda call, a cross-module call, a native that
    // retains its arguments, or a bare name that is neither a native nor a
    // script fn (a call through a fn-handle or lambda local / param; an
    // unknown name is a sema error later anyway).
    static bool is_container_word(const std::string& n) {
        return is_word(n, "has") || is_word(n, "get") || is_word(n, "remove") || is_word(n, "len") || is_word(n, "clear") || is_word(n, "reserve");
    }
    bool call_body_is_opaque(const CallExpr& c, const std::string& ns, const PrepassEnv* env = nullptr) const {
        if (c.indirect_target || c.lambda_target || c.is_indirect || c.is_lambda_call) return true;
        if (!c.module_alias.empty()) return !namespace_names.count(c.module_alias);
        if (c.is_native || c.name.empty()) return false;
        // the f-string interpolation sentinel becomes a copying converter
        // native (string_from_slice etc.) in check_expr
        if (c.name == "__fstring_to_string") return false;
        auto native_retains = [&](const std::string& n) {
            auto it = natives->find(n);
            return it != natives->end() && it->second.retains;
        };
        if (bare_call_is_native(c.name, ns)) return native_retains(c.name);
        if (script_slots->count(c.name)) return false;
        if (!ns.empty()) {
            const std::string q = ns + "::" + c.name;
            if (natives->count(q)) return native_retains(q);
            if (script_slots->count(q)) return false;
        }
        // the container builtins (`has(m, key)`, `get(m, key, d)`, `remove(m, key)`, ...) only read their arguments: a text key is
        // copied into the map, nothing is kept (they are lowered to natives that copy, in check_expr)
        // Only when the first argument is a list or a map (a place or a reference), so a fn handle that happens to be called `remove` stays opaque.
        if (env && is_container_word(c.name) &&
            !env->locals.count(c.name) && !env->captures.count(c.name) && !is_global_in(c.name, ns)) {
            const Expr* a0 = c.receiver ? c.receiver.get() : (c.args.empty() ? nullptr : c.args[0].get());
            const Type* t0 = a0 ? prepass_path_type(*a0, *env) : nullptr;
            if (t0 && (tc::is_growable(t0) || (t0->is_slice && t0->list_ref))) return false;
        }
        return true;
    }
    // RV1 (round 3): the borrow/retain facts of the possible targets of a
    // recorded-signature fn-handle call, as per-arity UNIONS. Such a call may
    // reach any non-lambda script fn of this module with the call's arity
    // (see opaque_call_facts), and its callers only ask "does ANY candidate
    // borrow / retain position j" - exactly the union. compute_borrow_retain
    // builds the unions once and grows them as the facts grow, so an opaque
    // call costs a hash lookup instead of a scan of every FuncDecl (that scan
    // ran per opaque call, per slice param, per fixpoint round: a script of
    // many one-line handle-forwarding fns stalled the compile for minutes).
    struct ArityFacts { std::set<size_t> borrowed, retained; };
    std::unordered_map<size_t, ArityFacts> prepass_arity_facts;
    // RV1/RV2 (round 3): dependency recorder for compute_borrow_retain's
    // worklist. While one fn is analysed, every borrow/retain fact it READS
    // (a direct callee's ScriptSig, an arity union) is logged here, so the
    // fn is re-analysed exactly when one of those facts grows. Null outside
    // the worklist.
    struct PrepassDeps { std::vector<const ScriptSig*> sigs; std::vector<size_t> arities; };
    mutable PrepassDeps* prepass_deps = nullptr;
    // The ScriptSig a direct same-module call resolves to (pre-pass view),
    // logged as a dependency of the fn being analysed.
    const ScriptSig* prepass_find_sig(const CallExpr& c, const std::string& ns) const {
        auto it = script_sigs.find(resolve_script_call_key(c, ns));
        if (it == script_sigs.end()) return nullptr;
        if (prepass_deps) prepass_deps->sigs.push_back(&it->second);
        return &it->second;
    }
    // The script fns a call through a fn-handle VALUE may reach, for the
    // borrow/retain pre-pass. Returns true with the union of their facts when
    // the callee is a local / param / global (or indirect target) of recorded
    // intra-module fn-handle type: a handle carries its target's exact
    // signature (K1), so every non-lambda fn of this module with the call's
    // arity is a superset of the real targets. A bare `fn` reaches only
    // scalar-safe targets (no slice can be passed): no candidates (empty
    // facts). Returns false (target set unknown: callers assume every slice
    // argument is retained / borrowed) for a lambda value, an unknown or
    // inferred type, a cross-module call or handle, or a retaining native.
    bool opaque_call_facts(const CallExpr& c, const PrepassEnv& env, const ArityFacts*& out) const {
        static const ArityFacts kNoCandidates;
        out = &kNoCandidates;
        if (!c.module_alias.empty() || c.lambda_target || c.is_lambda_call) return false;
        const Type* t = nullptr;
        if (c.indirect_target) {
            t = prepass_path_type(*c.indirect_target, env);
        } else if (!c.name.empty() && !natives->count(c.name)) {
            Ident callee;
            callee.name = c.name;
            t = prepass_path_type(callee, env);
        }
        if (!t || !t->is_fn_handle || t->is_lambda || t->is_cross_module_handle) return false;
        if (!t->has_recorded_sig) return true;   // bare fn: scalar args only
        const size_t nargs = c.args.size() + (c.receiver ? 1 : 0);
        if (prepass_deps) prepass_deps->arities.push_back(nargs);
        auto it = prepass_arity_facts.find(nargs);
        if (it != prepass_arity_facts.end()) out = &it->second;
        return true;
    }
    // Compute every fn's facts to the least fixed point with a WORKLIST
    // (RV1/RV2, round 3). The facts only grow and are finite (two sets of
    // param indices per fn), so the worklist always empties: there is no
    // round cap. (The old round-robin loop stopped silently after 1024 rounds
    // while facts were still moving one call hop per round, so the head of a
    // reverse-declared forwarding chain longer than 1024 hops never learned
    // that the tail stores its slice to a global, and a stack-backed slice
    // passed to it was accepted - a dangling slice at run time.)
    //   - Each fn is analysed once up front, in callee-first order (post-order
    //     of the direct call graph), so an acyclic chain settles in one sweep
    //     whatever its declaration order.
    //   - A fn is re-analysed only when a fact it read last time grew (the
    //     dependencies are logged while it is analysed: prepass_deps).
    //   - Pop order: fewest analyses so far, then callee-first rank (see
    //     the queue below).
    //   - Fail closed on a METERED step budget (RV-frontend-0, round 3b). The
    //     round-3 budget charged an ESTIMATE (one unit per slice param per
    //     return / store / call / binding) and checked it only between
    //     analyses, so the per-call callee-param loop and the size of every
    //     walked expression went uncounted: a fn rotating P slice params
    //     through a self-call cost ~P^3 real work against ~P^2 units, and a
    //     600-1000-param rotation ran 9-44 s (minutes for larger shapes)
    //     with no error. Now every unit of work the pass repeats charges the
    //     meter (br_tick): each node an expression walk visits, each level of
    //     a path-type lookup, each alias-closure pop, each parameter /
    //     return / store / call / argument / callee-fact iteration of an
    //     analysis, and each dependency, requeue and arity-union step of the
    //     worklist; a hashed name costs one more step per 64 bytes. What a
    //     step does besides is bounded by a constant (a type_contains_slice
    //     query walks at most 65 element levels and then reads a per-struct
    //     memo). The step that crosses the budget throws out of the walk it
    //     is in, so a single oversized analysis stops there too. The one-time
    //     work - body scans, binding graphs, the call graph, and filling the
    //     struct memo (once per struct for the whole compile) - is linear in
    //     the program and not metered.
    //     The budget is the larger of BORROW_RETAIN_MIN_STEPS (2^23) and
    //     BORROW_RETAIN_STEPS_PER_NODE (64) steps per AST node of the
    //     program's functions (BorrowScan::nodes + params), so the pass's
    //     work is linear in program size. Measured (round 3b, ARM64 release):
    //     a step costs ~20-55 ns, so the floor's 8.4M steps run 0.2-0.5 s;
    //     every test / corpus program uses <= 63k steps, a 20,000-fn ring
    //     360k, dense random slice-passing programs <= ~22 steps per node.
    //     Steps per node grow with the slice-holding params per fn (each
    //     slice param re-walks every call's callee facts), so the budget is
    //     in effect a cap on them: 4-12 params use 0.16-0.59 of it, but
    //     large recursive groups passing ~20-24+ slice params per fn, acyclic
    //     graphs with ~48+, and 33-64-param rotations through rings can
    //     exceed it (measured round-3b review; all fit under 2^26).
    //     What is guaranteed: the pass never runs past the budget, and its
    //     facts are never left unconverged (that would accept a dangling
    //     slice). What is NOT: that every valid program fits. The fixed
    //     point itself can need superlinear work (the P-param rotation above
    //     needs ~0.7*P^3 steps: P = 300 needs ~19M, P = 600 ~150M), and a
    //     program that needs more than the budget, valid or not, is a
    //     compile error naming the limit.
    struct BorrowRetainInfo {
        FuncDecl* f; ScriptSig* sig; BorrowScan scan; PrepassEnv env; PrepassGraph graph;
        std::vector<std::unordered_set<std::string>> alias;   // per param; empty = not slice-holding
        std::vector<uint8_t> store_escapes;   // per scan.stores entry: store_target_may_escape
        bool holds_slice = false;             // a parameter holds a slice; without one `graph` and `store_escapes` stay empty
    };
    static constexpr uint64_t BORROW_RETAIN_MIN_STEPS = uint64_t(1) << 23;
    static constexpr uint64_t BORROW_RETAIN_STEPS_PER_NODE = 64;
    // (The step meter itself - br_tick / br_steps / br_limit - sits with
    // prepass_path_type, its first user.)
    uint64_t br_budget_override = 0;   // SemaLimits::borrow_retain_steps (0 = default)
    uint64_t br_budget_used = 0;       // the budget the last run applied (SemaResult diagnostics)
    uint64_t br_steps_spent = 0;       // the steps the last run spent (SemaResult diagnostics)
    std::string first_native_code_call; // GA-SAFE-04: first resolved call_raw/make_executable call
    void compute_borrow_retain() {
        std::vector<BorrowRetainInfo> infos;
        infos.reserve(prog->funcs.size());   // (large to move)
        body_has_no_view.assign(prog->funcs.size(), 0);
        uint64_t nodes = 0;   // AST nodes the pass walks (sizes the budget)
        for (auto& f : prog->funcs) {
            auto ssi = script_sigs.find(fn_key(f));
            if (ssi == script_sigs.end()) continue;
            BorrowRetainInfo fi{&f, &ssi->second, {}, {}, {}, {}, {}, false};
            scan_body_for_escapes(f.body, fi.scan);
            body_has_no_view[size_t(&f - prog->funcs.data())] = !fi.scan.has_view && !fi.scan.has_literal;
            // The name environment and the binding graph answer questions about parameters that hold a slice (analyze_borrow_retain) and about
            // the calls whose name may be a container word (call_body_is_opaque): most functions have neither.
            for (const auto& p : f.params) fi.holds_slice = fi.holds_slice || (p.ty && type_contains_slice(p.ty.get()));
            bool asks_env = fi.holds_slice;
            for (size_t k = 0; k < fi.scan.script_calls.size() && !asks_env; ++k) asks_env = is_container_word(fi.scan.script_calls[k]->name);
            if (asks_env) fi.env = build_prepass_env(f, fi.scan);
            nodes += fi.scan.nodes + f.params.size() + 1;
            fi.alias.resize(f.params.size());
            if (!fi.holds_slice) { infos.push_back(std::move(fi)); continue; }
            fi.graph = build_prepass_graph(fi.scan, fi.env);
            // Whether a store target may outlive the call depends only on
            // the target, the fn's env and the globals: decided once here
            // instead of once per slice param per analysis.
            fi.store_escapes.reserve(fi.scan.stores.size());
            for (const auto& st : fi.scan.stores)
                fi.store_escapes.push_back(store_target_may_escape(*st.first, fi.env) ? 1 : 0);
            infos.push_back(std::move(fi));
        }
        const size_t n = infos.size();
        // Distinct ScriptSigs (a duplicate fn key shares one sig - already a
        // compile error, analysed all the same): each sig's owners, the fns
        // that read its facts, and its owners' distinct arities (for the
        // arity unions). Readers are kept per SIG, not per owner, so a key
        // declared D times does not multiply every requeue by D.
        std::unordered_map<const ScriptSig*, size_t> sig_id;
        std::vector<size_t> sid_of(n);
        std::vector<std::vector<size_t>> owners;
        for (size_t k = 0; k < n; ++k) {
            auto ins = sig_id.emplace(infos[k].sig, owners.size());
            if (ins.second) owners.emplace_back();
            owners[ins.first->second].push_back(k);
            sid_of[k] = ins.first->second;
        }
        std::vector<std::vector<size_t>> sig_arities(owners.size());
        for (size_t sid = 0; sid < owners.size(); ++sid) {
            std::unordered_set<size_t> seen_arity;
            for (size_t o : owners[sid])
                if (!infos[o].f->is_lambda && seen_arity.insert(infos[o].f->params.size()).second)
                    sig_arities[sid].push_back(infos[o].f->params.size());
        }
        // Arity unions over the candidate set of opaque_call_facts.
        prepass_arity_facts.clear();
        for (const auto& fi : infos) {
            if (fi.f->is_lambda) continue;
            ArityFacts& u = prepass_arity_facts[fi.f->params.size()];
            u.borrowed.insert(fi.sig->borrowed_params.begin(), fi.sig->borrowed_params.end());
            u.retained.insert(fi.sig->retained_params.begin(), fi.sig->retained_params.end());
        }
        // Callee-first order: iterative DFS post-order of the direct call
        // graph (only an ordering heuristic; the logged dependencies below
        // are what make the result exact, cycles included). A call to a
        // duplicated key links its first owner only.
        std::vector<std::vector<size_t>> callees(n);
        for (size_t k = 0; k < n; ++k) {
            const BorrowRetainInfo& fi = infos[k];
            prepass_ns = gns_of(*fi.f); prepass_gns = gns_of(*fi.f);
            for (const CallExpr* c : fi.scan.script_calls) {
                if (call_body_is_opaque(*c, gns_of(*fi.f), &fi.env)) continue;
                auto it = script_sigs.find(resolve_script_call_key(*c, gns_of(*fi.f)));
                if (it == script_sigs.end()) continue;
                auto o = sig_id.find(&it->second);
                if (o != sig_id.end()) callees[k].push_back(owners[o->second].front());
            }
        }
        std::vector<size_t> rank(n, 0), by_rank;
        by_rank.reserve(n);
        {
            std::vector<uint8_t> seen(n, 0);
            std::vector<std::pair<size_t, size_t>> stk;   // (fn, next callee index)
            for (size_t root = 0; root < n; ++root) {
                if (seen[root]) continue;
                seen[root] = 1;
                stk.push_back({root, 0});
                while (!stk.empty()) {
                    const size_t v = stk.back().first;
                    const size_t ei = stk.back().second;
                    if (ei < callees[v].size()) {
                        ++stk.back().second;
                        const size_t w = callees[v][ei];
                        if (!seen[w]) { seen[w] = 1; stk.push_back({w, 0}); }
                        continue;
                    }
                    rank[v] = by_rank.size();
                    by_rank.push_back(v);
                    stk.pop_back();
                }
            }
        }
        const uint64_t per_node =
            nodes > UINT64_MAX / BORROW_RETAIN_STEPS_PER_NODE ? UINT64_MAX : nodes * BORROW_RETAIN_STEPS_PER_NODE;
        const uint64_t budget = br_budget_override ? br_budget_override
                                                   : std::max(BORROW_RETAIN_MIN_STEPS, per_node);
        br_budget_used = budget;
        // Pop order: fewest analyses so far, then callee-first rank. Ranking
        // by visit count first keeps a hub fn that reads many facts (one that
        // calls every link of a long chain and sits in a cycle with it) from
        // being re-analysed after each single link's change: once analysed
        // again it waits until the links that have been analysed less often
        // settle.
        using QueueKey = std::pair<uint64_t, size_t>;   // (visits, rank)
        std::priority_queue<QueueKey, std::vector<QueueKey>, std::greater<QueueKey>> queue;
        std::vector<uint64_t> visits(n, 0);
        std::vector<uint8_t> queued(n, 1);
        for (size_t r = 0; r < n; ++r) queue.push({0, r});
        auto enqueue = [&](size_t k) {
            br_tick();
            if (queued[k]) return;
            queued[k] = 1;
            queue.push({visits[k], rank[k]});
        };
        std::vector<std::unordered_set<size_t>> readers(owners.size());   // fns that read sig sid's facts
        std::unordered_map<size_t, std::unordered_set<size_t>> arity_dependents;
        PrepassDeps deps;
        struct MeterReset {
            Checker* c;
            ~MeterReset() { c->prepass_deps = nullptr; c->br_limit = UINT64_MAX; c->prepass_ns.clear(); c->prepass_gns.clear(); }
        } meter_reset{this};
        br_steps = 0;
        br_limit = budget;
        size_t current = SIZE_MAX;   // the fn being analysed (for the budget error)
        try {
            while (!queue.empty()) {
                const size_t k = by_rank[queue.top().second];
                current = k;
                br_tick();
                queue.pop();
                queued[k] = 0;
                ++visits[k];
                BorrowRetainInfo& fi = infos[k];
                const size_t nb = fi.sig->borrowed_params.size(), nr = fi.sig->retained_params.size();
                deps.sigs.clear();
                deps.arities.clear();
                prepass_deps = &deps;
                analyze_borrow_retain(fi);
                prepass_deps = nullptr;
                for (const ScriptSig* s : deps.sigs) {
                    br_tick();
                    auto o = sig_id.find(s);
                    if (o != sig_id.end()) readers[o->second].insert(k);
                }
                for (size_t a : deps.arities) {
                    br_tick();
                    arity_dependents[a].insert(k);
                }
                if (fi.sig->borrowed_params.size() == nb && fi.sig->retained_params.size() == nr) continue;
                // infos[k]'s facts grew: re-analyse every fn that read them,
                // and every fn reading an arity union of one of its owners
                // if that union grew.
                const size_t sid = sid_of[k];
                for (size_t d : readers[sid]) enqueue(d);
                for (size_t arity : sig_arities[sid]) {
                    ArityFacts& u = prepass_arity_facts[arity];
                    bool grew = false;
                    for (size_t j : fi.sig->borrowed_params) { br_tick(); grew |= u.borrowed.insert(j).second; }
                    for (size_t j : fi.sig->retained_params) { br_tick(); grew |= u.retained.insert(j).second; }
                    auto ad = arity_dependents.find(arity);
                    if (grew && ad != arity_dependents.end())
                        for (size_t d : ad->second) enqueue(d);
                }
            }
        } catch (const BorrowRetainBudgetExceeded&) {
            prepass_deps = nullptr;
            const FuncDecl* at = current < n ? infos[current].f : nullptr;
            sema_err("slice borrow/retain analysis exceeded its work budget of " + std::to_string(budget) +
                " steps (the larger of " + std::to_string(BORROW_RETAIN_MIN_STEPS) + " and " +
                std::to_string(BORROW_RETAIN_STEPS_PER_NODE) + " per AST node of the program's functions)" +
                (at ? " at fn '" + at->name + "'" : std::string()) +
                ": the call graph is too large or too deeply chained to prove that slice "
                "arguments do not escape; split the program, shorten the call chains or pass "
                "fewer slice arguments around call cycles. An embedder can raise the budget with "
                "SemaLimits::borrow_retain_steps (src/sema.hpp); in the script, pass fewer slice "
                "params around call cycles (a struct param containing a slice still counts), pass "
                "one slice plus offsets or use a global, or break the call cycles",
                at ? at->loc.line : 1, at ? at->loc.col : 1);
        }
        br_steps_spent = br_steps;
        br_limit = UINT64_MAX;
        prepass_ns.clear(); prepass_gns.clear();
    }
    // One analysis of one fn (a worklist step of compute_borrow_retain): grow
    // its borrowed_params / retained_params from its body and the current
    // facts of everything it calls. Every loop iteration charges a metered
    // step (br_tick); the expression walks charge per node.
    void analyze_borrow_retain(BorrowRetainInfo& fi) {
        FuncDecl& f = *fi.f;
        prepass_ns = gns_of(f); prepass_gns = gns_of(f);
        ScriptSig& sig = *fi.sig;
        for (size_t i = 0; i < f.params.size(); ++i) {
            br_tick(br_name_units(f.params[i].name.size()));
            // F7: a by-value struct/array param that CONTAINS a slice
            // carries the caller's {ptr,len} just like a slice param.
            if (!f.params[i].ty || !type_contains_slice(f.params[i].ty.get())) continue;
            auto& set = fi.alias[i];
            set.insert(f.params[i].name);
            // re-closed on every analysis: borrowing callees found
            // later grow the alias sets through call results
            close_alias_set(set, fi.graph, fi.env);
            for (const Expr* rv : fi.scan.return_values) {
                br_tick();
                if (expr_refs_alias(*rv, set, fi.env))
                    sig.borrowed_params.insert(i);
            }
            for (size_t s = 0; s < fi.scan.stores.size(); ++s) {
                br_tick();
                if (fi.store_escapes[s] && expr_refs_alias(*fi.scan.stores[s].second, set, fi.env))
                    sig.retained_params.insert(i);
            }
            for (const CallExpr* c : fi.scan.script_calls) {
                br_tick(br_name_units(br_call_name_bytes(*c, gns_of(f))));
                // RC44 (one hop out): a slice-holding param handed to a
                // call whose body sema cannot resolve here - a call
                // through a fn handle / lambda value (a local or param:
                // the name is neither a native nor a script fn), an
                // explicit indirect call, a cross-module call or a
                // retaining native - may be stored by that body, so the
                // param is RETAINED and callers may not pass a stack-
                // backed slice for it (`apply(f, a[..])` with
                // `fn apply(f, s) { return f(s); }` and f storing s).
                if (call_body_is_opaque(*c, gns_of(f), &fi.env)) {
                    const ArityFacts* cands = nullptr;
                    const bool precise = opaque_call_facts(*c, fi.env, cands);
                    const size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
                    bool retains = false;
                    for (size_t j = 0; j < nargs && !retains; ++j) {
                        br_tick();
                        const Expr* arg = call_arg_for_param(*c, j);
                        if (!arg || !expr_refs_alias(*arg, set, fi.env)) continue;
                        if (!precise || cands->retained.count(j)) retains = true;
                    }
                    if (retains) sig.retained_params.insert(i);
                    continue;
                }
                // Logs the callee as a dependency even when it has no facts
                // yet (its facts growing later must requeue this fn).
                const ScriptSig* callee_sig = prepass_find_sig(*c, gns_of(f));
                if (!callee_sig) continue;
                // RV-frontend-0: walk the callee's FACTS (ascending), not
                // 0..arity, so the cost scales with what it borrows /
                // retains. The first matching position settles the
                // question, so stop there (the loop never touches the set
                // again after inserting, which matters when the callee is
                // this fn: then sig and *callee_sig are the same object).
                const size_t arity = callee_sig->params.size();
                for (size_t j : callee_sig->borrowed_params) {
                    br_tick();
                    if (j >= arity) break;
                    const Expr* arg = call_arg_for_param(*c, j);
                    if (arg && expr_refs_alias(*arg, set, fi.env)) { sig.borrowed_params.insert(i); break; }
                }
                for (size_t j : callee_sig->retained_params) {
                    br_tick();
                    if (j >= arity) break;
                    const Expr* arg = call_arg_for_param(*c, j);
                    if (arg && expr_refs_alias(*arg, set, fi.env)) { sig.retained_params.insert(i); break; }
                }
            }
        }
    }

    // GA-SAFE-01b: per-fn written_params / may_write_params for slice params, a monotone
    // fixpoint over the call graph (run after compute_borrow_retain, whose borrowed /
    // retained facts it reads). A param is WRITTEN when an element store / compound
    // assignment / ++/-- goes through it or one of its aliases (the same alias closure the
    // borrow/retain pass uses), or it is passed at a position the callee writes. It is
    // MAY-WRITE when it reaches a native, handle, lambda, indirect or cross-module call, or
    // escapes (stored to a global, returned, handed to a borrowing callee). Only fns with a
    // slice param are scanned; every walk charges the shared step meter.
    void compute_written_params() {
        struct WInfo { FuncDecl* f; ScriptSig* sig; BorrowScan scan; PrepassEnv env;
                       std::vector<std::unordered_set<std::string>> alias; };
        std::vector<WInfo> infos;
        for (auto& f : prog->funcs) {
            auto ssi = script_sigs.find(fn_key(f));
            if (ssi == script_sigs.end()) continue;
            bool any = false;
            for (const auto& p : f.params) if (p.ty && p.ty->is_slice) { any = true; break; }
            if (!any) continue;
            WInfo wi{&f, &ssi->second, {}, {}, {}};
            scan_body_for_escapes(f.body, wi.scan);
            wi.env = build_prepass_env(f, wi.scan);
            const PrepassGraph graph = build_prepass_graph(wi.scan, wi.env);
            prepass_ns = gns_of(f); prepass_gns = gns_of(f);
            wi.alias.resize(f.params.size());
            for (size_t i = 0; i < f.params.size(); ++i) {
                if (!f.params[i].ty || !f.params[i].ty->is_slice) continue;
                wi.alias[i].insert(f.params[i].name);
                close_alias_set(wi.alias[i], graph, wi.env);
            }
            infos.push_back(std::move(wi));
        }
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& wi : infos) {
                FuncDecl& f = *wi.f;
                ScriptSig& sig = *wi.sig;
                prepass_ns = gns_of(f); prepass_gns = gns_of(f);
                for (size_t i = 0; i < f.params.size(); ++i) {
                    const auto& set = wi.alias[i];
                    if (set.empty()) continue;
                    bool w = sig.written_params.count(i) != 0, mw = sig.may_write_params.count(i) != 0;
                    if (!w) {
                        for (const Expr* t : wi.scan.write_targets) {
                            br_tick();
                            const std::string root = assign_root_name(*t);
                            if (root.empty() || !set.count(root)) continue;
                            // the chain must index a slice (a plain `s = x` or a field of a by-value
                            // struct copy is not a write through the view)
                            for (const Expr* r = t;;) {
                                if (auto* fe = ast_as<const FieldExpr*>(r)) { r = fe->base.get(); continue; }
                                if (auto* ix = ast_as<const IndexExpr*>(r)) {
                                    const Type* bt = prepass_path_type(*ix->base, wi.env);
                                    if (!bt || bt->is_slice) { w = true; break; }
                                    r = ix->base.get(); continue;
                                }
                                break;
                            }
                            if (w) break;
                        }
                    }
                    for (const CallExpr* c : wi.scan.script_calls) {
                        if (w) break;
                        br_tick();
                        const size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
                        const ScriptSig* callee = call_body_is_opaque(*c, gns_of(f), &wi.env) ? nullptr : prepass_find_sig(*c, gns_of(f));
                        for (size_t j = 0; j < nargs; ++j) {
                            br_tick();
                            const Expr* a = call_arg_for_param(*c, j);
                            if (!a || !expr_refs_alias(*a, set, wi.env)) continue;
                            if (!callee) {                                // native / opaque / unresolved
                                const auto nt = natives ? natives->find(c->name) : decltype(natives->end()){};
                                const bool known = natives && nt != natives->end() && !script_slots->count(c->name);
                                if (known && nt->second.slice_written) { w = true; break; }
                                if (known && nt->second.slice_readonly) continue;   // it only reads: no warning for a helper that hands a key or const text on
                                mw = true;
                            }
                            else if (callee->written_params.count(j)) { w = true; break; }
                            else if (callee->may_write_params.count(j) || callee->borrowed_params.count(j) ||
                                     callee->retained_params.count(j)) mw = true;
                        }
                    }
                    if (sig.retained_params.count(i) || sig.borrowed_params.count(i)) mw = true;
                    if (w && sig.written_params.insert(i).second) changed = true;
                    if (mw && sig.may_write_params.insert(i).second) changed = true;
                }
            }
        }
        prepass_ns.clear(); prepass_gns.clear();
    }

    // Security repair (F7 loop/defer order): the check pass taints a local
    // when it SEES the tainting store, so an escape guard that sits textually
    // before the store inside a loop (`while (..) { if (..) { return t; }
    // t.s = a[..]; }`) or in a `defer` ran while the local was still clean.
    // Before a body is checked, compute - flow-insensitively, by name - every
    // local that may EVER hold a stack-backed view anywhere in the fn; such a
    // local is tainted from its declaration (declare() consults the set).
    // Over-approximation only adds rejections; every escape guard is gated on
    // the value's type holding a slice, so tainting a non-slice local is inert.
    bool prepass_may_local_view(const Expr& e, const std::unordered_set<std::string>& T,
                                const PrepassEnv& env, const Type* want) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::prepass_may_local_view");
        // any view, unless its base is global storage: mirrors is_local_array_view.
        // A name counts as global only if no local, parameter, capture or
        // binding of the same name exists ANYWHERE in the fn (flow-insensitive,
        // so never less conservative than the scoped check).
        if (auto* vw = ast_as<const ViewExpr*>(&e)) {
            // GA-LANG-04: a view of a SLICE base is as local as the base is.
            // An unknown base type keeps the conservative answer (local).
            const Type* bt = prepass_path_type(*vw->base, env);
            if (bt && bt->is_slice) return prepass_may_local_view(*vw->base, T, env, bt);
            return !view_base_in_globals(
                *vw->base, [&](const Expr& x) { return prepass_path_type(x, env); },
                [&](const std::string& n) {
                    return !env.locals.count(n) && !env.captures.count(n) && is_global_in(n, prepass_gns);
                });
        }
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            if (!want || want->is_slice) return true;          // frame-temp backed slice literal
            for (const auto& el : al->elements)
                if (el && prepass_may_local_view(*el, T, env, want->elem.get())) return true;
            return false;
        }
        if (ast_as<const StringLit*>(&e))
            return !want || want->is_slice;                    // slice<u8> literal: frame temp
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            const StructLayout* L = (structs && structs->count(sl->type_name)) ? &structs->at(sl->type_name) : nullptr;
            for (const auto& kv : sl->fields) {
                const Type* ft = nullptr;
                if (L) { auto f = L->fields.find(kv.first); if (f != L->fields.end()) ft = f->second.ty; }
                if (kv.second && prepass_may_local_view(*kv.second, T, env, ft)) return true;
            }
            return false;
        }
        if (auto* id = ast_as<const Ident*>(&e)) return T.count(id->name) != 0;
        if (auto* fe = ast_as<const FieldExpr*>(&e)) {
            if (!prepass_may_hold_slice(prepass_path_type(e, env))) return false;
            return prepass_may_local_view(*fe->base, T, env, nullptr);
        }
        if (auto* ix = ast_as<const IndexExpr*>(&e)) {
            if (!prepass_may_hold_slice(prepass_path_type(e, env))) return false;
            return prepass_may_local_view(*ix->base, T, env, nullptr);
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e))
            return prepass_may_local_view(*t->then_e, T, env, want) ||
                   prepass_may_local_view(*t->else_e, T, env, want);
        if (auto* cast = ast_as<const CastExpr*>(&e))
            return prepass_may_local_view(*cast->operand, T, env, nullptr);
        if (auto* a = ast_as<const AssignExpr*>(&e))
            return !a->compound && a->value && prepass_may_local_view(*a->value, T, env, nullptr);
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            auto ssi = script_sigs.find(resolve_script_call_key(*c, prepass_ns));
            if (ssi == script_sigs.end()) return false;
            for (size_t j : ssi->second.borrowed_params) {
                const Expr* a = call_arg_for_param(*c, j);
                if (a && prepass_may_local_view(*a, T, env, j < ssi->second.params.size() ? ssi->second.params[j] : nullptr))
                    return true;
            }
            return false;
        }
        return false;
    }
    // What the two seeds of a body are computed from, once for both. `graph` and `env` are filled when a seed can be anything but empty: a
    // value may be a view of the frame only through a view, an array literal or a string literal somewhere in the body.
    struct PreseedBody { BorrowScan scan; PrepassEnv env; PrepassGraph graph; };
    // Per function (its place in the program): compute_borrow_retain's scan came past neither a view nor a literal. What sema does to a body between
    // that scan and the check of the function puts none there (a folded call becomes a number), so the seeds are empty without a second scan.
    std::vector<char> body_has_no_view;
    PreseedBody scan_preseed_body(const FuncDecl& f) {
        PreseedBody b;
        if (prog && !prog->funcs.empty() && &f >= prog->funcs.data() && &f < prog->funcs.data() + prog->funcs.size()) {
            const size_t i = size_t(&f - prog->funcs.data());
            if (i < body_has_no_view.size() && body_has_no_view[i]) return b;
        }
        scan_body_for_escapes(f.body, b.scan);
        if (!b.scan.has_view && !b.scan.has_literal) return b;
        b.env = build_prepass_env(f, b.scan);
        const std::string saved_ns = prepass_ns, saved_gns = prepass_gns;
        prepass_ns = gns_of(f); prepass_gns = gns_of(f);
        b.graph = build_prepass_graph(b.scan, b.env);
        prepass_ns = saved_ns; prepass_gns = saved_gns;
        return b;
    }
    std::unordered_set<std::string> compute_preseed_taint(const FuncDecl& f, const PreseedBody& body) {
        if (!body.scan.has_view && !body.scan.has_literal) return {};
        const PrepassEnv& env = body.env;
        const std::string saved_ns = prepass_ns, saved_gns = prepass_gns;
        prepass_ns = gns_of(f); prepass_gns = gns_of(f);
        std::unordered_set<std::string> T;
        run_prepass_closure(T, body.graph, [&](const PrepassBinding& b) {
            return prepass_may_local_view(*b.value, T, env, b.want);
        }, [](const PrepassBinding&) {});
        prepass_ns = saved_ns; prepass_gns = saved_gns;
        return T;
    }
    const std::unordered_set<std::string>* preseed_taint = nullptr;
    // GA-SAFE-01b (flow-insensitive const views): the root name of the const aggregate that
    // `e` may be a mutable slice VIEW of, computed on the UNCHECKED body (no expression types:
    // path types come from prepass_path_type). `roots` maps the locals already known to hold a
    // const view. "" when `e` is not one.
    std::string prepass_const_view_root(const Expr& e, const std::unordered_map<std::string, std::string>& roots,
                                        const PrepassEnv& env, const std::unordered_set<std::string>& const_locals) const {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::prepass_const_view_root");
        if (auto* v = ast_as<const ViewExpr*>(&e)) {
            const Type* bt = v->base ? prepass_path_type(*v->base, env) : nullptr;
            // A sub-slice of a const view is a const view (see const_view_source). The base
            // may be a slice-typed local or another view expression.
            if (v->base && (ast_as<const ViewExpr*>(v->base.get()) || (bt && bt->is_slice)))
                return prepass_const_view_root(*v->base, roots, env, const_locals);
            if (!bt || bt->is_slice || bt->is_gc_ref || bt->array_len == 0) return "";
            const Expr* r = v->base.get();
            while (true) {
                if (auto* fe = ast_as<const FieldExpr*>(r)) { r = fe->base.get(); continue; }
                if (auto* ix = ast_as<const IndexExpr*>(r)) {
                    const Type* ibt = prepass_path_type(*ix->base, env);
                    if (!ibt || ibt->is_slice || ibt->is_gc_ref || ibt->array_len == 0) return "";
                    r = ix->base.get(); continue;
                }
                break;
            }
            auto* id = ast_as<const Ident*>(r);
            if (!id) return "";
            if (env.locals.count(id->name) || env.captures.count(id->name))
                return const_locals.count(id->name) ? id->name : "";
            const GlobalVar* gi = find_global_in(id->name, prepass_gns);
            return gi && gi->is_const ? id->name : "";
        }
        if (auto* id = ast_as<const Ident*>(&e)) {
            auto it = roots.find(id->name);
            return (it != roots.end() && env.locals.count(id->name)) ? it->second : "";
        }
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            if (c->tc_lowered) return prepass_const_view_root(*c->tc_lowered, roots, env, const_locals);
            const std::string key = resolve_script_call_key(*c, prepass_ns);
            if (!key.empty()) {
                auto it = script_sigs.find(key);
                if (it != script_sigs.end()) {
                    for (size_t idx : it->second.borrowed_params) {
                        if (idx < c->args.size() && c->args[idx]) {
                            const std::string r = prepass_const_view_root(*c->args[idx], roots, env, const_locals);
                            if (!r.empty()) return r;
                        }
                    }
                }
            }
            return "";
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) {
            std::string a = t->then_e ? prepass_const_view_root(*t->then_e, roots, env, const_locals) : "";
            return !a.empty() ? a : (t->else_e ? prepass_const_view_root(*t->else_e, roots, env, const_locals) : "");
        }
        return "";
    }
    // Per fn: every slice local that may EVER hold a const view anywhere in the body (a
    // flow-insensitive closure over let / assignment bindings, so a write that precedes the
    // binding in a loop is still caught). A name declared more than once in the fn (shadowing)
    // is left out: by-name facts would blame an unrelated variable. Returns local -> const root.
    std::unordered_map<std::string, std::string> compute_preseed_const_views(const FuncDecl& f, const PreseedBody& body) {
        if (!body.scan.has_view) return {};   // a const view starts at a view
        const BorrowScan& scan = body.scan;
        const PrepassEnv& env = body.env;
        const std::string saved_ns = prepass_ns, saved_gns = prepass_gns;
        prepass_ns = gns_of(f); prepass_gns = gns_of(f);
        std::unordered_map<std::string, int> decls;
        for (const auto& p : f.params) ++decls[p.name];
        for (const auto& n : scan.names) ++decls[n];   // lets, for-each vars, catch / match bindings
        std::unordered_set<std::string> const_locals;
        for (const auto& l : scan.lets) if (l.is_const) const_locals.insert(l.name);
        std::unordered_map<std::string, std::string> roots;
        std::unordered_set<std::string> T;
        run_prepass_closure(T, body.graph, [&](const PrepassBinding& b) {
            auto d = decls.find(b.target);
            if (d != decls.end() && d->second > 1) return false;
            auto ty = env.types.find(b.target);
            if (ty != env.types.end() && ty->second && !ty->second->is_slice) return false;
            const std::string r = prepass_const_view_root(*b.value, roots, env, const_locals);
            if (r.empty()) return false;
            roots[b.target] = r;
            return true;
        }, [](const PrepassBinding&) {});
        prepass_ns = saved_ns; prepass_gns = saved_gns;
        return roots;
    }
    const std::unordered_map<std::string, std::string>* preseed_const_views = nullptr;

    // C5 conservative reject for a call path whose callee body is NOT visible
    // to sema (an indirect / fn-handle call, or a cross-module call). For a
    // direct named script call we can compute borrowed_params/retained_params
    // and reject precisely (retain) or propagate (borrow). For these two paths
    // we can't see the callee, so we can't prove it doesn't retain the ptr —
    // conservatively reject any stack-backed slice arg. Sound: the worst case
    // is a false positive on a synchronous-reading callee, but no existing
    // test passes a stack-backed slice to an indirect or cross-module call
    // (fn-handle tests use i64; import tests pass no slices), so this closes
    // C5's last two paths without breaking the suite. The synchronous
    // return_slice_defer pattern is a DIRECT named call, so it is unaffected.
    void reject_local_view_slice_arg_opaque_callee(const CallExpr& c, const Expr& arg,
                                                    const std::string& callee_label,
                                                    size_t arg_one_based) {
        reject_local_view_slice_arg_unseen_body(c, arg, callee_label, arg_one_based);
        report_lambda_env_escape(arg, "passed to an opaque callee");
    }
    // The slice half of the guard above, alone. Used for a lambda call
    // (RC44): the body is not resolved at the call site, so a stack-backed
    // slice argument may be retained; a lambda ARGUMENT to a lambda call is
    // handled by the existing by-ref check (it is not an env escape).
    void reject_local_view_slice_arg_unseen_body(const CallExpr& /*c*/, const Expr& arg,
                                                 const std::string& callee_label,
                                                 size_t arg_one_based) {
        check_const_view_arg(arg, callee_label, arg_one_based, nullptr);   // GA-SAFE-01b
        if (is_local_view_value(arg.ty, arg))
            sema_err(std::string("cannot pass a slice derived from a stack local to ") +
                callee_label + " (arg " + std::to_string(arg_one_based) +
                "); the callee's body is not visible at this call site, so it "
                "may retain the pointer past the frame. Materialize it to a "
                "`string` handle or a rodata/global-backed slice first.",
                arg.loc.line, arg.loc.col);
    }
    // RC52 (K5): coroutine_start enters its body through the two-word
    // trampoline ember_call_i64_i64(entry, ctx, arg, 0). The native's param
    // stays a bare `fn` (bodies legitimately come as fn() -> i64 and
    // fn(i64) -> i64, which one recorded native param type cannot express),
    // so sema enforces the exact entry shape here: an intra-module handle
    // with a recorded signature returning plain i64 and taking either no
    // parameter or one plain i64. A bare `fn` value (unknown signature), a
    // cross-module handle, or any other shape is rejected.
    static bool is_plain_i64_type(const Type* t) {
        return t && t->prim == Prim::I64 && t->struct_name.empty() && t->enum_name.empty() &&
               !t->is_fn_handle && !t->is_lambda && !t->is_slice && t->array_len == 0 &&
               !t->is_cross_module_handle;
    }
    void check_native_entry_shape(const std::string& native, size_t param_index,
                                  const Type* got, Loc loc) {
        if (native != "coroutine_start" || param_index != 0) return;
        const bool ok = got && got->is_fn_handle && got->has_recorded_sig &&
                        !got->is_cross_module_handle && !got->is_lambda &&
                        is_plain_i64_type(got->recorded_ret.get()) &&
                        (got->recorded_params.empty() ||
                         (got->recorded_params.size() == 1 &&
                          is_plain_i64_type(got->recorded_params[0].get())));
        if (!ok)
            sema_err("coroutine_start: the coroutine body must be `&f` of a function in this module "
                "with signature fn() -> i64 or fn(i64) -> i64 (got " +
                (got ? got->to_string() : std::string("?")) + "); the body must be fn() -> i64 or "
                "fn(i64) -> i64; return 0 from a void body and pass extra state through a global",
                loc.line, loc.col);
    }
    // Check a script/indirect/cross-module call argument or receiver while
    // allowing a direct fixed-array ArrayLit when `want` is a fixed array.
    const Type* check_script_arg_value(ExprPtr& slot, const Type* want) {
        const Expr* saved = fixed_array_value_init;
        fixed_array_value_init = (want && want->array_len > 0 && !want->is_slice) ? slot.get() : nullptr;
        const Type* got = check_value(slot, want);
        fixed_array_value_init = saved;
        return got;
    }
    // Native (C ABI) calls decay fixed arrays to pointers and have no by-value
    // fixed-array convention. Script/indirect calls pass/return T[N] via the
    // hidden-pointer aggregate ABI (GA-LANG-10 Slice B).
    void reject_fixed_array_native_arg(const Type* want, const Expr& arg) {
        if (want && want->array_len > 0 && !want->is_slice)
            sema_err("cannot pass a fixed array " + want->to_string() + " by value to a native "
                "function (the C ABI decays arrays to pointers); pass a slice (`arr[..]`) and take a `" +
                (want->elem ? want->elem->to_string() : std::string("T")) + "[]` parameter",
                arg.loc.line, arg.loc.col);
    }

    static bool is_lvalue(const Expr& e) {
        return ast_as<const Ident*>(&e) || ast_as<const IndexExpr*>(&e) ||
               ast_as<const FieldExpr*>(&e) || ast_as<const DerefExpr*>(&e);
    }
    static bool is_addressable_place(const Expr& target) {
        const Expr* r = &target;
        while (true) {
            if (ast_as<const DerefExpr*>(r)) return true;  // GC heap storage behind pointer
            if (auto* fe = ast_as<const FieldExpr*>(r)) {
                if (fe->base && fe->base->ty && fe->base->ty->is_gc_ref) return true;  // heap struct field
                r = fe->base.get(); continue;
            }
            if (auto* ix = ast_as<const IndexExpr*>(r)) {
                const Type* bt = ix->base ? ix->base->ty : nullptr;
                if (bt && bt->array_len > 0 && !bt->is_slice) { r = ix->base.get(); continue; }
                return true;   // slice / handle element: storage lives behind the base value
            }
            break;
        }
        if (!r) return true;   // malformed base: already reported elsewhere
        return ast_as<const Ident*>(r) != nullptr;
    }

    // --- expression type-check. returns resolved type (or nullptr on error).
    // literal_int_as: when checking an IntLit in a context expecting a
    // specific integer type, adopt it (literal adaptation). nullptr = default i64.
    // allow_struct_ret_call: true only for a LetStmt initializer or a
    // ReturnStmt value - the only two positions where a struct-returning
    // CallExpr is allowed (codegen needs a concrete destination address for
    // the callee's hidden return pointer, not a value to materialize in a
    // register - see the CallExpr check below).
    const Type* check_expr(Expr& e, const Type* expected = nullptr, bool allow_struct_ret_call = false);
    const Type* check_new_expr(Expr& e, NewExpr* ne, const Type* expected);
    const Type* check_string_lit(Expr& e, StringLit* lit, const Type* expected);
    const Type* check_fn_handle_expr(Expr& e, FnHandleExpr* h);
    const Type* check_call_expr(Expr& e, CallExpr* c, const Type* expected, bool allow_struct_ret_call);
    const Type* check_bin_expr(Expr& e, BinExpr* b, const Type* expected);
    static std::string condition_text(const Expr& cond, const char* what);
    // u8[]: a literal, a view, a key or value of a map
    static bool is_text(const Type* t) {
        return t && t->is_slice && !t->list_ref && t->elem && t->elem->prim == Prim::U8 && t->elem->struct_name.empty() &&
               t->elem->array_len == 0 && !t->elem->is_slice;
    }
    // `"x"`, `c ? "x" : "y"`: where the host has `string` handles such an expression is one, unless a u8[] is wanted. retype_text makes it a u8[]
    // after it was checked without a wanted type (the left side of an operator); the conditions in it are not checked a second time.
    static bool is_literal_text(const Expr& e) {
        if (ast_as<const StringLit*>(&e)) return true;
        auto* t = ast_as<const TernaryExpr*>(&e);
        return t && is_literal_text(*t->then_e) && is_literal_text(*t->else_e);
    }
    const Type* retype_text(Expr& e, const Type* want) {
        if (auto* lit = ast_as<StringLit*>(&e)) return check_string_lit(e, lit, want);
        auto* t = ast_as<TernaryExpr*>(&e);
        retype_text(*t->then_e, want);
        e.ty = retype_text(*t->else_e, want);
        return e.ty;
    }
    void warn_set_in_condition(const Expr& cond, const char* what);
    const Type* check_cast_expr(Expr& e, CastExpr* c);
    const Type* check_assign_expr(Expr& e, AssignExpr* a);
    const Type* check_index_expr(Expr& e, IndexExpr* ix);
    const Type* check_view_expr(Expr& e, ViewExpr* v);
    const Type* check_field_expr(Expr& e, FieldExpr* fl);
    const Type* check_struct_lit(Expr& e, StructLit* sl, const Type* expected);
    const Type* check_array_lit(Expr& e, ArrayLit* al, const Type* expected);
    bool defer_wide_check = false;   // a literal lhs of a BinExpr is typed by its rhs afterwards

    // try to adapt an IntLit's type to `target` (a numeric int type) if value fits
    void adapt_int_lit(IntLit& lit, const Type* target) {
        if (!target || !is_num_int(target)) return;
        // Tier 1 typed enums (§6.3): never adapt a raw integer literal to a
        // typed-enum type. This is what rejects `let c: Color = 5` — the
        // literal 5 is NOT re-typed to Color, so it stays a plain int and the
        // let's type compatibility check fails (int->enum is not implicit). A
        // Color::Red variant literal, by contrast, already carries ty=Color
        // (set by lower_enum_access_expr) and is never passed through here
        // with a typed-enum target it would need to adopt.
        if (!target->enum_name.empty()) return;
        // Symmetric guard: a literal that ALREADY carries a typed-enum type
        // (a variant literal, e.g. Color::Red which is an IntLit with
        // ty=Color backing i32) must NOT be re-typed to a plain integer here.
        // Without this, `let x: i16 = Color::Red` and `let x: u8 = Color::Red`
        // would silently narrow / change signedness of the i32-backed enum
        // value (adapt_int_lit re-types by raw value fit alone, discarding
        // the enum's backing width + signedness constraint) — a downgrade
        // that the spec (Section 6) makes explicit-only and that an enum
        // *variable* is already correctly rejected for. Keeping the enum
        // type routes the value through check_value's enum->int widening
        // gate (can_implicitly_convert: backing width <= target, same
        // signedness), so a widening target still accepts and a narrowing /
        // signedness-change target correctly errors. Codegen handles the
        // synthesized enum->int CastExpr via the same normalize_rax path a
        // plain int cast uses (a typed enum's backing value is in rax).
        if (lit.ty && !lit.ty->enum_name.empty()) return;
        // only adopt if the literal currently is default i64 and fits target
        int64_t v = lit.v;
        switch (target->prim) {
        case Prim::U8:  if (v >= 0 && v <= 0xFF)        { lit.ty = target; return; } break;
        case Prim::U16: if (v >= 0 && v <= 0xFFFF)     { lit.ty = target; return; } break;
        case Prim::U32: if (v >= 0 && v <= 0xFFFFFFFFLL){ lit.ty = target; return; } break;
        // U64: the lexer bit-casts the full u64 range into a signed int64_t, so
        // values >= 2^63 appear negative as int64_t. Any 64-bit bit pattern is a
        // valid u64, so accept unconditionally (no `>= 0` guard).
        case Prim::U64: lit.ty = target; return;
        case Prim::I8:  if (v >= -128 && v <= 127)     { lit.ty = target; return; } break;
        case Prim::I16: if (v >= -32768 && v <= 32767) { lit.ty = target; return; } break;
        case Prim::I32: if (v >= -2147483648LL && v <= 2147483647LL){ lit.ty = target; return; } break;
        case Prim::I64: lit.ty = target; return;
        default: break;
        }
    }

    // --- all-paths-return of switch / match (GA-LANG) ---
    // A switch with a `default`, a match with an unguarded `_`, or an exhaustive
    // match whose arms all return, satisfies "all paths return" WITHOUT making the
    // next statement an `unreachable code` error (existing carts write a dead
    // `return 0;` after such a switch). Each such statement bumps soft_ret_count;
    // check_block only treats a statement's `returns` as hard (the unreachable
    // guard) when no soft return was established inside it.
    uint64_t soft_ret_count = 0;
    // does this statement contain a `break` that leaves the enclosing switch / loop
    // (one not bound by a loop or switch nested inside the statement)?
    static bool block_breaks_out(const Block& b) {
        for (const auto& st : b.stmts) if (stmt_breaks_out(*st)) return true;
        return false;
    }
    static bool stmt_breaks_out(const Stmt& st) {
        if (ast_as<const BreakStmt*>(&st)) return true;
        if (auto* is = ast_as<const IfStmt*>(&st)) {
            bool hit = false;
            for_each_if_arm(*is, [&](const IfStmt& arm) { if (block_breaks_out(arm.then_b)) hit = true; },
                                 [&](const Block& eb) { if (block_breaks_out(eb)) hit = true; });
            return hit;
        }
        if (auto* bs = ast_as<const BlockStmt*>(&st)) return block_breaks_out(bs->block);
        if (auto* tc = ast_as<const TryCatchStmt*>(&st)) {
            if (block_breaks_out(tc->try_body)) return true;
            for (const auto& cc : tc->catches) if (block_breaks_out(cc.body)) return true;
            return false;
        }
        if (auto* ms = ast_as<const MatchStmt*>(&st)) {
            for (const auto& arm : ms->arms) if (block_breaks_out(arm.body)) return true;
            return false;
        }
        return false;   // loops and switches bind their own breaks
    }
    // The statement a case body ends with, looking through trailing `{ ... }` blocks.
    static const Stmt* last_stmt_through_blocks(const Block& b) {
        const Block* cur = &b;
        for (int depth = 0; depth < 256; ++depth) {
            if (cur->stmts.empty()) return nullptr;
            const Stmt* last = cur->stmts.back().get();
            auto* bs = ast_as<const BlockStmt*>(last);
            if (!bs) return last;
            if (bs->block.stmts.empty()) return last;
            cur = &bs->block;
        }
        return nullptr;
    }

    // True when control can never run off the end of `s`: return / break / continue, a block
    // that ends so, or an `if ... else` whose every arm ends so (GA-LANG: a switch case may end
    // in `if (c) { return 1; } else { return 2; }`).
    static bool stmt_never_falls_through(const Stmt* s, int depth = 0) {
        if (!s || depth > 64) return false;
        if (ast_as<const ReturnStmt*>(s) || ast_as<const BreakStmt*>(s) ||
            ast_as<const ContinueStmt*>(s)) return true;
        if (auto* bs = ast_as<const BlockStmt*>(s))
            return !bs->block.stmts.empty() && stmt_never_falls_through(bs->block.stmts.back().get(), depth + 1);
        if (auto* is = ast_as<const IfStmt*>(s)) {
            if (!is->has_else) return false;
            return !is->then_b.stmts.empty() && stmt_never_falls_through(is->then_b.stmts.back().get(), depth + 1) &&
                   !is->else_b.stmts.empty() && stmt_never_falls_through(is->else_b.stmts.back().get(), depth + 1);
        }
        return false;
    }

    // --- statements ---
    void check_block(Block& b, const Type* ret_ty, bool& returns);
    void check_stmt(Stmt& s, const Type* ret_ty, bool& returns);
    void check_func(FuncDecl& f);

    // @realtime contract validation runs after ordinary type checking has
    // resolved every CallExpr. It is intentionally conservative for native
    // calls: only the explicitly-audited pure/math/buffer surface is allowed.
    // Direct calls between @realtime functions in the same module are allowed
    // provided the resulting @realtime call graph is acyclic (a DAG).
    struct RtCallEdge {
        size_t callee_idx;
        Loc loc;
    };
    bool rt_precheck_pass = false;
    size_t rt_current_func_idx = SIZE_MAX;
    std::unordered_map<int, size_t> rt_slot_to_func_idx;
    std::unordered_map<size_t, std::vector<RtCallEdge>> rt_call_edges;

    void validate_realtime(FuncDecl& f);
    void validate_realtime_block(const Block& b);
    void validate_realtime_stmt(const Stmt& s);
    void validate_realtime_expr(const Expr& e);
    void validate_realtime_cycles();
    // Tier 1 static_assert: fold cond + resolve (true -> elided, false ->
    // compile error with msg, non-const -> compile error). Shared by the
    // in-body check_stmt path and the top-level prog.static_asserts pass so
    // both positions apply the identical compile-time verdict.
    void check_static_assert(StaticAssertStmt& sa);

    // --- constexpr fn evaluation (Tier 1) ---
    // A tree-walking interpreter that evaluates a constexpr fn call at sema
    // time to produce a compile-time i64 result. Bounded: max 256 recursion
    // depth (nested constexpr calls) and a TOTAL iteration budget of
    // CE_MAX_TOTAL_ITERS across ALL loops in one eval (see ce_eval_stmt's loop
    // cases). The total budget is what makes the bound real: a per-loop counter
    // alone is bypassed by NESTED loops (N nested 100k loops = 100k^N iters,
    // a compile-time DoS). The shared counter credits every loop body iteration
    // across every nesting level against one budget, so nesting cannot multiply
    // past it. Only i64 integer fns in this increment; float/bool/struct fns
    // skip constexpr eval and fall back to runtime calls.
    static constexpr int64_t CE_MAX_TOTAL_ITERS = 100000;
    // Security audit F107/F108: the real work bound. Every evaluated
    // expression/statement node and every constexpr call is charged against
    // ONE step budget per top-level fold (ce_fold_steps, reset in
    // try_fold_constexpr_call and shared by every nested call - a fresh
    // per-frame counter let branching recursion run O(2^depth)), plus a
    // per-compilation cap across all fold sites. Exhausting either, or the
    // evaluator's nesting/stack bound, fails the fold: the call stays a
    // runtime call (never a compile error, never a host crash).
    static constexpr int64_t CE_MAX_FOLD_STEPS = 1000000;
    static constexpr int64_t CE_MAX_COMPILE_STEPS = 8000000;
    int64_t ce_fold_steps = 0;
    int64_t ce_compile_steps = 0;
    int ce_eval_depth = 0;
    // Steps each failed call has charged to ce_compile_steps. ConstInitPass
    // refunds them before its one retry of the call, so the real work of a
    // compilation is at most about twice CE_MAX_COMPILE_STEPS.
    std::unordered_map<const CallExpr*, int64_t> failed_call_steps;
    // Per-compilation caches: name -> constexpr FuncDecl (the evaluator used
    // to scan prog->funcs linearly on every nested call) and each fn's value
    // range (computed once, not on every call of a recursive fold).
    std::unordered_map<std::string, const FuncDecl*> ce_fn_index;
    bool ce_fn_index_built = false;
    std::unordered_map<const FuncDecl*, std::pair<int64_t, int64_t>> ce_range_cache;
    const FuncDecl* ce_find_fn(const std::string& name) {
        if (!ce_fn_index_built) {
            // keyed by QUALIFIED name (K1-NS-UPGRADE): a bare-name "first
            // wins" index folded a top-level call with a same-named
            // namespaced fn's body. Callers pass resolve_script_call_key().
            for (const auto& f : prog->funcs) ce_fn_index.emplace(fn_key(f), &f);
            ce_fn_index_built = true;
        }
        auto it = ce_fn_index.find(name);
        return it == ce_fn_index.end() ? nullptr : it->second;
    }
    struct ConstEvalCtx {
        std::vector<std::unordered_map<std::string, int64_t>> scopes;
        // Compile-time lengths of local fixed arrays and tracked slices in each
        // block scope (parallel to `scopes`; -1 = scalar/unknown binding
        // shadowing any outer binding of the same name).
        std::vector<std::unordered_map<std::string, int64_t>> len_scopes;
        int64_t result = 0;
        bool returned = false;
        bool broke = false;
        bool continued = false;
        int depth = 0;
        int64_t total_iters = 0;  // shared across ALL loops in this eval (DoS bound)
        // F6: every value this frame computes must lie in the intersection of
        // the integer ranges of all types the fn mentions (params, return,
        // annotated lets, casts, typed literals, constexpr callee returns).
        // The interpreter computes at i64 width; inside that range no
        // width-normalization can apply at runtime, so the fold equals the
        // runtime value. A value outside it fails the fold (runtime call).
        int64_t lo = INT64_MIN;
        int64_t hi = INT64_MAX;
        std::string ns;   // namespace of the fn being evaluated (call resolution)
    };
    bool eval_constexpr_fn(const FuncDecl& fn, const std::vector<int64_t>& arg_values,
                           int64_t& result_out, std::string& err, int depth = 0);
    bool ce_eval_expr(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err);
    bool ce_eval_expr_impl(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err);
    bool ce_eval_len(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err);
    bool ce_eval_block(const Block& b, ConstEvalCtx& ctx, std::string& err);
    bool ce_eval_stmt(const Stmt& s, ConstEvalCtx& ctx, std::string& err);
    bool ce_eval_stmt_impl(const Stmt& s, ConstEvalCtx& ctx, std::string& err);
    bool ce_charge(std::string& err);
    void ce_fn_value_range(const FuncDecl& fn, int64_t& lo, int64_t& hi);

    // Pre-pass: fold constexpr calls into IntLits BEFORE check_expr runs
    // (mirrors lower_enum_access_expr's pattern - walks ExprPtr& slots so
    // nodes can be replaced in place). Runs bottom-up so nested constexpr
    // calls fold inner-first.
    void lower_constexpr_calls_expr(ExprPtr& slot);
    void lower_constexpr_calls_block(Block& b);
    void lower_constexpr_calls_stmt(Stmt& s);
    void try_fold_constexpr_call(ExprPtr& slot, bool refund_failed_attempts = false);

    // --- #20 lambdas with by-value capture ---
    // Walk a lambda body to find Idents that resolve to a local in an
    // ENCLOSING scope (scope index < lambda_scope_start). Those are the
    // by-value captures. Globals, fn names, and the lambda's own params/
    // locals are NOT captures. Dedups by name; preserves first-encounter
    // order (which becomes the env field order).
    void collect_captures_expr(const Expr& e, size_t lambda_scope_start,
                               std::vector<std::string>& out);
    void collect_captures_block(const Block& b, size_t lambda_scope_start,
                               std::vector<std::string>& out);
    void collect_captures_stmt(const Stmt& s, size_t lambda_scope_start,
                               std::vector<std::string>& out);
    // Security audit F28/F18: capture collection is SCOPE-AWARE. cap_shadow
    // is a stack of names declared inside the lambda body (its params, lets,
    // for/for-each vars, catch bindings, match struct-pattern bindings); an
    // Ident bound by one of them is a body local, never a capture.
    // cap_declared records every name the lambda's OWN body declares (not a
    // nested lambda's), so check_lambda can reject a body declaration that
    // shadows a name that IS captured elsewhere in the body (lowering
    // resolves a captured name to the env slot before body locals).
    std::vector<std::unordered_set<std::string>> cap_shadow;
    std::unordered_set<std::string> cap_declared;
    int cap_nested_lambda_depth = 0;
    bool cap_is_shadowed(const std::string& n) const {
        for (const auto& st : cap_shadow) if (st.count(n)) return true;
        return false;
    }
    void cap_declare(const std::string& n) {
        if (n.empty()) return;
        if (cap_shadow.empty()) cap_shadow.emplace_back();
        cap_shadow.back().insert(n);
        if (cap_nested_lambda_depth == 0) cap_declared.insert(n);
    }
    void cap_note_ref(const std::string& name, size_t lambda_scope_start,
                      std::vector<std::string>& out) {
        if (cap_is_shadowed(name)) return;
        for (size_t i = 0; i < lambda_scope_start && i < scopes.size(); ++i) {
            for (const auto& v : scopes[i]) {
                if (v.name == name) {
                    if (std::find(out.begin(), out.end(), name) == out.end())
                        out.push_back(name);
                    return;
                }
            }
        }
    }
    // Type-check a LambdaExpr: determine captures, build the env, prepend the
    // hidden __env param to the synthetic fn, check the body, set the type.
    const Type* check_lambda(LambdaExpr& le);
    // Check a synthetic lambda fn's body (called from check_func when the fn
    // is a lambda). Binds __env + the captures (as env-capture vars) + the
    // declared params, then checks the body.
    void check_lambda_func(FuncDecl& f);
    // #20 pre-pass: upgrade `fn(Args)->Ret` param types to is_lambda where a
    // call site passes a lambda to that param. Walks all fn bodies for
    // CallExpr args that are LambdaExprs.
    void upgrade_lambda_param_types();
    void upgrade_lambda_params_block(Block& b, std::unordered_set<std::string>& lam_locals);
    void upgrade_lambda_params_stmt(Stmt& s, std::unordered_set<std::string>& lam_locals);
    void upgrade_lambda_params_expr(Expr& e, const std::unordered_set<std::string>& lam_locals);
    bool lambda_upgrade_changed = false;  // K1: fixpoint flag for upgrade_lambda_param_types
};

const Type* Checker::check_new_expr(Expr& e, NewExpr* ne, const Type* expected) {
    if (prog) prog->uses_gc_heap = true;
    // Resolve named type inside alloc_ty (structs, typed enums, handles, nested `*T`).
    std::function<void(Type&)> resolve_alloc = [&](Type& t) {
        if (t.is_gc_ref && t.elem) { resolve_alloc(*t.elem); return; }
        if ((t.is_slice || t.array_len > 0) && t.elem) { resolve_alloc(*t.elem); return; }
        if (t.is_lambda || t.is_fn_handle) {
            for (auto& p : t.recorded_params) if (p) resolve_alloc(*p);
            if (t.recorded_ret) resolve_alloc(*t.recorded_ret);
            return;
        }
        if (t.prim == Prim::Void && !t.struct_name.empty()) {
            if (payload_enum_names.count(t.struct_name)) {
                t.enum_name = t.struct_name;
                return;
            }
            auto teit = typed_enum_backing.find(t.struct_name);
            if (teit != typed_enum_backing.end()) {
                t.prim = teit->second;
                t.enum_name = t.struct_name;
                t.struct_name.clear();
                return;
            }
            if (!structs || structs->find(t.struct_name) == structs->end())
                t.prim = Prim::I64;
        }
    };
    if (ne->alloc_ty) resolve_alloc(*ne->alloc_ty);
    if (!ne->alloc_ty || contains_void(ne->alloc_ty.get())) {
        sema_err("'new' cannot allocate void type", ne->loc.line, ne->loc.col);
        e.ty = intern(make_gc_ref(std::make_shared<Type>(type_i64())));
        return e.ty;
    }
    if (is_payload_enum_type(ne->alloc_ty.get())) {
        sema_err("'new' is not supported for payload enums yet", ne->loc.line, ne->loc.col);
        e.ty = intern(make_gc_ref(std::make_shared<Type>(type_i64())));
        return e.ty;
    }
    check_type_not_enum(ne->alloc_ty.get(), ne->loc);
    const Type* aty = ne->alloc_ty.get();
    const StructLayout* layout = is_registered_struct(aty) ? &structs->at(aty->struct_name) : nullptr;
    if (ne->is_braced) {
        if (!layout) {
            sema_err("braced 'new " + aty->to_string() + " { ... }' requires a struct type",
                ne->loc.line, ne->loc.col);
        } else {
            fill_struct_defaults(aty->struct_name, ne->fields, ne->loc);   // GA-LANG-16
            std::unordered_set<std::string> seen_fields;
            for (auto& kv : ne->fields) {
                if (!seen_fields.insert(kv.first).second)
                    sema_err("duplicate field '" + kv.first + "' in 'new " + aty->struct_name + "'",
                        kv.second->loc.line, kv.second->loc.col);
                auto fit = layout->fields.find(kv.first);
                if (fit == layout->fields.end()) {
                    sema_err("struct '" + aty->struct_name + "' has no field '" + kv.first + "'" +
                        did_you_mean(kv.first, layout->field_names), kv.second->loc.line, kv.second->loc.col);
                    continue;
                }
                const Type* want = fit->second.ty;
                const Type* got = check_value(kv.second, want, true);
                if (!types_compatible(want, got))
                    sema_err("field '" + kv.first + "' type mismatch in 'new " + aty->struct_name +
                        "' (expected " + want->to_string() + ", got " + got->to_string() + ")" +
                        mismatch_hint(want, got, nullptr),
                        kv.second->loc.line, kv.second->loc.col);
                if (got && got->is_lambda)
                    report_lambda_env_escape(*kv.second, "stored in heap object '" + aty->struct_name + "." + kv.first + "'");
                if (got && is_local_view_value(got, *kv.second))
                    sema_err("cannot store a stack-derived slice into heap-allocated '" + aty->struct_name + "." + kv.first + "'",
                        kv.second->loc.line, kv.second->loc.col);
            }
            // Callable fields must be explicitly initialized (zero is slot-0).
            for (const auto& fname : layout->field_names) {
                if (seen_fields.count(fname)) continue;
                auto fit = layout->fields.find(fname);
                if (fit != layout->fields.end() && type_contains_callable(fit->second.ty))
                    sema_err("callable field '" + fname + "' of 'new " + aty->struct_name + "' must be initialized",
                        ne->loc.line, ne->loc.col);
            }
        }
    } else {
        // Positional `new T(a0, a1, ...)` or `new T()`
        if (layout) {
            if (ne->args.empty()) {
                for (const auto& fname : layout->field_names) {
                    auto fit = layout->fields.find(fname);
                    if (fit != layout->fields.end() && type_contains_callable(fit->second.ty))
                        sema_err("callable field '" + fname + "' of 'new " + aty->struct_name + "' must be initialized",
                            ne->loc.line, ne->loc.col);
                }
            } else if (ne->args.size() != layout->field_names.size()) {
                sema_err("'new " + aty->struct_name + "(...)' expects 0 or " +
                    std::to_string(layout->field_names.size()) + " args, got " +
                    std::to_string(ne->args.size()), ne->loc.line, ne->loc.col);
                for (auto& a : ne->args) check_expr(*a);
            } else {
                for (size_t idx = 0; idx < ne->args.size(); ++idx) {
                    const std::string& fname = layout->field_names[idx];
                    const Type* want = layout->fields.at(fname).ty;
                    const Type* got = check_value(ne->args[idx], want, true);
                    if (!types_compatible(want, got))
                        sema_err("argument " + std::to_string(idx) + " ('" + fname + "') of 'new " +
                            aty->struct_name + "' type mismatch (expected " + want->to_string() +
                            ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                            ne->args[idx]->loc.line, ne->args[idx]->loc.col);
                    if (got && got->is_lambda)
                        report_lambda_env_escape(*ne->args[idx], "stored in heap object '" + aty->struct_name + "." + fname + "'");
                    if (got && is_local_view_value(got, *ne->args[idx]))
                        sema_err("cannot store a stack-derived slice into heap-allocated '" + aty->struct_name + "'",
                            ne->args[idx]->loc.line, ne->args[idx]->loc.col);
                }
            }
        } else {
            // Scalar / box / GC ref / lambda / fixed-array heap box
            if (ne->args.empty()) {
                if (type_contains_callable(aty))
                    sema_err("'new " + aty->to_string() + "()' must provide an initial value for a callable type",
                        ne->loc.line, ne->loc.col);
            } else if (ne->args.size() == 1) {
                const Type* got = check_value(ne->args[0], aty, true);
                if (!types_compatible(aty, got))
                    sema_err("'new " + aty->to_string() + "(...)' initializer mismatch (expected " +
                        aty->to_string() + ", got " + got->to_string() + ")" +
                        mismatch_hint(aty, got, nullptr), ne->args[0]->loc.line, ne->args[0]->loc.col);
                if (got && got->is_lambda)
                    report_lambda_env_escape(*ne->args[0], "stored in heap box");
                if (got && is_local_view_value(got, *ne->args[0]))
                    sema_err("cannot store a stack-derived slice into a heap box",
                        ne->args[0]->loc.line, ne->args[0]->loc.col);
            } else {
                sema_err("'new " + aty->to_string() + "(...)' expects 0 or 1 initializer, got " +
                    std::to_string(ne->args.size()), ne->loc.line, ne->loc.col);
                for (auto& a : ne->args) check_expr(*a);
            }
        }
    }
    e.ty = intern(make_gc_ref(std::make_shared<Type>(*aty)));
    return e.ty;
}

const Type* Checker::check_string_lit(Expr& e, StringLit* lit, const Type* expected) {
    // string literal -> slice<u8> (rodata, docs/spec/MEMORY_AND_GC.md Section 6). Bake a
    // stable-address copy into the Program's rodata store so codegen can
    // emit an absolute pointer immediate (same lifetime contract as the
    // type_store above - must outlive codegen/JIT execution).
    // Optional fixed-key XOR obfuscation (Program::string_xor_key; 0 =
    // off, the default for every shipped host): when the host sets a
    // nonzero key, the bytes are XORed with that single per-compile byte
    // before storing, and codegen XORs them back inline into a temp frame
    // slot at each use site. This only keeps plaintext out of a casual
    // dump of rodata; a one-byte XOR key is not encryption and protects
    // nothing against anyone who can read the module.
    e.ty = lit->ty = intern(make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
    uint8_t key = prog->string_xor_key;
    auto enc = std::make_shared<std::string>(lit->s);
    if (key != 0) {
        for (auto& c : *enc) c ^= key;
        lit->encrypted = true;
    }
    lit->baked_key = key;
    lit->baked_ptr = reinterpret_cast<const uint8_t*>(enc->data());
    lit->baked_len = int64_t(enc->size());
    prog->rodata_store.push_back(std::move(enc));
    // Implicit conversion: when a `string` (not slice<u8>, and not
    // anything else - e.g. today's print_str(uint8_t*,int64_t) natives
    // stay exactly as they are, since their param type is slice<u8>, not
    // string) is expected here, the literal still bakes as slice<u8>
    // rodata above (the conversion call needs a slice to convert FROM),
    // but its resolved type becomes `string` and codegen (see StringLit's
    // codegen case) emits a real string_from_slice(ptr,len) call right
    // after materializing that slice, using its handle result instead.
    // This is the ONLY implicit conversion in the language other than
    // numeric literal adaptation just above - gated on an exact match of
    // `expected` so no existing bare-literal-as-slice call site changes.
    //
    // `expected == nullptr` also takes this branch: by construction, the
    // only caller that checks an expression with no expected type at all
    // is a type-less `let x = ...;`/`auto x = ...;` (every other call
    // site - a typed let, a return, a call argument, a binary operand -
    // always has SOME expected type to pass down). Defaulting THAT case
    // to `u8[]` was a silent trap: `let s = "literal";` then couldn't be
    // passed to any native expecting `string` (e.g. print_string) without
    // an explicit `: string` annotation, since sema has no later pass
    // that revisits an already-declared variable's type based on how
    // it's subsequently used. `string` is the far more useful default
    // for "a variable holding a string literal, no annotation given."
    // (A literal on the left of an operator is checked twice, first with no wanted type: what that gave is taken back, or `"hi" == t` with
    // t: u8[] would hand over the handle of a string in the place of a pointer and a length.)
    lit->implicit_to_string = false;
    lit->to_string_native_fn = nullptr;
    lit->to_string_native_name.clear();
    if (!expected || (expected->prim == Prim::I64 && expected->struct_name == "string")) {
        auto nit = natives->find("string_from_slice");
        if (nit != natives->end()) {
            lit->implicit_to_string = true;
            lit->to_string_native_fn = nit->second.fn_ptr;
            lit->to_string_native_name = nit->first;
            // `expected` is null in the "no context at all" case this
            // branch now also covers - build the `string` Type directly
            // rather than reusing `expected` itself (which would just
            // set the resolved type to null).
            const Type* string_ty = expected;
            if (!string_ty) { Type t; t.prim = Prim::I64; t.struct_name = "string"; string_ty = intern(t); }
            e.ty = lit->ty = string_ty;
        }
    }
    return e.ty;
}

const Type* Checker::check_fn_handle_expr(Expr& e, FnHandleExpr* h) {
    // v1.0 Tier 2 cross-module handle `&mod::fn` (docs/MODULES.md + plan_FUNCTION_REFS.md):
    // resolve against the host-provided ModuleExportTable, stamp the
    // target module's registry id + the fn's slot, and build a
    // cross-module-tagged fn-handle type carrying the export's recorded
    // signature. Unlike a cross-module CALL (which defers an unresolved
    // module to a runtime trap — the module may register later), a HANDLE
    // bakes its (module_id, slot) into the call site at the `&mod::fn`
    // point; if the module/fn is not resolvable NOW there is no valid value
    // to bake, so it is a hard sema error (not a deferred trap). The
    // runtime guard still validates a (forged) cross-module handle against
    // the target module's allowlist before dispatch (REDSHELL #6 lifted
    // cross-module), so forged out-of-range / unregistered handles trap.
    // `&M::f` where no linked module is named M but the program has `namespace M { fn f }`:
    // the ordinary handle of that function (a real linked module of that name keeps priority).
    if (h->is_cross_module && !(module_exports && module_exports->count(h->module_alias)) &&
        script_slots->count(h->module_alias + "::" + h->fn_name)) {
        auto qid = std::make_unique<Ident>();
        qid->loc = h->loc; qid->name = h->module_alias + "::" + h->fn_name;
        h->operand = std::move(qid);
        h->is_cross_module = false;
    }
    if (h->is_cross_module) {
        if (!module_exports) {
            sema_err("'&" + h->module_alias + "::" + h->fn_name +
                "' cannot resolve: no modules are linked in this module",
                h->loc.line, h->loc.col);
            e.ty = err_type(); return e.ty;
        }
        auto mit = module_exports->find(h->module_alias);
        if (mit == module_exports->end()) {
            sema_err("'&" + h->module_alias + "::" + h->fn_name +
                "' cannot resolve module '" + h->module_alias +
                "' (it is not linked; a cross-module handle requires the "
                "target module to be registered at compile time)",
                h->loc.line, h->loc.col);
            e.ty = err_type(); return e.ty;
        }
        for (const auto& exp : mit->second) {
            if (exp.fn_name == h->fn_name) {
                h->cross_module_unresolved = false;
                h->cross_module_id = exp.module_id;
                h->cross_module_slot = exp.slot;
                h->cross_module_target_mode = static_cast<uint8_t>(exp.dispatch_mode);  // Red 7
                Type t = type_i64();
                t.is_fn_handle = true;
                t.is_cross_module_handle = true;
                if (exp.unknown_sig) {
                    // K1/F4: a handle to a signature-less (v1 .em) export
                    // would be a bare `fn` whose real target layout was
                    // never checked against the scalar-safe rule.
                    sema_err("'&" + h->module_alias + "::" + h->fn_name +
                        "' targets an export with no recorded signature (v1 .em); "
                        "handles to signature-less exports are not allowed",
                        h->loc.line, h->loc.col);
                    e.ty = err_type(); return e.ty;
                }
                {
                    std::string bad;
                    if (!xmod_struct_identity_ok(exp, bad)) {
                        sema_err("'&" + h->module_alias + "::" + h->fn_name + "': struct '" + bad +
                            "' in its signature does not have the same layout in both modules "
                            "(or the module publishes no layout for it)", h->loc.line, h->loc.col);
                        e.ty = err_type(); return e.ty;
                    }
                }
                // K1-XMOD-HANDLE-SPACE: calling through this handle would
                // pass this module's intra handles / lambdas into, or take
                // the target module's intra handles out of, the other
                // module's dispatch space.
                {
                    bool callable = type_contains_callable(&exp.ret);
                    for (const auto& p : exp.params) callable = callable || type_contains_callable(&p);
                    if (callable) {
                        sema_err("'&" + h->module_alias + "::" + h->fn_name + "': its signature holds a fn "
                            "handle / lambda, which cannot cross a module boundary" +
                            std::string(HINT_XMOD_CALLABLE), h->loc.line, h->loc.col);
                        e.ty = err_type(); return e.ty;
                    }
                }
                t.has_recorded_sig = true;
                for (const auto& p : exp.params)
                    t.recorded_params.push_back(std::make_shared<Type>(p));
                t.recorded_ret = std::make_shared<Type>(exp.ret);
                e.ty = intern(t); return e.ty;
            }
        }
        // F1 visibility (mirrors the cross-module CALL path): the module IS
        // registered but no exported fn matches — the target is private or
        // undefined, so it is not part of the module's public surface.
        sema_err("'&" + h->module_alias + "::" + h->fn_name +
            "' targets a function that is not exported by module '" +
            h->module_alias + "' (it is private or undefined)",
            h->loc.line, h->loc.col);
        e.ty = err_type(); return e.ty;
    }
    auto* id = ast_as<Ident*>(h->operand.get());
    if (!id) {
        sema_err("'&' may only be applied to a function name, not an expression", h->loc.line, h->loc.col);
        e.ty = err_type(); return e.ty;
    }
    auto sit = script_slots->find(id->name);
    // `&f` inside namespace M gives M::f first, then the top-level f (GA-DIAG-03 polish: same order as a call)
    if (!current_ns.empty() && id->name.find("::") == std::string::npos) {
        auto qit = script_slots->find(current_ns + "::" + id->name);
        if (qit != script_slots->end()) {
            if (sit != script_slots->end())
                sema_warn("inside namespace '" + current_ns + "', '&" + id->name + "' now means '&" + current_ns + "::" + id->name +
                    "' (before, the top-level '" + id->name + "' won); rename one of the two functions to say which you want",
                    h->loc.line, h->loc.col);
            id->name = current_ns + "::" + id->name; sit = qit;
        }
    }
    if (sit == script_slots->end()) {
        sema_err("'" + id->name + "' is not a script function in this module "
            "(cannot take a handle of a native or an unknown name)",
            h->loc.line, h->loc.col);
        e.ty = err_type(); return e.ty;
    }
    h->slot = sit->second;
    // Build a fn-handle type carrying the source fn's recorded signature,
    // so a `let h = &fib; h(5);` call checks 5 against fib's (i64) param (§4.4).
    Type t = type_i64();
    t.is_fn_handle = true;
    // K1-NS-HANDLE: the slot came from script_slots, keyed by QUALIFIED
    // name; the signature must come from the SAME fn. A bare-name match
    // paired `&f`'s slot with an earlier-declared `N::f`'s signature
    // (call any fn with any word layout).
    const FuncDecl* target = find_fn_by_key(id->name);
    // K1: a handle must carry its target's real signature. A slot with no
    // FuncDecl in this program would yield a signature-less (bare) handle
    // that skipped the scalar-safe gate; a synthetic lambda fn expects a
    // hidden env first argument, so a plain handle to it would let the
    // script choose the env pointer.
    if (!target) {
        sema_err("'&" + id->name + "': no function declaration with that name in this module",
            h->loc.line, h->loc.col);
        e.ty = err_type(); return e.ty;
    }
    if (target->is_lambda) {
        sema_err("'&" + id->name + "' names a compiler-generated lambda body; take the lambda "
            "value itself instead", h->loc.line, h->loc.col);
        e.ty = err_type(); return e.ty;
    }
    // TS7 / F89: the slot comes from the same FuncDecl as the signature
    // (a legacy bare-name host map can name a different fn's slot).
    if (target->slot >= 0) h->slot = target->slot;
    t.has_recorded_sig = true;
    for (auto& p : target->params) t.recorded_params.push_back(p.ty);
    t.recorded_ret = std::make_shared<Type>(*target->ret);
    e.ty = intern(t); return e.ty;
}

const Type* Checker::check_call_expr(Expr& e, CallExpr* c, const Type* expected, bool allow_struct_ret_call) {
    if (!hidden_calls.empty() && hidden_calls.count(c)) { e.ty = err_type(); return e.ty; }
    // v1.0 Tier 2 first-class call (docs/planning/plan_FUNCTION_REFS.md §4.3): handle(args).
    // The target is a RUNTIME i64 fn handle, not a compile-time-known name.
    // Type the target; it must be a fn handle. If it carries a recorded sig,
    // check args against it; if bare `fn` (no recorded sig, e.g. a param),
    // args are unchecked at the type level — the runtime guard (§5) still
    // validates the handle is a registered slot before dispatch.
    if (c->indirect_target) {
        const Type* tt = check_expr(*c->indirect_target);
        if (tt && tt->is_lambda) {
            // Direct invocation of a lambda-producing expression, e.g. `(make_counter(1))()`.
            c->lambda_target = std::move(c->indirect_target);
            c->is_lambda_call = true;
            size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
            if (nargs != tt->recorded_params.size()) {
                sema_err("lambda call has " + std::to_string(nargs) +
                    " arg(s) but the lambda takes " +
                    std::to_string(tt->recorded_params.size()),
                    c->loc.line, c->loc.col);
                e.ty = err_type(); return e.ty;
            }
            size_t i = 0;
            for (auto& a : c->args) {
                const Type* want = tt->recorded_params[i++].get();
                const Type* got = check_script_arg_value(a, want);
                if (!types_compatible(want, got))
                    sema_err("lambda argument type mismatch (expected " + want->to_string() +
                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                        a->loc.line, a->loc.col);
                reject_local_view_slice_arg_unseen_body(*c, *a, "a lambda call", i);
                reject_by_ref_lambda_escape(*a);
            }
            e.ty = intern(*tt->recorded_ret);
            return e.ty;
        }
        if (!tt || !tt->is_fn_handle) {
            sema_err("call target must be a function handle (fn), got '" +
                (tt ? tt->to_string() : std::string("?")) + "'",
                c->loc.line, c->loc.col);
            e.ty = err_type(); return e.ty;
        }
        c->is_indirect = true;
        if (tt->has_recorded_sig) {
            size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
            if (nargs != tt->recorded_params.size()) {
                sema_err("function handle call has " + std::to_string(nargs) +
                    " arg(s) but the function takes " +
                    std::to_string(tt->recorded_params.size()),
                    c->loc.line, c->loc.col);
                e.ty = err_type(); return e.ty;
            }
            size_t i = 0;
            if (c->receiver) {
                const Type* want = tt->recorded_params[0].get();
                const Type* got = check_script_arg_value(c->receiver, want);
                if (!types_compatible(want, got))
                    sema_err("function handle receiver type mismatch (expected " + want->to_string() +
                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                        c->receiver->loc.line, c->receiver->loc.col);
                // C5 (indirect / fn-handle call): callee body not visible.
                reject_local_view_slice_arg_opaque_callee(*c, *c->receiver,
                    "a function handle call", 0);
                ++i;
            }
            for (auto& a : c->args) {
                const Type* want = tt->recorded_params[i++].get();
                const Type* got = check_script_arg_value(a, want);
                if (!types_compatible(want, got))
                    sema_err("function handle argument type mismatch (expected " + want->to_string() +
                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                        a->loc.line, a->loc.col);
                // C5 (indirect / fn-handle call): callee body not visible.
                reject_local_view_slice_arg_opaque_callee(*c, *a,
                    "a function handle call", i);
            }
            e.ty = intern(*tt->recorded_ret);
        } else {
            check_bare_fn_call_args(*c, "a bare `fn` handle");
            e.ty = intern(type_i64());   // default ret for a bare-`fn` call
        }
        return e.ty;
    }
    if (tc_try_builtin_call(*c)) return c->ty;   // GA-LANG-14: len / cap of a bounded list
    // f-string interpolation sentinel (Item D - synthesized by the
    // parser's build_fstring_expr around every {expr} segment, never
    // user-callable). Resolve BEFORE the normal natives lookup below:
    // check the sole inner sub-expression with no type hint, then
    // retarget this call to whichever real converter fits its resolved
    // type, reusing CallExpr's existing is_native/native_fn stamp
    // fields - no new AST fields needed, and codegen (which only ever
    // sees a normal resolved-native CallExpr by the time it runs) needs
    // no changes at all.
    if (c->name == "__fstring_to_string") {
        const Type* it = check_expr(*c->args[0]);
        if (c->args.size() == 2) return check_fstring_spec(*c, e, it);   // GA-LANG-16: {value:spec}
        std::string conv;
        if (it && it->prim==Prim::I64 && it->struct_name=="string") conv = "string_identity";
        else if (it && it->is_bool())                               conv = "string_from_bool";
        // F136: an UNSIGNED value goes through string_from_u64 (a u64
        // above INT64_MAX printed as a negative number through
        // string_from_i64). Narrower unsigned values are zero-extended
        // words, so either converter prints them; a host whose native
        // table predates string_from_u64 keeps the old i64 conversion.
        else if (it && is_num_int(it) && it->is_uint() && natives->count("string_from_u64"))
                                                                     conv = "string_from_u64";
        else if (it && is_num_int(it))                                conv = "string_from_i64"; // signed ints of every width: codegen passes a sign-extended 8-byte value
        else if (it && it->prim==Prim::F32)                         conv = "string_from_f32";
        else if (it && it->prim==Prim::F64)                         conv = "string_from_f64";
        else if (it && it->is_slice && it->elem && it->elem->prim==Prim::U8) conv = "string_from_slice";
        else {
            sema_err("cannot interpolate a value of type '" + (it ? it->to_string() : std::string("?")) +
                "' into an f-string", c->loc.line, c->loc.col);
            e.ty = err_type(); return e.ty;
        }
        auto cit = natives->find(conv);
        if (cit == natives->end()) {
            sema_err("f-strings are not available here: this host has no string extension (no native '" + conv + "'); in a console cart draw the parts one after another with text(\"...\") and num(value)", c->loc.line, c->loc.col);
            e.ty = err_type(); return e.ty;
        }
        c->name = conv;
        c->is_native = true;
        c->native_fn = cit->second.fn_ptr;
        c->native_binding_name = cit->first;
        e.ty = intern(cit->second.ret);
        return e.ty;
    }
    // v0.5 cross-module call `mod::fn(args)` (docs/MODULES.md §6). Resolve against
    // the host-provided module export table. Resolved -> stamp the call's
    // cross_module_id/slot + ret type (so the arg/return type-check below
    // still works). Unresolved -> deferred trap (NOT a hard error — the
    // module may register later, §5 step 1/3); ret type is i64 (the handle/
    // int default — arg checking is skipped, codegen emits a trap stub).
    if (!c->module_alias.empty()) {
        // Tier 1 namespaces: if the alias is a namespace (not a module),
        // resolve Foo::bar as a same-module call to the qualified name.
        if (namespace_names.count(c->module_alias)) {
            std::string qualified = c->module_alias + "::" + c->name;
            auto ssi = script_sigs.find(qualified);
            if (ssi != script_sigs.end()) {
                // Found a namespaced fn. Rewrite as a same-module call:
                // clear module_alias, set name to qualified, fall through
                // to the normal same-module resolution + arg type-check.
                c->module_alias.clear();
                c->cross_module_unresolved = false;
                c->name = qualified;
                goto namespace_resolved;
            } else {
                sema_err("namespace '" + c->module_alias + "' has no function '" + c->name + "'",
                    c->loc.line, c->loc.col);
                for (auto& a : c->args) check_expr(*a);
                e.ty = intern(type_i64());
                return e.ty;
            }
        }
        c->cross_module_unresolved = true;  // assume unresolved until found
        if (module_exports) {
            auto mit = module_exports->find(c->module_alias);
            if (mit != module_exports->end()) {
                for (const auto& exp : mit->second) {
                    if (exp.fn_name == c->name) {
                        c->cross_module_unresolved = false;
                        c->cross_module_id = int(exp.module_id);
                        c->cross_module_slot = exp.slot;
                        c->cross_module_target_mode = static_cast<uint8_t>(exp.dispatch_mode);  // Red 7
                        if (exp.unknown_sig) {
                            // Security audit K1/F4: a v1 .em export carries no
                            // signature, so nothing ties the caller's argument
                            // words to the callee's parameter layout (two i64
                            // args to a slice-taking export forge a {ptr,len};
                            // a slice arg to an (i64,i64) export leaks its
                            // pointer). Calls to signature-less exports are
                            // rejected; relink against a v2+ .em, whose export
                            // table records each signature.
                            sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                                "' targets an export with no recorded signature (v1 .em); "
                                "calls to signature-less exports are not allowed - rebuild "
                                "the module as a v2+ .em",
                                c->loc.line, c->loc.col);
                            for (auto& a : c->args) check_expr(*a);
                            e.ty = intern(type_i64());
                            return e.ty;
                        }
                        // F19: structural identity of every struct in the
                        // signature (nominal equality alone let a same-named
                        // struct with a different layout cross the boundary).
                        {
                            std::string bad;
                            if (!xmod_struct_identity_ok(exp, bad)) {
                                sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                                    "': struct '" + bad + "' in its signature does not have the "
                                    "same layout in both modules (or the module publishes no "
                                    "layout for it)", c->loc.line, c->loc.col);
                                for (auto& a : c->args) check_expr(*a);
                                e.ty = intern(type_i64());
                                return e.ty;
                            }
                        }
                        // JIT export: type the call from the export's ret; check arity.
                        size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
                        if (nargs != exp.params.size()) {
                            sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                                "' expects " + std::to_string(exp.params.size()) +
                                " args, got " + std::to_string(nargs),
                                c->loc.line, c->loc.col);
                        }
                        // check each arg's type against the export's param types
                        for (size_t i = 0; i < c->args.size() && i < exp.params.size(); ++i) {
                            const Type* got = check_script_arg_value(c->args[i], &exp.params[i]);
                            if (!types_compatible(&exp.params[i], got))
                                sema_err("cross-module arg " + std::to_string(i) + " type mismatch (expected " +
                                    exp.params[i].to_string() + ", got " + got->to_string() + ")" +
                                    mismatch_hint(&exp.params[i], got, nullptr),
                                    c->loc.line, c->loc.col);
                            // C5 (cross-module, JIT export): callee body not visible
                            // — conservatively reject a stack-backed slice.
                            reject_local_view_slice_arg_opaque_callee(*c, *c->args[i],
                                "cross-module call '" + c->module_alias + "::" + c->name + "'",
                                i + 1);
                        }
                        // K1-XMOD-HANDLE-SPACE: an (intra-module) fn handle is a
                        // slot number in ITS OWN module's dispatch table and a
                        // lambda's env is a pointer into its creating frame; the
                        // other module dispatches/reads them in its own table
                        // under the declared signature (slice forging across
                        // modules). No fn handle / lambda - bare, recorded, inside
                        // an aggregate or as the return - crosses a module
                        // boundary until handles carry a module-qualified form.
                        for (size_t i = 0; i < exp.params.size(); ++i) {
                            if (!type_contains_callable(&exp.params[i])) continue;
                            sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                                "': parameter " + std::to_string(i + 1) + " holds a fn handle / "
                                "lambda, which cannot cross a module boundary (a handle is a slot "
                                "in its own module's dispatch table)" + std::string(HINT_XMOD_CALLABLE),
                                c->loc.line, c->loc.col);
                        }
                        if (type_contains_callable(&exp.ret))
                            sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                                "' returns a fn handle / lambda, which cannot cross a module "
                                "boundary (it would be dispatched in the wrong module's table)" +
                                std::string(HINT_XMOD_CALLABLE), c->loc.line, c->loc.col);
                        e.ty = intern(exp.ret);
                        return e.ty;
                    }
                }
                // F1 visibility (docs/spec/SPEC_AUDIT_2026-07-10.md F1): the
                // module IS registered (its alias is in the export table) but
                // no exported fn matches `c->name`. The callee is either a
                // module-private helper (`priv fn`) or does not exist; either
                // way it is NOT part of the module's public surface, so a cross-
                // module call to it is a compile error, not a deferred trap. The
                // deferred-trap path below is reserved for a module that has not
                // registered YET (may register later, §5 step 1/3).
                sema_err("cross-module call '" + c->module_alias + "::" + c->name +
                    "' targets a function that is not exported by module '" +
                    c->module_alias + "' (it is private or undefined)",
                    c->loc.line, c->loc.col);
                // Type the call so downstream expr use doesn't cascade; args are
                // still checked standalone to surface any other errors.
                for (auto& a : c->args) check_expr(*a);
                e.ty = intern(type_i64());
                return e.ty;
            }
        }
        // unresolved: deferred trap. Default ret type to i64 so the call
        // is usable in i64 contexts (the most common cross-module return).
        e.ty = intern(type_i64());
        return e.ty;
    }
    namespace_resolved:
    // plan_GPU_SHADERS 3.3: in a cart with a shader, min, max, clamp and abs (renamed `__min` ... before sema, console_shader.cpp)
    // are the f32 or the whole-number native, by what their arguments are.
    if (c->name == "__min" || c->name == "__max" || c->name == "__clamp" || c->name == "__abs") {
        bool flt = false;
        for (auto& a : c->args) {
            const Type* at = check_expr(*a);
            if (at && at->is_float()) flt = true;
        }
        const std::string base = c->name.substr(2);
        c->name = flt ? (base == "abs" ? std::string("abs") : base + "_f32") : base + "_i64";
    }
    // resolve: native first, then script function
    auto nit = (c->root_qualified || bare_call_is_native(c->name, current_ns)) ? natives->find(c->name) : natives->end();
    auto sit = script_slots->find(c->name);
    // inside namespace M, a bare `f()` means M::f first, then the top-level f (a native keeps priority)
    if (nit == natives->end() && !current_ns.empty() && !c->root_qualified && c->module_alias.empty() &&
        c->name.find("::") == std::string::npos) {
        const std::string qualified = current_ns + "::" + c->name;
        auto qsit = script_slots->find(qualified);
        if (qsit != script_slots->end() && natives->find(qualified) == natives->end()) {
            if (sit != script_slots->end())
                sema_warn("inside namespace '" + current_ns + "', '" + c->name + "()' now means '" + qualified +
                    "()' (before, the top-level '" + c->name + "()' won); rename one of the two functions "
                    "to say which you want", c->loc.line, c->loc.col);
            c->name = qualified;
            sit = qsit;
        }
    }
    if (nit == natives->end() && sit == script_slots->end()) {
        // Tier 1 namespaces: if we're inside a namespace, try the qualified
        // name (CurrentNs::fn) before giving up.
        if (!current_ns.empty() && !c->root_qualified) {
            std::string qualified = current_ns + "::" + c->name;
            auto qsit = script_slots->find(qualified);
            auto qnit = natives->find(qualified);
            if (qsit != script_slots->end() || qnit != natives->end()) {
                c->name = qualified;
                sit = qsit;
                nit = qnit;
                // fall through to the normal resolution below with the qualified name
                goto resolved_qualified;
            }
        }
        // v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §4.3): `name(args)` where `name`
        // is neither a native nor a script fn — but it might be a LOCAL
        // VARIABLE of fn-handle type (the `let h = &fn; h(args);` case, which
        // parses identically to a named call). Promote it to an indirect call:
        // move an Ident referring to the var into indirect_target + recurse.
        // This closes the parse-time ambiguity (the parser can't know if `h`
        // is a fn name or a fn-typed var; sema resolves it here).
        const Var* v = c->root_qualified ? nullptr : lookup_local_var(c->name);
        if (v && v->from_outer_frame) {   // F18 backstop (see Var::from_outer_frame)
            sema_err("lambda body calls '" + c->name + "' from an enclosing frame without "
                "capturing it", c->loc.line, c->loc.col);
            for (auto& a : c->args) check_expr(*a);
            e.ty = intern(type_i64()); return e.ty;
        }
        // #20 lambda call: `f(args)` where f is a lambda-typed local. A
        // lambda value is {slot, env_ptr}; the call prepends env_ptr as the
        // hidden first arg + dispatches via the slot. Checked here (before
        // the fn-handle path) because a lambda type is is_lambda, NOT
        // is_fn_handle — the two are distinct value shapes.
        if (v && v->ty && v->ty->is_lambda) {
            auto hid = std::make_unique<Ident>();
            hid->loc = c->loc; hid->name = c->name; hid->ty = v->ty;
            c->lambda_target = std::move(hid);
            c->is_lambda_call = true;
            // arity + arg type check against the lambda's recorded sig
            // (the declared params, NOT the hidden env param).
            size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
            if (nargs != v->ty->recorded_params.size()) {
                sema_err("lambda call has " + std::to_string(nargs) +
                    " arg(s) but the lambda takes " +
                    std::to_string(v->ty->recorded_params.size()),
                    c->loc.line, c->loc.col);
                e.ty = err_type(); return e.ty;
            }
            // RC44 (C5 for lambda calls): a lambda VALUE's body is not
            // resolved at this call site (the local may hold any lambda;
            // its body's retain facts are never computed), so - exactly
            // as for a fn-handle call - a stack-backed slice argument is
            // rejected: the body may store it to a global and it would
            // dangle once this frame returns (stack use-after-return).
            size_t i = 0;
            if (c->receiver) {
                const Type* want = v->ty->recorded_params[0].get();
                const Type* got = check_script_arg_value(c->receiver, want);
                if (!types_compatible(want, got))
                    sema_err("lambda receiver type mismatch (expected " + want->to_string() +
                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                        c->receiver->loc.line, c->receiver->loc.col);
                reject_local_view_slice_arg_unseen_body(*c, *c->receiver, "a lambda call", 0);
                ++i;
            }
            for (auto& a : c->args) {
                const Type* want = v->ty->recorded_params[i++].get();
                const Type* got = check_script_arg_value(a, want);
                if (!types_compatible(want, got))
                    sema_err("lambda argument type mismatch (expected " + want->to_string() +
                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                        a->loc.line, a->loc.col);
                reject_local_view_slice_arg_unseen_body(*c, *a, "a lambda call", i);
                reject_by_ref_lambda_escape(*a);
            }
            e.ty = intern(*v->ty->recorded_ret);
            c->name.clear();
            return e.ty;
        }
        if (v && v->ty && v->ty->is_fn_handle) {
            auto hid = std::make_unique<Ident>();
            hid->loc = c->loc; hid->name = c->name; hid->ty = v->ty;
            c->indirect_target = std::move(hid);
            c->is_indirect = true;
            c->name.clear();
            // re-run as an indirect call (the indirect path at the top of
            // the CallExpr case). Re-check this same CallExpr by recursing.
            const Type* tt = v->ty;
            if (tt->has_recorded_sig) {
                size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
                if (nargs != tt->recorded_params.size()) {
                    sema_err("function handle call has " + std::to_string(nargs) +
                        " arg(s) but the function takes " +
                        std::to_string(tt->recorded_params.size()),
                        c->loc.line, c->loc.col);
                    e.ty = err_type(); return e.ty;
                }
                size_t i = 0;
                if (c->receiver) {
                    const Type* want = tt->recorded_params[0].get();
                    const Type* got = check_script_arg_value(c->receiver, want);
                    if (!types_compatible(want, got))
                        sema_err("function handle receiver type mismatch (expected " + want->to_string() +
                            ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                            c->receiver->loc.line, c->receiver->loc.col);
                    // C5 (indirect / fn-handle call): callee body not visible.
                    reject_local_view_slice_arg_opaque_callee(*c, *c->receiver,
                        "a function handle call", 0);
                    ++i;
                }
                for (auto& a : c->args) {
                    const Type* want = tt->recorded_params[i++].get();
                    const Type* got = check_script_arg_value(a, want);
                    if (!types_compatible(want, got))
                        sema_err("function handle argument type mismatch (expected " + want->to_string() +
                            ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                            a->loc.line, a->loc.col);
                    // C5 (indirect / fn-handle call): callee body not visible.
                    reject_local_view_slice_arg_opaque_callee(*c, *a,
                        "a function handle call", i);
                }
                e.ty = intern(*tt->recorded_ret);
            } else {
                check_bare_fn_call_args(*c, "a bare `fn` handle");
                e.ty = intern(type_i64());
            }
            return e.ty;
        }
        // Callable struct field call: `obj.field(args)` where `obj` is a
        // struct or `*Struct` and `field` is a lambda/fn-handle field.
        if (c->receiver) {
            const Type* rty = check_expr(*c->receiver);
            const Type* sty = (rty && rty->is_gc_ref && rty->elem) ? rty->elem.get() : rty;
            const StructLayout* layout = is_registered_struct(sty) ? &structs->at(sty->struct_name) : nullptr;
            if (c->name == "len" && c->args.empty() && len_struct_callable && rty) {
                // GA-LANG-04: `x.len()` left for the type (see rewrite_len_slot).
                const bool lenable = ast_as<const StringLit*>(c->receiver.get()) ||
                    rty->is_slice || (rty->array_len > 0 && !rty->is_gc_ref);
                if (lenable && !layout) {
                    c->len_pending = true;
                    e.ty = intern(type_i64());
                    return e.ty;
                }
            }
            if (layout) {
                auto fit = layout->fields.find(c->name);
                if (fit != layout->fields.end() && fit->second.ty &&
                    (fit->second.ty->is_lambda || fit->second.ty->is_fn_handle)) {
                    const Type* fty = fit->second.ty;
                    auto fe = std::make_unique<FieldExpr>();
                    fe->loc = c->loc;
                    fe->base = std::move(c->receiver);
                    fe->field = c->name;
                    fe->ty = fty;
                    c->name.clear();
                    if (fty->is_lambda) {
                        c->lambda_target = std::move(fe);
                        c->is_lambda_call = true;
                        if (c->args.size() != fty->recorded_params.size()) {
                            sema_err("lambda call has " + std::to_string(c->args.size()) +
                                " arg(s) but the lambda takes " +
                                std::to_string(fty->recorded_params.size()),
                                c->loc.line, c->loc.col);
                            e.ty = err_type(); return e.ty;
                        }
                        for (size_t i = 0; i < c->args.size(); ++i) {
                            const Type* want = fty->recorded_params[i].get();
                            const Type* got = check_script_arg_value(c->args[i], want);
                            if (!types_compatible(want, got))
                                sema_err("lambda argument type mismatch (expected " + want->to_string() +
                                    ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                                    c->args[i]->loc.line, c->args[i]->loc.col);
                            reject_local_view_slice_arg_unseen_body(*c, *c->args[i], "a lambda call", i + 1);
                            reject_by_ref_lambda_escape(*c->args[i]);
                        }
                        e.ty = intern(*fty->recorded_ret);
                        return e.ty;
                    } else {
                        c->indirect_target = std::move(fe);
                        c->is_indirect = true;
                        if (fty->has_recorded_sig) {
                            if (c->args.size() != fty->recorded_params.size()) {
                                sema_err("function handle call has " + std::to_string(c->args.size()) +
                                    " arg(s) but the function takes " +
                                    std::to_string(fty->recorded_params.size()),
                                    c->loc.line, c->loc.col);
                                e.ty = err_type(); return e.ty;
                            }
                            for (size_t i = 0; i < c->args.size(); ++i) {
                                const Type* want = fty->recorded_params[i].get();
                                const Type* got = check_script_arg_value(c->args[i], want);
                                if (!types_compatible(want, got))
                                    sema_err("function handle argument type mismatch (expected " + want->to_string() +
                                        ", got " + got->to_string() + ")" + mismatch_hint(want, got, nullptr),
                                        c->args[i]->loc.line, c->args[i]->loc.col);
                                reject_local_view_slice_arg_opaque_callee(*c, *c->args[i], "a function handle call", i + 1);
                            }
                            e.ty = intern(*fty->recorded_ret);
                        } else {
                            check_bare_fn_call_args(*c, "a bare `fn` handle");
                            e.ty = intern(type_i64());
                        }
                        return e.ty;
                    }
                }
            }
        }
        if (c->name == "len" && v && !len_callable_type(v->ty)) {
            sema_err("'len' here is the local variable 'len' (" + (v->ty ? v->ty->to_string() : "?") +
                "), which hides the builtin len(); write x.len", c->loc.line, c->loc.col);
            e.ty = intern(type_i64()); return e.ty;
        }
        static const std::unordered_set<std::string> path_words = {"len", "cap", "push", "insert", "pop", "remove", "remove_swap", "clear", "resize", "reserve", "keys", "values", "has", "get"};
        if (c->module_alias.empty() && path_words.count(c->name)) {   // `push(rows[f()].xs, v)`: the word is known, but its list cannot be named through a call
            const Expr* a1 = c->receiver ? c->receiver.get() : (c->args.empty() ? nullptr : c->args[0].get());
            bool call_in_index = false;
            for (const Expr* x = a1; x;) {
                if (auto* f = ast_as<const FieldExpr*>(x)) { x = f->base.get(); continue; }
                auto* ix = ast_as<const IndexExpr*>(x);
                if (!ix) break;
                AstVisitor av;
                av.ef = [&](const Expr& y) { if (ast_as<const CallExpr*>(&y)) call_in_index = true; };
                av.expr(*ix->index);
                x = ix->base.get();
            }
            if (call_in_index) {
                sema_err("'" + c->name + "' takes a list or a map by its name, and the index in '" + expr_chain_text(*a1) + "' calls a function: compute the index into a "
                         "local first (`let i = f(); " + c->name + "(rows[i].xs, ...);`)", c->loc.line, c->loc.col);
                e.ty = err_type(); return e.ty;
            }
        }
        {
            std::string unk = "unknown function '" + c->name + "'";
            if (c->module_alias.empty() && !c->receiver) {
                if (const Var* lv = lookup_local_var(c->name); lv && lv->ty)
                    unk += "; '" + c->name + "' is a variable of type " + lv->ty->to_string() + ", not a function";
                else unk += did_you_mean_fn(c->name);
            }
            if ((c->name == "len" || c->name == "cap" || c->name == "pop" || c->name == "push" ||
                 c->name == "insert" || c->name == "remove" || c->name == "remove_swap" || c->name == "clear") &&
                c->module_alias.empty()) {
                const Expr* a1 = c->receiver ? c->receiver.get() : (c->args.empty() ? nullptr : c->args[0].get());
                if (a1 && tc::is_pure_path(*a1) && !c->receiver) {
                    // `push(nope, 1)`: an undefined / ill-typed list path is the real error
                    const size_t e0 = errs.size();
                    check_expr(*c->args[0]);
                    if (errs.size() > e0) { e.ty = err_type(); return e.ty; }
                }
                if (a1 && !tc::is_pure_path(*a1) && tc_arg_is_list(*c))
                    unk += " (the bounded-list builtin needs a variable path such as `pool` or "
                           "`world.pools[k]` as its first argument)";
            }
            sema_err(unk, c->loc.line, c->loc.col);
        }
        e.ty = err_type(); return e.ty;
    }
    resolved_qualified:
    const Type* ret_ty;
    const std::vector<Type>* params;
    if (nit != natives->end()) {
        // permission gate (docs/spec/SAFETY_AND_SANDBOX.md Section 6): a native
        // requiring permission bits is only callable from a module compiled
        // with every required bit. Compile-time check (zero runtime cost).
        if (!has_required_perms(perms, nit->second.permission)) {
            sema_err("function '" + c->name + "' requires " +
                missing_perms_name(perms, nit->second.permission) + " permission",
                c->loc.line, c->loc.col);
        }
        if (first_native_code_call.empty() &&
            nit->second.permission == PERM_NATIVE_CODE &&
            (nit->first == "call_raw" || nit->first == "make_executable")) {
            first_native_code_call = nit->first;
        }
        c->is_native = true; c->native_fn = nit->second.fn_ptr;
        c->native_binding_name = nit->first;
        ret_ty = &nit->second.ret; params = &nit->second.params;
        if (ret_ty && ret_ty->array_len > 0 && !ret_ty->is_slice)
            sema_err("native function '" + c->name + "' returns a fixed array " + ret_ty->to_string() +
                " by value (the C ABI decays arrays to pointers); return a slice or write through a slice parameter",
                c->loc.line, c->loc.col);
        // arity + arg type check (method call: receiver is arg[0])
        size_t nargs = c->args.size() + (c->receiver ? 1 : 0);
        if (nargs != params->size()) {
            sema_err("function '" + c->name + "' expects " + std::to_string(params->size()) +
                " args, got " + std::to_string(nargs), c->loc.line, c->loc.col);
        } else {
            size_t off = 0;
            if (c->receiver) {
                const Type* want = &(*params)[0];
                const Type* got = check_value(c->receiver, want);
                if (!types_compatible(want, got))
                    sema_err("receiver of '" + c->name + "': expected " +
                        want->to_string() + ", got " + got->to_string() +
                        (c->name == "thread_spawn"
                             ? "; a thread worker must be fn(i64) -> i64; return 0 from a void "
                               "worker and pass extra state through a global"
                             : mismatch_hint(want, got, c->receiver.get())),
                        c->receiver->loc.line, c->receiver->loc.col);
                check_struct_arg_shape(*c->receiver, want);
                reject_fixed_array_native_arg(want, *c->receiver);
                reject_large_native_aggregate(want, c->receiver->loc);
                check_native_entry_shape(nit->first, 0, got, c->receiver->loc);   // RC52
                // C3 (slice-escape safety Stage 2): a `retains=true` native
                // may store a slice ptr past the call. A stack-backed slice
                // (ViewExpr over a fixed array, or an encrypted StringLit
                // temp) receiver would dangle once the backing frame dies.
                if (nit->second.retains && got && got->is_slice &&
                    is_local_array_view(*c->receiver))
                    sema_err("cannot pass a slice derived from a stack local to native '" +
                        c->name + "' (receiver); the native retains the pointer "
                        "past the call, so it would outlive the frame. "
                        "Materialize it to a `string` handle or a rodata/global-"
                        "backed slice first.",
                        c->receiver->loc.line, c->receiver->loc.col);
                if (nit->second.retains && got && got->is_lambda)
                    report_lambda_env_escape(*c->receiver,
                        "passed to retaining native '" + c->name + "'");
                else
                    reject_by_ref_lambda_escape(*c->receiver);
                off = 1;
            }
            for (size_t i = 0; i < c->args.size(); ++i) {
                const Type* want = &(*params)[off + i];
                const Type* got = check_value(c->args[i], want);
                // the list natives take the address of a place as `u8[]`; they check it themselves (list_store.cpp)
                const bool list_place_arg = i == 0 && got && got->is_slice &&
                                            (c->name.rfind("__ember_list_", 0) == 0 || c->name.rfind("__ember_map_", 0) == 0);
                if (!list_place_arg && !types_compatible(want, got))
                    sema_err(std::string(((c->name == "__gget_i" || c->name == "__gget_f") && i >= 1)   // the console's grid read: say it as the author wrote it
                                 ? std::string(i == 1 ? "the first" : "the second") + " index of a grid read `name[x, y]`: expected "
                                 : "arg " + std::to_string(i+1) + " of '" + (c->name.rfind("__before", 0) == 0 ? c->name.substr(2) : c->name) + "': expected ") +
                        want->to_string() + ", got " + got->to_string() +
                        (c->name == "thread_spawn" && off + i == 0
                             ? "; a thread worker must be fn(i64) -> i64; return 0 from a void "
                               "worker and pass extra state through a global"
                             : mismatch_hint(want, got, c->args[i].get())),
                        c->args[i]->loc.line, c->args[i]->loc.col);
                check_struct_arg_shape(*c->args[i], want);
                reject_fixed_array_native_arg(want, *c->args[i]);
                reject_large_native_aggregate(want, c->args[i]->loc);
                check_native_entry_shape(nit->first, off + i, got, c->args[i]->loc);   // RC52
                // C3 (slice-escape safety Stage 2): a `retains=true` native
                // may store a slice ptr past the call (the annotation surface
                // for a future retaining native). A stack-backed slice arg
                // would dangle once the backing frame dies — reject at the
                // call site. A copying native (retains=false, the default —
                // string_from_slice copies the bytes into a host-owned
                // std::string during the call) is allowed: the bytes are
                // copied out before the frame dies. No shipped native
                // retains, so this guard fires only for an explicitly
                // retains-tagged native.
                if (nit->second.retains && got && got->is_slice &&
                    is_local_array_view(*c->args[i]))
                    sema_err("cannot pass a slice derived from a stack local to native '" +
                        c->name + "' (arg " + std::to_string(i+1) + "); the native "
                        "retains the pointer past the call, so it would outlive "
                        "the frame. Materialize it to a `string` handle or a "
                        "rodata/global-backed slice first.",
                        c->args[i]->loc.line, c->args[i]->loc.col);
                if (nit->second.slice_written && got && got->is_slice && !const_view_source(*c->args[i]).empty())
                    // the host says this native writes its slice: const data and the key of a map walk cannot go there (a changed key
                    // would stay in the map under its old hash)
                    sema_err("'" + c->name + "' writes through parameter " + std::to_string(i + 1) + "; '" + const_view_source(*c->args[i]) +
                        "' is const (copy it into a buffer of your own first)", c->args[i]->loc.line, c->args[i]->loc.col);
                else if (!nit->second.slice_readonly)   // a native that never writes its slices (the list and map natives) is no write
                    check_const_view_arg(*c->args[i], "'" + c->name + "'", i + 1, nullptr);   // GA-SAFE-01b
                if (nit->second.retains && got && got->is_lambda)
                    report_lambda_env_escape(*c->args[i],
                        "passed to retaining native '" + c->name + "'");
                else
                    reject_by_ref_lambda_escape(*c->args[i]);
            }
            // Compile-time assertion folding (efficiency ask, part 2):
            // when BOTH arguments to an assert_eq_* call are compile-time
            // constants, resolve the comparison NOW instead of leaving a
            // real runtime call+trap for something that can never
            // meaningfully fail differently at runtime. A passing
            // constant assertion costs nothing at all once elided
            // (codegen's CallExpr case skips emission entirely when
            // c->elided - see codegen.cpp); a failing one is caught here,
            // immediately, as a normal compile error instead of only
            // surfacing whenever that code path happens to execute.
            //
            // Left completely untouched when either argument is NOT a
            // constant (the overwhelmingly common case - asserting on a
            // computed/runtime value): a real native call is emitted,
            // exactly as today, still gracefully caught by the crash
            // guard if it ever traps.
            if (!c->receiver && c->args.size() == 2) {
                if (c->name == "assert_eq_i64") {
                    int64_t a, b;
                    if (try_eval_const_i64(*c->args[0], a, checked_arith_) && try_eval_const_i64(*c->args[1], b, checked_arith_)) {
                        if (a == b) c->elided = true;
                        else sema_err("assert_eq_i64(" + std::to_string(a) + ", " + std::to_string(b) +
                                 ") fails at compile time (constant operands do not compare equal)",
                                 c->loc.line, c->loc.col);
                    }
                } else if (c->name == "assert_eq_f32") {
                    float a, b;
                    if (try_eval_const_f32(*c->args[0], a) && try_eval_const_f32(*c->args[1], b)) {
                        if (a == b) c->elided = true;
                        else sema_err("assert_eq_f32(" + std::to_string(a) + ", " + std::to_string(b) +
                                 ") fails at compile time (constant operands do not compare equal)",
                                 c->loc.line, c->loc.col);
                    }
                } else if (c->name == "assert_eq_bool") {
                    bool a, b;
                    if (try_eval_const_bool(*c->args[0], a, checked_arith_) && try_eval_const_bool(*c->args[1], b, checked_arith_)) {
                        if (a == b) c->elided = true;
                        else sema_err(std::string("assert_eq_bool(") + (a?"true":"false") + ", " + (b?"true":"false") +
                                 ") fails at compile time (constant operands do not compare equal)",
                                 c->loc.line, c->loc.col);
                    }
                } else if (c->name == "assert_eq_str") {
                    auto* sa = ast_as<StringLit*>(c->args[0].get());
                    auto* sb = ast_as<StringLit*>(c->args[1].get());
                    if (sa && sb) {
                        if (sa->s == sb->s) c->elided = true;
                        else sema_err("assert_eq_str(\"" + sa->s + "\", \"" + sb->s +
                                 "\") fails at compile time (constant operands do not compare equal)",
                                 c->loc.line, c->loc.col);
                    }
                }
            }
        }
    } else {
        c->is_native = false; c->script_slot = sit->second;
        // TS7 / F89: the call is type-checked against the FuncDecl whose
        // qualified key is c->name (script_sigs uses the same key), so
        // the dispatch slot must come from that SAME FuncDecl - not from
        // the host's name map, which a legacy host keys by bare name
        // (`foo` and `Ns::foo` collide, last wins: a call type-checked as
        // `foo` dispatched into `Ns::foo`'s body). A name the host map
        // knows but this module does not declare is an error, never an
        // unchecked void-typed call.
        const FuncDecl* tf = ce_find_fn(c->name);
        if (tf && !tf->is_lambda && !script_sigs.count(c->name)) tf = nullptr;
        if (!tf) {
            sema_err("'" + c->name + "' has a dispatch slot in the host's slot map but no "
                "function declaration of that name in this module; declare it, or build the slot "
                "map for this module with assign_script_slots", c->loc.line, c->loc.col);
            for (auto& a : c->args) check_expr(*a);
            e.ty = intern(type_i64());
            return e.ty;
        }
        if (tf->slot >= 0) c->script_slot = tf->slot;
        // K1: a synthetic lambda body (`__lambda_N`) takes a hidden env
        // pointer as its first argument; calling it by name would let the
        // script pass any address as the env (arbitrary read/write
        // through its captures). Only the lambda value may call it.
        if (tf->is_lambda) {
            sema_err("'" + c->name + "' names a compiler-generated lambda body and cannot be "
                "called directly", c->loc.line, c->loc.col);
            for (auto& a : c->args) check_expr(*a);
            e.ty = intern(type_i64());
            return e.ty;
        }
        auto ssi = script_sigs.find(c->name);
        if (ssi != script_sigs.end()) {
            ret_ty = ssi->second.ret;
            size_t total = ssi->second.params.size();
            size_t required = ssi->second.required_count;
            // arity (now a range, to allow trailing defaulted args) + arg type check
            if (c->args.size() < required || c->args.size() > total) {
                sema_err("function '" + c->name + "' expects " +
                    (required == total ? std::to_string(total)
                                        : std::to_string(required) + "-" + std::to_string(total)) +
                    " args, got " + std::to_string(c->args.size()), c->loc.line, c->loc.col);
            } else {
                // splice synthesized literals for missing trailing args
                // directly onto c->args (the real, owned vector on the
                // CallExpr node) BEFORE the check loop below, so codegen
                // - which walks c->args directly, after all of sema has
                // run - sees the filled-in arguments too, indistinguishable
                // from explicit ones.
                for (size_t i = c->args.size(); i < total; ++i) {
                    const DefaultValue& dv = *ssi->second.defaults[i];
                    ExprPtr synth;
                    switch (dv.kind) {
                    case DefaultValue::Kind::Int: {
                        auto lit = std::make_unique<IntLit>(); lit->loc = c->loc; lit->v = dv.i;
                        synth = std::move(lit); break;
                    }
                    case DefaultValue::Kind::Float: {
                        auto lit = std::make_unique<FloatLit>(); lit->loc = c->loc; lit->v = dv.f; lit->is_f32 = dv.f_is_f32;
                        synth = std::move(lit); break;
                    }
                    case DefaultValue::Kind::Bool: {
                        auto lit = std::make_unique<BoolLit>(); lit->loc = c->loc; lit->v = dv.b;
                        synth = std::move(lit); break;
                    }
                    case DefaultValue::Kind::String: {
                        auto lit = std::make_unique<StringLit>(); lit->loc = c->loc; lit->s = dv.s;
                        synth = std::move(lit); break;
                    }
                    default: break; // Kind::None here would be a signature-validation bug
                    }
                    c->args.push_back(std::move(synth));
                }
                for (size_t i = 0; i < c->args.size(); ++i) {
                    const Type* want = ssi->second.params[i];
                    const Type* got = check_script_arg_value(c->args[i], want);
                    if (want && want->list_ref && tc_is_glist(got) && want->elem &&
                        got->struct_name + "$c" == want->elem->struct_name) {
                        // GA-LANG-14 phase 2: a list passed to `l: T[..]` is passed by reference: the callee gets its place
                        if (!tc::is_pure_path(*c->args[i])) {
                            sema_err("pass the list itself, by name (`trail`, `world.walls`), to '" + c->name + "'",
                                c->args[i]->loc.line, c->args[i]->loc.col);
                            got = want;   // said: no second message about the type
                        } else {
                            const Loc al = c->args[i]->loc;
                            c->args[i] = tc_glist_place(std::move(c->args[i]), got, al);
                            got = c->args[i]->ty;
                        }
                    }
                    if (!types_compatible(want, got))
                        sema_err((c->name.compare(0, 14, "ember_arr_get_") == 0   // the console's zero-outside read of a game array in shader code: the author wrote `name[i]`
                                      ? "the index of `" + c->name.substr(14) + "[...]`"
                                      : "arg " + std::to_string(i+1) + " of '" + c->name + "'") +
                            ": expected " + want->to_string() + ", got " + got->to_string() +
                            (want->list_ref ? (tc_is_list(got) ? std::string() :
                                got->is_slice ? "; pass the list itself, not a view of it (a view cannot grow)" : std::string())
                                            : (want->is_slice && tc_is_list(got)) ? "; pass a view of the list: `" + expr_chain_text(*c->args[i]) + "[..]`"
                                            : std::string()) +
                            mismatch_hint(want, got, c->args[i].get()),
                            c->args[i]->loc.line, c->args[i]->loc.col);
                    check_struct_arg_shape(*c->args[i], want);
                    // C5 retain guard (slice-escape safety Stage 2): this
                    // param is in the callee's retained_params set — the
                    // callee stores it (or a value derived from it) to a
                    // GLOBAL inside its body, so the slice ptr escapes the
                    // frame via the callee's global store (invisible to the
                    // caller's own C1/C2 guards, since the param is not
                    // localview from the callee's perspective). Reject a
                    // stack-backed slice arg at the call site. A BORROWED
                    // param (returned, not stored) is NOT rejected here —
                    // instead is_local_array_view() tags the call result
                    // localview and the caller's own escape guards catch
                    // the escape at the actual escape point (this is what
                    // keeps return_slice_defer working).
                    if (ssi->second.retained_params.count(i) && got && got->is_slice &&
                        is_local_view_value(got, *c->args[i]) && is_map_view(*c->args[i]))
                        sema_err("cannot pass a key or a text of a map to '" + c->name + "' (arg " + std::to_string(i+1) +
                            "); the callee retains the pointer (stores it to a global)" + MAP_VIEW_WHY,
                            c->args[i]->loc.line, c->args[i]->loc.col);
                    else
                    if (ssi->second.retained_params.count(i) &&
                        is_local_view_value(got, *c->args[i]))
                        sema_err("cannot pass a slice derived from a stack local to '" +
                            c->name + "' (arg " + std::to_string(i+1) + "); the callee "
                            "retains the pointer (stores it to a global), so it would "
                            "outlive the frame. Materialize it to a `string` handle or "
                            "a rodata/global-backed slice first.",
                            c->args[i]->loc.line, c->args[i]->loc.col);
                    check_const_view_arg(*c->args[i], "'" + c->name + "'", i + 1, &ssi->second);   // GA-SAFE-01b
                    reject_by_ref_lambda_escape(*c->args[i]);
                }
            }
            params = nullptr;
        } else {
            ret_ty = intern(type_void()); params = nullptr;
        }
    }
    // A struct-returning call is allowed as a `let x: T = f(...);`
    // initializer, a `return f(...);` value (see check_expr's
    // allow_struct_ret_call doc comment), OR - when `expected` is a
    // registered struct of the SAME type - as a struct-by-value call
    // argument (e.g. `v3_dot(v3_up(), v3_up())`). The arg-slot case is
    // gated here by the matching `expected` type so a struct-returning
    // call used as a bare discarded statement (expected == nullptr) or as
    // the base of a field access (expected == nullptr) is still rejected;
    // a struct-returning call of a MISMATCHED struct used as an arg is
    // rejected by types_compatible above (it never reaches here with a
    // matching expected). Codegen materializes the arg case into a
    // compiler-hidden temp frame slot (CG::eval's CallExpr struct-arg
    // stash), reusing the existing hidden-pointer / arg-copy machinery.
    if (is_by_value_aggregate(ret_ty) && !allow_struct_ret_call &&
        !(expected && is_by_value_aggregate(expected) && ret_ty->same(*expected))) {
        const std::string tname = (ret_ty->array_len > 0 && !ret_ty->is_slice)
            ? ("fixed array " + ret_ty->to_string())
            : ("struct '" + ret_ty->struct_name + "'");
        const std::string tshort = (ret_ty->array_len > 0 && !ret_ty->is_slice)
            ? ret_ty->to_string()
            : ret_ty->struct_name;
        sema_err("a call returning " + tname + " is only allowed as a "
            "`let x: " + tshort + " = " + c->name + "(...);` initializer, a "
            "`return " + c->name + "(...);` value, or a by-value argument of "
            "type '" + tshort + "'", c->loc.line, c->loc.col);
    }
    e.ty = ret_ty; return ret_ty;
}

// The text for a condition that is not a bool; `=` where `==` was meant is named. An `x = true` is a bool and passes, but it is never what
// was meant either: a warning.
std::string Checker::condition_text(const Expr& cond, const char* what) {
    auto* a = ast_as<const AssignExpr*>(&cond);
    if (a && !a->compound) {
        const std::string t = expr_chain_text(*a->target);
        return std::string("`=` sets a variable and `==` compares: ") + (t.empty() ? std::string("write `==` in this ") : "write `" + t + " == ...` in this ") + what + " condition";
    }
    return std::string(what) + " condition must be bool";
}
void Checker::warn_set_in_condition(const Expr& cond, const char* what) {
    auto* a = ast_as<const AssignExpr*>(&cond);
    if (a && !a->compound && a->value && ast_as<const BoolLit*>(a->value.get()))
        sema_warn(std::string("this ") + what + " condition sets a variable with `=`, so it is always the same: write `==` to compare", cond.loc.line, cond.loc.col);
}

const Type* Checker::check_bin_expr(Expr& e, BinExpr* b, const Type* expected) {
    if (b->is_overload && b->overload->name == "__ember_text_cmp") {   // made below from `a < b` of two texts; met again when an expression is checked twice
        check_expr(*b->lhs); check_expr(*b->rhs);
        e.ty = &type_i64(); return e.ty;
    }
    // Left-spine pre-check (stack-overflow hardening): a flat chain
    // `a + b + c + ...` (or an f-string, which desugars to one) is a
    // left-leaning BinExpr spine, and checking it by plain recursion costs
    // one check_expr frame (several KB in Release builds) per term. For a
    // long spine, check the spine's BinExpr nodes bottom-up in a loop
    // instead, caching each result so the parent's `check_expr(*b->lhs)`
    // below is a lookup. Each node is still checked exactly once, with the
    // same arguments (lhs is always checked with no expected type) and in
    // the same left-to-right order as the recursive walk.
    const Type* lt = nullptr;
    auto cached = prechecked_lhs.find(b->lhs.get());
    if (cached != prechecked_lhs.end()) {
        lt = cached->second;
        prechecked_lhs.erase(cached);
    } else {
        std::vector<BinExpr*> spine;
        for (auto* x = ast_as<BinExpr*>(b->lhs.get()); x; x = ast_as<BinExpr*>(x->lhs.get())) {
            if (prechecked_lhs.count(x)) break;
            spine.push_back(x);
        }
        if (spine.size() > 32) {
            for (size_t k = spine.size(); k-- > 0;) {
                const Type* t = check_expr(*spine[k]);
                prechecked_lhs[spine[k]] = t;
            }
            cached = prechecked_lhs.find(b->lhs.get());
            lt = cached->second;
            prechecked_lhs.erase(cached);
        } else {
            // a literal lhs is re-checked with the rhs type below, which is
            // where a wide (u64-only) literal gets its type
            const bool lit_lhs = ast_as<IntLit*>(b->lhs.get()) != nullptr;
            const bool saved = defer_wide_check;
            if (lit_lhs) defer_wide_check = true;
            // a float literal expression takes the wanted float type (`let f: f32 = 0.5 * 0.5`)
            lt = check_expr(*b->lhs, expected && expected->is_float() ? expected : nullptr);
            defer_wide_check = saved;
        }
    }
    const bool is_shift_op = (b->op == BinExpr::Op::Shl || b->op == BinExpr::Op::Shr);
    if (!is_shift_op) fold_narrow_const(b->rhs, lt, true);   // GA-LANG-06: `a > -1`, `a + 6 * 7`
    const Type* rt = check_expr(*b->rhs, lt); // give rhs a chance to adapt to lhs
    if (!is_shift_op) { bool op = false; if (is_untyped_int_const_tree(*b->lhs, op)) fold_narrow_const(b->lhs, rt, true); }
    // re-check a literal lhs with rhs's type so `200.0f * s` (s:f32) adapts lhs to f32,
    // and `500 + u64var` adapts lhs int literal to u64 (docs/spec/TYPE_SYSTEM.md Section 6 literal adaptation).
    // StringLit is included here too so `"prefix: " + report` (literal on
    // the left) adapts the same way `report + "\n"` already does via the
    // rhs-gets-lhs's-type path above - without this, string
    // concatenation would silently only work in one operand order, which
    // is surprising since `+` reads as commutative for strings.
    if (ast_as<IntLit*>(b->lhs.get()) || ast_as<FloatLit*>(b->lhs.get()) || ast_as<StringLit*>(b->lhs.get())) {
        lt = check_expr(*b->lhs, rt);
    } else if (is_text(rt) && !is_text(lt) && is_literal_text(*b->lhs)) {   // `(c ? "x" : "y") < name`
        lt = retype_text(*b->lhs, rt);
    }
    // comparison/logical produce bool; arithmetic require same numeric type
    bool is_cmp = (b->op==BinExpr::Op::Eq||b->op==BinExpr::Op::Neq||b->op==BinExpr::Op::Lt||
                   b->op==BinExpr::Op::Le||b->op==BinExpr::Op::Gt||b->op==BinExpr::Op::Ge);
    bool is_logical = (b->op==BinExpr::Op::LAnd||b->op==BinExpr::Op::LOr);
    if (is_err_ty(lt) || is_err_ty(rt)) {   // an operand already failed: stay quiet (GA-DIAG-03)
        if (is_cmp || is_logical) { e.ty = &type_bool(); return e.ty; }
        e.ty = is_err_ty(lt) ? lt : rt; return e.ty;
    }
    if (is_logical) {
        if (!lt->is_bool() || !rt->is_bool())
            sema_err("logical operator requires bool operands", b->loc.line, b->loc.col);
        e.ty = &type_bool(); return e.ty;
    }
    // operator-overload dispatch (docs/spec/TYPE_SYSTEM.md section 7): if both operands
    // are a registered type with an overload for this op, stamp the BinExpr
    // as a native call (codegen emits call instead of inline arithmetic).
    // Checked BEFORE the is_cmp default-handling below - a handle type
    // (e.g. vec3, string) that registers an Eq/Neq overload must dispatch
    // to it instead of falling through to a raw handle-value compare
    // (two structurally-equal-but-distinct handles would wrongly compare
    // unequal otherwise).
    if (overloads && lt && rt && lt->same(*rt)) {
        // try lhs's type name (both same per the check above)
        // the type is either a struct name or a registered "handle" type
        std::string tname = lt->struct_name;
        if (!tname.empty()) {
            const OpOverload* oo = overloads->find(tname, int(b->op));
            if (oo) {
                b->is_overload = true;
                b->overload = std::make_unique<BinExpr::Overload>();
                b->overload->fn = oo->fn_ptr;
                b->overload->name = oo->fn_name;
                b->overload->ret = oo->ret;
                b->overload->params = oo->params;
                e.ty = intern(oo->ret);
                return e.ty;
            }
            // Security audit F128: handle types (string, vec*, quat,
            // mat4) register only an Eq overload, so `a != b` fell
            // through to a raw handle-id compare: `a == "abc"` and
            // `a != "abc"` could BOTH be true (fail-open script logic).
            // Desugar `a != b` IN PLACE to `(a == b) == false` using the
            // Eq overload - only ordinary bool-compare lowering is
            // needed, so every backend (and the .em IR) handles it.
            if (b->op == BinExpr::Op::Neq) {
                const OpOverload* eq = overloads->find(tname, int(BinExpr::Op::Eq));
                if (eq && eq->ret.is_bool()) {
                    auto inner = std::make_unique<BinExpr>();
                    inner->loc = b->loc;
                    inner->op = BinExpr::Op::Eq;
                    inner->lhs = std::move(b->lhs);
                    inner->rhs = std::move(b->rhs);
                    inner->is_overload = true;
                    inner->overload = std::make_unique<BinExpr::Overload>();
                    inner->overload->fn = eq->fn_ptr;
                    inner->overload->name = eq->fn_name;
                    inner->overload->ret = eq->ret;
                    inner->overload->params = eq->params;
                    inner->ty = &type_bool();
                    auto fl = std::make_unique<BoolLit>();
                    fl->loc = b->loc;
                    fl->v = false;
                    fl->ty = &type_bool();
                    b->op = BinExpr::Op::Eq;
                    b->lhs = std::move(inner);
                    b->rhs = std::move(fl);
                    e.ty = &type_bool();
                    return e.ty;
                }
            }
        }
    }
    // F128: an ORDERING comparison on an opaque handle type has no meaning (it compares handle ids); without an overload it is a compile error
    // (TYPE_SYSTEM.md section 7), also in a host that offers no overloads at all.
    if (lt && rt && lt->same(*rt) && !lt->struct_name.empty() && lt->prim != Prim::Void && !lt->is_fn_handle && !lt->is_slice && !lt->is_gc_ref &&
        (b->op == BinExpr::Op::Lt || b->op == BinExpr::Op::Le || b->op == BinExpr::Op::Gt || b->op == BinExpr::Op::Ge)) {
        sema_err("no operator overload for '" + lt->to_string() + "' ordering comparison "
            "(handle values are not ordered)", b->loc.line, b->loc.col);
        e.ty = &type_bool();
        return e.ty;
    }
    if (is_cmp && is_text(lt) && is_text(rt)) {
        // two texts (u8[]) compare by their letters, not by their addresses
        const bool order = b->op != BinExpr::Op::Eq && b->op != BinExpr::Op::Neq;
        auto nit = natives ? natives->find(order ? "__ember_text_cmp" : "__ember_text_eq") : decltype(natives->end()){};
        if (!natives || nit == natives->end()) {
            sema_err("two texts (u8[]) cannot be compared here (this host does not offer it); compare their bytes in a loop",
                b->loc.line, b->loc.col);
            e.ty = &type_bool(); return e.ty;
        }
        if (order) {   // a < b is text_cmp(a, b) < 0: the two sides are worked out once, left before right
            auto inner = std::make_unique<BinExpr>();
            inner->loc = b->loc;
            inner->op = BinExpr::Op::Sub;   // "a - b": below 0, 0 or above 0
            inner->lhs = std::move(b->lhs);
            inner->rhs = std::move(b->rhs);
            inner->is_overload = true;
            inner->overload = std::make_unique<BinExpr::Overload>();
            inner->overload->fn = nit->second.fn_ptr;
            inner->overload->name = nit->first;
            inner->overload->ret = type_i64();
            inner->overload->params = nit->second.params;
            inner->ty = &type_i64();
            auto zero = std::make_unique<IntLit>();
            zero->loc = b->loc; zero->v = 0; zero->computed = true; zero->ty = &type_i64();
            b->lhs = std::move(inner);
            b->rhs = std::move(zero);
            e.ty = &type_bool();
            return e.ty;
        }
        auto set_eq = [&](BinExpr& x) {
            x.is_overload = true;
            x.overload = std::make_unique<BinExpr::Overload>();
            x.overload->fn = nit->second.fn_ptr;
            x.overload->name = nit->first;
            x.overload->ret = type_bool();
            x.overload->params = nit->second.params;
            x.ty = &type_bool();
        };
        if (b->op == BinExpr::Op::Eq) { set_eq(*b); return b->ty; }
        auto inner = std::make_unique<BinExpr>();   // a != b is (a == b) == false, as for every overloaded type
        inner->loc = b->loc;
        inner->op = BinExpr::Op::Eq;
        inner->lhs = std::move(b->lhs);
        inner->rhs = std::move(b->rhs);
        set_eq(*inner);
        auto fl = std::make_unique<BoolLit>();
        fl->loc = b->loc; fl->v = false; fl->ty = &type_bool();
        b->op = BinExpr::Op::Eq;
        b->lhs = std::move(inner);
        b->rhs = std::move(fl);
        e.ty = &type_bool();
        return e.ty;
    }
    if (is_cmp) {
        // RC22: by-value struct / fixed-array operands have no comparison
        // lowering (no backend compares aggregates; lowering fails
        // closed). Operator overloads were dispatched above, so only the
        // overload-free aggregate case reaches here.
        auto is_by_value_aggregate = [&](const Type* t) {
            return t && ((t->array_len > 0 && !t->is_slice) || is_registered_struct(t));
        };
        if (tc::is_growable(lt) || tc::is_growable(rt) || (lt && lt->list_ref) || (rt && rt->list_ref)) {
            sema_err("lists and maps cannot be compared as a whole (got " + (lt ? lt->to_string() : std::string("?")) + " and " +
                (rt ? rt->to_string() : std::string("?")) + "); compare len(...) and then the elements", b->loc.line, b->loc.col);
            e.ty = &type_bool(); return e.ty;
        }
        if (lt && rt && ((lt->is_slice && rt->is_slice) || (lt->is_lambda && rt->is_lambda))) {
            // two texts were dealt with above. What is left would compare where the two lie in memory (and never how long they are)
            sema_err(lt->is_slice
                ? "two views (" + lt->to_string() + " and " + rt->to_string() + ") cannot be compared as a whole: it would compare where they lie in memory, "
                  "not what they hold; compare the lengths, `len(a) == len(b)`, and then the elements in a loop, `a[i] == b[i]`"
                : std::string("two lambdas cannot be compared: each holds its own captured values; keep a number or an enum beside each that says which one it is, "
                              "and compare that (two function handles, `&f` and `&g`, can be compared)"),
                b->loc.line, b->loc.col);
            e.ty = &type_bool(); return e.ty;
        }
        if (is_by_value_aggregate(lt) || is_by_value_aggregate(rt)) {
            sema_err("cannot compare by-value struct / fixed-array values (got " +
                (lt ? lt->to_string() : std::string("?")) + " and " +
                (rt ? rt->to_string() : std::string("?")) +
                "); compare their fields / elements instead", b->loc.line, b->loc.col);
            e.ty = &type_bool(); return e.ty;
        }
        // Tier 1 typed enums (§6.3): a typed-enum value may be compared
        // to a plain integer (the enum widens to its backing int for the
        // comparison) — `if (c != 2)` where c: Color, or `Color::Red == 0`.
        // Codegen normalizes both sides to 64-bit in rax/rcx, so a
        // mixed-width compare is value-correct; the condition code's
        // signedness follows the lhs (an unsigned-backed enum selects the
        // unsigned setcc). Two DIFFERENT typed enums (Color vs Hue) stay
        // rejected (neither is a plain int), matching the rule that an
        // enum's variants only compare within their own enum.
        // fn-handle equality is a plain slot-id compare: accept a bare
        // `fn` on either side (types_compatible is directional).
        bool cmp_ok = types_compatible(lt, rt) ||
                      (lt && rt && lt->is_fn_handle && rt->is_fn_handle &&
                       types_compatible(rt, lt));
        if (lt && rt && lt->is_gc_ref && rt->is_gc_ref) {
            const bool eq_or_neq = (b->op == BinExpr::Op::Eq || b->op == BinExpr::Op::Neq);
            if (!eq_or_neq) {
                sema_err("GC heap pointers support only '==' and '!=' comparisons", b->loc.line, b->loc.col);
                e.ty = &type_bool(); return e.ty;
            }
            cmp_ok = types_compatible(lt, rt) || types_compatible(rt, lt);
            if (cmp_ok) {
                if (!lt->elem && rt->elem) b->lhs->ty = rt;
                else if (!rt->elem && lt->elem) b->rhs->ty = lt;
            }
        }
        if (!cmp_ok && lt && rt) {
            if ((!lt->enum_name.empty() && lt->struct_name.empty() && is_plain_integer(rt)) ||
                (!rt->enum_name.empty() && rt->struct_name.empty() && is_plain_integer(lt)))
                cmp_ok = true;
        }
        if (!cmp_ok)
            sema_err("comparison requires same-type operands (got " + lt->to_string() + " and " + rt->to_string() + ")" + operands_hint(lt, rt, *b),
                b->loc.line, b->loc.col);
        e.ty = &type_bool(); return e.ty;
    }
    // arithmetic/bitwise: require same numeric type (literal adaptation already applied)
    // EXCEPTION (docs/spec/TYPE_SYSTEM.md Section 7): shift rhs may be any unsigned integer type
    bool is_shift = (b->op==BinExpr::Op::Shl || b->op==BinExpr::Op::Shr);
    if (is_shift) {
        if (!is_num_int(lt) || !is_num_int(rt))
            sema_err("shift requires integer operands (got " + lt->to_string() + " and " + rt->to_string() + ")",
                b->loc.line, b->loc.col);
        // A compile-time-negative shift count is undefined behavior (in C
        // it's UB; here codegen masks with `& 63` so `x << -1` currently
        // silently yields a surprising value instead of erroring). A
        // negative amount is almost always a typo or logic bug, so hard-
        // fail at sema when the rhs folds to a negative constant. A
        // runtime (non-constant) negative count still reaches codegen's
        // mask and is left as-is (no cheap compile-time proof of sign).
        int64_t shift_amt;
        if (try_eval_const_i64(*b->rhs, shift_amt, checked_arith_) && shift_amt < 0) {
            sema_err("shift amount cannot be negative (got " + std::to_string(shift_amt) +
                "); shifting by a negative count is undefined behavior",
                b->rhs->loc.line, b->rhs->loc.col);
        }
        // GA-DIAG-05: a constant count of the operand's width or more is a mistake (the spec's
        // count-mod-64 rule would give 0 / sign fill for i32 and the wrong bit for i64 `1 << 64`)
        if (is_num_int(lt) && lt->enum_name.empty() && try_eval_const_i64(*b->rhs, shift_amt, checked_arith_) &&
            shift_amt >= int_bits(lt)) {
            sema_err("shift count " + std::to_string(shift_amt) + " is not below the width of " + lt->to_string() +
                " (" + std::to_string(int_bits(lt)) + " bits): use a count from 0 to " + std::to_string(int_bits(lt) - 1) +
                (int_bits(lt) < 64 ? ", or convert the value to a wider type first" : ""),
                b->rhs->loc.line, b->rhs->loc.col);
            e.ty = err_type();   // quiet afterwards
            return e.ty;
        }
        e.ty = lt; return e.ty;
    }
    if (!lt->same(*rt)) {
        sema_err("operator requires same-type operands (got " + lt->to_string() + " and " + rt->to_string() + ")" + operands_hint(lt, rt, *b),
            b->loc.line, b->loc.col);
        e.ty = lt; return e.ty;
    }
    // Bitwise binary ops (& | ^) are integer-only (docs/spec/TYPE_SYSTEM.md
    // Section 7: "Bitwise only defined on integer types"). The unary form
    // (~) already rejects floats (sema_invalid_bitnot_non_int); the binary
    // forms must too — without this, `1.0f & 2.0f` would silently compile
    // and codegen would emit an integer `and` over the float bit patterns
    // in rax, a value-wrong no-trap miscompile. Arithmetic (+ - * / %)
    // remains valid on floats (the is_float() branch below).
    bool is_bitwise = (b->op==BinExpr::Op::And || b->op==BinExpr::Op::Or || b->op==BinExpr::Op::Xor);
    if (is_bitwise && !is_num_int(lt)) {
        sema_err("bitwise operator requires integer operands (got " + lt->to_string() + " and " + rt->to_string() + ")",
            b->loc.line, b->loc.col);
    }
    if (!is_num_int(lt) && !lt->is_float()) {
        sema_err("operator requires numeric operands", b->loc.line, b->loc.col);
    }
    e.ty = lt; return e.ty;
}

const Type* Checker::check_cast_expr(Expr& e, CastExpr* c) {
    // `18446744073709551615 as u64`: the cast names the type of a wide literal
    // `x as E`: a typed enum named in the cast is resolved like one in a type position.
    if (c->to && c->to->prim == Prim::Void && !c->to->struct_name.empty() && c->to->array_len == 0 && !c->to->is_slice) {
        if (payload_enum_names.count(c->to->struct_name)) {
            c->to->enum_name = c->to->struct_name;
        } else {
            auto teit = typed_enum_backing.find(c->to->struct_name);
            if (teit != typed_enum_backing.end()) {
                c->to->prim = teit->second; c->to->enum_name = c->to->struct_name; c->to->struct_name.clear();
            }
        }
    }
    const Type* to = intern(*c->to);
    const auto* wide_op = ast_as<const IntLit*>(c->operand.get());
    const Type* from = check_expr(*c->operand, wide_op && wide_op->wide && to->prim == Prim::U64 && to->struct_name.empty() ? to : nullptr);
    if (is_payload_enum_type(from) || is_payload_enum_type(to)) {
        sema_err("cannot cast payload enum type (from '" + (from ? from->to_string() : std::string("?")) +
            "' to '" + to->to_string() + "')", c->loc.line, c->loc.col);
        e.ty = err_type(); return e.ty;
    }
    // Explicit v1 cast matrix.  No representation reinterpretation is
    // permitted: slices, aggregates, opaque handles, bool, and function
    // handles can only take a same-type no-op cast.
    if (is_err_ty(from)) { e.ty = to; return e.ty; }
    const bool same = from && from->same(*to);
    const bool int_to_int = is_plain_integer(from) && is_plain_integer(to);
    // Tier 1 typed enums (§6.3): explicit enum->int cast (the explicit
    // spelling of the implicit enum->backing-int widening). The operand
    // is a typed-enum value (enum_name set); the target is a plain int.
    // int->enum is NOT in the explicit matrix (a raw int has no enum_name,
    // so enum_from_int is false) — reclassify via `as` is deliberately out.
    const bool enum_to_int = from && !from->enum_name.empty() && from->struct_name.empty() && is_plain_integer(to);
    const bool float_to_float = from && to && from->is_float() && to->is_float();
    // int -> float is allowed for every plain integer source, signed or
    // unsigned (one rounding to nearest even); float -> int for every plain
    // integer target (saturating at the target width, TYPE_SYSTEM.md 6.4).
    const bool int_float = (is_plain_integer(from) && to && to->is_float()) ||
                           (from && from->is_float() && is_plain_integer(to));
    // A whole number to a typed enum: allowed and checked (a constant at compile time, anything
    // else at run time).
    const bool int_to_enum = !to->enum_name.empty() && to->struct_name.empty() && is_plain_integer(from);
    if (int_to_enum) {
        const EnumDecl* ed = nullptr;
        for (auto& en : prog->enums) if (en.name == to->enum_name) { ed = &en; break; }
        std::vector<std::pair<int64_t, int64_t>> rs;
        if (ed) {
            std::vector<int64_t> vals;
            for (auto& v : ed->variants) vals.push_back(v.resolved);
            std::sort(vals.begin(), vals.end());
            vals.erase(std::unique(vals.begin(), vals.end()), vals.end());
            for (int64_t v : vals) {
                if (!rs.empty() && rs.back().second != INT64_MAX && rs.back().second + 1 == v) rs.back().second = v;
                else rs.emplace_back(v, v);
            }
        }
        const bool to_u64 = to->prim == Prim::U64, from_u64 = from->prim == Prim::U64;
        auto list_values = [&]() {
            std::string t; int n = 0;
            for (auto& r : rs) for (int64_t v = r.first; ; ++v) {
                if (++n > 6) { t += ", ..."; return t; }
                t += (t.empty() ? "" : ", ") + (to_u64 ? std::to_string(uint64_t(v)) : std::to_string(v));
                if (v == r.second) break;
            }
            return t;
        };
        // Only a number that is the same on every back end is judged here (the exact fold: every step inside its
        // type's range). Anything else, a constant expression that may wrap at a narrow width included, keeps its
        // run-time check: the loose fold works at 64 bits and can differ from the number the program computes.
        int64_t cv = 0;
        const bool cv_known = try_eval_const_index(*c->operand, cv);
        if (cv_known) {
            const bool ok = enum_cast_value_ok(rs, cv, from_u64, to_u64);
            if (!ok && !is_err_ty(from))
                sema_err(std::to_string(cv) + " is not a value of enum '" + to->enum_name + "' (its values are " + list_values() +
                         "); write a variant such as `" + (ed && !ed->variants.empty() ? to->enum_name + "::" + ed->variants[0].name : to->enum_name) + "`",
                         c->loc.line, c->loc.col);
        } else {
            // Every run-time cast tests each run of values, so a script could buy a lot of code with a few letters:
            // an enum with very many separate runs, and very many such tests in one program, are refused.
            if (rs.size() > 1) enum_cast_tests_total += rs.size();   // one run (no gaps) is two compares: not counted
            if (rs.size() > MAX_ENUM_CAST_RUNS)
                sema_err("enum '" + to->enum_name + "' has " + std::to_string(rs.size()) + " separate runs of values, and a checked `n as " +
                         to->enum_name + "` tests each of them (at most " + std::to_string(MAX_ENUM_CAST_RUNS) +
                         " are allowed); pick the variant with a `match` in a function of your own", c->loc.line, c->loc.col);
            else if (enum_cast_tests_total > MAX_ENUM_CAST_TESTS && !enum_cast_tests_reported) {
                enum_cast_tests_reported = true;
                sema_err("too many checked casts to enums whose values have gaps in this program (more than " +
                         std::to_string(MAX_ENUM_CAST_TESTS) + " runs of values to test); do the cast in one function and call it",
                         c->loc.line, c->loc.col);
            }
            c->enum_check = true;
            c->enum_ranges = rs;
            c->enum_trap = "enum cast: the number is not a value of enum '" + to->enum_name + "' (its values are " + list_values() + ")";
        }
        e.ty = to; return e.ty;
    }
    if (!same && !int_to_int && !enum_to_int && !float_to_float && !int_float) {
        std::string hint;
        if (!to->enum_name.empty())
            hint = from && !from->enum_name.empty()
                ? ": an enum is made from a whole number, so go through one: `x as i64 as " + to->enum_name + "`"
                : ": an enum is made from a whole number, `n as " + to->enum_name + "` (checked when it runs), or named by a variant, `" + to->enum_name + "::Name`";
        else if (!to->struct_name.empty() && is_enum_name(to->struct_name) && !is_typed_enum(to->struct_name))
            hint = ": enum '" + to->struct_name + "' is untyped; declare it as " + typed_enum_decl_hint(to->struct_name) + " to cast whole numbers to it";
        sema_err("invalid cast from '" + (from ? from->to_string() : std::string("?")) +
            "' to '" + to->to_string() + "'" + hint, c->loc.line, c->loc.col);
        e.ty = err_type(); return e.ty;   // the failed cast stays quiet at its use
    } else if (same && is_by_value_aggregate(from) &&
               (aggregate_cast_init != &e || !ast_as<const Ident*>(c->operand.get()))) {
        sema_err("same-type aggregate casts are only supported as direct local initializers from a local variable",
            c->loc.line, c->loc.col);
    }
    e.ty = to; return e.ty;
}

const Type* Checker::check_assign_expr(Expr& e, AssignExpr* a) {
    if (!a->compound && !a->tc_init_store && tc_any_map()) {   // GA-LANG-14 phase 3: `m[k] = v` inserts: only as a statement
        if (auto* tix = ast_as<IndexExpr*>(a->target.get()); tix && !tix->tc_list && tix->more.empty() && tc::is_pure_path(*tix->base)) {
            const Type* mt = tc_peek(*tix->base);
            if (tc_is_map(mt)) {
                check_expr(*a->value);
                sema_err("write a map entry as a statement on its own line, `" + expr_chain_text(*tix->base) + "[k] = v;` (it adds the key when it is new)",
                    a->loc.line, a->loc.col);
                const Type* V = tc_glist_elem(mt);
                e.ty = tc_is_textval(V) ? tc_u8s() : V ? intern(*V) : err_type();
                return e.ty;
            }
        }
    }
    const Type* lt = check_expr(*a->target);
    if (auto* tix = ast_as<IndexExpr*>(a->target.get()); tix && tix->tc_lowered) {   // `m[k] op= x`, or a write in the middle of an expression
        check_expr(*a->value);
        sema_err("a text of a map is replaced with `" + expr_chain_text(*tix->base) + "[k] = text;` on its own line; it has no `op=` and cannot be written into",
            a->loc.line, a->loc.col);
        e.ty = lt;
        return e.ty;
    }
    if (!a->tc_init_store && lt && tc_holds_list(lt)) {   // GA-LANG-14 phase 2: copying lists comes with the next step
        const Type* vt = check_expr(*a->value);
        const std::string w = tc::is_map(lt) ? "map" : "list";
        sema_err(tc::is_growable(lt)
                     ? "cannot assign " + (vt ? vt->to_string() : std::string("this value")) + " to the " + w + " " + lt->to_string() + ": a " + w +
                       " takes the entries of another " + w + " of the same type (`ys = xs;` copies them" + (w == "list" ? ", `ys = [a, b];` replaces them" : "") + ")"
                     : "cannot copy a " + lt->to_string() + ": it holds a list or map, and those are never copied along with a struct; "
                       "copy the fields you need", a->loc.line, a->loc.col);
        e.ty = lt;
        return e.ty;
    }
    if (auto* lf = ast_as<FieldExpr*>(a->target.get()); lf && lf->is_len) {
        sema_err(std::string("cannot assign to ") + (lf->len_const >= 0 ? "array" : "slice") + " '.len'",
            a->loc.line, a->loc.col);
        e.ty = lt;
        return e.ty;
    }
    if (auto* lf = ast_as<FieldExpr*>(a->target.get());
        lf && lf->field == "len" && !lf->tc_internal && lf->base && tc_items_deref(lf->base->ty)) {
        sema_err("cannot assign to a bounded list's '.len'; use push/pop/insert/remove/clear",
            a->loc.line, a->loc.col);
        e.ty = lt;
        return e.ty;
    }
    if (!is_lvalue(*a->target))
        sema_err("assignment target is not an lvalue", a->loc.line, a->loc.col);
    else if (!is_addressable_place(*a->target))
        sema_err("assignment target is not addressable storage: a field / element of a "
            "temporary struct or fixed-array value (a ternary, assignment, call or cast "
            "result) cannot be assigned; assign to a variable's field/element instead",
            a->loc.line, a->loc.col);
    // Constness. A whole-variable write to a const binding is rejected below. GA-SAFE-01a:
    // a `const` aggregate (local or global) is also deeply immutable for DIRECT writes: any
    // lvalue chain of fields / fixed-array elements that roots at a `const` binding is an
    // error (plain =, compound, ++/--). The chain stops (the write is allowed) at a slice
    // element, a GC-ref base or a deref: that storage is not the const object. A mutable
    // slice VIEW of a const aggregate (`C[..]`) written through is the indirect hole
    // (GA-SAFE-01b) and is not covered here. A non-mut `let` aggregate stays writable
    // (GA-SAFE-10 is undecided).
    if (!a->tc_init_store && !ast_as<Ident*>(a->target.get())) {
        std::string chain, root;
        if (const_aggregate_root(*a->target, chain, root))
            sema_err("cannot modify '" + chain + "': '" + root +
                "' is const (const aggregates are deeply immutable)", a->loc.line, a->loc.col);
        else if (const_view_write_root(*a->target, root) && root == MAP_VIEW)   // a key or a text of a map: it has its own words
            sema_err("cannot write into '" + expr_chain_text(*a->target) + "': it is a key or a text of a map, and the map's letters are "
                "never changed in place; a text is replaced as a whole with `m[key] = text;`, or copy it into a buffer of your own (`u8[..N]`) and change the copy",
                a->loc.line, a->loc.col);
        else if (const_view_write_root(*a->target, root))   // GA-SAFE-01b: write through a const view
            sema_err("cannot modify '" + expr_chain_text(*a->target) + "': '" + root +
                "' is const (const aggregates are deeply immutable)", a->loc.line, a->loc.col);
    }
    if (auto* tid = ast_as<Ident*>(a->target.get())) {
        if (const Var* v = lookup_local_var(tid->name)) {
            if (v->decl_let && v->decl_let->range_var && !a->tc_init_store)
                sema_err("cannot assign to '" + tid->name + "': it is the loop variable of a "
                    "`for (" + tid->name + " in a..b)` and the loop sets it; copy it first "
                    "(`let mut j = " + tid->name + ";`) or use a C-style `for (let mut " + tid->name +
                    " = ...; ...; ...)` loop", a->loc.line, a->loc.col);
            else if (v->is_const)
                sema_err("cannot assign to const variable '" + tid->name + "'" +
                    (v->decl_let && !v->decl_let->const_kw
                         ? "; '" + tid->name + "' was declared with `let`, which cannot change: write `let mut " + tid->name + "` to allow assignment"
                         : std::string()),
                    a->loc.line, a->loc.col);
        } else {
            const GlobalVar* gi = find_global_in(tid->name, current_gns);
            if (gi && gi->is_const)
                sema_err("cannot assign to const global '" + tid->name + "'",
                    a->loc.line, a->loc.col);
        }
    }
    const Type* rt = a->compound ? check_expr(*a->value, lt) : check_value(a->value, lt);
    {   // GA-LANG-14 phase 2: a write into a list element, with a value that runs a function: the function may grow the list,
        // and the write would land in the block the list just left. The value is worked out first or not at all.
        bool list_target = false;
        AstVisitor tv;
        tv.ef = [&](const Expr& x) { if (auto* ix = ast_as<const IndexExpr*>(&x); ix && ix->tc_list) list_target = true; };
        tv.expr(*a->target);
        if (list_target && tc_may_run_code(*a->value))
            sema_err("the value of this assignment calls a function, and the list may move while it runs: compute it into a local "
                     "first (`let v = f(); xs[i] = v;`)", a->value->loc.line, a->value->loc.col);
    }
    if (lt && rt && !types_compatible(lt, rt))
        sema_err("assignment type mismatch (" + lt->to_string() + " = " + rt->to_string() + ")" +
            mismatch_hint(lt, rt, a->value.get()), a->loc.line, a->loc.col);
    // GA-SAFE-01b: a const view stored anywhere but a plain local taints / escapes.
    const std::string cv_src = (!a->compound && a->value) ? const_view_source(*a->value) : std::string();
    if (!cv_src.empty() && !(ast_as<Ident*>(a->target.get()) &&
                             lookup_local_var(static_cast<Ident*>(a->target.get())->name))) {
        // (a global target has its own, more specific error just below)
        // (a field or element of a global has it too)
        bool global_root = false;
        if (cv_src == MAP_VIEW) {
            const Expr* r = a->target.get();
            while (r) {
                if (auto* f = ast_as<const FieldExpr*>(r)) r = f->base.get();
                else if (auto* ix = ast_as<const IndexExpr*>(r)) r = ix->base.get();
                else break;
            }
            if (auto* rid = r ? ast_as<const Ident*>(r) : nullptr) global_root = !lookup_local_var(rid->name) && find_global_in(rid->name, current_gns);
        }
        if (!global_root && !(cv_src == MAP_VIEW && ast_as<Ident*>(a->target.get()))) warn_const_view_escape(*a->value, "a field or an element");
    }
    if (auto* tid = ast_as<Ident*>(a->target.get())) {
        const bool local_view = is_local_view_value(rt, *a->value);
        const bool by_ref_lambda = rt && rt->is_lambda &&
                                   is_by_ref_capturing_lambda(*a->value);
        if (Var* v = lookup_local_var(tid->name)) {
            // Until full provenance escape analysis exists, slice aliases
            // carry the conservative local-array-view bit through every
            // simple assignment. This closes `s = a[..]; return s;` as
            // well as longer local alias chains.
            if (!a->compound && v->ty && type_contains_slice(v->ty))
                v->local_array_view = v->local_array_view || local_view;
            if (!cv_src.empty() && v->ty && v->ty->is_slice) v->const_view_of = cv_src;
            else if (!a->compound && a->value) collect_const_view_agg(*v, *a->value);
            if (!a->compound && v->ty && v->ty->is_lambda)
                v->lambda_has_by_ref_capture =
                    v->lambda_has_by_ref_capture || by_ref_lambda;
        } else {
            const GlobalVar* gi = find_global_in(tid->name, current_gns);
            if (gi && local_view) {
                if (rt && rt->is_slice && is_map_view(*a->value))
                    sema_err(std::string("cannot keep a key or a text of a map in a global") + MAP_VIEW_WHY, a->loc.line, a->loc.col);
                else
                sema_err("cannot store a slice/view derived from a stack local in a global",
                    a->loc.line, a->loc.col);
            }
            if (gi && rt && rt->is_lambda)
                report_lambda_env_escape(*a->value, "stored in global '" + tid->name + "'");
        }
    } else if (rt && (type_contains_slice(rt) || rt->is_lambda)) {
        // GA-SAFE-11: record const views assigned into fields/elements of a local aggregate.
        if (!a->compound && a->target && a->value) {
            std::string lr, lp;
            if (extract_local_agg_path(*a->target, lr, lp) && !lp.empty()) {
                if (Var* lv = lookup_local_var(lr)) {
                    if (!cv_src.empty()) record_const_view_path(*lv, lp, cv_src);
                    else collect_const_view_agg(*lv, *a->value, lp);
                }
            }
        }
        // C2b: the target is a FieldExpr (gs.data = s;) or IndexExpr
        // (garr[0] = s;). Chase to the root base; if it is a GLOBAL, the
        // store escapes the frame (the slice ptr would dangle into the
        // dead frame once the backing local's frame is torn down). A
        // LOCAL-struct/local-array target is only unsafe if the local
        // itself escapes — that is the harder escape analysis and is a
        // follow-on; for v1 the conservative-and-correct cut rejects only
        // the global-rooted case, matching the existing global-store guard
        // above. Use a SINGLE loop peeling both FieldExpr and IndexExpr so
        // interleaved access (gs.arr[0].data) is chased all the way to the
        // root (two sequential loops would stop at the first IndexExpr and
        // miss an inner FieldExpr). If the root is not an Ident (a call
        // result, a literal, ...) we cannot prove it is a global, so we
        // conservatively ALLOW — you may only reject when you can PROVE
        // the target is a global.
        const Expr* root = a->target.get();
        bool through_slice = false;   // F7: does the store dereference a slice?
        bool through_heap  = false;   // Tier 3: does the store write into a GC heap object?
        while (true) {
            if (auto* fe = ast_as<const FieldExpr*>(root)) {
                if (fe->base && fe->base->ty && fe->base->ty->is_gc_ref) through_heap = true;
                root = fe->base.get(); continue;
            }
            if (auto* de = ast_as<const DerefExpr*>(root)) {
                through_heap = true;
                root = de->operand.get(); continue;
            }
            if (auto* ix = ast_as<const IndexExpr*>(root)) {
                if (ix->base->ty && ix->base->ty->is_slice) through_slice = true;
                root = ix->base.get(); continue;
            }
            break;
        }
        if (through_heap) {
            if (is_local_view_value(rt, *a->value))
                sema_err("cannot store a slice/view derived from a stack local into a heap object",
                    a->loc.line, a->loc.col);
            if (rt->is_lambda)
                report_lambda_env_escape(*a->value, "stored into a GC heap object");
        }
        // F7: storing a stack-backed slice through ANY slice writes into
        // memory whose lifetime this frame cannot see (a caller's array,
        // a global/host buffer): reject.
        if (through_slice && is_local_view_value(rt, *a->value))
            sema_err("cannot store a slice/view derived from a stack local through a slice "
                "(the slice's backing memory may outlive this frame)",
                a->loc.line, a->loc.col);
        else if (auto* rid = ast_as<const Ident*>(root)) {
            if (Var* rv = lookup_local_var(rid->name)) {
                // F7: a store into a LOCAL aggregate taints it (it now
                // holds a stack-backed slice; its own escape is caught by
                // the return/global/call guards). A store THROUGH a slice
                // local that is not a view of this frame (a param, a
                // global-backed slice, ...) writes into memory that may
                // outlive the frame: reject.
                if (is_local_view_value(rt, *a->value)) {
                    if (rv->ty && rv->ty->is_slice && !rv->local_array_view)
                        sema_err("cannot store a slice/view derived from a stack local through "
                            "slice '" + rid->name + "' (its backing memory may outlive this frame)",
                            a->loc.line, a->loc.col);
                    else
                        rv->local_array_view = true;
                }
            } else {
                const GlobalVar* gi = find_global_in(rid->name, current_gns);
                if (gi) {
                    if (is_local_view_value(rt, *a->value)) {
                        if (rt->is_slice && is_map_view(*a->value))
                            sema_err("cannot keep a key or a text of a map in a field/element of a global '" + rid->name + "'" + MAP_VIEW_WHY,
                                a->loc.line, a->loc.col);
                        else
                        sema_err("cannot store a slice/view derived from a stack local into a "
                            "field/element of a global '" + rid->name + "'",
                            a->loc.line, a->loc.col);
                    }
                    if (rt->is_lambda)
                        report_lambda_env_escape(*a->value,
                            "stored in a field/element of global '" + rid->name + "'");
                }
            }
        }
    }
    // K1/F3: compound assignment is arithmetic on the target, so the
    // target must be a numeric value (an integer - including a typed
    // enum - or a float). A fn handle (`h += 1` would retarget the call
    // slot), a lambda, an opaque native handle (`s += "x"` on a string
    // did raw integer math on the handle id), a slice, struct or array
    // is never a compound-assign target.
    if (a->compound && lt && !is_num_int(lt) && !lt->is_float()) {
        sema_err("compound-assign operator requires an integer or float target (got " +
            lt->to_string() + ")", a->loc.line, a->loc.col);
    }
    if (a->compound && lt && is_num_int(lt) && lt->enum_name.empty() &&
        (*a->compound == BinExpr::Op::Shl || *a->compound == BinExpr::Op::Shr)) {
        int64_t n;
        if (try_eval_const_i64(*a->value, n, checked_arith_) && n >= int_bits(lt))
            sema_err("shift count " + std::to_string(n) + " is not below the width of " + lt->to_string() +
                " (" + std::to_string(int_bits(lt)) + " bits): use a count from 0 to " + std::to_string(int_bits(lt) - 1),
                a->value->loc.line, a->value->loc.col);
    }
    if (a->compound && lt && lt->is_float()) {
        switch (*a->compound) {
        case BinExpr::Op::Mod: case BinExpr::Op::Shl: case BinExpr::Op::Shr:
        case BinExpr::Op::And: case BinExpr::Op::Or:  case BinExpr::Op::Xor:
            sema_err("compound-assign operator requires an integer target (got " + lt->to_string() + ")",
                a->loc.line, a->loc.col);
            break;
        default: break;
        }
    }
    e.ty = lt; return e.ty;
}

const Type* Checker::check_index_expr(Expr& e, IndexExpr* ix) {
    if (!ix->more.empty()) sema_err("an index with commas, `a[x, y]`, is for an array marked `@grid(w, h)` in a cart with a `@shader`", e.loc.line, e.loc.col);
    // base[index]: base must be a fixed array T[N] or a slice T[]
    // (codegen Section index-expr - CG::eval's IndexExpr case).
    // GA-LANG-14: keep a pristine copy of a pure base path; a bounded list base is rewritten to
    // the view `base.items[..base.len]` (len read through the pristine copy) and indexed as a slice.
    if (tc_path_budget_spent(e.loc)) { e.ty = err_type(); return e.ty; }
    ExprPtr tc_pristine = tc::is_pure_path(*ix->base) ? tc::clone_pure(*ix->base) : nullptr;
    // A BOUNDED view that is indexed at once is exempt: ThinIR roots the base (durable) for any view with
    // lo/hi, so `p.a[..n][f()]` survives a collection in f. The plain `[..]` view is not rooted, so it is
    // not exempt (GCV-1).
    if (auto* vb = ast_as<ViewExpr*>(ix->base.get())) vb->indexed = (vb->lo || vb->hi);
    const Type* bt = check_expr(*ix->base);
    if (tc_is_map(bt) && !ix->tc_list) {   // GA-LANG-14 phase 3: `m[k]` is `m.s[0].v[__ember_map_at(m.s[..], k)]`: the key must be there
        const Type* K = tc_gmap_key(bt);
        const Type* V = tc_glist_elem(bt);
        if (!tc_pristine || !K || !V) {
            sema_err("a map must be accessed through a variable path (e.g. `loot[k]`, `world.loot[k]`); "
                "compute it into a local first", ix->loc.line, ix->loc.col);
            check_expr(*ix->index);
            e.ty = V ? intern(*V) : err_type(); return e.ty;
        }
        if (!tc_check_map_key(ix->index, K)) { e.ty = tc_is_textval(V) ? tc_u8s() : intern(*V); return e.ty; }
        if (tc_may_run_code(*ix->index)) {
            sema_err("the key of a map calls a function, and the map may move while it runs: compute it into a local first "
                "(`let k = f(); m[k]`)", ix->index->loc.line, ix->index->loc.col);
            e.ty = tc_is_textval(V) ? tc_u8s() : intern(*V); return e.ty;
        }
        const Loc ml = ix->loc;
        if (tc_is_textval(V)) {   // a text value: a u8[] that looks into the letters of the map (`letters[v.a .. v.e]`), built here
            ix->tc_lowered = tc_map_text_read(*tc_pristine, bt, K, std::move(ix->index), ml);
            auto ph = std::make_unique<IntLit>();   // nothing reads the key from here any more
            ph->loc = ml; ph->v = 0; ph->computed = true; ph->ty = intern(type_i64());
            ix->index = std::move(ph);
            check_expr(*ix->tc_lowered);
            tc_note_call();
            e.ty = ix->tc_lowered->ty ? ix->tc_lowered->ty : tc_u8s(); return e.ty;
        }
        ExprPtr cv = tc_gmap_values_view(*tc_pristine, bt, ml);
        ix->index = tc::call(tc_is_textkey(K) ? "__ember_map_at_text" : "__ember_map_at",
                             tc_gmap_place_args(*tc_pristine, bt, tc_gmap_key_arg(std::move(ix->index), K, ml), ml), ml);
        ix->base = std::move(cv);
        ix->tc_list = true;
        bt = check_expr(*ix->base);
    }
    if (tc_is_list(bt) && !ix->tc_list) {   // GA-LANG-14 phase 2: growable list `xs[i]` is `xs.s[0].v[i]`
        if (!tc_pristine) {
            sema_err("a list must be accessed through a variable path (e.g. `trail[i]`, `world.walls[i]`); "
                "compute it into a local first", ix->loc.line, ix->loc.col);
            check_expr(*ix->index);
            const Type* el = tc_glist_elem(bt);
            e.ty = el ? intern(*el) : err_type(); return e.ty;
        }
        note_index_name(ix->loc, *tc_pristine);
        ix->base = tc_glist_core_view(std::move(ix->base), bt, ix->loc);
        bt = ix->base->ty;
        ix->tc_list = true;
    }
    const Type* pre_it = nullptr;   // the type of the index, when it was checked early
    if (const Type* titems = tc_items(bt)) {
        if (!tc_pristine) {
            sema_err("a bounded list must be accessed through a variable path (e.g. `pool[i]`, "
                "`world.pools[k][i]`); compute the index into a local first", ix->loc.line, ix->loc.col);
            check_expr(*ix->index);
            e.ty = titems->elem ? intern(*titems->elem) : err_type(); return e.ty;
        }
        note_index_name(ix->loc, *tc_pristine);
        ix->base = tc_view_of(std::move(ix->base), std::move(tc_pristine), titems, ix->loc);
        bt = ix->base->ty;
        pre_it = check_expr(*ix->index);
        // (a list inside a GC box keeps the old order: the call may drop the box the length would be read from. So does a list inside an
        // element of a growable list or a value of a map: the call may grow that and move the element, and the new order would then read
        // the new length and write the old block, a lost write where the old order stops with a bounds check)
        if (tc_may_run_code(*ix->index) && !tc_gc_storage(*ix->base) && !tc_list_storage(*ix->base)) {
            // `pool[spawn()]`: the length is read AFTER the index ran (the call may push or remove). `items[..len][i]` reads the
            // length first, so it is written `items[i..len][0]`: a view works out its bounds in the order base, lo, hi, and traps
            // when i < 0 or i > len; the element 0 of it traps when i == len.
            auto* vw = static_cast<ViewExpr*>(ix->base.get());
            if (!is_num_int(pre_it))
                sema_err("array index must be an integer (got " + pre_it->to_string() + ")", ix->index->loc.line, ix->index->loc.col);
            vw->lo = std::move(ix->index);
            ix->index = tc::int_lit(0, ix->loc);
            pre_it = nullptr;
            forget_index_name(ix->loc);
        }
    }
    const Type* it = pre_it ? pre_it : check_expr(*ix->index);
    if (!is_num_int(it))
        sema_err("array index must be an integer (got " + it->to_string() + ")", ix->index->loc.line, ix->index->loc.col);
    if (!ix->tc_list) tc_note_moving_index(*ix->base, *ix->index);
    if (ix->tc_list && tc_may_run_code(*ix->index))
        sema_err("the index of a list calls a function, and the list may move while it runs: compute it into a local first "
            "(`let i = f(); xs[i]`)", ix->index->loc.line, ix->index->loc.col);
    if (bt && (bt->is_slice || bt->array_len > 0) && bt->elem) {
        e.ty = intern(*bt->elem);
        // Bounds checking (efficiency: fold away the check at compile
        // time whenever provably safe, otherwise leave a real runtime
        // check for codegen to emit - see codegen.cpp's IndexExpr/
        // AssignExpr-IndexExpr-target cases).
        //
        // A constant index is only fully verifiable here against a FIXED
        // array T[N] - `array_len` is known right now, at compile time.
        // A slice T[] carries {ptr,len} where len is a runtime value
        // (loaded into rdx at eval() time, per the slice-ABI comments
        // throughout codegen.cpp) even when the index itself is a
        // constant - there is no compile-time length to check a constant
        // index against, so a slice ALWAYS needs codegen's runtime check
        // regardless of index_is_const.
        int64_t idx_val;
        // F6: only an EXACT (type-faithful, no-wrap) fold may elide the
        // runtime check; a narrow-typed index whose i64 fold differs from
        // its runtime value keeps the check (and gets no compile error).
        if (try_eval_const_index(*ix->index, idx_val)) {
            ix->index_is_const = true;
            ix->index_const_value = idx_val;
            if (!bt->is_slice && bt->array_len > 0) {
                // fixed array + constant index: fully verifiable now.
                // In-range -> proven safe, codegen emits zero-cost access
                // (no runtime check at all). Out-of-range -> a normal
                // sema compile error, exactly like every other sema
                // error - this code never reaches codegen at all.
                if (idx_val < 0 || idx_val >= int64_t(bt->array_len)) {
                    sema_err("array index " + std::to_string(idx_val) + " out of bounds for array of size " +
                        std::to_string(bt->array_len), ix->index->loc.line, ix->index->loc.col);
                }
            }
        }
    } else {
        sema_err("indexing requires an array or slice type (got " + (bt ? bt->to_string() : "?") + ")",
            ix->loc.line, ix->loc.col);
        e.ty = err_type();
    }
    return e.ty;
}

const Type* Checker::check_view_expr(Expr& e, ViewExpr* v) {
    // arr[..]: fixed array T[N] -> slice T[]. Codegen takes the address of
    // any addressable fixed array (a local, a global, a struct field or an
    // element); whether the slice may outlive this frame is decided by
    // is_local_array_view (a view over global storage may).
    // GA-LANG-04: s[..], s[lo..hi], s[lo..], s[..hi] also take a SLICE
    // (the result is that exact slice type) or a fixed array; lo/hi are
    // integers checked like an index, with a runtime 0 <= lo <= hi <= len
    // check (BoundsCheck) unless both fold in range on a fixed array.
    // a string literal base is a u8[] (not an implicit string handle)
    if (tc_path_budget_spent(e.loc)) { e.ty = err_type(); return e.ty; }
    ExprPtr tc_pristine = tc::is_pure_path(*v->base) ? tc::clone_pure(*v->base) : nullptr;   // GA-LANG-14
    const Type* bt = ast_as<StringLit*>(v->base.get())
        ? check_expr(*v->base, intern(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))))
        : check_expr(*v->base);
    if (tc_is_map(bt)) {   // GA-LANG-14 phase 3
        sema_err("a map cannot be viewed as a slice: read an entry with m[k], or walk the keys with `for (k in m)`", v->loc.line, v->loc.col);
        const Type* V = tc_glist_elem(bt);
        e.ty = V ? intern(make_slice(std::make_shared<Type>(*V))) : err_type(); return e.ty;
    }
    if (tc_is_list(bt)) {   // GA-LANG-14 phase 2: `xs[..]`, `xs[a..b]` view the list's current block
        if (!tc_pristine) {
            sema_err("a list must be accessed through a variable path (e.g. `trail[..]`, `world.walls[..]`)",
                v->loc.line, v->loc.col);
            const Type* el = tc_glist_elem(bt);
            e.ty = el ? intern(make_slice(std::make_shared<Type>(*el))) : err_type(); return e.ty;
        }
        v->base = tc_glist_core_view(std::move(v->base), bt, v->loc);
        bt = v->base->ty;
    }
    if (const Type* titems = tc_items(bt)) {   // GA-LANG-14: bounded list view
        if (!v->indexed && tc_gc_storage(*v->base)) {
            sema_err("cannot take a view of a bounded list inside a GC object; index it (`p.parts[i]`) "
                "or copy the elements out", v->loc.line, v->loc.col);
            e.ty = intern(make_slice(titems->elem)); return e.ty;
        }
        if (!tc_pristine) {
            sema_err("a bounded list must be accessed through a variable path (e.g. `pool[i]`, "
                "`world.pools[k][i]`); compute the index into a local first", v->loc.line, v->loc.col);
            e.ty = intern(make_slice(titems->elem)); return e.ty;
        }
        if (!v->lo && !v->hi) {   // c[..] -> c.items[..c.len]
            v->base = tc::internal_field(std::move(v->base), "items", v->loc);
            v->base->ty = titems;
            v->hi = tc::field(std::move(tc_pristine), "len", v->loc);
            check_expr(*v->hi);
            bt = titems;
        } else {                    // c[a..b] -> (c.items[..c.len])[a..b]
            v->base = tc_view_of(std::move(v->base), std::move(tc_pristine), titems, v->loc);
            bt = v->base->ty;
        }
    }
    const bool sub = v->lo || v->hi;
    for (ExprPtr* bound : {&v->lo, &v->hi}) {
        if (!*bound) continue;
        const Type* it = check_expr(**bound);
        if (!is_num_int(it))
            sema_err("sub-slice bound must be an integer (got " + (it ? it->to_string() : "?") + ")",
                (*bound)->loc.line, (*bound)->loc.col);
        else tc_note_moving_index(*v->base, **bound);
    }
    if (bt && bt->is_slice && bt->elem) {
        e.ty = bt;   // pointer-identical: const-slice rules apply unchanged
    } else if (bt && bt->array_len > 0 && bt->elem) {
        e.ty = intern(make_slice(bt->elem));
        if (!v->indexed && tc_gc_storage(*v->base))
            sema_err("cannot take a view of a fixed array inside a GC object; a view does not keep the object alive, "
                "so a collection or `delete` would leave it dangling. Index it (`(*p)[i]`, `p.arr[i]`) or copy it "
                "into a local first (`let a = *p;` or `let a = p.arr;`, then `a[..]`)", v->loc.line, v->loc.col);
        if (sub) {
            const int64_t n = int64_t(bt->array_len);
            int64_t lo = 0, hi = n;
            const bool lo_ok = !v->lo || try_eval_const_index(*v->lo, lo);
            const bool hi_ok = !v->hi || try_eval_const_index(*v->hi, hi);
            // every written bound folds: a statically known range
            if (lo_ok && hi_ok) {
                if (lo < 0 || hi < 0 || lo > hi || hi > n) {
                    sema_err("sub-slice bounds [" + (v->lo ? std::to_string(lo) : std::string()) + ".." +
                        (v->hi ? std::to_string(hi) : std::string()) + "] out of range for " +
                        bt->to_string(), v->loc.line, v->loc.col);
                } else {
                    v->bounds_proven = true; v->lo_const = lo; v->hi_const = hi;
                }
            } else {
                // a single constant bound that is already out of range is an error
                if (v->lo && lo_ok && (lo < 0 || lo > n))
                    sema_err("sub-slice bound " + std::to_string(lo) + " out of range for " +
                        bt->to_string(), v->lo->loc.line, v->lo->loc.col);
                else if (v->hi && hi_ok && (hi < 0 || hi > n))
                    sema_err("sub-slice bound " + std::to_string(hi) + " out of range for " +
                        bt->to_string(), v->hi->loc.line, v->hi->loc.col);
            }
        }
    } else {
        sema_err("'[..]' slicing requires a slice or a fixed-size array (got " + (bt ? bt->to_string() : "?") + ")",
            v->loc.line, v->loc.col);
        e.ty = err_type();
    }
    return e.ty;
}

const Type* Checker::check_field_expr(Expr& e, FieldExpr* fl) {
    // struct field read (base.field). Note: obj.method(args) never
    // reaches here - the parser desugars that to a CallExpr with
    // `receiver` set (docs/spec/BINDING_API.md sec 3) before sema ever sees a bare
    // FieldExpr for a method call; only a genuine field access lands here.
    // a field of a struct-returning call (`mkc(4).pos`): the call result is a temporary the field is read from
    const Type* bt = check_expr(*fl->base, nullptr, ast_as<const CallExpr*>(fl->base.get()) != nullptr);
    // Tier 3 GC heap refs: `p.field` auto-derefs `*Struct` cleanly.
    const Type* sty = (bt && bt->is_gc_ref && bt->elem) ? bt->elem.get() : bt;
    if (is_payload_enum_type(sty)) {
        sema_err("cannot access field '" + fl->field + "' directly on payload enum '" + sty->struct_name +
            "'; use match", fl->loc.line, fl->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    const StructLayout* layout = is_registered_struct(sty)   // F32: never an opaque handle
        ? &structs->at(sty->struct_name) : nullptr;
    if (tc_is_list(sty) && !fl->tc_internal) {   // GA-LANG-14 phase 2
        if (bt->is_gc_ref) {
            sema_err("a list cannot live in a GC object (" + bt->to_string() + "): lists are places of the program",
                fl->loc.line, fl->loc.col);
            e.ty = err_type(); return e.ty;
        }
        if (fl->field == "len") {   // xs.len, len(xs): the length of the published pair
            fl->base = tc_glist_core_view(std::move(fl->base), sty, fl->loc);
            fl->from_len_call = false;
            fl->is_len = true;
            e.ty = intern(type_i64());
            return e.ty;
        }
        sema_err(tc_is_map(sty) ? "a map has no field '" + fl->field + "' (use len(m), m[k], has(m, k), get(m, k, d), remove(m, k), for (k in m))"
                                : "a list has no field '" + fl->field + "' (use len(xs), xs[i], xs[..], push(xs, v), ...)",
            fl->loc.line, fl->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    if (const Type* titems = tc_items(sty)) {   // GA-LANG-14: bounded list `len` / `items`
        const StructLayout& tl = structs->at(sty->struct_name);
        fl->from_len_call = false;   // len(c) / c.len() are plain reads of the stored length
        if (fl->field == "len") { e.ty = tl.fields.at("len").ty; return e.ty; }
        if (fl->field == "items" && fl->tc_internal) { e.ty = titems; return e.ty; }
        if (fl->field == "items")
            sema_err("a bounded list's storage is not nameable; index it (`c[i]`) or view it (`c[..]`)",
                fl->loc.line, fl->loc.col);
        else
            sema_err("bounded list " + sty->to_string() + " has no field '" + fl->field +
                "' (use c.len, len(c), cap(c), c[i], c[..])", fl->loc.line, fl->loc.col);
        e.ty = fl->field == "items" ? titems : err_type();
        return e.ty;
    }
    // GA-LANG-04: `.len` / len(x). A struct base keeps its real field (the
    // call form len(p) is rejected even then); a slice reads the fat
    // pointer's length; a fixed array or string literal is a constant.
    if (fl->from_len_call && layout) {
        sema_err("len requires a slice or array (got " + sty->to_string() + ")", fl->loc.line, fl->loc.col);
        e.ty = intern(type_i64());
        return e.ty;
    }
    if (!layout && fl->field == "len" && bt) {
        const auto* slit = ast_as<const StringLit*>(fl->base.get());
        if (slit) {
            fl->is_len = true; fl->len_const = int64_t(slit->s.size());
        } else if (bt->is_slice) {
            fl->is_len = true;
        } else if (bt->array_len > 0 && !bt->is_gc_ref) {
            fl->is_len = true; fl->len_const = int64_t(bt->array_len);
        }
        if (fl->is_len) { e.ty = intern(type_i64()); return e.ty; }
        if (!bt->is_gc_ref && !bt->is_lambda && !bt->is_fn_handle && (bt->is_int() || bt->struct_name == "string")) {
            // an opaque handle (string / array / map) is an i64 at runtime
            sema_err("len requires a slice or array (got " + bt->to_string() + "); for a handle use "
                "string_length(s), array_length(a) or map_length(m)", fl->loc.line, fl->loc.col);
            e.ty = intern(type_i64());
            return e.ty;
        }
    }
    if (!layout) {
        if (fl->from_len_call)
            sema_err("len requires a slice or array (got " + (bt ? bt->to_string() : "?") + ")",
                fl->loc.line, fl->loc.col);
        else
            sema_err("field access requires a struct type (got " + (bt ? bt->to_string() : "?") + ")",
                fl->loc.line, fl->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    auto fit = layout->fields.find(fl->field);
    if (fit == layout->fields.end()) {
        sema_err("struct '" + sty->struct_name + "' has no field '" + fl->field + "'" +
            did_you_mean(fl->field, layout->field_names), fl->loc.line, fl->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    e.ty = fit->second.ty; // stable: owned by Program::structs' FieldDecl, alive as long as prog
    return e.ty;
}

const Type* Checker::check_struct_lit(Expr& e, StructLit* sl, const Type* expected) {
    if (is_payload_enum_name(sl->type_name)) {
        sema_err("cannot construct payload enum '" + sl->type_name +
            "' directly; use a variant like '" + sl->type_name + "::Variant { ... }'",
            sl->loc.line, sl->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    {
        std::string penum, pvar;
        if (split_payload_type_variant(sl->type_name, penum, pvar) && is_payload_enum_name(penum)) {
            const StructLayout* layout = (structs && structs->count(penum)) ? &structs->at(penum) : nullptr;
            if (!layout || !layout->is_payload_enum) {
                sema_err("payload enum '" + penum + "' has no valid layout", sl->loc.line, sl->loc.col);
                e.ty = err_type();
                return e.ty;
            }
            const PayloadVariantLayout* vl = layout->find_variant(pvar);
            if (!vl) {
                std::vector<std::string> vn;
                for (const auto& v : layout->variants) vn.push_back(v.name);
                sema_err("enum '" + penum + "' has no variant '" + pvar + "'" + did_you_mean(pvar, vn),
                    sl->loc.line, sl->loc.col);
                e.ty = err_type();
                return e.ty;
            }
            bool unknown_field_named = false;
            std::unordered_set<std::string> seen_fields;
            for (auto& kv : sl->fields) {
                if (!seen_fields.insert(kv.first).second) {
                    sema_err("duplicate field '" + kv.first + "' in variant '" + penum + "::" + pvar + "'",
                        kv.second->loc.line, kv.second->loc.col);
                    continue;
                }
                const PayloadVariantFieldLayout* vf = vl->find_field(kv.first);
                if (!vf) {
                    std::vector<std::string> fn;
                    for (const auto& f : vl->fields) fn.push_back(f.name);
                    sema_err("variant '" + penum + "::" + pvar + "' has no field '" + kv.first + "'" +
                        did_you_mean(kv.first, fn), kv.second->loc.line, kv.second->loc.col);
                    unknown_field_named = true;
                    continue;
                }
                const Type* want = vf->ty;
                const Expr* saved_struct_lit_array_init = struct_lit_array_init;
                struct_lit_array_init = (want && want->array_len > 0 && !want->is_slice) ? kv.second.get() : nullptr;
                const Type* got = check_value(kv.second, want);
                struct_lit_array_init = saved_struct_lit_array_init;
                warn_const_view_escape(*kv.second, "a payload enum");
                if (!types_compatible(want, got))
                    sema_err("field '" + kv.first + "' type mismatch (expected " + want->to_string() + ", got " +
                        got->to_string() + ")" + mismatch_hint(want, got, kv.second.get()),
                        kv.second->loc.line, kv.second->loc.col);
            }
            for (const auto& vf : vl->fields) {
                if (!seen_fields.count(vf.name) && !unknown_field_named)
                    sema_err("variant '" + penum + "::" + pvar + "' is missing field '" + vf.name + "'",
                        sl->loc.line, sl->loc.col);
            }
            Type et;
            et.prim = Prim::Void;
            et.struct_name = penum;
            et.enum_name = penum;
            e.ty = intern(et);
            return e.ty;
        }
    }
    const StructLayout* layout = (structs && structs->count(sl->type_name)) ? &structs->at(sl->type_name) : nullptr;
    if (!layout) {
        {
            std::vector<std::string> sn;
            if (structs) for (const auto& kv : *structs) sn.push_back(kv.first);
            sema_err("unknown struct type '" + sl->type_name + "'" + did_you_mean(sl->type_name, sn), sl->loc.line, sl->loc.col);
        }
        e.ty = err_type();
        return e.ty;
    }
    bool unknown_field_named = false;   // a mistyped field name is the real error: no "missing field" behind it
    fill_struct_defaults(sl->type_name, sl->fields, sl->loc);   // GA-LANG-16
    for (auto& kv : sl->fields) {
        auto fit = layout->fields.find(kv.first);
        if (fit == layout->fields.end()) {
            sema_err("struct '" + sl->type_name + "' has no field '" + kv.first + "'" +
                did_you_mean(kv.first, layout->field_names), kv.second->loc.line, kv.second->loc.col);
            unknown_field_named = true;
            continue;
        }
        const Type* want = fit->second.ty;
        const Expr* saved_struct_lit_array_init = struct_lit_array_init;
        struct_lit_array_init = (want && want->array_len > 0 && !want->is_slice) ? kv.second.get() : nullptr;
        const Type* got = check_value(kv.second, want);
        struct_lit_array_init = saved_struct_lit_array_init;
        warn_const_view_escape(*kv.second, "a struct");   // GA-SAFE-01b
        if (!types_compatible(want, got))
            sema_err("field '" + kv.first + "' type mismatch (expected " + want->to_string() + ", got " + got->to_string() +
                ")" + mismatch_hint(want, got, kv.second.get()), kv.second->loc.line, kv.second->loc.col);
    }
    // v1: every field must be explicitly initialized (keeps codegen
    // simple - one store per literal field, no separate zero-fill pass).
    for (auto& fname : layout->field_names) {
        bool found = false;
        for (auto& kv : sl->fields) if (kv.first == fname) { found = true; break; }
        if (!found && global_init_structlits.count(sl)) {
            // TS2: a slice field of a load-time-folded global StructLit
            // may be omitted (it stays the empty slice; K2 forbids
            // initializing it at load). Handles / lambdas may not: a
            // zero word there is a forged slot-0 handle (K1).
            auto fit = layout->fields.find(fname);
            if (fit != layout->fields.end() && fit->second.ty && fit->second.ty->is_slice)
                found = true;
        }
        if (!found && !unknown_field_named) {
            auto lf = layout->fields.find(fname);
            if (lf != layout->fields.end() && lf->second.ty && tc_holds_list(lf->second.ty)) {
                // the copy of such a struct is refused by its own message: nothing to add about the field
                found = true;
            }
        }
        if (!found && !unknown_field_named) sema_err("struct literal for '" + sl->type_name + "' is missing field '" + fname + "' (write `" + fname +
                        ": value`, or give the field a default in the struct: `" + fname + ": T = 0;`)",
                        sl->loc.line, sl->loc.col);
    }
    // The struct type: prim=Void for registered (by-value) structs
    // (in the StructLayoutTable), prim=I64 for opaque handles (not in
    // the table). This matches bind_struct (prim=Void) for host-registered
    // structs and bind_handle (prim=I64) for opaque handles.
    Type st;
    st.prim = (structs && structs->count(sl->type_name)) ? Prim::Void : Prim::I64;
    st.struct_name = sl->type_name;
    e.ty = intern(st);
    return e.ty;
}

const Type* Checker::check_array_lit(Expr& e, ArrayLit* al, const Type* expected) {
    // Array literal `[ expr, expr, ... ]` (chunk c2). v1 does NOT infer array
    // types from elements - an ArrayLit requires a declared target type
    // (`expected`) at the let-init / arg site, which is the ONLY place this
    // node is legal. Sema's check_value/check_expr callers always thread a
    // declared `expected` for a typed let / a call argument / a return;
    // a bare `let x = [1,2,3];` (no annotation) reaches here with
    // expected==nullptr and is rejected. The declared type must be a fixed
    // array T[N] or a slice T[]; anything else (a scalar, a struct, void)
    // is a shape mismatch. Each element is checked against the declared
    // element type via check_value so the existing int-literal coercion
    // (adapt_int_lit) applies - `let arr: i32[3] = [1, 2, 3]` adopts i32.
    if (const Type* litems = tc_items(expected)) {
        // GA-LANG-14: a literal for a bounded list `T[..N]`. Valid local lets were rewritten away
        // by tc_rewrite_stmt, so only global initializers and errors reach here.
        const size_t n = al->repeat ? size_t(al->repeat) : al->elements.size();
        e.ty = expected;   // keep the declared type so no follow-up mismatch is reported
        if (n > litems->array_len) {
            sema_err(std::to_string(n) + " elements exceed the capacity of " + expected->to_string(),
                al->loc.line, al->loc.col);
            return e.ty;
        }
        if (!global_init_arraylits.count(al)) {
            sema_err("a list literal for a bounded list may only initialize a `let` statement or a `global`",
                al->loc.line, al->loc.col);
            return e.ty;
        }
        const Type* lelem = litems->elem.get();
        for (auto& el : al->elements) {
            const Type* got = check_value(el, lelem);
            warn_const_view_escape(*el, "a list");   // GA-SAFE-01b
            if (!types_compatible(lelem, got))
                sema_err("list element type mismatch (expected " + lelem->to_string() +
                    ", got " + got->to_string() + ")" + mismatch_hint(lelem, got, el.get()), el->loc.line, el->loc.col);
        }
        return e.ty;
    }
    if (!expected || !(expected->is_slice || expected->array_len > 0) || !expected->elem) {
        if (!expected) {
            sema_err("array literal needs an explicit type annotation (v1 does not infer array types from elements)",
                al->loc.line, al->loc.col);
        } else {
            sema_err("array literal requires a fixed-array or slice target type (got " +
                expected->to_string() + ")", al->loc.line, al->loc.col);
        }
        e.ty = err_type();
        return e.ty;
    }
    if (al->repeat) {
        // Repeat literal `[v; N]` (GA-LANG-16). Valid block-level lets were already
        // rewritten away by tc_rewrite_stmt, so only globals (baked at load) and
        // errors reach here.
        if (expected->is_slice) {
            sema_err("a repeat literal `[v; N]` needs a fixed-array type; declare "
                "`let a: T[N] = [v; N]` and use `a[..]`", al->loc.line, al->loc.col);
            e.ty = expected;   // keep the declared type so no follow-up mismatch is reported
            return e.ty;
        }
        if (al->repeat != expected->array_len) {
            sema_err("repeat count " + std::to_string(al->repeat) + " does not match the array length " +
                std::to_string(expected->array_len) + " of " + expected->to_string(), al->loc.line, al->loc.col);
            e.ty = expected;   // keep the declared type so no follow-up mismatch is reported
            return e.ty;
        }
        if (!global_init_arraylits.count(al)) {
            if (aggregate_cast_init == &e && type_contains_callable(expected->elem.get()))
                sema_err("a repeat literal `[v; N]` cannot initialize a local array whose elements hold a "
                    "function handle or lambda; write the elements out", al->loc.line, al->loc.col);
            else
                sema_err("a repeat literal `[v; N]` may only initialize a `let` statement or a `global` "
                    "(not a for-loop initializer or an expression)", al->loc.line, al->loc.col);
            e.ty = expected;   // keep the declared type so no follow-up mismatch is reported
            return e.ty;
        }
    }
    if (al->elements.empty()) {
        // v1 rejects an empty array literal outright (no type-inference
        // subsystem to recover the element type from a surrounding
        // context, and a zero-length fixed array T[0] is not a valid v1
        // shape). The declared type is present here, but the literal still
        // carries no elements to validate against, so reject for v1.
        sema_err("empty array literal needs a declared type and at least one element (v1 does not infer array types)",
            al->loc.line, al->loc.col);
        e.ty = err_type();
        return e.ty;
    }
    // v1 scope restriction (chunk c2): a FIXED-array ArrayLit may only
    // appear as the direct initializer of a `let`/`const`/`auto` binding -
    // the LetStmt init path sets aggregate_cast_init to point at the
    // init expr while it is being checked, so == &e identifies exactly
    // that position. A fixed array is a multi-word aggregate that v1's
    // call/return convention does NOT carry by value (words_for_type
    // returns 1 for a fixed array, truncating it; no hidden-pointer path
    // like a registered struct has), so a fixed-array ArrayLit used as a
    // call argument or a return value would silently miscompile. A
    // SLICE ArrayLit is fine in any position with a declared slice type
    // (codegen materializes its backing into a temp and yields
    // {rax=ptr, rdx=len}, which the existing 2-word slice arg / slice
    // return paths already handle). An ArrayLit as the base of an index /
    // a binary operand reaches here with expected==nullptr and is rejected
    // by the annotation check above.
    if (!expected->is_slice && aggregate_cast_init != &e &&
        struct_lit_array_init != &e && fixed_array_value_init != &e &&
        !global_init_arraylits.count(al)) {
        sema_err("a fixed-array array literal may only appear as a `let`/`const` "
            "initializer, struct literal field, call argument, or return value; "
            "use a slice `" + expected->elem->to_string() +
            "[]` if you need a dynamic view, or assign the literal to a local first",
            al->loc.line, al->loc.col);
    }
    const Type* elem_ty = expected->elem.get();
    if (!expected->is_slice) {
        // fixed array T[N]: requires EXACTLY N elements.
        if (!al->repeat && al->elements.size() != expected->array_len) {
            sema_err("array literal for " + expected->to_string() + " needs " +
                std::to_string(expected->array_len) + " elements, got " +
                std::to_string(al->elements.size()),
                al->loc.line, al->loc.col);
        }
    }
    const Expr* saved_struct_lit_array_init = struct_lit_array_init;
    const bool allow_nested_fixed_arr =
        !expected->is_slice &&
        (struct_lit_array_init == &e || fixed_array_value_init == &e) &&
        elem_ty->array_len > 0 && !elem_ty->is_slice;
    for (auto& el : al->elements) {
        const Expr* saved_fixed_array_value_init = fixed_array_value_init;
        struct_lit_array_init = allow_nested_fixed_arr ? el.get() : nullptr;
        fixed_array_value_init = nullptr;
        const Type* got = check_value(el, elem_ty);
        struct_lit_array_init = saved_struct_lit_array_init;
        fixed_array_value_init = saved_fixed_array_value_init;
        warn_const_view_escape(*el, "an array");   // GA-SAFE-01b
        if (!types_compatible(elem_ty, got))
            sema_err("array element type mismatch (expected " + elem_ty->to_string() +
                ", got " + got->to_string() + ")" + mismatch_hint(elem_ty, got, el.get()), el->loc.line, el->loc.col);
    }
    // Bake the declared array/slice Type onto ->ty so codegen knows the
    // shape (fixed-array extent vs. slice {ptr,len}) and the element type.
    e.ty = expected;
    return e.ty;
}

const Type* Checker::check_expr(Expr& e, const Type* expected, bool allow_struct_ret_call) {
    if (++check_depth > MAX_CHECK_DEPTH || safety::stack_exhausted()) {
        --check_depth;
        throw SemaError{"recursion depth exceeded (expression too deeply nested)", e.loc.line, e.loc.col};
    }
    struct DepthRestore { int& d; ~DepthRestore() { --d; } } dr{check_depth};
    // default: literals get expected type via adaptation where applicable
    if (auto* lit = ast_as<IntLit*>(&e)) {
        if (expected) adapt_int_lit(*lit, expected);
        if (!lit->ty) lit->ty = intern(make_prim(lit->is_char ? Prim::U8 : Prim::I64));   // 'A' is a u8 unless the context asks for another integer type
        if (lit->wide && lit->ty->prim != Prim::U64 && !defer_wide_check)
            sema_err(std::to_string(uint64_t(lit->v)) + " does not fit i64 (a decimal literal above 9223372036854775807 is only legal as u64)",
                     lit->loc.line, lit->loc.col);
        e.ty = lit->ty;
        return e.ty;
    }
    if (auto* lit = ast_as<FloatLit*>(&e)) {
        // `f` suffix is authoritative (f32); else adapt to expected or default f64
        if (lit->is_f32) lit->ty = intern(make_prim(Prim::F32));
        else if (expected && expected->prim == Prim::F32) lit->ty = intern(make_prim(Prim::F32));
        else lit->ty = intern(make_prim(Prim::F64));
        // GA-DIAG-05: a literal that rounds to infinity in f32 is an error, not a silent inf
        if (lit->ty->prim == Prim::F32 && std::isfinite(lit->v) && std::isinf(float(lit->v)))
            sema_err("the float literal does not fit f32 (largest f32 is about 3.4028e38): it would become infinity; "
                "use a smaller number, or make the variable f64", lit->loc.line, lit->loc.col);
        e.ty = lit->ty; return e.ty;
    }
    if (auto* lit = ast_as<BoolLit*>(&e)) { e.ty = lit->ty = &type_bool(); return e.ty; }
    if (auto* nl = ast_as<NullLit*>(&e)) {
        if (prog) prog->uses_gc_heap = true;
        if (expected && expected->is_gc_ref) {
            e.ty = nl->ty = expected;
        } else {
            e.ty = nl->ty = intern(make_gc_ref(nullptr));
        }
        return e.ty;
    }
    if (auto* ne = ast_as<NewExpr*>(&e)) return check_new_expr(e, ne, expected);
    if (auto* d = ast_as<DerefExpr*>(&e)) {
        const Type* bt = check_expr(*d->operand);
        if (!bt || !bt->is_gc_ref || !bt->elem) {
            sema_err("cannot dereference non-pointer type '" + (bt ? bt->to_string() : std::string("?")) + "'",
                d->loc.line, d->loc.col);
            e.ty = err_type();
            return e.ty;
        }
        e.ty = intern(*bt->elem);
        return e.ty;
    }
    if (auto* lit = ast_as<StringLit*>(&e)) return check_string_lit(e, lit, expected);
    if (auto* id = ast_as<Ident*>(&e)) {
        if (const Var* ov = lookup_local_var(id->name); ov && ov->from_outer_frame) {
            sema_err("lambda body references '" + id->name + "' from an enclosing frame without "
                "capturing it", id->loc.line, id->loc.col);
            e.ty = err_type(); return e.ty;
        }
        const Type* t = lookup_var(id->name);
        if (!t) {
            std::string why;
            if (script_slots && (script_slots->count(id->name) ||
                (!current_ns.empty() && script_slots->count(current_ns + "::" + id->name))))
                why = "; '" + id->name + "' is a function: call it as " + id->name + "(...), or write &" + id->name + " for a handle to it";
            else if (natives && natives->count(id->name) && id->name.compare(0, 8, "__ember_") != 0)
                why = "; '" + id->name + "' is a built-in function: call it as " + id->name + "(...)";
            else why = did_you_mean_var(id->name);
            sema_err("undefined name '" + id->name + "'" + why, id->loc.line, id->loc.col);   // repeats are dropped per function (dedupe_unknown_errors)
            e.ty = err_type(); return e.ty;
        }
        // Globals are keyed by QUALIFIED name everywhere downstream (codegen,
        // thin lowering, host layouts): canonicalize a global reference in
        // place (`v` inside namespace A -> `A::v`). A local keeps its name.
        if (!lookup_local_var(id->name)) {
            const std::string gk = global_key_in(id->name, current_gns);
            if (!gk.empty()) id->name = gk;
        }
        e.ty = t; return t;
    }
    // v1.0 Tier 2 (docs/planning/plan_FUNCTION_REFS.md §4.2): `&fn_name` takes a function handle.
    // The operand must be an Ident naming a script function of this module.
    // The handle IS the slot index, baked as an i64 literal — a COMPILE-TIME
    // reification, not a runtime value. We stash the slot on the AST node for
    // codegen; the first-class-ness lives at the CALL site (handle(args)), not here.
    if (auto* le = ast_as<LambdaExpr*>(&e)) {
        return check_lambda(*le);
    }
    if (auto* h = ast_as<FnHandleExpr*>(&e)) return check_fn_handle_expr(e, h);
    if (auto* c = ast_as<CallExpr*>(&e)) return check_call_expr(e, c, expected, allow_struct_ret_call);
    if (auto* b = ast_as<BinExpr*>(&e)) return check_bin_expr(e, b, expected);
    if (auto* u = ast_as<UnaryExpr*>(&e)) {
        // `-9223372036854775808`: the literal is 2^63 (wide) and its negation is
        // exactly INT64_MIN, a legal i64.
        if (u->op == UnaryExpr::Op::Neg)
            if (auto* wl = ast_as<IntLit*>(u->operand.get()); wl && wl->wide && wl->v == INT64_MIN) wl->wide = false;
        const Type* ot = check_expr(*u->operand, u->op == UnaryExpr::Op::Neg && expected && expected->is_float() ? expected : nullptr);
        if (is_err_ty(ot)) { e.ty = u->op == UnaryExpr::Op::Not ? &type_bool() : ot; return e.ty; }
        if (u->op == UnaryExpr::Op::Not) {
            if (!ot->is_bool() && !is_err_ty(ot)) sema_err("'!' requires bool", u->loc.line, u->loc.col);
            e.ty = &type_bool();
        } else if (u->op == UnaryExpr::Op::Neg) {
            if (!is_num_int(ot) && !ot->is_float()) sema_err("unary '-' requires numeric", u->loc.line, u->loc.col);
            e.ty = ot;
        } else { // BitNot
            if (!is_num_int(ot)) sema_err("'~' requires integer", u->loc.line, u->loc.col);
            e.ty = ot;
        }
        return e.ty;
    }
    if (auto* c = ast_as<CastExpr*>(&e)) return check_cast_expr(e, c);
    if (auto* t = ast_as<TernaryExpr*>(&e)) {
        const Type* ct = check_expr(*t->cond);
        if (!ct->is_bool() && !is_err_ty(ct)) sema_err(condition_text(*t->cond, "ternary"), t->loc.line, t->loc.col);
        // GA-LANG-06: the wanted type reaches both arms (`let d: i32 = c ? 42 : 7`).
        if (expected) { fold_narrow_const(t->then_e, expected); fold_narrow_const(t->else_e, expected); }
        const Type* tt = check_expr(*t->then_e, expected && (is_num_int(expected) || expected->is_float() || is_registered_struct(expected) || is_text(expected)) ? expected : nullptr, allow_struct_ret_call);
        const Type* et = check_expr(*t->else_e, tt, allow_struct_ret_call);
        if (is_text(et) && !is_text(tt) && is_literal_text(*t->then_e)) tt = retype_text(*t->then_e, et);   // `c ? "x" : name`
        if (is_err_ty(tt) || is_err_ty(et)) { e.ty = is_err_ty(tt) ? tt : et; return e.ty; }
        if (!tt->same(*et))
            sema_err("ternary branches must have same type (got " + tt->to_string() + " and " + et->to_string() + ")",
                t->loc.line, t->loc.col);
        // One rule on every back end: a conditional over arrays or structs hands back a copy of the chosen arm, which lives in the
        // function's frame (ThinIR, and the tree-walker's stack) next to the other copy. Over the per-frame budget that is an
        // error here, not a frame the ThinIR emitter refuses while the tree-walker accepts it.
        if (const int64_t w = frame_byte_width(*tt, structs); w > MAX_FRAME_BYTES)
            sema_err("a conditional expression over a " + std::to_string(w) + "-byte " + (tt->array_len > 0 ? "array" : "struct") +
                " copies the chosen value into the frame, over the per-frame budget (" + std::to_string(MAX_FRAME_BYTES) +
                " bytes); choose the element instead, e.g. `c ? ga[i] : gb[i]`, or use an if/else",
                t->loc.line, t->loc.col);
        e.ty = tt; return e.ty;
    }
    if (auto* a = ast_as<AssignExpr*>(&e)) return check_assign_expr(e, a);
    if (auto* s = ast_as<SizeofExpr*>(&e)) {
        std::function<void(Type&)> resolve_sizeof_enum = [&](Type& t) {
            if (t.array_len > 0 && t.elem) { resolve_sizeof_enum(*t.elem); return; }
            if (t.prim == Prim::Void && !t.struct_name.empty() && !t.is_slice && !t.is_gc_ref) {
                auto teit = typed_enum_backing.find(t.struct_name);   // sizeof(E) / sizeof(E[N]): the size of E's backing number
                if (teit != typed_enum_backing.end()) { t.prim = teit->second; t.enum_name = t.struct_name; t.struct_name.clear(); }
            }
        };
        if (s->ty) resolve_sizeof_enum(*s->ty);
        const Type* base = s->ty.get();
        while (base && base->array_len > 0 && base->elem) base = base->elem.get();
        int64_t size = s->ty ? frame_byte_width(*s->ty, structs) : -1;
        if (base && !base->struct_name.empty() && !base->is_slice && !base->is_gc_ref &&
            (!structs || !structs->count(base->struct_name))) {
            sema_err("unknown type '" + base->struct_name + "' in sizeof", s->loc.line, s->loc.col);
            e.ty = err_type(); return e.ty;
        } else if (size < 0 || size == INT64_MAX) {
            sema_err("invalid type in sizeof", s->loc.line, s->loc.col);
            e.ty = err_type(); return e.ty;
        }
        s->resolved = uint64_t(size);
        e.ty = intern(make_prim(Prim::U64)); return e.ty;
    }
    if (auto* o = ast_as<OffsetofExpr*>(&e)) {
        if (o->ty && is_payload_enum_type(o->ty.get())) {
            sema_err("offsetof is not supported on a payload enum type", o->loc.line, o->loc.col);
            e.ty = err_type(); return e.ty;
        } else if (tc::is_bounded(o->ty.get())) {
            sema_err("offsetof is not supported on a bounded list type", o->loc.line, o->loc.col);
            e.ty = err_type(); return e.ty;
        } else if (!o->ty->is_struct() || !structs || !structs->count(o->ty->struct_name)) {
            sema_err("unknown struct type '" + o->ty->to_string() + "' in offsetof", o->loc.line, o->loc.col);
            e.ty = err_type(); return e.ty;
        } else {
            auto& layout = structs->at(o->ty->struct_name);
            auto fit = layout.fields.find(o->field);
            if (fit == layout.fields.end()) {
                sema_err("struct '" + o->ty->struct_name + "' has no field '" + o->field + "'", o->loc.line, o->loc.col);
                e.ty = err_type(); return e.ty;
            }
            else o->resolved = uint64_t(fit->second.offset);
        }
        e.ty = intern(make_prim(Prim::U64)); return e.ty;
    }
    if (auto* ix = ast_as<IndexExpr*>(&e)) return check_index_expr(e, ix);
    if (auto* v = ast_as<ViewExpr*>(&e)) return check_view_expr(e, v);
    if (auto* fl = ast_as<FieldExpr*>(&e)) return check_field_expr(e, fl);
    if (auto* sl = ast_as<StructLit*>(&e)) return check_struct_lit(e, sl, expected);
    if (auto* al = ast_as<ArrayLit*>(&e)) return check_array_lit(e, al, expected);
    sema_err("codegen: expression node not yet supported by sema", e.loc.line, e.loc.col);
    e.ty = err_type(); return e.ty;
}

// Tier 1 static_assert(cond, "msg") — compile-time assertion (shared by the
// in-body check_stmt path and the top-level prog.static_asserts pass).
//
// By the time this runs, the constexpr-call pre-pass has already rewritten any
// constexpr fn calls in `cond` to IntLits and the enum-access pre-pass has
// already rewritten any EnumAccessExpr to IntLits, so `cond` is a tree of
// literals / BinExpr / UnaryExpr that try_eval_const_bool can fold (the
// comparison-operator folding added to try_eval_const_bool handles
// `1 + 1 == 2` and `square(7) == 49` shapes). The verdict:
//   - folds to true  -> elided (codegen emits nothing; a passing compile-time
//                       check costs zero, mirroring assert_eq_*'s elided path)
//   - folds to false -> sema compile error carrying `msg`
//   - doesn't fold   -> sema compile error ("condition must be a compile-time
//                       constant") — a runtime value is not a static assertion
// The cond is still type-checked first (it must be bool) so a type error
// surfaces with its own diagnostic instead of being masked as "non-const".
void Checker::check_static_assert(StaticAssertStmt& sa) {
    const size_t errs_before = errs.size();
    const Type* ct = check_expr(*sa.cond);
    tc_resolve_slot(sa.cond);   // GA-LANG-14: `cap(list)` folds
    if (is_err_ty(ct) || errs.size() > errs_before) return;
    if (!ct->is_bool()) {
        sema_err("static_assert condition must be bool (got " + ct->to_string() + ")",
            sa.cond->loc.line, sa.cond->loc.col);
        return;
    }
    bool result = false;
    FoldCastsScope fold_casts;
    if (try_eval_const_bool(*sa.cond, result, checked_arith_)) {
        if (!result) {
            sema_err("static_assert failed: " + sa.msg, sa.loc.line, sa.loc.col);
        }
        // true -> elided: nothing to record, codegen skips StaticAssertStmt
        // entirely (it produces no code in either statement walker).
    } else {
        sema_err("static_assert condition must be a compile-time constant",
            sa.cond->loc.line, sa.cond->loc.col);
    }
}

void Checker::check_stmt(Stmt& s, const Type* ret_ty, bool& returns) {
    if (++check_depth > MAX_CHECK_DEPTH || safety::stack_exhausted()) {
        --check_depth;
        throw SemaError{"recursion depth exceeded (statement too deeply nested)", s.loc.line, s.loc.col};
    }
    struct DepthRestore { int& d; ~DepthRestore() { --d; } } dr{check_depth};
    if (auto* ls = ast_as<LetStmt*>(&s)) {
        // V6-DoS mitigation: reject any local whose frame width exceeds the
        // per-frame byte budget BEFORE codegen emits a `sub rsp, <huge>`.
        // The confirmed exploit was `let a: u8[65536];` -> SIGSEGV (no cap).
        // Also catches V6-overflow (array_len so large byte_size wraps).
        if (ls->ty) {
            if (contains_void(ls->ty.get()))
                sema_err("local '" + ls->name + "' cannot have void type", ls->loc.line, ls->loc.col);
            int64_t w = frame_byte_width(*ls->ty, structs);
            if (w > MAX_FRAME_BYTES) {
                sema_err("local '" + ls->name + "' frame size (" + std::to_string(w) +
                    " bytes) exceeds the per-frame budget (" + std::to_string(MAX_FRAME_BYTES) +
                    " bytes); reduce the array/struct size",
                    ls->loc.line, ls->loc.col);
            }
            // enum name used as a let type is a v1 error (docs/planning/plan_ENUMS.md Section 4.5):
            // enums are untyped (their values ARE i32). The hook the typed-enum
            // upgrade (Tier 2) flips from reject to accept.
            check_type_not_enum(ls->ty.get(), ls->loc);
        }
        if (!ls->init) {
            // K1/F3: a zero-filled fn handle is slot 0 - a forged handle to
            // whatever function happens to be first, callable with this
            // type's (unrelated) recorded signature. Handles/lambdas (also
            // inside structs/arrays) must be explicitly initialized.
            if (ls->ty && type_contains_callable(ls->ty.get()))
                sema_err("local '" + ls->name + "' of type " + ls->ty->to_string() + " holds a function "
                    "handle/lambda and must be initialized", ls->loc.line, ls->loc.col);
            // no initializer (parser only allows this for explicitly-typed
            // let/const, never auto): declare at the stated type, default
            // zero-filled by codegen.
            account_local_frame_bytes(ls->name, ls->ty.get(), ls->loc);
            if (ls->name.rfind("__tc$", 0) != 0) tc_reject_list_holder(ls->ty.get(), "local '" + ls->name + "'", ls->loc);
            declare(ls->name, intern(*ls->ty), ls->is_const, false, ls->loc, nullptr, false, ls, nullptr);
            return;
        }
        // Pass the declared type as `expected` (when there is one) so the
        // initializer can adapt to it - the same "expected flows into
        // check_expr" idiom BinExpr/CallExpr args already use for literal
        // adaptation (numeric literals) and, with this change, string
        // literals too (see StringLit's check_expr case below). Previously
        // this always passed nullptr, which is why `let x: string = "lit";`
        // couldn't work even in principle - the literal never saw what type
        // was wanted.
        // #20: `let g: fn(Args)->Ret = <lambda>` — upgrade the declared fn-
        // handle type to is_lambda (16 bytes) so the 16-byte lambda value
        // {slot, env_ptr} fits + g(...) dispatches as a lambda call. The
        // upgrade is on ls->ty (the shared_ptr), permanent for this binding.
        if (!ls->is_auto && ls->ty && ls->ty->is_fn_handle && ls->ty->has_recorded_sig &&
            ls->init && ast_as<LambdaExpr*>(ls->init.get())) {
            auto* le = ast_as<LambdaExpr*>(ls->init.get());
            if (le->ret && ls->ty->recorded_ret && ls->ty->recorded_ret->same(*le->ret) &&
                ls->ty->recorded_params.size() == le->params.size()) {
                bool sig_match = true;
                for (size_t j = 0; j < le->params.size(); ++j)
                    if (!ls->ty->recorded_params[j]->same(*le->params[j].ty)) { sig_match = false; break; }
                if (sig_match) {
                    ls->ty->is_fn_handle = false;
                    ls->ty->is_lambda = true;
                }
            }
        }
        const Type* expected_ty = ls->is_auto ? nullptr : intern(*ls->ty);
        const Expr* saved_aggregate_cast_init = aggregate_cast_init;
        aggregate_cast_init = ls->init.get();
        // GA-LANG-14: a compiler temp of a list desugar (`__tc$..`) never surfaces its own name; a
        // void / undefined initializer is reported once, at the user's argument.
        const bool tc_tmp = ls->name.rfind("__tc$", 0) == 0;
        const size_t tc_errs_before = errs.size();
        const Type* adopt_ty = nullptr;   // GA-LANG-16: `for (i in 0..n)`: the literal end takes n's type
        if (!ls->adopt_from.empty() && ls->is_auto && ast_as<IntLit*>(ls->init.get()))
            adopt_ty = lookup_var(ls->adopt_from);
        const Type* init_ty = expected_ty ? check_value(ls->init, expected_ty, true)
                                          : check_expr(*ls->init, adopt_ty, true);
        if (ls->range_bound && init_ty && !(is_num_int(init_ty) && !init_ty->is_bool()))
            sema_err("the end of a for range must be an integer (got " + init_ty->to_string() +
                     "); use `for (let mut x = ...; x < end; x += 1)` for other types",
                     ls->init->loc.line, ls->init->loc.col), init_ty = err_type();   // no second message from the generated `i < end`
        if (ls->range_var && init_ty && !(is_num_int(init_ty) && !init_ty->is_bool()))
            sema_err("the start of a for range must be an integer (got " + init_ty->to_string() +
                     "); use `for (let mut x = ...; x < end; x += 1)` for other types",
                     ls->init->loc.line, ls->init->loc.col), init_ty = err_type();
        if (ls->is_auto) tc_swap(ls->init);   // GA-LANG-14: a handled len / cap builtin call
        aggregate_cast_init = saved_aggregate_cast_init;
        if (tc_tmp && ls->is_auto && contains_void(init_ty)) {
            if (errs.size() == tc_errs_before)
                sema_err("this expression has no value (type void)", ls->init->loc.line, ls->init->loc.col);
            init_ty = intern(type_i64());   // recovery type: no cascade through the generated index/cast uses
        }
        const Type* decl_ty;
        if (ls->tc_list_local && expected_ty && init_ty && init_ty->is_slice) init_ty = expected_ty;   // the view of the hidden place IS the reference
        if (ls->is_auto) {
            decl_ty = init_ty;
            if (decl_ty && decl_ty->is_gc_ref && !decl_ty->elem)
                sema_err("cannot infer pointer type from 'null'; add an explicit type annotation (e.g. let p: *T = null;)",
                    ls->loc.line, ls->loc.col);
        } else {
            decl_ty = expected_ty;
            if (tc_tmp && (ls->name[5] == 'k' || ls->name[5] == 'x') && decl_ty && decl_ty->is_slice && ls->init) {
                if (auto* sl = ast_as<const StringLit*>(ls->init.get()); sl && sl->s.size() > 255)
                    sema_err("a key of a map can have 255 bytes, this literal has " + std::to_string(sl->s.size()), ls->init->loc.line, ls->init->loc.col);
            }
            if (!types_compatible(decl_ty, init_ty) && tc_tmp && (ls->name[5] == 'k' || ls->name[5] == 'x') && decl_ty && decl_ty->is_slice && init_ty)
                sema_err("the key of this map is a text (u8[]), got " + init_ty->to_string() +
                    (init_ty->to_string() == "string" ? ": a string handle is not a key; the keys are texts, write the key as a literal or take it from a u8[]" : ""),
                    ls->loc.line, ls->loc.col);
            else if (!types_compatible(decl_ty, init_ty) && tc_tmp && ls->name[5] == 'v' && decl_ty && decl_ty->is_slice && init_ty)
                // the value of a `map[K]string` entry (no other list or map holds a slice)
                sema_err("the text of a map entry is a u8[] (a literal, a view `buf[..]` of a buffer, or the text of a map), got " + init_ty->to_string() +
                    (init_ty->to_string() == "string" ? ": a string handle (an f-string, `a + b`) is not a text of a map; build the text in a `u8[..N]` and write `m[k] = buf[..];`" : "") +
                    " (u8[] = " + init_ty->to_string() + ")",
                    ls->loc.line, ls->loc.col);
            else if (!types_compatible(decl_ty, init_ty) && decl_ty && !decl_ty->struct_name.empty() && is_enum_name(decl_ty->struct_name) &&
                     !is_typed_enum(decl_ty->struct_name))
                { /* an untyped enum as the type of a `let` was reported once above; no mismatch behind it */ }
            else if (!types_compatible(decl_ty, init_ty))
                sema_err(((tc_tmp && (ls->name[5] == 'e' || ls->name[5] == 'v')) ? "list element type mismatch (" :
                          (tc_tmp && ls->name[5] == 'x') ? "the index, count or key here has the wrong type (" : "let type mismatch (") + decl_ty->to_string() +
                    " = " + init_ty->to_string() + ")" + mismatch_hint(decl_ty, init_ty, ls->init.get()),
                    ls->loc.line, ls->loc.col);
        }
        if (contains_void(decl_ty))
            sema_err("local '" + ls->name + "' cannot have void type", ls->loc.line, ls->loc.col);
        // iterable() hook (Tier 1, array case): if this local is initialized
        // from array_new(esz, ...) — or aliased from a var that was — tag it
        // with the inferred element type so a later `for (x in this_var)` can
        // type its loop variable and pick the array_get_* variant. A bare
        // `let b = a;` where `a` is an array handle propagates the tag.
        const Type* arr_elem = infer_array_elem_ty_from_init(ls->init.get());
        if (!arr_elem) {
            if (auto* id = ast_as<const Ident*>(ls->init.get())) {
                if (const Var* v = lookup_local_var(id->name)) arr_elem = v->array_elem_ty;
            }
        }
        account_local_frame_bytes(ls->name, decl_ty, ls->loc);
        if (ls->name.rfind("__tc$", 0) != 0) tc_reject_list_holder(decl_ty, "local '" + ls->name + "'", ls->loc);
        if (decl_ty && decl_ty->list_ref && !ls->tc_list_local)
            sema_err("a list parameter cannot be stored in '" + ls->name + "' (it would be a second name for the same list): use the list by "
                "its own name, or write the type to make a copy of the elements (`let " + ls->name + ": " + decl_ty->to_string() + " = ...;`)",
                ls->loc.line, ls->loc.col);
        bool has_const_int = false;
        int64_t const_int_val = 0;
        if (ls->const_kw && ls->init) {
            int64_t lo = 0, hi = 0;
            if (int_type_range(decl_ty, lo, hi) && try_eval_const_index(*ls->init, const_int_val) &&
                const_int_val >= lo && const_int_val <= hi) {
                has_const_int = true;
            }
        }
        const std::string let_cv = (decl_ty && decl_ty->is_slice) ? const_view_source(*ls->init) : std::string();
        declare(ls->name, decl_ty, ls->is_const,
                is_local_view_value(decl_ty, *ls->init) || is_local_array_view(*ls->init), ls->loc,
                arr_elem, decl_ty && decl_ty->is_lambda &&
                          is_by_ref_capturing_lambda(*ls->init), ls, nullptr);
        if (Var* nv = lookup_local_var(ls->name)) {
            nv->has_const_int = has_const_int;
            nv->const_int_val = const_int_val;
            if (!let_cv.empty()) nv->const_view_of = let_cv;
            else if (ls->init) collect_const_view_agg(*nv, *ls->init);
        }
        return;
    }
    if (auto* sa = ast_as<StaticAssertStmt*>(&s)) {
        check_static_assert(*sa);
        return;
    }
    if (auto* es = ast_as<ExprStmt*>(&s)) { check_expr(*es->expr); tc_swap(es->expr); return; }
    if (auto* rs = ast_as<ReturnStmt*>(&s)) {
        returns = true;
        if (rs->value) {
            const Expr* saved_fixed_array_value_init = fixed_array_value_init;
            fixed_array_value_init = (ret_ty && ret_ty->array_len > 0 && !ret_ty->is_slice) ? rs->value.get() : nullptr;
            const Type* vt = check_value(rs->value, ret_ty, true);
            fixed_array_value_init = saved_fixed_array_value_init;
            const bool ret_list = ret_ty && tc::is_growable(ret_ty);   // already refused where the function is declared: one message
            if (vt && vt->list_ref && !ret_list)
                sema_err("a list parameter cannot be returned: the caller already has the list", rs->loc.line, rs->loc.col);
            else if (ret_ty && !ret_list && !types_compatible(ret_ty, vt))
                sema_err("return type mismatch (got " + vt->to_string() + ", fn returns " + ret_ty->to_string() + ")" +
                    mismatch_hint(ret_ty, vt, rs->value.get()), rs->loc.line, rs->loc.col);
            if (is_local_view_value(vt, *rs->value)) {
                if (vt->is_slice && is_map_view(*rs->value))
                    sema_err(std::string("cannot return a key or a text of a map") + MAP_VIEW_WHY, rs->loc.line, rs->loc.col);
                else
                sema_err("cannot return a slice/view derived from a stack local"
                    + std::string(vt->is_slice ? "" : " (inside an aggregate)") + HINT_STACK_SLICE,
                    rs->loc.line, rs->loc.col);
            }
            if (const std::string cv = const_view_source(*rs->value); !cv.empty())   // GA-SAFE-01b
                sema_warn("const data escapes as a mutable slice ('" + cv + "' is const)",
                    rs->value->loc.line, rs->value->loc.col);
            if (vt && vt->is_lambda)
                report_lambda_env_escape(*rs->value, "returned from a function");
            // A struct-returning function's `return` value may be (a) a bare
            // local (codegen copies its bytes through the hidden return
            // pointer), (b) a call to a function with the SAME struct return
            // type (forwarding this function's own incoming hidden pointer -
            // supports multi-hop chains, e.g. return relay(...);), or (c) a
            // struct literal of the return type (codegen materializes it into
            // a compiler-hidden temp frame slot, then copies that temp's
            // bytes through the hidden return pointer). A struct literal of a
            // MISMATCHED struct is rejected by types_compatible above and never
            // reaches here; any other aggregate expression (e.g. a field
            // access) has no destination address codegen can use and stays
            // rejected.
        } else if (ret_ty && !ret_ty->is_void()) {
            sema_err("non-void function must return a value", rs->loc.line, rs->loc.col);
        }
        return;
    }
    if (auto* is = ast_as<IfStmt*>(&s)) {
        // The whole else-if chain in one loop (else_if_next): the statement
        // returns iff every arm's then-block returns AND the chain ends in a
        // plain else block that returns (the recursive form computed
        // t_ret && e_ret per arm, which is the same conjunction).
        bool all_ret = true, has_final_else = false;
        for_each_if_arm(*is, [&](IfStmt& arm) {
            const Type* ct = check_expr(*arm.cond);
            if (!ct->is_bool() && !is_err_ty(ct))
                sema_err(arm.assert_if ? "assert needs a bool condition (got " + ct->to_string() + "); write a comparison, like `assert(n != 0);`"
                                       : condition_text(*arm.cond, "if"), arm.loc.line, arm.loc.col);
            warn_set_in_condition(*arm.cond, "if");
            push_scope();
            bool t_ret = false;
            check_block(arm.then_b, ret_ty, t_ret);
            pop_scope();
            all_ret = all_ret && t_ret;
        }, [&](Block& eb) {
            has_final_else = true;
            bool e_ret = false;
            push_scope(); check_block(eb, ret_ty, e_ret); pop_scope();
            all_ret = all_ret && e_ret;
        });
        returns = has_final_else && all_ret;
        return;
    }
    if (auto* ws = ast_as<WhileStmt*>(&s)) {
        const Type* ct = check_expr(*ws->cond);
        if (!ct->is_bool() && !is_err_ty(ct)) sema_err(condition_text(*ws->cond, "while"), ws->loc.line, ws->loc.col);
        warn_set_in_condition(*ws->cond, "while");
        ++loop_depth; push_scope(); bool r=false; check_block(ws->body, ret_ty, r); pop_scope(); --loop_depth;
        return; // while doesn't guarantee return (condition may be false first)
    }
    if (ast_as<BreakStmt*>(&s)) {
        if (loop_depth == 0 && switch_depth == 0)
            sema_err("break is only valid inside a loop or switch", s.loc.line, s.loc.col);
        return;
    }
    if (ast_as<ContinueStmt*>(&s)) {
        if (loop_depth == 0)
            sema_err("continue is only valid inside a loop", s.loc.line, s.loc.col);
        return;
    }
    if (auto* bs = ast_as<BlockStmt*>(&s)) {
        push_scope(); check_block(bs->block, ret_ty, returns); pop_scope(); return;
    }
    if (auto* ds = ast_as<DeferStmt*>(&s)) {
        // Cleanup runs while this lexical Block's locals remain live, so the
        // ordinary left-to-right declaration-before-use and scope lookup are
        // sufficient. The expression result is discarded.
        check_expr(*ds->expr);
        return;
    }
    if (auto* dl = ast_as<DeleteStmt*>(&s)) {
        if (prog) prog->uses_gc_heap = true;
        const Type* dt = check_expr(*dl->expr);
        if (auto* dix = ast_as<IndexExpr*>(dl->expr.get()); dix && dix->tc_list && (!dt || !dt->is_gc_ref))
            sema_err("`delete` frees a GC pointer; to take an entry out of a list or map write remove(the list or map, the index or key)",
                dl->loc.line, dl->loc.col);
        else if (!dt || !dt->is_gc_ref)
            sema_err("'delete' requires a GC heap pointer (*T), got '" +
                (dt ? dt->to_string() : std::string("?")) + "'", dl->loc.line, dl->loc.col);
        return;
    }
    if (auto* fs = ast_as<ForStmt*>(&s)) {
        ++loop_depth;
        push_scope();
        if (fs->init) check_stmt(*fs->init, ret_ty, returns);
        if (fs->init && fs->init->range_var == 2) {   // `a..=MAX` would wrap and never end
            const Var* rv = lookup_local_var(fs->init->name);
            auto* rc = ast_as<BinExpr*>(fs->cond.get());
            auto* rl = rc ? ast_as<IntLit*>(rc->rhs.get()) : nullptr;
            if (rv && rv->ty && rl) {
                int64_t mx = INT64_MAX;
                switch (rv->ty->prim) {
                case Prim::I8: mx = 127; break; case Prim::I16: mx = 32767; break; case Prim::I32: mx = INT32_MAX; break;
                case Prim::U8: mx = 255; break; case Prim::U16: mx = 65535; break; case Prim::U32: mx = int64_t(UINT32_MAX); break;
                default: break;
                }
                if (rl->v >= mx && rv->ty->prim != Prim::U64)
                    sema_err("`" + fs->init->name + " in ..=" + std::to_string(rl->v) + "` never ends: " + rv->ty->to_string() +
                             " cannot go past " + std::to_string(mx) + ", so the counter wraps around; write `..` with a bigger type, "
                             "or end the range one lower", rl->loc.line, rl->loc.col);
            }
        }
        if (fs->cond) { const Type* ct = check_expr(*fs->cond); if(!ct->is_bool() && !is_err_ty(ct)) sema_err("for cond must be bool", fs->loc.line, fs->loc.col); }
        if (fs->step) check_expr(*fs->step);
        bool r=false; check_block(fs->body, ret_ty, r);
        pop_scope();
        --loop_depth;
        return;
    }
    if (auto* ds = ast_as<DoWhileStmt*>(&s)) {
        ++loop_depth;
        push_scope(); bool r=false; check_block(ds->body, ret_ty, r); pop_scope();
        --loop_depth;
        if (ds->cond) { const Type* ct = check_expr(*ds->cond); if(!ct->is_bool() && !is_err_ty(ct)) sema_err("do-while cond must be bool", ds->loc.line, ds->loc.col); }
        return;
    }
    if (auto* fe = ast_as<ForEachStmt*>(&s)) {
        // for (x in iter): the iterable() hook (Tier 1). Two iterable kinds:
        //   1. a slice T[]              -> x gets the slice's element type
        //   2. an array<T> handle (i64) -> x gets the inferred element type
        //      (u8/f32/i64 from the array_new elem_size), and codegen lowers
        //      this to array_length(h) + array_get_*(h, i). The handle must be
        //      PROVABLY from the array extension (an inline array_new call or a
        //      var tagged at its `let`); a bare i64 that isn't a known array
        //      handle is rejected so a typo like `for (x in 42)` stays an error.
        const Type* iter_ty = check_expr(*fe->iter);
        const Type* elem_ty = nullptr;
        if (!fe->var2.empty()) {   // `for (a, b in x)`: a list or a map named by a variable path was rewritten before this point
            sema_err("a loop with two variables, `for (" + fe->var + ", " + fe->var2 + " in ...)`, walks a map (key, value) or a list "
                "(index, element) that is named by a variable path, like `for (k, v in table)`; for this iterable write `for (" + fe->var2 + " in ...)`",
                fe->iter->loc.line, fe->iter->loc.col);
            elem_ty = &type_i64();
        } else if (iter_ty && iter_ty->is_slice) {
            elem_ty = iter_ty->elem.get();
            if (!elem_ty) elem_ty = &type_i64();  // fallback
        } else if (iter_ty && iter_ty->prim == Prim::I64 && !iter_ty->is_fn_handle && iter_ty->struct_name.empty()) {
            // array<T> handle path: infer the element type, else reject.
            elem_ty = infer_iterable_array_elem_ty(*fe->iter);
            if (!elem_ty) {
                sema_err("for-each iterable must be a slice, array handle, or map/host collection handle (got "
                    + iter_ty->to_string() + "); if this is an array handle, declare it from array_new so its element type is known",
                    fe->iter->loc.line, fe->iter->loc.col);
                elem_ty = &type_i64();  // continue checking the body with a fallback
            } else if (const HostIterEntry* he = host_iter_by_tag(elem_ty)) {
                // Map / host collection: elem type from the descriptor; codegen
                // lowers via the descriptor's len/get natives.
                elem_ty = intern(make_prim(he->d.elem_prim));
                fe->array_elem_ty = elem_ty;
                fe->kind = he->d.ctor_native == "map_new" ? IterableKind::Map : IterableKind::Host;
                fe->len_native = he->d.len_native;
                fe->get_native = he->d.get_native;
            } else {
                fe->kind = IterableKind::Array;
                fe->array_elem_ty = elem_ty;  // codegen reads this for the array branch
            }
        } else if (iter_ty && (tc_items(iter_ty) || (iter_ty->array_len > 0 && !iter_ty->is_slice))) {
            sema_err("for-each over a bounded list or fixed array needs a variable path (e.g. `for (x in pool)`); "
                "assign the expression to a local first", fe->iter->loc.line, fe->iter->loc.col);
            elem_ty = &type_i64();
        } else {
            sema_err("for-each iterable must be a slice, array handle, or map/host collection handle (got "
                + (iter_ty ? iter_ty->to_string() : std::string("?")) + ")",
                fe->iter->loc.line, fe->iter->loc.col);
            elem_ty = &type_i64();  // fallback so the body still type-checks
        }
        ++loop_depth;
        push_scope();
        // F7: an element of a stack-backed iterable that itself holds a
        // slice (a slice/struct element) may point at this frame.
        declare(fe->var, elem_ty, false, is_local_view_value(elem_ty, *fe->iter), fe->loc);
        if (!fe->var2.empty()) declare(fe->var2, elem_ty, false, false, fe->loc);
        bool r = false;
        check_block(fe->body, ret_ty, r);
        pop_scope();
        --loop_depth;
        return;
    }
    if (auto* sw = ast_as<SwitchStmt*>(&s)) {
        const Type* subj_ty = check_expr(*sw->subject);
        if (!is_num_int(subj_ty) && !subj_ty->is_bool())
            sema_err("switch subject must be an integer or bool (got " + subj_ty->to_string() + ")",
                sw->loc.line, sw->loc.col);
        bool seen_default = false;
        std::vector<int64_t> sw_covered;
        PatCover sw_cover; bool sw_new_form = false;
        std::vector<bool> sw_arm_returns, sw_arm_empty;
        ++switch_depth;
        for (auto& c : sw->cases) {
            if (c.is_default) {
                if (seen_default) sema_err("switch has more than one 'default' case", sw->loc.line, sw->loc.col);
                seen_default = true;
            } else {
                // case values must be compile-time constants (codegen compares
                // against them directly, no general constant-folding pass).
                check_pat_items(c.value, c.value_hi, c.alts, subj_ty, false, false, sw_cover, sw_covered, sw_new_form);
            }
            push_scope();
            bool r = false;
            check_block(c.body, ret_ty, r);
            pop_scope();
            sw_arm_returns.push_back(r && !block_breaks_out(c.body));
            sw_arm_empty.push_back(c.body.stmts.empty());
            if (!c.body.stmts.empty()) {
                const Stmt* last = last_stmt_through_blocks(c.body);
                if (last && !stmt_never_falls_through(last))
                    sema_err("nonempty switch case must end with break, continue, or return (or an if/else whose "
                        "branches all end that way); implicit fallthrough is not allowed",
                        last->loc.line, last->loc.col);
            }
        }
        --switch_depth;
        bool sw_full = false;
        if (!seen_default) {
            warn_nonexhaustive(subj_ty, sw_covered, false, sw->loc.line, sw->loc.col);
            if (sw_new_form) {
                const std::string gaps = uncovered_ints(subj_ty, sw_cover, sw_full);
                if (!gaps.empty())
                    sema_warn("switch on " + subj_ty->to_string() + " does not handle " + gaps + "; add a default", sw->loc.line, sw->loc.col);
            }
        }
        // A switch with a `default` whose every arm returns ends the function. An
        // empty arm falls into the next one, so it only needs the next to return;
        // an empty LAST arm falls out of the switch.
        returns = false;
        nonret_stmt = nullptr;
        if (!seen_default && !sw_full && !sw_arm_returns.empty()) {
            bool all_ret = true;
            for (size_t i = 0; i < sw_arm_returns.size(); ++i) {
                if (sw_arm_empty[i]) { if (i + 1 == sw_arm_returns.size()) all_ret = false; continue; }
                if (!sw_arm_returns[i]) { all_ret = false; break; }
            }
            if (all_ret) { nonret_hint = nonret_text(subj_ty, sw_covered, sw_cover, false); nonret_stmt = &s; }
        }
        if ((seen_default || sw_full) && !sw_arm_returns.empty()) {
            bool all = true;
            for (size_t i = 0; i < sw_arm_returns.size(); ++i) {
                if (sw_arm_empty[i]) { if (i + 1 == sw_arm_returns.size()) all = false; continue; }
                if (!sw_arm_returns[i]) { all = false; break; }
            }
            if (all) { returns = true; ++soft_ret_count; }
        }
        return;
    }
    if (auto* ms = ast_as<MatchStmt*>(&s)) {
        const Type* subj_ty = check_expr(*ms->subject);
        if (is_payload_enum_type(subj_ty)) {
            // GA-LANG-13: exhaustive match on a payload enum (tagged union).
            if (!structs || !structs->count(subj_ty->struct_name) || !structs->at(subj_ty->struct_name).is_payload_enum) {
                sema_err("payload enum '" + subj_ty->struct_name + "' has no valid layout", ms->loc.line, ms->loc.col);
                return;
            }
            const StructLayout& layout = structs->at(subj_ty->struct_name);
            bool seen_wildcard = false;
            bool unguarded_wild = false;
            bool all_arms_return = !ms->arms.empty();
            std::unordered_set<std::string> covered_variants;
            for (auto& arm : ms->arms) {
                const PayloadVariantLayout* vl = nullptr;
                if (arm.is_wildcard) {
                    if (seen_wildcard) sema_err("match has more than one '_' wildcard arm", ms->loc.line, ms->loc.col);
                    seen_wildcard = true;
                } else {
                    if (!arm.has_struct_pat) {
                        if (auto* sl = ast_as<StructLit*>(arm.pattern.get());
                            sl && sl->fields.empty() && !arm.pattern_hi && arm.alts.empty()) {
                            arm.has_struct_pat = true;
                            arm.struct_pat.struct_name = sl->type_name;
                            arm.pattern.reset();
                        } else {
                            sema_err("invalid match pattern for payload enum '" + subj_ty->struct_name + "'",
                                ms->loc.line, ms->loc.col);
                        }
                    }
                    if (arm.has_struct_pat) {
                        std::string penum, pvar;
                        if (!split_payload_type_variant(arm.struct_pat.struct_name, penum, pvar) ||
                            penum != subj_ty->struct_name) {
                            sema_err("match pattern '" + arm.struct_pat.struct_name +
                                "' does not match payload enum '" + subj_ty->struct_name + "'",
                                ms->loc.line, ms->loc.col);
                        } else {
                            vl = layout.find_variant(pvar);
                            if (!vl) {
                                std::vector<std::string> vn;
                                for (const auto& v : layout.variants) vn.push_back(v.name);
                                sema_err("enum '" + penum + "' has no variant '" + pvar + "'" + did_you_mean(pvar, vn),
                                    ms->loc.line, ms->loc.col);
                            } else {
                                for (auto& spf : arm.struct_pat.fields) {
                                    const PayloadVariantFieldLayout* vf = vl->find_field(spf.name);
                                    if (!vf) {
                                        sema_err("variant '" + penum + "::" + pvar + "' has no field '" + spf.name + "'",
                                            ms->loc.line, ms->loc.col);
                                    } else if (spf.literal) {
                                        const Type* pt = check_expr(*spf.literal, vf->ty);
                                        if (!pt->same(*vf->ty) && !(is_num_int(pt) && is_num_int(vf->ty)))
                                            sema_err("variant pattern field '" + spf.name + "' type mismatch (field is " +
                                                vf->ty->to_string() + ", pattern is " + pt->to_string() + ")",
                                                spf.literal->loc.line, spf.literal->loc.col);
                                    }
                                }
                                if (!arm.guard) covered_variants.insert(vl->name);
                            }
                        }
                    }
                }
                push_scope();
                if (vl) {
                    for (auto& spf : arm.struct_pat.fields) {
                        if (!spf.literal) {
                            const PayloadVariantFieldLayout* vf = vl->find_field(spf.name);
                            if (vf) declare(spf.name, vf->ty, false, is_local_view_value(vf->ty, *ms->subject), ms->loc);
                        }
                    }
                }
                if (arm.guard) {
                    const Type* gt = check_expr(*arm.guard);
                    if (!gt->is_bool())
                        sema_err("match guard must be a bool expression (got " + gt->to_string() + ")",
                            arm.guard->loc.line, arm.guard->loc.col);
                }
                bool r = false;
                check_block(arm.body, ret_ty, r);
                pop_scope();
                if (!r || block_breaks_out(arm.body)) all_arms_return = false;
                if (arm.is_wildcard && !arm.guard) unguarded_wild = true;
            }
            bool exhaustive = unguarded_wild;
            if (!exhaustive) {
                std::string missing;
                for (const auto& v : layout.variants) {
                    if (!covered_variants.count(v.name)) {
                        if (!missing.empty()) missing += ", ";
                        missing += subj_ty->struct_name + "::" + v.name;
                    }
                }
                if (missing.empty()) {
                    exhaustive = true;
                } else {
                    sema_err("non-exhaustive match on payload enum '" + subj_ty->struct_name +
                        "': missing variant(s) " + missing + "; add the missing arm(s) or a '_' wildcard",
                        ms->loc.line, ms->loc.col);
                }
            }
            returns = false;
            if (all_arms_return && exhaustive) { returns = true; ++soft_ret_count; }
            return;
        }
        // Tier 1 struct destructure: the subject can be a struct (for struct
        // patterns) OR an int/bool (for literal patterns). A match with struct
        // patterns requires a struct subject; a match with literal patterns
        // requires int/bool.
        bool has_struct_pat = false;
        for (auto& arm : ms->arms) if (arm.has_struct_pat) { has_struct_pat = true; break; }
        if (has_struct_pat) {
            // struct destructure match: subject must be a struct
            if (subj_ty->struct_name.empty())
                sema_err("match with struct patterns requires a struct subject (got " + subj_ty->to_string() + ")",
                    ms->loc.line, ms->loc.col);
        } else {
            if (!is_num_int(subj_ty) && !subj_ty->is_bool())
                sema_err("match subject must be an integer or bool (got " + subj_ty->to_string() + ")",
                    ms->loc.line, ms->loc.col);
        }
        bool seen_wildcard = false;
        std::vector<int64_t> ms_covered;
        PatCover ms_cover; bool ms_new_form = false;
        bool unguarded_wild = false;
        bool all_arms_return = !ms->arms.empty();
        for (auto& arm : ms->arms) {
            if (arm.is_wildcard) {
                if (seen_wildcard) sema_err("match has more than one '_' wildcard arm", ms->loc.line, ms->loc.col);
                seen_wildcard = true;
            } else if (arm.has_struct_pat) {
                // Tier 1 struct destructure: type-check the pattern against the subject struct.
                // Look up the struct layout.
                if (structs && structs->count(arm.struct_pat.struct_name)) {
                    const auto& layout = structs->at(arm.struct_pat.struct_name);
                    // Verify the pattern's struct name matches the subject's struct type.
                    if (subj_ty->struct_name != arm.struct_pat.struct_name) {
                        sema_err("match struct pattern '" + arm.struct_pat.struct_name +
                            "' does not match subject type '" + subj_ty->to_string() + "'",
                            ms->loc.line, ms->loc.col);
                    }
                    for (auto& spf : arm.struct_pat.fields) {
                        auto fit = layout.fields.find(spf.name);
                        if (fit == layout.fields.end()) {
                            sema_err("struct '" + arm.struct_pat.struct_name + "' has no field '" + spf.name + "'",
                                ms->loc.line, ms->loc.col);
                        } else if (spf.literal) {
                            // field: literal — type-check the literal against the field type
                            const Type* pt = check_expr(*spf.literal, fit->second.ty);
                            if (!pt->same(*fit->second.ty) && !(is_num_int(pt) && is_num_int(fit->second.ty)))
                                sema_err("struct pattern field '" + spf.name + "' type mismatch (field is " +
                                    fit->second.ty->to_string() + ", pattern is " + pt->to_string() + ")",
                                    spf.literal->loc.line, spf.literal->loc.col);
                        }
                        // else: capture-only — the field is bound as a local in the arm body scope.
                    }
                } else {
                    sema_err("match struct pattern references unknown struct '" + arm.struct_pat.struct_name + "'",
                        ms->loc.line, ms->loc.col);
                }
            } else {
                check_pat_items(arm.pattern, arm.pattern_hi, arm.alts, subj_ty, arm.guard != nullptr, true,
                                ms_cover, ms_covered, ms_new_form);
            }
            push_scope();
            // Tier 1 struct destructure: bind captured fields as locals.
            if (arm.has_struct_pat && structs && structs->count(arm.struct_pat.struct_name)) {
                const auto& layout = structs->at(arm.struct_pat.struct_name);
                for (auto& spf : arm.struct_pat.fields) {
                    if (!spf.literal) {  // capture-only
                        auto fit = layout.fields.find(spf.name);
                        if (fit != layout.fields.end()) {
                            declare(spf.name, fit->second.ty, false, is_local_view_value(fit->second.ty, *ms->subject), ms->loc);  // F7
                        }
                    }
                }
            }
            // Tier 1 match guards: type-check the guard as bool.
            if (arm.guard) {
                const Type* gt = check_expr(*arm.guard);
                if (!gt->is_bool())
                    sema_err("match guard must be a bool expression (got " + gt->to_string() + ")",
                        arm.guard->loc.line, arm.guard->loc.col);
            }
            bool r = false;
            check_block(arm.body, ret_ty, r);
            pop_scope();
            if (!r || block_breaks_out(arm.body)) all_arms_return = false;
            if (arm.is_wildcard && !arm.guard) unguarded_wild = true;
        }
        bool ms_full = false;
        if (!unguarded_wild && !has_struct_pat) {
            warn_nonexhaustive(subj_ty, ms_covered, true, ms->loc.line, ms->loc.col);
            if (ms_new_form) {
                const std::string gaps = uncovered_ints(subj_ty, ms_cover, ms_full);
                if (!gaps.empty())
                    sema_warn("match on " + subj_ty->to_string() + " does not handle " + gaps + "; add a '_' arm", ms->loc.line, ms->loc.col);
            }
        }
        // A match whose arms all return ends the function when it has an unguarded `_`
        // or is exhaustive: both values of a bool, or every variant of a typed enum
        // that has a variant 0 (a zeroed global of an enum that starts at 1 has no
        // variant, and its value would run off the end). A guarded arm covers nothing.
        returns = false;
        if (all_arms_return) {
            bool exhaustive = unguarded_wild || ms_full;
            if (!exhaustive && !has_struct_pat) {
                auto has = [&](int64_t v) { for (int64_t c : ms_covered) if (c == v) return true; return false; };
                if (subj_ty->is_bool()) exhaustive = has(0) && has(1);
                else if (!subj_ty->enum_name.empty()) {
                    for (auto& en : prog->enums) {
                        if (en.name != subj_ty->enum_name) continue;
                        bool zero = false, all = !en.variants.empty();
                        for (auto& v : en.variants) { if (v.resolved == 0) zero = true; if (!has(v.resolved)) all = false; }
                        exhaustive = zero && all;
                        break;
                    }
                }
            }
            if (exhaustive) { returns = true; ++soft_ret_count; }
            else if (!has_struct_pat) { nonret_hint = nonret_text(subj_ty, ms_covered, ms_cover, true); nonret_stmt = &s; }
        }
        return;
    }
    // Tier 4 / GA-LANG-15: try { ... } catch (name[: ErrKind]) { ... } ...
    // The try body and each catch body are checked in their own scope. An
    // untyped `catch (name)` is a catch-all binding `name` as i64; a filtered
    // `catch (name: ErrKind)` requires a typed enum and binds `name` as that
    // enum. A throw is a terminator (sets `returns`), so `returns` for the
    // whole try/catch is true if the try body and every catch clause always
    // terminate (if no clause matches, the error is re-thrown, which also
    // terminates).
    if (auto* tc = ast_as<TryCatchStmt*>(&s)) {
        push_scope();
        bool try_ret = false;
        check_block(tc->try_body, ret_ty, try_ret);
        pop_scope();
        bool all_catches_ret = true;
        bool seen_catch_all = false;
        std::unordered_set<std::string> seen_enum_catches;
        for (auto& cc : tc->catches) {
            if (seen_catch_all) {
                sema_err("unreachable catch clause after untyped catch-all",
                    cc.loc.line, cc.loc.col);
            }
            push_scope();
            if (!cc.type) {
                seen_catch_all = true;
                declare(cc.name, &type_i64(), false, false, cc.loc);
            } else if (is_payload_enum_type(cc.type.get())) {
                const std::string& en = cc.type->struct_name;
                if (structs) {
                    auto lit = structs->find(en);
                    if (lit != structs->end() && lit->second.size > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                        sema_err("payload enum '" + en + "' size (" + std::to_string(lit->second.size) +
                                 " bytes) exceeds maximum thrown payload size (" +
                                 std::to_string(context_t::MAX_THROWN_PAYLOAD_BYTES) + " bytes)",
                                 cc.loc.line, cc.loc.col);
                    }
                }
                if (!seen_enum_catches.insert(en).second) {
                    sema_err("duplicate catch clause for enum '" + en + "'",
                             cc.loc.line, cc.loc.col);
                }
                declare(cc.name, intern(*cc.type), false, false, cc.loc);
            } else if (cc.type->enum_name.empty()) {
                if (!cc.type->struct_name.empty() && is_enum_name(cc.type->struct_name)) {
                    sema_err("catch type '" + cc.type->struct_name +
                             "' must be a typed enum (declare it with a backing integer type, e.g. 'enum " +
                             cc.type->struct_name + " : i32')",
                             cc.loc.line, cc.loc.col);
                } else {
                    sema_err("catch type must be a typed enum (got " + cc.type->to_string() + ")",
                             cc.loc.line, cc.loc.col);
                }
                declare(cc.name, &type_i64(), false, false, cc.loc);
            } else {
                if (!seen_enum_catches.insert(cc.type->enum_name).second) {
                    sema_err("duplicate catch clause for enum '" + cc.type->enum_name + "'",
                             cc.loc.line, cc.loc.col);
                }
                auto tit = typed_enum_types.find(cc.type->enum_name);
                const Type* et = (tit != typed_enum_types.end()) ? tit->second : intern(*cc.type);
                declare(cc.name, et, false, false, cc.loc);
            }
            bool catch_ret = false;
            check_block(cc.body, ret_ty, catch_ret);
            pop_scope();
            all_catches_ret = all_catches_ret && catch_ret;
        }
        returns = try_ret && all_catches_ret;
        return;
    }
    // Tier 4 / GA-LANG-15: throw expr; — raises an exception (plain integer
    // or typed enum) that unwinds to the nearest matching catch, or to the host
    // if none. throw is a terminator (like return), so it sets `returns=true`.
    if (auto* th = ast_as<ThrowStmt*>(&s)) {
        if (th->assert_trap) { returns = true; return; }   // GA-LANG-08: a failed assert traps, nothing to check
        const Type* vt = check_expr(*th->value, nullptr, /*allow_struct_ret_call=*/true);
        if (is_payload_enum_type(vt)) {
            const std::string& en = vt->struct_name;
            if (structs) {
                auto lit = structs->find(en);
                if (lit != structs->end() && lit->second.size > context_t::MAX_THROWN_PAYLOAD_BYTES) {
                    sema_err("payload enum '" + en + "' size (" + std::to_string(lit->second.size) +
                             " bytes) exceeds maximum thrown payload size (" +
                             std::to_string(context_t::MAX_THROWN_PAYLOAD_BYTES) + " bytes)",
                             th->loc.line, th->loc.col);
                }
            }
            returns = true;
            return;
        }
        const bool ok_int = is_num_int(vt) && is_plain_integer(vt);
        const bool ok_enum = vt && !vt->enum_name.empty() && vt->struct_name.empty();
        if (!ok_int && !ok_enum)
            sema_err("throw value must be an integer or typed enum (got " + vt->to_string() + ")",
                th->loc.line, th->loc.col);
        returns = true;
        return;
    }
    // #21 coroutine yield: `yield expr;` marks the enclosing fn as a
    // coroutine. The yield value's type must match the coroutine's yield
    // type (the first yield establishes it; subsequent yields must match).
    // A void yield (`yield;`) is allowed only if the coroutine's yield type
    // is void. yield does NOT terminate the fn (unlike return) — execution
    // suspends + resumes on next().
    if (auto* ys = ast_as<YieldStmt*>(&s)) {
        if (!current_func) {
            sema_err("yield outside a function", ys->loc.line, ys->loc.col);
            return;
        }
        current_func->is_coroutine = true;
        const Type* yt = ys->value ? check_expr(*ys->value) : &type_void();
        if (!current_func->coroutine_yield_type) {
            current_func->coroutine_yield_type = std::make_shared<Type>(*yt);
        } else {
            const Type* want = current_func->coroutine_yield_type.get();
            if (!want->same(*yt))
                sema_err("yield type mismatch (got " + yt->to_string() +
                    ", coroutine yields " + want->to_string() + ")",
                    ys->loc.line, ys->loc.col);
        }
        return;
    }
}

void Checker::check_block(Block& b, const Type* ret_ty, bool& returns) {
    if (++check_depth > MAX_CHECK_DEPTH || safety::stack_exhausted()) {
        --check_depth;
        uint32_t line = b.stmts.empty() ? 0 : b.stmts[0]->loc.line;
        throw SemaError{"recursion depth exceeded (block too deeply nested)", line, 0};
    }
    struct DepthRestore { int& d; ~DepthRestore() { --d; } } dr{check_depth};
    returns = false;
    bool hard_returns = false;
    push_scope();
    bool reported_unreachable = false;
    for (size_t si = 0; si < b.stmts.size(); ++si) {
        tc_rewrite_stmt(b, si);   // GA-LANG-16: may replace b.stmts[si] / insert statements at si
        StmtPtr& s = b.stmts[si];
        // Unreachable-code guard: once a DIRECT child of this block is an
        // unconditional terminator (return / break / continue, or an if/else
        // where BOTH branches terminate), every subsequent direct child is
        // dead code. Previously this was silently accepted (sema kept
        // type-checking the dead stmts and codegen kept emitting them, never
        // executed). A dead statement after a return is almost always a bug
        // (forgotten early return, leftover debug stmt), so hard-fail on the
        // FIRST unreachable stmt rather than silently accept it. Keep type-
        // checking the rest (so any other real errors in the dead stmts still
        // surface) but report the unreachability only once per block.
        if (hard_returns) {
            if (!reported_unreachable) {
                sema_err("unreachable code after a return/break/continue in this block",
                    s->loc.line, s->loc.col);
                reported_unreachable = true;
            }
            bool r = false;
            check_stmt(*s, ret_ty, r);
            continue;
        }
        bool r = false;
        const uint64_t soft0 = soft_ret_count;
        check_stmt(*s, ret_ty, r);
        if (r) {
            returns = true;
            if (soft_ret_count == soft0) hard_returns = true;   // a switch / match return is not a terminator for the next statement
        }
    }
    pop_scope();
}

void Checker::check_func(FuncDecl& f) {
    frame_bytes_total = 0;
    frame_budget_reported = false;
    current_gns = gns_of(f);
    current_ns = gns_of(f);  // Tier 1: track the current namespace for bare-call resolution
    dedupe_unknown_errors();    // GA-DIAG-03: the function before this one
    current_func = &f;  // #21: track for yield->coroutine marking
    scopes.clear();
    // F7 (loop/defer order): flow-insensitive taint seed for this body.
    const PreseedBody preseed_body = scan_preseed_body(f);
    const std::unordered_set<std::string> taint_seed = compute_preseed_taint(f, preseed_body);
    struct PreseedScope {
        const std::unordered_set<std::string>*& slot; const std::unordered_set<std::string>* saved;
        ~PreseedScope() { slot = saved; }
    } preseed_scope{preseed_taint, preseed_taint};
    // PreseedScope restores preseed_taint before taint_seed goes out of scope.
    // cppcheck-suppress danglingLifetime
    preseed_taint = &taint_seed;
    const std::unordered_map<std::string, std::string> cv_seed = compute_preseed_const_views(f, preseed_body);
    struct CvScope {
        const std::unordered_map<std::string, std::string>*& slot; const std::unordered_map<std::string, std::string>* saved;
        ~CvScope() { slot = saved; }
    } cv_scope{preseed_const_views, preseed_const_views};
    // cppcheck-suppress danglingLifetime
    preseed_const_views = &cv_seed;
    push_scope();
    // #20: a synthetic lambda fn has a hidden __env param (params[0]) + the
    // captures are env-capture vars (not frame locals). check_lambda_func sets
    // those up; the declared params (params[1..]) are bound there.
    if (f.is_lambda) {
        check_lambda_func(f);
        pop_scope();
        return;
    }
    const bool is_realtime = std::any_of(
        f.annotations.begin(), f.annotations.end(),
        [](const Annotation& a) { return a.name == "realtime"; });
    size_t fn_idx = SIZE_MAX;
    if (prog && !prog->funcs.empty() &&
        &f >= prog->funcs.data() && &f < prog->funcs.data() + prog->funcs.size()) {
        fn_idx = static_cast<size_t>(&f - prog->funcs.data());
    }
    const size_t realtime_error_start = errs.size();
    if (is_realtime) {
        // Walk the source body before ordinary type checking as well, so a
        // forbidden but unavailable native (for example a host that did not
        // register gc_alloc) still gets the required realtime diagnostic.
        rt_precheck_pass = true;
        rt_current_func_idx = fn_idx;
        validate_realtime(f);
        rt_precheck_pass = false;
    }

    // Struct-by-value params/returns are supported (shipped; see
    // docs/spec/TYPE_SYSTEM.md §2 struct layout + docs/spec/CODEGEN_SPEC.md
    // for the Win64 word-based param convention and hidden-pointer return
    // convention) -
    // codegen has a real word-based param convention and a hidden-pointer
    // return convention. The only restrictions live at call sites, not here:
    // check_struct_arg_shape (a by-value argument must be a bare local) and
    // the CallExpr/ReturnStmt position checks for struct-returning calls.
    for (auto& p : f.params) declare(p.name, intern(*p.ty), false, false, p.loc, nullptr, false, nullptr, &p);
    const Type* ret_ty = intern(*f.ret);
    bool returns = false;
    nonret_stmt = nullptr; nonret_hint.clear();
    check_block(f.body, ret_ty, returns);
    if (is_realtime) {
        // Re-run after type checking to classify resolved natives and indirect
        // calls. Remove the pre-walk's realtime-only diagnostics first to
        // avoid duplicates while preserving ordinary type errors it emitted.
        errs.erase(std::remove_if(errs.begin() + realtime_error_start, errs.end(),
                                  [](const SemaError& e) {
                                      return e.msg.compare(0, 20, "@realtime violation:") == 0;
                                  }),
                   errs.end());
        if (fn_idx != SIZE_MAX) rt_call_edges[fn_idx].clear();
        rt_precheck_pass = false;
        rt_current_func_idx = fn_idx;
        validate_realtime(f);
        rt_current_func_idx = SIZE_MAX;
    }
    if (!ret_ty->is_void() && !returns) {
        // find end of function for the error loc
        std::string why;
        if (nonret_stmt && !f.body.stmts.empty() && nonret_stmt == static_cast<const void*>(f.body.stmts.back().get()) && !nonret_hint.empty())
            why = ": " + nonret_hint;
        sema_err("function '" + f.name + "' not all paths return a value" + why, f.loc.line, f.loc.col);
    }
    pop_scope();
}

// ============================================================================
// @realtime validation
// ============================================================================

namespace {

bool is_realtime_func(const FuncDecl& f) {
    return std::any_of(
        f.annotations.begin(), f.annotations.end(),
        [](const Annotation& a) { return a.name == "realtime"; });
}

bool realtime_name_has_prefix(const std::string& name, const char* prefix) {
    return name.compare(0, std::strlen(prefix), prefix) == 0;
}

// Return a user-facing reason for a categorically forbidden call, or nullptr
// when the name is not on a realtime blocklist. This checks the source name as
// well as sema's exact native binding name, so an unavailable/unknown native
// still receives the useful @realtime diagnostic in addition to the ordinary
// "unknown function" error.
const char* realtime_forbidden_call_reason(const std::string& name) {
    if (name == "new" || name == "delete" || name == "gc_alloc" ||
        name == "gc_collect" || name == "gc_set_threshold" ||
        name == "array_new" || name == "map_new" || name == "map_set" ||
        realtime_name_has_prefix(name, "array_push") ||
        realtime_name_has_prefix(name, "gc_") ||
        realtime_name_has_prefix(name, "__ember_gc_"))
        return "GC/heap allocation";

    if (name == "print" || name == "println" || name == "print_string" ||
        name == "print_f32" || name == "print_f64" ||
        realtime_name_has_prefix(name, "print_") ||
        realtime_name_has_prefix(name, "file_") ||
        realtime_name_has_prefix(name, "path_") ||
        realtime_name_has_prefix(name, "dir_") ||
        realtime_name_has_prefix(name, "proc_") ||
        name == "exec" || name == "exec_read_bytes" ||
        name == "spawn" || name == "spawn_detach" ||
        realtime_name_has_prefix(name, "console_") || name == "read_line")
        return "I/O operation";

    if (name == "thread_create" || name == "thread_join" ||
        realtime_name_has_prefix(name, "thread_") ||
        realtime_name_has_prefix(name, "mutex_") ||
        realtime_name_has_prefix(name, "lock_") ||
        realtime_name_has_prefix(name, "rwlock_") ||
        realtime_name_has_prefix(name, "cond_") ||
        realtime_name_has_prefix(name, "semaphore_") ||
        realtime_name_has_prefix(name, "coroutine_") ||
        realtime_name_has_prefix(name, "sync_") ||
        realtime_name_has_prefix(name, "channel_"))
        return "thread or synchronization operation";

    if (name == "call_raw" || name == "make_executable" ||
        name == "free_executable" || name == "free_executable_ptr" ||
        name == "native_symbol_addr" || name == "array_data_ptr")
        return "FFI/executable-memory operation";

    return nullptr;
}

bool realtime_safe_native(const std::string& name) {
    static const std::unordered_set<std::string> safe = {
        // Audio-plane raw buffer access: FFI-gated for capability security,
        // but allocation-free and explicitly realtime-safe once granted.
        "load_f32", "store_f32", "load_f64", "store_f64",
        "load_i32", "store_i32", "load_i64", "store_i64",
        "audio_get_sample_rate", "audio_get_block_size",
        "audio_get_num_input_channels", "audio_get_num_output_channels",
        "audio_load_sample", "audio_store_sample",
        "audio_load_sample_f64", "audio_store_sample_f64",
        "audio_get_num_sidechain_channels", "audio_load_sidechain",
        "audio_load_sidechain_f64",
        "audio_get_parameter",
        "audio_is_playing", "audio_get_bpm", "audio_get_ppq",
        "audio_get_param_change_count", "audio_get_param_change_id",
        "audio_get_param_change_offset", "audio_get_param_change_value",
        "audio_get_event_count", "audio_get_event_type",
        "audio_get_event_channel", "audio_get_event_note",
        "audio_get_event_velocity", "audio_get_event_offset",
        "audio_add_event",
        "audio_state_buffer", "audio_state_commit",
        // Host-provided preallocated DSP state accessors used by the headless
        // delay reference (same allocation-free contract as audio buffers).
        "delay_buffer", "delay_size",

        // Audited string observations/conversion named by the realtime
        // profile. (Other string natives may allocate and are rejected.)
        "string_from_slice", "string_length",

        // Scalar math extension.
        "sqrt", "sin", "cos", "tan", "atan", "atan2", "exp", "log",
        "floor", "ceil", "abs", "round", "sqrt_f64", "sin_f64",
        "cos_f64", "tan_f64", "floor_f64", "ceil_f64", "abs_f64",
        "pow_f64", "abs_i64", "atan_f64", "atan2_f64", "exp_f64",
        "log_f64", "log2_f64", "log10_f64", "fmod_f64", "round_f64",
        "trunc_f64", "min_f64", "max_f64", "clamp_f64", "min_i64",
        "max_i64", "clamp_i64", "asin_f64", "acos_f64", "hypot_f64",
        "lerp_f64", "sign_i64", "pow", "fmod", "min_f32", "max_f32",
        "clamp_f32", "lerp_f32"
    };
    if (safe.count(name) != 0) return true;

    // The language's vector/matrix/quaternion operations are part of the
    // explicitly allowed realtime math surface.
    return realtime_name_has_prefix(name, "vec2_") ||
           realtime_name_has_prefix(name, "vec3_") ||
           realtime_name_has_prefix(name, "vec4_") ||
           realtime_name_has_prefix(name, "quat_") ||
           realtime_name_has_prefix(name, "mat4_");
}

} // namespace

void Checker::validate_realtime_expr(const Expr& e) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::validate_realtime_expr");
    if (auto* call = ast_as<const CallExpr*>(&e)) {
        const std::string& binding = call->native_binding_name.empty()
                                       ? call->name : call->native_binding_name;
        if (const char* reason = realtime_forbidden_call_reason(binding)) {
            sema_err(std::string("@realtime violation: ") + reason + " '" + binding +
                "' (forbidden in realtime functions)", call->loc.line, call->loc.col);
        } else if (call->is_native && !realtime_safe_native(binding)) {
            sema_err("@realtime violation: native call '" + binding +
                "' is not known realtime-safe (forbidden in realtime functions)",
                call->loc.line, call->loc.col);
        } else if (call->is_indirect || call->is_lambda_call ||
                   !call->module_alias.empty()) {
            sema_err("@realtime violation: indirect or cross-module call cannot be proven realtime-safe "
                "(forbidden in realtime functions)", call->loc.line, call->loc.col);
        } else if (!rt_precheck_pass && !call->is_native && call->script_slot >= 0) {
            auto sit = rt_slot_to_func_idx.find(call->script_slot);
            if (prog && sit != rt_slot_to_func_idx.end() &&
                sit->second < prog->funcs.size() &&
                is_realtime_func(prog->funcs[sit->second])) {
                if (rt_current_func_idx != SIZE_MAX) {
                    rt_call_edges[rt_current_func_idx].push_back({sit->second, call->loc});
                }
            } else {
                errs.push_back({"@realtime violation: script call '" + call->name +
                    "' targets non-@realtime function (forbidden in realtime functions)",
                    call->loc.line, call->loc.col});
            }
        }
        if (call->receiver) validate_realtime_expr(*call->receiver);
        if (call->indirect_target) validate_realtime_expr(*call->indirect_target);
        if (call->lambda_target) validate_realtime_expr(*call->lambda_target);
        for (const auto& arg : call->args) validate_realtime_expr(*arg);
        return;
    }
    if (auto* lambda = ast_as<const LambdaExpr*>(&e)) {
        const bool by_ref = !lambda->ref_capture_names.empty() ||
                            std::any_of(lambda->capture_by_ref.begin(),
                                        lambda->capture_by_ref.end(),
                                        [](bool v) { return v; });
        if (by_ref) {
            sema_err("@realtime violation: lambda with by-reference capture "
                "(forbidden in realtime functions)", lambda->loc.line, lambda->loc.col);
        } else if (!lambda->captures.empty()) {
            errs.push_back({"@realtime violation: capturing lambda allocates GC environment "
                "(forbidden in realtime functions)", lambda->loc.line, lambda->loc.col});
        }
        return; // the synthetic lambda body is checked as its own function
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        // Security audit F193: an operator overload lowers to a native call
        // (string `+` -> string_add allocates and locks); classify it exactly
        // like a named native call. (is_overload is set by the type check,
        // which always precedes this post-check walk.)
        if (b->is_overload) {
            const std::string& binding = b->overload->name;
            if (const char* reason = realtime_forbidden_call_reason(binding)) {
                sema_err(std::string("@realtime violation: operator overload ") + reason + " '" + binding +
                    "' (forbidden in realtime functions)", b->loc.line, b->loc.col);
            } else if (!realtime_safe_native(binding)) {
                sema_err("@realtime violation: operator overload '" + binding +
                    "' is not known realtime-safe (forbidden in realtime functions)",
                    b->loc.line, b->loc.col);
            }
        }
        validate_realtime_expr(*b->lhs); validate_realtime_expr(*b->rhs); return;
    }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        validate_realtime_expr(*u->operand); return;
    }
    if (auto* c = ast_as<const CastExpr*>(&e)) {
        validate_realtime_expr(*c->operand); return;
    }
    if (auto* h = ast_as<const FnHandleExpr*>(&e)) {
        if (h->operand) validate_realtime_expr(*h->operand);
        return;
    }
    if (auto* ix = ast_as<const IndexExpr*>(&e)) {
        validate_realtime_expr(*ix->base); validate_realtime_expr(*ix->index); return;
    }
    if (auto* fl = ast_as<const FieldExpr*>(&e)) {
        validate_realtime_expr(*fl->base); return;
    }
    if (auto* v = ast_as<const ViewExpr*>(&e)) {
        validate_realtime_expr(*v->base);
        if (v->lo) validate_realtime_expr(*v->lo);
        if (v->hi) validate_realtime_expr(*v->hi);
        return;
    }
    if (auto* a = ast_as<const AssignExpr*>(&e)) {
        validate_realtime_expr(*a->target); validate_realtime_expr(*a->value); return;
    }
    if (auto* t = ast_as<const TernaryExpr*>(&e)) {
        validate_realtime_expr(*t->cond); validate_realtime_expr(*t->then_e);
        validate_realtime_expr(*t->else_e); return;
    }
    if (auto* sl = ast_as<const StructLit*>(&e)) {
        for (const auto& field : sl->fields) validate_realtime_expr(*field.second);
        return;
    }
    if (auto* ne = ast_as<const NewExpr*>(&e)) {
        sema_err("@realtime violation: 'new' heap allocation is not allowed in @realtime functions",
            ne->loc.line, ne->loc.col);
        for (const auto& kv : ne->fields) if (kv.second) validate_realtime_expr(*kv.second);
        for (const auto& a : ne->args) if (a) validate_realtime_expr(*a);
        return;
    }
    if (auto* d = ast_as<const DerefExpr*>(&e)) {
        if (d->operand) validate_realtime_expr(*d->operand);
        return;
    }
    if (auto* al = ast_as<const ArrayLit*>(&e)) {
        for (const auto& element : al->elements) validate_realtime_expr(*element);
    }
}

void Checker::validate_realtime_stmt(const Stmt& s) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::validate_realtime_stmt");
    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ls->init) validate_realtime_expr(*ls->init);
        return;
    }
    if (auto* es = ast_as<const ExprStmt*>(&s)) {
        validate_realtime_expr(*es->expr); return;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
        if (rs->value) validate_realtime_expr(*rs->value);
        return;
    }
    if (auto* sa = ast_as<const StaticAssertStmt*>(&s)) {
        validate_realtime_expr(*sa->cond); return;
    }
    if (auto* is = ast_as<const IfStmt*>(&s)) {
        for_each_if_arm(*is, [&](const IfStmt& arm) {
            validate_realtime_expr(*arm.cond); validate_realtime_block(arm.then_b);
        }, [&](const Block& eb) { validate_realtime_block(eb); });
        return;
    }
    if (auto* ws = ast_as<const WhileStmt*>(&s)) {
        validate_realtime_expr(*ws->cond); validate_realtime_block(ws->body); return;
    }
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        if (fs->init) validate_realtime_stmt(*fs->init);
        if (fs->cond) validate_realtime_expr(*fs->cond);
        if (fs->step) validate_realtime_expr(*fs->step);
        validate_realtime_block(fs->body); return;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s)) {
        validate_realtime_block(ds->body); validate_realtime_expr(*ds->cond); return;
    }
    if (auto* fe = ast_as<const ForEachStmt*>(&s)) {
        validate_realtime_expr(*fe->iter); validate_realtime_block(fe->body); return;
    }
    if (auto* ds = ast_as<const DeferStmt*>(&s)) {
        validate_realtime_expr(*ds->expr); return;
    }
    if (auto* dl = ast_as<const DeleteStmt*>(&s)) {
        sema_err("@realtime violation: 'delete' is not allowed in @realtime functions",
            dl->loc.line, dl->loc.col);
        if (dl->expr) validate_realtime_expr(*dl->expr);
        return;
    }
    if (auto* bs = ast_as<const BlockStmt*>(&s)) {
        validate_realtime_block(bs->block); return;
    }
    if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
        validate_realtime_expr(*sw->subject);
        for (const auto& c : sw->cases) {
            if (c.value) validate_realtime_expr(*c.value);
            validate_realtime_block(c.body);
        }
        return;
    }
    if (auto* ms = ast_as<const MatchStmt*>(&s)) {
        validate_realtime_expr(*ms->subject);
        for (const auto& arm : ms->arms) {
            if (arm.pattern) validate_realtime_expr(*arm.pattern);
            for (const auto& field : arm.struct_pat.fields)
                if (field.literal) validate_realtime_expr(*field.literal);
            if (arm.guard) validate_realtime_expr(*arm.guard);
            validate_realtime_block(arm.body);
        }
        return;
    }
    if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
        sema_err("@realtime violation: try/catch statement (forbidden in realtime functions)",
            tc->loc.line, tc->loc.col);
        validate_realtime_block(tc->try_body);
        for (const auto& cc : tc->catches) validate_realtime_block(cc.body);
        return;
    }
    if (auto* th = ast_as<const ThrowStmt*>(&s)) {
        if (th->assert_trap) return;   // an assert is a plain trap: allowed in realtime code
        sema_err("@realtime violation: throw statement (forbidden in realtime functions)",
            th->loc.line, th->loc.col);
        if (th->value) validate_realtime_expr(*th->value);
        return;
    }
    if (auto* ys = ast_as<const YieldStmt*>(&s)) {
        errs.push_back({"@realtime violation: yield/coroutine suspension (forbidden in realtime functions)",
            ys->loc.line, ys->loc.col});
        if (ys->value) validate_realtime_expr(*ys->value);
    }
}

void Checker::validate_realtime_block(const Block& b) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::validate_realtime_block");
    for (const auto& stmt : b.stmts) validate_realtime_stmt(*stmt);
}

void Checker::validate_realtime(FuncDecl& f) {
    validate_realtime_block(f.body);
}

void Checker::validate_realtime_cycles() {
    if (!prog || rt_call_edges.empty()) return;
    const size_t n = prog->funcs.size();
    // 0 = unvisited, 1 = visiting (active on DFS stack), 2 = finished (acyclic)
    std::vector<uint8_t> color(n, 0);
    std::function<void(size_t)> dfs = [&](size_t u) {
        color[u] = 1;
        auto it = rt_call_edges.find(u);
        if (it != rt_call_edges.end()) {
            for (const auto& edge : it->second) {
                const size_t v = edge.callee_idx;
                if (v >= n) continue;
                if (color[v] == 1) {
                    errs.push_back({"@realtime violation: unbounded recursion in realtime call graph ('" +
                        prog->funcs[u].name + "' -> '" + prog->funcs[v].name +
                        "') (forbidden in realtime functions)",
                        edge.loc.line, edge.loc.col});
                } else if (color[v] == 0) {
                    dfs(v);
                }
            }
        }
        color[u] = 2;
    };
    for (size_t i = 0; i < n; ++i) {
        if (color[i] == 0 && is_realtime_func(prog->funcs[i])) {
            dfs(i);
        }
    }
}

// ============================================================================
// #20 lambdas with by-value capture
// ============================================================================

// Walk an expression tree to find Idents that resolve to a local in an
// ENCLOSING scope (scope index < lambda_scope_start). Those are the captures.
// Globals, fn names, + the lambda's own params/locals (scope index >= start)
// are NOT captures. Dedups by name; preserves first-encounter order (the env
// field order).
void Checker::collect_captures_expr(const Expr& e, size_t lambda_scope_start,
                                    std::vector<std::string>& out) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::collect_captures_expr");
    if (auto* id = ast_as<const Ident*>(&e)) {
        // Is this name a local in an ENCLOSING scope (below the lambda's own),
        // and not shadowed by a body-local declaration in scope here?
        cap_note_ref(id->name, lambda_scope_start, out);
        return;
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        collect_captures_expr(*b->lhs, lambda_scope_start, out);
        collect_captures_expr(*b->rhs, lambda_scope_start, out);
        return;
    }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        collect_captures_expr(*u->operand, lambda_scope_start, out);
        return;
    }
    if (auto* c = ast_as<const CastExpr*>(&e)) {
        collect_captures_expr(*c->operand, lambda_scope_start, out);
        return;
    }
    if (auto* t = ast_as<const TernaryExpr*>(&e)) {
        collect_captures_expr(*t->cond, lambda_scope_start, out);
        collect_captures_expr(*t->then_e, lambda_scope_start, out);
        collect_captures_expr(*t->else_e, lambda_scope_start, out);
        return;
    }
    if (auto* a = ast_as<const AssignExpr*>(&e)) {
        if (a->target) collect_captures_expr(*a->target, lambda_scope_start, out);
        if (a->value) collect_captures_expr(*a->value, lambda_scope_start, out);
        return;
    }
    if (auto* c = ast_as<const CallExpr*>(&e)) {
        // F18: `inner(y)` where `inner` is an enclosing LOCAL (a lambda or fn
        // handle) parses as a named call; sema later promotes it to a
        // lambda/indirect call through the local. The name must be captured
        // like any other Ident, otherwise the body would resolve it against
        // the restored enclosing-frame scope and lowering would find no
        // binding (the call slot/env then came from stale registers). A name
        // that is a native or script fn resolves to that fn first (same order
        // as check_expr), so it is not a capture.
        if (!c->name.empty() && c->module_alias.empty() && !c->receiver &&
            natives && natives->find(c->name) == natives->end() &&
            script_slots && script_slots->find(c->name) == script_slots->end() &&
            (current_ns.empty() || script_slots->find(current_ns + "::" + c->name) == script_slots->end()))
            cap_note_ref(c->name, lambda_scope_start, out);
        if (c->receiver) collect_captures_expr(*c->receiver, lambda_scope_start, out);
        if (c->indirect_target) collect_captures_expr(*c->indirect_target, lambda_scope_start, out);
        if (c->lambda_target) collect_captures_expr(*c->lambda_target, lambda_scope_start, out);
        for (auto& arg : c->args) collect_captures_expr(*arg, lambda_scope_start, out);
        return;
    }
    if (auto* ix = ast_as<const IndexExpr*>(&e)) {
        collect_captures_expr(*ix->base, lambda_scope_start, out);
        collect_captures_expr(*ix->index, lambda_scope_start, out);
        return;
    }
    if (auto* fl = ast_as<const FieldExpr*>(&e)) {
        collect_captures_expr(*fl->base, lambda_scope_start, out);
        return;
    }
    if (auto* v = ast_as<const ViewExpr*>(&e)) {
        collect_captures_expr(*v->base, lambda_scope_start, out);
        if (v->lo) collect_captures_expr(*v->lo, lambda_scope_start, out);
        if (v->hi) collect_captures_expr(*v->hi, lambda_scope_start, out);
        return;
    }
    // IntLit/FloatLit/BoolLit/StringLit/StructLit/ArrayLit/EnumAccessExpr/
    // FnHandleExpr/LambdaExpr: no unbound Idents to capture (a nested lambda
    // collects its OWN captures against its own scope start; a FnHandleExpr's
    // operand is a fn name, not a local). StructLit/ArrayLit recurse via their
    // field/element exprs:
    if (auto* sl = ast_as<const StructLit*>(&e)) {
        for (auto& kv : sl->fields) collect_captures_expr(*kv.second, lambda_scope_start, out);
        return;
    }
    if (auto* ne = ast_as<const NewExpr*>(&e)) {
        for (auto& kv : ne->fields) if (kv.second) collect_captures_expr(*kv.second, lambda_scope_start, out);
        for (auto& a : ne->args) if (a) collect_captures_expr(*a, lambda_scope_start, out);
        return;
    }
    if (auto* d = ast_as<const DerefExpr*>(&e)) {
        if (d->operand) collect_captures_expr(*d->operand, lambda_scope_start, out);
        return;
    }
    if (auto* al = ast_as<const ArrayLit*>(&e)) {
        for (auto& el : al->elements) collect_captures_expr(*el, lambda_scope_start, out);
        return;
    }
    // A nested LambdaExpr: its own body is its own synthetic fn (checked
    // separately, with its own captures). But for TRANSITIVE capture, a var
    // that the nested lambda references from an ENCLOSING scope of THIS lambda
    // (e.g. main's `base`, which is above this lambda) must ALSO be captured
    // by THIS lambda — otherwise the nested lambda's env (built in this
    // lambda's frame) could not reach it (this lambda's frame cannot access a
    // grandparent frame; the only bridge is this lambda's own env). So we DO
    // recurse into the nested lambda's synthetic-fn body here, collecting any
    // Idents it references that resolve to a scope below THIS lambda's start.
    // Idents resolving to the nested lambda's OWN params/locals (or to THIS
    // lambda's params — which are in a scope that doesn't exist yet at collect
    // time) are simply not found below `lambda_scope_start`, so they are not
    // wrongly added to THIS lambda's captures; they become the nested lambda's
    // own captures when IT is checked.
    if (auto* nle = ast_as<const LambdaExpr*>(&e)) {
        // K1-LAMBDA-DECOY: only a compiler-generated, top-level is_lambda fn
        // is a lambda body (a user `N::__lambda_0` must never be picked).
        FuncDecl* nlf = find_lambda_body(nle->synthetic_fn_name);
        if (nlf) {
            // The nested lambda's own params shadow enclosing names inside
            // its body; its declarations belong to IT, not to this lambda.
            cap_shadow.emplace_back();
            for (const auto& p : nlf->params) cap_shadow.back().insert(p.name);
            ++cap_nested_lambda_depth;
            collect_captures_block(nlf->body, lambda_scope_start, out);
            --cap_nested_lambda_depth;
            cap_shadow.pop_back();
        }
        return;
    }
}

void Checker::collect_captures_stmt(const Stmt& s, size_t lambda_scope_start,
                                    std::vector<std::string>& out) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::collect_captures_stmt");
    if (ast_as<const StaticAssertStmt*>(&s)) return;
    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ls->init) collect_captures_expr(*ls->init, lambda_scope_start, out);
        cap_declare(ls->name);   // F28: visible to the rest of this block
        return;
    }
    if (auto* es = ast_as<const ExprStmt*>(&s)) {
        collect_captures_expr(*es->expr, lambda_scope_start, out);
        return;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
        if (rs->value) collect_captures_expr(*rs->value, lambda_scope_start, out);
        return;
    }
    if (auto* ds = ast_as<const DeferStmt*>(&s)) {
        collect_captures_expr(*ds->expr, lambda_scope_start, out);
        return;
    }
    if (auto* dl = ast_as<const DeleteStmt*>(&s)) {
        if (dl->expr) collect_captures_expr(*dl->expr, lambda_scope_start, out);
        return;
    }
    if (auto* is = ast_as<const IfStmt*>(&s)) {
        for_each_if_arm(*is, [&](const IfStmt& arm) {
            collect_captures_expr(*arm.cond, lambda_scope_start, out);
            collect_captures_block(arm.then_b, lambda_scope_start, out);
        }, [&](const Block& eb) { collect_captures_block(eb, lambda_scope_start, out); });
        return;
    }
    if (auto* ws = ast_as<const WhileStmt*>(&s)) {
        collect_captures_expr(*ws->cond, lambda_scope_start, out);
        collect_captures_block(ws->body, lambda_scope_start, out);
        return;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s)) {
        collect_captures_block(ds->body, lambda_scope_start, out);
        collect_captures_expr(*ds->cond, lambda_scope_start, out);
        return;
    }
    if (auto* fe = ast_as<const ForEachStmt*>(&s)) {
        collect_captures_expr(*fe->iter, lambda_scope_start, out);
        cap_shadow.emplace_back();
        cap_declare(fe->var);
        if (!fe->var2.empty()) cap_declare(fe->var2);
        collect_captures_block(fe->body, lambda_scope_start, out);
        cap_shadow.pop_back();
        return;
    }
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        cap_shadow.emplace_back();   // the for-init var's scope wraps the loop
        if (fs->init) collect_captures_stmt(*fs->init, lambda_scope_start, out);
        if (fs->cond) collect_captures_expr(*fs->cond, lambda_scope_start, out);
        if (fs->step) collect_captures_expr(*fs->step, lambda_scope_start, out);
        collect_captures_block(fs->body, lambda_scope_start, out);
        cap_shadow.pop_back();
        return;
    }
    if (auto* bs = ast_as<const BlockStmt*>(&s)) {
        collect_captures_block(bs->block, lambda_scope_start, out);
        return;
    }
    if (auto* sw = ast_as<const SwitchStmt*>(&s)) {
        collect_captures_expr(*sw->subject, lambda_scope_start, out);
        for (auto& c : sw->cases) collect_captures_block(c.body, lambda_scope_start, out);
        return;
    }
    if (auto* ms = ast_as<const MatchStmt*>(&s)) {
        collect_captures_expr(*ms->subject, lambda_scope_start, out);
        for (auto& arm : ms->arms) {
            cap_shadow.emplace_back();   // struct-pattern bindings scope the arm
            if (arm.has_struct_pat)
                for (const auto& spf : arm.struct_pat.fields)
                    if (!spf.literal) cap_declare(spf.name);
            if (arm.guard) collect_captures_expr(*arm.guard, lambda_scope_start, out);
            collect_captures_block(arm.body, lambda_scope_start, out);
            cap_shadow.pop_back();
        }
        return;
    }
    if (auto* tc = ast_as<const TryCatchStmt*>(&s)) {
        collect_captures_block(tc->try_body, lambda_scope_start, out);
        for (const auto& cc : tc->catches) {
            cap_shadow.emplace_back();
            cap_declare(cc.name);
            collect_captures_block(cc.body, lambda_scope_start, out);
            cap_shadow.pop_back();
        }
        return;
    }
    if (auto* th = ast_as<const ThrowStmt*>(&s)) {
        if (th->value) collect_captures_expr(*th->value, lambda_scope_start, out);
        return;
    }
    // YieldStmt (#21): recurse into the yielded value (may capture).
    if (auto* ys = ast_as<const YieldStmt*>(&s)) {
        if (ys->value) collect_captures_expr(*ys->value, lambda_scope_start, out);
        return;
    }
}

void Checker::collect_captures_block(const Block& b, size_t lambda_scope_start,
                                     std::vector<std::string>& out) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::collect_captures_block");
    cap_shadow.emplace_back();   // a Block is a lexical scope for its lets
    for (auto& s : b.stmts) collect_captures_stmt(*s, lambda_scope_start, out);
    cap_shadow.pop_back();
}

// Type-check a LambdaExpr at its creation site. Determines captures, builds
// the env, prepends the hidden __env param to the synthetic fn, registers
// the fn's signature, + sets the LambdaExpr's type to a 16-byte lambda type.
// The synthetic fn's BODY is checked lazily in check_func (when the fn loop
// reaches it) — NOT here (the body may reference the captures, which are
// bound in check_lambda_func).
const Type* Checker::check_lambda(LambdaExpr& le) {
    // find the synthetic FuncDecl
    // K1-LAMBDA-DECOY: match the synthetic body unambiguously (is_lambda,
    // top-level). A bare-name match let a user `namespace N { fn __lambda_0 }`
    // declared first receive the hidden env param and this lambda's slot.
    FuncDecl* lf = find_lambda_body(le.synthetic_fn_name);
    if (!lf) {
        sema_err("internal: lambda synthetic fn '" + le.synthetic_fn_name + "' not found",
            le.loc.line, le.loc.col);
        le.ty = intern(type_void()); return le.ty;
    }
    // stamp the slot (for codegen's dispatch + the lambda value's slot field)
    auto sit = script_slots->find(lf->name);
    if (sit != script_slots->end()) le.slot = sit->second;
    lf->slot = le.slot;
    // Determine captures: walk the synthetic fn's body for Idents resolving to
    // an ENCLOSING scope (below the lambda's own scope, which doesn't exist yet
    // — we use the current scope stack depth as the boundary). The lambda's own
    // params/locals will live in a scope pushed during check_lambda_func; any
    // local at scope index < scopes.size() now is an enclosing-scope capture.
    size_t lambda_scope_start = scopes.size();
    // #20 nested-lambda capture: snapshot the enclosing scope chain so
    // check_lambda_func can restore it before checking this lambda's body.
    // A nested lambda's collect_captures runs during the enclosing lambda's
    // body check; without restoring this chain, check_func's scopes.clear()
    // would have wiped the grandparent scopes (e.g. main's locals), so a
    // capture resolving to a grandparent var would be missed. Save the
    // enclosing scopes [0..lambda_scope_start) (the lambda's own scope is
    // pushed fresh in check_lambda_func on top of this restored chain).
    std::vector<std::vector<Var>> snap;
    for (size_t i = 0; i < lambda_scope_start && i < scopes.size(); ++i)
        snap.push_back(scopes[i]);
    lambda_scope_snapshots[lf->name] = std::move(snap);
    std::vector<std::string> caps;
    {
        // F28: the lambda's declared params shadow enclosing names; collection
        // state is saved/restored so a lambda nested in another lambda's body
        // (checked during that body's check) starts from a clean slate.
        auto saved_shadow = std::move(cap_shadow);
        auto saved_declared = std::move(cap_declared);
        const int saved_nested = cap_nested_lambda_depth;
        cap_shadow.clear(); cap_declared.clear(); cap_nested_lambda_depth = 0;
        cap_shadow.emplace_back();
        for (const auto& p : lf->params)
            if (p.name != "__env") cap_declare(p.name);
        collect_captures_block(lf->body, lambda_scope_start, caps);
        // F28: a body declaration (or param) sharing a name with a capture
        // would be mis-resolved by lowering, which binds a captured name to
        // its env slot before any body local. Reject it (rename the local).
        for (const auto& name : caps)
            if (cap_declared.count(name))
                sema_err("lambda body declares '" + name + "', which shadows the captured "
                    "variable '" + name + "' used elsewhere in the same lambda; rename "
                    "the inner variable", le.loc.line, le.loc.col);
        cap_shadow = std::move(saved_shadow);
        cap_declared = std::move(saved_declared);
        cap_nested_lambda_depth = saved_nested;
    }
    // Build the env layout: each capture is 8 bytes (v1: scalars only — i64/
    // f64/etc.). Capture types come from the enclosing scope's var types.
    // (A non-scalar capture — slice/struct/array — is rejected for v1; by-ref
    // capture via GC is the follow-up.)
    std::vector<std::shared_ptr<Type>> cap_types;
    std::vector<int32_t> cap_offsets;
    std::vector<bool> cap_by_ref;  // #20: per-capture by-ref flag (parallel to caps)
    int32_t env_off = 0;
    for (const auto& name : caps) {
        const Type* vt = lookup_var(name);
        if (!vt) {
            // shouldn't happen (collect only picks up resolved enclosing locals)
            sema_err("lambda capture '" + name + "' has no type", le.loc.line, le.loc.col);
            continue;
        }
        // v1: captures must be scalars (fit in 8 bytes, no GC needed). Reject
        // slices/structs/arrays (by-value copy of those is a follow-up). A
        // by-ref capture stores a POINTER (8 bytes) to the scalar's storage,
        // so the scalar-only restriction still holds (the pointer is 8 bytes).
        // F18: a lambda value is 16 bytes ({slot, env_ptr}) but every env
        // slot is 8 bytes and lowering copies/loads one word, so a captured
        // lambda would run with a forged/garbage env. Rejected until 16-byte
        // captures (and GC RefMap entries for the inner env) exist.
        if (vt->is_slice || vt->array_len > 0 || vt->is_lambda ||
            (!vt->struct_name.empty() && is_registered_struct(vt))) {
            sema_err("lambda capture '" + name + "' has type " + vt->to_string() +
                "; v1 lambdas capture only scalar values (slice/struct/array/" +
                "lambda capture is a follow-up)", le.loc.line, le.loc.col);
            // still record it so the body resolves (use the type as-is)
        }
        // #20 by-ref: a name explicitly marked `&` in the capture list is a
        // by-ref capture (the env slot holds a pointer to the variable's
        // storage). Default (no capture list, or bare name in the list) is
        // by-value (the env slot holds a copy). by-ref captures are MUTABLE
        // inside the body (a write mutates the original); by-value captures
        // stay immutable (bound is_const below).
        bool by_ref = (std::find(le.ref_capture_names.begin(),
                                le.ref_capture_names.end(), name)
                       != le.ref_capture_names.end());
        if (by_ref) {
            // Tag the declaring LetStmt / Param as a GC shared mutable cell
            // so when use_gc_env is active, codegen/lowering heap-boxes it on
            // the GcHeap and shares the cell pointer across all capturing
            // closures (even after the creating frame returns).
            if (Var* v = lookup_local_var(name)) {
                if (v->decl_let) v->decl_let->is_byref_cell = true;
                if (v->decl_param) v->decl_param->is_byref_cell = true;
            }
            le.env_ref_offsets.push_back(uint32_t(env_off));
        } else if (vt->is_gc_ref) {
            le.env_ref_offsets.push_back(uint32_t(env_off));
        }
        cap_types.push_back(std::make_shared<Type>(*vt));
        cap_offsets.push_back(env_off);
        cap_by_ref.push_back(by_ref);
        env_off += 8;  // every capture occupies one 8-byte slot (value OR ptr)
    }
    int32_t env_size = env_off;
    // Record capture metadata on BOTH the LambdaExpr (creation-site codegen)
    // and the synthetic FuncDecl (body codegen loads captures from env).
    le.captures = caps;
    le.capture_types = cap_types;
    le.capture_offsets = cap_offsets;
    le.capture_by_ref = cap_by_ref;
    le.env_size = env_size;
    lf->lambda_captures = caps;
    lf->lambda_capture_types = cap_types;
    lf->lambda_capture_offsets = cap_offsets;
    lf->lambda_capture_by_ref = cap_by_ref;
    lf->env_size = env_size;
    // Prepend the hidden __env i64 param to the synthetic fn (params[0]).
    // The body's captures are NOT params — they're env-capture vars bound in
    // check_lambda_func. The declared params shift to params[1..].
    // Guard: if __env is already params[0] (check_lambda re-ran for this fn —
    // e.g. a LambdaExpr re-evaluated during a re-check), don't prepend again
    // (a double __env would corrupt the param layout + sig word count).
    // Keyed on the flag, never the param name (a user-declared `__env` param
    // would otherwise suppress the hidden env and shift every lambda arg).
    const bool already_has_env = lf->env_param_prepended;
    if (!already_has_env) {
        lf->env_param_prepended = true;
        Param env_param;
        env_param.name = "__env";
        env_param.ty = std::make_shared<Type>(type_i64());
        env_param.loc = lf->loc;
        std::vector<Param> new_params;
        new_params.push_back(std::move(env_param));
        for (auto& p : lf->params) new_params.push_back(std::move(p));
        lf->params = std::move(new_params);
    }
    // Register the synthetic fn's signature (so calls to it via the slot +
    // script_sigs resolve). The recorded sig uses the DECLARED params (sans
    // __env) — but script_sigs indexes ALL params (including __env) for the
    // call-site word-count. We register the full param list (with __env); the
    // lambda-call path accounts for the hidden env arg.
    ScriptSig ss;
    ss.ret = intern(*lf->ret);
    for (auto& p : lf->params) ss.params.push_back(intern(*p.ty));
    script_sigs[lf->name] = ss;
    // Build the lambda value type: 16 bytes {slot, env_ptr}, recorded sig =
    // the declared params (sans env) + ret.
    Type lt;
    lt.is_lambda = true;
    lt.has_recorded_sig = true;
    lt.prim = Prim::I64;  // placeholder prim (byte_size uses is_lambda=16)
    for (auto& p : le.params) lt.recorded_params.push_back(p.ty);
    lt.recorded_ret = le.ret;
    const Type* ty = intern(lt);
    le.ty = ty;
    return ty;
}

// Check a synthetic lambda fn's body. Binds the hidden __env param + the
// captures (as env-capture vars) + the declared params, then checks the body.
void Checker::check_lambda_func(FuncDecl& f) {
    current_func = &f;  // #21: track for yield->coroutine marking
    // #20 nested-lambda capture: restore the enclosing scope chain saved in
    // check_lambda, then push THIS lambda's own scope on top. check_func did
    // scopes.clear()+push_scope() before calling us, leaving a single empty
    // scope; we replace it with the restored chain + a fresh top scope so that
    // a NESTED lambda (checked during this body's check) can collect captures
    // from the grandparent scopes too (e.g. main's locals), and so THIS body's
    // own Idents resolve against the enclosing chain. If no snapshot exists
    // (a lambda fn reached without its LambdaExpr being checked — shouldn't
    // happen for a referenced lambda), fall back to the single empty scope
    // check_func already pushed.
    auto snit = lambda_scope_snapshots.find(f.name);
    if (snit != lambda_scope_snapshots.end()) {
        scopes = snit->second;  // restore enclosing chain
        big_scopes.clear();     // (the index of names belongs to the scopes that stood there before)
        for (auto& sc : scopes)  // F18 backstop: reachable only via captures
            for (auto& v : sc) v.from_outer_frame = true;
        push_scope();           // fresh top scope for this lambda's params/captures/locals
    }
    // params[0] = __env (i64 pointer to the env struct). Bind it as a normal
    // local so codegen spills it to a frame slot (the env-capture loads read
    // __env's frame slot to get env_ptr).
    declare(f.params[0].name, intern(*f.params[0].ty), false, false, f.params[0].loc);
    // Bind the captures as env-capture vars (is_env_capture=true + offset).
    // These resolve capture Idents in the body to env loads (not frame slots).
    // #20 by-ref: a by-ref capture is MUTABLE (is_const=false) so a write in
    // the body mutates the original through the pointer; a by-value capture
    // stays immutable (is_const=true). env_capture_by_ref tells codegen to
    // double-dereference on read + store-through on write.
    for (size_t i = 0; i < f.lambda_captures.size(); ++i) {
        bool by_ref = i < f.lambda_capture_by_ref.size() && f.lambda_capture_by_ref[i];
        Var v;
        v.name = f.lambda_captures[i];
        v.ty = intern(*f.lambda_capture_types[i]);
        v.is_const = !by_ref;          // by-ref captures are mutable; by-value immutable
        v.local_array_view = false;
        v.is_env_capture = true;
        v.env_offset = f.lambda_capture_offsets[i];
        v.env_capture_by_ref = by_ref;
        // GA-SAFE-11: preserve const-view provenance across lambda captures.
        if (v.ty && (v.ty->is_slice || type_contains_slice(v.ty))) {
            for (size_t si = scopes.size(); si > 1; --si) {
                bool found = false;
                for (const Var& ov : scopes[si - 2]) {
                    if (ov.name == v.name) {
                        v.const_view_of = ov.const_view_of;
                        v.const_view_fields = ov.const_view_fields;
                        v.const_view_elem = ov.const_view_elem;
                        found = true;
                        break;
                    }
                }
                if (found) break;
            }
        }
        scopes.back().push_back(std::move(v));
    }
    // Bind the declared params (params[1..]) normally.
    for (size_t i = 1; i < f.params.size(); ++i) {
        declare(f.params[i].name, intern(*f.params[i].ty), false, false, f.params[i].loc);
    }
    const Type* ret_ty = intern(*f.ret);
    bool returns = false;
    nonret_stmt = nullptr; nonret_hint.clear();
    check_block(f.body, ret_ty, returns);
    if (!ret_ty->is_void() && !returns) {
        std::string why;
        if (nonret_stmt && !f.body.stmts.empty() && nonret_stmt == static_cast<const void*>(f.body.stmts.back().get()) && !nonret_hint.empty())
            why = ": " + nonret_hint;
        sema_err("lambda not all paths return a value" + why, f.loc.line, f.loc.col);
    }
}

// #20 pre-pass: upgrade `fn(Args)->Ret` param types to is_lambda where a call
// site passes a lambda to that param. For each CallExpr to a same-module
// script fn, for each arg that is a LambdaExpr, if the callee's param at that
// position (offset by the receiver) is a fn-handle type WITH a recorded sig
// matching the lambda's sig, mutate that param's `ty` in place to is_lambda.
// This makes the param 16 bytes + dispatch as a lambda call in the callee's
// body. (The mutation is on the FuncDecl's shared_ptr<Type>, safe + permanent.)
void Checker::upgrade_lambda_param_types() {
    // #20 nested lambdas: a lambda fn's body CAN pass a lambda-typed value
    // to another fn (e.g. `apply(inner, 30)` inside an outer lambda's body),
    // so we MUST walk lambda fn bodies here too — otherwise the callee's
    // fn-handle param is never upgraded to is_lambda. (Previously skipped with
    // "synthetic lambda fns have no lambda-arg calls to upgrade", which only
    // held for non-nested lambdas.)
    //
    // K1 (F20): run to a fixpoint so a lambda FORWARDED through an already-
    // upgraded param (`fn outer(g: fn(i64)->i64) { return probe(g, 21); }`
    // called with a lambda) upgrades the inner callee's param too. Each pass
    // seeds lam_locals with the fn's own lambda-typed params, and `let X = Y`
    // aliases of a lambda flow propagate. Flows the pass still cannot see
    // (ternaries, struct fields, call results) are NOT silently bridged any
    // more: types_compatible rejects lambda<->handle, so they become clean
    // sema errors instead of a one-word ABI shift. Bounded: each pass either
    // upgrades at least one param (finitely many) or stops.
    // A program without a lambda (its body is a function of its own) and without a parameter of a lambda type has no such value: no walk.
    if (std::none_of(prog->funcs.begin(), prog->funcs.end(), [](const FuncDecl& fn) {
            return fn.is_lambda || std::any_of(fn.params.begin(), fn.params.end(), [](const Param& p) { return p.ty && p.ty->is_lambda; });
        })) return;
    do {
        lambda_upgrade_changed = false;
        for (auto& fn : prog->funcs) {
            std::unordered_set<std::string> lam_locals;  // this fn's lambda-valued names
            for (auto& p : fn.params)
                if (p.ty && p.ty->is_lambda) lam_locals.insert(p.name);
            prepass_ns = gns_of(fn); prepass_gns = gns_of(fn);
            upgrade_lambda_params_block(fn.body, lam_locals);
        }
    } while (lambda_upgrade_changed);
    prepass_ns.clear(); prepass_gns.clear();
}
void Checker::upgrade_lambda_params_block(Block& b, std::unordered_set<std::string>& lam_locals) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::upgrade_lambda_params_block");
    for (auto& s : b.stmts) upgrade_lambda_params_stmt(*s, lam_locals);
}
void Checker::upgrade_lambda_params_stmt(Stmt& s, std::unordered_set<std::string>& lam_locals) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::upgrade_lambda_params_stmt");
    if (auto* ls = ast_as<LetStmt*>(&s)) {
        if (ls->init) upgrade_lambda_params_expr(*ls->init, lam_locals);
        // track `let X = <LambdaExpr>` so a later `callee(..., X, ...)` upgrades
        // the callee's param (the lambda value flows through X).
        if (ls->init && ast_as<LambdaExpr*>(ls->init.get()))
            lam_locals.insert(ls->name);
        // K1: `let Y = X;` where X is a lambda flow aliases it (an untyped
        // let infers the lambda type from X).
        else if (ls->init && ls->is_auto) {
            if (auto* id = ast_as<Ident*>(ls->init.get()))
                if (lam_locals.count(id->name)) lam_locals.insert(ls->name);
        }
        return;
    }
    if (auto* es = ast_as<ExprStmt*>(&s)) { upgrade_lambda_params_expr(*es->expr, lam_locals); return; }
    if (auto* rs = ast_as<ReturnStmt*>(&s)) { if (rs->value) upgrade_lambda_params_expr(*rs->value, lam_locals); return; }
    if (auto* ds = ast_as<DeferStmt*>(&s)) { upgrade_lambda_params_expr(*ds->expr, lam_locals); return; }
    if (auto* dl = ast_as<DeleteStmt*>(&s)) { if (dl->expr) upgrade_lambda_params_expr(*dl->expr, lam_locals); return; }
    if (auto* is = ast_as<IfStmt*>(&s)) {
        for_each_if_arm(*is, [&](IfStmt& arm) {
            upgrade_lambda_params_expr(*arm.cond, lam_locals);
            upgrade_lambda_params_block(arm.then_b, lam_locals);
        }, [&](Block& eb) { upgrade_lambda_params_block(eb, lam_locals); });
        return;
    }
    if (auto* ws = ast_as<WhileStmt*>(&s)) { upgrade_lambda_params_expr(*ws->cond, lam_locals); upgrade_lambda_params_block(ws->body, lam_locals); return; }
    if (auto* ds = ast_as<DoWhileStmt*>(&s)) { upgrade_lambda_params_block(ds->body, lam_locals); upgrade_lambda_params_expr(*ds->cond, lam_locals); return; }
    if (auto* fe = ast_as<ForEachStmt*>(&s)) { upgrade_lambda_params_expr(*fe->iter, lam_locals); upgrade_lambda_params_block(fe->body, lam_locals); return; }
    if (auto* fs = ast_as<ForStmt*>(&s)) {
        if (fs->init) upgrade_lambda_params_stmt(*fs->init, lam_locals);
        if (fs->cond) upgrade_lambda_params_expr(*fs->cond, lam_locals);
        if (fs->step) upgrade_lambda_params_expr(*fs->step, lam_locals);
        upgrade_lambda_params_block(fs->body, lam_locals);
        return;
    }
    if (auto* bs = ast_as<BlockStmt*>(&s)) { upgrade_lambda_params_block(bs->block, lam_locals); return; }
    if (auto* sw = ast_as<SwitchStmt*>(&s)) {
        upgrade_lambda_params_expr(*sw->subject, lam_locals);
        for (auto& c : sw->cases) upgrade_lambda_params_block(c.body, lam_locals);
        return;
    }
    if (auto* ms = ast_as<MatchStmt*>(&s)) {
        upgrade_lambda_params_expr(*ms->subject, lam_locals);
        for (auto& arm : ms->arms) {
            if (arm.guard) upgrade_lambda_params_expr(*arm.guard, lam_locals);
            upgrade_lambda_params_block(arm.body, lam_locals);
        }
        return;
    }
    if (auto* tc = ast_as<TryCatchStmt*>(&s)) { upgrade_lambda_params_block(tc->try_body, lam_locals); for (auto& cc : tc->catches) upgrade_lambda_params_block(cc.body, lam_locals); return; }
    if (auto* th = ast_as<ThrowStmt*>(&s)) { if (th->value) upgrade_lambda_params_expr(*th->value, lam_locals); return; }
    if (auto* ys = ast_as<YieldStmt*>(&s)) { if (ys->value) upgrade_lambda_params_expr(*ys->value, lam_locals); return; }
}
void Checker::upgrade_lambda_params_expr(Expr& e, const std::unordered_set<std::string>& lam_locals) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::upgrade_lambda_params_expr");
    if (auto* c = ast_as<CallExpr*>(&e)) {
        if (c->receiver) upgrade_lambda_params_expr(*c->receiver, lam_locals);
        if (c->indirect_target) upgrade_lambda_params_expr(*c->indirect_target, lam_locals);
        if (c->lambda_target) upgrade_lambda_params_expr(*c->lambda_target, lam_locals);
        for (auto& a : c->args) upgrade_lambda_params_expr(*a, lam_locals);
        // Only same-module script calls (a named callee in script_slots, no
        // module_alias, not native/indirect/lambda-call) can have their param
        // types upgraded. Skip native/cross-module/indirect calls.
        // K1-NS-UPGRADE: resolve the callee exactly as check_expr will
        // (qualified key, namespace-aware); a bare-name FuncDecl match
        // upgraded a same-named fn in another namespace instead.
        if (const std::string key = resolve_script_call_key(*c, prepass_ns); !key.empty()) {
            {
                FuncDecl* callee = find_fn_by_key(key);
                if (callee && !callee->is_lambda) {
                    size_t off = c->receiver ? 1 : 0;
                    for (size_t i = 0; i < c->args.size(); ++i) {
                        // An arg is a lambda flow if it is directly a LambdaExpr
                        // OR an Ident naming a `let X = <lambda>` local.
                        LambdaExpr* le = ast_as<LambdaExpr*>(c->args[i].get());
                        if (!le) {
                            if (auto* id = ast_as<Ident*>(c->args[i].get())) {
                                if (lam_locals.count(id->name)) {
                                    // find the let's lambda to get its sig
                                    // (walk this fn's body for the let — but we
                                    // don't have it here; instead, look up the
                                    // lambda's synthetic fn by reconstructing
                                    // the name is not feasible. So: skip sig
                                    // check for an Ident arg; upgrade iff the
                                    // param is ANY `fn(Args)->Ret` with the
                                    // right ARITY — the actual sig match is
                                    // enforced at the call site by check_expr.)
                                    size_t pidx = off + i;
                                    if (pidx < callee->params.size()) {
                                        Type& pt = *callee->params[pidx].ty;
                                        if (pt.is_fn_handle && pt.has_recorded_sig) {
                                            pt.is_fn_handle = false;
                                            pt.is_lambda = true;
                                            lambda_upgrade_changed = true;
                                        }
                                    }
                                }
                            }
                        }
                        if (le) {
                            size_t pidx = off + i;
                            if (pidx < callee->params.size()) {
                                Type& pt = *callee->params[pidx].ty;
                                // upgrade a `fn(Args)->Ret` fn-handle param to
                                // is_lambda iff the recorded sig matches the
                                // lambda's declared sig.
                                if (pt.is_fn_handle && pt.has_recorded_sig &&
                                    pt.recorded_params.size() == le->params.size()) {
                                    bool sig_match = true;
                                    for (size_t j = 0; j < le->params.size(); ++j) {
                                        if (!pt.recorded_params[j]->same(*le->params[j].ty)) { sig_match = false; break; }
                                    }
                                    if (sig_match && le->ret && pt.recorded_ret &&
                                        pt.recorded_ret->same(*le->ret)) {
                                        pt.is_fn_handle = false;
                                        pt.is_lambda = true;
                                        lambda_upgrade_changed = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        return;
    }
    if (auto* b = ast_as<BinExpr*>(&e)) { upgrade_lambda_params_expr(*b->lhs, lam_locals); upgrade_lambda_params_expr(*b->rhs, lam_locals); return; }
    if (auto* u = ast_as<UnaryExpr*>(&e)) { upgrade_lambda_params_expr(*u->operand, lam_locals); return; }
    if (auto* c = ast_as<CastExpr*>(&e)) { upgrade_lambda_params_expr(*c->operand, lam_locals); return; }
    if (auto* t = ast_as<TernaryExpr*>(&e)) { upgrade_lambda_params_expr(*t->cond, lam_locals); upgrade_lambda_params_expr(*t->then_e, lam_locals); upgrade_lambda_params_expr(*t->else_e, lam_locals); return; }
    if (auto* a = ast_as<AssignExpr*>(&e)) { if (a->target) upgrade_lambda_params_expr(*a->target, lam_locals); if (a->value) upgrade_lambda_params_expr(*a->value, lam_locals); return; }
    if (auto* ix = ast_as<IndexExpr*>(&e)) { upgrade_lambda_params_expr(*ix->base, lam_locals); upgrade_lambda_params_expr(*ix->index, lam_locals); return; }
    if (auto* fl = ast_as<FieldExpr*>(&e)) { upgrade_lambda_params_expr(*fl->base, lam_locals); return; }
    if (auto* sl = ast_as<StructLit*>(&e)) { for (auto& kv : sl->fields) upgrade_lambda_params_expr(*kv.second, lam_locals); return; }
    if (auto* ne = ast_as<NewExpr*>(&e)) {
        for (auto& kv : ne->fields) if (kv.second) upgrade_lambda_params_expr(*kv.second, lam_locals);
        for (auto& a : ne->args) if (a) upgrade_lambda_params_expr(*a, lam_locals);
        return;
    }
    if (auto* d = ast_as<DerefExpr*>(&e)) { if (d->operand) upgrade_lambda_params_expr(*d->operand, lam_locals); return; }
    if (auto* al = ast_as<ArrayLit*>(&e)) { for (auto& el : al->elements) upgrade_lambda_params_expr(*el, lam_locals); return; }
    // a nested LambdaExpr is checked on its own; its body's lambda-arg calls
    // are upgraded when THIS walk reaches the nested lambda's synthetic fn's
    // body (the outer loop visits all prog->funcs including nested synthetic
    // fns). So do NOT recurse into the LambdaExpr here.
}

// ============================================================================
// constexpr fn evaluation (Tier 1) — compile-time interpreter
// ============================================================================
// A bounded tree-walking interpreter that evaluates a constexpr fn call at
// sema time. Produces a compile-time i64 result that replaces the call site
// (an IntLit), so downstream consumers (case labels, global inits, codegen
// const-fold) see the literal directly. Only i64 integer fns are supported
// in this increment; float/bool/struct fns skip constexpr eval.
//
// Bounds: max 256 nested constexpr calls; CE_MAX_TOTAL_ITERS loop iterations
// per call frame; and (security audit F107/F108) ONE step budget per
// top-level fold - every evaluated node and call is charged, shared by all
// nested calls - plus a per-compilation step cap and a nesting/stack bound.
// Exceeding any returns false (the call falls back to a runtime call — no
// error, the fn is still callable at runtime). A zero divisor in Div/Mod, an
// signed MIN / -1 overflow (F126, every width), or a value outside the fn's declared
// integer range (F6: the runtime would narrow it) also returns false, so the
// runtime path traps / computes exactly as an unfolded call would.
// ============================================================================

// F107/F108: charge one step against the per-fold and per-compilation
// budgets and check the evaluator's nesting/stack bound. ce_eval_depth is
// incremented by the caller's scope guard.
bool Checker::ce_charge(std::string& err) {
    if (ce_eval_depth > safety::platform_depth_cap(MAX_SEMA_PREPASS_DEPTH) || safety::stack_exhausted()) {
        err = "constexpr: evaluation nested too deeply";
        return false;
    }
    if (++ce_fold_steps > CE_MAX_FOLD_STEPS || ++ce_compile_steps > CE_MAX_COMPILE_STEPS) {
        err = "constexpr: evaluation budget exceeded";
        return false;
    }
    return true;
}
namespace { struct CeDepthScope { int& d; explicit CeDepthScope(int& x) : d(x) { ++d; } ~CeDepthScope() { --d; } }; }

bool Checker::ce_eval_len(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err) {
    CeDepthScope scope(ce_eval_depth);
    if (!ce_charge(err)) return false;
    if (auto* slit = ast_as<const StringLit*>(&e)) {
        out = int64_t(slit->s.size());
        return true;
    }
    if (auto* al = ast_as<const ArrayLit*>(&e)) {
        if (al->repeat > 0) {
            if (al->elements.size() != 1 || !al->elements[0]) return false;
            int64_t tmp = 0;
            if (!ce_eval_expr(*al->elements[0], tmp, ctx, err)) return false;
            out = int64_t(al->repeat);
            return true;
        }
        for (const auto& el : al->elements) {
            int64_t tmp = 0;
            if (!el || !ce_eval_expr(*el, tmp, ctx, err)) return false;
        }
        out = int64_t(al->elements.size());
        return true;
    }
    if (auto* v = ast_as<const ViewExpr*>(&e)) {
        if (!v->base) return false;
        int64_t base_len = 0;
        if (!ce_eval_len(*v->base, base_len, ctx, err)) return false;
        int64_t lo = 0, hi = base_len;
        if (v->lo && !ce_eval_expr(*v->lo, lo, ctx, err)) return false;
        if (v->hi && !ce_eval_expr(*v->hi, hi, ctx, err)) return false;
        if (lo < 0 || hi < lo || hi > base_len) {
            err = "constexpr: slice bounds out of range";
            return false;
        }
        out = hi - lo;
        return true;
    }
    if (auto* id = ast_as<const Ident*>(&e)) {
        for (int i = int(ctx.scopes.size()) - 1; i >= 0; --i) {
            auto lit = ctx.len_scopes[size_t(i)].find(id->name);
            if (lit != ctx.len_scopes[size_t(i)].end()) {
                if (lit->second < 0) return false;
                out = lit->second;
                return true;
            }
            if (ctx.scopes[size_t(i)].count(id->name)) return false;
        }
        if (const GlobalVar* gi = find_global_in(id->name, ctx.ns)) {
            if (gi->ty && !gi->ty->is_slice && gi->ty->array_len > 0 && !gi->ty->is_gc_ref) {
                out = int64_t(gi->ty->array_len);
                return true;
            }
        }
        return false;
    }
    return false;
}

bool Checker::ce_eval_expr(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err) {
    CeDepthScope scope(ce_eval_depth);
    if (!ce_charge(err)) return false;
    if (!ce_eval_expr_impl(e, out, ctx, err)) return false;
    if (out < ctx.lo || out > ctx.hi) {
        err = "constexpr: value outside the fn's declared integer range (runtime would wrap)";
        return false;
    }
    return true;
}
bool Checker::ce_eval_stmt(const Stmt& s, ConstEvalCtx& ctx, std::string& err) {
    CeDepthScope scope(ce_eval_depth);
    if (!ce_charge(err)) return false;
    return ce_eval_stmt_impl(s, ctx, err);
}

// D2 (--debug): a constexpr evaluation that would overflow the fn's signed width
// bails out (the fold is abandoned and the run-time call traps instead).
// ctx.lo != 0 marks a narrow signed fn; lo == 0 is i64 (or unsigned: a harmless
// conservative bail).
template <class Ctx>
static bool ce_checked_overflow(bool on, const Ctx& ctx, ::ember::checked::Op op,
                                int64_t a, int64_t b) {
    if (!on) return false;
    const int bits = ctx.lo == INT8_MIN ? 8 : ctx.lo == INT16_MIN ? 16 : ctx.lo == INT32_MIN ? 32 : 64;
    return checked::signed_overflows(op, a, b, bits);
}

bool Checker::ce_eval_expr_impl(const Expr& e, int64_t& out, ConstEvalCtx& ctx, std::string& err) {
    if (auto* lit = ast_as<const IntLit*>(&e)) {
        out = lit->v; return true;
    }
    if (auto* lit = ast_as<const BoolLit*>(&e)) {
        out = lit->v ? 1 : 0; return true;
    }
    if (auto* u = ast_as<const UnaryExpr*>(&e)) {
        int64_t v;
        if (!ce_eval_expr(*u->operand, v, ctx, err)) return false;
        switch (u->op) {
        case UnaryExpr::Op::Neg:
            if (!is_source_int_lit(u->operand.get()) &&
                ce_checked_overflow(checked_arith_, ctx, checked::Op::Neg, v, 0)) {
                err = "constexpr: signed overflow (debug build)"; return false;
            }
            out = bit_cast_i64(uint64_t(0) - uint64_t(v)); return true;
        case UnaryExpr::Op::BitNot: out = ~v; return true;
        case UnaryExpr::Op::Not:    out = v ? 0 : 1; return true;
        }
        return false;
    }
    if (auto* b = ast_as<const BinExpr*>(&e)) {
        // short-circuit logical ops
        if (b->op == BinExpr::Op::LAnd) {
            int64_t l;
            if (!ce_eval_expr(*b->lhs, l, ctx, err)) return false;
            if (!l) { out = 0; return true; }
            int64_t r;
            if (!ce_eval_expr(*b->rhs, r, ctx, err)) return false;
            out = r ? 1 : 0; return true;
        }
        if (b->op == BinExpr::Op::LOr) {
            int64_t l;
            if (!ce_eval_expr(*b->lhs, l, ctx, err)) return false;
            if (l) { out = 1; return true; }
            int64_t r;
            if (!ce_eval_expr(*b->rhs, r, ctx, err)) return false;
            out = r ? 1 : 0; return true;
        }
        int64_t l, r;
        if (!ce_eval_expr(*b->lhs, l, ctx, err)) return false;
        if (!ce_eval_expr(*b->rhs, r, ctx, err)) return false;
        if (b->op == BinExpr::Op::Add || b->op == BinExpr::Op::Sub || b->op == BinExpr::Op::Mul) {
            if (ce_checked_overflow(checked_arith_, ctx,
                    b->op == BinExpr::Op::Add ? checked::Op::Add
                    : b->op == BinExpr::Op::Sub ? checked::Op::Sub : checked::Op::Mul, l, r)) {
                err = "constexpr: signed overflow (debug build)"; return false;
            }
        }
        switch (b->op) {
        case BinExpr::Op::Add: out = bit_cast_i64(uint64_t(l) + uint64_t(r)); return true;
        case BinExpr::Op::Sub: out = bit_cast_i64(uint64_t(l) - uint64_t(r)); return true;
        case BinExpr::Op::Mul: out = bit_cast_i64(uint64_t(l) * uint64_t(r)); return true;
        case BinExpr::Op::And: out = l & r; return true;
        case BinExpr::Op::Or:  out = l | r; return true;
        case BinExpr::Op::Xor: out = l ^ r; return true;
        case BinExpr::Op::Shl: out = bit_cast_i64(uint64_t(l) << (r & 63)); return true;
        case BinExpr::Op::Shr: {
            int sh = int(r & 63);
            uint64_t ur = uint64_t(l) >> sh;
            if (sh != 0 && l < 0) ur |= ~((1ULL << (64 - sh)) - 1);
            out = bit_cast_i64(ur); return true;
        }
        // F126: INT64_MIN / -1 (and %) is signed-overflow UB in host C++
        // (SIGFPE on x86-64 hosts). Fail the fold so the runtime call traps
        // exactly like the non-constexpr path.
        case BinExpr::Op::Div:
            if (r == 0) { err = "constexpr division by zero"; return false; }
            if (r == -1 && (l == INT64_MIN || (ctx.lo != 0 && l == ctx.lo))) { err = "constexpr signed division overflow"; return false; }
            out = l / r; return true;
        case BinExpr::Op::Mod:
            if (r == 0) { err = "constexpr modulo by zero"; return false; }
            if (r == -1 && (l == INT64_MIN || (ctx.lo != 0 && l == ctx.lo))) { err = "constexpr signed division overflow"; return false; }
            out = l % r; return true;
        case BinExpr::Op::Eq: out = (l == r) ? 1 : 0; return true;
        case BinExpr::Op::Neq: out = (l != r) ? 1 : 0; return true;
        case BinExpr::Op::Lt: out = (l < r) ? 1 : 0; return true;
        case BinExpr::Op::Le: out = (l <= r) ? 1 : 0; return true;
        case BinExpr::Op::Gt: out = (l > r) ? 1 : 0; return true;
        case BinExpr::Op::Ge: out = (l >= r) ? 1 : 0; return true;
        default: return false;
        }
    }
    if (auto* fl = ast_as<const FieldExpr*>(&e)) {
        if (fl->field == "len" && fl->base) {
            if (fl->is_len && fl->len_const >= 0) { out = fl->len_const; return true; }
            return ce_eval_len(*fl->base, out, ctx, err);
        }
        return false;
    }
    if (auto* id = ast_as<const Ident*>(&e)) {
        for (int i = int(ctx.scopes.size()) - 1; i >= 0; --i) {
            auto lit = ctx.len_scopes[size_t(i)].find(id->name);
            if (lit != ctx.len_scopes[size_t(i)].end() && lit->second >= 0) {
                err = "constexpr: '" + id->name + "' is a slice/array, not a scalar";
                return false;
            }
            auto it = ctx.scopes[size_t(i)].find(id->name);
            if (it != ctx.scopes[size_t(i)].end()) { out = it->second; return true; }
        }
        err = "constexpr: unknown variable '" + id->name + "'";
        return false;
    }
    if (auto* c = ast_as<const CallExpr*>(&e)) {
        // Only direct calls to constexpr script fns with all-constant args.
        // Indirect / native / cross-module / method calls are not foldable.
        if (c->is_indirect || c->receiver || !c->module_alias.empty()) return false;
        const FuncDecl* fn = ce_find_fn(resolve_script_call_key(*c, ctx.ns));
        if (!fn || !fn->is_constexpr) return false;
        // i64 integer fns only in this increment
        if (!fn->ret || !is_num_int(fn->ret)) return false;
        for (auto& p : fn->params)
            if (!p.ty || !is_num_int(p.ty)) return false;
        if (c->args.size() != fn->params.size()) return false;
        std::vector<int64_t> arg_vals;
        arg_vals.reserve(c->args.size());
        for (auto& a : c->args) {
            int64_t v;
            if (!ce_eval_expr(*a, v, ctx, err)) return false;
            arg_vals.push_back(v);
        }
        return eval_constexpr_fn(*fn, arg_vals, out, err, ctx.depth + 1);
    }
    if (auto* t = ast_as<const TernaryExpr*>(&e)) {
        int64_t c;
        if (!ce_eval_expr(*t->cond, c, ctx, err)) return false;
        return ce_eval_expr(c ? *t->then_e : *t->else_e, out, ctx, err);
    }
    if (auto* c = ast_as<const CastExpr*>(&e)) {
        if (c->to && c->to->prim == Prim::Void && !c->to->is_slice && !c->to->is_gc_ref && !c->to->is_lambda && c->to->array_len == 0) {
            // `n as E` before the types are known (this runs first): E by its name. A number that is no value of E is not folded: the call stays one,
            // and traps when it runs. (A u64 behind the enum: its large values have no place in `out`.)
            const auto teit = typed_enum_backing.find(c->to->struct_name);
            if (teit == typed_enum_backing.end() || teit->second == Prim::U64 || !prog) return false;
            if (!ce_eval_expr(*c->operand, out, ctx, err)) return false;
            for (const auto& en : prog->enums) {
                if (en.name != c->to->struct_name) continue;
                for (const auto& v : en.variants) if (v.resolved == out) return true;
            }
            return false;
        }
        // int-to-int casts: evaluate the operand (i64 holds all integer widths)
        if (!c->to || !is_num_int(c->to)) return false;
        if (!ce_eval_expr(*c->operand, out, ctx, err)) return false;
        // `n as E` with a run-time check: only a number that is a value of E is folded; any other stays a call that traps when it runs
        if (c->enum_check && !enum_cast_value_ok(c->enum_ranges, out, c->operand->ty && c->operand->ty->prim == Prim::U64, c->to->prim == Prim::U64))
            return false;
        return true;
    }
    if (auto* a = ast_as<const AssignExpr*>(&e)) {
        // Only Ident targets are supported in the i64 interpreter.
        auto* id = ast_as<Ident*>(a->target.get());
        if (!id) return false;
        int64_t rhs;
        if (!ce_eval_expr(*a->value, rhs, ctx, err)) return false;
        if (a->compound) {
            // A compound-assign (x += rhs) requires x to already exist in an
            // enclosing scope. If it isn't found, cur would be read
            // uninitialized below — detect that and fail the eval instead.
            bool found = false;
            int64_t cur = 0;
            for (int i = int(ctx.scopes.size()) - 1; i >= 0; --i) {
                auto lit = ctx.len_scopes[size_t(i)].find(id->name);
                if (lit != ctx.len_scopes[size_t(i)].end() && lit->second >= 0) break;
                auto it = ctx.scopes[size_t(i)].find(id->name);
                if (it != ctx.scopes[size_t(i)].end()) { cur = it->second; found = true; break; }
            }
            if (!found) {
                err = "constexpr: compound-assign to unknown variable '" + id->name + "'";
                return false;
            }
            // replicate BinExpr arithmetic for the compound op
            int64_t tmp = 0;
            if (*a->compound == BinExpr::Op::Add || *a->compound == BinExpr::Op::Sub ||
                *a->compound == BinExpr::Op::Mul) {
                if (ce_checked_overflow(checked_arith_, ctx,
                        *a->compound == BinExpr::Op::Add ? checked::Op::Add
                        : *a->compound == BinExpr::Op::Sub ? checked::Op::Sub : checked::Op::Mul, cur, rhs)) {
                    err = "constexpr: signed overflow (debug build)"; return false;
                }
            }
            switch (*a->compound) {
            case BinExpr::Op::Add: tmp = bit_cast_i64(uint64_t(cur) + uint64_t(rhs)); break;
            case BinExpr::Op::Sub: tmp = bit_cast_i64(uint64_t(cur) - uint64_t(rhs)); break;
            case BinExpr::Op::Mul: tmp = bit_cast_i64(uint64_t(cur) * uint64_t(rhs)); break;
            case BinExpr::Op::Div:
                if (rhs == 0) { err = "constexpr division by zero"; return false; }
                if (rhs == -1 && (cur == INT64_MIN || (ctx.lo != 0 && cur == ctx.lo))) { err = "constexpr signed division overflow"; return false; }
                tmp = cur / rhs; break;
            case BinExpr::Op::Mod:
                if (rhs == 0) { err = "constexpr modulo by zero"; return false; }
                if (rhs == -1 && (cur == INT64_MIN || (ctx.lo != 0 && cur == ctx.lo))) { err = "constexpr signed division overflow"; return false; }
                tmp = cur % rhs; break;
            case BinExpr::Op::And: tmp = cur & rhs; break;
            case BinExpr::Op::Or:  tmp = cur | rhs; break;
            case BinExpr::Op::Xor: tmp = cur ^ rhs; break;
            case BinExpr::Op::Shl: tmp = bit_cast_i64(uint64_t(cur) << (rhs & 63)); break;
            case BinExpr::Op::Shr: {
                int sh = int(rhs & 63);
                uint64_t ur = uint64_t(cur) >> sh;
                if (sh != 0 && cur < 0) ur |= ~((1ULL << (64 - sh)) - 1);
                tmp = bit_cast_i64(ur); break;
            }
            default: return false;
            }
            rhs = tmp;
            if (rhs < ctx.lo || rhs > ctx.hi) {
                err = "constexpr: value outside the fn's declared integer range (runtime would wrap)";
                return false;
            }
        }
        for (int i = int(ctx.scopes.size()) - 1; i >= 0; --i) {
            auto lit = ctx.len_scopes[size_t(i)].find(id->name);
            if (lit != ctx.len_scopes[size_t(i)].end() && lit->second >= 0) break;
            auto it = ctx.scopes[size_t(i)].find(id->name);
            if (it != ctx.scopes[size_t(i)].end()) { it->second = rhs; out = rhs; return true; }
        }
        err = "constexpr: assignment to unknown variable '" + id->name + "'";
        return false;
    }
    // FloatLit, StringLit, FnHandleExpr, SizeofExpr, OffsetofExpr,
    // StructLit, ArrayLit, EnumAccessExpr (already lowered), FieldExpr,
    // IndexExpr, ViewExpr: not supported in the i64 constexpr interpreter.
    return false;
}

bool Checker::ce_eval_block(const Block& b, ConstEvalCtx& ctx, std::string& err) {
    ctx.scopes.emplace_back();
    ctx.len_scopes.emplace_back();
    for (auto& s : b.stmts) {
        if (!ce_eval_stmt(*s, ctx, err)) {
            ctx.scopes.pop_back();
            ctx.len_scopes.pop_back();
            return false;
        }
        if (ctx.returned || ctx.broke || ctx.continued) break;
    }
    ctx.scopes.pop_back();
    ctx.len_scopes.pop_back();
    return true;
}

bool Checker::ce_eval_stmt_impl(const Stmt& s, ConstEvalCtx& ctx, std::string& err) {
    if (auto* es = ast_as<const ExprStmt*>(&s)) {
        int64_t v;
        return ce_eval_expr(*es->expr, v, ctx, err);
    }
    if (auto* ls = ast_as<const LetStmt*>(&s)) {
        if (ctx.scopes.empty()) { ctx.scopes.emplace_back(); ctx.len_scopes.emplace_back(); }
        const bool is_fixed_arr = ls->ty && !ls->ty->is_slice && ls->ty->array_len > 0 && !ls->ty->is_gc_ref;
        const bool is_slice_decl = ls->ty && ls->ty->is_slice && !ls->ty->is_gc_ref;
        if (is_fixed_arr) {
            if (ls->init) {
                int64_t init_len = -1;
                if (!ce_eval_len(*ls->init, init_len, ctx, err)) return false;
                if (init_len != int64_t(ls->ty->array_len)) return false;
            }
            ctx.len_scopes.back()[ls->name] = int64_t(ls->ty->array_len);
            ctx.scopes.back().erase(ls->name);
            return true;
        }
        if (is_slice_decl && ls->init) {
            int64_t init_len = -1;
            if (!ce_eval_len(*ls->init, init_len, ctx, err)) return false;
            ctx.len_scopes.back()[ls->name] = init_len;
            ctx.scopes.back().erase(ls->name);
            return true;
        }
        if (ls->is_auto && ls->init && ast_as<const ViewExpr*>(ls->init.get())) {
            int64_t init_len = -1;
            if (!ce_eval_len(*ls->init, init_len, ctx, err)) return false;
            ctx.len_scopes.back()[ls->name] = init_len;
            ctx.scopes.back().erase(ls->name);
            return true;
        }
        int64_t v = 0;
        if (ls->init) {
            if (!ce_eval_expr(*ls->init, v, ctx, err)) return false;
        }
        ctx.scopes.back()[ls->name] = v;
        ctx.len_scopes.back()[ls->name] = -1;
        return true;
    }
    if (auto* is = ast_as<const IfStmt*>(&s)) {
        // else-if arms in a loop (else_if_next), not one nested
        // ce_eval_block + ce_eval_stmt per arm. Each skipped arm is still
        // charged one step, as the nested statement was.
        for (const IfStmt* cur = is;;) {
            int64_t c;
            if (!ce_eval_expr(*cur->cond, c, ctx, err)) return false;
            if (c) return ce_eval_block(cur->then_b, ctx, err);
            const IfStmt* nx = else_if_next(*cur);
            if (!nx) return cur->has_else ? ce_eval_block(cur->else_b, ctx, err) : true;
            if (!ce_charge(err)) return false;
            cur = nx;
        }
    }
    if (auto* ws = ast_as<const WhileStmt*>(&s)) {
        while (true) {
            int64_t c;
            if (!ce_eval_expr(*ws->cond, c, ctx, err)) return false;
            if (!c) break;
            // Charge the shared TOTAL iteration budget (not a per-loop
            // counter) so nested loops cannot multiply past it (a per-loop
            // 100k cap is bypassed by N nested loops = 100k^N iters). The
            // budget is shared across every loop at every nesting level in
            // this eval, making the bound a real total-work bound.
            if (++ctx.total_iters > CE_MAX_TOTAL_ITERS) {
                err = "constexpr loop exceeded iteration limit"; return false;
            }
            ctx.broke = false; ctx.continued = false;
            if (!ce_eval_block(ws->body, ctx, err)) return false;
            if (ctx.returned) break;
            if (ctx.broke) { ctx.broke = false; break; }
            // continued or fell through: keep looping
        }
        return true;
    }
    if (auto* fs = ast_as<const ForStmt*>(&s)) {
        // for-init runs in a scope that wraps the whole loop (the loop var
        // persists across iterations, same as runtime semantics)
        ctx.scopes.emplace_back();
        ctx.len_scopes.emplace_back();
        if (fs->init) {
            if (!ce_eval_stmt(*fs->init, ctx, err)) { ctx.scopes.pop_back(); ctx.len_scopes.pop_back(); return false; }
        }
        while (true) {
            if (fs->cond) {
                int64_t c;
                if (!ce_eval_expr(*fs->cond, c, ctx, err)) { ctx.scopes.pop_back(); ctx.len_scopes.pop_back(); return false; }
                if (!c) break;
            }
            // Shared TOTAL iteration budget (see WhileStmt above): nested
            // loops cannot multiply past this single per-eval budget.
            if (++ctx.total_iters > CE_MAX_TOTAL_ITERS) {
                err = "constexpr loop exceeded iteration limit"; ctx.scopes.pop_back(); ctx.len_scopes.pop_back(); return false;
            }
            ctx.broke = false; ctx.continued = false;
            if (!ce_eval_block(fs->body, ctx, err)) { ctx.scopes.pop_back(); ctx.len_scopes.pop_back(); return false; }
            if (ctx.returned) break;
            if (ctx.broke) { ctx.broke = false; break; }
            if (fs->step) {
                int64_t v;
                if (!ce_eval_expr(*fs->step, v, ctx, err)) { ctx.scopes.pop_back(); ctx.len_scopes.pop_back(); return false; }
            }
        }
        ctx.scopes.pop_back();
        ctx.len_scopes.pop_back();
        return true;
    }
    if (auto* ds = ast_as<const DoWhileStmt*>(&s)) {
        while (true) {
            ctx.broke = false; ctx.continued = false;
            if (!ce_eval_block(ds->body, ctx, err)) return false;
            if (ctx.returned) break;
            if (ctx.broke) { ctx.broke = false; break; }
            int64_t c;
            if (!ce_eval_expr(*ds->cond, c, ctx, err)) return false;
            if (!c) break;
            // Shared TOTAL iteration budget (see WhileStmt above).
            if (++ctx.total_iters > CE_MAX_TOTAL_ITERS) {
                err = "constexpr loop exceeded iteration limit"; return false;
            }
        }
        return true;
    }
    if (auto* rs = ast_as<const ReturnStmt*>(&s)) {
        if (rs->value) {
            if (!ce_eval_expr(*rs->value, ctx.result, ctx, err)) return false;
        } else {
            ctx.result = 0;
        }
        ctx.returned = true;
        return true;
    }
    if (ast_as<const BreakStmt*>(&s)) {
        ctx.broke = true;
        return true;
    }
    if (ast_as<const ContinueStmt*>(&s)) {
        ctx.continued = true;
        return true;
    }
    if (auto* bs = ast_as<const BlockStmt*>(&s)) {
        return ce_eval_block(bs->block, ctx, err);
    }
    // SwitchStmt, MatchStmt, ForEachStmt, DeferStmt: not supported in the
    // i64 constexpr interpreter — return false so the call falls back to
    // runtime (sema still type-checks the body normally).
    return false;
}

bool Checker::eval_constexpr_fn(const FuncDecl& fn, const std::vector<int64_t>& arg_values,
                                int64_t& result_out, std::string& err, int depth) {
    if (depth > 256) { err = "constexpr recursion depth exceeded"; return false; }
    CeDepthScope scope(ce_eval_depth);
    if (!ce_charge(err)) return false;   // F107: every call is charged
    ConstEvalCtx ctx;
    ctx.depth = depth;
    ctx.ns = gns_of(fn);
    ce_fn_value_range(fn, ctx.lo, ctx.hi);
    ctx.scopes.emplace_back();
    ctx.len_scopes.emplace_back();
    // bind params (F6: an argument outside the fn's value range - e.g. 200
    // for an i8 param - would be narrowed at runtime: refuse to fold)
    for (size_t i = 0; i < fn.params.size() && i < arg_values.size(); ++i) {
        if (arg_values[i] < ctx.lo || arg_values[i] > ctx.hi) {
            err = "constexpr: argument outside the parameter's integer range";
            return false;
        }
        ctx.scopes.back()[fn.params[i].name] = arg_values[i];
    }
    // walk body
    for (auto& s : fn.body.stmts) {
        if (!ce_eval_stmt(*s, ctx, err)) return false;
        if (ctx.returned) break;
    }
    if (ctx.result < ctx.lo || ctx.result > ctx.hi) {
        err = "constexpr: result outside the fn's declared integer range";
        return false;
    }
    result_out = ctx.result;
    return true;
}

// F6: intersect the integer ranges of every type a constexpr fn's evaluation
// can be normalized to: its params and return, annotated lets, cast targets,
// typed literals (lowered enum variants / folded constexpr calls) and the
// return types of constexpr fns it calls. Non-integer types (bool) don't
// narrow; a type with no integer range leaves the bound unchanged.
void Checker::ce_fn_value_range(const FuncDecl& fn, int64_t& lo, int64_t& hi) {
    auto cached = ce_range_cache.find(&fn);
    if (cached != ce_range_cache.end()) { lo = cached->second.first; hi = cached->second.second; return; }
    lo = INT64_MIN; hi = INT64_MAX;
    auto narrow = [&](const Type* t) {
        int64_t tl, th;
        if (t && int_type_range(t, tl, th)) { lo = std::max(lo, tl); hi = std::min(hi, th); }
    };
    narrow(fn.ret.get());
    for (const auto& p : fn.params) narrow(p.ty.get());
    std::function<void(const Expr&)> walk_e;
    std::function<void(const Block&)> walk_b;
    std::function<void(const Stmt&)> walk_s = [&](const Stmt& st) {
        if (auto* ls = ast_as<const LetStmt*>(&st)) {
            if (!ls->is_auto && ls->ty) narrow(ls->ty.get());
            if (ls->init) walk_e(*ls->init);
        } else if (auto* es = ast_as<const ExprStmt*>(&st)) { walk_e(*es->expr);
        } else if (auto* rs = ast_as<const ReturnStmt*>(&st)) { if (rs->value) walk_e(*rs->value);
        } else if (auto* is = ast_as<const IfStmt*>(&st)) {
            for_each_if_arm(*is, [&](const IfStmt& arm) { walk_e(*arm.cond); walk_b(arm.then_b); },
                            [&](const Block& eb) { walk_b(eb); });
        } else if (auto* ws = ast_as<const WhileStmt*>(&st)) { walk_e(*ws->cond); walk_b(ws->body);
        } else if (auto* ds = ast_as<const DoWhileStmt*>(&st)) { walk_b(ds->body); if (ds->cond) walk_e(*ds->cond);
        } else if (auto* fs = ast_as<const ForStmt*>(&st)) {
            if (fs->init) walk_s(*fs->init); if (fs->cond) walk_e(*fs->cond); if (fs->step) walk_e(*fs->step);
            walk_b(fs->body);
        } else if (auto* bs = ast_as<const BlockStmt*>(&st)) { walk_b(bs->block); }
        // other statements make ce_eval_stmt fail anyway
    };
    walk_b = [&](const Block& b) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ce_fn_value_range");
        for (const auto& st : b.stmts) walk_s(*st);
    };
    walk_e = [&](const Expr& e) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ce_fn_value_range");
        if (auto* lit = ast_as<const IntLit*>(&e)) { narrow(lit->ty); return; }
        if (auto* u = ast_as<const UnaryExpr*>(&e)) { walk_e(*u->operand); return; }
        if (auto* b = ast_as<const BinExpr*>(&e)) { walk_e(*b->lhs); walk_e(*b->rhs); return; }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) { walk_e(*t->cond); walk_e(*t->then_e); walk_e(*t->else_e); return; }
        if (auto* c = ast_as<const CastExpr*>(&e)) { narrow(c->to.get()); walk_e(*c->operand); return; }
        if (auto* a = ast_as<const AssignExpr*>(&e)) { if (a->target) walk_e(*a->target); if (a->value) walk_e(*a->value); return; }
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            if (const FuncDecl* f = ce_find_fn(resolve_script_call_key(*c, gns_of(fn))))
                if (f->is_constexpr) narrow(f->ret.get());
            for (const auto& a : c->args) walk_e(*a);
            return;
        }
    };
    walk_b(fn.body);
    ce_range_cache[&fn] = {lo, hi};
}

// ============================================================================
// constexpr call folding pre-pass (mirrors lower_enum_access_expr)
// ============================================================================
// Walks every ExprPtr slot bottom-up; when a CallExpr to a constexpr fn with
// all-constant i64 args is found, evaluates it and replaces the CallExpr with
// an IntLit carrying the result. Runs AFTER enum lowering (so EnumAccessExpr
// nodes are already IntLits) and BEFORE check_expr (so check_expr / case
// labels / global inits / codegen all see the folded literal). If the eval
// fails (non-const arg, too-deep recursion, unsupported node), the CallExpr
// is left as-is — the fn is still callable at runtime.
// ============================================================================

void Checker::try_fold_constexpr_call(ExprPtr& slot, bool refund_failed_attempts) {
    auto* c = ast_as<CallExpr*>(slot.get());
    if (!c) return;
    // skip indirect / cross-module / method calls
    if (c->is_indirect || c->receiver || !c->module_alias.empty()) return;
    const FuncDecl* fn = ce_find_fn(resolve_script_call_key(*c, prepass_ns));
    if (!fn || !fn->is_constexpr) return;
    // i64 integer fns only in this increment
    if (!fn->ret || !is_num_int(fn->ret)) return;
    for (auto& p : fn->params)
        if (!p.ty || !is_num_int(p.ty)) return;
    if (c->args.size() != fn->params.size()) return;
    // all args must fold to i64 constants. F6: the loose i64 fold ignores
    // narrow literal types (an `E::Z + E::V1` arg with i8 variants folds to
    // 128 but is -128 at runtime), so additionally require every typed
    // literal in the arg AND the folded value to fit the intersection of the
    // literal types' ranges - inside it no width normalization applies.
    std::vector<int64_t> arg_vals;
    arg_vals.reserve(c->args.size());
    for (auto& a : c->args) {
        int64_t v;
        if (!try_eval_const_i64(*a, v, checked_arith_)) return; // not foldable — leave as runtime call
        int64_t alo = INT64_MIN, ahi = INT64_MAX;
        bool arg_ok = true, has_shr = false;
        std::function<void(const Expr&)> lit_range = [&](const Expr& x) {
            safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::constexpr_arg_range");
            if (auto* lit = ast_as<const IntLit*>(&x)) {
                int64_t tl, th;
                if (lit->ty && int_type_range(lit->ty, tl, th)) {
                    alo = std::max(alo, tl); ahi = std::min(ahi, th);
                    if (lit->v < tl || lit->v > th) arg_ok = false;
                }
            } else if (auto* u = ast_as<const UnaryExpr*>(&x)) { lit_range(*u->operand);
            } else if (auto* b = ast_as<const BinExpr*>(&x)) {
                // Add/Sub/Mul/bitwise/Shl are modular, so an in-range final
                // value equals the width-normalized runtime value; Shr is not.
                if (b->op == BinExpr::Op::Shr) has_shr = true;
                lit_range(*b->lhs); lit_range(*b->rhs);
            }
        };
        lit_range(*a);
        if (!arg_ok || v < alo || v > ahi) return;
        if (has_shr && (alo != INT64_MIN || ahi != INT64_MAX)) return;
        arg_vals.push_back(v);
    }
    if (refund_failed_attempts) {
        if (const auto charged = failed_call_steps.find(c); charged != failed_call_steps.end()) {
            ce_compile_steps -= charged->second;
            failed_call_steps.erase(charged);
        }
    }
    // evaluate (F107: one step budget shared by this whole fold)
    if (ce_compile_steps > CE_MAX_COMPILE_STEPS) return;
    ce_fold_steps = 0;
    ce_eval_depth = 0;
    const int64_t steps_before = ce_compile_steps;
    int64_t result;
    std::string eval_err;
    if (!eval_constexpr_fn(*fn, arg_vals, result, eval_err, 0)) {   // eval failed: runtime call
        failed_call_steps[c] += ce_compile_steps - steps_before;
        return;
    }
    failed_call_steps.erase(c);
    // replace the CallExpr with an IntLit carrying the folded result
    auto lit = std::make_unique<IntLit>();
    lit->loc = c->loc;
    lit->v = result;
    lit->computed = true;
    lit->ty = intern(*fn->ret); // adopt the fn's return type
    slot = std::move(lit);
}

void Checker::lower_constexpr_calls_expr(ExprPtr& slot) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::lower_constexpr_calls_expr");
    if (!slot) return;
    // recurse into children first (bottom-up: inner constexpr calls fold
    // before outer ones, so square(square(7)) folds inner→49 then outer→2401)
    if (auto* b = ast_as<BinExpr*>(slot.get())) {
        lower_constexpr_calls_expr(b->lhs);
        lower_constexpr_calls_expr(b->rhs);
    } else if (auto* u = ast_as<UnaryExpr*>(slot.get())) {
        lower_constexpr_calls_expr(u->operand);
    } else if (auto* c = ast_as<CastExpr*>(slot.get())) {
        lower_constexpr_calls_expr(c->operand);
    } else if (auto* c = ast_as<CallExpr*>(slot.get())) {
        if (c->receiver) lower_constexpr_calls_expr(c->receiver);
        if (c->indirect_target) lower_constexpr_calls_expr(c->indirect_target);
        if (c->lambda_target) lower_constexpr_calls_expr(c->lambda_target);
        for (auto& a : c->args) lower_constexpr_calls_expr(a);
    } else if (auto* ix = ast_as<IndexExpr*>(slot.get())) {
        lower_constexpr_calls_expr(ix->base);
        lower_constexpr_calls_expr(ix->index);
    } else if (auto* fl = ast_as<FieldExpr*>(slot.get())) {
        lower_constexpr_calls_expr(fl->base);
    } else if (auto* v = ast_as<ViewExpr*>(slot.get())) {
        lower_constexpr_calls_expr(v->base);
        if (v->lo) lower_constexpr_calls_expr(v->lo);
        if (v->hi) lower_constexpr_calls_expr(v->hi);
    } else if (auto* a = ast_as<AssignExpr*>(slot.get())) {
        lower_constexpr_calls_expr(a->target);
        lower_constexpr_calls_expr(a->value);
    } else if (auto* t = ast_as<TernaryExpr*>(slot.get())) {
        lower_constexpr_calls_expr(t->cond);
        lower_constexpr_calls_expr(t->then_e);
        lower_constexpr_calls_expr(t->else_e);
    } else if (auto* sl = ast_as<StructLit*>(slot.get())) {
        for (auto& kv : sl->fields) lower_constexpr_calls_expr(kv.second);
    } else if (auto* ne = ast_as<NewExpr*>(slot.get())) {
        for (auto& kv : ne->fields) lower_constexpr_calls_expr(kv.second);
        for (auto& a : ne->args) lower_constexpr_calls_expr(a);
    } else if (auto* d = ast_as<DerefExpr*>(slot.get())) {
        lower_constexpr_calls_expr(d->operand);
    } else if (auto* al = ast_as<ArrayLit*>(slot.get())) {
        for (auto& el : al->elements) lower_constexpr_calls_expr(el);
    } else if (auto* fn = ast_as<FnHandleExpr*>(slot.get())) {
        lower_constexpr_calls_expr(fn->operand);
    }
    // AFTER children are folded, check if THIS node is a foldable constexpr call
    try_fold_constexpr_call(slot);
}

void Checker::lower_constexpr_calls_stmt(Stmt& s) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::lower_constexpr_calls_stmt");
    if (auto* ls = ast_as<LetStmt*>(&s)) {
        if (ls->init) lower_constexpr_calls_expr(ls->init);
        return;
    }
    if (auto* sa = ast_as<StaticAssertStmt*>(&s)) {
        if (sa->cond) lower_constexpr_calls_expr(sa->cond);
        return;
    }
    if (auto* es = ast_as<ExprStmt*>(&s)) { lower_constexpr_calls_expr(es->expr); return; }
    if (auto* rs = ast_as<ReturnStmt*>(&s)) {
        if (rs->value) lower_constexpr_calls_expr(rs->value);
        return;
    }
    if (auto* is = ast_as<IfStmt*>(&s)) {
        for_each_if_arm(*is, [&](IfStmt& arm) {
            lower_constexpr_calls_expr(arm.cond);
            lower_constexpr_calls_block(arm.then_b);
        }, [&](Block& eb) { lower_constexpr_calls_block(eb); });
        return;
    }
    if (auto* ws = ast_as<WhileStmt*>(&s)) {
        lower_constexpr_calls_expr(ws->cond);
        lower_constexpr_calls_block(ws->body);
        return;
    }
    if (ast_as<BreakStmt*>(&s)) return;
    if (ast_as<ContinueStmt*>(&s)) return;
    if (auto* bs = ast_as<BlockStmt*>(&s)) { lower_constexpr_calls_block(bs->block); return; }
    if (auto* ds = ast_as<DeferStmt*>(&s)) { lower_constexpr_calls_expr(ds->expr); return; }
    if (auto* dl = ast_as<DeleteStmt*>(&s)) { lower_constexpr_calls_expr(dl->expr); return; }
    if (auto* fs = ast_as<ForStmt*>(&s)) {
        if (fs->init) lower_constexpr_calls_stmt(*fs->init);
        if (fs->cond) lower_constexpr_calls_expr(fs->cond);
        if (fs->step) lower_constexpr_calls_expr(fs->step);
        lower_constexpr_calls_block(fs->body);
        return;
    }
    if (auto* ds = ast_as<DoWhileStmt*>(&s)) {
        lower_constexpr_calls_block(ds->body);
        if (ds->cond) lower_constexpr_calls_expr(ds->cond);
        return;
    }
    if (auto* fe = ast_as<ForEachStmt*>(&s)) {
        lower_constexpr_calls_expr(fe->iter);
        lower_constexpr_calls_block(fe->body);
        return;
    }
    if (auto* sw = ast_as<SwitchStmt*>(&s)) {
        lower_constexpr_calls_expr(sw->subject);
        for (auto& c : sw->cases) {
            if (!c.is_default) { lower_constexpr_calls_expr(c.value); lower_constexpr_calls_expr(c.value_hi); for (auto& a : c.alts) { lower_constexpr_calls_expr(a.lo); lower_constexpr_calls_expr(a.hi); } }
            lower_constexpr_calls_block(c.body);
        }
        return;
    }
    if (auto* ms = ast_as<MatchStmt*>(&s)) {
        lower_constexpr_calls_expr(ms->subject);
        for (auto& arm : ms->arms) {
            if (!arm.is_wildcard) { lower_constexpr_calls_expr(arm.pattern); lower_constexpr_calls_expr(arm.pattern_hi); for (auto& a : arm.alts) { lower_constexpr_calls_expr(a.lo); lower_constexpr_calls_expr(a.hi); } }
            if (arm.guard) lower_constexpr_calls_expr(arm.guard);
            for (auto& spf : arm.struct_pat.fields)
                if (spf.literal) lower_constexpr_calls_expr(spf.literal);
            lower_constexpr_calls_block(arm.body);
        }
        return;
    }
    if (auto* tc = ast_as<TryCatchStmt*>(&s)) {
        lower_constexpr_calls_block(tc->try_body);
        for (auto& cc : tc->catches) lower_constexpr_calls_block(cc.body);
        return;
    }
    if (auto* th = ast_as<ThrowStmt*>(&s)) {
        if (th->value) lower_constexpr_calls_expr(th->value);
        return;
    }
    if (auto* ys = ast_as<YieldStmt*>(&s)) {
        if (ys->value) lower_constexpr_calls_expr(ys->value);
        return;
    }
}

void Checker::lower_constexpr_calls_block(Block& b) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::lower_constexpr_calls_block");
    for (auto& s : b.stmts) lower_constexpr_calls_stmt(*s);
}

// Pass 1.7 (docs/planning/plan_ENUMS.md Section 5): rewrite every EnumAccessExpr to an
// IntLit before check_expr runs, walking the statement tree in parallel
// with check_stmt/check_block's own traversal. After this pass there are no
// EnumAccessExpr nodes anywhere - codegen, the const-folder, the switch
// case-value literal-check, and globals.hpp's initializer evaluator all see
// ordinary IntLits. A mirror of check_stmt/check_block's structure, kept
// separate so check_expr's 600-line body stays byte-for-byte unchanged
// (the plan's headline "codegen untouched" + "no edit to the switch block"
// claims hold because by the time check_stmt runs, the rewrite is done).
void Checker::lower_enum_access_stmt(Stmt& s) {
    if (enum_walk_depth_ctx) return;
    if (++sema_prepass_depth > safety::platform_depth_cap(MAX_SEMA_PREPASS_DEPTH) || safety::stack_exhausted()) {
        --sema_prepass_depth;
        enum_walk_depth_ctx = "sema::lower_enum_access_stmt";
        return;
    }
    struct Dec { int& d; ~Dec() { --d; } } dec{sema_prepass_depth};
    if (auto* ls = ast_as<LetStmt*>(&s)) {
        if (ls->init) lower_enum_access_expr(ls->init);
        if (len_scope_active() && len_let_shadows(*ls)) {
            len_visible = false;
            len_recv_visible = false;
        }
        return;
    }
    if (auto* sa = ast_as<StaticAssertStmt*>(&s)) {
        if (sa->cond) lower_enum_access_expr(sa->cond);
        return;
    }
    if (auto* es = ast_as<ExprStmt*>(&s)) { lower_enum_access_expr(es->expr); return; }
    if (auto* rs = ast_as<ReturnStmt*>(&s)) {
        if (rs->value) lower_enum_access_expr(rs->value);
        return;
    }
    if (auto* is = ast_as<IfStmt*>(&s)) {
        for_each_if_arm(*is, [&](IfStmt& arm) {
            lower_enum_access_expr(arm.cond);
            lower_enum_access_block(arm.then_b);
        }, [&](Block& eb) { lower_enum_access_block(eb); });
        return;
    }
    if (auto* ws = ast_as<WhileStmt*>(&s)) {
        lower_enum_access_expr(ws->cond);
        lower_enum_access_block(ws->body);
        return;
    }
    if (ast_as<BreakStmt*>(&s)) return;
    if (ast_as<ContinueStmt*>(&s)) return;
    if (auto* bs = ast_as<BlockStmt*>(&s)) { lower_enum_access_block(bs->block); return; }
    if (auto* ds = ast_as<DeferStmt*>(&s)) { lower_enum_access_expr(ds->expr); return; }
    if (auto* dl = ast_as<DeleteStmt*>(&s)) { lower_enum_access_expr(dl->expr); return; }
    if (auto* fs = ast_as<ForStmt*>(&s)) {
        const bool pv = len_visible, prv = len_recv_visible;
        if (fs->init) lower_enum_access_stmt(*fs->init);
        if (fs->cond) lower_enum_access_expr(fs->cond);
        if (fs->step) lower_enum_access_expr(fs->step);
        lower_enum_access_block(fs->body);
        if (len_scope_active()) { len_visible = pv; len_recv_visible = prv; }
        return;
    }
    if (auto* ds = ast_as<DoWhileStmt*>(&s)) {
        lower_enum_access_block(ds->body);
        if (ds->cond) lower_enum_access_expr(ds->cond);
        return;
    }
    if (auto* fe = ast_as<ForEachStmt*>(&s)) {
        lower_enum_access_expr(fe->iter);
        const bool pv = len_visible, prv = len_recv_visible;
        if (len_scope_active() && (fe->var == "len" || fe->var2 == "len")) {
            len_visible = false;
            len_recv_visible = false;
        }
        lower_enum_access_block(fe->body);
        if (len_scope_active()) { len_visible = pv; len_recv_visible = prv; }
        return;
    }
    if (auto* sw = ast_as<SwitchStmt*>(&s)) {
        lower_enum_access_expr(sw->subject);
        for (auto& c : sw->cases) {
            if (!c.is_default) { lower_enum_access_expr(c.value); lower_enum_access_expr(c.value_hi); for (auto& a : c.alts) { lower_enum_access_expr(a.lo); lower_enum_access_expr(a.hi); } }
            lower_enum_access_block(c.body);
        }
        return;
    }
    if (auto* ms = ast_as<MatchStmt*>(&s)) {
        lower_enum_access_expr(ms->subject);
        for (auto& arm : ms->arms) {
            if (!arm.is_wildcard) { lower_enum_access_expr(arm.pattern); lower_enum_access_expr(arm.pattern_hi); for (auto& a : arm.alts) { lower_enum_access_expr(a.lo); lower_enum_access_expr(a.hi); } }
            const bool pv = len_visible, prv = len_recv_visible;
            if (len_scope_active() && len_struct_callable) {
                for (auto& spf : arm.struct_pat.fields)
                    if (spf.name == "len" && !spf.literal) { len_visible = false; len_recv_visible = false; break; }
            }
            if (arm.guard) lower_enum_access_expr(arm.guard);
            for (auto& spf : arm.struct_pat.fields)
                if (spf.literal) lower_enum_access_expr(spf.literal);
            lower_enum_access_block(arm.body);
            if (len_scope_active()) { len_visible = pv; len_recv_visible = prv; }
        }
        return;
    }
    if (auto* tc = ast_as<TryCatchStmt*>(&s)) {
        lower_enum_access_block(tc->try_body);
        for (auto& cc : tc->catches) lower_enum_access_block(cc.body);
        return;
    }
    if (auto* th = ast_as<ThrowStmt*>(&s)) { if (th->value) lower_enum_access_expr(th->value); return; }
    if (auto* ys = ast_as<YieldStmt*>(&s)) { if (ys->value) lower_enum_access_expr(ys->value); return; }
}

void Checker::lower_enum_access_block(Block& b) {
    if (enum_walk_depth_ctx) return;
    if (++sema_prepass_depth > safety::platform_depth_cap(MAX_SEMA_PREPASS_DEPTH) || safety::stack_exhausted()) {
        --sema_prepass_depth;
        enum_walk_depth_ctx = "sema::lower_enum_access_block";
        return;
    }
    struct Dec { int& d; ~Dec() { --d; } } dec{sema_prepass_depth};
    const bool pv = len_visible, prv = len_recv_visible;
    for (auto& s : b.stmts) {
        lower_enum_access_stmt(*s);
        if (enum_walk_depth_ctx) break;
    }
    if (len_scope_active()) { len_visible = pv; len_recv_visible = prv; }
}

// Pass 1.8 driver (see the member comment): decides per function whether the
// builtin len is visible, then runs the Pass 1.7 slot walker in len mode.
void Checker::resolve_pending_len_calls() {
    len_pass = true; len_post = true; len_visible = true;
    for (auto& g : prog->globals) if (g.init) lower_enum_access_expr(g.init);
    for (auto& sa : prog->static_asserts) if (sa.cond) lower_enum_access_expr(sa.cond);
    for (auto& f : prog->funcs) lower_enum_access_block(f.body);
    len_pass = false; len_post = false;
}

void Checker::lower_len_calls() {
    for (auto& sd : prog->structs)
        for (auto& fd : sd.fields)
            if (fd.name == "len" && len_callable_type(fd.ty.get())) len_struct_callable = true;
    len_callable_global_root = false;
    len_callable_global_ns.clear();
    for (auto& g : prog->globals)
        if (g.name == "len" && len_callable_type(g.ty.get())) {
            if (g.ns.empty()) len_callable_global_root = true;
            else len_callable_global_ns.insert(g.ns);
        }
    lambda_len_vis.clear();
    len_pass = true;
    for (auto& g : prog->globals) {
        if (!g.init) continue;
        len_visible = !len_user_definition_visible(g.ns); len_recv_visible = !len_nonscript_definition_visible(g.ns);
        lower_enum_access_expr(g.init);
    }
    for (auto& sa : prog->static_asserts) {
        if (!sa.cond) continue;
        len_visible = !len_user_definition_visible(""); len_recv_visible = !len_nonscript_definition_visible("");
        lower_enum_access_expr(sa.cond);
    }
    // Walk non-lambda functions first so every LambdaExpr creation site records
    // its exact lexical len visibility before lambda bodies are processed.
    std::vector<char> done(prog->funcs.size(), 0);
    for (size_t i = 0; i < prog->funcs.size(); ++i) {
        FuncDecl& f = prog->funcs[i];
        if (f.is_lambda) continue;
        done[i] = 1;
        const std::string& ns = f.lex_ns.empty() ? f.ns : f.lex_ns;
        const bool pshad = len_param_shadows(f);
        len_visible = !len_user_definition_visible(ns) && !pshad;
        len_recv_visible = !len_nonscript_definition_visible(ns) && !pshad;
        const bool need_walk = (i >= fn_calls_len.size()) || fn_calls_len[i] ||
                               (i < fn_has_lambda.size() && fn_has_lambda[i]);
        if (!need_walk) continue;
        lower_enum_access_block(f.body);
    }
    // Process lambda bodies iteratively so nested lambdas inherit their
    // immediate enclosing lambda's recorded visibility.
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t i = 0; i < prog->funcs.size(); ++i) {
            if (done[i]) continue;
            FuncDecl& f = prog->funcs[i];
            auto vit = lambda_len_vis.find(f.name);
            if (vit == lambda_len_vis.end()) continue;
            done[i] = 1;
            progress = true;
            const bool pshad = len_param_shadows(f);
            len_visible = vit->second.first && !pshad;
            len_recv_visible = vit->second.second && !pshad;
            const bool need_walk = (i >= fn_calls_len.size()) || fn_calls_len[i] ||
                                   (i < fn_has_lambda.size() && fn_has_lambda[i]);
            if (!need_walk) continue;
            lower_enum_access_block(f.body);
        }
    }
    for (size_t i = 0; i < prog->funcs.size(); ++i) {
        if (done[i]) continue;
        FuncDecl& f = prog->funcs[i];
        const std::string& ns = f.lex_ns.empty() ? f.ns : f.lex_ns;
        const bool pshad = len_param_shadows(f);
        len_visible = !len_user_definition_visible(ns) && !pshad;
        len_recv_visible = !len_nonscript_definition_visible(ns) && !pshad;
        if (i < fn_calls_len.size() && !fn_calls_len[i]) continue;
        lower_enum_access_block(f.body);
    }
    len_pass = false;
}

// ============================================================================
// Const initializer evaluation
// ============================================================================
// A global lives in the globals block and its initializer is baked at load by
// globals.hpp, which folds literals only. This pass runs after every
// initializer is type-checked: it orders globals by the consts they name,
// replaces each foldable scalar (a whole initializer, a struct field or an
// array element) with a literal of the declared type, and records the values
// so later initializers can name them. A const that cannot be folded, or that
// names itself, is a compile error; a plain global that cannot be folded keeps
// starting at zero as before.
// ============================================================================

struct ConstValue {
    enum class Kind { Int, Float, Bool } kind = Kind::Int;
    int64_t i = 0;
    double d = 0;
    bool b = false;
};


static bool is_unsigned_64(const Type* ty) {
    return ty && ty->is_uint() && ty->byte_size() >= 8;
}

static bool is_foldable_scalar_type(const Type* t) {
    return t && !t->is_slice && !t->is_lambda && !t->is_fn_handle && !t->is_gc_ref && t->array_len == 0 &&
           t->struct_name.empty() && (t->is_int() || t->is_float() || t->is_bool());
}

struct ConstFolder {
    std::string failure;     // why the last fold failed; empty = not a constant
    bool division_by_zero = false;
    bool enum_cast_bad = false;   // an `n as E` whose number is no value of E
    bool checked = false;    // D2 (--debug): an overflowing signed + - * / neg is an error
    const CallExpr* failed_call = nullptr;   // the call that stopped the fold, if one did

    static ConstValue make_int(int64_t v) { ConstValue c; c.kind = ConstValue::Kind::Int; c.i = v; return c; }
    static ConstValue make_float(double v, bool single) {
        ConstValue c; c.kind = ConstValue::Kind::Float; c.d = numconv::one_nan(single ? double(float(v)) : v); return c;
    }
    static ConstValue make_bool(bool v) { ConstValue c; c.kind = ConstValue::Kind::Bool; c.b = v; return c; }

    bool fail(const std::string& why) { if (failure.empty()) failure = why; return false; }
    static std::string overflow_msg(const Type* t) {
        return "constant expression overflows " + (t ? t->to_string() : std::string("i64")) + " (debug build)";
    }

    bool fold(const Expr& e, ConstValue& out) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ConstFolder::fold");
        using K = ConstValue::Kind;
        const bool single = e.ty && e.ty->prim == Prim::F32;
        if (auto* lit = ast_as<const IntLit*>(&e)) {
            out = (e.ty && e.ty->is_float()) ? make_float(double(lit->v), single)
                                             : make_int(wrap_to_int_type(lit->v, e.ty));
            return true;
        }
        if (auto* lit = ast_as<const FloatLit*>(&e)) { out = make_float(lit->v, single || lit->is_f32); return true; }
        if (auto* lit = ast_as<const BoolLit*>(&e)) { out = make_bool(lit->v); return true; }
        if (auto* sz = ast_as<const SizeofExpr*>(&e)) { out = make_int(int64_t(sz->resolved)); return true; }
        if (auto* off = ast_as<const OffsetofExpr*>(&e)) { out = make_int(int64_t(off->resolved)); return true; }
        if (auto* u = ast_as<const UnaryExpr*>(&e)) {
            ConstValue v;
            if (!fold(*u->operand, v)) return false;
            switch (u->op) {
            case UnaryExpr::Op::Neg:
                if (v.kind == K::Int && checked && !is_source_int_lit(u->operand.get())) {
                    const int bits = checked_fold_bits(e);
                    if (bits && checked::signed_overflows(checked::Op::Neg, v.i, 0, bits))
                        return fail(overflow_msg(e.ty));
                }
                if (v.kind == K::Int) { out = make_int(wrap_to_int_type(bit_cast_i64(uint64_t(0) - uint64_t(v.i)), e.ty)); return true; }
                if (v.kind == K::Float) { out = make_float(-v.d, single); return true; }
                break;
            case UnaryExpr::Op::BitNot:
                if (v.kind == K::Int) { out = make_int(wrap_to_int_type(~v.i, e.ty)); return true; }
                break;
            case UnaryExpr::Op::Not:
                if (v.kind == K::Bool) { out = make_bool(!v.b); return true; }
                break;
            }
            return fail("uses an operator that is not a compile-time constant here");
        }
        if (auto* t = ast_as<const TernaryExpr*>(&e)) {
            ConstValue cond;
            if (!fold(*t->cond, cond)) return false;
            if (cond.kind != K::Bool) return fail("has a non-boolean ternary condition");
            return fold(cond.b ? *t->then_e : *t->else_e, out);
        }
        if (auto* c = ast_as<const CastExpr*>(&e)) return fold_cast(*c, out);
        if (auto* b = ast_as<const BinExpr*>(&e)) {
            if (b->is_overload) return fail("calls an overloaded operator");
            return fold_binary(*b, out);
        }
        if (auto* fl = ast_as<const FieldExpr*>(&e)) {
            if (fl->is_len && fl->len_const >= 0) { out = make_int(fl->len_const); return true; }
            return fail("is not a compile-time constant");
        }
        if (auto* id = ast_as<const Ident*>(&e))
            return fail("names '" + id->name + "', which is not a compile-time constant");
        if (auto* call = ast_as<const CallExpr*>(&e)) {
            if (failure.empty()) failed_call = call;
            return fail("calls '" + call->name + "', which is not a constexpr call with constant arguments");
        }
        return fail("is not a compile-time constant");
    }

    bool fold_cast(const CastExpr& c, ConstValue& out) {
        using K = ConstValue::Kind;
        const Type* to = c.to.get();
        if (!to || !c.operand || to->is_slice || to->array_len > 0 || !to->struct_name.empty() ||
            to->is_fn_handle || to->is_lambda)
            return fail("casts to a type that is not a scalar");
        ConstValue v;
        if (!fold(*c.operand, v)) return false;
        const Type* from = c.operand->ty;
        // `n as E` that sema left to a run-time check: folded here, so judged here.
        if (c.enum_check && (v.kind != K::Int || !enum_cast_value_ok(c.enum_ranges, v.i, is_unsigned_64(from), to->prim == Prim::U64))) {
            enum_cast_bad = true;
            return fail("casts " + (v.kind != K::Int ? std::string("a value") : is_unsigned_64(from) ? std::to_string(uint64_t(v.i)) : std::to_string(v.i)) +
                        " to enum '" + to->enum_name + "', and that is not a value of the enum");
        }
        if (to->is_int()) {
            int64_t r;
            if (v.kind == K::Float) {
                // D4: saturating at the target width (NaN -> 0), the same table
                // the interpreter and every backend implement.
                r = numconv::f64_to_int_sat(v.d, int(to->byte_size() * 8), to->is_uint());
            } else {
                r = v.kind == K::Bool ? (v.b ? 1 : 0) : v.i;
            }
            out = make_int(wrap_to_int_type(r, to));
            return true;
        }
        if (to->is_float()) {
            const bool single = to->prim == Prim::F32;
            if (v.kind == K::Float) out = make_float(v.d, single);
            else if (v.kind == K::Int && single)   // one rounding, like the hardware conversion
                out = make_float(is_unsigned_64(from) ? double(numconv::u64_to_f32(uint64_t(v.i)))
                                                      : double(numconv::i64_to_f32(v.i)), true);
            else if (v.kind == K::Int) out = make_float(is_unsigned_64(from) ? numconv::u64_to_f64(uint64_t(v.i))
                                                                             : numconv::i64_to_f64(v.i), false);
            else return fail("casts a bool to a float");
            return true;
        }
        if (to->is_bool() && v.kind == K::Bool) { out = v; return true; }
        return fail("uses a cast that is not a compile-time constant");
    }

    // D3: the signed MIN of the operand type (the only dividend that overflows when
    // divided by -1); INT64_MIN for an untyped / 64-bit operand.
    static int64_t signed_min_of(const Type* t) {
        if (t && t->is_int() && t->struct_name.empty()) {
            switch (t->prim) {
            case Prim::I8:  return INT8_MIN;
            case Prim::I16: return INT16_MIN;
            case Prim::I32: return INT32_MIN;
            default: break;
            }
        }
        return INT64_MIN;
    }

    bool fold_binary(const BinExpr& b, ConstValue& out) {
        using K = ConstValue::Kind;
        using Op = BinExpr::Op;
        ConstValue l, r;
        if (!fold(*b.lhs, l)) return false;
        // && and || short-circuit: the right side of a decided one never runs
        if (b.op == Op::LAnd || b.op == Op::LOr) {
            if (l.kind != K::Bool) return fail("has a non-boolean operand");
            if (b.op == Op::LAnd ? !l.b : l.b) { out = make_bool(l.b); return true; }
            if (!fold(*b.rhs, r)) return false;
            if (r.kind != K::Bool) return fail("has a non-boolean operand");
            out = make_bool(r.b);
            return true;
        }
        if (!fold(*b.rhs, r)) return false;
        if (l.kind != r.kind) {
            if (b.op == Op::Shl || b.op == Op::Shr) {}
            else return fail("mixes operand kinds");
        }
        const bool single = b.ty && b.ty->prim == Prim::F32;
        const bool is_cmp = b.op == Op::Eq || b.op == Op::Neq || b.op == Op::Lt ||
                            b.op == Op::Le || b.op == Op::Gt || b.op == Op::Ge;
        if (l.kind == K::Bool) {
            if (b.op == Op::Eq) { out = make_bool(l.b == r.b); return true; }
            if (b.op == Op::Neq) { out = make_bool(l.b != r.b); return true; }
            return fail("uses an operator that is not a compile-time constant here");
        }
        if (l.kind == K::Float) {
            const double x = l.d, y = r.d;
            switch (b.op) {
            case Op::Add: out = make_float(x + y, single); return true;
            case Op::Sub: out = make_float(x - y, single); return true;
            case Op::Mul: out = make_float(x * y, single); return true;
            case Op::Div: out = make_float(x / y, single); return true;
            case Op::Mod: out = make_float(std::fmod(x, y), single); return true;
            case Op::Eq:  out = make_bool(x == y); return true;
            case Op::Neq: out = make_bool(x != y); return true;
            case Op::Lt:  out = make_bool(x < y);  return true;
            case Op::Le:  out = make_bool(x <= y); return true;
            case Op::Gt:  out = make_bool(x > y);  return true;
            case Op::Ge:  out = make_bool(x >= y); return true;
            default: return fail("uses an operator that is not a compile-time constant here");
            }
        }
        const int64_t x = l.i, y = r.i;
        const bool uns = is_unsigned_64(b.lhs->ty);
        if (is_cmp) {
            const bool lt = uns ? uint64_t(x) < uint64_t(y) : x < y;
            const bool gt = uns ? uint64_t(x) > uint64_t(y) : x > y;
            switch (b.op) {
            case Op::Eq:  out = make_bool(x == y); break;
            case Op::Neq: out = make_bool(x != y); break;
            case Op::Lt:  out = make_bool(lt); break;
            case Op::Le:  out = make_bool(!gt); break;
            case Op::Gt:  out = make_bool(gt); break;
            default:      out = make_bool(!lt); break;
            }
            return true;
        }
        int64_t v;
        if (checked && (b.op == Op::Add || b.op == Op::Sub || b.op == Op::Mul)) {
            const int bits = checked_fold_bits(b);
            if (bits && checked::signed_overflows(
                    b.op == Op::Add ? checked::Op::Add : b.op == Op::Sub ? checked::Op::Sub : checked::Op::Mul,
                    x, y, bits))
                return fail(overflow_msg(b.ty));
        }
        switch (b.op) {
        case Op::Add: v = bit_cast_i64(uint64_t(x) + uint64_t(y)); break;
        case Op::Sub: v = bit_cast_i64(uint64_t(x) - uint64_t(y)); break;
        case Op::Mul: v = bit_cast_i64(uint64_t(x) * uint64_t(y)); break;
        case Op::And: v = x & y; break;
        case Op::Or:  v = x | y; break;
        case Op::Xor: v = x ^ y; break;
        case Op::Shl: v = bit_cast_i64(uint64_t(x) << (y & 63)); break;
        case Op::Shr: {
            const int sh = int(y & 63);
            uint64_t u = uint64_t(x) >> sh;
            if (!uns && sh != 0 && x < 0) u |= ~((1ULL << (64 - sh)) - 1);
            v = bit_cast_i64(u);
            break;
        }
        case Op::Div: case Op::Mod:
            if (y == 0) { division_by_zero = true; return fail("divides by zero"); }
            if (uns) v = bit_cast_i64(b.op == Op::Div ? uint64_t(x) / uint64_t(y) : uint64_t(x) % uint64_t(y));
            else if (y == -1 && x == signed_min_of(b.ty)) return fail("divides MIN by -1 (division overflow)");
            else v = b.op == Op::Div ? x / y : x % y;
            break;
        default: return fail("uses an operator that is not a compile-time constant here");
        }
        out = make_int(wrap_to_int_type(v, b.ty));
        return true;
    }
};

struct ConstInitPass {
    Checker& c;
    Program& prog;
    std::unordered_map<std::string, size_t> by_name;   // canonical key (Ns::name / top-level name) -> index in prog.globals
    std::string scan_ns;                               // namespace of the global whose initializer is being scanned
    // Resolve `n` as seen from scan_ns: Ns::n first, then top-level n (qualified names are keys).
    std::unordered_map<std::string, size_t>::const_iterator find_dep(const std::string& n) const {
        if (!scan_ns.empty() && n.find("::") == std::string::npos) {
            auto q = by_name.find(scan_ns + "::" + n);
            if (q != by_name.end()) return q;
        }
        return by_name.find(n);
    }
    std::vector<uint8_t> state;                        // 0 unvisited, 1 on the stack, 2 done
    std::vector<bool> failed;
    std::vector<std::optional<ConstValue>> value;
    std::unordered_map<const CallExpr*, std::string> arg_failures;   // why a call's argument failed to fold (division, overflow)
    // The first pass only refolds initializers that substitution changed and
    // reports nothing; the retry pass then folds each remaining call once its
    // arguments are literals. Calls only the retry pass tries spend budget
    // after every fold the first pass makes.
    bool retrying = false;
    std::vector<bool> folded;

    ConstInitPass(Checker& checker, Program& p) : c(checker), prog(p) {
        for (size_t i = 0; i < prog.globals.size(); ++i) {
            const GlobalDecl& g = prog.globals[i];
            by_name.emplace(g.key(), i);
        }
        state.assign(prog.globals.size(), 0);
        failed.assign(prog.globals.size(), false);
        folded.assign(prog.globals.size(), false);
        value.resize(prog.globals.size());
    }

    const Type* declared_type(const GlobalDecl& g) const {
        auto it = c.globals.find(g.key());
        return it != c.globals.end() ? it->second.ty : nullptr;
    }

    static bool is_leaf_literal(const Expr& e) {
        const std::type_info& t = typeid(e);
        return t == typeid(IntLit) || t == typeid(FloatLit) || t == typeid(BoolLit) || t == typeid(StringLit);
    }

    // Visits every child slot that can hold a foldable sub-expression.
    template <class F> static void for_each_child(Expr& e, F&& visit) {
        if (is_leaf_literal(e)) return;
        if (auto* b = ast_as<BinExpr*>(&e)) { visit(b->lhs); visit(b->rhs); }
        else if (auto* u = ast_as<UnaryExpr*>(&e)) visit(u->operand);
        else if (auto* ca = ast_as<CastExpr*>(&e)) visit(ca->operand);
        else if (auto* t = ast_as<TernaryExpr*>(&e)) { visit(t->cond); visit(t->then_e); visit(t->else_e); }
        else if (auto* call = ast_as<CallExpr*>(&e)) { for (auto& a : call->args) visit(a); }
        else if (auto* sl = ast_as<StructLit*>(&e)) { for (auto& f : sl->fields) visit(f.second); }
        else if (auto* al = ast_as<ArrayLit*>(&e)) { for (auto& el : al->elements) visit(el); }
    }

    void collect_names(Expr& e, std::vector<size_t>& deps) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ConstInitPass::collect_names");
        if (is_leaf_literal(e)) return;
        if (auto* id = ast_as<Ident*>(&e)) {
            auto it = find_dep(id->name);
            if (it != by_name.end()) deps.push_back(it->second);
            return;
        }
        for_each_child(e, [&](ExprPtr& child) { if (child) collect_names(*child, deps); });
    }

    // Replaces each Ident naming a folded const with a literal of the const's
    // type. Sets `blocked` when it names a const that failed to fold. In the
    // retry pass it also folds each constexpr call once its arguments are
    // literals.
    void substitute(ExprPtr& slot, bool& changed, bool& blocked) {
        if (!slot) return;
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ConstInitPass::substitute");
        if (is_leaf_literal(*slot)) return;
        if (auto* id = ast_as<Ident*>(slot.get())) {
            auto it = find_dep(id->name);
            if (it == by_name.end() || !prog.globals[it->second].is_const) return;
            if (failed[it->second]) { blocked = true; return; }
            if (!value[it->second]) return;
            if (ExprPtr lit = make_literal(*value[it->second], declared_type(prog.globals[it->second]), id->loc)) {
                slot = std::move(lit);
                changed = true;
            }
            return;
        }
        for_each_child(*slot, [&](ExprPtr& child) { substitute(child, changed, blocked); });
        if (auto* call = ast_as<CallExpr*>(slot.get())) {
            fold_constexpr_args(c.prepass_ns, *call, changed);
            if (retrying) c.try_fold_constexpr_call(slot, true);
        }
    }

    // The constexpr call folder only understands + - * and bit operators in
    // its arguments, so fold the rest (/, %, casts, ternaries) to literals.
    void fold_constexpr_args(const std::string& ns, CallExpr& call, bool& changed) {
        if (call.is_indirect || call.receiver || !call.module_alias.empty()) return;
        const FuncDecl* fn = c.ce_find_fn(c.resolve_script_call_key(call, ns));
        if (!fn || !fn->is_constexpr) return;
        for (ExprPtr& arg : call.args) {
            if (!arg || is_plain_literal(*arg) || !is_foldable_scalar_type(arg->ty)) continue;
            ConstFolder folder;
            folder.checked = c.checked_arith_;
            ConstValue v;
            if (!folder.fold(*arg, v)) {
                std::string reason;
                if (folder.division_by_zero || folder.failure.find("overflows") != std::string::npos ||
                    folder.failure.find("division overflow") != std::string::npos)
                    reason = folder.failure;
                else if (const auto inner = arg_failures.find(folder.failed_call); inner != arg_failures.end())
                    reason = inner->second;
                if (!reason.empty()) arg_failures.emplace(&call, reason);
                continue;
            }
            if (ExprPtr lit = make_literal(v, arg->ty, arg->loc)) { arg = std::move(lit); changed = true; }
        }
    }

    static ExprPtr make_literal(const ConstValue& v, const Type* ty, Loc loc) {
        using K = ConstValue::Kind;
        if (!is_foldable_scalar_type(ty)) return nullptr;
        if (ty->is_bool() && v.kind == K::Bool) {
            auto lit = std::make_unique<BoolLit>(); lit->loc = loc; lit->v = v.b; lit->ty = ty; return lit;
        }
        if (ty->is_float() && v.kind != K::Bool) {
            auto lit = std::make_unique<FloatLit>(); lit->loc = loc;
            lit->v = v.kind == K::Float ? v.d : double(v.i);
            lit->is_f32 = ty->prim == Prim::F32;
            if (lit->is_f32) lit->v = double(float(lit->v));
            lit->ty = ty; return lit;
        }
        if (ty->is_int() && v.kind != K::Float) {
            auto lit = std::make_unique<IntLit>(); lit->loc = loc;
            lit->v = wrap_to_int_type(v.kind == K::Bool ? (v.b ? 1 : 0) : v.i, ty);
            lit->computed = true;
            lit->ty = ty; return lit;
        }
        return nullptr;
    }

    static bool is_plain_literal(const Expr& e) {
        return ast_as<const IntLit*>(&e) || ast_as<const FloatLit*>(&e) ||
               ast_as<const BoolLit*>(&e);
    }

    void report(const GlobalDecl& g, const Expr& at, const std::string& what) {
        if (!retrying) return;
        c.sema_err("const '" + g.name + "' initializer " + what,
              at.loc.line ? at.loc.line : g.loc.line, at.loc.line ? at.loc.col : g.loc.col);
    }

    // Folds the scalar leaves of `slot` (typed `want`) in place. Returns the
    // value of a scalar initializer through `leaf` when it folded.
    bool fold_slot(const GlobalDecl& g, ExprPtr& slot, const Type* want, std::optional<ConstValue>* leaf) {
        if (!slot || !want) return true;
        if (is_foldable_scalar_type(want)) {
            ConstFolder folder;
            folder.checked = c.checked_arith_;
            ConstValue v;
            if (!folder.fold(*slot, v)) {
                if (g.is_const) {
                    const auto argument_failure = arg_failures.find(folder.failed_call);
                    report(g, *slot, argument_failure != arg_failures.end() ? argument_failure->second
                                     : folder.failure.empty() ? "is not a compile-time constant" : folder.failure);
                } else if (folder.division_by_zero || folder.enum_cast_bad ||
                           folder.failure.find("division overflow") != std::string::npos ||
                           folder.failure.find("(debug build)") != std::string::npos) {
                    // D3/D2: a / 0, % 0, MIN / -1 or (--debug) overflowing initializer is a definite
                    // error even for a mutable global (the other unfoldable shapes only
                    // warn: GA-SAFE-02).
                    if (retrying)
                        c.sema_err("global '" + g.name + "' initializer " + folder.failure,
                                   slot->loc.line ? slot->loc.line : g.loc.line,
                                   slot->loc.line ? slot->loc.col : g.loc.col);
                }
                return false;
            }
            if (!is_plain_literal(*slot)) {
                if (ExprPtr lit = make_literal(v, want, slot->loc)) slot = std::move(lit);
            }
            if (leaf) *leaf = v;
            return true;
        }
        bool ok = true;
        if (auto* sl = ast_as<StructLit*>(slot.get())) {
            if (!c.structs) return true;
            if (want && c.is_payload_enum_type(want)) {
                report(g, *slot, "non-zero global initializer for payload enum is not supported yet; leave it zero-initialized");
                return false;
            }
            auto sit = c.structs->find(sl->type_name);
            if (sit == c.structs->end()) return true;
            for (auto& kv : sl->fields) {
                auto fit = sit->second.fields.find(kv.first);
                if (fit != sit->second.fields.end())
                    ok = fold_slot(g, kv.second, fit->second.ty, nullptr) && ok;
            }
            return ok;
        }
        if (auto* al = ast_as<ArrayLit*>(slot.get())) {
            const Type* fold_elem = want->elem.get();
            if (!fold_elem) {
                const Type* li = c.tc_items(want);   // GA-LANG-14: a bounded list folds against its element type
                if (li) fold_elem = li->elem.get();
            }
            if (!fold_elem) return true;
            for (auto& el : al->elements) ok = fold_slot(g, el, fold_elem, nullptr) && ok;
            return ok;
        }
        if (want->is_gc_ref) {
            if (ast_as<NullLit*>(slot.get())) return true;
            if (g.is_const) report(g, *slot, "must be 'null' for a const GC pointer global");
            return false;
        }
        const bool by_value_struct = want->prim == Prim::Void && !want->struct_name.empty();
        const bool opaque_handle = want->prim != Prim::Void && !want->struct_name.empty();
        if (g.is_const && !want->is_slice && !want->is_fn_handle && !want->is_lambda) {
            if (by_value_struct || want->array_len > 0) {
                report(g, *slot, "must be a struct or array literal; naming another value is not baked "
                                 "and would start as zeros");
                return false;
            }
            const auto* string_lit = ast_as<StringLit*>(slot.get());
            if (opaque_handle && !leaf && string_lit && !string_lit->s.empty()) {
                report(g, *slot, "holds a string literal inside a struct or array, which is not baked; "
                                 "use a separate string const");
                return false;
            }
            if (opaque_handle && !is_leaf_literal(*slot)) {
                report(g, *slot, "is not a compile-time constant");
                return false;
            }
        }
        return true;
    }

    void process(size_t idx) {
        GlobalDecl& g = prog.globals[idx];
        if (!g.init) return;
        const Type* want = declared_type(g);
        c.prepass_ns = g.ns; c.prepass_gns = g.ns;
        scan_ns = g.ns;
        bool changed = false, blocked = false;
        substitute(g.init, changed, blocked);
        if (changed && !blocked && !retrying) c.lower_constexpr_calls_expr(g.init);
        c.prepass_ns.clear(); c.prepass_gns.clear();
        if (blocked) { failed[idx] = true; return; }
        std::optional<ConstValue> leaf;
        if (!fold_slot(g, g.init, want, &leaf)) { failed[idx] = g.is_const; return; }
        folded[idx] = true;
        if (g.is_const) value[idx] = leaf;
    }

    struct VisitFrame {
        size_t idx;
        std::vector<size_t> deps;
        size_t next = 0;
    };

    void visit(size_t root) {
        if (state[root] == 2) return;
        std::vector<VisitFrame> frames;
        auto push_node = [&](size_t idx) {
            state[idx] = 1;
            VisitFrame f;
            f.idx = idx;
            scan_ns = prog.globals[idx].ns;
            if (prog.globals[idx].init) collect_names(*prog.globals[idx].init, f.deps);
            frames.push_back(std::move(f));
        };
        auto mark_cycle = [&](size_t idx) {
            // cycle: report once at its first member, fail every member
            size_t from = 0;
            while (from < frames.size() && frames[from].idx != idx) ++from;
            std::string path;
            for (size_t k = from; k < frames.size(); ++k) path += prog.globals[frames[k].idx].key() + " -> ";
            path += prog.globals[idx].key();
            const GlobalDecl& head = prog.globals[idx];
            if (retrying) c.sema_err("const '" + head.name + "' depends on itself: " + path, head.loc.line, head.loc.col);
            for (size_t k = from; k < frames.size(); ++k) failed[frames[k].idx] = true;
        };
        push_node(root);
        while (!frames.empty()) {
            VisitFrame& top = frames.back();
            bool descended = false;
            while (top.next < top.deps.size()) {
                const size_t d = top.deps[top.next++];
                if (!prog.globals[d].is_const) continue;
                if (state[d] == 2) continue;
                if (state[d] == 1) {
                    mark_cycle(d);
                    continue;
                }
                push_node(d);
                descended = true;
                break;
            }
            if (descended) continue;
            const size_t idx = top.idx;
            frames.pop_back();
            state[idx] = 2;
            if (!failed[idx]) process(idx);
        }
    }

    // GA-SAFE-02: a NON-const global initializer is baked at load only when it
    // folds (a literal, or a const / a field-index chain into one). Anything
    // else (a call, another mutable global, an expression sema could not
    // fold) is never evaluated: the global silently starts at zero/null. After
    // folding, such a node is still in the tree. Returns the first one.
    const Expr* unfoldable_part(const Expr& e, bool value_pos) {
        safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::ConstInitPass::unfoldable_part");
        if (is_leaf_literal(e)) return nullptr;
        if (auto* sl = ast_as<const StructLit*>(&e)) {
            for (auto& f : sl->fields)
                if (f.second)
                    if (const Expr* bad = unfoldable_part(*f.second, true)) return bad;
            return nullptr;
        }
        if (auto* al = ast_as<const ArrayLit*>(&e)) {
            for (auto& el : al->elements)
                if (el)
                    if (const Expr* bad = unfoldable_part(*el, true)) return bad;
            return nullptr;
        }
        if (ast_as<const CallExpr*>(&e) || ast_as<const BinExpr*>(&e) ||
            ast_as<const UnaryExpr*>(&e) || ast_as<const CastExpr*>(&e) ||
            ast_as<const TernaryExpr*>(&e))
            return &e;
        if (ast_as<const Ident*>(&e) || ast_as<const FieldExpr*>(&e) ||
            ast_as<const IndexExpr*>(&e)) {
            // a chain `K`, `K.f`, `K[i].f` rooted at a const global (globals.hpp resolves it)
            const Expr* cur = &e;
            for (;;) {
                if (auto* f = ast_as<const FieldExpr*>(cur)) {
                    if (f->base && tc::is_bounded(f->base->ty)) return &e;   // GA-LANG-14: a list's len is not folded (phase 1)
                    cur = f->base.get();
                }
                else if (auto* ix = ast_as<const IndexExpr*>(cur)) {
                    int64_t iv;
                    if (!ix->index_is_const && !(ix->index && try_eval_const_i64(*ix->index, iv, c.checked_arith_))) return &e;
                    cur = ix->base.get();
                } else break;
                if (!cur) return &e;
            }
            auto* id = ast_as<const Ident*>(cur);
            if (!id) return &e;
            auto it = find_dep(id->name);
            if (it == by_name.end() || !prog.globals[it->second].is_const) return &e;
            return value_pos ? nullptr : &e;
        }
        return nullptr;   // fn handle / lambda / null / sizeof ...: baked or rejected elsewhere
    }

    // GA-LANG-04: does `e` read the run-time length of a slice (`.len` / len())?
    static bool reads_slice_len(const Expr& e, int depth = 0) {
        if (depth > 64) return false;
        if (auto* f = ast_as<const FieldExpr*>(&e))
            return (f->is_len && f->len_const < 0) || (f->base && reads_slice_len(*f->base, depth + 1));
        if (auto* b = ast_as<const BinExpr*>(&e))
            return reads_slice_len(*b->lhs, depth + 1) || reads_slice_len(*b->rhs, depth + 1);
        if (auto* u = ast_as<const UnaryExpr*>(&e)) return reads_slice_len(*u->operand, depth + 1);
        if (auto* c = ast_as<const CastExpr*>(&e)) return reads_slice_len(*c->operand, depth + 1);
        if (auto* t = ast_as<const TernaryExpr*>(&e))
            return reads_slice_len(*t->cond, depth + 1) || reads_slice_len(*t->then_e, depth + 1) ||
                   reads_slice_len(*t->else_e, depth + 1);
        if (auto* ix = ast_as<const IndexExpr*>(&e))
            return reads_slice_len(*ix->base, depth + 1) || reads_slice_len(*ix->index, depth + 1);
        if (auto* c = ast_as<const CallExpr*>(&e)) {
            for (auto& a : c->args) if (a && reads_slice_len(*a, depth + 1)) return true;
        }
        return false;
    }

    void diagnose_unfoldable_globals() {
        for (size_t i = 0; i < prog.globals.size(); ++i) {
            const GlobalDecl& g = prog.globals[i];
            if (g.is_const || !g.init) continue;
            scan_ns = g.ns;
            const Expr* bad = unfoldable_part(*g.init, true);
            if (!bad) continue;
            const uint32_t line = bad->loc.line ? bad->loc.line : g.loc.line;
            const uint32_t col = bad->loc.line ? bad->loc.col : g.loc.col;
            if (reads_slice_len(*bad)) {
                // never a silent zero: a slice length only exists at run time
                c.sema_err("global '" + g.name + "' initializer uses the length of a slice, which is only "
                    "known at run time (a fixed array's .len and a string literal's .len are constants); "
                    "assign it in your @entry function", line, col);
                continue;
            }
            const std::string msg =
                "global '" + g.name + "' initializer is not a compile-time constant, so it is never "
                "evaluated and the global starts at zero (or null); use a literal or a const, or "
                "assign it in your @entry function" +
                (c.strict_globals ? std::string() : " (an error under --strict-globals)");
            if (c.strict_globals) c.sema_err(msg, line, col);
            else c.sema_warn(msg, line, col);
        }
    }

    void run() {
        for (size_t i = 0; i < prog.globals.size(); ++i) visit(i);
        retrying = true;
        for (size_t i = 0; i < prog.globals.size(); ++i)
            if (!folded[i]) { state[i] = 0; failed[i] = false; }
        for (size_t i = 0; i < prog.globals.size(); ++i) visit(i);
        for (size_t i = 0; i < prog.globals.size(); ++i) {
            const GlobalDecl& g = prog.globals[i];
            if (!g.is_const || !folded[i] || failed[i] || !value[i]) continue;
            if (value[i]->kind != ConstValue::Kind::Int) continue;
            const Type* want = declared_type(g);
            int64_t lo = 0, hi = 0;
            if (!int_type_range(want, lo, hi)) continue;
            if (value[i]->i < lo || value[i]->i > hi) continue;
            c.const_global_ints[g.key()] = value[i]->i;
        }
        diagnose_unfoldable_globals();
    }
};

} // namespace

SemaResult sema(Program& prog,
                const std::unordered_map<std::string, NativeSig>& natives,
                const std::unordered_map<std::string, int>& script_slots,
                uint32_t module_permissions,
                const OpOverloadTable* overloads,
                const StructLayoutTable* structs,
                const ModuleExportTable* module_exports,
                const SemaLimits* limits) {
    Checker c;
    tc::cloned_path_nodes() = 0;
    if (limits) {
        c.br_budget_override = limits->borrow_retain_steps;
        c.gc_env_enabled = limits->gc_env;
        c.strict_globals = limits->strict_globals;
        c.checked_arith_ = limits->checked_arith;
        c.share_number_types = limits->share_number_types;
    }
    c.natives = &natives;
    c.script_slots = &script_slots;
    c.perms = module_permissions;
    c.overloads = overloads;
    c.structs = structs;
    c.module_exports = module_exports;
    c.prog = &prog;
    // Tier 1 namespaces: build the namespace-name set for Foo::bar resolution.
    for (const auto& ns : prog.namespaces) c.namespace_names.insert(ns.name);

    // Tier 1 typed enums (docs/planning/plan_ENUMS.md §6): register typed
    // enum names + their backing Prim BEFORE resolve_type runs, so a typed
    // enum name used in a type position (`let c: Color`, `fn f(p: Color)`, a
    // global/field/return) resolves to the typed-enum type (prim=backing,
    // struct_name="", enum_name=name) instead of the opaque-handle I64 the
    // untyped path below would produce (a typed enum name is not in the
    // StructLayoutTable). Validates each typed enum's backing type is an
    // integer; bad backing types are recorded as sema errors here.
    c.register_typed_enums();

    // GA-LANG-03: validate every user-written qualified type name `M::P`
    // (independent of the host layout table, which may be absent).
    for (const auto& qr : prog.qualified_type_refs) {
        bool known = false;
        for (const auto& sd : prog.structs) if (sd.name == qr.name) { known = true; break; }
        if (!known) for (const auto& ed : prog.enums) if (ed.name == qr.name) { known = true; break; }
        if (!known) {
            std::string penum, pvar;
            if (Checker::split_payload_type_variant(qr.name, penum, pvar) && c.is_payload_enum_name(penum))
                known = true;
        }
        if (!known && structs && structs->find(qr.name) != structs->end()) known = true;
        if (known) continue;
        size_t first = qr.name.find("::");
        std::string head = qr.name.substr(0, first);
        size_t segs = 1;
        for (size_t k = qr.name.find("::"); k != std::string::npos; k = qr.name.find("::", k + 2)) ++segs;
        if (segs >= 3) {
            c.sema_err("namespaces do not nest: '" + qr.name + "'", qr.loc.line, qr.loc.col);
        } else if (c.namespace_names.count(head)) {
            c.sema_err("unknown type '" + qr.name + "' (namespace '" + head +
                       "' declares no struct or enum '" + qr.name.substr(first + 2) + "')",
                       qr.loc.line, qr.loc.col);
        } else if (std::any_of(prog.links.begin(), prog.links.end(),
                               [&](const LinkDecl& l) { return l.alias == head; })) {
            c.sema_err("'" + qr.name + "': module alias '" + head +
                       "' cannot name types; link aliases only expose functions",
                       qr.loc.line, qr.loc.col);
        } else {
            c.sema_err("unknown namespace '" + head + "' in type '" + qr.name + "'",
                       qr.loc.line, qr.loc.col);
        }
    }

    // A script cannot call the compiler's own `__ember_*` natives.
    for (const auto& hc : prog.hidden_name_calls) {
        if (!script_slots.count(hc.name)) c.sema_err("unknown function '" + hc.name + "'", hc.loc.line, hc.loc.col);   // (a function of that name: its declaration is refused)
        c.hidden_calls.insert(hc.call);   // reported: the call itself is not checked again (no second message about its arguments)
    }

    // Warn when a bare array/list/repeat size name resolved to a global/namespace `const`
    // while a local or parameter of the same name was already in scope.
    for (const auto& sr : prog.size_shadow_refs) {
        const std::string advice = sr.const_key.find("::") != std::string::npos
            ? "; write '" + sr.const_key + "' to silence this warning"
            : "; rename the local/parameter or the const to avoid confusion";
        c.sema_warn("size '" + sr.name + "' resolves to global const '" + sr.const_key +
                    "' (" + std::to_string(sr.value) + "), not the local or parameter '" +
                    sr.name + "' in scope" + advice,
                    sr.loc.line, sr.loc.col);
    }

    // Resolve named types: the parser sets prim=Void for all named types.
    // A named type that IS in the StructLayoutTable is a by-value struct
    // (prim stays Void). A named type that is NOT in the table is an opaque
    // handle (prim → I64). A named type that is a TYPED enum resolves to its
    // backing integer prim (struct_name cleared, enum_name set). This must
    // happen before any type checking.
    if (structs) {
        std::function<void(Type&)> resolve_type = [&](Type& t) {
            if (t.is_gc_ref) {
                prog.uses_gc_heap = true;
                if (t.elem) resolve_type(*t.elem);
                return;
            }
            if ((t.is_slice || t.array_len > 0) && t.elem) {
                resolve_type(*t.elem);
                return;
            }
            if (t.is_lambda || t.is_fn_handle) {
                if (t.is_lambda) prog.uses_gc_heap = true;
                for (auto& p : t.recorded_params) if (p) resolve_type(*p);
                if (t.recorded_ret) resolve_type(*t.recorded_ret);
                return;
            }
            if (t.prim == Prim::Void && !t.struct_name.empty()) {
                if (c.payload_enum_names.count(t.struct_name)) {
                    t.enum_name = t.struct_name;
                    return;
                }
                auto teit = c.typed_enum_backing.find(t.struct_name);
                if (teit != c.typed_enum_backing.end()) {
                    t.prim = teit->second;   // backing integer prim
                    t.enum_name = t.struct_name;
                    t.struct_name.clear();
                    return;
                }
                if (structs->find(t.struct_name) == structs->end())
                    t.prim = Prim::I64;
            }
        };
        // Resolve types in struct fields, payload enum variants, function signatures, local let types, globals.
        // The parser sets prim=Void for all named types; sema resolves to
        // I64 for opaque handles (not in the StructLayoutTable).
        for (auto& sd : prog.structs)
            for (auto& fd : sd.fields) if (fd.ty) resolve_type(*fd.ty);
        for (auto& ed : prog.enums)
            for (auto& v : ed.variants)
                for (auto& fd : v.fields) if (fd.ty) resolve_type(*fd.ty);
        for (auto& fn : prog.funcs) {
            if (fn.ret) resolve_type(*fn.ret);
            for (auto& p : fn.params) if (p.ty) resolve_type(*p.ty);
            // Walk the function body for LetStmt types.
            std::function<void(Block&)> resolve_block = [&](Block& b) {
                safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::resolve_block");
                for (auto& s : b.stmts) {
                    if (auto* ls = ast_as<LetStmt*>(s.get())) {
                        if (ls->ty) resolve_type(*ls->ty);
                    }
                    if (auto* is = ast_as<IfStmt*>(s.get()))
                        for_each_if_arm(*is, [&](IfStmt& arm) { resolve_block(arm.then_b); },
                                        [&](Block& eb) { resolve_block(eb); });
                    if (auto* ws = ast_as<WhileStmt*>(s.get())) resolve_block(ws->body);
                    if (auto* fs = ast_as<ForStmt*>(s.get())) {
                        // the `for (let i: T = ..; ..)` init is a LetStmt too
                        if (fs->init && fs->init->ty) resolve_type(*fs->init->ty);
                        resolve_block(fs->body);
                    }
                    if (auto* tc = ast_as<TryCatchStmt*>(s.get())) {
                        resolve_block(tc->try_body);
                        for (auto& cc : tc->catches) {
                            if (cc.type) resolve_type(*cc.type);
                            resolve_block(cc.body);
                        }
                    }
                    if (auto* ds = ast_as<DoWhileStmt*>(s.get())) resolve_block(ds->body);
                    if (auto* fe = ast_as<ForEachStmt*>(s.get())) resolve_block(fe->body);
                    if (auto* sw = ast_as<SwitchStmt*>(s.get()))
                        for (auto& c : sw->cases) resolve_block(c.body);
                    if (auto* ms = ast_as<MatchStmt*>(s.get()))
                        for (auto& arm : ms->arms) resolve_block(arm.body);
                    if (auto* bs = ast_as<BlockStmt*>(s.get())) resolve_block(bs->block);
                }
            };
            resolve_block(fn.body);
        }
        for (auto& g : prog.globals) if (g.ty) resolve_type(*g.ty);
    }
    c.tc_validate_synth_decls();   // GA-LANG-14: bounded-list element / size checks, once per spelled type
    c.tc_validate_glists();        // GA-LANG-14 phase 2: growable lists: natives present, plain-data elements

    // #20 precise GC: a `fn(Args)->Ret`-typed global whose initializer is a
    // matching LambdaExpr holds a 16-byte lambda value {slot, env_ptr}. Convert
    // its declared type to is_lambda BEFORE interning it into the globals map
    // (mirroring the local-declaration conversion), so the global is 16 bytes +
    // codegen treats it as a two-word lambda value (the env_ptr half is a GC
    // root via the global-root descriptor). Without this the global stays an
    // 8-byte fn-handle slot and a stored lambda's env_ptr is truncated/lost.
    for (auto& g : prog.globals) {
        if (g.init && g.ty && g.ty->is_fn_handle && g.ty->has_recorded_sig &&
            ast_as<LambdaExpr*>(g.init.get())) {
            auto* le = ast_as<LambdaExpr*>(g.init.get());
            if (le->ret && g.ty->recorded_ret && g.ty->recorded_ret->same(*le->ret) &&
                g.ty->recorded_params.size() == le->params.size()) {
                bool sig_match = true;
                for (size_t j = 0; j < le->params.size(); ++j)
                    if (!g.ty->recorded_params[j]->same(*le->params[j].ty)) { sig_match = false; break; }
                if (sig_match) { g.ty->is_fn_handle = false; g.ty->is_lambda = true; }
            }
        }
    }
    // register globals (stable type pointers via intern)
    for (auto& g : prog.globals) {
        // Keyed ONLY by the canonical qualified name (`Ns::g`, or bare `g` at
        // top level): same-named globals in different namespaces are distinct
        // entries. Bare-name lookups go through Checker::global_key_in.
        if (!c.globals.count(g.key())) c.globals[g.key()] = {c.intern(*g.ty), g.is_const};
    }
    // Tier 1 enums (docs/planning/plan_ENUMS.md Section 4): pass 1.5 resolve variant values
    // + build the (enum,variant)->i32 table and the enum_names set; pass 1.6
    // reject enum names used in type positions (the untyped v1 hook); pass 1.7
    // rewrite every EnumAccessExpr to an IntLit BEFORE any function body is
    // checked, so check_expr / the const-folder / the switch case-value
    // literal-check / globals.hpp's initializer evaluator / codegen never see
    // an EnumAccessExpr at all (Section 5: codegen stays untouched).
    static const bool sema_trace = (std::getenv("EMBER_ROBUSTNESS_TRACE") != nullptr);
    auto st = [&](const char* s) { if (sema_trace) { std::fprintf(stderr, "    [sema] %s\n", s); std::fflush(stderr); } };
    auto abort_enum_depth = [&]() -> SemaResult {
        c.sema_err(std::string("compilation aborted: recursion depth exceeded in ") + c.enum_walk_depth_ctx, 1, 1);
        st("enum_depth_return");
        SemaResult r;
        r.errors = std::move(c.errs);
        r.warnings = std::move(c.warns);
        r.ok = false;
        return r;
    };
    st("resolve_enums");
    c.resolve_enums();
    c.check_declared_types_not_enum();
    c.validate_declarations();
    st("enum_walk_globals");
    for (auto& g : prog.globals) {
        if (g.init) c.lower_enum_access_expr(g.init);
        if (c.enum_walk_depth_ctx) return abort_enum_depth();
    }
    for (auto& sa : prog.static_asserts) {
        if (sa.cond) c.lower_enum_access_expr(sa.cond);
        if (c.enum_walk_depth_ctx) return abort_enum_depth();
    }
    c.fn_calls_len.reserve(prog.funcs.size());
    c.fn_has_lambda.reserve(prog.funcs.size());
    st("enum_walk_funcs");
    for (auto& f : prog.funcs) {
        c.walk_saw_len = false;
        c.walk_saw_lambda = false;
        c.lower_enum_access_block(f.body);
        if (c.enum_walk_depth_ctx) return abort_enum_depth();
        c.fn_calls_len.push_back(c.walk_saw_len);
        c.fn_has_lambda.push_back(c.walk_saw_lambda);
    }
    st("lower_len_calls");
    c.lower_len_calls();   // Pass 1.8: len(x) / x.len() -> FieldExpr, before every pre-pass
    if (c.enum_walk_depth_ctx) return abort_enum_depth();
    st("lower_constexpr");
    // constexpr call folding pre-pass (Tier 1): after enum lowering (so enum
    // variants are already IntLits) and BEFORE any check_expr runs (so global
    // initializers, case labels, and codegen all see the folded literal).
    // Walks every ExprPtr slot bottom-up; a CallExpr to a constexpr fn with
    // all-constant i64 args is evaluated and replaced with an IntLit. If the
    // eval fails (non-const arg, too-deep recursion, unsupported node), the
    // CallExpr is left as-is — the fn is still callable at runtime.
    // Global initializers, static_asserts, and constexpr fn bodies come before
    // non-constexpr fn bodies, so ConstInitPass sees folded constexpr bodies
    // and gets the shared step budget before heavy runtime-body folds run.
    // (A program without a constexpr function has nothing to fold: no walk.)
    const bool any_constexpr = std::any_of(prog.funcs.begin(), prog.funcs.end(), [](const FuncDecl& f) { return f.is_constexpr; });
    for (auto& g : prog.globals) {
        if (!any_constexpr) break;
        c.prepass_ns = g.ns; c.prepass_gns = g.ns;
        if (g.init) c.lower_constexpr_calls_expr(g.init);
    }
    c.prepass_ns.clear(); c.prepass_gns.clear();
    for (auto& sa : prog.static_asserts) {
        if (sa.cond && any_constexpr) c.lower_constexpr_calls_expr(sa.cond);
    }
    for (auto& f : prog.funcs) {
        if (!f.is_constexpr) continue;
        c.prepass_ns = Checker::gns_of(f); c.prepass_gns = Checker::gns_of(f);
        c.lower_constexpr_calls_block(f.body);
    }
    c.prepass_ns.clear(); c.prepass_gns.clear();
    // register script function signatures (pass 2 of docs/spec/COMPILER_PIPELINE.md Section 4:
    // all signatures resolved before any body is checked, so forward calls work)
    for (auto& f : prog.funcs) {
        Checker::ScriptSig ss;
        ss.ret = c.intern(*f.ret);
        for (auto& p : f.params) {
            const Type* pty = c.intern(*p.ty);
            ss.params.push_back(pty);
            ss.defaults.push_back(&p.default_val);
            if (p.default_val.kind == DefaultValue::Kind::None) {
                ss.required_count++;
            } else {
                // coarse kind-vs-declared-type check, up front at the
                // declaration - the synthesized literal still goes through
                // full check_expr()/adaptation at each call site regardless,
                // this just catches an obviously wrong default immediately
                // rather than only ever erroring lazily at the first
                // missing-arg call site.
                bool ok = (p.default_val.kind==DefaultValue::Kind::Int    && Checker::is_num_int(pty)) ||
                          (p.default_val.kind==DefaultValue::Kind::Float  && pty->is_float()) ||
                          (p.default_val.kind==DefaultValue::Kind::Bool   && pty->is_bool()) ||
                          (p.default_val.kind==DefaultValue::Kind::String &&
                           (pty->is_slice || (pty->prim==Prim::I64 && pty->struct_name=="string")));
                if (!ok) c.sema_err("default value for parameter '" + p.name + "' of '" + f.name +
                                "' does not match its declared type (" + pty->to_string() + ")",
                                p.loc.line, p.loc.col);
                else if (p.default_val.kind == DefaultValue::Kind::Int && p.default_val.wide &&
                         (pty->prim != Prim::U64 || !pty->enum_name.empty()))
                    c.sema_err("default value for parameter '" + p.name + "' of '" + f.name + "': " +
                               std::to_string(uint64_t(p.default_val.i)) +
                               " does not fit i64 (a decimal literal above 9223372036854775807 is only legal as u64)",
                               p.loc.line, p.loc.col);
            }
        }
        // Tier 1 namespaces: namespaced fns are registered under the
        // qualified name only (Ns::fn), not the bare name. They are callable
        // via Foo::bar() from anywhere (inside or outside the namespace).
        if (!f.ns.empty()) {
            c.script_sigs[f.ns + "::" + f.name] = ss;
        } else {
            c.script_sigs[f.name] = ss;
        }
    }

    // Slice-escape safety Stage 2 (C5): compute per-fn borrowed_params /
    // retained_params BEFORE any function body is checked. A forward call
    // from G to F (G checked first in the check_func loop below) must already
    // see F's sets, so this runs here, after script_sigs are registered and
    // before the check_func loop. The fixed-point converges transitivity
    // (return relay(s) where relay borrows its arg; g = relay(s) where relay
    // retains). See compute_borrow_retain() + is_local_array_view()'s CallExpr
    // case for how the sets are consumed.
    // #20 lambda param-type upgrade pre-pass: walk all fn bodies for CallExpr
    // args that are LambdaExprs. If the callee is a script fn whose param at
    // that position is a `fn(Args)->Ret` fn-handle type with a matching
    // recorded sig, upgrade that param type to is_lambda (16 bytes) so the
    // 16-byte lambda value {slot, env_ptr} fits + the body's call through that
    // param dispatches as a lambda call. Runs BEFORE body checking so the
    // upgraded param type is visible when the callee's body is checked. (v1
    // limitation: if a param receives a lambda in one call + a bare &fn handle
    // in another, the upgrade makes the &fn call a type error — acceptable for
    // v1; mixing the two callable shapes at one param is a follow-up.)
    c.upgrade_lambda_param_types();
    // K1: script_sigs interned COPIES of each param type before the upgrade
    // pre-pass mutated the FuncDecl's param types in place. Re-intern them so
    // every call site checks against the post-upgrade representation (a
    // lambda arg into an upgraded param, and a `&fn` into it is rejected),
    // the same type the callee's body is checked/lowered with.
    for (auto& f : prog.funcs) {
        const std::string key = f.ns.empty() ? f.name : f.ns + "::" + f.name;
        auto sit = c.script_sigs.find(key);
        if (sit == c.script_sigs.end()) continue;
        for (size_t i = 0; i < f.params.size() && i < sit->second.params.size(); ++i)
            if (f.params[i].ty && !f.params[i].ty->same(*sit->second.params[i]))
                sit->second.params[i] = c.intern(*f.params[i].ty);
    }

    c.compute_borrow_retain();
    c.compute_written_params();   // GA-SAFE-01b

    // Global initializers obey the same nominal assignment barrier as locals.
    // Check them after signatures are registered so any initializer call has
    // the normal native/script result type available. An aggregate (struct /
    // fixed-array / slice) global's initializer is a StructLit/ArrayLit; the
    // ArrayLit path uses the aggregate_cast_init == &e discriminator to allow
    // a fixed-array ArrayLit ONLY as a direct init, so set it to the init expr
    // for the duration of this check (mirrors LetStmt's own setting, c2/c3).
    for (auto& g : prog.globals) {
        // GA-LANG-14: a const is deeply immutable, and a list or map inside it could never be filled
        if (g.is_const && c.tc_holds_list(c.globals[g.key()].ty) && !tc::is_growable(c.globals[g.key()].ty))
            c.sema_err("const '" + g.name + "' holds a list or map, which could never be filled: write `global " + g.name + ": " +
                c.globals[g.key()].ty->to_string() + " = ...;`", g.loc.line, g.loc.col);
        if (!g.init) {
            // K1 (as for locals): a zero-filled fn handle is slot 0 - a forged handle.
            const Type* gt = c.globals[g.key()].ty;
            if (gt && c.type_contains_callable(gt))
                c.sema_err("global '" + g.name + "' of type " + gt->to_string() + " holds a function "
                    "handle/lambda and must be initialized", g.loc.line, g.loc.col);
            continue;
        }
        const Type* want = c.globals[g.key()].ty;
        const Expr* saved_aggregate_cast_init = c.aggregate_cast_init;
        c.aggregate_cast_init = g.init.get();
        c.global_init_structlits.clear();
        c.global_init_arraylits.clear();
        c.collect_global_init_structlits(*g.init);   // TS2
        const std::string saved_ns = c.current_ns, saved_gns = c.current_gns;
        c.current_gns = g.ns;
        c.current_ns = g.ns;
        const Type* got = c.check_value(g.init, want);
        c.tc_resolve_slot(g.init);   // GA-LANG-14: `cap(list) * 2` folds in ConstInitPass
        c.current_ns = saved_ns; c.current_gns = saved_gns;
        c.global_init_structlits.clear();
        c.global_init_arraylits.clear();
        c.aggregate_cast_init = saved_aggregate_cast_init;
        if (got && got->is_lambda)
            c.report_lambda_env_escape(*g.init, "stored in global '" + g.name + "'");
        if (!Checker::types_compatible(want, got))
            c.sema_err("global initializer type mismatch (" + want->to_string() + " = " +
                  got->to_string() + ")" + Checker::mismatch_hint(want, got, g.init.get()), g.loc.line, g.loc.col);
        // RC57 (K2): the load-time initializer bakes a TOP-LEVEL slice global
        // only from an ArrayLit (its elements go to the global's backing
        // region). Any other initializer - a non-empty string literal,
        // another global, a view `arr[..]` - was silently left as the empty
        // slice on every backend. The empty string literal IS the empty
        // slice the block starts with, so it stays legal.
        if (want && want->is_slice && g.init && !ast_as<const ArrayLit*>(g.init.get())) {
            const auto* lit = ast_as<const StringLit*>(g.init.get());
            if (!(lit && lit->s.empty()))
                c.sema_err("slice global '" + g.name + "' initializer must be an array literal "
                      "(`[a, b, ...]`); a string literal, another global or a view is not baked "
                      "at load and would silently start empty; to start from a string's bytes write "
                      "them as an array literal ([104, 101]); for a view or alias declare a global "
                      "fixed array and use ARR[..] where you need the slice",
                      g.loc.line, g.loc.col);
        }
        // K2: the load-time initializer (globals.hpp) bakes only a TOP-LEVEL
        // slice global's backing region. A slice nested inside an aggregate
        // initializer (a struct field, a fixed-array element, a slice-of-
        // slices element) has no backing storage in the block and is never
        // baked - reject it instead of silently starting empty.
        c.check_global_init_embedded_slices(*g.init, want, true, g.loc);
        c.check_global_init_callables(*g.init, want, g.loc);
    }
    ConstInitPass(c, prog).run();
    // Fold constexpr calls in non-constexpr function bodies after ConstInitPass
    // so heavy runtime-body folds cannot exhaust the shared step budget before
    // const-from-const global initializers finish folding.
    for (auto& f : prog.funcs) {
        if (f.is_constexpr || !any_constexpr) continue;
        c.prepass_ns = Checker::gns_of(f); c.prepass_gns = Checker::gns_of(f);
        c.lower_constexpr_calls_block(f.body);
    }
    c.prepass_ns.clear(); c.prepass_gns.clear();
    // K6: cap the total globals-block size. Hosts allocate the block from the
    // declared layout; an unbounded declaration (`global g: i64[268435455]`
    // times many globals, or a huge slice literal) must be a compile error,
    // not a multi-GiB host allocation or a size_t overflow in a host's sizing.
    {
        constexpr int64_t MAX_GLOBALS_BYTES = int64_t(64) << 20;   // 64 MiB
        int64_t total = 0;
        bool over = false;
        for (auto& g : prog.globals) {
            auto git = c.globals.find(g.key());
            const Type* t = git != c.globals.end() ? git->second.ty : nullptr;
            int64_t sz = c.final_value_bytes(t);
            if (sz < 0) sz = 8;                    // unknown (no struct table): a handle-sized slot
            if (sz >= Checker::VB_TOO_LARGE) { over = true; break; }   // oversized / wrapping array
            sz = (sz + 7) & ~int64_t(7);   // hosts align every global slot to 8
            if (t && t->is_slice && g.init) {
                // only ever sees slice ArrayLits; repeat literals need a fixed-array type
                if (auto* al = ast_as<const ArrayLit*>(g.init.get())) {
                    int64_t es = c.final_value_bytes(t->elem.get());
                    if (es < 0) es = 8;
                    if (es >= Checker::VB_TOO_LARGE) { over = true; break; }
                    const int64_t n = int64_t(al->elements.size());
                    if (es > 0 && n > (MAX_GLOBALS_BYTES / es)) { over = true; break; }
                    sz += ((n * es) + 7) & ~int64_t(7);
                }
            }
            if (sz > MAX_GLOBALS_BYTES - total) { over = true; break; }
            total += sz;
        }
        if (over)
            c.sema_err("total size of globals exceeds the " + std::to_string(MAX_GLOBALS_BYTES >> 20) +
                  " MiB globals-block budget", 1, 1);
    }

    // check each function. #20: synthetic lambda fns (__lambda_N) are
    // checked AFTER all non-lambda fns — their captures + env layout are
    // determined by check_lambda, which runs during the ENCLOSING fn's check
    // (the fn whose body holds the LambdaExpr). Checking lambda fns after all
    // their enclosing fns ensures lf->lambda_captures is populated before
    // check_lambda_func binds them.
    // Build slot -> FuncDecl index map for @realtime DAG helper verification.
    for (size_t i = 0; i < prog.funcs.size(); ++i) {
        const auto& fn = prog.funcs[i];
        if (fn.is_lambda) continue;
        int slot = fn.slot;
        if (slot < 0) {
            const std::string key = fn.ns.empty() ? fn.name : (fn.ns + "::" + fn.name);
            auto sit = script_slots.find(key);
            if (sit != script_slots.end()) slot = sit->second;
        }
        if (slot >= 0) c.rt_slot_to_func_idx[slot] = i;
    }

    c.fn_err_start = c.errs.size();
    try {
    for (auto& f : prog.funcs) {
        if (!f.is_lambda) c.check_func(f);
    }
    // Nested lambdas: a lambda fn's captures are set by check_lambda, which
    // runs during the body-check of its ENCLOSING fn. For a top-level lambda
    // the enclosing fn is a non-lambda (checked above). For a NESTED lambda
    // the enclosing fn is itself a lambda fn — so the enclosing lambda must
    // be checked first (its check_lambda_func walks its body, which calls
    // check_lambda on the nested lambda, populating the nested lambda's
    // captures + scope snapshot). Process lambda fns in dependency order with
    // a fixpoint: a lambda is ready to check once check_lambda has prepended
    // its hidden __env param (params[0].name == "__env"); skip any not yet
    // ready and repeat until no progress. Any lambda still unready at the end
    // (e.g. an unreferenced lambda literal whose enclosing fn was never
    // checked) is checked anyway to surface body errors.
    std::vector<bool> done(prog.funcs.size(), false);
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t i = 0; i < prog.funcs.size(); ++i) {
            if (done[i] || !prog.funcs[i].is_lambda) continue;
            const bool ready = prog.funcs[i].env_param_prepended;
            if (!ready) continue;
            c.check_func(prog.funcs[i]);
            done[i] = true;
            progress = true;
        }
    }
    for (size_t i = 0; i < prog.funcs.size(); ++i) {
        if (prog.funcs[i].is_lambda && !done[i]) c.check_func(prog.funcs[i]);
    }
    c.dedupe_unknown_errors();
    c.validate_realtime_cycles();
    } catch (const SemaError& se) {
        c.sema_err(se.msg, se.line, se.col);
    }

    // Tier 1 static_assert: check top-level assertions (in-body ones are
    // checked inside check_stmt). Runs after function bodies so all script
    // signatures + globals are registered (a top-level static_assert cond may
    // reference a global or call a fn — the constexpr-call pre-pass already
    // folded constexpr calls to IntLits, but a non-constexpr fn call or a
    // global reference still needs check_expr's name resolution to succeed).
    c.current_ns.clear();
    c.current_gns.clear();
    for (auto& sa : prog.static_asserts) {
        c.check_static_assert(sa);
    }
    if (c.len_struct_callable) c.resolve_pending_len_calls();
    c.resolve_tc_calls();   // GA-LANG-14: any handled len / cap call still nested in an expression
    c.tc_check_list_reentry();   // GA-LANG-14 phase 2: a local list is one hidden global: no re-entry, no yield
    c.tc_check_moving_elements();   // `es[0].pool[f()]` where f makes es longer
    for (auto& hg : c.tc_hidden_globals) prog.globals.push_back(std::move(hg));   // the hosts size the globals block from these
    c.tc_hidden_globals.clear();
    {   // A host without lists or maps: say that once per type, and drop what only follows from it (the natives the rewrites call
        // are unknown there, by names no author wrote).
        const auto unavailable = [](const SemaError& e) { return e.msg.find("are not available here") != std::string::npos; };
        if (std::any_of(c.errs.begin(), c.errs.end(), unavailable))
            c.errs.erase(std::remove_if(c.errs.begin(), c.errs.end(), [&](const SemaError& e) { return !unavailable(e); }), c.errs.end());
    }

    // GA-DIAG-06: a misspelled annotation (`@on_tik`) silently dropped the contract it named.
    // A name close to a known one is an error that says which; a far-off name stays a warning
    // (a host may read its own tags).
    {
        static const std::vector<std::string> known = {
            "entry", "on_tick", "on_reload", "event", "realtime", "noinline", "inline", "obf", "obf_keyed",
            "shader", "grid", "param", "plugin", "preset", "sidechain", "export", "land", "far", "wake"};
        for (const auto& f : prog.funcs) {
            if (f.is_lambda) continue;
            for (const auto& a : f.annotations) {
                if (a.name == "layout") {
                    const uint32_t ln = a.line ? a.line : f.loc.line, cl = a.line ? a.col : f.loc.col;
                    c.sema_err("'@layout' is only valid on struct declarations, not on fn '" + f.name + "'", ln, cl);
                    continue;
                }
                if (std::find(known.begin(), known.end(), a.name) != known.end()) continue;
                const uint32_t ln = a.line ? a.line : f.loc.line, cl = a.line ? a.col : f.loc.col;
                const std::string nearest = ember::suggest_nearest(a.name, known);
                if (!nearest.empty())
                    c.sema_err("unknown annotation '@" + a.name + "' on fn '" + f.name + "': did you mean '@" + nearest + "'?",
                        ln, cl);
                else {
                    std::string list;
                    for (const auto& k : known) list += (list.empty() ? "@" : ", @") + k;
                    c.sema_warn("unknown annotation '@" + a.name + "' on fn '" + f.name + "' has no effect unless the host reads it; "
                        "the language's own are " + list, ln, cl);
                }
            }
        }
        // GA-LANG-17: validate struct annotations (`@layout(c)` only).
        static const std::vector<std::string> known_struct = {"layout"};
        for (const auto& sd : prog.structs) {
            if (sd.synthesized) continue;
            bool seen_layout = false;
            for (const auto& a : sd.annotations) {
                const uint32_t ln = a.line ? a.line : sd.loc.line, cl = a.line ? a.col : sd.loc.col;
                if (a.name != "layout") {
                    const std::string nearest = ember::suggest_nearest(a.name, known_struct);
                    if (!nearest.empty())
                        c.sema_err("unknown annotation '@" + a.name + "' on struct '" + sd.name + "': did you mean '@" + nearest + "'?",
                            ln, cl);
                    else
                        c.sema_err("unknown annotation '@" + a.name + "' on struct '" + sd.name + "': only '@layout(c)' is supported on structs",
                            ln, cl);
                    continue;
                }
                if (seen_layout) {
                    c.sema_err("duplicate '@layout' annotation on struct '" + sd.name + "'", ln, cl);
                    continue;
                }
                seen_layout = true;
                if (a.args.size() != 1) {
                    c.sema_err("'@layout' on struct '" + sd.name + "' expects exactly 1 argument ('c'), got " +
                        std::to_string(a.args.size()), ln, cl);
                    continue;
                }
                if (!a.arg_is_ident.empty() && !a.arg_is_ident[0]) {
                    c.sema_err("'@layout' on struct '" + sd.name + "' expects a layout identifier ('c'), not a literal",
                        ln, cl);
                    continue;
                }
                if (a.args[0] != "c") {
                    if (a.args[0] == "packed")
                        c.sema_err("unknown layout 'packed' in '@layout' on struct '" + sd.name +
                            "'; packed is already the default layout (supported: c)", ln, cl);
                    else
                        c.sema_err("unknown layout '" + a.args[0] + "' in '@layout' on struct '" + sd.name +
                            "'; supported layouts: c", ln, cl);
                }
            }
        }
    }

    // TS6 (K5, sema side): a function annotated @entry / @on_tick / @event
    // is called by hosts through the zero-argument thunk (ember_call_void);
    // any other shape reads a stray register as a parameter or misreads the
    // return (hidden struct pointer, two-word slice/lambda, float register).
    // Hosts re-check before every call (lifecycle.hpp); sema rejects it up
    // front on every backend with the same rule (host_signature_ok). Runs
    // after the bodies so is_coroutine (a yielding body) is known.
    for (const auto& f : prog.funcs) {
        if (f.is_lambda) continue;
        for (const auto& a : f.annotations) {
            if (a.name != "entry" && a.name != "on_tick" && a.name != "event") continue;
            std::string why;
            if (!host_signature_ok(f, HostThunk::Void, &why))
                c.sema_err("@" + a.name + " function '" + f.name + "' cannot be called by the host: " +
                      why + (f.params.empty() ? std::string() :
                      "; annotated host functions take no parameters; keep state in a global and read "
                      "host data through natives (see docs/LIFECYCLE.md)"), f.loc.line, f.loc.col);
            break;
        }
    }

    SemaResult r;
    r.errors = std::move(c.errs);
    r.warnings = std::move(c.warns);
    r.ok = r.errors.empty();
    r.borrow_retain_steps = c.br_steps_spent;
    r.borrow_retain_budget = c.br_budget_used;
    r.first_native_code_call = std::move(c.first_native_code_call);
    return r;
}

// ---- GA-LANG-14 typed containers (phase 1) ----

// GA-LANG-16 item 0: rewrite a block-level `let a: T[N] = [v; N];` before it is checked.
//  - v is the all-zero literal of T: drop the initializer (every backend zero-fills a
//    no-init let on every execution, including loop re-entry).
//  - otherwise: `let __tc$rK: T = v;` (v evaluated exactly once), the let without its
//    initializer, and `for (let mut __tc$iK: i64 = 0; __tc$iK < N; __tc$iK += 1) { a[__tc$iK] = __tc$rK; }`.
// Anything else (slice target, count mismatch, callable elements, ...) is left for the
// ArrayLit check to report.
void Checker::tc_rewrite_stmt(Block& b, size_t si) {
    if (auto* es = ast_as<ExprStmt*>(b.stmts[si].get())) {
        if (tc_rewrite_assert(b, si, *es)) return;
        if (tc_gmap_rewrite_assign(b, si, *es)) return;
        if (tc_rewrite_list_assign(b, si, *es)) return;
        tc_rewrite_list_call(b, si, *es);
        return;
    }
    if (auto* ll = ast_as<LetStmt*>(b.stmts[si].get()); ll && ll->ty && tc::is_growable(ll->ty.get()) && !ll->tc_list_local) {
        tc_rewrite_list_let(b, si, *ll);
        return;
    }
    if (auto* fe = ast_as<ForEachStmt*>(b.stmts[si].get())) { tc_rewrite_foreach(b, si, *fe); return; }
    auto* ls = ast_as<LetStmt*>(b.stmts[si].get());
    if (!ls || !ls->init || ls->is_auto || !ls->ty) return;
    auto* al = ast_as<ArrayLit*>(ls->init.get());
    if (!al) return;
    if (const Type* items = tc_items(ls->ty.get())) { tc_rewrite_blist_let(b, si, *ls, *al, *items); return; }
    if (!al->repeat || al->elements.size() != 1) return;
    const Type& at = *ls->ty;
    if (at.is_slice || at.array_len != al->repeat || !at.elem) return;
    if (type_contains_callable(at.elem.get())) return;
    if (tc::zero_literal_matches(*al->elements[0], *at.elem)) { ls->init.reset(); return; }
    const Loc vl = al->elements[0]->loc;
    const int k = tc_counter++;
    const std::string rname = tc::temp_name("r", k), iname = tc::temp_name("i", k);
    auto tmp = tc::let(rname, std::make_shared<Type>(*at.elem), std::move(al->elements[0]), false, vl);
    ls->init.reset();
    Block body;
    body.stmts.push_back(tc::expr_stmt(tc::assign(
        tc::index(tc::ident(ls->name, vl), tc::ident(iname, vl), vl), tc::ident(rname, vl), vl, true), vl));
    auto loop = tc::for_stmt(
        tc::let(iname, std::make_shared<Type>(type_i64()), tc::int_lit(0, vl), true, vl),
        tc::binary(BinExpr::Op::Lt, tc::ident(iname, vl), tc::int_lit((int64_t)at.array_len, vl), vl),
        tc::assign(tc::ident(iname, vl), tc::int_lit(1, vl), vl, false, BinExpr::Op::Add),
        std::move(body), vl);
    b.stmts.insert(b.stmts.begin() + si + 1, std::move(loop));
    b.stmts.insert(b.stmts.begin() + si, std::move(tmp));
    tc_rewrite_stmt(b, si);   // the temp itself may be a nested repeat literal (`[[7; 2]; 3]`)
}


// `T[..N]` -> the synthesized layout's `items` field type (a fixed array T[N]); nullptr otherwise.
const Type* Checker::tc_items(const Type* t) const {
    if (!tc::is_bounded(t) || !structs) return nullptr;
    auto it = structs->find(t->struct_name);
    if (it == structs->end()) return nullptr;
    auto fit = it->second.fields.find("items");
    return fit == it->second.fields.end() ? nullptr : fit->second.ty;
}

// Local initializer of a bounded list: `let c: T[..N] = [a, b];`, `= []`, `= [v; K];`.
//  - `[]`: drop the initializer (a no-init let is zero-filled on every execution = the empty list).
//  - `[a, b]`: `let __tc$eK: T = <elem K>;` per element (each evaluated once, in order, before the
//    list exists), the list let without init, `c.items[K] = __tc$eK;` per element, `c.len = count;`.
//  - `[v; K]`: one temp, the list let, a fill loop over items[0..K) (none when v is the zero literal), `c.len = K`.
// Over capacity (or a malformed repeat) is left for the ArrayLit check to report.
void Checker::tc_rewrite_blist_let(Block& b, size_t si, LetStmt& ls, ArrayLit& al, const Type& items) {
    if (!items.elem) return;
    if (al.repeat && al.elements.size() != 1) return;
    const size_t count = al.repeat ? size_t(al.repeat) : al.elements.size();
    if (count > items.array_len) return;
    const Type& elem = *items.elem;
    const Loc l = ls.loc;
    const std::string name = ls.name;
    auto store = [&](ExprPtr idx, const std::string& tmp, Loc at) {
        return tc::expr_stmt(tc::assign(
            tc::index(tc::internal_field(tc::ident(name, at), "items", at), std::move(idx), at),
            tc::ident(tmp, at), at, true), at);
    };
    auto set_len = [&](size_t n) {
        return tc::expr_stmt(tc::assign(tc::internal_field(tc::ident(name, l), "len", l),
            tc::int_lit((int64_t)n, l), l, true), l);
    };
    std::vector<StmtPtr> pre, post;
    if (count == 0) {
        ls.init.reset();
        return;
    }
    if (!al.repeat) {
        for (size_t k = 0; k < count; ++k) {
            const Loc el = al.elements[k]->loc;
            const std::string tmp = tc::temp_name("e", tc_counter++);
            pre.push_back(tc::let(tmp, std::make_shared<Type>(elem), std::move(al.elements[k]), false, el));
            post.push_back(store(tc::int_lit((int64_t)k, el), tmp, el));
        }
        post.push_back(set_len(count));
    } else if (tc::zero_literal_matches(*al.elements[0], elem)) {
        post.push_back(set_len(count));
    } else {
        const Loc vl = al.elements[0]->loc;
        const int k = tc_counter++;
        const std::string rname = tc::temp_name("r", k), iname = tc::temp_name("i", k);
        pre.push_back(tc::let(rname, std::make_shared<Type>(elem), std::move(al.elements[0]), false, vl));
        Block body;
        body.stmts.push_back(store(tc::ident(iname, vl), rname, vl));
        post.push_back(tc::for_stmt(
            tc::let(iname, std::make_shared<Type>(type_i64()), tc::int_lit(0, vl), true, vl),
            tc::binary(BinExpr::Op::Lt, tc::ident(iname, vl), tc::int_lit((int64_t)count, vl), vl),
            tc::assign(tc::ident(iname, vl), tc::int_lit(1, vl), vl, false, BinExpr::Op::Add),
            std::move(body), vl));
        post.push_back(set_len(count));
    }
    ls.init.reset();   // frees `al`
    const size_t npre = pre.size();
    b.stmts.insert(b.stmts.begin() + si + 1, std::make_move_iterator(post.begin()), std::make_move_iterator(post.end()));
    b.stmts.insert(b.stmts.begin() + si, std::make_move_iterator(pre.begin()), std::make_move_iterator(pre.end()));
    // a temp may itself be a literal for a nested list / repeat (`[[1], [2]]`): expand from the first one
    for (size_t k = 0; k < npre; ++k) tc_rewrite_stmt(b, si + k);
}

// Element types a bounded list may hold: plain data only (integers, floats, bool, typed enums,
// registered structs / fixed arrays / bounded lists of those). A bounded list element is validated
// on its own synthesized declaration, so it is not re-walked here.
bool Checker::tc_plain_data(const Type& t, std::unordered_set<std::string>& visiting) const {
    if (t.is_gc_ref || t.is_slice || t.is_lambda || t.is_fn_handle || t.is_cross_module_handle) return false;
    if (t.array_len > 0) return t.elem && tc_plain_data(*t.elem, visiting);
    if (!t.struct_name.empty()) {
        if (tc::is_bounded_name(t.struct_name)) return true;
        if (t.prim != Prim::Void || !structs) return false;       // opaque handle / untyped enum
        auto it = structs->find(t.struct_name);
        if (it == structs->end()) return false;
        if (!visiting.insert(t.struct_name).second) return true;   // already being walked
        for (const auto& fname : it->second.field_names) {
            auto fit = it->second.fields.find(fname);
            if (fit == it->second.fields.end() || !fit->second.ty || !tc_plain_data(*fit->second.ty, visiting))
                return false;
        }
        return true;
    }
    return t.prim != Prim::Void;   // integers, floats, bool, typed enums (backing prim + enum_name)
}

// Once per spelled bounded-list type (at its first use): size / layout and D8 element checks.
void Checker::tc_validate_synth_decls() {
    if (!prog || !structs) return;
    for (auto& sd : prog->structs) {
        if (!sd.synthesized || sd.fields.size() != 2 || !sd.fields[1].ty || !sd.fields[1].ty->elem) continue;
        if (tc::is_map_name(sd.name) || tc::is_map_name(sd.name.substr(0, sd.name.size() >= 2 && sd.name.compare(sd.name.size() - 2, 2, "$c") == 0 ? sd.name.size() - 2 : sd.name.size())))
            continue;   // a map (or its core): tc_validate_glists checks it
        const Type& elem = *sd.fields[1].ty->elem;
        if (!structs->count(sd.name)) {
            // A user struct (or nested list) the element names that has no layout reports its own error.
            const Type* base = &elem;
            while (base->array_len > 0 && base->elem) base = base->elem.get();
            bool covered = false;
            if (!base->struct_name.empty() && !structs->count(base->struct_name))
                for (auto& other : prog->structs) if (other.name == base->struct_name) { covered = true; break; }
            if (!covered)
                sema_err("bounded list " + sd.name + " is too large or contains itself", sd.loc.line, sd.loc.col);
            continue;
        }
        std::unordered_set<std::string> visiting;
        if (!tc_plain_data(elem, visiting))
            sema_err("bounded list element type " + elem.to_string() + " is not supported: elements must be "
                "plain data (integers, floats, bool, typed enums, or structs / fixed arrays of those)",
                sd.loc.line, sd.loc.col);
    }
}

// D4: bounded lists are never passed or returned by value (a copy of the whole storage per call).
void Checker::tc_reject_by_value(const Type& t, bool is_ret, const std::string& who, const Loc& loc) {
    if (tc::is_bounded(&t)) {
        const Type* items = tc_items(&t);
        if (is_ret)
            sema_err("function '" + who + "' returns a bounded list " + t.to_string() + " by value: bounded lists "
                "are not returned by value; write into a list the caller owns (a global or a struct field)",
                loc.line, loc.col);
        else
            sema_err("parameter '" + who + "' has bounded list type " + t.to_string() + ": bounded lists are not "
                "passed by value; take a slice `" + (items && items->elem ? items->elem->to_string() : std::string("T")) +
                "[]` parameter and pass `" + who + "[..]`", loc.line, loc.col);
    }
}

// D4 for fn-handle / lambda TYPES: their recorded parameters and return may not be bounded lists either.
void Checker::tc_check_callable_type(const Type* t, const Loc& loc, int depth) {
    if (!t || depth > 16) return;
    if (t->is_fn_handle || t->is_lambda) {
        for (const auto& p : t->recorded_params) {
            if (!p) continue;
            if (tc::is_growable(p.get()) || p->list_ref)
                sema_err("function type " + t->to_string() + " takes the list " + p->to_string() +
                    ": a list cannot be passed through a function handle; keep it in a global", loc.line, loc.col);
            if (tc::is_bounded(p.get()))
                sema_err("function type " + t->to_string() + " takes bounded list " + p->to_string() +
                    ": bounded lists are not passed by value; take a slice parameter instead", loc.line, loc.col);
            else tc_check_callable_type(p.get(), loc, depth + 1);
        }
        if (t->recorded_ret) {
            if (tc::is_bounded(t->recorded_ret.get()))
                sema_err("function type " + t->to_string() + " returns bounded list " + t->recorded_ret->to_string() +
                    ": bounded lists are not returned by value", loc.line, loc.col);
            else tc_check_callable_type(t->recorded_ret.get(), loc, depth + 1);
        }
        return;
    }
    if ((t->is_gc_ref || t->is_slice || t->array_len > 0) && t->elem) tc_check_callable_type(t->elem.get(), loc, depth + 1);
}

// ---- GA-LANG-14 typed containers (phase 1) ---- element access, views, len / cap ----

// PEEK PROTOCOL: learn the type of a pure path without checking the original node. The clone is
// checked, its diagnostics are dropped, and it is kept alive (side tables may hold its address).
const Type* Checker::tc_peek(const Expr& path) {
    ExprPtr clone = tc::clone_pure(path);
    if (!clone) return nullptr;
    const size_t e0 = errs.size(), w0 = warns.size(), m0 = tc_moving_indexes.size();
    const Type* t = check_expr(*clone);
    errs.resize(e0);
    warns.resize(w0);
    tc_moving_indexes.resize(m0);
    tc_probes.push_back(std::move(clone));
    return t;
}

// `base` (a checked bounded list) -> the slice view `base.items[..<pristine>.len]`. Only the `len`
// read is checked here; `base` is already checked.
ExprPtr Checker::tc_view_of(ExprPtr base, ExprPtr pristine, const Type* items, Loc l) {
    auto vw = std::make_unique<ViewExpr>();
    vw->loc = l;
    vw->base = tc::internal_field(std::move(base), "items", l);
    vw->base->ty = items;
    vw->hi = tc::field(std::move(pristine), "len", l);
    check_expr(*vw->hi);
    vw->ty = intern(make_slice(items->elem));
    return vw;
}

// Is the STORAGE of this checked place inside an element of a growable list or a value of a map? Such a place moves when the list or
// map grows, so nothing that was worked out from it may be used after script code ran.
bool Checker::tc_list_storage(const Expr& e) const {
    if (auto* f = ast_as<const FieldExpr*>(&e)) return f->base && tc_list_storage(*f->base);
    if (auto* i = ast_as<const IndexExpr*>(&e)) return i->tc_list || (i->base && tc_list_storage(*i->base));
    if (auto* v = ast_as<const ViewExpr*>(&e)) return v->base && tc_list_storage(*v->base);
    if (auto* c = ast_as<const CallExpr*>(&e)) return c->tc_lowered && tc_list_storage(*c->tc_lowered);
    return false;
}

// R2.6 (widened): is the STORAGE of this checked place inside a GC object?
bool Checker::tc_gc_storage(const Expr& e) const {
    auto fixed_or_list = [&](const Type* t) { return t && !t->is_slice && !t->is_gc_ref && (t->array_len > 0 || tc_items(t)); };
    if (ast_as<const DerefExpr*>(&e)) return true;
    if (auto* f = ast_as<const FieldExpr*>(&e)) {
        if (!f->base || !f->base->ty) return false;
        if (f->base->ty->is_gc_ref) return true;
        return tc_gc_storage(*f->base);
    }
    if (auto* i = ast_as<const IndexExpr*>(&e)) {
        if (!i->base || !i->base->ty) return false;
        if (fixed_or_list(i->base->ty) || ast_as<const ViewExpr*>(i->base.get())) return tc_gc_storage(*i->base);
        return false;
    }
    if (auto* v = ast_as<const ViewExpr*>(&e)) {
        if (!v->base || !v->base->ty) return false;
        // a view of a view (the exempt indexed `c[a..b]`, or a list's lowered `c.items[..c.len]`) stays in GC storage (GCV-5)
        return (fixed_or_list(v->base->ty) || ast_as<const ViewExpr*>(v->base.get())) ? tc_gc_storage(*v->base) : false;
    }
    // pop(L) / L.pop(): the lowered form `L.items[..L.len][...]` is only swapped in after checking, so look through it (GCV-2)
    if (auto* c = ast_as<const CallExpr*>(&e)) return c->tc_lowered && tc_gc_storage(*c->tc_lowered);
    if (auto* t = ast_as<const TernaryExpr*>(&e))
        return (t->then_e && tc_gc_storage(*t->then_e)) || (t->else_e && tc_gc_storage(*t->else_e));
    return false;
}

// Is argument 1 of this len / cap call (checked here, once) a bounded list? Only used to word the
// "unknown function" diagnostic of an impure argument; the call is an error either way.
bool Checker::tc_arg_is_list(CallExpr& c) {
    ExprPtr* a = c.receiver ? &c.receiver : (c.args.empty() ? nullptr : &c.args[0]);
    return a && *a && tc_items(check_expr(**a)) != nullptr;
}

// `len(c)` / `c.len()` / `cap(c)` / `c.cap()` on a bounded list. Declines (returns false) unless
// argument 1 is a pure path whose peeked type is a bounded list, so a user fn named len / cap that
// takes anything else keeps its normal resolution.
bool Checker::tc_try_builtin_call(CallExpr& c) {
    const std::string& w = c.name;
    const bool is_stmt_builtin = is_word(w, "push") || is_word(w, "insert") || is_word(w, "remove") || is_word(w, "remove_swap") || is_word(w, "clear") ||
                                 is_word(w, "reserve") || is_word(w, "resize");
    // An expression can be checked more than once (the index of a name that does not exist, a value tried against a wanted type): a call that is written out
    // already keeps what it got, and one that was refused (an error is reported) keeps its type without a second message.
    if (c.tc_lowered) return true;
    if (!tc_refused_.empty() && tc_refused_.count(&c)) return true;
    if (!is_stmt_builtin && !is_word(w, "len") && !is_word(w, "cap") && !is_word(w, "pop") && !is_word(w, "swap_remove") && !is_word(w, "has") &&
        !is_word(w, "get") && !is_word(w, "keys") && !is_word(w, "values")) return false;   // nearly every call: not a word of lists and maps
    if (c.name == "resize" && tc_own_resize()) return false;
    const bool is_map_fn = (c.name == "has" || c.name == "get") && tc_any_map();
    if ((c.name == "keys" || c.name == "values") && tc_any_map() && c.module_alias.empty() && !c.indirect_target && !c.lambda_target &&
        !natives->count(c.name) && !script_slots->count(c.name) && !lookup_var(c.name) &&
        (current_ns.empty() || (!natives->count(current_ns + "::" + c.name) && !script_slots->count(current_ns + "::" + c.name)))) {   // a function of this namespace keeps its name
        Expr* a0 = c.receiver ? c.receiver.get() : (c.args.empty() ? nullptr : c.args[0].get());
        const Type* mp = a0 && tc::is_pure_path(*a0) ? tc_peek(*a0) : nullptr;
        if (tc_is_map(mp)) {   // anywhere but the right side of a list's `=` or `let`
            const Type* want = c.name == "keys" ? tc_gmap_key(mp) : tc_glist_elem(mp);
            const std::string mn = expr_chain_text(*a0);
            if (want && (tc_is_textkey(want) || tc_is_textval(want)))
                sema_err("the " + c.name + " of " + mn + " would be a list of texts, which lists do not hold yet: walk the map with `for (" +
                    (c.name == "keys" ? "k" : "k, v") + " in " + mn + ")`", c.loc.line, c.loc.col);
            else
                sema_err(c.name + "(" + mn + ") only copies into a list: write `let xs: " + (want ? want->to_string() : std::string("T")) + "[..] = " +
                    c.name + "(" + mn + ");` or `xs = " + c.name + "(" + mn + ");` first, and use xs", c.loc.line, c.loc.col);
            c.ty = err_type();
            tc_refused_.insert(&c);
            return true;
        }
    }
    if ((c.name != "len" && c.name != "cap" && c.name != "pop" && c.name != "swap_remove" && !is_stmt_builtin && !is_map_fn) ||
        !c.module_alias.empty() || c.indirect_target || c.lambda_target)
        return false;
    Expr* arg1 = c.receiver ? c.receiver.get() : (c.args.empty() ? nullptr : c.args[0].get());
    if (!arg1 || !tc::is_pure_path(*arg1)) return false;
    const Type* peeked = tc_peek(*arg1);
    if (is_map_fn && !tc_is_map(peeked)) return false;   // `has` / `get` of something else: an ordinary function
    if (tc_is_list(peeked)) {   // GA-LANG-14 phase 2
        if (is_stmt_builtin) {
            sema_err("`" + c.name + "(...)` on a " + tc_word(peeked) + " is a statement (it returns nothing); call it on its own line",
                c.loc.line, c.loc.col);
            c.ty = intern(type_i64());
            return true;
        }
        return tc_glist_expr_call(c, peeked);
    }
    const Type* items = tc_items(peeked);
    if (!items) return false;
    if (c.name == "swap_remove") return false;
    if (is_stmt_builtin) {
        sema_err("`" + c.name + "(...)` on a bounded list is a statement (it returns nothing); call it on its own line",
            c.loc.line, c.loc.col);
        c.ty = intern(type_i64());   // not void: a `let x = push(..)` must not add a second error
        return true;
    }
    if (c.name == "pop") return tc_try_pop(c);
    const bool ok = c.receiver ? c.args.empty() : c.args.size() == 1;
    if (!ok) {
        sema_err(c.name + " expects one argument", c.loc.line, c.loc.col);
        c.ty = intern(type_i64());
        return true;
    }
    ExprPtr lowered;
    if (c.name == "len") {
        lowered = tc::field(tc::clone_pure(*arg1), "len", c.loc);
        check_expr(*lowered);
    } else {
        auto lit = std::make_unique<IntLit>();
        lit->loc = c.loc; lit->v = int64_t(items->array_len); lit->computed = true; lit->ty = intern(type_i64());
        lowered = std::move(lit);
    }
    c.tc_lowered = std::move(lowered);
    c.ty = c.tc_lowered->ty;
    c.name = "__tc$" + c.name;
    tc_note_call();
    return true;
}

// `pop(c)` / `c.pop()` on a bounded list (argument 1 already known to be a pure-path list):
//   c.items[..c.len][(c.len -= (c.len > 0 ? 1 : 0))]
// The view bound reads the old len before the decrement; on an empty list the decrement is 0 and
// index 0 <u 0 traps with len unchanged.
bool Checker::tc_try_pop(CallExpr& c) {
    Expr* arg1 = c.receiver ? c.receiver.get() : c.args[0].get();
    const Type* items = tc_items(tc_peek(*arg1));
    const bool ok = c.receiver ? c.args.empty() : c.args.size() == 1;
    if (!ok) {
        sema_err("pop expects (list)", c.loc.line, c.loc.col);
        c.ty = items->elem ? intern(*items->elem) : intern(type_i64());
        return true;
    }
    const Loc l = c.loc;
    auto vw = std::make_unique<ViewExpr>();
    vw->loc = l;
    vw->base = tc::internal_field(tc::clone_pure(*arg1), "items", l);
    vw->hi = tc::field(tc::clone_pure(*arg1), "len", l);
    auto tern = std::make_unique<TernaryExpr>();
    tern->loc = l;
    tern->cond = tc::binary(BinExpr::Op::Gt, tc::field(tc::clone_pure(*arg1), "len", l), tc::int_lit(0, l), l);
    tern->then_e = tc::int_lit(1, l);
    tern->else_e = tc::int_lit(0, l);
    ExprPtr dec = tc::assign(tc::internal_field(tc::clone_pure(*arg1), "len", l), std::move(tern), l, false,
                             BinExpr::Op::Sub);
    ExprPtr lowered = tc::index(std::move(vw), std::move(dec), l);
    check_expr(*lowered);
    c.tc_lowered = std::move(lowered);
    c.ty = c.tc_lowered->ty;
    c.name = "__tc$pop";
    tc_note_call();
    return true;
}

// Move every non-literal index sub-expression of a pure path into an auto-typed
// `let __tc$kK = <index>;` temp (appended to `out`, left to right), so the path can be cloned and
// re-read without re-evaluating its indexes.
static void tc_freeze_path(Expr& e, std::vector<StmtPtr>& out, int& counter) {
    if (auto* f = ast_as<FieldExpr*>(&e)) { tc_freeze_path(*f->base, out, counter); return; }
    if (auto* d = ast_as<DerefExpr*>(&e)) { tc_freeze_path(*d->operand, out, counter); return; }
    if (auto* ix = ast_as<IndexExpr*>(&e)) {
        tc_freeze_path(*ix->base, out, counter);
        if (ast_as<IntLit*>(ix->index.get())) return;
        const Loc il = ix->index->loc;
        const std::string tmp = tc::temp_name("k", counter++);
        out.push_back(tc::let(tmp, nullptr, std::move(ix->index), false, il));
        ix->index = tc::ident(tmp, il);
    }
}

// for (x in P) body, P a pure path of type T[..N] or T[N]: an index loop that re-reads len (list)
// each iteration; x is a mutable copy of the element.
void Checker::tc_warn_changing_walked(const Block& body, const std::string& walked, bool& warned) {
    safety::DepthGuard guard(sema_prepass_depth, MAX_SEMA_PREPASS_DEPTH, "sema::tc_warn_changing_walked");
    auto check_call = [&](const Expr* e) {
        auto* c = ast_as<const CallExpr*>(e);
        if (!c || warned || !c->module_alias.empty() || c->indirect_target || c->lambda_target) return;
        if (c->name != "remove" && c->name != "remove_swap" && c->name != "clear" && c->name != "pop" && c->name != "resize") return;
        const Expr* a1 = c->receiver ? c->receiver.get() : (c->args.empty() ? nullptr : c->args[0].get());
        if (!a1 || !tc::is_pure_path(*a1) || expr_chain_text(*a1) != walked) return;
        warned = true;
        sema_warn("this loop walks '" + walked + "' and `" + c->name + "` changes it while it is walked: the loop skips an element or stops early; "
                  "collect what to remove first and remove after the loop, or walk with a `while` loop and an index", c->loc.line, c->loc.col);
    };
    std::function<void(const Block&)> blk;
    int inner = 0;   // loops and switches between the walk and the statement: a `break` in them does not leave the walk
    std::function<void(const Stmt&)> st = [&](const Stmt& s0) {
        if (warned) return;
        struct Inner { int& n; bool on; Inner(int& n_, bool on_) : n(n_), on(on_) { n += on; } ~Inner() { n -= on; } } in_loop(inner,
            ast_as<const WhileStmt*>(&s0) || ast_as<const ForStmt*>(&s0) || ast_as<const DoWhileStmt*>(&s0) || ast_as<const ForEachStmt*>(&s0) || ast_as<const SwitchStmt*>(&s0));
        if (auto* es = ast_as<const ExprStmt*>(&s0)) { check_call(es->expr.get()); return; }
        if (auto* ls = ast_as<const LetStmt*>(&s0)) { check_call(ls->init.get()); return; }
        if (auto* is = ast_as<const IfStmt*>(&s0)) {
            for_each_if_arm(*is, [&](const IfStmt& arm) { blk(arm.then_b); }, [&](const Block& eb) { blk(eb); });
        } else if (auto* ws = ast_as<const WhileStmt*>(&s0)) { blk(ws->body);
        } else if (auto* bs = ast_as<const BlockStmt*>(&s0)) { blk(bs->block);
        } else if (auto* fs = ast_as<const ForStmt*>(&s0)) { blk(fs->body);
        } else if (auto* dw = ast_as<const DoWhileStmt*>(&s0)) { blk(dw->body);
        } else if (auto* fe2 = ast_as<const ForEachStmt*>(&s0)) { blk(fe2->body);
        } else if (auto* sw = ast_as<const SwitchStmt*>(&s0)) { for (auto& cs : sw->cases) blk(cs.body);
        } else if (auto* ms = ast_as<const MatchStmt*>(&s0)) { for (auto& arm : ms->arms) blk(arm.body);
        } else if (auto* tc2 = ast_as<const TryCatchStmt*>(&s0)) { blk(tc2->try_body); for (const auto& cc : tc2->catches) blk(cc.body); }
    };
    blk = [&](const Block& b) {
        for (size_t i = 0; i < b.stmts.size(); ++i) {
            // `remove_swap(xs, i); break;` and `clear(xs); return;` leave the walk at once: nothing is skipped
            const Stmt* next = i + 1 < b.stmts.size() ? b.stmts[i + 1].get() : nullptr;
            if (next && (ast_as<const ReturnStmt*>(next) || (inner == 0 && ast_as<const BreakStmt*>(next))) && ast_as<const ExprStmt*>(b.stmts[i].get())) continue;
            st(*b.stmts[i]);
        }
    };
    blk(body);
}

bool Checker::tc_rewrite_foreach(Block& b, size_t si, ForEachStmt& fe) {
    if (!fe.iter || !tc::is_pure_path(*fe.iter)) return false;
    const Type* t = tc_peek(*fe.iter);
    if (!t) return false;
    const Type* items = tc_items(t);
    const bool glist = tc_is_list(t);   // GA-LANG-14 phase 2: the length is re-read every round, like a bounded list
    const bool fixed = !items && !glist && t->array_len > 0 && !t->is_slice && !t->is_gc_ref && t->elem;
    if (!(items && items->elem) && !fixed && !glist) return false;
    if (!fixed) { bool warned = false; tc_warn_changing_walked(fe.body, expr_chain_text(*fe.iter), warned); }
    const bool gmap = glist && tc_is_map(t);   // GA-LANG-14 phase 3: `for (k in m)` walks the keys in the order they were first put in
    const Type* elem = gmap ? tc_gmap_key(t) : glist ? tc_glist_elem(t) : items ? items->elem.get() : t->elem.get();
    if (!elem) return false;
    const Loc l = fe.loc;
    const int K = tc_counter++;
    auto bs = std::make_unique<BlockStmt>();
    bs->loc = l; bs->tc_scope = true;
    auto& out = bs->block.stmts;
    ExprPtr path = std::move(fe.iter);
    tc_freeze_path(*path, out, tc_counter);
    auto i64t = [&]() { return std::make_shared<Type>(type_i64()); };
    const std::string iname = tc::temp_name("i", K);
    auto init = tc::let(iname, i64t(), tc::int_lit(0, l), true, l);
    ExprPtr limit = (items || glist) ? tc::field(tc::clone_pure(*path), "len", l)
                          : tc::int_lit(int64_t(t->array_len), l);
    ExprPtr cond = tc::binary(BinExpr::Op::Lt, tc::ident(iname, l), std::move(limit), l);
    ExprPtr step = tc::assign(tc::ident(iname, l), tc::int_lit(1, l), l, false, BinExpr::Op::Add);
    Block body;
    const bool two = !fe.var2.empty();
    auto u8s = [&]() { return std::make_shared<Type>(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))); };
    if (two && !gmap) {   // `for (i, x in xs)`: the index first, then the element
        body.stmts.push_back(tc::let(fe.var, i64t(), tc::ident(iname, l), true, l));
        body.stmts.push_back(tc::let(fe.var2, std::make_shared<Type>(*elem), tc::index(tc::clone_pure(*path), tc::ident(iname, l), l), true, l));
    } else {
    if (gmap && tc_is_textkey(elem)) {   // k is a u8[] that looks into the letters of the map: no copy, no handle
        body.stmts.push_back(tc::let(fe.var, u8s(), tc_gmap_text_key(*path, t, [&]() { return tc::ident(iname, l); }, l), true, l));
    } else
    body.stmts.push_back(tc::let(fe.var, std::make_shared<Type>(*elem),
                                 tc::index(gmap ? tc_gmap_keys_view(*path, t, l) : tc::clone_pure(*path), tc::ident(iname, l), l), true, l));
    if (two) {   // `for (k, v in m)`: v is a copy of the value of the entry (a text: a u8[] that looks into the letters, like a text key)
        const Type* V = tc_glist_elem(t);
        if (tc_is_textval(V))
            body.stmts.push_back(tc::let(fe.var2, u8s(),
                tc_text_key_at(tc_gmap_letters_view(*path, t, l), [&]() { return tc_gmap_values_view(*path, t, l); }, [&]() { return tc::ident(iname, l); }, l), true, l));
        else
            body.stmts.push_back(tc::let(fe.var2, std::make_shared<Type>(*V),
                tc::index(tc_gmap_values_view(*path, t, l), tc::ident(iname, l), l), true, l));
    }
    }
    if (two && body.stmts.size() == 2) {   // `for (xs, x in xs)`: the first name hides the list, so the second one is read before it
        const Expr* root = path.get();
        for (;;) {
            if (auto* f = ast_as<const FieldExpr*>(root)) root = f->base.get();
            else if (auto* x = ast_as<const IndexExpr*>(root)) root = x->base.get();
            else break;
        }
        if (auto* rid = ast_as<const Ident*>(root); rid && rid->name == fe.var) std::swap(body.stmts[0], body.stmts[1]);
    }
    auto inner = std::make_unique<BlockStmt>();
    inner->loc = fe.body.stmts.empty() ? l : fe.body.stmts[0]->loc;
    inner->block = std::move(fe.body);
    body.stmts.push_back(std::move(inner));
    out.push_back(tc::for_stmt(std::move(init), std::move(cond), std::move(step), std::move(body), l));
    b.stmts[si] = std::move(bs);
    return true;
}

// Statement forms of push / insert / remove / remove_swap / clear on a bounded list: the call
// statement becomes a block with the argument temps, the explicit bounds checks and the stores.
// Anything that is not a pure-path list (or not a list) is left for normal resolution.
// GA-LANG-08: `assert(cond);` / `assert(cond, "text");` as a statement becomes
//   if (cond) { } else { <ThrowStmt assert_trap> }
// which every back end lowers to a branch and a Trap terminator (TrapReason::AssertFailed) carrying
// the assert's line:col and text. A program that defines its own `assert` (a function, native or
// variable) keeps calling that.
bool Checker::tc_rewrite_assert(Block& b, size_t si, ExprStmt& es) {
    auto* c = ast_as<CallExpr*>(es.expr.get());
    if (!c || c->name != "assert" || !c->module_alias.empty() || c->indirect_target || c->lambda_target || c->receiver)
        return false;
    if (natives->count("assert") || script_slots->count("assert") || lookup_var("assert")) return false;
    if (!current_ns.empty() && (natives->count(current_ns + "::assert") || script_slots->count(current_ns + "::assert")))
        return false;
    auto bad = [&](const std::string& m, Loc at) {
        sema_err(m, at.line, at.col);
        auto empty = std::make_unique<BlockStmt>();   // no follow-up errors from the normal call path
        empty->loc = es.loc;
        b.stmts[si] = std::move(empty);
        return true;
    };
    if (c->args.empty() || c->args.size() > 2)
        return bad("assert takes a condition and an optional text: `assert(cond);` or `assert(cond, \"what must hold\");`", c->loc);
    std::string detail = "assertion failed";
    if (c->args.size() == 2) {
        auto* sl = ast_as<StringLit*>(c->args[1].get());
        if (!sl)
            return bad("the text of an assert must be a string literal, like `assert(n > 0, \"n must be positive\");`", c->args[1]->loc);
        detail += ": " + sl->s;
    }
    auto th = std::make_unique<ThrowStmt>();
    th->loc = c->loc; th->assert_trap = true; th->assert_detail = std::move(detail);
    auto is = std::make_unique<IfStmt>();
    is->loc = es.loc; is->cond = std::move(c->args[0]); is->has_else = true; is->assert_if = true;
    is->else_b.stmts.push_back(std::move(th));
    b.stmts[si] = std::move(is);
    return true;
}

void Checker::tc_rewrite_list_call(Block& b, size_t si, ExprStmt& es) {
    auto* c = ast_as<CallExpr*>(es.expr.get());
    if (!c || !c->module_alias.empty() || c->indirect_target || c->lambda_target) return;
    enum Kind { Push, Insert, Remove, RemoveSwap, Clear, Resize } kind;
    size_t want;
    const char* usage;
    if (is_word(c->name, "push")) { kind = Push; want = 1; usage = "push expects (list, value)"; }
    else if (is_word(c->name, "insert")) { kind = Insert; want = 2; usage = "insert expects (list, index, value)"; }
    else if (is_word(c->name, "remove")) { kind = Remove; want = 1; usage = "remove expects (list, index)"; }
    else if (is_word(c->name, "remove_swap")) { kind = RemoveSwap; want = 1; usage = "remove_swap expects (list, index)"; }
    else if (is_word(c->name, "clear")) { kind = Clear; want = 0; usage = "clear expects (list)"; }
    else if (is_word(c->name, "resize")) { if (tc_own_resize()) return; kind = Resize; want = 1; usage = "resize expects (list, count)"; }
    else if (!is_word(c->name, "reserve")) return;
    ExprPtr* a1 = c->receiver ? &c->receiver : (c->args.empty() ? nullptr : &c->args[0]);
    if (!a1 || !tc::is_pure_path(**a1)) return;
    const Type* peeked = tc_peek(**a1);
    if (tc_is_list(peeked)) { tc_glist_rewrite_call(b, si, es, *c, *a1, peeked); return; }   // GA-LANG-14 phase 2
    if (c->name == "reserve") return;   // not a bounded-list operation
    const Type* items = tc_items(peeked);
    if (!items || !items->elem) return;
    const size_t argbase = c->receiver ? 0 : 1;   // index of the first non-list argument
    const size_t have = c->args.size() - argbase;
    const Loc l = c->loc;
    auto bs = std::make_unique<BlockStmt>();
    bs->loc = es.loc; bs->tc_scope = true;
    if (have != want) {
        sema_err(usage, l.line, l.col);
        b.stmts[si] = std::move(bs);   // empty block: no follow-up error from the normal path
        return;
    }
    const int K = tc_counter++;
    auto& out = bs->block.stmts;
    // (a) freeze the non-literal index expressions inside the path, left to right
    ExprPtr path = std::move(*a1);
    tc_freeze_path(*path, out, tc_counter);
    auto L = [&]() { return tc::clone_pure(*path); };
    auto itemsOf = [&](Loc at) { return tc::internal_field(L(), "items", at); };
    auto lenR = [&](Loc at) { return tc::field(L(), "len", at); };
    auto lenW = [&](Loc at) { return tc::internal_field(L(), "len", at); };
    auto id = [&](const char* tag, Loc at) { return tc::ident(tc::temp_name(tag, K), at); };
    auto i64t = [&]() { return std::make_shared<Type>(type_i64()); };
    auto elemt = [&]() { return std::make_shared<Type>(*items->elem); };
    auto num = [&](int64_t v, Loc at) { return tc::int_lit(v, at); };
    auto bin = [&](BinExpr::Op op, ExprPtr x, ExprPtr y, Loc at) { return tc::binary(op, std::move(x), std::move(y), at); };
    auto stmt = [&](ExprPtr e, Loc at) { out.push_back(tc::expr_stmt(std::move(e), at)); };
    auto store = [&](ExprPtr idx, ExprPtr val, Loc at) {
        // element stores are exempt from the deep-const check (the `len` write that ends every
        // builtin reports the const violation once)
        stmt(tc::assign(tc::index(itemsOf(at), std::move(idx), at), std::move(val), at, true), at);
    };
    ExprPtr arg_i, arg_v;
    {
        std::vector<ExprPtr>& av = c->args;
        const size_t base = argbase;
        if (kind == Push) arg_v = std::move(av[base]);
        else if (kind == Insert) { arg_i = std::move(av[base]); arg_v = std::move(av[base + 1]); }
        else if (kind == Remove || kind == RemoveSwap || kind == Resize) arg_i = std::move(av[base]);
    }
    const Loc il = arg_i ? arg_i->loc : l, vl = arg_v ? arg_v->loc : l;
    switch (kind) {
    case Push:
        out.push_back(tc::let(tc::temp_name("v", K), elemt(), std::move(arg_v), false, vl));
        out.push_back(tc::let(tc::temp_name("n", K), i64t(), lenR(l), false, l));
        store(id("n", l), id("v", vl), l);
        stmt(tc::assign(lenW(l), bin(BinExpr::Op::Add, id("n", l), num(1, l), l), l, false), l);
        break;
    case Clear:
        stmt(tc::assign(lenW(l), num(0, l), l, false), l);
        break;
    case RemoveSwap:
    case Remove: {
        out.push_back(tc::let(tc::temp_name("x", K), nullptr, std::move(arg_i), false, il));
        out.push_back(tc::let(tc::temp_name("n", K), i64t(), lenR(l), false, l));
        stmt(tc::index(L(), id("x", il), il), il);   // the checked read traps when i >= len
        out.push_back(tc::let(tc::temp_name("i", K), i64t(), tc::cast(id("x", il), i64t(), il), false, il));
        if (kind == RemoveSwap) {
            store(id("i", l), tc::index(itemsOf(l), bin(BinExpr::Op::Sub, id("n", l), num(1, l), l), l), l);
        } else {
            out.push_back(tc::let(tc::temp_name("j", K), i64t(), id("i", l), true, l));
            Block body;
            body.stmts.push_back(tc::expr_stmt(tc::assign(
                tc::index(itemsOf(l), id("j", l), l),
                tc::index(itemsOf(l), bin(BinExpr::Op::Add, id("j", l), num(1, l), l), l), l, true), l));
            body.stmts.push_back(tc::expr_stmt(tc::assign(id("j", l), num(1, l), l, false, BinExpr::Op::Add), l));
            out.push_back(tc::while_stmt(
                bin(BinExpr::Op::Lt, bin(BinExpr::Op::Add, id("j", l), num(1, l), l), id("n", l), l),
                std::move(body), l));
        }
        stmt(tc::assign(lenW(l), bin(BinExpr::Op::Sub, id("n", l), num(1, l), l), l, false), l);
        break;
    }
    case Resize: {   // `if (i != 0) { items[i - 1]; } else { items[x]; }` traps when i is negative or above the capacity (items is only indexed: a list in a GC box has no views); the places from the old length up are zeroed
        out.push_back(tc::let(tc::temp_name("x", K), nullptr, std::move(arg_i), false, il));
        out.push_back(tc::let(tc::temp_name("i", K), i64t(), tc::cast(id("x", il), i64t(), il), false, il));
        {
            auto guard = std::make_unique<IfStmt>();   // two statements, not `c ? a : b`: an element may be a struct, and the x86 tree-walker has no struct ternary
            guard->loc = il;
            guard->cond = bin(BinExpr::Op::Neq, id("i", il), num(0, il), il);
            guard->then_b.stmts.push_back(tc::expr_stmt(tc::index(itemsOf(il), bin(BinExpr::Op::Sub, id("i", il), num(1, il), il), il), il));
            // (the count itself, which is 0 here, is the index of this arm: an index must be a whole number, so `resize(pool, 2.5)` is
            // refused like `remove(pool, 2.5)` and is never cut to 2 by the cast above)
            guard->has_else = true;
            guard->else_b.stmts.push_back(tc::expr_stmt(tc::index(itemsOf(il), id("x", il), il), il));
            out.push_back(std::move(guard));
        }
        out.push_back(tc::let(tc::temp_name("z", K), elemt(), nullptr, false, l));   // no initializer: every back end zero-fills it
        out.push_back(tc::let(tc::temp_name("j", K), i64t(), lenR(l), true, l));
        Block body;
        body.stmts.push_back(tc::expr_stmt(tc::assign(tc::index(itemsOf(l), id("j", l), l), id("z", l), l, true), l));
        body.stmts.push_back(tc::expr_stmt(tc::assign(id("j", l), num(1, l), l, false, BinExpr::Op::Add), l));
        out.push_back(tc::while_stmt(bin(BinExpr::Op::Lt, id("j", l), id("i", l), l), std::move(body), l));
        stmt(tc::assign(lenW(l), id("i", l), l, false), l);
        break;
    }
    case Insert: {
        out.push_back(tc::let(tc::temp_name("x", K), nullptr, std::move(arg_i), false, il));
        out.push_back(tc::let(tc::temp_name("v", K), elemt(), std::move(arg_v), false, vl));
        out.push_back(tc::let(tc::temp_name("n", K), i64t(), lenR(l), false, l));
        stmt(tc::index(itemsOf(l), id("n", l), l), l);   // traps when the list is full (len >= N)
        {
            auto vw = std::make_unique<ViewExpr>();   // items[..n + 1][x]: traps when i > len
            vw->loc = il;
            vw->base = itemsOf(il);
            vw->hi = bin(BinExpr::Op::Add, id("n", il), num(1, il), il);
            stmt(tc::index(std::move(vw), id("x", il), il), il);
        }
        out.push_back(tc::let(tc::temp_name("i", K), i64t(), tc::cast(id("x", il), i64t(), il), false, il));
        out.push_back(tc::let(tc::temp_name("j", K), i64t(), id("n", l), true, l));
        Block body;
        body.stmts.push_back(tc::expr_stmt(tc::assign(
            tc::index(itemsOf(l), id("j", l), l),
            tc::index(itemsOf(l), bin(BinExpr::Op::Sub, id("j", l), num(1, l), l), l), l, true), l));
        body.stmts.push_back(tc::expr_stmt(tc::assign(id("j", l), num(1, l), l, false, BinExpr::Op::Sub), l));
        out.push_back(tc::while_stmt(bin(BinExpr::Op::Gt, id("j", l), id("i", l), l), std::move(body), l));
        store(id("i", l), id("v", vl), l);
        stmt(tc::assign(lenW(l), bin(BinExpr::Op::Add, id("n", l), num(1, l), l), l, false), l);
        break;
    }
    }
    b.stmts[si] = std::move(bs);
}


// ---- GA-LANG-14 phase 2: growable lists T[..] (docs/planning/plan_TYPED_CONTAINERS.md 4.2) ----
// A list is the synthesized struct `T[..]` = { s: Core[1] } with Core = { v: T[] }. `xs.s[0].v` is the slice every back end
// already has; `xs.s[..]` (one Core) is the ADDRESS OF THE PLACE the natives of list_store.cpp take.

const Type* Checker::tc_glist_core(const Type* lt) const {
    if (tc_is_listref(lt)) return lt->elem.get();
    if (!tc_is_glist(lt)) return nullptr;
    auto sf = structs->at(lt->struct_name).fields.find("s");
    if (sf == structs->at(lt->struct_name).fields.end() || !sf->second.ty) return nullptr;
    return sf->second.ty->elem.get();
}
const Type* Checker::tc_glist_elem(const Type* lt) const {
    const Type* core = tc_glist_core(lt);
    if (!core || !structs->count(core->struct_name)) return nullptr;
    auto vf = structs->at(core->struct_name).fields.find("v");
    if (vf == structs->at(core->struct_name).fields.end() || !vf->second.ty) return nullptr;
    return vf->second.ty->elem.get();
}

// A checked list path -> the typed slice `base.s[0].v`.
ExprPtr Checker::tc_glist_core_view(ExprPtr checked_base, const Type* lt, Loc l) {
    if (tc_is_listref(lt)) {   // a reference: l[0].v
        const Type* core = lt->elem.get();
        auto n2 = tc::index(std::move(checked_base), tc::int_lit(0, l), l);
        n2->ty = core;
        static_cast<IndexExpr&>(*n2).index->ty = intern(type_i64());
        static_cast<IndexExpr&>(*n2).tc_list = true;
        auto n3 = tc::internal_field(std::move(n2), "v", l);
        n3->ty = structs->at(core->struct_name).fields.at("v").ty;
        return n3;
    }
    const StructLayout& ll = structs->at(lt->struct_name);
    const Type* core = ll.fields.at("s").ty->elem.get();
    auto s_ty = ll.fields.at("s").ty;
    auto n1 = tc::internal_field(std::move(checked_base), "s", l);
    n1->ty = s_ty;
    auto n2 = tc::index(std::move(n1), tc::int_lit(0, l), l);
    n2->ty = core;
    static_cast<IndexExpr&>(*n2).index->ty = intern(type_i64());
    static_cast<IndexExpr&>(*n2).index_is_const = true;
    static_cast<IndexExpr&>(*n2).index_const_value = 0;
    auto n3 = tc::internal_field(std::move(n2), "v", l);
    n3->ty = structs->at(core->struct_name).fields.at("v").ty;
    return n3;
}

// A checked list path -> `base.s[..]`: the one-element view of its Core, the address of the place.
ExprPtr Checker::tc_glist_place(ExprPtr checked_base, const Type* lt, Loc l) {
    if (tc_is_listref(lt)) return checked_base;   // a reference already is the place (marked list_ref: the type is the reference's)
    const StructLayout& ll = structs->at(lt->struct_name);
    const Type* core = ll.fields.at("s").ty->elem.get();
    auto n1 = tc::internal_field(std::move(checked_base), "s", l);
    n1->ty = ll.fields.at("s").ty;
    auto vw = tc::view(std::move(n1), l);
    Type rt = make_slice(std::make_shared<Type>(*core));
    rt.list_ref = true;   // what a parameter `l: T[..]` has, so the callee's parameter type matches
    vw->ty = intern(rt);
    return vw;
}

// Does evaluating this (checked) expression run script code, which could grow a list?
bool Checker::tc_may_run_code(const Expr& e) const {
    bool found = false;
    AstVisitor av;
    av.ef = [&](const Expr& x) {
        if (auto* c = ast_as<const CallExpr*>(&x)) {
            if (c->tc_lowered) return;
            // a native runs no script code, except the four that hand the turn to a coroutine or a worker
            if (!c->is_native || c->name == "coroutine_start" || c->name == "coroutine_next" || c->name == "thread_spawn" ||
                c->name == "thread_join") found = true;
        }
    };
    av.expr(e);
    return found;
}

// What one call in a checked expression of `f` can run. Another module is left out: a .em module has no lists, and is never handed one.
void Checker::tc_add_call(const CallExpr& c, const FuncDecl* f, TcCalls& out) const {
    if (c.tc_lowered) return;
    if (c.is_native) {   // a native runs no script code, except the four that hand the turn to a coroutine or a worker
        if (c.name == "coroutine_start" || c.name == "coroutine_next" || c.name == "thread_spawn" || c.name == "thread_join") out.any_handle = true;
    } else if (c.is_lambda_call || c.is_indirect || c.indirect_target || c.lambda_target) {
        const auto* id = ast_as<const Ident*>(c.indirect_target ? c.indirect_target.get() : c.lambda_target.get());
        out.handles.push_back({c.args.size() + (c.receiver ? 1 : 0), id ? id->name : std::string()});   // (a function that takes a list has no handle)
    } else if (c.module_alias.empty() && c.script_slot >= 0) {
        TcCalls::Script s{c.script_slot, {}};
        for (size_t i = 0; i < c.args.size(); ++i) {
            if (!c.args[i] || !tc_is_listref(c.args[i]->ty)) continue;
            std::vector<TcListKey> keys;
            tc_list_keys(*c.args[i], f, true, keys);
            for (auto& k : keys) s.lists.push_back({i, std::move(k.root)});
        }
        out.scripts.push_back(std::move(s));
    }
}

// The lists and maps on the way of a checked path of `f`, from its end to its root (only the last one with `innermost`).
void Checker::tc_list_keys(const Expr& path, const FuncDecl* f, bool innermost, std::vector<TcListKey>& out) const {
    std::vector<std::string> cores, roots;
    const Expr* x = &path;
    bool plain = true;   // no view and no reference on the way
    for (;;) {
        const auto* fl = ast_as<const FieldExpr*>(x);
        const auto* v = ast_as<const ViewExpr*>(x);
        if (x->ty && tc_is_list(x->ty)) {
            if (const Type* core = tc_glist_core(x->ty); core && (cores.empty() || !innermost)) cores.push_back(core->struct_name);
        } else if (x->ty && (x->ty->is_gc_ref || (x->ty->is_slice && !v && !(fl && fl->tc_internal)))) plain = false;
        const Expr* next = nullptr;
        if (fl) next = fl->base.get();
        else if (v) next = v->base.get();
        else if (auto* ix = ast_as<const IndexExpr*>(x)) next = ix->base.get();
        else if (auto* c = ast_as<const CallExpr*>(x)) next = c->tc_lowered.get();
        if (!next) break;
        x = next;
    }
    if (!plain) roots.push_back("~");
    else if (const auto* id = ast_as<const Ident*>(x)) {
        if (!tc_is_listref(id->ty)) {   // (only a global holds a list by value)
            std::string key = global_key_in(id->name, f ? f->ns : current_ns);
            if (!key.empty()) roots.push_back(std::move(key));
        } else if (f) {   // a parameter, or a local list, which is a hidden global of its own (two blocks may use one name)
            for (const TcLocalList& ll : tc_local_lists) if (ll.func == f && ll.name == id->name) roots.push_back(global_key_in(ll.hidden, f->ns));
            for (size_t i = 0; i < f->params.size(); ++i) if (f->params[i].name == id->name) roots.push_back("#" + std::to_string(i));
        }
    }
    if (roots.empty()) roots.push_back("*");
    for (const auto& c : cores) for (const auto& r : roots) out.push_back({c, r});
}

void Checker::tc_note_moving_index(const Expr& base, const Expr& index) {
    if (!current_func || !tc_list_storage(base) || !tc_may_run_code(index)) return;
    TcMovingIndex m;
    m.loc = index.loc;
    m.slot = current_func->slot;
    AstVisitor av;
    av.ef = [&](const Expr& x) { if (auto* c = ast_as<const CallExpr*>(&x)) tc_add_call(*c, current_func, m.calls); };
    av.expr(index);
    tc_list_keys(base, current_func, false, m.lists);
    tc_moving_indexes.push_back(std::move(m));
}

// Refuses every noted index whose call can move the elements of the list or map it looks into: by push, insert, reserve, resize, a copy or a new key
// (the block moves), or by taking a key out of a map (the values behind it move up). All functions are checked now, so the list each of these works on
// is known: a call that fills another list, or a bounded one, is none of our business.
void Checker::tc_check_moving_elements() {
    if (tc_moving_indexes.empty() || !prog) return;
    const size_t nf = prog->funcs.size();
    std::unordered_map<int, size_t> by_slot;
    for (size_t i = 0; i < nf; ++i) if (prog->funcs[i].slot >= 0) by_slot[prog->funcs[i].slot] = i;
    bool host_handle = false;
    if (natives) for (const auto& kv : *natives) host_handle = host_handle || kv.second.ret.is_fn_handle || kv.second.ret.is_lambda;
    std::vector<uint8_t> taken(nf, host_handle ? 1 : 0);   // a handle of it can exist (one that the host gives can be of any function)
    std::vector<TcCalls> calls(nf);
    struct Move { TcListKey list; bool out; };             // out: by taking a key out of a map
    std::vector<std::vector<Move>> moves(nf);              // the lists whose elements a function moves itself
    const auto slot_of = [](const Expr* x) {   // `&f` or `fn[](...) {...}`
        if (auto* fh = ast_as<const FnHandleExpr*>(x)) return fh->is_cross_module ? -1 : fh->slot;
        auto* lam = ast_as<const LambdaExpr*>(x);
        return lam ? lam->slot : -1;
    };
    const auto look = [&](const Expr& x) { if (const auto it = by_slot.find(slot_of(&x)); it != by_slot.end()) taken[it->second] = 1; };
    std::unordered_map<int, std::vector<size_t>> indexes_in;   // by the slot of the function
    for (size_t m = 0; m < tc_moving_indexes.size(); ++m) indexes_in[tc_moving_indexes[m].slot].push_back(m);
    for (size_t i = 0; i < nf; ++i) {
        // what the local handles can be: `let h = &f;`. -1 among them: something that is not plain to see.
        std::unordered_map<std::string, std::vector<int>> held;
        std::unordered_set<std::string> declared;
        const auto holds = [&](const std::string& name, const Expr* value) { held[name].push_back(value ? slot_of(value) : -1); };
        for (const auto& p : prog->funcs[i].params) holds(p.name, nullptr);
        AstVisitor av;
        av.sf = [&](const Stmt& st) {
            if (auto* ls = ast_as<const LetStmt*>(&st)) { holds(ls->name, ls->init.get()); declared.insert(ls->name); }
            else if (auto* fe = ast_as<const ForEachStmt*>(&st)) { holds(fe->var, nullptr); holds(fe->var2, nullptr); }
            else if (auto* ms = ast_as<const MatchStmt*>(&st)) { for (const auto& arm : ms->arms) for (const auto& fd : arm.struct_pat.fields) holds(fd.name, nullptr); }
            else if (auto* tr = ast_as<const TryCatchStmt*>(&st)) { for (const auto& cc : tr->catches) holds(cc.name, nullptr); }
        };
        av.ef = [&](const Expr& x) {
            look(x);
            if (auto* a = ast_as<const AssignExpr*>(&x)) {
                if (auto* id = ast_as<const Ident*>(a->target.get())) holds(id->name, a->value.get());
            } else if (auto* lam = ast_as<const LambdaExpr*>(&x)) {
                for (const auto& name : lam->ref_capture_names) holds(name, nullptr);   // it can be set in there
                for (size_t k = 0; k < lam->captures.size() && k < lam->capture_by_ref.size(); ++k) if (lam->capture_by_ref[k]) holds(lam->captures[k], nullptr);
            }
            auto* c = ast_as<const CallExpr*>(&x);
            if (!c) return;
            tc_add_call(*c, &prog->funcs[i], calls[i]);
            static const std::unordered_set<std::string> moving = {
                "__ember_list_push", "__ember_list_insert", "__ember_list_reserve", "__ember_list_set_len", "__ember_map_put", "__ember_map_put_text",
                "__ember_map_set_text", "__ember_map_remove", "__ember_map_remove_text"};
            if (!c->is_native || c->args.empty() || !moving.count(c->name)) return;
            if (c->name == "__ember_list_set_len" && c->args.size() == 2)
                if (auto* n = ast_as<const IntLit*>(c->args[1].get()); n && n->v == 0) return;   // clear
            std::vector<TcListKey> keys;
            tc_list_keys(*c->args[0], &prog->funcs[i], true, keys);
            for (auto& k : keys) moves[i].push_back({std::move(k), c->name.rfind("__ember_map_remove", 0) == 0});
        };
        av.block(prog->funcs[i].body);
        const auto resolve = [&](TcCalls& c) {
            std::vector<TcCalls::Handle> open;
            for (auto& h : c.handles) {
                const auto it = held.find(h.local);
                if (it == held.end() || !declared.count(h.local) || !global_key_in(h.local, prog->funcs[i].ns).empty() ||
                    std::count(it->second.begin(), it->second.end(), -1)) open.push_back(std::move(h));
                else for (int slot : it->second) c.scripts.push_back({slot, {}});
            }
            c.handles = std::move(open);
        };
        resolve(calls[i]);
        if (const auto it = indexes_in.find(prog->funcs[i].slot); it != indexes_in.end()) for (size_t m : it->second) resolve(tc_moving_indexes[m].calls);
    }
    for (const auto& g : prog->globals) if (g.init) { AstVisitor av; av.ef = look; av.expr(*g.init); }   // `global step: fn(i64) -> i64 = &slow;`
    std::vector<size_t> by_any;                            // what a call can run that does not name its function
    std::map<size_t, std::vector<size_t>> by_args;
    for (size_t i = 0; i < nf; ++i) {
        const FuncDecl& f = prog->funcs[i];
        if (!taken[i]) continue;
        by_any.push_back(i);
        by_args[f.params.size() - (f.env_param_prepended && !f.params.empty() ? 1 : 0)].push_back(i);
    }
    // A program built to keep us busy ends the search here; what was not looked at counts as "may move".
    constexpr size_t most_steps = 20'000'000;
    size_t steps = 0;
    // Where the list behind a parameter can live: backwards through the calls that hand it over, and only for the functions that are asked about.
    using Param = std::pair<size_t, size_t>;
    const auto param_of = [](const std::string& root) { return size_t(std::strtoul(root.c_str() + 1, nullptr, 10)); };
    std::map<Param, std::set<std::string>> handed, known_lives;
    std::map<Param, std::vector<Param>> handed_by;
    for (size_t i = 0; i < nf; ++i) for (const auto& s : calls[i].scripts) for (const auto& l : s.lists) {
        const auto it = by_slot.find(s.slot);
        if (it == by_slot.end()) continue;
        if (l.second[0] == '#') handed_by[{it->second, l.first}].push_back({i, param_of(l.second)});
        else handed[{it->second, l.first}].insert(l.second);
    }
    const auto lives = [&](size_t f, size_t param) -> const std::set<std::string>& {
        const auto [known, fresh] = known_lives.emplace(Param{f, param}, std::set<std::string>());
        if (!fresh) return known->second;
        std::set<Param> met{{f, param}};
        std::vector<Param> todo{{f, param}};
        while (!todo.empty()) {
            const Param at = todo.back(); todo.pop_back();
            if (const auto it = handed.find(at); it != handed.end()) for (const auto& root : it->second) { steps += 16; known->second.insert(root); }
            if (const auto it = handed_by.find(at); it != handed_by.end())
                for (const Param& from : it->second) { steps += 16; if (met.insert(from).second) todo.push_back(from); }
            if (steps > most_steps) { known->second = {"*"}; break; }
        }
        return known->second;
    };
    // A list that is a variable by itself is never behind a view (the lists in its elements can be).
    const auto by_itself = [&](const std::string& root) {
        const auto it = globals.find(root);
        return it != globals.end() && tc_is_list(it->second.ty) && !tc_holds_list(tc_glist_elem(it->second.ty));
    };
    // Which lists are looked into, and by which of the noted indexes. `as`: the parameters of the function around the index that are this list (bit 63:
    // every one from there on).
    const auto bit = [](size_t param) { return uint64_t(1) << std::min<size_t>(param, 63); };
    struct Look { size_t index; uint64_t as; };
    std::map<std::pair<std::string, std::string>, std::vector<Look>> by_list;
    for (size_t m = 0; m < tc_moving_indexes.size(); ++m) {
        const TcMovingIndex& mi = tc_moving_indexes[m];
        const auto home = by_slot.find(mi.slot);
        if (home == by_slot.end()) continue;
        const auto stands_for = [&](const std::string& root) {
            uint64_t as = 0;
            for (const auto& s : mi.calls.scripts) for (const auto& l : s.lists) {   // (only a parameter that is handed on matters)
                steps += 4;
                if (l.second[0] != '#' || (as & bit(param_of(l.second)))) continue;
                const auto& at = lives(home->second, param_of(l.second));
                bool can_be = at.count(root) || at.count("*") || (root == "*" && !at.empty()) || (at.count("~") && !by_itself(root));
                if (root == "~" && !can_be) for (const auto& r : at) { steps += 4; can_be = can_be || !by_itself(r); }
                if (can_be) as |= bit(param_of(l.second));
            }
            return as;
        };
        for (const auto& k : mi.lists) {
            if (k.root[0] != '#') { by_list[{k.core, k.root}].push_back({m, stands_for(k.root)}); continue; }
            for (const auto& r : lives(home->second, param_of(k.root))) {   // (a function that nobody calls looks into nothing)
                steps += 16;
                if (steps > most_steps) { by_list[{k.core, "*"}].push_back({m, 0}); break; }
                by_list[{k.core, r}].push_back({m, stands_for(r)});
            }
        }
    }
    std::set<std::pair<std::string, std::string>> moved;   // what anybody moves at all: most lists that are looked into need no search
    for (const auto& of : moves) for (const auto& mv : of) moved.insert({mv.list.core, mv.list.root[0] == '#' ? "*" : mv.list.root});
    // For each list: from the calls of its indexes through everything they can run. A state is a function and those of its parameters that are this list.
    using State = std::pair<size_t, uint64_t>;
    enum : uint8_t { Harmless, Grows, Removes };
    std::vector<uint8_t> found(tc_moving_indexes.size(), Harmless);
    std::vector<uint8_t> seen(nf, 0);                      // states without such a parameter (most of them); the others:
    std::set<State> seen_as;
    std::vector<State> todo, trail;
    size_t n_found = 0;
    for (const auto& list : by_list) {
        const std::string &core = list.first.first, &where = list.first.second;
        const bool inside = where == "~" || !by_itself(where);   // a view can show it
        if (where != "*" && where != "~" && !moved.count(list.first) && !moved.count({core, "*"}) && !(inside && moved.count({core, "~"}))) continue;
        const auto is_it = [&](const std::string& root, uint64_t as) {
            if (root[0] == '#') return where == "*" || (as & bit(param_of(root))) != 0;
            return root == where || root == "*" || where == "*" || (root == "~" && inside) || (where == "~" && !by_itself(root));
        };
        const auto add = [&](size_t f, uint64_t as) {
            steps += as ? 16 : 1;
            if (as ? !seen_as.insert({f, as}).second : seen[f] != 0) return;
            if (!as) seen[f] = 1;
            todo.push_back({f, as});
            trail.push_back({f, as});
        };
        const auto run = [&](const TcCalls& c, uint64_t as) {
            for (const auto& s : c.scripts) {
                const auto it = by_slot.find(s.slot);
                if (it == by_slot.end()) continue;
                uint64_t to = 0;
                for (const auto& l : s.lists) if (is_it(l.second, as)) to |= bit(l.first);
                add(it->second, to);
            }
            for (const auto& h : c.handles) if (const auto it = by_args.find(h.args); it != by_args.end()) for (size_t f : it->second) add(f, 0);
            if (c.any_handle) for (size_t f : by_any) add(f, 0);
        };
        for (const Look& look_at : list.second) {
            if (found[look_at.index] || n_found >= 100) continue;   // (a hundred messages are enough to read)
            const size_t before = trail.size();
            uint8_t what = Harmless;
            todo.clear();
            run(tc_moving_indexes[look_at.index].calls, look_at.as);
            while (!todo.empty() && !what) {
                const State st = todo.back(); todo.pop_back();
                for (const auto& mv : moves[st.first]) if (!what && mv.list.core == core && is_it(mv.list.root, st.second)) what = mv.out ? Removes : Grows;
                if (steps > most_steps) what = Grows;
                if (!what) run(calls[st.first], st.second);
            }
            if (!what) continue;                                    // what was seen is harmless for the next index of this list as well
            found[look_at.index] = what; ++n_found;
            for (size_t i = before; i < trail.size(); ++i) { if (trail[i].second) seen_as.erase(trail[i]); else seen[trail[i].first] = 0; }
            trail.resize(before);
        }
        for (const State& st : trail) seen[st.first] = 0;
        trail.clear(); seen_as.clear();
    }
    std::set<std::pair<uint32_t, uint32_t>> said;                   // (an expression may have been checked twice)
    for (size_t m = 0; m < found.size(); ++m) {
        const Loc l = tc_moving_indexes[m].loc;
        if (found[m] && said.insert({l.line, l.col}).second)
            sema_err(std::string("this index calls a function that can ") +
                     (found[m] == Removes ? "take a key out of a map, and the value" : "make a list longer, and the list element") +
                     " it looks into may move while it runs: compute it into a local first (`let i = f(); es[0].pool[i]`)", l.line, l.col);
    }
}

// Does a value of this type contain a growable list (a struct with a list field, an array of those)?
bool Checker::tc_holds_list(const Type* t, int depth) {
    if (!t || depth > 32 || !structs) return false;
    if (t->is_slice || t->is_gc_ref || t->is_lambda || t->is_fn_handle) return false;
    if (t->array_len > 0) return tc_holds_list(t->elem.get(), depth + 1);
    if (t->struct_name.empty() || t->prim != Prim::Void) return false;
    if (tc::is_growable(t)) return true;
    auto m = tc_holds_cache.find(t->struct_name);
    if (m != tc_holds_cache.end()) return m->second;
    tc_holds_cache[t->struct_name] = false;
    auto it = structs->find(t->struct_name);
    bool r = false;
    if (it != structs->end())
        for (const auto& kv : it->second.fields)
            if (tc_holds_list(kv.second.ty, depth + 1)) { r = true; break; }
    tc_holds_cache[t->struct_name] = r;
    return r;
}

// A struct that holds a list is only ever a global (or an element or field of one): a list is never copied along with a struct.
void Checker::tc_reject_list_holder(const Type* t, const std::string& what, const Loc& loc) {
    if (!t || !tc_holds_list(t)) return;
    std::string sname = t->to_string();
    if (tc::is_growable(t)) {
        const std::string w = tc::is_map(t) ? "map" : "list";
        sema_err(what + " would be a second name for a " + w + ": a " + w + " is a place of the program, never a value. Write the type to "
            "make a copy of the elements (`let c: " + sname + " = other;`), or pass the " + w + " itself to a function (`fn f(l: " + sname + ")`)",
            loc.line, loc.col);
        return;
    }
    sema_err(what + " has type " + sname + ", which holds a list or map: a list is never copied along with a struct, so such a "
        "struct can only be a global; copy the fields you need", loc.line, loc.col);
}

// A struct without fields (or an array of those): a value of it takes no bytes, and the store keeps no place for such a list.
bool Checker::tc_empty_value(const Type& t) const {
    const Type* e = &t;
    while (e->array_len > 0 && e->elem) e = e->elem.get();
    if (e->struct_name.empty() || e->prim != Prim::Void || e->is_slice || e->is_gc_ref || !structs) return false;
    auto it = structs->find(e->struct_name);
    return it != structs->end() && it->second.size == 0;
}

// Once per spelled list type: the natives must be there, and the element must be plain data.
void Checker::tc_validate_glists() {
    if (!prog || !structs) return;
    for (auto& sd : prog->structs) {
        if (!sd.synthesized || !tc::is_growable_name(sd.name)) continue;
        if (tc::is_map_name(sd.name)) {   // GA-LANG-14 phase 3
            if (!natives || !natives->count("__ember_map_put")) {
                sema_err("maps are not available here (this host does not offer them)", sd.loc.line, sd.loc.col);
                continue;
            }
            auto mcore = std::find_if(prog->structs.begin(), prog->structs.end(),
                                      [&](const StructDecl& o) { return o.name == sd.name + "$c"; });
            if (mcore == prog->structs.end() || (mcore->fields.size() != 2 && mcore->fields.size() != 3) || !mcore->fields[0].ty || !mcore->fields[0].ty->elem ||
                !mcore->fields[1].ty || !mcore->fields[1].ty->elem) continue;
            const Type& key = *mcore->fields[0].ty->elem;
            const Type& val = *mcore->fields[1].ty->elem;
            if (mcore->fields.size() == 3 && tc_is_textkey(&key) && (!natives->count("__ember_map_put_text") || !natives->count("__ember_text_eq"))) {
                sema_err("maps with text keys are not available here (this host does not offer them)", sd.loc.line, sd.loc.col);
                continue;
            }
            if (tc_is_textval(&val) && (!natives->count("__ember_map_set_text") || !natives->count("__ember_map_found"))) {
                sema_err("maps with text values are not available here (this host does not offer them)", sd.loc.line, sd.loc.col);
                continue;
            }
            if (!structs->count(sd.name)) {
                sema_err("map " + sd.name + " is too large or contains itself", sd.loc.line, sd.loc.col);
                continue;
            }
            const bool key_ok = tc_is_textkey(&key) || (!key.is_slice && !key.is_gc_ref && key.array_len == 0 && key.struct_name.empty() &&
                                (key.is_int() || key.is_bool() || (!key.enum_name.empty() && key.struct_name.empty())));
            if (!key_ok) {
                if (key.is_slice && key.elem && key.elem->prim == Prim::U8 && key.elem->array_len == 0 && key.elem->struct_name.empty())
                    sema_err("a map key cannot be u8[]: write map[string]V, the map keeps its own copy of the text", sd.loc.line, sd.loc.col);
                else
                    sema_err("a map key must be an integer, bool, enum or string (got " + key.to_string() + ")", sd.loc.line, sd.loc.col);
                continue;
            }
            if (tc_is_textval(&val)) continue;   // a text: the map keeps its own copy of the letters
            if (tc::is_growable(&val) || (val.array_len > 0 && tc_holds_list(&val))) {
                sema_err("a map cannot hold lists or maps: use bounded lists as values, `map[u32]Part[..8]`, or keep the lists in a global array",
                    sd.loc.line, sd.loc.col);
                continue;
            }
            std::unordered_set<std::string> visiting;
            if (!tc_plain_data(val, visiting))
                sema_err("a map cannot hold " + val.to_string() + ": values are numbers, bool, enums, and structs, arrays or bounded lists "
                    "of those" + (val.is_slice && val.elem && val.elem->prim == Prim::U8 && val.elem->array_len == 0 && val.elem->struct_name.empty()
                                      ? ", or a text: write map[K]string, the map keeps its own copy of the text" : ""), sd.loc.line, sd.loc.col);
            else if (tc_empty_value(val))
                sema_err("a map cannot hold " + val.to_string() + ": a value of it takes no room (it has no data fields); give it a field",
                    sd.loc.line, sd.loc.col);
            continue;
        }
        if (!natives || !natives->count("__ember_list_push")) {
            sema_err("growable lists are not available here (this host does not offer them)", sd.loc.line, sd.loc.col);
            continue;
        }
        auto core = std::find_if(prog->structs.begin(), prog->structs.end(),
                                 [&](const StructDecl& o) { return o.name == sd.name + "$c"; });
        if (core == prog->structs.end() || core->fields.empty() || !core->fields[0].ty || !core->fields[0].ty->elem) continue;
        const Type& elem = *core->fields[0].ty->elem;
        if (!structs->count(sd.name)) {
            sema_err("list " + sd.name + " is too large or contains itself", sd.loc.line, sd.loc.col);
            continue;
        }
        if (tc::is_growable(&elem) || (elem.array_len > 0 && tc_holds_list(&elem))) {
            sema_err("a list cannot hold lists: use an array of lists, `Part[..][16]`, or bounded lists, `Part[..8]`",
                sd.loc.line, sd.loc.col);
            continue;
        }
        std::unordered_set<std::string> visiting;
        if (!tc_plain_data(elem, visiting))
            sema_err("a list cannot hold " + elem.to_string() + ": elements are numbers, bool, enums, and structs, arrays "
                "or bounded lists of those", sd.loc.line, sd.loc.col);
        else if (tc_empty_value(elem))
            sema_err("a list cannot hold " + elem.to_string() + ": a value of it takes no room (it has no data fields); give it a field",
                sd.loc.line, sd.loc.col);
    }
}

// push / insert / remove / remove_swap / clear / reserve on a list, as a statement. `a1` is the list path.
bool Checker::tc_glist_rewrite_call(Block& b, size_t si, ExprStmt& es, CallExpr& c, ExprPtr& a1, const Type* lt) {
    enum Kind { Push, Insert, Remove, RemoveSwap, Clear, Reserve, Resize } kind;
    size_t want;
    const char* usage;
    if (c.name == "push") { kind = Push; want = 1; usage = "push expects (list, value)"; }
    else if (c.name == "insert") { kind = Insert; want = 2; usage = "insert expects (list, index, value)"; }
    else if (c.name == "remove") { kind = Remove; want = 1; usage = tc_is_map(lt) ? "remove expects (map, key)" : "remove expects (list, index)"; }
    else if (c.name == "remove_swap") { kind = RemoveSwap; want = 1; usage = "remove_swap expects (list, index)"; }
    else if (c.name == "clear") { kind = Clear; want = 0; usage = tc_is_map(lt) ? "clear expects (map)" : "clear expects (list)"; }
    else if (c.name == "reserve") { kind = Reserve; want = 1; usage = tc_is_map(lt) ? "reserve expects (map, count)" : "reserve expects (list, count)"; }
    else if (c.name == "resize") { kind = Resize; want = 1; usage = "resize expects (list, count)"; }
    else return false;
    const Type* elem = tc_glist_elem(lt);
    if (!elem) return false;
    const bool ismap = tc_is_map(lt);
    const size_t argbase = c.receiver ? 0 : 1;
    const size_t have = c.args.size() - argbase;
    const Loc l = c.loc;
    auto bs = std::make_unique<BlockStmt>();
    bs->loc = es.loc; bs->tc_scope = true;
    if (ismap && (kind == Push || kind == Insert || kind == RemoveSwap || kind == Resize)) {
        sema_err(kind == Resize ? "a map has no resize: it grows with `" + expr_chain_text(*a1) + "[k] = v;` and shrinks with remove(" + expr_chain_text(*a1) + ", k)" :
                 kind == Push ? "a map has no push: write `" + expr_chain_text(*a1) + "[k] = v;` (it adds the key when it is new)" :
                 kind == Insert ? "a map has no insert: write `" + expr_chain_text(*a1) + "[k] = v;`; a map keeps the order its keys were first put in" :
                 "a map has no remove_swap: use remove(" + expr_chain_text(*a1) + ", k), which keeps the order of the others", l.line, l.col);
        b.stmts[si] = std::move(bs);
        return true;
    }
    if (have != want) {
        sema_err(usage, l.line, l.col);
        b.stmts[si] = std::move(bs);
        return true;
    }
    const int K = tc_counter++;
    auto& out = bs->block.stmts;
    ExprPtr path = std::move(a1);
    tc_freeze_path(*path, out, tc_counter);
    auto L = [&]() { return tc::clone_pure(*path); };
    auto id = [&](const char* tag, Loc at) { return tc::ident(tc::temp_name(tag, K), at); };
    auto i64t = [&]() { return std::make_shared<Type>(type_i64()); };
    const bool isref = tc_is_listref(lt);   // a reference parameter is the one-element slice of the core itself
    auto place = [&](Loc at) {   // P.s[..]  (a reference: l)
        return isref ? L() : tc::view(tc::internal_field(L(), "s", at), at);
    };
    auto mark = [](ExprPtr e) { static_cast<IndexExpr&>(*e).tc_list = true; return e; };   // generated: not a list access again
    auto core0 = [&](Loc at) {   // P.s[0]  (a reference: l[0])
        return mark(tc::index(isref ? L() : tc::internal_field(L(), "s", at), tc::int_lit(0, at), at));
    };
    auto vslice = [&](Loc at) { return tc::internal_field(core0(at), "v", at); };                              // P.s[0].v
    auto native = [&](const char* name, ExprPtr arg, Loc at) {
        std::vector<ExprPtr> av;
        av.push_back(place(at));
        if (arg) av.push_back(std::move(arg));
        return tc::call(name, std::move(av), at);
    };
    // a statement that traps when the native refused: P.s[native(...)].v.len reads one Core, -1 is out of range
    auto checked = [&](ExprPtr call, Loc at) {
        out.push_back(tc::expr_stmt(tc::internal_field(mark(tc::index(isref ? L() : tc::internal_field(L(), "s", at), std::move(call), at)), "v", at), at));
    };
    ExprPtr arg_i, arg_v;
    {
        std::vector<ExprPtr>& av = c.args;
        if (kind == Push) arg_v = std::move(av[argbase]);
        else if (kind == Insert) { arg_i = std::move(av[argbase]); arg_v = std::move(av[argbase + 1]); }
        else if (kind == Remove || kind == RemoveSwap || kind == Reserve || kind == Resize) arg_i = std::move(av[argbase]);
    }
    const Loc il = arg_i ? arg_i->loc : l, vl = arg_v ? arg_v->loc : l;
    auto elemt = [&]() { return std::make_shared<Type>(*elem); };
    switch (kind) {
    case Push:
        out.push_back(tc::let(tc::temp_name("v", K), elemt(), std::move(arg_v), false, vl));
        out.push_back(tc::let(tc::temp_name("n", K), i64t(), native("__ember_list_push", nullptr, l), false, l));
        out.push_back(tc::expr_stmt(tc::assign(tc::index(vslice(l), id("n", l), l), id("v", vl), l, true), l));
        break;
    case Insert:
        out.push_back(tc::let(tc::temp_name("x", K), i64t(), std::move(arg_i), false, il));
        out.push_back(tc::let(tc::temp_name("v", K), elemt(), std::move(arg_v), false, vl));
        out.push_back(tc::let(tc::temp_name("n", K), i64t(), native("__ember_list_insert", id("x", il), l), false, l));
        out.push_back(tc::expr_stmt(tc::assign(tc::index(vslice(l), id("n", l), l), id("v", vl), l, true), l));
        break;
    case Remove:
    case RemoveSwap:
    case Reserve:
    case Resize:
        if (ismap && kind == Remove) {   // remove(m, k): the key typed against K; an unknown key is no error
            const Type* Kt = tc_gmap_key(lt);
            const bool textk = tc_is_textkey(Kt);
            out.push_back(tc::let(tc::temp_name("x", K), textk ? std::make_shared<Type>(make_slice(std::make_shared<Type>(make_prim(Prim::U8))))
                                                              : Kt ? std::make_shared<Type>(*Kt) : i64t(), std::move(arg_i), false, il));
            checked(native(textk ? "__ember_map_remove_text" : "__ember_map_remove", Kt ? tc_gmap_key_arg(id("x", il), Kt, il) : id("x", il), l), l);
            break;
        }
        out.push_back(tc::let(tc::temp_name("x", K), i64t(), std::move(arg_i), false, il));
        // resize is set_len: the store zeroes the new places, traps below zero, and takes the memory from the same allowance as push
        checked(native(kind == Remove ? "__ember_list_remove" : kind == RemoveSwap ? "__ember_list_remove_swap" : kind == Resize ? "__ember_list_set_len" : "__ember_list_reserve",
                       id("x", il), l), l);
        break;
    case Clear:
        checked(native("__ember_list_set_len", tc::int_lit(0, l), l), l);
        break;
    }
    b.stmts[si] = std::move(bs);
    return true;
}

// ---- GA-LANG-14 phase 3: maps map[K]V (docs/planning/plan_TYPED_CONTAINERS.md 4.2.3) ----
// A map is the synthesized struct `map[K]V` = { s: Core[1] }, Core = { k: K[]; v: V[] }: the same place as a list's, with two pairs.
const Type* Checker::tc_gmap_key(const Type* mt) const {
    const Type* core = tc_glist_core(mt);
    if (!core || !structs->count(core->struct_name)) return nullptr;
    auto kf = structs->at(core->struct_name).fields.find("k");
    if (kf == structs->at(core->struct_name).fields.end() || !kf->second.ty) return nullptr;
    return kf->second.ty->elem.get();
}
// `P.s[0].<field>` (a reference: `l[0].<field>`): unchecked, from a pure path.
static ExprPtr tc_map_core_field(const Expr& path, bool isref, const char* field, Loc l) {
    ExprPtr base = isref ? tc::clone_pure(path) : tc::internal_field(tc::clone_pure(path), "s", l);
    auto c0 = tc::index(std::move(base), tc::int_lit(0, l), l);
    static_cast<IndexExpr&>(*c0).tc_list = true;
    return tc::internal_field(std::move(c0), field, l);
}
ExprPtr Checker::tc_gmap_keys_view(const Expr& path, const Type* mt, Loc l) { return tc_map_core_field(path, tc_is_mapref(mt), "k", l); }
ExprPtr Checker::tc_gmap_values_view(const Expr& path, const Type* mt, Loc l) { return tc_map_core_field(path, tc_is_mapref(mt), "v", l); }
ExprPtr Checker::tc_gmap_letters_view(const Expr& path, const Type* mt, Loc l) { return tc_map_core_field(path, tc_is_mapref(mt), "b", l); }
ExprPtr Checker::tc_text_key_at(ExprPtr letters, std::function<ExprPtr()> entries, std::function<ExprPtr()> idx, Loc l) {
    // the entries view is built fresh for each use: a clone of it would lose the mark of a list access (`tc_list`)
    auto ent = [&]() { return tc::index(entries(), idx(), l); };   // entries[i]
    auto vw = std::make_unique<ViewExpr>();
    vw->loc = l;
    vw->base = std::move(letters);
    vw->lo = tc::field(ent(), "a", l);
    vw->hi = tc::field(ent(), "e", l);
    return vw;
}
ExprPtr Checker::tc_gmap_text_key(const Expr& path, const Type* mt, std::function<ExprPtr()> idx, Loc l) {
    return tc_text_key_at(tc_gmap_letters_view(path, mt, l), [&]() { return tc_gmap_keys_view(path, mt, l); }, std::move(idx), l);
}
// m[k] of a map with text values: `letters[ values[at(P, k)].a .. values[found(P)].e ]`. The native `at` stops on an unknown key and names the
// entry; `found` (a read of what `at` just stored) names it again for the end, so the key is worked out once. Order of evaluation of a
// view is base, lo, hi on every back end.
ExprPtr Checker::tc_map_text_read(const Expr& path, const Type* mt, const Type* K, ExprPtr key, Loc l) {
    auto vw = std::make_unique<ViewExpr>();
    vw->loc = l;
    vw->base = tc_gmap_letters_view(path, mt, l);
    vw->lo = tc::field(tc::index(tc_gmap_values_view(path, mt, l),
        tc::call(tc_is_textkey(K) ? "__ember_map_at_text" : "__ember_map_at", tc_gmap_place_args(path, mt, tc_gmap_key_arg(std::move(key), K, l), l), l), l), "a", l);
    vw->hi = tc::field(tc::index(tc_gmap_values_view(path, mt, l), tc::call("__ember_map_found", tc_gmap_place_args(path, mt, nullptr, l), l), l), "e", l);
    return vw;
}
// The text of the entry that the last find / at / put of this map named: `letters[ values[found(P)].a .. values[found(P)].e ]`.
ExprPtr Checker::tc_map_text_found(const Expr& path, const Type* mt, Loc l) {
    auto fnd = [&]() { return tc::call("__ember_map_found", tc_gmap_place_args(path, mt, nullptr, l), l); };
    auto vw = std::make_unique<ViewExpr>();
    vw->loc = l;
    vw->base = tc_gmap_letters_view(path, mt, l);
    vw->lo = tc::field(tc::index(tc_gmap_values_view(path, mt, l), fnd(), l), "a", l);
    vw->hi = tc::field(tc::index(tc_gmap_values_view(path, mt, l), fnd(), l), "e", l);
    return vw;
}
// The key of a map against its key type. A text key is a u8[]: a literal, a view of a bounded list, a parameter, the key of another map.
bool Checker::tc_check_map_key(ExprPtr& key, const Type* K) {
    if (!K) return true;
    if (tc_is_textkey(K)) {
        const Type* u8s = intern(make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
        if (auto* sl = ast_as<const StringLit*>(key.get()); sl && sl->s.size() > 255) {
            sema_err("a key of a map can have 255 bytes, this literal has " + std::to_string(sl->s.size()), key->loc.line, key->loc.col);
            return false;
        }
        const Type* kt = check_value(key, u8s);
        if (!kt || is_err_ty(kt)) return false;
        if (!(kt->is_slice && !kt->list_ref && kt->elem && kt->elem->prim == Prim::U8 && kt->elem->struct_name.empty() && kt->elem->array_len == 0 && !kt->elem->is_slice)) {
            const bool handle = kt->to_string() == "string";   // a `string` local, a `+` of strings, an f-string: all of them are handles
            sema_err("the key of this map is a text (u8[]), got " + kt->to_string() +
                (handle ? ": a string handle is not a key; the keys are texts, write the key as a literal or take it from a u8[]" : ""),
                key->loc.line, key->loc.col);
            return false;
        }
        return true;
    }
    const Type* kt = check_value(key, K);
    if (kt && !types_compatible(K, kt)) {
        sema_err("the key of this map is " + K->to_string() + ", got " + kt->to_string(), key->loc.line, key->loc.col);
        return false;
    }
    return true;
}
// (P.s[..], key): the arguments of a map native; a reference is the place itself.
std::vector<ExprPtr> Checker::tc_gmap_place_args(const Expr& path, const Type* mt, ExprPtr key, Loc l) {
    std::vector<ExprPtr> av;
    av.push_back(tc_is_mapref(mt) ? tc::clone_pure(path) : tc::view(tc::internal_field(tc::clone_pure(path), "s", l), l));
    if (key) av.push_back(std::move(key));
    return av;
}
// The key as the i64 the natives take: integers and enums by a cast (the store keeps the low bytes of the key's size), bool as 0 or 1.
ExprPtr Checker::tc_gmap_key_arg(ExprPtr key, const Type* K, Loc l) {
    if (tc_is_textkey(K)) return key;   // a text key goes to the native as the u8[] it is
    // a key type that was refused where the map is declared (a string, a struct): no second message about the cast
    if (K && !K->is_bool() && !(K->is_int() && !K->is_slice && K->array_len == 0 && K->struct_name.empty()) && !(!K->enum_name.empty() && K->struct_name.empty()) && !K->is_float())
        return tc::int_lit(0, l);
    if (K && K->is_bool()) {
        auto tern = std::make_unique<TernaryExpr>();
        tern->loc = l;
        tern->cond = std::move(key);
        tern->then_e = tc::int_lit(1, l);
        tern->else_e = tc::int_lit(0, l);
        return tern;
    }
    return tc::cast(std::move(key), std::make_shared<Type>(type_i64()), l);
}

// `m[k] = v;` as a statement: the value first, then the key, then the native finds or adds the key, and the value is stored into the
// slot it names (the block is looked up after the native ran: it may have moved).
bool Checker::tc_gmap_rewrite_assign(Block& b, size_t si, ExprStmt& es) {
    if (!tc_any_map()) return false;
    auto* a = ast_as<AssignExpr*>(es.expr.get());
    if (!a || a->compound || a->tc_init_store || !a->target) return false;
    auto* ix = ast_as<IndexExpr*>(a->target.get());
    if (!ix || ix->tc_list || !ix->more.empty() || !ix->base || !tc::is_pure_path(*ix->base)) return false;
    const Type* mt = tc_peek(*ix->base);
    if (!tc_is_map(mt)) return false;
    const Type* K = tc_gmap_key(mt);
    const Type* V = tc_glist_elem(mt);
    if (!K || !V) return false;
    const Loc l = a->loc;
    const Loc kl = ix->index->loc, vl = a->value->loc;
    auto bs = std::make_unique<BlockStmt>();
    bs->loc = es.loc; bs->tc_scope = true;
    auto& out = bs->block.stmts;
    const int N = tc_counter++;
    ExprPtr path = std::move(ix->base);
    tc_freeze_path(*path, out, tc_counter);
    const bool textv = tc_is_textval(V);
    // a text value is a u8[] (a literal, a view, another map's text): it is read first, into a local, and copied into the map's own letters
    out.push_back(tc::let(tc::temp_name("v", N), textv ? std::make_shared<Type>(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))) : std::make_shared<Type>(*V),
                          std::move(a->value), false, vl));
    const bool textk = tc_is_textkey(K);
    out.push_back(tc::let(tc::temp_name("k", N), textk ? std::make_shared<Type>(make_slice(std::make_shared<Type>(make_prim(Prim::U8)))) : std::make_shared<Type>(*K),
                          std::move(ix->index), false, kl));
    out.push_back(tc::let(tc::temp_name("n", N), std::make_shared<Type>(type_i64()),
        tc::call(textk ? "__ember_map_put_text" : "__ember_map_put", tc_gmap_place_args(*path, mt, tc_gmap_key_arg(tc::ident(tc::temp_name("k", N), kl), K, kl), l), l), false, l));
    if (textv) {   // set_text copies the letters into the entry `put` named (found); a refusal (memory, budget) stops here
        std::vector<ExprPtr> sv = tc_gmap_place_args(*path, mt, tc::ident(tc::temp_name("v", N), vl), l);
        auto chk = tc::index(tc_is_mapref(mt) ? tc::clone_pure(*path) : tc::internal_field(tc::clone_pure(*path), "s", l),
                             tc::call("__ember_map_set_text", std::move(sv), l), l);
        static_cast<IndexExpr&>(*chk).tc_list = true;   // generated: not a list access again
        out.push_back(tc::expr_stmt(tc::internal_field(std::move(chk), "v", l), l));
    } else
    out.push_back(tc::expr_stmt(tc::assign(tc::index(tc_gmap_values_view(*path, mt, l), tc::ident(tc::temp_name("n", N), l), l),
                                           tc::ident(tc::temp_name("v", N), vl), l, true), l));
    b.stmts[si] = std::move(bs);
    return true;
}

// pop(xs) and len(xs) as expressions.
bool Checker::tc_glist_expr_call(CallExpr& c, const Type* lt) {
    const Type* elem = tc_glist_elem(lt);
    Expr* arg1 = c.receiver ? c.receiver.get() : c.args[0].get();
    const Loc l = c.loc;
    if (tc_is_map(lt)) {   // GA-LANG-14 phase 3
        const std::string mname = expr_chain_text(*arg1);
        if (c.name == "pop" || c.name == "swap_remove") {
            sema_err("a map has no " + c.name + ": remove an entry with remove(" + mname + ", k)", l.line, l.col);
            c.ty = elem ? intern(*elem) : intern(type_i64());
            return true;
        }
        if (c.name == "cap") {
            sema_err("a map has no fixed capacity: use len(" + mname + "), or reserve(" + mname + ", n) to make room at once", l.line, l.col);
            c.ty = intern(type_i64());
            return true;
        }
        if (c.name == "has" || c.name == "get") {
            const bool isget = c.name == "get";
            const bool textv = tc_is_textval(elem);
            if (textv) elem = tc_u8s();   // a text is read as the u8[] that looks into the letters
            const size_t ab = c.receiver ? 0 : 1;
            const size_t want = isget ? 2 : 1;
            if (c.args.size() < ab || c.args.size() - ab != want) {
                sema_err(isget ? "get expects (map, key, default)" : "has expects (map, key)", l.line, l.col);
                c.ty = isget ? (elem ? intern(*elem) : intern(type_i64())) : &type_bool();
                return true;
            }
            const Type* K = tc_gmap_key(lt);
            ExprPtr key = std::move(c.args[ab]);
            ExprPtr dflt = isget ? std::move(c.args[ab + 1]) : nullptr;
            const bool textk = tc_is_textkey(K);
            auto refused = [&]() {   // the arguments go back where they were: later passes walk the call
                c.args[ab] = std::move(key);
                if (isget) c.args[ab + 1] = std::move(dflt);
                c.ty = isget ? (elem ? intern(*elem) : intern(type_i64())) : &type_bool();
                tc_refused_.insert(&c);
                return true;
            };
            if (K && !tc_check_map_key(key, K)) return refused();
            if (isget && !textk && !textv && !tc::is_pure_index_expr(*key) && !ast_as<const IntLit*>(key.get())) {
                sema_err("the key of get(...) is used twice: compute it into a local first (`let k = ...; get(" + mname + ", k, d)`)",
                    key->loc.line, key->loc.col);
                return refused();
            }
            auto place = [&]() {
                return tc_gmap_place_args(*arg1, lt, nullptr, l);
            };
            ExprPtr lowered;
            if (!isget) {   // find(m.s[..], k) >= 0
                std::vector<ExprPtr> av = place();
                av.push_back(tc_gmap_key_arg(std::move(key), K, l));
                lowered = tc::binary(BinExpr::Op::Ge, tc::call(textk ? "__ember_map_find_text" : "__ember_map_find", std::move(av), l), tc::int_lit(0, l), l);
            } else if (textv) {   // find(m.s[..], k) >= 0 ? letters[v[found].a .. v[found].e] : d     (the key appears once)
                std::vector<ExprPtr> a1v = place();
                a1v.push_back(tc_gmap_key_arg(std::move(key), K, l));
                auto tern = std::make_unique<TernaryExpr>();
                tern->loc = l;
                tern->cond = tc::binary(BinExpr::Op::Ge, tc::call(textk ? "__ember_map_find_text" : "__ember_map_find", std::move(a1v), l), tc::int_lit(0, l), l);
                tern->then_e = tc_map_text_found(*arg1, lt, l);
                tern->else_e = std::move(dflt);
                lowered = std::move(tern);
            } else if (textk) {   // find_text(m.s[..], k) >= 0 ? m.s[0].v[found(m.s[..])] : d     (the key appears once)
                std::vector<ExprPtr> a1v = place();
                a1v.push_back(std::move(key));
                std::vector<ExprPtr> a2v = place();
                auto tern = std::make_unique<TernaryExpr>();
                tern->loc = l;
                tern->cond = tc::binary(BinExpr::Op::Ge, tc::call("__ember_map_find_text", std::move(a1v), l), tc::int_lit(0, l), l);
                tern->then_e = tc::index(tc_gmap_values_view(*arg1, lt, l), tc::call("__ember_map_found", std::move(a2v), l), l);
                tern->else_e = std::move(dflt);
                lowered = std::move(tern);
            } else {        // find(m.s[..], k) >= 0 ? m.s[0].v[at(m.s[..], k)] : d     (d is worked out only when the key is missing)
                ExprPtr key2 = tc::clone_pure(*key);
                std::vector<ExprPtr> a1v = place();
                a1v.push_back(tc_gmap_key_arg(std::move(key), K, l));
                std::vector<ExprPtr> a2v = place();
                a2v.push_back(tc_gmap_key_arg(std::move(key2), K, l));
                auto tern = std::make_unique<TernaryExpr>();
                tern->loc = l;
                tern->cond = tc::binary(BinExpr::Op::Ge, tc::call("__ember_map_find", std::move(a1v), l), tc::int_lit(0, l), l);
                tern->then_e = tc::index(tc_gmap_values_view(*arg1, lt, l), tc::call("__ember_map_at", std::move(a2v), l), l);
                tern->else_e = std::move(dflt);
                lowered = std::move(tern);
            }
            check_expr(*lowered, isget ? elem : nullptr);
            c.tc_lowered = std::move(lowered);
            c.ty = c.tc_lowered->ty;
            c.name = "__tc$" + c.name;
            tc_note_call();
            return true;
        }
    }
    if (c.name == "len" || c.name == "pop") {
        const bool ok = c.receiver ? c.args.empty() : c.args.size() == 1;
        if (!ok) {
            sema_err(c.name + (c.name == "len" ? " expects one argument" : " expects (list)"), l.line, l.col);
            c.ty = c.name == "len" ? intern(type_i64()) : (elem ? intern(*elem) : intern(type_i64()));
            return true;
        }
    }
    ExprPtr lowered;
    if (c.name == "len") {
        lowered = tc::field(tc::clone_pure(*arg1), "len", l);
    } else if (c.name == "pop") {
        // xs.s[0].v[__ember_list_pop(xs.s[..])]: the pair is read before the length drops, the native returns the new
        // length (the index of the old last element) or -1 on an empty list, and -1 stops at the element access
        const bool isref = tc_is_listref(lt);
        auto sbase = [&]() { return isref ? tc::clone_pure(*arg1) : tc::internal_field(tc::clone_pure(*arg1), "s", l); };
        std::vector<ExprPtr> av;
        av.push_back(isref ? sbase() : tc::view(sbase(), l));
        auto c0 = tc::index(sbase(), tc::int_lit(0, l), l);
        static_cast<IndexExpr&>(*c0).tc_list = true;
        auto cv = tc::internal_field(std::move(c0), "v", l);
        lowered = tc::index(std::move(cv), tc::call("__ember_list_pop", std::move(av), l), l);
    } else if (c.name == "cap") {
        sema_err("a growable list has no fixed capacity: use len(xs), or reserve(xs, n) to make room at once", l.line, l.col);
        c.ty = intern(type_i64());
        return true;
    } else if (c.name == "swap_remove") {
        sema_err("the list operation is remove_swap(xs, i)", l.line, l.col);
        c.ty = intern(type_i64());
        return true;
    } else {
        return false;
    }
    check_expr(*lowered);
    c.tc_lowered = std::move(lowered);
    c.ty = c.tc_lowered->ty;
    c.name = "__tc$" + c.name;
    tc_note_call();
    return true;
}


// ---- GA-LANG-14 phase 4: keys(m) and values(m), copied into a list ----
int Checker::tc_take_kv_source(ExprPtr& init, const Type* dst, ExprPtr& src, const Type*& mt) {
    auto* c = init ? ast_as<CallExpr*>(init.get()) : nullptr;
    if (!c || (c->name != "keys" && c->name != "values") || !c->module_alias.empty() || c->indirect_target || c->lambda_target) return 0;
    if (natives->count(c->name) || script_slots->count(c->name) || lookup_var(c->name)) return 0;
    if (!current_ns.empty() && (natives->count(current_ns + "::" + c->name) || script_slots->count(current_ns + "::" + c->name))) return 0;
    ExprPtr* a1 = c->receiver ? &c->receiver : (c->args.empty() ? nullptr : &c->args[0]);
    const size_t nargs = c->receiver ? c->args.size() : (c->args.empty() ? 0 : c->args.size() - 1);
    if (!a1 || !*a1 || !tc::is_pure_path(**a1)) return 0;
    const Type* m = tc_peek(**a1);
    if (!tc_is_map(m)) return 0;
    const bool is_keys = c->name == "keys";
    const Loc l = c->loc;
    const std::string mname = expr_chain_text(**a1);
    const Type* want = is_keys ? tc_gmap_key(m) : tc_glist_elem(m);
    if (nargs != 0) { sema_err(c->name + " expects (map)", l.line, l.col); return -1; }
    if (!want) return -1;
    if (tc_is_textkey(want) || tc_is_textval(want)) {
        sema_err(std::string(is_keys ? "the keys" : "the values") + " of " + mname + " would be a list of texts, which lists do not hold yet: "
            "walk the map with `for (" + (is_keys ? "k" : "k, v") + " in " + mname + ")`", l.line, l.col);
        return -1;
    }
    if (!dst || !tc_is_list(dst) || tc_is_map(dst) || !tc_glist_elem(dst) || tc_glist_elem(dst)->to_string() != want->to_string()) {
        const std::string lt = want->to_string() + "[..]";
        sema_err(c->name + "(" + mname + ") is a list of " + want->to_string() + " copied into a growable list of that type: write `let xs: " + lt +
            " = " + c->name + "(" + mname + ");` or `xs = " + c->name + "(" + mname + ");`", l.line, l.col);
        return -1;
    }
    ExprPtr path = std::move(*a1);
    src = std::move(path);
    mt = m;
    return is_keys ? 1 : 2;
}

// ---- GA-LANG-14 phase 2: local lists and copies ----

// `let xs: T[..] = <init>;` becomes a reference to a hidden global place, emptied by the declaration, then filled:
//   let xs: <ref> = __tc$L<k>$xs.s[..];  clear(xs);  then `push` of each element of a literal, or a copy loop from another list.
// The memory stays with the hidden global, so a list used every tick allocates nothing once it has grown.
void Checker::tc_rewrite_list_let(Block& b, size_t si, LetStmt& ls) {
    const Loc l = ls.loc;
    const Type* lt = ls.ty.get();
    if (!tc_is_glist(lt)) return;   // the synthesized struct is not known (reported once by tc_validate_glists)
    // the shapes of the initializer
    ArrayLit* al = ls.init ? ast_as<ArrayLit*>(ls.init.get()) : nullptr;
    bool has_init = ls.init != nullptr;
    const bool ismap = tc::is_map(lt);
    const Type* src_ty = nullptr;   // a copy of another map
    int kv = 0;                     // keys(m) = 1 / values(m) = 2: the entries of a map copied into this list
    const Type* kv_mt = nullptr;
    if (has_init && !al) {
        ExprPtr kvsrc;
        kv = tc_take_kv_source(ls.init, lt, kvsrc, kv_mt);
        if (kv > 0) ls.init = std::move(kvsrc);
        else if (kv < 0) { ls.init.reset(); has_init = false; kv = 0; }
    }
    if (kv > 0) {
    } else if (ismap && al) {
        sema_err("a map starts empty or is a copy of another map: `let " + ls.name + ": " + lt->to_string() + ";`, then `" + ls.name +
            "[k] = v;`", ls.init->loc.line, ls.init->loc.col);
        al = nullptr; ls.init.reset(); has_init = false;
    } else if (ismap && has_init && tc::is_pure_path(*ls.init)) {
        src_ty = tc_peek(*ls.init);
        if (!tc_is_map(src_ty) || src_ty->to_string() != lt->to_string()) {
            sema_err("cannot copy " + (src_ty ? src_ty->to_string() : std::string("this")) + " into a " + lt->to_string() +
                ": a map is copied from a map of the same type", ls.init->loc.line, ls.init->loc.col);
            ls.init.reset(); has_init = false; src_ty = nullptr;
        }
    }
    if (al && al->repeat) {
        sema_err("a growable list has no `[v; n]` form: reserve room and push, `reserve(" + ls.name + ", n);`", ls.init->loc.line, ls.init->loc.col);
        al = nullptr; ls.init.reset();
    } else if (has_init && !al && !tc::is_pure_path(*ls.init)) {
        sema_err("a list starts empty or is filled from `[a, b]` or from another list: `let " + ls.name + ": " + lt->to_string() +
            " = [];`", ls.init->loc.line, ls.init->loc.col);
        ls.init.reset();
    }
    const std::string hidden = "__tc$L" + std::to_string(tc_counter++) + "$" + ls.name;
    GlobalDecl g;
    g.name = hidden; g.ty = ls.ty; g.loc = l; g.is_const = false;
    g.ns = current_ns;
    globals[g.key()] = {intern(*g.ty), false};
    tc_hidden_globals.push_back(std::move(g));
    tc_local_lists.push_back({current_func ? current_func->name : std::string("?"), ls.name, hidden, lt->to_string(), l, current_func, ismap});

    // the reference's type: the one-element slice of the core
    auto core = std::make_shared<Type>();
    core->prim = Prim::Void; core->struct_name = lt->struct_name + "$c";
    auto reft = std::make_shared<Type>(make_slice(core));
    reft->list_ref = true;
    ExprPtr src = std::move(ls.init);
    std::vector<StmtPtr> pre, post;   // before the declaration (values read first), after it (clear, fill)
    auto letref = tc::let(ls.name, reft, tc::view(tc::internal_field(tc::ident(hidden, l), "s", l), l), true, l);
    letref->tc_list_local = true;
    {
        std::vector<ExprPtr> a; a.push_back(tc::ident(ls.name, l));
        post.push_back(tc::expr_stmt(tc::call("clear", std::move(a), l), l));
    }
    if (al) {
        // the values are worked out first, in order: `let xs: T[..] = [ys[1], ys[0]]` reads before it writes
        const Type* el = tc_glist_elem(lt);
        std::vector<std::string> tmps;
        for (auto& e : al->elements) {
            const std::string t = tc::temp_name("e", tc_counter++);
            pre.push_back(tc::let(t, el ? std::make_shared<Type>(*el) : nullptr, std::move(e), false, l));
            tmps.push_back(t);
        }
        for (auto& t : tmps) {
            std::vector<ExprPtr> a; a.push_back(tc::ident(ls.name, l)); a.push_back(tc::ident(t, l));
            post.push_back(tc::expr_stmt(tc::call("push", std::move(a), l), l));
        }
    } else if (src) {
        // a copy of another list: n first, then every element pushed
        const Expr* root = src.get();
        while (root) {
            if (auto* f = ast_as<const FieldExpr*>(root)) root = f->base.get();
            else if (auto* ix = ast_as<const IndexExpr*>(root)) root = ix->base.get();
            else break;
        }
        if (auto* rid = ast_as<const Ident*>(root); rid && rid->name == ls.name)
            sema_err("'" + ls.name + "' copies a list of the same name: give the new list another name", ls.loc.line, ls.loc.col);
        const int K = tc_counter++;
        const std::string iname = tc::temp_name("i", K), nname = tc::temp_name("n", K);
        pre.push_back(tc::let(nname, std::make_shared<Type>(type_i64()), tc::field(tc::clone_pure(*src), "len", l), false, l));
        Block body;
        if (kv > 0) {   // push(dst, keys[i]) or push(dst, values[i]) of the map, in its order
            std::vector<ExprPtr> a; a.push_back(tc::ident(ls.name, l));
            a.push_back(tc::index(kv == 1 ? tc_gmap_keys_view(*src, kv_mt, l) : tc_gmap_values_view(*src, kv_mt, l), tc::ident(iname, l), l));
            body.stmts.push_back(tc::expr_stmt(tc::call("push", std::move(a), l), l));
        } else if (ismap && src_ty) {   // dst[key i] = value i, in the order of the source
            ExprPtr keyx = tc_is_textkey(tc_gmap_key(src_ty)) ? tc_gmap_text_key(*src, src_ty, [&]() { return tc::ident(iname, l); }, l)
                                                              : tc::index(tc_gmap_keys_view(*src, src_ty, l), tc::ident(iname, l), l);
            // a text value is copied as the text it names in the source's letters, never as the {start, end} of them
            ExprPtr valx = tc_is_textval(tc_glist_elem(src_ty))
                ? tc_text_key_at(tc_gmap_letters_view(*src, src_ty, l), [&]() { return tc_gmap_values_view(*src, src_ty, l); }, [&]() { return tc::ident(iname, l); }, l)
                : tc::index(tc_gmap_values_view(*src, src_ty, l), tc::ident(iname, l), l);
            body.stmts.push_back(tc::expr_stmt(tc::assign(
                tc::index(tc::ident(ls.name, l), std::move(keyx), l), std::move(valx), l, false), l));
        } else {
            std::vector<ExprPtr> a; a.push_back(tc::ident(ls.name, l)); a.push_back(tc::index(tc::clone_pure(*src), tc::ident(iname, l), l));
            body.stmts.push_back(tc::expr_stmt(tc::call("push", std::move(a), l), l));
        }
        post.push_back(tc::for_stmt(tc::let(iname, std::make_shared<Type>(type_i64()), tc::int_lit(0, l), true, l),
            tc::binary(BinExpr::Op::Lt, tc::ident(iname, l), tc::ident(nname, l), l),
            tc::assign(tc::ident(iname, l), tc::int_lit(1, l), l, false, BinExpr::Op::Add), std::move(body), l));
    }
    // put them in order at si: pre..., the declaration, post...
    b.stmts[si] = std::move(letref);
    size_t at = si;
    for (auto& st : pre) b.stmts.insert(b.stmts.begin() + std::ptrdiff_t(at++), std::move(st));
    ++at;   // the declaration
    for (auto& st : post) b.stmts.insert(b.stmts.begin() + std::ptrdiff_t(at++), std::move(st));
}

// `ys = xs;` (a copy of the elements) and `xs = [a, b];` as statements. Not a list assignment: returns false.
bool Checker::tc_rewrite_list_assign(Block& b, size_t si, ExprStmt& es) {
    auto* a = ast_as<AssignExpr*>(es.expr.get());
    if (!a || a->compound || a->tc_init_store || !a->target || !tc::is_pure_path(*a->target)) return false;
    const Type* lt = tc_peek(*a->target);
    if (!tc_is_list(lt)) return false;
    const Loc l = a->loc;
    const Type* el = tc_glist_elem(lt);
    auto bs = std::make_unique<BlockStmt>();
    bs->loc = es.loc; bs->tc_scope = true;
    auto& out = bs->block.stmts;
    ArrayLit* al = ast_as<ArrayLit*>(a->value.get());
    const bool ismap = tc_is_map(lt);
    {   // ys = keys(m); ys = values(m);
        ExprPtr kvsrc; const Type* kvmt = nullptr;
        const int kvk = al ? 0 : tc_take_kv_source(a->value, lt, kvsrc, kvmt);
        if (kvk < 0) { b.stmts[si] = std::move(bs); return true; }
        if (kvk > 0) {
            const int K = tc_counter++;
            const std::string nname = tc::temp_name("n", K), iname = tc::temp_name("i", K);
            auto call1 = [&](const char* name, ExprPtr x, ExprPtr y) {
                std::vector<ExprPtr> av; av.push_back(std::move(x)); if (y) av.push_back(std::move(y));
                return tc::expr_stmt(tc::call(name, std::move(av), l), l);
            };
            out.push_back(tc::let(nname, std::make_shared<Type>(type_i64()), tc::field(tc::clone_pure(*kvsrc), "len", l), false, l));
            out.push_back(call1("reserve", tc::clone_pure(*a->target), tc::ident(nname, l)));
            out.push_back(call1("clear", tc::clone_pure(*a->target), nullptr));
            Block body;
            body.stmts.push_back(call1("push", tc::clone_pure(*a->target),
                tc::index(kvk == 1 ? tc_gmap_keys_view(*kvsrc, kvmt, l) : tc_gmap_values_view(*kvsrc, kvmt, l), tc::ident(iname, l), l)));
            out.push_back(tc::for_stmt(tc::let(iname, std::make_shared<Type>(type_i64()), tc::int_lit(0, l), true, l),
                tc::binary(BinExpr::Op::Lt, tc::ident(iname, l), tc::ident(nname, l), l),
                tc::assign(tc::ident(iname, l), tc::int_lit(1, l), l, false, BinExpr::Op::Add), std::move(body), l));
            b.stmts[si] = std::move(bs);
            return true;
        }
    }
    if (ismap && al) {
        sema_err("a map is emptied with clear(" + expr_chain_text(*a->target) + ") and filled with `" + expr_chain_text(*a->target) +
            "[k] = v;`, or copied from a map of the same type", a->loc.line, a->loc.col);
        b.stmts[si] = std::move(bs);
        return true;
    }
    const int K = tc_counter++;
    auto call1 = [&](const char* name, ExprPtr x, ExprPtr y) {
        std::vector<ExprPtr> av; av.push_back(std::move(x)); if (y) av.push_back(std::move(y));
        return tc::expr_stmt(tc::call(name, std::move(av), l), l);
    };
    if (al && !al->repeat) {
        std::vector<std::string> tmps;
        for (auto& e : al->elements) {
            const std::string t = tc::temp_name("e", tc_counter++);
            out.push_back(tc::let(t, el ? std::make_shared<Type>(*el) : nullptr, std::move(e), false, l));
            tmps.push_back(t);
        }
        out.push_back(call1("clear", tc::clone_pure(*a->target), nullptr));
        for (auto& t : tmps) out.push_back(call1("push", tc::clone_pure(*a->target), tc::ident(t, l)));
    } else if (a->value && tc::is_pure_path(*a->value) && tc_is_list(tc_peek(*a->value)) &&
               tc_peek(*a->value)->to_string() == lt->to_string()) {
        // ys = xs: room for all of xs, then ys is emptied and filled from a VIEW of xs taken before that. The two may be the same
        // list without the compiler knowing (`rows[i] = rows[j]`, two reference parameters): then the clear leaves the block
        // where it is, the view still shows it, and every element is put back where it was.
        const std::string nname = tc::temp_name("n", K), iname = tc::temp_name("i", K), vname = tc::temp_name("s", K), kname = tc::temp_name("t", K);
        out.push_back(tc::let(nname, std::make_shared<Type>(type_i64()), tc::field(tc::clone_pure(*a->value), "len", l), false, l));
        out.push_back(call1("reserve", tc::clone_pure(*a->target), tc::ident(nname, l)));
        Block body;
        if (ismap) {   // target[key i] = value i, in the order of the source
            const Type* st = tc_peek(*a->value);
            out.push_back(tc::let(kname, nullptr, tc_gmap_keys_view(*a->value, st, l), false, l));
            out.push_back(tc::let(vname, nullptr, tc_gmap_values_view(*a->value, st, l), false, l));
            ExprPtr keyx, valx;
            const std::string bname = tc::temp_name("b", K);
            if (tc_is_textkey(tc_gmap_key(st)) || tc_is_textval(tc_glist_elem(st)))   // the letters too are read through a view taken before the clear
                out.push_back(tc::let(bname, nullptr, tc_gmap_letters_view(*a->value, st, l), false, l));
            if (tc_is_textkey(tc_gmap_key(st)))
                keyx = tc_text_key_at(tc::ident(bname, l), [&]() { return tc::ident(kname, l); }, [&]() { return tc::ident(iname, l); }, l);
            else keyx = tc::index(tc::ident(kname, l), tc::ident(iname, l), l);
            // a text value is copied as the text it names, never as the {start, end} of the source's letters
            if (tc_is_textval(tc_glist_elem(st)))
                valx = tc_text_key_at(tc::ident(bname, l), [&]() { return tc::ident(vname, l); }, [&]() { return tc::ident(iname, l); }, l);
            else valx = tc::index(tc::ident(vname, l), tc::ident(iname, l), l);
            body.stmts.push_back(tc::expr_stmt(tc::assign(
                tc::index(tc::clone_pure(*a->target), std::move(keyx), l), std::move(valx), l, false), l));
        } else {
            out.push_back(tc::let(vname, nullptr, tc::view(tc::clone_pure(*a->value), l), false, l));
            body.stmts.push_back(call1("push", tc::clone_pure(*a->target), tc::index(tc::ident(vname, l), tc::ident(iname, l), l)));
        }
        out.push_back(call1("clear", tc::clone_pure(*a->target), nullptr));
        out.push_back(tc::for_stmt(tc::let(iname, std::make_shared<Type>(type_i64()), tc::int_lit(0, l), true, l),
            tc::binary(BinExpr::Op::Lt, tc::ident(iname, l), tc::ident(nname, l), l),
            tc::assign(tc::ident(iname, l), tc::int_lit(1, l), l, false, BinExpr::Op::Add), std::move(body), l));
        // `xs = xs` spelled with one name and no index is known to be the same list: nothing to do
        std::function<bool(const Expr&)> no_index = [&](const Expr& e) {
            if (ast_as<const Ident*>(&e)) return true;
            if (auto* f = ast_as<const FieldExpr*>(&e)) return f->base && no_index(*f->base);
            return false;
        };
        if (no_index(*a->target) && no_index(*a->value) && expr_chain_text(*a->target) == expr_chain_text(*a->value)) out.clear();
    } else {
        return false;   // the ordinary check reports it
    }
    b.stmts[si] = std::move(bs);
    return true;
}

// A local list is a hidden global: one declaration is one list. A function that can run again before it ends (it reaches itself
// through direct calls, an indirect or lambda call, coroutine_next or thread_join to any function whose handle is taken), or one
// that yields, would share the list between two runs. Refused, with the way round.
void Checker::tc_check_list_reentry() {
    if (tc_local_lists.empty() || !prog) return;
    const size_t nf = prog->funcs.size();
    std::unordered_map<int, size_t> by_slot;
    for (size_t i = 0; i < nf; ++i) if (prog->funcs[i].slot >= 0) by_slot[prog->funcs[i].slot] = i;
    std::vector<std::vector<size_t>> edges(nf);
    std::vector<bool> reaches_handles(nf, false);
    std::vector<bool> calls_handles(nf, false);   // calls a handle or a lambda itself (on its own stack, unlike coroutine_next and thread_join)
    std::vector<size_t> taken;
    for (size_t i = 0; i < nf; ++i) {
        AstVisitor av;
        av.ef = [&](const Expr& x) {
            if (auto* c = ast_as<const CallExpr*>(&x)) {
                if (c->script_slot >= 0) { auto it = by_slot.find(c->script_slot); if (it != by_slot.end()) edges[i].push_back(it->second); }
                if (c->indirect_target || c->lambda_target || c->is_lambda_call) { reaches_handles[i] = true; calls_handles[i] = true; }
                if (c->is_native && (c->name == "coroutine_next" || c->name == "thread_join")) reaches_handles[i] = true;
            } else if (auto* fh = ast_as<const FnHandleExpr*>(&x)) {
                if (fh->slot >= 0) { auto it = by_slot.find(fh->slot); if (it != by_slot.end()) taken.push_back(it->second); }
            } else if (auto* lam = ast_as<const LambdaExpr*>(&x)) {
                if (lam->slot >= 0) { auto it = by_slot.find(lam->slot); if (it != by_slot.end()) taken.push_back(it->second); }
            }
        };
        av.block(prog->funcs[i].body);
    }
    // calls that run on the caller's own stack: a `yield` anywhere below them suspends the caller too
    std::vector<std::vector<size_t>> same_stack = edges;
    for (size_t i = 0; i < nf; ++i)
        if (calls_handles[i]) for (size_t t : taken) same_stack[i].push_back(t);
    for (size_t i = 0; i < nf; ++i)
        if (reaches_handles[i]) for (size_t t : taken) edges[i].push_back(t);
    auto fname = [&](size_t i) { const FuncDecl& f = prog->funcs[i]; return f.ns.empty() ? f.name : f.ns + "::" + f.name; };
    for (const TcLocalList& ll : tc_local_lists) {
        size_t self = nf;
        for (size_t i = 0; i < nf; ++i) if (&prog->funcs[i] == ll.func) { self = i; break; }
        if (self == nf) continue;
        if (prog->funcs[self].is_coroutine) {
            sema_err("'" + fname(self) + "' yields, so two coroutines of it would share the " + (ll.is_map ? "map" : "list") + " '" + ll.name +
                "': make it a global", ll.loc.line, ll.loc.col);
            continue;
        }
        {   // does it reach a function that yields? Then it is suspended in the middle like one that yields itself.
            std::vector<bool> vis(nf, false);
            std::vector<size_t> q{self};
            vis[self] = true;
            size_t yielder = nf;
            for (size_t qi = 0; qi < q.size() && yielder == nf; ++qi)
                for (size_t e : same_stack[q[qi]]) {
                    if (vis[e]) continue;
                    vis[e] = true;
                    if (prog->funcs[e].is_coroutine) { yielder = e; break; }
                    q.push_back(e);
                }
            if (yielder != nf) {
                sema_err("'" + fname(self) + "' reaches '" + fname(yielder) + "', which yields, so two coroutines would share the " +
                    (ll.is_map ? "map" : "list") + " '" + ll.name + "': make it a global", ll.loc.line, ll.loc.col);
                continue;
            }
        }
        // is `self` reachable from itself?
        std::vector<size_t> parent(nf, nf), queue;
        std::vector<bool> seen(nf, false);
        size_t closer = nf;
        auto expand = [&](size_t u) {
            for (size_t e : edges[u]) {
                if (e == self && closer == nf) closer = u;
                if (!seen[e]) { seen[e] = true; parent[e] = u; queue.push_back(e); }
            }
        };
        expand(self);
        for (size_t qi = 0; qi < queue.size() && closer == nf; ++qi) expand(queue[qi]);
        if (closer == nf) continue;
        std::vector<size_t> path;   // the functions between: self -> path[0] -> ... -> closer -> self
        if (closer != self) for (size_t u = closer; u != self && u != nf && path.size() < 8; u = parent[u]) path.push_back(u);
        std::reverse(path.begin(), path.end());
        std::string via = fname(self) + " calls " + fname(path.empty() ? self : path[0]);
        for (size_t k = 0; k + 1 < path.size(); ++k) via += ", " + fname(path[k]) + " calls " + fname(path[k + 1]);
        if (!path.empty()) via += ", " + fname(path.back()) + " calls " + fname(self);
        sema_err(std::string("the ") + (ll.is_map ? "map" : "list") + " '" + ll.name + "' is declared in '" + fname(self) + "', and '" + fname(self) + "' can run again before it ends (" +
            via + "): declare it in the caller and pass it in, `fn " + fname(self) + "(" + ll.name + ": " + ll.tname +
            ")`, or make it a global", ll.loc.line, ll.loc.col);
    }
}

void Checker::tc_swap(ExprPtr& slot) {
    if (auto* ix = ast_as<IndexExpr*>(slot.get()); ix && ix->tc_lowered) {   // a text of a map: the view of its letters
        ExprPtr low = std::move(ix->tc_lowered);
        slot = std::move(low);
        return;
    }
    auto* c = ast_as<CallExpr*>(slot.get());
    if (!c || !c->tc_lowered) return;
    ExprPtr low = std::move(c->tc_lowered);
    slot = std::move(low);
}

void Checker::tc_resolve_slot(ExprPtr& slot) {
    if (!slot || !tc_calls_made) return;
    const bool saved = tc_pass;
    tc_pass = true;
    lower_enum_access_expr(slot);
    tc_pass = saved;
}

void Checker::resolve_tc_calls() {
    if (!tc_calls_made) return;
    tc_pass = true;
    for (auto& g : prog->globals) if (g.init) lower_enum_access_expr(g.init);
    for (auto& sa : prog->static_asserts) if (sa.cond) lower_enum_access_expr(sa.cond);
    for (auto& f : prog->funcs) if (tc_call_funcs.count(&f)) lower_enum_access_block(f.body);
    tc_pass = false;
}

} // namespace ember
