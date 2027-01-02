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
#include <functional>
#include <memory>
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
    bool meta = true;                        // false: no "ember.meta" section; a host that keeps WasmEmitResult::sites needs none (it was half of Cairnlight's module)
    bool allow_imports = true;               // false: a library native (sin, exp, ...) is refused instead of imported
    bool refuse_recursion = false;           // imported memory: refuse a module whose call graph recurses (the host keeps it on its interpreter)
    bool depth_elision = true;               // drop the depth checks when the call graph is acyclic and shallow
    int mutant = 0;                          // deliberate emitter faults; only honoured when built with EMBER_WASM_MUTANTS

    // ----- imported memory (docs/planning/plan_WASM_BACKEND.md 12) ---------------------------------------------------------
    // Own (the default): the module makes its own memory and exports it, as the filters and the conformance suite use it.
    // Imported: the module shares a host's memory (the console's, or a test host's) at addresses the host chooses, takes
    // frame slots one by one as wasm locals, keeps the budget in memory, imports every native by name as ember.<name>, and
    // exports no memory or counters. Nothing in the module's own mode changes by one byte.
    enum class Memory { Own, Imported };
    Memory memory = Memory::Own;
    uint32_t budget_addr = 0;                // i64: the work counter (context_t::budget_remaining)
    uint32_t depth_limit_addr = 0;           // i32: the call-depth limit, read at run time when depth checks are kept
    uint32_t trap_addr = 0;                  // the trap record, 32 bytes: u32 site at +0, i64 a at +8, i64 b at +16
    uint32_t stack_base = 0, stack_size = 0; // the shadow stack (frames of aggregate locals)
    uint32_t globals_addr = 0;               // 0: CodeGenCtx::globals_base
    // A string literal is used where it lies (the host address of ThinFunction::rodata) unless the function may write through
    // a byte slice. With embed_data the module instead carries the literals (placed from rodata_base) and the globals image as
    // data segments, so a host that is not the console can run it.
    bool embed_data = false;
    uint32_t rodata_base = 0;
    // Natives the host provides. Default: every registered native that has no inline form. A test host lists its own.
    bool import_all_natives = true;
    std::vector<std::string> importable_natives;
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
    // Imported memory only
    bool depth_elided = false;               // no call-depth check in the module ...
    int32_t min_call_depth = 0;              // ... which is correct only at a limit of at least this
    uint32_t literal_copies = 0;             // functions that copy a string literal to their frame
    uint32_t max_frame = 0;                  // the largest shadow frame, bytes
    uint32_t stack_need = 0;                 // shadow stack bytes the worst call path uses (0: recursion, see the limit)
    std::vector<std::string> native_imports; // ember.<name>, in function index order
    // Per script function (the index of `fns`), for a host that warms the code up: the wasm parameter types, one letter each
    // (I i64, F f32, D f64, i i32), and whether a call with the work counter at 0 can only trap at the function's entry check,
    // touching nothing but the shadow frame. Not part of the module's bytes.
    std::vector<std::string> fn_param_types;
    std::vector<uint8_t> fn_warm_safe;
    bool ok() const { return !bytes.empty(); }
};

// Fixed memory addresses of the module (documented in the plan, section 2.4).
namespace wasm_layout {
inline constexpr uint32_t kTrapRecord = 16;   // u32 site id (0 = none), i64 a at +8, i64 b at +16
inline constexpr uint32_t kReserved = 1024;
}

WasmEmitResult emit_wasm_module(const std::vector<const ThinFunction*>& fns, const CodeGenCtx& ctx, const WasmEmitOptions& opt);

// The same module, made in pieces, for a host whose thread also has a picture to draw: step() works until `enough` says so (asked after each function) and is true
// when result() is complete. The functions and ctx must stay as they are meanwhile. Without `enough` one step does it all: that is emit_wasm_module.
class WasmEmitJob {
public:
    WasmEmitJob(const std::vector<const ThinFunction*>& fns, const CodeGenCtx& ctx, const WasmEmitOptions& opt);
    ~WasmEmitJob();
    WasmEmitJob(const WasmEmitJob&) = delete;
    WasmEmitJob& operator=(const WasmEmitJob&) = delete;
    bool step(const std::function<bool()>& enough);
    WasmEmitResult& result();

private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace ember
