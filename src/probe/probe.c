/*
 * STRUM Probe: проверочный микроплагин (CLAP; VST3 через clap-wrapper).
 *
 * Инструмент без звука (стерео-выход с тишиной), note-вход и note-выход.
 *  - входящие ноты проходят насквозь;
 *  - на каждый note-on добавляется эхо: +12 полутонов через 1/8 по темпу хоста,
 *    длиной 1/16, с note-off;
 *  - остановка транспорта: эхо отменяется, звучащие эхо-ноты гасятся.
 * Цель: убедиться, что Live 12 принимает MIDI-выход плагина и тайминг сэмпл-точный.
 */
#include <clap/clap.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MAX_SCHED 512
#define MAX_OUT   1024

typedef struct {
    int64_t  when;      /* абсолютное время в сэмплах */
    uint16_t type;      /* CLAP_EVENT_NOTE_ON / OFF */
    int16_t  port, channel, key;
    double   velocity;
} sched_ev;

typedef struct { uint32_t time; uint32_t seq; clap_event_note_t ev; } out_ev;

typedef struct {
    clap_plugin_t        plugin;
    const clap_host_t   *host;
    double               sample_rate;
    int64_t              now;            /* сэмплов с активации */
    double               tempo;          /* последний известный темп */
    int                  was_playing;
    sched_ev             sched[MAX_SCHED];
    int                  nsched;
    uint8_t              sounding[16][128]; /* сколько эхо-нот звучит на канал/ключ */
    out_ev               out[MAX_OUT];      /* выходные события текущего блока */
} probe_t;

/* ---------- описание ---------- */

static const char *const k_features[] = {
    CLAP_PLUGIN_FEATURE_INSTRUMENT,   /* первая: Live ищет VST3 по первой категории */
    CLAP_PLUGIN_FEATURE_NOTE_EFFECT,
    CLAP_PLUGIN_FEATURE_UTILITY,
    NULL
};

static const clap_plugin_descriptor_t k_desc = {
    .clap_version = CLAP_VERSION_INIT,
    .id           = "com.trojan247.strum.probe",
    .name         = "STRUM Probe",
    .vendor       = "STRUM",
    .url          = "",
    .manual_url   = "",
    .support_url  = "",
    .version      = "0.0.1",
    .description  = "MIDI out / timing probe for STRUM",
    .features     = k_features,
};

/* ---------- расписание ---------- */

static void sched_add(probe_t *p, int64_t when, uint16_t type, int16_t port,
                      int16_t ch, int16_t key, double vel)
{
    if (p->nsched >= MAX_SCHED) return;
    sched_ev *e = &p->sched[p->nsched++];
    e->when = when; e->type = type; e->port = port; e->channel = ch; e->key = key;
    e->velocity = vel;
}

static void sched_remove(probe_t *p, int i)
{
    p->sched[i] = p->sched[--p->nsched];
}

/* ---------- блок выходных событий (сортировка по времени) ---------- */

