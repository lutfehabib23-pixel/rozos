#!/usr/bin/env python3
# rozOS ধাপ ৩৬জ — fighter গেমের নমুনা চরিত্র (কোডে আঁকা, হাড়-জোড়ের কোণ থেকে)।
# ফল: sysroot/usr/share/games/fighter-<নাম>.sprite আর fighter-<নাম>-<অ্যাকশন>.png (rozsprite-এর একই ফরম্যাট)।
#   python3 toolchain/mk-fighter-sprite.py            (Pillow লাগে; ফল রিপোতে রাখা — বিল্ডে চালানো হয় না)
import math, os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(__file__), '..', 'sysroot', 'usr', 'share', 'games')
CELL = 128
AX, AY = 64, 124          # নোঙর: পা
SS = 4                    # বড় করে এঁকে ছোট করা (মসৃণ কিনারা)

# শরীরের মাপ (ঘরের পিক্সেলে)
HEAD_R = 9
NECK = 6
TORSO = 34
UPPER_ARM, LOWER_ARM = 18, 17
THIGH, SHIN = 22, 22
HIP_Y = AY - THIGH - SHIN          # দাঁড়ানো অবস্থায় কোমর

def P(x, y):
    return (x * SS, y * SS)

def limb(d, a, b, w, col, edge):
    d.line([P(*a), P(*b)], fill=edge, width=int((w + 2) * SS))
    for q in (a, b):
        r = (w + 2) * SS / 2
        d.ellipse([q[0] * SS - r, q[1] * SS - r, q[0] * SS + r, q[1] * SS + r], fill=edge)
    d.line([P(*a), P(*b)], fill=col, width=int(w * SS))
    for q in (a, b):
        r = w * SS / 2
        d.ellipse([q[0] * SS - r, q[1] * SS - r, q[0] * SS + r, q[1] * SS + r], fill=col)

def pt(o, ang, ln):
    # ang ডিগ্রি, ০ = নিচে সোজা, ধনাত্মক = সামনে (ডানে)
    a = math.radians(ang)
    return (o[0] + ln * math.sin(a), o[1] + ln * math.cos(a))

