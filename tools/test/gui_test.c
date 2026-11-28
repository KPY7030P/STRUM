/* gui_test: окно STRUM без хоста (docs/design/gui-tech.md, 8.1).
 *   gui_test.exe [STRUM_test.clap] [папка для кадров] [рабочий STRUM.clap]
 * Грузит тестовую сборку STRUM_test.clap (рабочая + крючки STRUM_TEST_HOOKS, этап 18); п. 17 и 20 берут рабочие
 * STRUM.vst3 / STRUM.clap (по умолчанию из build/out). Грузит плагин, открывает окно в своём невидимом окне-родителе, жмёт мышью сообщениями Windows,
 * кадр берёт через WM_PRINTCLIENT и пишет BMP. Банк и вид читает из state.save (тот же формат, src/state.c).
 * Выход 0 — всё прошло. */
#include <clap/clap.h>
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/state.h"
#include "../../src/strum.h"

static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("  FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define W 480
#define H 240

/* ---------- хост ---------- */
static int g_flush_req, g_dirty, g_resize_req;
static void hp_rescan(const clap_host_t *h, clap_param_rescan_flags f) { (void)h; (void)f; }
static void hp_clear(const clap_host_t *h, clap_id id, clap_param_clear_flags f) { (void)h; (void)id; (void)f; }
static void hp_flush(const clap_host_t *h) { (void)h; g_flush_req++; }
static const clap_host_params_t host_params = { hp_rescan, hp_clear, hp_flush };
static void hs_dirty(const clap_host_t *h) { (void)h; g_dirty++; }
static const clap_host_state_t host_state = { hs_dirty };
static void hg_hints(const clap_host_t *h) { (void)h; }
static bool hg_resize(const clap_host_t *h, uint32_t w, uint32_t hh) { (void)h; (void)w; (void)hh; g_resize_req++; return true; }
static bool hg_bool(const clap_host_t *h) { (void)h; return false; }
static void hg_closed(const clap_host_t *h, bool d) { (void)h; (void)d; }
static const clap_host_gui_t host_gui = { hg_hints, hg_resize, hg_bool, hg_bool, hg_closed };
static const void *h_ext(const clap_host_t *h, const char *id)
{
    (void)h;
    if (!strcmp(id, CLAP_EXT_PARAMS)) return &host_params;
    if (!strcmp(id, CLAP_EXT_STATE)) return &host_state;
    if (!strcmp(id, CLAP_EXT_GUI)) return &host_gui;
    return NULL;
}
static void h_nop(const clap_host_t *h) { (void)h; }
static const clap_host_t host = { CLAP_VERSION_INIT, NULL, "strum-gui-test", "", "", "0", h_ext, h_nop, h_nop, h_nop };

/* ---------- события ---------- */
typedef union { clap_event_header_t h; clap_event_note_t n; clap_event_param_value_t p; } any_ev;
static any_ev in_buf[64]; static uint32_t in_n;
static uint32_t in_size(const clap_input_events_t *l) { (void)l; return in_n; }
static const clap_event_header_t *in_get(const clap_input_events_t *l, uint32_t i) { (void)l; return &in_buf[i].h; }
static const clap_input_events_t in_ev = { NULL, in_size, in_get };

typedef struct { int type; clap_id id; double v; int key; uint32_t time; } outrec;
static outrec g_out[8192]; static volatile LONG g_nout;
static bool out_push(const clap_output_events_t *l, const clap_event_header_t *e)
{
    (void)l;
    LONG i = g_nout;
    if (i >= 8192) return false;
    outrec r = { e->type, 0, 0, 0, e->time };
    if (e->type == CLAP_EVENT_PARAM_VALUE) { const clap_event_param_value_t *v = (const void *)e; r.id = v->param_id; r.v = v->value; }
    else if (e->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || e->type == CLAP_EVENT_PARAM_GESTURE_END) r.id = ((const clap_event_param_gesture_t *)e)->param_id;
    else if (e->type == CLAP_EVENT_NOTE_ON || e->type == CLAP_EVENT_NOTE_OFF) r.key = ((const clap_event_note_t *)e)->key;
    g_out[i] = r;
    g_nout = i + 1;
    return true;
}
static const clap_output_events_t out_ev = { NULL, out_push };

static float g_audio[2][4096];
static double g_tempo = 120;
static long long g_pos;           /* сэмплы от начала */

static void process(const clap_plugin_t *p, uint32_t frames)
{
    float *ch[2] = { g_audio[0], g_audio[1] };
    clap_audio_buffer_t ab = { ch, NULL, 2, 0, 0 };
    clap_event_transport_t tr;
    memset(&tr, 0, sizeof tr);
    tr.header.size = sizeof tr; tr.header.type = CLAP_EVENT_TRANSPORT; tr.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    /* без позиции транспорта: удары идут от нажатия по темпу (с этапа 21 при позиции они встают на сетку
     * транспорта, а нажатия теста стоят где придётся; сетку проверяют core_test и clap_host) */
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_IS_PLAYING;
    tr.tempo = g_tempo;
    clap_process_t pr;
    memset(&pr, 0, sizeof pr);
    pr.steady_time = g_pos; pr.frames_count = frames; pr.transport = &tr;
    pr.audio_outputs = &ab; pr.audio_outputs_count = 1;
    pr.in_events = &in_ev; pr.out_events = &out_ev;
    p->process(p, &pr);
    g_pos += frames;
    in_n = 0;
}

static void push_note(bool on, uint32_t t, int key)
{
    clap_event_note_t *n = &in_buf[in_n++].n;
    memset(n, 0, sizeof *n);
    n->header.size = sizeof *n; n->header.time = t; n->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    n->header.type = on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
    n->note_id = -1; n->key = (int16_t)key; n->velocity = 1.0;
}
static void push_param(clap_id id, double v)
{
    clap_event_param_value_t *e = &in_buf[in_n++].p;
    memset(e, 0, sizeof *e);
    e->header.size = sizeof *e; e->header.type = CLAP_EVENT_PARAM_VALUE; e->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    e->param_id = id; e->note_id = -1; e->port_index = -1; e->channel = -1; e->key = -1; e->value = v;
}

/* Жесты в g_out: число BEGIN, VALUE, END по id. */
typedef struct { int begin, value, end, other; double last; } gcount;
static gcount gestures(clap_id id)
{
    gcount c = { 0, 0, 0, 0, NAN };
    for (LONG i = 0; i < g_nout; ++i) {
        const outrec *r = &g_out[i];
        bool g = r->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || r->type == CLAP_EVENT_PARAM_GESTURE_END || r->type == CLAP_EVENT_PARAM_VALUE;
        if (!g) continue;
        if (r->id != id) { c.other++; continue; }
        if (r->type == CLAP_EVENT_PARAM_GESTURE_BEGIN) c.begin++;
        else if (r->type == CLAP_EVENT_PARAM_GESTURE_END) c.end++;
        else { c.value++; c.last = r->v; }
    }
    return c;
}
static int any_gestures(void)
{
    int n = 0;
    for (LONG i = 0; i < g_nout; ++i)
        if (g_out[i].type == CLAP_EVENT_PARAM_GESTURE_BEGIN || g_out[i].type == CLAP_EVENT_PARAM_GESTURE_END ||
            g_out[i].type == CLAP_EVENT_PARAM_VALUE) ++n;
    return n;
}

/* ---------- плагин и окно ---------- */
static const clap_plugin_factory_t *g_f;
static const clap_plugin_descriptor_t *g_d;

typedef struct { bool (*key)(const clap_plugin_t *pl, int ch, int code); } key_ext;
typedef struct { void (*set)(const clap_plugin_t *pl, double sample); } now_ext;
typedef struct {
    const clap_plugin_t *p;
    const clap_plugin_gui_t *gui;
    const clap_plugin_params_t *params;
    const clap_plugin_state_t *state;
    const key_ext *key;
    const now_ext *now;             /* «strum.test-now»: «сейчас» окна в сэмплах ядра */
    HWND parent, wnd;
    int s;
} inst;

static HWND make_parent(void)
{
    return CreateWindowExA(0, "STATIC", "gui_test", WS_POPUP, 0, 0, 1500, 800, NULL, NULL, GetModuleHandleA(NULL), NULL);
}

static void pump(void) { MSG m; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageA(&m); } }

static inst open_inst(bool activate)
{
    inst x;
    memset(&x, 0, sizeof x);
    x.p = g_f->create_plugin(g_f, &host, g_d->id);
    x.p->init(x.p);
    if (activate) { x.p->activate(x.p, 48000, 1, 4096); x.p->start_processing(x.p); }
    x.gui = x.p->get_extension(x.p, CLAP_EXT_GUI);
    x.params = x.p->get_extension(x.p, CLAP_EXT_PARAMS);
    x.state = x.p->get_extension(x.p, CLAP_EXT_STATE);
    x.key = x.p->get_extension(x.p, "strum.gui-key");
    x.now = x.p->get_extension(x.p, "strum.test-now");
    if (x.now) x.now->set(x.p, 0);      /* подсветка игры стоит в начале: кадры этапов 8-10 от часов не зависят */
    return x;
}

static bool open_window(inst *x, double scale)
{
    if (!x->gui->create(x->p, CLAP_WINDOW_API_WIN32, false)) return false;
    x->gui->set_scale(x->p, scale);
    uint32_t w, h;
    x->gui->get_size(x->p, &w, &h);
    x->s = (int)(w / W);
    x->parent = make_parent();
    clap_window_t win = { CLAP_WINDOW_API_WIN32, { .win32 = x->parent } };
    if (!x->gui->set_parent(x->p, &win)) return false;
    x->gui->show(x->p);
    x->wnd = FindWindowExA(x->parent, NULL, "STRUMWindow", NULL);
    pump();
    return x->wnd != NULL;
}

static void close_inst(inst *x)
{
    if (x->gui) x->gui->destroy(x->p);
    if (x->parent && IsWindow(x->parent)) DestroyWindow(x->parent);
    x->p->destroy(x->p);
    pump();
}

static LPARAM at(inst *x, int px, int py) { return MAKELPARAM(px * x->s + x->s / 2, py * x->s + x->s / 2); }
static void down(inst *x, int px, int py, WPARAM mods) { SendMessageA(x->wnd, WM_LBUTTONDOWN, MK_LBUTTON | mods, at(x, px, py)); }
static void move(inst *x, int px, int py, WPARAM mods) { SendMessageA(x->wnd, WM_MOUSEMOVE, mods, at(x, px, py)); }
static void up(inst *x, int px, int py) { SendMessageA(x->wnd, WM_LBUTTONUP, 0, at(x, px, py)); }
static void click(inst *x, int px, int py, WPARAM mods) { down(x, px, py, mods); up(x, px, py); }
static void dblclick(inst *x, int px, int py)
{
    click(x, px, py, 0);
    SendMessageA(x->wnd, WM_LBUTTONDBLCLK, MK_LBUTTON, at(x, px, py));
    up(x, px, py);
}
static void drag(inst *x, int px, int py, int dy)
{
    down(x, px, py, 0);
    for (int i = 1; i <= 4; ++i) move(x, px, py - dy * i / 4, MK_LBUTTON);
    up(x, px, py - dy);
}
static void wheel(inst *x, int px, int py, int clicks)
{
    POINT p = { px * x->s + x->s / 2, py * x->s + x->s / 2 };
    ClientToScreen(x->wnd, &p);
    SendMessageA(x->wnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)(clicks * WHEEL_DELTA)), MAKELPARAM(p.x, p.y));
}
static void rclick(inst *x, int px, int py) { SendMessageA(x->wnd, WM_RBUTTONDOWN, MK_RBUTTON, at(x, px, py)); }
static void keys(inst *x, const char *s) { for (; *s; ++s) x->key->key(x->p, *s, 0); }
static void key_code(inst *x, int code) { x->key->key(x->p, 0, code); }
static void timer(inst *x) { SendMessageA(x->wnd, WM_TIMER, 1, 0); }

/* Кадр через WM_PRINTCLIENT, в физических пикселях окна. */
static uint32_t *g_frame; static int g_fw, g_fh;
static void grab(inst *x)
{
    g_fw = W * x->s; g_fh = H * x->s;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = g_fw; bi.bmiHeader.biHeight = -g_fh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bm);
    SendMessageA(x->wnd, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT);
    GdiFlush();
    free(g_frame);
    g_frame = malloc((size_t)g_fw * g_fh * 4);
    for (int i = 0; i < g_fw * g_fh; ++i) g_frame[i] = ((uint32_t *)bits)[i] & 0xFFFFFFu;
    SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc);
}
static uint32_t pix(inst *x, int px, int py) { return g_frame[(py * x->s) * g_fw + px * x->s]; }

