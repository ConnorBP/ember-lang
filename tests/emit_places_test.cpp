// emit_places_test.cpp - made-up functions given straight to the ARM64 and the x64 generator, with stack places outside the frame, for every instruction that
// names one (docs/planning/plan_ARM_SPEED.md 4.3, point 3). The generator must refuse every one of them, at every level and with every option word,
// also where a level writes no code for the place (a constant made at its use, a value kept in a register, a compare fused with its branch). It only
// writes bytes, so this runs on every machine; nothing is executed.
//
// Two judges:
//   1. A table: every operation, every field of it that names a place, every way its result is used that a level treats in its own way, at every
//      level and with every word alone and left out. A place outside must be refused, a place inside must not. The table says for every ThinOp which
//      fields name places (named_places has no default: a new operation does not compile until somebody has said), and every one has a case.
//      Both generators (x64 for Linux and for Windows) are held to the same table.
//   2. A reader of the machine code (ARM64): random functions with places around both ends of the frame. Whatever the generator accepts is decoded, and
//      every load, store and address made from x29 or SP must lie inside the frame the prologue allocated. It knows nothing of the table.
//
//   emit_places_test [--quick] [--seed S] [--count N]      --quick: the table at the three levels only (for a run under an emulator)
//   emit_places_test_mut: the same with one check left out at a time, 12 of the ARM64 generator and 4 of the x64 one; each must be found.
#include "../src/thin_emit.hpp"
#include "../src/thin_ir.hpp"
#include "../src/engine.hpp"
#include "../src/codegen.hpp"
#include "../src/context.hpp"
#include "../src/sema.hpp"
#include "../src/ast.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef EMBER_ARM64_PLACE_FAULTS
namespace ember { extern int g_arm64_place_fault, g_jit_mutant; }   // thin_emit_arm64.cpp, thin_emit.cpp
#endif

using namespace ember;

