// backend_conf_runner - runs one script's entry points on the ThinIR interpreter and the native JIT of this host, and writes the
// WebAssembly module for the same IR. Part of the backend conformance suite (docs/planning/plan_WASM_BACKEND.md section 8).
//
//   backend_conf_runner [--passes SPEC] [--mutant N] [--interp-audit] [--interp-fault N] [--wasm-out FILE] [--cases a,b,c] [--no-interp] [--no-jit] FILE
//
// Output, one line per case and backend, identical in form on every backend so the driver can compare them as text:
//   <backend> <fn> RESULT <hex>  UNITS <n> GHASH <hash>
//   <backend> <fn> TRAP <reason> LOC <line>:<col> OPS <a>,<b>|- UNITS <n> GHASH <hash>
// A script the wasm emitter refuses prints `REFUSED <construct>` lines (one per reason) and `wasm-refused` and writes no module.
#include "../../src/codegen.hpp"
#include "../../src/context.hpp"
#include "../../src/binding_builder.hpp"
#include "../../src/dispatch_table.hpp"
#include "../../src/engine.hpp"
#include "../../src/thin_interp.hpp"
#include "../../src/trap_locs.hpp"
#include "../../src/thin_ir.hpp"
#include "../../src/thin_lower.hpp"
#include "../../src/wasm_build.hpp"
#include "../../src/store_context.hpp"
#include "../../src/list_store.hpp"
#include "ext_array.hpp"
#include "ext_audio.hpp"
#include "ext_map.hpp"
#include "ext_math.hpp"
#include "ext_mat.hpp"
#include "ext_quat.hpp"
#include "ext_string.hpp"
#include "ext_vec.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#ifndef _WIN32
#include <pthread.h>
#endif

using namespace ember;

