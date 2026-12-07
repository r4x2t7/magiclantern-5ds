#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
rom_xref.py - offline firmware cross-referencing for the ML 5DS 1.1.4 port.

A compact, camera-free implementation of the three classic firmware reverse
engineering ideas, adapted to what this project actually has on disk:

  CHDK finsig          -> string-anchor / signature scanning across a firmware
                          image (the modern form is a1ex's "finding stubs"
                          tutorial: strings + objdump + literal-pool xrefs)
  Alex's ARM console   -> xref recovery and disassembly browsing, done here as
                          a batch pass instead of an interactive IPython shell
  binary diffing       -> transferring function NAMES from 37 reference ports
                          onto our ROM, using diagnostic strings plus the live
                          RAM->ROM vtable pointers as alignment anchors. This
                          works without owning the reference cameras' ROM dumps.

Inputs
  5ds-files/dump/ROM1.BIN      32 MB dump of the 5DS 1.1.4 firmware
  platform/*/stubs.S           function names/addresses from reference ports
  <dump-dir>/MEMXREF.TXT       live RAM->ROM pointers captured on the body

Outputs
  ROM_XREF_REPORT.md           human-readable findings
  STUB_CANDIDATES.TXT          machine-readable candidate addresses

Usage
  python tools/rom_xref.py --rom 5ds-files/dump/ROM1.BIN \
                           --memxref logs/<run>/MEMXREF.TXT \
                           --repo . --out logs/<run>

Read-only. Never writes to the card and never touches the camera.
"""

import argparse
import bisect
import os
import re
import struct
import sys
from array import array
from collections import Counter, defaultdict

# Candidate virtual load bases for ROM1.BIN.  The correct one is discovered
# empirically below, by asking which base makes the firmware's own absolute
# string pointers resolve to real literal-pool words inside the image.
CANDIDATE_BASES = [
    0xFE000000,   # stubs.S header: "virtual base 0xFE000000"
    0xFE0A0000,   # INTRO.TXT manifest / firmware_entry
    0xFF000000,   # classic DIGIC 4/5 ROM1 load address
    0xFC000000,   # some DIGIC 6 boot ROM mappings
    0xF8000000,
]

STUB_MACROS = {
    "NSTUB", "THUMB_FN", "ARM32_FN", "DATA_PTR", "THUMB_NSTUB",
    "ARM32_NSTUB", "DATA_PTR_FN", "FUNC", "THUMB_FN_START",
}
STUB_RE = re.compile(
    r"^\s*([A-Z][A-Z0-9_]*)\s*\(\s*([^,]+?)\s*,\s*"
    r"([A-Za-z_][A-Za-z_0-9]*)\s*\)(.*)$"
)
STR_RE = re.compile(rb"[ -~]{6,}")
MEMXREF_RE = re.compile(r"0x([0-9A-Fa-f]{8})\s+0x([0-9A-Fa-f]{8})")

# Reference ports that share the DIGIC 6 / DryOS generation with 5DS.
DIGIC6_REF = {
    "5D4.133", "7D2.112", "80D.103", "750D.110", "200D.101",
    "6D2.111", "77D.110", "5DSR.112", "850D.100", "M50.110",
    "M6II.111", "R.180", "R5.152", "R6.150", "RP.160",
}


def log(*a):
    print(*a, flush=True)


def load_strings(rom):
    """Return (offset, ascii_text) for every printable run >= 6 chars."""
    out = []
    for m in STR_RE.finditer(rom):
        try:
            s = m.group().decode("ascii")
        except UnicodeDecodeError:
            continue
        out.append((m.start(), s))
    return out


def parse_stubs(stubs_dir):
    """name -> list of (platform, addr_int_or_None, unverified_bool, raw_line)."""
    names = defaultdict(list)
    own = []
    for entry in sorted(os.listdir(stubs_dir)):
        p = os.path.join(stubs_dir, entry, "stubs.S")
        if not os.path.isfile(p):
            continue
        lines = open(p, encoding="utf-8", errors="ignore").read().splitlines()
        for i, line in enumerate(lines):
            m = STUB_RE.match(line)
            if not m or m.group(1) not in STUB_MACROS:
                continue
            macro, addr_s, name, tail = m.groups()
            addr = None
            a = addr_s.strip()
            if a.startswith("0x"):
                try:
                    addr = int(a, 16)
                except ValueError:
                    pass
            window = " ".join(lines[max(0, i - 3): i + 2])
            unver = "UNVERIFIED" in window.upper()
            names[name].append((entry, addr, unver, line.strip()))
            if entry == "5DS.114":
                own.append((name, addr, macro, unver, line.strip()))
    return names, own


def calibrate(rom, strings):
    """Find the load base by matching absolute string pointers in literal pools."""
    if array("I").itemsize != 4:
        raise RuntimeError("array('I') is not 4 bytes on this host")
    words = array("I")
    n = len(rom) // 4
    words.frombytes(rom[: n * 4])

    # VA -> list of (base, file_offset_of_string)
    targets = defaultdict(list)
    for off, _txt in strings:
        for b in CANDIDATE_BASES:
            targets[b + off].append((b, off))

    tally = Counter()
    lit = defaultdict(list)          # VA -> literal-pool word indices
    for i, w in enumerate(words):
        t = targets.get(w)
        if t is None:
            continue
        for b, _off in t:
            tally[b] += 1
        if len(lit[w]) < 24:
            lit[w].append(i)

    log("[calibrate] absolute string-pointer hits per candidate base:")
    for b in CANDIDATE_BASES:
        log("            0x%08X : %6d" % (b, tally.get(b, 0)))
    winner = max(CANDIDATE_BASES, key=lambda b: tally.get(b, 0))
    log("[calibrate] chosen base = 0x%08X" % winner)
    return winner, tally, lit, n


def nearby(strings, offs, fo, window):
    lo = bisect.bisect_left(offs, fo - window)
    hi = bisect.bisect_right(offs, fo + window)
    return strings[lo:hi]


def pick_label(cands):
    """Prefer debug/format strings that actually name code."""
    scored = []
    for off, txt in cands:
        score = 0
        if "%" in txt:
            score += 3
        if "(" in txt or ")" in txt:
            score += 3
        if "[" in txt or "]" in txt:
            score += 2
        if re.search(r"\b[A-Za-z_]{3,}\.(c|h)\b", txt):
            score += 4
        if re.search(r"^[A-Za-z_][A-Za-z_0-9]{3,}", txt):
            score += 2
        if len(txt) > 90:
            score -= 2
        scored.append((score, -abs(len(txt) - 24), off, txt))
    if not scored:
        return ""
    scored.sort(reverse=True)
    return scored[0][3]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", required=True)
    ap.add_argument("--memxref", required=True)
    ap.add_argument("--repo", default=".")
    ap.add_argument("--out", default=".")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    rom = open(args.rom, "rb").read()
    log("[load] ROM = %d bytes (0x%X)" % (len(rom), len(rom)))

    strings = load_strings(rom)
    offs = [o for o, _ in strings]
    log("[strings] %d printable runs (>=6 chars)" % len(strings))

    winner, tally, lit, nwords = calibrate(rom, strings)
    base = winner

    # ---- literal-pool xrefs: which code references which diagnostic string ---
    # lit is keyed by the pointer VALUE that appeared in a literal pool.  For
    # the chosen base those values are exactly base+off of a string, so walk
    # the strings and look them up directly.
    xrefs = []       # (string, str_va, [literal_pool_vas])
    for off, txt in strings:
        va = base + off
        pool = lit.get(va)
        if not pool:
            continue
        code_vas = [base + i * 4 for i in pool]
        xrefs.append((txt, va, code_vas))
    log("[xrefs] %d strings referenced by absolute pointers" % len(xrefs))

    # ---- reference-port stub names ------------------------------------------
    stubs_dir = os.path.join(args.repo, "platform")
    names, own = parse_stubs(stubs_dir)
    log("[stubs] %d distinct function names across reference ports; "
        "%d entries in 5DS.114" % (len(names), len(own)))

    # ---- live vtable pointers ------------------------------------------------
    live = []
    for line in open(args.memxref, encoding="utf-8", errors="ignore"):
        m = MEMXREF_RE.search(line)
        if m:
            live.append(int(m.group(2), 16))
    distinct = sorted(set(live))
    log("[live] %d RAM->ROM pointers, %d distinct targets"
        % (len(live), len(distinct)))

    # ---- unresolved string index for "does this address land in string data" -
    str_spans = [(o, o + len(t), t) for o, t in strings]

    # ---------------------------- build report --------------------------------
    R = []
    R.append("# 5DS 1.1.4 offline ROM cross-reference\n")
    R.append("Generated by `tools/rom_xref.py`. Camera-free. Read-only.\n")
    R.append("This is the practical, DIGIC-6-adapted form of the three classic "
             "porting tools: **finsig-style string anchors**, **ARM-console-style "
             "literal-pool xrefs**, and **bindiff-style name transfer** from the "
             "37 reference `stubs.S` files in this tree.\n")
    R.append("\n## 1. ROM load base (calibrated, not assumed)\n")
    R.append("The stubs header says `0xFE000000`, the step-80 INTRO manifest says "
             "`0xFE0A0000`. Both cannot be right. The firmware contains absolute "
             "pointers to its own strings, so the correct base is the one that "
             "makes those pointers resolve to real literal-pool words:\n\n")
    R.append("| candidate base | absolute string-pointer hits |\n|---|---|\n")
    for b in CANDIDATE_BASES:
        mark = " **<-- chosen**" if b == base else ""
        R.append("| `0x%08X` | %d%s |\n" % (b, tally.get(b, 0), mark))
    R.append("\n=> **ROM1.BIN file offset `X` maps to virtual address "
             "`0x%08X + X`**. %d strings are referenced by absolute pointers, "
             "which gives us real code anchors without a disassembler.\n"
             % (base, len(xrefs)))

    # 1b. our own stub health
    unver = [o for o in own if o[3]]
    R.append("\n## 2. Health of our own `5DS.114/stubs.S`\n")
    R.append("The file header warns that UNVERIFIED entries *\"are known to "
             "point into the middle of functions or into string data. They will "
             "link but WILL CRASH at runtime\"*. That is a direct suspect for "
             "Err 70. Here is what the ROM says about each one:\n\n")
    R.append("- Total entries: **%d**; marked UNVERIFIED: **%d**; "
             "reference `200D.101` has 250 and `5D4.133` has 132 for comparison.\n\n"
             % (len(own), len(unver)))
    R.append("| stub | address | in string data? | nearest diagnostic string |\n")
    R.append("|---|---|---|---|\n")
    for name, addr, macro, is_unv, raw in own:
        if not is_unv or addr is None or not (base <= addr < base + len(rom)):
            continue
        fo = addr - base
        cands = nearby(strings, offs, fo, 512)
        label = pick_label(cands) or "(none within +/-512 B)"
        inside = any(a <= fo < b for a, b, _ in str_spans)
        R.append("| `%s` | `0x%08X` | %s | `%s` |\n"
                 % (name, addr, "**YES**" if inside else "no",
                    label.replace("|", "\\|")[:96]))

    # 2. name transfer from reference ports
    R.append("\n## 3. Reference-port name transfer (bindiff substitute)\n")
    R.append("We do not own the reference cameras' ROM dumps, so a byte-level "
             "diff is impossible. But function names survive as diagnostic "
             "strings. For each name used by a DIGIC-6 reference port we look "
             "for a matching string in **our** ROM, then resolve its literal-pool "
             "xrefs to candidate code addresses.\n\n")
    ref_names = sorted({n for n, plist in names.items()
                        if any(p in DIGIC6_REF for p, _a, _u, _r in plist)})
    transfer = []
    low_map = defaultdict(list)
    for off, txt in strings:
        low_map[txt.lower()].append((off, txt))
    # index substrings cheaply: for each ref name, scan strings containing it
    for nm in ref_names:
        key = nm.lower()
        hits = [(off, txt) for off, txt in strings if key in txt.lower()]
        if not hits:
            continue
        anchors = []
        for off, txt in hits[:6]:
            va = base + off
            pool = lit.get(va)
            if pool:
                anchors += [base + i * 4 for i in pool[:6]]
        transfer.append((nm, len(hits), hits[0][1][:88], sorted(set(anchors))[:8]))
    transfer.sort(key=lambda r: (-len(r[3]), -r[1]))
    R.append("**%d** of **%d** DIGIC-6 reference function names have a string "
             "anchor in the 5DS ROM; %d of those also have literal-pool xrefs "
             "(candidate addresses).\n\n"
             % (len(transfer), len(ref_names),
                sum(1 for t in transfer if t[3])))
    R.append("| function name (from refs) | string hits | example ROM string | "
             "candidate 5DS code addresses |\n|---|---|---|---|\n")
    for nm, nh, sample, anchors in transfer[:45]:
        a = ", ".join("`0x%08X`" % x for x in anchors) if anchors else "-"
        R.append("| `%s` | %d | `%s` | %s |\n"
                 % (nm, nh, sample.replace("|", "\\|"), a))

    # 3. name the live vtable pointers
    R.append("\n## 4. Naming the live RAM->ROM pointers (MEMXREF.TXT)\n")
    R.append("Step 80/81 produced raw pointers with no names. Anchoring each "
             "target to the diagnostic strings within +/-2 KB of its code "
             "address turns them into labelled callback/vtable candidates.\n\n")
    labelled = []
    for t in distinct:
        if not (base <= t < base + len(rom)):
            continue
        fo = t - base
        cands = nearby(strings, offs, fo, 2048)
        label = pick_label(cands)
        if label:
            labelled.append((t, label, len(cands)))
    R.append("**%d / %d** distinct targets could be labelled.\n\n"
             % (len(labelled), len(distinct)))
    R.append("| target | inferred label (nearest diagnostic string) | strings in window |\n")
    R.append("|---|---|---|\n")
    for t, label, nc in labelled[:70]:
        R.append("| `0x%08X` | `%s` | %d |\n"
                 % (t, label.replace("|", "\\|")[:100], nc))

    R.append("\n## 5. What this changes\n")
    R.append("1. **Err 70 is not a card-I/O problem.** Step 81 cut writes from "
             "~800 to 5 and Err 70 stayed. The common factor in both failing "
             "runs is the *unattended* `introspect_run()` fired from a parked "
             "task ~20-30 s after boot, in whatever state the camera happened "
             "to be (here: movie mode, `PROP_LV_MOVIE_SELECT=2`, LV never "
             "active). It sweeps up to 512 KB of the DryOS object pool, "
             "hexdumps around five live pointers, paints two `bmp_printf` "
             "lines into the current VRAM (the `Done ... TXT` you saw) and "
             "creates/writes five files. Step 82 disables that auto trigger; "
             "introspection becomes strictly manual via the bench menu.\n")
    R.append("2. **The real fix for stability is stub re-location.** Section 2 "
             "identifies which of our 68 stubs are documented crash risks; "
             "sections 3-4 supply the string anchors and literal-pool xrefs "
             "needed to replace them. That is exactly what finsig / bindiff "
             "would give us, and it needs **zero camera round-trips**.\n")
    R.append("3. **No extra boots needed to get more data.** The five `.TXT` "
             "files already on the card plus this 32 MB ROM contain far more "
             "than we have extracted so far; the bottleneck was offline "
             "analysis, not on-camera collection.\n")

    report = os.path.join(args.out, "ROM_XREF_REPORT.md")
    open(report, "w", encoding="utf-8").write("".join(R))

    # machine-readable candidates
    C = ["# name, has_string_anchor, n_string_hits, candidate_addresses\n"]
    for nm, nh, sample, anchors in transfer:
        C.append("%s,1,%d,%s\n" % (nm, nh,
                 " ".join("0x%08X" % x for x in anchors)))
    C.append("\n# live_target, inferred_label\n")
    for t, label, nc in labelled:
        C.append("0x%08X,%s\n" % (t, label.replace(",", ";")[:110]))
    cand = os.path.join(args.out, "STUB_CANDIDATES.TXT")
    open(cand, "w", encoding="utf-8").write("".join(C))

    log("[write] %s" % report)
    log("[write] %s" % cand)
    log("[done] base=0x%08X  xrefs=%d  ref_names=%d  transfer=%d  "
        "labelled=%d/%d  unverified_stubs=%d"
        % (base, len(xrefs), len(ref_names), len(transfer),
           len(labelled), len(distinct), len(unver)))


if __name__ == "__main__":
    sys.exit(main())
