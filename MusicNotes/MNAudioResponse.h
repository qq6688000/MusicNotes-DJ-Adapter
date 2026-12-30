#ifndef MN_AUDIO_RESPONSE_H
#define MN_AUDIO_RESPONSE_H

#include <math.h>
#include <stdbool.h>

typedef struct {
    double bassAverage;
    double rmsAverage;
    double pulse;
} MNAudioPulseState;

static inline void MNAudioUpdatePulse(MNAudioPulseState *state, double bass,
                                      double rms, bool active, double dt) {
    if (!isfinite(dt) || dt <= 0) return;
    dt = fmin(dt, 0.1);
    bass = active && isfinite(bass) ? fmin(fmax(bass, 0), 1) : 0;
    rms = active && isfinite(rms) ? fmin(fmax(rms, 0), 1) : 0;
    double onset = active ? fmax(0, bass - state->bassAverage) * 3.5 +
                            fmax(0, rms - state->rmsAverage) * 2.0 : 0;
    state->pulse = fmax(fmin(onset, 1), state->pulse * exp(-dt / 0.12));
    double mix = 1.0 - exp(-dt / 0.32);
    state->bassAverage += (bass - state->bassAverage) * mix;
    state->rmsAverage += (rms - state->rmsAverage) * mix;
}

#endif
