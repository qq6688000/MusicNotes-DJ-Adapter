#ifndef MN_OVERLAY_POLICY_H
#define MN_OVERLAY_POLICY_H
#include <stdbool.h>
typedef struct {
    bool enabled,showHome,showLock,hidePaused;
    int quality;
    double editUntil;
    bool lockPosition;
} MNOverlayPreferences;
typedef struct { bool editing,visible,paused,canDrag;int fps; } MNOverlayPlan;
static inline MNOverlayPlan MNOverlayEvaluate(MNOverlayPreferences p,bool locked,
    bool homeVisible,bool hooksInstalled,bool playing,bool lowPower,
    double now,double energy) {
    MNOverlayPlan plan;
    plan.editing=p.enabled&&!locked&&p.editUntil>now;
    plan.visible=p.enabled&&(locked?p.showLock:p.showHome&&(homeVisible||!hooksInstalled));
    if(plan.visible&&p.hidePaused&&!playing&&!plan.editing)plan.visible=false;
    plan.canDrag=plan.visible&&!locked&&(!p.lockPosition||plan.editing);
    plan.paused=!plan.visible||(!playing&&!plan.editing&&energy<0.001);
    plan.fps=lowPower||p.quality==0?30:60;
    return plan;
}
#endif
