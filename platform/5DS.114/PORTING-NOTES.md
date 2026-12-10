# EOS 5Ds (firmware 1.1.4) — port bring-up notes

Status as of 2026-12-06: **the body boots with ML loaded and ML stays alive**,
all 24 feature inits complete, the property system works, the display layer has
been located on hardware and pixels written into it are visible on the rear
screen. The ML menu / GUI tasks are still disabled, so there is no ML UI yet.

Target: Canon EOS 5Ds, firmware 1.1.4, dual DIGIC 6. ROM dump used for
everything below: 32 MB at `0xFE000000`.

---

## 1. Verified addresses

These were read out of **this ROM's own disassembly**, not carried over from
another port. `platform/5DS.114/stubs.S` has the details next to each entry.

| Symbol | Address | How it was confirmed |
|---|---|---|
| `gui_main_struct` | **0x4B80** | Canon's GUI main task `0xFE12B1F0` loads it into `r4` and then uses `[r4+0x30]` as `msg_queue`, `[r4+0x0C]` as `counter` — the same offsets as ML's struct. `GUI_Initialize` (`0xFE12B2AC`) stores `msg_queue_create("GuiMainQueue", 0x400)` into `[r4+0x30]`. |
| `GUI_Control` | **0xFE12B396** | The function that references the `"GUI_Control"` debug string. It prints `GUI_Control(...)` through `DryosDebugMsg` and then tail-calls `0xFE12B188`, which writes a 16-byte event into a ring buffer at `0x1C7F0` (indexed by `[gui_main_struct+0x28]`, modulo `0x401`) and posts `[gui_main_struct+0x30]`. |
| `_rgb_vram_info` | **0xDB5C** | Base `0xDB54` occurs exactly eight times in the ROM, all inside the screen module at `0xFE45Bxxx..0xFE45Dxxx`; `+8` / `+0xC` is the `rgb` / `bmp` split used by 5D4 and 7D2. Confirmed at runtime, see §3. |

Runtime values printed from the card log at t ≈ 25 s:

```
rgb_ptr  = 0x034C6100      signature = 0x5652414D ("MARV")
bitmap   = 0x032CBD00      width     = 960      height = 540
```

`0x034C6100 - 0x032CBD00 = 0x1FA400 = 960*540*4`, i.e. the described surface
and its MARV header are contiguous: the layer is a **960×540 RGBA8888 plane**.
This matches `FEATURE_VRAM_RGBA` in `src/bmp.h` (`BMPPITCH 960`,
`BMP_VRAM_SIZE 960*540`) with no changes needed.

**Still unverified / still 5D4 values** — every one of these appears zero times
in this ROM and must not be called before it is re-derived:

`gui_task_list 0xFCFC`, `XIMR_CONTEXT 0x4d1fc`, `XimrExe 0xFE1FD630`,
`dialog_redraw 0xFE4C4C30`. Note that `XimrExe` turns out **not** to be needed
for the OSD to update (§3).

---

## 2. Root causes found on hardware

### 2.1 Err 70 at boot — CPU spinning inside the init task

`platform_post_init()` probed the GUI layer with bounded busy-waits
(`boot_busy_ms`). On this body both probes return NULL in the first
milliseconds, so the loops ran their full budgets and spun on the CPU for about
four seconds (`4×150 + 10×150 + 20×50 ms`) while Canon was still initialising.
Canon's guard timer fires, Err 70 is raised, the body shuts down. ML itself was
never the problem, which is why this looked like a boot-loader fault for hours.

Fix: `CONFIG_BRINGUP_VRAM_NO_WAIT` (skip the poll entirely) plus registering a
single `msleep(100)` when a test of the sleep itself is wanted
(`CONFIG_BRINGUP_VRAM_MSLEEP`). A `msleep` is a syscall that yields; a busy
loop starves Canon's own init.

### 2.2 Black screen — a property handler injected a fake key into the wrong struct

`src/zebra.c`'s `PROP_LV_OUTPUT_TYPE` handler calls `redraw()`, which is
`fake_simple_button(MLEV_REDRAW)` — it posts an event into Canon's GUI queue
through `gui_main_struct` and `gui_task_list`. Both were 5D4 copies (`0x4BD0`,
`0xFCFC`) and both are absent from this ROM, so the instant an LV output
property arrived, Canon's PropMgr wrote into unrelated memory and died. The
body then black-screened with ML still running and still logging.

Fix: `CONFIG_BRINGUP_NO_REDRAW_FROM_PROP`. The corrected `0x4B80` /
`0xFE12B396` are in place, but injection stays off until the event code is
verified — see §4.

### 2.3 Err 70, second form — SD card I/O during Canon's boot window

`module_load_task()` starts with the heaviest card traffic in the port:
`FIO_GetFileSize("ML/MODULES/LOADING.LCK")`, a `FIO_CreateFile` + write +
close, then `_module_load_all(0)`'s directory scan, all through ML's own FIO
hooks, all inside Canon's initialisation window. That alone is enough to raise
Err 70.

The same thing happens with the boot log if it is flushed too often: the log
lock is held for the whole write, property handlers run in Canon's PropMgr
task, so a busy log turns into blocking SD transactions on Canon's threads.

**Rule for this port: no SD card I/O while Canon is still booting.** Module
scanning is deferred by `CONFIG_BRINGUP_DEFER_MODULE_LOAD`
(`CONFIG_BRINGUP_MODULE_LOAD_DELAY_MS 20000`), the log is flushed at most once
per 250 ms, and only one file is written.

### 2.4 Not a bug, but worth recording

`FIO_CreateFile()` on this port does **not** truncate an existing name — it
appends another directory entry with the same name. Four `B2.TXT` entries
accumulated on the card, reads landed on stale ones, and several test runs
looked like they had produced no log at all. `boot_log_flush_to()` now deletes
the name in a loop before creating it.

### 2.5 Three duds in a row hid the task override

Every build from step 55 to 61 pressed MENU and got Canon's menu, with normal
keys and no ML at all. The card log finally said what that meant: not one
`T saw` line, ever — the override table had never been searched.

1. **`task_dispatch_hook = my_task_dispatch_hook` was commented out** in
   `src/init.c`. It had been disabled early, when the body died as DryOS started
   switching tasks, on the suspicion that `0x46EC` was the wrong global or that
   `struct task` was laid out differently. Disassembly of the scheduler at
   `0xFEE9E082` settles both: `ldr r3,[0x46EC]; cbz r3; movs r0,#8;
   ldr r1,[current_task]; mov r2,next; blx r3` — the hook is NULL by default and
   the arguments are `(context, prev, next)` — and the next instruction,
   `add.w r0,r4,#0x50`, proves `next+0x50 == ->context`, i.e. `CONFIG_TASK_STRUCT_V2`
   with `entry` at `+0x0c`.
2. **The hook's own front gate never opened**: `if (context->pc != task_trampoline)
   return;`, and `task_trampoline` is `stubs.S` `THUMB_FN(0x80001724, ...)`,
   commented "5D4.133, placeholder". It now compares against the previous task
   instead, which needs no address.
3. **The evidence was being overwritten**: `property.c` logged every property
   notification, tens per second, into a 16 KB ring, so the boot lines were
   rotated out before anyone read them. That trace is behind
   `CONFIG_BRINGUP_PROP_TRACE`, off by default.

With all three fixed the menu appeared on the next press. Two related traps, both
already handled: `boot_log()` rewrites `B2.TXT` every 250 ms and the hook runs in
the scheduler, where that deadlocks — the hook now only fills an in-RAM array
that ML's own task dumps afterwards; and the earlier attempt to swap entry 0 of
Canon's seven-pointer GUI table (`0xFE743808`) could never work, because DIGIC 6
can only patch RAM, and `gui_main_task` copies that table to its own stack on the
first instruction anyway.

---

## 3. Display: pixels are live without XimrExe

With the pointer confirmed, a build painted two opaque blocks straight into
`rgb_vram_info->bitmap_data`, with no Ximr call, no `refresh_yuv_from_rgb()` and
no ML drawing code:

* block A at `x = 0..199` painted `0xFFFF0000`
* block B at `x = 220..419` painted `0xFF00FF00`

Both appeared on the rear screen, **A narrower than B**. That is exactly the
crop predicted by `src/bmp.h`: the visible region is 720×480 inside the 960×540
surface, i.e. it starts at `x = 120` (`BMP_W_MINUS -120`) and `y = 30`
(`BMP_H_MINUS -30`). Block A loses its first 120 columns, block B does not.

Consequences:

1. The layer is composited by the body on its own; **`XimrExe` is not needed**
   to make ML drawing visible, so the missing 5D4 address can be dropped.
2. The `BMP_W_MINUS/-120`, `BMP_H_MINUS/-30` crop in `src/bmp.h` is correct for
   5DS and can stay.
3. Drawing must happen after Canon has filled `_rgb_vram_info` (t > ~10 s),
   not in `platform_post_init()`.

### 3.1 The whole ML path, end to end

Step 35 ran ML's own half of the same pipeline rather than raw pixels:

```
bmp_vram()  ->  indexed buffer (960x540, 1 byte/pixel)
            ->  refresh_yuv_from_rgb(): BMP_VRAM_SIZE x indexed2rgb() with alpha
            ->  rgb_vram_info->bitmap_data
```

with `CONFIG_VRAM_REFRESH_NO_XIMR` dropping only the `XimrExe` trigger. The test
painted a 400×60 bar at ML coordinates (0,0) — left half `COLOR_RED`, right half
`COLOR_WHITE` — called the refresh directly, and read the RGBA words back out of
the surface. On the body the bar appeared in the expected place, red left and
white right, over Canon's untouched shooting screen
(`screenshots/5ds-rgb-path-2026-12-06.jpg`). Three things follow:

* the conversion loop, its alpha handling and the `BMPPITCH = 960` mapping are
  all correct on this body;
* the channel order matches `indexed2rgbLUT` without modification;
* `redraw_task` can be released, which step 35 does.

`rgb_vram_info` is not initialised at boot any more. `refresh_yuv_from_rgb()`
calls `rgb_vram_preinit()` itself whenever the pointer is still NULL, so the
"Canon has not filled the global yet" race disappears instead of being slept
through.

### 3.2 Text: the fonts load, but only after closing a DMA-allocator gap

With pixels proven, the next layer is text, and text needs fonts. This body is
`CONFIG_NO_BFNT`, so every glyph comes from RBF files on the card, loaded by
`_load_fonts()` — which had never once succeeded here, because
`CONFIG_BRINGUP_NO_CARD_EARLY` deferred it and nothing re-ran it. Running it
again after the card opened was necessary but not sufficient:

```
04q fio_malloc NULL
04n read   = 0x00000000
04n magic1 = 0x00000000
```

`fio_malloc()` expands to `__mem_malloc(len, MEM_TEMPORARY | MEM_DMA)`, and
`search_for_allocator()` only accepts a pool that provides `malloc_dma`. On this
body the three pools that do — `shoot_malloc`, `srm_malloc` and
`AllocateMemory` — all fail the free-space test because
`CONFIG_MEMINFO_STUBS_UNVERIFIED` makes their pool queries return zero. ML's own
pool (the one with 688 KB free, logged as `04c0 malloc pool free`) has no
`malloc_dma` at all. Net effect: **every `MEM_DMA` request on 5DS returns
NULL**, and the font reader never gets its staging buffer.

Step 40 works around it inside `font_read()`: when `fio_malloc()` fails, read
straight into the cached destination with `_FIO_ReadFile()`, and wrap the
transfer in `dcache_clean_inval_range()` (clean+invalidate by MVA,
`mcr p15,0,<addr>,c7,c14,1`, 32-byte lines) so the CPU does not keep hitting
lines that hold pre-transfer data. The card log marks this path
`04r direct dma read`; a font that loaded prints `04o loaded <height>`.

On the body `ML/FONTS/{term12,term20,argnor23,argnor28,argnor32}.RBF` then load,
`bmp_printf()` renders, and the first UI is visible
(`screenshots/5ds-hud-panel-2026-12-06.jpg`).

The workaround is not the real fix. The same gap reaches `beep()`'s WAV buffers
and the video bulk-transfer buffer, so the allocator has to be completed
eventually — either give ML's pool a DMA path, or re-derive
`GetMemoryInformation` so `shoot_malloc` reports usable space.

Two smaller traps on the way, worth knowing:

* `font_by_name()` builds `ML/FONTS/%s.RBF` with an upper-case extension while
  `data/fonts` ships lower-case names. It now tries both, and logs the path it
  used, so a future "font is right there but does not load" is one log line
  instead of a screen.
* the display test function was originally compiled out by the same switch that
  disabled the test *bar*, so turning the bar off also disabled the UI code and
  the body drew nothing at all. The bar now has its own switch
  (`CONFIG_BRINGUP_BAR_TEST`).

### 3.3 Presenting is a separate call: `0xFE45CF58`

For a while the port had a correct picture that nobody could see. A card drawn
into the indexed buffer converted cleanly into `bitmap_data`, the RGBA words were
still there ten seconds later, Canon never overwrote them — and the screen kept
showing Canon. Sparse drawings from earlier steps *did* show up, which was the
clue: those appeared only when Canon happened to redraw for its own reasons.

Reading the screen module at `0xFE45Bxxx..0xFE45D5xx` gives the rule. The OSD
present routine is a real function at **`0xFE45CF58`**, and it works on the
globals at `0xDB54`:

| Offset | Symbol | Meaning |
|---|---|---|
| +0x08 | `0xDB5C` | source MARV (the layer we paint) |
| +0x0C | `0xDB60` | presented buffer A |
| +0x10 | `0xDB64` | presented buffer B |
| +0x14 | `0xDB68` | which buffer is current |
| +0x1C | `0xDB70` | pending flag — the routine returns immediately when 0 |
| +0x48 | `0xDB9C` | one-shot init marker |

```c
if (!g[7]) return;
if (!g[0x12]) { /* init once */ g[0x12] = 1; }
fe29adb6(GFX_CTX, g[5]);      // select the presented vram
fe268b14(GFX_CTX);            // this body's XimrExe - it rebuilds our layer
fe594a9e(g[5], 0);            // submit
g[5] = (g[5] == g[3]) ? g[4] : g[3];   // swap the double buffer
g[7] = 0;
```

So writing the surface is only half the job. `src/bmp.c` now has
`osd_present()`, which cleans the surface out of the D-cache, raises `g[7]` and
calls **`0xFE45CF59`** (the Thumb-bit form), and `refresh_yuv_from_rgb()` ends
with it — every ML draw is presented.

Confirmed on hardware: painting the whole surface red and calling the routine
turned the screen red on the first attempt (step 46), then Canon recomposited its
own UI a few seconds later, because its composite does not contain our MARV.
`osd_present_keepalive` in `bmp.c` re-presents from `refresh_yuv_from_rgb_task`
twice a second while set, which is the cheap way to stay on top: `XimrExe`
rebuilds the layer from our surface, so no 518k-pixel convert is involved.

The final design should not need the keepalive for long — presenting after every
Canon-driven redraw (the property handler) is the correct trigger.

### 3.4 Erasing needs a copy, not a transparent pixel

With presenting working, a card could be drawn and seen — and then could not be
removed. Drawing it again in `COLOR_TRANSPARENT_BLACK` did nothing, and the card
stayed on screen for the rest of the session. The log said it plainly:

```
PA left px  = 0            the indexed buffer really is transparent
PA rgba ctr = 0xFF292929   but the surface still holds the card colour
```

`refresh_yuv_from_rgb()` **skips** fully transparent pixels instead of writing
them. That is the right rule for a 5D4, where Canon has already painted its own
UI into the same surface and skipping is exactly what transparency means. This
body has only one 960×540 MARV, so the same rule writes nothing at all: the card
is still in memory, and the present loop hands it to the display again two
seconds later.

So ML keeps the other half of layer ownership in `src/bmp.c`:

* `toast_backup_save()` copies the rectangle it is about to cover before drawing
  it (per-row `dcache_inval_range` first — Canon draws this surface from its own
  core, so the copy must come from memory, not from this core's cache line);
* `toast_backup_restore()` writes that copy back, and a present makes it live.

121 KB of heap for the card, no dependency on how the compositor treats alpha,
and it is the primitive a menu needs for open and close. Verified pixel for
pixel: the surface went Canon `0xFFF0F0F0` → card `0xFF292929` → Canon
`0xFFF0F0F0`, and the screen followed both transitions.

---

### 3.5 Input: the key codes were already right

Input was sampled, not taken over. ML's own path replaces Canon's GUI task and
dispatches through `GMT_FUNCTABLE`; both are still 5D4 values and driving them is
what killed PropMgr earlier. Instead the redraw task watches the request ring
that `GUI_Control` (`0xFE12B396`) fills through `0xFE12B188`: 16-byte `struct
event` records at `0x1C7F0`, 1025 of them, write index at
`[gui_main_struct+0x28]` (`gui_main_struct` = `0x4B80`), and the entry is written
under the **old** index before that index is incremented — so the slots that
appeared since the last sample are `last .. idx-1`.

Two mistakes made that ring look empty at first, and both were in the recorder:

* it is never quiet. A `type=2 param=0x37` heartbeat goes in about forty times a
  second; logged, it used up the whole budget within a second of the gate opening;
* `boot_log`'s buffer is an 8 KB ring that drops its older half when it fills.
  Five log lines per event produced ~17 KB, so the first presses were overwritten
  before they could be read — the surviving sequence numbers started at `0x5C`.

Once the noise is filtered and the buffer fits the run, each press is a clean
burst in the log:

```
0x54 -> code -> 0x11 -> 0x0F
```

and the codes are exactly `gui.h`'s:

| key | code | note |
|-----|------|------|
| MENU | `0x06` | |
| INFO | `0x07` | |
| Q | `0x1D` | |
| SET | `0x04` press, `0x05` release | |

The table had been copied from the 5D4 and was assumed; it is now measured. The
`event` `obj` field is 1 on these button entries, and `type=1` entries (param
`0x00/0x01/0x02/0x0B/0x0C`) are GUI state changes, not keys.

`GUI_Control` also takes the same ring, so *presenting a keystroke does not
consume it*: Canon's own handler still receives every event, which is why the
verification build could watch keys while Canon's menus kept working.

### 3.6 A menu is a screen, not a card: three faults behind "it never opened"

The first interactive build produced a screen that looked like a panel but was
in fact the step 53 key echo box, and the card log said why before any guessing
was needed:

    P5 no backup buffer

**The buffer.** 600x200 at four bytes a pixel is 480 KB. The DryOS `malloc`
pool on this body is about 800 KB in total, with 384 KB of it promised to
mem.c's own allocator entry, so `malloc` refused; `mp_save()` returned 0 and
nothing was drawn. The backup now comes from `_AllocateMemory()` — the same
pool the 518 KB VRAM mirror is taken from, which is the one allocator on this
body that demonstrably hands out megabytes — and asks for the whole screen
first (960x540 = 2 MB), falling back to 340 and then 220 rows and logging what
it got.

**The size.** A 600x200 card on top of Canon's menu means two interfaces talk
at once and neither is readable, which is exactly what the photograph showed.
A menu in ML is a screen: it is painted over the visible area (720x480 of a
960x540 layer, see 3.7) and given back on close. Since the surface is one shared
MARV, "given back" has to be literal — every pixel of it is saved before the
first stroke.

**The erase.** Closing restored the saved pixels, but the menu's glyphs were
still in the indexed buffer, and `refresh_yuv_from_rgb()` converts that buffer
into the surface on every call. The text therefore came back immediately after
every close. Closing now clears the indexed region first, then restores, then
presents: the indexed buffer is ML's intentions, the copy is Canon's pixels,
and both have to be reset for the screen to be Canon's again.

**Repaint vs. re-present.** Step 47 assumed the keepalive could hold a layer on
top by presenting it again. That holds for a small card, and it does not hold
for a full screen: when Canon draws its own menu it does not merely cover our
layer, it writes over the very pixels our layer points at, so presenting again
shows Canon's paint. While the menu is open the keepalive therefore compares
four background pixels against what the last draw left there, and redraws the
whole screen when they moved. Ten checks a second, redraw only when needed.

**Colours written two ways.** The background goes into the surface directly
(`bmp_fill()` clamps one pixel short of the right and bottom edges, and a 1 px
sliver of Canon's menu along the edge reads as a bug), while text still goes
through `bmp_printf()` into the indexed buffer and is converted on top. The
conversion skips transparent pixels, so the two do not fight: the direct fill
is the floor, the glyphs are laid over it.

**Canon still receives MENU** (at this step), because the ring is sampled and not
consumed, so its own menu opens underneath. That is why the ML screen has to be
opaque. Step 62 then took the key properly — the GUI task override had never been
installed, see 2.5 — so from that build on MENU opens only the ML screen and the
opacity stops being a workaround.

### 3.7 The panel shows 720x480 of a 960x540 layer

Step 62 produced the first menu that appeared at all — and it was cut: only the
tail of every label was readable (`est` of "Display test", `es` of "Key codes"),
the header was a sliver along the top edge, and the footer line was clipped by
the bottom. The menu was not mispositioned; it was drawn outside the region the
compositor displays.

The layer really is 960x540 — `MARV.width/height` reports `0x3C0/0x21C`, and a
full 518400-pixel write blanks the whole screen. But what reaches the panel is a
720x480 window sitting at surface offset (+120, +30), which is exactly
`-BMP_W_MINUS, -BMP_H_MINUS` from `src/bmp.h`:

    #define BMP_W_MINUS -120      // "you can go at most 30 lines and
    #define BMP_H_MINUS  -30      //  120 columns back"
    #define BMP_HDMI_OFFSET ((-BMP_H_MINUS)*BMPPITCH + (-BMP_W_MINUS))  // 28920

So ML's `(0,0)` *is* the visible top-left corner, `bmp_vram()` is the indexed
buffer plus 28920 bytes, and a bmp coordinate `x` lands on surface column
`x + 120`. Filling "the whole screen" at bmp `-120..840` therefore still filled
the visible area by accident — that is why the grey background reached the edges
and the text did not.

The photograph confirmed it to the pixel after scaling the LCD to 810x540
(810 px = 720 bmp columns, 540 px = 480 bmp rows, so 1.125 px per bmp unit):

| drawn at bmp y | predicted view y | seen |
|---|---|---|
| item 0 value, 56 | 63 | ~65 |
| item 1 value, 100 | 112 | ~110 |
| item 2 value, 144 | 162 | ~166 |
| item 3 value, 188 | 212 | ~210 |
| footer, 470 | 529 (clipped at 540) | clipped |
| header, -20 | -22 (only the bottom 10 px) | sliver |

The menu region is therefore `mp_sx = 120, mp_sy = 30, mp_w = 720, mp_h = 480`,
which makes `mp_bx()`/`mp_by()` return 0 and turns every layout coordinate into a
plain screen coordinate. Two consequences worth remembering:

* the backup buffer is 1.3 MB instead of 2 MB, which helps `_AllocateMemory()`;
* a layout written for 960 px does not simply shrink — the footer's left text ran
  from 26 to ~576 and the right-hand "last key" label starts at `bw-190`, so on
  720 px those two overlapped and the foot line had to be shortened, not moved.

**Verified on hardware**, 2026-12-06 20:44 (`screenshots/5ds-menu-first-working-2026-12-06.jpg`):
the title row, all four items, the selection note and the foot line sit inside the
panel with margins on every side, and the card log shows `P7 restored = 1` on each
close — so Q returns Canon's pixels every time.

---

### 3.8 Who owns the MENU button: ML does not take it

Steps 62-63 opened the ML menu on MENU and swallowed the event. That made the
two menus mutually exclusive — one press can only reach one of them — so the
body lost its own settings screen for as long as ML was loaded. This is not a
design decision that had to be invented: upstream ML answers it in `src/menu.c`.

**The trigger is the erase key, and only when Canon's GUI is idle.**

```c
if (event->param == BGMT_TRASH || ...)
    if (gui_state == GUISTATE_IDLE || (gui_menu_shown() && ...))
    {
        give_semaphore( gui_sem );   // toggles the ML menu task
        return 0;                    // consumed: Canon never sees it
    }
```

`gui_state == GUISTATE_IDLE` is the whole guard. In playback (GUISTATE_PLAYMENU)
and inside Canon's menu (GUISTATE_MENUDISP) the same key keeps its Canon meaning,
so erasing a photo still works. `BGMT_TRASH` is `0xD` in
`platform/5DS.114/gui.h`, from the same 5D4-derived table that step 55 measured
four codes against and found correct.

**While the menu is up, MENU closes it** — `handle_ml_menu_keys()`, `case
BGMT_MENU` → `give_semaphore(gui_sem)` after leaving any submenu or edit mode.
So the key that would open Canon's menu becomes "leave ML's menu", and the two
screens never appear at once. Half-shutter also closes it (`BGMT_PRESS_HALFSHUTTER`
→ `give_semaphore`), so focusing is never blocked by the menu.

**Canon's own drawing is suppressed, not fought.** `menu_open()` calls
`piggyback_canon_menu()`, which does `SetGUIRequestMode(GUIMODE_ML_MENU)` (and
`bmp_off()` in liveview, "mask out the underlying Canon menu :)"); `menu_close()`
calls `close_canon_menu()` → `SetGUIRequestMode(0)`. On this port that call is
still the 5D4-derived stub at `0xFE480074` and `GUIMODE_ML_MENU` is
`lv ? 0x48 : GUIMODE_PLAY`, so it is **not used yet** — the keepalive repaint
(3.6) does the same job from the other side: it compares four background pixels
and redraws when Canon has painted over us. Switching to `SetGUIRequestMode` is
the cleaner version once those two values are verified here.

**What step 64 changed.** `bringup_menu_demo_key()` now mirrors that split:
TRASH (`0xD`) opens the menu when `gui_state == GUISTATE_IDLE`, MENU/TRASH/Q
close it, half-shutter closes it and still reaches Canon, SET and INFO are only
claimed while it is open, and everything else falls through untouched. The raw
code of every press is appended to a RAM ring from the hook and written out by
ML's own task later (`PB key` lines, see 2.5 for why not from the hook), and a
TRASH press also logs `GB trash st` / `GB trash gm` — `gui_state` and
`CURRENT_GUI_MODE` — because the guard is only as good as those two numbers on
this body.

---

## 4. Open items

* Release the GUI / menu / liveview tasks. The render pipeline is live
  (`redraw_task` enabled) and `rgb_vram_info` self-initialises, so this is now
  ordinary UI work.
* `PROP_LV_OUTPUT_TYPE` injection: retry only after `MLEV_REDRAW`'s event code
  and `gui_main_struct+0x30` are both validated at runtime (the queue is 0 until
  `GUI_Initialize` runs, so a NULL-queue guard is required regardless).
* Re-derive `gui_task_list`, `dialog_redraw` from this ROM (`XIMR_CONTEXT` and
  `XimrExe` are no longer needed at all).
* `DISPLAY_IS_ON` is still `*(int *)0x58f4`, a 5D4 leftover; step 35 logs it as
  `P7 disp_on` and it must be re-derived before the refresh can be gated on it.
* **Allocator**: `MEM_DMA` requests have no pool on this body (see 3.2), worked
  around only inside `font_read()`. `beep`'s WAV buffers and the bulk-transfer
  buffer will fail the same way. Either add a DMA path to ML's pool or re-derive
  `GetMemoryInformation`.
* **UI layout**: the 300×150 panel at (16,306) covers Canon's mode / quality
  indicators in P mode, and ML's own module-loading notice prints at the bottom
  edge on top of `Q CLOSE`. The layout needs a home that does not fight the
  stock screen — a narrow strip, or a panel only while the menu is open.
* Large partitions / exFAT, once the UI is up.

---

## 5. Bring-up switches

All of them live in `platform/5DS.114/features.h` with the evidence for the
current setting written above each `#define`. Summary:

| Switch | Present setting | Meaning |
|---|---|---|
| `CONFIG_BRINGUP_VRAM_NO_WAIT` | on | no GUI poll in `platform_post_init()` — the Err 70 fix |
| `CONFIG_BRINGUP_VRAM_MSLEEP` | on | one `msleep(100)` where the poll used to be |
| `CONFIG_BRINGUP_VRAM_PROBE` | on | read-only probe of the MARV at t≈25 s |
| `CONFIG_BRINGUP_VRAM_DRAW_TEST` | off | paint two raw blocks (step 34; superseded) |
| `CONFIG_BRINGUP_VRAM_REFRESH_TEST` | on | run the display test function at t≈25 s |
| `CONFIG_BRINGUP_BAR_TEST` | off | the red/white bar inside that function (step 35 evidence) |
| `CONFIG_BRINGUP_HUD_DEMO` | on | HUD + 300×150 panel, the first UI |
| `CONFIG_BRINGUP_LATE_FONTS` | on | `_load_fonts()` right after the card opens |
| `CONFIG_VRAM_REFRESH_SKIP` | off | used to stop the whole refresh |
| `CONFIG_VRAM_REFRESH_NO_XIMR` | on | refresh runs, only the 5D4 `XimrExe` call is dropped |
| `CONFIG_BRINGUP_NO_REDRAW_FROM_PROP` | on | no fake key from property handlers |
| `CONFIG_BRINGUP_DEFER_MODULE_LOAD` | on | card scan waits 20 s |
| `CONFIG_PARK_INIT_TASK_RETURN` | on | park after Canon's init_task returns |
| `CONFIG_BRINGUP_SKIP_CONSOLE_TASK` etc. | off | task bisect helpers |
| `CONFIG_BRINGUP_INIT_SKIP` | `"|"` | init bisect helper, empty = run all |
| `CONFIG_BRINGUP_INIT_TASK_*`, `STEAL_ONLY`, `NO_PASSTHROUGH_PATCHES` | off | boot-layer bisect helpers used earlier |

## 6. Build

```
export PATH="/c/Users/jw/arm-toolchain/shim:/c/msys64/usr/bin:$PATH"
make ARM_BINPATH=/c/Users/jw/arm-toolchain/bin build/autoexec.bin
```

The produced `autoexec.bin` must have an XOR checksum of 0 over the whole file
and a valid footer; the port truncates the first 512 bytes of the first
firmware block into the footer. Check with:

```
python -c "d=open('build/autoexec.bin','rb').read();x=0
for b in d: x^=b
print(len(d), hex(x))"
```

## 7. Boot log

`src/init.c` writes an in-RAM boot log and flushes it to `B2.TXT` in the card
root, at most once per 250 ms, starting right after `_mem_init`. Markers are
two-character tags followed by a payload:

| Tag | Meaning |
|---|---|
| `01`..`09` | loader / memory / patch stages |
| `07ok` / `07skip` | a feature init returned / was skipped |
| `0TC` / `0TR` | `task_create()` name / returned id |
| `0MM` | module-load deferral |
| `0P` / `0Q` | property notification / handler entry+exit trace |
| `0H alive` | heartbeat, every 5 s |
| `P5` / `P6` | display probe / draw test |

## 8. Step 67 - hooks for the next porting wave (camera on charge)

Commit `92bee4d`. Four hook families prepared, all behind the rule "default
build behaves exactly like the last verified one". The two switches are OFF.

### 8.1 `prop_request_change` - the exposure-control address, found

`CONFIG_PROP_REQUEST_CHANGE` was undefined because its stub was unknown. It is
now a real address and always present in `stubs.S`:

    THUMB_FN(0xFE465CE2, _prop_request_change)

Evidence, all from the ROM's own text:
- `0xFE465D12` does `adr r0, 0xFE465F80 @ "pRequestChange"` then calls the
  DryosDebugMsg assert helper `0xFE54D084`. That code sits in the entry at
  `0xFE465CE2`, in the same PropertyMgr module as `prop_register_slave`
  (`0xFE465C12`) and `_prop_cleanup` (`0xFE4661F4`).
- The signature matches ML's `prop_request_change(property, value, len)`:
  r0=id, r1=value pointer, r2=len; it allocates len+12, stores r0/r2 in the
  header with `strd r7,r5,[r4,#4]`, memcpy()s the value in, and posts via
  `0xFE465A94`.
- No direct BL caller exists: Canon dispatches it through a function table.
  The assertion string plus the signature make the address unambiguous.

Enabling it is a two-switch affair. The stub is always linked; the family of
features that *call* it (`all_features.h`, `shoot.c`, `focus.c`, ...) is only
compiled when `CONFIG_BRINGUP_PROP_WRITE` is defined, which in turn defines
`CONFIG_PROP_REQUEST_CHANGE`. Default: neither defined, no property is written.

### 8.2 LV overlays - code present, gate was the task whitelist

`zebra.o`, `histogram.o`, `falsecolor.o`, `vectorscope.o` are all in the
firmware (cropmarks is included by `zebra.c`, waveform lives there too). What
kept them dark was never missing code: it was the LV frame pointer (now
`DispVCtrl+0x78`, step 66) and `livev_hiprio_task` / `livev_loprio_task` not
being in `ml_task_wanted()`'s `keep[]`.

`get_yuv422buffer()` takes the `CONFIG_DIGIC_678X` branch and returns
`CACHEABLE(YUV422_LV_BUFFER_DISPLAY_ADDR)` directly, which step 66 wired to
`*(DISP_VRAM_STRUCT_PTR + 0x78/4)`. So the pointer chain is complete.

`CONFIG_BRINGUP_LV_OVERLAYS` releases the two tasks into `keep[]`. Off by
default; confirm the pointer on hardware first (menu item 3, LV frame).

### 8.3 Scene predicates, live on the Hooks menu page

Page 5 (Hooks) prints a fifth line:

    state <gui_state>  guimode <CURRENT_GUI_MODE>  disp <DISPLAY_IS_ON>  lv <lv>

The erase-key trigger opens the menu only when `gui_state == GUISTATE_IDLE`.
If this value never leaves 0 on the body, the guard has to be rebuilt on
`DISPLAY_IS_ON` / `lv`. All four are read-only and already used elsewhere in
`bmp.c`, so nothing new is touched.

### 8.4 Button / shutter events - already sufficient

