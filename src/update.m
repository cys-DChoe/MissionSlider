// 자동 업데이트 (보통 Mac 앱들이 쓰는 방식처럼 "뒤에서 받아 두고, 나중에 설치")
// 1) 시작 20초 뒤와 하루마다 GitHub API 로 최신 릴리스 버전을 읽음
// 2) 지금보다 새것이면 macOS 버전에 맞는 dmg 를 받아서, 앱 옆에 숨김 이름(.Mission Slider.update.app)으로 꺼내 둠
// 3) 꺼낸 앱이 지금 앱과 같은 인증서("Mission Slider Signing")로 서명됐는지 확인 — 아니면 버림
// 4) 설치 시점: 메뉴 "업데이트 설치" 를 누를 때(바로 다시 켬), 앱을 끌 때(끈 뒤 바꿔 끼움), 다음에 켤 때(켜자마자 바꿔 끼우고 다시 켬)
// 같은 인증서라서 손쉬운 사용 권한은 그대로 유지됨. 임시 서명(ad-hoc) 빌드는 3)에서 걸러져서 자동 업데이트가 안 됨.
#import <Cocoa/Cocoa.h>
#import <Security/Security.h>
#include <stdarg.h>
#include "update.h"

static NSString *const kAPI = @"https://api.github.com/repos/cys-DChoe/MissionSlider/releases/latest";
static const NSTimeInterval kFirstDelay = 20, kInterval = 24 * 3600;
static BOOL (*gAutoOn)(void);
static void (^gChanged)(void);
static BOOL gBusy;                                            // 확인·받기가 겹치지 않게 (메인 스레드에서만 바꿈)
static BOOL gApplying;                                        // 바꿔 끼우는 스크립트를 이미 띄웠음
static NSString *gReady;                                      // 받아 둔 새 버전

static void ulog(NSString *fmt, ...) {
    static NSDateFormatter *df;
    static dispatch_once_t once; dispatch_once(&once, ^{ df = [NSDateFormatter new]; df.dateFormat = @"MM-dd HH:mm:ss.SSS"; });
    va_list ap; va_start(ap, fmt);
    NSString *s = [[NSString alloc] initWithFormat:fmt arguments:ap];
    va_end(ap);
    @synchronized (df) { fprintf(stderr, "%s 업데이트: %s\n", [df stringFromDate:NSDate.date].UTF8String, s.UTF8String); }
}

NSString *updater_version(void) {
    return NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"] ?: @"0";
}
NSString *updater_ready_version(void) { return gReady; }

static NSComparisonResult cmp_ver(NSString *a, NSString *b) {
    NSArray *x = [a componentsSeparatedByString:@"."], *y = [b componentsSeparatedByString:@"."];
    for (NSUInteger i = 0; i < MAX(x.count, y.count); i++) {
        int p = i < x.count ? [x[i] intValue] : 0, q = i < y.count ? [y[i] intValue] : 0;
        if (p != q) return p < q ? NSOrderedAscending : NSOrderedDescending;
    }
    return NSOrderedSame;
}

// macOS 27 이상은 기본 dmg, 15~26 은 Sequoia dmg (나중에 27 로 올리면 다음 업데이트 때 기본 dmg 로 넘어감)
static NSString *asset_name(void) {
    return NSProcessInfo.processInfo.operatingSystemVersion.majorVersion >= 27 ? @"MissionSlider.dmg" : @"MissionSlider-Sequoia.dmg";
}
static NSString *app_path(void) { return NSBundle.mainBundle.bundlePath; }
static NSString *stage_path(void) {
    return [app_path().stringByDeletingLastPathComponent stringByAppendingPathComponent:@".Mission Slider.update.app"];
}
static NSString *work_path(void) { return [NSTemporaryDirectory() stringByAppendingPathComponent:@"MissionSlider-update"]; }

static int run(NSString *tool, NSArray<NSString *> *args) {
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:tool]; t.arguments = args;
    t.standardOutput = NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return -1;
    [t waitUntilExit];
    return t.terminationStatus;
}

