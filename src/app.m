// Mission Slider — 메뉴 막대 앱. 엔진(engine.c)을 같은 프로세스에서 돌리고, 메뉴로 설정 파일을 고침.
// 설정 파일: ~/Library/Application Support/Mission Slider/config.conf
#import <Cocoa/Cocoa.h>
#import <ServiceManagement/ServiceManagement.h>
#include <ApplicationServices/ApplicationServices.h>
#include <notify.h>
#include <signal.h>
#include "engine.h"
#include "update.h"
#include "securekeys.h"

static NSString *conf_dir(void) {
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Mission Slider"];
}
static NSString *conf_path(void) { return [conf_dir() stringByAppendingPathComponent:@"config.conf"]; }

// 설정 파일이 없으면 만듦: 예전 설치(~/Tools/instaspace)의 설정이 있으면 그걸 가져오고, 없으면 기본값
static void ensure_conf(void) {
    NSFileManager *fm = NSFileManager.defaultManager;
    if ([fm fileExistsAtPath:conf_path()]) return;
    [fm createDirectoryAtPath:conf_dir() withIntermediateDirectories:YES attributes:nil error:nil];
    NSString *old = [NSHomeDirectory() stringByAppendingPathComponent:@"Tools/instaspace/instaspace.conf"];
    NSString *src = [fm fileExistsAtPath:old] ? old : [NSBundle.mainBundle pathForResource:@"default" ofType:@"conf"];
    if (src) [fm copyItemAtPath:src toPath:conf_path() error:nil];
}

