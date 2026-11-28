/* core_test: ядро STRUM без CLAP. Сценарии 1-34 из docs/ARCHITECTURE.md («Как тестировать»).
 * Ожидаемые моменты считаются своей копией формул (не через curve.c). Выход: 0 — всё прошло. */
#include "../../src/strum.h"
#include "../../src/clock.h"
#include "../../src/state.h"
#include "../../src/bankfile.h"
#include <io.h>
#include "../../src/hitring.h"
#include "mockup_chords.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Старое поле TIME 45 мс (до этапа 14) после загрузки, % окна — DECISIONS, этап 14. */
#define STRUM_TEST_OLD_TIME_45 19
#include <pthread.h>
#include <stdatomic.h>

#define SR 48000.0
static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------- сценарий: входные события в долях ---------- */
enum { EV_ON, EV_OFF, EV_PARAM, EV_FORGET, EV_SET };   /* EV_SET: значение между блоками, без события (окно, flush) */
typedef struct { double beat; int type, key; double value; int param; int host_order; } ev;
typedef struct { long long t; double beat; bool on; int key; float vel; bool thru, copy; } rec;

typedef struct {
    double tempo;
    const ev *evs; int nev;
    double total_beats;
    const int *blocks; int nblocks;   /* размеры блоков по кругу */
    double params[STRUM_NPARAMS]; bool set[STRUM_NPARAMS];
    const strum_bank *bank;           /* NULL — заводской */
    uint32_t seed;                    /* зерно humanize; 0 — зерно ядра по умолчанию */
    bool no_pos;                      /* транспорт стоит: позиции нет (Start как KEY) */
    double bar_len;                   /* длина такта, доли; 0 — 4/4 */
} scen;

static rec g_rec[8192]; static int g_nrec;
static strum_hit g_hits[8192]; static int g_nhits;   /* записи ударов для окна за прогон (этап 11) */
static int g_hit_runs, g_hit_bad, g_hit_ons;
static void check_hits_run(void);

static void scen_init(scen *s, double tempo, const ev *evs, int nev, double total)
{
    memset(s, 0, sizeof *s);
    s->tempo = tempo; s->evs = evs; s->nev = nev; s->total_beats = total;
    static const int b256[] = { 256 };
    s->blocks = b256; s->nblocks = 1;
}
static void scen_param(scen *s, int id, double v) { int i = strum_param_index((uint32_t)id); s->params[i] = v; s->set[i] = true; }

static long long beat_to_sample(double tempo, double b) { return (long long)floor(b * SR * 60.0 / tempo + 0.5); }

/* Гонит сценарий через strum_block, как это делает plugin.c (часы по позиции транспорта). */
static int run(const scen *sc)
{
    static strum st; strum_init(&st);
    for (int i = 0; i < STRUM_NPARAMS; ++i) if (sc->set[i]) st.params.v[i] = sc->params[i];
    if (sc->bank) st.bank = sc->bank;
    if (sc->seed) st.rng = sc->seed;
    strum_clock ck; clock_reset(&ck, SR);
    long long total = beat_to_sample(sc->tempo, sc->total_beats), at = 0;
    static strum_in in[256]; static strum_out out[4096];
    g_nrec = 0; g_nhits = 0;
    int ei = 0, bi = 0;
    /* события по сэмплу; при равном сэмпле — host_order */
    int order[256]; int n = sc->nev;
    for (int i = 0; i < n; ++i) order[i] = i;
    for (int i = 1; i < n; ++i) {
        int o = order[i], j = i;
        long long to = beat_to_sample(sc->tempo, sc->evs[o].beat);
        while (j > 0) {
            int p = order[j - 1]; long long tp = beat_to_sample(sc->tempo, sc->evs[p].beat);
            if (tp < to || (tp == to && sc->evs[p].host_order <= sc->evs[o].host_order)) break;
            order[j] = p; --j;
        }
        order[j] = o;
    }
    while (at < total) {
        int frames = sc->blocks[bi++ % sc->nblocks];
        double pos = at * sc->tempo / 60.0 / SR, bl = sc->bar_len > 0 ? sc->bar_len : 4;
        double start = clock_block(&ck, (uint32_t)frames, sc->tempo, !sc->no_pos, sc->no_pos ? 0 : pos,
                                   floor(pos / bl) * bl, bl);
        st.grid = clock_grid(&ck);
        int nin = 0;
        while (ei < n) {
            const ev *e = &sc->evs[order[ei]];
            long long t = beat_to_sample(sc->tempo, e->beat);
            if (t >= at + frames) break;
            if (e->type == EV_FORGET) { if (nin == 0) { strum_forget(&st); ei++; continue; } break; }
            if (e->type == EV_SET) {                    /* как plugin.c: pv → params на начале блока */
                if (nin == 0) { st.params.v[strum_param_index((uint32_t)e->param)] = e->value; ei++; continue; }
                break;
            }
            strum_in *x = &in[nin++]; memset(x, 0, sizeof *x);
            x->time = (uint32_t)(t - at);
            x->type = e->type == EV_ON ? STRUM_IN_NOTE_ON : e->type == EV_OFF ? STRUM_IN_NOTE_OFF : STRUM_IN_PARAM;
            x->ch = 0; x->key = (int16_t)e->key; x->vel = (float)e->value;
            x->param = strum_param_index((uint32_t)e->param); x->value = e->value;
            ei++;
        }
        int no = strum_block(&st, start, clock_samples_per_beat(&ck), sc->tempo, (uint32_t)frames, in, nin, out, 4096);
        for (int k = 0; k < no && g_nrec < 8192; ++k) {
            rec *r = &g_rec[g_nrec++];
            r->t = at + out[k].time; r->beat = out[k].beat; r->on = out[k].on; r->key = out[k].key; r->vel = out[k].vel; r->thru = out[k].thru; r->copy = out[k].copy;
        }
        for (int k = 0; k < st.nhit && g_nhits < 8192; ++k) g_hits[g_nhits++] = st.hit[k];
        if (st.nhit >= STRUM_MAX_HITS) { g_hit_bad++; printf("  записей ударов за блок %d: упёрлись в предел\n", st.nhit); }
        st.nhit = 0;
        at += frames;
    }
    for (int k = 0; k < st.nhit && g_nhits < 8192; ++k) g_hits[g_nhits++] = st.hit[k];   /* отмена от forget в конце */
    st.nhit = 0;
    check_hits_run();
    return g_nrec;
}

/* Этап 11: окно зажигает струну k удара в сэмпл at[k], ноту key[row[k]], если удар не отменён раньше (at < cancel).
 * Каждый прогон любого сценария: такие предсказанные note-on — ровно выходные note-on (высота и порядок; сэмпл ±1). */
typedef struct { long long t; int key; } hiton;
static int hiton_cmp(const void *a, const void *b)
{
    const hiton *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t ? 1 : x->key - y->key;
}
static void check_hits_run(void)
{
    static hiton want[8192], got[8192];
    int nw = 0, ng = 0, bad = 0;
    for (int i = 0; i < g_nhits; ++i) {
        const strum_hit *h = &g_hits[i];
        if (h->kind != STRUM_HIT_STROKE) continue;
        double cancel = INFINITY;
        for (int j = i + 1; j < g_nhits; ++j)
            if (g_hits[j].kind == STRUM_HIT_CANCEL && g_hits[j].id == h->id && g_hits[j].cancel < cancel) cancel = g_hits[j].cancel;
        for (int k = 0; k < h->m; ++k) {
            if (k > 0 && h->at[k] < h->at[k - 1]) bad++;                   /* струны — в порядке игры */
            if (h->row[k] >= h->n) { bad++; continue; }
            if (h->at[k] >= cancel || nw >= 8192) continue;
            want[nw].t = (long long)h->at[k]; want[nw].key = h->key[h->row[k]]; nw++;
        }
    }
    for (int i = 0; i < g_nrec && ng < 8192; ++i) if (g_rec[i].on && !g_rec[i].thru && !g_rec[i].copy) { got[ng].t = g_rec[i].t; got[ng].key = g_rec[i].key; ng++; }
    qsort(want, (size_t)nw, sizeof *want, hiton_cmp);
    qsort(got, (size_t)ng, sizeof *got, hiton_cmp);
    if (nw != ng) bad++;
    /* сэмпл записи считается при планировании удара, note-on — в своём блоке: округление может дать ±1 сэмпл */
    for (int i = 0; i < nw && i < ng; ++i) if (llabs(want[i].t - got[i].t) > 1 || want[i].key != got[i].key) {
        if (bad < 3 && g_hit_bad == 0) printf("  записи ударов: ждали %d в %lld, вышло %d в %lld\n", want[i].key, want[i].t, got[i].key, got[i].t);
        bad++;
    }
    g_hit_runs++; g_hit_ons += ng;
    if (bad) { g_hit_bad++; printf("  записи ударов не совпали с выходом: прогон %d (%d из записей, %d на выходе)\n", g_hit_runs, nw, ng); }
}

/* Каждой note-on — свой note-off; нет двойных note-on и лишних note-off; нет пар нулевой длины; в конце тихо. */
static void check_pairs(const char *what)
{
    int sounding[128] = { 0 }; long long on_at[128];
    int bad = 0;
    for (int i = 0; i < g_nrec; ++i) {
        rec *r = &g_rec[i];
        if (i > 0 && r->t < g_rec[i - 1].t) { bad++; printf("  %s: не по времени на %d\n", what, i); }
        if (r->on) {
            if (sounding[r->key]) { bad++; printf("  %s: двойной note-on %d t=%lld\n", what, r->key, r->t); }
            sounding[r->key] = 1; on_at[r->key] = r->t;
        } else {
            if (!sounding[r->key]) { bad++; printf("  %s: note-off без note-on %d t=%lld\n", what, r->key, r->t); }
            else if (on_at[r->key] == r->t) { bad++; printf("  %s: пара нулевой длины %d t=%lld\n", what, r->key, r->t); }
            sounding[r->key] = 0;
        }
    }
    for (int k = 0; k < 128; ++k) if (sounding[k]) { bad++; printf("  %s: висит %d\n", what, k); }
    CHECK(bad == 0, "%s: пары note-on/off (%d ошибок)", what, bad);
}

/* ---------- своя копия формул (независимая от curve.c) ---------- */
/* Заводские удары (слот 1): TIME % окна удара, SHAPE, START, END (этап 14). */
static const double STROKE[2][4] = { { 19, 20, 100, 81 }, { 13, 0, 108, 96 } };

/* Смещение k-й струны удара в долях: TIME/100 · W · x^(2^(SHAPE/100)), x = k/(N−1), окно W = 0.95 · lim (lim — доли
 * до следующего удара). От темпа не зависит: tempo оставлен для вызовов. */
/* Шаг по умолчанию (новый шаг, двойной щелчок): TIME 100 %, SHAPE 80 (этап 14). */
static const double STROKE_DEF[2][4] = { { 100, 80, 100, 81 }, { 100, 80, 108, 96 } };
static const double (*g_stk)[4] = STROKE;      /* чьи удары ждёт my_off / my_vel: заводские или по умолчанию */
static double my_off(int dir, int n, int k, double tempo, double lim)
{
    (void)tempo;
    double x = n > 1 ? (double)k / (n - 1) : 0;
    double o = g_stk[dir][0] / 100.0 * 0.95 * lim * pow(x, pow(2.0, g_stk[dir][1] / 100.0));
    return o < 0.95 * lim ? o : 0.95 * lim;
}
static int my_vel(int dir, int n, int k)
{
    double x = n > 1 ? (double)k / (n - 1) : 0;
    return (int)floor(g_stk[dir][2] + (g_stk[dir][3] - g_stk[dir][2]) * x + 0.5);
}

static int find_on(int key, long long t, int tol)
{
    for (int i = 0; i < g_nrec; ++i)
        if (g_rec[i].on && g_rec[i].key == key && llabs(g_rec[i].t - t) <= tol) return i;
    return -1;
}
/* Точка сетки, от которой идут удары: нажатие квантовано хостом в сэмпл, выход — ceil (как в strum.c). */
static double g_g0;
static long long g_last_on;     /* сэмпл последней струны последнего проверенного удара */
/* Ожидаемый удар: ноты keys[] (по высоте), направление, старт, lim — доли от старта до следующего удара. */
static void expect_stroke(const char *what, double tempo, const int *keys, int n, int dir, double start, double lim)
{
    for (int k = 0; k < n; ++k) {
        int key = keys[dir == STRUM_DOWN ? k : n - 1 - k];
        double spb = SR * 60.0 / tempo;
        double shift = floor(g_g0 * spb + 0.5) / spb - g_g0;
        double b = start + shift + my_off(dir, n, k, tempo, lim);
        long long t = (long long)ceil(b * spb);
        int i = find_on(key, t, 1);
        CHECK(i >= 0, "%s: удар %s в %.4f: нет note-on %d около %lld", what, dir ? "вверх" : "вниз", start, key, t);
        if (i >= 0) {
            int v = my_vel(dir, n, k);
            CHECK((int)floor(g_rec[i].vel * 127 + 0.5) == v, "%s: key %d велосити %d, ждали %d", what, key,
                  (int)floor(g_rec[i].vel * 127 + 0.5), v);
            g_last_on = g_rec[i].t;
        }
    }
}
static int count_on(double from, double to, double tempo)
{
    int c = 0;
    long long a = beat_to_sample(tempo, from), b = beat_to_sample(tempo, to);
    for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].t >= a && g_rec[i].t < b) c++;
    return c;
}

static const int CH5[] = { 48, 52, 55, 60, 64 };

static int chord_evs(ev *e, int n, const int *keys, int nk, double on, double off, int order)
{
    for (int i = 0; i < nk; ++i) {
        e[n++] = (ev){ on, EV_ON, keys[i], 0.8, 0, order };
        e[n++] = (ev){ off, EV_OFF, keys[i], 0, 0, order == 0 ? -1 : 1 };
    }
    return n;
}

/* Банки равны по полям (у strum_pattern есть выравнивание: memcmp не годится). */
static bool bank_eq(const strum_bank *a, const strum_bank *b)
{
    for (int s = 0; s < STRUM_SLOTS; ++s) {
        if (a->slot[s].len != b->slot[s].len) return false;
        for (int k = 0; k < STRUM_STEPS; ++k) {
            const strum_step *x = &a->slot[s].step[k], *y = &b->slot[s].step[k];
            if (x->type != y->type || x->str != y->str || x->st.time != y->st.time || x->st.shape != y->st.shape ||
                x->st.start != y->st.start || x->st.end != y->st.end || x->pick != y->pick || x->palm != y->palm ||
                memcmp(x->ord, y->ord, sizeof x->ord)) return false;
        }
    }
    return true;
}

/* ---------- сценарии ---------- */

static void test1(double window)
{
    char what[64]; snprintf(what, sizeof what, "сц.1 окно %.0f", window);
    printf("%s\n", what);
    ev e[16]; int n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    scen s; scen_init(&s, 70, e, n, 12);
    scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_CHORD_WINDOW, window);
    run(&s);
    double w = window / 1000.0 * 70 / 60;
    expect_stroke(what, 70, CH5, 5, STRUM_DOWN, 0 + w, 1 - w);
    expect_stroke(what, 70, CH5, 5, STRUM_UP,   1, 1);
    expect_stroke(what, 70, CH5, 5, STRUM_DOWN, 2, 1);
    expect_stroke(what, 70, CH5, 5, STRUM_UP,   3, 1);
    CHECK(count_on(0, 4, 70) == 20, "%s: note-on до 4-й доли %d, ждали 20", what, count_on(0, 4, 70));
    CHECK(count_on(4, 12, 70) == 0, "%s: повтор на 4-й доле и дальше: %d note-on", what, count_on(4, 12, 70));
    /* интервалы внутри удара вниз растут (SHAPE 20); последняя струна — через TIME 19 % окна (0.95 доли) */
    long long t[5]; for (int k = 0; k < 5; ++k) t[k] = g_rec[find_on(CH5[k], (long long)ceil((2 + my_off(0, 5, k, 70, 1)) * SR * 60 / 70), 1)].t;
    long long w19 = (long long)(0.19 * 0.95 * SR * 60 / 70);
    CHECK(llabs(t[4] - t[0] - w19) <= 1, "%s: разнос удара %lld сэмплов, ждали %lld", what, t[4] - t[0], w19);
    CHECK(t[1] - t[0] < t[2] - t[1] && t[2] - t[1] < t[3] - t[2] && t[3] - t[2] < t[4] - t[3], "%s: интервалы не растут", what);
    check_pairs(what);
}

static void test2(double window, int order)
{
    char what[64]; snprintf(what, sizeof what, "сц.2 окно %.0f порядок %s", window, order ? "on>off" : "off>on");
    printf("%s\n", what);
    static const int ONE[] = { 57 };
    ev e[32]; int n = 0;
    /* order 0: в общем сэмпле хост кладёт сначала off старого, потом on нового; order 1 — наоборот */
    n = chord_evs(e, n, CH5, 5, 0.0, 2.0, order ? 0 : 2);
    n = chord_evs(e, n, ONE, 1, 2.0, 4.0, order ? 0 : 2);
    static const int CH5B[] = { 50, 53, 57, 62, 65 };
    n = chord_evs(e, n, CH5B, 5, 4.0, 8.0, order ? 0 : 2);
    for (int i = 0; i < n; ++i) if (e[i].type == EV_OFF) e[i].host_order = order ? 1 : 0;
    scen s; scen_init(&s, 70, e, n, 12);
    scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_CHORD_WINDOW, window);
    run(&s);
    double w = window / 1000.0 * 70 / 60;
    for (int k = 0; k < 16; ++k) {
        double b = k * 0.5;
        const int *keys = b < 2 ? CH5 : b < 4 ? ONE : CH5B; int nk = b < 2 ? 5 : b < 4 ? 1 : 5;
        bool first = k == 0 || k == 4 || k == 8;
        g_g0 = b < 2 ? 0 : b < 4 ? 2 : 4;
        int dir = (k % 2) ? STRUM_UP : STRUM_DOWN;
        expect_stroke(what, 70, keys, nk, dir, b + (first ? w : 0), 0.5 - (first ? w : 0));
    }
    CHECK(g_nrec == 2 * (4 * 5 + 4 * 1 + 8 * 5), "%s: событий %d, ждали %d", what, g_nrec, 2 * 64);
    if (getenv("DUMP")) for (int i = 0; i < g_nrec; ++i) printf("    %s %d %.7f %lld\n", g_rec[i].on ? "on " : "off", g_rec[i].key, g_rec[i].beat, g_rec[i].t);
    check_pairs(what);
}

static void test3(int release_stops)
{
    g_g0 = 0;
    char what[64]; snprintf(what, sizeof what, "сц.3 Release Stops %s", release_stops ? "вкл" : "выкл");
    printf("%s\n", what);
    /* аккорд отпущен посреди удара вниз: между третьей и четвёртой струной */
    double rel = (my_off(0, 5, 2, 70, 1) + my_off(0, 5, 3, 70, 1)) / 2;
    ev e[16]; int n = chord_evs(e, 0, CH5, 5, 0.0, rel, 0);
    scen s; scen_init(&s, 70, e, n, 8);
    scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_RELEASE_STOPS, release_stops);
    run(&s);
    int played = 0;
    for (int k = 0; k < 5; ++k) if (my_off(0, 5, k, 70, 1) < rel) played++;
    int want = release_stops ? played : 5;
    CHECK(played == 3, "%s: сценарий: до отпускания должны успеть 3 струны, а не %d", what, played);
    CHECK(count_on(0, 8, 70) == want, "%s: note-on %d, ждали %d", what, count_on(0, 8, 70), want);
    if (!release_stops) expect_stroke(what, 70, CH5, 5, STRUM_DOWN, 0, 1);
    CHECK(count_on(1 - 0.001, 8, 70) == 0, "%s: удар вверх прозвучал", what);
    check_pairs(what);
}

static void test4(void)
{
    printf("сц.4 стоп и forget посреди удара\n");
    ev e[16]; int n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    double tforget = (my_off(0, 5, 2, 70, 1) + my_off(0, 5, 3, 70, 1)) / 2;   /* посреди удара вниз: 3 струны сыграны */
    e[n++] = (ev){ tforget, EV_FORGET, 0, 0, 0, 0 };
    scen s; scen_init(&s, 70, e, n, 8);
    scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4);
    run(&s);
    long long tf = beat_to_sample(70, tforget);
    long long bstart = tf / 256 * 256;
    int after = 0, offs = 0, before = 0;
    for (int i = 0; i < g_nrec; ++i) {
        if (g_rec[i].t >= bstart && g_rec[i].on) after++;
        if (g_rec[i].t < bstart && g_rec[i].on) before++;
        if (g_rec[i].t == bstart && !g_rec[i].on) offs++;
    }
    CHECK(after == 0, "сц.4: note-on после forget: %d", after);
    CHECK(before == 3 && offs == before, "сц.4: note-off на сэмпле 0 блока после forget: %d, ждали %d (прозвучало 3)", offs, before);
    check_pairs("сц.4");
}

