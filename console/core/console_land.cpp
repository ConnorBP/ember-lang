// console_land.cpp - see console_land.hpp.
#include "console_land.hpp"

#include <algorithm>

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
int64_t n_land_rule() { return vox::land_rule_now(); }
int64_t n_far_rule() { return vox::far_rule_now(); }

// `@land(2)` / `@far(2)`: the number of the newest rule (1 or more); a plain `@land` is rule 1. Returns false and says why when the number is not one.
bool rule_number(const FuncDecl& f, const Annotation& a, int* out, std::string* err, uint32_t* line, uint32_t* col) {
    *out = 1;
    if (a.args.empty()) return true;
    bool ok = a.args.size() == 1 && !a.args[0].empty() && a.args[0].size() <= 5;
    long v = 0;
    if (ok) for (char c : a.args[0]) { if (c < '0' || c > '9') { ok = false; break; } v = v * 10 + (c - '0'); }
    if (!ok || v < 1 || v > 9999) {
        *err = "@" + a.name + " takes the number of the newest land rule, a whole number from 1 to 9999: `@" + a.name + "(2)`";
        *line = f.loc.line; *col = f.loc.col;
        return false;
    }
    *out = int(v);
    return true;
}
const Annotation* find_ann(const FuncDecl& f, const char* name) {
    for (const Annotation& a : f.annotations) if (a.name == name) return &a;
    return nullptr;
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
    int far_newest = 1;
    bool far_param = false;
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
        if (!rule_number(*far_found, *find_ann(*far_found, "far"), &far_newest, err, line, col)) return false;
        far_param = far_found->params.size() == 3;
        bool far_ok = far_param ? (far_found->ret && far_found->ret->is_int() && !far_found->is_lambda && !far_found->is_coroutine && host_return_ok(*far_found->ret, false)) : host_signature_ok(*far_found, HostThunk::I64I64, &why);
        if (far_param) for (const auto& p : far_found->params) far_ok = far_ok && p.ty && host_param_ok(*p.ty);
        if (!far_ok && why.empty()) why = "each parameter is an i64";
        if (!far_ok || !far_found->ret || !far_found->ret->is_int()) {
            *err = "@far function '" + far_found->name + "' takes the block in the middle of a cell as (x: i64, z: i64), and the rule it is to be made with as a third (rule: i64), and returns far(height, block), an i64" + (why.empty() ? std::string() : ": " + why);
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
        prep.far_rule_param = far_param;
        const std::string drv = std::string("fn ") + kFarDriverName + "() -> i64 { return " + far_found->name + (far_param ? "(__far_x(), __far_z(), __far_rule()); }\n" : "(__far_x(), __far_z()); }\n");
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
    if (!found) {
        prep.newest = far_newest;
        if (far_found && far_newest > 1 && !far_param) {
            *err = "@far(" + std::to_string(far_newest) + ") takes the rule as its last parameter (x: i64, z: i64, rule: i64)";
            *line = far_found->loc.line; *col = far_found->loc.col;
            return false;
        }
        return true;
    }
    std::string why;
    int land_newest = 1;
    if (!rule_number(*found, *find_ann(*found, "land"), &land_newest, err, line, col)) return false;
    const bool land_param = found->params.size() == 3;
    bool land_ok = land_param ? (!found->is_lambda && !found->is_coroutine && host_return_ok(found->ret ? *found->ret : Type{}, false)) : host_signature_ok(*found, HostThunk::I64I64, &why);
    if (land_param) for (const auto& p : found->params) land_ok = land_ok && p.ty && host_param_ok(*p.ty);
    if (!land_ok) {
        if (why.empty()) why = "each of the three is an i64, and the function returns nothing or a number";
        *err = "@land function '" + found->name + "' takes the first column of a piece as (x0: i64, z0: i64), and the rule it is to be made with as a third (rule: i64): " + why;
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
    if ((land_newest > 1 && !land_param) || (far_found && far_newest > 1 && !far_param)) {
        *err = "a function with the number of a newer rule, `@land(" + std::to_string(std::max(land_newest, far_newest)) + ")`, takes the rule as its last parameter (x0: i64, z0: i64, rule: i64): it must make old pieces the way it did";
        *line = found->loc.line; *col = found->loc.col;
        return false;
    }
    if (far_found && far_newest != land_newest) {
        *err = "@land(" + std::to_string(land_newest) + ") and @far(" + std::to_string(far_newest) + ") name different newest rules: the far map must use the rule of the near land";
        *line = found->loc.line; *col = found->loc.col;
        return false;
    }
    prep.newest = land_newest;
    prep.land_rule_param = land_param;
    prep.active = true;
    prep.name = found->name;
    const std::string drv = std::string("fn ") + kLandDriverName + "() -> i64 { " + found->name + (land_param ? "(__land_x(), __land_z(), __land_rule()); return 0; }\n" : "(__land_x(), __land_z()); return 0; }\n");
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
    b.add("__land_rule", I, {}, (void*)&n_land_rule);
    b.add("__far_rule", I, {}, (void*)&n_far_rule);
    b.add("__far_x", I, {}, (void*)&n_far_x);
    b.add("__far_z", I, {}, (void*)&n_far_z);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

}  // namespace ember::console
