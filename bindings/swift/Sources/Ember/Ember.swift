// Ember.swift - Thin, idiomatic Swift wrapper over include/ember/ember.h (GA-IOS-07).
//
// Exposes the GA-EMBED-02 C ABI with ARC-managed engine/module lifetimes,
// Swift errors for diagnostics/traps, and permission-gated native callbacks.
// For direct C ABI usage without the wrapper, `import CEmber` instead.

import CEmber

/// Execution backend selection matching `ember_backend`.
public enum EmberBackend: UInt32, Sendable {
    case auto = 0
    case interp = 1
    case jit = 2
}

/// Capability permission bitmask matching `EMBER_PERM_*`.
public struct EmberPermissions: OptionSet, Sendable {
    public let rawValue: UInt32

    public init(rawValue: UInt32) {
        self.rawValue = rawValue
    }

    public static let none: EmberPermissions = []
    public static let console = EmberPermissions(rawValue: UInt32(EMBER_PERM_CONSOLE))
    public static let fsRead = EmberPermissions(rawValue: UInt32(EMBER_PERM_FS_READ))
    public static let fsWrite = EmberPermissions(rawValue: UInt32(EMBER_PERM_FS_WRITE))
    public static let process = EmberPermissions(rawValue: UInt32(EMBER_PERM_PROCESS))
    public static let nativeCode = EmberPermissions(rawValue: UInt32(EMBER_PERM_NATIVE_CODE))
    public static let thread = EmberPermissions(rawValue: UInt32(EMBER_PERM_THREAD))
    public static let all: EmberPermissions = [
        .console, .fsRead, .fsWrite, .process, .nativeCode, .thread,
    ]
}

/// Diagnostic severity matching `ember_diag_severity`.
public enum EmberDiagnosticSeverity: Int32, Sendable {
    case error = 0
    case warning = 1
}

/// Structured compile diagnostic copied out of engine-owned storage.
public struct EmberDiagnostic: Sendable, CustomStringConvertible {
    public let severity: EmberDiagnosticSeverity
    public let line: UInt32
    public let column: UInt32
    public let message: String

    public var description: String {
        let level = severity == .error ? "error" : "warning"
        return "\(level) (\(line):\(column)): \(message)"
    }
}

/// Runtime trap reason matching `ember_trap_reason`.
public enum EmberTrapReason: Int32, Sendable {
    case none = 0
    case boundsCheck = 1
    case budgetExceeded = 2
    case stackOverflow = 3
    case illegalInstruction = 4
    case divByZero = 5
    case badCallTarget = 6
    case unhandledThrow = 7
    case keyedDispatchPadding = 8
    case nullDeref = 9
    case integerOverflow = 10
    case divOverflow = 11
    case outOfMemory = 12
    case assertFailed = 13
    case missingReturn = 14
}

/// Structured runtime trap report matching `ember_trap_info`.
public struct EmberTrapInfo: Sendable, CustomStringConvertible {
    public let code: EmberTrapReason
    public let rawCode: Int32
    public let line: UInt32
    public let column: UInt32
    public let function: String
    public let message: String

    public var description: String {
        let fn = function.isEmpty ? "<unknown>" : function
        return "trap \(code) (code=\(rawCode)) in \(fn) at \(line):\(column): \(message)"
    }
}

/// Errors thrown by `EmberEngine` and `EmberModule`.
public enum EmberError: Error, CustomStringConvertible {
    case invalidArgument(String)
    case compileFailed(message: String, diagnostics: [EmberDiagnostic])
    case trap(EmberTrapInfo)
    case notFound(String)
    case unsupported(String)
    case io(String)
    case internalError(String)

    public var description: String {
        switch self {
        case .invalidArgument(let msg): return "invalid argument: \(msg)"
        case .compileFailed(let msg, let diags):
            if diags.isEmpty { return "compile failed: \(msg)" }
            let details = diags.map(\.description).joined(separator: "; ")
            return "compile failed: \(msg) [\(details)]"
        case .trap(let info): return info.description
        case .notFound(let msg): return "not found: \(msg)"
        case .unsupported(let msg): return "unsupported: \(msg)"
        case .io(let msg): return "io error: \(msg)"
        case .internalError(let msg): return "internal error: \(msg)"
        }
    }
}

/// Engine creation configuration mirroring `ember_engine_config`.
public struct EmberEngineConfig: Sendable {
    public var backend: EmberBackend
    public var permissions: EmberPermissions
    public var maxCallDepth: UInt32
    public var stepBudget: UInt64

