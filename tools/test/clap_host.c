/* Мини-хост CLAP: грузит настоящий STRUM.clap и проверяет слой CLAP.
 *   clap_host.exe <STRUM.clap> [-v]
 *   clap_host.exe <STRUM.clap> --script <файл> [блок]  — прогнать сценарий и напечатать выход
 *     (строки файла: "tempo T", "on доля высота велосити", "off доля высота", "param доля id значение", "end доля",
 *      "jump доля позиция" и "play доля позиция" — транспорт с позиции (с блока этой доли), "stop доля 0";
 *      выход: "ON|OFF высота велосити127 сэмпл"; так check_live_recording.py --plugin сверяет такты Live)
 * Сценарии: тест 1 и 3 спецификации, блоки 1/64/256/4096, круг сохранения, состояние этапа 1 (id 2-9),
 * деактивация посреди удара, note-on с velocity 0, генератор аккордов (канал клавиши). Выход 0 — всё прошло; -v печатает лог выходных событий с абсолютным временем. */
#include <clap/clap.h>
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SR 48000.0
static int g_fail, g_checks, g_verbose;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------- хост ---------- */
static int g_rescans;
static void hp_rescan(const clap_host_t *h, clap_param_rescan_flags f) { (void)h; (void)f; g_rescans++; }
static void hp_clear(const clap_host_t *h, clap_id id, clap_param_clear_flags f) { (void)h; (void)id; (void)f; }
static void hp_flush(const clap_host_t *h) { (void)h; }
static const clap_host_params_t host_params = { hp_rescan, hp_clear, hp_flush };
static const void *h_ext(const clap_host_t *h, const char *id)
{ (void)h; return !strcmp(id, CLAP_EXT_PARAMS) ? &host_params : NULL; }
static void h_nop(const clap_host_t *h) { (void)h; }
static const clap_host_t host = { CLAP_VERSION_INIT, NULL, "strum-test", "", "", "0", h_ext, h_nop, h_nop, h_nop };

/* ---------- входные события ---------- */
typedef union { clap_event_header_t h; clap_event_note_t n; clap_event_param_value_t p; clap_event_midi_t m; } any_ev;
#define MAXIN 256
static any_ev in_buf[MAXIN]; static uint32_t in_n;
static uint32_t in_size(const clap_input_events_t *l) { (void)l; return in_n; }
static const clap_event_header_t *in_get(const clap_input_events_t *l, uint32_t i) { (void)l; return &in_buf[i].h; }
static const clap_input_events_t in_ev = { NULL, in_size, in_get };

static int g_in_ch;   /* канал входных нот */
static void push_note(uint16_t type, uint32_t t, int key, double vel)
{
    clap_event_note_t *n = &in_buf[in_n++].n;
    memset(n, 0, sizeof *n);
    n->header.size = sizeof *n; n->header.time = t; n->header.type = type; n->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    n->note_id = -1; n->channel = (int16_t)g_in_ch; n->key = (int16_t)key; n->velocity = vel;
}
static void push_param(uint32_t t, clap_id id, double v)
{
    clap_event_param_value_t *p = &in_buf[in_n++].p;
    memset(p, 0, sizeof *p);
    p->header.size = sizeof *p; p->header.time = t; p->header.type = CLAP_EVENT_PARAM_VALUE;
    p->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    p->param_id = id; p->note_id = -1; p->port_index = -1; p->channel = -1; p->key = -1; p->value = v;
}

static void push_midi(uint32_t t, uint8_t st, uint8_t d1, uint8_t d2)
{
    clap_event_midi_t *m = &in_buf[in_n++].m;
    memset(m, 0, sizeof *m);
    m->header.size = sizeof *m; m->header.time = t; m->header.type = CLAP_EVENT_MIDI;
    m->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    m->data[0] = st; m->data[1] = d1; m->data[2] = d2;
}

/* ---------- выход ---------- */
typedef struct { long long t; int on, key; double vel; int ch; } rec;
#define MAXREC 65536    /* сквозной сценарий тестового проекта Live (этап 17: ~17 тыс. событий) */
static rec g_rec[MAXREC]; static int g_nrec;
typedef struct { long long t; uint8_t d[3]; int seq; } mrec;   /* MIDI насквозь; seq — номер среди всех событий выхода */
static mrec g_mrec[1024]; static int g_nmrec, g_seq;
static int g_rec_seq[MAXREC];
static long long block_start; static int last_time;
static bool out_push(const clap_output_events_t *l, const clap_event_header_t *e)
{
    (void)l;
    if (e->type == CLAP_EVENT_MIDI) {
        const clap_event_midi_t *m = (const void *)e;
        CHECK((int)e->time >= last_time, "MIDI на выходе не по времени: %u после %d", e->time, last_time);
        last_time = (int)e->time;
        if (g_nmrec < 1024) g_mrec[g_nmrec++] = (mrec){ block_start + e->time, { m->data[0], m->data[1], m->data[2] }, g_seq };
        g_seq++;
        return true;
    }
    if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF) g_rec_seq[g_nrec < MAXREC ? g_nrec : 0] = g_seq++;
    if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF) {
        const clap_event_note_t *n = (const void *)e;
        CHECK((int)e->time >= last_time, "выход не по времени: %u после %d", e->time, last_time);
        last_time = (int)e->time;
        static bool full;
        if (g_nrec == MAXREC && !full) { full = true; CHECK(false, "выход не влез в запись (%d событий)", MAXREC); }
        if (g_nrec < MAXREC) g_rec[g_nrec++] = (rec){ block_start + e->time, e->type == CLAP_EVENT_NOTE_ON, n->key, n->velocity, n->channel };
        if (g_verbose) printf("    %-3s key=%3d vel=%.3f t=%lld\n", e->type == CLAP_EVENT_NOTE_ON ? "ON" : "OFF",
                              n->key, n->velocity, block_start + e->time);
    }
    return true;
}
static const clap_output_events_t out_ev = { NULL, out_push };

/* ---------- плагин ---------- */
static const clap_plugin_factory_t *g_f;
static const clap_plugin_descriptor_t *g_d;
static const clap_plugin_t *make(void)
{
    const clap_plugin_t *p = g_f->create_plugin(g_f, &host, g_d->id);
    p->init(p); p->activate(p, SR, 1, 4096); p->start_processing(p);
    return p;
}
static void kill(const clap_plugin_t *p) { p->stop_processing(p); p->deactivate(p); p->destroy(p); }

