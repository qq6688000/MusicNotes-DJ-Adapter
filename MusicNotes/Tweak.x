// MusicNotes 2.3.6: player PCM hooks plus system-mix fallback.
// Fix MSH2 request sequence, subscription grace, and CFSocket data callbacks.
// All seven styles follow actual frequency bands; unavailable audio fades out.
// No periodic or per-title simulated beat is used.
// Runtime hook resolution preserves the existing jailbreak loading behavior.

#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <UIKit/UIKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <MediaPlayer/MediaPlayer.h>
#import <dlfcn.h>
#import <objc/runtime.h>
#import <sys/utsname.h>
#import <sys/socket.h>
#import <netinet/in.h>
#import <arpa/inet.h>
#import <CoreFoundation/CFSocket.h>
#import <time.h>
#import <math.h>
#import <SpringBoard/SBLockScreenManager.h>

#define MN_DOMAIN CFSTR("com.ziggy.musicnotes")
#define MN_RELOAD_NOTIF CFSTR("com.ziggy.musicnotes/ReloadPrefs")
#define MN_TMP_LOG @"/tmp/musicnotes.log"
#define MN_BANDS 64

// SBHomeScreenViewController is not in the vendor headers; declare
// the minimal interface we hook. It exists in SpringBoard at runtime.
@interface SBHomeScreenViewController : UIViewController
@end

// ---------------------------------------------------------------- prefs

static BOOL MNBoolPref(CFStringRef key, BOOL def) {
    CFPropertyListRef v = CFPreferencesCopyAppValue(key, MN_DOMAIN);
    if (!v) return def;
    BOOL r = def;
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) r = CFBooleanGetValue((CFBooleanRef)v);
    else if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        int n = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberIntType, &n)) r = (n != 0);
    }
    CFRelease(v);
    return r;
}

static double MNNumPref(CFStringRef key, double def) {
    CFPropertyListRef v = CFPreferencesCopyAppValue(key, MN_DOMAIN);
    if (!v) return def;
    double r = def;
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        double d = 0;
        if (CFNumberGetValue((CFNumberRef)v, kCFNumberDoubleType, &d)) r = d;
    } else if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        r = CFBooleanGetValue((CFBooleanRef)v) ? 1.0 : 0.0;
    } else if (CFGetTypeID(v) == CFStringGetTypeID()) {
        // 1.1.1 defensive: a legacy string value (e.g. written by
        // the old PSListCell pickers) must never strand the style.
        r = [(__bridge NSString *)v doubleValue];
    }
    CFRelease(v);
    return r;
}

static void MNSetNumPref(CFStringRef key, double value) {
    CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
    CFPreferencesSetAppValue(key, n, MN_DOMAIN);
    CFRelease(n);
    CFPreferencesAppSynchronize(MN_DOMAIN);
}

// 1.0.2 one-time migration, run once per process from
// installOverlay: users upgrading from 1.0.1 already have
// style=0 / size=1.0 persisted, so the new defaults (linear wave
// dots, 0.6) would never apply to them without this. It runs once
// (defaultsVersion), so later user changes are kept.
static void MNApplyV102DefaultsOnce(void) {
    static BOOL done = NO;
    if (done) return;
    done = YES;
    double v = MNNumPref(CFSTR("defaultsVersion"), 0);
    if (v < 2) {
        MNSetNumPref(CFSTR("style"), 3);
        MNSetNumPref(CFSTR("size"), 0.6);
        MNSetNumPref(CFSTR("defaultsVersion"), 2);
    }
}

// 1.1.0 one-time migration: hide when no song is playing (the user
// asked for it), and flowing colors on. Same once-only pattern.
static void MNApplyV110DefaultsOnce(void) {
    static BOOL done = NO;
    if (done) return;
    done = YES;
    double v = MNNumPref(CFSTR("defaultsVersion"), 0);
    if (v < 3) {
        MNSetNumPref(CFSTR("hideWhenPaused"), 1);
        MNSetNumPref(CFSTR("colorMode"), 0);
        MNSetNumPref(CFSTR("defaultsVersion"), 3);
    }
}

// 1.1.1 one-time migration: the default style is now the circular
// spectrum ring (style 0, matching the reference videos), and the
// flowing-colors switch gets its own boolean key `flowing` (the old
// colorMode 0 = flowing is kept as the fallback). Same once-only
// pattern: later user changes are kept.
static void MNApplyV111DefaultsOnce(void) {
    static BOOL done = NO;
    if (done) return;
    done = YES;
    double v = MNNumPref(CFSTR("defaultsVersion"), 0);
    if (v < 4) {
        MNSetNumPref(CFSTR("style"), 0);
        MNSetNumPref(CFSTR("flowing"), 1);
        MNSetNumPref(CFSTR("colorMode"), 0);
        MNSetNumPref(CFSTR("defaultsVersion"), 4);
    }
}

// ---------------------------------------------------------------- jbroot / log

static NSString *MNJbrootPath(void) {
    Dl_info info;
    if (dladdr((void *)MNJbrootPath, &info) && info.dli_fname) {
        NSString *path = [NSString stringWithUTF8String:info.dli_fname];
        NSRange r = [path rangeOfString:@"/Library/"];
        if (r.location != NSNotFound) return [path substringToIndex:r.location];
    }
    const char *env = getenv("JBROOT");
    if (env && env[0]) return [NSString stringWithUTF8String:env];
    if ([[NSFileManager defaultManager] fileExistsAtPath:@"/var/jb"]) return @"/var/jb";
    return nil;
}

static NSString *MNTimestamp(void) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    return [NSString stringWithUTF8String:ts];
}

static void MNAppendToFile(NSString *line, NSString *path) {
    if (!line || !path) return;
    @try {
        NSString *dir = [path stringByDeletingLastPathComponent];
        [[NSFileManager defaultManager] createDirectoryAtPath:dir
                                  withIntermediateDirectories:YES
                                                   attributes:nil
                                                        error:nil];
        NSFileHandle *fh = [NSFileHandle fileHandleForWritingAtPath:path];
        if (!fh) {
            [line writeToFile:path atomically:NO encoding:NSUTF8StringEncoding error:nil];
            return;
        }
        [fh seekToEndOfFile];
        [fh writeData:[line dataUsingEncoding:NSUTF8StringEncoding]];
        [fh closeFile];
    } @catch (NSException *e) {
    }
}

// Current connection/playback state, also exposed in Settings.
static const char *gMNAudioSource = "waiting-audio";

static BOOL gMNEnabled = YES, gMNShowHome = YES, gMNShowLock = YES, gMNHidePaused = YES;
static BOOL gMNLogEnabled = YES, gMNDiagnosticsForce = NO;
static double gMNDiagnosticsUntil = 0;
static dispatch_queue_t MNIOQueue(void) {
    static dispatch_queue_t queue; static dispatch_once_t once;
    dispatch_once(&once, ^{ queue = dispatch_queue_create("com.ziggy.musicnotes.io", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0)); });
    return queue;
}
static void MNWriteLog(NSString *event) {
    if (!gMNEnabled || !gMNLogEnabled) return;
    NSString *source = [NSString stringWithUTF8String:gMNAudioSource];
    dispatch_async(MNIOQueue(), ^{
        @autoreleasepool {
            static NSString *device, *ios; static dispatch_once_t once;
            dispatch_once(&once, ^{ struct utsname u; uname(&u); device = [NSString stringWithUTF8String:u.machine]; ios = [[NSProcessInfo processInfo] operatingSystemVersionString]; });
            NSString *line = [NSString stringWithFormat:@"[%@] MusicNotes %@ device=%@ ios=%@ audio=%@\n", MNTimestamp(),event,device,ios,source];
            NSString *jb=MNJbrootPath();
            if(jb)MNAppendToFile(line,[jb stringByAppendingString:@"/var/log/musicnotes.log"]);
            MNAppendToFile(line,MN_TMP_LOG);
        }
    });
}
static void MNRecordLoad(void) {
    NSString *ts=MNTimestamp(), *bundle=[[NSBundle mainBundle] bundleIdentifier]?:@"unknown";
    dispatch_async(MNIOQueue(), ^{
        CFPreferencesSetAppValue(CFSTR("lastLoad"),(__bridge CFStringRef)ts,MN_DOMAIN);
        CFPreferencesSetAppValue(CFSTR("lastLoadBundle"),(__bridge CFStringRef)bundle,MN_DOMAIN);
        CFPreferencesAppSynchronize(MN_DOMAIN);
    });
}

