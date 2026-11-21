/* core_test: ядро STRUM без CLAP. Сценарии 1-16 из docs/ARCHITECTURE.md («Как тестировать»).
 * Ожидаемые моменты считаются своей копией формул (не через curve.c). Выход: 0 — всё прошло. */
#include "../../src/strum.h"
#include "../../src/clock.h"
#include "../../src/state.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SR 48000.0
static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------- сценарий: входные события в долях ---------- */
enum { EV_ON, EV_OFF, EV_PARAM, EV_FORGET };
typedef struct { double beat; int type, key; double value; int param; int host_order; } ev;
typedef struct { long long t; double beat; bool on; int key; float vel; } rec;

typedef struct {
    double tempo;
    const ev *evs; int nev;
    double total_beats;
    const int *blocks; int nblocks;   /* размеры блоков по кругу */
    double params[STRUM_NPARAMS]; bool set[STRUM_NPARAMS];
} scen;

static rec g_rec[8192]; static int g_nrec;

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
    strum_clock ck; clock_reset(&ck, SR);
    long long total = beat_to_sample(sc->tempo, sc->total_beats), at = 0;
    static strum_in in[256]; static strum_out out[4096];
    g_nrec = 0;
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
        double pos = at * sc->tempo / 60.0 / SR;
        double start = clock_block(&ck, (uint32_t)frames, sc->tempo, true, pos);
        int nin = 0;
        while (ei < n) {
            const ev *e = &sc->evs[order[ei]];
            long long t = beat_to_sample(sc->tempo, e->beat);
            if (t >= at + frames) break;
            if (e->type == EV_FORGET) { if (nin == 0) { strum_forget(&st); ei++; continue; } break; }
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
            r->t = at + out[k].time; r->beat = out[k].beat; r->on = out[k].on; r->key = out[k].key; r->vel = out[k].vel;
        }
        at += frames;
    }
    return g_nrec;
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
/* Заводские удары (слот 1 макета v4): TIME мс, SHAPE, START, END. */
static const double STROKE[2][4] = { { 45, 20, 100, 81 }, { 30, 0, 108, 96 } };

/* Смещение k-й струны удара в долях: TIME · x^(2^(SHAPE/100)), x = k/(N−1); не дальше 0.95 · lim (доли до
 * следующего удара). */