`bringup_menu_key_note()` (step 64) records every GUI button into `pkb_codes[]`
and dumps it from ML's parked task. Half-shutter is `BGMT_PRESS_HALFSHUTTER =
0x4e` on this body (same as 5D4/5D3) and is not filtered out, so it is already
captured. No hook was needed here.

### 8.5 Build verification

All three configurations compile clean with XOR=0:
- default (both switches off): 293312 B
- `CONFIG_BRINGUP_PROP_WRITE`: 294080 B
- `CONFIG_BRINGUP_LV_OVERLAYS`: 293312 B (whitelist is a runtime gate)

MD5 is not stable across rebuilds - the firmware embeds a build timestamp -
so the check is local-vs-card after deployment, never across builds.

### 8.6 What is deliberately NOT done

- **EDMAC / RAW / MLV / dual ISO / audio**: on every DIGIC 6 reference port
  (5D4.133, 7D2.112) the EDMAC stubs are commented out / `0x????????`. There
  is no address to add; this remains the last, hardest block.
- **No exposure value is changed by this build.** `prop_request_change` is a
  stub until a switch is explicitly defined and code calls it.

## 9. Step 74 - fix the data, not the drawing (2026-12-07, offline)

Built while the battery was charging.  No camera was available, so this step
is static analysis plus a compile; the hardware verdict is the next card read.

### 9.1 Where step 72 stopped

The last OVL.TXT proved the *draw* pipeline is healthy:

    get_global_draw = 1   should_run = 1
    draw_call = draw_pass = 0x17B   hiprio_beat = 0x17C
    every GD_* clause = 1

The user's three photos (black / white / normal) nevertheless showed the same
frozen histogram, the same green peak, the same centre percentage and no zebra
stripes.  So the gate is open and the brush is moving; what is wrong is the
pixels it reads, plus a second gate that was never instrumented.

### 9.2 Cause 1 - the 0x7F... / 0x3F... LV frame alias

`DispVCtrl+0x78` reads `0x7F424000` / `0x7F81E800` on this body.  Canon writes
the LV frame through that uncached/alias view.  `CACHEABLE()` in
`src/mem_defs.h` is `x & ~0x40000000`, so every generic ML reader turned it
into `0x3F42xxxx` - a different region that never changes.  The diagnostic
page `lvp_draw_hist()` reads the raw pointer and always showed real scene
changes, which is the only data source proven on hardware.

Step 73 patched the final assignment in `get_yuv422_vram()`.  Three readers
were still left, now all routed through `lvp_frame_ptr()`:

- `get_yuv422buffer()` (`CONFIG_DIGIC_678X` branch), and therefore
  `get_lcd_422_buf()` / `get_fastrefresh_422_buf()`;
- `get_spot_motion()`'s `vr1`/`vr2` (`vr1` was already the raw alias, `vr2`
  was not);
- `draw_zebra_and_focus()`'s focus-peak path (behind `FEATURE_FOCUS_PEAK`,
  currently off, patched so enabling it later cannot reintroduce the bug).

`CACHEABLE()` itself is deliberately **not** redefined.  `FIO_ReadFile()`,
`FIO_WriteFile()`, EDMAC and RAW all depend on its current meaning; a
platform-wide override would break card I/O and DMA semantics.  The fix is
surgical, only on LV frame reads.

### 9.3 Cause 2 - `lv_luma_is_accurate()`

In photo mode the official gate is:

    get_expsim() && get_digic_iso_gain_photo() == 1024

`get_digic_iso_gain_photo()` returns 1024 by default (so that half is fine),
but `get_expsim()` reads `_expsim` from `PROP_LIVE_VIEW_VIEWTYPE`.  If it is
0, `draw_zebras()`, the waveform routine, `falsecolor.c` and several
histogram paths all bail out - precisely "no zebra, histogram never changes".
This gate was not in OVL.TXT at all, which is why step 72 could not see it.

`CONFIG_BRINGUP_LUMA_GATE_BYPASS` forces it open for bring-up, and OVL.TXT now
logs `luma_gate`, `luma_official` (the un-bypassed verdict), `iso_gain` and
the existing `expsim` slot, so the real behaviour can be restored from a
measurement instead of a guess.

### 9.4 ROM check - is `PROP_LIVE_VIEW_VIEWTYPE` right on 5DS?

Yes, as far as the firmware is concerned:

- ROM1.BIN contains `SetLvExpSimulationToStorage(%d)`,
  `SetLvExpSimulationToWinSystem(%d)`,
  `PROP_LIVE_VIEW_VIEWTYPE_SELECT: %d -> %d`,
  `PROP_LV_VIEWTYPE_MOVIE is to be abolished`, and
  `DisplayPropertyEvent_Value_LiveViewViewtypeSelect Data(%d)`.
- `0x80000034` occurs 11 times as a literal; the hits at `0xFE9E2A98` /
  `0xFE9E4E3C` sit inside the property table, where the surrounding words are
  a clean run of `0x80000002 .. 0x80000030` property IDs.
- `PROP_LIVE_VIEW_VIEWTYPE_SELECT` has one Thumb ADR reference at
  `0xFE401CE6`, i.e. real code owns the string.

ML already registers the handler (`propvalues.c:83`
`volatile PROP_INT(PROP_LIVE_VIEW_VIEWTYPE, _expsim);` and
`movtweaks.c:697 PROP_HANDLER(PROP_LIVE_VIEW_VIEWTYPE)`).  So neither the ID
nor the handler is the problem: the gate is closed by the body's current
ExpSim state (or by a property notification that never arrived during this
bring-up).  Bypassing it is the correct temporary measure; the permanent fix
is to confirm `_expsim` on hardware, not to change the property ID.

### 9.5 Cause 3 - `magic.cfg` was never loaded

`CONFIG_BRINGUP_NO_CARD_EARLY` compiles `config_load()` out of the boot path
(card I/O inside Canon's startup window = Err 70), and the deferred
`_find_ml_card()` at `tick == 1` never followed up.  `MAGIC.CFG` on the card
contains only `disp.mode.x = 195`, so every boot fell back to the CONFIG_INT
defaults (`global.draw = 3`, `zebra.draw = 1`) - the reported "always on at
power-on".

`CONFIG_BRINGUP_DEFER_CONFIG`:

- calls `config_load()` once, from the parked task after `_load_fonts()`,
  well outside the boot window;
- makes the bring-up toggles set a RAM flag `bringup_config_dirty` only;
  the parked task turns it into the official `config_save()` within 5 s.
  **No GUI hook ever touches the card** - the rule this whole port rests on;
- maps the ON/OFF menu row onto the official Global Draw values `0` / `3`
  (OFF / "ON, all modes") instead of the old `0` / `1`, so `magic.cfg` ends
  up byte-for-byte what a real ML Overlay menu would write.

### 9.6 Immediate visual feedback

`global_draw = 0` parks `livev_hiprio_task` in `while (!zebra_should_run())`,
which never erases the pixels it already drew.  The INFO handler now calls
`clrscr()` before repainting the menu.  On this RGBA port that is safe:
`clrscr()` clears only ML's indexed buffer, and transparent pixels do not
overwrite the RGBA surface during conversion, so Canon's UI survives
(steps 42/47/48 proved the round trip).  `redraw()` is deliberately NOT used -
`CONFIG_BRINGUP_NO_REDRAW_FROM_PROP` exists because injecting GUI events into
Canon's queue killed PropMgr in step 17.

### 9.7 Build

    PATH="/c/Users/jw/arm-toolchain/shim:/c/msys64/usr/bin:$PATH" \
      make -C platform/5DS.114 ARM_BINPATH=/c/Users/jw/arm-toolchain/bin \
      build/autoexec.bin

`EXIT=0`; only the known Makefile target-override and linker RWX warnings.
`build/magiclantern.bin` 315876 B, `autoexec.bin` **319744 B** (step 72 was
319488 B), MD5 `a5708ed76146ae1e0ccb021bbb88f5e7`, whole-file XOR `0x0`.
`xor_chk.py` is a one-shot footer fixup: re-running it on an already-fixed
binary reports "Footer magic error" by design and writes nothing.

New/changed symbols verified present in the ELF: `bringup_config_dirty`,
`lv_luma_is_accurate`, `lvp_frame_ptr`, `lvp_apply_vram`,
`get_lcd_422_buf`, `get_fastrefresh_422_buf`, `bringup_overlay_gates`,
`config_save`, `config_load`, `get_digic_iso_gain_photo`.

### 9.8 What the next hardware run must read

OVL.TXT grew from 32 to 40 slots.  The decisive new lines:

    lv_frame_raw / lv_frame_disp / vram_lv_ptr / lcd_422_ptr /
    fastrefresh_ptr

All five must be the same `0x7F42xxxx` / `0x7F81Exxx` value.  Any `0x3F...`
means `CACHEABLE()` is still in that path.  Then:

    luma_gate = 1, luma_official = 0  -> bypass active, official gate closed
    expsim = 0                        -> confirms why zebra never drew

Behaviour to check on screen: histogram/percentage react to a black vs white
scene, zebra stripes appear, toggling Overlay OFF clears the OSD immediately
(without leaving LV), and after a power cycle the setting stays off.

The three switches in `features.h` are independent
(`CONFIG_BRINGUP_LV_FRAME_ALIAS`, `CONFIG_BRINGUP_LUMA_GATE_BYPASS`,
`CONFIG_BRINGUP_DEFER_CONFIG`) so one card flash can bisect any regression.

### 9.9 Still deliberately not done

- The bring-up menu is still a hand-written 4-row panel.  Bridging it to the
  official `menu_add("Overlay", zebra_menus, ...)` / Global Draw 4-way menu is
  the next structural step; it needs the official GUI event path, which is
  exactly what `CONFIG_BRINGUP_NO_REDRAW_FROM_PROP` is holding back.
- EDMAC / RAW / MLV / dual ISO / audio: unchanged, still the last block.  On
  every DIGIC 6 reference port those stubs are `0x????????`; there is no
  address to add yet.

## 10. Step 75 - why the histogram moved but was still inaccurate (2026-12-07)

### 10.1 What the seven photos actually show

The user photographed the rear LCD in two different modes.  Telling them
apart is essential:

- **Playback / shooting-info screen** (top bar `22:15 RAW+L AIo 1.7GB`, bottom
  row `M 85mm f/1.8 1/60 ISO A500 ...`): centre `0%` / `100%` / `20%` with a
  small square, plus a small **colour RGB histogram at the bottom right**.
  These are **ML overlays** - `get_global_draw()` returns 1 in PLAY_MODE and
  ML keeps drawing there.  Canon never prints a centre percentage.  The three
  values are 0% on a pure black photo, 100% on a pure white photo and 20% on
  a normal (yellow duck) photo: the data path is **alive after step 74**.
- **LiveView, M mode** (grid, `SERVO AF`, `START/STOP`): the large box with
  five vertical grid lines at the top is **Canon's own live histogram**, not
  ML.  This is the ground truth the user found: pure black puts the peak at
  the far left, pure white at the far right, a normal scene gives a broad
  distribution with a few sharp spikes.

So "it changes now, but is not accurate" is a precise description of
step 74's state: the frozen-frame bug is fixed, the sampling geometry is not.

### 10.2 Root cause - bm2lv and vram_lv disagree

`_update_vram_params()` in `src/vram.c` has no 5DS table entry and falls through
to the generic 720x480 branch:

    vram_lv.width  = 720;  vram_lv.height = 480;
    vram_lv.pitch  = 1440;
    bm2lv.sx = bm2lv.sy = 1024;  bm2lv.tx = bm2lv.ty = 0;

Step 69's `lvp_apply_vram()` (called at the end of `_update_vram_params()` and
by the LV probe) then installs the measured frame:

    vram_lv.pitch = 3840;  width = 1920;  height = 1080;  vram = 0x7F42xxxx

but nothing recomputed `bm2lv` or its `bm2lv_x_cache`.  `BM2LV(x,y)` mixes
both:

    BM2LV(x,y) = BM2LV_Y(y) * vram_lv.pitch + (BM2LV_X(x) << 1)

With sx=sy=1024 the 720x480 logical area maps to LV pixels (0..720, 0..480)
of a 1920x1080 frame - the **top-left ~1/6 of the image** - and the centre
spotmeter samples LV pixel (360,240) instead of (960,540).  Uniform black and
white frames still give the right centre percentage by coincidence, which is
why 0/100 looked correct while the histogram shape did not.

### 10.3 Fix

`CONFIG_BRINGUP_LV_GEOMETRY_SYNC` adds `lvp_sync_bm2lv()` in `src/vram.c`,
called from `lvp_apply_vram()` so both the probe and every later
`_update_vram_params()` refresh stay in sync.  It uses the same transform the
generic code already uses for 1080p HDMI output, derived from the measured
geometry instead of hardcoded:

    bm2lv.sx = 1024 * width  / 960;   /* 1920 -> 2048 */
    bm2lv.sy = 1024 * height / 540;   /* 1080 -> 2048 */
    bm2lv.tx = (120 * sx) >> 10;      /* 240, OSD window (120,30) */
    bm2lv.ty = ( 30 * sy) >> 10;      /*  60 */
    vram_update_luts();               /* rebuild bm2lv_x_cache */

`hist_build()`, waveform, vectorscope, false colour, zebra and
`spotmeter_step()` all read through `BM2LV()` / `vram_lv`, so one fix corrects
the whole family.  Only the *read* side moves; OSD drawing coordinates are
BMP-based and unchanged.

### 10.4 OVL.TXT now has 52 slots

Slots 40-51 are new:

    bm2lv_sx / bm2lv_sy / bm2lv_tx / bm2lv_ty
    lv_pitch / lv_width / lv_height / os_ex
    hist_total / hist_bin0 / hist_bin127 / hist_peak

Expected healthy values: `bm2lv_sx = bm2lv_sy = 0x800` (2048), `tx = 0xF0`
(240), `ty = 0x3C` (60), `lv_pitch = 0xF00` (3840), `lv_width = 0x780`
(1920), `lv_height = 0x438` (1080).  If `bm2lv_sx` is still `0x400` the sync
did not run.

The four histogram numbers make accuracy measurable without a photograph:
pure black -> `hist_bin0` close to `hist_total`, `hist_peak = 0`; pure white
-> `hist_bin127` close to `hist_total`, `hist_peak = 127`.  This is the
numeric counterpart of Canon's "peak at the far left / far right".

### 10.5 Build and remaining caveats

`autoexec.bin` 320256 B, MD5 `133db1467f1d27813657fca2db02a784`, XOR 0,
`EXIT=0`.  Contains every step 74 fix plus this one; flashing step 75
supersedes step 74.

ML's overlay is an **RGB histogram sampled from the YUV display buffer every
second pixel**; Canon's is a **luminance histogram computed from the sensor /
JPEG pipeline**.  They will never be pixel-identical even when the geometry is
perfect.  The target is: correct left/right placement of the black/white
peaks and a stable centre percentage, not an exact shape match.  If the peaks
still land in the middle, the next thing to check is the UYVY byte order of
the 5DS LV buffer (`UYVY_GET_AVG_Y` takes bytes 1 and 3 of each 32-bit word).

---

## 11. Step 76 - the full upstream feature set, and the 8K question

### 11.1 Why there were "so few features"

`platform/5D3.113/features.h` is one line:

```c
#include "all_features.h"
```

followed by a handful of `#undef`s for things Canon already does.  This port
started from a from-scratch minimal `features.h` (890 lines of bring-up notes)
and defined **12** `FEATURE_*` macros.  That is the whole reason the menu and
the feature set looked empty: the code for ~100 features is in `src/` and is
compiled (127 `.o` files), but each block is behind `#ifdef FEATURE_*`.

Step 76 adds one master switch at the top of `features.h`,
`CONFIG_BRINGUP_ALL_FEATURES_TRIAL`, and includes `all_features.h` at the
bottom.  It also releases `CONFIG_PROP_REQUEST_CHANGE`, which step 67 had
locked behind `CONFIG_BRINGUP_PROP_WRITE` ("the default build must not start
writing properties just because the stub exists").  **This is explicitly an
experimental build**: those features write Canon properties and are unverified
on this body.  Undefining the single master macro restores step 75 exactly.

Result after bisecting the link errors: **79 of the 121** upstream feature
macros are active (12 → 79).  Binary 438048 B, MD5
`99cbc62110661e30db27893124c5e3db`, whole-file XOR 0, `EXIT=0`.

### 11.2 What was trimmed, and why (not guesses)

| Group | Reason |
|---|---|
| `NITRATE` | 5D3's bitrate hack edits `mvr_config` via `MOV_RES_AND_FPS_COMBINATIONS`, `MOV_OPT_*`, `fullhd_30fps_opt_size_I[]`. `"mvr_config"`, `"MOV_OPT"`, `"fullhd"` → **0 hits** in ROM1.BIN. The structure does not exist in 1.1.4. |
| `FORCE_LIVEVIEW`, `MOVIE_RESTART` | `GUIMODE_MOVIE_*` and `ErrCardForLVApp_handler` are undefined on *every* DIGIC 6 platform (5D4.133/stubs.S has them commented as `0x????????`). ROM names the dialog `StopErrCardApp` / `DlgErrCard.c`. |
| Play-mode zoom, `MAGIC_ZOOM` | `BGMT_UNPRESS_ZOOM_IN` / `PRESS_ZOOM_OUT` / `UNPRESS_ZOOM_OUT` are commented-out `0x1234`/`0x5678` placeholders in **both** 5DS and 5D4 `gui.h`; `IMGPLAY_ZOOM_LEVEL_ADDR` is marked `//wrong` in our `consts.h`. |
| `PLAY_EXPOSURE_FUSION` / `_ADJUST` / `PLAY_COMPARE_IMAGES` | Need `YUV422_HD_BUFFER_1/2`, undefined on all DIGIC 6 ports; 5D3's `0x54000000` are old-generation physical addresses. |
| `ZEBRA_FAST` | step 72: needs `alter_bitmap_palette_entry` + `DIGIC_ZEBRA_REGISTER`. |
| `COLOR_SCHEME`, `AUDIO_METERS`, `SHOW_TASKS` | `LCD_Palette`, `_audio_ic_read`, `task_max` — all `0x????????` in 5D4.133/stubs.S too. ROM: `Palette` hits are `PaletteBitmap` UI widgets (5DS is RGBA, no indexed LCD palette); `task_max` hits are only the DryOS `task_max %8d` debug printf. |
| `MLU`, `MLU_HANDHELD` | Need `set_mlu()` from the unported CFN layer. 5D3 also `#undef`s MLU_HANDHELD; the 5Ds has native mirror lockup. |
| ~30 more (Expo/WB/HDR/flash/focus/audio/LCD-sensor groups) | Gated inside `all_features.h` by `CONFIG_AUDIO_CONTROLS`, `CONFIG_EXPSIM`, `CONFIG_FRAME_ISO_OVERRIDE`, `CONFIG_Q_MENU_PLAYBACK`, `CONFIG_LCD_SENSOR`, `CONFIG_ELECTRONIC_LEVEL`, `CONFIG_VARIANGLE_DISPLAY`, `CONFIG_DISPLAY_FILTERS`, `CONFIG_RAW_PHOTO` — none of which this port defines yet. These are the real remaining porting targets. |

Two pure-UI constants were filled in `consts.h` (no firmware addresses):
`DISPLAY_TRAP_FOCUS_POS_X/Y`, `DISPLAY_TRAP_FOCUS_MSG[_BLANK]` and
`ARROW_MODE_TOGGLE_KEY "RATE"`, which keeps `TRAP_FOCUS` and
`ARROW_SHORTCUTS` compilable.

### 11.3 Getting the official menu to actually appear

Compiling features is not enough.  This port replaces `gui_main_task` with a
takeover loop (`CONFIG_BRINGUP_GUI_TASK_TAKEOVER`) that dispatches straight
into `GMT_FUNCTABLE` and **never calls `handle_buttons()`**.  Consequently
`handle_ml_menu_erase()` (TRASH → official ML menu), `handle_ml_menu_keys()`
and every `FEATURE_*` key handler were dead code, and the 4-row bring-up panel
in `gmt_hook_0` swallowed TRASH first.

Step 76 adds, inside that loop and guarded by the trial macro:

```c
if (event->type == 0 && !magic_is_off())
    if (handle_buttons(event) == 0) continue;
```

`menu_init()` is called from `src/init.c:1212`, `menu_task` is created and
`gui_sem` is live, so the official menu has everything it needs once events
reach it.  It fails safe: if `handle_buttons()` returns 1 (e.g. `ml_started`
still 0) the original GMT dispatch still runs.  **Not yet verified on the
body** — this is the first thing to check on the next card run.

### 11.4 8K recording: hard numbers

The EOS 5Ds sensor is 8688×5792 (50.6 MP), which makes 8K sound plausible.
It is not, for three independent reasons.

**ROM evidence.**  `ROM1.BIN`'s VramController mode table is:

```
LVx1 LVx5 LVx6 LVx10 LVx16  FHD60P FHD30P 720P60P VGA30P
APSH APSC HIGH HIGH_H HIGH_C DZOOM TA10 ...
```

`"4K"` / `"8K"` hits (83 / 90) are all binary noise, font tables
(`uni2160`, `uni2161`) or thresholds (`4096 >= Height`, `PKI frame size over
4096 bytes`); `UHD`, `8192`, `7680`, `4320` → **0 hits**.  There is no 4K or
8K output path in the display/recording pipeline at all — the top mode is
FHD (1080p).  Canon's own movie spec for this body tops out at 1080/30.

**Bandwidth, single card.**  Uncompressed 12-bit RAW:

| Format | 24 fps | 30 fps |
|---|---|---|
| 7680×4320 (8K UHD) | 1194 MB/s (9.6 Gbps) | 1493 MB/s (11.9 Gbps) |
| 8192×4320 (DCI 8K) | 1274 MB/s (10.2 Gbps) | 1593 MB/s (12.7 Gbps) |
| 8688×5792 (full sensor) | 1812 MB/s (14.5 Gbps) | 2264 MB/s (18.1 Gbps) |

The 5Ds writes to CF (UDMA 7, ~101 MB/s measured average, ~120 peak) **or**
SD UHS-I.  Note the SD figure: **~62-72 MB/s sustained write measured in the
body** (PConline measured 62.71 MB/s from a card rated 95 MB/s; a body-speed
survey lists 71.8 MB/s for the 5Ds UHS-I slot).  The often-quoted 95 MB/s is
the *card's* rating on a PC and 104 MB/s is the SDR104 *bus* theoretical —
after protocol overhead, NAND write amplification and controller scheduling,
real UHS-I sustained writes land at 60-85 MB/s.  8K/24 needs ~12x the CF and
**~17x the SD**.  Canon's H.264 encoder here is not exposed to ML for
realtime compression.

**Bandwidth, both cards striped (step 77 correction).**  The paragraph above
originally said "~8x the fastest card" and silently assumed a single card.
That was incomplete: ML has `card spanning` (two `raw_video_rec_task`s writing
`A:/` and `B:/` concurrently, `measured_write_speed` summing both), and this
body is a `CONFIG_DUAL_SLOT` camera.  More importantly, **the 5Ds is the only
dual-slot ML target whose SD slot is UHS-I** — the 5D3's SD slot is ~20 MB/s
(no UHS-I), so spanning on a 5D3 tops out near 120+20 = ~140 MB/s, while the
5Ds can reach ~120+90 = ~210 MB/s in theory (~170-190 MB/s realistically
under concurrent load).  That is a genuine ~1.5x advantage over the 5D3.

It still does not reach 8K: 1194 / 210 = **~5.7x short**, and that is before
the sensor readout and ROM limits below.  What it *does* unlock is real:

| Workload | Need | 5Ds single CF | 5Ds striped CF+UHS-I SD |
|---|---|---|---|
| 1080p 14-bit 24p RAW | 87 MB/s | fits | comfortable |
| 1080p 10-bit 60p RAW | 156 MB/s | no | fits |
| 4K UHD 12-bit 24p RAW | 299 MB/s | no | no (~1.4x short) |
| 8K UHD 12-bit 24p RAW | 1194 MB/s | no | no (~5.7x short) |
| 50 MP RAW still, 1 fps | ~60 MB/s | fits | faster burst / no buffer stall |

**Single-SD configuration (step 78).**  Most 5DS owners — including this
port's tester — have **no CF card at all**.  In that case card spanning is
irrelevant (it requires `is_dir("A:/") && is_dir("B:/")`) and the storage
ceiling is just the one fast SD slot:

| Workload | Need | 5D3, single SD (~20 MB/s) | 5Ds, single UHS-I SD (~70 MB/s) |
|---|---|---|---|
| 1080p 10-bit 24p RAW | 62 MB/s | no (~7 fps) | fits (marginal) |
| 1080p 14-bit 24p RAW | 87 MB/s | no | no (~1.2x short) |
| 1080p 10-bit 60p RAW | 156 MB/s | no | no (~2.2x short) |
| 8K UHD 12-bit 24p RAW | 1194 MB/s | no | no (~17x short) |
| 50 MP RAW still, 1 fps | ~60 MB/s | no | fits |

This is where "the 5Ds is stronger than the 5D3" is unambiguously true: with
a single SD card the 5Ds has ~3.5x the sustained write of the 5D3.  The 5D3
also has an extra pathology — inserting *any* SD card drags its entire buffer
down to the SD's 20 MB/s even when a 1000x CF is present (Jeff Cable's 5D3
tests), so fast burst shooting on a 5D3 requires leaving the SD slot empty.
The 5Ds has no such penalty.  A real, 5D3-free advantage — it still does not
reach 8K.

**ROM evidence for the UHS-I claim** (not just a spec sheet).  `ROM1.BIN`
contains the SD controller's UHS path:
`"SD initialize end speed=%d clock=%d UHS=%d"`,
`sdclkGetACSettingForUHSEnable`, `SddomUHSSetAccessMode`,
`SddomUHSSetCurrentLimit`, `SddomUHSTuningSamplingPoint`,
`_SwitchSDR50_SD` / `_SwitchSDR104_SD`, `SetUHSMod` / `IsUHS`, and
`"SDXC invalid speed class ERR!"`.  SDR104 is the UHS-I 104 MB/s bus mode.

**Readout.**  ML reads the LV buffer, which Canon downscales before it
reaches the display/recording path.  There is no ML-accessible full-pixel
8K stream.  `mvr_config` / `MOV_OPT` (the structures ML would need for any
bitrate/resolution hacking) have zero hits in this ROM, and the VramController
mode table tops out at FHD60P/FHD30P/720P60P/VGA30P — no 4K or 8K output
mode exists.  Striping two cards changes the storage ceiling, not the sensor
or the display pipeline.

**Conclusion (unchanged, but for a sharper reason):** 8K *continuous video*
is not achievable on this body by porting ML features.  Even with both fast
cards striped it is ~5.7x beyond the storage interface, and the firmware has
no 8K output path at all.  The UHS-I SD slot is nonetheless a real, 5D3-free
advantage worth using — see §11.6.

### 11.5 What actually exploits the 50 MP sensor

The 5Ds is a stills body; its real advantage is **50.6 MP RAW frames**, not
video.  Reachable ML-side goals, in order:

1. High-resolution **RAW timelapse / intervalometer** — `FEATURE_INTERVALOMETER`
   is now enabled; a 50 MP RAW frame (~60 MB) every few seconds fits the CF
   card easily.  Downsampling that sequence produces an 8K *timelapse*, which
   is the honest way to get "8K" out of this camera.
2. Focus stacking / HDR bracketing / exposure fusion on full-res RAW — the
   `Shoot` menu family; several entries are gated on the missing CONFIGs
   above.
3. **Dual ISO** and lossless RAW — need `CONFIG_RAW_PHOTO` / `CONFIG_RAW_LIVEVIEW`
   and the EDMAC stubs (7D2.112 has a partial `CONFIG_RAW_LIVEVIEW` port to
   study).
4. RAW/MLV video remains a 1080p-class ceiling on this hardware.

Prerequisites for 3–4 are EDMAC + RAW buffer reverse engineering, which is
still the last block on the porting list.

### 11.6 Step 77 — the UHS-I SD slot (5D3 does not have this)

Prompted by a hardware observation from the user: *"5D3 doesn't support
high-speed SD, but ours does."*  That is correct and it exposes a real gap in
upstream ML, not just a spec-sheet difference.

**Hardware.**  Both bodies are dual-slot (CF UDMA7 + SD).  The 5D3's SD slot
is legacy (~20 MB/s, no UHS-I) and drags the whole body's buffer down to that
speed whenever an SD card is inserted.  The 5Ds / 5Ds R SD slot is UHS-I
(SDR104), **~62-72 MB/s sustained write measured in-body** (the 79/95 MB/s
figures in early drafts were *card* ratings, not body throughput — corrected
in §11.4 and §11.7).  Canon's own 5DS support page confirms "compatible with
UHS-I cards", and `ROM1.BIN` carries the full UHS driver strings quoted in
§11.4.

**The upstream gap.**  `modules/raw_video/mlv_lite/mlv_lite.c` implements
`card spanning` — two writer tasks striping one MLV stream across `A:/` and
`B:/` — but gates it with:

```c
if ((cam_5d3 || cam_7d2) && (is_dir("A:/") && is_dir("B:/")))
    is_card_spanning_possible = 1;
```

So the feature was enabled on the 5D3, whose SD slot is *too slow to benefit*,
and disabled on the 5Ds, whose SD slot is the only one fast enough to make
striping worthwhile.  Step 77 adds runtime detection for `5DS` / `5DSR`
(`is_camera(..., "*")`, so a firmware update does not silently disable it)
and includes them in the gate.  The menu entry stays hidden on this port:
`CONFIG_RAW_LIVEVIEW` / `CONFIG_RAW_PHOTO` are still off, so `mlv_lite` has no
RAW backend and cannot record yet.  This is preparation, not a claim that RAW
video works — the EDMAC work in §11.5 item 3 is the actual blocker.

**Why the stock CF+SD benchmark cannot be used to verify it.**  Upstream's
`twocard_benchmark_task()` writes from the literal `0x50000000`, a DIGIC 5
address.  On this DIGIC 6 body that is not a verified readable buffer, and
`FIO_WriteFile()` does not remap arbitrary pointers (`src/fio-ml.c:663` only
flushes caches and forces `UNCACHEABLE`).  It also calls `fio_malloc()`, which
returns NULL here — `src/module.c:66` documents that every allocator reports
a zero-sized DMA pool on this body, which is why the symbol table load
originally reported "File too large".  Running it would produce garbage or
fault.

**What step 77 adds instead** (`modules/bench/card_bench.c`, `bench.c`):

- A `UHS-I dual-card probe (5DS)` entry in `Debug → Benchmarks → Card
  Benchmarks`, shown only when both `A:/` and `B:/` are present and the body
  is a 5DS/5DSR.  On non-5DS bodies the original `CF+SD write benchmark`
  is still shown, so no other platform changes behaviour.
- A static 128 KB DMA buffer (no allocation, no hard-coded address), written
  256 times per card per phase (32 MB).  Three phases: CF alone, SD alone,
  both concurrently.  `FIO_WriteFile()` handles the cache/UNCACHEABLE
  conversion itself.
- Results printed on screen **and** saved to `UHS.TXT` on the ML card, so the
  numbers survive without a screenshot:

```
ML 5DS UHS-I dual-card sustained write probe
block=128 KB  loops=256  => 32 MB per card per phase
CF alone      : ...
SD alone      : ...        (UHS-I SDR104)
CF concurrent : ...
SD concurrent : ...
AGGREGATE     : ... MB/s   <- card_spanning ceiling
8K UHD 12b 24p needs 1194.0 MB/s => ... x short
1080p 14b 24p needs   87.1 MB/s => fits / does not fit
```

**Next hardware run.**  Insert a UHS-I SD card in `B:/` alongside the CF in
`A:/`, run the probe once, and read `UHS.TXT` on the PC.  That replaces the
estimated ~210 MB/s ceiling in §11.4 with a measured number — the decisive
input for deciding whether finishing the RAW backend is worth it.  As with
all card I/O on this port, it must be user-triggered after boot; nothing here
runs during Canon's startup window (Err 70, §2.3).

**Build note.**  `modules/bench` builds cleanly with the ARM cross toolchain
(`bench.mo`, 26308 B).  The module-string generator wants `python-docutils`
for `rst2html`, which is absent on this machine; the generated
`build/module_strings.h` was produced from the module's own `README.rst`
metadata so the `.mo` could be linked.  Installing `python-docutils` removes
that workaround.

**Superseded by step 78.**  The two-card-only probe described above was dead
code on a body with no CF card.  See §11.7.

### 11.7 Step 78 — single-SD configuration, and a dead-code bug in step 77

Prompted by: *"I don't have a CF card, but I remember this SD can run at full
speed. So we're bound to be stronger than the 5D3."*  Both halves are right,
and the first one exposed a real defect in step 77.

**The defect.**  Step 77's menu gate and probe both required two cards:

```c
if (cf_present && sd_present) bench_menu_show("UHS-I dual-card probe (5DS)");
...
if (!is_dir("A:/") || !is_dir("B:/")) { "Need BOTH cards"; return; }
```

With only an SD card inserted — the tester's actual configuration — the menu
entry never appeared and the probe body was unreachable.  The one feature
written to exploit this body's fast SD could not run on the one configuration
where that SD is the *only* storage.  The `mlv_lite` spanning gate is
intentionally left unchanged: striping two writer tasks across two drives
genuinely needs both drives; relaxing it would be wrong.

**What changed.**

- `modules/bench/bench.c`: on 5DS/5DSR, show the probe whenever **any** card
  is present.  Non-5DS bodies keep the original two-card-only behaviour, so
  no other platform changes.
- `modules/bench/card_bench.c`: renamed to `uhs_card_benchmark_task()`, now
  probes `is_dir("A:/")` / `is_dir("B:/")` and adapts: single SD, single CF,
  or both striped.  On a single card it repeats the write 3x and keeps the
  best sample (the first pass often eats NAND GC / cold-start overhead).  Log
  saved to `B:/UHS.TXT` when SD is present (Canon boots `AUTOEXEC.BIN` from
  SD first), else `A:/UHS.TXT`.
- `UHS.TXT` now records card detection, all four rates, the aggregate, the
  5D3 comparison, 1080p/8K fit verdicts, **and** `shooting_card` — the
  runtime value of `get_shooting_card()->drive_letter`.
- `mlv_lite.c`: comment only, documenting that single-card recording (once
  the RAW backend exists) correctly falls through to the normal `B:/` path.

**A second, unverified risk surfaced while checking this.**  `src/fio-ml.c`
sets:

```c
#if defined(CONFIG_DUAL_SLOT) || defined(CONFIG_CF_SLOT)
static struct card_info * SHOOTING_CARD = &available_cards[CARD_A];  /* A:/ CF */
#else
static struct card_info * SHOOTING_CARD = &available_cards[CARD_B];  /* B:/ SD */
#endif
```

`internals.h` defines `CONFIG_DUAL_SLOT`, so the compile-time default is
`A:/` CF.  It is switched at runtime by `PROP_HANDLER(PROP_CARD_SELECT)`
(`src/property.h:501`, generic `0x80040002`), which has **never been
verified on this port**.  If that prop is not delivered on the 5DS, a body
with only an SD card keeps `SHOOTING_CARD = A:/`, and every consumer —
`get_dcim_dir()`, free-space display, `bitrate.c` remaining-time, file
numbers, intervalometer, `img_name`, `silent`, `dual_iso` — targets a
non-existent CF card.  `get_ml_card()` is a separate runtime probe
(`_find_ml_card()`) and already defaults to `B:/` here, which is why ML
itself boots from SD; the two can disagree.

This was **not** patched: changing a core pointer used from early boot tasks
without hardware evidence risks the Err 70 class of failures (§2.3), and the
fix must be chosen from a real card log.  The `shooting_card` line in
`UHS.TXT` is the diagnostic.  If it reads `A` while only `B:/` is present,
patch `get_shooting_card()` to fall back to `is_dir("B:/")` after the card is
open — never during the boot window.

