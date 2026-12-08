#!/bin/bash
# Mission Slider.app 빌드 → dist/MissionSlider.dmg (열면 앱 + 응용 프로그램 바로가기), dist/MissionSlider.zip (터미널 설치용)
# 파일 이름에 버전을 안 넣어서 releases/latest/download/... 주소가 항상 최신을 가리킴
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
  SIGN_ID="$ID"
  codesign --force --sign "$ID" --identifier com.missionslider.app "$APP"
  echo "서명: $ID"
else
  SIGN_ID="-"
  codesign --force --sign - --identifier com.missionslider.app "$APP"
  echo "서명: 임시(ad-hoc) — 빌드할 때마다 손쉬운 사용 권한을 다시 켜야 함"
fi
codesign --verify "$APP"
ditto -c -k --keepParent "$APP" "dist/MissionSlider.zip"
# dmg: 열면 Finder 창에 앱과 "Applications" 바로가기가 보여서 끌어다 놓으면 설치됨
if [ -x tools/.venv/bin/dmgbuild ]; then
  # 화살표 배경 + 아이콘 위치까지 잡은 dmg
  tools/.venv/bin/dmgbuild -s tools/dmg_settings.py -D app="$APP" -D bg="$PWD/resources/dmg-background.tiff" "Mission Slider" "$WORK/MissionSlider.dmg" >/dev/null
else
  echo "(tools/setup_dmgbuild.sh 를 한 번 실행하면 dmg 창에 화살표 배경이 들어감)"
  mkdir -p "$WORK/dmg"
  ditto "$APP" "$WORK/dmg/Mission Slider.app"
  ln -s /Applications "$WORK/dmg/Applications"
  hdiutil create -quiet -volname "Mission Slider" -srcfolder "$WORK/dmg" -fs HFS+ -format UDZO -ov "$WORK/MissionSlider.dmg"
fi
codesign --force --sign "$SIGN_ID" "$WORK/MissionSlider.dmg" 2>/dev/null || true
cp "$WORK/MissionSlider.dmg" dist/
echo "만듦: dist/MissionSlider.zip (버전 $VER)"
echo "만듦: dist/MissionSlider.dmg"
