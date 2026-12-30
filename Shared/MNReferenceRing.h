#ifndef MN_REFERENCE_RING_H
#define MN_REFERENCE_RING_H
#include "MNNeonRenderer.h"
#include "MNDJMotion.h"
#include "MNDJPalette.h"

static inline CGPoint MNDJPoint(CGPoint u,double r){return CGPointMake(u.x*r,u.y*r);}
static inline MNNeonRGB MNDJColor(int frame,double t,int layer,int i) {
    const uint8_t *a=MNDJColors[frame][layer][i];
    const uint8_t *b=MNDJColors[(frame+1)%MNDJPaletteCount][layer][i];
    return (MNNeonRGB){(a[0]+t*(b[0]-a[0]))/255.,(a[1]+t*(b[1]-a[1]))/255.,(a[2]+t*(b[2]-a[2]))/255.};
}
static inline void MNDJFill(CGContextRef ctx,const CGPoint *p,int n,MNNeonRGB c,double alpha) {
    CGContextSetRGBFillColor(ctx,c.r,c.g,c.b,alpha);
    CGContextAddLines(ctx,p,n);CGContextClosePath(ctx);CGContextFillPath(ctx);
}
static inline void MNDJStroke(CGContextRef ctx,const CGPoint *p,int n,MNNeonRGB c,double width,double alpha) {
    CGContextSetRGBStrokeColor(ctx,c.r,c.g,c.b,fmin(1,alpha));
    CGContextSetLineWidth(ctx,width);CGContextAddLines(ctx,p,n);CGContextStrokePath(ctx);
}
static inline void MNDJRay(CGContextRef ctx,CGPoint u,double v,bool warm,double alpha,double light) {
    MNNeonRGB tip=warm?(MNNeonRGB){.51,.067,.925}:(MNNeonRGB){.337,.98,1};
    MNNeonRGB mid=warm?(MNNeonRGB){.792,.012,.957}:(MNNeonRGB){.22,.129,.976};
    double w=6+fmin(v*.025,8),r=MNDJRadius;
    double inner=MNDJInner(v),outer=MNDJOuter(v);
    CGPoint ends[]={MNDJPoint(u,inner),MNDJPoint(u,outer)};
    MNDJStroke(ctx,ends,2,tip,w+21,.095*light*alpha);
    MNDJStroke(ctx,ends,2,tip,w+9,.24*light*alpha);
    MNDJStroke(ctx,ends,2,tip,w,alpha);
    // Preserve the contrasting ends when the overlay limits the outer length.
    CGPoint core[]={MNDJPoint(u,r-.52*(r-inner)),MNDJPoint(u,r+.52*(outer-r))};
    MNDJStroke(ctx,core,2,mid,w*2+13,.26*light*alpha);
    MNDJStroke(ctx,core,2,mid,w*2,alpha);
}

