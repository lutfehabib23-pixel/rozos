#!/usr/bin/env python3
# rozOS — বাকি আইকন আঁকা (ধাপ ৪০চ)
#
#   python3 toolchain/mk-icons.py                 → sysroot/usr/share/icons/*.png (Classic) আর
#                                                   sysroot/usr/share/icons/modern/*.png (Modern)
#   python3 toolchain/mk-icons.py --out DIR       অন্য ফোল্ডারে (DIR আর DIR/modern)
#   python3 toolchain/mk-icons.py --sheet a.png   সব আইকন এক ছবিতে (দেখার জন্য)
#
# সব নিজে আঁকা (কারও ছবি/লোগো নয়)। ২৫৬ px-এ আঁকা, ২৫৬×২৫৬ স্বচ্ছ PNG (Files-এর বড় আইকনে পরিষ্কার)।
# Classic: রঙিন gradient, গাঢ় ধার, হালকা ছায়া — আগের Classic প্যাকের কাছাকাছি।
# Modern: সমতল রং (mk-modern-icons.py-এর ধাঁচ)।
# যে নামের ছবি আগে থেকে আছে সেটা কখনো লেখা হয় না (তোমার নিজের ছবি নিরাপদ)।
# Pillow লাগে: pip install pillow
import argparse, math, os
from PIL import Image, ImageDraw, ImageFilter, ImageChops, ImageFont

S = 256
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
FONT = os.path.join(ROOT, 'sysroot', 'usr', 'share', 'fonts', 'DejaVuSans.ttf')

BLUE, GREEN, RED, ORANGE = (52, 120, 246), (46, 170, 90), (230, 72, 64), (245, 160, 40)
YELLOW, PURPLE, GRAY, TEAL = (255, 196, 64), (150, 90, 220), (120, 128, 140), (30, 170, 180)
PAGE, DARK, BROWN, WHITE = (250, 250, 252), (44, 50, 62), (196, 140, 80), (255, 255, 255)


def mix(c, t, k):
    return tuple(int(a + (b - a) * k) for a, b in zip(c, t))


def light(c, k): return mix(c, (255, 255, 255), k)
def dark(c, k): return mix(c, (0, 0, 0), k)


class Icon:
    """এক আইকনের ক্যানভাস — প্রতিটা আকার একটা mask, Classic-এ gradient/ধার/ছায়া"""

    def __init__(self, classic):
        self.classic = classic
        self.im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
        self.sh = Image.new('L', (S, S), 0)

    def shape(self, fn, color, edge=True, flat=False):
        m = Image.new('L', (S, S), 0)
        fn(ImageDraw.Draw(m), 255)
        if self.classic and not flat:
            g = Image.new('RGBA', (1, S))
            top, bot = light(color, 0.28), dark(color, 0.12)
            for y in range(S):
                g.putpixel((0, y), mix(top, bot, y / (S - 1)) + (255,))
            fill = g.resize((S, S))
            self.sh = ImageChops.lighter(self.sh, m)
        else:
            fill = Image.new('RGBA', (S, S), color + (255,))
        layer = Image.new('RGBA', (S, S), (0, 0, 0, 0))
        layer.paste(fill, (0, 0), m)
        self.im = Image.alpha_composite(self.im, layer)
        if self.classic and edge and not flat:
            e = ImageChops.subtract(m, m.filter(ImageFilter.MinFilter(7)))
            ol = Image.new('RGBA', (S, S), dark(color, 0.35) + (255,))
            layer = Image.new('RGBA', (S, S), (0, 0, 0, 0))
            layer.paste(ol, (0, 0), e)
            self.im = Image.alpha_composite(self.im, layer)

    def final(self):
        im = self.im
        if self.classic:
            sh = self.sh.filter(ImageFilter.GaussianBlur(7)).point(lambda v: v * 0.35)
            base = Image.new('RGBA', (S, S), (0, 0, 0, 0))
            base.paste(Image.new('RGBA', (S, S), (0, 0, 0, 255)), (0, 7), sh)
            im = Image.alpha_composite(base, im)
        return im                          # ২৫৬×২৫৬ (Files-এর ৯৬ px আইকনেও পরিষ্কার)


