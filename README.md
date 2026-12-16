# GDW Mirror v3 (NDI®)

Espejo de pantalla entre macOS y Windows por red local usando **NDI®** como transporte (reemplaza WebRTC). Una app de doble rol: cualquiera de los dos equipos comparte su pantalla y el otro la recibe en un visor nativo.

La app empaqueta la librería NDI dentro de sí misma: **el usuario final no necesita instalar NDI Runtime ni NDI Tools**.

## Arquitectura

- **macOS**: shell Tauri (Rust + WKWebView del sistema) en `tauri-shell/` + helper Swift (`native/macos`); ya no usa Electron/Chromium en Mac. Se compila con `./build-mac.sh`.

- **Electron** (`src/ndi-main.js`) gestiona la bandeja/menú y el descubrimiento de fuentes.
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

`electron-builder` incluye `native/bin` como recurso (`extraResources` → `resources/native`). Hay que compilar antes el helper de la plataforma destino con su librería NDI junto al ejecutable.

## Licencia y atribución NDI

NDI® is a registered trademark of Vizrt NDI AB. Uso del SDK conforme a su licencia (royalty-free): la app incluye un enlace a https://ndi.video/ junto a las funciones NDI y no distribuye las NDI Tools.
