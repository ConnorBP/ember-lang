// ember_aot - the build step that turns an @realtime Ember filter script into position-independent machine code.
//
//   ember_aot <script.ember> <symbol> <out.cpp>
//
// It compiles the script with the same options the VST3 wrapper's JIT uses, then rewrites every address the
// emitter baked into the code (globals, dispatch table, native functions, the trap handler) into a load from a
// small table behind the per-call context (r14 on x64, x19 on ARM64). The result has no relocations, so the
// bytes can sit in the plugin's normal code section: no memory is ever made executable at run time, and every
// plugin instance has its own table and globals while all share the code.
//
// Nothing here is allowed to be "close enough": the script is compiled TWICE, with different base addresses,
// native addresses and trap markers; after the rewrite the two byte strings must be identical. Any address the
// rewrite missed makes the build fail, naming the function and the offset.
//
// The compiler is only used through its public results (CompiledFn: bytes and fixup lists); nothing in src/ is
// changed. Code is emitted for the architecture this tool runs on.
#include "codegen.hpp"
#include "context.hpp"
#include "audio_jit_recipe.hpp"
#include "dispatch_abi.hpp"
#include "ember_pass.hpp"
#include "ember_pass_pipeline.hpp"
#include "ember_pass_registry.hpp"
#include "ext_opt.hpp"
#include "engine.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "globals.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "binding_builder.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "thin_lower.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

#if defined(__x86_64__) || defined(_M_X64)
constexpr bool kX64 = true;
#else
constexpr bool kX64 = false;
#endif

struct Fn {
    std::string name;
    int slot = -1;
    std::vector<std::uint8_t> bytes;
};
struct ParamRec { unsigned id; std::string name, units; float lo, hi, def; };
struct Built {
    std::vector<Fn> fns;
    std::vector<std::uint8_t> globals;
    std::map<std::string, int> slots;
    std::vector<ParamRec> params;
    std::vector<std::string> natives;        // table entries 3..
    std::size_t trapSites = 0, patched = 0;
    std::size_t slotCount = 0;
};

std::uint64_t rd64(const std::vector<std::uint8_t>& b, std::size_t o) { std::uint64_t v; std::memcpy(&v, &b[o], 8); return v; }
std::uint32_t rd32(const std::vector<std::uint8_t>& b, std::size_t o) { std::uint32_t v; std::memcpy(&v, &b[o], 4); return v; }
void wr32(std::vector<std::uint8_t>& b, std::size_t o, std::uint32_t v) { std::memcpy(&b[o], &v, 4); }

std::string stripQuotes(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') return s.substr(1, s.size() - 2);
    return s;
}

bool fail(const std::string& m) { std::fprintf(stderr, "ember_aot: %s\n", m.c_str()); return false; }

