/** \file
 * Drawing routines.
 *
 * These are Magic Lantern routines to draw into the BMP LVRAM.
 * They are not derived from DryOS routines.
 */
/*
 * Copyright (C) 2009 Trammell Hudson <hudson+ml@osresearch.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "dryos.h"
#include "bmp.h"
#include "font.h"
#include "compositor.h"
#include "config.h"     /* Step 108: CONFIG_INT for the learned navigator codes */
#include <stdarg.h>
#include "propvalues.h"
/* Step 96: the 功能 tab walks the real ML menu tree.  menu.h is data only -
 * struct menu / struct menu_entry descriptors - so including it here does not
 * pull any drawing code into this file. */
#include "menu.h"
#include "zebra.h"
/* Step 64: the menu's open guard is expressed in Canon's own terms -
 * gui_state == GUISTATE_IDLE - exactly like src/menu.c does it. */
#include "consts.h"
#include "gui-common.h"
#include "ml-hooks.h"

//~ int bmp_enabled = 1;

#ifdef CONFIG_VXWORKS

    // inline functions in bmp.h

#else // DryOS

    // BMP_VRAM_START and BMP_VRAM_START are not generic - they only work on BMP buffer addresses returned by Canon firmware
    uint8_t* BMP_VRAM_START(uint8_t* bmp_buf)
    {
        #ifdef CONFIG_500D
        if (RECORDING_H264 && sound_recording_enabled_canon())
        {
            /* trick to slow down writes to BMP buffer */
            /* apparently this causes ERR70 while recording H.264 with sound */
            bmp_buf = UNCACHEABLE(bmp_buf);
        }
        #endif

        // 5D3: LCD: 00dc3100 / HDMI: 00d3c008
        // 500D: LCD: 003638100 / HDMI: 003631008
        // 550D/60D/5D2: LCD: ***87100 / HDMI: ***80008

        // 5D2 SD: 7108 / 74c8

        if (((uintptr_t)bmp_buf & 0xFFF) == 0x100) // 720x480 crop - alter it to point to full 960x540 buffer
            return (uint8_t*)((uintptr_t)bmp_buf - BMP_HDMI_OFFSET);

        if (((uintptr_t)bmp_buf & 0xFFF) == 0x008) // HDMI 960x540 => return it as is
            return bmp_buf;

        if (((uintptr_t)bmp_buf & 0xFFF) == 0x108) // SD mode 1
            return (uint8_t*)((uintptr_t)bmp_buf - BMP_HDMI_OFFSET - 8);

        if (((uintptr_t)bmp_buf & 0xFFF) == 0x4c8) // SD mode 1
            return (uint8_t*)((uintptr_t)bmp_buf - BMP_HDMI_OFFSET - 0x3c8);
            
        if (((uintptr_t)bmp_buf & 0xFFF) == 0x4c0) // SD 700D
            return (uint8_t*)((uintptr_t)bmp_buf - BMP_HDMI_OFFSET - 0x3c0);
        
        if (((uintptr_t)bmp_buf & 0xFFF) == 0xc28) // 100D
            return (uint8_t*)((uintptr_t)bmp_buf - BMP_HDMI_OFFSET - 0xb28);

        // something else - new camera? return it unchanged (failsafe)
        #ifdef FEATURE_VRAM_RGBA
        // SJE we use a malloc'd buffer and the above hack doesn't work, so,
        // don't assert.
        #else
        ASSERT(0);
        #endif
        return bmp_buf;
    }

    uint8_t* bmp_vram_real()
    {
        return (uint8_t *)((uintptr_t)BMP_VRAM_START(bmp_vram_raw()) + BMP_HDMI_OFFSET);
    }

    /** Returns a pointer to idle BMP vram */
    uint8_t* bmp_vram_idle()
    {
    #if defined(CONFIG_1100D) || defined(CONFIG_100D) // This fixes "dirty" LCD output for 100D
        return (uint8_t *)((((uintptr_t)bmp_vram_real() + 0x80000) ^ 0x80000) - 0x80000);
    #else
        return (uint8_t *)((uintptr_t)bmp_vram_real() ^ 0x80000);
    #endif
    }
#endif

static int bmp_idle_flag = 0;

void bmp_draw_to_idle(int value) { bmp_idle_flag = value; }


#ifdef FEATURE_VRAM_RGBA
struct MARV *rgb_vram_info = NULL;
static uint8_t *bmp_vram_indexed = NULL;
// SJE what is an appropriate priority for this task?
TASK_CREATE( "redraw_task", refresh_yuv_from_rgb_task, 0, 0x1e, 0x1000 );
#endif
// SJE should this global live in bmp.c?
uint32_t ml_refresh_display_needed = 0;

/** Returns a pointer to currently selected BMP vram (real or mirror) */
uint8_t * bmp_vram(void)
{
    #if defined(CONFIG_VXWORKS)
    set_ml_palette_if_dirty();
    #elif defined(FEATURE_VRAM_RGBA)
    // SJE FIXME I'm not using BMP_VRAM_START because
    // we're using a generic malloc'd block so we can't.
    // It's supposed to adjust where we look inside the 960x540 region to determine
    // where we base our drawing from, for various bmp_* and other functions.
    //
    // It does this by direct inspection of a pointer value to make guesses
    // about how far into another buffer it is.  Which is nasty, and incompatible
    // with our malloc'd block in any case.
    //
    // With the marv structs having width and height fields, and a mode global
    // being known (display_output_mode, fda0 on 200D), there must be a nicer way
    // to dynamically determine the real offset without inspecting the pointer.
    //
    // For now, assume 720x480.
    uint8_t *bmp_buf = bmp_vram_indexed + BMP_HDMI_OFFSET;
    // bmp_vram_indexed is initialised by bmp_init()
    #else
    uint8_t *bmp_buf = bmp_idle_flag ? bmp_vram_idle() : bmp_vram_real();
    #endif

    // if (PLAY_MODE) return UNCACHEABLE(bmp_buf);
    return bmp_buf;
}

/* Step 97: the surface ML's pixel-poking overlays must draw into.
 *
 * Zebra, focus peaking, false colour and the saved-overlay player all write
 * raw pixels - one palette byte per pixel, four pixels per 32-bit word - and
 * all of them used bmp_vram_real() because on DIGIC 4/5 that *is* the buffer
 * the LCD shows.  On DIGIC 6/7 with FEATURE_VRAM_RGBA it is not: it is
 * rgb_vram_info->bitmap_data, a 32-bit RGBA layer that refresh_yuv_from_rgb()
 * overwrites from the indexed surface 20 times a second.  So every one of
 * those overlays drew correctly into a buffer nobody reads, in a pixel format
 * that would not have been right there either.
 *
 * This is the indexed surface, and the NULL check matters: bmp_vram() adds
 * BMP_HDMI_OFFSET unconditionally, so with a failed allocation it returns
 * 0x71B8 - a non-NULL pointer into low memory - instead of saying no. */
uint8_t * bmp_vram_overlay(void)
{
#ifdef FEATURE_VRAM_RGBA
    return bmp_vram_indexed ? (bmp_vram_indexed + BMP_HDMI_OFFSET) : NULL;
#else
    return bmp_vram_real();
#endif
}

// 0 = copy BMP to idle
// 1 = copy idle to BMP
void bmp_idle_copy(int direction, int fullsize)
{
    uint8_t* real = bmp_vram_real();
    uint8_t* idle = bmp_vram_idle();
    ASSERT(real)
    ASSERT(idle)

    if (fullsize)
    {
        if (direction)
            memcpy(BMP_VRAM_START(real), BMP_VRAM_START(idle), BMP_VRAM_SIZE);
        else
            memcpy(BMP_VRAM_START(idle), BMP_VRAM_START(real), BMP_VRAM_SIZE);
    }
    else
    {
#ifdef CONFIG_VXWORKS
        if (direction)
        {
            for (int i = 0; i < 240; i ++)
                memcpy(real+i*BMPPITCH, idle+i*BMPPITCH, 360);
        }
        else
        {
            for (int i = 0; i < 240; i ++)
                memcpy(idle+i*BMPPITCH, real+i*BMPPITCH, 360);
        }
#else
        unsigned char * dst_ptr = direction ? real : idle;
        unsigned char * src_ptr = direction ? idle : real;

        for (int i = 0; i < 480; i++, dst_ptr += BMPPITCH, src_ptr += BMPPITCH)
            memcpy(dst_ptr, src_ptr, 720);
#endif
    }
}

#ifdef FEATURE_VRAM_RGBA

/* The present routine below hands bitmap_data to Canon's engine, which reads
 * physical memory, so the surface has to be cleaned out of the D-cache. */
#include "cache-range.h"
/* The toast keeps a copy of the rectangle it covers (step 48). */
#include "mem.h"

/* Boot-time tracing helpers (see init.c); declared here because the guard in
 * refresh_yuv_from_rgb() below needs them before bmp_init's own copies. */
extern void boot_log(const char *msg);
extern void boot_log_hex(const char *label, unsigned int v);

/* Step 70: real overlay toggles for the bring-up menu (zebra.c). */
extern void bringup_set_gdraw(int v);
extern void bringup_toggle_zebra(void);
extern int bringup_get_gdraw(void);
extern uint32_t bringup_gdraw_inputs(void);
extern int bringup_get_zebra(void);

/* Step 92: the other three draw switches the menu offers.
 *
 * focus_peaking is static in zebra.c, so it gets accessors; hist_draw and
 * falsecolor_draw are already plain globals with externs in histogram.h and
 * falsecolor.h.  Declared here rather than including those headers, because
 * bmp.c is included early and both of them pull in drawing code this file
 * already has its own copy of. */
extern void bringup_set_peaking(int v);
extern void bringup_set_falsecolor(int v);
extern int bringup_get_peaking(void);
extern int hist_draw;           /* 0 off, 1 luma, 2 rgb  (histogram.c) */
extern int falsecolor_draw;     /* 0 off, 1 on             (falsecolor.c) */

/* Step 93: the four counters that say how far the overlay pipeline gets.
 *
 * The 2026-12-07 card carried OVL.TXT with shouldrun_hit = 0x740 and
 * draw_call = 0: zebra_should_run() said yes 1856 times and
 * draw_zebra_and_focus() was never entered once.  These four split the gap
 * between those two numbers into its possible causes, and the menu prints
 * them live, so the next hardware run does not need the card pulled. */
extern volatile uint32_t ovl_draw_call;      /* draw_zebra_and_focus() entries */
extern volatile uint32_t ovl_loop_iter;      /* TASK_LOOP passes */
extern volatile uint32_t ovl_reached_draw;   /* passes that reached the draw branch */
extern volatile uint32_t ovl_bvram_null;     /* ... where bmp_vram_real() was null */

/* Step 100: the numbers that say why a draw path painted nothing.  See the
 * comment on ovl_zebra_hi in zebra.c - the 2026-12-08 card left "gate open,
 * zero pixels" and these are what separate threshold from wrong buffer. */
extern volatile uint32_t ovl_zebra_hi;
extern volatile uint32_t ovl_zebra_lo;
extern volatile uint32_t ovl_zebra_lvmax;
extern volatile uint32_t ovl_zebra_lvmin;
extern volatile uint32_t ovl_zebra_cs;
extern volatile uint32_t ovl_peak_words;
extern volatile uint32_t ovl_peak_thr;
extern volatile uint32_t ovl_peak_nover;
extern volatile uint32_t ovl_peak_alloc;

/* Step 97: the 功能 page's control table (zebra.c), and the SD benchmark's
 * shared state (init.c).  The menu only ever reads the four sd_* values and
 * sets sd_bench_request - the card I/O itself happens in the parked task. */
extern int bringup_ctl_count(void);
extern const char * bringup_ctl_label(int i);
extern void bringup_ctl_value(int i, char * out, int outsz);
extern int bringup_ctl_step_value(int i, int dir);
extern int bringup_ctl_action(int i);
extern volatile uint32_t ovl_zebra_words;
extern volatile uint32_t ovl_zebra_buf;
extern volatile uint32_t ovl_zd_ok;
/* Step 102: which occupancy guard refused the pass. */
extern volatile uint32_t ovl_zg_total;
extern volatile uint32_t ovl_zg_g1;
extern volatile uint32_t ovl_zg_g2;
extern volatile uint32_t ovl_zg_g3;
extern volatile uint32_t ovl_zg_ran;
extern volatile uint32_t ovl_zg_bp0;
extern volatile uint32_t ovl_zg_mp0;
extern volatile uint32_t ovl_peak_gm;
extern volatile int sd_bench_request;
extern volatile int sd_bench_state;
extern volatile int sd_bench_wr_x10;
extern volatile int sd_bench_rd_x10;
extern volatile int sd_bench_wr_lo_x10;
extern volatile int sd_bench_rd_lo_x10;

/* Step 98: the 工具 page's table (init.c) and the two draw self-tests
 * (zebra.c).  Same contract as the 功能 table above - a count, a label, a value
 * string, "step this one" - so one renderer can draw both pages. */
extern int bringup_tool_count(void);
extern const char * bringup_tool_label(int i);
extern void bringup_tool_value(int i, char * out, int outsz);
extern int bringup_tool_step(int i, int dir);
extern int bringup_tool_action(int i);
extern int bringup_free_space_mb(void);
extern uint32_t bringup_selftest_frames(void);
extern volatile int shot_state;

// XimrExe is used to trigger refreshing the OSD after the RGBA buffer
// has been updated.  Should probably take a XimrContext *,
// but this struct is not yet determined for 200D
extern int XimrExe(void *);
extern struct semaphore *winsys_sem;

/* Step 47 (2026-12-06, 18:25) - "draw, then present".
 *
 * Step 46 painted the whole surface red, raised the pending flag and called
 * 0xFE45CF58 by hand, and the screen turned red on the first try.  So writing
 * pixels into bitmap_data is only half the job: the layer has to be handed to
 * the display engine explicitly.
 *
 * The routine, read out of the ROM at 0xFE45CF58, is
 *
 *     if (!g[7]) return;                    g = 0xDB54, +0x1C = pending
 *     if (!g[0x12]) { init once; g[0x12] = 1; }      +0x48 = init done
 *     fe29adb6(GFX_CTX, g[5]);               select the presented vram
 *     fe268b14(GFX_CTX);                     this body's XimrExe - it is what
 *                                            composites our MARV layer
 *     fe594a9e(g[5], 0);                     submit
 *     g[5] = (g[5] == g[3]) ? g[4] : g[3];   swap the double buffer
 *     g[7] = 0;
 *
 * So every caller owes the same three things: get the surface out of the
 * D-cache (the engine reads physical memory, not our cache lines), raise
 * g[7], and call the routine.  That is this function.  Presenting is now part
 * of refresh_yuv_from_rgb(), i.e. of every draw ML makes, instead of a
 * boot-time experiment - which is the whole rule the port was missing.
 */
void osd_present(void)
{
    extern struct MARV * _rgb_vram_info;
    volatile unsigned int *g = (volatile unsigned int *) 0xDB54;
    volatile struct MARV *m = _rgb_vram_info;

    /* Canon repoints this global when it switches GUI layer, so read it live
     * rather than trusting the copy in rgb_vram_info. */
    if (!m || m->signature != 0x5652414D) return;

    dcache_clean_inval_range((void *) m->bitmap_data, 960 * 540 * 4);

    unsigned int pend = g[7];
    unsigned int cur  = g[5];

    g[7] = 1;

    typedef void (*present_fn)(void);
    ((present_fn) 0xFE45CF59)();          /* 0xFE45CF58 plus the Thumb bit */

    /* This can run a few times a second, so the trace is short on purpose -
     * it is there to prove the routine consumed the request (g[7] back to 0)
     * and swapped the buffer (g[5] flips), not to narrate every frame. */
    static int logged;
    if (logged < 16)
    {
        logged++;
        boot_log_hex("P3 pend was", pend);
        boot_log_hex("P3 cur  was", cur);
        boot_log_hex("P3 pend aft", g[7]);
        boot_log_hex("P3 cur  aft", g[5]);
    }
}

/* Step 47: Canon recomposes its own layers whenever it likes, and that
 * composite does not contain our MARV - which is why the red from step 46 was
 * gone a few seconds later.  Re-presenting is cheap (no 518k-pixel convert,
 * just XimrExe + submit of a small layer), so the redraw task can hold the
 * layer on top by repeating it while this flag is set. */
int osd_present_keepalive = 0;

/* Step 56: a full screen of our own loses to Canon's own repaint far more
 * visibly than a small card did - Canon blinks the selected menu row about
 * twice a second, and every blink repaints the surface under us.  While the
 * menu is open the layer is re-presented ten times a second instead of twice,
 * which is enough to stay on top without touching the pixel conversion. */
int osd_present_keepalive_fast = 0;

/* Step 126: where the frame time goes.  Accumulated by each stage, logged and
 * reset by the low-priority task.  Two numbers are enough: the conversion
 * below, and the zebra scan.  Whatever is left of the loop period is the
 * peaking scan, which is the third candidate and the one with the most reads.
 * See refresh_yuv_from_rgb() and draw_zebra_and_focus(). */
uint32_t perf_refresh_ms;
uint32_t perf_zebra_ms;
uint32_t perf_draw_ms;
uint32_t perf_window_ms;
uint32_t perf_draw_n;          /* draws in the current window */
uint32_t perf_draw_n_last;     /* draws in the window that was just logged */
uint32_t perf_loop_ms;         /* Step 135: wall time of the hiprio loop */
uint32_t perf_loop_n;          /* ...and how many turns it made */

void refresh_yuv_from_rgb(void)
{
#ifdef CONFIG_VRAM_REFRESH_SKIP
    /* 5DS bring-up: every address on this path is still the 5D4's.
     *   rgb_vram_info   - Canon global, read to get ->bitmap_data
     *   XIMR_CONTEXT    - 0x4d1fc, taken from 0xfe444ff0 on a 5D4
     *   XimrExe         - 0xFE1FD630, a 5D4 address
     * The first refresh after ml_started writes BMP_VRAM_SIZE (518400)
     * pixels through that pointer, which is where the boot dies with Err 70
     * and no assert log.  Stop before touching any of it, and clear the
     * request so redraw_task does not spin on it. */
    static int said;
    if (!said)
    {
        said = 1;
        boot_log("0B refresh SKIPPED (5D4 addresses)");
    }
    ml_refresh_display_needed = 0;
    return;
#endif
    /* 5DS: Canon fills _rgb_vram_info during its own GUI bring-up, which on
     * this body happens later than ML's bmp_init.  The old build called
     * rgb_vram_preinit() once at t=0.2 s, got NULL, and spun in a four-second
     * poll.  The pointer is real and stable by t=25 s (step 33), so read it
     * here instead: by the time anything wants to draw, it exists, and no
     * boot-time wait is needed at all. */
    if (rgb_vram_info == NULL)
        rgb_vram_preinit();

    /* Step 44: follow Canon's choice of surface.
     *
     * rgb_vram_info was cached the first time it was non-NULL and never looked
     * at again.  0xDB5C is a *pointer variable in Canon RAM*, and Canon reuses
     * it for whatever GUI layer is current - opening a menu, changing display
     * mode or coming out of liveview all repoint it.  A cached copy therefore
     * turns into a write-only buffer nobody composites, which is exactly what
     * the step 43 log showed: the copy landed (0xFFF0F0F0 -> 0xFF292929), the
     * value was still there 10 s later, and the screen never changed.
     *
     * One pointer compare per refresh, and a log line when it moves. */
    {
        extern struct MARV * _rgb_vram_info;
        struct MARV *cur = _rgb_vram_info;

        if (cur != rgb_vram_info && cur != NULL && cur->signature == 0x5652414D)
        {
            rgb_vram_info = cur;
            boot_log_hex("PR marv new", (unsigned int) cur);
            boot_log_hex("PR   bmp   ", (unsigned int) cur->bitmap_data);
            boot_log_hex("PR   wh    ", (cur->width << 16) | cur->height);
        }
    }

    // get our indexed buffer, convert into our real rgb buffer
    uint8_t *b = bmp_vram_indexed;
    uint32_t *rgb_data = NULL;

    if (rgb_vram_info != NULL)
    {
        rgb_data = (uint32_t *)rgb_vram_info->bitmap_data;
    }
    else
    {
        DryosDebugMsg(0, 15, "rgb_vram_info was NULL, can't refresh OSD");
        return;
    }

#if !defined(CONFIG_INSTALLER)
    /* Step 134: the timer has to wrap BOTH branches.
     *
     * Step 128 optimised only the `zebra_should_run()` branch and put the
     * counter inside it.  The 19:xx card then reported `perf refresh 0` while
     * the overlay was plainly being converted - which means that boot took the
     * other branch, and the number that was supposed to say where the time goes
     * was reporting on code that had not run.  A counter inside a branch is a
     * counter you cannot trust. */
    uint32_t _rt0 = (uint32_t) get_ms_clock();

    if(zebra_should_run()){
        /* Step 126: time it.  Three candidates share the blame for the half
         * second - this 518400-pixel conversion, the zebra scan and the peaking
         * scan - and the last two rounds guessed which one it was.  These three
         * counters are written to B2.TXT every few seconds by the low-priority
         * task, so the next card pull says which one to attack instead of
         * another build being spent on the wrong one. */
        /* Step 128: this loop is the half second, and it was never the frame
         * read.
         *
         * Step 126 finally measured it: over a five-second window the card
         * reported `perf refresh 4857`, `perf zebra 1516`, `perf draw 6263`.
         * The conversion of the indexed overlay into the RGBA layer alone
         * occupies 97% of wall time, so the loop is running as fast as it can
         * and *everything* else - including the frame reads the last three
         * builds blamed - is queued behind it.
         *
         * The reason is that `indexed2rgb()` is a real function call, not a
         * macro, and it is called 518400 times per pass. At -Os the definition
         * sits a thousand lines below this loop, so it cannot be inlined here.
         *
         * The overlay is 84% index 0 - empty - and `indexed2rgbLUT[0]` is
         * 0x00000000. So a zero word needs four stores of zero and no call at
         * all. Four bytes at a time, same output, a quarter of the iterations.
         *
         * The stores stay unconditional: this branch is the "including full
         * alpha" one, and writing the transparent pixels is what keeps Canon's
         * OSD from bleeding through the overlay. Only the calls are skipped. */
        if (((uintptr_t) b & 3u) == 0)
        {
            size_t n = 0;
            size_t fast = BMP_VRAM_SIZE & ~(size_t) 3;
            for (; n < fast; n += 4)
            {
                if (*(const uint32_t *)(b + n) == 0)
                {
                    rgb_data[0] = 0;
                    rgb_data[1] = 0;
                    rgb_data[2] = 0;
                    rgb_data[3] = 0;
                    rgb_data += 4;
                    continue;
                }
                for (int k = 0; k < 4; k++)
                    *rgb_data++ = indexed2rgb(b[n + k]);
            }
            for (; n < BMP_VRAM_SIZE; n++)
                *rgb_data++ = indexed2rgb(b[n]);
        }
        else
        {
            for (size_t n = 0; n < BMP_VRAM_SIZE; n++)
                *rgb_data++ = indexed2rgb(b[n]);
        }

    }
    else{
#endif
#if defined(CONFIG_DIGIC_X) && !defined(CONFIG_COMPOSITOR_DEDICATED_LAYER)
        // kitor FIXME this is the loop altered to work with 2048x1080 layers.
        // Resolution needs confirmation on R6.
        //
        // I think this could be used as general solution?
        // Shall we use per-camera constants in bmp.c? Or maybe get this at runtime
        // from Ximr / XCM?
        /* Step 134: and this is the branch that actually runs on this body -
         * `perf refresh 0` on the 19:xx card says so.  Step 128's four-byte
         * zero skip was written into the *other* branch, so the fast path never
         * executed once.  Same trick here: the overlay is 84% index 0,
         * `indexed2rgbLUT[0]` is 0x00000000, and a zero word needs the
         * destination pointer advanced and nothing else. */
        uint32_t *rgb_row = rgb_data;
        for (uint y = 0; y < BMP_H_PLUS - BMP_H_MINUS; y++ )
        {
            rgb_data = rgb_row;
            uint32_t x = 0;
            uint32_t fast = (uint32_t) BMPPITCH & ~3u;

            if (((uintptr_t) b & 3u) == 0)
            {
                for (; x < fast; x += 4)
                {
                    if (*(const uint32_t *) b == 0)
                    {
                        rgb_data += 4;
                        b += 4;
                        continue;
                    }
                    for (int k = 0; k < 4; k++)
                    {
                        uint32_t rgb = indexed2rgb(*b++);
                        if ((rgb & 0xff000000) == 0x00000000)
                            rgb_data++;
                        else
                            *rgb_data++ = rgb;
                    }
                }
            }
            for (; x < (uint32_t) BMPPITCH; x++ )
            {
                uint32_t rgb = indexed2rgb(*b++);
                if ((rgb & 0xff000000) == 0x00000000)
                    rgb_data++;
                else
                    *rgb_data++ = rgb;
            }
            rgb_row = rgb_row + BMP_LAYER_WIDTH;
        }
#else
        //SJE FIXME benchmark this loop, it probably wants optimising
        for (size_t n = 0; n < BMP_VRAM_SIZE; n++)
        {
            // limited alpha support, if dest pixel would be full alpha,
            // don't copy into dest.  This is COLOR_TRANSPARENT_BLACK in
            // the LUT
            uint32_t rgb = indexed2rgb(*b);
            /* Step 58: && was a typo for &.  Logically-anding a non-zero pixel
             * with a constant yields 1, never 0, so this test was false for
             * every pixel and the else branch ran for all of them - the
             * conversion wrote all 518400 pixels including the transparent
             * ones.  On a 5D4 that only wastes time; here it stomped Canon's
             * whole screen with 0x00000000 on every refresh, which is the black
             * screen with a live backlight and the black bottom third that
             * survived Canon's own repaint. */
            if ((rgb & 0xff000000) == 0x00000000)
                rgb_data++;
            else
                *rgb_data++ = rgb;
            b++;
        }
#endif
#if !defined(CONFIG_INSTALLER)
    }

    perf_refresh_ms += (uint32_t) get_ms_clock() - _rt0;
#endif

    /* trigger Ximr to render to OSD from RGB buffer
     *
     * 5DS: not needed.  Step 34 painted two raw blocks straight into
     * bitmap_data with no Ximr call at all and they appeared on screen, and
     * 0x034C6100 - 0x032CBD00 = 960*540*4 confirms this surface is exactly
     * the RGBA layer the compositor reads.  XimrExe (0xFE1FD630) and
     * XIMR_CONTEXT (0x4d1fc) are 5D4 addresses that occur nowhere in this
     * 36 MB ROM, so calling them here can only fault.  The copy above is the
     * whole job on this body. */
#ifndef CONFIG_VRAM_REFRESH_NO_XIMR
#ifdef CONFIG_DIGIC_VI
    XimrExe((void *)XIMR_CONTEXT);
#else
    take_semaphore(winsys_sem, 0);
    XimrExe((void *)XIMR_CONTEXT);
    give_semaphore(winsys_sem);
#endif
#endif

    /* Step 47: everything above only writes RAM.  Hand the layer over, or the
     * pixels stay invisible until Canon happens to present for reasons of its
     * own - which is exactly what every test between steps 42 and 45 measured:
     * copy landed, Canon kept it, screen unchanged. */
#ifndef CONFIG_VRAM_REFRESH_NO_PRESENT
    osd_present();
#endif

    ml_refresh_display_needed = 0;
}

/* Step 35 (2026-12-06) - the end-to-end display test.
 *
 * Steps 33/34 settled the address and the compositor: _rgb_vram_info = 0xDB5C
 * holds a MARV whose bitmap_data is a live 960x540 RGBA surface, and raw
 * pixels written straight into it show up on screen with no Ximr call.
 *
 * What has never run on this body is ML's own path - the one every overlay
 * depends on:
 *
 *     indexed buffer (960x540, 1 byte/pixel, bmp_vram())
 *         -> refresh_yuv_from_rgb(): 518400 x indexed2rgb() with alpha
 *         -> bitmap_data
 *
 * This paints a bar into the indexed buffer through the same bmp_vram()
 * pointer that bmp_printf and every drawing routine use, calls the refresh by
 * hand so the result does not depend on redraw_task being scheduled, and then
 * reads the RGBA word back out of the surface.  Left half of the bar is
 * COLOR_RED, right half COLOR_WHITE, so the picture itself reports the channel
 * order.  Nothing here touches Ximr.
 *
 *   bar visible, camera alive -> the RGB path is complete; release redraw_task
 *                                and the menu tasks, drop CONFIG_VRAM_REFRESH_SKIP
 *   bar invisible, log sane   -> the copy ran but the compositor is not reading
 *                                this surface in photo mode
 *   Err 70 / black            -> the copy itself is unsafe on this body
 */
