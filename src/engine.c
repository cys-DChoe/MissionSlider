// Mission Slider 엔진 — 앱 안에서 돌면서 Ctrl+←/→, Ctrl+숫자 를 직접 받아 데스크탑을 바로 넘김 (macOS 27용)
// 손쉬운 사용 권한이 필요함 (Mission Slider.app 에 줌)
// 원리: 아주 빠른 트랙패드 스와이프를 흉내 낸 이벤트를 보냄.
// 이벤트 필드와 IOHID 데이터 구조는 joshuarli/iss (0BSD) 를 참고함.
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dispatch/dispatch.h>
#include <time.h>
#include <stdio.h>
#include <stdatomic.h>
#include <signal.h>
#include <sys/time.h>
#include <math.h>
#include <libproc.h>

// 로그 한 줄마다 앞에 시각(시:분:초.밀리초)을 붙임 — "느렸던 그때" 를 찾기 위해
#include <stdarg.h>
#include <limits.h>
#include <dlfcn.h>
// 한 줄을 다 만든 뒤 한 번에 씀 (여러 스레드가 동시에 찍어도 줄이 섞이지 않게)
static void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_line(const char *fmt, ...) {
    char buf[1024]; struct timeval tv; gettimeofday(&tv, NULL); struct tm tm; localtime_r(&tv.tv_sec, &tm);
    int k = snprintf(buf, sizeof buf, "%02d-%02d %02d:%02d:%02d.%03d ", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(tv.tv_usec / 1000));
    va_list ap; va_start(ap, fmt); vsnprintf(buf + k, sizeof buf - (size_t)k, fmt, ap); va_end(ap);
    fputs(buf, stderr);
}
#define LOG(...) log_line(__VA_ARGS__)

enum { F_TYPE = 55, F_HIDTYPE = 110, F_MOTION = 123, F_PROGRESS = 124, F_POSX = 125, F_POSY = 126,
       F_VELX = 129, F_VELY = 130, F_PHASE = 132, F_PHASE2 = 134, F_ZOOMY = 138, F_SRC = 169,
       F_MASK = 115, F_RAW = 4205 };
enum { GESTURE = 29, DOCK = 30, DOCKSWIPE = 23, BEGAN = 1, CHANGED = 2, ENDED = 4 };

#pragma pack(push, 1)
typedef struct { uint32_t size, type, options; uint8_t depth, reserved[3]; } Base;
typedef struct { Base b; int32_t px, py, pz; uint32_t mask; uint16_t motion, flavor; int32_t progress; } Fluid;
typedef struct { Base b; int32_t vx, vy, vz; } Velocity;
typedef struct { uint64_t ts, sender; uint32_t options, attrlen, count; } Header;
#pragma pack(pop)

static int32_t fx(double v) { int32_t f = (int32_t)(v * 65536.0); return (f == 0 && v != 0) ? (v > 0 ? 1 : -1) : f; }

static CGEventRef augment(CGEventRef ev) {
    int64_t phase = CGEventGetIntegerValueField(ev, F_PHASE);
    double vx = CGEventGetDoubleValueField(ev, F_VELX), vy = CGEventGetDoubleValueField(ev, F_VELY);
    bool vel = vx != 0 || vy != 0 || phase == ENDED;
    size_t plen = sizeof(Header) + sizeof(Fluid) + (vel ? sizeof(Velocity) : 0);
    uint8_t *p = calloc(1, plen);
    Header *h = (Header *)p; uint64_t ts = CGEventGetTimestamp(ev);
    h->ts = ts ? ts : mach_absolute_time(); h->count = vel ? 2 : 1;
    Fluid *f = (Fluid *)(p + sizeof(Header));
    f->b.size = sizeof(Fluid); f->b.type = 23; f->b.options = (uint32_t)((phase & 0xFF) << 24);
    f->px = fx(CGEventGetDoubleValueField(ev, F_POSX)); f->py = fx(CGEventGetDoubleValueField(ev, F_POSY));
    f->mask = (uint32_t)CGEventGetIntegerValueField(ev, F_MASK);
    f->motion = (uint16_t)CGEventGetIntegerValueField(ev, F_MOTION); f->flavor = 3;
    f->progress = fx(CGEventGetDoubleValueField(ev, F_PROGRESS));
    if (vel) { Velocity *v = (Velocity *)(p + sizeof(Header) + sizeof(Fluid));
               v->b.size = sizeof(Velocity); v->b.type = 9; v->b.depth = 1; v->vx = fx(vx); v->vy = fx(vy); }
    CFDataRef d = CGEventCreateData(kCFAllocatorDefault, ev);
    const uint8_t *b = CFDataGetBytePtr(d); CFIndex n = CFDataGetLength(d);
    CGEventRef out = NULL;
    if (n >= 4 && b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 2) {
        size_t nn = (size_t)n + 4 + plen; uint8_t *nb = malloc(nn);
        memcpy(nb, b, n);
        nb[n] = (uint8_t)(plen >> 8); nb[n + 1] = (uint8_t)plen;
        nb[n + 2] = (uint8_t)(F_RAW >> 8); nb[n + 3] = (uint8_t)F_RAW;
        memcpy(nb + n + 4, p, plen);
        CFDataRef nd = CFDataCreate(kCFAllocatorDefault, nb, (CFIndex)nn);
        out = CGEventCreateFromData(kCFAllocatorDefault, nd);
        CFRelease(nd); free(nb);
    }
    CFRelease(d); free(p);
    return out;
}


// 지금 데스크탑이 맨 끝이면 그 방향으로는 안 보냄 (안 그러면 검은 화면이 보임)
extern int CGSMainConnectionID(void);
extern uint64_t CGSGetActiveSpace(int cid);
extern AXError _AXUIElementGetWindow(AXUIElementRef el, CGWindowID *wid);   // AX 창 → 창 번호 (읽기만)
extern CFArrayRef CGSCopyManagedDisplaySpaces(int cid);
static uint64_t num(CFDictionaryRef d, const char *k) {
    CFStringRef key = CFStringCreateWithCString(NULL, k, kCFStringEncodingUTF8);
    CFNumberRef n = CFDictionaryGetValue(d, key); CFRelease(key);
    uint64_t v = 0; if (n) CFNumberGetValue(n, kCFNumberSInt64Type, &v); return v;
}
// 애니메이션 중에는 macOS 가 알려 주는 번호가 늦게 바뀜.
// 그래서 1초 안에 내가 보낸 이동이 있으면, 그 이동이 끝난 뒤의 위치(예상 위치)로 판단함.
static CFIndex gPredIdx = -1, gPredCount = 0; static double gPredTime = 0;
static double now_s(void) { return (double)clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1e9; }
// 지금 위치(idx), 전체 칸 수(n), 일반 데스크탑들의 칸 위치(desk[], nd 개)를 구함
static bool space_state(CFIndex *idxOut, CFIndex *nOut, CFIndex *desk, int *nd) {
    int cid = CGSMainConnectionID(); uint64_t cur = CGSGetActiveSpace(cid);
    CFArrayRef displays = CGSCopyManagedDisplaySpaces(cid); if (!displays) return false;
    CFIndex idx = -1, n = 0; int k = 0;
    CFStringRef kSpaces = CFSTR("Spaces");
    for (CFIndex i = 0; i < CFArrayGetCount(displays) && idx < 0; i++) {
        CFArrayRef spaces = CFDictionaryGetValue(CFArrayGetValueAtIndex(displays, i), kSpaces);
        if (!spaces) continue;
        CFIndex cnt = CFArrayGetCount(spaces); k = 0;
        for (CFIndex j = 0; j < cnt; j++) {
            CFDictionaryRef sp = CFArrayGetValueAtIndex(spaces, j);
            if (num(sp, "ManagedSpaceID") == cur) { idx = j; n = cnt; }
            if (num(sp, "type") == 0 && k < 16) desk[k++] = j;   // 0 = 일반 데스크탑 (전체 화면 앱 칸은 건너뜀)
        }
    }
    CFRelease(displays);
    if (idx < 0) return false;
    if (gPredIdx >= 0 && now_s() - gPredTime < 1.0 && gPredCount == n) idx = gPredIdx;   // 아직 애니메이션 중
    *idxOut = idx; *nOut = n; *nd = k;
    return true;
}
static double gPush = 0.001, gVel = 9999.0;
// macOS 27 Dock 은 보낸 방향 부호를 '자연스러운 스크롤' 설정에 맞춰 뒤집어서 읽음.
// 그래서 그 설정이 켜져 있으면 부호를 한 번 더 뒤집어서, 시스템 설정과 상관없이 키 방향이 같게 함.
static double gNat = 1.0;
// macOS 27 이상은 IOHID 데이터를 붙인 새 방식, 15~26(Sequoia, Tahoe)은 붙이지 않는 예전 방식.
// Sequoia 용 dmg 는 -DMS_LEGACY 로 빌드함 (InstantSpaceSwitcher 의 예전 방식과 같음)
#ifdef MS_LEGACY
static const bool gModern = false;
#else
static const bool gModern = true;
#endif
static void refresh_natural(void) {
    CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
    Boolean valid = false;
    Boolean nat = CFPreferencesGetAppBooleanValue(CFSTR("com.apple.swipescrolldirection"), kCFPreferencesAnyApplication, &valid);
    gNat = (gModern && valid && nat) ? -1.0 : 1.0;          // 예전 방식은 뒤집지 않음
}
// 예전 방식: 필드만 채워서 그대로 보냄 (IOHID 데이터, 짝 이벤트 없음). 오른쪽 +, 왼쪽 -
static CGEventRef make_legacy(int phase, bool right, int motion, double prog, double vel) {
    double sg = right ? 1.0 : -1.0;
    CGEventRef ev = CGEventCreate(NULL);
    CGEventSetIntegerValueField(ev, F_TYPE, DOCK);
    CGEventSetIntegerValueField(ev, F_HIDTYPE, DOCKSWIPE);
    CGEventSetIntegerValueField(ev, F_PHASE, phase);
    CGEventSetDoubleValueField(ev, F_PROGRESS, prog * sg);
    CGEventSetIntegerValueField(ev, F_MOTION, motion);
    CGEventSetDoubleValueField(ev, F_VELX, vel * sg);
    CGEventSetDoubleValueField(ev, F_VELY, vel * sg);
    return ev;
}
static CGEventRef make(int phase, bool right) {
    if (!gModern) return make_legacy(phase, right, 1, phase == BEGAN ? 0.000016 : gPush, phase == ENDED ? gVel : 0.0);
    CGEventRef ev = CGEventCreate(NULL);
    CGEventSetIntegerValueField(ev, F_TYPE, DOCK);
    CGEventSetIntegerValueField(ev, F_HIDTYPE, DOCKSWIPE);
    CGEventSetIntegerValueField(ev, F_PHASE, phase);
    // 오른쪽은 +, 왼쪽은 - (macOS 27에서 직접 확인함)
    double pr = (phase == BEGAN) ? 0.0 : gPush;   // 즉시: 0.001, 슬라이드: 0.3 정도
    CGEventSetDoubleValueField(ev, F_PROGRESS, (right ? pr : -pr) * gNat);
    CGEventSetIntegerValueField(ev, F_MOTION, 1);
    CGEventSetIntegerValueField(ev, F_PHASE2, phase);
    CGEventSetDoubleValueField(ev, F_ZOOMY, 3.0);
    CGEventSetDoubleValueField(ev, F_SRC, (double)mach_absolute_time());
    CGEventSetDoubleValueField(ev, F_POSX, 0.1);
    if (phase == ENDED) CGEventSetDoubleValueField(ev, F_VELX, (right ? gVel : -gVel) * gNat);
    CGEventRef a = augment(ev); CFRelease(ev);
    return a;
}


// 설정 파일 (~/Library/Application Support/Mission Slider/config.conf) — 키 누를 때마다 읽어서 바로 적용
static char gConf[1024];
static int gKeys = 10, gReverse = 0;   // 설정의 keys: 이 번호까지 Ctrl+숫자를 항상 받음 (설정 읽을 때마다 갱신)
typedef struct { int mode; double speed, slide_speed, slide_push, jump_gap; int jump; double fast_gap; int keys; int reverse; int enabled; int trackpad; int mc; double mc_sign, mc_speed, mc_push; int drag_switch; int app_switch; int move_window; } Conf;   // mode: 0 instant, 2 slide / jump: 0 step, 1 oneshot, 2 fast
static Conf read_conf(void) {
    Conf c = { 0, 40.0, 35.0, 0.3, 100.0, 2, 5.0, 10, 0, 1, 0, 0, 1.0, 40.0, 0.3, 1, 0 };
    FILE *f = fopen(gConf, "r"); if (!f) return c;
    char line[256], w[64];
    while (fgets(line, sizeof line, f)) {
        char *p = line; while (*p == ' ' || *p == '\t') p++;
        if (*p == '#') continue;
        double x;
        if (sscanf(p, "speed = %lf", &x) == 1 || sscanf(p, "speed=%lf", &x) == 1) c.speed = x;
        if (sscanf(p, "slide_speed = %lf", &x) == 1 || sscanf(p, "slide_speed=%lf", &x) == 1) c.slide_speed = x;
        if (sscanf(p, "slide_push = %lf", &x) == 1 || sscanf(p, "slide_push=%lf", &x) == 1) c.slide_push = x;
        if (sscanf(p, "jump_gap = %lf", &x) == 1 || sscanf(p, "jump_gap=%lf", &x) == 1) c.jump_gap = x;
        if (sscanf(p, "jump_mode = %63s", w) == 1 || sscanf(p, "jump_mode=%63s", w) == 1) c.jump = strcmp(w, "step") == 0 ? 0 : strcmp(w, "oneshot") == 0 ? 1 : 2;
        if (sscanf(p, "mission_control = %63s", w) == 1 || sscanf(p, "mission_control=%63s", w) == 1)
            c.mc = strcmp(w, "on") == 0 || strcmp(w, "true") == 0 || strcmp(w, "1") == 0;
        if (sscanf(p, "mc_sign = %lf", &x) == 1 || sscanf(p, "mc_sign=%lf", &x) == 1) c.mc_sign = x;
        if (sscanf(p, "mc_push = %lf", &x) == 1 || sscanf(p, "mc_push=%lf", &x) == 1) c.mc_push = x;
        if (sscanf(p, "mc_speed = %lf", &x) == 1 || sscanf(p, "mc_speed=%lf", &x) == 1) c.mc_speed = x;
        if (sscanf(p, "trackpad = %63s", w) == 1 || sscanf(p, "trackpad=%63s", w) == 1)
            c.trackpad = strcmp(w, "on") == 0 || strcmp(w, "true") == 0 || strcmp(w, "1") == 0;
        if (sscanf(p, "enabled = %63s", w) == 1 || sscanf(p, "enabled=%63s", w) == 1)
            c.enabled = !(strcmp(w, "off") == 0 || strcmp(w, "false") == 0 || strcmp(w, "0") == 0);
        if (sscanf(p, "reverse = %63s", w) == 1 || sscanf(p, "reverse=%63s", w) == 1)
            c.reverse = strcmp(w, "on") == 0 || strcmp(w, "true") == 0 || strcmp(w, "1") == 0;
        if (sscanf(p, "keys = %lf", &x) == 1 || sscanf(p, "keys=%lf", &x) == 1) c.keys = (int)x;
        if (sscanf(p, "drag_switch = %63s", w) == 1 || sscanf(p, "drag_switch=%63s", w) == 1)
            c.drag_switch = !(strcmp(w, "off") == 0 || strcmp(w, "false") == 0 || strcmp(w, "0") == 0);
        if (sscanf(p, "app_switch = %63s", w) == 1 || sscanf(p, "app_switch=%63s", w) == 1)
            c.app_switch = strcmp(w, "on") == 0 || strcmp(w, "true") == 0 || strcmp(w, "1") == 0;
        if (sscanf(p, "move_window = %63s", w) == 1 || sscanf(p, "move_window=%63s", w) == 1)
            c.move_window = strcmp(w, "on") == 0 || strcmp(w, "true") == 0 || strcmp(w, "1") == 0;
        if (sscanf(p, "fast_gap = %lf", &x) == 1 || sscanf(p, "fast_gap=%lf", &x) == 1) c.fast_gap = x;
        if (sscanf(p, "mode = %63s", w) == 1 || sscanf(p, "mode=%63s", w) == 1)
            c.mode = strcmp(w, "instant") == 0 ? 0 : 2;   // 예전 animation 값은 slide 로 처리
    }
    fclose(f); gKeys = c.keys; gReverse = c.reverse; refresh_natural(); return c;
}

static _Atomic int gMoveSeen = 0; static _Atomic uint64_t gMoveFlags = 0;   // 기록용: 우리 '누름' 신호가 실제로 돌아온 수와 그때 수식키
#define MOVE_TAG 0x4D534D56    // 우리가 만든 마우스 신호 표시 (창 보내기) → 창 끌기·Dock 누름 판단에서 뺌
static CFMachPortRef gTap;
static dispatch_queue_t gQueue;

// 이벤트 3개를 미리 다 만든 뒤, 5ms 간격으로 보냄 (4ms 이하는 Dock 이 끝까지 안 넘김)
// 우리가 보낸 스와이프도 탭으로 다시 들어옴 (macOS 27 에선 진짜 트랙패드랑 구분이 안 됨).
// 그래서 보낸 개수를 세어 두고 그만큼은 그냥 통과시킴.
static atomic_int gOwn = 0;
static _Atomic double gLastPost = 0;
static _Atomic double gLastOwnSwitch = 0;                     // 우리가 마지막으로 넘김 신호를 보낸 때 (앱 눌러 이동이 따라 움직이지 않게)
static void send3(bool right) {
    const int phases[3] = { BEGAN, CHANGED, ENDED };
    CGEventRef ev[3];
    for (int i = 0; i < 3; i++) ev[i] = make(phases[i], right);
    gLastOwnSwitch = now_s();
    for (int i = 0; i < 3; i++) {
        if (!ev[i]) continue;
        if (i) usleep(5000);
        if (!gModern) { CGEventPost(kCGSessionEventTap, ev[i]); CFRelease(ev[i]); continue; }
        CGEventRef c = CGEventCreate(NULL); CGEventSetIntegerValueField(c, F_TYPE, GESTURE);
        atomic_fetch_add(&gOwn, 2); gLastPost = now_s();
        CGEventPost(kCGSessionEventTap, ev[i]); CGEventPost(kCGSessionEventTap, c);
        CFRelease(ev[i]); CFRelease(c);
    }
}

// slide_speed → 슬라이드에 걸리는 시간(초). 메뉴 슬라이더(app.m)와 같은 표 — 영상으로 잰 값
static double slide_time(double v) {
    static const double kT[] = { 0.09, 0.12, 0.15, 0.16, 0.23, 0.32, 0.36, 0.41, 0.44, 0.50 };
    static const double kV[] = { 43,   41,   40.3, 40,   35,   30,   25,   20,   15,   10   };
    if (v >= kV[0]) return kT[0];
    for (int i = 1; i < 10; i++) if (v >= kV[i]) return kT[i-1] + (kT[i] - kT[i-1]) * (kV[i-1] - v) / (kV[i-1] - kV[i]);
    return kT[9];
}
// 마지막으로 보낸 슬라이드가 화면에서 끝나는 시각. 이 전에 또 보내야 하면 즉시로 넘김
// (애니메이션 도중에 새 스와이프가 들어오면 Dock 이 앞 애니메이션을 끌고 가서 기본 속도처럼 느려 보였음)
static _Atomic double gBusyUntil = 0;                        // gQueue 가 쓰고 gAppQ 도 읽음
static void mark_slide(double vel) { gBusyUntil = now_s() + slide_time(vel) + 0.05; }

// ───────────── 좌우 이동은 전부 한 길로 (nav) ─────────────
// [전에 생기던 문제]
//  · Dock 은 Mission Control 이 닫히는 중이거나 앞 신호를 처리하는 중(약 30ms)에 온 넘김 신호를 그냥 버림.
//  · Ctrl+←/→·트랙패드는 신호를 보내 놓고 먹었는지 안 보고 '갔을 것'(예상 위치)으로 다음을 계산했음
//    → 한 번 버려지면 그 뒤 위치 계산이 전부 어긋나서 엉뚱한 쪽으로 가거나, 애니메이션끼리 부딪히거나, 끝 칸에서 막힘.
//  · 애니메이션 중에 새 신호를 겹쳐 보내면 Dock 이 앞 애니메이션을 붙잡아서 느리고 덜컹거림.
// [설계]
//  1. ←/→(키·트랙패드·창 끌기)는 누른 즉시 슬라이드를 보냄 (nav_step 설명). 쌓아 두지 않음.
//     Ctrl+숫자·앱 누르기·Mission Control 칸 누르기와 Mission Control 직후의 ←/→ 는 '목표 칸'을 정하고 아래 nav_drive 가 감.
//  2. nav_drive 하나가 진짜 위치(macOS 가 알려 주는 값)에서 목표까지 신호를 보냄. 예상 위치로 계산하지 않음.
//  3. 신호를 보낸 뒤에는 그 신호가 먹었는지(칸이 실제로 바뀌었는지) 본 다음에만 다음 신호를 보냄.
//     정해진 시간(즉시 0.08초, 슬라이드는 걸리는 시간 + 0.12초) 안에 안 바뀌면 안 먹은 것 → 진짜 위치에서 다시 보냄.
//  4. Mission Control 을 막 열었거나 닫았으면, 신호가 먹기 시작하는 때(gMcOkMs, 써 보며 맞춤)까지만 기다렸다 보냄.
//  5. 새 입력이 들어오면(gGen 이 바뀜) 진행 중이던 이동은 그 자리에서 멈추고, 새 입력이 진짜 위치에서 이어 감.
// 전부 gQueue 에서만 돎. 메인 스레드와 gQueue 가 둘 다 gGen 을 올려서 atomic.
static _Atomic uint64_t gGen = 0;
static _Atomic double gKeyAt = 0;                         // 마지막 키·스와이프를 받은 때 (debug: 누르고 신호까지 걸린 시간)
static bool gDebug;                                       // (아래에서 정의) debug = on
static int overlay_state(void);
static _Atomic double gLastSpaceChange;                   // (아래에서 정의) 마지막으로 데스크탑이 바뀌었다는 알림이 온 때
// 로그용 이름: 일반 데스크탑은 "Ctrl+N", 전체 화면 칸(desktop <= 0)은 "칸 N"
static const char *jname(int desktop, char *buf, size_t n) {
    if (desktop > 0) snprintf(buf, n, "Ctrl+%d", desktop % 10); else snprintf(buf, n, "칸 %d", -desktop);
    return buf;
}
// 진짜 위치(예상 위치 말고 macOS 가 알려 주는 값)
static bool space_real(CFIndex *idx, CFIndex *n, CFIndex *desk, int *nd) {
    double keep = gPredTime; gPredTime = 0;
    bool ok = space_state(idx, n, desk, nd);
    gPredTime = keep;
    return ok;
}
static CFIndex real_idx(void) { CFIndex idx, n, desk[16]; int nd; return space_real(&idx, &n, desk, &nd) ? idx : -1; }

