#include "curve.h"
#include <math.h>

double strum_rand(uint32_t *seed)
{
    uint32_t t = (*seed += 0x6D2B79F5u);
    t = (t ^ (t >> 15)) * (1u | t);
    t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
    return (double)(t ^ (t >> 14)) / 4294967296.0;
}

static double clamp_vel(double v, double lo)
{
    v = floor(v + 0.5);
    return v < lo ? lo : v > 127 ? 127 : v;
}

/* Общая часть удара и глушения: follow, разброс, предел окна. raw_off, raw_vel — без них. */
static void finish(int n, double limit, const strum_feel *f, const float in_vel[],
                   const double raw_off[], const double raw_vel[], double off[], float vel[])
{
    for (int k = 0; k < n; ++k) {
        double v = raw_vel[k];
        if (f && in_vel) v *= 1.0 - f->follow + f->follow * in_vel[k];
        v = clamp_vel(v, 0);
        double o = raw_off[k] < limit ? raw_off[k] : limit;
        if (f && f->seed) {
            double rt = strum_rand(f->seed) * 2 - 1, rv = strum_rand(f->seed) * 2 - 1;
            o += rt * f->hum / 100.0 * limit;
            if (o < 0) o = 0;
            if (o > limit) o = limit;
            if (v > 0) v = clamp_vel(v + rv * f->hum_vel, 1);
        }
        off[k] = o;
        vel[k] = (float)v;
    }
}

void strum_layout_x(const strum_stroke *st, int n, const double x[], double window,
                    const strum_feel *feel, const float in_vel[], double off[], float vel[])
{
    double p = pow(2.0, st->shape / 100.0), ro[STRUM_MAX_NOTES], rv[STRUM_MAX_NOTES];
    if (n > STRUM_MAX_NOTES) n = STRUM_MAX_NOTES;
    for (int k = 0; k < n; ++k) {
        ro[k] = st->time / 100.0 * window * pow(x[k], p);
        rv[k] = st->start + (st->end - st->start) * x[k];
    }
    finish(n, window, feel, in_vel, ro, rv, off, vel);
}

void strum_layout(const strum_stroke *st, int n, double window,
                  const strum_feel *feel, const float in_vel[], double off[], float vel[])
{
    double x[STRUM_MAX_NOTES];
    if (n > STRUM_MAX_NOTES) n = STRUM_MAX_NOTES;
    for (int k = 0; k < n; ++k) x[k] = n > 1 ? (double)k / (n - 1) : 0.0;
    strum_layout_x(st, n, x, window, feel, in_vel, off, vel);
}

void strum_mute_layout_x(double start, int n, const double pos[], double beats_per_ms, double window,
                         const strum_feel *feel, const float in_vel[], double off[], float vel[])
{
    double ro[STRUM_MAX_NOTES], rv[STRUM_MAX_NOTES];
    if (n > STRUM_MAX_NOTES) n = STRUM_MAX_NOTES;
    for (int k = 0; k < n; ++k) { ro[k] = pos[k] * STRUM_MUTE_SPREAD_MS * beats_per_ms; rv[k] = start; }
    finish(n, window, feel, in_vel, ro, rv, off, vel);
}

void strum_mute_layout(double start, int n, double beats_per_ms, double window,
                       const strum_feel *feel, const float in_vel[], double off[], float vel[])
{
    double pos[STRUM_MAX_NOTES];
    if (n > STRUM_MAX_NOTES) n = STRUM_MAX_NOTES;
    for (int k = 0; k < n; ++k) pos[k] = k;
    strum_mute_layout_x(start, n, pos, beats_per_ms, window, feel, in_vel, off, vel);
}