static void test5(void)
{
    printf("сц.5 параметры и сохранение\n");
    strum_params p; strum_params_defaults(&p);
    static const uint32_t ids[STRUM_NPARAMS] = { 1, 10, 11, 12, 13, 14, 15, 26, 17, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28, 29, 30 };
    static const double def[STRUM_NPARAMS] = { 2, 1, 0, 1.0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    for (int i = 0; i < STRUM_NPARAMS; ++i) {
        CHECK(p.v[i] == def[i], "дефолт id %u = %g, ждали %g", ids[i], p.v[i], def[i]);
        CHECK(strum_param_def_at(i)->id == ids[i], "id по индексу %d: %u, ждали %u", i, strum_param_def_at(i)->id, ids[i]);
        CHECK(strum_param_index(ids[i]) == i, "индекс id %u", ids[i]);
    }
    for (uint32_t id = 2; id <= 9; ++id) CHECK(strum_param_index(id) == -1, "id %u этапа 1 остался", id);
    CHECK(strum_param_index(16) == -1, "id 16 (Hum T в мс) остался");
    CHECK(strum_param_index(31) == -1 && strum_param_index(0) == -1, "неизвестный id");
    {   /* Start (этап 6): список KEY, 1/16, 1/8, 1/4, BAR; текст туда и обратно */
        char b[32]; double v = -1;
        strum_param_to_text(STRUM_I_START, 4, b, sizeof b);
        CHECK(!strcmp(b, "BAR") && strum_param_clamp(STRUM_I_START, 7) == 4, "Start: текст %s", b);
        CHECK(strum_param_from_text(STRUM_I_START, "1/8", &v) && v == 2, "Start из текста 1/8: %g", v);
        CHECK(strum_param_from_text(STRUM_I_START, "1/16", &v) && v == 1, "Start из текста 1/16: %g", v);
    }
    CHECK(strum_param_clamp(STRUM_I_SWING, 101) == 100 && strum_param_clamp(STRUM_I_HUM_T, 21) == 20 &&
          strum_param_clamp(STRUM_I_HUM_V, -1) == 0 && strum_param_clamp(STRUM_I_FOLLOW, 150) == 100, "обрезка живого удара");
    CHECK(strum_param_clamp(STRUM_I_SLOT, 9) == 7 && strum_param_clamp(STRUM_I_SLOT, 2.4) == 2, "обрезка Slot");
    CHECK(strum_param_def_at(STRUM_NPARAMS) == NULL, "таблица длиннее %d", STRUM_NPARAMS);
    CHECK(strum_param_clamp(STRUM_I_DIVISION, 7) == 6 && strum_param_clamp(STRUM_I_DIVISION, 1.6) == 2, "обрезка Division");
    CHECK(strum_param_clamp(STRUM_I_GATE, 0) == 0.05 && strum_param_clamp(STRUM_I_GATE, 9) == 4, "обрезка Gate");
    CHECK(strum_param_clamp(STRUM_I_RELEASE_STOPS, 0.4) == 0, "обрезка Release Stops");
    CHECK(strum_param_clamp(STRUM_I_CHORD_CHANGE, 0.6) == 1 && strum_param_clamp(STRUM_I_CHORD_CHANGE, 5) == 1, "обрезка Chord Change");
    CHECK(fabs(strum_division_loop(5) - 2.0 / 3) < 1e-12 && strum_division_loop(4) == 0.25, "длины Division");
    char buf[32]; double v;
    strum_param_to_text(STRUM_I_DIVISION, 6, buf, sizeof buf); CHECK(!strcmp(buf, "1/8T"), "текст Division: %s", buf);
    CHECK(strum_param_from_text(STRUM_I_DIVISION, "1/4T", &v) && v == 5, "из текста 1/4T");
    CHECK(strum_param_from_text(STRUM_I_DIVISION, "1/16", &v) && v == 4, "из текста 1/16");
    CHECK(strum_param_from_text(STRUM_I_DIVISION, "1/1", &v) && v == 0, "из текста 1/1");
    CHECK(!strum_param_from_text(STRUM_I_DIVISION, "1/3", &v), "из текста 1/3 — нет");
    CHECK(strum_param_from_text(STRUM_I_CHORD_WINDOW, "12.5 ms", &v) && v == 12.5, "из текста Chord Window");
    strum_param_to_text(STRUM_I_CHORD_CHANGE, 0, buf, sizeof buf); CHECK(!strcmp(buf, "Restart"), "текст Chord Change 0: %s", buf);
    strum_param_to_text(STRUM_I_CHORD_CHANGE, 1, buf, sizeof buf); CHECK(!strcmp(buf, "Continue"), "текст Chord Change 1: %s", buf);
    CHECK(strum_param_from_text(STRUM_I_CHORD_CHANGE, "Continue", &v) && v == 1, "из текста Continue");
    CHECK(strum_param_from_text(STRUM_I_CHORD_CHANGE, "Restart", &v) && v == 0, "из текста Restart");
    CHECK(!strum_param_from_text(STRUM_I_CHORD_CHANGE, "x", &v), "из текста x — нет");
    strum_param_to_text(STRUM_I_SLOT, 5, buf, sizeof buf); CHECK(!strcmp(buf, "6"), "текст Slot 5: %s", buf);
    CHECK(strum_param_from_text(STRUM_I_SLOT, "8", &v) && v == 7, "из текста Slot 8");
    CHECK(!strum_param_from_text(STRUM_I_SLOT, "9", &v) && !strum_param_from_text(STRUM_I_SLOT, "12", &v), "из текста Slot 9, 12 — нет");
    /* генератор аккордов (этап 7): списки макета v4 */
    static const struct { int i; double v; const char *t; } gt[] = {
        { STRUM_I_CHORD_MODE, 0, "OFF" }, { STRUM_I_CHORD_MODE, 2, "SCALE" }, { STRUM_I_CHORD_TYPE, 0, "MAJ" },
        { STRUM_I_CHORD_TYPE, 3, "MAJ7" }, { STRUM_I_CHORD_TYPE, 9, "ADD9" }, { STRUM_I_CHORD_TYPE, 10, "5" },
        { STRUM_I_KEY, 1, "C#" }, { STRUM_I_KEY, 11, "B" }, { STRUM_I_SCALE, 1, "MIN" }, { STRUM_I_VOICE, 1, "PIANO" },
        { STRUM_I_VOICE_INPUT, 0, "AS PLAYED" }, { STRUM_I_VOICE_INPUT, 1, "VOICED" },
    };
    for (int i = 0; i < (int)(sizeof gt / sizeof gt[0]); ++i) {
        strum_param_to_text(gt[i].i, gt[i].v, buf, sizeof buf);
        CHECK(!strcmp(buf, gt[i].t), "текст %s %g: %s", strum_param_def_at(gt[i].i)->name, gt[i].v, buf);
        CHECK(strum_param_from_text(gt[i].i, gt[i].t, &v) && v == gt[i].v, "из текста %s", gt[i].t);
    }
    CHECK(strum_param_from_text(STRUM_I_CHORD_TYPE, "maj7", &v) && v == 3 && strum_param_from_text(STRUM_I_KEY, "c", &v) &&
          v == 0 && !strum_param_from_text(STRUM_I_KEY, "H", &v) && !strum_param_from_text(STRUM_I_VOICE, "1", &v) &&
          strum_param_from_text(STRUM_I_CHORD_TYPE, "5", &v) && v == 10, "из текста: имя без учёта регистра; H и номер — нет");
    CHECK(strum_param_clamp(STRUM_I_CHORD_TYPE, 11) == 10 && strum_param_clamp(STRUM_I_KEY, 12) == 11 &&
          strum_param_clamp(STRUM_I_CHORD_MODE, -1) == 0, "обрезка генератора");

    /* круг сохранения с крайними значениями */
    p.v[STRUM_I_DIVISION] = 6; p.v[STRUM_I_RELEASE_STOPS] = 0; p.v[STRUM_I_GATE] = 0.05;
    p.v[STRUM_I_CHORD_WINDOW] = 50; p.v[STRUM_I_CHORD_CHANGE] = 1; p.v[STRUM_I_SLOT] = 5;
    p.v[STRUM_I_CHORD_MODE] = 2; p.v[STRUM_I_CHORD_TYPE] = 10; p.v[STRUM_I_KEY] = 11; p.v[STRUM_I_SCALE] = 1;
    p.v[STRUM_I_VOICE] = 1; p.v[STRUM_I_VOICE_INPUT] = 1;
    static strum_bank bk, bk2;
    bk = strum_factory_bank;
    static uint8_t b[STRUM_STATE_MAX_BYTES]; size_t len = strum_state_save(&p, &bk, b, sizeof b);
    strum_params q; strum_params_defaults(&q);
    CHECK(len > 0 && strum_state_load(&q, &bk2, b, len) && !memcmp(&p, &q, sizeof p), "круг сохранения");
    /* неизвестный id и лишний блок */
    static uint8_t c[STRUM_STATE_MAX_BYTES + 100]; memcpy(c, b, len);
    size_t at = len;
    uint32_t extra[] = { 99, 4, 0xdeadbeef };              /* блок 99 длины 4 */
    memcpy(c + at, extra, 12); at += 12;
    /* PARAMS с неизвестным id 50 и значением вне диапазона у id 12 */
    uint32_t hdr[3] = { 1, 4 + 2 * 12, 2 }; memcpy(c + at, hdr, 12); at += 12;
    uint32_t id50 = 50; double v50 = 3; memcpy(c + at, &id50, 4); memcpy(c + at + 4, &v50, 8); at += 12;
    uint32_t id12 = 12; double v12 = 500; memcpy(c + at, &id12, 4); memcpy(c + at + 4, &v12, 8); at += 12;
    strum_params r; strum_params_defaults(&r);
    CHECK(strum_state_load(&r, &bk2, c, at), "чтение с лишним блоком");
    CHECK(r.v[STRUM_I_GATE] == 4, "значение вне диапазона обрезано: %g", r.v[STRUM_I_GATE]);
    CHECK(r.v[STRUM_I_DIVISION] == 6, "второй PARAMS без id 1 не трогает его: %g", r.v[STRUM_I_DIVISION]);
    /* повреждённый: длина блока больше остатка */
    strum_params z = p; static uint8_t d[STRUM_STATE_MAX_BYTES]; memcpy(d, b, len); d[12] = 0xff;
    CHECK(!strum_state_load(&z, &bk2, d, len) && !memcmp(&z, &p, sizeof p), "повреждённый отвергнут");
    CHECK(!strum_state_load(&z, &bk2, (const uint8_t *)"XXXX", 4), "чужой файл отвергнут");
    /* пустой PARAMS: все дефолты */
    uint8_t e[20] = { 'S','T','R','M', 1,0,0,0, 1,0,0,0, 4,0,0,0, 0,0,0,0 };
    CHECK(strum_state_load(&z, &bk2, e, 20) && z.v[STRUM_I_DIVISION] == 2 && z.v[STRUM_I_RELEASE_STOPS] == 1, "пустой PARAMS — дефолты");

    /* состояние этапа 1: версия 1, PARAMS с id 1-12 по порядку; id 2-9 пропускаются, 13 — дефолт */
    static const double old[12] = { 5, -100, 50, 127, 0, 64, 1, 30, -30, 0, 20, 3 };
    uint8_t o[20 + 12 * 12];
    memcpy(o, "STRM", 4);
    uint32_t h1[4] = { 1, 1, 4 + 12 * 12, 12 }; memcpy(o + 4, h1, 16);
    for (int i = 0; i < 12; ++i) { uint32_t id = (uint32_t)(i + 1); memcpy(o + 20 + i * 12, &id, 4); memcpy(o + 24 + i * 12, &old[i], 8); }
    strum_params y; strum_params_defaults(&y); y.v[STRUM_I_CHORD_CHANGE] = 1;
    bk2.slot[0].len = 5;
    CHECK(strum_state_load(&y, &bk2, o, sizeof o), "состояние этапа 1 читается");
    CHECK(bank_eq(&bk2, &strum_factory_bank), "состояние без BANK — заводской банк");
    CHECK(y.v[STRUM_I_DIVISION] == 5 && y.v[STRUM_I_RELEASE_STOPS] == 0 && y.v[STRUM_I_CHORD_WINDOW] == 20 &&
          y.v[STRUM_I_GATE] == 3 && y.v[STRUM_I_CHORD_CHANGE] == 0 && y.v[STRUM_I_SLOT] == 0,
          "состояние этапа 1: %g %g %g %g %g %g", y.v[0], y.v[1], y.v[2], y.v[3], y.v[4], y.v[5]);
    CHECK(strum_state_save(&y, &bk, b, sizeof b) == STRUM_STATE_MAX_BYTES - STRUM_STATE_VIEW_BYTES, "сохранение: %d пар и банк", STRUM_NPARAMS);
    CHECK(strum_state_save(&y, &bk, b, STRUM_STATE_MAX_BYTES - STRUM_STATE_VIEW_BYTES - 1) == 0, "мало места — 0");

    /* блок VIEW (этап 8): круг, без блока — по умолчанию, вне диапазона — к краю */
    strum_view vw = { STRUM_TAB_FEEL, 11, 0 }, vr;
    len = strum_state_save_view(&p, &bk, &vw, b, sizeof b);
    CHECK(len == STRUM_STATE_MAX_BYTES, "сохранение с VIEW: %d байт", (int)len);
    CHECK(strum_state_load_view(&q, &bk2, &vr, b, len) && !memcmp(&vw, &vr, sizeof vw) && !memcmp(&p, &q, sizeof p) &&
          bank_eq(&bk2, &bk), "круг VIEW");
    CHECK(strum_state_load(&q, &bk2, b, len), "VIEW не мешает чтению без вида");
    len = strum_state_save(&p, &bk, b, sizeof b);
    CHECK(strum_state_load_view(&q, &bk2, &vr, b, len) && vr.tab == STRUM_TAB_STROKE && vr.sel == 0 && vr.link == 1,
          "нет VIEW — вид по умолчанию");
    uint8_t vb[8 + 12 + 24];
    memcpy(vb, "STRM", 4);
    uint32_t vh[4] = { 1, 2, 4 + 24, 2 }; memcpy(vb + 4, vh, 16);
    uint32_t f2 = STRUM_VF_SEL; double v2 = 40; memcpy(vb + 20, &f2, 4); memcpy(vb + 24, &v2, 8);
    uint32_t f9 = 9; double v9 = 1; memcpy(vb + 32, &f9, 4); memcpy(vb + 36, &v9, 8);
    CHECK(strum_state_load_view(&q, &bk2, &vr, vb, sizeof vb) && vr.sel == 15 && vr.tab == STRUM_TAB_STROKE,
          "VIEW: шаг 40 → 15, неизвестное поле пропущено");
}

/* Раскладка шага (этап 8): та же функция, что играет ядро, — окно рисует ею ленту. Струны и порядок по STR. */
static void test_layout(void)
{
    printf("сц.L раскладка шага\n");
    int str[6]; double off[6], len; float vel[6];
    strum_step d = strum_step_default(STRUM_STEP_D), u = strum_step_default(STRUM_STEP_U);
    strum_step x = strum_step_default(STRUM_STEP_X), r = strum_step_default(STRUM_STEP_REST);
    double bpms = 120 / 60000.0;
    int m = strum_step_layout(&d, 6, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(m == 6 && str[0] == 0 && str[5] == 5 && off[0] == 0 && fabs(off[5] - 0.475) < 1e-12 && len == 0.5 &&
          vel[0] == 100 && vel[5] == 81, "вниз: 6 струн снизу вверх, TIME 100 %% — последняя на краю окна");
    CHECK(fabs(off[2] - 0.475 * pow(0.4, pow(2.0, 0.8))) < 1e-12, "вниз: SHAPE 80 по умолчанию: %g", off[2]);
    m = strum_step_layout(&u, 6, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(m == 6 && str[0] == 5 && str[5] == 0, "вверх: сверху вниз");
    u.str = STRUM_STR_HIGH;
    m = strum_step_layout(&u, 6, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(m == 3 && str[0] == 5 && str[2] == 3, "вверх HIGH: 5, 4, 3");
    d.str = STRUM_STR_LOW;
    m = strum_step_layout(&d, 3, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(m == 3, "LOW на аккорде из 3 — все");
    m = strum_step_layout(&x, 6, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(m == 6 && fabs(len - 35 * bpms) < 1e-12 && vel[3] == 70, "глушение: 35 мс, одна сила");
    CHECK(strum_step_layout(&r, 6, bpms, 0.475, 0.5, NULL, NULL, str, off, vel, &len) == 0, "пауза — 0 струн");
    d = strum_step_default(STRUM_STEP_D); d.st.time = 50;
    m = strum_step_layout(&d, 6, bpms, 0.2, 0.5, NULL, NULL, str, off, vel, &len);
    CHECK(fabs(off[5] - 0.1) < 1e-12, "TIME 50 %% — последняя струна посреди окна: %g", off[5]);
    /* разброс не выводит струну за окно и раньше старта удара */
    uint32_t seed = 3; strum_feel f = { 0, 20, 0, &seed };
    d.st.time = 100;
    bool in = true;
    for (int i = 0; i < 200; ++i) {
        strum_step_layout(&d, 6, bpms, 0.2, 0.5, &f, NULL, str, off, vel, &len);
        for (int k = 0; k < 6; ++k) if (off[k] < 0 || off[k] > 0.2) in = false;
    }
    CHECK(in, "HUM T 20 %%, TIME 100 %%: струны в окне удара");
}

static void test6(void)
{
    printf("сц.6 та же высота подряд, Gate 4\n");
    static const int CH3[] = { 48, 55, 60 };
    ev e[8]; int n = chord_evs(e, 0, CH3, 3, 0.0, 8.0, 0);
    scen s; scen_init(&s, 70, e, n, 16);
    scen_param(&s, STRUM_P_DIVISION, 3); scen_param(&s, STRUM_P_GATE, 4);
    run(&s);
    int retrig = 0;
    for (int i = 1; i < g_nrec; ++i)
        if (g_rec[i].on) {
            for (int j = i - 1; j >= 0 && g_rec[j].t == g_rec[i].t; --j)
                if (!g_rec[j].on && g_rec[j].key == g_rec[i].key) { retrig++; break; }
        }
    CHECK(count_on(0, 8, 70) == 32 * 3, "сц.6: note-on %d, ждали 96", count_on(0, 8, 70));
    CHECK(retrig >= 90, "сц.6: note-off перед повторным note-on: %d", retrig);
    check_pairs("сц.6");
}

/* сц.7: разные блоки — те же события */
typedef struct { int n; rec r[8192]; } capture;
static capture cap_ref;
static void compare_blocks(const char *what, scen *s)
{
    static const int sizes[][6] = { { 1 }, { 64 }, { 256 }, { 4096 }, { 100, 1, 4096, 33, 512, 7 } };
    static const int counts[] = { 1, 1, 1, 1, 6 };
    for (int v = 0; v < 5; ++v) {
        s->blocks = sizes[v]; s->nblocks = counts[v];
        run(s);
        if (v == 0) { cap_ref.n = g_nrec; memcpy(cap_ref.r, g_rec, sizeof(rec) * g_nrec); continue; }
        bool same = g_nrec == cap_ref.n; long long worst = 0;
        for (int i = 0; same && i < g_nrec; ++i) {
            if (g_rec[i].on != cap_ref.r[i].on || g_rec[i].key != cap_ref.r[i].key) same = false;
            long long d = llabs(g_rec[i].t - cap_ref.r[i].t); if (d > worst) worst = d;
        }
        CHECK(same && worst <= 1, "%s: блоки вариант %d: число/порядок %s, худшее расхождение %lld", what, v,
              same ? "ok" : "НЕ совпали", worst);
        char w2[80]; snprintf(w2, sizeof w2, "%s блоки %d", what, v); check_pairs(w2);
    }
}
static void test7(void)
{
    printf("сц.7 блоки 1, 64, 256, 4096, переменные\n");
    ev e[40]; int n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    scen s; scen_init(&s, 70, e, n, 12); scen_param(&s, STRUM_P_DIVISION, 1);
    compare_blocks("сц.1", &s);
    static const int ONE[] = { 57 }; static const int CH5B[] = { 50, 53, 57, 62, 65 };
    n = chord_evs(e, 0, CH5, 5, 0.0, 2.0, 0); n = chord_evs(e, n, ONE, 1, 2.0, 4.0, 0); n = chord_evs(e, n, CH5B, 5, 4.0, 8.0, 0);
    scen_init(&s, 70, e, n, 12); scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_CHORD_WINDOW, 10);
    compare_blocks("сц.2", &s);
    static const int CH3[] = { 48, 55, 60 };
    n = chord_evs(e, 0, CH3, 3, 0.0, 8.0, 0);
    scen_init(&s, 70, e, n, 16); scen_param(&s, STRUM_P_DIVISION, 6); scen_param(&s, STRUM_P_GATE, 4);
    compare_blocks("сц.6 1/8T", &s);
}

static void test10(void)
{
    printf("сц.10 одна нота отпущена посреди цикла\n");
    static const int CH3[] = { 48, 55, 60 }, CH2[] = { 48, 55 };
    ev e[8]; int n = 0;
    e[n++] = (ev){ 0, EV_ON, 48, .8, 0, 0 }; e[n++] = (ev){ 0, EV_ON, 55, .8, 0, 0 }; e[n++] = (ev){ 0, EV_ON, 60, .8, 0, 0 };
    e[n++] = (ev){ 2.25, EV_OFF, 60, 0, 0, 0 };
    e[n++] = (ev){ 4, EV_OFF, 48, 0, 0, 0 }; e[n++] = (ev){ 4, EV_OFF, 55, 0, 0, 0 };
    scen s; scen_init(&s, 70, e, n, 8); scen_param(&s, STRUM_P_DIVISION, 2);
    run(&s);
    for (int k = 0; k < 8; ++k) {
        double b = k * 0.5; int dir = k % 2;
        if (b < 2.25) expect_stroke("сц.10", 70, CH3, 3, dir, b, 0.5);
        else          expect_stroke("сц.10", 70, CH2, 2, dir, b, 0.5);
    }
    int n60 = 0; for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].key == 60 && g_rec[i].t >= beat_to_sample(70, 2.25)) n60++;
    CHECK(n60 == 0, "сц.10: отпущенная 60 играет: %d", n60);
    CHECK(count_on(4, 8, 70) == 0, "сц.10: после последней ноты удары идут");
    check_pairs("сц.10");
}

/* Длина ноты key, взятой в сэмпле t (note-off − note-on), или −1. */
static long long dur_of(int key, long long t)
{
    for (int i = 0; i < g_nrec; ++i)
        if (g_rec[i].on && g_rec[i].key == key && llabs(g_rec[i].t - t) <= 1)
            for (int j = i + 1; j < g_nrec; ++j)
                if (!g_rec[j].on && g_rec[j].key == key) return g_rec[j].t - g_rec[i].t;
    return -1;
}

static void test11(void)
{
    printf("сц.11 смена Division и Gate посреди цикла\n");
    ev e[16]; int n = chord_evs(e, 0, CH5, 5, 0.0, 6.0, 0);
    e[n++] = (ev){ 1.25, EV_PARAM, 0, 3, STRUM_P_DIVISION, 0 };    /* 1/4 → 1/8 посреди удара вверх 1.0 */
    e[n++] = (ev){ 1.76, EV_PARAM, 0, 0.5, STRUM_P_GATE, 0 };      /* посреди удара вниз 1.75 */
    e[n++] = (ev){ 2.75, EV_PARAM, 0, 0.25, STRUM_P_GATE, 0 };     /* ровно в сэмпле старта удара вниз */
    scen s; scen_init(&s, 70, e, n, 8); scen_param(&s, STRUM_P_DIVISION, 2);
    run(&s);
    /* 0 D, .5 U, 1 D (step .5); 1.5 U (интервал по старту 1.0 — старый .5); дальше step .25 */
    expect_stroke("сц.11", 70, CH5, 5, STRUM_DOWN, 1.0, 0.5);
    expect_stroke("сц.11", 70, CH5, 5, STRUM_UP,   1.5, 0.25);
    expect_stroke("сц.11", 70, CH5, 5, STRUM_DOWN, 1.75, 0.25);
    expect_stroke("сц.11", 70, CH5, 5, STRUM_UP,   2.0, 0.25);
    expect_stroke("сц.11", 70, CH5, 5, STRUM_DOWN, 2.25, 0.25);
    expect_stroke("сц.11", 70, CH5, 5, STRUM_DOWN, 2.75, 0.25);
    CHECK(count_on(1.0, 1.5 - 1e-6, 70) == 5, "сц.11: удар вверх раньше 1.5 (интервал не по старту)");
    /* Gate берётся на старте удара: первая струна (48) ударов вниз 1.75, 2.25, 2.75 */
    double spb = SR * 60 / 70;
    long long d1 = dur_of(48, (long long)ceil(1.75 * spb)), d2 = dur_of(48, (long long)ceil(2.25 * spb)),
              d3 = dur_of(48, (long long)ceil(2.75 * spb));
    CHECK(llabs(d1 - (long long)(0.25 * spb)) <= 1, "сц.11: начатый удар сменил Gate: %lld", d1);
    CHECK(llabs(d2 - (long long)(0.125 * spb)) <= 1, "сц.11: Gate 0.5 не применился: %lld", d2);
    CHECK(llabs(d3 - (long long)(0.0625 * spb)) <= 1, "сц.11: Gate в сэмпле старта не действует: %lld", d3);
    check_pairs("сц.11");
}

static void test12(void)
{
    printf("сц.12 нота нулевой длины; note-on с velocity 0\n");
    ev e[16]; int n = 0;
    e[n++] = (ev){ 0, EV_ON, 70, .8, 0, 0 }; e[n++] = (ev){ 0, EV_OFF, 70, 0, 0, 1 };   /* нулевая длина */
    e[n++] = (ev){ 1, EV_ON, 60, 0.0, 0, 0 }; e[n++] = (ev){ 1, EV_ON, 64, 0.8, 0, 0 };  /* 60 с velocity 0 */
    e[n++] = (ev){ 2, EV_OFF, 60, 0, 0, 0 }; e[n++] = (ev){ 2, EV_OFF, 64, 0, 0, 0 };
    e[n++] = (ev){ 3, EV_OFF, 72, 0, 0, 0 }; e[n++] = (ev){ 3, EV_ON, 72, .8, 0, 1 };   /* нулевая длина, хост: off раньше on */
    scen s; scen_init(&s, 70, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 2);
    run(&s);
    static const int K[] = { 60, 64 };
    g_g0 = 1;
    expect_stroke("сц.12", 70, K, 2, STRUM_DOWN, 1, 0.5);
    expect_stroke("сц.12", 70, K, 2, STRUM_UP, 1.5, 0.5);
    int n70 = 0; for (int i = 0; i < g_nrec; ++i) if (g_rec[i].key == 70 || g_rec[i].key == 72) n70++;
    CHECK(n70 == 0, "сц.12: нота нулевой длины (оба порядка хоста) сыграна/зависла: %d", n70);
    CHECK(count_on(2, 6, 70) == 0, "сц.12: удары после отпускания");
    check_pairs("сц.12");
}

/* Легато внахлёст: новый аккорд нажат раньше, чем отпущен старый — сетка продолжается, удар берёт всё, что держится */
static void test13(void)
{
    printf("сц.13 легато внахлёст: сетка не перезапускается\n");
    static const int A[] = { 48, 52, 55 }, B[] = { 53, 57, 60 }, AB[] = { 48, 52, 53, 55, 57, 60 };
    ev e[16]; int n = 0;
    for (int i = 0; i < 3; ++i) { e[n++] = (ev){ 0, EV_ON, A[i], .8, 0, 0 }; e[n++] = (ev){ 2.25, EV_OFF, A[i], 0, 0, 0 }; }
    for (int i = 0; i < 3; ++i) { e[n++] = (ev){ 1.75, EV_ON, B[i], .8, 0, 0 }; e[n++] = (ev){ 4, EV_OFF, B[i], 0, 0, 0 }; }
    scen s; scen_init(&s, 70, e, n, 8); scen_param(&s, STRUM_P_DIVISION, 1);
    run(&s);
    g_g0 = 0;
    expect_stroke("сц.13", 70, A, 3, STRUM_DOWN, 0, 1);
    expect_stroke("сц.13", 70, A, 3, STRUM_UP, 1, 1);
    expect_stroke("сц.13", 70, AB, 6, STRUM_DOWN, 2, 1);
    expect_stroke("сц.13", 70, B, 3, STRUM_UP, 3, 1);
    CHECK(count_on(0, 8, 70) == 15, "сц.13: note-on %d, ждали 15 (3+3+6+3)", count_on(0, 8, 70));
    check_pairs("сц.13");
}

/* ---------- сценарии 8-9: хост с картой темпа, лупом, стопом (этап 2) ----------
 * Хост ведётся по сэмплам: pos[s] — позиция транспорта в сэмпле s. Темп блока, который видит плагин, — темп в
 * начале блока. Два способа хода позиции: MID — темп меняется в своём сэмпле (внутри блока), EDGE — темп
 * блока держится до его конца (как VST3: один темп на блок). Ноты приходят в сэмпл, ближайший к своей доле. */
#define HMAX 2000000
static double h_pos[HMAX]; static bool h_play[HMAX];
typedef struct { double beat, from, to; } tseg;          /* с доли beat: темп from → to линейно до следующего */
typedef struct {
    const tseg *seg; int nseg;
    bool  edge;                     /* темп меняется только на границе блока */
    double loop_s, loop_e;          /* луп (loop_e > loop_s) */
    long long stop_from, stop_to;   /* транспорт стоит на [stop_from, stop_to) */
    double start_pos;               /* позиция после стопа (старт с середины) */
    long long jump_at; double jump_to;   /* перескок вперёд в сэмпле jump_at */
    long long total;
    const int *blocks; int nblocks;
    int start;                      /* Start (этап 6) */
    int jitter;                     /* позиция блока ± столько сэмплов (как Live на стыке блоков, этап 21) */
} hostsc;

static double tempo_of(const hostsc *h, double b)
{
    int i = 0;
    while (i + 1 < h->nseg && h->seg[i + 1].beat <= b) ++i;
    const tseg *s = &h->seg[i];
    if (i + 1 < h->nseg && s->from != s->to)
        return s->from + (s->to - s->from) * (b - s->beat) / (h->seg[i + 1].beat - s->beat);
    return s->from;
}

/* Позиция транспорта по сэмплам и блоки */
static int h_blk_at[65536], h_blk_n;
static void host_build(const hostsc *h)
{
    double pos = 0, blk_tempo = tempo_of(h, 0);
    long long at = 0; int bi = 0; h_blk_n = 0;
    long long next_blk = 0;
    for (long long s = 0; s < h->total; ++s) {
        /* Live режет блок перед перескоком (стык лупа, щелчок по таймлайну): перескок — на границе блока */
        bool cut = (s == h->jump_at) ||
                   (s > 0 && h->loop_e > h->loop_s && h_pos[s - 1] + (h->edge ? blk_tempo : tempo_of(h, h_pos[s - 1])) / 60.0 / SR >= h->loop_e);
        if (cut && s != next_blk) next_blk = s;
        if (s == next_blk) {
            h_blk_at[h_blk_n++] = (int)s;
            next_blk = s + h->blocks[bi++ % h->nblocks];
            blk_tempo = tempo_of(h, pos);
        }
        bool play = !(s >= h->stop_from && s < h->stop_to);
        if (s == h->stop_to && h->stop_to > h->stop_from) pos = h->start_pos;
        if (s == h->jump_at) pos = h->jump_to;
        h_pos[s] = pos; h_play[s] = play;
        if (play) {
            pos += (h->edge ? blk_tempo : tempo_of(h, pos)) / 60.0 / SR;
            if (h->loop_e > h->loop_s && pos >= h->loop_e) pos -= h->loop_e - h->loop_s;
        }
        (void)at;
    }
    h_blk_at[h_blk_n] = (int)h->total;
}
/* Первый сэмпл, где транспорт ближе всего к доле b (на возрастающем участке) */
static long long host_sample(double b)
{
    long long s = 0;
    while (s + 1 < HMAX && h_pos[s + 1] <= b && h_pos[s + 1] >= h_pos[s]) ++s;
    if (s + 1 < HMAX && fabs(h_pos[s + 1] - b) < fabs(h_pos[s] - b)) ++s;
    return s;
}

typedef struct { long long t; int type, key; double v; } hev;   /* параметр: key — индекс STRUM_I_*, v — значение */
/* Гонит ядро как plugin.c: темп блока, позиция, если играет; стоп → forget. */
static void run_host(const hostsc *h, const hev *e, int ne, int division)
{
    static strum st; strum_init(&st);
    st.params.v[STRUM_I_DIVISION] = division;
    st.params.v[STRUM_I_START] = h->start;
    strum_clock ck; clock_reset(&ck, SR);
    static strum_in in[256]; static strum_out out[4096];
    bool was_playing = false;
    g_nrec = 0;
    int ei = 0;
    for (int b = 0; b < h_blk_n; ++b) {
        long long at = h_blk_at[b]; int frames = h_blk_at[b + 1] - h_blk_at[b];
        bool playing = h_play[at];
        double tempo = tempo_of(h, h_pos[at]);
        if (was_playing && !playing) strum_forget(&st);
        was_playing = playing;
        double pos = h_pos[at];
        if (h->jitter) {                                /* дрожание позиции: ровно ± jitter сэмплов, по кругу */
            static const int k_j[] = { 1, -1, 0, 1, 1, -1, -1, 0 };
            pos += k_j[b % 8] * h->jitter * tempo / 60.0 / SR;
        }
        double start = clock_block(&ck, (uint32_t)frames, tempo, playing, pos, floor(pos / 4) * 4, 4);
        st.grid = clock_grid(&ck);
        int nin = 0;
        while (ei < ne && e[ei].t < at + frames) {
            strum_in *x = &in[nin++]; memset(x, 0, sizeof *x);
            x->time = (uint32_t)(e[ei].t - at); x->type = (uint8_t)e[ei].type; x->key = (int16_t)e[ei].key; x->vel = .8f;
            if (x->type == STRUM_IN_PARAM) { x->param = e[ei].key; x->value = e[ei].v; }
            ei++;
        }
        int no = strum_block(&st, start, clock_samples_per_beat(&ck), ck.tempo, (uint32_t)frames, in, nin, out, 4096);
        for (int k = 0; k < no && g_nrec < 8192; ++k) {
            rec *r = &g_rec[g_nrec++];
            r->t = at + out[k].time; r->beat = out[k].beat; r->on = out[k].on; r->key = out[k].key; r->vel = out[k].vel; r->thru = out[k].thru; r->copy = out[k].copy;
        }
    }
}
static int chord_hev(hev *e, long long on, long long off)
{
    int n = 0;
    for (int i = 0; i < 5; ++i) e[n++] = (hev){ on, STRUM_IN_NOTE_ON, CH5[i], 0 };
    for (int i = 0; i < 5; ++i) e[n++] = (hev){ off, STRUM_IN_NOTE_OFF, CH5[i], 0 };
    return n;
}
/* Начала ударов: аккорд из 5 струн, каждый удар играет все пять — каждая пятая note-on открывает удар.
 * Вниз открывает низкая струна 48, вверх — верхняя 64. */
static int strokes(long long *t, int *dir, int cap)
{
    int n = 0, k = 0;
    for (int i = 0; i < g_nrec && n < cap; ++i) {
        if (!g_rec[i].on) continue;
        if (k++ % 5 == 0) { t[n] = g_rec[i].t; dir[n] = g_rec[i].key == 48 ? STRUM_DOWN : STRUM_UP; n++; }
    }
    return n;
}

/* 8: ступени и рампа темпа под длинным аккордом: удары на долях сетки транспорта */
static void test8_one(const char *what, const tseg *seg, int nseg, double end_beat, bool edge, const int *blocks, int nb)
{
    static hostsc h; memset(&h, 0, sizeof h);
    h.seg = seg; h.nseg = nseg; h.edge = edge; h.blocks = blocks; h.nblocks = nb;
    h.stop_from = h.stop_to = -1; h.jump_at = -1;
    h.total = HMAX - 1;
    host_build(&h);
    long long off = host_sample(end_beat);
    h.total = off + 48000; host_build(&h);
    hev e[16]; int ne = chord_hev(e, 0, off);
    run_host(&h, e, ne, 2);                       /* 1/4: вниз каждую долю, вверх на половине */
    long long t[256]; int dir[256];
    int ns = strokes(t, dir, 256), bad = 0;
    int want = (int)(end_beat * 2 + 0.5);
    CHECK(ns == want, "%s: ударов %d, ждали %d", what, ns, want);
    for (int k = 0; k < ns && k < want; ++k) {
        long long ideal = host_sample(k * 0.5);
        /* допуск: 1 сэмпл; блок, в котором меняется темп, — его длина */
        int blk = 0; while (blk + 1 < h_blk_n && h_blk_at[blk + 1] <= ideal) ++blk;
        int tol = 1;
        for (int i = 1; i < nseg; ++i)
            if (seg[i].from != seg[i - 1].to && seg[i].beat > h_pos[h_blk_at[blk]] && seg[i].beat <= h_pos[h_blk_at[blk + 1] - 1])
                tol = h_blk_at[blk + 1] - h_blk_at[blk];
        int d = (k % 2) ? STRUM_UP : STRUM_DOWN;
        if (llabs(t[k] - ideal) > tol || dir[k] != d) {
            if (bad++ < 5) printf("  %s: удар %d (%.2f) в %lld, ждали %lld ±%d\n", what, k, k * .5, t[k], ideal, tol);
        }
    }
    CHECK(bad == 0, "%s: %d ударов не на долях сетки", what, bad);
    check_pairs(what);
}
static void test8(void)
{
    printf("сц.8 ступени и рампа темпа\n");
    static const int b256[] = { 256 }, bvar[] = { 100, 1, 512, 33, 256, 7 };
    /* ступень 120 → 60 между ударом вверх и вниз (2.75), потом 60 → 140 и 140 → 75 не на сетке */
    static const tseg steps[] = { { 0, 120, 120 }, { 2.75, 60, 60 }, { 5.3, 140, 140 }, { 7.61, 75, 75 } };
    /* рампа 60 → 140 за 8 долей */
    static const tseg ramp[] = { { 0, 60, 60 }, { 1, 60, 140 }, { 9, 140, 140 } };
    test8_one("сц.8 ступени, темп в блоке", steps, 4, 10, false, b256, 1);
    test8_one("сц.8 ступени, темп на границе", steps, 4, 10, true, b256, 1);
    test8_one("сц.8 ступени, разные блоки", steps, 4, 10, false, bvar, 6);
    test8_one("сц.8 рампа, темп в блоке", ramp, 3, 10, false, b256, 1);
    test8_one("сц.8 рампа, разные блоки", ramp, 3, 10, true, bvar, 6);
}

/* 9 (с этапа 21): луп назад, стоп, старт с середины, перескок вперёд. Первый удар — в нажатие; пока транспорт стоит —
 * по темпу от нажатия; пока играет — на сетке транспорта (кратные полупериода от 0 песни), после перескока — на
 * ближайшей точке новой позиции; вниз и вверх чередуются (счётчик шагов идёт дальше). */
static void grid_check(const char *what, long long on, long long off, double step, double swing)
{
    long long t[512]; int dir[512];
    int ns = strokes(t, dir, 512), bad = 0;
    double spb = SR * 60.0 / 120.0, one = 1.0 / spb;     /* 120 BPM: сэмплов на долю, доля одного сэмпла */
    double shift = swing / 100.0 * step / 3.0;
    long long ss = llround(step * spb), sh = llround(shift * spb);
    CHECK(ns > 1 && llabs(t[0] - on) <= 1, "%s: первый удар в %lld, нажатие %lld", what, ns ? t[0] : -1, on);
    bool played = false;
    for (int k = 1; k < ns; ++k) {
        long long d = t[k] - t[k - 1];
        if (d < ss / 2 - sh - 2 || d > ss * 2 + sh + 2)   /* после перескока — до двух шагов: ближайшая точка впереди */
            if (bad++ < 5) printf("  %s: удар %d через %lld сэмплов после прошлого (шаг %lld)\n", what, k, d, ss);
        if (dir[k] != (k % 2 ? STRUM_UP : STRUM_DOWN))
            if (bad++ < 5) printf("  %s: удар %d не того направления\n", what, k);
        if (h_play[t[k]]) {
            played = true;
            double p = h_pos[t[k]];
            double kp = floor((p + 1e-9) / step);
            double want = kp * step + (((long long)kp & 1) ? shift : 0);
            if (p - want < -1e-9 || p - want > 1.5 * one)
                if (bad++ < 5) printf("  %s: удар %d на позиции %.5f, точка сетки %.5f\n", what, k, p, want);
        } else if (!played && llabs(t[k] - (on + k * ss)) > 1)
            if (bad++ < 5) printf("  %s: удар %d в %lld, ждали по темпу %lld\n", what, k, t[k], on + k * ss);
    }
    CHECK(bad == 0, "%s: %d ударов не на сетке", what, bad);
    CHECK(ns > 0 && off - t[ns - 1] <= ss * 2 + sh + 1, "%s: последний удар за %lld до отпускания", what, ns ? off - t[ns - 1] : -1);
    check_pairs(what);
}
static void test9_one(const char *what, hostsc *h, long long on, long long off, bool expect_forget)
{
    static const int b256[] = { 256 };
    h->seg = (const tseg[]){ { 0, 120, 120 } }; h->nseg = 1; h->blocks = b256; h->nblocks = 1;
    h->total = off + 48000;
    host_build(h);
    hev e[16]; int ne = chord_hev(e, on, off);
    run_host(h, e, ne, 2);
    if (!expect_forget) { grid_check(what, on, off, 0.5, 0); return; }
    long long t[256]; int dir[256];
    int ns = strokes(t, dir, 256), bad = 0;
    /* стоп гасит и забывает аккорд: после стопа ударов нет */
    for (int k = 0; k < ns; ++k) if (t[k] >= h->stop_from + 256) bad++;
    CHECK(bad == 0, "%s: %d ударов после стопа", what, bad);
    CHECK(ns > 0, "%s: до стопа ударов нет", what);
    check_pairs(what);
}
static void test9(void)
{
    printf("сц.9 луп, стоп, старт с середины, перескок вперёд\n");
    static hostsc h;
    /* луп 2-4 с сэмпла 0: аккорд держится 6 кругов */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1; h.jump_at = -1;
    h.loop_s = 2; h.loop_e = 4;
    test9_one("сц.9 луп назад", &h, 1000, 1000 + 12 * 24000 + 5000, false);
    /* транспорт стоит всё время: темп по транспорту, позиции нет */
    memset(&h, 0, sizeof h); h.stop_from = 0; h.stop_to = HMAX; h.jump_at = -1;
    test9_one("сц.9 транспорт стоит", &h, 777, 777 + 6 * 24000, false);
    /* аккорд нажат при стопе, транспорт стартует с середины такта (2.37) и играет дальше */
    memset(&h, 0, sizeof h); h.stop_from = 0; h.stop_to = 30000; h.start_pos = 2.37; h.jump_at = -1;
    test9_one("сц.9 старт с середины", &h, 500, 500 + 8 * 24000, false);
    /* перескок вперёд посреди игры: 2.6 → 13.3 */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1; h.jump_at = 62400; h.jump_to = 13.3;
    test9_one("сц.9 перескок вперёд", &h, 300, 300 + 8 * 24000, false);
    /* стоп посреди игры: forget, после стопа тихо */
    memset(&h, 0, sizeof h); h.stop_from = 60000; h.stop_to = HMAX; h.jump_at = -1;
    test9_one("сц.9 стоп", &h, 0, 4 * 24000, true);
    /* луп 2-3.8: длина не кратна полупериоду — после каждого стыка удары на долях лупа, а не через полдоли */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1; h.jump_at = -1;
    h.loop_s = 2; h.loop_e = 3.8;
    test9_one("сц.9 луп не кратен шагу", &h, 0, 10 * 24000, false);
}

/* Удар от темпа (этап 14): разнос — та же доля шага на 70 и 160 BPM (в сэмплах — обратно темпу); одна нота; 6 нот */
static void test14(void)
{
    static const int ONE[] = { 60 }, CH6[] = { 40, 45, 50, 55, 59, 64 };
    static const double tempos[] = { 70, 160 };
    for (int ti = 0; ti < 2; ++ti) {
        double tempo = tempos[ti], spb = SR * 60 / tempo;
        char what[64]; snprintf(what, sizeof what, "сц.14 %.0f BPM", tempo);
        printf("%s\n", what);
        ev e[32]; int n = chord_evs(e, 0, ONE, 1, 0, 2, 0);
        n = chord_evs(e, n, CH6, 6, 4, 8, 0);
        scen s; scen_init(&s, tempo, e, n, 12); scen_param(&s, STRUM_P_DIVISION, 2);
        run(&s);
        g_g0 = 0;
        for (int k = 0; k < 4; ++k) expect_stroke(what, tempo, ONE, 1, k % 2, k * 0.5, 0.5);
        g_g0 = 4;
        for (int k = 0; k < 8; ++k) {
            int dir = k % 2, key0 = dir == STRUM_DOWN ? CH6[0] : CH6[5];
            int i0 = find_on(key0, (long long)ceil((4 + k * 0.5) * spb), 1);
            expect_stroke(what, tempo, CH6, 6, dir, 4 + k * 0.5, 0.5);
            long long want = (long long)(STROKE[dir][0] / 100.0 * 0.95 * 0.5 * spb);
            long long spread = i0 >= 0 ? g_last_on - g_rec[i0].t : -1;
            CHECK(llabs(spread - want) <= 1, "%s: разнос удара %d: %lld сэмплов, ждали %lld", what, k, spread, want);
        }
        CHECK(g_nrec == 2 * (4 + 8 * 6), "%s: событий %d, ждали %d", what, g_nrec, 2 * (4 + 48));
        check_pairs(what);
    }
}

/* Удар от шага (этап 14): 1/16 на 160 BPM — удар занимает ту же долю окна (19 % от 0.95 · 0.125 доли), что и на
 * медленном бою; в мс (до этапа 14) он упирался в предел. */
static void test15(void)
{
    printf("сц.15 удар — доля окна на быстром шаге\n");
    static const int CH6[] = { 40, 45, 50, 55, 59, 64 };
    ev e[16]; int n = chord_evs(e, 0, CH6, 6, 0, 1, 0);
    scen s; scen_init(&s, 160, e, n, 4); scen_param(&s, STRUM_P_DIVISION, 4);
    run(&s);
    g_g0 = 0;
    for (int k = 0; k < 8; ++k) expect_stroke("сц.15", 160, CH6, 6, k % 2, k * 0.125, 0.125);
    double spb = SR * 60 / 160;
    long long want = (long long)ceil(0.19 * 0.95 * 0.125 * spb);
    int i = find_on(64, want, 1);
    CHECK(i >= 0, "сц.15: последняя струна не на %lld (19 %% окна)", want);
    CHECK(count_on(0, 1, 160) == 48, "сц.15: note-on %d, ждали 48", count_on(0, 1, 160));
    check_pairs("сц.15");
}

/* Смена аккорда «конец в начало» на месте удара вверх: Chord Change «заново» и «продолжать сетку» */
static void test16(int mode)
{
    static const int A[] = { 48, 52, 55 }, B[] = { 53, 57, 60 };
    for (int order = 0; order < 2; ++order) {
        char what[80];
        snprintf(what, sizeof what, "сц.16 конец в начало, %s, %s", mode ? "продолжать" : "заново", order ? "on>off" : "off>on");
        printf("%s\n", what);
        ev e[16]; int n = 0;
        n = chord_evs(e, n, A, 3, 0, 1.5, order ? 0 : 2);
        n = chord_evs(e, n, B, 3, 1.5, 4, order ? 0 : 2);
        for (int i = 0; i < n; ++i) if (e[i].type == EV_OFF) e[i].host_order = order ? 1 : 0;
        scen s; scen_init(&s, 70, e, n, 8);
        scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_CHORD_CHANGE, mode);
        run(&s);
        g_g0 = 0;
        expect_stroke(what, 70, A, 3, STRUM_DOWN, 0, 0.5);
        expect_stroke(what, 70, A, 3, STRUM_UP, 0.5, 0.5);
        expect_stroke(what, 70, A, 3, STRUM_DOWN, 1.0, 0.5);
        /* на 1.5: «заново» — удар вниз нового аккорда (сетка от 1.5), «продолжать» — удар вверх по старой сетке */
        if (!mode) g_g0 = 1.5;
        for (int k = 0; k < 5; ++k) expect_stroke(what, 70, B, 3, (k + mode) % 2, 1.5 + k * 0.5, 0.5);
        CHECK(count_on(0, 8, 70) == 3 * 8, "%s: note-on %d, ждали 24", what, count_on(0, 8, 70));
        int a_late = 0;
        for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && (g_rec[i].key == 48 || g_rec[i].key == 52 || g_rec[i].key == 55) &&
                g_rec[i].t >= beat_to_sample(70, 1.5)) a_late++;
        CHECK(a_late == 0, "%s: старый аккорд после смены: %d", what, a_late);
        check_pairs(what);
    }
}

/* ---------- этап 4: рисунки и слоты ---------- */
/* Своя копия заводского банка (макет v4; слоты 4, 7, 8 — DECISIONS «Этап 4: исполнение»):
 * тип шага D / U / X / -, струны A — все, L — нижние 3, H — верхние 3. */
static const char *const PAT[8] = { "DU", "D-DU-UDU", "DUXUDUXU", "-U-U-U-U", "DDUDDUDU", "D-DUXUDUD-DUXUDU", "DU", "D-DU-U" };
static const char *const PSTR[8] = { 0, 0, 0, "AHAHAHAH", 0, 0, "LH", 0 };
static const int C6[] = { 40, 45, 50, 55, 59, 64 };

static char pstr(int slot, int j) { return PSTR[slot] ? PSTR[slot][j] : 'A'; }

/* Ожидаемый шаг: тип D / U / X / -, струны A / L / H; keys — аккорд по высоте. Возвращает число note-on. */
static int expect_step(const char *what, double tempo, const int *keys, int n, char type, char str, double start, double lim)
{
    if (type == '-') return 0;
    int lo = 0, hi = n;
    if (str == 'L' && n > 3) hi = 3;
    if (str == 'H' && n > 3) lo = n - 3;
    int m = hi - lo;
    double spb = SR * 60.0 / tempo, shift = floor(g_g0 * spb + 0.5) / spb - g_g0;
    for (int k = 0; k < m; ++k) {
        int key = type == 'U' ? keys[hi - 1 - k] : keys[lo + k];
        double o; int v;
        if (type == 'X') {
            o = k * 1.5 / 1000.0 * tempo / 60.0; if (o > 0.95 * lim) o = 0.95 * lim; v = 70;
        } else {
            int dir = type == 'U'; o = my_off(dir, m, k, tempo, lim); v = my_vel(dir, m, k);
        }
        long long t = (long long)ceil((start + shift + o) * spb);
        int i = find_on(key, t, 1);
        CHECK(i >= 0, "%s: шаг %c в %.4f: нет note-on %d около %lld", what, type, start, key, t);
        if (i < 0) continue;
        int got = (int)floor(g_rec[i].vel * 127 + 0.5);
        CHECK(got == v, "%s: шаг %c в %.4f, key %d: велосити %d, ждали %d", what, type, start, key, got, v);
        if (type == 'X') {
            long long d = dur_of(key, g_rec[i].t);
            CHECK(llabs(d - (long long)(0.035 * SR)) <= 1, "%s: глушение %d длиной %lld, ждали %lld", what, key, d, (long long)(0.035 * SR));
        }
    }
    return m;
}

/* Каждый заводской слот: аккорд из 6 нот на 8 долей, 1/4, 120 BPM — 16 шагов по 0.5 доли */
static void test17(void)
{
    for (int sl = 0; sl < 8; ++sl) {
        char what[64]; snprintf(what, sizeof what, "сц.17 слот %d %s", sl + 1, PAT[sl]);
        printf("%s\n", what);
        ev e[16]; int n = chord_evs(e, 0, C6, 6, 0, 8, 0);
        scen s; scen_init(&s, 120, e, n, 10);
        scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_SLOT, sl);
        run(&s);
        g_g0 = 0;
        int len = (int)strlen(PAT[sl]), want = 0;
        for (int j = 0; j < 16; ++j)
            want += expect_step(what, 120, C6, 6, PAT[sl][j % len], pstr(sl, j % len), j * 0.5, 0.5);
        CHECK(count_on(0, 10, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 10, 120), want);
        check_pairs(what);
    }
}

