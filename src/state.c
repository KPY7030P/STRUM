#include "state.h"
#include <math.h>
#include <string.h>

static void put32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *b) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= (uint32_t)b[i] << (8 * i); return v; }
static void put64(uint8_t *b, double d) { uint64_t v; memcpy(&v, &d, 8); for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static double get64(const uint8_t *b) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (8 * i); double d; memcpy(&d, &v, 8); return d; }

/* ---------- поля шага ---------- */

static double clampd(double v, double lo, double hi, double def)
{
    if (!(v == v)) return def;
    return v < lo ? lo : v > hi ? hi : v;
}
static int clampi(double v, int lo, int hi, int def) { return (int)floor(clampd(v, lo, hi, def) + 0.5); }

/* Окно удара старых проектов: 0.95 · 250 мс (полупериод 1/4 на 120 BPM) — так звучал заводской бой. */
#define STRUM_OLD_WINDOW_MS 237.5

static double step_field(const strum_step *s, uint32_t f)
{
    switch (f) {
    case STRUM_SF_TYPE:  return s->type;
    case STRUM_SF_STR:   return s->str;
    case STRUM_SF_TIME:  return s->st.time;
    case STRUM_SF_SHAPE: return s->st.shape;
    case STRUM_SF_START: return s->st.start;
    case STRUM_SF_END:   return s->st.end;
    case STRUM_SF_PICK:  return s->pick;
    case STRUM_SF_PALM:  return s->palm;
    default:             return f >= STRUM_SF_ORD1 && f <= STRUM_SF_ORD6 ? s->ord[f - STRUM_SF_ORD1] : 0;
    }
}

static void set_step_field(strum_step *s, uint32_t f, double v)
{
    switch (f) {
    case STRUM_SF_STR:   s->str = clampi(v, 0, STRUM_STR_N - 1, s->str); break;
    case STRUM_SF_TIME:  s->st.time = clampd(v, 0, 100, s->st.time); break;
    case STRUM_SF_TIME_MS:                                 /* TIME в мс (до этапа 14): % окна по 120 BPM и 1/4 — */
        if (s->type != STRUM_STEP_D && s->type != STRUM_STEP_U) break;   /* окно 237.5 мс (DECISIONS); у глушения и */
        s->st.time = floor(clampd(v, 0, 200, 0) / STRUM_OLD_WINDOW_MS * 100 + 0.5);   /* паузы — по умолчанию */
        if (s->st.time > 100) s->st.time = 100;
        break;
    case STRUM_SF_SHAPE: s->st.shape = clampd(v, -100, 100, s->st.shape); break;
    case STRUM_SF_START: s->st.start = clampd(v, 0, 127, s->st.start); break;
    case STRUM_SF_END:   s->st.end = clampd(v, 0, 127, s->st.end); break;
    case STRUM_SF_PICK:  s->pick = clampi(v, 0, 1, s->pick); break;
    case STRUM_SF_PALM:  s->palm = clampi(v, 0, 1, s->palm); break;
    default:                                               /* неизвестное поле пропускается */
        if (f >= STRUM_SF_ORD1 && f <= STRUM_SF_ORD6)
            s->ord[f - STRUM_SF_ORD1] = (uint8_t)clampi(v, 0, STRUM_ORD_MAX, s->ord[f - STRUM_SF_ORD1]);
        break;
    }
}

/* ---------- сохранение ---------- */

void strum_view_defaults(strum_view *v) { v->tab = STRUM_TAB_STROKE; v->sel = 0; v->link = 1; }