namespace {

int g_fail = 0;
bool g_quiet = false;
void fail(const std::string& m) {
    if (++g_fail <= (std::getenv("PLACES_ALL") ? 1 << 30 : 12) && !g_quiet) std::printf("[FAIL] %s\n", m.c_str());
}

// ---------------------------------------------------------------- which fields of an operation name a place of the frame
enum Field : unsigned {
    kHome = 1,        // meta.frame_off: where the result is stored
    kPlace = 2,       // meta.frame_off: what is read or written
    kField = 4,       // meta.frame_off + meta.field_off
    kSource = 8,      // meta.field_off: a second place
    kData = 16,       // meta.data_temp_off
    kArg = 32,        // arg_frame_offs
    kThrough = 64,    // through an address a FieldAddr made
};
constexpr unsigned named_places(ThinOp op) {
    switch (op) {
    case ThinOp::ConstInt: case ThinOp::ConstFloat: case ThinOp::ConstBool: case ThinOp::ConstStringRef: case ThinOp::Move:
    case ThinOp::LoadGlobal:
    case ThinOp::Add: case ThinOp::Sub: case ThinOp::Mul: case ThinOp::Div: case ThinOp::Mod: case ThinOp::And: case ThinOp::Or: case ThinOp::Xor:
    case ThinOp::Shl: case ThinOp::Shr: case ThinOp::Neg: case ThinOp::Not: case ThinOp::BitNot:
    case ThinOp::FAdd: case ThinOp::FSub: case ThinOp::FMul: case ThinOp::FDiv: case ThinOp::FMod:
    case ThinOp::Cmp: case ThinOp::LAnd: case ThinOp::LOr: case ThinOp::Cast: return kHome;
    case ThinOp::LoadFrame: return kHome | kPlace | kThrough;
    case ThinOp::StoreFrame: return kPlace | kThrough;
    case ThinOp::StoreAddr: return kThrough;
    case ThinOp::CopyBytes: return kPlace | kSource | kThrough;
    case ThinOp::CallNative: case ThinOp::CallScript: case ThinOp::CallIndirect: case ThinOp::CallCrossModule: return kHome | kArg;
    case ThinOp::FieldAddr: return kHome | kField;
    case ThinOp::IndexAddr: case ThinOp::MakeSlice: return kPlace;
    case ThinOp::StructLitInit: case ThinOp::ArrayLitInit: return kField;
    case ThinOp::StringDecrypt: return kHome | kData;
    case ThinOp::CatchEntry: return kPlace | kSource | kData;
    case ThinOp::Throw: return kPlace;
    case ThinOp::StoreGlobal: case ThinOp::BoundsCheck: case ThinOp::DivOverflowCheck: case ThinOp::DepthCheck: case ThinOp::BudgetCheck:
    case ThinOp::CallTargetGuard: case ThinOp::TryCatch: case ThinOp::CatchCleanup: case ThinOp::GcDerefCheck: case ThinOp::IntOverflowCheck:
        return 0;   // (TryCatch's catch slot is stored by the CatchEntry)
    }
    return 0;
}

// ---------------------------------------------------------------- the world of the made-up functions
enum Kind { kNone, kInt, kBool, kF64, kF32, kSlice };

const Type kI8 = make_prim(Prim::I8), kU8 = make_prim(Prim::U8), kU16 = make_prim(Prim::U16), kI32 = make_prim(Prim::I32), kVoid = make_prim(Prim::Void);
const Type kBytes = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
const Type kLongs = make_slice(std::make_shared<Type>(make_prim(Prim::I64)));
const Type kPair = make_struct("Pair"), kBig = make_struct("Big"), kTiny = make_struct("Tiny"), kHfa = make_struct("Hfa");

StructLayoutTable make_layouts() {
    StructLayoutTable t;
    auto add = [&](const char* name, std::vector<std::pair<std::string, const Type*>> fs) {
        StructLayout l; l.alignment = 1;
        for (auto& f : fs) {
            l.field_names.push_back(f.first);
            StructFieldLayout fl; fl.offset = l.size; fl.ty = f.second;
            l.fields[f.first] = fl;
            l.size += f.second->prim == Prim::U8 ? 1 : f.second->prim == Prim::U16 ? 2 : f.second->prim == Prim::F32 || f.second->prim == Prim::I32 ? 4 : 8;
        }
        t[name] = l;
    };
    add("Pair", {{"a", &type_i64()}, {"b", &type_i64()}});
    add("Big", {{"a", &type_i64()}, {"b", &type_i64()}, {"c", &type_i64()}, {"d", &type_i64()}, {"e", &type_i64()}});
    add("Tiny", {{"a", &kU16}, {"b", &kU8}});
    add("Hfa", {{"x", &type_f32()}, {"y", &type_f32()}, {"z", &type_f32()}});
    return t;
}
const StructLayoutTable& layouts() { static const StructLayoutTable t = make_layouts(); return t; }

int64_t g_native_dummy(int64_t x) { return x; }
std::unordered_map<std::string, NativeSig> make_natives() {
    std::unordered_map<std::string, NativeSig> m;
    auto add = [&](const char* n, NativeIntrinsic k, Type ret, std::vector<Type> ps) {
        NativeSig s; s.name = n; s.fn_ptr = reinterpret_cast<void*>(&g_native_dummy); s.ret = ret; s.params = ps; s.intrinsic = k;
        m[n] = s;
    };
    add("sqrt", NativeIntrinsic::MathSqrtF64, type_f64(), {type_f64()});
    add("absf", NativeIntrinsic::MathAbsF32, type_f32(), {type_f32()});
    add("mini", NativeIntrinsic::MathMinI64, type_i64(), {type_i64(), type_i64()});
    add("other", NativeIntrinsic::None, type_i64(), {type_i64()});
    return m;
}
const std::unordered_map<std::string, NativeSig>& natives() { static const auto m = make_natives(); return m; }

void dummy_trap(context_t*, TrapReason, const char*) {}

CodeGenCtx make_ctx(const std::string& spec) {
    CodeGenCtx c;
    std::string err;
    int level = 0;
    if (!apply_codegen_spec(c, spec, &level, &err)) { std::printf("bad spec %s: %s\n", spec.c_str(), err.c_str()); std::exit(2); }
    c.use_context_reg = true;
    c.trap_stub = reinterpret_cast<void*>(&dummy_trap);
    c.structs = &layouts();
    c.natives = &natives();
    c.dispatch_base = 0x7f1000100000LL;
    c.globals_base = 0x7f1000200000LL;
    c.registry_base = 0x7f1000300000LL;
    return c;
}

constexpr int32_t kFrame = 1024;
// the values every function starts with: VReg and the place of its home
enum : VReg { vA = 1, vB = 2, vF = 3, vG = 4, vS = 5 /* and 6 */, vT = 7, vP = 8 };
constexpr VReg vR = 20;   // the result under test (21: the second word of a slice)

ThinInstr ins(ThinOp op, VReg dst, VReg a, VReg b, const Type* t, int32_t width, int32_t off) {
    ThinInstr i; i.op = op; i.dst = dst; i.src1 = a; i.src2 = b;
    i.meta.type = t; i.meta.width = width; i.meta.frame_off = off;
    if (t && t->prim == Prim::F32 && !t->is_slice) i.meta.is_f32 = 1;
    return i;
}
void setup(ThinBlock& b) {
    auto global = [&](VReg v, const Type* t, int32_t w, uint32_t at, int32_t home) {
        ThinInstr g = ins(ThinOp::LoadGlobal, v, 0, 0, t, w, home);
        g.meta.base_kind = AbsFixup::GlobalsBase; g.meta.addend = at; g.meta.is_f32 = 0;
        b.instrs.push_back(g);
    };
    global(vA, &type_i64(), 8, 0, -16);
    global(vB, &type_i64(), 8, 8, -24);
    global(vF, &type_f64(), 8, 16, -32);
    global(vG, &type_f32(), 4, 24, -40);
    global(vS, &kBytes, 8, 32, -64);
    ThinInstr t = ins(ThinOp::Cmp, vT, vA, vB, &type_i64(), 8, -72); t.meta.cmp = 2;
    b.instrs.push_back(t);
    ThinInstr p = ins(ThinOp::FieldAddr, vP, 0, 0, &type_i64(), 8, 0); p.meta.field_off = -480;
    b.instrs.push_back(p);
}

struct Case {
    std::string name;
    ThinOp op; Field field;
    Kind kind;                                         // what the instruction defines (in vR)
    int32_t span;                                      // the bytes at the place
    bool zero_is_none;                                 // a place of 0 means "none" in this field
    std::function<std::vector<ThinInstr>(int32_t)> make;
};

std::vector<Case> make_cases() {
    std::vector<Case> cs;
    auto one = [&](std::string n, ThinOp op, Field f, Kind k, int32_t span, bool zero, std::function<ThinInstr(int32_t)> mk) {
        cs.push_back({std::move(n), op, f, k, span, zero, [mk](int32_t at) { return std::vector<ThinInstr>{mk(at)}; }});
    };
    const Type* i64 = &type_i64(); const Type* f64 = &type_f64(); const Type* f32 = &type_f32(); const Type* boolean = &type_bool();
    // ── results ──
    one("const i64", ThinOp::ConstInt, kHome, kInt, 8, true, [=](int32_t o) { auto i = ins(ThinOp::ConstInt, vR, 0, 0, i64, 8, o); i.imm.i = 77; return i; });
    one("const i8", ThinOp::ConstInt, kHome, kInt, 8, true, [=](int32_t o) { auto i = ins(ThinOp::ConstInt, vR, 0, 0, &kI8, 1, o); i.imm.i = -3; return i; });
    one("const f64", ThinOp::ConstFloat, kHome, kF64, 8, true, [=](int32_t o) { auto i = ins(ThinOp::ConstFloat, vR, 0, 0, f64, 8, o); i.imm.f = 1.5; return i; });
    one("const f32", ThinOp::ConstFloat, kHome, kF32, 4, true, [=](int32_t o) { auto i = ins(ThinOp::ConstFloat, vR, 0, 0, f32, 4, o); i.imm.f = 1.5; return i; });
    one("const bool", ThinOp::ConstBool, kHome, kBool, 8, true, [=](int32_t o) { auto i = ins(ThinOp::ConstBool, vR, 0, 0, boolean, 1, o); i.imm.i = 1; return i; });
    one("const text", ThinOp::ConstStringRef, kHome, kSlice, 16, true, [=](int32_t o) { auto i = ins(ThinOp::ConstStringRef, vR, 0, 0, &kBytes, 8, o); i.meta.len = 3; return i; });
    one("move i64", ThinOp::Move, kHome, kInt, 8, true, [=](int32_t o) { return ins(ThinOp::Move, vR, vA, 0, i64, 8, o); });
    one("move f64", ThinOp::Move, kHome, kF64, 8, true, [=](int32_t o) { return ins(ThinOp::Move, vR, vF, 0, f64, 8, o); });
    one("move f32", ThinOp::Move, kHome, kF32, 4, true, [=](int32_t o) { return ins(ThinOp::Move, vR, vG, 0, f32, 4, o); });
    one("move slice", ThinOp::Move, kHome, kSlice, 16, true, [=](int32_t o) { return ins(ThinOp::Move, vR, vS, 0, &kBytes, 8, o); });
    struct G { const char* n; const Type* t; int32_t w; Kind k; int32_t span; };
    for (const G& g : {G{"i64", i64, 8, kInt, 8}, G{"u8", &kU8, 1, kInt, 8}, G{"bool", boolean, 1, kBool, 8}, G{"f64", f64, 8, kF64, 8}, G{"f32", f32, 4, kF32, 4}, G{"slice", &kBytes, 8, kSlice, 16}})
        one(std::string("global ") + g.n, ThinOp::LoadGlobal, kHome, g.k, g.span, true, [g](int32_t o) {
            auto i = ins(ThinOp::LoadGlobal, vR, 0, 0, g.t, g.w, o); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.addend = 64; return i; });
    for (ThinOp op : {ThinOp::Add, ThinOp::Sub, ThinOp::Mul, ThinOp::Div, ThinOp::Mod, ThinOp::And, ThinOp::Or, ThinOp::Xor, ThinOp::Shl, ThinOp::Shr}) {
        const std::string n = "binary " + std::to_string(int(op));
        one(n + " i64", op, kHome, kInt, 8, true, [=](int32_t o) { return ins(op, vR, vA, vB, i64, 8, o); });
        one(n + " i32 by a number", op, kHome, kInt, 8, true, [=](int32_t o) { auto i = ins(op, vR, vA, 0, &kI32, 4, o); i.imm.i = 7; return i; });
    }
    for (ThinOp op : {ThinOp::Neg, ThinOp::BitNot}) one("unary " + std::to_string(int(op)), op, kHome, kInt, 8, true, [=](int32_t o) { return ins(op, vR, vA, 0, i64, 8, o); });
    one("not", ThinOp::Not, kHome, kBool, 8, true, [=](int32_t o) { return ins(ThinOp::Not, vR, vT, 0, boolean, 1, o); });
    for (ThinOp op : {ThinOp::FAdd, ThinOp::FSub, ThinOp::FMul, ThinOp::FDiv, ThinOp::FMod}) {
        one("float " + std::to_string(int(op)) + " f64", op, kHome, kF64, 8, true, [=](int32_t o) { return ins(op, vR, vF, vF, f64, 8, o); });
        one("float " + std::to_string(int(op)) + " f32", op, kHome, kF32, 4, true, [=](int32_t o) { return ins(op, vR, vG, vG, f32, 4, o); });
    }
    one("compare i64", ThinOp::Cmp, kHome, kBool, 8, true, [=](int32_t o) { auto i = ins(ThinOp::Cmp, vR, vA, vB, i64, 8, o); i.meta.cmp = 4; return i; });
    one("compare with a number", ThinOp::Cmp, kHome, kBool, 8, true, [=](int32_t o) { auto i = ins(ThinOp::Cmp, vR, vA, 0, i64, 8, o); i.imm.i = 9; return i; });
    one("compare f64", ThinOp::Cmp, kHome, kBool, 8, true, [=](int32_t o) { auto i = ins(ThinOp::Cmp, vR, vF, vF, f64, 8, o); i.meta.cmp = 3; return i; });
    one("and", ThinOp::LAnd, kHome, kBool, 8, true, [=](int32_t o) { return ins(ThinOp::LAnd, vR, vT, vT, boolean, 1, o); });
    one("or", ThinOp::LOr, kHome, kBool, 8, true, [=](int32_t o) { return ins(ThinOp::LOr, vR, vT, vT, boolean, 1, o); });
    one("cast to i8", ThinOp::Cast, kHome, kInt, 8, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vA, 0, &kI8, 1, o); });
    one("cast to i64 again", ThinOp::Cast, kHome, kInt, 8, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vA, 0, i64, 8, o); });
    one("cast i64 to f64", ThinOp::Cast, kHome, kF64, 8, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vA, 0, f64, 8, o); });
    one("cast i64 to f32", ThinOp::Cast, kHome, kF32, 4, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vA, 0, f32, 4, o); });
    one("cast f64 to i64", ThinOp::Cast, kHome, kInt, 8, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vF, 0, i64, 8, o); });
    one("cast f64 to f32", ThinOp::Cast, kHome, kF32, 4, true, [=](int32_t o) { return ins(ThinOp::Cast, vR, vF, 0, f32, 4, o); });
    // ── loads ──
    struct L { const char* n; const Type* t; int32_t w; Kind k; int32_t span; };
    for (const L& l : {L{"i64", i64, 8, kInt, 8}, L{"i8", &kI8, 1, kInt, 8}, L{"u16", &kU16, 2, kInt, 8}, L{"i32", &kI32, 4, kInt, 8}, L{"bool", boolean, 1, kBool, 8},
                       L{"f64", f64, 8, kF64, 8}, L{"f32", f32, 4, kF32, 4}, L{"slice", &kBytes, 8, kSlice, 16}}) {
        one(std::string("load ") + l.n, ThinOp::LoadFrame, kPlace, l.k, l.span, l.k == kNone, [l](int32_t o) { return ins(ThinOp::LoadFrame, vR, 0, 0, l.t, l.w, o); });
        one(std::string("home of a computed load ") + l.n, ThinOp::LoadFrame, kHome, l.k, l.span, true, [l](int32_t o) { return ins(ThinOp::LoadFrame, vR, vA, 0, l.t, l.w, o); });
        // the access itself is the width of the element
        const int32_t width = l.k == kSlice ? 16 : l.w;
        cs.push_back({std::string("load through a field address ") + l.n, ThinOp::LoadFrame, kThrough, l.k, width, false, [l, i64](int32_t o) {
            // the address lies 32 below the place, the rest is the displacement: the address alone is always a place of the frame here
            auto a = ins(ThinOp::FieldAddr, vR + 2, 0, 0, i64, 8, 0); a.meta.field_off = -320;
            auto v = ins(ThinOp::LoadFrame, vR, vR + 2, 0, l.t, l.w, -336); v.meta.field_off = int32_t(int64_t(o) + 320 > INT32_MAX ? INT32_MAX : int64_t(o) + 320);
            return std::vector<ThinInstr>{a, v}; }});
    }
    // ── stores ──
    one("store i64", ThinOp::StoreFrame, kPlace, kNone, 8, false, [=](int32_t o) { return ins(ThinOp::StoreFrame, 0, vA, 0, i64, 8, o); });
    one("store f64", ThinOp::StoreFrame, kPlace, kNone, 8, false, [=](int32_t o) { return ins(ThinOp::StoreFrame, 0, vF, 0, f64, 8, o); });
    one("store f32", ThinOp::StoreFrame, kPlace, kNone, 4, false, [=](int32_t o) { return ins(ThinOp::StoreFrame, 0, vG, 0, f32, 4, o); });
    one("store slice", ThinOp::StoreFrame, kPlace, kNone, 16, false, [=](int32_t o) { return ins(ThinOp::StoreFrame, 0, vS, 0, &kBytes, 8, o); });
    for (int32_t w : {1, 2, 4, 8})
        one("store exactly " + std::to_string(w), ThinOp::StoreFrame, kPlace, kNone, w, false, [=](int32_t o) {
            auto i = ins(ThinOp::StoreFrame, 0, vA, 0, w == 8 ? i64 : w == 4 ? &kI32 : w == 2 ? &kU16 : &kU8, w, o); i.meta.field_off = 1; return i; });
    for (ThinOp op : {ThinOp::StoreAddr, ThinOp::StoreFrame})
        for (const L& l : {L{"i64", i64, 8, kInt, 8}, L{"u8", &kU8, 1, kInt, 1}, L{"f64", f64, 8, kF64, 8}, L{"f32", f32, 4, kF32, 4}, L{"slice", &kBytes, 8, kSlice, 16}})
            cs.push_back({std::string(op == ThinOp::StoreAddr ? "store" : "element store") + " through a field address " + l.n, op, kThrough, kNone, l.span, false, [l, op, i64](int32_t o) {
                auto a = ins(ThinOp::FieldAddr, vR + 2, 0, 0, i64, 8, 0); a.meta.field_off = -320;
                const VReg v = l.k == kF64 ? vF : l.k == kF32 ? vG : l.k == kSlice ? vS : vA;
                return std::vector<ThinInstr>{a, ins(op, 0, v, vR + 2, l.t, l.w, int32_t(int64_t(o) + 320 > INT32_MAX ? INT32_MAX : int64_t(o) + 320))}; }});
    for (int32_t len : {1, 7, 16, 24, 40, 200}) {
        one("copy to, " + std::to_string(len), ThinOp::CopyBytes, kPlace, kNone, len, false, [=](int32_t o) { auto i = ins(ThinOp::CopyBytes, 0, 0, 0, nullptr, 8, o); i.meta.field_off = -480; i.meta.len = len; return i; });
        one("copy from, " + std::to_string(len), ThinOp::CopyBytes, kSource, kNone, len, false, [=](int32_t o) { auto i = ins(ThinOp::CopyBytes, 0, 0, 0, nullptr, 8, -480); i.meta.field_off = o; i.meta.len = len; return i; });
        one("copy from a global, " + std::to_string(len), ThinOp::CopyBytes, kPlace, kNone, len, false, [=](int32_t o) {
            auto i = ins(ThinOp::CopyBytes, 0, 0, 0, nullptr, 8, o); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.field_off = 64; i.meta.len = len; return i; });
        one("copy to a global, " + std::to_string(len), ThinOp::CopyBytes, kSource, kNone, len, false, [=](int32_t o) {
            auto i = ins(ThinOp::CopyBytes, 0, vA, 0, nullptr, 8, 64); i.meta.base_kind = AbsFixup::GlobalsBase; i.meta.field_off = o; i.meta.len = len; return i; });
    }
    cs.push_back({"copy through a field address", ThinOp::CopyBytes, kThrough, kNone, 24, false, [=](int32_t o) {
        auto a = ins(ThinOp::FieldAddr, vR + 2, 0, 0, i64, 8, 0); a.meta.field_off = o;
        auto c = ins(ThinOp::CopyBytes, vR + 2, 0, 0, nullptr, 8, 0); c.meta.field_off = -480; c.meta.len = 24;
        return std::vector<ThinInstr>{a, c}; }});
    // ── addresses and aggregates ──
    one("field address", ThinOp::FieldAddr, kField, kInt, 1, false, [=](int32_t o) { auto i = ins(ThinOp::FieldAddr, vR, 0, 0, i64, 8, 0); i.meta.field_off = o; return i; });
    one("field address, kept", ThinOp::FieldAddr, kHome, kInt, 8, true, [=](int32_t o) { return ins(ThinOp::FieldAddr, vR, 0, 0, i64, 8, o); });
    one("field address by two numbers", ThinOp::FieldAddr, kField, kInt, 1, false, [=](int32_t o) {   // its home stays at -800, only the field moves
        auto i = ins(ThinOp::FieldAddr, vR, 0, 0, i64, 8, -800); i.meta.field_off = int32_t(std::min<int64_t>(int64_t(o) + 800, INT32_MAX)); return i; });
    for (int32_t w : {1, 8, 24}) {
        one("local array, index known, " + std::to_string(w), ThinOp::IndexAddr, kPlace, kInt, 3 * w, false, [=](int32_t o) { auto i = ins(ThinOp::IndexAddr, vR, 0, 0, i64, w, o); i.imm.i = 2; return i; });
        one("local array, index a value, " + std::to_string(w), ThinOp::IndexAddr, kPlace, kInt, 1, false, [=](int32_t o) { return ins(ThinOp::IndexAddr, vR, 0, vA, i64, w, o); });
    }
    one("slice over a local array", ThinOp::MakeSlice, kPlace, kSlice, 20, false, [=](int32_t o) { auto i = ins(ThinOp::MakeSlice, vR, 0, 0, &kBytes, 8, o); i.meta.len = 20; return i; });
    one("slice over local numbers", ThinOp::MakeSlice, kPlace, kSlice, 24, false, [=](int32_t o) { auto i = ins(ThinOp::MakeSlice, vR, 0, 0, &kLongs, 8, o); i.meta.len = 3; return i; });
    for (ThinOp op : {ThinOp::StructLitInit, ThinOp::ArrayLitInit})
        for (const L& l : {L{"i64", i64, 8, kInt, 8}, L{"u8", &kU8, 1, kInt, 1}, L{"f64", f64, 8, kF64, 8}, L{"f32", f32, 4, kF32, 4}, L{"slice", &kBytes, 8, kSlice, 16}})
            one(std::string(op == ThinOp::StructLitInit ? "field " : "element ") + l.n, op, kField, kNone, l.span, false, [=](int32_t o) {
                const VReg v = l.k == kF64 ? vF : l.k == kF32 ? vG : l.k == kSlice ? vS : vA;
                auto i = ins(op, 0, v, 0, l.t, l.w, o < 0 ? o / 2 : o); i.meta.field_off = o < 0 ? o - o / 2 : (o > 0 ? 8 : 0); return i; });
    one("text, its slice", ThinOp::StringDecrypt, kHome, kSlice, 16, true, [=](int32_t o) { auto i = ins(ThinOp::StringDecrypt, vR, 0, 0, &kBytes, 8, o); i.meta.len = 20; i.meta.data_temp_off = -480; i.imm.i = 3; return i; });
    for (int32_t len : {20, 300})
        one("text, its bytes, " + std::to_string(len), ThinOp::StringDecrypt, kData, kSlice, len, true, [=](int32_t o) { auto i = ins(ThinOp::StringDecrypt, vR, 0, 0, &kBytes, 8, -496); i.meta.len = len; i.meta.data_temp_off = o; i.imm.i = 3; return i; });
    // ── exceptions ──
    one("catch, the value", ThinOp::CatchEntry, kPlace, kNone, 8, true, [=](int32_t o) { return ins(ThinOp::CatchEntry, 0, 0, 0, i64, 8, o); });
    one("catch, its type", ThinOp::CatchEntry, kSource, kNone, 8, true, [=](int32_t o) { auto i = ins(ThinOp::CatchEntry, 0, 0, 0, i64, 8, -480); i.meta.field_off = o; return i; });
    one("catch, its payload", ThinOp::CatchEntry, kData, kNone, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES, true, [=](int32_t o) { auto i = ins(ThinOp::CatchEntry, 0, 0, 0, i64, 8, -480); i.meta.data_temp_off = o; return i; });
    one("throw, its payload", ThinOp::Throw, kPlace, kNone, 24, true, [=](int32_t o) { auto i = ins(ThinOp::Throw, 0, vA, 0, i64, 8, o); i.meta.len = 24; return i; });
    one("throw again", ThinOp::Throw, kPlace, kNone, 8 + context_t::MAX_THROWN_PAYLOAD_BYTES, true, [=](int32_t o) { return ins(ThinOp::Throw, 0, vA, 0, i64, 8, o); });
    // ── calls ──
    auto call = [=](ThinOp op, const Type* ret, int32_t home) {
        ThinInstr i = ins(op, ret ? VReg(vR) : VReg(0), op == ThinOp::CallIndirect ? VReg(vA) : VReg(0), 0, ret, 8, home);
        i.ret_type = ret ? ret : &kVoid;
        i.meta.slot = 3; i.meta.mod_id = 1;
        if (op == ThinOp::CallNative) { i.meta.native_name = "other"; i.native_fn = reinterpret_cast<void*>(&g_native_dummy); }
        return i;
    };
    for (ThinOp op : {ThinOp::CallNative, ThinOp::CallScript, ThinOp::CallIndirect, ThinOp::CallCrossModule}) {
        const std::string n = "call " + std::to_string(int(op));
        for (const L& l : {L{"i64", i64, 8, kInt, 8}, L{"bool", boolean, 1, kBool, 8}, L{"f64", f64, 8, kF64, 8}, L{"f32", f32, 4, kF32, 4}, L{"slice", &kBytes, 8, kSlice, 16}})
            one(n + " gives " + l.n, op, kHome, l.k, l.span, true, [=](int32_t o) { return call(op, l.t, o); });
        struct A { const char* n; const Type* t; int32_t size; };
        for (const A& a : {A{"Pair", &kPair, 16}, A{"Big", &kBig, 40}, A{"Tiny", &kTiny, 3}, A{"Hfa", &kHfa, 12}})
            for (int before : {0, 8})   // in registers, and behind eight numbers on the stack
                one(n + " with " + a.n + (before ? " on the stack" : ""), op, kArg, kInt, a.size, false, [=](int32_t o) {
                    ThinInstr i = call(op, i64, -600);
                    for (int k = 0; k < before; ++k) { i.args.push_back(vA); i.arg_types.push_back(i64); i.arg_frame_offs.push_back(-1); }
                    i.args.push_back(0); i.arg_types.push_back(a.t); i.arg_frame_offs.push_back(o);
                    return i; });
        one(n + " gives Big", op, kArg, kNone, 40, false, [=](int32_t o) {
            ThinInstr i = call(op, nullptr, 0); i.ret_type = &kBig;
            i.args.push_back(0); i.arg_types.push_back(&kBig); i.arg_frame_offs.push_back(o);
            return i; });
    }
    struct N { const char* n; const Type* t; VReg a; int args; Kind k; int32_t span; };
    for (const N& m : {N{"sqrt", f64, vF, 1, kF64, 8}, N{"absf", f32, vG, 1, kF32, 4}, N{"mini", i64, vA, 2, kInt, 8}})
        one(std::string("inlined ") + m.n, ThinOp::CallNative, kHome, m.k, m.span, true, [=](int32_t o) {
            ThinInstr i = ins(ThinOp::CallNative, vR, 0, 0, m.t, 8, o); i.ret_type = m.t; i.meta.native_name = m.n; i.native_fn = reinterpret_cast<void*>(&g_native_dummy);
            for (int k = 0; k < m.args; ++k) { i.args.push_back(k ? VReg(vB) : m.a); i.arg_types.push_back(m.t); i.arg_frame_offs.push_back(-1); }
            return i; });
    return cs;
}