static double my_off(int dir, int n, int k, double tempo, double lim)
{
    double x = n > 1 ? (double)k / (n - 1) : 0;
    double o = STROKE[dir][0] / 1000.0 * tempo / 60.0 * pow(x, pow(2.0, STROKE[dir][1] / 100.0));
    return o < 0.95 * lim ? o : 0.95 * lim;
}
static int my_vel(int dir, int n, int k)
{
    double x = n > 1 ? (double)k / (n - 1) : 0;
    return (int)floor(STROKE[dir][2] + (STROKE[dir][3] - STROKE[dir][2]) * x + 0.5);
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
    /* интервалы внутри удара вниз растут (SHAPE 20); последняя струна — через TIME 45 мс */
    long long t[5]; for (int k = 0; k < 5; ++k) t[k] = g_rec[find_on(CH5[k], (long long)ceil((2 + my_off(0, 5, k, 70, 1)) * SR * 60 / 70), 1)].t;
    CHECK(llabs(t[4] - t[0] - (long long)(0.045 * SR)) <= 1, "%s: разнос удара %lld сэмплов, ждали %d", what, t[4] - t[0], (int)(0.045 * SR));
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
    /* аккорд отпущен через 25 мс: посреди удара вниз (45 мс) */
    double rel = 0.025 * 70 / 60;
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
    e[n++] = (ev){ 0.03, EV_FORGET, 0, 0, 0, 0 };         /* посреди удара вниз (последняя нота на 0.0525) */
    scen s; scen_init(&s, 70, e, n, 8);
    scen_param(&s, STRUM_P_DIVISION, 1); scen_param(&s, STRUM_P_GATE, 4);
    run(&s);
    long long tf = beat_to_sample(70, 0.03);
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
    static const uint32_t ids[STRUM_NPARAMS] = { 1, 10, 11, 12, 13 };
    static const double def[STRUM_NPARAMS] = { 2, 1, 0, 1.0, 0 };
    for (int i = 0; i < STRUM_NPARAMS; ++i) {
        CHECK(p.v[i] == def[i], "дефолт id %u = %g, ждали %g", ids[i], p.v[i], def[i]);
        CHECK(strum_param_def_at(i)->id == ids[i], "id по индексу %d: %u, ждали %u", i, strum_param_def_at(i)->id, ids[i]);
        CHECK(strum_param_index(ids[i]) == i, "индекс id %u", ids[i]);
    }
    for (uint32_t id = 2; id <= 9; ++id) CHECK(strum_param_index(id) == -1, "id %u этапа 1 остался", id);
    CHECK(strum_param_index(14) == -1 && strum_param_index(0) == -1, "неизвестный id");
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

    /* круг сохранения с крайними значениями */
    p.v[STRUM_I_DIVISION] = 6; p.v[STRUM_I_RELEASE_STOPS] = 0; p.v[STRUM_I_GATE] = 0.05;
    p.v[STRUM_I_CHORD_WINDOW] = 50; p.v[STRUM_I_CHORD_CHANGE] = 1;
    uint8_t b[512]; size_t len = strum_state_save(&p, b, sizeof b);
    strum_params q; strum_params_defaults(&q);
    CHECK(len > 0 && strum_state_load(&q, b, len) && !memcmp(&p, &q, sizeof p), "круг сохранения");
    /* неизвестный id и лишний блок */
    uint8_t c[600]; memcpy(c, b, len);
    size_t at = len;
    uint32_t extra[] = { 99, 4, 0xdeadbeef };              /* блок 99 длины 4 */
    memcpy(c + at, extra, 12); at += 12;
    /* PARAMS с неизвестным id 50 и значением вне диапазона у id 12 */
    uint32_t hdr[3] = { 1, 4 + 2 * 12, 2 }; memcpy(c + at, hdr, 12); at += 12;
    uint32_t id50 = 50; double v50 = 3; memcpy(c + at, &id50, 4); memcpy(c + at + 4, &v50, 8); at += 12;
    uint32_t id12 = 12; double v12 = 500; memcpy(c + at, &id12, 4); memcpy(c + at + 4, &v12, 8); at += 12;
    strum_params r; strum_params_defaults(&r);
    CHECK(strum_state_load(&r, c, at), "чтение с лишним блоком");
    CHECK(r.v[STRUM_I_GATE] == 4, "значение вне диапазона обрезано: %g", r.v[STRUM_I_GATE]);
    CHECK(r.v[STRUM_I_DIVISION] == 6, "второй PARAMS без id 1 не трогает его: %g", r.v[STRUM_I_DIVISION]);
    /* повреждённый: длина блока больше остатка */
    strum_params z = p; uint8_t d[512]; memcpy(d, b, len); d[12] = 0xff;
    CHECK(!strum_state_load(&z, d, len) && !memcmp(&z, &p, sizeof p), "повреждённый отвергнут");
    CHECK(!strum_state_load(&z, (const uint8_t *)"XXXX", 4), "чужой файл отвергнут");
    /* пустой PARAMS: все дефолты */
    uint8_t e[20] = { 'S','T','R','M', 1,0,0,0, 1,0,0,0, 4,0,0,0, 0,0,0,0 };
    CHECK(strum_state_load(&z, e, 20) && z.v[STRUM_I_DIVISION] == 2 && z.v[STRUM_I_RELEASE_STOPS] == 1, "пустой PARAMS — дефолты");

    /* состояние этапа 1: версия 1, PARAMS с id 1-12 по порядку; id 2-9 пропускаются, 13 — дефолт */
    static const double old[12] = { 5, -100, 50, 127, 0, 64, 1, 30, -30, 0, 20, 3 };
    uint8_t o[20 + 12 * 12];
    memcpy(o, "STRM", 4);
    uint32_t h1[4] = { 1, 1, 4 + 12 * 12, 12 }; memcpy(o + 4, h1, 16);
    for (int i = 0; i < 12; ++i) { uint32_t id = (uint32_t)(i + 1); memcpy(o + 20 + i * 12, &id, 4); memcpy(o + 24 + i * 12, &old[i], 8); }
    strum_params y; strum_params_defaults(&y); y.v[STRUM_I_CHORD_CHANGE] = 1;
    CHECK(strum_state_load(&y, o, sizeof o), "состояние этапа 1 читается");
    CHECK(y.v[STRUM_I_DIVISION] == 5 && y.v[STRUM_I_RELEASE_STOPS] == 0 && y.v[STRUM_I_CHORD_WINDOW] == 20 &&
          y.v[STRUM_I_GATE] == 3 && y.v[STRUM_I_CHORD_CHANGE] == 0,
          "состояние этапа 1: %g %g %g %g %g", y.v[0], y.v[1], y.v[2], y.v[3], y.v[4]);
    CHECK(strum_state_save(&y, b, sizeof b) == 20 + STRUM_NPARAMS * 12, "сохранение: %d пар", STRUM_NPARAMS);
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

typedef struct { long long t; int type, key; } hev;
/* Гонит ядро как plugin.c: темп блока, позиция, если играет; стоп → forget. */
static void run_host(const hostsc *h, const hev *e, int ne, int division)
{
    static strum st; strum_init(&st);
    st.params.v[STRUM_I_DIVISION] = division;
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
        double start = clock_block(&ck, (uint32_t)frames, tempo, playing, h_pos[at]);
        int nin = 0;
        while (ei < ne && e[ei].t < at + frames) {
            strum_in *x = &in[nin++]; memset(x, 0, sizeof *x);
            x->time = (uint32_t)(e[ei].t - at); x->type = (uint8_t)e[ei].type; x->key = (int16_t)e[ei].key; x->vel = .8f;
            ei++;
        }
        int no = strum_block(&st, start, clock_samples_per_beat(&ck), ck.tempo, (uint32_t)frames, in, nin, out, 4096);
        for (int k = 0; k < no && g_nrec < 8192; ++k) {
            rec *r = &g_rec[g_nrec++];
            r->t = at + out[k].time; r->beat = out[k].beat; r->on = out[k].on; r->key = out[k].key; r->vel = out[k].vel;
        }
    }
}
static int chord_hev(hev *e, long long on, long long off)
{
    int n = 0;
    for (int i = 0; i < 5; ++i) e[n++] = (hev){ on, STRUM_IN_NOTE_ON, CH5[i] };
    for (int i = 0; i < 5; ++i) e[n++] = (hev){ off, STRUM_IN_NOTE_OFF, CH5[i] };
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

/* 9: луп назад, стоп, старт с середины, перескок вперёд — часы не прыгают: удары идут ровно по темпу */
static void test9_one(const char *what, hostsc *h, long long on, long long off, bool expect_forget)
{
    static const int b256[] = { 256 };
    h->seg = (const tseg[]){ { 0, 120, 120 } }; h->nseg = 1; h->blocks = b256; h->nblocks = 1;
    h->total = off + 48000;
    host_build(h);
    hev e[16]; int ne = chord_hev(e, on, off);
    run_host(h, e, ne, 2);
    long long t[256]; int dir[256];
    int ns = strokes(t, dir, 256), bad = 0;
    long long step = 12000;                   /* полдоли при 120 */
    int want = (int)((off - on + step - 1) / step);
    if (!expect_forget) {
        CHECK(ns == want, "%s: ударов %d, ждали %d", what, ns, want);
        for (int k = 0; k < ns; ++k)
            if (llabs(t[k] - (on + k * step)) > 1 || dir[k] != ((k % 2) ? STRUM_UP : STRUM_DOWN))
                if (bad++ < 5) printf("  %s: удар %d в %lld, ждали %lld\n", what, k, t[k], on + k * step);
        CHECK(bad == 0, "%s: %d ударов не по темпу", what, bad);
    } else {
        /* стоп гасит и забывает аккорд: после стопа ударов нет */
        for (int k = 0; k < ns; ++k) if (t[k] >= h->stop_from + 256) bad++;
        CHECK(bad == 0, "%s: %d ударов после стопа", what, bad);
        CHECK(ns > 0, "%s: до стопа ударов нет", what);
    }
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
}

/* Удар в мс: разнос одинаков на 70 и 160 BPM; одна нота; 6 нот */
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
            long long want = (long long)(STROKE[dir][0] / 1000.0 * SR);
            long long spread = i0 >= 0 ? g_last_on - g_rec[i0].t : -1;
            CHECK(llabs(spread - want) <= 1, "%s: разнос удара %d: %lld сэмплов, ждали %lld", what, k, spread, want);
        }
        CHECK(g_nrec == 2 * (4 + 8 * 6), "%s: событий %d, ждали %d", what, g_nrec, 2 * (4 + 48));
        check_pairs(what);
    }
}