#ifdef CONFIG_BRINGUP_UI_TOAST
/* Step 48 (2026-12-06, 18:35) - "the card cannot be erased, and the log says
 * exactly why".
 *
 *     PA left px  = 0            <- the indexed buffer really is transparent
 *     PA rgba ctr = 0xFF292929   <- but the surface still holds the card colour
 *
 * refresh_yuv_from_rgb() *skips* fully transparent pixels instead of writing
 * them - it is the "leave Canon's pixels alone" branch of the copy loop.  On a
 * 5D4 that is correct, because Canon has already painted its own UI into that
 * surface and skipping is exactly what transparency means there.  This body
 * has only one 960x540 MARV (the step 44 scan looked for more and found none),
 * so the same rule is fatal: an erase writes nothing at all, the card's pixels
 * stay in memory, and the present loop keeps handing them to the display.
 * That is why the card came up and then never left.
 *
 * So ML needs the other half of layer ownership: copy the rectangle it is
 * about to cover, and erase by writing that copy back.  w*h*4 bytes of heap
 * (121 KB for this card), no dependency on how the compositor treats alpha,
 * and it is the same primitive a menu needs for open and close anyway.
 */
#define TOAST_X 180
#define TOAST_Y 198
#define TOAST_W 360
#define TOAST_H 84
/* ML coordinates are the visible 720x480 crop of the 960x540 surface - the
 * same +120 / +30 that bmp.h applies (BMP_W_MINUS / BMP_H_MINUS). */
#define TOAST_SX (TOAST_X + 120)
#define TOAST_SY (TOAST_Y + 30)

static uint32_t *toast_backup;

static uint32_t *toast_surface(void)
{
    return rgb_vram_info ? (uint32_t *) rgb_vram_info->bitmap_data : NULL;
}

static int toast_backup_save(void)
{
    uint32_t *surf = toast_surface();
    if (!surf) return 0;
    if (!toast_backup) toast_backup = malloc(TOAST_W * TOAST_H * 4);
    if (!toast_backup) return 0;

    for (int r = 0; r < TOAST_H; r++)
    {
        uint32_t *src = surf + (TOAST_SY + r) * 960 + TOAST_SX;
        /* Canon draws this surface from its own core, so the copy has to come
         * from memory instead of from a line this core still holds. */
        dcache_inval_range(src, TOAST_W * 4);
        memcpy(toast_backup + r * TOAST_W, src, TOAST_W * 4);
    }
    return 1;
}

static int toast_backup_restore(void)
{
    uint32_t *surf = toast_surface();
    if (!surf || !toast_backup) return 0;

    for (int r = 0; r < TOAST_H; r++)
        memcpy(surf + (TOAST_SY + r) * 960 + TOAST_SX,
               toast_backup + r * TOAST_W, TOAST_W * 4);

    return 1;   /* the caller presents, and that cleans the cache */
}
#endif

void bringup_refresh_test(void)
{
    /* Resolving the MARV is common to every test below; the logs and the bar
     * are what the switch controls. */
    uint8_t *marv = rgb_vram_preinit();
#ifdef CONFIG_BRINGUP_VRAM_REFRESH_TEST
    boot_log_hex("P7 preinit ", (unsigned int) marv);
    boot_log_hex("P7 disp_on ", (unsigned int) DISPLAY_IS_ON);
#endif
    (void) marv;

    if (rgb_vram_info == NULL)
    {
        boot_log("P7 no MARV - refresh test aborted");
        return;
    }

    /* Step 38: the bar was step 35's evidence and it is kept behind its own
     * switch, separate from the function itself.  Keeping them in one define
     * made "turn the bar off" also mean "do not run this function at all" -
     * which is exactly why step 38 showed neither the bar nor the UI. */
#ifdef CONFIG_BRINGUP_BAR_TEST
    /* bmp_vram() is indexed + BMP_HDMI_OFFSET, i.e. ML's (0,0) is the
     * top-left pixel of the visible 720x480 area, exactly like bmp_printf. */
    uint8_t *b = bmp_vram();
    for (int y = 0; y < 60; y++)
    {
        for (int x = 0; x < 400; x++)
        {
            b[x + y * BMPPITCH] = (x < 200) ? COLOR_RED : COLOR_WHITE;
        }
    }
    boot_log_hex("P7 idx px  ", b[30 * BMPPITCH + 100]);

    ml_refresh_display_needed = 1;
    refresh_yuv_from_rgb();

    /* ML (100,30) -> absolute (220,60) in the 960x540 surface */
    uint32_t *rgba = (uint32_t *) rgb_vram_info->bitmap_data;
    boot_log_hex("P7 rgba red", rgba[60 * BMPPITCH + 220]);
    boot_log_hex("P7 rgba wht", rgba[60 * BMPPITCH + 400]);
    boot_log("P7 refresh done - bar should be on screen");
#endif

#ifdef CONFIG_BRINGUP_UI_TOAST
    /* Step 42: a toast, not a panel.
     *
     * Steps 40/41 drew an always-on panel, and the screenshots showed why that
     * is the wrong shape for this body: in shooting mode Canon already uses
     * every corner, so any permanent ML block sits on top of something (mode
     * dial "P", AF mode, ISO, quality) and the result reads as a rendering bug
     * rather than as an overlay.  ML itself does not do this either - its menu
     * only exists while you are in it, and its messages are short-lived.
     *
     * So the port gets the primitive ML actually needs:
     *
     *   show a compact card in the middle of the frame  -> t = 20 s
     *   wipe it back to transparent                     -> t = 25 s
     *
     * The card proves text and layout; the wipe proves that ML can also *give
     * the pixels back*, which nothing has tested yet and which every overlay
     * depends on.  COLOR_TRANSPARENT_BLACK (index 3) maps to alpha 0, and the
     * copy in refresh_yuv_from_rgb() leaves the destination alone for those
     * pixels, so Canon's own drawing shows through again. */
    {
        struct font *flg = &font_dynamic[FONT_ID(FONT_LARGE)];
        struct font *fmd = &font_dynamic[FONT_ID(FONT_MED)];
        struct font *fsm = &font_dynamic[FONT_ID(FONT_SMALL)];
        boot_log_hex("P9 med font", (unsigned int) fmd->bitmap);

        if (!flg->bitmap || !fmd->bitmap || !fsm->bitmap)
        {
            boot_log("P9 no font bitmap - ML/FONTS still empty");
        }
        else
        {
            /* Step 43: the surface-level probe.  The indexed buffer said the
             * card was there (24127 px) and the wipe left 0 px behind, yet the
             * screen stayed bare - so the question is not "did ML draw", it is
             * "did the copy reach the RGBA surface, and does anything composite
             * it while Canon is idle".  Log the surface word at the card centre
             * before and after the copy: if the value changes, the write landed
             * and only the composite timing is left to explain. */
            int w = rgb_vram_info->width ? rgb_vram_info->width : 960;
            uint32_t *rgba = (uint32_t *) rgb_vram_info->bitmap_data;
            uint32_t before = rgba[270 * w + 480];

            /* Step 48: keep what is under the card, so "erase" has something
             * real to put back. */
            boot_log_hex("P9 saved   ", toast_backup_save());

            bmp_fill(COLOR_GRAY(10), TOAST_X, TOAST_Y, TOAST_W, TOAST_H);
            bmp_draw_rect_chamfer(COLOR_GRAY(45), TOAST_X, TOAST_Y, TOAST_W, TOAST_H, 12, 0);
            bmp_draw_rect(COLOR_YELLOW, 188, 210, 2, 40);

            bmp_printf(FONT(FONT_LARGE, COLOR_WHITE,   COLOR_BG), 202, 208, "ML 5DS");
            bmp_printf(FONT(FONT_MED,   COLOR_GRAY(70), COLOR_BG), 470, 220, "1.1.4");
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(65), COLOR_BG), 202, 250, "bring-up build");

            ml_refresh_display_needed = 1;
            refresh_yuv_from_rgb();

            uint8_t *ib = bmp_vram();
            int painted = 0;
            for (int y = 198; y < 282; y++)
                for (int x = 180; x < 540; x++)
                    if (ib[x + y * BMPPITCH] != COLOR_TRANSPARENT_BLACK) painted++;

            boot_log_hex("P9 toast px ", painted);
            boot_log_hex("P9 rgba old ", before);
            boot_log_hex("P9 rgba new ", rgba[270 * w + 480]);
            boot_log("P9 toast drawn - should be visible in the middle");
        }
    }
#endif
}

#ifdef CONFIG_BRINGUP_SURFACE_SCAN
/* Step 44 - "which surface is the screen actually showing?"
 *
 * Step 43's card log is unambiguous and it kills the previous theory:
 *
 *     P9 toast px = 0x62F8   <- 25336 px in the indexed buffer
 *     P9 rgba old = 0xFFF0F0F0
 *     P9 rgba new = 0xFF292929   <- the copy DID reach the RGBA surface
 *     PA left px  = 0            <- the wipe worked too
 *     PA rgba ctr = 0xFF292929   <- and stayed there for ten seconds
 *
 * so ML writes, Canon does not fight back, and the screen still shows Canon.
 * That can only mean the MARV at 0xDB5C is not the one being scanned out at
 * that moment.  vram.h says the same thing about DIGIC 6 in one line:
 *
 *     vram1 / vram2 / back_vram   "we need to write to the other one"
 *
 * and the pixel itself proves the mismatch: the surface centre held
 * 0xFFF0F0F0 (bright) while the screen at that spot is a dark shooting-info
 * background.
 *
 * So: find every MARV in main RAM, paint each one a different solid colour,
 * and let the screen answer.  Whatever colour shows up names the surface.
 *
 *   whole screen turns red      -> rgb_vram_info (the one we already write)
 *   green / blue / yellow / ... -> that scan hit, i.e. we were one buffer off
 *   stays as it is              -> nothing scans these out and the composite
 *                                  really does have to be triggered
 *
 * Reads and writes only within 960x540 MARV surfaces, which are display
 * buffers: painting them is what ML does anyway, and Canon repaints over it.
 */
static int marv_plausible(volatile struct MARV *m)
{
    unsigned int a = (unsigned int) m;
    if (a < 0x02000000u || a > 0x08000000u) return 0;
    if (m->signature != 0x5652414Du) return 0;
    if ((unsigned int) m->bitmap_data < 0x02000000u) return 0;
    if ((unsigned int) m->bitmap_data > 0x08000000u) return 0;
    if (m->width != 960 || m->height != 540) return 0;
    return 1;
}

void bringup_surface_scan(void)
{
    static int scanned;
    static volatile struct MARV *found[8];
    static int n;

    if (!scanned)
    {
        scanned = 1;

        /* the two globals Canon keeps next to each other - read both, so the
         * 0xDB54+8 / 0xDB54+0xC split can be seen directly */
        volatile unsigned int *g = (volatile unsigned int *) 0xDB5C;
        boot_log_hex("PS db5cptr", g[0]);
        boot_log_hex("PS db60ptr", g[1]);

        /* every MARV in the main heap; the range covers the known bitmap
         * (0x032CBD00) and MARV (0x034C6100) with room on both sides */
        for (unsigned int a = 0x02800000u; a < 0x03800000u && n < 8; a += 4)
        {
            volatile unsigned int v = *(volatile unsigned int *) a;
            if (v == 0x5652414Du)
            {
                volatile struct MARV *m = (volatile struct MARV *) a;
                if (marv_plausible(m))
                {
                    found[n] = m;
                    n++;
                    boot_log_hex("PS marv   ", a);
                    boot_log_hex("PS   bmp  ", (unsigned int) m->bitmap_data);
                    boot_log_hex("PS   flags", m->flags);
                }
            }
        }
        boot_log_hex("PS count  ", n);
    }

    if (n == 0)
    {
        boot_log("PS nothing found - no 960x540 MARV in that range");
        return;
    }

    /* one colour per surface; 0 is the one refresh_yuv_from_rgb() uses */
    static const uint32_t colours[8] = {
        0xffff0000, /* red     */
        0xff00ff00, /* green   */
        0xff0000ff, /* blue    */
        0xffffff00, /* yellow  */
        0xff00ffff, /* cyan    */
        0xffff00ff, /* magenta */
        0xff808080, /* grey    */
        0xffffffff  /* white   */
    };

    for (int i = 0; i < n; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *) found[i]->bitmap_data;
        uint32_t c = colours[i];
        for (int k = 0; k < 960 * 540; k++) p[k] = c;
        boot_log_hex("PS paint  ", (unsigned int) p);
        boot_log_hex("PS   col  ", c);
    }
    boot_log("PS painted - say which colour the screen shows");
}
#endif

#ifdef CONFIG_BRINGUP_MARV_PROBE
#include "cache-range.h"
/* Step 45 - stop hunting for a second surface, read this one properly.
 *
 * Step 44 found exactly one 960x540 MARV in main RAM (0x034C6100, bitmap
 * 0x032CBD00, i.e. the one refresh_yuv_from_rgb() already writes), painted the
 * whole thing 0xFFFF0000 and the screen did not change.  Together with the
 * step 43 log - copy landed, Canon did not fight back, screen unchanged - the
 * short version is: this surface is not being read out while Canon idles.
 *
 * Two things were never inspected on that struct, and either can produce
 * exactly this behaviour:
 *
 *   opacity_data  struct MARV's third field.  On DIGIC 6 a layer can carry a
 *                 separate opacity plane; if it is zeroed, every pixel is
 *                 transparent and bitmap_data is irrelevant.  It has never
 *                 been printed on this body.
 *   pmem          the permanent-memory descriptor the display engine reads -
 *                 possibly the place where the layer is enabled and where the
 *                 surface that IS scanned out is named.
 *
 * The probe prints both (plus the words around 0xDB54, since 0xDB5C was
 * inferred from base+8 rather than read from code), records what Canon left in
 * the surface, paints it red, fills the opacity plane with 0xFF if there is
 * one, flushes the cache and reads the pixel back out of physical memory.
 *
 *  screen turns red   -> the layer works, opacity was the missing piece
 *  screen unchanged   -> not one of these fields; the layer is simply not
 *                        composited unless Canon itself asks for a redraw
 */
void bringup_marv_probe(void)
{
    extern struct MARV * _rgb_vram_info;
    static int dumped;

    if (!dumped)
    {
        dumped = 1;

        /* 0xDB5C is base+8 of a long-lived Canon global: the literal 0xDB5C
         * appears zero times in the ROM, 0xDB54 eight times, so Canon walks
         * these fields through one base register.  Print the neighbourhood so
         * "which of these is really rgb_vram_info" is answered by data. */
        volatile unsigned int *g = (volatile unsigned int *) 0xDB54;
        boot_log_hex("P1 g+0 ", g[0]);
        boot_log_hex("P1 g+4 ", g[1]);
        boot_log_hex("P1 g+8 ", g[2]);   /* 0xDB5C - rgb_vram_info? */
        boot_log_hex("P1 g+C ", g[3]);   /* 0xDB60 - bmp_vram_info? */
        boot_log_hex("P1 g+10", g[4]);
        boot_log_hex("P1 g+14", g[5]);
        boot_log_hex("P1 g+18", g[6]);
        boot_log_hex("P1 g+1C", g[7]);
    }

    volatile struct MARV *m = _rgb_vram_info;
    if (!m || m->signature != 0x5652414D)
    {
        boot_log("P1 no MARV behind db5c");
        return;
    }

    boot_log_hex("P1 marv  ", (unsigned int) m);
    boot_log_hex("P1  bmp  ", (unsigned int) m->bitmap_data);
    boot_log_hex("P1  opac ", (unsigned int) m->opacity_data);
    boot_log_hex("P1  flags", m->flags);
    boot_log_hex("P1  wh   ", (m->width << 16) | m->height);
    boot_log_hex("P1  pmem ", (unsigned int) m->pmem);

    unsigned int npx = 960 * 540;
    volatile uint32_t *p = (volatile uint32_t *) m->bitmap_data;

    /* what Canon's own drawing left in the surface */
    boot_log_hex("P1 px0,0 ", p[0]);
    boot_log_hex("P1 px ctr", p[270 * 960 + 480]);
    boot_log_hex("P1 px end", p[npx - 1]);

    /* the display-engine descriptor, if it lives in RAM */
    {
        unsigned int pm = (unsigned int) m->pmem;
        if (pm >= 0x02000000u && pm <= 0x08000000u)
        {
            volatile unsigned int *q = (volatile unsigned int *) pm;
            boot_log_hex("P1 pm+0  ", q[0]);
            boot_log_hex("P1 pm+4  ", q[1]);
            boot_log_hex("P1 pm+8  ", q[2]);
            boot_log_hex("P1 pm+C  ", q[3]);
            boot_log_hex("P1 pm+10 ", q[4]);
            boot_log_hex("P1 pm+14 ", q[5]);
            boot_log_hex("P1 pm+18 ", q[6]);
            boot_log_hex("P1 pm+1C ", q[7]);
        }
        else
        {
            boot_log_hex("P1 pm bad", pm);
        }
    }

    /* Paint the bitmap red ... */
    for (unsigned int k = 0; k < npx; k++) p[k] = 0xffff0000u;

    /* ... make the layer opaque if it has its own opacity plane ... */
    unsigned int op = (unsigned int) m->opacity_data;
    if (op >= 0x02000000u && op <= 0x08000000u)
    {
        volatile unsigned char *o = (volatile unsigned char *) op;
        boot_log_hex("P1 opac0 ", o[0]);
        for (unsigned int k = 0; k < npx; k++) o[k] = 0xFF;
        dcache_clean_inval_range((void *) op, npx);
        boot_log("P1 opacity plane forced to FF");
    }

    /* ... push it out of the cache and read it back from memory, so the log
     * proves the physical surface holds red and not just our cache lines. */
    dcache_clean_inval_range((void *) m->bitmap_data, npx * 4);
    boot_log_hex("P1 mem rd", p[270 * 960 + 480]);
    boot_log("P1 painted red - screen should be red");
}
#endif

#ifdef CONFIG_BRINGUP_PRESENT_TEST
#include "cache-range.h"
/* Step 46 - call Canon's own "present the OSD" routine.
 *
 * Step 45 answered the questions it was built for and opened the real one:
 *
 *     opac  = 0x00000000        no separate opacity plane, so that theory dies
 *     pmem  = 0x034C611C        the struct's own tail, magic "PMEM"
 *     mem rd= 0xFFFF0000        after clean+invalidate the red is in *memory*
 *     t=40s px ctr = 0xFFF0F0F0 Canon had painted its UI back into the surface
 *
 * So the surface is real, writable and actively used by Canon - and the screen
 * still shows Canon.  "Writes land" and "pixels are displayed" are two
 * different steps on this body, and step 46 found the missing one in the ROM.
 *
 * At 0xFE45CF58 sits the OSD present routine.  Read it as C:
 *
 *     g = (uint32_t *) 0xDB54;              // the display globals
 *     if (g[7] == 0) return;                // 0xDB70: nothing pending
 *     ... trace: "GraphicSystemFinish"
 *     if (g[0x12] == 0) { fe45ce42(); g[0x12] = 1; }
 *     fe29adb6(GFX_CTX, g[5]);              // 0xDB68: the vram to present
 *     if (fe268b14(GFX_CTX) == 1)           // <- this is XimrExe on this body
 *         trace("XimrExe");
 *     trace("UpdateOSDVram(%#x)", g[5]);
 *     fe594a9e(g[5], 0);                    // submit it to the display
 *     g[5] = (g[5] == g[3]) ? g[4] : g[3];  // swap 0xDB60 / 0xDB64
 *     g[7] = 0;                             // clear pending
 *
 * with GFX_CTX = 0x5BB18 (the literal pool holds 0x5BB08 and the code adds 16).
 * Three things follow, and they match every observation so far:
 *
 *   - the surface ML writes (0xDB5C -> MARV -> 0x032CBD00) is the *source*;
 *     presenting it is a separate call, exactly like XimrExe elsewhere
 *   - the presented buffers are double buffered (0xDB60 / 0xDB64 alternate),
 *     which is why a single write can be visible once and then not again
 *   - presenting is triggered by Canon when its UI goes dirty, not by us, so
 *     ML's pixels only ever appeared when Canon happened to flush right after
 *     one of our writes - which is why steps 34/35/40 worked and 42/43/44/45
 *     did not
 *
 * So: paint the surface, set the pending flag, call the routine, and report
 * what it did to the globals.  If the screen turns red, the missing piece is
 * found and every later UI just needs draw-then-present.
 *
 * Called through 0xFE45CF59 (Thumb bit set) because ROM code is Thumb and the
 * call goes through a function pointer.
 */
void bringup_present_test(void)
{
    extern struct MARV * _rgb_vram_info;
    volatile unsigned int *g = (volatile unsigned int *) 0xDB54;

    boot_log_hex("P2 src marv", g[2]);   /* 0xDB5C */
    boot_log_hex("P2 vram1  ", g[3]);    /* 0xDB60 */
    boot_log_hex("P2 vram2  ", g[4]);    /* 0xDB64 */
    boot_log_hex("P2 current ", g[5]);   /* 0xDB68 */
    boot_log_hex("P2 pending ", g[7]);   /* 0xDB70 */

    volatile struct MARV *m = _rgb_vram_info;
    if (!m || m->signature != 0x5652414D)
    {
        boot_log("P2 no MARV - present test aborted");
        return;
    }

    unsigned int npx = 960 * 540;
    volatile uint32_t *p = (volatile uint32_t *) m->bitmap_data;
    for (unsigned int k = 0; k < npx; k++) p[k] = 0xffff0000u;
    dcache_clean_inval_range((void *) m->bitmap_data, npx * 4);

    /* Tell Canon's display code there is something to present, then present. */
    g[7] = 1;
    boot_log("P2 calling fe45cf58 (present)");

    typedef void (*present_fn)(void);
    ((present_fn) 0xFE45CF59)();

    boot_log_hex("P2 pend aft", g[7]);
    boot_log_hex("P2 cur aft ", g[5]);
    boot_log("P2 present returned - screen should be red");
}
#endif

#ifdef CONFIG_BRINGUP_KEY_SHOW
/* Step 53: stop identifying keys by arithmetic and read them off the screen.
 *
 * The sniffer proved that buttons arrive (type 0, and 0x04/0x05 is the SET
 * press/release pair, exactly as gui.h claims), but mapping them to physical
 * keys by "press it N times and count" kept failing: one press emits a burst of
 * four or five entries, some of them housekeeping, and a wrong count silently
 * invents a mapping that then gets copied into the port as truth - which is
 * precisely how the 5D4 table in gui.h would have become a lie about this body.
 *
 * The display side is finished, so the honest instrument is the screen: every
 * button event that is not housekeeping gets drawn in a corner, newest first,
 * with its arg and obj.  Press MENU, read the number; press INFO, read the
 * number.  No counting, no inference, and the reading is done by the person
 * holding the camera.
 *
 * The header carries the number of button events seen so far, so "I pressed it
 * and the box did not change" is also a definite answer - that key does not
 * reach the ring at all.
 */
#define KEYBOX_X 40
#define KEYBOX_Y 40
#define KEYBOX_W 330
#define KEYBOX_H 196

static unsigned int keybox_hist[5][3];
static int keybox_n;
static unsigned int keybox_total;

static int keybox_noise(unsigned int param)
{
    /* 0x54 opens every burst, 0x11 / 0x0F close it, 0x6A carries a pointer.
     * None of them distinguishes one physical key from another. */
    return param == 0x54 || param == 0x11 || param == 0x0F || param == 0x6A;
}

/* Draw the empty box as soon as the sniffer opens its gate.  Without this the
 * screen stays untouched until the first key arrives, and "nothing is shown"
 * then has two possible meanings: the box never drew, or no key got through.
 * Seeing the empty box first removes that ambiguity before a single press. */
void bringup_key_box_init(void)
{
    if (rgb_vram_info == NULL) rgb_vram_preinit();
    if (rgb_vram_info == NULL) return;

    bmp_fill(COLOR_GRAY(6), KEYBOX_X, KEYBOX_Y, KEYBOX_W, KEYBOX_H);
    bmp_draw_rect(COLOR_GRAY(35), KEYBOX_X, KEYBOX_Y, KEYBOX_W, KEYBOX_H);
    bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(70), COLOR_BG),
               KEYBOX_X + 10, KEYBOX_Y + 6, "ML key echo  waiting for a press");
    bmp_printf(FONT(FONT_MED, COLOR_GRAY(55), COLOR_BG),
               KEYBOX_X + 12, KEYBOX_Y + 30, "press MENU");

    ml_refresh_display_needed = 1;
    refresh_yuv_from_rgb();
    osd_present_keepalive = 1;

    boot_log_hex("P4 box init", (unsigned int) rgb_vram_info);
}

void bringup_key_show(unsigned int param, unsigned int arg, unsigned int obj)
{
    if (rgb_vram_info == NULL) return;

    keybox_total++;

    if (!keybox_noise(param))
    {
        for (int i = 4; i > 0; i--)
        {
            keybox_hist[i][0] = keybox_hist[i - 1][0];
            keybox_hist[i][1] = keybox_hist[i - 1][1];
            keybox_hist[i][2] = keybox_hist[i - 1][2];
        }
        keybox_hist[0][0] = param;
        keybox_hist[0][1] = arg;
        keybox_hist[0][2] = obj;
        if (keybox_n < 5) keybox_n++;
    }

    bmp_fill(COLOR_GRAY(6), KEYBOX_X, KEYBOX_Y, KEYBOX_W, KEYBOX_H);
    bmp_draw_rect(COLOR_GRAY(35), KEYBOX_X, KEYBOX_Y, KEYBOX_W, KEYBOX_H);
    /* Canon's vsnprintf has no %u - it printed the letter u - so plain %d/%x
     * only. */
    bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(70), COLOR_BG),
               KEYBOX_X + 10, KEYBOX_Y + 6, "ML key echo  ev=%d", keybox_total);

    int y = KEYBOX_Y + 28;
    for (int i = 0; i < keybox_n; i++)
    {
        if (i == 0)
        {
            bmp_draw_rect(COLOR_YELLOW, KEYBOX_X + 8, y + 2, 3, 20);
            bmp_printf(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BG),
                       KEYBOX_X + 18, y, "%x", keybox_hist[i][0]);
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(60), COLOR_BG),
                       KEYBOX_X + 120, y + 6, "arg=%x obj=%x",
                       keybox_hist[i][1], keybox_hist[i][2]);
            y += 34;
        }
        else
        {
            bmp_printf(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BG),
                       KEYBOX_X + 18, y, "%x", keybox_hist[i][0]);
            y += 24;
        }
    }

    ml_refresh_display_needed = 1;
    refresh_yuv_from_rgb();

    /* Step 54: a single present is not enough here, and that is why the box was
     * invisible while the log proved 34 button events had arrived.
     *
     * Presenting hands our layer to Canon's display engine, but Canon recomposes
     * its own layers on every UI change - and pressing MENU is the largest such
     * change there is.  The box was drawn, presented, and then wiped by the very
     * repaint the key press triggered, so from the outside it looked as if
     * nothing had been drawn at all.  This is exactly what the toast test showed
     * earlier: the card only survived while the keepalive was on.
     *
     * So the keepalive goes on with the first event and stays on for this test
     * build: twice a second the redraw task re-presents the layer, and the box
     * follows every Canon repaint instead of losing to it. */
    osd_present_keepalive = 1;

    /* Self-proof for the log: whether this ran at all, and what actually
     * reached the surface.  If the logged word is the box grey while the screen
     * is empty, the remaining problem is presentation, not drawing. */
    static int proof;
    if (proof < 8)
    {
        proof++;
        int w = rgb_vram_info->width ? rgb_vram_info->width : 960;
        uint32_t *rgba = (uint32_t *) rgb_vram_info->bitmap_data;
        boot_log_hex("P4 key    ", param);
        boot_log_hex("P4 total  ", keybox_total);
        boot_log_hex("P4 rgba px", rgba[(KEYBOX_Y + 30 + 30) * w + KEYBOX_X + 120 + 40]);
    }
}
#endif

#ifdef CONFIG_BRINGUP_MENU_DEMO
/* Step 56: the menu owns the screen while it is open.
 *
 * Two things were wrong with the step 55 panel, and the log named both:
 *
 *   P5 no backup buffer
 *
 * 600x200 at four bytes a pixel is 480 KB, and this body's DryOS malloc pool is
 * about 800 KB in total with 384 KB of it already promised elsewhere.  The
 * allocation failed, mp_save() returned 0, and the panel therefore never drew
 * at all - what was on the screen was the step 53 key echo box, which is a
 * measurement tool with no close path, so Q could not have removed it.
 *
 * The backup now comes from _AllocateMemory(), the same much larger pool the
 * 518 KB VRAM mirror is taken from, and it is asked for a full screen first.
 * A full screen matters: ML's menu is a screen, not a card on top of Canon's
 * menu.  Overlaying a small box on Canon's text is what made the readout
 * unreadable - two UIs talking at once.  Painting all 960x540 and giving it
 * back on close means nothing of Canon's is ever half covered.
 *
 * The second fault would have kept the panel open even after a successful
 * open: closing restored the saved pixels, but the menu's glyphs were still in
 * the indexed buffer, and refresh_yuv_from_rgb() converts that buffer into the
 * surface on every call - so the text was written straight back.  Closing now
 * clears the indexed region first, then restores, then presents.
 */
