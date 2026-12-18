# GDW Mirror 2.0.1 (NDI®)

Comparte la pantalla entre macOS (Apple Silicon) y Windows por la red local, en un solo sentido, con **NDI®** como transporte y un shell ligero **Tauri** en lugar de Electron.

## Novedades de 2.0.1

- **Windows — visor a la par de macOS**: la ventana se redimensiona automáticamente al cambiar la orientación o proporción del vídeo, mantiene el centro y se ajusta al área de trabajo. **Max/Restaurar** conserva la proporción del vídeo (sin franjas negras); el ajuste se difiere mientras se arrastra, redimensiona, minimiza o se está en pantalla completa y se aplica al salir.
- **Windows — sin línea negra**: el viewport D3D11 usa coordenadas flotantes y absorbe diferencias de hasta 1.5 px por redondeo; el tamaño de ventana se calcula con el borde real medido.
- **Windows — HUD adaptativo**: mide el texto real de los botones y oculta los secundarios cuando falta espacio, en el mismo orden que macOS (prioriza **Min**, **Max/Restaurar** y **Cerrar**), ignorando clics en botones ocultos.
- **macOS — icono nítido en el Dock**: el visor carga directamente `icon.icns` de alta resolución para evitar el icono pixelado en el Dock y `Cmd+Tab`.
- **Paquete APPX de Microsoft Store**: versión `2.0.1.0`.

## Novedades principales de 2.0.0

- **Transporte NDI®**: reemplaza WebRTC (v1). Descubrimiento automático de fuentes remotas, sin IP/puerto ni código de emparejamiento. La librería runtime de NDI va **incluida en la app**: no hace falta instalar NDI Runtime ni NDI Tools.
- **Helpers nativos por plataforma**:
  - macOS: Swift + ScreenCaptureKit + NDI C API, captura a resolución nativa HiDPI; solo Apple Silicon (arm64).
  - Windows: C++ + DXGI Desktop Duplication + D3D11 + NDI C API, con escalado y conversión de color acelerados por GPU.
- **Shell Tauri ligero** (Rust + WKWebView/WebView2) en macOS y Windows. En macOS la app instalada pesa ~39 MB (antes ~300 MB con Electron) y el DMG ~8.4 MB (antes ~126 MB).
- **Visor nativo sin bordes y redimensionable** conservando la relación de aspecto. HUD autoocultable al mover el mouse con resolución, FPS, audio y **tipo/velocidad de enlace** (`Wi‑Fi · 1201 Mbps` o `Ethernet · 2500 Mbps`).
- **Controles del visor**: Min, Max/Restaurar, Siempre visible, Pantalla completa, Silenciar/Activar audio y Cerrar. Atajos `Esc` (salir de pantalla completa / cerrar), `F` (pantalla completa), `T` (siempre visible), `M` (silenciar), `Cmd+M` (minimizar en macOS). En pantalla completa se muestra brevemente el aviso de salir con `Esc`.
- **Audio del sistema opcional** viajando en la misma fuente NDI (ScreenCaptureKit en macOS, WASAPI loopback en Windows), con reproducción y silencio en el visor.
- **Reconexión automática**: al cambiar pantalla, resolución, FPS o audio del emisor, el visor muestra “Reconectando…” y se reconecta. Si la fuente desaparece más de 5 s, deja de intentar y muestra “La conexión con la transmisión ya no existe” con el logo.
- **Resoluciones y FPS**: Nativa (p. ej. 3024×1964 en Retina), Renderizada 1x, Media, 1080p; 30/60/90 fps (por defecto 60).
- **Solo fuentes NDI remotas activas**: las fuentes locales se ocultan para evitar duplicados.
- **Prioridad Ethernet en macOS**: fija los adaptadores Ethernet activos en `~/ndi-config.v1.json` y restaura la configuración previa cuando no hay Ethernet.
- **Menú renovado**: cabecera con versión (`NDI® · v2.0.1`), selector de pantalla/resolución/FPS/audio, fuentes remotas con botón **Ver**, iconos de Acerca de (resumen, Tecnología NDI®, enlaces incluido gdw.mx y donaciones), Herramientas (copiar diagnóstico, abrir carpeta de diagnóstico, buscar actualizaciones, abrir permisos de grabación de pantalla) y corazón de donaciones. En macOS incluye botón **Salir de GDW Mirror**; la app es solo de barra de menú (no aparece en el Dock).
- **Búsqueda de actualizaciones en GitHub**: consulta la última release cada 72 h con caché, valida la URL del release, muestra aviso de nueva versión y diálogo de “Buscar actualizaciones…” con “Ver release”, “Estás al día” o error.
- **Diagnóstico**: logs JSONL en `~/Library/Application Support/GDW Mirror/diagnostics` (macOS) / `%APPDATA%\GDW Mirror\diagnostics` (Windows) con emisor, visor, red y actualizaciones; botones para copiar o abrir la carpeta.

