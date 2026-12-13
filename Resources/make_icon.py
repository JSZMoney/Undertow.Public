# Draws Resources/icon.png (the Undertow app icon). Usage: python3 make_icon.py icon.png
# Same family look as Undertow Rack's icon (teal on a dark blue-green tile); Undertow's motif is a
# quick wave (the note) riding over a slower, deeper wave beneath it (the sub an octave down).
import math, sys
from PIL import Image, ImageDraw, ImageFilter
S = 2
N = 1024 * S
img = Image.new("RGBA", (N, N), (0, 0, 0, 0))
tile = 824 * S; r = 185 * S; x0 = (N - tile) // 2; y0 = x0 - 10 * S
shadow = Image.new("RGBA", (N, N), (0, 0, 0, 0))
ImageDraw.Draw(shadow).rounded_rectangle([x0, y0 + 18 * S, x0 + tile, y0 + tile + 18 * S], r, fill=(0, 0, 0, 110))
img.alpha_composite(shadow.filter(ImageFilter.GaussianBlur(22 * S)))
grad = Image.new("RGBA", (N, N)); gd = ImageDraw.Draw(grad)
top, bot = (24, 52, 62), (9, 18, 22)
for y in range(y0, y0 + tile):
    t = (y - y0) / tile
    gd.line([(0, y), (N, y)], fill=tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,))
mask = Image.new("L", (N, N), 0)
ImageDraw.Draw(mask).rounded_rectangle([x0, y0, x0 + tile, y0 + tile], r, fill=255)
img.paste(grad, (0, 0), mask)
layer = Image.new("RGBA", (N, N), (0, 0, 0, 0))
teal = (63, 184, 175)
waves = [  # (centre y, amplitude, cycles, alpha, width): the note on top, its octave-down sub below
    (0.36, 0.045, 2.5, 120, 40),
    (0.62, 0.120, 1.25, 255, 78),
]
margin = 0.16
for cy, amp, cyc, alpha, w in waves:
    m = Image.new("L", (N, N), 0); md = ImageDraw.Draw(m); rr = w * S / 2
    for i in range(1601):
        t = i / 1600
        x = x0 + tile * (margin + (1 - 2 * margin) * t)
        y = y0 + tile * (cy + amp * math.sin(2 * math.pi * cyc * t))
        md.ellipse([x - rr, y - rr, x + rr, y + rr], fill=255)
    colour = Image.new("RGBA", (N, N), teal + (255,))
    colour.putalpha(m.point(lambda v: v * alpha // 255))
    layer.alpha_composite(colour)
img.alpha_composite(Image.composite(layer, Image.new("RGBA", (N, N), (0, 0, 0, 0)), mask))
img.resize((1024, 1024), Image.LANCZOS).save(sys.argv[1])