// UDP client runs on the main run loop, alongside tick:.
#include "MNAudioClient.h"
#include "MNAudioResponse.h"
#include "MNAppAudioClient.h"
#include "../Shared/MNRingGeometry.h"
#include "../Shared/MNVisualMotion.h"
#include "../Shared/MNNeonRenderer.h"
#include "../Shared/MNReferenceRing.h"
#include "../Shared/MNOverlayPolicy.h"
#include "../Shared/MNOverlayGeometry.h"

// Publish at low cadence normally; a visible diagnostics page leases faster
// snapshots without doing disk work in the display callback.
static void MNUpdateAudioSource(BOOL playing) {
    BOOL app = MNAppHasFreshAudio();
    BOOL system = MNMSH2HasFreshFrame();
    const char *source = app ? "real-app-pcm" :
        system ? ((gMSH2Status & MSHFFeatureStatusSilence) ? "silence" : "real-msh2") :
        MNAppHasRecentStatus() ? ((gMNAppStatus & MN_APP_STATUS_HOOKS_READY) ?
            "app-waiting-pcm" : "app-hook-unavailable") : !playing ? "paused" : "waiting-audio";
    static char lastProcess[64];
    static double lastPublished = 0, lastLogged = 0;
    static uint64_t lastPackets = 0, lastFrames = 0, lastInstance = 0;
    BOOL changed = strcmp(source, gMNAudioSource) != 0 || strcmp(lastProcess, gMNAppProcess) != 0;
    double now = MNMSH2Now();
    double cadence = now < gMNDiagnosticsUntil ? 1.0 : 10.0;
    if (!changed && !gMNDiagnosticsForce && now - lastPublished < cadence) return;
    gMNDiagnosticsForce = NO;
    double interval = lastPublished ? fmax(now - lastPublished, 0.001) : 1;
    const MNAppFrame *frame = &gMNAppStatusFrame;
    double packetRate = gMNAppReceived >= lastPackets ? (gMNAppReceived - lastPackets) / interval : 0;
    double pcmRate = frame->instance == lastInstance && frame->pcmFrames >= lastFrames ? (frame->pcmFrames - lastFrames) / interval : 0;
    lastPackets = gMNAppReceived; lastFrames = frame->pcmFrames; lastInstance = frame->instance; lastPublished = now;
    gMNAudioSource = source;
    snprintf(lastProcess, sizeof(lastProcess), "%s", gMNAppProcess);
    float low = 0, mid = 0, high = 0;
    const float *spectrum = app ? gMNAppFrame.spectrum : system ? gMSH2Spectrum : NULL;
    if (spectrum) {
        for (int i = 0; i < 16; ++i) low += spectrum[i] / 16;
        for (int i = 16; i < 40; ++i) mid += spectrum[i] / 24;
        for (int i = 40; i < 64; ++i) high += spectrum[i] / 24;
    }
    NSDictionary *diagnostics = @{
        @"version": @"2.3.6", @"updated": @([[NSDate date] timeIntervalSince1970]),
        @"source": [NSString stringWithUTF8String:source],
        @"process": [NSString stringWithUTF8String:gMNAppProcess], @"pid": @(frame->pid),
        @"packets": @(gMNAppReceived), @"audioPackets": @(gMNAppAudioReceived),
        @"packetRate": @(packetRate), @"pcmRate": @(pcmRate),
        @"packetAge": @(gMNAppLastStatus ? now - gMNAppLastStatus : -1),
        @"audioAge": @(gMNAppLastAudio ? now - gMNAppLastAudio : -1),
        @"callbacks": @(frame->callbacks), @"pcmFrames": @(frame->pcmFrames),
        @"pcmSequence": @(frame->pcmSequence), @"dropped": @(frame->dropped),
        @"sampleRate": @(app ? frame->sampleRate : system ? gMSH2SampleRate : frame->sampleRate), @"method": @(frame->method),
        @"hookMask": @(frame->hookMask), @"formatMisses": @(frame->formatMisses),
        @"units": @(frame->units), @"contexts": @(frame->contexts),
        @"queues": @(frame->queues), @"converters": @(frame->converters),
        @"rms": @(app ? gMNAppFrame.rms : system ? gMSH2RMS : 0),
        @"low": @(low), @"mid": @(mid), @"high": @(high), @"delta": @(app ? gMNAppDelta : system ? gMSH2Delta : 0),
        @"systemSequence": @(gMSH2FrameSequence), @"listening": @(gMNAppSocket != NULL)
    };
    dispatch_async(MNIOQueue(), ^{
        CFPreferencesSetAppValue(CFSTR("audioSource"),(__bridge CFStringRef)diagnostics[@"source"],MN_DOMAIN);
        CFPreferencesSetAppValue(CFSTR("audioProcess"),(__bridge CFStringRef)diagnostics[@"process"],MN_DOMAIN);
        CFPreferencesSetAppValue(CFSTR("liveDiagnostics"),(__bridge CFDictionaryRef)diagnostics,MN_DOMAIN);
        CFPreferencesAppSynchronize(MN_DOMAIN);
    });
    if (changed || (now < gMNDiagnosticsUntil && now - lastLogged > 10)) {
        lastLogged=now;
        MNWriteLog([NSString stringWithFormat:@"live-audio %@",diagnostics]);
    }
}

// ---------------------------------------------------------------- colors

// theme: 0 rainbow, 1 neon pink/blue, 2 fire, 3 ocean
static UIColor *MNColorForTheme(int theme, double hue, double amp) {
    double s = 0.95, b = 0.80 + 0.20 * amp;
    if (b > 1.0) b = 1.0;
    switch (theme) {
        case 1: { // neon: pink <-> cyan
            double h = (hue < 0.5) ? 0.88 : 0.52;
            return [UIColor colorWithHue:h saturation:0.95 brightness:b alpha:1.0];
        }
        case 2: { // fire: red -> orange -> yellow
            double h = 0.0 + hue * 0.13;
            return [UIColor colorWithHue:h saturation:0.95 brightness:b alpha:1.0];
        }
        case 3: { // ocean: blue -> green -> teal
            double h = 0.52 + hue * 0.12;
            return [UIColor colorWithHue:h saturation:0.85 brightness:b alpha:1.0];
        }
        default: // rainbow: hue follows position around the ring / bar
            return [UIColor colorWithHue:hue saturation:s brightness:b alpha:1.0];
    }
}

// ---------------------------------------------------------------- visualizer view

@interface MNVisualizerView : UIView {
@public
    double bands[MN_BANDS];
    MNDJMotion dj;
    MNBeatWave beatWaves[MN_MOTION_WAVES];
    double peaks[MN_BANDS]; // 2.2.0: per-band peak-hold for the bottom bars' caps
}
@property (nonatomic, assign) BOOL editingLayout;
@property (nonatomic, assign) BOOL canDrag;
@property (nonatomic, assign) int style;   // 0 ring, 1 bars, 2 notes, 3 linear dots, 4 wave, 5 starburst, 6 folded ring, 7 custom video
@property (nonatomic, assign) int theme;   // 0 rainbow, 1 neon, 2 fire, 3 ocean
@property (nonatomic, assign) BOOL flowing; // colorMode 0: hue flows over time
@property (nonatomic, assign) double flowHue; // 0..1, advances continuously
@property (nonatomic, assign) double rotation; // radians, starburst slow spin
@property (nonatomic, assign) double artworkHue; // -1 = none, else dominant artwork hue
@property (nonatomic, assign) double energy; // 0..1, smoothed global level
@property (nonatomic, assign) double glowStrength;
@property (nonatomic, assign) double kick; // 1.1.1: 0..1 beat envelope, sharp attack, fast decay

- (UIColor *)colorAt:(double)pos amp:(double)amp;
@end