static const char *g_dir;
static void save_bmp(const char *name)
{
    if (!g_dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s\\%s.bmp", g_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("  не записать %s\n", path); return; }
    uint32_t row = (uint32_t)g_fw * 3, pad = (4 - row % 4) % 4, size = (row + pad) * g_fh;
    uint8_t hdr[54] = { 'B', 'M' };
    uint32_t v;
    v = 54 + size; memcpy(hdr + 2, &v, 4); v = 54; memcpy(hdr + 10, &v, 4); v = 40; memcpy(hdr + 14, &v, 4);
    int32_t iw = g_fw, ih = g_fh; memcpy(hdr + 18, &iw, 4); memcpy(hdr + 22, &ih, 4);
    hdr[26] = 1; hdr[28] = 24; memcpy(hdr + 34, &size, 4);
    fwrite(hdr, 1, 54, f);
    uint8_t *line = calloc(1, row + pad);
    for (int y = g_fh - 1; y >= 0; --y) {
        for (int i = 0; i < g_fw; ++i) { uint32_t c = g_frame[y * g_fw + i]; line[i * 3] = c & 255; line[i * 3 + 1] = c >> 8 & 255; line[i * 3 + 2] = c >> 16 & 255; }
        fwrite(line, 1, row + pad, f);
    }
    free(line);
    fclose(f);
    printf("  кадр %s\n", path);
}

/* Состояние плагина → банк, параметры, вид (через src/state.c). */
static uint8_t g_sbuf[65536]; static size_t g_slen;
static int64_t os_write(const clap_ostream_t *s, const void *b, uint64_t n)
{ (void)s; if (g_slen + n > sizeof g_sbuf) return -1; memcpy(g_sbuf + g_slen, b, n); g_slen += n; return (int64_t)n; }
static size_t g_rpos;
static int64_t is_read(const clap_istream_t *s, void *b, uint64_t n)
{ (void)s; uint64_t k = g_slen - g_rpos < n ? g_slen - g_rpos : n; memcpy(b, g_sbuf + g_rpos, k); g_rpos += k; return (int64_t)k; }
static strum_params g_pv; static strum_bank g_bank; static strum_view g_view;
static bool read_state(inst *x)
{
    g_slen = 0;
    clap_ostream_t os = { NULL, os_write };
    return x->state->save(x->p, &os) && strum_state_load_view(&g_pv, &g_bank, &g_view, g_sbuf, g_slen);
}
static bool load_state(inst *x) { g_rpos = 0; clap_istream_t is = { NULL, is_read }; return x->state->load(x->p, &is); }

static double value(inst *x, clap_id id) { double v = NAN; x->params->get_value(x->p, id, &v); return v; }
static void reset_out(void) { g_nout = 0; }

/* ---------- раскладка ячеек, как в gui.c (ui-concept, раздел 3) ---------- */
typedef struct { int x, y, w, h; } box;
static box cell_box(int i, int n)
{
    int w = (464 - 4 * (n - 1)) / n;
    if (w > 74) w = 74;
    return (box){ 8 + i * (w + 4), 174, w, 32 };
}
static int cx(box b) { return b.x + b.w / 2; }
static int cy(box b) { return b.y + b.h / 2; }
#define LX_T 52                                    /* лента: левый край (gui.c LX) */
static const int k_tab_x[3] = { 20, 70, 115 };    /* ярлыки CHORD, STROKE, FEEL */

/* Параметры вкладки по порядку окна, которые есть в таблице (как layout_cells). */
static const uint32_t k_chord[] = { 20, 21, 22, 23, 24, 30, 25, STRUM_P_CHORD_CHANGE };   /* 30 — LOW (этап 27) */
static const uint32_t k_feel[] = { STRUM_P_SWING, STRUM_P_HUM_T, STRUM_P_HUM_V, 19, STRUM_P_GATE, STRUM_P_CHORD_WINDOW, STRUM_P_FOLLOW };
static int tab_ids(int tab, uint32_t *out)
{
    const uint32_t *ids = tab == 0 ? k_chord : k_feel;
    int n = 0, nn = tab == 0 ? 8 : 7;
    for (int i = 0; i < nn; ++i) if (strum_param_index(ids[i]) >= 0) out[n++] = ids[i];
    return n;
}

/* ---------- тесты ---------- */

static void t_size(void)
{
    printf("1. размер и масштаб\n");
    static const double k[] = { 1, 1.25, 1.5, 2, 2.5 };
    static const int want[] = { 1, 1, 2, 2, 3 };
    for (int i = 0; i < 5; ++i) {
        inst x = open_inst(true);
        CHECK(open_window(&x, k[i]), "окно открылось при %g", k[i]);
        uint32_t w = 0, h = 0;
        x.gui->get_size(x.p, &w, &h);
        CHECK(w == (uint32_t)(W * want[i]) && h == (uint32_t)(H * want[i]), "set_scale %g → %ux%u", k[i], w, h);
        RECT r; GetClientRect(x.wnd, &r);
        CHECK(r.right == (LONG)w && r.bottom == (LONG)h, "окно %ldx%ld", r.right, r.bottom);
        close_inst(&x);
    }
    /* кадр 2x = кадр 1x, каждый пиксель квадратом 2×2 */
    inst a = open_inst(true), b = open_inst(true);
    open_window(&a, 1); open_window(&b, 2);
    grab(&a);
    uint32_t *f1 = malloc(W * H * 4); memcpy(f1, g_frame, W * H * 4);
    grab(&b);
    int bad = 0;
    for (int y = 0; y < H * 2; ++y) for (int i = 0; i < W * 2; ++i) if (g_frame[y * W * 2 + i] != f1[(y / 2) * W + i / 2]) ++bad;
    CHECK(bad == 0, "кадр 2x ≠ 1x: %d пикселей", bad);
    save_bmp("window-2x");
    free(f1);
    close_inst(&a); close_inst(&b);
}

static void t_frame(inst *x)
{
    printf("2. кадр по ui-concept\n");
    grab(x);
    CHECK(pix(x, 0, 23) == 0x2A2622, "черта шапки y 23: %06x", pix(x, 0, 23));
    CHECK(pix(x, 165, 4) == 0xECE4D8, "выбранный слот 1: %06x", pix(x, 165, 4));
    CHECK(pix(x, 183, 4) == 0x201D1A, "слот 2 не выбран: %06x", pix(x, 183, 4));
    CHECK(pix(x, 60, 157) == 0xECE4D8, "открыта STROKE: %06x", pix(x, 60, 157));
    CHECK(pix(x, 10, 158) == 0x201D1A, "CHORD закрыта: %06x", pix(x, 10, 158));
    CHECK(pix(x, 135, 4) == 0xECE4D8, "X (Release Stops вкл): %06x", pix(x, 135, 4));
    CHECK(pix(x, 450, 52) == 0x6B5F50, "струна 1 y 52: %06x", pix(x, 450, 52));
    save_bmp("window-stroke");
}

/* Этап 16: выбранный шаг — ячейка шапки залита HI своего типа, значок цветом фона; наведение — подложка 1B1916.
 * Слот 1 (DU, 2 шага): шаг 1 — колонка x 52…253, шаг 2 — 254…455; ячейка y 25…33 (этап 20: HDH 9), значки по центру колонки. */
static void t_header(inst *x)
{
    printf("18. шапка ленты: выбранный шаг залит\n");
    const uint32_t bg = 0x121110, selbg = 0x1B1916;
    grab(x);
    CHECK(pix(x, 53, 25) == 0xF0A040 && pix(x, 253, 33) == 0xF0A040 && pix(x, 150, 32) == 0xF0A040,
          "шаг 1 (вниз) залит янтарём: %06x %06x", pix(x, 53, 25), pix(x, 253, 33));
    CHECK(pix(x, 53, 24) != 0xF0A040 && pix(x, 53, 34) != 0xF0A040 && pix(x, 52, 30) != 0xF0A040,
          "зазор 1 px сверху, снизу, линия колонки: %06x %06x %06x", pix(x, 53, 24), pix(x, 53, 34), pix(x, 52, 30));
    CHECK(pix(x, 148, 27) == bg && pix(x, 156, 27) == bg && pix(x, 152, 31) == bg, "стрелка вниз цветом фона, по центру");
    CHECK(pix(x, 255, 26) == bg && pix(x, 354, 31) == 0x3A88A0, "шаг 2 не выбран: фона нет, стрелка MID: %06x %06x",
          pix(x, 255, 26), pix(x, 354, 31));
    save_bmp("window-head-down");
    move(x, 300, 32, 0);
    grab(x);
    CHECK(pix(x, 255, 26) == selbg && pix(x, 354, 31) == 0x50B8D8, "наведение: подложка и стрелка HI: %06x %06x",
          pix(x, 255, 26), pix(x, 354, 31));
    save_bmp("window-head-hover");
    click(x, 300, 32, 0);
    read_state(x);
    grab(x);
    CHECK(g_view.sel == 1 && pix(x, 255, 25) == 0x50B8D8 && pix(x, 455, 33) == 0x50B8D8 && pix(x, 354, 31) == bg &&
          pix(x, 350, 27) == 0x50B8D8, "шаг 2 (вверх) выбран: голубая заливка, стрелка цветом фона: %d %06x %06x", g_view.sel,
          pix(x, 255, 25), pix(x, 354, 31));
    CHECK(pix(x, 53, 25) == bg && pix(x, 152, 27) == 0xB07830, "шаг 1 снят: фона нет, стрелка MID: %06x %06x", pix(x, 53, 25),
          pix(x, 152, 27));
    move(x, 470, 230, 0);
    grab(x);
    save_bmp("window-head-up");
    click(x, 100, 32, 0);                           /* выбор обратно на шаг 1 */
    move(x, 470, 230, 0);
    read_state(x);
    CHECK(g_view.sel == 0, "шаг 1 снова выбран: %d", g_view.sel);
}

/* Ячейка параметра: протяжка или щелчок → ровно 1 BEGIN, ≥ 1 VALUE, 1 END на её id; get_value = последнее VALUE. */
static void t_param_cells(inst *x)
{
    printf("3. ячейки параметров\n");
    for (int tab = 0; tab < 3; tab += 2) {
        click(x, k_tab_x[tab], 160, 0);
        uint32_t ids[8]; int n = tab_ids(tab, ids);
        for (int i = 0; i < n; ++i) {
            int idx = strum_param_index(ids[i]);
            const strum_param_def *d = strum_param_def_at(idx);
            box b = cell_box(i, n);
            /* CHORD: TYPE живая при MODE TYPE, KEY и SCALE — при SCALE, VOICE — при MODE не OFF (ui-concept 3.2).
             * Сначала — что тусклая ячейка не реагирует, потом нужный MODE от хоста. */
            int need = ids[i] == 21 ? 1 : (ids[i] == 22 || ids[i] == 23 || ids[i] == 24 || ids[i] == 30) ? 2 : -1;
            if (need > 0) {
                push_param(20, 0); process(x->p, 64); timer(x);
                reset_out();
                click(x, cx(b), cy(b), 0);
                process(x->p, 64);
                CHECK(any_gestures() == 0, "%s при MODE OFF тусклая: %d жестов", d->name, any_gestures());
                push_param(20, need); process(x->p, 64); timer(x);
            }
            if (ids[i] == 30) {                    /* этап 27: LOW живая только при VOICE PWR / PWR2 */
                push_param(24, 0); process(x->p, 64); timer(x);
                reset_out();
                click(x, cx(b), cy(b), 0);
                process(x->p, 64);
                CHECK(any_gestures() == 0, "LOW при VOICE GTR тусклая: %d жестов", any_gestures());
                push_param(24, 2); process(x->p, 64); timer(x);
            }
            if (ids[i] == STRUM_P_GATE) {          /* этап 23: при Legato GATE тусклая и не правится */
                push_param(STRUM_P_LEGATO, 1); process(x->p, 64); timer(x);
                reset_out();
                drag(x, cx(b), cy(b), 40);
                process(x->p, 64);
                CHECK(any_gestures() == 0, "GATE при Legato тусклая: %d жестов", any_gestures());
                grab(x);
                save_bmp("window-feel-legato");
                push_param(STRUM_P_LEGATO, 0); process(x->p, 64); timer(x);
            }
            double before = value(x, ids[i]);
            reset_out();
            if (d->kind == STRUM_PK_FLOAT) drag(x, cx(b), cy(b), before >= d->max ? -40 : 40);
            else click(x, cx(b), cy(b), 0);
            process(x->p, 64);
            gcount c = gestures(ids[i]);
            double now = value(x, ids[i]);
            CHECK(c.begin == 1 && c.end == 1 && c.value >= 1 && c.other == 0, "%s: BEGIN %d VALUE %d END %d чужих %d",
                  d->name, c.begin, c.value, c.end, c.other);
            CHECK(now != before && now >= d->min && now <= d->max && now == c.last, "%s: %g → %g, последнее VALUE %g",
                  d->name, before, now, c.last);
            /* колесо и двойной щелчок — по одному жесту; двойной щелчок — значение по умолчанию */
            reset_out();
            wheel(x, cx(b), cy(b), 1);
            process(x->p, 64);
            c = gestures(ids[i]);
            CHECK(c.begin <= 1 && c.begin == c.end && c.value == c.begin, "%s колесо: %d/%d/%d", d->name, c.begin, c.value, c.end);
            reset_out();
            dblclick(x, cx(b), cy(b));
            process(x->p, 64);
            CHECK(value(x, ids[i]) == d->def, "%s двойной щелчок: %g, ждали %g", d->name, value(x, ids[i]), d->def);
        }
        if (tab == 0) {                            /* кадр CHORD в режиме SCALE: все ячейки живые */
            push_param(20, 2); push_param(24, 0); process(x->p, 64); timer(x);
            grab(x);
            save_bmp("window-chord-scale");
            push_param(20, 0); process(x->p, 64); timer(x);
        }
        grab(x);
        save_bmp(tab == 0 ? "window-chord" : "window-feel");
    }
    /* шапка: Division списком, X, слот */
    reset_out();
    click(x, 90, 10, 0);                       /* открыть список */
    grab(x);
    save_bmp("window-division-list");
    CHECK(pix(x, 73, 100) == 0x201D1A || pix(x, 73, 100) == 0xECE4D8 || pix(x, 73, 100) == 0x4A443D, "список открыт: %06x", pix(x, 73, 100));
    click(x, 90, 21 + 1 + 4 * 15 + 7, 0);      /* пункт 1/16 */
    process(x->p, 64);
    gcount c = gestures(STRUM_P_DIVISION);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_DIVISION) == 4, "Division из списка: %g (%d/%d)", value(x, STRUM_P_DIVISION), c.begin, c.end);
    reset_out();
    wheel(x, 90, 10, 1);                       /* вверх — к 1/1 */
    process(x->p, 64);
    CHECK(value(x, STRUM_P_DIVISION) == 3 && gestures(STRUM_P_DIVISION).begin == 1, "Division колесом: %g", value(x, STRUM_P_DIVISION));
    reset_out();
    click(x, 143, 12, 0);
    process(x->p, 64);
    c = gestures(STRUM_P_RELEASE_STOPS);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_RELEASE_STOPS) == 0, "X: %g", value(x, STRUM_P_RELEASE_STOPS));
    click(x, 143, 12, 0);
    reset_out();
    /* этап 15: логотип — кнопка Thru. STRUM на фоне → щелчок → THRU в ячейке C_CELL, жест хосту; щелчок — обратно */
    grab(x);
    CHECK(pix(x, 60, 18) == 0x121110 && value(x, STRUM_P_THRU) == 0, "логотип STRUM: фон %06x", pix(x, 60, 18));
    click(x, 30, 12, 0);
    process(x->p, 64);
    c = gestures(STRUM_P_THRU);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_THRU) == 1, "Thru щелчком: %g (%d/%d)", value(x, STRUM_P_THRU), c.begin, c.end);
    grab(x);
    CHECK(pix(x, 60, 18) == 0x201D1A, "THRU: ячейка C_CELL, а не %06x", pix(x, 60, 18));
    save_bmp("window-thru");
    reset_out();
    click(x, 30, 12, 0);
    process(x->p, 64);
    CHECK(value(x, STRUM_P_THRU) == 0 && gestures(STRUM_P_THRU).end == 1, "Thru обратно: %g", value(x, STRUM_P_THRU));
    reset_out();
    /* этап 19: ячейка 6 / 12 струн (4, 25, 18, 16; этап 20 — слева), значок: три черты на фоне → щелчок → три пары черт в ячейке C_CELL,
     * жест; обратно */
    grab(x);
    CHECK(pix(x, 15, 27) == 0x121110 && pix(x, 12, 33) == 0x9A9086 && pix(x, 12, 34) == 0x121110 && value(x, STRUM_P_TWELVE) == 0,
          "6 струн: фон %06x, черта %06x", pix(x, 15, 27), pix(x, 12, 33));
    click(x, 13, 33, 0);
    process(x->p, 64);
    c = gestures(STRUM_P_TWELVE);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_TWELVE) == 1, "12 струн щелчком: %g (%d/%d)", value(x, STRUM_P_TWELVE), c.begin, c.end);
    grab(x);
    CHECK(pix(x, 15, 27) == 0x201D1A && pix(x, 12, 32) == 0xECE4D8 && pix(x, 12, 34) == 0xECE4D8 && pix(x, 12, 33) == 0x201D1A && pix(x, 12, 36) == 0x201D1A,
          "12 струн: ячейка %06x, пара %06x/%06x, зазор %06x", pix(x, 15, 27), pix(x, 12, 32), pix(x, 12, 34), pix(x, 12, 33));
    save_bmp("window-12-strings");
    reset_out();
    click(x, 13, 33, 0);
    process(x->p, 64);
    CHECK(value(x, STRUM_P_TWELVE) == 0 && gestures(STRUM_P_TWELVE).end == 1, "12 струн обратно: %g", value(x, STRUM_P_TWELVE));
    reset_out();
    /* этап 23: Legato — кнопка 16×16 справа в углу (35, 25; этап 22), значок «лесенка» 11×5 с (37, 30). Выкл: C_CELL, значок
     * C_LABEL → щелчок → залита C_TEXT, значок C_BG, жест; линия длины ноты на ленте: в Legato нота шага 0 нижней
     * струны кончается на следующей струне — середина шага на её линии пуста; обратно */
    grab(x);
    uint32_t gl = pix(x, LX_T + 101, 55);
    CHECK(pix(x, 36, 26) == 0x201D1A && pix(x, 37, 30) == 0x9A9086 && pix(x, 37, 31) == 0x201D1A && value(x, STRUM_P_LEGATO) == 0,
          "Legato выкл: подложка %06x, значок %06x", pix(x, 36, 26), pix(x, 37, 30));
    click(x, 42, 32, 0);
    process(x->p, 64);
    c = gestures(STRUM_P_LEGATO);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_LEGATO) == 1, "Legato щелчком: %g (%d/%d)", value(x, STRUM_P_LEGATO), c.begin, c.end);
    grab(x);
    CHECK(pix(x, 36, 26) == 0xECE4D8 && pix(x, 37, 30) == 0x121110 && pix(x, 40, 31) == 0x121110,
          "Legato вкл: подложка %06x, значок %06x", pix(x, 36, 26), pix(x, 37, 30));
    CHECK(gl != pix(x, LX_T + 101, 55) && pix(x, LX_T + 101, 55) == pix(x, LX_T + 101, 57),
          "лента: в Legato линия Gate нижней струны не тянется через шаг (%06x → %06x)", gl, pix(x, LX_T + 101, 55));
    save_bmp("window-legato");
    reset_out();
    click(x, 42, 32, 0);
    process(x->p, 64);
    CHECK(value(x, STRUM_P_LEGATO) == 0 && gestures(STRUM_P_LEGATO).end == 1, "Legato обратно: %g", value(x, STRUM_P_LEGATO));
    reset_out();
    click(x, 164 + 18 * 2 + 8, 12, 0);         /* слот 3 */
    process(x->p, 64);
    c = gestures(STRUM_P_SLOT);
    CHECK(c.begin == 1 && c.end == 1 && value(x, STRUM_P_SLOT) == 2, "слот 3: %g", value(x, STRUM_P_SLOT));
    click(x, 164 + 8, 12, 0);
    click(x, 90, 10, 0); click(x, 90, 21 + 1 + 2 * 15 + 7, 0);   /* Division 1/4 обратно */
    process(x->p, 64);
    click(x, k_tab_x[1], 160, 0);
}

/* Значение от хоста: следующий тик рисует другое, хосту ничего не идёт. */
static void t_host_value(inst *x)
{
    printf("4. значение от хоста\n");
    grab(x);
    uint32_t *f1 = malloc(W * H * 4 * x->s * x->s); memcpy(f1, g_frame, (size_t)W * H * 4 * x->s * x->s);
    static const clap_id ids[] = { STRUM_P_SLOT, STRUM_P_DIVISION, STRUM_P_GATE, STRUM_P_SWING, STRUM_P_THRU, STRUM_P_THRU,
                                   STRUM_P_TWELVE, STRUM_P_TWELVE };
    static const double vals[] = { 5, 3, 2.5, 60, 1, 0, 1, 0 };   /* Thru (этап 15), 12 струн (этап 19): автоматизация видна */
    for (int i = 0; i < 8; ++i) {
        reset_out();
        push_param(ids[i], vals[i]);
        process(x->p, 64);
        timer(x);
        grab(x);
        CHECK(memcmp(f1, g_frame, (size_t)W * H * 4 * x->s * x->s) != 0, "id %u = %g: кадр не изменился", ids[i], vals[i]);
        CHECK(any_gestures() == 0, "id %u от хоста: плагин послал %d жестов", ids[i], any_gestures());
        memcpy(f1, g_frame, (size_t)W * H * 4 * x->s * x->s);
    }
    save_bmp("window-slot6-swing");
    push_param(STRUM_P_SLOT, 0); push_param(STRUM_P_DIVISION, 2); push_param(STRUM_P_GATE, 1); push_param(STRUM_P_SWING, 0);
    process(x->p, 64);
    timer(x);
    free(f1);
}

/* Моменты note-on первого удара аккорда из 6 нот (сэмплы от нажатия). */
static int first_stroke(inst *x, long long on[6])
{
    static const int C6[6] = { 40, 45, 50, 55, 59, 64 };
    reset_out();
    for (int i = 0; i < 6; ++i) push_note(true, 0, C6[i]);
    long long t0 = g_pos;
    int n = 0;
    for (int b = 0; b < 40 && n < 6; ++b) {
        LONG before = g_nout;
        long long bs = g_pos;
        process(x->p, 256);
        for (LONG i = before; i < g_nout && n < 6; ++i) if (g_out[i].type == CLAP_EVENT_NOTE_ON) on[n++] = bs + g_out[i].time - t0;
    }
    for (int i = 0; i < 6; ++i) push_note(false, 0, C6[i]);
    for (int b = 0; b < 200; ++b) process(x->p, 256);
    return n;
}

