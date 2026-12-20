# GDW Mirror 2.0 (NDI®)

![GDW Mirror](assets/project-cover.png)

**GDW Mirror is cross-platform:** receive and share screen and audio over NDI on your local network between **Mac, Windows, iPad, and iPhone**. **Android coming soon.**

**Mirror a Mac screen on Windows (or a Windows screen on a Mac) over your local network, one direction at a time, at native resolution, with no installed services or drivers.** Version 2.0 switches the transport to **NDI®** instead of WebRTC and uses a lightweight **Tauri** shell instead of Electron.

> **Mirror, not remote control:** only the screen image (and optional system audio) travels; neither computer controls the other's mouse or keyboard.

**[Versión en español](README.md)**

---

## What's new in version 2

- **NDI® transport instead of WebRTC**: capture, discovery, sending and receiving use the NDI SDK. The NDI runtime library is **bundled inside the application**; end users do not install NDI Runtime or NDI Tools.
- **Native helper per platform** (no Chromium pipeline):
  - macOS: Swift + **ScreenCaptureKit** + NDI C API, with native HiDPI capture.
  - Windows: C++ + **DXGI Desktop Duplication** + D3D11 + NDI C API, with GPU-accelerated scaling and color conversion.
- **Lightweight Tauri shell** (Rust + system WKWebView/WebView2) on macOS and Windows. On macOS the installed app is ~39 MB (down from ~300 MB with Electron) and the DMG is ~8.4 MB (down from ~126 MB).
- **Borderless, resizable native viewer** that preserves the video aspect ratio in the window itself (no black bars when opening, resizing, maximizing or when the source orientation changes on macOS and Windows); an auto-hiding HUD shows resolution, FPS, audio and **network interface/link speed** (Wi‑Fi or Ethernet), and hides secondary buttons when space is tight.
- **Icon-based viewer controls**: Minimize, Maximize/Restore, Always on top, Fullscreen, **Reconnect**, Mute/Unmute audio and Close; hovering an icon shows its title. Shortcuts: `Esc` (leave fullscreen / close), `F` (fullscreen), `T` (always on top), `M` (mute), `Cmd+M` (minimize on macOS); on Windows, `R` also reconnects manually.
- **Dock icon (macOS)**: while the viewer is open it appears as **GDW Mirror** in the Dock and in `Cmd+Tab`; clicking it brings the window to the front, even when minimized or behind other windows. If the viewer is already showing a source, that source's **Viendo** button brings the existing window forward without restarting the connection.
- **Optional system audio** carried in the same NDI source (ScreenCaptureKit on macOS, WASAPI loopback on Windows).
- **Automatic and manual reconnection**: if the sender changes settings or restarts, the viewer shows “Reconnecting…” and reconnects; if the transmission ends, it shows “The connection to the transmission no longer exists” with the logo and reconnects automatically if the source comes back. The HUD **Reconnect** button restarts the NDI receiver immediately without closing the viewer.
- **Only active remote NDI sources** are listed (local sources are hidden to avoid confusion).
- **Ethernet priority on macOS**: GDW Mirror writes active Ethernet addresses into NDI's allowed adapters (`~/ndi-config.v1.json`) and restores the previous configuration when Ethernet is not active.
- **Redesigned menu**: host/version header, display/resolution/FPS/audio selectors, remote NDI source list, About (summary, NDI® technology credit, links), Tools (copy diagnostics, open diagnostics folder, check for updates, open screen-recording permissions) and a donations gift icon.
- **Update checker**: queries GitHub Releases at most every 72 h (cached), compares semantic versions, validates trusted release URLs and shows “New version available” with **View release**.
- **Diagnostics**: JSONL logs in `~/Library/Application Support/GDW Mirror/diagnostics` (macOS) / `%APPDATA%\GDW Mirror\diagnostics` (Windows), with buttons to copy or open the folder; `.jsonl` files older than 20 days are deleted automatically about 2 minutes after the app starts.

## NDI advantages over version 1

