/* Удар: его настройки и раскладка по струнам. Их зовут ядро, core_test и окно. Чистые, кроме разброса: с
 * feel->seed раскладка тратит числа генератора. Окно зовёт её с feel = NULL (или своим seed), иначе съест числа
 * аудиопотока. */
#ifndef STRUM_CURVE_H
#define STRUM_CURVE_H
#include <stdint.h>

#define STRUM_MAX_NOTES   16   /* удерживаемых нот */
#define STRUM_CHORD_NOTES  6   /* играет последних нажатых */

enum { STRUM_DOWN = 0, STRUM_UP = 1 };

/* Настройки удара (данные рисунка, не параметры хоста — DECISIONS, решение (б)). */
typedef struct {
    double time;      /* 0…100 % окна удара: от первой струны до последней (этап 14) */
    double shape;     /* −100…100: >0 — струны сначала вместе, к концу реже; <0 — наоборот */
    double start;     /* 0…127: сила первой струны */
    double end;       /* 0…127: сила последней струны */
} strum_stroke;

/* Живой удар (этап 5): то, что раскладка добавляет поверх настроек удара. */
typedef struct {
    double    follow;    /* 0…1: сила × (1 − f + f · v), v — входная велосити струны 0..1 */
    double    hum;       /* 0…20: сдвиг каждой струны на случайное ±hum % окна удара (этап 14) */
    double    hum_vel;   /* 0…40: сила каждой струны ±hum_vel */
    uint32_t *seed;      /* состояние генератора случайных чисел; NULL — без разброса и без расхода чисел */
} strum_feel;

/* Генератор с зерном (mulberry32, как rng макета v4): число в [0, 1), seed — его состояние. */
double strum_rand(uint32_t *seed);

/* Окно удара (этап 14): W = 0.95 · время от старта удара до старта следующего (со swing), в долях. TIME, HUM T — его
 * доли, поэтому удар идёт за шагом и темпом. Глушение — в мс (beats_per_ms по темпу на старте удара).
 * Раскладка удара из n нот в порядке игры (k = 0 — первая сыгранная), x = k/(N−1), при N = 1 — 0:
 *   off[k] = TIME/100 · W · x^(2^(SHAPE/100)) — смещение в долях (TIME 100 — последняя струна ровно на W);
 *   vel[k] = (START + (END − START) · x) · follow, целое 0..127 (0 = струна не играет).
 * С разбросом (feel->seed): на каждую струну по два числа (время, сила), всегда, даже при нуле ручек;
 *   off[k] += ±hum/100 · W, но не раньше старта удара и не дальше W (порядок струн может смениться);
 *   vel[k] += ±hum_vel, целое 1..127 (у струны с силой 0 — 0, она не играет).
 * feel NULL — без follow и разброса; in_vel — входные велосити струн в порядке игры (NULL — 1). */
#define STRUM_WINDOW 0.95
void strum_layout(const strum_stroke *st, int n, double window,
                  const strum_feel *feel, const float in_vel[], double off[], float vel[]);
/* То же с x струн из массива (этап 20, номера порядка: x = (номер − наименьший)/(наибольший − наименьший)). strum_layout — это она
 * с x = k/(N−1). */
void strum_layout_x(const strum_stroke *st, int n, const double x[], double window,
                    const strum_feel *feel, const float in_vel[], double off[], float vel[]);

/* Глушение (макет v4): струны через 1.5 мс, все с силой start, длина 35 мс вместо Gate; не дальше окна W. Follow и
 * разброс — как у удара. */
#define STRUM_MUTE_SPREAD_MS 1.5
#define STRUM_MUTE_LEN_MS    35.0
/* Глушение ладонью (этап 27, флаг шага palm у D и U): нота не длиннее 70 мс и Gate, сила START и END × 0.8. */
#define STRUM_PALM_LEN_MS    70.0
#define STRUM_PALM_VEL       0.8
void strum_mute_layout(double start, int n, double beats_per_ms, double window,
                       const strum_feel *feel, const float in_vel[], double off[], float vel[]);
/* То же с местом струны из массива (этап 20): pos[k] · 1.5 мс; strum_mute_layout — pos[k] = k. */
void strum_mute_layout_x(double start, int n, const double pos[], double beats_per_ms, double window,
                         const strum_feel *feel, const float in_vel[], double off[], float vel[]);

#endif
