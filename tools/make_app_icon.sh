#!/bin/bash
# resources/AppIcon.icns 다시 만들기
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); I="$T/AppIcon.iconset"; mkdir -p "$I"
xcrun clang -fobjc-arc -framework Cocoa tools/make_app_icon.m -o "$T/mk"
"$T/mk" "$T"
for s in 16 32 128 256 512; do
  cp "$T/p$s.png" "$I/icon_${s}x${s}.png"
  cp "$T/p$((s*2)).png" "$I/icon_${s}x${s}@2x.png"
done
iconutil -c icns "$I" -o resources/AppIcon.icns
cp "$T/p512.png" resources/icon-preview.png
rm -rf "$T"
echo "만듦: resources/AppIcon.icns"