namespace {

struct Opts {
    std::string file, passes = "default", wasm_out, cases_arg;
    int mutant = 0;
    bool interp = true, jit = true;
    int depth = 0;           // --depth N: run every back end at this call-depth limit (the module was emitted for the default)
    int64_t budget = 0;      // --budget N: run every back end with this instruction budget (0 = kBudget)
    bool debug = false;      // --debug: checked arithmetic (a signed overflow traps), as ember_cli --debug; the wasm emitter refuses it
    bool levels = false;     // --levels: the JIT also at code generation levels 1 and 2 (lines `jit1`, `jit2`): level 2 is what the handhelds run
    bool audit = false;      // print which functions the interpreter does not decode, and why
    bool imported = false;   // --wasm-out gets the imported-memory module (a host with its own memory and natives), not the self-contained one
};

constexpr int64_t kBudget = 50000000;   // keep in step with BUDGET in run_wasm.cjs

std::string hex64(uint64_t v) { char b[32]; std::snprintf(b, sizeof b, "0x%016llx", (unsigned long long)v); return b; }

uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

int64_t canon(int64_t v, const Type* t) {
    // A return value's bits as the language defines them: normalised to the declared width.
    if (!t || !t->is_int()) return v;
    switch (t->prim) {
    case Prim::Bool: case Prim::U8: return int64_t(uint8_t(v));
    case Prim::I8: return int64_t(int8_t(v));
    case Prim::U16: return int64_t(uint16_t(v));
    case Prim::I16: return int64_t(int16_t(v));
    case Prim::U32: return int64_t(uint32_t(v));
    case Prim::I32: return int64_t(int32_t(v));
    default: return v;
    }
}

struct CaseResult {
    bool trapped = false;
    int64_t value = 0;
    TrapReason reason = TrapReason::None;
    uint32_t line = 0, col = 0;
    bool has_ops = false;
    bool pending = false;     // the reason is a pending trap raised by a native: the work done is what was left when it was raised
    int64_t ops[2] = {0, 0};
    int64_t units = 0;
    uint64_t ghash = 0;
};

void print_case(const char* backend, const std::string& fn, CaseResult r) {
    // control: CONF_PERTURB=<backend> makes that backend disagree on purpose, to prove the driver reports a difference
    if (const char* pb = std::getenv("CONF_PERTURB")) if (!r.trapped && std::strcmp(pb, backend) == 0) r.value ^= 1;
    if (r.trapped) {
        char ops[96] = "-";
        if (r.has_ops) std::snprintf(ops, sizeof ops, "%lld,%lld", (long long)r.ops[0], (long long)r.ops[1]);
        std::printf("%s %s TRAP %s LOC %u:%u OPS %s UNITS %lld GHASH %016llx\n", backend, fn.c_str(), trap_reason_str(r.reason), r.line, r.col, ops,
                    (long long)r.units, (unsigned long long)r.ghash);
    } else {
        std::printf("%s %s RESULT %s UNITS %lld GHASH %016llx\n", backend, fn.c_str(), hex64(uint64_t(r.value)).c_str(), (long long)r.units,
                    (unsigned long long)r.ghash);
    }
}

void fill_trap(CaseResult& r, const context_t& ectx) {
    r.trapped = true;
    // a trap a native raised (a pending trap: a list refusing, the quota) wins over the bounds check that follows it
    r.reason = effective_trap(ectx);
    r.pending = ectx.pending_trap != TrapReason::None;
    if (std::getenv("CONF_DETAIL")) std::fprintf(stderr, "trap detail: %s\n", ectx.last_error.c_str());
    TrapLocation l = effective_trap_loc(ectx);
    if (l.known) {
        r.line = l.site.line; r.col = l.site.col;
        if (l.operand_count == 2 && !r.pending) { r.has_ops = true; r.ops[0] = l.operands[0]; r.ops[1] = l.operands[1]; }
    }
}

// ----- the test natives of the imported-memory mode (plan_WASM_BACKEND.md 12.12): one per native shape of the carts, a native that
// charges the budget, one that writes its byte slice and several that only read it. run_wasm.cjs holds the same functions in
// JavaScript, so a script that calls them runs on every backend with the same result. I is i64, P a slice, F f32, D f64, V nothing.
context_t* g_cur_ctx = nullptr;      // the context of the case being run (t_charge spends its budget)
int64_t g_tab[16];
extern "C" {
static int64_t t_k0() { return 41; }                                                  // () -> I
static void t_clear() { std::memset(g_tab, 0, sizeof g_tab); }                        // () -> V
static int64_t t_get(int64_t k) { return g_tab[k & 15]; }                             // I -> I
static void t_set1(int64_t v) { g_tab[0] = v; }                                       // I -> V
static int64_t t_add2(int64_t a, int64_t b) { return int64_t(uint64_t(a) + uint64_t(b) * 3u); }   // II -> I
static void t_set(int64_t k, int64_t v) { g_tab[k & 15] = v; }                        // II -> V
static int64_t t_add3(int64_t a, int64_t b, int64_t c) { return int64_t(uint64_t(a) * 7u + uint64_t(b) * 5u + uint64_t(c)); }   // III -> I
static void t_set3(int64_t k, int64_t a, int64_t b) { g_tab[k & 15] = int64_t(uint64_t(a) * 1000u + uint64_t(b)); }   // III -> V
static int64_t t_mix4(int64_t a, int64_t b, int64_t c, int64_t d) { return int64_t((uint64_t(a) * 1000003u) ^ (uint64_t(b) * 8191u) ^ (uint64_t(c) * 131u) ^ uint64_t(d)); }   // IIII -> I
static void t_note4(int64_t k, int64_t a, int64_t b, int64_t c) { g_tab[k & 15] += int64_t(uint64_t(a) + uint64_t(b) * 2u + uint64_t(c) * 3u); }   // IIII -> V
static int64_t t_sum(const uint8_t* p, int64_t n) { int64_t s = 0; for (int64_t i = 0; i < n; ++i) s += p[i]; return s; }   // PI -> I, reads
static void t_note_slice(const uint8_t* p, int64_t n) { g_tab[1] += n ? p[0] : -1; }  // PI -> V, reads
static int64_t t_at(const uint8_t* p, int64_t n, int64_t i) { return i >= 0 && i < n ? p[i] : -1; }   // PII -> I, reads
static int64_t t_fill(uint8_t* p, int64_t n, int64_t v) { for (int64_t i = 0; i < n; ++i) p[i] = uint8_t(v); return n; }   // PII -> I, WRITES its slice
static int64_t t_charge(int64_t n) {                                                  // I -> I: work charged to the budget
    int64_t b = g_cur_ctx->budget_remaining - n; g_cur_ctx->budget_remaining = b < 0 ? 0 : b; return b;
}
static void t_pend() { raise_pending_trap(g_cur_ctx, TrapReason::OutOfMemory, "t_pend: refused"); }   // () -> V: a pending trap
static float t_fz() { return 1.5f; }                                                  // () -> F
static float t_f1(float x) { return x * 2.0f + 0.25f; }                               // F -> F
static float t_f2(float x, float y) { return x - y * 0.5f; }                          // FF -> F
static float t_f3(float x, float y, float z) { return x * y + z; }                    // FFF -> F
static double t_d1(double x) { return x * 3.0 - 1.0; }                                // D -> D
// the mixed shapes (TODO 599: whole numbers and floats together, five whole numbers, four floats)
static int64_t t_if(int64_t a, float b) { return a * 7 + int64_t(b * 100.0f); }       // IF -> I
static int64_t t_fi(float a, int64_t b) { return b * 5 - int64_t(a * 10.0f); }        // FI -> I
static int64_t t_five(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e) { return a + b * 3 + c * 9 + d * 27 + e * 81; }   // IIIII -> I
static void t_note5(int64_t k, int64_t a, int64_t b, int64_t c, int64_t d) { g_tab[k & 15] += a + b * 2 + c * 3 + d * 4; }   // IIIII -> V
static float t_f4(float a, float b, float c, float d) { return a * 1.0f + b * 2.0f + c * 3.0f + d * 4.0f; }   // FFFF -> F
static int64_t t_f4i(float a, float b, float c, float d) { return int64_t((a + b * 2.0f + c * 4.0f + d * 8.0f) * 16.0f); }   // FFFF -> I
static double t_idd(int64_t a, double b, double c) { return double(a) * 0.5 + b * 3.0 - c; }   // IDD -> D
static double t_mix4d(int64_t a, float b, double c, int64_t d) { return double(a) * 2.0 + double(b) * 0.25 + c - double(d); }   // IFDI -> D
static float t_ifi(int64_t a, float b, int64_t c) { return float(a) * 0.5f + b + float(c) * 0.125f; }   // IFI -> F
}
void conf_reset() { std::memset(g_tab, 0, sizeof g_tab); }
std::vector<std::string> g_test_native_names;
void register_test_natives(std::unordered_map<std::string, NativeSig>& m) {
    auto U8S = []() { return make_slice(std::make_shared<Type>(make_prim(Prim::U8))); };
    const Type I = type_i64(), F = type_f32(), D = type_f64(), V = type_void();
    BindingBuilder b;
    b.add("t_k0", I, {}, (void*)&t_k0);               b.add("t_clear", V, {}, (void*)&t_clear);
    b.add("t_get", I, {I}, (void*)&t_get);            b.add("t_set1", V, {I}, (void*)&t_set1);
    b.add("t_add2", I, {I, I}, (void*)&t_add2);       b.add("t_set", V, {I, I}, (void*)&t_set);
    b.add("t_add3", I, {I, I, I}, (void*)&t_add3);    b.add("t_set3", V, {I, I, I}, (void*)&t_set3);
    b.add("t_mix4", I, {I, I, I, I}, (void*)&t_mix4); b.add("t_note4", V, {I, I, I, I}, (void*)&t_note4);
    b.add("t_sum", I, {U8S()}, (void*)&t_sum);        b.add("t_note_slice", V, {U8S()}, (void*)&t_note_slice);
    b.add("t_at", I, {U8S(), I}, (void*)&t_at);       b.add("t_fill", I, {U8S(), I}, (void*)&t_fill);
    b.add("t_charge", I, {I}, (void*)&t_charge);      b.add("t_pend", V, {}, (void*)&t_pend);
    b.add("t_fz", F, {}, (void*)&t_fz);               b.add("t_f1", F, {F}, (void*)&t_f1);
    b.add("t_f2", F, {F, F}, (void*)&t_f2);           b.add("t_f3", F, {F, F, F}, (void*)&t_f3);
    b.add("t_d1", D, {D}, (void*)&t_d1);
    b.add("t_if", I, {I, F}, (void*)&t_if);           b.add("t_fi", I, {F, I}, (void*)&t_fi);
    b.add("t_five", I, {I, I, I, I, I}, (void*)&t_five); b.add("t_note5", V, {I, I, I, I, I}, (void*)&t_note5);
    b.add("t_f4", F, {F, F, F, F}, (void*)&t_f4);     b.add("t_f4i", I, {F, F, F, F}, (void*)&t_f4i);
    b.add("t_idd", D, {I, D, D}, (void*)&t_idd);      b.add("t_mix4d", D, {I, F, D, I}, (void*)&t_mix4d);
    b.add("t_ifi", F, {I, F, I}, (void*)&t_ifi);
    NativeTable t = b.build();
    for (auto& kv : t.natives) {
        m[kv.first] = kv.second;
        g_test_native_names.push_back(kv.first);
    }
    // these four of ext_math have their twins in run_wasm.cjs: the fuzzer's `floatbits` programs read every float through them
    for (const char* n : {"f64_bits", "f64_from_bits", "f32_bits", "f32_from_bits"}) g_test_native_names.push_back(n);
    // the natives that only read their slice say so; t_fill does not, and keeps the default
    for (const char* n : {"t_sum", "t_note_slice", "t_at"}) m[n].slice_readonly = true;
}

// The module for the host of run_wasm.cjs: its own memory, the test natives as imports, the globals and the literals as data.
WasmEmitResult emit_imported(const std::vector<const ThinFunction*>& fns, WasmBuildState& st, const std::vector<uint8_t>& image, int mutant) {
    WasmEmitOptions o;
    o.profile = WasmEmitOptions::Profile::Script;
    o.globals_image = &image;
    o.mutant = mutant;
    o.allow_imports = false;
    o.memory = WasmEmitOptions::Memory::Imported;
    o.trap_addr = 64; o.budget_addr = 128; o.depth_limit_addr = 136;
    o.globals_addr = 4096; o.embed_data = true;
    o.import_all_natives = false; o.importable_natives = g_test_native_names;
    uint32_t at = (o.globals_addr + uint32_t(image.size()) + 4095u) & ~4095u;
    o.rodata_base = at;
    for (const ThinFunction* f : fns) at += (uint32_t(f->rodata.size()) + 15u) & ~15u;
    o.stack_base = (at + 4095u) & ~4095u;
    int64_t frame = 64;
    for (const ThinFunction* f : fns) frame = std::max<int64_t>(frame, f->frame.frame_size);
    int64_t need = frame * (int64_t(st.ctx.max_call_depth) + 8);
    o.stack_size = uint32_t(std::min<int64_t>(std::max<int64_t>(need, 1 << 20), int64_t(64) << 20));
    WasmEmitResult whole = emit_wasm_module(fns, st.ctx, o);
    // the same module made one function at a time, as the console makes it beside a running game (WasmEmitJob): the same bytes, or the same refusal
    WasmEmitJob job(fns, st.ctx, o);
    size_t pieces = 1;
    while (!job.step([] { return true; })) ++pieces;
    const WasmEmitResult& r = job.result();
    const bool same = r.bytes == whole.bytes && r.refusals == whole.refusals && r.sites.size() == whole.sites.size() && r.fn_param_types == whole.fn_param_types && r.fn_warm_safe == whole.fn_warm_safe;
    if (!same || (whole.ok() && pieces != 2 * fns.size() + 4)) {
        std::fprintf(stderr, "the module made in %zu pieces is not the one made at once (%zu and %zu bytes, %zu functions)\n", pieces, r.bytes.size(), whole.bytes.size(), fns.size());
        std::exit(3);
    }
    return whole;
}

context_t* g_trap_ctx = nullptr;
extern "C" void conf_trap(context_t* ctx, int reason, const char* detail) {
    ctx->last_trap = TrapReason(reason);
    ctx->last_error = detail ? detail : "";
    if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    std::abort();
}

void reset_globals(WasmBuildOutput& bo) {
    auto& st = *bo.state;
    std::fill(st.store.begin(), st.store.end(), uint8_t(0));
    std::copy(bo.globals_image.begin(), bo.globals_image.end(), st.store.begin());
}
// The hash of the globals block. A growable list is hashed by its contents (length, then the element bytes), never by the address
// of its block, which differs on every back end (a wasm module has its own memory): the 16 bytes of its pair are zeroed first.
// run_wasm.cjs does the same.
std::vector<ListPlace> g_list_places;
uint64_t fnv_add(uint64_t h, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
uint64_t globals_hash(WasmBuildOutput& bo) {
    const std::vector<uint8_t>& store = bo.state->store;
    const size_t n = bo.globals_image.size();
    if (g_list_places.empty()) return fnv(store.data(), n);
    std::vector<uint8_t> copy(store.begin(), store.begin() + std::ptrdiff_t(n));
    uint64_t h = 14695981039346656037ull;
    struct Seen { uint64_t kptr, vptr; int64_t len; uint64_t bptr; int64_t blen; };
    std::vector<Seen> seen;
    for (const ListPlace& p : g_list_places) {
        // a list holds one pair {ptr, len} (16 bytes); a map two: the keys {ptr, len}, then the values {ptr, len} (32 bytes)
        uint64_t kptr, vptr = 0; int64_t len;
        std::memcpy(&kptr, store.data() + p.off, 8);
        std::memcpy(&len, store.data() + p.off + 8, 8);
        if (p.ksz) std::memcpy(&vptr, store.data() + p.off + 16, 8);
        uint64_t bptr = 0; int64_t blen = 0;   // a map with words as keys has a third pair: its letters
        if (p.text) { std::memcpy(&bptr, store.data() + p.off + 32, 8); std::memcpy(&blen, store.data() + p.off + 40, 8); }
        if (!kptr || len < 0 || len > 0x7fffffffll) { kptr = 0; vptr = 0; len = 0; }
        if (!bptr || blen < 0 || blen > 0x7fffffffll || !len) { bptr = 0; blen = 0; }
        seen.push_back({kptr, vptr, len, bptr, blen});
        std::memset(copy.data() + p.off, 0, p.ksz ? (p.text ? 48 : 32) : 16);
    }
    h = fnv_add(h, copy.data(), n);
    for (size_t i = 0; i < g_list_places.size(); ++i) {
        const int64_t len = seen[i].len;
        h = fnv_add(h, reinterpret_cast<const uint8_t*>(&len), 8);
        if (len && g_list_places[i].ksz) h = fnv_add(h, reinterpret_cast<const uint8_t*>(uintptr_t(seen[i].kptr)), size_t(len) * g_list_places[i].ksz);
        if (len) h = fnv_add(h, reinterpret_cast<const uint8_t*>(uintptr_t(g_list_places[i].ksz ? seen[i].vptr : seen[i].kptr)), size_t(len) * g_list_places[i].esz);
        if (g_list_places[i].text) {
            h = fnv_add(h, reinterpret_cast<const uint8_t*>(&seen[i].blen), 8);
            if (seen[i].blen) h = fnv_add(h, reinterpret_cast<const uint8_t*>(uintptr_t(seen[i].bptr)), size_t(seen[i].blen));
        }
    }
    return h;
}

std::unique_ptr<ListStore> make_list_store(WasmBuildOutput& bo) {
    if (g_list_places.empty()) return nullptr;
    // EMBER_LIST_GUARD: every block ends at an unreadable page (the memory safety tests)
    return std::make_unique<ListStore>(bo.state->store.data(), bo.state->store.size(), g_list_places, std::make_shared<StoreQuota>(),
                                       std::getenv("EMBER_LIST_GUARD") ? &list_guard_allocator() : nullptr);
}

}  // namespace

#ifndef CONF_RUNNER_PARTS_ONLY   // tools/fuzz/jit_runner.cpp takes the parts above and has a main of its own
static int runner_main(int argc, char** argv) {
    if (const char* lf = std::getenv("EMBER_LOWER_FAULT")) g_thin_lower_fault = std::atoi(lf);   // a control of the statement scopes (thin_lower.hpp): must be caught by list_safety
    Opts o;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--passes" && i + 1 < argc) o.passes = argv[++i];
        else if (a == "--mutant" && i + 1 < argc) o.mutant = std::atoi(argv[++i]);
        else if (a == "--interp-audit") { o.audit = true; interp_set_audit_for_test(true); }                                    // check what the interpreter's decoder makes of every function
        else if (a == "--interp-fault" && i + 1 < argc) interp_set_fault_for_test(std::atoi(argv[++i]));   // a deliberate fault in the decoder (interp_bc::BcFault)
        else if (a == "--wasm-out" && i + 1 < argc) o.wasm_out = argv[++i];
        else if (a == "--cases" && i + 1 < argc) o.cases_arg = argv[++i];
        else if (a == "--imported") o.imported = true;
        else if (a == "--levels") o.levels = true;
        else if (a == "--debug") o.debug = true;
        else if (a == "--depth" && i + 1 < argc) o.depth = std::atoi(argv[++i]);
        else if (a == "--budget" && i + 1 < argc) {
            char* end = nullptr;
            const long long v = std::strtoll(argv[++i], &end, 10);
            if (!end || *end != '\0' || v <= 0) { std::fprintf(stderr, "backend_conf_runner: bad --budget value\n"); return 2; }
            o.budget = int64_t(v);
        }
        else if (a == "--no-interp") o.interp = false;
        else if (a == "--no-jit") o.jit = false;
        else if (!a.empty() && a[0] != '-' && o.file.empty()) o.file = a;
        else { std::fprintf(stderr, "usage: backend_conf_runner [--passes SPEC] [--mutant N] [--wasm-out FILE] [--imported] [--cases a,b] [--depth N] [--budget N] [--levels] [--no-interp] [--no-jit] FILE\n"); return 2; }
    }
    if (o.file.empty()) { std::fprintf(stderr, "backend_conf_runner: no file\n"); return 2; }