| | Version 1 (WebRTC) | Version 2 (NDI®) |
| --- | --- | --- |
| Transport | SDP/ICE/HTTP + WebRTC inside Chromium | NDI: automatic discovery and direct LAN stream |
| Image quality | Good, dependent on adaptive codec/bitrate | **NDI High Bandwidth** (4:2:2, intra-frame), sharper fine text |
| Resolution/FPS | Bitrate-capped quality profiles | Native HiDPI, 1x, half or 1080p; 30/60/90 fps; no artificial bitrate cap |
| Viewer | Electron window | **Native borderless viewer**, resizable with aspect lock, HUD with FPS/network info |
| Audio | Optional WebRTC track | Optional audio in the same NDI source, with viewer mute |
| Complexity | Signaling, connection code, pairing | No signaling or pairing: pick the discovered NDI source and click **View** |
| Size (macOS) | ~300 MB installed / ~126 MB DMG | **~39 MB installed / ~8.4 MB DMG** |
| Runtime | Electron/Chromium | Lightweight Tauri shell + native helper |
| Stability/reconnect | WebRTC retries | Automatic reconnection on sender changes and explicit ended state |
| Network | Adaptive, works on slow links | Needs decent LAN (ideally ≥1 Gbps or Wi‑Fi 6); 100 Mbps bottlenecks it |

**When to choose which:** NDI is better for quality, simplicity and footprint on a modern LAN. Version 1 (WebRTC) was more tolerant of low-bandwidth networks or weak Wi‑Fi; its complete source is kept in `_old/` for historical reference.

## Origin of the project

GDW Mirror started from a specific need: **sharing a Mac's screen on a Windows PC** during a conference or class while preserving native resolution and installing no services or drivers. Version 2 keeps that goal but replaces WebRTC with NDI for higher quality, less complexity and a much lighter application.

Browser-based screen sharing degrades image quality and ties the presentation to the computer with the good screen. Gaming streaming suites (Sunshine/Moonlight) optimize for gaming with services and virtual drivers; remote desktop tools (VNC, AnyDesk, TeamViewer) add keyboard/mouse control that is not wanted here. GDW Mirror is scoped to one path — **capture → send over NDI → receive and display** — in either direction, one transmission at a time.

## What problem it solves

You are in a video call with a **Mac** holding the good screen/slides and a **Windows PC** with the camera, microphone and Meet/Zoom client. Sharing the Mac screen on Windows (or the reverse) with enough quality to read text is the main use case. The receiver shows the stream in a floating window you can share in the meeting or capture with OBS. There is no remote control: no mouse or keyboard forwarding, no services or drivers.

## Why not Sunshine / Moonlight

| | Sunshine / Moonlight | GDW Mirror |
| --- | --- | --- |
| Installation | Permanent service + virtual drivers | An `.app` or installer/portable |
| Game control | Yes, virtual drivers | No |
| Configuration | Several settings screens | A tray/menu-bar panel |
| Discovery | Manual (IP + PIN) | Automatic via NDI |
| Quality focus | Minimum latency for games | Sharpness and native resolution for presentations |
| Audio | Extra configuration | One toggle: optional system audio |

For gaming use Sunshine/Moonlight; for presenting and sharing screens, use GDW Mirror.

## Features