// ---------------------------------------------------------------- how the result is used: each way is one a level treats on its own
enum Use { uUnused, uNext, uLater, uBranch, uNotBranch, uZeroBranch, uOtherBlock, uReturn, uAddress, kUses };
const char* const kUseName[] = {"unused", "read next", "read twice, later", "branch", "not, then branch", "compared with 0, then branch", "read in another block", "returned", "an address"};

bool use_fits(Use u, Kind k) {
    if (k == kNone) return u == uUnused;
    if (u == uBranch || u == uNotBranch || u == uZeroBranch) return k == kBool;
    if (u == uAddress) return k == kInt;
    return true;
}
const Type* type_of_kind(Kind k) {
    return k == kF64 ? &type_f64() : k == kF32 ? &type_f32() : k == kSlice ? &kBytes : k == kBool ? &type_bool() : &type_i64();
}
void read_it(ThinBlock& b, Kind k, VReg into, int32_t home) {
    switch (k) {
    case kF64: b.instrs.push_back(ins(ThinOp::FAdd, into, vR, vF, &type_f64(), 8, home)); break;
    case kF32: b.instrs.push_back(ins(ThinOp::FMul, into, vR, vG, &type_f32(), 4, home)); break;
    case kSlice: b.instrs.push_back(ins(ThinOp::StoreFrame, 0, vR, 0, &kBytes, 8, home - 8)); break;
    default: b.instrs.push_back(ins(ThinOp::Add, into, vR, vA, &type_i64(), 8, home)); break;
    }
}
ThinFunction make_function(const Case& c, int32_t place, Use u) {
    ThinFunction f; f.name = "places"; f.ret_type = &type_i64();
    f.frame.frame_size = kFrame; f.frame.rbx_save_offset = -8;
    f.rodata.assign(400, 7);
    ThinBlock b0; b0.id = 0;
    setup(b0);
    for (auto& i : c.make(place)) b0.instrs.push_back(i);
    b0.term.kind = TermKind::Return; b0.term.ret = vA;
    ThinBlock b1, b2; b1.id = 1; b2.id = 2;
    b1.term.kind = b2.term.kind = TermKind::Return; b1.term.ret = vA; b2.term.ret = vB;
    bool more = false;
    auto branch = [&](VReg on) { b0.term.kind = TermKind::Branch; b0.term.ret = 0; b0.term.cond = on; b0.term.target = 1; b0.term.false_target = 2; more = true; };
    switch (u) {
    case uUnused: case kUses: break;
    case uNext: read_it(b0, c.kind, 30, -640); break;
    case uLater:
        b0.instrs.push_back(ins(ThinOp::Mul, 31, vA, vB, &type_i64(), 8, -656));
        read_it(b0, c.kind, 30, -640); read_it(b0, c.kind, 33, -680);
        break;
    case uBranch: branch(vR); break;
    case uNotBranch: b0.instrs.push_back(ins(ThinOp::Not, 32, vR, 0, &type_bool(), 1, -664)); branch(32); break;
    case uZeroBranch: b0.instrs.push_back(ins(ThinOp::Cmp, 32, vR, 0, &type_bool(), 1, -664)); branch(32); break;
    case uOtherBlock: read_it(b1, c.kind, 30, -640); b0.term.kind = TermKind::Jmp; b0.term.ret = 0; b0.term.target = 1; more = true; break;
    case uReturn: f.ret_type = type_of_kind(c.kind); b0.term.ret = vR; break;
    case uAddress: { auto l = ins(ThinOp::LoadFrame, 30, vR, 0, &type_i64(), 8, -640); b0.instrs.push_back(l); break; }
    }
    f.blocks.push_back(b0);
    if (more) { f.blocks.push_back(b1); f.blocks.push_back(b2); }
    return f;
}
// Which generator, and for x64 which convention of calls.
enum Target { kArm64, kSysV, kWin64 };
const char* const kTargetName[] = {"arm64", "x64", "x64 for Windows"};
Target g_target = kArm64;
// 0: machine code; 1: refused (the message in `why`)
int emits(const ThinFunction& f, const CodeGenCtx& c, std::string& why, CompiledFn* out = nullptr) {
    try {
        CodeGenCtx x;
        if (g_target != kArm64) { x = c; x.target_arch = g_target == kSysV ? TargetArch::X64_SysV : TargetArch::X64_Win64; }
        CompiledFn cf = g_target == kArm64 ? emit_arm64(f, c) : emit_x64(f, x);
        if (out) *out = std::move(cf);
        return 0;
    } catch (const std::exception& e) { why = e.what(); return 1; }
}

