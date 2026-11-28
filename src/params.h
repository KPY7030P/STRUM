/* Таблица параметров STRUM: единственное место, где заданы id. Значения — в настоящих единицах. */
#ifndef STRUM_PARAMS_H
#define STRUM_PARAMS_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* id стабильны навсегда: удалённый id не отдаётся (2-9 — кривые и силы этапа 1, ушли в этапе 3; 16 — Hum T в мс,
 * ушёл в этапе 14). 19 — Start (этап 6), 20-25 — генератор аккордов (этап 7), 26 — Hum T в % окна удара (этап 14),
 * 27 — Thru (этап 15), 28 — 12 Strings (этап 19), 29 — Legato (этап 23), 30 — Low String (этап 27). Следующий
 * свободный — 31. */
enum {
    STRUM_P_DIVISION      = 1,
    STRUM_P_RELEASE_STOPS = 10,
    STRUM_P_CHORD_WINDOW  = 11,
    STRUM_P_GATE          = 12,
    STRUM_P_CHORD_CHANGE  = 13,
    STRUM_P_SLOT          = 14,
    STRUM_P_SWING         = 15,
    STRUM_P_HUM_V         = 17,
    STRUM_P_FOLLOW        = 18,
    STRUM_P_START         = 19,
    STRUM_P_CHORD_MODE    = 20,   /* генератор аккордов (этап 7) */
    STRUM_P_CHORD_TYPE    = 21,
    STRUM_P_KEY           = 22,
    STRUM_P_SCALE         = 23,
    STRUM_P_VOICE         = 24,
    STRUM_P_VOICE_INPUT   = 25,
    STRUM_P_HUM_T         = 26,   /* ± % окна удара (этап 14); на панели — на месте id 16 */
    STRUM_P_THRU          = 27,   /* ноты насквозь, без боя (этап 15) */
    STRUM_P_TWELVE        = 28,   /* 12 струн: к каждой струне удара копия +12 (этап 19) */
    STRUM_P_LEGATO        = 29,   /* нота звучит до следующей ноты (этап 23) */
    STRUM_P_LOW_STRING    = 30,   /* нижняя струна PWR: E или D (Drop D, этап 27) */
};

/* Индексы таблицы (порядок на панели устройства). Значения strum_params — по индексу. */
enum {
    STRUM_I_DIVISION,
    STRUM_I_RELEASE_STOPS,
    STRUM_I_CHORD_WINDOW,
    STRUM_I_GATE,
    STRUM_I_CHORD_CHANGE,
    STRUM_I_SLOT,
    STRUM_I_SWING,
    STRUM_I_HUM_T,
    STRUM_I_HUM_V,
    STRUM_I_FOLLOW,
    STRUM_I_START,
    STRUM_I_CHORD_MODE,
    STRUM_I_CHORD_TYPE,
    STRUM_I_KEY,
    STRUM_I_SCALE,
    STRUM_I_VOICE,
    STRUM_I_VOICE_INPUT,
    STRUM_I_THRU,
    STRUM_I_TWELVE,
    STRUM_I_LEGATO,
    STRUM_I_LOW_STRING,
    STRUM_NPARAMS
};

typedef enum { STRUM_PK_FLOAT, STRUM_PK_INT, STRUM_PK_ENUM, STRUM_PK_BOOL } strum_param_kind;

typedef struct {
    uint32_t         id;
    const char      *name;
    strum_param_kind kind;
    double           min, max, def;
} strum_param_def;

/* Значения всех параметров, по индексу таблицы (STRUM_I_*). */
typedef struct { double v[STRUM_NPARAMS]; } strum_params;

const strum_param_def *strum_param_def_at(int index);       /* NULL вне 0..STRUM_NPARAMS−1 */
int    strum_param_index(uint32_t id);                       /* −1, если такого id нет */
double strum_param_clamp(int index, double v);               /* обрезка; списки, целые, вкл/выкл — к целому */
void   strum_params_defaults(strum_params *p);
void   strum_param_to_text(int index, double v, char *buf, size_t cap);
bool   strum_param_from_text(int index, const char *s, double *out);

/* Division: период удара вниз в долях (1.0 = четверть) для номера пункта 0..6. */
double strum_division_loop(double item);

#define STRUM_DIVISION_ITEMS 7
extern const char *const strum_division_names[STRUM_DIVISION_ITEMS];

/* Start (этап 6): сетка, к которой встаёт первый удар. Список — только дописывать в конец. */
enum { STRUM_START_KEY, STRUM_START_16, STRUM_START_8, STRUM_START_4, STRUM_START_BAR, STRUM_START_ITEMS };
extern const char *const strum_start_names[STRUM_START_ITEMS];

#endif
