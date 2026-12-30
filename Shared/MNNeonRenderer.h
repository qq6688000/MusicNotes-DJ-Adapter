#ifndef MN_NEON_RENDERER_H
#define MN_NEON_RENDERER_H
#include <CoreGraphics/CoreGraphics.h>
#include "MNRingGeometry.h"
#include "MNVisualMotion.h"

typedef struct { CGFloat r, g, b; } MNNeonRGB;
static inline MNNeonRGB MNNeonHSV(double h, double s, double v) {
    h = h - floor(h);
    double f = h * 6, x = f - floor(f), p = v * (1 - s), q = v * (1 - x * s), t = v * (1 - (1 - x) * s);
    switch ((int)floor(f) % 6) {
        case 0: return (MNNeonRGB){v,t,p}; case 1: return (MNNeonRGB){q,v,p};
        case 2: return (MNNeonRGB){p,v,t}; case 3: return (MNNeonRGB){p,q,v};
        case 4: return (MNNeonRGB){t,p,v}; default: return (MNNeonRGB){v,p,q};
    }
}
static inline MNNeonRGB MNNeonPalette(int theme, bool flowing, double hue,
                                      double pos, double amp, double pulse) {
    double h = pos + (flowing ? hue : 0), saturation = 0.94;
    if (!flowing) {
        if (theme == 1) h = 0.79 + pos * 0.66;
        else if (theme == 2) h = pos * 0.145;
        else if (theme == 3) h = 0.45 + pos * 0.23;
    }
    // Every segment retains its own saturated hue, including during bass hits.
    h += amp * 0.045 + pulse * 0.025;
    return MNNeonHSV(h, saturation, fmin(1, 0.78 + amp * 0.22));
}
static inline void MNNeonStroke(CGContextRef ctx, CGPoint a, CGPoint b,
                                MNNeonRGB c, double alpha, double width) {
    CGContextSetRGBStrokeColor(ctx, c.r, c.g, c.b, fmin(fmax(alpha, 0), 1));
    CGContextSetLineWidth(ctx, width);
    CGContextMoveToPoint(ctx, a.x, a.y); CGContextAddLineToPoint(ctx, b.x, b.y);
    CGContextStrokePath(ctx);
}
static inline CGPoint MNNeonPoint(double cx, double cy, double radius, double angle) {
    return CGPointMake(cx + cos(angle) * radius, cy + sin(angle) * radius);
}
// Batch adjacent segments by hue: preserve neon geometry while issuing about
// a hundred strokes instead of hundreds of individual segments and transforms.
static inline void MNDrawNeonRing(CGContextRef ctx, double width, double height,
    const double *bands, double energy, double pulse, double hue,
    double glow, int theme, bool flowing, const MNBeatWave *waves) {
    enum { n = 96, groups = 24, stride = n / groups };
    double size = fmin(width, height), cx = width * 0.5, cy = height * 0.5;
    glow = MNMotionClamp(glow, 0.3, 2);
    energy = MNMotionClamp(energy, 0, 1); pulse = MNMotionClamp(pulse, 0, 1);
    static CGPoint unit[n + 1];
    static bool initialized = false; // The view/preview renderer is main-thread only.
    if (!initialized) {
        for (int i = 0; i <= n; ++i) {
            double a = (double)i / n * 2 * M_PI - M_PI_2;
            unit[i] = CGPointMake(cos(a), sin(a));
        }
        initialized = true;
    }
    CGPoint contour[n+1], echo[n+1]; double amps[n+1];
    for (int i = 0; i <= n; ++i) {
        double f = (double)i / n, amp = MNNeonBand(bands, f);
        double radius = MNRingRadius(size, f, amp, pulse, energy);
        amps[i] = amp;
        contour[i] = CGPointMake(cx + unit[i].x * radius, cy + unit[i].y * radius);
        double inner = radius - size * (0.012 + 0.010 * amp);
        echo[i] = CGPointMake(cx + unit[i].x * inner, cy + unit[i].y * inner);
    }
    CGContextSaveGState(ctx);
    CGContextSetBlendMode(ctx, kCGBlendModePlusLighter);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    // Keep the newest two finite beat envelopes; bound heavy overlapping FX.
    for (unsigned recent = 0; recent < 2; ++recent) {
        const MNBeatWave *wave = NULL;
        for (unsigned w = 0; w < MN_MOTION_WAVES; ++w) {
            const MNBeatWave *candidate = &waves[w];
            if (candidate->strength <= 0 || candidate->age >= 0.56) continue;
            unsigned newer = 0;
            for (unsigned j = 0; j < MN_MOTION_WAVES; ++j)
                if (waves[j].strength > 0 && waves[j].age < candidate->age) ++newer;
            if (newer == recent) { wave = candidate; break; }
        }
        if (!wave) continue;
        double t = wave->age / 0.56, fade = (1-t)*(1-t)*wave->strength*energy;
        double radius = size * (0.275 + 0.20 * (1-(1-t)*(1-t)));
        for (int g = 0; g < 8; ++g) {
            CGPoint points[13]; int start = g * 12;
            for (int j = 0; j <= 12; ++j) points[j] = CGPointMake(cx + unit[start+j].x*radius, cy + unit[start+j].y*radius);
            MNNeonRGB c = MNNeonPalette(theme,flowing,hue+wave->seed*0.22,g/8.0,1,pulse);
            CGContextSetRGBStrokeColor(ctx,c.r,c.g,c.b,fade*0.6);
            CGContextSetLineWidth(ctx,fmax(0.7,size*0.0035));
            CGContextAddLines(ctx,points,13); CGContextStrokePath(ctx);
            CGContextBeginPath(ctx);
            for (int j = start; j < start+12; j += 6) {
                double sparkR = size*(0.31+t*(0.10+0.035*wave->strength));
                CGPoint a = CGPointMake(cx+unit[j].x*sparkR,cy+unit[j].y*sparkR);
                double tip = sparkR+size*(0.008+0.022*(1-t));
                CGContextMoveToPoint(ctx,a.x,a.y);
                CGContextAddLineToPoint(ctx,cx+unit[j].x*tip,cy+unit[j].y*tip);
            }
            CGContextSetRGBStrokeColor(ctx,c.r,c.g,c.b,fade*0.8);
            CGContextSetLineWidth(ctx,fmax(0.7,size*0.003)); CGContextStrokePath(ctx);
        }
    }
    for (int g = 0; g < groups; ++g) {
        int start = g*stride, end = start+stride;
        double f = (start+stride*0.5)/n, amp = amps[start+stride/2];
        MNNeonRGB c = MNNeonPalette(theme,flowing,hue,f,amp,pulse);
        CGContextBeginPath(ctx);
        for (int i = start; i < end; ++i) {
            CGContextMoveToPoint(ctx,cx+unit[i].x*size*0.25,cy+unit[i].y*size*0.25);
            CGContextAddLineToPoint(ctx,contour[i].x,contour[i].y);
            CGContextAddLineToPoint(ctx,contour[i+1].x,contour[i+1].y);
            CGContextAddLineToPoint(ctx,cx+unit[i+1].x*size*0.25,cy+unit[i+1].y*size*0.25);
            CGContextClosePath(ctx);
        }
        CGContextSetRGBFillColor(ctx,c.r,c.g,c.b,fmin(0.48,(0.05+0.30*amp+0.08*pulse)*energy*glow));
        CGContextFillPath(ctx);
        // Append every rotated block to one path: no per-dot save/restore CTM.
        CGContextBeginPath(ctx);
        for (int i = start; i < end; i += 2) {
            int rows = 2+(int)floor(amps[i]*4);
            double ux = unit[i].x, uy = unit[i].y;
            for (int row = 0; row < rows; ++row) {
                double r = size*(0.218+row*0.015+pulse*0.005), x = cx+ux*r, y = cy+uy*r;
                double ax=ux*size*0.004, ay=uy*size*0.004, bx=-uy*size*0.006, by=ux*size*0.006;
                CGContextMoveToPoint(ctx,x-ax-bx,y-ay-by);
                CGContextAddLineToPoint(ctx,x+ax-bx,y+ay-by);
                CGContextAddLineToPoint(ctx,x+ax+bx,y+ay+by);
                CGContextAddLineToPoint(ctx,x-ax+bx,y-ay+by); CGContextClosePath(ctx);
            }
        }
        CGContextSetRGBFillColor(ctx,c.r,c.g,c.b,fmin(1,0.48+energy*0.52)); CGContextFillPath(ctx);
        MNNeonRGB inner = MNNeonPalette(theme,flowing,hue+0.12,f,amp,pulse);
        CGContextSetRGBStrokeColor(ctx,inner.r,inner.g,inner.b,(0.18+0.42*amp)*energy);
        CGContextSetLineWidth(ctx,fmax(0.65,size*0.0022));
        CGContextAddLines(ctx,echo+start,stride+1); CGContextStrokePath(ctx);
        for (int pass = 0; pass < 3; ++pass) {
            double alpha = pass==0 ? (0.10+0.09*amp)*glow : pass==1 ? 0.98 : 0.78+pulse*0.2;
            double line = pass==0 ? size*0.034 : pass==1 ? fmax(1.1,size*0.007) : fmax(0.55,size*0.0019);
            MNNeonRGB color = pass==2 ? (MNNeonRGB){0.68+c.r*0.32,0.68+c.g*0.32,0.68+c.b*0.32} : c;
            CGContextSetRGBStrokeColor(ctx,color.r,color.g,color.b,fmin(alpha,1));
            CGContextSetLineWidth(ctx,line); CGContextAddLines(ctx,contour+start,stride+1); CGContextStrokePath(ctx);
        }
    }
    CGContextRestoreGState(ctx);
}
#endif