std::vector<std::string> specs() {
    const std::vector<std::string> words = {"forward", "operands", "cmpbr", "index", "layout", "framesp", "cold", "norm", "divc", "intidx", "direct", "nodepth", "regs", "consts", "boolbr", "mathops"};
    std::vector<std::string> v = {"0", "1", "2"};
    for (const auto& w : words) v.push_back(w);
    for (const auto& w : words) {
        std::string s;
        for (const auto& x : words) if (x != w) s += (s.empty() ? "" : ",") + x;
        v.push_back(s);
    }
    return v;
}

void run_table(const std::vector<std::string>& sp) {
    const std::vector<Case> cases = make_cases();
#ifdef __APPLE__
    const bool apple_rule = g_target == kArm64;
#else
    const bool apple_rule = false;
#endif
    size_t refused = 0, kept = 0, apple = 0;
    std::map<ThinOp, unsigned> seen;
    for (const Case& c : cases) seen[c.op] |= c.field;
    for (int o = 0; o <= int(ThinOp::IntOverflowCheck); ++o)
        if (seen[ThinOp(o)] != named_places(ThinOp(o)))
            fail("the table misses a place of operation " + std::to_string(o) + " (has " + std::to_string(seen[ThinOp(o)]) + ", wants " + std::to_string(named_places(ThinOp(o))) + ")");
    for (const std::string& s : sp) {
        const CodeGenCtx ctx = make_ctx(s);
        for (const Case& c : cases) {
            std::vector<int32_t> bad = {8, 16, 24, 4096, INT32_MAX - 7, INT32_MAX, -4096, -32768 - 2048, -(1 << 20), INT32_MIN, INT32_MIN + 8, INT32_MIN / 2};
            if (!c.zero_is_none) bad.push_back(0);
            for (int32_t over : {1, c.span / 2, c.span - 1}) if (over > 0 && over < c.span) bad.push_back(-(c.span - over));
            for (int u = 0; u < kUses; ++u) {
                if (!use_fits(Use(u), c.kind)) continue;
                std::string why;
                const std::string where = std::string(kTargetName[g_target]) + ": " + c.name + ", " + kUseName[u] + ", options '" + s + "'";
                for (int32_t at : bad) {
                    if (emits(make_function(c, at, Use(u)), ctx, why) == 0) fail("a place outside the frame is accepted: " + where + ", at " + std::to_string(at));
                    else ++refused;
                }
                // one in the middle, the first of the frame, and the last below the place of the saved x20 (the 8 bytes at -8, guarded on their own)
                for (int32_t at : {-800, -kFrame, -8 - c.span}) {
                    if (emits(make_function(c, at, Use(u)), ctx, why) == 0) ++kept;
                    // Apple packs narrow arguments on the stack another way, and the ARM64 generator refuses such a call there whatever the place is (aapcs64_classify.cpp)
                    else if (apple_rule && c.name.find(" on the stack") != std::string::npos && why.find("Apple arm64 packs stack arguments") != std::string::npos) ++apple;
                    else fail("a place inside the frame is refused: " + where + ", at " + std::to_string(at) + ": " + why);
                }
            }
        }
    }
    if (!g_quiet) std::printf("%s: table: %zu cases, %zu option sets; %zu functions with a place outside refused, %zu with a place inside accepted%s\n", kTargetName[g_target], cases.size(), sp.size(), refused, kept,
                              apple ? (", " + std::to_string(apple) + " calls this system's rule for the stack refuses").c_str() : "");
}

