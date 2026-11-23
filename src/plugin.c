/*
 * STRUM: слой CLAP (VST3 — через clap-wrapper). Музыкальных решений здесь нет: события хоста переводятся
 * в вызовы ядра (strum.c) и обратно. Устройство — docs/ARCHITECTURE.md.
 */
#include <clap/clap.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "strum.h"
#include "clock.h"
#include "state.h"
#include "hostlog.h"
#include "gui.h"
#include "hitring.h"
#include <math.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#ifndef STRUM_VERSION
#define STRUM_VERSION "0.0.0"
#endif

#define MAX_IN    STRUM_MAX_IN
#define MAX_OUT   4096
#define MAX_THRU   512
#define STATE_CAP 65536
#define GQ_CAP      256   /* очередь жестов окна → process / flush (степень двойки) */
_Static_assert(STATE_CAP >= STRUM_STATE_MAX_BYTES, "state_buf мал для состояния");

/* Жест окна для хоста (gui-tech, 4.1): пишет главный поток, читает один потребитель — process или flush. */
typedef struct { int kind; int idx; double v; } gesture;

typedef struct {
    clap_plugin_t              plugin;
    const clap_host_t         *host;
    const clap_host_params_t  *host_params;
    const clap_host_state_t   *host_state;
    const clap_host_gui_t     *host_gui;
    _Atomic double             pv[STRUM_NPARAMS];  /* значения параметров: пишут главный поток и аудио */
    strum_bank                 bank;               /* рисунки: правда главного потока (save, load, окно) */
    strum_bank3                bank3;              /* банк между потоками: главный пишет, аудио читает */
    strum_view                 view;               /* вид окна (блок VIEW): только главный поток */
    unsigned                   load_version;       /* растёт на каждом state.load (окно бросает протяжку) */
    strum_gui                 *gui;                /* окно, пока хост его держит; главный поток */
    _Atomic double             tempo_ui;           /* темп последнего блока для окна */
    strum_hitring              hits;               /* записи ударов: аудио → окно (этап 11) */
    _Atomic double             ui_anchor;          /* сэмпл ядра = QPC·sr + anchor; NAN — времени нет */
    _Atomic double             ui_sr, ui_end;      /* частота; конец последнего блока по счётчику ядра */
    atomic_int                 ui_held;            /* аккорд держится */
    _Atomic double             test_now;           /* gui_test: «сейчас» задано (≥ 0), иначе −1 */
    double                     anchor;             /* аудио: min(сэмпл − QPC·sr) с утечкой вверх */
    gesture                    gq[GQ_CAP];
    atomic_uint                gq_w, gq_r;         /* пишет главный / потребитель, счётчики по модулю 2^32 */
    bool                       gq_open[STRUM_NPARAMS];  /* главный: BEGIN вошёл в очередь, END обязателен */
    strum                      core;               /* дальше — только аудиопоток */
    strum_clock                clock;
    bool                       was_playing;
    hostlog                   *log;                /* журнал хоста (флаг-файл), иначе NULL */
    strum_in                   in[MAX_IN];
    strum_out                  out[MAX_OUT];
    clap_event_midi_t          thru[MAX_THRU];     /* прочие MIDI-сообщения (CC, колесо) насквозь */
#ifdef STRUM_VST3
    clap_event_note_t          ends[MAX_IN];       /* входные note-off блока → NOTE_END для обёртки */
#endif
    uint8_t                    state_buf[STATE_CAP];
} plug;

/* ---------- описание ---------- */

static const char *const k_features[] = {
    CLAP_PLUGIN_FEATURE_INSTRUMENT,   /* первая: по ней Live ставит VST3 в инструменты */
    CLAP_PLUGIN_FEATURE_NOTE_EFFECT,
    CLAP_PLUGIN_FEATURE_UTILITY,
    NULL
};

static const clap_plugin_descriptor_t k_desc = {
    .clap_version = CLAP_VERSION_INIT,
    .id           = "com.trojan247.strum",     /* не менять: из него считается VST3 UID */
    .name         = "STRUM",
    .vendor       = "STRUM",
    .url          = "",
    .manual_url   = "",
    .support_url  = "",
    .version      = STRUM_VERSION,
    .description  = "Guitar strum: hold a chord, get down/up strokes in tempo",
    .features     = k_features,
};

/* Секунды монотонных часов (QPC: чтение без системного вызова, можно в аудиопотоке). */
static LARGE_INTEGER g_qpf;                            /* частота QPC: ставит s_create до всех потоков */
static double now_sec(void)
{
#ifdef _WIN32
    LARGE_INTEGER c, f = g_qpf;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    return 0;
#endif
}

static double pv_get(plug *p, int i) { return atomic_load_explicit(&p->pv[i], memory_order_relaxed); }
static void   pv_set(plug *p, int i, double v) { atomic_store_explicit(&p->pv[i], v, memory_order_relaxed); }

