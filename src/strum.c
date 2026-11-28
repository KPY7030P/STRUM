#include "strum.h"
#include <math.h>
#include <string.h>

void strum_init(strum *s)
{
    memset(s, 0, sizeof *s);
    strum_params_defaults(&s->params);
    chord_clear(&s->chord);
    voices_init(&s->voices);
    s->bank = &strum_factory_bank;
    s->tempo = 120;
    s->rng = STRUM_RNG_SEED;
}

/* ---------- записи ударов для окна (этап 11) ---------- */

static strum_hit *hit_new(strum *s, int kind)
{
    if (s->nhit >= STRUM_MAX_HITS) return NULL;          /* вызывающий не забирал: окно обойдётся */
    strum_hit *h = &s->hit[s->nhit++];
    memset(h, 0, sizeof *h);
    h->kind = (uint8_t)kind;
    return h;
}

/* Несыгранные струны текущего удара отменены в сэмпле at. */
static void hit_cancel(strum *s, double at)
{
    if (s->npend == 0 || s->pend_id == 0) return;
    strum_hit *h = hit_new(s, STRUM_HIT_CANCEL);
    if (h) { h->id = s->pend_id; h->cancel = at; }
}

void strum_forget(strum *s)
{
    hit_cancel(s, s->samples);                          /* вне блока: отмена с начала следующего */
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
/* Тот же сэмпл по счётчику ядра (запись удара: струна загорается в сэмпл своего note-on). */
static double abs_sample(const strum *s, double beat) { return s->blk_sample + sample_of(s, beat); }

static void emit(void *ctx, double beat, bool on, int ch, int key, float vel)
{
    strum *s = ctx;
    if (s->out_n >= s->out_cap) return;                  /* не бывает: ёмкость выхода с запасом */
    double x = s->emit_now ? s->evt_x : sample_of(s, beat);
    if (x > s->blk_frames - 1) x = s->blk_frames - 1;    /* не бывает: advance не берёт события дальше блока */
    strum_out *o = &s->out[s->out_n++];
    o->time = (uint32_t)x; o->beat = beat; o->on = on;
    o->ch = (int16_t)ch; o->key = (int16_t)key; o->vel = vel; o->thru = on && s->emit_thru;
    o->copy = on && s->emit_copy;
}

/* ---------- удар ---------- */

static double param(const strum *s, int index) { return s->params.v[index]; }
static double step_now(const strum *s) { return strum_division_loop(param(s, STRUM_I_DIVISION)) / 2.0; }

/* Шаг рисунка с номером no в текущем слоте (слот и шаг читаются в момент старта удара). */
static const strum_step *step_at(const strum *s, uint64_t no)
{
    const strum_pattern *pt = &s->bank->slot[(int)param(s, STRUM_I_SLOT)];
    int len = pt->len < 1 ? 1 : pt->len > STRUM_STEPS ? STRUM_STEPS : pt->len;
    return &pt->step[no % (uint64_t)len];
}

/* Swing (этап 5): нечётный шаг общего счётчика (не шаг рисунка: при нечётной длине рисунка оттяжка остаётся на
 * сетке) стартует позже своей точки сетки на Swing · полупериод / 3 (100 % = триоль). Сетка не сдвигается. */
double strum_swing_shift(double swing, uint64_t no, double step)
{
    return (no & 1) ? swing / 100.0 * step / 3.0 : 0.0;
}
static double swing_shift(const strum *s, uint64_t no, double step)
{
    return strum_swing_shift(param(s, STRUM_I_SWING), no, step);
}

/* Сетка транспорта (этап 21): при играющем транспорте точки сетки — кратные полупериода в позиции транспорта, от 0
 * песни. Позиция момента beat часов ядра — beat − anchor (привязка: часы ядра − позиция транспорта). */
static double song_of(const strum *s, double beat) { return beat - s->anchor; }
static double beat_of(const strum *s, double song) { return song + s->anchor; }
/* Ближайшая к моменту beat точка сетки транспорта с шагом step (ничья — поздняя), в часах ядра. */
static double nearest_point(const strum *s, double beat, double step)
{
    return beat_of(s, floor(song_of(s, beat) / step + 0.5 + 1e-9) * step);
}

/* Точка следующего шага с номером no (нечётный — с оттяжкой swing). При транспорте оттяжка — по чётности точки
 * транспорта (восьмые такта), без него — по счётчику от нажатия. */
static void set_next(strum *s, double grid, uint64_t no, double step)
{
    uint64_t par = no;
    if (s->anchor_ok) par = (uint64_t)llround(song_of(s, grid) / step);
    s->next_grid = grid;
    s->next_len = step;
    s->next_step = no;
    s->next_beat = grid + swing_shift(s, par, step);
}

/* Начало блока (этап 21): привязка сетки к транспорту. Расхождение часов ядра и позиции меньше STRUM_JUMP_TOL —
 * дрожание позиции Live на стыке блоков (часы его не принимают, clock.c): привязка и точки не двигаются. Больше —
 * перескок (щелчок по таймлайну, луп, пуск с другого места) или пуск транспорта: привязка — новая, следующая точка
 * встаёт на ближайшую точку новой позиции; позади начала блока больше чем на допуск — следующая за ней (меньше —
 * играет сразу). Номер шага идёт дальше: рука не останавливается, бой садится на доли. */
static void follow_transport(strum *s)
{
    if (!s->grid.ok) { s->anchor_ok = false; return; }
    double off = s->blk_beat - s->grid.song;
    if (s->anchor_ok && fabs(off - s->anchor) < STRUM_JUMP_TOL) return;
    s->anchor = off;
    s->anchor_ok = true;
    if (!s->running || !(s->next_len > 0)) return;
    double k = floor(song_of(s, s->next_grid) / s->next_len + 0.5 + 1e-9);
    set_next(s, beat_of(s, k * s->next_len), s->next_step, s->next_len);
    while (s->next_beat < s->blk_beat - STRUM_JUMP_TOL) {
        k += 1;
        set_next(s, beat_of(s, k * s->next_len), s->next_step, s->next_len);
    }
}

/* 12 струн (этап 19): копия струны key на октаву выше; −1, если выше 127 или такая высота уже есть в аккорде. */
static int octave_copy(const strum_held held[], int n, int key)
{
    int up = key + 12;
    if (up > 127) return -1;
    for (int i = 0; i < n; ++i)
        if (held[i].key == up) return -1;
    return up;
}

void strum_legato_ends(int m, const double off[], const int grp[], double eps, double end[])
{
    for (int k = 0; k < m; ++k) {
        end[k] = INFINITY;
        for (int q = 0; q < m; ++q)
            if (grp[q] != grp[k] && off[q] > off[k] && off[q] - off[k] >= eps && off[q] < end[k]) end[k] = off[q];
    }
}

/* Шаг no рисунка стартует в beat; grid — его точка сетки (у первого шага g0; у остальных beat = grid + swing).
 * Division и Swing читаются здесь: они задают, когда стартует следующий шаг.
 * Пауза: удара нет, сетка идёт. Глушение: струны по STR снизу вверх, одна сила, короткая длина. */
static void start_stroke(strum *s, double beat, double grid, uint64_t no)
{
    strum_held held[STRUM_CHORD_NOTES];
    strum_chordgen g = { (int)param(s, STRUM_I_CHORD_MODE), (int)param(s, STRUM_I_CHORD_TYPE), (int)param(s, STRUM_I_KEY),
                         (int)param(s, STRUM_I_SCALE), (int)param(s, STRUM_I_VOICE), (int)param(s, STRUM_I_VOICE_INPUT),
                         (int)param(s, STRUM_I_LOW_STRING) };
    int n = chord_current(&s->chord, &g, held);     /* аккорд и генератор читаются на старте удара, как параметры */
    if (n == 0) { s->running = false; voices_cap(&s->voices, beat, false); return; }   /* Legato: хвост гаснет */
    const strum_step *sp = step_at(s, no);
    double step = step_now(s);
    double next = grid + step;
    if (s->anchor_ok) next = nearest_point(s, next, step);   /* ближайшая точка транспорта (этап 21) */
    uint64_t adv = 1;
    while (next <= beat) { next += step; ++adv; }       /* окно аккорда длиннее полупериода: пропущенные шаги */
    s->running = true;
    set_next(s, next, no + adv, step);
    if (sp->type != STRUM_STEP_REST) hit_cancel(s, abs_sample(s, beat));   /* недоигранное прошлого удара */
    strum_hit *h = hit_new(s, STRUM_HIT_STROKE);
    ++s->hit_id;                                        /* номер идёт, даже если запись не влезла */
    if (h) {
        const strum_pattern *pt = &s->bank->slot[(int)param(s, STRUM_I_SLOT)];
        h->id = s->hit_id;
        h->slot = (uint8_t)param(s, STRUM_I_SLOT);
        h->step = (uint8_t)(sp - pt->step);
        h->type = (uint8_t)sp->type;
        h->n = (uint8_t)n;
        for (int k = 0; k < n; ++k) h->key[k] = (uint8_t)(held[k].key & 127);
        h->sr = (float)(s->blk_spb * s->tempo / 60.0);
        h->start = abs_sample(s, beat);
        h->len = abs_sample(s, s->next_beat) - h->start;
        h->half = step * s->blk_spb;
        h->end = h->start;
    }
    if (sp->type == STRUM_STEP_REST) {                 /* пауза: недоигранное прошлого удара доигрывается */
        voices_cap(&s->voices, beat, false);            /* хвост Legato — до начала паузы */
        return;
    }
    /* окно удара — 0.95 от настоящего времени до старта следующего удара (с оттяжкой swing): TIME и HUM T — его
     * доли (этап 14); мс глушения → доли по темпу на старте удара */
    float held_vel[STRUM_CHORD_NOTES];
    for (int k = 0; k < n; ++k) held_vel[k] = held[k].vel;
    strum_feel feel = { param(s, STRUM_I_FOLLOW) / 100.0, param(s, STRUM_I_HUM_T), param(s, STRUM_I_HUM_V), &s->rng };
    int str[STRUM_CHORD_NOTES]; double off[STRUM_CHORD_NOTES], gate; float vel[STRUM_CHORD_NOTES];
    int m = strum_step_layout(sp, n, s->tempo / 60000.0, STRUM_WINDOW * (s->next_beat - beat), param(s, STRUM_I_GATE) * step,
                              &feel, held_vel, str, off, vel, &gate);
    s->npend = 0;                                       /* несыгранное прошлого удара отменяется */
    s->pend_id = s->hit_id;
    bool twelve = param(s, STRUM_I_TWELVE) >= 0.5;      /* 12 струн читаются на старте удара, как параметры */
    /* Legato (этап 23): нота — до ближайшей ноты другой группы, хвост открыт (INFINITY); GATE не действует.
     * Глушение — свои 35 мс. Звучащее гаснет на первой ноте удара (обычный удар закрывает только открытый хвост). */
    bool leg = param(s, STRUM_I_LEGATO) >= 0.5 && sp->type != STRUM_STEP_X && !sp->palm;   /* ладонь — своя длина */
    double lend[STRUM_CHORD_NOTES];
    if (leg) {
        int grp[STRUM_CHORD_NOTES], np = 0, src[STRUM_CHORD_NOTES]; double po[STRUM_CHORD_NOTES];
        uint8_t no[STRUM_CHORD_NOTES];
        strum_ord_map(sp->ord, n, no, src);             /* группа — номер ноты на этом аккорде (этап 24) */
        for (int k = 0; k < m; ++k)
            if (vel[k] > 0) { grp[np] = sp->pick ? no[str[k]] : k; po[np++] = off[k]; }
        double pe[STRUM_CHORD_NOTES] = { 0 };
        strum_legato_ends(np, po, grp, 2.0 / s->blk_spb, pe);
        for (int k = 0, q = 0; k < m; ++k) if (vel[k] > 0) lend[k] = pe[q++];
    }
    for (int k = 0; k < m; ++k) {
        if (vel[k] <= 0) continue;                      /* велосити 0 — струна не играет */
        /* план — по времени: humanize может переставить струны; при равном моменте — порядок игры */
        int i = s->npend++;
        while (i > 0 && s->pend[i - 1].beat > beat + off[k]) { s->pend[i] = s->pend[i - 1]; --i; }
        strum_pending *p = &s->pend[i];
        const strum_held *hd = &held[str[k]];
        p->beat = beat + off[k]; p->ch = hd->ch; p->key = hd->key; p->vel = vel[k] / 127.0f;
        p->end = leg ? beat + lend[k] : p->beat + gate;
        p->oct = twelve ? octave_copy(held, n, hd->key) : -1;
    }
    voices_cap(&s->voices, s->npend ? s->pend[0].beat : beat, param(s, STRUM_I_LEGATO) >= 0.5);
    if (h) {                                            /* струны в порядке игры — как пойдут note-on */
        for (int i = 0; i < s->npend; ++i) {
            const strum_pending *p = &s->pend[i];
            int r = 0;
            while (r < n && !(held[r].ch == p->ch && held[r].key == p->key)) ++r;
            h->row[i] = (uint8_t)r;
            h->vel[i] = (uint8_t)lround(p->vel * 127.0f);
            h->at[i] = abs_sample(s, p->beat);
            double e = abs_sample(s, isinf(p->end) ? s->next_beat : p->end);   /* хвост Legato — до шага */
            if (e > h->end) h->end = e;
        }
        h->m = (uint8_t)s->npend;
    }
}

void strum_ord_map(const uint8_t ord[STRUM_CHORD_NOTES], int n, uint8_t note[STRUM_CHORD_NOTES], int win[STRUM_CHORD_NOTES])
{
    if (n > STRUM_CHORD_NOTES) n = STRUM_CHORD_NOTES;
    for (int i = 0; i < STRUM_CHORD_NOTES; ++i) { win[i] = -1; note[i] = 0; }
    for (int s = 0; s < STRUM_CHORD_NOTES; ++s) {
        int i = s < 3 ? (s < n - 1 ? s : n - 1) : (s - (STRUM_CHORD_NOTES - n) > 0 ? s - (STRUM_CHORD_NOTES - n) : 0);
        if (i < 0 || !ord[s] || ord[s] > STRUM_ORD_MAX) continue;
        if (win[i] < 0 || ord[s] < ord[win[i]]) win[i] = s;
    }
    bool on[STRUM_ORD_MAX + 1] = { false }, got[STRUM_ORD_MAX + 1] = { false };
    for (int s = 0; s < STRUM_CHORD_NOTES; ++s) if (ord[s] <= STRUM_ORD_MAX) on[ord[s]] = true;
    for (int i = 0; i < n; ++i) if (win[i] >= 0) got[ord[win[i]]] = true;
    for (int i = 0; i < n; ++i) {
        if (win[i] < 0) continue;
        int r = ord[win[i]], c = r;
        for (int q = 1; q < r; ++q) if (on[q] && !got[q]) --c;      /* выпал из-за нехватки нот */
        note[i] = (uint8_t)c;
    }
}

/* Глушение ладонью (этап 27): удар D / U с флагом palm — тише и короче. */
static strum_stroke palm_stroke(const strum_step *sp)
{
    strum_stroke st = sp->st;
    if (sp->palm) { st.start *= STRUM_PALM_VEL; st.end *= STRUM_PALM_VEL; }
    return st;
}
static double palm_len(const strum_step *sp, double beats_per_ms, double gate_beats)
{
    return sp->palm ? fmin(gate_beats, STRUM_PALM_LEN_MS * beats_per_ms) : gate_beats;
}

int strum_step_layout(const strum_step *sp, int n, double beats_per_ms, double window, double gate_beats,
                      const strum_feel *feel, const float held_vel[], int str[], double off[], float vel[], double *len)
{
    *len = 0;
    if (sp->type == STRUM_STEP_REST || n <= 0) return 0;
    if (n > STRUM_CHORD_NOTES) n = STRUM_CHORD_NOTES;
    if (sp->pick) {
        /* этап 20: номера порядка. Играют струны с номером > 0, по номеру; равные — вместе, между собой в порядке
         * направления. Номер — момент: x = (номер − меньший)/(больший − меньший) среди играющих струн аккорда
         * (меньший — первый, больший — через TIME; пропуск номера — пауза в ударе). Глушение: (номер − меньший) раз
         * по 1.5 мс. Аккорд меньше 6 нот — номера через strum_ord_map (этап 24). */
        int m = 0, mn = 0, mx = 0;
        float in_vel[STRUM_CHORD_NOTES];
        double x[STRUM_CHORD_NOTES];
        uint8_t no[STRUM_CHORD_NOTES]; int src[STRUM_CHORD_NOTES];
        strum_ord_map(sp->ord, n, no, src);
        for (int r = 1; r <= STRUM_ORD_MAX; ++r)
            for (int q = 0; q < n; ++q) {
                int i = sp->type == STRUM_STEP_U ? n - 1 - q : q;
                if (no[i] != r) continue;
                str[m] = i; in_vel[m] = held_vel ? held_vel[i] : 1.0f; x[m] = r; ++m;
                if (!mn) mn = r;
                mx = r;
            }
        for (int k = 0; k < m; ++k) x[k] = sp->type == STRUM_STEP_X ? x[k] - mn : mx > mn ? (x[k] - mn) / (mx - mn) : 0.0;
        if (sp->type == STRUM_STEP_X) {
            strum_mute_layout_x(sp->st.start, m, x, beats_per_ms, window, feel, in_vel, off, vel);
            *len = STRUM_MUTE_LEN_MS * beats_per_ms;
        } else {
            strum_stroke st = palm_stroke(sp);
            strum_layout_x(&st, m, x, window, feel, in_vel, off, vel);
            *len = palm_len(sp, beats_per_ms, gate_beats);
        }
        return m;
    }
    /* струны: все, нижние 3, верхние 3 (по высоте) */
    int lo = 0, hi = n;
    if (sp->str == STRUM_STR_LOW && n > 3) hi = 3;
    if (sp->str == STRUM_STR_HIGH && n > 3) lo = n - 3;
    int m = hi - lo;
    float in_vel[STRUM_CHORD_NOTES];                    /* в порядке игры: вверх — сверху вниз по высоте */
    for (int k = 0; k < m; ++k) {
        str[k] = sp->type == STRUM_STEP_U ? hi - 1 - k : lo + k;
        in_vel[k] = held_vel ? held_vel[str[k]] : 1.0f;
    }
    if (sp->type == STRUM_STEP_X) {
        strum_mute_layout(sp->st.start, m, beats_per_ms, window, feel, in_vel, off, vel);
        *len = STRUM_MUTE_LEN_MS * beats_per_ms;
    } else {
        strum_stroke st = palm_stroke(sp);
        strum_layout(&st, m, window, feel, in_vel, off, vel);
        *len = palm_len(sp, beats_per_ms, gate_beats);
    }
    return m;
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
            if (s->chord.n > 0) start_stroke(s, t, s->g0, 0);
        } else if (t_str == t) {
            start_stroke(s, t, s->next_grid, s->next_step);
        } else {
            strum_pending p = s->pend[0];
            memmove(&s->pend[0], &s->pend[1], (size_t)(--s->npend) * sizeof p);
            voices_note_on(&s->voices, p.beat, p.ch, p.key, p.vel, p.end, emit, s);
            if (p.oct >= 0) {                           /* копия: тот же сэмпл, сила, канал и длина */
                s->emit_copy = true;
                voices_note_on(&s->voices, p.beat, p.ch, p.oct, p.vel, p.end, emit, s);
                s->emit_copy = false;
            }
        }
    }
}