static void t_stroke_edit(inst *x)
{
    printf("5. правка удара\n");
    long long a[6], b[6];
    CHECK(first_stroke(x, a) == 6, "удар до правки");
    int d0 = g_dirty;
    reset_out();
    box tb = cell_box(0, 7);                        /* TIME выбранного шага 1 (удар вниз) */
    drag(x, cx(tb), cy(tb), 30);
    CHECK(read_state(x) && g_bank.slot[0].step[0].st.time == 34, "TIME 19 + 15 %%: %g", g_bank.slot[0].step[0].st.time);
    CHECK(g_dirty - d0 == 1, "mark_dirty на жест: %d", g_dirty - d0);
    process(x->p, 64);
    CHECK(any_gestures() == 0, "правка удара: %d жестов параметров", any_gestures());
    CHECK(first_stroke(x, b) == 6, "удар после правки");
    long long w = (long long)(0.95 * 0.5 * 24000);          /* окно удара в сэмплах: 120 BPM, 1/4, 48 кГц */
    CHECK(llabs((b[5] - b[0]) - 34 * w / 100) <= 2 && llabs((a[5] - a[0]) - 19 * w / 100) <= 2, "разнос %lld → %lld сэмплов",
          a[5] - a[0], b[5] - b[0]);
    dblclick(x, cx(tb), cy(tb));
    CHECK(read_state(x) && g_bank.slot[0].step[0].st.time == 100, "двойной щелчок — TIME по умолчанию 100 %%: %g", g_bank.slot[0].step[0].st.time);
}

static void t_link(inst *x)
{
    printf("6. LINK\n");
    click(x, 164 + 18 + 8, 12, 0);                  /* слот 2: D - D U - U D U */
    process(x->p, 64);
    click(x, 52 + 2, 100, 0);                       /* шаг 1 (вниз) */
    box sb = cell_box(2, 7), lb = cell_box(6, 7);   /* START, LINK */
    drag(x, cx(sb), cy(sb), 20);                    /* +10 */
    read_state(x);
    const strum_pattern *pt = &g_bank.slot[1];
    CHECK(pt->step[0].st.start == 110 && pt->step[2].st.start == 110 && pt->step[6].st.start == 110 &&
          pt->step[3].st.start == 108 && pt->step[1].type == STRUM_STEP_REST, "LINK ON: вниз 110, вверх 108: %g %g %g %g",
          pt->step[0].st.start, pt->step[2].st.start, pt->step[6].st.start, pt->step[3].st.start);
    click(x, cx(lb), cy(lb), 0);                    /* LINK OFF */
    click(x, 52 + 2 * 404 / 8 + 4, 100, 0);         /* шаг 3 (щелчок по ленте только выбирает) */
    rclick(x, cx(sb), cy(sb)); keys(x, "120"); key_code(x, 2);
    read_state(x);
    CHECK(g_bank.slot[1].step[2].st.start == 120 && g_bank.slot[1].step[0].st.start == 110, "LINK OFF: только шаг 3: %g %g",
          g_bank.slot[1].step[2].st.start, g_bank.slot[1].step[0].st.start);
    click(x, cx(lb), cy(lb), 0);                    /* LINK ON */
    click(x, 52 + 2, 100, 0);                       /* шаг 1 */
    drag(x, cx(sb), cy(sb), 100);                   /* +50: шаг 3 упирается в 127 первым */
    read_state(x);
    pt = &g_bank.slot[1];
    CHECK(pt->step[2].st.start == 127 && pt->step[0].st.start == 117 && pt->step[6].st.start == 117,
          "упор LINK: %g %g %g", pt->step[0].st.start, pt->step[2].st.start, pt->step[6].st.start);
    grab(x);
    save_bmp("window-slot2-link");
    /* глушение: только VEL */
    click(x, 164 + 36 + 8, 12, 0);                  /* слот 3: D U X U ... */
    process(x->p, 64);
    click(x, 52 + 2 * 404 / 8 + 4, 100, 0);         /* шаг 3 = X */
    box vb = cell_box(0, 3);
    drag(x, cx(vb), cy(vb), 10);
    read_state(x);
    CHECK(g_bank.slot[2].step[2].st.start == 75 && g_bank.slot[2].step[6].st.start == 75 && g_bank.slot[2].step[0].st.start == 100,
          "глушения вместе, удар вниз не тронут: %g %g %g", g_bank.slot[2].step[2].st.start, g_bank.slot[2].step[6].st.start,
          g_bank.slot[2].step[0].st.start);
    grab(x);
    save_bmp("window-mute");
    click(x, 164 + 8, 12, 0);
    process(x->p, 64);
}

static void t_icons(inst *x)
{
    printf("7. значки, длина, копия слота\n");
    click(x, 52 + 202 + 4, 100, 0);                 /* слот 1 (DU), шаг 2 (вверх): выбрать по ленте */
    read_state(x);
    CHECK(g_view.sel == 1 && g_view.tab == STRUM_TAB_STROKE, "шаг 2 выбран: %d", g_view.sel);
    /* STR = HIGH, потом смена типа: STR остаётся */
    box strb = cell_box(4, 7);
    click(x, cx(strb), cy(strb), 0); click(x, cx(strb), cy(strb), 0);
    int d0 = g_dirty;
    click(x, 52 + 202 + 4, 32, 0);                  /* повторный — вверх → глушение */
    read_state(x);
    const strum_step *sp = &g_bank.slot[0].step[1];
    CHECK(sp->type == STRUM_STEP_X && sp->str == STRUM_STR_HIGH && sp->st.start == 70, "тип X, STR HIGH, VEL 70: %d %d %g",
          sp->type, sp->str, sp->st.start);
    /* этап 14: смена типа сохраняет TIME и SHAPE (заводской удар вверх: 13 %, SHAPE 0) */
    CHECK(sp->st.time == 13 && sp->st.shape == 0, "смена типа: TIME %g SHAPE %g сохранены", sp->st.time, sp->st.shape);
    CHECK(g_dirty - d0 == 1, "смена типа — mark_dirty: %d", g_dirty - d0);
    click(x, 52 + 202 + 4, 32, 0); click(x, 52 + 202 + 4, 32, 0); click(x, 52 + 202 + 4, 32, 0);
    read_state(x);
    CHECK(g_bank.slot[0].step[1].type == STRUM_STEP_U && g_bank.slot[0].step[1].st.time == 13 && g_bank.slot[0].step[1].st.shape == 0 &&
          g_bank.slot[0].step[1].st.start == 108, "по кругу назад к вверх: тип %d, TIME %g, SHAPE %g, START %g", g_bank.slot[0].step[1].type,
          g_bank.slot[0].step[1].st.time, g_bank.slot[0].step[1].st.shape, g_bank.slot[0].step[1].st.start);
    /* длина: − до 1, + возвращает прежний шаг */
    click(x, 460, 44, 0);
    read_state(x);
    CHECK(g_bank.slot[0].len == 1 && g_view.sel == 0, "длина 1, шаг 1: %d %d", g_bank.slot[0].len, g_view.sel);
    click(x, 460, 44, 0);
    read_state(x);
    CHECK(g_bank.slot[0].len == 1, "− на 1 не реагирует");
    click(x, 474, 44, 0);
    read_state(x);
    CHECK(g_bank.slot[0].len == 2 && g_bank.slot[0].step[1].type == STRUM_STEP_U && g_bank.slot[0].step[1].str == STRUM_STR_HIGH,
          "+ вернул шаг 2 как был");
    /* этап 27: PALM — 7-я ячейка STROKE у D и U (перед LINK); щелчок вкл/выкл, mark_dirty; значок шага в шапке —
     * черта-ладонь 9 px на y 27, под ней пусто (у обычной стрелки вверх на y 27 — только острие) */
    {
        box pb = cell_box(5, 7);
        read_state(x);
        if (g_view.sel != 1) click(x, 52 + 202 + 4, 32, 0);   /* выбрать шаг 2 (вверх), тип не меняя */
        read_state(x);
        CHECK(g_view.sel == 1 && g_bank.slot[0].step[1].type == STRUM_STEP_U, "PALM: выбран шаг 2 вверх");
        grab(x);
        /* ячейка шапки выбранного шага залита HI, значок — цветом фона: считаем фон внутри заливки (ряд 29 — её края) */
        int x0 = 258, x1 = 258;
        while (x0 > 52 && pix(x, x0 - 1, 33) != 0x121110) --x0;
        while (x1 < 470 && pix(x, x1 + 1, 33) != 0x121110) ++x1;
        int row27 = 0, row28 = 0;
        for (int xx = x0; xx <= x1; ++xx) { row27 += pix(x, xx, 27) == 0x121110; row28 += pix(x, xx, 28) == 0x121110; }
        CHECK(row27 == 1 && row28 == 3, "шаг 2 без ладони: стрелка вверх, острие на y 27 (%d, %d)", row27, row28);
        d0 = g_dirty;
        click(x, cx(pb), cy(pb), 0);
        read_state(x);
        CHECK(g_bank.slot[0].step[1].palm == 1 && g_dirty - d0 == 1, "PALM вкл: palm %d, mark_dirty %d",
              g_bank.slot[0].step[1].palm, g_dirty - d0);
        grab(x);
        row27 = row28 = 0;
        for (int xx = x0; xx <= x1; ++xx) { row27 += pix(x, xx, 27) == 0x121110; row28 += pix(x, xx, 28) == 0x121110; }
        CHECK(row27 == 9 && row28 == 0, "значок ладони: черта 9 px на y 27, пусто на y 28 (%d, %d)", row27, row28);
        save_bmp("window-palm");
        click(x, 52 + 202 + 4, 32, 0);              /* вверх → глушение: у X ячейки PALM нет, флаг остаётся */
        read_state(x);
        CHECK(g_bank.slot[0].step[1].type == STRUM_STEP_X && g_bank.slot[0].step[1].palm == 1, "у X флаг ладони хранится");
        click(x, 52 + 202 + 4, 32, 0); click(x, 52 + 202 + 4, 32, 0); click(x, 52 + 202 + 4, 32, 0);
        click(x, cx(pb), cy(pb), 0);
        read_state(x);
        CHECK(g_bank.slot[0].step[1].type == STRUM_STEP_U && g_bank.slot[0].step[1].palm == 0, "PALM выкл: %d", g_bank.slot[0].step[1].palm);
        click(x, 152, 32, 0);                       /* снова шаг 1, как ждут следующие тесты */
        read_state(x);
        CHECK(g_view.sel == 0 && g_bank.slot[0].step[0].type == STRUM_STEP_D, "шаг 1 снова выбран");
    }
    for (int i = 0; i < 20; ++i) click(x, 474, 44, 0);
    read_state(x);
    CHECK(g_bank.slot[0].len == 16, "длина не больше 16: %d", g_bank.slot[0].len);
    grab(x);
    save_bmp("window-16-steps");
    for (int i = 0; i < 14; ++i) click(x, 460, 44, 0);
    /* Ctrl+клик: слот 1 → 4, затем жест Slot */
    reset_out();
    d0 = g_dirty;
    click(x, 164 + 18 * 3 + 8, 12, MK_CONTROL);
    process(x->p, 64);
    read_state(x);
    gcount c = gestures(STRUM_P_SLOT);
    CHECK(!memcmp(&g_bank.slot[3], &g_bank.slot[0], sizeof g_bank.slot[0]) && g_pv.v[STRUM_I_SLOT] == 3 && c.begin == 1 && c.end == 1,
          "копия слота 1 в 4 и выбор 4");
    CHECK(g_dirty - d0 == 1, "копия — mark_dirty: %d", g_dirty - d0);
    grab(x);
    save_bmp("window-slot-copied");
    click(x, 164 + 8, 12, 0);
    process(x->p, 64);
}

/* Одна формула: столбики ленты стоят там, где их ставит strum_step_layout (как ядро). */
static void t_formula(inst *x)
{
    printf("8. лента = раскладка ядра\n");
    static const double tempos[] = { 70, 120, 160 };
    static const int divs[] = { 2, 3, 4 };
    int bad = 0, checked = 0;
    for (int ti = 0; ti < 4; ++ti) for (int di = 0; di < 3; ++di) for (int slot = 0; slot < STRUM_SLOTS; ++slot) {
        g_tempo = tempos[ti % 3];
        double swing = ti == 3 ? 50 : 0;            /* четвёртый проход: 120 и Swing 50 */
        push_param(STRUM_P_SLOT, slot); push_param(STRUM_P_DIVISION, divs[di]); push_param(STRUM_P_SWING, swing);
        process(x->p, 64);
        timer(x);
        grab(x);
        read_state(x);
        const strum_pattern *pt = &g_bank.slot[slot];
        double step = strum_division_loop(divs[di]) / 2, sw = 404.0 / pt->len, u = (sw - 5) / step, bpms = g_tempo / 60000.0;
        for (int j = 0; j < pt->len; ++j) {
            const strum_step *sp = &pt->step[j];
            if (sp->type != STRUM_STEP_D && sp->type != STRUM_STEP_U) continue;
            int str[6]; double off[6], len; float vel[6];
            double sh0 = (j & 1) ? swing / 100 * step / 3 : 0, sh1 = ((j + 1) & 1) ? swing / 100 * step / 3 : 0;
            int m = strum_step_layout(sp, 6, bpms, 0.95 * (step + sh1 - sh0), step, NULL, NULL, str, off, vel, &len);
            int sel = j == 0;                       /* выбранный шаг — один на все слоты */
            for (int k = 0; k < m; ++k) {
                if (vel[k] <= 0) continue;
                int px = 52 + (int)lround(j * sw) + (int)lround(sh0 * u) + 2 + (int)lround(off[k] * u), y = 52 + 18 * str[k];
                int h = 2 + (int)lround(vel[k] / 127.0 * 13);
                uint32_t want = sp->type == STRUM_STEP_D ? (sel ? 0xF0A040 : 0xB07830) : (sel ? 0x50B8D8 : 0x3A88A0);
                ++checked;
                if (pix(x, px + 1, y) != want || pix(x, px + 1, y - h / 2) != want || pix(x, px + 1, y - h / 2 + h - 1) != want) {
                    if (bad < 5) printf("    темп %g div %d слот %d шаг %d струна %d: x %d %06x\n", g_tempo, divs[di], slot + 1, j + 1, str[k], px, pix(x, px + 1, y));
                    ++bad;
                }
                if (off[k] > 0.95 * (step + sh1 - sh0) + 1e-9) ++bad;
            }
        }
    }
    CHECK(bad == 0 && checked > 500, "столбики: %d неверных из %d", bad, checked);
    g_tempo = 120;
    push_param(STRUM_P_SLOT, 0); push_param(STRUM_P_DIVISION, 2); push_param(STRUM_P_SWING, 0);
    process(x->p, 64);
    timer(x);
}

static void t_entry(inst *x)
{
    printf("9. ввод числа\n");
    box tb = cell_box(0, 7);
    rclick(x, cx(tb), cy(tb));
    keys(x, "50");
    grab(x);
    save_bmp("window-entry");
    key_code(x, 2);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].st.time == 50, "ввод 50: %g", g_bank.slot[0].step[0].st.time);
    rclick(x, cx(tb), cy(tb)); keys(x, "999"); key_code(x, 2);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].st.time == 100, "999 → край 100: %g", g_bank.slot[0].step[0].st.time);
    rclick(x, cx(tb), cy(tb)); keys(x, "5"); key_code(x, 3);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].st.time == 100, "Esc — прежнее: %g", g_bank.slot[0].step[0].st.time);
    rclick(x, cx(tb), cy(tb)); keys(x, "45"); click(x, 300, 100, 0);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].st.time == 45, "щелчок мимо — принять: %g", g_bank.slot[0].step[0].st.time);
    CHECK(!x->key->key(x->p, '5', 0), "без ввода клавиша остаётся хосту");
    /* параметр: один жест */
    click(x, k_tab_x[2], 160, 0);
    uint32_t ids[8]; int n = tab_ids(2, ids);
    box sb = cell_box(0, n);                        /* SWING */
    reset_out();
    rclick(x, cx(sb), cy(sb)); keys(x, "50"); key_code(x, 2);
    process(x->p, 64);
    gcount c = gestures(ids[0]);
    CHECK(c.begin == 1 && c.value == 1 && c.end == 1 && value(x, ids[0]) == 50, "ввод Swing 50: %g (%d/%d/%d)", value(x, ids[0]), c.begin, c.value, c.end);
    dblclick(x, cx(sb), cy(sb));
    process(x->p, 64);
    click(x, k_tab_x[1], 160, 0);
}