// 새 앱이 지금 앱과 같은 서명 조건(같은 번들 ID + 같은 인증서)을 만족하는지
static BOOL same_signer(NSString *path) {
    SecCodeRef me = NULL; SecRequirementRef req = NULL; SecStaticCodeRef other = NULL; BOOL ok = NO;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &me) == errSecSuccess &&
        SecCodeCopyDesignatedRequirement((SecStaticCodeRef)me, kSecCSDefaultFlags, &req) == errSecSuccess &&
        SecStaticCodeCreateWithPath((__bridge CFURLRef)[NSURL fileURLWithPath:path], kSecCSDefaultFlags, &other) == errSecSuccess)
        ok = SecStaticCodeCheckValidity(other, kSecCSCheckAllArchitectures | kSecCSStrictValidate, req) == errSecSuccess;
    if (me) CFRelease(me);
    if (req) CFRelease(req);
    if (other) CFRelease(other);
    return ok;
}
// 받아 둔 앱이 쓸 만한지 (있고, 같은 인증서고, 지금보다 새것) → 그 버전, 아니면 nil
static NSString *valid_stage(void) {
    NSString *stage = stage_path();
    NSString *ver = [NSDictionary dictionaryWithContentsOfFile:[stage stringByAppendingPathComponent:@"Contents/Info.plist"]][@"CFBundleShortVersionString"];
    if (!ver || cmp_ver(ver, updater_version()) != NSOrderedDescending || !same_signer(stage)) return nil;
    return ver;
}

static void on_main(dispatch_block_t b) { dispatch_async(dispatch_get_main_queue(), b); }
static void alert(NSString *title, NSString *text) {
    on_main(^{
        [NSApp activateIgnoringOtherApps:YES];
        NSAlert *a = [NSAlert new]; a.messageText = title; a.informativeText = text ?: @"";
        [a runModal];
    });
}
// 실패하면 로그에 남기고, 메뉴에서 직접 확인한 경우엔 창으로도 알림
static void fail(BOOL interactive, NSString *why) {
    ulog(@"%@", why);
    on_main(^{ gBusy = NO; });
    if (interactive) alert(@"업데이트 못 함", why);
}

// 앱이 완전히 꺼지길 기다렸다가 받아 둔 앱으로 바꿔 끼움. relaunch 면 다시 켬. 실패하면 원래 앱을 되돌려 놓음
static BOOL spawn_swap(BOOL relaunch) {
    if (gApplying) return YES;
    NSString *sh =
        @"while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done\n"
        @"if mv \"$2\" \"$2.old\"; then\n"
        @"  if mv \"$3\" \"$2\"; then rm -rf \"$2.old\"; else mv \"$2.old\" \"$2\"; fi\n"
        @"fi\n"
        @"rm -rf \"$3\" \"$4\"\n"
        @"[ \"$5\" = 1 ] && open \"$2\"\n"
        @"exit 0\n";
    NSTask *t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
    t.arguments = @[@"-c", sh, @"ms-update", [NSString stringWithFormat:@"%d", getpid()], app_path(), stage_path(), work_path(),
                    relaunch ? @"1" : @"0"];
    if (![t launchAndReturnError:nil]) { ulog(@"바꿔 끼우는 스크립트를 못 띄움"); return NO; }
    gApplying = YES;
    return YES;
}

static void apply_and_relaunch(NSString *ver) {
    ulog(@"%@ → %@ 설치, 다시 켬", updater_version(), ver);
    if (spawn_swap(YES)) on_main(^{ [NSApp terminate:nil]; });
}