@implementation MNVisualizerView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.backgroundColor = [UIColor clearColor];
        self.opaque = NO;
        self.style = 3;
        self.theme = 0;
        self.flowing = YES;
        self.flowHue = 0;
        self.rotation = 0;
        self.artworkHue = -1;
        self.energy = 0.2;
        self.glowStrength = 1.4;
        self.kick = 0;
        for (int i = 0; i < MN_BANDS; i++) bands[i] = 0;
        for (int i = 0; i < MN_BANDS; i++) peaks[i] = 0;
    }
    return self;
}

// 1.1.0: one color entry point for every style.
//   flowing (colorMode 0, default): hue = flowHue + position, so
//   the whole visualizer cycles through neon colors over time.
//   fixed theme: the selected theme, tinted 35% toward the current
//   song's album artwork dominant hue when one is known
//   (artworkHue >= 0); otherwise the theme as-is.
- (UIColor *)colorAt:(double)pos amp:(double)amp {
    if (self.flowing) {
        double h = self.flowHue + pos + amp * 0.045 + self.kick * 0.025;
        h = h - floor(h);
        double b = 0.80 + 0.20 * amp;
        if (b > 1.0) b = 1.0;
        return [UIColor colorWithHue:h saturation:0.95 brightness:b alpha:1.0];
    }
    UIColor *c = MNColorForTheme(self.theme, pos, amp);
    if (self.artworkHue >= 0.0) {
        CGFloat hh = 0, ss = 0, bb = 0, aa = 0;
        if ([c getHue:&hh saturation:&ss brightness:&bb alpha:&aa]) {
            double nh = hh + (self.artworkHue - hh) * 0.35;
            nh = nh - floor(nh);
            return [UIColor colorWithHue:nh saturation:ss brightness:bb alpha:aa];
        }
    }
    return c;
}

- (void)drawRect:(CGRect)rect {
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    if (!ctx) return;
    CGContextClearRect(ctx, rect);
    CGFloat w = CGRectGetWidth(rect);
    CGFloat h = CGRectGetHeight(rect);
    CGFloat cx = w / 2.0, cy = h / 2.0;
    double energy = self.energy;
    if (energy < 0.02) energy = 0.02;
    // 1.1.1: kick pulse 0.35..1 — every style's amplitude is
    // scaled by this, so the picture PULSES on the beat instead
    // of sliding smoothly forever.
    double kp = 0.35 + 0.65 * self.kick;

    if (self.style != 0 && self.style != 6 && energy > 0.01) {
        UIColor *glow = [[self colorAt:0.5 amp:1] colorWithAlphaComponent:0.65];
        CGContextSetShadowWithColor(ctx, CGSizeZero, 5.5 * self.glowStrength, glow.CGColor);
    }
    if (self.style == 7) {
        // Custom video style: a 16:9 neon waveform card with a moving
        // spectrum ribbon, beat flash, and bottom equalizer. It stays
        // touch-light and uses the same captured PCM bands as every style.
        CGFloat pad = 8.0, top = pad, cardW = w - pad * 2, cardH = h - pad * 2;
        UIBezierPath *card = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(pad, top, cardW, cardH) cornerRadius:14.0];
        UIColor *edge = [self colorAt:0.5 amp:1.0];
        CGContextSetFillColorWithColor(ctx, [[edge colorWithAlphaComponent:0.10 + self.kick * 0.12] CGColor]);
        [card fill];
        CGContextSetStrokeColorWithColor(ctx, [[edge colorWithAlphaComponent:0.55] CGColor]);
        CGContextSetLineWidth(ctx, 1.5 + self.kick * 1.4);
        [card stroke];
        int points = 48;
        CGFloat baseline = top + cardH * 0.52, ampH = cardH * 0.27;
        for (int pass = 0; pass < 2; ++pass) {
            CGContextSetLineWidth(ctx, pass ? 2.2 : 9.0);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextBeginPath(ctx);
            for (int i = 0; i <= points; ++i) {
                double f = (double)i / points;
                int bi = MIN(MN_BANDS - 1, (i * MN_BANDS) / points);
                double a = bands[bi] * energy * (0.45 + 0.55 * kp);
                double y = baseline - a * ampH;
                CGPoint p = CGPointMake(pad + f * cardW, y);
                if (!i) CGContextMoveToPoint(ctx, p.x, p.y); else CGContextAddLineToPoint(ctx, p.x, p.y);
            }
            UIColor *wave = [edge colorWithAlphaComponent:pass ? 0.98 : 0.20];
            CGContextSetStrokeColorWithColor(ctx, wave.CGColor); CGContextStrokePath(ctx);
        }
        int bars = 32; CGFloat bw = (cardW - 16) / bars;
        for (int i = 0; i < bars; ++i) {
            double a = bands[(i * MN_BANDS) / bars];
            CGFloat bh = 3 + a * cardH * 0.18 * (0.45 + 0.55 * kp);
            CGFloat x = pad + 8 + i * bw;
            UIColor *c = [self colorAt:(double)i / bars amp:a];
            CGContextSetFillColorWithColor(ctx, c.CGColor);
            CGContextFillRect(ctx, CGRectMake(x, top + cardH - 8 - bh, MAX(2.0, bw - 2), bh));
        }
    } else if (self.style == 6) {
        MNDrawReferenceRing(ctx,w,h,&dj,self.energy,self.kick,self.flowHue,
                            self.glowStrength,self.theme,self.flowing);
    } else if (self.style == 0) {
        MNDrawNeonRing(ctx, w, h, bands, energy, self.kick, self.flowHue,
                       self.glowStrength, self.theme, self.flowing, beatWaves);
    } else if (self.style == 1) {
        // (b) Bottom bars, like reference video 1: a wide low strip
        // of thin vertical bars along the bottom, rainbow across
        // the row, heights rising and falling with the beat — the
        // whole row jumps together on the kick, each bar with its
        // own height.
        int n = 48;
        CGFloat gap = 2.0;
        CGFloat bw = (w - gap * (n + 1)) / n;
        if (bw < 2.0) bw = 2.0;
        for (int i = 0; i < n; i++) {
            double amp = bands[(i * MN_BANDS) / n];
            CGFloat bh = 3.0 + amp * (h - 6.0) * energy * (0.4 + 0.6 * self.kick);
            CGFloat x = gap + i * (bw + gap);
            UIColor *c = [self colorAt:(double)i / n amp:amp];
            CGContextSetFillColorWithColor(ctx, c.CGColor);
            UIBezierPath *p = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(x, h - bh, bw, bh)
                                                         cornerRadius:2.0];
            [p fill];
            // 2.2.0: peak-hold cap — the bright tip that stays at
            // the bar's recent max and falls slowly (the classic
            // spectrum-analyzer look from reference video 1).
            int bi = (i * MN_BANDS) / n;
            if (amp > peaks[bi]) peaks[bi] = amp;
            else peaks[bi] *= 0.96;
            CGFloat peakH = 3.0 + peaks[bi] * (h - 6.0) * energy * (0.4 + 0.6 * self.kick);
            if (peakH > bh + 2.0) {
                UIColor *pc = [self colorAt:(double)i / n amp:peaks[bi]];
                CGContextSetFillColorWithColor(ctx, pc.CGColor);
                UIBezierPath *cap = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(x, h - peakH - 2.0, bw, 3.0)
                                                                cornerRadius:1.5];
                [cap fill];
            }
        }
    } else if (self.style == 2) {
        // (c) Bouncing notes: TTPod-style notes that bounce and
        // scale with the beat. 8 notes, each driven by a band.
        static NSString *glyphs[2] = { @"\u266A", @"\u266B" };
        int n = MNNoteCount;
        for (int i = 0; i < n; i++) {
            double amp = bands[i * 6];
            CGFloat size = MNNoteSize(w,amp,energy*kp);
            CGFloat y = MNNoteTop(amp,energy*kp);
            CGFloat x = (i+0.5)*w/n;
            UIColor *c = [self colorAt:(double)i / n amp:amp];
            UIFont *font = [UIFont systemFontOfSize:size];
            NSDictionary *attrs = @{ NSFontAttributeName: font,
                                     NSForegroundColorAttributeName: c };
            x -= [glyphs[i % 2] sizeWithAttributes:attrs].width/2;
            [glyphs[i % 2] drawAtPoint:CGPointMake(x, y) withAttributes:attrs];
        }
    } else if (self.style == 3) {
        // (d) Linear wave dots (直线波点, 1.0.2 default): a straight
        // horizontal row of dots whose heights and sizes rise and
        // fall with the beat, over a faint baseline.
        int n = 24;
        CGFloat margin = 10.0;
        CGFloat step = (w - margin * 2) / (n - 1);
        CGFloat maxRise = h * 0.40;
        UIColor *base = [self colorAt:0.5 amp:0.25];
        CGContextSetStrokeColorWithColor(ctx, base.CGColor);
        CGContextSetLineWidth(ctx, 1.5);
        CGContextMoveToPoint(ctx, margin, cy);
        CGContextAddLineToPoint(ctx, w - margin, cy);
        CGContextStrokePath(ctx);
        for (int i = 0; i < n; i++) {
            double amp = bands[(i * MN_BANDS) / n];
            double bob = amp;
            CGFloat rise = amp * maxRise * energy * kp * (0.4 + 0.6 * bob);
            CGFloat r = 2.0 + amp * 7.0 * energy;
            CGFloat x = margin + i * step;
            CGFloat y = cy - rise;
            UIColor *c = [self colorAt:(double)i / n amp:amp];
            CGContextSetFillColorWithColor(ctx, c.CGColor);
            CGContextFillEllipseInRect(ctx, CGRectMake(x - r, y - r, r * 2, r * 2));
        }
    } else if (self.style == 4) {
        // (e) Wave line 波浪线 (1.1.0): a flowing sine-wave line
        // whose amplitude pulses with the beat. Drawn twice — a
        // wide faint pass for glow, then a thin bright core — plus
        // dots riding the wave every few samples.
        int points = 64;
        CGFloat maxAmp = h * 0.36;
        for (int pass = 0; pass < 2; pass++) {
            CGFloat lw = (pass == 0) ? 8.0 : 2.5;
            double alpha = (pass == 0) ? 0.18 : 1.0;
            CGContextSetLineWidth(ctx, lw);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineJoin(ctx, kCGLineJoinRound);
            CGContextBeginPath(ctx);
            for (int i = 0; i <= points; i++) {
                double frac = (double)i / points;
                double bandAmp = bands[MIN(MN_BANDS - 1, (i * MN_BANDS) / points)];
                double y = cy - bandAmp * maxAmp * energy * kp;
                if (i == 0) CGContextMoveToPoint(ctx, frac * w, y);
                else CGContextAddLineToPoint(ctx, frac * w, y);
            }
            UIColor *c = [self colorAt:0.5 amp:0.7];
            CGContextSetStrokeColorWithColor(ctx, [c colorWithAlphaComponent:alpha].CGColor);
            CGContextStrokePath(ctx);
        }
        for (int i = 0; i <= points; i += 8) {
            double frac = (double)i / points;
            double bandAmp = bands[MIN(MN_BANDS - 1, (i * MN_BANDS) / points)];
            double y = cy - bandAmp * maxAmp * energy * kp;
            CGFloat r = 2.5 + bandAmp * 4.0 * energy;
            UIColor *c = [self colorAt:frac amp:bandAmp];
            CGContextSetFillColorWithColor(ctx, c.CGColor);
            CGContextFillEllipseInRect(ctx, CGRectMake(frac * w - r, y - r, r * 2, r * 2));
        }
    } else {
        // (f) Starburst 放射星形 (1.1.0): bars radiate from a center
        // point like a star / asterisk, rotating slowly, lengths
        // pulsing with the beat.
        int n = 24;
        CGFloat baseR = MIN(w, h) * 0.12;
        CGFloat maxLen = MIN(w, h) * 0.34;
        for (int i = 0; i < n; i++) {
            double a = self.rotation + (2.0 * M_PI * i) / n;
            double amp = bands[(i * 2) % MN_BANDS];
            CGFloat len = 4.0 + amp * maxLen * energy * kp;
            CGFloat x0 = cx + cos(a) * baseR, y0 = cy + sin(a) * baseR;
            CGFloat x1 = cx + cos(a) * (baseR + len), y1 = cy + sin(a) * (baseR + len);
            UIColor *c = [self colorAt:(double)i / n amp:amp];
            CGContextSetStrokeColorWithColor(ctx, c.CGColor);
            CGContextSetLineWidth(ctx, 3.0);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextMoveToPoint(ctx, x0, y0);
            CGContextAddLineToPoint(ctx, x1, y1);
            CGContextStrokePath(ctx);
        }
        UIColor *dot = [self colorAt:0.5 amp:0.8];
        CGContextSetFillColorWithColor(ctx, dot.CGColor);
        CGContextFillEllipseInRect(ctx, CGRectMake(cx - 5.0, cy - 5.0, 10.0, 10.0));
    }
}

