/* Сохранение проекта: "STRM" | версия u32 | блоки (тип u32, длина u32, данные). Little-endian.
 * Блок 1 PARAMS: число пар u32, затем пары (id u32, значение f64).
 * Блок 2 VIEW (этап 8, вид окна): число пар u32, затем пары (поле u32, значение f64), как у шага.
 * Блок 3 BANK (этап 4): число слотов u32; у слота: длина u32, число шагов u32; у шага: число пар u32, затем
 *   пары (поле u32, значение f64). Новое поле шага встаёт без смены версии. */
#ifndef STRUM_STATE_H
#define STRUM_STATE_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "params.h"
#include "bank.h"

#define STRUM_STATE_VERSION      1
#define STRUM_STATE_BLOCK_PARAMS 1
#define STRUM_STATE_BLOCK_VIEW   2
#define STRUM_STATE_BLOCK_BANK   3

/* Поля шага в блоке BANK. Номера стабильны навсегда, как id параметров. Поле 3 — TIME в мс (этапы 4-13): больше не
 * пишется, при загрузке — см. state.c. Поле 7 — TIME в % окна удара (этап 14). Поля 8-14 — порядок струн (этап 20):
 * нет их (старые проекты и файлы банка) — pick 0, звук как раньше. STRUM_SF_N — сколько полей пишется. */
enum { STRUM_SF_TYPE = 1, STRUM_SF_STR, STRUM_SF_TIME_MS, STRUM_SF_SHAPE, STRUM_SF_START, STRUM_SF_END, STRUM_SF_TIME,
       STRUM_SF_PICK, STRUM_SF_ORD1, STRUM_SF_ORD6 = STRUM_SF_ORD1 + 5,   /* этап 20: порядок, ORD1 — низкая струна */
       STRUM_SF_PALM,                                                    /* этап 27: глушение ладонью, нет — 0 */
       STRUM_SF_N = 14 };

/* Вид окна: только окно, ядро о нём не знает (docs/design/gui-tech.md, 4.4). Поля блока VIEW — навсегда. */
enum { STRUM_VF_TAB = 1, STRUM_VF_SEL, STRUM_VF_LINK, STRUM_VF_N = 3 };
enum { STRUM_TAB_CHORD, STRUM_TAB_STROKE, STRUM_TAB_FEEL, STRUM_TABS };
typedef struct {
    int tab;    /* STRUM_TAB_*, по умолчанию STROKE */
    int sel;    /* выбранный шаг 0…15 (один на все слоты) */
    int link;   /* LINK: правка удара двигает все удары того же типа в слоте; по умолчанию 1 */
} strum_view;
void strum_view_defaults(strum_view *v);

#define STRUM_STATE_PARAMS_BYTES (12 + STRUM_NPARAMS * 12)
#define STRUM_STATE_BANK_BYTES   (12 + STRUM_SLOTS * (8 + STRUM_STEPS * (4 + STRUM_SF_N * 12)))
#define STRUM_STATE_VIEW_BYTES   (12 + STRUM_VF_N * 12)
#define STRUM_STATE_BANK_FILE_BYTES (8 + STRUM_STATE_BANK_BYTES)
#define STRUM_STATE_MAX_BYTES    (8 + STRUM_STATE_PARAMS_BYTES + STRUM_STATE_VIEW_BYTES + STRUM_STATE_BANK_BYTES)

/* Возвращает число байт (0, если cap мало). view NULL — без блока VIEW. */
size_t strum_state_save(const strum_params *p, const strum_bank *b, uint8_t *buf, size_t cap);
size_t strum_state_save_view(const strum_params *p, const strum_bank *b, const strum_view *view, uint8_t *buf, size_t cap);
/* Неизвестные блоки, id и поля пропускаются; отсутствующий id — дефолт; нет блока BANK (проект этапов 1-3) —
 * заводской банк; отсутствующие слоты и шаги — заводские, отсутствующее поле шага — по умолчанию для его типа.
 * Значения обрезаются. Повреждённые данные отвергаются целиком: p и b не меняются, false. */
bool   strum_state_load(strum_params *p, strum_bank *b, const uint8_t *buf, size_t len);
/* То же и вид окна: нет блока VIEW (проекты до этапа 8) — вид по умолчанию. view NULL — блок пропускается. */
bool   strum_state_load_view(strum_params *p, strum_bank *b, strum_view *view, const uint8_t *buf, size_t len);

/* Файл банка (этап 10): заголовок и один блок BANK, тот же код, что в проекте. Возвращает число байт (0, если cap мало). */
size_t strum_state_save_bank(const strum_bank *b, uint8_t *buf, size_t cap);
/* Нет заголовка, чужая версия, нет блока BANK, обрезан или повреждён — false, b не меняется. */
bool   strum_state_load_bank(strum_bank *b, const uint8_t *buf, size_t len);

#endif
