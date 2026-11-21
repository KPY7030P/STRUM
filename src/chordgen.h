/* Генератор аккордов (этап 7): нижняя нажатая нота + параметры → до 6 нот. Чистые функции, таблицы — макет v4.
 * Раскладка VOICE: GTR — аппликатура на 6 струн стандартного строя, PIANO — плотно от 48 (C2 в Live) + тоника, с октавой.
 * Voice Input VOICED при MODE OFF раскладывает по VOICE сыгранный аккорд (решение (д)). */
#ifndef STRUM_CHORDGEN_H
#define STRUM_CHORDGEN_H
#include <stdbool.h>
#include "curve.h"

enum { STRUM_CG_OFF, STRUM_CG_TYPE, STRUM_CG_SCALE };
enum { STRUM_VOICE_GTR, STRUM_VOICE_PIANO };
enum { STRUM_VIN_AS_PLAYED, STRUM_VIN_VOICED };

#define STRUM_CHORD_TYPES 11
#define STRUM_SCALES      2
extern const char *const strum_chord_type_names[STRUM_CHORD_TYPES];  /* MAJ MIN 7 MAJ7 MIN7 SUS2 SUS4 DIM AUG ADD9 5 */
extern const char *const strum_scale_names[STRUM_SCALES];            /* MAJ MIN */
extern const char *const strum_key_names[12];                        /* C … B */

typedef struct { int mode, type, key, scale, voice, input; } strum_chordgen;   /* пункты списков параметров 20-25 */

/* Генератор: включён ли и что делать с аккордом. true — аккорд удара строит chordgen_apply. */
bool chordgen_active(const strum_chordgen *g);
/* Тоника (0..11) и интервалы аккорда от клавиши key: TYPE — тип от ноты; SCALE — ступень гаммы KEY + SCALE (нота
 * вне гаммы — ступень ниже), трезвучие из гаммы. Возвращает число интервалов (до 4). */
int  chordgen_spec(const strum_chordgen *g, int key, int *root, int ivs[4]);
/* Раскладка: тоника, интервалы → высоты (до 6, без повторов высоты), порядок как в макете (GTR — по струнам). */
int  chordgen_voice(int voice, int root, const int *ivs, int niv, int out[STRUM_CHORD_NOTES]);

#endif