/* Предел 0.95: 1/16 на 160 BPM — полупериод 46.9 мс, удар вниз 45 мс упирается в 0.95 · 46.9 = 44.5 мс */
static void test15(void)
{
    printf("сц.15 предел 0.95 от времени до следующего удара\n");
    static const int CH6[] = { 40, 45, 50, 55, 59, 64 };
    ev e[16]; int n = chord_evs(e, 0, CH6, 6, 0, 1, 0);
    scen s; scen_init(&s, 160, e, n, 4); scen_param(&s, STRUM_P_DIVISION, 4);
    run(&s);
    g_g0 = 0;
    for (int k = 0; k < 8; ++k) expect_stroke("сц.15", 160, CH6, 6, k % 2, k * 0.125, 0.125);
    double spb = SR * 60 / 160;
    long long want = (long long)ceil(0.95 * 0.125 * spb);
    int i = find_on(64, want, 1);
    CHECK(i >= 0 && want < (long long)(0.045 * SR), "сц.15: последняя струна не на %lld (45 мс = %d)", want, (int)(0.045 * SR));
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

int main(void)
{
    /* g_g0 = 0 везде, кроме сц.2 и сц.12 (там он ставится сам) */
    test1(0); test1(10);
    test2(0, 0); test2(0, 1); test2(10, 0); test2(10, 1);
    test3(1); test3(0);
    test4(); test5(); test6(); test7(); test8(); test9(); test10(); test11(); test12(); test13();
    test14(); test15(); test16(0); test16(1);
    printf("\ncore_test: %d проверок, %s\n", g_checks, g_fail ? "ЕСТЬ ОШИБКИ" : "всё прошло");
    if (g_fail) printf("ошибок: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
