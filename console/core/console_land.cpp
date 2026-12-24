// console_land.cpp - see console_land.hpp.
#include "console_land.hpp"

#include "binding_builder.hpp"
#include "console_vox.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"

namespace ember::console {

const char* const kLandDriverName = "ember_land_driver";

namespace {
int64_t n_land_x() {
    int64_t x = 0, z = 0;
    return vox::land_active(&x, &z) ? x : 0;
}
int64_t n_land_z() {
    int64_t x = 0, z = 0;
    return vox::land_active(&x, &z) ? z : 0;
}
}  // namespace

bool land_prepare(Program& prog, LandPrep& prep, std::string* err, uint32_t* line, uint32_t* col) {
    prep = LandPrep{};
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
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

}  // namespace ember::console