// Rewrite one function's bytes. `cells` maps the offset of each 8-byte address cell to its table index.
bool rewrite(Fn& f, const std::map<std::uint32_t, int>& cells, std::uint64_t marker, std::size_t tab,
             std::size_t& trapSites, std::size_t& patched) {
    auto& b = f.bytes;
    if (kX64) {
        auto loadFromTable = [&](std::size_t immOff, int index) -> bool {
            if (immOff < 2 || immOff + 8 > b.size()) return false;
            const std::uint8_t rex = b[immOff - 2], op = b[immOff - 1];
            if ((rex & 0xFE) != 0x48 || (op & 0xF8) != 0xB8) return false;       // REX.W (+B), mov r64, imm64
            const int dst = (op & 7) | ((rex & 1) << 3);
            const std::size_t p = immOff - 2;
            b[p] = std::uint8_t(0x49 | ((dst >= 8) ? 0x04 : 0));                 // REX.W + REX.B (r14 base) [+ REX.R]
            b[p + 1] = 0x8B;                                                     // mov r64, [r14 + disp32]
            b[p + 2] = std::uint8_t(0x80 | ((dst & 7) << 3) | 6);
            wr32(b, p + 3, std::uint32_t(tab + 8 * std::size_t(index)));
            b[p + 7] = 0x0F; b[p + 8] = 0x1F; b[p + 9] = 0x00;                   // 3-byte nop keeps every offset
            ++patched;
            return true;
        };
        for (auto& [off, idx] : cells)
            if (!loadFromTable(off, idx)) return fail("unexpected bytes at an address cell in " + f.name);
        // trap sites: [mov rdx|r8, detail][mov reg, marker]; the detail pointer is a string in this tool
        for (std::size_t i = 2; i + 8 <= b.size(); ++i) {
            if (rd64(b, i) != marker) continue;
            if (!loadFromTable(i, 2)) return fail("trap marker without a mov in " + f.name);
            ++trapSites;
            if (i >= 12 && (b[i - 12] & 0xFE) == 0x48 && (b[i - 11] & 0xF8) == 0xB8) {
                const std::size_t d = i - 10;
                if (rd64(b, d) >= 0x10000) std::memset(&b[d], 0, 8);
            }
            i += 7;
        }
    } else {
        // ARM64: ldr xN, <literal cell>  ->  ldr xN, [x19, #off]; the cell is zeroed
        // every cell has one load; a constant of the function that happens to look like a second one (or hides the first) ends the build
        std::map<std::uint32_t, int> loads;
        for (std::size_t p = 0; p + 4 <= b.size(); p += 4) {
            const std::uint32_t w = rd32(b, p);
            if ((w & 0xFF000000u) != 0x58000000u) continue;
            std::int32_t im = std::int32_t((w >> 5) & 0x7FFFF);
            if (im & (1 << 18)) im -= 1 << 19;
            const auto it = cells.find(std::uint32_t(std::int64_t(p) + std::int64_t(im) * 4));
            if (it == cells.end()) continue;
            const std::size_t off = tab + 8 * std::size_t(it->second);
            if (off > 32760) return fail("table offset beyond the reach of ldr in " + f.name);
            wr32(b, p, 0xF9400000u | std::uint32_t((off / 8) << 10) | (19u << 5) | (w & 31));
            ++patched;
            ++loads[it->first];
        }
        for (auto& [off, idx] : cells) { (void)idx; if (loads[off] != 1) return fail("an address cell with " + std::to_string(loads[off]) + " loads in " + f.name); }
        for (auto& [off, idx] : cells) { (void)idx; if (off + 8 > b.size()) return fail("cell outside code in " + f.name); std::memset(&b[off], 0, 8); }
        // trap sites: movz/movk x2 (detail) ; movz/movk xR = marker ; blr xR
        const std::uint32_t h[4] = {std::uint32_t(marker & 0xFFFF), std::uint32_t((marker >> 16) & 0xFFFF),
                                    std::uint32_t((marker >> 32) & 0xFFFF), std::uint32_t((marker >> 48) & 0xFFFF)};
        for (std::size_t p = 0; p + 16 <= b.size(); p += 4) {
            const std::uint32_t w = rd32(b, p);
            if ((w & 0xFFE00000u) != 0xD2800000u || ((w >> 5) & 0xFFFF) != h[0]) continue;
            const std::uint32_t R = w & 31;
            if (rd32(b, p + 4) != (0xF2A00000u | (h[1] << 5) | R) || rd32(b, p + 8) != (0xF2C00000u | (h[2] << 5) | R) ||
                rd32(b, p + 12) != (0xF2E00000u | (h[3] << 5) | R)) continue;
            const std::size_t off = tab + 16;
            if (off > 32760) return fail("table offset beyond the reach of ldr in " + f.name);
            wr32(b, p, 0xF9400000u | std::uint32_t((off / 8) << 10) | (19u << 5) | R);
            for (int k = 1; k < 4; ++k) wr32(b, p + 4 * k, 0xD503201Fu);
            ++trapSites; ++patched;
            // the detail argument: a run of movz/movk x2 right before
            std::size_t s = p;
            auto isX2 = [&](std::size_t o) { const std::uint32_t v = rd32(b, o); return ((v & 0xFF800000u) == 0xD2800000u || (v & 0xFF800000u) == 0xF2800000u) && (v & 31) == 2; };
            while (s >= 4 && isX2(s - 4)) s -= 4;
            if (s != p) { wr32(b, s, 0xD2800002u); for (std::size_t o = s + 4; o < p; o += 4) wr32(b, o, 0xD503201Fu); }
        }
    }
    return true;
}

