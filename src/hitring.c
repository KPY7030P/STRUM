#include "hitring.h"
#include <math.h>
#include <string.h>

_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "64-битные атомики должны быть без блокировок");

typedef union { strum_hit h; uint64_t w[STRUM_HIT_WORDS]; } hitwords;

void hitring_init(strum_hitring *r)
{
    for (int i = 0; i < STRUM_HITRING; ++i) {
        atomic_init(&r->s[i].seq, 0u);
        for (size_t k = 0; k < STRUM_HIT_WORDS; ++k) atomic_init(&r->s[i].w[k], 0);
    }
}

static void write_slot(strum_hitslot *sl, const hitwords *v)
{
    unsigned q = atomic_load_explicit(&sl->seq, memory_order_relaxed);
    atomic_store_explicit(&sl->seq, q + 1, memory_order_relaxed);            /* нечётный: пишется */
    atomic_thread_fence(memory_order_release);
    for (size_t k = 0; k < STRUM_HIT_WORDS; ++k) atomic_store_explicit(&sl->w[k], v->w[k], memory_order_relaxed);
    atomic_store_explicit(&sl->seq, q + 2, memory_order_release);
}

static bool read_slot(const strum_hitslot *sl, hitwords *v)
{
    unsigned a = atomic_load_explicit(&sl->seq, memory_order_acquire);
    if (a == 0 || (a & 1)) return false;
    for (size_t k = 0; k < STRUM_HIT_WORDS; ++k) v->w[k] = atomic_load_explicit(&sl->w[k], memory_order_relaxed);
    atomic_thread_fence(memory_order_acquire);
    return atomic_load_explicit(&sl->seq, memory_order_relaxed) == a;        /* не совпало — перезаписана */
}

void hitring_put(strum_hitring *r, const strum_hit *h)
{
    strum_hitslot *sl = &r->s[h->id % STRUM_HITRING];
    hitwords v;
    if (h->kind == STRUM_HIT_CANCEL) {
        if (!read_slot(sl, &v) || v.h.id != h->id) return;   /* удар уже вытеснен: отмена окну не нужна */
        v.h.cancel = h->cancel;
    } else {
        memset(&v, 0, sizeof v);
        v.h = *h;
        v.h.cancel = INFINITY;
    }
    write_slot(sl, &v);
}

int hitring_read(const strum_hitring *r, strum_hit out[STRUM_HITRING])
{
    int n = 0;
    for (int i = 0; i < STRUM_HITRING; ++i) {
        hitwords v;
        if (read_slot(&r->s[i], &v) && v.h.id != 0) out[n++] = v.h;
    }
    return n;
}
