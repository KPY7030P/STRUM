#include "chord.h"
#include <string.h>

void chord_clear(strum_chord *c) { memset(c, 0, sizeof *c); }

static void remove_at(strum_chord *c, int i)
{
    memmove(&c->held[i], &c->held[i + 1], (size_t)(c->n - i - 1) * sizeof c->held[0]);
    c->n--;
}

void chord_release(strum_chord *c, int ch, int key)
{
    for (int i = 0; i < c->n; ++i)
        if (c->held[i].ch == ch && c->held[i].key == key) { remove_at(c, i); return; }
}

void chord_press(strum_chord *c, int ch, int key, float vel)
{
    chord_release(c, ch, key);
    if (c->n == STRUM_MAX_NOTES) remove_at(c, 0);            /* массив по порядку нажатия: [0] — самая старая */
    strum_held *h = &c->held[c->n++];
    h->ch = (int16_t)ch; h->key = (int16_t)key; h->vel = vel; h->order = c->next_order++;
}

static int by_pitch(const strum_held *in, int n, strum_held out[])
{
    for (int i = 0; i < n; ++i) {                              /* вставка по высоте, затем по каналу */
        strum_held h = in[i];
        int j = i;
        while (j > 0 && (out[j - 1].key > h.key || (out[j - 1].key == h.key && out[j - 1].ch > h.ch))) {
            out[j] = out[j - 1]; --j;
        }
        out[j] = h;
    }
    return n;
}

int chord_current(const strum_chord *c, const strum_chordgen *g, strum_held out[STRUM_CHORD_NOTES])
{
    int first = c->n > STRUM_CHORD_NOTES ? c->n - STRUM_CHORD_NOTES : 0;
    strum_held held[STRUM_CHORD_NOTES] = { { 0 } };
    int n = by_pitch(&c->held[first], c->n - first, held);
    if (n == 0 || !chordgen_active(g)) {
        for (int i = 0; i < n; ++i) out[i] = held[i];
        return n;
    }
    int root, ivs[STRUM_CHORD_NOTES], niv = 0, keys[STRUM_CHORD_NOTES];
    if (g->mode != STRUM_CG_OFF) {
        niv = chordgen_spec(g, held[0].key, &root, ivs);
    } else {                                                   /* VOICED: звуки сыгранного аккорда от нижней ноты */
        root = held[0].key % 12;
        bool seen[12] = { false };
        for (int i = 0; i < n; ++i) seen[(held[i].key - held[0].key) % 12] = true;
        for (int iv = 0; iv < 12; ++iv) if (seen[iv]) ivs[niv++] = iv;
    }
    int m = chordgen_voice(g->voice, g->drop, root, ivs, niv, keys);
    if (g->mode != STRUM_CG_OFF) chordgen_octave(g->voice, g->drop, held[0].key, keys, m);   /* VOICED — без сдвига */
    strum_held gen[STRUM_CHORD_NOTES];
    for (int k = 0; k < m; ++k) {
        int src = 0;
        if (g->mode == STRUM_CG_OFF)
            for (int i = 0; i < n; ++i) if (held[i].key % 12 == keys[k] % 12) { src = i; break; }
        gen[k] = held[src];
        gen[k].key = (int16_t)keys[k];
    }
    return by_pitch(gen, m, out);
}
