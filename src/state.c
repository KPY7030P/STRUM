#include "state.h"
#include <string.h>

static void put32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *b) { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= (uint32_t)b[i] << (8 * i); return v; }
static void put64(uint8_t *b, double d) { uint64_t v; memcpy(&v, &d, 8); for (int i = 0; i < 8; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static double get64(const uint8_t *b) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (8 * i); double d; memcpy(&d, &v, 8); return d; }

size_t strum_state_save(const strum_params *p, uint8_t *buf, size_t cap)
{
    size_t need = STRUM_STATE_MAX_BYTES;
    if (cap < need) return 0;
    memcpy(buf, "STRM", 4);
    put32(buf + 4, STRUM_STATE_VERSION);
    put32(buf + 8, STRUM_STATE_BLOCK_PARAMS);
    put32(buf + 12, (uint32_t)(4 + STRUM_NPARAMS * 12));
    put32(buf + 16, STRUM_NPARAMS);
    uint8_t *q = buf + 20;
    for (int i = 0; i < STRUM_NPARAMS; ++i, q += 12) {
        put32(q, strum_param_def_at(i)->id);
        put64(q + 4, p->v[i]);
    }
    return need;
}

bool strum_state_load(strum_params *p, const uint8_t *buf, size_t len)
{
    if (len < 8 || memcmp(buf, "STRM", 4) || get32(buf + 4) != STRUM_STATE_VERSION) return false;
    strum_params r;
    strum_params_defaults(&r);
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
        }
        at += blen;
    }
    *p = r;
    return true;
}
