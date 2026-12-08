#!/bin/bash
# Mission Slider 설치 — 소스를 빌드해서 ~/Tools/instaspace 에 앱 2개를 만들고, 로그인할 때 자동으로 켜지게 등록함
#   Mission Slider Engine.app : 키를 받아 데스크탑을 넘김 (손쉬운 사용 권한 필요)
#   Mission Slider.app        : 메뉴 막대 아이콘. 설정 파일만 고침 (권한 필요 없음)
# 사용: ./install.sh            (설치 후 바로 실행)
#       ./install.sh --no-start (빌드·복사만 하고 자동 실행 등록은 안 함)
set -euo pipefail
cd "$(dirname "$0")"
DEST="$HOME/Tools/instaspace"
ENGINE="$DEST/Mission Slider Engine.app"
MENU="$DEST/Mission Slider.app"
UID_=$(id -u)

major=$(sw_vers -productVersion | cut -d. -f1)
if [ "$major" -lt 27 ]; then
  echo "이 도구는 macOS 27 이상에서만 동작함 (지금: $(sw_vers -productVersion))"; exit 1
fi
if ! xcrun --find clang >/dev/null 2>&1; then
  echo "컴파일러가 없음. 먼저 실행: xcode-select --install"; exit 1
fi

mkplist() { # 앱폴더 번들ID 이름 실행파일
cat > "$1/Contents/Info.plist" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleIdentifier</key><string>$2</string>
  <key>CFBundleName</key><string>$3</string>
  <key>CFBundleDisplayName</key><string>$3</string>
  <key>CFBundleExecutable</key><string>$4</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>2.0</string>
  <key>LSUIElement</key><true/>
</dict></plist>
PL
}

echo "1/4 빌드"
mkdir -p "$DEST"
# 예전 버전(Instaspace.app, 엔진이 합쳐져 있던 옛 Mission Slider.app)은 휴지통으로
[ -d "$DEST/Instaspace.app" ] && mv "$DEST/Instaspace.app" "$HOME/.Trash/Instaspace-$(date +%s).app"
if [ -f "$MENU/Contents/Info.plist" ] && grep -q "<string>instaspaced</string>" "$MENU/Contents/Info.plist"; then
  mv "$MENU" "$HOME/.Trash/Mission Slider-old-$(date +%s).app"
fi

# 엔진: 소스가 바뀌었을 때만 다시 빌드함 (다시 빌드하면 손쉬운 사용 권한을 다시 켜야 해서)
ENGINE_SUM=$(shasum -a 256 src/engine.c | cut -d' ' -f1)
OLD_SUM=$(cat "$ENGINE/Contents/Resources/engine.sha256" 2>/dev/null || true)
ENGINE_CHANGED=0
if [ "$ENGINE_SUM" != "$OLD_SUM" ] || [ ! -x "$ENGINE/Contents/MacOS/instaspaced" ]; then
  ENGINE_CHANGED=1
  mkdir -p "$ENGINE/Contents/MacOS" "$ENGINE/Contents/Resources"
  xcrun clang -std=c11 -O2 -framework ApplicationServices -framework CoreFoundation \
    -o "$ENGINE/Contents/MacOS/instaspaced" src/engine.c
  echo "$ENGINE_SUM" > "$ENGINE/Contents/Resources/engine.sha256"
  mkplist "$ENGINE" com.user.missionslider.engine "Mission Slider Engine" instaspaced
  codesign -fs - --identifier com.user.missionslider.engine "$ENGINE" >/dev/null 2>&1
  echo "  엔진 새로 빌드함"
else
  echo "  엔진은 바뀐 게 없어서 그대로 둠 (권한 다시 켤 필요 없음)"
fi

# 메뉴 앱: 권한이 필요 없어서 매번 새로 빌드해도 됨
mkdir -p "$MENU/Contents/MacOS"
xcrun clang -fobjc-arc -O2 -framework Cocoa -o "$MENU/Contents/MacOS/MissionSlider" src/menu.m
mkplist "$MENU" com.user.missionslider "Mission Slider" MissionSlider
codesign -fs - --identifier com.user.missionslider "$MENU" >/dev/null 2>&1

echo "2/4 설정 파일"
if [ -f "$DEST/instaspace.conf" ]; then echo "  기존 설정 유지: $DEST/instaspace.conf"
else cp instaspace.conf "$DEST/instaspace.conf"; echo "  만듦: $DEST/instaspace.conf"; fi

if [ "${1:-}" = "--no-start" ]; then echo "자동 실행 등록은 건너뜀"; exit 0; fi

echo "3/4 자동 실행 등록"
mkdir -p "$HOME/Library/LaunchAgents"
register() { # 라벨 실행파일 로그
  local P="$HOME/Library/LaunchAgents/$1.plist"
  cat > "$P" <<PL
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>$1</string>
  <key>ProgramArguments</key><array><string>$2</string></array>
  <key>RunAtLoad</key><true/>
  <key>KeepAlive</key><true/>
  <key>StandardErrorPath</key><string>$3</string>
</dict></plist>
PL
  launchctl bootout "gui/$UID_/$1" 2>/dev/null || true
  launchctl bootstrap "gui/$UID_" "$P"
}
register com.user.instaspaced "$ENGINE/Contents/MacOS/instaspaced" /tmp/instaspaced.log
register com.user.missionslider.menu "$MENU/Contents/MacOS/MissionSlider" /tmp/missionslider-menu.log

echo "4/4 완료"
if [ "$ENGINE_CHANGED" = 1 ]; then
  echo "→ 엔진이 새로 빌드됨. 손쉬운 사용 목록에서 Mission Slider Engine 을 - 로 지웠다가 다시 추가해 주세요."
  echo "  (시스템 설정 → 개인정보 보호 및 보안 → 손쉬운 사용 → + → $ENGINE)"
fi
