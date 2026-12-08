// Mission Slider 엔진 — app.m 에서 쓰는 함수
#pragma once
#include <stdbool.h>
void engine_init(const char *confPath);   // 설정 파일 경로를 정하고 준비
bool engine_try_start(void);              // 탭 시작. 손쉬운 사용 권한이 없으면 false
bool engine_running(void);                // 탭이 돌고 있으면 true