bool build(const std::string& src, int variant, Built& out, std::string& err) {
    auto lexed = ember::tokenize(src, "script");
    if (!lexed.ok) { err = "lex error: " + lexed.error; return false; }
    auto parsed = ember::parse(std::move(lexed.toks));
    if (!parsed.ok) { err = "parse error: " + parsed.error; return false; }
    ember::Program program = std::move(parsed.program);
    auto slots = ember::assign_script_slots(program);
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::ext_audio::register_natives(natives);
    ember::ext_math::register_natives(natives);
    auto layouts = ember::build_struct_layouts(program);
    program.string_xor_key = 0;
    auto checked = ember::sema(program, natives, slots, ember::PERM_FFI, nullptr, &layouts);
    if (!checked.ok) {
        std::ostringstream m; m << "semantic validation failed";
        for (const auto& e : checked.errors) m << "\n  " << e.line << ':' << e.col << ": " << e.msg;
        err = m.str(); return false;
    }
    for (const auto& fn : program.funcs)
        for (const auto& ann : fn.annotations)
            if (ann.name == "param" && ann.args.size() >= 5) {
                ParamRec r;
                r.id = unsigned(std::strtoul(ann.args[0].c_str(), nullptr, 10));
                r.name = stripQuotes(ann.args[1]);
                r.lo = std::strtof(ann.args[2].c_str(), nullptr);
                r.hi = std::strtof(ann.args[3].c_str(), nullptr);
                r.def = std::strtof(ann.args[4].c_str(), nullptr);
                if (ann.args.size() >= 6) r.units = stripQuotes(ann.args[5]);
                if (r.hi < r.lo) std::swap(r.lo, r.hi);
                r.def = std::min(std::max(r.def, r.lo), r.hi);
                out.params.push_back(r);
            }
    std::sort(out.params.begin(), out.params.end(), [](const ParamRec& a, const ParamRec& b) { return a.id < b.id; });

    ember::HostGlobalsLayout gl;
    std::string e;
    if (!ember::compute_host_globals_layout(program, layouts, gl, &e)) { err = "globals layout: " + e; return false; }
    ember::GlobalsBlock g;
    if (!ember::register_host_globals(program, gl, g, &e)) { err = "globals layout: " + e; return false; }
    auto backingU = gl.backing_offsets;
    std::vector<std::uint8_t> storage(std::size_t(gl.total_size), 0);
    g.base = 0x10000000LL * (variant + 1);
    {
        ember::GlobalInitCtx init{storage, g.index, g.types};
        init.offsets = &g.offsets; init.sizes = &g.sizes; init.backing_offsets = &backingU; init.structs = &layouts;
        ember::eval_global_initializers(program, init);
    }
    out.globals = storage;

    // the natives the code will call get different addresses in each variant
    auto nat2 = natives;
    for (auto& [k, v] : nat2) v.fn_ptr = reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(v.fn_ptr) + std::uintptr_t(variant) * 0x1000000u);
    const std::uint64_t marker = variant ? 0x7E57AB1EC0DE0D01ULL : 0x5A17ED0D0BADF00DULL;
    // distinct, non-zero fakes for every other baked address
    std::vector<std::uint8_t> allow = ember::build_fn_allowlist(slots, int(slots.size()));
    ember::CodeGenCtx ctx;
    ctx.globals_base = g.base;
    ctx.globals_index = &g.index; ctx.globals_offsets = &g.offsets; ctx.globals_types = &g.types;
    ctx.dispatch_base = 0x20000000LL * (variant + 1) + 0x1000;
    ctx.natives = &nat2;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.trap_stub = reinterpret_cast<void*>(std::uintptr_t(marker));
    ctx.use_context_reg = true;
    ctx.max_call_depth = ember::DEFAULT_MAX_CALL_DEPTH;
    ctx.safe_defaults();
    ctx.fn_allowlist_base = 0x30000000LL * (variant + 1) + 0x2000;
    ctx.fn_slot_count = std::int64_t(slots.size());
    // The wrapper's default audio JIT options (audio_pipeline.cpp EmberModule::compileSource, spec kDefaultAudioJitSpec): the
    // pass recipe, register allocation, whole-module inlining and the audio code generation switches. They change how the code
    // is made, never what it computes (the output stays bit for bit the JIT's, fp_aot_equal), and they make it about a fifth
    // faster than without: on the handheld the console's lane filter was at 45 percent of a core, so that matters. When the
    // wrapper's options change, change them here too (the recipe itself is shared: audio_jit_recipe.hpp).
    ember::EmberPassRegistry passRegistry;
    ember::EmberPassManager passManager;
    {
        ember::ext_opt::register_passes(passRegistry);
        std::string passError;
        if (!ember::build_pipeline_from_string(EmberVst3::kAudioPassRecipe, passRegistry, passManager, &passError)) {
            err = "audio JIT pass recipe: " + passError;
            return false;
        }
        ctx.pass_manager = &passManager;
        ctx.enable_ir_backend = true;
        ctx.inline_funcs = &program.funcs;
        ctx.inline_assume_static_module = true;
        ctx.enable_regalloc = true;
        // Security note: inline_samples bypasses ScopedContextGuard for inlined
        // audio_load_sample/audio_store_sample. Safe here because ember_aot only
        // compiles the built-in filter scripts; disable inline_samples if ever
        // used on untrusted scripts.
        ctx.audio.inline_samples = ctx.audio.forward = ctx.audio.operands = ctx.audio.cmp_branch = true;
        ctx.audio.index = ctx.audio.layout = ctx.audio.frame_sp = true;
        // level 2 of the generator (plan_ARM_SPEED 4): the words of kDefaultAudioJitSpec. EMBER_AOT_JIT (a spec as EMBER_JIT_LEVEL takes:
        // 0, 1, 2 or a list of option words) makes a build with other words, to measure or to hunt a fault.
        std::string aerr;
        const char* spec = std::getenv("EMBER_AOT_JIT");
        if (!ember::apply_codegen_spec(ctx, spec && *spec ? spec : "2", nullptr, &aerr)) { err = "EMBER_AOT_JIT: " + aerr; return false; }
        // ARM64: the filters' loops with every value in a register (thin_emit_arm64_num.cpp). A spec in EMBER_AOT_JIT leaves it out, and so gives the
        // code to compare with.
        ctx.audio.num = !(spec && *spec);
    }
    // Nothing in the module calls itself, no call is indirect and the chain is far below the limit: the depth count (about 9
    // instructions a call) can never fire, so the code leaves it out. aot_instance runs the code at the default limit.
    if (ctx.audio.nodepth) {
        ember::CodeGenCtx lc = ctx;
        lc.pass_manager = nullptr; lc.analysis_manager = nullptr; lc.inline_funcs = nullptr; lc.enable_regalloc = false;
        std::vector<ember::ThinFunction> lowered;
        lowered.reserve(program.funcs.size());
        for (const auto& fn : program.funcs) lowered.push_back(ember::lower_function(fn, lc));
        std::vector<const ember::ThinFunction*> view;
        for (const auto& t : lowered) view.push_back(&t);
        const int worst = ember::thin_call_graph_depth(view);
        bool whole = true;
        for (const auto& t : lowered) whole = whole && !t.blocks.empty();   // a function that did not lower is a call the graph cannot see
        if (whole && worst >= 0 && worst + 3 <= ember::DEFAULT_MAX_CALL_DEPTH) ctx.emit_depth_checks = false;
    }
