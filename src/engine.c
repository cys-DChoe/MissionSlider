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

// 로그 한 줄마다 앞에 시각(시:분:초.밀리초)을 붙임 — "느렸던 그때" 를 찾기 위해
static void log_ts(FILE *f) {
    struct timeval tv; gettimeofday(&tv, NULL); struct tm tm; localtime_r(&tv.tv_sec, &tm);
    fprintf(f, "%02d-%02d %02d:%02d:%02d.%03d ", tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(tv.tv_usec / 1000));
}
#define LOG(...) do { log_ts(stderr); fprintf(stderr, __VA_ARGS__); } while (0)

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
static bool can_move(bool right) {
    CFIndex idx, n, desk[16]; int nd;
    if (!space_state(&idx, &n, desk, &nd)) return true;
    bool ok = right ? (idx < n - 1) : (idx > 0);
    if (ok) { gPredIdx = idx + (right ? 1 : -1); gPredCount = n; gPredTime = now_s(); }
    return ok;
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
static int gKeys = 10, gReverse = 0;
static void refresh_natural(void);   // 설정의 keys: 이 번호까지 Ctrl+숫자를 항상 받음 (설정 읽을 때마다 갱신)
typedef struct { int mode; double speed, slide_speed, slide_push, jump_gap; int jump; double fast_gap; int keys; int reverse; int enabled; int trackpad; int mc; double mc_sign, mc_speed, mc_push; } Conf;   // mode: 0 instant, 2 slide / jump: 0 step, 1 oneshot, 2 fast
static Conf read_conf(void) {
    Conf c = { 0, 40.0, 35.0, 0.3, 100.0, 2, 5.0, 10, 0, 1, 0, 0, 1.0, 40.0, 0.3 };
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
        if (sscanf(p, "fast_gap = %lf", &x) == 1 || sscanf(p, "fast_gap=%lf", &x) == 1) c.fast_gap = x;
        if (sscanf(p, "mode = %63s", w) == 1 || sscanf(p, "mode=%63s", w) == 1)
            c.mode = strcmp(w, "instant") == 0 ? 0 : 2;   // 예전 animation 값은 slide 로 처리
    }
    fclose(f); gKeys = c.keys; gReverse = c.reverse; refresh_natural(); return c;
}

static CFMachPortRef gTap;
static dispatch_queue_t gQueue;

