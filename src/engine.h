// Mission Slider 엔진 — app.m 에서 쓰는 함수
#pragma once
#include <stdbool.h>
void engine_init(const char *confPath);   // 설정 파일 경로를 정하고 준비
bool engine_try_start(void);              // 탭 시작. 손쉬운 사용 권한이 없으면 false
bool engine_running(void);                // 탭이 돌고 있으면 true
// 앱 누르면 그 데스크탑으로 빠르게(app_switch): 앱이 켜질 때마다 메인 스레드에서 부름 (일은 뒤에서 함).
// 설정 app_switch = on 이고, 그 앱 창이 전부 지금 화면의 다른 데스크탑에 있으면 Ctrl+숫자처럼 넘김
void engine_app_activated(int pid);
// 앱이 가려지거나(Cmd+H) 꺼졌을 때 부름. 그 바로 앞뒤에 macOS 가 대신 켠 앱으로는 안 넘김
void engine_app_gone(void);
// 앱 눌러 이동으로 넘김 신호를 보낸 직후 부를 함수 (메인 스레드가 아닌 곳에서 불림)
void engine_set_app_jumped(void (*cb)(int pid));
// 그 앱 창이 다른 모니터에 있거나 칸을 몰라서 우리가 못 넘길 때 부를 함수 (메인 스레드가 아닌 곳에서 불림).
// 앱 쪽에서 시스템 설정을 잠깐 켜고 macOS 가 넘기게 함
void engine_set_app_handoff(void (*cb)(int pid));
// 데스크탑이 바뀔 때마다 메인 스레드에서 부름 (바뀐 직후 켜진 앱은 앱 눌러 이동에서 뺌)
void engine_space_changed(void);
// 메뉴 막대 아이콘용: 지금 데스크탑 순서(0부터)와 일반 데스크탑 수. 모르면 false
bool engine_desktop_pos(int *cur, int *count);
// 비밀번호 칸에서 단축키로 받은 키 (securekeys.m). wanted: 지금 설정에서 우리가 받는 Ctrl 조합이면 true
bool engine_key_wanted(int keycode);
void engine_key(int keycode);
bool engine_debug(void);
