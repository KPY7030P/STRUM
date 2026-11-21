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
    double   pos;           /* позиция транспорта прошлого блока (после clock_block — этого) */
    double   bar_start;     /* начало такта, в котором начался блок (позиция транспорта, доли) */
    double   bar_len;       /* длина такта в долях: размер из транспорта, без него 4/4 */
    /* последнее решение (для журнала хоста) */
    double   last_delta, last_expected;
    bool     last_jump;
} strum_clock;

void clock_reset(strum_clock *c, double sample_rate);
/* Начало нового блока. has_pos — транспорт играет и позиция известна; bar_start, bar_len — такт (этап 6, старт с
 * сетки; bar_len <= 0 — 4/4). Возвращает начало блока в долях часов. */
double clock_block(strum_clock *c, uint32_t frames, double tempo, bool has_pos, double pos,
                   double bar_start, double bar_len);
double clock_samples_per_beat(const strum_clock *c);

/* Сетка транспорта для ядра на этот блок: позиция транспорта в начале блока и такт. ok = false — транспорта нет
 * (стоит или без позиции): Start ведёт себя как KEY. */
typedef struct { bool ok; double song, bar_start, bar_len; } strum_grid;
strum_grid clock_grid(const strum_clock *c);

#endif