    WasmBuildInput bi;
    {
        std::ifstream f(o.file, std::ios::binary);
        if (!f) { std::fprintf(stderr, "backend_conf_runner: cannot read %s\n", o.file.c_str()); return 2; }
        std::stringstream ss; ss << f.rdbuf();
        bi.source = ss.str();
        bi.path = o.file;
    }
    bi.passes = o.passes;
    bi.mutant = o.mutant;
    bi.debug = o.debug;
    bi.depth_elision = true;
    bi.allow_imports = false;   // library functions are not compared bit for bit (docs 1.4)
    // The corpus scripts use the whole standard extension set at the front end; the wasm emitter then refuses what it cannot do.
    std::unordered_map<std::string, NativeSig> natives;
    {
        const char* skip = std::getenv("CONF_SKIP");   // debugging: comma list of extensions to leave out
        auto on = [&](const char* n) { return !skip || !std::strstr(skip, n); };
        if (on("vec")) ext_vec::register_natives(natives);
        if (on("quat")) ext_quat::register_natives(natives);
        if (on("mat")) ext_mat::register_natives(natives);
        if (on("string")) ext_string::register_natives(natives);
        if (on("array")) ext_array::register_natives(natives);
        if (on("map")) ext_map::register_natives(natives);
    }
    ext_math::register_natives(natives); ext_audio::register_natives(natives);
    register_test_natives(natives);
    register_list_natives(natives);   // growable lists T[..]: the imported-memory module imports them like the test natives
    for (const char* n : {"__ember_list_push", "__ember_list_insert", "__ember_list_pop", "__ember_list_remove", "__ember_list_remove_swap",
                          "__ember_list_set_len", "__ember_list_reserve", "__ember_map_find", "__ember_map_at", "__ember_map_put",
                          "__ember_map_remove", "__ember_map_find_text", "__ember_map_at_text", "__ember_map_put_text", "__ember_map_remove_text",
                          "__ember_map_found", "__ember_map_set_text", "__ember_text_eq", "__ember_text_cmp"}) g_test_native_names.push_back(n);
    bi.natives = &natives;
    bi.profile = WasmEmitOptions::Profile::Script;

