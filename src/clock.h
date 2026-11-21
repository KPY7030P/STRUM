/* Часы ядра в долях (1.0 = четверть): идут всегда, пока хост зовёт process, назад не прыгают. */
#ifndef STRUM_CLOCK_H
#define STRUM_CLOCK_H
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    double   beat;          /* начало текущего блока */
    double   tempo;         /* темп текущего блока */
    double   sample_rate;
    uint32_t frames;        /* длина текущего блока */
    bool     started;
    bool     had_pos;       /* у прошлого блока была позиция транспорта */
    double   pos;           /* позиция транспорта прошлого блока */
    /* последнее решение (для журнала хоста) */
    double   last_delta, last_expected;
    bool     last_jump;
} strum_clock;

void clock_reset(strum_clock *c, double sample_rate);
/* Начало нового блока. has_pos — транспорт играет и позиция известна. Возвращает начало блока в долях. */
double clock_block(strum_clock *c, uint32_t frames, double tempo, bool has_pos, double pos);
double clock_samples_per_beat(const strum_clock *c);

#endif