#define NAV_WIN_INSTANT 0.08      // 즉시 신호가 먹는 데 걸리는 시간 한도 (평소 20~35ms)
// 슬라이드가 먹었는지 판단하는 한도: 걸리는 시간 + 이만큼. 지금 칸 번호(CGSGetActiveSpace)는 슬라이드가 끝나고도
// 0.14초쯤 뒤에야 바뀜(0.15초 슬라이드 → 0.29초). 한도를 짧게 잡았더니 느린 슬라이드(0.25초 이상)에선 먹은 신호를
// '안 먹음'으로 보고 다시 보내서, 그게 돌던 애니메이션을 붙잡아 계속 처음부터 다시 돌고(한 번 눌렀는데 계속 감) 칸 번호는 끝내 안 바뀌었음.
// → 넉넉히 잡고, 데스크탑이 바뀌었다는 알림(슬라이드 끝 무렵에 옴)이 오면 그걸로도 먹은 걸로 봄
#define NAV_WIN_SLIDE   0.6
#define NAV_WIN_MC      0.6       // Mission Control 직후에 보낸 슬라이드도 같게. 짧게 잡았더니(0.3·0.45) 느린 슬라이드에서 먹은 걸
                                  // '버려짐'으로 보고 한 칸 더 보내서, 한 칸 갈 때 끝 칸 너머로 밀려 덜컹거렸음
                                  // (로그: Mission Control 에서 옆 칸 누름 → 0.77초에 '버려짐' 판단 → 다시 보냄 → 바로 그때 첫 신호가 도착)
#define MC_OK_MAX       700       // 막히는 시간을 이보다 길게 배우지 않음 (잘못 본 '버려짐' 때문에 1.1초까지 늘었던 적 있음)
#define NAV_MAX_MISS    5         // 한 이동에서 신호가 이만큼 안 먹으면 그만둠 (잠금 화면 등)
#define NAV_LATE_MS     1000      // 도착 뒤 한 번 더 보는 때
static CFIndex gNavTarget = -1;                           // 가고 있는 칸 (-1 = 없음)
static uint64_t gNavGen = 0;                              // 그 목표를 정한 입력
static double gNavSetAt = 0;
static char gNavName[24] = "";                            // 로그용 이름 ("Ctrl+3", "→" ...)
static bool gNavQuiet = false;                            // ←/→ 한 칸 넘기기는 debug 일 때만 기록
static uint64_t gNavCntGen = 0; static int gNavSends = 0, gNavMiss = 0; static CFIndex gNavDist0 = 0;   // 이번 이동에서 보낸 수·안 먹은 수·처음 거리
// 마지막으로 보낸 신호 (결과를 아직 안 본 것). gSentWant < 0 이면 없음
static CFIndex gSentFrom = -1, gSentWant = -1; static uint64_t gSentSpace = 0; static double gSentAt = 0, gSentWin = 0, gSentStart = 0, gSentSlideT = 0; static bool gSentSlide = false; static int gSentDir = 0;
static bool gNavInstant = false;                          // Mission Control 안에서 칸 누름: 중간 칸은 즉시, 마지막 칸은 슬라이드를 보내고 안 기다림 (mcc_act 가 닫음)
static bool gNavSeq = false;                              // ←/→ 로 쌓은 이동: 한 칸씩 슬라이드로 (Ctrl+숫자처럼 중간 칸을 즉시로 건너뛰지 않음)
// Mission Control 을 막 열었거나 닫은 직후: macOS 는 약 0.5초 동안 넘김 신호를 버림 (그 뒤에야 받음).
//   재 본 값(닫기 신호 뒤, 11번): 0.44~0.48초에 보낸 건 전부 버려지고 0.46~0.55초부터 먹음.
//   닫는 속도(mc_speed)를 40·60·100·9999 로 바꿔도 똑같았음 → 닫는 애니메이션 길이와 상관없는 macOS 쪽 고정 시간이라 못 줄임.
//   (위쪽 데스크탑 줄 창(층 14)이 0.47~0.57초에 사라지는데, 그보다 먼저 먹기도 해서 그걸 기다리는 건 더 느림)
//   연 직후도 같음 (0.22초엔 버려지고 0.53초엔 먹음).
// 그래서 시간으로 맞춤: 먹는다고 확인된 가장 이른 때(gMcOkMs)까지만 기다렸다가 평소처럼 설정한 방식(슬라이드)으로 보냄.
//   이미 그때가 지났으면 안 기다림. 그때 보냈는데 버려지면 gMcOkMs 를 늦춤 (앱이 켜져 있는 동안 기억).
//   즉시 신호로 계속 찔러 보면 평균 0.03초쯤 더 일찍 넘어가지만 애니메이션 없이 넘어가서 안 씀.
//   해 봤는데 안 된 것: 닫을 때만 '동작 줄이기'를 앱에서 켜기(WindowManager 가 반영 안 함),
//   비공개 함수로 데스크탑을 바로 바꾸기(CGSManagedDisplaySetCurrentSpace — 화면이 깨짐).
static _Atomic double gMcMovedAt = -1000;                 // 열기·닫기 신호를 보낸 때
static int gMcKind = 0;                                   // 0 닫음, 1 엶
static bool gMcLock = false;                              // 그 뒤 아직 신호가 먹은 적 없음
static double gMcOkMs[2] = { 500, 500 }, gMcFailMs[2] = { 476, 220 };   // 열기는 0.22초 버려짐·0.5초 먹음만 확인됨 → 써 보며 좁힘   // 먹은 가장 이른 때 / 버려진 가장 늦은 때 (신호 뒤 ms)
static double gSentMcAge = -1;                            // 마지막 신호: 열기·닫기 뒤 몇 초 만에 보냈는지 (아니면 -1)
static void mc_mark(int kind) { gMcMovedAt = now_s(); gMcKind = kind; gMcLock = true; }

// 신호 하나: from → want 로. slide 면 설정한 슬라이드로(vel = 손 뗄 때 속도), 아니면 애니메이션 없이 즉시
static void nav_send(CFIndex from, CFIndex want, CFIndex n, bool slide, double vel, Conf c) {
    CFIndex d = labs((long)(want - from));
    gPush = (double)(d - 1) + (slide ? c.slide_push : 0.001); gVel = slide ? vel : 9999.0;
    gSentSpace = CGSGetActiveSpace(CGSMainConnectionID());
    double mcAge = now_s() - gMcMovedAt;
    gSentMcAge = (gMcLock && mcAge >= 0 && mcAge < 1.5) ? mcAge : -1;
    gSentStart = now_s();
    if (gDebug && gSentStart - gKeyAt < 2) LOG("  신호 보냄 %ld → %ld (누르고 %.0fms)\n", (long)from, (long)want, (gSentStart - gKeyAt) * 1000);
    send3(want > from);
    gSentFrom = from; gSentWant = want; gSentAt = now_s(); gSentSlide = slide; gSentDir = want > from ? 1 : -1; gSentSlideT = slide ? slide_time(c.slide_speed) : 0;
    gSentWin = slide ? slide_time(c.slide_speed) + (gSentMcAge >= 0 ? NAV_WIN_MC : NAV_WIN_SLIDE) : NAV_WIN_INSTANT;
    if (slide) mark_slide(c.slide_speed);
    gPredIdx = want; gPredCount = n; gPredTime = gSentAt;   // 다른 곳(앱 누르기 등)이 보는 예상 위치
}
// 마지막으로 보낸 신호의 결과: 먹었으면 1, 한도(gSentWin)가 지나도 그대로면 0 (= 안 먹음).
// gen 이 바뀌면(새 입력) 결과를 남겨 둔 채 -1 → 새 입력 쪽이 이어서 봄
static int nav_await(uint64_t gen) {
    int cid = CGSMainConnectionID();
    // 알림은 슬라이드가 거의 끝날 때 옴 → 보낸 직후에 온 알림은 앞 이동 것 (로그: 앞 이동 알림이 5ms 뒤에 와서 먹은 걸로 착각함)
    #define NAV_NOTIFIED (gSentSlide && gLastSpaceChange > gSentStart + gSentSlideT * 0.5)
    while (CGSGetActiveSpace(cid) == gSentSpace && !NAV_NOTIFIED && now_s() - gSentAt < gSentWin && gen == gGen) usleep(2000);
    bool notified = NAV_NOTIFIED;
    // 알림이 먼저 오면 칸 번호가 바뀔 때까지 조금 더 기다림 (바뀌기 전에 다음 신호를 보내면 버려질 수 있음)
    double tn = now_s();
    while (notified && CGSGetActiveSpace(cid) == gSentSpace && now_s() - tn < 0.4 && gen == gGen) usleep(2000);
    #undef NAV_NOTIFIED
    bool ok = notified || CGSGetActiveSpace(cid) != gSentSpace;
    if (!ok && gen != gGen && now_s() - gSentAt < gSentWin) return -1;
    if (!ok && gSentSlide) {                                  // 다시 보내기 전에 조금 더 봄: 늦게 먹은 신호에 한 칸 더 보내면 끝 칸 너머로 밀림
        double t2 = now_s();
        while (CGSGetActiveSpace(cid) == gSentSpace && !(gLastSpaceChange > gSentStart + gSentSlideT * 0.5) && now_s() - t2 < 0.15) usleep(2000);
        ok = CGSGetActiveSpace(cid) != gSentSpace || gLastSpaceChange > gSentStart + gSentSlideT * 0.5;
        if (ok) LOG("%s: 늦게 먹음 (%.0fms) — 다시 보내지 않음\n", gNavName, (now_s() - gSentAt) * 1000);
    }
    double ms = (now_s() - gSentAt) * 1000;
    if (ok) {
        if (CGSGetActiveSpace(cid) != gSentSpace) gBusyUntil = 0;   // 칸 번호가 바뀌었으면 화면의 슬라이드도 끝남
        if (gDebug) LOG("  신호 먹음 (%.0fms 뒤 %s)\n", ms, CGSGetActiveSpace(cid) != gSentSpace ? "바뀜" : "알림만 옴");
        if (gSentMcAge >= 0) {                                // Mission Control 을 열거나 닫은 뒤 처음 먹은 신호
            double a = gSentMcAge * 1000; int k = gMcKind;
            if (a < gMcOkMs[k]) gMcOkMs[k] = a;
            if (gDebug) LOG("  Mission Control %s %.0fms 뒤에 보낸 신호가 먹음 (먹은 가장 이른 때 %.0fms, 버려진 가장 늦은 때 %.0fms)\n",
                            k ? "열고" : "닫고", a, gMcOkMs[k], gMcFailMs[k]);
            gMcLock = false;
        }
    } else if (gSentMcAge >= 0) {                             // 애니메이션 중이라 버려진 것 (실패로 안 셈)
        double a = gSentMcAge * 1000; int k = gMcKind;
        if (a < MC_OK_MAX) {
            if (a > gMcFailMs[k]) gMcFailMs[k] = a;
            if (gMcOkMs[k] < a + 25) gMcOkMs[k] = a + 25;
            if (gMcOkMs[k] > MC_OK_MAX) gMcOkMs[k] = MC_OK_MAX;
        }
        gMcLock = true;                                       // 다시 보낼 땐 다시 그때까지 기다림
        LOG("%s: Mission Control %s %.0fms 뒤에 보낸 신호가 버려짐 → 다시 보냄 (다음부터 %.0fms 까지 기다림)\n",
            gNavName, k ? "열고" : "닫고", a, gMcOkMs[k]);
    } else {
        gNavMiss++;
        LOG("%s: 신호가 안 먹음 (%.0fms 기다려도 칸 %ld 그대로) → 다시 보냄\n", gNavName, ms, (long)gSentFrom);
    }
    gSentWant = -1; gPredTime = 0;
    return ok ? 1 : 0;
}
// 결과를 아직 안 본 신호가 있는지. 한참 전에 보낸 것(그 이동이 중간에 취소됨)은 버림 — 지금 칸과 비교해 봐야 뜻이 없음
static bool nav_pending(void) {
    if (gSentWant < 0) return false;
    if (now_s() - gSentAt < gSentWin + 0.5) return true;
    gSentWant = -1; gPredTime = 0;
    return false;
}
static void nav_drive(uint64_t gen);
static void nav_fire_and_forget(CFIndex t, double life);
static void nav_drive(uint64_t gen) {
    if (gNavCntGen != gen) { gNavCntGen = gen; gNavSends = 0; gNavMiss = 0; gNavDist0 = 0; }
    Conf c = read_conf();
    for (;;) {
        if (nav_pending()) {                                  // 앞 신호의 결과부터 봄 (다른 입력이 보낸 것이어도)
            int r = nav_await(gen);
            if (r < 0) return;                                // 새 입력이 들어옴 → 그쪽이 이어서 봄
            if (r > 0 && gNavSends && gNavDist0 > 1 && c.jump == 2 && !gNavSeq) usleep((useconds_t)(c.fast_gap * 1000));
        }
        if (gen != gGen) return;                              // 새 입력이 들어옴 → 그쪽이 진짜 위치에서 이어 감
        CFIndex idx, n, desk[16]; int nd;
        if (!space_real(&idx, &n, desk, &nd) || gNavTarget < 0) return;
        if (gNavTarget >= n) gNavTarget = n - 1;
        CFIndex target = gNavTarget;
        if (idx == target) {
            if (!gNavSends) { if (!gNavQuiet) LOG("%s 이미 그 칸 (%ld)\n", gNavName, (long)idx); return; }
            if (!gNavQuiet || gDebug) LOG("%s 도착 OK (칸 %ld)%s\n", gNavName, (long)target, gNavMiss ? " — 다시 보내서 맞춤" : "");
            // 한참 뒤 한 번 더 봄: 그사이 다른 이동(알림)이 없었는데 다른 칸이면 다시 보냄 (Mission Control 이 닫히며 밀린 경우 등)
            double arrived = now_s();
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NAV_LATE_MS * NSEC_PER_MSEC), gQueue, ^{
                if (gen != gGen || gNavTarget != target || gLastSpaceChange > arrived + 0.3) return;
                CFIndex r = real_idx();
                if (r == target || r < 0 || overlay_state() != 0) return;
                LOG("%s 도착한 뒤에 칸 %ld 에 가 있음 → 칸 %ld 로 다시 보냄\n", gNavName, (long)r, (long)target);
                nav_drive(gen);
            });
            return;
        }
        if (gNavMiss >= NAV_MAX_MISS || gNavSends > n + NAV_MAX_MISS + 4) {
            LOG("%s 목표 칸 %ld 인데 칸 %ld — 신호 %d번 중 %d번이 안 먹어서 그만둠\n", gNavName, (long)target, (long)idx, gNavSends, gNavMiss);
            gNavTarget = -1; return;
        }
        // Mission Control 을 막 열었거나 닫았으면: 신호가 먹기 시작하는 때까지만 기다림 (위 설명)
        if (gMcLock && now_s() - gMcMovedAt >= 1.5) gMcLock = false;
        if (gMcLock) {
            int k = gMcKind;
            double T = gMcOkMs[k]; if (T - gMcFailMs[k] > 40) T = (T + gMcFailMs[k]) / 2;   // 먹은 때와 버려진 때 사이가 넓으면 가운데에 보내 봄 (반씩 좁힘)
            double t0 = now_s();
            while ((now_s() - gMcMovedAt) * 1000 < T && gen == gGen) usleep(2000);
            if (gDebug && now_s() - t0 > 0.002) LOG("  Mission Control %s 중 → %.0fms 기다림 (신호 뒤 %.0fms 에 보냄)\n",
                                                    k ? "여는" : "닫는", (now_s() - t0) * 1000, (now_s() - gMcMovedAt) * 1000);
            if (gen != gGen) return;
        }
        CFIndex dist = labs((long)(target - idx)), next = idx + (target > idx ? 1 : -1);
        if (!gNavDist0) {
            gNavDist0 = dist;
            if (!gNavQuiet || gDebug) LOG("%s: 칸 %ld → %ld (%ld칸)\n", gNavName, (long)idx, (long)target, (long)dist);
        }
        // 앞 슬라이드가 끝날 때까지 기다림. 돌고 있는 슬라이드에 새 신호를 겹치면 Dock 이 앞 애니메이션을 붙잡아서
        // 덜컹거리거나, 예전엔 그때 즉시 신호로 보내서 순간이동처럼 보였음 → 슬라이드는 하나씩 끝까지 보이게
        while (now_s() < gBusyUntil && gen == gGen) usleep(2000);
        if (gen != gGen) return;
        bool slide = c.mode == 2;
        bool seq = (gNavSeq || c.jump == 0) && !gNavInstant;                    // ←/→ 로 쌓은 이동이나 step 모드: 한 칸씩 슬라이드
        gNavSends++;
        if (gMcLock && gNavSeq) {                             // Mission Control 직후 ←/→: 한 칸만 보내고 잠금을 풂 →
            nav_send(idx, next, n, slide, c.slide_speed, c);  // 그 뒤 입력은 쌓지 않고 바로 보내는 길로 감 (버려졌으면 nav_await 가 다시 잠금)
            gMcLock = false;
            continue;
        }
        if (dist > 1 && !seq && (c.jump == 2 || gNavInstant)) {   // fast(Ctrl+숫자): 중간 칸은 즉시 신호, 먹은 걸 보고 다음 걸 보냄 (루프 처음에서 기다림)
            nav_send(idx, next, n, false, 0, c);
            continue;
        }
        if (dist > 1 && !seq && c.jump == 1) {                // oneshot: 스와이프 하나로 거리만큼 밀어서 바로 목표로
            nav_send(idx, target, n, slide, c.slide_speed, c);
            continue;
        }
        // 한 칸: 설정한 방식으로. Ctrl+숫자로 여러 칸을 온 끝이면 칸 수만큼 빠르게 (한 칸 넘길 때처럼 짧게 보이게)
        nav_send(idx, next, n, slide, c.slide_speed * (double)(dist == 1 && !seq && c.jump == 2 && !gNavInstant ? gNavDist0 : 1), c);
        if (gNavInstant && dist == 1 && slide) {               // Mission Control 칸 누름: 슬라이드가 화면에서 끝나면 바로 닫음 (mcc_act)
            nav_fire_and_forget(target, slide_time(c.slide_speed) + 0.45);
            return;
        }
        continue;                                             // 루프 처음에서 먹었는지 봄 (새 입력이 오면 거기서 넘겨줌)
    }
}
// 돌고 있는 슬라이드가 화면에서 끝날 때까지 기다림 (새 입력이 오면 false). 슬라이드 도중에 거꾸로 가거나 여러 칸을 보내면
// Dock 이 그 순간 화면 위치에서 새로 계산해서, 예상한 칸과 어긋나 끝 칸 너머로 밀리기도 했음
// (로그: Ctrl+숫자를 슬라이드 중에 12번 → 칸이 한 번만 바뀌고 예상 위치와 달라짐 → 끝 칸에서 덜컹)
static bool nav_wait_slide(uint64_t gen) {
    while (now_s() < gBusyUntil && gen == gGen) usleep(2000);
    return gen == gGen;
}
// 보낸 슬라이드가 아직 도는 중인지 (gPredIdx = 그 슬라이드가 가는 칸).
// 화면에서 슬라이드가 도는 동안(gBusyUntil 전)은 늘 도는 중. 끝난 뒤엔 칸 번호가 아직 안 바뀌었으면(약 0.3초) 도는 중.
// (예상 칸과 지금 칸이 같으면 안 도는 걸로 봤더니, 출발 칸으로 되돌아가는 슬라이드 중에 누른 숫자가 '안 도는 중'으로 빠져서
//  앞 슬라이드가 끝나길 기다리다 다음 키에 취소되고를 반복함 — 로그: 연타하는 동안 신호를 거의 안 보냄)
static bool nav_inflight(CFIndex real, CFIndex n, double life) {
    if (gPredIdx < 0 || gPredCount != n || gPredTime <= 0 || now_s() - gPredTime >= life) return false;
    return now_s() < gBusyUntil || gPredIdx != real;
}
// 슬라이드 도중에 바로 보내도 되는지. macOS 트랙패드처럼: 같은 쪽으로 한 칸 더 → 가는 칸에서 한 칸 더 감,
// 반대쪽으로 출발한 칸까지 되돌아가기 → 출발한 칸으로 돌아감. 둘 다 Dock 이 이어받아 자연스럽게 감.
// 그 밖(여러 칸, 반대쪽으로 더 멀리)은 Dock 이 그 순간 화면 위치에서 계산해서 어긋나므로 슬라이드가 화면에서 끝난 뒤 보냄
static bool nav_blend_ok(CFIndex base, CFIndex target) {
    CFIndex d = target - base; int dir = d > 0 ? 1 : -1;
    if (labs((long)d) != 1) return false;
    if (dir == gSentDir) return true;
    return target == gSentFrom && labs((long)(base - gSentFrom)) == 1;
}
// 바로 보낸 신호: 결과를 기다려 다시 보내지 않음. 다 멈춘 뒤 예상 위치가 틀렸으면(신호가 버려짐) 버려서 다음 입력이 진짜 위치에서 시작하게
static void nav_fire_and_forget(CFIndex t, double life) {
    gSentWant = -1;
    double sent = gSentAt; char *name = strdup(gNavName);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)((life + 0.2) * 1e9)), gQueue, ^{
        if (gSentAt == sent) {                                // 그 뒤에 또 보냈으면 안 봄
            CFIndex r = real_idx();
            if (r != t) LOG("%s: 칸 %ld 로 보냈는데 칸 %ld 에 멈춤 (신호가 버려진 듯) → 예상 위치 버림\n", name, (long)t, (long)r);
            gPredTime = 0;
        }
        free(name);
    });
}
// ←/→ 한 칸 (키·트랙패드·창 끌기): 누른 즉시 슬라이드를 보냄. 쌓아 두거나 앞 슬라이드가 끝나길 기다리지 않음.
//   슬라이드가 도는 중이면 그 슬라이드가 가는 칸에서 한 칸 더 → Dock 이 돌던 애니메이션을 이어받아 자연스럽게 이어짐.
//   (1.4.2 는 쌓아 두고 앞 슬라이드가 끝난 뒤 하나씩 보내서, 느린 슬라이드에선 누를 때마다 늦게 반응했음.
//    그 전엔 도는 중에 즉시 신호로 보내서 순간이동처럼 보였음)
//   신호가 먹었는지 기다렸다 다시 보내지 않음 (느린 슬라이드는 칸 번호가 끝나고 0.3초 뒤에야 바뀌어서, 기다리면 늦고
//   잘못 다시 보내면 돌던 애니메이션을 붙잡아 계속 감). 대신 다 멈춘 뒤 예상 위치가 틀렸으면 버림.
//   Mission Control 을 막 닫은 직후만 예외: 그땐 버려지는 게 흔해서 nav_drive 로 확인하며 보냄.
// held: 키를 꾹 눌러서 반복으로 들어온 것 → 지금 슬라이드가 끝난 뒤에만 한 칸 더 (반복 간격이 짧아서 다 보내면 Dock 이 버림)
static void nav_step(uint64_t gen, bool right, bool held, const char *name) {
    Conf c = read_conf();
    CFIndex real, n, desk[16]; int nd;
    if (!space_real(&real, &n, desk, &nd)) return;
    double life = c.mode == 2 ? slide_time(c.slide_speed) + 0.45 : 0.15;   // 보낸 이동이 칸 번호에 드러나기까지
    bool moving = nav_inflight(real, n, life);
    CFIndex base = moving ? gPredIdx : real, t = base + (right ? 1 : -1);
    snprintf(gNavName, sizeof gNavName, "%s", name);
    bool mc = gMcLock && now_s() - gMcMovedAt < 1.5;
    if (mc) { base = real; t = base + (right ? 1 : -1); }   // Mission Control 직후: 아직 아무것도 안 보냈음 → 쌓지 않고 마지막 입력 방향으로 한 칸만
    if (held && (moving || mc)) return;
    if (t < 0 || t >= n) { if (gDebug) LOG("%s: 칸 %ld 이 끝 칸 → 안 감\n", name, (long)base); return; }
    if (mc) {                                                 // 막히는 동안은 기다렸다가 보내고, 버려졌으면 다시 보냄
        gNavTarget = t; gNavGen = gen; gNavSetAt = now_s(); gNavQuiet = true; gNavSeq = true; gNavInstant = false;
        if (gDebug) LOG("%s 입력: 칸 %ld → 목표 칸 %ld (Mission Control 직후)\n", name, (long)base, (long)t);
        nav_drive(gen);
        return;
    }
    gNavTarget = -1;                                          // 가던 Ctrl+숫자 이동 등은 여기서 멈춤 (gen 도 바뀜)
    if (moving && !nav_blend_ok(base, t)) {                   // 이어받을 수 없는 경우만 앞 슬라이드가 화면에서 끝난 뒤
        if (!nav_wait_slide(gen)) return;
    }
    if (gDebug) LOG("%s: 칸 %ld%s → %ld\n", name, (long)base, moving ? " (슬라이드 중)" : "", (long)t);
    nav_send(base, t, n, c.mode == 2, c.slide_speed, c);
    nav_fire_and_forget(t, life);
}
// desktop: 1 이상 = 일반 데스크탑 번호 (Ctrl+숫자). 0 이하 = 지금 화면의 칸 위치 -desktop (전체 화면 칸 포함)
// 슬라이드가 도는 중에 누르면 그 슬라이드가 화면에서 끝나자마자(칸 번호가 바뀌는 0.3초 뒤까지 기다리지 않고) 그 칸에서
// 목표까지 스와이프 하나로 보냄. 그사이 또 누르면 마지막 것만. 아니면 nav_drive 가 확인하며 감.
// (1.4.2 는 앞 슬라이드가 먹었는지 확인한 뒤에 계산해서, 0.5초 슬라이드 중에 누르면 0.75초 늦게 반응했음)
// tries: 1 = Mission Control 안에서 칸 누름 → 전부 즉시 신호로, 바로 보냄
static void jump_step(uint64_t gen, int desktop, int tries) {
    gNavInstant = tries == 1;
    if (gen != gGen) return;
    CFIndex idx, n, desk[16]; int nd;
    if (!space_real(&idx, &n, desk, &nd)) return;
    if (desktop > 0 ? desktop > nd : -desktop >= n) return;
    CFIndex target = desktop > 0 ? desk[desktop - 1] : -desktop;
    jname(desktop, gNavName, sizeof gNavName);
    Conf c = read_conf();
    double life = c.mode == 2 ? slide_time(c.slide_speed) + 0.45 : 0.15;
    bool moving = nav_inflight(idx, n, life);
    if (moving && c.mode == 2 && !gNavInstant && !(gMcLock && now_s() - gMcMovedAt < 1.5)) {
        CFIndex base = gPredIdx;
        gNavTarget = -1;
        if (base == target) { if (gDebug) LOG("%s: 이미 그 칸으로 가는 중 (%ld)\n", gNavName, (long)target); return; }
        // 이어받을 수 있는 한 칸씩으로 나눠 바로 보냄: 반대쪽이면 먼저 출발 칸으로 되돌리고, 그다음 같은 쪽으로 한 칸씩.
        // 한 칸 신호 사이는 70ms (그보다 붙여 보내면 Dock 이 뒤 신호를 버림 — 로그: 앞 신호 뒤 16~46ms 는 안 바뀜)
        int dir = target > base ? 1 : -1;
        bool rev = dir != gSentDir;
        if (rev && labs((long)(base - gSentFrom)) != 1) {     // 출발 칸을 모름(여러 칸 슬라이드 중) → 화면에서 끝난 뒤 한 번에
            if (!nav_wait_slide(gen)) return;
            LOG("%s: 칸 %ld (앞 슬라이드 끝) → %ld (%ld칸)\n", gNavName, (long)base, (long)target, labs((long)(target - base)));
            nav_send(base, target, n, true, c.slide_speed, c);
            nav_fire_and_forget(target, life);
            return;
        }
        LOG("%s: 칸 %ld (슬라이드 이어받음) → %ld\n", gNavName, (long)base, (long)target);
        CFIndex cur = base;
        if (rev) { CFIndex o = gSentFrom; nav_send(cur, o, n, true, c.slide_speed, c); cur = o; }
        while (cur != target) {
            if (cur != base) { usleep(70000); if (gen != gGen) { gSentWant = -1; return; } }
            CFIndex nx = cur + dir;
            nav_send(cur, nx, n, true, c.slide_speed, c); cur = nx;
        }
        nav_fire_and_forget(target, life);
        return;
    }
    gNavTarget = target; gNavGen = gen; gNavSetAt = now_s(); gNavQuiet = false; gNavSeq = false;
    nav_drive(gen);
}

