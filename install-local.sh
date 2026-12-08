#!/bin/bash
# 내 맥에만 설치 (확인용): 빌드 → dmg 안의 앱 확인 → 끄고 → 덮어쓰고 → 다시 켬.
# 빌드가 실패하거나 dmg 에 앱이 없으면 기존 앱은 건드리지 않음.
set -euo pipefail
cd "$(dirname "$0")"
./build.sh
DMG=dist/MissionSlider.dmg
[ -f "$DMG" ] || { echo "dmg 없음 — 설치 안 함"; exit 1; }
MP=$(hdiutil attach -nobrowse -readonly "$DMG" 2>/dev/null | tail -1 | awk -F'\t' '{print $NF}')
trap 'hdiutil detach "$MP" -quiet 2>/dev/null || true' EXIT
SRC="$MP/Mission Slider.app"
[ -x "$SRC/Contents/MacOS/MissionSlider" ] || { echo "dmg 안에 앱 없음 — 설치 안 함"; exit 1; }
DST="/Applications/Mission Slider.app"
osascript -e 'quit app id "com.missionslider.app"' 2>/dev/null || true
sleep 1.5
TMP="$DST.new"
rm -rf "$TMP"; ditto "$SRC" "$TMP"
rm -rf "$DST"; mv "$TMP" "$DST"
open "$DST"
echo "설치: $DST ($(cat VERSION))"
