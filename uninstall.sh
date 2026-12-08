#!/bin/bash
# Mission Slider 제거 — 자동 실행을 끄고 앱과 등록 파일을 휴지통으로 옮김 (설정 파일은 남김)
D="$HOME/Tools/instaspace"
for L in com.user.instaspaced com.user.missionslider.menu; do
  launchctl bootout "gui/$(id -u)/$L" 2>/dev/null || true
  [ -f "$HOME/Library/LaunchAgents/$L.plist" ] && mv "$HOME/Library/LaunchAgents/$L.plist" "$HOME/.Trash/"
done
for A in "Mission Slider.app" "Mission Slider Engine.app"; do
  [ -d "$D/$A" ] && mv "$D/$A" "$HOME/.Trash/${A%.app}-$(date +%s).app"
done
echo "제거 완료. 설정 파일(~/Tools/instaspace/instaspace.conf)은 남겨 둠."
echo "시스템 설정 → 손쉬운 사용 목록의 Mission Slider Engine 항목은 직접 - 로 지워 주세요."
