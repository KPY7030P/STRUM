/* Кольцо записей ударов: аудио → окно, без блокировок (этап 11, gui-tech §4.2). Один писатель (аудиопоток),
 * читатели — главный поток. Запись лежит в слоте id % STRUM_HITRING; каждый слот — seqlock. */
#ifndef STRUM_HITRING_H
#define STRUM_HITRING_H
#include <stdatomic.h>
#include "strum.h"

#define STRUM_HITRING 32
#define STRUM_HIT_WORDS ((sizeof(strum_hit) + 7) / 8)

typedef struct {
    atomic_uint      seq;                       /* нечётный — пишется; 0 — пусто */
    _Atomic uint64_t w[STRUM_HIT_WORDS];
} strum_hitslot;

typedef struct { strum_hitslot s[STRUM_HITRING]; } strum_hitring;

void hitring_init(strum_hitring *r);
/* Аудио: запись удара (STRUM_HIT_STROKE) — в свой слот; отмена — в слот её удара, если он ещё там. */
void hitring_put(strum_hitring *r, const strum_hit *h);
/* Окно: копия всех целых записей (порядок любой). Возвращает их число. */
int  hitring_read(const strum_hitring *r, strum_hit out[STRUM_HITRING]);

#endif
