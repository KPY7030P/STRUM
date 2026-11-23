#include "bankfile.h"
#include "state.h"
#include <stdio.h>
#include <io.h>
#include <windows.h>

#ifdef STRUM_TEST_HOOKS
size_t strum_bankfile_test_cut = (size_t)-1;
#endif

/* Запись во временный файл рядом (тот же диск) и замена одним переименованием: прерванная запись прежний файл не
 * трогает, остаётся только «.tmp», его перезапишет следующее сохранение. */
bool strum_bankfile_save(const wchar_t *path, const strum_bank *b)
{
    static _Thread_local uint8_t buf[STRUM_STATE_BANK_FILE_BYTES];
    static _Thread_local wchar_t tmp[1024];
    size_t len = strum_state_save_bank(b, buf, sizeof buf);
    if (!len) return false;
    if (_snwprintf(tmp, sizeof tmp / sizeof *tmp, L"%ls.tmp", path) < 0) return false;
    tmp[sizeof tmp / sizeof *tmp - 1] = 0;
    FILE *f = _wfopen(tmp, L"wb");
    if (!f) return false;
    size_t n = len;
#ifdef STRUM_TEST_HOOKS
    if (strum_bankfile_test_cut < n) {                      /* «упали посреди записи»: ни уборки, ни переименования */
        fwrite(buf, 1, strum_bankfile_test_cut, f);
        fclose(f);
        return false;
    }
#endif
    bool ok = fwrite(buf, 1, n, f) == n;
    ok = fflush(f) == 0 && ok;
    ok = _commit(_fileno(f)) == 0 && ok;                    /* данные на диске до переименования */
    ok = (fclose(f) == 0) && ok;
    ok = ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) _wremove(tmp);                                 /* недописанный файл не оставляем; прежний цел */
    return ok;
}

bool strum_bankfile_load(const wchar_t *path, strum_bank *b)
{
    static _Thread_local uint8_t buf[STRUM_STATE_BANK_FILE_BYTES + 1];
    FILE *f = _wfopen(path, L"rb");
    if (!f) return false;
    size_t len = fread(buf, 1, sizeof buf, f);
    bool bad = ferror(f) || !feof(f);                       /* длиннее файла банка — не наш */
    fclose(f);
    if (bad || len > STRUM_STATE_BANK_FILE_BYTES) return false;
    return strum_state_load_bank(b, buf, len);
}