@end

// Never take a touch, even in precision mode. Gestures live on Home only.
@interface MNOverlayWindow : UIWindow
@end
@implementation MNOverlayWindow
// Touch pass-through is unconditional. The visualizer must never become
// the hit-test target, including while audio is playing or during transitions.
- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event { return NO; }
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event { return nil; }
- (BOOL)shouldAffectStatusBarAppearance { return NO; }
@end

// ---------------------------------------------------------------- manager

@interface MNManager : NSObject <UIGestureRecognizerDelegate> {
@public
    double bands[MN_BANDS];
    MNVisualMotion motionState;
}
@property (nonatomic, strong) UIWindow *window;
@property (nonatomic, strong) MNVisualizerView *vizView;
@property (nonatomic, strong) CADisplayLink *link;
@property (nonatomic, strong) NSTimer *pollTimer;
@property (nonatomic, strong) NSTimer *watchdogTimer;
@property (nonatomic, assign) BOOL installed;
@property (nonatomic, assign) BOOL homeVisible;
@property (nonatomic, assign) BOOL dragging; // user is mid-drag; applyPreset must not snap back
@property (nonatomic, weak) UIView *homeView;
@property (nonatomic, strong) UIPanGestureRecognizer *homePan;
@property (nonatomic, strong) UIPinchGestureRecognizer *homePinch;
@property (nonatomic, assign) CGPoint normalizedAnchor;
@property (nonatomic, assign) BOOL lockPosition;
@property (nonatomic, assign) BOOL hooksInstalled;
@property (nonatomic, assign) BOOL watchdogLoggedOnce;
@property (nonatomic, assign) BOOL playing;
@property (nonatomic, assign) double visualSize;
@property (nonatomic, assign) double editUntil;
@property (nonatomic, assign) double lastTickTimestamp;
@property (nonatomic, assign) NSInteger renderQuality;
@property (nonatomic, strong) UILabel *editHint;
@property (nonatomic, assign) double motionIntensity;
@property (nonatomic, assign) double impactStrength;
@property (nonatomic, assign) double colorSpeed;
@property (nonatomic, assign) BOOL realAudio; // 2.0.0: a fresh MSH2 frame is driving the picture
@property (nonatomic, assign) double energy;
@property (nonatomic, assign) double kick; // 1.1.1: 0..1 beat envelope
@property (nonatomic, assign) double flowHue;    // 1.1.0: 0..1, advances continuously
@property (nonatomic, assign) double rotation;   // 1.1.0: starburst slow spin
@property (nonatomic, assign) double artworkHue; // 1.1.0: -1 = none
@property (nonatomic, strong) NSString *currentTrack;
+ (instancetype)sharedManager;
- (void)installOverlay;
- (void)attachHomeView:(UIView *)view;
- (void)updateGestures;
- (void)reloadPrefs;
- (void)tick:(CADisplayLink *)link;
- (void)poll:(NSTimer *)timer;
- (void)watchdog:(NSTimer *)timer;
- (void)logWindowState:(NSString *)event;
- (BOOL)isLocked;
- (void)handlePan:(UIPanGestureRecognizer *)pan;
- (void)handlePinch:(UIPinchGestureRecognizer *)pinch;
- (void)updateNowPlaying;
- (void)playbackStateChanged:(NSNotification *)note;
@end

// Forward declaration: hooks live below the manager implementation.
// installOverlay / watchdog retry them after launch, because
// SBHomeScreenViewController may not be loaded yet at %ctor time.
static void MNInstallHooks(void);

