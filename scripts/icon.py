"""Draws the Snifang icon: a fang that is also a download arrow. Usage: python scripts/icon.py"""
import pathlib

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
N = 2048


def curve(a, c, b, steps=60):
    return [tuple((1 - t) ** 2 * p + 2 * t * (1 - t) * q + t * t * r for p, q, r in zip(a, c, b)) for t in (i / steps for i in range(steps + 1))]


def draw():
    shade = Image.new("RGB", (1, N))
    for y in range(N):
        t = y / N
        shade.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip((150, 92, 255), (76, 24, 160))))
    mask = Image.new("L", (N, N), 0)
    ImageDraw.Draw(mask).rounded_rectangle((64, 64, N - 64, N - 64), 200, fill=255)
    icon = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    icon.paste(shade.resize((N, N)), (0, 0), mask)
    d = ImageDraw.Draw(icon)
    white = (255, 255, 255, 255)
    # The fang: broad at the gum, curving to a point.
    fang = curve((640, 430), (700, 1060), (1024, 1500)) + curve((1024, 1500), (1348, 1060), (1408, 430)) + curve((1408, 430), (1024, 590), (640, 430))
    d.polygon(fang, fill=white)
    d.polygon(curve((1180, 505), (1170, 1000), (1024, 1500)) + curve((1024, 1500), (1348, 1060), (1408, 430)) + [(1408, 430), (1180, 505)], fill=(221, 212, 240, 255))
    # The tray under it turns the fang into a download arrow.
    d.line([(560, 1420), (560, 1640), (1488, 1640), (1488, 1420)], fill=white, width=130, joint="curve")
    for x, y in ((560, 1420), (1488, 1420), (560, 1640), (1488, 1640)):
        d.ellipse((x - 65, y - 65, x + 65, y + 65), fill=white)
    return icon


icon = draw()
sizes = {n: icon.resize((n, n), Image.LANCZOS) for n in (16, 24, 32, 48, 64, 96, 128, 256)}
sizes[256].save(ROOT / "assets" / "icon.png")
sizes[256].save(ROOT / "assets" / "snifang.ico", sizes=[(n, n) for n in sizes if n != 96], append_images=[i for n, i in sizes.items() if n not in (96, 256)])
for n in (16, 32, 48, 96, 128):
    sizes[n].save(ROOT / "extension" / f"icon{n}.png")