- **True native resolution** capture (HiDPI/Retina pixels), plus 1x logical, half-scale or 1080p output.
- **Selectable FPS**: 30, 60 or 90 (default 60).
- **Optional system audio** inside the same NDI source (off by default; the choice persists across restarts).
- **macOS capture options**: exclude the menu bar, exclude the cursor, show mouse clicks and show window shadows, in a compact two-column grid inside a collapsible section; they all start unchecked by default, are only shown on macOS and are saved in `~/Library/Application Support/GDW Mirror/sender-options.json` so they persist across app restarts.
- **Optional UYVY on macOS**: GPU BGRA→UYVY 4:2:2 conversion with Metal and asynchronous sending; off by default and **without an alpha channel**, using less data and reducing network load.
- **Automatic remote NDI source discovery**; local sources are hidden.
- **Borderless native viewer**, resizable while preserving aspect, with an auto-hiding HUD and icon controls with hover titles.
- **Viewer donation banner (Windows and macOS)**: shown for 8 seconds every fourth preview; the button opens PayPal.
- **Automatic reconnection** and an explicit ended-transmission state, with progressive retries (1 s→15 s) and recovery if the source returns, plus **manual reconnection** from the HUD without closing the viewer.
- **Apple Silicon only on macOS** (arm64); Windows x64.
- **No cloud, no accounts, no drivers, no separate NDI installation.**
- **Menu bar / system tray panel**:
  - Share/Stop this screen and display selector.
  - Sent resolution and FPS.
  - Include system audio.
  - On macOS: **Capture options** (menu bar, cursor, clicks, shadows) and **Enable UYVY** (no alpha channel).
  - Remote NDI sources with **View** button, plus refresh buttons.
  - **About** (summary, NDI® technology credit, links), **Tools** (copy diagnostics, open diagnostics folder, check for updates, open screen-recording permissions) and a **Donations** gift icon.
  - **New version available** banner and, on macOS, a **Quit GDW Mirror** footer button.
  - NDI® credit/attribution.

## Requirements

| | Minimum | Tested on |
| --- | --- | --- |
| macOS | 14 (Sonoma), **Apple Silicon (arm64)** | macOS 27, Apple Silicon |
| Windows | 10/11 x64 | Windows 11 x64 |
| Network | Local LAN; recommended **≥1 Gbps Ethernet or Wi‑Fi 6** | 2.5G Ethernet / Wi‑Fi 6 |
| Capture | Screen Recording permission on macOS | — |

- macOS is **arm64 only**; Intel support was dropped in version 2.
- Both computers must see each other on the local network (no client isolation).
- Installing NDI Runtime or NDI Tools separately is not needed: the library is inside the app.

## Installation

### macOS (Apple Silicon)

1. Download `GDW-Mirror-2.0.2-arm64.dmg` (or the `.zip`) from GitHub Releases.
2. Open the DMG, drag **GDW Mirror.app** onto the **Aplicaciones/Applications** shortcut and eject the volume.
3. The app is menu-bar only: it opens no main window and does not appear in the Dock. Look for its two-window icon in the top bar.
4. The first time you share, macOS asks for **Screen Recording** permission; enable it in *System Settings → Privacy & Security → Screen Recording* and restart the app if requested. You can also open that pane from **Tools → Open screen-recording permissions**.
5. Local builds are ad-hoc signed; if Gatekeeper blocks it, right-click → **Open** or run `xattr -dr com.apple.quarantine "/Applications/GDW Mirror.app"`. Public releases require Developer ID signing and notarization.

