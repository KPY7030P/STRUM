#include "strum.h"
#include <math.h>
#include <string.h>

void strum_init(strum *s)
{
    memset(s, 0, sizeof *s);
    strum_params_defaults(&s->params);
    chord_clear(&s->chord);
    voices_init(&s->voices);
    s->tempo = 120;
}

void strum_forget(strum *s)
{
    chord_clear(&s->chord);
    s->win_open = false;
    s->running = false;
    s->npend = 0;
    s->kill_sounding = true;
}

/* ---------- выход блока ---------- */

/* Доля → сэмпл блока округлением вверх: запланированное никогда не обгоняет одновременное с ним входное
 * (вход квантован хостом, ошибка разности < 1 сэмпла; docs/DECISIONS.md). Опоздавшее — на сэмпл 0. */
static double sample_of(const strum *s, double beat)
{
    double x = ceil((beat - s->blk_beat) * s->blk_spb);
    return x < 0 ? 0 : x;
}

static void emit(void *ctx, double beat, bool on, int ch, int key, float vel)
{
    strum *s = ctx;
    if (s->out_n >= s->out_cap) return;                  /* не бывает: ёмкость выхода с запасом */
    double x = sample_of(s, beat);
    if (x > s->blk_frames - 1) x = s->blk_frames - 1;    /* не бывает: advance не берёт события дальше блока */
    strum_out *o = &s->out[s->out_n++];
    o->time = (uint32_t)x; o->beat = beat; o->on = on;
    o->ch = (int16_t)ch; o->key = (int16_t)key; o->vel = vel;
}

/* ---------- удар ---------- */

static double param(const strum *s, int index) { return s->params.v[index]; }
static double step_now(const strum *s) { return strum_division_loop(param(s, STRUM_I_DIVISION)) / 2.0; }

/* Удар стартует в beat; grid — его точка сетки (у первого удара g0, у остальных = beat). */
static void start_stroke(strum *s, double beat, double grid, int dir)
{
    strum_held held[STRUM_CHORD_NOTES];
    int n = chord_current(&s->chord, held);
    if (n == 0) { s->running = false; return; }
    double step = step_now(s), gate = param(s, STRUM_I_GATE) * step;
    double next = grid + step;
    while (next <= beat) next += step;                  /* окно аккорда длиннее полупериода */
    /* мс → доли по темпу на старте удара; последняя струна — не дальше 0.95 от времени до следующего удара */
    double off[STRUM_CHORD_NOTES]; float vel[STRUM_CHORD_NOTES];
    strum_layout(&strum_factory_stroke[dir], n, s->tempo / 60000.0, 0.95 * (next - beat), off, vel);
    s->npend = 0;                                       /* несыгранное прошлого удара отменяется */
    for (int k = 0; k < n; ++k) {
        if (vel[k] <= 0) continue;                      /* велосити 0 — струна не играет */
        const strum_held *h = &held[dir == STRUM_DOWN ? k : n - 1 - k];
        strum_pending *p = &s->pend[s->npend++];
        p->beat = beat + off[k]; p->ch = h->ch; p->key = h->key; p->vel = vel[k] / 127.0f; p->gate = gate;
    }
    s->running = true;
    s->next_dir = !dir;
    s->next_beat = next;
}

/* Всё, что выходит в сэмпл раньше x. При равном моменте: note-off, окно аккорда, старт удара, note-on. */
static void advance(strum *s, uint32_t x)
{
    for (;;) {
        int which;
        double t_off = voices_next_off(&s->voices, &which);
        double t_win = s->win_open ? s->win_close : INFINITY;
        double t_str = s->running ? s->next_beat : INFINITY;
        double t_on  = s->npend ? s->pend[0].beat : INFINITY;
        double t = fmin(fmin(t_off, t_win), fmin(t_str, t_on));
        if (!(t < INFINITY) || sample_of(s, t) >= x) return;
        if (t_off == t) {
            voices_off_at(&s->voices, which, t, emit, s);
        } else if (t_win == t) {
            s->win_open = false;
            if (s->chord.n > 0) start_stroke(s, t, s->g0, STRUM_DOWN);
        } else if (t_str == t) {
            start_stroke(s, t, t, s->next_dir);
        } else {
            strum_pending p = s->pend[0];
            memmove(&s->pend[0], &s->pend[1], (size_t)(--s->npend) * sizeof p);
            voices_note_on(&s->voices, p.beat, p.ch, p.key, p.vel, p.beat + p.gate, emit, s);
        }
    }
}

