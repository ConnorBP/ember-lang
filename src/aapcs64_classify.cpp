// src/aapcs64_classify.cpp — AAPCS64 argument/return classification impl.
// plan_MACOS_ARM64.md Phase 6c. See aapcs64_classify.hpp for the staging + rules.
#include "aapcs64_classify.hpp"
#include <cstdint>
#include <climits>
#include <stdexcept>

namespace ember {

namespace {

// TC5 / F32 (round 3): a BY-VALUE struct type is Prim::Void + a struct name
// (the parser's named-type marker, kept by sema for layout-table structs;
// bind_struct / make_struct build the same). An opaque host handle is
// Prim::I64 + a struct name (sema / bind_handle), a fn handle or a slice /
// lambda / array can also carry a name. Only a by-value struct may take a
// layout from the table: resolving by struct_name alone let a handle nested
// in a fixed-array element or a struct field take a same-named struct's
// size / HFA-ness / calling convention (a 1-word `<handle Pair>[1]` was
// classified as a 16-byte, 2-GP-word aggregate, so the next argument was
// read from the wrong register). Mirrors thin_emit_arm64's
// is_byvalue_struct_type, which already gates the TOP-LEVEL classifier calls.
bool is_byvalue_struct(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
           !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
}

int32_t value_bytes_local(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        // Overflow-safe: an attacker-sized fixed array (len * elem) must not
        // wrap int32 into a small/negative size and be misclassified.
        int64_t total = int64_t(t->array_len) * int64_t(value_bytes_local(t->elem.get(), structs));
        if (total < 0 || total > int64_t(INT32_MAX))
            throw std::runtime_error("aapcs64: aggregate size overflows int32");
        return int32_t(total);
    }
    if (is_byvalue_struct(t) && structs) {
        auto it = structs->find(t->struct_name);
        if (it != structs->end()) return it->second.size;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

// Walk a composite's leaf members (recursing into nested structs/arrays) to
// test HFA-ness: ALL leaves must be the SAME f32 (or the same f64), count 1..4.
struct HfaProbe {
    bool pure = true;
    bool is_f32 = true;
    uint8_t count = 0;
    bool ok = false;  // true if at least one float seen + all same + 1..4
    void visit(const Type* t, const StructLayoutTable* structs) {
        if (!t || !pure) return;
        if (t->is_float()) {
            bool f32 = (t->prim == Prim::F32);
            if (count == 0) { is_f32 = f32; }
            else if (f32 != is_f32) { pure = false; return; }
            // An HFA has at most 4 members: past that, stop (pure=false). This
            // keeps the uint8_t counter from wrapping (e.g. 260 floats -> 4 ->
            // a bogus 4-member HFA) and bounds the walk of huge arrays.
            if (count >= 4) { pure = false; return; }
            count++;
            return;
        }
        if (t->array_len > 0) {
            for (uint32_t i = 0; i < t->array_len && pure; ++i) visit(t->elem.get(), structs);
            return;
        }
        if (is_byvalue_struct(t) && structs) {
            auto it = structs->find(t->struct_name);
            if (it != structs->end()) {
                for (const auto& fn : it->second.field_names) {
                    auto fit = it->second.fields.find(fn);
                    if (fit != it->second.fields.end()) visit(fit->second.ty, structs);
                }
                return;
            }
        }
        // any non-float leaf (int/bool/ptr/slice) disqualifies HFA
        pure = false;
    }
    void finish() {
        ok = pure && count >= 1 && count <= 4;
    }
};

} // namespace

bool is_hfa(const Type* ty, const StructLayoutTable* structs,
            uint8_t& member_count, bool& is_f32) {
    if (!ty) return false;
    // HFA only applies to composites (struct or fixed array) of floats.
    if (ty->is_float()) { member_count = 1; is_f32 = (ty->prim == Prim::F32); return false; }
    if (!is_byvalue_struct(ty) && ty->array_len == 0) return false;
    HfaProbe p;
    p.visit(ty, structs);
    p.finish();
    if (p.ok) { member_count = p.count; is_f32 = p.is_f32; return true; }
    return false;
}

Aapcs64ArgClass classify_aapcs64_arg(const Type* ty, const StructLayoutTable* structs,
                                     Aapcs64State& st, unsigned flags) {
    Aapcs64ArgClass c;
    c.type = ty;
    c.byte_size = value_bytes_local(ty, structs);
    if (!ty || ty->is_void()) {
        return c;  // void arg: no slots
    }
    const bool native = (flags & kAapcs64Native) != 0;
    const bool apple = (flags & kAapcs64Apple) != 0;
    // Place the whole argument on the stack at the NSAA. `bytes` is the memory
    // size of the item; the slot is rounded up to a multiple of 8 (AAPCS64
    // C.4/C.12 stacked size). `packed_ok` is false for a sub-8-byte scalar or a
    // composite that is not a multiple of 8 bytes: Apple arm64 does not pad
    // those to 8, so a C native callee cannot be matched there.
    auto to_stack = [&](int32_t bytes, bool packed_ok) {
        if (apple && native && !packed_ok)
            throw std::runtime_error(
                "aapcs64: Apple arm64 packs stack arguments at natural size (no 8-byte slots); "
                "a stacked narrow/odd-sized argument to a native is not supported (pass it in "
                "x0-x7/v0-v7 or widen it to 64 bits)");
        c.on_stack = true;
        c.stack_off = st.stack;
        c.stack_size = (bytes + 7) & ~7;
        if (c.stack_size < 8) c.stack_size = 8;
        if (int64_t(st.stack) + c.stack_size > INT32_MAX)
            throw std::runtime_error("aapcs64: stack argument area overflows int32");
        st.stack += c.stack_size;
    };
    // scalar float -> v[NSRN] (C.1), else the stack (C.3/C.5: widened to 8 bytes)
    if (ty->is_float()) {
        const bool f32 = (ty->prim == Prim::F32);
        if (st.fp < 8) {
            Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::FpReg; s.reg_index = st.fp++;
            s.is_f32 = f32; s.width_bytes = f32 ? 4 : 8;
            c.slots.push_back(s);
        } else {
            to_stack(f32 ? 4 : 8, /*packed_ok=*/!f32);
        }
        return c;
    }
    // slice / lambda -> a 16-byte composite {ptr,len} = 2 GP words
    if (ty->is_slice || ty->is_lambda) {
        if (st.gp + 2 <= 8) {
            Aapcs64Slot p; p.kind = Aapcs64Slot::Kind::GpReg; p.reg_index = st.gp;     p.width_bytes = 8;
            Aapcs64Slot l; l.kind = Aapcs64Slot::Kind::GpReg; l.reg_index = st.gp + 1; l.width_bytes = 8;
            c.slots.push_back(p); c.slots.push_back(l);
            st.gp += 2;
        } else if (native && st.gp == 7) {
            // A C native declares {ptr,len} as two integer parameters: ptr in
            // x7, len is the next integer argument, which is stacked (NGRN = 8).
            Aapcs64Slot p; p.kind = Aapcs64Slot::Kind::GpReg; p.reg_index = 7; p.width_bytes = 8;
            c.slots.push_back(p);
            st.gp = 8;
            c.split_tail = true;
            c.stack_off = st.stack;
            c.stack_size = 8;
            st.stack += 8;
        } else {
            st.gp = 8;  // C.13 (NGRN = 8): the composite does not fit, it goes whole to the stack
            to_stack(16, true);
        }
        return c;
    }
    // composite (by-value struct or fixed array); a handle is a scalar below
    if (is_byvalue_struct(ty) || ty->array_len > 0) {
        if (c.byte_size > 16) {
            // indirect: the caller allocates + passes a pointer as one integer word.
            c.indirect = true;
            if (st.gp < 8) {
                Aapcs64Slot ptr; ptr.kind = Aapcs64Slot::Kind::GpReg; ptr.reg_index = st.gp++; ptr.width_bytes = 8;
                c.slots.push_back(ptr);  // the pointer slot (the caller copies the bytes through it)
            } else {
                to_stack(8, true);       // the pointer in an 8-byte stack slot
            }
            return c;
        }
        // HFA? (1..4 identical floats) -> FP regs if they all fit
        uint8_t mc = 0; bool f32 = false;
        if (is_hfa(ty, structs, mc, f32)) {
            c.hfa_count = mc; c.is_f32_hfa = f32;
            if (st.fp + mc <= 8) {
                for (uint8_t i = 0; i < mc; ++i) {
                    Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::FpReg; s.reg_index = st.fp + i;
                    s.is_f32 = f32; s.width_bytes = f32 ? 4 : 8;
                    c.slots.push_back(s);
                }
                st.fp = uint8_t(st.fp + mc);
            } else {
                st.fp = 8;  // C.3: NSRN = 8, the whole HFA goes to the stack
                to_stack(c.byte_size, (c.byte_size % 8) == 0);
            }
            return c;
        }
        // non-HFA composite <=16B -> GP words (ceil(size/8), max 2)
        int32_t words = (c.byte_size + 7) / 8;
        if (words < 1) words = 1;
        if (words > 2) throw std::runtime_error("aapcs64: composite >16B but not indirect (internal)");
        if (st.gp + words <= 8) {
            for (int32_t i = 0; i < words; ++i) {
                Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::GpReg; s.reg_index = uint8_t(st.gp + i);
                s.width_bytes = (i + 1 == words && (c.byte_size % 8) != 0) ? (c.byte_size % 8) : 8;
                c.slots.push_back(s);
            }
            st.gp = uint8_t(st.gp + words);
        } else {
            st.gp = 8;  // C.13: not split across x7 and the stack
            to_stack(c.byte_size, (c.byte_size % 8) == 0);
        }
        return c;
    }
    // scalar int/bool/ptr/handle -> x[NGRN], else an 8-byte stack slot
    int32_t w = 8;
    switch (ty->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: w = 1; break;
    case Prim::I16: case Prim::U16: w = 2; break;
    case Prim::I32: case Prim::U32: w = 4; break;
    default: w = 8; break;
    }
    if (st.gp < 8) {
        Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::GpReg; s.reg_index = st.gp++;
        s.width_bytes = uint8_t(w);
        c.slots.push_back(s);
    } else {
        to_stack(w, w == 8);
    }
    return c;
}

// Register-only classification (the original API): throws if the argument
// does not fit the remaining registers. Does not advance the counts (the
// caller adds slots.size() / hfa_count itself).
Aapcs64ArgClass classify_aapcs64_arg(const Type* ty, const StructLayoutTable* structs,
                                     uint8_t gp_used, uint8_t fp_used) {
    Aapcs64State st; st.gp = gp_used; st.fp = fp_used;
    Aapcs64ArgClass c = classify_aapcs64_arg(ty, structs, st, 0u);
    if (c.on_stack)
        throw std::runtime_error("aapcs64: argument does not fit x0-x7/v0-v7 (stack args: use the Aapcs64State overload)");
    return c;
}

Aapcs64ArgClass classify_aapcs64_return(const Type* ty, const StructLayoutTable* structs) {
    Aapcs64ArgClass c;
    c.type = ty;
    c.byte_size = value_bytes_local(ty, structs);
    if (!ty || ty->is_void()) return c;
    if (ty->is_float()) {
        Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::FpReg; s.reg_index = 0;
        s.is_f32 = (ty->prim == Prim::F32); s.width_bytes = s.is_f32 ? 4 : 8;
        c.slots.push_back(s);
        return c;
    }
    if (ty->is_slice || ty->is_lambda) {
        // {ptr,len} returned in x0/x1
        Aapcs64Slot p; p.kind = Aapcs64Slot::Kind::GpReg; p.reg_index = 0; p.width_bytes = 8;
        Aapcs64Slot l; l.kind = Aapcs64Slot::Kind::GpReg; l.reg_index = 1; l.width_bytes = 8;
        c.slots.push_back(p); c.slots.push_back(l);
        return c;
    }
    if (is_byvalue_struct(ty) || ty->array_len > 0) {
        if (c.byte_size > 16) {
            // indirect return: dest ptr in x8 (the caller allocates). No return
            // slot in x0; the function writes through x8.
            c.indirect = true;
            return c;
        }
        uint8_t mc = 0; bool f32 = false;
        if (is_hfa(ty, structs, mc, f32)) {
            c.hfa_count = mc; c.is_f32_hfa = f32;
            for (uint8_t i = 0; i < mc; ++i) {
                Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::FpReg; s.reg_index = i;
                s.is_f32 = f32; s.width_bytes = f32 ? 4 : 8;
                c.slots.push_back(s);
            }
            return c;
        }
        int32_t words = (c.byte_size + 7) / 8;
        if (words < 1) words = 1;
        if (words > 2) { c.indirect = true; return c; }  // defensive
        for (int32_t i = 0; i < words; ++i) {
            Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::GpReg; s.reg_index = i;
            s.width_bytes = (i + 1 == words && (c.byte_size % 8) != 0) ? (c.byte_size % 8) : 8;
            c.slots.push_back(s);
        }
        return c;
    }
    // scalar int/bool/ptr -> x0
    Aapcs64Slot s; s.kind = Aapcs64Slot::Kind::GpReg; s.reg_index = 0;
    switch (ty->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: s.width_bytes = 1; break;
    case Prim::I16: case Prim::U16: s.width_bytes = 2; break;
    case Prim::I32: case Prim::U32: s.width_bytes = 4; break;
    default: s.width_bytes = 8; break;
    }
    c.slots.push_back(s);
    return c;
}

} // namespace ember