/* Смена Slot посреди цикла: посреди удара (1.25), в сэмпле старта удара (3.0), на рисунок длины 6 (5.0).
 * Счётчик шагов идёт дальше, шаг = счётчик % длина нового слота. */
static void test18(void)
{
    printf("сц.18 смена Slot посреди цикла\n");
    ev e[20]; int n = chord_evs(e, 0, C6, 6, 0, 8, 0);
    e[n++] = (ev){ 1.25, EV_PARAM, 0, 1, STRUM_P_SLOT, 0 };
    e[n++] = (ev){ 3.0,  EV_PARAM, 0, 2, STRUM_P_SLOT, 0 };
    e[n++] = (ev){ 5.0,  EV_PARAM, 0, 7, STRUM_P_SLOT, 0 };
    scen s; scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 2);
    run(&s);
    g_g0 = 0;
    int want = 0;
    for (int j = 0; j < 16; ++j) {
        double b = j * 0.5;
        int sl = b < 1.25 ? 0 : b < 3.0 ? 1 : b < 5.0 ? 2 : 7, len = (int)strlen(PAT[sl]);
        want += expect_step("сц.18", 120, C6, 6, PAT[sl][j % len], pstr(sl, j % len), b, 0.5);
    }
    CHECK(count_on(0, 10, 120) == want, "сц.18: note-on %d, ждали %d", count_on(0, 10, 120), want);
    check_pairs("сц.18");
}

/* Смена «конец в начало» в рисунке D-DU-UDU: Restart — новый аккорд с шага 0; Continue — счётчик дальше */
static void test19(int mode)
{
    static const int A[] = { 48, 52, 55 }, B[] = { 53, 57, 60 };
    char what[64]; snprintf(what, sizeof what, "сц.19 слот 2, конец в начало, %s", mode ? "Continue" : "Restart");
    printf("%s\n", what);
    ev e[16]; int n = 0;
    for (int i = 0; i < 3; ++i) {
        e[n++] = (ev){ 0, EV_ON, A[i], .8, 0, 0 };   e[n++] = (ev){ 1.5, EV_OFF, A[i], 0, 0, 0 };
        e[n++] = (ev){ 1.5, EV_ON, B[i], .8, 0, 1 }; e[n++] = (ev){ 4, EV_OFF, B[i], 0, 0, 0 };
    }
    scen s; scen_init(&s, 120, e, n, 6);
    scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_SLOT, 1); scen_param(&s, STRUM_P_CHORD_CHANGE, mode);
    run(&s);
    g_g0 = 0;
    const char *P = PAT[1];
    int want = 0;
    for (int j = 0; j < 3; ++j) want += expect_step(what, 120, A, 3, P[j], 'A', j * 0.5, 0.5);
    for (int j = 0; j < 5; ++j) want += expect_step(what, 120, B, 3, P[(mode ? j + 3 : j) % 8], 'A', 1.5 + j * 0.5, 0.5);
    CHECK(count_on(0, 6, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 6, 120), want);
    check_pairs(what);
}

static int step_type(char c) { return c == 'D' ? STRUM_STEP_D : c == 'U' ? STRUM_STEP_U : c == 'X' ? STRUM_STEP_X : STRUM_STEP_REST; }
static int step_str(char c) { return c == 'L' ? STRUM_STR_LOW : c == 'H' ? STRUM_STR_HIGH : STRUM_STR_ALL; }

/* Свой банк: рисунки длины 3 и 5, STR LOW / HIGH, глушение по части струн; аккорд из 2 нот — STR берёт все */
static void test20(void)
{
    static strum_bank bk;
    bk = strum_factory_bank;
    const char *T0 = "XDU", *S0 = "ALH", *T1 = "DU-DX", *S1 = "ALAHH";
    bk.slot[0].len = 3; bk.slot[1].len = 5;
    for (int k = 0; k < 3; ++k) { bk.slot[0].step[k] = strum_step_default(step_type(T0[k])); bk.slot[0].step[k].str = step_str(S0[k]); }
    for (int k = 0; k < 5; ++k) { bk.slot[1].step[k] = strum_step_default(step_type(T1[k])); bk.slot[1].step[k].str = step_str(S1[k]); }
    static const int K2[] = { 48, 55 };
    for (int two = 0; two < 2; ++two) {
        const char *what = two ? "сц.20 свой банк, аккорд из 2 нот" : "сц.20 свой банк, аккорд из 6 нот";
        printf("%s\n", what);
        const int *keys = two ? K2 : C6; int nk = two ? 2 : 6;
        ev e[20]; int n = chord_evs(e, 0, keys, nk, 0, 8, 0);
        e[n++] = (ev){ 3.0, EV_PARAM, 0, 1, STRUM_P_SLOT, 0 };
        scen s; scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 2); s.bank = &bk;
        run(&s);
        g_g0 = 0;
        int want = 0;
        g_stk = STROKE_DEF;                             /* шаги свои — по умолчанию */
        for (int j = 0; j < 16; ++j) {
            double t = j * 0.5;
            if (t < 3.0) want += expect_step(what, 120, keys, nk, T0[j % 3], S0[j % 3], t, 0.5);
            else         want += expect_step(what, 120, keys, nk, T1[j % 5], S1[j % 5], t, 0.5);
        }
        g_stk = STROKE;
        CHECK(count_on(0, 10, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 10, 120), want);
        check_pairs(what);
    }
}

