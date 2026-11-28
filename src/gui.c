/* Окно STRUM (этап 8). Кадр рисуется в 1x в свой буфер и выводится одним StretchDIBits с целым множителем.
 * Раскладка и цвета — docs/design/ui-concept.md (разделы 2-7), устройство — docs/design/gui-tech.md (разделы 3-6).
 * Ячейки строятся из таблицы параметров: ячейка с id, которого нет в src/params.c, не рисуется. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "gui.h"
#include "bankfile.h"
#include "params.h"
#include "strum.h"
#include "font5x7.h"

#define W STRUM_GUI_W
#define H STRUM_GUI_H

/* ---------- цвета (ui-concept, раздел 7) ---------- */
#define C_BG     0x121110u
#define C_LANE   0x161412u
#define C_SELBG  0x1B1916u
#define C_CELL   0x201D1Au
#define C_LINE   0x2A2622u
#define C_RIM    0x4A443Du
#define C_STR    0x6B5F50u
#define C_DIM    0x5C554Du
#define C_LABEL  0x9A9086u
#define C_TEXT   0xECE4D8u
#define C_EDIT   0x0C0B0Au
#define C_ERR    0xE05040u
#define C_HEAD   0x8A8178u      /* курсор игры [11] */
#define C_LAST   0x7A7168u      /* последний аккорд [11] */
#define C_CALM   0xA89C8Eu      /* держимый аккорд [11] */
#define C_LIT    0xF2E6D0u      /* звучащая струна [11] */
enum { HI, MID, DK };
static const uint32_t k_dir[STRUM_STEP_TYPES][3] = {   /* вниз, вверх, глушение, пауза */
    { 0xF0A040u, 0xB07830u, 0x5A3C18u },
    { 0x50B8D8u, 0x3A88A0u, 0x1D4A5Au },
    { 0xD8CCBCu, 0x8A8178u, 0x3A3530u },
    { 0x5C554Du, 0x4A443Du, 0x2A2622u },
};
static const char *const k_dir_name[STRUM_STEP_TYPES] = { "DOWN", "UP", "MUTE", "REST" };

/* ---------- раскладка (ui-concept, раздел 2) ---------- */
#define LX 52
#define LW 404
#define LY 35            /* этап 20: шапка ленты тоньше (HDH 9), 7 px — ленте сверху; низ ленты 151 */
#define LH 117
#define TY 156
#define R1 174
#define FY 224
#define DVX 72
#define DVY 3
#define DVW 56
#define DVH 18
#define RELX 134
#define SLOTX 164
#define IOX 314          /* дискета; папка — IOX + 18 */
static const int k_thick[6] = { 3, 3, 2, 2, 1, 1 };
static int row_y(int i) { return 52 + 18 * i; }
static const char *const k_tab_name[STRUM_TABS] = { "CHORD", "STROKE", "FEEL" };

/* ---------- ячейки ---------- */
/* Ячейка правит одно из трёх: параметр хоста (жест), поле удара (правка банка), окно (LINK в VIEW). */
enum { CK_PARAM, CK_FIELD, CK_LINK };
typedef struct { int ck; int id; } cellref;      /* id: id параметра или STRUM_SF_* */

/* Будущие id (DECISIONS, 2026-11-21): Start этапа 6 — 19, генератор аккордов этапа 7 — 20-25. Пока их нет в
 * таблице параметров, их ячейки не рисуются; после влития этапов появятся сами. */
enum { ID_START = 19, ID_CHORD_MODE = 20, ID_CHORD_TYPE, ID_KEY, ID_SCALE, ID_VOICE, ID_VOICE_INPUT, ID_LOW_STRING = 30 };

/* Как ячейка параметра выглядит и правится: подпись, единица, шаг на 1 px, колесо (с Shift), квант значения.
 * id без строки здесь — подпись из имени параметра, шаги от диапазона. */
typedef struct { uint32_t id; const char *label, *unit; double ppx, wheel, wheel_shift, q; } pmeta;
static const pmeta k_pmeta[] = {
    { STRUM_P_CHORD_WINDOW, "WIN",    "MS", 0.5,  1,    10,   1    },
    { STRUM_P_GATE,         "GATE",   NULL, 0.01, 0.05, 0.25, 0.01 },
    { STRUM_P_CHORD_CHANGE, "CHANGE", NULL, 0, 0, 0, 0 },
    { STRUM_P_SWING,        "SWING",  "%",  0.5,  5,    50,   1    },
    { STRUM_P_HUM_T,        "HUM T",  "%",  0.1,  0.5,  5,    0.5  },
    { STRUM_P_HUM_V,        "HUM V",  NULL, 0.3,  1,    10,   1    },
    { STRUM_P_FOLLOW,       "FOLLOW", "%",  0.5,  5,    50,   1    },
    { ID_START,       "START", NULL, 0, 0, 0, 0 },
    { ID_CHORD_MODE,  "MODE",  NULL, 0, 0, 0, 0 },
    { ID_CHORD_TYPE,  "TYPE",  NULL, 0, 0, 0, 0 },
    { ID_KEY,         "KEY",   NULL, 0, 0, 0, 0 },
    { ID_SCALE,       "SCALE", NULL, 0, 0, 0, 0 },
    { ID_VOICE,       "VOICE", NULL, 0, 0, 0, 0 },
    { ID_VOICE_INPUT, "INPUT", NULL, 0, 0, 0, 0 },
    { ID_LOW_STRING,  "LOW",   NULL, 0, 0, 0, 0 },   /* этап 27: нижняя струна PWR, E или D */
};

/* Ячейки вкладок по порядку (ui-concept, раздел 3). */
static const uint32_t k_chord_ids[] = { ID_CHORD_MODE, ID_CHORD_TYPE, ID_KEY, ID_SCALE, ID_VOICE, ID_LOW_STRING,
                                        ID_VOICE_INPUT, STRUM_P_CHORD_CHANGE };
static const uint32_t k_feel_ids[] = { STRUM_P_SWING, STRUM_P_HUM_T, STRUM_P_HUM_V, ID_START, STRUM_P_GATE,
                                       STRUM_P_CHORD_WINDOW, STRUM_P_FOLLOW };

typedef struct { cellref r; int x, y, w, h; bool off; const char *label; } cellbox;
#define MAX_CELLS 8

/* ---------- элементы под мышью ---------- */
/* E_IO: 0 дискета, 1 папка; E_THRU — логотип; E_TWELVE — 6 / 12 струн; этап 20: E_ORDBTN — кнопка порядка (значок),
 * E_ORD — окошко номера: i — шаг, r.id — струна по высоте (r.ck CK_FIELD); этап 23: E_LEGATO — Legato (значок) */
enum { E_NONE, E_DIV, E_REL, E_SLOT, E_STEP, E_LEN, E_LANE, E_TAB, E_CELL, E_ITEM, E_LENLBL, E_IO, E_THRU, E_TWELVE,
       E_ORDBTN, E_ORD, E_LEGATO };
typedef struct { int kind, i; cellref r; } elem;

struct strum_gui {
    strum_gui_model m;
    HWND     wnd;
    int      s;               /* масштаб 1, 2, 3 */
    double   k_host;          /* масштаб от хоста, 0 — нет */
    bool     dirty, tracking, visible;
    bool     in_dialog;       /* открыто окно выбора файла (модальный цикл внутри bank_file) */
    bool     dead;            /* destroy пришёл во время диалога: free после возврата диалога (этап 18) */
    uint32_t px[W * H];
    elem     hover, last_down;
    bool     menu;
    struct {
        bool    on, begun, dirty_sent;
        elem    el;
        int     x0, y0, slot;        /* слот на начале протяжки: сменился (лента) — протяжка удара брошена */
        double  v0;
        double  base[STRUM_STEPS];   /* поле у всех шагов на начале протяжки (LINK) */
        int     sf2;                 /* лента: поле по горизонтали (TIME), 0 — нет (этап 9) */
        double  v02, base2[STRUM_STEPS];
        unsigned load_version;       /* state.load посреди протяжки: удар — бросить, параметр — закрыть END */
    } drag;
    struct { bool on; elem el; char text[8]; bool bad; HWND prev_focus; } entry;
    bool     order;           /* этап 20: лента правит порядок струн (окошки номеров); вид окна, не сохраняется */
    char     msg[40];
    DWORD    msg_t;
    char     stuck[40];       /* подвал: «LINK: STEP 5 IS AT 127» */
    int      wheel_acc;
    double   snap_pv[STRUM_NPARAMS], snap_tempo;
    unsigned snap_load;
    double   prev_now;        /* «сейчас» прошлого кадра подсветки; < 0 — кадра ещё не было */
    bool     live_busy;       /* прошлый кадр что-то показывал из игры: рисовать на каждом тике */
    double   snap_live;       /* подпись записей ударов на прошлом тике */
    int      lane_n;          /* этап 22: нот в играющем аккорде (прошлый кадр); 6 — ударов не было */
};

static int g_class_users;
static const char k_class[] = "STRUMWindow";

/* ---------- модель ---------- */

static double P(strum_gui *g, int idx) { return g->m.param(g->m.ctx, idx); }
static int    cur_slot(strum_gui *g) { return (int)strum_param_clamp(STRUM_I_SLOT, P(g, STRUM_I_SLOT)); }
static strum_pattern *cur_pat(strum_gui *g) { return &g->m.bank->slot[cur_slot(g)]; }
static int    pat_len(const strum_pattern *pt) { return pt->len < 1 ? 1 : pt->len > STRUM_STEPS ? STRUM_STEPS : pt->len; }
/* Выбранный шаг: в слоте короче — последний шаг (ui-concept 4.3). */
static int cur_sel(strum_gui *g)
{
    int len = pat_len(cur_pat(g));
    if (g->m.view->sel >= len) g->m.view->sel = len - 1;
    if (g->m.view->sel < 0) g->m.view->sel = 0;
    return g->m.view->sel;
}
static double tempo(strum_gui *g) { double t = g->m.tempo(g->m.ctx); return t > 1 ? t : 120; }
static void glog(strum_gui *g, const char *w, double a, double b, double c) { if (g->m.log) g->m.log(g->m.ctx, w, a, b, c); }

static const pmeta *meta(uint32_t id)
{
    for (size_t i = 0; i < sizeof k_pmeta / sizeof k_pmeta[0]; ++i) if (k_pmeta[i].id == id) return &k_pmeta[i];
    return NULL;
}
static bool param_is_list(int idx) { return strum_param_def_at(idx)->kind != STRUM_PK_FLOAT; }
static double param_ppx(int idx)
{
    const strum_param_def *d = strum_param_def_at(idx); const pmeta *m = meta(d->id);
    return m && m->ppx > 0 ? m->ppx : (d->max - d->min) / 200.0;
}
static double param_q(int idx)
{
    const strum_param_def *d = strum_param_def_at(idx); const pmeta *m = meta(d->id);
    return m && m->q > 0 ? m->q : d->kind == STRUM_PK_FLOAT ? 0 : 1;
}
static double quant(double v, double q) { return q > 0 ? floor(v / q + 0.5) * q : v; }

/* Поля удара. */
static double fget(const strum_step *s, int sf)
{
    switch (sf) {
    case STRUM_SF_STR:   return s->str;
    case STRUM_SF_TIME:  return s->st.time;
    case STRUM_SF_SHAPE: return s->st.shape;
    case STRUM_SF_START: return s->st.start;
    case STRUM_SF_END:   return s->st.end;
    case STRUM_SF_PALM:  return s->palm;
    default:             return 0;
    }
}
static void fset(strum_step *s, int sf, double v)
{
    switch (sf) {
    case STRUM_SF_STR:   s->str = (int)v; s->pick = 0; break;   /* этап 20: новый STR — порядок по умолчанию */
    case STRUM_SF_TIME:  s->st.time = v; break;
    case STRUM_SF_SHAPE: s->st.shape = v; break;
    case STRUM_SF_START: s->st.start = v; break;
    case STRUM_SF_END:   s->st.end = v; break;
    case STRUM_SF_PALM:  s->palm = v >= 0.5; break;
    default: break;
    }
}
static void frange(int sf, double *lo, double *hi)
{
    *lo = 0; *hi = 127;
    if (sf == STRUM_SF_TIME)  *hi = 100;
    if (sf == STRUM_SF_SHAPE) *lo = -100, *hi = 100;
    if (sf == STRUM_SF_STR)   *hi = STRUM_STR_N - 1;
    if (sf == STRUM_SF_PALM)  *hi = 1;
}
static bool fabsolute(int sf) { return sf == STRUM_SF_STR || sf == STRUM_SF_PALM; }   /* список: LINK ставит то же */
static double fppx(int sf) { return sf == STRUM_SF_START || sf == STRUM_SF_END || sf == STRUM_SF_TIME ? 0.5 : 1; }

/* ---------- текст ячеек ---------- */

