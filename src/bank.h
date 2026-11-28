/* Рисунки боя: 8 слотов по 16 шагов (данные рисунка, не параметры хоста — DECISIONS, решение (б)).
 * Тройной буфер банка между главным потоком и аудиопотоком. */
#ifndef STRUM_BANK_H
#define STRUM_BANK_H
#include <stdatomic.h>
#include "curve.h"

#define STRUM_SLOTS 8
#define STRUM_STEPS 16

/* Тип шага: удар вниз, вверх, глушение, пауза (удара нет, сетка идёт). */
enum { STRUM_STEP_D, STRUM_STEP_U, STRUM_STEP_X, STRUM_STEP_REST, STRUM_STEP_TYPES };
/* Струны шага: все, нижние 3, верхние 3 (по высоте; в аккорде из 3 и меньше — все). */
enum { STRUM_STR_ALL, STRUM_STR_LOW, STRUM_STR_HIGH, STRUM_STR_N };

/* Порядок струн (этап 20): ord[i] — номер струны i по высоте (0 — низкая), 0…6: момент внутри удара; 0 — не
 * играет, одинаковые — вместе. pick 0 — номеров не трогали: порядок от направления и STR (как до этапа 20), ord не
 * читается. Поля в конце: литералы {type, str, st} дают pick 0. */
#define STRUM_ORD_MAX 6
typedef struct {
    int          type;   /* STRUM_STEP_* */
    int          str;    /* STRUM_STR_*; при pick 1 не читается */
    strum_stroke st;     /* TIME, SHAPE, START, END; у глушения играет только START */
    int          pick;   /* 1 — порядок задан номерами ord */
    uint8_t      ord[STRUM_CHORD_NOTES];
    int          palm;   /* этап 27: 1 — удар D / U глушится ладонью (STRUM_PALM_*); у X и паузы не читается */
} strum_step;

typedef struct {
    int        len;                 /* 1…16 шагов; шаг = полупериод Division */
    strum_step step[STRUM_STEPS];   /* шаги за len тоже хранятся: окно потом удлиняет рисунок */
} strum_pattern;

typedef struct { strum_pattern slot[STRUM_SLOTS]; } strum_bank;

/* Заводской банк (рисунки макета v4; слоты 4, 7, 8 — DECISIONS «Этап 4: исполнение»). */
extern const strum_bank strum_factory_bank;
/* Шаг типа type с настройками по умолчанию (TIME 100 %, SHAPE 80, силы макета v4), струны — все. */
strum_step strum_step_default(int type);
/* Номера по умолчанию на образце из 6 струн: от направления и STR (вниз — снизу 1, 2…; вверх — сверху), вне STR 0.
 * У паузы — нули. Окно показывает их, пока pick 0; первая правка номера пишет их в ord. */
void strum_step_default_ord(const strum_step *sp, uint8_t ord[STRUM_CHORD_NOTES]);

/* Тройной буфер: пишет один поток (главный), читает один (аудио). Никто не ждёт, рваной копии не бывает. */
typedef struct {
    strum_bank   buf[3];
    atomic_uint  mid;    /* индекс средней копии | STRUM_BANK3_NEW */
    unsigned     w, r;   /* своя копия писателя и читателя */
} strum_bank3;

void strum_bank3_init(strum_bank3 *t, const strum_bank *b);
/* Писатель: копирует b в свою копию и меняет её местами со средней. */
void strum_bank3_publish(strum_bank3 *t, const strum_bank *b);
/* Читатель: если есть новое — берёт среднюю копию себе. Возвращает свою копию. */
const strum_bank *strum_bank3_acquire(strum_bank3 *t);

#endif