@implementation MNManager

+ (instancetype)sharedManager {
    static MNManager *s = nil;
    if (!s) s = [[MNManager alloc] init];
    return s;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _homeVisible = YES;
        _playing = NO;
        _energy = 0.15;
        _kick = 0;
        _flowHue = 0;
        _rotation = 0;
        _artworkHue = -1;
        for (int i = 0; i < MN_BANDS; i++) bands[i] = 0;
    }
    return self;
}

- (void)reloadPrefs {
    @try {
        if (!self.vizView) return;
        CFPreferencesAppSynchronize(MN_DOMAIN);
        gMNEnabled=MNBoolPref(CFSTR("enabled"),YES);
        gMNShowHome=MNBoolPref(CFSTR("showHome"),YES);
        gMNShowLock=MNBoolPref(CFSTR("showLock"),YES);
        gMNHidePaused=MNBoolPref(CFSTR("hideWhenPaused"),YES);
        gMNLogEnabled=MNBoolPref(CFSTR("diagLog"),YES);
        self.lockPosition=MNBoolPref(CFSTR("lockPosition"),NO);
        if (!self.dragging) {
            double x=MNNumPref(CFSTR("posX"),0.5),y=MNNumPref(CFSTR("posY"),0.75);
            self.normalizedAnchor=CGPointMake(x>=0&&x<=1?x:0.5,y>=0&&y<=1?y:0.75);
        }
        self.editUntil=MNNumPref(CFSTR("editUntil"),0);
        self.renderQuality=(NSInteger)MNMotionClamp(MNNumPref(CFSTR("renderQuality"),1),0,2);
        int style = (int)MNNumPref(CFSTR("style"), 0);
        int theme = (int)MNNumPref(CFSTR("theme"), 0);
        int colorMode = (int)MNNumPref(CFSTR("colorMode"), 0);
        // 1.1.1: the "流光霓虹" switch writes boolean key `flowing`
        // (default ON); the old colorMode is only the fallback for
        // users who never opened the new panel.
        BOOL flowing = MNBoolPref(CFSTR("flowing"), colorMode == 0);
        double size = MNNumPref(CFSTR("size"), 0.6);
        double opacity = MNNumPref(CFSTR("opacity"), 0.9);
        if (style < 0 || style > 7) style = 7;
        if (theme < 0 || theme > 3) theme = 0;
        if (size < 0.5) size = 0.5;
        if (size > 2.0) size = 2.0;
        if (opacity < 0.2) opacity = 0.2;
        if (opacity > 1.0) opacity = 1.0;
        self.visualSize=size;
        if(self.vizView.style!=style)memset(&self.vizView->dj,0,sizeof(MNDJMotion));
        self.vizView.style = style;
        self.vizView.theme = theme;
        self.vizView.flowing = flowing;
        self.motionIntensity = MNMotionClamp(MNNumPref(CFSTR("motionIntensity"), 1.9), 0.5, 3);
        self.impactStrength = MNMotionClamp(MNNumPref(CFSTR("impactStrength"), 1.8), 0.5, 3);
        self.vizView.glowStrength = MNMotionClamp(MNNumPref(CFSTR("glowStrength"), 1.4), 0.3, 2);
        self.colorSpeed = MNMotionClamp(MNNumPref(CFSTR("colorSpeed"), 1.0), 0, 2);
        self.window.alpha = opacity;
        CGFloat scale=self.renderQuality==0?1.5:self.renderQuality==1?2.0:2.5;
        self.vizView.contentScaleFactor=MIN([UIScreen mainScreen].scale,scale);
        self.link.preferredFramesPerSecond=([NSProcessInfo processInfo].lowPowerModeEnabled||self.renderQuality==0)?30:60;
        [self applyPreset:self.dragging?0:(int)MNNumPref(CFSTR("positionPreset"),0)];
        [self.vizView setNeedsDisplay];
    } @catch (NSException *e) {
    }
}

- (CGSize)contentSizeForStyle:(int)style size:(double)size {
    if (style == 0 || style == 6) return CGSizeMake(260.0 * size, 260.0 * size);
    if (style == 7) return CGSizeMake(320.0 * size, 180.0 * size);
    if (style == 1) return CGSizeMake(320.0 * size, 110.0 * size);
    if (style == 2) return CGSizeMake(220.0 * size, MNNoteHeight(220*size));
    if (style == 3) return CGSizeMake(300.0 * size, 110.0 * size);
    if (style == 4) return CGSizeMake(340.0 * size, 120.0 * size);
    return CGSizeMake(220.0 * size, 220.0 * size);
}

- (void)saveAnchor:(BOOL)resetPreset {
    CGPoint position=self.normalizedAnchor;
    // Set both values together in the process cache before async disk I/O.
    CFPreferencesSetAppValue(CFSTR("posX"),(__bridge CFNumberRef)@(position.x),MN_DOMAIN);
    CFPreferencesSetAppValue(CFSTR("posY"),(__bridge CFNumberRef)@(position.y),MN_DOMAIN);
    if(resetPreset) CFPreferencesSetAppValue(CFSTR("positionPreset"),(__bridge CFNumberRef)@0,MN_DOMAIN);
    dispatch_async(MNIOQueue(),^{ CFPreferencesAppSynchronize(MN_DOMAIN); });
}

- (void)placeContent:(CGSize)content anchor:(CGPoint)anchor preset:(int)preset {
    CGSize screen=self.window.screen.bounds.size;
    CGFloat ax=content.width/2,ay=MNAnchorY(self.vizView.style,content.height);
    if(preset==5) anchor=CGPointMake(screen.width/2,screen.height/2);
    anchor.x=MNPlaceAxis(anchor.x,screen.width,content.width,ax,preset==1?-1:preset==2?1:0);
    anchor.y=MNPlaceAxis(anchor.y,screen.height,content.height,ay,preset==3?-1:preset==4?1:0);
    self.normalizedAnchor=CGPointMake(anchor.x/screen.width,anchor.y/screen.height);
    CGRect target=CGRectMake(anchor.x-ax,anchor.y-ay,content.width,content.height);
    if(!CGRectEqualToRect(self.window.frame,target)) self.window.frame=target;
}

- (void)applyPreset:(int)preset {
    if (!self.window || !self.vizView) return;
    int style=self.vizView.style;
    CGSize content=[self contentSizeForStyle:style size:self.visualSize];
    CGSize screen=self.window.screen.bounds.size;
    CGFloat fit=MIN(1.0,MIN((screen.width-16)/content.width,(screen.height-32)/content.height));
    content.width*=fit;
    content.height=style==2?MNNoteHeight(content.width):content.height*fit;
    CGPoint anchor=CGPointMake(screen.width*self.normalizedAnchor.x,screen.height*self.normalizedAnchor.y);
    [self placeContent:content anchor:anchor preset:preset];
    if(preset) [self saveAnchor:YES];
    self.window.rootViewController.view.frame=self.window.bounds;
    self.vizView.frame=self.window.bounds;
    self.editHint.frame=CGRectMake(4,style==2?content.height-20:3,content.width-8,18);
}

- (void)logWindowState:(NSString *)event {
    @try {
        if (!self.window) {
            MNWriteLog(@"window-missing");
            return;
        }
        // 1.0.2: log the WINDOW frame in screen coordinates — that
        // is the rectangle that can block touches, so it is what
        // the touch-blocking diagnosis needs.
        CGRect wf = self.window.frame;
        NSString *msg = [NSString stringWithFormat:
            @"%@ win=%.0fx%.0f@%.0f,%.0f hidden=%d alpha=%.2f level=%.0f scene=%@ playing=%d",
            event,
            wf.size.width, wf.size.height, wf.origin.x, wf.origin.y,
            self.window.hidden, self.window.alpha,
            self.window.windowLevel,
            self.window.windowScene ? @"yes" : @"no", self.playing];
        MNWriteLog(msg);
    } @catch (NSException *e) {
    }
}

- (BOOL)isLocked {
    @try {
        // SBLockScreenManager lives in the SpringBoard executable,
        // not a linkable library: look it up at runtime instead
        // of referencing the class symbol (which fails to link).
        Class lmClass = NSClassFromString(@"SBLockScreenManager");
        if (lmClass) {
            id lm = [lmClass sharedInstance];
            if (lm) return [lm isUILocked] || [lm isLockScreenVisible];
        }
    } @catch (NSException *e) {
    }
    return NO;
}

