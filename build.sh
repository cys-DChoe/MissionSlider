#!/bin/bash
# Mission Slider.app 빌드 → dist/MissionSlider.zip (압축을 풀면 Mission Slider.app)
# zip 이름에 버전을 안 넣어서 releases/latest/download/MissionSlider.zip 주소가 항상 최신을 가리킴
# 서명: 키체인에 "Mission Slider Signing" 인증서가 있으면 그걸로, 없으면 임시 서명(ad-hoc).
#   같은 인증서로 서명한 버전끼리는 손쉬운 사용 권한이 그대로 유지됨. 임시 서명은 빌드할 때마다 권한을 다시 켜야 함.
set -euo pipefail
cd "$(dirname "$0")"
VER=$(cat VERSION)
# iCloud 로 동기화되는 폴더 안에서는 Finder 정보가 붙어 서명이 깨져서, 임시 폴더에서 만든 뒤 zip 만 가져옴
WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT
APP="$WORK/Mission Slider.app"
rm -rf dist && mkdir -p dist "$APP/Contents/MacOS" "$APP/Contents/Resources"

xcrun clang -arch arm64 -arch x86_64 -fobjc-arc -O2 -mmacosx-version-min=27.0 \
  -framework Cocoa -framework ServiceManagement -framework ApplicationServices -framework CoreFoundation \
  -o "$APP/Contents/MacOS/MissionSlider" src/app.m src/engine.c
cp resources/default.conf resources/AppIcon.icns "$APP/Contents/Resources/"
cat > "$APP/Contents/Info.plist" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleIdentifier</key><string>com.missionslider.app</string>
  <key>CFBundleName</key><string>Mission Slider</string>
  <key>CFBundleDisplayName</key><string>Mission Slider</string>
  <key>CFBundleExecutable</key><string>MissionSlider</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VER</string>
  <key>CFBundleVersion</key><string>$VER</string>
  <key>LSMinimumSystemVersion</key><string>27.0</string>
  <key>LSUIElement</key><true/>
</dict></plist>
PL

xattr -cr "$APP"   # 확장 속성이 붙어 있으면 서명이 거부됨
ID="Mission Slider Signing"
if security find-identity -p codesigning 2>/dev/null | grep -q "\"$ID\""; then
  codesign --force --sign "$ID" --identifier com.missionslider.app "$APP"
  echo "서명: $ID"
else
  codesign --force --sign - --identifier com.missionslider.app "$APP"
  echo "서명: 임시(ad-hoc) — 빌드할 때마다 손쉬운 사용 권한을 다시 켜야 함"
fi
codesign --verify "$APP"
ditto -c -k --keepParent "$APP" "dist/MissionSlider.zip"
echo "만듦: dist/MissionSlider.zip (버전 $VER)"