static const char *field_label(int sf, int type)
{
    switch (sf) {
    case STRUM_SF_TIME:  return "TIME";
    case STRUM_SF_SHAPE: return "SHAPE";
    case STRUM_SF_START: return type == STRUM_STEP_X ? "VEL" : "START";
    case STRUM_SF_END:   return "END";
    case STRUM_SF_PALM:  return "PALM";
    default:             return "STR";
    }
}
static const char *field_name(int sf)
{
    switch (sf) {
    case STRUM_SF_TIME:  return "STROKE TIME";
    case STRUM_SF_SHAPE: return "STROKE SHAPE";
    case STRUM_SF_START: return "VELOCITY START";
    case STRUM_SF_END:   return "VELOCITY END";
    case STRUM_SF_PALM:  return "PALM MUTE";
    default:             return "STRINGS";
    }
}
static void upcase(char *s) { for (; *s; ++s) *s = (char)toupper((unsigned char)*s); }

static void param_label(int idx, char *buf, size_t cap)
{
    const strum_param_def *d = strum_param_def_at(idx); const pmeta *m = meta(d->id);
    snprintf(buf, cap, "%s", m ? m->label : d->name);
    upcase(buf);
    if (strlen(buf) > 10) buf[10] = 0;
}
static void param_name(int idx, char *buf, size_t cap) { snprintf(buf, cap, "%s", strum_param_def_at(idx)->name); upcase(buf); }

/* Значение коротко, заглавными (gui-tech, раздел 6): свои строки только там, где коротко ≠ хост. */
static void param_text(int idx, double v, char *buf, size_t cap)
{
    const strum_param_def *d = strum_param_def_at(idx);
    v = strum_param_clamp(idx, v);
    if (d->id == STRUM_P_CHORD_CHANGE) { snprintf(buf, cap, "%s", v >= 0.5 ? "KEEP" : "NEW"); return; }
    if (d->kind == STRUM_PK_FLOAT) {
        double q = param_q(idx);
        snprintf(buf, cap, q >= 1 ? "%.0f" : "%.2f", v);
        return;
    }
    strum_param_to_text(idx, v, buf, cap);
    upcase(buf);
}

static bool cell_is_list(cellref r)
{
    if (r.ck == CK_LINK) return true;
    if (r.ck == CK_FIELD) return fabsolute(r.id);
    return param_is_list(strum_param_index((uint32_t)r.id));
}

static double cell_value(strum_gui *g, cellref r)
{
    if (r.ck == CK_LINK) return g->m.view->link ? 1 : 0;
    if (r.ck == CK_FIELD) return fget(&cur_pat(g)->step[cur_sel(g)], r.id);
    return P(g, strum_param_index((uint32_t)r.id));
}

static void cell_text(strum_gui *g, cellref r, double v, char *buf, size_t cap)
{
    (void)g;
    if (r.ck == CK_LINK) { snprintf(buf, cap, "%s", v >= 0.5 ? "ON" : "OFF"); return; }
    if (r.ck == CK_FIELD) {
        static const char *const k_str[STRUM_STR_N] = { "ALL", "LOW", "HIGH" };
        if (r.id == STRUM_SF_STR) snprintf(buf, cap, "%s", k_str[(int)v % STRUM_STR_N]);
        else if (r.id == STRUM_SF_PALM) snprintf(buf, cap, "%s", v >= 0.5 ? "ON" : "OFF");
        else snprintf(buf, cap, "%.0f", v);
        return;
    }
    param_text(strum_param_index((uint32_t)r.id), v, buf, cap);
}

static void cell_name(cellref r, char *buf, size_t cap)
{
    if (r.ck == CK_LINK) snprintf(buf, cap, "LINK SAME STROKES");
    else if (r.ck == CK_FIELD) snprintf(buf, cap, "%s", field_name(r.id));
    else param_name(strum_param_index((uint32_t)r.id), buf, cap);
}

static bool same_ref(cellref a, cellref b) { return a.ck == b.ck && a.id == b.id; }
static bool same_elem(elem a, elem b)
{
    return a.kind == b.kind && a.i == b.i && ((a.kind != E_CELL && a.kind != E_LANE && a.kind != E_ORD) || same_ref(a.r, b.r));
}

/* Ячейки открытой вкладки: та же функция для рисования и для попадания мыши. */
static int layout_cells(strum_gui *g, cellbox *out)
{
    int n = 0, tab = g->m.view->tab;
    if (tab == STRUM_TAB_STROKE) {
        const strum_step *sp = &cur_pat(g)->step[cur_sel(g)];
        if (sp->type == STRUM_STEP_REST) return 0;
        static const int k_full[] = { STRUM_SF_TIME, STRUM_SF_SHAPE, STRUM_SF_START, STRUM_SF_END, STRUM_SF_STR,
                                      STRUM_SF_PALM };
        static const int k_mute[] = { STRUM_SF_START, STRUM_SF_STR };
        const int *f = sp->type == STRUM_STEP_X ? k_mute : k_full;
        int nf = sp->type == STRUM_STEP_X ? 2 : 6;
        for (int i = 0; i < nf; ++i) out[n++] = (cellbox){ { CK_FIELD, f[i] }, 0, 0, 0, 0, false, field_label(f[i], sp->type) };
        out[n++] = (cellbox){ { CK_LINK, 0 }, 0, 0, 0, 0, false, "LINK" };
    } else {
        const uint32_t *ids = tab == STRUM_TAB_CHORD ? k_chord_ids : k_feel_ids;
        int nid = tab == STRUM_TAB_CHORD ? (int)(sizeof k_chord_ids / 4) : (int)(sizeof k_feel_ids / 4);
        int mode = -1, vin = 0;
        int im = strum_param_index(ID_CHORD_MODE), iv = strum_param_index(ID_VOICE_INPUT);
        if (im >= 0) mode = (int)P(g, im);
        if (iv >= 0) vin = (int)P(g, iv);
        for (int i = 0; i < nid && n < MAX_CELLS; ++i) {
            if (strum_param_index(ids[i]) < 0) continue;   /* параметра ещё нет (этапы 6, 7) */
            bool off = false;                                /* тусклые CHORD по MODE (ui-concept 3.2, решение (д)) */
            if (mode >= 0) {
                if (ids[i] == ID_CHORD_TYPE) off = mode != 1;
                if (ids[i] == ID_KEY || ids[i] == ID_SCALE) off = mode != 2;
                if (ids[i] == ID_VOICE) off = mode == 0 && vin == 0;
                if (ids[i] == ID_LOW_STRING) off = (mode == 0 && vin == 0) || !chordgen_is_pwr((int)P(g, STRUM_I_VOICE));
            }
            if (ids[i] == STRUM_P_GATE) off = P(g, STRUM_I_LEGATO) >= 0.5;   /* этап 23: Legato — длину задаёт следующая нота */
            out[n++] = (cellbox){ { CK_PARAM, (int)ids[i] }, 0, 0, 0, 0, off, NULL };
        }
    }
    /* ширина от числа ячеек: 6 → 74 (STROKE), 7 → 62 (FEEL), промежуток 4, не шире 74 */
    int w = n ? (464 - 4 * (n - 1)) / n : 0;
    if (w > 74) w = 74;
    for (int i = 0; i < n; ++i) { out[i].x = 8 + i * (w + 4); out[i].y = R1; out[i].w = w; out[i].h = 32; }
    return n;
}

/* ---------- лента: одна формула со звуком (gui-tech, раздел 5) ---------- */

typedef struct {
    double step, sw, u, bpms;
    int    xs[STRUM_STEPS];      /* начало шага со сдвигом swing, px */
} lanegeo;

static double swing_of(strum_gui *g, int j, double step) { return strum_swing_shift(P(g, STRUM_I_SWING), (uint64_t)j, step); }

static void lane_geo(strum_gui *g, lanegeo *lg, int len)
{
    lg->step = strum_division_loop(P(g, STRUM_I_DIVISION)) / 2.0;
    lg->sw = (double)LW / len;
    lg->u = (lg->sw - 5) / lg->step;
    lg->bpms = tempo(g) / 60000.0;
    for (int j = 0; j < len; ++j) lg->xs[j] = LX + (int)lround(j * lg->sw) + (int)lround(swing_of(g, j, lg->step) * lg->u);
}

/* Удар шага j на аккорде из n нот: как ядро, первый проход рисунка (счётчик сетки = j). Этап 22: n — нот в играющем
 * аккорде (g->lane_n), до первого удара — образец из 6 струн; STR и номера ложатся на ноты, как в ядре. */
static int lane_stroke(strum_gui *g, const lanegeo *lg, const strum_step *sp, int j, int n,
                       int str[], double off[], float vel[], double *len)
{
    double t0 = j * lg->step + swing_of(g, j, lg->step);
    double t1 = (j + 1) * lg->step + swing_of(g, j + 1, lg->step);
    return strum_step_layout(sp, n, lg->bpms, STRUM_WINDOW * (t1 - t0), P(g, STRUM_I_GATE) * lg->step, NULL, NULL,
                             str, off, vel, len);
}

/* Номер порядка струны i шага (этап 20): свой или по умолчанию для направления и STR. */
static int ord_of(const strum_step *sp, int i)
{
    if (sp->pick) return sp->ord[i];
    uint8_t d[STRUM_CHORD_NOTES];
    strum_step_default_ord(sp, d);
    return d[i];
}

/* Окно удара шага j на ленте, px (этап 14): TIME 100 % и разброс HUM T — до его края. */
static double lane_window_px(strum_gui *g, const lanegeo *lg, int j)
{
    double t0 = j * lg->step + swing_of(g, j, lg->step);
    double t1 = (j + 1) * lg->step + swing_of(g, j + 1, lg->step);
    return STRUM_WINDOW * (t1 - t0) * lg->u;
}

/* ---------- подсветка игры (этап 11; ui-concept §6.3, макет v4 live()) ---------- */

typedef struct {
    int      n;                    /* нот в играющем (последнем) аккорде; 0 — ударов ещё не было */
    uint8_t  key[STRUM_CHORD_NOTES];
    bool     calm;                 /* аккорд держится или звучит */
    float    flash[6];             /* 0..1 по рядам */
    bool     cursor;
    int      slot, step;           /* слот и шаг играющего удара, доля времени шага */
    double   frac;
    int      cut_step;             /* шаг, у которого струны отменены Release Stops; −1 — нет */
    unsigned cut_rows;
} livestate;

/* Затухание подсветки, сэмплы: 60 · (полупериод / 187.5 мс)^2.5 в пределах 25…400 мс (owner-feedback-2, п. 1). */
static double decay_of(const strum_hit *h)
{
    double half_ms = h->half / h->sr * 1000.0;
    double ms = 60.0 * pow(half_ms / 187.5, 2.5);
    return (ms < 25 ? 25 : ms > 400 ? 400 : ms) * h->sr / 1000.0;
}

static void live_state(strum_gui *g, livestate *lv)
{
    memset(lv, 0, sizeof *lv);
    lv->cut_step = -1;
    strum_hit hs[STRUM_HITRING];
    int nh = g->m.hits ? g->m.hits(g->m.ctx, hs) : 0;
    double now = g->m.now ? g->m.now(g->m.ctx) : -1;
    bool held = g->m.held && g->m.held(g->m.ctx);
    if (nh == 0 || now < 0) { g->prev_now = now; return; }
    const strum_hit *cur = NULL;                        /* играющий: последний начавшийся */
    for (int i = 0; i < nh; ++i)
        if (hs[i].kind == STRUM_HIT_STROKE && hs[i].start <= now && (!cur || hs[i].id > cur->id)) cur = &hs[i];
    for (int i = 0; i < nh; ++i) {
        const strum_hit *h = &hs[i];
        double dec = decay_of(h);
        for (int k = 0; k < h->m && k < STRUM_CHORD_NOTES; ++k) {
            double at = h->at[k];
            int row = h->row[k];
            if (row >= 6) continue;
            if (at >= h->cancel) {                      /* не сыграна: отменена раньше своего note-on */
                if (h == cur && now >= h->cancel && h->slot == cur_slot(g)) { lv->cut_step = h->step; lv->cut_rows |= 1u << row; }
                continue;
            }
            if (now < at) continue;
            double el = now - at;
            /* струна, загоревшаяся после прошлого кадра, — первый кадр во всю яркость (затухание короче тика) */
            if (g->prev_now >= 0 && at > g->prev_now && el < 0.1 * h->sr) el = 0;
            if (el < dec) { float f = (float)(1.0 - el / dec); if (f > lv->flash[row]) lv->flash[row] = f; }
        }
    }
    if (cur) {
        lv->n = cur->n > STRUM_CHORD_NOTES ? STRUM_CHORD_NOTES : cur->n;
        memcpy(lv->key, cur->key, sizeof lv->key);
        lv->cursor = now < cur->start + cur->len;
        lv->slot = cur->slot;
        lv->step = cur->step;
        lv->frac = cur->len > 0 ? (now - cur->start) / cur->len : 0;
        lv->calm = held || lv->cursor || now < cur->end;
    }
    g->prev_now = now;
}

