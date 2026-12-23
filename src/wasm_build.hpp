// wasm_build.hpp - from script source to the bytes of a WebAssembly module (docs/planning/plan_WASM_BACKEND.md 2.1).
//
// Lexes, parses, checks, lays out the globals, lowers every function to ThinIR, runs the passes and calls the emitter.
// `ember_cli emit-wasm`, the conformance runner and the filter tests all go through here, so there is one recipe.
#pragma once
#include "codegen.hpp"
#include "ember_pass_pipeline.hpp"
#include "ember_pass_registry.hpp"
#include "globals.hpp"
#include "lifecycle.hpp"
#include "sema.hpp"
#include "source_map.hpp"
#include "thin_emit_wasm.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ember {

struct WasmBuildInput {
    std::string source;                       // the script text (imports are resolved first when `path` is set and `resolve_imports` is true)
    std::string path;                         // for diagnostics and imports
    bool resolve_imports = true;
    WasmEmitOptions::Profile profile = WasmEmitOptions::Profile::Script;
    // "default": the audio recipe (inline, ssa, ... see wasm_build.cpp); "none"; or a comma separated pass list.
    std::string passes = "default";
    bool debug = false;                       // checked arithmetic is not supported by the emitter: refused
    int max_call_depth = 512;
    uint32_t stack_bytes = 1u << 20;
    std::vector<std::string> exports;
    // Natives the script may call (sema and lowering). Null: the audio and math extensions.
    const std::unordered_map<std::string, NativeSig>* natives = nullptr;
    int mutant = 0;                           // test builds only (EMBER_WASM_MUTANTS)
    bool depth_elision = true;
    bool allow_imports = true;
};

// Everything the front end produced, kept alive so a test can run the same program on the interpreter and the native
// JITs. The context points into this object, so it is held by pointer and never copied.
struct WasmBuildState {
    Program program;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, NativeSig> natives;
    StructLayoutTable layouts;
    HostGlobalsLayout gl;
    GlobalsBlock gb;
    std::vector<uint8_t> store;               // the globals block the interpreter and the JITs use (real addresses)
    std::vector<uint8_t> allowlist;
    EmberPassRegistry registry;
    EmberPassManager manager;
    CodeGenCtx ctx;
    std::shared_ptr<SourceMap> smap;
    std::string source;                       // after import resolution
};

struct WasmBuildOutput {
    std::shared_ptr<WasmBuildState> state;
    WasmEmitResult emit;
    std::string error;                        // a compile error (lex, parse, sema, layout); empty when the emitter ran
    std::vector<std::string> entry_names;     // every function of the program, in module order
    // The lowered IR, kept so tests can feed the same functions to the interpreter and the native emitters.
    std::vector<ThinFunction> thfs;
    std::vector<uint8_t> globals_image;
    bool ok() const { return error.empty() && emit.ok(); }
};

// Runs the whole pipeline. Never throws.
bool build_wasm_module(const WasmBuildInput& in, WasmBuildOutput& out);

// The pass recipe used for "default" (the audio recipe of examples/vst3_wrapper/audio_pipeline.cpp: no pass reorders or
// fuses a float operation).
const char* wasm_default_pass_recipe();

}  // namespace ember