/* Step 63: the panel shows 720x480, not the layer's 960x540.
 *
 * The photograph of step 62 was unambiguous once scaled to the right size: only
 * the right-hand end of every label was visible ("est" of "Display test", "es"
 * of "Key codes"), the header was a sliver at the very top, and the footer line
 * was cut by the bottom edge.  That is a fixed 120/30 window sitting on top of a
 * larger layer, and bmp.h has been saying so all along: "ML will always use a
 * pointer to the CROPPED (720x480) BMP VRAM ... you can go at most 30 lines and
 * 120 columns back".
 *
 * So ML's (0,0) is the visible top-left corner, and the 720x480 area starting
 * there is what the panel displays.  Everything drawn at negative bmp
 * coordinates - which is what filling "the whole screen" looked like - lands in
 * surface pixels the compositor never shows.  Drawing the background over
 * 0..959x0..539 therefore covered the screen by accident, while the text, laid
 * out from bx = -120, was pushed off the left edge.
 *
 * Region is now the visible window in surface pixels: MP_ORIGIN_X/Y are
 * exactly -BMP_W_MINUS / -BMP_H_MINUS, so mp_bx()/mp_by() come back as 0 and
 * every bmp coordinate the layout uses is a plain screen coordinate. */
#define MP_FULL_W 720
#define MP_FULL_H 480
#define MP_ORIGIN_X 120
#define MP_ORIGIN_Y 30

static uint32_t *mp_backup;         /* the pixels we covered, surface order */
static int mp_sx, mp_sy, mp_w, mp_h;/* that region in surface pixels */
static int mp_on;
static int mp_sel;
static unsigned int mp_last_key;

/* A few background pixels remembered from the last draw.  Canon repaints this
 * surface whenever it likes, and a repaint does not just hide our layer - it
 * overwrites our pixels, so re-presenting the same surface cannot bring them
 * back.  Comparing these probes tells "Canon repainted over us" from "nothing
 * happened" without keeping a second 2 MB copy of the finished screen. */
static int mp_probe_n;
static int mp_probe[4][3];

/* ===== step 65: which buffer is the LiveView frame? ======================
 *
 * Every overlay in this tree that needs image pixels - zebra, focus peaking,
 * histogram, waveform, vectorscope, spotmeter, false colour, magic zoom - came
 * with the fork and none of it has ever worked, because
 * YUV422_LV_BUFFER_DISPLAY_ADDR is the literal 0 left behind with the 5D4
 * numbers: get_yuv422buffer() returns NULL, so there is nothing to read.  The
 * three fixed buffer addresses in consts.h are guesses of the same vintage.
 *
 * The address is not a constant.  DIGIC 6 double-buffers LiveView and keeps
 * the address of the frame being scanned out in one RAM word, moving it about
 * thirty times a second.  That word can be named without knowing any address
 * in advance: copy the low SRAM, copy it again 100 ms later, keep the words
 * that moved from one 2 KB aligned DRAM address to another, and 100 ms after
 * that keep the ones that moved back.  Two values alternating is what double
 * buffering looks like; almost nothing else in that region does it.
 *
 * Only reads, and only of memory this port already walks (0x4B80, 0x1C7F0).
 * Nothing is written to the buffer: a wrong guess must not be able to corrupt
 * whatever it points at, so the first use of the found pointer is a histogram,
 * which only reads.
 */
/* Step 66: the scan is gone - the firmware names the pointer itself.
 *
 * Step 65 hunted for the frame by copying 128 KB of low SRAM three times and
 * keeping the word that flipped between two 2 KB aligned addresses.  That only
 * works if the pointer happens to move between the two samples, and it cannot
 * tell a frame buffer from any other pair of large addresses.
 *
 * The ROM answers it outright.  Its own symbol table at 0xFE530224 holds
 *
 *     0x0000A4BC  0xFE9FE1D8  "DispVCtrl"
 *     "Disp_VramCtrl_CtrlSrv"   "Disp_VramCtrl_StateChange"
 *
 * i.e. 0xA4BC is the display control block, and the getters at 0xFE52FE00 and
 * 0xFE52FE32 read it as
 *
 *     base = *(void**)0xA4BC
 *     type = base[3]           (+0x0C: active output, 0 / 1 / 2)
 *     display1 = base[0x78/4]  <- "CurrentImgAddr", what the panel shows
 *     display2 = base[0x70/4]
 *     dma1     = base[0x74/4]  <- what the display engine is writing
 *     dma2     = base[0x6c/4]
 *
 * which is exactly how the 7D2 port defines YUV422_LV_BUFFER_DISPLAY_ADDR.
 * So there is nothing left to search for; see consts.h for the macro.
 *
 * What is still unknown is the line length: the three inherited buffer
 * addresses are 0x3F4800 apart, and 0x3F4800 = 1920 * 1080 * 2 says the frame
 * is 1080p, while a panel-sized frame would be 1440 bytes a line.  Rather than
 * pick one, the six plausible line lengths are scored against the picture:
 * adjacent lines of a real image look alike, so the correct pitch is the one
 * with the smallest difference between row r and row r+1.  A wrong pitch
 * samples across rows and the score explodes.  The six scores go to the log,
 * so the choice can be checked after the fact even if the histogram looks odd.
 */
#define LVP_CANDS 7

static const int lvp_cand_pitch[LVP_CANDS] = { 1440, 1472, 1920, 2048, 2560, 2880, 3840 };

static uint32_t lvp_type;     /* DispVCtrl +0x0C: which output is active */
static uint32_t lvp_ptr;      /* +0x78: the image being displayed */
static uint32_t lvp_dma;      /* +0x74: the one being written */
static uint32_t lvp_other;    /* +0x70: the other output */
static uint32_t lvp_addr;     /* step 65 kept this name; now 0xA4BC+0x78 */
static int lvp_pitch;         /* bytes per line, from the score */
static int lvp_lines;         /* lines per frame */
static int lvp_score[LVP_CANDS];
static int lvp_flips;         /* times +0x78 moved (double buffering) */
static uint32_t lvp_last;
static int lvp_state;         /* 0 not read yet, 1 measured, 9 no frame */

static int lvp_plausible(uint32_t v)
{
    /* A LV frame buffer is large and 2 KB aligned.  On this body the firmware
     * publishes it in the 0x7F... uncached DRAM alias (DispVCtrl+0x78 gave
     * 0x7F424000 on hardware), which is the same RAM as the 0x5F... addresses
     * in consts.h with bit 29 - the DRAM bank select - set.  The old upper
     * bound of 0x60000000 rejected that valid pointer and left every overlay
     * with "no frame", so accept the whole sub-1G DRAM range up to the ROM
     * window at 0xFE000000 instead. */
    if (v < 0x02000000u || v >= 0xC0000000u) return 0;
    return (v & 0x7FFu) == 0;
}

/* Lower score is better.  A real image changes little from one line to the
 * next; sampling the same picture at the wrong stride jumps between distant
 * rows and the differences grow.  Step 69: the first version sampled only the
 * leftmost 32 bytes, which is a uniform border on most lenses and could not
 * separate the candidates - that is why the histogram had shape but was off.
 * This one spreads 16 samples across the whole line and over 48 lines. */
static int lvp_row_score(uint32_t addr, int pitch)
{
    const uint8_t *y = (const uint8_t *) addr;
    int s = 0;

    for (int r = 0; r < 48; r++)
    {
        const uint8_t *a = y + r * pitch;
        const uint8_t *b = a + pitch;
        for (int c = 0; c < 16; c++)
        {
            int off = ((c + 1) * pitch) / 17;   /* spread across the line */
            int d = (int) b[off] - (int) a[off];
            s += (d < 0) ? -d : d;
        }
    }
    return s;
}

/* Step 69: publish the measured geometry to the official overlay pipeline.
 * The default vram_lv for a body with no table entry is 720x480 / pitch 1440
 * (vram.c's generic branch), which is nothing like this 1080p frame.  zebra,
 * focus peaking, histogram, waveform and vectorscope all read vram_lv.pitch,
 * so leaving it at 1440 is exactly why every overlay would land in the wrong
 * place even with a correct frame pointer.  Called both when the measurement
 * completes and at the end of _update_vram_params(), so a later Canon screen
 * change that refills vram_lv cannot silently take it back. */
extern struct vram_info vram_lv;
int lvp_geometry_ready(void)
{
    return lvp_state == 1 && lvp_pitch > 0 && lvp_lines > 0;
}

void lvp_apply_vram(void)
{
    if (!lvp_geometry_ready()) return;
    vram_lv.pitch  = lvp_pitch;
    vram_lv.width  = lvp_pitch / 2;      /* YUYV: 2 bytes per pixel */
    vram_lv.height = lvp_lines;
    /* Step 73: feed the very same pointer the diagnostic histogram reads.
     * get_yuv422_vram() used to CACHEABLE() the DispVCtrl address, which on
     * this body clears bit30 and lands on 0x3F42xxxx - a different, static
     * region.  That is why the official histogram/spotmeter/percentage were
     * frozen at the same values on a black frame, a white frame and a normal
     * frame, while lvp_draw_hist (raw pointer) always showed real changes.
     * Canon writes the LV frame through this uncached/alias view; reading it
     * back through the same view is the only thing proven to work here. */
    vram_lv.vram = (void *) lvp_ptr;

    /* Step 75: the coordinate transform must follow the geometry, otherwise
     * every official overlay samples the wrong part of the frame. */
    extern void lvp_sync_bm2lv(void);
    lvp_sync_bm2lv();
}

/* Step 73: let vram.c refresh the frame pointer without exposing the probe
 * internals.  Returns 0 until the geometry measurement has completed. */
uint32_t lvp_frame_ptr(void)
{
    return lvp_geometry_ready() ? lvp_ptr : 0;
}

/* Step 105: the frame Canon is displaying *right now*.
 *
 * Step 104 unblocked the probe, and the spotmeter came alive - but the probe
 * only samples DispVCtrl five times a second while Canon flips the double
 * buffer thirty times, so `lvp_ptr` lags by up to 200 ms and alternates
 * between the two halves.  Every consumer that cached it therefore read one
 * frame, then the other, then the first - a histogram that jumps between two
 * shapes and a zebra whose threshold is compared against a different frame
 * than the one on the screen.
 *
 * Two volatile reads per call is nothing next to a 46 KB scan, so read the
 * field directly and keep the probe only as a fallback.  The pointer is in the
 * 0x7F...... alias Canon writes through, which is not cached, so no cache
 * maintenance is needed here - that is the same reason the probe reads it. */
uint32_t lvp_frame_ptr_fresh(void)
{
    uint32_t base = *(volatile uint32_t *) 0xA4BC;
    if (base)
    {
        uint32_t p = *(volatile uint32_t *)(base + 0x78);
        if (lvp_plausible(p)) return p;
    }
    return lvp_frame_ptr();
}

/* Step 125: read the frame through the cache, not around it.
 *
 * Step 122 published `UNCACHEABLE(p)` because the cached view held stale
 * lines - and that fixed correctness, at a price the tester measured as "延迟
 * 非常大，感觉有半秒".  The price is the access type: an uncached read on this
 * body is a single strongly-ordered transaction with no line fill, so the
 * peaking scan (46464 samples x 5 taps) and the zebra scan (43200 blocks x 1
 * word) turn into ~280000 of them per pass.  At even 1 us each that is 280 ms,
 * which is the half second.
 *
 * The fix is not to stop caching but to keep the cache coherent: invalidate
 * the range once at the top of a pass, then read through the cached alias.
 * One line fill then serves eight luma samples instead of one, and the reads
 * hit L1 afterwards.
 *
 * `dcache_inval_range` (not clean+inval) is the right operation: ML never
 * writes this buffer, Canon does, so discarding local lines is exactly what is
 * wanted and there is nothing dirty to write back. */
/* Step 125: is `CACHEABLE(p)` really the same memory as `p`?
 *
 * The whole speed fix rests on that, and it is exactly the kind of assumption
 * that has cost this port twenty builds: `lv` read 0, `disp_mode_x` turned out
 * to be an output, `DISPLAY_IS_ON` was a constant from another body, and the
 * three `YUV422_LV_BUFFER_*` addresses are marked "FIXME these are wrong".  So
 * do not assume it - measure it.
 *
 * Read 64 words through both views after invalidating the cached one.  If the
 * two views are the same DRAM with different attributes they agree exactly;
 * if bit 30 selects a different region they disagree almost everywhere.  The
 * answer decides which pointer get_yuv422_vram() publishes, and it is logged
 * so the card says which path the build took.
 *
 * Returns 1 for "same memory, read it cached", 0 for "different, stay
 * uncached".  Evaluated once per boot. */
static int lvp_alias_ok = -1;

int lvp_cached_alias_ok(void)
{
    if (lvp_alias_ok >= 0) return lvp_alias_ok;

    extern uint32_t lvp_frame_ptr_best(void);
    uint32_t p = lvp_frame_ptr_best();
    if (!p) p = lvp_frame_ptr_fresh();
    if (!p) p = lvp_frame_ptr();

    uint32_t c = (uint32_t) CACHEABLE(p);
    if (!p || c == p) { lvp_alias_ok = 0; boot_log("LV alias none"); return 0; }

    dcache_inval_range((void *) c, 8192);

    int same = 0;
    for (int i = 0; i < 64; i++)
    {
        uint32_t o = (uint32_t) i * 64;
        if (*(volatile uint32_t *)(p + o) == *(volatile uint32_t *)(c + o)) same++;
    }

    lvp_alias_ok = (same >= 60) ? 1 : 0;
    boot_log_hex("LV alias  ", (uint32_t)((same << 8) | lvp_alias_ok));
    return lvp_alias_ok;
}

void lvp_frame_inval(void)
{
    extern uint32_t lvp_frame_ptr_best(void);
    uint32_t p = lvp_frame_ptr_best();
    if (!p) p = lvp_frame_ptr_fresh();
    if (!p) p = lvp_frame_ptr();

    unsigned int sz = (unsigned int) vram_lv.pitch * (unsigned int) vram_lv.height;
    if (p && sz > 64)
        dcache_inval_range((void *) CACHEABLE(p), sz);
}

/* Step 129: is `CACHEABLE(p)` really the same DRAM as `p`?
 *
 * This is the question step 125 asked and answered wrongly: it compared the two
 * views at boot, before Canon had written a frame, so both read the same fill
 * pattern and the check "confirmed" an alias between two empty buffers.  Every
 * overlay then read the cached view and the tester got "满屏点".
 *
 * Asked properly it is worth a lot: the peaking scan is ~232000 uncached reads
 * per pass and the zebra ~43000, and on this body an uncached read costs about
 * a hundred cycles.  If bit 30 really only changes the cache attribute, the
 * same reads through the cached view cost a line fill for eight samples.
 *
 * So: only ever ask it with a live frame, after invalidating the cached view,
 * and spread the samples over the whole frame rather than the first 8 KB.
 * Returns the agreement in per mille, or -1/-2 for "no pointer"/"same pointer".
 * Report only for now - AUDIT.TXT carries the number and the next build either
 * uses the cached view or stops asking. */
uint32_t lvp_alias_pm = 0xFFFFFFFF;

int lvp_alias_probe(void)
{
    extern uint32_t lvp_frame_ptr_best(void);
    uint32_t p = lvp_frame_ptr_best();

    /* Step 130: every exit writes the reason, so AUDIT.TXT can tell "no
     * pointer" (0xFFFFFFFE) from "bit 30 changes nothing" (0xFFFFFFFD) from
     * "not probed at all" (0xFFFFFFFF).  Step 129 printed -1 for all three. */
    if (!p) { lvp_alias_pm = 0xFFFFFFFE; boot_log_hex("LV alias!", lvp_alias_pm); return -1; }

    uint32_t c = (uint32_t) CACHEABLE(p);
    if (c == p) { lvp_alias_pm = 0xFFFFFFFD; boot_log_hex("LV alias!", lvp_alias_pm); return -2; }

    unsigned int sz = (unsigned int) vram_lv.pitch * (unsigned int) vram_lv.height;
    if (sz < 4096) sz = 4096;
    dcache_inval_range((void *) c, sz);

    unsigned int step = sz / 256;
    if (step < 4) step = 4;
    step &= ~3u;

    int same = 0, n = 0;
    for (int i = 0; i < 256; i++)
    {
        uint32_t o = step * (uint32_t) i;
        if (o + 4 > sz) break;
        if (*(volatile uint32_t *)(p + o) == *(volatile uint32_t *)(c + o)) same++;
        n++;
    }

    lvp_alias_pm = n ? (uint32_t)(same * 1000 / n) : 0;
    boot_log_hex("LV alias%", lvp_alias_pm);
    return (int) lvp_alias_pm;
}

/* Step 131: the cached view of the frame, for the two scans that read it
 * hundreds of thousands of times.
 *
 * `alias` came back 1000 per mille on the 17:50 card - 256 samples spread over
 * the whole frame, compared through both views after invalidating the cached
 * one.  So `0x3F......` really is the same DRAM as `0x7F......` with bit 30
 * only changing the cache attribute, and the peaking scan's ~232000 reads plus
 * the zebra's ~43000 can take a line fill for eight samples instead of a
 * standalone transaction for each.
 *
 * The invalidate is what makes it correct, and it has to happen once per pass,
 * before either scan reads.  Canon's DMA writes through the uncached view, so
 * discarding our lines is exactly right - there is nothing dirty to write back.
 *
 * If the probe has not run or did not confirm, this returns the uncached
 * pointer and the behaviour is exactly what it was.  That is the difference
 * between this and step 125: the fast path is only taken after a measurement
 * that had a live frame in front of it. */
uint8_t *lvp_scan_ptr(void)
{
    extern uint32_t lvp_frame_ptr_best(void);
    uint32_t p = lvp_frame_ptr_best();
    if (!p) return NULL;

    /* Step 132: REVERTED.  The alias is real - 1000 per mille, measured twice -
     * but reading through it produces garbage on screen, and the reason is the
     * one thing the probe could not test: L2.
     *
     * `dcache_inval_range()` walks `mcr p15, 0, addr, c7, c6, 1`, which is L1
     * data-cache invalidate by MVA.  This body is a dual-core Cortex-A9 with an
     * L2 controller in front of DRAM, and Canon's display engine writes the
     * frame by DMA.  Invalidating L1 leaves any L2 line holding the old frame,
     * so the first read after the invalidate can still be served stale - and
     * with the scan reading 232000 samples per pass, "can still" means "does".
     *
     * The probe passed because it compared 256 samples immediately after the
     * invalidate, on a frame that had just been written, with an L2 that had no
     * reason to hold those lines.  A measurement that passes under conditions
     * the real workload never sees is not a measurement - the same mistake as
     * step 125's boot-time comparison of two empty buffers, one layer down.
     *
     * There is no L2 maintenance in this port (no L2C-310 access at all), so
     * the cached read cannot be made correct here.  Uncached is what ships;
     * `alias` stays in AUDIT.TXT as the evidence for whoever adds it. */
    return (uint8_t *) p;
}

/* Step 114: decide which of the two pointers is a live frame, by measurement.
 *
 * Five builds have been spent arguing about this.  `lvp_frame_ptr()` returns
 * what DispVCtrl said at boot (0x7F035800 on the 22:27 card);
 * `lvp_frame_ptr_fresh()` returns what it says at scan time (0x7F81E800); the
 * firmware's own lcd_422 and fastrefresh helpers also say 0x7F81E800.  Reading
 * the wrong one is not a small error: the 22:27 LUMA dump taken from
 * 0x7F81E800 has a band of uninitialised noise across the bottom fifth of the
 * frame, which is exactly where the tester has been seeing peaking dots for
 * six builds, and a frame whose content ends 20% early explains a zebra that
 * lands 10-20% above the object it is supposed to be marking.
 *
 * Neither "the probe knows" nor "the fresh read knows" is a principle, so stop
 * arguing and measure it.  A LiveView frame always changes between two fields,
 * if only by sensor noise; a buffer nobody is writing does not.  Sample 16
 * points in each candidate 150 ms apart and count the ones that moved.
 *
 * The winner is used for the rest of the session.  Both scores go into OVL.TXT
 * so the next card pull says whether the test itself is trustworthy. */
static volatile uint32_t lvp_live_a, lvp_live_b;
static int lvp_use_fresh;

static void lvp_sample(uint32_t ptr, int pitch, int lines, uint32_t *out)
{
    const uint8_t *p = (const uint8_t *) ptr;
    for (int i = 0; i < 16; i++)
    {
        int row = (lines / 16) * i + 8;
        int col = ((pitch / 8) * i) & ~3;
        if (col > pitch - 4) col = pitch - 4;
        out[i] = *(volatile uint32_t *)(p + row * pitch + col);
    }
}

/* Step 120: pick the LV buffer by looking at it.
 *
 * LUMA.PGM from the 19:46 card is salt-and-pepper from edge to edge with a dark
 * band on top - no picture at all.  Every consumer of get_yuv422_vram() has been
 * reading uninitialised memory, which is why the zebra, the peaking, the
 * histogram and the spotmeter could all be "consistent with each other" and all
 * be wrong, and why ten builds of threshold work changed nothing.
 *
 * The address was never a mystery: platform/5DS.114/consts.h - from the ROM work
 * in 5ds-files - already names three LV buffers:
 *
 *     YUV422_LV_BUFFER_1  0x5F422800
 *     YUV422_LV_BUFFER_2  0x5F817000
 *     YUV422_LV_BUFFER_3  0x5FC0B800
 *
 * The display cycles through them, so DispVCtrl+0x78 names whichever one Canon
 * happened to be on when it was read - and the probe latched one at boot.  Two
 * of the three are stale at any moment, and stale DRAM is exactly what LUMA.PGM
 * shows.
 *
 * So do not trust an address: score the candidates.  A row of picture has almost
 * no horizontal gradient, a row of unwritten memory is 30-50%.  Take the
 * candidate with the lowest garbage fraction, and if even the best one is mostly
 * garbage there is no frame to draw on and the overlays must stay off.
 */
static uint32_t lvp_pick;
static uint32_t lvp_pick_noise = 1000;

/* Step 127: what the four candidates scored, kept for AUDIT.TXT.
 *
 * The pick has been wrong often enough that the numbers behind it have to be
 * on the card, not in a comment: for each candidate, the address, how much of
 * it looks like garbage, and how many of 16 sample words changed between two
 * reads 150 ms apart. */
static uint32_t lvp_sc_ptr[4];
static uint32_t lvp_sc_noise[4];
static uint32_t lvp_sc_live[4];
static uint32_t lvp_sc_fill[4];

/* Step 127: follow DispVCtrl+0x78 on every call, or stay on the latch.
 *
 * Set from measurement in lvp_pick_buffer(): if the display field is alive it
 * is authoritative by definition (the ROM calls it "CurrentImgAddr"), and if
 * it is dead while some other candidate moves, our model of the body is wrong
 * and the measured winner is safer. */
static int lvp_follow_display = 1;

static int lvp_noise_pm(uint32_t ptr, int pitch, int lines)
{
    if (!ptr || pitch < 64 || lines < 64) return 1000;

    /* Step 127: never sample further than 1 MB from the base.  A 1080p frame is
     * 4.1 MB, and a wrong pointer is a wrong pointer, so the extra reach buys
     * nothing and could fault if the address is not a frame buffer at all. */
    { int span = 1048576 / pitch; if (lines > span) lines = span; }
    if (lines < 64) return 1000;

    int bad = 0, rows = 0;
    int step = lines / 40; if (step < 8) step = 8;

    for (int r = 0; r < lines; r += step)
    {
        const uint8_t *row = (const uint8_t *) ptr + (uint32_t) r * (uint32_t) pitch;
        int hit = 0, cnt = 0;
        for (int x = 8; x < 640; x += 8)
        {
            int a = row[x * 2 + 1];
            int b = row[(x + 2) * 2 + 1];
            if (a - b > 40 || b - a > 40) hit++;
            cnt++;
        }
        rows++;
        if (cnt && hit * 100 > cnt * 35) bad++;
    }
    return rows ? bad * 1000 / rows : 1000;
}

/* Step 127: is this pointer even pointing at a picture?
 *
 * This is the test that was missing, and its absence is the whole reason the
 * picker kept choosing an empty buffer.
 *
 * `lvp_noise_pm()` scores a candidate by how few of its rows contain horizontal
 * detail, so a buffer that has never been written scores ZERO - perfectly
 * clean.  Filler beats every real photograph.  The 21:39 card is the proof:
 * LUMA.PGM, taken through the published pointer, is 170 (0xAA) from row 25 to
 * row 240 with a few speckles in it, and `hist_peak` in OVL.TXT reads 85, which
 * is 170/2 - the histogram's brightest bin is the fill byte.
 *
 * 0xAA is what this firmware fills freshly allocated memory with.  A real YUV
 * word is U,Y0,V,Y1 with U/V near 128 and Y anywhere, so all four bytes being
 * identical essentially never happens in a picture, and never for a whole
 * buffer.  Sample 48 words spread over the frame and count them.
 *
 * Returns the filler fraction in per mille: 0 is a picture, 1000 is an
 * untouched allocation. */
static int lvp_filler_pm(uint32_t ptr, int pitch, int lines)
{
    if (!ptr || pitch < 64 || lines < 32) return 1000;

    /* Same 1 MB ceiling as lvp_noise_pm - see there. */
    { int span = 1048576 / pitch; if (lines > span) lines = span; }
    if (lines < 32) return 1000;

    int n = 0, bad = 0;
    for (int i = 0; i < 48; i++)
    {
        int row = (lines / 48) * i + 2;
        int col = ((pitch / 48) * i) & ~3;
        if (col > pitch - 4) col = pitch - 4;

        uint32_t w = *(volatile uint32_t *)((const uint8_t *) ptr
                       + (uint32_t) row * (uint32_t) pitch + (uint32_t) col);
        uint8_t b0 = (uint8_t)(w), b1 = (uint8_t)(w >> 8);
        uint8_t b2 = (uint8_t)(w >> 16), b3 = (uint8_t)(w >> 24);
        n++;
        if (b0 == b1 && b1 == b2 && b2 == b3 &&
            (b0 == 0x00 || b0 == 0x55 || b0 == 0xAA || b0 == 0xFF || b0 == 0xCC))
            bad++;
    }
    return n ? bad * 1000 / n : 1000;
}

/* Step 127: the cheap version, for the draw path.  Sixteen samples instead of
 * forty-eight, and it only has to answer "is this obviously not a picture".
 * Sixteen uncached reads against the zebra's forty-three thousand. */
static int lvp_ptr_is_picture(uint32_t ptr, int pitch, int lines)
{
    if (!ptr || pitch < 64 || lines < 32) return 0;

    /* Same 1 MB ceiling as lvp_noise_pm: this runs on the draw path, on a
     * pointer that came from a field, not from a measurement. */
    { int span = 1048576 / pitch; if (lines > span) lines = span; }
    if (lines < 32) return 0;

    int bad = 0;
    for (int i = 0; i < 16; i++)
    {
        int row = (lines / 16) * i + 2;
        int col = ((pitch / 16) * i) & ~3;
        if (col > pitch - 4) col = pitch - 4;
        uint32_t w = *(volatile uint32_t *)((const uint8_t *) ptr
                       + (uint32_t) row * (uint32_t) pitch + (uint32_t) col);
        if ((w & 0xFF) == ((w >> 8) & 0xFF) && ((w >> 8) & 0xFF) == ((w >> 16) & 0xFF)
            && ((w >> 16) & 0xFF) == ((w >> 24) & 0xFF))
            bad++;
    }
    return bad < 8;
}

int lvp_frame_ok(void) { return lvp_pick_noise < 700; }

/* Step 127: THE FRAME POINTER IS A READING, NOT A LATCH.  This is the bug.
 *
 * Steps 120-126 spent seven builds on the overlay reading the wrong memory, and
 * each one fixed a different wrong memory: 0x3F42xxxx instead of 0x7F42xxxx
 * (cache alias), then the boot-time probe instead of the live field, then
 * `lvp_pick` - a *snapshot* taken once, four seconds after boot, of whichever
 * buffer the panel happened to be showing at that instant.
 *
 * Canon does not show one buffer.  The three `YUV422_LV_BUFFER_*` addresses in
 * consts.h are 0x3F4800 apart because the display engine rotates through three
 * 1080p frames, and `DispVCtrl+0x78` names the one on the panel *right now*
 * (the ROM's own symbol table calls the field "CurrentImgAddr").  A snapshot of
 * that field is correct for one frame and wrong for the next two.
 *
 * That single fact explains the entire contradictory history of this feature:
 *
 *   "斑马纹能出来了"        the latch happened to name the displayed buffer
 *   "斑马纹又变成到处都是的点点"  Canon had rotated; the scan read a frame that
 *                          was not on the panel, so every threshold was
 *                          compared against the wrong picture
 *   "点测光直方图都不准了"   the same wrong frame, read by the same pointer
 *   "124 明明还好好的"       s124 was tested on a plain scene and the latch
 *                          held; s126 was tested against a detailed monitor
 *
 * and, secondarily, why the *choice* was unstable: `lvp_noise_pm()` scores a
 * candidate by how few of its rows contain horizontal detail.  On a detailed
 * scene - a monitor full of text - the live frame scores badly and a smooth,
 * stale, never-written buffer scores well, so the picker preferred garbage.
 * Cleanliness is a tiebreak, never the deciding vote.
 *
 * So: read the field.  Two volatile loads per call, and the pointer cannot go
 * stale by construction.  `lvp_pick` survives only as a fallback for the case
 * where the field is unreadable, which is what it should always have been. */