**Verdict on "bound to be stronger than the 5D3".**  Yes — in the
configuration that matters here.  Single SD: ~70 MB/s vs ~20 MB/s (~3.5x),
no 5D3 buffer penalty, and 1080p 10-bit 24p RAW fits on the 5Ds while it
cannot run at all on a 5D3 with only an SD card.  It is not "full speed" in
the absolute sense (SDR104's 104 MB/s is a bus spec, not body throughput),
and it does not make 8K possible (~17x short).  Honest framing: a real
storage advantage that buys RAW headroom and faster 50 MP buffer clearing,
not a resolution leap.

**Next hardware run.**  Insert only the UHS-I SD card, run
`Debug → Benchmarks → Card Benchmarks → UHS-I card write probe (5DS)` once
after boot, and read `B:/UHS.TXT` on a PC.  Check the `shooting_card` line.
Steps 75/76/77/78 all remain unverified on the body.

### 11.8 Step 79 — SD overclocking: upstream has it, but not for DIGIC 6

Prompted by: *"You didn't count SD card overclocking. Did we add it?"*  Short
answer: **no**, and unlike step 77 this is not a gate we forgot to open — the
upstream module cannot work on this body at all.

**Upstream does have it.**  `modules/sd_clock/sd_uhs.c` ("Experimental SD UHS
overclocking") is in `modules/Makefile`'s `ML_MODULES` list.  It exposes
`Prefs → SD Overclock` with OFF / 160 / 192 / 240 MHz presets, forces SDR104
by patching `sd_set_function`, and writes a table of SD controller MMIO
registers (`0xC0400600` .. `0xC0400628`).  It produces real gains on DIGIC 5
bodies whose SD slot defaults to 48/96 MHz — 5D3, 6D, 70D, 100D, 650D, 700D,
EOS M.  That is the classic "the 5D3's SD is slow, overclock it" hack.

**Why it is not (and must not be) enabled on the 5DS.**

1. **It is not packaged.**  `platform/5DS.114/modules.included` lists only
   `bench` and `file_man`; neither that file nor `modules.hidden` mentions
   `sd_clock`.  Step 79 added an explicit comment there so a later port does
   not add it by reflex.
2. **No hook mechanism.**  Its `patch_hook_function` is declared
   `WEAK_FUNC(ret_0) int patch_hook_function(...)` with the comment *"D678X
   cams don't provide this symbol, it's for cache hack patching, which they
   don't have."*  `src/patch.c` has no strong definition on this port.  5DS is
   `CONFIG_DIGIC_VI` / D678X, so every hook is a no-op.
3. **Wrong hardware addresses.**  `sd_uhs_init()` only assigns hook addresses
   for DIGIC 4/5 bodies (`0xFF47B4C0` etc.).  There is no 5DS branch, so all
   addresses stay 0.  Its `uhs_regs[]` `0xC04006xx` MMIO block belongs to the
   DIGIC 5 SD controller; blind writes on DIGIC 6 would hit unrelated
   peripherals.
4. **Different driver stack.**  `ROM1.BIN` has **zero hits** for
   `sd_setup_mode` / `SD_ReConfiguration`.  The 5DS SD stack is
   `SddomUHSSetAccessMode`, `SddomChangeClockSpeed`,
   `SddomUHSTuningSamplingPoint`, `sdclkGetACSettingForUHSEnable`,
   `SetUHSMod` / `IsUHS`, `_SwitchSDR50_SD` / `_SwitchSDR104_SD`.
5. **Already at the top UHS-I grade.**  Those 160/192/240 MHz presets raise
   bodies that ship at 48/96 MHz.  The 5DS already negotiates SDR104 (208 MHz,
   104 MB/s bus, the UHS-I ceiling).  Overshooting to 240 MHz is +15 percent
   theoretical, needs 1.8 V signalling and CMD19 tuning redone, and the
   measured bottleneck is the card/protocol, not the clock.  This is the
   exact opposite of the 5D3 case: the 5D3's 20 MB/s came from *not having
   UHS-I at all*, so overclocking there had something to fix.

**What step 79 does instead.**  `UHS.TXT` now records a read-only feasibility
verdict: bus utilisation = measured / 104 MB/s, with 60-80 percent flagged as
normal SDR104 behaviour and <60 percent flagged as "clock/driver suspect —
worth pursuing `SddomChangeClockSpeed`".  No register is written.  It also
lists the ROM string virtual addresses for the next reverse-engineering pass
(`VA = 0xFE0A0000 + file offset`):

| VA | String |
|---|---|
| `0xFE392E94` | `SD initialize end speed=... clock=... UHS=...` |
| `0xFE392F24` | `SddomUHSSetAccessMode`, `SddomChangeClockSpeed`, `SddomUHSTuningSamplingPoint` |
| `0xFE3A2B40` | `GetSpd`, `SetUHSMod`, `IsUHS` debug commands |
| `0xFE330834` | `sdclkGetACSettingForUHSEnable` |
| `0xFE3A48E4` | `_SwitchSDR104_SD` |

The `SD initialize end speed/clock/UHS` log string is the prize: if Canon
prints a clock well below 208 MHz on this body, there is real headroom; if it
prints 208 MHz, overclocking is a dead end.  Finding callable addresses for
`GetSpd` / `IsUHS` via xref is the next offline reverse-engineering task.  A
read-only SD clock/mode probe can then be added to `UHS.TXT`.  **Writing
clock registers before that is off the table** — this port's standing rule is
no unverified hardware poking (Err 70 / data corruption, §2.3).

**Verdict.**  Not added, not forgotten, and not safe to add by copying the
DIGIC 5 module.  The fast SD advantage is already real without it (§11.7).
Steps 75/76/77/78/79 all remain unverified on the body.

---

## 11.9 Step 80 — runtime introspection payload ("decompiling from the inside")

**The question.**  Can we put a program on the card that brings back as much
data as possible for offline analysis — a different kind of reverse
engineering than disassembling ROM?  Yes, and it is the highest-leverage thing
to do on this body, because the static ROM is *missing* the symbols we keep
needing (`mvr_config`, EDMAC, RAW backend), while the running firmware has
all of them wired up in RAM.

**Why the obvious route does not work.**  Upstream `src/debug.c::prop_dump()`
would be the classic answer: walk the whole property space with
`prop_get_value()` and log everything.  That function is **not available on
this port**.  Every platform's `_prop_get_value` / `prop_get_value` stub is
commented out as `unsafe` / `might be good`, and `platform/5DS.114/stubs.S`
has no entry at all.  That is also why this port uses a *passive* tap
(`bringup_prop_note()` in `global_property_handler`) instead of querying.

**What exists instead, and what step 80 changes.**  The port already had:
a 32-entry prop notification ring, per-hook hit counters, a sampled task
table, GUI/key traces and 52 overlay gate values — but they all funnel into
`B2.TXT`, an 8 KB ring log that overwrites itself every few seconds, so by
the time the card is pulled most of the boot-time evidence is gone.  Step 80
does not add new instrumentation; it **gives each stream its own file** and
adds two kinds of data that were never exported at all.

`src/property.c::introspect_run()` writes five files, always to `B:/`:

| File | Contents |
|---|---|
| `INTRO.TXT` | Manifest: time, card detection, ROM base/size, memory map, file index, caveats |
| `PROPS.TXT` | Full prop notification ring: `seq prop_id value ascii` |
| `HOOKS.TXT` | 8 hook counters, sampled task table (name + entry address), all 52 overlay gates |
| `MEMXREF.TXT` | Every 32-bit word in the DryOS object pool pointing into Canon ROM (`0xFE000000..0xFEFFFFFF`) → live vtables / callback pointers |
| `MEMIDX.TXT` | 64-byte hex+ASCII dumps around the live LV frame / vram pointers, plus geometry and histogram numbers |

`MEMXREF.TXT` is the actual payoff.  No disassembler is involved: the object
pool is full of Canon structures holding function pointers, and each candidate
`VA` maps straight to `file_offset = VA - 0xFE0A0000` in the 32 MB `ROM1.BIN`
we already have.  A target referenced from many pool words is usually a core
dispatcher; the ones that do *not* match any known `stubs.S` name are new
function-entry candidates to disassemble next.

**Triggering.**  Two independent paths, deliberately redundant:

1. **Automatic, once.**  `src/init.c`'s parked task calls `introspect_run()` at
   `tick == 4` (~20 s after boot, well clear of Canon's startup window where
   card I/O caused Err 70).  This needs no menu and no symbol file.
2. **Manual, repeatable.**  `Debug → Benchmarks → Runtime Introspection →
   Introspection dump (5DS)` in the bench module, via
   `run_in_separate_task`, so a second snapshot can be taken in a different
   state (M mode / LiveView on) to diff which fields change.  This path
   requires `ML/MODULES/5DS_114.sym` on the card to contain
   `introspect_run` — **step 80 ships that updated `.sym`**; a stale one makes
   the module fail to load, but path 1 still produces the data.

**Hard safety constraints** (all inherited from §2.3 and the step 74/77
incidents): no card I/O from a scheduler/GUI/PropMgr hook, no register
writes, no `prop_request_change`, no clock or MMIO pokes.  Every pointer is
range- and alignment-checked before dereference; the object-pool sweep is
capped at 512 KB / 4096 hits; writes go to explicit `B:/` paths because
`CONFIG_DUAL_SLOT` makes `SHOOTING_CARD` default to `A:/` CF (§11.7) and the
tester has no CF card.

**Offline half — `tools/introspect_parse.py`.**  Run it on the dumped directory:

```
python tools/introspect_parse.py <dir> --repo . --out <dir>
```

It produces `INTRO_SUMMARY.md` and `MEMXREF_RESOLVED.TXT`, cross-referencing
three static sources: `src/property.h` (255 `PROP_*` names),
`platform/5DS.114` + `5DSR.112` `stubs.S` (87 known addresses — deliberately
*not* all platforms, which would give thousands of coincidental false hits),
and `5ds-files/dump/ROM1.BIN` (bytes + ASCII at every target).  It names the
prop IDs, flags hooks that never fired, decodes the LV frame pointer alias,
clusters ROM targets by reference count, and prints structure bytes with
embedded ROM pointers highlighted.  Verified locally against synthetic input;
it degrades gracefully if any file is missing.

**Why this is not "just a dump".**  Static analysis answers *what code
exists*; this answers *what code is actually wired to what data on this
firmware*, which is exactly the information needed to finish the EDMAC / RAW
backend without guessing addresses.  It is the same trick as the LED-blink
dumper (`tools/led_blink_dumper`) and the ROM dumper in
`minimal/digic-explorer`, but with the card as the transport and with ML's
own hooks as the sensors.  Canon's own `dump_file` stub
(`0xFE1B1690`, marked `UNVERIFIED - mid-function` in `stubs.S`) was found but
**not used** — calling an unverified mid-function entry is exactly the kind
of blind poke this port refuses to make.

**Next hardware run.**  Put `autoexec.step80.bin` on the SD card (plus the
updated `bench.step80.mo` and `ML/MODULES/5DS_114.sym` if the manual menu is
wanted), boot, wait ~30 s, power down, and bring back the five `.TXT` files.
Then run the parser.  Steps 75/76/77/78/79/80 all remain unverified on the
body; this release is the measurement instrument, not a claimed working
feature.

---

## 11.10 Step 81 — first on-camera run of step 80, Err 70, and the fixes

**Step 80 ran on the body once (2026-12-07 17:32) and delivered.**  All five
files landed on `B:/` intact: `INTRO.TXT` (922 B), `PROPS.TXT` (873 B),
`HOOKS.TXT` (2860 B), `MEMXREF.TXT` (14108 B), `MEMIDX.TXT` (501 B).  The
screen showed `Introspection dump -> B:/ ...` followed by
`Done: INTRO/PROPS/HOOKS/MEMXREF/MEMIDX.TXT`, so `introspect_run()` completed.
Archived under `logs/step80-oncamera-20261207-1732/` with the parser outputs.

**What came back.**  633 RAM->ROM pointer candidates / 400 distinct targets
(none matching a known `stubs.S` name — all new disassembly candidates),
41 named Canon tasks with entry addresses (`Cave2*`, `TricEnc*`, `ShootMgr`,
`Aproc*`, `GuiMainTask`, ...), 52 overlay gates, and 32 prop notifications /
31 distinct IDs — all resolvable to `PROP_*` names.  `PROP_LV_MOVIE_SELECT=2`
and `PROP_SHOOTING_MODE=3` confirm the body was in **movie mode / M**.
ROM strings near the hot targets include `LVZOOM1[%d](%d)` (`0xFE28E9B7`),
`/ImgPA/ImgPA_HQZoomPostS` (`0xFE280CAC`) and `DST_PrintAddrStore`
(`0xFE256158`) — exactly the LV/image pipeline area the missing backend
lives in.  See `INTRO_SUMMARY.md` / `MEMXREF_RESOLVED.TXT`.

**The two defects found.**

1. **`%u` printed the letter `u`.**  Canon's `vsnprintf` has no `%u`
   (already noted in `src/bmp.c:1050`).  Every unsigned counter in
   `introspect_run()` — `t_ms`, prop seq, 8 hook counters, task switches,
   geometry and histogram numbers — became a literal `u`.  The prop IDs and
   values were still fine, but `introspect_parse.py` initially reported
   "0 prop events / 0 hooks / PROPS.TXT missing".  Fixed by using `%d`
   everywhere in `src/property.c`, and the parser now tolerates a `u` seq
   or counter (maps to `-1` = unknown) so **step-80 dumps remain readable**:
   re-parsing the archived data yields 32 events / 31 IDs / 8 hooks.
2. **Err 70 + black LV.**  `intro_create()` called `FIO_RemoveFile()`
   before `FIO_CreateFile()` — but `FIO_CreateFile()` already removes the
   old file inside `_FIO_CreateFileEx()` (`src/fio-ml.c:585`), so each of
   the five files was deleted twice.  Worse, every line was a separate
   `FIO_WriteFile` (~800 calls, 633 of them for `MEMXREF.TXT`), with
   `msleep()` calls interleaved.  In FHD 29.97P ALL-I movie mode that dense
   card I/O collided with Canon's storage tasks: **Err 70 on the shoulder
   LCD and a black LV image**.  ML's parked task kept ticking to `0x1D`
   (~145 s) and all five files were written, so this is a Canon-side
   storage/GUI lockup, not an ML crash and not a damaged card or body —
   power-cycle (pull the battery) clears it.  Note `lv=0`, `should_run=0`
   and all LV frame pointers `0` in that dump: LiveView was **not active**,
   so `MEMIDX.TXT` had no structures to hexdump.

**Step 81 changes.**

| File | Change |
|---|---|
| `src/property.c` | 8 KB static output buffer; `intro_put()` appends, `intro_flush()` / `intro_close()` flush at most a few times per file. Removed the redundant `FIO_RemoveFile()`, the per-line `msleep()` calls, and all `%u`. `vsnprintf` now gets `sizeof(line)-1` (Canon writes n+1 bytes). Final `msleep(2000)` -> `500`. |
| `src/init.c` | Automatic dump moved from `tick==4` (~20 s) to `tick==6` (~30 s) so there is time to leave movie mode and switch LiveView on. |
| `tools/introspect_parse.py` | Accept `u` in the prop seq column and hook counters, so step-80 data is not discarded. |
| `PORTING-NOTES.md` | This section. |

Net effect: 5 `FIO_CreateFile` + ~5 `FIO_WriteFile` + 5 `FIO_CloseFile`
instead of ~800 writes and 10 deletes.  `bench.c` was untouched, so
`bench.step81.mo` is byte-identical to `bench.step80.mo`; the symbol table
**must** be updated because `introspect_run` moved from `0x001F0548`
(step 80) to `0x001F0610` (step 81).

**Build (msys64 make + ARM toolchain override):**
```
cd magiclantern-5ds/platform/5DS.114
/c/msys64/usr/bin/make ARM_BINPATH=/c/Users/jw/arm-toolchain/bin \
    READELF=/c/Users/jw/arm-toolchain/bin/arm-none-eabi-readelf
```
The full `make` also tries to build every module and dies in
`raw_video/mlv_play` for a missing `rst2html` (python-docutils); the main
firmware, `build/5DS_114.sym` and the bench module are already complete at
that point, so the failure is harmless for this port
(`modules.included` only ships `bench` + `file_man`).

**Assets (flashed to the card):**

| File | Size | MD5 |
|---|---|---|
| `autoexec.step81.bin` | 442272 B | `8a82a1d3955ea395aa0f70a24398a308` |
| `5DS_114.step81.sym` | 35243 B | `b58c818fb0d3cb3cff5db0a7c6bb1fe8` |
| `bench.step81.mo` | 29332 B | `9abdb774c491c5c024ace4509f6ea0c9` |

Full-file u32 XOR = 0 (bootable).  Step 81 is **not yet verified on the
body**.  Next run: stills mode (not the movie position), LiveView on, keep
the camera awake ~40 s, power down, bring the card back; the dump should
now produce real LV frame pointers in `MEMIDX.TXT` and no Err 70.



---

## 11.11 Step 82 - Err 70 bisect, corrected ROM base, offline cross-reference

**On-camera result (step 81, 2026-12-07 18:49, `logs/step81-oncamera-20261207-1849/`).**
The buffered-write fix worked as designed: `t_ms=21559`, 32 prop events
(27 distinct IDs), 8 hook counters, 41 named tasks, 52 overlay gates,
630 RAM->ROM pointers (398 distinct targets), 5 structure blocks - all
five files written cleanly.  **Err 70 remained**, and the tester reported
that the ML menu would not open *in non-LV mode either*, with a
`Done: ...TXT` banner visible top-left.

That rules out card-I/O volume as the cause (step 80: ~800 writes; step 81:
5 writes; identical symptom).  What the two builds share is an unattended
`introspect_run()` fired from a parked task 20-30 s after boot which also
paints two `bmp_printf` lines into the current VRAM.  In non-LV mode that
VRAM belongs to Canon's GUI, so writing into it from the wrong context is
the leading suspect for both the Err 70 and the unreachable ML menu.
Step 75-79, which had no auto dump and no screen painting, could open the
menu.

**Step 82 changes (all still unverified on the body):**
- Removed BOTH `bmp_printf` calls from `introspect_run()` - the dump is
  now completely silent on screen; files on `B:/` are the only output.
- Fixed the ROM load base.  `tools/introspect_parse.py` used `0xFE0A0000`
  (the firmware *entry*, not the load base) through step 81, silently
  shifting every ROM byte lookup by `0xA0000`.  `tools/rom_xref.py`
  calibrated it against the firmware's own absolute string pointers:
  `0xFE000000` -> 4329 literal-pool hits vs 377 for `0xFE0A0000`.
  Confirmed: `firmware_entry 0xFE0A0000` is file offset `0x000A0000` and
  contains `E28F0004 / E12FFF10`.  Correct mapping is
  `file_offset = VA - 0xFE000000`.  Both archived on-camera dumps were
  re-parsed with the corrected base; `MEMXREF_RESOLVED.TXT` now resolves
  to real names (`Startup`, `PowerMgr`, `TaskMain`, `PropMgr`, ...) instead
  of shifted garbage.
- More runtime data per boot, as requested: prop ring `32 -> 128`, plus
  two new files:
  - `GUI.TXT`   full GUI event type counters + last payload (`gui.c`
    `bringup_gui_event_snapshot`), aimed at "menu won't open".
  - `STUBS.TXT` first 16 bytes at each of 74 ROM stub addresses read from
    the *live* camera mapping, with a prologue verdict
    (`THUMB_PUSH_W` / `ARM_STMFD` / `ASCII_BAD` / `ZERO_BAD`).
    Generated by `tools/gen_intro_stubs.py` -> `src/intro_stubs.h`.
- Added `CONFIG_BRINGUP_NO_AUTO_INTROSPECT`: define it to disable the
  automatic dump entirely (pure-manual via the bench menu) for the next
  bisect step if Err 70 survives the silent dump.

**Offline cross-reference (`tools/rom_xref.py`, camera-free).**
Implements the DIGIC-6-adapted form of the three classic porting ideas:
finsig-style string anchors, ARM-console-style literal-pool xrefs, and
bindiff-style name transfer from the 37 reference `stubs.S` files in this
tree.  Outputs `ROM_XREF_REPORT.md` + `STUB_CANDIDATES.TXT`:

- 160,468 printable strings; 3,492 referenced by absolute pointers.
- 354 distinct function names across reference ports; 100 entries in our
  `5DS.114/stubs.S` (vs 250 for `200D.101`, 132 for `5D4.133`).
- 236 DIGIC-6 reference function names examined; 53 have a string anchor
  in the 5DS ROM, 6 of those resolve to candidate code addresses
  (`SetGUIRequestMode -> 0xFE6DFEF8`, `GetSizeOfMaxRegion -> 0xFE8ADA3C`,
  `GetMemoryAddressOfMemoryChunk -> 0xFE443938`,
  `SRM_AllocateMemoryResourceFor1stJob -> 0xFE43D23C`,
  `smemShowFix -> 0xFEEB233C`, `take_semaphore -> 0xFE498644`).
- 398 / 398 live ROM targets labelled by nearby diagnostic strings.

**The 10 UNVERIFIED stubs are a stronger Err 70 suspect than the dump.**
`stubs.S` explicitly warns they "will link but WILL CRASH at runtime".
ROM bytes confirm it: `mpu_recv = 0xFE54B4AA` lands inside
`StartLnFirmUpdatingApp CreateDialogBox(%#x)\x00` (pure ASCII),
`CancelTimer = 0xFE46D864` is `00 20 70 bd` (a function *epilogue*, real
entry at +8 = `0xFE46D86C` = `2d e9 f0 47` PUSH.W), while the good
`_FIO_OpenFile = 0xFE46DA6C` is `2d e9 f0 41` (valid Thumb-2 prologue).
`STUBS.TXT` will verify all 74 against the live mapping in one boot.

**On the three suggested tools (CHDK finsig / Alex's ARM console / bindiff):**
all three are *offline* methods and all three are aimed at the same gap -
our stub table is thin and partly wrong.  They are useful in that sense,
but there are hard constraints on this port:

| Tool | Verdict for 5DS 1.1.4 |
|---|---|
| CHDK `gensig`/`finsig` | Needs a reference camera's ROM dump + a verified stub list to *generate* signatures; signatures are ARM/DryOS-era and this port is Thumb-2/DIGIC 6.  The ML equivalent (`disassemblev7.pl [DIGIC 6..8]`, a1ex's "Tutorial: finding stubs", strings + literal-pool xrefs) is what `rom_xref.py` implements.  Do not expect finsig to run as-is. |
| Alex's ARM console / "hijack values" | Hijack values are for the *boot* stage (`HIJACK_INSTR_ADDR`, `cstart`, `init_task`) - already solved here, autoexec boots and hooks run.  The console itself is an IPython/objdump disassembly browser; its useful part (xrefs, function boundaries) is covered by `rom_xref.py`, Ghidra/radare2, or `arm-none-eabi-objdump`. |
| Binary diff (bindiff) | Potentially the highest value, because `5DSR.112` is the same sensor/board and 5D4/7D2/80D share DIGIC 6 code.  **But we only have one ROM dump (`5DS/dump/ROM1.BIN`)** - no reference firmware image exists in this tree, so a real byte-level diff cannot be produced yet.  `rom_xref.py` section 3 is the reference-less substitute: transfer *names* via diagnostic strings and resolve their literal-pool xrefs.  To do a true bindiff, first dump 5DSR 1.1.2 or 5D4 1.3.3 ROM (`ML/LOGS/ROM*.BIN`) and diff against `ROM1.BIN` with Ghidra Version Tracking / BinDiff / radare2 `radiff2`. |

**Build:** same `msys64 make` + `ARM_BINPATH` + `READELF` overrides as 11.10.
Main firmware, sym and bench module complete before the harmless
`rst2html` module-build failure.

**Assets (flashed to the card 2026-12-07 19:30):**

| File | Size | MD5 |
|---|---|---|
| `autoexec.step82.bin` | 445984 B | `d1bd4035b3d5dc4ec6e43dc5ba60ebd6` |
| `5DS_114.step82.sym` | 35312 B | `3facb87f4934719b9d6380f519b31a3f` |
| `bench.step82.mo` | 29332 B | `9abdb774c491c5c024ace4509f6ea0c9` |

Full-file u32 XOR = 0 (bootable).  `introspect_run` moved again
`0x001F0610` -> `0x001F0660`, so the `.sym` MUST be updated.  Stale
`INTRO/PROPS/HOOKS/MEMXREF/MEMIDX.TXT` were removed from the card so the
next run's output is unambiguous; expect **seven** `.TXT` files now
(+ `GUI.TXT`, `+ STUBS.TXT`).  Step 82 is **not yet verified on the body**.

---

## 11.12 Step 83 - stop guessing, bisect the auto dump out

**On-camera result (step 82, 2026-12-07 19:46, `logs/step82-oncamera-20261207-1946/`).**
All SEVEN files landed cleanly, including the two new ones:
`INTRO.TXT` (`t_ms=24424`, `A:/=0 B:/=1`, corrected ROM base text),
`PROPS.TXT` (128 events / 63 distinct IDs, 246 notifications seen),
`HOOKS.TXT` (`gui_evt 971`, `gui_key 94`, `prop 246`, `newtask 41`,
`lv 0`), `GUI.TXT` (7 event slots, slot 2 = 564, slot 4 = 400),
`STUBS.TXT` (74 live stub reads), `MEMXREF.TXT` (630 pointers / 392
targets) and `MEMIDX.TXT`.  The silent dump worked exactly as designed.

The tester reported: **TRASH did not open the ML menu, and switching to
movie mode flapped the mirror two or three times before Err 70.**  At the
dump instant `is_movie=0` and `lv=0`, i.e. the body was still in stills
mode; the Err 70 happened *after* the mode switch.

**Three root-cause hypotheses, all falsified.**  step 80 -> 81 removed
~800 card writes down to 5 (symptom unchanged).  step 81 -> 82 removed
both `bmp_printf` calls (symptom unchanged).  Two more suspects were
checked and cleared offline: `GUISTATE_IDLE 4` only applies to
`CONFIG_5DC` (5DS takes the `0` branch, matching the live `gui_state=0`),
and every `mpu_recv` / MPU-logging call site in `src/log-d678.c` sits
inside `#if 0` and is never compiled.

**The decisive evidence is the git history, not another guess.**  Comparing
`2a8e20e` (step 79, the last build that could open the ML menu) with
`468a876` (step 80) gives 7 files, **955 insertions and zero deletions**:

```
 README.en.md                      |  54 +++
 README.md                         |  43 +++
 modules/bench/bench.c             |  31 +++
 platform/5DS.114/PORTING-NOTES.md | 100 ++++
 src/init.c                        |  14 ++
 src/property.c                    | 277 +++++++
 tools/introspect_parse.py         | 436 +++++++
```

`property.c`'s 277 lines are inert unless called, `bench.c` only runs after
the menu is open, and the rest is docs/tooling.  The **only new runtime
behaviour** is the 14 lines in `init.c`: the parked task calling
`introspect_run()` at tick 4 (later tick 6).  Steps 80, 81 and 82 all
changed the *inside* of that function and never removed *the call*.  That
is the single uncontrolled variable shared by all three Err 70 boots.
The leading mechanism is FIO card I/O and/or the 512 KB RAM sweep running
from a parked task's context at a fixed moment after boot, colliding with
Canon's storage/GUI tasks.

**Step 83 therefore changes exactly one thing**: `features.h` defines
`CONFIG_BRINGUP_NO_AUTO_INTROSPECT`, which compiles the `tick == 6` call
out.  `introspect_run()` stays linked (`0x001F0660` in the sym) so
`Debug -> Benchmarks -> Runtime Introspection` still works manually once
the menu is reachable.  Verified with
`arm-none-eabi-nm -u build/init.o`: **no `introspect_run` reference left**.
Nothing else was touched - no stub edits, no new data files, no feature
changes - so this boot is a clean A/B against step 79.

**Offline results from the step 82 data (no camera needed).**

`tools/stub_verdict.py` (new) reclassifies the 74 live stub reads,
because the on-camera `UNKNOWN_CHECK` verdict is deliberately
conservative and wrongly flagged valid code:

| verdict | count |
|---|---|
| `OK` (Thumb / Thumb-2 prologue at +0) | 41 |
| `ARM_VENEER` (`LDR PC,[PC,#-4]` import thunk - valid) | 13 |
| `NEEDS_CHECK` (no prologue at +0, one nearby) | 12 |
| `UNKNOWN` (no prologue in a +/-64 B window) | 6 |
| `MISALIGNED` (epilogue at +0) | 1 |
| `ASCII_BAD` (**confirmed broken**) | 1 |

- **74 / 74 live byte windows MATCH `ROM1.BIN`**, 0 DIFF - an independent
  confirmation that the `0xFE000000` load base fixed in 11.11 is right.
- The single confirmed broken stub is `mpu_recv = 0xFE54B4AA`, whose bytes
  are `696E6741707020437265617465446961` = `"ingApp CreateDia"` - pure
  ASCII.  It is not called by this build, but calling it would jump into
  data.
- `STUB_FIXES.TXT` lists 13 candidate address corrections found by
  searching a +/-64 B ROM window for the nearest real prologue, e.g.
  `CancelTimer 0xFE46D864 -> 0xFE46D868 (+4)`, `mpu_send -> +22`,
  `GetFirstChunkFromSuite -> +2`.  These are **candidates, not applied**;
  applying them would change a second variable and spoil the bisect.
- `tools/rom_xref.py` on the step 82 `MEMXREF.TXT`: 3492 anchored
  strings, 236 DIGIC-6 reference names, 53 with ROM anchors, **392/392
  live targets labelled**.  Reports: `ROM_XREF_REPORT.md`,
  `STUB_CANDIDATES.TXT`, `STUB_VERDICT.md`, `INTRO_SUMMARY.md`.

**How to read the next boot (the actual experiment).**

| outcome | conclusion | next step |
|---|---|---|
| TRASH opens the ML menu AND no Err 70, in stills and in movie mode | the parked-task auto dump was the cause | re-introduce introspection only as a manual, GUI-context action; never from the parked task |
| menu still will not open, or Err 70 still appears | the call was innocent; the cause is earlier (step 76 `CONFIG_BRINGUP_ALL_FEATURES_TRIAL` / the 79-feature set / movie mode itself) | revert to the step 79 feature baseline, then add features back in groups |

**Note on the key:** 5DS uses the plain `BGMT_TRASH` branch in
`menu.c` (`handle_buttons` -> `give_semaphore(gui_sem)`), not the 500 ms
long-press variants behind `CONFIG_850D` / `CONFIG_EOSM`.  A short press
should work.  `HOOKS.TXT` shows `gui_key 94`, so key events do reach the
ML hook - the menu task is not being released, which fits the "parked
task holds a Canon resource" theory.

**Assets (flashed to the card 2026-12-07 19:57):**

| File | Size | MD5 |
|---|---|---|
| `autoexec.step83.bin` | 445984 B | `5e53a67efe88fbe5e185aad0b0de15c4` |
| `5DS_114.step83.sym` | 35312 B | `7a303e1626981a19bb1a7587132f4885` |
| `bench.step83.mo` | 29332 B | `9abdb774c491c5c024ace4509f6ea0c9` |

Full-file u32 XOR = 0 (bootable).  Stale `INTRO/PROPS/HOOKS/GUI/STUBS/
MEMXREF/MEMIDX.TXT` were removed from the card: **this build should
produce NO new .TXT files at all**.  That absence is itself a signal that
the auto dump is gone.  Step 83 is **not yet verified on the body**.

---

## 11.13 Step 84 - stop debugging, return to the last confirmed-good binary

**On-camera result (step 83, 2026-12-07 20:18, `logs/step83-oncamera-20261207-2018/`).**
Card MD5 `5e53a67efe88fbe5e185aad0b0de15c4` confirmed the step 83 build was
really flashed, and **zero** `INTRO/PROPS/HOOKS/GUI/STUBS/MEMXREF/MEMIDX.TXT`
were produced - the parked-task auto dump was genuinely compiled out.  The
tester still reported: **TRASH does not open the ML menu and Err 70 remains.**
That falsifies the fifth and last introspection-related hypothesis.

`B2.TXT` from this boot is the last free diagnostic (it is the always-on
heartbeat log, not introspection) and it narrows the failure further:

- `PB count=0x00000030` / 22 distinct `PB key` values including `0x1D` -
  48 key presses reached ML's hook.  Key delivery is not the problem.
- `H key=0x000000B5` (181), `H gui=0x000009A5` (2469), `H prop=0x00000122`
  (290) - GUI events keep arriving; `menu_task` simply never gets released.
- `0T end:...` lines are **not** crashed tasks: they come from
  `src/init.c:1061` `boot_log_pair("0T end:", task->name)` in the task
  override loader, i.e. normal boot logging.
- `OVL.TXT`: `should_run=0`, `draw_call=0`, `draw_pass=0`,
  `shouldrun_hit=4`, `lv=0` - the overlay gate decided not to draw, which
  matches a body that never entered LiveView during this boot.

**Five falsified hypotheses (all mine, in order):** card I/O volume
(80 -> 81), `bmp_printf` into Canon GUI VRAM (81 -> 82), `GUISTATE_IDLE=4`
(CONFIG_5DC only) / `log-d678.c` MPU hooks (all inside `#if 0`), the
parked-task `introspect_run()` call itself (82 -> 83), and by extension every
variant of the introspection payload.  `git diff 2a8e20e..22bbd23` is
6 runtime files / 569 insertions / 1 deletion; reverting all of them still
would not touch `features.h`'s `CONFIG_BRINGUP_ALL_FEATURES_TRIAL`.

**Method change: no more hypothesis-driven patches.**  The last build the
tester confirmed with "no problem" is **step 75** (`1b5826e`, 12 `FEATURE_*`
macros, LV OSD only).  Step 76 raised that to the 79-feature upstream set
and the menu was never re-confirmed afterwards; steps 77-83 were all built
on top of that unverified base.  `features.h` documents the intended escape
hatch at the very top: *"Undefine this one macro to return the port to the
step 75 (12-macro) build."*

**Step 84 therefore does three things, and then stops:**

1. `features.h`: `CONFIG_BRINGUP_ALL_FEATURES_TRIAL` is commented out, and
   the step 83 `CONFIG_BRINGUP_NO_AUTO_INTROSPECT` bisect switch is removed.
   `src/init.c`, `src/property.c`, `src/gui.c` and `modules/bench/bench.c`
   are reverted to `2a8e20e` (step 79); `src/intro_stubs.h` is deleted.
   **No introspection code remains in the firmware at all.**  The offline
   tools under `tools/` stay in the tree for the data already collected.
2. `platform/5DS.114/consts.h`: `ARROW_MODE_TOGGLE_KEY "RATE"` was added by
   step 76 and does not exist at step 75.  With the full feature set off,
   `FEATURE_ARROW_SHORTCUTS` is undefined and `src/menuindex.c:129` raises
   `#error Please remove unused definition of ARROW_MODE_TOGGLE_KEY`.  The
   define is now scoped to `CONFIG_BRINGUP_ALL_FEATURES_TRIAL ||
   FEATURE_ARROW_SHORTCUTS`, which is also correct if the full set returns.
3. Rebuild verification: main firmware is **320256 B - exactly the same size
   as the original step 75 image**, full-file u32 XOR = 0, sym has 1233 lines
   and **no `introspect_run`**.  The module phase still stops at the known
   missing `rst2html` (environment-only, main firmware unaffected).

**What is actually on the card (2026-12-07 20:30):** NOT the freshly built
step 84 image, but the **verbatim original step 75 binary**, so the body runs
the exact bytes the tester already approved:

| card path | size | MD5 | purpose |
|---|---|---|---|
| `autoexec.bin` | 320256 B | `133db1467f1d27813657fca2db02a784` | step 75 original, ACTIVE, XOR=0 |
| `autoexec.step84.bin` | 320256 B | `ab9dc1043f769e135eaebb073e944aaa` | freshly built, no introspection, FALLBACK, XOR=0 |
| `ML/MODULES/5DS_114.sym.step83` | - | - | disabled (was step 83 sym) |
| `ML/MODULES/bench.mo.step83` | - | - | disabled (was step 83 bench) |

Module files were renamed to `.step83` so no `.mo` / `.sym` is present:
step 75 predates these modules, and a mismatched symbol table is one more
avoidable variable.  `B2.TXT` / `OVL.TXT` remain (tiny always-on heartbeat,
overwritten each boot); no `INTRO/PROPS/HOOKS/GUI/STUBS/MEMXREF/MEMIDX.TXT`
exist on the card.

**Introspection is closed.**  Three on-camera boots already delivered more
than enough offline material: 7 `.TXT` formats, 128-event prop ring, 41
named tasks, 630 RAM->ROM pointers (392 labelled targets), 74 live stub
byte windows (74/74 matching `ROM1.BIN`, confirming the `0xFE000000` load
base), 1 confirmed-broken stub (`mpu_recv`) and 13 candidate corrections.
`tools/introspect_parse.py`, `rom_xref.py`, `stub_verdict.py` and
`gen_intro_stubs.py` remain as offline tools.  **The tester is no longer
asked to collect data on a boot.**

**Next boot is a single yes/no check, with no data to bring back:**

1. Stills mode, power on, wait only a few seconds (no 30/40 s dump window
   exists any more).
2. Short-press TRASH -> does the ML menu open?
3. Switch to movie mode -> any mirror flapping / Err 70?

| outcome | conclusion |
|---|---|
| menu opens, no Err 70 | step 76's 79-feature set (or one of its DIGIC 6 backends) broke the menu; add features back in small groups, verifying the menu after each group |
| menu still will not open | the cause predates step 76 or is environmental (card, config, body state); next move is a clean `ML/SETTINGS/MAGIC.CFG` and a card reformat, not another firmware patch |

Note this rollback temporarily removes the 79-feature set, the UHS-I /
single-SD / SD-overclock diagnostics and all introspection.  Nothing was
lost: every change is in git history and can be re-applied selectively once
the menu is stable again.  Step 84 is **not yet verified on the body**.

---

## 11.14 Step 85 - baseline confirmed, first feature group added back

**The rollback worked.**  On-camera photo (2026-12-07 20:38) shows LiveView
running with ML's histogram in the top-right corner, no Err 70, and the
`Error loading 'ML/MODULES/5DS_114.sym': File does not exist` line that the
test made visible.  So step 75's 12-macro build is a working baseline on
this body - the first time since step 76 that the menu has been confirmed
good.

**The sym error is a side effect of the rollback, not a fault.**  The module
files were renamed to `.step83` to avoid a stale symbol table.  Fixing it
also produced a useful measurement: **step 75 original and the freshly built
step 84 differ in only 26 bytes out of 320256 (0.008%)** - 15 short ranges,
all in the header / version-string area (`0x75`..`0x9e`, `0x3b972`, `0x4e2fc`).
The code section is byte-identical, therefore **symbol addresses are
identical** and `5DS_114.step84.sym` can be dropped in as-is.  The card now
carries it and the loader line is gone.

**First feature group (deliberately minimal).**  Selection rule: read-only
or draw-only, no Canon state written, no new stub, no `CONFIG_MOVIE` /
`CONFIG_RAW_*` / `CONFIG_PROP_REQUEST_CHANGE` dependency.  That keeps the
menu task and the storage tasks untouched - the two things that broke at
step 76.

| feature | where | why it is safe |
|---|---|---|
| `FEATURE_FOCUS_PEAK` | `src/zebra.c` | reads the LV frame, draws on the OSD layer; needs only `FEATURE_GLOBAL_DRAW` + the LV frame pointer (fixed at steps 74/75) |
| `FEATURE_SHOW_FREE_MEMORY` | `src/mem.c` | read-only RAM accounting |
| `FEATURE_SHOW_CPU_USAGE` | `src/tasks.c`, `src/shoot.c` | read-only scheduler counters |
| `FEATURE_SHOW_CMOS_TEMPERATURE` | `src/debug.c` | read-only prop |

`src/mem.c` only `#undef`s `FEATURE_SHOW_FREE_MEMORY` under
`CONFIG_INSTALLER`, which is not defined here, so it stays on.

**One landmine removed.**  `mpu_recv = 0xFE54B4AA` is deleted from
`stubs.S`.  The step 82 live dump proved it lands inside
`"StartLnFirmUpdatingApp CreateDialogBox(%#x)"` - pure ASCII.  Nothing in
this build referenced it (`src/log-d678.c`'s uses are all inside `#if 0`),
and the link resolves cleanly, so removal costs nothing and prevents a
future feature from jumping into string data.  The 13 other candidate
corrections in `STUB_FIXES.TXT` are deliberately **not** applied: the step 75
build works, so the stubs it actually calls are correct, and blindly
re-pointing the rest would risk breaking working code for no gain.

**Build:** main firmware **330048 B** (step 75 was 320256 B; +9792 B is the
focus-peaking and info-display code), full-file u32 XOR = 0, sym 1234 lines
with `focus_peaking_*` present and no `introspect_run`.  Module phase still
stops at the known missing `rst2html` (environment only).

**On the card (2026-12-07 20:56):**

| card path | size | MD5 | role |
|---|---|---|---|
| `autoexec.bin` | 330048 B | `a772fefd7194877b6cb3922056f80445` | step 85, ACTIVE, XOR=0 |
| `autoexec.step75.bin` | 320256 B | `133db1467f1d27813657fca2db02a784` | step 75 original, FALLBACK, XOR=0 |
| `ML/MODULES/5DS_114.sym` | - | `fac1cbb5f99e1641ef041d47f00fb4d7` | step 85 sym |

Rollback is a single rename: `autoexec.step75.bin` -> `autoexec.bin`.
No module `.mo` is present, so the symbol table has nothing to resolve and
cannot cause a boot failure either way.

**Feature roadmap (each group is one boot, one variable):**

| group | contents | gate | risk |
|---|---|---|---|
| 1 (done) | focus peak, free memory / CPU / CMOS readouts | none | very low |
| 2 | `FEATURE_LEVEL_INDICATOR` (zebra.c), LV display presets, anamorphic/defishing preview | `FEATURE_GLOBAL_DRAW` | low |
| 3 | exposure family: ISO / shutter / aperture / WB / HDR bracketing | **`CONFIG_BRINGUP_PROP_WRITE`** - starts writing Canon properties | medium-high; this is the switch step 76 had on when the menu broke |
| 4 | intervalometer, bulb timer, trap focus, motion detect | group 3 + shutter control | medium |
| 5 | REC indicator, movie logging, bitrate | **`CONFIG_MOVIE`** (not defined yet) | medium-high |
| 6 | RAW / MLV | EDMAC + RAW backend (not ported) | highest |

Group 3 is the interesting experiment: `CONFIG_PROP_REQUEST_CHANGE` is
currently `#undef`'d (line ~812), and step 76's build had it enabled via
`CONFIG_BRINGUP_ALL_FEATURES_TRIAL`.  If enabling it alone reproduces the
unreachable menu / Err 70, that pins the step 76 regression on
`prop_request_change` (0xFE465CE2) rather than on the feature count - a much
more actionable result.

**On "re-capture introspection if something is missing":** nothing is
missing for groups 1-4.  `PROPS.TXT` (128 events / 63 IDs), `HOOKS.TXT`
(52 gates, 41 tasks), `MEMXREF.TXT` (630 pointers / 392 labelled targets),
`STUBS.TXT` (74 live windows, 74/74 matching ROM) and `STUB_VERDICT.md`
cover UI, exposure, timing and focus work.  Groups 5-6 (movie / RAW) are the
only ones that would need new data, because `mvr_config`, the EDMAC channel
table and the RAW frame layout have no symbols in `ROM1.BIN` - that is a
future, separate collection task, not something to do now.

Step 85 is **not yet verified on the body**.

---

## 11.15 Step 86 — second group: the read-only / draw-only half of the menus

The tester confirmed step 75 is good ("this version is fine", IMG_20261207_203846.jpg:
LV picture, ML histogram running top right, no Err 70) and asked to start
porting whatever the collected data supports, re-capturing only what is
genuinely missing.  Step 85 (focus peaking + memory/CPU/CMOS readouts) was the
first group; this is the second.

### 11.15.1 The selection rule, applied mechanically

Rather than picking features by eye — which is what produced step 76's
79-feature build and the unrecoverable regression — every one of the 79
upstream features was put through three filters.  A feature is admitted only
if **all three** hold:

1. **It never calls `prop_request_change()`.**  Those are exactly the features
   behind `CONFIG_PROP_REQUEST_CHANGE` in `all_features.h`, and writing a
   Canon property through `0xFE465CE2` has never been verified on this body.
   The whole family is group 3.
2. **It never writes a DIGIC register through `EngDrvOut()`.**  Every
   `0xC0F14xxx` address in `tweaks.c` — saturation `0xC0F140c4`, brightness /
   contrast `0xC0F141B8`, display gain, the `0xC0F14080` palette block — is a
   DIGIC 4/5 address inherited from 5D3.  DIGIC 6 moved that register file.
   Writing a 5D3 register on a 5DS is a guess, and a wrong register write is
   exactly the fault class that produces Err 70.  Held back:
   `FEATURE_LV_SATURATION`, `FEATURE_LV_BRIGHTNESS_CONTRAST`,
   `FEATURE_LV_CRAZY_COLORS`, `FEATURE_LV_DISPLAY_GAIN`,
   `FEATURE_DIGIC_FOCUS_PEAKING`, `FEATURE_COLOR_SCHEME`.
   (`_EngDrvOut` is not even in `stubs.S`, so `FEATURE_COLOR_SCHEME` would
   also fail to link — see 11.15.3.)
3. **It needs neither the RAW/EDMAC backend nor the audio backend.**  Neither
   is ported.

What survives is menus that only *read* Canon state and draw on ML's own OSD
layer, plus ML-internal bookkeeping.  None of them can corrupt a Canon
structure because none of them touch one.

### 11.15.2 What went in (17 features)

| Menu | Feature | What it does |
|---|---|---|
| Debug | `FEATURE_SHOW_TASKS` | task list with state, CPU%, stack |
| Debug | `FEATURE_SHOW_GUI_EVENTS` | Canon GUI event stream, read-only |
| Debug | `FEATURE_SHOW_IMAGE_BUFFERS_INFO` | image buffer pointers |
| Debug | `FEATURE_SHOW_EDMAC_INFO` | EDMAC channel table, read-only |
| Debug | `FEATURE_DONT_CLICK_ME` | page of harmless buttons |
| Display | `FEATURE_CLEAR_OVERLAYS` | hide every overlay with one key |
| Display | `FEATURE_OVERLAYS_IN_PLAYBACK_MODE` | overlays survive playback |
| Display | `FEATURE_SCREEN_LAYOUT` | OSD origin/size for HDMI + LCD |
| Display | `FEATURE_IMAGE_POSITION` | shift the OSD rectangle |
| Display | `FEATURE_UPSIDE_DOWN` | flip the OSD |
| Display | `FEATURE_LV_FOCUS_BOX_AUTOHIDE` | hide AF box after a timeout |
| Display | `FEATURE_FLEXINFO` | focus distance / DOF / hyperfocal text |
| Display | `FEATURE_STICKY_DOF` | keep DOF display after half-shutter |
| Display | `FEATURE_STICKY_HALFSHUTTER` | keep half-shutter state visible |
| Display | `FEATURE_WARNINGS_FOR_BAD_SETTINGS` | warn on conflicting settings |
| Playback | `FEATURE_SET_MAINDIAL` | remap the scrollwheel |
| Playback | `FEATURE_QUICK_ERASE` | one-key erase |

That is 17 new macros; the build now carries 33 features in total (16 from
steps 75/85 + 17 here).

### 11.15.3 Two features were blocked by missing per-camera constants

Both compile-failed for the same underlying reason: `platform/5DS.114/gui.h`
has the button codes that were **actually observed on hardware** (MENU 6,
INFO 7, Q 0x1d, SET 4/5, and `BGMT_PRESS_ZOOM_IN` 0x12), but the *release*
codes for the magnify buttons were never seen, so they are still commented
out.  `0x13` is already taken by `BGMT_PICSTYLE`, so "release = press + 1"
cannot be assumed.

| Feature | Missing | Consequence if forced |
|---|---|---|
| `FEATURE_QUICK_ZOOM` | `BGMT_UNPRESS_ZOOM_IN/OUT`, `IMGPLAY_ZOOM_LEVEL_ADDR`, `IMGPLAY_ZOOM_LEVEL_MAX` | wrong zoom steps, or zoom that never releases |
| `FEATURE_MAGIC_ZOOM` | `BGMT_UNPRESS_ZOOM_IN` (`zebra.c:3313`) | Magic Zoom toggles on press **and** on release, i.e. net no-op |

Fixing these needs **one more button dump**: press and release both magnify
buttons while `B2.TXT` is logging.  `B2.TXT` already captured 168 events, but
none of them came from the zoom rocker — the codes present are 0x50, 0x51,
0x0D (auto-repeat), 0x37, 0x5D, 0x5F, 0x61, 0x62 and 0xFFFFFFF9.  This is the
one concrete piece of data the port is short of, and it is a 30-second job on
the body.

### 11.15.4 `task_max` — a real symbol that does not exist on DIGIC 6

`FEATURE_SHOW_TASKS` declares `extern unsigned int task_max;` and every other
port satisfies it with a stub pointing at a fixed RAM global
(`5D3.113/stubs.S`: `NSTUB(0x25114, task_max)`).  There is no such global on
this body: the value is a **field of the cstart struct** that
`boot-d678.c` receives in `r0`, which is why nothing here needed the symbol
until the task list was compiled.  The link failed with
`undefined reference to 'task_max'` from `tasks.c:288`.

Rather than invent a RAM address, the measured field is published:

- `src/init.c` — `uint32_t task_max;` under `#ifdef CONFIG_5DS`
- `src/boot-d678.c` — `task_max = dryos->task_max;` right next to the existing
  `ml_dryos_task_max = dryos->task_max;`

Same source, so the task-list menu and the boot log can never disagree.  The
symbol lands in ML's own BSS (`0x00234b94`), not in Canon's RAM.

### 11.15.5 Correction to the group 5 entry in 11.14

11.14 lists group 5 (REC indicator, movie logging, bitrate) as blocked on
"`CONFIG_MOVIE` — not defined yet".  **That is wrong.**  `internals.h:38`
already has `#define CONFIG_MOVIE`, and `CONFIG_LIVEVIEW` above it.  What is
actually missing for the movie family is the *bitrate backend*
(`src/bitrate-5d3.c` / `bitrate-6d.c` are per-camera, there is no 5DS one) and
the `mvr_config` layout, not the feature gate.  `FEATURE_FPS_OVERRIDE` does
have a per-camera file (`platform/5DS.114/fps-engio_per_cam.c`), so it is a
genuine candidate once its register base is checked against 11.15.1 rule 2.

### 11.15.6 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **349184 B**, MD5 `cda21838f762570f763dad40d02b2a47`, XOR = 0 ✅ |
| `5DS_114.sym` | 1270 lines (was 1234), MD5 `fadc903a9a1008f42923233ff8b2acac` |
| size delta | step 75 320256 → step 85 330048 → step 86 349184 (+19136) |
| introspection symbols | 0 (grep `introspect` on the sym: no hits) |
| `MAKE_EXIT` | 2 — modules only, `rst2html` missing (`python-docutils`), unchanged since step 45 |

**Not verified on the body.**  Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 349184 | `cda21838…` | step 86, enabled |
| `autoexec.step86.bin` | 349184 | `cda21838…` | same file, named copy |
| `autoexec.step85.bin` | 330048 | `a772fefd…` | fallback 1 |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback 2 (confirmed good) |

Rollback is a single rename.

### 11.15.7 What this build is actually testing

Two things at once, which is one too many — but they are cheap to separate:

1. **Does the menu still open?**  If yes, "too many features" was never the
   step 76 problem, and group 3 can be attacked stub by stub.
2. **Does Err 70 stay away when switching to movie mode?**  Same conclusion.

If it *does* regress, the 17 features split cleanly in half for a 2-build
bisect that costs two minutes of compile time each:

- **86a** = Debug menu only (5 features, all read-only)
- **86b** = Display + Playback (12 features, all draw/remap only)

---

## 11.16 Step 87 — the build tag, because "same as last time" is not a test result

### 11.16.1 The problem this solves

The report on step 86 was: *"booted, same as the previous version"*.  That is
the sixth flash in a row whose outcome had to be inferred rather than read,
because **nothing on the camera says which build is running**:

- `build_version` is `"2026-12-07.5DS.114"` — the *date*.  Every build made
  today has the same one.  It cannot distinguish step 85 from step 86 from
  step 87.
- The version page exists (`menu_show_version()`, menu.c:6103) but it only
  appears when the **Help** menu is active, which is three keypresses deep —
  and is unreachable at all in exactly the failure mode this port keeps
  hitting (menu will not open).
- `build_id` (`c5ece33 dev`) is a commit hash, accurate but not readable at a
  glance and not stable while work is uncommitted.

So the step number is now a first-class string, and it is drawn where it can
be seen without entering anything.

### 11.16.2 Three places, one macro

`platform/5DS.114/features.h`:

```c
#define ML_BUILD_TAG      "s87"
#define ML_BUILD_TAG_FULL "ML 5DS 1.1.4 " ML_BUILD_TAG
```

**Bump `ML_BUILD_TAG` on every build.**  It is the only reliable way to tell a
successful flash from a silent no-op — the card can hold four `autoexec*.bin`
files and the body gives no other feedback.

| Where | What it shows | When |
|---|---|---|
| LiveView frame, bottom right | `ML 5DS 1.1.4 s87` | first 10 s of LV (default), or always |
| ML menu → Debug → **Build badge** | the full tag, and the on/off/always switch | always |
| ML menu → Help | tag on its own first line, above version / commit / build date | when Help is open |

### 11.16.3 Why it hangs off `draw_ml_topbar()`

The badge is drawn from `draw_ml_topbar()` (lens.c:666), which is reached from
`update_lens_display(1,0)` at `zebra.c:4329` — the loop that already refreshes
the LV info bar every 100 iterations.  Two properties follow, both wanted:

1. **It rides a path that is already proven.**  `bmp_printf` on the OSD layer
   has worked since step 36; no new drawing primitive is introduced.
2. **It is independent of `lvinfo`.**  It deliberately does *not* register as
   an lvinfo item.  Its job is to be readable when something else is broken,
   so it must not depend on item layout, priority, or the per-item menu
   switches.  If the badge is missing but the menu opens, the OSD path is
   fine and something narrower is wrong; if the badge is missing *and* the
   menu is gone, the OSD path itself is the finding.

### 11.16.4 Default is 10 seconds, not "always"

Step 42 already established the rule for this body: in shooting mode every
corner of the 5DS frame is taken by Canon's own furniture, and a permanent
block reads as a rendering fault rather than as an overlay.  So the default is
`1` = draw for the first 10 s after LiveView starts, which is long enough to
read the tag and confirm the flash and short enough not to be in the way.

`ml_badge` is a normal config int (`CONFIG_INT("ml.badge", ml_badge, 1)`), so
the Debug menu row has three states: `off` / `first 10s of LV` / `always`.
Use `always` while bisecting.

Placement is `y = 480 - font_small.height - 1`, right-aligned.  That band is
empty unless the free-space indicator is on, and when it is, the two stack
rather than overlap (the indicator sits at y=452).

### 11.16.5 Small collateral fix

`menu_clean_footer()` sized the footer as `font_med.height * 3 + 2` for the
Help page.  The tag adds a fourth line, so the height is now `* 4 + 2` under
`ML_BUILD_TAG`; without that the tag would be clipped by the menu list.

### 11.16.6 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **349664 B** (+480 over step 86), MD5 `37f7077ae979056605c1bf03b0387298`, XOR = 0 ✅ |
| `5DS_114.sym` | 1272 lines, MD5 `97849f12780206bf0f74bd31c8e8c549` |
| strings in image | `ML 5DS 1.1.4 s87` @ 0x0444B1, `16112be` @ 0x000075, `Build badge` @ 0x044F4C, `first 10s of LV` @ 0x044F95, `ml.badge` @ 0x04719C |
| `MAKE_EXIT` | 2 — modules only, `rst2html` missing, unchanged |

Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 349664 | `37f7077a…` | step 87, enabled |
| `autoexec.step87.bin` | 349664 | `37f7077a…` | same file |
| `autoexec.step86.bin` | 349184 | `cda21838…` | fallback 1 |
| `autoexec.step85.bin` | 330048 | `a772fefd…` | fallback 2 |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback 3 (confirmed good) |

### 11.16.7 What step 86 established

The step 86 report was "same as the previous version", i.e. **no regression
from adding 17 features at once** — menu opens, no Err 70.  Combined with step
85 (4 features, also clean), that is 21 features added back over the step 75
baseline with no change in behaviour, and it retires the hypothesis that step
76 broke because "79 features was too many".

The remaining difference between step 76 and step 86 is now narrow, and it is
exactly the three filters in 11.15.1.  Group 3 (`CONFIG_PROP_REQUEST_CHANGE`)
is therefore the prime suspect and the next thing worth one flash.

---

## 11.17 Step 88 — the badge was invisible, and the card said so

### 11.17.1 The report and the evidence

Report on step 87: *"no [badge], looks like it is still the s7x version."*

The card disagreed, and it was right.  `ML/SETTINGS/MAGIC.CFG` — written by the
camera itself, not by me — began:

```
# Magic Lantern 2026-12-07.5DS.114 (16112be dev)
# Built on 2026-12-07 13:17:19 UTC by jw@DESKTOP-37G94JM
# Configuration saved on 2026/12/07 13:32:36
disp.mode.x = 199
```

`16112be` is step 87's commit and `13:17:19 UTC` is 21:17 local, i.e. the
minute the card was written.  `B2.TXT` was rewritten at the same boot and
contains the whole bring-up sequence, fonts included.  **So step 87 was
running.**  The badge was simply not on the screen.

### 11.17.2 Why

`draw_build_badge()` started its ten-second window on the first call, and the
first call is not the same moment as "the tester is looking at LiveView":
`draw_ml_topbar()` is also reached from the menu's transparent mode and from
early bring-up.  The window had expired before anyone looked at the frame.

This is a self-inflicted wound of exactly the kind this port keeps producing:
**one observation channel, and it was the fragile one.**  The build had been
proven three different ways on the card the whole time; nobody looked there
because nobody knew to.

### 11.17.3 Four channels now, and one of them cannot lie

| Channel | Survives | Shown |
|---|---|---|
| `B2.TXT` line 1 | everything — written before any display exists | every boot |
| LV frame, bottom right | broken menu, broken fonts | always (new default) |
| ML menu footer, bottom right | LV not running | every menu page, including submenus |
| ML menu → Help, first line | — | Help open |
| ML menu → Debug → Build badge | — | always, and controls the LV badge |

The `B2.TXT` line is the important one.  `boot_post_init_task()` now logs
`ML_BUILD_TAG_FULL` **before** `"P0 post_init entered"`, so the first line of
the boot log *is* the build identity.  If the firmware ran at all, that line
exists, and the card can be read from any PC without touching the camera.
"Did the flash take?" is no longer a question that requires an opinion.

### 11.17.4 Changes

- `features.h`: tag → `"s88"`.
- `lens.c`: `ml_badge` default `1` → `2` (always); the `1` = "first 10 s" mode
  now refuses to start its timer until `lv` is true; font `FONT_SMALL` →
  `FONT_MED` so it is readable at arm's length.
- `menu.c`: new `draw_menu_build_tag()`, drawn last in the menu pass so
  nothing paints over it, skipped only in transparent mode.
  `print_help_line()` reserves the tag's width so a long help line is not
  squeezed across it.
- `init.c`: `boot_log(ML_BUILD_TAG_FULL)` as the first line of `B2.TXT`.

### 11.17.5 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **349856 B**, MD5 `8712df973ca0b7c712c2c7f591a05be9`, XOR = 0 ✅ |
| `5DS_114.sym` | 1274 lines |
| `build_id` | `e6f6767 dev` |
| strings | `ML 5DS 1.1.4 s88` @ 0x043C6F; the string `s87` is gone from the image |

Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 349856 | `8712df97…` | step 88, enabled |
| `autoexec.step88.bin` | 349856 | `8712df97…` | same file |
| `autoexec.step87.bin` | 349664 | `37f7077a…` | fallback 1 |
| `autoexec.step86.bin` | 349184 | `cda21838…` | fallback 2 |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback 3 (confirmed good) |

### 11.17.6 The rule this establishes

**Never conclude "the build did not load" from the screen.**  Read
`B2.TXT` line 1.  Three separate times now a screen-only observation has been
read as a firmware fact and been wrong; the boot log has never once been
wrong, because it is written by the firmware itself before anything else can
interfere.

---

## 11.18 Step 89 — the menu the tester has been pressing for is the wrong menu

### 11.18.1 The photo settles it

`IMG_20261207_213356.jpg` (2026-12-07 21:33) shows the screen that the erase
key actually opens:

```
ML 5DS    firmware 1.1.4    bring-up port
  Overlay                     on
  Zebra                       on
  LV frame                    read
  Key codes                   assured
  Hooks                       41 tasks
INFO: ML overlays master on/off (Global Draw).
SET next   INFO toggle   Q/MENU close        last key 0xFFFFFFF9
```

That is `bringup_menu_demo_key()` / `mp_draw()` in `src/bmp.c` — the step 55
bring-up panel.  It is **not** the Magic Lantern menu.  The tester has been
reporting "still an s7x build" and was right every time: from step 64 until
now, that five-row panel was the only menu this port could reach.

The previous section's reading of `MAGIC.CFG` was correct but irrelevant: the
firmware *was* current, and its menu *was* the wrong one.  Both things were
true at once.

### 11.18.2 Why the real menu was unreachable

Two independent causes, each sufficient on its own:

1. **`CONFIG_BRINGUP_GUI_TASK_TAKEOVER` replaces `gui_main_task()`.**  The
   port's `ml_gui_main_task()` in `src/gui.c` receives Canon's events and
   dispatches them straight into the copied `GMT_FUNCTABLE`.  It never calls
   ML's `handle_buttons()`.  So `handle_ml_menu_erase()` (TRASH opens the ML
   menu), `handle_ml_menu_keys()` (MENU/SET/arrows) and every `FEATURE_*` key
   handler have been **dead code** in every build since step 59.

2. **The only bridge back was inside the step 76 master switch.**
   `src/gui.c` had the `handle_buttons()` call wrapped in
   `#ifdef CONFIG_BRINGUP_ALL_FEATURES_TRIAL`, and step 84 undefined that macro
   to return to the step 75 baseline.  Undefining it silently removed the
   official menu as well — with no compile error, no warning and no log line.

And on top of both, `bringup_menu_demo_key()` claims `0x0D` (TRASH) and returns
1, swallowing the event.  Even with the bridge restored, the panel and the real
menu would have fought over the same key.

This also explains step 76 retroactively.  Step 76 was the only build that ever
had the bridge enabled, and it was also the build where "the menu will not
open".  With the demo panel claiming TRASH *and* the bridge handing TRASH to
`handle_ml_menu_erase()`, the two UIs were racing for one key — a much better
explanation than "79 features was too many", which steps 85/86 had already
falsified.

### 11.18.3 What changed

| File | Change |
|---|---|
| `features.h` | new `CONFIG_BRINGUP_MENU_BRIDGE`, independent of the feature set and of `CONFIG_PROP_REQUEST_CHANGE` |
| `gui.c` | bridge guard is now `#if defined(CONFIG_BRINGUP_MENU_BRIDGE) \|\| defined(CONFIG_BRINGUP_ALL_FEATURES_TRIAL)` |
| `bmp.c` | bring-up panel moved from TRASH (0x0D) to **RATE (0x21)**; log labels `GB trash st/gm` → `GB rate st/gm` |

The panel is kept, not deleted: if the official menu cannot draw, RATE still
gets the tester a working five-row menu.  That is the difference between a
failed experiment and a bricked session.

### 11.18.4 What is now verifiable

`menu_init()` is called from `init.c:1228` and `B2.TXT` has carried
`05d menu_init ok` all along.  `menu_task` is created at `menu.c:5930` and
`gui_sem` at `menu.c:5553`.  `gui_state` defaults to 0 = `GUISTATE_IDLE`, which
is the value `handle_ml_menu_erase()` requires, so the TRASH guard passes even
if `PROP_GUI_STATE` never fires on this body.  Everything the official menu
needs was already live; only the event never arrived.

### 11.18.5 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **350048 B**, MD5 `113426ac7fe3697d4a6d51274d59fe12`, XOR = 0 ✅ |
| `build_id` | `a6fb142 dev` |
| strings | `ML 5DS 1.1.4 s89` @ 0x043CFF, `GB rate st` @ 0x0456C3 |

Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 350048 | `113426ac…` | step 89, enabled |
| `autoexec.step89.bin` | 350048 | `113426ac…` | same file |
| `autoexec.step88.bin` | 349856 | `8712df97…` | fallback 1 |
| `autoexec.step87.bin` | 349664 | `37f7077a…` | fallback 2 |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback 3 (confirmed good) |

### 11.18.6 The lesson

Two lessons, and the second is the expensive one.

1. **A feature switch that also gates a *plumbing* fix is a trap.**  The
   `handle_buttons()` bridge had nothing to do with the 79-feature set; it was
   parked under that macro for convenience.  Turning off features turned off
   the menu, and nothing in the build said so.
2. **The tester's screenshots were right and my log reading was right, and I
   still drew the wrong conclusion** because I never asked what the screen
   actually showed.  `MAGIC.CFG` proved the build was current; the photo proved
   the menu was the wrong one.  Asking "what do you see on screen" one round
   earlier would have saved three builds.

## 11.19 Step 90 — six markers, so the next failure names itself

### 11.19.1 What the last boot log actually said

`B2.TXT` from the tester's last session opens with `ML 5DS 1.1.4 s88`.  That
single line is worth recording, because it retroactively settles three
arguments at once:

- The boot-log channel works.  The tag is written by `boot_post_init_task()`
  before any display code runs, so it cannot be a drawing artefact.
- Step 88 was on the body and running.  It was not "the s7x build" in the sense
  of "the flash did not take" — it was a current build whose badge the tester
  could not see.
- Therefore the badge's absence was never about the badge.  Step 89 found the
  real reason (the wrong menu was open), and the log confirms the premise
  rather than the conclusion.

The same log carries `0D task_max=0x00000077` (the DIGIC 6 `task_max` shim from
step 86 resolving to 119 tasks) and `05d menu_init ok`, so `menu_init()` — and
with it `gui_sem` and `menu_task` — was reached on that boot.

Then the tail:

```
PB count=0x00000023
PB  key =0x00000037
...
PB  key =0x0000000D
PB  key =0x0000000D
...
```

`PB` is `bringup_menu_key_note()`, which runs inside `gmt_hook_0` — that is,
**only for keys `handle_buttons()` declined to consume**.  Twenty-three entries,
and `0x0D` (the erase key) among them, many times over.  In a build with the
bridge compiled in, a TRASH press in LiveView should never appear in that list:
`handle_ml_menu_erase()` returns 0, the takeover loop `continue`s, and
`gmt_hook_0` is never reached.  Every `PB key =0x0000000D` is therefore a
direct measurement of the step 88 defect — the erase key travelling straight
past ML to Canon and to the bring-up panel.

That is as far as a post-hoc log can take us.  It says the event escaped; it
cannot say where it would have stopped had the bridge been present.

### 11.19.2 The problem with a one-line fix

Step 89 is a preprocessor condition and two integer literals.  If it is still
wrong, the next boot is indistinguishable from the previous three: a body that
works, a screen showing something other than the menu, and a tester who has to
photograph it before anyone learns anything.

Three rounds of that is enough.  So the path from key press to `menu_open()`
now has six markers, and each gap between them names a distinct fault.

The markers are plain stores into a static array (`mmt_ev[16]` in `menu.c`),
written by whichever task is running at that instant — the GUI task for the
first four, `menu_task` for the last two.  No card access, no allocation, no
locks, nothing that can stall a button press.  The flush happens in the same
parked task that already writes the key, hook and property dumps
(`init.c`, the `(tick & 1) == 0` block), so it inherits a mechanism that has
been running since step 62.

### 11.19.3 The markers and what each gap means

| Marker | Written at | Meaning |
|---|---|---|
| `0x600` | `handle_buttons()` first call | the bridge is compiled in **and** reachable |
| `0x601` | `handle_buttons()`, `!ml_started` | bridge ran, ML had not finished loading |
| `0x100\|gui_state` | `handle_ml_menu_erase()` entry | erase key arrived; low byte is Canon's GUI state |
| `0x200` | before `give_semaphore(gui_sem)` | ML decided to open/close the menu |
| `0x210` | joystick variant of the same | (diagnostic only) |
| `0x501` | `menu_task` past its `ml_started` gate | the task exists and reached its loop |
| `0x500` | `menu_task` after `take_semaphore` | the task woke on the semaphore |
| `0x300` | `menu_open()` entry | drawing should now happen |
| `0x400` | `menu_close()` entry | menu toggled off |

Read as a decision table:

- **no `MM` lines at all** — the bridge did not run.  `CONFIG_BRINGUP_MENU_BRIDGE`
  is off again, or the takeover loop is not the one compiled in.  (This is the
  step 84 failure mode, and it now announces itself.)
- **`0x601` and nothing else** — `ml_started` never became 1; `menu_task` is
  still in `while (!ml_started) msleep(100)`.
- **`0x100` but no `0x200`** — `gui_state` was not `GUISTATE_IDLE` and ML was
  not showing its menu.  Canon was busy (playback, Canon's own menu).  This is
  *correct* behaviour, not a fault, and the low byte says which state it was.
- **`0x200` but no `0x501`** — the semaphore was given to a task that was never
  created, i.e. `menu_init()` did not run in this build.
- **`0x501` but no `0x500`** — the task is alive but never woke; the semaphore
  is not the one it is waiting on.
- **`0x500` but no `0x300`** — `menu_open()` returned early on `menu_shown`
  already being 1, i.e. the menu thinks it is already open.
- **`0x300` and a blank screen** — the event path is complete and the drawing
  layer is the problem.  That is a different investigation entirely, and this
  is the point of the whole exercise: it is now possible to say so without a
  photograph.

### 11.19.4 `build_id` was wrong for step 89, and how it was fixed properly

Step 89's binary embedded `a6fb142` — step 88's closing commit — because it was
built before step 89 was committed.  Steps 87 and 88 patched this with a
follow-up "record the rebuilt hash" commit, which works but leaves the firmware
pointing at a commit that is not the one it was built from.

For step 90 the order was reversed: commit the source first (`693248b`), then
build.  The binary now embeds `693248b`, which is exactly `HEAD`, so no
follow-up commit is needed and the tag in `version.bin` is a real pointer.
That should be the rule from here on — commit, then build, then copy.

### 11.19.5 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **350368 B**, MD5 `5e4949fcc143e3b8f37a55d8631470f2`, XOR = 0 ✅ |
| `build_id` | `c9aa5c0 dev` (= `HEAD`) |
| strings | `ML 5DS 1.1.4 s90` @ 0x043E3F, `MM count` @ 0x044535, `MM  ev ` @ 0x04453E |
| `MAKE_EXIT` | 2 (modules stage, `rst2html` missing — unchanged, harmless) |

Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 350368 | `5e4949fc…` | step 90, enabled |
| `autoexec.step90.bin` | 350368 | `5e4949fc…` | same file |
| `autoexec.step89.bin` | 350048 | `113426ac…` | fallback 1 |
| `autoexec.step89a.bin` | 350048 | `113426ac…` | identical to the above |
| `autoexec.step89b.bin` | 350048 | `113426ac…` | identical to the above |
| `autoexec.step88.bin` | 349856 | `8712df97…` | fallback 2 |
| `autoexec.step87.bin` | 349664 | `37f7077a…` | fallback 3 |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback 4 (confirmed good) |

### 11.19.5.1 The log ring nearly ate the tag

`B2.TXT` is not appended to — `boot_log_flush_to()` rewrites the whole file
from a 16 KB RAM buffer every 250 ms.  When that buffer fills, it discards its
older half and keeps the newer one.  The last session's file was **15392 B of
16384**, i.e. about 1 KB of headroom, so the very line step 88 put at the top
("the channel that cannot lie") was one busy boot away from being dropped —
and the `MM` markers are written last, which is exactly what pushes it out.

Growing `BOOT_LOG_CAP` was the obvious fix and the wrong one: `boot_log_buf`
lives in ML's own `.bss`, which is already 83456 B inside a stolen region whose
size is fixed at load time.  Another 16 KB of BSS is not a change to make in
the same build as a menu fix.

So the tag is now printed a second time, as the first line of the `MM` block.
Wherever the ring truncates, the markers and the build that produced them stay
together.

### 11.19.6 Verification checklist

1. Power on with the card in.  Bottom right of the LiveView frame should read
   `ML 5DS 1.1.4 s90`.
2. **Short press the erase key.**  This should now open the real Magic Lantern
   menu — icon tabs across the top (Audio / Expo / Overlay / Movie / …), and
   `s90` in the footer's bottom right corner.
3. Press the **RATE** key.  The five-row bring-up panel (Overlay / Zebra /
   LV frame / Key codes / Hooks) should still open.  It is the fallback now, not
   the front door.
4. Inside the ML menu, go to **Debug** and look for `Tasks`, `GUI events` and
   `Build badge`.
5. Switch to movie mode and check for Err 70.

If step 2 still fails, the card goes back to the PC and `B2.TXT` now answers the
question by itself: find the `MM` block and match it against §11.19.3.  No
photograph needed.

## 11.20 Step 91 — the panel is the product, and step 89 broke it

### 11.20.1 What went wrong, stated plainly

Step 89 read the tester's photo of the five-row panel as evidence that the port
was stuck on a leftover step 55 demo, and that upstream Magic Lantern's menu
was the thing to reach for.  Both halves were wrong.

The panel is the menu this port builds.  `UI-DESIGN.md` is its specification -
grayscale hierarchy instead of colour, 1 px chamfered borders instead of 2–3 px
frames, a 2 px yellow selection bar instead of full-row inversion, 44 px rows,
a note line per entry.  The tester had photographed the product and was told it
was scaffolding.  That is the second time in three steps that the answer was in
a document already in this directory.

The cost arrived on the next boot, and it arrived in both directions at once:

| Symptom | Cause |
|---|---|
| **ERR 70 in LiveView** | the bridge put `handle_buttons()` back on the event path, and that function calls `handle_common_events_by_feature()`, i.e. every `FEATURE_*` key handler. Step 76 had already measured this exact combination as unsafe; step 84 reverted it. Step 89 reintroduced it calling it "a one-variable experiment" without checking that the variable had been measured. |
| **Erase key dead in stills mode** | the panel that owns TRASH had been moved to RATE (0x21), a key nobody presses. |

### 11.20.2 The revert, and how it was verified

Two changes, both in the opposite direction from step 89:

- `src/bmp.c`: `key == 0x21` → `key == 0x0D`, log labels back to `GB trash *`.
- `platform/5DS.114/features.h`: `CONFIG_BRINGUP_MENU_BRIDGE` undefined again.

Verification is mechanical, not argued: `git diff a6fb142 -- src/bmp.c src/gui.c`
now shows **only comments and the inert trace calls**.  The behavioural diff
against step 88 is empty, so the build cannot behave differently from step 88
except for the build tag.  349856 → 350176 B was step 91's trace code, and the
next build returns to 349856.

The `MM` trace from step 90 stays.  With the bridge off it is inert - it costs
one `if` in `handle_buttons()`, which is never called, plus one `0x501` write
from `menu_task` when it clears its `ml_started` gate.  It is left in place
because it will be needed the day upstream's menu gets its own experiment, and
removing it now would be another edit to the same two files that just caused a
regression.

### 11.20.3 The two rules this establishes

1. **"Upstream ML does it this way" is not an argument here.**  This port has
   its own menu with its own design document.  Upstream's menu is a different
   program that happens to share a source tree; its features are not reachable
   through it and its conventions do not apply.
2. **A screenshot shows what the product does.**  When the screenshot matches
   the design document, the product is working and the question is *what is
   missing from it* - not *what is this thing hiding*.

## 11.21 Step 92 — five switches that were in the binary all along

### 11.21.1 The gap this closes

Step 85 compiled focus peaking, histogram, zebra, false colour, cropmarks,
spotmeter, waveform and vectorscope into the firmware.  Step 86 added seventeen
more features.  **Not one of them could be switched on.**  Every one is a row
in upstream's menu, and upstream's menu is unreachable by design on this body.
So the honest description of steps 85–86 was "the code is linked in and the
tester cannot reach it", which is why the report kept coming back as "you have
given me almost nothing".

The menu now has eight rows, and rows 0–4 are switches:

| Row | Variable | Where it lives | Status |
|---|---|---|---|
| Overlay | `global_draw` | zebra.c | already wired (step 70) |
| Zebra | `zebra_draw` | zebra.c | already wired (step 70) |
| Focus peak | `focus_peaking` | zebra.c (static) | **new accessor** |
| Histogram | `hist_draw` 0/1/2 | histogram.c (global) | **new** |
| False color | `falsecolor_draw` | falsecolor.c (global) | **new** |
| LV frame | `lvp_*` | bmp.c | diagnostic, unchanged |
| Key codes | `pkb_*` | bmp.c | diagnostic, unchanged |
| Hooks | `ml_hook_*` | init.c | diagnostic, unchanged |

`focus_peaking` is `static CONFIG_INT`, so `bringup_set_peaking()` /
`bringup_get_peaking()` follow the exact shape of the existing Global Draw pair,
including `bringup_config_dirty = 1` so the parked task writes `magic.cfg`.
`hist_draw` and `falsecolor_draw` are already plain globals with externs in
`histogram.h` / `falsecolor.h`; bmp.c declares them locally rather than
including those headers, because both pull in drawing code bmp.c duplicates.

**Why these five are safe and step 89's bridge was not.**  All five are ML draw
flags read by ML's own draw tasks.  None writes a Canon property, a DIGIC
register, or a task notification.  The Err 70 family lives entirely on the
other side of that line - which is the same filter §11.15.1 established for
step 86, now applied to the menu that can actually show the result.

### 11.21.2 Layout

Row pitch drops 44 → 36 so eight rows still end at 360:

```
  0     title "ML 5DS"                      by + 10
  54    separator
  72    row 0 .. row 7   (8 × 36 = 288)     ends 360
  364   note separator
  374   note band (3 lines max, 18 px)      ends 428
  428   footer separator
  440   footer line                         ends ~454
```

The Hooks page loses two of its five lines (they were 20 px apart and now have
18), and the LV frame histogram thumbnail is removed: it was drawn at
`by + bh - 132` with height 56, i.e. 348..404, which now sits on top of rows 6
and 7.  The histogram is a menu entry of its own, which is a better home for it
than a thumbnail inside a diagnostic page.

### 11.21.3 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **349856 B**, MD5 `3692f1d5a9d28b2e1b3764846d03e5da`, XOR = 0 ✅ |
| `build_id` | `682cf64 dev` (= `HEAD`) |
| strings | `ML 5DS 1.1.4 s92` @ 0x043C0F, `Focus peak` @ 0x04582E, `Histogram` @ 0x045839, `False color` @ 0x045843 |

Card state:

| Card path | Size | MD5 | Role |
|---|---|---|---|
| `autoexec.bin` | 349856 | `3692f1d5…` | step 92, enabled |
| `autoexec.step92.bin` | 349856 | `3692f1d5…` | same file |
| `autoexec.step91.bin` | 350176 | `c81017f3…` | pure revert to step 88 behaviour |
| `autoexec.step89.bin` | 350048 | `113426ac…` | broken: ERR 70, keep only as evidence |
| `autoexec.step88.bin` | 349856 | `8712df97…` | fallback |
| `autoexec.step75.bin` | 320256 | `133db146…` | fallback, confirmed good |

### 11.21.4 Verification checklist

1. Boot: `ML 5DS 1.1.4 s92` bottom right of the LV frame.
2. Erase key: the menu opens, **eight rows**, in both stills and LiveView.
3. `SET` walks the eight rows; the yellow bar moves and the note line follows.
4. `INFO` on **Focus peak** → peaking appears on the LV frame. This is the first
   time step 85's code has been reachable at all.
5. `INFO` on **Histogram** → cycles off / luma / rgb.  `INFO` on **False color**
   → exposure map on the LV frame.
6. `MENU`, `TRASH` or `Q` closes.  No Err 70 in LiveView, none on switching to
   movie mode.

---

## 11.22 Step 93 — the menu gets tabs, Chinese and a version, and the `lv` gate

The report that opened this step:

> 这次加载出来了，但是这菜单只有一个TAB，这样东西太多了而且还都是英文，做个中文版的挑
> 一个好点的字体，然后斑马纹啥的往下基本都在lv实时预览不显示，只有直方图是正常的然后
> 加个版本号，你还需要什么你就加自省，这样配合固件反编译可能更快一些

Five things, and the fourth of them turned out to be one line of code.

### 11.22.1 Why the menu had no Chinese, and why that was not a real constraint

`UI-DESIGN.md` says **"no CJK glyphs, UI text is English throughout"**.  That is
a true statement about ML's fonts, not a design preference: ML draws with RBF,
a proportional Latin bitmap format whose glyph table has no CJK range at all.
Every ML port in existence therefore has an English UI.

Rather than accept it, `tools/make_cn_font.py` bakes the characters this menu
can display into a C table:

| Property | Value |
|---|---|
| cell | 16 × 16, 1 bit |
| characters | 122 (closed set) |
| size | 3904 B |
| source | `simhei.ttf` |
| threshold | 0.45 of full coverage |

Two decisions matter:

* **SimHei, not Microsoft YaHei.**  YaHei is a screen font tuned for grayscale
  antialiasing; thresholded to one bit its thin horizontals disappear and 三
  becomes two bars.  SimHei's strokes are uniform width and survive.
* **Threshold 0.45, not 0.50.**  A one-pixel horizontal in a 16 px cell covers
  well under half a pixel's worth of area; at 0.50 it is dropped.  0.45 keeps
  it and costs only slightly heavier strokes.

No font file on the card, no runtime decoding, no dependency on Canon's font
resources.  `ml_cn_draw()` binary-searches the codepoint table (six compares)
and paints CJK one pixel at a time through `bmp_putpixel()`; ASCII runs inside
the same string go through `bmp_printf(FONT_SMALL)` so they keep ML's metrics.

**The generator cannot check `bmp.c`.**  `STRINGS` is a hand-maintained list and
nothing compares it to the C string literals, so a drifted label would render
as a blank cell nobody notices.  Hence `ml_cn_missing`: every lookup failure
increments it, and the 自省 page prints it.  A non-zero number there is
permanent evidence that some label on this screen is incomplete.

### 11.22.2 Three tabs, and the row pitch goes back to spec

One flat list of eight rows was the other half of the complaint: photographic
switches were mixed in with porting diagnostics.  Three pages:

| Tab | Rows |
|---|---|
| 拍摄 | 叠加显示 / 斑马纹 / 对焦峰值 / 直方图 / 伪彩 |
| 诊断 | 取景框 / 按键码 / 钩子 / 版本 |
| 自省 | 绘制 / 循环 / 到达 / 缓冲 / 缺字 |

Only 拍摄 has switches; `INFO` on the other two pages redraws and returns
without entering the toggle chain, because the row numbers would collide.

`MP_ROW_H` goes back to **44**, which is what `UI-DESIGN.md` fixes it at.  Step
92 broke it to 36 purely to fit eight rows on one page; with tabs no page holds
more than five, so the spec number comes back.

```
  10 ..  40   title "ML 5DS" + build tag right-aligned
  56 ..  78   tab strip, 2 px yellow underline on the active tab
  84          divider
  96 .. 316   five rows at 44 px
 336          divider
 348 .. 406   note band (4 lines at 18 px)
 428          divider
 440          footer
```

The note band is anchored to the footer (`by + bh - 132`), not to the last row,
so a three-row page and a five-row page both end flush.

### 11.22.3 The version number

`ML_BUILD_TAG_FULL` is now printed top-right on the menu.  Every hardware
report in this project has needed "which binary is this" and the card was the
only place to answer it; now a photograph of the screen answers it.

### 11.22.4 The zebra bug: `if (lv)` was the whole thing

The card from 2026-12-07 carried `OVL.TXT` with:

```
shouldrun_hit = 0x740    1856 passes through zebra_should_run()
draw_call     = 0        draw_zebra_and_focus() never entered once
```

Between those two facts sits the tail of `livev_hipriority_task()`:

```c
BMP_LOCK(
    if (lv)                        /* <-- this */
        draw_zebra_and_focus(...);
)
```

`lv` is `volatile int lv` in `propvalues.c`, and the **only** writer in the
entire tree is

```c
PROP_HANDLER(PROP_LV_ACTION) { lv = !buf[0]; }
```

a handler that has to be delivered by Canon's property task.  On this body that
delivery is not confirmed, and `OVL.TXT` read `lv = 0` while
`zebra_should_run()` was returning true - which is a contradiction, because
`zebra_should_run()` requires `liveview_display_idle()`, i.e. Canon's own
LiveViewApp dialog being up.  The gate was asking a cached copy of a fact that
can be read directly.

**Why the histogram was the one thing that worked:** `draw_histogram_and_waveform()`
gates on `liveview_display_idle()` and never on `lv`.  Every other overlay -
zebra, focus peaking, false colour, spotmeter, electronic level - is gated on
`lv`.  The symptom "只有直方图是正常的" is exactly the shape of a broken `lv`
flag, and nothing else.

**The fix.**  `ovl_lv_live()`:

```c
static int FAST ovl_lv_live(void)
{
    if (lv) { ovl_lv_gate++; return 1; }
    ovl_lv_fallback++;
    return liveview_display_idle();
}
```

and the two draw sites (`draw_zebra_and_focus`, `draw_false_downsampled`) use it
instead of a bare `lv`.  Where the loop already passed `zebra_should_run()`,
`liveview_display_idle()` is true by construction, so this cannot open the gate
anywhere it was closed for a real reason.

**What was deliberately *not* done:** set `lv = 1`.  That would be worse than
the bug.  `get_global_draw()` has

```c
if (lv && ZEBRAS_IN_LIVEVIEW)
    return lv_disp_mode == 0 && !idle_globaldraw_disable && bmp_is_on() && ...
if (!lv && ZEBRAS_IN_QUICKREVIEW)
    return DISPLAY_IS_ON;
return 0;
```

With `lv == 0` and `global_draw == 3` (both bits set), the second branch answers
and `get_global_draw()` is true - which is why `zebra_should_run()` passed at
all.  Forcing `lv = 1` would move the whole pipeline into the first branch,
where `lv_disp_mode != 0` would turn Global Draw off entirely and take the
histogram down with it.  The flag is wrong; the gate that depends on it is what
gets fixed.

### 11.22.5 The introspection that was added

Six new counters, all plain increments on the draw path, read out both into
`OVL.TXT` (as `g[52..57]`) and live on the 自省 page:

| Counter | Meaning |
|---|---|
| `ovl_loop_iter` | `TASK_LOOP` passes, before any gate |
| `ovl_reached_draw` | passes that reached the draw branch |
| `ovl_lv_gate` | ...where `lv` was already non-zero |
| `ovl_lv_fallback` | ...where `lv` was 0 and `liveview_display_idle()` stood in |
| `ovl_mz_gate` | passes diverted into the magic-zoom branch |
| `ovl_bvram_null` | `draw_zebra_and_focus()` found no `bmp_vram` |

Reading them together answers the question without pulling the card:

* `loop_iter` frozen → the task is not being scheduled at all.
* `reached_draw` climbing, `draw_call` frozen → `ovl_lv_live()` returned 0, and
  `lv_gate` / `lv_fallback` say which half answered.
* `reached_draw` climbing, `draw_call` climbing, nothing on screen → the fault
  is past the call, i.e. in `draw_zebras()` itself.

### 11.22.6 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **355808 B** (was 349856, +5952: 3904 font + 2048 menu code), XOR = 0 ✅ |
| `build_id` | see the commit this file ships with |
| strings | `ML 5DS 1.1.4 s93`, `拍摄`/`诊断`/`自省` present in `.text` |

### 11.22.7 Verification checklist

1. Boot → menu shows **three tabs**, 拍摄 / 诊断 / 自省, in Chinese.
2. Top-right reads `ML 5DS 1.1.4 s93`.
3. `SET` walks the rows **of the current page only**; the note line follows.
4. `LEFT` / `RIGHT` switch pages; the yellow underline moves.
5. 自省 page: `缺字` must read **0**.  If it does not, a label is missing a
   glyph and the number is the bug report.
6. In LiveView with 斑马纹 on: stripes appear.  **This is the point of the
   step** - if they do not, read 自省 before pulling the card:
   `绘制` frozen at 0 with `到达` climbing means the gate is still shut;
   both frozen means the loop is not running.
7. `对焦峰值` and `伪彩` on the same page should also start drawing.
8. No Err 70 in LiveView, none on switching to movie mode.

---

## 11.23 Step 94 — a bigger font, and a correction to step 93's diagnosis

Report after step 93:

> 字有点小了，毕竟屏幕很小。然后说一下，斑马纹依旧没有峰值对焦依旧没有，直方图有，
> 但是切换了好像也没啥变化，伪彩是啥，看着也没有，唯独有这个ML的lv劫持界面，中间的
> 框子。框子下的数字，然后这一次直方图和框子下边的数字又不准了，不知道从哪读取的数据

### 11.23.1 The font was too small, and that was measurable

16 px on a 720×480 panel that is 3 inches across is about 1.4 mm per glyph.
That is below the size at which a 糸 or 言 radical survives, and the report
"字有点小了" is the correct reading of it.  `SIZE` goes 16 → **22** (1.9 mm).

Consequences in the generator:

* rows become `uint32_t`.  A 22-bit row does not fit in the 16-bit word the
  step 93 table used, and an overflow there would shear every glyph
  horizontally instead of failing to build.
* the table grows 3904 → **11088 B** (126 characters after the new note).

Consequences in the layout: `MP_TEXT_DY` and `ML_CN_ASCII_DY` are now derived
from `ML_CN_CELL` instead of being the literals 14 and 2.  The row origin moves
96 → 92 and the tab strip to 48 so a 22 px glyph still centres in a 44 px row.
Nothing in `bmp.c` hard-codes the cell size any more, so the next size change
is a one-line edit in the generator.

### 11.23.2 Step 93's diagnosis was wrong, and the report says so

Step 93 concluded that `if (lv)` was the reason nothing drew, on the evidence
that `OVL.TXT` read `lv = 0` while `shouldrun_hit = 0x740`.  That evidence is
still true, but the conclusion does not survive the new report:

> 唯独有这个ML的lv劫持界面，中间的框子。框子下的数字

That is the **spotmeter** - `spotmeter_step()` draws exactly
`bmp_draw_rect(COLOR_WHITE, xcb-dxb, ycb-dxb, ...)` and then a `%3d%%` under it
- and it is reached from inside the same hiprio loop, on the line after
`draw_zebra_and_focus()`, behind the same `BMP_LOCK( if (lv) ... )`.

**If the spotmeter box is on the screen, `lv` is 1.**  So `if (lv)` was never
shut, and step 93's change - while harmless and still worth having, since it
removes a dependency on an unverified property handler - cannot have been the
fix.  The step 93 note is left in place as written; this is the correction.

`draw_call = 0` with the spotmeter drawing narrows it to the two lines above:

```c
#ifdef FEATURE_FALSE_COLOR
if (falsecolor_draw) { if (k % 4 == 0) BMP_LOCK( if (lv) draw_false_downsampled(); ) }
else
#endif
{ ... draw_zebra_and_focus(...) ... }
```

**False colour and zebra/peaking are mutually exclusive by construction.**  If
`falsecolor_draw` is 1 - and it persists in `MAGIC.CFG`, so one press of INFO
on that row in step 92 carries into every later build - then
`draw_zebra_and_focus()` is never called, so zebra and focus peaking are both
dead, and `ovl_draw_call` stays at 0 while `ovl_loop_iter` climbs.  That is
exactly the observed combination.

Nothing on the screen said so.  The 伪彩 note now reads
**「打开伪彩会停止斑马纹与峰值。」**

### 11.23.3 The LV HUD

Three hardware rounds have been spent inferring this from photographs, so the
numbers that decide it are now printed on the frame itself, at **fixed**
coordinates, from the low-priority task (the one path this port has proved can
put pixels on the LV frame - the histogram arrives from there):

```
lv1 gd1 dc0 rd0 li982 zd0
os 0,0 720x480 bm 2048,2048 240,60
```

| Field | Meaning |
|---|---|
| `lv` | ML's LiveView flag - only ever written by `PROP_HANDLER(PROP_LV_ACTION)` |
| `gd` | `get_global_draw()`, the master switch every overlay reads |
| `dc` | `ovl_draw_call` - entries into `draw_zebra_and_focus()` |
| `rd` | `ovl_reached_draw` - times the loop reached that call site |
| `li` | `ovl_loop_iter` - times the hiprio loop turned at all |
| `zd` | `ovl_zd_ok` - times `draw_zebras()` decided it had work to do |
| `os` | screen layout: origin and extent every overlay is positioned from |
| `bm` | `bm2lv` transform: sx, sy, tx, ty |

Reading it:

| Pattern | Meaning |
|---|---|
| `dc0 rd0 li↑` | the false-colour branch is eating the draw - turn 伪彩 off |
| `dc↑ rd↑ zd0` | `draw_zebra_and_focus()` runs, `draw_zebras()` bails on `zd` |
| `dc↑ rd↑ zd↑` | zebras are computed and painted but invisible → geometry |
| `os` extent not 720×480 | the layout is degenerate; zebra/peaking/false colour all draw zero pixels while histogram and spotmeter still look plausible |

Fixed coordinates matter: everything else is positioned from `os`, so a readout
positioned from `os` would move with the fault and prove nothing.

### 11.23.4 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **363360 B**, XOR = 0 |
| font | 22×22, 126 glyphs, 11088 B |
| strings | `ML 5DS 1.1.4 s94` |

### 11.23.5 Verification checklist

1. Menu text is visibly larger; nothing clipped at the right or bottom edge.
2. 拍摄 page, **伪彩 row**: if it reads 开, press INFO to make it 关.  Zebra and
   peaking should come back immediately - that is the whole test.
3. With zebra on, read the HUD line 1 and compare against the table above.
4. Photograph the LV frame and send it: `lv`/`gd`/`dc`/`rd`/`li`/`zd` plus the
   `os` extent settle the remaining question in one step.

---

## 11.24 Step 95 (2026-12-08) - the BVRAM mirror, and the flicker

### 11.24.1 What the tester reported

Four statements, and they do not all point the same way:

1. `现在LV 就是一会是ML 的一会是佳能的` - the LV frame alternates between two
   UIs.  New symptom; not present in step 94.
2. `直方图这一版准了` - the histogram is finally correct.  Positive confirmation
   of step 93/94.
3. `现在这些还是跟上一版本一样，除了字更清楚了` - zebra, focus peaking and
   false colour are still absent.  The 22 px font is the *only* visible change
   step 94 produced.
4. `图片中的纹路是摩尔纹` - the stripes in the photograph are moiré from
   photographing the LCD, not an overlay.  A correction to an earlier reading.

Items 2 and 3 together are the whole diagnosis.  Three overlays fail while two
work, and the split is not random - it is exactly the set of overlays that read
the BVRAM mirror versus the set that does not.

### 11.24.2 The root cause: `bvram_mirror` has always been NULL

`draw_zebra_and_focus()` (`src/zebra.c`) opens with two guards before it draws:

```c
uint8_t * const bvram = bmp_vram_real();
if (unlikely(!bvram)) { ovl_bvram_null++; return 0; }
if (unlikely(!bvram_mirror)) return 0;
```

Step 93 added a counter to the first and left the second bare.
`platform/5DS.114/features.h` defined `CONFIG_BVRAM_MIRROR_SKIP`, which makes
`bvram_mirror_init()` log `07m2b SKIP mirror` and return without allocating
anything.  So `bvram_mirror` has been NULL on **every build through step 94**,
and the second guard has been returning from the draw function on every single
call, before a pixel was touched.

That single line accounts for all three failures:

| Overlay | Reads the mirror? | Result through step 94 |
|---|---|---|
| Zebra | yes, `draw_zebras()` writes `b_row`/`m_row` pairs | never drew |
| Focus peaking | yes, same function, same guard | never drew |
| False colour | yes, `false_colour.c:58` has its own `if (!bvram_mirror) return;` | never drew |
| Histogram | **no** | worked |
| Spotmeter | **no** | worked |

`ovl_bvram_null` was zero on every card dump because `bmp_vram_real()` always
resolved.  The guard that mattered had no counter, so the dump could not tell
"the draw call never happened" from "the draw call happened and bailed".  That
blind spot is why four hardware rounds went into the wrong end of the pipeline.

### 11.24.3 Why the allocation failed, and the one-line answer

The note that justified the skip read:

> Both `__mem_malloc()` and raw `_malloc()` fault on the 518400-byte BVRAM
> mirror request during boot, while 4-6 KB requests from `_ml_cbr_init`
> succeed - so the problem is large-block allocation, not the wrapper's pool
> choice.

Half right.  The large-block part is correct, the conclusion is not.  The
DryOS pool on this body is only ~800 KB in total with 384 KB already reserved
by `mem.c`'s malloc entry, so a 518 KB block genuinely cannot come from there.

But `bmp_init()` in `src/bmp.c` needs **the same 518400 bytes** for its indexed
OSD buffer, twelve lines further down, and gets them:

```c
extern void *_AllocateMemory(size_t size);
void *am = _AllocateMemory(BMP_VRAM_SIZE);   /* succeeds */
bmp_vram_indexed = am;
```

`_AllocateMemory` (veneer `0xFE3F4510`) reaches a different, much larger pool
than `_malloc`.  The mirror was asking the wrong allocator, one function away
from the one that is already proven for this exact size on this exact body.

So `bvram_mirror_init()` now tries `_AllocateMemory` first and `_malloc`
second, and `CONFIG_BVRAM_MIRROR_SKIP` is **deleted** rather than merely
undefined, so it cannot come back by accident.

### 11.24.4 Allocation order: the menu wins the race

Both requests are 518400 B from the same pool.  If only one can be served, it
must be `bmp_vram_indexed` - the layer the menu, the histogram and every
`bmp_*` call draw into.  Losing it costs the product; losing the mirror costs
three overlays that are already missing.

So the `bvram_mirror_init()` call moved from `07b3` (before the indexed
allocation) to the end of `bmp_init`, after `bmp_vram_indexed` is set.  If the
pool cannot serve both, the port degrades to exactly its step 94 behaviour
instead of losing the menu.  `ovl_mirror_ok` stays 0 and the 自省 page shows
`镜像 = 无`, which is the difference between a known limitation and a mystery.

### 11.24.5 The flicker: `redraw()` on a drawing predicate

`livev_hipriority_task()` enters this branch whenever `zebra_should_run()` is
false:

```c
if (!zebra_should_run())
{
    ...
    if (lv && !gui_menu_shown()) redraw();      /* <- the flicker */
    ...
    while (!zebra_should_run()) msleep(100);
    ...
    msleep(500);
}
```

`redraw()` is `fake_simple_button(MLEV_REDRAW)` - a full wipe of ML's OSD back
to Canon's own drawing.  The next time the gate opens the overlays come back.
That is precisely "一会是 ML 的一会是佳能的".

The bug is that `zebra_should_run()` is a **drawing** predicate, not an
"is LiveView over" predicate.  It ANDs together Canon internals this port has
never verified:

```c
int zebra_should_run()
{
    int r = liveview_display_idle() && get_global_draw() &&
        !is_zoom_mode_so_no_zebras() &&
        !(clearscreen == 1 && (get_halfshutter_pressed() || dofpreview)) &&
        !WAVEFORM_FULLSCREEN;
```

and `liveview_display_idle()` on DIGIC 6 reads `LiveViewApp_dialog` plus
`gui_state`, `CURRENT_GUI_MODE`, `mirror_down` and
`job_state_ready_to_take_pic()`.  Any of those flapping for a single frame
used to cost a screen wipe plus a 100 ms + 500 ms park - about 1 Hz of
alternating UIs, slow enough to read as two different interfaces rather than
as one dropped frame.

The wipe is only correct when LiveView has genuinely ended, and that question
needs none of Canon's GUI state:

```c
if (DISPLAY_IS_ON && lv) { /* still live: do not wipe */ }
else                     { if (!gui_menu_shown()) redraw(); }
```

While LV is up the destructive redraw is skipped and the loop retries after
20 ms instead of parking.  A one-frame flap now costs one frame.

The 20 ms matters: removing the parking also removed every sleep from this
path, which would have turned the highest-priority ML task into a 100 % CPU
spin and starved the low-priority task that draws the histogram.  Trading a
flicker for a freeze is not a fix.

### 11.24.6 New instrumentation

| Symbol | Where | Meaning |
|---|---|---|
| `ovl_mirror_null` | OVL.TXT `g[60]`, HUD `mn` | bails on the second guard (should stay 0) |
| `ovl_mirror_ok` | OVL.TXT `g[61]`, HUD `mo` | passes it (should climb) |
| `get_bvram_mirror()` | OVL.TXT `g[59]`, HUD `mi`, 自省 `镜像` | the address; zero = the three overlays are dead |
| `falsecolor_draw` | OVL.TXT `g[62]`, HUD `fc` | non-zero diverts the whole draw branch away from zebra |
| `focus_peaking` | OVL.TXT `g[63]` | whether peaking is even switched on |
| `ovl_gate_false` | OVL.TXT `g[64]` | gate said no while LV was up |
| `ovl_redraw_skip` | OVL.TXT `g[65]` | ...and the destructive wipe was skipped |

The HUD gained a third line:

```
mi<addr> mn<u> mo<u> fc<d>
```

One photograph of the LV frame now answers both open questions: `mi` non-zero
means the mirror is live and the three overlays are actually running; `fc1`
means false colour is eating the zebra branch; `mo` climbing with `mn` at zero
means the draw path is healthy and anything still invisible is geometry.

The 自省 page's fourth row changed from `缓冲` (`ovl_bvram_null`, always 0) to
`镜像` (`有`/`无`).  A counter that has never moved does not earn a row; the
one bit that decides whether three features exist does.

### 11.24.7 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **367744 B** (+4384 vs step 94) |
| MD5 | `02f05e597fbb7680322d9ce7f508b22b` |
| XOR32 | 0 |
| `build_id` | `a949250` (= HEAD) |
| font | 22×22, **130** glyphs, 11440 B |
| strings | `ML 5DS 1.1.4 s95` |
| `MAKE_EXIT` | 2 (modules stage only, `rst2html` absent - unchanged) |

### 11.24.8 Verification checklist

1. **Zebra.** 拍摄 page: 叠加显示 = 开, 斑马纹 = 开, 伪彩 = 关.  Point at a
   window.  Stripes should appear and **stay** - no alternating with Canon.
2. **Peaking.** 对焦峰值 = 开, half-press and rack focus.  Edges should light up.
3. **HUD line 3.** `mi` must be non-zero.  If it reads `mi0` the allocation
   still failed - send the photo, and `07m3a`/`07m4`/`07m5` in B2.TXT says
   which allocator refused.
4. **Flicker.**  Watch the LV frame for ten seconds.  The overlays should be
   continuously present.  A brief dropout on half-press or menu open is
   expected; a ~1 Hz alternation is not.
5. **自省 page.** 镜像 should read 有.

### 11.24.9 Hardware confirmation - the card already contained the proof

After step 95 was built and flashed, the card's `OVL.TXT` from the previous
session (2026-12-07 23:08) was read.  It had been sitting there unread.  Three
lines settle the question without another flash:

```
draw_pass   = 0x000002F0    752 entries past get_global_draw()
bvram_null  = 0x00000000    bmp_vram_real() never failed
zd_ok       = 0x00000000    draw_zebras() entered its body zero times
```

752 calls in, zero draws out.  Between `draw_pass++` and `draw_zebras()` there
are exactly three statements:

```c
uint8_t * const bvram = bmp_vram_real();
if (unlikely(!bvram)) { ovl_bvram_null++; return 0; }   /* counter: 0 */
if (unlikely(!bvram_mirror)) return 0;                  /* no counter - it was this */
```

The alternative explanation - that `draw_zebras()` was reached but its own
`zd` predicate was false every time - is ruled out by arithmetic.  `Z` is
`k % 3 == 0` (or `k % 5` with peaking), so roughly a third to a fifth of 752
calls pass it, and the dump shows every other input to `zd` already true:
`zebra_draw = 1`, `luma_gate = 1`, `GD_recording = 0`.  `zd_ok` could not
legitimately be 0.  The mirror guard ate all 752.

Two more things the dump settles:

- **The geometry is fine.**  `lv_frame_raw = lv_frame_disp = vram_lv_ptr =
  lcd_422_ptr = fastrefresh_ptr = 0x7F81E800` - all five agree, so the step 73
  alias fix is holding.  `lv_pitch = 0x5C0` (1472), `lv_width = 0x2E0` (736),
  `lv_height = 0x1E0` (480): the LV buffer at that moment was 736x480, not
  1920x1080, so `bm2lv` staying at the identity (sx = sy = 0x400, tx = ty = 0)
  was correct, not a regression.  `hist_total = 0x15180` = 86400 = 720*480/4
  confirms the histogram scanned the right area - which is why the tester said
  the histogram was finally accurate.
- **False colour is not the secondary cause.**  `MAGIC.CFG` on the card
  contains exactly one line, `disp.mode.x = 199`.  There is no
  `falsecolor_draw` key, so it is at its default 0 and the hiprio loop's
  `else` branch was being taken normally.  The mirror is the sole cause.

This is also the lesson for the method: `ovl_bvram_null` was counted and
`bvram_mirror` was not, and the uncounted guard was the broken one.  A counter
per guard, not per function.

---

## 11.25 Step 96 - the 功能 tab, and what 5D3 actually does differently

### 11.25.1 The question, and the uncomfortable answer

`魔灯里边这么多功能你才给我做这么点` and `移植半天把咱们自己做的当时测试用菜单了`
are the same complaint from two directions.  The answer is neither "the
features are hard" nor "the menu is scaffolding":

**The features were already there.  There was no way to see them.**

`menu_init()` runs on this body - `init.c` logs `05d menu_init ok` - and every
subsystem registers its entries with `menu_add()` from an `INIT_FUNC`:

| | count |
|---|---|
| `menu_add()` call sites | 59 |
| distinct top-level menus | 16 |
| menus | Overlay, Expo, Movie, Focus, Shoot, Audio, Debug, Prefs, Tweaks, Display, VRAM, Config, Scripts, Modules, Help, Movie Tweaks |

Every switch behind every one of them - zebra levels, HDR bracketing, interval
timers, follow focus, MLU, silent picture, deflick, dual ISO, the whole Expo
family - is a `CONFIG_INT`/`CONFIG_CHOICE` global that already exists in RAM
on the camera.  This panel showed five toggles because five is what somebody
typed into `mp_row_name[][]`, not because the firmware had five.

### 11.25.2 How ML's menu is built (and why that helps us)

`struct menu_entry` (menu.h) is a **descriptor**, not code:

```c
struct menu_entry {
    const char * name;
    void * priv;            /* usually pointer to the int32 holding the setting */
    int min, max;
    const char ** choices;  /* pickbox */
    menu_select_func select;/* called on SET */
    menu_update_func update;/* called before display */
    struct menu_entry * children;   /* submenu */
    const char * help, * help2;
    ...
};
```

`menu_draw()` in menu.c walks that data and paints it in upstream's style.
Nothing about the *data* is upstream-specific.  So the port can walk the same
list and paint it in ours - which is exactly `菜单还是用咱们的` plus
`功能照搬`.  `menu_get_root()` already existed in menu.c, so the bridge needed
no new plumbing at all.

### 11.25.3 What 5D3 has that this port does not

The LV difference is not in `zebra.c` - that file is shared.  It is five
switches in `platform/5D3.113/internals.h` that `5DS.114` has commented out:

| Config | 5D3 | 5DS | What it buys |
|---|---|---|---|
| `CONFIG_CAN_REDIRECT_DISPLAY_BUFFER` | on | off | ML can point the display at its own processed buffer |
| `CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY` | on | off | redirect by writing `YUV422_LV_BUFFER_DISPLAY_ADDR` alone |
| `CONFIG_DISPLAY_FILTERS` | on | off | in-LV filters - how 5D3 does focus peaking and false colour |
| `CONFIG_LV_FOCUS_INFO` | on | off | focus distance readout |
| `CONFIG_RAW_LIVEVIEW` | on | off | raw zebra / raw histogram / spotmeter in raw units |
| `CONFIG_PROP_REQUEST_CHANGE` | on | off | the whole exposure-write family |

So 5D3 draws its LV overlays by **redirecting the frame through a filter**.
This port cannot, and draws into the OSD layer instead.  That is a legitimate
alternative, not a workaround - and with the step 95 mirror fix it should
finally produce pixels.  Display filters are a later optimisation: they need
`CONFIG_CAN_REDIRECT_DISPLAY_BUFFER`, which needs a verified
`YUV422_LV_BUFFER_DISPLAY_ADDR` - and the LV probe already has one,
`0x7F81E800`, confirmed in `OVL.TXT`.

### 11.25.4 The exposure family is blocked twice on DIGIC 6

Worth recording because it is not obvious from 5D3:

1. `CONFIG_PROP_REQUEST_CHANGE` is `#undef` in `5DS.114/features.h`.
2. Even when defined, DIGIC 678X routes every write through
   `is_prop_allowed()` (property.c:454), which scans
   `prop_write_allow[]` - and `platform/5DS.114/property_whitelist.h` ships
   that array **empty**.

5D3 has no `property_whitelist.h` at all: on DIGIC 5 the flag is all-or-
nothing.  On DIGIC 6 an empty allow-list means *no write ever happens*, no
matter what the flag says.  Unlocking Expo is therefore a two-part change, and
each property has to be justified individually - writing a wrong-length
property is how a port bricks a body.

### 11.25.5 Step 96 implementation

- `MP_TABS` 3 → 4, fourth tab `功能`, `mp_row_count[3] = 0` (variable length).
- `mp_draw()` routes tab 3 to `mp_draw_features()` and rejoins at the footer.
- Level 0 lists the sixteen menus with their entry counts; level 1 lists one
  menu's entries with values.
- Value column: `>` for a submenu, `choices[v]` for a pickbox, otherwise the
  raw int32.
- LEFT/RIGHT page, SET moves, INFO descends / comes back. Both levels scroll.
- Footer and note band switch to ASCII on this page, because the labels being
  browsed are upstream's English ones.
- Font regenerated: 132 glyphs, 11616 B.

**Read-only.** A `.select` callback is arbitrary code, and on this body the
ones behind Expo reach `prop_request_change()`.  Reading a value is one int32
through a pointer already in RAM; changing one can reach the property system.
Step 96 shows the inventory; step 97 will be allowed to edit a named,
whitelisted subset of it.

Defensive because this data has never been walked on this body: a menu may
have no children, an entry may have no `.priv`, and `.choices` is a bare
`const char *[]` whose only length bound is `.max` - anything that cannot be
bounded is printed as a number rather than indexed.

### 11.25.6 Build result

| Item | Value |
|---|---|
| `autoexec.bin` | **369472 B** |
| MD5 | `a230d6aa15a2787ff248a744db343e6d` |
| XOR32 | 0 |
| `build_id` | `8fc049e` (= HEAD) |
| font | 22×22, 132 glyphs, 11616 B |
| strings | `ML 5DS 1.1.4 s96` |

### 11.25.7 Card state after this session

| File | Build | Purpose |
|---|---|---|
| `Z:/autoexec.bin` | **step95** | the one-variable test: does the mirror fix light up zebra / peaking / false colour |
| `Z:/autoexec.step96.bin` | step96 | staged; adds the 功能 tab on top of step 95 |
| `Z:/autoexec.step9{3,4}.bin` | older | fallbacks |
| `Z:/ML/MODULES/bench.mo.step95` | - | staged, inert; renamed so the loader ignores it |

`autoexec.bin` is deliberately **step 95, not step 96**.  Two variables in one
flash is the mistake this port has already paid for twice; if step 95 turns the
overlays on, that is a clean result, and step 96 is then a separate question.

---

## 11.26 Step 97 (2026-12-08) - the overlays drew into a buffer nobody reads

### 11.26.1 What the tester said

> `还是不行啊，之前不是有一份1-8的自省文件嘛，结合固件逆向你移植功能吧。你直接移植5d3估计不太行，所以结合自省文件把，我要睡觉了，你开任务模式把，多做点功能`

Two instructions in one sentence, and both matter:

* **"你直接移植5d3估计不太行"** - 5D3's LV pipeline is built on
  `CONFIG_DISPLAY_FILTERS`, `CONFIG_CAN_REDIRECT_DISPLAY_BUFFER` and a
  YUV422 display buffer ML can hand back to Canon. This body has none of
  those switches (11.25.3), so copying 5D3's approach would produce code that
  compiles and cannot work. The tester had already worked that out.
* **"结合自省文件"** - use what the body itself reported, not what the
  reference camera's source assumes.

### 11.26.2 The card had already answered it

`OVL.TXT` from the 2026-12-07 23:31 run, 68 values, read against step 95's
claims:

| counter | value | reading |
|---|---|---|
| `mirror_ptr` | `0x00E7818C` | the mirror allocated |
| `mirror_null` | `0` | the second guard never fired |
| `mirror_ok` | `1096` | `draw_zebra_and_focus()` passed both guards 1096 times |
| `zd_ok` | **`365`** | `draw_zebras()` ran its body 365 times |

So step 95 was correct and complete: the mirror is real, the draw path is
reached, the luma gate is satisfied (`luma_gate = 1`). And the screen was still
empty. The remaining question was no longer "does it draw" but "where do the
pixels go", and the same file answered that too:

| counter | value | meaning |
|---|---|---|
| `lv_frame_disp` | `0x7F81E800` | `YUV422_LV_BUFFER_DISPLAY_ADDR`, the constant |
| `lv_frame_raw` | `0x7F035800` | what `DispVCtrl + 0x78` actually named this boot |
| `vram_lv_ptr` | `0x7F035800` | what `get_yuv422_vram()->vram` returns |
| `lv_pitch` | `0x0F00` = 3840 | 1920x1080, 2 bytes per pixel |
| `lv_width` / `lv_height` | `1920` / `1080` | full-resolution LV frame |

The **source** side is consistent (raw frame == `get_yuv422_vram()`, 1920x1080,
pitch 3840) which is why the histogram is accurate. The **destination** side was
the bug.

### 11.26.3 `bmp_vram_real()` is not the surface the LCD shows on DIGIC 6

Two different buffers, and this port only has one of them:

| function | returns | format |
|---|---|---|
| `bmp_vram()` | `bmp_vram_indexed + BMP_HDMI_OFFSET` | 960x540, **8-bit palette index** |
| `bmp_vram_real()` | `rgb_vram_info->bitmap_data + BMP_HDMI_OFFSET` | 960x540, **32-bit RGBA** |

`refresh_yuv_from_rgb()` converts the first into the second, twenty times a
second, and `osd_present()` hands the second to the compositor. `bmp_printf()`
and `bmp_fill()` draw into the indexed buffer - which is why the menu, the HUD
line and the histogram all appear.

`draw_zebras()` was written for the indexed buffer all along. The evidence is in
the code itself: `BMPPITCH` is 960 **bytes** and a row pointer is
`uint32_t *`, so one word is four pixels; `zebra_color_word_row()` packs the
same byte four times (`c | c << 8`); `false_colour[][]` holds palette indices
(`0x0E`, `0x09`, `0x31`); `focus_found_pixel()` writes two `uint16_t` halves,
i.e. two adjacent palette pixels. Every one of those is a byte-per-pixel
assumption.

On DIGIC 4/5 `bmp_vram_real()` *is* the visible buffer, so the distinction never
existed and upstream's `bmp_vram_real()` was correct there. On this body it
pointed 16-bit YUV colour words at a 32-bit RGBA surface, and then the next
20 Hz refresh rewrote all 518400 pixels from the indexed buffer anyway. That is
exactly "`zd_ok` climbs, screen stays clean".

Fix: `bmp_vram_overlay()` in `bmp.c` - the indexed surface with a real NULL
check (`bmp_vram()` adds `BMP_HDMI_OFFSET` unconditionally, so a failed
allocation would return `0x71B8`, a non-NULL pointer into low memory). Used by:

* `zebra.c` `draw_zebras()` - zebras
* `zebra.c` `draw_zebra_and_focus()` - focus peaking
* `zebra.c` `draw_zebras_raw_lv()` - raw zebras (feature off, kept consistent)
* `zebra.c` `show_overlay()` - the saved-overlay player
* `falsecolor.c` `draw_false_downsampled()` - false colour

`draw_zebra_and_focus()` now also sets `ml_refresh_display_needed = 1` after the
guards, so the conversion happens on the frame the overlay was drawn for rather
than whenever the HUD text next triggered one.

### 11.26.4 Two more things the self-inspection paid for

**`focus_peaking_disp`** is `#define`d to 0 unless `CONFIG_DISPLAY_FILTERS &&
FEATURE_FOCUS_PEAK_DISP_FILTER` (zebra.c:410-416), so the early return that
expects Canon's display-filter chain was already dead code here. Step 97 makes
that explicit with an `#ifdef` instead of relying on a macro that happens to be
zero - the day someone defines the switch, the branch must not come back
without the chain it needs.

**Zebra and false colour share one draw slot**:
`if (falsecolor_draw) draw_false_downsampled(); else draw_zebra_and_focus();`.
Turning false colour on therefore stops zebras and peaking, and the reverse.
The control panel enforces the exclusion in both directions so "zebra is
broken" cannot be produced by a setting three rows away.

### 11.26.5 The 功能 page becomes a control panel (thirteen rows)

Step 96 shipped a read-only browser of upstream's menu tree - sixteen menus,
fifty-nine entries, nothing changeable - which answered "what does ML have" and
not "make my zebras appear". The only place an overlay could be switched on was
a menu this port does not route to.

`bringup_ctl_*` in `zebra.c` is now the single table, for the same reason
`bringup_set_peaking()` exists: most of these variables are `static CONFIG_INT`
there, so no other translation unit can see them.

| # | label | variable | range |
|---|---|---|---|
| 0 | 斑马纹 | `zebra_draw` | 0/1 |
| 1 | 上限 | `zebra_level_hi` | 0..100, step 5 |
| 2 | 下限 | `zebra_level_lo` | 0..100, step 5 |
| 3 | 对焦峰值 | `focus_peaking` | 0/1 |
| 4 | 峰值颜色 | `focus_peaking_color` | 0..7 (R G B C M Y C1 C2) |
| 5 | 阈值 | `focus_peaking_pthr` | 1..20 |
| 6 | 伪彩 | `falsecolor_draw` | 0/1 |
| 7 | 伪彩板 | `falsecolor_palette` | 0..5 |
| 8 | 直方图 | `hist_draw` | 0 off / 1 luma / 2 RGB |
| 9 | 波形 | `waveform_draw` | 0/1 |
| 10 | 点测光 | `spotmeter_draw` | 0/1 |
| 11 | 保存 | `config_save()` via the dirty flag | action |
| 12 | 测速 | SD benchmark | action |

Keys on that page: **UP/DOWN** adjust (`BGMT_PRESS_UP 0x36`,
`BGMT_PRESS_DOWN 0x3d`), **SET** next row, **INFO** step/run, **LEFT/RIGHT**
still walk the tab strip. UP/DOWN are consumed only on this page, so Canon's own
LV navigation is unchanged everywhere else. Five rows visible, thirteen behind a
scroll window.

Every row is a RAM write into an ML variable followed by the same
`bringup_config_dirty` handshake the two old switches used; the parked task
turns that into one `config_save()` on the card. No key press touches the card.

### 11.26.6 The SD benchmark, natively

`bench.mo` builds (step 95b) but cannot be loaded: the loader, the relocation
and the module task are upstream code that has never run on this body. Its job,
though, is only to call `FIO_*` - which this port already links.

`sd_bench_run()` in `init.c` writes 16 MB in 64 KB chunks to
`ML/DATA/SPDTEST.BIN`, reads it back, removes it, and reports MB/s x 10 for
both. It runs from the parked init task, never from the key handler: the menu
sets `sd_bench_request`, and the park loop - now ten 500 ms slices instead of
one 5 s sleep, so the 5 s cadence is unchanged but a request starts within
0.5 s - picks it up. 64 KB because below the card's write granularity a
"sequential" test measures the buffer cache; the allocator falls back to a 4 KB
static buffer if `_AllocateMemory` refuses.

This is the one feature that cannot be ported from 5D3 at all - 5D3 has no UHS
SD slot. The number this prints is the reason the port exists.

### 11.26.7 Build result

```
autoexec.bin   372544 B
md5            52ae7fcc00171f3fb794cfe14ab84fc5  (pre-notes build)
XOR            0x00000000
build tag      s97
CJK font       145 glyphs / 12760 B / 22x22
```

### 11.26.8 Verification checklist

1. Power on, LV, press TRASH, **LEFT/RIGHT** to 功能.
2. `zebra words` in the note band must be **non-zero** and `buf` must be a
   `0x...` value ending in a multiple of 4 - if words stays 0, the luma test
   never fired and the geometry is the next suspect.
3. **斑马纹 = 开**, 上限 95: point at a blown highlight - red diagonal stripes.
   下限 10: point at shadow - blue stripes.
4. **对焦峰值 = 开**, 峰值颜色 R: edges of an in-focus subject light up red.
5. **伪彩 = 开** (this turns 斑马纹 off by design): the frame becomes a
   false-colour map.
6. **测速**: press INFO on row 12; within a second the note band shows
   `running`, then `write x.y / read x.y MB/s`. `B2.TXT` gains
   `BS write ms` / `BS read ms` / `BS wr x10` / `BS rd x10`.
7. The 自省 page's third note line shows `zwords` / `zbuf` / `zd` live, which
   is the same evidence without pulling the card.

---

## 11.27 step 98 (2026-12-08) - "还是不行" gets an answer that does not need the menu

### 11.27.1 What step 97 was up against

The report after step 97 was the same three words as before it: **还是不行**.
That is not a lot to work with, and step 97 had already removed the one cause
the evidence pointed at - every overlay was drawing into the RGBA layer while
`refresh_yuv_from_rgb()` rebuilt that layer from the indexed surface 50 times a
second, so the pixels were painted and then thrown away.

With that fixed, the counters on the 自省 page (`zwords`, `zbuf`, `zd`) and
`OVL.TXT` on the card answer "did the draw run".  They cannot answer the next
question, which is the one that actually matters:

> is *anything* this firmware paints reaching the LCD?

Every previous step has answered that question by inference - from counters,
from a card dump, from a photograph of a screen that showed nothing.  Step 98
answers it by painting something that cannot be mistaken for a subject.

### 11.27.2 叠加自检 - a block that is either there or not

`bringup_draw_selftest()` in `zebra.c` paints a 200x120 block at (60,60):
solid red fill, 2 px white border, yellow diagonal, 2 px per row.  It runs
**outside** the false-colour / zebra either-or and outside every threshold
gate, so no condition belonging to another feature can suppress it.  It reads
no sensor, evaluates no luma test and touches no Canon structure beyond
`bmp_vram_overlay()`.

It is **on at boot** and expires after 30 seconds.  That is deliberate: the
tester powers the body on, enters LiveView, and either sees a red block in the
upper left or does not - no menu, no card pull, no ambiguity.  After 30 s it
clears itself and the panel can arm it again from 工具.

Two details that are not obvious:

* **Both buffers are written.**  `draw_zebras()` paints `BP = MP = color` and
  `little_cleanup()` restores every pixel where `BP != MP`.  A self-test that
  wrote only the visible buffer would be erased by the very next zebra pass -
  which is precisely the "it drew and then it vanished" symptom this port kept
  reporting.  `ovl_paint_both()` writes both.
* **`bmp_fill()` is not used for the rectangle.**  It clamps a pixel short of
  the right and bottom edges.  On a test pattern a missing edge reads as a
  rendering fault rather than as a bug in the test.

If the block appears: the pipeline is sound and every missing feature is a gate
inside its own draw function - the next step is thresholds, not geometry.
If it does not appear: nothing else in `zebra.c` can show either, and the next
step is the geometry chain (`bm2lv.sx/sy`, `os_ex`, `lv_pitch` against
`0x7F035800`), which the OVL.TXT of 2026-12-07 23:31 already shows to be
self-consistent.

### 11.27.3 录制指示 and 清屏

**录制指示** is a red dot and `mm:ss` on a black plate at (40,34), drawn from
`__recording` - the flag ML already maintains from Canon's property handler.
The start time is captured on the rising edge, so no new state is needed.  It
repaints once per second, plus a slow repaint in case Canon painted over it.

**清屏** is `redraw()` - `fake_simple_button(MLEV_REDRAW)`, ML's own
wipe-and-repaint path, the same call the hiprio task already makes when
LiveView genuinely ends.  It is the recovery gesture for a stripe or a peaking
pixel that got left behind with nothing to erase it.

### 11.27.4 截图 - the evidence the card dump could never carry

`shot_run()` writes the 720x480 indexed surface to `ML/DATA/VRAM.BMP`, one row
at a time, with a 2160-byte static buffer and no allocator at all.

It is written by hand rather than through `take_screenshot()` for one reason:
that function converts to 24-bit RGB through a 1 MB `malloc`, and `malloc` of
that size is exactly what fails on this body - the BMP mirror had to fall back
to `_AllocateMemory` in step 95.  A row-at-a-time writer either works or fails
on `FIO_CreateFile`, never on memory.

Pixels are palette indices, not colours: grey = index * 4.  That is not the
on-screen colour, but it preserves structure - zebra stripes, the self-test
block and the menu all land at distinct levels, and "the buffer is empty" is
unambiguous at a glance.  This is the file to send when the screen shows
nothing and the counters say the draw ran.

Like the SD benchmark, the write happens in the parked task.  No key press
opens a file.

### 11.27.5 The 工具 page, and why the intervalometer is not on it

The page is a second table (`bringup_tool_*`, in `init.c` next to the parked
task) behind the same renderer as 功能 (`mp_draw_list()`), so the two pages
cannot drift apart.  Four rows:

| row | 名称 | kind | what it does |
|---|---|---|---|
| 1 | 叠加自检 | switch | arms the block for 30 s |
| 2 | 录制指示 | switch | red dot + elapsed |
| 3 | 清屏 | button | `redraw()` |
| 4 | 截图 | button | `ML/DATA/VRAM.BMP` via the parked task |

`shoot.c` still carries a complete intervalometer - state machine in
`shoot_task()`, trigger logic in `intervalometer_check_trigger()`, shutter
through `take_a_pic()`.  Wiring it to this panel found two blockers, and both
were found by reading the code rather than by crashing the body:

1. **`shoot_task` is never created.**  It is not in `keep[]` in `init.c`, and
   `take_a_pic()` acquires `shoot_task_rlock`, which `shoot_task` creates.
   With the task absent the lock is NULL and the first shot dereferences it.

2. **The shutter has no stub.**  `lens_take_picture()` fires with
   `call("Release")`, and `"Release"` does not exist in
   `platform/5DS.114/stubs.S`.  `call()` is a *runtime* name lookup, so the
   build links happily and the jump target is zero at run time.  Bypassing
   `take_a_pic()` therefore does not help.

Both are fixable - locate `Release` in ROM1.BIN the way the FIO entries were
located, then add `shoot_task` to `keep[]` - but each is a boot-level change
that can produce exactly the Err 70 this port has spent twenty steps on.
Shipping a button that jumps to address zero, on a night the tester is asleep
and cannot recover the body, is not a trade worth making.

**Battery is deliberately not read either.**  `src/battery.c` is behind
`CONFIG_BATTERY_INFO`, which this platform does not define, so
`GetBatteryLevel()` does not exist in the image.  Making it exist means
registering `PROP_BATTERY_REPORT` and `PROP_BATTERY_HISTORY` on a property
layer that has never been verified - the exact class of change that produced
Err 70 in step 89.  A percentage on a diagnostic page is not worth it.  The row
shows card free space instead, read from `struct card_info`, which is a plain
struct read.

### 11.27.6 Build result

```
autoexec.bin   376064 B
md5            99bb91b631c25ba478d9ea62f7175b12  (the binary on the card)
XOR            0x00000000
build id       61f9f35 dev                       (the code commit; the two
                                                  commits after it touch only
                                                  this file, so the binary is
                                                  still current)
build tag      s98
CJK font       152 glyphs / 13376 B / 22x22
```

### 11.27.7 Verification checklist

1. Power on, enter LiveView.  **Do not touch anything for 30 s.**
   * A red block with a white border and a yellow diagonal appears at the
     upper left -> the overlay path works; go to 3.
   * Nothing appears -> the overlay path is still broken; go to 2.
2. Press TRASH, LEFT/RIGHT to 自省.  Read `zwords` / `zbuf` / `zd`, then 工具
   -> 截图 and open `ML/DATA/VRAM.BMP` on the card.  That file is the ground
   truth: if the block is in the BMP but not on the LCD, the draw is right and
   the *present* is wrong; if the BMP is empty, the draw never happened.
3. Press TRASH, LEFT/RIGHT to 工具.  The four rows are 叠加自检 / 录制指示 /
   清屏 / 截图.  UP/DOWN toggles the two switches, INFO presses the two
   buttons.
4. 叠加自检 -> 开: the block comes back for 30 s, then clears itself.
5. 清屏: the screen is wiped and repainted; a stuck stripe disappears.
6. 截图: note band shows `last shot done` within a second; `VRAM.BMP` is
   345,654 bytes.
7. Back on 功能, with 叠加自检 **off**: 斑马纹 / 对焦峰值 / 伪彩 as in 11.26.8.
   The self-test block and the zebra stripes go through the same buffer, so
   step 1 has already predicted the answer.

## 11.28 step 99 (2026-12-08) - the SD test reads the card, and the console stops appearing

### 11.28.1 What the tester said

> 测速可以了但是只能测出写入，读取测不到，而且每次波动很大。我记得ML 里是
> benmark还是啥。然后红方块出现了，我又弹出来很多别的东西，

Four observations. The first two are one bug in `src/init.c`, the third is the
same bug's second half, and the fourth is the answer step 98 was built to get.

Read that carefully, because it settles a question that had been open since
step 97: **the red block appeared.** Something this port drew reached the LCD.
Everything from here on is a gate inside a draw function, not a broken overlay
pipeline.

### 11.28.2 The read returned zero because `FIO_ReadFile()` was told to

`src/fio-ml.c:632`:

```c
int FIO_ReadFile( FILE* stream, void* ptr, size_t count )
{
    if (ptr == CACHEABLE(ptr))          /* i.e. the caller passed cached RAM */
    {
        if (!streq(get_current_task_name(), "run_test"))
            printf("fixme: please use fio_malloc (in %s)\n", ...);
        ASSERT(count <= 8192);          /* <-- step 97 read 64 KB at a time */
        void * ubuf = fio_malloc(count);
        if (!ubuf) { ASSERT(0); return 0; }     /* <-- and this is what ran */
        ...
    }
    return _FIO_ReadFile(stream, ptr, count);
}
```

Two things had to be true for step 97 to read nothing, and both were:

1. the buffer was cacheable, so the assert branch was taken at all;
2. `fio_malloc()` returned NULL, so the branch returned 0 rather than reading
   through a bounce buffer.

Point 2 was already documented on this port.  §3.2 and the step-78 UHS probe
both recorded that `fio_malloc()` asks for `MEM_DMA` and every allocator here
reports a zero-sized DMA pool, which is why upstream's own `card_bench.mo`
cannot run on this body either.  So the read did not return a small number or
a wrong number: it returned `0`, `sd_bench_rd_x10` stayed at its initial zero,
and the menu printed `0.0`.  That is exactly what the tester saw.

The write half is the interesting contrast.  It produced a number, and it was
not wrong - it was just noisy.  It worked because of `src/fio-ml.c:663`:

```c
int FIO_WriteFile( FILE* stream, const void* ptr, size_t count )
{
    if (ptr == CACHEABLE(ptr))
        sync_caches();                  /* <-- correct, and 256 of them */
    return _FIO_WriteFile(stream, UNCACHEABLE(ptr), count);
}
```

`sync_caches()` pushed the pattern out to RAM before every write, so the card
always got real bytes.  The read had no such rescue.

### 11.28.3 "很多别的东西" was the console, and it was the same bug

A failed `ASSERT` on this port is not a quiet return.  The chain is:

```
ASSERT(count <= 8192)
  -> ml_assert_handler()          src/init.c:2203
  -> request_crash_log(2)         src/debug.c:527
  -> crash_log_step()             src/debug.c:598
  -> save_crash_log()             writes ASSERTnn.LOG to the card
  -> console_show()               src/debug.c:593   <-- full-screen text console
```

`console_show()` takes the whole screen.  The read loop hit the assert on its
first chunk, so the live view disappeared under a wall of text with a backtrace
and `lv:` / `mode:` values, and an `ASSERTnn.LOG` appeared on the card.  That is
the "很多别的东西".  It was not a new fault and it was not Canon: it was this
test reporting its own bug, loudly, because that is what `ASSERT` is for.

So one wrong pointer produced both complaints: no read number, and a screenful
of console.  Fixing the pointer fixes both.

### 11.28.4 The jitter was 256 full data-cache flushes

`FIO_WriteFile()` calls `sync_caches()` **once per call**.  Step 97 wrote 16 MB
in 64 KB chunks, so a single measured pass performed 256 cache flushes, and
each flush walks the whole D-cache and pushes every dirty line to RAM - the
518400-byte BMP mirror, the font, whatever Canon had warm.  The cost of that
varies with how much of the cache happens to be dirty at that instant, which is
a property of the menu redrawing itself, not of the card.  The card was being
blamed for the GUI's cache footprint.

A 1 MB chunk makes it 16 flushes instead of 256, and passing the uncached alias
makes it zero.

### 11.28.5 What `modules/bench/card_bench.c` does, and what was taken from it

The tester's "我记得ML 里是 benmark还是啥" is `modules/bench/`.  Its card test
is `card_bench.c`, and four of its habits were adopted:

| upstream | here |
|---|---|
| `FIO_ReadFile(f, UNCACHEABLE(buf), bufsize)` (line 79) | same - the whole point |
| writes from the literal `0x50000000` (line 30) | **not usable**: that is a DIGIC 5 RAM address. This port writes from its own buffer's uncached alias, which has the same effect on `FIO_WriteFile()`'s branch |
| `card_benchmark_wr(16*1024*1024, 1, ...)` as a warm-up, result discarded (line 150) | half-size warm-up pass, measured, logged, thrown away |
| several buffer sizes, each run to a 5 s time limit (lines 150-161) | one size chosen by an allocation probe, three full passes, best kept |

`fio_malloc()` was deliberately **not** used for the buffer.  Upstream needs it
because it writes from a fixed address and has to own a DMA-safe region; here
it returns NULL (see 11.28.2), so the buffer comes from `_AllocateMemory()`,
which is the allocator that is known to work on this body (§11.24).

The warm-up matters more than it looks.  The first megabytes into a freshly
created file pay for FAT and directory updates and, on a card that has been
written before, for its own garbage collection.  That is a genuine slow
outlier, and with a single sample it was dragging every reported number down by
a different amount each time - which is what "每次波动很大" describes.

### 11.28.6 Why the uncached alias is safe here, and the one trap

`UNCACHEABLE(x)` on this platform is `x | 0x40000000` (`src/mem_defs.h:16`).
That the alias is mapped and usable is not an assumption: `FIO_WriteFile()` has
always handed `UNCACHEABLE(ptr)` to Canon for every write ML performs, including
the boot log and `config_save()`.  If the alias were not mapped, none of those
would ever have worked.

The trap is on the fill, not the transfer.  Writing the pattern to `buf` would
leave it dirty in the cache; the DMA engine reads RAM, sees whatever was there
before, and writes garbage to the card at full speed - a benchmark that measures
nothing and looks healthy.  So the pattern is written through `ub` as well, and
one `sync_caches()` runs first so that any dirty line left by the previous owner
of that heap block cannot be written back over it later.

### 11.28.7 What the numbers should look like

```
5D3 SD slot          ~20 MB/s      legacy, and it slows the whole body down
5DS SD slot          104 MB/s bus  UHS-I SDR104
expected write       55 - 75 MB/s  sustained, 55-70 percent of bus
expected read        70 - 90 MB/s
```

Below ~55 MB/s write is worth pursuing the SD clock functions listed in the
step-78 log; at or above it the card and the protocol are the limit and
overclocking buys little.  `SPDBENCH.TXT` computes the percentage for you.

### 11.28.8 The self-test block no longer arms itself

Step 98 turned it on at boot because nothing on this port had ever put a pixel
into that buffer, and the answer had to be visible without asking the user to
do anything.  The answer came back "yes" (§11.28.1), so from step 99 the block
starts off and lives in the 工具 page as a switch.  That also removes one known
source of red pixels from the live view, which makes the next report easier to
read: anything coloured on screen from now on is 斑马纹 / 对焦峰值 / 伪彩.

### 11.28.9 Build result

```
autoexec.bin   378112 B
md5            879e10741f53df46d9ed0762e374a170
XOR            0x00000000
build id       7c3efb2 dev
build tag      s99
CJK font       152 glyphs / 13376 B / 22x22   (unchanged - no new labels)
```

New on the card: `ML/DATA/SPDBENCH.TXT`, rewritten on every run, one line per
pass plus best/worst and the bus percentage.  `ML/DATA/SPDTEST.BIN` is removed
at the end of the run, so it never accumulates.

### 11.28.10 Verification checklist

1. Power on, TRASH -> 功能 -> 测速, press INFO.  The value column shows `..`
   while it runs (about four seconds), then `best_wr/best_rd`.
2. **No console.**  If the screen fills with text, an `ASSERTnn.LOG` is on the
   card - read it, it names the line.  With this change nothing in the bench
   should assert at all.
3. 诊断 page, bottom note band: `sd wr <best>/<worst>  rd <best>/<worst> done`.
   Best and worst should now be within a few MB/s of each other.  A spread of
   tens of MB/s means the jitter has another source and the numbers in
   `SPDBENCH.TXT` will show which pass was the outlier.
4. Read must be non-zero.  That is the whole point of this step.
5. Open `ML/DATA/SPDBENCH.TXT` on a PC: three write passes, three read passes,
   best/worst for each, and `write / bus` as a percentage.
6. Sanity: write should land near 55-75 MB/s and read above it.  If write comes
   back at ~20 MB/s the body is not negotiating UHS-I at all and the SD clock
   work in the step-78 log becomes the next task, not a footnote.
7. 工具 page: 叠加自检 now reads 关 at boot.  Turn it on to confirm the overlay
   still draws; it clears itself after 30 s.

### 11.28.11 Added at the same time: `gdin`, because the red block proved the pipeline

The tester's "红方块出现了" is worth more than it looks.  The block and the
zebra stripes go through the same buffer, the same task and the same
`BMP_LOCK`, so the block appearing means the plumbing is sound and every
missing overlay is a **gate inside its own draw path**.  There is exactly one
gate that the block never passes through:

```c
static int draw_zebra_and_focus( int Z, int F )
{
    ovl_draw_call++;
    if (unlikely(!get_global_draw())) return 0;    /* <-- here */
```

`get_global_draw()` (`src/zebra.c:529`) ANDs eight conditions and returns a
bare 0 with no hint which one failed.  The 自省 page printed `gdraw`, but
`bringup_get_gdraw()` returns `global_draw` - the *menu setting* - not the
verdict, so a setting of 1 next to a dead overlay said nothing.  That is a
reporting bug of this port's own making and it is now fixed:

`bringup_gdraw_inputs()` returns the eight conditions as a bitmask and the 自省
page prints it as `gdin %x`:

| bit | condition |
|---|---|
| 0x01 | `ml_started` |
| 0x02 | `global_draw` (the menu setting) |
| 0x04 | `lv_disp_mode == 0` |
| 0x08 | `!idle_globaldraw_disable` |
| 0x10 | `bmp_is_on()` |
| 0x20 | `DISPLAY_IS_ON` |
| 0x40 | `!LV_PAUSED` |
| 0x80 | `job_state_ready_to_take_pic()` |

A set bit is satisfied, so **the lowest clear bit names the shut gate**.  The
one to expect first is 0x04: upstream's own warning string is "Press INFO
(outside ML menu) to turn Canon displays off", i.e. Canon's own info bar has to
be cycled off before `lv_disp_mode` reaches 0 and ML is allowed to draw.  On
this body Canon's default LV display has never been checked, so this is the
first thing to look at rather than the last.

`0xFF` with a dead overlay would mean `get_global_draw()` is not compiled in at
all (`FEATURE_GLOBAL_DRAW` off), which is the only way past the function.

Everything here is read-only.  Every term is one `get_global_draw()` already
evaluates on each hiprio pass, so the extra line adds no contact with Canon and
cannot change what the pipeline does.

## 11.29 step 100 (2026-12-08) - the joystick reports quadrants, and the zebra threshold was above the frame

### 11.29.1 What the tester said, and the four things in it

> 我买了读卡器，卡插在电脑上了，我刚才发了5张图正好碰到上下文压缩，不知道你看到了没，虽然红方块加载出来了 但是斑马纹高光峰值对焦很多功能还都是不行的，操作逻辑也很怪因为左右tab切换用的遥感，上下切换没有而是用确认代替下键，info代替确认键。你想想优化一下，这一版我还没上级，不行你就再加点你需要的自省模块

Four separate claims:

1. The reader works, the card is readable, so the evidence is now on a drive
   letter instead of a network share.  It is **H:**, not `//192.168.10.2/sd2`;
   `deploy-step99.sh` still names the share and would have failed.
2. The red block draws, so the overlay chain is proven end to end.
3. 斑马纹 / 高光 / 对焦峰值 do not draw.
4. The keys are backwards: 左右 tab switching works on the stick, 上下 does
   nothing, SET acts as "down" and INFO acts as "confirm".

And one permission: this build has not been flashed, so instrumentation is free.

### 11.29.2 The keys: the code was never wrong, the assignment was

Steps 93-98 wired:

| key | code | what it did |
|---|---|---|
| LEFT / RIGHT | 0x3a / 0x39 | next / previous page |
| SET | 0x04 | move to the next row |
| INFO | 0x07 | toggle the selected item |
| UP / DOWN | 0x36 / 0x3d | adjust a value, **only on the two value pages** |

On the body that reads exactly as the tester described it: up and down do
nothing (on the three read-only pages they genuinely do nothing), SET walks
down the list, INFO confirms.  Nothing is broken; the buttons are just doing
each other's jobs.

The reason UP/DOWN looked dead on the value pages too is in `H:/B2.TXT`, the
key trace pulled on 2026-12-08:

```
0x50 0x51 0xFFFFFFF9 0x0D 0x3B 0x3B 0x40 0x3C 0x3A 0x38 0x3B 0x40 0x37 0x3C 0x40
0x37 0x61 0x5D 0x5F 0x62 0xFFFFFFF9 0x50 0x51 ...
```

`0x37 / 0x38 / 0x3b / 0x3c` - UP_RIGHT, UP_LEFT, DOWN_RIGHT, DOWN_LEFT - are
dense.  The exact cardinals `0x36 / 0x3d` are almost absent.  The 5DS
navigator is a stick, and a stick pushed "up" lands in one of the two upper
quadrants.  A menu listening for `0x36` alone therefore hears nothing at all.
`0x3a` (LEFT) does appear, which is why tab switching already worked: the
stick does emit cardinal codes horizontally.

So `mp_key_vertical()` folds each quadrant onto its vertical component:

```c
static int mp_key_vertical(unsigned int key)
{
    switch (key)
    {
        case 0x36:                  /* UP          */
        case 0x37:                  /* UP_RIGHT    */
        case 0x38:                  /* UP_LEFT     */
            return -1;
        case 0x3d:                  /* DOWN        */
        case 0x3b:                  /* DOWN_RIGHT  */
        case 0x3c:                  /* DOWN_LEFT   */
            return 1;
    }
    return 0;
}
```

LEFT and RIGHT are deliberately **not** in that table, so a horizontal press
can never be read as vertical.

The new assignment, on all five pages:

| key | code | job |
|---|---|---|
| LEFT / RIGHT | 0x3a / 0x39 | page, unchanged |
| UP / DOWN (+ quadrants) | 0x36/0x37/0x38, 0x3d/0x3b/0x3c | move the selection, wrapping |
| SET | 0x04 | the only confirm |
| INFO | 0x07 | GlobalDraw on/off |
| TRASH | 0x0D | minus, **on the two value pages only**; closes the menu elsewhere |

SET on a value row steps the value up.  That leaves no way down, which matters
most for 上限 - the one number §11.29.3 says needs tuning - so TRASH is the
minus key there.  It is the delete button, the menu already swallows its press,
and the footer names it.  The 功能 footer now reads
`U/D row  SET +  TRASH -  L/R page`.

INFO taking GlobalDraw is upstream ML's own binding outside the menu, and it is
the fastest way to answer "am I looking at ML or at Canon?" - flip it and watch
the overlays stop.  It is also the first row of the 拍摄 page, so the key and
the row now do the same thing instead of two different things.

### 11.29.3 The zebra: `zebra_words` was zero because the threshold was above the brightest pixel

`H:/OVL.TXT` from the 2026-12-08 session:

```
global_draw = 0x00000003      zebra_draw = 0x00000001
draw_call = 0x000008F5        draw_pass = 0x000008F5
bvram_null = 0                mirror_null = 0
zd_ok = 0x000002D4            zebra_words = 0x00000000
hist_total = 0x00015180       hist_peak = 0x0000007B   hist_bin0 = 0   hist_bin127 = 0
falsecolor = 0x00000000       peaking = 0x00000001
```

Every gate open, the buffer present, the body of `draw_zebras()` entered 724
times, and not one pixel painted.  Two candidates were left: the threshold was
above anything in the frame, or the loop reads the wrong buffer.

The card also carries `ML/SETTINGS/MAGIC.CFG`, and it settles it:

```
focus.peaking = 1
zebra.colorspace = 1
disp.mode.x = 455
```

`zebra.colorspace = 1` is **RGB clipping**, not luma.  And `zebra.thr.hi` is not
saved, so it was at its default of 99:

```
zlh = 99 * 255 / 100 - 1 = 251
```

The histogram puts its mode at bin 123 of 128 and leaves bin 127 empty, so the
brightest luma anywhere in that frame was somewhere in 246..251.  Both branches
of `draw_zebras()` test against `zlh = 251`:

* luma branch: `if (p0 > zlh)` - 247 > 251 is false
* RGB branch: `if (R > zlr)` with `zlr = zlg = zlb = 251` - same

So neither branch could paint, and the RGB branch additionally writes
`BN = MN = BP = MP = 0` on the "nothing clipped" path, i.e. it actively clears
the overlay it is standing on.  That is why the screen was clean rather than
merely zebra-less.

The fix has three parts:

1. `zebra.thr.hi` default 99 -> **90**, i.e. 229.  99 is upstream's default and
   it is right on a 5D3, whose LV buffer really does reach 255 on a blown
   highlight.  This body's does not.  229 is below the white point whether the
   buffer is full-range (white 255) or limited-range (white 235), so the first
   flash shows something either way, and the 自省 page prints the measured range
   next to the threshold so the next round of tuning is a reading.
2. `ML/SETTINGS/MAGIC.CFG` on the card: `zebra.colorspace 1 -> 0`, backed up as
   `MAGIC.CFG.step99.bak`.  Luma is the reader the 上限 number was designed
   around.
3. 斑马色 on the 功能 page showed **开/关** because its range happens to be
   0..1, so the row looked like a switch that did nothing while it was silently
   selecting the RGB branch.  It now prints 亮度 / RGB.

### 11.29.4 自省 gains the eight numbers that separate the remaining explanations

`zwords` alone cannot tell "nothing was that bright" from "the loop is reading
chroma".  The 自省 page's fourth line is now:

```
hi%u lo%u cs%u lv%u-%u  pk%u/%u t%u a%u
```

| field | meaning | how to read it |
|---|---|---|
| `hi` / `lo` | the `zlh` / `zll` actually used | a 99 here means 251 |
| `cs` | 0 = luma reader, 1 = RGB clipping | the two paint from different tests |
| `lv` | darkest-brightest luma the loop walked | `hi` above `lv`'s top = nothing that bright |
| `pk` | painted / cleared the threshold | 0 / 0 = the Laplacian found nothing |
| `t` | the adaptive peaking threshold | pinned at 15 with `pk` 0 = wrong memory |
| `a` | 1 or 2 = dirty-pixel `malloc` failed | 0 = both buffers are there |

`ovl_zebra_cs` exists because the 自省 page used to report the **luma** reader's
numbers while the card was in **RGB** mode, so the two disagreed and neither
said so.  `lvmax`/`lvmin` are now sampled on both branches - previously only the
luma branch filled them, which left 255-0 (the initialisers) on an RGB card and
read like a broken reader.

`focus_found_pixel()` now returns 1 when it painted and 0 when one of its four
occupancy guards turned the hit away, and the caller adds the return value
instead of incrementing.  Before this, `nover = 4000, words = 0` and
`nover = 4000, words = 4000` were indistinguishable, and they mean opposite
things: the first is "the mirror is already occupied", the second is "peaking is
working".

### 11.29.5 Build result

| | |
|---|---|
| `autoexec.bin` | 378752 B |
| md5 | `e24a97cd6999f48f5cf4ff20502c9a2c` |
| build id | `d2e375e dev` |
| `ML_BUILD_TAG` | `s100` |
| xor check | 0 |
| `make` | `MAKE_EXIT=2`, the `zip` binary only |

Deployed with `deploy-step100.sh`, which uses **`CARD=/h`** - the reader, not the
old `//192.168.10.2/sd2` share.  Both `/H/autoexec.bin` and
`/H/autoexec.step100.bin` carry the md5 above.

### 11.29.6 Verification checklist for the next flash

1. Badge reads **s100** and `d2e375e dev`.  If it reads `s99` the card did not
   take the copy.
2. 拍摄 page, stick up and down: the highlight must move row to row.  If it
   does not, `mp_key_vertical()` is not seeing the codes and the raw key is on
   the footer as `0x..`.
3. SET on 斑马纹 must toggle 开/关 and repaint.  SET on 上限 must move the
   number; TRASH must move it the other way.
4. INFO must stop every overlay at once and bring them back.
5. 自省 page, bottom line.  This is the one that matters:
   * `cs0` - the card took the colorspace fix.  `cs1` - it did not.
   * `lv ..-..` - the real luma range.  If the top is ~235 this body is
     limited-range and 229 is correctly placed; if it is ~255, 上限 can go back
     up to 95.
   * `hi 229` with `lv` topping out under 229 means the frame had nothing
     bright, not that the overlay is broken - point at a lamp and watch `lv`
     climb.
   * `pk` non-zero with pixels on screen means peaking works and the earlier
     "no peaking" was the threshold; `pk 0/0` with `t15` means `peak_d2xy()` is
     reading the wrong memory; `pk 0/N` with `N` large means the occupancy
     guards are the blocker; `a1`/`a2` means `malloc` is failing and the
     allocation needs to move to `_AllocateMemory()`.

### 11.29.7 What is still open

* 伪彩 (`falsecolor_draw`) was 0 on the card, so it has never been tested.  It
  shares one draw slot with zebra - `if (falsecolor_draw) draw_false_downsampled();
  else draw_zebra_and_focus();` - and `bringup_ctl_step_value()` already turns
  one off when the other goes on.  Turning it on is now one SET press on the
  功能 page.
* 高光 in the tester's list is the zebra itself; there is no separate Canon
  highlight-warning path on this body (`DIGIC_ZEBRA_REGISTER` is a DIGIC 5
  address and `FEATURE_ZEBRA_FAST` stays undefined).
* The 曝光族 double lock, `Release` / `shoot_task`, SD overclock and the module
  loader are unchanged from §11.28.7.

---

## 11.30 step 101 (2026-12-08) - the assert console is the config read, and the zebra needs a number

The five photographs from 17:25-17:28 plus the files still on the card settle
three questions that the last four builds were guessing at.  What they do *not*
show is a drawing bug: the drawing path works.  The red block in
`IMG_20261208_172842.jpg` is `bringup_draw_selftest()` - red fill, 2 px white
border, yellow diagonal - painted into `bmp_vram_overlay()` and `bvram_mirror`
and composited onto the LCD.  It appears over the ML menu because the menu is
drawn on top of a live LV frame; it is absent in `IMG_20261208_172508.jpg`
because the 30-second self-test window had expired by then, not because the
overlay path was down.

### 11.30.1 The wall of text is `read_file()`, and it fires six times per boot

`ASSERT00..05.LOG` on the card are byte-identical apart from the stack:

```
ML ASSERT:
0
at ../../src/fio-ml.c:647 (FIO_ReadFile), task ml_init
```

Line 647 is the `ASSERT(0)` after `fio_malloc(count)` returns NULL.  The line
above it is `ASSERT(count <= 8192)`, which did not fire - so the request was
small.  It was 209 bytes: `config_parse_file()` -> `read_entire_file()` ->
`read_file()` -> `FIO_ReadFile()` on `MAGIC.CFG`.

The chain is:

1. `fio_malloc()` is `__mem_malloc(len, MEM_TEMPORARY | MEM_DMA)`.  Every
   allocator that advertises DMA on this body reports a zero-sized pool
   (`CONFIG_MEMINFO_STUBS_UNVERIFIED`, §11.28), so the buffer it hands back is
   ordinary cacheable memory.
2. `FIO_ReadFile()` sees `ptr == CACHEABLE(ptr)`, prints
   `fixme: please use fio_malloc (in ml_init)`, and diverts through a second
   `fio_malloc(count)` staging buffer.
3. That second allocation is the one that fails, and the next statement is
   `ASSERT(0)`.
4. `ml_assert_handler()` writes `ASSERTnn.LOG` and calls `console_show()`,
   which is the full-screen console that buried the menu - "红方块加载出来了
   但是弹出来很多别的东西".

The same assert was waiting in every other `read_file()` caller: `bmp.c` when
loading a picture, `debug.c`, `flexinfo.c`, `tcc-gui.c`.  None of them had ever
run far enough to hit it.

### 11.30.2 The fix: drive Canon's read directly, keep the cache

`read_file()` now checks whether the destination is cacheable and, if it is,
calls `_FIO_ReadFile()` with `dcache_clean_inval_range()` on both sides of the
transfer instead of going through `FIO_ReadFile()`.  This is not a new idea in
this port - `module_load_symbols()` in `module.c` has done exactly this for the
symbol table since step 88, which is why the symbol table loads and the config
file did not.

`read_entire_file()` also stopped allocating through `fio_malloc()`.  It uses
`malloc()` and `free()`, because the DMA pool cannot serve it anyway and the
NULL it returned made every text read (config, `FONTS.DAT`, `menuidx.dat`,
presets) fail before reaching the card.

### 11.30.3 The zebra: `zd_ok = 724`, `zebra_words = 0`

`OVL.TXT` from the 17:38 run:

```
global_draw  = 0x00000003     zebra_draw = 0x00000001
get_global_draw = 0x00000000  (snapshot taken at park time, outside LV)
draw_call    = 0x000008F5     draw_pass  = 0x000008F5
zd_ok        = 0x000002D4     zebra_words = 0x00000000
zebra_buf    = 0x00DF97E4     mirror_ok  = 0x000008F6
hist_peak    = 0x0000007B     hist_bin127 = 0x00000000
```

Read it as: `draw_zebra_and_focus()` was called 2293 times, passed
`get_global_draw()` 2293 times, and `draw_zebras()` ran its body 724 times
(once per `k % 3`).  It painted **zero** pixels.  Every gate was open.  The
only remaining explanation is the comparison, and the threshold was
`zebra.thr.hi = 99` -> `zlh = 251`, while the frame's brightest luma sat in
246..251 (mode at bin 123 of 128, bin 127 empty).

So "斑马纹没有" was never a broken overlay.  It was a correct zebra with a
threshold above the brightest pixel in the scene.

Step 100 moved the default to 90 (229).  That was still a guess, and the
measured range says it was still above the frame.  Step 101 moves it to 80
(203) - low enough that a window, a lamp or a white wall has to cross it - and
puts the measured range in `OVL.TXT` so the next move is arithmetic:

```
zebra_hi / zebra_lo   the thresholds after *255/100
zebra_max / zebra_min the brightest / darkest luma byte the loop saw
zebra_cs              0 = luma branch, 1 = RGB clipping branch
```

`zebra_max` under `zebra_hi` means the frame has no blown highlight and the
threshold is the whole story.  `zebra_max` near zero on a bright scene means
the loop is reading the wrong bytes.  Those two used to look identical on the
rear screen.

### 11.30.4 Focus peaking: the same treatment, and its own five numbers

`ovl_peak_words / _thr / _nover / _alloc / _ntotal` existed since step 100 but
were only ever printed on the 自省 page - the page that the assert console was
covering.  They are now in `OVL.TXT` too, so a card pull answers "did the
Laplacian find nothing, or did the four occupancy guards turn every pixel
away, or did `malloc` fail".  `focus_found_pixel()` returns 1 only when it
actually wrote, so `nover > 0, words = 0` and `nover > 0, words = nover` are no
longer the same reading.

### 11.30.5 The navigator, restated

Unchanged from §11.29 - the mapping is already in step 100 and has not been on
a camera yet, because the card at 17:25 was still running `s98` (`ML 5DS 1.1.4
s98`, `IMG_20261208_172711.jpg`) and the s100 copy landed at 18:12.

| key | code(s) | action |
|---|---|---|
| left / right | `0x3a`, `0x39` | previous / next page |
| up / down | `0x36 0x37 0x38` / `0x3d 0x3b 0x3c` | move the selected row |
| SET | `0x04` | confirm / increase the value |
| INFO | `0x07` | GlobalDraw on/off |
| TRASH | `0x0D` | decrease the value |
| MENU | `0x0f` | close |

The quadrant codes are folded because the 5DS navigator is a joystick: the
diagonals `0x37 / 0x38 / 0x3b / 0x3c` are what it actually emits, and the
straight up/down `0x36 / 0x3d` are rare.  Binding only the straight codes is
why "上下切换没有".

### 11.30.6 Build and deployment

```
build/magiclantern.bin  375204 bytes
build/autoexec.bin      379072 bytes   md5 92a2e1fb8126086f7350415df24a5e47
MAKE_EXIT=2                            (zip only; the ELF and the binary are complete)
```

Deployed to the reader as `H:/autoexec.bin` and `H:/autoexec.step101.bin`;
all three copies verified at the same md5.  `ML/SETTINGS/MAGIC.CFG` already
carries `zebra.colorspace = 0` and `focus.peaking = 1`, and does **not** carry
`zebra.thr.hi`, so the new default of 80 is what the next boot will use.

### 11.30.7 What to check on the next boot

1. No console text over the menu, and no new `ASSERTnn.LOG` (the card has six,
   `00..05`, all from before this build).
2. `ML 5DS 1.1.4 s101` in the top right.
3. Zebra visible on a bright area with `zebra.thr.hi` at its new default.
4. 自省 page: `hi203` and a `lvmax` that is now readable - that pair is the
   whole zebra story.
5. `OVL.TXT` after a pull: `zebra_max`, `peak_words`, `peak_nover`.
6. Navigator: up/down must move the selected row, SET must confirm.

### 11.30.8 Still open

Unchanged from §11.29.7: false colour never tested, no independent Canon
highlight path, the 曝光族 double lock, `Release` / `shoot_task`, SD overclock,
the module loader, and the fact that nothing has been pushed or released.

---

## 11.31 step 102 (2026-12-08) - the guards, the press/release pairs, and a config that only now takes effect

The 19:00 photograph plus `OVL.TXT` written at 19:09 - the first 86-field dump,
so the first one that carries the numbers added in step 101.

### 11.31.1 The guards were rejecting the entire frame

```
zebra_hi   = 0xCB  (203)     zebra_max  = 0x00
zebra_lo   = 0x00            zebra_min  = 0xFF  (255)
zebra_words= 0x00            zd_ok      = 0x73
peak_nover = 0x1C0F (7183)   peak_words = 0x00
peak_ntotal= 0xB580 (46464)
```

`zebra_max = 0` **and** `zebra_min = 255` are the two initialisers at the top of
`draw_zebras()`.  They can only survive a pass if the luma read at the bottom of
the inner loop never executed - and the three occupancy guards sit *above* that
read:

```c
if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
if (BN != 0 && BN != MN) { little_cleanup(...);        continue; }
if ((MP & 0x80808080) || (MN & 0x80808080))            continue;
```

`peak_nover = 7183` with `peak_words = 0` says the same thing from the other
side: 7183 pixels cleared the Laplacian threshold and all 7183 were then
refused by `focus_found_pixel()`'s guards.  Two independent code paths, the same
verdict - the guards, not the thresholds.

The first two tests are upstream's way of staying off Canon's OSD on DIGIC 4/5,
where the BMP buffer *is* the composited framebuffer, so a non-zero byte really
does mean "Canon drew here".  On DIGIC 6 with `FEATURE_VRAM_RGBA` the surface
`bmp_vram_overlay()` returns is the indexed layer ML fills and
`refresh_yuv_from_rgb()` converts; it is not a record of foreign pixels.  They
are now counted and ignored.  Guard 3 stays - bit 7 is `cropmarks.c` marking a
pixel as its own, and a zebra inside a letterbox band would be wrong.

Stale pixels are still handled: the `else` branch at the bottom of the luma test
clears every pixel that stops exceeding the threshold, and peaking restores from
its `dirty_pixels` list at the top of each pass.

### 11.31.2 The D-pad is press/release pairs, and step 100 had them wrong

The tester's own sentence settles it:

> 按下是一次向上，按上是两次向上

"down moves up once, up moves up twice."  Both halves hold under exactly one
assignment:

| code | meaning | step 100 read it as |
|---|---|---|
| `0x36` | UP **press** | up |
| `0x37` | UP **release** | up - hence two moves per press |
| `0x38` | DOWN **press** | up - hence "down goes up" |
| `0x39` | DOWN **release** | right - hence "releasing down changes tab" |
| `0x3a` | RIGHT **press** | right |
| `0x3b` | RIGHT **release** | down |
| `0x3c` | LEFT **press** | down - hence "left never changes page" |
| `0x3d` | LEFT **release** | down |

Even code = press, odd = release, the same numbering `SET` already proves
(`0x04` press, `0x05` release).  Step 100's "the stick reports quadrants" theory
was wrong: the four codes in the trace were two press/release pairs plus two
more presses, not four diagonals.

So: only the even code acts, the odd one is swallowed (answering 0 would hand it
to Canon, which would move its own selection), and the horizontal pair is
`0x3a` / `0x3c` rather than `0x39` / `0x3a`.

### 11.31.3 `disp.mode.x = 455` only started working today

`ML/SETTINGS/MAGIC.CFG` on the card carried

```
focus.peaking = 1
zebra.colorspace = 1   ->  0   (edited at 18:11)
disp.mode.x = 455
```

Until step 101 that file was never successfully read: `read_entire_file()`
returned NULL after the assert, so every boot ran on compiled-in defaults and
the file's contents were decoration.  Step 101 made the read work, and from that
boot on `disp.mode.x = 455` was live - a display-mode bitmask left over from an
earlier experiment, now changing which LV buffer and crop the body uses.  That
is the most likely cause of "点测光也不准了直方图也不准了" appearing in the same
session as the read fix, with no histogram code changed.

The card's config has been reset to just `focus.peaking = 1` and
`zebra.colorspace = 0` (`MAGIC.CFG.step102.bak` keeps the old one).

### 11.31.4 The geometry was right all along

From the same dump:

```
bm2lv_sx = 0x800 (2048 = 2.0x)   bm2lv_tx = 0xF0 (240)
bm2lv_sy = 0x800                 bm2lv_ty = 0x3C (60)
lv_pitch = 0xF00 (3840)  lv_width = 0x780 (1920)  lv_height = 0x438 (1080)
os_ex    = 0x02D001E0 (720 x 480)
```

A 1440x960 window centred in a 1920x1080 frame: `(1920-1440)/2 = 240`,
`(1080-960)/2 = 60`.  The transform is correct, so the reader is aimed at the
right pixels - which leaves the threshold as the only reason a correctly-read
frame shows no zebra.

`hist_peak = 0x55` (bin 85 of 128, luma ~170) and `hist_bin127 = 0` again: this
body's LV luma tops out near 200, not 255.  `zebra.thr.hi` default goes
**80 (203) -> 70 (177)**, below that ceiling on purpose, so the next boot either
shows a zebra or the 自省 page's `lv` pair proves the reader is somewhere else.

### 11.31.5 Build and deployment

```
build/autoexec.bin  379520 bytes   md5 99f9d11e760b561f1ca81a2d20e06201
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step102.bin`, both verified.

### 11.31.6 What to check

1. 右上角 `s102`.
2. 摇杆：上/下各移动**一格**（不再两格），左/右各换**一页**。
3. 亮部应出现斑马纹（阈值 177）。
4. 峰值对焦在合焦边缘应有彩色描边。
5. 自省页新增一行 `n… r… g1/g2/g3 bp… mp… pgm…`：
   `r == n` 且 zwords 仍为 0 → 是阈值问题；`g3 == n` → 裁切标记占满了；
   `g1 == n` 且 `bp != 0` → 索引层里装的是画面而不是叠加层。
6. 拉卡看 `OVL.TXT` 的 `zg_*`、`zebra_max`、`peak_words`、`peak_gm`。
7. 直方图/点测光是否恢复——若恢复，`disp.mode.x` 就是元凶。

### 11.31.7 Still open

Unchanged: false colour untested, no independent Canon highlight path, 曝光族
double lock, `Release` / `shoot_task`, SD overclock (write 56.7 MB/s measured,
read still 0.0 - the read pass hands `_FIO_ReadFile` an uncacheable alias and
gets nothing back, which is the next thing to look at once the overlays are
settled), the module loader, and nothing pushed or released.

---

## 11.32 step 103 (2026-12-08) - peaking was painting noise, and the D-pad codes are not what we thought

### 11.32.1 红色乱码 is focus peaking, and it is the threshold algorithm's fault

`IMG_20261208_192636.jpg` shows the LV frame covered in red and blue speckle.
That is `focus_found_pixel()` painting sensor noise: the two colours come from
`get_focus_color(thr, e)`, which picks by edge strength, and the density comes
from the threshold being far too low.  `OVL.TXT` at 19:09 said it plainly -
`peak_thr = 0xFF` (255, the clamp) and `peak_nover = 7183` of 46464 samples
(15%).

The adaptation loop is

```c
if (1000 * n_over / n_total > focus_peaking_pthr) thr += thr_increment;
else                                              thr -= thr_increment;
...
thr = COERCE(thr, 15, 255);
```

which assumes `e` is a pixel value in 0..255.  It is not: `peak_d2xy()` sums
absolute differences of neighbouring luma bytes, so a noisy LV frame produces
`e` in the hundreds.  The clamp at 255 stops the integrator before it reaches
the noise floor, so `thr` sits pinned at 255 and 15% of the frame still passes.

Step 103 replaces the integrator with a **percentile selector** - the port's own
algorithm, not upstream's:

* during each pass, `e` is binned into 64 buckets of 16 (`ehist`);
* after the pass, walk the buckets from the top until
  `focus_peaking_pthr` per-mille of the frame is above the cut;
* the bucket's lower edge becomes the next pass's threshold.

That is scale-free - it does not care what `peak_d2xy()` returns, or whether
the body's LV is noisy or clean - and it targets a density a photographer can
read instead of a magic constant.  The default `focus.peaking.thr = 5` means
0.5% of the frame, which on a 46464-sample pass is ~230 pixels: a line drawing
of the in-focus edges rather than a snowstorm.  One frame of lag, invisible.
If a pass produces no measurements the threshold holds instead of collapsing to
zero.

### 11.32.2 The D-pad: down and right are not 0x38 / 0x3a

Tester, reading the 诊断 page:

> 下键和右键没有匹配到按键码 … 这个按钮按下去是0x40

So step 102's table is right about the pairs it kept - `0x36` up and `0x3c`
left do work, and up/left no longer double-step - but down and right are not
`0x38` / `0x3a`.  One press reports `0x40`, which is outside the range the
`0x36..0x3d` block covers.

Rather than guess a third time, the 诊断 page's key row now shows a **rolling
ring of the last eight raw codes** (`bringup_key_ring()`).  Step 64 kept the
first 24 codes after boot, which were long gone by the time the tester reached
that page; the ring keeps the last eight, so pressing up, down, left and right
once each fills the row with the four presses and their releases.

### 11.32.3 What is *not* wrong: the luma reader

Worth recording because it was the leading suspect and it is now ruled out:

* the zebra reads `(*lvp >> 8) & 0xFF` = **Y1**, and `UYVY_GET_AVG_Y` (used by
  the histogram) averages bits 24 and 8 - both are luma bytes, both correct;
* the spotmeter reads `(p >> 8) & 0xFF` from `vr[x + y*width]`, also Y1;
* `bm2lv_x_cache` **is** rebuilt when the transform changes
  (`vram.c:557`, `vram_update_luts()`), and the measured transform
  (2048/2048 + 240,60 over a 1920x1080 frame) is the correct 1440x960 centred
  window.

And the two independent readers agree with each other: the histogram's peak bin
is 85 of 128 (luma ~170) and the spotmeter reads 65% (~166).  Two different
code paths, same answer, so ML is reading *a* consistent luma - the open
question is whether that is the same buffer Canon's own histogram uses, and the
自省 page's `lv min-max` pair is the number that answers it.

### 11.32.4 Build and deployment

```
build/autoexec.bin  379904 bytes   md5 a3930bd8decc193e51ea046529baeaf0
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step103.bin`.

### 11.32.5 What to check

1. `s103`, and the LV image must be **clean** - no red or blue speckle.  Only
   in-focus edges get a thin coloured outline.
2. 诊断 页第二行现在显示最近 8 个键码。请按 **上、下、左、右** 各一次，
   把那串数字报给我（形如 `0x36 0x37 0x40 0x41 ...`），下键和右键的真实码就在里面。
3. 自省页 `lv` 那一对数字：对着亮窗和对着暗处各读一次，看它变不变。
   变了 → 读的是实时画面；一直不变 → 读的是冻结帧。
4. 斑马纹是否出现在亮部。

---

## 11.33 step 104 (2026-12-08) - one frozen pointer, and it explains everything

Two photographs, 19:41:08 and 19:41:16, a pure black frame and a pure white one.
The spotmeter reads **65% in both**, and the histogram is **the same shape in
both**.  Nothing that reads the live frame can do that, so the search was no
longer "which algorithm is wrong" but "what is it reading".

### 11.33.1 `if (!lv) return;` in `lvp_step()`

`lvp_step()` is the only code that publishes the real LV frame pointer.  It read
DispVCtrl (+0x78) every 200 ms and stored it in `lvp_ptr`; `vram.c`'s
`get_yuv422_vram()` then hands that pointer to the histogram, the spotmeter, the
zebra and the peaking.

Its first line was

```c
if (!lv) return;
```

and `lv` is ML's own LiveView flag, which on this body reads **0 while LiveView
is plainly up** - OVL.TXT has carried `lv = 0`, `lv_disp_mode = 0`,
`gui_state = 0` on every dump since step 70.  So the probe ran during whatever
moment `lv` happened to be 1, published one pointer, and never ran again.

DIGIC 6's LiveView is **double-buffered**.  `lvp_ptr` therefore stayed frozen on
one half of the pair while Canon moved to the other, and every consumer of
`get_yuv422_vram()` read a buffer that stopped being written - a still frame
from a few hundred milliseconds after boot.  White frame, black frame, same
numbers.  That is the whole mystery, and it was one line.

Step 104 removes the flag.  `lvp_plausible()` still rejects a pointer outside
DRAM, and DispVCtrl only names a frame when one exists, so the probe is safe to
run whenever the display is on.  The flip detector now also calls
`lvp_apply_vram()` so `vram_lv` follows the buffer instead of latching.

### 11.33.2 The histogram was also drawn in false colour

`hist_draw_image()` painted a luma histogram through `falsecolor_fordraw()`,
i.e. each column in a different false-colour hue.  On the rear screen that reads
as a rainbow with no shape at all - which is part of why "直方图不对" has been
hard to argue about.  A luma histogram is now white on the dark plate.

### 11.33.3 Keys: the display was unreadable, so the answer goes in a file

"按键码一直在滚动" - the rolling window never settled long enough to read, which
means either the navigator auto-repeats or something is injecting events.  Both
are visible in a count table but not in a scrolling line.

`bringup_menu_key_note()` now keeps a table of **16 distinct codes with counts**,
and the parked task writes it to `KEYS.TXT` next to `OVL.TXT` (only when a new
code arrives, so the card is not hammered).  A code sitting at several hundred
counts with no button pressed is an injected stream; four codes at one count
each are the four directions.  Either answer fixes the mapping.

### 11.33.4 Build and deployment

```
build/autoexec.bin  380352 bytes   md5 4990de940003f747fb63d1fe68c36e11
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step104.bin`.

### 11.33.5 What to check

1. `s104`.
2. **Cover the lens, then point at a window.**  The spotmeter percentage must
   change, and the histogram must move and change shape.  If it still reads 65%
   on both, the pointer is still wrong and `OVL.TXT`'s `lv_frame_disp` will say
   whether it is moving at all.
3. 峰值对焦 should now mark real edges on a real frame (and the percentile
   threshold from step 103 keeps it sparse).
4. Pull the card: `KEYS.TXT` next to `OVL.TXT`.  Report its four or five lines.

---

## 11.34 step 105 (2026-12-08) - the pointer is alive, so the thresholds have to be too

"点测光正常" - so step 104's pointer fix was right.  The three remaining faults
all follow from that fix, because the numbers being compared are now real.

### 11.34.1 The zebra threshold was above the frame, permanently

`zebra_level_hi = 70` maps to `70 * 255 / 100 - 1 = 177`, and this body's LV luma
tops out near 200 - `hist_peak` has sat at bin 85 of 128 on two separate cards,
with bin 127 empty both times.  So 177 is at the very top of the range and 95
(242) is unreachable.  Every "斑马纹不触发" since step 95 is this one fact.

Step 105 applies `zebra_level_hi` to the **measured maximum** instead of to 255:

```c
int scaled = zebra_prev_lvmax * zebra_level_hi / 100;
if (scaled < zlh) zlh = scaled;
```

Level 70 on a frame whose brightest pixel is 200 now means 140 - the brightest
30% of the range the body actually delivers - instead of 177, which marked
nothing.  Lower only, so a user who asks for a high level keeps it.  The
measured maximum comes from the previous pass (`zebra_prev_lvmax`, updated from
`lvmax` only when a pass actually sampled something).

Clamping to `max - 4` was the first attempt and was wrong: it marks the last
five luma levels and looks exactly as dead as no zebra at all.

### 11.34.2 The pointer was alive but 200 ms behind, so the histogram jumped

`lvp_step()` samples DispVCtrl five times a second; Canon flips the double
buffer thirty.  So `lvp_ptr` lagged and alternated between the two halves, and
anything that cached it read one frame, then the other - a histogram that
jumps between two shapes.

`lvp_frame_ptr_fresh()` reads DispVCtrl+0x78 directly (two volatile loads) and
falls back to the probe.  `get_yuv422_vram()` uses it, so every consumer gets
the frame Canon is displaying at the moment of the scan.  The 0x7F...... alias
is uncached, so no cache maintenance is needed - the same reason the probe can
read it.

### 11.34.3 Peaking density: 0.5% -> 0.2%, and a hard cap

The 19:53 report - "好多红点再屏幕下边五分之一有很多，上边一点没有" - is
peaking behaving *correctly* on a real frame: the bottom fifth is textured and
the top is a flat wall.  The problem is only that 0.5% of 46464 samples is ~230
pixels, and when they all land in one fifth of the frame that fifth is carpeted.

`focus.peaking.thr` default goes 5 -> 2 (0.2%), and the paint loop stops at 900
pixels per pass.  The percentile selector balances the frame as a whole and
cannot fix a regionally concentrated frame; the cap can.

### 11.34.4 Build and deployment

```
build/autoexec.bin  380416 bytes   md5 d767275be5bf7738e6f63d86bd123408
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step105.bin`.

### 11.34.5 What to check

1. `s105`.  斑马纹 should now appear on the brightest part of any frame.
2. 峰值对焦 should be a sparse outline, not a carpet, in the textured area.
3. 直方图: if it still looks wrong, the three numbers that decide it are in
   `OVL.TXT` - `hist_total` (should be 86400 in LV), `hist_peak` (the modal bin,
   0..127) and `hist_bin127` (the clipped count).  A photo of the rear screen
   next to those three numbers says whether the reader or the drawing is wrong.

---

## 11.35 step 107 (2026-12-08) - the codes were on the card all along, and a screenshot that fits in 452 KB

### 11.35.1 KEYS.TXT: counts broken, codes good

```
total = u
0x37 = u
0x61 = u
...
```

`%u` is not implemented in ML's own formatter (`-fno-builtin-printf`), so every
count came out as the literal letter.  The codes survived:

```
0x37  0x38  0x39  0x3b  0x3c  0x3f  0x40   (+ 0x5c 0x5d 0x5f 0x61 0x62 0x0d)
```

Four adjacent pairs in the navigator range, odd = release, even = press - the
numbering SET already proves (`0x04` / `0x05`):

| direction | press | release |
|---|---|---|
| up | `0x38` | `0x37` |
| down | `0x3a` | `0x39` |
| left | `0x3c` | `0x3b` |
| right | `0x40` | `0x3f` |

Two of those are pinned by the tester: "这个按钮按下去是0x40" (right is `0x40`)
and left already worked on `0x3c`.  Up/down are the remaining two pairs in body
order - the one thing in this table that could still be swapped, and it is a
two-constant flip if it is.

This also explains both halves of "我按右和下是没反应的": `0x40` was not bound
at all, and `0x3a` was bound as "next page", so pressing down changed tab
instead of moving the row.  Steps 100 and 102 both assumed the codes were
contiguous cardinals; they are four buttons with two codes each.

`bringup_keys_dump()` now prints with its own `mp_put_dec()` / `mp_put_hex2()`,
so the next `KEYS.TXT` has real counts.

### 11.35.2 `zebra_words = 0` was my counter, not the zebra

The 20:13 dump reads:

```
zebra_hi = 175   zebra_max = 250   zebra_min = 2
zg_ran   = 36716 / 37080          zebra_words = 0
```

36716 pixels went through the luma test, the frame's brightest luma is 250, the
threshold is 175 - so pixels *must* have been painted.  They were; the counter
lied.  `ovl_zebra_words` was stored on **every** call to `draw_zebras()`, and
`zd` is false on four passes out of five (`Z` is the "redraw zebras" flag), so a
skipped pass zeroed the number right after a painting one.  It is now stored
only when `zd` is true, next to `lvmax`/`lvmin`, which were already guarded -
that asymmetry is why the dump looked self-contradictory.

So the zebra has probably been painting since step 102, and the red dots in the
19:53 and 20:05 reports may be zebra and peaking together.

### 11.35.3 A screenshot that fits: two 360x240 PGMs

`take_screenshot()` allocates `720*480*3` = 1 MB and this body reports 452 KB
free, so it fails at the first `malloc`.  What is needed is not a pretty picture
but the pixels, so `bringup_dump_overlay()` writes two decimated PGM files
instead - 86 KB each, one allocation, one write:

* `ML/OVL.PGM` - the indexed overlay layer, i.e. what zebra and peaking painted
* `ML/LUMA.PGM` - the luma byte the zebra compares, sampled exactly the way the
  zebra samples it (`BM2LV_R(y) + BM2LV_X(x)*2 + 1`)

**Trigger: SET on the 诊断 page.**  The request is a flag; the parked task does
the card I/O, the same rule every other dump in this port follows.

### 11.35.4 Build and deployment

```
build/autoexec.bin  md5 9c9335b7a1882c0182a6125c593aee5a
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step107.bin`.

### 11.35.5 What to check

1. `s107`.  上/下 move the row, 左/右 change page, one step per press.
2. Point at something bright, open 诊断, press **SET** - the card gets
   `ML/OVL.PGM` and `ML/LUMA.PGM`.  Those two decide the zebra and the
   histogram question without another round of photographs.

---

## 11.36 step 108 (2026-12-08) - four guesses is enough: the navigator learns its own codes

### 11.36.1 What the 20:31 report killed

> 右键和上建依旧不行，现在按下遥感触发右键。不过按住遥感还是可以触发上下左右的

Clicking the stick centre sends `0x40`, so `0x40` is the **centre button**, not
RIGHT - and step 107's four-pair table was wrong for the third time.  Holding
the stick does reach all four directions, so the codes exist; they are just not
the ones any of the three tables proposed.

Step 100 said quadrants, step 102 said `0x36..0x3d` cardinals, step 107 said
`0x37/0x38, 0x39/0x3a, 0x3b/0x3c, 0x3f/0x40`.  All three were guesses dressed as
deductions, and each cost a build and a trip to the camera.

### 11.36.2 So the body learns them

Four config values are now the mapping:

```c
static CONFIG_INT( "keys.up",    mp_key_up,    0x38 );
static CONFIG_INT( "keys.down",  mp_key_down,  0x3a );
static CONFIG_INT( "keys.left",  mp_key_left,  0x3c );
static CONFIG_INT( "keys.right", mp_key_right, 0x40 );
```

**SET on the 诊断 page** starts a four-step walk: the row that normally shows the
key ring becomes `按 上`, then `按 下`, `按 左`, `按 右`.  Each press is captured
into the matching config value; anything arriving within 250 ms of a capture is
swallowed, so the release that follows a press cannot be mistaken for the next
direction.  `bringup_config_dirty` is set, so the parked task writes them to
`MAGIC.CFG` and they survive a power cycle.

`mp_key_is_release()` now derives its swallow list from the learned codes
(`press + 1`, the numbering SET proves) instead of a hard-coded set, so a
correctly learned pair cannot double-step.

`bmp.c` needed `#include "config.h"` for `CONFIG_INT`; it had never used the
macro before.

### 11.36.3 Zebra confirmed, peaking still bottom-heavy

The 20:31 frame shows the zebra working across the whole picture - the first
time on this port.  That is consistent with step 107's finding that
`zebra_words = 0` was the counter, not the draw.

Peaking still concentrates in the lower part of the frame.  `peak_ntotal =
46464` with `xEnd - xStart = 704` means `yEnd - yStart = 396`, i.e. `off = 34`
and the loop covers BMP rows 42..438 - the middle 82%, not the bottom fifth.  So
either the scene really is textured only there, or the pixels the user sees are
not peaking.  `ML/OVL.PGM` answers it directly.

### 11.36.4 Build and deployment

```
build/autoexec.bin  382208 bytes   md5 a693817c226171fa3a9e6c805e00ffcf
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step108.bin`.

### 11.36.5 What to do

1. `s108` -> 诊断 page -> **SET** -> press up, down, left, right when prompted.
   The mapping is then whatever the body says, and no further guessing is
   possible or needed.
2. On the same page, **TRASH** writes `ML/OVL.PGM` and `ML/LUMA.PGM`.  Those two
   files settle the peaking distribution and the histogram in one look.

---

## 11.37 steps 109-110 (2026-12-08) - a burst is not a press, and peaking was marking shadow noise

### 11.37.1 Learning captured three directions from one press

> 我按第二个的时候一下触发了三个案件

Step 108 captured a code 250 ms after the previous capture.  One movement of
this navigator emits a **burst** - direction, release, and apparently a repeat -
and the burst can span more than 250 ms, so the tail of one press filled the
next two slots.  The learned table then held three wrong values, which is worse
than a wrong guess because it looks deliberate.

Step 109 captures only after **500 ms of complete quiet**: every event refreshes
the timestamp, captured or not, so the first code of a burst is taken (it is the
real direction) and the rest of the burst keeps pushing the deadline forward.
MENU abandons the walk without saving, and `mp_draw()` validates once at startup
- a table with a zero or two equal entries is replaced by the defaults.

### 11.37.2 The red dots were peaking on shadow noise

The 20:31 frame, read properly: the pink diagonal hatching across the monitor is
the **zebra, working** - first confirmed sighting on this port.  The red dots are
inside the live image, in the dark desk area below the monitor.

They are peaking, and the fault is the percentile selector from step 103: it
asks "what is the strongest 0.2% of edge strength in this frame", and in a frame
that is mostly one smooth bright monitor the answer is "noise in the dark
corner".  Percentile alone is scale-free but not content-aware.

Two constraints fix it:

* **`if (*p8 < 20) continue;`** - deep shadow is noise, not focus.  `*p8` is the
  luma byte itself (`bm_lv_x_cache` stores `BM2LV_X(x)*2 + 1`, the offset of
  Y1), so the test costs nothing.
* **`thr >= emax / 3`**, where `emax` is the top non-empty bucket of the edge
  histogram.  An edge now has to be within a factor of three of the strongest
  edge in the frame, which ties the threshold to what the lens is resolving
  rather than to how much gain the shadows have.

### 11.37.3 Build and deployment

```
s109  md5 c97fe767fa3e6314b6c6743acdd5f8ac
s110  382464 bytes, md5 448d59f2902be9e922941c8b8ecdb41a
```

Both deployed; `H:/autoexec.bin` is s110.

### 11.37.4 Next session

Battery was flat, so nothing has been run.  In order:

1. `s110` -> 诊断 -> **SET** -> 上, 下, 左, 右 (one press each, wait for the prompt
   to change between them).  Then the navigator is whatever the body says.
2. Same page -> **TRASH** -> `ML/OVL.PGM` + `ML/LUMA.PGM`.
3. Peaking should now mark real edges only - the desk should be clean.

---

## 11.38 step 111 (2026-12-08) - the menu locked itself, and the same three guards were hiding false colour

### 11.38.1 Learning deadlocked the keyboard

> 现在左右键失效了没法切换到测试菜单

Step 109 waited for 500 ms of quiet before capturing.  On the 21:26 run that
never came - the navigator (or the GUI queue) emits a continuous stream of
events - so nothing was captured, `mp_learn_step` stayed at 1, and every key was
swallowed.  The menu was dead.  The three values that did get saved are the
proof of how bad the rule was:

```
keys.down  = 55  (0x37)   <- a release code
keys.right = 59  (0x3b)   <- a release code
keys.left  = 63  (0x3f)   <- a release code
```

Step 111:

* the **first** event after arming is captured immediately, no waiting;
* the next capture needs 700 ms of quiet, so a burst cannot fill the next slots;
* **5 s with no capture, or MENU, aborts** - and an abort restores the four
  values it started with, so a half-finished walk leaves nothing in MAGIC.CFG;
* the config is only marked dirty when all four are captured.

The card's `MAGIC.CFG` was also cleaned by hand: the three bad `keys.*` lines
removed (defaults apply again), `zebra.draw` back to 1, `disp.mode.x` removed.

### 11.38.2 `disp.mode.x` was wrong for the second time

```
disp.mode.x = 197
```

455 on the 18:11 card, 197 on the 21:26 one - and both times the histogram and
spotmeter were wrong in the same session.  It is a bitmask of which display
modes ML allows; changing it changes which LV buffer and crop Canon uses, and
every overlay samples through a transform measured for one mode.

`zebra_init()` sets it to the default, and `zebra_should_run()` normalises it
once more - the config file is parsed after the init pass, so the init override
alone can be undone by a saved value.  Writing 1 back also rewrites the config
through the normal dirty handshake.

### 11.38.3 False colour: the same three guards, third occurrence

`falsecolor.c` had the identical pair of tests that were rejecting every pixel
in the zebra before step 102:

```c
if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
if (BN != 0 && BN != MN) { little_cleanup(...);        continue; }
```

On DIGIC 6 the surface `bmp_vram_overlay()` returns is ML's indexed layer, not a
record of what Canon drew, so these rejected the entire frame - which is exactly
"伪彩开关没看出去呗".  Only the cropmark bit-7 test survives.

That is now three files with the same inherited assumption (zebra, peaking,
false colour).  Anything else ported from upstream that pokes the BMP buffer
directly needs the same check.

### 11.38.4 Zebra: thinner and selectable

`zebra.thin` (default 1) drops the hatching from two pixels in four to **one in
four** - a 1 px diagonal with 3 px gaps.  There is no alpha in an 8-bit palette
overlay, so density is the only lever for "less intrusive"; 25% coverage leaves
the picture readable while the marks stay unmistakable.

`zebra.color`: 0 red (upstream), 1 yellow, 2 blue, 3 neutral grey.

### 11.38.5 Build and deployment

```
build/autoexec.bin  383040 bytes   md5 b82033f5962af425a6243141f1c2e7c0
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step111.bin`.  The card's
`MAGIC.CFG` was rewritten to:

```
zebra.draw = 1
focus.peaking = 1
zebra.colorspace = 0
```

### 11.38.6 What to check

1. Left/right switch pages again (defaults restored).
2. Zebra is back on, as a thin diagonal.
3. 伪彩 should now actually colour the frame.
4. 诊断 -> SET -> learn the four directions.  If it aborts after 5 s, the stream
   is the problem and `KEYS.TXT` will show which code repeats.

---

## 11.39 step 112 (2026-12-08) - the keys learned, so measure the offset instead of arguing about it

### 11.39.1 KEYS.TXT with real counts

Step 109's hand-rolled formatter works:

```
total = 59, distinct = 13
0x37 = 19    0x3b = 9    0x3e = 10   0x3c = 7
0x3f = 3     0x38 = 2    0x04 = 2    0x0d = 1
```

`0x04` is SET and `0x0d` is TRASH, both at their expected counts, which
validates the table.  The learning run saved `keys.right = 0x3b` and
`keys.down = 0x3f`; up and left matched their defaults (`0x38`, `0x3c`) and so
were not written - the config system only stores values that differ from the
default, which is why only two of the four appear.

### 11.39.2 `disp.mode.x` came back a third time

```
disp.mode.x = 455
```

on a config written at 14:01 UTC, i.e. after step 111's normalisation.  The
normalisation lives in `zebra_should_run()`, which only runs while LiveView is
up; a session that ends before that leaves the old value in place, and the next
boot parses it again.  The card's file has been cleaned by hand and step 112
keeps the normalisation, but the real fix is to stop the variable being written
at all once the transform is verified per display mode.

### 11.39.3 The zebra is landing high, so measure the transform

> 斑马纹位置比实际位置高出五分之一到十分之一

Every attempt to derive `bm2lv` from the measured numbers produced two equally
plausible answers - 2.0x scale with a 60-row letterbox (what the code assumes),
or 2.25x with no letterbox (what a 1080-row frame shown on a 480-row panel
implies).  They differ by up to 12% at the bottom of the frame, which is exactly
the size of the reported error.

So stop deriving it.  `bringup_draw_calib()` draws, at exact BMP coordinates:

* a 2 px white border on `os.x0..os.x_max`, `os.y0..os.y_max`
* white lines at 1/4 and 3/4 height
* a red line across the middle and a red column down the middle

**INFO on the 诊断 page** toggles it.  Where the border lands on the LCD is the
answer: flush with the edges means BMP maps 1:1 and the error is in the luma
read; inset means the BMP rectangle covers only part of the panel.  The quarter
lines separate a shift from a scale error.

### 11.39.4 Build and deployment

```
build/autoexec.bin  383680 bytes   md5 8bebbff067a7fe780f81d168ca27a264
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step112.bin`.  Card config:

```
keys.down = 63
keys.right = 59
focus.peaking = 1
zebra.colorspace = 0
```

### 11.39.5 What to do

1. 诊断 page -> **INFO** -> photograph the grid.
2. Read off: does the white border touch the LCD edges?  Is the red centre line
   in the middle of the panel, or above/below it?

---

## 11.40 step 113 (2026-12-08) - three of the four faults were mine, and one line was never a setting

### 11.40.1 `zebra_thin` turned the zebra into dots

`zebra_words = 0x099E` (2462) in the 22:13 dump - the zebra was painting the
whole time.  But step 111's `zebra.thin = 1` had dropped the pattern from two
pixels in four to one, and at 25% coverage the hatching stops reading as stripes
and becomes a field of specks:

> 斑马纹又成点了

Stripes need two adjacent pixels to be seen as a line.  Default is back to 0;
`zebra.thin` stays as an option.

### 11.40.2 Peaking was simply off

`peak_ntotal = 0` in the same dump means the peaking loop never executed at all.
`focus_peaking`'s default is 0 (upstream's), and the card's `MAGIC.CFG` no
longer carried `focus.peaking = 1`, so the feature was disabled - and the specks
the tester took for peaking were the zebra.  Default is now 1.

### 11.40.3 `disp.mode.x` is a mirror, not a setting - three steps wasted

```
455  ->  197  ->  199
```

`update_disp_mode_bits_from_params()` writes `disp_mode_x` from Canon's own
display-mode property (`else disp_mode_x = bits;`).  It is an output, not an
input.  Step 111's "normalise it to 1" therefore did nothing except get
overwritten, and the two steps spent correlating it with the histogram were
chasing noise - the histogram fault was the stale frame pointer, fixed in step
104.

Both forcings are removed and the variable is left alone.

### 11.40.4 One boot now produces everything, without a key press

Every round so far cost a menu walk plus a card pull, and several were spent
establishing something two files would have shown in one look.  So:

* the **calibration grid is on at boot** (`INFO` on 诊断 turns it off) - boot,
  photograph the screen, done;
* four seconds after the display comes up, the parked task writes
  `ML/OVL.PGM` and `ML/LUMA.PGM` by itself;
* two seconds later it writes `ML/LUMA2.PGM`.

Two luma dumps are the point: byte-identical means the frame is frozen (the
pointer is wrong again), different means it is live and the fault is elsewhere.
No navigation, no key presses, one card pull.

### 11.40.5 On QEMU

Asked whether to stand up a 5DS emulator instead.  It is the wrong tool for this
class of fault, and worth recording why:

* `qemu-eos` models DIGIC 3/4/5 bodies.  A DIGIC 6 (5DS) board model - SoC,
  display controller, LV pipeline - does not exist and is not a weekend's work.
* Even a working 5DS model would not answer the open question.  "Where does
  Canon put the 1920x1080 LV frame inside the 720x480 panel" is decided by the
  display controller's scaler, which is precisely the part an emulator stubs.
  A QEMU run would boot the menu happily and say nothing about the transform.
* What QEMU *is* good for - boot logic, menu logic, crash reproduction - is not
  what is blocking.

The measurement is cheaper and certain: one photo of the grid.

### 11.40.6 Build and deployment

```
build/autoexec.bin  383904 bytes   md5 c0df6fc29f165c00e8777f64ad43a91a
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step113.bin`.  Card config:

```
keys.down = 63
keys.right = 59
```

(zebra, peaking and colours all at their defaults now, which is why they are
absent.)

### 11.40.7 One boot, then

1. Power on, enter LiveView, wait ~10 s, power off, pull the card.
2. Photograph the screen once - the grid is already drawn.
3. `ML/OVL.PGM`, `ML/LUMA.PGM`, `ML/LUMA2.PGM` will be on the card.

---

## 11.41 step 114 (2026-12-08) - the bottom fifth was never peaking, it was the buffer

### 11.41.1 The 22:27 card: two PGMs, and they disagree with the screen

The automatic dump worked on the first boot that used it.  `ML/LUMA.PGM` is
360x240, sampled exactly the way the zebra samples (`BM2LV_R(y*2)`,
`BM2LV_X(x*2)*2+1`), and it shows a normal, correctly exposed picture of a
monitor - **with a band of salt-and-pepper noise across the bottom fifth**
(rows 190..239 of 240).  `ML/OVL.PGM` agrees: the overlay has content on rows
20..180, **nothing at all on rows 190..229**, and the calibration border's
bottom line at row 230.

So for six builds the "屏幕下方五分之一处有很多点点" have not been peaking
marks on a scene.  They are peaking marks on *uninitialised memory*: the buffer
ML was reading has its picture end about 20% early, and everything below that is
garbage.  The same fact explains the other half of the report -
"斑马纹位置比实际位置高出五分之一到十分之一" - because a frame whose content
ends 20% early is a frame whose content sits at the wrong rows.

### 11.41.2 Two pointers, and no principle to choose between them

```
lv_frame_raw  = 0x7F81E800    DispVCtrl+0x78, read at scan time
lv_frame_disp = 0x7F035800    what the boot probe latched
vram_lv_ptr   = 0x7F035800    what the overlays were using
lcd_422_ptr   = 0x7F81E800    firmware helper
fastrefresh   = 0x7F81E800    firmware helper
```

Steps 104 and 105 each picked one of these on the strength of a single tester
sentence, and both times the other symptom came back.  There is no principle
that decides it, so step 114 measures it:

* `lvp_sample()` reads 16 points spread over the frame;
* `lvp_probe_live()` reads both candidates, sleeps 150 ms, reads both again;
* the score is how many of the 16 points moved.  A LiveView frame always
  moves, if only by sensor noise; a buffer nobody writes does not;
* the winner is used for the session; a tie leaves the pointer alone, because a
  static scene makes both read zero and a tie must not move anything.

`lvp_frame_ptr_auto()` is what `get_yuv422_vram()` now calls, and both scores
are in `OVL.TXT` as `lvp_live_a` / `lvp_live_b` - so the next card pull says
whether the test itself is trustworthy, not just what it decided.

### 11.41.3 `ML/LVA.PGM` and `ML/LVB.PGM`

A 360x240 decimation hides the one thing in question, which is what the edges
of the frame look like.  Both candidates are now dumped at **native width**
(736 x 240 rows, every other row) so the layout can be read by eye: which one
is a complete picture, where the picture ends, and whether the bottom band is
content or memory.

### 11.41.4 The zebra was covering two thirds of the frame

```
zebra_max = 255   zebra_hi = 177   zebra_words = 27993 / 36716 samples
hist_bin127 = 12182 / 86400       hist_peak = 127
```

255 is reached, and 14% of the frame sits in the last bin - so this body is
**full range after all**, and the "luma tops out at 200" conclusion of steps
101-105 was an artefact of the frozen buffer.  At 177 the zebra hatched 65% of
the picture, which is a filter, not a warning.  Default goes back to **90
(228)**: the top 10% of the range, i.e. the highlight.

### 11.41.5 The flicker, and Canon painting over ML

> 网格一闪一闪的，canon菜单部分元素偶尔能盖过咱们ML界面

Both are one race, and it is structural: `CONFIG_COMPOSITOR_DEDICATED_LAYER` is
**off** for 5DS, so ML does not own a layer - Canon paints into the same RGBA
surface we do, and whoever writes last wins.  Two things made it visible:

* `bringup_draw_calib()` drew **one frame in eight** (`tick++ & 7`), i.e. 12 Hz,
  while Canon repaints at 30 Hz - so the grid and Canon's paint alternated;
* the presentation loop slept 50 ms, capping the overlay at 20 Hz.

Step 114 draws the grid on every pass and sets the refresh flag with it, and
`msleep(50)` becomes `msleep(16)`.  The achieved rate is still whatever
`refresh_yuv_from_rgb()` allows - it converts 518400 pixels - so this narrows
the window rather than closing it.  The real fix is the dedicated compositor
layer, which needs the Ximr context set up for this body; that is its own
project and it is the next structural item after the overlays are correct.

### 11.41.6 Build and deployment

```
build/autoexec.bin  384992 bytes   md5 778ad5abf701fa3fec7fc0fb5fe575c1
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step114.bin`, all three copies
verified at the same md5.  `OVL.TXT` grows from 86 to 88 fields.

### 11.41.7 One boot, no key presses

1. Power on, enter LiveView, wait ~12 s (the liveness test runs at +4 s, the
   dumps at +4 s and +6 s), power off, pull the card.
2. Files: `ML/OVL.PGM`, `ML/LUMA.PGM`, `ML/LUMA2.PGM`, `ML/LVA.PGM`,
   `ML/LVB.PGM`, plus `OVL.TXT` with `lvp_live_a` / `lvp_live_b`.
3. The grid is on at boot, so a photograph of the screen is still useful but no
   longer required.

`LVA` vs `LVB` decides the layout question permanently; `lvp_live_a/b` decides
which pointer the firmware is now using and whether the test fired.

---

## 11.42 step 115 (2026-12-08) - both overlays were marking isolated noise, and the layer had a stale white bar

### 11.42.1 First, what is now settled

The 22:49 dump:

```
lv_frame_raw  = 0x7F42A000     lv_frame_disp = 0x7F42A000
vram_lv_ptr   = 0x7F42A000     lcd_422_ptr   = 0x7F42A000
fastrefresh   = 0x7F42A000
bm2lv         2048 / 2048, +240, +60      lv 1920x1080, pitch 3840
lvp_live_a = 2   lvp_live_b = 2
```

All five sources agree, the geometry is the centred 1440x960 window in a
1920x1080 frame - the arithmetic is right - and `LUMA.PGM` and `LUMA2.PGM` differ
by 40030 of 86400 bytes, so the frame is live.  The pointer and transform
question is closed; three builds of arguing about it were chasing the wrong
thing.

The histogram and the spotmeter also agree with each other, independently:
`hist_peak` is bin 85 of 128 (luma ~170) and the spotmeter reads 67% (~171).
`hist_bin127` is 1094 of 86400 (1.3%).

### 11.42.2 What the overlay actually contains

`ML/OVL.PGM` rendered with the palette expanded:

* 11969 px `COLOR_WHITE` - the calibration grid;
* 1298 px `COLOR_RED` - the red centre cross (600) **plus ~700 marks**;
* 1313 px `COLOR_BLACK` and 172 px `COLOR_YELLOW` - **a full-width, opaque band
  across the top 34 BMP rows**.

Those ~700 marks are distributed **uniformly over the entire frame** - not over
a clipped region, not along edges.  A uniform field of isolated points is what a
per-sample threshold does to a noisy picture, and it is exactly what the tester
sees and calls "又不对了".

### 11.42.3 Zebra: one sample per 4x2 block, and one sample is noise

`draw_zebras()` walks the frame in 4-pixel by 2-row steps and decides on a
**single** luma byte (`p0 = (*lvp) >> 8 & 0xFF`).  At `zebra_hi = 225` any grain
spike in the top 10% of the range paints a 4x2 block, so the marks scatter.

A blown highlight is never one pixel wide.  The fix costs nothing, because the
other Y sample is the other half of the 32-bit word already loaded:

```c
int p1 = (*lvp) >> 24 & 0xFF;
if (p0 > zlh && p1 > zlh) { paint }
```

Two adjacent samples over the threshold means a real region.  The trade-off is
honest and worth stating: if nothing in the frame is two pixels wide above the
threshold, nothing is clipped, and the zebra correctly draws nothing.  上限 on
the 功能 page is the knob.

### 11.42.4 Peaking: a global percentile cannot tell an edge from grain

`peak_thr` settled at 576 with 92 samples over it.  The selector asks "what is
the strongest 0.2% of gradient in this frame", which is a statement about the
frame's *statistics*, not about the picture - so on a smooth bright monitor the
answer is grain, and the marks land everywhere.

Two constraints, both structural rather than tuning:

* **support**: an edge continues into the next sample, a noise spike does not.
  The next sample across must carry at least half the threshold.  The test runs
  only on the ~0.2% of samples that already passed, so it is nearly free;
* **a floor tied to the noise**: the median gradient is the noise floor itself,
  so the threshold is never allowed below **3x the median**.  `emax/3` (step
  110) was not enough, because on this frame the strongest gradient *is* grain.

`focus.peaking.thr` default 2 -> 12 per mille, because the support filter
removes most of what the percentile selects and the target is now "this much
*edge*", not "this many samples".

### 11.42.5 The white bar was a menu that never finished leaving

`mp_close()` cleared only the panel rectangle (`mp_bx()`, `mp_by()`, `mp_w`,
`mp_h`).  The header and the two probe lines are drawn *above and outside* that
rectangle, and an 8-bit palette overlay has no alpha: index 1 is opaque white.
So every menu session left an opaque band over the top of the live picture, and
because `refresh_yuv_from_rgb()` skips only index 3, the band was composited
over the image.

One full-layer fill per close (345600 bytes, once) instead of one rectangle.

### 11.42.6 Build and deployment

```
build/autoexec.bin  385248 bytes   md5 1358b4d703f40af8d66f8bbec070fcb0
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step115.bin`, three copies at the
same md5, version string `s115` present twice in the binary.

### 11.42.7 What to check

1. No white bar across the top of the live picture.
2. No uniform field of dots.  If nothing is blown, **no zebra is the correct
   answer** - point at a window and one should appear as a hatch.
3. Peaking should be short dashes along real edges, not dots in smooth areas.
4. `OVL.TXT`: `peak_thr` should rise well above 576 once the median floor binds,
   and `peak_nover` should fall far below 92.

### 11.42.8 Still open

The flicker is narrowed, not fixed - 5DS has no dedicated compositor layer, so
Canon still paints into the same surface.  That is the next structural item.

---

## 11.43 step 116 (2026-12-08) - peaking was invisible because the filter ate the selector's answer

### 11.43.1 The 23:04 card

```
zebra_words = 24359   zebra_hi = 227   zebra_max = 253   zebra_cs = 0
peak_words  = 54      peak_nover = 171 peak_thr = 197    peak_ntotal = 46464
lvp_live_a  = 8       lvp_live_b = 8
bm2lv 1024/1024 +0,0   lv 736x480 pitch 1472
```

The photograph at 22:55 shows the zebra as a **proper diagonal hatch over a
region** - step 115's two-adjacent-samples rule works.  It also shows no peaking
outline at all, and `peak_words = 54` says why: 54 marks on a 720x480 frame is
invisible.

### 11.43.2 Why 54: the selector and the filter disagree

`guess_focus_peaking_threshold()` picks `thr` from a percentile of the gradient
histogram, targeting `focus_peaking_pthr` per mille **of samples over the
threshold**.  Step 115 then filters those samples by neighbourhood support and
paints maybe a fifth of them.  So the selector keeps aiming at a count that the
filter never delivers, and the painted number sits far below target.

Step 116 makes the selector the *starting guess* and closes the loop on what was
actually painted:

```c
want = n_total * focus_peaking_pthr / 1000;
if (peak_painted * 2 < want)      thr -= (thr >> 4) + 1;
else if (peak_painted > want * 2) thr += (thr >> 4) + 1;
if (thr < emed * 3 / 2) thr = emed * 3 / 2;   /* floor, not operating point */
```

`emed` is the median gradient.  Step 115 used `3 * emed` as the floor and it
became the operating point (197) on a low-contrast subject; 1.5x keeps the
threshold off the noise without pinning it.  Default density 12 -> 8 per mille,
i.e. ~370 marks on a 46464-sample pass: a line drawing of the in-focus edges.

### 11.43.3 Zebra: neighbour tolerance instead of strict equality

`p1 > zlh` (step 115) rejected genuine clip boundaries, where the pixel next to
a blown area is just under the threshold.  The tester's "有几个 app 识别出来了
但是还差很多" is that edge loss.  Now `p1 > zlh - 20`: still two pixels of
support, but a neighbour that is within 20 levels counts.  Default 90 -> 85
(216) as well.

### 11.43.4 `bm2lv` is correct in both geometries - checked, not assumed

`lvp_sync_bm2lv()` scales a **960x540** reference: `sx = 1024*w/960`,
`tx = 120*sx>>10`.  It early-returns when the frame is smaller than 960x540,
which is why the 736x480 boot reports `1024/1024 +0,0` - and that is the right
answer for a panel-resolution frame.  For the 1920x1080 boot it produces
`2048/2048 +240,+60`, the centred 1440x960 window - also right.  Both boots are
self-consistent, so the residual offset is not in this transform.

### 11.43.5 The official ML menu: the blocker is now identified

`ml_gui_main_task()` in gui.c replaced Canon's GUI task and dispatches events
straight into `GMT_FUNCTABLE`.  `handle_buttons()` - which is what reaches
`handle_ml_menu_erase()` (TRASH -> official menu) and `handle_ml_menu_keys()` -
is therefore never called, so the entire upstream menu, and with it every
`FEATURE_*` config item, is dead code in this build.  The tester's "多做功能"
is really "give me the menu that owns those features".

The bridge exists (step 76) and was disabled in step 91 because it brought back
**ERR 70 in LiveView**: `handle_buttons()` dispatches to *every* `FEATURE_*` key
handler, and at least one of them is unsafe on this body.

The narrow fix, not yet built, is to call only the two menu entry points:

```c
if (event->type == 0 && !magic_is_off())
{
    if (event->param == BGMT_TRASH && ml_menu_open_request() == 0) continue;
    if (gui_menu_shown() && handle_ml_menu_keys(event) == 0) continue;
}
```

`handle_ml_menu_keys` is already a non-static global; the open path only needs
`give_semaphore(gui_sem)` under `gui_state == GUISTATE_IDLE`.  That skips the
`FEATURE_*` family entirely, which is what made step 91 fail.  It is deliberately
**not** in this build: the tester is asleep and a body that ERR 70s on boot is a
worse outcome than a menu that opens tomorrow.

### 11.43.6 Build and deployment

```
build/autoexec.bin  385440 bytes   md5 ba7018292f6c8dd9651ef02f4a5baf8b
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step116.bin`, version `s116`.

### 11.43.7 What to check

1. 峰值对焦 should be a visible line drawing of edges, not 54 specks.
   `peak_words` in `OVL.TXT` should be in the hundreds.
2. 斑马纹 should cover more of the blown areas than it did at 22:55.
3. 上限 on the 功能 page is still the zebra knob; `focus.peaking.thr` is the
   peaking density (per mille).

---

## 11.44 step 117 (2026-12-08) - the zebra's single-sample test was not measuring the picture

### 11.44.1 The number that ends the threshold argument

```
LUMA.PGM (sampled with the zebra's own expression):
    5.34% of pixels > 212      2.95% > 240      max 255
OVL.TXT:
    zebra_words = 17           zebra_hi = 212  zebra_max = 250
```

Five per cent of the frame is above the threshold and the zebra marked
seventeen samples.  A factor of a hundred.  And `zebra_max` reported 250 for a
frame whose maximum is 255 - the zebra is not seeing the same values the dump
sees, even though both use the identical byte expression.

Seven builds have been spent moving the constant between 251, 229, 203, 177,
216 and 212, and the answer was never in the constant: a per-sample test on this
frame is not measuring the picture.

### 11.44.2 Decide on a block, not on a sample

A clipped highlight is a region; grain is not.  The loop already works in 4x2
blocks and already holds two luma samples in the word it loads - the other two
are one stride away, one extra load:

```c
int pavg = (p0 + p1 + p2 + p3 + 2) >> 2;   /* 2x2 luma average */
if (pavg > zlh) { paint }
```

The threshold now means "this block is blown", which is what a zebra is
supposed to say.  `ovl_zg_hi` counts the blocks over the threshold, so the next
card pull can tell "the read is wrong" (`zg_hi` also ~17) from "the paint path
is wrong" (`zg_hi` in the hundreds, `zebra_words` still 17).  That distinction
did not exist before and it is the reason this took seven builds.

### 11.44.3 Step 116's integrator never accumulated

`thr` is a function static, but every pass began with `thr = next_thr` from the
percentile selector and then applied one integrator step.  One step from a fixed
starting point, every pass, for ever: a correction that cannot accumulate is not
a loop.  That is why `peak_words` was still 95 on the 23:20 card with
`peak_nover = 691` and a target of 372.

Step 117 seeds `thr` once and lets the loop own it, with the selector only
capping upward drift at 3x.

### 11.44.4 Build and deployment

```
build/autoexec.bin  385632 bytes   md5 562b4cd8525542e99a1190920776a259
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step117.bin`.  `OVL.TXT` grows
from 88 to 89 fields (`zg_hi`).

---

## 11.45 step 118 (2026-12-08) - the offset is not in the arithmetic, it is in how much of the frame is picture

### 11.45.1 The formula is right under every model

The 23:18 photograph is square-on and the calibration grid reads off it:

```
grid drawn at BMP 120 / 240 / 360      (OVL.PGM: rows 60/120/180 decimated)
red centre column at BMP 360, borders at BMP 0 and 718
```

which is exactly quarter / half / three-quarter of a 720x480 area, i.e.
`os = 0,0,720,480`.  So the overlay's coordinate system is where it should be.

Now the arithmetic.  Three models of what the panel scans out:

| model | BMP y appears at panel | frame row r appears at panel | needed `bm2lv_y` |
|---|---|---|---|
| centre 720x480 of a 960x540 surface | y | (r-30)/2 | 2y + 60 |
| all of a 960x540 surface | (30+y)/540 | r/540 | 2y + 60 |
| all of a 1920x1080 frame | (30+y)/540 | r/1080 | 2y + 60 |

All three give the same answer, because the overlay's +120/+30 inset and the
frame's scale cancel.  The transform in the firmware is that answer, so the
residual offset cannot be in it - which is why eight builds of adjusting
`bm2lv` changed nothing.

### 11.45.2 The missing term: the frame is 15% empty

`LVA.PGM` - 736 x 240, every other row of a 480-row frame, dumped at native
width - is a clean picture down to **row 204** and salt-and-pepper from **row
205**, i.e. buffer row 408 of 480.  The band is *intermittent* (rows alternate
between 0% and 20% horizontal gradient), which is why the first detector, which
walked up until it found a clean row, stopped on the first row and measured
nothing.

A picture occupying the top 85% of its buffer and displayed across the full
panel means the row that belongs at BMP y sits at `y * 0.85`.  Reading row
`2y + 60` instead reads 7-15% further down the scene, so the marks land **above**
the object they are marking - the tester's "高出五分之一到十分之一", in the right
direction and at the right magnitude.

So `lvp_measure_content()` measures it: accumulate the garbage fraction from the
bottom (inside the band it stays near 50%, one row above the picture it
collapses) and take the point where it falls below 30%.  Guarded to a result
between 60% and 98% of the frame, and to at least 6 garbage rows, so a busy
scene cannot talk it into a wrong answer.  `lvp_sync_bm2lv()` then rebuilds the
vertical term as `sy = content * 1024 / 480`, `ty = 0`, keeping `sx`/`tx` from
the model because the content *does* fill the width (clean to column 718 of
736).

`OVL.TXT` grows to 90 fields with `lv_content_h`, so the next card pull says
whether the measurement fired and what it found.

### 11.45.3 Manual trim, because a measurement can be wrong

```
lv.autocal = 1     use the measured content height (default)
lv.scale   = 1000  per-mille vertical scale, applied on top
lv.dy      = 0     extra BMP rows of offset
```

`lv.scale` is what a wrong scan-out model looks like - zero error at the centre,
growing towards the edges.  `lv.dy` is what a plain shift looks like.  Either can
be turned in `MAGIC.CFG` without a rebuild, which is the point: the next time the
alignment is off, the answer is two numbers rather than another photograph.

### 11.45.4 Also in this build (from 117)

* zebra decides on a 2x2 luma average instead of one sample, and `zg_hi` counts
  the blocks over the threshold, so "read wrong" and "paint wrong" are
  distinguishable;
* the peaking integrator actually accumulates (`thr` is seeded once from the
  percentile instead of reset every pass).

### 11.45.5 Build and deployment

```
build/autoexec.bin  386208 bytes   md5 b3490ba238dd21744891f0f695e01918
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step118.bin`, version `s118`.

---

## 11.46 step 119 (2026-12-08) - a noisy frame, and the threshold that chased it

### 11.46.1 The 23:29 card

```
bm2lv 2048/2048 +240,+60      lv 1920x1080       lv_content_h = 0
zebra_hi = 175   zebra_max = 206   zebra_min = 49   zebra_words = 1350
zg_hi = 67268    zg_ran = 36730    hist_peak = 127  hist_bin127 = 874
peak_words = 431  peak_thr = 244   peak_nover = 1584
```

Four things, in order of importance:

1. **`zebra_max` 206 / `zebra_min` 49** from a frame whose real range is 2..255.
   That is a 2x2 average of a picture whose neighbouring pixels differ by
   50-100 levels: **sensor grain**, not detail.  The frame really is noisy.
2. **`zebra_hi` 175** - the threshold had followed the averaged maximum down
   (85% of 206), so averaging did nothing: the same fraction of grain stayed
   over the line.  Step 105's "scale the threshold to the measured maximum" was
   a feedback loop, and on a noisy frame it is a loop that keeps the zebra
   marking noise for ever.
3. **`zg_hi` 67268 > `zg_ran` 36730** - the counter was never reset, so it was
   cumulative.  That is why the "read wrong vs paint wrong" test could not be
   used: the number meant nothing.
4. **`lv_content_h` 0** - the step-118 content measurement failed, because its
   criterion was "rows with a high horizontal gradient" and on a grainy frame
   *every* row scores high, so the accumulated fraction never fell and the
   function correctly refused to guess.

### 11.46.2 Three fixes

* **threshold is absolute again**: `zlh = level * 255 / 100 - 1`, no scaling to
  `zebra_max`.  A zebra is a clipping warning, so it belongs to an absolute
  scale.  Default 85 -> 80 (203).
* **eight samples instead of four**: four rows by two pixels, three extra loads,
  2.8x less grain.  A block that still averages over the threshold after that is
  a region.
* **`zg_hi` reset per pass.**

### 11.46.3 The content measurement, done the way noise cannot fake

Unwritten memory and a live picture differ in a way grain cannot imitate:
memory nobody writes is **byte-identical between two samples**, and a LiveView
frame never is, not even on a static scene.  So: one signature per four rows,
`msleep(220)`, sample again, walk up from the bottom while the signatures match.
Three static rows in a row means the band has started; the first row above it
that changes is the content height.  If the bottom row already changes there is
no band and nothing is written - a wrong scale is worse than the default.

The pointer is captured once and reused, so a double-buffer flip between the two
samples cannot make everything look live.

### 11.46.4 The alignment, stated as arithmetic

The tester's "斑马纹在高亮区域上方" has a direction, and the direction names the
cause.  If the frame's content occupies the top `Hc` of a `H`-row buffer and the
panel shows that content across its full height, then the row belonging at BMP
`y` is `y * Hc / 480`, and reading `2y + 60` instead reads **further down the
scene** than it should - so the mark is drawn above the thing it marks.  With
`Hc = 918` of 1080 the error is 81 rows at mid-frame, 8.8% of the panel, and
about 15% at the edges: the tester's "五分之一到十分之一", at the right sign and
the right size.

`lvp_measure_content()` supplies `Hc`; `lvp_sync_bm2lv()` turns it into
`sy = Hc * 1024 / 480`, `ty = 0`, and leaves `sx`/`tx` alone because the content
does fill the width (LVA.PGM is clean to column 718 of 736).

If `lv_content_h` comes back 0 again, the transform is unchanged and the number
in OVL.TXT says so - that is the one reading that decides whether the theory is
right.

### 11.46.5 Build and deployment

```
build/autoexec.bin  386272 bytes   md5 dd8a10513aa64f39b21b2bff2a17cfe9
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step119.bin`, version `s119`.

---

## 11.47 step 120 (2026-12-09) - the overlays were painting on uninitialised memory

### 11.47.1 LUMA.PGM is not a picture

The 19:46 card's `ML/LUMA.PGM` - 360x240, sampled with the zebra's own
expression - is **salt-and-pepper from edge to edge** with a dark band across the
top.  No scene, no edges, nothing.  Every consumer of `get_yuv422_vram()` has
been reading DRAM that Canon never wrote.

That single fact explains the whole saga:

* the zebra marks scattered dots because the "highlights" are random bytes;
* the peaking marks scattered dots for the same reason;
* the histogram reports a peak bin and a clip count for noise;
* the spotmeter looked *plausible* - and that is the trap - because noise
  amplitude tracks sensor gain, so the percentage moved when the exposure did;
* and the same speckle appears on Canon's INFO screen (19:46:11), which has no
  live image at all, because the overlays ran regardless of what was on screen.

Ten builds of threshold work could not have fixed any of it.

### 11.47.2 The addresses were in the tree all along

`platform/5DS.114/consts.h`, from the ROM work in `5ds-files/`:

```
YUV422_LV_BUFFER_1   0x5F422800
YUV422_LV_BUFFER_2   0x5F817000
YUV422_LV_BUFFER_3   0x5FC0B800
```

**Three** buffers.  The display cycles through them, so `DispVCtrl+0x78` names
whichever one Canon was on when it was read - and `lvp_step()` latched one at
boot and (after step 104) published it as *the* frame.  Two of the three are
stale at any moment, and stale DRAM is exactly what LUMA.PGM shows.

### 11.47.3 Score the candidates, do not trust an address

`lvp_pick_buffer()` scores four candidates - `get_lcd_422_buf()`,
`get_fastrefresh_422_buf()`, the probe's pointer and the live DispVCtrl read -
by **garbage fraction**: a row of picture has almost no horizontal gradient, a
row of unwritten memory is 30-50%.  The candidate with the lowest fraction wins;
`lvp_frame_ok()` is false when even the best is above 70%.

`get_yuv422_vram()` now uses the winner, and the overlay entry point refuses to
draw at all when there is no picture - so a screen with no live image stays
clean instead of being covered in speckle.

### 11.47.4 Build and deployment

```
build/autoexec.bin  386848 bytes   md5 45a1e8d0...  (see card)
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step120.bin`, version `s120`.

---

## 11.48 step 121 (2026-12-09) - bit 30

### 11.48.1 The one number that ends it

```
vram_lv_ptr  = 0x3F42A000      <- what the overlays were reading
lv_frame_raw = 0x7F42A000      <- the frame pointer Canon publishes
```

`0x3F42A000` is `0x7F42A000` with **bit 30 cleared**.  That is exactly what
`CACHEABLE()` does, and `consts.h` already warned about it in the comment above
`YUV422_LV_BUFFER_DISPLAY_ADDR`:

> `get_yuv422_vram()` used to CACHEABLE() the DispVCtrl address, which on this
> body clears bit30 and lands on 0x3F42xxxx - a different, static region.

Different **and static**: not an alias of the same memory but another region, so
the overlays were reading memory that never contained a frame.  That is why
`LUMA.PGM` was salt-and-pepper, why the zebra and the peaking marked scattered
dots, why the histogram had a peak bin at all, and why the spotmeter still looked
plausible - noise amplitude tracks sensor gain, so it moved when the exposure did.

### 11.48.2 The fix

`get_yuv422_vram()` sets bit 30 on whatever pointer it is about to publish, and
`lvp_pick_buffer()` scores its candidates in the same 0x7F...... view.  The bit is
forced here rather than trusted upstream because `CACHEABLE()` is applied on
several paths and one of them runs after the assignment.

False colour gets the same `lvp_frame_ok()` gate as the zebra: it paints every
pixel it walks, so on a non-picture it is a full-screen mess ("伪彩直接花屏")
rather than a few stray marks.

### 11.48.3 What the 20:46 card also settled

* `zebra_words = 0`, `peak_words = 0`, `zebra_max = 0` - the gate worked and the
  overlays correctly refused to draw on a buffer with no picture;
* `falsecolor = 0` with `gate_false = 29` - false colour was the one path still
  painting, which is why the screen looked like a garble rather than empty;
* `LV ptr 0x7F035800 / pitch 0xF00 / lines 0x438` - the boot probe measured a
  1920x1080 frame, so the geometry model was right; only the read address was
  wrong.

### 11.48.4 Build and deployment

```
build/autoexec.bin  386912 bytes   md5 2c86caf5370e5a74e9da189a9896a1ee
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step121.bin`, version `s121`.

---

## 11.49 step 122 (2026-12-09) - steps 120 and 121 never ran, and that is the whole story

### 11.49.1 The line that is missing

`B2.TXT` from the 20:54 boot, complete and in order:

```
LV ptr   =0x7F035800     the probe's latch (DispVCtrl+0x78 at boot)
LV type  =0x00000001
LV dma   =0x7F42A000     DispVCtrl+0x74, the buffer being written
LV other =0x00000000     DispVCtrl+0x70
LV pitch =0x00000F00
LV lines =0x00000438
LV score = ...
```

There is **no `LV pick` line**, and no `LV noise` line. Those two are written by
`lvp_pick_buffer()`, which steps 120 and 121 both relied on. So:

* `lvp_pick_buffer()` never ran;
* `lvp_pick` stayed 0;
* `lvp_frame_ptr_best()` returned 0;
* `get_yuv422_vram()`'s override block fell through;
* `vram_lv.vram` kept the `CACHEABLE(...)` value assigned above it -
  `0x3F42A000`.

Steps 120 and 121 were therefore no-ops on hardware. Two builds, one card pull,
zero effect.

### 11.49.2 Why it never ran: `DISPLAY_IS_ON`

The auto-measure block was gated on `DISPLAY_IS_ON`, i.e. `*(int *)0x58f4`, a
constant copied from another body. `lvp_step()` writes a `P7 disp_on` line
unconditionally and that line is also absent from B2.TXT, which says the word at
0x58f4 is 0 on this camera. So the gate was false for ever.

This is the third time a copied constant has silently disabled working code
(`lv` in step 104, `disp_mode_x` in step 111, `DISPLAY_IS_ON` here). The lesson
is mechanical: **a new code path needs a log line that must appear, and that
line is checked before any conclusion is drawn from the feature.**

### 11.49.3 And `0x3F42A000` is the cached alias, not a different region

`mem_defs.h`:

```c
#define UNCACHEABLE(x) ((void*)(((uint32_t)(x)) | (((uint32_t)(x)) < 0x40000000 ? 0x40000000 : 0)))
#define CACHEABLE(x)   ((void*)(((uint32_t)(x)) & ~0x40000000))
```

So `CACHEABLE(0x7F42A000)` is exactly `0x3F42A000`: the **same RAM, cached
view**. Canon's display engine writes through the uncached view and does not
maintain ML's data cache, so the cached view holds whatever the cache last
happened to contain. `LUMA.PGM` was salt-and-pepper because it was reading stale
cache lines, not because the address was wrong.

That is good news: the frame pointer was right the whole time. `lv_frame_raw`,
`lv_frame_disp`, `lcd_422_ptr` and `fastrefresh_ptr` all read `0x7F42A000` on
that dump, and `lvp_frame_ptr_fresh()` gets it right by reading DispVCtrl at
scan time.

### 11.49.4 The two changes

`get_yuv422_vram()`:

```c
uint32_t p = lvp_frame_ptr_best();
if (!p) p = lvp_frame_ptr_fresh();
if (!p) p = lvp_frame_ptr();
if (p) vram_lv.vram = (void *) UNCACHEABLE(p);
```

Three sources in order, no dependence on a boot-time latch, and the published
address is always the uncached view.

The auto-measure block's gate becomes `lvp_frame_ptr_fresh()` instead of
`DISPLAY_IS_ON` - if DispVCtrl names a plausible buffer there is something to
measure, and that is true whether or not 0x58f4 is right.

### 11.49.5 Build and deployment

```
build/autoexec.bin  386976 bytes   md5 e08ec599f5d0cf3bb3fb878f0e6161af
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step122.bin`, three copies at the
same md5, version `s122`.

### 11.49.6 The check that decides it

`B2.TXT` **must** now contain

```
LV pick  =0x........
LV noise =0x........
```

If those two lines appear, the machinery is alive for the first time and the
numbers mean something. If they do not, the parked task is not reaching that
block at all and that is the next thing to fix - not the overlays.

---

## 11.50 step 123 (2026-12-09) - the read path is fixed, and the features were switched off in the config file

### 11.50.1 s122 worked

```
LV pick  = 0x7F035800      <- the pick ran for the first time
LV noise = 0x00000000
LV content = 0x00000194    <- 404 of 480 rows
```

and `ML/LVA.PGM` - 736x240 at native width - is a **real photograph of a desk**:
a small pig figure, a toy, keys, a mug, clean to row 204 of 240 (= frame row
408) with the salt-and-pepper band below.  No shear, no tearing, no repeated
rows.  The frame pointer and the cache attribute were the whole of steps
113-122, and both are now right: the spotmeter reads correctly and the zebra
lands on the picture instead of above it.

The tester's "斑马纹比实际位置略低" is the remaining 3-4%: the static test says
the picture ends at 404 rows, and if the panel were stretching 404 rows across
480 the transform would be exact - so the panel shows slightly more than 404,
and the true height is a little above it.

### 11.50.2 The features were off, in the saved config

`ML/SETTINGS/MAGIC.CFG`, saved at 21:13 by the config handshake:

```
keys.right = 59
keys.down = 63
focus.peaking = 0     <- peaking NEVER RAN
zebra.draw = 0        <- the zebra switch read 关
disp.mode.x = 197     <- a mirror of Canon's property, persisted
```

`focus.peaking = 0` is why `peak_ntotal = 0` on every dump since step 113 and
why "峰值对焦依旧不可用" survived four builds of algorithm work: the loop was
never entered.  The default is 1, but a saved value always wins, and the value
was saved while it was 0.

So three of the four complaints in the last report were configuration, not code:
the feature set exists (the 功能 page has fourteen rows), it was simply switched
off and the switch was persisted.

### 11.50.3 `disp.mode.x` is no longer a config item

`static CONFIG_INT("disp.mode.x", disp_mode_x, 1)` is written by
`update_disp_mode_bits_from_params()` from Canon's display-mode property.  As a
CONFIG_INT it was persisted on every `config_save()`, which is why the card kept
coming back with 455, then 197, then 199, and why three builds were spent
correlating that number with the histogram.  It is a plain `static int` now: it
still tracks Canon and it never reaches the card.

### 11.50.4 The alignment is now a live control

The two trims from step 118 were only reachable by editing MAGIC.CFG and
rebooting.  They are global and the 功能 page edits them:

| row | range | step | meaning |
|---|---|---|---|
| 对齐 (`lv.dy`) | -80..80 | 2 | BMP rows of offset |
| 缩放 (`lv.scale`) | 850..1150 | 5 | per-mille vertical scale |

`bringup_ctl_step_value()` calls `lvp_sync_bm2lv()` after either change, and the
sync derives `sy` from the measured content height rather than from its own
previous value, so repeated calls are idempotent and the effect is visible in
the next frame.  Getting the alignment wrong now costs two key presses instead
of a rebuild and a card swap.

`lvp_measure_content()` also adds 16 rows to its result (404 -> 420, a 3.9%
upward stretch) because the tester reports the marks slightly low and the static
test cannot see the transition rows.  缩放 covers whatever is left.

### 11.50.5 Zebra density is right, and that is worth recording

`LUMA.PGM` from the 21:11 card, sampled exactly the way the zebra samples:

```
> 203 : 0.13%      > 228 : 0.02%      > 250 : 0.01%      max 255
```

So on an ordinary desk scene about one pixel in eight hundred is above the
default 上限.  A sparse hatch on a mug and a few specular highlights is the
correct answer, not a failure - `上限` on the 功能 page is the knob, and 5 per
press.

### 11.50.6 Build and deployment

```
build/autoexec.bin  387040 bytes   md5 48b8d95e2fa4a12c922f9361db81c8fc
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step123.bin`, three copies at the
same md5, version `s123`.  Card config rewritten to just the two learned key
codes (`MAGIC.CFG.step122.bak` keeps the old one).

### 11.50.7 What to check

1. 对焦峰值 should be **on** now, for the first time in this port - a coloured
   outline on in-focus edges.  `peak_ntotal` in OVL.TXT must be non-zero; if it
   is still 0, the gate is elsewhere and that is the next thing to look at.
2. 斑马纹 lands slightly higher than at 21:00; 功能 -> 对齐 (-) or 缩放 (1000+)
   finishes it in one press each.
3. `MAGIC.CFG` after a save should no longer contain `disp.mode.x`.

---

## 11.51 step 124 (2026-12-09) - density, one colour, and a quarter of the reads

Both overlays work now.  The report is about feel: peaking has few marks in two
colours, the zebra hatch is too dense, and both lag.

### 11.51.1 The zebra was reading four uncached words per block

Step 119 moved the block test from 2 samples to 8 - four rows by two pixels -
because the source was garbage: the frame pointer had the wrong cache attribute
and every "highlight" was a random byte.  Step 122 fixed the source, so those
eight samples became **four uncached DRAM reads per 4x2 block**:

```
720/4 x 480/2 = 43200 blocks x 4 reads = 172800 uncached reads per frame
```

on a buffer that is deliberately mapped uncached (`UNCACHEABLE()` in
`get_yuv422_vram()`, which is what made the overlays correct in the first
place).  That is the lag.

Two samples is one read, a quarter of the cost, and it is the step-115 rule that
produced the hatch the tester liked: a blown highlight is at least two pixels
wide, so the two luma bytes of the same 32-bit word are a region test, not a
point test.

`k % ((focus_peaking ? 5 : 3) ...)` also meant the zebra only redrew **every
fifth frame** while peaking is on - about 6 Hz.  It is every third now, and
every second when peaking is off.

### 11.51.2 Density is a control, not a constant

`zebra.thin` default 0 -> 1: two pixels in four (50% coverage) -> one in four, a
1 px diagonal with 3 px gaps.  And it is on the 功能 page as **密度** (密 / 疏),
so the hatch can be changed while looking at it.

### 11.51.3 Peaking: one colour, and more of it

`focus.peaking.color` default 7.  Value 7 is upstream's *graded* mode - it picks
the colour from the edge strength (`d > 50 ? red : d > 40 ? orange : ...`), so
one frame legitimately contains red, orange, yellow, cyan and light blue marks.
The tester read that as "有蓝的有红的".  Default is 1, one colour.

`focus.peaking.thr` 8 -> 14 per mille: the support filter from step 115 removes
most of what the percentile selects, so the painted count sat near 95.  14 per
mille of 46464 samples is ~650 marks, and the closed loop from step 116 actually
holds that number now that the source is a real picture.

### 11.51.4 斑马色 only coloured every other row

```c
#define color_over    zebra_color_word_row(zcolor,  y)
#define color_over_2  zebra_color_word_row(COLOR_RED, y+1)
```

The second row of every block was hard-coded red, so selecting yellow gave a
red-yellow hatch.  Both rows follow `zcolor` now.

### 11.51.5 Still slow?  The peaking scan is the next thing

`calc_peak()` reads five bytes per sample and the loop walks 46464 samples every
second frame - 232k uncached reads.  That is now the largest single cost.  The
fix is a three-row staging buffer (copy rows y-1, y, y+1 into cached RAM with
`memcpy`, then run the same Laplacian against it), which turns 232k scattered
reads into ~580 KB of sequential ones.  It is not in this build: it changes the
hot loop and a mistake there breaks the only overlay that currently works.
Measure first - `peak_ntotal` and the frame rate on the 自省 page decide whether
it is worth the risk.

### 11.51.6 Build and deployment

```
build/autoexec.bin  387040 bytes   md5 f37b8c1b6d363f587685376538a5a642
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:/autoexec.bin` and `H:/autoexec.step124.bin`, version `s124`.

---

## 11.52 step 125 (2026-12-09) - half a second, and where it went

The 22:08 photograph is the first one showing both overlays working at once:
green peaking on the edges of a keyboard and a bag, a red hatch on the
highlights, the histogram in the corner, 17% on the spotmeter.  Three faults
remain visible in it, and one of them explains the lag.

### 11.52.1 The cost of being correct

Step 122 published `UNCACHEABLE(p)` - the uncached view - because the cached one
held stale lines.  That was right, and it is also the half second:

```
zebra   43200 blocks x 1 word
peaking 46464 samples x 5 taps (plus one for the shadow test)
        ~280000 uncached reads per pass
```

An uncached read on this body is a single strongly-ordered transaction with no
line fill, so it costs a bus round trip rather than a cache hit.  At ~1 us that
is 280 ms per pass, and the pass only runs every second or third frame, which is
the "延迟非常大，感觉有半秒".

### 11.52.2 Keep the cache, keep it coherent

The fix is not to stop caching; it is to invalidate once and read through the
cached alias:

```c
/* top of draw_zebra_and_focus() */
lvp_frame_inval();          /* dcache_inval_range over pitch*height */

/* and get_yuv422_vram() publishes CACHEABLE(p) */
```

One 32-byte line fill then serves eight luma samples instead of one, and the
peaking taps hit L1.  `dcache_inval_range` rather than clean+inval is correct
here: ML never writes this buffer, Canon does, so there is nothing dirty to
write back and discarding local lines is exactly what is wanted.

### 11.52.3 But do not assume the alias

Whether `0x3F......` is the cached mapping of the same DRAM as `0x7F......` is
the one assumption this whole speed-up rests on, and it is the same shape of
assumption that has cost this port twenty builds.  So `lvp_cached_alias_ok()`
measures it: 64 words read through both views after invalidating, and the
answer decides which pointer is published.

* 60 of 64 agree -> cached, fast;
* fewer -> the uncached pointer, correct and slow, and `B2.TXT` says so with
  `LV alias = 0x....` (the count in the high byte, the verdict in the low).

The same function is why this cannot silently regress into the stale-frame bug
of steps 113-122.

### 11.52.4 The grid was still on, and so was the debug HUD

`ovl_calib` had defaulted to 1 since step 113, so every boot drew a white border,
two quarter lines and a red cross over the picture - visible in the 22:08
photograph as the red lines through the frame.  Default 0; INFO on 诊断 still
turns it on.

`bringup_lv_hud()` drew three lines of counters in the top-left corner
("rdu liu zdu" in the photograph, with the CJK glyphs missing).  Behind
`hud.draw`, default 0.

### 11.52.5 Published

`platform/5DS.114/EXPERIMENTAL.md` states what works, what does not, and which
constants in the tree are known to be wrong, because the repository is now
public and a reader deserves that list more than a feature list.  Tagged
`v0.1-experimental` on branch `dev`.

### 11.52.6 Build

```
build/autoexec.bin  387488 bytes   md5 e0582f984943271972973a29c7ca1496
MAKE_EXIT=2                        (zip only)
```

---

## 11.53 step 126 (2026-12-10) - the alias check measured two empty buffers

s125 was a regression: "斑马纹和峰值又都变成到处都是的点点". The cause is inside
step 125 own self-check.

`lvp_cached_alias_ok()` compares 64 words through `0x7F......` and `0x3F......`
to decide whether they are the same memory with different attributes. It runs on
the first `get_yuv422_vram()` call, which is during boot - **before Canon has
written a frame**. At that moment both views read zeros, all 64 words agree, and
the function answers "alias confirmed" on two empty buffers. From then on every
overlay read the cached view, which holds whatever that region really contains,
and the noise came back.

A measurement taken before there is anything to measure is not a measurement.
The check needs to run after a frame exists, and be re-run whenever the pointer
moves; until then the only pointer verified on hardware is the uncached one.

So `get_yuv422_vram()` publishes `UNCACHEABLE(p)` again, and the per-pass
invalidate goes with it (706 KB of cache maintenance per pass bought nothing once
the reads are uncached). Slow and right beats fast and wrong.

### 11.53.1 Instead of guessing which stage is slow, time it

Three things can account for the half second, and two builds have now been spent
on the wrong one. Step 126 times all of them and writes the numbers to `B2.TXT`
every five seconds:

```
PF refresh   the 518400-pixel indexed->RGB conversion
PF zebra     the zebra scan
PF draw      the whole draw_zebra_and_focus() call
```

Each is milliseconds accumulated over the five-second window, so each is also a
percentage of 5000. `draw - zebra` is the peaking scan plus the paint.

* if `refresh + draw` is close to 5000 the loop is saturated by these two, and
  the next step is to make them cheaper (the peaking scan is 46464 samples x 5
  taps, the conversion is 518400 pixels);
* if both are small, the half second is somewhere nobody has instrumented yet -
  and that is worth knowing before another build goes at the wrong stage.

### 11.53.2 Build

```
build/autoexec.bin  387808 bytes   md5 6e02616342a576e48dde6de7b4b593d7
MAKE_EXIT=2                        (zip only)
```

Deployed to `H:\autoexec.bin` and `H:\autoexec.step126.bin`, version `s126`.
