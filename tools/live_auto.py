"""Автопроверка в Live 12 без владельца: сыграть такты тестового проекта с записью, сохранить, разобрать, снять окно.

    python tools/live_auto.py 1-24            # такты 1-24; Live закрывается в конце
    python tools/live_auto.py 1-24 --keep     # Live остаётся открытым
    python tools/live_auto.py --shot          # только снимок окон Live сейчас → build/live_auto/*.png
    python tools/live_auto.py --close         # закрыть Live с набором «STRUM Auto» (после сбоя прогона)

Ничего не ставит. Live управляется как человеком: F9 запись, Space стоп, пункт меню File → Save Live Set; в API Live нет
«открыть» и «сохранить» (docs/LIVE_AUTOMATION.md). Проект владельца только читается: играется копия
«STRUM Auto.als» в той же папке. Запускать, только когда владелец сказал, что Live свободен.
Код выхода: 0 — разбор совпал, 1 — расхождения, 2 — прогон не удался или ничего не записано (смотри снимок).
После сбоя Live остаётся открытым, чтобы было что снять; закрыть — --close.
"""
import ctypes, ctypes.wintypes as W, glob, gzip, os, struct, subprocess, sys, time, zlib
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import live_scenario as S

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROJECT = os.path.join(REPO, 'live', 'STRUM Test Project')
SOURCE = os.path.join(PROJECT, 'STRUM Test.als')
COPY = os.path.join(PROJECT, 'STRUM Auto.als')
SHOTS = os.path.join(REPO, 'build', 'live_auto')
LIVE_GLOB = r'C:\ProgramData\Ableton\Live 12*\Program\Ableton Live 12*.exe'
TITLE = 'STRUM Auto'
LOAD_TIMEOUT = 180      # с: запуск Live и загрузка набора
SETTLE = 15             # с: после появления окна (плагин, движок)
TAIL_BARS = 2           # такты после диапазона: хвосты Gate, note-off

user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32')
try:
    ctypes.WinDLL('shcore').SetProcessDpiAwareness(2)   # координаты окна в настоящих пикселях
except OSError:
    pass


def fail(msg, hwnd=None):
    print('ОШИБКА:', msg)
    print('снимок:', shot_live())
    sys.exit(2)


# ---------- окна и клавиши ----------

def live_windows():
    """[(hwnd, заголовок)] видимых окон процессов Live, главное и диалоги."""
    pids = set()
    out = subprocess.run(['tasklist', '/fo', 'csv', '/nh'], capture_output=True, text=True, errors='replace').stdout
    for line in out.splitlines():
        f = [x.strip('"') for x in line.split('","')]
        if len(f) > 1 and f[0].lower().startswith('ableton live'):
            pids.add(int(f[1]))
    res = []

    @ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    def cb(h, _):
        pid = W.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value in pids and user32.IsWindowVisible(h):
            buf = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(h, buf, 512)
            res.append((h, buf.value))          # диалоги Live — без заголовка
        return True
    user32.EnumWindows(cb, 0)
    return res, pids


user32.GetForegroundWindow.restype = W.HWND
user32.GetWindowThreadProcessId.restype = W.DWORD
user32.GetWindowThreadProcessId.argtypes = [W.HWND, ctypes.POINTER(W.DWORD)]
user32.AttachThreadInput.argtypes = [W.DWORD, W.DWORD, W.BOOL]
kernel32 = ctypes.WinDLL('kernel32')


def owner_pid(h):
    pid = W.DWORD()
    user32.GetWindowThreadProcessId(h, ctypes.byref(pid))
    return pid.value


def live_in_front(hwnd):
    """Впереди окно процесса Live (главное, меню или его диалог)."""
    fg = user32.GetForegroundWindow()
    return bool(fg) and owner_pid(fg) == owner_pid(hwnd)


