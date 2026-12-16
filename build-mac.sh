#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"

native/macos/build.sh
(cd macos-app && swift build -c release)

APP="$ROOT/dist/dual/mac-arm64/GDW Mirror.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/native/macos"
cp "$ROOT/macos-app/.build/release/GDW-Mirror" "$APP/Contents/MacOS/GDW Mirror"
cp "$ROOT/native/bin/macos/gdw-ndi-helper" "$APP/Contents/Resources/native/macos/gdw-ndi-helper"
cp "$ROOT/native/bin/macos/libndi.dylib" "$APP/Contents/Resources/native/macos/libndi.dylib"

cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>es</string>
  <key>CFBundleDisplayName</key><string>GDW Mirror</string>
  <key>CFBundleExecutable</key><string>GDW Mirror</string>
  <key>CFBundleIdentifier</key><string>mx.gdw.mirror</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>GDW Mirror</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>2.0.0</string>
  <key>CFBundleVersion</key><string>2.0.0</string>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>LSUIElement</key><true/>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSPrincipalClass</key><string>NSApplication</string>
  <key>NSHumanReadableCopyright</key><string>Copyright © 2026 José Cruz Chávez · GDW · https://gdw.mx</string>
</dict>
</plist>
PLIST

codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

mkdir -p "$ROOT/dist/dual"
rm -f "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.zip" "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.dmg"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.zip"
hdiutil create -volname "GDW Mirror" -srcfolder "$APP" -ov -format UDZO "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.dmg" >/dev/null
printf 'App macOS nativa generada en %s\n' "$APP"