/* ---------- жизненный цикл ---------- */

static bool s_init(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    p->host_params = p->host->get_extension(p->host, CLAP_EXT_PARAMS);
    p->host_state = p->host->get_extension(p->host, CLAP_EXT_STATE);
    p->host_gui = p->host->get_extension(p->host, CLAP_EXT_GUI);
    p->log = hostlog_open(p);
    hostlog_main(p->log, "init", 0, 0, 0);
    return true;
}
static void s_destroy(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    if (p->gui) strum_gui_destroy(p->gui);
    hostlog_close(p->log);
    free(p);
}

static bool s_activate(const clap_plugin_t *pl, double sr, uint32_t minf, uint32_t maxf)
{
    (void)minf; (void)maxf;
    plug *p = pl->plugin_data;
    hostlog_main(p->log, "activate", sr, minf, maxf);
    clock_reset(&p->clock, sr);
    p->was_playing = false;
    p->anchor = NAN;                                    /* часы окна ставит первый блок */
    atomic_store_explicit(&p->ui_anchor, NAN, memory_order_relaxed);
    /* process ещё не идёт: жесты, накопленные неактивным плагином, хосту уже не нужны (gui-tech 4.1) */
    atomic_store_explicit(&p->gq_r, atomic_load_explicit(&p->gq_w, memory_order_acquire), memory_order_release);
    return true;
}
/* Деактивация, остановка, reset: ядро забывает план и аккорд; звучащие ноты получат note-off на сэмпле 0
 * первого process после повторного запуска (вне process события вывести нельзя). */
static void s_deactivate(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    hostlog_main(p->log, "deactivate", 0, 0, 0);
    strum_forget(&p->core);
    atomic_store_explicit(&p->ui_held, 0, memory_order_relaxed);
    atomic_store_explicit(&p->ui_anchor, NAN, memory_order_relaxed);   /* process не идёт: подсветке времени нет */
}
static bool s_start_processing(const clap_plugin_t *pl)
{
    hostlog_audio(((plug *)pl->plugin_data)->log, "start_processing");
    return true;
}
static void s_stop_processing(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    hostlog_audio(p->log, "stop_processing");
    strum_forget(&p->core);
}
static void s_reset(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    hostlog_audio(p->log, "reset");
    strum_forget(&p->core);
}

/* ---------- process ---------- */

/* Окну (этап 11): записи ударов в кольцо, держится ли аккорд, часы. Часы — самый «неторопливый» блок: Live зовёт
 * process пачками (грабля 9, R5), у блоков пачки сэмпл обгоняет QPC; берётся минимум сэмпл − QPC·sr, вверх он
 * ползёт на 10 мс за секунду звука (дрейф часов, смена буфера). */
static void publish_ui(plug *p, double t_blk, double s_blk, uint32_t frames)
{
    for (int i = 0; i < p->core.nhit; ++i) hitring_put(&p->hits, &p->core.hit[i]);
    p->core.nhit = 0;
    atomic_store_explicit(&p->ui_held, p->core.chord.n > 0, memory_order_relaxed);
    double sr = p->clock.sample_rate;
    double obs = s_blk - t_blk * sr;
    if (isnan(p->anchor) || obs < p->anchor) p->anchor = obs;
    else p->anchor += fmin(obs - p->anchor, frames * 0.01);
    atomic_store_explicit(&p->ui_sr, sr, memory_order_relaxed);
    atomic_store_explicit(&p->ui_end, s_blk + frames, memory_order_relaxed);
    atomic_store_explicit(&p->ui_anchor, p->anchor, memory_order_relaxed);
}

static void apply_param_event(plug *p, const clap_event_param_value_t *e, strum_in *in, int *nin)
{
    int idx = strum_param_index(e->param_id);
    if (idx < 0) return;
    double v = strum_param_clamp(idx, e->value);
    pv_set(p, idx, v);
    if (in && *nin < MAX_IN) {
        strum_in *x = &in[(*nin)++];
        memset(x, 0, sizeof *x);
        x->time = e->header.time; x->type = STRUM_IN_PARAM; x->param = idx; x->value = v;
    }
}

static void push_note_in(plug *p, int *nin, uint32_t time, bool on, int ch, int key, float vel)
{
    if (*nin >= MAX_IN || key < 0 || key > 127) return;
    strum_in *x = &p->in[(*nin)++];
    memset(x, 0, sizeof *x);
    x->time = time; x->type = on ? STRUM_IN_NOTE_ON : STRUM_IN_NOTE_OFF;
    x->ch = (int16_t)(ch < 0 || ch > 15 ? 0 : ch); x->key = (int16_t)key; x->vel = vel;
}

