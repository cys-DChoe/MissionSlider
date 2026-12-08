// Mission Slider — 메뉴 막대 앱. 엔진(engine.c)을 같은 프로세스에서 돌리고, 메뉴로 설정 파일을 고침.
// 설정 파일: ~/Library/Application Support/Mission Slider/config.conf
#import <Cocoa/Cocoa.h>
#import <ServiceManagement/ServiceManagement.h>
#include <ApplicationServices/ApplicationServices.h>
#include "engine.h"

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
static NSImage *make_icon(void) {
    NSImage *img = [NSImage imageWithSize:NSMakeSize(24, 16) flipped:YES drawingHandler:^BOOL(NSRect r) {
        CGContextRef cg = NSGraphicsContext.currentContext.CGContext;
        NSRect main = NSMakeRect(9.5, 2.5, 13, 11);           // 지금 화면
        const double shift[] = { 7.0, 3.5 }, alpha[] = { 0.18, 0.42 };
        for (int i = 0; i < 2; i++) {                          // 잔상 2개 (왼쪽일수록 흐림)
            NSBezierPath *g = [NSBezierPath bezierPathWithRoundedRect:NSOffsetRect(main, -shift[i], 0) xRadius:2 yRadius:2];
            g.lineWidth = 1.3; [[NSColor colorWithWhite:0 alpha:alpha[i]] setStroke]; [g stroke];
        }
        // 잔상이 지금 화면 안쪽에 비치지 않게 지움
        CGContextSetBlendMode(cg, kCGBlendModeClear);
        [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(main, -0.6, -0.6) xRadius:2.4 yRadius:2.4] fill];
        CGContextSetBlendMode(cg, kCGBlendModeNormal);
        [NSColor.blackColor set];
        NSBezierPath *m = [NSBezierPath bezierPathWithRoundedRect:main xRadius:2 yRadius:2];
        m.lineWidth = 1.4; [m stroke];
        for (int i = 0; i < 3; i++)                            // 위쪽 데스크탑 줄 (미션 컨트롤)
            [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(11.6 + i * 3.4, 4.4, 2.6, 1.9) xRadius:0.5 yRadius:0.5] fill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(12.2, 7.6, 7.6, 4.0) xRadius:0.8 yRadius:0.8] fill];   // 가운데 창
        return YES;
    }];
    img.template = YES;
    return img;
}

static const double kFastMC = 0.1;   // Mission Control 애니메이션 시간(초). 기본은 약 0.5초
static BOOL fast_mc_on(void) {
    CFPreferencesAppSynchronize(CFSTR("com.apple.dock"));
    CFPropertyListRef v = CFPreferencesCopyAppValue(CFSTR("expose-animation-duration"), CFSTR("com.apple.dock"));
    if (v) CFRelease(v);
    return v != NULL;
}