static int desktop_of(int64_t kc) {   // 숫자 키 → 데스크탑 번호 (0 은 10번)
    switch (kc) { case 18: return 1; case 19: return 2; case 20: return 3; case 21: return 4; case 23: return 5;
                  case 22: return 6; case 26: return 7; case 28: return 8; case 25: return 9; case 29: return 10; }
    return 0;
}
static int desktop_count(void) { CFIndex idx, n, desk[16]; int nd; return space_state(&idx, &n, desk, &nd) ? nd : 0; }
// 메뉴 막대 아이콘용: 지금 데스크탑이 일반 데스크탑 중 몇 번째인지(0부터)와 일반 데스크탑 수. 전체 화면 앱 칸이면 바로 앞 데스크탑
bool engine_desktop_pos(int *cur, int *count) {
    CFIndex idx, n, desk[16]; int nd;
    if (!space_state(&idx, &n, desk, &nd) || nd <= 0) return false;
    int c = 0;
    for (int i = 0; i < nd; i++) if (desk[i] <= idx) c = i;
    *cur = c; *count = nd;
    return true;
}

// ───────────── Mission Control / 앱 Exposé 빠르게 (설정 mission_control = on) ─────────────
// 세/네 손가락 위아래 스와이프와 같은 신호를 아주 빠른 속도로 보냄. 위 = Mission Control, 아래 = 앱 Exposé.
// mc_sign: 위아래가 반대로 동작하면 -1 로. mc_speed: 손 뗄 때 속도 (클수록 빨리 열림), mc_push: 처음 미는 거리
static double gMcSign = 1.0, gMcSpeed = 9999.0;
// 진짜 트랙패드 위아래 스와이프 기록과 같은 모양으로 만듦:
//   진행값(progress)은 위 +, 아래 -. posY 는 이번에 움직인 양인데 부호가 진행값과 반대.
//   시작할 때 방향 표시(mask) 1/2, 진행값을 float 비트로(135), 끝날 때 속도를 X·Y 둘 다에.
static CGEventRef make_v(int phase, bool up, double prog, double delta) {
    if (!gModern) return make_legacy(phase, (up ? 1.0 : -1.0) * gMcSign > 0, 2, prog, phase == ENDED ? gMcSpeed : 0.0);
    double sg = (up ? 1.0 : -1.0) * gMcSign;
    prog *= sg; delta *= sg;
    CGEventRef ev = CGEventCreate(NULL);
    CGEventSetIntegerValueField(ev, F_TYPE, DOCK);
    CGEventSetIntegerValueField(ev, F_HIDTYPE, DOCKSWIPE);
    CGEventSetIntegerValueField(ev, F_PHASE, phase);
    CGEventSetIntegerValueField(ev, F_PHASE2, phase);
    CGEventSetIntegerValueField(ev, F_MOTION, 2);                  // 2 = 위아래
    CGEventSetDoubleValueField(ev, F_PROGRESS, prog);
    CGEventSetDoubleValueField(ev, F_POSY, -delta);
    float fp = (float)prog; int32_t bits; memcpy(&bits, &fp, 4);
    CGEventSetIntegerValueField(ev, 135, (int64_t)(uint32_t)bits);
    if (phase == BEGAN) CGEventSetIntegerValueField(ev, F_MASK, sg > 0 ? 1 : 2);
    CGEventSetDoubleValueField(ev, F_ZOOMY, 3.0);
    CGEventSetDoubleValueField(ev, F_SRC, (double)mach_absolute_time());
    if (phase == ENDED) { CGEventSetDoubleValueField(ev, F_VELX, gMcSpeed * sg); CGEventSetDoubleValueField(ev, F_VELY, gMcSpeed * sg); }
    CGEventRef a = augment(ev); CFRelease(ev);
    return a;
}
static double gMcPush = 0.3, gMcOpenedAt = -1000;
static _Atomic bool gMcMaybe = false;                    // 우리가 Mission Control 을 열었음 (클릭 빠르게 처리할지 볼 때만)
// 클릭 탭은 우리가 Mission Control 을 연 동안만 켬 → 평소 클릭은 이 앱을 아예 안 거침 (이 앱 메인이 잠깐 막혀도 마우스가 안 멈춤)
// 켜고 끄는 건 상태가 바뀔 때만 보냄. (끄라는 호출 자체가 '탭 꺼짐' 알림을 다시 불러서, 알림마다 또 끄면 끝없이 돌며
//  메인 스레드를 다 써 버림 → 키·트랙패드 탭이 시간 초과로 꺼져서 전부 macOS 속도가 됐었음)
static CFMachPortRef gClickTap;
static _Atomic bool gClickArmed = false;
// 실제 켜고 끄기는 다른 스레드에서 함: 탭 처리 중에 자기 탭을 끄면 그 호출이 약 1초 막혀서(sample 로 확인)
// 같은 메인 스레드의 키·트랙패드 탭까지 1초씩 밀렸음. 늦게 도착한 요청은 지금 상태와 다르면 버림
static void click_tap_arm(bool on) {
    if (!gClickTap || atomic_exchange(&gClickArmed, on) == on) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        if (atomic_load(&gClickArmed) == on) CGEventTapEnable(gClickTap, on);
    });
}
static bool gEscSwallowed = false;
static void send_v(bool up) {
    const int phases[3] = { BEGAN, CHANGED, ENDED };
    const double prog[3] = { 0.02, gMcPush, gMcPush }, delta[3] = { 0.02, gMcPush - 0.02, 0.0 };
    for (int i = 0; i < 3; i++) {
        CGEventRef ev = make_v(phases[i], up, prog[i], delta[i]); if (!ev) continue;
        if (i) usleep(5000);
        if (!gModern) { CGEventPost(kCGSessionEventTap, ev); CFRelease(ev); continue; }
        CGEventRef g = CGEventCreate(NULL); CGEventSetIntegerValueField(g, F_TYPE, GESTURE);
        atomic_fetch_add(&gOwn, 2); gLastPost = now_s();
        CGEventPost(kCGSessionEventTap, ev); CGEventPost(kCGSessionEventTap, g);
        CFRelease(ev); CFRelease(g);
    }
}
// 지금 열려 있는 화면: 0 없음, 1 Mission Control, 2 앱 Exposé
static bool gDebug = false;                               // 설정 debug = on 이면 자세한 기록
// macOS 27: Mission Control 이 열려 있으면 WindowManager 가 화면 크기 창을 층 19 에, 위쪽 데스크탑 줄을 층 14 에 띄움
// (기록으로 확인함). 데스크탑 줄이 없으면 앱 Exposé 로 봄.
static int gOvA = 0, gOvB = 0;                            // 마지막 감지 때 본 창 수 (로그용)
static int overlay_state(void) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!list) return 0;
    int full19 = 0, bar14 = 0, d18 = 0, d20 = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (!gModern) {                                       // 예전 macOS: Dock 창 층 18/20 개수로 판단 (InstantSpaceSwitcher 방식)
            if (!owner || !CFEqual(owner, CFSTR("Dock"))) continue;
            int layer = 0; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
            if (layer == 18) d18++; else if (layer == 20) d20++;
            continue;
        }
        if (!owner || !CFEqual(owner, CFSTR("WindowManager"))) continue;
        int layer = 0; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
        if (layer == 19) full19++; else if (layer == 14) bar14++;
    }
    CFRelease(list);
    gOvA = gModern ? full19 : d18; gOvB = gModern ? bar14 : d20;
    int st = gModern ? (full19 == 0 ? 0 : (bar14 > 0 ? 1 : 2))
                     : (d18 == 0 ? 0 : (d20 > d18 ? 1 : 2));
    static _Atomic int last = -1;                         // 바뀔 때만 기록 (닫힘 기다리는 동안 수십 줄 찍히던 것)
    if (gDebug && atomic_exchange(&last, st) != st) LOG("overlay → %s\n", st == 0 ? "없음" : st == 1 ? "Mission Control" : "앱 Exposé");
    return st;
}
// 지금 열린 화면: 0 없음, 1 Mission Control, 2 앱 Exposé.
// 열고 닫는 애니메이션 중에는 창 목록이 늦게 바뀌어서, 0 이면 잠깐 뒤 한 번 더 봄.
// 그래도 0 인데 우리가 0.8초 안에 열었으면 열린 걸로 봄.
// (열려 있는데 0 으로 읽고 '위로' 를 한 번 더 보내면 Dock 이 맨 오른쪽 데스크탑으로 느리게 넘어가 버렸음)
static int gMcOpenedKind = 0;
static int mc_state(void) {
    int st = overlay_state();
    if (st == 0) { usleep(60000); st = overlay_state(); }
    if (st == 0 && now_s() - gMcOpenedAt < 0.8) st = gMcOpenedKind;
    return st;
}
// Ctrl+↑/↓, 트랙패드 위/아래 공통: 열려 있으면 닫고, 아니면 엶.
// Mission Control 에서 한 번 더 위로(Ctrl+↑ 또는 위로 쓸기) 하면 닫힘 — 다시 위로 보내지 않음
static void mc_toggle(bool upDir, const char *src) {
    int st = mc_state();
    bool up = upDir ? (st != 1) : (st == 2);
    LOG("%s → 지금 %s (창 %d/%d) → %s 스와이프\n", src, st == 0 ? "닫힘" : st == 1 ? "Mission Control" : "앱 Exposé",
        gOvA, gOvB, up ? "위" : "아래");
    send_v(up);
    if (st == 0) { gMcOpenedAt = now_s(); gMcOpenedKind = up ? 1 : 2; gMcMaybe = up; mc_mark(1); if (up) click_tap_arm(true); }
    else { gMcOpenedAt = -1000; gMcMaybe = false; mc_mark(0); }
}
static void mc_key(bool upKey, Conf c) {
    gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
    mc_toggle(upKey, upKey ? "Ctrl+↑" : "Ctrl+↓");
}
// ───────────── Mission Control 에서 누른 곳으로 빠르게 (mission_control = on) ─────────────
// Mission Control 에서 데스크탑이나 창을 누르면 macOS 가 느리게(약 0.5초) 확대하며 들어감. → 누름을 막고 대신 처리함:
//   데스크탑 칸 = 열린 채로 Ctrl+숫자 길(jump_step)로 그 칸까지 넘긴 뒤 빠르게 닫음(send_v, Esc 와 같은 신호)
//   창 = 빠르게 닫고 그 창을 맨 앞으로 / 빈 곳 = 빠르게 닫기만
// macOS 27 은 Mission Control 을 WindowManager 가 그림: 데스크탑 줄 = 층 14 창, 펼친 칸 미리보기 = 층 15 창,
// 창 = WindowManager AX 의 mc.display 아래 버튼 (id = 번들ID.space.<칸 ID>).
// 모르는 곳·끌기(창을 다른 데스크탑으로 옮기기)·+ 버튼은 그대로 macOS 에 넘김.
// 평소 클릭에는 손대지 않음: 우리가 Mission Control 을 연 뒤에만(gMcMaybe) 클릭 탭을 켬 (click_tap_arm).
static Conf conf_cached(void);
#define CLICK_MARK 0x4D53436CLL                            // 우리가 다시 보낸 클릭 표시
enum { MCC_PASS = 0, MCC_SPACE = 1, MCC_WINDOW = 2, MCC_BACKGROUND = 3 };
#define MC_CLOSE_ZONE 30   // 칸 왼쪽 위에서 이 크기(pt) 안쪽은 X 버튼 자리로 보고 손대지 않음
static struct { bool pending; int kind; int slot; CFStringRef title, ident; AXUIElementRef btn; CGEventRef down; CGPoint p; } gMcc;

static CFStringRef ax_str(AXUIElementRef el, CFStringRef attr) {
    CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(el, attr, &v) != kAXErrorSuccess || !v) return NULL;
    if (CFGetTypeID(v) != CFStringGetTypeID()) { CFRelease(v); return NULL; }
    return v;
}
static CGRect ax_frame(AXUIElementRef el) {
    CGPoint pp = CGPointZero; CGSize ss = CGSizeZero; CFTypeRef v = NULL;
    if (AXUIElementCopyAttributeValue(el, kAXPositionAttribute, &v) == kAXErrorSuccess && v) { AXValueGetValue(v, kAXValueTypeCGPoint, &pp); CFRelease(v); } else return CGRectNull;
    if (AXUIElementCopyAttributeValue(el, kAXSizeAttribute, &v) == kAXErrorSuccess && v) { AXValueGetValue(v, kAXValueTypeCGSize, &ss); CFRelease(v); }
    return CGRectMake(pp.x, pp.y, ss.width, ss.height);
}
static void cstr(CFStringRef s, char *b, size_t n) { b[0] = 0; if (s) CFStringGetCString(s, b, (CFIndex)n, kCFStringEncodingUTF8); }

// 누른 자리의 화면이 지금 데스크탑(CGSGetActiveSpace)이 있는 화면인지 (jump_step 은 그 화면 기준)
static bool click_on_active_display(CGPoint p) {
    uint32_t total = 0; CGGetActiveDisplayList(0, NULL, &total);
    if (total <= 1) return true;
    CGDirectDisplayID d; uint32_t cnt = 0;
    if (CGGetDisplaysWithPoint(p, 1, &d, &cnt) != kCGErrorSuccess || !cnt) return false;
    CFUUIDRef u = CGDisplayCreateUUIDFromDisplayID(d); if (!u) return false;
    CFStringRef us = CFUUIDCreateString(NULL, u); CFRelease(u);
    int cid = CGSMainConnectionID(); uint64_t cur = CGSGetActiveSpace(cid);
    CFArrayRef displays = CGSCopyManagedDisplaySpaces(cid);
    bool r = false;
    for (CFIndex i = 0; displays && i < CFArrayGetCount(displays); i++) {
        CFDictionaryRef dd = CFArrayGetValueAtIndex(displays, i);
        CFArrayRef spaces = CFDictionaryGetValue(dd, CFSTR("Spaces"));
        bool has = false;
        for (CFIndex j = 0; spaces && j < CFArrayGetCount(spaces); j++) if (num(CFArrayGetValueAtIndex(spaces, j), "ManagedSpaceID") == cur) has = true;
        if (!has) continue;
        CFStringRef ident = CFDictionaryGetValue(dd, CFSTR("Display Identifier"));
        r = ident && (CFEqual(ident, CFSTR("Main")) || CFStringCompare(ident, us, kCFCompareCaseInsensitive) == kCFCompareEqualTo);
    }
    if (displays) CFRelease(displays);
    CFRelease(us);
    return r;
}