/* ---------- входные события ---------- */

static void note_on(strum *s, double beat, int ch, int key, float vel)
{
    chord_press(&s->chord, ch, key, vel);
    if (!s->running && !s->win_open) {                  /* окно открывается, только когда цикл стоит */
        s->win_open = true;
        s->g0 = beat;
        s->win_close = beat + param(s, STRUM_I_CHORD_WINDOW) / 1000.0 * s->tempo / 60.0;
    }
}

/* Всё отпущено: следующего удара нет. */
static void all_released(strum *s)
{
    s->win_open = false;
    s->running = false;
    if (param(s, STRUM_I_RELEASE_STOPS) >= 0.5) s->npend = 0;   /* несыгранные струны отменяются */
}

/* Chord Change «заново»: бой останавливается сразу, нажатие в том же сэмпле начинает его с удара вниз.
 * «Продолжать сетку»: остановка решается после всех событий сэмпла — новый аккорд, нажатый в этом же
 * сэмпле, продолжает бой, как легато внахлёст. */
static void note_off(strum *s, int ch, int key)
{
    chord_release(&s->chord, ch, key);
    if (s->chord.n > 0) return;
    if (param(s, STRUM_I_CHORD_CHANGE) >= 0.5) s->release_pending = true;
    else all_released(s);
}

/* Порядок событий одного сэмпла (docs/ARCHITECTURE.md): параметры; note-off нот, нажатых раньше; note-on;
 * note-off нот, нажатых в этом же сэмпле. «Нажата раньше» — держится на начале сэмпла: тогда note-off относится
 * к ней при любом порядке хоста (повтор той же высоты в одном сэмпле не даёт ноты нулевой длины). */
static bool held_now(const strum *s, int ch, int key)
{
    for (int i = 0; i < s->chord.n; ++i)
        if (s->chord.held[i].ch == ch && s->chord.held[i].key == key) return true;
    return false;
}

static int order_class(const strum *s, const strum_in *e)
{
    if (e->type == STRUM_IN_PARAM) return 0;
    if (e->type == STRUM_IN_NOTE_ON) return 2;
    return held_now(s, e->ch, e->key) ? 1 : 3;
}

int strum_block(strum *s, double start_beat, double samples_per_beat, double tempo, uint32_t frames,
                const strum_in *in, int nin, strum_out *out, int cap)
{
    s->out = out; s->out_n = 0; s->out_cap = cap;
    if (nin > STRUM_MAX_IN) nin = STRUM_MAX_IN;
    s->blk_beat = start_beat; s->blk_spb = samples_per_beat; s->blk_frames = frames ? frames : 1;
    if (tempo > 1.0) s->tempo = tempo;
    if (s->kill_sounding) {
        voices_all_off(&s->voices, start_beat, emit, s);
        s->kill_sounding = false;
    }
    int i = 0;
    while (i < nin) {
        uint32_t x = in[i].time < s->blk_frames ? in[i].time : s->blk_frames - 1;
        int j = i;
        while (j < nin && (in[j].time < s->blk_frames ? in[j].time : s->blk_frames - 1) == x) ++j;
        advance(s, x);
        double beat = start_beat + x / samples_per_beat;
        for (int k = i; k < j; ++k) s->cls[k] = (uint8_t)order_class(s, &in[k]);
        for (int cls = 0; cls < 4; ++cls)
            for (int k = i; k < j; ++k) {
                if (s->cls[k] != cls) continue;
                const strum_in *e = &in[k];
                if (e->type == STRUM_IN_PARAM) {
                    if (e->param >= 0 && e->param < STRUM_NPARAMS)
                        s->params.v[e->param] = strum_param_clamp(e->param, e->value);
                } else if (e->type == STRUM_IN_NOTE_ON) {
                    note_on(s, beat, e->ch, e->key, e->vel);
                } else {
                    note_off(s, e->ch, e->key);
                }
            }
        if (s->release_pending) {
            s->release_pending = false;
            if (s->chord.n == 0) all_released(s);
        }
        i = j;
    }
    advance(s, s->blk_frames);                          /* что дальше — ждёт следующего блока */
    /* Устойчивая сортировка по сэмплу (события и так идут по времени; страховка). */
    for (int a = 1; a < s->out_n; ++a) {
        strum_out o = out[a];
        int b = a;
        while (b > 0 && out[b - 1].time > o.time) { out[b] = out[b - 1]; --b; }
        out[b] = o;
    }
    s->out = NULL;
    return s->out_n;
}