// 이벤트 3개를 미리 다 만든 뒤, 5ms 간격으로 보냄 (4ms 이하는 Dock 이 끝까지 안 넘김)
// 우리가 보낸 스와이프도 탭으로 다시 들어옴 (macOS 27 에선 진짜 트랙패드랑 구분이 안 됨).
// 그래서 보낸 개수를 세어 두고 그만큼은 그냥 통과시킴.
static atomic_int gOwn = 0;
static _Atomic double gLastPost = 0;
static void send3(bool right);
static void do_switch(bool right) {
    if (!can_move(right)) return;
    send3(right);
}
static void send3(bool right) {
    const int phases[3] = { BEGAN, CHANGED, ENDED };
    CGEventRef ev[3];
    for (int i = 0; i < 3; i++) ev[i] = make(phases[i], right);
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

// 설정대로 한 칸 넘김
// slide_speed → 슬라이드에 걸리는 시간(초). 메뉴 슬라이더(app.m)와 같은 표 — 영상으로 잰 값
static double slide_time(double v) {
    static const double kT[] = { 0.09, 0.12, 0.15, 0.16, 0.23, 0.32, 0.36, 0.41, 0.44, 0.50 };
    static const double kV[] = { 43,   41,   40.3, 40,   35,   30,   25,   20,   15,   10   };
    if (v >= kV[0]) return kT[0];
    for (int i = 1; i < 10; i++) if (v >= kV[i]) return kT[i-1] + (kT[i] - kT[i-1]) * (kV[i-1] - v) / (kV[i-1] - kV[i]);
    return kT[9];
}
// 마지막으로 보낸 슬라이드가 화면에서 끝나는 시각. 이 전에 Ctrl+숫자가 또 오면 즉시로 넘김
// (애니메이션 도중에 새 스와이프가 들어오면 Dock 이 앞 애니메이션을 끌고 가서 기본 속도처럼 느려 보였음)
static double gBusyUntil = 0;
static void mark_slide(double vel) { gBusyUntil = now_s() + slide_time(vel) + 0.05; }
static void step(bool right, Conf c) {
    if (c.mode == 2) { gPush = c.slide_push; gVel = c.slide_speed; } else { gPush = 0.001; gVel = 9999.0; }
    do_switch(right);
    if (c.mode == 2) mark_slide(gVel);
}

// Ctrl+숫자: 목표 데스크탑까지 한 칸씩 이어서 넘김.
// 칸 사이는 잠깐 기다리는데(jump_gap), 이때 큐를 막지 않아서 다른 키가 바로 끼어들 수 있음.
// 새 키가 들어오면 gGen 이 바뀌어서 이전 이동은 그 자리에서 멈춤.
static uint64_t gGen = 0;
static int overlay_state(void);
static void jump_step(uint64_t gen, int desktop, int tries);
// 진짜 위치(예상 위치 말고 macOS 가 알려 주는 값)
static CFIndex real_idx(void) {
    double keep = gPredTime; gPredTime = 0;
    CFIndex idx, n, desk[16]; int nd; bool ok = space_state(&idx, &n, desk, &nd);
    gPredTime = keep;
    return ok ? idx : -1;
}
// 도착 확인: 마지막 신호 1초 뒤와 1.2초 뒤에 진짜 위치를 두 번 읽음.
// 두 번 다 같은 엉뚱한 칸이면(= 중간 신호가 빠져서 덜 감) 남은 거리만 다시 보냄. 최대 2번.
// 그사이 다른 키·스와이프가 들어왔거나 Mission Control 이 열려 있으면 손대지 않음.
#define VERIFY_MS 1000
#define VERIFY_GAP_MS 200
#define MAX_FIX 2
static void verify_jump(uint64_t gen, int desktop, CFIndex target, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, VERIFY_MS * NSEC_PER_MSEC), gQueue, ^{
        if (gen != gGen) return;
        CFIndex a = real_idx();
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, VERIFY_GAP_MS * NSEC_PER_MSEC), gQueue, ^{
            if (gen != gGen) { LOG("Ctrl+%d 확인 그만둠 (다른 입력이 들어옴)\n", desktop % 10); return; }
            CFIndex b = real_idx();
            if (a == target && b == target) { LOG("Ctrl+%d 도착 OK (칸 %ld)%s\n", desktop % 10, (long)target, tries ? " — 보정해서 맞춤" : ""); return; }
            if (a != b || b < 0) { LOG("Ctrl+%d 위치가 아직 바뀌는 중 (%ld → %ld), 보정 안 함\n", desktop % 10, (long)a, (long)b); return; }
            if (tries >= MAX_FIX) { LOG("Ctrl+%d 목표 칸 %ld 인데 칸 %ld 에 멈춤 — 보정 %d번 해도 안 됨\n", desktop % 10, (long)target, (long)b, tries); return; }
            if (overlay_state() != 0) { LOG("Ctrl+%d Mission Control 이 열려 있어서 보정 안 함\n", desktop % 10); return; }
            LOG("Ctrl+%d 목표 칸 %ld 인데 칸 %ld 에 멈춤 → 다시 보냄\n", desktop % 10, (long)target, (long)b);
            gPredTime = 0;                                    // 예상 위치는 버리고 진짜 위치에서 다시 계산
            jump_step(gen, desktop, tries + 1);
        });
    });
}