uint32_t lvp_frame_ptr_best(void)
{
    extern uint32_t lvp_frame_ptr_fresh(void);
    int pitch = vram_lv.pitch  ? vram_lv.pitch  : 3840;
    int lines = vram_lv.height ? vram_lv.height : 1080;

    if (lvp_follow_display)
    {
        uint32_t live = lvp_frame_ptr_fresh();
        /* Step 127: and it has to hold a picture.  On the 21:39 card the field
         * named 0x7F81E800, which is 0xAA from row 25 down - a plausible
         * address, a plausible geometry, and no image.  Sixteen reads is a
         * cheap price for not drawing on an empty allocation. */
        if (live && lvp_ptr_is_picture(live, pitch, lines)) return live;
    }
    return lvp_pick;
}

uint32_t lvp_cand_ptr(int i)   { return (i >= 0 && i < 4) ? lvp_sc_ptr[i]   : 0; }
uint32_t lvp_cand_noise(int i) { return (i >= 0 && i < 4) ? lvp_sc_noise[i] : 0; }
uint32_t lvp_cand_live(int i)  { return (i >= 0 && i < 4) ? lvp_sc_live[i]  : 0; }
uint32_t lvp_cand_fill(int i)  { return (i >= 0 && i < 4) ? lvp_sc_fill[i]  : 0; }
int      lvp_following_display(void) { return lvp_follow_display; }

void lvp_pick_buffer(void)
{
    extern void *get_lcd_422_buf(void);
    extern void *get_fastrefresh_422_buf(void);
    extern uint32_t lvp_frame_ptr_fresh(void);

    uint32_t cand[4];
    cand[0] = (uint32_t)(uintptr_t) get_lcd_422_buf();
    cand[1] = (uint32_t)(uintptr_t) get_fastrefresh_422_buf();
    cand[2] = lvp_frame_ptr();
    cand[3] = lvp_frame_ptr_fresh();

    int pitch = vram_lv.pitch  ? vram_lv.pitch  : 3840;
    int lines = vram_lv.height ? vram_lv.height : 1080;

    /* Step 127: score liveness and cleanliness separately, and let liveness
     * decide.
     *
     * The old ranking was "lowest garbage fraction wins", and on a detailed
     * scene that is backwards: the live frame is full of text edges, a stale
     * buffer is smooth, and the picker chose the stale one.  Liveness is the
     * property that matters - a frame that changes between two reads is a frame
     * something is writing - so it ranks first and noise only breaks ties.
     *
     * All four candidates are sampled twice, 150 ms apart, in one pass so the
     * comparison is between the same two instants. */
    uint32_t s1[4][16], s2[4][16];
    int noise[4], live[4], ok[4], fill[4];

    for (int i = 0; i < 4; i++)
    {
        noise[i] = 1000; live[i] = 0; ok[i] = 0; fill[i] = 1000;
        lvp_sc_ptr[i] = cand[i];
        if (!cand[i]) continue;
        /* Step 121: score the 0x7F...... view, which is the one Canon writes. */
        cand[i] |= 0x40000000u;
        lvp_sc_ptr[i] = cand[i];
        if (!lvp_plausible(cand[i])) continue;
        ok[i] = 1;
        noise[i] = lvp_noise_pm(cand[i], pitch, lines);
        fill[i]  = lvp_filler_pm(cand[i], pitch, lines);
        lvp_sample(cand[i], pitch, lines, s1[i]);
    }

    msleep(150);

    for (int i = 0; i < 4; i++)
    {
        if (!ok[i]) continue;
        lvp_sample(cand[i], pitch, lines, s2[i]);
        int n = 0;
        for (int k = 0; k < 16; k++) if (s1[i][k] != s2[i][k]) n++;
        live[i] = n;
        lvp_sc_noise[i] = (uint32_t) noise[i];
        lvp_sc_live[i]  = (uint32_t) n;
        lvp_sc_fill[i]  = (uint32_t) fill[i];
    }

    /* Step 127: a candidate that is mostly fill bytes is not a frame, however
     * clean it scores.  Ranking is: has a picture, then is alive, then is
     * clean.  See lvp_filler_pm() for why "clean" was actively harmful. */
    int best = -1;
    for (int i = 0; i < 4; i++)
    {
        if (!ok[i]) continue;
        if (best < 0) { best = i; continue; }
        if ((fill[i] < 400) != (fill[best] < 400)) { if (fill[i] < 400) best = i; continue; }
        if (live[i] > live[best]) { best = i; continue; }
        if (live[i] < live[best]) continue;
        if (noise[i] < noise[best]) best = i;
    }

    if (best >= 0)
    {
        lvp_pick = cand[best];
        lvp_pick_noise = (uint32_t) noise[best];
        boot_log_hex("LV pick  ", lvp_pick);
        boot_log_hex("LV noise ", lvp_pick_noise);
    }

    /* Step 127: follow the display field unless it is measurably dead.
     *
     * Index 3 is `lvp_frame_ptr_fresh()`, i.e. DispVCtrl+0x78, "CurrentImgAddr".
     * If it moves between the two samples it is the picture on the panel and it
     * is authoritative.  If it does not move but some other candidate does, the
     * model of the body is wrong somewhere and the measured winner is safer than
     * the field.  If nothing moves - no LiveView yet - follow the field anyway,
     * because it will start moving before the candidates do. */
    lvp_follow_display = ((live[3] > 0) || (live[0] == 0 && live[1] == 0 && live[2] == 0))
                         && (fill[3] < 400);

    boot_log_hex("LV live4 ", (uint32_t)((live[0] << 24) | (live[1] << 16) | (live[2] << 8) | live[3]));
    boot_log_hex("LV noise4", (uint32_t)(noise[0] + noise[1] + noise[2] + noise[3]));
    boot_log_hex("LV fill4 ", (uint32_t)((fill[0] << 24) | (fill[1] << 16) | (fill[2] << 8) | fill[3]));
    boot_log_hex("LV follow", (uint32_t) lvp_follow_display);
}

void lvp_probe_live(void)
{
    extern uint32_t lvp_frame_ptr_fresh(void);
    uint32_t a = lvp_frame_ptr();
    uint32_t b = lvp_frame_ptr_fresh();
    int pitch = vram_lv.pitch  ? vram_lv.pitch  : 1472;
    int lines = vram_lv.height ? vram_lv.height : 480;
    if (!a || !b || pitch < 64 || lines < 32) return;

    uint32_t s1a[16], s1b[16], s2a[16], s2b[16];
    lvp_sample(a, pitch, lines, s1a);
    lvp_sample(b, pitch, lines, s1b);
    msleep(150);
    lvp_sample(a, pitch, lines, s2a);
    lvp_sample(b, pitch, lines, s2b);

    int ma = 0, mb = 0;
    for (int i = 0; i < 16; i++)
    {
        if (s1a[i] != s2a[i]) ma++;
        if (s1b[i] != s2b[i]) mb++;
    }
    lvp_live_a = (uint32_t) ma;
    lvp_live_b = (uint32_t) mb;

    /* Switch away from the probe only when the other side is clearly alive and
     * this side clearly is not: a static scene can make both read zero, and a
     * tie must not move the pointer. */
    if (mb >= 4 && ma * 2 + 2 < mb)      lvp_use_fresh = 1;
    else if (ma >= 4 && mb * 2 + 2 < ma) lvp_use_fresh = 0;
}

uint32_t lvp_frame_ptr_auto(void)
{
    extern uint32_t lvp_frame_ptr_fresh(void);
    return lvp_use_fresh ? lvp_frame_ptr_fresh() : lvp_frame_ptr();
}

uint32_t lvp_live_score(int which)
{
    return which ? lvp_live_b : lvp_live_a;
}

/* Step 118: how many rows of the frame actually contain a picture.
 *
 * This is the offset.  `bm2lv`'s formula is right under every self-consistent
 * model - the panel scanning out the centre 720x480 of a 960x540 surface, the
 * panel scanning out all of it, the panel scanning out a full 1920x1080 frame -
 * because in each case the overlay's +120/+30 inset and the frame's scale
 * cancel.  Checked three ways in step 116 and all three agree, so the residual
 * offset the tester keeps seeing cannot be in that arithmetic.
 *
 * What is left is that the frame's *content* does not fill the frame.  LVA.PGM
 * (736 x 240, every other row of a 480-row frame) is a clean picture down to
 * row 204 and salt-and-pepper from row 205 - buffer row 408 of 480.  A picture
 * that occupies the top 85% of its buffer, displayed across the full panel,
 * means the row that belongs at BMP y sits at y * 0.85, and reading row y
 * instead reads 7-15% further down the scene: the marks land above the object,
 * which is exactly the complaint.
 *
 * So measure it instead of assuming it.  A row of picture has almost no
 * horizontal gradient; a row of unwritten memory has 15-25%.  Walk up from the
 * bottom while the rows look like garbage and the first clean row is the
 * content height.  Guarded both ways: at least 8 garbage rows and a result
 * between 60% and 98% of the frame, so a busy scene cannot talk it into a
 * wrong answer. */
static int lvp_content_h;

int lvp_content_rows(void) { return lvp_content_h; }

void lvp_measure_content(void)
{
    extern uint32_t lvp_frame_ptr_auto(void);
    uint32_t p = lvp_frame_ptr_auto();
    int pitch = vram_lv.pitch;
    int lines = vram_lv.height;
    if (!p || pitch < 64 || lines < 64) return;

    /* Step 119: a noise-immune criterion.
     *
     * Step 118 looked for rows with a high horizontal gradient, and the 23:29
     * card shows why that cannot work: on a grainy frame the whole picture
     * scores above the threshold, so the accumulated fraction never falls and
     * the function correctly refused to guess - `lv_content_h` came back 0.
     *
     * Unwritten memory and a live picture differ in a way noise cannot fake:
     * memory that nobody writes is **byte-identical between two samples**, and
     * a LiveView frame never is, not even on a static scene, because the sensor
     * grain changes every field.  So sample one signature per four rows, wait
     * 220 ms, sample again, and walk up from the bottom while the signatures
     * match.  Three static rows in a row means the band has started; the first
     * row above it that changes is the content height.
     *
     * If the bottom row is already changing there is no band and nothing is
     * written - the conservative failure, because a wrong scale is worse than
     * the default. */
    enum { MAXR = 300 };
    static uint32_t s1[MAXR], s2[MAXR];
    int n = 0;

    for (int r = 0; r < lines && n < MAXR; r += 4, n++)
    {
        const uint8_t *row = (const uint8_t *) p + (uint32_t) r * (uint32_t) pitch;
        uint32_t h = 0;
        for (int x = 0; x < 640; x += 16) h = h * 31u + row[x * 2 + 1];
        s1[n] = h;
    }

    msleep(220);

    for (int r = 0, i = 0; r < lines && i < MAXR; r += 4, i++)
    {
        const uint8_t *row = (const uint8_t *) p + (uint32_t) r * (uint32_t) pitch;
        uint32_t h = 0;
        for (int x = 0; x < 640; x += 16) h = h * 31u + row[x * 2 + 1];
        s2[i] = h;
    }

    int cut = 0, statics = 0;
    for (int i = n - 1; i > 0; i--)
    {
        if (s1[i] == s2[i]) statics++;
        else if (statics >= 3) { cut = i * 4; break; }
        else break;
    }

    /* Step 130: +8, not +16.  Two measurements bracket the answer.
     *
     * Step 123 added +16 because with sy set from the raw cut (404 of 480) the
     * zebra landed "slightly low".  Step 129 measured the opposite end on the
     * 23:50 card: the peaking marks sit +3.4 BMP rows *high* (correlation
     * against the raw frame's vertical gradient, 952 marks, a sharp peak at
     * +3 LVA rows).  Low at 0, high at 16 - so the truth is in between, and
     * half of the correction is the honest estimate.
     *
     * It also matches the mechanism: this bias is a scale error, so it is zero
     * at the top of the frame and grows towards the bottom.  +16 over-stretches
     * by 3.3%, which at BMP row 400 is 13 rows; +8 over-stretches by 1.7%, 7
     * rows - and the measured average of 3.4 sits between the two.
     *
     * 缩放 on the 功能 page still covers whatever is left, one press per 0.5%. */
    int h = cut + 8;
    if (statics >= 3 && h > lines * 60 / 100 && h < lines * 99 / 100)
    {
        lvp_content_h = h;
        boot_log_hex("LV content ", (uint32_t) h);
    }
}

static void lvp_step(void)
{
    /* Step 104: no longer gated on `lv`.
     *
     * `lv` is ML's own LiveView flag, and on this body it reads 0 while
     * LiveView is plainly up - OVL.TXT has said `lv = 0`, `lv_disp_mode = 0`,
     * `gui_state = 0` on every dump.  That one line meant this probe ran once,
     * during whatever moment `lv` happened to be 1, published a pointer, and
     * then never ran again.  `lvp_ptr` stayed frozen on one half of DIGIC 6's
     * double-buffered LV pair while Canon moved on.
     *
     * The proof is the pair of photographs from 19:41: a pure white frame and
     * a pure black frame, both reading 65% on the spotmeter and drawing the
     * same histogram - IMG_20261208_194116 and IMG_20261208_194108.  Nothing
     * that reads the live frame can produce that.
     *
     * DispVCtrl only names a frame when one exists, and lvp_plausible() still
     * rejects a pointer outside DRAM, so dropping the flag is safe: outside
     * LiveView the probe simply re-measures the playback buffer. */
    static int tick;
    if ((tick++ & 3) != 0) return;

    uint32_t base = *(volatile uint32_t *) 0xA4BC;
    if (!base)
    {
        if (lvp_state != 9) { lvp_state = 9; boot_log("LV no DispVCtrl"); }
        return;
    }

    lvp_type  = *(volatile uint32_t *)(base + 0x0C);
    lvp_ptr   = *(volatile uint32_t *)(base + 0x78);
    lvp_dma   = *(volatile uint32_t *)(base + 0x74);
    lvp_other = *(volatile uint32_t *)(base + 0x70);

    if (!lvp_plausible(lvp_ptr))
    {
        if (lvp_state != 9) { lvp_state = 9; boot_log_hex("LV ptr odd", lvp_ptr); }
        return;
    }

    /* Count the flips between the two double-buffer addresses; a still body at
     * 30 fps should show them, and zero is worth knowing. */
    if (lvp_ptr != lvp_last)
    {
        lvp_last = lvp_ptr;
        lvp_flips++;
        /* Step 104: follow the flip.  This used to be reachable only on the
         * first measurement, so vram_lv.vram kept naming a buffer Canon had
         * already left.  get_yuv422_vram() re-reads lvp_frame_ptr() on every
         * call, so the refresh here is belt and braces - but it is also what
         * keeps a caller that cached &vram_lv from going stale. */
        if (lvp_state == 1) lvp_apply_vram();
    }

    /* Step 133: THE GEOMETRY WAS BEING MEASURED ON A FRAME THAT WAS NOT THERE.
     *
     * This is the bug behind "两个模块全都变成满天星了，直方图点测光都是错误的"
     * on steps 131 and 132 - not the cached read, which step 132 reverted with
     * no effect.  The 18:21 card says it outright:
     *
     *     s130  bm2lv_sx 0x400 (1.0)  sy 0x380 (0.875)  tx 0  ty 0
     *           lv_pitch 1472  lv_height 480  content 412      -> works
     *     s132  bm2lv_sx 0x800 (2.0)  sy 0x800 (2.0)   tx 240 ty 60
     *           lv_pitch 3840  lv_height 1080 content 0        -> stars
     *
     * Same code, opposite answers on two consecutive boots.  The probe runs
     * every 200 ms from the moment ML loads, and four seconds in Canon may not
     * be scanning out frames yet; `lvp_row_score()` then compares rows of an
     * `0xAA` fill, every candidate scores zero, and the tie is broken by the
     * gap heuristic - which always says 3840, because the three display
     * buffers really are 4.17 MB apart.  That answer is then latched for the
     * rest of the session by the line below.
     *
     * Everything downstream inherits it: BM2LV_R walks off the content into
     * filler, so the zebra and peaking scan `0xAA` (stars), the histogram
     * samples filler (`hist_peak` 31 instead of 85) and the spotmeter reads
     * 66% of nothing.
     *
     * Two rules now:
     *
     *   1. never measure on a buffer that holds no picture;
     *   2. if the published pointer stops holding a picture, measure again.
     *      A geometry is a measurement, not a fact. */
    if (lvp_state == 1 && lvp_pitch)
    {
        extern uint32_t lvp_frame_ptr_fresh(void);
        uint32_t p = lvp_frame_ptr_fresh();
        int pitch = vram_lv.pitch  ? vram_lv.pitch  : lvp_pitch;
        int lines = vram_lv.height ? vram_lv.height : lvp_lines;
        if (!p || lvp_ptr_is_picture(p, pitch, lines))
            return;                       /* measured, and still valid */

        lvp_state = 0;
        boot_log_hex("LV re-meas", p);
    }

    lvp_addr = 0xA4BC + 0x78;
    ml_hook_hit(HK_LV);

    /* Rule 1.  A pitch candidate is a statement about how a picture is laid
     * out; with no picture every candidate is equally meaningless.
     *
     * Both plausible layouts are tested, because this gate runs before the
     * layout is known - testing only 1472 would refuse a frame that really is
     * 1080p, and testing only 3840 would refuse the one this body actually
     * delivers. */
    {
        uint32_t p0 = lvp_ptr | 0x40000000u;
        int f1 = lvp_filler_pm(p0, 1472,  480);
        int f2 = lvp_filler_pm(p0, 3840, 1080);
        if (f1 >= 400 && f2 >= 400)
        {
            if (lvp_state != 8) { lvp_state = 8; boot_log("LV no picture"); }
            return;
        }
        if (lvp_state == 8) lvp_state = 0;
    }

    /* The whole frame is written by Canon's own core, so the lines we are
     * about to read may be stale in ours. */
    dcache_inval_range((void *) lvp_ptr, 49 * 3840);

    int best = -1, bi = 0;
    for (int i = 0; i < LVP_CANDS; i++)
    {
        lvp_score[i] = lvp_row_score(lvp_ptr, lvp_cand_pitch[i]);
        if (best < 0 || lvp_score[i] < best) { best = lvp_score[i]; bi = i; }
    }

    /* Step 69: the row-difference score is only a cross-check.  The reliable
     * measurement is the distance between the two display buffers: on a
     * double-buffered body the two pointers in DispVCtrl (+0x78 / +0x70 or
     * +0x74) are exactly one frame apart.  Hardware gave 0x7F424000 and
     * 0x7F81E800 -> 0x3FA800 = 4171776 = 2048 * 2037, and 3840 * 1080 plus a
     * 0x6000 guard band.  Of all the candidates only 3840 yields a standard
     * video height (1086 ~ 1080); every other pitch gives a nonsensical row
     * count.  Prefer that. */
    uint32_t gap = 0;
    if (lvp_other && lvp_ptr > lvp_other) gap = lvp_ptr - lvp_other;
    else if (lvp_ptr && lvp_other > lvp_ptr) gap = lvp_other - lvp_ptr;
    if (!gap && lvp_dma && lvp_ptr > lvp_dma) gap = lvp_ptr - lvp_dma;
    else if (!gap && lvp_dma && lvp_dma > lvp_ptr) gap = lvp_dma - lvp_ptr;

    int gap_pitch = 0, gap_lines = 0, gap_i = -1;
    if (gap >= 0x100000 && gap <= 0x800000)
    {
        static const int standard_lines[] = { 480, 576, 680, 1080 };
        for (int i = 0; i < LVP_CANDS; i++)
        {
            int p = lvp_cand_pitch[i];
            int rows = (int)(gap / (uint32_t)p);
            for (unsigned k = 0; k < sizeof(standard_lines)/sizeof(standard_lines[0]); k++)
            {
                /* within 1% of a standard video height */
                int sl = standard_lines[k];
                if (rows >= sl * 99 / 100 && rows <= sl * 101 / 100)
                {
                    /* first candidate whose frame lands on a standard height */
                    if (!gap_pitch) { gap_pitch = p; gap_lines = sl; gap_i = i; }
                }
            }
        }
    }

    /* Step 133: the gap is a fact about the buffers, not about the picture.
     *
     * The three display buffers are 4.17 MB apart because they are 1080p
     * allocations, so `gap / 3840 = 1080` matches a standard height on every
     * boot and the heuristic votes for 3840 every time.  On the 18:21 card
     * that vote beat a row score that plainly preferred 1472, and the frame
     * was then read 2.6x too fast into filler.  A pitch candidate only wins if
     * its own row score is in the same league as the best one. */
    if (gap_pitch && gap_i >= 0 && best > 0 && lvp_score[gap_i] > best * 2)
    {
        boot_log_hex("LV gap drop", (uint32_t) gap_pitch);
        gap_pitch = 0;
    }

    if (gap_pitch)
    {
        lvp_pitch = gap_pitch;
        lvp_lines = gap_lines;
    }
    else
    {
        lvp_pitch = lvp_cand_pitch[bi];
        lvp_lines = (lvp_pitch >= 3840) ? 1080 : 480;
    }
    lvp_state = 1;
    lvp_apply_vram();            /* feed the official overlay pipeline */

    boot_log_hex("LV ptr   ", lvp_ptr);
    boot_log_hex("LV type  ", lvp_type);
    boot_log_hex("LV dma   ", lvp_dma);
    boot_log_hex("LV other ", lvp_other);
    boot_log_hex("LV pitch ", (uint32_t) lvp_pitch);
    boot_log_hex("LV lines ", (uint32_t) lvp_lines);
    for (int i = 0; i < LVP_CANDS; i++)
        boot_log_hex("LV score ", (uint32_t) lvp_score[i]);
}

/* A histogram of what the sensor sees, drawn from the frame the probe found.
 * This is deliberately the first consumer of the pointer: it only reads, so a
 * wrong address costs a nonsense picture instead of a corrupted buffer. */
static void lvp_draw_hist(int x, int y, int w, int h)
{
    if (!lvp_ptr || !lvp_pitch || !lvp_lines) return;

    const int pitch = lvp_pitch;
    const int lines = lvp_lines;
    const int cols  = pitch / 2;                /* YUYV: one sample per 2 bytes */

    dcache_inval_range((void *) lvp_ptr, (unsigned int) lines * (unsigned int) pitch);

    int bins[32];
    for (int i = 0; i < 32; i++) bins[i] = 0;

    int dr = lines / 24; if (dr < 1) dr = 1;
    int dc = cols  / 24; if (dc < 1) dc = 1;
    const uint8_t *y8 = (const uint8_t *) lvp_ptr;
    for (int r = 0; r < lines; r += dr)
        for (int c = 0; c < cols; c += dc)
            bins[y8[r * pitch + c * 2] >> 3]++;

    int mx = 1;
    for (int i = 0; i < 32; i++) if (bins[i] > mx) mx = bins[i];

    bmp_fill(COLOR_GRAY(8), x, y, w, h + 14);

    for (int i = 0; i < 32; i++)
    {
        int bw = (w - 4) / 32;
        int bh = bins[i] * h / mx;
        if (bh < 1) bh = 0;
        bmp_fill(i < 4 ? COLOR_GRAY(22) : COLOR_GRAY(55),
                 x + 2 + i * bw, y + 12 + h - bh, bw - 1, bh);
    }

    bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(40), COLOR_BG), x + 6, y + 1,
               "LV luma  %dx%d  pitch %d", cols, lines, pitch);
}

static uint32_t *mp_surface(void)
{
    return rgb_vram_info ? (uint32_t *) rgb_vram_info->bitmap_data : NULL;
}

static int mp_stride(void)
{
    /* A wrong stride would put a 2 MB paint across whatever follows the
     * surface, so anything that is not a plausible line length falls back to
     * the one this body uses. */
    int w = rgb_vram_info ? (int) rgb_vram_info->width : 0;
    return (w > 0 && w <= 2048) ? w : 960;
}

static int mp_alloc(void)
{
    extern void *_AllocateMemory(size_t size);

    if (mp_backup) return 1;

    /* full screen first, then two smaller bands, so a body with less room
     * still gets a menu instead of an empty screen and a log line. */
    static const int heights[3] = { MP_FULL_H, 340, 220 };
    for (int i = 0; i < 3; i++)
    {
        unsigned int bytes = (unsigned int) MP_FULL_W * heights[i] * 4;
        void *p = _AllocateMemory(bytes);
        boot_log_hex("P6 want KB", bytes / 1024);
        boot_log_hex("P6 got ptr", (unsigned int) p);
        if (p)
        {
            mp_backup = p;
            mp_sx = MP_ORIGIN_X;
            mp_sy = MP_ORIGIN_Y;
            mp_w  = MP_FULL_W;
            mp_h  = heights[i];
            return 1;
        }
    }
    boot_log("P6 no backup - menu disabled");
    return 0;
}

static int mp_save(void)
{
    /* Step 57: rgb_vram_preinit() used to be called from the key echo box when
     * the sniffer opened its gate.  That box is retired, nothing else touched
     * the pointer, and mp_surface() therefore returned NULL - which short-
     * circuited this function before mp_alloc() ever ran.  The log showed four
     * "P7 no backup - not opening" lines and not a single P6 line, and that
     * absence is what identified the short circuit rather than a rejected
     * allocation. */
    if (rgb_vram_info == NULL) rgb_vram_preinit();
    if (rgb_vram_info == NULL)
    {
        boot_log("P7 no MARV yet");
        return 0;
    }

    /* rgb_vram_preinit() trusts the Canon global; refresh_yuv_from_rgb() has
     * always checked the signature afterwards, and this path writes megabytes,
     * so check it here too before touching a single pixel. */
    if (rgb_vram_info->signature != 0x5652414D)
    {
        boot_log_hex("P7 bad MARV ", (unsigned int) rgb_vram_info->signature);
        rgb_vram_info = NULL;
        return 0;
    }

    uint32_t *s = mp_surface();
    if (!s) return 0;

    boot_log_hex("P6 surface ", (unsigned int) s);
    boot_log_hex("P6 wh      ", ((unsigned int) rgb_vram_info->width << 16) | rgb_vram_info->height);

    if (!mp_alloc())
    {
        /* Step 60: no backup buffer is not a reason to show nothing.
         *
         * MENU is taken from Canon now, so there is no Canon menu underneath
         * to preserve - the surface holds liveview or the shooting display,
         * and the worst case of drawing without a copy is that closing leaves
         * our own background in that rectangle.  mp_restore() paints the
         * region over instead of failing, so Q still closes cleanly.
         *
         * This is the line that mattered most: the menu had been refused right
         * here on every build since step 55, and "P7 no backup - not opening"
         * in the log read like a design decision rather than the reason the
         * screen stayed empty. */
        boot_log("P7 no backup - drawing anyway");
        mp_sx = MP_ORIGIN_X;
        mp_sy = MP_ORIGIN_Y;
        mp_w  = MP_FULL_W;
        mp_h  = MP_FULL_H;
        return 1;
    }

    int stride = mp_stride();
    for (int r = 0; r < mp_h; r++)
    {
        uint32_t *src = s + (mp_sy + r) * stride + mp_sx;
        /* Canon draws this surface from its own core, so the lines we are
         * about to read may be stale in our cache. */
        dcache_inval_range((void *) src, mp_w * 4);
        memcpy(mp_backup + r * mp_w, src, mp_w * 4);
    }
    return 1;
}

static int mp_restore(void)
{
    uint32_t *s = mp_surface();
    if (!s) return 0;

    int stride = mp_stride();

    if (mp_backup == NULL)
    {
        /* Step 60: nothing was saved, so closing paints the rectangle with the
         * menu's own background.  It is not Canon's pixels, but a clean band
         * reads as "menu closed" while frozen glyphs read as a crash. */
        uint32_t bg = indexed2rgb(COLOR_GRAY(3));
        for (int r = 0; r < mp_h; r++)
        {
            uint32_t *row = s + (mp_sy + r) * stride + mp_sx;
            for (int c = 0; c < mp_w; c++) row[c] = bg;
        }
        return 1;
    }

    for (int r = 0; r < mp_h; r++)
        memcpy(s + (mp_sy + r) * stride + mp_sx, mp_backup + r * mp_w, mp_w * 4);
    return 1;
}

/* bmp coordinates are offset from the surface by (+120, +30) on this body:
 * BMP_W_MINUS is -120 and BMP_H_MINUS is -30 (src/bmp.h). */
static int mp_bx(void) { return mp_sx - 120; }
static int mp_by(void) { return mp_sy - 30; }

