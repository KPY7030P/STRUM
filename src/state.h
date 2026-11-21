/* Сохранение проекта: "STRM" | версия u32 | блоки (тип u32, длина u32, данные). Little-endian.
 * Блок 1 PARAMS: число пар u32, затем пары (id u32, значение f64).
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
#define STRUM_STATE_BLOCK_BANK   3     /* 2 — VIEW (вид окна), за этапом окна */

/* Поля шага в блоке BANK. Номера стабильны навсегда, как id параметров. */
enum { STRUM_SF_TYPE = 1, STRUM_SF_STR, STRUM_SF_TIME, STRUM_SF_SHAPE, STRUM_SF_START, STRUM_SF_END, STRUM_SF_N = 6 };

#define STRUM_STATE_PARAMS_BYTES (12 + STRUM_NPARAMS * 12)
#define STRUM_STATE_BANK_BYTES   (12 + STRUM_SLOTS * (8 + STRUM_STEPS * (4 + STRUM_SF_N * 12)))
#define STRUM_STATE_MAX_BYTES    (8 + STRUM_STATE_PARAMS_BYTES + STRUM_STATE_BANK_BYTES)

/* Возвращает число байт (0, если cap мало). */
size_t strum_state_save(const strum_params *p, const strum_bank *b, uint8_t *buf, size_t cap);
/* Неизвестные блоки, id и поля пропускаются; отсутствующий id — дефолт; нет блока BANK (проект этапов 1-3) —
 * заводской банк; отсутствующие слоты и шаги — заводские, отсутствующее поле шага — по умолчанию для его типа.
 * Значения обрезаются. Повреждённые данные отвергаются целиком: p и b не меняются, false. */
bool   strum_state_load(strum_params *p, strum_bank *b, const uint8_t *buf, size_t len);

#endif
