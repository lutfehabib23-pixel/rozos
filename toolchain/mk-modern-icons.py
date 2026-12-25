#!/usr/bin/env python3
# rozOS — Modern থিমের আইকন বানানো (ধাপ ৩২চ)
#
#   python3 toolchain/mk-modern-icons.py      → sysroot/usr/share/icons/modern/*.png (২৫৬×২৫৬, স্বচ্ছ; ধাপ ৪০চ-এর আগে ৬৪)
#
# Windows 11-এর Fluent ধাঁচে সমতল রঙিন আকার (নিজে আঁকা — কারও ছবি/লোগো নয়)। ২৫৬ px-এ এঁকে
# LANCZOS দিয়ে ৬৪-তে নামানো (মসৃণ ধার)। Modern/Light থিমে librozui আগে এই ফোল্ডার দেখে
# (ui_icon_image); Classic আগের আইকনই পায়। Pillow লাগে: pip install pillow
import os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(__file__), '..', 'sysroot', 'usr', 'share', 'icons', 'modern')
S = 256


def new():
    im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def save(im, name):                  # ধাপ ৪০চ: ২৫৬ px-ই রাখা (Files-এর ৯৬ px আইকনে ঝাপসা নয়); আগে ৬৪-তে নামানো
    im.save(os.path.join(OUT, name + '.png'))


def page(d, color=(250, 250, 252), fold=(214, 220, 230)):
    d.rounded_rectangle([48, 20, 208, 236], radius=18, fill=color, outline=(196, 202, 214), width=4)
    d.polygon([(160, 20), (208, 68), (160, 68)], fill=fold)


def folder(d, body=(255, 196, 64), back=(236, 164, 32)):
    d.rounded_rectangle([20, 52, 120, 100], radius=14, fill=back)
    d.rounded_rectangle([20, 72, 236, 212], radius=16, fill=back)
    d.rounded_rectangle([20, 92, 236, 212], radius=16, fill=body)


def badge(d, text_color, label, bg):
    d.rounded_rectangle([88, 150, 232, 224], radius=14, fill=bg)
    d.text((104, 158), label, fill=text_color, font_size=52)


