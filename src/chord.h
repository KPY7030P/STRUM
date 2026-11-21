/* Удерживаемые ноты: высота, канал, входная велосити, порядок нажатия. */
#ifndef STRUM_CHORD_H
#define STRUM_CHORD_H
#include <stdint.h>
#include "curve.h"
#include "chordgen.h"

typedef struct {
    int16_t  ch, key;
    float    vel;        /* входная велосити 0..1 (этап 1 её не использует, хранит) */
    uint32_t order;      /* порядковый номер нажатия */
} strum_held;

typedef struct {
    strum_held held[STRUM_MAX_NOTES];
    int        n;
    uint32_t   next_order;
} strum_chord;

void chord_clear(strum_chord *c);
void chord_press(strum_chord *c, int ch, int key, float vel);   /* повторное нажатие той же — новое */
void chord_release(strum_chord *c, int ch, int key);
/* Аккорд для удара, по высоте (снизу вверх): до STRUM_CHORD_NOTES последних нажатых; с генератором (g активен,
 * chordgen.h) — его ноты. Нота генератора берёт канал, велосити и порядок клавиши, от которой построена: TYPE и
 * SCALE — нижней нажатой; VOICED при MODE OFF — нажатой ноты того же звука (нижней из них). g = NULL — как нажато. */
int  chord_current(const strum_chord *c, const strum_chordgen *g, strum_held out[STRUM_CHORD_NOTES]);

#endif