/* Блок BANK целиком (STRUM_STATE_BANK_BYTES байт); возвращает конец. */
static uint8_t *write_bank_block(uint8_t *q, const strum_bank *b)
{
    put32(q, STRUM_STATE_BLOCK_BANK);
    put32(q + 4, (uint32_t)(STRUM_STATE_BANK_BYTES - 8));
    put32(q + 8, STRUM_SLOTS);
    q += 12;
    for (int s = 0; s < STRUM_SLOTS; ++s) {
        const strum_pattern *pt = &b->slot[s];
        put32(q, (uint32_t)pt->len);
        put32(q + 4, STRUM_STEPS);
        q += 8;
        for (int k = 0; k < STRUM_STEPS; ++k) {
            static const uint32_t k_fields[STRUM_SF_N] = { STRUM_SF_TYPE, STRUM_SF_STR, STRUM_SF_TIME, STRUM_SF_SHAPE,
                                                            STRUM_SF_START, STRUM_SF_END, STRUM_SF_PICK,
                                                            STRUM_SF_ORD1, STRUM_SF_ORD1 + 1, STRUM_SF_ORD1 + 2,
                                                            STRUM_SF_ORD1 + 3, STRUM_SF_ORD1 + 4, STRUM_SF_ORD6,
                                                            STRUM_SF_PALM };
            put32(q, STRUM_SF_N);
            q += 4;
            for (int i = 0; i < STRUM_SF_N; ++i, q += 12) {
                put32(q, k_fields[i]);
                put64(q + 4, step_field(&pt->step[k], k_fields[i]));
            }
        }
    }
    return q;
}

size_t strum_state_save(const strum_params *p, const strum_bank *b, uint8_t *buf, size_t cap)
{
    return strum_state_save_view(p, b, NULL, buf, cap);
}

size_t strum_state_save_view(const strum_params *p, const strum_bank *b, const strum_view *view, uint8_t *buf, size_t cap)
{
    size_t need = STRUM_STATE_MAX_BYTES - (view ? 0 : STRUM_STATE_VIEW_BYTES);
    if (cap < need) return 0;
    memcpy(buf, "STRM", 4);
    put32(buf + 4, STRUM_STATE_VERSION);
    uint8_t *q = buf + 8;
    put32(q, STRUM_STATE_BLOCK_PARAMS);
    put32(q + 4, (uint32_t)(4 + STRUM_NPARAMS * 12));
    put32(q + 8, STRUM_NPARAMS);
    q += 12;
    for (int i = 0; i < STRUM_NPARAMS; ++i, q += 12) {
        put32(q, strum_param_def_at(i)->id);
        put64(q + 4, p->v[i]);
    }
    if (view) {
        const double vf[STRUM_VF_N] = { view->tab, view->sel, view->link };
        put32(q, STRUM_STATE_BLOCK_VIEW);
        put32(q + 4, (uint32_t)(STRUM_STATE_VIEW_BYTES - 8));
        put32(q + 8, STRUM_VF_N);
        q += 12;
        for (uint32_t f = 1; f <= STRUM_VF_N; ++f, q += 12) { put32(q, f); put64(q + 4, vf[f - 1]); }
    }
    q = write_bank_block(q, b);
    return (size_t)(q - buf);
}

/* ---------- чтение ---------- */

/* Блок BANK в b (b уже заводской). false — повреждён. */
static bool load_bank(strum_bank *b, const uint8_t *d, uint32_t blen)
{
    if (blen < 4) return false;
    uint32_t ns = get32(d), at = 4;
    for (uint32_t s = 0; s < ns; ++s) {
        if (blen - at < 8) return false;
        uint32_t len = get32(d + at), nk = get32(d + at + 4);
        at += 8;
        strum_pattern *pt = s < STRUM_SLOTS ? &b->slot[s] : NULL;    /* слоты сверх 8 пропускаются */
        if (pt) pt->len = len < 1 ? 1 : len > STRUM_STEPS ? STRUM_STEPS : (int)len;
        for (uint32_t k = 0; k < nk; ++k) {
            if (blen - at < 4) return false;
            uint32_t np = get32(d + at);
            at += 4;
            if (np > (blen - at) / 12) return false;
            const uint8_t *pr = d + at;
            at += np * 12;
            if (!pt || k >= STRUM_STEPS) continue;
            strum_step *st = &pt->step[k];
            for (uint32_t i = 0; i < np; ++i)               /* тип первым: от него настройки по умолчанию */
                if (get32(pr + i * 12) == STRUM_SF_TYPE)
                    *st = strum_step_default(clampi(get64(pr + i * 12 + 4), 0, STRUM_STEP_TYPES - 1, STRUM_STEP_REST));
            for (uint32_t i = 0; i < np; ++i) set_step_field(st, get32(pr + i * 12), get64(pr + i * 12 + 4));
        }
    }
    return true;
}