static bool live_moving(const livestate *lv)
{
    if (lv->cursor || lv->calm) return true;
    for (int i = 0; i < 6; ++i) if (lv->flash[i] > 0) return true;
    return false;
}

static uint32_t mix(uint32_t a, uint32_t b, float f)
{
    uint32_t c = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int x = (int)(a >> sh & 255), y = (int)(b >> sh & 255);
        c |= (uint32_t)lround(x + (y - x) * f) << sh;
    }
    return c;
}

/* Имя ноты как в макете (nname): «C-3», «F#1»; октава −1 — «-», −2 — «=». */
static void note_name(int key, char buf[4])
{
    static const char nn[12][3] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    int o = key / 12 - 2;
    buf[0] = nn[key % 12][0]; buf[1] = nn[key % 12][1];
    buf[2] = (char)(o >= 0 ? '0' + o : o == -1 ? '-' : '=');
    buf[3] = 0;
}

/* Что правит мышь на ленте в шаге j (этап 9, ui-concept 4.5): нота первой струны удара — START, последней — END,
 * остальное место шага — SHAPE (вверх-вниз) и TIME (влево-вправо); глушение — VEL (START); пауза — ничего (-1).
 * Нота — её столбик ±4 px по x и полоса её струны ±9 px по y: при TIME 0 все ноты на одной вертикали, и середина
 * между первой и последней струной остаётся для SHAPE и TIME. */
static int lane_zone(strum_gui *g, int j, int x, int y)
{
    const strum_pattern *pt = cur_pat(g);
    int len = pat_len(pt);
    const strum_step *sp = &pt->step[j];
    if (sp->type == STRUM_STEP_REST) return -1;
    if (sp->type == STRUM_STEP_X) return STRUM_SF_START;
    lanegeo lg;
    lane_geo(g, &lg, len);
    int str[6]; double off[6], nl; float vel[6];
    /* ноты аккорда и крестики строк без ноты (этап 22, на образце из 6) — за них тоже тянут START и END */
    for (int pass = 0; pass < 2; ++pass) {
        int m = lane_stroke(g, &lg, sp, j, pass ? 6 : g->lane_n, str, off, vel, &nl);
        if (m > 1)
            for (int e = 0; e < 2; ++e) {
                int k = e ? m - 1 : 0, cx = lg.xs[j] + 2 + (int)lround(off[k] * lg.u) + 1;
                if (abs(x - cx) <= 4 && abs(y - row_y(str[k])) <= 9) return e ? STRUM_SF_END : STRUM_SF_START;
            }
    }
    return STRUM_SF_SHAPE;                     /* и TIME по горизонтали */
}

/* Удар шага j кончается правее своей колонки (swing даёт чётному шагу окно до 4/3 шага): мышь над его нотами в
 * колонке j + 1 — всё ещё шаг j. true — x в пределах нот шага j (±4 px). */
static bool lane_owns(strum_gui *g, int j, int x)
{
    const strum_pattern *pt = cur_pat(g);
    const strum_step *sp = &pt->step[j];
    if (sp->type == STRUM_STEP_REST) return false;
    lanegeo lg;
    lane_geo(g, &lg, pat_len(pt));
    int str[6]; double off[6], nl; float vel[6];
    for (int pass = 0; pass < 2; ++pass) {
        int m = lane_stroke(g, &lg, sp, j, pass ? 6 : g->lane_n, str, off, vel, &nl);
        for (int k = 0; k < m; ++k) if (abs(x - (lg.xs[j] + 2 + (int)lround(off[k] * lg.u) + 1)) <= 4) return true;
    }
    return false;
}

/* ---------- рисование ---------- */

static uint32_t *g_px;   /* буфер текущего кадра (рисует только главный поток) */

static int g_cx0 = 0, g_cx1 = W;     /* полоса по x, куда можно рисовать: нотам ленты — только лента */
static void fill(int x, int y, int w, int h, uint32_t c)
{
    if (x < g_cx0) { w += x - g_cx0; x = g_cx0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_cx1) w = g_cx1 - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    for (int r = 0; r < h; ++r) { uint32_t *p = g_px + (y + r) * W + x; for (int i = 0; i < w; ++i) p[i] = c; }
}
static void rim(int x, int y, int w, int h, uint32_t c)
{
    fill(x, y, w, 1, c); fill(x, y + h - 1, w, 1, c); fill(x, y, 1, h, c); fill(x + w - 1, y, 1, h, c);
}
static int tw(const char *s, int z) { int n = (int)strlen(s); return n ? n * 6 * z - z : 0; }
static void text(const char *s, int x, int y, uint32_t c, int z)
{
    for (int i = 0; s[i]; ++i) {
        int ch = toupper((unsigned char)s[i]) - 32;
        if (ch < 0 || ch >= 64) ch = '?' - 32;
        for (int col = 0; col < 5; ++col) {
            unsigned bits = k_font[ch][col];
            for (int row = 0; row < 8; ++row)
                if (bits >> row & 1) fill(x + i * 6 * z + col * z, y + row * z, z, z, c);
        }
    }
}
static void text_r(const char *s, int right, int y, uint32_t c, int z) { text(s, right - tw(s, z), y, c, z); }
static void text_c(const char *s, int x, int w, int y, uint32_t c, int z) { text(s, x + (w - tw(s, z)) / 2, y, c, z); }
static void arrow(int x, int y, bool down, uint32_t c)
{
    for (int r = 0; r < 5; ++r) fill(x + r, down ? y + r : y + 4 - r, 9 - 2 * r, 1, c);
}
static void arrow_small(int x, int y, uint32_t c) { for (int r = 0; r < 4; ++r) fill(x + r, y + r, 7 - 2 * r, 1, c); }
static void cross(int x, int y, int s, uint32_t c)
{
    for (int i = -s; i <= s; ++i) { fill(x + i, y + i, 1, 1, c); fill(x + i, y - i, 1, 1, c); }
}

/* Значки 12×12 по макету: дискета и папка. */
static void icon_io(int x, int y, int open, uint32_t c)
{
    if (!open) { rim(x, y, 12, 12, c); fill(x + 3, y, 6, 4, c); fill(x + 3, y + 7, 6, 4, c); return; }
    fill(x, y + 2, 5, 1, c); rim(x, y + 3, 12, 9, c); fill(x + 5, y + 3, 7, 1, c);
}

static bool hov(strum_gui *g, int kind, int i) { return g->hover.kind == kind && g->hover.i == i; }

#define TWX 1     /* ячейка 6 / 12 струн: угол над именами нот, ряд шапки ленты; с этапа 20 — слева (art-director) */
#define TWY 25
#define TWW 16
#define TWH 16

static void draw_header(strum_gui *g)
{
    char buf[16];
    /* логотип — кнопка Thru (этап 15): STRUM — бой, THRU — ноты насквозь (ячейка «выключено») */
    bool thru = P(g, STRUM_I_THRU) >= 0.5, th = hov(g, E_THRU, 0);
    if (thru) fill(4, 3, 64, 18, C_CELL);
    if (th) rim(4, 3, 64, 18, C_RIM);
    text(thru ? "THRU" : "STRUM", 8, 5, thru && !th ? C_LABEL : C_TEXT, 2);
    bool dh = hov(g, E_DIV, 0);
    fill(DVX, DVY, DVW, DVH, C_CELL);
    if (dh || g->menu) rim(DVX, DVY, DVW, DVH, g->menu ? C_TEXT : C_RIM);
    text(strum_division_names[(int)strum_param_clamp(STRUM_I_DIVISION, P(g, STRUM_I_DIVISION))], DVX + 4, DVY + 2, C_TEXT, 2);
    arrow_small(DVX + DVW - 10, DVY + 7, dh || g->menu ? C_TEXT : C_LABEL);
    bool rel = P(g, STRUM_I_RELEASE_STOPS) >= 0.5;
    fill(RELX, 3, 18, 18, rel ? C_TEXT : C_CELL);
    if (hov(g, E_REL, 0) && !rel) rim(RELX, 3, 18, 18, C_RIM);
    cross(RELX + 9, 12, 4, rel ? C_BG : C_DIM);
    int slot = cur_slot(g);
    for (int i = 0; i < STRUM_SLOTS; ++i) {
        int x = SLOTX + 18 * i; bool on = i == slot, h = hov(g, E_SLOT, i);
        fill(x, 3, 16, 18, on ? C_TEXT : C_CELL);
        if (h && !on) rim(x, 3, 16, 18, C_RIM);
        snprintf(buf, sizeof buf, "%d", i + 1);
        text_c(buf, x, 16, 8, on ? C_BG : h ? C_TEXT : C_LABEL, 1);
    }
    for (int i = 0; i < 2; ++i) {
        int x = IOX + 18 * i; bool h = hov(g, E_IO, i);
        if (h) rim(x, 3, 16, 18, C_RIM);
        icon_io(x + 2, 6, i, h ? C_TEXT : C_LABEL);
    }
    snprintf(buf, sizeof buf, "%.0f", tempo(g));
    text_r(buf, 472, 9, C_LABEL, 1);
    fill(0, 23, W, 1, C_LINE);
    /* 6 / 12 струн (этап 19): угол над именами нот, ряд шапки ленты. Включённое добавляет звук — оно ярче */
    bool twelve = P(g, STRUM_I_TWELVE) >= 0.5, wh = hov(g, E_TWELVE, 0);
    if (twelve) fill(TWX, TWY, TWW, TWH, C_CELL);
    if (wh) rim(TWX, TWY, TWW, TWH, C_RIM);
    /* значок: три черты-струны (6) или три пары (12, у каждой струны парная); середина пары — на месте одиночной */
    for (int k = 0; k < 3; ++k) {
        int y = TWY + 3 + 5 * k;                        /* 28, 33, 38: между парами 2 px, внутри пары 1 px */
        uint32_t c = twelve || wh ? C_TEXT : C_LABEL;
        if (twelve) { fill(TWX + 2, y - 1, 12, 1, c); fill(TWX + 2, y + 1, 12, 1, c); }
        else          fill(TWX + 2, y, 12, 1, c);
    }
}

/* Ячейка шага j в шапке ленты: колонка ленты, y HDY…HDY+HDH−1 (1 px до линии под шапкой и до ленты). */
#define HDY 25
#define HDH 9            /* этап 20 (art-director): 16 → 9, значки прежние */
static int head_x0(const lanegeo *lg, int j) { return LX + (int)lround(j * lg->sw); }
static int head_x1(const lanegeo *lg, int j, int len) { return j + 1 < len ? head_x0(lg, j + 1) : LX + LW; }
/* Окошко номера (этап 20): 11×11 по центру колонки шага, на струне. */
static int ord_cx(const lanegeo *lg, int j, int len) { return head_x0(lg, j) + (head_x1(lg, j, len) - head_x0(lg, j)) / 2; }
#define ORD_BX 18        /* кнопка порядка: между 6 / 12 и Legato (этап 22); значок 1-2-3 лесенкой */
#define ORD_BW 16
#define ORD_BH 16
#define LG_BX 35         /* этап 23: Legato; этап 22 (art-director): три кнопки угла в ряд 16×16 — 6/12, порядок, Legato */
#define LG_BY TWY

