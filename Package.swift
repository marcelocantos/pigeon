// swift-tools-version: 5.9

import Foundation
import PackageDescription

// Product: library "Pigeon" (import Pigeon). Consumable as:
//   - SPM path dependency (local sibling / XcodeGen path:)
//   - SPM git dependency (url: github.com/marcelocantos/pigeon, from: tag)
//   - Go module github.com/marcelocantos/pigeon (separate from this manifest)
// See README.md § "Consuming pigeon from another app".
//
// Header / linker settings for the vendored C stack. CPigeon's amalgamated
// source (dist/pigeon.c) is built with -DPIGEON_CRYPTO_LIBSODIUM and pulls
// AEAD primitives from libsodium; the ngtcp2 transport build unit
// (Sources/CPigeon/cpigeon_ngtcp2.c, added in 🎯T37) compiles
// c/src/ngtcp2_transport.c + c/src/listener_ngtcp2.c against the vendored
// ngtcp2 + OpenSSL headers. All four static libraries (libsodium,
// libngtcp2, libngtcp2_crypto_ossl, libssl, libcrypto) live under
// c/vendor/build/lib/.
//
// The vendored static libs are in-tree at a stable path, so we hard-code
// them rather than asking SwiftPM to discover them dynamically. Callers
// must run `make build-vendor-deps` (or at minimum
// `bash c/vendor/build.sh libsodium openssl ngtcp2`) before `swift build`.
//
// Linker paths use absolute paths derived from this Package.swift location.
// Relative "c/vendor/..." flags resolve against the *consumer* CWD when an
// app depends on this package (Xcode link of the app dylib) — that broke
// orthograph/jevons-style path consumers. Absolute paths keep the libs
// found regardless of who links.
//
// unsafeFlags are still required for arbitrary .a paths. App targets
// (Xcode) may depend on this package; pure SPM library dependents may not.
//
// Products:
//   * PigeonCore — pure Swift, no cryptography: value types that hold
//     opaque bytes the C core produced (PairingRecord, PairingArtifact,
//     StoredIdentity), credential stores, generated machines and wire
//     helpers, and the unencrypted legacy PigeonConn relay pipe (backend
//     side: register and listen). Links on
//     iOS device without host-only static libs.
//   * Pigeon — full stack (PigeonCore + CPigeon + ngtcp2): identities,
//     pairing, sessions and listeners. Every handshake and AEAD runs in
//     the C core (🎯T73.7). macOS links the host vendor .a files above;
//     iOS (device and simulator, 🎯T76) links the XCFrameworks below.
//
// iOS: `make build-vendor-deps-ios` (bash c/vendor/build-ios.sh) builds
// the same five libraries for iphoneos and iphonesimulator (arm64) and
// packages each as c/vendor/build-ios/xcframeworks/<lib>.xcframework,
// one slice per SDK, so Xcode links the device or the simulator archive
// as the destination requires (one fat .a cannot hold both: they are the
// same architecture). CPigeon depends on them only on iOS, and they are
// declared only once they exist, so a checkout that never built for iOS
// (CI, macOS-only consumers, `swift test`) resolves the package exactly
// as before. A binaryTarget path is package-relative, so the
// consumer-CWD problem above does not arise. Headers for iOS come from
// c/vendor/build-ios/include (build-ios.sh checks they are identical for
// both SDKs).
let packageRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .path
let vendorLibDir = packageRoot + "/c/vendor/build/lib"

let iosVendorLibs = [
    "libngtcp2_crypto_ossl", "libngtcp2", "libssl", "libcrypto", "libsodium",
]
let iosXCFrameworkDir = "c/vendor/build-ios/xcframeworks"
let haveIOSVendor = iosVendorLibs.allSatisfy {
    FileManager.default.fileExists(atPath: "\(packageRoot)/\(iosXCFrameworkDir)/\($0).xcframework")
}
let iosVendorTargets: [Target] = haveIOSVendor
    ? iosVendorLibs.map { .binaryTarget(name: $0, path: "\(iosXCFrameworkDir)/\($0).xcframework") }
    : []
let iosVendorDependencies: [Target.Dependency] = haveIOSVendor
    ? iosVendorLibs.map { .target(name: $0, condition: .when(platforms: [.iOS])) }
    : []

let cpigeonCSettings: [CSetting] = [
    .define("PIGEON_CRYPTO_LIBSODIUM"),
    .headerSearchPath("../../dist"),
    .headerSearchPath("../../c/vendor/build/include", .when(platforms: [.macOS, .linux])),
    .headerSearchPath("../../c/vendor/build-ios/include", .when(platforms: [.iOS])),
    .headerSearchPath("../../c/include"),
]

let cpigeonLinkerSettings: [LinkerSetting] = [
    .unsafeFlags([
        vendorLibDir + "/libngtcp2_crypto_ossl.a",
        vendorLibDir + "/libngtcp2.a",
        vendorLibDir + "/libssl.a",
        vendorLibDir + "/libcrypto.a",
        vendorLibDir + "/libsodium.a",
    ], .when(platforms: [.macOS, .linux])),
    // 🎯T72.2: the transport verifies the relay's certificate with the
    // Security framework (c/src/tls_trust_apple.c).
    .linkedFramework("Security"),
    .linkedFramework("CoreFoundation"),
]

let package = Package(
    name: "Pigeon",
    platforms: [.iOS(.v16), .macOS(.v13)],
    products: [
        .library(name: "Pigeon", targets: ["Pigeon"]),
        .library(name: "PigeonCore", targets: ["PigeonCore"]),
    ],
    targets: [
        .target(
            name: "CPigeon",
            dependencies: iosVendorDependencies,
            path: "Sources/CPigeon",
            publicHeadersPath: "include",
            cSettings: cpigeonCSettings,
            linkerSettings: cpigeonLinkerSettings
        ),
        // Pure Swift: opaque record/artifact types, credential stores,
        // machines, wire helpers — no CPigeon and no cryptography.
        .target(
            name: "PigeonCore",
            path: "Sources/PigeonCore"
        ),
        // Full stack: transport + session over CPigeon; re-exports Core.
        .target(
            name: "Pigeon",
            dependencies: ["CPigeon", "PigeonCore"],
            path: "Sources/Pigeon"
        ),
        .testTarget(name: "PigeonTests", dependencies: ["Pigeon", "PigeonCore", "CPigeon"]),
        .testTarget(name: "PigeonRelayE2ETests", dependencies: ["Pigeon"]),
        .executableTarget(
            name: "pigeon-e2e-swift",
            dependencies: ["Pigeon"],
            path: "e2e/swift"
        ),
        .executableTarget(
            name: "pairing-peer-swift",
            dependencies: ["Pigeon"],
            path: "e2e/pairing-peer-swift"
        ),
        .executableTarget(
            name: "journey-client-swift",
            dependencies: ["Pigeon"],
            path: "e2e/journey-swift"
        ),
        // 🎯T97.4: the Swift SDK in the tamper harness (c/test/csdke2e).
        .executableTarget(
            name: "tamper-client-swift",
            dependencies: ["Pigeon", "CPigeon"],
            path: "e2e/tamper-swift"
        ),
    ] + iosVendorTargets
)
