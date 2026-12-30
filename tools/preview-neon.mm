// Silent test-spectrum preview; no music or audio is generated.
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#include "../Shared/MNReferenceRing.h"
#include <cstdio>
#include <algorithm>
int main(int argc,char **argv) { @autoreleasepool {
    if(argc!=3 && argc!=4) return 2;
    const unsigned side=512, count=90;const double fps=30;
    NSURL *url=[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
    CGImageDestinationRef output=CGImageDestinationCreateWithURL((__bridge CFURLRef)url,CFSTR("com.compuserve.gif"),count,nullptr);
    if(!output)return 3;
    NSDictionary *loop=@{(__bridge NSString *)kCGImagePropertyGIFDictionary:@{(__bridge NSString *)kCGImagePropertyGIFLoopCount:@0}};
    CGImageDestinationSetProperties(output,(__bridge CFDictionaryRef)loop);
    NSDictionary *delay=@{(__bridge NSString *)kCGImagePropertyGIFDictionary:@{(__bridge NSString *)kCGImagePropertyGIFDelayTime:@(1/fps),(__bridge NSString *)kCGImagePropertyGIFUnclampedDelayTime:@(1/fps)}};
    MNVisualMotion motion={};MNDJMotion dj={};float spectrum[64]={};double hue=0;
    for(unsigned f=0;f<count;++f) {
        // This is a visual test fixture, deliberately updated at only 5 Hz to
        // exercise the incoming packet cadence observed in the user's image.
        unsigned generation=f/6+1;double sampleT=(generation-1)/5.;
        bool hit=(generation%3)==2;
        for(unsigned i=0;i<64;++i) {
            double peak=exp(-pow(((double)i-(14+18*sin(sampleT*2.7)))/7,2));
            double bass=exp(-(double)i/15.0);
            spectrum[i]=0.23+0.25*peak+(hit?0.23:0.02)*bass+0.07*(0.5+0.5*cos(i*0.55+sampleT*4));
            if(!isfinite(spectrum[i]))return 4;
        }
        MNVisualMotionUpdate(&motion,spectrum,hit?0.31:0.22,true,1,generation,1/fps,1.9,1.8);
        MNDJUpdate(&dj,spectrum,true,1,1/fps,1.9,motion.pulse);
        hue+=1/fps*(argc==4?1./17.8:(0.09+motion.pulse*0.16));
        CGColorSpaceRef color=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx=CGBitmapContextCreate(nullptr,side,side,8,side*4,color,kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(color);
        CGContextSetRGBFillColor(ctx,0.008,0.013,0.032,1);CGContextFillRect(ctx,CGRectMake(0,0,side,side));
        if(argc==4){CGContextTranslateCTM(ctx,0,side);CGContextScaleCTM(ctx,1,-1);}
        if(argc==4) MNDrawReferenceRing(ctx,side,side,&dj,motion.energy,motion.pulse,hue,1.4,0,true);
        else MNDrawNeonRing(ctx,side,side,motion.bands,motion.energy,motion.pulse,hue,1.4,0,true,motion.waves);
        CGImageRef image=CGBitmapContextCreateImage(ctx);
        CGImageDestinationAddImage(output,image,(__bridge CFDictionaryRef)delay);
        if(f==43) {
            NSURL *pngURL=[NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[2]]];
            CGImageDestinationRef png=CGImageDestinationCreateWithURL((__bridge CFURLRef)pngURL,CFSTR("public.png"),1,nullptr);
            CGImageDestinationAddImage(png,image,nullptr);CGImageDestinationFinalize(png);CFRelease(png);
        }
        CGImageRelease(image);CGContextRelease(ctx);
    }
    bool success=CGImageDestinationFinalize(output);CFRelease(output);
    printf("Silent production-renderer preview: %s\n",success?"PASS":"FAIL");return success?0:1;
} }
