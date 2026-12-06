#!/usr/bin/env python3
"""Python re-implementation of build_tools/xor_chk.c.

The build host used for this port has no x86 C compiler (no gcc / cc / clang /
mingw, and tcc only produces libtccx.o), so the original tool cannot be built.
This reproduces it exactly:

  checksum = XOR of every complete little-endian u32 in the file
  last_word = XOR of the final u32 with that checksum   -> written to the tail
  footer (last 8 bytes) must read 0xCCCCCCCCE12FFF13

After the fixup the XOR of the whole file is 0, which is what _start in
src/reboot.c verifies before it dares to run.
"""
import struct
import sys

FOOTER_MAGIC = 0xCCCCCCCCE12FFF13


def main(path):
    with open(path, 'r+b') as f:
        data = f.read()

        n = len(data) // 4
        if n < 3:
            print('file too small')
            return 1

        checksum = 0
        for i in range(n):
            checksum ^= struct.unpack_from('<I', data, i * 4)[0]

        footer = struct.unpack_from('<Q', data, len(data) - 8)[0]
        if footer != FOOTER_MAGIC:
            print('Footer magic error (expected 0x%X, got 0x%X)' % (FOOTER_MAGIC, footer))
            return 1

        last = struct.unpack_from('<I', data, (n - 1) * 4)[0]
        f.seek((n - 1) * 4)
        f.write(struct.pack('<I', last ^ checksum))

    return 0


if __name__ == '__main__':
    if len(sys.argv) != 2:
        print('Invalid parameter count (%d)' % len(sys.argv))
        sys.exit(1)
    sys.exit(main(sys.argv[1]))