    WasmBuildOutput bo;
    build_wasm_module(bi, bo);
    if (!bo.error.empty()) { { std::string e = bo.error; for (auto& ch : e) if (ch == '\n') ch = ';'; std::printf("COMPILE-ERROR %s\n", e.substr(0, 300).c_str()); } return 4; }
    WasmBuildState& st = *bo.state;
    g_list_places = list_places(st.program, st.gb.offsets, st.layouts);
    if (o.imported) {
        std::vector<const ThinFunction*> ptrs;
        for (auto& t : bo.thfs) ptrs.push_back(&t);
        bo.emit = emit_imported(ptrs, st, bo.globals_image, o.mutant);
    }
    // Hand-built IR for the cases the front end never produces (the plan, section 8.3). The script only supplies a function named
    // main; its body is replaced here so that every backend runs the same synthetic function.
    if (bo.thfs.size() >= 1 && bi.source.find("// synthetic: home_alias") != std::string::npos) {
        // A vreg's frame home is also a variable slot: ConstInt writes 7 to the home at -16 and a LoadFrame of -16 must read it back.
        ThinFunction& f = bo.thfs[0];
        f.blocks.clear();
        ThinBlock b0; b0.id = 0;
        ThinInstr c; c.op = ThinOp::ConstInt; c.dst = 1; c.imm.i = 7; c.meta.frame_off = -16; c.meta.type = &type_i64(); c.meta.width = 8;
        ThinInstr l; l.op = ThinOp::LoadFrame; l.dst = 2; l.meta.frame_off = -16; l.meta.type = &type_i64(); l.meta.width = 8;
        b0.instrs = {c, l};
        b0.term.kind = TermKind::Return; b0.term.ret = 2;
        f.blocks.push_back(b0);
        std::vector<const ThinFunction*> ptrs{&f};
        WasmEmitOptions opt;
        opt.profile = WasmEmitOptions::Profile::Script;
        opt.globals_image = &bo.globals_image;
        opt.mutant = o.mutant;
        bo.emit = o.imported ? emit_imported(ptrs, st, bo.globals_image, o.mutant) : emit_wasm_module(ptrs, st.ctx, opt);
        o.jit = false;   // the JIT compiles the original source, not this hand-built function: interpreter against wasm only
        std::printf("SKIP jit synthetic-ir\n");
    }
    if (o.depth > 0) st.ctx.max_call_depth = o.depth;   // after the emit: a module that baked the default limit is the mutant this catches
    // Hand-built IR for the operations the front end never produces for a cart (plan_WASM_BACKEND.md 12.3, "also added"): StructLitInit and
    // ArrayLitInit into an aggregate local (integers of three widths and a float), FieldAddr and a load through it, ConstStringRef and an
    // index into the literal. The function keeps its source's frame: the script declares one array local, and the IR uses that range.
    if (bo.thfs.size() >= 1 && bi.source.find("// synthetic: imp_ops") != std::string::npos) {
        ThinFunction& f = bo.thfs[0];
        if (f.frame.agg_exts.empty() || f.frame.agg_exts[0].size < 40) { std::printf("COMPILE-ERROR imp_ops needs an array local of at least 40 bytes\n"); return 4; }
        const int32_t base = f.frame.agg_exts[0].off;
        static const Type t_u8 = make_prim(Prim::U8), t_i16 = make_prim(Prim::I16), t_i32 = make_prim(Prim::I32);
        static const Type t_u8s = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
        f.rodata = {'a', 'b', 'c'};
        f.blocks.clear();
        ThinBlock b0; b0.id = 0;
        auto add = [&](ThinOp op, VReg dst, VReg s1, VReg s2, const Type* ty, int32_t width = 8) -> ThinInstr& {
            ThinInstr x; x.op = op; x.dst = dst; x.src1 = s1; x.src2 = s2; x.meta.type = ty; x.meta.width = width; b0.instrs.push_back(x); return b0.instrs.back();
        };
        add(ThinOp::ConstInt, 1, 0, 0, &type_i64()).imm.i = 5;
        add(ThinOp::ConstInt, 2, 0, 0, &type_i64()).imm.i = 7;
        add(ThinOp::ConstInt, 3, 0, 0, &t_i32, 4).imm.i = 300;
        add(ThinOp::ConstInt, 4, 0, 0, &t_i16, 2).imm.i = -2;
        add(ThinOp::ConstFloat, 5, 0, 0, &type_f64()).imm.f = 2.5;
        { ThinInstr& x = add(ThinOp::StructLitInit, 0, 1, 0, &type_i64()); x.meta.frame_off = base; x.meta.field_off = 0; }
        { ThinInstr& x = add(ThinOp::StructLitInit, 0, 2, 0, &type_i64()); x.meta.frame_off = base; x.meta.field_off = 8; }
        { ThinInstr& x = add(ThinOp::ArrayLitInit, 0, 3, 0, &t_i32, 4); x.meta.frame_off = base; x.meta.field_off = 16; }
        { ThinInstr& x = add(ThinOp::ArrayLitInit, 0, 4, 0, &t_i16, 2); x.meta.frame_off = base; x.meta.field_off = 20; }
        { ThinInstr& x = add(ThinOp::StructLitInit, 0, 5, 0, &type_f64()); x.meta.frame_off = base; x.meta.field_off = 24; }
        { ThinInstr& x = add(ThinOp::FieldAddr, 6, 0, 0, &type_i64()); x.meta.frame_off = 0; x.meta.field_off = base + 8; }
        { ThinInstr& x = add(ThinOp::LoadFrame, 7, 6, 0, &type_i64()); x.meta.field_off = 0; }                 // 7, through the field's address
        { ThinInstr& x = add(ThinOp::LoadFrame, 8, 0, 0, &type_i64()); x.meta.frame_off = base; }              // 5
        { ThinInstr& x = add(ThinOp::LoadFrame, 9, 0, 0, &t_i32, 4); x.meta.frame_off = base + 16; }           // 300
        { ThinInstr& x = add(ThinOp::LoadFrame, 10, 0, 0, &type_f64()); x.meta.frame_off = base + 24; }        // 2.5
        add(ThinOp::ConstFloat, 11, 0, 0, &type_f64()).imm.f = 2.0;
        add(ThinOp::FMod, 12, 10, 11, &type_f64());                                                                 // 0.5
        add(ThinOp::ConstFloat, 13, 0, 0, &type_f64()).imm.f = 1000.0;
        add(ThinOp::FMul, 14, 12, 13, &type_f64());                                                                 // 500.0
        add(ThinOp::Cast, 15, 14, 0, &type_i64());                                                                  // 500
        { ThinInstr& x = add(ThinOp::ConstStringRef, 16, 0, 0, &t_u8s); x.meta.addend = 0; x.meta.len = 3; x.meta.base_kind = AbsFixup::FunctionRodataBase; }
        { ThinInstr& x = add(ThinOp::IndexAddr, 18, 16, 0, &type_i64()); x.imm.i = 1; x.meta.width = 1; }
        { ThinInstr& x = add(ThinOp::LoadFrame, 19, 18, 0, &t_u8, 1); x.meta.field_off = 0; }                    // 'b' = 98
        add(ThinOp::Mul, 20, 8, 0, &type_i64()).imm.i = 1000000;
        add(ThinOp::Mul, 21, 7, 0, &type_i64()).imm.i = 10000;
        add(ThinOp::Add, 22, 20, 21, &type_i64());
        add(ThinOp::Add, 23, 22, 9, &type_i64());
        add(ThinOp::Add, 24, 23, 15, &type_i64());
        add(ThinOp::Add, 25, 24, 19, &type_i64());
        b0.term.kind = TermKind::Return; b0.term.ret = 25;
        f.blocks.push_back(b0);
        std::vector<const ThinFunction*> ptrs{&f};
        WasmEmitOptions opt;
        opt.profile = WasmEmitOptions::Profile::Script;
        opt.globals_image = &bo.globals_image;
        opt.mutant = o.mutant;
        bo.emit = o.imported ? emit_imported(ptrs, st, bo.globals_image, o.mutant) : emit_wasm_module(ptrs, st.ctx, opt);
        o.jit = false;   // the JIT compiles the original source: interpreter against wasm only
        std::printf("SKIP jit synthetic-ir\n");
    }
    if (std::getenv("CONF_DUMP_IR")) for (auto& t : bo.thfs) std::fprintf(stderr, "%s\n", dump(t).c_str());