// key 줄(주석 말고)의 값을 읽음. 없으면 nil
static NSString *get_conf(NSString *key) {
    NSString *text = [NSString stringWithContentsOfFile:conf_path() encoding:NSUTF8StringEncoding error:nil];
    for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
        NSString *t = [line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([t hasPrefix:@"#"]) continue;
        NSRange eq = [t rangeOfString:@"="]; if (eq.location == NSNotFound) continue;
        NSString *k = [[t substringToIndex:eq.location] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([k isEqualToString:key])
            return [[[t substringFromIndex:eq.location + 1] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]
                    componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceCharacterSet].firstObject;
    }
    return nil;
}
static BOOL conf_on(NSString *key, BOOL dflt) {
    NSString *v = get_conf(key); if (!v) return dflt;
    return !([v isEqualToString:@"off"] || [v isEqualToString:@"false"] || [v isEqualToString:@"0"]);
}
static BOOL auto_update_on(void) { return conf_on(@"auto_update", YES); }   // 업데이트 자동 확인. 설정에 없으면 켜짐

// ───────────── 설정 파일 고치기 (메뉴에서 바꿀 때) ─────────────
// key 로 시작하는 줄(주석 말고)을 "key = value" 로 바꿈. 없으면 맨 끝에 붙임.
static void set_conf(NSString *key, NSString *value) {
    NSString *path = conf_path();
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil] ?: @"";
    NSMutableArray *lines = [[text componentsSeparatedByString:@"\n"] mutableCopy];
    NSString *newLine = [NSString stringWithFormat:@"%@ = %@", key, value];
    BOOL done = NO;
    for (NSUInteger i = 0; i < lines.count; i++) {
        NSString *t = [lines[i] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([t hasPrefix:@"#"]) continue;
        NSString *k = [[t componentsSeparatedByString:@"="].firstObject stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([k isEqualToString:key]) { lines[i] = newLine; done = YES; break; }
    }
    if (!done) {
        if (lines.count && [lines.lastObject length] == 0) [lines removeLastObject];
        [lines addObject:newLine]; [lines addObject:@""];
    }
    [[lines componentsJoinedByString:@"\n"] writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil];
}

// ───────────── 앱 누르면 그 데스크탑으로 빠르게 (설정 app_switch) ─────────────
// macOS 는 다른 데스크탑에 창이 있는 앱을 누르면 스스로 약 1초 걸려 넘어감. 이걸 끄고 엔진이 빠르게 넘기게 함.
// 끄는 설정: 시스템 설정 > 데스크탑 및 Dock > "응용 프로그램으로 전환할 때, 응용 프로그램의 윈도우가 열려 있는 스페이스로 전환"
//   = 전역 환경설정 AppleSpacesSwitchOnActivate (값 없으면 켜짐).
// 바꾼 뒤 각 앱(AppKit)이 듣는 분산 알림 com.apple.AppleSpacesSwitchOnActivate 를 보내서 바로 적용됨 (시스템 설정이 하는 것과 같음).
//   Dock 도 이 값을 읽어서 Dock 설정 다시 읽기 알림(com.apple.dock.prefchanged)도 보냄. Dock 을 다시 켜지는(killall) 않음.
// 바꾸기 전 값은 설정 파일 app_switch_prev 에 적어 두고(on/off/unset), 기능을 끄거나 잠시 끄기·권한 없음·앱 종료면 되돌림.
//   app_switch_prev = none 이면 우리가 바꾼 게 없다는 뜻. 앱이 비정상 종료돼도 다음에 켤 때 이 값을 보고 맞춤.
#define SWITCH_KEY CFSTR("AppleSpacesSwitchOnActivate")
// 지금 값: 1 켜짐, 0 꺼짐, -1 값 없음(= 기본 켜짐)
static int sys_switch_get(void) {
    CFPreferencesSynchronize(kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    CFPropertyListRef v = CFPreferencesCopyValue(SWITCH_KEY, kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    if (!v) return -1;
    int r = -1;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) r = CFBooleanGetValue((CFBooleanRef)v) ? 1 : 0;
    else if (CFGetTypeID(v) == CFNumberGetTypeID()) { int i = 0; CFNumberGetValue((CFNumberRef)v, kCFNumberIntType, &i); r = i != 0; }
    CFRelease(v);
    return r;
}
// v: 1 켜기, 0 끄기, -1 값 지우기(기본값으로)
static void sys_switch_set(int v) {
    CFPreferencesSetValue(SWITCH_KEY, v < 0 ? NULL : (v ? kCFBooleanTrue : kCFBooleanFalse),
                          kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    CFPreferencesSynchronize(kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:@"com.apple.AppleSpacesSwitchOnActivate"
                                                                 object:nil userInfo:nil deliverImmediately:YES];
    notify_post("com.apple.dock.prefchanged");
    fprintf(stderr, "시스템 설정 AppleSpacesSwitchOnActivate → %s\n", v < 0 ? "기본값(켜짐)" : v ? "켜짐" : "꺼짐");
}
static NSString *prev_saved(void) {
    NSString *p = get_conf(@"app_switch_prev");
    return (!p || [p isEqualToString:@"none"]) ? nil : p;
}
// 시스템 설정을 끔. 처음 바꾸는 거면 원래 값을 설정 파일에 적어 둠
static void app_switch_apply(void) {
    if (!prev_saved()) {
        int cur = sys_switch_get();
        set_conf(@"app_switch_prev", cur < 0 ? @"unset" : cur ? @"on" : @"off");
    }
    if (sys_switch_get() != 0) sys_switch_set(0);
}
static NSTimeInterval gHandoffUntil;                         // 다른 모니터 넘김으로 잠깐 켜 둔 동안 (아래 app_handoff)
// 적어 둔 원래 값으로 되돌림. 그사이 사용자가 시스템 설정에서 직접 다시 켰으면 그대로 둠.
// 단 우리가 넘김 때문에 잠깐 켜 둔 상태(2초)면 그건 우리 값이니 원래 값으로 맞춤
static void app_switch_restore(void) {
    NSString *p = prev_saved();
    if (!p) return;
    int v = [p isEqualToString:@"on"] ? 1 : [p isEqualToString:@"off"] ? 0 : -1;
    int cur = sys_switch_get();
    BOOL ours = cur == 0 || (cur == 1 && NSProcessInfo.processInfo.systemUptime < gHandoffUntil);
    if (ours && cur != (v < 0 ? 1 : v)) sys_switch_set(v);
    set_conf(@"app_switch_prev", @"none");
}
// 시스템 설정을 꺼 둘지 맞춤: 기능이 켜져 있고(app_switch), 잠시 끄기가 아니고(enabled), 엔진이 돌 때(손쉬운 사용 권한)만 꺼 둠.
// 하나라도 아니면 되돌려서 macOS 가 원래대로 넘기게 함 (아니면 아무도 안 넘김).
// 바뀔 때만 손댐 (지금 꺼 둔 상태 = app_switch_prev 가 있음). 메뉴, 잠시 끄기, 엔진 시작, 설정 파일 직접 고침 때 부름
static void app_switch_sync(void) {
    // 손쉬운 사용 권한을 도중에 빼도 탭(engine_running)은 남아 있어서 권한도 직접 봄
    BOOL want = conf_on(@"app_switch", NO) && conf_on(@"enabled", YES) && engine_running() && AXIsProcessTrusted();
    if (want == (prev_saved() != nil)) return;
    if (want) app_switch_apply(); else app_switch_restore();
}
// 엔진이 못 넘기는 곳(다른 모니터, 칸을 모르는 창): 시스템 설정을 잠깐 켜고 그 앱을 다시 켜서 macOS 가 넘기게 함.
// 앱(AppKit)이 설정 바뀜 알림을 받을 시간(0.15초)을 준 뒤 우리 앱 → 그 앱 순서로 켬. 2초 뒤 다시 끔.
#define HANDOFF_WAIT_S  0.15
#define HANDOFF_BACK_S  2.0
static void app_handoff(int pid) {
    dispatch_async(dispatch_get_main_queue(), ^{
        NSTimeInterval t = NSProcessInfo.processInfo.systemUptime;
        if (t < gHandoffUntil || !prev_saved() || sys_switch_get() != 0) return;   // 이미 넘기는 중이거나 우리가 꺼 둔 게 아님
        gHandoffUntil = t + HANDOFF_BACK_S;
        sys_switch_set(1);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(HANDOFF_WAIT_S * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            NSRunningApplication *ra = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if (ra && !ra.terminated) {
                [NSApp activate];                             // 이미 켜진 앱은 다시 켜도 안 넘어가서, 우리 앱을 거쳐 다시 켬
                [ra activateWithOptions:NSApplicationActivateAllWindows];
            }
        });
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(HANDOFF_BACK_S * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if (prev_saved() && sys_switch_get() == 1) sys_switch_set(0);   // 그사이 기능을 껐으면(prev 없음) 그대로 둠
        });
    });
}
// 엔진이 앱 눌러 이동으로 넘김 신호를 보낸 뒤: 1.5초 안에 데스크탑이 바뀌면 그 앱을 다시 앞으로
// (넘어간 데스크탑의 맨 앞 앱이 대신 켜지는 걸 막음)
static pid_t gRefocusPid; static NSTimeInterval gRefocusUntil;
static void app_jumped(int pid) {
    dispatch_async(dispatch_get_main_queue(), ^{
        gRefocusPid = pid; gRefocusUntil = NSProcessInfo.processInfo.systemUptime + 1.5;
    });
}
// 데스크탑이 바뀌면 누른 앱 창이 지금 화면에 있을 때만 앞으로 가져옴. (다른 데스크탑으로 또 넘어갔으면 건드리지 않음)
// macOS 는 바뀌었다는 알림과 거의 같은 때 그 데스크탑의 맨 앞 앱을 켬 → 0.04초 뒤 바로 가져오고,
// 그 뒤에 macOS 가 다른 앱을 켰을 수 있어서 0.25초 뒤 한 번 더 봄 (전에는 0.25초를 다 기다려서 누른 앱이 늦게 나왔음)
static unsigned gRefocusGen;
static BOOL pid_has_onscreen_window(pid_t pid) {
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list) return NO;
    BOOL found = NO;
    for (NSDictionary *d in (__bridge NSArray *)list) {
        if ([d[(id)kCGWindowOwnerPID] intValue] == pid && [d[(id)kCGWindowLayer] intValue] == 0) { found = YES; break; }
    }
    CFRelease(list);
    return found;
}
static void space_changed(void) {
    if (!gRefocusPid) return;
    if (NSProcessInfo.processInfo.systemUptime > gRefocusUntil) { gRefocusPid = 0; return; }
    unsigned gen = ++gRefocusGen;
    pid_t pid = gRefocusPid;
    for (int i = 0; i < 2; i++)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (i ? 250 : 40) * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (gen != gRefocusGen || gRefocusPid != pid) return;
            if (!pid_has_onscreen_window(pid)) return;      // 그 앱 창이 없는 데스크탑이면 그대로 둠
            if (i) gRefocusPid = 0;                          // 두 번째까지 봤으면 끝
            NSRunningApplication *ra = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            if (ra && !ra.terminated && !ra.active) [ra activateWithOptions:0];
        });
}

