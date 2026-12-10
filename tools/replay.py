#!/usr/bin/env python3
"""Offline replay of the 5DS overlay pipeline.

Reads the PGM files the firmware dumps on the card (ML/LUMA.PGM, ML/LUMA2.PGM,
ML/OVL.PGM and - from step 127 - ML/LVA..LVD.PGM) and answers the questions
that used to cost a build each:

  1. is the frame live?          LUMA vs LUMA2, byte-identical means frozen
  2. where are the highlights?   the luma distribution and the top-N mask
  3. where did the marks land?   the non-zero pixels of OVL.PGM
  4. do they agree?              the vertical offset between the two centroids
  5. what would a given threshold paint?  re-run the block test on the dump

Nothing here touches the camera.  Usage:

    python tools/replay.py evidence/s126
    python tools/replay.py evidence/s126 --thr 70 --png out.png
"""

import argparse
import os
import sys


# ---------------------------------------------------------------- PGM reading

def read_pgm(path):
    """Return (w, h, maxval, bytearray).  Handles comments and CRLF."""
    with open(path, "rb") as f:
        data = f.read()

    # header: P5 <ws> w <ws> h <ws> maxval <single ws> raster
    fields = []
    i = 0
    while len(fields) < 4:
        while i < len(data) and data[i:i + 1].isspace():
            i += 1
        if data[i:i + 1] == b'#':
            while i < len(data) and data[i:i + 1] not in (b'\n', b'\r'):
                i += 1
            continue
        j = i
        while j < len(data) and not data[j:j + 1].isspace():
            j += 1
        fields.append(data[i:j])
        i = j
    i += 1  # exactly one whitespace byte after maxval

    if fields[0] != b'P5':
        raise ValueError('%s: not a P5 PGM (magic %r)' % (path, fields[0]))
    w, h, mx = int(fields[1]), int(fields[2]), int(fields[3])
    raster = data[i:i + w * h]
    if len(raster) != w * h:
        raise ValueError('%s: truncated (%d of %d bytes)' % (path, len(raster), w * h))
    return w, h, mx, bytearray(raster)


def write_png(path, w, h, rgb):
    """Minimal PNG writer - no Pillow needed.  rgb is a bytearray of w*h*3."""
    import struct
    import zlib

    raw = bytearray()
    stride = w * 3
    for y in range(h):
        raw.append(0)
        raw += rgb[y * stride:(y + 1) * stride]

    def chunk(tag, payload):
        out = struct.pack('>I', len(payload)) + tag + payload
        return out + struct.pack('>I', zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b'\x89PNG\r\n\x1a\n'
    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(bytes(raw), 6))
    png += chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(png)


# ---------------------------------------------------------------- statistics

