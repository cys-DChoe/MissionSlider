# MissionSlider
트랙패드 속도 조절 및 키보드 인식도 가능
즉시 모드, 자연스러운 스크롤 추가

macOS 기본 `Ctrl+←/→` 데스크탑 전환은 애니메이션이 약 1초 걸리고, 넘어가는 동안 다른 키를 못 받습니다.
Mission Slider 는 이 키를 대신 받아서 **바로(약 0.05초) 또는 짧은 슬라이드(0.09~0.5초)** 로 넘깁니다.

- `Ctrl+←/→` : 옆 데스크탑으로
- `Ctrl+1~9`, `Ctrl+0`(10번) : 그 데스크탑으로 한 번에
- `Ctrl+↑` / `Ctrl+↓` : Mission Control / 앱 Exposé 를 빠르게 (메뉴에서 켜기, 트랙패드 위아래 스와이프도 같이)
- 세/네 손가락 트랙패드 스와이프도 같은 속도로 (메뉴에서 켜기)
- 넘어가는 도중에도 다음 키가 바로 먹힘
- 맨 끝 데스크탑에서 바깥쪽으로 누르면 아무 일도 안 일어남 (검은 화면 방지)
- SIP(시스템 무결성 보호)를 끌 필요 없음

**macOS 버전에 맞는 dmg 를 받으세요.**

| macOS | 받을 파일 |
|---|---|
| 27 이상 | `MissionSlider.dmg` |
| 15 Sequoia, 26 Tahoe | `MissionSlider-Sequoia.dmg` (아직 실사용 확인 전) |

내 macOS 버전은  → 이 Mac에 관하여 에서 볼 수 있습니다.

## 설치
애플 공증을 받지 않은 앱이라 처음 한 번은 macOS 가 막습니다. 아래 두 방법 중 편한 걸로 하세요.

### 방법 1. 터미널 (개발자용)
```bash
# macOS 15~26 이면 아래 주소의 MissionSlider.dmg 를 MissionSlider-Sequoia.dmg 로 바꾸세요
curl -L -o /tmp/MissionSlider.dmg https://github.com/cys-DChoe/MissionSlider/releases/latest/download/MissionSlider.dmg
hdiutil attach -quiet -nobrowse -mountpoint /tmp/ms-dmg /tmp/MissionSlider.dmg
rm -rf "/Applications/Mission Slider.app" && ditto "/tmp/ms-dmg/Mission Slider.app" "/Applications/Mission Slider.app"
hdiutil detach -quiet /tmp/ms-dmg
xattr -dr com.apple.quarantine "/Applications/Mission Slider.app" 2>/dev/null
open "/Applications/Mission Slider.app"
```
- `xattr` 줄은 "인터넷에서 받은 파일" 표시를 지워서 macOS 확인 창을 건너뜁니다. 코드를 직접 확인하고 믿을 때만 쓰세요.
- 업데이트도 같은 명령입니다. 먼저 메뉴 막대 아이콘 → **Mission Slider 종료** 를 누른 뒤 실행하세요.

### 방법 2. 직접 받아서 설치 (비개발자용)
1. [Releases](../../releases/latest) 에서 macOS 버전에 맞는 **dmg** 를 받아 더블클릭합니다. (위 표 참고)
2. 열린 창에서 `Mission Slider` 를 옆의 **Applications** 폴더로 끌어다 놓습니다. (크롬 설치하는 것과 같음)
3. 응용 프로그램 폴더에서 `Mission Slider` 를 더블클릭하면 "'Mission Slider.app'을(를) 열지 않음" 창이 뜹니다.
   **완료** 를 누르세요. (휴지통으로 이동 ❌)
4. 시스템 설정 → **개인정보 보호 및 보안** → 맨 아래 "Mission Slider.app이(가) 차단되었습니다" 옆 **그래도 열기** → 암호나 Touch ID 입력.
5. 앱을 다시 열고, 한 번 더 묻는 창에서 **열기** 를 누릅니다. 이후로는 안 묻습니다.
6. 바탕화면(Finder 사이드바)의 `Mission Slider` 디스크는 꺼내도 됩니다.
- 업데이트: 메뉴 막대 아이콘 → **Mission Slider 종료** → 새 dmg 를 받아 같은 방법으로 끌어다 놓고 "대치" 선택. (3~5번을 한 번 더 해야 할 수 있음)

### 공통: 처음 실행 후
1. **손쉬운 사용** 권한 창이 뜨면 시스템 설정에서 `Mission Slider` 를 켭니다. 켜면 2초 안에 알아서 시작합니다.
   (창이 안 뜨면: 시스템 설정 → 개인정보 보호 및 보안 → 손쉬운 사용 → `+` → 응용 프로그램의 `Mission Slider`)