static pid_t wm_pid(void) {
    pid_t wm = 0;
    CFArrayRef wl = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    for (CFIndex i = 0; wl && i < CFArrayGetCount(wl) && !wm; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(wl, i);
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (owner && CFEqual(owner, CFSTR("WindowManager"))) { CFNumberRef pn = CFDictionaryGetValue(w, kCGWindowOwnerPID); if (pn) CFNumberGetValue(pn, kCFNumberIntType, &wm); }
    }
    if (wl) CFRelease(wl);
    return wm;
}
// 데스크탑 줄이 접혀 이름만 보일 때(미리보기 창 없음): WindowManager AX 에서 누른 자리의 요소를 찾고,
// 그 요소(또는 부모)의 형제 수가 칸 수와 같으면 몇 번째인지가 칸 위치. 모르면 -1 (macOS 에 넘김)
static int mc_collapsed_slot(CGPoint p, int n) {
    pid_t wm = wm_pid(); if (!wm || n <= 0) return -1;
    AXUIElementRef app = AXUIElementCreateApplication(wm); AXUIElementSetMessagingTimeout(app, 0.2f);
    AXUIElementRef el = NULL;
    AXError err = AXUIElementCopyElementAtPosition(app, (float)p.x, (float)p.y, &el);
    CFRelease(app);
    if (err != kAXErrorSuccess || !el) { if (gDebug) LOG("  접힌 줄: 요소 없음 (%d)\n", err); return -1; }
    int slot = -1;
    for (int depth = 0; el && depth < 4 && slot < 0; depth++) {
        if (gDebug) { CFStringRef r = ax_str(el, kAXRoleAttribute), id = ax_str(el, CFSTR("AXIdentifier")), t = ax_str(el, kAXTitleAttribute);
                      char a[48], b[96], c[96]; cstr(r, a, sizeof a); cstr(id, b, sizeof b); cstr(t, c, sizeof c);
                      LOG("  접힌 줄 [%d] role=%s id=%s title=%s\n", depth, a, b, c);
                      if (r) CFRelease(r); if (id) CFRelease(id); if (t) CFRelease(t); }
        CFTypeRef par = NULL; AXUIElementCopyAttributeValue(el, kAXParentAttribute, &par);
        if (par) {
            CFTypeRef kids = NULL;
            if (AXUIElementCopyAttributeValue((AXUIElementRef)par, kAXChildrenAttribute, &kids) == kAXErrorSuccess && kids) {
                CFIndex k = CFArrayGetCount(kids);
                if (k == n) for (CFIndex i = 0; i < k; i++) if (CFEqual(CFArrayGetValueAtIndex(kids, i), el)) slot = (int)i;
                CFRelease(kids);
            }
        }
        CFRelease(el); el = (AXUIElementRef)par;
    }
    if (el) CFRelease(el);
    if (gDebug) LOG("  접힌 줄 → %s\n", slot >= 0 ? "칸 찾음" : "모름");
    return slot;
}

static _Atomic double gMcDockAt = -100;                    // Mission Control 이 열린 채로 Dock 을 누른 때
static pid_t dock_pid(void) {
    static pid_t pid = 0; char name[64] = "";
    if (pid && proc_name(pid, name, sizeof name) > 0 && strcmp(name, "Dock") == 0) return pid;
    pid = 0;
    CFArrayRef wl = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    for (CFIndex i = 0; wl && i < CFArrayGetCount(wl) && !pid; i++) {
        CFNumberRef pn = CFDictionaryGetValue(CFArrayGetValueAtIndex(wl, i), kCGWindowOwnerPID); int q = 0;
        if (pn && CFNumberGetValue(pn, kCFNumberIntType, &q) && proc_name(q, name, sizeof name) > 0 && strcmp(name, "Dock") == 0) pid = q;
    }
    if (wl) CFRelease(wl);
    return pid;
}
// 누른 자리가 Dock 위인지. 자동 가리기로 숨은 Dock 은 자리가 화면 밖이라 안 걸림
static bool on_dock(CGPoint p) {
    pid_t pid = dock_pid(); if (!pid) return false;
    AXUIElementRef app = AXUIElementCreateApplication(pid); AXUIElementSetMessagingTimeout(app, 0.1f);
    CFTypeRef kids = NULL; bool yes = false;
    if (AXUIElementCopyAttributeValue(app, kAXChildrenAttribute, &kids) == kAXErrorSuccess && kids) {
        for (CFIndex i = 0; i < CFArrayGetCount(kids) && !yes; i++) {
            AXUIElementRef k = (AXUIElementRef)CFArrayGetValueAtIndex(kids, i);
            CFStringRef role = ax_str(k, kAXRoleAttribute);
            yes = role && CFEqual(role, kAXListRole) && CGRectContainsPoint(ax_frame(k), p);
            if (role) CFRelease(role);
        }
        CFRelease(kids);
    }
    CFRelease(app);
    return yes;
}

// 누른 곳이 무엇인지.
static AXUIElementRef gClassifyBtn = NULL;                  // 창으로 본 경우 그 버튼 (WindowManager 의 손쉬운 사용 요소)
static CFStringRef gClassifyId = NULL;                      // 그 버튼의 id (번들ID.space.N)
// macOS 27: Mission Control 은 WindowManager 가 그림. 위쪽 데스크탑 줄을 펼치면 칸마다 층 15 창(미리보기)이 생김 → 창 목록으로 칸을 셈.
// 창(미리보기 창)은 화면 전체 크기 층 19 창 안에 그려져서 창 목록으로는 모름 → 손쉬운 사용 정보로 제목을 봄 (모르면 macOS 에 넘김).
static int mc_classify(CGPoint p, int *slot, CFStringRef *title) {
    // Dock 은 Mission Control 위에 떠 있음 → 먼저 봄. (전에는 빈 곳으로 보고 닫기만 해서 앱이 안 켜졌음)
    if (on_dock(p)) {
        gMcDockAt = now_s();
        if (gDebug) LOG("MC 누름 %.0f,%.0f: Dock → macOS 에 넘김\n", p.x, p.y);
        return MCC_PASS;
    }
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!list) return MCC_PASS;
    CGRect thumbs[32]; int nt = 0; CGRect bars[8]; int nb = 0; CGRect bar = CGRectNull; int hitThumb = -1;
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (!owner || !CFEqual(owner, CFSTR("WindowManager"))) continue;
        int layer = 0; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
        CGRect r = CGRectZero; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds); if (bd) CGRectMakeWithDictionaryRepresentation(bd, &r);
        if (layer == 14 && nb < 8) bars[nb++] = r;
        else if (layer == 15 && nt < 32) thumbs[nt++] = r;
    }
    CFRelease(list);
    // 누른 화면의 데스크탑 줄 (모니터마다 하나). 누른 자리가 어느 줄에도 없으면 첫 줄 (창 쪽 판단엔 안 씀)
    for (int i = 0; i < nb && CGRectIsNull(bar); i++) if (CGRectContainsPoint(CGRectInset(bars[i], 0, -20), p)) bar = bars[i];
    if (CGRectIsNull(bar) && nb) bar = bars[0];
    // 그 줄의 미리보기만, 왼쪽부터 순서대로
    CGRect mine[32]; int nm = 0;
    for (int i = 0; i < nt; i++) if (!CGRectIsNull(bar) && CGRectIntersectsRect(CGRectInset(bar, 0, -20), thumbs[i])) mine[nm++] = thumbs[i];
    for (int i = 1; i < nm; i++) for (int j = i; j > 0 && mine[j].origin.x < mine[j-1].origin.x; j--) { CGRect x = mine[j]; mine[j] = mine[j-1]; mine[j-1] = x; }
    for (int i = 0; i < nm; i++) if (CGRectContainsPoint(mine[i], p)) hitThumb = i;
    if (gDebug) LOG("MC 누름 %.0f,%.0f: 데스크탑 줄 %s, 미리보기 %d개, 누른 칸 %d\n", p.x, p.y, CGRectIsNull(bar) ? "없음" : "있음", nm, hitThumb);
    if (!CGRectIsNull(bar) && CGRectContainsPoint(bar, p)) {
        CFIndex idx = 0, n = 0, desk[16]; int nd = 0;
        if (!space_state(&idx, &n, desk, &nd)) { if (gDebug) LOG("  → 데스크탑 정보를 못 읽음 → macOS 에 넘김\n"); return MCC_PASS; }
        if (hitThumb < 0 && nm == 0) hitThumb = mc_collapsed_slot(p, (int)n);   // 줄이 접혀 이름만 보일 때
        if (hitThumb < 0) { if (gDebug) LOG("  → 데스크탑 줄의 다른 곳 (+ 버튼 등) → macOS 에 넘김\n"); return MCC_PASS; }
        // 칸 왼쪽 위 모서리엔 마우스를 올리면 X(데스크탑 지우기 / 전체 화면 끝내기) 버튼이 뜸 → 그 자리는 macOS 가 처리
        if (nm && hitThumb < nm && p.x - mine[hitThumb].origin.x < MC_CLOSE_ZONE && p.y - mine[hitThumb].origin.y < MC_CLOSE_ZONE) {
            if (gDebug) LOG("  → 칸 왼쪽 위 (X 버튼 자리) → macOS 에 넘김\n");
            return MCC_PASS;
        }
        if (nm && n != nm) {
            if (gDebug) LOG("  → 미리보기 수(%d)가 칸 수(%ld)와 다름 → macOS 에 넘김\n", nm, (long)n);
            return MCC_PASS;
        }
        if (!click_on_active_display(p)) { if (gDebug) LOG("  → 다른 화면 → macOS 에 넘김\n"); return MCC_PASS; }
        *slot = hitThumb;
        if (gDebug) LOG("  → 데스크탑 (칸 %d)\n", hitThumb);
        return MCC_SPACE;
    }
    // 창 쪽: WindowManager 의 손쉬운 사용 정보에서 지금 데스크탑(id 끝이 .space.<지금 칸 ID>) 버튼 중 누른 자리를 덮는 것.
    // (위치로 바로 찾기(CopyElementAtPosition)는 다른 데스크탑의 숨은 버튼이 잡혀서 못 씀 — 로그: 어디를 눌러도 같은 버튼)
    pid_t wm = wm_pid();
    if (!wm) { if (gDebug) LOG("  → WindowManager 를 못 찾음 → macOS 에 넘김\n"); return MCC_PASS; }
    uint64_t cur = CGSGetActiveSpace(CGSMainConnectionID());
    CFStringRef suffix = CFStringCreateWithFormat(NULL, NULL, CFSTR(".space.%llu"), (unsigned long long)cur);
    AXUIElementRef wmApp = AXUIElementCreateApplication(wm); AXUIElementSetMessagingTimeout(wmApp, 0.25f);
    int kind = MCC_PASS, buttons = 0; bool inDisplay = false;
    CFTypeRef groups = NULL;
    if (AXUIElementCopyAttributeValue(wmApp, kAXChildrenAttribute, &groups) == kAXErrorSuccess && groups) {
        for (CFIndex g = 0; g < CFArrayGetCount(groups) && kind != MCC_WINDOW; g++) {
            AXUIElementRef grp = (AXUIElementRef)CFArrayGetValueAtIndex(groups, g);
            CFStringRef gid = ax_str(grp, CFSTR("AXIdentifier"));
            bool disp = gid && CFEqual(gid, CFSTR("mc.display"));
            if (gid) CFRelease(gid);
            if (!disp) continue;
            CGRect gf = ax_frame(grp);
            if (!CGRectContainsPoint(gf, p)) continue;
            inDisplay = true;
            CFTypeRef kids = NULL;
            if (AXUIElementCopyAttributeValue(grp, kAXChildrenAttribute, &kids) != kAXErrorSuccess || !kids) continue;
            for (CFIndex i = 0; i < CFArrayGetCount(kids) && kind != MCC_WINDOW; i++) {
                AXUIElementRef b = (AXUIElementRef)CFArrayGetValueAtIndex(kids, i);
                CFStringRef bid = ax_str(b, CFSTR("AXIdentifier"));
                bool mine = bid && CFStringHasSuffix(bid, suffix);
                if (mine) {
                    buttons++;
                    if (CGRectContainsPoint(ax_frame(b), p)) {
                        CFStringRef t = ax_str(b, kAXTitleAttribute);
                        if (!t) t = ax_str(b, kAXDescriptionAttribute);
                        if (t) {
                            *title = t; kind = MCC_WINDOW;
                            if (gClassifyBtn) CFRelease(gClassifyBtn);
                            gClassifyBtn = b; CFRetain(b);
                            if (gClassifyId) CFRelease(gClassifyId);
                            gClassifyId = bid; CFRetain(bid);
                            if (gDebug) { char tt[160], ii[96]; cstr(t, tt, sizeof tt); cstr(bid, ii, sizeof ii); LOG("  창 버튼: %s \"%s\"\n", ii, tt); }
                        }
                    }
                }
                if (bid) CFRelease(bid);
            }
            CFRelease(kids);
        }
        CFRelease(groups);
    }
    CFRelease(wmApp); CFRelease(suffix);
    // 지금 데스크탑 창 버튼 어디에도 안 걸림 = 빈 곳. (버튼을 하나도 못 찾았으면 id 규칙이 다른 것일 수 있어 macOS 에 넘김)
    if (kind != MCC_WINDOW && inDisplay && buttons > 0) kind = MCC_BACKGROUND;
    if (gDebug) LOG("  지금 칸 ID %llu, 이 데스크탑 창 버튼 %d개\n", (unsigned long long)cur, buttons);
    if (kind == MCC_WINDOW && !click_on_active_display(p)) { CFRelease(*title); *title = NULL; kind = MCC_PASS; }
    if (gDebug) LOG("  → %s\n", kind == MCC_WINDOW ? "창" : kind == MCC_BACKGROUND ? "빈 곳" : "macOS 에 넘김");
    return kind;
}

static CFArrayRef spaces_of(int cid, const CGWindowID *wids, int n);
static bool has_space(CFArrayRef spaces, uint64_t sid);
// pid 의 앱 번들 ID 가 bid 인지 (실행 파일 경로에서 .app 을 찾아 번들을 읽음)
static bool pid_is_bundle(pid_t pid, CFStringRef bid) {
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(pid, path, sizeof path) <= 0) return false;
    char *a = strstr(path, ".app/"); if (!a) return false;
    a[4] = 0;
    CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), true);
    if (!u) return false;
    CFBundleRef b = CFBundleCreate(NULL, u); CFRelease(u);
    bool r = b && CFBundleGetIdentifier(b) && CFEqual(CFBundleGetIdentifier(b), bid);
    if (b) CFRelease(b);
    return r;
}
// Mission Control 의 창 버튼 → 실제 창.
// WindowManager 버튼: 제목 = 창 제목, id = 번들ID.space.N. → 그 앱의 창 중 지금 데스크탑에 있고 제목이 같은 창.
// 같은 제목이 여럿이면 버튼(미리보기) 가로세로 비율이 가장 비슷한 창.
static AXUIElementRef window_for_button(CFStringRef title, CFStringRef ident, AXUIElementRef btn, pid_t *pidOut) {
    if (!title || !ident) return NULL;
    CFRange r = CFStringFind(ident, CFSTR(".space."), kCFCompareBackwards);
    if (r.location == kCFNotFound) return NULL;
    CFStringRef bid = CFStringCreateWithSubstring(NULL, ident, CFRangeMake(0, r.location));
    CGSize bs = CGSizeZero; CFTypeRef sv = NULL;
    if (btn && AXUIElementCopyAttributeValue(btn, kAXSizeAttribute, &sv) == kAXErrorSuccess && sv) { AXValueGetValue(sv, kAXValueTypeCGSize, &bs); CFRelease(sv); }
    int cid = CGSMainConnectionID(); uint64_t cur = CGSGetActiveSpace(cid);
    // 지금 데스크탑에 있는 그 앱의 창들 (위치·크기)
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    CGRect here[64]; int nh = 0; pid_t pid = 0; pid_t checked[64]; int nc = 0;
    for (CFIndex i = 0; list && i < CFArrayGetCount(list) && nh < 64; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int layer = -1; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
        if (layer != 0) continue;
        pid_t wp = 0; CFNumberRef pn = CFDictionaryGetValue(w, kCGWindowOwnerPID); if (pn) CFNumberGetValue(pn, kCFNumberIntType, &wp);
        if (!pid) {
            bool seen = false; for (int k = 0; k < nc; k++) if (checked[k] == wp) seen = true;
            if (seen) continue;
            if (nc < 64) checked[nc++] = wp;
            if (!pid_is_bundle(wp, bid)) continue;
            pid = wp;
        } else if (wp != pid) continue;
        CGWindowID wid = 0; CFNumberRef wn = CFDictionaryGetValue(w, kCGWindowNumber); if (wn) CFNumberGetValue(wn, kCFNumberIntType, &wid);
        CFArrayRef one = spaces_of(cid, &wid, 1);
        bool on = one && has_space(one, cur);
        if (one) CFRelease(one);
        CGRect rr = CGRectZero; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds); if (bd) CGRectMakeWithDictionaryRepresentation(bd, &rr);
        if (on) here[nh++] = rr;
    }
    if (list) CFRelease(list);
    CFRelease(bid);
    if (!pid) { if (gDebug) LOG("  창 찾기: 앱을 못 찾음\n"); return NULL; }
    AXUIElementRef app = AXUIElementCreateApplication(pid); AXUIElementSetMessagingTimeout(app, 0.2f);
    CFTypeRef wins = NULL; AXUIElementRef found = NULL, only = NULL; double bestScore = 1e9; int same = 0, onHere = 0;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &wins) == kAXErrorSuccess && wins) {
        for (CFIndex i = 0; i < CFArrayGetCount(wins); i++) {
            AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(wins, i);
            // 이 데스크탑에 있는 창인지: 창 번호로 데스크탑을 봄 (없으면 위치·크기로)
            CGWindowID wid = 0; bool on = false;
            if (_AXUIElementGetWindow(w, &wid) == kAXErrorSuccess && wid) {
                CFArrayRef one = spaces_of(cid, &wid, 1); on = one && has_space(one, cur); if (one) CFRelease(one);
            } else {
                CGPoint pp = CGPointZero; CGSize ss = CGSizeZero; CFTypeRef v = NULL;
                if (AXUIElementCopyAttributeValue(w, kAXPositionAttribute, &v) == kAXErrorSuccess && v) { AXValueGetValue(v, kAXValueTypeCGPoint, &pp); CFRelease(v); }
                if (AXUIElementCopyAttributeValue(w, kAXSizeAttribute, &v) == kAXErrorSuccess && v) { AXValueGetValue(v, kAXValueTypeCGSize, &ss); CFRelease(v); }
                for (int k = 0; k < nh && !on; k++)
                    if (fabs(pp.x - here[k].origin.x) < 3 && fabs(pp.y - here[k].origin.y) < 3 && fabs(ss.width - here[k].size.width) < 3 && fabs(ss.height - here[k].size.height) < 3) on = true;
            }
            if (!on) continue;
            onHere++; if (!only) { only = w; CFRetain(w); }
            // 제목: 같거나 한쪽이 다른 쪽으로 시작 (크롬 '… - 오디오 재생 중' 같은 꼬리)
            CFStringRef t = ax_str(w, kAXTitleAttribute);
            bool match = t && (CFEqual(t, title) || CFStringHasPrefix(t, title) || CFStringHasPrefix(title, t) ||
                               CFStringFind(t, title, 0).location != kCFNotFound);
            if (gDebug) { char tt[160]; cstr(t, tt, sizeof tt); LOG("    후보 창 %u \"%s\"%s\n", wid, tt, match ? " ← 제목 맞음" : ""); }
            if (t) CFRelease(t);
            if (!match) continue;
            same++;
            CGSize ss = CGSizeZero; CFTypeRef v = NULL;
            if (AXUIElementCopyAttributeValue(w, kAXSizeAttribute, &v) == kAXErrorSuccess && v) { AXValueGetValue(v, kAXValueTypeCGSize, &ss); CFRelease(v); }
            double score = (bs.width > 0 && bs.height > 0 && ss.height > 0) ? fabs(log((ss.width / ss.height) / (bs.width / bs.height))) : (double)same;
            if (score < bestScore) { bestScore = score; if (found) CFRelease(found); found = w; CFRetain(w); }
        }
        CFRelease(wins);
    }
    CFRelease(app);
    if (!found && onHere == 1) { found = only; only = NULL; }  // 제목은 달라도 이 데스크탑에 그 앱 창이 하나뿐이면 그 창
    if (only) CFRelease(only);
    if (gDebug) LOG("  창 찾기: pid %d, 이 데스크탑 창 %d개, 제목 맞는 것 %d개 → %s\n", pid, onHere, same, found ? "고름" : "못 고름");
    if (found) *pidOut = pid;
    return found;
}

