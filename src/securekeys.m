// 비밀번호 칸에 커서가 있으면(보안 입력) macOS 가 이벤트 탭에 키를 안 줌 → Ctrl+←/→ 를 우리가 못 받아서
// macOS 의 느린 넘김(약 1초)이 대신 나왔음. 단축키 등록(RegisterEventHotKey)은 그때도 등록한 조합만 받을 수 있어서,
// 보안 입력인 동안만 우리 조합을 등록하고 같은 macOS 단축키는 잠깐 꺼 둠. 끝나면 바로 되돌림.
// 받는 건 아래 kKeys 의 Ctrl 조합뿐이고 글자 입력은 전혀 안 보임.
#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>
#include "securekeys.h"
#include "engine.h"

extern bool CGSIsSymbolicHotKeyEnabled(int key);
extern CGError CGSSetSymbolicHotKeyEnabled(int key, bool on);   // 지금 로그인한 동안만. 시스템 설정 파일은 안 바뀜

// 키코드 → 같은 조합의 macOS 단축키 번호 (32 Mission Control, 33 앱 윈도우, 79/81 왼쪽/오른쪽 스페이스, 118~127 데스크탑 1~10)
static const struct { int kc, sym; } kKeys[] = {
    { 123, 79 }, { 124, 81 }, { 126, 32 }, { 125, 33 },
    { 18, 118 }, { 19, 119 }, { 20, 120 }, { 21, 121 }, { 23, 122 }, { 22, 123 }, { 26, 124 }, { 28, 125 }, { 25, 126 }, { 29, 127 },
};
#define NKEYS ((int)(sizeof kKeys / sizeof kKeys[0]))
static NSString *const kHeld = @"secureKeysHeld";              // 우리가 꺼 둔 macOS 단축키 번호 (비정상 종료 대비)
static EventHotKeyRef gRef[NKEYS];
static BOOL gOn;

static BOOL screen_locked(void) {
    NSDictionary *d = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    return !d || [d[@"CGSSessionScreenIsLocked"] boolValue] || ![d[(id)kCGSessionOnConsoleKey] boolValue];
}
static void restore_system_keys(void) {
    NSUserDefaults *ud = NSUserDefaults.standardUserDefaults;
    NSArray *held = [ud arrayForKey:kHeld];
    if (!held) return;
    for (NSNumber *k in held) CGSSetSymbolicHotKeyEnabled(k.intValue, true);
    [ud removeObjectForKey:kHeld];
}
static void turn_off(void) {
    for (int i = 0; i < NKEYS; i++) if (gRef[i]) { UnregisterEventHotKey(gRef[i]); gRef[i] = NULL; }
    restore_system_keys();
    gOn = NO;
}
static void turn_on(void) {
    NSMutableArray *held = [NSMutableArray array];
    int n = 0;
    for (int i = 0; i < NKEYS; i++) {
        if (!engine_key_wanted(kKeys[i].kc)) continue;
        EventHotKeyID hid = { 'MSsk', (UInt32)kKeys[i].kc };
        if (RegisterEventHotKey((UInt32)kKeys[i].kc, controlKey, hid, GetApplicationEventTarget(), 0, &gRef[i]) != noErr) { gRef[i] = NULL; continue; }
        n++;                                                  // 등록이 된 것만 macOS 쪽을 끔
        if (CGSIsSymbolicHotKeyEnabled(kKeys[i].sym)) [held addObject:@(kKeys[i].sym)];
    }
    if (held.count) {                                         // 적어 두고 나서 끔 (끄다가 죽어도 되돌릴 수 있게)
        [NSUserDefaults.standardUserDefaults setObject:held forKey:kHeld];
        [NSUserDefaults.standardUserDefaults synchronize];
        for (NSNumber *k in held) CGSSetSymbolicHotKeyEnabled(k.intValue, false);
    }
    gOn = YES;
    if (engine_debug()) fprintf(stderr, "비밀번호 칸: 단축키 %d개를 직접 받음 (macOS 것 %d개 잠깐 끔)\n", n, (int)held.count);
}
static void sync_now(void) {
    // 잠금 화면도 보안 입력이라 그땐 건드리지 않음
    BOOL want = IsSecureEventInputEnabled() && engine_running() && AXIsProcessTrusted() && engine_key_wanted(123) && !screen_locked();
    if (want == gOn) return;
    if (want) turn_on();
    else { turn_off(); if (engine_debug()) fprintf(stderr, "비밀번호 칸 끝: 원래대로\n"); }
}
static OSStatus hot(EventHandlerCallRef next, EventRef e, void *u) {
    EventHotKeyID hid;
    if (GetEventParameter(e, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof hid, NULL, &hid) != noErr || hid.signature != 'MSsk') return eventNotHandledErr;
    engine_key((int)hid.id);
    return noErr;
}
void securekeys_start(void) {
    restore_system_keys();
    EventTypeSpec sp = { kEventClassKeyboard, kEventHotKeyPressed };
    InstallApplicationEventHandler(hot, 1, &sp, NULL, NULL);
    // 보안 입력은 바뀌었다는 알림이 없어서 0.25초마다 봄 (한 번에 1µs 도 안 걸림)
    NSTimer *t = [NSTimer timerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *x) { sync_now(); }];
    t.tolerance = 0.05;
    [NSRunLoop.mainRunLoop addTimer:t forMode:NSRunLoopCommonModes];
}
void securekeys_poke(void) {
    sync_now();
    for (int ms = 40; ms <= 120; ms += 80)                    // 앱이 커서를 되살리면서 조금 뒤에 켜기도 함
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ms * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ sync_now(); });
}
void securekeys_stop(void) { turn_off(); }
