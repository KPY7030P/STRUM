#include "bankfile.h"
#include "state.h"
#include <stdio.h>

bool strum_bankfile_save(const wchar_t *path, const strum_bank *b)
{
    static _Thread_local uint8_t buf[STRUM_STATE_BANK_FILE_BYTES];
    size_t len = strum_state_save_bank(b, buf, sizeof buf);
    if (!len) return false;
    FILE *f = _wfopen(path, L"wb");
    if (!f) return false;
    bool ok = fwrite(buf, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (!ok) _wremove(path);                                /* недописанный файл не оставляем */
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