// ───────────── Dock 자동 가리기 시간 ─────────────
// Dock 의 숨은 설정 두 개 (com.apple.dock). 값이 없으면 macOS 기본.
//   autohide-delay         = 커서를 끝에 댄 뒤 올라오기 시작할 때까지 기다리는 시간(초). 기본 0.15. 내려갈 때는 기다림 없이 바로 내려감
//   autohide-time-modifier = 애니메이션 시간 배수. 기본 1. 올라올 때와 내려갈 때 Dock 이 같은 값을 써서 따로 못 정함
// 실제 시간 = floor(ln(움직이는 거리/2 + 1) + 1) × 60ms × 배수 → 보통 크기 Dock(거리 약 39~107)에서 0.24초 × 배수 (Dock 코드에서 읽은 식)
// Dock 은 이 값을 켜질 때 한 번만 읽음 (prefchanged 알림으로는 안 바뀜) → 적용하려면 Dock 을 다시 켜야 함. 그래서 "적용" 을 눌러야만 바꿈.
#ifndef DOCK_ID
#define DOCK_ID CFSTR("com.apple.dock")
#endif
#define DOCK_DELAY   CFSTR("autohide-delay")
#define DOCK_ANIM    CFSTR("autohide-time-modifier")
#define DOCK_DELAY_DFLT  0.15
#define DOCK_ANIM_BASE   0.24                                // 배수 1 일 때 걸리는 시간(초)
// 값이 없으면 -1
static double dock_get(CFStringRef key) {
    CFPreferencesAppSynchronize(DOCK_ID);
    id v = CFBridgingRelease(CFPreferencesCopyAppValue(key, DOCK_ID));
    return [v respondsToSelector:@selector(doubleValue)] ? MAX(0, [v doubleValue]) : -1;
}
// v < 0 이면 지움 (= macOS 기본)
static void dock_set(CFStringRef key, double v) {
    CFPreferencesSetAppValue(key, v < 0 ? NULL : (__bridge CFNumberRef)@(v), DOCK_ID);
}
// 저장하고 Dock 을 다시 켬 (끄면 macOS 가 바로 다시 켜 줌). 저장이 안 됐으면 Dock 은 안 건드림
static BOOL dock_commit(void) {
    if (!CFPreferencesAppSynchronize(DOCK_ID)) { fprintf(stderr, "Dock 설정 저장 실패\n"); return NO; }
    for (NSRunningApplication *d in [NSRunningApplication runningApplicationsWithBundleIdentifier:(__bridge NSString *)DOCK_ID])
        kill(d.processIdentifier, SIGTERM);
    return YES;
}

// ───────────── 메뉴 막대 아이콘 ─────────────
// 슬라이드 시간(초) ↔ slide_speed 값. 영상으로 잰 값 사이를 직선으로 이어서 씀.
// 0.50 → 10 은 잰 값이 아니라 15(0.44초) 아래로 이어서 추정한 값
static const double kT[] = { 0.09, 0.12, 0.15, 0.16, 0.23, 0.32, 0.36, 0.41, 0.44, 0.50 };
static const double kV[] = { 43,   41,   40.3, 40,   35,   30,   25,   20,   15,   10   };
static const int kN = 10;
static double speed_for_time(double t) {
    if (t <= kT[0]) return kV[0];
    for (int i = 1; i < kN; i++) if (t <= kT[i]) return kV[i-1] + (kV[i] - kV[i-1]) * (t - kT[i-1]) / (kT[i] - kT[i-1]);
    return kV[kN-1];
}
static double time_for_speed(double v) {
    if (v >= kV[0]) return kT[0];
    for (int i = 1; i < kN; i++) if (v >= kV[i]) return kT[i-1] + (kT[i] - kT[i-1]) * (kV[i-1] - v) / (kV[i-1] - kV[i]);
    return kT[kN-1];
}

