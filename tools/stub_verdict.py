#!/usr/bin/env python3
"""Step 83 - verdict on the LIVE-mapped ROM stub bytes from STUBS.TXT.

STUBS.TXT is written on-camera by src/property.c::intro_stub_scan(): the
first 16 bytes at each of the 74 stubs.S addresses, read from the camera's
own mapping.  The on-camera verdict is deliberately conservative (it only
recognises a couple of prologues), so most entries come back UNKNOWN_CHECK
even when the bytes are perfectly valid ARM/Thumb code.

This tool classifies them properly and, using ROM1.BIN (load base
0xFE000000), searches a +/-64 byte window for the nearest real prologue in
order to suggest corrected addresses.  It also cross-checks the live bytes
against the ROM file, which independently validates the load base.

Usage:
  python tools/stub_verdict.py --stubs <STUBS.TXT> --rom <ROM1.BIN> \
      --out <dir>
Outputs: STUB_VERDICT.md, STUB_FIXES.TXT
"""
import argparse
import collections
import os
import struct

VENEER = b"\x04\xf0\x1f\xe5"          # ARM: LDR PC, [PC,#-4] + target word


def push_w(d, i):
    return (i + 4 <= len(d) and d[i] == 0x2D and d[i + 1] == 0xE9
            and (d[i + 3] & 0xF0) == 0x40)   # PUSH.W {r4..rX, lr}


def push(d, i):
    return (i + 2 <= len(d) and d[i + 1] == 0xB5
            and (d[i] & 1) == 0 and d[i] != 0)  # PUSH {rX, lr}


def is_ascii(b):
    # Require nearly the whole 16-byte window to be printable text, plus a
    # healthy number of letters/spaces.  Thumb-2 code often happens to
    # contain 8-10 printable bytes by chance, so a loose threshold produces
    # dozens of false "ASCII_BAD" hits on perfectly valid prologues.
    printable = sum(1 for c in b if 32 <= c < 127)
    letters = sum(1 for c in b if 65 <= c <= 90 or 97 <= c <= 122 or c == 32)
    return printable >= 14 and letters >= 6


def nearest_prologue(rom, va, base, span=64):
    if rom is None:
        return None
    off = va - base
    if off < 0 or off >= len(rom):
        return None
    lo, hi = max(0, off - span), min(len(rom) - 4, off + span)
    cands = []
    for i in range(lo, hi):
        if i + 8 <= len(rom) and rom[i:i + 4] == VENEER:
            cands.append((abs(i - off), "ARM_VENEER", base + i))
        if push_w(rom, i):
            cands.append((abs(i - off), "THUMB_PUSH_W", base + i))
        elif push(rom, i) and (i & 1) == 0:
            cands.append((abs(i - off), "THUMB_PUSH", base + i))
    if not cands:
        return None
    cands.sort(key=lambda x: x[0])
    _d, kind, addr = cands[0]
    return (addr - va, kind, addr)


