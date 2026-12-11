import sys
sys.path.insert(0, 'tools')
from replay import read_pgm

W, H, _, raw = read_pgm('evidence/s130/LVA.PGM')
ow, oh, _, ovl = read_pgm('evidence/s130/OVL.PGM')

g = [[0] * W for _ in range(H)]
for k in range(1, H - 1):
    a = raw[(k - 1) * W:k * W]
    cc = raw[(k + 1) * W:(k + 2) * W]
    gk = g[k]
    for x in range(W):
        d = cc[x] - a[x]
        gk[x] = d if d >= 0 else -d


def shift_for(idx, k0, k1, rmin=1):
    mask = []
    for r in range(oh):
        k = int(round(0.875 * r))
        if k < k0 or k >= k1 or k >= H:
            continue
        orow = ovl[r * ow:(r + 1) * ow]
        for x in range(ow):
            if orow[x] == idx:
                mask.append((k, x))
    if len(mask) < rmin:
        return None, len(mask)
    best, bs = -1, 0
    for s in range(-8, 9):
        tot = 0
        cnt = 0
        for (k, x) in mask:
            kk = k + s
            if 0 <= kk < H:
                tot += g[kk][x]
                cnt += 1
        v = tot / cnt if cnt else 0
        if v > best:
            best, bs = v, s
    return bs, len(mask)


for idx, name in [(1, 'peaking'), (3, 'zebra')]:
    print('\n%s (idx %d), bands of 30 LVA rows' % (name, idx))
    pts = []
    for k0 in range(0, H, 30):
        s, n = shift_for(idx, k0, k0 + 30, rmin=40)
        if s is None:
            print('  LVA %3d-%3d  n=%3d  (too few)' % (k0, k0 + 30, n))
            continue
        pts.append(((k0 + 15), s))
        print('  LVA %3d-%3d  n=%4d  shift %+d  (%+.1f BMP rows)'
              % (k0, k0 + 30, n, s, s / 0.875))
    if len(pts) >= 3:
        n = len(pts)
        sx = sum(p[0] for p in pts)
        sy = sum(p[1] for p in pts)
        sxx = sum(p[0] * p[0] for p in pts)
        sxy = sum(p[0] * p[1] for p in pts)
        slope = (n * sxy - sx * sy) / (n * sxx - sx * sx)
        inter = (sy - slope * sx) / n
        print('  fit: shift(LVA rows) = %.5f * row + %.2f' % (slope, inter))
        print('       constant part %+.1f BMP rows, slope %+.4f'
              % (inter / 0.875, slope))