# ---------- ছোট অংশ ----------

def page(ic, color=PAGE):
    ic.shape(lambda d, v: d.polygon([(52, 30), (162, 30), (204, 72), (204, 226), (52, 226)], fill=v), color)
    ic.shape(lambda d, v: d.polygon([(162, 30), (204, 72), (162, 72)], fill=v), (206, 212, 224), edge=False)


def lines(ic, x0, x1, ys, color=(170, 178, 192), w=10):
    for y in ys:
        ic.shape(lambda d, v, y=y: d.rounded_rectangle([x0, y, x1, y + w], radius=w // 2, fill=v), color, edge=False, flat=True)


def circle(ic, cx, cy, r, color, edge=True):
    ic.shape(lambda d, v: d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=v), color, edge)


def badge_plus(ic, cx=184, cy=196, r=46, color=GREEN):
    circle(ic, cx, cy, r, color)
    ic.shape(lambda d, v: (d.rectangle([cx - 26, cy - 7, cx + 26, cy + 7], fill=v),
                           d.rectangle([cx - 7, cy - 26, cx + 7, cy + 26], fill=v)), WHITE, edge=False, flat=True)


def play(ic, cx, cy, r, color=WHITE):
    ic.shape(lambda d, v: d.polygon([(cx - r * 0.45, cy - r * 0.6), (cx - r * 0.45, cy + r * 0.6), (cx + r * 0.6, cy)], fill=v),
             color, edge=False, flat=True)


def gear(ic, cx, cy, r, color, hole=PAGE):
    def fn(d, v):
        for k in range(8):
            a = k * math.pi / 4
            pts = []
            for dx, dy in ((-0.16, 0.7), (0.16, 0.7), (0.16, 1.0), (-0.16, 1.0)):
                x, y = dx * r, dy * r
                pts.append((cx + x * math.cos(a) - y * math.sin(a), cy + x * math.sin(a) + y * math.cos(a)))
            d.polygon(pts, fill=v)
        d.ellipse([cx - r * 0.78, cy - r * 0.78, cx + r * 0.78, cy + r * 0.78], fill=v)
    ic.shape(fn, color)
    circle(ic, cx, cy, int(r * 0.32), hole, edge=False)


def folder(ic, body=YELLOW):
    ic.shape(lambda d, v: d.rounded_rectangle([24, 52, 124, 100], radius=14, fill=v), dark(body, 0.12))
    ic.shape(lambda d, v: d.rounded_rectangle([24, 76, 232, 216], radius=16, fill=v), body)


def arrow_up(ic, cx, cy, s, color):
    ic.shape(lambda d, v: d.polygon([(cx, cy - s), (cx + s, cy), (cx + s * 0.42, cy), (cx + s * 0.42, cy + s),
                                     (cx - s * 0.42, cy + s), (cx - s * 0.42, cy), (cx - s, cy)], fill=v), color)


def arrow_down(ic, cx, cy, s, color):
    ic.shape(lambda d, v: d.polygon([(cx, cy + s), (cx + s, cy), (cx + s * 0.42, cy), (cx + s * 0.42, cy - s),
                                     (cx - s * 0.42, cy - s), (cx - s * 0.42, cy), (cx - s, cy)], fill=v), color)


def globe(ic, cx, cy, r, color=BLUE):
    circle(ic, cx, cy, r, color)
    ic.shape(lambda d, v: (d.ellipse([cx - r * 0.45, cy - r, cx + r * 0.45, cy + r], outline=v, width=8),
                           d.line([cx - r, cy, cx + r, cy], fill=v, width=8),
                           d.line([cx, cy - r, cx, cy + r], fill=v, width=8),
                           d.arc([cx - r, cy - r * 1.5, cx + r, cy - r * 0.2], 30, 150, fill=v, width=7),
                           d.arc([cx - r, cy + r * 0.2, cx + r, cy + r * 1.5], 210, 330, fill=v, width=7)),
             light(color, 0.75), edge=False, flat=True)


def note(ic, cx, cy, color=PURPLE):
    ic.shape(lambda d, v: (d.ellipse([cx - 40, cy + 20, cx + 4, cy + 56], fill=v),
                           d.rectangle([cx - 8, cy - 50, cx + 4, cy + 40], fill=v),
                           d.polygon([(cx - 8, cy - 50), (cx + 40, cy - 30), (cx + 40, cy - 8), (cx + 4, cy - 26)], fill=v)), color)


def window(ic, box, title=BLUE, body=(236, 240, 246)):
    x0, y0, x1, y1 = box
    ic.shape(lambda d, v: d.rounded_rectangle(box, radius=16, fill=v), body)
    ic.shape(lambda d, v: d.rounded_rectangle([x0, y0, x1, y0 + 40], radius=16, fill=v) or d.rectangle([x0, y0 + 20, x1, y0 + 40], fill=v), title, edge=False)


def screen(ic, box, inner=DARK):
    x0, y0, x1, y1 = box
    ic.shape(lambda d, v: d.rounded_rectangle(box, radius=14, fill=v), (70, 76, 90))
    ic.shape(lambda d, v: d.rectangle([x0 + 12, y0 + 12, x1 - 12, y1 - 12], fill=v), inner, edge=False)


def check(ic, pts, color, w=22):
    ic.shape(lambda d, v: d.line(pts, fill=v, width=w, joint='curve'), color, edge=False, flat=True)


# ---------- আইকনগুলো ----------

def i_file(ic): page(ic)
def i_program(ic):
    window(ic, (28, 40, 228, 216))
    gear(ic, 128, 140, 54, GRAY, (236, 240, 246))
def i_app_file(ic):
    page(ic)
    window(ic, (78, 90, 178, 170))
    ic.shape(lambda d, v: d.rounded_rectangle([40, 160, 112, 232], radius=10, fill=v), WHITE)
    ic.shape(lambda d, v: (d.line([(60, 214), (60, 190), (90, 182)], fill=v, width=12, joint='curve'),
                           d.polygon([(84, 168), (104, 182), (84, 196)], fill=v)), BLUE, edge=False, flat=True)
def i_archive_file(ic):
    page(ic, (236, 214, 176))
    for k in range(6):
        y = 40 + k * 24
        ic.shape(lambda d, v, y=y, k=k: d.rectangle([116 + (k % 2) * 12, y, 128 + (k % 2) * 12, y + 14], fill=v), DARK, edge=False, flat=True)
    ic.shape(lambda d, v: d.rounded_rectangle([108, 176, 148, 216], radius=6, fill=v), GRAY)
def i_audio_file(ic):
    page(ic)
    note(ic, 134, 130)
def i_video_file(ic):
    page(ic)
    ic.shape(lambda d, v: d.rounded_rectangle([74, 100, 182, 182], radius=12, fill=v), DARK)
    play(ic, 132, 141, 40, ORANGE)
def i_doc_file(ic):
    page(ic)
    ic.shape(lambda d, v: d.rectangle([64, 84, 192, 108], fill=v), BLUE, edge=False)
    lines(ic, 72, 184, (124, 146, 168, 190))
def i_sheet_file(ic):
    page(ic)
    ic.shape(lambda d, v: d.rectangle([70, 88, 186, 200], fill=v), GREEN, edge=False)
    ic.shape(lambda d, v: [d.rectangle([76 + c * 38, 94 + r * 27, 106 + c * 38, 115 + r * 27], fill=v)
                           for c in range(3) for r in range(4)], WHITE, edge=False, flat=True)
def i_font_file(ic):
    page(ic)
    f = ImageFont.truetype(FONT, 96)
    ic.shape(lambda d, v: d.text((128, 150), 'Aa', font=f, fill=v, anchor='mm'), DARK, edge=False)
def i_script_file(ic):
    page(ic)
    ic.shape(lambda d, v: d.rounded_rectangle([66, 92, 190, 196], radius=10, fill=v), DARK)
    check(ic, [(88, 122), (114, 144), (88, 166)], GREEN, 14)
    ic.shape(lambda d, v: d.rectangle([124, 160, 168, 172], fill=v), WHITE, edge=False, flat=True)
def i_web_file(ic):
    page(ic)
    globe(ic, 128, 148, 58)
def i_new(ic):
    page(ic)
    badge_plus(ic)
def i_open(ic):
    ic.shape(lambda d, v: d.rounded_rectangle([24, 52, 124, 100], radius=14, fill=v), dark(YELLOW, 0.12))
    ic.shape(lambda d, v: d.rounded_rectangle([24, 76, 212, 216], radius=16, fill=v), dark(YELLOW, 0.1))
    ic.shape(lambda d, v: d.rounded_rectangle([60, 60, 190, 170], radius=6, fill=v), PAGE)
    ic.shape(lambda d, v: d.polygon([(52, 120), (244, 120), (212, 216), (24, 216)], fill=v), light(YELLOW, 0.1))
def i_save(ic):
    ic.shape(lambda d, v: d.polygon([(32, 32), (196, 32), (224, 60), (224, 224), (32, 224)], fill=v), BLUE)
    ic.shape(lambda d, v: d.rectangle([70, 32, 178, 96], fill=v), (210, 216, 226), edge=False)
    ic.shape(lambda d, v: d.rectangle([144, 42, 164, 86], fill=v), dark(BLUE, 0.2), edge=False, flat=True)
    ic.shape(lambda d, v: d.rounded_rectangle([60, 130, 196, 224], radius=8, fill=v), PAGE, edge=False)
    lines(ic, 80, 176, (156, 184))
def i_compile(ic):
    gear(ic, 116, 116, 84, ORANGE, light(ORANGE, 0.7))
    badge_plus(ic, 190, 192, 40, BLUE)
def i_run(ic):
    circle(ic, 128, 128, 100, GREEN)
    play(ic, 136, 128, 92)
def i_find(ic):
    ic.shape(lambda d, v: d.line([(150, 150), (220, 220)], fill=v, width=36), DARK)
    circle(ic, 104, 104, 76, (90, 100, 116))
    circle(ic, 104, 104, 56, (170, 210, 250), edge=False)
def i_up(ic):
    arrow_up(ic, 128, 112, 92, GREEN)
def i_about(ic):
    circle(ic, 128, 128, 100, BLUE)
    ic.shape(lambda d, v: (d.ellipse([112, 58, 144, 90], fill=v), d.rounded_rectangle([112, 106, 144, 200], radius=10, fill=v)),
             WHITE, edge=False, flat=True)
def i_clock(ic):
    circle(ic, 128, 128, 104, BLUE)
    circle(ic, 128, 128, 84, PAGE, edge=False)
    ic.shape(lambda d, v: (d.line([(128, 128), (128, 66)], fill=v, width=14), d.line([(128, 128), (172, 152)], fill=v, width=14)),
             DARK, edge=False, flat=True)
    circle(ic, 128, 128, 12, RED, edge=False)
def i_edit(ic):
    page(ic)
    lines(ic, 72, 150, (96, 120, 144))
    ic.shape(lambda d, v: d.polygon([(204, 104), (230, 130), (130, 230), (96, 238), (104, 204)], fill=v), ORANGE)
    ic.shape(lambda d, v: d.polygon([(104, 204), (130, 230), (96, 238)], fill=v), (240, 210, 170), edge=False)
def i_demo(ic):
    circle(ic, 92, 96, 64, RED)
    ic.shape(lambda d, v: d.polygon([(170, 40), (236, 150), (104, 150)], fill=v), GREEN)
    ic.shape(lambda d, v: d.rounded_rectangle([96, 136, 200, 232], radius=12, fill=v), BLUE)
def i_package(ic):
    ic.shape(lambda d, v: d.polygon([(128, 24), (228, 70), (128, 116), (28, 70)], fill=v), light(BROWN, 0.25))
    ic.shape(lambda d, v: d.polygon([(28, 70), (128, 116), (128, 236), (28, 190)], fill=v), BROWN)
    ic.shape(lambda d, v: d.polygon([(228, 70), (128, 116), (128, 236), (228, 190)], fill=v), dark(BROWN, 0.18))
    ic.shape(lambda d, v: d.polygon([(70, 50), (170, 96), (190, 86), (90, 40)], fill=v), (232, 216, 180), edge=False)
def i_net_tool(ic):
    ic.shape(lambda d, v: (d.line([(128, 70), (60, 186)], fill=v, width=14), d.line([(128, 70), (196, 186)], fill=v, width=14),
                           d.line([(60, 186), (196, 186)], fill=v, width=14)), GRAY, edge=False)
    circle(ic, 128, 70, 44, BLUE)
    circle(ic, 60, 186, 40, GREEN)
    circle(ic, 196, 186, 40, ORANGE)
def i_kernel(ic):
    ic.shape(lambda d, v: [d.rectangle([60 + k * 34, 20, 76 + k * 34, 236], fill=v) for k in range(5)] +
             [d.rectangle([20, 60 + k * 34, 236, 76 + k * 34], fill=v) for k in range(5)], (190, 196, 206), edge=False)
    ic.shape(lambda d, v: d.rounded_rectangle([44, 44, 212, 212], radius=16, fill=v), DARK)
    ic.shape(lambda d, v: d.rounded_rectangle([88, 88, 168, 168], radius=10, fill=v), ORANGE)
def i_monitor(ic):
    screen(ic, (24, 44, 232, 212))
    ic.shape(lambda d, v: d.line([(46, 140), (86, 140), (104, 96), (130, 178), (152, 118), (166, 140), (210, 140)], fill=v,
                                 width=12, joint='curve'), GREEN, edge=False, flat=True)
def i_power(ic):
    circle(ic, 128, 128, 104, RED)
    ic.shape(lambda d, v: (d.arc([72, 72, 184, 184], -60, 240, fill=v, width=18), d.rounded_rectangle([119, 50, 137, 130], radius=8, fill=v)),
             WHITE, edge=False, flat=True)
def i_reboot(ic):
    circle(ic, 128, 128, 104, BLUE)
    ic.shape(lambda d, v: (d.arc([70, 70, 186, 186], 20, 320, fill=v, width=18), d.polygon([(186, 70), (190, 126), (140, 104)], fill=v)),
             WHITE, edge=False, flat=True)
def i_selftest(ic):
    ic.shape(lambda d, v: d.rounded_rectangle([44, 36, 212, 236], radius=16, fill=v), BROWN)
    ic.shape(lambda d, v: d.rectangle([62, 60, 194, 220], fill=v), PAGE, edge=False)
    ic.shape(lambda d, v: d.rounded_rectangle([92, 22, 164, 62], radius=10, fill=v), GRAY)
    check(ic, [(86, 140), (118, 176), (176, 104)], GREEN, 24)
def i_system_info(ic):
    screen(ic, (20, 40, 236, 190), (60, 120, 220))
    ic.shape(lambda d, v: d.polygon([(100, 190), (156, 190), (170, 226), (86, 226)], fill=v), GRAY)
    ic.shape(lambda d, v: (d.ellipse([116, 66, 140, 90], fill=v), d.rounded_rectangle([116, 100, 140, 166], radius=8, fill=v)),
             WHITE, edge=False, flat=True)
def i_game_new(ic):
    ic.shape(lambda d, v: (d.rounded_rectangle([20, 70, 220, 180], radius=50, fill=v),
                           d.ellipse([20, 120, 100, 210], fill=v), d.ellipse([140, 120, 220, 210], fill=v)), PURPLE)
    ic.shape(lambda d, v: (d.rectangle([52, 112, 68, 160], fill=v), d.rectangle([36, 128, 84, 144], fill=v)), WHITE, edge=False, flat=True)
    circle(ic, 160, 116, 12, YELLOW, edge=False)
    circle(ic, 186, 140, 12, GREEN, edge=False)
    badge_plus(ic, 196, 206, 40)
def i_download(ic):
    globe(ic, 110, 110, 86)
    circle(ic, 186, 186, 54, GREEN)
    arrow_down(ic, 186, 180, 30, WHITE)
def i_spinner(ic):
    for k in range(8):
        a = k * math.pi / 4
        circle(ic, int(128 + 84 * math.cos(a)), int(128 + 84 * math.sin(a)), 14 + k * 2, mix(light(BLUE, 0.7), BLUE, k / 7), edge=False)

# Modern-এ আগে ছবি ছিল না এমন (Classic-এ আছে — এগুলো শুধু modern/-এ লেখা হয়)
def i_this_pc(ic):
    screen(ic, (40, 48, 216, 168), (80, 150, 240))
    ic.shape(lambda d, v: d.polygon([(20, 176), (236, 176), (220, 208), (36, 208)], fill=v), GRAY)
def i_drive(ic, led=GREEN, band=None):
    ic.shape(lambda d, v: d.rounded_rectangle([24, 88, 232, 184], radius=18, fill=v), (150, 156, 168))
    if band: ic.shape(lambda d, v: d.rectangle([36, 100, 120, 172], fill=v), band, edge=False)
    circle(ic, 200, 152, 10, led, edge=False)
def i_drive_system(ic): i_drive(ic, GREEN, BLUE)
def i_drive_usb(ic):
    ic.shape(lambda d, v: d.rounded_rectangle([40, 96, 176, 160], radius=14, fill=v), BLUE)
    ic.shape(lambda d, v: d.rectangle([176, 104, 228, 152], fill=v), (196, 202, 212))
    ic.shape(lambda d, v: (d.rectangle([190, 116, 202, 126], fill=v), d.rectangle([210, 130, 222, 140], fill=v)), DARK, edge=False, flat=True)
def i_drive_cd(ic):                                        # ধাপ ৪১ল: CD/DVD
    circle(ic, 128, 128, 104, (196, 206, 222))
    ic.shape(lambda d, v: (d.pieslice([32, 32, 224, 224], 200, 235, fill=v), d.pieslice([32, 32, 224, 224], 20, 55, fill=v)), BLUE, edge=False, flat=True)
    circle(ic, 128, 128, 40, (150, 156, 168))
    circle(ic, 128, 128, 16, DARK, edge=False)
def i_delete(ic):
    circle(ic, 128, 128, 100, RED)
    ic.shape(lambda d, v: (d.line([(86, 86), (170, 170)], fill=v, width=26), d.line([(170, 86), (86, 170)], fill=v, width=26)),
             WHITE, edge=False, flat=True)
def i_new_folder(ic):
    folder(ic)
    badge_plus(ic, 190, 196, 46, BLUE)
def i_notepad(ic):
    ic.shape(lambda d, v: d.rounded_rectangle([48, 36, 208, 236], radius=14, fill=v), PAGE)
    ic.shape(lambda d, v: d.rectangle([48, 36, 208, 70], fill=v), BLUE, edge=False)
    lines(ic, 70, 186, (96, 124, 152, 180, 208))
def _folder_with(sym):
    def f(ic):
        folder(ic)
        sym(ic)
    return f
i_folder_desktop = _folder_with(lambda ic: screen(ic, (88, 112, 168, 176), (80, 150, 240)))
i_folder_documents = _folder_with(lambda ic: (ic.shape(lambda d, v: d.rectangle([100, 100, 156, 186], fill=v), PAGE), lines(ic, 110, 146, (120, 140, 160), w=8)))
i_folder_downloads = _folder_with(lambda ic: arrow_down(ic, 128, 150, 40, WHITE))
i_folder_music = _folder_with(lambda ic: note(ic, 132, 136, WHITE))
i_folder_pictures = _folder_with(lambda ic: ic.shape(lambda d, v: d.polygon([(84, 190), (120, 128), (146, 164), (160, 146), (180, 190)], fill=v), WHITE))
i_folder_videos = _folder_with(lambda ic: play(ic, 132, 148, 50))
def i_debug(ic):
    ic.shape(lambda d, v: [d.line([(62, 104 + k * 40), (194, 104 + k * 40)], fill=v, width=14) for k in range(3)] +
             [d.line([(100, 50), (124, 92)], fill=v, width=12), d.line([(156, 50), (132, 92)], fill=v, width=12)], GRAY, edge=False)
    ic.shape(lambda d, v: d.ellipse([86, 80, 170, 220], fill=v), RED)
    ic.shape(lambda d, v: d.line([(128, 96), (128, 210)], fill=v, width=8), dark(RED, 0.3), edge=False, flat=True)
def i_debug_continue(ic): play(ic, 136, 128, 150, GREEN) if not ic.classic else (circle(ic, 128, 128, 100, GREEN), play(ic, 136, 128, 92))
def i_debug_stop(ic): ic.shape(lambda d, v: d.rounded_rectangle([52, 52, 204, 204], radius=18, fill=v), RED)
def _step(kind):
    def f(ic):
        circle(ic, 128, 204, 24, ORANGE)
        if kind == 'over':
            ic.shape(lambda d, v: (d.arc([40, 50, 216, 226], 190, 350, fill=v, width=18), d.polygon([(196, 120), (232, 120), (214, 160)], fill=v)), BLUE, edge=False)
        elif kind == 'into':
            ic.shape(lambda d, v: (d.rectangle([119, 30, 137, 140], fill=v), d.polygon([(92, 130), (164, 130), (128, 172)], fill=v)), BLUE, edge=False)
        else:
            ic.shape(lambda d, v: (d.rectangle([119, 70, 137, 170], fill=v), d.polygon([(92, 80), (164, 80), (128, 30)], fill=v)), BLUE, edge=False)
    return f
i_debug_stepover, i_debug_stepinto, i_debug_stepout = _step('over'), _step('into'), _step('out')

# দুই থিমেই লেখা (Classic-এ নাম না থাকলে, Modern-এ নাম না থাকলে)
BOTH = ['file', 'program', 'app-file', 'archive-file', 'audio-file', 'video-file', 'doc-file', 'sheet-file', 'font-file',
        'script-file', 'web-file', 'new', 'open', 'save', 'compile', 'run', 'find', 'up', 'about',
        'clock', 'edit', 'demo', 'package', 'net-tool', 'kernel', 'monitor', 'power', 'reboot', 'selftest',
        'system-info', 'game-new', 'download', 'spinner', 'drive-cd']
# শুধু Modern-এ (Classic-এ ছবি আগেই আছে)
MODERN_ONLY = ['this-pc', 'drive', 'drive-system', 'drive-usb', 'delete', 'new-folder', 'notepad',
               'folder-desktop', 'folder-documents', 'folder-downloads', 'folder-music', 'folder-pictures', 'folder-videos',
               'debug', 'debug-continue', 'debug-stop', 'debug-stepover', 'debug-stepinto', 'debug-stepout']


def draw(name, classic):
    ic = Icon(classic)
    globals()['i_' + name.replace('-', '_')](ic)
    return ic.final()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', default=os.path.join(ROOT, 'sysroot', 'usr', 'share', 'icons'))
    ap.add_argument('--sheet')
    a = ap.parse_args()
    os.makedirs(os.path.join(a.out, 'modern'), exist_ok=True)
    made, kept, cells = 0, 0, []
    for name in BOTH + MODERN_ONLY:
        for classic in (True, False):
            if classic and name in MODERN_ONLY:
                continue
            path = os.path.join(a.out, name + '.png') if classic else os.path.join(a.out, 'modern', name + '.png')
            im = draw(name, classic)
            cells.append((name, classic, im))
            if os.path.exists(path):
                kept += 1                                  # আগের ছবি — হাত দেওয়া হয় না
                continue
            im.save(path)
            made += 1
    print('icons: %d new, %d already there (kept)' % (made, kept))
    if a.sheet:                                    # প্রতি নামে: বাঁয়ে Classic, ডানে Modern, নিচে নাম
        names = BOTH + MODERN_ONLY
        W = Image.new('RGBA', (8 * 160, (len(names) + 7) // 8 * 110), (40, 44, 52, 255))
        d = ImageDraw.Draw(W)
        f = ImageFont.truetype(FONT, 13)
        for name, classic, im in cells:
            k = names.index(name)
            x, y = (k % 8) * 160 + 10, (k // 8) * 110 + 6
            W.alpha_composite(im.resize((64, 64), Image.LANCZOS), (x + (0 if classic else 76), y))
            d.text((x + 70, y + 84), name, font=f, fill=(220, 224, 232), anchor='mm')
        W.save(a.sheet)


if __name__ == '__main__':
    main()
