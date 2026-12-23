# SPDX-License-Identifier: GPL-3.0-or-later
# LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
# third_party/lucide/*.svg (unchanged Lucide icons) -> src/ui/icons_data.inl: their lines as points, in 1/1000 of the
# 24 x 24 grid. Run from the project folder after adding an icon:  python tools/make_ui_icons.py
import glob, math, os, re

NUM = re.compile(r'[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?')


def arc(x0, y0, rx, ry, rot, large, sweep, x1, y1):  # SVG 1.1, F.6.5
    if (x0, y0) == (x1, y1): return []
    ph = math.radians(rot); c, s = math.cos(ph), math.sin(ph)
    dx, dy = (x0 - x1) / 2, (y0 - y1) / 2
    a, b = c * dx + s * dy, -s * dx + c * dy
    k = (a / rx) ** 2 + (b / ry) ** 2
    if k > 1: rx *= math.sqrt(k); ry *= math.sqrt(k)
    q = max(0.0, ((rx * ry) ** 2 - (rx * b) ** 2 - (ry * a) ** 2) / ((rx * b) ** 2 + (ry * a) ** 2))
    q = math.sqrt(q) * (-1 if large == sweep else 1)
    cx1, cy1 = q * rx * b / ry, -q * ry * a / rx
    cx, cy = c * cx1 - s * cy1 + (x0 + x1) / 2, s * cx1 + c * cy1 + (y0 + y1) / 2
    t0 = math.atan2((b - cy1) / ry, (a - cx1) / rx); t1 = math.atan2((-b - cy1) / ry, (-a - cx1) / rx)
    d = t1 - t0
    if sweep and d < 0: d += 2 * math.pi
    if not sweep and d > 0: d -= 2 * math.pi
    n = max(2, math.ceil(abs(d) * math.sqrt(max(rx, ry)) * 3))
    return [(cx + rx * math.cos(t0 + d * i / n) * c - ry * math.sin(t0 + d * i / n) * s,
             cy + rx * math.cos(t0 + d * i / n) * s + ry * math.sin(t0 + d * i / n) * c) for i in range(1, n + 1)]


def path(d):
    out, cur, x, y, i, cmd = [], [], 0.0, 0.0, 0, ''
    def flag():
        nonlocal i
        m = re.compile(r'[\s,]*([01])').match(d, i); i = m.end(); return int(m[1])
    def num():
        nonlocal i
        m = re.compile(r'[\s,]*(' + NUM.pattern + ')').match(d, i); i = m.end(); return float(m[1])
    while True:
        m = re.compile(r'[\s,]*([a-zA-Z])').match(d, i)
        if m: cmd = m[1]; i = m.end()
        elif not d[i:].strip(' ,\n\t'): break
        r = cmd.islower(); c = cmd.upper(); bx, by = (x, y) if r else (0, 0)
        if c == 'Z': cur.append(cur[0]); x, y = cur[0]; out.append(cur); cur = [(x, y)]; continue
        if c == 'M':
            if len(cur) > 1: out.append(cur)
            x, y = num() + bx, num() + by; cur = [(x, y)]; cmd = 'l' if r else 'L'
        elif c == 'L': x, y = num() + bx, num() + by; cur.append((x, y))
        elif c == 'H': x = num() + bx; cur.append((x, y))
        elif c == 'V': y = num() + by; cur.append((x, y))
        elif c == 'C':
            p = [num() for _ in range(6)]; p = [v + (bx if k % 2 == 0 else by) for k, v in enumerate(p)]
            for k in range(1, 9):
                t = k / 8; u = 1 - t
                cur.append((u**3 * x + 3 * u * u * t * p[0] + 3 * u * t * t * p[2] + t**3 * p[4], u**3 * y + 3 * u * u * t * p[1] + 3 * u * t * t * p[3] + t**3 * p[5]))
            x, y = p[4], p[5]
        elif c == 'A':
            rx, ry, rot = num(), num(), num(); la, sw = flag(), flag(); nx, ny = num() + bx, num() + by
            cur += arc(x, y, rx, ry, rot, la, sw, nx, ny); x, y = nx, ny
        else: raise SystemExit('command ' + cmd)
    if len(cur) > 1: out.append(cur)
    return out


def shapes(svg):
    out = []
    for tag, att in re.findall(r'<(path|circle|rect)\b([^>]*)/>', svg):
        a = dict(re.findall(r'([\w-]+)="([^"]*)"', att)); g = lambda k, d=0: float(a.get(k, d))
        if tag == 'path': out += path(a['d'])
        elif tag == 'circle':
            r = g('r'); n = 8 if r <= 1 else 48
            out.append([(g('cx') + r * math.cos(2 * math.pi * k / n), g('cy') + r * math.sin(2 * math.pi * k / n)) for k in range(n + 1)])
        else:
            x, y, w, h, r = g('x'), g('y'), g('width'), g('height'), g('rx')
            out += path(f'M{x+r} {y}H{x+w-r}A{r} {r} 0 0 1 {x+w} {y+r}V{y+h-r}A{r} {r} 0 0 1 {x+w-r} {y+h}H{x+r}A{r} {r} 0 0 1 {x} {y+h-r}V{y+r}A{r} {r} 0 0 1 {x+r} {y}Z')
    return out


files = sorted(glob.glob('third_party/lucide/*.svg'))
o = ['// Made by tools/make_ui_icons.py from third_party/lucide (Lucide, ISC licence). Do not edit.',
     '// Each line: number of points, then x, y in 1/1000 of the 24 x 24 grid; 0 ends the icon.', '']
names = []
for f in files:
    n = ''.join(p.capitalize() for p in os.path.basename(f)[:-4].split('-')); names.append(n)
    pts = []
    for s in shapes(open(f, encoding='utf-8').read()):
        pts += [len(s)] + [round(v * 1000) for p in s for v in p]
    o.append(f'static const short k{n}Pts[] = {{{",".join(map(str, pts + [0]))}}};')
o += ['', 'static const short* const kIconPts[] = {' + ', '.join(f'k{n}Pts' for n in names) + '};', '']
open('src/ui/icons_data.inl', 'w', encoding='utf-8', newline='\n').write('\n'.join(o))
open('src/ui/icons.h', 'w', encoding='utf-8', newline='\n').write('// Made by tools/make_ui_icons.py. Do not edit.\n#pragma once\nnamespace ui {\nenum class Icon { ' + ', '.join('k' + n for n in names) + ', kCount };\n}  // namespace ui\n')
print(len(files), 'icons')