static void draw_steps(strum_gui *g, const lanegeo *lg, const strum_pattern *pt, int len, int sel)
{
    char buf[8];
    /* Этап 16 (art-director): выбранный шаг — ячейка шапки залита HI своего типа, значок цветом фона; наведение —
     * подложка C_SELBG и значок HI. Значки по центру колонки, swing их не двигает: его видно на ленте. */
    for (int j = 0; j < len; ++j) {
        const strum_step *sp = &pt->step[j];
        int t = sp->type, bx = head_x0(lg, j), cw = head_x1(lg, j, len) - bx;
        bool on = j == sel, h = hov(g, E_STEP, j);
        if (on || h) fill(bx + 1, HDY, cw - 1, HDH, on ? k_dir[t][HI] : C_SELBG);
        uint32_t c = on ? C_BG : h ? k_dir[t][HI] : k_dir[t][MID];
        int ax = bx + (cw - 9) / 2;
        if ((t == STRUM_STEP_D || t == STRUM_STEP_U) && sp->palm) {   /* этап 27: ладонь — черта сверху, стрелка ниже */
            fill(ax, 27, 9, 1, c);
            for (int r = 0; r < 3; ++r) {
                int w = t == STRUM_STEP_D ? 7 - 2 * r : 3 + 2 * r;
                fill(ax + (9 - w) / 2, 29 + r, w, 1, c);
            }
        } else if (t == STRUM_STEP_D) arrow(ax, 27, true, c);
        else if (t == STRUM_STEP_U) arrow(ax, 27, false, c);
        else if (t == STRUM_STEP_X) cross(bx + cw / 2, 29, 2, c);
        else fill(bx + cw / 2 - 1, 29, 2, 2, c);
    }
    /* кнопка порядка струн (этап 20, art-director): значок «1 2 3» лесенкой, цифры 3×5 по 1 px вниз, как струны;
     * включена — как Release Stops и слот */
    static const char *const k_ord_icon[7] = { ".#.........", "##..##.....", ".#....#.##.", ".#...#....#", "###.#....#.",
                                               "....###...#", "........##." };
    bool oh = hov(g, E_ORDBTN, 0);
    fill(ORD_BX, TWY, ORD_BW, ORD_BH, g->order ? C_TEXT : C_CELL);
    if (oh && !g->order) rim(ORD_BX, TWY, ORD_BW, ORD_BH, C_RIM);
    uint32_t oc = g->order ? C_BG : oh ? C_TEXT : C_LABEL;
    for (int r = 0; r < 7; ++r) for (int c = 0; k_ord_icon[r][c]; ++c) if (k_ord_icon[r][c] == '#') fill(ORD_BX + 2 + c, TWY + 4 + r, 1, 1, oc);
    /* Legato (этап 23): три ноты лесенкой, каждая кончается там, где начинается следующая */
    static const char *const k_leg_icon[5] = { "####.......", "...#.......", "...####....", "......#....", "......#####" };
    bool lon = P(g, STRUM_I_LEGATO) >= 0.5, lh = hov(g, E_LEGATO, 0);
    fill(LG_BX, LG_BY, ORD_BW, ORD_BH, lon ? C_TEXT : C_CELL);
    if (lh && !lon) rim(LG_BX, LG_BY, ORD_BW, ORD_BH, C_RIM);
    uint32_t lc = lon ? C_BG : lh ? C_TEXT : C_LABEL;
    for (int r = 0; r < 5; ++r) for (int c = 0; k_leg_icon[r][c]; ++c) if (k_leg_icon[r][c] == '#') fill(LG_BX + 2 + c, LG_BY + 5 + r, 1, 1, lc);
    snprintf(buf, sizeof buf, "%d", len);
    text_c(buf, 457, 22, 31, C_TEXT, 1);
    text("-", 458, 41, len <= 1 ? C_DIM : hov(g, E_LEN, -1) ? C_TEXT : C_LABEL, 1);
    text("+", 472, 41, len >= STRUM_STEPS ? C_DIM : hov(g, E_LEN, 1) ? C_TEXT : C_LABEL, 1);
}

/* Legato (этап 23): конец ноты off (доли от старта шага j) на ленте, px. Внутри удара — формула ядра
 * (strum_legato_ends: до ближайшей ноты другой группы); хвост — до первой ноты следующего шага с нотами, у паузы
 * и шага без струн — до его начала (ядро там закрывает хвост), после последнего шага — край ленты. */
static int legato_end_px(strum_gui *g, const lanegeo *lg, const strum_pattern *pt, int len, int j, int n, double off)
{
    const strum_step *sp = &pt->step[j];
    int str[6], grp[6], np = 0, src[6]; double o[6], po[6], pe[6], nl; float vel[6]; uint8_t no[6];
    int m = lane_stroke(g, lg, sp, j, n, str, o, vel, &nl);   /* n — как у нот шага (этап 22) */
    strum_ord_map(sp->ord, n, no, src);                       /* группа — номер ноты на этом аккорде (этап 24) */
    for (int k = 0; k < m; ++k)
        if (vel[k] > 0) { grp[np] = sp->pick ? no[str[k]] : k; po[np++] = o[k]; }
    strum_legato_ends(np, po, grp, 0, pe);
    for (int k = 0; k < np; ++k)
        if (po[k] == off && !isinf(pe[k])) return lg->xs[j] + 2 + (int)lround(pe[k] * lg->u);
    if (j + 1 >= len) return LX + LW;
    m = lane_stroke(g, lg, &pt->step[j + 1], j + 1, g->lane_n, str, o, vel, &nl);
    double first = INFINITY;
    for (int k = 0; k < m; ++k) if (vel[k] > 0 && o[k] < first) first = o[k];
    return isinf(first) ? lg->xs[j + 1] : lg->xs[j + 1] + 2 + (int)lround(first * lg->u);
}
/* Режим порядка: номер струны i шага sp ничего не задаёт на играющем аккорде — крестик. Этап 22: пока ударов не было
 * (n = 0), лента — образец из 6 струн, все строки обычные. Этап 24: на аккорде меньше 6 нот — по strum_ord_map, как
 * в ядре (струна без своей ноты или с большим номером, чем у соседки на той же ноте). */
static bool row_dim(const livestate *lv, const strum_step *sp, int i)
{
    if (lv->n <= 0 || lv->n >= STRUM_CHORD_NOTES) return false;
    uint8_t o[STRUM_CHORD_NOTES], no[STRUM_CHORD_NOTES]; int src[STRUM_CHORD_NOTES];
    for (int k = 0; k < STRUM_CHORD_NOTES; ++k) o[k] = (uint8_t)ord_of(sp, k);
    strum_ord_map(o, lv->n, no, src);
    for (int k = 0; k < lv->n; ++k) if (src[k] == i) return false;
    return true;
}
/* Неиграющая нота (владелец 2026-11-24, по кадру окошек порядка): крестик на квадратике фона, без рамки. */
static void dead_mark(int cx, int y) { fill(cx - 5, y - 5, 11, 11, C_CELL); cross(cx, y, 2, C_DIM); }

static void draw_lane(strum_gui *g, const lanegeo *lg, const strum_pattern *pt, int len, int sel, const livestate *lv)
{
    bool legato = P(g, STRUM_I_LEGATO) >= 0.5;
    fill(LX, LY, LW, LH, C_LANE);
    fill(head_x0(lg, sel), LY, head_x1(lg, sel, len) - head_x0(lg, sel), LH, C_SELBG);   /* та же колонка, что в шапке */
    for (int j = 1; j < len; ++j) fill(LX + (int)lround(j * lg->sw), LY, 1, LH, C_LINE);
    for (int i = 0; i < 6; ++i) {
        /* пока ударов не было — образец из 6 струн; потом ряды без нот аккорда — #4A443D */
        bool has = lv->n > 0 && i < lv->n;
        float f = lv->flash[i];
        int y = row_y(i), t = k_thick[i] + (f > 0.5f);
        uint32_t base = lv->n > 0 && !has ? C_RIM : C_STR;
        fill(LX, y - t / 2, LW, t, f > 0 ? mix(base, C_LIT, f) : base);
        if (has) {
            char nm[4];
            note_name(lv->key[i], nm);
            uint32_t c = lv->calm ? C_CALM : C_LAST;
            text(nm, 6, y - 7, f > 0 ? mix(c, C_LIT, f) : c, 2);
        } else {
            text("---", 6, y - 7, C_DIM, 2);
        }
    }
    g_cx0 = LX; g_cx1 = LX + LW;                        /* ноты, Gate и HUM T не вылезают на имена струн */
    if (g->order) {                                     /* этап 20: окошки номеров вместо ударов */
        for (int j = 0; j < len; ++j) {
            const strum_step *sp = &pt->step[j];
            if (sp->type == STRUM_STEP_REST) continue;
            int cx = ord_cx(lg, j, len);
            const uint32_t *dc = k_dir[sp->type];
            for (int i = 0; i < 6; ++i) {
                int v = ord_of(sp, i), y = row_y(i);
                bool dr = g->drag.on && g->drag.el.kind == E_ORD && g->drag.el.i == j && g->drag.el.r.id == i;
                bool h = !g->drag.on && g->hover.kind == E_ORD && g->hover.i == j && g->hover.r.id == i;
                /* номер 0 и строка без ноты (этап 22) — крестик без рамки; под мышью и при протяжке — номер */
                if (!dr && !h && (!v || row_dim(lv, sp, i))) { dead_mark(cx, y); continue; }
                fill(cx - 5, y - 5, 11, 11, dr ? C_EDIT : v ? C_CELL : j == sel ? C_SELBG : C_LANE);
                if (dr || h) rim(cx - 5, y - 5, 11, 11, dr ? C_TEXT : C_RIM);
                if (v) { char d[2] = { (char)('0' + v), 0 }; text(d, cx - 2, y - 3, dr ? C_TEXT : row_dim(lv, sp, i) ? C_DIM : j == sel ? dc[HI] : dc[MID], 1); }
                else cross(cx, y, 2, C_DIM);
            }
        }
        g_cx0 = 0; g_cx1 = W;
        len = 0;                                        /* удары не рисуются; курсор игры — ниже */
    }
    for (int j = 0; j < len; ++j) {
        const strum_step *sp = &pt->step[j];
        int str[6]; double off[6], nl; float vel[6];
        /* этап 22: удар раскладывается на ноты играющего аккорда, как в ядре; шаг, который тянут, — на образце из 6
         * (правке нужен отклик на всех строках) */
        bool dj = g->drag.on && g->drag.el.kind == E_LANE && g->drag.el.i == j;
        int nj = dj ? 6 : g->lane_n;
        int m = lane_stroke(g, lg, sp, j, nj, str, off, vel, &nl);
        const uint32_t *dc = k_dir[sp->type];
        if (nj < 6) {                                   /* строки без ноты: крестик там, где был бы удар образца */
            int s6[6]; double o6[6], l6; float v6[6];
            int m6 = lane_stroke(g, lg, sp, j, 6, s6, o6, v6, &l6);
            for (int k = 0; k < m6; ++k) if (s6[k] >= nj) dead_mark(lg->xs[j] + 3 + (int)lround(o6[k] * lg->u), row_y(s6[k]));
        }
        /* разброс HUM T — ширина ±HUM T % окна удара, внутри окна своего шага: на соседний удар не залезает */
        double wpx = lane_window_px(g, lg, j);
        int hw = (int)lround(P(g, STRUM_I_HUM_T) / 100.0 * wpx);
        int hx0 = lg->xs[j] + 2, hx1 = hx0 + (int)lround(wpx) + 3;
        for (int k = 0; k < m; ++k) {
            int px = lg->xs[j] + 2 + (int)lround(off[k] * lg->u), y = row_y(str[k]);
            bool cut = j == lv->cut_step && (lv->cut_rows >> str[k] & 1);
            uint32_t c = lv->flash[str[k]] > 0.5f ? C_LIT : j == sel ? dc[HI] : dc[MID];
            if (sp->type == STRUM_STEP_X) { if (vel[k] > 0) cross(px + 1, y, 3, cut ? dc[DK] : c); else rim(px, y - 1, 3, 3, C_RIM); continue; }
            if (vel[k] <= 0) { rim(px, y - 1, 3, 3, C_RIM); continue; }
            if (cut) continue;                                         /* отменённой ноте линии Gate нет */
            int gx1 = legato ? legato_end_px(g, lg, pt, len, j, nj, off[k]) : px + (int)lround(nl * lg->u);
            if (gx1 > LX + LW) gx1 = LX + LW;
            fill(px + 3, y + 3, gx1 - px - 3, 1, dc[DK]);              /* длина ноты: Gate или до следующей (Legato) */
        }
        for (int k = 0; k < m; ++k) {
            if (sp->type == STRUM_STEP_X || vel[k] <= 0) continue;
            int px = lg->xs[j] + 2 + (int)lround(off[k] * lg->u), y = row_y(str[k]);
            int h = 2 + (int)lround(vel[k] / 127.0 * 13), top = y - h / 2;   /* по центру струны (решение (в)) */
            if (hw >= 1) {                                                 /* разброс HUM T — ширина */
                int a = px + 1 - hw, b = px + 2 + hw;
                if (a < hx0) a = hx0;
                if (b > hx1) b = hx1;
                if (b > a) fill(a, top, b - a, h, dc[DK]);
            }
            uint32_t c = lv->flash[str[k]] > 0.5f ? C_LIT : j == sel ? dc[HI] : dc[MID];
            if (j == lv->cut_step && (lv->cut_rows >> str[k] & 1)) rim(px, top, 3, h, dc[MID]);   /* отменена */
            else fill(px, top, 3, h, c);
        }
        /* этап 20: струна, которая в шаге не играет (номер 0), — крестик в начале удара; изменённый порядок —
         * номер мелко справа сверху от ноты (у края колонки — слева) */
        if (sp->type == STRUM_STEP_REST) continue;
        unsigned played = 0;
        for (int k = 0; k < m; ++k) played |= 1u << str[k];
        for (int i = 0; i < nj; ++i) if (!(played >> i & 1)) cross(lg->xs[j] + 3, row_y(i), 2, C_LABEL);
        if (!sp->pick) continue;
        int cend = head_x1(lg, j, len);
        uint8_t no[STRUM_CHORD_NOTES]; int src[STRUM_CHORD_NOTES];   /* этап 24: номер струны, что задаёт ноту */
        strum_ord_map(sp->ord, nj, no, src);
        for (int k = 0; k < m; ++k) {
            int px = lg->xs[j] + 2 + (int)lround(off[k] * lg->u), y = row_y(str[k]);
            char d[2] = { (char)('0' + (src[str[k]] >= 0 ? sp->ord[src[str[k]]] : 0)), 0 };
            text(d, px + 9 > cend ? px - 6 : px + 4, y - 9, j == sel ? C_TEXT : C_LABEL, 1);
        }
    }
    g_cx0 = 0; g_cx1 = W;
    len = pat_len(pt);
    if (lv->cursor && lv->slot == cur_slot(g)) {        /* курсор игры: внутри играющего шага, со swing */
        int j = lv->step % len;
        int x0 = lg->xs[j], x1 = j + 1 < len ? lg->xs[j + 1] : LX + LW;
        double fr = lv->frac < 0 ? 0 : lv->frac > 1 ? 1 : lv->frac;
        int x = x0 + (int)lround(fr * (x1 - x0));
        if (x > LX + LW - 1) x = LX + LW - 1;
        fill(x, 25, 1, LY + LH - 25, C_HEAD);
        int s0 = head_x0(lg, sel), s1 = head_x1(lg, sel, len);
        if (x > s0 && x < s1) fill(x, HDY, 1, HDH, C_BG);   /* на заливке выбранного шага C_HEAD не виден */
    }
}

