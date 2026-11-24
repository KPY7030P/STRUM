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
#define STRUM_JUMP_TOL (1.0 / 64)   /* этап 21: расхождение часов и транспорта меньше — дрожание позиции, не перескок */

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

/* Выходное событие. */
typedef struct {
    uint32_t time;         /* сэмпл в блоке */
    double   beat;         /* когда, в долях часов ядра */
    bool     on;
    int16_t  ch, key;
    float    vel;          /* 0..1 */
    bool     thru;         /* note-on сквозной ноты (Thru, этап 15): удара нет; читает core_test */
    bool     copy;         /* note-on копии +12 (12 струн, этап 19): на ленте её нет; читает core_test */
} strum_out;

/* oct — высота копии на октаву выше (12 струн, этап 19) или −1; решается на старте удара. end — момент note-off
 * (доли; Legato, этап 23: момент следующей ноты той же формулой, что её beat, — один сэмпл; INFINITY — хвост) */
typedef struct { double beat; int16_t ch, key, oct; float vel; double end; } strum_pending;

/* Запись удара для окна (этап 11, gui-tech §4.2): ядро пишет её в момент планирования шага, отмену — когда
 * несыгранные струны отменяются. Время — сэмплы счётчика ядра (strum.samples), сэмпл note-on как у выхода. */
#define STRUM_MAX_HITS 32         /* записей между двумя опустошениями; лишние отбрасываются (только окно) */
enum { STRUM_HIT_STROKE, STRUM_HIT_CANCEL };
typedef struct {
    uint32_t id;                  /* номер удара от 1; у отмены — номер отменённого */
    uint8_t  kind, slot, step, type;   /* слот, шаг рисунка (индекс), STRUM_STEP_* (у паузы струн нет) */
    uint8_t  n, m;                /* нот в аккорде; струн, которые сыграет удар */
    uint8_t  key[STRUM_CHORD_NOTES];   /* аккорд по высоте (имена нот) */
    uint8_t  row[STRUM_CHORD_NOTES];   /* струна k в порядке игры: номер по высоте */
    uint8_t  vel[STRUM_CHORD_NOTES];   /* 1..127 */
    float    sr;                  /* сэмплов в секунде на старте удара */
    double   at[STRUM_CHORD_NOTES];    /* сэмпл note-on струны k */
    double   start, len;          /* старт шага и сэмплов до старта следующего */
    double   half;                /* полупериод Division, сэмплы (затухание подсветки) */
    double   end;                 /* конец последней ноты удара */
    double   cancel;              /* у отмены: сэмпл отмены */
} strum_hit;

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
    double        next_len;         /* полупериод, которым поставлена next_grid: при играющем транспорте next_grid —
                                     * кратное его в позиции транспорта (этап 21) */
    bool          anchor_ok;        /* сетка привязана к транспорту (этап 21) */
    double        anchor;           /* часы ядра − позиция транспорта, по которой стоит сетка; меняется только на
                                     * перескоке (расхождение ≥ STRUM_JUMP_TOL), дрожание позиции её не двигает */
    uint32_t      rng;              /* генератор humanize (strum_rand); strum_init ставит STRUM_RNG_SEED */

    strum_pending pend[STRUM_CHORD_NOTES];   /* несыгранные струны текущего удара, по времени */
    int           npend;

    bool          release_pending;  /* Chord Change «продолжать»: всё отпущено, решается в конце сэмпла */
    bool          kill_sounding;    /* после forget: погасить звучащее в начале следующего блока */
    bool          thru;             /* Thru (этап 15) действует: ноты насквозь; сверяется с params на начале блока и
                                     * после параметров каждого сэмпла */

    /* окно (этап 11): записи ударов; вызывающий забирает их после блока и обнуляет nhit */
    strum_hit     hit[STRUM_MAX_HITS];
    int           nhit;
    uint32_t      hit_id;           /* номер последнего удара */
    uint32_t      pend_id;          /* номер удара, чьи струны в pend */
    double        samples;          /* сэмплов до начала следующего блока (счётчик ядра, только растёт) */
    double        blk_sample;       /* начало текущего блока по счётчику */
    uint32_t      evt_x;            /* сэмпл блока, события которого сейчас разбираются */
    bool          emit_thru;        /* emit: идут note-on сквозных нот */
    bool          emit_copy;        /* emit: идёт note-on копии +12 */
    bool          emit_now;         /* emit: событие входа (Thru) — ровно в сэмпл evt_x, без округления долей */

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
 * window — окно удара: 0.95 от времени до старта следующего удара (curve.h); beats_per_ms — для глушения.
 * Возвращает число струн удара (0 у паузы). */
/* Этап 24: номера 6 струн (ord) на аккорд из n нот. Нижние струны 0-2 — на нижние ноты (min(s, n−1)), верхние 3-5 —
 * на верхние (max(s − (6 − n), 0)); нота берёт меньший ненулевой номер своих струн. Номер, который стоит на струне, но
 * не достался ни одной ноте, выпадает: номера выше него сдвигаются вниз (пауза пользователя — номер, которого нет ни на
 * одной струне, — остаётся). note[i] — номер ноты i после сдвига (0 — молчит); src[i] — струна, чей номер задаёт ноту
 * i (−1 — ничья). При n ≥ 6 — как есть. */
void strum_ord_map(const uint8_t ord[STRUM_CHORD_NOTES], int n, uint8_t note[STRUM_CHORD_NOTES], int src[STRUM_CHORD_NOTES]);
int strum_step_layout(const strum_step *sp, int n, double beats_per_ms, double window, double gate_beats,
                      const strum_feel *feel, const float held_vel[], int str[], double off[], float vel[], double *len);
/* Legato (этап 23), одна формула на звук и ленту: конец ноты k из m — самый ранний момент ноты другой группы позже
 * её не меньше чем на eps (группа — номер порядка у шага с номерами, иначе своя у каждой струны); нет такой — INFINITY
 * (хвост: гаснет на первой ноте следующего удара). off, end, eps — доли от старта удара; звук берёт eps = 2 сэмпла
 * (ноты ближе — один момент: иначе с HUM T note-on и note-off ноты попали бы в один сэмпл), лента — 0. */
void strum_legato_ends(int m, const double off[], const int grp[], double eps, double end[]);

#endif
