// swift-tools-version: 5.9
// Package.swift - Swift Package manifest over the Ember C ABI (GA-IOS-07 / GA-EMBED-02).
//
// Prerequisites:
//   Build the interpreter-only (EMBER_NO_JIT) XCFramework on macOS with Xcode:
//     ./tools/build_xcframework.sh
//   By default the script writes ./ember.xcframework into this package directory
//   (bindings/swift/ember.xcframework). For remote/CI distribution, replace the
//   local `path:` below with `url:` and `checksum:` from
//   `swift package compute-checksum ember.xcframework.zip`.

import PackageDescription

let package = Package(
    name: "Ember",
    platforms: [
        .iOS(.v14),
    ],
    products: [
        .library(
            name: "CEmber",
            targets: ["CEmber"]
        ),
        .library(
            name: "Ember",
            targets: ["Ember"]
        ),
    ],
    targets: [
        .binaryTarget(
            name: "CEmber",
            path: "ember.xcframework"
        ),
        .target(
            name: "Ember",
            dependencies: ["CEmber"],
            path: "Sources/Ember",
            linkerSettings: [
                .linkedLibrary("c++"),
            ]
        ),
        .executableTarget(
            name: "EmberSample",
            dependencies: ["CEmber", "Ember"],
            path: "Examples/SwiftSample",
            linkerSettings: [
                .linkedLibrary("c++"),
            ]
        ),
    ]
)