static void draw_tabs(strum_gui *g)
{
    fill(0, TY, W, 1, C_LINE);
    int x = 8;
    for (int i = 0; i < STRUM_TABS; ++i) {
        int w = tw(k_tab_name[i], 1) + 14; bool on = g->m.view->tab == i;
        fill(x, TY + 1, w, 13, on ? C_BG : C_CELL);
        if (on) fill(x, TY + 1, w, 2, C_TEXT);
        text(k_tab_name[i], x + 7, TY + 5, on || hov(g, E_TAB, i) ? C_TEXT : C_LABEL, 1);
        x += w + 2;
    }
    if (g->msg[0]) text_r(g->msg, 472, TY + 5, C_TEXT, 1);
}

static void draw_cell(strum_gui *g, const cellbox *b, int dir)
{
    char buf[24], lb[16];
    bool editing = g->entry.on && g->entry.el.kind == E_CELL && same_ref(g->entry.el.r, b->r);
    bool dragging = g->drag.on && (same_ref(g->drag.el.r, b->r) ||
                                   (g->drag.sf2 && same_ref((cellref){ CK_FIELD, g->drag.sf2 }, b->r)));
    bool h = g->hover.kind == E_CELL && same_ref(g->hover.r, b->r) && !b->off;
    const uint32_t *dc = dir >= 0 ? k_dir[dir] : NULL;
    fill(b->x, b->y, b->w, b->h, editing ? C_EDIT : C_CELL);
    if (editing) rim(b->x, b->y, b->w, b->h, g->entry.bad ? C_ERR : C_TEXT);
    else if (dragging) rim(b->x, b->y, b->w, b->h, dc ? dc[HI] : C_TEXT);
    else if (h) rim(b->x, b->y, b->w, b->h, C_RIM);
    if (b->label) snprintf(lb, sizeof lb, "%s", b->label);
    else param_label(strum_param_index((uint32_t)b->r.id), lb, sizeof lb);
    text(lb, b->x + 4, b->y + 4, b->off ? C_DIM : dc ? dc[MID] : C_LABEL, 1);
    double v = cell_value(g, b->r);
    if (editing) {
        uint32_t c = g->entry.bad ? C_ERR : C_TEXT;
        text(g->entry.text, b->x + 4, b->y + 15, c, 2);
        fill(b->x + 4 + (int)strlen(g->entry.text) * 12, b->y + 15, 2, 14, C_TEXT);
    } else if (b->r.ck == CK_FIELD && b->r.id == STRUM_SF_STR) {
        int s = (int)v;
        for (int i = 0; i < 6; ++i) {
            bool on = s == STRUM_STR_ALL || (s == STRUM_STR_LOW && i < 3) || (s == STRUM_STR_HIGH && i >= 3);
            fill(b->x + 6, b->y + 14 + 3 * i, b->w - 12, 1, on ? (dc ? dc[HI] : C_TEXT) : C_RIM);
        }
    } else {
        cell_text(g, b->r, v, buf, sizeof buf);
        int z = tw(buf, 2) <= b->w - 8 ? 2 : 1;      /* длинное значение (имя пункта будущего параметра) — x1 */
        text(buf, b->x + 4, b->y + (z == 2 ? 15 : 19), b->off ? C_DIM : C_TEXT, z);
        const char *unit = NULL;
        if (b->r.ck == CK_FIELD && b->r.id == STRUM_SF_TIME) unit = "%";
        if (b->r.ck == CK_PARAM) { const pmeta *m = meta((uint32_t)b->r.id); if (m) unit = m->unit; }
        if (unit && z == 2) text(unit, b->x + 6 + tw(buf, 2), b->y + 21, C_LABEL, 1);
    }
    if (cell_is_list(b->r) && !editing) arrow_small(b->x + b->w - 10, b->y + 5, C_DIM);
}

static void draw_body(strum_gui *g)
{
    cellbox cb[MAX_CELLS];
    int n = layout_cells(g, cb), tab = g->m.view->tab;
    const strum_step *sp = &cur_pat(g)->step[cur_sel(g)];
    int dir = sp->type;
    for (int i = 0; i < n; ++i) draw_cell(g, &cb[i], tab == STRUM_TAB_STROKE && cb[i].r.ck == CK_FIELD ? dir : -1);
    char buf[96];
    if (tab == STRUM_TAB_STROKE) {
        if (sp->type == STRUM_STEP_REST)
            text("REST: NOTHING PLAYS ON THIS STEP. CLICK ITS SIGN ABOVE THE STRINGS TO CHANGE", 8, R1 + 12, C_DIM, 1);
        else if (g->m.view->link) {
            snprintf(buf, sizeof buf, "LINK: EDITS MOVE EVERY %s STROKE OF THIS SLOT BY THE SAME AMOUNT", k_dir_name[sp->type]);
            text(buf, 8, R1 + 38, C_DIM, 1);
        }
    } else if (tab == STRUM_TAB_CHORD) {
        int im = strum_param_index(ID_CHORD_MODE);
        bool off = im < 0 || P(g, im) < 0.5;
        text(off ? "OFF: THE HELD CHORD IS PLAYED AS IS" : "HOLD ONE KEY", 8, R1 + 38, C_DIM, 1);
    }
}

static void hint_of(strum_gui *g, char *buf, size_t cap);

static void draw_footer(strum_gui *g)
{
    char buf[128];
    fill(0, FY, W, 1, C_LINE);
    hint_of(g, buf, sizeof buf);
    buf[(W - 16) / 6] = 0;
    text(buf, 8, FY + 5, C_LABEL, 1);
}

static void draw_menu(strum_gui *g)
{
    if (!g->menu) return;
    int x = DVX, y = DVY + DVH, w = DVW, ih = 15, cur = (int)strum_param_clamp(STRUM_I_DIVISION, P(g, STRUM_I_DIVISION));
    fill(x, y, w, ih * STRUM_DIVISION_ITEMS + 2, C_CELL);
    rim(x, y, w, ih * STRUM_DIVISION_ITEMS + 2, C_TEXT);
    for (int i = 0; i < STRUM_DIVISION_ITEMS; ++i) {
        int iy = y + 1 + i * ih;
        if (i == cur) fill(x + 1, iy, w - 2, ih, C_TEXT);
        else if (hov(g, E_ITEM, i)) fill(x + 1, iy, w - 2, ih, C_RIM);
        text(strum_division_names[i], x + 6, iy + 4, i == cur ? C_BG : C_TEXT, 1);
    }
}

void strum_gui_render(strum_gui *g, uint32_t *px)
{
    g_px = px;
    const strum_pattern *pt = cur_pat(g);
    int len = pat_len(pt), sel = cur_sel(g);
    lanegeo lg;
    lane_geo(g, &lg, len);
    livestate lv;
    live_state(g, &lv);
    g->lane_n = lv.n > 0 ? lv.n : 6;
    g->live_busy = live_moving(&lv);
    fill(0, 0, W, H, C_BG);
    draw_header(g);
    draw_steps(g, &lg, pt, len, sel);
    draw_lane(g, &lg, pt, len, sel, &lv);
    draw_tabs(g);
    draw_body(g);
    draw_footer(g);
    draw_menu(g);
    g_px = NULL;
}

/* ---------- попадание мыши ---------- */

static bool in(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && y >= ry && x < rx + rw && y < ry + rh; }

static elem hit(strum_gui *g, int x, int y)
{
    elem e = { E_NONE, 0, { 0, 0 } };
    if (g->menu) {
        for (int i = 0; i < STRUM_DIVISION_ITEMS; ++i)
            if (in(x, y, DVX, DVY + DVH + 1 + i * 15, DVW, 15)) { e.kind = E_ITEM; e.i = i; return e; }
        return e;                              /* открытый список: щелчок мимо только закрывает */
    }
    if (in(x, y, DVX, DVY, DVW, DVH)) { e.kind = E_DIV; return e; }
    if (in(x, y, RELX, 3, 18, 18)) { e.kind = E_REL; return e; }
    if (in(x, y, 4, 3, 64, 18)) { e.kind = E_THRU; return e; }
    if (in(x, y, 0, HDY - 1, ORD_BX, 21)) { e.kind = E_TWELVE; return e; }   /* угол: 6 / 12, порядок, Legato */
    for (int i = 0; i < STRUM_SLOTS; ++i) if (in(x, y, SLOTX + 18 * i, 3, 16, 18)) { e.kind = E_SLOT; e.i = i; return e; }
    for (int i = 0; i < 2; ++i) if (in(x, y, IOX + 18 * i, 3, 16, 18)) { e.kind = E_IO; e.i = i; return e; }
    int len = pat_len(cur_pat(g));
    double sw = (double)LW / len;
    /* угол — три колонки без дыр на всю высоту y 24…44: 6 / 12 x 0…17 (выше), порядок 18…34, Legato 35…51 */
    if (in(x, y, LG_BX, HDY - 1, LX - LG_BX, 21)) { e.kind = E_LEGATO; return e; }
    if (in(x, y, ORD_BX, HDY - 1, LG_BX - ORD_BX, 21)) { e.kind = E_ORDBTN; return e; }
    if (g->order && in(x, y, LX, LY, LW, LH)) {         /* этап 20: окошко номера (±5 px) или колонка шага */
        int j = (int)floor((x - LX) / sw);
        if (j < 0) j = 0;
        if (j >= len) j = len - 1;
        e.kind = E_LANE; e.i = j; e.r = (cellref){ -1, 0 };
        if (cur_pat(g)->step[j].type == STRUM_STEP_REST) return e;
        lanegeo lg;
        lane_geo(g, &lg, len);
        int cx = ord_cx(&lg, j, len);
        for (int i = 0; i < 6; ++i)
            if (abs(x - cx) <= 5 && abs(y - row_y(i)) <= 5) { e.kind = E_ORD; e.r = (cellref){ CK_FIELD, i }; break; }
        return e;
    }
    if (in(x, y, 456, 38, 10, 12)) { e.kind = E_LEN; e.i = -1; return e; }
    if (in(x, y, 470, 38, 10, 12)) { e.kind = E_LEN; e.i = 1; return e; }
    if (in(x, y, 457, 25, 22, 12)) { e.kind = E_LENLBL; return e; }
    if (in(x, y, LX, HDY, LW, HDH) || in(x, y, LX, LY, LW, LH)) {
        int j = (int)floor((x - LX) / sw);
        if (j < 0) j = 0;
        if (j >= len) j = len - 1;
        e.kind = y < LY ? E_STEP : E_LANE; e.i = j;
        if (e.kind == E_LANE && j > 0 && lane_owns(g, j - 1, x)) e.i = j = j - 1;
        if (e.kind == E_LANE) { int z = lane_zone(g, j, x, y); e.r = (cellref){ z < 0 ? -1 : CK_FIELD, z < 0 ? 0 : z }; }
        return e;
    }
    int tx = 8;
    for (int i = 0; i < STRUM_TABS; ++i) {
        int w = tw(k_tab_name[i], 1) + 14;
        if (in(x, y, tx, TY, w, 14)) { e.kind = E_TAB; e.i = i; return e; }
        tx += w + 2;
    }
    cellbox cb[MAX_CELLS];
    int n = layout_cells(g, cb);
    for (int i = 0; i < n; ++i)
        if (!cb[i].off && in(x, y, cb[i].x, cb[i].y, cb[i].w, cb[i].h)) { e.kind = E_CELL; e.i = i; e.r = cb[i].r; return e; }
    return e;
}

/* ---------- подвал ---------- */

