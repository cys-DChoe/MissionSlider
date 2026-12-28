# MissionSlider
트랙패드 속도 조절 및 키보드 인식도 가능
즉시 모드, 자연스러운 스크롤 추가

macOS 기본 `Ctrl+←/→` 데스크탑 전환은 애니메이션이 약 1초 걸리고, 넘어가는 동안 다른 키를 못 받습니다.
Mission Slider 는 이 키를 대신 받아서 **바로(약 0.05초) 또는 짧은 슬라이드(0.09~0.5초)** 로 넘깁니다.

- `Ctrl+←/→` : 옆 데스크탑으로
- `Ctrl+1~9`, `Ctrl+0`(10번) : 그 데스크탑으로 한 번에
- `Ctrl+↑` / `Ctrl+↓` : Mission Control / 앱 Exposé 를 빠르게 (메뉴에서 켜기, 트랙패드 위아래 스와이프도 같이)
- Mission Control 안에서 누른 곳으로 빠르게: 위쪽 데스크탑 칸 → 그 데스크탑으로(칸 왼쪽 위 X 버튼 자리는 macOS 그대로), 창 → 그 창을 앞으로, 빈 곳 → 닫기. 창을 데스크탑 칸에 끌어 놓으면 옮겨지는 순간 바로 닫힘.
  Mission Slider(또는 Mission Control 키)로 연 Mission Control 에서만 됨. 화면 구석·Dock 으로 연 경우, 모니터가 여러 대일 때 칸 누르기, 고를 수 없는 창은 macOS 속도 그대로
- 세/네 손가락 트랙패드 스와이프도 같은 속도로 (메뉴에서 켜기)
- 넘어가는 도중에도 다음 키가 바로 먹힘 (연타한 입력은 쌓였다가 이어서 감. 신호가 실제로 먹었는지 보고 다음 신호를 보냄)
- 창을 끌다가 화면 왼쪽/오른쪽 끝에 0.25초 머물면 바로 옆 데스크탑으로 (계속 대고 있으면 0.45초마다 한 칸, 설정 `drag_switch`). 끝에 대자마자 놓거나 Option 을 누른 채 끌면 macOS 끝 타일(반 화면 채우기)이 그대로 됨. 타일과 자꾸 겹치면 `drag_switch = off`
- 지금 창을 다른 데스크탑으로 (기본 꺼짐, 메뉴에서 켜기, 설정 `move_window`): `Ctrl+Shift+←/→` 는 옆 데스크탑으로, `Ctrl+Shift+숫자` 는 그 번호 데스크탑으로 창을 보내고 화면도 따라감.
  앱이 창 제목 줄을 잠깐 잡고 옮겨서 커서가 순간 움직였다가 돌아옴 (그동안 마우스 움직임은 잠깐 막음). 전체 화면 창과 제목 줄이 특이한 앱은 안 될 수 있음. `Ctrl+Shift+←/→` 는 모니터가 하나일 때만 받음.
  창을 든 동안은 macOS 가 빠른 넘김을 안 받아서 macOS 속도(약 0.4초)로 넘어가고, 슬라이드 속도는 적용되지 않음. 시스템 설정 → 키보드 → 키보드 단축키 → Mission Control 의 "왼쪽/오른쪽 스페이스로 이동" 이 켜져 있어야 함.
  같은 곳의 "데스크탑 N으로 전환" 도 켜 두면 두 칸 이상 떨어진 데스크탑도 한 칸씩 가지 않고 한 번에 감
- 앱 누르면 그 데스크탑으로 빠르게 (기본 꺼짐, 메뉴에서 켜기, 설정 `app_switch`): Dock·`Cmd+Tab`·알림으로 누른 앱의 창이 다른 데스크탑에만 있으면, macOS 의 느린 이동(약 1초) 대신 `Ctrl+숫자` 처럼 빠르게 넘어감.
- Dock 자동 가리기 시간: Dock 이 올라오기 전 대기 시간과 올라오고 내려가는 시간을 메뉴에서 조절. 적용할 때 Dock 이 한 번 다시 켜짐. 앱을 꺼도 값은 남고, 메뉴의 "macOS 기본값으로" 로 되돌림.
  켜면 시스템 설정 → 데스크탑 및 Dock 의 "응용 프로그램으로 전환할 때, 응용 프로그램의 윈도우가 열려 있는 스페이스로 전환" 을 끄고(처음 켤 때 확인 창), 이 기능을 끄거나 앱을 종료하면 원래 값으로 되돌림.
  지금 데스크탑에 그 앱 창이 하나라도 있으면 아무것도 안 함. `Cmd+H`·`Cmd+Q` 로 앞 앱이 사라져서 macOS 가 대신 띄운 앱은 따라가지 않음. 전체 화면 칸도 빠르게 넘어감. 창이 다른 모니터에만 있으면 그 설정을 잠깐(2초) 켜서 macOS 가 원래대로 넘김.
  잠시 끄기 중이거나 손쉬운 사용 권한이 없을 때는 그 설정을 되돌려 둬서 macOS 가 원래대로 넘김.
  강제 종료나 앱이 죽었을 때는 다음에 켤 때 되돌림. 앱을 지웠다면 터미널에서 `defaults delete -g AppleSpacesSwitchOnActivate` 로 되돌릴 수 있음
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