def bring_front(hwnd):
    """Без нажатия клавиш (Alt открыл бы меню Live): поток окна, что сейчас впереди, разрешает смену фокуса."""
    user32.ShowWindow(hwnd, 9)                       # SW_RESTORE
    for _ in range(10):                              # пока человек печатает в другом окне, Windows не отдаёт фокус
        fg = user32.GetForegroundWindow()
        me = kernel32.GetCurrentThreadId()
        other = user32.GetWindowThreadProcessId(fg, None) if fg else 0
        if other and other != me: user32.AttachThreadInput(me, other, True)
        user32.BringWindowToTop(hwnd)
        user32.SetForegroundWindow(hwnd)
        if other and other != me: user32.AttachThreadInput(me, other, False)
        time.sleep(0.5)
        if live_in_front(hwnd): return True
        time.sleep(0.5)
    return False


def press(hwnd, *vks):
    """Нажать сочетание (виртуальные коды), только если Live впереди."""
    if not live_in_front(hwnd) and not bring_front(hwnd):
        fail('окно Live не впереди: клавиши не отправлены (кто-то пользуется компьютером?)', hwnd)
    for vk in vks: user32.keybd_event(vk, 0, 0, 0); time.sleep(0.03)
    for vk in reversed(vks): user32.keybd_event(vk, 0, 2, 0); time.sleep(0.03)


VK_F9, VK_SPACE = 0x78, 0x20
user32.GetMenu.restype = ctypes.c_void_p; user32.GetMenu.argtypes = [W.HWND]
user32.GetSubMenu.restype = ctypes.c_void_p; user32.GetSubMenu.argtypes = [ctypes.c_void_p, ctypes.c_int]
user32.GetMenuItemCount.argtypes = [ctypes.c_void_p]
user32.GetMenuItemID.restype = W.UINT; user32.GetMenuItemID.argtypes = [ctypes.c_void_p, ctypes.c_int]
user32.GetMenuStringW.argtypes = [ctypes.c_void_p, W.UINT, W.LPWSTR, ctypes.c_int, W.UINT]


def menu_command(hwnd, text):
    """Пункт меню File по началу текста → WM_COMMAND. Меню у Live обычное, виндовое; фокус не нужен."""
    m = user32.GetSubMenu(user32.GetMenu(hwnd), 0)
    for i in range(user32.GetMenuItemCount(m) if m else 0):
        buf = ctypes.create_unicode_buffer(256)
        user32.GetMenuStringW(m, i, buf, 256, 0x400)           # MF_BYPOSITION
        if buf.value.split('	')[0] == text:
            user32.PostMessageW(hwnd, 0x0111, user32.GetMenuItemID(m, i), 0)
            return True
    return False


def mtime(path):
    try: return os.path.getmtime(path)
    except OSError: return None                                 # Live как раз переписывает файл


# ---------- снимок ----------

H = ctypes.c_void_p     # описатели GDI: 64 бита
user32.GetDC.restype = H; user32.GetDC.argtypes = [H]
user32.ReleaseDC.argtypes = [H, H]
gdi32.CreateCompatibleDC.restype = H; gdi32.CreateCompatibleDC.argtypes = [H]
gdi32.CreateCompatibleBitmap.restype = H; gdi32.CreateCompatibleBitmap.argtypes = [H, ctypes.c_int, ctypes.c_int]
gdi32.SelectObject.restype = H; gdi32.SelectObject.argtypes = [H, H]
gdi32.BitBlt.argtypes = [H] + [ctypes.c_int] * 4 + [H, ctypes.c_int, ctypes.c_int, W.DWORD]
gdi32.GetDIBits.argtypes = [H, H, W.UINT, W.UINT, ctypes.c_void_p, ctypes.c_void_p, W.UINT]
gdi32.DeleteObject.argtypes = [H]; gdi32.DeleteDC.argtypes = [H]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [('biSize', W.DWORD), ('biWidth', W.LONG), ('biHeight', W.LONG), ('biPlanes', W.WORD),
                ('biBitCount', W.WORD), ('biCompression', W.DWORD), ('biSizeImage', W.DWORD),
                ('biXPelsPerMeter', W.LONG), ('biYPelsPerMeter', W.LONG), ('biClrUsed', W.DWORD),
                ('biClrImportant', W.DWORD)]


