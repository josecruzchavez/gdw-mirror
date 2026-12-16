# Compila el helper NDI de Windows y empaqueta GDW Mirror con Tauri (NSIS x64).
# Requisitos: Node.js, Rust (cargo), Visual Studio 2022 (C++), CMake, NDI SDK for Windows.
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $Root

function Resolve-Cmake {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) { return $candidate }
    }
    throw "No se encontró CMake. Instala Visual Studio 2022 con CMake o agrega cmake al PATH."
}

$cmake = Resolve-Cmake
Write-Host "==> Compilando helper NDI (Windows x64)..." -ForegroundColor Cyan
Push-Location "native/windows"
try {
    & $cmake -S . -B build -G "Visual Studio 17 2022" -A x64
    if ($LASTEXITCODE -ne 0) { throw "Falló la configuración CMake" }
    & $cmake --build build --config Release
    if ($LASTEXITCODE -ne 0) { throw "Falló la compilación del helper NDI" }
} finally {
    Pop-Location
}

$helper = "native/bin/windows/gdw-ndi-helper.exe"
$dll = "native/bin/windows/Processing.NDI.Lib.x64.dll"
if (!(Test-Path $helper)) { throw "No se generó $helper" }
if (!(Test-Path $dll)) { throw "No se copió $dll (revisa NDI_SDK_DIR)" }

$resources = "tauri-shell/src-tauri/resources/native/windows"
New-Item -ItemType Directory -Force -Path $resources | Out-Null
Copy-Item $helper $resources -Force
Copy-Item $dll $resources -Force

$cargoDir = Join-Path $env:USERPROFILE ".cargo\bin"
if (Test-Path $cargoDir) { $env:PATH = "$cargoDir;$env:PATH" }
if (!(Get-Command cargo -ErrorAction SilentlyContinue)) {
    throw "No se encontró Rust/cargo. Instala Rust desde https://rustup.rs y vuelve a ejecutar."
}

Write-Host "==> Empaquetando GDW Mirror con Tauri (NSIS x64)..." -ForegroundColor Cyan
Push-Location "tauri-shell"
try {
    if (!(Test-Path "node_modules")) { npm install }
    npx tauri build --bundles nsis
    if ($LASTEXITCODE -ne 0) { throw "Falló la compilación de Tauri" }
} finally {
    Pop-Location
}

$version = (Get-Content "package.json" -Raw | ConvertFrom-Json).version
$installer = Get-ChildItem "tauri-shell/src-tauri/target/release/bundle/nsis/*-setup.exe" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (!$installer) { throw "No se generó el instalador NSIS de Tauri" }

$distDir = "dist/dual"
New-Item -ItemType Directory -Force -Path $distDir | Out-Null
$setupOut = Join-Path $distDir "GDW-Mirror-$version-x64-setup.exe"
Copy-Item $installer.FullName $setupOut -Force

$portableDir = Join-Path $distDir "GDW-Mirror-$version-x64-tauri-portable"
if (Test-Path $portableDir) { Remove-Item $portableDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $portableDir | Out-Null
Copy-Item "tauri-shell/src-tauri/target/release/gdw-mirror.exe" (Join-Path $portableDir "GDW Mirror.exe") -Force
Copy-Item "tauri-shell/src-tauri/target/release/resources" (Join-Path $portableDir "resources") -Recurse -Force
$zipPath = Join-Path $distDir "GDW-Mirror-$version-x64-tauri-portable.zip"
Remove-Item $zipPath -ErrorAction SilentlyContinue
Compress-Archive -Path (Join-Path $portableDir "*") -DestinationPath $zipPath -CompressionLevel Optimal

Write-Host "==> Listo:" -ForegroundColor Green
Write-Host "    Instalador: $setupOut"
Write-Host "    Portable:   $zipPath"
Write-Host "    Carpeta:    $portableDir"
