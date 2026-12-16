#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"

native/macos/build.sh
mkdir -p "$ROOT/tauri-shell/src-tauri/resources/native/macos" "$ROOT/tauri-shell/src-tauri/resources/native/windows"
cp "$ROOT/native/bin/macos/gdw-ndi-helper" "$ROOT/tauri-shell/src-tauri/resources/native/macos/gdw-ndi-helper"
cp "$ROOT/native/bin/macos/libndi.dylib" "$ROOT/tauri-shell/src-tauri/resources/native/macos/libndi.dylib"

cd "$ROOT/tauri-shell"
if [ ! -d node_modules ]; then npm install; fi
npx tauri build --bundles app

APP_SRC="$ROOT/tauri-shell/src-tauri/target/release/bundle/macos/GDW Mirror.app"
APP="$ROOT/dist/dual/mac-arm64/GDW Mirror.app"
rm -rf "$APP"
mkdir -p "$ROOT/dist/dual/mac-arm64"
cp -R "$APP_SRC" "$APP"

PLIST="$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Delete :LSUIElement" "$PLIST" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :LSUIElement bool true" "$PLIST"
/usr/libexec/PlistBuddy -c "Delete :NSHighResolutionCapable" "$PLIST" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :NSHighResolutionCapable bool true" "$PLIST"

codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

rm -f "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.zip" "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.dmg"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.zip"

STAGE=$(mktemp -d "${TMPDIR:-/tmp}/gdw-mirror-dmg.XXXXXX")
trap 'rm -rf "$STAGE"' EXIT
ditto "$APP" "$STAGE/GDW Mirror.app"
ln -s /Applications "$STAGE/Aplicaciones"
hdiutil create -volname "GDW Mirror" -srcfolder "$STAGE" -ov -format UDZO "$ROOT/dist/dual/GDW-Mirror-2.0.0-arm64.dmg" >/dev/null
rm -rf "$STAGE"
trap - EXIT
printf 'App macOS Tauri generada en %s\n' "$APP"