/* ---------- входные события ---------- */

/* Start (этап 6): точка сетки первого шага для нажатия в beat. Одно правило: ближайшая точка сетки Start (от начала
 * такта транспорта), но опоздание прощается не больше 1/32 ноты; иначе — следующая точка. KEY или без
 * транспорта — само нажатие. */
static double start_point(const strum *s, double beat)
{
    static const double k_grid[STRUM_START_ITEMS] = { 0, 0.25, 0.5, 1.0, 0 };
    int item = (int)param(s, STRUM_I_START);
    double g = item == STRUM_START_BAR ? s->grid.bar_len : k_grid[item];
    if (!s->grid.ok || !(g > 0)) return beat;
    double song = s->grid.song + (beat - s->blk_beat);  /* позиция транспорта нажатия */
    double late = song - (s->grid.bar_start + floor((song - s->grid.bar_start) / g) * g);   /* после прошлой точки */
    return late <= STRUM_LATE_FORGIVE && late <= g - late ? beat - late : beat - late + g;
}

/* Окно сбора аккорда от нажатия в beat: первый удар — в точке сетки Start, но не раньше конца окна аккорда
 * (опоздание прощено — сразу, плюс окно). */
static void open_window(strum *s, double beat)
{
    s->win_open = true;
    s->g0 = start_point(s, beat);
    s->win_close = fmax(s->g0, beat + param(s, STRUM_I_CHORD_WINDOW) / 1000.0 * s->tempo / 60.0);
}

