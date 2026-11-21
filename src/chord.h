/* Удерживаемые ноты: высота, канал, входная велосити, порядок нажатия. */
#ifndef STRUM_CHORD_H
#define STRUM_CHORD_H
#include <stdint.h>
#include "curve.h"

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
/* Аккорд для удара: до STRUM_CHORD_NOTES последних нажатых, по высоте (снизу вверх). */
int  chord_current(const strum_chord *c, strum_held out[STRUM_CHORD_NOTES]);

#endif
