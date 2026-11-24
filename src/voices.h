/* Звучащие выходные ноты по (канал, высота): единственный путь наружу для note-on и note-off. */
#ifndef STRUM_VOICES_H
#define STRUM_VOICES_H
#include <stdint.h>
#include <stdbool.h>

#define STRUM_MAX_VOICES (16 * 128)

typedef struct {
    int16_t ch, key;
    double  off_beat;                 /* запланированный note-off */
} strum_voice;

typedef struct {
    strum_voice v[STRUM_MAX_VOICES];
    int         n;
    int16_t     idx[16][128];         /* индекс в v[] или −1 */
} strum_voices;

/* Куда voices отдаёт события: (beat, on?, ch, key, vel 0..1). */
typedef void (*strum_emit_fn)(void *ctx, double beat, bool on, int ch, int key, float vel);

void   voices_init(strum_voices *vs);
/* note-on; если высота уже звучит — сначала её note-off в тот же момент. */
void   voices_note_on(strum_voices *vs, double beat, int ch, int key, float vel, double off_beat,
                      strum_emit_fn emit, void *ctx);
double voices_next_off(const strum_voices *vs, int *which);   /* INFINITY, если нет */
void   voices_off_at(strum_voices *vs, int which, double beat, strum_emit_fn emit, void *ctx);
/* note-off (ch, key) в beat, если звучит (Thru, этап 15). */
void   voices_off_key(strum_voices *vs, double beat, int ch, int key, strum_emit_fn emit, void *ctx);
/* Legato (этап 23): note-off звучащих позже t переносится на t; all = false — только у открытых (INFINITY). */
void   voices_cap(strum_voices *vs, double t, bool all);
void   voices_all_off(strum_voices *vs, double beat, strum_emit_fn emit, void *ctx);

#endif