// A slice that claims a length below zero would pass every later bounds check: no place, refused all the same. And the numbers of the frame itself.
void run_frame_fields() {
    for (const std::string& s : {std::string("0"), std::string("1"), std::string("2")}) {
        const CodeGenCtx ctx = make_ctx(s);
        std::string why;
        const std::vector<Case> cases = make_cases();
        auto base = [&]() { return make_function(cases[0], -800, uNext); };
        auto want = [&](const char* what, const ThinFunction& f, bool refuse) {
            if ((emits(f, ctx, why) != 0) != refuse) fail(std::string(kTargetName[g_target]) + ", level " + s + ": " + what + (refuse ? " is accepted" : " is refused: " + why));
        };
        want("the plain function", base(), false);
        { ThinFunction f = base(); ThinInstr m = ins(ThinOp::MakeSlice, 40, 0, 0, &kBytes, 8, -800); m.meta.len = -1; f.blocks[0].instrs.push_back(m); want("a slice of length -1", f, true); }
        for (int32_t w : {0, 3, 5, 16})         // no such width: x64 writes eight bytes for it, ARM64 refuses it, so four bytes below the top is outside either way
            for (bool load : {false, true}) {
                ThinFunction f = base();
                ThinInstr at = ins(ThinOp::FieldAddr, 40, 0, 0, &type_i64(), 8, 0); at.meta.field_off = -4;
                f.blocks[0].instrs.push_back(at);
                f.blocks[0].instrs.push_back(load ? ins(ThinOp::LoadFrame, 41, 40, 0, &type_i64(), w, -640) : ins(ThinOp::StoreAddr, 0, vA, 40, &type_i64(), w, 0));
                want(load ? "a load of an odd width through a field address at the top" : "a store of an odd width through a field address at the top", f, true);
            }
        for (int32_t off : {0, 8, -4, INT32_MAX - 7, INT32_MIN}) {
            ThinFunction f = base(); f.frame.rbx_save_offset = off; want("the place of the saved x20 outside", f, true);
            ThinFunction g = base(); ThinFramePlan::ParamSpill p; p.name = "p"; p.ty = &type_i64(); p.off = off; g.frame.params.push_back(p); want("a parameter's place outside", g, true);
            ThinFunction h = base(); p.ty = &kBig; h.frame.params.push_back(p); want("a struct parameter's place outside", h, true);
            ThinFunction k = base(); p.ty = &type_f32(); if (off != -4) { k.frame.params.push_back(p); want("an f32 parameter's place outside", k, true); }
            if (off != 0) { ThinFunction r = base(); r.frame.returns_struct_by_ptr = true; r.frame.struct_ret_ptr_offset = off; want("the place of the result's address outside", r, true); }
        }
    }
}