/* Круг сохранения банка; чтение с неизвестным полем, без поля типа, лишним слотом; повреждённый BANK */
static uint8_t *w32(uint8_t *q, uint32_t v) { memcpy(q, &v, 4); return q + 4; }
static uint8_t *w64(uint8_t *q, double v) { memcpy(q, &v, 8); return q + 8; }
static void test21(void)
{
    printf("сц.21 сохранение банка\n");
    static strum_bank bk, r;
    bk = strum_factory_bank;
    bk.slot[5].len = 13;
    bk.slot[5].step[3] = (strum_step){ STRUM_STEP_X, STRUM_STR_HIGH, { 73, -40, 5, 127 }, 1, { 3, 0, 2, 2, 1, 6 }, 1 };   /* этап 20: номера по кругу; этап 27: ладонь */
    bk.slot[0].step[15] = (strum_step){ STRUM_STEP_D, STRUM_STR_LOW, { 0.5, 99.5, 1, 2 }, 0, { 0 }, 0 };
    strum_params p, q; strum_params_defaults(&p); p.v[STRUM_I_SLOT] = 5;
    static uint8_t b[STRUM_STATE_MAX_BYTES];
    size_t len = strum_state_save(&p, &bk, b, sizeof b);
    CHECK(len > 0 && strum_state_load(&q, &r, b, len) && bank_eq(&bk, &r) && q.v[STRUM_I_SLOT] == 5, "круг сохранения банка");

    /* своё BANK: 9 слотов; слот 1 — длина 40, шаг 0 = тип X и неизвестное поле 99; слот 2 — длина 0, шагов нет;
     * слот 3 — шаг 0 только с TIME (тип остаётся заводской); слоты 4-8 — длины заводские; слот 9 пропускается;
     * слот 2 — шаг 0 со старым TIME в мс (поле 3): по DECISIONS этапа 14 */
    static uint8_t m[1024]; uint8_t *z = m;
    memcpy(z, "STRM", 4); z += 4; z = w32(z, 1);
    z = w32(z, STRUM_STATE_BLOCK_BANK); uint8_t *blen = z; z += 4; uint8_t *body = z;
    z = w32(z, 9);
    z = w32(z, 40); z = w32(z, 1); z = w32(z, 3); z = w32(z, STRUM_SF_TYPE); z = w64(z, 2); z = w32(z, 99); z = w64(z, 5);
    z = w32(z, STRUM_SF_TIME_MS); z = w64(z, 6);         /* старое глушение 6 мс: TIME глушения не пересчитывается */
    z = w32(z, 0); z = w32(z, 1); z = w32(z, 1); z = w32(z, STRUM_SF_TIME_MS); z = w64(z, 45);
    z = w32(z, 8); z = w32(z, 1); z = w32(z, 1); z = w32(z, STRUM_SF_TIME); z = w64(z, 500);
    for (int sl = 3; sl < 8; ++sl) { z = w32(z, (uint32_t)strum_factory_bank.slot[sl].len); z = w32(z, 0); }
    z = w32(z, 4); z = w32(z, 1); z = w32(z, 1); z = w32(z, STRUM_SF_TIME); z = w64(z, 9);
    w32(blen, (uint32_t)(z - body));
    CHECK(strum_state_load(&q, &r, m, (size_t)(z - m)), "своё BANK читается");
    strum_step x = strum_step_default(STRUM_STEP_X);
    CHECK(r.slot[0].len == 16 && r.slot[0].step[0].type == STRUM_STEP_X && r.slot[0].step[0].st.time == x.st.time && x.st.time == 100 &&
          r.slot[0].step[0].st.start == x.st.start, "слот 1: длина %d, шаг 0 тип %d", r.slot[0].len, r.slot[0].step[0].type);
    CHECK(r.slot[0].step[1].type == STRUM_STEP_U, "слот 1, шаг 1 без данных — заводской");
    CHECK(r.slot[1].len == 1, "длина 0 → 1: %d", r.slot[1].len);
    CHECK(r.slot[1].step[0].st.time == STRUM_TEST_OLD_TIME_45, "старое поле TIME 45 мс → %g %%", r.slot[1].step[0].st.time);
    CHECK(r.slot[2].step[0].type == STRUM_STEP_D && r.slot[2].step[0].st.time == 100, "без поля типа: тип %d, TIME %g (обрезка 100)",
          r.slot[2].step[0].type, r.slot[2].step[0].st.time);
    CHECK(bank_eq(&(strum_bank){ { r.slot[0], r.slot[1], r.slot[2], strum_factory_bank.slot[3], strum_factory_bank.slot[4],
          strum_factory_bank.slot[5], strum_factory_bank.slot[6], strum_factory_bank.slot[7] } }, &r), "слоты 4-8 заводские");
    CHECK(q.v[STRUM_I_SLOT] == 0, "без PARAMS — Slot по умолчанию");
    /* повреждённый: у шага слота 1 пар больше, чем данных */
    static strum_bank keep; keep = r;
    w32(m + 8 + 8 + 4 + 8, 1000);
    CHECK(!strum_state_load(&q, &r, m, (size_t)(z - m)) && bank_eq(&keep, &r), "повреждённый BANK отвергнут, банк цел");
}

/* Тройной буфер на двух потоках: писатель публикует банки, где все поля = номер; читатель ни разу не видит
 * смешанной копии и номера не идут назад. */
#define TB_N 200000
static strum_bank3 g_tb;
static atomic_int g_tb_done;
static void fill(strum_bank *b, int c)
{
    for (int s = 0; s < STRUM_SLOTS; ++s) {
        b->slot[s].len = c;
        for (int k = 0; k < STRUM_STEPS; ++k) {
            strum_step *t = &b->slot[s].step[k];
            t->type = t->str = c; t->st.time = t->st.shape = t->st.start = t->st.end = c;
        }
    }
}
static void *tb_writer(void *arg)
{
    (void)arg;
    static strum_bank b;
    for (int c = 1; c <= TB_N; ++c) { fill(&b, c); strum_bank3_publish(&g_tb, &b); }
    atomic_store(&g_tb_done, 1);
    return NULL;
}
static void test22(void)
{
    printf("сц.22 тройной буфер банка, два потока\n");
    static strum_bank z; fill(&z, 0);
    strum_bank3_init(&g_tb, &z);
    pthread_t th; pthread_create(&th, NULL, tb_writer, NULL);
    int last = 0, torn = 0, back = 0, seen = 0;
    long long reads = 0;
    for (;;) {
        int done = atomic_load(&g_tb_done);
        const strum_bank *b = strum_bank3_acquire(&g_tb);
        int c = b->slot[0].len; bool ok = true;
        for (int s = 0; s < STRUM_SLOTS && ok; ++s) {
            if (b->slot[s].len != c) ok = false;
            for (int k = 0; k < STRUM_STEPS && ok; ++k) {
                const strum_step *t = &b->slot[s].step[k];
                if (t->type != c || t->str != c || t->st.time != c || t->st.shape != c || t->st.start != c || t->st.end != c) ok = false;
            }
        }
        if (!ok) torn++;
        if (c < last) back++;
        if (c != last) seen++;
        last = c; reads++;
        if (done && (c == TB_N || reads > 1000000000LL)) break;
    }
    pthread_join(th, NULL);
    CHECK(torn == 0, "рваных копий: %d", torn);
    CHECK(back == 0, "номер назад: %d раз", back);
    CHECK(last == TB_N, "последний банк не дошёл: %d", last);
    CHECK(seen > 100, "читатель почти не видел обменов: %d", seen);
    printf("  чтений %lld, разных банков увидено %d\n", reads, seen);
}

/* ---------- этап 5: swing, humanize, follow ---------- */
/* Своя копия формул удара по настройкам шага (не через curve.c). */
static double st_off(const strum_stroke *st, int n, int k, double tempo, double lim)
{
    double x = n > 1 ? (double)k / (n - 1) : 0;
    (void)tempo;
    double o = st->time / 100.0 * 0.95 * lim * pow(x, pow(2.0, st->shape / 100.0));
    return o < 0.95 * lim ? o : 0.95 * lim;
}
static double st_vel(const strum_stroke *st, int n, int k)
{
    double x = n > 1 ? (double)k / (n - 1) : 0;
    return st->start + (st->end - st->start) * x;
}
static int round_vel(double v) { v = floor(v + 0.5); return v < 0 ? 0 : v > 127 ? 127 : (int)v; }

/* Удар шага sp по всем m струнам (keys — по высоте), старт start, lim — доли до следующего удара; fol — Follow
 * 0..1, inv — входные велосити нот keys[] (0..1, NULL — 1). Момент ±1 сэмпл, сила точно. Возвращает число струн. */
static int expect_feel(const char *what, double tempo, const int *keys, int m, const strum_step *sp, double start,
                       double lim, double fol, const float *inv)
{
    double spb = SR * 60.0 / tempo;
    int c = 0;
    for (int k = 0; k < m; ++k) {
        int idx = sp->type == STRUM_STEP_U ? m - 1 - k : k;
        int v = round_vel(st_vel(&sp->st, m, k) * (1 - fol + fol * (inv ? inv[idx] : 1.0)));
        if (v == 0) continue;
        c++;
        long long t = (long long)ceil((start + st_off(&sp->st, m, k, tempo, lim)) * spb);
        int i = find_on(keys[idx], t, 1);
        CHECK(i >= 0, "%s: удар %d в %.4f: нет note-on %d около %lld", what, sp->type, start, keys[idx], t);
        if (i < 0) continue;
        int got = (int)floor(g_rec[i].vel * 127 + 0.5);
        CHECK(got == v, "%s: удар в %.4f, key %d: велосити %d, ждали %d", what, start, keys[idx], got, v);
    }
    return c;
}

/* Swing: слот 1 DU, 1/8 (полупериод 0.25), 120 BPM; нечётный шаг позже на Swing · 0.25 / 3, чётные — на сетке;
 * предел разноса — от настоящего времени до следующего удара. */
static void test23(void)
{
    static const double SW[] = { 0, 33, 50, 100 };
    for (int v = 0; v < 4; ++v) {
        char what[64]; snprintf(what, sizeof what, "сц.23 swing %.0f, DU", SW[v]);
        printf("%s\n", what);
        ev e[16]; int n = chord_evs(e, 0, C6, 6, 0, 4, 0);
        scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 3); scen_param(&s, STRUM_P_SWING, SW[v]);
        run(&s);
        double sh = SW[v] / 100.0 * 0.25 / 3;
        for (int j = 0; j < 16; ++j) {
            double b = j * 0.25 + (j & 1 ? sh : 0), nb = (j + 1) * 0.25 + (j & 1 ? 0 : sh);
            expect_feel(what, 120, C6, 6, &strum_factory_bank.slot[0].step[j & 1], b, nb - b, 0, NULL);
        }
        CHECK(count_on(0, 6, 120) == 96, "%s: note-on %d, ждали 96", what, count_on(0, 6, 120));
        check_pairs(what);
    }
}

/* Swing на рисунке из 3 шагов (D U D) с TIME 100 %: оттяжка — по общему счётчику (шаги 1, 3, 5…: U, D, U…), а не
 * по шагу рисунка; окно удара — 0.95 от настоящего времени до следующего удара. */
static void test24(void)
{
    static strum_bank bk;
    bk = strum_factory_bank;
    bk.slot[0].len = 3;
    bk.slot[0].step[0] = strum_step_default(STRUM_STEP_D);
    bk.slot[0].step[1] = strum_step_default(STRUM_STEP_U);
    bk.slot[0].step[2] = strum_step_default(STRUM_STEP_D);
    for (int k = 0; k < 3; ++k) bk.slot[0].step[k].st.time = 100;
    for (int v = 0; v < 2; ++v) {
        double sw = v ? 100 : 60;
        char what[64]; snprintf(what, sizeof what, "сц.24 swing %.0f, рисунок DUD, TIME 100 %%", sw);
        printf("%s\n", what);
        ev e[16]; int n = chord_evs(e, 0, C6, 6, 0, 4, 0);
        scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 3); scen_param(&s, STRUM_P_SWING, sw);
        s.bank = &bk;
        run(&s);
        double sh = sw / 100.0 * 0.25 / 3;
        for (int j = 0; j < 16; ++j) {
            double b = j * 0.25 + (j & 1 ? sh : 0), nb = (j + 1) * 0.25 + (j & 1 ? 0 : sh);
            expect_feel(what, 120, C6, 6, &bk.slot[0].step[j % 3], b, nb - b, 0, NULL);
        }
        /* шаг 1 — удар вверх с оттяжкой: последняя струна (нижняя) на 0.95 · (0.5 − его старт), а не на 0.95 · 0.25 */
        double b1 = 0.25 + sh;
        long long t = (long long)ceil((b1 + 0.95 * (0.5 - b1)) * SR * 60 / 120);
        CHECK(find_on(C6[0], t, 1) >= 0, "%s: последняя струна удара вверх не на 0.95 настоящего интервала", what);
        /* шаг 3 — удар вниз (D рисунка, шаг 0 второго круга) тоже с оттяжкой: оттяжка не по шагу рисунка */
        long long t3 = (long long)ceil((0.75 + sh) * SR * 60 / 120);
        CHECK(find_on(C6[0], t3, 1) >= 0, "%s: шаг 3 (D) без оттяжки", what);
        CHECK(count_on(0, 6, 120) == 96, "%s: note-on %d, ждали 96", what, count_on(0, 6, 120));
        check_pairs(what);
    }
}

/* Humanize: тот же вход и зерно — тот же выход; другое зерно — другой; каждая струна в пределах ±Hum T от своего
 * места (не раньше старта удара, не дальше предела) и ±Hum V по силе (1..127). */
static void test25(void)
{
    static rec a[8192];
    for (int v = 0; v < 2; ++v) {
        double ht = v ? 20 : 8, hv = v ? 40 : 20;   /* Hum T — ± % окна удара (этап 14) */
        int div = v ? 4 : 2;                           /* 1/16 на 120: Hum T 20 % упирается в край окна у первой и последней струны */
        double step = v ? 0.125 : 0.5;
        char what[64]; snprintf(what, sizeof what, "сц.25 humanize %.0f %%, %.0f, полупериод %.3f", ht, hv, step);
        printf("%s\n", what);
        ev e[16]; int n = chord_evs(e, 0, C6, 6, 0, 4, 0);
        scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, div); scen_param(&s, STRUM_P_GATE, 0.5);
        scen_param(&s, STRUM_P_HUM_T, ht); scen_param(&s, STRUM_P_HUM_V, hv);
        run(&s);
        int na = g_nrec; memcpy(a, g_rec, sizeof(rec) * (size_t)na);
        run(&s);                                        /* повтор — точно тот же выход */
        bool same = na == g_nrec;
        for (int i = 0; same && i < na; ++i)
            same = a[i].t == g_rec[i].t && a[i].on == g_rec[i].on && a[i].key == g_rec[i].key && a[i].vel == g_rec[i].vel;
        CHECK(same, "%s: повтор при том же зерне — выход другой", what);
        /* другие блоки: те же ноты и силы, моменты ±1 сэмпл (часы блока, как у сц. 7) */
        static const int other[] = { 1, 64, 4096 };
        s.blocks = other; s.nblocks = 3;
        run(&s);
        same = na == g_nrec;
        for (int i = 0; same && i < na; ++i)
            same = llabs(a[i].t - g_rec[i].t) <= 1 && a[i].on == g_rec[i].on && a[i].key == g_rec[i].key && a[i].vel == g_rec[i].vel;
        CHECK(same, "%s: другие блоки при том же зерне — выход другой", what);
        s.seed = 12345; run(&s);
        bool diff = g_nrec != na;
        for (int i = 0; !diff && i < na; ++i) diff = llabs(a[i].t - g_rec[i].t) > 1 || a[i].vel != g_rec[i].vel;
        CHECK(diff, "%s: другое зерно — тот же выход", what);
        s.seed = 0; run(&s);
        check_pairs(what);
        int strokes = (int)(4 / step + 0.5), want = strokes * 6;
        CHECK(count_on(0, 6, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 6, 120), want);
        double spb = SR * 60 / 120, tol = ht / 100.0 * 0.95 * step * spb + 1;
        int moved = 0, revel = 0, bad_t = 0, bad_v = 0;
        for (int j = 0; j < strokes; ++j) {
            const strum_step *sp = &strum_factory_bank.slot[0].step[j & 1];
            double st0 = j * step;
            long long s0 = (long long)ceil(st0 * spb), lim = (long long)ceil((st0 + 0.95 * step) * spb);
            for (int k = 0; k < 6; ++k) {
                int key = C6[sp->type == STRUM_STEP_U ? 5 - k : k];
                long long ideal = (long long)ceil((st0 + st_off(&sp->st, 6, k, 120, step)) * spb);
                int vi = round_vel(st_vel(&sp->st, 6, k));
                int i = -1;
                for (int q = 0; q < g_nrec; ++q)
                    if (g_rec[q].on && g_rec[q].key == key && g_rec[q].t >= s0 && g_rec[q].t < s0 + (long long)(step * spb)) { i = q; break; }
                if (i < 0) { bad_t++; continue; }
                long long t = g_rec[i].t; int got = (int)floor(g_rec[i].vel * 127 + 0.5);
                if (llabs(t - ideal) > tol || t < s0 || t > lim + 1) bad_t++;
                if (abs(got - vi) > hv || got < 1 || got > 127) bad_v++;
                if (llabs(t - ideal) > 1) moved++;
                if (got != vi) revel++;
            }
        }
        CHECK(bad_t == 0, "%s: струн вне ±Hum T / старта / предела: %d", what, bad_t);
        CHECK(bad_v == 0, "%s: струн вне ±Hum V / 1..127: %d", what, bad_v);
        CHECK(moved > want / 2 && revel > want / 2, "%s: разброс почти не работает: сдвинуто %d, сила %d из %d", what, moved, revel, want);
    }
    /* сила у нижней границы: START = END = 5, Hum V 40 — ни одной струны тише 1, все звучат */
    {
        printf("сц.25 humanize: сила не ниже 1\n");
        static strum_bank bk; bk = strum_factory_bank;
        for (int k = 0; k < 2; ++k) { bk.slot[0].step[k].st.start = 5; bk.slot[0].step[k].st.end = 5; }
        ev e[16]; int n = chord_evs(e, 0, C6, 6, 0, 4, 0);
        scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_HUM_V, 40);
        s.bank = &bk;
        run(&s);
        int ones = 0, low = 0;
        for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on) {
            int v = (int)floor(g_rec[i].vel * 127 + 0.5);
            if (v < 1) low++;
            if (v == 1) ones++;
        }
        CHECK(low == 0 && ones > 0, "сц.25: сила ниже 1: %d, ровно 1: %d", low, ones);
        CHECK(count_on(0, 6, 120) == 48, "сц.25: note-on %d, ждали 48", count_on(0, 6, 120));
        check_pairs("сц.25 сила 1");
    }
}

/* Follow: аккорд с разной входной велосити; сила × (1 − f + f · v); 0 — струна не играет. */
static void test26(void)
{
    static const float INV[6] = { 0.1f, 0.25f, 0.5f, 0.75f, 1.0f, 0.004f };
    static const double FOL[] = { 0, 50, 100 };
    for (int v = 0; v < 3; ++v) {
        char what[64]; snprintf(what, sizeof what, "сц.26 follow %.0f", FOL[v]);
        printf("%s\n", what);
        ev e[16]; int n = 0;
        for (int i = 0; i < 6; ++i) {
            e[n++] = (ev){ 0, EV_ON, C6[i], INV[i], 0, 0 };
            e[n++] = (ev){ 2, EV_OFF, C6[i], 0, 0, 0 };
        }
        scen s; scen_init(&s, 120, e, n, 4); scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_FOLLOW, FOL[v]);
        run(&s);
        int want = 0;
        for (int j = 0; j < 4; ++j)
            want += expect_feel(what, 120, C6, 6, &strum_factory_bank.slot[0].step[j & 1], j * 0.5, 0.5, FOL[v] / 100.0, INV);
        CHECK(count_on(0, 4, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 4, 120), want);
        if (v == 2) CHECK(want < 24, "%s: струна с велосити 0.004 должна молчать", what);
        check_pairs(what);
    }
}

/* 27: Start (этап 6) — первый удар по сетке транспорта. Одно правило: ближайшая точка сетки Start, опоздание
 * прощается до 1/32 ноты (1/8 доли); позже — следующая точка. Аккорд 5 нот, 1/4, 120 BPM: доля = 24000 сэмплов. */
static void expect_starts(const char *what, const double *want, int nw)
{
    long long t[64]; int dir[64];
    int ns = strokes(t, dir, 64), bad = 0;
    CHECK(ns == nw, "%s: ударов %d, ждали %d", what, ns, nw);
    for (int k = 0; k < ns && k < nw; ++k) {
        long long ideal = (long long)ceil(want[k] * 24000.0 - 1e-6);
        int d = (k % 2) ? STRUM_UP : STRUM_DOWN;
        if (llabs(t[k] - ideal) > 1 || dir[k] != d) {
            if (bad++ < 5) printf("  %s: удар %d в %lld (%.4f), ждали %lld (%.4f)\n", what, k, t[k], t[k] / 24000.0, ideal, want[k]);
        }
    }
    CHECK(bad == 0, "%s: %d ударов не там", what, bad);
    check_pairs(what);
}
static void start_case(const char *what, int start, double on, double off, double window, bool no_pos, double bar_len,
                       const double *want, int nw)
{
    printf("%s\n", what);
    ev e[16]; int n = chord_evs(e, 0, CH5, 5, on, off, 0);
    scen s; scen_init(&s, 120, e, n, off + 2);
    scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_START, start);
    if (window > 0) scen_param(&s, STRUM_P_CHORD_WINDOW, window);
    s.no_pos = no_pos; s.bar_len = bar_len;
    static const int bvar[] = { 100, 1, 512, 33, 256, 7 };
    s.blocks = bvar; s.nblocks = 6;
    run(&s);
    expect_starts(what, want, nw);
}
static void test27(void)
{
    static const double early[] = { 1.0, 1.5, 2.0, 2.5, 3.0 };
    start_case("сц.27 1/4: на 1/32 раньше доли — первый удар на доле", STRUM_START_4, 0.875, 3.2, 0, false, 0, early, 5);
    static const double l64[] = { 1.0625, 1.5, 2.0, 2.5, 3.0 };
    start_case("сц.27 1/4: на 1/64 позже — сразу, дальше по сетке", STRUM_START_4, 1.0625, 3.2, 0, false, 0, l64, 5);
    static const double l64w[] = { 1.0825, 1.5, 2.0, 2.5, 3.0 };    /* окно 10 мс = 0.02 доли */
    start_case("сц.27 1/4: на 1/64 позже, окно 10 мс — сразу плюс окно", STRUM_START_4, 1.0625, 3.2, 10, false, 0, l64w, 5);
    static const double l32[] = { 1.125, 1.5, 2.0, 2.5, 3.0 };
    start_case("сц.27 1/4: ровно на 1/32 позже — ещё прощено", STRUM_START_4, 1.125, 3.2, 0, false, 0, l32, 5);
    static const double l16[] = { 2.0, 2.5, 3.0 };
    start_case("сц.27 1/4: на 1/16 позже — ждёт следующей доли", STRUM_START_4, 1.25, 3.2, 0, false, 0, l16, 3);
    static const double e8[] = { 1.0, 1.5 };
    start_case("сц.27 1/8: на 1/32 раньше 1/8", STRUM_START_8, 0.875, 1.6, 0, false, 0, e8, 2);
    static const double l8[] = { 1.5, 2.0 };     /* 1.2: от 1.0 опоздание 0.2 > 1/32 — следующая точка 1/8, 1.5 */
    start_case("сц.27 1/8: на 0.2 доли позже — следующая 1/8", STRUM_START_8, 1.2, 2.2, 0, false, 0, l8, 2);
    static const double e16[] = { 1.25, 2.0 };   /* дальше — сетка 1/4: 1.75 ровно между 1.5 и 2.0, ничья — поздняя */
    start_case("сц.27 1/16: между точками ближе к 1.25 — 1.25", STRUM_START_16, 1.2, 2.4, 0, false, 0, e16, 2);
    static const double bar_e[] = { 4.0, 4.5, 5.0 };
    start_case("сц.27 BAR: на 1/32 раньше такта — на такте", STRUM_START_BAR, 3.875, 5.2, 0, false, 0, bar_e, 3);
    start_case("сц.27 BAR: на 1/32 раньше доли — ждёт такта", STRUM_START_BAR, 0.875, 5.2, 0, false, 0, bar_e, 3);
    static const double bar_l[] = { 4.0625, 4.5, 5.0 };
    start_case("сц.27 BAR: на 1/64 позже такта — сразу", STRUM_START_BAR, 4.0625, 5.2, 0, false, 0, bar_l, 3);
    static const double bar3[] = { 3.0, 3.5, 4.0 };
    start_case("сц.27 BAR 3/4: такт 3 доли", STRUM_START_BAR, 2.0, 4.2, 0, false, 3, bar3, 3);
    /* KEY (этап 21): первый удар в нажатие, дальше — точки сетки транспорта (ближайшая к нажатию + полупериод) */
    static const double key[] = { 0.875, 1.375, 1.875, 2.375, 2.875 }, key_tr[] = { 0.875, 1.5, 2.0, 2.5, 3.0 };
    start_case("сц.27 KEY: первый в нажатие, дальше по сетке", STRUM_START_KEY, 0.875, 3.2, 0, false, 0, key_tr, 5);
    start_case("сц.27 1/4 без транспорта — как KEY", STRUM_START_4, 0.875, 3.2, 0, true, 0, key, 5);

    /* луп 0-4: нажатие на 3.875 (1/32 до конца лупа) — точка сетки 4.0 = стык, транспорт уже на 0.0: удары на стыке
     * и дальше по сетке после возврата */
    printf("сц.27 1/4: нажатие перед стыком лупа\n");
    static hostsc h; memset(&h, 0, sizeof h);
    static const tseg flat[] = { { 0, 120, 120 } };
    static const int b256[] = { 256 };
    h.seg = flat; h.nseg = 1; h.blocks = b256; h.nblocks = 1;
    h.loop_s = 0; h.loop_e = 4; h.stop_from = h.stop_to = -1; h.jump_at = -1;
    h.total = 96000 + 48000; h.start = STRUM_START_4;
    host_build(&h);
    hev he[16]; int ne = chord_hev(he, 93000, 96000 + 30000);
    run_host(&h, he, ne, 2);
    static const double lp[] = { 4.0, 4.5, 5.0 };      /* в сэмплах от начала: 96000, 108000, 120000 */
    expect_starts("сц.27 луп", lp, 3);
}

/* ---------- генератор аккордов (этап 7) ---------- */