static void push_note_out(const clap_process_t *pr, const strum_out *o)
{
    clap_event_note_t ev;
    memset(&ev, 0, sizeof ev);
    ev.header.size = sizeof ev; ev.header.time = o->time;
    ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    ev.header.type = o->on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
    ev.note_id = -1; ev.port_index = 0; ev.channel = o->ch; ev.key = o->key; ev.velocity = o->vel;
    pr->out_events->try_push(pr->out_events, &ev.header);
}

static void log_block(plug *p, const clap_process_t *pr, double start, int nin, int nout, int nthru)
{
    const clap_event_transport_t *tr = pr->transport;
    hostlog_block b;
    memset(&b, 0, sizeof b);
    b.frames = pr->frames_count;
    b.flags = tr ? tr->flags : 0xffffffffu;           /* ffffffff — транспорта нет (NULL) */
    if (tr) {
        b.pos = (double)tr->song_pos_beats / CLAP_BEATTIME_FACTOR; b.tempo = tr->tempo;
        b.bar = (double)tr->bar_start / CLAP_BEATTIME_FACTOR;
        b.loop_s = (double)tr->loop_start_beats / CLAP_BEATTIME_FACTOR;
        b.loop_e = (double)tr->loop_end_beats / CLAP_BEATTIME_FACTOR;
    }
    b.steady = pr->steady_time;
    b.clock = start; b.delta = p->clock.last_delta; b.expected = p->clock.last_expected; b.jump = p->clock.last_jump;
    b.nin = nin; b.nout = nout;
    bool ask = hostlog_block_rec(p->log, &b);
    for (int i = 0; i < nin; ++i)
        if (p->in[i].type != STRUM_IN_PARAM)
            hostlog_event(p->log, 'I', p->in[i].time, p->in[i].type == STRUM_IN_NOTE_ON, p->in[i].ch, p->in[i].key, p->in[i].vel);
        else
            hostlog_event(p->log, 'P', p->in[i].time, true, p->in[i].param + 1, 0, p->in[i].value);
    for (int i = 0; i < nthru; ++i)                   /* C время on статус data1 data2 — MIDI насквозь (этап 12) */
        hostlog_event(p->log, 'C', p->thru[i].header.time, true, p->thru[i].data[0], p->thru[i].data[1], p->thru[i].data[2]);
    for (int i = 0; i < nout; ++i)
        hostlog_event(p->log, 'O', p->out[i].time, p->out[i].on, p->out[i].ch, p->out[i].key, p->out[i].vel);
    if (ask && p->host->request_callback) p->host->request_callback(p->host);
}

/* Жесты окна → хосту, в начале блока (время 0). Потребитель один: process или flush. */
static void drain_gestures(plug *p, const clap_output_events_t *out)
{
    unsigned r = atomic_load_explicit(&p->gq_r, memory_order_relaxed);
    unsigned w = atomic_load_explicit(&p->gq_w, memory_order_acquire);
    for (; r != w; ++r) {
        const gesture *g = &p->gq[r % GQ_CAP];
        clap_id id = strum_param_def_at(g->idx)->id;
        if (g->kind == STRUM_EDIT_SET) {
            clap_event_param_value_t e;
            memset(&e, 0, sizeof e);
            e.header.size = sizeof e; e.header.space_id = CLAP_CORE_EVENT_SPACE_ID; e.header.type = CLAP_EVENT_PARAM_VALUE;
            e.param_id = id; e.note_id = -1; e.port_index = -1; e.channel = -1; e.key = -1; e.value = g->v;
            out->try_push(out, &e.header);
        } else {
            clap_event_param_gesture_t e;
            memset(&e, 0, sizeof e);
            e.header.size = sizeof e; e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            e.header.type = g->kind == STRUM_EDIT_BEGIN ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END;
            e.param_id = id;
            out->try_push(out, &e.header);
        }
    }
    atomic_store_explicit(&p->gq_r, r, memory_order_release);
}

