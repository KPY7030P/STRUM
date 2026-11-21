/* Журнал хоста: что хост шлёт в process (транспорт, ноты) и когда зовёт жизненный цикл.
 * Включается файлом %TEMP%\STRUM_LOG.on при создании плагина; пишет %TEMP%\STRUM_log.txt.
 * Аудиопоток кладёт записи в кольцо, главный поток (on_main_thread) пишет их в файл.
 * Только слой plugin.c; ядро о журнале не знает. Зачем — docs/ROADMAP.md, этап 2, шаги 1 и 4. */
#ifndef STRUM_HOSTLOG_H
#define STRUM_HOSTLOG_H
#include <stdint.h>
#include <stdbool.h>

typedef struct hostlog hostlog;

hostlog *hostlog_open(const void *instance);   /* NULL, если флаг-файла нет */
void     hostlog_close(hostlog *l);             /* главный поток: дописать и закрыть */

/* главный поток: дописать кольцо и строку о событии */
void hostlog_main(hostlog *l, const char *what, double a, double b, double c);
void hostlog_flush(hostlog *l);

/* аудиопоток: true — пора просить on_main_thread */
typedef struct {
    uint32_t frames, flags;
    double   pos, tempo, bar, loop_s, loop_e;
    int64_t  steady;
    double   clock, delta, expected;
    bool     jump;
    int      nin, nout;
} hostlog_block;
bool hostlog_block_rec(hostlog *l, const hostlog_block *b);
void hostlog_event(hostlog *l, char kind, uint32_t time, bool on, int ch, int key, double vel);
void hostlog_audio(hostlog *l, const char *what);   /* what — строковый литерал */

#endif