// dmg 받기 → 앱 꺼내서 숨김 이름으로 앱 옆에 둠 → 서명 확인. 끝나면 done(버전) (실패면 done 안 부름)
static void download(NSURL *url, BOOL interactive, void (^done)(NSString *ver)) {
    NSString *dir = app_path().stringByDeletingLastPathComponent;
    if ([app_path() hasPrefix:@"/Volumes/"]) { fail(interactive, @"dmg 안에서 실행 중이라 업데이트 안 함. 응용 프로그램 폴더로 옮긴 뒤 다시 해 주세요."); return; }
    if (![NSFileManager.defaultManager isWritableFileAtPath:dir]) { fail(interactive, [NSString stringWithFormat:@"%@ 에 쓸 권한이 없음", dir]); return; }
    ulog(@"%@ 받는 중", url.absoluteString);
    [[NSURLSession.sharedSession downloadTaskWithURL:url completionHandler:^(NSURL *loc, NSURLResponse *r, NSError *e) {
        NSFileManager *fm = NSFileManager.defaultManager;
        NSInteger code = [r isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *)r).statusCode : 0;
        if (!loc || e || code != 200) { fail(interactive, [NSString stringWithFormat:@"dmg 를 못 받음 (%ld %@)", (long)code, e.localizedDescription ?: @""]); return; }
        NSString *work = work_path(), *stage = stage_path();
        [fm removeItemAtPath:work error:nil];
        [fm createDirectoryAtPath:work withIntermediateDirectories:YES attributes:nil error:nil];
        NSString *dmg = [work stringByAppendingPathComponent:@"update.dmg"], *mnt = [work stringByAppendingPathComponent:@"mnt"];
        [fm moveItemAtPath:loc.path toPath:dmg error:nil];    // 이 함수가 끝나면 loc 은 지워지므로 바로 옮김
        [fm createDirectoryAtPath:mnt withIntermediateDirectories:YES attributes:nil error:nil];
        if (run(@"/usr/bin/hdiutil", @[@"attach", @"-nobrowse", @"-readonly", @"-noautoopen", @"-quiet", @"-mountpoint", mnt, dmg]) != 0) {
            [fm removeItemAtPath:work error:nil]; fail(interactive, @"dmg 를 못 엶"); return;
        }
        [fm removeItemAtPath:stage error:nil];
        int cp = run(@"/usr/bin/ditto", @[[mnt stringByAppendingPathComponent:@"Mission Slider.app"], stage]);
        run(@"/usr/bin/hdiutil", @[@"detach", @"-quiet", @"-force", mnt]);
        [fm removeItemAtPath:work error:nil];
        NSString *ver = cp == 0 ? valid_stage() : nil;
        if (!ver) {
            [fm removeItemAtPath:stage error:nil];
            fail(interactive, @"받은 앱을 못 씀 (꺼내기 실패, 버전이 새것이 아님, 또는 서명이 지금 앱과 다름)"); return;
        }
        on_main(^{ gBusy = NO; done(ver); });
    }] resume];
}