static clap_process_status s_process(const clap_plugin_t *pl, const clap_process_t *pr)
{
    plug *p = pl->plugin_data;
    const uint32_t frames = pr->frames_count;

    for (uint32_t b = 0; b < pr->audio_outputs_count; ++b) {       /* тишина */
        const clap_audio_buffer_t *ab = &pr->audio_outputs[b];
        for (uint32_t c = 0; c < ab->channel_count; ++c) {
            if (ab->data32 && ab->data32[c]) memset(ab->data32[c], 0, frames * sizeof(float));
            if (ab->data64 && ab->data64[c]) memset(ab->data64[c], 0, frames * sizeof(double));
        }
    }

    drain_gestures(p, pr->out_events);
    if (frames == 0) { hostlog_audio(p->log, "process 0 frames"); return CLAP_PROCESS_CONTINUE; }

    /* транспорт: темп и позиция на начало блока */
    double tempo = 0, pos = 0, bar_start = 0, bar_len = 4;
    bool playing = false, has_pos = false;
    const clap_event_transport_t *tr = pr->transport;
    if (tr) {
        if (tr->flags & CLAP_TRANSPORT_HAS_TEMPO) tempo = tr->tempo;
        playing = (tr->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
        if (playing && (tr->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE)) {
            has_pos = true; pos = (double)tr->song_pos_beats / CLAP_BEATTIME_FACTOR;
            bar_start = (double)tr->bar_start / CLAP_BEATTIME_FACTOR;   /* Live: начало такта (журнал этапа 2) */
        }
        if ((tr->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE) && tr->tsig_num > 0 && tr->tsig_denom > 0)
            bar_len = 4.0 * tr->tsig_num / tr->tsig_denom;
    }
    if (p->was_playing && !playing) strum_forget(&p->core);           /* стоп: всё погасить, аккорд забыть */
    p->was_playing = playing;

    for (int i = 0; i < STRUM_NPARAMS; ++i) p->core.params.v[i] = pv_get(p, i);
    p->core.bank = strum_bank3_acquire(&p->bank3);                   /* новый банк — с начала блока */

    /* входные события */
    int nin = 0, nthru = 0, nend = 0;
    const uint32_t nev = pr->in_events->size(pr->in_events);
    for (uint32_t i = 0; i < nev; ++i) {
        const clap_event_header_t *h = pr->in_events->get(pr->in_events, i);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
        switch (h->type) {
        case CLAP_EVENT_NOTE_ON: {          /* CLAP-диалект: velocity 0 — тоже нажатие */
            const clap_event_note_t *n = (const void *)h;
            push_note_in(p, &nin, h->time, true, n->channel, n->key, (float)n->velocity);
            break;
        }
        case CLAP_EVENT_NOTE_OFF: {
            const clap_event_note_t *n = (const void *)h;
            push_note_in(p, &nin, h->time, false, n->channel, n->key, 0);
#ifdef STRUM_VST3
            if (nend < MAX_IN) p->ends[nend++] = *n;
#endif
            break;
        }
        case CLAP_EVENT_PARAM_VALUE:
            apply_param_event(p, (const void *)h, p->in, &nin);
            break;
        case CLAP_EVENT_MIDI: {
            const clap_event_midi_t *m = (const void *)h;
            uint8_t st = m->data[0] & 0xF0, ch = m->data[0] & 0x0F;
            if (st == 0x90 && m->data[2] > 0)      push_note_in(p, &nin, h->time, true, ch, m->data[1], m->data[2] / 127.0f);
            else if (st == 0x80 || st == 0x90)     push_note_in(p, &nin, h->time, false, ch, m->data[1], 0);
            else if (nthru < MAX_THRU)             p->thru[nthru++] = *m;   /* CC, pitch bend и т. п. насквозь */
            break;
        }
        default: break;
        }
    }

    double start = clock_block(&p->clock, frames, tempo, has_pos, pos, bar_start, bar_len);
    p->core.grid = clock_grid(&p->clock);
    atomic_store_explicit(&p->tempo_ui, p->clock.tempo, memory_order_relaxed);
    double t_blk = now_sec(), s_blk = p->core.samples;
    int nout = strum_block(&p->core, start, clock_samples_per_beat(&p->clock), p->clock.tempo, frames,
                           p->in, nin, p->out, MAX_OUT);
    publish_ui(p, t_blk, s_blk, frames);
    if (p->log) log_block(p, pr, start, nin, nout, nthru);

    /* выход: ноты ядра и MIDI насквозь, по времени (оба списка уже упорядочены). В одном сэмпле CC и колесо
     * раньше нот: педаль и колесо действуют уже на первую струну удара (DECISIONS, этап 12). */
    int a = 0, b = 0;
    while (a < nout || b < nthru) {
        if (b >= nthru || (a < nout && p->out[a].time < p->thru[b].header.time)) push_note_out(pr, &p->out[a++]);
        else {
            clap_event_midi_t m = p->thru[b++];
            m.port_index = 0;
            if (m.header.time >= frames && frames) m.header.time = frames - 1;
            pr->out_events->try_push(pr->out_events, &m.header);
        }
    }
#ifdef STRUM_VST3
    /* clap-wrapper заносит каждую входную ноту в таблицу _activeNotes и освобождает строку только по NOTE_END
     * с выхода (W/detail/vst3/process.cpp, addToActiveNotes / removeFromActiveNotes): без этого таблица растёт
     * до деактивации. NOTE_END обёртка съедает, в Live он не уходит (DECISIONS, этап 2). */
    for (int i = 0; i < nend; ++i) {
        clap_event_note_t e = p->ends[i];
        e.header.type = CLAP_EVENT_NOTE_END; e.header.flags = 0;
        pr->out_events->try_push(pr->out_events, &e.header);
    }
#else
    (void)nend;
#endif
    return CLAP_PROCESS_CONTINUE;
}

/* ---------- params ---------- */

static uint32_t pa_count(const clap_plugin_t *pl) { (void)pl; return STRUM_NPARAMS; }

static bool pa_info(const clap_plugin_t *pl, uint32_t index, clap_param_info_t *info)
{
    (void)pl;
    const strum_param_def *d = strum_param_def_at((int)index);
    if (!d) return false;
    memset(info, 0, sizeof *info);
    info->id = d->id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    if (d->kind == STRUM_PK_ENUM) info->flags |= CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM;
    if (d->kind == STRUM_PK_INT || d->kind == STRUM_PK_BOOL) info->flags |= CLAP_PARAM_IS_STEPPED;
    strncpy(info->name, d->name, sizeof info->name - 1);
    info->module[0] = 0;
    info->min_value = d->min; info->max_value = d->max; info->default_value = d->def;
    return true;
}

static bool pa_value(const clap_plugin_t *pl, clap_id id, double *out)
{
    int idx = strum_param_index(id);
    if (idx < 0) return false;
    *out = pv_get(pl->plugin_data, idx);
    return true;
}

static bool pa_to_text(const clap_plugin_t *pl, clap_id id, double v, char *buf, uint32_t cap)
{
    (void)pl;
    int idx = strum_param_index(id);
    if (idx < 0) return false;
    strum_param_to_text(idx, v, buf, cap);
    return true;
}

static bool pa_from_text(const clap_plugin_t *pl, clap_id id, const char *s, double *out)
{
    (void)pl;
    int idx = strum_param_index(id);
    return idx >= 0 && strum_param_from_text(idx, s, out);
}

static void pa_flush(const clap_plugin_t *pl, const clap_input_events_t *in, const clap_output_events_t *out)
{
    plug *p = pl->plugin_data;
    drain_gestures(p, out);
    uint32_t n = in->size(in);
    for (uint32_t i = 0; i < n; ++i) {
        const clap_event_header_t *h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
            apply_param_event(p, (const void *)h, NULL, NULL);
    }
}

static const clap_plugin_params_t k_params = { pa_count, pa_info, pa_value, pa_to_text, pa_from_text, pa_flush };

/* ---------- state ---------- */

/* Журнал: что ушло в состояние / пришло из него. Хеш FNV-1a всего блоба (рисунки, вид) и параметры по три в строке
 * в порядке таблицы params.c — так сохранение и загрузка сверяются с .als и с тем, что потом шлёт хост. */
static void log_state(plug *p, const char *what, const strum_params *v, size_t len)
{
    if (!p->log) return;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) h = (h ^ p->state_buf[i]) * 16777619u;
    hostlog_main(p->log, what, (double)len, (double)h, p->load_version);
    for (int i = 0; i < STRUM_NPARAMS; i += 3)
        hostlog_main(p->log, "  params", v->v[i], i + 1 < STRUM_NPARAMS ? v->v[i + 1] : NAN,
                     i + 2 < STRUM_NPARAMS ? v->v[i + 2] : NAN);
}