## Requisitos y red

- **macOS 14+ Apple Silicon (arm64)**. No hay build para Intel Mac en esta versión.
- **Windows 10/11 x64**.
- Red local recomendada: **Ethernet ≥1 Gbps o Wi‑Fi 6** (~1200 Mbps). Un enlace de 100 Mbps limita seriamente 1080p/60 y 4K; el HUD del visor muestra tipo y velocidad de enlace para diagnosticarlo.
- En macOS, el primer uso de compartición requiere permiso de **Grabación de pantalla**; puedes abrirlo desde Herramientas.

## Descargas

También puedes instalar **[GDW Mirror desde Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS)** en Windows: es la versión firmada y actualizada automáticamente por Microsoft.

| Archivo | Plataforma |
| --- | --- |
| `GDW-Mirror-2.0.1-arm64.dmg` / `.zip` | macOS Apple Silicon (arm64) |
| [GDW Mirror en Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS) | Windows 10/11 x64 (versión de Store) |
| `GDW-Mirror-2.0.1-x64-setup.exe` | Windows x64 (instalador NSIS) |
| `GDW-Mirror-2.0.1-x64-tauri-portable.zip` | Windows x64 (portable, incluye `resources/`) |

## Firma y seguridad

- **macOS**: la app se firma con Developer ID Application y se notariza con Apple; el DMG incluye el acceso directo **Aplicaciones** y el ticket de notarización sellado.
- **Windows**: la versión de Microsoft Store está firmada y actualizada por Microsoft; el instalador NSIS/portable de GitHub se genera con Tauri y, si no se firma con un certificado de código, SmartScreen puede mostrar un aviso. Permite la aplicación/helper en redes privadas.
- **NDI**: tráfico directo en la red local, sin nube ni cuentas. No hay autenticación/PIN: úsalo solo en redes de confianza. El audio es opcional (desactivado por defecto).
- La versión 1 (Electron + WebRTC) se conserva en `_old/` como referencia histórica; Electron queda como respaldo legado para Windows.

## Notas para usuarios de la versión 1

- Se abandonó WebRTC como transporte principal y también el soporte para Macs Intel en esta versión.
- La versión 1 tenía perfiles con topes de bitrate y código de conexión/PIN; NDI High Bandwidth no permite fijar bitrate y no usa código de emparejamiento. A cambio da más nitidez, descubrimiento automático, visor nativo y menor peso.
- Para 4K/60 o si el equipo Windows es modesto, se recomienda 1080p/60 o resolución nativa/30 fps.

---

## English

**GDW Mirror 2.0.1** mirrors screens between macOS (Apple Silicon) and Windows over the local network using **NDI®** transport and a lightweight **Tauri** shell instead of Electron.

### What's new in 2.0.1

- **Windows — viewer parity with macOS**: the window automatically resizes when the video orientation or aspect ratio changes, keeps its center and fits the monitor work area. **Max/Restore** preserves the video aspect ratio (no black bars); resizing is deferred while dragging, resizing, minimized or fullscreen and applied afterward.
- **Windows — no subtle black line**: the D3D11 viewport uses floating-point coordinates and absorbs rounding gaps up to 1.5 px; window sizing uses the measured real window border.
- **Windows — adaptive HUD**: measures actual button text widths and hides secondary buttons when space is tight, in the same priority order as macOS (keeps **Min**, **Max/Restore** and **Close**), ignoring clicks on hidden buttons.
- **macOS — crisp Dock icon**: the viewer loads high-resolution `icon.icns` directly to avoid a pixelated Dock / `Cmd+Tab` icon.
- **Microsoft Store APPX package**: version `2.0.1.0`.

### Highlights since 2.0.0

