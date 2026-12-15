// src/sysv_x64_classify.cpp — SysV AMD64 psABI (§3.2.3) classifier impl.
#include "sysv_x64_classify.hpp"
#include <algorithm>
#include <climits>
#include <stdexcept>

namespace ember {

namespace {

enum class EbClass : uint8_t {
    NoClass = 0,
    Integer = 1,
    Sse     = 2,
    Memory  = 3,
};

EbClass merge_eb(EbClass a, EbClass b) {
    if (a == b) return a;
    if (a == EbClass::NoClass) return b;
    if (b == EbClass::NoClass) return a;
    if (a == EbClass::Memory || b == EbClass::Memory) return EbClass::Memory;
    if (a == EbClass::Integer || b == EbClass::Integer) return EbClass::Integer;
    return EbClass::Sse;
}

// Mirror TC5 / F32: only Prim::Void + struct_name (no slice/lambda/fn_handle/array)
// is a by-value struct. Opaque host handles carry Prim::I64 + struct_name.
bool is_byvalue_struct(const Type* t, const StructLayoutTable* structs) {
    return t && structs && t->prim == Prim::Void && !t->struct_name.empty() &&
           !t->is_slice && !t->is_lambda && !t->is_fn_handle && t->array_len == 0 &&
           structs->count(t->struct_name) != 0;
}

int32_t value_bytes_sysv(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0) {
        int64_t total = int64_t(t->array_len) * int64_t(value_bytes_sysv(t->elem.get(), structs));
        if (total < 0 || total > int64_t(INT32_MAX))
            throw std::runtime_error("sysv_x64: aggregate size overflows int32");
        return int32_t(total);
    }
    if (is_byvalue_struct(t, structs)) {
        return structs->find(t->struct_name)->second.size;
    }
    switch (t->prim) {
    case Prim::Void: return 0;
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

struct AggregateProbe {
    EbClass eb[2] = {EbClass::NoClass, EbClass::NoClass};
    bool force_memory = false;

    void add_leaf(int64_t off, int32_t width, EbClass cls) {
        if (force_memory) return;
        if (width <= 0 || off < 0 || off + width > 16) {
            force_memory = true;
            return;
        }
        // SysV AMD64 psABI §3.2.3: any unaligned field forces the ENTIRE
        // aggregate to MEMORY (verified against Linux GCC/Clang packed structs).
        if ((off % width) != 0) {
            force_memory = true;
            return;
        }
        int idx0 = int(off / 8);
        int idx1 = int((off + width - 1) / 8);
        if (idx0 > 1 || idx1 > 1) {
            force_memory = true;
            return;
        }
        eb[idx0] = merge_eb(eb[idx0], cls);
        if (idx1 != idx0) eb[idx1] = merge_eb(eb[idx1], cls);
    }

    void visit(const Type* t, const StructLayoutTable* structs, int64_t base_off, int depth = 0) {
        if (force_memory || !t) return;
        if (depth > 64) { force_memory = true; return; }
        if (t->is_slice || t->is_lambda) {
            add_leaf(base_off, 8, EbClass::Integer);
            add_leaf(base_off + 8, 8, EbClass::Integer);
            return;
        }
        if (t->array_len > 0) {
            int32_t elem_sz = value_bytes_sysv(t->elem.get(), structs);
            if (elem_sz == 0) return;
            for (uint32_t i = 0; i < t->array_len && !force_memory; ++i) {
                visit(t->elem.get(), structs, base_off + int64_t(i) * elem_sz, depth + 1);
            }
            return;
        }
        if (is_byvalue_struct(t, structs)) {
            const StructLayout& lay = structs->find(t->struct_name)->second;
            for (const auto& fname : lay.field_names) {
                auto fit = lay.fields.find(fname);
                if (fit != lay.fields.end()) {
                    visit(fit->second.ty, structs, base_off + fit->second.offset, depth + 1);
                }
            }
            return;
        }
        if (t->is_float()) {
            int32_t w = (t->prim == Prim::F32) ? 4 : 8;
            add_leaf(base_off, w, EbClass::Sse);
            return;
        }
        if (t->prim == Prim::Void && t->struct_name.empty() && !t->is_fn_handle) {
            return;
        }
        int32_t w = value_bytes_sysv(t, structs);
        add_leaf(base_off, w, EbClass::Integer);
    }
};

// Classify a <=16B aggregate into 1 or 2 eightbytes. Returns false if MEMORY.
bool classify_aggregate_eightbytes(const Type* ty, const StructLayoutTable* structs,
                                   int32_t byte_size, EbClass out_eb[2], int& out_count) {
    if (byte_size <= 0 || byte_size > 16) return false;
    AggregateProbe probe;
    probe.visit(ty, structs, 0);
    if (probe.force_memory || probe.eb[0] == EbClass::Memory || probe.eb[1] == EbClass::Memory)
        return false;
    int n_eb = (byte_size + 7) / 8;
    // Defensive: every active eightbyte must have a non-NoClass class.
    for (int i = 0; i < n_eb; ++i) {
        if (probe.eb[i] == EbClass::NoClass) return false;
        out_eb[i] = probe.eb[i];
    }
    out_count = n_eb;
    return true;
}

int32_t round8(int32_t n) { return (n + 7) & ~7; }

} // namespace

SysVArgClass classify_sysv_arg(const Type* ty, const StructLayoutTable* structs,
                               SysVRegState& state) {
    SysVArgClass c;
    // Untyped ThinIR operand -> default 8-byte GP scalar.
    if (!ty) {
        c.byte_size = 8;
        if (state.gp_used < 6) {
            c.kind = SysVArgClass::Kind::DirectRegs;
            c.slots.push_back({SysVSlot::Kind::GpReg, state.gp_used++, 0, 8});
        } else {
            c.kind = SysVArgClass::Kind::Memory;
            c.stack_offset = state.stack_bytes;
            c.stack_size = 8;
            state.stack_bytes += 8;
        }
        return c;
    }

    const bool is_struct = is_byvalue_struct(ty, structs);
    const bool is_agg = is_struct || (ty->array_len > 0);

    if (!is_agg && ty->is_void()) {
        c.kind = SysVArgClass::Kind::ZeroSize;
        c.byte_size = 0;
        return c;
    }

    c.byte_size = value_bytes_sysv(ty, structs);

    // Slice / lambda -> 2 independent GP words (matches C++ `(ptr, len)`).
    if (ty->is_slice || ty->is_lambda) {
        c.kind = SysVArgClass::Kind::PairWords;
        for (int w = 0; w < 2; ++w) {
            if (state.gp_used < 6) {
                c.pair[w].in_reg = true;
                c.pair[w].reg_index = state.gp_used++;
                c.pair[w].stack_offset = 0;
            } else {
                c.pair[w].in_reg = false;
                c.pair[w].reg_index = 0;
                c.pair[w].stack_offset = state.stack_bytes;
                state.stack_bytes += 8;
            }
        }
        return c;
    }

    // By-value struct or fixed array.
    if (is_agg) {
        if (c.byte_size == 0) {
            c.kind = SysVArgClass::Kind::ZeroSize;
            return c;
        }
        EbClass eb[2] = {EbClass::NoClass, EbClass::NoClass};
        int n_eb = 0;
        if (c.byte_size <= 16 && classify_aggregate_eightbytes(ty, structs, c.byte_size, eb, n_eb)) {
            uint8_t need_gp = 0, need_fp = 0;
            for (int i = 0; i < n_eb; ++i) {
                if (eb[i] == EbClass::Integer) ++need_gp;
                else if (eb[i] == EbClass::Sse) ++need_fp;
            }
            // All-or-nothing register allocation (SysV psABI §3.2.3).
            if (state.gp_used + need_gp <= 6 && state.fp_used + need_fp <= 8) {
                c.kind = SysVArgClass::Kind::DirectRegs;
                for (int i = 0; i < n_eb; ++i) {
                    int32_t off = i * 8;
                    uint8_t width = uint8_t(std::min<int32_t>(8, c.byte_size - off));
                    if (eb[i] == EbClass::Integer) {
                        c.slots.push_back({SysVSlot::Kind::GpReg, state.gp_used++, off, width});
                    } else {
                        c.slots.push_back({SysVSlot::Kind::FpReg, state.fp_used++, off, width});
                    }
                }
                return c;
            }
        }
        // MEMORY (size > 16, unaligned field, or insufficient registers -> full rollback).
        c.kind = SysVArgClass::Kind::Memory;
        c.stack_offset = state.stack_bytes;
        c.stack_size = round8(c.byte_size);
        state.stack_bytes += c.stack_size;
        return c;
    }

    // Scalar float (f32 / f64).
    if (ty->is_float()) {
        uint8_t w = (ty->prim == Prim::F32) ? 4 : 8;
        if (state.fp_used < 8) {
            c.kind = SysVArgClass::Kind::DirectRegs;
            c.slots.push_back({SysVSlot::Kind::FpReg, state.fp_used++, 0, w});
        } else {
            c.kind = SysVArgClass::Kind::Memory;
            c.stack_offset = state.stack_bytes;
            c.stack_size = 8;
            state.stack_bytes += 8;
        }
        return c;
    }

    // Scalar integer / bool / handle / fn handle.
    uint8_t w = uint8_t(c.byte_size > 0 ? c.byte_size : 8);
    if (state.gp_used < 6) {
        c.kind = SysVArgClass::Kind::DirectRegs;
        c.slots.push_back({SysVSlot::Kind::GpReg, state.gp_used++, 0, w});
    } else {
        c.kind = SysVArgClass::Kind::Memory;
        c.stack_offset = state.stack_bytes;
        c.stack_size = 8;
        state.stack_bytes += 8;
    }
    return c;
}

SysVRetClass classify_sysv_return(const Type* ty, const StructLayoutTable* structs) {
    SysVRetClass r;
    if (!ty) {
        r.kind = SysVRetClass::Kind::ZeroSize;
        return r;
    }

    const bool is_struct = is_byvalue_struct(ty, structs);
    const bool is_agg = is_struct || (ty->array_len > 0);

    if (!is_agg && ty->is_void()) {
        r.kind = SysVRetClass::Kind::ZeroSize;
        return r;
    }

    r.byte_size = value_bytes_sysv(ty, structs);

    if (ty->is_slice || ty->is_lambda) {
        r.kind = SysVRetClass::Kind::DirectRegs;
        r.slots.push_back({SysVSlot::Kind::GpReg, 0, 0, 8}); // rax
        r.slots.push_back({SysVSlot::Kind::GpReg, 1, 8, 8}); // rdx
        return r;
    }

    if (is_agg) {
        if (r.byte_size == 0) {
            r.kind = SysVRetClass::Kind::ZeroSize;
            return r;
        }
        EbClass eb[2] = {EbClass::NoClass, EbClass::NoClass};
        int n_eb = 0;
        if (r.byte_size <= 16 && classify_aggregate_eightbytes(ty, structs, r.byte_size, eb, n_eb)) {
            r.kind = SysVRetClass::Kind::DirectRegs;
            uint8_t gp_idx = 0, fp_idx = 0;
            for (int i = 0; i < n_eb; ++i) {
                int32_t off = i * 8;
                uint8_t width = uint8_t(std::min<int32_t>(8, r.byte_size - off));
                if (eb[i] == EbClass::Integer) {
                    r.slots.push_back({SysVSlot::Kind::GpReg, gp_idx++, off, width});
                } else {
                    r.slots.push_back({SysVSlot::Kind::FpReg, fp_idx++, off, width});
                }
            }
            return r;
        }
        r.kind = SysVRetClass::Kind::IndirectRdi;
        return r;
    }

    if (ty->is_float()) {
        r.kind = SysVRetClass::Kind::DirectRegs;
        uint8_t w = (ty->prim == Prim::F32) ? 4 : 8;
        r.slots.push_back({SysVSlot::Kind::FpReg, 0, 0, w}); // xmm0
        return r;
    }

    r.kind = SysVRetClass::Kind::DirectRegs;
    uint8_t w = uint8_t(r.byte_size > 0 ? r.byte_size : 8);
    r.slots.push_back({SysVSlot::Kind::GpReg, 0, 0, w}); // rax
    return r;
}

} // namespace ember
