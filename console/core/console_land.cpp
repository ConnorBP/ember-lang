// console_land.cpp - see console_land.hpp.
#include "console_land.hpp"

#include "binding_builder.hpp"
#include "console_vox.hpp"
#include "console_vox_far.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"

namespace ember::console {

const char* const kLandDriverName = "ember_land_driver";
const char* const kFarDriverName = "ember_far_driver";
const char* const kWakeDriverName = "ember_wake_driver";

namespace {
int64_t g_wake_id = 0, g_wake_kind = 0, g_wake_slept = 0;
int64_t n_wake_id() { return g_wake_id; }
int64_t n_wake_kind() { return g_wake_kind; }
int64_t n_wake_slept() { return g_wake_slept; }
int64_t n_land_x() {
    int64_t x = 0, z = 0;
    return vox::land_active(&x, &z) ? x : 0;
}
int64_t n_land_z() {
    int64_t x = 0, z = 0;
    return vox::land_active(&x, &z) ? z : 0;
}
int64_t n_far_x() {
    int64_t x = 0, z = 0;
    return vox::far_active_xz(&x, &z) ? x : 0;
}
int64_t n_far_z() {
    int64_t x = 0, z = 0;
    return vox::far_active_xz(&x, &z) ? z : 0;
}
}  // namespace

void wake_current_set(int64_t id, int64_t kind, int64_t slept) { g_wake_id = id; g_wake_kind = kind; g_wake_slept = slept; }

bool land_prepare(Program& prog, LandPrep& prep, std::string* err, uint32_t* line, uint32_t* col) {
    prep = LandPrep{};
    // @wake: one at most; takes (id, kind, slept), three integers, and gives nothing. Done first: the driver is appended to the functions, which may move them.
    {
        const FuncDecl* wf = nullptr;
        for (const FuncDecl& f : prog.funcs)
            for (const Annotation& a : f.annotations)
                if (a.name == "wake") {
                    if (wf) {
                        *err = "more than one @wake function";
                        *line = f.loc.line;
                        *col = f.loc.col;
                        return false;
                    }
                    wf = &f;
                }
        if (wf) {
            std::vector<Type> ps;
            for (const auto& p : wf->params) ps.push_back(p.ty ? *p.ty : Type{});
            bool ok = !wf->is_lambda && !wf->is_coroutine && ps.size() == 3 && host_return_ok(wf->ret ? *wf->ret : Type{}, false);
            for (const Type& t : ps) ok = ok && host_param_ok(t);
            if (!ok) {
                *err = "@wake function '" + wf->name + "' takes the thing as (id: i64, kind: i64, slept: i64) (the ticks it slept) and returns nothing";
                *line = wf->loc.line;
                *col = wf->loc.col;
                return false;
            }
            for (const FuncDecl& f : prog.funcs)
                if (f.name == kWakeDriverName) {
                    *err = std::string("the name ") + kWakeDriverName + " is the console's";
                    *line = f.loc.line;
                    *col = f.loc.col;
                    return false;
                }
            prep.wake_active = true;
            prep.wake_name = wf->name;
            const std::string drv = std::string("fn ") + kWakeDriverName + "() -> i64 { " + wf->name + "(__wake_id(), __wake_kind(), __wake_slept()); return 0; }\n";
            LexResult lr = tokenize(drv, "<wake-driver>");
            if (!lr.ok) { *err = "internal: the wake driver did not lex"; *line = *col = 0; return false; }
            ParseResult pr = parse(std::move(lr.toks));
            if (!pr.ok) { *err = "internal: the wake driver did not parse"; *line = *col = 0; return false; }
            for (FuncDecl& f : pr.program.funcs) prog.funcs.push_back(std::move(f));
        }
    }
    const FuncDecl* found = nullptr;
    for (const FuncDecl& f : prog.funcs)
        for (const Annotation& a : f.annotations)
            if (a.name == "land") {
                if (found) {
                    *err = "more than one @land function";
                    *line = f.loc.line;
                    *col = f.loc.col;
                    return false;
                }
                found = &f;
            }
    // @far: the same for the far map (one at most; takes the block's x and z, gives an integer)
    const FuncDecl* far_found = nullptr;
    for (const FuncDecl& f : prog.funcs)
        for (const Annotation& a : f.annotations)
            if (a.name == "far") {
                if (far_found) {
                    *err = "more than one @far function";
                    *line = f.loc.line;
                    *col = f.loc.col;
                    return false;
                }
                far_found = &f;
            }
    if (far_found) {
        std::string why;
        if (!host_signature_ok(*far_found, HostThunk::I64I64, &why) || !far_found->ret || !far_found->ret->is_int()) {
            *err = "@far function '" + far_found->name + "' takes the block in the middle of a cell as (x: i64, z: i64) and returns far(height, block), an i64" + (why.empty() ? std::string() : ": " + why);
            *line = far_found->loc.line;
            *col = far_found->loc.col;
            return false;
        }
        for (const FuncDecl& f : prog.funcs)
            if (f.name == kFarDriverName) {
                *err = std::string("the name ") + kFarDriverName + " is the console's";
                *line = f.loc.line;
                *col = f.loc.col;
                return false;
            }
        prep.far_active = true;
        prep.far_name = far_found->name;
        const std::string drv = std::string("fn ") + kFarDriverName + "() -> i64 { return " + far_found->name + "(__far_x(), __far_z()); }\n";
        LexResult lr = tokenize(drv, "<far-driver>");
        if (!lr.ok) { *err = "internal: the far driver did not lex"; *line = *col = 0; return false; }
        ParseResult pr = parse(std::move(lr.toks));
        if (!pr.ok) { *err = "internal: the far driver did not parse"; *line = *col = 0; return false; }
        for (FuncDecl& f : pr.program.funcs) prog.funcs.push_back(std::move(f));
        // (the push may move the vector's storage: the pointer to the @land function is taken again)
        found = nullptr;
        for (const FuncDecl& f : prog.funcs)
            for (const Annotation& a : f.annotations)
                if (a.name == "land") found = &f;
    }
    if (!found) return true;
    std::string why;
    if (!host_signature_ok(*found, HostThunk::I64I64, &why)) {
        *err = "@land function '" + found->name + "' takes the first column of a piece as (x0: i64, z0: i64): " + why;
        *line = found->loc.line;
        *col = found->loc.col;
        return false;
    }
    for (const FuncDecl& f : prog.funcs)
        if (f.name == kLandDriverName) {
            *err = std::string("the name ") + kLandDriverName + " is the console's";
            *line = f.loc.line;
            *col = f.loc.col;
            return false;
        }
    prep.active = true;
    prep.name = found->name;
    const std::string drv = std::string("fn ") + kLandDriverName + "() -> i64 { " + found->name + "(__land_x(), __land_z()); return 0; }\n";
    LexResult lr = tokenize(drv, "<land-driver>");
    if (!lr.ok) { *err = "internal: the land driver did not lex"; *line = *col = 0; return false; }
    ParseResult pr = parse(std::move(lr.toks));
    if (!pr.ok) { *err = "internal: the land driver did not parse"; *line = *col = 0; return false; }
    for (FuncDecl& f : pr.program.funcs) prog.funcs.push_back(std::move(f));
    return true;
}

void register_land_natives(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    const Type I = type_i64();
    b.add("__land_x", I, {}, (void*)&n_land_x);
    b.add("__land_z", I, {}, (void*)&n_land_z);
    b.add("__wake_id", I, {}, (void*)&n_wake_id);
    b.add("__wake_kind", I, {}, (void*)&n_wake_kind);
    b.add("__wake_slept", I, {}, (void*)&n_wake_slept);
    b.add("__far_x", I, {}, (void*)&n_far_x);
    b.add("__far_z", I, {}, (void*)&n_far_z);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

}  // namespace ember::console