    // INTERP <functions> <not decoded>, and the latter by name (they run several times slower)
    if (o.audit) {
        std::vector<std::string> left;
        for (const ThinFunction& t : bo.thfs) { const std::string why = interp_canonical_reason(t, st.ctx.use_gc_env); if (!why.empty()) left.push_back(t.name + ": " + why); }
        std::printf("INTERP %d %d\n", int(bo.thfs.size()), int(left.size()));
        for (const std::string& l : left) std::printf("CANONICAL %s\n", l.c_str());
    }

    // Programs on the tracing GC heap need the collector attached to every context; their natives are out of scope for the wasm
    // emitter (it refuses the heap natives), so only the front end and the refusal list are reported for them.
    if (st.program.uses_gc_heap) {
        if (!o.wasm_out.empty() && !bo.emit.ok())
            for (size_t i = 0; i < bo.emit.refusals.size(); ++i)
                std::printf("REFUSED %s :: %s\n", i < bo.emit.refused_ops.size() ? bo.emit.refused_ops[i].c_str() : "?", bo.emit.refusals[i].c_str());
        std::printf("NATIVE-SKIP gc-heap\n");
        return 0;
    }
    // the entry points: main plus the requested cases
    std::vector<std::string> cases;
    if (!o.cases_arg.empty()) {
        std::stringstream cs(o.cases_arg);
        std::string c;
        while (std::getline(cs, c, ',')) if (!c.empty()) cases.push_back(c);
    } else cases.push_back("main");