/* Step 93: the menu speaks Chinese, and it has tabs.
 *
 * UI-DESIGN.md said "no CJK glyphs, UI text is English throughout", and that
 * was correct for as long as the menu used ML's RBF fonts - RBF is a
 * proportional Latin bitmap format with no CJK range at all.  Rather than keep
 * the constraint, tools/make_cn_font.py bakes the 120 characters this menu can
 * display into a 3.8 KB table of 16x16 1-bit cells.  No font file on the card,
 * no runtime decoding, no dependency on Canon's font resources.
 *
 * Three tabs replace the single eight-row list, because one flat list of every
 * switch and every diagnostic was the other half of the complaint: the rows
 * that matter photographically were mixed in with the rows that only matter to
 * whoever is porting the firmware. */
#include "ml-cn-font.h"

/* Vertical centring, derived from the font rather than hard-coded: a 22 px
 * glyph in a 44 px row sits at +11, and ML's 13 px small font sits at +4
 * inside the same cell.  Both were literal numbers while the cell was 16. */
#define MP_TEXT_DY      ((MP_ROW_H - ML_CN_CELL) / 2)
#define ML_CN_ASCII_DY  ((ML_CN_CELL - 13) / 2)

#define MP_TABS 5
static const char *mp_tab_name[MP_TABS] = { "拍摄", "诊断", "自省", "功能", "工具" };

#define MP_ROWS_MAX 5

/* Row names are pure CJK so they can go straight through ml_cn_draw().
 *
 * Page 1 is the only page whose rows do anything when INFO is pressed; the
 * other two are read-only.  Page 3 is the answer to "you need more
 * introspection": it shows the four counters that decide whether the overlay
 * pipeline ever reaches its draw call, which is the one question the card
 * dumps could not answer. */
static const char *mp_row_name[MP_TABS][MP_ROWS_MAX] =
{
    { "叠加显示", "斑马纹", "对焦峰值", "直方图", "伪彩" },
    { "取景框",   "按键码", "钩子",     "版本" },
    { "绘制",     "循环",   "到达",     "镜像", "缺字" },
};

/* Step 97: the fourth page has no fixed rows either - its length is the
 * control table's (thirteen) - so it carries 0 here and mp_draw() routes it
 * to mp_draw_list() instead of the fixed row loop.  Step 98's 工具 page is the
 * same shape: five rows, also owned by a table in another translation unit. */
static const int mp_row_count[MP_TABS] = { 5, 4, 5, 0, 0 };

/* Notes may mix CJK and ASCII; ml_cn_draw() falls back to FONT_SMALL for the
 * ASCII runs, which is the only place the two fonts have to agree on a
 * baseline. */
static const char *mp_row_note[MP_TABS][MP_ROWS_MAX] =
{
    {
        "总开关，关闭后所有叠加都不绘制。",
        "过曝与欠曝的条纹提示。",
        "合焦边缘高亮，需实时取景。",
        "关闭、亮度、RGB 三档循环。",
        /* Step 94: upstream's hiprio loop is `if (falsecolor_draw) ... else
         * draw_zebra_and_focus(...)`, so false colour and zebra/peaking are
         * mutually exclusive by construction.  Nothing said so on the screen,
         * and "zebra does not work" is exactly what that looks like. */
        "打开伪彩会停止斑马纹与峰值。",
    },
    {
        "实时取景帧指针与几何。",
        "最近按键的原始码。",
        "调度器与界面任务的计数。",
        "这是当前运行中的固件。",
    },
    {
        "叠加绘制被调用的次数。",
        "实时取景任务的循环次数。",
        "真正走到绘制那一行的次数。",
        "镜像为空则不画斑马纹与峰值。",
        "字库里找不到的字形个数。",
    },
};

/* Binary search over the generated table: the codepoints are sorted, so this
 * is six compares for 122 glyphs.  Returns -1 for anything not baked in. */
static int ml_cn_lookup(uint32_t cp)
{
    int lo = 0, hi = ML_CN_COUNT - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) >> 1;
        if (ml_cn_cp[mid] == cp) return mid;
        if (ml_cn_cp[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

/* Glyphs asked for but not in the table.  The generator cannot check bmp.c
 * against its STRINGS list, so this is the only thing that turns "a string
 * drifted out of sync" from an invisible blank cell into a number on the 自省
 * page.  It only ever goes up, so a non-zero value here is permanent evidence
 * that some label on this screen is incomplete. */
static uint32_t ml_cn_missing;

/* Draw a UTF-8 string at a bmp coordinate.  CJK cells are 16x16 and drawn one
 * pixel at a time into the indexed buffer; ASCII runs go through bmp_printf so
 * they keep ML's normal font metrics.  Returns the x just past the last glyph. */
static int ml_cn_draw(int x, int y, const char *s, int color)
{
    const uint8_t *p = (const uint8_t *) s;

    while (*p)
    {
        uint32_t cp;
        int n;

        if (*p < 0x80)                                  { cp = *p; n = 1; }
        else if ((p[0] & 0xE0) == 0xC0)                 { cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F); n = 2; }
        else if ((p[0] & 0xF0) == 0xE0)                 { cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3; }
        else                                            { cp = 0; n = 4; }
        p += n;

        if (cp < 0x80)
        {
            char one[2] = { (char) cp, 0 };
            bmp_printf(FONT(FONT_SMALL, color, COLOR_BG), x, y + ML_CN_ASCII_DY, "%s", one);
            x += bmp_string_width(FONT_SMALL, one);
            continue;
        }

        int g = ml_cn_lookup(cp);
        if (g < 0) { ml_cn_missing++; x += ML_CN_CELL; continue; }

        for (int r = 0; r < ML_CN_CELL; r++)
        {
            uint32_t bits = ml_cn_bits[g][r];
            if (!bits) continue;
            for (int c = 0; c < ML_CN_CELL; c++)
                if (bits & (1 << (ML_CN_CELL - 1 - c)))
                    bmp_putpixel(x + c, y + r, color);
        }
        x += ML_CN_CELL;
    }

    return x;
}

/* Width in pixels without drawing - same rules as ml_cn_draw(). */
static int ml_cn_width(const char *s)
{
    const uint8_t *p = (const uint8_t *) s;
    int w = 0;

    while (*p)
    {
        int n;
        if (*p < 0x80)                                  { n = 1; }
        else if ((p[0] & 0xE0) == 0xC0)                 { n = 2; }
        else if ((p[0] & 0xF0) == 0xE0)                 { n = 3; }
        else                                            { n = 4; }

        if (n == 1)
        {
            char one[2] = { (char) *p, 0 };
            w += bmp_string_width(FONT_SMALL, one);
        }
        else
        {
            w += ML_CN_CELL;
        }
        p += n;
    }
    return w;
}

/* Which tab is up, and which row within it.  Both are RAM only: the menu is a
 * view, not a setting, and putting them in magic.cfg would mean a card write
 * for every button press. */
static int mp_tab;
static int mp_sel;

static int mp_sel_max(void)
{
    /* Step 97: the 功能 page's length is the control table's, which lives in
     * zebra.c next to the variables it edits.  Step 98 adds a second table for
     * the 工具 page, in init.c next to the parked task. */
    if (mp_tab == 3) return bringup_ctl_count();
    if (mp_tab == 4) return bringup_tool_count();

    int n = mp_row_count[mp_tab];
    return n > 0 ? n : 1;
}


/* A row of the surface, given a bmp-coordinate y inside our region. */
static uint32_t *mp_row(int y_bmp)
{
    return mp_surface() + (mp_sy + (y_bmp - mp_by())) * mp_stride() + mp_sx;
}

static void mp_fill_words(int y_bmp, int h, uint32_t value)
{
    for (int r = 0; r < h; r++)
    {
        uint32_t *row = mp_row(y_bmp + r);
        for (int c = 0; c < mp_w; c++) row[c] = value;
    }
}

/* Step 93 layout, in bmp coordinates (the region is 720x480 at 0,0):
 *
 *      10 ..  40   title, build tag right-aligned
 *      56 ..  78   tab strip - 16 px glyphs, 2 px yellow underline
 *      84          divider
 *      96 .. 316   five rows at 44 px pitch
 *     320          divider
 *     332 .. 404   note band, up to four lines
 *     428          divider
 *     440          footer
 *
 * 44 px is not a density choice.  UI-DESIGN.md fixes the row pitch at 44 and
 * step 92 broke it to 36 only to squeeze eight rows into one page.  With tabs
 * no page holds more than five, so the spec number comes back. */
#define MP_ROW0   92
#define MP_ROW_H  44
#define MP_TAB_Y  48

#ifdef ML_BUILD_TAG
#define MP_VERSION_TEXT ML_BUILD_TAG_FULL
#else
#define MP_VERSION_TEXT "ML 5DS"
#endif

/* One right-aligned value cell.  The value is never boxed (UI-DESIGN.md rule
 * 4) and numbers line up down the column, so two readings can be compared
 * without being read. */
/* Step 108: stop guessing, learn the four codes from the body.
 *
 * Steps 100, 102 and 107 each proposed a mapping for the 5DS navigator and each
 * was wrong in a different way - quadrants, then 0x36..0x3d cardinals, then four
 * press/release pairs read off KEYS.TXT.  The 20:31 report killed the third one
 * too: "按下摇杆触发右键" - clicking the stick centre sends 0x40, so 0x40 is the
 * centre button, not RIGHT.
 *
 * Four guesses is enough.  These four config values are the mapping, and SET on
 * the 诊断 page walks the user through filling them in.  Step 109 changed the
 * capture rule from "250 ms after the last capture" to "500 ms of complete
 * quiet", because one movement of this navigator emits a burst of codes and the
 * tail of the burst was being taken for the next two directions.
 *
 * The values go through the normal CONFIG_INT path, so they land in MAGIC.CFG
 * and survive a power cycle. */
static CONFIG_INT( "keys.up",    mp_key_up,    0x38 );
static CONFIG_INT( "keys.down",  mp_key_down,  0x3a );
static CONFIG_INT( "keys.left",  mp_key_left,  0x3c );
static CONFIG_INT( "keys.right", mp_key_right, 0x40 );

static int mp_learn_step;       /* 0 = off, 1..4 = waiting for up/down/left/right */
static int mp_learn_last_ms;
static int mp_learn_ready;      /* next event is a direction press */
static int mp_learn_last_capture_ms;
static int mp_learn_saved[4];   /* values before learning, restored on abort */

int mp_key_learn_step(void) { return mp_learn_step; }

void mp_key_learn_start(void)
{
    extern int get_ms_clock(void);
    mp_learn_step = 1;
    mp_learn_ready = 1;
    mp_learn_last_ms = get_ms_clock() - 1000;
    mp_learn_last_capture_ms = get_ms_clock();
    mp_learn_saved[0] = mp_key_up;
    mp_learn_saved[1] = mp_key_down;
    mp_learn_saved[2] = mp_key_left;
    mp_learn_saved[3] = mp_key_right;
}

static void mp_draw_value(int tab, int row, int bx, int bw, int ry, int sel)
{
    char num[40];
    const char *txt = 0;
    int color = sel ? COLOR_YELLOW : COLOR_GRAY(45);

    num[0] = 0;

    if (tab == 0)
    {
        if      (row == 0) txt = bringup_get_gdraw()   ? "开" : "关";
        else if (row == 1) txt = bringup_get_zebra()   ? "开" : "关";
        else if (row == 2) txt = bringup_get_peaking() ? "开" : "关";
        else if (row == 3) txt = (hist_draw == 2) ? "RGB" : (hist_draw ? "亮度" : "关");
        else               txt = falsecolor_draw ? "开" : "关";
    }
    else if (tab == 1)
    {
        if      (row == 0) txt = lvp_ptr ? "有" : "无";
        else if (row == 1)
        {
            /* Step 108: while learning, this row is the prompt. */
            extern int mp_key_learn_step(void);
            extern void bringup_key_ring(char *, int);
            int step = mp_key_learn_step();
            if (step)
                txt = (step == 1) ? "按 上" : (step == 2) ? "按 下" :
                      (step == 3) ? "按 左" : "按 右";
            else
                bringup_key_ring(num, sizeof(num));
        }
        else if (row == 2) snprintf(num, sizeof(num), "%d", ml_hook_task_count());
        else               txt = MP_VERSION_TEXT;
    }
    else
    {
        if      (row == 0) snprintf(num, sizeof(num), "%u", (unsigned) ovl_draw_call);
        else if (row == 1) snprintf(num, sizeof(num), "%u", (unsigned) ovl_loop_iter);
        else if (row == 2) snprintf(num, sizeof(num), "%u", (unsigned) ovl_reached_draw);
        /* Step 95: the mirror address replaced the bvram_null count here.
         * bvram_null has been 0 on every dump - bmp_vram_real() always
         * resolved - while the mirror was NULL on every build because
         * features.h skipped its allocation.  "有"/"无" is the one bit that
         * decides whether zebra, peaking and false colour can draw at all,
         * so it earns the row. */
        else if (row == 3) txt = get_bvram_mirror() ? "有" : "无";
        else               snprintf(num, sizeof(num), "%u", (unsigned) ml_cn_missing);
    }

    const char *s = txt ? txt : num;
    if (!s || !s[0]) return;

    int x = bx + bw - 40 - ml_cn_width(s);
    if ((unsigned char) s[0] < 0x80)
        bmp_printf(FONT(FONT_SMALL, color, COLOR_BG), x, ry + MP_TEXT_DY + ML_CN_ASCII_DY, "%s", s);
    else
        ml_cn_draw(x, ry + MP_TEXT_DY, s, color);
}

/* Mixed ASCII/CJK text: a row label is Chinese, a value can be either
 * ("开", "RGB", "12.3/45.6"). */
static void mp_text(int x, int y, const char * s, int color)
{
    if (!s || !s[0]) return;
    if ((unsigned char) s[0] >= 0x80)
        ml_cn_draw(x, y, s, color);
    else
        bmp_printf(FONT(FONT_SMALL, color, COLOR_BG), x, y + ML_CN_ASCII_DY, "%s", s);
}

/* =====================================================================
 * STEP 97 - the 功能 tab: thirteen rows, every one of them a real setting.
 *
 * Step 96 put a read-only browser of upstream's menu tree on this page.  It
 * answered "what does ML have" - sixteen menus, fifty-nine entries - and not
 * "make the zebras appear", because the only place to switch an overlay on was
 * a menu this port does not route to.  So the page becomes a control panel:
 * one int32 per row, all of them read by a draw path that already runs, and
 * the navigator keys edit them directly.
 *
 * The table itself is in zebra.c (bringup_ctl_*) for the same reason
 * bringup_set_peaking() is: most of these variables are `static CONFIG_INT`
 * there, so no other translation unit can see them.  bmp.c only asks for a
 * count, a label, a value string and "step this one".
 *
 * Nothing here touches Canon.  A row is a RAM write into an ML configuration
 * variable followed by the same bringup_config_dirty handshake the two old
 * switches used - the parked task turns that into one config_save() on the
 * card.  The two action rows (保存 / 测速) only set a flag for that same task,
 * so no key press ever opens a file.
 * ===================================================================== */

#define MP_CTL_ROWS 5
static int mp_ctl_scroll;

/* Step 98: two pages, one renderer.  which == 0 is 功能 (bringup_ctl_*, the
 * overlay switches in zebra.c), which == 1 is 工具 (bringup_tool_*, the
 * intervalometer and the two self-tests).  A second copy of the renderer with
 * two names changed is how two pages drift apart. */
static int ctl_count(int which)
{
    return which ? bringup_tool_count() : bringup_ctl_count();
}

static const char * ctl_label(int which, int i)
{
    return which ? bringup_tool_label(i) : bringup_ctl_label(i);
}

static void ctl_value(int which, int i, char * out, int n)
{
    if (which) bringup_tool_value(i, out, n);
    else       bringup_ctl_value(i, out, n);
}

static int ctl_step(int which, int i, int dir)
{
    return which ? bringup_tool_step(i, dir) : bringup_ctl_step_value(i, dir);
}

static void mp_draw_list(int which, int bx, int by, int bw)
{
    int row0 = by + MP_ROW0;
    int n    = ctl_count(which);
    int sel  = mp_sel;

    if (sel >= n) sel = n - 1;
    if (sel < 0)  sel = 0;

    /* Thirteen rows into five is the normal case, not an edge case. */
    if (sel < mp_ctl_scroll) mp_ctl_scroll = sel;
    if (sel >= mp_ctl_scroll + MP_CTL_ROWS) mp_ctl_scroll = sel - MP_CTL_ROWS + 1;
    if (mp_ctl_scroll < 0) mp_ctl_scroll = 0;

    for (int i = 0; i < MP_CTL_ROWS; i++)
    {
        int idx = mp_ctl_scroll + i;
        if (idx >= n) break;

        int ry = row0 + i * MP_ROW_H;
        int is_sel = (idx == sel);

        if (is_sel)
        {
            mp_fill_words(ry - 2, MP_ROW_H - 2, indexed2rgb(COLOR_GRAY(9)));
            bmp_draw_rect(COLOR_YELLOW, bx + 12, ry + MP_TEXT_DY - 2, 3, ML_CN_CELL + 4);
        }

        ml_cn_draw(bx + 30, ry + MP_TEXT_DY, ctl_label(which, idx),
                   is_sel ? COLOR_WHITE : COLOR_GRAY(50));

        {
            char val[40];
            ctl_value(which, idx, val, sizeof(val));
            if (val[0])
            {
                int color = is_sel ? COLOR_YELLOW : COLOR_GRAY(45);
                int x = bx + bw - 40 - ml_cn_width(val);
                mp_text(x, ry + MP_TEXT_DY, val, color);
            }
        }

        if (i < MP_CTL_ROWS - 1 && idx + 1 < n)
            bmp_fill(COLOR_GRAY(11), bx, ry + MP_ROW_H - 2, bw, 1);
    }

    /* Note band: the two numbers that say whether the pipeline is actually
     * painting, then the card benchmark.  Both are the things a card dump used
     * to be pulled for, now readable while pointing the camera.
     *
     * Step 98: the 工具 page shows the other half of the same idea - what the
     * body knows about itself (battery, free space) and what the intervalometer
     * is doing.  All four are plain struct reads; none of them opens a card. */
    {
        int note_y = by + mp_h - 132;
        bmp_fill(COLOR_GRAY(12), bx, note_y - 12, bw, 1);

        if (which == 0)
        {
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                       "zebra words %u   buf %x   mirror %x",
                       (unsigned) ovl_zebra_words, (unsigned) ovl_zebra_buf,
                       (unsigned)(uintptr_t) get_bvram_mirror());

            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 18,
                       "sd  wr %d.%d/%d.%d  rd %d.%d/%d.%d  %s",
                       sd_bench_wr_x10 / 10, sd_bench_wr_x10 % 10,
                       sd_bench_wr_lo_x10 / 10, sd_bench_wr_lo_x10 % 10,
                       sd_bench_rd_x10 / 10, sd_bench_rd_x10 % 10,
                       sd_bench_rd_lo_x10 / 10, sd_bench_rd_lo_x10 % 10,
                       sd_bench_state == 1 ? "running" :
                       sd_bench_state == 2 ? "done" : "not run");
        }
        else
        {
            int fsp  = bringup_free_space_mb();

            if (fsp >= 0)
                bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                           "card free %d.%d GB", fsp / 1024, (fsp % 1024) * 10 / 1024);
            else
                bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                           "card free --");

            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 18,
                       "selftest %u frames   last shot %s",
                       (unsigned) bringup_selftest_frames(),
                       shot_state == 1 ? "done" : shot_state == -1 ? "fail" : "none");
        }
    }
}

static void mp_draw(void)
{
    uint32_t *s = mp_surface();
    if (!s) return;

    /* Step 109: one sanity pass over the learned navigator codes.
     *
     * The 20:46 learning run recorded three codes from one press, so MAGIC.CFG
     * may now hold a table that is neither the default nor correct.  A table
     * with a zero or two equal entries is certainly broken; put the defaults
     * back and let the user re-learn.  A table that is merely wrong but
     * plausible cannot be detected here - re-learning is the fix for that. */
    {
        static int checked;
        if (!checked)
        {
            extern int bringup_config_dirty;
            checked = 1;
            if (!mp_key_up || !mp_key_down || !mp_key_left || !mp_key_right ||
                mp_key_up == mp_key_down || mp_key_up == mp_key_left ||
                mp_key_up == mp_key_right || mp_key_down == mp_key_left ||
                mp_key_down == mp_key_right || mp_key_left == mp_key_right)
            {
                mp_key_up = 0x38; mp_key_down = 0x3a;
                mp_key_left = 0x3c; mp_key_right = 0x40;
                bringup_config_dirty = 1;
            }
        }
    }

    int bx = mp_bx(), by = mp_by(), bw = mp_w, bh = mp_h;

    /* Step 59: clear our glyphs before painting new ones.
     *
     * refresh_yuv_from_rgb() converts the *indexed* buffer into the surface on
     * every call and only skips pixels that are transparent, so a glyph left
     * over from the previous frame is drawn again, on top of the new text.
     * That is exactly what the photograph showed: the note line of the
     * previous frame ("...pixel for pixel") sitting inside the note line of
     * this one, which reads as text running off the screen.  The surface is
     * repainted below anyway; this clears ML's intentions, not Canon's pixels. */
    bmp_fill(COLOR_TRANSPARENT_BLACK, bx, by, bw, bh);

    /* The background goes straight into the surface rather than through
     * bmp_fill(): that one clamps a pixel short of the right and bottom edges,
     * and a one-pixel sliver of Canon's menu along the edge reads as a bug.
     * Text still goes through bmp_printf(), and every non-transparent pixel it
     * writes is converted on top of this in refresh_yuv_from_rgb(). */
    mp_fill_words(by, bh, indexed2rgb(COLOR_GRAY(3)));

    /* Title.  The build tag is on the screen from now on, not only in B2.TXT:
     * every hardware report in this project has needed "which binary is this"
     * and the card was the only place to answer it. */
    bmp_printf(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BG), bx + 26, by + 12, "ML 5DS");
    {
        int vw = bmp_string_width(FONT_SMALL, MP_VERSION_TEXT);
        bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(44), COLOR_BG),
                   bx + bw - 26 - vw, by + 22, "%s", MP_VERSION_TEXT);
    }

    /* Tab strip.  Only the selected tab is white and only it carries the
     * underline - UI-DESIGN.md rule 1: hierarchy is greyscale, and the one
     * accent colour marks position, not content. */
    {
        int tx = bx + 26;
        for (int t = 0; t < MP_TABS; t++)
        {
            int tw = ml_cn_width(mp_tab_name[t]);
            ml_cn_draw(tx, by + MP_TAB_Y, mp_tab_name[t],
                       t == mp_tab ? COLOR_WHITE : COLOR_GRAY(38));
            if (t == mp_tab)
                bmp_draw_rect(COLOR_YELLOW, tx, by + MP_TAB_Y + ML_CN_CELL + 4, tw, 2);
            tx += tw + 30;
        }
    }
    bmp_fill(COLOR_GRAY(12), bx, by + MP_TAB_Y + ML_CN_CELL + 12, bw, 1);

    /* Step 97: the 功能 page is a control panel, not five fixed rows - it
     * renders its own rows and its own note band, so it leaves here and
     * rejoins at the footer.  Step 98's 工具 page does the same through the
     * same renderer. */
    if (mp_tab >= 3)
    {
        mp_draw_list(mp_tab - 3, bx, by, bw);
        goto footer;
    }

    /* Rows.  Only the rows this page actually has are drawn and only they are
     * selectable, so a page with four rows cannot be walked onto a fifth. */
    {
    int row0 = by + MP_ROW0;
    int rows = mp_row_count[mp_tab];
    for (int i = 0; i < rows; i++)
    {
        int ry = row0 + i * MP_ROW_H;
        int sel = (i == mp_sel);

        if (sel)
        {
            mp_fill_words(ry - 2, MP_ROW_H - 2, indexed2rgb(COLOR_GRAY(9)));
            bmp_draw_rect(COLOR_YELLOW, bx + 12, ry + MP_TEXT_DY - 2, 3, ML_CN_CELL + 4);
        }

        ml_cn_draw(bx + 30, ry + MP_TEXT_DY, mp_row_name[mp_tab][i],
                   sel ? COLOR_WHITE : COLOR_GRAY(50));

        mp_draw_value(mp_tab, i, bx, bw, ry, sel);

        if (i < rows - 1)
            bmp_fill(COLOR_GRAY(11), bx, ry + MP_ROW_H - 2, bw, 1);
    }
    }

    /* Note band.  The 诊断 page prints raw numbers here rather than prose:
     * those are the lines a card dump used to be pulled for.  The band is
     * anchored to the footer, not to the last row, so a three-row page and a
     * five-row page both end flush - otherwise the 自省 page leaves 90 px of
     * dead surface between the note and the foot line. */
    {
        int note_y = by + bh - 132;
        bmp_fill(COLOR_GRAY(12), bx, note_y - 12, bw, 1);

        if (mp_tab == 1 && mp_sel == 0)
        {
            if (lvp_state != 1)
                bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                           "waiting for DispVCtrl +0x78 to name a frame");
            else
                bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                           "ptr %x   %d lines   pitch %d   flips %d   type %d",
                           (unsigned int) lvp_ptr, lvp_lines, lvp_pitch,
                           lvp_flips, (int) lvp_type);
        }
        else if (mp_tab == 1 && mp_sel == 2)
        {
            /* The hook layer on one screen.  A zero next to "ovr" or "named" is
             * the signature of a hook that was installed and matched nothing,
             * which is the failure this port kept hitting. */
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                       "tasks %d  switches %d  by addr %d  by name %d",
                       ml_hook_task_count(), (int) ml_hook_task_switches(),
                       (int) ml_hook_get(HK_OVERRIDE), (int) ml_hook_get(HK_NAMED));
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 18,
                       "gui %d  keys %d  props %d  lv %d",
                       (int) ml_hook_get(HK_GUI_EVT), (int) ml_hook_get(HK_GUI_KEY),
                       (int) ml_hook_get(HK_PROP), (int) ml_hook_get(HK_LV));
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 36,
                       "state %d  guimode %d  disp %d  lv %d",
                       (int) gui_state, (int) CURRENT_GUI_MODE,
                       (int) DISPLAY_IS_ON, (int) lv);
        }
        else if (mp_tab == 2)
        {
            /* Step 93: the overlay pipeline, the way OVL.TXT reads it but
             * live.  "到达" climbing while "绘制" stays at zero means the
             * draw branch is entered and the gate inside it is shut; both
             * frozen means the loop is not iterating at all. */
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y,
                       "draw %u  loop %u  reached %u  bvram %u  miss %u",
                       (unsigned) ovl_draw_call, (unsigned) ovl_loop_iter,
                       (unsigned) ovl_reached_draw, (unsigned) ovl_bvram_null,
                       (unsigned) ml_cn_missing);
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 18,
                       "gdraw %d  zebra %d  peak %d  hist %d  fc %d  lv %d",
                       bringup_get_gdraw(), bringup_get_zebra(),
                       bringup_get_peaking(), hist_draw, falsecolor_draw, (int) lv);
            /* Step 97: the pair that separates "it drew" from "it showed".
             * words = 0 means the luma test never fired; words climbing while
             * the screen stays clean means the pixels went to a buffer nobody
             * composites - and buf names which buffer that was. */
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 36,
                       "zwords %u  zbuf %x  zd %u  gdin %x",
                       (unsigned) ovl_zebra_words, (unsigned) ovl_zebra_buf,
                       (unsigned) ovl_zd_ok, bringup_gdraw_inputs());
            /* Step 100: threshold vs luma range, then peaking's own three.
             *   hi/lo   the zlh/zll the loop compared against
             *   cs      0 = luma reader, 1 = RGB clipping - the two branches
             *           paint from completely different tests
             *   lv      darkest-brightest luma the loop actually walked
             *   pk      painted / cleared-the-threshold
             *   t       the adaptive peaking threshold
             *   a       non-zero = dirty-pixel malloc failed (1 or 2)
             * zwords 0 with hi under lv means the loop is reading the wrong
             * buffer; hi over lv means the frame has nothing that bright and
             * 上限 on the 功能 page is the knob.  pk 0 with a 0 means the
             * Laplacian found nothing; pk 0 with pk-over-threshold high means
             * the occupancy guards turned every hit away. */
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 54,
                       "hi%u lo%u cs%u lv%u-%u  pk%u/%u t%u a%u",
                       (unsigned) ovl_zebra_hi, (unsigned) ovl_zebra_lo,
                       (unsigned) ovl_zebra_cs,
                       (unsigned) ovl_zebra_lvmin, (unsigned) ovl_zebra_lvmax,
                       (unsigned) ovl_peak_words, (unsigned) ovl_peak_nover,
                       (unsigned) ovl_peak_thr, (unsigned) ovl_peak_alloc);
            /* Step 102: the occupancy guards, one pass.
             *   n     pixels walked
             *   r     reached the luma test
             *   g1/g2 the two "already non-zero" tests (now counting only)
             *   g3    refused because the mirror had bit 7 set (cropmarks)
             *   bp/mp the first overlay / mirror word of the pass
             * r == n and zwords still 0 means the threshold is the story.
             * g3 == n means cropmarks own the frame.  g1 == n with bp != 0
             * means the indexed layer is carrying the picture, not just the
             * overlays. */
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(45), COLOR_BG), bx + 26, note_y + 72,
                       "n%u r%u g%u/%u/%u bp%x mp%x pgm%u",
                       (unsigned) ovl_zg_total, (unsigned) ovl_zg_ran,
                       (unsigned) ovl_zg_g1, (unsigned) ovl_zg_g2, (unsigned) ovl_zg_g3,
                       (unsigned) ovl_zg_bp0, (unsigned) ovl_zg_mp0,
                       (unsigned) ovl_peak_gm);
        }
        else
        {
            ml_cn_draw(bx + 26, note_y, mp_row_note[mp_tab][mp_sel], COLOR_GRAY(45));
        }
    }

