// swift-tools-version: 5.9

import PackageDescription

// PigeonCore only: this reproduces the worker scheduling and does not link
// the vendored C stack.
let package = Package(
    name: "close-behind-recv",
    platforms: [.macOS(.v13)],
    dependencies: [
        .package(path: "../../../.."),
    ],
    targets: [
        .testTarget(
            name: "CloseBehindRecvTests",
            dependencies: [
                // Path-package identity is the checkout directory name.
                .product(name: "PigeonCore", package: "t3-503f9ac2-610c07dc97442e25"),
            ]
        ),
    ]
)