// 막아 둔 클릭을 그대로 다시 보냄 (macOS 가 원래대로 처리)
static void mcc_replay(CGEventRef down, CGPoint p, bool withUp) {
    CGEventSetIntegerValueField(down, kCGEventSourceUserData, CLICK_MARK);
    CGEventSetTimestamp(down, clock_gettime_nsec_np(CLOCK_UPTIME_RAW));     // 막아 둔 사이 시간이 지나서 새 시각으로
    CGEventPost(kCGSessionEventTap, down);
    if (withUp) {
        CGEventRef up = CGEventCreateMouseEvent(NULL, kCGEventLeftMouseUp, p, kCGMouseButtonLeft);
        if (up) { CGEventSetIntegerValueField(up, kCGEventSourceUserData, CLICK_MARK); CGEventSetIntegerValueField(up, kCGMouseEventClickState, 1); CGEventPost(kCGSessionEventTap, up); CFRelease(up); }
    }
}
// 닫힘 확인 뒤에도 Dock 이 잠깐 닫는 중이라, 바로 다음 스와이프를 보내면 씹힘(로그: 칸 1 에 멈춤 → 보정에 1.3초) → 조금 더 기다림
#define MC_SETTLE_MS 150
static void mc_wait_closed(void) {
    for (int i = 0; i < 25 && overlay_state() != 0; i++) usleep(20000);   // 최대 0.5초
    usleep(MC_SETTLE_MS * 1000);
}
// 누를 때(mouseDown) 미리 창을 찾아 둠 → 뗄 때 바로 닫을 수 있게 (gQueue 에서 차례로 돌아서 뗄 때는 이미 끝나 있음)
static AXUIElementRef gMcWin = NULL; static pid_t gMcWinPid = 0;
static void mcc_prefetch(CFStringRef title, CFStringRef ident, AXUIElementRef btn) {
    if (gMcWin) { CFRelease(gMcWin); gMcWin = NULL; }
    gMcWinPid = 0;
    gMcWin = window_for_button(title, ident, btn, &gMcWinPid);
}
static void mcc_act(int kind, int slot, AXUIElementRef btn, CGEventRef down, CGPoint p) {
    Conf c = read_conf(); gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
    double t0 = now_s();
    if (kind == MCC_WINDOW) {
        AXUIElementRef w = gMcWin; pid_t pid = gMcWinPid; gMcWin = NULL;
        if (!w) {                                               // 못 고르면 그 버튼을 눌러서 원래대로 (macOS 속도)
            AXError e2 = btn ? AXUIElementPerformAction(btn, kAXPressAction) : kAXErrorFailure;
            if (e2 != kAXErrorSuccess) mcc_replay(down, p, true);
            LOG("MC 창 누름: 창을 못 골라서 원래대로 (%s)\n", e2 == kAXErrorSuccess ? "버튼 누름" : "클릭 다시 보냄");
            return;
        }
        gMcMaybe = false; gMcOpenedAt = -1000;
        if (overlay_state() == 1) { send_v(false); mc_mark(0); }   // Esc 와 같은 빠른 닫기를 먼저 (이미 닫혔으면 안 보냄 — 닫힌 뒤 보내면 앱 Exposé 가 열림)
        AXUIElementRef app = AXUIElementCreateApplication(pid);
        AXUIElementSetMessagingTimeout(app, 0.3f); AXUIElementSetMessagingTimeout(w, 0.3f);   // 그 앱이 멈춰 있어도 단축키가 오래 막히지 않게
        AXUIElementPerformAction(w, kAXRaiseAction);
        AXUIElementSetAttributeValue(w, kAXMainAttribute, kCFBooleanTrue);
        AXUIElementSetAttributeValue(app, kAXFrontmostAttribute, kCFBooleanTrue);
        LOG("MC 창 누름 → 빠르게 닫고 그 창 앞으로 (%.0fms)\n", (now_s() - t0) * 1000);
        mc_wait_closed();
        AXUIElementPerformAction(w, kAXRaiseAction);            // 닫히면서 순서가 바뀌었으면 한 번 더
        CFRelease(app); CFRelease(w);
        return;
    }
    if (kind == MCC_BACKGROUND) {
        gMcMaybe = false; gMcOpenedAt = -1000;
        if (overlay_state() != 1) { LOG("MC 빈 곳 누름 — 이미 닫혀 있음\n"); return; }
        send_v(false); mc_mark(0);
        LOG("MC 빈 곳 누름 → 빠르게 닫음\n");
        return;
    }
    // 데스크탑 칸: macOS 처럼 누르면 그 데스크탑으로 들어가고 닫힘. 닫은 뒤 넘기면 닫히는 중이라 신호가 씹혀서(로그 확인),
    // 열린 채로 Ctrl+숫자와 같은 신호로 그 칸까지 넘기고, 도착을 확인한 뒤 빠르게 닫음. 0.5초 안에 안 되면 닫고 나서 넘김.
    // 닫힌 뒤 다른 칸에 가 있는 경우가 있어서(로그: 닫고 나니 다른 칸) 0.45초 뒤 확인하고 누른 칸으로 다시 넘김.
    // 이미 닫혀 있으면(빠르게 두 번 누름 → 앞 것이 닫음) 아무것도 안 함
    if (overlay_state() != 1) { gMcMaybe = false; LOG("MC 데스크탑 누름 (칸 %d) — 이미 닫혀 있어서 안 함\n", slot); return; }
    gMcMaybe = false; gMcOpenedAt = -1000;
    CFIndex idx, n, desk[16]; int nd, desktop = -slot;
    if (space_state(&idx, &n, desk, &nd)) for (int k = 0; k < nd; k++) if (desk[k] == slot) desktop = k + 1;
    uint64_t gen = ++gGen;
    LOG("MC 데스크탑 누름 (칸 %d) → 열린 채로 넘김\n", slot);
    // 안에서 슬라이드로 넘기고(설정한 속도), 슬라이드가 화면에서 끝나면 바로 닫음. 전엔 칸 번호가 바뀔 때까지(슬라이드 + 0.3초)
    // 기다려서 느렸음. 닫기를 즉시 넘기기 + 슬라이드 속도로 보냈더니 애니메이션이 거의 안 보였음
    jump_step(gen, desktop, 1);
    bool reached = false;
    if (c.mode == 2 && gPredIdx == slot && now_s() - gPredTime < 1.0) {
        while (now_s() < gBusyUntil) usleep(2000);
        reached = true;                                         // 실제로 갔는지는 닫힌 뒤 0.45초에 봄 (아래)
    }
    for (int i = 0; i < 50 && !reached; i++) { if (real_idx() == slot) reached = true; else usleep(10000); }
    // 닫기는 확인 없이 보냄: Mission Control 안에서 칸을 넘긴 직후엔 열려 있어도 '닫힘'으로 읽혀서(로그: '빠르게 닫음' 뒤에
    // '열려 있음'), 확인했다가 닫기를 안 보내 Mission Control 이 남았음. 두 번 누름은 손 뗄 때 gMcMaybe 를 끄는 걸로 막힘
    if (gDebug) LOG("  닫기 직전 overlay=%d\n", overlay_state());
    send_v(false); mc_mark(0);
    if (!reached) {
        LOG("  열린 채로는 안 넘어감 → 닫고 다시 넘김\n");
        mc_wait_closed(); usleep(200000);
        gPredTime = 0;
        jump_step(++gGen, desktop, 0);                          // 닫은 뒤라 평소 방식으로
        return;
    }
    LOG("  그 칸 도착 (%.0fms) → 빠르게 닫음\n", (now_s() - t0) * 1000);
    uint64_t g2 = ++gGen;                                       // 앞 이동의 1초 뒤 확인은 그만두고 아래에서 더 빨리 봄
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 450 * NSEC_PER_MSEC), gQueue, ^{
        if (g2 != gGen) return;                               // 그사이 다른 키
        CFIndex now = real_idx();
        if (now == slot) { if (gDebug) LOG("  닫힌 뒤 칸 %d 그대로\n", slot); return; }
        LOG("  닫힌 뒤 칸 %ld 에 가 있음 → 칸 %d 로 다시 넘김\n", (long)now, slot);
        gPredTime = 0;
        jump_step(g2, desktop, 0);
    });
}

// 펼쳐진 데스크탑 줄에서 p 아래 미리보기가 몇 번째인지 (-1 = 없음)
static int mc_thumb_at(CGPoint p) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!list) return -1;
    int hit = -1;
    for (CFIndex i = 0; i < CFArrayGetCount(list) && hit < 0; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (!owner || !CFEqual(owner, CFSTR("WindowManager"))) continue;
        int layer = 0; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
        CGRect r = CGRectZero; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds); if (bd) CGRectMakeWithDictionaryRepresentation(bd, &r);
        if (layer == 15 && CGRectContainsPoint(r, p)) hit = (int)i;
    }
    CFRelease(list);
    return hit;
}

// Mission Control 에서 창을 끌어 데스크탑 칸에 놓아도 Mission Control 은 그대로 둠 (여러 창을 이어서 옮길 수 있게).
// 1.4.0~1.4.6 은 놓자마자 닫았는데, 그러면 창을 하나 옮길 때마다 다시 열어야 해서 불편했음
static bool gMcTrack = false; static CGPoint gMcTrackStart;

static void mcc_clear(void) {
    if (gMcc.down) CFRelease(gMcc.down); if (gMcc.title) CFRelease(gMcc.title); if (gMcc.btn) CFRelease(gMcc.btn); if (gMcc.ident) CFRelease(gMcc.ident);
    gMcc.pending = false; gMcc.down = NULL; gMcc.title = NULL; gMcc.btn = NULL; gMcc.ident = NULL;
}
static CGEventRef click_cb_inner(CGEventType type, CGEventRef e);
static CGEventRef click_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        // 우리가 끈 것이면(gClickArmed 가 false) 아무것도 안 함. 켜 둔 상태에서 시스템이 끈 것(시간 초과)만 다시 켬.
        // 그때 막아 둔 누름은 이미 macOS 로 갔으니, 잡아 둔 걸 버려야 뗌을 삼키지 않음
        if (!gClickArmed) return e;
        if (gMcc.pending) { mcc_clear(); LOG("MC 클릭 탭이 늦어서 꺼짐 → 잡아 둔 누름 버림\n"); }
        gMcTrack = false;
        if (gMcMaybe) dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            if (atomic_load(&gClickArmed)) CGEventTapEnable(gClickTap, true);
        });
        else gClickArmed = false;
        return e;
    }
    double t0 = now_s();
    CGEventRef r = click_cb_inner(type, e);
    double ms = (now_s() - t0) * 1000;
    if (ms > 50) LOG("클릭 처리에 %.0fms 걸림 (종류 %d)\n", ms, (int)type);
    if (!gMcMaybe && !gMcc.pending && !gMcTrack) click_tap_arm(false);   // 할 일 끝 → 탭 끔
    return r;
}
static CGEventRef click_cb_inner(CGEventType type, CGEventRef e) {
    if (!gMcMaybe && !gMcc.pending && !gMcTrack) return e;      // 평소엔 바로 통과
    if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) == CLICK_MARK) return e;
    CGPoint p = CGEventGetLocation(e);
    if (type == kCGEventLeftMouseDown) {
        if (gMcc.pending) mcc_clear();
        Conf c = conf_cached();
        if (!c.enabled || !c.mc || (CGEventGetFlags(e) & (kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate | kCGEventFlagMaskControl))) return e;
        int st = overlay_state();
        if (st == 0) { gMcMaybe = false; return e; }            // 이미 닫힘
        if (st != 1) return e;                                  // 앱 Exposé 는 그대로
        gMcTrack = true; gMcTrackStart = p;                     // 끌어서 데스크탑 칸에 놓는지 봄
        int slot = -1; CFStringRef title = NULL;
        if (gClassifyBtn) { CFRelease(gClassifyBtn); gClassifyBtn = NULL; }
        if (gClassifyId) { CFRelease(gClassifyId); gClassifyId = NULL; }
        int kind = mc_classify(p, &slot, &title);
        AXUIElementRef btn = gClassifyBtn; gClassifyBtn = NULL;
        CFStringRef ident = gClassifyId; gClassifyId = NULL;
        if (kind != MCC_WINDOW) { if (btn) CFRelease(btn); btn = NULL; if (ident) CFRelease(ident); ident = NULL; }
        if (kind == MCC_PASS) return e;
        if (kind == MCC_WINDOW) {
            if (title) CFRetain(title); if (ident) CFRetain(ident); if (btn) CFRetain(btn);
            dispatch_async(gQueue, ^{ mcc_prefetch(title, ident, btn); if (title) CFRelease(title); if (ident) CFRelease(ident); if (btn) CFRelease(btn); });
        }
        gMcc.pending = true; gMcc.kind = kind; gMcc.slot = slot; gMcc.title = title; gMcc.btn = btn; gMcc.ident = ident; gMcc.down = CGEventCreateCopy(e); gMcc.p = p;
        return NULL;                                            // 누름은 일단 막음 (끌기면 다시 보냄)
    }
    if (type == kCGEventLeftMouseUp && gMcTrack && !gMcc.pending) {
        gMcTrack = false;
        if (hypot(p.x - gMcTrackStart.x, p.y - gMcTrackStart.y) >= 5) {
            int th = mc_thumb_at(p);
            if (gDebug) LOG("MC 끌어서 놓음 %.0f,%.0f → %s (Mission Control 은 그대로 둠)\n", p.x, p.y, th >= 0 ? "데스크탑 칸 위" : "칸 밖");
        }
        return e;
    }
    if (!gMcc.pending) return e;
    if (type == kCGEventLeftMouseDragged) {
        if (hypot(p.x - gMcc.p.x, p.y - gMcc.p.y) < 5) return NULL;
        // 끌기 = 창을 다른 데스크탑으로 옮기는 중 → 막았던 누름과 이 끌기를 다시 보내서 macOS 가 처리하게
        gMcc.pending = false;
        if (gDebug) LOG("MC 끌기 → macOS 에 넘김\n");
        CGEventRef down = gMcc.down; gMcc.down = NULL;
        if (gMcc.title) { CFRelease(gMcc.title); gMcc.title = NULL; }
        if (gMcc.btn) { CFRelease(gMcc.btn); gMcc.btn = NULL; }
        if (gMcc.ident) { CFRelease(gMcc.ident); gMcc.ident = NULL; }
        mcc_replay(down, gMcc.p, false); CFRelease(down);
        CGEventRef d = CGEventCreateCopy(e); CGEventSetIntegerValueField(d, kCGEventSourceUserData, CLICK_MARK);
        CGEventPost(kCGSessionEventTap, d); CFRelease(d);
        return NULL;
    }
    if (type == kCGEventLeftMouseUp) {
        gMcc.pending = false; gMcTrack = false;
        gMcMaybe = false;                                       // 바로 끔: 처리 전에 또 누르면(더블클릭) 두 번 닫지 않게
        int kind = gMcc.kind, slot = gMcc.slot; CFStringRef title = gMcc.title, ident = gMcc.ident; AXUIElementRef btn = gMcc.btn; CGEventRef down = gMcc.down; CGPoint pp = gMcc.p;
        gMcc.title = NULL; gMcc.down = NULL; gMcc.btn = NULL; gMcc.ident = NULL;
        dispatch_async(gQueue, ^{ mcc_act(kind, slot, btn, down, pp);
                                  if (title) CFRelease(title); if (ident) CFRelease(ident); if (btn) CFRelease(btn); if (down) CFRelease(down); });
        return NULL;
    }
    return e;
}

// 진짜 트랙패드 제스처 기록 (값 확인용, 설정 debug = on 일 때). 좌우 데스크탑 스와이프 말고 전부.
static int gRecLeft = 0;                                  // 설정 debug = on 이면 켤 때 120개 기록
static void record_gesture(CGEventRef e) {
    if (gRecLeft <= 0) return;
    int64_t hid = CGEventGetIntegerValueField(e, F_HIDTYPE), motion = CGEventGetIntegerValueField(e, F_MOTION);
    if (hid == DOCKSWIPE && motion == 1) return;
    gRecLeft--;
    LOG("rec hid=%lld motion=%lld phase=%lld/%lld prog=%.4f posx=%.4f posy=%.4f velx=%.2f vely=%.2f mask=%lld f135=%lld zoomy=%.2f\n",
            hid, motion, CGEventGetIntegerValueField(e, F_PHASE), CGEventGetIntegerValueField(e, F_PHASE2),
            CGEventGetDoubleValueField(e, F_PROGRESS),
            CGEventGetDoubleValueField(e, F_POSX), CGEventGetDoubleValueField(e, F_POSY),
            CGEventGetDoubleValueField(e, F_VELX), CGEventGetDoubleValueField(e, F_VELY),
            CGEventGetIntegerValueField(e, F_MASK), CGEventGetIntegerValueField(e, 135),
            CGEventGetDoubleValueField(e, F_ZOOMY));
}

// ───────────── 트랙패드 스와이프도 같은 속도로 (설정 trackpad = on) ─────────────
// 진짜 세/네 손가락 좌우 스와이프가 시작되면 원래 스와이프는 막고, 움직이기 시작한 방향으로 우리 신호를 대신 보냄.
// 화면이 손가락을 따라오지 않고 바로 넘어감. (InstantSpaceSwitcher 의 swipe override 방식)
static bool gSwTracking = false, gSwFired = false, gSwVertical = false;
static Conf gTpConf; static double gTpConfTime = -1;
static Conf conf_cached(void) {                              // 제스처 이벤트는 자주 와서 설정은 0.5초마다만 읽음
    if (now_s() - gTpConfTime > 0.5) { gTpConf = read_conf(); gTpConfTime = now_s(); }
    return gTpConf;
}
static void swipe_fire(double value) {
    gSwFired = true;
    if (gSwVertical) {                                        // 위아래: 받은 값의 부호 그대로 빠른 신호로
        bool up = value * gTpConf.mc_sign > 0;
        dispatch_async(gQueue, ^{ gGen++; Conf c = read_conf(); gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
                                  mc_toggle(up, up ? "위로 쓸기" : "아래로 쓸기"); });
        return;
    }
    bool right = value * gNat > 0;                            // '자연스러운 스크롤' 설정까지 맞춰서 실제 방향으로
    uint64_t gen = ++gGen; gKeyAt = now_s();                  // 입력 순서는 받은 때 정함
    dispatch_async(gQueue, ^{ Conf c = read_conf(); bool r = c.reverse ? !right : right;   // 메뉴 "방향 반대로" 는 트랙패드에만
                              nav_step(gen, r, false, r ? "쓸기 →" : "쓸기 ←"); });
}
static CGEventRef trackpad(CGEventRef e) {
    int64_t et = CGEventGetIntegerValueField(e, F_TYPE);
    if (et != DOCK && et != GESTURE) return e;
    if (atomic_load(&gOwn) > 0 && now_s() - gLastPost > 1.0) atomic_store(&gOwn, 0);   // 남은 숫자는 버림
    if (atomic_load(&gOwn) > 0) { atomic_fetch_sub(&gOwn, 1); return e; }               // 우리가 보낸 것
    if (et == DOCK && (pid_t)CGEventGetIntegerValueField(e, kCGEventSourceUnixProcessID) == 0) record_gesture(e);
    Conf c = conf_cached();
    if (!c.trackpad || !c.enabled) { gSwTracking = false; return e; }
    if ((pid_t)CGEventGetIntegerValueField(e, kCGEventSourceUnixProcessID) != 0) return e;   // 다른 앱이 만든 이벤트
    if (et == GESTURE) return gSwTracking ? NULL : e;
    if (CGEventGetIntegerValueField(e, F_HIDTYPE) != DOCKSWIPE) return e;
    gSwVertical = CGEventGetIntegerValueField(e, F_MOTION) != 1;
    if (gSwVertical && !c.mc) return e;                       // 위아래는 mission_control 켰을 때만
    switch (CGEventGetIntegerValueField(e, F_PHASE)) {
    case BEGAN: gSwTracking = true; gSwFired = false; return NULL;
    case CHANGED: {
        if (!gSwTracking) return e;
        double pr = CGEventGetDoubleValueField(e, F_PROGRESS);
        if (!gSwFired && pr != 0.0) swipe_fire(pr);
        return NULL;
    }
    case ENDED: {
        if (!gSwTracking) return e;
        double v = CGEventGetDoubleValueField(e, F_VELX);
        if (!gSwFired && v != 0.0) swipe_fire(v);
        gSwTracking = false; gSwFired = false;
        // Dock 이 제스처를 닫을 수 있게 끝 신호는 보내되, 움직임은 0 으로 지워서 한 번 더 넘어가지 않게 함
        if (!gModern) return NULL;                             // 예전 방식은 끝 신호를 그냥 막음
        CGEventSetDoubleValueField(e, F_PROGRESS, 0.0);
        CGEventSetDoubleValueField(e, F_VELX, 0.0);
        CGEventSetDoubleValueField(e, F_VELY, 0.0);
        return e;
    }
    case 8: gSwTracking = false; gSwFired = false; return NULL;   // 취소
    default: return gSwTracking ? NULL : e;
    }
}