static void t_view(inst *x)
{
    printf("10. VIEW\n");
    int d0 = g_dirty;
    click(x, k_tab_x[2], 160, 0);                   /* FEEL */
    click(x, k_tab_x[1], 160, 0); click(x, 52 + 202 + 4, 100, 0);   /* шаг 2 на ленте → STROKE */
    box lb = cell_box(6, 7);
    click(x, cx(lb), cy(lb), 0);                    /* LINK OFF */
    click(x, k_tab_x[2], 160, 0);                   /* FEEL */
    CHECK(g_dirty == d0, "смена вида не зовёт mark_dirty: %d", g_dirty - d0);
    CHECK(read_state(x) && g_view.tab == STRUM_TAB_FEEL && g_view.sel == 1 && g_view.link == 0, "вид: %d %d %d", g_view.tab, g_view.sel, g_view.link);
    inst y = open_inst(true);
    CHECK(load_state(&y), "load в новый экземпляр");
    CHECK(open_window(&y, 1), "окно второго экземпляра");
    CHECK(read_state(&y) && g_view.tab == STRUM_TAB_FEEL && g_view.sel == 1 && g_view.link == 0, "вид после load: %d %d %d",
          g_view.tab, g_view.sel, g_view.link);
    grab(&y);
    CHECK(pix(&y, 110, 157) == 0xECE4D8, "открыта FEEL после load");
    /* два экземпляра с открытыми окнами — у каждого своё */
    grab(x);
    CHECK(pix(x, 110, 157) == 0xECE4D8, "первое окно живо");
    close_inst(&y);
    click(x, k_tab_x[1], 160, 0);
    click(x, cx(lb), cy(lb), 0);                    /* LINK ON */
    click(x, 52 + 2, 100, 0);
}

static void t_life(void)
{
    printf("11. жизнь окна\n");
    inst x = open_inst(true);
    open_window(&x, 1);
    click(&x, k_tab_x[2], 160, 0);
    uint32_t ids[8]; int n = tab_ids(2, ids);
    box b = cell_box(0, n);
    reset_out();
    down(&x, cx(b), cy(b), 0); move(&x, cx(b), cy(b) - 10, MK_LBUTTON);
    SendMessageA(x.wnd, WM_CAPTURECHANGED, 0, 0);
    up(&x, cx(b), cy(b) - 10);
    process(x.p, 64);
    gcount c = gestures(ids[0]);
    CHECK(c.begin == 1 && c.end == 1, "потеря захвата: END ровно один: %d/%d", c.begin, c.end);
    reset_out();
    down(&x, cx(b), cy(b), 0); move(&x, cx(b), cy(b) - 20, MK_LBUTTON);
    DestroyWindow(x.parent);                        /* хост уничтожил родителя посреди протяжки */
    pump();
    process(x.p, 64);
    c = gestures(ids[0]);
    CHECK(c.begin == 1 && c.end == 1, "родитель уничтожен: END ровно один: %d/%d", c.begin, c.end);
    x.parent = make_parent();
    clap_window_t win = { CLAP_WINDOW_API_WIN32, { .win32 = x.parent } };
    CHECK(x.gui->set_parent(x.p, &win), "повторный set_parent");
    x.wnd = FindWindowExA(x.parent, NULL, "STRUMWindow", NULL);
    CHECK(x.wnd != NULL, "окно создано заново");
    if (x.wnd) { grab(&x); CHECK(pix(&x, 110, 157) == 0xECE4D8, "вид тот же (FEEL)"); }
    /* state.load посреди протяжки удара — протяжка брошена */
    click(&x, k_tab_x[1], 160, 0);
    read_state(&x);
    size_t saved = g_slen;
    box tb = cell_box(0, 7);
    down(&x, cx(tb), cy(tb), 0); move(&x, cx(tb), cy(tb) - 10, MK_LBUTTON);
    g_slen = saved;
    load_state(&x);                                 /* без тика таймера: движение мыши сразу после load */
    move(&x, cx(tb), cy(tb) - 40, MK_LBUTTON); up(&x, cx(tb), cy(tb) - 40);
    read_state(&x);
    CHECK(g_bank.slot[0].step[0].st.time == 19, "после load протяжка не пишет поверх: %g", g_bank.slot[0].step[0].st.time);
    /* лента сменила слот посреди протяжки удара — протяжка брошена, новый слот цел */
    down(&x, cx(tb), cy(tb), 0); move(&x, cx(tb), cy(tb) - 10, MK_LBUTTON);
    push_param(STRUM_P_SLOT, 1);
    process(x.p, 64);
    move(&x, cx(tb), cy(tb) - 40, MK_LBUTTON); up(&x, cx(tb), cy(tb) - 40);
    read_state(&x);
    CHECK(g_bank.slot[0].step[0].st.time == 24 && g_bank.slot[1].step[0].st.time == 19 && g_bank.slot[1].step[2].st.time == 19,
          "смена слота посреди протяжки: слот 1 %g, слот 2 %g %g", g_bank.slot[0].step[0].st.time,
          g_bank.slot[1].step[0].st.time, g_bank.slot[1].step[2].st.time);
    /* load посреди протяжки параметра — жест закрыт END */
    click(&x, k_tab_x[2], 160, 0);
    reset_out();
    down(&x, cx(b), cy(b), 0); move(&x, cx(b), cy(b) - 10, MK_LBUTTON);
    load_state(&x);
    move(&x, cx(b), cy(b) - 30, MK_LBUTTON);
    process(x.p, 64);
    c = gestures(ids[0]);
    CHECK(c.begin == 1 && c.end == 1, "load посреди протяжки параметра: END: %d/%d", c.begin, c.end);
    up(&x, cx(b), cy(b) - 30);
    process(x.p, 64);
    CHECK(gestures(ids[0]).end == 1, "отпускание после load — второго END нет");
    close_inst(&x);
}

/* Потоки: process в своём потоке, протяжки параметров и ударов из главного — END не теряются. */
static volatile LONG g_stop;
static DWORD WINAPI audio_thread(LPVOID a)
{
    const clap_plugin_t *p = a;
    while (!g_stop) { process(p, 256); Sleep(0); }
    return 0;
}
static void t_threads(void)
{
    printf("12. потоки\n");
    inst x = open_inst(true);
    open_window(&x, 1);
    click(&x, k_tab_x[2], 160, 0);
    uint32_t ids[8]; int n = tab_ids(2, ids);
    box b = cell_box(0, n), tb = cell_box(0, 7);
    click(&x, k_tab_x[1], 160, 0);                 /* STROKE: в цикле FEEL ↔ STROKE */
    reset_out();
    g_stop = 0;
    HANDLE th = CreateThread(NULL, 0, audio_thread, (LPVOID)x.p, 0, NULL);
    DWORD t0 = GetTickCount();
    int drags = 0;
    while (GetTickCount() - t0 < 2000 && drags < 400) {
        click(&x, k_tab_x[2], 160, 0);
        drag(&x, cx(b), cy(b), (drags & 1) ? -30 : 30);
        click(&x, k_tab_x[1], 160, 0);
        drag(&x, cx(tb), cy(tb), (drags & 1) ? -5 : 5);
        ++drags;
    }
    g_stop = 1;
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    process(x.p, 64);
    gcount c = gestures(ids[0]);
    CHECK(c.begin == drags && c.end == drags, "%d протяжек: BEGIN %d END %d", drags, c.begin, c.end);
    close_inst(&x);
}

/* Неактивный плагин: правка видна в get_value; после activate старых жестов хосту не приходит. */
static void t_inactive(void)
{
    printf("13. неактивный плагин\n");
    inst x = open_inst(false);
    open_window(&x, 1);
    click(&x, 143, 12, 0);
    CHECK(value(&x, STRUM_P_RELEASE_STOPS) == 0, "правка у неактивного видна: %g", value(&x, STRUM_P_RELEASE_STOPS));
    x.p->activate(x.p, 48000, 1, 4096); x.p->start_processing(x.p);
    reset_out();
    process(x.p, 64);
    CHECK(any_gestures() == 0, "после activate жестов нет: %d", any_gestures());
    close_inst(&x);
}

/* Дискета и папка (этап 10). Окно выбора файла подменено переменной STRUM_TEST_BANKFILE. */
static bool file_bytes(const wchar_t *path, uint8_t *b, size_t cap, size_t *n)
{
    FILE *f = _wfopen(path, L"rb"); if (!f) return false;
    *n = fread(b, 1, cap, f); fclose(f); return true;
}
static void t_bankfile(inst *x)
{
    printf("14. файл банка: дискета и папка\n");
    const wchar_t *path = L"gui_test_bank.tmp";
    SetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", path);
    _wremove(path);
    static uint8_t a[STRUM_STATE_BANK_FILE_BYTES + 8];
    static strum_bank keep, fb;
    size_t na = 0;
    click(x, 164 + 8, 12, 0);                                   /* слот 1 */
    process(x->p, 64);
    /* дискета: файл = банк плагина */
    CHECK(read_state(x), "state");
    keep = g_bank;
    int d0 = g_dirty;
    click(x, 314 + 8, 12, 0);
    grab(x); save_bmp("window-bank-saved");
    CHECK(file_bytes(path, a, sizeof a, &na) && na == STRUM_STATE_BANK_FILE_BYTES, "файл записан: %zu байт", na);
    CHECK(strum_state_load_bank(&fb, a, na) && !memcmp(&fb, &keep, sizeof fb), "файл = банк плагина");
    CHECK(g_dirty == d0, "сохранение банк не меняет: mark_dirty %d", g_dirty - d0);
    /* правка банка, потом папка: банк возвращается из файла */
    click(x, 52 + 2, 31, 0); click(x, 52 + 2, 31, 0);           /* шаг 1: следующий тип */
    CHECK(read_state(x) && memcmp(&g_bank, &keep, sizeof keep), "банк правлен");
    d0 = g_dirty;
    reset_out();
    click(x, 332 + 8, 12, 0);
    process(x->p, 64);
    CHECK(read_state(x) && !memcmp(&g_bank, &keep, sizeof keep), "папка: банк из файла");
    CHECK(g_dirty - d0 == 1, "загрузка банка — mark_dirty: %d", g_dirty - d0);
    CHECK(any_gestures() == 0, "загрузка банка: %d жестов параметров", any_gestures());
    grab(x); save_bmp("window-bank-loaded");
    /* чужой файл: отвергнут, банк цел, в подвале сказано */
    FILE *f = fopen("gui_test_bank.tmp", "wb"); fwrite("not a bank file at all", 1, 22, f); fclose(f);
    click(x, 52 + 2, 31, 0); click(x, 52 + 2, 31, 0);
    CHECK(read_state(x), "state"); fb = g_bank;
    d0 = g_dirty;
    click(x, 332 + 8, 12, 0);
    CHECK(read_state(x) && !memcmp(&g_bank, &fb, sizeof fb) && g_dirty == d0, "чужой файл: банк цел, mark_dirty %d", g_dirty - d0);
    grab(x); save_bmp("window-bank-rejected");
    /* файл не создаётся мимо: путь в несуществующую папку — банк цел */
    SetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", L"no_such_dir/x.strumbank");
    click(x, 314 + 8, 12, 0);
    CHECK(read_state(x) && !memcmp(&g_bank, &fb, sizeof fb), "сохранение в никуда: банк цел");
    SetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", NULL);
    _wremove(path);
    click(x, 164 + 8, 12, 0);
}

/* Этап 11: подсветка игры. Аккорд через process, затем «сейчас» окна ставится в сэмпл каждой выходной note-on:
 * в сэмпл раньше струна её ноты не горит, в сэмпл note-on — горит во всю яркость. Так порядок подсветки сверяется с
 * выходом. Плюс курсор игры, имена нот, отмена Release Stops, аккорд из 5 нот. */
#define LIVE_LX 202       /* точка струны в шаге 1 правее столбиков: курсор её не задевает в моменты струн */
static int lane_row_y(int i) { return 52 + 18 * i; }
typedef struct { long long t; int key; } liveon;
static liveon g_ons[256]; static int g_nons;
static long long g_core;             /* сэмплов, отданных этому экземпляру: счётчик ядра */
static void live_block(inst *x, uint32_t frames)
{
    LONG n0 = g_nout;
    process(x->p, frames);
    for (LONG i = n0; i < g_nout && g_nons < 256; ++i)
        if (g_out[i].type == CLAP_EVENT_NOTE_ON) { g_ons[g_nons].t = g_core + g_out[i].time; g_ons[g_nons].key = g_out[i].key; g_nons++; }
    g_core += frames;
}
static void live_until(inst *x, long long end) { while (g_core < end) live_block(x, 256); }
static void at_now(inst *x, double t) { x->now->set(x->p, t); grab(x); }
static bool area_has(inst *x, int x0, int y0, int w, int h, uint32_t c)
{
    for (int yy = y0; yy < y0 + h; ++yy) for (int xx = x0; xx < x0 + w; ++xx) if (pix(x, xx, yy) == c) return true;
    return false;
}
/* Этап 22: ноты на строках без ноты в аккорде — крестик #5C554D на квадратике #201D1A без рамки, сразу со сменой
 * аккорда; правка на такой строке работает. */
static bool row_has(inst *x, int row, uint32_t c) { return area_has(x, 52, lane_row_y(row) - 8, 404, 17, c); }
static void t_dim_rows(inst *y)
{
    printf("21. крестики на строках без ноты (этап 22)\n");
    static const int C3[3] = { 48, 52, 55 }, C4[4] = { 48, 52, 55, 60 }, C6[6] = { 40, 45, 50, 55, 59, 64 };
    const int *ch[3] = { C3, C4, C6 }, cn[3] = { 3, 4, 6 };
    /* шаг 1 (выбран) — вниз HI, шаг 2 — вверх MID */
    const uint32_t full[2] = { 0xF0A040, 0x3A88A0 }, X = 0x5C554D, BOX = 0x201D1A;
    for (int c = 0; c < 3; ++c) {
        int n = cn[c];
        for (int i = 0; i < n; ++i) push_note(true, 0, ch[c][i]);
        long long t = g_core;
        g_nons = 0;
        live_until(y, t + 24000);
        CHECK(g_nons > 0, "%d нот: удар вышел", n);
        at_now(y, (double)g_ons[0].t + 1);            /* первая note-on нового аккорда — крестики уже по нему */
        int bad_now = 0;
        for (int r = 0; r < 6; ++r) bad_now += (r >= n) != row_has(y, r, X);
        CHECK(bad_now == 0, "%d нот: крестики сразу в сэмпл удара (%d строк не так)", n, bad_now);
        at_now(y, (double)t + 9000);                   /* удар погас, второй ещё не начался */
        int bad = 0;
        for (int r = 0; r < 6; ++r) {
            bool d = r >= n;
            bool ok = d ? !row_has(y, r, full[0]) && !row_has(y, r, full[1]) && row_has(y, r, X) && row_has(y, r, BOX)
                        : row_has(y, r, full[0]) && row_has(y, r, full[1]) && !row_has(y, r, X);
            if (!ok) { printf("    %d нот: строка %d %s\n", n, r + 1, d ? "без крестиков" : "с крестиком"); bad++; }
            if (d) bad += !area_has(y, 6, lane_row_y(r) - 7, 36, 14, X);
        }
        CHECK(bad == 0, "%d нот: на строках %d-6 крестики, 1-%d — удары", n, n + 1, n);
        char nm[32]; snprintf(nm, sizeof nm, "window-dim-%dnotes", n); save_bmp(nm);
        if (n == 4) {                                  /* правка на строке без ноты: END удара шага 1 (строка 6) */
            int px = -1;
            for (int xx = 52; xx < 254 && px < 0; ++xx) if (pix(y, xx, lane_row_y(5)) == X) px = xx;
            CHECK(px > 0, "4 ноты: крестик строки 6 найден");
            read_state(y);
            int sl = (int)g_pv.v[STRUM_I_SLOT]; double e0 = g_bank.slot[sl].step[0].st.end;
            down(y, px, lane_row_y(5), 0);
            move(y, px, lane_row_y(5) - 10, MK_LBUTTON);
            grab(y);
            CHECK(row_has(y, 5, full[0]), "тянут — на строке 6 этого шага столбик полным цветом");
            up(y, px, lane_row_y(5) - 10);
            live_block(y, 64);                         /* не process(): счётчик g_core идёт со счётчиком ядра */
            read_state(y);
            CHECK(g_bank.slot[sl].step[0].st.end != e0, "END правится на строке без ноты: %.1f -> %.1f", e0, g_bank.slot[sl].step[0].st.end);
            at_now(y, (double)t + 9000);
            CHECK(row_has(y, 5, X) && !row_has(y, 5, full[0]), "отпустили — снова крестик");
            /* режим «1 2 3», этап 24: на 4 нотах струны 1-3 снизу и 4-6 — нижние и верхние ноты, две струны на одной
             * ноте — крестик у большего номера. Вниз 1…6: крестики на строках 4, 5; вверх 6…1: на 2, 3. Строки 1 и 6
             * задают ноту в обоих шагах. */
            click(y, 25, 32, 0);
            at_now(y, (double)t + 9000);
            CHECK(!row_has(y, 0, X) && row_has(y, 1, X) && row_has(y, 2, X) && row_has(y, 3, X) && row_has(y, 4, X) &&
                  !row_has(y, 5, X), "порядок: крестики у струн, чей номер ноту не задаёт");
            save_bmp("window-dim-4notes-order");
            click(y, 25, 32, 0);
        }
        for (int i = 0; i < n; ++i) push_note(false, 0, ch[c][i]);
        live_block(y, 256);
        live_until(y, g_core + 24000);
    }
    /* парковка этапа 20: STR HIGH (номера не трогали) на трезвучии — ядро играет все 3 ноты; лента раскладывает
     * удар на 3 ноты, как ядро: столбики на строках 1-3 без крестиков «не играет», на 4-6 — крестики */
    read_state(y);
    int sl = (int)g_pv.v[STRUM_I_SLOT];
    g_bank.slot[sl].step[0].str = STRUM_STR_HIGH;
    g_slen = strum_state_save_view(&g_pv, &g_bank, &g_view, g_sbuf, sizeof g_sbuf);
    CHECK(load_state(y), "STR HIGH: состояние загружено");
    for (int i = 0; i < 3; ++i) push_note(true, 0, C3[i]);
    long long t = g_core;
    live_until(y, t + 24000);
    at_now(y, (double)t + 9000);
    int bad = 0;
    for (int r = 0; r < 6; ++r) {
        bool col0_bar = area_has(y, 52, lane_row_y(r) - 8, 202, 17, full[0]);
        bool col0_x = area_has(y, 52, lane_row_y(r) - 8, 202, 17, 0x9A9086);
        bool ok = r < 3 ? col0_bar && !col0_x : !col0_bar && row_has(y, r, X);
        if (!ok) { printf("    STR HIGH, 3 ноты: строка %d — столбик %d, крестик «не играет» %d\n", r + 1, col0_bar, col0_x); bad++; }
    }
    CHECK(bad == 0, "STR HIGH на трезвучии: лента = ядро (играют строки 1-3)");
    save_bmp("window-dim-3notes-str-high");
    for (int i = 0; i < 3; ++i) push_note(false, 0, C3[i]);
    live_block(y, 256);
    live_until(y, g_core + 24000);
}

