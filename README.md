# GDW Mirror v3 (NDI®)

Espejo de pantalla entre macOS y Windows por red local usando **NDI®** como transporte (reemplaza WebRTC). Una app de doble rol: cualquiera de los dos equipos comparte su pantalla y el otro la recibe en un visor nativo.

La app empaqueta la librería NDI dentro de sí misma: **el usuario final no necesita instalar NDI Runtime ni NDI Tools**.

## Arquitectura

- **macOS y Windows**: shell Tauri (Rust + WKWebView/WebView2) en `tauri-shell/`, con bandeja, menú, descubrimiento de fuentes y diagnóstico. macOS se compila con `./build-mac.sh` y Windows con `./build-windows.ps1`.
- **Electron** (`src/ndi-main.js`): se conserva como respaldo legado; la aplicación principal de macOS y Windows ya usa Tauri.
- **Helper nativo por plataforma** captura y envía/recibe/muestra sin pasar por Chromium:
  - macOS: `native/macos` (Swift + ScreenCaptureKit + NDI C API). Binario en `native/bin/macos/gdw-ndi-helper` con `libndi.dylib`.
  - Windows: `native/windows` (C++ + D3D11/DXGI Desktop Duplication + Win32 + NDI C API, con escalado, conversión de color y visor acelerados por GPU). Binario en `native/bin/windows/gdw-ndi-helper.exe` con `Processing.NDI.Lib.x64.dll`.
- **Transporte**: NDI (mDNS + TCP/UDP). Ancho de banda completo ~100–150 Mbps a 1080p30; se recomienda Gigabit o Wi‑Fi 6.

## Compilar helpers

macOS:

```sh
cd native/macos && ./build.sh
```

Windows (requiere Visual Studio 2022 + NDI SDK for Windows; ver `native/windows/README.md`):

```powershell
cd native/windows
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## Ejecutar

```sh
npm start
```

Desde la barra de menú / bandeja:

- **Compartir pantalla**: publica la pantalla como fuente NDI `EQUIPO (GDW Mirror)`.
- **Fuentes NDI en la red**: lista fuentes detectadas; **Ver** abre el visor nativo sin bordes (arrastrar para mover; `Esc` cierra, `F` pantalla completa, `T` siempre visible, `M` silenciar).
- **Incluir audio del sistema**: opcional (desactivado por defecto), viaja dentro de la misma fuente NDI.

## Empaquetado

En Windows, `./build-windows.ps1` (o `npm run build:win`) compila el helper NDI, lo copia a `tauri-shell/src-tauri/resources/native/windows` y genera el instalador Tauri NSIS en `dist/dual/GDW-Mirror-<versión>-x64-setup.exe`, además de una carpeta y un zip portable. Requiere Rust/cargo, Visual Studio 2022 con C++/CMake, Node.js y NDI SDK.

Como respaldo legado, `electron-builder` incluye `native/bin` como recurso (`extraResources` → `resources/native`) y puede compilarse con `npm run dist:win`.

## Licencia y atribución NDI

NDI® is a registered trademark of Vizrt NDI AB. Uso del SDK conforme a su licencia (royalty-free): la app incluye un enlace a https://ndi.video/ junto a las funciones NDI y no distribuye las NDI Tools.