#if defined(__APPLE__) && defined(__x86_64__)
    ctx.target_arch = ember::TargetArch::X64_SysV;
#endif

    const std::size_t tab = (sizeof(ember::context_t) + 7) / 8 * 8;
    std::map<std::string, int> natIdx;
    out.slotCount = 0;
    for (const auto& fn : program.funcs) out.slotCount = std::max<std::size_t>(out.slotCount, std::size_t(fn.slot) + 1);
    for (auto& fn : program.funcs) {
        ember::CompiledFn cf;
        try { cf = ember::compile_func(fn, ctx); } catch (const std::exception& ex) { err = "compile " + fn.name + ": " + ex.what(); return false; }
        if (cf.bytes.empty()) { err = "compile produced no code for " + fn.name; return false; }
        if (!cf.rodata.empty()) { err = fn.name + " has function-local data (strings or tables); not supported by ember_aot yet"; return false; }
        Fn f; f.name = fn.name; f.slot = fn.slot; f.bytes = cf.bytes;
        std::map<std::uint32_t, int> cells;
        for (auto& a : cf.abs_fixups) {
            if (a.kind == ember::AbsFixup::DispatchTableBase) cells[a.code_offset] = 0;
            else if (a.kind == ember::AbsFixup::GlobalsBase) cells[a.code_offset] = 1;
            else { err = "unsupported address kind " + std::to_string(int(a.kind)) + " in " + fn.name; return false; }
            if (a.addend != 0) { err = "address with an addend in " + fn.name; return false; }
        }
        for (auto& n : cf.native_fixups) {
            if (!natIdx.count(n.name)) { natIdx[n.name] = int(3 + natIdx.size()); }
            cells[n.code_offset] = natIdx[n.name];
        }
        if (!rewrite(f, cells, marker, tab, out.trapSites, out.patched)) return false;
        out.fns.push_back(std::move(f));
    }
    out.natives.assign(natIdx.size(), "");
    for (auto& [n, i] : natIdx) out.natives[std::size_t(i - 3)] = n;
    out.slots = std::map<std::string, int>(slots.begin(), slots.end());
    return true;
}

