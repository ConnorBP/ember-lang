# Ember Swift Package & iOS XCFramework (`GA-IOS-07`)

This directory packages the stable C ABI (`include/ember/ember.h`, `GA-EMBED-02`)
as an interpreter-only (`EMBER_NO_JIT=ON`, `EMBER_TARGET_IOS=ON`) Apple
XCFramework and Swift Package.

## Layout

```
bindings/swift/
├── Package.swift                 # SwiftPM manifest exposing CEmber, Ember, and EmberSample
├── Sources/Ember/Ember.swift     # Thin idiomatic Swift wrapper over CEmber
├── Examples/SwiftSample/
│   └── main.swift                # Minimal CEmber interpreter sample
└── README.md
```

Placing the manifest under `bindings/swift/` keeps the repository root clean
around the canonical CMake build (`CMakeLists.txt`).

## Building `ember.xcframework` (macOS + Xcode)

The XCFramework contains static archives built without executable memory, W^X
APIs, or JIT thunks:

- `iphoneos`: `arm64`
- `iphonesimulator`: `arm64` + `x86_64` (universal via `lipo`)

Each slice statically merges `ember_ed25519`, `ember`, `ember_frontend`, and
`ember_c_api`, stages `ember/ember.h`, an umbrella `ember.h`, and
`module.modulemap` (module `CEmber`, linking `c++`), and runs a no-JIT symbol
audit before packaging.

On a macOS host with Xcode and CMake installed:

```bash
./tools/build_xcframework.sh
```

By default the output is written to `bindings/swift/ember.xcframework`
(gitignored), matching the local `.binaryTarget(name: "CEmber", path: "ember.xcframework")`
in `Package.swift`.

Useful flags:

```bash
./tools/build_xcframework.sh \
  --out bindings/swift/ember.xcframework \
  --build-dir build/ios-xcframework \
  --ios-min 14.0 \
  --build-type Release \
  --clean
```

### Remote binary distribution

For release archives, zip the built XCFramework and compute its SwiftPM checksum:

```bash
ditto -c -k --sequesterRsrc --keepParent \
  bindings/swift/ember.xcframework \
  ember.xcframework.zip
swift package compute-checksum ember.xcframework.zip
```

Then replace the local `path:` in `Package.swift` with `url:` and `checksum:`.

## Using from Swift / Xcode

1. Add `bindings/swift` as a local Swift Package dependency in Xcode (or add
   the package URL once published).
2. Link the `Ember` product (preferred; automatically adds `-lc++`) or `CEmber`
   (direct C ABI import; add `-lc++` in your target's Other Linker Flags).

### Direct C ABI (`CEmber`)

See [`Examples/SwiftSample/main.swift`](Examples/SwiftSample/main.swift), which
demonstrates:

- Creating an interpreter engine with `ember_engine_create` and `EMBER_BACKEND_INTERP`
- Registering a permission-gated native callback (`EMBER_PERM_CONSOLE`)
- Printing compile diagnostics when a script lacks the required permission
- Compiling and running a script that calls the host callback
- Reporting structured `ember_trap_info` on a runtime divide-by-zero trap

Build the sample for the iOS Simulator on macOS with Xcode:

```bash
cd bindings/swift
xcodebuild -scheme EmberSample \
  -destination 'generic/platform=iOS Simulator' \
  build
```

### Swift Wrapper (`Ember`)

```swift
import Ember

let engine = try EmberEngine(config: EmberEngineConfig(
    backend: .interp,
    permissions: [.console],
    stepBudget: 10_000
))
try engine.registerNative(name: "host_add", argc: 2, permissions: .console) { args in
    args[0] + args[1]
}
let module = try engine.compile(source: "fn run(a: i64, b: i64) -> i64 { return host_add(a, b); }")
let value = try module.call("run", args: [20, 22]) // 42
```

## Notes

- All iOS builds force `EMBER_NO_JIT=ON`; requesting `EMBER_BACKEND_JIT` returns
  `EMBER_ERR_UNSUPPORTED`.
- `tools/build_xcframework.sh` runs the strict no-JIT symbol check on
  `libember_ed25519.a`, `libember.a`, and `libember_c_api.a`. On the merged
  archive (which includes `libember_frontend.a`), it still forbids all W^X,
  icache, Windows exec-alloc, and JIT-thunk symbols, while noting that
  `src/list_store.cpp`'s RW-only `GuardAlloc` test allocator references
  `mmap`/`mprotect`/`munmap` without `PROT_EXEC` (and is dead-stripped by the
  linker for normal C ABI consumers).
- Because `libember` is a static C++17 archive, any consumer linking `CEmber`
  directly (without the `Ember` target) must link `libc++` (`-lc++`).
- Building the `.xcframework` and compiling/running the Swift package require a
  macOS runner with Xcode and cannot be executed on Linux.
