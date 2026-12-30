#ifndef MN_LIVE_SPECTRUM_H
#define MN_LIVE_SPECTRUM_H
#include <math.h>
#include <stddef.h>
// Fixed acoustic scale: no random input, automatic frame-max normalization or
// time oscillator. Values fall when the captured signal falls at any band.
static inline void MNShapeLiveSpectrum(const float *db, size_t count, float *output) {
    for (size_t i = 0; i < count; ++i) {
        float level = isfinite(db[i]) ? fminf(fmaxf((db[i] + 78.0f) / 66.0f, 0), 1) : 0;
        output[i] = powf(level, 1.65f);
    }
}
#endif
