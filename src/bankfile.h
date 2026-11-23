/* Файл банка (этап 10): 8 слотов в отдельный файл .strumbank. Содержимое — заголовок состояния и блок BANK
 * (state.h), без параметров. Окна «Сохранить / Открыть» — стандартные окна Windows. */
#ifndef STRUM_BANKFILE_H
#define STRUM_BANKFILE_H
#include <stdbool.h>
#include <wchar.h>
#include "bank.h"

#define STRUM_BANKFILE_EXT L"strumbank"

/* банк → файл. false — файл не записан (нет места, нет прав); прежний файл по этому пути тогда цел. */
bool strum_bankfile_save(const wchar_t *path, const strum_bank *b);
/* файл → банк. Чужой, битый (и блок BANK из 0 слотов), обрезанный или слишком большой файл — false, b не меняется. */
bool strum_bankfile_load(const wchar_t *path, strum_bank *b);
#ifdef STRUM_TEST_HOOKS
extern size_t strum_bankfile_test_cut;      /* core_test: записать столько байт и «упасть»; (size_t)-1 — выкл. */
#endif

/* Окна Windows (bankfile_win.c). parent — окно-родитель или NULL. path — буфер на cap символов.
 * true — выбрано; false — отмена. Работают в главном потоке. */
bool strum_bankfile_dialog_save(void *parent, wchar_t *path, int cap);
bool strum_bankfile_dialog_open(void *parent, wchar_t *path, int cap);

#endif