@interface App : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (strong) NSStatusItem *item;
@property (strong) NSMenuItem *mInstant, *mSlide, *mReverse, *mTrackpad, *mPause, *mStatus, *mLogin, *mFastMC;
@property (strong) NSSlider *slider;
@property (strong) NSTextField *speedLabel;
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
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 250, 58)];
    self.speedLabel = [NSTextField labelWithString:@"슬라이드 속도"];
    self.speedLabel.frame = NSMakeRect(20, 34, 220, 18);
    self.speedLabel.font = [NSFont menuFontOfSize:0];
    [v addSubview:self.speedLabel];
    NSTextField *slow = [NSTextField labelWithString:@"느리게"], *fast = [NSTextField labelWithString:@"빠르게"];
    slow.font = fast.font = [NSFont systemFontOfSize:10]; slow.textColor = fast.textColor = NSColor.secondaryLabelColor;
    slow.frame = NSMakeRect(20, 2, 60, 12); fast.frame = NSMakeRect(190, 2, 50, 12); fast.alignment = NSTextAlignmentRight;
    [v addSubview:slow]; [v addSubview:fast];
    self.slider = [NSSlider sliderWithValue:0 minValue:0 maxValue:41 target:self action:@selector(slid:)];
    self.slider.frame = NSMakeRect(18, 12, 224, 22);
    self.slider.continuous = YES;
    [v addSubview:self.slider];
    NSMenuItem *sv = [[NSMenuItem alloc] init]; sv.view = v; [m addItem:sv];
    [m addItem:NSMenuItem.separatorItem];
    self.mReverse = [self add:m title:@"방향 반대로 (스와이프처럼)" action:@selector(toggleReverse:) tag:0];
    self.mTrackpad = [self add:m title:@"트랙패드 스와이프에도 적용" action:@selector(toggleTrackpad:) tag:0];
    self.mPause   = [self add:m title:@"잠시 끄기" action:@selector(togglePause:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    self.mFastMC  = [self add:m title:@"Mission Control 빠르게 (Ctrl+↑/↓, 트랙패드)" action:@selector(toggleFastMC:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    self.mLogin   = [self add:m title:@"로그인 시 자동 실행" action:@selector(toggleLogin:) tag:0];
    [self add:m title:@"설정 파일 열기…" action:@selector(openConf:) tag:0];
    [m addItem:NSMenuItem.separatorItem];
    [self add:m title:@"Mission Slider 종료" action:@selector(quit:) tag:0];
    self.item.menu = m;

    ensure_conf();
    engine_init(conf_path().fileSystemRepresentation);
    [self startEngine];
}
// 손쉬운 사용 권한이 없으면 권한 창을 한 번 띄우고, 켜질 때까지 2초마다 다시 시도
- (void)startEngine {
    if (engine_try_start()) { [self refreshIcon]; return; }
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
- (BOOL)engineOK { return engine_running(); }
- (void)refreshIcon { self.item.button.appearsDisabled = !conf_on(@"enabled", YES) || ![self engineOK]; }
// 메뉴 열 때마다 설정 파일을 다시 읽어서 체크 표시를 맞춤
- (void)menuWillOpen:(NSMenu *)menu {
    BOOL instant = [get_conf(@"mode") isEqualToString:@"instant"];
    BOOL on = conf_on(@"enabled", YES);
    self.mStatus.title = ![self engineOK] ? @"Mission Slider — 손쉬운 사용 권한 필요" : on ? @"Mission Slider — 켜짐" : @"Mission Slider — 꺼짐";
    self.mInstant.state = instant ? NSControlStateValueOn : NSControlStateValueOff;
    self.mSlide.state   = instant ? NSControlStateValueOff : NSControlStateValueOn;
    NSString *sp = get_conf(@"slide_speed");
    double t = time_for_speed(sp ? sp.doubleValue : 40.3);
    self.slider.doubleValue = round((0.50 - t) * 100);
    [self showTime:t instant:instant];
    self.mReverse.state = conf_on(@"reverse", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mTrackpad.state = conf_on(@"trackpad", NO) ? NSControlStateValueOn : NSControlStateValueOff;
    self.mPause.state = on ? NSControlStateValueOff : NSControlStateValueOn;
    self.mFastMC.state = fast_mc_on() ? NSControlStateValueOn : NSControlStateValueOff;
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
// Mission Control·앱 Exposé 열고 닫는 애니메이션을 짧게 (Dock 숨은 설정). 키보드·트랙패드 둘 다 적용.
// Dock 을 다시 시작해야 반영돼서, 바꾸면 Dock 이 잠깐 깜빡임.
- (void)toggleFastMC:(NSMenuItem *)it {
    CFStringRef key = CFSTR("expose-animation-duration"), dock = CFSTR("com.apple.dock");
    if (fast_mc_on()) CFPreferencesSetAppValue(key, NULL, dock);            // 원래대로 (설정 지움)
    else CFPreferencesSetAppValue(key, (__bridge CFNumberRef)@(kFastMC), dock);
    CFPreferencesAppSynchronize(dock);
    NSTask *t = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/killall" arguments:@[@"Dock"]];
    (void)t;
}
- (void)quit:(NSMenuItem *)it { [NSApp terminate:nil]; }
- (void)openConf:(NSMenuItem *)it {
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:conf_path()]];
}
@end


int main(void) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        app.activationPolicy = NSApplicationActivationPolicyAccessory;   // Dock 아이콘 없이 메뉴 막대에만
        App *d = [App new]; app.delegate = d;
        [app run];
    }
    return 0;
}
