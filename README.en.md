# Magic Lantern for Canon EOS 5Ds — firmware 1.1.4

**English** | [简体中文](README.md) | [Русский](README.ru.md)

A Magic Lantern port for the **Canon EOS 5Ds** (dual DIGIC 6, firmware 1.1.4).
This fork of [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
contains the 5Ds platform directory (`platform/5DS.114`) plus the boot, GUI and
display fixes needed to get ML running on that body.

> **Status (2026-12-09, step 124): the zebra and focus peaking work on the same
> frame.** Green is focus peaking on the in-focus edges, the red hatching is the
> over-exposure zebra, `17%` is the spotmeter and the histogram sits in the
> corner - all four read the same LiveView buffer. The menu has five tabs and
> seventeen adjustable rows, and the four navigator directions are learned from
> the body itself and stored in `MAGIC.CFG`.
>
> **Not working:** the official ML menu (`handle_buttons()` is never called on
> this port, so every upstream `FEATURE_*` key handler is dead code), modules,
> raw video, shutter half-press. The full list, and the constants in the tree
> that are known to be wrong, is in
> [`platform/5DS.114/EXPERIMENTAL.md`](platform/5DS.114/EXPERIMENTAL.md).
>
> **This is a work-in-progress open-source port, not an official ML release.**
> Flashing third-party firmware carries risk.

![Zebra and focus peaking on the same frame](platform/5DS.114/shots/20261209-peaking-zebra.jpg)

*2026-12-09, step 124. Green: focus peaking. Red hatching: over-exposure zebra.
`17%`: spotmeter. Bottom right: histogram. The red cross and white horizontal
lines are the calibration grid, which was on by default up to step 124 and is off
from step 125.*

### Earlier evidence (2026-12-07, step 75)

![5DS LiveView overlay milestone](screenshots/5ds-lv-overlay-cover-2026-12-07.png)

| pure black `0%` | everyday `92%` | pure white `100%` |
|---|---|---|
| ![black](screenshots/5ds-lv-overlay-black-2026-12-07.jpg) | ![daily](screenshots/5ds-lv-overlay-daily-2026-12-07.jpg) | ![white](screenshots/5ds-lv-overlay-white-2026-12-07.jpg) |

*The same ML overlay in three scenes (2026-12-07). The percentage in the centre
is ML's spotmeter; the small colour box at bottom right is ML's RGB histogram;
the large gridded box above it is Canon's own luminance histogram in M mode, kept
as a reference. ML samples every other pixel of a YUV display buffer into an RGB
histogram while Canon measures sensor/JPEG luminance, so the shapes will never
match pixel-for-pixel — what we align is the black/white peak position and the
percentage. The step 75 geometry fix has not been verified on the body yet.*

Earlier evidence, newest first:

![ML's first working interactive menu on the 5Ds rear screen](screenshots/5ds-menu-first-working-2026-12-06.jpg)

*Step 63, 2026-12-06. The first genuinely interactive ML menu, filling the rear
screen: a title row `ML 5DS` / `firmware 1.1.4` / `bring-up port`, four items
`Overlay / Zebra / Display test / Key codes` with their values on the right, a
2 px amber mark and a highlight on the selected row, a note line that follows the
selection, and at the bottom `SET next   INFO toggle   Q close` with the raw key
code of the last press at the right (`last key 0x4`). This is the step 63 build,
where MENU still opened it; from step 64 the trigger is the erase key, as in
upstream ML, which gives MENU back to Canon.*

Below is the step 40 HUD and read-only panel, which proved the drawing path
itself:

![ML HUD and panel on the 5Ds rear screen](screenshots/5ds-hud-panel-2026-12-06.jpg)

*Step 40, 2026-12-06. A one-line HUD at the top left (`ISO 100 F2.8 1/250`,
right aligned, with a 1 px hairline under it) and a 300×150 dark panel at the
bottom left (title `ML 5DS`, two value rows, a 2 px amber selection mark on the
left, `Q CLOSE` at the bottom), all drawn by ML's own path over Canon's live
screen. The glyphs come from the RBF files on the card, which means font
loading, the width table and glyph rendering all work. Shot on the body with
`autoexec.bin` from this tree.*

The earlier, simpler two-colour bar (RGB path only, no text):
![RGB path verification bar](screenshots/5ds-rgb-path-2026-12-06.jpg)

Detailed evidence, addresses and the bisect log: **[`platform/5DS.114/PORTING-NOTES.md`](platform/5DS.114/PORTING-NOTES.md)**

---

## What works / what does not

| | |
|---|---|
| Boots with `autoexec.bin` on the card | yes |
| All 24 feature inits (`module`, `fio-ml`, `exmem`, `lens`, `property`, …) | yes |
| Canon property notifications (PropMgr callbacks) | yes, verified over 60 s |
| ML tasks `console`, `module`, `debug`, `redraw` | yes |
| **ML drawing: indexed → RGBA → screen** | **yes, verified on the body** |
| **RBF font loading + `bmp_printf` text** | **yes, verified on the body** |
| **HUD + panel layout (first UI)** | **yes, verified on the body** |
| Photo capture, playback, Canon buttons | yes |
| Card log (`B2.TXT` in the card root) | yes, throttled to 1 write / 250 ms |
| **ML menu: SET moves / INFO toggles / Q closes** | **yes, verified on the body (step 63)** |
| **Erase key opens the ML menu** (same as upstream ML) | **yes, verified on the body** |
| **Canon's own menu (MENU)** | **no longer claimed by ML** |
| **Upstream overlay feature set compiled in** (step 72) | **enabled** |
| **OSD overlays on the LiveView image** (Histogram / Zebra / Waveform / Vectorscope / Spotmeter / False Color / Cropmarks) | **yes, seen on the body** |
| **Histogram / spotmeter respond to black and white scenes** | **yes, verified on the body (after step 74 frame-address fix)** |
| **BM2LV sampling geometry synced to the 1920×1080 frame** | implemented, pending a card run (step 75) |
| **`MAGIC.CFG` persistence / instant clear when Overlay is off** | implemented, pending a card run |
| **Standalone `OVL.TXT` self-check (52 fields, outside the ring log)** | yes, written by the parked task |
| Home-grown bring-up menu → upstream `Overlay` menu tree | not bridged yet (next, blocked by the GUI-event injection ban) |
| EDMAC / RAW / MLV / dual ISO / audio | not yet |
| Large partitions / exFAT | not yet |
| **UHS-I high-speed SD slot (not present on 5D3)** | **identified, step 77** |
| **`card spanning` gate extended to 5DS/5DSR** | wired, awaiting RAW backend |
| **CF + SD dual-card bandwidth probe (writes `UHS.TXT`)** | added, pending a card run |

### Step 77 / 78 — the fast SD card the 5D3 does not have

The 5D3's SD slot is legacy (~20 MB/s, no UHS-I) — worse, **inserting any SD
card drags the 5D3's entire buffer down to that 20 MB/s**, even with a 1000x
CF installed; fast burst shooting requires leaving the SD slot empty.  The
5Ds / 5Ds R SD slot is **UHS-I SDR104**, with **~62-72 MB/s sustained write
measured in-body** (a card rated 95 MB/s on a PC does not saturate this body;
SDR104's 104 MB/s is a bus theoretical, and protocol overhead, NAND write
amplification and controller scheduling land real throughput at 60-85 MB/s).
`ROM1.BIN` carries the firmware proof:
`"SD initialize end speed=%d clock=%d UHS=%d"`,
`SddomUHSSetAccessMode`, `_SwitchSDR50_SD` / `_SwitchSDR104_SD`,
`SetUHSMod` / `IsUHS`.

**With a single SD card, the 5Ds is ~3.5x faster than the 5D3**, without the
5D3's "SD card slows the whole body" penalty.  That is a genuine hardware
advantage unique to this body.

That exposes a real gap in upstream ML: `mlv_lite`'s `card spanning` (striping
one RAW stream across `A:/` CF and `B:/` SD) is gated to `5D3 / 7D2` — the 5D3
whose SD is too slow to benefit, while the 5Ds, whose SD is fast enough, is
excluded.  Step 77 adds 5DS/5DSR to that gate, **but striping needs both cards
and is useless on a body with only an SD card**.

Step 78 fixes exactly that: `UHS-I card write probe (5DS)` under
`Debug → Benchmarks → Card Benchmarks` now adapts to whichever cards exist —
single SD, single CF, or both striped (3 passes on a single card, best kept,
to avoid cold-start / NAND GC skew) — and saves `UHS.TXT` to the card.
**On the next hardware session, insert just the UHS-I SD card and run it once**
to get this body's real sustained write speed, plus a check of whether
`get_shooting_card()` correctly points at `B:/`.

To be explicit about the limit: a single SD at ~70 MB/s leaves 8K UHD 12-bit
24p (1194 MB/s) **~17x short**; even striped to ~210 MB/s it is ~5.7x short,
the firmware has no 4K/8K output mode at all, and the LV buffer is already
downscaled.  **8K continuous video remains impossible.**  What the fast SD
does buy is 1080p 10-bit 24p RAW (~62 MB/s — fits on one SD, and cannot run
at all on a 5D3 with only an SD card) and much faster buffer clearing for
50 MP RAW bursts / timelapse.  `CONFIG_RAW_LIVEVIEW` is not ported, so
`mlv_lite` still cannot record — this wires up the interface and the
measurement, it does not claim the feature works.

**Also check on the body:** the `shooting_card` line in `UHS.TXT`.  5DS defines
`CONFIG_DUAL_SLOT`, so `get_shooting_card()` defaults at compile time to
`A:/` CF and is switched at runtime by the generic `PROP_CARD_SELECT` prop —
**never verified on this port**.  If only an SD card is inserted and it still
says `A`, free space, file numbers and the intervalometer all target a
non-existent CF card and `fio-ml.c` needs a separate fix.  Full accounting:
PORTING-NOTES §11.4 / §11.6 / §11.7 / §11.8.

**SD overclocking:** upstream ML really does have `sd_clock` (on the 5D3 it
pushes the 20 MB/s SD slot to 160-240 MHz), but it is DIGIC 4/5 only: it needs
`patch_hook_function` (a `WEAK_FUNC(ret_0)` stub on the 5DS), hard-coded
`0xFF...` ROM addresses and the `0xC04006xx` MMIO block. This body is DIGIC 6;
`sd_setup_mode` has zero hits in the ROM and the stack is `Sddom*` instead.
The SD slot already runs SDR104 at the UHS-I ceiling (208 MHz). So it is
**not added and must not be copied** — blind clock-register writes would hit
unknown hardware. Step 79 adds a read-only verdict instead: `UHS.TXT`
computes measured / 104 MB/s bus utilisation; only below 60 percent is it
worth reverse-engineering `SddomChangeClockSpeed`, otherwise the card is the
bottleneck and overclocking buys nothing.

### Step 80 — let the camera be its own debugger

> "Could we put a program on the card that brings back as much data as
> possible for offline analysis — a different kind of reverse engineering?"

Yes, and it is the highest-leverage move on this body: the static ROM is
*missing* the symbols we keep needing (`mvr_config`, EDMAC, RAW backend),
while the running firmware has all of them wired up in RAM.

Upstream `src/debug.c::prop_dump()` is not an option: it needs
`prop_get_value()`, and that stub was **never resolved on this port** (every
platform comments it out as `unsafe`; `5DS.114/stubs.S` has no entry). That is
why this port uses a passive tap in `global_property_handler` instead.

Step 80 adds no new probes. It gives each existing stream its **own file**
instead of funneling everything into `B2.TXT` (an 8 KB ring that overwrites
itself every few seconds), and exports two kinds of data never dumped before.
It runs once automatically ~20 s after boot (clear of Canon's startup window
where card I/O caused Err 70), and can be re-run from
`Debug → Benchmarks → Runtime Introspection`:

| File | Contents |
|---|---|
| `INTRO.TXT` | Manifest: time, card detection, ROM map, memory layout |
| `PROPS.TXT` | Full prop notification event stream (`seq id value ascii`) |
| `HOOKS.TXT` | 8 hook counters, sampled task table, all 52 overlay gates |
| `MEMXREF.TXT` | Every 32-bit word in the DryOS object pool pointing into Canon ROM → live vtables / callbacks |
| `MEMIDX.TXT` | 64-byte hex+ASCII dumps around live LV frame / vram pointers |

`MEMXREF.TXT` is the actual payoff: no disassembler needed, each candidate
`VA` maps straight to `file_offset = VA - 0xFE0A0000` in the 32 MB `ROM1.BIN`
we already have. Targets referenced from many pool words are usually core
dispatchers; those not matching any `stubs.S` name are the new entry points to
disassemble next.

`tools/introspect_parse.py` is the **offline half**: it turns the five files
into `INTRO_SUMMARY.md` and `MEMXREF_RESOLVED.TXT`, cross-referencing
`src/property.h` (255 `PROP_*` names), the 5DS-only `stubs.S` (87 addresses —
deliberately not all platforms, which would give coincidental false hits),
and `ROM1.BIN`. It names prop IDs, flags hooks that never fired, decodes the
LV frame alias, clusters ROM targets by reference count, and highlights
embedded ROM pointers in structure bytes. Verified locally on synthetic input.

Strictly read-only: no register writes, no `prop_request_change`, no startup
window I/O, every pointer range/alignment-checked, all output to explicit
`B:/` (`SHOOTING_CARD` defaults to `A:/` CF and the tester has no CF card).
Canon's own `dump_file` stub was found but marked
`UNVERIFIED - mid-function` and was **not called**. Full details:
PORTING-NOTES §11.9.

**Next hardware run:** put only `autoexec.step80.bin` on the SD card (add
`bench.step80.mo` and the updated `ML/MODULES/5DS_114.sym` if the manual menu
is wanted), boot, wait ~30 s, power down, and bring back the five `.TXT` files.

## Four faults, four causes

1. **Err 70 at boot** — `platform_post_init()` polled the GUI layer with a
   hand-rolled CPU spin (`boot_busy_ms`). On this body the pointer is NULL for
   the first milliseconds, so the loops ran their full ~4 s budget inside
   Canon's init window and Canon's guard timer fired. The poll is gone; one
   `msleep(100)` replaces it where the sleep itself needs testing.
2. **Black screen** — the `PROP_LV_OUTPUT_TYPE` handler in `src/zebra.c` called
   `redraw()`, i.e. injected a fake key into Canon's GUI queue through
   `gui_main_struct` / `gui_task_list`. Both were 5D4 values that do not occur
   anywhere in this ROM, so the first LV output property killed PropMgr.
   Injection is disabled until the event code and the queue are validated.
3. **Err 70, second form** — `module_load_task()` did file-size query, a
   create+write+close and a directory scan at boot, all through ML's FIO hooks,
   all before Canon had finished starting. **Rule for this port: no SD card I/O
   during Canon's boot window.** Module scanning now waits 20 s.
4. **The menu never appeared** — more than a dozen builds between a panel that
   could be drawn and a menu that answered MENU, because **three duds sat on top
   of each other** and each one hid the next: the task override table was
   registered, but the line installing `task_dispatch_hook` was commented out;
   once installed, the hook's own front gate compared `context->pc` against
   `task_trampoline`, a 5D4 placeholder address that never matches; and the
   evidence meant to expose all this (`T saw`) was rotated out of the 16 KB ring
   by `property.c`'s tens-of-lines-per-second trace. Disassembling Canon's
   scheduler at `0xFEE9E082` pinned both the address and the layout at once:
   `ldr r3,[0x46EC]; cbz r3; … blx r3` shows the hook is NULL by default and its
   arguments are `(context, prev, next)`, and the `add.w r0,r4,#0x50` right after
   it shows `->context` is at `next+0x50`, i.e. `CONFIG_TASK_STRUCT_V2`. Once the
   menu did appear there was a fourth trap inside it: only its bottom-right
   corner was visible, because the layer is 960×540 but **the panel shows a
   720×480 window of it** at offset (120,30) — `BMP_W_MINUS/BMP_H_MINUS` — while
   the layout had been written for 960. See `PORTING-NOTES.md` 3.7.

## Milestone: upstream LV overlays really drawing on the image (step 72 → 75)

The explicit requirement was "follow upstream ML": features belong on the LiveView
image, with the menu holding only the switches. Getting there took four more builds
to make the overlays read **live pixels** instead of frozen memory. Four causes:

1. **Missing `FEATURE_GLOBAL_DRAW` and friends** — this port's `features.h` is a
   from-scratch minimal set and never included `all_features.h`. The entire body
   of `get_global_draw()` sits inside `#ifdef FEATURE_GLOBAL_DRAW`, so it compiled
   to an empty function returning 0 and upstream overlays never drew. Step 72
   added nine overlay feature macros and ML content appeared on the LV image for
   the first time.
2. **The `0x7F…` LV frame alias flipped to `0x3F…` by `CACHEABLE()`** —
   `DispVCtrl+0x78` is `0x7F424000 / 0x7F81E800` on the 5Ds and Canon writes the
   frame through that uncached view, while the generic
   `CACHEABLE(x) = x & ~0x40000000` redirects reads to a static region. Upstream
   histogram / spotmeter / zebra all read frozen memory. The diagnostic
   `lvp_draw_hist()` always read the raw pointer and always showed real peaks —
   that was the clue. **`CACHEABLE()` was NOT changed globally** (FIO, EDMAC and
   RAW all depend on it); the fix is surgical, on the LV frame read paths only:
   `get_yuv422buffer()` / `get_yuv422_vram()` / `get_spot_motion()` / focus peak.
3. **`lv_luma_is_accurate()` gate and `MAGIC.CFG` never loaded** — photo mode
   requires `get_expsim() && digic_iso_gain_photo == 1024`; `draw_zebras()`,
   waveform and false color were all blocked by it. ROM work confirmed
   `0x80000034` (`PROP_LIVE_VIEW_VIEWTYPE`) is valid in the 5Ds property table and
   the ML handler exists, so the problem is the body's current ExpSim state /
   notification chain; bring-up forces the gate open and logs the original value.
   Meanwhile `CONFIG_BRINGUP_NO_CARD_EARLY` meant `config_load()` never ran, so
   every boot fell back to `global.draw=3 / zebra.draw=1`. It now runs from the
   parked task after the card opens; switches only set a RAM flag and the parked
   task calls upstream `config_save()` — **no card I/O from GUI hooks, ever**.
4. **BM2LV sampling geometry out of sync** — `lvp_apply_vram()` swaps `vram_lv`
   for the probed real frame (1920×1080, pitch 3840), but
   `_update_vram_params()` has no 5Ds entry and leaves
   `bm2lv.sx = bm2lv.sy = 1024` (1:1, 720×480). Upstream histogram therefore
   scanned only about the top-left sixth of the real frame and the centre
   spotmeter read (360,240) instead of (960,540) — exactly "it changes now but
   is not accurate". Step 75 adds `lvp_sync_bm2lv()`, deriving the upstream 1080p
   transform from the probed size (`sx=sy=2048, tx=240, ty=60`) and rebuilding
   `bm2lv_x_cache`. Only the read mapping changes; OSD drawing coordinates stay.

`OVL.TXT` is a standalone diagnostic file, separate from the 8 KB `B2.TXT` ring
log, written by the parked task. Step 75 grew it to 52 fields: gate breakdown,
five LV frame addresses, eight geometry values, four histogram self-checks.
Pass criteria: all five addresses in `0x7F…`; pure black gives
`hist_bin0 ≈ hist_total` and `hist_peak=0`, pure white gives
`hist_bin127 ≈ hist_total` and `hist_peak=127`. Four independent `features.h`
switches allow one-card bisection of any regression. Full record in
**[`platform/5DS.114/PORTING-NOTES.md`](platform/5DS.114/PORTING-NOTES.md)** §9–10.

## Addresses verified on this body

| Symbol | Address | Evidence |
|---|---|---|
| `gui_main_struct` | `0x4B80` | GUI main task `0xFE12B1F0` uses `[r4+0x30]` as `msg_queue`, `[r4+0x0C]` as `counter`; `GUI_Initialize` `0xFE12B2AC` stores `msg_queue_create("GuiMainQueue",0x400)` into `+0x30` |
| `GUI_Control` | `0xFE12B396` | prints `"GUI_Control(...)"`, tail-calls `0xFE12B188` (event ring at `0x1C7F0`, post `[gui_main_struct+0x30]`) |
| `_rgb_vram_info` | `0xDB5C` | base `0xDB54` occurs 8× in the ROM, all inside the screen module; runtime read gives a MARV with 960×540 |

Runtime probe at t ≈ 25 s: `rgb_ptr 0x034C6100`, signature `"MARV"`,
`bitmap_data 0x032CBD00`, 960×540, and `0x034C6100 - 0x032CBD00 = 960*540*4`,
so the layer is a 960×540 RGBA8888 surface. Painting two raw blocks into it
shows up on the rear screen and the narrower of the two is exactly the block
that runs under `x = 120` — the `BMP_W_MINUS -120` / `BMP_H_MINUS -30` crop is
correct, and **`XimrExe` is not needed for the OSD to update**.

Step 35 then ran ML's own half of the same path — `bmp_vram()` into the indexed
buffer, `refresh_yuv_from_rgb()` with the alpha-aware `indexed2rgb()` loop
compiled in and only the 5D4 `XimrExe` trigger dropped — and the bar in the
photo above is that result. `redraw_task` is therefore enabled, and
`rgb_vram_info` is no longer initialised at t=0.2 s: the refresh fills it
itself if it is still NULL, which removes the "Canon has not filled the global
yet" race.

**Do not call** (5D4 leftovers, zero occurrences in this ROM): `gui_task_list
0xFCFC`, `XIMR_CONTEXT 0x4d1fc`, `XimrExe 0xFE1FD630`, `dialog_redraw
0xFE4C4C30`.

## Build

ARM toolchain + msys2 on Windows:

```
export PATH="/c/Users/jw/arm-toolchain/shim:/c/msys64/usr/bin:$PATH"
cd platform/5DS.114
make ARM_BINPATH=/c/Users/jw/arm-toolchain/bin build/autoexec.bin
```

Copy the result to the card root as `autoexec.bin`. Verify that the XOR of every
byte is 0:

```
python -c "d=open('build/autoexec.bin','rb').read();x=0
for b in d: x^=b
print(len(d), hex(x))"
```

Bring-up switches (all documented with their evidence) live in
`platform/5DS.114/features.h`; the summary table is in `PORTING-NOTES.md`.

## Debugging on the card

The build writes an in-RAM boot log and flushes it to `B2.TXT` in the card root
at most once per 250 ms, starting right after `_mem_init`. Marker tags: `07ok` /
`07skip` (feature init result), `0TC` / `0TR` (`task_create`), `0MM` (module
load deferral), `0P` / `0Q` (property notification and handler trace), `0H
alive` (heartbeat), `P4`/`P5`/`P6` (display probe and draw test).

Note that `FIO_CreateFile()` on this port appends a directory entry instead of
truncating, so the log code deletes the name in a loop before creating it.

## Prebuilt firmware and release

The step 75 `autoexec.bin` (320256 B, MD5 `133db1467f1d27813657fca2db02a784`,
whole-file XOR `0x0`) is attached to
**[Releases](https://github.com/r4x2t7/magiclantern-5ds/releases)**; it already
contains every step 74 fix, so flash it directly. Always compare the local and
on-card MD5. After one LV run, put the card back in the reader and check the
52-field `OVL.TXT` self-report.

* **Online showcase**: <https://ml-5ds-lv-overlay.app.workbuddy.host/?sharecode=66CTILHG4M>
* **Magic Lantern forum post (English, ready to copy)**: [`FORUM_POST_MILESTONE.md`](FORUM_POST_MILESTONE.md)
* **Releases (firmware / cover / showcase / three real shots)**: <https://github.com/r4x2t7/magiclantern-5ds/releases>

### step 76 - full-feature experimental build (not verified on the body)

The complete upstream `all_features.h` is now inherited (5D3's `features.h` is
literally one `#include`), and the official ML menu key routing is bridged.
**Enabled features: 12 → 79** of the 121 upstream macros; the rest depend on
DIGIC 6 backends that are not ported yet, each listed with its evidence in
`PORTING-NOTES.md` §11.  Firmware `autoexec.step76.bin`: 438048 B, MD5
`99cbc62110661e30db27893124c5e3db`, XOR `0x0`.

> ⚠️ **Experimental**: this build releases `CONFIG_PROP_REQUEST_CHANGE`
> (ML will *write* Canon properties), bridges the official menu key handler,
> and enables key handling for all 79 features — **none of it verified on
> hardware**, so camera instability is possible. Flash step 75 for the stable
> build. To revert, comment out `CONFIG_BRINGUP_ALL_FEATURES_TRIAL` at the top
> of `features.h`.

On **8K recording**: the ROM's VramController mode table tops out at
`FHD60P` (1080p); there is no real 4K/8K/UHD path. 12-bit 8K/24 RAW needs
about **1.2 GB/s**, roughly **8×** this body's fastest CF card (~160 MB/s).
Full reasoning and the route that actually exploits the 50.6 MP sensor
(50 MP RAW timelapse → 8K timelapse, dual ISO, EDMAC/RAW prerequisites) are
in `PORTING-NOTES.md` §11.4 / §11.5.

## Links

* Upstream: [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
* Magic Lantern: <https://www.magiclantern.fm/>
* ML forum 5Ds / DIGIC 6 thread: <https://www.magiclantern.fm/forum/index.php?topic=22267.0>
* Original upstream README kept as [`README.upstream.md`](README.upstream.md)

> ⚠️ **Disclaimer**: this is an experimental, work-in-progress port — not an
> official Magic Lantern release and not reviewed by the ML developers.
> Flashing a third-party `autoexec.bin` can cause camera malfunction or void the
> warranty; assess the risk yourself. Histogram/zebra thresholds and UYVY byte
> order are still being iterated.

## Licence

GPL, same as Magic Lantern. This is not a hacked firmware — ML is an independent
program loaded from the card next to Canon's own software.