/* Сценарий: события (доля, тип, высота/id, значение); hook — что сделать перед блоком с этим сэмплом. */
typedef struct { double beat; int kind; int key; double v; } sev;   /* kind: 0 on, 1 off, 2 param, 3 deactivate+activate,
                                                                       4 стоп транспорта, 5 транспорта нет (NULL),
                                                                       6 MIDI: key = статус | data1 << 8, v = data2,
                                                                       7 перескок транспорта: позиция v (этап 21),
                                                                       8 пуск транспорта с позиции v */
static long long b2s(double tempo, double b) { return (long long)floor(b * SR * 60.0 / tempo + 0.5); }

static void run(const clap_plugin_t *p, double tempo, const sev *ev, int nev, double beats, uint32_t bs)
{
    static float l[4096], r[4096]; float *ch[2] = { l, r };
    clap_audio_buffer_t ob = { ch, NULL, 2, 0, 0 };
    clap_event_transport_t tr; memset(&tr, 0, sizeof tr);
    tr.header.size = sizeof tr; tr.header.type = CLAP_EVENT_TRANSPORT;
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_IS_PLAYING | CLAP_TRANSPORT_HAS_BEATS_TIMELINE |
               CLAP_TRANSPORT_HAS_TIME_SIGNATURE; tr.tempo = tempo;
    tr.tsig_num = 4; tr.tsig_denom = 4;                  /* такт 4/4, начало такта — как в Live (bar_start) */
    clap_process_t pr; memset(&pr, 0, sizeof pr);
    pr.transport = &tr; pr.audio_outputs = &ob; pr.audio_outputs_count = 1;
    pr.in_events = &in_ev; pr.out_events = &out_ev; pr.steady_time = -1;
    g_nrec = 0; g_nmrec = 0; g_seq = 0;
    long long total = b2s(tempo, beats);
    double song_off = 0;                                 /* позиция транспорта − доля сценария (перескок, этап 21) */
    int ei = 0;
    for (long long at = 0; at < total; at += bs) {
        in_n = 0; last_time = -1; block_start = at;
        while (ei < nev && b2s(tempo, ev[ei].beat) < at + bs) {
            long long t = b2s(tempo, ev[ei].beat);
            if (ev[ei].kind == 0) push_note(CLAP_EVENT_NOTE_ON, (uint32_t)(t - at), ev[ei].key, ev[ei].v);
            else if (ev[ei].kind == 1) push_note(CLAP_EVENT_NOTE_OFF, (uint32_t)(t - at), ev[ei].key, 0);
            else if (ev[ei].kind == 2) push_param((uint32_t)(t - at), (clap_id)ev[ei].key, ev[ei].v);
            else if (ev[ei].kind == 3) { p->stop_processing(p); p->deactivate(p); p->activate(p, SR, 1, 4096); p->start_processing(p); }
            else if (ev[ei].kind == 6) push_midi((uint32_t)(t - at), (uint8_t)(ev[ei].key & 0xFF), (uint8_t)(ev[ei].key >> 8), (uint8_t)ev[ei].v);
            else if (ev[ei].kind == 4) tr.flags &= ~(uint32_t)(CLAP_TRANSPORT_IS_PLAYING | CLAP_TRANSPORT_HAS_BEATS_TIMELINE);
            else if (ev[ei].kind == 7 || ev[ei].kind == 8) {   /* с этого блока позиция — v (на начале блока) */
                song_off = ev[ei].v - at * tempo / 60.0 / SR;
                if (ev[ei].kind == 8) tr.flags |= CLAP_TRANSPORT_IS_PLAYING | CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
            }
            else pr.transport = NULL;
            ei++;
        }
        pr.frames_count = bs;
        tr.song_pos_beats = (clap_beattime)llround((at * tempo / 60.0 / SR + song_off) * CLAP_BEATTIME_FACTOR);
        tr.bar_start = (clap_beattime)(floor((double)tr.song_pos_beats / CLAP_BEATTIME_FACTOR / 4) * 4 * CLAP_BEATTIME_FACTOR);
        p->process(p, &pr);
    }
}

static void check_pairs(const char *what)
{
    int s[128] = { 0 }; long long at[128]; int bad = 0;
    for (int i = 0; i < g_nrec; ++i) {
        rec *e = &g_rec[i];
        if (e->on) { if (s[e->key]) bad++; s[e->key] = 1; at[e->key] = e->t; }
        else { if (!s[e->key] || at[e->key] == e->t) bad++; s[e->key] = 0; }
    }
    for (int k = 0; k < 128; ++k) if (s[k]) bad++;
    CHECK(bad == 0, "%s: у каждой note-on свой note-off (ошибок %d)", what, bad);
}
static int ons_in(double tempo, double a, double b)
{
    int c = 0;
    for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].t >= b2s(tempo, a) && g_rec[i].t < b2s(tempo, b)) c++;
    return c;
}

/* поток состояния в памяти */
static uint8_t mem[65536]; static size_t mlen, mpos;
static int64_t wr(const clap_ostream_t *s, const void *b, uint64_t n)
{ (void)s; if (n > sizeof mem - mlen) n = sizeof mem - mlen; memcpy(mem + mlen, b, n); mlen += n; return (int64_t)n; }
static int64_t rd(const clap_istream_t *s, void *b, uint64_t n)
{ (void)s; if (n > mlen - mpos) n = mlen - mpos; memcpy(b, mem + mpos, n); mpos += n; return (int64_t)n; }

static const int CH5[] = { 48, 52, 55, 60, 64 };
static int chord(sev *e, int n, double on, double off, double vel)
{
    for (int i = 0; i < 5; ++i) e[n++] = (sev){ on, 0, CH5[i], vel };
    for (int i = 0; i < 5; ++i) e[n++] = (sev){ off, 1, CH5[i], 0 };
    return n;
}