static bool st_save(const clap_plugin_t *pl, const clap_ostream_t *os)
{
    plug *p = pl->plugin_data;
    strum_params v;
    for (int i = 0; i < STRUM_NPARAMS; ++i) v.v[i] = pv_get(p, i);
    size_t len = strum_state_save_view(&v, &p->bank, &p->view, p->state_buf, sizeof p->state_buf), at = 0;
    while (at < len) {
        int64_t w = os->write(os, p->state_buf + at, len - at);
        if (w <= 0) return false;
        at += (size_t)w;
    }
    log_state(p, "state save", &v, len);
    return true;
}

static bool st_load(const clap_plugin_t *pl, const clap_istream_t *is)
{
    plug *p = pl->plugin_data;
    size_t len = 0;
    for (;;) {
        if (len == STATE_CAP) return false;
        int64_t r = is->read(is, p->state_buf + len, STATE_CAP - len);
        if (r < 0) return false;
        if (r == 0) break;
        len += (size_t)r;
    }
    if (len == 0) { hostlog_main(p->log, "state load empty", 0, 0, 0); return true; }   /* остаются текущие */
    strum_params v;
    if (!strum_state_load_view(&v, &p->bank, &p->view, p->state_buf, len)) {
        hostlog_main(p->log, "state load rejected", (double)len, 0, 0);
        return false;
    }
    ++p->load_version;
    log_state(p, "state load", &v, len);
    strum_bank3_publish(&p->bank3, &p->bank);         /* банк раньше Slot: новый слот не играет старый банк */
    for (int i = 0; i < STRUM_NPARAMS; ++i) pv_set(p, i, v.v[i]);
    if (p->host_params) p->host_params->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
    return true;
}