/* Ноты макета (mockup_chords.h) → по высоте, без повторов высоты (в MIDI одна высота на канале звучит одна). */
static int mockup_sorted(int i, int out[7])
{
    int n = 0;
    for (int k = 0; k < MOCKUP_CHORDS[i].n; ++k) {
        int v = MOCKUP_CHORDS[i].out[k], j = n;
        bool dup = false;
        for (int q = 0; q < n; ++q) dup |= out[q] == v;
        if (dup) continue;
        while (j > 0 && out[j - 1] > v) { out[j] = out[j - 1]; --j; }
        out[j] = v; ++n;
    }
    return n;
}

static int gen_keys(const strum_chordgen *g, const int *keys, const float *vel, int nk, int ch, strum_held out[6])
{
    static strum_chord c; chord_clear(&c);
    for (int i = 0; i < nk; ++i) chord_press(&c, ch, keys[i], vel ? vel[i] : 0.8f);
    return chord_current(&c, g, out);
}

#define NMOCK ((int)(sizeof MOCKUP_CHORDS / sizeof MOCKUP_CHORDS[0]))

/* Таблица «клавиша → ноты»: каждый тип от 12 нот, ступени MAJ и MIN от C и A, GTR и PIANO — против макета v4.
 * Клавиши опорной октавы C2…B2 (48-59, как в макете); другие октавы — сц.36. Канал и велосити — клавиши. */
static void test28(void)
{
    printf("сц.28 генератор: таблица макета v4 (%d строк)\n", NMOCK);
    int bad = 0, dups = 0;
    for (int i = 0; i < NMOCK; ++i) {
        strum_chordgen g = { MOCKUP_CHORDS[i].mode, MOCKUP_CHORDS[i].type, MOCKUP_CHORDS[i].key, MOCKUP_CHORDS[i].scale,
                             MOCKUP_CHORDS[i].voice, STRUM_VIN_AS_PLAYED, 0 };
        int want[7], nw = mockup_sorted(i, want);
        dups += nw != MOCKUP_CHORDS[i].n;
        {
            int key = 48 + MOCKUP_CHORDS[i].note % 12;          /* у макета клавиши SCALE — 60-71: та же буква */
            float vel = 0.3f;
            strum_held h[6]; int n = gen_keys(&g, &key, &vel, 1, 5, h);
            bool ok = n == nw;
            for (int k = 0; ok && k < n; ++k) ok = h[k].key == want[k] && h[k].ch == 5 && h[k].vel == 0.3f;
            if (!ok && bad++ < 8) {
                printf("  строка %d (mode %d type %d key %d scale %d voice %d), клавиша %d: получили", i, g.mode, g.type,
                       g.key, g.scale, g.voice, key);
                for (int k = 0; k < n; ++k) printf(" %d", h[k].key);
                printf(", ждали");
                for (int k = 0; k < nw; ++k) printf(" %d", want[k]);
                printf("\n");
            }
        }
    }
    CHECK(bad == 0, "сц.28: расхождений с макетом %d", bad);
    CHECK(dups == 4, "сц.28: строк с повтором высоты у макета %d, ждали 4 (E и A SUS2, E SUS4, E 5 на GTR)", dups);
    /* ступени по смыслу: в C MAJ — C Dm Em F G Am Bdim, в A MIN — Am Bdim C Dm Em F G */
    static const int deg_of[2][7] = { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 } };
    static const int want_root[2][7] = { { 0, 2, 4, 5, 7, 9, 11 }, { 9, 11, 0, 2, 4, 5, 7 } };
    static const int want_third[2][7] = { { 4, 3, 3, 4, 4, 3, 3 }, { 3, 3, 4, 3, 3, 4, 4 } };
    static const int want_fifth[2][7] = { { 7, 7, 7, 7, 7, 7, 6 }, { 7, 6, 7, 7, 7, 7, 7 } };
    for (int sc = 0; sc < 2; ++sc) {
        strum_chordgen g = { STRUM_CG_SCALE, 0, sc ? 9 : 0, sc, STRUM_VOICE_PIANO, 0, 0 };
        for (int d = 0; d < 7; ++d) {
            int root, ivs[4], key = 60 + (g.key + deg_of[sc][d]) % 12;
            int n = chordgen_spec(&g, key, &root, ivs);
            CHECK(n == 3 && root == want_root[sc][d] && ivs[1] == want_third[sc][d] && ivs[2] == want_fifth[sc][d],
                  "сц.28: %s, ступень %d: тоника %d, %d %d", sc ? "A MIN" : "C MAJ", d + 1, root, ivs[1], ivs[2]);
        }
    }
}

/* В бою: Mode TYPE, одна клавиша, 1/4, 120 BPM — удары вниз и вверх по нотам генератора; Follow — по велосити
 * клавиши; вторая клавиша выше не меняет аккорд (он от нижней). */
static void test29(void)
{
    printf("сц.29 генератор в бою: TYPE MIN7 от A, GTR и PIANO, Follow 100\n");
    for (int v = 0; v < 2; ++v) {
        strum_chordgen g = { STRUM_CG_TYPE, 4, 0, 0, v, 0, 0 };
        strum_held h[6]; int key = 57; int nk = gen_keys(&g, &key, NULL, 1, 0, h);
        int keys[6]; for (int k = 0; k < nk; ++k) keys[k] = h[k].key;
        char what[64]; snprintf(what, sizeof what, "сц.29 %s", v ? "PIANO" : "GTR");
        ev e[8]; int n = 0;
        e[n++] = (ev){ 0, EV_ON, 57, 0.5, 0, 0 };
        e[n++] = (ev){ 0.75, EV_ON, 76, 0.9, 0, 0 };         /* выше нижней: аккорд тот же, велосити — нижней */
        e[n++] = (ev){ 2, EV_OFF, 57, 0, 0, 0 }; e[n++] = (ev){ 2, EV_OFF, 76, 0, 0, 0 };
        scen s; scen_init(&s, 120, e, n, 3);
        scen_param(&s, STRUM_P_DIVISION, 2); scen_param(&s, STRUM_P_FOLLOW, 100);
        scen_param(&s, STRUM_P_CHORD_MODE, STRUM_CG_TYPE); scen_param(&s, STRUM_P_CHORD_TYPE, 4);
        scen_param(&s, STRUM_P_VOICE, v);
        run(&s);
        float inv[6]; for (int k = 0; k < 6; ++k) inv[k] = 0.5f;
        int want = 0;
        for (int j = 0; j < 4; ++j)
            want += expect_feel(what, 120, keys, nk, &strum_factory_bank.slot[0].step[j & 1], j * 0.5, 0.5, 1.0, inv);
        CHECK(count_on(0, 3, 120) == want && want == 4 * nk, "%s: note-on %d, ждали %d", what, count_on(0, 3, 120), want);
        check_pairs(what);
    }
}

/* Voice Input: при MODE OFF сыгранный аккорд — как нажат (AS PLAYED) или по VOICE (VOICED); при TYPE и SCALE
 * Voice Input не действует. VOICED берёт звуки сыгранного от нижней ноты; нота берёт велосити и канал нажатой ноты
 * того же звука. */
static void test30(void)
{
    printf("сц.30 Voice Input\n");
    static const int CM[] = { 60, 64, 67 };               /* C E G в любой октаве — как C MAJ генератора */
    static const float VEL[] = { 0.2f, 0.5f, 0.9f };
    strum_held h[6]; int n;
    strum_chordgen g = { STRUM_CG_OFF, 0, 0, 0, STRUM_VOICE_GTR, STRUM_VIN_AS_PLAYED, 0 };
    n = gen_keys(&g, CM, VEL, 3, 2, h);
    CHECK(n == 3 && h[0].key == 60 && h[1].key == 64 && h[2].key == 67 && h[1].vel == 0.5f, "сц.30: AS PLAYED — как нажат");
    for (int v = 0; v < 2; ++v) {
        g.voice = v; g.input = STRUM_VIN_VOICED;
        n = gen_keys(&g, CM, VEL, 3, 2, h);
        strum_chordgen t = { STRUM_CG_TYPE, 0, 0, 0, v, 0, 0 };
        strum_held w[6]; int key = 48; int nw = gen_keys(&t, &key, NULL, 1, 2, w);
        bool ok = n == nw;
        for (int k = 0; ok && k < n; ++k) {
            int pc = h[k].key % 12;
            ok = h[k].key == w[k].key && h[k].ch == 2 && h[k].vel == VEL[pc == 0 ? 0 : pc == 4 ? 1 : 2];
        }
        CHECK(ok, "сц.30: VOICED %s — как C MAJ генератора, велосити по звуку", v ? "PIANO" : "GTR");
    }
    /* C E G A, нижняя — C: звуки C E G A; PIANO: 48 52 55 57 60 */
    {
        static const int K[] = { 64, 69, 60, 67 };
        g.voice = STRUM_VOICE_PIANO; g.input = STRUM_VIN_VOICED;
        n = gen_keys(&g, K, NULL, 4, 0, h);
        CHECK(n == 5 && h[0].key == 48 && h[1].key == 52 && h[2].key == 55 && h[3].key == 57 && h[4].key == 60,
              "сц.30: VOICED PIANO из C E G A: %d нот", n);
    }
    /* 6 разных звуков: PIANO отбрасывает октаву (не больше 6 нот) */
    {
        static const int K[] = { 60, 62, 64, 65, 67, 69 };
        n = gen_keys(&g, K, NULL, 6, 0, h);
        CHECK(n == 6 && h[0].key == 48 && h[5].key == 57, "сц.30: VOICED PIANO из 6 звуков: %d нот", n);
    }
    /* при TYPE Voice Input не действует: аккорд от нижней нажатой */
    for (int in = 0; in < 2; ++in) {
        strum_chordgen t = { STRUM_CG_TYPE, 1, 0, 0, STRUM_VOICE_GTR, in, 0 };
        n = gen_keys(&t, CM, VEL, 3, 0, h);
        CHECK(n == 5 && h[0].key == 60 && h[0].vel == 0.2f, "сц.30: TYPE MIN от нижней C3 (Voice Input %d): %d нот, "
              "нижняя %d (октава клавиши, этап 17)", in, n, h[0].key);
    }
    /* в бою: Voice Input лентой посреди аккорда — следующий удар раскладывается */
    {
        ev e[12]; int m = 0;
        for (int i = 0; i < 3; ++i) { e[m++] = (ev){ 0, EV_ON, CM[i], 0.8, 0, 0 }; e[m++] = (ev){ 2, EV_OFF, CM[i], 0, 0, 0 }; }
        e[m++] = (ev){ 1, EV_PARAM, 0, 1, STRUM_P_VOICE_INPUT, 0 };
        scen s; scen_init(&s, 120, e, m, 3); scen_param(&s, STRUM_P_DIVISION, 2);
        run(&s);
        CHECK(count_on(0, 1, 120) == 6 && count_on(1, 2, 120) == 10, "сц.30 лента Voice Input: до 1 — %d нот (ждали 6), "
              "после — %d (ждали 10: 2 удара по 5 струн GTR C)", count_on(0, 1, 120), count_on(1, 2, 120));
        check_pairs("сц.30 лента Voice Input");
    }
}

/* Смена Mode посреди цикла: бой не останавливается, сетка идёт, следующий удар — по новому генератору. */
static void test31(void)
{
    printf("сц.31 смена Mode посреди цикла\n");
    ev e[8]; int n = 0;
    e[n++] = (ev){ 0, EV_ON, 48, 0.8, 0, 0 };
    e[n++] = (ev){ 1, EV_PARAM, 0, STRUM_CG_TYPE, STRUM_P_CHORD_MODE, 0 };       /* в сэмпл удара: уже действует */
    e[n++] = (ev){ 2, EV_PARAM, 0, STRUM_VOICE_PIANO, STRUM_P_VOICE, 0 };
    e[n++] = (ev){ 3, EV_PARAM, 0, STRUM_CG_SCALE, STRUM_P_CHORD_MODE, 0 };
    e[n++] = (ev){ 3, EV_PARAM, 0, 2, STRUM_P_KEY, 0 };    /* D MAJ: C вне гаммы — ступень ниже, B MIN */
    e[n++] = (ev){ 3.75, EV_PARAM, 0, STRUM_CG_OFF, STRUM_P_CHORD_MODE, 0 };   /* между ударами */
    e[n++] = (ev){ 5, EV_OFF, 48, 0, 0, 0 };
    scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 2);
    run(&s);
    static const int GC[] = { 48, 52, 60, 64, 67 }, PC_[] = { 48, 52, 55, 60 }, PB[] = { 59, 62, 66, 71 }, ONE[] = { 48 };
    const strum_step *d = &strum_factory_bank.slot[0].step[0], *u = &strum_factory_bank.slot[0].step[1];
    int want = 0;
    want += expect_feel("сц.31 OFF", 120, ONE, 1, d, 0, 0.5, 0, NULL) + expect_feel("сц.31 OFF", 120, ONE, 1, u, 0.5, 0.5, 0, NULL);
    want += expect_feel("сц.31 TYPE GTR", 120, GC, 5, d, 1, 0.5, 0, NULL) + expect_feel("сц.31 TYPE GTR", 120, GC, 5, u, 1.5, 0.5, 0, NULL);
    want += expect_feel("сц.31 TYPE PIANO", 120, PC_, 4, d, 2, 0.5, 0, NULL) + expect_feel("сц.31 TYPE PIANO", 120, PC_, 4, u, 2.5, 0.5, 0, NULL);
    want += expect_feel("сц.31 SCALE D", 120, PB, 4, d, 3, 0.5, 0, NULL) + expect_feel("сц.31 SCALE D", 120, PB, 4, u, 3.5, 0.5, 0, NULL);
    for (int j = 8; j < 10; ++j) want += expect_feel("сц.31 OFF снова", 120, ONE, 1, j & 1 ? u : d, j * 0.5, 0.5, 0, NULL);
    CHECK(count_on(0, 6, 120) == want, "сц.31: note-on %d, ждали %d", count_on(0, 6, 120), want);
    check_pairs("сц.31");
}

/* Файл банка: круг «банк → файл → банк», чужой, битый и обрезанный файл, банк остаётся как был. */
static bool put_file(const wchar_t *path, const uint8_t *d, size_t n)
{
    FILE *f = _wfopen(path, L"wb"); if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n; fclose(f); return ok;
}
static void test32(void)
{
    printf("сц.32 файл банка\n");
    const wchar_t *path = L"core_test_bank.tmp";
    static strum_bank bk, r, keep;
    bk = strum_factory_bank;
    bk.slot[2].len = 11;
    bk.slot[6].step[9] = (strum_step){ STRUM_STEP_X, STRUM_STR_LOW, { 77.5, -33, 12, 99 }, 1, { 0, 6, 5, 4, 0, 1 }, 0 };
    CHECK(strum_bankfile_save(path, &bk), "запись файла");
    r = strum_factory_bank; r.slot[0].len = 3;
    CHECK(strum_bankfile_load(path, &r) && bank_eq(&bk, &r), "круг банк → файл → банк");
    static uint8_t b[STRUM_STATE_BANK_FILE_BYTES + 16];
    size_t len = strum_state_save_bank(&bk, b, sizeof b);
    CHECK(len == STRUM_STATE_BANK_FILE_BYTES && !memcmp(b, "STRM", 4), "файл: заголовок и блок BANK, %zu байт", len);
    CHECK(strum_state_save_bank(&bk, b, len - 1) == 0, "мало места — 0");
    keep = bk; keep.slot[1].len = 5; r = keep;                 /* банк «до» — не равен файлу */
    CHECK(!strum_bankfile_load(L"core_test_no_such_file.tmp", &r) && bank_eq(&keep, &r), "нет файла: отвергнут, банк цел");
    /* обрезанный: каждая длина короче — отвергнут */
    int bad = 0;
    for (size_t n = 0; n < len; n += (n < 64 || n + 64 > len) ? 1 : 97)   /* файл на диске: все длины у краёв, шаг 97 внутри */
        if (!put_file(path, b, n) || strum_bankfile_load(path, &r) || !bank_eq(&keep, &r)) bad++;
    CHECK(bad == 0, "обрезанный файл (длина %zu): ошибок %d", len, bad);
    /* чужой формат */
    static uint8_t c[STRUM_STATE_BANK_FILE_BYTES + 16];
    memcpy(c, b, len); memcpy(c, "RIFF", 4);
    CHECK(put_file(path, c, len) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "чужой заголовок");
    memcpy(c, b, len); c[4] = 9;
    CHECK(put_file(path, c, len) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "чужая версия");
    /* состояние плагина без блока BANK (этапы 1-3) — не файл банка */
    strum_params p; strum_params_defaults(&p);
    static uint8_t st[STRUM_STATE_MAX_BYTES];
    size_t sl = strum_state_save(&p, &bk, st, sizeof st);
    size_t pb = 8 + STRUM_STATE_PARAMS_BYTES;                  /* заголовок и PARAMS */
    CHECK(sl > pb && put_file(path, st, pb) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "без блока BANK");
    /* повреждён: у шага пар больше, чем данных */
    memcpy(c, b, len); w32(c + 8 + 8 + 4 + 8, 1000);
    CHECK(put_file(path, c, len) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "битый BANK");
    /* лишние данные после блока: короткий хвост — битый; длинный — не наш */
    memcpy(c, b, len); c[len] = 1;
    CHECK(put_file(path, c, len + 1) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "хвост в 1 байт");
    CHECK(put_file(path, c, len + 16) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "хвост 16 байт");
    /* пустой файл и текст */
    CHECK(put_file(path, (const uint8_t *)"", 0) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "пустой файл");
    CHECK(put_file(path, (const uint8_t *)"hello world, not a bank", 23) && !strum_bankfile_load(path, &r), "текст");
    /* этап 18: блок BANK из 0 слотов — битый файл, а не заводской банк */
    uint8_t *z = c;
    memcpy(z, "STRM", 4); z += 4; z = w32(z, STRUM_STATE_VERSION);
    z = w32(z, STRUM_STATE_BLOCK_BANK); z = w32(z, 4); z = w32(z, 0);
    r = keep;
    CHECK(put_file(path, c, (size_t)(z - c)) && !strum_bankfile_load(path, &r) && bank_eq(&keep, &r), "BANK из 0 слотов отвергнут");
    CHECK(!strum_state_load_bank(&r, c, (size_t)(z - c)) && bank_eq(&keep, &r), "BANK из 0 слотов: load_bank false");
    z = c + 8; z = w32(z, STRUM_STATE_BLOCK_BANK); z = w32(z, 0);
    CHECK(!strum_state_load_bank(&r, c, (size_t)(z - c)) && bank_eq(&keep, &r), "BANK длиной 0 отвергнут");
    /* этап 18: запись через временный файл — прерванная запись прежний файл не портит */
    static wchar_t tmp[64];
    _snwprintf(tmp, 64, L"%ls.tmp", path);
    static strum_bank nb;
    nb = bk; nb.slot[3].len = 7;
    CHECK(strum_bankfile_save(path, &bk), "прежний банк записан");
    CHECK(_waccess(tmp, 0) != 0, "после записи временного файла нет");
    int cuts[] = { 0, 1, 8, (int)len / 2, (int)len - 1 }, cbad = 0;
    for (int i = 0; i < 5; ++i) {
        strum_bankfile_test_cut = (size_t)cuts[i];
        bool sv = strum_bankfile_save(path, &nb);
        strum_bankfile_test_cut = (size_t)-1;
        r = keep;
        if (sv || !strum_bankfile_load(path, &r) || !bank_eq(&bk, &r)) cbad++;
    }
    CHECK(cbad == 0, "запись прервана на 0, 1, 8, %zu, %zu байте: прежний банк цел, ошибок %d", len / 2, len - 1, cbad);
    CHECK(_waccess(tmp, 0) == 0, "после падения остался только .tmp");
    CHECK(strum_bankfile_save(path, &nb) && strum_bankfile_load(path, &r) && bank_eq(&nb, &r), "следующая запись поверх старого .tmp");
    CHECK(_waccess(tmp, 0) != 0, "временный файл убран");
    CHECK(!strum_bankfile_save(L"core_test_no_such_dir/x.strumbank", &nb), "запись в несуществующую папку — false");
    _wremove(path);
}

/* Сц.33 (этап 11): записи ударов для окна — поля, отмена, паузы; кольцо аудио → окно. Совпадение записей с выходом
 * проверяет каждый прогон всех сценариев (check_hits_run). */
static const strum_hit *hit_of(int kind, uint32_t id)
{
    for (int i = 0; i < g_nhits; ++i) if (g_hits[i].kind == kind && g_hits[i].id == id) return &g_hits[i];
    return NULL;
}
static void test33(void)
{
    printf("сц.33 записи ударов для окна\n");
    /* Release Stops: отпущен посреди удара вниз (между 3-й и 4-й струной) — отмена удара 1 в сэмпл отпускания, 2 струны
     * не сыграны */
    double rel = (my_off(0, 5, 2, 70, 1) + my_off(0, 5, 3, 70, 1)) / 2;
    ev e[40]; int n = chord_evs(e, 0, CH5, 5, 0.0, rel, 0);
    scen sc; scen_init(&sc, 70, e, n, 4);
    scen_param(&sc, STRUM_P_DIVISION, 1);
    run(&sc);
    const strum_hit *h = hit_of(STRUM_HIT_STROKE, 1), *c = hit_of(STRUM_HIT_CANCEL, 1);
    CHECK(h && h->step == 0 && h->type == STRUM_STEP_D && h->slot == 0 && h->n == 5 && h->m == 5, "удар 1: шаг, тип, струны");
    if (h) {
        int keys_ok = 1;
        for (int k = 0; k < 5; ++k) keys_ok &= h->key[k] == CH5[k] && h->row[k] == k;
        CHECK(keys_ok, "удар вниз: аккорд по высоте, струны снизу вверх");
        CHECK(fabs(h->half - SR * 60 / 70) < 1e-6 && fabs(h->sr - SR) < 1e-3 && h->start == 0, "полупериод 1/2 = доля, частота, старт: %g %g %g", h->half, h->sr, h->start);
        CHECK(fabs(h->len - SR * 60 / 70) < 1.5, "до следующего удара — доля: %g", h->len);
    }
    long long trel = beat_to_sample(70, rel);
    CHECK(c && c->cancel == (double)trel, "отмена в сэмпл отпускания: %g, ждали %lld", c ? c->cancel : -1, trel);
    int cut = 0;
    if (h && c) for (int k = 0; k < h->m; ++k) cut += h->at[k] >= c->cancel;
    CHECK(cut == 2, "отменены 2 струны, а не %d", cut);
    CHECK(hit_of(STRUM_HIT_STROKE, 2) == NULL, "после отпускания ударов нет");
    /* forget посреди удара — отмена с начала следующего блока */
    n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    e[n++] = (ev){ 0.03, EV_FORGET, 0, 0, 0, 0 };
    scen_init(&sc, 70, e, n, 2);
    scen_param(&sc, STRUM_P_DIVISION, 1);
    run(&sc);
    c = hit_of(STRUM_HIT_CANCEL, 1);
    long long tf = beat_to_sample(70, 0.03) / 256 * 256;
    CHECK(c && c->cancel == (double)tf, "forget: отмена в %g, ждали %lld", c ? c->cancel : -1, tf);
    /* слот 2 D-DU-UDU: паузы — тоже записи (курсор идёт), без струн; номера подряд, шаги по кругу */
    n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    scen_init(&sc, 120, e, n, 4.2);
    scen_param(&sc, STRUM_P_SLOT, 1);
    run(&sc);
    int strokes = 0, okseq = 1;
    for (int i = 0; i < g_nhits; ++i) {
        const strum_hit *x = &g_hits[i];
        if (x->kind != STRUM_HIT_STROKE) continue;
        okseq &= x->id == (uint32_t)(strokes + 1) && x->step == strokes % 8 && x->slot == 1;
        okseq &= (x->type == STRUM_STEP_REST) == (x->m == 0);
        okseq &= x->type == strum_factory_bank.slot[1].step[strokes % 8].type;
        strokes++;
    }
    CHECK(strokes == 8 && okseq, "слот 2: 8 записей по шагам (%d), паузы без струн", strokes);
    /* кольцо: 40 ударов — в нём последние 32; отмена доходит, пока удар в кольце */
    static strum_hitring r;
    hitring_init(&r);
    static strum_hit out[STRUM_HITRING];
    CHECK(hitring_read(&r, out) == 0, "пустое кольцо");
    for (uint32_t id = 1; id <= 40; ++id) {
        strum_hit x; memset(&x, 0, sizeof x);
        x.id = id; x.kind = STRUM_HIT_STROKE; x.start = id * 100.0; x.m = 1; x.at[0] = id * 100.0 + 7;
        hitring_put(&r, &x);
    }
    strum_hit cx; memset(&cx, 0, sizeof cx);
    cx.kind = STRUM_HIT_CANCEL; cx.id = 40; cx.cancel = 4003; hitring_put(&r, &cx);
    cx.id = 5; cx.cancel = 555; hitring_put(&r, &cx);                /* удар 5 вытеснен ударом 37 */
    int nr = hitring_read(&r, out), okr = nr == 32;
    for (int i = 0; i < nr; ++i) {
        okr &= out[i].id >= 9 && out[i].id <= 40 && out[i].start == out[i].id * 100.0 && out[i].at[0] == out[i].id * 100.0 + 7;
        okr &= out[i].id == 40 ? out[i].cancel == 4003 : isinf(out[i].cancel);
    }
    CHECK(okr, "кольцо: 32 последних, отмена удара 40, вытесненный удар 5 не ожил (%d)", nr);
}