footer:
    int foot_y = by + bh - 40;
    bmp_fill(COLOR_GRAY(12), bx, foot_y - 12, bw, 1);
    if (mp_tab >= 3)
        bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(40), COLOR_BG), bx + 26, foot_y,
                   "U/D row  SET +  TRASH -  L/R page");
    else
        bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(40), COLOR_BG), bx + 26, foot_y,
                   "L/R page   U/D row   SET confirm   INFO gdraw");
    bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(30), COLOR_BG), bx + bw - 150, foot_y,
               "0x%x", mp_last_key);

    {
        static const int pts[4][2] = { {6, 6}, {6, -8}, {-8, 6}, {-8, -8} };
        mp_probe_n = 4;
        for (int i = 0; i < 4; i++)
        {
            int rr = pts[i][0] >= 0 ? pts[i][0] : bh + pts[i][0];
            int cc = pts[i][1] >= 0 ? pts[i][1] : bw + pts[i][1];
            mp_probe[i][0] = rr;
            mp_probe[i][1] = cc;
            mp_probe[i][2] = s[(mp_sy + rr) * mp_stride() + mp_sx + cc];
        }
    }

    ml_refresh_display_needed = 1;
    refresh_yuv_from_rgb();     /* text -> surface, then present */
}

/* Called from the redraw task while the menu is open: if Canon has painted
 * over us, draw the whole screen again (mp_draw presents as part of drawing).
 * Returns 1 when it redrew. */
int bringup_menu_keepalive(void)
{
    uint32_t *s = mp_surface();
    if (!mp_on || !s || !mp_probe_n) return 0;

    int stride = mp_stride();
    for (int i = 0; i < mp_probe_n; i++)
    {
        uint32_t *p = s + (mp_sy + mp_probe[i][0]) * stride + mp_sx + mp_probe[i][1];
        dcache_inval_range((void *) p, 4);
        if (*p != (uint32_t) mp_probe[i][2])
        {
            mp_draw();
            return 1;
        }
    }
    return 0;
}

static int mp_restore_ok;

static void mp_open(void)
{
    if (!mp_save())
    {
        boot_log("P7 no backup - not opening");
        return;
    }

    mp_on = 1;
    mp_sel = 0;
    mp_restore_ok = 0;
    osd_present_keepalive = 1;
    osd_present_keepalive_fast = 1;   /* Canon repaints its own menu underneath */

    boot_log_hex("P7 open h  ", mp_h);
    mp_draw();
}

static void mp_close(void)
{
    if (!mp_on) return;

    mp_on = 0;
    osd_present_keepalive_fast = 0;
    osd_present_keepalive = 0;      /* nothing of ours is on screen any more */

    /* Step 56: this is the half that was missing.  restore() puts Canon's
     * pixels back, but our menu glyphs are still sitting in the indexed buffer
     * and refresh_yuv_from_rgb() converts that buffer on every call - so the
     * text returned immediately after every close.
     *
     * Step 115: clear the whole layer, not just the panel rectangle.
     *
     * The 22:49 OVL.PGM has a full-width, opaque, WHITE band across the top 34
     * BMP rows with black and yellow glyphs inside it - leftovers from a menu
     * session that the panel-rectangle clear never reached, because the header
     * and the two probe lines are drawn above and outside mp_by()/mp_h.  An
     * 8-bit palette overlay has no alpha for "mostly gone": index 1 is opaque
     * white, so the band is composited over the live picture.  One full-layer
     * fill per close is 345600 bytes and happens once, which is cheap next to
     * what it was costing to look at. */
    bmp_fill(COLOR_TRANSPARENT_BLACK, 0, 0, 720, 480);

    mp_restore_ok = mp_restore();
    boot_log_hex("P7 restored ", mp_restore_ok);

    ml_refresh_display_needed = 0;
    if (mp_restore_ok) osd_present();     /* pixels are already correct */
    else               refresh_yuv_from_rgb();
}

/* Returns 1 when the key was consumed by the panel.  Nothing is taken away
 * from Canon - the event ring is only sampled - so Canon still sees every
 * press.  On this body that means MENU opens Canon's menu as well, which is
 * exactly why the menu is a full screen: it covers that menu completely
 * instead of sitting on top of it and making both unreadable. */
/* Step 64: every button code the GUI task hands us, kept in RAM.
 *
 * The menu can only show the last key while it is open, and the interesting
 * case is precisely the one where it is closed: is 0xD really the erase key on
 * this body, and does gui_state move at all?  Writing to the card from
 * gmt_hook_0 would be an SD transaction inside the GUI task, so the hook only
 * appends here and the dump happens later from ML's own task, the same rule
 * the task dispatch hook follows (see tdh_dump() in init.c). */
#define PKB_MAX 8
static volatile unsigned int pkb_codes[PKB_MAX];
static volatile int pkb_n;      /* how many entries are valid (<= PKB_MAX) */
static volatile int pkb_pos;    /* next slot to write */
static volatile unsigned int pkb_total;

/* Step 104: every distinct code, with a count.
 *
 * The rolling display turned out to be unreadable on the body - "按键码一直在
 * 滚动" - because either the navigator auto-repeats or something is injecting
 * events, and either way the window never settles long enough to read.  A
 * table of distinct codes with counts answers the same question offline and
 * also shows the injection, if there is one: a code sitting at 900 counts
 * while the tester pressed nothing is a stream, not a button. */
#define PKB_UNIQ 16
static volatile unsigned int pkb_uniq_code[PKB_UNIQ];
static volatile unsigned int pkb_uniq_count[PKB_UNIQ];
static volatile int pkb_uniq_n;

/* Step 103: the ring is rolling now.
 *
 * Step 64 kept the FIRST 24 codes after boot, which is useless for the
 * question that is actually open: "which code does the down key send?"  By
 * the time the tester reaches the 诊断 page the first 24 slots are long gone.
 * Keeping the LAST eight means one press of up, down, left and right fills the
 * window with exactly the four codes plus their releases, readable on the rear
 * screen without pulling the card. */
void bringup_menu_key_note(unsigned int key)
{
    /* framing bytes, not buttons - and releases are implied by the press */
    if (key == 0x54 || key == 0x11 || key == 0x0F || key == 0x6A || key == 0x05) return;

    pkb_codes[pkb_pos] = key;
    pkb_pos = (pkb_pos + 1) % PKB_MAX;
    if (pkb_n < PKB_MAX) pkb_n++;
    pkb_total++;

    for (int i = 0; i < pkb_uniq_n; i++)
    {
        if (pkb_uniq_code[i] == key) { pkb_uniq_count[i]++; return; }
    }
    if (pkb_uniq_n < PKB_UNIQ)
    {
        pkb_uniq_code[pkb_uniq_n] = key;
        pkb_uniq_count[pkb_uniq_n] = 1;
        pkb_uniq_n++;
    }
}

/* Written from the parked task, never from the GUI hook.  Skips the card write
 * when nothing new arrived, so the park tick does not hammer the SD card. */
/* Step 106: hand-rolled formatting.
 *
 * The 20:13 KEYS.TXT read "total = u" and "0x37 = u".  ML is built with
 * -fno-builtin-printf and links its own formatter, which does not implement
 * `%u` (or the `%02x` zero padding) - so every count came out as the literal
 * letter.  The codes survived, the counts did not, and the counts are exactly
 * what separates "four directions pressed once each" from "something is
 * injecting events".  So print the numbers myself. */
static int mp_put_dec(char *p, unsigned v)
{
    char tmp[12];
    int n = 0;
    do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; i++) p[i] = tmp[n - 1 - i];
    return n;
}

static int mp_put_hex2(char *p, unsigned v)
{
    static const char hx[] = "0123456789abcdef";
    p[0] = hx[(v >> 4) & 0xF];
    p[1] = hx[v & 0xF];
    return 2;
}

int bringup_keys_dump(void)
{
    static unsigned int last_total;
    if (pkb_total == last_total) return 0;
    last_total = pkb_total;

    char buf[512];
    int len = 0;

    #define PKB_APPEND(s) do { const char *_s = (s); while (*_s && len < (int)sizeof(buf)-1) buf[len++] = *_s++; } while (0)

    PKB_APPEND("total = ");
    len += mp_put_dec(buf + len, pkb_total);
    PKB_APPEND("\ndistinct = ");
    len += mp_put_dec(buf + len, (unsigned) pkb_uniq_n);
    PKB_APPEND("\n");

    for (int i = 0; i < pkb_uniq_n && len < (int)sizeof(buf) - 24; i++)
    {
        PKB_APPEND("0x");
        len += mp_put_hex2(buf + len, pkb_uniq_code[i]);
        PKB_APPEND(" = ");
        len += mp_put_dec(buf + len, pkb_uniq_count[i]);
        PKB_APPEND("\n");
    }
    #undef PKB_APPEND

    for (int i = 0; i < 4; i++)
        if (FIO_RemoveFile("KEYS.TXT") != 0) break;
    FILE *f = FIO_CreateFile("KEYS.TXT");
    if (!f) return 0;
    FIO_WriteFile(f, buf, len);
    FIO_CloseFile(f);
    return 1;
}

/* The last `n` codes, oldest first, as "0x36 0x37 ...".  Safe to call from the
 * draw path: it only reads the ring. */
void bringup_key_ring(char *out, int size)
{
    int len = 0;
    out[0] = 0;
    if (size < 8) return;

    for (int i = 0; i < pkb_n; i++)
    {
        int idx = (pkb_pos - pkb_n + i + PKB_MAX * 2) % PKB_MAX;
        int w = snprintf(out + len, size - len, "%s0x%x", i ? " " : "", pkb_codes[idx]);
        if (w < 0 || len + w >= size - 6) break;
        len += w;
    }
}

/* Step 106: screenshot the two things that matter, at a size the card can hold.
 *
 * take_screenshot() from screenshot.c wants malloc(720*480*3) = 1 MB and this
 * body reports 452 KB free, so it would fail at the first allocation.  What we
 * actually need to see is not a pretty picture but *whether the pixels are
 * there*, so dump two decimated 360x240 PGM files instead - 86 KB each, one
 * malloc, one FIO_WriteFile:
 *
 *   ML/OVL.PGM   the indexed overlay layer: what zebra and peaking painted
 *   ML/LUMA.PGM  the luma byte the zebra compares, read the same way it reads
 *
 * With those two on the card the question "is the zebra drawing into a buffer
 * nobody composites" stops being a matter of opinion.  Runs from the parked
 * task only; requested by SET on the 诊断 page. */
volatile int mp_dump_request;

static int mp_pgm_write(const char *name, const uint8_t *src, int w, int h,
                        int src_pitch, int src_stride, int src_x0, int src_y0,
                        int step_x, int step_y)
{
    const int W = 360, H = 240;
    (void) w; (void) h;

    uint8_t *buf = malloc(W * H + 16);
    if (!buf) return 0;

    char hdr[32];
    int n = snprintf(hdr, sizeof(hdr), "P5\n360 240\n255\n");
    for (int i = 0; i < n; i++) buf[i] = (uint8_t) hdr[i];

    uint8_t *out = buf + n;
    for (int y = 0; y < H; y++)
    {
        const uint8_t *row = src + (src_y0 + y * step_y) * src_pitch + src_x0;
        for (int x = 0; x < W; x++)
            out[y * W + x] = row[x * step_x];
    }

    for (int i = 0; i < 4; i++)
        if (FIO_RemoveFile(name) != 0) break;

    FILE *f = FIO_CreateFile(name);
    if (f)
    {
        FIO_WriteFile(f, buf, n + W * H);
        FIO_CloseFile(f);
    }
    free(buf);
    return f ? 1 : 0;
}

int bringup_dump_luma(const char *name)
{
    struct vram_info *vi = get_yuv422_vram();
    if (!vi || !vi->vram || !vi->pitch) return 0;

    /* The zebra reads Y at byte offset BM2LV_R(y) + BM2LV_X(x)*2 + 1 - the
     * second byte of the 32-bit word, which is Y1.  Sample the same way, so
     * LUMA.PGM and the zebra's own lvmax cannot disagree. */
    const int W = 360, H = 240;
    uint8_t *buf = malloc(W * H + 16);
    if (!buf) return 0;

    char hdr[32];
    int n = snprintf(hdr, sizeof(hdr), "P5\n360 240\n255\n");
    for (int i = 0; i < n; i++) buf[i] = (uint8_t) hdr[i];

    uint8_t *lv = (uint8_t *) vi->vram;
    uint8_t *out = buf + n;
    for (int y = 0; y < H; y++)
    {
        for (int x = 0; x < W; x++)
        {
            int off = BM2LV_R(y * 2) + BM2LV_X(x * 2) * 2 + 1;
            out[y * W + x] = lv[off];
        }
    }

    for (int i = 0; i < 4; i++)
        if (FIO_RemoveFile(name) != 0) break;
    FILE *f = FIO_CreateFile(name);
    if (f)
    {
        FIO_WriteFile(f, buf, n + W * H);
        FIO_CloseFile(f);
    }
    free(buf);
    return f ? 1 : 0;
}

/* Step 114: dump a 422 frame at native width, one byte per pixel, Y1 only.
 *
 * The 360x240 decimation hides exactly the thing that is in question: what the
 * edges of the frame look like.  Two full-width dumps - one per candidate
 * pointer - cost 176 KB each and settle the layout question by eye: which one
 * is a complete picture, where the picture ends, and whether the bottom band is
 * real content or uninitialised memory.
 *
 * Rows are taken two at a time (480 -> 240) so that the allocation fits in the
 * ~450 KB this body reports free; a row boundary is not what is being measured.
 *
 * Step 127: and a 1080p frame is 1920 pixels wide, which the old `w > 1024`
 * guard rejected outright - so LVA.PGM and LVB.PGM, the two dumps every layout
 * argument of steps 114-126 was supposed to be settled by, were never written
 * once.  A silent refusal in a diagnostic is worse than no diagnostic.  Wide
 * frames are decimated by two horizontally now (1920 -> 960), which keeps the
 * aspect ratio of the row and still shows where the picture ends. */
int bringup_dump_frame(const char *name, uint32_t ptr, int pitch, int w)
{
    if (!ptr || pitch < 64 || w < 64) return 0;

    int step = 1;
    while (w / step > 1024) step++;

    const int H = 240;
    int ow = w / step;
    int size = ow * H;
    uint8_t *buf = malloc(size + 32);
    if (!buf) return 0;

    char hdr[40];
    int n = snprintf(hdr, sizeof(hdr), "P5\n%d %d\n255\n", ow, H);
    for (int i = 0; i < n; i++) buf[i] = (uint8_t) hdr[i];

    const uint8_t *src = (const uint8_t *) ptr;
    uint8_t *out = buf + n;
    for (int y = 0; y < H; y++)
    {
        const uint8_t *row = src + (y * 2) * pitch;
        for (int x = 0; x < ow; x++)
            out[y * ow + x] = row[(x * step) * 2 + 1];  /* Y1 of the UYVY pair */
    }

    for (int i = 0; i < 4; i++)
        if (FIO_RemoveFile(name) != 0) break;

    FILE *f = FIO_CreateFile(name);
    if (f)
    {
        FIO_WriteFile(f, buf, n + size);
        FIO_CloseFile(f);
    }
    free(buf);
    return f ? 1 : 0;
}

/* Step 127: one page that says what the firmware decided and why.
 *
 * OVL.TXT already carries ninety counters, and adding four more to an array
 * whose name table has to stay index-matched is how a diagnostic ends up
 * lying.  This is a separate file with its own content: the four candidate
 * addresses with the two scores that ranked them, which one won, whether the
 * display field is being followed, the measured content height, the feature
 * switches actually in force, and the three stage timings.
 *
 * Everything here is also enough to replay the frame offline - the four PGMs
 * next to it are the same four addresses. */
int bringup_audit_dump(const char *name)
{
    extern uint32_t lvp_cand_ptr(int i);
    extern uint32_t lvp_cand_noise(int i);
    extern uint32_t lvp_cand_live(int i);
    extern uint32_t lvp_cand_fill(int i);
    extern uint32_t lvp_alias_pm;
    extern uint32_t boot_ms_ml_ready;
    extern int lvp_following_display(void);
    extern int lvp_content_rows(void);
    extern uint32_t lvp_frame_ptr_best(void);
    extern int bringup_zebra_on(void);
    extern int bringup_peaking_on(void);
    extern int bringup_spot_on(void);
    extern uint32_t perf_refresh_ms, perf_zebra_ms, perf_draw_ms, perf_window_ms;
    extern uint32_t perf_draw_n_last;
    extern uint32_t perf_loop_ms, perf_loop_n;

    char line[96];
    char buf[1200];
    int len = 0;

    #define AUD(...) do { \
        int _n = snprintf(line, sizeof(line), __VA_ARGS__); \
        if (_n < 0) _n = 0; \
        if (_n > (int)sizeof(line) - 1) _n = sizeof(line) - 1; \
        if (len + _n < (int)sizeof(buf) - 1) { memcpy(buf + len, line, _n); len += _n; } \
    } while (0)

    #ifdef ML_BUILD_TAG
    AUD("5DS audit " ML_BUILD_TAG "\n");
    #else
    AUD("5DS audit\n");
    #endif
    for (int i = 0; i < 4; i++)
        AUD("cand%d 0x%08X noise %d live %d\n", i,
            lvp_cand_ptr(i), (int) lvp_cand_noise(i), (int) lvp_cand_live(i));
    AUD("pick 0x%08X\n", lvp_frame_ptr_best());
    AUD("follow %d content %d\n", lvp_following_display(), lvp_content_rows());
    AUD("boot ml_ready %d ms\n", (int) boot_ms_ml_ready);
    AUD("audit at %d ms\n", (int) get_ms_clock());
    AUD("alias 0x%08X per-mille (FFFFFFFF none, FFFFFFFE no ptr, FFFFFFFD no bit30)\n",
        lvp_alias_pm);
    AUD("feat zebra %d peak %d spot %d\n",
        bringup_zebra_on(), bringup_peaking_on(), bringup_spot_on());
    AUD("perf window %d ms, draws %d, %d ms per pass\n",
        (int) perf_window_ms, (int) perf_draw_n_last,
        perf_draw_n_last ? (int)(perf_window_ms / perf_draw_n_last) : 0);
    AUD("perf refresh %d zebra %d draw %d\n",
        (int) perf_refresh_ms, (int) perf_zebra_ms, (int) perf_draw_ms);
    /* Step 135: loop period against draw time.  If these two are close the loop
     * is working; if the period is much larger, the difference is time spent
     * blocked, and that is not something the scan can be tuned out of. */
    AUD("perf loop %d ms over %d turns, %d ms per turn\n",
        (int) perf_loop_ms, (int) perf_loop_n,
        perf_loop_n ? (int)(perf_loop_ms / perf_loop_n) : 0);
    #undef AUD

    buf[len] = '\0';
    for (int i = 0; i < 4; i++)
        if (FIO_RemoveFile("ML/AUDIT.TXT") != 0) break;

    FILE *f = FIO_CreateFile("ML/AUDIT.TXT");
    if (f)
    {
        FIO_WriteFile(f, buf, len);
        FIO_CloseFile(f);
    }
    return f ? 1 : 0;
}

int bringup_dump_overlay(void)
{
    /* Step 125: the frame is read through the cache now, so a dump taken from
     * this task - which is not the draw task - has to invalidate first or it
     * writes whatever the cache happened to hold. */
    {
        extern void lvp_frame_inval(void);
        lvp_frame_inval();
    }

    uint8_t *b = bmp_vram_overlay();
    if (b)
        mp_pgm_write("ML/OVL.PGM", b, 720, 480, BMPPITCH, 0, 0, 0, 2, 2);

    bringup_dump_luma("ML/LUMA.PGM");

    /* Step 127: every candidate that was scored, not just two of them.
     *
     * These four files are the whole point of the exercise: each is one of the
     * addresses in AUDIT.TXT, dumped with the same pitch the firmware used, so
     * the ranking can be recomputed on a PC and compared against what the
     * firmware decided.  LVA..LVD are cand0..cand3 in that order.
     *
     * The pitch is the measured one; when it is 3840 the dump decimates by two
     * rather than refusing (see bringup_dump_frame). */
    {
        extern uint32_t lvp_cand_ptr(int i);
        static const char * const nm[4] =
            { "ML/LVA.PGM", "ML/LVB.PGM", "ML/LVC.PGM", "ML/LVD.PGM" };
        int pitch = vram_lv.pitch ? vram_lv.pitch : 1472;
        int w = pitch / 2;
        for (int i = 0; i < 4; i++)
        {
            uint32_t p = lvp_cand_ptr(i);
            if (p) bringup_dump_frame(nm[i], p, pitch, w);
        }
    }

    bringup_audit_dump("ML/AUDIT.TXT");
    return 1;
}

int bringup_menu_key_dump(void)
{
    static unsigned int seen;
    if (pkb_total == seen) return 0;
    seen = pkb_total;

    boot_log_hex("PB count", (unsigned int) pkb_total);
    for (int i = 0; i < pkb_n; i++)
        boot_log_hex("PB  key ", pkb_codes[i]);
    return 1;
}

/* Step 64: the menu moves off MENU, where official ML keeps it.
 *
 * Step 62-63 opened this menu on MENU and swallowed the event, which made the
 * ML menu and Canon's menu mutually exclusive: one press could only ever reach
 * one of them, so the body lost its own settings screen for as long as ML was
 * loaded.  That is not how ML is designed.  In src/menu.c the trigger is the
 * erase key and nothing else:
 *
 *     if (event->param == BGMT_TRASH || ...)
 *     {
 *         if (gui_state == GUISTATE_IDLE || (gui_menu_shown() && ...))
 *         {
 *             give_semaphore( gui_sem );     // open or close ML menu
 *             return 0;                      // consumed, Canon never sees it
 *         }
 *     }
 *
 * with two things worth copying exactly: the key is BGMT_TRASH (0xD here, from
 * platform/5DS.114/gui.h, in the same table that produced the four codes
 * measured in step 55), and the event is only taken when Canon's GUI is *idle*
 * - so in playback the same key still deletes, and inside Canon's menu it still
 * means delete, because gui_state is neither IDLE there.
 *
 * MENU is therefore Canon's again.  While the ML menu is up ML keeps the
 * keyboard, and MENU closes it - which is also official behaviour
 * (handle_ml_menu_keys(), case BGMT_MENU -> give_semaphore): the key that would
 * otherwise open Canon's menu becomes "leave ML's menu", so the two screens
 * never open at once. */
static int mp_key_vertical(unsigned int key)
{
    if ((int) key == mp_key_up)   return -1;
    if ((int) key == mp_key_down) return 1;
    return 0;
}

/* The release of a button whose press was just handled.  Canon numbers the
 * release as press + 1 (SET is 0x04 / 0x05), so the learned codes define their
 * own releases and the odd list below is only a backstop.  Swallowing a release
 * is what turns "two rows per press" into one. */
static int mp_key_is_release(unsigned int key)
{
    unsigned int c;
    c = (unsigned int) mp_key_up;    if (!(c & 1) && key == c + 1) return 1;
    c = (unsigned int) mp_key_down;  if (!(c & 1) && key == c + 1) return 1;
    c = (unsigned int) mp_key_left;  if (!(c & 1) && key == c + 1) return 1;
    c = (unsigned int) mp_key_right; if (!(c & 1) && key == c + 1) return 1;

    switch (key)
    {
        case 0x37:              /* up    release (step 107 guess, harmless) */
        case 0x39:              /* down  release */
        case 0x3b:              /* left  release */
        case 0x3f:              /* centre release */
        case 0x3d:
            return 1;
    }
    return 0;
}