2. 메뉴 막대에 아이콘이 생기면 아이콘 → **로그인 시 자동 실행** 을 켭니다. 재부팅해도 자동으로 켜집니다.

**1.3.0 부터는 자동 업데이트**가 들어 있어서 직접 받을 필요가 없습니다. 업데이트해도 설정은 그대로 남고, 같은 인증서로 서명된 버전이라 **손쉬운 사용 권한도 다시 켤 필요 없습니다.**

## 메뉴 막대 아이콘
- 전환 방식: 즉시 / 슬라이드
- 슬라이드 속도: 슬라이더로 0.09~0.5초 (움직이면 슬라이드 모드로 바뀜)
- 트랙패드 방향 반대로: 가로 스와이프가 반대쪽 데스크탑으로 (키보드 `Ctrl+←/→` 는 그대로)
- 트랙패드 스와이프에도 적용: 화면이 손가락을 따라오지 않고, 밀기 시작하면 바로 넘어감
- Mission Control 빠르게: `Ctrl+↑/↓` (트랙패드 적용이 켜져 있으면 위아래 스와이프도). 닫을 땐 `Esc`
- 잠시 끄기, 로그인 시 자동 실행, 설정 파일 열기, 종료
- 자동 업데이트 (기본 켜짐): 시작 20초 뒤와 하루마다 새 릴리스를 확인해서 뒤에서 받아 둠.
  받아 두면 메뉴 맨 위에 **업데이트 설치** 가 생기고, 누르거나 앱을 끄거나 다음에 켤 때 설치됨. 같은 인증서로 서명된 경우만 설치함
- 업데이트 확인…: 지금 바로 확인 (새 버전이 있으면 설치할지 물어봄)

## 설정 파일
`~/Library/Application Support/Mission Slider/config.conf` — 저장하면 다음 입력부터 바로 적용됩니다.
메뉴에 없는 값(`jump_mode`, `fast_gap`, `keys`, `mc_speed`, `mc_sign` 등)은 파일 안 설명을 보고 고치면 됩니다.
문제가 생기면 `~/Library/Logs/Mission Slider.log` 를 보면 됩니다.

## 다른 키로 쓰고 싶을 때
Mission Slider 는 `Ctrl+←/→` 와 `Ctrl+숫자` 만 받습니다. 다른 키(예: F22/F23)를 쓰려면 Karabiner-Elements 나 VIA 에서
그 키가 `Ctrl+←/→` 를 보내게 바꾸면 됩니다. Karabiner 예시 규칙:
```json
{"description": "F22/F23 → Ctrl+←/→",
 "manipulators": [
  {"type": "basic", "from": {"key_code": "f22"}, "to": [{"key_code": "left_arrow",  "modifiers": ["left_control"]}]},
  {"type": "basic", "from": {"key_code": "f23"}, "to": [{"key_code": "right_arrow", "modifiers": ["left_control"]}]}]}
```

## 알려진 한계
- 슬라이드 모드에서 0.1초 간격으로 반대 방향을 연타하면 가끔 씹힙니다. 거슬리면 즉시 모드를 쓰세요.
- macOS 업데이트로 내부 신호 형식이 바뀌면 동작이 멈출 수 있습니다.

## 제거
메뉴 막대 아이콘 → 로그인 시 자동 실행 끄기 → 종료 → 앱을 휴지통으로.
손쉬운 사용 목록의 `Mission Slider` 도 `-` 로 지우세요. 설정은 `~/Library/Application Support/Mission Slider` 에 남습니다.

## 직접 빌드하기
```bash
xcode-select --install   # 처음 한 번
./build.sh               # → dist/MissionSlider.dmg (27+), dist/MissionSlider-Sequoia.dmg (15~26)
```
키체인에 `Mission Slider Signing` 인증서가 없으면 임시 서명으로 만들어지고, 그때는 빌드할 때마다 손쉬운 사용 권한을 다시 켜야 합니다.

- `src/engine.c` : 키·트랙패드를 받아 데스크탑을 넘기는 부분
- `src/app.m` : 메뉴 막대 앱
- `resources/` : 기본 설정, 앱 아이콘(`tools/make_app_icon.sh`), dmg 배경(`tools/make_dmg_bg.sh`)
- dmg 창 꾸밈은 `tools/setup_dmgbuild.sh` 를 한 번 실행해 두면 들어감 (없으면 기본 창)
- `release.sh` : 빌드해서 GitHub 릴리스로 올림 (`VERSION` 을 먼저 올릴 것)

## 참고
이벤트 필드와 IOHID 데이터 구조는 [joshuarli/iss](https://github.com/joshuarli/iss) (0BSD),
여러 칸 이동과 트랙패드 가로채기는 [jurplel/InstantSpaceSwitcher](https://github.com/jurplel/InstantSpaceSwitcher) 를 참고했습니다.