def shot_live():
    """Снимки всех видимых окон Live (главное и диалоги). Только Live: на экране владельца бывает личное."""
    wins, _ = live_windows()
    mains = {h for h, t in wins if t}
    user32.GetWindow.restype = W.HWND; user32.GetWindow.argtypes = [W.HWND, W.UINT]
    # главное окно и его диалоги (владелец — главное окно); служебные прозрачные окна не снимаем
    wins = [(h, t) for h, t in wins if h in mains or user32.GetWindow(h, 4) in mains]   # GW_OWNER
    if not wins: return 'нет окон Live'
    if not live_in_front(wins[0][0]):
        return 'не сделан: Live перекрыт другим окном (снимаем только Live)'
    return ', '.join(shot(h, i) for i, (h, _) in enumerate(wins))


def shot(hwnd, n=0):
    """Снимок прямоугольника окна hwnd с экрана (что видно сверху, то и снято) → PNG, путь."""
    r = W.RECT(); user32.GetWindowRect(hwnd, ctypes.byref(r))
    x, y, w, h = r.left, r.top, r.right - r.left, r.bottom - r.top
    if w <= 0 or h <= 0:
        return 'нет (окно свёрнуто)'
    sdc = user32.GetDC(None); mdc = gdi32.CreateCompatibleDC(sdc)
    bmp = gdi32.CreateCompatibleBitmap(sdc, w, h); old = gdi32.SelectObject(mdc, bmp)
    gdi32.BitBlt(mdc, 0, 0, w, h, sdc, x, y, 0x00CC0020 | 0x40000000)    # SRCCOPY | CAPTUREBLT
    gdi32.SelectObject(mdc, old)
    bi = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
    gdi32.DeleteObject(bmp); gdi32.DeleteDC(mdc); user32.ReleaseDC(None, sdc)
    raw = bytearray()
    px = buf.raw
    for row in range(h):
        line = px[row * w * 4:(row + 1) * w * 4]
        rgb = bytearray(w * 3)
        rgb[0::3] = line[2::4]; rgb[1::3] = line[1::4]; rgb[2::3] = line[0::4]
        raw += b'\0' + rgb

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
           chunk(b'IDAT', zlib.compress(bytes(raw), 6)) + chunk(b'IEND', b''))
    os.makedirs(SHOTS, exist_ok=True)
    path = os.path.join(SHOTS, time.strftime('%Y%m%d-%H%M%S') + (f'-{n}' if n else '') + '.png')
    with open(path, 'wb') as f: f.write(png)
    return path


# ---------- копия набора ----------

def make_copy(a, b):
    """Копия проекта владельца: позиция на такте a, луп выкл., «Запись выхода» пуста и армлена.
    Возвращает самый медленный темп набора (для времени ожидания)."""
    root = ET.fromstring(gzip.open(SOURCE).read())
    ls = root.find('LiveSet')
    tr = ls.find('Transport')
    tr.find('CurrentTime').set('Value', repr(float(S.bar(a))))
    tr.find('LoopOn').set('Value', 'false')
    tr.find('PunchIn').set('Value', 'false'); tr.find('PunchOut').set('Value', 'false')
    rec = next(t for t in ls.find('Tracks') if t.find('Name/EffectiveName').get('Value') == 'Запись выхода')
    ev = rec.find('DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events')
    for c in list(ev): ev.remove(c)
    tl = rec.find('TakeLanes/TakeLanes')
    if tl is not None:
        for c in list(tl): tl.remove(c)
    rec.find('DeviceChain/MainSequencer/Recorder/IsArmed').set('Value', 'true')
    tempo = ls.find('MainTrack/DeviceChain/Mixer/Tempo')
    tempos = [float(tempo.find('Manual').get('Value'))]
    at = tempo.find('AutomationTarget').get('Id')
    for env in ls.find('MainTrack/AutomationEnvelopes/Envelopes'):
        if env.find('EnvelopeTarget/PointeeId').get('Value') == at:
            tempos += [float(e.get('Value')) for e in env.iter('FloatEvent')]
    # без этой папки Live считает набор «вне проекта» и вместо сохранения спрашивает Save As (она в .gitignore)
    os.makedirs(os.path.join(PROJECT, 'Ableton Project Info'), exist_ok=True)
    with gzip.open(COPY, 'wb') as f:
        f.write(ET.tostring(root, encoding='UTF-8', xml_declaration=True))
    return min(t for t in tempos if t > 0)


# ---------- прогон ----------

