/* Кривые времени и велосити, раскладка удара. Чистые функции: их зовут ядро, core_test и окно. */
#ifndef STRUM_CURVE_H
#define STRUM_CURVE_H
#include "params.h"

#define STRUM_MAX_NOTES   16   /* удерживаемых нот */
#define STRUM_CHORD_NOTES  6   /* играет последних нажатых */

enum { STRUM_DOWN = 0, STRUM_UP = 1 };

/* curve(x, v): x 0..1, v −100..100 — кривизна пользователя, scale — множитель (0.85 время, 1.0 велосити).
 * Положительное v: начало пологое (первые ноты вместе), конец круче. */
double strum_curve(double x, double v, double scale);

/* Раскладка удара из n нот в порядке игры (k = 0 — первая сыгранная):
 * off[k] — смещение в долях полупериода (0..1), vel[k] — велосити 0..127 (целое; 0 = струна не играет). */
void strum_layout(const strum_params *p, int n, int dir, double off[], float vel[]);

#endif
