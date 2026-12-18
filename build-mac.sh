#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$ROOT"

VERSION=$(node -p "require('./package.json').version")

native/macos/build.sh
mkdir -p "$ROOT/tauri-shell/src-tauri/resources/native/macos" "$ROOT/tauri-shell/src-tauri/resources/native/windows"
cp "$ROOT/native/bin/macos/gdw-ndi-helper" "$ROOT/tauri-shell/src-tauri/resources/native/macos/gdw-ndi-helper"
cp "$ROOT/native/bin/macos/GDW Mirror" "$ROOT/tauri-shell/src-tauri/resources/native/macos/GDW Mirror"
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

IDENTITY="${MACOS_SIGN_IDENTITY:--}"
HELPER="$APP/Contents/Resources/resources/native/macos/gdw-ndi-helper"
VIEWER_HELPER="$APP/Contents/Resources/resources/native/macos/GDW Mirror"
LIBNDI="$APP/Contents/Resources/resources/native/macos/libndi.dylib"
if [ "$IDENTITY" = "-" ]; then
  codesign --force --deep --sign - "$APP"
else
  codesign --force --options runtime --timestamp --sign "$IDENTITY" "$HELPER"
  if [ -f "$VIEWER_HELPER" ]; then
    codesign --force --options runtime --timestamp --sign "$IDENTITY" "$VIEWER_HELPER"
  fi
  codesign --force --options runtime --timestamp --sign "$IDENTITY" "$LIBNDI"
  if [ -f "$ROOT/build/entitlements.mac.plist" ]; then
    codesign --force --options runtime --timestamp --entitlements "$ROOT/build/entitlements.mac.plist" --sign "$IDENTITY" "$APP"
  else
    codesign --force --options runtime --timestamp --sign "$IDENTITY" "$APP"
  fi
fi
codesign --verify --deep --strict --verbose=2 "$APP"

NOTARIZED=0
if [ -n "${NOTARY_KEY_PATH:-}" ] && [ -n "${APPLE_API_KEY_ID:-}" ] && [ -n "${APPLE_API_ISSUER:-}" ]; then
  TMPZIP=$(mktemp "${TMPDIR:-/tmp}/gdw-mirror-notary.XXXXXX").zip
  ditto -c -k --sequesterRsrc --keepParent "$APP" "$TMPZIP"
  xcrun notarytool submit "$TMPZIP" --key "$NOTARY_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER" --wait
  rm -f "$TMPZIP"
  xcrun stapler staple "$APP"
  xcrun stapler validate "$APP"
  spctl --assess --type execute --verbose=2 "$APP"
  NOTARIZED=1
fi

rm -f "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.zip" "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg"
ditto -c -k --sequesterRsrc --keepParent "$APP" "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.zip"

STAGE=$(mktemp -d "${TMPDIR:-/tmp}/gdw-mirror-dmg.XXXXXX")
trap 'rm -rf "$STAGE"' EXIT
ditto "$APP" "$STAGE/GDW Mirror.app"
ln -s /Applications "$STAGE/Aplicaciones"
hdiutil create -volname "GDW Mirror" -srcfolder "$STAGE" -ov -format UDZO "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg" >/dev/null
rm -rf "$STAGE"
trap - EXIT
if [ "$IDENTITY" != "-" ]; then
  codesign --force --timestamp --sign "$IDENTITY" "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg"
fi
if [ "$NOTARIZED" = "1" ]; then
  xcrun notarytool submit "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg" --key "$NOTARY_KEY_PATH" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER" --wait
  xcrun stapler staple "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg"
  xcrun stapler validate "$ROOT/dist/dual/GDW-Mirror-$VERSION-arm64.dmg"
fi
printf 'App macOS Tauri generada en %s\n' "$APP"
