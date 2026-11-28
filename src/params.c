#include "params.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "chordgen.h"

/* Список Division утверждён навсегда (docs/DECISIONS.md): новые пункты — только в конец. */
const char *const strum_division_names[STRUM_DIVISION_ITEMS] = {
    "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T"
};
static const double k_division_loop[STRUM_DIVISION_ITEMS] = {
    4.0, 2.0, 1.0, 0.5, 0.25, 2.0 / 3.0, 1.0 / 3.0
};

const char *const strum_start_names[STRUM_START_ITEMS] = { "KEY", "1/16", "1/8", "1/4", "BAR" };

static const strum_param_def k_params[STRUM_NPARAMS] = {   /* порядок — STRUM_I_* */
    { STRUM_P_DIVISION,      "Strum Division", STRUM_PK_ENUM,     0,   6,   2 },
    { STRUM_P_RELEASE_STOPS, "Release Stops",  STRUM_PK_BOOL,     0,   1,   1 },
    { STRUM_P_CHORD_WINDOW,  "Chord Window",   STRUM_PK_FLOAT,    0,  50,   0 },
    { STRUM_P_GATE,          "Gate",           STRUM_PK_FLOAT, 0.05,   4,   1 },
    { STRUM_P_CHORD_CHANGE,  "Chord Change",   STRUM_PK_ENUM,     0,   1,   0 },
    { STRUM_P_SLOT,          "Slot",           STRUM_PK_ENUM,     0,   7,   0 },   /* пункт 0…7 = слот 1…8 */
    /* живой удар (этап 5), диапазоны — макет v4 */
    { STRUM_P_SWING,         "Swing",          STRUM_PK_FLOAT,    0, 100,   0 },   /* %, 100 = триоль */
    { STRUM_P_HUM_T,         "Hum T",          STRUM_PK_FLOAT,    0,  20,   0 },   /* ± % окна удара */
    { STRUM_P_HUM_V,         "Hum V",          STRUM_PK_FLOAT,    0,  40,   0 },   /* ± сила */
    { STRUM_P_FOLLOW,        "Follow",         STRUM_PK_FLOAT,    0, 100,   0 },   /* % */
    { STRUM_P_START,         "Start",          STRUM_PK_ENUM,     0,   4,   0 },   /* KEY, 1/16, 1/8, 1/4, BAR */
    /* генератор аккордов (этап 7), списки — макет v4, только дописывать в конец */
    { STRUM_P_CHORD_MODE,    "Chord Mode",     STRUM_PK_ENUM,     0,   2,   0 },   /* OFF TYPE SCALE */
    { STRUM_P_CHORD_TYPE,    "Chord Type",     STRUM_PK_ENUM,     0,  10,   0 },   /* MAJ … 5 */
    { STRUM_P_KEY,           "Key",            STRUM_PK_ENUM,     0,  11,   0 },   /* C … B */
    { STRUM_P_SCALE,         "Scale",          STRUM_PK_ENUM,     0,   1,   0 },   /* MAJ MIN */
    { STRUM_P_VOICE,         "Voice",          STRUM_PK_ENUM,     0,   3,   0 },   /* GTR PIANO PWR PWR2 (этап 27) */
    { STRUM_P_VOICE_INPUT,   "Voice Input",    STRUM_PK_ENUM,     0,   1,   0 },   /* AS PLAYED, VOICED */
    { STRUM_P_THRU,          "Thru",           STRUM_PK_BOOL,     0,   1,   0 },   /* этап 15: 1 — ноты насквозь */
    { STRUM_P_TWELVE,        "12 Strings",     STRUM_PK_BOOL,     0,   1,   0 },   /* этап 19: 1 — струны с копией +12 */
    { STRUM_P_LEGATO,        "Legato",         STRUM_PK_BOOL,     0,   1,   0 },   /* этап 23: 1 — нота до следующей ноты */
    { STRUM_P_LOW_STRING,    "Low String",     STRUM_PK_ENUM,     0,   1,   0 },   /* этап 27: E, D (Drop D; только PWR) */
};

static const char *const k_mode_names[3] = { "OFF", "TYPE", "SCALE" };
static const char *const k_voice_names[4] = { "GTR", "PIANO", "PWR", "PWR2" };
static const char *const k_low_names[2] = { "E", "D" };
static const char *const k_vin_names[2] = { "AS PLAYED", "VOICED" };

