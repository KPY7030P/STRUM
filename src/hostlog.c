#include "hostlog.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define RING 65536   /* записей; переполнение — счётчик потерь */

enum { R_BLOCK, R_EVENT, R_AUDIO };
typedef struct {
    uint8_t  kind;
    char     ev;          /* R_EVENT: 'I' вход, 'O' выход */
    bool     on;
    int16_t  ch, key;
    double   ms;
    union { hostlog_block b; struct { uint32_t time; double vel; } e; const char *what; } u;
} rec;

struct hostlog {
    FILE            *f;
    unsigned         id;
    rec             *ring;
    _Atomic uint32_t head, tail;     /* head пишет аудиопоток, tail — главный */
    _Atomic uint32_t lost;
    _Atomic int      asked;          /* уже попросили on_main_thread */
#ifdef _WIN32
    LARGE_INTEGER    t0, freq;
#endif
};

static double now_ms(hostlog *l)
{
#ifdef _WIN32
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - l->t0.QuadPart) * 1000.0 / (double)l->freq.QuadPart;
#else
    (void)l; return 0;
#endif
}

hostlog *hostlog_open(const void *instance)
{
#ifdef _WIN32
    char dir[MAX_PATH], path[MAX_PATH + 32];
    DWORD n = GetTempPathA(MAX_PATH, dir);
    if (n == 0 || n >= MAX_PATH) return NULL;
    snprintf(path, sizeof path, "%sSTRUM_LOG.on", dir);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return NULL;
    hostlog *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->ring = calloc(RING, sizeof(rec));
    snprintf(path, sizeof path, "%sSTRUM_log.txt", dir);
    l->f = fopen(path, "a");
    if (!l->ring || !l->f) { if (l->f) fclose(l->f); free(l->ring); free(l); return NULL; }
    QueryPerformanceFrequency(&l->freq); QueryPerformanceCounter(&l->t0);
    l->id = (unsigned)(((uintptr_t)instance >> 4) & 0xffff);
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(l->f, "\n# STRUM log, instance %04x, %04d-%02d-%02d %02d:%02d:%02d\n", l->id,
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    fprintf(l->f, "# B ms frames flags pos tempo bar loop_s loop_e steady clock delta expected jump nin nout\n");
    fflush(l->f);
    return l;
#else
    (void)instance; return NULL;
#endif
}

static rec *slot(hostlog *l)
{
    uint32_t h = atomic_load_explicit(&l->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&l->tail, memory_order_acquire);
    if (h - t >= RING) { atomic_fetch_add(&l->lost, 1); return NULL; }
    return &l->ring[h % RING];
}
static bool commit(hostlog *l)
{
    atomic_fetch_add_explicit(&l->head, 1, memory_order_release);
    return atomic_exchange(&l->asked, 1) == 0;
}

bool hostlog_block_rec(hostlog *l, const hostlog_block *b)
{
    if (!l) return false;
    rec *r = slot(l);
    if (!r) return false;
    r->kind = R_BLOCK; r->ms = now_ms(l); r->u.b = *b;
    return commit(l);
}

void hostlog_event(hostlog *l, char kind, uint32_t time, bool on, int ch, int key, double vel)
{
    if (!l) return;
    rec *r = slot(l);
    if (!r) return;
    r->kind = R_EVENT; r->ms = now_ms(l); r->ev = kind; r->on = on; r->ch = (int16_t)ch; r->key = (int16_t)key;
    r->u.e.time = time; r->u.e.vel = vel;
    commit(l);
}

void hostlog_audio(hostlog *l, const char *what)
{
    if (!l) return;
    rec *r = slot(l);
    if (!r) return;
    r->kind = R_AUDIO; r->ms = now_ms(l); r->u.what = what;
    commit(l);
}

void hostlog_flush(hostlog *l)
{
    if (!l) return;
    atomic_store(&l->asked, 0);
    uint32_t t = atomic_load_explicit(&l->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&l->head, memory_order_acquire);
    for (; t != h; ++t) {
        const rec *r = &l->ring[t % RING];
        if (r->kind == R_BLOCK) {
            const hostlog_block *b = &r->u.b;
            fprintf(l->f, "B %.3f %u %x %.9f %.4f %.6f %.6f %.6f %lld %.9f %.9f %.9f %d %d %d\n", r->ms, b->frames,
                    b->flags, b->pos, b->tempo, b->bar, b->loop_s, b->loop_e, (long long)b->steady, b->clock,
                    b->delta, b->expected, b->jump, b->nin, b->nout);
        } else if (r->kind == R_EVENT) {
            fprintf(l->f, "%c %.3f %u %s %d %d %.4f\n", r->ev, r->ms, r->u.e.time, r->on ? "on" : "off", r->ch,
                    r->key, r->u.e.vel);
        } else {
            fprintf(l->f, "A %.3f %s\n", r->ms, r->u.what);
        }
    }
    atomic_store_explicit(&l->tail, t, memory_order_release);
    uint32_t lost = atomic_exchange(&l->lost, 0);
    if (lost) fprintf(l->f, "# lost %u records\n", lost);
    fflush(l->f);
}

void hostlog_main(hostlog *l, const char *what, double a, double b, double c)
{
    if (!l) return;
    hostlog_flush(l);
    fprintf(l->f, "M %.3f %s %g %g %g\n", now_ms(l), what, a, b, c);
    fflush(l->f);
}

void hostlog_close(hostlog *l)
{
    if (!l) return;
    hostlog_main(l, "destroy", 0, 0, 0);
    fclose(l->f);
    free(l->ring);
    free(l);
}