static const clap_plugin_state_t k_state = { st_save, st_load };

/* ---------- окно (docs/design/gui-tech.md) ---------- */

static double m_param(void *ctx, int idx) { return pv_get(ctx, idx); }

/* Жест окна: значение сразу в pv (аудио возьмёт в начале блока, get_value и save видят сразу), жест — в очередь.
 * BEGIN и SET входят, только если свободно не меньше 2 мест; END входит всегда, если вошёл его BEGIN. */
static void m_edit(void *ctx, int kind, int idx, double v)
{
    plug *p = ctx;
    if (idx < 0 || idx >= STRUM_NPARAMS) return;
    v = strum_param_clamp(idx, v);
    if (kind == STRUM_EDIT_SET) pv_set(p, idx, v);
    unsigned w = atomic_load_explicit(&p->gq_w, memory_order_relaxed);
    unsigned used = w - atomic_load_explicit(&p->gq_r, memory_order_acquire);
    bool put;
    if (kind == STRUM_EDIT_END) { put = p->gq_open[idx] && used < GQ_CAP; p->gq_open[idx] = false; }
    else if (kind == STRUM_EDIT_BEGIN) { put = used + 2 <= GQ_CAP; p->gq_open[idx] = put; }
    else put = p->gq_open[idx] && used + 2 <= GQ_CAP;
    if (put) {
        p->gq[w % GQ_CAP] = (gesture){ kind, idx, v };
        atomic_store_explicit(&p->gq_w, w + 1, memory_order_release);
        if (p->host_params && p->host_params->request_flush) p->host_params->request_flush(p->host);
    }
    hostlog_main(p->log, kind == STRUM_EDIT_BEGIN ? "gui begin" : kind == STRUM_EDIT_SET ? "gui set" : "gui end", idx, v, put);
}

/* Правка удара (gui-tech 4.3): банк главного потока → тройной буфер; хосту — mark_dirty прямо (главный поток). */
static void m_bank_edited(void *ctx, bool first)
{
    plug *p = ctx;
    strum_bank3_publish(&p->bank3, &p->bank);
    if (first && p->host_state && p->host_state->mark_dirty) p->host_state->mark_dirty(p->host);
    hostlog_main(p->log, "gui bank", first, p->host_state != NULL, 0);
}

static int    m_hits(void *ctx, strum_hit *out) { return hitring_read(&((plug *)ctx)->hits, out); }
static bool   m_held(void *ctx) { return atomic_load_explicit(&((plug *)ctx)->ui_held, memory_order_relaxed) != 0; }
/* «Сейчас» по счётчику ядра; не дальше того, что уже отдано хосту. < 0 — времени нет (не анимировать). */
static double m_now(void *ctx)
{
    plug *p = ctx;
    double t = atomic_load_explicit(&p->test_now, memory_order_relaxed);
    if (t >= 0) return t;
    double a = atomic_load_explicit(&p->ui_anchor, memory_order_relaxed);
    if (isnan(a)) return -1;
    double now = now_sec() * atomic_load_explicit(&p->ui_sr, memory_order_relaxed) + a;
    double end = atomic_load_explicit(&p->ui_end, memory_order_relaxed);
    return now < end ? now : end;
}
static double m_tempo(void *ctx) { return atomic_load_explicit(&((plug *)ctx)->tempo_ui, memory_order_relaxed); }

static void m_resize(void *ctx, uint32_t w, uint32_t h)
{
    plug *p = ctx;
    bool ok = p->host_gui && p->host_gui->request_resize && p->host_gui->request_resize(p->host, w, h);
    hostlog_main(p->log, "gui request_resize", w, h, ok);
}

static void m_log(void *ctx, const char *what, double a, double b, double c) { hostlog_main(((plug *)ctx)->log, what, a, b, c); }