def pose(p, colors):
    """p: dict — hip_dx, hip_dy (কোমর সরানো), lean (শরীর হেলা), থাই/হাঁটু/হাত-কনুইয়ের কোণ (সামনে/পিছনে)"""
    img = Image.new('RGBA', (CELL * SS, CELL * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    skin, shirt, pants, belt, hair, edge = colors
    hip = (AX + p.get('hip_dx', 0), HIP_Y + p.get('hip_dy', 0))
    lean = p.get('lean', 0)
    neck = pt(hip, 180 - lean, TORSO)
    head = pt(neck, 180 - lean, NECK + HEAD_R)
    sh = pt(hip, 180 - lean, TORSO - 4)

    def leg(th, kn, col):
        k = pt(hip, th, THIGH)
        f = pt(k, th - kn, SHIN)
        limb(d, hip, k, 11, col, edge)
        limb(d, k, f, 10, col, edge)
        foot = (f[0] + 5, f[1])
        limb(d, f, foot, 6, belt, edge)

    def arm(ua, el, col):
        e = pt(sh, ua, UPPER_ARM)
        h = pt(e, ua + el, LOWER_ARM)
        limb(d, sh, e, 9, col, edge)
        limb(d, e, h, 8, skin, edge)
        r = 4.5 * SS
        d.ellipse([h[0] * SS - r - SS, h[1] * SS - r - SS, h[0] * SS + r + SS, h[1] * SS + r + SS], fill=edge)
        d.ellipse([h[0] * SS - r, h[1] * SS - r, h[0] * SS + r, h[1] * SS + r], fill=(220, 40, 40, 255))   # দস্তানা

    shade = tuple(max(0, c - 40) for c in pants[:3]) + (255,)
    shade2 = tuple(max(0, c - 40) for c in shirt[:3]) + (255,)
    leg(p.get('bt', -10), p.get('bk', 10), shade)          # পিছনের পা
    arm(p.get('bua', -20), p.get('bel', 60), shade2)        # পিছনের হাত
    limb(d, hip, neck, 19, shirt, edge)                     # শরীর
    limb(d, pt(hip, 0, 0), pt(hip, 180 - lean, 3), 19, belt, edge)
    leg(p.get('ft', 10), p.get('fk', 10), pants)            # সামনের পা
    r = HEAD_R * SS
    d.ellipse([head[0] * SS - r - 2 * SS, head[1] * SS - r - 2 * SS, head[0] * SS + r + 2 * SS, head[1] * SS + r + 2 * SS], fill=edge)
    d.ellipse([head[0] * SS - r, head[1] * SS - r, head[0] * SS + r, head[1] * SS + r], fill=skin)
    d.pieslice([head[0] * SS - r, head[1] * SS - r, head[0] * SS + r, head[1] * SS + r], 180, 360, fill=hair)
    d.rectangle([head[0] * SS - r, head[1] * SS - 2 * SS, head[0] * SS + r, head[1] * SS - 0.5 * SS], fill=(230, 40, 40, 255))  # মাথার ফিতা
    ex = head[0] + 4
    d.ellipse([ex * SS - 1.4 * SS, (head[1] + 1) * SS - 1.4 * SS, ex * SS + 1.4 * SS, (head[1] + 1) * SS + 1.4 * SS], fill=(20, 20, 30, 255))
    arm(p.get('fua', 20), p.get('fel', 70), shirt)          # সামনের হাত
    return img.resize((CELL, CELL), Image.LANCZOS)

def lerp(a, b, t):
    keys = set(a) | set(b)
    return {k: a.get(k, 0) + (b.get(k, 0) - a.get(k, 0)) * t for k in keys}

GUARD = dict(bt=-14, bk=18, ft=16, fk=20, hip_dy=3, lean=6, bua=-10, bel=110, fua=20, fel=120)

def idle():
    return [lerp(GUARD, dict(GUARD, hip_dy=5, fua=24, bua=-6), 0.5 - 0.5 * math.cos(i / 4 * 2 * math.pi)) for i in range(4)]

def walk():
    fr = []
    for i in range(8):
        s = math.sin(i / 8 * 2 * math.pi)
        c = math.cos(i / 8 * 2 * math.pi)
        fr.append(dict(GUARD, ft=6 + 26 * s, fk=12 + 14 * max(0, -c), bt=6 - 26 * s, bk=12 + 14 * max(0, c),
                       hip_dy=3 + 2 * abs(c), lean=8))
    return fr

def punch():
    a = GUARD
    b = dict(GUARD, fua=88, fel=4, lean=14, hip_dx=4, bua=-30)
    return [a, lerp(a, b, 0.5), b, b, lerp(a, b, 0.5), a]

def kick():
    a = GUARD
    b = dict(GUARD, ft=95, fk=4, bt=-12, bk=6, lean=-22, hip_dx=-4, fua=40, bua=-40, bel=90)
    return [a, lerp(a, b, 0.4), lerp(a, b, 0.8), b, lerp(a, b, 0.5), a]

def jump():
    fr = []
    hs = [0, -4, -8, -10, -10, -8, -4, 0]       # শরীর ঘরের ভেতরে; ওপরে ওঠা গেমের কোডে
    for i, h in enumerate(hs):
        tuck = 1 if 2 <= i <= 6 else 0
        fr.append(dict(GUARD, hip_dy=h + (6 if i in (0, 7) else 0), ft=16 + 40 * tuck, fk=20 + 70 * tuck,
                       bt=-14 + 30 * tuck, bk=18 + 70 * tuck, fua=40 * tuck + 20, bua=-10 - 30 * tuck))
    return fr

def crouch():
    a = GUARD
    b = dict(GUARD, hip_dy=20, ft=60, fk=110, bt=-20, bk=100, lean=18, fua=30, fel=110)
    return [lerp(a, b, 0.6), b]

def hurt():
    a = GUARD
    b = dict(GUARD, lean=-24, hip_dx=-6, fua=-30, fel=40, bua=-50, bel=40)
    return [lerp(a, b, 0.6), b, lerp(a, b, 0.5)]

ACTIONS = [  # নাম, ফ্রেম, fps, loop
    ('idle', idle(), 6, 'loop'),
    ('walk', walk(), 12, 'loop'),
    ('punch', punch(), 16, 'once'),
    ('kick', kick(), 14, 'once'),
    ('jump', jump(), 12, 'once'),
    ('crouch', crouch(), 14, 'once'),
    ('hurt', hurt(), 12, 'once'),
]

CHARS = {
    'hero':  ((236, 188, 150, 255), (40, 110, 220, 255), (30, 50, 110, 255), (250, 210, 60, 255), (40, 30, 30, 255), (15, 15, 25, 255)),
    'rival': ((200, 150, 115, 255), (210, 50, 50, 255), (60, 40, 40, 255), (40, 40, 40, 255), (230, 230, 230, 255), (15, 15, 25, 255)),
}

for name, colors in CHARS.items():
    lines = ['rozsprite 1',
             '# fighter-এর নমুনা চরিত্র (toolchain/mk-fighter-sprite.py) — rozsprite দিয়ে বানানো নিজের চরিত্রের মতোই',
             'cell %d %d' % (CELL, CELL), 'anchor %d %d' % (AX, AY), 'scale 1']
    for an, frames, fps, loop in ACTIONS:
        sheet = Image.new('RGBA', (CELL * len(frames), CELL), (0, 0, 0, 0))
        for i, p in enumerate(frames):
            sheet.paste(pose(p, colors), (i * CELL, 0))
        fn = 'fighter-%s-%s.png' % (name, an)
        sheet.save(os.path.join(OUT, fn))
        lines.append('action %s %s %d %d %s' % (an, fn, len(frames), fps, loop))
    lines += ['# hurt = যেখানে আঘাত লাগে (সব ফ্রেমে), hit = যেখানে আঘাত করে',
              'box * * hurt 50 36 30 88',
              'box crouch * hurt 48 64 34 60',
              'box punch 2 hit 82 52 26 14', 'box punch 3 hit 82 52 26 14',
              'box kick 3 hit 84 62 30 16',
              'event punch 2 hit', 'event kick 3 hit', 'event jump 7 land']
    open(os.path.join(OUT, 'fighter-%s.sprite' % name), 'w').write('\n'.join(lines) + '\n')
    print('fighter-%s.sprite' % name)