int bringup_menu_demo_key(unsigned int key)
{
    /* Burst framing, not buttons. */
    if (key == 0x54 || key == 0x11 || key == 0x0F || key == 0x6A) return 0;

    /* Step 59: only swallow the release when the press was swallowed too.
     * Answering 1 here unconditionally left Canon believing SET was still
     * held down whenever the menu was closed. */
    if (key == 0x05) return mp_on;               /* SET release */

    mp_last_key = key;

    if (mp_on)
    {
        /* Step 102: swallow the navigator's release events before anything
         * else looks at them.  Each button reports twice - the even code on
         * the press, the odd one on the release - and step 100 answered 1 for
         * both halves, so one physical press moved the selection two rows.
         * That is the "按上是两次向上" half of the report. */
        /* Step 111: learning must not be able to lock the menu.
         *
         * Step 109 waited for 500 ms of quiet before capturing.  On the 21:26
         * run that never happened - the navigator (or the GUI queue) emits a
         * continuous stream of events - so nothing was captured, `mp_learn_step`
         * stayed at 1, and every key was swallowed.  The menu became
         * unresponsive: "左右键失效了没法切换到测试菜单".  The values that did
         * get saved were release codes (0x37 / 0x3b / 0x3f), because a capture
         * only slipped through in the rare quiet gap.
         *
         * Three changes:
         *   - the FIRST event after arming is captured immediately, no waiting;
         *   - the next capture needs 700 ms of quiet, so the rest of a burst
         *     cannot fill the following slots;
         *   - 5 s with no capture, or MENU, aborts - and an abort restores the
         *     four values it started with, so a half-finished walk leaves no
         *     trace in MAGIC.CFG. */
        if (mp_learn_step)
        {
            extern int bringup_config_dirty;
            extern int get_ms_clock(void);
            int now = get_ms_clock();
            int gap = now - mp_learn_last_ms;
            mp_learn_last_ms = now;

            int abort = (key == 0x06) ||
                        (now - mp_learn_last_capture_ms > 5000);

            if (abort)
            {
                mp_key_up    = mp_learn_saved[0];
                mp_key_down  = mp_learn_saved[1];
                mp_key_left  = mp_learn_saved[2];
                mp_key_right = mp_learn_saved[3];
                mp_learn_step = 0;
                mp_learn_ready = 0;
                mp_draw();
                return 1;
            }

            if (mp_learn_ready || gap > 700)
            {
                switch (mp_learn_step)
                {
                    case 1: mp_key_up    = (int) key; break;
                    case 2: mp_key_down  = (int) key; break;
                    case 3: mp_key_left  = (int) key; break;
                    case 4: mp_key_right = (int) key; break;
                }
                mp_learn_last_capture_ms = now;
                mp_learn_ready = 0;
                mp_learn_step = (mp_learn_step >= 4) ? 0 : mp_learn_step + 1;
                if (!mp_learn_step) bringup_config_dirty = 1;  /* save only a complete table */
            }

            mp_draw();
            return 1;
        }

        if (mp_key_is_release(key)) return 1;

        /* Step 106/108: on the 诊断 page, SET starts the key learning and TRASH
         * asks the parked task for the two PGM screenshots. */
        if (mp_tab == 1 && key == 0x04)
        {
            mp_key_learn_start();
            mp_draw();
            return 1;
        }
        if (mp_tab == 1 && key == 0x0D)
        {
            extern volatile int mp_dump_request;
            mp_dump_request = 1;
            mp_draw();
            return 1;
        }
        /* Step 112: INFO on 诊断 toggles the calibration grid.  On this page
         * GlobalDraw is not what the tester needs; a measurable rectangle is. */
        if (mp_tab == 1 && key == 0x07)
        {
            extern void bringup_calib_set(int);
            extern int bringup_calib_get(void);
            bringup_calib_set(!bringup_calib_get());
            mp_draw();
            return 1;
        }

        /* The menu is up: ML owns the keyboard.
         * MENU leaves (official ML closes on MENU), Q leaves because that is
         * what the footer line promises, and a half press leaves so the shutter
         * can focus - the official handler closes the menu there too.  TRASH
         * leaves from the three read-only pages and is the minus key on the two
         * value pages, see below. */
        /* Step 100: on the two value pages TRASH is the minus key.
         *
         * SET confirms, and on a value row "confirm" means "step it up".  That
         * leaves no way to step down, which matters most on 上限 - the one
         * number the zebra diagnosis says will need tuning.  TRASH is the
         * natural minus (it is the delete button), it is a press the menu
         * already swallows, and the footer names it.  On the three pages
         * without values it keeps its old job and closes the menu. */
        if (key == 0x0D && mp_tab >= 3)
        {
            int which = mp_tab - 3;
            int n = ctl_count(which);
            if (mp_sel >= n) mp_sel = n - 1;
            if (mp_sel < 0)  mp_sel = 0;
            ctl_step(which, mp_sel, -1);
            mp_draw();
            return 1;
        }

        if (key == 0x06 || key == 0x0D || key == 0x1D)  /* MENU, TRASH, Q */
        {
            mp_close();
            return 1;
        }

        if (key == 0x4E)                            /* half shutter */
        {
            mp_close();
            return 0;                               /* and let Canon focus */
        }

        /* Step 100: the navigator works the way the body's buttons look.
         *
         * Steps 93-98 gave SET the "next row" job and INFO the "confirm" job,
         * and only ever wired UP/DOWN on the two pages that have values to
         * step.  On the body that reads as: up and down do nothing, SET is the
         * down key, INFO is the confirm key - which is exactly what the tester
         * reported.  The key codes were never the problem (LEFT/RIGHT on
         * 0x39/0x3a and SET on 0x04 all reach this function); the assignment
         * was.  A D-pad moves, and a confirm button confirms.
         *
         * So UP/DOWN move the selection on all five pages, SET is the only
         * confirm, and INFO takes the one binding upstream ML gives it outside
         * the menu: GlobalDraw on/off.  No key does a job another key's shape
         * already implies.
         *
         * The selection wraps at both ends.  The 功能 and 工具 pages have more
         * rows than fit, so mp_draw_list() scrolls the five-row window to keep
         * mp_sel visible - nothing else has to know about the scroll.
         *
         * mp_key_vertical() is what makes this work on a joystick: the stick
         * reports quadrants, so UP_RIGHT is an "up".  See its comment. */
        {
            int dir = mp_key_vertical(key);
            if (dir)
            {
                int n = mp_sel_max();
                if (n > 0)
                {
                    mp_sel += dir;
                    if (mp_sel < 0)  mp_sel = n - 1;
                    if (mp_sel >= n) mp_sel = 0;
                }
                mp_draw();
                return 1;
            }
        }

        /* Step 108: LEFT/RIGHT walk the tab strip, using the learned codes. */
        if ((int) key == mp_key_right || (int) key == mp_key_left)
        {
            mp_tab = (mp_tab + ((int) key == mp_key_right ? 1 : MP_TABS - 1)) % MP_TABS;
            if (mp_sel >= mp_row_count[mp_tab]) mp_sel = mp_row_count[mp_tab] - 1;
            if (mp_sel < 0) mp_sel = 0;
            /* Step 97: the 功能 page has thirteen rows behind a five-row
             * window; coming back to it should start at the top. */
            mp_ctl_scroll = 0;
            if (mp_tab >= 3)
            {
                int n = ctl_count(mp_tab - 3);
                if (mp_sel >= n) mp_sel = n - 1;
                if (mp_sel < 0)  mp_sel = 0;
            }
            mp_draw();
            return 1;
        }

        /* Step 100: SET confirms.  Everything below used to be on INFO, and
         * the row-by-row step that SET used to do is now UP/DOWN's job.
         *
         * Step 70: Overlay and Zebra now drive the real ML draw switches.
         * The old code only flipped mp_overlay, a label nothing consumed,
         * which is why pressing INFO over "Overlay" did nothing on screen.
         *
         * Step 92: rows 2..4 join them.  All five are ML draw flags; none of
         * them is a Canon property, a DIGIC register or a task notification,
         * so the whole column is on the safe side of the line that Err 70 sits
         * on the other side of.
         *
         * Step 93: only the 拍摄 page has switches.  The other two pages are
         * read-only, so SET there must not fall through to the same if-chain -
         * the row numbers would collide. */
        if (key == 0x04)                            /* SET: confirm the item */
        {
            extern int bringup_config_dirty;

            if (mp_tab >= 3)
            {
                /* Step 97: step the selected control.  For a value that is an
                 * increment (wrapping), for 保存 it is the config handshake
                 * and for 测速 it is a request the parked task picks up - no
                 * key press ever touches the card.
                 *
                 * Step 98: the 工具 page's first row is the intervalometer's
                 * start/stop button, which is the same "step by one" gesture
                 * from the user's side. */
                int which = mp_tab - 3;
                int n = ctl_count(which);
                if (mp_sel >= n) mp_sel = n - 1;
                if (mp_sel < 0)  mp_sel = 0;
                ctl_step(which, mp_sel, 1);
                mp_draw();
                return 1;
            }

            if (mp_tab != 0)
            {
                mp_draw();
                return 1;
            }

            if (mp_sel == 0) bringup_set_gdraw(!bringup_get_gdraw());
            else if (mp_sel == 1) bringup_toggle_zebra();
            else if (mp_sel == 2) bringup_set_peaking(!bringup_get_peaking());
            else if (mp_sel == 3)
            {
                /* hist_draw is a mode, not a flag: 0 off, 1 luma, 2 rgb. */
                hist_draw = (hist_draw == 0) ? 1 : (hist_draw == 1) ? 2 : 0;
                bringup_config_dirty = 1;
            }
            else if (mp_sel == 4)
            {
                /* Step 97: false colour goes through a setter, because
                 * zebra_draw is static in zebra.c and because the two share
                 * one draw slot upstream - enabling one has to disable the
                 * other or the switch that was just pressed looks broken. */
                bringup_set_falsecolor(!falsecolor_draw);
            }
            /* Step 74: wipe the stale overlay immediately.  Once global_draw
             * goes 0 the livev task parks in while(!zebra_should_run()) and
             * never erases the pixels it already drew, which is why the user
             * had to leave and re-enter LV before the screen changed.  On this
             * RGBA port clrscr() only clears ML's indexed buffer: transparent
             * pixels do not overwrite the RGBA surface during the conversion,
             * so Canon's own UI survives (steps 42/47/48 proved the round
             * trip).  mp_draw() then repaints the menu and presents it. */
            clrscr();
            mp_draw();
            return 1;
        }

        /* Step 100: INFO is GlobalDraw, which is the one binding upstream ML
         * gives that key outside the menu (and the one the 拍摄 page's first
         * row already edits).  It is the fastest way to answer "is what I am
         * looking at ML or Canon?" - flip it and watch the overlays stop - so
         * it earns a key of its own rather than being a second confirm.
         *
         * Consumed even when the menu is closed would be nicer, but this
         * handler only runs while the menu is up; outside the menu INFO stays
         * Canon's. */
        if (key == 0x07)                            /* INFO: GlobalDraw */
        {
            extern int bringup_config_dirty;
            bringup_set_gdraw(!bringup_get_gdraw());
            bringup_config_dirty = 1;
            clrscr();
            mp_draw();
            return 1;
        }

        mp_draw();
        return 0;                                   /* the rest is Canon's */
    }

    /* Menu closed: the erase key opens it, but only where Canon would have
     * nothing to do with that key itself.  Both numbers are logged so the next
     * hardware run says whether gui_state actually moves on this body - if it
     * never leaves 0 the guard has to be built on something else.
     *
     * STEP 91 - STEP 89 WAS WRONG, AND THIS IS THE PANEL IT WRONGLY DEMOTED.
     *
     * Step 89 read the 2026-12-07 21:33 photo as "the tester is stuck on a
     * step 55 bring-up demo instead of the real ML menu", moved this panel to
     * RATE, and handed TRASH to upstream ML.  That was a misreading of the
     * design: this panel is not a leftover.  It is ML 5DS - the menu this port
     * is building, deliberately not upstream's - and UI-DESIGN.md is its
     * specification.  The tester's photo was a photograph of the product.
     *
     * The cost of the mistake was immediate: upstream's handle_buttons() came
     * back on, and with it every FEATURE_* key handler that step 76 already
     * proved unsafe on this body.  ERR 70 in LiveView, and the erase key doing
     * nothing in stills mode because its panel had been moved off the key.
     *
     * So TRASH is this panel's key again, and the upstream bridge is off.  If
     * upstream's menu is ever wanted, it has to be brought up as its own
     * experiment with its own switch - not by taking the working menu's key. */
    if (key == 0x0D)                                /* TRASH: the ML 5DS menu */
    {
        boot_log_hex("GB trash st", (unsigned int) gui_state);
        boot_log_hex("GB trash gm", (unsigned int) CURRENT_GUI_MODE);
        if (gui_state == GUISTATE_IDLE)
        {
            mp_open();
            return 1;
        }
        boot_log("GB trash passed to Canon");
    }

    return 0;
}
#endif

#ifdef CONFIG_BRINGUP_UI_TOAST
/* Step 42, second half: take it back.  If this works, ML can draw and un-draw
 * at will, which is the whole prerequisite for menu-on-demand UI. */
void bringup_toast_hide(void)
{
    boot_log_hex("PA rgb_ptr ", (unsigned int) rgb_vram_info);

    if (rgb_vram_info == NULL)
    {
        boot_log("PA no MARV - nothing to clear");
        return;
    }

    /* Step 48: the indexed buffer is wiped so ML does not redraw the card, but
     * that alone never erased anything - the copy skips transparent pixels.
     * The pixel-level undo is the saved rectangle. */
    bmp_fill(COLOR_TRANSPARENT_BLACK, TOAST_X, TOAST_Y, TOAST_W, TOAST_H);
    ml_refresh_display_needed = 0;

    int restored = toast_backup_restore();
    boot_log_hex("PA restored", restored);

    if (restored)
    {
        osd_present();
    }
    else
    {
        ml_refresh_display_needed = 1;
        refresh_yuv_from_rgb();
    }

    uint8_t *ib = bmp_vram();
    int left = 0;
    for (int y = TOAST_Y; y < TOAST_Y + TOAST_H; y++)
        for (int x = TOAST_X; x < TOAST_X + TOAST_W; x++)
            if (ib[x + y * BMPPITCH] != COLOR_TRANSPARENT_BLACK) left++;

    int w = rgb_vram_info->width ? rgb_vram_info->width : 960;
    uint32_t *rgba = (uint32_t *) rgb_vram_info->bitmap_data;

    boot_log_hex("PA left px ", left);
    boot_log_hex("PA rgba ctr", rgba[270 * w + 480]);
    boot_log("PA toast cleared - screen should be pure Canon again");
}
#endif

void rgba_buffer_clear()
{
    if (rgb_vram_info == NULL) return;
    bzero32(rgb_vram_info->bitmap_data, BMP_VRAM_SIZE*4);
}

#if defined(CONFIG_INSTALLER)
// Normally in tasks.c, which installer builds don't include.
// Unused, just need it defined to build.
int ml_shutdown_requested = 0;
#endif

void refresh_yuv_from_rgb_task(void *unused)
{
    #ifdef CONFIG_COMPOSITOR_DEDICATED_LAYER
    DryosDebugMsg(0, 15, "Canon layer: 0x%08x", rgb_vram_info);
    // Try to initialize our layer.
    compositor_layer_setup();
    DryosDebugMsg(0, 15, "Our layer: 0x%08x", rgb_vram_info);
    #endif
    TASK_LOOP
    {
#ifdef CONFIG_BRINGUP_GUI_EVENT_SNIFF
        /* Step 49: sample Canon's GUI request ring from a task that is already
         * running, rather than replacing Canon's GUI task. */
        {
            extern void bringup_gui_event_sniff(void);
            bringup_gui_event_sniff();
        }
#endif
        /* Step 65: name the buffer LiveView is displaying.  Runs in this task
         * because it is already allowed and already ticks at 20 Hz, which is
         * fine for a three-sample sequence 100 ms apart. */
        if (!ml_shutdown_requested && DISPLAY_IS_ON)
            lvp_step();

        if (ml_refresh_display_needed && !ml_shutdown_requested && DISPLAY_IS_ON)
        {
            refresh_yuv_from_rgb();   /* step 47: draws and then presents */
        }
        else if (osd_present_keepalive && !ml_shutdown_requested)
        {
            /* Step 47: Canon recomposes its own layers on every UI change and
             * that composite has no idea about our MARV, so our drawing falls
             * behind Canon's next repaint.  Re-presenting is cheap - XimrExe
             * rebuilds the layer from our surface, no 518k-pixel convert - so
             * twice a second is enough to keep a small card on top.
             *
             * Step 56: a full screen is a different matter.  Canon drawing its
             * own menu does not merely cover our layer, it writes over our
             * pixels in the very surface the layer points at, so presenting
             * again shows Canon's paint, not ours.  While the menu is open the
             * keepalive therefore checks whether we were painted over and, if
             * so, redraws the screen (mp_draw presents as part of drawing). */
            static int keep_tick;
            if (osd_present_keepalive_fast)
            {
#ifdef CONFIG_BRINGUP_MENU_DEMO
                extern int bringup_menu_keepalive(void);
                if (++keep_tick >= 2)
                {
                    keep_tick = 0;
                    bringup_menu_keepalive();
                }
#endif
            }
            else if (++keep_tick >= 10)
            {
                keep_tick = 0;
                osd_present();
            }
        }
        /* Step 114: 50 -> 16.
         *
         * "网格一闪一闪的" and "Canon 元素偶尔能盖过 ML" are the same race.  On
         * this body ML does not own a compositor layer (CONFIG_COMPOSITOR_
         * DEDICATED_LAYER is off), so Canon paints into the same surface we do;
         * whoever writes last wins.  At 20 Hz against Canon's 30 Hz repaint,
         * three frames in ten showed Canon's paint instead of ours.
         *
         * 16 ms is a ceiling, not a promise - refresh_yuv_from_rgb() converts
         * 518400 pixels, so the achieved rate is whatever the convert allows.
         * The real fix is the dedicated layer; this narrows the window. */
        msleep(16); // up to ~60 fps, limited by the convert itself
    }
}

static uint32_t indexed2rgbLUT[RGB_LUT_SIZE] = {
    0x00000000, 0xffebebeb, 0xff000000, 0x00000000, 0xffa33800, // 0
    0xff20bbd9, 0xff009900, 0xff01ad01, 0xffea0001, 0xff0042d4, // 5
    0xffb9bb8c, 0xff1c237e, 0xffc80000, 0xff0000a8, 0xffc9009a, // 10
    0xffd1c000, 0xffe800e8, 0xffd95e4c, 0xff003e4b, 0xffe76d00, // 15
    0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, // 20
    0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, // 25
    0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, 0xffe800e8, // 30
    0xffe800e8, 0xffe800e8, 0xffe800e8, 0xff090909, 0xff121212, // 35
    0xff1b1b1b, 0xff242424, 0xff292929, 0xff2e2e2e, 0xff323232, // 40
    0xff373737, 0xff3b3b3b, 0xff404040, 0xff454545, 0xff494949, // 45
    0xff525252, 0xff5c5c5c, 0xff656565, 0xff6e6e6e, 0xff757575, // 50
    0xff777777, 0xff7c7c7c, 0xff818181, 0xff858585, 0xff8a8a8a, // 55
    0xff8e8e8e, 0xff939393, 0xff989898, 0xff9c9c9c, 0xffa1a1a1, // 60
    0xffa5a5a5, 0xffaaaaaa, 0xffafafaf, 0xffb3b3b3, 0xffb8b8b8, // 65
    0xffbcbcbc, 0xffc1c1c1, 0xffc6c6c6, 0xffcacaca, 0xffcfcfcf, // 70
    0xffd3d3d3, 0xffd8d8d8, 0xffdddddd, 0xffe1e1e1, 0xffe6e6e6  // 75
};



#if 0
static uint32_t indexed2uyvyLUT[COLOR_ORANGE + 1] = {
    0x00800080, // COLOR_EMPTY (black, but we will apply alpha later)
    0xff80ff80, // COLOR_WHITE
    0x00800080, // COLOR_BLACK
    0x00800080, // COLOR_TRANSPARENT_BLACK (SJE not handled correctly in bmp_putpixel_fast: should be 50% alpha maybe?)
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0xb200b2ab, // COLOR_CYAN
    0x9515952b, // COLOR_GREEN1
    0x7a457a51, // COLOR_GREEN2
    0x4cff4c54, // COLOR_RED
    0x8e758ebf, // COLOR_LIGHT_BLUE
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0x1d6b1dff, // COLOR_BLUE
    0x26c0266a, // COLOR_DARK_RED
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0x69ea69d4, // COLOR_MAGENTA
    0xe194e100, // COLOR_YELLOW
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0x7f807f80, // unknown, default to 50% gray so it's probably visible
    0x97c9972a  // COLOR_ORANGE
};
#endif


uint32_t indexed2rgb(uint8_t color)
{
    if (color < RGB_LUT_SIZE)
    {
        return indexed2rgbLUT[color];
    }
    else
    {
        // return gray so it's probably visible
        return indexed2rgbLUT[4];
    }
}

#endif

inline void bmp_putpixel_fast(uint8_t *const bvram, int x, int y, uint8_t color)
{
    #ifdef CONFIG_VXWORKS
        char *p = (char*)&bvram[(x)/2 + (y)/2 * BMPPITCH];
        SET_4BIT_PIXEL(p, x, color);
    #else
        bvram[x + y * BMPPITCH] = color;
    #endif
}


#ifndef CONFIG_60D
#define USE_LUT
#endif

int
bmp_puts(
        uint32_t fontspec,
        int *x,
        int *y,
        const char *s
)
{
    *x = COERCE(*x, BMP_W_MINUS, BMP_W_PLUS);
    *y = COERCE(*y, BMP_H_MINUS, BMP_H_PLUS);
    
    uint32_t fg_color = fontspec_fg(fontspec);
    uint32_t bg_color = fontspec_bg(fontspec);
    
    int len = rbf_draw_string((void*)font_dynamic[FONT_ID(fontspec)].bitmap,
                              *x, *y, s, FONT(fontspec, fg_color, bg_color));
    *x += len;
    return len;
}

/*
void
bmp_puts_w(
    unsigned        fontspec,
    int *        x,
    int *        y,
    int max_chars_per_line,
    const char *        s
)
{
    ASSERT(x)
    ASSERT(y)
    ASSERT(s)

    const uint32_t        pitch = BMPPITCH;
    uint8_t * vram = bmp_vram();
    if( !vram || ((uintptr_t)vram & 1) == 1 )
        return;
    const int initial_x = *x;
    uint8_t * first_row = vram + (*y) * pitch + (*x);
    uint8_t * row = first_row;

    char c;

    const struct font * const font = fontspec_font( fontspec );
    int i = 0;
    while( (c = *s++) )
    {
        if( c == '\n' || i >= max_chars_per_line)
        {
            row = first_row += pitch * font->height;
            (*y) += font->height;
            (*x) = initial_x;
            i = 0;
            if (c == '\n') continue;
        }

        _draw_char( fontspec, row, c );
        row += font->width;
        (*x) += font->width;
        i++;
    }

}
*/

// thread safe
int
bmp_printf(
           uint32_t fontspec,
           int x,
           int y,
           const char *fmt,
           ...
           )
{
    va_list            ap;

    char bmp_printf_buf[128];

    va_start( ap, fmt );
    vsnprintf( bmp_printf_buf, sizeof(bmp_printf_buf)-1, fmt, ap );
    va_end( ap );

    return bmp_puts( fontspec, &x, &y, bmp_printf_buf );
}

// for very large strings only
int
big_bmp_printf(
               uint32_t        fontspec,
               int        x,
               int        y,
               const char *        fmt,
               ...
               )
{
    int ans = 0;
    BMP_LOCK(
        va_list            ap;

        static char bmp_printf_buf[1024];

        va_start( ap, fmt );
        vsnprintf( bmp_printf_buf, sizeof(bmp_printf_buf)-1, fmt, ap );
        va_end( ap );

        ans = bmp_puts( fontspec, &x, &y, bmp_printf_buf );
    )
    return ans;
}

int bmp_string_width(int fontspec, const char* str)
{
    return rbf_str_width((void*)font_dynamic[FONT_ID(fontspec)].bitmap, str);
}

int bmp_strlen_clipped(int fontspec, const char* str, int maxwidth)
{
    return rbf_strlen_clipped((void*)font_dynamic[FONT_ID(fontspec)].bitmap, str, maxwidth);
}

#ifdef CONFIG_HEXDUMP

static void bmp_puts_diff(uint32_t font_normal, uint32_t font_highlight, int x, int y, char* msg, char* old_msg)
{
    for (char *c = msg, *o = old_msg; *c; c++, o++)
    {
        int font = *c == *o ? font_normal : font_highlight;
        int chr = *c;
        bmp_puts(font, &x, &y, (char*) &chr);
    }
}

void
bmp_hexdump(
    uint32_t fontspec,
    uint32_t x,
    uint32_t y,
    const void *buf,
    uint32_t len
)
{
    if( len == 0 )
        return;

    // Round up
    len = (len + 15) & ~15;

    uint32_t d = (uint32_t) buf;
    char msg[100];
    static char prev_msg[10][100];
    
    do {
        snprintf(msg, sizeof(msg),
            "%08x: %08x %08x %08x %08x %08x %08x %08x %08x : %04x",
            (uint32_t) d,
            len >  0 ? MEMX(d+0x00) : 0,
            len >  4 ? MEMX(d+0x04) : 0,
            len >  8 ? MEMX(d+0x08) : 0,
            len > 12 ? MEMX(d+0x0C) : 0,
            len > 16 ? MEMX(d+0x10) : 0,
            len > 20 ? MEMX(d+0x14) : 0,
            len > 24 ? MEMX(d+0x18) : 0,
            len > 28 ? MEMX(d+0x1C) : 0,
            (void*)d - (void*)buf
        );

        int row = (d - (uint32_t) buf) / 32;
        row = COERCE(row, 0, 9);
        bmp_puts_diff(FONT_SMALL, FONT(FONT_SMALL, COLOR_RED, COLOR_BLACK), x, y, msg, prev_msg[row]);
        memcpy(prev_msg[row], msg, sizeof(msg));

        y += fontspec_height( fontspec );
        d += 32;
        len -= 32;
    } while(len > 0);
}
#endif

/** Fill a section of bitmap memory with solid color
 */
void
bmp_fill(
    uint8_t color,
    int x,
    int y,
    int w,
    int h
)
{
    #ifdef CONFIG_VXWORKS
    color = D2V(color);
    #endif


    x = COERCE(x, BMP_W_MINUS, BMP_W_PLUS-1);
    y = COERCE(y, BMP_H_MINUS, BMP_H_PLUS-1);
    w = COERCE(w, 0, BMP_W_PLUS-x-1);
    h = COERCE(h, 0, BMP_H_PLUS-y-1);

    uint8_t *b = bmp_vram();

    for (int i = y; i < y + h; i++)
    {
        uint8_t *row = b + BM(x,i);
#ifdef CONFIG_VXWORKS
        memset(row, color, w/2);
#else
        memset(row, color, w);
#endif
    }
    ml_refresh_display_needed = 1;
}

/** Load a BMP file into memory so that it can be drawn onscreen */

struct bmp_file_t *bmp_load_ram(uint8_t *buf, uint32_t size, uint32_t compression)
{
    struct bmp_file_t * bmp = (struct bmp_file_t *) buf;
    if( bmp->signature != 0x4D42 )
    {
        goto signature_fail;
    }

    // Update the offset pointer to point to the image data
    // if it is within bounds
    const unsigned image_offset = (unsigned) bmp->image;
    if( image_offset > size )
    {
        goto offsetsize_fail;
    }

     if (bmp->height < 0)
     {
         // MS decided this would be a great idea;
         // If height is negative the image is stored upside down,
         // and you should negate height to get real height.
         bmp->height = 0 - bmp->height;
     }

    // Since the read was into uncacheable memory, it will
    // be very slow to access.  Copy it into a cached buffer
    // and release the uncacheable space.

    if (compression==bmp->compression) {
        uint8_t * fast_buf = malloc( size + 32);
        if( !fast_buf )
            goto fail_buf_copy;
        memcpy(fast_buf, buf, size);
        bmp = (struct bmp_file_t *) fast_buf;
        bmp->image = fast_buf + image_offset;
        return bmp;
    } else if (compression==1 && bmp->compression==0) { // convert the loaded image into RLE8
        uint32_t size_needed = sizeof(struct bmp_file_t);
        uint8_t* fast_buf;
        uint32_t x = 0;
        int32_t y = 0;
        uint8_t* gpos;
        uint8_t count = 0;
        uint8_t color = 0;
        bmp->image = buf + image_offset;
        for (y = 0; y < bmp->height; y++) {
            uint8_t* pos = bmp->image + y*bmp->width;
            color = *pos; count = 0;
            for (x = 0; x < bmp->width; x++) {
                if (color==(*pos) && count<255) { count++; } else { color = *pos; count = 1; size_needed += 2; }
                pos++;
            }
            if (count!=0) size_needed += 2; // remaining line
            size_needed += 2; //0000 EOL
        }
        size_needed += 2; //0001 EOF
        fast_buf = malloc( size_needed );
        if( !fast_buf ) goto fail_buf_copy;
        memcpy(fast_buf, buf, sizeof(struct bmp_file_t));
        gpos = fast_buf + sizeof(struct bmp_file_t);
        for (y = 0; y < bmp->height; y++) {
            uint8_t* pos = bmp->image + y*bmp->width;
            color = *pos; count = 0;
            for (x = 0; x < bmp->width; x++) {
                if (color==(*pos) && count<255) { count++; } else { gpos[0] = count;gpos[1] = color; color = *pos; count = 1; gpos+=2;} pos++;
            }
            if (count!=0) { gpos[0] = count; gpos[1] = color; gpos+=2;}
            gpos[0] = 0;
            gpos[1] = 0;
            gpos+=2;
        }
        gpos[0] = 0;
        gpos[1] = 1;

        bmp = (struct bmp_file_t *) fast_buf;
        bmp->compression = 1;
        bmp->image = fast_buf + sizeof(struct bmp_file_t);
        bmp->image_size = size_needed;
        //~ bmp_printf(FONT_SMALL,0,440,"Memory needed %d",size_needed);
        return bmp;
    }

fail_buf_copy:
offsetsize_fail:
signature_fail:
    return NULL;
}

struct bmp_file_t *
bmp_load(
    const char *        filename,
    uint32_t         compression // what compression to load the file into. 0: none, 1: RLE8
)
{
    DebugMsg( DM_MAGIC, 3, "bmp_load(%s)", filename);
    uint32_t size;
    if( FIO_GetFileSize( filename, &size ) != 0 )
        goto getfilesize_fail;

    DebugMsg( DM_MAGIC, 3, "File '%s' size %d bytes",
        filename,
        size
    );

    uint8_t * buf = fio_malloc( size );
    if( !buf )
    {
        DebugMsg( DM_MAGIC, 3, "%s: fio_malloc failed", filename );
        goto malloc_fail;
    }

    size_t i;
    for( i=0 ; i<size; i++ )
        buf[i] = 'A' + i;
    size_t rc = read_file( filename, buf, size );
    if( rc != size )
        goto read_fail;

    struct bmp_file_t *ret = bmp_load_ram(buf, size, compression);
    
    fio_free( buf );
    buf = NULL;
    
    if(ret)
    {
        return ret;
    }

read_fail:
    fio_free( buf );
malloc_fail:
getfilesize_fail:
    DebugMsg( DM_MAGIC, 3, "bmp_load failed");
    return NULL;
}

void clrscr()
{
    BMP_LOCK( bmp_fill( 0x0, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT ); )
    #ifdef FEATURE_VRAM_RGBA
    // clear RGBA buffer
    rgba_buffer_clear();
    #endif

}

// this is slow, but is good for a small number of pixels :)
uint8_t bmp_getpixel(int x, int y)
{
    ASSERT(x >= BMP_W_MINUS && x < BMP_W_PLUS)
    ASSERT(y >= BMP_H_MINUS && y < BMP_H_PLUS)

    uint8_t * const bvram = bmp_vram();
    return bvram[x + y * BMPPITCH];
}

void bmp_putpixel(int x, int y, uint8_t color)
{
    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    x = COERCE(x, BMP_W_MINUS, BMP_W_PLUS-1);
    y = COERCE(y, BMP_H_MINUS, BMP_H_PLUS-1);

    bmp_putpixel_fast(bvram, x, y, color);
}

void bmp_draw_rect(int color, int x0, int y0, int w, int h)
{
    // this should match bmp_fill
    w--;
    h--;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    draw_line(x0,   y0,   x0+w,   y0, color);
    draw_line(x0+w, y0,   x0+w, y0+h, color);
    draw_line(x0+w, y0+h,   x0, y0+h, color);
    draw_line(x0,   y0,     x0, y0+h, color);
}