static bool g_is_api(const clap_plugin_t *pl, const char *api, bool floating)
{
    (void)pl;
    return !floating && api && !strcmp(api, CLAP_WINDOW_API_WIN32);
}
static bool g_preferred(const clap_plugin_t *pl, const char **api, bool *floating)
{
    (void)pl;
    *api = CLAP_WINDOW_API_WIN32; *floating = false;
    return true;
}
static bool g_create(const clap_plugin_t *pl, const char *api, bool floating)
{
    plug *p = pl->plugin_data;
    if (!g_is_api(pl, api, floating)) return false;
    if (p->gui) return true;
    strum_gui_model m = { p, m_param, m_edit, m_bank_edited, m_tempo, m_resize, m_log, m_hits, m_now, m_held,
                         &p->bank, &p->view, &p->load_version };
    p->gui = strum_gui_create(&m);
    hostlog_main(p->log, "gui create", p->gui != NULL, 0, 0);
    return p->gui != NULL;
}
static void g_destroy(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    hostlog_main(p->log, "gui destroy", 0, 0, 0);
    if (p->gui) strum_gui_destroy(p->gui);
    p->gui = NULL;
}
static bool g_set_scale(const clap_plugin_t *pl, double s)
{
    plug *p = pl->plugin_data;
    hostlog_main(p->log, "gui set_scale", s, 0, 0);
    if (!p->gui) return false;
    strum_gui_set_scale(p->gui, s);
    return true;
}
static bool g_get_size(const clap_plugin_t *pl, uint32_t *w, uint32_t *h)
{
    plug *p = pl->plugin_data;
    if (!p->gui) return false;
    strum_gui_size(p->gui, w, h);
    hostlog_main(p->log, "gui get_size", *w, *h, 0);
    return true;
}
static bool g_can_resize(const clap_plugin_t *pl) { (void)pl; return false; }
static bool g_hints(const clap_plugin_t *pl, clap_gui_resize_hints_t *h) { (void)pl; (void)h; return false; }
static bool g_adjust(const clap_plugin_t *pl, uint32_t *w, uint32_t *h) { return g_get_size(pl, w, h); }
static bool g_set_size(const clap_plugin_t *pl, uint32_t w, uint32_t h)
{
    uint32_t cw, ch;
    return g_get_size(pl, &cw, &ch) && cw == w && ch == h;
}
static bool g_set_parent(const clap_plugin_t *pl, const clap_window_t *win)
{
    plug *p = pl->plugin_data;
    bool ok = p->gui && win && strum_gui_set_parent(p->gui, win->win32);
    hostlog_main(p->log, "gui set_parent ok", ok, 0, 0);
    return ok;
}
static bool g_set_transient(const clap_plugin_t *pl, const clap_window_t *win) { (void)pl; (void)win; return false; }
static void g_suggest_title(const clap_plugin_t *pl, const char *t) { (void)pl; (void)t; }
static bool g_show(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    if (!p->gui) return false;
    strum_gui_show(p->gui, true);
    return true;
}
static bool g_hide(const clap_plugin_t *pl)
{
    plug *p = pl->plugin_data;
    if (!p->gui) return false;
    strum_gui_show(p->gui, false);
    return true;
}

static const clap_plugin_gui_t k_gui = {
    g_is_api, g_preferred, g_create, g_destroy, g_set_scale, g_get_size, g_can_resize, g_hints,
    g_adjust, g_set_size, g_set_parent, g_set_transient, g_suggest_title, g_show, g_hide
};

/* Частное расширение «strum.gui-key»: клавиши ввода числа из onKeyDown обёртки VST3
 * (patches/clap-wrapper/gui-key.patch). true — окно взяло клавишу, иначе она остаётся хосту. */
typedef struct { bool (*key)(const clap_plugin_t *pl, int ch, int code); } strum_gui_key_ext;
static bool k_key(const clap_plugin_t *pl, int ch, int code)
{
    plug *p = pl->plugin_data;
    bool took = p->gui && strum_gui_key(p->gui, ch, code);
    hostlog_main(p->log, "gui key", ch, code, took);
    return took;
}
static const strum_gui_key_ext k_gui_key = { k_key };

/* Частное расширение «strum.test-now» (только gui_test): «сейчас» окна задано в сэмплах счётчика ядра; < 0 — снова
 * по часам. Так кадр подсветки снимается в заданный момент без настоящего времени. */
typedef struct { void (*set)(const clap_plugin_t *pl, double sample); } strum_test_now_ext;
static void k_test_now(const clap_plugin_t *pl, double sample)
{
    atomic_store_explicit(&((plug *)pl->plugin_data)->test_now, sample, memory_order_relaxed);
}
static const strum_test_now_ext k_test_now_ext = { k_test_now };

#ifdef STRUM_TEST_HOOKS
/* Только тестовая сборка STRUM_test.clap: «strum.test-dialog» ставит крючок на место окна выбора файла (gui_test). */
typedef struct { void (*set)(bool (*fn)(void *ctx, bool save, wchar_t *path, int cap), void *ctx); } strum_test_dialog_ext;
static void k_test_dialog(bool (*fn)(void *, bool, wchar_t *, int), void *ctx)
{
    strum_gui_test_dialog = fn;
    strum_gui_test_dialog_ctx = ctx;
}
static const strum_test_dialog_ext k_test_dialog_ext = { k_test_dialog };
#endif

/* ---------- порты ---------- */

