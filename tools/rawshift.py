import sys
sys.path.insert(0, 'tools')
from replay import read_pgm

# LVA.PGM is the RAW frame: row k is LV row 2k, 736 px wide (pitch 1472).
# OVL.PGM is 360x240: row r is BMP row 2r, and BMP row y samples LV row 0.875y.
# so OVL row r  ->  LV row 1.75r  ->  LVA row 0.875r
W, H, _, raw = read_pgm('evidence/s128/LVA.PGM')
ow, oh, _, ovl = read_pgm('evidence/s128/OVL.PGM')
print('LVA %dx%d   OVL %dx%d' % (W, H, ow, oh))

# where does the picture end, measured directly on the raw frame?
print('\nLVA row profile (mean / fraction outside 160..180):')
prev = None
for k in range(0, H, 10):
    row = raw[k * W:(k + 1) * W]
    m = sum(row) / W
    far = sum(1 for v in row if v < 150 or v > 200) / W
    print('  row %3d (LV %3d)  mean %5.1f  far %4.1f%%' % (k, 2 * k, m, 100 * far))

# vertical gradient of the raw frame
g = [[0] * W for _ in range(H)]
for k in range(1, H - 1):
    a = raw[(k - 1) * W:k * W]
    c = raw[(k + 1) * W:(k + 2) * W]
    gk = g[k]
    for x in range(W):
        d = c[x] - a[x]
        gk[x] = d if d >= 0 else -d

# mask in LVA coordinates
mask = {}
for r in range(oh):
    k = int(round(0.875 * r))
    if k >= H:
        continue
    orow = ovl[r * ow:(r + 1) * ow]
    for c in range(ow):
        if orow[c]:
            mask[(k, c)] = 1

n = len(mask)
print('\nmarks in LVA space: %d' % n)

best = []
for s in range(-6, 7):
    tot = 0
    cnt = 0
    for (k, c), _ in mask.items():
        kk = k + s
        if 0 <= kk < H:
            tot += g[kk][c]
            cnt += 1
    best.append((tot / cnt if cnt else 0, s))
best.sort(reverse=True)
print('best shifts (LVA rows, + = true edge is BELOW the mark = mark is HIGH):')
for v, s in best[:4]:
    print('   %+d  mean gradient %.1f   (= %+.1f BMP rows)'
          % (s, v, s / 0.875))