// ---------------------------------------------------------------- the reader of the machine code
struct Reader {
    const std::vector<uint8_t>& bytes;
    size_t end = 0;              // where the numbers behind the code begin
    int64_t frame = 0;           // what the prologue took from SP
    size_t accesses = 0, addresses = 0;
    std::string bad;
    struct Val { int k = 0; int64_t v = 0; };   // 0 unknown, 1 a number, 2 x29 + v
    Val r[32];
    explicit Reader(const std::vector<uint8_t>& b) : bytes(b) {}
    uint32_t at(size_t pc) const { uint32_t x; std::memcpy(&x, bytes.data() + pc, 4); return x; }
    void no(size_t pc, const std::string& m) { if (bad.empty()) bad = "code byte " + std::to_string(pc) + ": " + m; }
    void touch(size_t pc, int64_t place, int64_t n) {
        ++accesses;
        if (place < -frame || place + n > 0) no(pc, "touches [x29" + std::to_string(place) + ", +" + std::to_string(n) + ") of a frame of " + std::to_string(frame));
    }
    void run() {
        end = bytes.size() & ~size_t(3);
        std::set<size_t> targets;
        for (size_t pc = 0; pc < end; pc += 4) {
            const uint32_t i = at(pc);
            const int64_t i19 = int64_t(int32_t(i << 8) >> 13) * 4, i26 = int64_t(int32_t(i << 6) >> 6) * 4;
            if ((i & 0xFF000000u) == 0x58000000u && i19 > 0) end = std::min(end, size_t(int64_t(pc) + i19));   // a number behind the code
            if ((i & 0xFF000010u) == 0x54000000u || (i & 0x7E000000u) == 0x34000000u) targets.insert(size_t(int64_t(pc) + i19));
            if ((i & 0x7C000000u) == 0x14000000u) targets.insert(size_t(int64_t(pc) + i26));
        }
        bool prologue = true;
        for (size_t pc = 0; pc < end; pc += 4) {
            const uint32_t i = at(pc);
            const int rd = int(i & 31), rn = int((i >> 5) & 31), rm = int((i >> 16) & 31);
            if (targets.count(pc)) { for (int k = 0; k < 29; ++k) r[k] = Val{}; prologue = false; }
            if (i == 0xA9BF7BFDu || i == 0xA8C17BFDu || i == 0x910003BFu || i == 0xD65F03C0u) continue;   // save and restore x29/x30, SP back, return
            if (i == 0x910003FDu) continue;                                                              // x29 = SP
            if (i == 0x9100017Fu) {                                                                      // a throw: the stack of the catching frame, and away to it
                size_t q = pc + 4;
                while (q < end && !targets.count(q)) q += 4;
                pc = q - 4;
                continue;
            }
            auto value = [&](int n) -> Val { return n == 29 ? Val{2, 0} : n == 31 ? Val{2, -frame} : r[n]; };   // (as the base of an address 31 is SP)
            if ((i & 0xFF800000u) == 0xD1000000u || (i & 0xFF800000u) == 0x91000000u) {                  // add, sub with a number
                const int64_t n = int64_t((i >> 10) & 0xFFF) << (((i >> 22) & 1) ? 12 : 0), d = (i >> 30) & 1 ? -n : n;
                if (rd == 31) { if (rn == 31 && prologue && d < 0) frame -= d; else no(pc, "SP moves"); continue; }
                Val v = value(rn);
                if (v.k) v.v += d;
                if (rn == 29 && d >= 0 && !(rd == 13 && d == 16)) no(pc, "an address at or above x29");    // x13 = x29 + 16: the arguments on the stack
                if (rn == 29) { ++addresses; if (d < -frame) no(pc, "an address below the frame: x29" + std::to_string(d)); }
                r[rd] = v;
                continue;
            }
            if ((i & 0xFF800000u) == 0xD2800000u) { r[rd] = Val{1, int64_t(uint64_t((i >> 5) & 0xFFFF) << (16 * ((i >> 21) & 3)))}; continue; }        // movz
            if ((i & 0xFF800000u) == 0x92800000u) { r[rd] = Val{1, int64_t(~(uint64_t((i >> 5) & 0xFFFF) << (16 * ((i >> 21) & 3))))}; continue; }     // movn
            if ((i & 0xFF800000u) == 0xF2800000u) {                                                                                              // movk
                const int sh = 16 * int((i >> 21) & 3);
                if (r[rd].k == 1) r[rd].v = int64_t((uint64_t(r[rd].v) & ~(uint64_t(0xFFFF) << sh)) | (uint64_t((i >> 5) & 0xFFFF) << sh));
                continue;
            }
            if ((i & 0xFFE0FFE0u) == 0xAA0003E0u) { r[rd] = rm == 29 ? Val{2, 0} : rm == 31 ? Val{1, 0} : r[rm]; if (rm == 29) no(pc, "x29 itself as an address"); continue; }
            if ((i & 0xFFE0FC00u) == 0x8B000000u) {                                                       // add of two registers
                const Val a = rn == 31 ? Val{1, 0} : rn == 29 ? Val{2, 0} : r[rn], b = rm == 31 ? Val{1, 0} : rm == 29 ? Val{2, 0} : r[rm];
                Val v;
                if (a.k && b.k && a.k + b.k <= 3) { v.k = a.k == 2 || b.k == 2 ? 2 : 1; v.v = int64_t(uint64_t(a.v) + uint64_t(b.v)); }
                if (rn == 29 || rm == 29) {
                    ++addresses;
                    if (v.k != 2) no(pc, "x29 and a number that is not known");
                    else if (v.v >= 0 || v.v < -frame) no(pc, "an address outside the frame: x29" + std::to_string(v.v));
                }
                if (rd != 31) r[rd] = v;
                continue;
            }
            const bool imm9 = (i & 0x3B200C00u) == 0x38000000u, imm12 = (i & 0x3B000000u) == 0x39000000u, index = (i & 0x3B200C00u) == 0x38200800u;
            if (imm9 || imm12 || index) {
                const int64_t n = int64_t(1) << (i >> 30);
                const bool fp = (i >> 26) & 1, load = ((i >> 22) & 3) != 0;
                const Val b = value(rn);
                if (b.k == 2 && !(rn == 13 && b.v == 16)) touch(pc, b.v + (imm9 ? int64_t(int32_t(i << 11) >> 23) : imm12 ? int64_t((i >> 10) & 0xFFF) * n : 0), n);
                if (load && !fp && rd != 31) r[rd] = Val{};
                continue;
            }
            if ((i & 0x3A000000u) == 0x28000000u) { no(pc, "a pair access this reader does not know"); continue; }
            if ((i & 0xFC000000u) == 0x94000000u || (i & 0xFFFFFC1Fu) == 0xD63F0000u) { for (int k = 0; k < 19; ++k) r[k] = Val{}; continue; }   // a call
            if (rd < 29) r[rd] = Val{};                                                                   // anything else: what it wrote is not known
        }
    }
};