**업데이트는 앱 안에서** 할 수 있어서 직접 받을 필요가 없습니다. 새 버전이 있으면 **패치 내용 창**이 뜨고, **설치** 를 누르면 진행 막대가 보이면서 받아서 바꿔 끼운 뒤 앱이 **다시 켜집니다**.
1.4.0 부터는 허락 없이 뒤에서 몰래 받거나 설치하지 않습니다. 자동 확인으로 뜬 창은 포커스를 가져가지 않고, Enter 로는 설치되지 않습니다(**설치** 를 직접 눌러야 함). 업데이트해도 설정은 그대로 남고, 같은 인증서로 서명된 버전이라 **손쉬운 사용 권한도 다시 켤 필요 없습니다.**

## 메뉴 막대 아이콘
- 전환 방식: 즉시 / 슬라이드
- 슬라이드 속도: 슬라이더로 0.09~0.5초 (움직이면 슬라이드 모드로 바뀜)
- 트랙패드 방향 반대로: 가로 스와이프가 반대쪽 데스크탑으로 (키보드 `Ctrl+←/→` 는 그대로)
- 트랙패드 스와이프에도 적용: 화면이 손가락을 따라오지 않고, 밀기 시작하면 바로 넘어감
- Mission Control 빠르게: `Ctrl+↑/↓` (트랙패드 적용이 켜져 있으면 위아래 스와이프도). 닫을 땐 `Esc`, 빈 곳 누르기, 데스크탑 칸·창 누르기
- 창 끌어서 화면 끝 → 옆 데스크탑 (기본 켜짐, `drag_switch`)
- 지금 창을 다른 데스크탑으로 (기본 꺼짐, `move_window`)
- 앱 누르면 그 데스크탑으로 빠르게 (기본 꺼짐, `app_switch`). 켜 있는 동안 위 시스템 설정이 꺼져 있음 (잠시 끄기 중에는 원래 값)
- 잠시 끄기, 로그인 시 자동 실행, 설정 파일 열기, 종료
- 업데이트 자동 확인 (기본 켜짐): 시작 10초 뒤와 하루마다 새 릴리스를 확인만 함. 새 버전이 있으면 패치 내용 창을 띄움.
  **설치** → 진행 막대로 받는 상황을 보여 줌 → 바꿔 끼우고 다시 켜짐. **나중에** 를 누르면 그 버전은 다음에 켤 때까지 다시 안 물어봄.
  같은 인증서로 서명된 경우만 설치함
- 업데이트 확인…: 지금 바로 확인 (새 버전이 있으면 같은 창, 최신이면 "최신 버전입니다")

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
- macOS 업데이트로 내부 신호 형식이 바뀌면 동작이 멈출 수 있습니다.
- Mission Control 을 열거나 닫은 직후 약 0.5초는 macOS 가 넘김 신호를 받지 않아서, 그때 누른 넘기기는 그 시간이 끝난 뒤에 넘어갑니다 (조사 내용: [docs/mission-control-delay.md](docs/mission-control-delay.md)).

## 제거
메뉴 막대 아이콘 → 로그인 시 자동 실행 끄기 → 종료 → 앱을 휴지통으로.
손쉬운 사용 목록의 `Mission Slider` 도 `-` 로 지우세요. 설정은 `~/Library/Application Support/Mission Slider` 에 남습니다.

## 직접 빌드하기
```bash
xcode-select --install   # 처음 한 번
./build.sh               # → dist/MissionSlider.dmg (27+), dist/MissionSlider-Sequoia.dmg (15~26)
./install-local.sh       # 빌드해서 /Applications 에 설치하고 다시 켬 (빌드 실패하면 기존 앱은 그대로)
git config core.hooksPath githooks   # clone 한 뒤 한 번: 커밋 메시지 정리 훅 켜기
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
