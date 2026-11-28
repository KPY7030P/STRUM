"""Картинки README (этап 26): кадры настоящего окна STRUM → docs/readme/*.png, *.gif.

    python tools/make_readme_images.py

Нужны собранные build/tests/gui_test.exe и STRUM_test.clap (sh tools/build_plugin.sh) и Pillow.
gui_test --readme играет и правит окно в масштабе 2 и пишет BMP и cursor.txt (курсор в логических пикселях окна);
здесь кадры режутся, курсор рисуется поверх, GIF собираются на одной палитре без дизеринга (art-director, этап 26).
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FRAMES = os.path.join(ROOT, "build", "readme-frames")
OUT = os.path.join(ROOT, "docs", "readme")
S = 2                       # масштаб окна в кадрах
FPS_MS = 70                 # ~15 кадров в секунду (GIF хранит сотые доли: 66 мс стали бы 60)
PAD, RIM, EDGE = 12, (0x4A, 0x44, 0x3D), (0x0C, 0x0B, 0x0A)


def shoot():
    os.makedirs(FRAMES, exist_ok=True)
    for f in os.listdir(FRAMES):
        os.remove(os.path.join(FRAMES, f))
    exe = os.path.join(ROOT, "build", "tests", "gui_test.exe")
    clap = os.path.join(ROOT, "build", "tests", "STRUM_test.clap")
    r = subprocess.run([exe, "--readme", FRAMES, clap], capture_output=True)
    if r.returncode != 0:
        sys.exit(r.stdout.decode("utf-8", "replace") + "\ngui_test --readme: ошибка")
    cur = {}
    with open(os.path.join(FRAMES, "cursor.txt")) as fh:
        for line in fh:
            n, x, y = line.split()
            cur[n] = (int(x), int(y))
    return cur


def arrow(img, x, y, k=1):
    """Стрелка Windows, остриё в (x, y): белая с чёрным контуром."""
    pts = [(0, 0), (0, 16), (4, 12), (7, 18), (9, 17), (6, 11), (11, 11)]
    d = ImageDraw.Draw(img)
    d.polygon([(x + px * k, y + py * k) for px, py in pts], fill=(255, 255, 255), outline=(0, 0, 0))


def frame(cur, name, crop=None, zoom=1):
    """Кадр в пикселях итоговой картинки; crop — (x0, y0, x1, y1) в логических пикселях окна."""
    im = Image.open(os.path.join(FRAMES, name + ".bmp")).convert("RGB")
    ox = oy = 0
    if crop:
        ox, oy = crop[0], crop[1]
        im = im.crop(tuple(v * S for v in crop))
    if zoom != 1:
        im = im.resize((im.width * zoom, im.height * zoom), Image.NEAREST)
    x, y = cur.get(name, (-1, -1))
    y = min(y, oy + im.height // (S * zoom) - 4)   # протяжка ниже окна: курсор у нижнего края
    if x >= 0:
        k = S * zoom
        arrow(im, (x - ox) * k + k // 2, (y - oy) * k + k // 2, 1 if k <= 2 else 2)
    return im


def rim(im, pad=0):
    out = Image.new("RGB", (im.width + 2 * pad + 2, im.height + 2 * pad + 2), RIM)
    out.paste(Image.new("RGB", (im.width + 2 * pad, im.height + 2 * pad), EDGE), (1, 1))
    out.paste(im, (pad + 1, pad + 1))
    return out


def gif(path, frames, last_ms=0, ms=FPS_MS):
    big = Image.new("RGB", (frames[0].width, frames[0].height * len(frames[::6])))
    for i, f in enumerate(frames[::6]):
        big.paste(f, (0, i * f.height))
    pal = big.quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    q = [f.quantize(palette=pal, dither=Image.Dither.NONE) for f in frames]
    dur = [ms] * len(q)
    if last_ms:
        dur[-1] = last_ms
    q[0].save(path, save_all=True, append_images=q[1:], duration=dur, loop=0, optimize=False, disposal=1)


def seq(cur, prefix):
    return sorted(n for n in cur if n.startswith(prefix + "_"))


def main():
    cur = shoot()
    os.makedirs(OUT, exist_ok=True)
    rim(frame(cur, "hero"), PAD).save(os.path.join(OUT, "hero.png"), optimize=True)
    for n in ("twelve", "thru"):                 # левый верхний угол окна: значок и что вокруг
        gif(os.path.join(OUT, n + ".gif"), [rim(frame(cur, m, (0, 0, 240, 110), 2)) for m in seq(cur, n)], 800)
    gif(os.path.join(OUT, "play.gif"), [rim(frame(cur, n, (0, 0, 480, 152))) for n in seq(cur, "play")])
    gif(os.path.join(OUT, "slots.gif"), [rim(frame(cur, n)) for n in seq(cur, "slots")], 1000)
    gif(os.path.join(OUT, "order.gif"), [rim(frame(cur, n, (0, 22, 240, 154), 2)) for n in seq(cur, "order")], 1500, 100)   # медленнее: правка номеров читается
    gif(os.path.join(OUT, "legato.gif"), [rim(frame(cur, n)) for n in seq(cur, "legato")], 1000)
    for n in ("stroke", "chord", "feel", "vel", "steps"):
        gif(os.path.join(OUT, n + ".gif"), [rim(frame(cur, m)) for m in seq(cur, n)], 1000)
    total = 0
    for f in sorted(os.listdir(OUT)):
        size = os.path.getsize(os.path.join(OUT, f))
        total += size
        print(f"{f:14s} {size / 1024:8.0f} КБ")
    print(f"{'всего':14s} {total / 1024:8.0f} КБ")


if __name__ == "__main__":
    main()