static void note_on(strum *s, double beat, int ch, int key, float vel)
{
    chord_press(&s->chord, ch, key, vel);
    if (s->thru) {                                      /* Thru: нота как есть, гаснет своим note-off */
        s->emit_thru = true;
        voices_note_on(&s->voices, beat, ch, key, vel, INFINITY, emit, s);
        s->emit_thru = false;
        return;
    }
    if (!s->running && !s->win_open) open_window(s, beat);   /* окно открывается, только когда цикл стоит */
}

/* Thru (этап 15) вкл/выкл в beat, сэмпл evt_x. Звучащее гаснет в этот же сэмпл: при входе — ноты боя (несыгранные
 * струны отменяются), при выходе — сквозные. Держимый аккорд не ждёт нового нажатия: при входе его клавиши звучат
 * сразу как есть (с входной силой), при выходе бой начинается, как от нажатия в этот сэмпл (Start, окно аккорда,
 * рисунок с первого шага). */
static void sync_thru(strum *s, double beat)
{
    bool want = param(s, STRUM_I_THRU) >= 0.5;
    if (want == s->thru) return;
    s->thru = want;
    voices_all_off(&s->voices, beat, emit, s);
    hit_cancel(s, s->blk_sample + s->evt_x);
    s->npend = 0;
    s->running = false;
    s->win_open = false;
    s->release_pending = false;
    if (s->chord.n == 0) return;
    if (want) {
        s->emit_thru = true;
        for (int i = 0; i < s->chord.n; ++i)
            voices_note_on(&s->voices, beat, s->chord.held[i].ch, s->chord.held[i].key, s->chord.held[i].vel, INFINITY, emit, s);
        s->emit_thru = false;
    } else
        open_window(s, beat);
}

