#ifndef MN_OVERLAY_GEOMETRY_H
#define MN_OVERLAY_GEOMETRY_H
#include <math.h>
#include "MNRingGeometry.h"
#include <stdbool.h>
#include "MNDJMotion.h"

// Save the anchor of the notes, not the center of their bounce envelope.
// The notes need much more room below their resting position than above it.
enum { MNNoteAnchor = 18, MNNoteCount = 8 };
static inline double MNNoteMaxSize(double width) {
    return fmin(60, width / MNNoteCount * 1.18);
}
static inline double MNNoteHeight(double width) {
    return ceil(MNNoteAnchor + 8 + 1.26 * MNNoteMaxSize(width));
}
static inline double MNNoteTop(double amp,double strength) {
    return MNNoteAnchor-10 + amp*(6+(amp*26-18)*strength);
}
static inline double MNNoteSize(double width,double amp,double strength) {
    return fmin(MNNoteMaxSize(width),16+amp*44*strength);
}
static inline double MNAnchorY(int style,double height) {
    return style==2 ? MNNoteAnchor : height/2;
}
static inline double MNPlaceAxis(double desired,double screen,double extent,
                                 double anchor,int alignment) {
    if(alignment<0) return anchor;
    if(alignment>0) return screen-extent+anchor;
    return fmin(screen-extent+anchor,fmax(anchor,desired));
}
// Only new touches are filtered. Once acquired a drag stays attached to
// the finger even when the next beat moves the content away from it.
static inline bool MNHitContent(int style,double w,double h,double x,double y,
    const double *bands,double energy,double kick,bool editing) {
    if(x<0||x>=w||y<0||y>=h) return false;
    if(editing) return true;
    double strength=energy*(0.35+0.65*kick),dy=y-h/2;
    if(style==7) {
        // The custom video card accepts its visible card/wave envelope;
        // the overlay window itself remains touch-through outside edit mode.
        double pad = 8.0, cardW = w - pad * 2, cardH = h - pad * 2;
        if (x < pad || x > pad + cardW || y < pad || y > pad + cardH) return false;
        double baseline = pad + cardH * 0.52;
        double f = fmin(1.0, fmax(0.0, (x - pad) / cardW));
        int bi = (int)fmin(63.0, fmax(0.0, f * 64.0));
        double wave = bands[bi] * energy * (0.45 + 0.55 * (0.35 + 0.65 * kick));
        return fabs(y - (baseline - wave * cardH * 0.27)) <= 24.0 || y > pad + cardH * 0.72;
    }
    if(style==2) {
        int note=(int)(MNNoteCount*x/w);
        double amp=bands[note*6],top=MNNoteTop(amp,strength);
        double height=1.2*MNNoteSize(w,amp,strength);
        return fabs(y-top-height/2)<=fmax(23,height/2+7);
    }
    if(style==1) {
        int column=(int)(48*x/w);
        return h-y<=fmax(32,15+bands[column*64/48]*(h-6)*energy*(0.4+0.6*kick));
    }
    if(style==3) {
        int index=(int)round(fmin(1,fmax(0,(x-10)/(w-20)))*23);
        double amp=bands[index*64/24];
        return fabs(dy)<14||fabs(dy+amp*h*0.40*strength*(0.4+0.6*amp))<=22;
    }
    if(style==4) return fabs(dy+bands[(int)(64*x/w)]*h*0.36*strength)<=22;
    double radius=hypot(x-w/2,dy),size=fmin(w,h);
    if(style==5) return radius<=size*(0.12+0.34*strength)+14;
    if(fabs(radius-size*(style==6?0.306:0.275))<=fmax(19,size*0.065)) return true;
    if(radius<0.09*size) return false;
    double f=(atan2(dy,x-w/2)+M_PI_2)/(2*M_PI);
    f-=floor(f);
    if(style==6) {
        // In the DJ style the input is the live 35-bin envelope.
        double sector=f*MNDJPoints, scale=size*MN_RIBBON_RADIUS/MNDJRadius;
        int nearest=(int)round(sector);
        double v=bands[nearest%MNDJBins];
        if(v>=19 && fabs(sector-nearest)*2*M_PI/MNDJPoints*radius<12 &&
           radius>=scale*MNDJInner(v)-9 && radius<=scale*MNDJOuter(v)+9)return true;
        int i=(int)floor(sector);
        double a=MNDJWaveRadius(bands,i),b=MNDJWaveRadius(bands,i+1);
        double edge=scale*(a+(b-a)*(sector-i));
        return radius>=fmin(edge,scale*MNDJRadius)-9 && radius<=fmax(edge,scale*MNDJRadius)+9;
    }
    return fabs(radius-MNRingRadius(size,f,MNNeonBand(bands,f),kick,energy))<=15;
}
#endif
