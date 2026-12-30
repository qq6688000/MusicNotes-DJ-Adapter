#ifndef MN_VISUAL_MOTION_H
#define MN_VISUAL_MOTION_H
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define MN_MOTION_BANDS 64
#define MN_MOTION_WAVES 4
typedef struct { double age, strength, seed; } MNBeatWave;
typedef struct {
    double mean[64], previous[64], accent[64], bands[64];
    double bassMean, rmsMean, pulse, energy, sampleAge, beatAge, idleAge, frameInterval;
    uint64_t instance, sequence;
    bool primed, fired;
    unsigned waveIndex;
    MNBeatWave waves[MN_MOTION_WAVES];
} MNVisualMotion;
static inline double MNMotionClamp(double value, double low, double high) {
    return isfinite(value) ? fmin(fmax(value, low), high) : low;
}
// Decorative envelopes only start from a NEW measured audio frame. Holding a
// constant spectrum, stale packets and missing audio cannot generate beats.
static inline void MNVisualMotionUpdate(MNVisualMotion *s, const float *input,
    double rms, bool active, uint64_t instance, uint64_t sequence,
    double dt, double intensity, double impact) {
    if (!isfinite(dt) || dt <= 0) return;
    dt = fmin(dt, 0.1);
    intensity = MNMotionClamp(intensity, 0.5, 3);
    impact = MNMotionClamp(impact, 0.5, 3);
    rms = active ? MNMotionClamp(rms, 0, 1) : 0;
    s->fired = false;
    s->sampleAge += dt; s->beatAge += dt;
    s->pulse *= exp(-dt / 0.135);
    for (unsigned w = 0; w < MN_MOTION_WAVES; ++w) s->waves[w].age += dt;
    bool fresh = active && input && (!s->primed || s->instance != instance || s->sequence != sequence);
    bool first = !s->primed || s->instance != instance;
    if (fresh) {
        if(first)s->frameInterval=1.0/60.0;
        else s->frameInterval+=(fmin(s->sampleAge,0.4)-s->frameInterval)*0.2;
        double bass = 0, flux = 0, strongest = 0;
        unsigned strongestIndex = 0;
        for (unsigned i = 0; i < 64; ++i) {
            double v = MNMotionClamp(input[i], 0, 1);
            if (first) s->mean[i] = s->previous[i] = v;
            double relative = (v - s->mean[i]) / (0.10 + s->mean[i]);
            double rise = fmax(0, v - s->previous[i] - 0.002);
            double accent = fmax(0, relative) * 1.8 * intensity + rise * 5.5 * intensity;
            s->accent[i] = fmax(s->accent[i], MNMotionClamp(accent, 0, 1));
            if (accent > strongest) { strongest = accent; strongestIndex = i; }
            if (i < 16) { bass += v / 16; flux += rise / 16; }
            double blend = 1 - exp(-fmin(s->sampleAge, 0.5) / 1.1);
            s->mean[i] += (v - s->mean[i]) * blend;
            s->previous[i] = v;
        }
        if (first) { s->bassMean = bass; s->rmsMean = rms; }
        double onset = fmax(0, bass - s->bassMean) / (0.06 + s->bassMean) * 2.8 +
                       fmax(0, rms - s->rmsMean) / (0.025 + s->rmsMean) * 2.3 + flux * 7.0;
        double hit = pow(MNMotionClamp(onset * impact, 0, 1), 0.8);
        if (!first && hit > 0.32 && s->beatAge > 0.14 && hit > s->pulse + 0.055) {
            MNBeatWave *wave = &s->waves[s->waveIndex++ % MN_MOTION_WAVES];
            wave->age = 0; wave->strength = hit; wave->seed = strongestIndex / 63.0;
            s->fired = true; s->beatAge = 0;
        }
        s->pulse = fmax(s->pulse, hit);
        double blend = 1 - exp(-fmin(s->sampleAge, 0.5) / 0.65);
        s->bassMean += (bass - s->bassMean) * blend;
        s->rmsMean += (rms - s->rmsMean) * blend;
        s->instance = instance; s->sequence = sequence; s->primed = true; s->sampleAge = 0;
    }
    s->idleAge = active ? 0 : s->idleAge + dt;
    if (s->idleAge > 0.5) s->primed = false;
    double targetEnergy = active ? sqrt(MNMotionClamp(rms * 2.4 + 0.12, 0, 1)) : 0;
    s->energy += (targetEnergy - s->energy) * (1 - exp(-dt / (active ? 0.025 : 0.09)));
    for (unsigned i = 0; i < 64; ++i) {
        s->accent[i] *= exp(-dt / MNMotionClamp(s->frameInterval*0.7,0.105,0.18));
        double v = active && input ? MNMotionClamp(input[i], 0, 1) : 0;
        double relative = (v - s->mean[i]) / (0.10 + s->mean[i]);
        double base = pow(v, 1.8) * 0.43 * sqrt(intensity);
        base *= MNMotionClamp(1 + relative * 1.6, 0.2, 1.6);
        double target = active ? MNMotionClamp(base + s->accent[i] * 0.95, 0, 1) : 0;
        double tau=target>s->bands[i]?MNMotionClamp(s->frameInterval*0.22,0.012,0.055):MNMotionClamp(s->frameInterval*0.6,0.075,0.16);
        s->bands[i] += (target - s->bands[i]) * (1 - exp(-dt / tau));
    }
}
#endif
