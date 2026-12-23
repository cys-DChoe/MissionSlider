#!/bin/bash
# Mission Slider.app 빌드 → dmg 2개 (열면 앱 + Applications 바로가기)
#   dist/MissionSlider.dmg          : macOS 27 이상
#   dist/MissionSlider-Sequoia.dmg  : macOS 15~26 (Sequoia, Tahoe) — 신호를 보내는 방식이 달라서 따로 빌드 (-DMS_LEGACY)
# 파일 이름에 버전을 안 넣어서 releases/latest/download/... 주소가 항상 최신을 가리킴
# 서명: 키체인에 "Mission Slider Signing" 인증서가 있으면 그걸로, 없으면 임시 서명(ad-hoc).
#   같은 인증서로 서명한 버전끼리는 손쉬운 사용 권한이 그대로 유지됨. 임시 서명은 빌드할 때마다 권한을 다시 켜야 함.
set -euo pipefail
cd "$(dirname "$0")"
VER=$(cat VERSION)
# iCloud 로 동기화되는 폴더 안에서는 Finder 정보가 붙어 서명이 깨져서, 임시 폴더에서 만든 뒤 dmg 만 가져옴
WORK=$(mktemp -d); trap 'rm -rf "$WORK"' EXIT
rm -rf dist && mkdir -p dist

ID="Mission Slider Signing"
if security find-identity -p codesigning 2>/dev/null | grep -q "\"$ID\""; then
  SIGN_ID="$ID"; echo "서명: $ID"
else
  SIGN_ID="-"; echo "서명: 임시(ad-hoc) — 빌드할 때마다 손쉬운 사용 권한을 다시 켜야 함"
fi

# build_one <dmg 이름> <최소 macOS> [추가 컴파일 옵션]
build_one() {
  local NAME="$1" MINOS="$2" EXTRA="${3:-}"
  local DIR="$WORK/$NAME"; local APP="$DIR/Mission Slider.app"
  mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

  xcrun clang -arch arm64 -arch x86_64 -fobjc-arc -O2 -mmacosx-version-min="$MINOS" $EXTRA \
    -framework Cocoa -framework ServiceManagement -framework ApplicationServices -framework CoreFoundation \
    -framework Security -framework Carbon -o "$APP/Contents/MacOS/MissionSlider" src/app.m src/update.m src/securekeys.m src/engine.c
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
  <key>LSMinimumSystemVersion</key><string>$MINOS</string>
  <key>LSUIElement</key><true/>
</dict></plist>
PL

  xattr -cr "$APP"   # 확장 속성이 붙어 있으면 서명이 거부됨
  codesign --force --sign "$SIGN_ID" --identifier com.missionslider.app "$APP"
  codesign --verify "$APP"

  # dmg: 열면 Finder 창에 앱과 "Applications" 바로가기가 보여서 끌어다 놓으면 설치됨
  if [ -x tools/.venv/bin/dmgbuild ]; then
    # 화살표 배경 + 아이콘 위치까지 잡은 dmg
    tools/.venv/bin/dmgbuild -s tools/dmg_settings.py -D app="$APP" -D bg="$PWD/resources/dmg-background.tiff" \
      "Mission Slider" "$DIR/$NAME" >/dev/null
  else
    echo "(tools/setup_dmgbuild.sh 를 한 번 실행하면 dmg 창에 화살표 배경이 들어감)"
    mkdir -p "$DIR/dmg"
    ditto "$APP" "$DIR/dmg/Mission Slider.app"
    ln -s /Applications "$DIR/dmg/Applications"
    hdiutil create -quiet -volname "Mission Slider" -srcfolder "$DIR/dmg" -fs HFS+ -format UDZO -ov "$DIR/$NAME"
  fi
  codesign --force --sign "$SIGN_ID" "$DIR/$NAME" 2>/dev/null || true
  cp "$DIR/$NAME" dist/
  echo "만듦: dist/$NAME (버전 $VER, macOS $MINOS 이상)"
}

build_one MissionSlider.dmg 27.0
build_one MissionSlider-Sequoia.dmg 15.0 -DMS_LEGACY