/* Кольцо под двумя потоками: писатель без остановки, читатель видит только целые записи. */
static strum_hitring g_ring2;
static atomic_int g_ring_stop;
static void *ring_writer(void *arg)
{
    (void)arg;
    for (uint32_t id = 1; !atomic_load(&g_ring_stop); ++id) {
        strum_hit x; memset(&x, 0, sizeof x);
        x.id = id; x.kind = STRUM_HIT_STROKE; x.m = 6;
        for (int k = 0; k < 6; ++k) { x.at[k] = id * 10.0 + k; x.key[k] = (uint8_t)(id + k); }
        x.start = x.end = x.len = id;
        hitring_put(&g_ring2, &x);
        if (id % 3 == 0) { strum_hit c = x; c.kind = STRUM_HIT_CANCEL; c.cancel = id + 0.5; hitring_put(&g_ring2, &c); }
    }
    return NULL;
}
static void test34(void)
{
    printf("сц.34 кольцо ударов под двумя потоками\n");
    hitring_init(&g_ring2);
    atomic_store(&g_ring_stop, 0);
    pthread_t th; pthread_create(&th, NULL, ring_writer, NULL);
    static strum_hit out[STRUM_HITRING];
    long torn = 0, seen = 0;
    for (int it = 0; it < 200000; ++it) {
        int nr = hitring_read(&g_ring2, out);
        for (int i = 0; i < nr; ++i) {
            const strum_hit *x = &out[i];
            bool ok = x->start == x->id && x->end == x->id && x->len == x->id && x->m == 6;
            for (int k = 0; k < 6; ++k) ok = ok && x->at[k] == x->id * 10.0 + k && x->key[k] == (uint8_t)(x->id + k);
            ok = ok && (isinf(x->cancel) || (x->id % 3 == 0 && x->cancel == x->id + 0.5));
            torn += !ok; seen++;
        }
    }
    atomic_store(&g_ring_stop, 1);
    pthread_join(th, NULL);
    CHECK(torn == 0 && seen > 1000, "рваных записей %ld из %ld", torn, seen);
}

/* Этап 15: Thru. Вход посреди удара: звучащее гаснет, держимый аккорд — сразу как есть; выход: сквозные гаснут, бой —
 * как от нажатия в сэмпл выхода. Переключение в одном сэмпле с note-on / note-off; Thru между блоками; стоп; повтор. */
static int count_off(double from, double to, double tempo)
{
    int c = 0;
    long long a = beat_to_sample(tempo, from), b = beat_to_sample(tempo, to);
    for (int i = 0; i < g_nrec; ++i) if (!g_rec[i].on && g_rec[i].t >= a && g_rec[i].t < b) c++;
    return c;
}
static void test35(void)
{
    printf("сц.35 Thru\n");
    /* A: 1/2 на 120 (шаг 1 доля), аккорд 5 нот 0…6; Thru вкл между 3-й и 4-й струной удара вниз на 2, выкл на 4.5 */
    double t1 = 2 + (my_off(0, 5, 2, 120, 1) + my_off(0, 5, 3, 120, 1)) / 2;
    ev e[32]; int n = chord_evs(e, 0, CH5, 5, 0.0, 6.0, 0);
    e[n++] = (ev){ t1, EV_PARAM, 0, 1, STRUM_P_THRU, 0 };
    e[n++] = (ev){ 4.5, EV_PARAM, 0, 0, STRUM_P_THRU, 0 };
    scen s; scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4);
    compare_blocks("сц.35A", &s);
    s.blocks = (const int[]){ 256 }; s.nblocks = 1;
    run(&s);
    g_g0 = 0;
    expect_stroke("сц.35A до Thru", 120, CH5, 5, STRUM_DOWN, 0, 1);
    expect_stroke("сц.35A до Thru", 120, CH5, 5, STRUM_UP, 1, 1);
    long long T1 = beat_to_sample(120, t1), T2 = beat_to_sample(120, 4.5);
    CHECK(count_on(2, t1, 120) == 3, "сц.35A: до входа в Thru 3 струны, а не %d", count_on(2, t1, 120));
    int thru_ok = 0;
    for (int k = 0; k < 5; ++k) {
        int i = find_on(CH5[k], T1, 0);
        thru_ok += i >= 0 && (int)floor(g_rec[i].vel * 127 + 0.5) == (int)floor(0.8 * 127 + 0.5);
    }
    CHECK(thru_ok == 5, "сц.35A: в сэмпл входа 5 нот аккорда как есть (%d)", thru_ok);
    CHECK(count_on(t1 + 0.001, 4.5, 120) == 0, "сц.35A: в Thru бой молчит");
    int off_t1 = 0, off_t2 = 0;
    for (int i = 0; i < g_nrec; ++i) if (!g_rec[i].on) { off_t1 += g_rec[i].t == T1; off_t2 += g_rec[i].t == T2; }
    CHECK(off_t1 == 5, "сц.35A: в сэмпл входа погасли все ноты боя: %d из 5", off_t1);   /* Gate 4: звучат все 5 */
    CHECK(off_t2 == 5, "сц.35A: в сэмпл выхода погасли 5 сквозных: %d", off_t2);
    g_g0 = 4.5;
    expect_stroke("сц.35A после Thru", 120, CH5, 5, STRUM_DOWN, 4.5, 1.5);
    /* этап 21: следующая точка — сетка 1/2: 5.5 ровно между 5 и 6, ничья — поздняя, 6.0 = отпускание: удара вверх нет */
    CHECK(count_on(5.6, 8, 120) == 0, "сц.35A: после удара 4.5 до отпускания ударов нет (%d)", count_on(5.6, 8, 120));
    g_g0 = 0;
    CHECK(count_on(0, 8, 120) == 23, "сц.35A: всего note-on %d, ждали 23", count_on(0, 8, 120));
    check_pairs("сц.35A");

    /* B: в одном сэмпле. 0 — Thru вкл и note-on 60 (насквозь); 1 — 55 на; 2 — 55 отпущена, 64 нажата, Thru выкл:
     * 55 гаснет как сквозная, бой с 2 — аккорд {60, 64}; 4 — всё отпущено. */
    n = 0;
    e[n++] = (ev){ 0, EV_ON, 60, 0.8, 0, 0 };
    e[n++] = (ev){ 0, EV_PARAM, 0, 1, STRUM_P_THRU, 1 };
    e[n++] = (ev){ 1, EV_ON, 55, 0.5, 0, 0 };
    e[n++] = (ev){ 2, EV_ON, 64, 0.8, 0, 0 };
    e[n++] = (ev){ 2, EV_OFF, 55, 0, 0, 1 };
    e[n++] = (ev){ 2, EV_PARAM, 0, 0, STRUM_P_THRU, 2 };
    e[n++] = (ev){ 4, EV_OFF, 60, 0, 0, 0 };
    e[n++] = (ev){ 4, EV_OFF, 64, 0, 0, 0 };
    scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 1);
    compare_blocks("сц.35B", &s);
    s.blocks = (const int[]){ 256 }; s.nblocks = 1;
    run(&s);
    CHECK(find_on(60, 0, 0) >= 0 && find_on(55, beat_to_sample(120, 1), 0) >= 0 && count_on(0, 2, 120) == 2,
          "сц.35B: в Thru ноты насквозь в свой сэмпл (note-on до 2: %d)", count_on(0, 2, 120));
    CHECK(fabs(g_rec[find_on(55, beat_to_sample(120, 1), 0)].vel - 0.5f) < 1e-6, "сц.35B: сила сквозной как на входе");
    static const int C2[] = { 60, 64 };
    g_g0 = 2;
    expect_stroke("сц.35B выход", 120, C2, 2, STRUM_DOWN, 2, 1);
    expect_stroke("сц.35B выход", 120, C2, 2, STRUM_UP, 3, 1);
    g_g0 = 0;
    CHECK(count_on(0, 6, 120) == 6, "сц.35B: note-on %d, ждали 6", count_on(0, 6, 120));
    check_pairs("сц.35B");

    /* C: Thru с начала (значение до первого блока, без события); повтор той же высоты; стоп транспорта в Thru;
     * note-off после стопа ничего не даёт. */
    n = 0;
    e[n++] = (ev){ 0.5, EV_ON, 60, 0.8, 0, 0 };
    e[n++] = (ev){ 1, EV_ON, 60, 0.6, 0, 0 };
    e[n++] = (ev){ 1.5, EV_ON, 62, 0.6, 0, 0 };
    e[n++] = (ev){ 1.75, EV_OFF, 62, 0, 0, 0 };
    e[n++] = (ev){ 2, EV_FORGET, 0, 0, 0, 0 };
    e[n++] = (ev){ 3, EV_OFF, 60, 0, 0, 0 };
    scen_init(&s, 120, e, n, 4); scen_param(&s, STRUM_P_THRU, 1);
    run(&s);
    CHECK(count_on(0, 4, 120) == 3 && find_on(60, beat_to_sample(120, 0.5), 0) >= 0 && find_on(60, beat_to_sample(120, 1), 0) >= 0,
          "сц.35C: Thru с сэмпла 0, повтор высоты (note-on %d)", count_on(0, 4, 120));
    CHECK(count_off(0, 1.01, 120) == 1 && count_off(1.7, 1.8, 120) == 1 && count_off(1.9, 2.2, 120) == 1 && count_off(2.2, 4, 120) == 0,
          "сц.35C: note-off: повтор, свой, на стопе, после стопа — нет");
    check_pairs("сц.35C");

    /* D: вход в Thru в сэмпле, где держимая клавиша отпускается: она не звучит (ни нулевой длины, ни насквозь). */
    n = 0;
    e[n++] = (ev){ 0, EV_ON, 48, 0.8, 0, 0 };
    e[n++] = (ev){ 0, EV_ON, 52, 0.8, 0, 0 };
    e[n++] = (ev){ 1.3, EV_PARAM, 0, 1, STRUM_P_THRU, 0 };
    e[n++] = (ev){ 1.3, EV_OFF, 52, 0, 0, 1 };
    e[n++] = (ev){ 3, EV_OFF, 48, 0, 0, 0 };
    scen_init(&s, 120, e, n, 4); scen_param(&s, STRUM_P_DIVISION, 1);
    run(&s);
    long long T3 = beat_to_sample(120, 1.3);
    int on48 = 0, on52 = 0;
    for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].t >= T3) { on48 += g_rec[i].key == 48; on52 += g_rec[i].key == 52; }
    CHECK(on48 == 1 && on52 == 0 && find_on(48, T3, 0) >= 0, "сц.35D: в сэмпл входа — только держимая 48 (48: %d, 52: %d)", on48, on52);
    check_pairs("сц.35D");

    /* E: Thru сменён между блоками (щелчок в окне) при держимом аккорде и звучащем бое: с сэмпла 0 блока. */
    n = chord_evs(e, 0, CH5, 5, 0.0, 4.0, 0);
    e[n++] = (ev){ 1.5, EV_SET, 0, 1, STRUM_P_THRU, 0 };
    e[n++] = (ev){ 2.7, EV_SET, 0, 0, STRUM_P_THRU, 0 };
    scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4);
    run(&s);
    long long B1 = beat_to_sample(120, 1.5) / 256 * 256, B2 = beat_to_sample(120, 2.7) / 256 * 256;
    int thru_b1 = 0, off_b1 = 0, off_b2 = 0, mid = 0;
    for (int i = 0; i < g_nrec; ++i) {
        thru_b1 += g_rec[i].on && g_rec[i].thru && g_rec[i].t == B1;
        off_b1 += !g_rec[i].on && g_rec[i].t == B1;
        off_b2 += !g_rec[i].on && g_rec[i].t == B2;
        mid += g_rec[i].on && g_rec[i].t > B1 && g_rec[i].t < B2;
    }
    CHECK(thru_b1 == 5 && off_b1 == 5 && mid == 0 && off_b2 == 5 && find_on(48, B2, 1) >= 0,
          "сц.35E: между блоками: насквозь %d, off %d / %d, бой в Thru %d", thru_b1, off_b1, off_b2, mid);
    check_pairs("сц.35E");

    /* Сохранение: Thru On переживает save → load. */
    strum_params pv, rv; strum_params_defaults(&pv); pv.v[STRUM_I_THRU] = 1;
    static uint8_t buf[STRUM_STATE_MAX_BYTES]; static strum_bank b, rb; b = strum_factory_bank;
    size_t len = strum_state_save(&pv, &b, buf, sizeof buf);
    CHECK(len > 0 && strum_state_load(&rv, &rb, buf, len) && rv.v[STRUM_I_THRU] == 1, "сц.35: Thru On сохраняется");
    char txt[16]; double tv = -1;
    strum_param_to_text(STRUM_I_THRU, 1, txt, sizeof txt);
    CHECK(!strcmp(txt, "On") && strum_param_from_text(STRUM_I_THRU, "Off", &tv) && tv == 0, "сц.35: текст Thru «%s»", txt);
}

/* Октава клавиши (этап 17): опорная октава 48-59 — аккорд макета; каждая октава выше/ниже — ±12; GTR целиком в
 * 40-86, PIANO в 0-127, иначе — ближайшая к нужной октава, где аккорд помещается. */
static int fit_shift(const int *w, int n, int want, int lo, int hi)
{
    for (int r = 0; r < 12; ++r)                       /* перебор от want наружу: первая подходящая — ближайшая */
        for (int sg = -1; sg <= 1; sg += 2) {
            int d = want + sg * r;
            if (w[0] + 12 * d >= lo && w[n - 1] + 12 * d <= hi) return d;
        }
    return 99;
}
static bool keys_are(const strum_held *h, int n, const int *w, int nw)
{
    if (n != nw) return false;
    for (int k = 0; k < n; ++k) if (h[k].key != w[k]) return false;
    return true;
}
static void test36(void)
{
    printf("сц.36 генератор: октава клавиши, предел GTR 40-86, PIANO 0-127\n");
    int bad = 0, shifted = 0, limited = 0;
    for (int i = 0; i < NMOCK; ++i) {
        strum_chordgen g = { MOCKUP_CHORDS[i].mode, MOCKUP_CHORDS[i].type, MOCKUP_CHORDS[i].key, MOCKUP_CHORDS[i].scale,
                             MOCKUP_CHORDS[i].voice, STRUM_VIN_AS_PLAYED, 0 };
        int base[7], nb = mockup_sorted(i, base);
        int lo = g.voice == STRUM_VOICE_GTR ? 40 : 0, hi = g.voice == STRUM_VOICE_GTR ? 86 : 127;
        for (int key = MOCKUP_CHORDS[i].note % 12; key < 128; key += 12) {
            int want = key / 12 - 4, d = fit_shift(base, nb, want, lo, hi), w[7];
            for (int k = 0; k < nb; ++k) w[k] = base[k] + 12 * d;
            shifted += d != 0; limited += d != want;
            strum_held h[6]; int n = gen_keys(&g, &key, NULL, 1, 0, h);
            bool ok = d != 99 && keys_are(h, n, w, nb) && h[0].key >= lo && h[n - 1].key <= hi;
            if (!ok && bad++ < 8) {
                printf("  строка %d voice %d, клавиша %d: получили", i, g.voice, key);
                for (int k = 0; k < n; ++k) printf(" %d", h[k].key);
                printf(", ждали сдвиг %d\n", d);
            }
        }
    }
    CHECK(bad == 0, "сц.36: расхождений %d", bad);
    CHECK(shifted > 0 && limited > 0, "сц.36: сдвинутых %d, упёршихся в предел %d", shifted, limited);
    /* точечно: C MAJ (макет: GTR 48 52 60 64 67, PIANO 48 52 55 60) от C0 C1 C2 C3 C5 C-2 */
    {
        static const int KEY[] = { 24, 36, 48, 60, 84, 0, 120 };
        static const int GTR[][5] = { { 48, 52, 60, 64, 67 }, { 48, 52, 60, 64, 67 }, { 48, 52, 60, 64, 67 },
                                      { 60, 64, 72, 76, 79 }, { 60, 64, 72, 76, 79 }, { 48, 52, 60, 64, 67 },
                                      { 60, 64, 72, 76, 79 } };
        static const int PNO[][4] = { { 24, 28, 31, 36 }, { 36, 40, 43, 48 }, { 48, 52, 55, 60 }, { 60, 64, 67, 72 },
                                      { 84, 88, 91, 96 }, { 0, 4, 7, 12 }, { 108, 112, 115, 120 } };
        for (int j = 0; j < 7; ++j) {
            strum_chordgen gg = { STRUM_CG_TYPE, 0, 0, 0, STRUM_VOICE_GTR, 0, 0 }, gp = gg;
            gp.voice = STRUM_VOICE_PIANO;
            strum_held h[6]; int key = KEY[j];
            int n = gen_keys(&gg, &key, NULL, 1, 0, h);
            CHECK(keys_are(h, n, GTR[j], 5), "сц.36: GTR C MAJ от клавиши %d: %d нот, нижняя %d", key, n, h[0].key);
            n = gen_keys(&gp, &key, NULL, 1, 0, h);
            CHECK(keys_are(h, n, PNO[j], 4), "сц.36: PIANO C MAJ от клавиши %d: %d нот, нижняя %d", key, n, h[0].key);
        }
        /* E MAJ GTR (40 47 52 56 59 64) — вниз некуда: от E0 тот же; вверх — +12 (52…76), от E5 — тоже +12 */
        strum_chordgen gg = { STRUM_CG_TYPE, 0, 0, 0, STRUM_VOICE_GTR, 0, 0 };
        static const int E0[] = { 40, 47, 52, 56, 59, 64 }, E1[] = { 52, 59, 64, 68, 71, 76 };
        strum_held h[6]; int key = 28, n = gen_keys(&gg, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, E0, 6), "сц.36: GTR E MAJ от E0 — как от E2");
        key = 88; n = gen_keys(&gg, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, E1, 6), "сц.36: GTR E MAJ от E5 — на октаву выше, в пределе 86");
        /* PIANO G MAJ (55 59 62 67) от G8 (127): +6 не влезает, +5 — 115…127 */
        strum_chordgen gp = { STRUM_CG_TYPE, 0, 0, 0, STRUM_VOICE_PIANO, 0, 0 };
        static const int G5[] = { 115, 119, 122, 127 };
        key = 127; n = gen_keys(&gp, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, G5, 4), "сц.36: PIANO G MAJ от 127 — верх 127");
        /* SCALE тоже сдвигается; VOICED — нет (сц.30) */
        strum_chordgen gs = { STRUM_CG_SCALE, 0, 0, 0, STRUM_VOICE_PIANO, 0, 0 };
        key = 62; n = gen_keys(&gs, &key, NULL, 1, 0, h);   /* D3 в C MAJ: Dm, 50 53 57 62 + 12 */
        CHECK(n == 4 && h[0].key == 62 && h[3].key == 74, "сц.36: SCALE Dm от D3 — на октаву выше: %d", h[0].key);
        strum_chordgen gv = { STRUM_CG_OFF, 0, 0, 0, STRUM_VOICE_PIANO, STRUM_VIN_VOICED, 0 };
        static const int CM5[] = { 84, 88, 91 };
        n = gen_keys(&gv, CM5, NULL, 3, 0, h);
        CHECK(n == 4 && h[0].key == 48, "сц.36: VOICED от C5 — без сдвига (48), %d", h[0].key);
    }
    /* в бою: легато C2 → C5 → C0 посреди цикла, 1/4 120 BPM; удар — по аккорду новой октавы, висящих нот нет */
    for (int v = 0; v < 2; ++v) {
        char what[64]; snprintf(what, sizeof what, "сц.36 легато %s", v ? "PIANO" : "GTR");
        ev e[8]; int m = 0;
        e[m++] = (ev){ 0, EV_ON, 48, 0.8, 0, 0 };
        e[m++] = (ev){ 0.9, EV_ON, 84, 0.8, 0, 0 };  e[m++] = (ev){ 0.95, EV_OFF, 48, 0, 0, 0 };
        e[m++] = (ev){ 1.9, EV_ON, 24, 0.8, 0, 0 };  e[m++] = (ev){ 1.95, EV_OFF, 84, 0, 0, 0 };
        e[m++] = (ev){ 3, EV_OFF, 24, 0, 0, 0 };
        scen s; scen_init(&s, 120, e, m, 4);
        scen_param(&s, STRUM_P_DIVISION, 2);
        scen_param(&s, STRUM_P_CHORD_MODE, STRUM_CG_TYPE); scen_param(&s, STRUM_P_VOICE, v);
        run(&s);
        static const int G2[] = { 48, 52, 60, 64, 67 }, G5[] = { 60, 64, 72, 76, 79 };
        static const int P2[] = { 48, 52, 55, 60 }, P5[] = { 84, 88, 91, 96 }, P0[] = { 24, 28, 31, 36 };
        const int *c2 = v ? P2 : G2, *c5 = v ? P5 : G5, *c0 = v ? P0 : G2;
        int nk = v ? 4 : 5, want = 0;
        const strum_step *d = &strum_factory_bank.slot[0].step[0], *u = &strum_factory_bank.slot[0].step[1];
        want += expect_feel(what, 120, c2, nk, d, 0, 0.5, 0, NULL) + expect_feel(what, 120, c2, nk, u, 0.5, 0.5, 0, NULL);
        want += expect_feel(what, 120, c5, nk, d, 1, 0.5, 0, NULL) + expect_feel(what, 120, c5, nk, u, 1.5, 0.5, 0, NULL);
        want += expect_feel(what, 120, c0, nk, d, 2, 0.5, 0, NULL) + expect_feel(what, 120, c0, nk, u, 2.5, 0.5, 0, NULL);
        CHECK(count_on(0, 4, 120) == want, "%s: note-on %d, ждали %d", what, count_on(0, 4, 120), want);
        check_pairs(what);
    }
}
/* Этап 19: 12 струн. Копия +12 — в сэмпл своей струны, та же сила, длина и note-off; нет копии выше 127 и совпадающей
 * с нотой аккорда; решается на старте удара; в Thru копий нет. */
static long long off_after(int i)                        /* сэмпл note-off ноты g_rec[i]; −1 — нет */
{
    for (int j = i + 1; j < g_nrec; ++j) if (!g_rec[j].on && g_rec[j].key == g_rec[i].key) return g_rec[j].t;
    return -1;
}
/* Каждая копия — пара своей струны (key − 12, не копия, тот же сэмпл и сила, тот же note-off; если струну раньше
 * оборвал её повтор — копия гаснет позже). Возвращает число копий
 * с on в [from, to) долей; *bad — копии без пары. */
static int copies_in(double from, double to, double tempo, int *bad)
{
    int c = 0;
    long long a = beat_to_sample(tempo, from), b = beat_to_sample(tempo, to);
    for (int i = 0; i < g_nrec; ++i) {
        if (!g_rec[i].on || !g_rec[i].copy) continue;
        int o = -1;
        for (int j = 0; j < g_nrec; ++j)
            if (g_rec[j].on && !g_rec[j].copy && g_rec[j].key == g_rec[i].key - 12 && g_rec[j].t == g_rec[i].t) o = j;
        long long fo = o >= 0 ? off_after(o) : -1, fc = off_after(i);
        /* струну оборвал её повтор в ударе без копии (12 струн выключили): копия доигрывает свою длину */
        bool cut = false;
        for (int j = 0; o >= 0 && j < g_nrec; ++j)
            if (g_rec[j].on && !g_rec[j].copy && g_rec[j].key == g_rec[o].key && g_rec[j].t == fo && j > o) cut = true;
        if (o < 0 || g_rec[o].vel != g_rec[i].vel || fc < 0 || !(fo == fc || (cut && fc > fo))) ++*bad;
        if (g_rec[i].t >= a && g_rec[i].t < b) c++;
    }
    return c;
}
static void test37(void)
{
    printf("сц.37 12 струн\n");
    /* A: 12 струн с начала, 1/2 на 120 (шаг 1 доля), аккорд 48 52 55 60 64 118: у 48 и 52 копии совпадают с 60 и 64,
     * у 118 — выше 127; копии 67, 72, 76 */
    static const int CH6[] = { 48, 52, 55, 60, 64, 118 };
    ev e[40]; int n = chord_evs(e, 0, CH6, 6, 0.0, 4.0, 0);
    scen s; scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_TWELVE, 1);
    compare_blocks("сц.37A", &s);
    s.blocks = (const int[]){ 256 }; s.nblocks = 1;
    run(&s);
    g_g0 = 0;
    for (int k = 0; k < 4; ++k) expect_stroke("сц.37A", 120, CH6, 6, k % 2, k, 1);
    int bad = 0, got = 0; static const int want[] = { 67, 72, 76 };
    int nc = copies_in(0, 4, 120, &bad);
    CHECK(nc == 12 && bad == 0, "сц.37A: копий %d (ждали 12), без пары %d", nc, bad);
    for (int i = 0; i < g_nrec; ++i)
        if (g_rec[i].on && g_rec[i].copy) for (int k = 0; k < 3; ++k) got += g_rec[i].key == want[k];
    CHECK(got == 12, "сц.37A: копии только 67, 72, 76 (%d из 12)", got);
    CHECK(count_on(0, 6, 120) == 4 * 9, "сц.37A: note-on %d, ждали 36", count_on(0, 6, 120));
    check_pairs("сц.37A");

    /* B: переключение посреди удара: вкл между 2-й и 3-й струной удара вниз на 2 — этот удар без копий, удар 3 с
     * копиями; выкл посреди удара вниз на 4 — он доигрывается с копиями, удар 5 без них. Аккорд 48 55 64: копии 60 67 76. */
    static const int CH3[] = { 48, 55, 64 };
    double ta = 2 + (my_off(0, 3, 1, 120, 1) + my_off(0, 3, 2, 120, 1)) / 2, tb = ta + 2;
    n = chord_evs(e, 0, CH3, 3, 0.0, 6.0, 0);
    e[n++] = (ev){ ta, EV_PARAM, 0, 1, STRUM_P_TWELVE, 0 };
    e[n++] = (ev){ tb, EV_PARAM, 0, 0, STRUM_P_TWELVE, 0 };
    scen_init(&s, 120, e, n, 8); scen_param(&s, STRUM_P_DIVISION, 1);
    compare_blocks("сц.37B", &s);
    s.blocks = (const int[]){ 256 }; s.nblocks = 1;
    run(&s);
    bad = 0;
    int c01 = copies_in(0, 2, 120, &bad), c2 = copies_in(2, 3, 120, &bad), c3 = copies_in(3, 4, 120, &bad),
        c4 = copies_in(4, 5, 120, &bad), c5 = copies_in(5, 6, 120, &bad);
    CHECK(c01 == 0 && c2 == 0 && c3 == 3 && c4 == 3 && c5 == 0 && bad == 0,
          "сц.37B: копии по ударам 0-1:%d 2:%d 3:%d 4:%d 5:%d (ждали 0 0 3 3 0), без пары %d", c01, c2, c3, c4, c5, bad);
    check_pairs("сц.37B");

    /* C: висящих нот нет. Gate 4 (ноты звучат через удары); смена аккорда на 2.5 (Chord Change «заново»), стоп
     * транспорта на 3.3. Затем Release Stops: всё отпущено после 1-й струны удара вверх — она и её копия гаснут своим
     * Gate, несыгранные струны (и их копии) не звучат. */
    static const int CH3B[] = { 50, 57, 62 };
    n = chord_evs(e, 0, CH3, 3, 0.0, 2.5, 0); n = chord_evs(e, n, CH3B, 3, 2.5, 5.0, 0);
    e[n++] = (ev){ 3.3, EV_FORGET, 0, 0, 0, 0 };
    scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4); scen_param(&s, STRUM_P_TWELVE, 1);
    run(&s);
    bad = 0;
    nc = copies_in(0, 3.3, 120, &bad);
    CHECK(nc > 0 && bad == 0 && count_on(3.31, 10, 120) == 0, "сц.37C: смена аккорда, стоп (копий %d, без пары %d)", nc, bad);
    check_pairs("сц.37C смена и стоп");
    double tr = 1 + (my_off(1, 3, 0, 120, 1) + my_off(1, 3, 1, 120, 1)) / 2;
    n = chord_evs(e, 0, CH3, 3, 0.0, tr, 0);
    scen_init(&s, 120, e, n, 10); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4); scen_param(&s, STRUM_P_TWELVE, 1);
    run(&s);
    bad = 0;
    nc = copies_in(0, 10, 120, &bad);
    CHECK(nc == 4 && bad == 0, "сц.37C Release Stops: копий %d (ждали 3 + 1), без пары %d", nc, bad);
    check_pairs("сц.37C Release Stops");

    /* D: с генератором (MODE TYPE, MAJ) при обоих VOICE: копии идут к нотам генератора, в пару. */
    for (int v = 0; v < 2; ++v) {
        static const int ONE[] = { 52 };
        n = chord_evs(e, 0, ONE, 1, 0.0, 4.0, 0);
        scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_TWELVE, 1);
        scen_param(&s, STRUM_P_CHORD_MODE, STRUM_CG_TYPE); scen_param(&s, STRUM_P_VOICE, v);
        run(&s);
        bad = 0;
        nc = copies_in(0, 4, 120, &bad);
        int ns = count_on(0, 4, 120) - nc;
        CHECK(nc > 0 && ns > 4 && bad == 0, "сц.37D VOICE %d: струн %d, копий %d, без пары %d", v, ns, nc, bad);
        check_pairs(v ? "сц.37D PIANO" : "сц.37D GTR");
    }

    /* E: Thru при 12 струнах — ноты насквозь как есть, копий нет; выход из Thru на 2 — бой снова с копиями. */
    n = chord_evs(e, 0, CH3, 3, 0.0, 4.0, 0);
    e[n++] = (ev){ 2, EV_PARAM, 0, 0, STRUM_P_THRU, 0 };
    scen_init(&s, 120, e, n, 6); scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_TWELVE, 1); scen_param(&s, STRUM_P_THRU, 1);
    run(&s);
    bad = 0;
    int ct = copies_in(0, 2, 120, &bad), ca = copies_in(2, 4, 120, &bad);
    CHECK(count_on(0, 2, 120) == 3 && ct == 0 && ca == 6 && bad == 0,
          "сц.37E: в Thru note-on %d, копий %d; после — %d (ждали 3, 0, 6; без пары %d)", count_on(0, 2, 120), ct, ca, bad);
    check_pairs("сц.37E");

    /* Сохранение: вкл переживает save → load; проект без id 28 (старый) открывается выключенным. */
    strum_params pv, rv; strum_params_defaults(&pv); pv.v[STRUM_I_TWELVE] = 1;
    static uint8_t buf[STRUM_STATE_MAX_BYTES]; static strum_bank b, rb; b = strum_factory_bank;
    size_t len = strum_state_save(&pv, &b, buf, sizeof buf);
    CHECK(len > 0 && strum_state_load(&rv, &rb, buf, len) && rv.v[STRUM_I_TWELVE] == 1, "сц.37: 12 Strings On сохраняется");
    int found = 0;
    for (size_t k = 20; k + 12 <= len && !found; k += 12)   /* записи параметров с байта 20: id (4 байта) + значение (8) */
        if (buf[k] == 28 && !buf[k + 1] && !buf[k + 2] && !buf[k + 3]) { buf[k] = 0xEE; found = 1; }
    CHECK(found && strum_state_load(&rv, &rb, buf, len) && rv.v[STRUM_I_TWELVE] == 0, "сц.37: старый проект без id 28 — выкл");
    char txt[16]; double tv = -1;
    strum_param_to_text(STRUM_I_TWELVE, 1, txt, sizeof txt);
    CHECK(!strcmp(txt, "On") && strum_param_from_text(STRUM_I_TWELVE, "Off", &tv) && tv == 0, "сц.37: текст 12 Strings «%s»", txt);
}

