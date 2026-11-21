#include "curve.h"
#include <math.h>

const strum_stroke strum_factory_stroke[2] = {
    { 45, 20, 100, 81 },    /* вниз */
    { 30,  0, 108, 96 },    /* вверх */
};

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
