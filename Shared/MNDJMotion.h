#ifndef MN_DJ_MOTION_H
#define MN_DJ_MOTION_H
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// DJ canvas units. Opposite vertices share an envelope, but fold in
// opposite directions because there are an odd number of bins per half.
enum { MNDJBins=35, MNDJPoints=2*MNDJBins, MNDJRadius=302 };
#define MN_RIBBON_RADIUS 0.313
typedef struct {
    double levels[MNDJBins], echo;
    uint64_t source;
} MNDJMotion;

static inline void MNDJUpdate(MNDJMotion *s,const float *spectrum,bool active,
    uint64_t source,double dt,double intensity,double pulse) {
    if(!isfinite(dt)||dt<=0)return;
    if(active && source!=s->source){memset(s,0,sizeof(*s));s->source=source;}
    // Both inputs are already logarithmic. Pool all 64 measured bands once,
    // before the other styles' accent boost can saturate neighboring peaks.
    double power[MNDJBins]={0},bass=0;
    if(active && spectrum) {
        for(int i=0;i<MNDJBins;++i) {
            int start=(i*64+17)/MNDJBins, end=((i+1)*64+17)/MNDJBins;
            for(int k=start;k<end;++k) if(isfinite(spectrum[k]))
                power[i]=fmin(1,fmax(power[i],spectrum[k]));
            if(i<6)bass=fmax(bass,power[i]);
        }
    }
    double release=pow(.77,dt*40);
    double gain=sqrt(fmax(.5,fmin(3,intensity))/1.9)*(.94+.36*pulse);
    s->echo=fmin(1,fmax(0,(bass-.8)*4));
    for(int i=0;i<MNDJBins;++i) {
        // A plateau from a single FFT cell should make one ray, not a fan.
        bool peak=(!i || power[i]>power[i-1]) && (i+1==MNDJBins || power[i]>=power[i+1]);
        // Gain belongs to the local maximum only. Secondary shoulders
        // must remain below the DJ renderer's 19-unit needle threshold.
        double height=pow(power[i],2.8)*(peak?206*gain:15)*(1-.56*i/MNDJBins);
        // The two lowest measured bins land on squares 1 and 2 of
        // the reference. Wrap only the final treble bin onto the pole.
        int slot=(i+1)%MNDJBins;
        s->levels[slot]=fmax(s->levels[slot]*release,fmin(420,height));
    }
}
static inline double MNDJHeight(const double *levels,int i) {
    int k=i%MNDJBins;
    double adjacent=fmax(levels[(k+MNDJBins-1)%MNDJBins],levels[(k+1)%MNDJBins]);
    return fmax(3.6,fmax(.36*levels[k],.208*adjacent));
}
static inline double MNDJWaveRadius(const double *levels,int i) {
    return MNDJRadius+(i%2?-1:1)*MNDJHeight(levels,i);
}
static inline double MNDJInner(double v){return fmax(9,MNDJRadius-v);}
static inline double MNDJOuter(double v){return fmin(462,MNDJRadius+v);}
#endif