static void value_hint(strum_gui *g, cellref r, char *buf, size_t cap)
{
    char nm[48], v[24], d[24];
    cell_name(r, nm, sizeof nm);
    cell_text(g, r, cell_value(g, r), v, sizeof v);
    double dv;
    if (r.ck == CK_LINK) dv = 1;
    else if (r.ck == CK_FIELD) dv = r.id == STRUM_SF_STR ? 0 : fget((const strum_step[]){ strum_step_default(cur_pat(g)->step[cur_sel(g)].type) }, r.id);
    else dv = strum_param_def_at(strum_param_index((uint32_t)r.id))->def;
    cell_text(g, r, dv, d, sizeof d);
    if (cell_is_list(r)) snprintf(buf, cap, "%s %s. CLICK, WHEEL. DOUBLE-CLICK: %s", nm, v, d);
    else snprintf(buf, cap, "%s %s. DRAG, WHEEL, RIGHT-CLICK: TYPE. DOUBLE-CLICK: %s", nm, v, d);
}

static void hint_of(strum_gui *g, char *buf, size_t cap)
{
    char nm[48], v[24];
    buf[0] = 0;
    if (g->entry.on) {
        cellref r = g->entry.el.r;
        double lo, hi;
        cell_name(r, nm, sizeof nm);
        if (r.ck == CK_FIELD) frange(r.id, &lo, &hi);
        else { const strum_param_def *d = strum_param_def_at(strum_param_index((uint32_t)r.id)); lo = d->min; hi = d->max; }
        snprintf(buf, cap, "TYPE %s %g..%g. ENTER: SET. ESC: CANCEL", nm, lo, hi);
        return;
    }
    if (g->stuck[0]) { snprintf(buf, cap, "%s", g->stuck); return; }
    const elem *oe = g->drag.on ? &g->drag.el : &g->hover;
    if (oe->kind == E_ORD) {                            /* этап 20; струна по-гитарному: 1 — верхняя */
        int v = ord_of(&cur_pat(g)->step[oe->i], oe->r.id);
        char vs[8];
        if (v) snprintf(vs, sizeof vs, "%d", v); else snprintf(vs, sizeof vs, "OFF");
        if (g->drag.on) snprintf(buf, cap, "STEP %d STRING %d: %s", oe->i + 1, 6 - oe->r.id, vs);
        else snprintf(buf, cap, "STEP %d STRING %d: %s. DRAG/WHEEL: CHANGE, DOUBLE-CLICK: DEFAULT", oe->i + 1, 6 - oe->r.id, vs);
        return;
    }
    if (g->drag.on) {
        cell_name(g->drag.el.r, nm, sizeof nm);
        cell_text(g, g->drag.el.r, cell_value(g, g->drag.el.r), v, sizeof v);
        int n = snprintf(buf, cap, "%s %s", nm, v);
        if (g->drag.sf2 && n > 0 && (size_t)n < cap) {
            cellref r2 = { CK_FIELD, g->drag.sf2 };
            cell_name(r2, nm, sizeof nm);
            cell_text(g, r2, cell_value(g, r2), v, sizeof v);
            snprintf(buf + n, cap - (size_t)n, "  %s %s", nm, v);
        }
        return;
    }
    const elem *e = &g->hover;
    const strum_pattern *pt = cur_pat(g);
    int len = pat_len(pt);
    switch (e->kind) {
    case E_DIV:
        snprintf(buf, cap, "DIVISION %s: ONE STEP = HALF OF IT. CLICK: LIST. WHEEL: STEP",
                 strum_division_names[(int)strum_param_clamp(STRUM_I_DIVISION, P(g, STRUM_I_DIVISION))]);
        break;
    case E_ITEM: snprintf(buf, cap, "DIVISION %s", strum_division_names[e->i]); break;
    case E_IO: snprintf(buf, cap, "%s", e->i ? "LOAD BANK FROM A FILE" : "SAVE BANK OF 8 SLOTS TO A FILE"); break;
    case E_THRU:
        snprintf(buf, cap, "%s", P(g, STRUM_I_THRU) >= 0.5 ? "THRU - NOTES PASS UNCHANGED. CLICK TO STRUM"
                                                          : "STRUM ON - CLICK TO PASS NOTES THROUGH UNCHANGED");
        break;
    case E_TWELVE:
        snprintf(buf, cap, "%s", P(g, STRUM_I_TWELVE) >= 0.5 ? "12 STRINGS: EACH STRING ALSO SOUNDS AN OCTAVE UP. CLICK: 6"
                                                            : "6 STRINGS. CLICK: 12 - EACH STRING ALSO SOUNDS AN OCTAVE UP");
        break;
    case E_REL:
        snprintf(buf, cap, "%s", P(g, STRUM_I_RELEASE_STOPS) >= 0.5 ? "RELEASE STOPS ON: LETTING GO CANCELS UNPLAYED STRINGS"
                                                                   : "RELEASE STOPS OFF: THE STARTED STROKE PLAYS TO THE END");
        break;
    case E_SLOT: {
        char pat[STRUM_STEPS + 1];
        const strum_pattern *sp = &g->m.bank->slot[e->i];
        int n = pat_len(sp);
        for (int j = 0; j < n; ++j) pat[j] = "DUX-"[sp->step[j].type];
        pat[n] = 0;
        snprintf(buf, cap, "SLOT %d: %s. CLICK: SELECT. CTRL+CLICK: COPY SLOT %d HERE", e->i + 1, pat, cur_slot(g) + 1);
        break;
    }
    case E_STEP:
        snprintf(buf, cap, "STEP %d %s. CLICK: SELECT, AGAIN: CHANGE TYPE", e->i + 1, k_dir_name[pt->step[e->i].type]);
        break;
    case E_LEGATO:
        snprintf(buf, cap, "%s", P(g, STRUM_I_LEGATO) >= 0.5 ? "LEGATO: EACH NOTE LASTS UNTIL THE NEXT NOTE, GATE IS OFF. CLICK: GATE"
                                                            : "GATE SETS NOTE LENGTH. CLICK: LEGATO - EACH NOTE LASTS UNTIL THE NEXT");
        break;
    case E_ORDBTN:
        snprintf(buf, cap, "%s", g->order ? "STRING ORDER: DRAG OR WHEEL A NUMBER, 0 - OFF. CLICK: DONE"
                                          : "STRING ORDER: WHEN EACH STRING SOUNDS IN THE STROKE. CLICK: EDIT");
        break;
    case E_LANE: {
        const strum_step *sp = &pt->step[e->i];
        if (g->order && sp->type == STRUM_STEP_REST) { snprintf(buf, cap, "STEP %d REST: NO STRINGS", e->i + 1); break; }
        if (e->r.ck != CK_FIELD) { snprintf(buf, cap, "STEP %d %s. CLICK: SELECT", e->i + 1, k_dir_name[sp->type]); break; }
        if (e->r.id == STRUM_SF_SHAPE)
            snprintf(buf, cap, "STEP %d: SHAPE %.0f  TIME %.0f%%. DRAG: UP/DOWN SHAPE, LEFT/RIGHT TIME", e->i + 1,
                     sp->st.shape, sp->st.time);
        else
            snprintf(buf, cap, "STEP %d: %s %.0f. DRAG UP/DOWN. DOUBLE-CLICK: DEFAULT", e->i + 1,
                     field_label(e->r.id, sp->type), fget(sp, e->r.id));
        break;
    }
    case E_LEN:
        snprintf(buf, cap, e->i > 0 ? "STEPS IN THIS SLOT: %d. ADD ONE" : "STEPS IN THIS SLOT: %d. REMOVE THE LAST", len);
        break;
    case E_LENLBL: snprintf(buf, cap, "STEPS IN SLOT %d: %d OF 16", cur_slot(g) + 1, len); break;
    case E_TAB:
        if (g->m.view->tab == e->i) snprintf(buf, cap, "%s. CLICK AGAIN: NEXT", k_tab_name[e->i]);
        else snprintf(buf, cap, "OPEN %s", k_tab_name[e->i]);
        break;
    case E_CELL: value_hint(g, e->r, buf, cap); break;
    default: break;
    }
}

/* ---------- правка ---------- */

static void redraw(strum_gui *g)
{
    g->dirty = true;
    if (g->wnd) InvalidateRect(g->wnd, NULL, FALSE);
}

/* Параметр одним жестом (щелчок, колесо, сброс, ввод). */
static void edit_once(strum_gui *g, int idx, double v)
{
    v = strum_param_clamp(idx, v);
    if (v == P(g, idx)) return;
    g->m.edit(g->m.ctx, STRUM_EDIT_BEGIN, idx, v);
    g->m.edit(g->m.ctx, STRUM_EDIT_SET, idx, v);
    g->m.edit(g->m.ctx, STRUM_EDIT_END, idx, v);
    redraw(g);
}

static void bank_edited(strum_gui *g, bool first)
{
    g->m.bank_edited(g->m.ctx, first);
    redraw(g);
}

/* Поле удара: выбранный шаг получает want; при LINK — все удары того же типа в слоте сдвигаются на ту же
 * величину от base, сдвиг держит удар, первым дошедший до края (ui-concept, раздел 5). true — что-то изменилось. */
static bool field_edit(strum_gui *g, int sf, const double base[], double want, bool first)
{
    strum_pattern *pt = cur_pat(g);
    int len = pat_len(pt), sel = cur_sel(g), type = pt->step[sel].type;
    double lo, hi;
    frange(sf, &lo, &hi);
    want = floor(want + 0.5);
    if (want < lo) want = lo;
    if (want > hi) want = hi;
    bool group[STRUM_STEPS] = { false };
    for (int j = 0; j < len; ++j) group[j] = j == sel || (g->m.view->link && pt->step[j].type == type);
    double delta = want - base[sel], dmin = -1e9, dmax = 1e9;
    int stuck_lo = -1, stuck_hi = -1;
    if (!fabsolute(sf))
        for (int j = 0; j < len; ++j) {
            if (!group[j]) continue;
            if (lo - base[j] > dmin) { dmin = lo - base[j]; stuck_lo = j; }
            if (hi - base[j] < dmax) { dmax = hi - base[j]; stuck_hi = j; }
        }
    g->stuck[0] = 0;
    if (delta > dmax) { delta = dmax; if (stuck_hi != sel) snprintf(g->stuck, sizeof g->stuck, "LINK: STEP %d IS AT %g", stuck_hi + 1, hi); }
    if (delta < dmin) { delta = dmin; if (stuck_lo != sel) snprintf(g->stuck, sizeof g->stuck, "LINK: STEP %d IS AT %g", stuck_lo + 1, lo); }
    bool changed = false;
    for (int j = 0; j < len; ++j) {
        if (!group[j]) continue;
        double v = fabsolute(sf) ? want : base[j] + delta;
        if (fget(&pt->step[j], sf) != v) { fset(&pt->step[j], sf, v); changed = true; }
    }
    if (changed) bank_edited(g, first);
    else redraw(g);
    return changed;
}

/* Номер порядка струны i шага j (этап 20). Первая правка пишет номера по умолчанию и ставит pick; номера снова как по
 * умолчанию — pick 0. LINK номера не разносит. true — изменилось. */
static bool ord_set(strum_gui *g, int j, int i, int v, bool first)
{
    strum_step *sp = &cur_pat(g)->step[j];
    if (v < 0) v = 0;
    if (v > STRUM_ORD_MAX) v = STRUM_ORD_MAX;
    if (ord_of(sp, i) == v) return false;
    uint8_t d[STRUM_CHORD_NOTES];
    strum_step_default_ord(sp, d);
    if (!sp->pick) memcpy(sp->ord, d, sizeof d);
    sp->ord[i] = (uint8_t)v;
    sp->pick = memcmp(sp->ord, d, sizeof d) != 0;
    bank_edited(g, first);
    return true;
}

static void field_base(strum_gui *g, int sf, double base[])
{
    const strum_pattern *pt = cur_pat(g);
    for (int j = 0; j < STRUM_STEPS; ++j) base[j] = fget(&pt->step[j], sf);
}

static void field_once(strum_gui *g, int sf, double want)
{
    double base[STRUM_STEPS];
    field_base(g, sf, base);
    field_edit(g, sf, base, want, true);
}

static void set_cell(strum_gui *g, cellref r, double v)
{
    if (r.ck == CK_LINK) { g->m.view->link = v >= 0.5; redraw(g); return; }  /* вид: без mark_dirty */
    if (r.ck == CK_FIELD) { field_once(g, r.id, v); return; }
    edit_once(g, strum_param_index((uint32_t)r.id), v);
}

static void cell_default(strum_gui *g, cellref r)
{
    if (r.ck == CK_LINK) { set_cell(g, r, 1); return; }
    if (r.ck == CK_FIELD) {
        strum_step d = strum_step_default(cur_pat(g)->step[cur_sel(g)].type);
        set_cell(g, r, r.id == STRUM_SF_STR ? STRUM_STR_ALL : fget(&d, r.id));
        return;
    }
    int idx = strum_param_index((uint32_t)r.id);
    set_cell(g, r, strum_param_def_at(idx)->def);
}

