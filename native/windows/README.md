# Helper NDI para Windows (x64)

Compila `native/bin/windows/gdw-ndi-helper.exe` y copia `Processing.NDI.Lib.x64.dll` junto a él. La app resultante no requiere NDI Runtime instalado aparte en la máquina.

## Requisitos de compilación

1. Visual Studio 2022 con workload **Desktop development with C++**.
2. CMake 3.20+.
3. NDI SDK for Windows (https://ndi.video/), por defecto en:
   `C:\Program Files\NewTek\NDI SDK for Windows`

## Compilar

```powershell
cd native/windows
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Resultado en `native/bin/windows/`:

- `gdw-ndi-helper.exe`
- `Processing.NDI.Lib.x64.dll`

## Comandos

```text
gdw-ndi-helper.exe displays
gdw-ndi-helper.exe discover
gdw-ndi-helper.exe send --display-id <id> [--fps 30]
gdw-ndi-helper.exe view --name <name> --url <url>
```

`send` usa DXGI Desktop Duplication y envía vídeo BGRA a NDI®.
`view` abre una ventana Win32 y muestra la fuente NDI recibida (Esc para cerrar).