static uint32_t ap_count(const clap_plugin_t *pl, bool is_input) { (void)pl; return is_input ? 0 : 1; }
static bool ap_get(const clap_plugin_t *pl, uint32_t idx, bool is_input, clap_audio_port_info_t *info)
{
    (void)pl;
    if (is_input || idx != 0) return false;
    memset(info, 0, sizeof *info);
    info->id = 0;
    strcpy(info->name, "Out");
    info->channel_count = 2;
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
static const clap_plugin_audio_ports_t k_audio_ports = { ap_count, ap_get };

static uint32_t np_count(const clap_plugin_t *pl, bool is_input) { (void)pl; (void)is_input; return 1; }
static bool np_get(const clap_plugin_t *pl, uint32_t idx, bool is_input, clap_note_port_info_t *info)
{
    (void)pl;
    if (idx != 0) return false;
    memset(info, 0, sizeof *info);
    info->id = is_input ? 0 : 1;
    /* MIDI-диалект и в VST3: только так wrapper отдаёт Live IMidiMapping, и CC с колесом приходят на вход
     * (DECISIONS, этап 12). Ноты wrapper всё равно переводит в NOTE_ON/OFF. */
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    strcpy(info->name, is_input ? "Notes In" : "Notes Out");
    return true;
}
static const clap_plugin_note_ports_t k_note_ports = { np_count, np_get };

static const void *s_get_extension(const clap_plugin_t *pl, const char *id)
{
    (void)pl;
    if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &k_audio_ports;
    if (!strcmp(id, CLAP_EXT_NOTE_PORTS))  return &k_note_ports;
    if (!strcmp(id, CLAP_EXT_PARAMS))      return &k_params;
    if (!strcmp(id, CLAP_EXT_STATE))       return &k_state;
    if (!strcmp(id, CLAP_EXT_GUI))         return &k_gui;
    if (!strcmp(id, "strum.gui-key"))      return &k_gui_key;
    if (!strcmp(id, "strum.test-now"))     return &k_test_now_ext;
#ifdef STRUM_TEST_HOOKS
    if (!strcmp(id, "strum.test-dialog"))  return &k_test_dialog_ext;
#endif
    return NULL;
}
static void s_on_main_thread(const clap_plugin_t *pl) { hostlog_flush(((plug *)pl->plugin_data)->log); }

static const clap_plugin_t *s_create(const clap_host_t *host)
{
    plug *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->host = host;
    strum_init(&p->core);
    p->bank = strum_factory_bank;
    strum_bank3_init(&p->bank3, &p->bank);
    p->core.bank = strum_bank3_acquire(&p->bank3);
    for (int i = 0; i < STRUM_NPARAMS; ++i) pv_set(p, i, p->core.params.v[i]);
    strum_view_defaults(&p->view);
    atomic_init(&p->tempo_ui, 120.0);                  /* до первого блока лента рисуется на 120 */
    hitring_init(&p->hits);
#ifdef _WIN32
    QueryPerformanceFrequency(&g_qpf);
#endif
    atomic_init(&p->ui_anchor, NAN); atomic_init(&p->ui_sr, 48000.0); atomic_init(&p->ui_end, 0.0);
    atomic_init(&p->ui_held, 0); atomic_init(&p->test_now, -1.0);
    p->anchor = NAN;
    atomic_init(&p->gq_w, 0u); atomic_init(&p->gq_r, 0u);
    clock_reset(&p->clock, 48000);
    p->plugin.desc             = &k_desc;
    p->plugin.plugin_data      = p;
    p->plugin.init             = s_init;
    p->plugin.destroy          = s_destroy;
    p->plugin.activate         = s_activate;
    p->plugin.deactivate       = s_deactivate;
    p->plugin.start_processing = s_start_processing;
    p->plugin.stop_processing  = s_stop_processing;
    p->plugin.reset            = s_reset;
    p->plugin.process          = s_process;
    p->plugin.get_extension    = s_get_extension;
    p->plugin.on_main_thread   = s_on_main_thread;
    return &p->plugin;
}

/* ---------- фабрика и вход ---------- */

static uint32_t f_count(const clap_plugin_factory_t *f) { (void)f; return 1; }
static const clap_plugin_descriptor_t *f_desc(const clap_plugin_factory_t *f, uint32_t i)
{ (void)f; return i == 0 ? &k_desc : NULL; }
static const clap_plugin_t *f_create(const clap_plugin_factory_t *f, const clap_host_t *host, const char *id)
{
    (void)f;
    if (!clap_version_is_compatible(host->clap_version) || strcmp(id, k_desc.id)) return NULL;
    return s_create(host);
}
static const clap_plugin_factory_t k_factory = { f_count, f_desc, f_create };

static bool e_init(const char *path) { (void)path; return true; }
static void e_deinit(void) {}
static const void *e_get_factory(const char *id)
{ return !strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &k_factory : NULL; }

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = e_init,
    .deinit       = e_deinit,
    .get_factory  = e_get_factory,
};
