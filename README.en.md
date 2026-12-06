# Magic Lantern for Canon EOS 5Ds — firmware 1.1.4

**English** | [简体中文](README.md) | [Русский](README.ru.md)

A Magic Lantern port for the **Canon EOS 5Ds** (dual DIGIC 6, firmware 1.1.4).
This fork of [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
contains the 5Ds platform directory (`platform/5DS.114`) plus the boot, GUI and
display fixes needed to get ML running on that body.

> **Status (2026-12-06): the camera boots with ML loaded, ML stays alive, and ML
> now draws text and a panel on the rear screen.**
> All 24 feature inits complete, the property system is registered and working,
> ML tasks run, and the body takes pictures, plays back and answers its buttons
> exactly like stock firmware. The full drawing path — indexed buffer →
> `indexed2rgb()` with alpha → Canon's 960×540 RGBA layer — has now been run on
> hardware and the pixels appear over the live Canon UI, with no `XimrExe` call.
> RBF font loading and `bmp_printf` text output are working too.
> **Menu interaction is not there yet**, but display, fonts and layout have all
> been verified on the body.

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
| Menu interaction (open, page, change values) | not yet — next step |
| Diagnosis of liveview, zebra, focus peaking | not yet |
| Large partitions / exFAT | not yet |

## Three faults, three causes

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

## Links

* Upstream: [`reticulatedpines/magiclantern_simplified`](https://github.com/reticulatedpines/magiclantern_simplified)
* Magic Lantern: <https://www.magiclantern.fm/>
* Original upstream README kept as [`README.upstream.md`](README.upstream.md)

## Licence

GPL, same as Magic Lantern. This is not a hacked firmware — ML is an independent
program loaded from the card next to Canon's own software.