    public init(
        backend: EmberBackend = .interp,
        permissions: EmberPermissions = .none,
        maxCallDepth: UInt32 = 0,
        stepBudget: UInt64 = 0
    ) {
        self.backend = backend
        self.permissions = permissions
        self.maxCallDepth = maxCallDepth
        self.stepBudget = stepBudget
    }
}

/// Swift host callback signature (0..4 `Int64` arguments returning `Int64`).
/// Throwing `EmberNativeTrap` (or any error) signals a trap back to the runtime.
public typealias EmberNativeHandler = ([Int64]) throws -> Int64

/// Optional error type a native callback can throw to select an exact trap reason.
public struct EmberNativeTrap: Error {
    public let reason: EmberTrapReason

    public init(_ reason: EmberTrapReason) {
        self.reason = reason
    }
}

private final class NativeBox {
    let handler: EmberNativeHandler

    init(handler: @escaping EmberNativeHandler) {
        self.handler = handler
    }
}

private func emberNativeTrampoline(
    userData: UnsafeMutableRawPointer?,
    args: UnsafePointer<Int64>?,
    argc: Int32,
    outTrap: UnsafeMutablePointer<Int32>?
) -> Int64 {
    guard let userData else {
        outTrap?.pointee = EmberTrapReason.badCallTarget.rawValue
        return 0
    }
    let box = Unmanaged<NativeBox>.fromOpaque(userData).takeUnretainedValue()
    let count = max(0, Int(argc))
    let values: [Int64]
    if count > 0, let args {
        values = Array(UnsafeBufferPointer(start: args, count: count))
    } else {
        values = []
    }
    do {
        return try box.handler(values)
    } catch let nativeTrap as EmberNativeTrap {
        outTrap?.pointee = nativeTrap.reason.rawValue
        return 0
    } catch {
        outTrap?.pointee = EmberTrapReason.unhandledThrow.rawValue
        return 0
    }
}

private func cCharArrayToString<T>(_ tuple: T) -> String {
    withUnsafeBytes(of: tuple) { raw in
        let end = raw.firstIndex(of: 0) ?? raw.count
        return String(decoding: raw[..<end], as: UTF8.self)
    }
}

private func makeTrapInfo(_ raw: ember_trap_info) -> EmberTrapInfo {
    EmberTrapInfo(
        code: EmberTrapReason(rawValue: raw.code) ?? .unhandledThrow,
        rawCode: raw.code,
        line: raw.line,
        column: raw.col,
        function: cCharArrayToString(raw.function),
        message: cCharArrayToString(raw.message)
    )
}

private func statusError(_ status: ember_status, message: String) -> EmberError {
    switch status {
    case EMBER_ERR_INVALID_ARG: return .invalidArgument(message)
    case EMBER_ERR_COMPILE: return .compileFailed(message: message, diagnostics: [])
    case EMBER_ERR_NOT_FOUND: return .notFound(message)
    case EMBER_ERR_UNSUPPORTED: return .unsupported(message)
    case EMBER_ERR_IO: return .io(message)
    default: return .internalError(message)
    }
}

/// Owns an `ember_engine*` handle and retains registered native callback boxes.
public final class EmberEngine {
    fileprivate let handle: OpaquePointer
    private var nativeBoxes: [String: NativeBox] = [:]
    // Replaced boxes stay alive until engine teardown so previously compiled
    // modules holding their user_data pointer never dangle.
    private var retiredNativeBoxes: [NativeBox] = []

    /// Current C ABI version compiled into the XCFramework.
    public static var abiVersion: UInt32 {
        ember_c_abi_version()
    }

    public init(config: EmberEngineConfig = EmberEngineConfig()) throws {
        var cConfig = ember_engine_config()
        ember_engine_config_default(&cConfig)
        cConfig.backend = config.backend.rawValue
        cConfig.perm_mask = config.permissions.rawValue
        cConfig.max_call_depth = config.maxCallDepth
        cConfig.step_budget = config.stepBudget

        var rawEngine: OpaquePointer?
        let status = ember_engine_create(&cConfig, &rawEngine)
        guard status == EMBER_OK, let engine = rawEngine else {
            throw statusError(status, message: "ember_engine_create failed (status=\(status.rawValue))")
        }
        self.handle = engine
    }

    deinit {
        ember_engine_destroy(handle)
        nativeBoxes.removeAll()
        retiredNativeBoxes.removeAll()
    }

    /// Resolved backend actually selected by the runtime.
    public var backend: EmberBackend {
        EmberBackend(rawValue: ember_engine_backend(handle)) ?? .interp
    }

    /// Last error string reported on this engine.
    public var lastError: String {
        guard let cstr = ember_engine_last_error(handle) else { return "" }
        return String(cString: cstr)
    }

