// for_each_map_test - pins the iterable() hook's map + host-collection cases:
//   for (k in map_handle) -> map_length + map_key_at (ascending key order)
//   for (v in host_handle) -> a registered HostIterable descriptor.
// Direct-value probes (i64 read straight from the JIT entry). Also pins
// break/continue/return, empty + nested iteration, and `for (x in 42)` rejection.
#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/jit_memory.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/globals.hpp"
#include "ext_array.hpp"
#include "ext_map.hpp"
#include "../src/binding_builder.hpp"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;


// Custom host iterable: host_new() mints handle 7; host_len(h)=4; host_at(h,i)=100+i*i.
extern "C" {
static int64_t n_host_new() { return 7; }
static int64_t n_host_len(int64_t h) { return h == 7 ? 4 : 0; }
static int64_t n_host_at(int64_t h, int64_t i) { return h == 7 ? 100 + i * i : -1; }
}
static void register_test_host(std::unordered_map<std::string, NativeSig>& m) {
    BindingBuilder b;
    b.add("host_new", type_i64(), {}, (void*)&n_host_new);
    b.add("host_len", type_i64(), {type_i64()}, (void*)&n_host_len);
    b.add("host_at",  type_i64(), {type_i64(), type_i64()}, (void*)&n_host_at);
    NativeTable t = b.build();
    for (auto& kv : t.natives) m[kv.first] = std::move(kv.second);
}

struct M {
    std::vector<CompiledFn> fns;
    std::unique_ptr<DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    GlobalsBlock gb;
    std::vector<uint8_t> gbs;
    Program prog;
    M() : table(std::make_unique<DispatchTable>(0)) {}
};

static int g_fail = 0;
static void ck(bool c, const char* m) {
    std::printf("[%s] %s\n", c ? "PASS" : "FAIL", m);
    if (!c) g_fail = 1;
}

