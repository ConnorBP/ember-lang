// wasm_build.cpp - see wasm_build.hpp.
#include "wasm_build.hpp"

#include "binding_builder.hpp"
#include "codegen.hpp"
#include "ember_pass.hpp"
#include "ember_pass_pipeline.hpp"
#include "ember_pass_registry.hpp"
#include "engine.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "ext_opt.hpp"
#include "globals.hpp"
#include "import.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"
#include "source_map.hpp"
#include "thin_ir_ser.hpp"
#include "thin_lower.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <sstream>
#include <unordered_set>

namespace ember {

const char* wasm_default_pass_recipe() {
    // Keep in step with kAudioPassRecipe in examples/vst3_wrapper/audio_pipeline.cpp.
    return "inline,ssa,constprop,forward,copyprop,instcombine,cse,gvn,licm,lsr,bounds-elim,boolbranch,dce,dse,simplifycfg,spill_elim,peephole";
}

namespace {
std::string stripQuotes(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') return s.substr(1, s.size() - 2);
    return s;
}
std::string jesc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}
uint64_t fnv1a(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}
}  // namespace

bool build_wasm_module(const WasmBuildInput& in, WasmBuildOutput& out) {
    try {
        std::string source = in.source;
        if (in.resolve_imports && !in.path.empty()) {
            namespace fs = std::filesystem;
            std::unordered_set<std::string> seen;
            std::error_code ec;
            seen.insert(fs::weakly_canonical(fs::path(in.path), ec).string());
            SourceMap smap;
            source = resolve_imports(in.source, fs::path(in.path).parent_path().string(), seen, &smap, in.path);
        }
        out.state = std::make_shared<WasmBuildState>();
        WasmBuildState& st = *out.state;
        st.source = source;
        auto lexed = tokenize(source, in.path.c_str());
        if (!lexed.ok) { out.error = "lex error: " + lexed.error; return false; }
        auto parsed = parse(std::move(lexed.toks));
        if (!parsed.ok) { out.error = "parse error: " + parsed.error; return false; }
        st.program = std::move(parsed.program);
        Program& program = st.program;
        st.slots = assign_script_slots(program);
        auto& slots = st.slots;

        if (in.natives) st.natives = *in.natives;
        else { ext_audio::register_natives(st.natives); ext_math::register_natives(st.natives); }
        const std::unordered_map<std::string, NativeSig>* natives = &st.natives;
        st.layouts = build_struct_layouts(program);
        auto& layouts = st.layouts;
        program.string_xor_key = 0;
        SemaLimits limits;
        limits.checked_arith = in.debug;
        auto checked = sema(program, st.natives, slots, PERM_FFI, nullptr, &layouts, nullptr, &limits);
        if (!checked.ok) {
            std::ostringstream m;
            m << "semantic validation failed";
            for (const auto& e : checked.errors) m << "\n  " << e.line << ':' << e.col << ": " << e.msg;
            out.error = m.str();
            return false;
        }

        HostGlobalsLayout& gl = st.gl;
        std::string lerr;
        if (!compute_host_globals_layout(program, layouts, gl, &lerr)) { out.error = "globals layout error: " + lerr; return false; }
        GlobalsBlock& gb = st.gb;
        if (!register_host_globals(program, gl, gb, &lerr)) { out.error = "globals layout error: " + lerr; return false; }
        std::vector<uint8_t>& store = st.store;
        store.assign(size_t(gl.total_size) + 16, 0);
        gb.base = int64_t(reinterpret_cast<intptr_t>(store.data()));
        {
            GlobalInitCtx gic{store, gb.index, gb.types};
            gic.offsets = &gb.offsets;
            gic.sizes = &gb.sizes;
            gic.backing_offsets = &gl.backing_offsets;
            gic.structs = &layouts;
            eval_global_initializers(program, gic);
        }
        out.globals_image.assign(store.begin(), store.begin() + std::ptrdiff_t(gl.total_size));

        CodeGenCtx& ctx = st.ctx;
        ctx.checked_arith = in.debug;
        ctx.globals_base = gb.base;
        ctx.globals_index = &gb.index;
        ctx.globals_types = &gb.types;
        ctx.globals_offsets = &gb.offsets;
        ctx.dispatch_base = 0;
        ctx.natives = natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        ctx.use_context_reg = true;
        ctx.safe_defaults();
        ctx.max_call_depth = in.max_call_depth;
        st.allowlist = build_fn_allowlist(slots, int(program.funcs.size()));
        ctx.fn_allowlist_base = int64_t(reinterpret_cast<intptr_t>(st.allowlist.data()));
        ctx.fn_slot_count = int64_t(program.funcs.size());

        std::string spec = in.passes == "default" ? std::string(wasm_default_pass_recipe()) : (in.passes == "none" ? std::string() : in.passes);
        EmberPassRegistry& registry = st.registry;
        EmberPassManager& manager = st.manager;
        if (!spec.empty()) {
            ext_opt::register_passes(registry);
            std::string perr;
            if (!build_pipeline_from_string(spec, registry, manager, &perr)) { out.error = "pass recipe: " + perr; return false; }
            ctx.pass_manager = &manager;
            ctx.enable_ir_backend = true;
            if (spec.find("inline") != std::string::npos) {
                ctx.inline_funcs = &program.funcs;
                ctx.inline_assume_static_module = true;   // one module, replaced as a whole
            }
        }

        // lower + passes. The inliner resolves callees by lowering them on demand, as compile_func does.
        out.thfs.reserve(program.funcs.size());
        for (auto& fn : program.funcs) {
            ThinFunction thf = lower_function(fn, ctx);
            if (thf.blocks.empty() || thf.non_serializable) {
                out.error = "function '" + fn.name + "' is not lowerable to ThinIR" +
                            (thf.non_serializable_reason.empty() ? std::string() : " (" + thf.non_serializable_reason + ")");
                return false;
            }
            if (!fn.ns.empty()) thf.name = fn.ns + "::" + fn.name;   // the slot-map key: unique across namespaces
            out.entry_names.push_back(thf.name);
            if (ctx.pass_manager) {
                EmberAnalysisManager am;
                std::unordered_map<int32_t, std::optional<ThinFunction>> cache;
                if (ctx.inline_funcs) {
                    const std::vector<FuncDecl>* funcs = ctx.inline_funcs;
                    const int32_t self_slot = fn.slot;
                    am.callee_resolver = [funcs, self_slot, &ctx, &cache](int32_t slot) -> const ThinFunction* {
                        if (slot < 0 || slot == self_slot) return nullptr;
                        auto cit = cache.find(slot);
                        if (cit != cache.end()) return cit->second ? &(*cit->second) : nullptr;
                        const FuncDecl* target = nullptr;
                        for (const auto& cand : *funcs) if (cand.slot == slot) { target = &cand; break; }
                        if (!target || target->is_lambda || target->is_coroutine) { cache.emplace(slot, std::nullopt); return nullptr; }
                        bool noinline = false;
                        for (const auto& ann : target->annotations) if (ann.name == "noinline") noinline = true;
                        if (noinline) { cache.emplace(slot, std::nullopt); return nullptr; }
                        CodeGenCtx cc = ctx;
                        cc.pass_manager = nullptr; cc.analysis_manager = nullptr; cc.inline_funcs = nullptr; cc.enable_regalloc = false;
                        ThinFunction lowered = lower_function(*target, cc);
                        if (lowered.blocks.empty() || lowered.non_serializable) { cache.emplace(slot, std::nullopt); return nullptr; }
                        auto [it, _] = cache.emplace(slot, std::move(lowered));
                        return &(*it->second);
                    };
                }
                ctx.pass_manager->run(thf, am);
                std::string verr;
                if (!verify_thin_function_for_codegen(thf, &verr)) { out.error = "verify after passes failed for '" + fn.name + "': " + verr; return false; }
            }
            out.thfs.push_back(std::move(thf));
        }

        // metadata for the module
        std::string meta;
        {
            std::string plugin_name;
            std::string params = "\"params\":[";
            bool first = true;
            for (const auto& fn : program.funcs) for (const auto& ann : fn.annotations) {
                if (ann.name == "plugin" && !ann.args.empty()) plugin_name = stripQuotes(ann.args[0]);
                if (ann.name == "param" && ann.args.size() >= 5) {
                    if (!first) params += ",";
                    first = false;
                    params += "{\"id\":" + ann.args[0] + ",\"title\":\"" + jesc(stripQuotes(ann.args[1])) + "\",\"min\":" + ann.args[2] +
                              ",\"max\":" + ann.args[3] + ",\"default\":" + ann.args[4] + "}";
                }
            }
            params += "]";
            char hash[32]; std::snprintf(hash, sizeof hash, "%016llx", (unsigned long long)fnv1a(source));
            meta = "\"source_hash\":\"" + std::string(hash) + "\",\"plugin\":\"" + jesc(plugin_name) + "\"," + params;
        }

        std::vector<const ThinFunction*> ptrs;
        for (const auto& t : out.thfs) ptrs.push_back(&t);
        WasmEmitOptions opt;
        opt.profile = in.profile;
        opt.globals_image = &out.globals_image;
        opt.stack_bytes = in.stack_bytes;
        opt.exports = in.exports;
        opt.extra_meta = meta;
        opt.depth_elision = in.depth_elision;
        opt.allow_imports = in.allow_imports;
        opt.mutant = in.mutant;
        out.emit = emit_wasm_module(ptrs, ctx, opt);
        return out.emit.ok();
    } catch (const std::exception& e) {
        out.error = std::string("internal error: ") + e.what();
        return false;
    }
}

}  // namespace ember
