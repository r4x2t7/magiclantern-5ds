# Magic Lantern for the 5DS — experimental build

This is a bring-up port, not a release. It boots, it draws, and four of the
overlays work. Most of Magic Lantern does not, and the parts that do work have
only been tested on one body.

Build tag `s125`. Binary: `build/autoexec.bin`, md5 in `PORTING-NOTES.md`
§11.52.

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

- **Overlay latency.** The LV frame is read through the cache after an explicit
  invalidate (step 125). Before that, ~280000 uncached reads per pass cost about
  half a second. If the body turns out not to alias `0x3F......` onto the same
  RAM as `0x7F......`, the build falls back to the uncached path and the latency
  comes back — `B2.TXT` logs `LV alias` with the measured verdict.
- **Alignment.** The LV buffer's content ends at ~404 of 480 rows, and how the
  display controller maps that onto the panel is not documented. The transform
  uses the measured height plus a 16-row bias; 功能 → 对齐 / 缩放 trim it live.
- **`YUV422_LV_BUFFER_1..3` in `consts.h` are wrong** (the file says so itself -
  copied from the 750D). Nothing reads them on DIGIC 6, but do not trust them.
- **`DISPLAY_IS_ON` (0x58f4) reads 0 on this body.** It is a constant copied
  from another camera; code that gates on it silently does nothing.

## Install

Copy `build/autoexec.bin` to the card root. The 5DS needs the boot flag set the
same way as any other ML card. Nothing is written to the camera's firmware.

## Where the evidence is

`PORTING-NOTES.md` is the log: every step, the numbers that justified it, and
the ones that refuted it. The §11.47-11.52 range covers the LV frame pointer,
the cache attribute, and the two overlays that now work.