/* Этап 20: перебор — номера порядка струн в шаге. */
static strum_step pick_step(int type, double time, double shape, const char *ord)
{
    strum_step s = strum_step_default(type);
    s.st.time = time; s.st.shape = shape; s.pick = 1;
    for (int i = 0; i < 6; ++i) s.ord[i] = (uint8_t)(ord[i] - '0');
    return s;
}
/* Ждём ноту key в момент x удара шага (start, lim до следующего) с силой START→END по x. */
static void expect_pick(const char *what, int key, const strum_step *sp, double start, double lim, double x)
{
    double spb = SR * 60.0 / 120;
    double off = sp->st.time / 100.0 * STRUM_WINDOW * lim * pow(x, pow(2.0, sp->st.shape / 100.0));
    long long t = (long long)ceil((start + off) * spb);
    int i = find_on(key, t, 1);
    CHECK(i >= 0, "%s: нет note-on %d около %lld (x %.3f)", what, key, t, x);
    int v = (int)floor(sp->st.start + (sp->st.end - sp->st.start) * x + 0.5);
    if (i >= 0) CHECK((int)floor(g_rec[i].vel * 127 + 0.5) == v, "%s: key %d сила %d, ждали %d", what, key,
                      (int)floor(g_rec[i].vel * 127 + 0.5), v);
}
static void test38(void)
{
    printf("сц.38 перебор: номера порядка\n");
    /* аккорд C6 = E A D G B E (струны 6…1), 1/4 (шаг 0.5 доли), 120 BPM. Слот 1, 4 шага: */
    static strum_bank bk; bk = strum_factory_bank;
    strum_pattern *pt = &bk.slot[0];
    pt->len = 4;
    pt->step[0] = pick_step(STRUM_STEP_D, 100, 0, "100234");   /* бас, 3, 2, 1; струны 5 и 4 — 0 */
    pt->step[1] = pick_step(STRUM_STEP_U, 100, 0, "123451");   /* бас и 1-я вместе, остальные по номеру */
    pt->step[2] = pick_step(STRUM_STEP_D, 0, 80, "123456");    /* TIME 0 — всё разом */
    pt->step[3] = pick_step(STRUM_STEP_D, 100, 0, "100003");   /* пропуск номера: 1-я струна через TIME */
    ev e[20]; int n = chord_evs(e, 0, C6, 6, 0, 2, 0);
    scen s; scen_init(&s, 120, e, n, 3); scen_param(&s, STRUM_P_DIVISION, 2); s.bank = &bk;
    compare_blocks("сц.38", &s);
    run(&s);
    const char *w = "сц.38 «бас, 3, 2, 1»";
    expect_pick(w, 40, &pt->step[0], 0, 0.5, 0); expect_pick(w, 55, &pt->step[0], 0, 0.5, 1 / 3.0);
    expect_pick(w, 59, &pt->step[0], 0, 0.5, 2 / 3.0); expect_pick(w, 64, &pt->step[0], 0, 0.5, 1);
    CHECK(count_on(0, 0.5, 120) == 4, "%s: 4 струны, номер 0 молчит (%d)", w, count_on(0, 0.5, 120));
    w = "сц.38 бас и 1-я с одним номером";
    int a = find_on(40, (long long)ceil(0.5 * SR / 2), 1), b = find_on(64, (long long)ceil(0.5 * SR / 2), 1);
    CHECK(a >= 0 && b >= 0 && g_rec[a].t == g_rec[b].t, "%s: в один сэмпл", w);
    for (int i = 1; i < 5; ++i) expect_pick(w, C6[i], &pt->step[1], 0.5, 0.5, i / 4.0);
    CHECK(count_on(0.5, 1.0, 120) == 6, "%s: 6 струн (%d)", w, count_on(0.5, 1.0, 120));
    w = "сц.38 TIME 0";
    for (int i = 0; i < 6; ++i) CHECK(find_on(C6[i], (long long)ceil(1.0 * SR / 2), 0) >= 0, "%s: %d в сэмпл удара", w, C6[i]);
    w = "сц.38 пропуск номера";
    expect_pick(w, 40, &pt->step[3], 1.5, 0.5, 0); expect_pick(w, 64, &pt->step[3], 1.5, 0.5, 1);
    CHECK(count_on(1.5, 2.0, 120) == 2, "%s: 2 струны (%d)", w, count_on(1.5, 2.0, 120));
    check_pairs("сц.38");

    /* 12 струн (этап 19): копия +12 каждой сыгранной струны — в тот же сэмпл, что своя струна; у молчащих копий нет */
    scen_param(&s, STRUM_P_TWELVE, 1);
    run(&s);
    int orig = 0, paired = 0, copies = 0;
    for (int i = 0; i < g_nrec; ++i) {
        if (!g_rec[i].on) continue;
        if (g_rec[i].copy) { copies++; continue; }
        orig++;
        for (int j = 0; j < g_nrec; ++j)
            if (g_rec[j].on && g_rec[j].copy && g_rec[j].key == g_rec[i].key + 12 && g_rec[j].t == g_rec[i].t) { paired++; break; }
    }
    CHECK(orig == 18 && paired == orig && copies == orig, "сц.38: копии 12 струн за своей струной: струн %d, с копией %d, копий %d",
          orig, paired, copies);
    check_pairs("сц.38 12 струн");

    /* Номера по умолчанию звучат как направление и STR: раскладка с pick 1 = раскладка с pick 0 — на образце из
     * 6 струн и на аккордах из 1-6 нот у всех STR (этап 24: номера ложатся на ноты аккорда). */
    bool same = true;
    double bpms = 120 / 60000.0;
    for (int t = 0; t < 3; ++t)
        for (int sr = 0; sr < STRUM_STR_N; ++sr)
            for (int nn = 1; nn <= 6; ++nn) {
                strum_step p0 = strum_step_default(t); p0.str = sr; p0.st.shape = -37; p0.st.time = 61;
                strum_step p1 = p0; p1.pick = 1; strum_step_default_ord(&p0, p1.ord);
                int s0[6], s1[6]; double o0[6], o1[6], l0, l1; float v0[6], v1[6];
                uint32_t q0 = 11, q1 = 11; strum_feel f0 = { 0.5, 7, 9, &q0 }, f1 = { 0.5, 7, 9, &q1 };
                static const float hv[6] = { 0.9f, 0.3f, 0.5f, 1.0f, 0.7f, 0.2f };
                int m0 = strum_step_layout(&p0, nn, bpms, 0.3, 0.4, &f0, hv, s0, o0, v0, &l0);
                int m1 = strum_step_layout(&p1, nn, bpms, 0.3, 0.4, &f1, hv, s1, o1, v1, &l1);
                bool ok = m0 == m1 && l0 == l1 && q0 == q1;
                for (int k = 0; ok && k < m0; ++k) ok = s0[k] == s1[k] && o0[k] == o1[k] && v0[k] == v1[k];
                if (!ok) { same = false; printf("  тип %d STR %d нот %d: m %d/%d\n", t, sr, nn, m0, m1); }
            }
    CHECK(same, "сц.38: номера по умолчанию = старый порядок (с разбросом, Follow)");
    uint8_t o[6]; strum_step u = strum_step_default(STRUM_STEP_U); u.str = STRUM_STR_HIGH;
    strum_step_default_ord(&u, o);
    CHECK(o[0] == 0 && o[2] == 0 && o[3] == 3 && o[4] == 2 && o[5] == 1, "сц.38: вверх HIGH → 0 0 0 3 2 1");

    /* старый проект и файл банка (поля 1-7, без номеров): pick 0, звук прежний; круг нового — номера целы */
    static uint8_t m[256]; uint8_t *z = m;
    memcpy(z, "STRM", 4); z += 4; z = w32(z, 1);
    z = w32(z, STRUM_STATE_BLOCK_BANK); uint8_t *blen = z; z += 4; uint8_t *body = z;
    z = w32(z, 1); z = w32(z, 2); z = w32(z, 1); z = w32(z, 3);
    z = w32(z, STRUM_SF_TYPE); z = w64(z, STRUM_STEP_D); z = w32(z, STRUM_SF_STR); z = w64(z, STRUM_STR_LOW);
    z = w32(z, STRUM_SF_TIME); z = w64(z, 40);
    w32(blen, (uint32_t)(z - body));
    static strum_bank r;
    strum_params pp;
    CHECK(strum_state_load(&pp, &r, m, (size_t)(z - m)) && r.slot[0].step[0].pick == 0 && r.slot[0].step[0].str == STRUM_STR_LOW &&
          r.slot[0].step[0].st.time == 40 && r.slot[0].step[1].pick == 0, "сц.38: старый проект — pick 0, STR LOW");
    CHECK(strum_state_load_bank(&r, m, (size_t)(z - m)) && r.slot[0].step[0].pick == 0, "сц.38: старый файл банка — pick 0");
    static uint8_t big[STRUM_STATE_MAX_BYTES];
    size_t len = strum_state_save(&pp, &bk, big, sizeof big);
    CHECK(len > 0 && strum_state_load(&pp, &r, big, len) && bank_eq(&r, &bk), "сц.38: номера переживают сохранение");
}

/* сц.39 (этап 21): ритм не сбивается. Смена слота посреди ноты: моменты на сетке, шаг рисунка — счётчик от нажатия %
 * длина нового слота. Перескоки курсора посреди ноты (вперёд и назад, мимо сетки), пуск с другого места с нотой,
 * догнанной в точке пуска (Live: note-on в точке старта, не на сетке), Division 1/8 со swing и 1/4T. */
static void test39(void)
{
    printf("сц.39 смена слота и перескоки посреди ноты\n");
    static hostsc h; static const int b256[] = { 256 }, bvar[] = { 100, 1, 512, 33, 256, 7 };
    static const tseg t120[] = { { 0, 120, 120 } };
    hev e[32]; int ne;
    long long t[512]; int dir[512];

    /* аккорд на 3-й доле (позиция 2.0), слот 1 → слот 2 на 5.3 (между ударами) → слот 8 на 9.5 (в сэмпле удара) */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1; h.jump_at = -1;
    h.seg = t120; h.nseg = 1; h.blocks = bvar; h.nblocks = 6;
    long long on = 48000, off = 14 * 24000 + 5000;
    h.total = off + 48000; host_build(&h);
    ne = chord_hev(e, on, off);
    e[ne++] = (hev){ host_sample(5.3), STRUM_IN_PARAM, STRUM_I_SLOT, 1 };
    e[ne++] = (hev){ host_sample(9.5), STRUM_IN_PARAM, STRUM_I_SLOT, 7 };
    for (int a = 1; a < ne; ++a) { hev x = e[a]; int b = a; while (b > 0 && e[b - 1].t > x.t) { e[b] = e[b - 1]; --b; } e[b] = x; }
    run_host(&h, e, ne, 2);
    int ns = strokes(t, dir, 512), k = 0, bad = 0;
    for (int j = 0; 2.0 + j * 0.5 < 14.2; ++j) {
        double b = 2.0 + j * 0.5;
        int sl = b < 5.3 ? 0 : b < 9.5 ? 1 : 7;
        char c = PAT[sl][j % (int)strlen(PAT[sl])];
        if (c == '-') continue;
        long long want = host_sample(b);
        if (k >= ns || llabs(t[k] - want) > 1 || dir[k] != (c == 'U' ? STRUM_UP : STRUM_DOWN))
            if (bad++ < 5) printf("  сц.39 смена слота: шаг %d (%.2f, слот %d «%c») — удар %lld\n", j, b, sl + 1, c, k < ns ? t[k] : -1);
        ++k;
    }
    CHECK(bad == 0 && k == ns, "сц.39 смена слота: ударов %d, ждали %d, не на месте %d", ns, k, bad);
    check_pairs("сц.39 смена слота");

    /* перескоки посреди ноты: вперёд 3.3 → 17.15, назад 3.3 → 0.83 (щелчок по таймлайну) — оба мимо сетки 1/4 */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1;
    h.seg = t120; h.nseg = 1; h.blocks = b256; h.nblocks = 1;
    h.jump_at = (long long)(3.3 * 24000); h.jump_to = 17.15;
    h.total = 12 * 24000 + 48000; host_build(&h);
    ne = chord_hev(e, 0, 12 * 24000);
    run_host(&h, e, ne, 2);
    grid_check("сц.39 перескок вперёд", 0, 12 * 24000, 0.5, 0);
    h.jump_to = 0.83; host_build(&h);
    run_host(&h, e, ne, 2);
    grid_check("сц.39 перескок назад", 0, 12 * 24000, 0.5, 0);

    /* стоп, курсор на 6.3, пуск: Live догоняет длинную ноту — note-on в точке пуска */
    memset(&h, 0, sizeof h); h.stop_from = 0; h.stop_to = 24000; h.start_pos = 6.3; h.jump_at = -1;
    h.seg = t120; h.nseg = 1; h.blocks = b256; h.nblocks = 1;
    h.total = 10 * 24000; host_build(&h);
    ne = chord_hev(e, 24000, 9 * 24000);
    run_host(&h, e, ne, 2);
    grid_check("сц.39 пуск с 6.3, нота догнана", 24000, 9 * 24000, 0.5, 0);

    /* 1/8 со swing 50 и перескоком мимо сетки: оттяжка — у нечётных восьмых транспорта */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1;
    h.seg = t120; h.nseg = 1; h.blocks = bvar; h.nblocks = 6;
    h.jump_at = (long long)(2.6 * 24000); h.jump_to = 9.43;
    h.total = 8 * 24000 + 48000; host_build(&h);
    ne = 0;
    e[ne++] = (hev){ 0, STRUM_IN_PARAM, STRUM_I_SWING, 50 };
    ne += chord_hev(e + ne, 0, 8 * 24000);
    run_host(&h, e, ne, 3);
    grid_check("сц.39 1/8 swing 50, перескок", 0, 8 * 24000, 0.25, 50);

    /* дрожание позиции ±5 сэмплов на стыке блоков: ни одного пропуска, удары ровно через шаг (дрожание — не перескок:
     * привязка сетки не двигается; взята она с первого блока, поэтому вся сетка может стоять на дрожание раньше/позже) */
    for (int bl = 0; bl < 2; ++bl) {
        memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1; h.jump_at = -1; h.jitter = 5;
        h.seg = t120; h.nseg = 1; h.blocks = bl ? bvar : b256; h.nblocks = bl ? 6 : 1;
        h.total = 40 * 24000 + 48000; host_build(&h);
        ne = chord_hev(e, 0, 40 * 24000 + 5000);
        run_host(&h, e, ne, 2);
        ns = strokes(t, dir, 512); bad = 0;
        for (int q = 0; q < ns; ++q)
            if ((q > 0 && llabs(t[q] - t[1] - (q - 1) * 12000) > 1) || llabs(t[q] - q * 12000) > 6 ||
                dir[q] != (q % 2 ? STRUM_UP : STRUM_DOWN))
                if (bad++ < 5) printf("  сц.39 дрожание: удар %d в %lld, ждали %lld\n", q, t[q], q * 12000LL);
        CHECK(ns == 81 && bad == 0, "сц.39 дрожание позиции ±5 сэмплов (%s): ударов %d из 81, не на месте %d",
              bl ? "разные блоки" : "256", ns, bad);
        check_pairs("сц.39 дрожание");
    }

    /* 1/4T (шаг 1/3 доли), перескок мимо сетки */
    memset(&h, 0, sizeof h); h.stop_from = h.stop_to = -1;
    h.seg = t120; h.nseg = 1; h.blocks = bvar; h.nblocks = 6;
    h.jump_at = (long long)(2.6 * 24000); h.jump_to = 5.05;
    h.total = 8 * 24000 + 48000; host_build(&h);
    ne = chord_hev(e, 0, 8 * 24000);
    run_host(&h, e, ne, 5);
    grid_check("сц.39 1/4T, перескок", 0, 8 * 24000, 1 / 3.0, 0);
}

/* ---------- сц.40 Legato (этап 23) ---------- */
static bool is_on_at(long long t, int not_i)   /* note-on другой ноты в сэмпл t */
{
    for (int j = 0; j < g_nrec; ++j) if (j != not_i && g_rec[j].on && g_rec[j].t == t) return true;
    return false;
}
/* Линия Legato: каждая нота (кроме глушения — 35 мс, и копий 12 струн — их сверяет своя проверка) с note-on в [a, b)
 * гаснет ровно в сэмпл следующего note-on после неё или в ближайшей границе bound[] (пауза, конец боя; ±1 сэмпл: граница
 * посчитана тестом, а не взята из выхода), что раньше. */
static void legato_line(const char *what, long long a, long long b, const long long *bound, int nb)
{
    int bad = 0, seen = 0;
    long long mute = (long long)floor(STRUM_MUTE_LEN_MS / 1000.0 * SR + 0.5);
    for (int i = 0; i < g_nrec; ++i) {
        const rec *r = &g_rec[i];
        if (!r->on || r->copy || r->t < a || r->t >= b) continue;
        long long off = off_after(i), want = -1;
        bool bnd = false;
        if (off >= 0 && llabs(off - r->t - mute) <= 2) continue;
        for (int j = 0; j < g_nrec; ++j)
            if (g_rec[j].on && g_rec[j].t > r->t && (want < 0 || g_rec[j].t < want)) want = g_rec[j].t;
        for (int k = 0; k < nb; ++k) if (bound[k] > r->t && (want < 0 || bound[k] < want)) { want = bound[k]; bnd = true; }
        seen++;
        if (bnd ? llabs(off - want) > 1 : off != want) { bad++; if (bad <= 4) printf("  %s: нота %d с %lld гаснет в %lld, ждали %lld\n", what, r->key, r->t, off, want); }
    }
    CHECK(bad == 0 && seen > 0, "%s: каждая нота — до следующей (%d нот, ошибок %d)", what, seen, bad);
}
static long long smp(double beat) { return (long long)ceil(beat * SR / 2); }   /* 120 BPM */
static void test40(void)
{
    printf("сц.40 Legato: нота до следующей ноты\n");
    /* C6, 1/4 (шаг 0.5), 120 BPM, GATE 4 (в Legato не действует). Слот 1, 5 шагов: перебор «бас, 3, 2, 1»; вверх с
     * двумя струнами под одним номером (1-2-2-3); глушение; TIME 0 — всё разом; пауза. Цикл 2.5 доли, два цикла. */
    static strum_bank bk; bk = strum_factory_bank;
    strum_pattern *pt = &bk.slot[0];
    pt->len = 5;
    pt->step[0] = pick_step(STRUM_STEP_D, 100, 0, "100234");
    pt->step[1] = pick_step(STRUM_STEP_U, 100, 0, "122300");
    pt->step[2] = strum_step_default(STRUM_STEP_X);
    pt->step[3] = pick_step(STRUM_STEP_D, 0, 0, "111111");
    pt->step[4] = strum_step_default(STRUM_STEP_REST);
    ev e[40]; int n = chord_evs(e, 0, C6, 6, 0, 5, 0);
    scen s; scen_init(&s, 120, e, n, 7); scen_param(&s, STRUM_P_DIVISION, 2); s.bank = &bk;
    scen_param(&s, STRUM_P_GATE, 4); scen_param(&s, STRUM_P_LEGATO, 1);
    compare_blocks("сц.40", &s);
    run(&s);
    check_pairs("сц.40");
    long long rest[] = { smp(2.0), smp(4.5) };
    legato_line("сц.40 перебор", 0, smp(5), rest, 2);
    /* шаг 1 (вверх, номера 1-2-2-3 по 6-й, 5-й, 4-й, 3-й): 5-я и 4-я — в один сэмпл, гаснут вместе на 3-й */
    long long t2 = smp(0.5 + 0.2375);
    int a = find_on(45, t2, 1), b = find_on(50, t2, 1);
    CHECK(a >= 0 && b >= 0 && g_rec[a].t == g_rec[b].t && off_after(a) == off_after(b) && find_on(55, off_after(a), 0) >= 0,
          "сц.40: номер 2 у двух струн — вместе звучат и вместе гаснут на номере 3");
    /* последняя нота шага 0 (1-я струна) — до первой ноты шага 1 (6-я струна, в начале удара) */
    a = find_on(64, smp(0.475), 1);
    CHECK(a >= 0 && off_after(a) == smp(0.5) && find_on(40, smp(0.5), 0) >= 0,
          "сц.40: последняя нота шага — до первой ноты следующего (%lld)", a >= 0 ? off_after(a) : -1);
    /* последняя нота шага 1 гаснет на первой струне глушения; TIME 0 — все 6 вместе до начала паузы */
    a = find_on(55, smp(0.975), 1);
    CHECK(a >= 0 && off_after(a) == smp(1.0), "сц.40: глушение обрывает линию (%lld)", a >= 0 ? off_after(a) : -1);
    int all = 0;
    for (int i = 0; i < 6; ++i) { int k = find_on(C6[i], smp(1.5), 1); all += k >= 0 && llabs(off_after(k) - smp(2.0)) <= 1; }
    CHECK(all == 6, "сц.40: TIME 0 — все 6 вместе до паузы (%d)", all);
    CHECK(count_on(0, 5, 120) == 2 * (4 + 4 + 6 + 6), "сц.40: нот %d", count_on(0, 5, 120));

    /* Разброс HUM T 20, 40 зёрен: пары целы (нулевых нет), каждая нота гаснет на note-on другой ноты или на паузе */
    scen_param(&s, STRUM_P_HUM_T, 20);
    compare_blocks("сц.40 HUM T", &s);
    int lone = 0, zero = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        s.seed = seed;
        run(&s);
        check_pairs("сц.40 HUM T");
        for (int i = 0; i < g_nrec; ++i) {
            if (!g_rec[i].on) continue;
            long long off = off_after(i);
            zero += off == g_rec[i].t;
            if (off - g_rec[i].t > 1600 && off - g_rec[i].t < 1760) continue;   /* глушение, 35 мс */
            if (llabs(off - smp(2.0)) <= 1 || llabs(off - smp(4.5)) <= 1 || is_on_at(off, i)) continue;
            lone++;
        }
    }
    CHECK(lone == 0 && zero == 0, "сц.40 HUM T: ноты гаснут на следующей ноте (%d мимо, нулевых %d)", lone, zero);
    s.seed = 0;
    scen_param(&s, STRUM_P_HUM_T, 0);
    /* ноты разных групп ближе eps (2 сэмпла) — один момент: нота не гаснет на соседке в тот же сэмпл */
    {
        double eps = 2.0 / 24000, o[3] = { 0, 0.5 * eps, 0.2 }, en[3]; int gr[3] = { 1, 2, 3 };
        strum_legato_ends(3, o, gr, eps, en);
        CHECK(en[0] == 0.2 && en[1] == 0.2 && isinf(en[2]), "сц.40: ноты ближе 2 сэмплов — один момент (%g %g %g)", en[0], en[1], en[2]);
    }

    /* 12 струн: копия гаснет вместе со своей струной */
    scen_param(&s, STRUM_P_TWELVE, 1);
    run(&s);
    check_pairs("сц.40 12 струн");
    int cp = 0, cpok = 0;
    for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].copy) {
        cp++;
        int o = find_on(g_rec[i].key - 12, g_rec[i].t, 0);
        cpok += o >= 0 && off_after(o) == off_after(i);
    }
    CHECK(cp > 0 && cp == cpok, "сц.40: копии 12 струн гаснут со своей струной (%d из %d)", cpok, cp);

    /* Заводской DU, отпускание: Release Stops вкл и выкл — хвост гаснет на месте следующего шага, ничего не висит.
     * 1.3 — после удара вверх в 1.0; 1.02 — посреди него (вкл: несыгранные отменены, сыгранные — до мест отменённых). */
    static const double rel[] = { 1.3, 1.02 };
    for (int rs = 0; rs < 2; ++rs)
        for (int q = 0; q < 2; ++q) {
            ev f[20]; int m = chord_evs(f, 0, C6, 6, 0, rel[q], 0);
            scen t; scen_init(&t, 120, f, m, 3); scen_param(&t, STRUM_P_DIVISION, 2); scen_param(&t, STRUM_P_LEGATO, 1);
            scen_param(&t, STRUM_P_RELEASE_STOPS, rs);
            compare_blocks("сц.40 отпускание", &t);
            run(&t);
            char w[64]; snprintf(w, sizeof w, "сц.40 отпускание %.2f, Release Stops %d", rel[q], rs);
            check_pairs(w);
            long long last = 0;
            for (int i = 0; i < g_nrec; ++i) if (g_rec[i].t > last) last = g_rec[i].t;
            long long want = q == 1 && rs ? -1 : smp(1.5);
            if (want > 0) CHECK(llabs(last - want) <= 1, "%s: последнее событие %lld, ждали конец на 1.5 (%lld)", w, last, want);
            else CHECK(last < smp(1.5), "%s: последнее событие %lld — до 1.5", w, last);
            long long end[] = { smp(1.5) };
            if (q == 0) legato_line(w, 0, smp(1.5), end, 1);
        }

    /* Legato выкл в 1.25: обычный удар в 1.5 закрывает хвост на своей первой ноте; Thru и стоп транспорта с открытым
     * хвостом — ничего не висит */
    {
        ev f[24]; int m = chord_evs(f, 0, C6, 6, 0, 3, 0);
        f[m++] = (ev){ 1.25, EV_PARAM, 0, 0, STRUM_P_LEGATO, 0 };
        scen t; scen_init(&t, 120, f, m, 4); scen_param(&t, STRUM_P_DIVISION, 2); scen_param(&t, STRUM_P_LEGATO, 1);
        run(&t);
        check_pairs("сц.40 Legato выкл");
        int z = find_on(64, smp(1.0 + 0.19 * 0.95 * 0.5), 1);   /* удар вниз в 1.0: 1-я струна — последняя */
        CHECK(z >= 0 && off_after(z) == smp(1.5), "сц.40: выкл — хвост до первой ноты обычного удара (%lld)", z >= 0 ? off_after(z) : -1);
        f[m - 1] = (ev){ 1.25, EV_PARAM, 0, 1, STRUM_P_THRU, 0 };
        run(&t);
        check_pairs("сц.40 Thru с хвостом");
        f[m - 1] = (ev){ 1.25, EV_FORGET, 0, 0, 0, 0 };
        run(&t);
        check_pairs("сц.40 стоп с хвостом");
    }
    /* значение сохраняется и читается текстом */
    char txt[16]; double tv;
    strum_param_to_text(STRUM_I_LEGATO, 1, txt, sizeof txt);
    CHECK(!strcmp(txt, "On") && strum_param_from_text(STRUM_I_LEGATO, "Off", &tv) && tv == 0, "сц.40: текст Legato «%s»", txt);
}

