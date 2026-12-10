import sys, collections
sys.path.insert(0, 'tools')
from replay import read_pgm

W, H, _, raw = read_pgm('evidence/s129/LVA.PGM')
ow, oh, _, ovl = read_pgm('evidence/s129/OVL.PGM')

c = collections.Counter(ovl)
print('overlay palette histogram:')
for v, n in c.most_common(8):
    print('   idx %3d  %6d  (%.2f%%)' % (v, n, 100.0 * n / len(ovl)))

# vertical gradient of the raw frame
g = [[0] * W for _ in range(H)]
for k in range(1, H - 1):
    a = raw[(k - 1) * W:k * W]
    cc = raw[(k + 1) * W:(k + 2) * W]
    gk = g[k]
    for x in range(W):
        d = cc[x] - a[x]
        gk[x] = d if d >= 0 else -d

for idx in [1, 3, 7]:
    mask = {}
    for r in range(oh):
        k = int(round(0.875 * r))
        if k >= H:
            continue
        orow = ovl[r * ow:(r + 1) * ow]
        for x in range(ow):
            if orow[x] == idx:
                mask[(k, x)] = 1
    n = len(mask)
    if n < 50:
        print('\nidx %d: %d marks - too few' % (idx, n))
        continue
    res = []
    for s in range(-8, 9):
        tot = 0
        cnt = 0
        for (k, x), _ in mask.items():
            kk = k + s
            if 0 <= kk < H:
                tot += g[kk][x]
                cnt += 1
        res.append((tot / cnt if cnt else 0, s))
    res.sort(reverse=True)
    print('\nidx %d: %d marks, best shifts (LVA rows; + = true edge below mark = mark HIGH)'
          % (idx, n))
    for v, s in res[:3]:
        print('   %+d  mean gradient %.1f   (= %+.1f BMP rows)' % (s, v, s / 0.875))