static void list_range(cellref r, double *lo, double *hi)
{
    if (r.ck == CK_LINK) { *lo = 0; *hi = 1; return; }
    if (r.ck == CK_FIELD) { frange(r.id, lo, hi); return; }
    const strum_param_def *d = strum_param_def_at(strum_param_index((uint32_t)r.id));
    *lo = d->min; *hi = d->max;
}

/* ---------- протяжка ---------- */

static void drag_end(strum_gui *g)
{
    if (!g->drag.on) return;
    g->drag.on = false;                                  /* до ReleaseCapture: WM_CAPTURECHANGED не закроет второй раз */
    if (g->drag.el.r.ck == CK_PARAM && g->drag.begun) {
        int idx = strum_param_index((uint32_t)g->drag.el.r.id);
        g->m.edit(g->m.ctx, STRUM_EDIT_END, idx, P(g, idx));
    }
    g->stuck[0] = 0;
    if (g->wnd && GetCapture() == g->wnd) ReleaseCapture();
    redraw(g);
}

/* Протяжка ещё про те данные, с которых началась? Нет (лента сменила слот, state.load) — удар бросается без
 * записи старых чисел поверх новых, параметр закрывается END. */
static bool drag_valid(strum_gui *g)
{
    if (!g->drag.on) return false;
    bool loaded = *g->m.load_version != g->drag.load_version;
    if (g->drag.el.r.ck == CK_FIELD && (loaded || cur_slot(g) != g->drag.slot)) {
        g->drag.on = false;
        if (g->wnd && GetCapture() == g->wnd) ReleaseCapture();
        g->stuck[0] = 0;
        redraw(g);
        return false;
    }
    if (loaded) { drag_end(g); return false; }
    return true;
}

#define ORD_PPX 8        /* протяжка номера: 8 px на единицу, вверх — больше */
static void drag_move(strum_gui *g, int x, int y, bool fine)
{
    if (!drag_valid(g)) return;
    double dy = (g->drag.y0 - y) * (fine ? 0.2 : 1.0);
    if (g->drag.el.kind == E_ORD) {
        if (ord_set(g, g->drag.el.i, g->drag.el.r.id, (int)lround(g->drag.v0 + dy / ORD_PPX), !g->drag.dirty_sent))
            g->drag.dirty_sent = true;
        return;
    }
    cellref r = g->drag.el.r;
    if (r.ck == CK_PARAM) {
        int idx = strum_param_index((uint32_t)r.id);
        double v = strum_param_clamp(idx, quant(g->drag.v0 + dy * param_ppx(idx), param_q(idx)));
        if (v == P(g, idx)) return;
        if (!g->drag.begun) { g->m.edit(g->m.ctx, STRUM_EDIT_BEGIN, idx, v); g->drag.begun = true; }
        g->m.edit(g->m.ctx, STRUM_EDIT_SET, idx, v);
        redraw(g);
    } else if (r.ck == CK_FIELD) {
        if (field_edit(g, r.id, g->drag.base, g->drag.v0 + dy * fppx(r.id), !g->drag.dirty_sent)) g->drag.dirty_sent = true;
        if (g->drag.sf2) {                              /* лента: TIME по горизонтали — последняя нота идёт за мышью */
            char st[sizeof g->stuck];
            memcpy(st, g->stuck, sizeof st);
            double dx = (x - g->drag.x0) * (fine ? 0.2 : 1.0);
            lanegeo lg;
            lane_geo(g, &lg, pat_len(cur_pat(g)));
            double wpx = lane_window_px(g, &lg, g->drag.el.i);
            double d = dx * (wpx > 1 ? 100.0 / wpx : 1);    /* % окна; шагом 0.5, как ячейка TIME на 1 px */
            d = floor(d * 2 + 0.5) / 2;
            if (field_edit(g, g->drag.sf2, g->drag.base2, g->drag.v02 + d, !g->drag.dirty_sent)) g->drag.dirty_sent = true;
            if (!g->stuck[0]) memcpy(g->stuck, st, sizeof st);
        }
    }
}

/* ---------- ввод числа ---------- */

static void entry_close(strum_gui *g, bool accept)
{
    if (!g->entry.on) return;
    g->entry.on = false;
    if (accept && g->entry.text[0]) {
        char *end;
        double v = strtod(g->entry.text, &end);
        if (end != g->entry.text) set_cell(g, g->entry.el.r, v);   /* вне диапазона — к краю */
    }
#ifndef STRUM_VST3
    if (g->wnd && GetFocus() == g->wnd) SetFocus(g->entry.prev_focus && IsWindow(g->entry.prev_focus) ? g->entry.prev_focus : GetParent(g->wnd));
#endif
    redraw(g);
}

static void entry_open(strum_gui *g, elem e)
{
    g->entry.on = true; g->entry.el = e; g->entry.text[0] = 0; g->entry.bad = false;
#ifndef STRUM_VST3
    /* CLAP-хосты: клавиши — через фокус своего окна на время ввода (gui-tech 3.5). VST3 — через onKeyDown. */
    if (g->wnd) g->entry.prev_focus = SetFocus(g->wnd);
#endif
    redraw(g);
}

bool strum_gui_key(strum_gui *g, int ch, int code)
{
    if (g->menu && code == STRUM_KEY_ESC) { g->menu = false; redraw(g); return true; }
    if (!g->entry.on) return false;
    size_t n = strlen(g->entry.text);
    if (code == STRUM_KEY_ESC) { entry_close(g, false); return true; }
    if (code == STRUM_KEY_ENTER) { entry_close(g, true); return true; }
    if (code == STRUM_KEY_BACK) { if (n) g->entry.text[n - 1] = 0; }
    else if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '.') { if (n < 5) { g->entry.text[n] = (char)ch; g->entry.text[n + 1] = 0; } }
    else return false;
    char *end;
    double v = strtod(g->entry.text, &end), lo, hi;
    list_range(g->entry.el.r, &lo, &hi);
    g->entry.bad = end != g->entry.text && (v < lo || v > hi);
    redraw(g);
    return true;
}

/* ---------- файл банка (этап 10) ---------- */

static void say(strum_gui *g, const char *t)
{
    snprintf(g->msg, sizeof g->msg, "%s", t);
    g->msg_t = GetTickCount();
    redraw(g);
}

#ifdef STRUM_TEST_HOOKS
bool (*strum_gui_test_dialog)(void *ctx, bool save, wchar_t *path, int cap);
void *strum_gui_test_dialog_ctx;
#endif

/* Выбор файла. Тестовая сборка (STRUM_TEST_HOOKS, только gui_test): STRUM_TEST_BANKFILE подставляет путь вместо
 * окна Windows, крючок strum_gui_test_dialog стоит на месте окна (внутри него хост может звать что угодно). */
static bool pick_file(strum_gui *g, bool save, wchar_t *path, int cap)
{
#ifdef STRUM_TEST_HOOKS
    if (strum_gui_test_dialog) return strum_gui_test_dialog(strum_gui_test_dialog_ctx, save, path, cap);
    DWORD n = GetEnvironmentVariableW(L"STRUM_TEST_BANKFILE", path, (DWORD)cap);
    if (n > 0 && n < (DWORD)cap) return true;
#endif
    return save ? strum_bankfile_dialog_save(g->wnd, path, cap) : strum_bankfile_dialog_open(g->wnd, path, cap);
}

/* Дискета (save) и папка. Загрузка — правка банка, как правка удара: чужой или битый файл банк не трогает.
 * Окно выбора модальное: пока оно открыто, хост может уничтожить окно (gui.destroy) и сам плагин. Тогда
 * strum_gui_destroy только помечает g->dead, а free делаем здесь, ничего больше не трогая: ни g->m (банк плагина
 * может быть уже освобождён), ни окно. После вызова bank_file в on_down и wndproc кода нет — так и держать. */
static void bank_file(strum_gui *g, bool save)
{
    static strum_bank nb;
    static bool pinned;
    wchar_t path[MAX_PATH];
    if (g->in_dialog) return;                                   /* клавиши и таймер хоста идут и во время диалога */
    if (!pinned) {                                              /* хост может выгрузить DLL из вложенного цикла: */
        HMODULE m;                                              /* модуль остаётся в процессе до выхода */
        pinned = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                    (LPCWSTR)(void *)&pinned, &m) != 0;
    }
    g->in_dialog = true;
    bool picked = pick_file(g, save, path, MAX_PATH);
    g->in_dialog = false;
    if (g->dead) { free(g); return; }                           /* окна и плагина уже может не быть */
    if (!picked) return;                                        /* отмена */
    if (save) { say(g, strum_bankfile_save(path, g->m.bank) ? "BANK SAVED" : "SAVE FAILED"); return; }
    if (!strum_bankfile_load(path, &nb)) { say(g, "NOT A STRUM BANK FILE"); return; }
    *g->m.bank = nb;
    bank_edited(g, true);
    say(g, "BANK LOADED");
}

/* ---------- мышь ---------- */

/* Протяжка ячейки или удара на ленте: el.r — поле по вертикали, sf2 — по горизонтали (только лента). */
static void drag_start(strum_gui *g, elem e, int x, int y, int sf2)
{
    g->drag.on = true; g->drag.begun = false; g->drag.dirty_sent = false;
    g->drag.el = e; g->drag.x0 = x; g->drag.y0 = y; g->drag.v0 = cell_value(g, e.r); g->drag.slot = cur_slot(g);
    g->drag.load_version = *g->m.load_version;
    g->drag.sf2 = sf2;
    if (e.r.ck == CK_FIELD) field_base(g, e.r.id, g->drag.base);
    if (sf2) { g->drag.v02 = cell_value(g, (cellref){ CK_FIELD, sf2 }); field_base(g, sf2, g->drag.base2); }
    if (g->wnd) SetCapture(g->wnd);
    redraw(g);
}

static void on_down(strum_gui *g, int x, int y, bool ctrl, bool dbl)
{
    entry_close(g, true);                               /* щелчок мимо ввода — принять */
    if (g->menu) {
        elem e = hit(g, x, y);
        g->menu = false;
        if (e.kind == E_ITEM) edit_once(g, STRUM_I_DIVISION, e.i);
        redraw(g);
        return;
    }
    elem e = hit(g, x, y);
    bool again = dbl && same_elem(e, g->last_down);
    g->last_down = e;
    g->stuck[0] = 0;
    strum_pattern *pt = cur_pat(g);
    int len = pat_len(pt), slot = cur_slot(g);
    switch (e.kind) {
    case E_DIV: g->menu = true; redraw(g); break;
    case E_REL: edit_once(g, STRUM_I_RELEASE_STOPS, P(g, STRUM_I_RELEASE_STOPS) >= 0.5 ? 0 : 1); break;
    case E_THRU: edit_once(g, STRUM_I_THRU, P(g, STRUM_I_THRU) >= 0.5 ? 0 : 1); break;
    case E_TWELVE: edit_once(g, STRUM_I_TWELVE, P(g, STRUM_I_TWELVE) >= 0.5 ? 0 : 1); break;
    case E_IO: bank_file(g, e.i == 0); break;
    case E_SLOT:
        if (e.i == slot) break;
        if (ctrl) {                                     /* копия слота: сначала банк, потом Slot (как st_load) */
            g->m.bank->slot[e.i] = *pt;
            bank_edited(g, true);
            snprintf(g->msg, sizeof g->msg, "SLOT %d COPIED TO %d", slot + 1, e.i + 1);
            g->msg_t = GetTickCount();
        }
        edit_once(g, STRUM_I_SLOT, e.i);
        break;
    case E_STEP:
        if (cur_sel(g) == e.i) {                        /* повторный щелчок — следующий тип; STR, TIME, SHAPE остаются */
            strum_step *sp = &pt->step[e.i];
            strum_step ns = strum_step_default((sp->type + 1) % STRUM_STEP_TYPES);
            ns.str = sp->str;
            ns.st.time = sp->st.time;                   /* этап 14: вниз ↔ вверх — тот же удар; глушение и пауза */
            ns.st.shape = sp->st.shape;                 /* их не читают, по кругу они не теряются */
            ns.pick = sp->pick;                         /* этап 20: номера — моменты, при D ↔ U не зеркалятся */
            memcpy(ns.ord, sp->ord, sizeof ns.ord);
            ns.palm = sp->palm;                         /* этап 27: ладонь у X и паузы не читается, по кругу остаётся */
            *sp = ns;
            bank_edited(g, true);
        }
        g->m.view->sel = e.i; g->m.view->tab = STRUM_TAB_STROKE;
        redraw(g);
        break;
    case E_ORDBTN: g->order = !g->order; redraw(g); break;
    case E_LEGATO: edit_once(g, STRUM_I_LEGATO, P(g, STRUM_I_LEGATO) >= 0.5 ? 0 : 1); break;
    case E_ORD: {                                       /* этап 20: протяжка номера; двойной щелчок — по умолчанию */
        g->m.view->sel = e.i; g->m.view->tab = STRUM_TAB_STROKE;
        redraw(g);
        strum_step *sp = &pt->step[e.i];
        if (again) {
            uint8_t d[STRUM_CHORD_NOTES];
            strum_step_default_ord(sp, d);
            ord_set(g, e.i, e.r.id, d[e.r.id], true);
            break;
        }
        drag_start(g, e, x, y, 0);
        g->drag.v0 = ord_of(sp, e.r.id);
        break;
    }
    case E_LANE:                                        /* выбрать шаг; за удар — правка (этап 9) */
        g->m.view->sel = e.i; g->m.view->tab = STRUM_TAB_STROKE;
        redraw(g);
        if (e.r.ck != CK_FIELD) break;
        if (again) {                                    /* двойной щелчок — поля под мышью по умолчанию */
            cell_default(g, e.r);
            if (e.r.id == STRUM_SF_SHAPE) cell_default(g, (cellref){ CK_FIELD, STRUM_SF_TIME });
            break;
        }
        drag_start(g, e, x, y, e.r.id == STRUM_SF_SHAPE ? STRUM_SF_TIME : 0);
        break;
    case E_LEN: {
        int nl = len + e.i;
        if (nl < 1 || nl > STRUM_STEPS) break;
        pt->len = nl;                                   /* шаги за длиной хранятся: «+» возвращает прежний */
        bank_edited(g, true);
        cur_sel(g);
        break;
    }
    case E_TAB:
        g->m.view->tab = g->m.view->tab == e.i ? (e.i + 1) % STRUM_TABS : e.i;
        redraw(g);
        break;
    case E_CELL:
        if (again) { cell_default(g, e.r); break; }     /* двойной щелчок по тому же элементу — сброс */
        if (cell_is_list(e.r)) {
            double lo, hi, v = cell_value(g, e.r) + 1;
            list_range(e.r, &lo, &hi);
            set_cell(g, e.r, v > hi ? lo : v);
        } else drag_start(g, e, x, y, 0);
        break;
    default: break;
    }
}

