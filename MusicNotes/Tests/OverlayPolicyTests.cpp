#include "../../Shared/MNOverlayPolicy.h"
#include "../../Shared/MNOverlayGeometry.h"
#include <initializer_list>
#include <cstdio>
static int failures=0;
#define CHECK(c,label) do{if(c)printf("PASS: %s%c",label,10);else{fprintf(stderr,"FAIL: %s%c",label,10);++failures;}}while(0)
int main(){
 MNOverlayPreferences p={true,true,true,true,1,0,false};
 auto evaluate=[&](bool locked,bool home,bool playing,bool low,double now,double energy){return MNOverlayEvaluate(p,locked,home,true,playing,low,now,energy);};
 CHECK(evaluate(false,true,true,false,100,0.7).visible,"playing on Home shows the overlay");
 CHECK(!evaluate(false,false,true,false,100,0.7).visible,"opening an app keeps the overlay hidden");
 CHECK(evaluate(false,true,true,false,100,0.7).canDrag&&!evaluate(false,true,true,false,100,0.7).editing,"direct dragging needs no settings timer");
 CHECK(!evaluate(false,false,true,false,100,0.7).canDrag&&!evaluate(true,false,true,false,100,0.7).canDrag,"hidden overlay and lock screen pass through all input");
 p.lockPosition=true;
 CHECK(!evaluate(false,true,true,false,100,0.7).canDrag,"position lock makes all content pass through");
 CHECK(evaluate(true,false,true,false,100,0.7).visible,"lock-screen visibility is independent of Home");
 p.showLock=false;CHECK(!evaluate(true,true,true,false,100,0.7).visible,"disabled lock-screen display stays hidden");p.showLock=true;
 p.editUntil=160;auto edit=evaluate(false,true,false,false,100,0);
 CHECK(edit.editing&&edit.visible&&edit.canDrag&&!edit.paused,"explicit edit can adjust locked content while music is paused");
 CHECK(!evaluate(false,true,true,false,160,1).canDrag,"timed edit restores a user position lock");
 p.lockPosition=false;
 CHECK(evaluate(false,true,true,false,1800,1).canDrag,"timer expiry keeps normal free dragging available");
 CHECK(!evaluate(true,false,true,false,100,0.7).editing,"lock screen cannot accept edit gestures");
 auto expired=evaluate(false,true,false,false,160,0);
 CHECK(!expired.editing&&!expired.visible&&expired.paused,"edit deadline restores touch-through and pauses hidden rendering");
 p.enabled=false;CHECK(!evaluate(false,true,true,false,100,1).visible&&!evaluate(false,true,true,false,100,1).editing,"disabled means no display or edit input");p.enabled=true;
 CHECK(evaluate(false,true,true,true,100,1).fps==30,"low-power mode caps rendering to 30 fps");
 p.quality=0;CHECK(evaluate(false,true,true,false,100,1).fps==30,"power-saving quality caps rendering to 30 fps");p.quality=1;
 CHECK(evaluate(false,true,true,false,100,1).fps==60,"balanced quality caps rendering to 60 fps");
 p.editUntil=0;p.hidePaused=false;
 CHECK(evaluate(false,true,false,false,100,0).paused,"settled paused display stops frame callbacks even when visible");
 CHECK(!evaluate(false,true,false,false,100,0.1).paused,"pause transition can finish its decay before stopping");
 double bands[64]={};
 for(double w:{110.,242.,374.}) {
    double h=MNNoteHeight(w),ay=MNAnchorY(2,h);
    double top=MNPlaceAxis(-100,844,h,ay,0),saved=top/844;
    CHECK(top==18 && top==MNPlaceAxis(450,844,h,ay,-1) && top==MNPlaceAxis(saved*844,844,h,ay,0),"drag and preset restore at the same top position below 5 percent");
    CHECK(MNPlaceAxis(top+2,844,h,ay,0)==top+2,"reverse drag immediately leaves the top edge");
    CHECK(MNHitContent(2,w,h,10,18,bands,0,0,false)&&!MNHitContent(2,w,h,10,h-1,bands,0,0,false),"resting notes are draggable without grabbing the empty envelope");
    CHECK(MNNoteTop(1,1)+1.2*MNNoteSize(w,1,1)<=h,"a full beat fits the bottom of the note strip");
 }
 for(int style:{0,6}) {
    CHECK(!MNHitContent(style,300,300,150,150,bands,1,1,false)&&!MNHitContent(style,300,300,1,1,bands,1,1,false),"ring center and corners pass through");
    CHECK(MNHitContent(style,300,300,150,60,bands,1,1,false)&&MNHitContent(style,300,300,150,150,bands,1,1,true),"rim accepts normal drag, edit expands to whole frame");
 }
 bands[2]=240;
 double angle=2*2*M_PI/70;
 CHECK(!MNHitContent(6,300,300,12,150,bands,1,1,false),"an empty angle outside the rim cannot start a drag");
 CHECK(MNHitContent(6,300,300,150+138*sin(angle),150-138*cos(angle),bands,1,1,false),"exposed needle accepts drags outside the resting annulus");
 CHECK(!MNHitContent(6,300,300,150,150,bands,1,1,false),"even a strong bass hit leaves the center free");
 return failures?1:0;
}
