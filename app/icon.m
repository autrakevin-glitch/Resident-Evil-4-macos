// icon.m <folder.iconset>: draws the icon (a leather briefcase with a brass plate and a red laser dot). All drawn here, nothing taken from the game.
#import <Cocoa/Cocoa.h>
static NSColor *c(int h, double a) { return [NSColor colorWithSRGBRed:(h >> 16 & 255) / 255. green:(h >> 8 & 255) / 255. blue:(h & 255) / 255. alpha:a]; }
static NSBezierPath *r(double x, double y, double w, double h, double q) { return [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, y, w, h) xRadius:q yRadius:q]; }
static void g(NSBezierPath *p, int a, int b, double t) { [[[NSGradient alloc] initWithStartingColor:c(a, 1) endingColor:c(b, 1)] drawInBezierPath:p angle:t]; }
static void sombra(double d, double y) { NSShadow *s = [NSShadow new]; s.shadowColor = c(0, .55); s.shadowBlurRadius = d; s.shadowOffset = NSMakeSize(0, y); [s set]; }
static void dibuja(void) {   // 1024 x 1024
    [NSGraphicsContext saveGraphicsState]; sombra(24, -10); g(r(100, 100, 824, 824, 186), 0x0d1210, 0x2f3d36, 90); [NSGraphicsContext restoreGraphicsState];
    [NSGraphicsContext saveGraphicsState]; [r(100, 100, 824, 824, 186) addClip];
    [[[NSGradient alloc] initWithStartingColor:c(0xd8b26a, .35) endingColor:c(0xd8b26a, 0)] drawFromCenter:NSMakePoint(512, 560) radius:0 toCenter:NSMakePoint(512, 560) radius:430 options:0];
    [NSGraphicsContext restoreGraphicsState];
    NSBezierPath *asa = r(392, 640, 240, 150, 62); asa.lineWidth = 44; [NSGraphicsContext saveGraphicsState]; sombra(14, -8); [c(0x4a2a19, 1) set]; [asa stroke]; [NSGraphicsContext restoreGraphicsState];
    asa.lineWidth = 14; [c(0x8a5a38, 1) set]; [asa stroke];
    [NSGraphicsContext saveGraphicsState]; sombra(34, -18); g(r(196, 270, 632, 420, 46), 0x3d2013, 0x80502f, 90); [NSGraphicsContext restoreGraphicsState];
    NSBezierPath *hilo = r(220, 294, 584, 372, 30); hilo.lineWidth = 5; const CGFloat d[2] = {18, 12}; [hilo setLineDash:d count:2 phase:0]; [c(0xd9a873, .75) set]; [hilo stroke];
    [c(0x23120a, .9) set]; NSRectFill(NSMakeRect(196, 540, 632, 9)); [c(0xb27a4d, .5) set]; NSRectFill(NSMakeRect(196, 535, 632, 4));
    for (int i = 0; i < 2; ++i) { const double x = i ? 640 : 300; [NSGraphicsContext saveGraphicsState]; sombra(8, -4); g(r(x, 502, 84, 84, 12), 0x9a7434, 0xf0d493, 90); [NSGraphicsContext restoreGraphicsState]; [c(0x3a2810, 1) set]; [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x + 33, 520, 18, 18)] fill]; }
    [NSGraphicsContext saveGraphicsState]; sombra(10, -5); g(r(330, 338, 364, 128, 14), 0xa88242, 0xf3d999, 90); [NSGraphicsContext restoreGraphicsState];
    NSBezierPath *filo = r(342, 350, 340, 104, 8); filo.lineWidth = 4; [c(0x5e441b, .8) set]; [filo stroke];
    NSMutableParagraphStyle *m = [NSMutableParagraphStyle new]; m.alignment = NSTextAlignmentCenter;
    NSDictionary *t = @{NSFontAttributeName : [NSFont fontWithName:@"Copperplate-Bold" size:78] ?: [NSFont boldSystemFontOfSize:70], NSForegroundColorAttributeName : c(0x2c1c08, 1), NSParagraphStyleAttributeName : m};
    const NSSize z = [@"H, S" sizeWithAttributes:t]; [@"H, S" drawInRect:NSMakeRect(330, 402 - z.height / 2, 364, z.height) withAttributes:t];
    NSBezierPath *l = [NSBezierPath bezierPath]; [l moveToPoint:NSMakePoint(905, 860)]; [l lineToPoint:NSMakePoint(735, 640)]; [NSGraphicsContext saveGraphicsState]; [r(100, 100, 824, 824, 186) addClip]; l.lineWidth = 7; [c(0xff2a1f, .75) set]; [l stroke]; [NSGraphicsContext restoreGraphicsState];
    [[[NSGradient alloc] initWithColors:@[ c(0xffffff, 1), c(0xff4a3a, 1), c(0xff2a1f, 0) ]] drawFromCenter:NSMakePoint(735, 640) radius:0 toCenter:NSMakePoint(735, 640) radius:46 options:0];
}
int main(int n, char **v) {
    @autoreleasepool {
        [NSFileManager.defaultManager createDirectoryAtPath:@(v[1]) withIntermediateDirectories:YES attributes:nil error:nil];
        for (int s = 16; s <= 512; s *= 2) for (int k = 1; k <= 2; ++k) {
            NSBitmapImageRep *b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:0 pixelsWide:s * k pixelsHigh:s * k bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
            NSGraphicsContext *x = [NSGraphicsContext graphicsContextWithBitmapImageRep:b]; x.imageInterpolation = NSImageInterpolationHigh; NSGraphicsContext.currentContext = x;
            CGContextScaleCTM(x.CGContext, s * k / 1024., s * k / 1024.); dibuja(); [x flushGraphics];
            [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[NSString stringWithFormat:@"%s/icon_%dx%d%s.png", v[1], s, s, k == 2 ? "@2x" : ""] atomically:YES];
        }
    }
}