void run_random(uint64_t seed, int count) {
    const std::vector<Case> cases = make_cases();
    const std::vector<std::string> sp = specs();
    std::vector<CodeGenCtx> ctxs;
    for (const auto& s : sp) ctxs.push_back(make_ctx(s));
    std::mt19937_64 g(seed);
    auto pick = [&](int n) { return int(g() % uint64_t(n)); };
    size_t ok = 0, refused = 0, accesses = 0, addresses = 0;
    for (int k = 0; k < count; ++k) {
        ThinFunction f; f.name = "random"; f.ret_type = &type_i64();
        f.frame.frame_size = kFrame; f.frame.rbx_save_offset = -8; f.rodata.assign(400, 7);
        ThinBlock b; b.id = 0;
        setup(b);
        VReg next = 100;
        std::string text;
        const int n = 1 + pick(6);
        for (int j = 0; j < n; ++j) {
            const Case& c = cases[size_t(pick(int(cases.size())))];
            int32_t at;
            switch (pick(10)) {
            case 0: at = pick(64) - 40; break;                                         // around x29
            case 1: at = -kFrame - 320 + pick(400); break;                             // around the bottom (the generator's own homes lie below the frame)
            case 2: at = int32_t(g()) ; break;
            default: at = -400 - pick(560); break;
            }
            std::vector<ThinInstr> v = c.make(at);
            text += (text.empty() ? "" : "; ") + c.name + " at " + std::to_string(at);
            for (ThinInstr& i : v) {                                                   // VRegs of its own for every instruction
                auto mv = [&](VReg& r) { if (r >= vR) r = next + (r - vR); };
                mv(i.dst); mv(i.src1); mv(i.src2);
                for (size_t a = 0; a < i.args.size(); ++a) mv(i.args[a]);
                b.instrs.push_back(i);
            }
            if (c.kind != kNone && pick(2)) {
                ThinBlock t; read_it(t, c.kind, VReg(next + 10), -640 - 24 * j);
                for (ThinInstr& i : t.instrs) { if (i.src1 == vR) i.src1 = next; b.instrs.push_back(i); }
            }
            next += 20;
        }
        b.term.kind = TermKind::Return; b.term.ret = vA;
        f.blocks.push_back(b);
        const size_t s = size_t(pick(int(sp.size())));
        std::string why; CompiledFn cf;
        if (emits(f, ctxs[s], why, &cf) != 0) { ++refused; continue; }
        ++ok;
        Reader rd(cf.bytes);
        rd.run();
        accesses += rd.accesses; addresses += rd.addresses;
        if (!rd.bad.empty()) fail("seed " + std::to_string(seed) + ", function " + std::to_string(k) + ", options '" + sp[s] + "': accepted, but " + rd.bad + " (" + text + ")");
    }
    if (!g_quiet) std::printf("machine code: seed %llu, %d functions, %zu refused, %zu accepted and read: %zu accesses and %zu addresses of the frame\n",
                              (unsigned long long)seed, count, refused, ok, accesses, addresses);
    if (ok < size_t(count) / 10 || refused < size_t(count) / 20 || accesses < ok * 10 || addresses < ok / 2) fail("the random functions no longer reach what they are for");
}