/* Этап 24: шаг с номерами (pick 1, «вниз по верхним 3»: 0 0 0 1 2 3) на аккорде меньше 6 нот не молчит — верхние
 * струны ложатся на верхние ноты; лента и режим «1 2 3» показывают то же, что играет ядро. */
static void t_small_chords(inst *y)
{
    printf("22. номера порядка на аккорде меньше 6 нот (этап 24)\n");
    static const int C3[3] = { 48, 52, 55 }, C4[4] = { 48, 52, 55, 60 };
    const int *ch[2] = { C3, C4 }, cn[2] = { 3, 4 };
    const uint32_t BAR = 0xF0A040, X = 0x5C554D, NOT = 0x9A9086;
    read_state(y);
    int sl = (int)g_pv.v[STRUM_I_SLOT];
    strum_step *sp = &g_bank.slot[sl].step[0];
    sp->type = STRUM_STEP_D; sp->str = STRUM_STR_HIGH; sp->pick = 1;
    static const uint8_t o[6] = { 0, 0, 0, 1, 2, 3 };
    memcpy(sp->ord, o, 6);
    g_slen = strum_state_save_view(&g_pv, &g_bank, &g_view, g_sbuf, sizeof g_sbuf);
    CHECK(load_state(y), "этап 24: состояние загружено");
    for (int c = 0; c < 2; ++c) {
        int n = cn[c];
        for (int i = 0; i < n; ++i) push_note(true, 0, ch[c][i]);
        long long t = g_core;
        g_nons = 0;
        live_until(y, t + 24000);
        unsigned keys = 0;                              /* ноты первого удара (до 9000: второй ещё не начался) */
        for (int i = 0; i < g_nons; ++i)
            if (g_ons[i].t < t + 9000) for (int k = 0; k < n; ++k) if (g_ons[i].key == ch[c][k]) keys |= 1u << k;
        unsigned want = n == 3 ? 7u : 14u;              /* трезвучие — все 3; 4 ноты — верхние 3 */
        CHECK(keys == want, "%d нот: играют верхние 3 (ноты %x, ждали %x)", n, keys, want);
        at_now(y, (double)t + 9000);
        int bad = 0;
        for (int r = 0; r < 6; ++r) {
            bool bar = area_has(y, 52, lane_row_y(r) - 8, 202, 17, BAR);
            bool nx = area_has(y, 52, lane_row_y(r) - 8, 202, 17, NOT);
            bool dx = area_has(y, 52, lane_row_y(r) - 8, 202, 17, X);
            bool play = want >> r & 1;
            bool ok = play ? bar && !nx && !dx : r < n ? !bar && nx : !bar && dx;
            if (!ok) { printf("    %d нот: строка %d — столбик %d, «не играет» %d, крестик %d\n", n, r + 1, bar, nx, dx); bad++; }
        }
        CHECK(bad == 0, "%d нот: лента = ядро", n);
        char nm[32]; snprintf(nm, sizeof nm, "window-small-%dnotes", n); save_bmp(nm);
        click(y, 25, 32, 0);                            /* режим «1 2 3»: номера 1 2 3 на верхних струнах задают ноты */
        at_now(y, (double)t + 9000);
        bad = 0;
        for (int r = 0; r < 6; ++r) {
            bool dx = area_has(y, 52, lane_row_y(r) - 8, 202, 17, X);
            if (dx != (r < 3)) { printf("    %d нот, порядок: строка %d крестик %d\n", n, r + 1, dx); bad++; }
        }
        CHECK(bad == 0, "%d нот, порядок: крестики только у номера 0", n);
        snprintf(nm, sizeof nm, "window-small-%dnotes-order", n); save_bmp(nm);
        click(y, 25, 32, 0);
        for (int i = 0; i < n; ++i) push_note(false, 0, ch[c][i]);
        live_block(y, 256);
        live_until(y, g_core + 24000);
    }
}

/* Этап 27: VOICE PWR — одна клавиша C при MODE TYPE (MAJ) даёт пауэр-аккорд C G C (48 55 60): удары на строках 1-3,
 * на 4-6 — крестики, как у трезвучия (этап 22). Ячейка VOICE показывает PWR (снимок). */
static void t_pwr_rows(inst *y)
{
    printf("23. VOICE PWR: пауэр-аккорд на трёх нижних строках (этап 27)\n");
    const uint32_t X = 0x5C554D;
    push_param(STRUM_P_CHORD_MODE, 1); push_param(STRUM_P_VOICE, 2);
    live_block(y, 64);
    push_note(true, 0, 48);
    long long t = g_core;
    g_nons = 0;
    live_until(y, t + 24000);
    int c48 = 0, c55 = 0, c60 = 0, other = 0;
    for (int i = 0; i < g_nons; ++i) {
        int k = g_ons[i].key;
        if (k == 48) ++c48; else if (k == 55) ++c55; else if (k == 60) ++c60; else ++other;
    }
    CHECK(c48 > 1 && abs(c55 - c48) <= 1 && abs(c60 - c48) <= 1 && other == 0, "PWR от C: 48 %d, 55 %d, 60 %d, других %d",
          c48, c55, c60, other);   /* окно может обрезать последний удар */
    at_now(y, (double)t + 9000);
    int bad = 0;
    for (int r = 0; r < 6; ++r) bad += (r >= 3) != row_has(y, r, X);
    CHECK(bad == 0, "PWR: крестики на строках 4-6, удары на 1-3 (%d строк не так)", bad);
    click(y, k_tab_x[0], 160, 0);                      /* вкладка CHORD: ячейка VOICE = PWR */
    grab(y);
    save_bmp("window-pwr");
    push_note(false, 0, 48);
    push_param(STRUM_P_CHORD_MODE, 0); push_param(STRUM_P_VOICE, 0);
    live_block(y, 256);
    live_until(y, g_core + 24000);
}

static void t_live(void)
{
    printf("15. подсветка игры\n");
    inst y = open_inst(true);
    CHECK(open_window(&y, 1) && y.now, "окно и strum.test-now");
    if (!y.now) { close_inst(&y); return; }
    static const int C6[6] = { 40, 45, 50, 55, 59, 64 }, C5[5] = { 48, 52, 55, 60, 64 };
    g_tempo = 120; g_nons = 0; g_core = 0; reset_out();
    live_block(&y, 64);
    for (int i = 0; i < 6; ++i) push_note(true, 0, C6[i]);
    long long rel = 64 + 24000 + 480;                 /* третий удар (вниз) + 10 мс: Release Stops отменяет хвост */
    live_until(&y, rel / 256 * 256);
    for (int i = 0; i < 6; ++i) push_note(false, (uint32_t)(rel % 256), C6[i]);
    live_until(&y, 64 + 48000);
    CHECK(g_nons > 12, "вышли note-on: %d", g_nons);
    /* удары 1 (вниз) и 2 (вверх): порядок струн выхода и подсветки */
    int bad = 0, order_ok = 1;
    for (int i = 0; i < 12 && i < g_nons; ++i) {
        int row = 0; while (row < 6 && C6[row] != g_ons[i].key) ++row;
        order_ok &= row == (i < 6 ? i : 11 - i);
        int ry = lane_row_y(row);
        /* сэмпл записи считается при планировании удара, note-on выходит в своём блоке: ±1 сэмпл (core_test) */
        at_now(&y, (double)g_ons[i].t - 2);
        if (pix(&y, LIVE_LX, ry) != 0x6B5F50) { if (bad < 4) printf("    нота %d (ряд %d) горит до note-on: %06x\n", g_ons[i].key, row, pix(&y, LIVE_LX, ry)); bad++; }
        at_now(&y, (double)g_ons[i].t + 1);
        if (pix(&y, LIVE_LX, ry) != 0xF2E6D0) { if (bad < 4) printf("    нота %d (ряд %d) не горит в сэмпл note-on: %06x\n", g_ons[i].key, row, pix(&y, LIVE_LX, ry)); bad++; }
        if (i == 3) save_bmp("window-play-down");
        if (i == 9) save_bmp("window-play-up");
    }
    CHECK(order_ok, "выход: вниз — струны снизу вверх, вверх — сверху вниз");
    CHECK(bad == 0, "подсветка в сэмпл своей note-on (±1): %d ошибок из 24", bad);
    /* затухание: 1/4 на 120 — полупериод 250 мс, 60·(250/187.5)^2.5 = 123 мс; через 60 мс — середина, через 130 — погасла */
    double t0 = (double)g_ons[0].t, dec = 0.001 * 60 * pow(250 / 187.5, 2.5) * 48000;
    at_now(&y, t0 + 1); at_now(&y, t0 + dec / 2);
    uint32_t mid = pix(&y, LIVE_LX, lane_row_y(0));
    CHECK(mid != 0x6B5F50 && mid != 0xF2E6D0, "через ползатухания струна наполовину: %06x", mid);
    at_now(&y, t0 + dec + 2);
    CHECK(pix(&y, LIVE_LX, lane_row_y(0)) == 0x6B5F50, "после затухания струна погасла: %06x", pix(&y, LIVE_LX, lane_row_y(0)));
    /* курсор: второй удар (шаг 2 слота DU), 11000 из 12000 сэмплов шага — x = 254 + 185; имена держимого аккорда */
    at_now(&y, 64 + 12000 + 11000);
    CHECK(pix(&y, 439, 150) == 0x8A8178 && pix(&y, 438, 150) != 0x8A8178, "курсор игры в шаге 2: %06x", pix(&y, 439, 150));
    CHECK(pix(&y, 439, 30) == 0x8A8178, "в шапке невыбранного шага 2 курсор #8A8178: %06x", pix(&y, 439, 30));
    /* этап 16: на заливке выбранного шага 1 (y 25…33) курсор цветом фона, ниже — #8A8178 */
    at_now(&y, 64 + 11000);
    CHECK(pix(&y, 237, 30) == 0x121110 && pix(&y, 237, 25) == 0x121110 && pix(&y, 237, 33) == 0x121110 &&
          pix(&y, 236, 30) == 0xF0A040 && pix(&y, 237, 34) == 0x8A8178 && pix(&y, 237, 150) == 0x8A8178,
          "курсор на заливке шага 1 цветом фона: %06x %06x %06x", pix(&y, 237, 30), pix(&y, 237, 34), pix(&y, 237, 150));
    save_bmp("window-play-cursor-fill");
    at_now(&y, 64 + 12000 + 11000);
    CHECK(area_has(&y, 6, lane_row_y(0) - 7, 36, 14, 0xA89C8E) && area_has(&y, 6, lane_row_y(5) - 7, 36, 14, 0xA89C8E),
          "имена держимого аккорда #A89C8E");
    save_bmp("window-play-cursor");
    /* отпускание посреди третьего удара: несыгранные струны — контуром, ряды не горят */
    at_now(&y, (double)rel + 400);
    int lit = 0;
    for (int r = 0; r < 6; ++r) lit += pix(&y, LIVE_LX, lane_row_y(r)) != 0x6B5F50;
    int played3 = 0;
    for (int i = 12; i < g_nons; ++i) played3 += g_ons[i].t < rel;
    CHECK(played3 >= 1 && played3 < 6 && g_nons == 12 + played3, "третий удар оборван: сыграно %d", played3);
    CHECK(lit == played3, "горят только сыгранные струны: %d из %d", lit, played3);
    CHECK(area_has(&y, 52, 42, 202, 110, 0xB07830), "контур несыгранных (средний цвет удара вниз)");
    save_bmp("window-play-cut");
    /* всё отзвучало: последний аккорд #7A7168, курсора нет */
    at_now(&y, 64 + 48000);
    CHECK(area_has(&y, 6, lane_row_y(0) - 7, 36, 14, 0x7A7168) && !area_has(&y, 6, lane_row_y(0) - 7, 36, 14, 0xA89C8E),
          "после отпускания — последний аккорд #7A7168");
    CHECK(!area_has(&y, 52, 150, 404, 1, 0x8A8178), "курсора нет");
    save_bmp("window-play-last");
    /* аккорд из 5 нот: шестая струна без ноты #4A443D, имя «---» */
    for (int i = 0; i < 5; ++i) push_note(true, 0, C5[i]);
    long long t5 = g_core;
    live_until(&y, t5 + 24000);
    at_now(&y, (double)t5 + 9000);              /* первый удар погас, второй ещё не начался */
    CHECK(pix(&y, LIVE_LX, lane_row_y(5)) == 0x4A443D && pix(&y, LIVE_LX, lane_row_y(4)) == 0x6B5F50, "5 нот: ряд 6 без ноты: %06x %06x",
          pix(&y, LIVE_LX, lane_row_y(5)), pix(&y, LIVE_LX, lane_row_y(4)));
    CHECK(area_has(&y, 6, lane_row_y(5) - 7, 36, 14, 0x5C554D), "5 нот: имя ряда 6 — «---»");
    save_bmp("window-play-5notes");
    for (int i = 0; i < 5; ++i) push_note(false, 0, C5[i]);
    live_block(&y, 256);
    t_dim_rows(&y);
    t_small_chords(&y);
    t_pwr_rows(&y);
    g_tempo = 120;
    close_inst(&y);
}

/* ---------- правка на ленте (этап 9) ---------- */

/* Центр столбика k-й ноты удара шага j текущего слота на ленте (120 BPM, Division 2, Swing 0 — как после теста 8). */
static int note_at(const strum_pattern *pt, int j, int k, int *px, int *py)
{
    double step = strum_division_loop(2) / 2, sw = 404.0 / pt->len, u = (sw - 5) / step;
    int str[6]; double off[6], len; float vel[6];
    int m = strum_step_layout(&pt->step[j], 6, 120 / 60000.0, 0.95 * step, step, NULL, NULL, str, off, vel, &len);
    if (k < 0) k = m - 1;
    *px = 52 + (int)lround(j * sw) + 2 + (int)lround(off[k] * u) + 1;
    *py = 52 + 18 * str[k];
    return m;
}
static void drag_xy(inst *x, int px, int py, int dx, int dy)
{
    down(x, px, py, 0);
    for (int i = 1; i <= 4; ++i) move(x, px + dx * i / 4, py - dy * i / 4, MK_LBUTTON);
    up(x, px + dx, py - dy);
}
static uint8_t g_snap[sizeof g_sbuf]; static size_t g_snap_n;
static void snap(inst *x) { read_state(x); memcpy(g_snap, g_sbuf, g_slen); g_snap_n = g_slen; }
static void unsnap(inst *x) { memcpy(g_sbuf, g_snap, g_snap_n); g_slen = g_snap_n; load_state(x); timer(x); }

/* Лента и ячейка с одного снимка дают один банк. lane: протяжка на ленте; cell_i: ячейка STROKE (из n), её dy. */
static bool same_as_cell(inst *x, int lx, int ly, int dx, int dy, int cell_i, int n, int cdy, int cell_i2, int cdy2,
                         const char *what);
/* Протяжка ленты на dx px по горизонтали — сколько px ячейки TIME (0.5 % на 1 px) это даёт: окно удара шага 1/4 на
 * слоте из len шагов (без swing), % на px, шагом 0.5. */
static int time_cell_dy(int len, int dx)
{
    double step = 0.5, u = (404.0 / len - 5) / step, wpx = 0.95 * step * u;
    return (int)floor(dx * 100.0 / wpx * 2 + 0.5);
}
static bool same_as_cell(inst *x, int lx, int ly, int dx, int dy, int cell_i, int n, int cdy, int cell_i2, int cdy2,
                         const char *what)
{
    static strum_bank a;
    click(x, lx, ly, 0);                            /* выбрать шаг: ячейка правит тот же */
    snap(x);
    int d0 = g_dirty;
    reset_out();
    drag_xy(x, lx, ly, dx, dy);
    process(x->p, 64);
    CHECK(g_dirty - d0 == 1, "%s: mark_dirty на протяжку: %d", what, g_dirty - d0);
    CHECK(any_gestures() == 0, "%s: правка удара — %d жестов параметров", what, any_gestures());
    read_state(x); a = g_bank;
    int sel = g_view.sel;
    unsnap(x);
    box b = cell_box(cell_i, n);
    drag(x, cx(b), cy(b), cdy);
    if (cell_i2 >= 0) { box b2 = cell_box(cell_i2, n); drag(x, cx(b2), cy(b2), cdy2); }
    read_state(x);
    bool same = !memcmp(&a, &g_bank, sizeof a);
    CHECK(same && sel == g_view.sel, "%s: лента = ячейка", what);
    return same;
}