- (void)installOverlay {
    if (self.installed) return;
    @try {
        UIApplication *app = [UIApplication sharedApplication];
        if (!app) return;
        // keyWindow / windows are deprecated-as-error in this SDK;
        // walk connectedScenes (for-in, no blocks) for a window scene.
        UIWindow *key = nil;
        UIWindowScene *scene = nil;
        for (UIScene *s in app.connectedScenes) {
            if ([s isKindOfClass:[UIWindowScene class]]) {
                scene = (UIWindowScene *)s;
                key = scene.windows.firstObject;
                break;
            }
        }
        if (!key) return;
        // 1.0.2 one-time migration to the new defaults (linear
        // wave dots, size 0.6) for users upgrading from 1.0.1,
        // the 1.1.0 migration (hide when no song, flowing on),
        // and the 1.1.1 migration (default style is now the ring).
        MNApplyV102DefaultsOnce();
        MNApplyV110DefaultsOnce();
        MNApplyV111DefaultsOnce();
        if(MNNumPref(CFSTR("defaultsVersion"),0)<5) {
            MNSetNumPref(CFSTR("style"),6);
            MNSetNumPref(CFSTR("size"),fmax(1.1,MNNumPref(CFSTR("size"),0.6)));
            MNSetNumPref(CFSTR("defaultsVersion"),5);
        }

        UIView *root = [[UIView alloc] initWithFrame:CGRectZero];
        root.backgroundColor = [UIColor clearColor];

        MNOverlayWindow *win = [[MNOverlayWindow alloc] initWithFrame:CGRectZero];
        // Above home/lock content, below alerts (UIWindowLevelAlert).
        win.windowLevel = UIWindowLevelAlert - 1;
        if (scene) win.windowScene = scene;
        UIViewController *vc = [[UIViewController alloc] init];
        vc.view = root;
        win.rootViewController = vc;
        win.userInteractionEnabled=NO;
        root.userInteractionEnabled=NO;
        win.hidden=YES;

        MNVisualizerView *viz = [[MNVisualizerView alloc] initWithFrame:CGRectZero];
        viz.style = (int)MNNumPref(CFSTR("style"), 0);
        viz.theme = (int)MNNumPref(CFSTR("theme"), 0);

        viz.userInteractionEnabled=NO;
        [root addSubview:viz];

        self.window = win;
        self.vizView = viz;

        win.alpha = MNNumPref(CFSTR("opacity"), 0.9);
        [self reloadPrefs];
        self.editHint=[[UILabel alloc] initWithFrame:CGRectZero];
        self.editHint.text=@"拖动调整 · 双指缩放";self.editHint.textAlignment=NSTextAlignmentCenter;
        self.editHint.font=[UIFont systemFontOfSize:10 weight:UIFontWeightMedium];
        self.editHint.textColor=[UIColor systemPurpleColor];self.editHint.hidden=YES;
        [viz addSubview:self.editHint];
        [self applyPreset:0];

        self.link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
        self.link.preferredFramesPerSecond=([NSProcessInfo processInfo].lowPowerModeEnabled||self.renderQuality==0)?30:60;
        [self.link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];

        self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                          target:self
                                                        selector:@selector(poll:)
                                                        userInfo:nil
                                                         repeats:YES];

        MPMusicPlayerController *mpc = [MPMusicPlayerController systemMusicPlayer];
        [mpc beginGeneratingPlaybackNotifications];
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(playbackStateChanged:)
                                                     name:MPMusicPlayerControllerPlaybackStateDidChangeNotification
                                                   object:mpc];
        [self updatePlaying];

        self.installed = YES;
        [self poll:nil];
        MNWriteLog(@"overlay-installed");
        [self logWindowState:@"overlay-installed-state"];
        NSLog(@"[MusicNotes] overlay installed");
        // Retry missing hooks without overriding Home/Lock visibility.
        if (!self.watchdogTimer) {
            self.watchdogTimer = [NSTimer scheduledTimerWithTimeInterval:2.0
                                                                  target:self
                                                                selector:@selector(watchdog:)
                                                                userInfo:nil
                                                                 repeats:YES];
        }
    } @catch (NSException *e) {
        NSLog(@"[MusicNotes] install failed: %@", e);
    }
}

- (void)updatePlaying {
    @try {
        // 1.0.1: SBMediaController is SpringBoard's own media
        // controller (it drives the lock screen Now Playing UI) and
        // reflects playback from ANY app. MPMusicPlayerController
        // systemMusicPlayer only reflects Apple Music: it read Stopped
        // while the user played music in a third-party app, and with
        // hideWhenPaused on the poll hid the overlay under a second
        // after install. Fall back to the system player only if
        // SBMediaController is unavailable.
        BOOL known = NO;
        BOOL playing = NO;
        Class mcClass = NSClassFromString(@"SBMediaController");
        if (mcClass) {
            id mc = [mcClass sharedInstance];
            if (mc && [mc respondsToSelector:@selector(isPlaying)]) {
                playing = [mc isPlaying];
                known = YES;
            }
        }
        if (!known) {
            MPMusicPlayerController *mpc = [MPMusicPlayerController systemMusicPlayer];
            playing = (mpc.playbackState == MPMusicPlaybackStatePlaying);
        }
        playing = playing || MNAppHasFreshAudio();
        if (playing != self.playing) {
            self.playing = playing;
            MNWriteLog(playing ? @"playing-yes-sbmedia" : @"playing-no-sbmedia");
        } else {
            self.playing = playing;
        }
        // 1.1.0: per-song variation — refresh the track (and the
        // artwork hue derived from it) whenever play state
        // is re-read. updateNowPlaying is a no-op when the track
        // has not changed.
        [self updateNowPlaying];
    } @catch (NSException *e) {
    }
}

// Track metadata supplies artwork colors only; motion uses captured audio.
- (void)updateNowPlaying {
    @try {
        NSString *title = nil, *artist = nil;
        id artwork = nil;
        Class mcClass = NSClassFromString(@"SBMediaController");
        if (mcClass) {
            id mc = [mcClass sharedInstance];
            if (mc && [mc respondsToSelector:@selector(nowPlayingInfo)]) {
                id info = [mc nowPlayingInfo];
                if (info && [info isKindOfClass:[NSDictionary class]]) {
                    title = info[MPMediaItemPropertyTitle];
                    artist = info[MPMediaItemPropertyArtist];
                    artwork = info[MPMediaItemPropertyArtwork];
                    if (!title) title = info[@"title"];
                    if (!artist) artist = info[@"artist"];
                    if (!artwork) artwork = info[@"artwork"];
                }
            }
        }
        if (!title) {
            MPMusicPlayerController *mpc = [MPMusicPlayerController systemMusicPlayer];
            MPMediaItem *item = mpc.nowPlayingItem;
            if (item) {
                title = [item valueForProperty:MPMediaItemPropertyTitle];
                artist = [item valueForProperty:MPMediaItemPropertyArtist];
                artwork = [item valueForProperty:MPMediaItemPropertyArtwork];
            }
        }
        if (!title || title.length == 0) return;
        NSString *track = (artist && artist.length > 0)
            ? [NSString stringWithFormat:@"%@ - %@", title, artist] : title;
        if (self.currentTrack && [self.currentTrack isEqualToString:track]) return;
        self.currentTrack = track;
        self.artworkHue = -1;
        if (artwork && [artwork respondsToSelector:@selector(imageWithSize:)]) {
            UIImage *img = [artwork imageWithSize:CGSizeMake(32, 32)];
            CGImageRef cg = img ? img.CGImage : NULL;
            if (cg) {
                unsigned char px[4] = { 0, 0, 0, 0 };
                CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
                CGContextRef c = CGBitmapContextCreate(px, 1, 1, 8, 4, cs,
                                                       kCGImageAlphaPremultipliedLast);
                if (c) {
                    CGContextDrawImage(c, CGRectMake(0, 0, 1, 1), cg);
                    CGContextRelease(c);
                }
                CGColorSpaceRelease(cs);
                if (px[0] || px[1] || px[2]) {
                    UIColor *ac = [UIColor colorWithRed:px[0] / 255.0
                                                    green:px[1] / 255.0
                                                     blue:px[2] / 255.0
                                                    alpha:1.0];
                    CGFloat hh = 0, ss = 0, bb = 0, aa = 0;
                    if ([ac getHue:&hh saturation:&ss brightness:&bb alpha:&aa]) {
                        self.artworkHue = hh;
                    }
                }
            }
        }
        NSString *shortTrack = track.length > 80 ? [track substringToIndex:80] : track;
        NSString *clean = [[shortTrack componentsSeparatedByCharactersInSet:
            [NSCharacterSet newlineCharacterSet]] componentsJoinedByString:@" "];
        MNWriteLog([NSString stringWithFormat:@"track: %@", clean]);
    } @catch (NSException *e) {
    }
}

