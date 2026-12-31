// main.swift - Minimal Swift interpreter sample over CEmber (GA-IOS-07).
//
// Demonstrates:
//   1. Creating an engine with `EMBER_BACKEND_INTERP` via `ember_engine_create`.
//   2. Registering a permission-gated native callback (`EMBER_PERM_CONSOLE`).
//   3. Printing compile diagnostics when a script lacks the required permission.
//   4. Compiling and running a script that invokes the native callback.
//   5. Inspecting and printing structured `ember_trap_info` on a runtime trap.

import CEmber

private final class HostState {
    var scale: Int64
    var calls: Int64

    init(scale: Int64, calls: Int64) {
        self.scale = scale
        self.calls = calls
    }
}

private func hostScaledLog(
    userData: UnsafeMutableRawPointer?,
    args: UnsafePointer<Int64>?,
    argc: Int32,
    outTrap: UnsafeMutablePointer<Int32>?
) -> Int64 {
    guard let userData, let args, argc == 1 else {
        outTrap?.pointee = Int32(EMBER_TRAP_BAD_CALL_TARGET.rawValue)
        return 0
    }
    let state = Unmanaged<HostState>.fromOpaque(userData).takeUnretainedValue()
    state.calls += 1
    let value = args[0]
    let scaled = value * state.scale
    print("[host_log] value=\(value) scaled=\(scaled) call=\(state.calls)")
    return scaled
}

private func cCharArrayToString<T>(_ tuple: T) -> String {
    withUnsafeBytes(of: tuple) { raw in
        let end = raw.firstIndex(of: 0) ?? raw.count
        return String(decoding: raw[..<end], as: UTF8.self)
    }
}

private func printDiagnostics(engine: OpaquePointer) {
    let count = ember_module_diagnostic_count(engine)
    for idx in 0..<count {
        var diag = ember_diagnostic()
        guard ember_module_diagnostic_at(engine, idx, &diag) == EMBER_OK else { continue }
        let severity = diag.severity == Int32(EMBER_DIAG_ERROR.rawValue) ? "error" : "warning"
        let msg = diag.message.map { String(cString: $0) } ?? ""
        print("  diag[\(idx)] \(severity) (\(diag.line):\(diag.col)): \(msg)")
    }
}

private func printTrap(_ trap: ember_trap_info) {
    let fnName = cCharArrayToString(trap.function)
    let message = cCharArrayToString(trap.message)
    print("  trap code=\(trap.code) fn=\(fnName) loc=\(trap.line):\(trap.col) msg=\(message)")
}

private func compileScript(
    engine: OpaquePointer,
    source: String,
    name: String
) -> OpaquePointer? {
    var module: OpaquePointer?
    var text = source
    let status = text.withUTF8 { buffer -> ember_status in
        let ptr = buffer.baseAddress.map { UnsafeRawPointer($0).assumingMemoryBound(to: CChar.self) }
        return name.withCString { cName in
            ember_compile(engine, ptr, buffer.count, cName, &module)
        }
    }
    if status != EMBER_OK {
        let lastError = ember_engine_last_error(engine).map { String(cString: $0) } ?? ""
        print("compile '\(name)' failed (status=\(status.rawValue)): \(lastError)")
        printDiagnostics(engine: engine)
        return nil
    }
    return module
}