// ───────────── 창을 끌어 화면 끝에 대면 바로 옆 데스크탑으로 (설정 drag_switch = on) ─────────────
// macOS 기본은 끝에서 잠깐 기다린 뒤 약 1초 걸려 넘어감. 여기선 끝에 닿자마자 nav_step() 으로 넘김.
// 마우스 이벤트는 절대 바꾸거나 막지 않음 (항상 그대로 통과). 무거운 일은 전부 gDragQ 에서 함.
// 창 끌기 판단: 누를 때 커서 밑 일반 창(층 0)을 기억해 두고, 누른 채로 그 창 위치만 바뀌면(크기는 그대로) 창 끌기로 봄.
//   → 글자 선택, 파일 끌기, 창 크기 조절은 안 걸림
#define DRAG_EDGE_PX   2.0     // 화면 끝에서 이 안쪽이면 닿은 걸로 봄
#define DRAG_COOLDOWN  0.45    // 끝에 계속 대고 있으면 이 간격으로 한 칸씩
#define DRAG_REARM_PX  30.0    // 끝에서 이만큼 떨어졌다 다시 오면 쿨다운 전이라도 다시 넘김
#define DRAG_MIN_GAP   0.15    // 그래도 이 간격보다 빨리는 안 넘김
#define DRAG_POLL      0.05    // 창이 움직였는지 확인하는 최소 간격
#define DRAG_DWELL     0.25    // 끝에 이만큼 머물러야 넘김. 바로 놓으면 macOS 15+ 끝 타일(반 화면 채우기)이 그대로 됨
// Option 을 누른 채 끌면 넘기지 않음 (macOS 타일 쪽으로 양보)
static dispatch_queue_t gDragQ;
static struct {
    bool down, dragging;                 // 왼쪽 버튼 누름, 창 끌기로 확인됨
    CGWindowID wid; CGRect start;        // 누를 때 커서 밑 창과 그때 위치·크기
    double lastPoll, lastFire;
    int lastSide;                        // 마지막에 넘긴 쪽: -1 왼쪽, 1 오른쪽, 0 없음
    bool armed;                          // 끝에서 충분히 떨어졌다 왔으면 true
    int edgeSide; double edgeSince;      // 지금 닿아 있는 끝과 닿기 시작한 때 (머무름 재기용)
    bool alt;                            // 마지막 이벤트 때 Option 눌림
    CGPoint pt;                          // 마지막 커서 위치
    CGRect disp[16]; uint32_t nd;        // 누를 때 읽어 둔 화면 배치
    uint64_t gen;                        // 누를 때마다 바뀜 (예약해 둔 재확인 취소용)
} gDrag;
static bool num_int(CFDictionaryRef d, CFStringRef k, int64_t *out) {
    CFNumberRef n = CFDictionaryGetValue(d, k); return n && CFNumberGetValue(n, kCFNumberSInt64Type, out);
}
// 커서 밑 맨 위 일반 창 (우리 앱, Dock, 투명 창은 뺌). 없으면 0
static CGWindowID window_at(CGPoint p, CGRect *bounds) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return 0;
    CGWindowID found = 0; int64_t me = getpid();
    for (CFIndex i = 0; i < CFArrayGetCount(list) && !found; i++) {   // 앞에 있는 창부터 옴
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int64_t layer = -1, pid = 0, wid = 0;
        if (!num_int(w, kCGWindowLayer, &layer) || layer != 0) continue;
        num_int(w, kCGWindowOwnerPID, &pid);
        if (pid == me) continue;
        CFNumberRef an = CFDictionaryGetValue(w, kCGWindowAlpha); double alpha = 1;
        if (an) CFNumberGetValue(an, kCFNumberDoubleType, &alpha);
        if (alpha <= 0) continue;
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (owner && CFEqual(owner, CFSTR("Dock"))) continue;
        CGRect r; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds);
        if (!bd || !CGRectMakeWithDictionaryRepresentation(bd, &r) || !CGRectContainsPoint(r, p)) continue;
        if (!num_int(w, kCGWindowNumber, &wid)) continue;
        found = (CGWindowID)wid; *bounds = r;
    }
    CFRelease(list);
    return found;
}
static bool window_bounds(CGWindowID wid, CGRect *r) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, wid);
    if (!list) return false;
    bool ok = false;
    if (CFArrayGetCount(list) > 0) {
        CFDictionaryRef bd = CFDictionaryGetValue(CFArrayGetValueAtIndex(list, 0), kCGWindowBounds);
        ok = bd && CGRectMakeWithDictionaryRepresentation(bd, r);
    }
    CFRelease(list);
    return ok;
}
// 커서가 화면 배치 전체의 바깥 끝에 닿았는지: -1 왼쪽, 1 오른쪽, 0 아님.
// 옆에 다른 화면이 붙어 있는 쪽은 끝이 아님 (커서가 그 화면으로 넘어가니까)
static int edge_side(CGPoint p, double *dist) {
    *dist = 1e9;
    for (uint32_t i = 0; i < gDrag.nd; i++) {
        CGRect d = gDrag.disp[i];
        if (p.x < CGRectGetMinX(d) || p.x >= CGRectGetMaxX(d) || p.y < CGRectGetMinY(d) || p.y >= CGRectGetMaxY(d)) continue;
        bool openL = true, openR = true;
        for (uint32_t j = 0; j < gDrag.nd; j++) {
            if (j == i) continue;
            CGRect o = gDrag.disp[j];
            if (p.y < CGRectGetMinY(o) || p.y >= CGRectGetMaxY(o)) continue;
            if (fabs(CGRectGetMaxX(o) - CGRectGetMinX(d)) < 1.0) openL = false;
            if (fabs(CGRectGetMinX(o) - CGRectGetMaxX(d)) < 1.0) openR = false;
        }
        double dl = p.x - CGRectGetMinX(d), dr = (CGRectGetMaxX(d) - 1.0) - p.x;   // 커서는 MaxX-1 까지만 감
        if (openL && dl < *dist) *dist = dl;
        if (openR && dr < *dist) *dist = dr;
        if (openL && dl <= DRAG_EDGE_PX) return -1;
        if (openR && dr <= DRAG_EDGE_PX) return 1;
        return 0;
    }
    return 0;
}
static void drag_check(void); static bool move_hops(CFIndex at, CFIndex dest, int desktop);
// 끝에 대고 가만히 있으면 마우스 이벤트가 안 와서, delay 초 뒤에 한 번 더 봄
static void drag_recheck_later(double delay) {
    uint64_t gen = gDrag.gen;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay * 1e9) + 10 * NSEC_PER_MSEC), gDragQ, ^{
        if (gen == gDrag.gen && gDrag.down && gDrag.dragging) drag_check();
    });
}
static void drag_check(void) {
    double dist; int side = edge_side(gDrag.pt, &dist);
    if (!side) { gDrag.edgeSide = 0; if (dist > DRAG_REARM_PX) gDrag.armed = true; return; }
    double t = now_s();
    if (gDrag.alt) { gDrag.edgeSide = 0; return; }                  // Option → macOS 타일에 맡김
    if (side != gDrag.edgeSide) {                                    // 끝에 막 닿음 → 머무름 재기 시작
        if (gDebug) LOG("창 끌기: %s 끝에 닿음 (%.0f,%.0f)\n", side > 0 ? "오른쪽" : "왼쪽", gDrag.pt.x, gDrag.pt.y);
        gDrag.edgeSide = side; gDrag.edgeSince = t;
        drag_recheck_later(DRAG_DWELL);
        return;
    }
    if (t - gDrag.edgeSince < DRAG_DWELL) return;                    // 아직 덜 머묾 (재확인 예약돼 있음)
    double since = t - gDrag.lastFire;
    bool ok = since >= DRAG_COOLDOWN || side != gDrag.lastSide || (gDrag.armed && since >= DRAG_MIN_GAP);
    if (!ok) return;
    gDrag.lastFire = t; gDrag.lastSide = side; gDrag.armed = false;
    bool right = side > 0;
    LOG("창 끌기 → %s 끝 → 옆 데스크탑으로 (끝에 닿고 %.0fms)\n", right ? "오른쪽" : "왼쪽", (t - gDrag.edgeSince) * 1000);
    uint64_t gen = ++gGen;
    // 창을 잡고 있는 동안은 Dock 이 우리 스와이프를 버려서 macOS 단축키로 넘김 (move_hops 설명)
    dispatch_async(gQueue, ^{
        CFIndex idx, n, desk[16]; int nd;
        if (gen != gGen || !space_real(&idx, &n, desk, &nd) || (right ? idx + 1 >= n : idx <= 0)) return;   // 끝 칸
        gNavTarget = -1; gPredTime = 0;
        move_hops(idx, right ? idx + 1 : idx - 1, 0);
    });
    drag_recheck_later(DRAG_COOLDOWN);
}
static void drag_mouse(CGEventType type, CGPoint p, bool alt, bool on) {
    dispatch_async(gDragQ, ^{
        gDrag.pt = p; gDrag.alt = alt;
        if (type == kCGEventLeftMouseDown) {
            gDrag.gen++; gDrag.down = false; gDrag.dragging = false;
            if (!on) return;
            gDrag.wid = window_at(p, &gDrag.start);
            if (!gDrag.wid) return;
            CGDirectDisplayID ids[16]; uint32_t n = 0;
            if (CGGetActiveDisplayList(16, ids, &n) != kCGErrorSuccess) n = 0;
            for (uint32_t i = 0; i < n; i++) gDrag.disp[i] = CGDisplayBounds(ids[i]);
            gDrag.nd = n;
            gDrag.down = true; gDrag.lastPoll = now_s(); gDrag.lastSide = 0; gDrag.lastFire = 0; gDrag.armed = true;
            gDrag.edgeSide = 0; gDrag.edgeSince = 0;
            return;
        }
        if (type == kCGEventLeftMouseUp) { gDrag.gen++; gDrag.down = false; gDrag.dragging = false; return; }
        if (!gDrag.down) return;                                  // 드래그
        if (!gDrag.dragging) {
            double t = now_s();
            if (t - gDrag.lastPoll < DRAG_POLL) return;
            gDrag.lastPoll = t;
            CGRect r;
            if (!window_bounds(gDrag.wid, &r)) { gDrag.down = false; return; }
            bool moved = r.origin.x != gDrag.start.origin.x || r.origin.y != gDrag.start.origin.y;
            bool sameSize = fabs(r.size.width - gDrag.start.size.width) < 1 && fabs(r.size.height - gDrag.start.size.height) < 1;
            if (!moved) return;
            if (!sameSize) { gDrag.down = false; return; }        // 크기 조절 중 → 이번엔 안 봄
            gDrag.dragging = true;
        }
        drag_check();
    });
}

// 마우스는 따로 '보기만 하는' 탭으로 받음 → macOS 가 우리를 기다리지 않아서 마우스가 늦어질 일이 없음
static CFMachPortRef gMouseTap;
static _Atomic double gUpAt = -10; static _Atomic float gUpX = 0, gUpY = 0;   // 마지막으로 왼쪽 버튼을 뗀 때와 자리 (Dock 을 눌렀는지 보는 용)
static _Atomic int gFloatPid; static dispatch_queue_t gAppQ; static void float_dock_click(double up);
static CGEventRef mouse_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) == MOVE_TAG) {
        if (type == kCGEventLeftMouseDown) { gMoveSeen++; gMoveFlags = CGEventGetFlags(e); }
        return e;
    }
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(gMouseTap, true); return e;
    }
    if (type == kCGEventLeftMouseDown || type == kCGEventLeftMouseDragged || type == kCGEventLeftMouseUp) {
        bool on = false;
        if (type == kCGEventLeftMouseDown) { Conf c = conf_cached(); on = c.enabled && c.drag_switch; }
        bool alt = (CGEventGetFlags(e) & kCGEventFlagMaskAlternate) != 0;
        if (type == kCGEventLeftMouseUp) { CGPoint p = CGEventGetLocation(e); gUpX = (float)p.x; gUpY = (float)p.y; double up = now_s(); gUpAt = up;
            if (gFloatPid) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), gAppQ, ^{ float_dock_click(up); }); }
        drag_mouse(type, CGEventGetLocation(e), alt, on);
    }
    return e;                                                 // 마우스 이벤트는 항상 그대로
}

static bool window_bounds(CGWindowID wid, CGRect *r); static CFArrayRef spaces_of(int cid, const CGWindowID *wids, int n);
static bool has_space(CFArrayRef spaces, uint64_t sid); static Conf conf_cached(void);
// ───────────── 지금 창을 다른 데스크탑으로 (Ctrl+Shift+←/→, Ctrl+Shift+숫자, 설정 move_window = on) ─────────────
// 다른 앱 창의 데스크탑을 바꾸는 비공개 함수들은 macOS 가 막아 둠 (시험: 세 가지 다 안 옮겨짐).
// → 창 제목 줄을 마우스로 잡은 채(만든 신호) 데스크탑을 넘기면 macOS 가 창을 같이 데려감. 끝나면 커서를 원래 자리로 돌림.
// 잡았는지는 창이 따라올 때까지 조금씩(최대 16px) 끌어서 확인하고, 안 따라오면 데스크탑도 안 넘김 (창만 두고 가지 않게).
// 2px 만 끌었을 때는 안 잡혔음. Tangram(0.4.6~)은 MOVE_TAG 신호를 무시해서 배치한 창 크기를 되돌리지 않음
static void (*gAppJumped)(int pid);
static void move_mouse(CGEventType type, CGPoint p) {
    CGEventRef e = CGEventCreateMouseEvent(NULL, type, p, kCGMouseButtonLeft);
    if (!e) return;
    CGEventSetFlags(e, 0);                                    // 누르고 있는 Ctrl(오른쪽 클릭이 됨)·Shift 를 지움
    CGEventSetIntegerValueField(e, kCGMouseEventClickState, 1);   // 연달아 보내도 제목 줄 두 번 누르기(확대)가 안 되게
    CGEventSetIntegerValueField(e, kCGEventSourceUserData, MOVE_TAG);
    CGEventPost(kCGHIDEventTap, e); CFRelease(e);
}
static bool ax_rect(AXUIElementRef el, CGRect *r) {
    CFTypeRef pv = NULL, sv = NULL;
    bool ok = AXUIElementCopyAttributeValue(el, kAXPositionAttribute, &pv) == kAXErrorSuccess && pv
           && AXUIElementCopyAttributeValue(el, kAXSizeAttribute, &sv) == kAXErrorSuccess && sv
           && AXValueGetValue(pv, kAXValueTypeCGPoint, &r->origin) && AXValueGetValue(sv, kAXValueTypeCGSize, &r->size);
    if (pv) CFRelease(pv);
    if (sv) CFRelease(sv);
    return ok;
}
static bool ax_child_rect(AXUIElementRef win, CFStringRef attr, CGRect *r) {
    CFTypeRef b = NULL;
    bool ok = AXUIElementCopyAttributeValue(win, attr, &b) == kAXErrorSuccess && b && ax_rect(b, r);
    if (b) CFRelease(b);
    return ok;
}
// p 가 눌러도 되는 빈 제목 줄인지: 맨 위가 그 창이고, 버튼·탭·입력칸·웹 내용이 아님
static CGWindowID click_target(CGPoint p);
static bool grab_ok(AXUIElementRef app, CGWindowID wid, CGPoint p) {
    CGRect b;
    if (window_at(p, &b) != wid) return false;
    CGWindowID hit = click_target(p); if (hit && hit != wid) return false;   // 눌러도 다른 창이 받는 자리
    AXUIElementRef el = NULL; CFTypeRef role = NULL; bool ok = true;
    if (AXUIElementCopyElementAtPosition(app, p.x, p.y, &el) != kAXErrorSuccess || !el) return false;
    if (AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &role) == kAXErrorSuccess && role) {
        CFStringRef allow[] = { CFSTR("AXWindow"), CFSTR("AXGroup"), CFSTR("AXToolbar"), CFSTR("AXStaticText"), CFSTR("AXTabGroup"), CFSTR("AXSplitGroup"), CFSTR("AXUnknown") };
        ok = false;
        for (int i = 0; i < 7 && !ok; i++) ok = CFEqual(role, allow[i]);
        CFRelease(role);
    }
    CFRelease(el);
    return ok;
}
// 잡을 자리 후보 (좋은 것부터). 창 버튼 오른쪽 → 왼쪽 → 제목 줄 가운데들
static int grab_points(AXUIElementRef app, AXUIElementRef win, CGWindowID wid, CGRect w, CGPoint *out) {
    CGRect cb, zb; CGPoint c[8]; int n = 0, k = 0;
    bool hc = ax_child_rect(win, kAXCloseButtonAttribute, &cb), hz = ax_child_rect(win, kAXZoomButtonAttribute, &zb);
    double y = hc ? CGRectGetMidY(cb) : w.origin.y + 12;
    // 높이는 닫기 버튼 것을 씀 (iTerm 은 확대 버튼 높이를 창 밖으로 알려 줌). iTerm 은 버튼과 탭 사이가 8px 뿐이라 4px 도 봄
    if (hz) for (int d = 8; d >= 4; d -= 4) c[n++] = CGPointMake(CGRectGetMaxX(zb) + d, hc ? y : CGRectGetMidY(zb));
    if (hc && cb.origin.x - w.origin.x >= 12) c[n++] = CGPointMake(cb.origin.x - 5, y);
    c[n++] = CGPointMake(CGRectGetMaxX(w) - 12, y);           // 탭 줄 오른쪽 끝 빈 곳 (iTerm)
    c[n++] = CGPointMake(CGRectGetMidX(w), y);
    c[n++] = CGPointMake(w.origin.x + w.size.width * 0.3, y);
    c[n++] = CGPointMake(w.origin.x + w.size.width * 0.8, y);
    for (int i = 0; i < n; i++) if (grab_ok(app, wid, c[i])) out[k++] = c[i];
    return k;
}
// 창을 잡고 있는 동안 한 칸 넘기기. 이때는 Dock 이 우리 스와이프 신호를 버림 (로그: 5번 보내 5번 다 안 먹음)
// → macOS 의 '왼쪽/오른쪽 스페이스' 단축키(79/81, 보통 Ctrl+←/→)를 대신 누름. macOS 속도로 넘어감.
extern CGError CGSGetSymbolicHotKeyValue(int key, uint16_t *ch, uint16_t *kc, uint32_t *mods);
extern bool CGSIsSymbolicHotKeyEnabled(int key);
#define MOVE_HOP_S 0.8
static bool press_key(int id) {
    uint16_t ch = 0, kc = 0; uint32_t mods = 0;
    if (!CGSIsSymbolicHotKeyEnabled(id) || CGSGetSymbolicHotKeyValue(id, &ch, &kc, &mods) != kCGErrorSuccess || kc == 0xffff) {
        LOG("창 보내기: macOS 의 스페이스 이동 단축키가 꺼져 있어서 못 함\n"); return false;
    }
    gLastOwnSwitch = now_s();
    for (int down = 1; down >= 0; down--) {
        CGEventRef e = CGEventCreateKeyboardEvent(NULL, kc, down);
        if (!e) return false;
        CGEventSetFlags(e, (CGEventFlags)mods);               // 누르고 있는 Shift 는 뺌
        CGEventSetIntegerValueField(e, kCGEventSourceUserData, MOVE_TAG);   // 우리 탭은 그대로 통과시킴
        CGEventPost(kCGHIDEventTap, e); CFRelease(e);
        usleep(8000);
    }
    return true;
}
// at → dest. Dock 은 단축키로 넘길 때 한 번에 0.25초를 쓰고(코드에 박혀 있음), 넘기는 중에 온 키와 스와이프는 버림.
// desktop(데스크탑 번호)의 '데스크탑 N 으로 전환' 단축키(118~)가 켜져 있으면 여러 칸도 한 번에, 아니면 한 칸씩.
static bool move_hops(CFIndex at, CFIndex dest, int desktop) {
    double t0 = now_s(); CFIndex from = at; bool direct = false;
    if (labs((long)(dest - at)) > 1 && desktop >= 1 && desktop <= 10 && CGSIsSymbolicHotKeyEnabled(117 + desktop)) direct = true;
    while (at != dest) {
        if (!press_key(direct ? 117 + desktop : dest > at ? 81 : 79)) break;
        double t = now_s(); CFIndex now = at;
        while ((now = real_idx()) == at && now_s() - t < MOVE_HOP_S) usleep(4000);
        if (now < 0) break;
        if (now == at) { if (direct) { direct = false; continue; } break; }   // 번호 단축키가 안 먹으면 한 칸씩
        at = now;
        if (at != dest) usleep(40000);                        // 애니메이션 끝자락에 누르면 버려짐
    }
    gLastOwnSwitch = now_s();
    if (gDebug) LOG("  칸 %ld → %ld%s: %s (%.0fms)\n", (long)from, (long)dest, direct ? " 한 번에" : "", at == dest ? "넘어감" : "안 넘어감", (now_s() - t0) * 1000);
    return at == dest;
}
// 설정한 슬라이드 속도(우리 스와이프)로는 못 함: 스와이프를 시작해 두면 창이 안 끌리고(마우스를 먼저 눌러도 같음),
// 창을 끄는 중엔 Dock 이 스와이프를 버림 → macOS 단축키로만 넘김
static bool window_here(CGWindowID wid) {
    int cid = CGSMainConnectionID();
    CFArrayRef sp = spaces_of(cid, &wid, 1); bool ok = has_space(sp, CGSGetActiveSpace(cid)); if (sp) CFRelease(sp);
    return ok;
}
#define GRAB_WAIT 0.3      // 창이 따라오길 기다리는 시간 (기록: 잡힐 땐 늘 0.08초 안, 안 잡힐 땐 0.8초를 기다려도 안 잡힘)
#define GRAB_TRIES 5       // 안 잡히면 놓았다가 다시 (기록: 바로 다시 잡으면 되기도 함)
// 창을 잡고 있는 동안 진짜 마우스·트랙패드 움직임을 막음 (조금만 움직여도 가짜 끌기가 깨질 수 있음). 이때만 켬
static CFMachPortRef gHoldTap; static _Atomic int gRealMouse = 0;
static CGEventRef hold_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) return e;
    if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) == MOVE_TAG) return e;
    gRealMouse++;
    return NULL;
}
static void hold_mouse(bool on) {
    if (on) gRealMouse = 0;
    if (gHoldTap) CGEventTapEnable(gHoldTap, on);
    if (!on) CGAssociateMouseAndMouseCursorPosition(true);    // 커서를 옮긴 뒤 마우스가 잠깐 멈추지 않게
}
static CGWindowID click_target(CGPoint p) {                      // 그 자리를 누르면 받을 창 (기록용, 0 = 모름)
    static int (*f)(int, int, int, int, CGPoint *, CGPoint *, uint32_t *, int *); static dispatch_once_t once;
    dispatch_once(&once, ^{ *(void **)&f = dlsym(RTLD_DEFAULT, "SLSFindWindowAndOwner"); });
    CGPoint o; uint32_t w = 0; int c = 0;
    return f && f(CGSMainConnectionID(), 0, 1, 0, &p, &o, &w, &c) == 0 ? w : 0;
}
// p 를 눌러 창이 따라올 때까지 끎
static bool grab(CGWindowID wid, CGRect w, CGPoint p) {
    int seen = gMoveSeen, px = 0, step = 0; CGRect q = w; bool held = false; CGWindowID hit = click_target(p);
    move_mouse(kCGEventMouseMoved, p); usleep(6000);
    move_mouse(kCGEventLeftMouseDown, p); usleep(12000);
    double t0 = now_s();
    // 창을 옮기는 건 앱(iTerm 등)이 직접 해서 늦게 따라올 수 있음 → 거리는 16px 로 묶고 GRAB_WAIT 초까지 계속 끌어 봄
    while (!held && now_s() - t0 < GRAB_WAIT) {
        step++; px = step <= 4 ? step * 4 : (step & 1 ? 14 : 16);
        move_mouse(kCGEventLeftMouseDragged, CGPointMake(p.x, p.y + px));
        for (int k = 0; k < 2 && !held; k++) {
            usleep(4000); held = window_bounds(wid, &q) && fabs(q.origin.y - w.origin.y) >= 1 && fabs(q.size.height - w.size.height) < 1;
        }
    }
    if (gDebug || !held) LOG("  잡기: 자리 %.0f,%.0f, %dpx %.0fms → %s (창 %+.0f,%+.0f 크기 %+.0f, 신호 %s, 그 자리 창 %u / 보낼 창 %u, 진짜 마우스 %d번)\n", p.x - w.origin.x, p.y - w.origin.y, px, (now_s() - t0) * 1000,
                    held ? "잡힘" : "안 잡힘", q.origin.x - w.origin.x, q.origin.y - w.origin.y, q.size.height - w.size.height, gMoveSeen > seen ? "들어감" : "안 들어감", hit, wid, (int)gRealMouse);
    return held;
}
static void let_go(CGPoint p) {                               // 끈 만큼 되돌리고 놓음
    move_mouse(kCGEventLeftMouseDragged, p); usleep(8000);
    move_mouse(kCGEventLeftMouseUp, p); usleep(8000);
}
// 넘어간 뒤 창도 새 데스크탑에 올라올 때까지 (너무 일찍 놓으면 창이 뒤에 남을 수 있음)
static void settle(CGWindowID wid, int minMs, int maxMs) {
    double t = now_s(); usleep(minMs * 1000);
    while (!window_here(wid) && (now_s() - t) * 1000 < maxMs) usleep(5000);
    if (gDebug) LOG("  놓기 전 기다림 %.0fms\n", (now_s() - t) * 1000);
}
// dir: -1 왼쪽, 1 오른쪽, 0 이면 desktop 번으로. gQueue 에서 부름
static void move_window(int dir, int desktop, double pressed) {
    if (now_s() - pressed > 1.0) { LOG("창 보내기: 늦게 차례가 와서 버림\n"); return; }
    if (overlay_state() != 0 || CGEventSourceButtonState(kCGEventSourceStateHIDSystemState, kCGMouseButtonLeft)) return;
    CFIndex idx, n, desk[16]; int nd, cur = 0;
    if (!space_real(&idx, &n, desk, &nd)) return;
    for (int i = 0; i < nd; i++) if (desk[i] == idx) cur = i + 1;
    int to = dir ? cur + dir : desktop;
    if (!cur || to < 1 || to > nd || to == cur) { if (gDebug) LOG("창 보내기: %d번 → %d번 갈 수 없음\n", cur, to); return; }
    // 지금 쓰는 창
    AXUIElementRef sys = AXUIElementCreateSystemWide(), app = NULL, win = NULL;
    AXUIElementSetMessagingTimeout(sys, 0.3f);
    CGWindowID wid = 0; CGRect w; pid_t pid = 0; CGPoint pts[8]; int np = 0; CFTypeRef full = NULL;
    AXUIElementCopyAttributeValue(sys, kAXFocusedApplicationAttribute, (CFTypeRef *)&app);
    if (app) { AXUIElementSetMessagingTimeout(app, 0.3f); AXUIElementGetPid(app, &pid); AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, (CFTypeRef *)&win); }
    if (win) AXUIElementCopyAttributeValue(win, CFSTR("AXFullScreen"), &full);
    bool isFull = full && CFGetTypeID(full) == CFBooleanGetTypeID() && CFBooleanGetValue(full);
    if (full) CFRelease(full);
    if (win && !isFull && _AXUIElementGetWindow(win, &wid) == kAXErrorSuccess && wid && window_bounds(wid, &w)) np = grab_points(app, win, wid, w, pts);
    if (!np) { LOG("창 보내기: pid %d 창 %u 잡을 자리를 못 찾음%s → 안 함\n", (int)pid, wid, isFull ? " (전체 화면)" : ""); goto out; }
    {
        CGEventRef ce = CGEventCreate(NULL); CGPoint back = ce ? CGEventGetLocation(ce) : pts[0]; if (ce) CFRelease(ce);
        ++gGen; gNavTarget = -1; gPredTime = 0;               // 돌던 다른 이동은 그만
        if (gAppJumped) gAppJumped((int)pid);                 // 넘어가면 이 앱을 다시 앞으로
        bool held = false; CGPoint p = pts[0];
        hold_mouse(true);
        for (int i = 0; i < GRAB_TRIES && !held; i++) {
            p = pts[i % (np < 4 ? np : 4)]; held = grab(wid, w, p);
            if (!held) { let_go(p); usleep(15000); }
        }
        if (!held) { LOG("창 보내기: pid %d 창이 안 잡힘 → 데스크탑도 안 넘김\n", (int)pid); CGWarpMouseCursorPosition(back); hold_mouse(false); goto out; }
        if (move_hops(idx, desk[to - 1], to)) settle(wid, 15, 120);   // 전체 화면 칸도 한 칸으로 셈
        let_go(p);
        CGWarpMouseCursorPosition(back); hold_mouse(false);
        AXUIElementPerformAction(win, kAXRaiseAction);
        CFArrayRef sp = spaces_of(CGSMainConnectionID(), &wid, 1);
        bool there = has_space(sp, CGSGetActiveSpace(CGSMainConnectionID())) && real_idx() == desk[to - 1];
        if (sp) CFRelease(sp);
        LOG("창 보내기: pid %d 창 %u, %d번 → %d번 %s (누르고 %.0fms)\n", (int)pid, wid, cur, to, there ? "OK" : "실패", (now_s() - pressed) * 1000);
    }