static void t_lane(inst *x)
{
    printf("16. правка на ленте\n");
    int px, py, qx, qy;
    Sleep(2600); timer(x);                          /* сообщение прошлых тестов гаснет: кадры без него */
    click(x, 164 + 18 + 8, 12, 0);                  /* слот 2: D - D U - U D U */
    process(x->p, 64);
    timer(x);
    read_state(x);
    static strum_pattern pt;
    pt = g_bank.slot[1];
    CHECK(g_view.link, "LINK ON");
    /* START: первая струна шага 3 (вниз) вниз на 20 px = −10, все удары вниз (тест 6 оставил их у 127) */
    CHECK(note_at(&pt, 2, 0, &px, &py) == 6, "шаг 3: 6 струн");
    click(x, px, py, 0);                            /* щелчок без сдвига — только выбор, банк цел */
    read_state(x);
    CHECK(g_view.sel == 2 && g_view.tab == 1 && !memcmp(&g_bank.slot[1], &pt, sizeof pt), "щелчок по ленте: шаг 3, STROKE");
    same_as_cell(x, px, py, 0, -20, 2, 7, -20, -1, 0, "START");
    CHECK(g_bank.slot[1].step[2].st.start == pt.step[2].st.start - 10 && g_bank.slot[1].step[0].st.start == pt.step[0].st.start - 10 &&
          g_bank.slot[1].step[3].st.start == pt.step[3].st.start, "START −10 у ударов вниз, вверх не тронут: %g", g_bank.slot[1].step[2].st.start);
    /* END: последняя струна шага 4 (вверх) вниз на 30 px = −15 */
    pt = g_bank.slot[1];
    note_at(&pt, 3, -1, &px, &py);
    same_as_cell(x, px, py, 0, -30, 3, 7, -30, -1, 0, "END");
    CHECK(g_bank.slot[1].step[3].st.end == pt.step[3].st.end - 15 && g_bank.slot[1].step[5].st.end == pt.step[5].st.end - 15,
          "END −15 у ударов вверх: %g", g_bank.slot[1].step[3].st.end);
    /* середина шага 1: вверх-вниз — SHAPE, влево-вправо — TIME (последняя нота за мышью: % окна на 1 px), одной
     * протяжкой */
    pt = g_bank.slot[1];
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    int mx = (px + qx) / 2, my = 52 + 18 * 2 + 9;
    same_as_cell(x, mx, my, 0, 25, 1, 7, 25, -1, 0, "SHAPE");
    CHECK(g_bank.slot[1].step[0].st.shape == pt.step[0].st.shape + 25 && g_bank.slot[1].step[0].st.time == pt.step[0].st.time,
          "SHAPE +25, TIME тот же: %g %g", g_bank.slot[1].step[0].st.shape, g_bank.slot[1].step[0].st.time);
    pt = g_bank.slot[1];
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    mx = (px + qx) / 2;
    int tdy = time_cell_dy(pt.len, 10);
    same_as_cell(x, mx, my, 10, 0, 0, 7, tdy, -1, 0, "TIME");
    CHECK(g_bank.slot[1].step[0].st.time == pt.step[0].st.time + tdy * 0.5 && g_bank.slot[1].step[6].st.time == pt.step[6].st.time + tdy * 0.5 &&
          g_bank.slot[1].step[0].st.shape == pt.step[0].st.shape && tdy > 0, "TIME +%g %% у ударов вниз, SHAPE тот же: %g",
          tdy * 0.5, g_bank.slot[1].step[0].st.time);
    pt = g_bank.slot[1];
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    mx = (px + qx) / 2;
    same_as_cell(x, mx, my, -4, -10, 1, 7, -10, 0, time_cell_dy(pt.len, -4), "SHAPE и TIME вместе");
    /* кадр во время протяжки: подвал — оба значения, ячейки в рамке */
    pt = g_bank.slot[1];
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    mx = (px + qx) / 2;
    down(x, mx, my, 0); move(x, mx + 30, my - 20, MK_LBUTTON);
    grab(x); save_bmp("window-lane-drag");
    CHECK(pix(x, cell_box(0, 7).x, 174) == 0xF0A040 && pix(x, cell_box(1, 7).x, 174) == 0xF0A040, "рамки TIME и SHAPE при протяжке");
    up(x, mx + 30, my - 20);
    /* двойной щелчок по середине — SHAPE и TIME по умолчанию (у всех ударов вниз — тем же сдвигом) */
    read_state(x); pt = g_bank.slot[1];
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    mx = (px + qx) / 2;
    dblclick(x, mx, my);
    read_state(x);
    strum_step dd = strum_step_default(STRUM_STEP_D);
    CHECK(g_bank.slot[1].step[0].st.time == 100 && g_bank.slot[1].step[0].st.shape == 80 && dd.st.time == 100 && dd.st.shape == 80,
          "двойной щелчок: TIME %g SHAPE %g (весь шаг, 80)", g_bank.slot[1].step[0].st.time, g_bank.slot[1].step[0].st.shape);
    /* пауза: только выбор */
    snap(x);
    drag_xy(x, 52 + 404 / 8 + 20, 90, 10, 20);
    static strum_bank keep; keep = g_bank;          /* банк снимка */
    read_state(x);
    CHECK(g_view.sel == 1 && !memcmp(&keep, &g_bank, sizeof keep), "пауза: протяжка только выбирает шаг");
    /* LINK OFF: только свой удар */
    click(x, 52 + 2, 100, 0);                       /* шаг 1: у паузы ячеек нет */
    click(x, cx(cell_box(6, 7)), cy(cell_box(6, 7)), 0);
    read_state(x); pt = g_bank.slot[1];
    note_at(&pt, 6, 0, &px, &py);
    drag_xy(x, px, py, 0, 40);
    read_state(x);
    CHECK(g_bank.slot[1].step[6].st.start == fmin(127, pt.step[6].st.start + 20) && g_bank.slot[1].step[0].st.start == pt.step[0].st.start,
          "LINK OFF: только шаг 7: %g %g", g_bank.slot[1].step[6].st.start, g_bank.slot[1].step[0].st.start);
    click(x, cx(cell_box(6, 7)), cy(cell_box(6, 7)), 0);
    /* TIME 0: все струны на одной вертикали, середина между первой и последней — всё ещё TIME */
    click(x, 52 + 2, 100, 0);                       /* шаг 1 */
    rclick(x, cx(cell_box(0, 7)), cy(cell_box(0, 7))); keys(x, "0"); key_code(x, 2);
    read_state(x); pt = g_bank.slot[1];
    CHECK(pt.step[0].st.time == 0, "TIME 0");
    note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
    CHECK(px == qx, "при TIME 0 струны на одной вертикали: %d %d", px, qx);
    drag_xy(x, px, 52 + 18 * 2 + 9, 13, 0);
    read_state(x);
    CHECK(g_bank.slot[1].step[0].st.time == time_cell_dy(pt.len, 13) * 0.5 && g_bank.slot[1].step[0].st.time > 25,
          "TIME 0 → %g %% с ленты", g_bank.slot[1].step[0].st.time);
    dblclick(x, px, 52 + 18 * 2 + 9);
    /* Swing 100, TIME 100: конец удара шага 1 рисуется в колонке шага 2 — мышь там правит END шага 1 */
    click(x, cx(cell_box(6, 7)), cy(cell_box(6, 7)), 0);   /* LINK OFF: TIME 100 только шагу 1 */
    rclick(x, cx(cell_box(0, 7)), cy(cell_box(0, 7))); keys(x, "100"); key_code(x, 2);
    click(x, cx(cell_box(6, 7)), cy(cell_box(6, 7)), 0);
    push_param(STRUM_P_SWING, 100); push_param(STRUM_P_DIVISION, 3);   /* 1/8: удар длиннее колонки */
    process(x->p, 64);
    timer(x);
    {
        read_state(x); pt = g_bank.slot[1];
        double step = strum_division_loop(3) / 2, sw = 404.0 / pt.len, u = (sw - 5) / step;
        int str[6]; double off[6], nl; float vel[6];
        int m = strum_step_layout(&pt.step[0], 6, 0.002, 0.95 * (step + step / 3), step, NULL, NULL, str, off, vel, &nl);
        int lx = 52 + 2 + (int)lround(off[m - 1] * u) + 1, ly = 52 + 18 * str[m - 1];
        CHECK(lx >= 52 + (int)lround(sw), "последняя нота в колонке шага 2: x %d", lx);
        drag_xy(x, lx, ly, 0, -10);
        read_state(x);
        CHECK(g_view.sel == 0 && g_bank.slot[1].step[0].st.end == pt.step[0].st.end - 5 && g_bank.slot[1].step[0].st.time == 100,
              "swing: END шага 1 %g, выбран шаг %d", g_bank.slot[1].step[0].st.end, g_view.sel + 1);
    }
    push_param(STRUM_P_SWING, 0); push_param(STRUM_P_DIVISION, 2);
    process(x->p, 64);
    timer(x);
    /* глушение (слот 3, шаг 3): вся ширина шага — VEL */
    click(x, 164 + 36 + 8, 12, 0);
    process(x->p, 64);
    timer(x);
    int xs = 52 + 2 * 404 / 8 + 30;
    click(x, xs, 70, 0);
    same_as_cell(x, xs, 70, 0, 16, 0, 3, 16, -1, 0, "VEL глушения");
    /* столбик по центру струны, HUM T шириной */
    click(x, 164 + 18 + 8, 12, 0);
    push_param(STRUM_P_HUM_T, 10);
    process(x->p, 64);
    timer(x);
    grab(x); save_bmp("window-lane-center");
    read_state(x); pt = g_bank.slot[1];
    int str[6]; double off[6], nl; float vel[6];
    double step = strum_division_loop(2) / 2, sw = 404.0 / pt.len, u = (sw - 5) / step;
    strum_step_layout(&pt.step[0], 6, 0.002, 0.95 * step, step, NULL, NULL, str, off, vel, &nl);
    double wpx = 0.95 * step * u;
    int bx = 52 + 2 + (int)lround(off[0] * u), by = 52 + 18 * str[0], h = 2 + (int)lround(vel[0] / 127.0 * 13), hw = (int)lround(0.10 * wpx);
    CHECK(pix(x, bx + 1, by - h / 2) == 0xB07830 && pix(x, bx + 1, by - h / 2 + h - 1) == 0xB07830 &&
          pix(x, bx + 1, by - h / 2 - 1) != 0xB07830 && pix(x, bx + 1, by - h / 2 + h) != 0xB07830,
          "столбик ±h/2 от струны: h %d", h);
    /* первая струна стоит на старте удара: разброс раньше старта не уходит — слева плашка обрезана началом окна */
    CHECK(hw >= 1 && pix(x, bx + 1 + hw, by) == 0x5A3C18 && pix(x, bx - 1, by) != 0x5A3C18,
          "HUM T 10 %%: ширина +%d px, слева — от старта удара", hw);
    push_param(STRUM_P_HUM_T, 20);                      /* разброс не залезает в соседний удар */
    click(x, 52 + 2, 100, 0);                           /* шаг 1: TIME 100 — последняя струна на краю окна */
    rclick(x, cx(cell_box(0, 7)), cy(cell_box(0, 7))); keys(x, "100"); key_code(x, 2);
    process(x->p, 64);
    timer(x);
    grab(x);
    read_state(x); pt = g_bank.slot[1];
    strum_step_layout(&pt.step[0], 6, 0.002, 0.95 * step, step, NULL, NULL, str, off, vel, &nl);
    int lx = 52 + 2 + (int)lround(off[5] * u), ly = 52 + 18 * str[5], wend = 52 + 2 + (int)lround(wpx) + 3;
    int hw20 = (int)lround(0.20 * wpx);
    CHECK(lx + 2 + hw20 > wend && pix(x, lx - 1, ly) == 0x5A3C18 && pix(x, wend, ly) != 0x5A3C18,
          "HUM T 20 %%: ±%d px обрезан концом окна шага 1 (x %d): %06x", hw20, wend, pix(x, wend, ly));
    push_param(STRUM_P_HUM_T, 0);
    process(x->p, 64);
    click(x, 164 + 8, 12, 0);
    process(x->p, 64);
}

/* Этап 20: перебор. Кнопка порядка (33, 25, 17×9, значок 1-2-3) над именами струн; с ней на ленте окошки 11×11 с номером по центру
 * колонки шага на струне; протяжка 8 px = 1, колесо ±1, двойной щелчок — номер по умолчанию. Без неё: номер 0 —
 * крестик 5×5 #9A9086 в начале удара, изменённый порядок — номер справа сверху от ноты. Слот 1: шаг 1 вниз
 * (колонка 52…253, окошки x 153), шаг 2 вверх. */
static void t_order(inst *x)
{
    printf("19. перебор: номера порядка\n");
    click(x, 164 + 8, 12, 0);                           /* слот 1 */
    process(x->p, 64);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].type == STRUM_STEP_D && g_bank.slot[0].step[0].str == STRUM_STR_ALL && !g_bank.slot[0].step[0].pick,
          "слот 1, шаг 1: вниз по всем, номера не тронуты");
    grab(x);
    CHECK(pix(x, 19, 26) == 0x201D1A && pix(x, 21, 29) == 0x9A9086 && pix(x, 55, 70) != 0x9A9086, "кнопка порядка выкл, значок #9A9086; у шага вниз по всем крестиков нет");
    save_bmp("window-order-before");
    click(x, 25, 32, 0);
    grab(x);
    CHECK(pix(x, 19, 26) == 0xECE4D8 && pix(x, 21, 29) == 0x121110 && pix(x, 29, 31) == 0x121110 && pix(x, 34, 26) != 0xECE4D8,
          "кнопка порядка вкл: заливка, значок цветом фона (1 — x 21, 3 — x 29): %06x", pix(x, 19, 26));
    /* этап 22: три кнопки угла в ряд 16×16 (6 / 12 x 1, порядок x 18, Legato x 35; y 25…40) */
    CHECK(pix(x, 18, 25) == 0xECE4D8 && pix(x, 33, 40) == 0xECE4D8 && pix(x, 34, 40) != 0xECE4D8 && pix(x, 33, 41) != 0xECE4D8 &&
          pix(x, 17, 25) != 0xECE4D8 && pix(x, 35, 25) == 0x201D1A && pix(x, 50, 40) == 0x201D1A && pix(x, 51, 40) != 0x201D1A,
          "кнопка порядка 16×16 между 6 / 12 и Legato: %06x %06x", pix(x, 33, 40), pix(x, 35, 25));
    /* области нажатия без дыр: x 34 и x 18 — кнопка порядка */
    click(x, 34, 44, 0); grab(x);
    CHECK(pix(x, 19, 26) == 0x201D1A, "x 34 — кнопка порядка (выключилась)");
    click(x, 18, 24, 0); grab(x);
    CHECK(pix(x, 19, 26) == 0xECE4D8, "x 18 — кнопка порядка (включилась)");
    save_bmp("window-corner-buttons");
    CHECK(pix(x, 148, 47) == 0x201D1A && pix(x, 158, 57) == 0x201D1A && pix(x, 147, 52) != 0x201D1A,
          "окошко 11×11 на струне 6 шага 1: %06x %06x", pix(x, 148, 47), pix(x, 158, 57));
    CHECK(pix(x, 351, 138) == 0x201D1A, "окошко шага 2 (вверх) на струне 1: %06x", pix(x, 351, 138));
    bool bars = true;                                   /* в режиме правки столбиков нет: на струне 6 шага 1 у x 54 */
    for (int y = 45; y < 60; ++y) if (pix(x, 55, y) == 0xF0A040 || pix(x, 55, y) == 0xB07830) bars = false;
    CHECK(bars, "столбиков силы в режиме правки нет");
    /* «бас, 3, 2, 1»: 1 2 3 4 5 6 → 1 0 0 2 3 4. Протяжка вниз 16 px = −2, колесо */
    drag(x, 153, 70, -16);
    read_state(x);
    CHECK(g_bank.slot[0].step[0].pick == 1 && g_bank.slot[0].step[0].ord[1] == 0 && g_bank.slot[0].step[0].ord[5] == 6,
          "протяжка: струна 5 → 0, остальные по умолчанию записаны: %d", g_bank.slot[0].step[0].ord[1]);
    wheel(x, 153, 88, -3);
    drag(x, 153, 106, -16);
    wheel(x, 153, 124, -2);
    wheel(x, 153, 142, -1); wheel(x, 153, 142, -1);
    read_state(x);
    const strum_step *sp = &g_bank.slot[0].step[0];
    CHECK(sp->ord[0] == 1 && sp->ord[1] == 0 && sp->ord[2] == 0 && sp->ord[3] == 2 && sp->ord[4] == 3 && sp->ord[5] == 4,
          "номера 1 0 0 2 3 4: %d %d %d %d %d %d", sp->ord[0], sp->ord[1], sp->ord[2], sp->ord[3], sp->ord[4], sp->ord[5]);
    wheel(x, 153, 52, -3);                              /* у края: 1 − 3 → 0 */
    read_state(x);
    CHECK(g_bank.slot[0].step[0].ord[0] == 0, "колесо: не меньше 0");
    wheel(x, 153, 52, 1);
    dblclick(x, 153, 142);                              /* двойной щелчок: струна 1 → 6 (по умолчанию для вниз) */
    read_state(x);
    CHECK(g_bank.slot[0].step[0].ord[5] == 6 && g_bank.slot[0].step[0].pick, "двойной щелчок: номер по умолчанию 6");
    drag(x, 153, 142, -16);
    read_state(x);
    int str[6]; double off[6], nl; float vel[6];
    int m = strum_step_layout(&g_bank.slot[0].step[0], 6, 0.002, 0.475, 0.5, NULL, NULL, str, off, vel, &nl);
    CHECK(m == 4 && str[0] == 0 && str[1] == 3 && str[2] == 4 && str[3] == 5, "ядро играет бас, 3, 2, 1: m %d", m);
    grab(x);
    CHECK(pix(x, 153, 70) == 0x5C554D && pix(x, 148, 65) != 0x4A443D, "номер 0 в окошке — крестик без рамки (этап 22): %06x", pix(x, 153, 70));
    save_bmp("window-order-edit");
    /* обычный режим: крестики у струн 5 и 4, номера на столбиках */
    click(x, 25, 32, 0);
    move(x, 470, 230, 0);
    grab(x);
    CHECK(pix(x, 19, 26) == 0x201D1A, "кнопка порядка выкл");
    CHECK(pix(x, 55, 70) == 0x9A9086 && pix(x, 55, 88) == 0x9A9086 && pix(x, 53, 68) == 0x9A9086 && pix(x, 55, 52) != 0x9A9086,
          "крестик 5×5 у струн с номером 0: %06x %06x", pix(x, 55, 70), pix(x, 55, 88));
    strum_step_layout(&g_bank.slot[0].step[0], 6, 0.002, 0.95 * 0.5, 0.5, NULL, NULL, str, off, vel, &nl);
    int lab = 0;                                        /* подпись струны 6 (номер 1): справа сверху от столбика */
    for (int yy = 43; yy < 50; ++yy) for (int xx = 58; xx < 63; ++xx) lab += pix(x, xx, yy) == 0xECE4D8;
    CHECK(lab >= 3, "номер 1 над нотой баса (выбранный шаг — #ECE4D8): %d px", lab);
    lab = 0;                                            /* у шага 2 (номера не тронуты) подписей нет */
    for (int yy = 34; yy < 150; ++yy) for (int xx = 262; xx < 450; ++xx) lab += pix(x, xx, yy) == 0x9A9086 || pix(x, xx, yy) == 0xECE4D8;
    CHECK(lab == 0, "у шага с порядком по умолчанию номеров нет: %d px", lab);
    save_bmp("window-order-labels");
    /* назад к умолчанию: двойные щелчки — pick снова 0 */
    click(x, 25, 32, 0);
    for (int i = 0; i < 6; ++i) dblclick(x, 153, 52 + 18 * i);
    read_state(x);
    CHECK(!g_bank.slot[0].step[0].pick, "все номера по умолчанию — порядок снова «не тронут»");
    wheel(x, 153, 142, 1);                              /* струна 1 шага вниз — номер 6: колесо вверх не двигает */
    read_state(x);
    CHECK(!g_bank.slot[0].step[0].pick && g_bank.slot[0].step[1].str == STRUM_STR_HIGH, "колесо у 6: не больше 6");
    click(x, 25, 32, 0);
    process(x->p, 64);
}