// Compile `src` through the full pipeline with the array extension natives
// registered. Returns nullptr + prints the stage on any failure (so a
// sema/codegen regression surfaces as a compile FAIL, not a wrong exit code).
static std::unique_ptr<M> compile(const std::string& src) {
    auto m = std::make_unique<M>();
    auto lr = tokenize(src, "<for_each_map>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return nullptr; }
    m->prog = std::move(pr.program);
    int si = 0;
    for (auto& fn : m->prog.funcs) { m->slots[fn.name] = si++; fn.slot = m->slots[fn.name]; }
    // Register the array extension natives (array_new/array_length/array_get_*/
    // array_set_*). The for-each lowering calls array_length + array_get_*.
    std::unordered_map<std::string, NativeSig> natives;
    ext_array::register_natives(natives);
    ext_map::register_natives(natives);
    register_test_host(natives);
    auto layouts = build_struct_layouts(m->prog);
    m->prog.string_xor_key = 0;  // no string literals in these probes
    auto sr = sema(m->prog, natives, m->slots, 0, nullptr, &layouts);
    if (!sr.ok) {
        std::printf("FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("  line %u: %s\n", e.line, e.msg.c_str());
        return nullptr;
    }
    m->gbs.assign(m->prog.globals.size() * 8, 0);
    m->gb.base = int64_t(m->gbs.data());
    { uint32_t gi = 0; for (auto& g : m->prog.globals) { m->gb.index[g.name] = gi++; m->gb.types[g.name] = g.ty.get(); } }
    g_globals_for_codegen = &m->gb;
    m->table = std::make_unique<DispatchTable>(m->prog.funcs.size());
    CodeGenCtx ctx;
    ctx.globals_base = m->gb.base;
    ctx.dispatch_base = int64_t(m->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &m->slots;
    ctx.structs = &layouts;
    for (auto& fn : m->prog.funcs) {
        auto cf = compile_func(fn, ctx);
        if (!finalize(cf)) { std::printf("FAIL: alloc_executable for %s\n", fn.name.c_str()); return nullptr; }
        m->table->set(fn.slot, cf.entry);
        m->fns.push_back(std::move(cf));
    }
    return m;
}

// Call a no-arg script fn that returns i64. The i64 return value IS the
// assertion signal (read directly out of rax by the C host - a non-circular
// direct-value probe, NOT an in-language comparison).
static int64_t call0_i64(M& m, const std::string& fn) {
    auto it = m.slots.find(fn);
    if (it == m.slots.end()) return -1;
    void* e = m.table->get(it->second);
    using F = int64_t (*)();
    return reinterpret_cast<F>(e)();
}

int main() {
    ext_map::reset();
    ext_array::reset();
    register_host_iterable(HostIterable{"host_new", "host_len", "host_at", Prim::I64});
    std::printf("=== for-each over map / host iterables ===\n\n");
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 30, 3); map_set(m, -5, 9); map_set(m, 10, 1); map_set(m, 20, 2);\n"
            "    let mut d: i64 = 0;\n"
            "    for (k in m) { d = d * 100 + (k + 5); }\n"
            "    return d;\n"
            "}\n"
            );
        if (!m) ck(false, "[1] sorted ascending key order (digest 152535) (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 152535LL, "[1] sorted ascending key order (digest 152535)"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    let mut n: i64 = 0;\n"
            "    for (k in m) { n = n + 1; }\n"
            "    return n;\n"
            "}\n"
            );
        if (!m) ck(false, "[2] empty map: body never runs (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 0LL, "[2] empty map: body never runs"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let a: i64 = map_new();\n"
            "    let b: i64 = map_new();\n"
            "    map_set(a, 1, 0); map_set(a, 2, 0); map_set(a, 3, 0);\n"
            "    map_set(b, 10, 0); map_set(b, 20, 0);\n"
            "    let mut s: i64 = 0;\n"
            "    for (x in a) { for (y in b) { s = s + x * y; } }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[3] nested for over two maps: (1+2+3)*(10+20)=180 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 180LL, "[3] nested for over two maps: (1+2+3)*(10+20)=180"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let a: i64 = map_new();\n"
            "    map_set(a, 1, 0); map_set(a, 2, 0); map_set(a, 3, 0);\n"
            "    let mut s: i64 = 0;\n"
            "    for (x in a) { for (y in a) { s = s + x + y; } }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[4] nested for over the SAME map (3x3 key sum = 36) (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 36LL, "[4] nested for over the SAME map (3x3 key sum = 36)"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 5, 0); map_set(m, 4, 0); map_set(m, 3, 0); map_set(m, 2, 0); map_set(m, 1, 0);\n"
            "    let mut s: i64 = 0;\n"
            "    for (k in m) { if (k == 4) { break; } s = s + k; }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[5] break stops at key 4 -> 6 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 6LL, "[5] break stops at key 4 -> 6"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 5, 0); map_set(m, 4, 0); map_set(m, 3, 0); map_set(m, 2, 0); map_set(m, 1, 0);\n"
            "    let mut s: i64 = 0;\n"
            "    for (k in m) { if (k == 2) { continue; } s = s + k; }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[6] continue skips key 2 -> 13 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 13LL, "[6] continue skips key 2 -> 13"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 15, 0); map_set(m, 5, 0); map_set(m, 10, 0);\n"
            "    for (k in m) { if (k >= 10) { return k; } }\n"
            "    return -1;\n"
            "}\n"
            );
        if (!m) ck(false, "[7] return from inside loop (inline loop) -> 10 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 10LL, "[7] return from inside loop (inline loop) -> 10"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 1, 1); map_set(m, 2, 4); map_set(m, 3, 9);\n"
            "    let mut s: i64 = 0;\n"
            "    for (k in m) { s = s + map_get(m, k); map_set(m, k, 0); }\n"
            "    let mut z: i64 = 0;\n"
            "    for (k in m) { z = z + map_get(m, k); }\n"
            "    return s * 100 + z;\n"
            "}\n"
            );
        if (!m) ck(false, "[8] map_get/map_set in body: sum of squares 14, then zeroed -> 14*100+0 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 1400LL, "[8] map_get/map_set in body: sum of squares 14, then zeroed -> 14*100+0"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let m: i64 = map_new();\n"
            "    map_set(m, 3, 0); map_set(m, 1, 0); map_set(m, 2, 0);\n"
            "    let b = m;\n"
            "    map_remove(m, 2);\n"
            "    let mut s: i64 = 0;\n"
            "    for (k in b) { s = s + k; }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[9] alias + remove, re-iterate: {1,3} -> 4 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 4LL, "[9] alias + remove, re-iterate: {1,3} -> 4"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let h: i64 = host_new();\n"
            "    let mut s: i64 = 0;\n"
            "    for (v in h) { s = s + v; }\n"
            "    return s;\n"
            "}\n"
            );
        if (!m) ck(false, "[10] custom host iterable (host_new/host_len/host_at): 414 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 414LL, "[10] custom host iterable (host_new/host_len/host_at): 414"); }
    }
    {
        auto m = compile(
            "fn main() -> i64 {\n"
            "    let mut n: i64 = 0;\n"
            "    for (k in map_new()) { n = n + 1; }\n"
            "    return n;\n"
            "}\n"
            );
        if (!m) ck(false, "[11] inline map_new() iterable -> empty 0 (compile)");
        else { int64_t r = call0_i64(*m, "main"); std::printf("  -> %lld\n", (long long)r); ck(r == 0LL, "[11] inline map_new() iterable -> empty 0"); }
    }
    {
        // [12] a bare i64 is still rejected, as is an untagged i64 variable.
        auto m = compile("fn main() -> i64 { for (x in 42) { return x; } return 0; }\n");
        ck(!m, "[12] for (x in 42) rejected by sema");
        auto m2 = compile("fn f(h: i64) -> i64 { for (x in h) { return x; } return 0; }\nfn main() -> i64 { return 0; }\n");
        ck(!m2, "[12b] for (x in untagged i64 param) rejected by sema");
    }
    ck(register_host_iterable(HostIterable{"host_new2", "host_len", "host_at", Prim::I64}), "[13] register_host_iterable accepts descriptor");
    ck(!register_host_iterable(HostIterable{}), "[13b] register_host_iterable rejects empty descriptor");
    ck(find_host_iterable_by_ctor("map_new") != nullptr, "[13c] map descriptor pre-registered");

    std::printf("\nfor-each map/host regression: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
