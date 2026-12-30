#include "../../Shared/MNReferenceRing.h"
#include <algorithm>
#include <cstdio>
#include <vector>
static int failures=0;
#define CHECK(c,label) do{if(c)printf("PASS: %s%c",label,10);else{fprintf(stderr,"FAIL: %s%c",label,10);++failures;}}while(0)
static std::vector<unsigned char> Render(double glow,double energy,bool pulled,double power=.8) {
    enum{side=512};std::vector<unsigned char> bytes(side*side*4,0);
    CGColorSpaceRef color=CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx=CGBitmapContextCreate(bytes.data(),side,side,8,side*4,color,
        kCGImageAlphaPremultipliedLast|kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(color);
    MNDJMotion dj={};dj.levels[2]=pulled?power*240:0;
    MNDrawReferenceRing(ctx,side,side,&dj,energy,pulled?power:0,80./712,glow,0,true);
    CGContextRelease(ctx);return bytes;
}
static double Light(const std::vector<unsigned char>& bytes,double inner,double outer) {
    double sum=0;
    for(int y=0;y<512;++y)for(int x=0;x<512;++x){
        double r=hypot(x+0.5-256,y+0.5-256)/512;
        if(r<inner||r>outer)continue;
        size_t i=(y*512+x)*4;sum+=bytes[i]*0.2126+bytes[i+1]*0.7152+bytes[i+2]*0.0722;
    }
    return sum;
}
int main(){
    auto dim=Render(0.3,0.85,false),bright=Render(2,0.85,false);
    CHECK(Light(bright,0.319,0.337)>Light(dim,0.319,0.337)*1.6,
          "glow control increases the actual rendered halo, not just a preference value");
    CHECK(Light(bright,0.325,0.333)>10000,"light spreads beyond the thin ring edges");
    auto folded=Render(1.4,0.95,true);
    CHECK(Light(folded,0.15,0.275)>10000 && Light(folded,0.35,0.47)>10000,
          "one audio frame illuminates the inward folds and outward membrane together");
    auto peak=Render(2,1,true,1);
    // Sample along the primary needle in UIKit coordinates. A single-color
    // stroke or a glow around an empty ring cannot satisfy this test.
    auto sample=[&](double r,int c){
        int x=static_cast<int>(256+512*r*sin(4*M_PI/70));
        int y=static_cast<int>(256+512*r*cos(4*M_PI/70));
        return peak[(y*512+x)*4+c];
    };
    CHECK(sample(.10,2)>170&&sample(.10,1)<100&&sample(-.10,1)>150&&sample(-.10,2)>190,
          "purple and cyan ends enter the circle from opposite sides");
    CHECK(sample(.36,0)>210&&sample(.36,1)>70&&sample(.36,2)<75&&sample(.45,2)>180,
          "warm folded face covers the blue needle before its end emerges again");
    auto extreme=Render(2,1,true,420./240);
    bool transparent=true;
    for(int y=0;y<512;++y)for(int x=0;x<512;++x)if(hypot(x+0.5-256,y+0.5-256)>255)
        transparent &= extreme[(y*512+x)*4+3]==0;
    CHECK(transparent,"strongest folds leave the overlay border transparent without clipping");
    auto silent=Render(2,0,true);
    CHECK(std::all_of(silent.begin(),silent.end(),[](unsigned char c){return c==0;}),
          "no audio energy leaves no detached glowing artifacts");
    CHECK(folded==Render(1.4,0.95,true),"identical measured audio produces identical skin geometry and light");
    return failures?1:0;
}