// 한 번에: 스와이프 하나로 거리만큼 밀어서 바로 목표로 보냄 (1.0 = 한 칸)
static void jump_oneshot(bool right, CFIndex dist, Conf c) {
    double push = c.mode == 2 ? c.slide_push : 0.001, vel = c.mode == 2 ? c.slide_speed : 9999.0;
    gPush = (double)(dist - 1) + push; gVel = vel;
    const int phases[3] = { BEGAN, CHANGED, ENDED };
    CGEventRef ev[3];
    for (int i = 0; i < 3; i++) ev[i] = make(phases[i], right);
    for (int i = 0; i < 3; i++) {
        if (!ev[i]) continue;
        if (i) usleep(5000);
        if (!gModern) { CGEventPost(kCGSessionEventTap, ev[i]); CFRelease(ev[i]); continue; }
        CGEventRef g = CGEventCreate(NULL); CGEventSetIntegerValueField(g, F_TYPE, GESTURE);
        atomic_fetch_add(&gOwn, 2); gLastPost = now_s();
        CGEventPost(kCGSessionEventTap, ev[i]); CGEventPost(kCGSessionEventTap, g);
        CFRelease(ev[i]); CFRelease(g);
    }
}

static void jump_step(uint64_t gen, int desktop, int tries) {
    if (gen != gGen) return;
    CFIndex idx, n, desk[16]; int nd;
    if (!space_state(&idx, &n, desk, &nd) || desktop > nd) return;
    CFIndex target = desk[desktop - 1];
    if (idx == target) { if (!tries) LOG("Ctrl+%d 이미 그 칸 (%ld)\n", desktop % 10, (long)idx); return; }
    Conf c = read_conf();
    CFIndex dist = labs((long)(target - idx));
    double left = gBusyUntil - now_s();
    bool busy = c.mode == 2 && left > 0;
    if (busy) c.mode = 0;                                     // 앞 슬라이드가 아직 도는 중 → 이번 이동은 즉시로
    LOG("Ctrl+%d%s: 칸 %ld → %ld (%ld칸)%s\n", desktop % 10, tries ? " 보정" : "", (long)idx, (long)target, (long)dist,
        busy ? " — 앞 슬라이드 도는 중이라 즉시로" : "");
    if (c.jump == 2 && dist > 1) {
        // 한 번에: 중간 칸들은 애니메이션 없는 즉시 신호를 쉬지 않고 이어 보내고,
        // 마지막 한 칸만 설정한 방식(slide 등)으로 보냄 → 목표로 바로 미끄러져 들어감
        bool right = target > idx;
        gPush = 0.001; gVel = 9999.0;
        for (CFIndex i = 0; i < dist - 1; i++) { send3(right); usleep((useconds_t)(c.fast_gap * 1000)); }
        // 마지막 칸 슬라이드는 칸 수만큼 빠르게 보냄 → 2칸이면 속도 2배 (여러 칸이어도 한 칸 넘길 때처럼 짧게 보이게)
        if (c.mode == 2) { gPush = c.slide_push; gVel = c.slide_speed * (double)dist; } else { gPush = 0.001; gVel = 9999.0; }
        send3(right);
        if (c.mode == 2) mark_slide(c.slide_speed);
        gPredIdx = target; gPredCount = n; gPredTime = now_s();
        verify_jump(gen, desktop, target, tries);
        return;
    }
    if (c.jump == 1 && dist > 1) {
        jump_oneshot(target > idx, dist, c);
        gPredIdx = target; gPredCount = n; gPredTime = now_s();
        verify_jump(gen, desktop, target, tries);
        return;
    }
    step(target > idx, c);
    if (dist > 1)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(c.jump_gap * 1e6)), gQueue, ^{ jump_step(gen, desktop, tries); });
    else verify_jump(gen, desktop, target, tries);
}

