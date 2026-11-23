/* Окно STRUM (этап 8): своё окно WinAPI/GDI в HWND хоста. Что рисовать — docs/design/ui-concept.md, как
 * устроено — docs/design/gui-tech.md. Окно живёт на главном потоке и знает о плагине только через модель. */
#ifndef STRUM_GUI_INCLUDED
#define STRUM_GUI_INCLUDED
#include <stdint.h>
#include <stdbool.h>
#include "bank.h"
#include "state.h"
#include "hitring.h"

#define STRUM_GUI_W 480      /* кадр 1x; окно = кадр × целый масштаб 1, 2, 3 */
#define STRUM_GUI_H 240

enum { STRUM_EDIT_BEGIN, STRUM_EDIT_SET, STRUM_EDIT_END };
/* Клавиши ввода числа: символ ('0'…'9', '-', '.') или один из кодов. */
enum { STRUM_KEY_NONE, STRUM_KEY_BACK, STRUM_KEY_ENTER, STRUM_KEY_ESC };

/* Что окно берёт у плагина. Все вызовы — главный поток. */
typedef struct {
    void   *ctx;
    double (*param)(void *ctx, int idx);                    /* значение параметра (STRUM_I_*) */
    void   (*edit)(void *ctx, int kind, int idx, double v); /* жест параметра хоста: BEGIN, SET…, END */
    void   (*bank_edited)(void *ctx, bool first);           /* *bank изменён: опубликовать; first — mark_dirty */
    double (*tempo)(void *ctx);                             /* темп последнего блока (до первого блока — 120) */
    void   (*resize)(void *ctx, uint32_t w, uint32_t h);    /* окно сменило размер само (DPI); может быть NULL */
    void   (*log)(void *ctx, const char *what, double a, double b, double c);   /* журнал; может быть NULL */
    /* подсветка игры (этап 11): записи ударов (до STRUM_HITRING, порядок любой), «сейчас» в сэмплах счётчика
     * ядра (< 0 — времени нет), держится ли аккорд. Могут быть NULL — окно не подсвечивает. */
    int    (*hits)(void *ctx, strum_hit *out);
    double (*now)(void *ctx);
    bool   (*held)(void *ctx);
    strum_bank     *bank;           /* банк главного потока: окно правит его прямо */
    strum_view     *view;           /* блок VIEW */
    const unsigned *load_version;   /* растёт на каждом state.load: окно бросает протяжку удара */
} strum_gui_model;

typedef struct strum_gui strum_gui;

strum_gui *strum_gui_create(const strum_gui_model *m);
void strum_gui_destroy(strum_gui *g);
void strum_gui_set_scale(strum_gui *g, double k);           /* масштаб от хоста (CLAP set_scale) */
void strum_gui_size(strum_gui *g, uint32_t *w, uint32_t *h);/* физические пиксели */
bool strum_gui_set_parent(strum_gui *g, void *hwnd);
void strum_gui_show(strum_gui *g, bool on);
/* Клавиша ввода числа (VST3: из onKeyDown обёртки, патч patches/clap-wrapper). true — окно её взяло. */
bool strum_gui_key(strum_gui *g, int ch, int code);
/* Кадр 1x, 480×240 XRGB, сверху вниз. */
void strum_gui_render(strum_gui *g, uint32_t *px);

#ifdef STRUM_TEST_HOOKS
#include <wchar.h>
/* Только тестовая сборка: на месте окна выбора файла (gui_test, этап 18). NULL — как обычно. */
extern bool (*strum_gui_test_dialog)(void *ctx, bool save, wchar_t *path, int cap);
extern void *strum_gui_test_dialog_ctx;
#endif

#endif
