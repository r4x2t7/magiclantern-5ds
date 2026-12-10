import sys
sys.path.insert(0, 'tools')
from replay import read_pgm, mask_on_luma, gradient, best_shift

w, h, mx, luma = read_pgm('evidence/s128/LUMA.PGM')
ow, oh, _, ovl = read_pgm('evidence/s128/OVL.PGM')
m = mask_on_luma(ovl, ow, oh, w, h)
g = gradient(luma, w, h)

print('band   marks   best shift (luma rows, negative = marks high)')
rows = []
for y0 in range(0, h, 30):
    y1 = min(h, y0 + 30)
    band = [[m[y][x] if y0 <= y < y1 else 0 for x in range(w)] for y in range(h)]
    n = sum(map(sum, band))
    if n < 80:
        print('%3d-%3d %6d   (too few)' % (y0, y1, n))
        continue
    s, _ = best_shift(g, w, h, band, radius=6)
    rows.append(((y0 + y1) / 2.0, s))
    print('%3d-%3d %6d   %+d' % (y0, y1, n, s))

if len(rows) >= 3:
    n = len(rows)
    sx = sum(r[0] for r in rows)
    sy = sum(r[1] for r in rows)
    sxx = sum(r[0] * r[0] for r in rows)
    sxy = sum(r[0] * r[1] for r in rows)
    slope = (n * sxy - sx * sy) / (n * sxx - sx * sx)
    inter = (sy - slope * sx) / n
    print('fit: shift = %.5f * y + %.3f' % (slope, inter))
    print('     at y=0   %+.2f luma rows' % inter)
    print('     at y=%d %+.2f luma rows' % (h, slope * h + inter))
    # a scale error shows as slope; the corrected content height is
    #   content * (1 + slope)   because shift grows linearly with y
    print('     implied content height: %.0f -> %.0f of %d'
          % (420, 420 * (1 + slope), 480))
