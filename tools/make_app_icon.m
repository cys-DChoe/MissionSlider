// 앱 아이콘(AppIcon.icns) 만들기 — 메뉴 막대 아이콘과 같은 모양을 큰 판 위에 그림
// 사용: tools/make_app_icon.sh
#import <Cocoa/Cocoa.h>
static void draw(CGFloat S) {
    NSRect bg = NSMakeRect(S*0.1, S*0.1, S*0.8, S*0.8);
    NSBezierPath *plate = [NSBezierPath bezierPathWithRoundedRect:bg xRadius:S*0.18 yRadius:S*0.18];
    NSGradient *g = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithSRGBRed:0.30 green:0.45 blue:0.98 alpha:1]
                                                  endingColor:[NSColor colorWithSRGBRed:0.47 green:0.25 blue:0.90 alpha:1]];
    [g drawInBezierPath:plate angle:-60];
    // 24x16 아이콘 좌표를 판 가운데에 크게 (flipped 좌표 → 아래로 y 증가)
    CGFloat k = S*0.026, ox = S*0.5 - 12*k - k*1.2, oy = S*0.5 + 8*k;
    NSRect (^R)(CGFloat,CGFloat,CGFloat,CGFloat) = ^NSRect(CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
        return NSMakeRect(ox + x*k, oy - (y+h)*k, w*k, h*k);
    };
    NSRect main = R(9.5, 2.5, 13, 11);
    const CGFloat shift[] = {7.0, 3.5}, alpha[] = {0.30, 0.55};
    for (int i = 0; i < 2; i++) {
        NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:NSOffsetRect(main, -shift[i]*k, 0) xRadius:2*k yRadius:2*k];
        p.lineWidth = 1.3*k; [[NSColor colorWithWhite:1 alpha:alpha[i]] setStroke]; [p stroke];
    }
    [g drawInBezierPath:[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(main, -0.7*k, -0.7*k) xRadius:2.4*k yRadius:2.4*k] angle:-60];
    [NSColor.whiteColor set];
    NSBezierPath *m = [NSBezierPath bezierPathWithRoundedRect:main xRadius:2*k yRadius:2*k]; m.lineWidth = 1.4*k; [m stroke];
    for (int i = 0; i < 3; i++) [[NSBezierPath bezierPathWithRoundedRect:R(11.6 + i*3.4, 4.4, 2.6, 1.9) xRadius:0.5*k yRadius:0.5*k] fill];
    [[NSBezierPath bezierPathWithRoundedRect:R(12.2, 7.6, 7.6, 4.0) xRadius:0.8*k yRadius:0.8*k] fill];
}
int main(int argc, char **argv) { @autoreleasepool {
    NSString *dir = [NSString stringWithUTF8String:argv[1]];
    int sizes[] = {16, 32, 64, 128, 256, 512, 1024};
    for (int i = 0; i < 7; i++) {
        int px = sizes[i];
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:px pixelsHigh:px bitsPerSample:8
            samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        draw(px);
        [NSGraphicsContext restoreGraphicsState];
        NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        [png writeToFile:[dir stringByAppendingFormat:@"/p%d.png", px] atomically:YES];
    }
}}