// 메뉴 막대 아이콘: 미션 컨트롤 화면(큰 창 + 위쪽 데스크탑 줄)이 오른쪽으로 미끄러지며 잔상을 남기는 모양
// 메뉴 막대 아이콘: 잔상을 남기며 옆으로 미끄러지는 화면. 화면 안 위쪽 줄은 미션 컨트롤의 데스크탑 줄이고,
// 실제 데스크탑 수만큼 칸이 있고 지금 데스크탑 칸만 진함 (데스크탑을 넘기면 아이콘도 따라 바뀜)
static NSImage *make_icon_for(int cur, int count) {
    const CGFloat W = 27, H = 19;
    NSImage *img = [NSImage imageWithSize:NSMakeSize(W, H) flipped:YES drawingHandler:^BOOL(NSRect r) {
        CGContextRef cg = NSGraphicsContext.currentContext.CGContext;
        NSRect main = NSMakeRect(W - 17.2, 2.2, 16.4, 14.6);   // 지금 화면
        const double shift[] = { 8.4, 4.2 }, alpha[] = { 0.18, 0.42 };
        for (int i = 0; i < 2; i++) {                          // 잔상 2개 (왼쪽일수록 흐림)
            NSBezierPath *g = [NSBezierPath bezierPathWithRoundedRect:NSOffsetRect(main, -shift[i], 0) xRadius:2.6 yRadius:2.6];
            g.lineWidth = 1.5; [[NSColor colorWithWhite:0 alpha:alpha[i]] setStroke]; [g stroke];
        }
        CGContextSetBlendMode(cg, kCGBlendModeClear);          // 잔상이 지금 화면 안쪽에 비치지 않게 지움
        [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(main, -0.7, -0.7) xRadius:3 yRadius:3] fill];
        CGContextSetBlendMode(cg, kCGBlendModeNormal);
        [NSColor.blackColor set];
        NSBezierPath *m = [NSBezierPath bezierPathWithRoundedRect:main xRadius:2.6 yRadius:2.6];
        m.lineWidth = 1.6; [m stroke];
        // 데스크탑 줄: 칸 수 = 실제 데스크탑 수 (모르면 3), 지금 칸만 진하게
        int n = count > 0 ? MIN(count, 8) : 3, c = count > 0 ? MIN(MAX(cur, 0), n - 1) : 1;
        CGFloat inner = main.size.width - 4.6, gap = n > 5 ? 0.8 : 1.1, tw = (inner - gap * (n - 1)) / n;
        for (int i = 0; i < n; i++) {
            [[NSColor colorWithWhite:0 alpha:i == c ? 1.0 : 0.35] set];
            [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(NSMinX(main) + 2.3 + i * (tw + gap), NSMinY(main) + 2.4, tw, 2.6) xRadius:0.6 yRadius:0.6] fill];
        }
        [NSColor.blackColor set];                              // 가운데 창
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(NSMinX(main) + 3.4, NSMinY(main) + 6.6, main.size.width - 6.8, 5.2) xRadius:1 yRadius:1] fill];
        return YES;
    }];
    img.template = YES;
    return img;
}
static NSImage *make_icon(void) {
    int cur = 0, count = 0;
    if (!engine_desktop_pos(&cur, &count)) count = 0;
    return make_icon_for(cur, count);
}

// 메뉴의 슬라이드 속도 슬라이더. macOS 27 손잡이는 끝에 가면 슬라이더 칸 바깥으로 반쯤 삐져나와 그려져서,
// 왼쪽 끝(0.50초)에선 손잡이를 잡아도 누른 곳이 칸 바깥이라 안 잡혔음.
// → 칸 바깥 근처를 누르면(SliderRow 가 이리로 보냄) 누른 자리를 칸 안쪽 끝으로 옮긴 클릭으로 바꿔서 macOS 기본 끌기에 넘김.
// (끌기를 직접 처리해 봤는데 메뉴 안에서는 끄는 신호를 못 받아서 아예 안 움직였음 → 끌기는 macOS 기본 그대로)
@interface MSSlider : NSSlider
@end
@implementation MSSlider
- (void)mouseDown:(NSEvent *)e {
    NSPoint q = [self convertPoint:e.locationInWindow fromView:nil];
    NSRect in = NSInsetRect(self.bounds, 2, 2);
    if (NSPointInRect(q, in)) { [super mouseDown:e]; return; }
    NSPoint c = NSMakePoint(MIN(MAX(q.x, NSMinX(in)), NSMaxX(in)), MIN(MAX(q.y, NSMinY(in)), NSMaxY(in)));
    NSPoint w = [self convertPoint:c toView:nil];
    NSEvent *e2 = [NSEvent mouseEventWithType:e.type location:w modifierFlags:e.modifierFlags timestamp:e.timestamp
                                 windowNumber:e.windowNumber context:nil eventNumber:e.eventNumber clickCount:e.clickCount pressure:e.pressure];
    [super mouseDown:e2 ?: e];
}
@end
@interface SliderRow : NSView
@property (weak) NSSlider *slider;
@end
@implementation SliderRow
- (NSView *)hitTest:(NSPoint)p {
    NSView *h = [super hitTest:p];
    if (!self.slider || h == self.slider) return h;
    NSPoint q = [self convertPoint:p fromView:self.superview];
    if (NSPointInRect(q, NSInsetRect(self.slider.frame, -16, -8))) return self.slider;
    return h;
}
@end

@interface App : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (strong) NSStatusItem *item;
@property (strong) NSMenuItem *mInstant, *mSlide, *mReverse, *mTrackpad, *mPause, *mStatus, *mLogin, *mFastMC, *mAutoUpdate, *mDrag, *mMove, *mAppSwitch;
@property (strong) NSSlider *slider;
@property (strong) NSTextField *speedLabel;
@property (strong) NSMenuItem *mDockState, *mDockApply, *mDockReset;
@property (strong) NSSlider *dockDelay, *dockAnim;           // 0.05초 단위
@property (strong) NSTextField *dockDelayLabel, *dockAnimLabel;
@property BOOL dockDelayMoved, dockAnimMoved;                // 메뉴를 연 뒤 슬라이더를 움직였는지 (안 움직인 값은 안 바꿈)
@property (strong) dispatch_source_t confWatch;              // 설정 폴더 감시 (설정 파일 직접 고침)
@end