static void on_wheel(strum_gui *g, int x, int y, int clicks, bool shift)
{
    if (g->drag.on || clicks == 0) return;
    entry_close(g, true);
    elem e = hit(g, x, y);
    int dir = clicks > 0 ? 1 : -1;
    for (int n = abs(clicks); n > 0; --n) {
        switch (e.kind) {
        case E_DIV: case E_ITEM: edit_once(g, STRUM_I_DIVISION, P(g, STRUM_I_DIVISION) - dir); break;   /* вверх — к 1/1 */
        case E_SLOT: edit_once(g, STRUM_I_SLOT, (cur_slot(g) - dir + STRUM_SLOTS) % STRUM_SLOTS); break;
        case E_ORD: ord_set(g, e.i, e.r.id, ord_of(&cur_pat(g)->step[e.i], e.r.id) + dir, true); break;   /* этап 20 */
        case E_CELL: {
            cellref r = e.r;
            double v = cell_value(g, r);
            if (cell_is_list(r)) { double lo, hi; list_range(r, &lo, &hi); v += dir; if (v < lo) v = lo; if (v > hi) v = hi; set_cell(g, r, v); }
            else if (r.ck == CK_FIELD) set_cell(g, r, v + dir * (shift ? 10 : 1));
            else {
                int idx = strum_param_index((uint32_t)r.id);
                const pmeta *m = meta((uint32_t)r.id);
                double st = m && m->wheel > 0 ? (shift ? m->wheel_shift : m->wheel) : param_ppx(idx) * (shift ? 50 : 5);
                set_cell(g, r, quant(v + dir * st, param_q(idx)));
            }
            break;
        }
        default: return;
        }
    }
}

static void on_right(strum_gui *g, int x, int y)
{
    entry_close(g, true);
    if (g->menu) { g->menu = false; redraw(g); return; }
    elem e = hit(g, x, y);
    if (e.kind == E_CELL && !cell_is_list(e.r)) entry_open(g, e);
}

static void on_move(strum_gui *g, int x, int y, bool shift)
{
    if (g->drag.on) { drag_move(g, x, y, shift); return; }
    elem e = (x >= 0 && y >= 0 && x < W && y < H) ? hit(g, x, y) : (elem){ E_NONE, 0, { 0, 0 } };
    if (!same_elem(e, g->hover)) { g->hover = e; g->stuck[0] = 0; redraw(g); }
}

/* ---------- окно ---------- */

static void tick(strum_gui *g)
{
    bool ch = false;
    for (int i = 0; i < STRUM_NPARAMS; ++i) { double v = P(g, i); if (v != g->snap_pv[i]) { g->snap_pv[i] = v; ch = true; } }
    double t = tempo(g);
    if (t != g->snap_tempo) { g->snap_tempo = t; ch = true; }
    if (*g->m.load_version != g->snap_load) {
        g->snap_load = *g->m.load_version; ch = true;
        entry_close(g, false);
    }
    if (g->msg[0] && GetTickCount() - g->msg_t > 2500) { g->msg[0] = 0; ch = true; }
    drag_valid(g);
    if (g->m.hits) {                                    /* новый удар или отмена — кадр; идёт игра — каждый тик */
        strum_hit hs[STRUM_HITRING];
        int nh = g->m.hits(g->m.ctx, hs);
        double sig = g->m.held && g->m.held(g->m.ctx) ? 0.5 : 0;
        for (int i = 0; i < nh; ++i) sig += hs[i].id * (isinf(hs[i].cancel) ? 1.0 : 3.0);
        if (sig != g->snap_live) { g->snap_live = sig; ch = true; }
        if (g->live_busy) ch = true;
    }
    if (ch) redraw(g);
}

static int scale_of(double k) { int s = (int)floor(k + 0.5); return s < 1 ? 1 : s > 3 ? 3 : s; }

static UINT dpi_of(HWND w)
{
    typedef UINT (WINAPI *fwin)(HWND);
    typedef UINT (WINAPI *fsys)(void);
    HMODULE u = GetModuleHandleA("user32.dll");
    FARPROC fw = u ? GetProcAddress(u, "GetDpiForWindow") : NULL, fs = u ? GetProcAddress(u, "GetDpiForSystem") : NULL;
    fwin gw; fsys gs;                                   /* Windows 10 1607+; на старых — LOGPIXELSX */
    memcpy(&gw, &fw, sizeof gw); memcpy(&gs, &fs, sizeof gs);
    if (w && gw) return gw(w);
    if (gs) return gs();
    HDC dc = GetDC(NULL); UINT d = (UINT)GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc);
    return d;
}

static void rescale(strum_gui *g)
{
    int s = g->k_host > 0 ? scale_of(g->k_host) : scale_of(dpi_of(g->wnd) / 96.0);
    glog(g, "gui scale", g->k_host, dpi_of(NULL), g->wnd ? dpi_of(g->wnd) : 0);
    if (s == g->s) return;
    g->s = s;
    if (g->wnd) {
        SetWindowPos(g->wnd, NULL, 0, 0, W * s, H * s, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (g->m.resize) g->m.resize(g->m.ctx, W * s, H * s);
    }
}

static void paint(strum_gui *g, HDC dc)
{
    if (g->dirty) { strum_gui_render(g, g->px); g->dirty = false; }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, W * g->s, H * g->s, 0, 0, W, H, g->px, &bi, DIB_RGB_COLORS, SRCCOPY);
}

#ifndef WM_DPICHANGED_AFTERPARENT
#define WM_DPICHANGED_AFTERPARENT 0x02E3
#endif

static LRESULT CALLBACK wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    strum_gui *g = (strum_gui *)GetWindowLongPtrA(w, GWLP_USERDATA);
    if (!g) return DefWindowProcA(w, msg, wp, lp);
    int x = (short)LOWORD(lp) / g->s, y = (short)HIWORD(lp) / g->s;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); paint(g, dc); EndPaint(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: g->dirty = true; paint(g, (HDC)wp); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: tick(g); return 0;
    case WM_LBUTTONDOWN: on_down(g, x, y, (wp & MK_CONTROL) != 0, false); return 0;
    case WM_LBUTTONDBLCLK: on_down(g, x, y, (wp & MK_CONTROL) != 0, true); return 0;
    case WM_LBUTTONUP: drag_end(g); return 0;
    case WM_CAPTURECHANGED: drag_end(g); return 0;
    case WM_RBUTTONDOWN: on_right(g, x, y); return 0;
    case WM_MOUSEMOVE:
        if (!g->tracking) {
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, w, 0 };
            g->tracking = TrackMouseEvent(&t) != 0;
        }
        on_move(g, x, y, (wp & MK_SHIFT) != 0);
        return 0;
    case WM_MOUSELEAVE:
        g->tracking = false;
        if (!g->drag.on) { g->hover = (elem){ E_NONE, 0, { 0, 0 } }; g->stuck[0] = 0; redraw(g); }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(w, &p);
        g->wheel_acc += (short)HIWORD(wp);
        int clicks = g->wheel_acc / WHEEL_DELTA;
        g->wheel_acc -= clicks * WHEEL_DELTA;
        on_wheel(g, p.x / g->s, p.y / g->s, clicks, (LOWORD(wp) & MK_SHIFT) != 0);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            bool lane = g->drag.on ? g->drag.el.kind == E_LANE : g->hover.kind == E_LANE && g->hover.r.ck == CK_FIELD;
            int sf = g->drag.on ? g->drag.el.r.id : g->hover.r.id;
            bool ns = g->drag.on || (g->hover.kind == E_CELL && !cell_is_list(g->hover.r)) || lane || g->hover.kind == E_ORD;
            bool all = lane && sf == STRUM_SF_SHAPE;      /* SHAPE и TIME — во все стороны */
            SetCursor(LoadCursor(NULL, all ? IDC_SIZEALL : ns ? IDC_SIZENS : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_CHAR: {
        int code = wp == 8 ? STRUM_KEY_BACK : wp == 13 ? STRUM_KEY_ENTER : wp == 27 ? STRUM_KEY_ESC : STRUM_KEY_NONE;
        if (strum_gui_key(g, code ? 0 : (int)wp, code)) return 0;
        break;
    }
    case WM_KILLFOCUS: if (g->entry.on) entry_close(g, true); return 0;
    case WM_DPICHANGED_AFTERPARENT: rescale(g); redraw(g); return 0;
    case WM_DESTROY:                                    /* хост уничтожил родителя раньше gui.destroy */
        drag_end(g);
        g->entry.on = false; g->menu = false;
        KillTimer(w, 1);
        SetWindowLongPtrA(w, GWLP_USERDATA, 0);
        g->wnd = NULL;
        glog(g, "gui WM_DESTROY", 0, 0, 0);
        return 0;
    default: break;
    }
    return DefWindowProcA(w, msg, wp, lp);
}

static HINSTANCE self_module(void)
{
    HMODULE m = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&g_class_users, &m);
    return m;
}

strum_gui *strum_gui_create(const strum_gui_model *m)
{
    strum_gui *g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->m = *m;
    g->s = 1;
    rescale(g);
    g->dirty = true;
    g->snap_load = *m->load_version;
    g->prev_now = -1;
    if (g_class_users++ == 0) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof wc);
        wc.style = CS_DBLCLKS; wc.lpfnWndProc = wndproc; wc.hInstance = self_module();
        wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = k_class;
        RegisterClassA(&wc);
    }
    return g;
}

void strum_gui_destroy(strum_gui *g)
{
    if (!g) return;
    if (g->wnd) DestroyWindow(g->wnd);
    if (--g_class_users == 0) UnregisterClassA(k_class, self_module());
    if (g->in_dialog) { g->dead = true; return; }               /* free — в bank_file, когда диалог вернётся */
    free(g);
}

void strum_gui_set_scale(strum_gui *g, double k) { g->k_host = k; rescale(g); }

void strum_gui_size(strum_gui *g, uint32_t *w, uint32_t *h) { *w = (uint32_t)(W * g->s); *h = (uint32_t)(H * g->s); }

bool strum_gui_set_parent(strum_gui *g, void *parent)
{
    if (g->wnd) { SetParent(g->wnd, (HWND)parent); return true; }
    g->wnd = CreateWindowExA(0, k_class, "", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, W * g->s, H * g->s,
                             (HWND)parent, NULL, self_module(), NULL);
    if (!g->wnd) return false;
    SetWindowLongPtrA(g->wnd, GWLP_USERDATA, (LONG_PTR)g);
    rescale(g);                                         /* DPI своего окна: режим, в котором хост держит окно */
    SetTimer(g->wnd, 1, 33, NULL);
    g->dirty = true;
    glog(g, "gui set_parent", g->s, 0, 0);
    if (g->visible) ShowWindow(g->wnd, SW_SHOWNA);
    return true;
}

void strum_gui_show(strum_gui *g, bool on)
{
    g->visible = on;
    if (!g->wnd) return;
    ShowWindow(g->wnd, on ? SW_SHOWNA : SW_HIDE);
    if (on) { g->prev_now = -1; SetTimer(g->wnd, 1, 33, NULL); redraw(g); }
    else { drag_end(g); KillTimer(g->wnd, 1); }
}