    /// Snapshot of diagnostics from the most recent compile or reload call.
    public func diagnostics() -> [EmberDiagnostic] {
        let count = ember_module_diagnostic_count(handle)
        var result: [EmberDiagnostic] = []
        result.reserveCapacity(count)
        for index in 0..<count {
            var diag = ember_diagnostic()
            if ember_module_diagnostic_at(handle, index, &diag) == EMBER_OK {
                let sev = EmberDiagnosticSeverity(rawValue: diag.severity) ?? .error
                let msg = diag.message.map { String(cString: $0) } ?? ""
                result.append(EmberDiagnostic(severity: sev, line: diag.line, column: diag.col, message: msg))
            }
        }
        return result
    }

    /// Registers (or replaces) a native callback taking 0..4 `Int64` arguments.
    public func registerNative(
        name: String,
        argc: Int32,
        permissions: EmberPermissions = .none,
        handler: @escaping EmberNativeHandler
    ) throws {
        guard argc >= 0, argc <= EMBER_C_MAX_ARGS else {
            throw EmberError.invalidArgument("native argc must be in 0...\(EMBER_C_MAX_ARGS)")
        }
        let box = NativeBox(handler: handler)
        let userData = Unmanaged.passUnretained(box).toOpaque()
        let status = name.withCString { cName in
            ember_engine_register_native(handle, cName, argc, permissions.rawValue, emberNativeTrampoline, userData)
        }
        guard status == EMBER_OK else {
            throw statusError(status, message: lastError)
        }
        if let previous = nativeBoxes[name] {
            retiredNativeBoxes.append(previous)
        }
        nativeBoxes[name] = box
    }

    /// Compiles Ember source text into a module bound to this engine.
    public func compile(source: String, name: String? = nil) throws -> EmberModule {
        var rawModule: OpaquePointer?
        var utf8Source = source
        let status: ember_status = utf8Source.withUTF8 { buffer in
            let ptr = buffer.baseAddress.map { UnsafeRawPointer($0).assumingMemoryBound(to: CChar.self) }
            if let name {
                return name.withCString { cName in
                    ember_compile(handle, ptr, buffer.count, cName, &rawModule)
                }
            }
            return ember_compile(handle, ptr, buffer.count, nil, &rawModule)
        }
        guard status == EMBER_OK, let module = rawModule else {
            if status == EMBER_ERR_COMPILE {
                throw EmberError.compileFailed(message: lastError, diagnostics: diagnostics())
            }
            throw statusError(status, message: lastError)
        }
        return EmberModule(engine: self, handle: module)
    }
}

/// Owns an `ember_module*` handle and keeps its parent `EmberEngine` alive.
public final class EmberModule {
    private let engine: EmberEngine
    private let handle: OpaquePointer

    fileprivate init(engine: EmberEngine, handle: OpaquePointer) {
        self.engine = engine
        self.handle = handle
    }

    deinit {
        ember_module_destroy(handle)
    }

    /// Atomically recompiles and swaps this module with `source`.
    public func reload(source: String) throws {
        var utf8Source = source
        let status: ember_status = utf8Source.withUTF8 { buffer in
            let ptr = buffer.baseAddress.map { UnsafeRawPointer($0).assumingMemoryBound(to: CChar.self) }
            return ember_reload(engine.handle, handle, ptr, buffer.count)
        }
        guard status == EMBER_OK else {
            if status == EMBER_ERR_COMPILE {
                throw EmberError.compileFailed(message: engine.lastError, diagnostics: engine.diagnostics())
            }
            throw statusError(status, message: engine.lastError)
        }
    }

    /// Calls a script function taking 0..4 `Int64` arguments and returning `Int64`.
    public func call(_ functionName: String, args: [Int64] = []) throws -> Int64 {
        guard args.count <= Int(EMBER_C_MAX_ARGS) else {
            throw EmberError.invalidArgument("ember_call_i64 supports at most \(EMBER_C_MAX_ARGS) arguments")
        }
        var result: Int64 = 0
        var trap = ember_trap_info()
        let status: ember_status = functionName.withCString { cName in
            if args.isEmpty {
                return ember_call_i64(handle, cName, nil, 0, &result, &trap)
            }
            return args.withUnsafeBufferPointer { buffer in
                ember_call_i64(handle, cName, buffer.baseAddress, Int32(buffer.count), &result, &trap)
            }
        }
        if status == EMBER_ERR_TRAP {
            throw EmberError.trap(makeTrapInfo(trap))
        }
        guard status == EMBER_OK else {
            throw statusError(status, message: engine.lastError)
        }
        return result
    }

    /// Calls a script function and discards its return value.
    public func callVoid(_ functionName: String, args: [Int64] = []) throws {
        _ = try call(functionName, args: args)
    }
}