def run(a, b, keep):
    wins, pids = live_windows()
    if pids:
        print('Live уже запущен: не трогаю (он может быть занят владельцем). Закрой Live и повтори.')
        sys.exit(2)
    exes = sorted(glob.glob(LIVE_GLOB))
    if not exes:
        print('не найден Live:', LIVE_GLOB); sys.exit(2)
    tempo = make_copy(a, b)
    mtime0 = os.path.getmtime(COPY)
    print(f'копия: {COPY}\nтакты {a}-{b}, самый медленный темп {tempo:g}')
    subprocess.Popen([exes[-1], COPY])
    hwnd, t0 = None, time.time()
    while time.time() - t0 < LOAD_TIMEOUT:
        wins, _ = live_windows()
        hit = [h for h, t in wins if TITLE in t]
        if hit: hwnd = hit[0]; break
        time.sleep(1)
    if not hwnd:
        fail(f'за {LOAD_TIMEOUT} с не появилось окно с «{TITLE}» (диалог при запуске?)')
    if not user32.IsWindowEnabled(hwnd):
        time.sleep(SETTLE)
        if not user32.IsWindowEnabled(hwnd):
            fail('окно Live заблокировано диалогом', hwnd)
    print(f'Live открыл набор за {time.time() - t0:.0f} с')
    time.sleep(SETTLE)
    if not bring_front(hwnd):
        fail('не удалось вывести окно Live вперёд', hwnd)
    beats = (b - a + 1 + TAIL_BARS) * S.BAR
    wait = beats * 60 / tempo + 1
    press(hwnd, VK_F9)
    print(f'F9: запись, жду {wait:.0f} с')
    t_end = time.time() + wait
    while time.time() < t_end:
        if not live_in_front(hwnd):
            fail('окно Live ушло назад во время записи: прогон испорчен', hwnd)
        time.sleep(0.5)
    press(hwnd, VK_SPACE)
    time.sleep(1)
    if not menu_command(hwnd, 'Save Live Set'):
        fail('в меню File нет «Save Live Set»', hwnd)
    t0 = time.time()
    while mtime(COPY) in (mtime0, None):
        if time.time() - t0 > 30:
            fail('Save Live Set: файл не сохранился за 30 с' +
                 ('; главное окно заблокировано диалогом' if not user32.IsWindowEnabled(hwnd) else ''), hwnd)
        time.sleep(0.5)
    time.sleep(2)            # дописать файл
    print('сохранено; снимок:', shot_live())
    if not keep:
        user32.PostMessageW(hwnd, 0x0010, 0, 0)       # WM_CLOSE
        t0 = time.time()
        while live_windows()[1] and time.time() - t0 < 30: time.sleep(1)
        if live_windows()[1]:
            print('Live не закрылся за 30 с (диалог?); снимок:', shot_live())
    check = os.path.join(REPO, 'tools', 'check_live_recording.py')
    sys.stdout.flush()
    env = dict(os.environ, PYTHONIOENCODING=sys.stdout.encoding or 'utf-8')
    return subprocess.run([sys.executable, check, COPY, '--bars', f'{a}-{b}'], env=env).returncode


def main():
    args = sys.argv[1:]
    if args == ['--shot']:
        print('снимок:', shot_live()); return 0
    if args == ['--close']:
        wins, _ = live_windows()
        ours = [h for h, t in wins if TITLE in t]
        if not ours:
            print(f'нет окна Live с «{TITLE}»: не трогаю'); return 2
        user32.PostMessageW(ours[0], 0x0010, 0, 0)
        t0 = time.time()
        while live_windows()[1] and time.time() - t0 < 30: time.sleep(1)
        if live_windows()[1]:
            print('Live не закрылся за 30 с (диалог?); снимок:', shot_live()); return 2
        print('Live закрыт'); return 0
    rng = [x for x in args if not x.startswith('--')]
    if len(rng) != 1 or '-' not in rng[0]:
        print(__doc__); return 2
    a, b = (int(x) for x in rng[0].split('-'))
    if not 1 <= a <= b:
        print('такты A-B: A <= B'); return 2
    return run(a, b, '--keep' in args)


if __name__ == '__main__':
    sys.exit(main())