/* Этап 24: номера 6 струн на аккорде меньше 6 нот — шаг не молчит. */
static bool ord_is(const char *ord, int n, const char *want, const char *live)
{
    uint8_t o[6], no[6]; int src[6]; bool lv[6] = { false };
    for (int i = 0; i < 6; ++i) o[i] = (uint8_t)(ord[i] - '0');
    strum_ord_map(o, n, no, src);
    for (int i = 0; i < n; ++i) if (src[i] >= 0) lv[src[i]] = true;
    bool ok = true;
    for (int i = 0; i < 6; ++i) ok &= (i < n ? no[i] == want[i] - '0' : no[i] == 0) && lv[i] == (live[i] == '1');
    if (!ok) printf("  %s на %d нотах: %d%d%d%d%d%d\n", ord, n, no[0], no[1], no[2], no[3], no[4], no[5]);
    return ok;
}
static void test41(void)
{
    printf("сц.41 номера порядка на аккорде меньше 6 нот\n");
    /* раскладка: струны 1-3 снизу — на нижние ноты, 4-6 — на верхние; нота — меньший номер; выпавшие номера сжимаются */
    CHECK(ord_is("000123", 3, "123", "000111"), "сц.41: вниз по верхним на трезвучии — все 3 ноты");
    CHECK(ord_is("000321", 3, "321", "000111"), "сц.41: вверх по верхним на трезвучии — все 3 ноты");
    CHECK(ord_is("000321", 4, "0321", "000111"), "сц.41: вверх по верхним на 4 нотах — верхние 3");
    CHECK(ord_is("123000", 4, "1230", "111000"), "сц.41: вниз по нижним на 4 нотах — нижние 3");
    CHECK(ord_is("123456", 4, "1234", "111001"), "сц.41: вниз все на 4 нотах — 1 2 3 4, номера 4 и 5 выпали");
    CHECK(ord_is("654321", 4, "4321", "100111"), "сц.41: вверх все на 4 нотах — 4 3 2 1");
    CHECK(ord_is("123456", 5, "12345", "111011"), "сц.41: вниз все на 5 нотах");
    CHECK(ord_is("100204", 4, "1204", "100101"), "сц.41: пропуск номера 3 (нет ни на одной струне) — пауза остаётся");
    CHECK(ord_is("123456", 1, "1", "100000"), "сц.41: одна нота — меньший номер");
    CHECK(ord_is("100234", 6, "100234", "100111"), "сц.41: 6 нот — как есть");

    /* через ядро: шаг 2 слота 7 (вверх по верхним) после правки номера (pick 1) на трезвучии и на 4 нотах */
    static strum_bank bk; bk = strum_factory_bank;
    strum_pattern *pt = &bk.slot[0];
    pt->len = 2;
    pt->step[0] = pick_step(STRUM_STEP_U, 100, 0, "000321");
    pt->step[1] = pick_step(STRUM_STEP_D, 100, 0, "000123");
    static const int C3[3] = { 48, 52, 55 }, C4[4] = { 48, 52, 55, 60 };
    for (int c = 0; c < 2; ++c) {
        const int *k = c ? C4 : C3; int nk = c ? 4 : 3;
        ev e[12]; int n = chord_evs(e, 0, k, nk, 0, 1, 0);
        scen s; scen_init(&s, 120, e, n, 2); scen_param(&s, STRUM_P_DIVISION, 2); s.bank = &bk;
        compare_blocks("сц.41", &s);
        run(&s);
        const char *w = c ? "сц.41 4 ноты" : "сц.41 трезвучие";
        /* вверх: верхняя нота первой, третья сверху — через TIME; вниз — наоборот */
        expect_pick(w, k[nk - 1], &pt->step[0], 0, 0.5, 0); expect_pick(w, k[nk - 2], &pt->step[0], 0, 0.5, 0.5);
        expect_pick(w, k[nk - 3], &pt->step[0], 0, 0.5, 1);
        expect_pick(w, k[nk - 3], &pt->step[1], 0.5, 0.5, 0); expect_pick(w, k[nk - 1], &pt->step[1], 0.5, 0.5, 1);
        CHECK(count_on(0, 0.5, 120) == 3 && count_on(0.5, 1.0, 120) == 3, "%s: по 3 ноты в ударе (%d, %d)", w,
              count_on(0, 0.5, 120), count_on(0.5, 1.0, 120));
        check_pairs(w);
        /* Legato (этап 23): группы — номера нот на этом аккорде, а не сырые номера струн (у нот трезвучия струны 1-3
         * с номером 0): каждая нота гаснет на следующей */
        scen_param(&s, STRUM_P_LEGATO, 1);
        run(&s);
        char wl[48]; snprintf(wl, sizeof wl, "%s, Legato", w);
        check_pairs(wl);
        long long end[] = { smp(1.0) };
        legato_line(wl, 0, smp(1.0), end, 1);
    }
}

/* Этап 27: VOICE PWR — пауэр-аккорд: тоника на E (лады 0-4) или A (0-6), квинта, октава; терции и прочие звуки
 * отброшены. Источник — генератор TYPE / SCALE (с октавой клавиши, предел 40-86) или VOICED (нижняя нажатая). */
static void test42(void)
{
    printf("сц.42 VOICE PWR\n");
    int bad = 0;
    for (int r = 0; r < 12; ++r) {                       /* все 12 тоник, любой набор интервалов */
        static const int IV[] = { 0, 3, 4, 10, 14 };
        int out[6], n = chordgen_voice(STRUM_VOICE_PWR, false, r, IV, 5, out);
        int fe = (r - 40 % 12 + 12) % 12, fa = (r - 45 % 12 + 12) % 12;
        int base = fe <= 4 ? 40 + fe : 45 + fa;
        bool ok = n == 3 && out[0] == base && out[1] == base + 7 && out[2] == base + 12 && out[0] % 12 == r && base >= 40 && base <= 51;
        if (!ok && bad++ < 4) printf("  тоника %d: %d нот, %d %d %d\n", r, n, out[0], out[1], out[2]);
    }
    CHECK(bad == 0, "сц.42: 12 тоник — тоника 40-51, +7, +12 (%d не так)", bad);
    /* TYPE: любые типы от опорной октавы — без терций; точечно C E F D# */
    static const struct { int type, key, w[3]; } T[] = {
        { 0, 48, { 48, 55, 60 } }, { 0, 52, { 40, 47, 52 } }, { 1, 53, { 41, 48, 53 } }, { 4, 51, { 51, 58, 63 } },
        { 1, 57, { 45, 52, 57 } }, { 8, 55, { 43, 50, 55 } }, { 10, 50, { 50, 57, 62 } },
    };
    for (int i = 0; i < (int)(sizeof T / sizeof T[0]); ++i) {
        strum_chordgen g = { STRUM_CG_TYPE, T[i].type, 0, 0, STRUM_VOICE_PWR, 0, 0 };
        strum_held h[6]; int key = T[i].key, n = gen_keys(&g, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, T[i].w, 3), "сц.42: TYPE %s от %d — %d %d %d (получили %d нот, нижняя %d)",
              strum_chord_type_names[T[i].type], key, T[i].w[0], T[i].w[1], T[i].w[2], n, h[0].key);
    }
    /* SCALE C MAJ: B (уменьшённая ступень) — тоже чистая квинта: 47 54 59 */
    {
        strum_chordgen g = { STRUM_CG_SCALE, 0, 0, 0, STRUM_VOICE_PWR, 0, 0 };
        static const int W[] = { 47, 54, 59 };
        strum_held h[6]; int key = 59, n = gen_keys(&g, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, W, 3), "сц.42: SCALE C MAJ, B — 47 54 59");
    }
    /* октава клавиши: C3 → +12; C5 → упирается в 86 (72 79 84); C0 → вниз некуда (48) */
    {
        strum_chordgen g = { STRUM_CG_TYPE, 0, 0, 0, STRUM_VOICE_PWR, 0, 0 };
        static const int K[] = { 60, 84, 24, 120 }, W[][3] = { { 60, 67, 72 }, { 72, 79, 84 }, { 48, 55, 60 }, { 72, 79, 84 } };
        for (int j = 0; j < 4; ++j) {
            strum_held h[6]; int key = K[j], n = gen_keys(&g, &key, NULL, 1, 0, h);
            CHECK(keys_are(h, n, W[j], 3), "сц.42: PWR C от клавиши %d — нижняя %d (получили %d)", key, W[j][0], h[0].key);
        }
        int over = 0;
        for (int key = 0; key < 128; ++key) {
            strum_held h[6]; int n = gen_keys(&g, &key, NULL, 1, 0, h);
            over += n != 3 || h[0].key < 40 || h[2].key > 86;
        }
        CHECK(over == 0, "сц.42: от любой клавиши 0-127 — 3 ноты в 40-86 (%d не так)", over);
    }
    /* VOICED: тоника — нижняя нажатая, без сдвига; канал и велосити — нажатой ноты того же звука, квинта без
     * нажатой — от баса; AS PLAYED — как нажат */
    {
        static const int CM[] = { 60, 64, 67 }, AM[] = { 57, 60, 64 }, WC[] = { 48, 55, 60 }, WA[] = { 45, 52, 57 };
        static const float VEL[] = { 0.2f, 0.5f, 0.9f };
        strum_chordgen g = { STRUM_CG_OFF, 0, 0, 0, STRUM_VOICE_PWR, STRUM_VIN_VOICED, 0 };
        strum_held h[6]; int n = gen_keys(&g, CM, VEL, 3, 2, h);
        CHECK(keys_are(h, n, WC, 3) && h[0].vel == 0.2f && h[1].vel == 0.9f && h[2].vel == 0.2f && h[1].ch == 2,
              "сц.42: VOICED C E G — 48 55 60, велосити C G C");
        n = gen_keys(&g, AM, VEL, 3, 0, h);
        CHECK(keys_are(h, n, WA, 3) && h[1].vel == 0.9f, "сц.42: VOICED A C E — 45 52 57, квинта — велосити E");
        g.input = STRUM_VIN_AS_PLAYED;
        n = gen_keys(&g, CM, VEL, 3, 0, h);
        CHECK(keys_are(h, n, CM, 3), "сц.42: AS PLAYED — как нажат, PWR не действует");
    }
    /* в бою: TYPE MAJ PWR, клавиша C, слот 1 — удары только по 48 55 60, 3 струны на удар, пары on/off */
    {
        ev e[2] = { { 0, EV_ON, 48, 0.8, 0, 0 }, { 2, EV_OFF, 48, 0, 0, 0 } };
        scen s; scen_init(&s, 120, e, 2, 3);
        scen_param(&s, STRUM_P_DIVISION, 2);
        scen_param(&s, STRUM_P_CHORD_MODE, STRUM_CG_TYPE); scen_param(&s, STRUM_P_VOICE, STRUM_VOICE_PWR);
        compare_blocks("сц.42 бой", &s);
        run(&s);
        int other = 0;
        for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].key != 48 && g_rec[i].key != 55 && g_rec[i].key != 60) ++other;
        CHECK(count_on(0, 2, 120) == 12 && other == 0, "сц.42 бой: note-on %d (ждали 12: 4 удара по 3), чужих %d",
              count_on(0, 2, 120), other);
        check_pairs("сц.42 бой");
    }
    /* текст параметра и предел: PWR = 2 */
    double v = -1;
    char txt[32]; strum_param_to_text(STRUM_I_VOICE, 2, txt, sizeof txt);
    CHECK(!strcmp(txt, "PWR") && strum_param_from_text(STRUM_I_VOICE, "PWR", &v) && v == 2, "сц.42: текст Voice 2 — %s", txt);
}

/* Этап 27, добавки: PWR2 — тоника и квинта; Low String D (Drop D) — у PWR тоника на D (38, лады 0-6) или A (0-4),
 * предел снизу 38; GTR и PIANO Low String не читают. */
static void test43(void)
{
    printf("сц.43 PWR2 и Drop D\n");
    {
        strum_chordgen g = { STRUM_CG_TYPE, 1, 0, 0, STRUM_VOICE_PWR2, 0, 0 };
        static const int W[] = { 48, 55 }, WA[] = { 45, 52 };
        strum_held h[6]; int key = 48, n = gen_keys(&g, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, W, 2), "сц.43: PWR2 C MIN — 48 55 (%d нот)", n);
        key = 57; n = gen_keys(&g, &key, NULL, 1, 0, h);
        CHECK(keys_are(h, n, WA, 2), "сц.43: PWR2 A — 45 52");
        static const int CM[] = { 60, 64, 67 };
        strum_chordgen v = { STRUM_CG_OFF, 0, 0, 0, STRUM_VOICE_PWR2, STRUM_VIN_VOICED, 0 };
        n = gen_keys(&v, CM, NULL, 3, 0, h);
        CHECK(keys_are(h, n, W, 2), "сц.43: PWR2 VOICED C E G — 48 55");
    }
    {   /* Drop D: все 12 тоник — 38-49; D и D# — на нижней D (38, 39), E — 40 как в строе E, A-C# — на A */
        int bad = 0;
        for (int r = 0; r < 12; ++r) {
            int out[6], n = chordgen_voice(STRUM_VOICE_PWR, true, r, (const int[]){ 0, 4, 7 }, 3, out);
            int fd = (r - 2 + 12) % 12, base = fd <= 6 ? 38 + fd : 45 + (r - 9 + 12) % 12;
            if (!(n == 3 && out[0] == base && out[1] == base + 7 && out[2] == base + 12 && base >= 38 && base <= 49)) bad++;
        }
        CHECK(bad == 0, "сц.43: Drop D, 12 тоник — 38-49 (%d не так)", bad);
        static const struct { int key, voice, drop, w0, n; } T[] = {
            { 50, STRUM_VOICE_PWR, 1, 38, 3 }, { 51, STRUM_VOICE_PWR, 1, 39, 3 }, { 52, STRUM_VOICE_PWR, 1, 40, 3 },
            { 48, STRUM_VOICE_PWR, 1, 48, 3 }, { 50, STRUM_VOICE_PWR, 0, 50, 3 }, { 50, STRUM_VOICE_PWR2, 1, 38, 2 },
            { 38, STRUM_VOICE_PWR, 1, 38, 3 }, { 62, STRUM_VOICE_PWR, 1, 50, 3 },
        };
        for (int i = 0; i < (int)(sizeof T / sizeof T[0]); ++i) {
            strum_chordgen g = { STRUM_CG_TYPE, 0, 0, 0, T[i].voice, 0, T[i].drop };
            strum_held h[6]; int key = T[i].key, n = gen_keys(&g, &key, NULL, 1, 0, h);
            CHECK(n == T[i].n && h[0].key == T[i].w0 && h[1].key == T[i].w0 + 7, "сц.43: voice %d drop %d от %d — нижняя %d "
                  "(получили %d нот, %d)", T[i].voice, T[i].drop, key, T[i].w0, n, h[0].key);
        }
        int over = 0;
        strum_chordgen g = { STRUM_CG_TYPE, 0, 0, 0, STRUM_VOICE_PWR, 0, 1 };
        for (int key = 0; key < 128; ++key) {
            strum_held h[6]; int n = gen_keys(&g, &key, NULL, 1, 0, h);
            over += n != 3 || h[0].key < 38 || h[2].key > 86;
        }
        CHECK(over == 0, "сц.43: Drop D от любой клавиши — в 38-86 (%d не так)", over);
        /* GTR и PIANO Low String не читают */
        for (int vc = 0; vc < 2; ++vc) {
            strum_chordgen a = { STRUM_CG_TYPE, 0, 0, 0, vc, 0, 0 }, b = a;
            b.drop = 1;
            strum_held ha[6], hb[6]; int key = 50, na = gen_keys(&a, &key, NULL, 1, 0, ha), nb = gen_keys(&b, &key, NULL, 1, 0, hb);
            bool same = na == nb;
            for (int k = 0; same && k < na; ++k) same = ha[k].key == hb[k].key;
            CHECK(same, "сц.43: voice %d — Low String не действует", vc);
        }
    }
    /* в бою: Low String лентой, PWR TYPE, клавиша D — до 1 доли 50 57 62, после — 38 45 50 */
    {
        ev e[3] = { { 0, EV_ON, 50, 0.8, 0, 0 }, { 1, EV_PARAM, 0, 1, STRUM_P_LOW_STRING, 0 }, { 2, EV_OFF, 50, 0, 0, 0 } };
        scen s; scen_init(&s, 120, e, 3, 3);
        scen_param(&s, STRUM_P_DIVISION, 2);
        scen_param(&s, STRUM_P_CHORD_MODE, STRUM_CG_TYPE); scen_param(&s, STRUM_P_VOICE, STRUM_VOICE_PWR);
        run(&s);
        int a = 0, b = 0, bad = 0;
        for (int i = 0; i < g_nrec; ++i) {
            if (!g_rec[i].on) continue;
            bool early = g_rec[i].beat < 1;
            int k = g_rec[i].key;
            if (early ? (k == 50 || k == 57 || k == 62) : (k == 38 || k == 45 || k == 50)) *(early ? &a : &b) += 1; else bad++;
        }
        CHECK(a == 6 && b == 6 && bad == 0, "сц.43 лента Low String: до %d, после %d, чужих %d", a, b, bad);
        check_pairs("сц.43 лента Low String");
    }
}

/* Этап 27: глушение ладонью — флаг шага palm у D и U: нота не длиннее 70 мс (и Gate), сила START и END × 0.8;
 * Legato у такого шага не действует. Без флага — как раньше. */
static void test44(void)
{
    printf("сц.44 глушение ладонью\n");
    static strum_bank bk; bk = strum_factory_bank;
    strum_pattern *pt = &bk.slot[0];                     /* DU: вниз — ладонью, вверх — открыто */
    pt->step[0].palm = 1;
    static const int K[] = { 48, 52, 55, 60, 64 };
    long long palm_len = (long long)ceil(STRUM_PALM_LEN_MS / 1000.0 * SR);
    for (int leg = 0; leg < 2; ++leg) {
        const char *w = leg ? "сц.44 Legato" : "сц.44";
        ev e[12]; int n = chord_evs(e, 0, K, 5, 0, 2, 0);
        scen s; scen_init(&s, 120, e, n, 3); scen_param(&s, STRUM_P_DIVISION, 2); s.bank = &bk;
        if (leg) scen_param(&s, STRUM_P_LEGATO, 1);
        if (!leg) compare_blocks(w, &s);
        run(&s);
        strum_step pd = pt->step[0];
        pd.st.start *= STRUM_PALM_VEL; pd.st.end *= STRUM_PALM_VEL;
        int c = 0;
        for (int b = 0; b < 4; ++b) {
            const strum_step *sp = b % 2 ? &pt->step[1] : &pd;
            c += expect_feel(w, 120, K, 5, sp, 0.5 * b, 0.5, 0, NULL);
        }
        CHECK(count_on(0, 2, 120) == c && c == 20, "%s: note-on %d, ждали %d", w, count_on(0, 2, 120), c);
        int bad = 0, np = 0;
        for (int i = 0; i < g_nrec; ++i) {
            if (!g_rec[i].on) continue;
            long long off = off_after(i), len = off - g_rec[i].t;
            bool down = fmod(g_rec[i].beat, 1.0) < 0.5;
            if (down) {
                ++np;
                bool ok = llabs(len - palm_len) <= 1;
                if (!ok) printf("    %s: ладонью key %d в %lld (доля %.3f): длина %lld\n", w, g_rec[i].key, g_rec[i].t, g_rec[i].beat, len);
                bad += !ok;
            }
            else if (!leg) {                              /* вверх — Gate 1 шага (12000); короче — только если ту же */
                bool cut = false;                         /* струну оборвал повтор в следующем ударе */
                for (int j = 0; j < g_nrec; ++j) cut |= g_rec[j].on && g_rec[j].key == g_rec[i].key && g_rec[j].t == off && j != i;
                bad += len < 11000 && !cut;
            }
        }
        CHECK(np == 10 && bad == 0, "%s: ладонью %d нот по 70 мс (%lld сэмплов), не так %d", w, np, palm_len, bad);
        check_pairs(w);
    }
    /* окно: ладонь не меняет моменты удара (только силу и длину) — strum_step_layout */
    {
        strum_step a = strum_step_default(STRUM_STEP_D), b = a;
        b.palm = 1;
        int sa[6], sb[6]; double oa[6], ob[6], la, lb; float va[6], vb[6];
        int na = strum_step_layout(&a, 6, 120 / 60000.0, 0.475, 0.5, NULL, NULL, sa, oa, va, &la);
        int nb = strum_step_layout(&b, 6, 120 / 60000.0, 0.475, 0.5, NULL, NULL, sb, ob, vb, &lb);
        bool ok = na == nb && la == 0.5 && fabs(lb - 70 * 120 / 60000.0) < 1e-12;
        for (int k = 0; ok && k < na; ++k) ok = oa[k] == ob[k] && sa[k] == sb[k] && vb[k] < va[k];
        CHECK(ok, "сц.44: раскладка ладонью — те же моменты, тише, длина 70 мс (%g)", lb);
    }
}

int main(void)
{
    /* g_g0 = 0 везде, кроме сц.2 и сц.12 (там он ставится сам) */
    test1(0); test1(10);
    test2(0, 0); test2(0, 1); test2(10, 0); test2(10, 1);
    test3(1); test3(0);
    test4(); test5(); test6(); test7(); test8(); test9(); test10(); test11(); test12(); test13();
    test14(); test15(); test16(0); test16(1);
    test17(); test18(); test19(0); test19(1); test20(); test21(); test22();
    test23(); test24(); test25(); test26();
    test27(); test28(); test29(); test30(); test31(); test32();
    test33(); test34(); test35(); test36(); test37(); test38(); test39(); test40(); test41(); test42(); test43(); test44();
    test_layout();
    CHECK(g_hit_bad == 0 && g_hit_ons > 1000, "записи ударов = выход: %d прогонов, не совпало %d, note-on %d", g_hit_runs, g_hit_bad, g_hit_ons);
    printf("\ncore_test: %d проверок, %s\n", g_checks, g_fail ? "ЕСТЬ ОШИБКИ" : "всё прошло");
    if (g_fail) printf("ошибок: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
