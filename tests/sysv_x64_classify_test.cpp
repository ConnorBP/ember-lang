// tests/sysv_x64_classify_test.cpp — Unit tests for SysV AMD64 psABI §3.2.3
// argument and return classifier (src/sysv_x64_classify.{hpp,cpp}).
#include "sysv_x64_classify.hpp"
#include <cstdio>
#include <memory>

using namespace ember;

static int g_pass = 0, g_fail = 0;
static void ck(bool cond, const char* msg) {
    if (cond) { ++g_pass; }
    else { ++g_fail; std::printf("FAIL: %s\n", msg); }
}

static Type make_struct_ty(const char* name) {
    Type t;
    t.prim = Prim::Void;
    t.struct_name = name;
    return t;
}

static void add_field(StructLayout& lay, const char* name, int32_t off, const Type* ty) {
    lay.field_names.push_back(name);
    StructFieldLayout fl;
    fl.offset = off;
    fl.ty = ty;
    lay.fields[name] = fl;
}

int main() {
    StructLayoutTable structs;
    Type t_u8  = make_prim(Prim::U8);
    Type t_i32 = make_prim(Prim::I32);
    Type t_i64 = make_prim(Prim::I64);
    Type t_f32 = make_prim(Prim::F32);
    Type t_f64 = make_prim(Prim::F64);
    Type t_void = make_prim(Prim::Void);

    // 1. Pair8 { i32 a; i32 b; } = 8B -> 1 GP
    {
        StructLayout l; l.size = 8;
        add_field(l, "a", 0, &t_i32);
        add_field(l, "b", 4, &t_i32);
        structs["Pair8"] = l;
    }
    // 2. Unaligned { u8 tag; i32 val; } = 5B (packed) -> MEMORY
    {
        StructLayout l; l.size = 5;
        add_field(l, "tag", 0, &t_u8);
        add_field(l, "val", 1, &t_i32);
        structs["Unaligned"] = l;
    }
    // 3. V3 { f32 x, y, z; } = 12B -> 2 SSE (8B + 4B)
    {
        StructLayout l; l.size = 12;
        add_field(l, "x", 0, &t_f32);
        add_field(l, "y", 4, &t_f32);
        add_field(l, "z", 8, &t_f32);
        structs["V3"] = l;
    }
    // 4. Mix1 { i32 i; f32 f; } = 8B -> 1 GP (Integer + Sse => Integer)
    {
        StructLayout l; l.size = 8;
        add_field(l, "i", 0, &t_i32);
        add_field(l, "f", 4, &t_f32);
        structs["Mix1"] = l;
    }
    // 5. Mix2 { f64 d; i64 i; } = 16B -> SSE + GP
    {
        StructLayout l; l.size = 16;
        add_field(l, "d", 0, &t_f64);
        add_field(l, "i", 8, &t_i64);
        structs["Mix2"] = l;
    }
    // 6. Empty {} = 0B -> ZeroSize
    {
        StructLayout l; l.size = 0;
        structs["Empty"] = l;
    }
    // 7. Big24 { i64 a, b, c; } = 24B -> MEMORY / IndirectRdi
    {
        StructLayout l; l.size = 24;
        add_field(l, "a", 0, &t_i64);
        add_field(l, "b", 8, &t_i64);
        add_field(l, "c", 16, &t_i64);
        structs["Big24"] = l;
    }
    // 8. Pair16 { i64 a, b; } = 16B -> 2 GP
    {
        StructLayout l; l.size = 16;
        add_field(l, "a", 0, &t_i64);
        add_field(l, "b", 8, &t_i64);
        structs["Pair16"] = l;
    }

    Type ty_pair8 = make_struct_ty("Pair8");
    Type ty_unaligned = make_struct_ty("Unaligned");
    Type ty_v3 = make_struct_ty("V3");
    Type ty_mix1 = make_struct_ty("Mix1");
    Type ty_mix2 = make_struct_ty("Mix2");
    Type ty_empty = make_struct_ty("Empty");
    Type ty_big24 = make_struct_ty("Big24");
    Type ty_pair16 = make_struct_ty("Pair16");

    // Pair8
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_pair8, &structs, st);
        ck(a.kind == SysVArgClass::Kind::DirectRegs && a.slots.size() == 1 &&
           a.slots[0].kind == SysVSlot::Kind::GpReg && a.slots[0].reg_index == 0 &&
           a.slots[0].byte_width == 8 && st.gp_used == 1 && st.fp_used == 0,
           "Pair8 arg -> 1 GP (rdi)");
        auto r = classify_sysv_return(&ty_pair8, &structs);
        ck(r.kind == SysVRetClass::Kind::DirectRegs && r.slots.size() == 1 &&
           r.slots[0].kind == SysVSlot::Kind::GpReg && r.slots[0].reg_index == 0,
           "Pair8 ret -> 1 GP (rax)");
    }

    // Packed unaligned struct -> MEMORY / IndirectRdi
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_unaligned, &structs, st);
        ck(a.kind == SysVArgClass::Kind::Memory && a.stack_offset == 0 && a.stack_size == 8 &&
           st.gp_used == 0 && st.stack_bytes == 8,
           "Unaligned packed struct arg -> MEMORY (0 GP consumed)");
        auto next = classify_sysv_arg(&t_i64, &structs, st);
        ck(next.kind == SysVArgClass::Kind::DirectRegs && next.slots[0].reg_index == 0,
           "i64 after Unaligned still gets rdi");
        auto r = classify_sysv_return(&ty_unaligned, &structs);
        ck(r.kind == SysVRetClass::Kind::IndirectRdi,
           "Unaligned packed struct ret -> IndirectRdi");
    }

    // V3 {f32, f32, f32} = 12B -> 2 SSE (8B + 4B)
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_v3, &structs, st);
        ck(a.kind == SysVArgClass::Kind::DirectRegs && a.slots.size() == 2 &&
           a.slots[0].kind == SysVSlot::Kind::FpReg && a.slots[0].reg_index == 0 && a.slots[0].byte_width == 8 &&
           a.slots[1].kind == SysVSlot::Kind::FpReg && a.slots[1].reg_index == 1 && a.slots[1].byte_width == 4 &&
           st.gp_used == 0 && st.fp_used == 2,
           "V3 arg -> xmm0(8B) + xmm1(4B)");
        auto r = classify_sysv_return(&ty_v3, &structs);
        ck(r.kind == SysVRetClass::Kind::DirectRegs && r.slots.size() == 2 &&
           r.slots[0].kind == SysVSlot::Kind::FpReg && r.slots[0].reg_index == 0 && r.slots[0].byte_width == 8 &&
           r.slots[1].kind == SysVSlot::Kind::FpReg && r.slots[1].reg_index == 1 && r.slots[1].byte_width == 4,
           "V3 ret -> xmm0(8B) + xmm1(4B)");
    }

    // Mix1 {i32, f32} -> single GP
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_mix1, &structs, st);
        ck(a.kind == SysVArgClass::Kind::DirectRegs && a.slots.size() == 1 &&
           a.slots[0].kind == SysVSlot::Kind::GpReg && a.slots[0].reg_index == 0 &&
           st.gp_used == 1 && st.fp_used == 0,
           "Mix1 {i32, f32} arg -> 1 GP (Integer dominates Sse)");
    }

    // Mix2 {f64, i64} -> SSE + GP
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_mix2, &structs, st);
        ck(a.kind == SysVArgClass::Kind::DirectRegs && a.slots.size() == 2 &&
           a.slots[0].kind == SysVSlot::Kind::FpReg && a.slots[0].reg_index == 0 && a.slots[0].byte_offset == 0 &&
           a.slots[1].kind == SysVSlot::Kind::GpReg && a.slots[1].reg_index == 0 && a.slots[1].byte_offset == 8 &&
           st.gp_used == 1 && st.fp_used == 1,
           "Mix2 {f64, i64} arg -> xmm0 + rdi");
        auto r = classify_sysv_return(&ty_mix2, &structs);
        ck(r.kind == SysVRetClass::Kind::DirectRegs && r.slots.size() == 2 &&
           r.slots[0].kind == SysVSlot::Kind::FpReg && r.slots[0].reg_index == 0 &&
           r.slots[1].kind == SysVSlot::Kind::GpReg && r.slots[1].reg_index == 0,
           "Mix2 {f64, i64} ret -> xmm0 + rax");
    }

    // Empty struct -> ZeroSize
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_empty, &structs, st);
        ck(a.kind == SysVArgClass::Kind::ZeroSize && st.gp_used == 0 && st.fp_used == 0 && st.stack_bytes == 0,
           "Empty struct arg -> ZeroSize (0 GP, 0 FP, 0 stack)");
        auto next = classify_sysv_arg(&t_i64, &structs, st);
        ck(next.kind == SysVArgClass::Kind::DirectRegs && next.slots[0].reg_index == 0,
           "i64 after Empty still gets rdi");
        auto r = classify_sysv_return(&ty_empty, &structs);
        ck(r.kind == SysVRetClass::Kind::ZeroSize, "Empty struct ret -> ZeroSize");
    }

    // >16B struct -> MEMORY / IndirectRdi
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&ty_big24, &structs, st);
        ck(a.kind == SysVArgClass::Kind::Memory && a.stack_size == 24 && st.gp_used == 0 && st.stack_bytes == 24,
           "Big24 arg -> MEMORY (24B stack)");
        auto r = classify_sysv_return(&ty_big24, &structs);
        ck(r.kind == SysVRetClass::Kind::IndirectRdi, "Big24 ret -> IndirectRdi");
    }

    // All-or-nothing GP rollback (gp_used == 5, Pair16 needs 2 GP -> MEMORY, gp_used stays 5!)
    {
        SysVRegState st; st.gp_used = 5;
        auto a = classify_sysv_arg(&ty_pair16, &structs, st);
        ck(a.kind == SysVArgClass::Kind::Memory && a.stack_offset == 0 && a.stack_size == 16 && st.gp_used == 5,
           "Pair16 rollback when gp_used==5 -> entire struct on stack, gp_used unchanged");
        auto next = classify_sysv_arg(&t_i64, &structs, st);
        ck(next.kind == SysVArgClass::Kind::DirectRegs && next.slots[0].reg_index == 5 && st.gp_used == 6,
           "scalar i64 after rolled-back Pair16 gets r9 (reg_index 5)");
    }

    // All-or-nothing FP rollback (fp_used == 7, V3 needs 2 FP -> MEMORY, fp_used stays 7!)
    {
        SysVRegState st; st.fp_used = 7;
        auto a = classify_sysv_arg(&ty_v3, &structs, st);
        ck(a.kind == SysVArgClass::Kind::Memory && a.stack_offset == 0 && a.stack_size == 16 && st.fp_used == 7,
           "V3 rollback when fp_used==7 -> entire struct on stack, fp_used unchanged");
        auto next = classify_sysv_arg(&t_f64, &structs, st);
        ck(next.kind == SysVArgClass::Kind::DirectRegs && next.slots[0].reg_index == 7 && st.fp_used == 8,
           "scalar f64 after rolled-back V3 gets xmm7 (reg_index 7)");
    }

    // Slice with gp_used == 5 splits across r9 + stack (matches C++ `(ptr, len)`)
    {
        Type sl = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        SysVRegState st; st.gp_used = 5;
        auto a = classify_sysv_arg(&sl, &structs, st);
        ck(a.kind == SysVArgClass::Kind::PairWords &&
           a.pair[0].in_reg && a.pair[0].reg_index == 5 &&
           !a.pair[1].in_reg && a.pair[1].stack_offset == 0 &&
           st.gp_used == 6 && st.stack_bytes == 8,
           "slice with gp_used==5 -> ptr in r9, len on stack [rsp+0]");
    }

    // Opaque handle with same name as a registered struct -> 1 GP scalar (TC5)
    {
        Type handle; handle.prim = Prim::I64; handle.struct_name = "Big24";
        SysVRegState st;
        auto a = classify_sysv_arg(&handle, &structs, st);
        ck(a.kind == SysVArgClass::Kind::DirectRegs && a.slots.size() == 1 &&
           a.slots[0].kind == SysVSlot::Kind::GpReg && a.slots[0].reg_index == 0,
           "opaque handle named Big24 -> 1 GP scalar (not by-value struct)");
    }

    // Void
    {
        SysVRegState st;
        auto a = classify_sysv_arg(&t_void, &structs, st);
        ck(a.kind == SysVArgClass::Kind::ZeroSize, "void arg -> ZeroSize");
        auto r = classify_sysv_return(&t_void, &structs);
        ck(r.kind == SysVRetClass::Kind::ZeroSize, "void ret -> ZeroSize");
    }

    std::printf("sysv_x64_classify_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
