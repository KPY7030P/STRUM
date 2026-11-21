#include "curve.h"
#include <math.h>

/* (e^{a·x} − 1) / (e^{a} − 1), a = 7.9·c, c = v/100·scale; зеркало при c < 0; линейно при c ≈ 0
 * (docs/PLUGIN_SPEC.md §3, калибровка по замерам Max). */
double strum_curve(double x, double v, double scale)
{
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    double a = 7.9 * (v / 100.0) * scale;
    if (fabs(a) < 1e-6) return x;
    if (a < 0) return 1.0 - strum_curve(1.0 - x, -v, scale);
    return (exp(a * x) - 1.0) / (exp(a) - 1.0);
}

void strum_layout(const strum_params *p, int n, int dir, double off[], float vel[])
{
    const double *v = p->v;
    double tcurve = dir == STRUM_DOWN ? v[STRUM_P_CURVE_DN - 1]     : v[STRUM_P_CURVE_UP - 1];
    double vs     = dir == STRUM_DOWN ? v[STRUM_P_VEL_DN_START - 1] : v[STRUM_P_VEL_UP_START - 1];
    double ve     = dir == STRUM_DOWN ? v[STRUM_P_VEL_DN_END - 1]   : v[STRUM_P_VEL_UP_END - 1];
    double vcurve = dir == STRUM_DOWN ? v[STRUM_P_VCURVE_DN - 1]    : v[STRUM_P_VCURVE_UP - 1];
    for (int k = 0; k < n; ++k) {
        off[k] = strum_curve((double)k / n, tcurve, 0.85);                    /* время: k/N */
        double x = n > 1 ? (double)k / (n - 1) : 0.0;                          /* велосити: k/(N−1) */
        double val = vs + (ve - vs) * strum_curve(x, vcurve, 1.0);
        val = floor(val + 0.5);
        if (val < 0) val = 0;
        if (val > 127) val = 127;
        vel[k] = (float)val;
    }
}
