# GDW Mirror v3 (NDI®)

Screen mirroring between macOS and Windows over a local network using **NDI®** as the transport (replaces WebRTC). A dual-role app: either computer shares its screen and the other receives it in a native viewer.

The app bundles the NDI library inside itself: **end users do not need to install NDI Runtime or NDI Tools**.

## Architecture

- **Electron** (`src/ndi-main.js`) handles the tray/menu UI and source discovery.
- **Native helper per platform** performs capture and NDI send/receive/view without Chromium:
  - macOS: `native/macos` (Swift + ScreenCaptureKit + NDI C API). `native/bin/macos/gdw-ndi-helper` + `libndi.dylib`.
  - Windows: `native/windows` (C++ + DXGI Desktop Duplication + Win32 + NDI C API). `native/bin/windows/gdw-ndi-helper.exe` + `Processing.NDI.Lib.x64.dll`.
- **Transport**: NDI over the LAN. Full-bandwidth NDI uses ~100–150 Mbps at 1080p30; Gigabit or Wi‑Fi 6 recommended.

## Build helpers

macOS:

```sh
cd native/macos && ./build.sh
```

Windows (Visual Studio 2022 + NDI SDK for Windows required; see `native/windows/README.md`):

```powershell
cd native/windows
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## Run

```sh
npm start
```

From the menu bar / tray:

- **Share screen**: publishes this screen as the NDI source `HOST (GDW Mirror)`.
- **NDI sources on the network**: lists discovered sources; **View** opens the borderless native viewer (drag to move; `Esc` closes, `F` fullscreen, `T` always on top, `M` mute).
- **Include system audio**: optional (off by default), sent inside the same NDI source.

## Packaging

`electron-builder` ships `native/bin` as a resource (`extraResources` → `resources/native`). Build the platform helper with its NDI library alongside the executable first.

## License and NDI attribution

NDI® is a registered trademark of Vizrt NDI AB. SDK usage follows its royalty-free license: the app links to https://ndi.video/ near NDI features and does not distribute NDI Tools.