out:
    if (win) CFRelease(win);
    if (app) CFRelease(app);
    CFRelease(sys);
}
static bool move_wanted(int64_t kc) {
    if (!conf_cached().move_window) return false;
    if (kc != 123 && kc != 124) return true;
    uint32_t n = 0;                                           // ←/→ 는 Tangram 의 '다른 모니터로' 와 같은 키 → 모니터가 하나일 때만 씀
    return CGGetActiveDisplayList(0, NULL, &n) == kCGErrorSuccess && n == 1;
}

static _Atomic int gMcPending = 0;                            // 작업 줄에 쌓여 있는 Ctrl+↑/↓ 수
// Ctrl+↑/↓ 를 새로 누름
static void mc_press(bool upKey) {
    // 다른 이동(Ctrl+숫자가 Mission Control 잠김을 기다리는 중 등)으로 작업 줄이 막혀 있는 동안 누른 Ctrl+↑ 가
    // 줄에 쌓였다가 나중에 한꺼번에 돌아서, 열고 닫기를 몇 번이나 반복했음 (로그: 80ms 간격으로 8번).
    // → 줄에 더 새로 누른 게 있으면 이건 건너뛰고(마지막 것만), 누른 지 0.4초 넘게 지난 것도 버림
    double pressed = now_s();
    atomic_fetch_add(&gMcPending, 1);
    dispatch_async(gQueue, ^{
        int left = atomic_fetch_sub(&gMcPending, 1) - 1;
        double late = now_s() - pressed;
        if (left > 0) { LOG("%s 건너뜀 (그 뒤에 또 누름)\n", upKey ? "Ctrl+↑" : "Ctrl+↓"); return; }
        if (late > 0.4) { LOG("%s 버림 (다른 이동 때문에 %.0fms 늦게 차례가 옴)\n", upKey ? "Ctrl+↑" : "Ctrl+↓", late * 1000); return; }
        gGen++; mc_key(upKey, read_conf());
    });
}
// Ctrl+←/→, Ctrl+숫자를 누름
static void move_press(int64_t kc, bool held) {
    int desktop = desktop_of(kc);
    uint64_t gen = ++gGen; gKeyAt = now_s();                  // 진행 중인 숫자 이동은 여기서 멈춤
    if (desktop) dispatch_async(gQueue, ^{ jump_step(gen, desktop, 0); });
    else {
        bool key_right = kc == 124;
        dispatch_async(gQueue, ^{ nav_step(gen, key_right, held, key_right ? "Ctrl+→" : "Ctrl+←"); });
    }
}
// 비밀번호 칸(보안 입력)에서는 탭이 키를 못 받아서 securekeys.m 이 단축키로 받아 여기로 넘김. 조건은 탭과 같음
bool engine_debug(void) { return gDebug; }
bool engine_key_wanted(int kc) {
    Conf c = read_conf();
    if (!c.enabled) return false;
    if (kc == 126 || kc == 125) return c.mc;
    int d = desktop_of(kc);
    return kc == 123 || kc == 124 || (d && (d <= gKeys || d <= desktop_count()));
}
void engine_key(int kc) {
    if (!engine_key_wanted(kc)) return;
    if (gDebug) LOG("비밀번호 칸에서 단축키로 받음 (키 %d)\n", kc);
    if (kc == 126 || kc == 125) mc_press(kc == 126); else move_press(kc, false);
}

static _Atomic double gCmdTabAt = -100;                       // 마지막으로 Cmd+Tab 을 누른 때 (앱을 직접 고른 건지 보는 용)
static CGEventRef tap_cb_inner(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u);
static CGEventRef tap_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    double t0 = now_s();
    CGEventRef r = tap_cb_inner(proxy, type, e, u);
    double ms = (now_s() - t0) * 1000;
    if (ms > 50) LOG("키·트랙패드 처리에 %.0fms 걸림 (종류 %d)\n", ms, (int)type);
    return r;
}
static CGEventRef tap_cb_inner(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(gTap, true); return e;
    }
    if (type != kCGEventKeyDown && type != kCGEventKeyUp) return trackpad(e);
    if (CGEventGetIntegerValueField(e, kCGEventSourceUserData) == MOVE_TAG) return e;   // 창 보내기가 누른 macOS 단축키
    int64_t kc = CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode);
    if (kc == 48 && type == kCGEventKeyDown && (CGEventGetFlags(e) & kCGEventFlagMaskCommand)) gCmdTabAt = now_s();
    int desktop = desktop_of(kc);
    bool vkey = kc == 126 || kc == 125;                       // ↑ ↓
    // Mission Control 키(F3, 키코드 160)로 연 경우도 클릭을 빠르게 처리하게: 열린 걸 확인하면 클릭 탭을 켬
    // (화면 구석·Dock 으로 연 경우는 알 길이 없어서 macOS 속도 그대로)
    if (kc == 160 && type == kCGEventKeyDown && conf_cached().mc && conf_cached().enabled) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 350 * NSEC_PER_MSEC), gQueue, ^{
            if (overlay_state() == 1) { gMcMaybe = true; click_tap_arm(true); if (gDebug) LOG("Mission Control 키로 열림 → 클릭 빠르게 처리\n"); }
        });
        return e;
    }
    if (kc == 53 && conf_cached().mc && conf_cached().enabled) {   // Esc: Mission Control·앱 Exposé 가 열려 있으면 빠르게 닫음
        CGEventFlags ef = CGEventGetFlags(e);
        if (!(ef & (kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate | kCGEventFlagMaskControl))) {
            if (type == kCGEventKeyDown) {
                int st = overlay_state();
                if (st == 0) { gEscSwallowed = false; return e; }
                gEscSwallowed = true;
                dispatch_async(gQueue, ^{ Conf c = read_conf(); gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
                                          if (gDebug) LOG("Esc → 빠르게 닫음\n"); send_v(st == 2); gMcOpenedAt = -1000; gMcMaybe = false; mc_mark(0); });
                return NULL;
            }
            if (gEscSwallowed) { gEscSwallowed = false; return NULL; }   // 막은 Esc 의 keyUp 도 막음
        }
        return e;
    }
    if (kc != 123 && kc != 124 && !desktop && !vkey) return e;   // ← → ↑ ↓ 숫자 말고는 그냥 통과
    CGEventFlags f = CGEventGetFlags(e);
    // Ctrl+Shift+←/→, Ctrl+Shift+숫자: 지금 창을 그 데스크탑으로
    if (!vkey && (f & kCGEventFlagMaskControl) && (f & kCGEventFlagMaskShift) && !(f & (kCGEventFlagMaskCommand | kCGEventFlagMaskAlternate))
        && conf_cached().enabled && move_wanted(kc)) {
        if (type == kCGEventKeyDown && !CGEventGetIntegerValueField(e, kCGKeyboardEventAutorepeat)) {
            int dir = kc == 123 ? -1 : kc == 124 ? 1 : 0; double t = now_s();
            dispatch_async(gQueue, ^{ move_window(dir, desktop, t); });
        }
        return NULL;
    }
    const CGEventFlags others = kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate;
    if (!(f & kCGEventFlagMaskControl) || (f & others)) return e;   // Ctrl 만 눌렸을 때만
    Conf rc = read_conf();
    if (!rc.enabled) return e;                                // 메뉴에서 "잠시 끄기" 했으면 그냥 통과
    if (vkey && !rc.mc) return e;                             // Ctrl+↑/↓ 는 mission_control 켰을 때만
    if (vkey) {
        if (type == kCGEventKeyDown && !CGEventGetIntegerValueField(e, kCGKeyboardEventAutorepeat)) mc_press(kc == 126);
        return NULL;
    }
    if (desktop > gKeys && desktop > desktop_count()) return e;   // keys 번까지는 항상 받음, 그 위는 데스크탑이 있을 때만
    if (type == kCGEventKeyDown) {
        move_press(kc, CGEventGetIntegerValueField(e, kCGKeyboardEventAutorepeat) != 0);
    }
    return NULL;                                              // 원래 Ctrl+←/→, Ctrl+숫자 는 막음
}


// ───────────── 앱 누르면 그 데스크탑으로 빠르게 (설정 app_switch = on) ─────────────
// Dock·Cmd+Tab·알림으로 앱을 켰는데 그 앱 창이 전부 다른 데스크탑에 있으면, macOS 의 느린 이동(약 1초) 대신
// Ctrl+숫자와 같은 길(jump_step)로 넘김. macOS 가 스스로 넘기지 않게 시스템 설정 AppleSpacesSwitchOnActivate 는
// 앱(app.m)이 꺼 둠. 그 설정이 켜져 있으면(사용자가 다시 켰거나 아직 안 바뀜) 둘이 같이 넘겨서 꼬이니 아무것도 안 함.
// 그 설정이 꺼져 있으면 macOS 는 넘기지 않으므로, 우리가 못 가는 곳(다른 모니터, 칸을 모르는 창)은
// 앱 쪽(gAppHandoff)에 넘겨서 잠깐 그 설정을 켜고 macOS 가 넘기게 함. 전체 화면 칸은 칸 위치로 직접 넘김.
// 창 목록·데스크탑 정보는 읽기만 함. 비공개 함수가 실패하면 그냥 아무것도 안 함.
// 일은 전부 gAppQ 에서 함 (메인 스레드는 알림 받아서 넘겨 주기만).
#define APP_IGNORE_S   0.3     // 우리가 넘긴 뒤 이 시간 안에 켜진 앱은 무시 (넘긴 데스크탑의 맨 앞 앱이 켜지는 것)
#define APP_MIN_W      60.0    // 이보다 작은 창은 안 봄 (보이지 않는 도우미 창 거르기)
#define APP_MIN_H      40.0
#define APP_MAX_WIN    64      // 한 앱에서 볼 창 수
extern CFArrayRef CGSCopySpacesForWindows(int cid, int mask, CFArrayRef wids);   // mask 7 = 모든 데스크탑
static dispatch_queue_t gAppQ;
static _Atomic double gLastSpaceChange = 0;                   // 마지막으로 데스크탑이 바뀐 때 (누가 넘겼든)
static void (*gAppJumped)(int pid);                           // 넘김 신호를 보낸 뒤 부름 (앱 쪽에서 도착하면 그 앱을 다시 앞으로)
static void (*gAppHandoff)(int pid);                          // 우리가 못 넘기는 곳이면 부름 (앱 쪽에서 macOS 가 넘기게 함)

