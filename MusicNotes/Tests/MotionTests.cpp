#include "../../Shared/MNVisualMotion.h"
#include "../../Shared/MNRingGeometry.h"
#include <cstdio>
#include "../../Shared/MNDJMotion.h"
#include <algorithm>
static int failures=0;
#define CHECK(x, label) do { if (!(x)) { ++failures; fprintf(stderr,"FAIL: %s\n",label); } else printf("PASS: %s\n",label); } while(0)
int main() {
    float frame[64]; std::fill(frame,frame+64,0.6f);
    MNVisualMotion steady={}; unsigned triggers=0;
    for (unsigned i=0;i<600;++i) {
        MNVisualMotionUpdate(&steady,frame,0.275,true,1,i+1,1./60,1.9,1.8);
        triggers+=steady.fired;
    }
    CHECK(triggers==0 && steady.pulse<0.001,"steady spectra never generate decorative beats");
    double rest=steady.bands[5];
    for(unsigned i=0;i<16;++i) frame[i]=0.64f;
    MNVisualMotionUpdate(&steady,frame,0.295,true,1,601,1./60,1.9,1.8);
    CHECK(steady.pulse>0.6 && steady.fired,"small measured bass/RMS accents trigger a visible impact");
    CHECK(steady.bands[5]-rest>0.25,"small genuine band changes get substantial visual contrast");
    CHECK(steady.bands[5]>steady.bands[45]*1.7,"independent frequency bands do not bounce in unison");
    double radiusDelta=MNRingRadius(300,0,steady.bands[5],steady.pulse,steady.energy)-
                       MNRingRadius(300,0,rest,0,steady.energy);
    CHECK(radiusDelta>20,"measured accent produces more than twenty pixels of radial travel at 300px");
    auto countBeats=[](unsigned period) {
        MNVisualMotion state={}; float input[64];unsigned count=0;
        for(unsigned i=0;i<600;++i) {
            bool hit=i>60 && i%period<3;
            std::fill(input,input+64,hit?0.65f:0.4f);
            MNVisualMotionUpdate(&state,input,hit?0.32:0.15,true,3,i+1,1./60,1.9,1.8);
            count+=state.fired;
        }
        return count;
    };
    unsigned slow=countBeats(60),fast=countBeats(30);
    CHECK(slow>=8 && slow<=9 && fast>=17 && fast<=18,"actual slow/fast accents produce distinct effect counts");
    for(unsigned i=0;i<240;++i) MNVisualMotionUpdate(&steady,frame,0.295,true,1,601,1./60,1.9,1.8);
    CHECK(steady.pulse<0.001 && !steady.fired,"holding the same PCM generation cannot retrigger effects");
    for(unsigned i=0;i<180;++i) MNVisualMotionUpdate(&steady,nullptr,0,false,0,0,1./60,1.9,1.8);
    double maxBand=*std::max_element(steady.bands,steady.bands+64);
    CHECK(maxBand<0.001 && steady.energy<0.001 && steady.pulse<0.001,"missing audio decays all geometry and envelopes to rest");
    bool bounded=true;
    for(unsigned i=0;i<=1920;++i) for(int j=0;j<2;++j) {
        double r=MNRingRadius(300,i/1920.,j,j,j);
        bounded &= r>=0 && r+300*.024<150;
    }
    CHECK(bounded,"maximum spikes plus halo stay inside overlay bounds");
    MNDJMotion dj={};float spectrum[64]={};
    spectrum[2]=1;spectrum[3]=1;spectrum[4]=.97;
    MNDJUpdate(&dj,spectrum,true,10,1./60,1.9,1);
    CHECK(dj.levels[2]>240 && dj.levels[3]<19 && dj.echo>.7,"bass peak rises above its neighbors and illuminates the echo");
    double height=MNDJWaveRadius(dj.levels,2)-302;
    CHECK(height>85 && fabs(MNDJWaveRadius(dj.levels,37)+height-302)<1e-6,"an outward reference fold has an equal inward partner");
    CHECK(MNDJWaveRadius(dj.levels,1)<255 && MNDJWaveRadius(dj.levels,3)<255 && MNDJHeight(dj.levels,5)==3.6,"a live peak pulls both shoulders and leaves distant squares at rest");
    MNDJMotion fastDecay=dj,slowDecay=dj;
    for(int i=0;i<12;++i)MNDJUpdate(&fastDecay,nullptr,false,0,1./60,1.9,0);
    for(int i=0;i<6;++i)MNDJUpdate(&slowDecay,nullptr,false,0,1./30,1.9,0);
    CHECK(fabs(fastDecay.levels[2]-slowDecay.levels[2])<1e-6 && fastDecay.levels[2]<35 && fastDecay.echo==0,"refresh rate does not change how quickly needles retract");
    std::fill(spectrum,spectrum+64,0.f);spectrum[63]=.95;
    MNDJUpdate(&dj,spectrum,true,11,1./60,1.9,1);
    CHECK(dj.levels[0]>80 && dj.levels[2]==0 && dj.echo==0,"source change clears old bass and responds to the highest FFT band");
    bool safe=true;
    for(int i=0;i<64;i++){
        std::fill(spectrum,spectrum+64,0.f);spectrum[i]=1;
        MNDJUpdate(&dj,spectrum,true,100+i,1./30,3,1);
        int active=0;
        for(double v:dj.levels){active+=v>=19;safe&=MNDJInner(v)>0 && MNDJOuter(v)<.49*MNDJRadius/MN_RIBBON_RADIUS;}
        safe&=active==1;
    }
    CHECK(safe,"each of the 64 isolated input bands drives exactly one bounded pair of needles");
    std::fill(spectrum,spectrum+64,1.f);MNDJUpdate(&dj,spectrum,true,200,1./60,1.9,1);
    CHECK(std::count_if(dj.levels,dj.levels+35,[](double v){return v>=19;})==1,"a saturated plateau cannot create a solid wheel of spokes");
    MNVisualMotion soft={},strong={};std::fill(frame,frame+64,0.6f);
    MNVisualMotionUpdate(&soft,frame,0.275,true,1,1,1./60,0.8,0.7);
    MNVisualMotionUpdate(&strong,frame,0.275,true,1,1,1./60,1.9,1.8);
    std::fill(frame,frame+64,0.63f);
    MNVisualMotionUpdate(&soft,frame,0.29,true,1,2,1./60,0.8,0.7);
    MNVisualMotionUpdate(&strong,frame,0.29,true,1,2,1./60,1.9,1.8);
    CHECK(strong.bands[5]>soft.bands[5]+0.1 && strong.pulse>soft.pulse,"soft and extreme presets have measurably different strength");
    return failures?1:0;
}
