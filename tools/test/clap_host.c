/* Мини-хост CLAP для проверки пробника: note-on → лог выходных событий с абсолютным временем.
 * clap_host.exe <plugin.clap> [tempo] [block] */
#include <clap/clap.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const void *h_ext(const clap_host_t *h, const char *id) { (void)h; (void)id; return NULL; }
static void h_nop(const clap_host_t *h) { (void)h; }
static const clap_host_t host = { CLAP_VERSION_INIT, NULL, "strum-test", "", "", "0", h_ext, h_nop, h_nop, h_nop };

#define MAXIN 8
static clap_event_note_t in_buf[MAXIN]; static uint32_t in_n;
static uint32_t in_size(const clap_input_events_t *l) { (void)l; return in_n; }
static const clap_event_header_t *in_get(const clap_input_events_t *l, uint32_t i) { (void)l; return &in_buf[i].header; }
static const clap_input_events_t in_ev = { NULL, in_size, in_get };

static long long block_start;
static int last_time = -1;
static bool out_push(const clap_output_events_t *l, const clap_event_header_t *e)
{
    (void)l;
    if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF) {
        const clap_event_note_t *n = (const void *)e;
        printf("%-3s key=%3d vel=%.3f t=%lld%s\n", e->type == CLAP_EVENT_NOTE_ON ? "ON" : "OFF",
               n->key, n->velocity, block_start + e->time, (int)e->time < last_time ? "  !!UNSORTED" : "");
        last_time = (int)e->time;
    }
    return true;
}
static const clap_output_events_t out_ev = { NULL, out_push };

static void note(uint16_t type, uint32_t t, int key)
{
    clap_event_note_t *n = &in_buf[in_n++];
    memset(n, 0, sizeof *n);
    n->header.size = sizeof *n; n->header.time = t; n->header.type = type;
    n->note_id = -1; n->channel = 0; n->key = (int16_t)key; n->velocity = 0.8;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    double tempo = argc > 2 ? atof(argv[2]) : 120.0;
    uint32_t bs = argc > 3 ? (uint32_t)atoi(argv[3]) : 256;
    HMODULE m = LoadLibraryA(argv[1]);
    if (!m) { printf("load failed\n"); return 1; }
    const clap_plugin_entry_t *e = (const void *)GetProcAddress(m, "clap_entry");
    e->init(argv[1]);
    const clap_plugin_factory_t *f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    const clap_plugin_descriptor_t *d = f->get_plugin_descriptor(f, 0);
    printf("plugin: %s (%s)\n", d->name, d->id);
    const clap_plugin_t *p = f->create_plugin(f, &host, d->id);
    p->init(p); p->activate(p, 48000, 1, 4096); p->start_processing(p);

    float l[4096], r[4096]; float *ch[2] = { l, r };
    clap_audio_buffer_t ob = { ch, NULL, 2, 0, 0 };
    clap_event_transport_t tr; memset(&tr, 0, sizeof tr);
    tr.header.size = sizeof tr; tr.header.type = CLAP_EVENT_TRANSPORT;
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_IS_PLAYING; tr.tempo = tempo;
    clap_process_t pr = { 0 };
    pr.frames_count = bs; pr.transport = &tr; pr.audio_outputs = &ob; pr.audio_outputs_count = 1;
    pr.in_events = &in_ev; pr.out_events = &out_ev; pr.steady_time = -1;

    /* сценарий: note-on 60 в блоке 0 на смещении 10, note-off через ~0.1 с;
       note-on 64 на блоке 100; стоп транспорта на блоке 102 (эхо 64 должно отмениться) */
    for (int b = 0; b < 200; ++b) {
        in_n = 0; last_time = -1; block_start = (long long)b * bs;
        if (b == 0)  note(CLAP_EVENT_NOTE_ON, 10, 60);
        if (b == 20) note(CLAP_EVENT_NOTE_OFF, 0, 60);
        if (b == 100) note(CLAP_EVENT_NOTE_ON, 5, 64);
        if (b == 102) { tr.flags &= ~CLAP_TRANSPORT_IS_PLAYING; printf("-- transport stop at %lld\n", block_start); }
        p->process(p, &pr);
    }
    p->stop_processing(p); p->deactivate(p); p->destroy(p); e->deinit();
    printf("expect: echo 72 ON at %lld, OFF at %lld\n", 10 + (long long)(0.5 * 60 / tempo * 48000 + 0.5),
           10 + (long long)(0.5 * 60 / tempo * 48000 + 0.5) + (long long)(0.25 * 60 / tempo * 48000 + 0.5));
    return 0;
}