static int out_cmp(const void *a, const void *b)
{
    const out_ev *x = a, *y = b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

static void out_note(out_ev *buf, int *n, uint32_t time, uint16_t type,
                     int16_t port, int16_t ch, int16_t key, double vel)
{
    if (*n >= MAX_OUT) return;
    out_ev *o = &buf[*n];
    memset(o, 0, sizeof *o);
    o->time = time; o->seq = (uint32_t)*n;
    o->ev.header.size     = sizeof(clap_event_note_t);
    o->ev.header.time     = time;
    o->ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    o->ev.header.type     = type;
    o->ev.note_id = -1; o->ev.port_index = port; o->ev.channel = ch; o->ev.key = key;
    o->ev.velocity = vel;
    (*n)++;
}

/* ---------- plugin ---------- */

static bool probe_init(const clap_plugin_t *pl) { (void)pl; return true; }
static void probe_destroy(const clap_plugin_t *pl) { free(pl->plugin_data); }

static void probe_clear(probe_t *p)
{
    p->nsched = 0;
    memset(p->sounding, 0, sizeof p->sounding);
}

static bool probe_activate(const clap_plugin_t *pl, double sr, uint32_t minf, uint32_t maxf)
{
    (void)minf; (void)maxf;
    probe_t *p = pl->plugin_data;
    p->sample_rate = sr; p->now = 0; p->was_playing = 0;
    probe_clear(p);
    return true;
}
static void probe_deactivate(const clap_plugin_t *pl) { probe_clear(pl->plugin_data); }
static bool probe_start_processing(const clap_plugin_t *pl) { (void)pl; return true; }
static void probe_stop_processing(const clap_plugin_t *pl) { (void)pl; }
static void probe_reset(const clap_plugin_t *pl) { probe_clear(pl->plugin_data); }

static void handle_note_on(probe_t *p, out_ev *out, int *nout, uint32_t t,
                           int16_t port, int16_t ch, int16_t key, double vel)
{
    out_note(out, nout, t, CLAP_EVENT_NOTE_ON, port, ch, key, vel);   /* насквозь */
    int16_t ek = key + 12;
    if (ek > 127) return;
    double spb = 60.0 / p->tempo * p->sample_rate;                      /* сэмплов на четверть */
    int64_t on  = p->now + t + (int64_t)(0.5  * spb + 0.5);             /* 1/8 */
    int64_t off = on        + (int64_t)(0.25 * spb + 0.5);              /* длина 1/16 */
    sched_add(p, on,  CLAP_EVENT_NOTE_ON,  port, ch, ek, vel);
    sched_add(p, off, CLAP_EVENT_NOTE_OFF, port, ch, ek, 0.0);
}

static clap_process_status probe_process(const clap_plugin_t *pl, const clap_process_t *pr)
{
    probe_t *p = pl->plugin_data;
    const uint32_t nframes = pr->frames_count;
    out_ev *out = p->out;
    int nout = 0;

    /* тишина на всех выходах */
    for (uint32_t b = 0; b < pr->audio_outputs_count; ++b) {
        const clap_audio_buffer_t *ab = &pr->audio_outputs[b];
        for (uint32_t c = 0; c < ab->channel_count; ++c)
            if (ab->data32 && ab->data32[c]) memset(ab->data32[c], 0, nframes * sizeof(float));
        /* constant_mask: все каналы константные (ноль) */
    }

    /* транспорт */
    int playing = 0;
    if (pr->transport) {
        if ((pr->transport->flags & CLAP_TRANSPORT_HAS_TEMPO) && pr->transport->tempo > 1.0)
            p->tempo = pr->transport->tempo;
        playing = (pr->transport->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
    }
    if (p->was_playing && !playing) {
        /* стоп: отменить эхо, погасить звучащие эхо-ноты */
        p->nsched = 0;
        for (int ch = 0; ch < 16; ++ch)
            for (int k = 0; k < 128; ++k)
                while (p->sounding[ch][k]) {
                    p->sounding[ch][k]--;
                    out_note(out, &nout, 0, CLAP_EVENT_NOTE_OFF, 0, (int16_t)ch, (int16_t)k, 0.0);
                }
    }
    p->was_playing = playing;

    /* входные события */
    const uint32_t nin = pr->in_events->size(pr->in_events);
    for (uint32_t i = 0; i < nin; ++i) {
        const clap_event_header_t *h = pr->in_events->get(pr->in_events, i);
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
        uint32_t t = h->time < nframes ? h->time : (nframes ? nframes - 1 : 0);
        if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF) {
            const clap_event_note_t *n = (const clap_event_note_t *)h;
            int16_t ch = n->channel < 0 ? 0 : n->channel;
            if (n->key < 0) continue;
            if (h->type == CLAP_EVENT_NOTE_ON && n->velocity > 0.0)
                handle_note_on(p, out, &nout, t, n->port_index, ch, n->key, n->velocity);
            else
                out_note(out, &nout, t, CLAP_EVENT_NOTE_OFF, n->port_index, ch, n->key, n->velocity);
        } else if (h->type == CLAP_EVENT_MIDI) {
            const clap_event_midi_t *m = (const clap_event_midi_t *)h;
            uint8_t st = m->data[0] & 0xF0, ch = m->data[0] & 0x0F;
            if (st == 0x90 && m->data[2] > 0)
                handle_note_on(p, out, &nout, t, m->port_index, ch, m->data[1], m->data[2] / 127.0);
            else if (st == 0x80 || st == 0x90)
                out_note(out, &nout, t, CLAP_EVENT_NOTE_OFF, m->port_index, ch, m->data[1], m->data[2] / 127.0);
        }
    }

    /* запланированные события, попавшие в этот блок */
    const int64_t end = p->now + nframes;
    for (int i = 0; i < p->nsched; ) {
        sched_ev *e = &p->sched[i];
        if (e->when < end) {
            int64_t off = e->when - p->now;
            uint32_t t = off < 0 ? 0 : (uint32_t)off;
            out_note(out, &nout, t, e->type, e->port, e->channel, e->key, e->velocity);
            if (e->type == CLAP_EVENT_NOTE_ON) p->sounding[e->channel][e->key]++;
            else if (p->sounding[e->channel][e->key]) p->sounding[e->channel][e->key]--;
            sched_remove(p, i);
        } else ++i;
    }

    qsort(out, (size_t)nout, sizeof *out, out_cmp);
    for (int i = 0; i < nout; ++i)
        pr->out_events->try_push(pr->out_events, &out[i].ev.header);

    p->now = end;
    return CLAP_PROCESS_CONTINUE;
}

/* ---------- расширения ---------- */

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
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect  = CLAP_NOTE_DIALECT_CLAP;
    strcpy(info->name, is_input ? "Notes In" : "Notes Out");
    return true;
}
static const clap_plugin_note_ports_t k_note_ports = { np_count, np_get };

static const void *probe_get_extension(const clap_plugin_t *pl, const char *id)
{
    (void)pl;
    if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &k_audio_ports;
    if (!strcmp(id, CLAP_EXT_NOTE_PORTS))  return &k_note_ports;
    return NULL;
}
static void probe_on_main_thread(const clap_plugin_t *pl) { (void)pl; }

static const clap_plugin_t *probe_create(const clap_host_t *host)
{
    probe_t *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->host = host;
    p->tempo = 120.0;
    p->sample_rate = 48000.0;
    p->plugin.desc             = &k_desc;
    p->plugin.plugin_data      = p;
    p->plugin.init             = probe_init;
    p->plugin.destroy          = probe_destroy;
    p->plugin.activate         = probe_activate;
    p->plugin.deactivate       = probe_deactivate;
    p->plugin.start_processing = probe_start_processing;
    p->plugin.stop_processing  = probe_stop_processing;
    p->plugin.reset            = probe_reset;
    p->plugin.process          = probe_process;
    p->plugin.get_extension    = probe_get_extension;
    p->plugin.on_main_thread   = probe_on_main_thread;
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
    return probe_create(host);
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