// Native port of DJ/visualizer.js spectrum(). The drawing surface remains
// transparent: no full-screen flash, background, titles or recorded movement.
static inline void MNDrawReferenceRing(CGContextRef ctx,double width,double height,
    const MNDJMotion *dj,double energy,double pulse,double hue,double glow,int theme,bool flowing) {
    enum { n=MNDJPoints };
    double scale=fmin(width,height)*MN_RIBBON_RADIUS/MNDJRadius;
    if(scale<=0||energy<=0)return;
    double alpha=MNMotionClamp(energy*1.32,0,1),light=MNMotionClamp(glow,.3,2)/1.4;
    double phase=(hue-floor(hue))*MNDJPaletteCount;
    int frame=(int)phase%MNDJPaletteCount;
    static CGPoint unit[n],base[n+1]; // Main-thread renderer, invariant geometry.
    if(!base[0].y){
        for(int i=0;i<n;++i) {
            double a=i*2*M_PI/n;unit[i]=CGPointMake(sin(a),-cos(a));
            base[i]=MNDJPoint(unit[i],MNDJRadius);
        }
        base[n]=base[0];
    }
    CGPoint wave[n+1];double heights[n+1];bool warm[n];
    MNNeonRGB colors[n],rim[n];
    CGContextSaveGState(ctx);CGContextTranslateCTM(ctx,width*.5,height*.5);
    CGContextScaleCTM(ctx,scale,scale);CGContextSetLineJoin(ctx,kCGLineJoinRound);
    CGContextSetLineCap(ctx,kCGLineCapRound);
    for(int i=0;i<n;++i) {
        heights[i]=MNDJHeight(dj->levels,i);
        wave[i]=MNDJPoint(unit[i],MNDJWaveRadius(dj->levels,i));
        colors[i]=flowing?MNDJColor(frame,phase-floor(phase),0,i):MNNeonPalette(theme,false,0,(double)i/n,1,pulse);
        MNNeonRGB c=colors[i];
        warm[i]=c.r>c.g+24./255 || (c.r>165./255 && c.r+c.g>410./255);
        bool hot=heights[i]>7?warm[i]:!(i>36 && i<52);
        rim[i]=hot?(MNNeonRGB){.91,0,.77}:(MNNeonRGB){.255,.04,1};
        MNNeonRGB marker=flowing?MNDJColor(frame,phase-floor(phase),1,i):c;
        CGPoint u=unit[i],p=MNDJPoint(u,MNDJRadius-11.5);
        double x=u.x*6.5,y=u.y*6.5;
        CGPoint square[]={CGPointMake(p.x+x-y,p.y+y+x),CGPointMake(p.x-x-y,p.y-y+x),
                          CGPointMake(p.x-x+y,p.y-y-x),CGPointMake(p.x+x+y,p.y+y-x)};
        MNDJFill(ctx,square,4,marker,alpha);
    }
    wave[n]=wave[0];heights[n]=heights[0];
    if(dj->echo>.18){
        CGContextSaveGState(ctx);CGContextScaleCTM(ctx,.748,.748);
        for(int i=0;i<n;i+=5)MNDJStroke(ctx,wave+i,6,colors[i+2],3.2,alpha*dj->echo*.52);
        CGContextRestoreGState(ctx);
    }
    // Group neighboring segments for soft light, keep the sharp face per vertex.
    for(int i=0;i<n;i+=5) {
        MNDJStroke(ctx,wave+i,6,rim[i+2],38,.075*alpha*light);
        MNDJStroke(ctx,wave+i,6,rim[i+2],22,.18*alpha*light);
        MNDJStroke(ctx,wave+i,6,rim[i+2],13,.36*alpha*light);
    }
    for(int i=0,j;i<n;i=j) {
        for(j=i+1;j<n && rim[j].r==rim[i].r;++j){}
        MNDJStroke(ctx,wave+i,j-i+1,rim[i],8,alpha);
    }
    CGContextSetLineCap(ctx,kCGLineCapButt);
    for(int i=0;i<n;++i){
        double v=dj->levels[i%MNDJBins];
        if(v>=19)MNDJRay(ctx,unit[i],v,warm[i],alpha,light);
    }
    for(int i=0;i<n;++i) {
        if(fmax(heights[i],heights[i+1])>7) {
            CGPoint face[]={wave[i],wave[i+1],base[i+1],base[i]};
            MNDJFill(ctx,face,4,colors[i],alpha);
        }
        if(heights[i]>7){
            CGPoint apex=MNDJPoint(unit[i],MNDJRadius+(i%2?-.74:.74)*heights[i]);
            CGPoint fold[]={base[(i+n-1)%n],apex,base[i+1]};
            MNDJFill(ctx,fold,3,colors[i],alpha);
        }
    }
    // On the quiet rim the bright 3.1-unit trace covers the 3.2-unit seam.
    // Only raised faces need a separate dark contour beneath the thin line.
    for(int i=0,j;i<n;i=j) {
        j=i+1;
        if(fmax(heights[i],heights[j])<8)continue;
        while(j<n && fmax(heights[j],heights[j+1])>=8)++j;
        MNDJStroke(ctx,wave+i,j-i+1,(MNNeonRGB){.082,.004,.263},3.2,alpha*.9);
    }
    for(int i=0;i<n;++i) {
        bool quiet=fmax(heights[i],heights[i+1])<8;
        MNDJStroke(ctx,wave+i,2,colors[i],quiet?3.1:.65,alpha);
    }
    for(int i=0;i<n;i+=5)MNDJStroke(ctx,base+i,6,colors[i+2],1.1,alpha);
    CGContextRestoreGState(ctx);
}
#endif
