// interp_native_shapes_test: which native shapes the ThinIR interpreter's TYPED list has (the only native call in WebAssembly).
// A shape the list lacks is still callable natively through native_call_generic, but a native with it could not run in the
// browser: the console's own check (validate_native_shapes) and this table keep the list and the natives from drifting apart.
#include "ast.hpp"
#include "sema.hpp"
#include "thin_interp.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace ember;

namespace {
int g_fail = 0;
void ok(bool c, const std::string& what) { if (!c) { std::printf("FAIL: %s\n", what.c_str()); ++g_fail; } }

int g_marker_calls = 0;
int64_t marker_native(int64_t a, float b) { ++g_marker_calls; return a + int64_t(b); }

Type of(char k) {
    switch (k) {
        case 'I': return type_i64();
        case 'F': return type_f32();
        case 'D': return type_f64();
        case 'P': return make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        default:  return type_void();
    }
}
// words: one letter per parameter (I i64, F f32, D f64, P slice); ret: I F D V
bool typed(const std::string& words, char ret) {
    NativeSig s;
    s.name = "shape_" + words + "_" + std::string(1, ret);
    s.ret = of(ret);
    for (char c : words) s.params.push_back(of(c));
    return interp_native_shape_typed(s);
}
}  // namespace

int main() {
    // in the list: the old shapes and the mixes added with the general call
    const char* have[] = {"", "I", "II", "III", "IIII", "IIIII", "IIIIII", "IIIIIII", "IIIIIIII", "F", "FF", "FFF", "FFFF", "D", "DD", "DDD",
                          "IF", "FI", "IIF", "IFI", "IFF", "IDD", "IFDI", "FDFD", "DI", "ID", "P", "PI", "PP"};   // a P is a slice: two words, pointer and length
    for (const char* w : have)
        for (char r : {'I', 'F', 'D', 'V'}) {
            const std::string ws = w;
            // the dispatcher takes a pointer-first shape only with an int or void return (the slice natives of the standard set)
            if (!ws.empty() && ws[0] == 'P' && (r == 'F' || r == 'D')) continue;
            if (ws == "PP" && r != 'I') continue;
            if (ws.size() >= 5 && ws.find_first_not_of('I') != std::string::npos) continue;
            ok(typed(ws, r), "shape " + ws + " -> " + std::string(1, r) + " is in the typed list");
        }
    // out of the list (natively the general call takes them; WebAssembly cannot)
    ok(!typed("FFFFF", 'F'), "five floats are not in the typed list");
    ok(!typed("IFIFI", 'I'), "five mixed words are not in the typed list");
    ok(!typed("IIIIIIIII", 'I'), "nine whole numbers are not in the typed list");
    ok(!typed("DDDDD", 'D'), "five doubles are not in the typed list");
    // The query calls nothing of the native, whatever pointer the native carries (in WebAssembly a call through a pointer of
    // another type is a trap: the console's check, which runs there too, must never make one).
    {
        NativeSig s;
        s.name = "shape_marker";
        s.ret = type_i64();
        s.params = {type_i64(), type_f32()};
        s.fn_ptr = reinterpret_cast<void*>(&marker_native);
        ok(interp_native_shape_typed(s), "the marker's shape is in the typed list");
        ok(g_marker_calls == 0, "the shape query does not call the native");
    }
    std::printf("interp_native_shapes: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
