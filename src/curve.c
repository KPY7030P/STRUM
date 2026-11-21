#include "curve.h"
#include <math.h>

void strum_layout(const strum_stroke *st, int n, double beats_per_ms, double limit, double off[], float vel[])
{
    double p = pow(2.0, st->shape / 100.0);
    for (int k = 0; k < n; ++k) {
        double x = n > 1 ? (double)k / (n - 1) : 0.0;
        double o = st->time_ms * beats_per_ms * pow(x, p);
        off[k] = o < limit ? o : limit;
        double v = floor(st->start + (st->end - st->start) * x + 0.5);
        if (v < 0) v = 0;
        if (v > 127) v = 127;
        vel[k] = (float)v;
    }
}

void strum_mute_layout(double start, int n, double beats_per_ms, double limit, double off[], float vel[])
{
    double v = floor(start + 0.5);
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    for (int k = 0; k < n; ++k) {
        double o = k * STRUM_MUTE_SPREAD_MS * beats_per_ms;
        off[k] = o < limit ? o : limit;
        vel[k] = (float)v;
    }
}