void bmp_draw_rect_chamfer(int color, int x0, int y0, int w, int h, int a, int thick_corners)
{
    // this should match bmp_fill
    w--;
    h--;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;

    draw_line(x0+a,   y0,     x0+w-a, y0,     color);
    draw_line(x0+w-a, y0,     x0+w,   y0+a,   color);
    draw_line(x0+w,   y0+a,   x0+w,   y0+h-a, color);
    draw_line(x0+w,   y0+h-a, x0+w-a, y0+h,   color);
    draw_line(x0+w-a, y0+h,   x0+a,   y0+h,   color);
    draw_line(x0+a,   y0+h,   x0,     y0+h-a, color);
    draw_line(x0,     y0+h-a, x0,     y0+a,   color);
    draw_line(x0,     y0+a,   x0+a,   y0,     color);

    if (thick_corners) // double the chamfer lines, useful for thicker rectangles
    {
        draw_line(x0+w-a, y0+1,   x0+w-1, y0+a,   color);
        draw_line(x0+w-1, y0+h-a, x0+w-a, y0+h-1, color);
        draw_line(x0+a,   y0+h-1, x0+1,   y0+h-a, color);
        draw_line(x0+1,   y0+a,   x0+a,   y0+1,   color);
    }
}

#ifdef CONFIG_VXWORKS

/** converting dryos palette to vxworks one */
static char bmp_lut[80] = {
    0x00, 0xff, 0x99, 0x88, 0x77, 0x44, 0x22, 0x22, 0x11, 0x33, 0xDD, 0x33, 0x11, 0x33, 0x55, 0x66,
    0x55, 0x77, 0x22, 0x77, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x99, 0x99, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xBB,
    0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xBB, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xDD, 0xDD, 0xDD,
    0xDD, 0xDD, 0xDD, 0xDD, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xEE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

void set_ml_palette()
{
    if (!DISPLAY_IS_ON) return;

    int palette[16] = {
        0x00870000, // transparent
        0x0000FFFF, // 1 - red
        0x00CC00FF, // 2 - green
        0xFF0000FF, // 3 - blue
        0xFFFF00FF, // 4 - cyan
        0xFF00FFFF, // 5 - magenta
        0x00FFFFFF, // 6 - yellow
        0x0090FFFF, // 7 - orange
        0x00000080, // 8 - transparent black
        0x000000FF, // 9 - black
        0x1C1C1CFF, // A - gray 1
        0x404040FF, // B - gray 2
        0x7F7F7FFF, // C - gray 3
        0xAAAAAAFF, // D - gray 4
        0xD4D4D4FF, // E - gray 5
        0xFFFFFFFF  // F - white
    };

    extern int RGB_Palette[];
    extern int LCD_Palette[];
    extern int PB_Palette[];

    if (0) // convert from RGB to PB with Canon code, write result to a file
    {      // if you change RGB palette, run this first to get the PB equivalent (comment out BmpDDev semaphores first)
        NotifyBox(10000, "%x ", PB_Palette);
        SetRGBPaletteToDisplayDevice(palette); // problem: this is unsafe to call (race condition with Canon code)
        FILE* f = FIO_CreateFile("pb.log");
        if (f)
        {
            for (int i = 0; i < 16; i++)
                my_fprintf(f, "0x%08x, ", PB_Palette[i*3 + 2]);
            FIO_CloseFile(f);
        }
    }
    else // use pre-computed PB palette (just send it to digic)
    {
        int palette_pb[16] = {0x00fc0000, 0x0346de7f, 0x036dcba1, 0x031a66ea, 0x03a42280, 0x03604377, 0x03cf9a16, 0x0393b94b, 0x00000000, 0x03000000, 0x03190000, 0x033a0000, 0x03750000, 0x039c0000, 0x03c30000, 0x03eb0000};

        for (int i = 0; i < 16; i++)
        {
            EngDrvOut(0xC0F14080 + i*4, palette_pb[i]);
        }
        EngDrvOut(0xC0F14078, 1);
    }
}

// fun stuff
void randomize_palette()
{
    if (!DISPLAY_IS_ON) return;
    BmpDDev_take_semaphore();
    for (int i = 0; i < 16; i++)
        EngDrvOut(0xC0F14080 + i*4, rand());
    EngDrvOut(0xC0F14078, 1);
    BmpDDev_give_semaphore();
}

void set_ml_palette_if_dirty()
{
    if (!DISPLAY_IS_ON) return;
    extern int PB_Palette[];
    if (PB_Palette[15*3+2] == 0x03eb0000) return;

    BmpDDev_take_semaphore();
    set_ml_palette();
    PB_Palette[15*3+2] = 0x03eb0000;
    BmpDDev_give_semaphore();
}

void restore_canon_palette()
{
    // unsafe
    //~ SetRGBPaletteToDisplayDevice(orig_palette);
}

/*
void guess_palette()
{
    // let's try something else: match DryOs palette to VxWorks's on the fly

    static int ref_r[80] = {254, 234, 0, 0, 163, 31, 0, 1, 234, 0, 185, 27, 200, 0, 201, 209, 232, 216, 0, 231, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 231, 9, 18, 27, 36, 41, 46, 50, 55, 59, 64, 69, 73, 82, 92, 101, 109, 117, 119, 124, 129, 133, 138, 142, 147, 152, 156, 161, 165, 170, 175, 179, 184, 188, 193, 198, 202, 207, 211, 216, 221, 225, 229};
    static int ref_g[80] = {254, 235, 0, 0, 56, 187, 153, 172, 0, 66, 186, 34, 0, 0, 0, 191, 0, 94, 62, 109, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 18, 27, 36, 41, 46, 50, 55, 59, 64, 69, 73, 82, 92, 101, 110, 117, 119, 124, 129, 133, 138, 142, 147, 152, 156, 161, 165, 170, 175, 178, 184, 188, 192, 198, 202, 206, 210, 216, 221, 225, 230};
    static int ref_b[80] = {255, 235, 0, 0, 0, 216, 0, 1, 1, 211, 139, 126, 0, 168, 154, 0, 231, 76, 75, 0, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 232, 9, 18, 27, 36, 41, 46, 50, 55, 59, 64, 69, 73, 82, 92, 101, 109, 117, 119, 124, 129, 133, 138, 142, 147, 152, 156, 161, 165, 170, 174, 178, 184, 188, 193, 198, 202, 207, 211, 216, 221, 224, 229};

    extern int RGB_Palette[];
    for (int j = 1; j < 80; j++)
    {
        int r = ref_r[j];
        int g = ref_g[j];
        int b = ref_b[j];
        int dr = g-r;
        int db = g-b;

        int em = 10000;
        for (int i = 1; i < 16; i++)
        {
            int p = RGB_Palette[i];
            int R = (p >> 8) & 0xFF;
            int G = (p >> 16) & 0xFF;
            int B = (p >> 24) & 0xFF;
            int DR = G-R;
            int DB = G-B;

            int d = (r-R)*(r-R) + (g-G)*(g-G) + (b-B)*(b-B) + (dr-DR)*(dr-DR) + (db-DB)*(db-DB);
            if (d < em)
            {
                bmp_lut[j] = i | (i<<4);
                em = d;
            }
        }
    }
}
*/

int D2V(unsigned color) { return bmp_lut[MIN(color & 0xFF,79)]; }

#endif

#ifdef CONFIG_VXWORKS

#define BMP_DRAW_PIX \
    if (mirror) \
    { \
        if (bmp_color) m_row[ xs ] = bmp_color | 0x80; \
        uint8_t p = b_row[ xs ]; \
        uint8_t m = m_row[ xs ]; \
        if (p != 0 && p != 0x14 && p != 0x3 && p != m) continue; \
        if ((p == 0x14 || p == 0x3) && bmp_color == 0) continue; \
    } \
    char* p = &b_row[ xs/2 ];  \
    SET_4BIT_PIXEL(p, xs, bmp_color); \

#else

#define BMP_DRAW_PIX \
    if (mirror) \
    { \
        if (bmp_color) m_row[ xs ] = bmp_color | 0x80; \
        uint8_t p = b_row[ xs ]; \
        uint8_t m = m_row[ xs ]; \
        if (p != 0 && p != 0x14 && p != 0x3 && p != m) continue; \
        if ((p == 0x14 || p == 0x3) && bmp_color == 0) continue; \
    } \
    b_row[ xs ] = bmp_color; \

#endif

static int _bmp_draw_should_stop = 0;
void bmp_draw_request_stop() { _bmp_draw_should_stop = 1; }

void bmp_draw_scaled_ex(struct bmp_file_t * bmp, int x0, int y0, int w, int h, uint8_t* const mirror)
{
    if (!bmp) return;

    _bmp_draw_should_stop = 0;
    //~ if (!bmp_enabled) return;

    x0 = COERCE(x0, BMP_W_MINUS, BMP_W_PLUS-1);
    w = COERCE(w, 0, BMP_W_PLUS-x0-1);

    // the bitmap can extend on Y-axis outside the display limits
    // but those lines will not be drawn

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;

    int x,y; // those sweep the original bmp
    int xs,ys; // those sweep the BMP VRAM (and are scaled)

    if (bmp->compression == 0) {
#ifdef USE_LUT
        static int16_t lut[960];
        for (xs = x0; xs < (x0 + w); xs++)
        {
            lut[xs-BMP_W_MINUS] = (xs-x0) * bmp->width/w;
        }
#endif

        for( ys = y0 ; ys < (y0 + h); ys++ )
        {
            if (ys < BMP_H_MINUS) continue;
            if (ys >= BMP_H_PLUS) continue;

            if (_bmp_draw_should_stop) return;
            y = (ys-y0)*bmp->height/h;
            #ifdef CONFIG_VXWORKS
            uint8_t * const b_row = bvram + ys/2 * BMPPITCH;
            #else
            uint8_t * const b_row = bvram + ys * BMPPITCH;
            #endif
            uint8_t * const m_row = (uint8_t*)( mirror + ys * BMPPITCH );
            for (xs = x0; xs < (x0 + w); xs++)
            {
#ifdef USE_LUT
                x = lut[xs-BMP_W_MINUS];
#else
                x = (xs-x0)*bmp->width/w;
#endif

                uint8_t bmp_color = bmp->image[ x + bmp->width * (bmp->height - y - 1) ];
                BMP_DRAW_PIX;
            }
        }
    } else if (bmp->compression == 1) {
        uint8_t * bmp_line = bmp->image; // store the start of the line
        int bmp_y_pos = bmp->height-1; // store the line number
        for( ys = y0 + h - 1 ; ys >= y0; ys-- )
        {
            if (ys < BMP_H_MINUS) continue;
            if (ys >= BMP_H_PLUS) continue;

            if (_bmp_draw_should_stop) return;
            y = (ys-y0)*bmp->height/h;
            int ysc = COERCE(ys, BMP_H_MINUS, BMP_H_PLUS);
            #ifdef CONFIG_VXWORKS
            uint8_t * const b_row = bvram + ysc/2 * BMPPITCH;
            #else
            uint8_t * const b_row = bvram + ysc * BMPPITCH;
            #endif
            uint8_t * const m_row = (uint8_t*)( mirror + ysc * BMPPITCH );

            while (y < bmp_y_pos) {
                // search for the next line
                // see http://www.fileformat.info/format/bmp/corion-rle8.htm
                if (bmp_line[0]!=0) { bmp_line += 2; } else
                if (bmp_line[1]==0) { bmp_line += 2; bmp_y_pos--; } else
                if (bmp_line[1]==1) return; else
                if (bmp_line[1]==2) // delta
                {
                    bmp_y_pos -= bmp_line[3];
                    if (bmp_line[3]) // skip on x+y
                    {
                        // fake the bitmap data so that it will draw a transparent line
                        // with the same size as the part skipped horizontally
                        bmp_line += 2;
                    }
                    else // skip on yonly
                    {
                        bmp_line += 4;
                    }
                }
                else bmp_line = bmp_line + ((bmp_line[1] + 1) & ~1) + 2;
                if (y<0) return;
                if (bmp_line>(uint8_t*)(bmp+bmp->image_size)) return;
            }
            if (y != bmp_y_pos) continue;
            if (bmp_line[0]==0 && bmp_line[1]==2 && bmp_line[3]) continue; // this line is just a vertical skip

            uint8_t* bmp_col = bmp_line; // store the actual position inside the bitmap
            int bmp_x_pos_end = bmp_col[0]; // store the end of the line
            uint8_t bmp_color = bmp_col[1]; // store the actual color to use
            if (y > 0 && bmp_col[-1] == 2 && bmp_col[-2] == 0) bmp_color = 0; // if previous line was a x-y skip, use transparent color
            for (xs = x0; xs < (x0 + w); xs++)
            {
                x = COERCE((int)((xs-x0)*bmp->width/w), BMP_W_MINUS, BMP_W_PLUS-1);

                while (x>=bmp_x_pos_end) {
                    // skip to this position
                    if (bmp_col>(uint8_t*)(bmp+bmp->image_size)) break;
                    bmp_col+=2;
                    if (bmp_col>(uint8_t*)(bmp+bmp->image_size)) break;
                    if (bmp_col[0]==0)
                    {
                        if (bmp_col[1] == 0)
                        {
                            bmp_color = 0;
                            bmp_x_pos_end = bmp->width;
                            break; // end of line
                        }
                        else if (bmp_col[1] == 2) // delta
                        {
                            bmp_color = COLOR_RED;
                            bmp_col += 2;
                        }
                        else if (bmp_col[1] > 2) // uncompressed data
                        {
                            bmp_color = bmp_col[2];
                            bmp_x_pos_end += bmp_col[1];
                            bmp_col += ((bmp_col[1] + 1) & ~1);
                        }
                    }
                    else // RLE data
                    {
                        bmp_x_pos_end += bmp_col[0];
                        bmp_color = bmp_col[1];
                    }
                }
                BMP_DRAW_PIX;
            }
        }
    }
}

// built-in fonts found by Pel
// http://groups.google.com/group/ml-devel/browse_thread/thread/aec4c80eef1cdd6a
// http://chdk.setepontos.com/index.php?topic=6204.0

// quick sanity test
static int bfnt_ok()
{
    int* codes = (int*) BFNT_CHAR_CODES;
    int i;

    // for cameras that don't have built-in fonts, e.g. 200D,
    // we return failure.  This means very early printing won't work.
    // It's okay after RBF fonts are initialised.
    //
    // SJE FIXME - get this working properly, maybe embed
    // a bitmap font into autoexec.bin?
    if (BFNT_CHAR_CODES == 0)
        return 0;

    for (i = 0; i < 20; i++)
        if (codes[i] != 0x20+i)
            return 0;

    int* off = (int*) BFNT_BITMAP_OFFSET;
    if (off[0] != 0)
        return 0;

    for (i = 1; i < 20; i++)
        if (off[i] <= off[i-1])
            return 0;

    return 1;
}

// are all char codes in ascending order, for binary search?
static uint8_t* bfnt_find_char(int code)
{
    if (code < 0) // that's a ML icon
    {
        code = -code-1;
        if (code > NUM_ML_ICONS-1) return 0;
        extern canon_font_body_t menu_icons_body;
        return (uint8_t*) &menu_icons_body.bitmaps[code];
    }
    int n = (BFNT_BITMAP_OFFSET - BFNT_CHAR_CODES) / 4;
    int* codes = (int*) BFNT_CHAR_CODES;
    int* off = (int*) BFNT_BITMAP_OFFSET;

    if (code >= 0x20 && code <= 'z')
    {
        return (uint8_t*) (BFNT_BITMAP_DATA + off[code - 0x20]);
    }

    int i;
    for (i = 0; i < n; i++)
        if (codes[i] == code)
            return (uint8_t*) (BFNT_BITMAP_DATA + off[i]);
    return 0;
}

// returns width
int bfnt_draw_char(int c, int px, int py, int fg, int bg)
{
    // It seems to me that c is used in three different ways.
    //
    // If a small positive integer, bfnt_find_char() uses
    // it as an index into an array.
    //
    // If a negative integer, this signals it's one of the
    // ML defined icon characters, in ico.c.
    //
    // Otherwise, it's implicitly a pointer address,
    // which is searched for in some Canon struct, within
    // bfnt_find_char().
    //
    // Digic >= 7 (maybe 6?) doesn't have Canon bitmap
    // fonts, so on those platforms we can only handle
    // the negative case.
    //
    // FIXME this is not the best way to communicate that intent,
    // perhaps a different top-level function for drawing ML icons?

    // if c < 0 we can always proceed as these are built-in via ico.c
    if (c >= 0 && !bfnt_ok())
    {
        #ifndef PYCPARSER   /* circular dependency */
        bmp_printf(FONT_SMALL, 0, 0, "font addr bad");
        #endif
        return 0;
    }

#ifdef CONFIG_40D
    //isLower((char)c)
    if(c >= 'a' && c <= 'z') { c += 1; }
#endif

    uint8_t * const bvram = bmp_vram();

    uint16_t* chardata = (uint16_t*) bfnt_find_char(c);
    if (!chardata) return 0;
    uint8_t* buff = (uint8_t*)(chardata + 5);
    int ptr = 0;

    int cw  = chardata[0]; // the stored bitmap width
    int ch  = chardata[1]; // the stored bitmap height
    int crw = chardata[2]; // the displayed character width
    int xo  = chardata[3]; // X offset for displaying the bitmap
    int yo  = chardata[4]; // Y offset for displaying the bitmap
    int bb    = cw / 8 + (cw % 8 == 0 ? 0 : 1); // calculate the byte number per line

    //~ bmp_printf(FONT_SMALL, 0, 0, "%x %d %d %d %d %d %d", chardata, cw, ch, crw, xo, yo, bb);

    if (crw+xo > 100) return 0;
    if (ch+yo > 50) return 0;

    if (bg != NO_BG_ERASE)
    {
        bmp_fill(bg, px, py, crw+xo+3, 40);
    }

    int i,j,k;
    for (i = 0; i < ch; i++)
    {
        for (j = 0; j < bb; j++)
        {
            for (k = 0; k < 8; k++)
            {
                if (j*8 + k < cw)
                {
                    if ((buff[ptr+j] & (1 << (7-k))))
                        #ifdef CONFIG_VXWORKS
                        bmp_putpixel_fast(bvram, px+j*8+k+xo, py + (i+yo)*(c < 0 ? 1 : 2), fg);
                        #else
                        bmp_putpixel_fast(bvram, px+j*8+k+xo, py+i+yo, fg);
                        #endif
                }
            }
        }
        ptr += bb;
    }
    return crw;
}

int bfnt_char_get_width(int c)
{
    if (!bfnt_ok())
    {
        #ifdef FEATURE_VRAM_RGBA
            /**
             * kitor: This allows drawing ML icons, which are handled as BMP
             * font chars with negative indexes. bfnt_find_char will fail when
             * bfnt is not initialized.
             */
            if (c < 0) {
                return 40;
            }
        #endif
        // 200D and similar cams don't have built-in fonts,
        // so we can't display an error using them...
        // FIXME SJE this should probably be a guard based on a feature flag?
        if (BFNT_CHAR_CODES != 0)
            bmp_printf(FONT_SMALL, 0, 0, "font addr bad");
        return 0;
    }

#ifdef CONFIG_40D
    //isLower((char)c)
    if(c >= 'a' && c <= 'z') { c += 1; }
#endif

    uint16_t* chardata = (uint16_t*) bfnt_find_char(c);
    if (!chardata) return 0;
    int crw = chardata[2]; // the displayed character width
    return crw;
}

/*
void bfnt_puts_utf8(int* s, int x, int y, int fg, int bg)
{
    while (*s)
    {
        x += bfnt_draw_char(*s, x, y, fg, bg);
        s++;
    }
}*/


#if 0
void
bfnt_test()
{
    while(1)
    {
        canon_gui_disable_front_buffer();

        int n = (BFNT_BITMAP_OFFSET - BFNT_CHAR_CODES) / 4;
        int* codes = (int*) BFNT_CHAR_CODES;

        int c = 0;
        while(c <= n) {
            for (int i = 0; i < 5; i++)
            {
                for (int j = 0; j < 10; j++)
                {
                    bfnt_draw_char(codes[c], j*70, i*80+20, COLOR_WHITE, COLOR_BLACK);
                    bmp_printf(FONT_SMALL, j*70, i*80, "%x", codes[c]);
                    c++;
                }
            }
            msleep(2000);
            clrscr();
        }
    }
}
#endif

void bmp_flip(uint8_t* dst, uint8_t* src, int voffset)
{
    ASSERT(src)
    ASSERT(dst)
    if (!dst) return;
    int i,j;

    int H_LO = hdmi_code >= 5 ? BMP_H_MINUS : 0;
    int H_HI = hdmi_code >= 5 ? BMP_H_PLUS : 480;

    int W_LO = hdmi_code >= 5 ? BMP_W_MINUS : 0;
    int W_HI = hdmi_code >= 5 ? BMP_W_PLUS : 720;

    for (i = H_LO; i < H_HI; i++) // -30 ... 510
    {
        int i_mod = H_HI + H_LO - i + voffset - 1; // 510 ... -30
        while (i_mod < H_LO) i_mod += (H_HI - H_LO);
        while (i_mod >= H_HI) i_mod -= (H_HI - H_LO);

        for (j = W_LO; j < W_HI; j++) // -120 ... 840
        {
            dst[BM(j,i)] = src[BM(W_HI + W_LO - j, i_mod)]; // 840 ... -120
        }
    }
}

void bmp_flip_ex(uint8_t* dst, uint8_t* src, uint8_t* mirror, int voffset)
{
    ASSERT(src)
    ASSERT(dst)
    ASSERT(mirror)
    if (!dst) return;
    int i,j;

    int H_LO = hdmi_code >= 5 ? BMP_H_MINUS : 0;
    int H_HI = hdmi_code >= 5 ? BMP_H_PLUS : 480;

    int W_LO = hdmi_code >= 5 ? BMP_W_MINUS : 0;
    int W_HI = hdmi_code >= 5 ? BMP_W_PLUS : 720;

    for (i = H_LO; i < H_HI; i++) // -30 ... 510
    {
        int i_mod = H_HI + H_LO - i + voffset - 1; // 510 ... -30
        while (i_mod < H_LO) i_mod += (H_HI - H_LO);
        while (i_mod >= H_HI) i_mod -= (H_HI - H_LO);

        for (j = W_LO; j < W_HI; j++) // -120 ... 840
        {
            uint8_t m = mirror[BM(j,i)];
            uint8_t b = dst[BM(j,i)];
            if (m && (m == b) && !(m & 0x80)) { /* zebras here, do nothing */ }
            else dst[BM(j,i)] = src[BM(W_HI + W_LO - j, i_mod)]; // 840 ... -120
        }
    }
}

static void palette_disable(uint32_t disabled)
{
    #if defined(CONFIG_VXWORKS) || defined(FEATURE_VRAM_RGBA)
    return; // see set_ml_palette
    #endif

    if(disabled)
    {
        for (int i = 0; i < 0x100; i++)
        {
            EngDrvOut(LCD_Palette[i*3], 0x00FF0000);
            EngDrvOut(LCD_Palette[i*3+0x300], 0x00FF0000);
        }
    }
    else
    {
        for (int i = 0; i < 0x100; i++)
        {
            EngDrvOut(LCD_Palette[i*3], LCD_Palette[i*3 + 2]);
            EngDrvOut(LCD_Palette[i*3+0x300], LCD_Palette[i*3 + 2]);
        }
    }
}
//~ #endif


static int _bmp_muted = false;
static int _bmp_unmuted = false;
int bmp_is_on() { return !_bmp_muted; }

void bmp_on()
{
    if (!_bmp_unmuted) 
    {
        palette_disable(0);
        _bmp_muted = false; _bmp_unmuted = true;
    }
}

void bmp_off()
{
    if (!_bmp_muted)
    {
        _bmp_muted = true; _bmp_unmuted = false;
        palette_disable(1);
    }
}

void bmp_mute_flag_reset()
{
    _bmp_muted = 0;
    _bmp_unmuted = 0;
}

/* for menu: scale the BMP overlay by 128/denx and 128/deny */
void bmp_zoom(uint8_t* dst, uint8_t* src, int x0, int y0, int denx, int deny)
{
    ASSERT(src);
    ASSERT(dst);
    if (!dst) return;
    int i,j;
    
    // only used for menu => 720x480
    static int16_t js_cache[720];
    
    for (j = 0; j < 720; j++)
        js_cache[j] = (j - x0) * denx / 128 + x0;
    
    for (i = 0; i < 480; i++)
    {
        int is = (i - y0) * deny / 128 + y0;
        uint8_t* dst_r = &dst[BM(0,i)];
        uint8_t* src_r = &src[BM(0,is)];
        
        if (is >= 0 && is < 480)
        {
            for (j = 0; j < 720; j++)
            {
                int js = js_cache[j];
                dst_r[j] = likely(js >= 0 && js < 720) ? src_r[js] : 0;
            }
        }
        else
            bzero32(dst_r, 720);
    }
}

void *bmp_lock = NULL;

/* diagnostics from init.c */
extern void boot_log(const char *msg);
extern void boot_log_hex(const char *label, unsigned int v);

static void bmp_init(void* unused)
{
    /* Probe the low-RAM area the SysIF veneer table jumps into.  0x2A44 is
     * where CreateRecursiveLock's kernel opcode-8 dispatch lands; reading it
     * tells us whether that code is really mapped in before we commit. */
    boot_log_hex("07a  wr@2A44", *(volatile unsigned int *)0x2A44);
    boot_log_hex("07a2 wr@2A48", *(volatile unsigned int *)0x2A48);

#ifdef CONFIG_BMP_LOCK_NOP
    /* CreateRecursiveLock(NULL) faults: the KerRLock wrapper at 0xFE7A9250
     * dispatches opcode 8 through the ROM table at 0xFE7AF368.  Skip it and
     * keep bmp_lock NULL; BMP_LOCK is compiled out for the same reason. */
    boot_log("07b1 lock skipped");
    /* bmp_lock stays NULL here, so the ASSERT below must be skipped too -
     * it would either spin forever or jump into the assert handler. */
#else
    boot_log("07b1 CreateRecursiveLock");
    bmp_lock = CreateRecursiveLock(NULL);
    boot_log("07b2 lock ok");
    ASSERT(bmp_lock)
#endif
    /* Step 95: the mirror is allocated AFTER the indexed buffer below, not
     * here.  Both requests are BMP_VRAM_SIZE (518400 B) and both now come
     * from _AllocateMemory, the pool that serves this body's large blocks.
     * Order matters: bmp_vram_indexed is the layer the menu, the histogram
     * and every overlay actually draw into, so it must win the race for
     * memory.  The mirror is the newer, optional request; if the pool can
     * only serve one of them, the port degrades to exactly its step 94
     * behaviour (no zebra, peaking or false colour) instead of losing the
     * menu.  That is the correct way round for a body whose allocator is
     * still only half mapped.
     *
     * The call itself lives at the end of this function, tagged 07b3. */
#ifdef FEATURE_VRAM_RGBA
    boot_log_hex("07b5 BMP_VRAM_SIZE", (unsigned int) BMP_VRAM_SIZE);

    /* Where the 518 KB VRAM mirror comes from.
     *
     * Not from malloc(): the DryOS pool on this body is only ~800 KB in total
     * (0xC3210 with 0x1A408 already used at this point) and mem.c's malloc
     * entry reserves 384 KB of it, so choose_allocator() rejects the request
     * there and moves down the table - into allocator entries whose Canon
     * calls are stubs copied from 5D4 and are wrong here:
     *
     *   GetMemoryInformation (0xFE3F4130) - called with two int* arguments,
     *     but the kernel routine behind it pushes r0..r3 and keeps all four,
     *     so r2/r3 (stack garbage) get used as pointers.  Faults on the spot:
     *     the boot log stopped right here, before 07d1 could be written.
     *   GetSizeOfMaxRegion (0xFE3F4138) - not a veneer at all: "bx pc ; nop ;
     *     b 0xFE73F858", and that target is a 64-bit divide helper.
     *
     * _AllocateMemory is different: 0xFE3F4510 is a normal "e51ff004 +
     * opcode 0x10EB" entry and its pool is a separate, much larger one, so
     * take the buffer straight from there.  No free-space query, no search
     * through the table, nothing that can jump into unverified code. */
    {
        extern void *_AllocateMemory(size_t size);

        boot_log("07c1 Amem request");
        void *am = _AllocateMemory(BMP_VRAM_SIZE);
        boot_log_hex("07d4 Amem buf", (unsigned int) am);
        bmp_vram_indexed = am;
    }
    boot_log_hex("07b6 indexed buf", (unsigned int) bmp_vram_indexed);
    // initialise to transparent, this allows us to draw over
    // existing screen, rather than replace it, due to checks
    // in refresh_yuv_from_rgb()
    if (bmp_vram_indexed != NULL)
        memset(bmp_vram_indexed, COLOR_TRANSPARENT_BLACK, BMP_VRAM_SIZE);
    else
        ASSERT(1);
#endif

    /* Step 95: the mirror, second in line for memory - see the note above.
     * Failure here is survivable and reported: ovl_mirror_ok stays 0, the
     * 自省 page shows 镜像 = 无, and the three overlays that need it stay
     * silent exactly as they did before this step. */
    boot_log("07b3 bvram_mirror_init");
    bvram_mirror_init();
    boot_log("07b4 mirror ok");

    boot_log("07b7 _update_vram_params");
    _update_vram_params();
    boot_log("07b8 vram params ok");
}

INIT_FUNC("bmp_init", bmp_init);
