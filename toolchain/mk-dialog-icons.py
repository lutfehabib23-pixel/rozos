#!/usr/bin/env python3
# rozOS — বার্তা-বাক্সের আইকন (ধাপ ৩৩গ): dialog-info, dialog-warning, dialog-error, dialog-question
# 64×64 PNG → sysroot/usr/share/icons/ (Pillow লাগে; ফন্ট: sysroot-এর Inter-Bold বা DejaVu)
#   python3 toolchain/mk-dialog-icons.py
import os, sys
from PIL import Image, ImageDraw, ImageFont

OUT = 'sysroot/usr/share/icons'
S = 256
FONTS = ['build/root-stage/usr/share/fonts/Inter-Bold.ttf', '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf']
font = None
for f in FONTS:
    if os.path.exists(f):
        font = ImageFont.truetype(f, 170)
        break
if font is None:
    sys.exit('mk-dialog-icons: ফন্ট নেই (আগে make CROSS= — Inter-Bold লাগে)')

def shade(im, draw_shape, top, bottom):
    """উপর থেকে নিচে রঙের ঢাল দিয়ে আকৃতি ভরা, নিচে নরম ছায়া"""
    mask = Image.new('L', (S, S), 0)
    draw_shape(ImageDraw.Draw(mask))
    sh = Image.new('L', (S, S), 0)
    draw_shape(ImageDraw.Draw(sh), off=8)
    from PIL import ImageFilter
    sh = sh.filter(ImageFilter.GaussianBlur(8)).point(lambda v: v * 70 // 255)
    im.paste((0, 0, 0, 255), (0, 0), sh)
    grad = Image.new('RGBA', (S, S))
    gd = ImageDraw.Draw(grad)
    for y in range(S):
        t = y / (S - 1)
        gd.line([(0, y), (S, y)], fill=tuple(int(top[i] * (1 - t) + bottom[i] * t) for i in range(3)) + (255,))
    im.paste(grad, (0, 0), mask)

def glyph(im, ch, color, dy=0):
    d = ImageDraw.Draw(im)
    b = d.textbbox((0, 0), ch, font=font)
    w, h = b[2] - b[0], b[3] - b[1]
    d.text(((S - w) / 2 - b[0], (S - h) / 2 - b[1] + dy), ch, font=font, fill=color)

def circle(d, off=0):
    d.ellipse([16, 16 + off, S - 16, S - 16 + off], fill=255)

def triangle(d, off=0):
    # গোল কোণের ত্রিভুজ: ছোট ত্রিভুজ + মোটা গোল-জোড়া ধার
    pts = [(S / 2, 40 + off), (S - 34, S - 40 + off), (34, S - 40 + off)]
    d.polygon(pts, fill=255)
    d.line(pts + [pts[0]], fill=255, width=40, joint='curve')
    for (x, y) in pts:
        d.ellipse([x - 20, y - 20, x + 20, y + 20], fill=255)

def make(name, shape, top, bottom, ch, fg, dy=0):
    im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    shade(im, shape, top, bottom)
    if ch == 'x':
        d = ImageDraw.Draw(im)
        a, b = 82, S - 82
        d.line([(a, a), (b, b)], fill=fg, width=30)
        d.line([(b, a), (a, b)], fill=fg, width=30)
    else:
        glyph(im, ch, fg, dy)
    im.resize((64, 64), Image.LANCZOS).save(os.path.join(OUT, name + '.png'))
    print('  ICON   ', name)

os.makedirs(OUT, exist_ok=True)
make('dialog-info', circle, (70, 150, 245), (25, 95, 205), 'i', (255, 255, 255))
make('dialog-question', circle, (70, 150, 245), (25, 95, 205), '?', (255, 255, 255))
make('dialog-error', circle, (240, 85, 80), (195, 35, 35), 'x', (255, 255, 255))
make('dialog-warning', triangle, (255, 215, 70), (240, 170, 20), '!', (40, 30, 10), dy=18)