/* Всё отпущено: следующего удара нет. */
static void all_released(strum *s)
{
    s->win_open = false;
    s->running = false;
    if (param(s, STRUM_I_RELEASE_STOPS) >= 0.5) {      /* несыгранные струны отменяются */
        hit_cancel(s, s->blk_sample + s->evt_x);
        s->npend = 0;
    }
    /* Legato: следующего удара нет — хвост гаснет там, где начался бы следующий шаг. Правило: каждый путь, который
     * ставит running = false без voices_all_off, закрывает открытые голоса */
    voices_cap(&s->voices, s->next_beat, false);
    for (int i = 0; i < s->npend; ++i)
        if (isinf(s->pend[i].end)) s->pend[i].end = fmax(s->next_beat, s->pend[i].beat);
}

/* Chord Change «заново»: бой останавливается сразу, нажатие в том же сэмпле начинает его с первого шага рисунка.
 * «Продолжать сетку»: остановка решается после всех событий сэмпла — новый аккорд, нажатый в этом же
 * сэмпле, продолжает бой, как легато внахлёст. */
static void note_off(strum *s, double beat, int ch, int key)
{
    chord_release(&s->chord, ch, key);
    if (s->thru) { voices_off_key(&s->voices, beat, ch, key, emit, s); return; }   /* по высоте, не по аккорду */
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
    s->blk_sample = s->samples;
    follow_transport(s);                                /* привязка сетки к транспорту (этап 21) */
    if (s->kill_sounding) {
        voices_all_off(&s->voices, start_beat, emit, s);
        s->kill_sounding = false;
    }
    s->evt_x = 0;
    /* Thru сменили между блоками (окно, flush) — с сэмпла 0; есть события в сэмпле 0 — после их note-off */
    s->emit_now = true;                                 /* пока разбираются события: выход только от Thru */
    if (nin == 0 || in[0].time > 0) sync_thru(s, start_beat);
    s->emit_now = false;
    int i = 0;
    while (i < nin) {
        uint32_t x = in[i].time < s->blk_frames ? in[i].time : s->blk_frames - 1;
        int j = i;
        while (j < nin && (in[j].time < s->blk_frames ? in[j].time : s->blk_frames - 1) == x) ++j;
        advance(s, x);
        s->evt_x = x;
        s->emit_now = true;
        double beat = start_beat + x / samples_per_beat;
        for (int k = i; k < j; ++k) s->cls[k] = (uint8_t)order_class(s, &in[k]);
        for (int cls = 0; cls < 4; ++cls) {
            for (int k = i; k < j; ++k) {
                if (s->cls[k] != cls) continue;
                const strum_in *e = &in[k];
                if (e->type == STRUM_IN_PARAM) {
                    if (e->param >= 0 && e->param < STRUM_NPARAMS)
                        s->params.v[e->param] = strum_param_clamp(e->param, e->value);
                } else if (e->type == STRUM_IN_NOTE_ON) {
                    note_on(s, beat, e->ch, e->key, e->vel);
                } else {
                    note_off(s, beat, e->ch, e->key);
                }
            }
            /* после note-off нот, нажатых раньше, и до note-on: отпущенная в этом сэмпле клавиша не звучит
             * нулевой длины, новая — уже по новому режиму */
            if (cls == 1) sync_thru(s, beat);
        }
        if (s->release_pending) {
            s->release_pending = false;
            if (s->chord.n == 0) all_released(s);
        }
        s->emit_now = false;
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
    s->samples += s->blk_frames;
    return s->out_n;
}