def classify(b, rom, va, base):
    if len(b) < 4:
        return ("SHORT", "fewer than 4 bytes", None)
    if all(c == 0 for c in b):
        return ("ZERO_BAD", "all zero -> not code", None)
    if is_ascii(b):
        return ("ASCII_BAD", "pure ASCII text -> would jump into data", None)

    # ARM32 interworking thunk, extremely common in Canon's import tables.
    if b[:4] == VENEER:
        tgt = struct.unpack_from("<I", b, 4)[0]
        return ("ARM_VENEER", "LDR PC,[PC,#-4] -> 0x%08X (valid thunk)" % tgt, None)

    if push_w(b, 0):
        return ("OK", "Thumb-2 PUSH.W at +0", None)
    if push(b, 0):
        return ("OK", "Thumb PUSH at +0", None)

    # Thumb literal-load veneer: xx 48 = LDR rX,[PC,#imm]
    if (b[0] & 0xF8) == 0x48:
        for i in range(0, 14):
            if push_w(b, i) or push(b, i):
                return ("LIKELY_OK", "LDR-literal veneer, prologue at +%d" % i, None)
        return ("VENEER?", "LDR-literal head, no prologue in 16 bytes", None)

    # BL / BLX at +0 -> middle of a function, not an entry
    if b[0] == 0xFF and (b[1] & 0xF0) in (0xF0, 0xE0):
        pass  # fall through to the window search

    # MOVS R0,#0 ; POP ... at +0 -> epilogue, address is too early
    epilogue = (b[:2] == b"\x00\x20" or b[:2] == b"\x70\xbd"
                or b[2:4] == b"\x70\xbd")

    fix = nearest_prologue(rom, va, base)
    if fix:
        off, kind, addr = fix
        tag = "MISALIGNED" if epilogue else "NEEDS_CHECK"
        note = "no prologue at +0; nearest %s at %+d -> 0x%08X" % (kind, off, addr)
        return (tag, note, addr if off != 0 else None)
    return ("UNKNOWN", "no prologue found in a +/-64 B ROM window", None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stubs", required=True)
    ap.add_argument("--rom", default=None)
    ap.add_argument("--base", default="0xFE000000")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    base = int(a.base, 0)
    os.makedirs(a.out, exist_ok=True)

    rom = None
    if a.rom and os.path.isfile(a.rom):
        rom = open(a.rom, "rb").read()

    rows = []
    for line in open(a.stubs, encoding="utf-8", errors="ignore"):
        if line.startswith("#") or not line.strip():
            continue
        p = line.split()
        if len(p) < 6:
            continue
        try:
            addr = int(p[0], 16)
            b = bytes.fromhex(p[4])
        except ValueError:
            continue
        name, kind, unverified, old = p[1], p[2], int(p[3]), p[5]
        verdict, note, fix = classify(b, rom, addr, base)
        match = ""
        if rom is not None:
            off = addr - base
            if 0 <= off <= len(rom) - 16:
                match = "MATCH" if rom[off:off + 16] == b else "DIFF"
        rows.append(dict(addr=addr, name=name, kind=kind, unverified=unverified,
                         old=old, verdict=verdict, note=note, fix=fix,
                         match=match, hexs=p[4]))

    counts = collections.Counter(r["verdict"] for r in rows)
    match_counts = collections.Counter(r["match"] for r in rows)
    unv_bad = [r for r in rows if r["unverified"] and r["verdict"] in
               ("ASCII_BAD", "ZERO_BAD", "MISALIGNED", "NEEDS_CHECK")]

    md = []
    md.append("# Step 83 - live ROM stub verdict (step 82 on-camera data)\n")
    md.append("Source: `STUBS.TXT` (74 stubs, first 16 bytes read from the "
              "camera's live mapping) cross-checked against `ROM1.BIN` at "
              "load base `0x%08X`.\n" % base)
    md.append("The on-camera `UNKNOWN_CHECK` verdict is deliberately "
              "conservative; most of those bytes are valid ARM32 import "
              "thunks or Thumb-2 prologues.  This report classifies them "
              "properly.\n")

    md.append("\n## Summary\n")
    md.append("| verdict | count | meaning |\n|---|---|---|\n")
    meaning = {
        "OK": "recognised function prologue at +0",
        "LIKELY_OK": "LDR-literal veneer with a prologue in the first 16 B",
        "ARM_VENEER": "ARM32 `LDR PC,[PC,#-4]` import thunk - valid code",
        "VENEER?": "literal-load head, no prologue visible",
        "MISALIGNED": "epilogue at +0 - stub address is too early, "
                      "corrected address suggested",
        "NEEDS_CHECK": "no prologue at +0 but one nearby - inspect",
        "ASCII_BAD": "**CONFIRMED BROKEN** - address lands in a string",
        "ZERO_BAD": "**CONFIRMED BROKEN** - unmapped / zero",
        "UNKNOWN": "no prologue in a +/-64 B window",
        "SHORT": "truncated record",
    }
    for k, n in counts.most_common():
        md.append("| `%s` | %d | %s |\n" % (k, n, meaning.get(k, "")))
    md.append("\n- Total stubs: **%d**\n" % len(rows))
    md.append("- Live bytes vs ROM file: **%d MATCH / %d DIFF** "
              "(a perfect MATCH rate independently confirms the corrected "
              "`0xFE000000` load base)\n"
              % (match_counts.get("MATCH", 0), match_counts.get("DIFF", 0)))
    md.append("- Stubs flagged UNVERIFIED in `stubs.S`: **%d**; of those, "
              "**%d** are confirmed bad or misaligned here.\n"
              % (sum(1 for r in rows if r["unverified"]), len(unv_bad)))

    md.append("\n## Confirmed bad stubs (would crash if called)\n")
    bad = [r for r in rows if r["verdict"] in ("ASCII_BAD", "ZERO_BAD")]
    if bad:
        md.append("| address | name | old verdict | bytes |\n|---|---|---|---|\n")
        for r in bad:
            md.append("| `0x%08X` | `%s` | %s | `%s` |\n"
                      % (r["addr"], r["name"], r["old"], r["hexs"][:32]))
        md.append("\nThese addresses point into **data**, not code.  ML must "
                  "never call them.  Either delete the stub (if unused) or "
                  "re-locate the real function with `tools/rom_xref.py`.\n")
    else:
        md.append("None.\n")

    md.append("\n## Suggested address corrections\n")
    fixes = [r for r in rows if r["fix"]]
    if fixes:
        md.append("| address | name | current verdict | nearest real entry | suggestion |\n"
                  "|---|---|---|---|---|\n")
        for r in fixes:
            md.append("| `0x%08X` | `%s` | %s | `%s` | `%s` |\n"
                      % (r["addr"], r["name"], r["verdict"],
                         ("0x%08X (%+d)" % (r["fix"], r["fix"] - r["addr"])),
                         r["note"]))
    else:
        md.append("None.\n")

    md.append("\n## Full table\n")
    md.append("| address | name | kind | UNV | on-cam | verdict | live/ROM | note |\n"
              "|---|---|---|---|---|---|---|---|\n")
    for r in rows:
        md.append("| `0x%08X` | `%s` | %s | %d | %s | **%s** | %s | %s |\n"
                  % (r["addr"], r["name"], r["kind"], r["unverified"],
                     r["old"], r["verdict"], r["match"] or "-",
                     r["note"].replace("|", "/")))

    out_md = os.path.join(a.out, "STUB_VERDICT.md")
    open(out_md, "w", encoding="utf-8").write("".join(md))

    fx = ["# Suggested stubs.S corrections (step 83, VERIFY BEFORE APPLYING)\n",
          "# Generated from STUBS.TXT + ROM1.BIN by tools/stub_verdict.py\n",
          "# These are candidates, not proven entries: confirm in a disassembler.\n\n"]
    for r in fixes:
        fx.append("# %-34s 0x%08X -> 0x%08X  (%+d)\n"
                  % (r["name"], r["addr"], r["fix"], r["fix"] - r["addr"]))
    for r in bad:
        fx.append("# BROKEN %-27s 0x%08X  lands in ASCII data - DELETE OR RELOCATE\n"
                  % (r["name"], r["addr"]))
    open(os.path.join(a.out, "STUB_FIXES.TXT"), "w",
         encoding="utf-8").write("".join(fx))

    print("stubs=%d  bad=%d  misaligned/needs_check=%d  fixes=%d  MATCH=%d DIFF=%d"
          % (len(rows), len(bad),
             counts.get("MISALIGNED", 0) + counts.get("NEEDS_CHECK", 0),
             len(fixes), match_counts.get("MATCH", 0), match_counts.get("DIFF", 0)))
    print("wrote", out_md)
    print("wrote", os.path.join(a.out, "STUB_FIXES.TXT"))


if __name__ == "__main__":
    main()
