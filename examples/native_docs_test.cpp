// Standalone test for header-only GA-TOOL-05 native reference exporter.
#include "../src/native_docs.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

int main() {
    using namespace ember;
    std::unordered_map<std::string, NativeSig> m;

    NativeSig internal;
    internal.name = "__ember_gc_alloc_env";
    internal.ret = make_prim(Prim::I64);
    m[internal.name] = internal;

    NativeSig sqrt_s;
    sqrt_s.name = "sqrt";
    sqrt_s.ret = make_prim(Prim::F32);
    sqrt_s.params = {make_prim(Prim::F32)};
    m[sqrt_s.name] = sqrt_s;

    NativeSig v3;
    v3.name = "vec3_new";
    v3.ret.prim = Prim::I64;
    v3.ret.struct_name = "vec3";
    v3.params = {make_prim(Prim::F32), make_prim(Prim::F32), make_prim(Prim::F32)};
    m[v3.name] = v3;

    NativeSig rd;
    rd.name = "blob_load";
    rd.ret = make_prim(Prim::I64);
    Type sl;
    sl.is_slice = true;
    sl.elem = std::make_shared<Type>(make_prim(Prim::U8));
    rd.params = {make_prim(Prim::I64), sl};
    rd.permission = 1;
    rd.slice_written = true;
    m[rd.name] = rd;

    std::unordered_map<std::string, std::string> docs = {
        {"sqrt", "Square root (f32)."},
        {"blob_load", "Loads a blob|chunk into dst."},
    };

    const std::string js = native_docs::render_json(m, &docs, false);
    CHECK(js.find("__ember_gc_alloc_env") == std::string::npos, "internal hidden by default in json");
    CHECK(js.find("\"name\":\"blob_load\"") < js.find("\"name\":\"sqrt\""), "sorted deterministically");
    CHECK(js.find("blob_load(i64, u8[]) -> i64") != std::string::npos, "slice type formatted");
    CHECK(js.find("vec3_new(f32, f32, f32) -> vec3") != std::string::npos, "struct handle formatted");
    CHECK(js.find("\"slice_written\":true") != std::string::npos, "flags exported in json");

    const std::string js_all = native_docs::render_json(m, &docs, true);
    CHECK(js_all.find("__ember_gc_alloc_env") != std::string::npos, "internal shown when requested");

    const std::string md = native_docs::render_markdown(m, &docs, false);
    CHECK(md.find("| `sqrt` | `sqrt(f32) -> f32` | 0 | - | Square root (f32). |") != std::string::npos,
          "markdown row exact");
    CHECK(md.find("blob\\|chunk") != std::string::npos, "markdown pipe escaped");
    CHECK(md.find("| wr |") != std::string::npos, "markdown flag column set");

    if (g_fail != 0) return 1;
    std::printf("native_docs_test: PASS\n");
    return 0;
}