/* ---------- VST3: клавиши ввода числа через onKeyDown обёртки (patches/clap-wrapper/gui-key.patch) ----------
 * Live отдаёт клавиши виду плагина только через IPlugView::onKeyDown. Сборка без патча обёртки (third_party без
 * gui-key.patch) молча отвечает «не моё» — так было в Live после этапа 9. Тест грузит настоящий STRUM.vst3 и зовёт
 * onKeyDown как хост: интерфейсы VST3 из C — таблицы методов по номерам (pluginterfaces: funknown.h, ipluginbase.h,
 * ivsteditcontroller.h, iplugview.h). Значение, которое ставит ввод, проверено выше (t_entry, сторона плагина). */
typedef int32_t tresult;
#define VT(o, i) ((*(void ***)(o))[i])
static tresult __stdcall ctx_qi(void *self, const char *iid, void **obj) { (void)self; (void)iid; *obj = NULL; return (tresult)0x80004002L; }
static uint32_t __stdcall ctx_ref(void *self) { (void)self; return 1; }
static void *ctx_vt[3] = { (void *)ctx_qi, (void *)ctx_ref, (void *)ctx_ref };
static struct { void **vt; } g_ctx = { ctx_vt };
/* IID IEditController DCD7BBE3-7742448D-A874AACC-979C759E в порядке байтов COM (Windows) */
static const char k_iid_ec[16] = { (char)0xE3, (char)0xBB, (char)0xD7, (char)0xDC, 0x42, 0x77, (char)0x8D, 0x44,
                                   (char)0xA8, 0x74, (char)0xAA, (char)0xCC, (char)0x97, (char)0x9C, 0x75, (char)0x9E };
typedef struct { char cid[16]; int32_t card; char category[32]; char name[64]; } pclassinfo;

static void t_vst3_keys(const char *clap_path)
{
    printf("17. VST3: клавиши через onKeyDown\n");
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s", clap_path);
    char *dot = strrchr(path, '.');
    if (dot) strcpy(dot, ".vst3");
    HMODULE m = LoadLibraryA(path);
    CHECK(m != NULL, "нет %s", path);
    if (!m) return;
    typedef void *(__stdcall *getf)(void);
    getf gf = (getf)(void *)GetProcAddress(m, "GetPluginFactory");
    void *fac = gf ? gf() : NULL;
    CHECK(fac != NULL, "GetPluginFactory");
    if (!fac) return;
    int32_t n = ((int32_t(__stdcall *)(void *))VT(fac, 4))(fac);
    pclassinfo ci; int found = -1;
    for (int32_t i = 0; i < n && found < 0; ++i)
        if (((tresult(__stdcall *)(void *, int32_t, pclassinfo *))VT(fac, 5))(fac, i, &ci) == 0 &&
            !strcmp(ci.category, "Audio Module Class")) found = i;
    CHECK(found >= 0, "класс Audio Module в фабрике");
    if (found < 0) return;
    void *ec = NULL;
    tresult r = ((tresult(__stdcall *)(void *, const char *, const char *, void **))VT(fac, 6))(fac, ci.cid, k_iid_ec, &ec);
    CHECK(r == 0 && ec, "createInstance IEditController: %d", (int)r);
    if (!ec) return;
    CHECK(((tresult(__stdcall *)(void *, void *))VT(ec, 3))(ec, &g_ctx) == 0, "initialize");
    void *view = ((void *(__stdcall *)(void *, const char *))VT(ec, 17))(ec, "editor");
    CHECK(view != NULL, "createView");
    if (view) {
        HWND parent = make_parent();
        CHECK(((tresult(__stdcall *)(void *, void *, const char *))VT(view, 4))(view, parent, "HWND") == 0, "attached");
        pump();
        inst v;
        memset(&v, 0, sizeof v);
        v.wnd = FindWindowExA(parent, NULL, "STRUMWindow", NULL);
        CHECK(v.wnd != NULL, "окно STRUM в виде VST3");
        if (v.wnd) {
            RECT rc; GetClientRect(v.wnd, &rc);
            v.s = rc.right / W > 0 ? rc.right / W : 1;
            typedef tresult(__stdcall *keyf)(void *, uint16_t, int16_t, int16_t);
            keyf kd = (keyf)VT(view, 7);
            enum { K_BACK = 1, K_RETURN = 4, K_ESCAPE = 6 };   /* pluginterfaces/base/keycodes.h */
            CHECK(kd(view, '5', 0, 0) != 0, "без ввода клавиша остаётся хосту");
            box tb = cell_box(0, 7);
            rclick(&v, cx(tb), cy(tb));
            CHECK(kd(view, '1', 0, 0) == 0, "цифра '1' взята");
            CHECK(kd(view, '2', 0, 0) == 0, "цифра '2' взята");
            CHECK(kd(view, 0, K_BACK, 0) == 0, "Backspace взят");
            CHECK(kd(view, '7', 0, 0) == 0, "цифра '7' взята");
            CHECK(kd(view, 0, K_RETURN, 0) == 0, "Enter взят");
            CHECK(kd(view, '3', 0, 0) != 0, "после Enter клавиша снова хоста");
            rclick(&v, cx(tb), cy(tb));
            CHECK(kd(view, '9', 0, 0) == 0, "цифра в новом вводе");
            CHECK(kd(view, 0, K_ESCAPE, 0) == 0, "Esc взят");
            CHECK(kd(view, '9', 0, 0) != 0, "после Esc клавиша снова хоста");
        }
        ((tresult(__stdcall *)(void *))VT(view, 5))(view);                 /* removed */
        ((uint32_t(__stdcall *)(void *))VT(view, 2))(view);
        DestroyWindow(parent);
        pump();
    }
    ((tresult(__stdcall *)(void *))VT(ec, 4))(ec);                         /* terminate */
    ((uint32_t(__stdcall *)(void *))VT(ec, 2))(ec);
    ((uint32_t(__stdcall *)(void *))VT(fac, 2))(fac);
}

/* Этап 18: хост уничтожает окно (и плагин), пока открыто модальное окно выбора файла. Крючок «strum.test-dialog»
 * стоит на месте окна Windows и делает то, что мог бы хост во вложенном цикле. После возврата STRUM ничего не трогает:
 * файл не пишется, банк не грузится, mark_dirty нет. Повторный щелчок по дискете во время диалога не входит. */
typedef struct { void (*set)(bool (*fn)(void *, bool, wchar_t *, int), void *ctx); } dialog_ext;
enum { DLG_GUI, DLG_PLUGIN, DLG_REENTER };
typedef struct { int mode, calls; inst *x; const wchar_t *path; } dlg_ctx;
static bool dlg_hook(void *ctx, bool save, wchar_t *path, int cap)
{
    (void)save;
    dlg_ctx *c = ctx;
    c->calls++;
    if (c->mode == DLG_REENTER) click(c->x, 314 + 8, 12, 0);        /* дискета ещё раз, диалог открыт */
    if (c->mode == DLG_GUI || c->mode == DLG_PLUGIN) {
        c->x->gui->destroy(c->x->p);                                  /* хост закрыл окно устройства */
        pump();
    }
    if (c->mode == DLG_PLUGIN) c->x->p->destroy(c->x->p);            /* устройство удалено */
    _snwprintf(path, (size_t)cap, L"%ls", c->path);                  /* «пользователь выбрал файл» */
    return true;
}
static bool exists(const wchar_t *path) { FILE *f = _wfopen(path, L"rb"); if (f) fclose(f); return f != NULL; }
static void put_bank(const wchar_t *path, const uint8_t *b, size_t n) { FILE *f = _wfopen(path, L"wb"); fwrite(b, 1, n, f); fclose(f); }
static void reopen(inst *x)
{
    if (x->parent && IsWindow(x->parent)) DestroyWindow(x->parent);
    pump();
    CHECK(open_window(x, 1), "окно открылось снова");
}
static void t_dialog_destroy(void)
{
    printf("19. окно уничтожено во время диалога файла\n");
    const wchar_t *path = L"gui_test_dlg.tmp";
    static strum_bank bk, keep;
    bk = strum_factory_bank; bk.slot[0].len = 5;                      /* файл есть и не равен банку плагина */
    static uint8_t b[STRUM_STATE_BANK_FILE_BYTES];
    size_t n = strum_state_save_bank(&bk, b, sizeof b);
    inst x = open_inst(true);
    const dialog_ext *de = x.p->get_extension(x.p, "strum.test-dialog");
    CHECK(de != NULL, "тестовая сборка: есть strum.test-dialog");
    if (!de) { close_inst(&x); return; }
    dlg_ctx c = { DLG_REENTER, 0, &x, path };
    de->set(dlg_hook, &c);
    /* повторный вход: второй щелчок по дискете в диалог не входит, сохранение идёт как обычно */
    open_window(&x, 1);
    _wremove(path);
    click(&x, 314 + 8, 12, 0);
    CHECK(c.calls == 1, "щелчок во время диалога не открывает второй: %d", c.calls);
    CHECK(exists(path), "после диалога сохранено как обычно");
    /* окно закрыто во время «открыть»: банк не тронут, mark_dirty нет */
    put_bank(path, b, n);
    CHECK(read_state(&x), "state");
    keep = g_bank;
    int d0 = g_dirty;
    c.mode = DLG_GUI; c.calls = 0;
    HWND w = x.wnd;
    click(&x, 332 + 8, 12, 0);
    CHECK(c.calls == 1 && !IsWindow(w), "окно уничтожено во время диалога");
    CHECK(read_state(&x) && !memcmp(&g_bank, &keep, sizeof keep) && g_dirty == d0,
          "окно закрыто во время «открыть»: банк не загружен, mark_dirty %d", g_dirty - d0);
    /* окно закрыто во время «сохранить»: файл не записан */
    reopen(&x);
    c.mode = DLG_GUI; c.calls = 0;
    _wremove(path);
    click(&x, 314 + 8, 12, 0);
    CHECK(c.calls == 1 && !exists(path), "окно закрыто во время «сохранить»: файл не записан");
    /* плагин удалён во время «сохранить» и «открыть»: STRUM не трогает ни окно, ни банк */
    reopen(&x);
    c.mode = DLG_PLUGIN; c.calls = 0;
    d0 = g_dirty;
    click(&x, 314 + 8, 12, 0);
    CHECK(c.calls == 1 && !exists(path) && g_dirty == d0, "плагин удалён во время «сохранить»: файла нет, mark_dirty %d", g_dirty - d0);
    if (IsWindow(x.parent)) DestroyWindow(x.parent);
    put_bank(path, b, n);
    x = open_inst(true);
    open_window(&x, 1);
    c.mode = DLG_PLUGIN; c.calls = 0;
    d0 = g_dirty;
    click(&x, 332 + 8, 12, 0);
    CHECK(c.calls == 1 && g_dirty == d0, "плагин удалён во время «открыть»: не упали, mark_dirty %d", g_dirty - d0);
    if (IsWindow(x.parent)) DestroyWindow(x.parent);
    de->set(NULL, NULL);
    /* после всего: новый плагин, окно, дискета через STRUM_TEST_BANKFILE */
    x = open_inst(true);
    CHECK(open_window(&x, 1), "новый плагин после удаления — окно есть");
    SetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", path);
    _wremove(path);
    click(&x, 314 + 8, 12, 0);
    CHECK(exists(path), "дискета снова пишет файл");
    SetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", NULL);
    close_inst(&x);
    _wremove(path);
}

