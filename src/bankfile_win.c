#include "bankfile.h"
#include <windows.h>
#include <commdlg.h>
#include <string.h>

static bool run(void *parent, wchar_t *path, int cap, bool save)
{
    OPENFILENAMEW o;
    memset(&o, 0, sizeof o);
    o.lStructSize = sizeof o;
    o.hwndOwner   = (HWND)parent;
    o.lpstrFilter = L"STRUM bank (*.strumbank)\0*.strumbank\0\0";
    o.lpstrFile   = path;
    o.nMaxFile    = (DWORD)cap;
    o.lpstrDefExt = STRUM_BANKFILE_EXT;
    o.lpstrTitle  = save ? L"Save STRUM bank" : L"Open STRUM bank";
    o.Flags       = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                    (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (cap > 0) path[0] = 0;
    return save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
}

bool strum_bankfile_dialog_save(void *parent, wchar_t *path, int cap) { return run(parent, path, cap, true); }
bool strum_bankfile_dialog_open(void *parent, wchar_t *path, int cap) { return run(parent, path, cap, false); }