int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: clap_host <STRUM.clap> [-v]\n"); return 2; }
    g_verbose = argc > 2 && !strcmp(argv[2], "-v");
    HMODULE m = LoadLibraryA(argv[1]);
    if (!m) { printf("load failed\n"); return 1; }
    const clap_plugin_entry_t *e = (const void *)GetProcAddress(m, "clap_entry");
    e->init(argv[1]);
    g_f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    g_d = g_f->get_plugin_descriptor(g_f, 0);
    if (argc > 3 && !strcmp(argv[2], "--script")) {
        FILE *fp = fopen(argv[3], "r");
        if (!fp) { printf("нет файла %s\n", argv[3]); return 2; }
        static sev se[65536]; int ns = 0; double tempo = 120, endb = 0, a, b, c; char w[16], line[512], spath[512] = "";
        while (fgets(line, sizeof line, fp) && ns < 65536) {
            if (!strncmp(line, "state ", 6)) {          /* этап 20: состояние (банк) из файла — до игры */
                snprintf(spath, sizeof spath, "%s", line + 6);
                spath[strcspn(spath, "\r\n")] = 0;
            }
            else if (sscanf(line, "tempo %lf", &a) == 1) tempo = a;
            else if (sscanf(line, "end %lf", &a) == 1) endb = a;
            else if (sscanf(line, "%15s %lf %lf %lf", w, &a, &b, &c) >= 3) {
                int kind = !strcmp(w, "on") ? 0 : !strcmp(w, "off") ? 1 : !strcmp(w, "stop") ? 4 : !strcmp(w, "jump") ? 7 :
                           !strcmp(w, "play") ? 8 : 2;
                if (kind >= 4) c = b;                    /* stop доля 0, jump/play доля позиция */
                se[ns++] = (sev){ a, kind, (int)b, kind == 0 ? c / 127.0 : c };
            }
        }
        fclose(fp);
        uint32_t bsz = argc > 4 ? (uint32_t)atoi(argv[4]) : 256;
        const clap_plugin_t *q = make();
        if (spath[0]) {
            FILE *sf = fopen(spath, "rb");
            const clap_plugin_state_t *qs = q->get_extension(q, CLAP_EXT_STATE);
            if (!sf || !qs) { printf("нет состояния %s\n", spath); return 2; }
            mlen = fread(mem, 1, sizeof mem, sf); mpos = 0;
            fclose(sf);
            clap_istream_t is = { NULL, rd };
            if (!qs->load(q, &is)) { printf("состояние не принято: %s\n", spath); return 2; }
        }
        run(q, tempo, se, ns, endb, bsz);
        kill(q);
        for (int i = 0; i < g_nrec; ++i)
            printf("%s %d %d %lld\n", g_rec[i].on ? "ON" : "OFF", g_rec[i].key, (int)floor(g_rec[i].vel * 127 + 0.5), g_rec[i].t);
        e->deinit();
        return g_fail ? 1 : 0;
    }
    printf("plugin: %s (%s) %s\n", g_d->name, g_d->id, g_d->version);

    /* параметры */
    const clap_plugin_t *p = make();
    const clap_plugin_params_t *pa = p->get_extension(p, CLAP_EXT_PARAMS);
    const clap_plugin_state_t *st = p->get_extension(p, CLAP_EXT_STATE);
    const clap_plugin_note_ports_t *np = p->get_extension(p, CLAP_EXT_NOTE_PORTS);
    CHECK(pa && st && np, "нет params/state/note-ports");
    /* этап 3: id 2-9 ушли, 13 — Chord Change; этап 4: 14 — Slot; этап 5: 15-18 — Swing, Hum T, Hum V, Follow;
     * этап 6: 19 — Start; этап 7: 20-25 — генератор аккордов */
    static const clap_id ids[] = { 1, 10, 11, 12, 13, 14, 15, 26, 17, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28, 29, 30 };   /* 26 — Hum T, этап 14; 27 — Thru, этап 15; 28 — 12 Strings, этап 19; 29 — Legato, этап 23; 30 — Low String, этап 27 */
    enum { NP = 21 };
    CHECK(pa->count(p) == NP, "параметров %u, ждали %d", pa->count(p), NP);
    for (uint32_t i = 0; i < pa->count(p) && i < NP; ++i) {
        clap_param_info_t inf; pa->get_info(p, i, &inf);
        CHECK(inf.id == ids[i] && (inf.flags & CLAP_PARAM_IS_AUTOMATABLE), "параметр %u: id %u, флаги %x", i, inf.id, inf.flags);
        double v; pa->get_value(p, inf.id, &v);
        CHECK(v == inf.default_value, "%s: значение %g, дефолт %g", inf.name, v, inf.default_value);
        if (g_verbose) printf("  %2u %-15s %g..%g def %g flags %x\n", inf.id, inf.name, inf.min_value, inf.max_value, inf.default_value, inf.flags);
    }
    clap_note_port_info_t ni; np->get(p, 0, true, &ni);
    CHECK(ni.supported_dialects == (CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI), "CLAP-сборка: на входе CLAP и MIDI");
    char txt[64]; pa->value_to_text(p, 1, 2, txt, sizeof txt);
    CHECK(!strcmp(txt, "1/4"), "текст Division по умолчанию: %s", txt);
    pa->value_to_text(p, 13, 0, txt, sizeof txt);
    CHECK(!strcmp(txt, "Restart"), "текст Chord Change по умолчанию: %s", txt);
    { double dummy; CHECK(!pa->get_value(p, 2, &dummy), "id 2 этапа 1 ещё отвечает"); }
    { clap_param_info_t inf; pa->get_info(p, 5, &inf);
      CHECK(inf.min_value == 0 && inf.max_value == 7 && (inf.flags & CLAP_PARAM_IS_ENUM), "Slot: список 0..7, флаги %x", inf.flags);
      pa->value_to_text(p, 14, 7, txt, sizeof txt); CHECK(!strcmp(txt, "8"), "текст Slot 7: %s", txt); }
    { static const double mx[4] = { 100, 20, 40, 100 };
      for (int i = 0; i < 4; ++i) {
          clap_param_info_t inf; pa->get_info(p, 6 + i, &inf);
          CHECK(inf.min_value == 0 && inf.max_value == mx[i] && !(inf.flags & CLAP_PARAM_IS_STEPPED),
                "%s: %g..%g, флаги %x", inf.name, inf.min_value, inf.max_value, inf.flags);
      }
      pa->value_to_text(p, 15, 50, txt, sizeof txt); CHECK(!strcmp(txt, "50 %"), "текст Swing 50: %s", txt);
      pa->value_to_text(p, 26, 12, txt, sizeof txt); CHECK(!strcmp(txt, "12.0 %"), "текст Hum T 12: %s", txt);
      double dummy; CHECK(!pa->get_value(p, 16, &dummy), "id 16 (Hum T в мс) ещё отвечает"); }
    { static const double mx[6] = { 2, 10, 11, 1, 3, 1 };   /* Voice: 2 PWR, 3 PWR2 (этап 27) */
      for (int i = 0; i < 6; ++i) {
          clap_param_info_t inf; pa->get_info(p, 11 + i, &inf);   /* после Start (индекс 10) */
          CHECK(inf.min_value == 0 && inf.max_value == mx[i] && (inf.flags & CLAP_PARAM_IS_ENUM) && (inf.flags & CLAP_PARAM_IS_STEPPED),
                "%s: %g..%g, флаги %x", inf.name, inf.min_value, inf.max_value, inf.flags);
      }
      double v;
      pa->value_to_text(p, 21, 4, txt, sizeof txt); CHECK(!strcmp(txt, "MIN7"), "текст Chord Type 4: %s", txt);
      pa->value_to_text(p, 25, 1, txt, sizeof txt); CHECK(!strcmp(txt, "VOICED"), "текст Voice Input 1: %s", txt);
      pa->value_to_text(p, 24, 2, txt, sizeof txt); CHECK(!strcmp(txt, "PWR"), "текст Voice 2: %s", txt);
      pa->value_to_text(p, 24, 3, txt, sizeof txt); CHECK(!strcmp(txt, "PWR2"), "текст Voice 3: %s", txt);
      { clap_param_info_t li; pa->get_info(p, 20, &li);   /* этап 27: Low String — список E, D */
        CHECK(li.id == 30 && li.max_value == 1 && (li.flags & CLAP_PARAM_IS_ENUM), "Low String: id %u", li.id); }
      pa->value_to_text(p, 30, 1, txt, sizeof txt); CHECK(!strcmp(txt, "D"), "текст Low String 1: %s", txt);
      CHECK(pa->text_to_value(p, 22, "F#", &v) && v == 6, "Key из текста F#"); }
    { clap_param_info_t inf; pa->get_info(p, 17, &inf);   /* этап 15: Thru — вкл/выкл, не bypass хоста */
      CHECK(inf.id == 27 && inf.min_value == 0 && inf.max_value == 1 && inf.default_value == 0 && (inf.flags & CLAP_PARAM_IS_STEPPED)
            && !(inf.flags & CLAP_PARAM_IS_BYPASS) && !strcmp(inf.name, "Thru"), "Thru: id %u, флаги %x", inf.id, inf.flags);
      pa->value_to_text(p, 27, 1, txt, sizeof txt); CHECK(!strcmp(txt, "On"), "текст Thru 1: %s", txt); }
    { clap_param_info_t inf; pa->get_info(p, 18, &inf);   /* этап 19: 12 Strings — вкл/выкл, автоматизируется */
      CHECK(inf.id == 28 && inf.min_value == 0 && inf.max_value == 1 && inf.default_value == 0 && (inf.flags & CLAP_PARAM_IS_STEPPED)
            && (inf.flags & CLAP_PARAM_IS_AUTOMATABLE) && !strcmp(inf.name, "12 Strings"), "12 Strings: id %u, флаги %x", inf.id, inf.flags); }
    { clap_param_info_t inf; pa->get_info(p, 19, &inf);   /* этап 23: Legato — вкл/выкл, автоматизируется */
      CHECK(inf.id == 29 && inf.min_value == 0 && inf.max_value == 1 && inf.default_value == 0 && (inf.flags & CLAP_PARAM_IS_STEPPED)
            && (inf.flags & CLAP_PARAM_IS_AUTOMATABLE) && !strcmp(inf.name, "Legato"), "Legato: id %u, флаги %x", inf.id, inf.flags); }

    /* этап 23: Legato через настоящий .clap (1/4, 120 BPM, GATE 4, заводской DU): каждая нота гаснет в сэмпл
     * следующего note-on; последняя — в старте шага после отпускания (2.5) */
    printf("Legato: нота до следующей ноты\n");
    { sev el[16]; int n = 0;
      el[n++] = (sev){ 0, 2, 12, 4 }; el[n++] = (sev){ 0, 2, 29, 1 };
      n = chord(el, n, 0, 2.2, 0.8);
      for (uint32_t bs = 64; bs <= 1024; bs *= 4) {
          const clap_plugin_t *q = make();
          run(q, 120, el, n, 4, bs);
          kill(q);
          check_pairs("Legato");
          int bad = 0, ons = 0;
          for (int i = 0; i < g_nrec; ++i) {
              if (!g_rec[i].on) continue;
              ons++;
              long long off = -1, next = -1;
              for (int j = i + 1; j < g_nrec; ++j) if (!g_rec[j].on && g_rec[j].key == g_rec[i].key) { off = g_rec[j].t; break; }
              for (int j = 0; j < g_nrec; ++j) if (g_rec[j].on && g_rec[j].t > g_rec[i].t && (next < 0 || g_rec[j].t < next)) next = g_rec[j].t;
              if (next < 0) next = b2s(120, 2.5);
              if (llabs(off - next) > (next == b2s(120, 2.5) ? 1 : 0)) bad++;
          }
          CHECK(ons == 25 && bad == 0, "Legato, блок %u: нот %d, гаснут не на следующей %d", bs, ons, bad);
      } }

    /* этап 15: Thru автоматизацией посреди аккорда (1/4, 120 BPM, Gate 4): вход на 1.1 доли — 5 нот как есть в этот
     * сэмпл, бой молчит; выход на 2.5 — сквозные гаснут, бой с 2.5 */
    printf("Thru: вход и выход посреди аккорда\n");
    { sev et[16]; int n = 0;                              /* события по времени */
      et[n++] = (sev){ 0, 2, 12, 4 };
      for (int i = 0; i < 5; ++i) et[n++] = (sev){ 0, 0, CH5[i], 0.8 };
      et[n++] = (sev){ 1.1, 2, 27, 1 }; et[n++] = (sev){ 2.5, 2, 27, 0 };
      for (int i = 0; i < 5; ++i) et[n++] = (sev){ 4, 1, CH5[i], 0 };
      const clap_plugin_t *q = make();
      run(q, 120, et, n, 8, 256);
      kill(q);
      long long a = b2s(120, 1.1), b = b2s(120, 2.5); int on_a = 0, off_a = 0, off_b = 0, on_mid = 0;
      for (int i = 0; i < g_nrec; ++i) {
          if (g_rec[i].t == a) { if (g_rec[i].on) on_a += (int)floor(g_rec[i].vel * 127 + 0.5) == 102; else off_a++; }
          if (g_rec[i].t == b && !g_rec[i].on) off_b++;
          if (g_rec[i].on && g_rec[i].t > a && g_rec[i].t < b) on_mid++;
      }
      CHECK(on_a == 5 && off_a == 5 && off_b == 5 && on_mid == 0 && ons_in(120, 2.5, 2.6) > 0,
            "Thru: в сэмпл входа on %d off %d, между %d, в сэмпл выхода off %d", on_a, off_a, on_mid, off_b);
      check_pairs("Thru"); }

    /* этап 7: Chord Mode TYPE, MIN, GTR / PIANO (этап 27: и PWR); одна клавиша A (57) на канале 3 — удары по нотам генератора на
     * канале 3; 1/4, 120 BPM, 4 удара */
    printf("генератор аккордов: A MIN от одной клавиши, канал 3\n");
    for (int v = 0; v < 3; ++v) {
        static const int G[3][5] = { { 45, 52, 57, 60, 64 }, { 57, 60, 64, 69 }, { 45, 52, 57 } };   /* макет v4, tools/test/mockup_chords.h; PWR — A5 */
        int ng = v == 2 ? 3 : v ? 4 : 5;
        sev eg[8]; int n = 0;
        eg[n++] = (sev){ 0, 2, 20, 1 }; eg[n++] = (sev){ 0, 2, 21, 1 }; eg[n++] = (sev){ 0, 2, 24, v };
        eg[n++] = (sev){ 0, 0, 57, 0.8 }; eg[n++] = (sev){ 2, 1, 57, 0 };
        const clap_plugin_t *q = make();
        g_in_ch = 3; run(q, 120, eg, n, 3, 256); g_in_ch = 0;
        kill(q);
        int bad = 0;
        for (int i = 0; i < g_nrec; ++i) {
            bool in = false;
            for (int k = 0; k < ng; ++k) in |= g_rec[i].key == G[v][k];
            bad += !in || g_rec[i].ch != 3;
        }
        CHECK(bad == 0 && ons_in(120, 0, 3) == 4 * ng, "%s: note-on %d (ждали %d), чужих нот или каналов %d",
              v == 2 ? "PWR" : v ? "PIANO" : "GTR", ons_in(120, 0, 3), 4 * ng, bad);
        check_pairs("генератор аккордов");
    }

    /* этап 5: Swing 100, Follow 100, Hum T 20 %, Hum V 30 событиями параметров; 6 нот разной силы, 1/8, 120 BPM —
     * блоки разных размеров дают тот же выход (humanize — от зерна ядра, не от блоков) */
    printf("swing, follow, humanize: блоки 1/64/256/4096\n");
    {
        static const int C6[] = { 40, 45, 50, 55, 59, 64 };
        static const double V[6] = { 1.0, 0.9, 0.8, 0.7, 0.6, 0.5 };
        for (int hum = 0; hum < 2; ++hum) {
            sev e6[32]; int n6 = 0;
            e6[n6++] = (sev){ 0, 2, 1, 3 }; e6[n6++] = (sev){ 0, 2, 15, 100 }; e6[n6++] = (sev){ 0, 2, 18, 100 };
            if (hum) { e6[n6++] = (sev){ 0, 2, 26, 20 }; e6[n6++] = (sev){ 0, 2, 17, 30 }; e6[n6++] = (sev){ 0, 2, 12, 0.5 }; }
            for (int i = 0; i < 6; ++i) e6[n6++] = (sev){ 0, 0, C6[i], V[i] };
            for (int i = 0; i < 6; ++i) e6[n6++] = (sev){ 2, 1, C6[i], 0 };
            static rec r6[65536]; int nr6 = 0;
            static const uint32_t sz[] = { 1, 64, 256, 4096 };
            for (int v = 0; v < 4; ++v) {
                const clap_plugin_t *q = make();
                run(q, 120, e6, n6, 4, sz[v]);
                kill(q);
                char what[48]; snprintf(what, sizeof what, "%s блок %u", hum ? "humanize" : "swing+follow", sz[v]);
                CHECK(ons_in(120, 0, 4) == 48, "%s: note-on %d, ждали 48", what, ons_in(120, 0, 4));
                if (!hum) {
                    /* удар вверх шага 1: на 0.25 + 0.25/3 доли (8000 сэмплов), первая струна — 64
                     * с силой 108 · 0.5 = 54; удар вниз шага 2 — ровно на сетке (0.5), первая струна 40 с силой 100 */
                    int up = -1, dn = -1;
                    for (int i = 0; i < g_nrec; ++i) {
                        if (g_rec[i].on && g_rec[i].key == 64 && llabs(g_rec[i].t - 8000) <= 1) up = i;
                        if (g_rec[i].on && g_rec[i].key == 40 && llabs(g_rec[i].t - 12000) <= 1) dn = i;
                    }
                    CHECK(up >= 0 && (int)floor(g_rec[up].vel * 127 + 0.5) == 54, "%s: удар вверх с оттяжкой не на 8000 / не 54", what);
                    CHECK(dn >= 0 && (int)floor(g_rec[dn].vel * 127 + 0.5) == 100, "%s: удар вниз не на сетке 12000 / не 100", what);
                }
                check_pairs(what);
                if (v == 0) { nr6 = g_nrec; memcpy(r6, g_rec, sizeof(rec) * g_nrec); continue; }
                bool same = nr6 == g_nrec; long long worst = 0;
                for (int i = 0; same && i < g_nrec; ++i) {
                    if (r6[i].on != g_rec[i].on || r6[i].key != g_rec[i].key || r6[i].vel != g_rec[i].vel) same = false;
                    if (llabs(r6[i].t - g_rec[i].t) > worst) worst = llabs(r6[i].t - g_rec[i].t);
                }
                CHECK(same && worst <= 1, "%s: против блока 1: порядок %s, худшее %lld", what, same ? "тот же" : "ДРУГОЙ", worst);
            }
        }
    }

    /* этап 6: Start — список из 5; 1/4 и BAR по сетке транспорта, блоки разных размеров. 120 BPM: доля 24000.
     * 1/4: аккорд на 0.875 (1/32 до доли) — удары 1.0, 1.5, 2.0; на 3.0625 (1/64 после доли) — сразу, потом 3.5.
     * BAR: аккорд на 5.0 (доля 2 такта 2) — ждёт такта 3 (8.0). */
    printf("Start 1/4 и BAR, блоки 1/64/256/4096\n");
    {
        clap_param_info_t inf; pa->get_info(p, 10, &inf);
        CHECK(inf.id == 19 && inf.min_value == 0 && inf.max_value == 4 && inf.default_value == 0 && (inf.flags & CLAP_PARAM_IS_ENUM),
              "Start: список 0..4, по умолчанию KEY, флаги %x", inf.flags);
        pa->value_to_text(p, 19, 3, txt, sizeof txt); CHECK(!strcmp(txt, "1/4"), "текст Start 3: %s", txt);
        sev es[48]; int ns = 0;
        es[ns++] = (sev){ 0, 2, 19, 3 };
        ns = chord(es, ns, 0.875, 2.2, 0.8);
        ns = chord(es, ns, 3.0625, 3.7, 0.8);
        es[ns++] = (sev){ 4.5, 2, 19, 4 };
        ns = chord(es, ns, 5.0, 8.7, 0.8);
        static const long long want[] = { 24000, 36000, 48000, 73500, 84000, 192000, 204000 };
        static rec rs[65536]; int nrs = 0;
        static const uint32_t sz[] = { 1, 64, 256, 4096 };
        for (int v = 0; v < 4; ++v) {
            const clap_plugin_t *q = make();
            run(q, 120, es, ns, 10, sz[v]);
            kill(q);
            char what[40]; snprintf(what, sizeof what, "Start блок %u", sz[v]);
            long long st[32]; int nst = 0, k = 0;      /* начало удара — каждая пятая note-on */
            for (int i = 0; i < g_nrec && nst < 32; ++i) if (g_rec[i].on && k++ % 5 == 0) st[nst++] = g_rec[i].t;
            CHECK(nst == 7, "%s: ударов %d, ждали 7", what, nst);
            for (int i = 0; i < nst && i < 7; ++i)
                CHECK(llabs(st[i] - want[i]) <= 1, "%s: удар %d в %lld, ждали %lld", what, i, st[i], want[i]);
            check_pairs(what);
            if (v == 0) { nrs = g_nrec; memcpy(rs, g_rec, sizeof(rec) * g_nrec); continue; }
            bool same = nrs == g_nrec; long long worst = 0;
            for (int i = 0; same && i < g_nrec; ++i) {
                if (rs[i].on != g_rec[i].on || rs[i].key != g_rec[i].key) same = false;
                if (llabs(rs[i].t - g_rec[i].t) > worst) worst = llabs(rs[i].t - g_rec[i].t);
            }
            CHECK(same && worst <= 1, "%s: против блока 1: порядок %s, худшее %lld", what, same ? "тот же" : "ДРУГОЙ", worst);
        }
    }

    /* этап 4: слот 3 DUXUDUXU (глушение), 6 нот, 1/4, 120 BPM — блоки разных размеров */
    printf("слот 3 с глушением, блоки 1/64/256/4096\n");
    {
        static const int C6[] = { 40, 45, 50, 55, 59, 64 };
        sev e6[32]; int n6 = 0;
        e6[n6++] = (sev){ 0, 2, 14, 2 };
        for (int i = 0; i < 6; ++i) e6[n6++] = (sev){ 0, 0, C6[i], 0.8 };
        for (int i = 0; i < 6; ++i) e6[n6++] = (sev){ 4, 1, C6[i], 0 };
        static rec r6[65536]; int nr6 = 0;
        static const uint32_t sz[] = { 1, 64, 256, 4096 };
        for (int v = 0; v < 4; ++v) {
            const clap_plugin_t *q = make();
            run(q, 120, e6, n6, 6, sz[v]);
            kill(q);
            char what[40]; snprintf(what, sizeof what, "слот 3 блок %u", sz[v]);
            CHECK(ons_in(120, 0, 6) == 48, "%s: note-on %d, ждали 48", what, ons_in(120, 0, 6));
            /* глушение на 1.0: 6 струн через 1.5 мс (72 сэмпла), сила 70, длина 35 мс (1680 сэмплов) */
            int mutes = 0;
            for (int i = 0; i < g_nrec; ++i)
                if (g_rec[i].on && g_rec[i].t >= 24000 && g_rec[i].t < 24000 + 6 * 72 && (int)floor(g_rec[i].vel * 127 + 0.5) == 70) {
                    mutes++;
                    for (int j = i + 1; j < g_nrec; ++j)
                        if (!g_rec[j].on && g_rec[j].key == g_rec[i].key) {
                            CHECK(llabs(g_rec[j].t - g_rec[i].t - 1680) <= 1, "%s: глушение %d длиной %lld", what, g_rec[i].key, g_rec[j].t - g_rec[i].t);
                            break;
                        }
                }
            CHECK(mutes == 6, "%s: струн глушения на доле 2: %d", what, mutes);
            check_pairs(what);
            if (v == 0) { nr6 = g_nrec; memcpy(r6, g_rec, sizeof(rec) * g_nrec); continue; }
            bool same = nr6 == g_nrec; long long worst = 0;
            for (int i = 0; same && i < g_nrec; ++i) {
                if (r6[i].on != g_rec[i].on || r6[i].key != g_rec[i].key) same = false;
                if (llabs(r6[i].t - g_rec[i].t) > worst) worst = llabs(r6[i].t - g_rec[i].t);
            }
            CHECK(same && worst <= 1, "%s: против блока 1: порядок %s, худшее %lld", what, same ? "тот же" : "ДРУГОЙ", worst);
        }
    }

    /* тест 1: 5 нот на такт, 1/2, 70 BPM — блоки разных размеров */
    printf("тест 1 спецификации, блоки 1/64/256/4096\n");
    sev ev[64]; int n = 0;
    ev[n++] = (sev){ 0, 2, 1, 1 };                       /* Division = 1/2 событием параметра */
    n = chord(ev, n, 0, 4, 0.8);
    static rec ref[65536]; int nref = 0;
    static const uint32_t sizes[] = { 1, 64, 256, 4096 };
    for (int v = 0; v < 4; ++v) {
        const clap_plugin_t *q = make();
        run(q, 70, ev, n, 12, sizes[v]);
        kill(q);
        char what[32]; snprintf(what, sizeof what, "тест 1 блок %u", sizes[v]);
        for (int k = 0; k < 4; ++k) CHECK(ons_in(70, k, k + 1) == 5, "%s: на доле %d note-on %d, ждали 5", what, k, ons_in(70, k, k + 1));
        CHECK(ons_in(70, 4, 12) == 0, "%s: повтор на 4-й доле", what);
        long long d0 = 0; for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].key == 48) { d0 = g_rec[i].t; break; }
        CHECK(d0 == 0, "%s: первый удар не на сэмпле 0: %lld", what, d0);
        check_pairs(what);
        if (v == 0) { nref = g_nrec; memcpy(ref, g_rec, sizeof(rec) * g_nrec); continue; }
        bool same = nref == g_nrec; long long worst = 0;
        for (int i = 0; same && i < g_nrec; ++i) {
            if (ref[i].on != g_rec[i].on || ref[i].key != g_rec[i].key) same = false;
            if (llabs(ref[i].t - g_rec[i].t) > worst) worst = llabs(ref[i].t - g_rec[i].t);
        }
        CHECK(same && worst <= 1, "%s: против блока 1: порядок %s, худшее %lld сэмпла", what, same ? "тот же" : "ДРУГОЙ", worst);
    }

    /* тест 3: аккорд отпущен посреди удара вниз — между 3-й и 4-й струной (заводской удар 19 % окна, SHAPE 20: на 70 BPM
     * и 1/2 они на 0.081 и 0.130 доли), Release Stops вкл и выкл */
    for (int rs = 1; rs >= 0; --rs) {
        printf("тест 3 спецификации, Release Stops %s\n", rs ? "вкл" : "выкл");
        n = 0;
        ev[n++] = (sev){ 0, 2, 1, 1 }; ev[n++] = (sev){ 0, 2, 10, rs };
        n = chord(ev, n, 0, 0.105, 0.8);
        const clap_plugin_t *q = make();
        run(q, 70, ev, n, 8, 256);
        kill(q);
        CHECK(ons_in(70, 0, 8) == (rs ? 3 : 5), "тест 3: note-on %d, ждали %d", ons_in(70, 0, 8), rs ? 3 : 5);
        CHECK(ons_in(70, 0.9, 8) == 0, "тест 3: удар вверх прозвучал");
        check_pairs("тест 3");
    }

    /* деактивация посреди удара (Gate 4: всё ещё звучит) */
    printf("деактивация посреди удара\n");
    n = 0;
    ev[n++] = (sev){ 0, 2, 1, 1 }; ev[n++] = (sev){ 0, 2, 12, 4 };
    n = chord(ev, n, 0, 4, 0.8);
    ev[n++] = (sev){ 0.2, 3, 0, 0 };
    /* события должны идти по времени: деактивация — между нажатием и отпусканием */
    sev ev2[64]; int n2 = 0;
    for (int i = 0; i < n; ++i) if (ev[i].beat <= 0.2 && ev[i].kind != 3) ev2[n2++] = ev[i];
    ev2[n2++] = (sev){ 0.2, 3, 0, 0 };
    for (int i = 0; i < n; ++i) if (ev[i].beat > 0.2) ev2[n2++] = ev[i];
    {
        const clap_plugin_t *q = make();
        run(q, 70, ev2, n2, 8, 256);
        kill(q);
        long long bt = b2s(70, 0.2) / 256 * 256;
        int offs = 0, later_on = 0;
        for (int i = 0; i < g_nrec; ++i) {
            if (g_rec[i].t == bt && !g_rec[i].on) offs++;
            if (g_rec[i].t >= bt && g_rec[i].on) later_on++;
        }
        CHECK(offs == 5 && later_on == 0, "деактивация: note-off на сэмпле 0 после неё %d (ждали 5), note-on после %d", offs, later_on);
        check_pairs("деактивация");
    }

    /* стоп транспорта посреди удара: note-off всему звучащему на сэмпле 0, дальше тихо */
    printf("стоп транспорта посреди удара\n");
    n = 0;
    ev[n++] = (sev){ 0, 2, 1, 1 }; ev[n++] = (sev){ 0, 2, 12, 4 };
    for (int i = 0; i < 5; ++i) ev[n++] = (sev){ 0, 0, CH5[i], 0.8 };
    ev[n++] = (sev){ 0.2, 4, 0, 0 };
    for (int i = 0; i < 5; ++i) ev[n++] = (sev){ 4, 1, CH5[i], 0 };
    {
        const clap_plugin_t *q = make();
        run(q, 70, ev, n, 8, 256);
        kill(q);
        long long bt = b2s(70, 0.2) / 256 * 256;
        int offs = 0, later_on = 0;
        for (int i = 0; i < g_nrec; ++i) {
            if (g_rec[i].t == bt && !g_rec[i].on) offs++;
            if (g_rec[i].t >= bt && g_rec[i].on) later_on++;
        }
        CHECK(offs == 5 && later_on == 0, "стоп: note-off на сэмпле 0 блока стопа %d (ждали 5), note-on после %d", offs, later_on);
        check_pairs("стоп транспорта");
    }

    /* без транспорта (transport == NULL): темп по умолчанию 120, удары по сетке 1/4 */
    printf("без транспорта\n");
    n = 0;
    ev[n++] = (sev){ 0, 5, 0, 0 };
    n = chord(ev, n, 0, 2, 0.8);
    {
        const clap_plugin_t *q = make();
        run(q, 120, ev, n, 4, 256);
        kill(q);
        for (int k = 0; k < 4; ++k) {
            int found = 0;
            for (int i = 0; i < g_nrec; ++i)
                if (g_rec[i].on && llabs(g_rec[i].t - k * 12000LL) <= 1) found++;
            CHECK(found == 1, "без транспорта: удар %d не на сэмпле %d (нашлось %d)", k, k * 12000, found);
        }
        CHECK(ons_in(120, 0, 4) == 20, "без транспорта: note-on %d, ждали 20", ons_in(120, 0, 4));
        check_pairs("без транспорта");
    }

    /* note-on с velocity 0 в CLAP-диалекте — нажатие */
    printf("note-on с velocity 0\n");
    n = chord(ev, 0, 0, 1, 0.0);
    {
        const clap_plugin_t *q = make();
        run(q, 120, ev, n, 4, 256);
        kill(q);
        CHECK(ons_in(120, 0, 1) == 10, "velocity 0: note-on %d, ждали 10 (вниз и вверх)", ons_in(120, 0, 1));
        check_pairs("velocity 0");
    }

    /* этап 12: CC и колесо насквозь — с тем же временем, что на входе, и раньше нот в одном сэмпле; окно аккорда
     * (10 мс) задерживает ноты, но не CC. Блоки 256 и 333: рампа CC1 переходит границы блоков. */
    printf("CC и pitch bend насквозь\n");
    for (int w = 0; w < 2; ++w) for (int bi = 0; bi < 2; ++bi) {
        static const uint32_t bss[2] = { 256, 333 };
        sev me[64]; int mn = 0;
        if (w) me[mn++] = (sev){ 0, 2, 11, 10 };                 /* Chord Window 10 мс */
        me[mn++] = (sev){ 0, 6, 0xB0 | (64 << 8), 127 };        /* педаль в сэмпле первой ноты */
        mn = chord(me, mn, 0, 2, 0.8);
        for (int k = 0; k < 8; ++k) me[mn++] = (sev){ 0.1 + 0.1 * k, 6, 0xB0 | (1 << 8), 16 * k + 15 };   /* CC1 */
        me[mn++] = (sev){ 1.0, 6, 0xE3 | (0 << 8), 96 };        /* колесо вверх, канал 4, в сэмпле удара */
        me[mn++] = (sev){ 1.37, 6, 0xE3 | (127 << 8), 127 };
        me[mn++] = (sev){ 1.5, 6, 0xD0 | (90 << 8), 0 };        /* channel aftertouch */
        me[mn++] = (sev){ 1.9, 6, 0xB0 | (64 << 8), 0 };
        /* сортировка по доле (chord кладёт ноты пачкой) */
        for (int i = 1; i < mn; ++i) for (int j = i; j > 0 && me[j].beat < me[j - 1].beat; --j) { sev t = me[j]; me[j] = me[j - 1]; me[j - 1] = t; }
        const clap_plugin_t *q = make();
        run(q, 120, me, mn, 4, bss[bi]);
        kill(q);
        char what[64]; snprintf(what, sizeof what, "CC насквозь (окно %d мс, блок %u)", w ? 10 : 0, bss[bi]);
        int want = 0, okt = 0;
        for (int i = 0; i < mn; ++i) if (me[i].kind == 6) {
            want++;
            long long t = b2s(120, me[i].beat);
            for (int j = 0; j < g_nmrec; ++j)
                if (g_mrec[j].t == t && g_mrec[j].d[0] == (me[i].key & 0xFF) && g_mrec[j].d[1] == (me[i].key >> 8) &&
                    g_mrec[j].d[2] == (uint8_t)me[i].v) { okt++; break; }
        }
        CHECK(g_nmrec == want && okt == want, "%s: MIDI на выходе %d, на своих сэмплах %d, ждали %d", what, g_nmrec, okt, want);
        /* в одном сэмпле CC раньше нот: педаль на сэмпле 0 первой ноты */
        int bad = 0;
        for (int j = 0; j < g_nmrec; ++j)
            for (int i = 0; i < g_nrec; ++i)
                if (g_rec[i].t == g_mrec[j].t && g_rec_seq[i] < g_mrec[j].seq) bad++;
        int same = 0;
        for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on && g_rec[i].t == 0) same++;
        CHECK(bad == 0 && (w || same >= 1), "%s: нот раньше CC в том же сэмпле %d, нот на сэмплах CC %d", what, bad, same);
        if (w) { long long first = -1; for (int i = 0; i < g_nrec; ++i) if (g_rec[i].on) { first = g_rec[i].t; break; }
                 CHECK(first >= 470 && first <= 490, "%s: первая нота в %lld, ждали ~480 (окно 10 мс)", what, first); }
        check_pairs(what);
    }

    /* круг сохранения: крайние значения через flush, save, новый экземпляр, load */
    printf("сохранение и загрузка\n");
    in_n = 0;
    push_param(0, 1, 6); push_param(0, 11, 50); push_param(0, 10, 0); push_param(0, 12, 0.05); push_param(0, 13, 1);
    push_param(0, 14, 5);                                  /* Slot 6 */
    push_param(0, 15, 100); push_param(0, 16, 30); push_param(0, 17, 40); push_param(0, 18, 55);
    push_param(0, 20, 2); push_param(0, 21, 10); push_param(0, 22, 11); push_param(0, 23, 1); push_param(0, 24, 1);
    push_param(0, 25, 1);
    push_param(0, 2, -100);                                /* id этапа 1: пропускается */
    pa->flush(p, &in_ev, &out_ev);
    clap_ostream_t os = { NULL, wr };
    CHECK(st->save(p, &os) && mlen > 0, "save");
    const clap_plugin_t *q = make();
    clap_istream_t is = { NULL, rd };
    g_rescans = 0; mpos = 0;
    CHECK(st->load(q, &is), "load");
    CHECK(g_rescans == 1, "после load нет rescan");
    const clap_plugin_params_t *qa = q->get_extension(q, CLAP_EXT_PARAMS);
    for (int i = 0; i < NP; ++i) {
        double a, b; pa->get_value(p, ids[i], &a); qa->get_value(q, ids[i], &b);
        CHECK(a == b, "id %u: сохранено %g, прочитано %g", ids[i], a, b);
    }
    { double cc; qa->get_value(q, 13, &cc); CHECK(cc == 1, "Chord Change после загрузки: %g", cc); }
    { double f; qa->get_value(q, 18, &f); CHECK(f == 55, "Follow после загрузки: %g", f); }
    { double sl; qa->get_value(q, 14, &sl); qa->value_to_text(q, 14, sl, txt, sizeof txt);
      CHECK(!strcmp(txt, "6"), "Slot после загрузки: %s", txt); }
    /* круг состояния с банком: то, что прочитано, сохраняется байт в байт тем же */
    {
        static uint8_t first[65536]; size_t flen = mlen; memcpy(first, mem, mlen);
        CHECK(flen > 8000, "в состоянии нет банка: %zu байт", flen);
        mlen = 0; CHECK(st->save(q, &os), "save после load");
        CHECK(mlen == flen && !memcmp(first, mem, flen), "круг состояния с банком: %zu против %zu байт", mlen, flen);
        mlen = flen; memcpy(mem, first, flen);
    }
    double dv; qa->get_value(q, 1, &dv); qa->value_to_text(q, 1, dv, txt, sizeof txt);
    CHECK(!strcmp(txt, "1/8T"), "Division после загрузки: %s", txt);
    /* состояние этапа 1: 12 пар id 1-12; id 2-9 пропускаются, Chord Change — дефолт */
    {
        static const double old[12] = { 5, -100, 50, 127, 0, 64, 1, 30, -30, 0, 20, 3 };
        mlen = 0; memcpy(mem, "STRM", 4);
        uint32_t h1[4] = { 1, 1, 4 + 12 * 12, 12 }; memcpy(mem + 4, h1, 16);
        for (int i = 0; i < 12; ++i) { uint32_t id = (uint32_t)(i + 1); memcpy(mem + 20 + i * 12, &id, 4); memcpy(mem + 24 + i * 12, &old[i], 8); }
        mlen = 20 + 12 * 12; mpos = 0;
        CHECK(st->load(q, &is), "состояние этапа 1 читается");
        static const double want[NP] = { 5, 0, 20, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        for (int i = 0; i < NP; ++i) {
            double v; qa->get_value(q, ids[i], &v);
            CHECK(v == want[i], "этап 1: id %u = %g, ждали %g", ids[i], v, want[i]);
        }
    }
    clap_istream_t empty = { NULL, rd }; mpos = mlen;
    CHECK(st->load(q, &empty), "пустое состояние принимается");
    kill(q); kill(p);

    e->deinit();
    printf("\nclap_host: %d проверок, %s\n", g_checks, g_fail ? "ЕСТЬ ОШИБКИ" : "всё прошло");
    return g_fail ? 1 : 0;
}