// 시스템 설정 "앱으로 전환할 때 그 앱 창이 있는 스페이스로 전환" 이 꺼져 있으면 true (없으면 기본값 켜짐)
static bool sys_switch_off(void) {
    CFPreferencesAppSynchronize(kCFPreferencesAnyApplication);
    Boolean valid = false;
    Boolean on = CFPreferencesGetAppBooleanValue(CFSTR("AppleSpacesSwitchOnActivate"), kCFPreferencesAnyApplication, &valid);
    return valid && !on;
}
// 창이 실제로 떠 있는지 (다른 데스크탑에 있어도 떠 있으면 true). 앱이 닫고도 숨겨 둔 창, 가린 창은 false.
// Google Drive 같은 메뉴 막대 앱이 숨겨 둔 창도 데스크탑 번호가 있어서, 알림을 누르면 거기로 넘겨 버렸음. 함수가 없으면 true (예전처럼)
static bool window_shown(int cid, CGWindowID wid) {
    static int (*fn)(int, uint32_t, uint8_t *); static dispatch_once_t once;
    dispatch_once(&once, ^{ fn = (int (*)(int, uint32_t, uint8_t *))dlsym(RTLD_DEFAULT, "SLSWindowIsOrderedIn"); });
    uint8_t in = 1;
    return !fn || fn(cid, wid, &in) != 0 || in;
}
// shownOnly = true 면 실제로 떠 있는 창만.
// pid 의 일반 창(층 0, 보이는 크기)을 앞에 있는 것부터 wids 에 담음. 다른 데스크탑 창도 보려고 kCGWindowListOptionAll
static int app_windows(int pid, CGWindowID *wids, int max, bool shownOnly) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return 0;
    int n = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(list) && n < max; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int64_t layer = -1, wp = 0, wid = 0;
        if (!num_int(w, kCGWindowOwnerPID, &wp) || wp != pid) continue;
        if (!num_int(w, kCGWindowLayer, &layer) || layer != 0) continue;
        CFNumberRef an = CFDictionaryGetValue(w, kCGWindowAlpha); double alpha = 1;
        if (an) CFNumberGetValue(an, kCFNumberDoubleType, &alpha);
        if (alpha <= 0) continue;
        CGRect r; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds);
        if (!bd || !CGRectMakeWithDictionaryRepresentation(bd, &r) || r.size.width < APP_MIN_W || r.size.height < APP_MIN_H) continue;
        if (!num_int(w, kCGWindowNumber, &wid)) continue;
        if (shownOnly && !window_shown(CGSMainConnectionID(), (CGWindowID)wid)) continue;
        wids[n++] = (CGWindowID)wid;
    }
    CFRelease(list);
    return n;
}
// 창들이 있는 데스크탑 ID 목록 (CFNumber 배열). 실패하면 NULL
static CFArrayRef spaces_of(int cid, const CGWindowID *wids, int n) {
    CFMutableArrayRef arr = CFArrayCreateMutable(NULL, n, &kCFTypeArrayCallBacks);
    if (!arr) return NULL;
    for (int i = 0; i < n; i++) {
        int64_t v = wids[i];
        CFNumberRef num = CFNumberCreate(NULL, kCFNumberSInt64Type, &v);
        if (num) { CFArrayAppendValue(arr, num); CFRelease(num); }
    }
    CFArrayRef sp = CFArrayGetCount(arr) ? CGSCopySpacesForWindows(cid, 7, arr) : NULL;
    CFRelease(arr);
    return sp;
}
static bool has_space(CFArrayRef spaces, uint64_t sid) {
    for (CFIndex i = 0; spaces && i < CFArrayGetCount(spaces); i++) {
        uint64_t v = 0; CFNumberRef n = CFArrayGetValueAtIndex(spaces, i);
        if (n && CFNumberGetValue(n, kCFNumberSInt64Type, &v) && v == sid) return true;
    }
    return false;
}
// pid 앱을 어디로 보낼지. APP_NONE 이면 그대로 둠
enum { APP_NONE, APP_JUMP, APP_HANDOFF };
// APP_JUMP: *arg 에 jump_step 에 줄 값 (일반 데스크탑이면 번호, 전체 화면 칸이면 -칸위치)
// APP_HANDOFF: 창은 다른 데스크탑에만 있는데 우리가 못 감 (다른 모니터, 칸을 모름) → macOS 에 넘김
// picked: Dock·Cmd+Tab 으로 직접 고름. space 가 있으면 갈 데스크탑의 ID 를 담음
static int app_target(int pid, bool picked, int *arg, uint64_t *space) {
    CGWindowID wids[APP_MAX_WIN];
    int n = app_windows(pid, wids, APP_MAX_WIN, true);
    // 떠 있는 창이 없음: 직접 고른 앱이면 가려 둔 창(Cmd+H)도 봄. 아니면 가린 게 풀리는 중일 수 있어서 잠깐 뒤 한 번만 더 봄
    if (n == 0 && picked) n = app_windows(pid, wids, APP_MAX_WIN, false);
    else if (n == 0 && app_windows(pid, wids, APP_MAX_WIN, false) > 0) { usleep(150000); n = app_windows(pid, wids, APP_MAX_WIN, true); }
    if (n == 0) return APP_NONE;                              // 창이 없음 → 갈 곳 없음 (macOS 도 안 넘김)
    int cid = CGSMainConnectionID(); uint64_t cur = CGSGetActiveSpace(cid);
    CFArrayRef displays = CGSCopyManagedDisplaySpaces(cid);
    if (!displays || !cur) { if (displays) CFRelease(displays); return APP_NONE; }   // 비공개 함수 실패 → 아무것도 안 함
    CFStringRef kSpaces = CFSTR("Spaces"), kCurrent = CFSTR("Current Space");
    // 1) 어느 화면이든 지금 보이는 데스크탑에 그 앱 창이 하나라도 있으면 그대로 둠
    CFArrayRef all = spaces_of(cid, wids, n);
    bool visible = false;
    for (CFIndex i = 0; i < CFArrayGetCount(displays) && !visible; i++) {
        CFDictionaryRef cs = CFDictionaryGetValue(CFArrayGetValueAtIndex(displays, i), kCurrent);
        if (cs && has_space(all, num(cs, "ManagedSpaceID"))) visible = true;
    }
    bool none = !all || CFArrayGetCount(all) == 0;
    if (all) CFRelease(all);
    if (visible || none) { CFRelease(displays); return APP_NONE; }   // none = 최소화 창만 있는 경우 등 (macOS 도 안 넘김)
    // 2) 맨 앞(최근에 쓴) 창이 있는 데스크탑. 여러 데스크탑에 걸친 창이나 데스크탑을 모르는 창(최소화 등)은 건너뜀
    uint64_t target = 0;
    for (int i = 0; i < n && !target; i++) {
        CFArrayRef one = spaces_of(cid, &wids[i], 1);
        if (one && CFArrayGetCount(one) == 1) {
            CFNumberRef sn = CFArrayGetValueAtIndex(one, 0);
            if (sn) CFNumberGetValue(sn, kCFNumberSInt64Type, &target);
        }
        if (one) CFRelease(one);
    }
    // 3) 지금 화면(cur 이 있는 화면)에 있으면: 일반 데스크탑은 번호로, 전체 화면 칸은 칸 위치로 넘김.
    //    다른 모니터이거나 칸을 모르면 macOS 에 넘김 (시스템 설정이 꺼져 있어 macOS 가 스스로는 안 넘기므로)
    int r = APP_HANDOFF;
    for (CFIndex i = 0; target && i < CFArrayGetCount(displays); i++) {
        CFArrayRef spaces = CFDictionaryGetValue(CFArrayGetValueAtIndex(displays, i), kSpaces);
        if (!spaces) continue;
        bool here = false; int k = 0, found = 0; CFIndex slot = -1;
        for (CFIndex j = 0; j < CFArrayGetCount(spaces); j++) {
            CFDictionaryRef sp = CFArrayGetValueAtIndex(spaces, j);
            uint64_t sid = num(sp, "ManagedSpaceID");
            if (sid == cur) here = true;
            if (sid == target) slot = j;
            if (num(sp, "type") == 0 && k < 16) { k++; if (sid == target) found = k; }
        }
        if (!here) continue;                                  // 지금 화면만 봄
        if (found) { *arg = found; r = APP_JUMP; }            // 일반 데스크탑
        else if (slot >= 0) { *arg = -(int)slot; r = APP_JUMP; }   // 전체 화면 칸
        break;                                                // 못 찾음 = 다른 모니터 → HANDOFF
    }
    CFRelease(displays);
    if (space && r == APP_JUMP) *space = target;
    return r;
}
static _Atomic double gLastActivate = 0; static _Atomic int gLastActivatePid = 0;
// Cmd+H(가리기)·Cmd+Q(끄기)로 앞 앱이 사라지면 macOS 가 다른 앱을 대신 켜는데, 그걸 '앱을 눌렀다'로 보고
// 그 앱 창이 있는 다른 데스크탑으로 넘겨 버렸음 → 앞 앱이 가려지거나 꺼진 앞뒤 0.5초 안에 켜진 앱은 무시
#define APP_GONE_S 0.5
static _Atomic double gAppGoneAt = -10;
static bool app_gone_near(double t) { double g = gAppGoneAt; return g > t - APP_GONE_S && g < t + APP_GONE_S; }
// t 에 켜진 앱이 방금 Dock 아이콘을 눌러서 켜진 것이면 누른(뗀) 때, 아니면 0. 클릭 한 번은 한 번만 씀
#define DOCK_CLICK_S 0.6
static double dock_click_before(double t) {
    static double used = 0;                                   // gAppQ 에서만 부름
    double up = gUpAt;
    if (up == used || up > t || t - up > DOCK_CLICK_S) return 0;
    AXUIElementRef sys = AXUIElementCreateSystemWide(), el = NULL; bool dock = false;
    AXUIElementSetMessagingTimeout(sys, 0.05f);               // Dock 이 늦게 답하면 그냥 원래 길로
    if (AXUIElementCopyElementAtPosition(sys, gUpX, gUpY, &el) == kAXErrorSuccess && el) {
        CFTypeRef role = NULL;
        if (AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &role) == kAXErrorSuccess && role) { dock = CFEqual(role, CFSTR("AXDockItem")); CFRelease(role); }
        CFRelease(el);
    }
    CFRelease(sys);
    if (!dock) return 0;
    used = up;
    return up;
}
// 유튜브 PIP 처럼 위에 떠 있는 창이 지금 화면에 보이는지 (층 1~19. 메뉴·상태 막대·툴팁은 그 위라서 빠짐)
// PIP 도 브라우저 창이라, 정지 버튼만 눌러도 브라우저가 켜지고 본창이 있는 데스크탑으로 넘겨 버렸음
static bool has_floating(int pid) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return false;
    bool yes = false;
    for (CFIndex i = 0; i < CFArrayGetCount(list) && !yes; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int64_t layer = 0, wp = 0;
        if (!num_int(w, kCGWindowOwnerPID, &wp) || wp != pid) continue;
        if (!num_int(w, kCGWindowLayer, &layer) || layer < 1 || layer > 19) continue;
        CFNumberRef an = CFDictionaryGetValue(w, kCGWindowAlpha); double alpha = 1;
        if (an) CFNumberGetValue(an, kCFNumberDoubleType, &alpha);
        CGRect r; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds);
        yes = alpha > 0 && bd && CGRectMakeWithDictionaryRepresentation(bd, &r) && r.size.width >= APP_MIN_W && r.size.height >= APP_MIN_H;
    }
    CFRelease(list);
    return yes;
}
#define CMDTAB_S 10.0      // Cmd 를 누른 채 고르는 시간까지 봐줌. 그사이 마우스를 눌렀으면 Cmd+Tab 으로 안 봄
static _Atomic int gFloatPid;                                 // 떠 있는 창 때문에 안 넘기고 켜진 채로 둔 앱
static void app_activated(int pid, double t) {
    gLastActivate = t; gLastActivatePid = pid; gFloatPid = 0;
    double tab = gCmdTabAt; gCmdTabAt = -100;                 // Cmd+Tab 한 번은 켜짐 한 번에만 씀
    bool cmdTab = tab <= t && t - tab < CMDTAB_S && tab > gUpAt;
    Conf c = read_conf();                                     // 설정 읽기 + 자연스러운 스크롤 갱신 (이때 환경설정도 새로 읽음)
    if (!c.enabled || !c.app_switch || !gTap) return;
    // 무시하는 경우도 debug = on 이면 이유를 남김 (가끔 늦게 넘어가는 원인 찾기용)
    #define SKIP(fmt, ...) do { if (gDebug) LOG("앱 켜짐 pid %d: " fmt, pid, ##__VA_ARGS__); return; } while (0)
    if (t < gLastOwnSwitch + APP_IGNORE_S || t < gBusyUntil + APP_IGNORE_S) SKIP("우리가 막 넘긴 직후라 무시\n");
    if (t < gLastSpaceChange + APP_IGNORE_S) SKIP("데스크탑이 %.0fms 전에 이미 바뀜 → 무시\n", (t - gLastSpaceChange) * 1000);
    if (!sys_switch_off()) SKIP("시스템 설정이 아직 켜져 있어서 안 함\n");
    // Mission Control 에서 Dock 을 눌러 켜진 앱: macOS 가 Mission Control 을 닫을 때까지 기다렸다가 평소처럼 넘김
    double click = 0; bool mcDock = false;
    if (t - gMcDockAt < 1.5) { click = dock_click_before(t); mcDock = click > 0; }
    if (mcDock) {
        double w = now_s();
        mc_mark(0);                                           // 지금 닫히기 시작함 → 넘김 신호는 Dock 이 받을 때까지 기다렸다 보내게
        while (overlay_state() != 0 && now_s() - w < 1.5) usleep(10000);
        if (gDebug) LOG("앱 켜짐 pid %d: Mission Control 에서 Dock 을 누름, 닫히길 %.0fms 기다림\n", pid, (now_s() - w) * 1000);
    }
    if (overlay_state() != 0) SKIP("Mission Control 이 열려 있음 → macOS 에 맡김\n");
    // Mission Control 을 닫으면 macOS 가 앱 하나를 다시 켜는데, 그걸 '앱을 눌렀다'로 보고 다른 데스크탑으로 넘겨 버렸음
    // (로그: Ctrl+↑ 로 닫은 36ms 뒤 '앱 눌러 이동 → 2번', 끝 데스크탑으로 가기도 함) → 열고 닫은 직후 0.8초는 무시
    if (!mcDock && t < gMcMovedAt + 0.8) { LOG("앱 켜짐 pid %d: Mission Control 을 %.0fms 전에 열거나 닫아서 무시\n", pid, (t - gMcMovedAt) * 1000); return; }
    // 가리기·끄기 알림이 켜짐 알림보다 조금 늦게 올 때가 있어서 잠깐 기다렸다 봄
    // Dock 아이콘을 눌러서 켜진 앱은 이유가 분명하니 안 기다림 (누른 뒤에 가리거나 끈 경우만 무시)
    if (!mcDock) click = dock_click_before(t);
    // 떠 있는 창이 여기 보이는 앱은 Dock·Cmd+Tab 으로 직접 고른 때만 넘김.
    // (PIP 를 눌렀거나, 알림이 닫히며 macOS 가 '여기 창이 있는 앱'으로 보고 켠 것일 수 있음)
    if (!click && !cmdTab && has_floating(pid)) {
        gFloatPid = pid;
        LOG("앱 켜짐 pid %d: 떠 있는 창(PIP 등)이 여기 있고 직접 고른 게 아님 → 그대로 (마지막 클릭 %.0fms 전)\n", pid, (t - gUpAt) * 1000);
        return;
    }
    if (!click && !app_gone_near(t)) usleep(60000);
    if (app_gone_near(t) && gAppGoneAt >= click) { LOG("앱 켜짐 pid %d: 앞 앱을 가리거나 꺼서 macOS 가 켠 앱 → 무시\n", pid); return; }
    int desktop = 0, kind = app_target(pid, click || cmdTab, &desktop, NULL);
    if (kind == APP_NONE) SKIP("지금 데스크탑에 창이 있거나 갈 곳 없음 → 그대로\n");
    #undef SKIP
    if (kind == APP_HANDOFF) {
        LOG("앱 눌러 이동: pid %d 창이 다른 모니터이거나 칸을 모름 → macOS 에 넘김\n", pid);
        if (gAppHandoff) gAppHandoff(pid);
        return;
    }
    dispatch_async(gQueue, ^{
        if (gLastOwnSwitch > t || gLastSpaceChange > t) return;   // 그사이 다른 이동이 있었음 (Mission Control 에서 고른 경우 등)
        if (app_gone_near(t) && gAppGoneAt >= click) { LOG("앱 켜짐 pid %d: 앞 앱을 가리거나 꺼서 macOS 가 켠 앱 → 무시\n", pid); return; }
        uint64_t gen = ++gGen;
        if (click) LOG("Dock 누름: %.0fms 뒤 앱 켜짐, %.0fms 뒤 넘김 시작\n", (t - click) * 1000, (now_s() - click) * 1000);
        if (desktop > 0) LOG("앱 눌러 이동: pid %d → %d번 데스크탑\n", pid, desktop);
        else LOG("앱 눌러 이동: pid %d → 전체 화면 칸 (칸 %d)\n", pid, -desktop);
        if (gDebug) LOG("  고른 방법: %s (마지막 클릭 %.0fms 전, 자리 %.0f,%.0f)\n", click ? "Dock" : cmdTab ? "Cmd+Tab" : "그 밖(알림 등)", (t - gUpAt) * 1000, (float)gUpX, (float)gUpY);
        jump_step(gen, desktop, 0);
        if (gAppJumped && gLastOwnSwitch > t) gAppJumped(pid);   // 실제로 넘겼으면 앱 쪽에 알려 줌
    });
}

// PIP 를 눌러서 이미 켜져 있는 앱은 Dock 에서 눌러도 '켜짐' 알림이 안 옴 → 그 앱의 Dock 아이콘을 누르면 켜진 것과 같이 처리
static void float_dock_click(double up) {
    int pid = gFloatPid;
    if (!pid || gUpAt != up) return;
    char path[PROC_PIDPATHINFO_MAXSIZE] = "", item[PATH_MAX] = "";
    if (proc_pidpath(pid, path, sizeof path) <= 0) return;
    AXUIElementRef sys = AXUIElementCreateSystemWide(), el = NULL;
    AXUIElementSetMessagingTimeout(sys, 0.05f);
    if (AXUIElementCopyElementAtPosition(sys, gUpX, gUpY, &el) == kAXErrorSuccess && el) {
        CFTypeRef role = NULL, url = NULL;
        AXUIElementCopyAttributeValue(el, kAXRoleAttribute, &role);
        if (role && CFEqual(role, CFSTR("AXDockItem")) && AXUIElementCopyAttributeValue(el, kAXURLAttribute, &url) == kAXErrorSuccess
            && url && CFGetTypeID(url) == CFURLGetTypeID())
            CFURLGetFileSystemRepresentation(url, true, (UInt8 *)item, sizeof item);
        if (role) CFRelease(role);
        if (url) CFRelease(url);
        CFRelease(el);
    }
    CFRelease(sys);
    size_t n = strlen(item);
    while (n && item[n - 1] == '/') item[--n] = 0;
    if (n && strncmp(path, item, n) == 0 && path[n] == '/') app_activated(pid, now_s());
}

// ───────────── 앱(app.m)에서 부르는 함수 ─────────────
#include "engine.h"

void engine_init(const char *confPath) {
    snprintf(gConf, sizeof gConf, "%s", confPath);
    read_conf();
    FILE *f = fopen(gConf, "r");                              // debug = on 이면 제스처 값 기록
    if (f) { char line[256]; while (fgets(line, sizeof line, f)) if (strncmp(line, "debug = on", 10) == 0) { gRecLeft = 120; gDebug = true; } fclose(f); }
    CGSMainConnectionID();                                    // 연결을 미리 열어 둠 (처음 한 번 35ms)
    gQueue = dispatch_queue_create("missionslider", DISPATCH_QUEUE_SERIAL);
    gDragQ = dispatch_queue_create("missionslider.drag", DISPATCH_QUEUE_SERIAL);
    gAppQ = dispatch_queue_create("missionslider.app", DISPATCH_QUEUE_SERIAL);
}

bool engine_running(void) { return gTap != NULL; }
void engine_app_activated(int pid) {
    if (!gAppQ || pid <= 0 || pid == getpid()) return;
    double t = now_s();
    dispatch_async(gAppQ, ^{ app_activated(pid, t); });
}
void engine_set_app_jumped(void (*cb)(int pid)) { gAppJumped = cb; }
void engine_app_gone(void) { gAppGoneAt = now_s(); }
void engine_set_app_handoff(void (*cb)(int pid)) { gAppHandoff = cb; }
void engine_space_changed(void) {
    double t = now_s();
    // debug = on: 우리가 보낸 넘김 신호에서 실제로 데스크탑이 바뀌었다고 알림이 오기까지 걸린 시간
    if (gDebug) {
        double since = t - gLastOwnSwitch;
        if (since < 2) LOG("데스크탑 바뀜 (넘김 신호 뒤 %.0fms)%s\n", since * 1000, since > 0.4 ? "  ← 느림" : "");
        else if (t - gLastActivate < 2) LOG("데스크탑 바뀜 (macOS 가 넘김, pid %d 켜지고 %.0fms 뒤)%s\n", (int)gLastActivatePid,
                                            (t - gLastActivate) * 1000, t - gLastActivate > 0.4 ? "  ← 느림" : "");
        else LOG("데스크탑 바뀜 (우리가 넘긴 것 아님)\n");
    }
    gLastSpaceChange = t;
}

// ───────────── 다른 앱이 부탁하는 이동 (Pager 등) ─────────────
// 다른 앱이 앱을 켠 뒤 그 '켜짐'을 보고 넘기면 0.1초 늦고, 켜지는 중이라 넘김 신호가 씹히고, 방금 넘긴 직후면 아예 무시함
// → 켜기 전에 "이 앱 창이 있는 데스크탑으로" 를 직접 받아 Ctrl+숫자와 같은 길로 바로 넘김.
// 요청 1번: int32 pid → 답 uint64: 갈 데스크탑 ID, 0 = 넘길 필요 없거나 우리가 못 감. 잠시 끔이면 답이 비어 있음
#define JUMP_PORT "com.missionslider.app.jump"
static CFDataRef jump_request(CFMessagePortRef port, SInt32 msg, CFDataRef data, void *info) {
    int32_t pid = 0;
    if (msg != 1 || !data || CFDataGetLength(data) != sizeof pid) return NULL;
    CFDataGetBytes(data, CFRangeMake(0, sizeof pid), (UInt8 *)&pid);
    Conf c = read_conf();
    if (pid <= 0 || !c.enabled || !gTap) return NULL;
    double t = now_s();
    uint64_t space = 0; int desktop = 0;
    if (overlay_state() == 0 && app_target(pid, true, &desktop, &space) == APP_JUMP) {
        uint64_t gen = ++gGen; gKeyAt = t;                    // 키를 누른 것과 같게: 진행 중인 이동은 여기서 멈춤
        dispatch_async(gQueue, ^{
            LOG("부탁받아 이동: pid %d → %s %d (%.0fms 만에 시작)\n", pid, desktop > 0 ? "데스크탑" : "전체 화면 칸", abs(desktop), (now_s() - t) * 1000);
            jump_step(gen, desktop, 0);
            if (gAppJumped && gLastOwnSwitch > t) gAppJumped(pid);   // 도착하면 그 앱을 앞으로
        });
    } else { space = 0; if (gDebug) LOG("부탁받은 이동: pid %d 는 넘길 필요 없거나 못 감\n", pid); }
    return CFDataCreate(NULL, (const UInt8 *)&space, sizeof space);
}
static void jump_port_start(void) {
    CFMessagePortRef port = CFMessagePortCreateLocal(NULL, CFSTR(JUMP_PORT), jump_request, NULL, NULL);
    if (port) CFMessagePortSetDispatchQueue(port, dispatch_queue_create("missionslider.jump", DISPATCH_QUEUE_SERIAL));   // 앱이 꺼질 때까지 둠
    else LOG("이동 부탁을 받는 통로를 못 만듦\n");
}

// 키·트랙패드 탭을 만듦. 손쉬운 사용 권한이 없으면 false (앱이 잠시 뒤 다시 부름)
bool engine_try_start(void) {
    if (gTap) return true;
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | (1ULL << GESTURE) | (1ULL << DOCK);
    gTap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, tap_cb, NULL);
    if (!gTap) return false;
    CFRunLoopAddSource(CFRunLoopGetMain(), CFMachPortCreateRunLoopSource(NULL, gTap, 0), kCFRunLoopCommonModes);
    CGEventTapEnable(gTap, true);
    // 창 끌기용 마우스 탭 (왼쪽 버튼 누름·끌기·뗌만). 보기만 하고 아무것도 안 바꿈
    CGEventMask mm = CGEventMaskBit(kCGEventLeftMouseDown) | CGEventMaskBit(kCGEventLeftMouseDragged) | CGEventMaskBit(kCGEventLeftMouseUp);
    gMouseTap = CGEventTapCreate(kCGSessionEventTap, kCGTailAppendEventTap, kCGEventTapOptionListenOnly, mm, mouse_cb, NULL);
    if (gMouseTap) {
        CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(NULL, gMouseTap, 0);
        CFRunLoopAddSource(CFRunLoopGetMain(), src, kCFRunLoopCommonModes); CFRelease(src);
        CGEventTapEnable(gMouseTap, true);
    } else LOG("마우스 탭을 못 만듦 — 창 끌기 빠른 전환은 꺼짐\n");
    // 창 보내기 동안만 켜는 탭 (hold_cb 설명)
    gHoldTap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mm | CGEventMaskBit(kCGEventMouseMoved), hold_cb, NULL);
    if (gHoldTap) {
        CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(NULL, gHoldTap, 0);
        CFRunLoopAddSource(CFRunLoopGetMain(), src, kCFRunLoopCommonModes); CFRelease(src);
        CGEventTapEnable(gHoldTap, false);
    } else LOG("창 보내기용 마우스 탭을 못 만듦\n");
    // Mission Control 에서 누른 곳 빠르게: 클릭을 막아야 해서 따로 (평소엔 첫 줄에서 바로 통과)
    gClickTap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mm, click_cb, NULL);
    if (gClickTap) {
        CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(NULL, gClickTap, 0);
        CFRunLoopAddSource(CFRunLoopGetMain(), src, kCFRunLoopCommonModes); CFRelease(src);
        CGEventTapEnable(gClickTap, false);                   // Mission Control 을 열 때만 켬
    }
    // 지킴이: 키·트랙패드 탭이나 마우스 탭이 어떤 이유로든 꺼져 있으면 2초 안에 다시 켬 (꺼지면 전부 macOS 속도가 되므로)
    static dispatch_source_t watch;
    watch = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    dispatch_source_set_timer(watch, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), 2 * NSEC_PER_SEC, NSEC_PER_SEC / 2);
    dispatch_source_set_event_handler(watch, ^{
        if (gTap && !CGEventTapIsEnabled(gTap)) { CGEventTapEnable(gTap, true); LOG("키·트랙패드 탭이 꺼져 있어서 다시 켬\n"); }
        if (gMouseTap && !CGEventTapIsEnabled(gMouseTap)) { CGEventTapEnable(gMouseTap, true); LOG("마우스 탭이 꺼져 있어서 다시 켬\n"); }
    });
    dispatch_resume(watch);
    // debug = on: 메인 스레드(탭이 도는 곳)가 0.3초 넘게 막히면 기록 → 키가 늦게 먹는 원인 찾기용
    if (gDebug) {
        static dispatch_source_t beat; static _Atomic double last;
        last = now_s();
        beat = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(beat, DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC, 10 * NSEC_PER_MSEC);
        dispatch_source_set_event_handler(beat, ^{
            double t = now_s(), gap = t - last; last = t;
            if (gap > 0.3) LOG("메인 스레드가 %.0fms 막혀 있었음 (그동안 키·트랙패드가 밀림)\n", (gap - 0.1) * 1000);
        });
        dispatch_resume(beat);
    }
    jump_port_start();
    LOG("권한 확인됨, 시작\n");
    return true;
}