/* Этап 18: переменная STRUM_TEST_BANKFILE и крючок диалога — только в тестовой сборке. */
static bool file_has(const char *path, const char *ascii, bool wide)
{
    FILE *f = fopen(path, "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *d = malloc((size_t)n); bool got = d && fread(d, 1, (size_t)n, f) == (size_t)n; fclose(f);
    char pat[64]; size_t m = 0;
    for (const char *q = ascii; *q; ++q) { pat[m++] = *q; if (wide) pat[m++] = 0; }
    bool hit = false;
    for (long i = 0; got && !hit && i + (long)m <= n; ++i) hit = !memcmp(d + i, pat, m);
    free(d);
    return hit;
}
static void t_release_clean(const char *test_path, const char *rel_clap)
{
    printf("20. рабочая сборка без тестовых крючков\n");
    char rel_vst3[MAX_PATH];
    snprintf(rel_vst3, sizeof rel_vst3, "%s", rel_clap);
    char *dot = strrchr(rel_vst3, '.'); if (dot) strcpy(dot, ".vst3");
    CHECK(file_has(test_path, "STRUM_TEST_BANKFILE", true), "тестовая сборка читает STRUM_TEST_BANKFILE");
    CHECK(file_has(test_path, "strum.test-dialog", false), "тестовая сборка: strum.test-dialog");
    const char *rel[2] = { rel_clap, rel_vst3 };
    for (int i = 0; i < 2; ++i) {
        FILE *f = fopen(rel[i], "rb");
        CHECK(f != NULL, "нет %s", rel[i]);
        if (!f) continue;
        fclose(f);
        CHECK(!file_has(rel[i], "STRUM_TEST_BANKFILE", true), "%s: без STRUM_TEST_BANKFILE", rel[i]);
        CHECK(!file_has(rel[i], "strum.test-dialog", false), "%s: без strum.test-dialog", rel[i]);
    }
}

/* ---------- кадры для README (этап 26): gui_test.exe --readme <папка> [STRUM_test.clap] ----------
 * Не тест: окно в масштабе 2 играет и правится мышью, кадры — BMP в папку, положение курсора (логические пиксели) —
 * в cursor.txt. GIF и PNG из них собирает tools/make_readme_images.py. */
static FILE *g_cur;
static int g_mx = 470, g_my = 230;                 /* курсор мыши в кадре; < 0 — без курсора */
static void shot(inst *x, const char *fmt, int n)
{
    char name[64];
    snprintf(name, sizeof name, fmt, n);
    timer(x);
    if (g_mx >= 0) move(x, g_mx, g_my, 0);
    grab(x);
    save_bmp(name);
    if (g_cur) fprintf(g_cur, "%s %d %d\n", name, g_mx, g_my);
}
#define RM_FRAME 3200                              /* 15 кадров в секунду при 48 кГц */
static long long g_rt;                             /* «сейчас» кадров */
static int g_dt = RM_FRAME;                        /* шаг времени на кадр; меньше — замедленная съёмка */
static void tick(inst *x)                          /* кадр вперёд по времени: ядро играет, окно смотрит в g_rt */
{
    g_rt += g_dt;
    live_until(x, g_rt);
    x->now->set(x->p, (double)g_rt);
}
static void glide(inst *x, int tx, int ty, int n, const char *fmt, int *f)   /* курсор едет к (tx, ty) за n кадров */
{
    int sx = g_mx, sy = g_my;
    for (int i = 1; i <= n; ++i) { g_mx = sx + (tx - sx) * i / n; g_my = sy + (ty - sy) * i / n; tick(x); shot(x, fmt, (*f)++); }
}
static void hold(inst *x, int n, const char *fmt, int *f) { for (int i = 0; i < n; ++i) { tick(x); shot(x, fmt, (*f)++); } }
static void film_drag(inst *x, int x0, int y0, int dx, int dy, int n, const char *fmt, int *f)   /* протяжка по кадрам */
{
    down(x, x0, y0, 0);
    for (int i = 1; i <= n; ++i) {
        g_mx = x0 + dx * i / n; g_my = y0 + dy * i / n;
        move(x, g_mx, g_my, MK_LBUTTON);
        tick(x); timer(x); grab(x);
        char name[64]; snprintf(name, sizeof name, fmt, (*f)++); save_bmp(name);
        fprintf(g_cur, "%s %d %d\n", name, g_mx, g_my);
    }
    up(x, g_mx, g_my);
}

static void readme_shots(void)
{
    inst y = open_inst(true);
    if (!open_window(&y, 2) || !y.now) { printf("окно не открылось\n"); return; }
    char cp[1024];
    snprintf(cp, sizeof cp, "%s\\cursor.txt", g_dir);
    g_cur = fopen(cp, "w");
    static const int G6[6] = { 43, 47, 50, 55, 59, 67 };   /* G мажор, 6 струн */
    g_tempo = 120; g_core = 0; reset_out();
    push_param(STRUM_P_DIVISION, 2); push_param(STRUM_P_SLOT, 2);          /* 1/4, слот 3: D U X U D U X U — на 1/8 бой мелькает */
    live_block(&y, 256);
    for (int k = 7; k >= 0; --k) {                  /* TIME всех шагов 70 %: удар шире, порядок струн виден; выбран шаг 1 */
        click(&y, 52 + k * 404 / 8 + 4, 100, 0);
        rclick(&y, cx(cell_box(0, 7)), cy(cell_box(0, 7)));
        keys(&y, "70"); key_code(&y, 2);
    }
    live_block(&y, 256);
    for (int i = 0; i < 6; ++i) push_note(true, 0, G6[i]);
    long long t0 = g_core;
    int f = 0;
    g_mx = -1;
    g_dt = RM_FRAME / 3;                            /* замедление в 3 раза: удар по струнам виден по одной */
    g_rt = t0 - g_dt + 1;
    hold(&y, 180, "play_%03d", &f);                 /* 8 шагов по 1/4 = 4 с, в GIF 12 с; GIF замыкается */
    g_dt = RM_FRAME;
    y.now->set(y.p, (double)(t0 + 4 * 24000 + 5200));   /* шапка: середина удара вниз, шаг 5 */
    shot(&y, "hero", 0);
    for (int i = 0; i < 6; ++i) push_note(false, 0, G6[i]);
    g_mx = 470; g_my = 230;
    for (int i = 0; i < 40; ++i) tick(&y);         /* отзвучало: имена — последний аккорд */
    /* перебор: номера протяжкой, слот 1 шаг 1 */
    click(&y, 164 + 8, 12, 0);
    tick(&y);
    rclick(&y, cx(cell_box(0, 7)), cy(cell_box(0, 7)));   /* TIME шага 1 = 90 %: перебор на весь шаг */
    keys(&y, "90"); key_code(&y, 2);
    for (int i = 0; i < 3; ++i) click(&y, 52 + 404 / 2 + 4, 30, 0);    /* значок шага 2: выбор, вверх → глушение → пауза: виден только перебор */
    click(&y, 52 + 4, 100, 0);                      /* снова шаг 1 */
    tick(&y);
    for (int i = 0; i < 6; ++i) push_note(true, 0, G6[i]);   /* перебор, Legato и слоты — во время боя */
    g_dt = RM_FRAME / 2;                            /* замедление в 2 раза */
    f = 0;
    g_mx = 200; g_my = 120;
    hold(&y, 12, "order_%03d", &f);
    glide(&y, 25, 32, 4, "order_%03d", &f);
    click(&y, 25, 32, 0);
    hold(&y, 6, "order_%03d", &f);
    static const int rows[5] = { 1, 2, 3, 4, 5 }, dys[5] = { 16, -8, 16, 0, 24 };    /* 8 px на номер, вниз — меньше: 1 2 3 4 5 6 → 1 0 4 2 5 3 */
    for (int r = 0; r < 5; ++r) {
        if (!dys[r]) continue;
        int ry = 52 + 18 * rows[r], sg = dys[r] > 0 ? 1 : -1;
        glide(&y, 153, ry, 3, "order_%03d", &f);
        down(&y, 153, ry, 0);
        for (int d = 4; d <= dys[r] * sg; d += 4) {
            g_my = ry + d * sg;
            move(&y, 153, g_my, MK_LBUTTON);
            tick(&y);
            g_mx = -2;                              /* shot без move: протяжка уже отправлена */
            timer(&y); grab(&y);
            char name[64]; snprintf(name, sizeof name, "order_%03d", f++); save_bmp(name);
            fprintf(g_cur, "%s %d %d\n", name, 153, g_my);
            g_mx = 153;
        }
        up(&y, 153, g_my);
        hold(&y, 2, "order_%03d", &f);
    }
    glide(&y, 25, 32, 4, "order_%03d", &f);
    click(&y, 25, 32, 0);
    hold(&y, 30, "order_%03d", &f);
    /* Legato: тот же шаг с перебором */
    f = 0;
    g_mx = 200; g_my = 120;
    hold(&y, 24, "legato_%03d", &f);
    glide(&y, 43, 33, 4, "legato_%03d", &f);
    click(&y, 43, 33, 0);
    hold(&y, 2, "legato_%03d", &f);
    glide(&y, 200, 120, 3, "legato_%03d", &f);
    hold(&y, 36, "legato_%03d", &f);
    click(&y, 43, 33, 0);
    /* смена слота на ходу: 1 … 8, после перебора (слот 1 играет перебор); TIME 70 % у ударов всех слотов */
    for (int sl = 0; sl < 8; ++sl) {
        click(&y, 164 + 18 * sl + 8, 12, 0);
        read_state(&y);
        strum_pattern sp = g_bank.slot[sl];
        for (int k = sp.len - 1; k >= 0; --k) {     /* выбор с конца: щелчок по уже выбранному шагу сменил бы тип */
            if (sp.step[k].type != STRUM_STEP_D && sp.step[k].type != STRUM_STEP_U) continue;
            click(&y, 52 + k * 404 / sp.len + 4, 100, 0);
            rclick(&y, cx(cell_box(0, 7)), cy(cell_box(0, 7)));
            keys(&y, "70"); key_code(&y, 2);
        }
    }
    g_mx = 400; g_my = 60;
    click(&y, 164 + 18 * 7 + 8, 12, 0);
    f = 0;
    for (int s = 0; s < 8; ++s) {
        glide(&y, 164 + 18 * s + 8, 12, 4, "slots_%03d", &f);
        click(&y, 164 + 18 * s + 8, 12, 0);
        hold(&y, 24, "slots_%03d", &f);             /* ~2 шага 1/4 на слот, в GIF ~2 с */
    }
    for (int i = 0; i < 6; ++i) push_note(false, 0, G6[i]);
    g_dt = RM_FRAME;
    for (int i = 0; i < 40; ++i) tick(&y);
    /* генератор: MODE SCALE, до мажор — клавиши C D E F G A дают C Dm Em F G Am */
    click(&y, 164 + 36 + 8, 12, 0);                 /* слот 3: TIME 70 %, перебор струн виден */
    g_dt = RM_FRAME / 2;                            /* замедление в 2 раза */
    f = 0;
    g_mx = 200; g_my = 120;
    hold(&y, 3, "chord_%03d", &f);
    glide(&y, k_tab_x[0], 160, 4, "chord_%03d", &f);
    click(&y, k_tab_x[0], 160, 0);
    push_param(STRUM_P_CHORD_MODE, 2);
    hold(&y, 4, "chord_%03d", &f);
    glide(&y, 470, 230, 3, "chord_%03d", &f);
    static const int keys6[6] = { 48, 50, 52, 53, 55, 57 };
    for (int k = 0; k < 6; ++k) {
        push_note(true, 0, keys6[k]);
        hold(&y, 30, "chord_%03d", &f);             /* 1 с боя: два удара 1/4, в GIF 2 с */
        push_note(false, 0, keys6[k]);
    }
    hold(&y, 6, "chord_%03d", &f);
    push_param(STRUM_P_CHORD_MODE, 0);
    g_dt = RM_FRAME;
    for (int i = 0; i < 40; ++i) tick(&y);
    /* FEEL: SWING протяжкой во время боя слота 3 — каждый второй шаг уезжает позже */
    click(&y, 164 + 36 + 8, 12, 0);                 /* слот 3, TIME 70 % */
    for (int i = 0; i < 6; ++i) push_note(true, 0, G6[i]);
    g_dt = RM_FRAME / 2;
    f = 0;
    g_mx = 200; g_my = 120;
    hold(&y, 3, "feel_%03d", &f);
    glide(&y, k_tab_x[2], 160, 4, "feel_%03d", &f);
    click(&y, k_tab_x[2], 160, 0);
    hold(&y, 12, "feel_%03d", &f);
    {
        box sb = cell_box(0, 7);
        glide(&y, cx(sb), cy(sb), 4, "feel_%03d", &f);
        film_drag(&y, cx(sb), cy(sb), 0, -132, 16, "feel_%03d", &f);   /* 2 px на 1 %: ~66 %, почти триоль */
        printf("readme: SWING %g\n", value(&y, STRUM_P_SWING));
    }
    glide(&y, 470, 230, 4, "feel_%03d", &f);
    hold(&y, 80, "feel_%03d", &f);
    g_dt = RM_FRAME;
    push_param(STRUM_P_SWING, 0);
    click(&y, k_tab_x[1], 160, 0);
    /* 12 струн и Thru: щелчок — включено, курсор отходит, щелчок — выключено; во время боя, замедление в 2 раза */
    click(&y, 164 + 18 + 8, 12, 0);
    for (int i = 0; i < 8; ++i) tick(&y);
    g_dt = RM_FRAME / 2;
    static const int tg[2][4] = { { 13, 33, 12, 45 }, { 30, 12, 58, 19 } };   /* значок, куда отойти курсору */
    static const char *const tn[2] = { "twelve_%03d", "thru_%03d" };
    for (int t = 0; t < 2; ++t) {
        f = 0;
        g_mx = 120; g_my = 80;
        hold(&y, 10, tn[t], &f);
        for (int k = 0; k < 2; ++k) {
            glide(&y, tg[t][0], tg[t][1], 6, tn[t], &f);
            click(&y, tg[t][0], tg[t][1], 0);
            hold(&y, 3, tn[t], &f);
            glide(&y, tg[t][2], tg[t][3], 3, tn[t], &f);
            hold(&y, k ? 10 : 24, tn[t], &f);
        }
    }
    g_dt = RM_FRAME;
    for (int i = 0; i < 6; ++i) push_note(false, 0, G6[i]);
    for (int i = 0; i < 40; ++i) tick(&y);
    /* лента: правка удара шага 1 слота 2 мышью — TIME, SHAPE, START, двойной щелчок; бой стоит */
    {
        strum_pattern pt; int px, py, qx, qy, my = 52 + 18 * 2 + 9;
        /* шаг 1 уже выбран (щелчок по выбранному сменил бы тип): TIME 20 %, узкий удар */
        rclick(&y, cx(cell_box(0, 7)), cy(cell_box(0, 7))); keys(&y, "20"); key_code(&y, 2);
        f = 0;
        g_mx = 300; g_my = 230;
        hold(&y, 6, "stroke_%03d", &f);
        read_state(&y); pt = g_bank.slot[1];
        note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
        glide(&y, (px + qx) / 2, my, 5, "stroke_%03d", &f);
        film_drag(&y, (px + qx) / 2, my, 20, 0, 10, "stroke_%03d", &f);          /* вправо — TIME шире */
        hold(&y, 6, "stroke_%03d", &f);
        read_state(&y); pt = g_bank.slot[1];
        note_at(&pt, 0, 0, &px, &py); note_at(&pt, 0, -1, &qx, &qy);
        glide(&y, (px + qx) / 2, my, 3, "stroke_%03d", &f);
        film_drag(&y, (px + qx) / 2, my, 0, -50, 12, "stroke_%03d", &f);         /* вверх — SHAPE */
        hold(&y, 6, "stroke_%03d", &f);
        read_state(&y); pt = g_bank.slot[1];
        note_at(&pt, 0, 0, &px, &py);
        glide(&y, px, py, 4, "stroke_%03d", &f);
        film_drag(&y, px, py, 0, 24, 8, "stroke_%03d", &f);                      /* первый столбик вниз — START тише */
        glide(&y, 300, 230, 4, "stroke_%03d", &f);
        hold(&y, 15, "stroke_%03d", &f);
    }
    /* громкость: слот 3 укорочен до 4 шагов, бой стоит — у ударов вниз START до 10 (нарастает от баса), у ударов
     * вверх END до 10 (затихает к басу); 2 px протяжки на единицу силы */
    {
        click(&y, 164 + 36 + 8, 12, 0);
        for (int i = 0; i < 4; ++i) click(&y, 461, 44, 0);   /* − : 8 → 4 шага, D U X U */
        tick(&y);
        strum_pattern pt; int px, py;
        f = 0;
        g_mx = 300; g_my = 230;
        hold(&y, 8, "vel_%03d", &f);
        read_state(&y); pt = g_bank.slot[2];
        note_at(&pt, 0, 0, &px, &py);               /* удар вниз: первая струна — START */
        glide(&y, px, py, 6, "vel_%03d", &f);
        film_drag(&y, px, py, 0, 2 * ((int)pt.step[0].st.start - 10), 24, "vel_%03d", &f);
        hold(&y, 20, "vel_%03d", &f);
        read_state(&y); pt = g_bank.slot[2];
        note_at(&pt, 1, -1, &px, &py);              /* удар вверх: последняя струна — END */
        glide(&y, px, py, 6, "vel_%03d", &f);
        film_drag(&y, px, py, 0, 2 * ((int)pt.step[1].st.end - 10), 24, "vel_%03d", &f);
        hold(&y, 24, "vel_%03d", &f);
        read_state(&y);
        printf("readme: D START %g, U END %g\n", g_bank.slot[2].step[0].st.start, g_bank.slot[2].step[1].st.end);
    }
    /* шаги: щелчки по значку меняют тип по кругу, − / + — длина рисунка; слот 8, бой стоит */
    {
        click(&y, 164 + 18 * 7 + 8, 12, 0);
        tick(&y);
        read_state(&y);
        int len = g_bank.slot[7].len;
        f = 0;
        g_mx = 300; g_my = 230;
        hold(&y, 8, "steps_%03d", &f);
        int ix = 52 + 404 / len + 404 / len / 2;    /* значок шага 2 */
        glide(&y, ix, 30, 6, "steps_%03d", &f);
        for (int i = 0; i < 5; ++i) {               /* выбор, затем тип: пауза → вниз → вверх → глушение → пауза */
            click(&y, ix, 30, 0);
            hold(&y, 12, "steps_%03d", &f);
        }
        glide(&y, 475, 44, 6, "steps_%03d", &f);
        for (int i = 0; i < 2; ++i) { click(&y, 475, 44, 0); hold(&y, 12, "steps_%03d", &f); }
        glide(&y, 461, 44, 4, "steps_%03d", &f);
        for (int i = 0; i < 2; ++i) { click(&y, 461, 44, 0); hold(&y, 12, "steps_%03d", &f); }
        glide(&y, 300, 230, 5, "steps_%03d", &f);
        hold(&y, 10, "steps_%03d", &f);
    }
    fclose(g_cur);
    close_inst(&y);
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "--readme")) {
        const char *tp = argc > 3 ? argv[3] : "build\\tests\\STRUM_test.clap";
        g_dir = argv[2];
        HMODULE m = LoadLibraryA(tp);
        if (!m) { printf("нет %s\n", tp); return 2; }
        const clap_plugin_entry_t *e = (const void *)GetProcAddress(m, "clap_entry");
        e->init(tp);
        g_f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
        g_d = g_f->get_plugin_descriptor(g_f, 0);
        readme_shots();
        e->deinit();
        return 0;
    }
    const char *path = argc > 1 ? argv[1] : "build\\tests\\STRUM_test.clap";
    g_dir = argc > 2 ? argv[2] : NULL;
    const char *rel = argc > 3 ? argv[3] : "build\\out\\STRUM.clap";
    HMODULE m = LoadLibraryA(path);
    if (!m) { printf("нет %s\n", path); return 2; }
    const clap_plugin_entry_t *e = (const void *)GetProcAddress(m, "clap_entry");
    e->init(path);
    g_f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
    g_d = g_f->get_plugin_descriptor(g_f, 0);

    t_size();
    inst x = open_inst(true);
    CHECK(open_window(&x, 1), "окно открылось");
    process(x.p, 64);
    t_frame(&x);
    t_header(&x);
    t_param_cells(&x);
    t_host_value(&x);
    t_stroke_edit(&x);
    t_link(&x);
    t_icons(&x);
    t_formula(&x);
    t_entry(&x);
    t_view(&x);
    t_lane(&x);
    t_order(&x);
    t_bankfile(&x);
    close_inst(&x);
    t_life();
    t_threads();
    t_inactive();
    t_live();
    t_vst3_keys(rel);
    t_dialog_destroy();
    t_release_clean(path, rel);

    e->deinit();
    printf("\ngui_test: %d проверок, %s\n", g_checks, g_fail ? "ЕСТЬ ОШИБКИ" : "всё прошло");
    if (g_fail) printf("ошибок: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
