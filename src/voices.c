#include "voices.h"
#include <math.h>
#include <string.h>

void voices_init(strum_voices *vs)
{
    vs->n = 0;
    memset(vs->idx, 0xff, sizeof vs->idx);
}

static void remove_voice(strum_voices *vs, int i)
{
    strum_voice *v = &vs->v[i];
    vs->idx[v->ch][v->key] = -1;
    if (i != vs->n - 1) {
        vs->v[i] = vs->v[vs->n - 1];
        vs->idx[vs->v[i].ch][vs->v[i].key] = (int16_t)i;
    }
    vs->n--;
}

void voices_note_on(strum_voices *vs, double beat, int ch, int key, float vel, double off_beat,
                    strum_emit_fn emit, void *ctx)
{
    if (ch < 0 || ch > 15 || key < 0 || key > 127) return;
    int i = vs->idx[ch][key];
    if (i >= 0) {                                   /* повтор высоты: сначала note-off */
        emit(ctx, beat, false, ch, key, 0.0f);
        vs->v[i].off_beat = off_beat;
    } else {
        i = vs->n++;
        vs->v[i].ch = (int16_t)ch; vs->v[i].key = (int16_t)key; vs->v[i].off_beat = off_beat;
        vs->idx[ch][key] = (int16_t)i;
    }
    emit(ctx, beat, true, ch, key, vel);
}

double voices_next_off(const strum_voices *vs, int *which)
{
    double best = INFINITY;
    *which = -1;
    for (int i = 0; i < vs->n; ++i)
        if (vs->v[i].off_beat < best) { best = vs->v[i].off_beat; *which = i; }
    return best;
}

void voices_off_at(strum_voices *vs, int which, double beat, strum_emit_fn emit, void *ctx)
{
    if (which < 0 || which >= vs->n) return;
    emit(ctx, beat, false, vs->v[which].ch, vs->v[which].key, 0.0f);
    remove_voice(vs, which);
}

void voices_off_key(strum_voices *vs, double beat, int ch, int key, strum_emit_fn emit, void *ctx)
{
    if (ch < 0 || ch > 15 || key < 0 || key > 127) return;
    voices_off_at(vs, vs->idx[ch][key], beat, emit, ctx);
}

void voices_cap(strum_voices *vs, double t, bool all)
{
    for (int i = 0; i < vs->n; ++i)
        if (all ? vs->v[i].off_beat > t : isinf(vs->v[i].off_beat)) vs->v[i].off_beat = t;
}

void voices_all_off(strum_voices *vs, double beat, strum_emit_fn emit, void *ctx)
{
    while (vs->n > 0) voices_off_at(vs, vs->n - 1, beat, emit, ctx);
}
