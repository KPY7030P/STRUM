/* Сохранение проекта: "STRM" | версия u32 | блоки (тип u32, длина u32, данные). Little-endian.
 * Блок 1 PARAMS: число пар u32, затем пары (id u32, значение f64). */
#ifndef STRUM_STATE_H
#define STRUM_STATE_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "params.h"

#define STRUM_STATE_VERSION     1
#define STRUM_STATE_BLOCK_PARAMS 1
#define STRUM_STATE_MAX_BYTES   (20 + STRUM_NPARAMS * 12)

/* Возвращает число байт (0, если cap мало). */
size_t strum_state_save(const strum_params *p, uint8_t *buf, size_t cap);
/* Неизвестные блоки и id пропускаются, отсутствующие id — дефолт, значения обрезаются.
 * Повреждённые данные отвергаются целиком: p не меняется, false. */
bool   strum_state_load(strum_params *p, const uint8_t *buf, size_t len);

#endif
