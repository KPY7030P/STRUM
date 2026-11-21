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

int chord_current(const strum_chord *c, strum_held out[STRUM_CHORD_NOTES])
{
    int first = c->n > STRUM_CHORD_NOTES ? c->n - STRUM_CHORD_NOTES : 0, n = 0;
    for (int i = first; i < c->n; ++i) {                       /* вставка по высоте, затем по каналу */
        strum_held h = c->held[i];
        int j = n++;
        while (j > 0 && (out[j - 1].key > h.key || (out[j - 1].key == h.key && out[j - 1].ch > h.ch))) {
            out[j] = out[j - 1]; --j;
        }
        out[j] = h;
    }
    return n;
}
