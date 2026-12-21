// tests/aapcs64_classify_test.cpp — unit tests for the AAPCS64 classifier.
// plan_MACOS_ARM64.md Phase 6c. Verifies scalar/slice/struct/HFA/indirect
// classification without executing any JIT code (pure logic test).
#include "aapcs64_classify.hpp"
#include "ast.hpp"
#include "sema.hpp"
#include <cstdio>
#include <memory>
#include <stdexcept>
using namespace ember;

static int g_fail = 0;
static void check(bool ok, const char* msg) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", msg);
    if (!ok) g_fail = 1;
}

static Type* make_scalar(Prim p) {
    Type t; t.prim = p; return new Type(t);  // leaked; test-only
}
// A BY-VALUE struct type is Prim::Void + a name (the parser's named-type
// marker that sema keeps for layout-table structs; bind_struct builds the
// same). Prim::I64 + a name is an opaque HANDLE (make_handle_type), which
// must never take a same-named struct's layout (TC5 / RV11, round 3).
static Type* make_struct_type(const char* name) {
    Type t; t.prim = Prim::Void; t.struct_name = name; return new Type(t);
}
static Type* make_handle_type(const char* name) {
    Type t; t.prim = Prim::I64; t.struct_name = name; return new Type(t);
}

int main() {
    StructLayoutTable structs;

    // struct Pair { a: i64; b: i64; }  size 16, align 1 (packed) -> 2 GP words
    StructLayout pair; pair.size = 16; pair.alignment = 1;
    pair.field_names = {"a", "b"};
    Type* i64t = make_scalar(Prim::I64);
    pair.fields["a"] = {i64t, 0};
    pair.fields["b"] = {i64t, 8};
    structs["Pair"] = pair;

    // struct Vec3 { x: f32; y: f32; z: f32; }  size 12 -> HFA (3 x f32) -> 3 FP regs
    StructLayout vec3; vec3.size = 12; vec3.alignment = 4;
    vec3.field_names = {"x", "y", "z"};
    Type* f32t = make_scalar(Prim::F32);
    vec3.fields["x"] = {f32t, 0};
    vec3.fields["y"] = {f32t, 4};
    vec3.fields["z"] = {f32t, 8};
    structs["Vec3"] = vec3;

    // struct Big { a: i64; b: i64; c: i64; }  size 24 -> indirect
    StructLayout big; big.size = 24; big.alignment = 1;
    big.field_names = {"a", "b", "c"};
    big.fields["a"] = {i64t, 0}; big.fields["b"] = {i64t, 8}; big.fields["c"] = {i64t, 16};
    structs["Big"] = big;

    // === AAPCS64 classifier boundary cases (audit M1) ===
    // Vec4 { x,y,z,w : f32 }  size 16 -> HFA 4xf32 (the MAX HFA count) -> 4 FP regs
    StructLayout vec4; vec4.size = 16; vec4.alignment = 4;
    vec4.field_names = {"x", "y", "z", "w"};
    vec4.fields["x"] = {f32t, 0}; vec4.fields["y"] = {f32t, 4};
    vec4.fields["z"] = {f32t, 8}; vec4.fields["w"] = {f32t, 12};
    structs["Vec4"] = vec4;

    // Vec5 { x,y,z,w,v : f32 }  size 20 -> NOT HFA (count 5 > 4) AND >16B -> indirect
    StructLayout vec5; vec5.size = 20; vec5.alignment = 4;
    vec5.field_names = {"x", "y", "z", "w", "v"};
    vec5.fields["x"] = {f32t, 0}; vec5.fields["y"] = {f32t, 4};
    vec5.fields["z"] = {f32t, 8};
    vec5.fields["w"] = {f32t, 12}; vec5.fields["v"] = {f32t, 16};
    structs["Vec5"] = vec5;

    // D2 { a,b : f64 }  size 16 -> HFA 2xf64 -> 2 FP regs (is_f32 == false)
    Type* f64t = make_scalar(Prim::F64);
    StructLayout d2; d2.size = 16; d2.alignment = 8;
    d2.field_names = {"a", "b"};
    d2.fields["a"] = {f64t, 0}; d2.fields["b"] = {f64t, 8};
    structs["D2"] = d2;

    // S17 { a: i64; b: i64; c: i8 }  size 17 -> just over 16B -> indirect
    StructLayout s17; s17.size = 17; s17.alignment = 1;
    s17.field_names = {"a", "b", "c"};
    Type* i8t = make_scalar(Prim::I8);
    s17.fields["a"] = {i64t, 0}; s17.fields["b"] = {i64t, 8}; s17.fields["c"] = {i8t, 16};
    structs["S17"] = s17;

    // S16x2 { a: i64; b: i64 }  size 16 exactly, non-HFA -> 2 GP words (boundary)
    StructLayout s16x2; s16x2.size = 16; s16x2.alignment = 1;
    s16x2.field_names = {"a", "b"};
    s16x2.fields["a"] = {i64t, 0}; s16x2.fields["b"] = {i64t, 8};
    structs["S16x2"] = s16x2;

    // Empty { }  size 0 -> no member slots (the classifier floors words to 1;
    // a zero-sized composite is an edge case — assert it does not crash +
    // records the expected classification the classifier produces).
    StructLayout empty_s; empty_s.size = 0; empty_s.alignment = 1;
    empty_s.field_names = {};
    structs["Empty"] = empty_s;

    // struct Mixed { x: f32; n: i64; }  size 12, mixed -> NOT HFA -> 2 GP words
    StructLayout mixed; mixed.size = 12; mixed.alignment = 1;
    mixed.field_names = {"x", "n"};
    mixed.fields["x"] = {f32t, 0}; mixed.fields["n"] = {i64t, 4};
    structs["Mixed"] = mixed;

    // scalar i64 -> 1 GP reg x0
    {
        auto c = classify_aapcs64_arg(i64t, &structs, 0, 0);
        check(c.slots.size() == 1 && c.slots[0].kind == Aapcs64Slot::Kind::GpReg
              && c.slots[0].reg_index == 0 && c.slots[0].width_bytes == 8,
              "scalar i64 -> 1 GP reg x0 (width 8)");
    }
    // scalar f32 -> 1 FP reg v0
    {
        auto c = classify_aapcs64_arg(f32t, &structs, 0, 0);
        check(c.slots.size() == 1 && c.slots[0].kind == Aapcs64Slot::Kind::FpReg
              && c.slots[0].reg_index == 0 && c.slots[0].is_f32,
              "scalar f32 -> 1 FP reg v0");
    }
    // slice -> 2 GP words x0, x1
    {
        Type* sl = new Type(); sl->prim = Prim::I64; sl->is_slice = true; sl->elem = std::make_shared<Type>(*i64t);
        auto c = classify_aapcs64_arg(sl, &structs, 0, 0);
        check(c.slots.size() == 2 && c.slots[0].kind == Aapcs64Slot::Kind::GpReg
              && c.slots[0].reg_index == 0 && c.slots[1].reg_index == 1,
              "slice -> 2 GP words x0, x1");
    }
    // Pair (16B, non-HFA) -> 2 GP words x0, x1
    {
        Type* pt = make_struct_type("Pair");
        auto c = classify_aapcs64_arg(pt, &structs, 0, 0);
        check(!c.indirect && c.slots.size() == 2
              && c.slots[0].kind == Aapcs64Slot::Kind::GpReg && c.slots[0].reg_index == 0
              && c.slots[1].kind == Aapcs64Slot::Kind::GpReg && c.slots[1].reg_index == 1,
              "Pair (16B non-HFA) -> 2 GP words x0, x1");
    }
    // Vec3 (HFA 3xf32) -> 3 FP regs v0, v1, v2
    {
        Type* vt = make_struct_type("Vec3");
        auto c = classify_aapcs64_arg(vt, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 3 && c.is_f32_hfa
              && c.slots.size() == 3
              && c.slots[0].kind == Aapcs64Slot::Kind::FpReg && c.slots[0].reg_index == 0
              && c.slots[1].reg_index == 1 && c.slots[2].reg_index == 2
              && c.slots[0].is_f32,
              "Vec3 (HFA 3xf32) -> 3 FP regs v0, v1, v2");
    }
    // Mixed (f32+i64, not pure HFA) -> 2 GP words
    {
        Type* mt = make_struct_type("Mixed");
        auto c = classify_aapcs64_arg(mt, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 0 && c.slots.size() == 2
              && c.slots[0].kind == Aapcs64Slot::Kind::GpReg,
              "Mixed (f32+i64, not HFA) -> 2 GP words");
    }
    // Big (24B) -> indirect (1 GP ptr slot)
    {
        Type* bt = make_struct_type("Big");
        auto c = classify_aapcs64_arg(bt, &structs, 0, 0);
        check(c.indirect && c.slots.size() == 1 && c.slots[0].kind == Aapcs64Slot::Kind::GpReg
              && c.slots[0].reg_index == 0,
              "Big (24B) -> indirect (ptr in x0)");
    }
    // GP + FP independent streams: f32 then i64 then f32 -> v0, x0, v1
    {
        auto c0 = classify_aapcs64_arg(f32t, &structs, 0, 0);
        auto c1 = classify_aapcs64_arg(i64t, &structs, 1, 1);  // gp_used=1 (after... actually f32 used fp not gp)
        // f32 consumes an FP reg, NOT a GP reg, so after arg0: gp_used=0, fp_used=1.
        // Reclassify arg1 with gp_used=0, fp_used=1:
        c1 = classify_aapcs64_arg(i64t, &structs, 0, 1);
        auto c2 = classify_aapcs64_arg(f32t, &structs, 1, 1);
        check(c0.slots[0].reg_index == 0 && c0.slots[0].kind == Aapcs64Slot::Kind::FpReg
              && c1.slots[0].reg_index == 0 && c1.slots[0].kind == Aapcs64Slot::Kind::GpReg
              && c2.slots[0].reg_index == 1 && c2.slots[0].kind == Aapcs64Slot::Kind::FpReg,
              "independent streams: f32->v0, i64->x0, f32->v1");
    }
    // Return: Vec3 HFA -> 3 FP regs (v0,v1,v2)
    {
        Type* vt = make_struct_type("Vec3");
        auto c = classify_aapcs64_return(vt, &structs);
        check(!c.indirect && c.hfa_count == 3 && c.slots.size() == 3
              && c.slots[0].kind == Aapcs64Slot::Kind::FpReg,
              "return Vec3 (HFA) -> 3 FP regs");
    }
    // Return: Big -> indirect (x8)
    {
        Type* bt = make_struct_type("Big");
        auto c = classify_aapcs64_return(bt, &structs);
        check(c.indirect, "return Big (24B) -> indirect (x8 dest)");
    }

    // === AAPCS64 classifier boundary-case assertions (audit M1) ===
    // (a) Vec4 (4xf32 HFA — the MAX) -> 4 FP regs v0..v3, hfa_count==4, is_f32.
    {
        Type* vt = make_struct_type("Vec4");
        auto c = classify_aapcs64_arg(vt, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 4 && c.is_f32_hfa && c.slots.size() == 4
              && c.slots[0].kind == Aapcs64Slot::Kind::FpReg && c.slots[0].reg_index == 0
              && c.slots[1].reg_index == 1 && c.slots[2].reg_index == 2 && c.slots[3].reg_index == 3
              && c.slots[0].is_f32,
              "Vec4 (HFA 4xf32, the max) -> 4 FP regs v0..v3");
    }
    // (b) Vec5 (5xf32 — NOT HFA, count>4; AND size 20>16) -> indirect (1 GP ptr).
    {
        Type* vt = make_struct_type("Vec5");
        auto c = classify_aapcs64_arg(vt, &structs, 0, 0);
        check(c.indirect && c.hfa_count == 0 && c.slots.size() == 1
              && c.slots[0].kind == Aapcs64Slot::Kind::GpReg && c.slots[0].reg_index == 0,
              "Vec5 (5xf32, >4 members + >16B) -> indirect (ptr in x0)");
    }
    // (c) D2 (2xf64 HFA) -> 2 FP regs, is_f32 == false (f64 width).
    {
        Type* dt = make_struct_type("D2");
        auto c = classify_aapcs64_arg(dt, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 2 && !c.is_f32_hfa && c.slots.size() == 2
              && c.slots[0].kind == Aapcs64Slot::Kind::FpReg && c.slots[0].reg_index == 0
              && c.slots[1].reg_index == 1 && !c.slots[0].is_f32 && c.slots[0].width_bytes == 8,
              "D2 (HFA 2xf64) -> 2 FP regs v0,v1 (f64 width)");
    }
    // (d) f32[3] array HFA -> 3 FP regs (array of identical floats is an HFA).
    {
        Type* arr = new Type(); arr->prim = Prim::F32; arr->array_len = 3;
        arr->elem = std::make_shared<Type>(*f32t);
        auto c = classify_aapcs64_arg(arr, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 3 && c.is_f32_hfa && c.slots.size() == 3
              && c.slots[0].kind == Aapcs64Slot::Kind::FpReg && c.slots[0].reg_index == 0
              && c.slots[1].reg_index == 1 && c.slots[2].reg_index == 2,
              "f32[3] (array HFA) -> 3 FP regs v0,v1,v2");
    }
    // (e) S17 (17B, just over 16) -> indirect.
    {
        Type* st = make_struct_type("S17");
        auto c = classify_aapcs64_arg(st, &structs, 0, 0);
        check(c.indirect && c.slots.size() == 1 && c.slots[0].kind == Aapcs64Slot::Kind::GpReg,
              "S17 (17B, just over 16) -> indirect");
    }
    // (f) S16x2 (16B exactly, non-HFA) -> 2 GP words (the <=16B boundary).
    {
        Type* st = make_struct_type("S16x2");
        auto c = classify_aapcs64_arg(st, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 0 && c.slots.size() == 2
              && c.slots[0].kind == Aapcs64Slot::Kind::GpReg && c.slots[0].reg_index == 0
              && c.slots[1].kind == Aapcs64Slot::Kind::GpReg && c.slots[1].reg_index == 1,
              "S16x2 (16B exactly, non-HFA) -> 2 GP words x0,x1");
    }
    // (g) >8 GP args: the 9th i64 arg (gp_used==8) must throw std::runtime_error.
    {
        bool threw = false;
        try {
            (void)classify_aapcs64_arg(i64t, &structs, 8, 0);  // gp_used=8 -> x8 OOB
        } catch (const std::runtime_error&) { threw = true; }
        check(threw, ">8 GP args: 9th i64 (gp_used==8) throws std::runtime_error");
    }
    // (h) >8 FP args: the 9th f32 arg (fp_used==8) must throw std::runtime_error.
    {
        bool threw = false;
        try {
            (void)classify_aapcs64_arg(f32t, &structs, 0, 8);  // fp_used=8 -> v8 OOB
        } catch (const std::runtime_error&) { threw = true; }
        check(threw, ">8 FP args: 9th f32 (fp_used==8) throws std::runtime_error");
    }
    // (i) Empty struct (size 0): must not crash; the classifier floors a
    //     zero-sized non-HFA composite to 1 GP word. Assert that stable
    //     behavior (the documented staging: a 0-byte composite is an edge case
    //     the classifier handles without faulting).
    {
        Type* et = make_struct_type("Empty");
        auto c = classify_aapcs64_arg(et, &structs, 0, 0);
        check(!c.indirect && c.hfa_count == 0 && c.slots.size() == 1
              && c.slots[0].kind == Aapcs64Slot::Kind::GpReg && c.slots[0].reg_index == 0,
              "Empty struct (size 0) -> 1 GP word (no crash, floors to 1 word)");
    }

    // (j) HFA member counter must not wrap: f32[260] (260 floats, uint8_t
    //     260 -> 4 before the fix) is NOT an HFA (and is >16B -> indirect).
    {
        auto f32sp = std::make_shared<Type>(*f32t);
        Type* arr = new Type(make_array(f32sp, 260));
        uint8_t mc = 0; bool f32 = false;
        check(!is_hfa(arr, &structs, mc, f32), "f32[260] is not an HFA (counter does not wrap)");
        auto c = classify_aapcs64_arg(arr, &structs, 0, 0);
        check(c.indirect && c.hfa_count == 0, "f32[260] arg -> indirect, not a bogus 4-member HFA");
        Type* arr5 = new Type(make_array(f32sp, 5));
        check(!is_hfa(arr5, &structs, mc, f32), "f32[5] is not an HFA");
        Type* arr4 = new Type(make_array(f32sp, 4));
        check(is_hfa(arr4, &structs, mc, f32) && mc == 4 && f32, "f32[4] is a 4-member f32 HFA");
    }
    // (k) Aggregate size overflow: i64[0x40000000] (8 GiB) must not wrap the
    //     int32 size computation; it throws instead of misclassifying.
    {
        auto i64sp = std::make_shared<Type>(*i64t);
        Type* huge = new Type(make_array(i64sp, 0x40000000u));
        bool threw = false;
        try { (void)classify_aapcs64_arg(huge, &structs, 0, 0); }
        catch (const std::runtime_error&) { threw = true; }
        check(threw, "i64[2^30] size overflow throws (no int32 wrap)");
    }

    // (l) TC5 / RV11 (round 3): an opaque handle (Prim::I64 + a name) is one
    //     GP word wherever it appears, even when a by-value struct of the
    //     same name is in the layout table. The classifier used to resolve
    //     layouts by struct_name alone, so a handle nested in a fixed-array
    //     element or a struct field took the struct's size / HFA-ness.
    {
        Type* hp = make_handle_type("Pair");     // Pair = {i64, i64} (16 B)
        auto c0 = classify_aapcs64_arg(hp, &structs, 0, 0);
        check(c0.byte_size == 8 && c0.slots.size() == 1 && !c0.indirect &&
                  c0.slots[0].kind == Aapcs64Slot::Kind::GpReg && c0.slots[0].width_bytes == 8,
              "handle named like a 16-byte struct -> 8 bytes, 1 GP word");
        auto hpsp = std::make_shared<Type>(*hp);
        Type* harr = new Type(make_array(hpsp, 1));   // <handle Pair>[1]
        auto c1 = classify_aapcs64_arg(harr, &structs, 0, 0);
        check(c1.byte_size == 8 && c1.slots.size() == 1 && c1.hfa_count == 0 && !c1.indirect,
              "<handle Pair>[1] -> 8 bytes, 1 GP word (was 16 bytes / 2 words: the next arg read x2)");
        auto c1b = classify_aapcs64_arg(harr, &structs, 0, 0);
        auto next = classify_aapcs64_arg(i64t, &structs, uint8_t(c1b.slots.size()), 0);
        check(next.slots.size() == 1 && next.slots[0].reg_index == 1,
              "the i64 after <handle Pair>[1] is in x1");
        auto r1 = classify_aapcs64_return(harr, &structs);
        check(r1.byte_size == 8 && r1.slots.size() == 1 && !r1.indirect,
              "<handle Pair>[1] return -> 8 bytes in x0");

        // struct S { h: <handle PairF> } with PairF = {f64, f64}: S is 8
        // bytes of integer data, not a 2-member f64 HFA.
        StructLayout pairf; pairf.size = 16; pairf.alignment = 8;
        pairf.field_names = {"a", "b"};
        Type* f64t = make_scalar(Prim::F64);
        pairf.fields["a"] = {f64t, 0}; pairf.fields["b"] = {f64t, 8};
        structs["PairF"] = pairf;
        StructLayout sh; sh.size = 8; sh.alignment = 8;
        sh.field_names = {"h"};
        sh.fields["h"] = {make_handle_type("PairF"), 0};
        structs["SH"] = sh;
        Type* sht = make_struct_type("SH");
        uint8_t mc = 0; bool f32 = false;
        check(!is_hfa(sht, &structs, mc, f32), "struct { h: <handle PairF> } is not an HFA");
        auto c2 = classify_aapcs64_arg(sht, &structs, 0, 0);
        check(c2.byte_size == 8 && c2.hfa_count == 0 && c2.slots.size() == 1 &&
                  c2.slots[0].kind == Aapcs64Slot::Kind::GpReg,
              "struct { h: <handle PairF> } -> 1 GP word (was a 2 x f64 HFA in v0/v1)");
        Type* hv = make_handle_type("Vec3");
        check(!is_hfa(hv, &structs, mc, f32), "a handle named like an HFA struct is not an HFA");
        // Controls: the by-value struct of the same name keeps its layout.
        auto cp = classify_aapcs64_arg(make_struct_type("Pair"), &structs, 0, 0);
        check(cp.byte_size == 16 && cp.slots.size() == 2, "(control) by-value Pair -> 16 bytes, 2 GP words");
        auto pairsp = std::make_shared<Type>(*make_struct_type("PairF"));
        Type* parr = new Type(make_array(pairsp, 1));
        check(is_hfa(parr, &structs, mc, f32) && mc == 2 && !f32,
              "(control) PairF[1] (by-value elements) is a 2 x f64 HFA");
    }

    // === GA-PLAT-01: stack arguments (the Aapcs64State overload, AAPCS64 stage C) ===
    {
        Type* sl = new Type(); sl->prim = Prim::I64; sl->is_slice = true; sl->elem = std::make_shared<Type>(*i64t);
        Type* pairt = make_struct_type("Pair");
        Type* vec3t = make_struct_type("Vec3");
        Type* bigt = make_struct_type("Big");
        Type* i32t = make_scalar(Prim::I32);
        Type* boolt = make_scalar(Prim::Bool);
        Type* f64t = make_scalar(Prim::F64);

        // 1. i64 x 12: the first 8 in x0-x7, then 8-byte slots at 0, 8, 16, 24
        {
            Aapcs64State st; bool ok = true;
            for (int i = 0; i < 12; ++i) {
                auto c = classify_aapcs64_arg(i64t, &structs, st);
                if (i < 8) ok = ok && !c.on_stack && c.slots.size() == 1 && c.slots[0].reg_index == i;
                else ok = ok && c.on_stack && c.slots.empty() && c.stack_off == (i - 8) * 8 && c.stack_size == 8;
            }
            check(ok && st.gp == 8 && st.stack == 32, "12 x i64 -> x0-x7 then stack offsets 0,8,16,24");
        }
        // 2. slice at gp=7 straddles: the WHOLE slice goes to the stack, NGRN=8
        //    (C.13), so the following scalar is also stacked right after it.
        {
            Aapcs64State st; st.gp = 7;
            auto c = classify_aapcs64_arg(sl, &structs, st);
            check(c.on_stack && c.stack_off == 0 && c.stack_size == 16 && c.slots.empty() && st.gp == 8 && st.stack == 16,
                  "slice at gp=7 -> entirely on the stack (16 B), NGRN set to 8");
            auto d = classify_aapcs64_arg(i64t, &structs, st);
            check(d.on_stack && d.stack_off == 16 && st.stack == 24, "scalar after a straddling slice is stacked (NGRN stays 8)");
        }
        // 3. slice at gp=6 fits x6,x7
        {
            Aapcs64State st; st.gp = 6;
            auto c = classify_aapcs64_arg(sl, &structs, st);
            check(!c.on_stack && c.slots.size() == 2 && c.slots[1].reg_index == 7 && st.gp == 8 && st.stack == 0,
                  "slice at gp=6 -> x6,x7 (no stack)");
        }
        // 4. 16-byte Pair at gp=7 straddles -> stack; at gp=6 fits
        {
            Aapcs64State st; st.gp = 7;
            auto c = classify_aapcs64_arg(pairt, &structs, st);
            check(c.on_stack && c.stack_size == 16 && st.gp == 8, "Pair (2 words) at gp=7 -> whole struct on the stack");
            Aapcs64State s2; s2.gp = 6;
            auto d = classify_aapcs64_arg(pairt, &structs, s2);
            check(!d.on_stack && d.slots.size() == 2 && s2.gp == 8, "Pair at gp=6 -> x6,x7");
        }
        // 5. a 1-word struct at gp=7 still fits x7 (only 2-word composites straddle)
        {
            Type* s8 = make_struct_type("S8");
            StructLayout l; l.size = 8; l.alignment = 1; l.field_names = {"a"}; l.fields["a"] = {i64t, 0};
            structs["S8"] = l;
            Aapcs64State st; st.gp = 7;
            auto c = classify_aapcs64_arg(s8, &structs, st);
            check(!c.on_stack && c.slots.size() == 1 && c.slots[0].reg_index == 7 && st.gp == 8, "8-byte struct at gp=7 -> x7");
        }
        // 6. >16B Big: a pointer word, in a register or an 8-byte stack slot
        {
            Aapcs64State st; st.gp = 8;
            auto c = classify_aapcs64_arg(bigt, &structs, st);
            check(c.indirect && c.on_stack && c.stack_size == 8 && c.stack_off == 0 && c.byte_size == 24 && st.stack == 8,
                  "Big (24 B) with x0-x7 full -> pointer in an 8-byte stack slot");
        }
        // 7. floats: 9th/10th f64 stacked; the FP stream is independent of GP
        {
            Aapcs64State st; bool ok = true;
            for (int i = 0; i < 10; ++i) {
                auto c = classify_aapcs64_arg(f64t, &structs, st);
                if (i < 8) ok = ok && !c.on_stack && c.slots[0].kind == Aapcs64Slot::Kind::FpReg && c.slots[0].reg_index == i;
                else ok = ok && c.on_stack && c.stack_off == (i - 8) * 8;
            }
            auto g = classify_aapcs64_arg(i64t, &structs, st);   // a GP arg is still in x0
            check(ok && st.fp == 8 && !g.on_stack && g.slots[0].reg_index == 0, "10 x f64: v0-v7 then stack; the GP stream is independent");
        }
        // 8. f32 on the stack takes a full 8-byte slot (C.5)
        {
            Aapcs64State st; st.fp = 8;
            auto c = classify_aapcs64_arg(f32t, &structs, st);
            check(c.on_stack && c.stack_size == 8 && c.byte_size == 4 && st.stack == 8, "stacked f32 -> 8-byte slot (value in the low 4 bytes)");
        }
        // 9. an HFA that does not fit the remaining v regs -> stack, NSRN = 8
        {
            Aapcs64State st; st.fp = 6;
            auto c = classify_aapcs64_arg(vec3t, &structs, st);   // Vec3 = 3 x f32 (12 B)
            check(c.on_stack && c.hfa_count == 3 && c.stack_size == 16 && c.byte_size == 12 && st.fp == 8 && c.slots.empty(),
                  "Vec3 HFA at fp=6 -> stack (size 12 rounded to 16), NSRN set to 8");
            Aapcs64State s2; s2.fp = 5;
            auto d = classify_aapcs64_arg(vec3t, &structs, s2);
            check(!d.on_stack && d.slots.size() == 3 && s2.fp == 8, "Vec3 HFA at fp=5 -> v5,v6,v7");
        }
        // 10. narrow scalars stacked: 8-byte slots (AAPCS64)
        {
            Aapcs64State st; st.gp = 8;
            auto a = classify_aapcs64_arg(i32t, &structs, st);
            auto b = classify_aapcs64_arg(boolt, &structs, st);
            check(a.on_stack && a.stack_off == 0 && a.stack_size == 8 && b.on_stack && b.stack_off == 8 && st.stack == 16,
                  "stacked i32 and bool -> one 8-byte slot each (AAPCS64)");
        }
        // 11. natives: a C callee takes {ptr,len} as two integer parameters, so a slice
        //     at x7 is SPLIT (ptr in x7, len = first stacked word); at x8 both words are
        //     stacked; at x6 it is x6,x7. (A script callee gets the composite rule: whole.)
        {
            Aapcs64State st; st.gp = 7;
            auto c = classify_aapcs64_arg(sl, &structs, st, kAapcs64Native);
            check(!c.on_stack && c.split_tail && c.slots.size() == 1 && c.slots[0].reg_index == 7 &&
                      c.stack_off == 0 && c.stack_size == 8 && st.gp == 8 && st.stack == 8,
                  "native + slice at gp=7 -> ptr in x7, len = first stack word");
            auto d = classify_aapcs64_arg(i64t, &structs, st, kAapcs64Native);
            check(d.on_stack && d.stack_off == 8, "native: the integer after a split slice is the next stack word");
            Aapcs64State s2; s2.gp = 8;
            auto e2 = classify_aapcs64_arg(sl, &structs, s2, kAapcs64Native);
            check(e2.on_stack && !e2.split_tail && e2.stack_size == 16 && s2.stack == 16,
                  "native + slice at gp=8 -> both words stacked (no refusal)");
            Aapcs64State s3; s3.gp = 6;
            auto f2 = classify_aapcs64_arg(sl, &structs, s3, kAapcs64Native);
            check(!f2.on_stack && !f2.split_tail && f2.slots.size() == 2 && s3.gp == 8, "native + slice at gp=6 -> x6,x7");
            Aapcs64State s4; s4.gp = 7;
            auto g2 = classify_aapcs64_arg(sl, &structs, s4);
            check(g2.on_stack && !g2.split_tail && g2.stack_size == 16, "script callee + slice at gp=7 -> whole composite stacked");
        }
        // 12. Apple arm64 packs narrow stack args: refused for natives only
        {
            Aapcs64State st; st.gp = 8; bool threw = false;
            try { (void)classify_aapcs64_arg(i32t, &structs, st, kAapcs64Native | kAapcs64Apple); } catch (const std::runtime_error&) { threw = true; }
            check(threw, "Apple + native + stacked i32 -> refused (Apple packs at natural size)");
            Aapcs64State s2; s2.fp = 8; bool threw2 = false;
            try { (void)classify_aapcs64_arg(f32t, &structs, s2, kAapcs64Native | kAapcs64Apple); } catch (const std::runtime_error&) { threw2 = true; }
            check(threw2, "Apple + native + stacked f32 -> refused");
            Aapcs64State s3; s3.gp = 8; s3.fp = 8; bool ok3 = true;
            try {
                auto c = classify_aapcs64_arg(i64t, &structs, s3, kAapcs64Native | kAapcs64Apple);
                auto d = classify_aapcs64_arg(f64t, &structs, s3, kAapcs64Native | kAapcs64Apple);
                ok3 = c.on_stack && d.on_stack && d.stack_off == 8;
            } catch (...) { ok3 = false; }
            check(ok3, "Apple + native + stacked i64/f64 -> fine (identical to AAPCS64)");
            Aapcs64State s4; s4.gp = 8; bool ok4 = true;
            try { auto c = classify_aapcs64_arg(i32t, &structs, s4, kAapcs64Apple); ok4 = c.on_stack && c.stack_size == 8; } catch (...) { ok4 = false; }
            check(ok4, "Apple, script callee (not native) + stacked i32 -> 8-byte slot (ember<->ember convention)");
        }
        // 13. the register-only API still refuses a stacked argument
        {
            bool threw = false;
            try { (void)classify_aapcs64_arg(sl, &structs, 7, 0); } catch (const std::runtime_error&) { threw = true; }
            check(threw, "register-only classify_aapcs64_arg still throws for a straddling slice");
        }
        // 14. the area a call reserves: 9 i64 words -> NSAA 8 -> a 16-byte outgoing area
        {
            Aapcs64State st;
            for (int i = 0; i < 9; ++i) (void)classify_aapcs64_arg(i64t, &structs, st);
            check(st.stack == 8 && ((st.stack + 15) & ~15) == 16, "9 i64 words -> 8 stacked bytes, a 16-byte outgoing area");
        }
    }

    if (g_fail) { std::printf("\nFAILURE(S)\n"); return 1; }
    std::printf("\nALL PASS\n");
    return 0;
}