- **NDI® transport** replaces WebRTC: automatic remote source discovery, no IP/port or pairing code; the NDI runtime library is bundled — no separate NDI Runtime or NDI Tools installation.
- **Native helpers**: macOS Swift + ScreenCaptureKit + NDI (HiDPI native capture, arm64 only); Windows C++ + DXGI/D3D11 + NDI with GPU-accelerated scaling and color conversion.
- **Tauri shell** on macOS and Windows. On macOS the installed app is ~39 MB (down from ~300 MB) and the DMG ~8.4 MB (down from ~126 MB).
- **Borderless, resizable native viewer** preserving aspect ratio, with an auto-hiding HUD showing resolution, FPS, audio and **network type/link speed**. Controls: Min, Max/Restore, Always on top, Fullscreen, Mute, Close; shortcuts `Esc`, `F`, `T`, `M`, `Cmd+M` (macOS). Fullscreen briefly shows the Esc hint.
- **Optional system audio** in the same NDI source (ScreenCaptureKit on macOS, WASAPI loopback on Windows), played/mutable in the viewer.
- **Automatic reconnection** after sender setting changes; if the source is gone for over 5 s the viewer stops retrying and shows “The connection to the transmission no longer exists” with the logo.
- **Resolutions/FPS**: Native, Rendered 1x, Half, 1080p; 30/60/90 fps (default 60).
- **Only active remote NDI sources** are listed (local sources hidden).
- **Ethernet priority on macOS** via NDI's allowed adapters config, with previous config restore.
- **Redesigned menu**: header with version, display/resolution/FPS/audio selectors, remote sources with View, About (summary, NDI® Technology, links including gdw.mx and donations), Tools (copy/open diagnostics, check for updates, open screen-recording permissions), donations heart. macOS includes **Quit GDW Mirror** and is menu-bar only (no Dock icon).
- **GitHub release checker**: checks latest release at most every 72 h with cache, validates trusted URLs, shows a new-version banner and “Check for updates…” result with “View release”, “You're up to date” or error.
- **Diagnostics**: JSONL logs in `~/Library/Application Support/GDW Mirror/diagnostics` (macOS) / `%APPDATA%\GDW Mirror\diagnostics` (Windows).

### Requirements

- **macOS 14+ Apple Silicon (arm64)** only; no Intel build in this version.
- **Windows 10/11 x64**.
- Local network: recommended **≥1 Gbps Ethernet or Wi‑Fi 6** (~1200 Mbps). A 100 Mbps link throttles 1080p/60 and 4K; the viewer HUD shows link type/speed to diagnose it.
- macOS requires **Screen Recording** permission for sharing; the Tools menu has a shortcut to the permission pane.

### Downloads

You can also install **[GDW Mirror from Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS)** on Windows: the version signed and automatically updated by Microsoft.

| File | Platform |
| --- | --- |
| `GDW-Mirror-2.0.1-arm64.dmg` / `.zip` | macOS Apple Silicon (arm64) |
| [GDW Mirror on Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS) | Windows 10/11 x64 (Store build) |
| `GDW-Mirror-2.0.1-x64-setup.exe` | Windows x64 (NSIS installer) |
| `GDW-Mirror-2.0.1-x64-tauri-portable.zip` | Windows x64 (portable, includes `resources/`) |

### Signing and security

- **macOS**: signed with Developer ID Application and notarized by Apple; the DMG includes the **Applications** shortcut and a stapled notarization ticket.
- **Windows**: the Microsoft Store build is signed and updated by Microsoft; the GitHub NSIS installer/portable is built with Tauri and, without a code-signing certificate, SmartScreen may warn. Allow the app/helper on private networks.
- **NDI**: direct local-network traffic, no cloud or accounts. No authentication/PIN — use only on trusted LANs. Audio is optional (off by default).
- Version 1 (Electron + WebRTC) is kept in `_old/` for reference; Electron remains a legacy fallback for Windows.

### Notes for version 1 users

- WebRTC is no longer the main transport and Intel Mac support is dropped in this version.
- Version 1 had bitrate-capped profiles and a connection code/PIN; NDI High Bandwidth does not expose bitrate control and has no pairing code. In exchange it offers sharper image quality, automatic discovery, a native viewer and a much smaller footprint.
- For 4K/60 or modest Windows hardware, prefer 1080p/60 or native/30 fps.