@implementation App
- (NSMenuItem *)add:(NSMenu *)m title:(NSString *)t action:(SEL)a tag:(NSInteger)tag {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:t action:a keyEquivalent:@""];
    it.target = self; it.tag = tag; [m addItem:it]; return it;
}
- (void)header:(NSMenu *)m title:(NSString *)t {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:t action:nil keyEquivalent:@""];
    it.enabled = NO; [m addItem:it];
}
// Dock 하위 메뉴의 슬라이더 한 줄 (0 ~ 1초, 0.05초 단위)
- (NSMenuItem *)dockRow:(NSTextField **)label slider:(NSSlider **)slider left:(NSString *)l right:(NSString *)r {
    SliderRow *v = [[SliderRow alloc] initWithFrame:NSMakeRect(0, 0, 270, 58)];
    NSTextField *t = [NSTextField labelWithString:@""];
    t.frame = NSMakeRect(20, 34, 240, 18); t.font = [NSFont menuFontOfSize:0];
    NSTextField *a = [NSTextField labelWithString:l], *b = [NSTextField labelWithString:r];
    a.font = b.font = [NSFont systemFontOfSize:10]; a.textColor = b.textColor = NSColor.secondaryLabelColor;
    a.frame = NSMakeRect(20, 2, 80, 12); b.frame = NSMakeRect(180, 2, 80, 12); b.alignment = NSTextAlignmentRight;
    NSSlider *sl = [MSSlider sliderWithValue:0 minValue:0 maxValue:20 target:self action:@selector(dockSlid:)];
    sl.frame = NSMakeRect(24, 12, 232, 22); sl.continuous = YES;
    for (NSView *x in @[ t, a, b, sl ]) [v addSubview:x];
    v.slider = sl; *label = t; *slider = sl;
    NSMenuItem *it = [[NSMenuItem alloc] init]; it.view = v; return it;
}
- (NSMenu *)dockMenu {
    NSMenu *m = [[NSMenu alloc] init]; m.autoenablesItems = NO;
    self.mDockState = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    self.mDockState.enabled = NO; [m addItem:self.mDockState];
    NSTextField *t; NSSlider *s;
    [m addItem:[self dockRow:&t slider:&s left:@"바로" right:@"1초"]]; self.dockDelayLabel = t; self.dockDelay = s;
    [m addItem:[self dockRow:&t slider:&s left:@"바로" right:@"1초"]]; self.dockAnimLabel = t; self.dockAnim = s;
    [m addItem:NSMenuItem.separatorItem];
    self.mDockApply = [self add:m title:@"적용 (Dock 이 한 번 다시 켜짐)" action:@selector(dockApply:) tag:0];
    self.mDockReset = [self add:m title:@"macOS 기본값으로 (Dock 이 한 번 다시 켜짐)" action:@selector(dockReset:) tag:0];
    return m;
}
// 메뉴 열 때: 지금 Dock 설정을 읽어서 맞춤
- (void)dockLoad {
    double d = dock_get(DOCK_DELAY), a = dock_get(DOCK_ANIM);
    self.dockDelayMoved = self.dockAnimMoved = NO;
    self.dockDelay.doubleValue = round((d < 0 ? DOCK_DELAY_DFLT : d) * 20);
    self.dockAnim.doubleValue  = round((a < 0 ? 1 : a) * DOCK_ANIM_BASE * 20);
    self.dockDelayLabel.stringValue = d < 0 ? [NSString stringWithFormat:@"올라오기 전 대기  %.2f초 (기본)", DOCK_DELAY_DFLT]
                                            : [NSString stringWithFormat:@"올라오기 전 대기  %.2f초", d];
    self.dockAnimLabel.stringValue  = a < 0 ? [NSString stringWithFormat:@"올라오고 내려가는 시간  약 %.2f초 (기본)", DOCK_ANIM_BASE]
                                            : [NSString stringWithFormat:@"올라오고 내려가는 시간  약 %.2f초", a * DOCK_ANIM_BASE];
    Boolean ok = false;
    BOOL hide = CFPreferencesGetAppBooleanValue(CFSTR("autohide"), DOCK_ID, &ok) && ok;
    self.mDockState.title = hide ? @"Dock 자동 가리기 켜져 있음" : @"Dock 자동 가리기가 꺼져 있음 (켜야 보임)";
    self.mDockApply.enabled = NO;
    self.mDockReset.enabled = d >= 0 || a >= 0;
}
- (void)dockSlid:(NSSlider *)sl {
    double t = round(sl.doubleValue) / 20;
    if (sl == self.dockDelay) {
        self.dockDelayMoved = YES;
        self.dockDelayLabel.stringValue = [NSString stringWithFormat:@"올라오기 전 대기  %.2f초", t];
    } else {
        self.dockAnimMoved = YES;
        self.dockAnimLabel.stringValue = [NSString stringWithFormat:@"올라오고 내려가는 시간  약 %.2f초", t];
    }
    self.mDockApply.enabled = YES;
}
- (void)dockApply:(NSMenuItem *)it {
    if (self.dockDelayMoved) dock_set(DOCK_DELAY, round(self.dockDelay.doubleValue) / 20);
    if (self.dockAnimMoved)  dock_set(DOCK_ANIM, round(self.dockAnim.doubleValue) / 20 / DOCK_ANIM_BASE);
    if (dock_commit()) fprintf(stderr, "Dock 가리기: 대기 %.2f, 배수 %.2f (-1 = 기본)\n", dock_get(DOCK_DELAY), dock_get(DOCK_ANIM));
}
- (void)dockReset:(NSMenuItem *)it {
    dock_set(DOCK_DELAY, -1); dock_set(DOCK_ANIM, -1);
    if (dock_commit()) fprintf(stderr, "Dock 가리기: macOS 기본값으로\n");
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    self.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    self.item.button.image = make_icon();
    self.item.button.toolTip = @"Mission Slider";

    NSMenu *m = [[NSMenu alloc] init]; m.delegate = self; m.autoenablesItems = NO;
    self.mStatus = [[NSMenuItem alloc] initWithTitle:@"Mission Slider" action:nil keyEquivalent:@""];
    self.mStatus.enabled = NO; [m addItem:self.mStatus];
    [m addItem:NSMenuItem.separatorItem];
    [self header:m title:@"전환 방식"];
    self.mInstant = [self add:m title:@"즉시 (애니메이션 없음)" action:@selector(setMode:) tag:0];
    self.mSlide   = [self add:m title:@"슬라이드" action:@selector(setMode:) tag:2];
    [m addItem:NSMenuItem.separatorItem];
    // 슬라이드 속도: 왼쪽 = 느리게(0.50초), 오른쪽 = 빠르게(0.09초)
    SliderRow *v = [[SliderRow alloc] initWithFrame:NSMakeRect(0, 0, 250, 58)];
    self.speedLabel = [NSTextField labelWithString:@"슬라이드 속도"];
    self.speedLabel.frame = NSMakeRect(20, 34, 220, 18);
    self.speedLabel.font = [NSFont menuFontOfSize:0];
    [v addSubview:self.speedLabel];
    NSTextField *slow = [NSTextField labelWithString:@"느리게"], *fast = [NSTextField labelWithString:@"빠르게"];
    slow.font = fast.font = [NSFont systemFontOfSize:10]; slow.textColor = fast.textColor = NSColor.secondaryLabelColor;
    slow.frame = NSMakeRect(20, 2, 60, 12); fast.frame = NSMakeRect(190, 2, 50, 12); fast.alignment = NSTextAlignmentRight;
    [v addSubview:slow]; [v addSubview:fast];
    self.slider = [MSSlider sliderWithValue:0 minValue:0 maxValue:41 target:self action:@selector(slid:)];
    self.slider.frame = NSMakeRect(24, 12, 212, 22);           // 양쪽에 손잡이가 삐져나올 자리를 둠
    self.slider.continuous = YES;
    [v addSubview:self.slider]; v.slider = self.slider;
    NSMenuItem *sv = [[NSMenuItem alloc] init]; sv.view = v; [m addItem:sv];
    [m addItem:NSMenuItem.separatorItem];
    self.mReverse = [self add:m title:@"트랙패드 방향 반대로" action:@selector(toggleReverse:) tag:0];
    self.mTrackpad = [self add:m title:@"트랙패드 스와이프에도 적용" action:@selector(toggleTrackpad:) tag:0];
    self.mPause   = [self add:m title:@"잠시 끄기" action:@selector(togglePause:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    self.mFastMC  = [self add:m title:@"Mission Control 빠르게 (Ctrl+↑/↓, 트랙패드)" action:@selector(toggleFastMC:) tag:0];
    self.mDrag    = [self add:m title:@"창 끌어서 화면 끝 → 옆 데스크탑" action:@selector(toggleDrag:) tag:0];
    self.mMove    = [self add:m title:@"지금 창을 다른 데스크탑으로 (Ctrl+Shift+←/→, 숫자)" action:@selector(toggleMove:) tag:0];
    self.mAppSwitch = [self add:m title:@"앱 누르면 그 데스크탑으로 빠르게" action:@selector(toggleAppSwitch:) tag:0];
    NSMenuItem *dock = [self add:m title:@"Dock 자동 가리기 시간" action:nil tag:0];
    dock.submenu = [self dockMenu];
    [m addItem:NSMenuItem.separatorItem];
    self.mLogin   = [self add:m title:@"로그인 시 자동 실행" action:@selector(toggleLogin:) tag:0];
    [self add:m title:@"설정 파일 열기…" action:@selector(openConf:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    self.mAutoUpdate = [self add:m title:@"업데이트 자동 확인" action:@selector(toggleAutoUpdate:) tag:0];
    [self add:m title:@"업데이트 확인…" action:@selector(checkUpdate:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    [self add:m title:@"Mission Slider 종료" action:@selector(quit:) tag:0];
    self.item.menu = m;

    ensure_conf();
    fprintf(stderr, "Mission Slider %s 시작\n", updater_version().UTF8String);
    updater_start(auto_update_on);                            // 새 버전이 있으면 창으로 물어봄 (스스로 설치하지 않음)
    engine_init(conf_path().fileSystemRepresentation);
    // 앱 누르면 그 데스크탑으로: 바꿔 둔 게 남아 있으면(비정상 종료) 일단 되돌림. 끄는 건 엔진이 시작된 뒤(startEngine)
    app_switch_sync();
    engine_set_app_jumped(app_jumped);
    engine_set_app_handoff(app_handoff);
    [self watchConf];
    NSNotificationCenter *wc = NSWorkspace.sharedWorkspace.notificationCenter;
    [wc addObserverForName:NSWorkspaceDidActivateApplicationNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
        NSRunningApplication *ra = note.userInfo[NSWorkspaceApplicationKey];
        if (ra) engine_app_activated(ra.processIdentifier);  // 판단·이동은 엔진이 뒤에서 함
        securekeys_poke();
    }];
    for (NSNotificationName n in @[ NSWorkspaceDidHideApplicationNotification, NSWorkspaceDidTerminateApplicationNotification ])
        [wc addObserverForName:n object:nil queue:nil usingBlock:^(NSNotification *note) { engine_app_gone(); }];
    [wc addObserverForName:NSWorkspaceActiveSpaceDidChangeNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
        engine_space_changed();
        securekeys_poke();
        self.item.button.image = make_icon();   // 아이콘의 데스크탑 줄을 지금 위치로
        space_changed();
    }];
    securekeys_start();                                       // 비밀번호 칸에서도 단축키가 되게
    [self startEngine];
    // kill·로그아웃 등으로 SIGTERM/SIGINT/SIGHUP 을 받아도 시스템 설정을 되돌리고 끝냄 (강제 종료·크래시는 다음에 켤 때 되돌림)
    static dispatch_source_t sigs[3];
    int nums[3] = { SIGTERM, SIGINT, SIGHUP };
    for (int i = 0; i < 3; i++) {
        signal(nums[i], SIG_IGN);
        sigs[i] = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t)nums[i], 0, dispatch_get_main_queue());
        int sig = nums[i];
        dispatch_source_set_event_handler(sigs[i], ^{
            fprintf(stderr, "신호 %d 받음 → 시스템 설정 되돌리고 종료\n", sig);
            app_switch_restore();
            securekeys_stop();
            exit(0);
        });
        dispatch_resume(sigs[i]);
    }
    // 권한을 빼는 등 알림 없이 바뀌는 경우를 위해 10초마다 맞춰 봄
    [NSTimer scheduledTimerWithTimeInterval:10 repeats:YES block:^(NSTimer *t) { app_switch_sync(); }];
}
// 손쉬운 사용 권한이 없으면 권한 창을 한 번 띄우고, 켜질 때까지 2초마다 다시 시도
- (void)startEngine {
    if (engine_try_start()) { app_switch_sync(); [self refreshIcon]; return; }
    static BOOL asked = NO;
    if (!asked) {
        asked = YES;
        NSDictionary *opt = @{ (__bridge NSString *)kAXTrustedCheckOptionPrompt: @YES };
        AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opt);
        fprintf(stderr, "손쉬운 사용 권한을 기다리는 중\n");
    }
    [self refreshIcon];
    [self performSelector:@selector(startEngine) withObject:nil afterDelay:2.0];
}
// 설정 파일을 직접 고쳐도(app_switch, enabled) 시스템 설정이 맞게: 설정 폴더가 바뀌면 0.3초 뒤 맞춤.
// set_conf 는 새 파일로 바꿔 끼우므로(atomically) 파일 말고 폴더를 봄. 우리가 쓴 것도 걸리지만 바뀐 게 없으면 아무것도 안 함
- (void)watchConf {
    int fd = open(conf_dir().fileSystemRepresentation, O_EVTONLY);
    if (fd < 0) return;
    dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE, fd, DISPATCH_VNODE_WRITE, dispatch_get_main_queue());
    if (!src) { close(fd); return; }
    static BOOL pending = NO;
    dispatch_source_set_event_handler(src, ^{
        if (pending) return;
        pending = YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            pending = NO;
            app_switch_sync();
        });
    });
    dispatch_source_set_cancel_handler(src, ^{ close(fd); });
    dispatch_resume(src);
    self.confWatch = src;
}
- (BOOL)engineOK { return engine_running(); }
- (void)refreshIcon { self.item.button.appearsDisabled = !conf_on(@"enabled", YES) || ![self engineOK]; }
// 메뉴 열 때마다 설정 파일을 다시 읽어서 체크 표시를 맞춤
- (void)menuWillOpen:(NSMenu *)menu {
    BOOL instant = [get_conf(@"mode") isEqualToString:@"instant"];
    BOOL on = conf_on(@"enabled", YES);
    self.mStatus.title = [NSString stringWithFormat:@"Mission Slider %@ — %@", updater_version(),
                          ![self engineOK] ? @"손쉬운 사용 권한 필요" : on ? @"켜짐" : @"꺼짐"];
    self.mInstant.state = instant ? NSControlStateValueOn : NSControlStateValueOff;
    self.mSlide.state   = instant ? NSControlStateValueOff : NSControlStateValueOn;
    NSString *sp = get_conf(@"slide_speed");
    double t = time_for_speed(sp ? sp.doubleValue : 40.3);
    self.slider.doubleValue = round((0.50 - t) * 100);
    [self showTime:t instant:instant];
    [self dockLoad];
    self.mReverse.state = conf_on(@"reverse", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mTrackpad.state = conf_on(@"trackpad", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mPause.state = on ? NSControlStateValueOff : NSControlStateValueOn;
    self.mFastMC.state = conf_on(@"mission_control", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mDrag.state = conf_on(@"drag_switch", YES) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mMove.state = conf_on(@"move_window", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mAppSwitch.state = conf_on(@"app_switch", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mAutoUpdate.state = auto_update_on() ? NSControlStateValueOn : NSControlStateValueOff;
    self.mLogin.state = SMAppService.mainAppService.status == SMAppServiceStatusEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    [self refreshIcon];
}
- (void)setMode:(NSMenuItem *)it {
    set_conf(@"mode", it.tag == 0 ? @"instant" : @"slide");
}
- (void)showTime:(double)t instant:(BOOL)instant {
    self.speedLabel.stringValue = instant ? [NSString stringWithFormat:@"슬라이드 속도  %.2f초  (움직이면 슬라이드로)", t]
                                          : [NSString stringWithFormat:@"슬라이드 속도  %.2f초", t];
}
// 슬라이더는 항상 움직일 수 있음. 움직이면 슬라이드 모드로 바뀜
- (void)slid:(NSSlider *)sl {
    double t = 0.50 - round(sl.doubleValue) / 100.0;           // 0.01초 단위
    set_conf(@"slide_speed", [NSString stringWithFormat:@"%.1f", speed_for_time(t)]);
    if (self.mInstant.state == NSControlStateValueOn) {
        set_conf(@"mode", @"slide");
        self.mInstant.state = NSControlStateValueOff; self.mSlide.state = NSControlStateValueOn;
    }
    [self showTime:t instant:NO];
}
- (void)toggleTrackpad:(NSMenuItem *)it { set_conf(@"trackpad", conf_on(@"trackpad", NO) ? @"off" : @"on"); }
- (void)toggleReverse:(NSMenuItem *)it { set_conf(@"reverse", conf_on(@"reverse", NO) ? @"off" : @"on"); }
- (void)togglePause:(NSMenuItem *)it {
    set_conf(@"enabled", conf_on(@"enabled", YES) ? @"off" : @"on");
    app_switch_sync();                                        // 잠시 끄는 동안은 시스템 설정을 되돌려서 macOS 가 넘기게 함
    [self refreshIcon];
}
// 로그인 항목 등록/해제 (macOS 가 알림을 띄울 수 있음)
- (void)toggleLogin:(NSMenuItem *)it {
    SMAppService *svc = SMAppService.mainAppService;
    NSError *err = nil;
    if (svc.status == SMAppServiceStatusEnabled) [svc unregisterAndReturnError:&err];
    else [svc registerAndReturnError:&err];
    if (svc.status == SMAppServiceStatusRequiresApproval) [SMAppService openSystemSettingsLoginItems];
    if (err) fprintf(stderr, "로그인 항목 변경 실패: %s\n", err.localizedDescription.UTF8String);
}
// Mission Control(Ctrl+↑)·앱 Exposé(Ctrl+↓) 빠르게 — 엔진이 빠른 위아래 스와이프 신호를 보냄. 트랙패드는 "트랙패드 스와이프에도 적용"이 켜져 있을 때.
- (void)toggleFastMC:(NSMenuItem *)it { set_conf(@"mission_control", conf_on(@"mission_control", NO) ? @"off" : @"on"); }
// 창 끌어서 화면 끝 → 옆 데스크탑 (엔진이 누를 때마다 설정을 읽음)
- (void)toggleMove:(NSMenuItem *)it { set_conf(@"move_window", conf_on(@"move_window", NO) ? @"off" : @"on"); }
- (void)toggleDrag:(NSMenuItem *)it { set_conf(@"drag_switch", conf_on(@"drag_switch", YES) ? @"off" : @"on"); }
// 앱 누르면 그 데스크탑으로 빠르게: 처음 켤 때 무엇이 바뀌는지 알리고 "확인" 을 눌러야 켬
- (void)toggleAppSwitch:(NSMenuItem *)it {
    if (conf_on(@"app_switch", NO)) {
        set_conf(@"app_switch", @"off");
        app_switch_sync();
        return;
    }
    if (!conf_on(@"app_switch_agreed", NO)) {
        [NSApp activate];
        NSAlert *a = [NSAlert new];
        a.messageText = @"앱 누르면 그 데스크탑으로 빠르게";
        a.informativeText = @"Dock, Cmd+Tab, 알림으로 앱을 눌렀을 때 그 앱 창이 다른 데스크탑에만 있으면, macOS 의 느린 이동 대신 Mission Slider 가 빠르게 넘겨 줍니다.\n\n"
                            @"이를 위해 시스템 설정 > 데스크탑 및 Dock 의 \"응용 프로그램으로 전환할 때, 응용 프로그램의 윈도우가 열려 있는 스페이스로 전환\" 을 끕니다.\n\n"
                            @"이 기능을 끄거나 Mission Slider 를 종료하면 원래 값으로 되돌립니다.";
        [a addButtonWithTitle:@"확인"];
        [a addButtonWithTitle:@"취소"];
        if ([a runModal] != NSAlertFirstButtonReturn) return;
        set_conf(@"app_switch_agreed", @"on");
    }
    set_conf(@"app_switch", @"on");
    app_switch_sync();                                        // 잠시 끄기 중이거나 권한이 없으면 그때까지 기다렸다가 끔
}
// 업데이트 자동 확인: 켜져 있으면 시작 10초 뒤와 하루마다 새 버전을 확인해서, 있으면 패치 내용을 보여 주고 설치할지 물어봄.
// 꺼져 있으면 메뉴의 "업데이트 확인…" 때만 확인함
- (void)toggleAutoUpdate:(NSMenuItem *)it { set_conf(@"auto_update", auto_update_on() ? @"off" : @"on"); }
- (void)checkUpdate:(NSMenuItem *)it { updater_check_now(); }
- (void)quit:(NSMenuItem *)it { [NSApp terminate:nil]; }
// 종료할 때 (메뉴, 업데이트, 로그아웃): 바꿔 둔 시스템 설정을 되돌림. 다음에 켜면 다시 끔
- (void)applicationWillTerminate:(NSNotification *)n { app_switch_restore(); securekeys_stop(); }
- (void)openConf:(NSMenuItem *)it {
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:conf_path()]];
}
@end


int main(void) {
    // 로그: ~/Library/Logs/Mission Slider.log (문제 생겼을 때 확인용)
    NSString *log = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/Mission Slider.log"];
    freopen(log.fileSystemRepresentation, "a", stderr); setvbuf(stderr, NULL, _IOLBF, 0);
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        // 업데이트로 켜졌으면 예전 앱이 꺼지길 기다리고 작업 폴더를 지움 (엔진보다 먼저).
        // NSApplication 을 만든 뒤에 불러야 예전 앱이 '새 앱이 떴다'를 알아채고 바로 꺼짐 (먼저 부르면 서로 기다리느라 8초 걸렸음)
        updater_after_update();
        app.activationPolicy = NSApplicationActivationPolicyAccessory;   // Dock 아이콘 없이 메뉴 막대에만
        App *d = [App new]; app.delegate = d;
        [app run];
    }
    return 0;
}
