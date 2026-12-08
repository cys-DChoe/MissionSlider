// 자동 업데이트 — GitHub 최신 릴리스를 확인해서 새 버전을 뒤에서 받아 두고, 다음에 켤 때(또는 메뉴에서 누를 때) 설치
#pragma once
#import <Foundation/Foundation.h>

// 앱 시작 때 한 번 부름.
// - 받아 둔 새 버전이 있으면 바로 바꿔 끼우고 다시 켬 (그래서 이 함수가 앱을 끌 수 있음)
// - auto_on() 이 YES 면 10초 뒤 + 하루마다 확인해서 새 버전을 받아 둠 (설치는 안 함)
// - changed 는 "받아 둠" 상태가 바뀔 때 메인 스레드에서 불림 (메뉴 갱신용)
// 돌려주는 값: YES 면 업데이트하려고 곧 꺼지는 중 (엔진을 켜지 말 것)
BOOL updater_start(BOOL (*auto_on)(void), void (^changed)(void));
// 메뉴 "업데이트 확인…": 결과를 창으로 알려 주고, 새 버전이 있으면 설치할지 물어봄
void updater_check_now(void);
// 받아 둔 새 버전 (없으면 nil)
NSString *updater_ready_version(void);
// 메뉴 "업데이트 설치": 받아 둔 새 버전으로 바꿔 끼우고 다시 켬
void updater_install_now(void);
// 앱이 꺼질 때 부름: 받아 둔 새 버전이 있으면 꺼진 뒤 바꿔 끼움 (다시 켜지는 않음 → 다음에 켜면 새 버전)
void updater_on_quit(void);
// 지금 버전 (Info.plist 의 CFBundleShortVersionString)
NSString *updater_version(void);
