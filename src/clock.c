#include "clock.h"
#include <math.h>

void clock_reset(strum_clock *c, double sample_rate)
{
    c->beat = 0; c->tempo = 120; c->sample_rate = sample_rate > 0 ? sample_rate : 48000;
    c->frames = 0; c->started = false; c->had_pos = false; c->pos = 0;
}

double clock_block(strum_clock *c, uint32_t frames, double tempo, bool has_pos, double pos)
{
    if (c->started) {
        double expected = c->frames * c->tempo / 60.0 / c->sample_rate;   /* по темпу прошлого блока */
        double delta = expected;
        if (has_pos && c->had_pos) {
            double d = pos - c->pos;
            /* Перескок (луп, перемотка): берём ожидаемый сдвиг. Порог временный — выбирается в этапе 2
             * по журналу транспорта Live (docs/ARCHITECTURE.md, «Часы ядра»). */
            if (d >= 0 && fabs(d - expected) <= 0.5 * expected + 1e-9) delta = d;
        }
        c->beat += delta;
    }
    c->started = true;
    c->frames = frames;
    if (tempo > 1.0 && tempo < 10000.0) c->tempo = tempo;
    c->had_pos = has_pos;
    c->pos = pos;
    return c->beat;
}

double clock_samples_per_beat(const strum_clock *c) { return c->sample_rate * 60.0 / c->tempo; }
