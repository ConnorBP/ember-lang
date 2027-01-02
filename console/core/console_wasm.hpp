// console_wasm.hpp - the web build's WebAssembly backend for carts (docs/planning/plan_WASM_BACKEND.md 12, stages J1b and J1c).
//
// The cart runs on the ThinIR interpreter from the first tick. After the source has stood still for a while the same lowered
// functions are turned into one module by the engine's WebAssembly emitter (imported-memory mode), compiled by the browser in the
// background, instantiated against the console's own memory, warmed up, and then used from the next tick on. The module shares
// the console's memory (the globals block, the string literals, one static context_t, a shadow stack) and imports the console's
// natives from its function table by index, so a compiled call reaches no code but the natives the cart names. Any refusal or
// failure leaves the cart on the interpreter and says why. Only the Emscripten build has this (the JavaScript glue is EM_JS);
// the wasm2js page and every native build compile it out.
#pragma once
#include "codegen.hpp"
#include "context.hpp"
#include "sema.hpp"
#include "thin_emit_wasm.hpp"
#include "thin_ir.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(__EMSCRIPTEN__) && defined(EMBER_WASM_INTERP) && !defined(EMBER_CONSOLE_NO_WASM_CARTS)
#define EMBER_CONSOLE_HAS_WASM 1
#endif

namespace ember::console {

#if defined(EMBER_CONSOLE_HAS_WASM)
// The result of one compiled call.
struct WasmCallResult {
    bool trapped = false;
    int64_t value = 0;
    TrapReason reason = TrapReason::None;
    std::string detail;
    uint32_t line = 0, col = 0;
    bool has_ops = false;       // a bounds check: the index and the length it failed with
    int64_t op0 = 0, op1 = 0;
};

class WasmCart {
public:
    WasmCart();
    ~WasmCart();                       // frees the JavaScript side; a result that arrives later is dropped
    WasmCart(const WasmCart&) = delete;
    WasmCart& operator=(const WasmCart&) = delete;

    // Emits the module for `thfs` and hands the bytes to the browser's compiler: in the background, or at once when `sync`. Works until `budget_ms` is spent
    // (without end when it is negative) and goes on at the next call: 0 not done yet, 1 done, -1 the emitter refuses (why set). One piece took Cairnlight
    // 60 ms on a desktop and several times that on a phone, in the middle of play.
    int emit(const std::vector<ThinFunction>& thfs, const CodeGenCtx& cg, bool sync, double budget_ms, std::string& why);
    // 0 still compiling, 1 compiled, -1 failed (why set).
    int poll(std::string& why);
    // Links the compiled module to the console's memory and natives. False with `why` set on a link error.
    bool instantiate(const std::vector<ThinFunction>& thfs, const std::unordered_map<std::string, NativeSig>& natives, std::string& why);
    // Calls every function once with the work counter at 0 (it traps at its entry check) so the browser compiles it now and
    // not during a tick. Works until `budget_ms` is spent; true when every function has been done.
    bool warm(double budget_ms);

    // Prepares the static context for one call as a fresh context_t would be, and runs function `fn` (an index into the thfs).
    context_t& begin_call(int64_t budget, int depth_limit);
    WasmCallResult call(int fn, const std::vector<ThinFunction>& thfs);

    bool depth_elided() const { return depth_elided_; }
    int32_t min_call_depth() const { return min_call_depth_; }
    size_t module_bytes() const { return bytes_; }
    double emit_ms() const { return emit_ms_; }
    double compile_ms() const { return compile_ms_; }
    uint32_t id() const { return id_; }

private:
    uint32_t id_ = 0;
    std::unique_ptr<context_t> ctx_;
    std::unique_ptr<uint8_t[]> mem_;   // the trap record, then the shadow stack
    uint8_t* trap_ = nullptr;
    std::unique_ptr<WasmEmitJob> job_; // while the module is being made
    bool big_stack_ = false;           // the second try, with the larger shadow stack
    std::vector<WasmTrapSite> sites_;
    std::vector<std::string> param_types_;
    std::vector<uint8_t> warm_safe_;
    size_t warm_next_ = 0;
    bool depth_elided_ = false;
    int32_t min_call_depth_ = 0;
    size_t bytes_ = 0;
    double emit_ms_ = 0, compile_ms_ = 0, t_compile_start_ = 0;
    bool sync_ = false;
};
#endif

// 0 when the page's module cannot run compiled carts, else 3 (the ec_stat(16) value of the WebAssembly backend).
int wasm_backend_id();
// Compiled carts alive now (a test loads 300 carts in a row and checks that this returns to one).
int wasm_live_carts();
#if defined(EMBER_WASM_MUTANTS) && defined(EMBER_CONSOLE_HAS_WASM)
int wasm_mutant();   // mutation runs only
#endif

}  // namespace ember::console