void run_all(uint64_t seed, int count, bool quick) {
    for (Target t : {kArm64, kSysV, kWin64}) {
        g_target = t;
        run_table(quick ? std::vector<std::string>{"0", "1", "2"} : specs());
        run_frame_fields();
    }
    g_target = kArm64;
    run_random(seed, count);
}

}  // namespace

int main(int argc, char** argv) {
    uint64_t seed = 1; int count = 20000;
    bool quick = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--quick")) quick = true;
        else if (i + 1 < argc && !std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[++i], nullptr, 10);
        else if (i + 1 < argc && !std::strcmp(argv[i], "--count")) count = std::atoi(argv[++i]);
        else { std::printf("usage: emit_places_test [--quick] [--seed S] [--count N]\n"); return 2; }
    }
#ifdef EMBER_ARM64_PLACE_FAULTS
    int missed = 0;
    for (int f = 1; f <= 12; ++f) {
        ember::g_arm64_place_fault = f;
        g_fail = 0; g_quiet = true;
        run_table({"0", "1", "2"}); run_frame_fields();
        const int by_table = g_fail;
        g_fail = 0;
        run_random(seed, count);
        std::printf("fault %d: %d wrong in the table, %d in the machine code%s\n", f, by_table, g_fail, by_table ? "" : "   NOT FOUND");
        if (by_table == 0) ++missed;
    }
    ember::g_arm64_place_fault = 0;
    for (int f = 5; f <= 8; ++f) {
        ember::g_jit_mutant = f;
        g_fail = 0;
        for (Target t : {kSysV, kWin64}) { g_target = t; run_table({"0", "1", "2"}); run_frame_fields(); }
        std::printf("x64, fault %d: %d wrong in the table%s\n", f, g_fail, g_fail ? "" : "   NOT FOUND");
        if (g_fail == 0) ++missed;
    }
    ember::g_jit_mutant = 0; g_target = kArm64;
    g_fail = 0; g_quiet = false;
    run_all(seed, count, quick);
    std::printf("%s\n", missed == 0 && g_fail == 0 ? "ALL FAULTS FOUND" : "CONTROL FAILED");
    return missed == 0 && g_fail == 0 ? 0 : 1;
#else
    run_all(seed, count, quick);
    std::printf("%s (%d failures)\n", g_fail == 0 ? "ALL PASS" : "FAILED", g_fail);
    return g_fail == 0 ? 0 : 1;
#endif
}