- (void)playbackStateChanged:(NSNotification *)note {
    (void)note;
    [self updatePlaying];
}

- (void)attachHomeView:(UIView *)view {
    if(self.homeView==view && (!view || self.homePan.view==view)) return;
    for(UIGestureRecognizer *gesture in self.homeView.gestureRecognizers.copy) {
        if(gesture==self.homePan||gesture==self.homePinch) {
            gesture.enabled=NO;
            [self.homeView removeGestureRecognizer:gesture];
        }
    }
    self.homeView=view;
    if(!view) return;
    if(!self.homePan) {
        self.homePan=[[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(handlePan:)];
        self.homePinch=[[UIPinchGestureRecognizer alloc] initWithTarget:self action:@selector(handlePinch:)];
    }
    for(UIGestureRecognizer *gesture in @[self.homePan,self.homePinch]) {
        gesture.enabled=NO;
        gesture.cancelsTouchesInView=NO;
        gesture.delaysTouchesBegan=NO;
        gesture.delaysTouchesEnded=NO;
        gesture.delegate=self;
        [view addGestureRecognizer:gesture];
    }
    [self updateGestures];
}

- (void)updateGestures {
    if(!self.homeView) return;
    BOOL active=self.homeVisible&&self.vizView.canDrag&&self.window&&!self.window.hidden;
    BOOL edit=self.vizView.editingLayout;
    NSUInteger fingers=edit?1:2;
    if(self.homePan.minimumNumberOfTouches!=fingers || self.homePan.maximumNumberOfTouches!=fingers) {
        self.homePan.enabled=NO;
        self.homePan.minimumNumberOfTouches=1;
        self.homePan.maximumNumberOfTouches=fingers;
        self.homePan.minimumNumberOfTouches=fingers;
    }
    if(self.homePan.enabled!=active) self.homePan.enabled=active;
    if(self.homePinch.enabled!=(active&&edit)) self.homePinch.enabled=active&&edit;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gesture shouldReceiveTouch:(UITouch *)touch {
    if(!self.vizView.canDrag||self.window.hidden||!self.homeVisible||gesture.view!=self.homeView) return NO;
    CGPoint p=[self.homeView convertPoint:[touch locationInView:self.homeView]
                       toCoordinateSpace:self.window.screen.coordinateSpace];
    CGFloat margin=self.vizView.editingLayout?0:18;
    return CGRectContainsPoint(CGRectInset(self.window.frame,-margin,-margin),p);
}

- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gesture {
    if(!self.vizView.canDrag||!self.homeVisible||self.window.hidden||[self isLocked]) return NO;
    if(self.vizView.editingLayout) return self.editUntil>[[NSDate date] timeIntervalSince1970];
    if(gesture!=self.homePan||gesture.numberOfTouches!=2||self.lockPosition) return NO;
    CGRect frame=self.window.frame;
    CGPoint delta=[self.homePan translationInView:self.homeView];
    for(NSUInteger i=0;i<2;i++) {
        CGPoint p=[gesture locationOfTouch:i inView:self.homeView];
        p.x-=delta.x;p.y-=delta.y;
        p=[self.homeView convertPoint:p toCoordinateSpace:self.window.screen.coordinateSpace];
        if(MNHitContent(self.vizView.style,frame.size.width,frame.size.height,
            p.x-frame.origin.x,p.y-frame.origin.y,self.vizView.style==6?self.vizView->dj.levels:self.vizView->bands,
            self.vizView.energy,self.vizView.kick,false)) return YES;
    }
    return NO;
}

- (void)handlePan:(UIPanGestureRecognizer *)pan {
    UIGestureRecognizerState state=pan.state;
    if(self.vizView.canDrag && (state==UIGestureRecognizerStateBegan || state==UIGestureRecognizerStateChanged)) {
        // Measure in the stationary Home view. Consume each delta once so
        // reversing at a screen edge moves immediately, with no lift jump.
        self.dragging=YES;
        CGPoint delta=[pan translationInView:self.homeView];
        [pan setTranslation:CGPointZero inView:self.homeView];
        CGRect frame=self.window.frame;
        CGPoint anchor=CGPointMake(CGRectGetMidX(frame)+delta.x,
            CGRectGetMinY(frame)+MNAnchorY(self.vizView.style,frame.size.height)+delta.y);
        [self placeContent:frame.size anchor:anchor preset:0];
    } else if(self.dragging && (state==UIGestureRecognizerStateEnded ||
              state==UIGestureRecognizerStateCancelled || state==UIGestureRecognizerStateFailed)) {
        self.dragging=NO;
        [self saveAnchor:NO];
    }
}

// 1.1.0: pinch to resize. Scales the size pref live (0.5-2.0,
// same range as the Settings slider), re-applies the tight
// window frame on every change, and logs once on gesture end.
// The tight window shrinks/grows with the visualizer, so the
// touch-blocking area stays minimal at every size.
- (void)handlePinch:(UIPinchGestureRecognizer *)pinch {
    @try {
        if (!self.window || !self.vizView || !self.vizView.editingLayout) return;
        double size = self.visualSize;
        double ns = size * pinch.scale;
        if (ns < 0.5) ns = 0.5;
        if (ns > 2.0) ns = 2.0;
        pinch.scale = 1.0;
        if (fabs(ns - size) >= 0.01) {
            self.visualSize=ns;
            [self applyPreset:0];
            [self.vizView setNeedsDisplay];
        }
        if (pinch.state == UIGestureRecognizerStateEnded ||
            pinch.state == UIGestureRecognizerStateCancelled) {
            [self saveAnchor:NO];
            double finalSize=self.visualSize;
            dispatch_async(MNIOQueue(), ^{ MNSetNumPref(CFSTR("size"),finalSize); });
            MNWriteLog(@"size-pinch-saved");
        }
    } @catch (NSException *e) {
    }
}

// Interpolate live features with time-based smoothing. Missing audio decays
// toward rest; no clock or song-title hash can produce a false music pulse.
- (void)tick:(CADisplayLink *)link {
    @try {
        if (!self.vizView || self.window.hidden) {
            memset(&motionState, 0, sizeof(motionState));
            return;
        }
        double dt=self.lastTickTimestamp>0?link.timestamp-self.lastTickTimestamp:1.0/MAX(link.preferredFramesPerSecond,30);
        self.lastTickTimestamp=link.timestamp;
        if(dt<=0||dt>0.1)dt=1.0/60.0;
        BOOL app = MNAppHasFreshAudio();
        BOOL real = app || (self.playing && MNMSH2HasFreshFrame());
        BOOL audible = app || (real && !(gMSH2Status & MSHFFeatureStatusSilence));
        self.realAudio = real;
        const float *spectrum = app ? gMNAppFrame.spectrum : gMSH2Spectrum;
        double rms = app ? gMNAppFrame.rms : gMSH2RMS;
        uint64_t instance = app ? gMNAppFrame.instance : gMSH2ServerInstance;
        uint64_t sequence = app ? gMNAppFrame.pcmSequence : gMSH2FrameSequence;
        MNVisualMotionUpdate(&motionState, spectrum, rms, audible, instance, sequence,
                             dt, self.motionIntensity, self.impactStrength);
        for (int i = 0; i < MN_BANDS; ++i)
            self.vizView->bands[i] = bands[i] = motionState.bands[i];
        memcpy(self.vizView->beatWaves, motionState.waves, sizeof(motionState.waves));
        self.kick = motionState.pulse;
        self.energy = motionState.energy;
        BOOL isDJ = self.vizView.style==6;
        if(isDJ) MNDJUpdate(&self.vizView->dj,spectrum,audible,instance,dt,self.motionIntensity,self.kick);
        if (audible) {
            // Color drift is decoration; beat geometry comes only from PCM.
            self.flowHue = fmod(self.flowHue + dt * self.colorSpeed * (isDJ ? 1./17.8 : (0.09 + self.kick * 0.16)), 1.0);
            self.rotation += dt * (0.18 + self.kick * 0.7);
        }
        self.vizView.energy = self.energy;
        self.vizView.kick = self.kick;
        self.vizView.flowHue = self.flowHue;
        self.vizView.rotation = self.rotation;
        self.vizView.artworkHue = self.artworkHue;
        [self.vizView setNeedsDisplay];
    } @catch (NSException *e) {
    }
}

// Poll playback/visibility; preferences are cached until the Darwin reload.
- (void)poll:(NSTimer *)timer {
    (void)timer;
    @try {
        if(!self.window||!self.vizView)return;
        [self updatePlaying];
        MNAppSetListening(gMNEnabled);
        MNOverlayPreferences preferences={gMNEnabled,gMNShowHome,gMNShowLock,gMNHidePaused,(int)self.renderQuality,self.editUntil,self.lockPosition};
        MNOverlayPlan plan=MNOverlayEvaluate(preferences,[self isLocked],self.homeVisible,self.hooksInstalled,
            self.playing,[NSProcessInfo processInfo].lowPowerModeEnabled,[[NSDate date] timeIntervalSince1970],motionState.energy);
        BOOL editing=plan.editing&&plan.canDrag;
        if(self.vizView.canDrag!=plan.canDrag || self.vizView.editingLayout!=editing) {
            self.vizView.canDrag=plan.canDrag;
            self.vizView.editingLayout=editing;
            self.editHint.hidden=!editing;
            self.vizView.layer.borderWidth=editing?1:0;self.vizView.layer.cornerRadius=12;
            self.vizView.layer.borderColor=[UIColor systemPurpleColor].CGColor;
        }
        BOOL show=plan.visible;
        if(self.window.hidden==show)self.window.hidden=!show;
        [self updateGestures];
        if(!show) {
            memset(&motionState,0,sizeof(motionState));
            memset(&self.vizView->dj,0,sizeof(MNDJMotion));
            self.lastTickTimestamp=0;
        }
        BOOL pause=plan.paused;
        if(self.link.paused!=pause){self.link.paused=pause;self.lastTickTimestamp=0;}
        NSInteger fps=plan.fps;
        if(self.link.preferredFramesPerSecond!=fps)self.link.preferredFramesPerSecond=fps;
        MNMSH2SetWanted(show&&self.playing&&!MNAppHasFreshAudio());
        MNUpdateAudioSource(self.playing);
    } @catch(NSException *e) {}
}

- (void)watchdog:(NSTimer *)timer {
    (void)timer;
    if(!self.window||!self.vizView){[self installOverlay];return;}
    if(!self.hooksInstalled){MNInstallHooks();[self poll:nil];}
    if(self.window.windowLevel!=UIWindowLevelAlert-1)self.window.windowLevel=UIWindowLevelAlert-1;
}

@end

// ---------------------------------------------------------------- prefs reload callback (C, no blocks)

static void MNPrefsChanged(CFNotificationCenterRef center, void *observer,
                           CFStringRef name, const void *object,
                           CFDictionaryRef userInfo) {
    dispatch_async(dispatch_get_main_queue(), ^{
        [[MNManager sharedManager] reloadPrefs];
        [[MNManager sharedManager] poll:nil];
    });
}

static void MNDiagnosticsRequested(CFNotificationCenterRef center,void *observer,CFStringRef name,const void *object,CFDictionaryRef info) {
    dispatch_async(dispatch_get_main_queue(), ^{
        gMNDiagnosticsUntil=MNMSH2Now()+4;gMNDiagnosticsForce=YES;
        MNUpdateAudioSource([MNManager sharedManager].playing);
    });
}

// Home visibility uses Objective-C runtime replacement; it does not need a
// substrate compatibility library. Methods are materialized on this class so
// inherited UIViewController methods are never changed for other controllers.
static IMP MNOrigViewDidAppear = NULL;
static IMP MNOrigViewDidDisappear = NULL;

static void MNViewDidAppear(id self, SEL _cmd, BOOL animated) {
    if (MNOrigViewDidAppear) ((void (*)(id, SEL, BOOL))MNOrigViewDidAppear)(self, _cmd, animated);
    [[MNManager sharedManager] attachHomeView:[(UIViewController *)self view]];
    [[MNManager sharedManager] setHomeVisible:YES];
    [[MNManager sharedManager] installOverlay];
    [[MNManager sharedManager] poll:nil];
}

static void MNViewDidDisappear(id self, SEL _cmd, BOOL animated) {
    if (MNOrigViewDidDisappear) ((void (*)(id, SEL, BOOL))MNOrigViewDidDisappear)(self, _cmd, animated);
    if([MNManager sharedManager].homeView!=[(UIViewController *)self viewIfLoaded]) return;
    [[MNManager sharedManager] setHomeVisible:NO];
    [[MNManager sharedManager] attachHomeView:nil];
    [[MNManager sharedManager] poll:nil];
}

static void MNInstallHooks(void) {
    if ([[MNManager sharedManager] hooksInstalled]) return;
    @try {
        Class cls = NSClassFromString(@"SBHomeScreenViewController");
        if (!cls) {
            NSLog(@"[MusicNotes] SBHomeScreenViewController not found, hooks skipped");
            MNWriteLog(@"hooks-skipped-no-class");
            return;
        }
        SEL appear = @selector(viewDidAppear:), disappear = @selector(viewDidDisappear:);
        Method a = class_getInstanceMethod(cls, appear), d = class_getInstanceMethod(cls, disappear);
        if (!a || !d) return;
        IMP originalA = method_getImplementation(a), originalD = method_getImplementation(d);
        class_addMethod(cls, appear, originalA, method_getTypeEncoding(a));
        class_addMethod(cls, disappear, originalD, method_getTypeEncoding(d));
        MNOrigViewDidAppear = class_replaceMethod(cls, appear, (IMP)MNViewDidAppear, method_getTypeEncoding(a));
        MNOrigViewDidDisappear = class_replaceMethod(cls, disappear, (IMP)MNViewDidDisappear, method_getTypeEncoding(d));
        [[MNManager sharedManager] setHooksInstalled:YES];
        MNWriteLog(@"hooks-installed");
        NSLog(@"[MusicNotes] Home Screen hooks installed");
    } @catch (NSException *e) {
        NSLog(@"[MusicNotes] hook install failed: %@", e);
        MNWriteLog(@"hooks-skipped-exception");
    }
}

%ctor {
    @autoreleasepool {
        NSLog(@"[MusicNotes] loaded into %@", [[NSBundle mainBundle] bundleIdentifier]);
        CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(),
                                        NULL, MNPrefsChanged, MN_RELOAD_NOTIF, NULL,
                                        CFNotificationSuspensionBehaviorDeliverImmediately);
        CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(),NULL,MNDiagnosticsRequested,
            CFSTR("com.ziggy.musicnotes/DiagnosticsRequest"),NULL,CFNotificationSuspensionBehaviorDeliverImmediately);
        MNRecordLoad();
        MNWriteLog(@"loaded version=2.3.6 dual-arch");
        MNInstallHooks();
        // Fallback install attempt: if the Home Screen hook has not
        // fired yet (e.g. SpringBoard launched straight to the lock
        // screen), retry every 3 s until the overlay is installed.
        // NSTimer target/selector — no blocks.
        [NSTimer scheduledTimerWithTimeInterval:3.0
                                         target:[MNManager sharedManager]
                                       selector:@selector(installOverlay)
                                       userInfo:nil
                                        repeats:YES];
        NSLog(@"[MusicNotes] log path: %@", MNJbrootPath());
    }
}
