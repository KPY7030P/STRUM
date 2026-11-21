/* Удар: его настройки и раскладка по струнам. Чистые функции: их зовут ядро, core_test и окно. */
#ifndef STRUM_CURVE_H
#define STRUM_CURVE_H

#define STRUM_MAX_NOTES   16   /* удерживаемых нот */
#define STRUM_CHORD_NOTES  6   /* играет последних нажатых */

enum { STRUM_DOWN = 0, STRUM_UP = 1 };

/* Настройки удара (данные рисунка, не параметры хоста — DECISIONS, решение (б)). */
typedef struct {
    double time_ms;   /* 0…200: от первой струны до последней */
    double shape;     /* −100…100: >0 — струны сначала вместе, к концу реже; <0 — наоборот */
    double start;     /* 0…127: сила первой струны */
    double end;       /* 0…127: сила последней струны */
} strum_stroke;

/* Заводские удары вниз и вверх (слот 1 макета v4). Банк и слоты — этап 4. */
extern const strum_stroke strum_factory_stroke[2];

/* Раскладка удара из n нот в порядке игры (k = 0 — первая сыгранная), x = k/(N−1), при N = 1 — 0:
 *   off[k] = min(limit, TIME · x^(2^(SHAPE/100))) — смещение в долях; beats_per_ms — перевод мс в доли
 *            по темпу на старте удара; limit — 0.95 от времени до старта следующего удара;
 *   vel[k] = START + (END − START) · x, целое 0..127 (0 = струна не играет). */
void strum_layout(const strum_stroke *st, int n, double beats_per_ms, double limit, double off[], float vel[]);

#endif