To build from source use `./build-mac.sh` (see [Building](#building)).

### Windows (x64)

**Recommended option: Microsoft Store** — install **[GDW Mirror from Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS)**, the version signed and automatically updated by Microsoft. You can also download the NSIS installer or portable ZIP from GitHub Releases.

1. Install GDW Mirror from Microsoft Store or download `GDW-Mirror-2.0.2-x64-setup.exe` (NSIS installer) / the portable ZIP from GitHub Releases; you can also generate them with `npm run build:win`.
2. Run the installer, open the Store app, or extract/open the portable build.
3. The app starts in the system tray. Left-click the icon to open the panel; right-click shows tray options (including quit).
4. If Windows Firewall prompts, allow `gdw-ndi-helper.exe` on private networks.

Windows code signing depends on a distribution certificate; unsigned portable builds may trigger SmartScreen.

## Usage

The same app can share or view, but **only one role at a time** (it cannot share and view simultaneously).

### Sharing

1. Open the panel from the menu bar / tray.
2. Pick the **display**.
3. Pick the **sent resolution**:
   - **Native · full resolution** (e.g. 3024×1964 on a Retina Mac),
   - **Rendered 1x · logical resolution**,
   - **Half scale**,
   - **1080p scale**.
4. Pick **FPS**: 30, 60 or 90.
5. Enable **Include system audio** if you want to send the computer audio; it travels in the same NDI source.
6. On macOS you can adjust the **Capture options** (exclude menu bar, exclude cursor, show clicks and window shadows) and enable **Enable UYVY** for 4:2:2 GPU sending; UYVY **has no alpha channel**.
7. Click **Share screen**. The app publishes the NDI source `HOST (GDW Mirror)` and shows status/active connections.
8. Changing display, resolution, FPS, audio or capture options while sharing restarts the sender with the new settings; remote viewers reconnect automatically.
9. Click **Stop sharing** to end.

### Viewing a remote stream

1. On the receiving computer, open the panel; **NDI sources on the network** lists only active remote sources (this computer's own sources are hidden).
2. Click **View** on the desired source: the **borderless native viewer** opens with video and audio (if the sender sends audio). On macOS the viewer appears in the Dock as **GDW Mirror**; if it is already showing a source, that source's **Viendo** button brings the same window forward without restarting the connection. On the 4th, 8th, 12th… preview, a donation banner appears at the bottom for 8 seconds; its **Support** button opens PayPal externally.
3. Moving the mouse reveals a top HUD with:
   - source name, resolution, FPS, audio state and **network type/link speed** (`Wi‑Fi · 1201 Mbps` or `Ethernet · 2500 Mbps`),
   - icon buttons: **Minimize**, **Maximize/Restore**, **Always on top**, **Fullscreen**, **Reconnect**, **Mute/Unmute audio** and **Close**. Hovering an icon shows its title (for example, “Reconnect to the source”); on Windows the title appears below the HUD.
   The HUD hides automatically after a few seconds.
4. Drag anywhere on the video to move the window; drag edges/corners to resize. On macOS and Windows the window keeps the video's aspect ratio —including on open, maximize and when the source orientation changes— so no black bars appear; **Maximize** fits the largest proportional window inside the visible area. The HUD shows all buttons when they fit and, in narrow windows, hides secondary buttons (**Always on top**, **Fullscreen**) while keeping the main ones (**Minimize**, **Maximize/Restore**, **Reconnect**, **Mute/Unmute audio** and **Close**). On Windows, right-click also opens a context menu with **Reconnect**.
5. Entering fullscreen hides the HUD and briefly shows **“To exit fullscreen, press Esc”**. Fullscreen fills the whole display; if its aspect ratio differs from the video, bars are shown.
6. Shortcuts: `Esc` (exit fullscreen or close), `F` or double-click (fullscreen), `T` (always on top), `M` (mute audio), `Cmd+M` (minimize on macOS); on Windows, `R` also reconnects manually.
7. If the sender changes settings or restarts, the viewer shows **“Reconnecting to the transmission…”** and reconnects when the source returns. If the transmission ends, it shows **“The connection to the transmission no longer exists”** with the logo (blurred last frame on macOS, dark background on Windows), keeps retrying with progressive backoff (1 s→15 s) and reconnects automatically if the source comes back; `Esc` closes. If the picture freezes or you want to force a connection, press **Reconnect** in the HUD: the NDI receiver is closed and reopened immediately without closing the viewer.

### Menu sections

- **Main panel**: Share/Stop, display, resolution, FPS, audio, status/errors, remote NDI sources (with **Ver** or **Viendo** to focus the existing viewer on macOS) and, on macOS, **Quit GDW Mirror**.
- **About** (`i` icon): version 2.0 summary and features, **NDI® Technology** card and **Links** card (project site, more about NDI, author, other projects on gdw.mx, donations).
- **Tools** (tool icon): Copy diagnostics, Check for updates…, Open diagnostics folder, Open screen-recording permissions; shows the update result (“You're up to date”, new version with **View release**, or error).
- **Gift**: opens the **Donations** panel with the option to donate via PayPal; donations are voluntary and do not unlock features.
- **Header**: computer name, `NDI® · v2.0.2 · local network/sharing` and a close-window button.

### Utilities

- Opening the panel refreshes displays and NDI sources automatically; circular-arrow buttons force a refresh.
- The app checks GitHub for updates on launch and when opening the menu (at most every 72 h, cached locally); if a newer version exists it shows **“New version X available — View release ↗”**.
- **OBS**: add an NDI Source selecting `HOST (GDW Mirror)`. The built-in viewer is for quick verification.

## Quality, resolution and bandwidth

- **NDI High Bandwidth** uses the SpeedHQ codec (4:2:2 intra-frame), designed for maximum quality and low latency on a LAN. In the free SDK compression/decompression runs on CPU; viewer rendering is on GPU (D3D11 on Windows, Core Image/AppKit on macOS).
- **UYVY (macOS, optional)**: converts BGRA to UYVY 4:2:2 on the GPU (Metal) and sends asynchronously, reducing conversion work and bandwidth to 2 bytes per pixel. **It has no alpha channel** and uses limited-range BT.709. Off by default (BGRA is sent).
- **Practical bandwidth reference**: 1080p30 ≈ 100 Mbps; 1080p60 ≈ 150–300 Mbps; 1440p/4K at 60 may exceed 300–500 Mbps. NDI does not expose a fixed bitrate control like WebRTC.
- **Recommended network**: Ethernet ≥1 Gbps or a good Wi‑Fi 6 link (~1200 Mbps). A **100 Mbps link severely limits** FPS at 1080p/60 or 4K even when the app works correctly.
- **The viewer HUD shows the active link type and speed** for quick diagnosis; diagnostics log `fps`, `renderMs`, `captureMs`, `sourceFps`, `queue` and `network`.
- **Recommendations**: 1080p/60 for general smoothness; native/1440p at 30 fps for maximum sharpness; 4K at 60 fps only on very capable hardware/network. On a Retina Mac, Native captures real pixels (e.g. 3024×1964), not the logical resolution.
- **Gaming**: NDI targets quality/broadcast rather than competitive gaming; for 1080p/60 gaming use Ethernet or dedicated GPU-encoding tools (Sunshine/Moonlight, Parsec, etc.).
- On Windows with multiple active adapters, prefer Ethernet; on macOS GDW Mirror prioritizes Ethernet automatically.

## Audio

- System audio is **optional** and enabled with the **Include system audio** checkbox in the sender. It travels as NDI audio in the same source (48 kHz stereo PCM; float in NDI).
- **macOS**: captured with ScreenCaptureKit (`capturesAudio`) using the screen-recording permission.
- **Windows**: WASAPI loopback capture of all active playback devices, mixed to 48 kHz stereo, so audio routed to virtual devices is included; new devices are picked up during capture. The audio checkbox is saved in `%APPDATA%\GDW Mirror\sender-options.json` so it persists across app restarts.
- The viewer plays received audio (AVAudioEngine on macOS, WinMM `waveOut` on Windows). Press `M` or the **Mute** button to silence; `Esc` closes the viewer.
- If sender and viewer run on the same machine, disable audio or mute the viewer to avoid feedback.
- Audio adds some sender CPU load; leave it off if you do not need it.

## How they connect

- **Discovery**: NDI uses mDNS on the local network to advertise sources. GDW Mirror advertises `HOST (GDW Mirror)` while sharing and lists only **remote** active sources (local ones are filtered to avoid duplicates such as `macOS AV Output`).
- **Transport**: NDI High Bandwidth stream (TCP/UDP) directly between computers, with no intermediate servers or cloud.
- **No pairing**: there is no IP/port to type or connection code; just select the discovered source and click **View**.
- **Reconnection**: if the sender restarts (display/resolution/FPS/audio change), the viewer reconnects by source name; if the source is gone for more than 5 s, it shows the ended-transmission state and keeps retrying with progressive backoff (1 s→15 s); if the source comes back, it reconnects automatically.
- **Adapters**: on macOS the app writes `ndi.adapters.allowed` in `~/ndi-config.v1.json` with active Ethernet IPs and saves/restores the previous configuration in `~/Library/Application Support/GDW Mirror/ndi-ethernet-priority.json`. This affects any use of the NDI runtime by that user.
- **Firewall**: allow `gdw-ndi-helper` / the app on private networks; NDI needs multicast/mDNS and traffic between computers on the same subnet.

## Troubleshooting

| Symptom | Likely cause / fix |
| --- | --- |
| Image looks soft, low FPS or reconnects | Check the **link**: the HUD should show Ethernet ≥1 Gbps or Wi‑Fi 6 (~1200 Mbps). A bad Ethernet cable or 100 Mbps port throttles NDI High Bandwidth; replace cable/port or use Wi‑Fi 6. |
| No remote sources listed | The Mac/PC sender must be sharing; both computers on the same network without client isolation; firewall allowing the app/helper; try the refresh sources button. |
| Mac cannot capture / permission error | Enable Screen Recording in System Settings → Privacy & Security; use **Tools → Open screen-recording permissions** and restart the app. |
| Viewer says “Reconnecting…” | The sender changed settings or restarted; wait for it to return. If no source for over 5 s it switches to “The connection to the transmission no longer exists”. |
| Viewer freezes or became desynchronized | Press **Reconnect** in the HUD (circular arrow); on Windows you can also use `R` or right-click → **Reconnect**. It restarts the receiver without closing the viewer. |
| Low FPS at 4K or 3024×1964@60 | NDI SpeedHQ on CPU is demanding at high resolution/FPS; lower to **1080p/60** or **Native/30**. Check `captureMs`/`renderMs`/`sourceFps`/`queue` in diagnostics. |
| Two local signals show up | One may be the system's `macOS AV Output`; GDW Mirror filters local sources while sharing. |
| No Quit button on Windows | By design Windows uses the tray (right-click) to quit; on macOS **Quit GDW Mirror** is in the main panel. |
| No audio or echo | Check the sender audio checkbox; mute the viewer with `M`; avoid sender and viewer on the same computer. |
| Gatekeeper says “damaged” on another Mac | Unnotarized local build: right-click → Open or `xattr -dr com.apple.quarantine "/Applications/GDW Mirror.app"`. |
| App not in the Dock | Intentional: it is a menu-bar app. Look for its icon in the top bar. |

**Diagnostics**: use **Tools → Copy diagnostics** or open the logs folder (`~/Library/Application Support/GDW Mirror/diagnostics` on macOS, `%APPDATA%\GDW Mirror\diagnostics` on Windows). Logs include app, discovery, sender, viewer, network (Ethernet priority) and update-check events. At startup, `.jsonl` files older than 20 days are deleted automatically about 2 minutes after launch; configuration files and counters are left untouched.

## Building

The project produces two parts: the **Tauri shell** (UI + menu/tray logic) and the **native NDI helper** per platform. Electron (`src/`) is kept as a legacy fallback for Windows.

### macOS (Apple Silicon)

Requirements: Xcode Command Line Tools/Swift, Node.js/npm, Rust (`cargo`, e.g. `brew install rust`) and the NDI SDK for Apple at `/Library/NDI SDK for Apple`.

```sh
./build-mac.sh        # same as npm run build:mac
```

The script:
1. Builds the Swift helper (`native/macos/build.sh`) and copies `libndi.dylib` next to it.
2. Builds the Tauri app (`tauri-shell`).
3. Copies the helper and NDI library into `GDW Mirror.app/Contents/Resources/resources/native/macos/`.
4. Applies `LSUIElement` (menu-bar app), ad-hoc signs and verifies with `codesign`.
5. Generates `dist/dual/mac-arm64/GDW Mirror.app`, the ZIP and the DMG with an **Applications → /Applications** link (`dist/dual/GDW-Mirror-2.0.2-arm64.dmg`).

### Windows (x64)

Requirements: Node.js, Rust (`cargo`, rustup or https://rustup.rs), Visual Studio 2022 with C++ and CMake, and NDI SDK for Windows (default `C:\Program Files\NewTek\NDI SDK for Windows`; `NDI_SDK_DIR` can override it).

```powershell
./build-windows.ps1   # same as npm run build:win
```

The script compiles `native/windows` with CMake/MSVC, copies `gdw-ndi-helper.exe` and `Processing.NDI.Lib.x64.dll` into Tauri resources, builds the Tauri shell and produces the NSIS installer and portable variants in `dist/dual/`.

### Legacy Electron fallback

Electron code (`src/ndi-main.js`, menus and helper launcher) is kept as a historical fallback for Windows. Old scripts: `npm start`, `npm run dist:win`, `npm run dist:win:store`. The complete version 1 (Electron/WebRTC) lives in `_old/`.

## Project structure

```text
gdw-mirror/
├── tauri-shell/                # Tauri shell (macOS and Windows)
│   ├── ui/                     # HTML/CSS/JS menu and Tauri bridge
│   └── src-tauri/              # Rust backend: helpers, tray, diagnostics, updates
├── native/
│   ├── macos/                  # Swift helper: ScreenCaptureKit capture, NDI, viewer, audio
│   ├── windows/                # C++ helper: DXGI/D3D11, NDI, GPU viewer, WASAPI, WinMM
│   └── bin/                    # Helper build output (git-ignored)
├── build-mac.sh                # Build & package macOS (app + ZIP + DMG)
├── build-windows.ps1           # Build & package Windows (NSIS + portable)
├── src/                        # Legacy Electron shell (Windows fallback)
├── builder/                    # Legacy electron-builder config
├── _old/                       # Full version 1 (Electron + WebRTC)
├── build/                      # Packaging icons and resources
├── package.json                # Version/packaging scripts
└── README.md / README.en.md
```

## Known limitations

- **One transmission at a time**; the UI does not coordinate multiple viewers (other NDI clients can still consume the same source).
- **No remote control** of mouse/keyboard.
- **macOS Apple Silicon only**; Windows x64 only.
- **NDI High Bandwidth needs a good LAN** and does not expose bitrate control from the app; part of the free SDK codec runs on CPU, so 4K/60 may limit modest hardware.
- **No authentication/PIN**: any computer on the local network that discovers the source can view it; do not use on untrusted networks.
- **No audio device selection**: the sender's system audio is sent; there is no microphone nor output-device selector.
- **Signing**: local macOS builds are ad-hoc; public distribution without warnings requires Developer ID + notarization. Windows needs a code-signing certificate to avoid SmartScreen.
- **Intel Mac**: not supported in v2.
- **Linux**: not supported.
- The update checker uses the public GitHub API (unauthenticated, subject to rate limits).
- Manual reconnection restarts the NDI receiver; if a freeze affects the whole viewer UI, the viewer still has to be closed and reopened.

## Security

- All NDI traffic travels directly between computers on the **local network**; no intermediate servers, cloud or accounts.
- There is no app-level encryption or authentication beyond local network isolation; treat it as a trusted LAN video source.
- Audio is optional and only sent when enabled.
- Diagnostics are local and may contain computer/source names, IPs and network status; review before sharing.
- The bundled `libndi` library is redistributed under the NDI SDK license (royalty-free) with the required trademark attributions.

## Distribution and signing

- **macOS**: `build-mac.sh` generates `GDW-Mirror-2.0.2-arm64.dmg` (with the Applications shortcut) and `.zip`. Public releases require **Developer ID Application** signing and Apple notarization/stapling; local builds are ad-hoc for testing.
- **Windows**: `build-windows.ps1` generates the NSIS x64 installer and portable variants; avoiding SmartScreen requires a Windows code-signing certificate.
- The update checker points to `https://github.com/josecruzchavez/gdw-mirror/releases/latest`; publish releases with version tags (`v2.0.x`) and installer/DMG assets.

## Author

**José Cruz Chávez**
- Web: https://josecruzchavez.com
- Developments: https://gdw.mx
- Project: https://mirror.gdw.mx/
- Donations: https://www.paypal.com/paypalme/gestiondigitalweb

## License and NDI attribution

See [LICENSE](LICENSE).

**NDI® is a registered trademark of Vizrt NDI AB.** GDW Mirror uses the NDI SDK under its royalty-free license; the application bundles the NDI runtime library inside its own bundle and does not distribute NDI Tools. More information at [ndi.video](https://ndi.video/).

## Developed with GitHub Copilot

Version 2.0 (NDI® transport, native macOS and Windows helpers, Tauri shell, viewer, audio, reconnection, update checking and documentation) was **refactored and developed with GitHub Copilot assistance**. Version 1 was also built with AI assistance; this project continues to evolve with AI-assisted code and documentation.

## Free and donations

GDW Mirror is distributed **free of charge** and is meant to be used that way, with no payments, subscriptions or locked features. If you find it useful and want to support more development, you can make an optional donation through [PayPal](https://www.paypal.com/paypalme/gestiondigitalweb). Donations are voluntary and do not unlock features.

## Search terms

If you got here searching for any of these, this is the project:

**In English**

`screen mirror` · `screen mirroring` · `mirror screen` · `mirror mac to windows` · `mirror windows to mac` ·
`mac screen to windows` · `windows screen to mac` · `share mac screen on windows` · `share windows screen on mac` ·
`mac to windows screen sharing` · `windows to mac screen sharing` · `mac as second screen windows` · `windows as second screen mac` ·
`display mirroring` · `screen casting lan` · `share mac screen in google meet` · `share mac screen in zoom` ·
`mac screen capture for obs` · `airplay alternative for windows` · `sunshine moonlight alternative for presentations` ·
`low latency screen mirror lan` · `NDI screen mirror` · `NDI mac to windows` · `NDI source for OBS` · `Tauri screen mirror app` ·
`NDI without installing NDI Tools` · `screen mirror without WebRTC`

**In Spanish**

`espejo de pantalla` · `espejo de pantalla mac a windows` · `espejo de pantalla windows a mac` ·
`compartir pantalla de mac en windows` · `compartir pantalla de windows en mac` ·
`ver pantalla de mac en pc` · `ver pantalla de windows en mac` · `mandar pantalla de mac a windows` · `mandar pantalla de windows a mac` ·
`duplicar pantalla mac en windows` · `duplicar pantalla windows en mac` · `compartir pantalla mac en meet` · `compartir pantalla mac en zoom` ·
`pantalla de mac en obs` · `espejo mac sin cables` · `transmitir pantalla mac a pc por red local` ·
`alternativa a airplay para windows` · `NDI` · `NDI screen mirror` · `transmitir pantalla por NDI` · `NDI mac a windows` · `NDI windows a mac` ·
`NDI Source OBS` · `compartir pantalla sin WebRTC` · `Tauri screen mirror` · `app ligera para espejo de pantalla` · `NDI SDK sin instalar NDI`

**Technical**

`macOS ↔ Windows` · `two-way screen mirroring` · `LAN screen mirror` · `NDI High Bandwidth` · `SpeedHQ` · `NDI SDK` ·
`ScreenCaptureKit mirror` · `DXGI Desktop Duplication` · `WASAPI loopback audio` · `NDI audio` · `Tauri` · `Rust` ·
`H.264 screen mirror` · `no drivers screen mirror` · `zero install screen mirror` · `Electron screen mirror app` ·
`NDI runtime bundled` · `NDI adapter selection`

> This project is **not** remote control, remote desktop (RDP/VNC), game streaming
> (Moonlight/Parsec), or AirPlay. It is a **two-way screen mirror** between macOS and Windows,
> designed for presenting and collaboration, now using NDI® transport and a lightweight Tauri shell.