def main():
    os.makedirs(OUT, exist_ok=True)

    im, d = new()                                     # terminal
    d.rounded_rectangle([16, 36, 240, 220], radius=24, fill=(32, 34, 40), outline=(80, 86, 98), width=4)
    d.rounded_rectangle([16, 36, 240, 74], radius=24, fill=(60, 64, 74))
    d.rectangle([16, 56, 240, 74], fill=(60, 64, 74))
    d.line([(56, 108), (96, 140), (56, 172)], fill=(96, 214, 150), width=14, joint='curve')
    d.line([(112, 176), (176, 176)], fill=(230, 230, 236), width=12)
    save(im, 'terminal')

    im, d = new(); folder(d); save(im, 'files')
    im, d = new(); folder(d); save(im, 'folder')

    im, d = new()                                     # locked-folder
    folder(d, body=(170, 178, 196), back=(140, 148, 168))
    d.rounded_rectangle([104, 124, 168, 186], radius=8, fill=(60, 66, 80))
    d.arc([112, 92, 160, 140], 180, 360, fill=(60, 66, 80), width=10)
    save(im, 'locked-folder')

    im, d = new()                                     # code: কাগজ + </>
    page(d, color=(236, 242, 255))
    d.line([(100, 112), (72, 140), (100, 168)], fill=(0, 103, 192), width=14, joint='curve')
    d.line([(156, 112), (184, 140), (156, 168)], fill=(0, 103, 192), width=14, joint='curve')
    d.line([(140, 104), (116, 176)], fill=(124, 92, 220), width=12)
    save(im, 'code')

    im, d = new()                                     # c-file
    page(d)
    d.ellipse([84, 108, 172, 196], outline=(0, 103, 192), width=18)
    d.rectangle([150, 136, 180, 168], fill=(250, 250, 252))
    save(im, 'c-file')

    im, d = new()                                     # calculator
    d.rounded_rectangle([44, 20, 212, 236], radius=24, fill=(60, 66, 80))
    d.rounded_rectangle([64, 40, 192, 88], radius=10, fill=(210, 232, 214))
    for r in range(3):
        for c in range(3):
            x, y = 64 + c * 46, 104 + r * 44
            col = (255, 150, 40) if c == 2 else (120, 128, 146)
            d.rounded_rectangle([x, y, x + 36, y + 34], radius=8, fill=col)
    save(im, 'calculator')

    im, d = new()                                     # paint: প্যালেট + তুলি
    d.ellipse([20, 44, 220, 220], fill=(246, 236, 220), outline=(210, 190, 160), width=4)
    d.ellipse([120, 150, 164, 194], fill=(0, 0, 0, 0))
    for (x, y, c) in [(60, 96, (230, 60, 60)), (100, 70, (250, 190, 40)), (148, 74, (60, 180, 90)),
                      (178, 112, (40, 120, 230)), (64, 146, (150, 80, 200))]:
        d.ellipse([x, y, x + 32, y + 32], fill=c)
    d.line([(150, 210), (232, 24)], fill=(120, 80, 40), width=16)
    save(im, 'paint')

    im, d = new()                                     # images / image-file: ছবি
    d.rounded_rectangle([24, 44, 232, 212], radius=18, fill=(120, 190, 250), outline=(70, 130, 200), width=4)
    d.polygon([(40, 196), (104, 116), (152, 172), (176, 148), (216, 196)], fill=(60, 170, 100))
    d.ellipse([164, 66, 204, 106], fill=(255, 214, 80))
    save(im, 'images')
    im2 = im.copy(); save(im2, 'image-file')

    im, d = new()                                     # help: নীল বৃত্তে ?
    d.ellipse([28, 28, 228, 228], fill=(0, 103, 192))
    d.text((96, 52), "?", fill=(255, 255, 255), font_size=150)
    save(im, 'help')

    im, d = new()                                     # settings: গিয়ার
    import math
    cx = cy = 128
    pts = []
    for i in range(16):
        a = i * math.pi / 8
        r = 104 if i % 2 == 0 else 80
        pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    d.polygon(pts, fill=(110, 118, 136))
    d.ellipse([60, 60, 196, 196], fill=(110, 118, 136))
    d.ellipse([96, 96, 160, 160], fill=(0, 0, 0, 0))
    save(im, 'settings')

    im, d = new()                                     # about: নীল বৃত্তে i
    d.ellipse([28, 28, 228, 228], fill=(0, 103, 192))
    d.ellipse([114, 62, 142, 90], fill=(255, 255, 255))
    d.rounded_rectangle([114, 106, 142, 194], radius=8, fill=(255, 255, 255))
    save(im, 'about')

    im, d = new(); page(d); save(im, 'file')

    im, d = new()                                     # text-file: লাইন
    page(d)
    for i, w in enumerate([110, 96, 110, 70]):
        d.rounded_rectangle([76, 100 + i * 28, 76 + w, 112 + i * 28], radius=6, fill=(150, 160, 178))
    save(im, 'text-file')

    im, d = new()                                     # pdf-file
    page(d)
    d.rounded_rectangle([60, 140, 196, 200], radius=10, fill=(214, 48, 49))
    d.text((80, 140), "PDF", fill=(255, 255, 255), font_size=50)
    save(im, 'pdf-file')

    im, d = new()                                     # video-file
    page(d)
    d.rounded_rectangle([68, 104, 188, 192], radius=12, fill=(40, 44, 56))
    d.polygon([(112, 124), (112, 172), (152, 148)], fill=(255, 170, 40))
    save(im, 'video-file')

    im, d = new()                                     # audio-file
    page(d)
    d.ellipse([84, 160, 124, 196], fill=(124, 92, 220))
    d.line([(120, 176), (120, 104), (172, 92), (172, 160)], fill=(124, 92, 220), width=12)
    d.ellipse([136, 144, 176, 180], fill=(124, 92, 220))
    save(im, 'audio-file')

    im, d = new()                                     # program: জানালা
    d.rounded_rectangle([24, 40, 232, 216], radius=18, fill=(244, 246, 250), outline=(150, 160, 178), width=6)
    d.rounded_rectangle([24, 40, 232, 84], radius=18, fill=(0, 103, 192))
    d.rectangle([24, 66, 232, 84], fill=(0, 103, 192))
    save(im, 'program')

    print('modern icons:', len([f for f in os.listdir(OUT) if f.endswith('.png')]), '→', os.path.normpath(OUT))


if __name__ == '__main__':
    main()
