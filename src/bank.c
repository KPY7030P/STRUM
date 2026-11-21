#include "bank.h"

/* Шаги по умолчанию (макет v4, STEPDEF): TIME мс, SHAPE, START, END. */
#define ST_D  { 45, 20, 100, 81 }
#define ST_U  { 30,  0, 108, 96 }
#define ST_X  {  6,  0,  70, 60 }
#define ST_R  {  0,  0,   0,  0 }
#define D  { STRUM_STEP_D,    STRUM_STR_ALL,  ST_D }
#define U  { STRUM_STEP_U,    STRUM_STR_ALL,  ST_U }
#define X  { STRUM_STEP_X,    STRUM_STR_ALL,  ST_X }
#define R  { STRUM_STEP_REST, STRUM_STR_ALL,  ST_R }
#define DL { STRUM_STEP_D,    STRUM_STR_LOW,  ST_D }
#define UH { STRUM_STEP_U,    STRUM_STR_HIGH, ST_U }
/* шаги за длиной рисунка — паузы */
#define PAD R, R, R, R, R, R, R, R, R, R, R, R, R, R

const strum_bank strum_factory_bank = { {
    {  2, { D, U, PAD } },                                         /* 1 DU — бой этапа 3 */
    {  8, { D, R, D, U, R, U, D, U, R, R, R, R, R, R, R, R } },    /* 2 D-DU-UDU «шестёрка» */
    {  8, { D, U, X, U, D, U, X, U, R, R, R, R, R, R, R, R } },    /* 3 DUXUDUXU с глушением */
    {  8, { R, UH, R, UH, R, UH, R, UH, R, R, R, R, R, R, R, R } },/* 4 -U-U-U-U, вверх по верхним */
    {  8, { D, D, U, D, D, U, D, U, R, R, R, R, R, R, R, R } },    /* 5 DDUDDUDU */
    { 16, { D, R, D, U, X, U, D, U, D, R, D, U, X, U, D, U } },    /* 6 D-DUXUDUD-DUXUDU */
    {  2, { DL, UH, PAD } },                                       /* 7 DU: вниз по нижним, вверх по верхним */
    {  6, { D, R, D, U, R, U, R, R, R, R, R, R, R, R, R, R } },    /* 8 D-DU-U: 3 доли, не кратно такту */
} };

strum_step strum_step_default(int type)
{
    static const strum_step k[STRUM_STEP_TYPES] = { D, U, X, R };
    return k[type >= 0 && type < STRUM_STEP_TYPES ? type : STRUM_STEP_REST];
}

/* ---------- тройной буфер ---------- */

#define STRUM_BANK3_NEW 4u

void strum_bank3_init(strum_bank3 *t, const strum_bank *b)
{
    for (int i = 0; i < 3; ++i) t->buf[i] = *b;
    t->w = 0; t->r = 2;
    atomic_init(&t->mid, 1u);
}

void strum_bank3_publish(strum_bank3 *t, const strum_bank *b)
{
    t->buf[t->w] = *b;
    unsigned old = atomic_exchange_explicit(&t->mid, t->w | STRUM_BANK3_NEW, memory_order_acq_rel);
    t->w = old & 3u;
}

const strum_bank *strum_bank3_acquire(strum_bank3 *t)
{
    if (atomic_load_explicit(&t->mid, memory_order_relaxed) & STRUM_BANK3_NEW) {
        unsigned old = atomic_exchange_explicit(&t->mid, t->r, memory_order_acq_rel);
        t->r = old & 3u;
    }
    return &t->buf[t->r];
}
