// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "GDWMirrorApp",
    platforms: [.macOS(.v14)],
    products: [.executable(name: "GDW-Mirror", targets: ["GDWMirrorApp"])],
    targets: [
        .executableTarget(
            name: "GDWMirrorApp",
            path: "Sources/GDWMirrorApp",
            swiftSettings: [.swiftLanguageMode(.v5)]
        )
    ]
)
