/* Таблица параметров STRUM: единственное место, где заданы id. Значения — в настоящих единицах. */
#ifndef STRUM_PARAMS_H
#define STRUM_PARAMS_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

enum {                       /* id стабильны навсегда; следующий свободный — 13 */
    STRUM_P_DIVISION      = 1,
    STRUM_P_CURVE_DN      = 2,
    STRUM_P_CURVE_UP      = 3,
    STRUM_P_VEL_DN_START  = 4,
    STRUM_P_VEL_DN_END    = 5,
    STRUM_P_VEL_UP_START  = 6,
    STRUM_P_VEL_UP_END    = 7,
    STRUM_P_VCURVE_DN     = 8,
    STRUM_P_VCURVE_UP     = 9,
    STRUM_P_RELEASE_STOPS = 10,
    STRUM_P_CHORD_WINDOW  = 11,
    STRUM_P_GATE          = 12,
};
#define STRUM_NPARAMS 12

typedef enum { STRUM_PK_FLOAT, STRUM_PK_INT, STRUM_PK_ENUM, STRUM_PK_BOOL } strum_param_kind;

typedef struct {
    uint32_t         id;
    const char      *name;
    strum_param_kind kind;
    double           min, max, def;
} strum_param_def;

/* Значения всех параметров, по индексу таблицы (индекс = id − 1). */
typedef struct { double v[STRUM_NPARAMS]; } strum_params;

const strum_param_def *strum_param_def_at(int index);       /* NULL вне 0..11 */
int    strum_param_index(uint32_t id);                       /* −1, если такого id нет */
double strum_param_clamp(int index, double v);               /* обрезка; списки, целые, вкл/выкл — к целому */
void   strum_params_defaults(strum_params *p);
void   strum_param_to_text(int index, double v, char *buf, size_t cap);
bool   strum_param_from_text(int index, const char *s, double *out);

/* Division: период удара вниз в долях (1.0 = четверть) для номера пункта 0..6. */
double strum_division_loop(double item);

#define STRUM_DIVISION_ITEMS 7
extern const char *const strum_division_names[STRUM_DIVISION_ITEMS];

#endif
