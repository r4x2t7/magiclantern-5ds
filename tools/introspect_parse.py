#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
step80 - offline parser for the 5DS runtime introspection payload.

The camera dumps five files to B:/ (see src/property.c::introspect_run):

    INTRO.TXT    manifest / memory map / card detection
    PROPS.TXT    prop notification event stream
    HOOKS.TXT    hook counters, sampled task table, 52 overlay gates
    MEMXREF.TXT  RAM->ROM pointer candidates from the DryOS object pool
    MEMIDX.TXT   64-byte hexdumps around live LV frame / vram pointers

This tool turns them into INTRO_SUMMARY.md plus MEMXREF_RESOLVED.TXT by
cross-referencing three static sources already in the repo:

    src/property.h                 -> PROP_* names
    platform/5DS.114/stubs.S         -> known Canon function names/addresses
    5ds-files/dump/ROM1.BIN (32 MB)  -> bytes at each candidate ROM target

Usage:
    python tools/introspect_parse.py <dir-with-dumped-txt> [--repo .] [--rom ROM1.BIN]

It is deliberately tolerant: any subset of the five files may be missing, and
a missing ROM/stubs file degrades the cross-reference rather than failing.
"""

import argparse
import collections
import os
import re
import sys

# Step 82: calibrated from the firmware's own absolute string pointers.
# tools/rom_xref.py counted literal-pool hits for each candidate base:
#   0xFE000000 -> 4329 hits   <-- correct
#   0xFE0A0000 ->  377 hits   (was used through step 81 - WRONG, off by 0xA0000)
#   0xFF000000 ->  139, 0xFC000000 -> 171, 0xF8000000 -> 493
# ROM1.BIN file offset X maps to VA 0xFE000000 + X.  The old value was the
# firmware ENTRY point, not the load base; it silently shifted every ROM
# byte lookup, which is why step 80/81 reported "0 known stub matches".
ROM_BASE = 0xFE000000
ROM_SIZE = 32 * 1024 * 1024
ROM_LO = 0xFE000000
ROM_HI = 0xFF000000

HEX = r"[0-9A-Fa-f]+"


def read_text(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


# --------------------------------------------------------------------------
# static reference tables
# --------------------------------------------------------------------------

def load_prop_names(repo):
    """{prop_value: PROP_NAME} from src/property.h and platform prop headers."""
    names = {}
    candidates = [
        os.path.join(repo, "src", "property.h"),
        os.path.join(repo, "src", "property_whitelist.h"),
        os.path.join(repo, "platform", "5DS.114", "internals.h"),
    ]
    pat = re.compile(r"^\s*#define\s+(PROP_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|\d+)", re.M)
    for p in candidates:
        txt = read_text(p)
        for name, val in pat.findall(txt):
            try:
                v = int(val, 0) if val.lower().startswith("0x") else int(val, 10)
                names.setdefault(v & 0xFFFFFFFF, name)
            except ValueError:
                pass
    return names


def load_stubs(repo):
    """{addr: name} from stubs.S.

    Only the two 5DS-family platforms are used.  Walking every platform would
    produce thousands of false hits, because a DIGIC 4 address can coincidentally
    equal a DIGIC 6 one; those names mean nothing on this body.
    """
    stubs = {}
    pat = re.compile(
        r"(?:NSTUB|THUMB_FN|ARM32_FN|THUMB_FN_START|ARM32_FN_START)\s*\(\s*"
        r"(0x[0-9A-Fa-f]+)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)",
        re.M,
    )
    for model in ("5DS.114", "5DSR.112"):
        p = os.path.join(repo, "platform", model, "stubs.S")
        for a, n in pat.findall(read_text(p)):
            stubs.setdefault(int(a, 16), n)
    return stubs


class Rom:
    def __init__(self, path):
        self.path = path
        self.f = None
        try:
            self.f = open(path, "rb")
            self.f.seek(0, os.SEEK_END)
            self.size = self.f.tell()
        except OSError:
            self.size = 0

    def at(self, va, n=32):
        if not self.f:
            return b""
        off = va - ROM_BASE
        if off < 0 or off >= self.size:
            return b""
        try:
            self.f.seek(off)
            return self.f.read(n)
        except OSError:
            return b""


def ascii_of(b):
    return "".join(chr(c) if 32 <= c < 127 else "." for c in b)


def hex_of(b):
    return " ".join("%02X" % c for c in b)


# --------------------------------------------------------------------------
# parsers
# --------------------------------------------------------------------------

def parse_manifest(txt):
    out = {}
    for line in txt.splitlines():
        if line.lstrip().startswith("#"):
            continue
        for k, v in re.findall(r"([A-Za-z0-9_:/]+)=(\S+)", line):
            out.setdefault(k, v)
    return out


def parse_props(txt, prop_names):
    rows = []
    for line in txt.splitlines():
        # Step 80 firmware used %08u for the seq column; Canon's vsnprintf has
        # no %u and printed a literal "u".  Keep those rows (the prop_id and
        # value are still perfectly valid) so a step-80 dump is not discarded.
        m = re.match(r"^\s*(\d+|u)\s+([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})\s+(\S*)", line)
        if m:
            rows.append({
                "seq": int(m.group(1)) if m.group(1).isdigit() else -1,
                "prop": int(m.group(2), 16),
                "value": int(m.group(3), 16),
                "ascii": m.group(4),
            })
    by_prop = collections.OrderedDict()
    for r in rows:
        by_prop.setdefault(r["prop"], []).append(r)
    return rows, by_prop


def parse_hooks(txt):
    hooks, tasks, gates = [], [], []
    section = None
    for line in txt.splitlines():
        s = line.strip()
        if s.startswith("[hook counters]"):
            section = "hooks"; continue
        if s.startswith("[task table]"):
            section = "tasks"; continue
        if s.startswith("[overlay gates]"):
            section = "gates"; continue
        if not s or s.startswith("#") or s.startswith("count="):
            continue
        if section == "hooks":
            # Step 80 printed "u" for the %u counters (Canon vsnprintf has no
            # %u); map that to -1 = "unknown, %u bug" instead of dropping it.
            m = re.match(r"^(\d+)\s+(\S+)\s+(\d+|u)", s)
            if m: hooks.append((int(m.group(1)), m.group(2),
                                int(m.group(3)) if m.group(3).isdigit() else -1))
        elif section == "tasks":
            m = re.match(r"^(\d+)\s+name=(\S+)\s+entry=(0x[0-9A-Fa-f]+)", s)
            if m: tasks.append((int(m.group(1)), m.group(2), int(m.group(3), 16)))
        elif section == "gates":
            m = re.match(r"^(\S+)\s+=\s+(0x[0-9A-Fa-f]+|\d+)", s)
            if m: gates.append((m.group(1), int(m.group(2), 0)))
    return hooks, tasks, gates


def parse_memxref(txt):
    rows = []
    for line in txt.splitlines():
        m = re.match(r"^\s*(0x[0-9A-Fa-f]{8})\s+(0x[0-9A-Fa-f]{8})", line)
        if m:
            rows.append((int(m.group(1), 16), int(m.group(2), 16)))
    return rows


def parse_memidx(txt, rom, stubs):
    """Return [(label, addr, [(off, 16 bytes)])] and any ROM pointers inside."""
    blocks = []
    label = addr = None
    data = []
    inner_ptrs = []
    for line in txt.splitlines():
        m = re.match(r"^\[([^\]]+)\]\s+(0x[0-9A-Fa-f]{8})", line)
        if m:
            if label is not None:
                blocks.append((label, addr, data))
            label, addr, data = m.group(1), int(m.group(2), 16), []
            continue
        m = re.match(r"^\s+(0x[0-9A-Fa-f]{8})\s+:\s+((?:[0-9A-Fa-f]{2}\s+){1,16})", line)
        if m and label is not None:
            raw = bytes(int(x, 16) for x in m.group(2).split())
            off = int(m.group(1), 16) - addr
            data.append((off, raw))
            for i in range(0, len(raw) - 3, 4):
                v = int.from_bytes(raw[i:i + 4], "little")
                if ROM_LO <= v < ROM_HI:
                    inner_ptrs.append((label, off + i, v))
    if label is not None:
        blocks.append((label, addr, data))
    return blocks, inner_ptrs


# --------------------------------------------------------------------------
# report
# --------------------------------------------------------------------------

def build_report(d, repo, rom_path, out_dir):
    prop_names = load_prop_names(repo)
    stubs = load_stubs(repo)
    rom = Rom(rom_path)

    manifest = parse_manifest(read_text(os.path.join(d, "INTRO.TXT")))
    prop_rows, by_prop = parse_props(read_text(os.path.join(d, "PROPS.TXT")), prop_names)
    hooks, tasks, gates = parse_hooks(read_text(os.path.join(d, "HOOKS.TXT")))
    xrefs = parse_memxref(read_text(os.path.join(d, "MEMXREF.TXT")))
    blocks, inner_ptrs = parse_memidx(read_text(os.path.join(d, "MEMIDX.TXT")), rom, stubs)

    L = []
    A = L.append
    A("# 5DS runtime introspection - offline analysis\n")
    A("Generated by `tools/introspect_parse.py`. Input files from `B:/`.\n")

    # ---- manifest -------------------------------------------------------
    A("\n## 0. Manifest\n")
    if manifest:
        for k, v in list(manifest.items())[:15]:
            A("- **%s** = `%s`" % (k, v))
    else:
        A("- `INTRO.TXT` missing or empty.")
    A("- Static references: %d PROP_* names, %d known stubs, ROM %s (%d bytes)." %
      (len(prop_names), len(stubs), "loaded" if rom.size else "NOT FOUND", rom.size))

    # ---- prop stream ----------------------------------------------------
    A("\n## 1. Property event stream\n")
    A("%d notifications, %d distinct property IDs.\n" % (len(prop_rows), len(by_prop)))
    if by_prop:
        A("| prop | name | n | last value | ASCII |")
        A("|---|---|---|---|---|")
        for p, rows in by_prop.items():
            name = prop_names.get(p, "")
            if name:
                name = "`%s`" % name
            else:
                name = "*unknown*"
            A("| `0x%08X` | %s | %d | `0x%08X` | `%s` |" %
              (p, name, len(rows), rows[-1]["value"], rows[-1]["ascii"]))
        vals = [r["value"] for r in prop_rows]
        A("\n- Distinct values: %d. Repeated values usually mean a state flag toggling." %
          len(set(vals)))
        strs = [(p, r["ascii"]) for p, rows in by_prop.items() for r in rows
                if len(r["ascii"].strip(".")) >= 3]
        if strs:
            A("- Values with printable ASCII (candidates for model / card / lens strings):")
            for p, s in strs[:20]:
                A("  - `0x%08X` -> `%s`" % (p, s))
    else:
        A("- `PROPS.TXT` missing. Note: `prop_get_value()` is not resolved on this port,")
        A("  so this is a *passive event ring*, not a full property-space scan.")

    # ---- hooks / tasks ---------------------------------------------------
    A("\n## 2. Hook counters and task table\n")
    if hooks:
        A("| # | hook | hits |")
        A("|---|---|---|")
        for i, n, c in hooks:
            A("| %d | %s | %d%s |" % (i, n, c, "  <-- never fired" if c == 0 else ""))
        dead = [n for _i, n, c in hooks if c == 0]
        if dead:
            A("\n**Never fired:** %s. These are the Canon paths still unhooked." %
              ", ".join("`%s`" % n for n in dead))
    if tasks:
        A("\n%d sampled tasks:\n" % len(tasks))
        A("| name | entry | known stub |")
        A("|---|---|---|")
        for _i, name, entry in tasks:
            s = stubs.get(entry) or stubs.get(entry & ~1)
            A("| `%s` | `0x%08X` | %s |" % (name, entry, "`%s`" % s if s else ""))
    if not hooks and not tasks:
        A("- `HOOKS.TXT` missing.")

    # ---- overlay gates --------------------------------------------------
    A("\n## 3. Overlay / LV state (52 gates)\n")
    if gates:
        gm = dict(gates)
        keys = ["global_draw", "zebra_draw", "lv", "gui_state", "should_run",
                "luma_gate", "lv_frame_raw", "lv_frame_disp", "vram_lv_ptr",
                "bm2lv_sx", "bm2lv_sy", "lv_pitch", "lv_width", "lv_height",
                "hist_total", "hist_bin0", "hist_bin127", "hist_peak"]
        A("| gate | value |")
        A("|---|---|")
        for k in keys:
            if k in gm:
                A("| `%s` | `0x%08X` (%d) |" % (k, gm[k], gm[k]))
        frame = gm.get("lv_frame_raw", 0)
        A("\n- LV frame pointer `0x%08X`: %s" %
          (frame, "uncached alias (0x7F...) - do NOT CACHEABLE() it" if frame >= 0x70000000 else "plain RAM"))
        A("- Histogram shape: bin0=%s bin127=%s peak=%s total=%s (pure black => bin0~total, pure white => bin127~total)." %
          (gm.get("hist_bin0"), gm.get("hist_bin127"), gm.get("hist_peak"), gm.get("hist_total")))
    else:
        A("- `HOOKS.TXT` missing (gates section).")

    # ---- MEMXREF --------------------------------------------------------
    A("\n## 4. Live RAM -> ROM pointers (the actual reverse-engineering payoff)\n")
    if xrefs:
        by_target = collections.Counter(v for _a, v in xrefs)
        A("%d candidates, %d distinct ROM targets. Sorted by reference count" %
          (len(xrefs), len(by_target)))
        A("(a target referenced from many object-pool words is usually a core dispatcher).\n")
        A("| ROM target | refs | known stub | thumb | bytes at target | file offset |")
        A("|---|---|---|---|---|---|")
        for v, cnt in by_target.most_common(40):
            s = stubs.get(v) or stubs.get(v & ~1) or stubs.get(v | 1)
            b = rom.at(v, 16)
            off = v - ROM_BASE
            A("| `0x%08X` | %d | %s | %s | `%s` | `0x%08X` |" %
              (v, cnt, "`%s`" % s if s else "", "yes" if v & 1 else "no",
               ascii_of(b), off))
        named = sum(1 for v in by_target if (stubs.get(v) or stubs.get(v & ~1)))
        A("\n- %d / %d targets already match a known stub. The rest are **new function" %
          (named, len(by_target)))
        A("  entry / vtable candidates** - resolve them in ROM1.BIN at")
        A("  `file_offset = VA - 0xFE0A0000` (see `MEMXREF_RESOLVED.TXT`).")
        A("- A target whose first 16 bytes are printable ASCII is a string, not code.")
    else:
        A("- `MEMXREF.TXT` empty or missing (object-pool bounds may have been rejected).")

    # ---- MEMIDX ----------------------------------------------------------
    A("\n## 5. Live structure bytes\n")
    if blocks:
        for label, addr, rows in blocks:
            flat = b"".join(r for _o, r in rows)
            A("\n### `%s` @ `0x%08X` (%d bytes)\n" % (label, addr, len(flat)))
            A("```")
            for off, raw in rows:
                A("  %04X  %-47s  |%s|" % (off, hex_of(raw), ascii_of(raw)))
            A("```")
            ptrs = []
            for i in range(0, len(flat) - 3, 4):
                v = int.from_bytes(flat[i:i + 4], "little")
                if ROM_LO <= v < ROM_HI:
                    ptrs.append((i, v))
            if ptrs:
                A("ROM pointers inside this block:")
                for i, v in ptrs:
                    s = stubs.get(v) or stubs.get(v & ~1)
                    A("- `+0x%02X` -> `0x%08X` %s" % (i, v, "(`%s`)" % s if s else ""))
            text = ascii_of(flat)
            printable = "".join(c for c in text if c != ".")
            if len(printable) >= 6:
                A("ASCII: `%s`" % text)
    else:
        A("- `MEMIDX.TXT` missing.")

    A("\n## 6. What to do next\n")
    A("1. Compare `PROPS.TXT` against the prop IDs ML expects (`src/property.h`);")
    A("   the *unknown* IDs are the ones this firmware emits that we have not named yet.")
    A("2. Take the unmatched ROM targets from §4, seek to their file offsets in")
    A("   `ROM1.BIN`, and disassemble around them - that is where the missing")
    A("   DIGIC 6 backends (mvr_config, EDMAC, RAW) live.")
    A("3. Re-run the introspection dump in a *different* camera state (M mode,")
    A("   LiveView on, recording) and diff §3/§5 to map which fields change.")
    A("4. Feed `shooting_card` from `UHS.TXT` (step 78) and `Verdict` (step 79)")
    A("   into the same analysis pass.\n")

    report = "\n".join(L)
    with open(os.path.join(out_dir, "INTRO_SUMMARY.md"), "w", encoding="utf-8") as f:
        f.write(report)

    # resolved xref table
    R = ["# RAM_ADDR ROM_TARGET KNOWN_STUB THUMB FILE_OFFSET BYTES_ASCII"]
    for a, v in xrefs:
        s = stubs.get(v) or stubs.get(v & ~1) or "-"
        b = rom.at(v, 24)
        R.append("0x%08X 0x%08X %s %s 0x%08X %s" %
                 (a, v, s, "T" if v & 1 else "A", v - ROM_BASE, ascii_of(b)))
    with open(os.path.join(out_dir, "MEMXREF_RESOLVED.TXT"), "w", encoding="utf-8") as f:
        f.write("\n".join(R) + "\n")

    return {
        "props": len(prop_rows), "distinct_props": len(by_prop),
        "hooks": len(hooks), "tasks": len(tasks), "gates": len(gates),
        "xrefs": len(xrefs), "xref_targets": len(set(v for _a, v in xrefs)),
        "blocks": len(blocks), "rom": bool(rom.size),
        "prop_names": len(prop_names), "stubs": len(stubs),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", help="directory containing the dumped .TXT files")
    ap.add_argument("--repo", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                    help="magiclantern-5ds repo root (for property.h / stubs.S)")
    ap.add_argument("--rom", default=None,
                    help="ROM1.BIN path (default: <repo>/../5ds-files/dump/ROM1.BIN)")
    ap.add_argument("--out", default=None, help="output dir (default: same as input)")
    args = ap.parse_args()

    d = os.path.abspath(args.dir)
    out = os.path.abspath(args.out or d)
    if not os.path.isdir(d):
        print("error: %s is not a directory" % d, file=sys.stderr)
        return 2
    os.makedirs(out, exist_ok=True)
    rom = args.rom or os.path.join(os.path.dirname(os.path.abspath(args.repo)),
                                    "5ds-files", "dump", "ROM1.BIN")

    st = build_report(d, args.repo, rom, out)
    print("Parsed: %d prop events (%d distinct IDs), %d hooks, %d tasks, %d gates, "
          "%d RAM->ROM pointers (%d distinct targets), %d structure blocks." %
          (st["props"], st["distinct_props"], st["hooks"], st["tasks"],
           st["gates"], st["xrefs"], st["xref_targets"], st["blocks"]))
    print("References: %d PROP_* names, %d stubs, ROM %s." %
          (st["prop_names"], st["stubs"], "loaded" if st["rom"] else "NOT FOUND"))
    print("Wrote %s" % os.path.join(out, "INTRO_SUMMARY.md"))
    print("Wrote %s" % os.path.join(out, "MEMXREF_RESOLVED.TXT"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
