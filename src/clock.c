#include "clock.h"
#include <math.h>

void clock_reset(strum_clock *c, double sample_rate)
{
    c->beat = 0; c->tempo = 120; c->sample_rate = sample_rate > 0 ? sample_rate : 48000;
    c->frames = 0; c->started = false; c->had_pos = false; c->pos = 0;
    c->bar_start = 0; c->bar_len = 4;
    c->last_delta = 0; c->last_expected = 0; c->last_jump = false;
}

double clock_block(strum_clock *c, uint32_t frames, double tempo, bool has_pos, double pos,
                   double bar_start, double bar_len)
{
    if (c->started) {
        double expected = c->frames * c->tempo / 60.0 / c->sample_rate;   /* по темпу прошлого блока */
        double delta = expected;
        if (has_pos && c->had_pos) {
            /* Ход транспорта принимается, если его можно пройти за прошлый блок при темпе между темпом прошлого и
             * этого блока (ступень или рампа внутри блока), с запасом 2 сэмпла. Иначе — перескок (луп, перемотка):
             * берём ожидаемый сдвиг. Правило проверено журналом Live (docs/DECISIONS.md, этап 2). */
            double d = pos - c->pos;
            double now = tempo > 1.0 && tempo < 10000.0 ? tempo : c->tempo;
            double lo = c->frames * fmin(c->tempo, now) / 60.0 / c->sample_rate;
            double hi = c->frames * fmax(c->tempo, now) / 60.0 / c->sample_rate;
            double eps = 2.0 * fmax(c->tempo, now) / 60.0 / c->sample_rate;
            if (d >= lo - eps && d <= hi + eps) delta = d;
            c->last_jump = delta != d;
        } else c->last_jump = false;
        c->beat += delta;
        c->last_delta = delta; c->last_expected = expected;
    }
    c->started = true;
    c->frames = frames;
    if (tempo > 1.0 && tempo < 10000.0) c->tempo = tempo;
    c->had_pos = has_pos;
    c->pos = pos;
    c->bar_start = bar_start;
    c->bar_len = bar_len > 0 ? bar_len : 4;
    return c->beat;
}

strum_grid clock_grid(const strum_clock *c)
{
    strum_grid g = { c->had_pos, c->pos, c->bar_start, c->bar_len };
    return g;
}

double clock_samples_per_beat(const strum_clock *c) { return c->sample_rate * 60.0 / c->tempo; }
