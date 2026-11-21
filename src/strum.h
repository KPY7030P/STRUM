/* Ядро STRUM: чистый C, без CLAP. Ноты на входе, ноты на выходе, время в долях. */
#ifndef STRUM_STRUM_H
#define STRUM_STRUM_H
#include <stdint.h>
#include <stdbool.h>
#include "params.h"
#include "curve.h"
#include "bank.h"
#include "chord.h"
#include "voices.h"
#include "clock.h"

#define STRUM_MAX_IN 1024   /* входных событий в блоке, больше — отбрасываются */
#define STRUM_LATE_FORGIVE 0.125   /* Start: опоздание до 1/32 ноты (1/8 доли) прощается */
#define STRUM_RNG_SEED 7u   /* зерно humanize: одинаковый вход — одинаковый выход (core_test) */

/* Входное событие блока (time — сэмпл в блоке; события по возрастанию time, как в CLAP). */
enum { STRUM_IN_NOTE_ON, STRUM_IN_NOTE_OFF, STRUM_IN_PARAM };
typedef struct {
    uint32_t time;
    uint8_t  type;
    int16_t  ch, key;
    float    vel;          /* note-on: 0..1 */
    int      param;        /* индекс параметра (STRUM_I_*) */
    double   value;
} strum_in;

/* Выходное событие (полей для окна нет: запись удара для окна добавляет этап 4). */
typedef struct {
    uint32_t time;         /* сэмпл в блоке */
    double   beat;         /* когда, в долях часов ядра */
    bool     on;
    int16_t  ch, key;
    float    vel;          /* 0..1 */
} strum_out;

typedef struct { double beat; int16_t ch, key; float vel; double gate; } strum_pending;

typedef struct {
    strum_params  params;           /* значения; ядро читает их в момент начала удара */
    const strum_bank *bank;         /* рисунки: копия аудиопотока (plugin.c), по умолчанию — заводской банк */
    strum_chord   chord;
    strum_voices  voices;
    double        tempo;            /* темп блока: перевод окна аккорда из мс в доли */
    strum_grid    grid;             /* сетка транспорта блока (Start, этап 6); ставит вызывающий, как params */

    bool          win_open;         /* окно сбора аккорда */
    double        win_close, g0;    /* g0 — точка сетки первого шага (Start: точка сетки транспорта) */

    bool          running;          /* цикл: генератор следующего удара */
    double        next_grid;        /* точка сетки следующего шага (swing её не двигает) */
    double        next_beat;        /* старт следующего удара: точка сетки + оттяжка swing у нечётного шага */
    uint64_t      next_step;        /* счётчик шагов от первого нажатия; шаг рисунка = счётчик % длина слота */
    uint32_t      rng;              /* генератор humanize (strum_rand); strum_init ставит STRUM_RNG_SEED */

    strum_pending pend[STRUM_CHORD_NOTES];   /* несыгранные струны текущего удара, по времени */
    int           npend;

    bool          release_pending;  /* Chord Change «продолжать»: всё отпущено, решается в конце сэмпла */
    bool          kill_sounding;    /* после forget: погасить звучащее в начале следующего блока */

    /* выход текущего блока */
    strum_out    *out;
    int           out_n, out_cap;
    double        blk_beat, blk_spb;
    uint32_t      blk_frames;
    uint8_t       cls[STRUM_MAX_IN];   /* класс порядка входного события в его сэмпле */
} strum;

void strum_init(strum *s);
/* Блок: начало в долях, сэмплов на долю, темп, длина; входные события. Выход — в out (до cap), по сэмплу.
 * Возвращает число выходных событий. */
int  strum_block(strum *s, double start_beat, double samples_per_beat, double tempo, uint32_t frames,
                 const strum_in *in, int nin, strum_out *out, int cap);
/* Стоп транспорта, деактивация, reset: забыть план, аккорд и окно; всему звучащему — note-off на сэмпле 0
 * следующего блока (вне process CLAP события вывести не даёт). */
void strum_forget(strum *s);

/* Сдвиг swing шага no общего счётчика сетки (доли): нечётный — на swing % · step / 3. Ядро и лента окна. */
double strum_swing_shift(double swing, uint64_t no, double step);

/* Раскладка шага рисунка — одна формула на звук и ленту окна. n струн аккорда по высоте (0 — низкая), held_vel —
 * их входные велосити (NULL — 1). Выход в порядке игры: str[k] — номер струны по высоте, off[k] — смещение от
 * старта удара в долях, vel[k] — сила 0..127; *len — длина нот в долях (у удара gate_beats, у глушения 35 мс).
 * limit — 0.95 от времени до старта следующего удара. Возвращает число струн удара (0 у паузы). */
int strum_step_layout(const strum_step *sp, int n, double beats_per_ms, double limit, double gate_beats,
                      const strum_feel *feel, const float held_vel[], int str[], double off[], float vel[], double *len);

#endif
