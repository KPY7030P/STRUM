/* Генератор аккордов (этап 7): нижняя нажатая нота + параметры → до 6 нот. Чистые функции, таблицы — макет v4.
 * Раскладка VOICE: GTR — аппликатура на 6 струн стандартного строя, PIANO — плотно от 48 (C2 в Live) + тоника, с октавой;
 * PWR (этап 27) — пауэр-аккорд электрогитары: тоника, квинта, октава на трёх нижних струнах, остальные звуки аккорда
 * отброшены; PWR2 — тоника и квинта. Drop D (Low String D, только PWR и PWR2) — нижняя струна D2 (38);
 * затем сдвиг по октаве клавиши (этап 17).
 * Voice Input VOICED при MODE OFF раскладывает по VOICE сыгранный аккорд (решение (д)). */
#ifndef STRUM_CHORDGEN_H
#define STRUM_CHORDGEN_H
#include <stdbool.h>
#include "curve.h"

enum { STRUM_CG_OFF, STRUM_CG_TYPE, STRUM_CG_SCALE };
enum { STRUM_VOICE_GTR, STRUM_VOICE_PIANO, STRUM_VOICE_PWR, STRUM_VOICE_PWR2 };   /* список — только дописывать */
enum { STRUM_VIN_AS_PLAYED, STRUM_VIN_VOICED };

#define STRUM_CHORD_TYPES 11
#define STRUM_SCALES      2
extern const char *const strum_chord_type_names[STRUM_CHORD_TYPES];  /* MAJ MIN 7 MAJ7 MIN7 SUS2 SUS4 DIM AUG ADD9 5 */
extern const char *const strum_scale_names[STRUM_SCALES];            /* MAJ MIN */
extern const char *const strum_key_names[12];                        /* C … B */

typedef struct { int mode, type, key, scale, voice, input, drop; } strum_chordgen;   /* пункты параметров 20-25, 30 */

/* Генератор: включён ли и что делать с аккордом. true — аккорд удара строит chordgen_apply. */
bool chordgen_active(const strum_chordgen *g);
/* Тоника (0..11) и интервалы аккорда от клавиши key: TYPE — тип от ноты; SCALE — ступень гаммы KEY + SCALE (нота
 * вне гаммы — ступень ниже), трезвучие из гаммы. Возвращает число интервалов (до 4). */
int  chordgen_spec(const strum_chordgen *g, int key, int *root, int ivs[4]);
/* Раскладка: тоника, интервалы → высоты (до 6, без повторов высоты), порядок как в макете (GTR — по струнам). */
bool chordgen_is_pwr(int voice);                                     /* PWR или PWR2 */
int  chordgen_voice(int voice, bool drop, int root, const int *ivs, int niv, int out[STRUM_CHORD_NOTES]);
/* Октава клавиши (этап 17, TYPE и SCALE): клавиши C2…B2 в Live (48-59) — аккорд как есть, каждая октава выше или
 * ниже — весь аккорд на ±12. Аккорд целиком в пределе: GTR и PWR 40-86 (E1…D5; PWR в Drop D — 38-86), PIANO 0-127; если сдвиг выводит за
 * предел — ближайшая к нужной октава, где помещается. */
#define STRUM_GTR_LO 40
#define STRUM_GTR_HI 86
#define STRUM_DROP_LO 38
void chordgen_octave(int voice, bool drop, int key, int *notes, int n);

#endif
