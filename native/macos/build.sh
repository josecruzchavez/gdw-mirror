#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="$ROOT/../bin/macos"

cd "$ROOT"
swift build -c release
mkdir -p "$OUT"
cp "$ROOT/.build/release/gdw-ndi-helper" "$OUT/gdw-ndi-helper"
cp "$ROOT/.build/release/gdw-ndi-helper" "$OUT/GDW Mirror"
cp "/Library/NDI SDK for Apple/lib/macOS/libndi.dylib" "$OUT/libndi.dylib"
printf 'Helper NDI actualizado en %s\n' "$OUT"