def stats(name, px):
    n = len(px)
    s = sorted(px)
    total = sum(px)
    mean = total / n
    print('%-10s n=%d  min=%3d  p50=%3d  p90=%3d  p99=%3d  max=%3d  mean=%.1f'
          % (name, n, s[0], s[n // 2], s[n * 9 // 10], s[n * 99 // 100], s[-1], mean))
    return s


def diff_count(a, b):
    return sum(1 for x, y in zip(a, b) if x != y)


def centroid(weights):
    """(row, col) weighted centroid of a 2-D weight list."""
    rows = len(weights)
    cols = len(weights[0])
    tr = tc = tw = 0.0
    for y in range(rows):
        row = weights[y]
        for x in range(cols):
            v = row[x]
            if v:
                tr += v * y
                tc += v * x
                tw += v
    if not tw:
        return None
    return tr / tw, tc / tw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir', help='directory holding LUMA.PGM etc.')
    ap.add_argument('--thr', type=int, default=70,
                    help='zebra threshold in per cent of 255 (default 70)')
    ap.add_argument('--png', default=None, help='write a composite PNG here')
    ap.add_argument('--block', type=int, default=2,
                    help='block size for the zebra test, in luma pixels')
    args = ap.parse_args()

    d = args.dir
    luma_p = os.path.join(d, 'LUMA.PGM')
    luma2_p = os.path.join(d, 'LUMA2.PGM')
    ovl_p = os.path.join(d, 'OVL.PGM')

    if not os.path.exists(luma_p):
        print('no %s' % luma_p)
        return 2

    w, h, mx, luma = read_pgm(luma_p)
    print('LUMA  %dx%d max=%d' % (w, h, mx))
    stats('luma', luma)

    if os.path.exists(luma2_p):
        w2, h2, _, luma2 = read_pgm(luma2_p)
        if (w2, h2) == (w, h):
            d2 = diff_count(luma, luma2)
            print('live      %d of %d samples changed between the two dumps (%.1f%%)'
                  % (d2, len(luma), 100.0 * d2 / len(luma)))
            if d2 == 0:
                print('          FROZEN - the two dumps are byte-identical')
        else:
            print('LUMA2     size mismatch %dx%d' % (w2, h2))

    # ---- the zebra test, re-run on the dump
    zlh = args.thr * 255 // 100
    b = args.block
    marks = [[0] * w for _ in range(h)]
    n_hi = 0
    for y in range(0, h - b + 1, b):
        for x in range(0, w - b + 1, b):
            acc = 0
            for yy in range(y, y + b):
                row = luma[yy * w:(yy + 1) * w]
                acc += sum(row[x:x + b])
            if acc // (b * b) > zlh:
                n_hi += 1
                for yy in range(y, y + b):
                    for xx in range(x, x + b):
                        marks[yy][xx] = 1
    print('zebra     thr %d%% = %d -> %d of %d blocks (%d luma pixels, %.1f%%)'
          % (args.thr, zlh, n_hi, (h // b) * (w // b), sum(map(sum, marks)),
             100.0 * sum(map(sum, marks)) / len(luma)))

    # ---- what the firmware actually painted
    ovl = None
    if os.path.exists(ovl_p):
        ow, oh, _, ovl = read_pgm(ovl_p)
        print('OVL   %dx%d' % (ow, oh))
        painted = sum(1 for v in ovl if v)
        print('painted   %d of %d overlay bytes non-zero (%.2f%%)'
              % (painted, len(ovl), 100.0 * painted / len(ovl)))

    # ---- alignment: centroid of the painted marks vs centroid of the highlights
    if ovl is not None and (ow, oh) == (w * 2, h * 2):
        # decimate the overlay mask onto the luma grid
        m = [[0] * w for _ in range(h)]
        for y in range(h):
            base = (y * 2) * ow
            for x in range(w):
                o = base + x * 2
                if ovl[o] or ovl[o + 1] or ovl[o + ow] or ovl[o + ow + 1]:
                    m[y][x] = 1
        cm = centroid(m)
        ch = centroid(marks)
        n_m = sum(map(sum, m))
        print('mark mask %d luma pixels' % n_m)
        if cm and ch:
            print('centroid  marks  row %.1f col %.1f' % cm)
            print('centroid  bright row %.1f col %.1f' % ch)
            print('OFFSET    marks sit %.1f rows %s the highlights'
                  % (abs(cm[0] - ch[0]), 'below' if cm[0] > ch[0] else 'above'))
        # how much of the painted mask coincides with the recomputed mask
        if n_m:
            hit = 0
            for y in range(h):
                for x in range(w):
                    if m[y][x] and marks[y][x]:
                        hit += 1
            print('overlap   %.1f%% of painted pixels are on a recomputed highlight'
                  % (100.0 * hit / n_m))

    # ---- composite
    if args.png:
        out = bytearray(w * h * 3)
        for i in range(w * h):
            v = luma[i]
            out[i * 3] = v
            out[i * 3 + 1] = v
            out[i * 3 + 2] = v
        if ovl is not None and (ow, oh) == (w * 2, h * 2):
            for y in range(h):
                for x in range(w):
                    o = (y * 2) * ow + x * 2
                    if ovl[o] or ovl[o + 1] or ovl[o + ow] or ovl[o + ow + 1]:
                        i = y * w + x
                        out[i * 3] = 255
                        out[i * 3 + 1] = 40
                        out[i * 3 + 2] = 40
        write_png(args.png, w, h, out)
        print('wrote %s' % args.png)

    return 0


if __name__ == '__main__':
    sys.exit(main())
