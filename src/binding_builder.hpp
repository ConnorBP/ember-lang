// ember binding builder - ergonomic host-side native registration.
//
// v0.3: the working binding API. Extracts the I/H/add boilerplate each
// extension redefined into one shared header (six copies deduped). This is
// the "bindings like AngelScript" floor: RegisterGlobalFunction("sig", &fn)
// shape, one declarative call per native, over the direct NativeSig map.
// The fluent TypeBuilder/StructBuilder/engine_t surface in docs/spec/BINDING_API.md is
// the v1.0 ergonomic target, deferred until a real host wants script-visible
// C++ struct types (these extensions use opaque i64 handles + StructLayoutTable).
//
// Usage (the actual API):
//   BindingBuilder b;
//   b.add("sqrt",     bind_prim(Prim::F32), {bind_prim(Prim::F32)}, &my_sqrt);
//   b.add("vec3_new", bind_handle("vec3"),
//         {bind_prim(Prim::F32), bind_prim(Prim::F32), bind_prim(Prim::F32)},
//         &vec3_new);
//   b.add_overload("vec3", int(BinExpr::Op::Add),
//                  bind_handle("vec3"), &vec3_add);
//   NativeTable t = b.build();
//   SemaResult sr = sema(prog, t.natives, slots, permissions,
//                        &t.overloads, &layouts);
//
// permission defaults to 0 (no FFI). Set PERM_FFI on natives that should be
// gated behind the FFI permission flag. Sema enforces the permission at each
// native call site before codegen; there is no runtime permission branch.
#pragma once
#include "ast.hpp"        // Type, Prim, BinExpr::Op, make_prim, make_struct
#include "sema.hpp"        // NativeSig, OpOverload, OpOverloadTable, StructLayoutTable, StructLayout
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ember {

// Permission flag bits for NativeSig::permission. Sema and em_loader enforce
// these before execution so untrusted modules cannot call host-privileged
// natives unless every required bit is granted.
//
// GA-SAFE-04: PERM_FFI is kept as the all-bits alias so existing callers,
// CLI flags (`--ffi`), and tests remain source-compatible while hosts adopt
// narrower capabilities.
inline constexpr uint32_t PERM_CONSOLE     = 1u << 0;
inline constexpr uint32_t PERM_FS_READ     = 1u << 1;
inline constexpr uint32_t PERM_FS_WRITE    = 1u << 2;
inline constexpr uint32_t PERM_PROCESS     = 1u << 3;
inline constexpr uint32_t PERM_NATIVE_CODE = 1u << 4;
inline constexpr uint32_t PERM_THREAD      = 1u << 5;
inline constexpr uint32_t PERM_FFI =
    PERM_CONSOLE | PERM_FS_READ | PERM_FS_WRITE |
    PERM_PROCESS | PERM_NATIVE_CODE | PERM_THREAD;

// True when `granted` satisfies every permission bit requested in `required`.
inline constexpr bool has_required_perms(uint32_t granted, uint32_t required) {
    return (granted & required) == required;
}

// Human-readable label for the missing bits of `required` not in `granted`.
// Returns "PERM_FFI" when all bits of PERM_FFI are required and none are held
// (preserving existing error messages).
inline std::string missing_perms_name(uint32_t granted, uint32_t required) {
    const uint32_t missing = required & ~granted;
    if (missing == 0) return "";
    if (required == PERM_FFI && missing == PERM_FFI) return "PERM_FFI";
    std::string out;
    auto add = [&](uint32_t bit, const char* name) {
        if (missing & bit) {
            if (!out.empty()) out += '|';
            out += name;
        }
    };
    add(PERM_CONSOLE,     "PERM_CONSOLE");
    add(PERM_FS_READ,     "PERM_FS_READ");
    add(PERM_FS_WRITE,    "PERM_FS_WRITE");
    add(PERM_PROCESS,     "PERM_PROCESS");
    add(PERM_NATIVE_CODE, "PERM_NATIVE_CODE");
    add(PERM_THREAD,      "PERM_THREAD");
    if (out.empty()) out = "PERM_FFI";
    return out;
}

// Convenience: a primitive Type (Type{Prim::F32} etc.).
inline Type bind_prim(Prim p) { return make_prim(p); }
// Convenience: an opaque host-struct handle (i64 with a struct_name tag,
// the convention extensions use: script holds an i64, the struct_name is
// the type-system tag for operator-overload resolution).
inline Type bind_handle(const char* struct_name) {
    Type t; t.prim = Prim::I64; t.struct_name = struct_name; return t;
}

// ─── Host C++ struct registration (first-class by-value types) ───
// register_struct adds a host C++ struct to the StructLayoutTable with
// C++-compatible layout (alignment + padding + trailing padding), so it
// can be passed by value to/from natives with the correct byte layout.
// The struct is visible in script as a named type (e.g. `Vec3`), and
// sema/codegen treat it as a first-class by-value struct (same as script-
// declared structs).
//
// Usage (security audit F48/F99: register host structs FIRST, then build the
// script layouts against them so a script struct embedding a host struct gets
// the host struct's real size):
//   StructLayoutTable layouts;
//   register_struct(layouts, "Vec3", {
//       {"x", bind_prim(Prim::F32)},
//       {"y", bind_prim(Prim::F32)},
//       {"z", bind_prim(Prim::F32)},
//   });
//   layouts = build_struct_layouts(prog, &layouts);   // merged table
//   sema(prog, natives, slots, 0, &overloads, &layouts);
// (The older build_struct_layouts(prog)-then-register_struct order still
// works for scripts that do not embed host structs; a script struct whose
// layout disagrees with the final table is rejected by sema.)
//
// The layout uses C++ alignment rules: each field is aligned to its
// natural alignment, padding is inserted between fields, and the struct
// size is rounded up to the struct's alignment (trailing padding). A field
// whose type is another registered by-value struct (bind_struct) or a fixed
// array of one takes that layout's real size and alignment (F99: these used
// Type::byte_size()/align(), i.e. 0 and 1, so nested fields overlapped).
//
// Returns false - leaving `table` unchanged - when `name` is already a
// HOST-registered struct in the table (no silent replacement of a layout other
// structs were sized from), a by-value field names a struct that is not
// registered yet (or the struct itself), a field has no size (void), or the
// layout overflows int32. A SCRIPT-declared entry of the same name (from an
// earlier build_struct_layouts) IS replaced: the host layout is what natives
// bound with bind_struct(name) are compiled against, so it must win; sema then
// rejects the script's same-named struct declaration ("conflicts with a
// host-registered struct"). Keeping the script layout instead let a script
// choose the layout natives are called and returned through.
struct HostStructField {
    const char* name;
    Type ty;
};
namespace binding_detail {
// (size, alignment) of a host struct field resolved through `table`.
inline bool host_field_size_align(const StructLayoutTable& table, const Type& t,
                                  int64_t& size, uint32_t& align, int depth) {
    if (depth > 64) return false;
    if (t.is_slice || t.is_lambda) { size = 16; align = 8; return true; }
    if (t.array_len > 0) {
        if (!t.elem) return false;
        int64_t es; uint32_t ea;
        if (!host_field_size_align(table, *t.elem, es, ea, depth + 1)) return false;
        if (es <= 0 || es > INT32_MAX / int64_t(t.array_len)) return false;
        size = es * int64_t(t.array_len); align = ea; return true;
    }
    if (!t.struct_name.empty() && t.prim == Prim::Void) {
        auto it = table.find(t.struct_name);
        if (it == table.end() || it->second.size <= 0) return false;  // not registered (yet)
        size = it->second.size;
        align = it->second.alignment ? it->second.alignment : 1;
        return true;
    }
    if (!t.struct_name.empty()) { size = 8; align = 8; return true; }  // opaque handle
    size = int64_t(t.byte_size());
    align = t.align();
    return size > 0;
}
} // namespace binding_detail
inline bool register_struct(StructLayoutTable& table, const char* name,
                            std::vector<HostStructField> fields) {
    if (!name) return false;
    if (auto ex = table.find(name); ex != table.end()) {
        // Host entries own their field types; script entries (built from a
        // Program) do not. Only a script entry with fields may be replaced.
        const bool script_entry = ex->second.owned_field_types.empty() && !ex->second.fields.empty();
        if (!script_entry) return false;
    }
    for (const auto& f : fields) {   // self-embedding (directly or as array elements)
        const Type* t = &f.ty;
        for (int d = 0; t && d < 64; ++d) {
            if (!t->is_slice && t->prim == Prim::Void && t->struct_name == name) return false;
            if (t->array_len == 0) break;
            t = t->elem.get();
        }
    }
    StructLayout layout;
    int64_t off = 0;
    uint32_t struct_align = 1;
    for (auto& f : fields) {
        int64_t sz = 0; uint32_t a = 1;
        if (!binding_detail::host_field_size_align(table, f.ty, sz, a, 0)) return false;
        if (a == 0 || (a & (a - 1)) != 0) return false;
        if (a > struct_align) struct_align = a;
        // Align the field offset to the field's alignment.
        off = (off + int64_t(a) - 1) & ~int64_t(a - 1);
        if (off > INT32_MAX - sz) return false;
        // Store the field layout. The Type is owned by the layout via
        // shared_ptr so the const Type* pointer stays valid.
        auto sp = std::make_shared<Type>(std::move(f.ty));
        layout.fields[f.name] = StructFieldLayout{sp.get(), int32_t(off)};
        layout.field_names.push_back(f.name);
        layout.owned_field_types.push_back(sp);  // keep alive
        off += sz;
    }
    // Trailing padding: round up to struct alignment.
    off = (off + int64_t(struct_align) - 1) & ~int64_t(struct_align - 1);
    if (off > INT32_MAX) return false;
    layout.size = int32_t(off);
    layout.alignment = struct_align;  // retain the computed C++ alignment
    table[name] = std::move(layout);
    return true;
}

// Convenience: make a by-value struct type (prim=Void, struct_name set).
// This is the type a script variable/argument would have for a host struct.
inline Type bind_struct(const char* struct_name) {
    Type t; t.prim = Prim::Void; t.struct_name = struct_name; return t;
}

// The built binding table handed to sema().
struct NativeTable {
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
};

// Ergonomic builder. Each add() is one native; add_overload() registers an
// operator overload for a tagged struct type. build() returns the filled
// NativeTable (moves out, so call once after all add()s).
class BindingBuilder {
public:
    // Register a native function: name, return type, param types, fn ptr.
    // permission defaults 0; pass PERM_FFI for FFI-gated natives.
    // retains defaults false (the native copies/consumes slice bytes and drops
    // the ptr during the call — the only shipped slice-taking native,
    // string_from_slice, copies). Pass retains=true ONLY for a native that
    // stores a slice ptr past the call (semA then rejects stack-backed slice
    // args to it, slice-escape safety C3). See NativeSig::retains.
    BindingBuilder& add(const char* name, Type ret, std::vector<Type> params,
                        void* fn, uint32_t permission = 0, bool retains = false) {
        NativeSig s;
        s.name = name;
        s.fn_ptr = fn;
        s.ret = std::move(ret);
        s.params = std::move(params);
        s.permission = permission;
        s.retains = retains;
        natives_[name] = std::move(s);
        return *this;
    }

    // Register an operator overload for a struct-tagged type.
    // Overload fns take (i64, i64) -> ret (the two struct handles).
    BindingBuilder& add_overload(const char* type_name, int op, Type ret, void* fn) {
        OpOverload o;
        o.fn_ptr = fn;
        const char* suffix = "op";
        switch (static_cast<BinExpr::Op>(op)) {
        case BinExpr::Op::Add: suffix = "add"; break;
        case BinExpr::Op::Sub: suffix = "sub"; break;
        case BinExpr::Op::Mul: suffix = "mul"; break;
        case BinExpr::Op::Div: suffix = "div"; break;
        case BinExpr::Op::Mod: suffix = "mod"; break;
        case BinExpr::Op::And: suffix = "and"; break;
        case BinExpr::Op::Or: suffix = "or"; break;
        case BinExpr::Op::Xor: suffix = "xor"; break;
        case BinExpr::Op::Shl: suffix = "shl"; break;
        case BinExpr::Op::Shr: suffix = "shr"; break;
        case BinExpr::Op::Eq: suffix = "eq"; break;
        case BinExpr::Op::Neq: suffix = "neq"; break;
        case BinExpr::Op::Lt: suffix = "lt"; break;
        case BinExpr::Op::Le: suffix = "le"; break;
        case BinExpr::Op::Gt: suffix = "gt"; break;
        case BinExpr::Op::Ge: suffix = "ge"; break;
        case BinExpr::Op::LAnd: suffix = "land"; break;
        case BinExpr::Op::LOr: suffix = "lor"; break;
        }
        o.fn_name = std::string(type_name) + "_" + suffix;
        o.ret = std::move(ret);
        o.params = {bind_prim(Prim::I64), bind_prim(Prim::I64)};
        overloads_.register_op(type_name, op, std::move(o));
        return *this;
    }

    NativeTable build() {
        NativeTable t;
        t.natives = std::move(natives_);
        t.overloads = std::move(overloads_);
        return t;
    }

private:
    std::unordered_map<std::string, NativeSig> natives_;
    OpOverloadTable overloads_;
};

// ─── Type-deduced native binding (GA-EMBED-03, docs/spec/BINDING_API.md §7) ───
// Header-only C++ helper that deduces NativeSig::ret and NativeSig::params
// directly from a free function pointer's C++ signature so the registered
// signature cannot drift from the implementation. Adds no templates to Ember.
namespace binding_detail {

// Exact mapping of C++ scalar types to Ember Prim values (BINDING_API.md §4).
// Raw pointers (including void*), references, bare `char` (platform-dependent
// signedness), and aggregates are intentionally rejected: Ember has no pointer
// type, and structs/handles require an explicit name via bind_struct()/
// bind_handle() with BindingBuilder::add().
template <typename T>
struct native_type_traits {
    static constexpr bool supported = false;
    static constexpr bool is_void = false;
};

#define EMBER_BIND_SCALAR_TRAIT(CppType, PrimVal)              \
    template <>                                                \
    struct native_type_traits<CppType> {                       \
        static constexpr bool supported = true;                \
        static constexpr bool is_void = false;                 \
        static constexpr Prim prim = PrimVal;                  \
        static Type make() { return bind_prim(PrimVal); }      \
    }

EMBER_BIND_SCALAR_TRAIT(bool,     Prim::Bool);
EMBER_BIND_SCALAR_TRAIT(int8_t,   Prim::I8);
EMBER_BIND_SCALAR_TRAIT(int16_t,  Prim::I16);
EMBER_BIND_SCALAR_TRAIT(int32_t,  Prim::I32);
EMBER_BIND_SCALAR_TRAIT(int64_t,  Prim::I64);
EMBER_BIND_SCALAR_TRAIT(uint8_t,  Prim::U8);
EMBER_BIND_SCALAR_TRAIT(uint16_t, Prim::U16);
EMBER_BIND_SCALAR_TRAIT(uint32_t, Prim::U32);
EMBER_BIND_SCALAR_TRAIT(uint64_t, Prim::U64);
EMBER_BIND_SCALAR_TRAIT(float,    Prim::F32);
EMBER_BIND_SCALAR_TRAIT(double,   Prim::F64);
#undef EMBER_BIND_SCALAR_TRAIT

// void is valid as a return type only.
template <>
struct native_type_traits<void> {
    static constexpr bool supported = true;
    static constexpr bool is_void = true;
    static constexpr Prim prim = Prim::Void;
    static Type make() { return bind_prim(Prim::Void); }
};

template <typename T>
struct native_param_traits {
    using base_t = std::remove_cv_t<T>;
    static constexpr bool supported =
        native_type_traits<base_t>::supported &&
        !native_type_traits<base_t>::is_void;
};

template <typename T>
struct native_ret_traits {
    using base_t = std::remove_cv_t<T>;
    static constexpr bool supported = native_type_traits<base_t>::supported;
};

template <typename T>
inline Type make_native_ret_type() {
    using base_t = std::remove_cv_t<T>;
    static_assert(native_ret_traits<base_t>::supported,
                  "ember::bind: unsupported return type (supported: void, bool, "
                  "int8_t..int64_t, uint8_t..uint64_t, float, double; pointers, "
                  "references, aggregates, and bare char are rejected)");
    return native_type_traits<base_t>::make();
}

template <typename T>
inline Type make_native_param_type() {
    using base_t = std::remove_cv_t<T>;
    static_assert(!std::is_void_v<base_t>,
                  "ember::bind: void cannot be used as a parameter type");
    static_assert(native_param_traits<base_t>::supported,
                  "ember::bind: unsupported parameter type (supported: bool, "
                  "int8_t..int64_t, uint8_t..uint64_t, float, double; pointers, "
                  "references, aggregates, and bare char are rejected)");
    return native_type_traits<base_t>::make();
}

template <typename FnPtr>
struct native_fn_traits {
    static constexpr bool is_fn_ptr = false;
};

template <typename R, typename... Args>
struct native_fn_traits<R(*)(Args...)> {
    static constexpr bool is_fn_ptr = true;
    static constexpr bool is_noexcept = false;
    using ret_t = R;
    static Type make_ret() { return make_native_ret_type<R>(); }
    static std::vector<Type> make_params() {
        return std::vector<Type>{make_native_param_type<Args>()...};
    }
};

template <typename R, typename... Args>
struct native_fn_traits<R(*)(Args...) noexcept> {
    static constexpr bool is_fn_ptr = true;
    static constexpr bool is_noexcept = true;
    using ret_t = R;
    static Type make_ret() { return make_native_ret_type<R>(); }
    static std::vector<Type> make_params() {
        return std::vector<Type>{make_native_param_type<Args>()...};
    }
};

} // namespace binding_detail

// Register a free function (regular or noexcept) with signature deduced from
// `Fn`. Permission defaults to 0; pass PERM_* bits to gate calls in sema().
//
// Example:
//   int64_t add_i64(int64_t a, int64_t b) { return a + b; }
//   BindingBuilder b;
//   ember::bind<&add_i64>(b, "add_i64");
//   ember::bind<&my_io>(b, "my_io", PERM_FS_READ);
template <auto Fn>
inline BindingBuilder& bind(BindingBuilder& b, const char* name, uint32_t perm = 0) {
    using fn_t = std::remove_cv_t<decltype(Fn)>;
    using traits = binding_detail::native_fn_traits<fn_t>;
    static_assert(traits::is_fn_ptr,
                  "ember::bind: template argument must be a non-variadic free "
                  "function pointer (R(*)(Args...) or noexcept variant)");
    if constexpr (traits::is_fn_ptr) {
        static_assert(Fn != nullptr,
                      "ember::bind: function pointer must not be null");
        return b.add(name, traits::make_ret(), traits::make_params(),
                     reinterpret_cast<void*>(Fn), perm);
    } else {
        return b;
    }
}

} // namespace ember
