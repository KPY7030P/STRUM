#include "params.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* Список Division утверждён навсегда (docs/DECISIONS.md): новые пункты — только в конец. */
const char *const strum_division_names[STRUM_DIVISION_ITEMS] = {
    "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T"
};
static const double k_division_loop[STRUM_DIVISION_ITEMS] = {
    4.0, 2.0, 1.0, 0.5, 0.25, 2.0 / 3.0, 1.0 / 3.0
};

static const strum_param_def k_params[STRUM_NPARAMS] = {
    { STRUM_P_DIVISION,      "Strum Division", STRUM_PK_ENUM,     0,   6,   2 },
    { STRUM_P_CURVE_DN,      "Strum Curve Dn", STRUM_PK_FLOAT, -100, 100,  80 },
    { STRUM_P_CURVE_UP,      "Strum Curve Up", STRUM_PK_FLOAT, -100, 100,  80 },
    { STRUM_P_VEL_DN_START,  "Vel Dn Start",   STRUM_PK_INT,      0, 127, 100 },
    { STRUM_P_VEL_DN_END,    "Vel Dn End",     STRUM_PK_INT,      0, 127,  81 },
    { STRUM_P_VEL_UP_START,  "Vel Up Start",   STRUM_PK_INT,      0, 127, 108 },
    { STRUM_P_VEL_UP_END,    "Vel Up End",     STRUM_PK_INT,      0, 127,  96 },
    { STRUM_P_VCURVE_DN,     "Vel Curve Dn",   STRUM_PK_FLOAT, -100, 100,   0 },
    { STRUM_P_VCURVE_UP,     "Vel Curve Up",   STRUM_PK_FLOAT, -100, 100,   0 },
    { STRUM_P_RELEASE_STOPS, "Release Stops",  STRUM_PK_BOOL,     0,   1,   1 },
    { STRUM_P_CHORD_WINDOW,  "Chord Window",   STRUM_PK_FLOAT,    0,  50,   0 },
    { STRUM_P_GATE,          "Gate",           STRUM_PK_FLOAT, 0.05,   4,   1 },
};

const strum_param_def *strum_param_def_at(int index)
{
    return (index >= 0 && index < STRUM_NPARAMS) ? &k_params[index] : NULL;
}

int strum_param_index(uint32_t id)
{
    for (int i = 0; i < STRUM_NPARAMS; ++i)
        if (k_params[i].id == id) return i;
    return -1;
}

double strum_param_clamp(int index, double v)
{
    const strum_param_def *d = strum_param_def_at(index);
    if (!d) return 0;
    if (!(v == v)) v = d->def;                               /* NaN */
    if (d->kind != STRUM_PK_FLOAT) v = floor(v + 0.5);
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    return v;
}

void strum_params_defaults(strum_params *p)
{
    for (int i = 0; i < STRUM_NPARAMS; ++i) p->v[i] = k_params[i].def;
}

double strum_division_loop(double item)
{
    int i = (int)strum_param_clamp(STRUM_P_DIVISION - 1, item);
    return k_division_loop[i];
}

void strum_param_to_text(int index, double v, char *buf, size_t cap)
{
    const strum_param_def *d = strum_param_def_at(index);
    if (!d || cap == 0) { if (cap) buf[0] = 0; return; }
    v = strum_param_clamp(index, v);
    switch (d->id) {
    case STRUM_P_DIVISION:      snprintf(buf, cap, "%s", strum_division_names[(int)v]); break;
    case STRUM_P_RELEASE_STOPS: snprintf(buf, cap, "%s", v >= 0.5 ? "On" : "Off"); break;
    case STRUM_P_CHORD_WINDOW:  snprintf(buf, cap, "%.1f ms", v); break;
    case STRUM_P_GATE:          snprintf(buf, cap, "%.2f", v); break;
    default:
        if (d->kind == STRUM_PK_INT) snprintf(buf, cap, "%d", (int)v);
        else                         snprintf(buf, cap, "%.0f", v);
    }
}

bool strum_param_from_text(int index, const char *s, double *out)
{
    const strum_param_def *d = strum_param_def_at(index);
    if (!d || !s) return false;
    while (isspace((unsigned char)*s)) ++s;
    if (d->id == STRUM_P_DIVISION) {
        for (int i = 0; i < STRUM_DIVISION_ITEMS; ++i) {
            size_t n = strlen(strum_division_names[i]);
            if (!strncmp(s, strum_division_names[i], n) && !isalnum((unsigned char)s[n]) && s[n] != '/') {
                *out = i; return true;
            }
        }
        return false;
    }
    if (d->id == STRUM_P_RELEASE_STOPS) {
        if (!strncmp(s, "On", 2) || !strncmp(s, "on", 2) || *s == '1') { *out = 1; return true; }
        if (!strncmp(s, "Off", 3) || !strncmp(s, "off", 3) || *s == '0') { *out = 0; return true; }
        return false;
    }
    char *end;
    double v = strtod(s, &end);
    if (end == s) return false;
    *out = strum_param_clamp(index, v);
    return true;
}