std::uint64_t fnv(const std::vector<std::uint8_t>& b) {
    std::uint64_t h = 1469598103934665603ULL;
    for (auto x : b) { h ^= x; h *= 1099511628211ULL; }
    return h;
}


// The source the window shows. The built-in scripts open with a comment that says which classic circuit a filter models;
// the product must not carry those names, so the shown source starts at the shared helpers behind our own header, and any
// other line that names a maker is cut. A name left in code (not a comment) fails the build.
std::string lowerOf(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
bool namesMaker(const std::string& line) {
    static const char* const bad[] = {"korg", "ms-20", "ms20", "ms10", "moog", "oberheim", "roland", "tb-303", "tb303", "yamaha", "tr-808", "juno", "jupiter-"};
    const std::string l = lowerOf(line);
    for (const char* b : bad) if (l.find(b) != std::string::npos) return true;
    // the three-letter name, as a word and in capitals
    for (std::size_t i = line.find("SEM"); i != std::string::npos; i = line.find("SEM", i + 1)) {
        const bool l0 = i == 0 || !std::isalnum(static_cast<unsigned char>(line[i - 1]));
        const bool r0 = i + 3 >= line.size() || !std::isalnum(static_cast<unsigned char>(line[i + 3]));
        if (l0 && r0) return true;
    }
    return false;
}
bool displaySource(const std::string& src, const std::string& sym, std::string& out, std::string& err) {
    std::vector<std::string> lines;
    { std::istringstream is(src); std::string l; while (std::getline(is, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); } }
    std::size_t start = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) if (lines[i].rfind("// @shared helpers begin", 0) == 0) { start = i; break; }
    if (start == 0) while (start < lines.size() && lines[start].rfind("//", 0) == 0) ++start;      // no marker: skip the opening comment block
    std::string name = sym; if (!name.empty()) name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
    out = "// " + name + ": built into Cinderbox, as plain Ember. Press EDIT A COPY to make it yours.\n"
          "// The @param lines are the knobs; the rest is the filter itself.\n\n";
    for (std::size_t i = start; i < lines.size(); ++i) {
        std::string l = lines[i];
        if (namesMaker(l)) {
            const std::size_t c = l.find("//");
            if (c == std::string::npos) { err = "line " + std::to_string(i + 1) + " names a maker in code: " + l; return false; }
            l = l.substr(0, c);
            while (!l.empty() && l.back() == ' ') l.pop_back();
            if (l.empty()) l = "//";
        }
        out += l + "\n";
    }
    if (namesMaker(out)) { err = "a maker's name is left in the shown source"; return false; }
    return true;
}
std::string cEscaped(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\\') o += "\\\\";
        else if (c == '"') o += "\\\"";
        else if (c == '?') o += "\\?";
        else if (c < 32 || c > 126) { char b[8]; std::snprintf(b, sizeof b, "\\%03o", c); o += b; }
        else o += char(c);
    }
    o += '"';
    return o;
}