    auto fn_ret = [&](const std::string& name) -> const Type* {
        for (const auto& t : bo.thfs) if (t.name == name) return t.ret_type;
        return nullptr;
    };
    auto fn_slot = [&](const std::string& name) -> int {
        auto it = st.slots.find(name);
        return it == st.slots.end() ? -1 : it->second;
    };

    // the module for the wasm backend
    if (!o.wasm_out.empty()) {
        if (!bo.emit.ok()) {
            for (size_t i = 0; i < bo.emit.refusals.size(); ++i)
                std::printf("REFUSED %s :: %s\n", i < bo.emit.refused_ops.size() ? bo.emit.refused_ops[i].c_str() : "?", bo.emit.refusals[i].c_str());
            std::printf("wasm-refused\n");
        } else {
            std::ofstream out(o.wasm_out, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bo.emit.bytes.data()), std::streamsize(bo.emit.bytes.size()));
            if (!g_list_places.empty()) {   // the places of the growable lists, for the JavaScript twin of the store
                std::ofstream pj(o.wasm_out + ".lists.json", std::ios::trunc);
                pj << "[";
                for (size_t i = 0; i < g_list_places.size(); ++i)
                    pj << (i ? "," : "") << "{\"off\":" << g_list_places[i].off << ",\"esz\":" << g_list_places[i].esz << ",\"ksz\":" << g_list_places[i].ksz << ",\"text\":" << int(g_list_places[i].text) << "}";
                pj << "]";
            }
        }
    }

    const int64_t run_budget = o.budget > 0 ? o.budget : kBudget;

    // ----- the interpreter -----
    if (o.interp) {
        InterpDispatch dispatch(st.program.funcs.size(), nullptr);
        for (auto& t : bo.thfs) if (t.slot >= 0 && size_t(t.slot) < dispatch.size()) dispatch[size_t(t.slot)] = &t;
        for (const auto& name : cases) {
            CaseResult r;
            const int slot = fn_slot(name);
            if (slot < 0 || !dispatch[size_t(slot)]) { r.trapped = true; r.reason = TrapReason::IllegalInstruction; print_case("interp", name, r); continue; }
            reset_globals(bo); conf_reset();
            auto ectx = std::make_unique<context_t>();
            g_cur_ctx = ectx.get();
            ectx->budget_remaining = run_budget;
            ectx->max_call_depth = st.ctx.max_call_depth;
            CodeGenCtx ctx = st.ctx;
            ctx.debug_trap_locs = true;
            bool trapped = false;
            StoreContextScope store_scope(ectx.get());
            std::unique_ptr<ListStore> lstore = make_list_store(bo);
            int64_t v = interpret_thin_i64_safe(*dispatch[size_t(slot)], dispatch, ctx, ectx.get(), nullptr, 0, &trapped);
            if (trapped) fill_trap(r, *ectx); else r.value = canon(v, fn_ret(name));
            r.units = run_budget - (r.pending ? ectx->pending_budget_left : ectx->budget_remaining);
            r.ghash = globals_hash(bo);
            print_case("interp", name, r);
        }
    }

    // ----- the native JIT of this host (x64 or aarch64) -----
    for (int level = 0; o.jit && level <= (o.levels ? kCodegenLevelLean : kCodegenLevelPlain); ++level) {
        const std::string jit_name = level ? "jit" + std::to_string(level) : std::string("jit");
        DispatchTable table(st.program.funcs.size());
        CodeGenCtx ctx = st.ctx;
        if (level) set_codegen_level(ctx, level);
        ctx.dispatch_base = int64_t(table.base());
        ctx.trap_stub = reinterpret_cast<void*>(&conf_trap);
        ctx.debug_trap_locs = true;
        if (o.imported) ctx.native_budget_recheck = true;   // as the console's JIT does: a native that spent the budget traps right after it
        std::vector<CompiledFn> fns;
        fns.reserve(st.program.funcs.size());
        bool compiled = true;
        for (auto& fn : st.program.funcs) {
            CompileResult cr = compile_func_checked(fn, ctx);
            if (!cr.ok()) { std::printf("jit-compile-failed %s: %s\n", fn.name.c_str(), cr.reason.c_str()); compiled = false; break; }
            CompiledFn cf = std::move(cr.compiled);
            if (!finalize(cf)) { std::printf("jit-compile-failed %s: finalize\n", fn.name.c_str()); compiled = false; break; }
            table.set(fn.slot, cf.entry);
            fns.push_back(std::move(cf));
        }
        if (compiled) {
            for (const auto& name : cases) {
                CaseResult r;
                const int slot = fn_slot(name);
                if (slot < 0) { r.trapped = true; r.reason = TrapReason::IllegalInstruction; print_case(jit_name.c_str(), name, r); continue; }
                reset_globals(bo); conf_reset();
                auto ectx = std::make_unique<context_t>();
                g_cur_ctx = ectx.get();
                ectx->budget_remaining = run_budget;
                ectx->max_call_depth = st.ctx.max_call_depth;
                ectx->has_checkpoint = true;
                StoreContextScope store_scope(ectx.get());
                std::unique_ptr<ListStore> lstore = make_list_store(bo);
                int64_t v = 0;
                if (EMBER_SETJMP(ectx->checkpoint)) {
                    ectx->has_checkpoint = false;
                    fill_trap(r, *ectx);
                } else {
                    v = ember_call_void(table.get(slot), ectx.get());
                    ectx->has_checkpoint = false;
                    r.value = canon(v, fn_ret(name));
                }
                r.units = run_budget - (r.pending ? ectx->pending_budget_left : ectx->budget_remaining);
                r.ghash = globals_hash(bo);
                print_case(jit_name.c_str(), name, r);
            }
        }
    }
    return 0;
}

// The scripts run on a thread with its own 256 MiB stack, so a deep case (stack_frames.ember: frames of 16 KB to the depth limit of
// 512, about 8 MiB; the front end allows frames up to 32 KB, 16 MiB) does not depend on the process's stack limit (8 MiB on Linux and
// macOS main threads, 1 MiB on Windows). The mapping is lazy; only the pages a script touches are committed.
#ifndef _WIN32
namespace {
struct MainArgs { int argc; char** argv; int rc; };
void* runner_thread(void* p) { auto* a = static_cast<MainArgs*>(p); a->rc = runner_main(a->argc, a->argv); return nullptr; }
}  // namespace
int main(int argc, char** argv) {
    MainArgs a{argc, argv, 2};
    pthread_attr_t at;
    pthread_t th;
    if (pthread_attr_init(&at) != 0 || pthread_attr_setstacksize(&at, size_t(256) << 20) != 0 || pthread_create(&th, &at, runner_thread, &a) != 0)
        return runner_main(argc, argv);  // no thread: run on the main stack
    pthread_join(th, nullptr);
    return a.rc;
}
#else
int main(int argc, char** argv) { return runner_main(argc, argv); }
#endif
#endif  // CONF_RUNNER_PARTS_ONLY
