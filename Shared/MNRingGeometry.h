#ifndef MN_RING_GEOMETRY_H
#define MN_RING_GEOMETRY_H
#include <math.h>

// Mirror actual low-to-high frequency bands from each vertical pole toward
// the sides. The reference's top/bottom accents then come from real bass.
static inline double MNRingBandPosition(double fraction) {
    double half = fraction * 2.0 - floor(fraction * 2.0);
    return half <= 0.5 ? half * 2.0 : (1.0 - half) * 2.0;
}
static inline int MNRingBandIndex(double fraction) {
    return (int)lround(MNRingBandPosition(fraction) * 63.0);
}
static inline double MNNeonBand(const double *bands, double f) {
    double p = MNRingBandPosition(f) * 63;
    int i = (int)floor(p), j = i < 63 ? i + 1 : 63;
    return bands[i] + (bands[j] - bands[i]) * (p - i);
}
static inline double MNRingRadius(double size, double fraction, double band,
                                  double pulse, double energy) {
    band = fmin(fmax(band, 0), 1);
    pulse = fmin(fmax(pulse, 0), 1);
    energy = fmin(fmax(energy, 0), 1);
    double bassWeight = pow(1.0 - MNRingBandPosition(fraction), 5.0);
    return size * (0.262 + 0.015 * energy * pulse + energy * (0.151 * band + 0.040 * bassWeight * pulse));
}
#endif