bool strum_state_load(strum_params *p, strum_bank *b, const uint8_t *buf, size_t len)
{
    return strum_state_load_view(p, b, NULL, buf, len);
}

bool strum_state_load_view(strum_params *p, strum_bank *b, strum_view *view, const uint8_t *buf, size_t len)
{
    if (len < 8 || memcmp(buf, "STRM", 4) || get32(buf + 4) != STRUM_STATE_VERSION) return false;
    strum_params r;
    strum_params_defaults(&r);
    strum_bank rb = strum_factory_bank;                     /* ~5 КБ */
    strum_view rv;
    strum_view_defaults(&rv);
    size_t at = 8;
    while (at < len) {
        if (len - at < 8) return false;
        uint32_t type = get32(buf + at), blen = get32(buf + at + 4);
        at += 8;
        if (blen > len - at) return false;
        const uint8_t *d = buf + at;
        if (type == STRUM_STATE_BLOCK_PARAMS) {
            if (blen < 4) return false;
            uint32_t n = get32(d);
            if (n > (blen - 4) / 12) return false;
            for (uint32_t k = 0; k < n; ++k) {
                int idx = strum_param_index(get32(d + 4 + k * 12));
                if (idx >= 0) r.v[idx] = strum_param_clamp(idx, get64(d + 8 + k * 12));
            }
        } else if (type == STRUM_STATE_BLOCK_VIEW) {
            if (blen < 4) return false;
            uint32_t n = get32(d);
            if (n > (blen - 4) / 12) return false;
            for (uint32_t k = 0; k < n; ++k) {
                uint32_t f = get32(d + 4 + k * 12);
                double v = get64(d + 8 + k * 12);
                if (f == STRUM_VF_TAB)  rv.tab = clampi(v, 0, STRUM_TABS - 1, rv.tab);
                if (f == STRUM_VF_SEL)  rv.sel = clampi(v, 0, STRUM_STEPS - 1, rv.sel);
                if (f == STRUM_VF_LINK) rv.link = clampi(v, 0, 1, rv.link);
            }
        } else if (type == STRUM_STATE_BLOCK_BANK) {
            if (!load_bank(&rb, d, blen)) return false;
        }
        at += blen;
    }
    *p = r;
    *b = rb;
    if (view) *view = rv;
    return true;
}

/* ---------- файл банка: заголовок и один блок BANK ---------- */

size_t strum_state_save_bank(const strum_bank *b, uint8_t *buf, size_t cap)
{
    if (cap < STRUM_STATE_BANK_FILE_BYTES) return 0;
    memcpy(buf, "STRM", 4);
    put32(buf + 4, STRUM_STATE_VERSION);
    return (size_t)(write_bank_block(buf + 8, b) - buf);
}

bool strum_state_load_bank(strum_bank *b, const uint8_t *buf, size_t len)
{
    if (len < 8 || memcmp(buf, "STRM", 4) || get32(buf + 4) != STRUM_STATE_VERSION) return false;
    strum_bank rb = strum_factory_bank;
    bool have = false;
    size_t at = 8;
    while (at < len) {
        if (len - at < 8) return false;
        uint32_t type = get32(buf + at), blen = get32(buf + at + 4);
        at += 8;
        if (blen > len - at) return false;
        if (type == STRUM_STATE_BLOCK_BANK) {
            if (have || blen < 4 || get32(buf + at) == 0) return false;     /* 0 слотов — не банк, а битый файл */
            if (!load_bank(&rb, buf + at, blen)) return false;
            have = true;
        }
        at += blen;
    }
    if (!have) return false;                                /* нет блока BANK — это не файл банка */
    *b = rb;
    return true;
}
