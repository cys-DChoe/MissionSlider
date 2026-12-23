// 비밀번호 칸에 커서가 있을 때도 단축키가 되게 (securekeys.m)
#pragma once
void securekeys_start(void);   // 앱을 켤 때 한 번. 지난번에 비정상 종료됐으면 macOS 단축키부터 되돌림
void securekeys_poke(void);    // 앱이 켜지거나 데스크탑이 바뀐 직후 부름 (바로 다시 봄)
void securekeys_stop(void);    // 앱을 끝내기 전에 부름 (macOS 단축키를 되돌림)
