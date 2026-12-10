# Magic Lantern for the 5DS — experimental build

This is a bring-up port, not a release. It boots, it draws, and four of the
overlays work. Most of Magic Lantern does not, and the parts that do work have
only been tested on one body.

Build tag `s124` for the photograph below. `s125` is in the tree and changes the
frame read path (cache-coherent instead of uncached); it has not been run on a
body yet. Binaries and md5s are in `PORTING-NOTES.md` §11.51 and §11.52.

## What it looks like

![LiveView with zebra and focus peaking](../../screenshots/5ds-zebra-peaking-2026-12-09.jpg)

Rear LCD of a 5DS, `s124`, pointed at a bag and a keyboard:

* **green** marks along the in-focus edges - focus peaking, one colour, about
  six hundred marks per frame;
* **red** diagonal hatching on the brightest parts of the keyboard and the bag -
  the over-exposure zebra, 1 px line with 3 px gaps, threshold at 80% of the
  luma range;
* **17%** - the spotmeter, reading the same frame the two overlays are reading;
* histogram bottom right, drawn from the same buffer.

The red cross and the white quarter lines that appear in earlier photographs are
the calibration grid, which was on by default up to `s124` and is off from `s125`
(INFO on the 诊断 page brings it back). The three lines of text in the top-left
corner of earlier frames are the debug HUD, behind `hud.draw`.


## What works

| Feature | State | Notes |
|---|---|---|
| Custom menu | works | 5 tabs, 17 rows on 功能, navigator keys |
| Key learning | works | 诊断 → SET → 按 上/下/左/右, saved to `MAGIC.CFG` |
| Zebra (over-exposure) | works | 2 px diagonal hatch, colour and density selectable |
| Focus peaking | works | single colour, ~650 marks, closed-loop threshold |
| Histogram | works | luma / RGB |
| Spotmeter | works | percentage, agrees with the histogram |
| Calibration grid | works | 诊断 → INFO |
| PGM dumps | works | `ML/OVL.PGM`, `ML/LUMA.PGM`, `ML/LVA.PGM`, `ML/LVB.PGM` |
| False colour | **untested** | the guards were fixed but nobody has looked at it |
| Waveform / vectorscope | **untested** | compiled in, never enabled |

## What does not work

- **The official ML menu.** `handle_buttons()` is never called on this port, so
  every upstream `FEATURE_*` key handler, and the menu that owns them, is dead
  code. Steps 76 and 91 tried a bridge; step 91 brought back **ERR 70** and it
  was disabled. The narrow version (TRASH to open, `handle_ml_menu_keys` only)
  is designed but not built.
- **Modules.** `.mo` loading is not ported.
- **Raw video, dual-ISO, shutter half-press.** `Release` / `shoot_task` are
  unported; the camera can be operated, but ML cannot fire the shutter.
- **The dedicated compositor layer.** `CONFIG_COMPOSITOR_DEDICATED_LAYER` is
  off, so Canon and ML paint into the same RGBA surface and whoever writes last
  wins. That is the residual flicker. The fix needs an Ximr context for this
  body.
- **SD read speed.** Write is measured at ~57 MB/s; read reports 0.0, which is
  a bug in the benchmark's buffer, not the card.

## Known rough edges

- **Overlay latency.** The frame is read through the uncached view (~280000
  uncached reads per pass, roughly half a second). The cached alias is not
  trusted: the step 125 self-check ran at boot on two empty buffers, which is
  not a measurement. `AUDIT.TXT` carries `perf refresh/zebra/draw` in ms per
  5 s window, so the next optimisation attacks the stage that actually costs.
- **Alignment.** The LV buffer's content ends at ~404 of 480 rows, and how the
  display controller maps that onto the panel is not documented. The transform
  uses the measured height plus a 16-row bias; 功能 → 对齐 / 缩放 trim it live.
  `lv_content_h` reads 0 when the measurement refuses to guess - which is what
  it did on the 21:39 card, because only the top 10% of that buffer held a
  picture.
- **`YUV422_LV_BUFFER_1..3` in `consts.h` are wrong** (the file says so itself -
  copied from the 750D). Nothing reads them on DIGIC 6, but do not trust them.
- **`DISPLAY_IS_ON` (0x58f4) reads 0 on this body.** It is a constant copied
  from another camera; code that gates on it silently does nothing.

## The frame pointer is a reading, not a latch (step 127)

`DispVCtrl+0x78` is "CurrentImgAddr" in the ROM's own symbol table, and Canon
rotates a ring of 1080p buffers behind it. Steps 120-126 each published a
*snapshot* of that field, so the overlays were correct for one frame and wrong
for the next two; and the snapshot was chosen by a score that preferred the
cleanest candidate, which is always the buffer that was never written - the
`0xAA` fill pattern has no horizontal detail and scores zero.

The 21:39 card is the proof: `ML/LUMA.PGM` is `170` (`0xAA`) from row 25 down,
and `hist_peak` in `OVL.TXT` is `85`, i.e. `170/2`. The histogram's brightest
bin was the fill byte.

Three rules now:

1. read `+0x78` on every call; the snapshot is only a fallback;
2. reject a candidate whose words are four identical fill bytes
   (`lvp_filler_pm`), and rank picture-first, then alive, then clean;
3. dump all four scored candidates, not two.

## One power-on produces everything (no key presses)

Four seconds after boot, and again eight seconds later, the parked task writes:

| File | What it answers |
|---|---|
| `ML/AUDIT.TXT`, `ML/AUDIT2.TXT` | per-candidate address, noise, liveness, filler; the winner; follow flag; content height; feature switches; stage timings |
| `ML/LVA..LVD.PGM` | the four candidates, at the pitch the firmware scored them with |
| `ML/LUMA.PGM`, `LUMA2`, `LUMA3` | three frames, for the freeze test |
| `ML/OVL.PGM` | the overlay layer itself |

`tools/replay.py` replays them on a PC: it recomputes the zebra mask from a
threshold, compares it against what was painted, and prints the vertical offset
between the mark centroid and the highlight centroid. Threshold, density and
alignment work then costs no shutter actuations.

## Install

Copy `build/autoexec.bin` to the card root. The 5DS needs the boot flag set the
same way as any other ML card. Nothing is written to the camera's firmware.

## Where the evidence is

`PORTING-NOTES.md` is the log: every step, the numbers that justified it, and
the ones that refuted it. The §11.47-11.52 range covers the LV frame pointer,
the cache attribute, and the two overlays that now work.
