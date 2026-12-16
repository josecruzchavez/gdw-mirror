// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "gdw-ndi-helper",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "gdw-ndi-helper", targets: ["gdw-ndi-helper"]),
    ],
    targets: [
        .target(
            name: "CNDI",
            publicHeadersPath: "include",
            cSettings: [
                .headerSearchPath("include")
            ],
            linkerSettings: [
                .unsafeFlags([
                    "-L/Library/NDI SDK for Apple/lib/macOS",
                    "-lndi",
                    "-Xlinker", "-rpath", "-Xlinker", "@executable_path",
                    "-Xlinker", "-rpath", "-Xlinker", "/Library/NDI SDK for Apple/lib/macOS",
                ])
            ]
        ),
        .executableTarget(
            name: "gdw-ndi-helper",
            dependencies: ["CNDI"],
            swiftSettings: [.swiftLanguageMode(.v5)]
        ),
    ]
)