static int desktop_of(int64_t kc) {   // 숫자 키 → 데스크탑 번호 (0 은 10번)
    switch (kc) { case 18: return 1; case 19: return 2; case 20: return 3; case 21: return 4; case 23: return 5;
                  case 22: return 6; case 26: return 7; case 28: return 8; case 25: return 9; case 29: return 10; }
    return 0;
}
static int desktop_count(void) { CFIndex idx, n, desk[16]; int nd; return space_state(&idx, &n, desk, &nd) ? nd : 0; }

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
// macOS 27 에선 창 목록으로는 구분이 안 돼서, Dock 의 손쉬운 사용 정보(AX)에 "mc" 항목이 있는지로 봄
static pid_t dock_pid(void) {
    static pid_t cached = 0;
    if (cached && kill(cached, 0) == 0) return cached;
    cached = 0;
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    if (!list) return 0;
    for (CFIndex i = 0; i < CFArrayGetCount(list) && !cached; i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        CFStringRef owner = CFDictionaryGetValue(w, kCGWindowOwnerName);
        if (owner && CFEqual(owner, CFSTR("Dock"))) {
            CFNumberRef pn = CFDictionaryGetValue(w, kCGWindowOwnerPID);
            if (pn) CFNumberGetValue(pn, kCFNumberIntType, &cached);
        }
    }
    CFRelease(list);
    return cached;
}
// 확인용 (debug = on): 열렸을 때 무엇이 달라지는지 기록 — 포커스된 앱, 층이 0 이 아닌 창들
static bool gDebug = false;
static void debug_snapshot(const char *why) {
    if (!gDebug) return;
    AXUIElementRef sys = AXUIElementCreateSystemWide(); AXUIElementSetMessagingTimeout(sys, 0.2f);
    CFTypeRef fa = NULL; pid_t fpid = 0;
    if (AXUIElementCopyAttributeValue(sys, kAXFocusedApplicationAttribute, &fa) == kAXErrorSuccess && fa) { AXUIElementGetPid(fa, &fpid); CFRelease(fa); }
    CFRelease(sys);
    LOG("snap[%s] focused pid=%d dock pid=%d\n", why, fpid, dock_pid());
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID);
    if (!list) return;
    for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int layer = 0; CFNumberRef ln = CFDictionaryGetValue(w, kCGWindowLayer); if (ln) CFNumberGetValue(ln, kCFNumberIntType, &layer);
        if (layer == 0 || layer == 25) continue;              // 일반 창, 메뉴 막대 아이콘은 빼고
        char owner[64] = ""; CFStringRef ow = CFDictionaryGetValue(w, kCGWindowOwnerName); if (ow) CFStringGetCString(ow, owner, sizeof owner, kCFStringEncodingUTF8);
        CGRect r = CGRectZero; CFDictionaryRef bd = CFDictionaryGetValue(w, kCGWindowBounds); if (bd) CGRectMakeWithDictionaryRepresentation(bd, &r);
        LOG("  win owner=%s layer=%d %.0fx%.0f\n", owner, layer, r.size.width, r.size.height);
    }
    CFRelease(list);
}
// macOS 27: Mission Control 이 열려 있으면 WindowManager 가 화면 크기 창을 층 19 에, 위쪽 데스크탑 줄을 층 14 에 띄움
// (기록으로 확인함). 데스크탑 줄이 없으면 앱 Exposé 로 봄.
static int gOvA = 0, gOvB = 0;                            // 마지막 감지 때 본 창 수 (로그용)
static int overlay_state(void) {
    debug_snapshot("check");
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
    if (gDebug) LOG("overlay → %s\n", st == 0 ? "없음" : st == 1 ? "Mission Control" : "앱 Exposé");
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
    if (st == 0) { gMcOpenedAt = now_s(); gMcOpenedKind = up ? 1 : 2; } else gMcOpenedAt = -1000;
}
static void mc_key(bool upKey, Conf c) {
    gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
    mc_toggle(upKey, upKey ? "Ctrl+↑" : "Ctrl+↓");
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
    dispatch_async(gQueue, ^{ gGen++; Conf c = read_conf(); step(c.reverse ? !right : right, c); });   // 메뉴 "방향 반대로" 는 트랙패드에만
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

static CGEventRef tap_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef e, void *u) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
        CGEventTapEnable(gTap, true); return e;
    }
    if (type != kCGEventKeyDown && type != kCGEventKeyUp) return trackpad(e);
    int64_t kc = CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode);
    int desktop = desktop_of(kc);
    bool vkey = kc == 126 || kc == 125;                       // ↑ ↓
    if (kc == 53 && conf_cached().mc && conf_cached().enabled) {   // Esc: Mission Control·앱 Exposé 가 열려 있으면 빠르게 닫음
        CGEventFlags ef = CGEventGetFlags(e);
        if (!(ef & (kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate | kCGEventFlagMaskControl))) {
            if (type == kCGEventKeyDown) {
                int st = overlay_state();
                if (st == 0) { gEscSwallowed = false; return e; }
                gEscSwallowed = true;
                dispatch_async(gQueue, ^{ Conf c = read_conf(); gMcSign = c.mc_sign; gMcSpeed = c.mc_speed; gMcPush = c.mc_push;
                                          if (gDebug) LOG("Esc → 빠르게 닫음\n"); send_v(st == 2); gMcOpenedAt = -1000; });
                return NULL;
            }
            if (gEscSwallowed) { gEscSwallowed = false; return NULL; }   // 막은 Esc 의 keyUp 도 막음
        }
        return e;
    }
    if (kc != 123 && kc != 124 && !desktop && !vkey) return e;   // ← → ↑ ↓ 숫자 말고는 그냥 통과
    CGEventFlags f = CGEventGetFlags(e);
    const CGEventFlags others = kCGEventFlagMaskCommand | kCGEventFlagMaskShift | kCGEventFlagMaskAlternate;
    if (!(f & kCGEventFlagMaskControl) || (f & others)) return e;   // Ctrl 만 눌렸을 때만
    Conf rc = read_conf();
    if (!rc.enabled) return e;                                // 메뉴에서 "잠시 끄기" 했으면 그냥 통과
    if (vkey && !rc.mc) return e;                             // Ctrl+↑/↓ 는 mission_control 켰을 때만
    if (vkey) {
        if (type == kCGEventKeyDown && !CGEventGetIntegerValueField(e, kCGKeyboardEventAutorepeat)) {
            bool upKey = kc == 126;
            dispatch_async(gQueue, ^{ gGen++; mc_key(upKey, read_conf()); });
        }
        return NULL;
    }
    if (desktop > gKeys && desktop > desktop_count()) return e;   // keys 번까지는 항상 받음, 그 위는 데스크탑이 있을 때만
    if (type == kCGEventKeyDown) {
        uint64_t gen = ++gGen;                                // 진행 중인 숫자 이동은 여기서 멈춤
        if (desktop) dispatch_async(gQueue, ^{ jump_step(gen, desktop, 0); });
        else {
            bool key_right = kc == 124;
            dispatch_async(gQueue, ^{ step(key_right, read_conf()); });
        }
    }
    return NULL;                                              // 원래 Ctrl+←/→, Ctrl+숫자 는 막음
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
}

bool engine_running(void) { return gTap != NULL; }

// 키·트랙패드 탭을 만듦. 손쉬운 사용 권한이 없으면 false (앱이 잠시 뒤 다시 부름)
bool engine_try_start(void) {
    if (gTap) return true;
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) | (1ULL << GESTURE) | (1ULL << DOCK);
    gTap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, tap_cb, NULL);
    if (!gTap) return false;
    CFRunLoopAddSource(CFRunLoopGetMain(), CFMachPortCreateRunLoopSource(NULL, gTap, 0), kCFRunLoopCommonModes);
    CGEventTapEnable(gTap, true);
    LOG("권한 확인됨, 시작\n");
    return true;
}