func runEmberSample() -> Int32 {
    print("Ember C ABI version: \(ember_c_abi_version())")

    let script = """
    fn run_demo(x: i64) -> i64 {
        return host_scaled_log(x) + 1;
    }

    fn div_by_zero_demo(a: i64, b: i64) -> i64 {
        return a / b;
    }
    """

    // 1. Default sandboxed engine (perm_mask == 0): calling host_scaled_log must fail compile.
    var sandboxCfg = ember_engine_config()
    ember_engine_config_default(&sandboxCfg)
    sandboxCfg.backend = EMBER_BACKEND_INTERP.rawValue
    sandboxCfg.perm_mask = UInt32(EMBER_PERM_NONE)

    var sandboxEngine: OpaquePointer?
    guard ember_engine_create(&sandboxCfg, &sandboxEngine) == EMBER_OK, let sandboxEngine else {
        print("failed to create sandboxed engine")
        return 1
    }
    defer { ember_engine_destroy(sandboxEngine) }

    let state = HostState(scale: 10, calls: 0)
    return withExtendedLifetime(state) {
        let statePtr = Unmanaged.passUnretained(state).toOpaque()
        let regSandbox = "host_scaled_log".withCString { cName in
            ember_engine_register_native(
                sandboxEngine,
                cName,
                1,
                UInt32(EMBER_PERM_CONSOLE),
                hostScaledLog,
                statePtr
            )
        }
        guard regSandbox == EMBER_OK else {
            print("failed to register native on sandboxed engine")
            return 1
        }

        print("1) Checking permission gating with EMBER_PERM_NONE:")
        if let unexpectedMod = compileScript(engine: sandboxEngine, source: script, name: "sandbox_demo") {
            ember_module_destroy(unexpectedMod)
            print("error: compile unexpectedly succeeded without EMBER_PERM_CONSOLE")
            return 1
        }

        // 2. Permitted interpreter engine (EMBER_BACKEND_INTERP + EMBER_PERM_CONSOLE).
        var cfg = ember_engine_config()
        ember_engine_config_default(&cfg)
        cfg.backend = EMBER_BACKEND_INTERP.rawValue
        cfg.perm_mask = UInt32(EMBER_PERM_CONSOLE)
        cfg.step_budget = 10_000

        var engine: OpaquePointer?
        guard ember_engine_create(&cfg, &engine) == EMBER_OK, let engine else {
            print("failed to create permitted engine")
            return 1
        }
        defer { ember_engine_destroy(engine) }

        print("2) Engine backend: \(ember_engine_backend(engine)) (expected INTERP=\(EMBER_BACKEND_INTERP.rawValue))")

        let regOk = "host_scaled_log".withCString { cName in
            ember_engine_register_native(
                engine,
                cName,
                1,
                UInt32(EMBER_PERM_CONSOLE),
                hostScaledLog,
                statePtr
            )
        }
        guard regOk == EMBER_OK else {
            print("failed to register native on permitted engine")
            return 1
        }

        guard let module = compileScript(engine: engine, source: script, name: "swift_demo") else {
            return 1
        }
        defer { ember_module_destroy(module) }

        // 3. Call script function invoking the permission-gated native callback.
        var outValue: Int64 = 0
        var trap = ember_trap_info()
        let callArgs: [Int64] = [4]
        let callStatus = callArgs.withUnsafeBufferPointer { buf in
            "run_demo".withCString { cFn in
                ember_call_i64(module, cFn, buf.baseAddress, Int32(buf.count), &outValue, &trap)
            }
        }
        guard callStatus == EMBER_OK else {
            print("run_demo failed (status=\(callStatus.rawValue))")
            printTrap(trap)
            return 1
        }
        print("3) run_demo(4) = \(outValue)")

        // 4. Trigger a runtime trap and print structured trap info.
        let trapArgs: [Int64] = [10, 0]
        let trapStatus = trapArgs.withUnsafeBufferPointer { buf in
            "div_by_zero_demo".withCString { cFn in
                ember_call_i64(module, cFn, buf.baseAddress, Int32(buf.count), &outValue, &trap)
            }
        }
        print("4) div_by_zero_demo(10, 0) status=\(trapStatus.rawValue) (expected TRAP=\(EMBER_ERR_TRAP.rawValue))")
        printTrap(trap)

        return trapStatus == EMBER_ERR_TRAP ? 0 : 1
    }
}

let exitCode = runEmberSample()
if exitCode != 0 {
    fatalError("EmberSample failed with code \(exitCode)")
}