static void check(BOOL interactive) {
    if (gBusy) { if (interactive) alert(@"업데이트 확인 중", @"이미 확인하고 있음. 잠시 뒤 다시 해 주세요."); return; }
    if (gReady && !interactive) return;                       // 이미 받아 둠
    gBusy = YES;
    NSMutableURLRequest *rq = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:kAPI]];
    [rq setValue:@"application/vnd.github+json" forHTTPHeaderField:@"Accept"];
    [rq setValue:@"MissionSlider-Updater" forHTTPHeaderField:@"User-Agent"];
    rq.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData; rq.timeoutInterval = 20;
    [[NSURLSession.sharedSession dataTaskWithRequest:rq completionHandler:^(NSData *d, NSURLResponse *r, NSError *e) {
        id j = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
        NSString *tag = [j isKindOfClass:NSDictionary.class] ? j[@"tag_name"] : nil;
        if (![tag isKindOfClass:NSString.class]) { fail(interactive, [NSString stringWithFormat:@"최신 버전 정보를 못 받음 %@", e.localizedDescription ?: @""]); return; }
        NSString *latest = [tag hasPrefix:@"v"] ? [tag substringFromIndex:1] : tag, *cur = updater_version();
        if (cmp_ver(latest, cur) != NSOrderedDescending) {
            ulog(@"최신 버전임 (%@)", cur); on_main(^{ gBusy = NO; });
            if (interactive) alert(@"최신 버전입니다", [NSString stringWithFormat:@"Mission Slider %@", cur]);
            return;
        }
        NSString *want = asset_name(), *link = nil;
        id assets = j[@"assets"];
        if ([assets isKindOfClass:NSArray.class])
            for (id a in assets)
                if ([a isKindOfClass:NSDictionary.class] && [a[@"name"] isEqual:want] && [a[@"browser_download_url"] isKindOfClass:NSString.class]) link = a[@"browser_download_url"];
        NSURL *url = link ? [NSURL URLWithString:link] : nil;
        if (!url || ![url.scheme isEqualToString:@"https"] || ![url.host isEqualToString:@"github.com"]) {
            fail(interactive, [NSString stringWithFormat:@"%@ 릴리스에 %@ 가 없음", tag, want]); return;
        }
        ulog(@"새 버전 %@ 있음 (지금 %@)", latest, cur);
        if (!interactive) {                                   // 자동: 받아 두기만 함
            download(url, NO, ^(NSString *ver) {
                gReady = ver; ulog(@"%@ 받아 둠 — 메뉴의 업데이트 설치, 또는 다음에 켤 때 설치됨", ver);
                if (gChanged) gChanged();
            });
            return;
        }
        on_main(^{                                            // 메뉴에서 확인: 물어보고 바로 설치
            [NSApp activateIgnoringOtherApps:YES];
            NSAlert *a = [NSAlert new];
            a.messageText = [NSString stringWithFormat:@"새 버전 %@ 이 있습니다", latest];
            a.informativeText = [NSString stringWithFormat:@"지금 버전은 %@ 입니다. 설치하면 앱이 잠깐 꺼졌다가 다시 켜집니다.", cur];
            [a addButtonWithTitle:@"설치"]; [a addButtonWithTitle:@"나중에"];
            if ([a runModal] != NSAlertFirstButtonReturn) { gBusy = NO; return; }
            if (gReady && cmp_ver(gReady, latest) != NSOrderedAscending) { gBusy = NO; apply_and_relaunch(gReady); return; }
            download(url, YES, ^(NSString *ver) { gReady = ver; apply_and_relaunch(ver); });
        });
    }] resume];
}

void updater_check_now(void) { check(YES); }

void updater_install_now(void) {
    NSString *ver = valid_stage();
    if (!ver) { gReady = nil; if (gChanged) gChanged(); alert(@"업데이트 못 함", @"받아 둔 파일이 없어졌거나 쓸 수 없음. 업데이트 확인을 다시 해 주세요."); return; }
    apply_and_relaunch(ver);
}

void updater_on_quit(void) {
    if (gApplying || !gReady) return;
    if (!valid_stage()) return;
    ulog(@"%@ → %@ 설치 (앱이 꺼진 뒤 바꿔 끼움)", updater_version(), gReady);
    spawn_swap(NO);
}

BOOL updater_start(BOOL (*auto_on)(void), void (^changed)(void)) {
    gAutoOn = auto_on; gChanged = changed;
    // 켤 때: 받아 둔 새 버전이 있으면 바로 바꿔 끼우고 다시 켬. 쓸 수 없는 건 지움
    if ([NSFileManager.defaultManager fileExistsAtPath:stage_path()]) {
        NSString *ver = valid_stage();
        if (ver) { apply_and_relaunch(ver); return gApplying; }
        [NSFileManager.defaultManager removeItemAtPath:stage_path() error:nil];
    }
    void (^tick)(void) = ^{ if (gAutoOn && gAutoOn()) check(NO); };
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kFirstDelay * NSEC_PER_SEC)), dispatch_get_main_queue(), tick);
    [NSTimer scheduledTimerWithTimeInterval:kInterval repeats:YES block:^(NSTimer *t) { tick(); }];
    return NO;
}