/* Список параметра-списка с текстами (генератор аккордов); NULL — у параметра свой текст. */
static const char *const *item_names(uint32_t id, int *n)
{
    switch (id) {
    case STRUM_P_CHORD_MODE:  *n = 3; return k_mode_names;
    case STRUM_P_CHORD_TYPE:  *n = STRUM_CHORD_TYPES; return strum_chord_type_names;
    case STRUM_P_KEY:         *n = 12; return strum_key_names;
    case STRUM_P_SCALE:       *n = STRUM_SCALES; return strum_scale_names;
    case STRUM_P_VOICE:       *n = 4; return k_voice_names;
    case STRUM_P_LOW_STRING:  *n = 2; return k_low_names;
    case STRUM_P_VOICE_INPUT: *n = 2; return k_vin_names;
    default:                  *n = 0; return NULL;
    }
}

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
    int i = (int)strum_param_clamp(STRUM_I_DIVISION, item);
    return k_division_loop[i];
}

void strum_param_to_text(int index, double v, char *buf, size_t cap)
{
    const strum_param_def *d = strum_param_def_at(index);
    if (!d || cap == 0) { if (cap) buf[0] = 0; return; }
    v = strum_param_clamp(index, v);
    int ni; const char *const *names = item_names(d->id, &ni);
    if (names) { snprintf(buf, cap, "%s", names[(int)v]); return; }
    switch (d->id) {
    case STRUM_P_DIVISION:      snprintf(buf, cap, "%s", strum_division_names[(int)v]); break;
    case STRUM_P_THRU:
    case STRUM_P_TWELVE:
    case STRUM_P_LEGATO:
    case STRUM_P_RELEASE_STOPS: snprintf(buf, cap, "%s", v >= 0.5 ? "On" : "Off"); break;
    case STRUM_P_CHORD_WINDOW:  snprintf(buf, cap, "%.1f ms", v); break;
    case STRUM_P_GATE:          snprintf(buf, cap, "%.2f", v); break;
    case STRUM_P_CHORD_CHANGE:  snprintf(buf, cap, "%s", v >= 0.5 ? "Continue" : "Restart"); break;
    case STRUM_P_SLOT:          snprintf(buf, cap, "%d", (int)v + 1); break;
    case STRUM_P_SWING:
    case STRUM_P_FOLLOW:        snprintf(buf, cap, "%.0f %%", v); break;
    case STRUM_P_HUM_T:         snprintf(buf, cap, "%.1f %%", v); break;
    case STRUM_P_START:         snprintf(buf, cap, "%s", strum_start_names[(int)v]); break;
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
    int ni; const char *const *names = item_names(d->id, &ni);
    if (names) {                                             /* только имя пункта, без учёта регистра */
        for (int i = 0; i < ni; ++i) {
            size_t n = strlen(names[i]), k = 0;
            while (k < n && s[k] && toupper((unsigned char)s[k]) == names[i][k]) ++k;
            if (k == n && !isalnum((unsigned char)s[n]) && s[n] != '#') { *out = i; return true; }
        }
        return false;
    }
    if (d->id == STRUM_P_DIVISION) {
        for (int i = 0; i < STRUM_DIVISION_ITEMS; ++i) {
            size_t n = strlen(strum_division_names[i]);
            if (!strncmp(s, strum_division_names[i], n) && !isalnum((unsigned char)s[n]) && s[n] != '/') {
                *out = i; return true;
            }
        }
        return false;
    }
    if (d->id == STRUM_P_START) {
        for (int i = 0; i < STRUM_START_ITEMS; ++i) {
            size_t n = strlen(strum_start_names[i]);
            if (!strncmp(s, strum_start_names[i], n) && !isalnum((unsigned char)s[n]) && s[n] != '/') {
                *out = i; return true;
            }
        }
        return false;
    }
    if (d->id == STRUM_P_RELEASE_STOPS || d->id == STRUM_P_THRU || d->id == STRUM_P_TWELVE || d->id == STRUM_P_LEGATO) {
        if (!strncmp(s, "On", 2) || !strncmp(s, "on", 2) || *s == '1') { *out = 1; return true; }
        if (!strncmp(s, "Off", 3) || !strncmp(s, "off", 3) || *s == '0') { *out = 0; return true; }
        return false;
    }
    if (d->id == STRUM_P_CHORD_CHANGE) {
        if (!strncmp(s, "Restart", 7) || !strncmp(s, "restart", 7) || *s == '0') { *out = 0; return true; }
        if (!strncmp(s, "Continue", 8) || !strncmp(s, "continue", 8) || *s == '1') { *out = 1; return true; }
        return false;
    }
    if (d->id == STRUM_P_SLOT) {                             /* текст «1»…«8» → пункт 0…7 */
        if (*s >= '1' && *s <= '8' && !isdigit((unsigned char)s[1])) { *out = *s - '1'; return true; }
        return false;
    }
    char *end;
    double v = strtod(s, &end);
    if (end == s) return false;
    *out = strum_param_clamp(index, v);
    return true;
}
