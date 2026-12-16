# Compila el helper NDI de Windows y empaqueta el .exe portable de GDW Mirror v3.
# Requisitos: Node.js, Visual Studio 2022 (C++), CMake, NDI SDK for Windows.
$ErrorActionPreference = "Stop"

Write-Host "==> Compilando helper NDI (Windows x64)..." -ForegroundColor Cyan
Push-Location "native/windows"
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
Pop-Location

$helper = "native/bin/windows/gdw-ndi-helper.exe"
$dll = "native/bin/windows/Processing.NDI.Lib.x64.dll"
if (!(Test-Path $helper)) { throw "No se generó $helper" }
if (!(Test-Path $dll)) { throw "No se copió $dll (revisa NDI_SDK_DIR)" }

Write-Host "==> Empaquetando GDW Mirror (portable x64)..." -ForegroundColor Cyan
if (!(Test-Path "node_modules")) { npm install }
npx electron-builder --config builder/dual.yml --win portable --x64 --publish never
Write-Host "==> Listo: dist/dual/GDW-Mirror-*-x64-portable.exe" -ForegroundColor Green
