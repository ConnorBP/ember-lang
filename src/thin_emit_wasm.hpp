// thin_emit_wasm.hpp - the ThinIR to WebAssembly emitter (docs/planning/plan_WASM_BACKEND.md section 2).
//
// One call turns the lowered ThinIR of a whole script into the bytes of one module. Unlike the native emitters it works on
// the whole module, because a wasm call names a function index. The result is deterministic: the same IR gives the same
// bytes on every host.
//
// Semantics follow the ThinIR interpreter (src/thin_interp.cpp) operation by operation; the conformance suite
// (tests/backend_conf) compares the two, and the x64 and ARM64 JITs, bit for bit.
#pragma once
#include "codegen.hpp"
#include "thin_ir.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ember {

struct WasmEmitOptions {
    enum class Profile { Script, Audio };
    Profile profile = Profile::Script;
    // Initial bytes of the globals block (the evaluated initialisers); its size is the block's size.
    const std::vector<uint8_t>* globals_image = nullptr;
    uint32_t stack_bytes = 1u << 20;         // shadow stack
    // Names to export. Empty: every function (Script) / the audio entry points (Audio).
    std::vector<std::string> exports;
    std::string extra_meta;                  // appended verbatim to the "ember.meta" custom section (a JSON object body)
    bool allow_imports = true;               // false: a library native (sin, exp, ...) is refused instead of imported
    bool depth_elision = true;               // drop the depth checks when the call graph is acyclic and shallow
    int mutant = 0;                          // deliberate emitter faults; only honoured when built with EMBER_WASM_MUTANTS
};

struct WasmTrapSite {
    uint8_t reason = 0;
    std::string detail, fn;
    uint32_t line = 0, col = 0;
    bool has_operands = false;               // the trap record's two operand words are meaningful
};

struct WasmEmitResult {
    std::vector<uint8_t> bytes;              // empty on refusal
    std::vector<std::string> refusals;       // every reason, not just the first
    std::vector<std::string> refused_ops;    // one entry per refusal: the construct (an op or native name), for coverage counts
    std::vector<WasmTrapSite> sites;         // site id N is sites[N - 1]
    std::vector<std::string> imports;        // "ember.<name>" in index order
    uint32_t globals_base = 0, memory_pages = 0;
    bool ok() const { return !bytes.empty(); }
};

// Fixed memory addresses of the module (documented in the plan, section 2.4).
namespace wasm_layout {
inline constexpr uint32_t kTrapRecord = 16;   // u32 site id (0 = none), i64 a at +8, i64 b at +16
inline constexpr uint32_t kReserved = 1024;
}

WasmEmitResult emit_wasm_module(const std::vector<const ThinFunction*>& fns, const CodeGenCtx& ctx, const WasmEmitOptions& opt);

}  // namespace ember