std::string cLiteral(const std::string& s) {
    std::string o = "\n";
    std::size_t i = 0;
    while (i < s.size()) {
        o += "    \"";
        for (; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '\n') { o += "\\n\""; ++i; break; }
            if (c == '\\') o += "\\\\"; else if (c == '"') o += "\\\""; else if (c == '?') o += "\\?";
            else if (c < 32 || c > 126) { char b[8]; std::snprintf(b, sizeof b, "\\%03o", c); o += b; }
            else o += char(c);
        }
        if (i >= s.size() && (s.empty() || s.back() != '\n')) o += "\"";
        o += "\n";
    }
    return o;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: ember_aot <script.ember> <symbol> <out.cpp>\n"); return 2; }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in) return fail(std::string("cannot read ") + argv[1]) ? 0 : 1;
    std::stringstream ss; ss << in.rdbuf();
    const std::string src = ss.str(), sym = argv[2];
    Built a, b; std::string err;
    if (!build(src, 0, a, err) || !build(src, 1, b, err)) { std::fprintf(stderr, "ember_aot: %s\n", err.c_str()); return 1; }
    if (a.fns.size() != b.fns.size() || a.natives != b.natives || a.globals != b.globals) return fail("the two builds differ in shape") ? 0 : 1;
    for (std::size_t i = 0; i < a.fns.size(); ++i) {
        if (a.fns[i].bytes.size() != b.fns[i].bytes.size()) return fail("function " + a.fns[i].name + " differs in size between the two builds") ? 0 : 1;
        for (std::size_t k = 0; k < a.fns[i].bytes.size(); ++k)
            if (a.fns[i].bytes[k] != b.fns[i].bytes[k]) {
                std::fprintf(stderr, "ember_aot: function %s differs at byte %zu between the two builds (an address the rewrite missed)\n",
                             a.fns[i].name.c_str(), k);
                return 1;
            }
    }
    // lay the code out
    std::vector<std::uint8_t> blob;
    std::vector<std::uint32_t> slotOff(a.slotCount, 0xFFFFFFFFu);
    for (auto& f : a.fns) {
        while (blob.size() % 16) blob.push_back(kX64 ? 0xCC : 0x00);
        if (f.slot < 0 || std::size_t(f.slot) >= slotOff.size()) return fail("bad slot") ? 0 : 1;
        slotOff[std::size_t(f.slot)] = std::uint32_t(blob.size());
        blob.insert(blob.end(), f.bytes.begin(), f.bytes.end());
    }
    while (blob.size() % 16) blob.push_back(kX64 ? 0xCC : 0x00);
    const std::size_t tab = (sizeof(ember::context_t) + 7) / 8 * 8;
    if (!kX64 && tab + 8 * (3 + a.natives.size()) > 32760) return fail("table beyond ARM64 ldr reach") ? 0 : 1;

    std::ofstream o(argv[3]);
    if (!o) { std::fprintf(stderr, "ember_aot: cannot open output '%s'\n", argv[3]); return 1; }
    o << "// Generated by ember_aot from " << argv[1] << ". Do not edit.\n#include \"aot_info.hpp\"\n\n";
    o << "#if defined(__APPLE__)\n#define FPSYM(x) \"_\" #x\n#define FPHIDE(x) \".private_extern \" \"_\" #x \"\\n\"\n#elif defined(_WIN32)\n#define FPSYM(x) #x\n#define FPHIDE(x) \"\"\n#else\n#define FPSYM(x) #x\n#define FPHIDE(x) \".hidden \" #x \"\\n\"\n#endif\n\n";
    o << "__asm__(\n \".text\\n\"\n \".p2align 4\\n\"\n \".globl \" FPSYM(" << sym << "_code) \"\\n\"\n FPHIDE(" << sym << "_code)\n \"" << "\" FPSYM(" << sym << "_code) \":\\n\"\n";
    for (std::size_t i = 0; i < blob.size(); i += 32) {
        o << " \" .byte ";
        for (std::size_t k = i; k < std::min(blob.size(), i + 32); ++k) o << (k > i ? "," : "") << int(blob[k]);
        o << "\\n\"\n";
    }
    o << ");\n\nextern \"C\" const unsigned char " << sym << "_code[];\n\nnamespace {\n";
    o << "const std::uint32_t k_slots[] = {"; for (auto s : slotOff) o << s << "u,"; o << "};\n";
    o << "const char* const k_natives[] = {"; for (auto& n : a.natives) o << "\"" << n << "\","; o << "nullptr};\n";
    o << "const unsigned char k_globals[] = {"; for (auto c : a.globals) o << int(c) << ","; if (a.globals.empty()) o << "0"; o << "};\n";
    o << "const fp::aot::Param k_params[] = {"; for (auto& p : a.params) {
        o << "{" << p.id << "," << cEscaped(p.name) << "," << cEscaped(p.units) << "," << std::hexfloat << p.lo << "f," << p.hi << "f," << p.def << "f},"; o << std::defaultfloat; }
    if (a.params.empty()) { o << "{0,\"\",\"\",0,0,0}"; }
    o << "};\n}\n\n";
    auto slotOf = [&](const char* n) { auto it = a.slots.find(n); return it == a.slots.end() ? -1 : it->second; };
    std::string shown, serr;
    if (!displaySource(src, sym, shown, serr)) { std::fprintf(stderr, "ember_aot: %s: %s\n", argv[1], serr.c_str()); return 1; }
    o << "namespace {\nconst char k_source[] =" << cLiteral(shown) << ";\n}\n\n";
    o << "extern const fp::aot::FilterInfo kAot_" << sym << " = {\"" << sym << "\", " << sym << "_code, " << blob.size() << ", " << tab << ", "
      << slotOff.size() << ", k_slots, " << a.natives.size() << ", k_natives, k_globals, " << a.globals.size() << ", "
      << slotOf("process_f32") << ", " << slotOf("process_f64") << ", " << slotOf("get_latency") << ", " << slotOf("get_tail") << ", "
      << a.params.size() << ", k_params, " << fnv(blob) << "ULL, " << a.trapSites << ", " << a.patched << ", k_source, sizeof k_source - 1};\n";
    o.flush();
    if (!o.good()) { std::fprintf(stderr, "ember_aot: write failed for '%s'\n", argv[3]); return 1; }
    std::printf("ember_aot %s: %zu functions, %zu code bytes, %zu sites rewritten (%zu trap), %zu natives, %zu global bytes, two builds identical, hash %016llx\n",
                sym.c_str(), a.fns.size(), blob.size(), a.patched, a.trapSites, a.natives.size(), a.globals.size(), (unsigned long long)fnv(blob));
    return 0;
}
