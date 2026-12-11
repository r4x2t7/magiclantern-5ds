/** \file
 * Big file that needs to be splitted by features
 *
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

#include "zebra.h"
#include "vectorscope.h"
#include "electronic_level.h"
#include "dryos.h"
#include "bmp.h"
#include "version.h"
#include "config.h"
#include "menu.h"
#include "property.h"
#include "gui.h"
#include "lens.h"
#include "math.h"
#include "beep.h"
#include "raw.h"
#include "shoot.h"
#include "focus.h"
#include "lvinfo.h"
#include "powersave.h"

#include "imgconv.h"
#include "falsecolor.h"
#include "vram.h"
#include "histogram.h"
#include "histogram.h"

/* todo: move battery stuff in battery.c */
#include "battery.h"

#ifdef FEATURE_LCD_SENSOR_SHORTCUTS
#include "lcdsensor.h"
#endif

extern uint32_t ml_refresh_display_needed;

#if defined(FEATURE_RAW_HISTOGRAM) || defined(FEATURE_RAW_ZEBRAS) || defined(FEATURE_RAW_SPOTMETER)
#define FEATURE_RAW_OVERLAYS
#endif


#define DIGIC_ZEBRA_REGISTER 0xC0F140cc

// those colors will not be considered for histogram (so they should be very unlikely to appear in real situations)
#define MZ_WHITE 0xFE12FE34
#define MZ_BLACK 0x00120034
#define MZ_GREEN 0xB68DB69E

// spotmeter_formula modes
#define SPTMTR_F_RGB_PERCENT 4

#ifdef CONFIG_KILL_FLICKER // this will block all Canon drawing routines when the camera is idle 
extern int kill_canon_gui_mode;
#endif                      // but it will display ML graphics




static void waveform_init();
//~ static void histo_init();
static void do_disp_mode_change();
static void show_overlay();
static void transparent_overlay_from_play();
static void transparent_overlay_offset_clear(void* priv, int delta);
//~ static void draw_histogram_and_waveform();
static void schedule_transparent_overlay();
//~ static void defish_draw();
//~ static void defish_draw_lv_color();
static int zebra_color_word_row(int c, int y);
static void spotmeter_step();
static int zebra_rgb_color(int underexposed, int clipR, int clipG, int clipB, int y);
static int zebra_rgb_solid_color(int underexposed, int clipR, int clipG, int clipB);

//~ static void defish_draw_play();

extern void zoom_sharpen_step();
extern void bv_auto_update();

void lens_display_set_dirty();
void update_disp_mode_bits_from_params();
//~ void uyvy2yrgb(uint32_t , int* , int* , int* , int* );
int toggle_disp_mode();
static void toggle_disp_mode_menu(void *priv, int delta);

// in movie mode: skip the 16:9 bar when computing overlays
// in photo mode: compute the overlays on full-screen image
int FAST get_y_skip_offset_for_overlays()
{
    // in playback mode, and skip 16:9 bars for movies, but cover the entire area for photos
    if (!lv) return is_pure_play_movie_mode() ? os.off_169 : 0;

    // in liveview, try not to overlap top and bottom bars
    int off = 0;
    if (lv && is_movie_mode() && video_mode_resolution <= 1) off = os.off_169;
    int t = get_ml_topbar_pos();
    int b = get_ml_bottombar_pos();
    int mid = os.y0 + (os.y_ex >> 1);
    if (t < mid && t + 25 > os.y0 + off) off = t + 25 - os.x0;
    if (t > mid) b = MIN(b, t);
    if (b < os.y_max - off) off = os.y_max - b;
    return off;
}

int FAST get_y_skip_offset_for_histogram()
{
    // in playback mode, and skip 16:9 bars for movies, but cover the entire area for photos
    if (!lv) return is_pure_play_movie_mode() ? os.off_169 : 0;

    // in liveview, try not to overlap top and bottom bars
    int off = 0;
    if (lv && is_movie_mode() && video_mode_resolution <= 1) off = os.off_169;
    return off;
}

static int is_zoom_mode_so_no_zebras() 
{ 
    if (!lv) return 0;
    if (lv_dispsize == 1) return 0;     /* always on in x1 */
    if (lv_dispsize > 5) return 1;      /* always disable in x10 zoom and also in the special x1 mode from some recent models (0x81) */
    if (raw_lv_is_enabled()) return 0;  /* exception: in raw mode we can record crop videos */
    
    return 1;
}

// true if LV image reflects accurate luma of the final picture / video
int lv_luma_is_accurate()
{
#ifdef CONFIG_BRINGUP_LUMA_GATE_BYPASS
    /* Step 74: on 5DS both inputs to this gate are still inherited 5D4
     * values.  get_expsim() reads _expsim from PROP_LIVE_VIEW_VIEWTYPE, which
     * has never been confirmed on this body; a 0 there silently disables
     * zebras, waveform and false colour while the histogram keeps drawing a
     * stale readout - exactly the reported symptom.  Force the gate open for
     * bring-up; OVL.TXT logs the RAW inputs so the real property can be
     * ported later from a measurement instead of a guess. */
    return 1;
#else
    if (is_movie_mode()) return 1;
    
    int digic_iso_gain_photo = get_digic_iso_gain_photo();
    return get_expsim() && digic_iso_gain_photo == 1024;
#endif
}

#ifdef FEATURE_SHOW_OVERLAY_FPS
static int show_lv_fps = 0; // for debugging
#endif

#define WAVEFORM_WIDTH 180
#define WAVEFORM_HEIGHT 120
#define WAVEFORM_FACTOR (1 << waveform_size) // 1, 2 or 4
#define WAVEFORM_OFFSET (waveform_size <= 1 ? 80 : 0)

#define WAVEFORM_FULLSCREEN (waveform_draw && waveform_size == 2)

CONFIG_INT("lv.disp.profiles", disp_profiles_0, 0);

static CONFIG_INT("disp.mode", disp_mode, 0);
static CONFIG_INT("disp.mode.a", disp_mode_a, 1);
static CONFIG_INT("disp.mode.b", disp_mode_b, 1);
static CONFIG_INT("disp.mode.c", disp_mode_c, 1);

/* Step 123: NOT a config item any more.
 *
 * `update_disp_mode_bits_from_params()` writes this from Canon's own
 * display-mode property - it is an output, a mirror of what the body is
 * currently doing, not a setting.  As a CONFIG_INT it was persisted on every
 * config_save(), so the card kept coming back with `disp.mode.x = 455`, then
 * 197, then 199, and three separate builds were spent correlating that number
 * with the histogram.  It was never a cause; it was a symptom of the config
 * system saving a variable nobody should be able to set.
 *
 * Plain RAM now: it still tracks Canon, and it never reaches the card. */
static int disp_mode_x = 1;

static CONFIG_INT( "transparent.overlay", transparent_overlay, 0);
static CONFIG_INT( "transparent.overlay.x", transparent_overlay_offx, 0);
static CONFIG_INT( "transparent.overlay.y", transparent_overlay_offy, 0);
static CONFIG_INT( "transparent.overlay.autoupd", transparent_overlay_auto_update, 0);
#ifdef FEATURE_GHOST_IMAGE
static int transparent_overlay_hidden = 0;
#endif

static CONFIG_INT( "global.draw",   global_draw, 3 );

/* Step 70: bring-up heartbeat.  The overlay tasks and their draw path are
 * compiled in, but nothing so far has proved on hardware that either task is
 * ever scheduled or that zebra_should_run() ever goes true.  B2.TXT is an
 * 8 KB ring that the park dump overwrites within seconds, so a boot-time line
 * there is useless.  These counters live in RAM and are read out by the park
 * task into the separate OVL.TXT file, which nothing else writes. */
volatile uint32_t ovl_hiprio_beat;   /* livev_hipriority_task loop iterations */
volatile uint32_t ovl_loprio_beat;   /* livev_lopriority_task loop iterations */
volatile uint32_t ovl_draw_call;     /* draw_zebra_and_focus() calls */
volatile uint32_t ovl_draw_pass;     /* ...that passed get_global_draw() */

/* Step 131: the frame both scans read for this pass.  Set once at the top of
 * draw_zebra_and_focus() from lvp_scan_ptr(), which invalidates the cached view
 * and returns it only when the alias has been measured on a live frame.  Both
 * the zebra and the peaking scan read it hundreds of thousands of times, so
 * this is the difference between one bus transaction per sample and one per
 * cache line. */
static uint8_t *g_scan_base;
volatile uint32_t ovl_should_run_hit;/* ...where zebra_should_run() was true */

/* Step 93: the gap between ovl_should_run_hit and ovl_draw_call.
 *
 * The 2026-12-07 card read shouldrun_hit = 0x740 with draw_call = 0.  1856
 * passes through zebra_should_run() and not one entry into the draw function
 * leaves exactly one stretch of code to blame: the tail of the hiprio loop
 * between "the gate said yes" and "call draw_zebra_and_focus()".  These four
 * counters split that stretch so the next run names the line instead of the
 * region.  All of them are plain increments on the draw path - no Canon
 * state, no allocation - so they cannot change what the pipeline does. */
volatile uint32_t ovl_loop_iter;     /* TASK_LOOP passes, before any gate */
volatile uint32_t ovl_reached_draw;  /* passes that reached the draw branch */
volatile uint32_t ovl_lv_gate;       /* ...with lv != 0 (the upstream condition) */
volatile uint32_t ovl_lv_fallback;   /* ...with lv == 0, liveview_display_idle() stood in */
volatile uint32_t ovl_mz_gate;       /* passes diverted into the magic-zoom branch */
volatile uint32_t ovl_bvram_null;    /* draw_zebra_and_focus() found no bmp_vram */

/* Step 95: the one gate that was never counted, and the one that mattered.
 *
 * draw_zebra_and_focus() bails out twice before it draws anything:
 *
 *     if (!bvram)        { ovl_bvram_null++; return 0; }   <- counted since 93
 *     if (!bvram_mirror)            return 0;              <- counted now
 *
 * The second one had no counter, and platform/5DS.114/features.h defines
 * CONFIG_BVRAM_MIRROR_SKIP, which makes bvram_mirror_init() return without
 * allocating anything.  So bvram_mirror has been NULL on every build so far,
 * and zebra, focus peaking and false colour have all been returning on that
 * line before touching a pixel - while the histogram and the spotmeter, which
 * never read the mirror, kept working.  That is the whole reported symptom.
 *
 * ovl_mirror_null counts the bails so the next card read confirms it instead
 * of inferring it, and ovl_mirror_ok records whether the allocation ever
 * succeeded (1) or is still missing (0). */
volatile uint32_t ovl_mirror_null;   /* draw_zebra_and_focus() found no mirror */
volatile uint32_t ovl_mirror_ok;     /* bvram_mirror was non-NULL at draw time */

/* Step 95: the flicker counter.
 *
 * "LV 一会儿是 ML 的一会儿是佳能的" is the hiprio loop's !zebra_should_run()
 * branch calling redraw().  redraw() is fake_simple_button(MLEV_REDRAW), i.e.
 * a full screen wipe back to Canon's own OSD; the next time the gate opens the
 * overlays come back.  zebra_should_run() is a *drawing* predicate built from
 * Canon internals (gui_state, CURRENT_GUI_MODE, job_state_ready_to_take_pic,
 * LiveViewApp_dialog) and it flaps; every flap used to cost a screen wipe plus
 * a 500 ms sleep.  These two counters say how often the loop wanted to wipe
 * and how often the wipe was skipped because LiveView was in fact still up. */
volatile uint32_t ovl_gate_false;    /* !zebra_should_run() with LV still up */
volatile uint32_t ovl_redraw_skip;   /* ...where the destructive redraw was skipped */
volatile uint32_t ovl_zd_ok;         /* draw_zebras(): `zd` was true, body ran */

/* Step 97: the last stretch - "it drew" versus "it drew something visible".
 *
 * The 2026-12-07 23:31 card read settles step 95 completely: mirror_ptr is a
 * real address, mirror_null is 0, mirror_ok is 1096 and zd_ok is 365.  So
 * draw_zebras() has been running its body a third of a thousand times and the
 * screen still showed nothing.  Between "the body ran" and "a pixel changed"
 * there are exactly two questions, and these two counters answer both:
 *
 *   ovl_zebra_words - how many 4-pixel words the luma test actually painted.
 *     Zero means the Y byte read from the LV frame never crossed either
 *     threshold, i.e. the sampling geometry is wrong.  Non-zero means the
 *     decision was made and the pixels went somewhere.
 *
 *   ovl_zebra_buf - the address those pixels went to.  On a DIGIC 6 body the
 *     overlay is an 8-bit palette-index surface (bmp_vram_indexed, 960x540),
 *     and refresh_yuv_from_rgb() is what turns it into the RGBA layer the
 *     compositor shows.  draw_zebras() used bmp_vram_real(), which on this
 *     body is rgb_vram_info->bitmap_data - the *RGBA* surface, 32 bits per
 *     pixel.  Writing 16-bit YUV colour words into it is neither the right
 *     buffer nor the right format, and the next 20 Hz refresh overwrote the
 *     whole thing anyway.  bmp_vram() is the indexed buffer, and the packing
 *     in this file (BMPPITCH bytes per row, four palette bytes per word,
 *     `c | c << 8`) has been written for it all along.
 */
volatile uint32_t ovl_zebra_words;   /* words painted by the last draw_zebras() */
volatile uint32_t ovl_zebra_buf;     /* ...and the buffer they went into */

/* Step 100: the four numbers that say *why* zebra_words is zero.
 *
 * The 2026-12-08 card read gave draw_call == draw_pass == 0x8F5, zd_ok = 0x2D4,
 * bvram_null = 0, mirror_null = 0 and zebra_words = 0: every gate open, not one
 * pixel painted.  That leaves exactly two possibilities - the threshold was
 * above anything in the frame, or the luma the loop reads is not the luma the
 * histogram sees - and these separate them without another guess.
 *
 *   ovl_zebra_hi / _lo  the zlh / zll actually used, after the /100*255 mapping
 *   ovl_zebra_lvmax     brightest luma byte the loop found
 *   ovl_zebra_lvmin     darkest
 *
 * If lvmax is under hi, the frame simply has no blown highlights and the
 * threshold is the answer.  If lvmax is near zero on a bright scene, the loop is
 * reading the wrong buffer.  Written every pass, plain stores, no Canon. */
volatile uint32_t ovl_zebra_hi;
volatile uint32_t ovl_zebra_lo;
volatile uint32_t ovl_zebra_lvmax;
volatile uint32_t ovl_zebra_lvmin;
volatile uint32_t ovl_zebra_cs;      /* which of the two branches actually ran */

/* Step 102: why a pass that walked the frame sampled nothing.
 *
 * The 19:09 card is unambiguous: zebra_max = 0, zebra_min = 255 (both
 * initialisers), zebra_words = 0, while peak_nover = 7183 - i.e. the peaking
 * Laplacian cleared its threshold on 7183 pixels and every single one was then
 * refused by the occupancy guards, and the zebra loop never reached its luma
 * read at all.  The three guards sit *before* the sampling, so a full-frame
 * rejection is indistinguishable from a dead loop on the rear screen.
 *
 *   zg_total  pixels the loop walked
 *   zg_g1     refused because the overlay layer was already non-zero
 *   zg_g2     refused because the row below was already non-zero
 *   zg_g3     refused because the mirror had bit 7 set (cropmark ownership)
 *   zg_ran    reached the luma test
 *   zg_bp0    first overlay word seen this pass
 *   zg_mp0    first mirror word seen this pass
 *
 * zg_g1 == zg_total with zg_bp0 != 0 means the "indexed" layer is not an empty
 * OSD surface on this body but a full copy of the frame - which is exactly what
 * a DIGIC 6 port would look like if refresh_yuv_from_rgb() were being fed the
 * picture rather than only the overlays. */
volatile uint32_t ovl_zg_total;
volatile uint32_t ovl_zg_g1;
volatile uint32_t ovl_zg_g2;
volatile uint32_t ovl_zg_g3;
volatile uint32_t ovl_zg_ran;
volatile uint32_t ovl_zg_hi;      /* Step 117: block averages over the threshold */
volatile uint32_t ovl_zg_bp0;
volatile uint32_t ovl_zg_mp0;

/* Step 100: the same three questions for focus peaking, which fails
 * differently.  Its threshold is adaptive, so "nothing drawn" can mean the
 * adaptive loop has not converged, the dirty-pixel buffer could not be
 * allocated, or the Laplacian found nothing - and the 2026-12-08 card cannot
 * tell those apart. */
volatile uint32_t ovl_peak_words;    /* focus_found_pixel() calls that painted */
volatile uint32_t ovl_peak_thr;      /* the adaptive threshold in use */
volatile uint32_t ovl_peak_nover;    /* pixels that cleared it */
volatile uint32_t ovl_peak_alloc;    /* 1 = dirty_pixels could not be malloc'd */
volatile uint32_t ovl_peak_ntotal;   /* samples the Laplacian walked */
volatile uint32_t ovl_peak_gm;       /* Step 102: refused by the mirror bit-7 test */

/* Step 105: the brightest luma the last pass saw, so the next pass can keep
 * its threshold below it.  255 until a real measurement exists. */
static int zebra_prev_lvmax = 255;

#define ZEBRAS_IN_QUICKREVIEW (global_draw > 1)
#define ZEBRAS_IN_LIVEVIEW (global_draw & 1)

static CONFIG_INT( "zebra.draw",    zebra_draw, 1 );
#ifdef FEATURE_ZEBRA_FAST
static CONFIG_INT( "zebra.colorspace",    zebra_colorspace,   2 );// luma/rgb/lumafast
#else
static CONFIG_INT( "zebra.colorspace",    zebra_colorspace,   0 );// luma/rgb/lumafast
#endif
/* Step 100: 99 -> 90.  Step 101: 90 -> 80.
 *
 * 99 is upstream's default and it maps to zlh = 99*255/100 - 1 = 251, i.e.
 * "only the last four levels out of 255".  On a 5D3 the LV buffer really does
 * reach 255 on a blown highlight, so 251 is a tight, correct threshold.  This
 * body's does not: the 2026-12-08 card's histogram put its mode at bin 123 of
 * 128 and left bin 127 empty, so the brightest thing in the frame was somewhere
 * in 246..251 - below 251, which is why zebra_words read 0 while every gate in
 * get_global_draw() was open (zd_ok = 724, zebra_words = 0).
 *
 * 90 -> 229 was still a guess, and it was the wrong side of the answer.  The
 * 19:09 card measured it: `hist_peak` at bin 85 of 128 (luma ~170) with bin 127
 * empty again, and the geometry fields show the reader is aimed correctly
 * (bm2lv 2048/2048 + 240,60 over a 1920x1080 LV frame - a 1440x960 window
 * centred in the picture).  So this body's LV luma tops out near 200, not 255.
 *
 * 70 -> 177, and the zebra appeared - so the reader was aimed correctly all
 * along and the whole "this body's luma tops out at 200" theory was an artefact
 * of a frozen buffer (fixed in step 104).
 *
 * Step 114: 70 -> 90 (228).  The 22:27 dump finally has a clean measurement -
 * zebra_max = 255, hist_bin127 = 12182 of 86400 - so this body is full range
 * after all, and at 177 the zebra hatched 65% of the frame (27993 of 36716
 * samples).  A zebra that covers two thirds of the picture is not a clipping
 * warning, it is a filter.  228 marks the top 10% of the range, which on a
 * correctly exposed frame is the highlight and nothing else. */
static CONFIG_INT( "zebra.thr.hi",    zebra_level_hi, 80 );
static CONFIG_INT( "zebra.thr.lo",    zebra_level_lo, 0 );
static CONFIG_INT( "zebra.rec", zebra_rec,  1 );
static CONFIG_INT( "zebra.raw.under", zebra_raw_underexposure,  1 );

#define MZ_ZOOM_WHILE_RECORDING 1
#define MZ_ZOOMREC_N_FOCUS_RING 2
#define MZ_TAKEOVER_ZOOM_IN_BTN 3
#define MZ_ALWAYS_ON            4
static CONFIG_INT( "zoom.overlay", zoom_overlay_enabled, 0);
static CONFIG_INT( "zoom.overlay.trig", zoom_overlay_trigger_mode, MZ_TAKEOVER_ZOOM_IN_BTN);
static CONFIG_INT( "zoom.overlay.size", zoom_overlay_size, 1);
static CONFIG_INT( "zoom.overlay.x", zoom_overlay_x, 1);
#ifdef CONFIG_5D3
static CONFIG_INT( "zoom.overlay.pos", zoom_overlay_pos, 4); // less flicker when MZ is at the bottom
#else
static CONFIG_INT( "zoom.overlay.pos", zoom_overlay_pos, 1);
#endif
static CONFIG_INT( "zoom.overlay.split", zoom_overlay_split, 0);

int get_zoom_overlay_trigger_mode() 
{ 
#ifdef FEATURE_MAGIC_ZOOM
    if (!get_global_draw()) return 0;
    if (!zoom_overlay_enabled) return 0;
    return zoom_overlay_trigger_mode;
#else
    return 0;
#endif
}

int get_zoom_overlay_trigger_by_focus_ring()
{
#ifdef FEATURE_MAGIC_ZOOM
    int z = get_zoom_overlay_trigger_mode();
    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    return z == 2 || z == 3;
    #else
    return z == 2;
    #endif
#else
    return 0;
#endif
}

static int get_zoom_overlay_trigger_by_halfshutter()
{
#ifdef FEATURE_MAGIC_ZOOM
    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    int z = get_zoom_overlay_trigger_mode();
    return z == 1 || z == 3;
    #else
    return 0;
    #endif
#else
    return 0;
#endif
}

static int zoom_overlay_triggered_by_zoom_btn = 0;
static int zoom_overlay_triggered_by_focus_ring_countdown = 0;
static int is_zoom_overlay_triggered_by_zoom_btn() 
{ 
    if (!get_global_draw()) return 0;
    return zoom_overlay_triggered_by_zoom_btn;
}

static int zoom_overlay_dirty = 0;

int should_draw_zoom_overlay()
{
#ifdef FEATURE_MAGIC_ZOOM
    if (!lv) return 0;
    if (!zoom_overlay_enabled) return 0;
    if (!zebra_should_run()) return 0;
    if (EXT_MONITOR_RCA) return 0;
    if (hdmi_code >= 5) return 0;
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER) && !defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY)
    extern int display_broken_for_mz(); /* tweaks.c */
    if (display_broken_for_mz()) return 0;
    #endif
    
    if (zoom_overlay_size == 3 && video_mode_crop && is_movie_mode()) return 0;
    
    if (zoom_overlay_trigger_mode == 4) return true;

    #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    if (zoom_overlay_triggered_by_zoom_btn || zoom_overlay_triggered_by_focus_ring_countdown) return true;
    #else
    int zt = zoom_overlay_triggered_by_zoom_btn;
    int zm = get_zoom_overlay_trigger_mode();
    if (zt && (zm==1 || zm==2) && NOT_RECORDING) zt = 0; // in ZR and ZR+F modes, if triggered while recording, it should only work while recording
    if (zt || zoom_overlay_triggered_by_focus_ring_countdown) return true;
    #endif
#endif
    return false;
}

int digic_zoom_overlay_enabled()
{
    #ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN
    return zoom_overlay_size == 3 &&
        should_draw_zoom_overlay();
    #else
    return 0;
    #endif
}

int nondigic_zoom_overlay_enabled()
{
    return zoom_overlay_size != 3 &&
        should_draw_zoom_overlay();
}

static CONFIG_INT( "focus.peaking", focus_peaking, 1);
//~ static CONFIG_INT( "focus.peaking.method", focus_peaking_method, 1);
static CONFIG_INT( "focus.peaking.filter.edges", focus_peaking_filter_edges, 0); // prefer texture details rather than strong edges
static CONFIG_INT( "focus.peaking.thr", focus_peaking_pthr, 14); // per mille: 14 = 1.4% of samples, ~650 marks, a line drawing not a sprinkle
static CONFIG_INT( "focus.peaking.color", focus_peaking_color, 1); // Step 124: one colour. 7 graded the marks by edge strength, which read as "blue and red dots".
CONFIG_INT( "focus.peaking.grayscale", focus_peaking_grayscale, 0); // R,G,B,C,M,Y,cc1,cc2

#if defined(CONFIG_DISPLAY_FILTERS) && defined(FEATURE_FOCUS_PEAK_DISP_FILTER)
static CONFIG_INT( "focus.peaking.disp", focus_peaking_disp, 0); // display as dots or blended
#else
#define focus_peaking_disp 0
#endif

int focus_peaking_as_display_filter() 
{
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(FEATURE_FOCUS_PEAK_DISP_FILTER)
    return lv && focus_peaking && focus_peaking_disp;
    #else
    return 0;
    #endif
}

static CONFIG_INT( "waveform.draw", waveform_draw,
#ifdef CONFIG_4_3_SCREEN
1
#else
0
#endif
 );
static CONFIG_INT( "waveform.size", waveform_size,  0 );
static CONFIG_INT( "waveform.bg",   waveform_bg,    COLOR_ALMOST_BLACK ); // solid black

int histogram_or_small_waveform_enabled()
{
    return 
    (
        #ifdef FEATURE_HISTOGRAM
        (
            (hist_draw) &&
            #ifdef FEATURE_RAW_OVERLAYS
            !(RAW_HISTOBAR_ENABLED && can_use_raw_overlays_menu()) &&
            #endif
            1
        )
        ||
        #endif
        (waveform_draw && !waveform_size)
    )
    && get_expsim(); 
}

       CONFIG_INT( "clear.preview", clearscreen, 0);
static CONFIG_INT( "clear.preview.delay", clearscreen_delay, 1000); // ms
       //~ CONFIG_INT( "clear.preview.mode", clearscreen_mode, 0); // 2 is always

// keep old program logic
//~ #define clearscreen (clearscreen_enabled ? clearscreen_mode+1 : 0)

static CONFIG_INT( "spotmeter.size",        spotmeter_size, 5 );
static CONFIG_INT( "spotmeter.draw",        spotmeter_draw, 1 );
static CONFIG_INT( "spotmeter.formula",     spotmeter_formula, 0 ); // 0 percent, 1 IRE AJ, 2 IRE Piers
static CONFIG_INT( "spotmeter.position",        spotmeter_position, 1 ); // fixed / attached to AF frame

//~ static CONFIG_INT( "unified.loop", unified_loop, 2); // temporary; on/off/auto
//~ static CONFIG_INT( "zebra.density", zebra_density, 0); 
//~ static CONFIG_INT( "hd.vram", use_hd_vram, 0); 

/**
 * Normal BMP VRAM has its origin in 720x480 center crop
 * But on HDMI you are allowed to go back 120x30 pixels (BMP_W_MINUS x BMP_H_MINUS).
 * 
 * For mirror VRAM we'll keep the same addressing mode:
 * allocate full size (960x540) and use the pointer to 720x480 center crop.
 */


static uint8_t* bvram_mirror_start = 0;
static uint8_t* bvram_mirror = 0;
uint8_t* get_bvram_mirror() { return bvram_mirror; }
//~ #define bvram_mirror bmp_vram_idle()

#include "cropmarks.c"

PROP_HANDLER(PROP_LV_OUTPUT_TYPE)
{
    extern int ml_started;
#ifdef CONFIG_BRINGUP_NO_REDRAW_FROM_PROP
    /* 5DS bring-up (2026-12-06).
     *
     * The handler trace on the card ends with
     *     "0Qb=0x7A030030"  and no "0Qa"
     * i.e. entry 122, property 0x80030030 - this handler - returned never.
     * Its only statement is redraw(), which is fake_simple_button(MLEV_REDRAW),
     * and that walks Canon's GUI structures through the gui_main_struct
     * (0x4BD0) and gui_task_list (0xFCFC) addresses still taken from the 5D4;
     * neither value occurs anywhere in this ROM.  PropMgr dies inside the
     * button injection, and every display update on this body goes through
     * PropMgr - black screen, healthy ML.
     *
     * Keep the notification, drop the injection until those two globals are
     * found in the ROM. */
    (void)ml_started;
#else
    if (ml_started) redraw();
#endif
}

#ifdef CONFIG_VARIANGLE_DISPLAY
static volatile int lcd_position = 0;
static volatile int display_dont_mirror_dirty;
PROP_HANDLER(PROP_LCD_POSITION)
{
    if (lcd_position != (int)buf[0]) display_dont_mirror_dirty = 1;
    lcd_position = buf[0];
    redraw_after(100);
}
#endif

/* from powersave.c */
extern int idle_globaldraw_disable;

int get_global_draw() // menu setting, or off if 
{
#ifdef FEATURE_GLOBAL_DRAW
    
    #ifdef LV_OVERLAYS_MODE
        /* kitor: As checked on R180:
         *    0x0 - 1st overlays mode in LV (top+bottom)
         *    0x1 - above + sides
         *    0x2 - above + level
         *    0x3 - clean overlays
         *    0x6 - OlcApp? The screen like outside LV on DSLR
         * EOSM and 5D2 already used this value in the past, and it was also "3"
         * for clean overlays.
         */
        lv_disp_mode = LV_OVERLAYS_MODE != 3;
    #endif

    extern int ml_started;
    if (!ml_started) return 0;
    if (!global_draw) return 0;
    
    if (PLAY_MODE) return 1; // exception, always draw stuff in play mode
    
    #ifdef CONFIG_CONSOLE
    extern int console_visible;
    if (console_visible && !lv) return 0;
    #endif
    
    if (lv && ZEBRAS_IN_LIVEVIEW)
    {
        return 
            lv_disp_mode == 0 &&
            !idle_globaldraw_disable && 
            bmp_is_on() &&
            DISPLAY_IS_ON && 
            !RECORDING_H264_STARTING &&
            #ifdef CONFIG_KILL_FLICKER
            !(lv && kill_canon_gui_mode && !canon_gui_front_buffer_disabled() && !gui_menu_shown()) &&
            #endif
            !LV_PAUSED && 
            #ifdef CONFIG_5D3
            !(hdmi_code >= 5 && video_mode_resolution>0) && // unusual VRAM parameters
            #endif
            job_state_ready_to_take_pic();
    }
    
    if (!lv && ZEBRAS_IN_QUICKREVIEW)
    {
        return DISPLAY_IS_ON;
    }
#endif
    return 0;
}

int get_global_draw_setting() // whatever is set in menu
{
    return global_draw;
}

/** Store the waveform data for each of the WAVEFORM_WIDTH bins with
 * 128 levels
 */
#ifdef FEATURE_WAVEFORM
static uint8_t* waveform = 0;
#endif
#define WAVEFORM_UNSAFE(x,y) (waveform[(x) + (y) * WAVEFORM_WIDTH])
#define WAVEFORM(x,y) (waveform[COERCE((x), 0, WAVEFORM_WIDTH-1) + COERCE((y), 0, WAVEFORM_HEIGHT-1) * WAVEFORM_WIDTH])

/** Generate the histogram data from the YUV frame buffer.
 *
 * Walk the frame buffer two pixels at a time, in 32-bit chunks,
 * to avoid err70 while recording.
 *
 * Average two adjacent pixels to try to reduce noise slightly.
 *
 * Update the hist_max for the largest number of bin entries found
 * to scale the histogram to fit the display box from top to
 * bottom.
 */

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM) || defined(FEATURE_VECTORSCOPE)
#ifdef FEATURE_HISTOGRAM
static void hist_add_pixel(uint32_t pixel, int Y)
{
    if (histogram.is_rgb)
    {
        int R, G, B;
        //~ uyvy2yrgb(pixel, &Y, &R, &G, &B);
        COMPUTE_UYVY2YRGB(pixel, Y, R, G, B);
        // YRGB range: 0-255
        uint32_t R_level = (R * HIST_WIDTH) >> 8;
        uint32_t G_level = (G * HIST_WIDTH) >> 8;
        uint32_t B_level = (B * HIST_WIDTH) >> 8;
        
        histogram.hist_r[R_level & (HIST_WIDTH-1)]++;
        histogram.hist_g[G_level & (HIST_WIDTH-1)]++;
        histogram.hist_b[B_level & (HIST_WIDTH-1)]++;
    }
    
    /* luma component is always computed, since we need histogram.max */
    /* and it's much less expensive than RGB anyway */
    histogram.total_px++;
    uint32_t hist_level = (Y * HIST_WIDTH) >> 8;

    // Ignore the 0 bin.  It generates too much noise
    unsigned count = ++ (histogram.hist[ hist_level & (HIST_WIDTH-1)]);
    if( hist_level && count > histogram.max )
        histogram.max = count;
}
#endif

#ifdef FEATURE_WAVEFORM
static inline void waveform_add_pixel(int x, int Y)
{
    if (!waveform) return;
    uint8_t* w = &WAVEFORM(((x-os.x0) * WAVEFORM_WIDTH) / os.x_ex, (Y * WAVEFORM_HEIGHT) >> 8);
    if ((*w) < 250) (*w)++;
}
#endif

#if defined(FEATURE_HISTOGRAM)
static void
hist_build()
{
    struct vram_info * lv = get_yuv422_vram();
    uint32_t* buf = (uint32_t*)lv->vram;
    if (!buf) return;

    int x,y;

    memset(&histogram, 0, sizeof(histogram));

    #ifdef FEATURE_WAVEFORM
    if (waveform_draw)
    {
        waveform_init();
    }
    #endif
    
    #ifdef FEATURE_VECTORSCOPE
    int vectorscope_draw = vectorscope_should_draw();
    
    if (vectorscope_draw)
    {
        vectorscope_start();
    }
    #endif
    
    #ifdef FEATURE_RAW_HISTOGRAM
    if (RAW_HISTOGRAM_ENABLED && can_use_raw_overlays())
    {
        hist_build_raw();
    }
    #endif
    
    histogram.is_rgb =
        histogram.is_raw ||    /* RAW histogram is always RGB-based */
        ((hist_type == 1 ||    /* Use YUV RGB histogram if selected */
          hist_type == 2) &&   /* Fall back to YUV RGB if we can't use the RAW RGB histogram */
         !EXT_MONITOR_RCA);    /* However, we cannot use YUV RGB histogram on RCA monitors, because they use YUV411 instead of YUV422 */
    
    if (!waveform_draw && !vectorscope_draw && (!hist_draw || histogram.is_raw))
    {
        /* optimization: no YUV-based histogram/waveform/scope enabled
         * => no need to scan the entire image */
        return;
    }
    
    int mz = nondigic_zoom_overlay_enabled();
    int off = get_y_skip_offset_for_histogram();

    /* Step 135: four, not two, unless something needs every sample.
     *
     * This loop reads the live frame through the uncached view, one 32-bit word
     * at a time, and the 23:xx card measures that at roughly 400 ns per read -
     * 74160 of them, five times a second, is about 28% of the memory bus spent
     * on a distribution that 18540 samples describe just as well.  The zebra and
     * the peaking scan want that bandwidth; a histogram is a shape, not a
     * measurement.
     *
     * The waveform and the vectorscope do want the denser grid - they plot
     * position, not just level - so they keep step 2. */
    int hs = 4;
    #ifdef FEATURE_WAVEFORM
    if (waveform_draw) hs = 2;
    #endif
    #ifdef FEATURE_VECTORSCOPE
    if (vectorscope_draw) hs = 2;
    #endif

    for( y = os.y0 + off; y < os.y_max - off; y += hs )
    {
        for( x = os.x0 ; x < os.x_max ; x += hs )
        {
            uint32_t pixel = buf[BM2LV(x,y) >> 2];

            // ignore magic zoom borders
            if (mz && (pixel == MZ_WHITE || pixel == MZ_BLACK || pixel == MZ_GREEN))
                continue;

            int Y = UYVY_GET_AVG_Y(pixel);
            
            if (hist_draw && !histogram.is_raw)
            {
                hist_add_pixel(pixel, Y);
            }
            
            #ifdef FEATURE_WAVEFORM
            if (waveform_draw) 
            {
                waveform_add_pixel(x, Y);
            }
            #endif
            
            #ifdef FEATURE_VECTORSCOPE
            if (vectorscope_draw)
            {
                int8_t U = (pixel >>  0) & 0xFF;
                int8_t V = (pixel >> 16) & 0xFF;
                vectorscope_addpixel(Y, U, V);
            }
            #endif
        }
    }
}
#endif // FEATURE_HISTOGRAM
#endif // FEATURE_HISTOGRAM || FEATURE_WAVEFORM || FEATURE_VECTORSCOPE

#ifdef FEATURE_RAW_ZEBRAS

static CONFIG_INT("raw.zebra", raw_zebra_enable, 2); /* 1 = always, 2 = photo only */
#define RAW_ZEBRA_ENABLE (raw_zebra_enable == 1 || (raw_zebra_enable == 2 && !lv))

static void FAST draw_zebras_raw()
{
    if (!DISPLAY_IS_ON) return;
    if (!PLAY_OR_QR_MODE) return;
    if (!raw_update_params()) return;

    uint8_t * bvram = bmp_vram();
    if (!bvram) return;

    int white = raw_info.white_level;
    int underexposed = zebra_raw_underexposure ? ev_to_raw(- (raw_info.dynamic_range - (zebra_raw_underexposure - 1) * 100) / 100.0) : 0;
    
    int zoom0 = (int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR); /* stop when zooming in playback */

    for (int i = os.y0; i < os.y_max; i ++)
    {
        int y = BM2RAW_Y(i);

        for (int j = os.x0; j < os.x_max; j ++)
        {
            int x = BM2RAW_X(j);

            /* for dual ISO: show solid zebras if both sub-images are overexposed */
            /* show semitransparent zebras if only one is overexposed */
            /* impact on normal ISOs should be minimal */
            int dark = (i + j) % 4;
            int r = dark ? raw_red_pixel_dark(x, y) : raw_red_pixel_bright(x, y);
            int g = dark ? raw_green_pixel_dark(x, y) : raw_green_pixel_bright(x, y);
            int b = dark ? raw_blue_pixel_dark(x, y) : raw_blue_pixel_bright(x, y);
            int u = raw_green_pixel_bright(x, y);

            /* define this to check if color channels are identified correctly */
            #undef RAW_ZEBRA_TEST
            
            #ifdef RAW_ZEBRA_TEST
            {
                uint32_t* lv = get_yuv422_vram()->vram;
                int R = r > raw_info.black_level+16 ? (int)(log2f((r - raw_info.black_level) / 16.0f) * 255 / 10) : 1;
                int G = g > raw_info.black_level+16 ? (int)(log2f((g - raw_info.black_level) / 32.0f) * 255 / 10) : 1;
                int B = b > raw_info.black_level+16 ? (int)(log2f((b - raw_info.black_level) / 16.0f) * 255 / 10) : 1;
                int Y =  (0.257 * R) + (0.504 * G) + (0.098 * B);
                int U = -(0.148 * R) - (0.291 * G) + (0.439 * B);
                int V =  (0.439 * R) - (0.368 * G) - (0.071 * B);
                lv[BM2LV(j,i)/4] = UYVY_PACK(U,Y,V,Y);
                continue;
            }
            #endif
            
            int c = zebra_rgb_solid_color(u <= underexposed, r > white, g > white, b > white);
            if (c)
            {
                uint8_t* bp = (uint8_t*) &bvram[BM(j,i)];
                uint8_t* mp = (uint8_t*) &bvram_mirror[BM(j,i)];

                #define BP (*bp)
                #define MP (*mp)
                if (BP != 0 && BP != MP) continue;
                if ((MP & 0x80)) continue;
                
                BP = MP = c;
                    
                #undef MP
                #undef BP
            }
        }

        if (!DISPLAY_IS_ON) break;
        if (!PLAY_OR_QR_MODE) break;
        if ((int)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) != zoom0) break; /* stop when zooming */

    }
}

void FAST zebra_highlight_raw_advanced(struct raw_highlight_info * raw_highlight_info)
{
    if (!DISPLAY_IS_ON) return;
    if (!raw_update_params()) return;
    
    if (lv)
    {
        static int aux = INT_MIN;
        if (!should_run_polling_action(2000, &aux))
            return;
    }

    uint8_t * bvram = bmp_vram();
    if (!bvram) return;
    
    int gray_projection = raw_highlight_info->gray_projection;

    for (int i = os.y0; i < os.y_max; i ++)
    {
        int y = BM2RAW_Y(i);
        int p_prev = 0;

        for (int j = os.x0; j < os.x_max; j ++)
        {
            int x = BM2RAW_X(j);
            
            int color = 0;
            int p = raw_get_gray_pixel(x, y, gray_projection);
            for (struct raw_highlight_info * hinf = raw_highlight_info; hinf->raw_level_lo || hinf->raw_level_hi; hinf++)
            {
                /* gray projection changed? re-sample the pixel */
                if (hinf->gray_projection != gray_projection)
                {
                    gray_projection = hinf->gray_projection;
                    p = raw_get_gray_pixel(x, y, gray_projection);
                }

                /* draw line around the highlighted area? */
                if (hinf->line_type && p_prev)
                {
                    /* don't use exact checks in order to filter out some noise */
                    int sign = SGN(p - hinf->raw_level_lo);
                    int sign_prev = SGN(p_prev - hinf->raw_level_lo);
                    int zerocross = sign != sign_prev;
                    
                    if (unlikely(hinf->raw_level_hi != hinf->raw_level_lo))
                    {
                        int sign = SGN(p - hinf->raw_level_hi);
                        int sign_prev = SGN(p_prev - hinf->raw_level_hi);
                        int zerocross_hi = sign != sign_prev;
                        zerocross = zerocross || zerocross_hi;
                    }
                    
                    if (zerocross)
                    {
                        color = hinf->color;
                    }
                }
                
                /* fill the highlighted area with something? */
                if (!color && hinf->fill_type)
                {
                    int should_fill = 
                        hinf->fill_type == ZEBRA_FILL_DIAG ? (i + j) % 4 == 0 : 
                        hinf->fill_type == ZEBRA_FILL_50_PERCENT ? (i + j) % 2 :
                        1;
                    
                    if (should_fill)
                    {
                        if (p >= hinf->raw_level_lo && p <= hinf->raw_level_hi)
                        {
                            color = hinf->color;
                        }
                    }
                }

                if (color)
                {
                    /* do not check further rules if a pixel was drawn */
                    /* (first rules have higher priority) */
                    break;
                }
            }
            p_prev = p;

            /* should we draw something? */
            if (color || lv)
            {
                uint8_t* bp = (uint8_t*) &bvram[BM(j,i)];
                uint8_t* mp = (uint8_t*) &bvram_mirror[BM(j,i)];

                #define BP (*bp)
                #define MP (*mp)
                if (BP != 0 && BP != MP) continue;
                if ((MP & 0x80)) continue;
                
                BP = MP = color;
                    
                #undef MP
                #undef BP
            }
        }

        if (!DISPLAY_IS_ON) break;
   }
}

static void FAST draw_zebras_raw_lv()
{
    if (!raw_update_params()) return;

    uint8_t * const bvram = bmp_vram_overlay();
    if (!bvram) return;
    uint8_t * const bvram_mirror = get_bvram_mirror();
    if (!bvram_mirror) return;

    int white = raw_info.white_level;
    if (white > 16383) white = 15000;
    int underexposed = zebra_raw_underexposure ? ev_to_raw(- (raw_info.dynamic_range - (zebra_raw_underexposure - 1) * 100) / 100.0) : 0;

    int off = get_y_skip_offset_for_overlays();
    for(int i = os.y0 + off; i < os.y_max - off; i += 2 )
    {
        uint64_t * const b_row = (uint64_t*)( bvram        + BM_R(i)       );  // 2 pixels
        uint64_t * const m_row = (uint64_t*)( bvram_mirror + BM_R(i)       );  // 2 pixels
        
        uint64_t* bp;  // through bmp vram
        uint64_t* mp;  // through mirror

        int y = BM2RAW_Y(i);
        if (y < raw_info.active_area.y1 || y > raw_info.active_area.y2) continue;
        
        for (int j = os.x0; j < os.x_max; j += 8)
        {
            bp = b_row + j/8;
            mp = m_row + j/8;
            
            #define BP (*bp)
            #define MP (*mp)
            
            if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
            if ((MP & 0x80808080)) continue;
            
            int x = BM2RAW_X(j);
            
            if (x < raw_info.active_area.x1 || x > raw_info.active_area.x2) continue;
            
            /* for dual ISO: use dark lines for overexposure and bright lines for underexposure */
            int r = raw_red_pixel_dark(x, y);
            int g = raw_green_pixel_dark(x, y);
            int b = raw_blue_pixel_dark(x, y);
            int u = raw_green_pixel_bright(x, y);

            uint64_t c = zebra_rgb_solid_color(u <= underexposed, r > white, g > white, b > white);
            c = c | (c << 32);

            MP = BP = c;

            #undef BP
            #undef MP
        }
    }
}

static MENU_UPDATE_FUNC(raw_zebra_update)
{
    menu_checkdep_raw(entry, info);

    if (raw_zebra_enable)
        MENU_SET_WARNING(MENU_WARN_INFO, "Will use RAW RGB zebras %safter taking a pic.", raw_zebra_enable == 1 ? "in LiveView and " : "");
}
#endif // FEATURE_RAW_ZEBRAS

/* used for auto bracketing */
int get_under_and_over_exposure(int thr_lo, int thr_hi, int* under, int* over)
{
    *under = -1;
    *over = -1;
    struct vram_info * lv = get_yuv422_vram();
    if (!lv) return -1;

    *under = 0;
    *over = 0;
    int total = 0;
    void* vram = lv->vram;

    bmp_draw_rect(COLOR_GRAY(50), os.x0 + 20, os.y0 + 20, os.x_ex - 40, os.y_ex - 40);
    for (int y = os.y0 + 20 ; y < os.y_max - 20; y++)
    {
        uint32_t * const v_row = (uint32_t*)( vram + BM2LV_R(y) );
        for (int x = os.x0 + 20 ; x < os.x_max - 20; x += 2)
        {
            uint32_t pixel = v_row[x >> 1];
            
            int Y, R, G, B;
            COMPUTE_UYVY2YRGB(pixel, Y, R, G, B);
            
            int M = MAX(R,G);
            M = MAX(M, B);
            if (pixel && Y < thr_lo) (*under)++; // try to ignore black bars
            if (M > thr_hi) (*over)++;
            total++;
        }
    }
    return total;
}

#ifdef FEATURE_ZEBRA
#define ZEBRA_COLOR_WORD_SOLID(x) ( (x) | (x)<<8 | (x)<<16 | (x)<<24 )
static int zebra_rgb_color(int underexposed, int clipR, int clipG, int clipB, int y)
{
    if (underexposed) return zebra_color_word_row(79, y);
    
    switch ((clipR ? 4 : 0) |
            (clipG ? 2 : 0) |
            (clipB ? 1 : 0))
    {
        case 0b111: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLACK);
        case 0b110: return ZEBRA_COLOR_WORD_SOLID(COLOR_YELLOW);
        case 0b101: return ZEBRA_COLOR_WORD_SOLID(COLOR_MAGENTA);
        case 0b011: return ZEBRA_COLOR_WORD_SOLID(COLOR_CYAN);
        case 0b100: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_RED);
        case 0b001: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_BLUE);
        case 0b010: return y&2 ? 0 : ZEBRA_COLOR_WORD_SOLID(COLOR_GREEN2);
        default: return 0;
    }
}

static int zebra_rgb_solid_color(int underexposed, int clipR, int clipG, int clipB)
{
    if (underexposed) return ZEBRA_COLOR_WORD_SOLID(79);
    
    switch ((clipR ? 4 : 0) |
            (clipG ? 2 : 0) |
            (clipB ? 1 : 0))
    {
        case 0b111: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLACK);
        case 0b110: return ZEBRA_COLOR_WORD_SOLID(COLOR_YELLOW);
        case 0b101: return ZEBRA_COLOR_WORD_SOLID(COLOR_MAGENTA);
        case 0b011: return ZEBRA_COLOR_WORD_SOLID(COLOR_CYAN);
        case 0b100: return ZEBRA_COLOR_WORD_SOLID(COLOR_RED);
        case 0b001: return ZEBRA_COLOR_WORD_SOLID(COLOR_BLUE);
        case 0b010: return ZEBRA_COLOR_WORD_SOLID(COLOR_GREEN2);
        default: return 0;
    }
}
#endif // FEATURE_ZEBRA

#ifdef FEATURE_WAVEFORM
/** Draw the waveform image into the bitmap framebuffer.
 *
 * Draw one pixel at a time; it seems to be ok with err70.
 * Since there is plenty of math per pixel this doesn't
 * swamp the bitmap framebuffer hardware.
 */

static void
waveform_draw_image(
    unsigned        x_origin,
    unsigned        y_origin,
    unsigned        height
)
{
    if (!waveform) return;

    if (!PLAY_OR_QR_MODE)
    {
        if (!lv_luma_is_accurate()) return;
    }

    // Ensure that x_origin is quad-word aligned
    x_origin &= ~3;
    
    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    unsigned pitch = BMPPITCH;
    if( histogram.max == 0 )
        histogram.max = 1;

    int i, y;

    // vertical line up to the hist size
    for (int k = 0; k < WAVEFORM_FACTOR; k++)
    {
        for( y=WAVEFORM_HEIGHT-1 ; y>=0 ; y-- )
        {
            int y_bmp = y_origin + y * height / WAVEFORM_HEIGHT + k;
            if (y_bmp < 0) continue;
            if (y_bmp >= BMP_H_PLUS) continue;

            uint8_t * row = bvram + x_origin + y_bmp * pitch;
            //int y_next = (y-1) * height / WAVEFORM_HEIGHT;
            uint32_t pixel = 0;
            int w = WAVEFORM_WIDTH*WAVEFORM_FACTOR;
            for( i=0 ; i<w; i++ )
            {
                uint32_t count = WAVEFORM_UNSAFE( i / WAVEFORM_FACTOR, WAVEFORM_HEIGHT - y - 1);
                if (height < WAVEFORM_HEIGHT)
                { // smooth it a bit to reduce aliasing; not perfect, but works.. sort of
                    count += WAVEFORM_UNSAFE( i / WAVEFORM_FACTOR, WAVEFORM_HEIGHT - y - 1);
                    //~ count /= 2;
                }
                // Scale to a grayscale
                count = (count * 42) >> 7;
                if( count > 42 - 5 )
                    count = COLOR_RED;
                else
                if( count >  0 )
                    count += 38 + 5;
                else
                // Draw a series of colored scales
                if( y == (WAVEFORM_HEIGHT*1)>>2 )
                    count = COLOR_BLUE;
                else
                if( y == (WAVEFORM_HEIGHT*2)>>2 )
                    count = 0xE; // pink
                else
                if( y == (WAVEFORM_HEIGHT*3)>>2 )
                    count = COLOR_BLUE;
                else
                    count = waveform_bg; // transparent

                pixel |= (count << ((i & 3)<<3));

                if( (i & 3) != 3 )
                    continue;

                // Draw the pixel, rounding down to the nearest
                // quad word write (and then nop to avoid err70).
                *(uint32_t*) ALIGN32(row + i) = pixel;
                pixel = 0;
            }
        }
        bmp_draw_rect(60, x_origin-1, y_origin-1, WAVEFORM_WIDTH*WAVEFORM_FACTOR+1, height+1);
    }
}
#endif // FEATURE_WAVEFORM

static int fps_ticks = 0;

static void waveform_init()
{
#ifdef FEATURE_WAVEFORM
    if (!waveform)
        waveform = malloc(WAVEFORM_WIDTH * WAVEFORM_HEIGHT);
    bzero32(waveform, WAVEFORM_WIDTH * WAVEFORM_HEIGHT);
#endif
}

static void bvram_mirror_clear()
{
    ASSERT(bvram_mirror_start);
    BMP_LOCK( bzero32(bvram_mirror_start, BMP_VRAM_SIZE); )
    cropmark_cache_dirty = 1;
}
/* diagnostics from init.c */
extern void boot_log(const char *msg);
extern void boot_log_hex(const char *label, unsigned int v);
/* raw DryOS allocator - bypasses ML's __mem_malloc wrapper */
extern void *_malloc(size_t size);
/* The pool that actually serves a 518 KB request on this body.  bmp_init()
 * takes its own 518400-byte OSD buffer from exactly this entry, one function
 * above in bmp.c, and that allocation is known to succeed - it is the buffer
 * the menu and the histogram draw into. */
extern void *_AllocateMemory(size_t size);

/* Step 95: allocate the BVRAM mirror from the pool that works.
 *
 * CONFIG_BVRAM_MIRROR_SKIP was added on the finding that "518400 B faults in
 * both allocators during boot".  The finding was half right: _malloc() and
 * __mem_malloc() do fail, because the DryOS pool is only ~800 KB in total and
 * mem.c's entry already reserves 384 KB of it.  But bmp_init() needs the same
 * 518400 bytes for the indexed OSD buffer and gets them - from _AllocateMemory,
 * a different and much larger pool whose veneer at 0xFE3F4510 is a normal one.
 * The mirror was simply asking the wrong allocator.
 *
 * This matters far beyond a missing buffer.  draw_zebra_and_focus() opens with
 *
 *     if (unlikely(!bvram_mirror)) return 0;
 *
 * so with the mirror NULL, zebra, focus peaking and false colour have never
 * drawn a single pixel on any build so far.  The histogram and the spotmeter
 * do not read the mirror, which is exactly why they were the only two things
 * that worked.  Allocating it here is the fix for all three at once.
 *
 * Returns 1 if the mirror is now usable. */
static int bvram_mirror_alloc(void)
{
    if (bvram_mirror_start) return 1;

    #if defined(RSCMGR_MEMORY_PATCH_END)
    {
        extern unsigned int ml_reserved_mem;
        bvram_mirror_start = (uint8_t*) (RESTARTSTART + ml_reserved_mem);
    }
    #else
    boot_log_hex("07m3 want bytes", (unsigned int) BMP_VRAM_SIZE);

    /* Primary: the pool bmp_init() already proves for this exact size. */
    bvram_mirror_start = (void*) _AllocateMemory(BMP_VRAM_SIZE);
    boot_log_hex("07m3a Amem got", (unsigned int) bvram_mirror_start);

    /* Fallback: the old path, kept so a body where _AllocateMemory is not the
     * right entry still has a second chance instead of losing the mirror. */
    if (!bvram_mirror_start)
    {
        bvram_mirror_start = (void*) _malloc(BMP_VRAM_SIZE);
        boot_log_hex("07m4 malloc got", (unsigned int) bvram_mirror_start);
    }
    #endif

    if (!bvram_mirror_start)
    {
        /* The stock path loops on bmp_printf here, which cannot work before
         * the VRAM params are set up - it faults instead of reporting. */
        boot_log("07m5 mirror FAILED");
        ovl_mirror_ok = 0;
        return 0;
    }

    /* to keep the same addressing mode as with normal BMP VRAM - origin in
     * 720x480 center crop */
    bvram_mirror = bvram_mirror_start + BMP_HDMI_OFFSET;
    boot_log_hex("07m6 bvram_mirror", (unsigned int) bvram_mirror);
    bvram_mirror_clear();
    boot_log("07m7 clear ok");
    ovl_mirror_ok = 1;
    return 1;
}

void bvram_mirror_init()
{
    boot_log("07m1 enter");
    if (!bvram_mirror_start)
    {
        boot_log("07m2 start is null");
        bvram_mirror_alloc();
    }
    boot_log("07m8 done");
}

#ifdef FEATURE_FOCUS_PEAK
static int get_focus_color(int thr, int d)
{
    return
        focus_peaking_color == 0 ? COLOR_RED :
        focus_peaking_color == 1 ? 7 :
        focus_peaking_color == 2 ? COLOR_BLUE :
        focus_peaking_color == 3 ? 5 :
        focus_peaking_color == 4 ? 14 :
        focus_peaking_color == 5 ? 15 :
        focus_peaking_color == 6 ?  (thr > 50 ? COLOR_RED :
                                     thr > 40 ? 19 /*orange*/ :
                                     thr > 30 ? 15 /*yellow*/ :
                                     thr > 20 ? 5 /*cyan*/ : 
                                     9 /*light blue*/) :
        focus_peaking_color == 7 ? ( d > 50 ? COLOR_RED :
                                     d > 40 ? 19 /*orange*/ :
                                     d > 30 ? 15 /*yellow*/ :
                                     d > 20 ? 5 /*cyan*/ : 
                                     9 /*light blue*/) : 1;
}
#endif

#ifdef FEATURE_ZEBRA
/* Step 111: thinner, and a choice of colour.
 *
 * Upstream draws the zebra as diagonal hatching at 50% coverage - two of every
 * four pixels - which is see-through on a 5D3 but reads as a solid pink wash on
 * this body's smaller, higher-DPI panel: "斑马纹换个透明一些不太影响视频的颜色".
 *
 * `zebra.thin` (default 0 = off) drops it to one pixel in four, a 1 px diagonal
 * with 3 px gaps.  That was tried in step 111 and is wrong: at 25% coverage the
 * hatching stops reading as stripes and becomes a field of dots, which the
 * tester correctly reported as "斑马纹又成点了".  Stripes need two adjacent
 * pixels to be perceived as a line; one is a speck.  Kept as an option, off by
 * default.
 *
 * `zebra.color`: 0 red (upstream), 1 yellow, 2 blue, 3 neutral grey. */
static CONFIG_INT( "zebra.thin",  zebra_thin, 1 );
static CONFIG_INT( "zebra.color", zebra_color_sel, 0 );

static inline int zebra_color_word_row(int c, int y)
{
    if (!c) return 0;
    
    uint32_t cw = 0;
    if (zebra_thin)
    {
        switch(y % 4)
        {
            case 0:  cw = c;        break;
            case 1:  cw = c << 8;   break;
            case 2:  cw = c << 16;  break;
            default: cw = c << 24;  break;
        }
        return cw;
    }

    switch(y % 4)
    {
        case 0:
            cw  = c  | c  << 8;
            break;
        case 1:
            cw  = c << 8 | c << 16;
            break;
        case 2:
            cw = c  << 16 | c << 24;
            break;
        case 3:
            cw  = c  << 24 | c ;
            break;
    }
    return cw;
}
#endif

#ifdef FEATURE_FOCUS_PEAK

#define MAX_DIRTY_PIXELS 5000


static int* dirty_pixels = 0;
static uint32_t* dirty_pixel_values = 0;
static int dirty_pixels_num = 0;
//~ static unsigned int* bm_hd_r_cache = 0;
static uint16_t bm_lv_x_cache[BMP_W_PLUS - BMP_W_MINUS];

static void zebra_update_lut()
{
    static int prev_bm2lv_sx = 0;
    int rebuild = 0;

    if(unlikely(prev_bm2lv_sx != bm2lv.sx))
    {
        prev_bm2lv_sx = bm2lv.sx;
        rebuild = 1;
    }
    
    if(unlikely(rebuild))
    {
        int xStart = os.x0 + 8;
        int xEnd = os.x_max - 8;

        for (int x = xStart; x < xEnd; x += 1)
        {
            bm_lv_x_cache[x - BMP_W_MINUS] = BM2LV_X(x) * 2 + 1;
        }        
    }
}

#endif

#ifdef FEATURE_ZEBRA

#ifdef FEATURE_ZEBRA_FAST
static int zebra_digic_dirty = 0;
#endif

static void draw_zebras( int Z )
{
    /* Step 97: bmp_vram_overlay(), not bmp_vram_real().
     *
     * On DIGIC 4/5 (5D3 and everything upstream tested this file on) the BMP
     * buffer Canon hands out *is* the surface the LCD shows, so bmp_vram_real()
     * and bmp_vram() were the same address and the distinction never mattered.
     * On DIGIC 6/7 with FEATURE_VRAM_RGBA they are two different things:
     *
     *   bmp_vram()         -> bmp_vram_indexed + BMP_HDMI_OFFSET
     *                         the 960x540 8-bit palette surface ML draws into
     *   bmp_vram_real()    -> rgb_vram_info->bitmap_data + BMP_HDMI_OFFSET
     *                         the 960x540 32-bit RGBA layer the compositor reads
     *
     * and refresh_yuv_from_rgb() converts the first into the second.  Every
     * write below is one palette byte per pixel (b_row is uint32_t* and holds
     * four pixels, BMPPITCH is 960 bytes = 960 pixels, zebra_color_word_row()
     * packs the same byte four times) - so this function has always been
     * written for the indexed surface.  Pointing it at the RGBA one wrote 16
     * bits of YUV colour word per pixel into a 32-bit buffer, and the 20 Hz
     * refresh then overwrote all 518400 pixels from the indexed buffer anyway.
     * That is why zd_ok climbed to 365 with an empty screen. */
    uint8_t * const bvram = bmp_vram_overlay();
    int painted = 0;
    /* Step 100: the luma range the loop actually walks, for the 自省 page. */
    int lvmax = 0, lvmin = 255;
    ovl_zg_hi = 0;   /* Step 119: per pass, not cumulative */
    if (!bvram) { ovl_zebra_words = 0; return; }
    int zd = Z && zebra_draw && (lv_luma_is_accurate() || PLAY_OR_QR_MODE) && (zebra_rec || NOT_RECORDING); // when to draw zebras
    if (zd)
    {
        ovl_zd_ok++;
        /* Step 102: these count one pass, not the session, so a later run
         * cannot inherit an earlier one's totals. */
        ovl_zg_total = ovl_zg_g1 = ovl_zg_g2 = ovl_zg_g3 = ovl_zg_ran = 0;
        ovl_zebra_buf = (uint32_t)(uintptr_t) bvram;
        #ifdef FEATURE_RAW_ZEBRAS
        if (RAW_ZEBRA_ENABLE && can_use_raw_overlays())
        {
            if (lv) draw_zebras_raw_lv();
            else draw_zebras_raw();
            return;
        }
        #endif
        int zlh = zebra_level_hi * 255 / 100 - 1;
        int zll = zebra_level_lo * 255 / 100;

        /* Step 105: a threshold above the brightest pixel in the frame cannot
         * mark anything, and on this body that is the normal case.
         *
         * The 19:41 card measured `hist_peak` at bin 85 of 128 and left bin 127
         * empty; the 19:09 card did the same.  This body's LV luma tops out
         * around 200, so `zebra_level_hi = 70` -> 177 is already near the
         * ceiling and 95 -> 242 is unreachable.  Every "斑马纹不触发" report
         * since step 95 has been this, not a broken draw path.
         *
         * So clamp the threshold to just under the brightest luma the previous
         * pass actually measured.  The zebra then always marks the brightest
         * part of whatever is on screen, which is what the user is asking it to
         * do, and the number in 自省 still says what was used.
         *
         * Note the scaling: `zebra_level_hi` is applied to the *measured*
         * maximum, not to 255.  Level 70 on a frame whose brightest pixel is
         * 200 means 140, not 177 - the brightest 30% of the range this body
         * actually delivers.  Clamping to `max - 4` instead would mark only the
         * last five levels and look exactly as dead as no zebra at all.
         * Lower only: a user who asks for a high level keeps it. */
        /* Step 119: the threshold is ABSOLUTE again, and this is why.
         *
         * Step 105 scaled `zlh` to the measured maximum so that "level 70"
         * would mean "the brightest 30% of whatever this body delivers".  It
         * was the right idea for a clean frame and a feedback loop for a noisy
         * one: averaging the block (step 117) pulls the maximum down, which
         * pulls the threshold down with it, which keeps marking the same
         * fraction of noise.  The 23:29 card is that loop in numbers -
         * `zebra_max` 206 and `zebra_min` 49 from a frame whose real maximum is
         * 255, `zebra_hi` 175, 1350 blocks painted, and a screen covered in
         * speckle.
         *
         * A zebra is a clipping warning, so it belongs to an absolute scale:
         * 255 is white, `level` per cent of it is where the warning starts, and
         * whether the frame happens to be noisy is not part of the question.
         * `zebra_max`/`zebra_min` still report the block range for diagnosis. */

        /* Step 100: what the thresholds actually became, and what they were
         * compared against.  A 99 here means 251, and a frame whose brightest
         * pixel is 246 will never show a zebra - which is correct behaviour and
         * looks exactly like a broken overlay. */
        ovl_zebra_hi = (uint32_t) zlh;
        ovl_zebra_lo = (uint32_t) zll;
        /* Step 100: which branch the loop below will take.  The 2026-12-08
         * card had this saved as 1 (RGB clipping) while the 自省 page only
         * reported the luma reader's numbers - so the two disagreed and
         * neither said so.  Same expression as the branch, evaluated once. */
        ovl_zebra_cs = (zebra_colorspace == 1 && !EXT_MONITOR_RCA) ? 1u : 0u;

        #ifdef FEATURE_ZEBRA_FAST
        int only_over  = (zebra_level_hi <= 100 && zebra_level_lo ==   0);
        int only_under = (zebra_level_lo  >   0 && zebra_level_hi  > 100);
        int only_one = only_over || only_under;

        // fast zebras
        /*
            C0F140cc configurable "zebra" (actually solid color)
            -------- -------- -------- --------
                                       ******** threshold
                                  ****          bmp palette entry (0-F)
                              ****              zebra color (0-F)
                            *                   type (1=under,0=over)
                     *******                    blinking flags maybe (0=no blink)
         */
        if (zebra_colorspace == 2 && (lv || only_one)) // if both under and over are enabled, fall back to regular zebras in play mode
        {
            zebra_digic_dirty = 1;
            
            // if both zebras are enabled, alternate them (can't display both at the same time)
            // if only one is enabled, show them both
            
            int parity = (get_seconds_clock() / 2) % 2;
            
            int ov = (zebra_level_hi <= 100 && (zebra_level_lo ==   0 || parity == 0));
            int un = (zebra_level_lo  >   0 && (zebra_level_hi  > 100 || parity == 1));
            
            if (ov)
                EngDrvOut(DIGIC_ZEBRA_REGISTER, 0x08000 | (FAST_ZEBRA_GRID_COLOR<<8) | zlh);
            else if (un)
                EngDrvOut(DIGIC_ZEBRA_REGISTER, 0x1B000 | (FAST_ZEBRA_GRID_COLOR<<8) | zll);

            // make invisible diagonal strips onto which the zebras will be displayed
            // only refresh this once per second
            
            static int last_s = 0;
            int s = get_seconds_clock();
            if (s == last_s) return;
            last_s = s;
            
            alter_bitmap_palette_entry(FAST_ZEBRA_GRID_COLOR, 0, 256, 256);
            int off = get_y_skip_offset_for_overlays();
            for(int y = os.y0 + off; y < os.y_max - off; y++)
            {
                #define color_zeb           zebra_color_word_row(FAST_ZEBRA_GRID_COLOR,  y)

                uint32_t * const b_row = (uint32_t*)( bvram        + BM_R(y)       );  // 4 pixels
                uint32_t * const m_row = (uint32_t*)( bvram_mirror + BM_R(y)       );  // 4 pixels
                
                uint32_t* bp;  // through bmp vram
                uint32_t* mp;  // through mirror

                for (int x = os.x0; x < os.x_max; x += 4)
                {
                    bp = b_row + (x >> 2);
                    mp = m_row + (x >> 2);
                    #define BP (*bp)
                    #define MP (*mp)
                    if (BP != 0 && BP != MP) { little_cleanup(bp, mp); continue; }
                    if ((MP & 0x80808080)) continue;
                    
                    BP = MP = color_zeb;
                        
                    #undef MP
                    #undef BP
                }
            }

            return;
        }
        #endif
        
        uint8_t * lvram = g_scan_base ? g_scan_base : get_yuv422_vram()->vram;
        if (!lvram) return;

        /* Step 117: the stride of the frame we are sampling, needed to average
         * the two rows a 4x2 block covers. */
        const int zpitch = get_yuv422_vram()->pitch;
        (void) zpitch;   /* Step 124: the block test is one word again, so the
                          * row stride is no longer walked here.  Kept because
                          * the RGB branch below still uses vram_lv.pitch and a
                          * reader looking for the stride should find it here. */

        int zlr = zlh;
        int zlg = zlh;
        int zlb = zlh;

        /* Step 111: the colour the user picked for the over-exposure marks. */
        int zcolor = zebra_color_sel == 3 ? COLOR_GRAY(70) :
                     zebra_color_sel == 2 ? COLOR_BLUE :
                     zebra_color_sel == 1 ? COLOR_YELLOW : COLOR_RED;

        // draw zebra in 16:9 frame
        // y is in BM coords
        int off = get_y_skip_offset_for_overlays();
        for(int y = os.y0 + off; y < os.y_max - off; y += 2 )
        {
            #define color_over           zebra_color_word_row(zcolor,  y)
            #define color_under          zebra_color_word_row(COLOR_BLUE, y)
            /* Step 124: row two used a hard-coded COLOR_RED, so 斑马色 only
             * ever changed every other row of the hatch - the first row of the
             * block followed the setting and the second stayed red.  Both rows
             * use the selected colour now. */
            #define color_over_2         zebra_color_word_row(zcolor,  y+1)
            #define color_under_2        zebra_color_word_row(COLOR_BLUE, y+1)
            
            #define color_rgb_under      zebra_rgb_color(1, 0, 0, 0, y)
            #define color_rgb_under_2    zebra_rgb_color(1, 0, 0, 0, y+1)
            
            #define color_rgb_clipR      zebra_rgb_color(0, 1, 0, 0, y)
            #define color_rgb_clipR_2    zebra_rgb_color(0, 1, 0, 0, y+1)
            #define color_rgb_clipG      zebra_rgb_color(0, 0, 1, 0, y)
            #define color_rgb_clipG_2    zebra_rgb_color(0, 0, 1, 0, y+1)
            #define color_rgb_clipB      zebra_rgb_color(0, 0, 0, 1, y)
            #define color_rgb_clipB_2    zebra_rgb_color(0, 0, 0, 1, y+1)
            
            #define color_rgb_clipRG     zebra_rgb_color(0, 1, 1, 0, y)
            #define color_rgb_clipRG_2   zebra_rgb_color(0, 1, 1, 0, y+1)
            #define color_rgb_clipGB     zebra_rgb_color(0, 0, 1, 1, y)
            #define color_rgb_clipGB_2   zebra_rgb_color(0, 0, 1, 1, y+1)
            #define color_rgb_clipRB     zebra_rgb_color(0, 1, 0, 1, y)
            #define color_rgb_clipRB_2   zebra_rgb_color(0, 1, 0, 1, y+1)
            
            #define color_rgb_clipRGB    zebra_rgb_color(0, 1, 1, 1, y)
            #define color_rgb_clipRGB_2  zebra_rgb_color(0, 1, 1, 1, y+1)

            /* Step 131: sample one row lower than the row being painted.
             *
             * "斑马纹叠加层比实际位置低一点" - the tester's eye, and it is the
             * right instrument here: a filled region's best-shift correlation
             * is dominated by its top boundary, so the offline measurement
             * cannot see this one.  A block average is trimmed by the
             * transition rows, so the hatch starts just inside the blown area.
             * Reading the row below puts the hatch back on the boundary. */
            uint32_t * const v_row = (uint32_t*)( lvram        + BM2LV_R(y + 1) );  // 2 pixels
            uint32_t * const b_row = (uint32_t*)( bvram        + BM_R(y)       );  // 4 pixels
            uint32_t * const m_row = (uint32_t*)( bvram_mirror + BM_R(y)       );  // 4 pixels
            
            uint32_t* lvp; // that's a moving pointer through lv vram
            uint32_t* bp;  // through bmp vram
            uint32_t* mp;  // through mirror

            for (int x = os.x0; x < os.x_max; x += 4)
            {
                lvp = v_row + (BM2LV_X(x) >> 1);
                bp = b_row + (x >> 2);
                mp = m_row + (x >> 2);
                #define BP (*bp)
                #define MP (*mp)
                #define BN (*(bp + BMPPITCH/4))
                #define MN (*(mp + BMPPITCH/4))
                /* Step 102: only the cropmark-ownership test survives.
                 *
                 * The two "the overlay layer is already non-zero, so somebody
                 * else owns this pixel" tests were upstream's way of staying
                 * off Canon's OSD on DIGIC 4/5, where the BMP buffer is the
                 * composited framebuffer and a non-zero byte really does mean
                 * "Canon drew here".  On DIGIC 6 with FEATURE_VRAM_RGBA the
                 * surface bmp_vram_overlay() returns is the indexed layer ML
                 * fills and refresh_yuv_from_rgb() converts; it is not a
                 * record of foreign pixels, and on the 19:09 card these two
                 * tests rejected the entire frame - the luma read at the bottom
                 * of this block never executed once (zebra_max stayed 0,
                 * zebra_min stayed 255).
                 *
                 * Guard 3 stays: bit 7 is cropmarks.c marking a pixel as its
                 * own, and drawing a zebra through a letterbox band would be
                 * wrong.  The stale-pixel problem the first two tests also
                 * solved is handled by the else-branch below, which clears
                 * every pixel that stops exceeding the threshold on the next
                 * pass. */
                ovl_zg_total++;
                if (ovl_zg_total == 1) { ovl_zg_bp0 = BP; ovl_zg_mp0 = MP; }
                if (BP != 0 && BP != MP) ovl_zg_g1++;
                if (BN != 0 && BN != MN) ovl_zg_g2++;
                if ((MP & 0x80808080) || (MN & 0x80808080)) { ovl_zg_g3++; continue; }
                ovl_zg_ran++;

                if (zebra_colorspace == 1 && !EXT_MONITOR_RCA) // rgb
                {
                    int Y, R, G, B;
                    //~ uyvy2yrgb(*lvp, &Y, &R, &G, &B);
                    COMPUTE_UYVY2YRGB(*lvp, Y, R, G, B);

                    /* Step 100: sample the luma range on this branch too.
                     * Only the luma branch used to fill lvmax/lvmin, so a card
                     * saved with colorspace = 1 left the 自省 page showing the
                     * initialisers - 255 to 0, which reads like a broken
                     * reader rather than like "you are in RGB mode". */
                    if (Y > lvmax) lvmax = Y;
                    if (Y < lvmin) lvmin = Y;

                    if(unlikely(Y < zll)) // underexposed
                    {
                        BP = MP = color_rgb_under;
                        BN = MN = color_rgb_under_2;
                    }
                    else
                    {
                        //~ BP = MP = zebra_rgb_color(Y < zll, R > zlh, G > zlh, B > zlh, y);
                        //~ BN = MN = zebra_rgb_color(Y < zll, R > zlh, G > zlh, B > zlh, y+1);

                        if (unlikely(R > zlr)) // R clipped
                        {
                            if (unlikely(G > zlg)) // RG clipped
                            {
                                if (B > zlb) // RGB clipped (all of them)
                                {
                                    BP = MP = color_rgb_clipRGB;
                                    BN = MN = color_rgb_clipRGB_2;
                                }
                                else // only R and G clipped
                                {
                                    BP = MP = color_rgb_clipRG;
                                    BN = MN = color_rgb_clipRG_2;
                                }
                            }
                            else // R clipped, G not clipped
                            {
                                if (unlikely(B > zlb)) // only R and B clipped
                                {
                                    BP = MP = color_rgb_clipRB;
                                    BN = MN = color_rgb_clipRB_2;
                                }
                                else // only R clipped
                                {
                                    BP = MP = color_rgb_clipR;
                                    BN = MN = color_rgb_clipR_2;
                                }
                            }
                        }
                        else // R not clipped
                        {
                            if (unlikely(G > zlg)) // R not clipped, G clipped
                            {
                                if (unlikely(B > zlb)) // only G and B clipped
                                {
                                    BP = MP = color_rgb_clipGB;
                                    BN = MN = color_rgb_clipGB_2;
                                }
                                else // only G clipped
                                {
                                    BP = MP = color_rgb_clipG;
                                    BN = MN = color_rgb_clipG_2;
                                }
                            }
                            else // R not clipped, G not clipped
                            {
                                if (unlikely(B > zlb)) // only B clipped
                                {
                                    BP = MP = color_rgb_clipB;
                                    BN = MN = color_rgb_clipB_2;
                                }
                                else // nothing clipped
                                {
                                    BN = MN = BP = MP = 0;
                                }
                            }
                        }
                    }
                }
                else // luma
                {
                    /* Step 117: decide on a 2x2 average, not on one sample.
                     *
                     * Seven builds have oscillated between "no zebra" and "a
                     * field of dots", and every one of them changed the
                     * threshold.  The 23:20 card finally shows that the
                     * threshold was never the problem: LUMA.PGM says 5.34% of
                     * the frame is above 212, and the zebra marked 17 samples
                     * - a factor of a hundred - while `zebra_max` read 250
                     * against a frame whose maximum is 255.  A single-sample
                     * test on a frame like this is not measuring the picture.
                     *
                     * A clipped highlight is a region; sensor grain is not.
                     * The 4x2 block already covers two pixels in the word we
                     * hold, and two rows one stride apart, so averaging those
                     * four samples costs one extra load and removes the grain
                     * while keeping the region.  The threshold then means what
                     * it says: "this block is blown".
                     *
                     * This is the same shape of fix as step 115's two-sample
                     * test, one level up: instead of "the neighbour must also
                     * be over", it is "the block average must be over". */
                    /* Step 119: eight samples, four rows by two pixels.
                     *
                     * Two by two (step 117) only halves the noise, and this
                     * frame needs more than that: the 23:29 card shows a 2x2
                     * average spanning 49..206 where the raw frame spans
                     * 2..255, which is what a picture looks like when the
                     * neighbouring pixels differ by 50-100 levels - sensor
                     * grain, not detail.  Four rows bring it down by 2.8x for
                     * three extra loads, and a block that still averages over
                     * the threshold after that is a region, not a spike. */
                    /* Step 124: two samples again, and this time it is a
                     * speed decision, not a noise one.
                     *
                     * Step 119 moved from 2 samples to 8 because the source
                     * was garbage: the frame pointer had the wrong cache
                     * attribute and every "highlight" was a random byte, so a
                     * block average was the only way to get a region out of
                     * noise.  Step 122 fixed the source, and LVA.PGM is now a
                     * clean photograph - so the eight samples are four
                     * *uncached* DRAM reads per block, 172800 of them per
                     * frame, and they are what made the overlay feel slow.
                     *
                     * Two samples is one read, a quarter of the cost, and it
                     * is the step-115 rule that produced a proper hatch: a
                     * blown highlight is at least two pixels wide, so the two
                     * luma bytes of the same 32-bit word are a region test, not
                     * a point test. */
                    int p0 = (*lvp) >> 8 & 0xFF;
                    int p1 = (*lvp) >> 24 & 0xFF;
                    int pavg = (p0 + p1 + 1) >> 1;

                    if (pavg > lvmax) lvmax = pavg;
                    if (pavg < lvmin) lvmin = pavg;

                    /* Step 135: decide first, then write only what changed.
                     *
                     * Every block used to store four words unconditionally -
                     * 37080 blocks, so 148320 stores per pass, into a surface
                     * the display reads through the uncached view.  On a still
                     * subject almost every block holds exactly what it held
                     * last pass, and re-storing the same value costs the same
                     * as storing a new one.
                     *
                     * Comparing first is not an optimisation that changes the
                     * picture: the value written is identical, so the surface
                     * ends up byte-for-byte the same either way.  It only stops
                     * paying for the writes that say nothing. */
                    uint32_t c1 = 0, c2 = 0;
                    if (unlikely(pavg > zlh))
                    {
                        ovl_zg_hi++;
                        c1 = color_over;
                        c2 = color_over_2;
                        painted++;
                    }
                    else if (unlikely(pavg < zll))
                    {
                        c1 = color_under;
                        c2 = color_under_2;
                        painted++;
                    }
                    if (BP != c1) BP = c1;
                    if (BN != c2) BN = c2;
                    if (MP != c1) MP = c1;
                    if (MN != c2) MN = c2;
                }

                /* Step 97: the RGB path paints through nine different
                 * branches; one test after the chain counts all of them. */
                if (zebra_colorspace == 1 && !EXT_MONITOR_RCA && BP) painted++;
                    
                #undef MP
                #undef BP
                #undef BN
                #undef MN
            }
        }
    }

    /* Step 97: zero here means the luma test never fired on a single pixel -
     * the geometry / threshold question.  Non-zero means the decision was
     * made and ovl_zebra_buf names where the pixels went. */
    /* Step 106: only a pass that actually painted may report.  `zd` is false
     * on four passes out of five (Z is the "redraw zebras" flag), so the old
     * unconditional store let a skipped pass zero the counter right after a
     * painting one - which is why the 20:13 dump read zebra_words = 0 next to
     * zebra_max = 250 with 36716 pixels through the luma test.  The counter
     * looked like "nothing was drawn" when it only meant "the last call was a
     * skip". */
    if (zd)
    {
        ovl_zebra_words = (uint32_t) painted;
        ovl_zebra_lvmax = (uint32_t) lvmax;
        ovl_zebra_lvmin = (uint32_t) lvmin;
        /* Step 105: feed the clamp above.  Only when the pass actually sampled
         * something - a pass that walked no pixels leaves lvmax at 0, and 0
         * would drive the threshold to the floor. */
        if (lvmax > 0) zebra_prev_lvmax = lvmax;
    }
}
#endif

#ifdef FEATURE_FOCUS_PEAK

/* superseded by the peak_d2xy algorithm (2012-09-01)
static inline int peak_d1xy(uint8_t* p8)
{
    int p_cc = (int)(*p8);
    int p_rc = (int)(*(p8 + 2));
    int p_cd = (int)(*(p8 + vram_lv.pitch));
    
    int e_dx = ABS(p_rc - p_cc);
    int e_dy = ABS(p_cd - p_cc);
    
    int e = MAX(e_dx, e_dy);
    return peak_scaling[MIN(e, 255)];
}*/

static inline int peak_d2xy_sharpen(uint8_t* p8)
{
    int orig = (int)(*p8);
    int diff = orig * 4 - (int)(*(p8 + 2));
    diff -= (int)(*(p8 - 2));
    diff -= (int)(*(p8 + vram_lv.pitch));
    diff -= (int)(*(p8 - vram_lv.pitch));
    int v = orig + (diff << 2);
    return COERCE(v, 0, 255);
}

static inline int FAST calc_peak(const uint8_t* p8, const int pitch)
{
    // approximate second derivative with a Laplacian kernel:
    //     -1
    //  -1  4 -1
    //     -1
    const int p8_xmin1 = (int)(*(p8 - 2));
    const int p8_xplus1 = (int)(*(p8 + 2));
    const int p8_ymin1 = (int)(*(p8 - pitch));
    const int p8_yplus1 = (int)(*(p8 + pitch));

    int result = ((int)(*p8) * 4);
    result -= p8_xplus1 + p8_xmin1 + p8_yplus1 + p8_ymin1;

    int e = ABS(result);

    if (focus_peaking_filter_edges)
    {
        // filter out strong edges where first derivative is strong
        // as these are usually false positives
        int d1x = ABS(p8_xplus1 - p8_xmin1);
        int d1y = ABS(p8_yplus1 - p8_ymin1);
        int d1 = MAX(d1x, d1y);
        e = MAX(e - ((d1 << focus_peaking_filter_edges) >> 2), 0) * 2;
    }
    return e;
}

static inline int FAST peak_d2xy(const uint8_t* p8)
{
    return calc_peak(p8, vram_lv.pitch);
}

#ifdef FEATURE_FOCUS_PEAK_DISP_FILTER

//~ static inline int peak_blend_solid(uint32_t* s, int e, int thr) { return 0x4C7F4CD5; }
//~ static inline int peak_blend_raw(uint32_t* s, int e) { return (e << 8) | (e << 24); }
static inline int peak_blend_alpha(uint32_t* s, int e)
{
    // e=0 => cold (original color)
    // e=255 => hot (red)
    
    uint8_t* s8u = (uint8_t*)s;
    int8_t*  s8s = (int8_t*)s;

    int y_cold = *(s8u+1);
    int u_cold = *(s8s);
    int v_cold = *(s8s+2);
    
    // red (255,0,0)
    const int y_hot = 76;
    const int u_hot = -43;
    const int v_hot = 127;
    
    int er = 255-e;
    int y = (y_cold * er + y_hot * e) >> 8;
    int u = (u_cold * er + u_hot * e) >> 8;
    int v = (v_cold * er + v_hot * e) >> 8;
    
    return UYVY_PACK(u,y,v,y);
}

static int peak_scaling[256];

void FAST peak_disp_filter()
{
    uint32_t* src_buf;
    uint32_t* dst_buf;
    if (lv)
    {
        display_filter_get_buffers(&src_buf, &dst_buf);
    }
    else if (PLAY_OR_QR_MODE)
    {
        void* aux_buf = (void*)YUV422_HD_BUFFER_2;
        void* current_buf = get_yuv422_vram()->vram;
        if (!current_buf) return;
        int w = get_yuv422_vram()->width;
        int h = get_yuv422_vram()->height;
        int buf_size = w * h * 2;
        memcpy(aux_buf, current_buf, buf_size);
        
        src_buf = aux_buf;
        dst_buf = current_buf;
    }
    else return;

    static int thr = 50;
    static int thr_increment = 1;
    static int thr_delta = 0;
    
    #define FOCUSED_THR 64
    // the percentage selected in menu represents how many pixels are considered in focus
    // let's say above some FOCUSED_THR
    // so, let's scale edge value so that e=thr maps to e=FOCUSED_THR
    for (int i = 0, i_fthr = 0; i < 255; i++, i_fthr += FOCUSED_THR)
        peak_scaling[i] = MIN(i_fthr / thr, 255);
    
    int n_over = 0;
    int n_total = 720 * (os.y_max - os.y0) / 2;

    #define PEAK_LOOP for (int i = 720 * (os.y0/2), max = 720 * (os.y_max/2); i < max; i++)
    // generic loop:
    //~ for (int i = 720 * (os.y0/2); i < 720 * (os.y_max/2); i++)
    //~ {
        //~ int e = peak_compute((uint8_t*)&src_buf[i] + 1);
        //~ dst_buf[i] = peak_blend(&src_buf[i], e, blend_thr);
        //~ if (unlikely(e > FOCUSED_THR)) n_over++;
    //~ }
    
    if (focus_peaking_disp == 4) // raw
    {
        PEAK_LOOP
        {
            int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
            e = MIN(e * 4, 255);
            dst_buf[i] = (e << 8) | (e << 24);
        }
    }
    
    else if (focus_peaking_grayscale)
    {
        if (focus_peaking_disp == 1) 
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < FOCUSED_THR)) dst_buf[i] = src_buf[i] & 0xFF00FF00;
                else 
                { 
                    dst_buf[i] = 0x4C7F4CD5; // red
                    n_over++;
                }
            }
        }
        else if (focus_peaking_disp == 2) // alpha
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < 20)) dst_buf[i] = src_buf[i] & 0xFF00FF00;
                else dst_buf[i] = peak_blend_alpha(&src_buf[i], e);
                if (unlikely(e > FOCUSED_THR)) n_over++;
            }
        }
        else if (focus_peaking_disp == 3) // sharp
        {
            PEAK_LOOP
            {
                int e = peak_d2xy_sharpen((uint8_t*)&src_buf[i] + 1);
                dst_buf[i] = (src_buf[i] & 0xFF000000) | ((e & 0xFF) << 8);
            }
        }
    }
    else // color
    {
        if (focus_peaking_disp == 1) 
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < FOCUSED_THR)) dst_buf[i] = src_buf[i];
                else 
                { 
                    dst_buf[i] = 0x4C7F4CD5; // red
                    n_over++;
                }
            }
        }
        else if (focus_peaking_disp == 2) // alpha
        {
            PEAK_LOOP
            {
                int e = peak_d2xy((uint8_t*)&src_buf[i] + 1);
                e = peak_scaling[MIN(e, 255)];
                if (likely(e < 20)) dst_buf[i] = src_buf[i];
                else dst_buf[i] = peak_blend_alpha(&src_buf[i], e);
                if (unlikely(e > FOCUSED_THR)) n_over++;
            }
        }
        else if (focus_peaking_disp == 3) // sharp
        {
            PEAK_LOOP
            {
                int e = peak_d2xy_sharpen((uint8_t*)&src_buf[i] + 1);
                dst_buf[i] = (src_buf[i] & 0xFFFF00FF) | ((e & 0xFF) << 8);
            }
        }
    }

    // update threshold for next iteration
    if (1000 * n_over / n_total > (int)focus_peaking_pthr)
    {
        if (thr_delta > 0) thr_increment++; else thr_increment = 1;
        thr += thr_increment;
    }
    else
    {
        if (thr_delta < 0) thr_increment++; else thr_increment = 1;
        thr -= thr_increment;
    }

    thr_increment = COERCE(thr_increment, -10, 10);
    thr = COERCE(thr, 10, 255);
    
    if (focus_peaking_disp == 3) thr = 64;
}
#endif

/* Step 100: returns 1 when it actually wrote pixels, 0 when one of the four
 * occupancy guards turned it away.  The caller used to count calls, so
 * "nover = 4000, words = 0" and "nover = 4000, words = 4000" were
 * indistinguishable - and they mean opposite things. */
static int FAST focus_found_pixel(int x, int y, int e, int thr, uint8_t * const bvram)
{    
    int color = get_focus_color(thr, e);
    //~ int color = COLOR_RED;
    color = (color << 8) | color;
    
    uint16_t * const b_row = (uint16_t*)( bvram + BM_R(y) );   // 2 pixels
    uint16_t * const m_row = (uint16_t*)( bvram_mirror + BM_R(y) );   // 2 pixels

    const int x_half = x >> 1;
    uint32_t pixel = b_row[x_half];
    uint32_t mirror = m_row[x_half];
    const int pos = x_half + (BMPPITCH >> 1);
    uint32_t pixel2 = b_row[pos];
    uint32_t mirror2 = m_row[pos];
    if (mirror  & 0x8080) 
    { ovl_peak_gm++; return 0; }
    if (mirror2 & 0x8080)
    { ovl_peak_gm++; return 0; }
    /* Step 102: the two "pixel != 0 && pixel != mirror" tests are gone for the
     * same reason as the zebra's guards 1 and 2 - on DIGIC 6 the surface
     * bmp_vram_overlay() returns is not a record of what Canon drew, so a
     * non-zero word there says nothing about ownership.  On the 19:09 card
     * these two turned away all 7183 pixels that cleared the Laplacian
     * threshold (peak_nover = 0x1C0F, peak_words = 0).  Restoring a stale
     * peaking pixel is handled by the dirty_pixels list, which is cleared at
     * the top of the next pass. */

    if (dirty_pixels_num < MAX_DIRTY_PIXELS)
    {
        dirty_pixel_values[dirty_pixels_num] = pixel + (pixel2 << 16);
        dirty_pixels[dirty_pixels_num++] = (void*)&b_row[x_half] - (void*)bvram;
    }

    b_row[x_half] = b_row[pos] = 
    m_row[x_half] = m_row[pos] = color;
    return 1;
}

static void focus_found_pixel_playback(int x, int y, int e, int thr, uint8_t * const bvram)
{    
    int color = get_focus_color(thr, e);

    uint16_t * const b_row = (uint16_t*)( bvram + BM_R(y) );   // 2 pixels
    uint16_t * const m_row = (uint16_t*)( bvram_mirror + BM_R(y) );   // 2 pixels

    const int x_half = x >> 1;
    uint16_t pixel = b_row[x_half];
    uint16_t mirror = m_row[x_half];
    if (mirror  & 0x8080) 
        return;
    if (pixel  != 0 && pixel  != mirror)
        return;

    bmp_putpixel_fast(bvram, x, y, color);
    bmp_putpixel_fast(bvram, x+1, y, color);
}
#endif

// returns how the focus peaking threshold changed
static int FAST
draw_zebra_and_focus( int Z, int F )
{
    ovl_draw_call++;
    if (unlikely(!get_global_draw())) return 0;

    /* Step 120: nothing may be drawn on a buffer that is not a picture.
     *
     * The 19:46 photographs show the same red speckle on Canon's INFO screen -
     * which has no live image at all - as on the LiveView frame.  That is not a
     * threshold problem, it is ML painting over uninitialised memory: the
     * overlays were reading whichever buffer DispVCtrl happened to name, and two
     * of the three LV buffers are stale at any moment.
     *
     * lvp_pick_buffer() scores the candidates and lvp_frame_ok() says whether
     * the best of them is actually a picture.  When it is not, there is nothing
     * to describe, so the overlays stay off and the screen stays clean. */
    {
        extern int lvp_frame_ok(void);
        if (unlikely(!lvp_frame_ok())) { ovl_lv_fallback++; return 0; }
    }
    ovl_draw_pass++;

    /* Step 126: the per-pass cache invalidate is gone with the cached read.
     * vram_lv.vram is the uncached view again (see get_yuv422_vram), so there
     * is nothing to invalidate and 706 KB of cache maintenance per pass was
     * pure cost.  If the cached read comes back, this comes back with it. */

    uint8_t * const bvram = bmp_vram_overlay();
    if (unlikely(!bvram)) { ovl_bvram_null++; return 0; }

    /* Step 131: one invalidate per pass, before either scan reads.  Canon
     * writes the frame through the uncached view, so dropping our lines is the
     * whole of the coherency story. */
    {
        extern uint8_t *lvp_scan_ptr(void);
        g_scan_base = lvp_scan_ptr();
    }
    if (unlikely(!bvram_mirror)) { ovl_mirror_null++; return 0; }
    ovl_mirror_ok++;

    /* Step 97: everything below paints palette bytes into the indexed surface,
     * and only refresh_yuv_from_rgb() turns that into pixels on the LCD.  Until
     * now the flag was set by whoever else drew something (the LV HUD line), so
     * an overlay could be a frame or two behind the image it describes - or,
     * with the HUD off, never converted at all. */
    ml_refresh_display_needed = 1;
    
    #ifdef FEATURE_ZEBRA
    {
        /* Step 126: time the scan.  This is one of the three things that can
         * account for the half second the tester reports, and guessing which
         * has already cost two builds. */
        extern uint32_t perf_zebra_ms;
        uint32_t _z = (uint32_t) get_ms_clock();
        draw_zebras(Z);
        perf_zebra_ms += (uint32_t) get_ms_clock() - _z;
    }
    #endif
    
    #ifdef FEATURE_FOCUS_PEAK
    /* Step 97: focus_peaking_disp == 1 means "draw peaking from Canon's display
     * filter chain" - the CONFIG_DISPLAY_FILTERS path that 5D3 has and this
     * body does not.  Upstream still ships the early return, so on a body
     * without display filters setting that option silently disables peaking
     * altogether: the hiprio task draws nothing and nothing else ever will.
     * Compile the branch out instead of trusting a config value the user can
     * reach from the menu. */
    #ifdef CONFIG_DISPLAY_FILTERS
    if (focus_peaking && focus_peaking_disp && !EXT_MONITOR_CONNECTED)
    {
        if (lv) 
        {
            return 0; // it's drawn from display filters routine
        }
        else  // display filters are not called in playback
        {
            if (F != 1) return 0; // problem: we need to update the threshold somehow
            peak_disp_filter(); return 0; 
        }
    }
    #else
    (void) focus_peaking_disp;
    #endif

    /* Step 103: `thr` starts at a value that is deliberately not tiny - on a
     * noisy LV frame the first pass should already be selective, and the
     * percentile selector takes over from the second pass. */
    static int thr = 96;
    static int thr_delta = 0;
    static int thr_seeded = 0;

    if (F && focus_peaking)
    {
        ovl_peak_alloc = 0;
        ovl_peak_gm = 0;
        // clear previously written pixels
        if (unlikely(!dirty_pixels)) dirty_pixels = malloc(MAX_DIRTY_PIXELS * sizeof(int));
        if (unlikely(!dirty_pixels)) { ovl_peak_alloc = 1; return -1; }
        if (unlikely(!dirty_pixel_values)) dirty_pixel_values = malloc(MAX_DIRTY_PIXELS * sizeof(int));
        if (unlikely(!dirty_pixel_values)) { ovl_peak_alloc = 2; return -1; }
        int i;
        for (i = 0; i < dirty_pixels_num; i++)
        {
            #define B1 *(uint16_t*)(bvram + dirty_pixels[i])
            #define B2 *(uint16_t*)(bvram + dirty_pixels[i] + BMPPITCH)
            #define M1 *(uint16_t*)(bvram_mirror + dirty_pixels[i])
            #define M2 *(uint16_t*)(bvram_mirror + dirty_pixels[i] + BMPPITCH)

            if (likely((B1 == 0 || B1 == M1)) && likely((B2 == 0 || B2 == M2)))
            {
                B1 = M1 = dirty_pixel_values[i] & 0xFFFF;
                B2 = M2 = dirty_pixel_values[i] >> 16;
            }
            #undef B1
            #undef B2
            #undef M1
            #undef M2
        }
        dirty_pixels_num = 0;
        
        #ifdef CONFIG_BRINGUP_LV_FRAME_ALIAS
        /* Step 129: THE FOCUS-PEAK SCAN WAS READING A DIFFERENT FRAME.
         *
         * The zebra reads `get_yuv422_vram()->vram`, which step 127 made follow
         * DispVCtrl+0x78 on every call.  This branch read `lvp_frame_ptr()`,
         * which returns `lvp_ptr` - the value the boot probe latched, four
         * seconds after power-on, and never updated.  So on every pass the
         * zebra sampled the frame on the panel and the peaking sampled
         * whichever buffer Canon happened to be showing at boot.
         *
         * Two different 1080p frames of a moving scene are a few rows apart at
         * any given coordinate, and that is exactly the report: "峰值对焦比
         * 正常对焦轮廓略高一点点".  It is not a threshold and it is not the
         * sampling step - the marks were computed from the wrong picture.
         *
         * Same pointer as the zebra now.  If it is missing, fall back the old
         * way rather than drawing nothing. */
        extern uint32_t lvp_frame_ptr(void);
        uint32_t vram = (uint32_t)(g_scan_base ? g_scan_base : get_yuv422_vram()->vram);
        if (!vram) vram = lvp_frame_ptr();
        if (!vram) vram = (uint32_t) YUV422_LV_BUFFER_DISPLAY_ADDR;
        #else
        uint32_t vram = (uint32_t)CACHEABLE(YUV422_LV_BUFFER_DISPLAY_ADDR);
        #endif
        if (!vram) return 0;
        
        int off = get_y_skip_offset_for_overlays();
        int yStart = os.y0 + off + 8;
        int yEnd = os.y_max - off - 8;
        int xStart = os.x0 + 8;
        int xEnd = os.x_max - 8;
        int n_over = 0;
        int peak_painted = 0;   /* Step 100: focus_found_pixel() calls */

        #ifdef FEATURE_ANAMORPHIC_PREVIEW
        yStart = anamorphic_squeeze_bmp_y(yStart);
        yEnd   = anamorphic_squeeze_bmp_y(yEnd);
        #endif

        const uint8_t* p8; // that's a moving pointer
        
        zebra_update_lut();

        /** simple Laplacian filter
         *     -1
         *  -1  4 -1
         *     -1
         * 
         * Big endian:
         *  uyvy uyvy uyvy
         *  uyvy uYvy uyvy
         *  uyvy uyvy uyvy
         */

        int n_total = 0;

        /* Step 103: the edge-strength distribution, measured while we walk.
         *
         * The 19:26 frame was covered in red and blue speckle: peaking was
         * painting sensor noise.  The reason is visible in the numbers -
         * `peak_thr` was pinned at 255, its clamp, and `peak_nover` was still
         * 7183 of 46464 samples (15%).  The adaptation loop is
         *
         *     if (1000 * n_over / n_total > focus_peaking_pthr) thr += inc;
         *
         * which assumes `e` lives in 0..255 like a pixel value.  It does not:
         * peak_d2xy() sums absolute differences, so noise easily reaches
         * several hundred, the clamp stops the loop from ever catching up, and
         * the threshold stays below the noise floor forever.
         *
         * So stop guessing an absolute number.  Bin `e` into 64 buckets of 16
         * during the pass, then set the next pass's threshold at the bucket
         * that leaves focus_peaking_pthr per-mille of samples above it.  That
         * is scale-free: it works whatever peak_d2xy() returns, and it targets
         * a visible density instead of a magic constant. */
        static uint16_t ehist[64];
        memset(ehist, 0, sizeof(ehist));
        int e_measured = 0;

        if (lv) // fast, realtime
        {
            /* Step 132: /8, because the grid is now 4 rows by 2 columns.  It
             * was /6 for the old 3x2 grid; leaving it would overstate the
             * sample count by a third and drive the threshold below the noise
             * floor - which is exactly what "满天星" looks like. */
            n_total = ((yEnd - yStart) * (xEnd - xStart)) / 8;
            /* Step 132: four rows, not three.
             *
             * With the cached read reverted (see lvp_scan_ptr) this scan is
             * again ~232000 uncached reads per pass, and it is the largest
             * single item in the draw call.  A quarter fewer samples is a
             * quarter less time, and the step-128 row refinement picks the
             * best of four rows per mark, so the marks do not get sparser -
             * they just get chosen from a wider window. */
            for(int y = yStart; y < yEnd; y += 4)
            {
                /* Step 131: and the peaking scan samples two rows higher for the
             * opposite reason.  Its Laplacian is an absolute value, so a step
             * edge responds on both sides and the top-down scan takes the
             * upper one; the tester sees "峰值对焦叠加层比实际位置高一点", and
             * the 17:50 card measures +2.3 BMP rows.  Reading two rows up puts
             * the marks back on the contour. */
            uint32_t row = vram + BM2LV_R(y - 2);
                
                for (int x = xStart; x < xEnd; x += 2)
                {
                    p8 = (uint8_t *)(row + bm_lv_x_cache[x - BMP_W_MINUS]);

                    /* Step 110: deep shadow is noise, not focus.
                     *
                     * The 20:31 frame is a bright monitor over a dark desk.
                     * The percentile selector took the brightest 0.2% of edge
                     * strength, and because the monitor is smooth that 0.2% was
                     * almost entirely shadow noise on the desk - which is
                     * exactly where the red dots appeared.  `*p8` is the luma
                     * byte itself (bm_lv_x_cache stores BM2LV_X(x)*2 + 1, the
                     * offset of Y1), so the test is free. */
                    if (*p8 < 20) continue;

                    int e = peak_d2xy(p8);
                    if (e > 0 && e < 1024) { ehist[e >> 4]++; e_measured++; }
                    
                    /* executed for 1% of pixels */
                    if (unlikely(e >= thr))
                    {
                        n_over++;

                        /* Step 115: an edge is a line, a noise spike is a point.
                         *
                         * The 22:39 overlay is a uniform field of isolated red
                         * dots, which is what a percentile threshold does to a
                         * noisy frame: "the strongest 0.2% of gradient" is a
                         * statement about the frame's statistics, not about the
                         * picture, so on a smooth subject it selects grain.
                         *
                         * A real edge continues into the neighbouring sample;
                         * grain does not.  So require the next sample across to
                         * carry at least half the threshold before painting.
                         * The test runs only on the ~0.2% of samples that
                         * already passed, so it costs almost nothing, and the
                         * percentile selector sees the filtered count and
                         * settles lower by itself - which is the behaviour we
                         * want: the same amount of *edge*, not the same amount
                         * of noise. */
                        int supported = 1;
                        if (x + 2 < xEnd)
                        {
                            int e2 = peak_d2xy((uint8_t *)(row + bm_lv_x_cache[x + 2 - BMP_W_MINUS]));
                            if (e2 < (thr >> 1)) supported = 0;
                        }
                        if (!supported) continue;

                        /* Step 128: paint the row where the edge actually is.
                         *
                         * The scan walks three rows at a time, and the Laplacian
                         * responds anywhere within one row of the edge, so the
                         * first sampled row that clears the threshold can be a
                         * row or two above the contour.  On the 21:55 report
                         * that is exactly what the tester saw: "峰值对焦比正常
                         * 对焦轮廓略高一点点" - a small, systematic upward bias,
                         * not the 20% error of earlier builds.
                         *
                         * The fix costs nothing at the frame level: it runs only
                         * on the ~600 samples that already cleared the
                         * threshold, and it asks the frame which of the four
                         * candidate rows has the strongest response instead of
                         * assuming the sampled one.  Three extra Laplacians per
                         * mark, no magic constant, and it self-corrects if the
                         * bias ever goes the other way.
                         *
                         * Four rows and not three because the scan step is
                         * three: an edge between two samples can be up to two
                         * rows below the row that first responds to it. */
                        int dy = 0;
                        if (y > yStart)
                        {
                            int e_up = peak_d2xy(p8 - vram_lv.pitch);
                            if (e_up > e) { e = e_up; dy = -1; }
                        }
                        if (y + 1 < yEnd)
                        {
                            int e_dn = peak_d2xy(p8 + vram_lv.pitch);
                            if (e_dn > e) { e = e_dn; dy = 1; }
                        }
                        if (y + 2 < yEnd)
                        {
                            int e_dn2 = peak_d2xy(p8 + 2 * vram_lv.pitch);
                            if (e_dn2 > e) { e = e_dn2; dy = 2; }
                        }

                        if (unlikely(dirty_pixels_num >= MAX_DIRTY_PIXELS)) break; // threshold too low, abort
                        /* Step 105: a hard ceiling on the drawn pixels.
                         *
                         * The percentile selector targets 0.2% of the frame,
                         * but a frame can have one region - the textured bottom
                         * fifth in the 19:53 report - where almost every sample
                         * clears the threshold, and the selector cannot help
                         * because it balances the frame as a whole.  Capping
                         * the painted count keeps peaking a line drawing instead
                         * of a carpet in that region. */
                        if (peak_painted < 900)
                            peak_painted += focus_found_pixel(x, y + dy, e, thr, bvram);
                    }
                }
            }
        }
        else // playback - can be slower and more accurate
        {
            n_total = ((yEnd - yStart) * (xEnd - xStart));
            for(int y = yStart; y < yEnd; y ++)
            {
                uint32_t row = vram + BM2LV_R(y);
                
                for (int x = xStart; x < xEnd; x ++)
                {
                    p8 = (uint8_t *)(row + bm_lv_x_cache[x - BMP_W_MINUS]);
                    int e = peak_d2xy(p8);
                    
                    /* executed for 1% of pixels */
                    if (unlikely(e >= thr))
                    {
                        n_over++;

                        if (unlikely(dirty_pixels_num >= MAX_DIRTY_PIXELS)) // threshold too low, abort
                            break;

                        if (F==1) focus_found_pixel_playback(x, y, e, thr, bvram);
                        peak_painted++;
                    }
                }
            }
        }

        //~ bmp_printf(FONT_LARGE, 10, 50, "%d ", thr);
        
        /* Step 103: pick the threshold from the distribution instead of
         * integrating towards it.  `want` is how many samples should end up
         * above the threshold: focus_peaking_pthr per mille of the frame, at
         * least one.  Walk the buckets from the top and stop where that many
         * samples have been accumulated; the bucket's lower edge is the new
         * threshold.  One frame of lag, which is invisible.
         *
         * If the pass produced no usable measurements (playback, or a buffer
         * full of zeros) keep the previous threshold rather than dropping to
         * zero and painting the whole screen. */
        if (e_measured > 0 && n_total > 0)
        {
            int pthr = focus_peaking_pthr;
            if (pthr <= 0) pthr = 10;                 /* 1% */
            if (pthr > 200) pthr = 200;               /* never more than 20% */
            uint32_t want = (uint32_t) n_total * (uint32_t) pthr / 1000;
            if (want < 1) want = 1;

            uint32_t acc = 0;
            int b = 63;
            for (; b > 0; b--)
            {
                acc += ehist[b];
                if (acc >= want) break;
            }
            int next_thr = b * 16;

            /* Step 110: and never below a third of the strongest edge in the
             * frame.  The percentile alone answers "the top 0.2% of this
             * picture", which on a picture with one smooth bright area is
             * "the noise in the dark corner".  Requiring an edge to be within
             * a factor of three of the best edge in the frame keeps the marks
             * on real structure - the strongest edge is whatever the lens is
             * actually resolving, so the threshold follows focus, not gain. */
            int btop = 63;
            while (btop > 0 && !ehist[btop]) btop--;
            int emax_est = btop * 16 + 15;
            int floor_thr = emax_est / 3;
            if (next_thr < floor_thr) next_thr = floor_thr;

            /* Step 115: a second floor, tied to the noise instead of to the
             * maximum.
             *
             * emax/3 still lets the threshold collapse when the strongest
             * gradient in the frame *is* grain - on the 22:39 frame the
             * brightest "edge" was noise on a smooth monitor.  The median
             * gradient is the noise floor itself, so "at least three times the
             * median" means "structure the lens actually resolved", and it does
             * not care about gain, exposure or scene content. */
            int emed = 0;
            {
                int acc2 = 0;
                for (int b2 = 0; b2 < 64; b2++)
                {
                    acc2 += ehist[b2];
                    if (acc2 >= e_measured / 2) { emed = b2 * 16 + 8; break; }
                }
                int noise_floor = emed * 3 / 2;
                if (next_thr < noise_floor) next_thr = noise_floor;
            }

            if (next_thr < 24) next_thr = 24;

            /* Step 117: the percentile is a SEED, not a reset.
             *
             * Step 116's integrator was applied on top of `thr = next_thr`, so
             * every pass restarted from the selector's answer and took exactly
             * one step.  A correction that never accumulates is not a loop, and
             * that is why peak_words was still 95 on the 23:20 card with
             * peak_nover = 691 and a target of 372.  Seed once, then let the
             * loop own the value; the selector only caps how far it may drift
             * upward. */
            if (!thr_seeded) { thr = next_thr; thr_seeded = 1; }
            if (thr > next_thr * 3) thr = next_thr * 3;

            /* Step 116: close the loop on the number actually painted.
             *
             * The percentile selector answers a question about the frame's
             * gradient statistics, and the support filter of step 115 then
             * throws most of that answer away.  On the 23:04 card the two
             * together left 54 marks on a 720x480 frame - invisible, which is
             * exactly the tester's "峰值对焦依旧没起作用".
             *
             * So the selector is only the starting guess now, and a slow
             * integrator walks the threshold until the *painted* count lands
             * near the target.  The floor is what keeps it off the noise: it
             * can never fall below 1.5x the median gradient, and the median is
             * the noise floor itself.  Three times the median (step 115) was
             * too strict for a low-contrast subject - it is a floor, not the
             * operating point. */
            {
                int want = (int) n_total * (focus_peaking_pthr > 0 ? (int) focus_peaking_pthr : 8) / 1000;
                if (want < 32) want = 32;
                if (peak_painted * 2 < want)       thr -= (thr >> 4) + 1;
                else if (peak_painted > want * 2)  thr += (thr >> 4) + 1;
                int fl = emed * 3 / 2;
                if (thr < fl) thr = fl;
                if (thr < 16)   thr = 16;
                if (thr > 4000) thr = 4000;
            }
            thr_delta = 0;
        }
        else
        {
            /* No measurements: hold, and keep the old integrator alive only so
             * a body that never fills the histogram still does something. */
            if (1000 * n_over / (n_total ? n_total : 1) > (int)focus_peaking_pthr)
                thr += 2;
            else
                thr -= 2;
            thr = COERCE(thr, 24, 1000);
        }

        /* Step 100: the three numbers that say which way peaking failed.
         * thr pinned at 15 with n_over = 0 means the Laplacian found nothing at
         * the most permissive setting, so the reader is looking at the wrong
         * memory - not at a threshold. */
        ovl_peak_thr   = (uint32_t) thr;
        ovl_peak_nover = (uint32_t) n_over;
        ovl_peak_words = (uint32_t) peak_painted;
        ovl_peak_ntotal = (uint32_t) n_total;

        if (n_over > MAX_DIRTY_PIXELS)
            return thr_delta;
    }

    return thr_delta;
    #endif
    
    return 0;
}

static void guess_focus_peaking_threshold()
{
#ifdef FEATURE_FOCUS_PEAK
    if (!focus_peaking) return;
    int prev_thr_delta = 1234;
    for (int i = 0; i < 50; i++)
    {
        int thr_delta = draw_zebra_and_focus(0,2);
        //~ bmp_printf(FONT_LARGE, 0, 0, "%x ", thr_delta); msleep(1000);
        if (!thr_delta) break;
        if (prev_thr_delta != 1234 && SGN(thr_delta) != SGN(prev_thr_delta)) break;
        prev_thr_delta = thr_delta;
    }
#endif
}


// clear only zebra, focus assist and whatever else is in BMP VRAM mirror
static void
clrscr_mirror( void )
{
    if (!lv && !PLAY_OR_QR_MODE) return;
    if (!get_global_draw()) return;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    if (!bvram_mirror) return;

    int x, y;
    for( y = os.y0; y < os.y_max; y++ )
    {
        for( x = os.x0; x < os.x_max; x += 4 )
        {
            uint32_t* bp = (uint32_t*)bvram        + BM(x,y)/4;
            uint32_t* mp = (uint32_t*)bvram_mirror + BM(x,y)/4;
            #define BP (*bp)
            #define MP (*mp)
            if (BP != 0)
            { 
                if (BP == MP) BP = MP = 0;
                else little_cleanup(bp, mp);
            }           
            #undef MP
            #undef BP
        }
    }
}

#ifdef FEATURE_ZEBRA
static MENU_UPDATE_FUNC(zebra_draw_display)
{
    unsigned z = MENU_CURRENT_VALUE;
    
    int over_disabled = (zebra_level_hi > 100);
    int under_disabled = (zebra_level_lo == 0);
    
    if (z)
    {
        MENU_SET_VALUE(
            "%s, ",
            zebra_colorspace == 0 ? "Luma" :
            zebra_colorspace == 1 ? "RGB" : "LumaFast"
        );
    
        if (over_disabled)
        {
            MENU_APPEND_VALUE(
                "under %d%%",
                zebra_level_lo
            );
        }
        else if (under_disabled)
        {
            MENU_APPEND_VALUE(
                "over %d%%",
                zebra_level_hi
            );
        }
        else
        {
            MENU_APPEND_VALUE(
                "%d..%d%%",
                zebra_level_lo, zebra_level_hi
            );
        }
    }

    #ifdef FEATURE_RAW_ZEBRAS
    if (z && can_use_raw_overlays_menu())
    {
        raw_zebra_update(entry, info);
        if (RAW_ZEBRA_ENABLE) MENU_SET_VALUE("RAW RGB");
    }
    #endif
}

static MENU_UPDATE_FUNC(zebra_param_not_used_for_raw)
{
    #ifdef FEATURE_RAW_ZEBRAS
    if (raw_zebra_enable && can_use_raw_overlays_menu())
        MENU_SET_WARNING(RAW_ZEBRA_ENABLE ? MENU_WARN_NOT_WORKING : MENU_WARN_ADVICE, "Not used for RAW zebras.");
    #endif
}

static MENU_UPDATE_FUNC(zebra_level_display)
{
    int level = MENU_CURRENT_VALUE;
    if (level == 0 || level > 100)
    {
        MENU_SET_VALUE("Disabled");
        MENU_SET_ICON(MNI_PERCENT_OFF, 0);
        MENU_SET_ENABLED(0);
    }
    else
    {
        MENU_SET_VALUE(
            "%d%% (%d)",
            level, 0, 
            (level * 255 + 50) / 100
        );
    }
    
    zebra_param_not_used_for_raw(entry, info);
}
#endif


#ifdef FEATURE_FOCUS_PEAK
static MENU_UPDATE_FUNC(focus_peaking_display)
{
    unsigned f = MENU_CURRENT_VALUE;
    if (f)
        MENU_SET_VALUE(
            "ON,%d.%d,%s%s",
            focus_peaking_pthr / 10, focus_peaking_pthr % 10, 
            focus_peaking_color == 0 ? "R" :
            focus_peaking_color == 1 ? "G" :
            focus_peaking_color == 2 ? "B" :
            focus_peaking_color == 3 ? "C" :
            focus_peaking_color == 4 ? "M" :
            focus_peaking_color == 5 ? "Y" :
            focus_peaking_color == 6 ? "global" :
            focus_peaking_color == 7 ? "local" : "err",
            focus_peaking_grayscale ? ",Gray" : ""
        );
}

static void focus_peaking_adjust_thr(void* priv, int delta)
{
    focus_peaking_pthr = (int)focus_peaking_pthr + (focus_peaking_pthr < 10 ? 1 : 5) * delta;
    if ((int)focus_peaking_pthr > 50) focus_peaking_pthr = 1;
    if ((int)focus_peaking_pthr <= 0) focus_peaking_pthr = 50;
}
#endif

#ifdef FEATURE_WAVEFORM
static MENU_UPDATE_FUNC(waveform_print)
{
    if (waveform_draw)
        MENU_SET_VALUE(
            waveform_size == 0 ? "Small" : 
            waveform_size == 1 ? "Large" : 
                                 "FullScreen"
        );
}
#endif

#ifdef FEATURE_GLOBAL_DRAW
static MENU_UPDATE_FUNC(global_draw_display)
{
    if (disp_profiles_0)
    {
        MENU_SET_RINFO("DISP %d", get_disp_mode());
        if (entry->selected && info->can_custom_draw) bmp_printf(FONT(FONT_MED, COLOR_CYAN, COLOR_BLACK), 700 - font_med.width * strlen(Q_BTN_NAME), info->y + font_large.height, Q_BTN_NAME);
    }

    #ifdef CONFIG_5D3
    if (hdmi_code >= 5 && video_mode_resolution>0) // unusual VRAM parameters
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not compatible with HDMI 50p/60p.");
    #endif
    if (lv && lv_disp_mode && ZEBRAS_IN_LIVEVIEW)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Press " INFO_BTN_NAME " (outside ML menu) to turn Canon displays off.");
    if (global_draw && lv && !ZEBRAS_IN_LIVEVIEW)
    {
        MENU_SET_ENABLED(0);
    }
    if (global_draw && !lv && !ZEBRAS_IN_QUICKREVIEW)
    {
        MENU_SET_ENABLED(0);
    }
}
#endif

#ifdef FEATURE_MAGIC_ZOOM
static MENU_UPDATE_FUNC(zoom_overlay_display)
{
    if (zoom_overlay_enabled) MENU_SET_VALUE(
        "%s%s%s%s%s",
        zoom_overlay_trigger_mode == 0 ? "err" :
#ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
        zoom_overlay_trigger_mode == 1 ? "HalfS, " :
        zoom_overlay_trigger_mode == 2 ? "Focus, " :
        zoom_overlay_trigger_mode == 3 ? "F+HS, " : "ALW, ",
#else
        zoom_overlay_trigger_mode == 1 ? "Zrec, " :
        zoom_overlay_trigger_mode == 2 ? "F+Zr, " :
        zoom_overlay_trigger_mode == 3 ? "(+), " : "ALW, ",
#endif

        zoom_overlay_trigger_mode == 0 ? "" :
            zoom_overlay_size == 0 ? "Small, " :
            zoom_overlay_size == 1 ? "Med, " :
            zoom_overlay_size == 2 ? "Large, " : "FullScreen",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_pos == 0 ? "AFbox, " :
            zoom_overlay_pos == 1 ? "TL, " :
            zoom_overlay_pos == 2 ? "TR, " :
            zoom_overlay_pos == 3 ? "BR, " :
            zoom_overlay_pos == 4 ? "BL, " : "err",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_x == 0 ? "1:1" :
            zoom_overlay_x == 1 ? "2:1" :
            zoom_overlay_x == 2 ? "3:1" :
            zoom_overlay_x == 3 ? "4:1" : "err",

        zoom_overlay_trigger_mode == 0 || zoom_overlay_size == 3 ? "" :
            zoom_overlay_split == 0 ? "" :
            zoom_overlay_split == 1 ? ", Ss" :
            zoom_overlay_split == 2 ? ", Sz" : "err"

    );

    if (EXT_MONITOR_RCA)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work with SD monitors");
    else if (hdmi_code >= 5)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work in HDMI 1080i.");
    #if defined(CONFIG_DISPLAY_FILTERS) && defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER) && !defined(CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY)
    extern int display_broken_for_mz(); /* tweaks.c */
    if (display_broken_for_mz())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "After using display filters, go outside LiveView and back.");
    #endif
    #if !defined(CONFIG_6D) && !defined(CONFIG_5D3) && !defined(CONFIG_EOSM)
    else if (is_movie_mode() && video_mode_fps > 30)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom does not work well in current video mode");
    #endif
    else if (is_movie_mode() && video_mode_crop && zoom_overlay_size == 3)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Full-screen Magic Zoom does not work in crop mode");
    else if (zoom_overlay_enabled && zoom_overlay_trigger_mode && !get_zoom_overlay_trigger_mode() && get_global_draw()) // MZ enabled, but for some reason it doesn't work in current mode
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Magic Zoom is not available in this mode");
}
#endif

#ifdef FEATURE_SPOTMETER
static MENU_UPDATE_FUNC(spotmeter_menu_display)
{
    if (spotmeter_draw)
    {
        MENU_SET_VALUE(
            "%s%s",
            
            spotmeter_formula == 0 ? "Percent" :
            spotmeter_formula == 1 ? "0..255" :
            spotmeter_formula == 2 ? "RGB" :          
            spotmeter_formula == 3 ? "RAW" : "Percent RGB",

            spotmeter_draw && spotmeter_position ? ", AFbox" : ""
        );
        
        #ifdef FEATURE_RAW_SPOTMETER
        if (spotmeter_formula == 3)
        {
            menu_checkdep_raw(entry, info);
        }
        #endif
    }
}
#endif

void get_spot_yuv_ex(int size_dxb, int dx, int dy, int* Y, int* U, int* V, int draw, int erase)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return;
    const uint16_t*     vr = (void*) vram->vram;
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    int                 x, y;

    int xcb = os.x0 + os.x_ex/2 + dx;
    int ycb = os.y0 + os.y_ex/2 + dy;
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(size_dxb);

    if (erase)
    {
        // clean previous marker
        static int spy_pre_xcb = -1;
        static int spy_pre_ycb = -1;
        if ( spy_pre_xcb != -1 && spy_pre_ycb != -1  && (spy_pre_xcb != xcb || spy_pre_ycb != ycb) ) {
            bmp_draw_rect(0, spy_pre_xcb - size_dxb, spy_pre_ycb - size_dxb, 2*size_dxb, 2*size_dxb);
        }
        spy_pre_xcb = xcb;
        spy_pre_ycb = ycb;
    }
    
    if (draw)
    {
        bmp_draw_rect(COLOR_WHITE, xcb - size_dxb, ycb - size_dxb, 2*size_dxb, 2*size_dxb);
    }
    
    unsigned sy = 0;
    int32_t su = 0, sv = 0; // Y is unsigned, U and V are signed
    // Sum the values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint16_t p = vr[ x + y * width ];
            sy += (p >> 8) & 0xFF;
            if (x % 2) sv += (int8_t)(p & 0x00FF); else su += (int8_t)(p & 0x00FF);
        }
    }

    const int dx1_two_plus1 = (2 * dxl + 1);
    const int val = (dxl + 1) * dx1_two_plus1;
    sy /= dx1_two_plus1 * dx1_two_plus1;
    su /= val;
    sv /= val;

    *Y = sy;
    *U = su;
    *V = sv;
}

void get_spot_yuv(int dxb, int* Y, int* U, int* V)
{
    get_spot_yuv_ex(dxb, 0, 0, Y, U, V, 1, 0);
}

// for surface cleaning
static int spm_pre_xcb = -1;
static int spm_pre_ycb = -1;

int get_spot_motion(int dxb, int xcb, int ycb, int draw)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return 0;
    #ifdef CONFIG_BRINGUP_LV_FRAME_ALIAS
    /* Step 74: vr1 was already the raw alias (correct), but vr2 came from
     * get_fastrefresh_422_buf()->CACHEABLE() and pointed at the static
     * 0x3F... region.  Route both through the probe pointer; the helper is
     * also fixed in vram.c so the two readers agree. */
    extern uint32_t lvp_frame_ptr(void);
    uint32_t raw = lvp_frame_ptr();
    if (!raw) raw = (uint32_t) YUV422_LV_BUFFER_DISPLAY_ADDR;
    const uint16_t*     vr1 = (void*)raw;
    const uint16_t*     vr2 = (void*)get_fastrefresh_422_buf();
    #else
    const uint16_t*     vr1 = (void*)YUV422_LV_BUFFER_DISPLAY_ADDR;
    const uint16_t*     vr2 = (void*)get_fastrefresh_422_buf();
    #endif
    uint8_t * const     bm = bmp_vram();
    if (!bm) return 0;
    const unsigned      width = vram->width;
    int                 x, y;


    const int xcl = BM2LV_X(xcb);
    const int ycl = BM2LV_Y(ycb);
    const int dxl = BM2LV_DX(dxb);

	// surface cleaning
	if ( spm_pre_xcb != -1 && spm_pre_ycb != -1 && draw && (spm_pre_xcb != xcb || spm_pre_ycb != ycb) ) {
		int p_xcl = BM2LV_X(spm_pre_xcb);
		int p_ycl = BM2LV_Y(spm_pre_ycb);
		int ymax = p_ycl + dxl+5;
		int xmax = p_xcl + dxl+5;
		int x, y;
		for( y = p_ycl - (dxl+5) ; y <= ymax ; y++ ) {
		    const int yskip = y * BMPPITCH;
		    for( x = p_xcl - (dxl+5) ; x <= xmax ; x++ )
		    {
		        bm[x + yskip] = 0;
		    }
		}
	}

	spm_pre_xcb = xcb;
	spm_pre_ycb = ycb;

    for (int ddxb = dxb; ddxb < dxb+5; ddxb++) {
		draw_line(xcb - ddxb, ycb - ddxb, xcb + ddxb, ycb - ddxb, COLOR_WHITE);
		draw_line(xcb + ddxb, ycb - ddxb, xcb + ddxb, ycb + ddxb, COLOR_WHITE);
		draw_line(xcb + ddxb, ycb + ddxb, xcb - ddxb, ycb + ddxb, COLOR_WHITE);
		draw_line(xcb - ddxb, ycb + ddxb, xcb - ddxb, ycb - ddxb, COLOR_WHITE);
    }

    unsigned D = 0;
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        const int yskip = y * width;
        const int y_skip_pitch = y * BMPPITCH;
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            const int pos = x + yskip;
            int p1 = (vr1[pos] >> 8) & 0xFF;
            int p2 = (vr2[pos] >> 8) & 0xFF;
            int dif = ABS(p1 - p2);
            D += dif;
            if (draw) bm[x + y_skip_pitch] = falsecolor_value_ex(5, dif & 0xFF);
        }
    }

    D <<= 1;
    const int val = (2 * dxl + 1);
    D /= val * val;
    return D;
}

int get_spot_focus(int dxb)
{
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return 0;
    const uint32_t*     vr = (uint32_t*) vram->vram; // 2px
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    int                 x, y;
    
    unsigned sf = 0;
    unsigned br = 0;

    int xcb = os.x0 + os.x_ex/2;
    int ycb = os.y0 + os.y_ex/2;
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(dxb);
    
    // Sum the absolute difference of values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        const int yskip = y * (width >> 1);
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint32_t p = vr[ x/2 + yskip ];
            int32_t p0 = (p >> 24) & 0xFF;
            int32_t p1 = (p >>  8) & 0xFF;
            sf += ABS(p1 - p0);
            br += p1 + p0;
        }
    }
    return sf / (br >> 14);
}

#ifdef FEATURE_SPOTMETER

static int spot_prev_xcb = 0;
static int spot_prev_ycb = 0;
static int spotmeter_dirty = 0;

// will be called from prop_handler PROP_LV_AFFRAME
// no BMP_LOCK here, please
void
spotmeter_erase()
{
    if (!spotmeter_dirty) return;
    spotmeter_dirty = 0;

    int xcb = spot_prev_xcb;
    int ycb = spot_prev_ycb;
    int dx = spotmeter_formula == 2 ? 52 : (spotmeter_formula == SPTMTR_F_RGB_PERCENT ? 80: 26); 
    int y0 = -13;
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    uint32_t* B = (uint32_t*)bmp_vram();
    for(int y = (ycb&~1) + y0 ; y <= (ycb&~1) + 36 ; y++ )
    {
        for(int x = xcb - dx ; x <= xcb + dx ; x+=4 )
        {
            uint8_t* m = (uint8_t*)(&(M[BM(x,y)/4])); //32bit to 8bit 
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            m++;
            if (*m == 0x80) *m = 0;
            B[BM(x,y)/4] = 0;
        }
    }
}

/* spotmeter position in QR mode */
/* (in LiveView it's linked to focus box, but in QR we can't always move the LV box) */
static int spotmeter_playback_offset_x = 0;
static int spotmeter_playback_offset_y = 0;

static void spotmeter_step()
{
    if (gui_menu_shown()) return;
    if (!get_global_draw()) return;
    if (digic_zoom_overlay_enabled()) return; // incorrect readings
    //~ if (!lv) return;
    if (!PLAY_OR_QR_MODE)
    {
        if (!lv_luma_is_accurate()) return;
    }
    struct vram_info *  vram = get_yuv422_vram();

    if( !vram->vram )
        return;

    if (!PLAY_OR_QR_MODE)
        spotmeter_erase();
    
    const uint16_t*     vr = (uint16_t*) vram->vram;
    const unsigned      width = vram->width;
    //~ const unsigned      pitch = vram->pitch;
    //~ const unsigned      height = vram->height;
    const unsigned      dxb = spotmeter_size;
    //unsigned        sum = 0;
    int                 x, y;

    int xcb = os.x0 + os.x_ex/2;
    int ycb = os.y0 + os.y_ex/2;
    
    if (spotmeter_position == 1) // AF frame
    {
        int aff_x0 = 360;
        int aff_y0 = 240;
        if (lv)
        {
            if (lv_dispsize == 1)
                get_afframe_pos(720, 480, &aff_x0, &aff_y0);
        }
        else
        {
            spotmeter_playback_offset_x = COERCE(spotmeter_playback_offset_x, -300, 300);
            spotmeter_playback_offset_y = COERCE(spotmeter_playback_offset_y, -200, 200);
            aff_x0 = 360 + spotmeter_playback_offset_x;
            aff_y0 = 240 + spotmeter_playback_offset_y;
        }
        xcb = N2BM_X(aff_x0);
        ycb = N2BM_Y(aff_y0);
        xcb = COERCE(xcb, os.x0 + 50, os.x_max - 50);
        ycb = COERCE(ycb, os.y0 + 50, os.y_max - 50);
    }
    
    // save coords, so we know where to erase the spotmeter from
    spot_prev_xcb = xcb;
    spot_prev_ycb = ycb;
    spotmeter_dirty = 1;
    
    int xcl = BM2LV_X(xcb);
    int ycl = BM2LV_Y(ycb);
    int dxl = BM2LV_DX(dxb);
    
    unsigned sy = 0;
    int32_t su = 0, sv = 0; // Y is unsigned, U and V are signed
    // Sum the values around the center
    for( y = ycl - dxl ; y <= ycl + dxl ; y++ )
    {
        for( x = xcl - dxl ; x <= xcl + dxl ; x++ )
        {
            uint16_t p = vr[ x + y * width ];
            sy += (p >> 8) & 0xFF;
            if (x % 2) sv += (int8_t)(p & 0x00FF); else su += (int8_t)(p & 0x00FF);
        }
    }

    const int two_dx1_plus1 = (2 * dxl + 1);
    const int val = (dxl + 1) * two_dx1_plus1;
    sy /= two_dx1_plus1 * two_dx1_plus1;
    su /= val;
    sv /= val;

    // Scale to 100%
    const unsigned      scaled = (101 * sy) >> 8;

    #ifdef FEATURE_RAW_SPOTMETER
    int raw_luma = 0;
    int raw_ev = 0;
    if (can_use_raw_overlays() && raw_update_params())
    {
        const int xcr = BM2RAW_X(xcb);
        const int ycr = BM2RAW_Y(ycb);
        const int dxr = BM2RAW_DX(dxb);

        raw_luma = 0;
        int raw_count = 0;
        for( y = ycr - dxr ; y <= ycr + dxr ; y++ )
        {
            if (y < raw_info.active_area.y1 || y > raw_info.active_area.y2) continue;
            for( x = xcr - dxr ; x <= xcr + dxr ; x++ )
            {
                if (x < raw_info.active_area.x1 || x > raw_info.active_area.x2) continue;

                raw_luma += raw_get_pixel(x, y);
                raw_count++;
                
                /* define this to check if spotmeter reads from the right place;
                 * you should see some gibberish on raw zebras, right inside the spotmeter box */
                #ifdef RAW_SPOTMETER_TEST
                raw_set_pixel(raw_buf, x, y, rand());
                #endif
            }
        }
        if (!raw_count) return;
        raw_luma /= raw_count;
        raw_ev = (int) roundf(10.0 * raw_to_ev(raw_luma));
    }
    #endif
    
    // spotmeter color: 
    // black on transparent, if brightness > 60%
    // white on transparent, if brightness < 50%
    // previous value otherwise
    
    // if false color is active, draw white on semi-transparent gray

    // protect the surroundings from zebras
    #ifndef RAW_SPOTMETER_TEST
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    uint32_t* B = (uint32_t*)bmp_vram();

    int dx = spotmeter_formula == 2 ? 52 : 26;
    int y0 = arrow_keys_shortcuts_active() ? (int)(36 - font_med.height) : (int)(-13);
    for( y = (ycb&~1) + y0 ; y <= (ycb&~1) + 36 ; y++ )
    {
        for( x = xcb - dx ; x <= xcb + dx ; x+=4 )
        {
            uint8_t* m = (uint8_t*)(&(M[BM(x,y)/4])); //32bit to 8bit 
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            m++;
            if (!(*m & 0x80)) *m = 0x80;
            B[BM(x,y)/4] = 0;
        }
    }
    #endif
    
    static int fg = 0;
    if (scaled > 60) fg = COLOR_BLACK;
    if (scaled < 50 || falsecolor_draw) fg = COLOR_WHITE;
    int bg = fg == COLOR_BLACK ? COLOR_WHITE : COLOR_BLACK;
    int fnt = FONT(SHADOW_FONT(FONT_MED), fg, bg);

    if (!arrow_keys_shortcuts_active())
    {
        bmp_draw_rect(COLOR_WHITE, xcb - dxb, ycb - dxb, 2*dxb+1, 2*dxb+1);
        bmp_draw_rect(COLOR_BLACK, xcb - dxb + 1, ycb - dxb + 1, 2*dxb+1-2, 2*dxb+1-2);
    }
    ycb += dxb + 20;
    ycb -= font_med.height/2;

    #ifdef FEATURE_RAW_SPOTMETER
    if (spotmeter_formula == 3)
    {
        if (can_use_raw_overlays())
        {
            bmp_printf(
                fnt | FONT_ALIGN_CENTER,
                xcb, ycb, 
                "-%d.%d EV",
                -raw_ev/10, 
                -raw_ev%10
            );
        }
        else // will fall back to percent if no raw data is available
        {
            goto fallback_from_raw;
        }
    }
    #endif
    
    if (spotmeter_formula <= 1)
    {
#ifdef FEATURE_RAW_SPOTMETER
fallback_from_raw:
#endif
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "%3d%s",
            spotmeter_formula == 1 ? sy : scaled,
            spotmeter_formula == 1 ? "" : "%"
        );
    }
    else if (spotmeter_formula == 2)
    {
        int uyvy = UYVY_PACK(su,sy,sv,sy);
        int R,G,B,Y;
        COMPUTE_UYVY2YRGB(uyvy, Y, R, G, B);
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "#%02x%02x%02x",
            R,G,B
        );
    }
    else if (spotmeter_formula == SPTMTR_F_RGB_PERCENT)
    {
        int uyvy = UYVY_PACK(su,sy,sv,sy);
        int R,G,B,Y;
        COMPUTE_UYVY2YRGB(uyvy, Y, R, G, B);
        bmp_printf(
            fnt | FONT_ALIGN_CENTER,
            xcb, ycb, 
            "%3d%s%3d%s%3d%s",
            R*100/255,"%", G*100/255, "%", B*100/255, "%"
        );
    }
}

#endif

#ifdef FEATURE_GHOST_IMAGE

static MENU_UPDATE_FUNC(transparent_overlay_display)
{
    if (transparent_overlay && (transparent_overlay_offx || transparent_overlay_offy))
        MENU_SET_VALUE(
            "ON, dx=%d, dy=%d", 
            transparent_overlay_offx, 
            transparent_overlay_offy
        );
    transparent_overlay_hidden = 0;
}

static void transparent_overlay_offset(int dx, int dy)
{
    transparent_overlay_offx = COERCE((int)transparent_overlay_offx + dx, -650, 650);
    transparent_overlay_offy = COERCE((int)transparent_overlay_offy + dy, -400, 400);
    transparent_overlay_hidden = 0;
    redraw();
}

static void transparent_overlay_center_or_toggle()
{
    if (transparent_overlay_offx || transparent_overlay_offy) // if off-center, just center it
    {
        transparent_overlay_offset_clear(0, 0);
        transparent_overlay_offset(0, 0);
    }
    else // if centered, hide it or show it back
    {
        transparent_overlay_hidden = !transparent_overlay_hidden;
        redraw();
    }
}

static void transparent_overlay_offset_clear(void* priv, int delta)
{
    transparent_overlay_offx = transparent_overlay_offy = 0;
}

int handle_transparent_overlay(struct event * event)
{
    if (transparent_overlay && event->param == BGMT_LV && PLAY_OR_QR_MODE)
    {
        schedule_transparent_overlay();
        return 0;
    }

    if (!get_global_draw()) return 1;

    if (transparent_overlay && liveview_display_idle() && !gui_menu_shown())
    {
        if (event->param == BGMT_PRESS_UP)
        {
            transparent_overlay_offset(0, -40);
            return 0;
        }
        if (event->param == BGMT_PRESS_DOWN)
        {
            transparent_overlay_offset(0, 40);
            return 0;
        }
        if (event->param == BGMT_PRESS_LEFT)
        {
            transparent_overlay_offset(-40, 0);
            return 0;
        }
        if (event->param == BGMT_PRESS_RIGHT)
        {
            transparent_overlay_offset(40, 0);
            return 0;
        }
        #if defined(BGMT_JOY_CENTER)
        if (event->param == BGMT_JOY_CENTER)
        #else
        if (event->param == BGMT_PRESS_SET)
        #endif
        {
            transparent_overlay_center_or_toggle();
            return 0;
        }
    }
    return 1;
}
#endif

static CONFIG_INT("electronic.level", electronic_level, 0);

struct menu_entry zebra_menus[] = {
    #ifdef FEATURE_GLOBAL_DRAW
    {
        .name = "Global Draw",
        .priv       = &global_draw,
        #ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
        .max = 3,
        #else
        .max = 1,
        #endif
        .select_Q   = toggle_disp_mode_menu,
        .update    = global_draw_display,
        .icon_type = IT_DICE_OFF,
        .choices = (const char *[]) {"OFF", "LiveView", "QuickReview", "ON, all modes"},
        .help = "Enable/disable ML overlay graphics (zebra, cropmarks...)",
        //.essential = FOR_LIVEVIEW,
    },
    #endif
    #ifdef FEATURE_ZEBRA
    {
        .name = "Zebras",
        .priv       = &zebra_draw,
        .update     = zebra_draw_display,
        .max = 1,
        .help = "Zebra stripes: show overexposed or underexposed areas.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Color Space",
                .priv = &zebra_colorspace, 
                #ifdef FEATURE_ZEBRA_FAST
                .max = 2,
                #else
                .max = 1,
                #endif
                .choices = (const char *[]) {"Luma", "RGB", "Luma Fast"},
                .icon_type = IT_DICE,
                .update = zebra_param_not_used_for_raw,
                .help = "Luma: red/blue. RGB: show color of the clipped channel(s).",
            },
            {
                .name = "Underexposure",
                .priv = &zebra_level_lo, 
                .min = 0,
                .max = 20,
                .icon_type = IT_PERCENT_OFF,
                .update = zebra_level_display,
                .help = "Underexposure threshold.",
            },
            {
                .name = "Overexposure", 
                .priv = &zebra_level_hi,
                .min = 70,
                .max = 101,
                .icon_type = IT_PERCENT_OFF,
                .update = zebra_level_display,
                .help = "Overexposure threshold.",
            },
            #ifdef CONFIG_MOVIE
            {
                .name = "When recording", 
                .priv = &zebra_rec,
                .max = 1,
                .choices = (const char *[]) {"Hide", "Show"},
                .help = "You can hide zebras when recording.",
            },
            #endif
            #ifdef FEATURE_RAW_ZEBRAS
            {
                .name = "Use RAW zebras",
                .priv = &raw_zebra_enable,
                .max = 2,
                .update = raw_zebra_update,
                .choices = (const char *[]) {"OFF", "Always", "Photo only"},
                .help = "Use RAW zebras if possible.",
            },
            {
                .name = "Raw zebra underexposure",
                .priv = &zebra_raw_underexposure,
                .max = 5,
                .choices = (const char *[]) {"OFF", "0 EV", "1 EV", "2 EV", "3 EV", "4 EV"},
                .help = "RAW zebra underexposure threshold",
                .help2 = "(in EVs above the noise floor)"
            },
            #endif
            MENU_EOL
        },
    },
    #endif

    #ifdef FEATURE_FOCUS_PEAK_DISP_FILTER
        #ifndef FEATURE_FOCUS_PEAK
        #error This requires FEATURE_FOCUS_PEAK.
        #endif
    #endif

    #ifdef FEATURE_FOCUS_PEAK
    {
        .name = "Focus Peak",
        .priv           = &focus_peaking,
        .update         = focus_peaking_display,
        .max = 1,
        .help = "Show which parts of the image are in focus.",
        .submenu_width = 650,
        .depends_on = DEP_GLOBAL_DRAW,
        .children =  (struct menu_entry[]) {
            {
                .name = "Filter bias", 
                .priv = &focus_peaking_filter_edges,
                .max = 2,
                .choices = (const char *[]) {"Strong edges", "Balanced", "Fine details"},
                .help  = "Fine-tune the focus detection algorithm:",
                .help2 = "Strong edges: looks for edges, works best in low light.\n"
                         "Balanced: tries to cover both strong edges and fine details.\n"
                         "Fine details: looks for microcontrast. Needs lots of light.\n",
                .icon_type = IT_DICE
            },
            /*
            {
                .name = "Method",
                .priv = &focus_peaking_method, 
                .max = 1,
                .choices = (const char *[]) {"1st deriv.", "2nd deriv.", "Nyquist H"},
                .help = "Contrast detection method. 2: more accurate, 1: less noisy.",
            },*/
            #ifdef FEATURE_FOCUS_PEAK_DISP_FILTER
                #ifndef CONFIG_DISPLAY_FILTERS
                #error This requires CONFIG_DISPLAY_FILTERS.
                #endif
            {
                .name = "Display type",
                .priv = &focus_peaking_disp, 
                .max = 4,
                .choices = (const char *[]) {"Blinking dots", "Fine dots", "Alpha blend", "Sharpness", "Raw"},
                .help = "How to display peaking. Alpha looks nicer, but image lags.",
            },
            #endif
            {
                .name = "Threshold", 
                .priv = &focus_peaking_pthr,
                .select = focus_peaking_adjust_thr,
                .max    = 50,
                .icon_type = IT_PERCENT_LOG,
                .unit = UNIT_PERCENT_x10,
                .help = "How many pixels are considered in focus (percentage).",
            },
            {
                .name = "Color", 
                .priv = &focus_peaking_color,
                .max = 7,
                .choices = (const char *[]) {"Red", "Green", "Blue", "Cyan", "Magenta", "Yellow", "Global Focus", "Local Focus"},
                .help = "Focus peaking color (fixed or color coding).",
                .icon_type = IT_DICE,
            },
            {
                .name = "Grayscale image", 
                .priv = &focus_peaking_grayscale,
                .max = 1,
                .help = "Display LiveView image in grayscale.",
            },
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_MAGIC_ZOOM
    {
        .name = "Magic Zoom",
        .priv = &zoom_overlay_enabled,
        .update = zoom_overlay_display,
        .min = 0,
        .max = 1,
        .help = "Zoom box for checking focus. Can be used while recording.",
        .submenu_width = 650,
        .depends_on = DEP_GLOBAL_DRAW | DEP_LIVEVIEW,
        .children =  (struct menu_entry[]) {
            {
                .name = "Trigger mode",
                .priv = &zoom_overlay_trigger_mode, 
                .min = 1,
                .max = 4,
                #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
                .choices = (const char *[]) {"HalfShutter", "Focus Ring", "FocusR+HalfS", "Always On"},
                .help = "Trigger Magic Zoom by focus ring or half-shutter.",
                #else
                .choices = (const char *[]) {"Zoom.REC", "Focus+ZREC", "ZoomIn (+)", "Always On"},
                .help = "Zoom when recording / trigger from focus ring / Zoom button",
                #endif
            },
            {
                .name = "Size", 
                .priv = &zoom_overlay_size,
                #ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN // most new cameras can do fullscreen :)
                .max = 3,
                .help = "Size of zoom box (small / medium / large / full screen).",
                #else // old cameras - simple zoom box
                .max = 2,
                .help = "Size of zoom box (small / medium / large).",
                #endif
                .choices = (const char *[]) {"Small", "Medium", "Large", "FullScreen"},
                .icon_type = IT_SIZE,
            },
            {
                .name = "Position", 
                .priv = &zoom_overlay_pos,
                .max = 4,
                .choices = (const char *[]) {"Focus box", "Top-Left", "Top-Right", "Bottom-Right", "Bottom-Left"},
                .icon_type = IT_DICE,
                .help = "Position of zoom box (fixed or linked to focus box).",
            },
            {
                .name = "Magnification", 
                .priv = &zoom_overlay_x,
                .max = 2,
                .choices = (const char *[]) {"1:1", "2:1", "3:1", "4:1"},
                .icon_type = IT_SIZE,
                .help = "1:1 displays recorded pixels, 2:1 displays them doubled.",
            },
            #ifdef CONFIG_LV_FOCUS_INFO
            {
                .name = "Focus confirm", 
                .priv = &zoom_overlay_split,
                .max = 2,
                .choices = (const char *[]) {"Green Bars", "SplitScreen", "SS ZeroCross"},
                .icon_type = IT_DICE,
                .help = "How to show focus confirmation (green bars / split screen).",
            },
            #endif
            /*{
                .name = "Look-up Table", 
                .priv = &zoom_overlay_lut,
                .max = 1,
                .choices = (const char *[]) {"OFF", "CineStyle"},
                .help = "LUT for increasing contrast in the zoom box.",
            },*/
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_CROPMARKS
    MENU_PLACEHOLDER("Cropmarks"),
    #endif
    #ifdef FEATURE_GHOST_IMAGE
        #ifndef FEATURE_CROPMARKS
        #error This requires FEATURE_CROPMARKS.
        #endif
    {
        .name = "Ghost image",
        .priv = &transparent_overlay, 
        .update = transparent_overlay_display, 
        .max = 1,
        .help = "Overlay any image in LiveView. In PLAY mode, press LV btn.",
        .depends_on = DEP_GLOBAL_DRAW,
        .works_best_in = DEP_LIVEVIEW, // it will actually go into LV if it's not
        .children =  (struct menu_entry[]) {
            {
                .name = "Auto-update",
                .priv = &transparent_overlay_auto_update, 
                .max = 1,
                .help = "Update the overlay whenever you take a picture.",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_SPOTMETER
    {
        .name = "Spotmeter",
        .priv           = &spotmeter_draw,
        .max = 1,
        .update        = spotmeter_menu_display,
        .help = "Exposure aid: display brightness from a small spot.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Spotmeter Unit",
                .priv = &spotmeter_formula, 
                #ifdef FEATURE_RAW_SPOTMETER
                .max = 4,
                #else
                .max = 3,
                #endif
                .choices = (const char *[]) {"Percent", "0..255", "RGB (HTML)", "RAW (EV)", "RGB (Percent)"},
                .icon_type = IT_DICE,
                .help = "Measurement unit for brightness level(s).",
                .help2 =
                    "Percentage of overall brightness level.\n"
                    "8 bit RGB level.\n"
                    "HTML like color codes.\n"
                    "Negative value from clipping, in EV (RAW).\n"
                    "RGB color in Percentage.\n"
            },
            {
                .name = "Spot Position",
                .priv = &spotmeter_position, 
                .max = 1,
                .choices = (const char *[]) {"Center", "Focus box"},
                .icon_type = IT_DICE,
                .help = "Spotmeter position: center or linked to focus box.",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_FALSE_COLOR
    {
        .name = "False color",
        .priv       = &falsecolor_draw,
        .update     = falsecolor_display,
        .max = 1,
        .submenu_width = 700,
        .submenu_height = 160,
        .help = "Exposure aid: each brightness level is color-coded.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Palette      ",
                .priv = &falsecolor_palette,
                .max = 5,
                .icon_type = IT_DICE,
                .choices = CHOICES("Marshall", "SmallHD", "50-55%", "67-72%", "Banding detection", "GreenScreen"),
                .update = falsecolor_display_palette,
                .help = "False color palettes for exposure, banding, green screen...",
            },
            MENU_EOL
        }
    },
    #endif
    #ifdef FEATURE_HISTOGRAM
    {
        .name = "Histogram",
        .priv       = &hist_draw,
        .max = 1,
        .update = hist_print,
        .help = "Exposure aid: shows the distribution of brightness levels.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .submenu_width = 700,
        .children =  (struct menu_entry[]) {
            {
                .name = "Histogram type",
                .priv = &hist_type,
                #ifdef FEATURE_RAW_HISTOGRAM
                .update = raw_histo_update,
                .max = 3,
                #else
                /* raw_histo_update only exists with FEATURE_RAW_HISTOGRAM;
                 * 5DS has no RAW path, so don't reference it. */
                .max = 1,
                #endif
                .choices = (const char *[]) {
                    "YUV-based, Luma",
                    "YUV-based, RGB",
                    "RAW-based (RGB)",
                    "RAW HistoBar (MAX)",
                },
                .icon_type = IT_DICE,
                .help  = "Choose between YUV-based (JPG) or RAW-based histogram.",
                .help2 = "If RAW data is not available, it will fall back to YUV-based.",
            },
            #ifdef FEATURE_RAW_HISTOGRAM
            {
                .name = "RAW EV indicator",
                .priv = &hist_meter,
                .max = 2,
                .choices = CHOICES("OFF", "Dynamic Range", "ETTR hint"),
                .help = "Choose an EV image indicator to display on the histogram.",
                .help2 = 
                    " \n"
                    "Display the dynamic range at current ISO, from noise stdev.\n"
                    "Show how many stops you can push the exposure to the right.\n"
            },
            #endif
            {
                .name = "Scaling",
                .priv = &hist_log, 
                .max = 1,
                .choices = (const char *[]) {"Linear", "Log"},
                .help = "Linear or logarithmic histogram.",
                .icon_type = IT_DICE,
            },
            {
                .name = "Clip warning",
                .priv = &hist_warn, 
                .max = 1,
                .help = "Display warning dots when one color channel is clipped.",
                .help2 = "Numbers represent the percentage of pixels clipped.",
            },
            MENU_EOL
        },
    },
    #endif
    #ifdef FEATURE_WAVEFORM
    {
        .name = "Waveform",
        .priv       = &waveform_draw,
        .update = waveform_print,
        .max = 1,
        .help = "Exposure aid: useful for checking overall brightness.",
        .depends_on = DEP_GLOBAL_DRAW | DEP_EXPSIM,
        .children =  (struct menu_entry[]) {
            {
                .name = "Waveform Size",
                .priv = &waveform_size, 
                .max = 2,
                .choices = (const char *[]) {"Small", "Large", "FullScreen"},
                .icon_type = IT_SIZE,
                .help = "Waveform size: Small / Large / FullScreen.",
            },
            MENU_EOL
        },
        //.essential = FOR_LIVEVIEW | FOR_PLAYBACK,
    },
    #endif
    MENU_PLACEHOLDER("Vectorscope"),
    #ifdef FEATURE_LEVEL_INDICATOR
    {
        .name = "Level Indicator", 
        .priv = &electronic_level, 
        .max  = 1, 
        .help = "Electronic level indicator in 0.5 degree steps.",
        .depends_on = DEP_GLOBAL_DRAW,
    },
    #endif
};

static struct menu_entry livev_dbg_menus[] = {
    #ifdef FEATURE_SHOW_OVERLAY_FPS
    {
        .name = "Show Overlay FPS",
        .priv = &show_lv_fps, 
        .max = 1,
        .help = "Show the frame rate of overlay loop (zebras, peaking...)"
    },
    #endif
};

#ifdef FEATURE_LV_DISPLAY_PRESETS
struct menu_entry livev_cfg_menus[] = {
    {
        .name = "LV Display Presets",
        .priv       = &disp_profiles_0,
        .max        = 3,
        .choices    = (const char *[]) {"OFF (1)", "2", "3", "4"},
        .icon_type  = IT_DICE_OFF,
        .help = "Num. of LV display presets. Switch with " INFO_BTN_NAME " or from LiveV.",
        .depends_on = DEP_LIVEVIEW,
    },
};
#endif

/*
void copy_zebras_from_mirror()
{
    uint32_t* B = (uint32_t*)bmp_vram();
    uint32_t* M = (uint32_t*)get_bvram_mirror();
    ASSERT(B);
    ASSERT(M);
    get_yuv422_vram();
    for (int i = os.y0; i < os.y_max; i++)
    {
        for (int j = os.x0; j < os.x_max; j+=4)
        {
            uint32_t p = B[BM(j,i)/4];
            uint32_t m = M[BM(j,i)/4];
            if (p != 0) continue;
            B[BM(j,i)/4] = m & ~0x80808080;
        }
    }
}

void clear_zebras_from_mirror()
{
    uint8_t* M = (uint8_t*)get_bvram_mirror();
    get_yuv422_vram();
    for (int i = os.y0; i < os.y_max; i++)
    {
        for (int j = os.x0; j < os.x_max; j++)
        {
            uint8_t m = M[BM(j,i)];
            if (m & 0x80) continue;
            M[BM(j,i)] = 0;
        }
    }
}
*/

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static void trigger_zebras_for_qr()
{
    fake_simple_button(MLEV_TRIGGER_ZEBRAS_FOR_PLAYBACK);
}
#endif

PROP_HANDLER(PROP_GUI_STATE)
{
    bmp_draw_request_stop(); // abort drawing any slow cropmarks

    lv_paused = 0;
    
#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
    if (ZEBRAS_IN_QUICKREVIEW && buf[0] == GUISTATE_QR)
        trigger_zebras_for_qr();
#endif

#ifdef FEATURE_GHOST_IMAGE
    if (transparent_overlay && transparent_overlay_auto_update && buf[0] == GUISTATE_QR)
    {
        fake_simple_button(BGMT_LV); // update ghost image
    }
#endif
}

#ifdef FEATURE_MAGIC_ZOOM
static void zoom_overlay_toggle()
{
    zoom_overlay_triggered_by_zoom_btn = !zoom_overlay_triggered_by_zoom_btn;
    if (!zoom_overlay_triggered_by_zoom_btn)
    {
        zoom_overlay_triggered_by_focus_ring_countdown = 0;
    }
}

int handle_zoom_overlay(struct event * event)
{
    if (gui_menu_shown()) return 1;
    if (!lv) return 1;
    if (!get_global_draw()) return 1;
    #ifdef CONFIG_600D
    if (get_disp_pressed()) return 1;
    #endif

#ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
    if (event->param == BGMT_PRESS_HALFSHUTTER && get_zoom_overlay_trigger_by_halfshutter())
        zoom_overlay_toggle();
    if (is_zoom_overlay_triggered_by_zoom_btn() && !get_zoom_overlay_trigger_by_halfshutter())
        zoom_overlay_toggle();
#else

    // zoom in when recording => enable Magic Zoom 
    if (get_zoom_overlay_trigger_mode() && RECORDING_H264_STARTED && MVR_FRAME_NUMBER > 10 && event->param ==
        #if defined(CONFIG_5D3) || defined(CONFIG_6D)
        BGMT_PRESS_ZOOM_IN
        #else
        BGMT_UNPRESS_ZOOM_IN
        #endif
    )
    {
        zoom_overlay_toggle();
        return 0;
    }

    // if magic zoom is enabled, Zoom In should always disable it 
    if (is_zoom_overlay_triggered_by_zoom_btn() && event->param == BGMT_PRESS_ZOOM_IN)
    {
        zoom_overlay_toggle();
        return 0;
    }
    
    if (get_zoom_overlay_trigger_mode() && lv_dispsize == 1 && event->param == BGMT_PRESS_ZOOM_IN)
    {
        #ifdef FEATURE_LCD_SENSOR_SHORTCUTS
        int lcd_sensor_trigger = (get_lcd_sensor_shortcuts() && display_sensor && DISPLAY_SENSOR_POWERED);
        #else
        int lcd_sensor_trigger = 0;
        #endif
        // magic zoom toggled by sensor+zoom in (modes Zr and Zr+F)
        if (get_zoom_overlay_trigger_mode() < 3 && lcd_sensor_trigger)
        {
            zoom_overlay_toggle();
            return 0;
        }
        // (*): magic zoom toggled by zoom in, normal zoom by sensor+zoom in
        else if (get_zoom_overlay_trigger_mode() == MZ_TAKEOVER_ZOOM_IN_BTN && !get_halfshutter_pressed() && !lcd_sensor_trigger)
        {
            zoom_overlay_toggle();
            return 0;
        }
    }
#endif

    return 1;
}

void zoom_overlay_disable()
{
    zoom_overlay_triggered_by_zoom_btn = 0;
    zoom_overlay_triggered_by_focus_ring_countdown = 0;
}

void zoom_overlay_set_countdown(int x)
{
    zoom_overlay_triggered_by_focus_ring_countdown = x;
}

void digic_zoom_overlay_step(int force_off)
{
#ifdef FEATURE_MAGIC_ZOOM_FULL_SCREEN
    #ifndef CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY
    #error This requires CONFIG_CAN_REDIRECT_DISPLAY_BUFFER_EASILY.
    #endif
    static int prev = 0;
    if (digic_zoom_overlay_enabled() && !force_off)
    {
        if (!prev) // first iteration after trigger
        {
            redraw();
        }
        else
        {
            // center of AF frame
            int aff_x0_lv, aff_y0_lv; 
            get_afframe_pos(720, 480, &aff_x0_lv, &aff_y0_lv); // Get the center of the AF frame in normalized coordinates

            // Translate it into LV coord space
            aff_x0_lv = N2LV_X(aff_x0_lv);
            aff_y0_lv = N2LV_Y(aff_y0_lv);

            // Translate it into HD coord space
            int aff_x0_hd = LV2HD_X(aff_x0_lv);
            int aff_y0_hd = LV2HD_Y(aff_y0_lv);
            
            // Find the top-left corner point in HD space
            int corner_x0 = COERCE(aff_x0_hd - vram_lv.width/2, 0, vram_hd.width - vram_lv.width);
            int corner_y0 = COERCE(aff_y0_hd - vram_lv.height/2, 0, vram_hd.height - vram_lv.height);

            // Compute offset for HD buffer
            int offset = corner_x0 * 2 + corner_y0 * vram_hd.pitch;

            // Redirect the display buffer to show the magnified area
            YUV422_LV_BUFFER_DISPLAY_ADDR = prev + offset;
            
            // and make sure the pitch is right
            EngDrvOut(0xc0f140e8, vram_hd.pitch - vram_lv.pitch);
        }
        
        prev = YUV422_HD_BUFFER_DMA_ADDR;
    }
    else
    {
        if (prev) 
        {
            EngDrvOut(0xc0f140e8, 0);
        }
        prev = 0;
    }
#endif
}

/**
 * Draw Magic Zoom overlay
 */
static void draw_zoom_overlay(int dirty)
{   
    if (zoom_overlay_size == 3) return; // fullscreen zoom done via digic
    
    //~ if (vram_width > 720) return;
    if (!lv) return;
    if (!get_global_draw()) return;
    //~ if (gui_menu_shown()) return;
    if (!bmp_is_on()) return;
    if (lv_dispsize != 1) return;
    //~ if (get_halfshutter_pressed() && clearscreen != 2) return;
    if (RECORDING_H264_STARTING) return;
    
    #ifndef CONFIG_LV_FOCUS_INFO
    zoom_overlay_split = 0; // 50D doesn't report focus
    #endif
    
    struct vram_info *  lv = get_yuv422_vram();
    struct vram_info *  hd = get_yuv422_hd_vram();

    if( !lv->vram ) return;
    if( !hd->vram ) return;
    if( !bmp_vram()) return;

    uint16_t*       lvr = (uint16_t*) lv->vram;
    uint16_t*       hdr = (uint16_t*) hd->vram;

    // select buffer where MZ should be written (camera-specific, guesswork)
    #if defined(CONFIG_5D2) || defined(CONFIG_EOSM) || defined(CONFIG_50D)
    // FIXME: this method uses busy waiting, which causes high CPU usage and overheating when using Magic Zoom
    void busy_vsync(int hd, int timeout_ms)
    {
        int timeout_us = timeout_ms * 1000;
        void* old = (void*)shamem_read(hd ? REG_EDMAC_WRITE_HD_ADDR : REG_EDMAC_WRITE_LV_ADDR);
        int t0 = GET_DIGIC_TIMER();
        while(1)
        {
            int t1 = GET_DIGIC_TIMER();
            int dt = MOD(t1 - t0, 1048576);
            void* new = (void*)shamem_read(hd ? REG_EDMAC_WRITE_HD_ADDR : REG_EDMAC_WRITE_LV_ADDR);
            if (old != new) break;
            if (dt > timeout_us)
                return;
            for (int i = 0; i < 100; i++) asm("nop"); // don't stress the digic too much
        }
    }
    lvr = (uint16_t*) shamem_read(REG_EDMAC_WRITE_LV_ADDR);
    busy_vsync(0, 20);
    #endif

    #if defined(CONFIG_DIGIC_V) && ! defined(CONFIG_EOSM)
    lvr = CACHEABLE(YUV422_LV_BUFFER_DISPLAY_ADDR);
    if (
        lvr != CACHEABLE(YUV422_LV_BUFFER_1) && 
        lvr != CACHEABLE(YUV422_LV_BUFFER_2) && 
        lvr != CACHEABLE(YUV422_LV_BUFFER_3) &&
        #ifdef YUV422_LV_BUFFER_4
        lvr != CACHEABLE(YUV422_LV_BUFFER_4) &&
        #endif
       1)
    {
        /* refuse to draw on invalid buffer addresses */
        return;
    }
    #endif
    
    if (!lvr) return;
    
    // center of AF frame
    int aff_x0_lv, aff_y0_lv; 
    get_afframe_pos(720, 480, &aff_x0_lv, &aff_y0_lv); // Get the center of the AF frame in normalized coordinates

    // Translate it into LV coord space
    aff_x0_lv = N2LV_X(aff_x0_lv);
    aff_y0_lv = N2LV_Y(aff_y0_lv);

    // Translate it into HD coord space
    int aff_x0_hd = LV2HD_X(aff_x0_lv);
    int aff_y0_hd = LV2HD_Y(aff_y0_lv);
    
    int W = 0, H = 0;
    
    switch(zoom_overlay_size)
    {
        case 0:
            W = os.x_ex / 5;
            H = os.y_ex / 4;
            break;
        case 1:
            W = os.x_ex / 3;
            H = os.y_ex * 2/5;
            break;
        case 2:
            W = os.x_ex/2;
            H = os.y_ex/2;
            break;
        case 3:
            W = os.x_ex;
            H = os.y_ex;
            break;
    }

    /* (W<<1) should be 64-bit aligned for memset64 */
    W &= ~3;

    // Magnification factor
    int X = zoom_overlay_x + 1;

    // Center of Magic Zoom box in the LV coordinate space
    int zb_x0_lv, zb_y0_lv; 

    switch(zoom_overlay_pos)
    {
        case 0: // AFF
            zb_x0_lv = aff_x0_lv;
            zb_y0_lv = aff_y0_lv;
            break;
        case 1: // NW
            zb_x0_lv = W/2 + 50;
            zb_y0_lv = H/2 + 50;
            break;
        case 2: // NE
            zb_x0_lv = BM2LV_X(os.x_max) - W/2 - 50;
            zb_y0_lv = H/2 + 50;
            break;
        case 3: // SE
            zb_x0_lv = BM2LV_X(os.x_max) - W/2 - 50;
            zb_y0_lv = BM2LV_Y(os.y_max) - H/2 - 50;
            break;
        case 4: // SV
            zb_x0_lv = W/2 + 50;
            zb_y0_lv = BM2LV_Y(os.y_max) - H/2 - 50;
            break;
        default:
            return;
    }
    //~ bmp_printf(FONT_LARGE, 50, 50, "%d,%d %d,%d", W, H, aff_x0_lv);

    if (zoom_overlay_pos)
    {
        int w = W * lv->width / hd->width;
        int h = H * lv->width / hd->width;

        #ifdef CONFIG_1100D
        h /= 2; // LCD half-height fix
        #endif
        w /= X;
        h /= X;
        w &= ~3;    /* (w<<1) should be 64-bit aligned for memset64 */
        const int val_in_coerce_w = aff_x0_lv - (w>>1);
        const int coerce_w = COERCE(val_in_coerce_w, 0, 720-w) & ~1;    /* should be 32-bit (2px) aligned for memset64 */
        const int val_in_coerce_h1 = aff_y0_lv - (h>>1);
        const int val_in_coerce_h2 = aff_y0_lv + (h>>1);

        memset64(lvr + coerce_w + COERCE(val_in_coerce_h1 - 2, 0, lv->height) * lv->width, MZ_BLACK, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h1 - 1, 0, lv->height) * lv->width, MZ_WHITE, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h2 + 1, 0, lv->height) * lv->width, MZ_WHITE, w<<1);
        memset64(lvr + coerce_w + COERCE(val_in_coerce_h2 + 2, 0, lv->height) * lv->width, MZ_BLACK, w<<1);
    }

    //~ draw_circle(x0,y0,45,COLOR_WHITE);
    int y;
    int x0c = COERCE(zb_x0_lv - (W>>1), 0, lv->width-W) & ~1;   /* should be 32-bit (2px) aligned for memset64 */
    int y0c = COERCE(zb_y0_lv - (H>>1), 0, lv->height-H);

    extern int focus_value;
    extern int focus_min_value;
    //~ bmp_printf(FONT_MED, 300, 100, "%d %d ", focus_value, focus_min_value);
    int rawoff = COERCE(80 - focus_value, 0, 100) >> 2;
    if (focus_min_value > 60) rawoff = 1; // out of focus?
    
    // reverse the sign of split when perfect focus is achieved
    static int rev = 0;
    static int poff = 0;
    if (rawoff != 0 && poff == 0) rev = !rev;
    poff = rawoff;
    if (zoom_overlay_split == 1 /* non zerocross */) rev = 0;

    uint16_t* d = lvr + x0c + (y0c + 2) * lv->width;
    uint16_t* s = hdr + (aff_y0_hd - (H/2/X)) * hd->width + (aff_x0_hd - (W/2/X));
    for (y = 2; y < H-2; y++)
    {
        int off = zoom_overlay_split ? (y < H/2 ? rawoff : -rawoff) : 0;
        if (rev) off = -off;
        #ifdef CONFIG_1100D
        if(y%2 == 0) // The 1100D has half-height LCD res so we line-skip one from the sensor
        #endif
        {
            yuvcpy_main((uint32_t*)d, (uint32_t*)(s + off), W, X);
            d += lv->width;
        }
        if (y%X==0) s += hd->width;
    }

    #ifdef CONFIG_1100D
    H /= 2; //LCD res fix (half height)
    #endif

    memset64(lvr + x0c + COERCE(0   + y0c, 0, 720) * lv->width, rawoff ? MZ_BLACK : MZ_GREEN, W<<1);
    memset64(lvr + x0c + COERCE(1   + y0c, 0, 720) * lv->width, rawoff ? MZ_WHITE : MZ_GREEN, W<<1);
    if (!rawoff) {
        memset64(lvr + x0c + COERCE(-2  + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(-1  + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(H   + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
        memset64(lvr + x0c + COERCE(H+1 + y0c, 0, 720) * lv->width, MZ_GREEN, W<<1);
    }
    memset64(lvr + x0c + COERCE(H-2 + y0c, 0, 720) * lv->width, rawoff ? MZ_WHITE : MZ_GREEN, W<<1);
    memset64(lvr + x0c + COERCE(H-1 + y0c, 0, 720) * lv->width, rawoff ? MZ_BLACK : MZ_GREEN, W<<1);
    #ifdef CONFIG_1100D
    H *= 2; // Undo it
    #endif

    if (dirty) bmp_fill(0, LV2BM_X(x0c), LV2BM_Y(y0c), LV2BM_DX(W), LV2BM_DY(H));
    //~ bmp_fill(rawoff ? COLOR_BLACK : COLOR_GREEN1, x0c, y0c, W, 1);
    //~ bmp_fill(rawoff ? COLOR_WHITE : COLOR_GREEN2, x0c+1, y0c, W, 1);
    //~ bmp_fill(rawoff ? COLOR_WHITE : COLOR_GREEN2, x0c, y0c + H - 1, W, 1);
    //~ bmp_fill(rawoff ? COLOR_BLACK : COLOR_GREEN1, x0c, y0c + H, W, 1);
}
#endif // FEATURE_MAGIC_ZOOM

int liveview_display_idle()
{
// Common conditions required across all generations
    if( !DISPLAY_IS_ON
        || !LV_NON_PAUSED
        || !job_state_ready_to_take_pic()
        || menu_active_and_not_hidden()
        || mirror_down
        || gui_state != GUISTATE_IDLE
        || CURRENT_GUI_MODE > 3
        #ifdef CURRENT_GUI_MODE_2
        || CURRENT_GUI_MODE_2 > 3
        #endif
        )
        return 0;

#ifdef CONFIG_DIGIC_678X
/* For Digic 6 and up. Check if LiveViewApp dialog pointer is not null.
 * This is true only in LV.
 * Maybe this can be backported to below Digic 6 - needs research. */
    extern struct dialog* LiveViewApp_dialog;
    return (int)LiveViewApp_dialog;
#else
/* Original checks for Digic 5 and below. Check gui_task_list (one way linked
 * list of dialogs in z-order) to see if top dialog is one we expect in LV.
 *
 * Old method falls apart for new models, as those seem to split functionality
 * between multiple "apps" (already visible for 5d3/6d cases below)
 * and on D6+ models LvApp is not on list at all.
 *
 * As an ridiculous example, EOS R topmost dialog is one for touchbar input(!)
 */
    struct gui_task * current = gui_task_list.current;
    struct dialog * dialog = current->priv;
    extern thunk LiveViewApp_handler;

    #if defined(CONFIG_5D3)
    extern thunk LiveViewLevelApp_handler;
    #elif defined(CONFIG_DIGIC_V)
    extern thunk LiveViewShutterApp_handler;
    #endif

    #if defined(CONFIG_6D)
    extern thunk LiveViewWifiApp_handler;
    #endif

    #if defined(CONFIG_LVAPP_HACK_RELOC)
    extern uintptr_t new_LiveViewApp_handler;
    #endif

    return (
            // dialog handlers that we consider as "LiveView"
            dialog->handler == (dialog_handler_t) &LiveViewApp_handler
            #if defined(CONFIG_LVAPP_HACK_RELOC)
            || dialog->handler == (dialog_handler_t) new_LiveViewApp_handler
            #endif
            #if defined(CONFIG_5D3)
            || dialog->handler == (dialog_handler_t) &LiveViewLevelApp_handler
            #endif
            #if defined(CONFIG_6D)
            || dialog->handler == (dialog_handler_t) &LiveViewWifiApp_handler
            #endif
            #if defined(CONFIG_DIGIC_V) && !defined(CONFIG_5D3)
            || dialog->handler == (dialog_handler_t) &LiveViewShutterApp_handler
            #endif
        );
#endif
}

// when it's safe to draw zebras and other on-screen stuff
int zebra_should_run()
{
    int r = liveview_display_idle() && get_global_draw() &&
        !is_zoom_mode_so_no_zebras() &&
        !(clearscreen == 1 && (get_halfshutter_pressed() || dofpreview)) &&
        !WAVEFORM_FULLSCREEN;
    if (r) ovl_should_run_hit++;
    return r;
}

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static int overlays_playback_running = 0;
static void draw_overlays_playback()
{
    overlays_playback_running = 1;

    if (!PLAY_OR_QR_MODE)
    {
        overlays_playback_running = 0;
        return;
    }

    extern int quick_review_allow_zoom;
    if (quick_review_allow_zoom && image_review_time == 0xff)
    {
        // wait for the camera to switch from QR to PLAY before drawing anything
        while (!PLAY_MODE) msleep(100);
        msleep(500);
    }
    while (!DISPLAY_IS_ON) msleep(100);
    if (!PLAY_OR_QR_MODE)
    {
        overlays_playback_running = 0;
        return;
    }
    if (QR_MODE) msleep(300);

    get_yuv422_vram(); // just to refresh VRAM params

    info_led_on();

    if (PLAY_OR_QR_MODE) EngDrvOut(DIGIC_ZEBRA_REGISTER, 0); // disable Canon highlight warning, looks ugly with both on the screen :)

BMP_LOCK(

    bvram_mirror_clear(); // may be filled with liveview cropmark / masking info, not needed in play mode
    clrscr();

    #ifdef FEATURE_CROPMARKS
    cropmark_redraw();
    #endif

    #ifdef FEATURE_DEFISHING_PREVIEW
    extern int defish_preview;
    if (defish_preview)
    {
        /* to refactor with CBR + separate file */
        extern void defish_draw_play();
        defish_draw_play();
    }
    #endif

    #ifdef FEATURE_SPOTMETER
    if (spotmeter_draw)
        spotmeter_step();
    #endif

    draw_histogram_and_waveform(1);

    #ifdef FEATURE_FALSE_COLOR
    if (falsecolor_draw) 
    {
        draw_false_downsampled();
    }
    else
    #endif
    {
        guess_focus_peaking_threshold();
        draw_zebra_and_focus(1,1);
    }

    bvram_mirror_clear(); // may remain filled with playback zebras 
)

    sync_caches(); // to avoid display artifacts

    info_led_off();
    overlays_playback_running = 0;
}
#endif

int should_draw_bottom_graphs()
{
    if (!lv) return 0;
    if (gui_menu_shown()) return 0;
    int screen_layout = get_screen_layout();
    if (screen_layout == SCREENLAYOUT_4_3 && lv_disp_mode == 0) return 1;
    return 0;
}

void draw_histogram_and_waveform(int allow_play)
{

    if (menu_active_and_not_hidden()) return;
    if (!get_global_draw()) return;

    get_yuv422_vram();

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM) || defined(FEATURE_VECTORSCOPE)
    if (0
        || hist_draw
        || waveform_draw
    #if defined(FEATURE_VECTORSCOPE)
        || vectorscope_should_draw()
    #endif
        )
    {
        hist_build(); /* also updates waveform and vectorscope */
    }
#endif
    
    if (menu_active_and_not_hidden()) return; // hack: not to draw histo over menu
    if (!get_global_draw()) return;
    if (!liveview_display_idle() && !(PLAY_OR_QR_MODE && allow_play) && !gui_menu_shown()) return;
    if (is_zoom_mode_so_no_zebras()) return;

#if defined(FEATURE_HISTOGRAM) || defined(FEATURE_WAVEFORM)
    int screen_layout = get_screen_layout();
#endif

#ifdef FEATURE_HISTOGRAM
    if( hist_draw && !WAVEFORM_FULLSCREEN)
    {
        extern int console_visible;
        #ifdef CONFIG_4_3_SCREEN
        if (PLAY_OR_QR_MODE)
            BMP_LOCK( hist_draw_image( os.x0 + 500,  1); )
        else
        #endif
        if (should_draw_bottom_graphs())
            BMP_LOCK( hist_draw_image( os.x0 + 50,  480 - hist_height - 1); )
        else if (console_visible)
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 5, os.y0 + 70); )
        else if (screen_layout == SCREENLAYOUT_3_2)
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 2,  os.y_max - (lv ? os.off_169 + 10 : 0) - hist_height - 1); )
        else
            BMP_LOCK( hist_draw_image( os.x_max - HIST_WIDTH - 5, os.y0 + 100); )
    }
#endif

    if (menu_active_and_not_hidden()) return;
    if (!get_global_draw()) return;
    if (!liveview_display_idle() && !(PLAY_OR_QR_MODE && allow_play) && !gui_menu_shown()) return;
    if (is_zoom_mode_so_no_zebras()) return;
        
#ifdef FEATURE_WAVEFORM
    if (waveform_draw)
    {
        #ifdef CONFIG_4_3_SCREEN
        if (PLAY_OR_QR_MODE && WAVEFORM_FACTOR == 1)
            BMP_LOCK( waveform_draw_image( os.x0 + 100,  1, 54); )
        else
        #endif
        if (should_draw_bottom_graphs() && WAVEFORM_FACTOR == 1)
            BMP_LOCK( waveform_draw_image( os.x0 + 250,  480 - 54, 54); )
        else if (screen_layout == SCREENLAYOUT_3_2 && !WAVEFORM_FULLSCREEN)
        {
            if (WAVEFORM_FACTOR == 1)
                BMP_LOCK( waveform_draw_image( os.x0 + 4, os.y_max - (lv ? os.off_169 : 0) - (gui_menu_shown() ? 25 : 0) - 54, 54); )
            else
                BMP_LOCK( waveform_draw_image( os.x_max - WAVEFORM_WIDTH*WAVEFORM_FACTOR - 4, os.y0 + 100, WAVEFORM_HEIGHT*WAVEFORM_FACTOR ); );
        }
        else
            BMP_LOCK( waveform_draw_image( os.x_max - WAVEFORM_WIDTH*WAVEFORM_FACTOR - (WAVEFORM_FULLSCREEN ? 0 : 4), os.y_max - WAVEFORM_HEIGHT*WAVEFORM_FACTOR - WAVEFORM_OFFSET, WAVEFORM_HEIGHT*WAVEFORM_FACTOR ); )
    }
#endif

#ifdef FEATURE_VECTORSCOPE
    vectorscope_redraw();
#endif
}


static void
clearscreen_task( void* unused )
{
    idle_wakeup_reset_counters(0);

    TASK_LOOP
    {
#ifdef FEATURE_CLEAR_OVERLAYS
clearscreen_loop:
#endif
        msleep(100);

        //~ bmp_printf(FONT_MED, 100, 100, "%d %d %d", idle_countdown_display_dim, idle_countdown_display_off, idle_countdown_globaldraw);
        
        /* blink LED if screen is turned off */
        idle_led_blink_step(k);

        if (!lv && !lv_paused) continue;
        
        #ifdef FEATURE_CLEAR_OVERLAYS
        if (clearscreen == 3)
        {
            if (liveview_display_idle() && !gui_menu_shown())
            {
                bmp_off();
            }
            else
            {
                bmp_on();
            }
        }
        
        if (clearscreen == 4)
        {
            if (RECORDING)
            {
                bmp_off();
            }
            else
            {
                bmp_on();
            }
        }

        // clear overlays on shutter halfpress
        if (clearscreen == 1 && (get_halfshutter_pressed() || dofpreview) && !gui_menu_shown())
        {
            BMP_LOCK( clrscr_mirror(); )
            int i;
            for (i = 0; i < (int)clearscreen_delay/20; i++)
            {
                if (i % 10 == 0 && liveview_display_idle()) BMP_LOCK( update_lens_display(1,1); )
                msleep(20);
                if (!(get_halfshutter_pressed() || dofpreview))
                    goto clearscreen_loop;
            }
            bmp_off();
            while ((get_halfshutter_pressed() || dofpreview)) msleep(100);
            bmp_on();
            #ifdef CONFIG_ZOOM_BTN_NOT_WORKING_WHILE_RECORDING
            msleep(100);
            if (get_zoom_overlay_trigger_by_halfshutter()) // this long press should not trigger MZ
                zoom_overlay_toggle();
            #endif
        }
        #endif
        
        #ifdef FEATURE_POWERSAVE_LIVEVIEW
        idle_powersave_step();
        #endif
        
        #ifdef FEATURE_CROPMARKS
        // since this task runs at 10Hz, I prefer cropmark redrawing here
        cropmark_step();
        #endif
    }
}

TASK_CREATE( "cls_task", clearscreen_task, 0, 0x1a, 0x2000 );

//~ CONFIG_INT("disable.redraw", disable_redraw, 0);
CONFIG_INT("display.dont.mirror", display_dont_mirror, 1);

// this should be synchronized with
// * graphics code (like zebra); otherwise zebras will remain frozen on screen
// * gui_main_task (to make sure Canon won't call redraw in parallel => crash)
void _redraw_do()
{
    extern int ml_started;
    if (!ml_started) return;
    if (gui_menu_shown()) { menu_redraw(); return; }

BMP_LOCK (

#ifdef CONFIG_VARIANGLE_DISPLAY
    if (display_dont_mirror && display_dont_mirror_dirty)
    {
        if (lcd_position == 1)
        {
            /* Canon stub, usually available only on cameras with variable displays */
            extern void NormalDisplay();
            NormalDisplay();
        }
        display_dont_mirror_dirty = 0;
    }
#endif

#ifdef CONFIG_DIGIC_678X
/**
 * kitor: On D678 apps handlers that are in our interest either doesn't show up
 * on `gui_task_list` at all, or are buried down on the list (would require
 * list search via gui_task->next to find those that do).
 *
 * However I found out that when all apps of our interest are started, dialog
 * struct pointers are saved to other memory locations, and deleted on app close.
 *
 * We don't mess with any font buffers on D6+, as well as so far any flicker
 * kill feature is not implmented, so I skipped those code paths.
 *
 * TODO: Code should probably be expanded by other apps that we want to mess
 *       with (PlayMain, ShootOlcApp, PlayMovieGuideApp?)
 */
    extern struct dialog* LiveViewApp_dialog;
    if(LiveViewApp_dialog)
    {
        dialog_redraw(LiveViewApp_dialog); // try to redraw (this has semaphores for winsys)
    }
    else
    {
        clrscr(); // out of luck, fallback
    }
#else

    //~ if (disable_redraw) 
    //~ {
        //~ clrscr(); // safest possible redraw method :)
    //~ }
    //~ else
    {
        struct gui_task * current = gui_task_list.current;
        struct dialog * dialog = current->priv;

        if (dialog && streq(dialog->type, "DIALOG")) // if dialog seems valid
        {
            // to redraw, we need access to front buffer
            int front_buffer_disabled = canon_gui_front_buffer_disabled();
            if (front_buffer_disabled)
            {
                /* temporarily enable front buffer to allow the redraw */
                canon_gui_enable_front_buffer(0);
            }
            
            dialog_redraw(dialog); // try to redraw (this has semaphores for winsys)
            
            if (front_buffer_disabled)
            {
                /* disable it back */
                
                #ifdef CONFIG_KILL_FLICKER
                idle_kill_flicker();
                #else
                canon_gui_disable_front_buffer();
                #endif
            }
        }
        else
        {
            clrscr(); // out of luck, fallback
        }
    }
#endif //CONFIG_DIGIC_678X
)

    // ask other stuff to redraw
    afframe_set_dirty();

    #ifdef FEATURE_CROPMARKS
    crop_set_dirty(cropmark_cache_is_valid() ? 2 : 10);
    #endif
    
    menu_set_dirty();
    lens_display_set_dirty();
    zoom_overlay_dirty = 1;
}

void redraw()
{
    fake_simple_button(MLEV_REDRAW);
}

#ifdef FEATURE_GHOST_IMAGE
static int transparent_overlay_flag = 0;
void schedule_transparent_overlay()
{
    transparent_overlay_flag = 1;
}
#endif

static int lens_display_dirty = 0;
void lens_display_set_dirty() 
{ 
    lens_display_dirty = 4; 
    if (menu_active_but_hidden()) // in this case, menu will display bottom bar, force a redraw
        menu_set_dirty(); 
}

int is_focus_peaking_enabled()
{
#ifdef FEATURE_FOCUS_PEAK
    return
        focus_peaking &&
        (lv || (QR_MODE && ZEBRAS_IN_QUICKREVIEW))
        && get_global_draw()
        && !should_draw_zoom_overlay()
    ;
#else
    return 0;
#endif
}

static void digic_zebra_cleanup()
{
#ifdef FEATURE_ZEBRA_FAST
    if (zebra_digic_dirty)
    {
        if (!DISPLAY_IS_ON) return;
        EngDrvOut(DIGIC_ZEBRA_REGISTER, 0); 
        clrscr_mirror();
        alter_bitmap_palette_entry(FAST_ZEBRA_GRID_COLOR, FAST_ZEBRA_GRID_COLOR, 256, 256);
        zebra_digic_dirty = 0;
    }
#endif
}

#ifdef FEATURE_SHOW_OVERLAY_FPS
void update_lv_fps() // to be called every 10 seconds
{
    if (show_lv_fps) bmp_printf(FONT_MED, 50, 50, "%d.%d fps ", fps_ticks/10, fps_ticks%10);
    fps_ticks = 0;
}
#endif

/* Step 93: "is LiveView up", asked in a way that does not depend on a
 * property notification.
 *
 * Every draw site in the hiprio loop is wrapped in `if (lv)`.  `lv` is a plain
 * global in propvalues.c and the only thing that ever writes it is
 * PROP_HANDLER(PROP_LV_ACTION) { lv = !buf[0]; } - a handler that has to be
 * delivered by Canon's property task.  On this body that delivery is not
 * confirmed, and OVL.TXT read lv = 0 while zebra_should_run() was returning
 * true, which is a contradiction: zebra_should_run() requires
 * liveview_display_idle(), i.e. Canon's own LiveViewApp dialog is up.  So the
 * gate is asking a cached copy of a fact we can read directly.
 *
 * liveview_display_idle() is that direct read.  Where the loop already passed
 * zebra_should_run() it is true by construction, so widening the gate to
 * "either source says LV is up" cannot open it anywhere it was closed for a
 * real reason - it only stops the overlay column depending on a handler that
 * may never fire.  The two counters say which source answered, so the next
 * hardware run still reports the truth about `lv`. */
static int FAST ovl_lv_live(void)
{
    if (lv) { ovl_lv_gate++; return 1; }
    ovl_lv_fallback++;
    return liveview_display_idle();
}

/* =====================================================================
 * STEP 98 - two things the panel can draw, and one of them answers the only
 * question step 97 could not.
 *
 * 叠加自检 (overlay self-test) paints a fixed 200x120 block, white border, red
 * fill, yellow diagonal, straight into the indexed surface through the same
 * bmp_* primitives the menu already uses.  It reads no sensor, evaluates no
 * threshold, and depends on no Canon state beyond "LiveView is up".  If the
 * block appears, the overlay pipeline is sound and every missing feature is a
 * gate inside its own draw function.  If it does not, nothing else in this
 * file can show either, and the next step is geometry - not another switch.
 *
 * Both buffers have to be written.  draw_zebras() paints `BP = MP = color`
 * and little_cleanup() restores every pixel where BP differs from MP, so a
 * self-test that wrote only the visible buffer would be erased by the next
 * zebra pass - which is exactly the "it drew and then it vanished" symptom
 * this port kept reporting.
 *
 * 录制指示 (REC indicator) is the one overlay a photographer wants in every
 * frame of a take: a red dot and the elapsed time, top left.  It reads
 * __recording, which ML already maintains from Canon's property handler, so it
 * costs one branch and no property write.
 *
 * Step 99: the block is OFF at boot now.  It existed because nothing on this
 * port had ever put a pixel into this buffer, so the answer had to be visible
 * without the user doing anything; that answer came back "yes" on the body,
 * and from here on the block is noise over the live view.  It is a switch in
 * the 工具 page for the next time the question comes up.
 * ===================================================================== */

static int ovl_selftest = 0;    /* a switch in 工具, see bringup_draw_selftest() */
static int ovl_rec_indicator = 1;
static volatile uint32_t ovl_selftest_frames;
static int ovl_selftest_armed_at;   /* seconds clock when it was switched on */

/* How long an armed self-test stays up.  Long enough to get into LiveView and
 * look; short enough that it is gone before anyone starts composing a shot.
 * The panel can arm it again at any time. */
#define OVL_SELFTEST_SECONDS 30

void bringup_selftest_set(int v);

#define OVL_ST_X 60
#define OVL_ST_Y 60
#define OVL_ST_W 200
#define OVL_ST_H 120

/* Copy a rectangle from the visible indexed surface into the mirror, so
 * little_cleanup() treats it as ours and does not restore Canon's pixels on
 * the next zebra pass.  Used for anything drawn through bmp_fill/bmp_printf,
 * which only know about the visible buffer. */
static void ovl_sync_mirror(int x, int y, int w, int h)
{
    uint8_t * const b = bmp_vram_overlay();
    if (!b || !bvram_mirror) return;

    if (x < BMP_W_MINUS) x = BMP_W_MINUS;
    if (y < BMP_H_MINUS) y = BMP_H_MINUS;
    if (x + w > BMP_W_PLUS) w = BMP_W_PLUS - x;
    if (y + h > BMP_H_PLUS) h = BMP_H_PLUS - y;
    if (w <= 0 || h <= 0) return;

    for (int r = y; r < y + h; r++)
    {
        uint8_t *bp = b + BM(x, r);
        uint8_t *mp = bvram_mirror + BM(x, r);
        for (int c = 0; c < w; c++) mp[c] = bp[c];
    }
}

/* Paint a rectangle into both buffers at once.  bmp_fill() cannot be used for
 * this: it clamps a pixel short of the right and bottom edges, and on a test
 * pattern a missing edge reads as a rendering fault rather than as a bug in
 * the test. */
static void ovl_paint_both(int x, int y, int w, int h, uint8_t color)
{
    uint8_t * const b = bmp_vram_overlay();
    if (!b || !bvram_mirror) return;

    if (x < BMP_W_MINUS) x = BMP_W_MINUS;
    if (y < BMP_H_MINUS) y = BMP_H_MINUS;
    if (x + w > BMP_W_PLUS) w = BMP_W_PLUS - x;
    if (y + h > BMP_H_PLUS) h = BMP_H_PLUS - y;
    if (w <= 0 || h <= 0) return;

    for (int r = y; r < y + h; r++)
    {
        uint8_t *bp = b + BM(x, r);
        uint8_t *mp = bvram_mirror + BM(x, r);
        for (int c = 0; c < w; c++) { bp[c] = color; mp[c] = color; }
    }
    ml_refresh_display_needed = 1;
}

/* Step 112: a calibration grid, because the zebra is landing in the wrong place.
 *
 * The 21:53 report - "斑马纹位置比实际位置高出五分之一到十分之一" - is a
 * vertical mapping error, and every attempt to reason it out from the measured
 * numbers has produced two equally plausible answers (2.0x scale with a 60-row
 * letterbox, or 2.25x with none).  So measure it instead of arguing.
 *
 * This draws, at exact BMP coordinates:
 *
 *   - a 2 px white border on the rectangle ML believes is the image area
 *     (os.x0..os.x_max, os.y0..os.y_max)
 *   - white lines at 1/4 and 3/4 height
 *   - a red line across the middle and a red column down the middle
 *
 * Where the border lands on the LCD answers the question directly: on the edges
 * means BMP maps 1:1 and the error is in the luma read; inset by a few percent
 * means the BMP rectangle covers only part of the panel and the transform needs
 * that offset.  The quarter lines say whether the error is a shift or a scale.
 *
 * Drawn outside every gate, like the self-test, so nothing can suppress it. */
/* Step 113: ON at boot.  The tester should not have to navigate to produce the
 * one measurement this port still needs - boot, photograph the screen, done.
 * INFO on the 诊断 page turns it off again. */
/* Step 125: off by default.  It was on at boot since step 113 so a single
 * power-on produced a photograph of the grid without a key press - the
 * alignment work is done, and the 22:08 photograph shows the red cross and the
 * white quarter lines sitting on top of a working overlay, which is a
 * diagnostic tool being mistaken for a defect.  INFO on the 诊断 page still
 * turns it on. */
static int ovl_calib = 0;

/* Step 125: the top-left debug HUD, off by default - see the call site. */
static CONFIG_INT( "hud.draw", hud_draw, 0 );

void bringup_calib_set(int v)
{
    int next = v ? 1 : 0;
    if (next == ovl_calib) return;
    ovl_calib = next;
    if (!next)
    {
        uint8_t * const b = bmp_vram_overlay();
        if (b && bvram_mirror)
        {
            for (int y = os.y0; y < os.y_max; y++)
            {
                uint8_t *bp = b + BM(os.x0, y);
                uint8_t *mp = bvram_mirror + BM(os.x0, y);
                for (int x = 0; x < os.x_ex; x++) { bp[x] = COLOR_EMPTY; mp[x] = COLOR_EMPTY; }
            }
        }
    }
    ml_refresh_display_needed = 1;
}

int bringup_calib_get(void) { return ovl_calib; }

/* Step 127: the audit page needs to know which features are actually in force,
 * and the CONFIG_INT variables are static to this file.  Three one-line
 * accessors, no behaviour. */
int bringup_zebra_on(void)     { return zebra_draw; }
int bringup_peaking_on(void)   { return focus_peaking; }
int bringup_spot_on(void)      { return spotmeter_draw; }

/* Step 127: a saved setting must not be able to switch the features off.
 *
 * Step 123's card arrived with `focus.peaking = 0` and `zebra.draw = 0` in
 * ML/SETTINGS/MAGIC.CFG, so two builds' worth of work never executed at all
 * and the tester had no way to see that from the camera.  The config system is
 * "the saved value always wins", which is right for a preference and wrong for
 * the one thing the tester is trying to test.
 *
 * So the four switches this port exists to demonstrate are forced on at boot,
 * once, and the override is logged.  The menu still works within the session;
 * only the *saved* off state is ignored.  If this is ever unwanted it is one
 * line to delete, and AUDIT.TXT says `feat ... 0` when it happens again. */
void bringup_force_config(void)
{
    int changed = 0;

    if (!zebra_draw)     { zebra_draw = 1;     changed |= 1; }
    if (!focus_peaking)  { focus_peaking = 1;  changed |= 2; }
    if (!spotmeter_draw) { spotmeter_draw = 1; changed |= 4; }

    /* The threshold has to be reachable on this body: LV luma tops out near
     * 200, so 70% (178) is the working setting and anything above 90% can
     * never fire. */
    if (zebra_level_hi <= 0 || zebra_level_hi > 90) { zebra_level_hi = 70; changed |= 8; }

    /* Luma, not the RGB branch: the RGB path is the one that has never been
     * photographed working here, and step 100's card had it saved as 1 while
     * the 自省 page reported luma. */
    if (zebra_colorspace != 0) { zebra_colorspace = 0; changed |= 16; }

    boot_log_hex("CFG forced", (uint32_t) changed);
}

void bringup_draw_calib(void)
{
    if (!ovl_calib) return;
    if (!bmp_vram_overlay() || !bvram_mirror) return;

    /* Step 114: every frame, not one in eight.
     *
     * "网格一闪一闪的" is this gate: at 1-in-8 the grid was written about 12
     * times a second while Canon repaints its own OSD into the same surface
     * between writes, so the grid and Canon's paint alternated.  Drawing it on
     * every pass and letting the refresh flag below stand costs nothing - the
     * paint is 4 rectangles - and it removes the alternation. */
    int x0 = os.x0, y0 = os.y0;
    int w  = os.x_ex, h = os.y_ex;
    if (w <= 8 || h <= 8) return;

    ovl_paint_both(x0,         y0,         w, 2, COLOR_WHITE);
    ovl_paint_both(x0,         y0 + h - 2, w, 2, COLOR_WHITE);
    ovl_paint_both(x0,         y0,         2, h, COLOR_WHITE);
    ovl_paint_both(x0 + w - 2, y0,         2, h, COLOR_WHITE);

    ovl_paint_both(x0, y0 + h / 4,     w, 1, COLOR_WHITE);
    ovl_paint_both(x0, y0 + h / 2,     w, 2, COLOR_RED);
    ovl_paint_both(x0, y0 + h * 3 / 4, w, 1, COLOR_WHITE);
    ovl_paint_both(x0 + w / 2, y0, 2, h, COLOR_RED);

    /* And ask for it to be presented, every pass. */
    ml_refresh_display_needed = 1;
}

void bringup_draw_selftest(void)
{    static uint32_t tick;

    if (!ovl_selftest) return;
    if (!bmp_vram_overlay() || !bvram_mirror) return;

    /* Armed at boot by the initialiser above; arm on first draw instead so the
     * 30 s starts when the overlay path starts running, not when the firmware
     * loaded.  get_seconds_clock() can legitimately be 0 in the first second,
     * so store 1 in that case - the comparison is a difference, not an
     * absolute. */
    if (!ovl_selftest_armed_at)
    {
        int now = get_seconds_clock();
        ovl_selftest_armed_at = now ? now : 1;
    }

    /* The boot-time run expires on its own.  That is the point of defaulting it
     * on: the tester powers the body up, enters LiveView, and either sees the
     * block or does not - no menu navigation, no card pull.  Thirty seconds
     * later it is out of the way, and the panel can arm it again. */
    if (ovl_selftest_armed_at && get_seconds_clock() - ovl_selftest_armed_at > OVL_SELFTEST_SECONDS)
    {
        bringup_selftest_set(0);
        return;
    }

    /* Repaint at about 12 Hz rather than on every hiprio pass.  The block is
     * written into the mirror as well, so little_cleanup() leaves it alone -
     * there is nothing to defend against at 100 Hz, and 24000 bytes per frame
     * is CPU the histogram task can use instead. */
    if (tick++ & 7) return;

    ovl_paint_both(OVL_ST_X, OVL_ST_Y, OVL_ST_W, OVL_ST_H, COLOR_RED);

    /* 2 px white border, so the block has an edge that is unmistakable even
     * against a bright subject. */
    ovl_paint_both(OVL_ST_X, OVL_ST_Y, OVL_ST_W, 2, COLOR_WHITE);
    ovl_paint_both(OVL_ST_X, OVL_ST_Y + OVL_ST_H - 2, OVL_ST_W, 2, COLOR_WHITE);
    ovl_paint_both(OVL_ST_X, OVL_ST_Y, 2, OVL_ST_H, COLOR_WHITE);
    ovl_paint_both(OVL_ST_X + OVL_ST_W - 2, OVL_ST_Y, 2, OVL_ST_H, COLOR_WHITE);

    /* Diagonal, two pixels wide per row - thin enough to show upscaling. */
    for (int i = 0; i < OVL_ST_H; i++)
        ovl_paint_both(OVL_ST_X + i, OVL_ST_Y + i, 2, 1, COLOR_YELLOW);

    ovl_selftest_frames++;
    ml_refresh_display_needed = 1;
}

void bringup_selftest_set(int v)
{
    int next = v ? 1 : 0;
    if (next == ovl_selftest) return;
    ovl_selftest = next;

    if (next)
    {
        ovl_selftest_armed_at = get_seconds_clock();
    }
    else
    {
        /* Turning it off has to take the pixels back, or the block stays on
         * the LCD until Canon repaints the whole frame. */
        ovl_selftest_armed_at = 0;
        ovl_paint_both(OVL_ST_X, OVL_ST_Y, OVL_ST_W, OVL_ST_H, COLOR_EMPTY);
    }

    ml_refresh_display_needed = 1;
}

int bringup_selftest_get(void) { return ovl_selftest; }
uint32_t bringup_selftest_frames(void) { return ovl_selftest_frames; }

void bringup_rec_set(int v) { ovl_rec_indicator = v ? 1 : 0; }
int  bringup_rec_get(void)  { return ovl_rec_indicator; }

static int rec_was_on;
static int rec_started_at;
static int rec_drawn_sec = -1;

void bringup_draw_rec(void)
{
    static uint32_t tick;
    int on = !NOT_RECORDING;

    if (on && !rec_was_on) { rec_started_at = get_seconds_clock(); rec_drawn_sec = -1; }
    rec_was_on = on;

    if (!ovl_rec_indicator || !on) return;
    if (!bmp_vram_overlay() || !bvram_mirror) return;

    int secs = get_seconds_clock() - rec_started_at;
    if (secs < 0) secs = 0;

    /* Once a second for the number, plus a slow repaint in case Canon painted
     * over the badge - the same reasoning as the self-test above. */
    if (secs == rec_drawn_sec && (tick++ & 63)) return;
    rec_drawn_sec = secs;

    /* A dark plate first: a white sky is the normal background for a movie
     * take and white text on white is not an indicator. */
    bmp_fill(COLOR_BLACK, 40, 34, 132, 28);
    bmp_fill(COLOR_RED,   46, 40, 14, 14);
    bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK), 68, 40, "%02d:%02d",
               secs / 60, secs % 60);

    ovl_sync_mirror(40, 34, 132, 28);
    ml_refresh_display_needed = 1;
}

/* 清屏: drop everything ML has painted on the OSD layer and let it be drawn
 * again from scratch.  redraw() is fake_simple_button(MLEV_REDRAW) - ML's own
 * "wipe and repaint" path, already used by the hiprio task when LiveView
 * genuinely ends - so this is the same operation the firmware performs on its
 * own, just on demand.  It is the recovery gesture for a stuck overlay: if a
 * zebra stripe or a peaking pixel is left behind with nothing to erase it,
 * this is the one button that is guaranteed to clear it. */
void bringup_clear_overlays(void)
{
    /* The self-test writes into the mirror, so clearing the screen is not
     * enough - the next repaint would put the block straight back. */
    if (ovl_selftest) bringup_selftest_set(0);

    rec_drawn_sec = -1;

    redraw();
    ml_refresh_display_needed = 1;
}

// Items which need a high FPS
// Magic Zoom, Focus Peaking, zebra*, spotmeter*, false color*
// * = not really high FPS, but still fluent
static void
livev_hipriority_task( void* unused )
{
    msleep(1000);
    
    #ifdef FEATURE_CROPMARKS
    find_cropmarks();
    #endif
    
    #ifdef FEATURE_LV_DISPLAY_PRESETS
    update_disp_mode_bits_from_params();
    #endif
    
    TASK_LOOP
    {
        ovl_hiprio_beat++;
        ovl_loop_iter++;

        /* Step 135: how long a turn actually took, next to how much of it was
         * drawing.  See the PF loop line for why this is the number that
         * matters. */
        {
            extern uint32_t perf_loop_ms, perf_loop_n;
            static uint32_t last_loop;
            uint32_t now = (uint32_t) get_ms_clock();
            if (last_loop) { perf_loop_ms += now - last_loop; perf_loop_n++; }
            last_loop = now;
        }
        //~ vsync(&YUV422_LV_BUFFER_DISPLAY_ADDR);
        fps_ticks++;

        while (is_mvr_buffer_almost_full())
        {
            msleep(100);
        }

        int zd = zebra_draw && (lv_luma_is_accurate() || PLAY_OR_QR_MODE) && (zebra_rec || NOT_RECORDING); // when to draw zebras (should match the one from draw_zebra_and_focus)
        if (!zd) digic_zebra_cleanup();
        
#ifdef CONFIG_RAW_LIVEVIEW
        static int raw_flag = 0;
#endif
        
        if (!zebra_should_run())
        {
            while (clearscreen == 1 && (get_halfshutter_pressed() || dofpreview)) msleep(100);
            while (RECORDING_H264_STARTING) msleep(100);
            if (!zebra_should_run())
            {
                digic_zebra_cleanup();

                /* Step 95: "LV 一会儿是 ML 的一会儿是佳能的" is this line.
                 *
                 * redraw() is fake_simple_button(MLEV_REDRAW): a full wipe of
                 * our OSD layer back to Canon's own drawing.  The branch is
                 * entered whenever zebra_should_run() is false, but that is a
                 * *drawing* predicate, not a "LiveView has ended" predicate -
                 * it ANDs together Canon internals this port has never
                 * verified (gui_state, CURRENT_GUI_MODE, mirror_down,
                 * job_state_ready_to_take_pic, and LiveViewApp_dialog).  When
                 * one of those flaps for a frame, the old code wiped the
                 * screen, blocked in the loop below until the gate reopened,
                 * then slept another 500 ms.  Overlays therefore came and
                 * went at about 1 Hz - one moment ML, one moment Canon.
                 *
                 * The wipe is only correct when LiveView is genuinely over.
                 * That question does not need any of Canon's GUI state: the
                 * display is on and `lv` is set, or it is not.  So ask that,
                 * and skip the wipe whenever LV is still up - the overlays
                 * simply stay on screen until the next successful draw. */
                if (DISPLAY_IS_ON && lv)
                {
                    ovl_gate_false++;
                    if (!gui_menu_shown()) { ovl_redraw_skip++; }
                    /* No destructive redraw while LiveView is still live. */
                }
                else
                {
                    if (!gui_menu_shown()) redraw();
                }

                #ifdef CONFIG_ELECTRONIC_LEVEL
                if (lv) disable_electronic_level();
                #endif
                #ifdef CONFIG_RAW_LIVEVIEW
                if (raw_flag) { raw_lv_release(); raw_flag = 0; }
                #endif

                /* Step 95: don't block for the whole excursion.  If LV is
                 * still up this is a one-frame gate flap, so retry at the
                 * loop's own rate instead of parking for 100 ms + 500 ms -
                 * that parking is what made the flicker slow enough to see as
                 * two distinct UIs rather than as a single dropped frame. */
                if (!(DISPLAY_IS_ON && lv))
                {
                    while (!zebra_should_run())
                    {
                        msleep(100);
                    }
                    vram_params_set_dirty();
                    zoom_overlay_triggered_by_focus_ring_countdown = 0;
                    crop_set_dirty(10);
                    msleep(500);
                }
                else
                {
                    /* The non-blocking half of the same fix.  Skipping the
                     * parking above removes every sleep from this path, so
                     * without this line a flapping gate would turn the
                     * highest-priority ML task into a 100 % CPU spin - and it
                     * would starve the low-priority task that draws the
                     * histogram, i.e. trade a flicker for a freeze.  20 ms is
                     * two LV frames: fast enough that a one-frame flap is
                     * invisible, slow enough to leave the CPU to the rest of
                     * the overlay column. */
                    msleep(20);
                }
            }
            if (!zebra_should_run())
            {
                /* false alarm */
                continue;
            }
        }
        #if 0
        draw_cropmark_area(); // just for debugging
        struct vram_info * lv = get_yuv422_vram();
        struct vram_info * hd = get_yuv422_hd_vram();
        bmp_printf(FONT_MED, 100, 100, "ext:%d%d%d \nlv:%x %dx%d \nhd:%x %dx%d ", EXT_MONITOR_RCA, ext_monitor_hdmi, hdmi_code, lv->vram, lv->width, lv->height, hd->vram, hd->width, hd->height);
        #endif

        #ifdef CONFIG_RAW_LIVEVIEW
        int raw_needed = 0;

        /* if picture quality is raw, switch the LiveView to raw mode (photo, zoom 1x) */
        int raw = pic_quality & 0x60000;
        if (raw && lv_dispsize == 1 && !is_movie_mode())
        {
            /* only raw zebras, raw histogram and raw spotmeter are working in LV raw mode */
            // 70D has problems with RAW zebras
            // TODO: Adjust with appropriate internals-config: CONFIG_NO_RAW_ZEBRAS
            // (is this name good?  We already have FEATURE_RAW_ZEBRAS...  what's the distinction?)
            #if !defined(CONFIG_70D) && defined(FEATURE_RAW_ZEBRAS)
            if (zebra_draw && raw_zebra_enable == 1) raw_needed = 1;        /* raw zebras: always */
            #endif
            #if defined(FEATURE_HISTOGRAM)
            if (hist_draw && RAW_HISTOGRAM_ENABLED) raw_needed = 1;          /* raw hisogram (any kind) */
            #endif
            if (spotmeter_draw && spotmeter_formula == 3) raw_needed = 1;   /* spotmeter, units: raw */
        }

        if (!raw_flag && raw_needed)
        {
            /* do we need any raw overlays? enable LV raw mode if we don't already have it */
            raw_lv_request();
            raw_flag = 1;
        }
        if (raw_flag && !raw_needed)
        {
            /* if we no longer need raw overlays, keep LiveView in normal mode (it does less stuff) */
            raw_lv_release();
            raw_flag = 0;
        }
        #endif

        int mz = should_draw_zoom_overlay();

        _lv_vsync(mz);
        guess_fastrefresh_direction();

        #ifdef FEATURE_MAGIC_ZOOM
        if (mz)
        {
            ovl_mz_gate++;
            //~ msleep(k % 50 == 0 ? MIN_MSLEEP : 10);
            if (zoom_overlay_dirty) BMP_LOCK( clrscr_mirror(); )
            draw_zoom_overlay(zoom_overlay_dirty);
            //~ BMP_LOCK( if (lv)  )
            zoom_overlay_dirty = 0;
            //~ crop_set_dirty(10); // don't draw cropmarks while magic zoom is active
            // but redraw them after MZ is turned off
            //~ continue;
        }
        else
        #endif
        {
            if (!zoom_overlay_dirty) { redraw(); msleep(700); } // redraw cropmarks after MZ is turned off
            zoom_overlay_dirty = 1;

            msleep(10);

            #ifdef CONFIG_DISPLAY_FILTERS
            /* to refactor with CBR */
            extern void display_filter_step(int frame_number);
            display_filter_step(k);
            #endif
            
            #ifdef FEATURE_FALSE_COLOR
            if (falsecolor_draw)
            {
                /* Step 121: same gate as the zebra.  False colour paints every
                 * pixel it walks, so on a buffer that is not a picture it is a
                 * full-screen mess rather than a few stray marks - the 20:46
                 * report of "伪彩直接花屏" is that. */
                extern int lvp_frame_ok(void);
                if (k % 4 == 0 && lvp_frame_ok())
                    BMP_LOCK( if (ovl_lv_live()) draw_false_downsampled(); )
            }
            else
            #endif
            {
                /* Step 93: ovl_lv_live() instead of a bare `lv`.  See the
                 * comment on that function: the loop has already passed
                 * zebra_should_run(), so LiveView is up by construction and
                 * the bare flag was the one thing between this line and a
                 * draw call that OVL.TXT showed never happened. */
                ovl_reached_draw++;
                {
                    /* Step 126: total time in the draw call.  Zebra is timed
                     * inside it, so (draw - zebra) is the peaking scan plus the
                     * paint - and if neither of those nor the YUV conversion
                     * accounts for the loop period, the cost is somewhere
                     * nobody has looked yet. */
                    extern uint32_t perf_draw_ms, perf_draw_n;
                    uint32_t _d = (uint32_t) get_ms_clock();
                BMP_LOCK(
                    if (ovl_lv_live())
                        draw_zebra_and_focus(
                            k % ((focus_peaking ? 3 : 2) * (RECORDING ? 5 : 1)) == 0, /* should redraw zebras? */
                            k % 2 == 1  /* should redraw focus peaking? */
                        ); 
                )
                    perf_draw_ms += (uint32_t) get_ms_clock() - _d;
                    perf_draw_n++;
                }
            }
        }

        /* Step 98: the self-test and the REC badge are drawn here, outside the
         * false-colour / zebra either-or and outside every threshold gate, so
         * that neither of them can be switched off by a condition belonging to
         * something else.  That is the whole point of the self-test. */
        if (ovl_selftest)
            BMP_LOCK( if (ovl_lv_live()) bringup_draw_selftest(); )

        /* Step 112: the calibration grid, same place and same reason - outside
         * every gate so nothing can hide it. */
        if (ovl_calib)
            BMP_LOCK( if (ovl_lv_live()) bringup_draw_calib(); )

        if (ovl_rec_indicator)
            BMP_LOCK( if (ovl_lv_live()) bringup_draw_rec(); )

        #ifdef FEATURE_SPOTMETER
        // update spotmeter every second, not more often than that
        static int spotmeter_aux = 0;
        if (spotmeter_draw && should_run_polling_action(1000, &spotmeter_aux))
            BMP_LOCK( if (lv) spotmeter_step(); )
        #endif

        #ifdef CONFIG_ELECTRONIC_LEVEL
        if (electronic_level && k % 2)
            BMP_LOCK( if (lv) show_electronic_level(); )
        #endif

        #ifdef FEATURE_REC_NOTIFY
        /* to refactor with CBR */
        extern void rec_notify_continuous(int called_from_menu);
        if (k % 8 == 7) rec_notify_continuous(0);
        #endif
        
        #ifdef FEATURE_MAGIC_ZOOM
        if (zoom_overlay_triggered_by_focus_ring_countdown)
        {
            zoom_overlay_triggered_by_focus_ring_countdown--;
        }
        #endif
                
        int m = 100;
        if (lens_display_dirty) m = 10;
        if (should_draw_zoom_overlay()) m = 100;
        
        int kmm = k % m;
        if (!gui_menu_shown()) // don't update everything in one step, to reduce magic zoom flicker
        {
            #if defined(CONFIG_550D) || defined(CONFIG_5D2) || defined(CONFIG_50D) || defined(CONFIG_7D)
            if (kmm == 0)
                BMP_LOCK( if (lv) black_bars(); )
            #endif

            if (kmm == 2)
            {
                BMP_LOCK( if (lv) update_lens_display(1,0); );
                if (lens_display_dirty) lens_display_dirty--;
            }

            if (kmm == 8)
            {
                BMP_LOCK( if (lv) update_lens_display(0,1); );
                if (lens_display_dirty) lens_display_dirty--;
            }
        }
    }
}

static void loprio_sleep()
{
    msleep(200);
    while (is_mvr_buffer_almost_full()) msleep(100);
}

#if defined(LV_OVERLAYS_MODE) && defined(CONFIG_COMPOSITOR_DEDICATED_LAYER)
uint32_t last_lv_overlays_mode = 0;
#endif
// Items which do not need a high FPS, but are CPU intensive
// histogram, waveform...
#ifdef CONFIG_BRINGUP_LV_HUD
/* Step 94: the numbers that decide the overlay question, printed where the
 * evidence is collected.
 *
 * Three hardware rounds have been spent inferring why zebras do not appear, and
 * each round's evidence arrived as a photograph of the screen.  This puts the
 * five values that settle it onto that photograph:
 *
 *   lv  ML's "LiveView is active" flag, written only by PROP_LV_ACTION
 *   gd  get_global_draw(), the master switch every overlay reads
 *   dc  ovl_draw_call      - entries into draw_zebra_and_focus()
 *   rd  ovl_reached_draw   - times the loop reached that call site
 *   li  ovl_loop_iter      - times the hiprio loop turned at all
 *   zd  ovl_zd_ok          - times draw_zebras() decided it had something to do
 *
 * and, on the second line, the geometry every overlay is laid out from plus the
 * BMP->LV transform.  If `os` or `bm2lv` are degenerate then zebra, peaking and
 * false colour all draw zero pixels while the histogram and spotmeter still
 * produce something plausible-looking - which is the current report.
 *
 * Fixed coordinates on purpose: everything else is positioned from `os`, so a
 * readout positioned from `os` would move with the fault and prove nothing.
 *
 * Drawn from the low-priority task because that is the one path this port has
 * proved can put pixels on the LV frame - the histogram arrives from here.
 *
 * Step 95: line 3 is the one that decides whether any of the three "missing"
 * overlays can ever draw at all.
 *
 *   mi  bvram_mirror address.  Zero means draw_zebra_and_focus() returns at
 *       its second guard and zebra, peaking and false colour draw nothing -
 *       which is what every build up to 94 did, because features.h defined
 *       CONFIG_BVRAM_MIRROR_SKIP.  Non-zero means the mirror is live and the
 *       three of them are actually running.
 *   mn  ovl_mirror_null - bails on that guard (should stay at 0)
 *   mo  ovl_mirror_ok   - passes through it (should climb)
 *   fc  falsecolor_draw - non-zero diverts the whole hiprio draw branch away
 *       from zebra/peaking, so a persisted 1 here would also explain a blank
 *       screen even with a healthy mirror. */
void bringup_lv_hud(void)
{
    int f = FONT(FONT_SMALL, COLOR_YELLOW, COLOR_BLACK);

    bmp_printf(f, 8, 8, "lv%d gd%d dc%u rd%u li%u zd%u",
               (int) lv, get_global_draw(),
               (unsigned) ovl_draw_call, (unsigned) ovl_reached_draw,
               (unsigned) ovl_loop_iter, (unsigned) ovl_zd_ok);

    bmp_printf(f, 8, 22, "os %d,%d %dx%d bm %d,%d %d,%d",
               os.x0, os.y0, os.x_ex, os.y_ex,
               bm2lv.sx, bm2lv.sy, bm2lv.tx, bm2lv.ty);

    bmp_printf(f, 8, 36, "mi%x mn%u mo%u fc%d",
               (unsigned)(uintptr_t) get_bvram_mirror(),
               (unsigned) ovl_mirror_null, (unsigned) ovl_mirror_ok,
               (int) falsecolor_draw);
}
#endif

static void
livev_lopriority_task( void* unused )
{
    msleep(500);
    TASK_LOOP
    {
        ovl_loprio_beat++;
        #if defined(LV_OVERLAYS_MODE) && defined(CONFIG_COMPOSITOR_DEDICATED_LAYER)
        // Monitor overlays mode and clear screen if needed
        // Existing code counts on Canon to overdraw screen.
        if( (last_lv_overlays_mode == 3) &&
            (LV_OVERLAYS_MODE != last_lv_overlays_mode ) &&
            liveview_display_idle() )
        {
            //DryosDebugMsg(0, 15, "clear overlay %d", LV_OVERLAYS_MODE);
            clrscr();
        }
        // update last overlays state
        last_lv_overlays_mode = LV_OVERLAYS_MODE;
        #endif

        #ifdef FEATURE_CROPMARKS
        #ifdef FEATURE_GHOST_IMAGE
        if (transparent_overlay_flag)
        {
            transparent_overlay_from_play();
            transparent_overlay_flag = 0;
        }
        #endif

        // here, redrawing cropmarks does not block fast zoom
        if (crop_enabled && cropmarks_play && PLAY_MODE && DISPLAY_IS_ON && (int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) <= 0)
        {
            msleep(500);
            if (PLAY_MODE && DISPLAY_IS_ON && ((int32_t)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) <= 0)) // double-check
            {
                cropmark_redraw();
                if ((int32_t)(int32_t)MEM(IMGPLAY_ZOOM_LEVEL_ADDR) >= 0) redraw(); // whoops, CTRL-Z, CTRL-Z :)
            }
        }
        #endif

        loprio_sleep();
        if (!zebra_should_run())
        {
            if (WAVEFORM_FULLSCREEN && liveview_display_idle() && get_global_draw() && !is_zoom_mode_so_no_zebras() && !gui_menu_shown())
            {
                if (get_halfshutter_pressed()) clrscr();
                else draw_histogram_and_waveform(0);
            }
            continue;
        }

        loprio_sleep();

        /* Step 126: the frame-time budget, every five seconds.
         *
         * Three numbers, all in milliseconds accumulated over the window, so
         * each one is also a percentage of 5000:
         *
         *   PF refresh  the 518400-pixel indexed->RGB conversion
         *   PF zebra    the zebra scan
         *   PF draw     the whole draw_zebra_and_focus() call, so
         *               (draw - zebra) is the peaking scan plus the paint
         *
         * If refresh + draw is close to 5000 the loop is saturated by these two
         * and the answer is to make them cheaper.  If they are small, the half
         * second is somewhere nobody has instrumented yet, and that is worth
         * knowing before another build is spent. */
        {
            extern uint32_t perf_refresh_ms, perf_zebra_ms, perf_draw_ms;
            extern uint32_t perf_window_ms, perf_draw_n;
            extern uint32_t perf_draw_n_last;
            extern uint32_t perf_loop_ms, perf_loop_n;
            static uint32_t last_log;
            uint32_t now = (uint32_t) get_ms_clock();
            if (last_log && now - last_log > 5000)
            {
                /* Step 131: the window length, not an assumption.  "4857 in a
                 * 5000 ms window" and "5252 in a 15000 ms window" are opposite
                 * conclusions and step 126 printed both the same way. */
                perf_window_ms = now - last_log;
                perf_draw_n_last = perf_draw_n;
                perf_draw_n = 0;
                last_log = now;
                boot_log_hex("PF window ", perf_window_ms);
                boot_log_hex("PF refresh", perf_refresh_ms);
                boot_log_hex("PF zebra  ", perf_zebra_ms);
                boot_log_hex("PF draw   ", perf_draw_ms);
                /* Step 135: the loop period, which is the number that separates
                 * "the work is slow" from "we are being blocked".
                 *
                 * draw is what we spent drawing.  loop is how long a turn of the
                 * loop actually took.  When loop - draw grows over a session and
                 * draw does not, the growth is a stall - a card write, a lock, a
                 * sleep - and no amount of tuning the scan will touch it.  That
                 * is the distinction the last four builds could not make, and it
                 * is one clock read per pass. */
                boot_log_hex("PF loop   ", perf_loop_ms);
                boot_log_hex("PF turns  ", perf_loop_n);
                perf_refresh_ms = perf_zebra_ms = perf_draw_ms = 0;
                perf_loop_ms = perf_loop_n = 0;
            }
            else if (!last_log)
            {
                last_log = now;
                perf_refresh_ms = perf_zebra_ms = perf_draw_ms = 0;
            }
        }

        if (!gui_menu_shown())
        {
            /* Step 135: twice a second, not five times.
             *
             * The loprio loop sleeps 200 ms, so this rebuilt the histogram on
             * every pass.  With the 4x downsample above that is 7% of the bus
             * instead of 28%, and at 500 ms it is under 3%.  An exposure
             * histogram does not need to be newer than the eye can read it. */
            static int hist_aux = 0;
            if (should_run_polling_action(500, &hist_aux))
                draw_histogram_and_waveform(0);
            #ifdef CONFIG_BRINGUP_LV_HUD
            /* Step 125: off unless asked for.  Three lines of debug text in the
             * top-left corner of every frame is a bring-up instrument, and the
             * 22:08 photograph shows what it looks like next to a working
             * overlay: "rdu liu zdu" over the picture.  `hud.draw = 1` in
             * MAGIC.CFG brings it back. */
            if (hud_draw) bringup_lv_hud();
            #endif
        }
    }
}

#define HIPRIORITY_TASK_PRIO 0x18

TASK_CREATE( "livev_hiprio_task", livev_hipriority_task, 0, HIPRIORITY_TASK_PRIO, 0x4000 );
TASK_CREATE( "livev_loprio_task", livev_lopriority_task, 0, 0x1f, 0x8000 );

// these may be out of order for config compatibility
void update_disp_mode_bits_from_params()
{
//~ BMP_LOCK(
    uint32_t bits =
        (global_draw & 1      ? 1<<0 : 0) |
        (zebra_draw           ? 1<<1 : 0) |
#ifdef FEATURE_HISTOGRAM
        (hist_draw            ? 1<<2 : 0) |
#endif
        (crop_enabled         ? 1<<3 : 0) |
        (waveform_draw        ? 1<<4 : 0) |
        (falsecolor_draw      ? 1<<5 : 0) |
        (spotmeter_draw       ? 1<<6 : 0) |
        (global_draw & 2      ? 1<<7 : 0) |
        (focus_peaking        ? 1<<8 : 0) |
        (zoom_overlay_enabled ? 1<<9 : 0) |
        (transparent_overlay  ? 1<<10: 0) |
        (electronic_level     ? 1<<11: 0) |
        //~ (defish_preview       ? 1<<12: 0) |
#ifdef FEATURE_VECTORSCOPE
        (vectorscope_should_draw() ? 1<<13: 0) |
#else
        0 |
#endif
        0;
        
    if (disp_mode == 1) disp_mode_a = bits;
    else if (disp_mode == 2) disp_mode_b = bits;
    else if (disp_mode == 3) disp_mode_c = bits;
    else disp_mode_x = bits;
//~ )
}

void update_disp_mode_params_from_bits()
{
//~ BMP_LOCK(
    uint32_t bits = disp_mode == 1 ? disp_mode_a : 
                    disp_mode == 2 ? disp_mode_b :
                    disp_mode == 3 ? disp_mode_c : disp_mode_x;

    int global_draw_0    = bits & (1<<0) ? 1 : 0;
    zebra_draw           = bits & (1<<1) ? 1 : 0;
#ifdef FEATURE_HISTOGRAM
    hist_draw            = bits & (1<<2) ? 1 : 0;
#endif
    crop_enabled         = bits & (1<<3) ? 1 : 0;
    waveform_draw        = bits & (1<<4) ? 1 : 0;
    falsecolor_draw      = bits & (1<<5) ? 1 : 0;
    spotmeter_draw       = bits & (1<<6) ? 1 : 0;
    int global_draw_1    = bits & (1<<7) ? 1 : 0;
    focus_peaking        = bits & (1<<8) ? 1 : 0;
    zoom_overlay_enabled = bits & (1<<9) ? 1 : 0;
    transparent_overlay  = bits & (1<<10)? 1 : 0;
    electronic_level     = bits & (1<<11)? 1 : 0;
    //~ defish_preview       = bits & (1<<12)? 1 : 0;
#ifdef FEATURE_VECTORSCOPE
    vectorscope_request_draw(bits & (1<<13)? 1 : 0);
#endif
    global_draw = global_draw_0 + global_draw_1 * 2;
//~ end:
//~ )
}

int get_disp_mode() { return disp_mode; }

static void toggle_disp_mode_menu(void *priv, int delta) {
    if (!disp_profiles_0) menu_toggle_submenu();
    else toggle_disp_mode();
}

int toggle_disp_mode()
{
    update_disp_mode_bits_from_params();
    idle_wakeup_reset_counters(-3);
    disp_mode = MOD(disp_mode + 1, disp_profiles_0 + 1);
    BMP_LOCK( do_disp_mode_change(); )
    //~ menu_set_dirty();
    return disp_mode == 0;
}
static void do_disp_mode_change()
{
    if (gui_menu_shown()) 
    { 
        update_disp_mode_params_from_bits(); 
        return; 
    }
    
    display_on();
    bmp_on();
    clrscr();
    idle_globaldraw_dis();
    //~ redraw();
    bmp_printf(SHADOW_FONT(FONT_LARGE), 50, 50, "Display preset: %d", disp_mode);
    msleep(250);
    idle_globaldraw_en();
    update_disp_mode_params_from_bits();
    redraw();
}

int handle_disp_preset_key(struct event * event)
{
    // the INFO key may be also used for enabling powersaving right away
    // if display presets are off: pressing INFO will go to powersave (if any of those modes are enabled)
    // if display presets are on: powersave will act somewhat like an extra display preset
    
    if (event->param == BGMT_INFO)
    {
        if (!disp_profiles_0)
            return handle_powersave_key(event);

        if (!lv && !LV_PAUSED) return 1;
        if (IS_FAKE(event)) return 1;
        if (gui_menu_shown()) return 1;
        
        if (idle_is_powersave_enabled_on_info_disp_key())
        {
            if (disp_mode == disp_profiles_0 && !idle_is_powersave_active())
                return handle_powersave_key(event);
            else
                toggle_disp_mode(); // and wake up from powersave
        }
        else
        {
            toggle_disp_mode();
        }
        return 0;
    }
    return 1;
}

#ifdef FEATURE_OVERLAYS_IN_PLAYBACK_MODE
static int overlays_playback_displayed = 0;

static void overlays_playback_clear()
{
    if (overlays_playback_displayed)
    {
        clrscr();
        digic_zebra_cleanup();
        redraw();
        overlays_playback_displayed = 0;
    }
}

/* called from GUI handler */
static void overlays_playback_toggle()
{
    if (overlays_playback_running)
        return;
    
    if (!overlays_playback_displayed)
    {
        /* this may take about 1 second, so let's run it outside GuiMainTask */
        overlays_playback_running = 1;
        task_create("lv_playback", 0x1a, 0x8000, draw_overlays_playback, 0);
        overlays_playback_displayed = 1;
    }
    else
    {
        overlays_playback_clear();
    }
}

int handle_overlays_playback(struct event * event)
{
    // enable LiveV stuff in Play mode
    if (PLAY_OR_QR_MODE)
    {
        switch(event->param)
        {
#if defined(BTN_ZEBRAS_FOR_PLAYBACK) && defined(BTN_ZEBRAS_FOR_PLAYBACK_NAME)
            case BTN_ZEBRAS_FOR_PLAYBACK:
                /* used in PLAY mode (user pressed button to toggle overlays) */
                overlays_playback_toggle();
                return 0;
#endif
            case MLEV_TRIGGER_ZEBRAS_FOR_PLAYBACK:
                /* used in QuickReview mode - always show the overlays, no toggle */
                overlays_playback_displayed = 0;
                overlays_playback_toggle();
                return 0;
        }
        
        if (event->param == GMT_OLC_INFO_CHANGED)
            return 1;

        #ifdef GMT_GUICMD_PRESS_BUTTON_SOMETHING
        else if (event->param == GMT_GUICMD_PRESS_BUTTON_SOMETHING)
            return 1;
        #endif

        else
        {
            /* some button pressed in play mode, while ML overlays are active? clear them */
            overlays_playback_clear();
        }
    }
    else
    {
        /* got out of play mode? ML overlays are for sure no longer active */
        overlays_playback_displayed = 0;
    }
    return 1;
}
#endif

static void zebra_init()
{
    precompute_yuv2rgb();
    menu_add( "Overlay", zebra_menus, COUNT(zebra_menus) );
    menu_add( "Debug", livev_dbg_menus, COUNT(livev_dbg_menus) );
    //~ menu_add( "Movie", movie_menus, COUNT(movie_menus) );
    //~ menu_add( "Config", cfg_menus, COUNT(cfg_menus) );
    #ifdef FEATURE_CROPMARKS
    menu_add( "Overlay", cropmarks_menu, COUNT(cropmarks_menu) );
    #endif

    /* Step 113: no disp.mode.x forcing.  Step 111 tried to pin it to 1 and was
     * simply wrong: `update_disp_mode_bits_from_params()` writes that variable
     * from Canon's own display-mode property, so it is a mirror, not a setting.
     * Forcing it did nothing except get overwritten - the values seen on the
     * cards (455, 197, 199) were Canon's real bits at those moments, and the
     * three steps spent chasing them were wasted.  The histogram problem was
     * the stale frame pointer (step 104), not this. */
}

INIT_FUNC(__FILE__, zebra_init);


static void make_overlay()
{
    clrscr();

    bmp_printf(FONT_MED, 0, 0, "Saving overlay...");

    struct vram_info * vram = get_yuv422_vram();
    uint8_t * const lvram = vram->vram;
    if (!lvram) return;

    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;

    // difficulty: in play mode, image buffer may have different size/position than in LiveView
    // => normalized xn and yn will fix this
    for (int yn = 0; yn < 480; yn++)
    {
        int y = N2BM_Y(yn);
        //~ int k;
        uint16_t * const v_row = (uint16_t*)( lvram        + BM2LV_R(y)); // 1 pixel
        uint8_t  * const b_row = (uint8_t*) ( bvram        + BM_R(y));    // 1 pixel
        uint8_t  * const m_row = (uint8_t*) ( bvram_mirror + BM_R(yn));    // 1 pixel
        uint16_t* lvp; // that's a moving pointer through lv vram
        uint8_t* bp;   // through bmp vram
        uint8_t* mp;   // through bmp vram mirror
        for (int xn = 0; xn < 720; xn++)
        {
            int x = N2BM_X(xn);
            lvp = v_row + BM2LV_X(x);
            bp = b_row + x;
            mp = m_row + xn;
            *bp = *mp = ((*lvp) * 41 >> 16) + 38;
        }
    }
    FILE* f = FIO_CreateFile("ML/DATA/overlay.dat");
    if (f)
    {
        /* note: bvram_mirror's size is smaller than BMP_VRAM_SIZE */
        FIO_WriteFile( f, (const void *) bvram_mirror, BMPPITCH * 480);
        FIO_CloseFile(f);
        bmp_printf(FONT_MED, 0, 0, "Overlay saved.   ");
    }
    else
    {
        bmp_printf(FONT_MED, 0, 0, "Overlay error.   ");
    }
    msleep(1000);
}

static void show_overlay()
{
    const char * overlay_filename = "ML/DATA/overlay.dat";
    if (!is_file(overlay_filename))
    {
        /* no overlay configured yet */
        return;
    }

    get_yuv422_vram();
    uint8_t * const bvram = bmp_vram_overlay();
    if (!bvram) return;
    
    clrscr();

    int size = 0;
    void * overlay = read_entire_file(overlay_filename, &size);
    if (!overlay)
    {
        ASSERT(0);
        return;
    }

    for (int y = os.y0; y < os.y_max; y++)
    {
        int yn = BM2N_Y(y);
        int ym = yn - (int)transparent_overlay_offy; // normalized with offset applied
        uint8_t * const b_row = (uint8_t*)( bvram + y * BMPPITCH);     // 1 pixel
        uint8_t * const m_row = (uint8_t*)( overlay + ym * BMPPITCH);  // 1 pixel
        uint8_t* bp;  // through bmp vram
        uint8_t* mp;  // through our overlay
        if (ym < 0 || ym >= 480) continue;

        for (int x = os.x0; x < os.x_max; x++)
        {
            int xn = BM2N_X(x);
            int xm = xn - (int)transparent_overlay_offx;
            bp = b_row + x;
            mp = m_row + xm;
            if (((x+y) % 2) && xm >= 0 && xm < 720)
                *bp = *mp;
        }
    }

    bvram_mirror_clear();
    afframe_clr_dirty();

    free(overlay);
}

static void transparent_overlay_from_play()
{
    /* go to play mode if not already there */
    enter_play_mode();
    
    /* create overlay from current image */
    make_overlay();

    /* go to LiveView */
    force_liveview();
    
    /* the overlay will now be displayed from cropmarks.c */
}

PROP_HANDLER(PROP_LV_ACTION)
{
    zoom_overlay_triggered_by_focus_ring_countdown = 0;
    
    idle_globaldraw_disable = 0;
    if (buf[0] == 0) lv_paused = 0;
    
    #ifdef FEATURE_EXPO_OVERRIDE
    bv_auto_update();
    #endif
    
    #ifdef FEATURE_LV_ZOOM_SETTINGS
    zoom_sharpen_step();
    #endif

    #ifdef CONFIG_500D
    if (buf[0] == 0 && !is_manual_focus())
    {
        /* disable the "Perform autofocus with AE lock <*> button" message in LiveView */
        extern void FirstWarningTimer_CBR(void);
        FirstWarningTimer_CBR();
    }
    #endif
}

void peaking_benchmark()
{
    int old_lv = lv;
    int old_peaking = focus_peaking;
    focus_peaking = 1;
    msleep(1000);
    fake_simple_button(BGMT_PLAY);
    msleep(2000);
    int a = get_seconds_clock();
    lv = 1; // lie, to force using the liveview algorithm which is relevant for benchmarking
    for (int i = 0; i < 1000; i++)
    {
        draw_zebra_and_focus(0,1);
    }
    int b = get_seconds_clock();
    NotifyBox(10000, "%d seconds => %d fps", b-a, 1000 / (b-a));
    beep();
    lv = old_lv;
    focus_peaking = old_peaking;
}

/* Step 70: overlay gate snapshot for the bring-up diagnostic.
 * Fills g[0..23] with the raw inputs and the derived verdicts of the
 * overlay draw pipeline.  Called only from the parked task, never from a
 * scheduler hook, so reading these globals is safe.  No card I/O here. */
void bringup_overlay_gates(uint32_t *g)
{
    extern struct dialog * LiveViewApp_dialog;
    extern int lv;
    extern int lv_paused;
    extern int lv_disp_mode;
    extern int gui_state;
    extern int idle_globaldraw_disable;

    g[0]  = (uint32_t) global_draw;
    g[1]  = (uint32_t) zebra_draw;
    g[2]  = (uint32_t) lv;
    g[3]  = (uint32_t) lv_paused;
    g[4]  = (uint32_t) lv_disp_mode;
    g[5]  = (uint32_t) gui_state;
    g[6]  = (uint32_t) CURRENT_GUI_MODE;
    g[7]  = (uint32_t) DISPLAY_IS_ON;
    g[8]  = (uint32_t) bmp_is_on();
    g[9]  = (uint32_t) job_state_ready_to_take_pic();
    g[10] = (uint32_t)(uintptr_t) LiveViewApp_dialog;
    g[11] = (uint32_t) get_global_draw();
    g[12] = (uint32_t) liveview_display_idle();
    g[13] = (uint32_t) zebra_should_run();
    g[14] = (uint32_t) is_movie_mode();
    g[15] = (uint32_t) get_expsim();
    g[16] = (uint32_t) idle_globaldraw_disable;
    g[17] = (uint32_t) is_zoom_mode_so_no_zebras();
    g[18] = (uint32_t) ovl_hiprio_beat;
    g[19] = (uint32_t) ovl_loprio_beat;
    g[20] = (uint32_t) ovl_draw_call;
    g[21] = (uint32_t) ovl_draw_pass;
    g[22] = (uint32_t) ovl_should_run_hit;
    g[23] = 0;  /* reserved */
    /* Step 71: expand the get_global_draw() verdict into its individual
     * clauses, so one hardware run names the exact gate that returns 0. */
    {
        extern int ml_started;
        extern int console_visible;
        g[24] = (uint32_t) ml_started;                    /* gate 1 */
        g[25] = (uint32_t) __recording;                   /* RECORDING_H264_STARTING = (__recording==1) */
        g[26] = (uint32_t) PLAY_MODE;
        g[27] = (uint32_t) (console_visible && !lv);
        /* the big LV return expression, clause by clause */
        g[28] = (uint32_t) (lv_disp_mode == 0);
        g[29] = (uint32_t) (!idle_globaldraw_disable);
        g[30] = (uint32_t) (DISPLAY_IS_ON ? 1 : 0);
        g[31] = (uint32_t) (!LV_PAUSED && job_state_ready_to_take_pic());
    }

    /* Step 74: the data-path evidence.  If the overlay is healthy these four
     * addresses are all the same 0x7F42xxxx / 0x7F81Exxx value: the one Canon
     * writes, the one the diagnostic histogram reads, and the one ML's 422
     * helpers hand out.  A 0x3F... anywhere here means CACHEABLE() is still
     * in the path.  The first four entries record the luma gate inputs that
     * CONFIG_BRINGUP_LUMA_GATE_BYPASS is standing in for. */
    {
        extern int get_digic_iso_gain_photo();
        extern uint32_t lvp_frame_ptr(void);
        extern void* get_lcd_422_buf();
        extern void* get_fastrefresh_422_buf();
        int expsim = get_expsim();
        int gain   = get_digic_iso_gain_photo();
        g[32] = (uint32_t) lv_luma_is_accurate();
        g[33] = (uint32_t) (expsim && gain == 1024);  /* official verdict */
        g[34] = (uint32_t) gain;
        g[35] = lvp_frame_ptr();                       /* raw probe pointer */
        g[36] = (uint32_t) YUV422_LV_BUFFER_DISPLAY_ADDR;
        g[37] = (uint32_t)(uintptr_t) get_yuv422_vram()->vram;
        g[38] = (uint32_t)(uintptr_t) get_lcd_422_buf();
        g[39] = (uint32_t)(uintptr_t) get_fastrefresh_422_buf();
    }

    /* Step 75: geometry + histogram self-check.  With the sync active the
     * expected transform for a 1920x1080 frame is sx=sy=2048, tx=240, ty=60,
     * pitch=3840, width=1920, height=1080.  If sx/sy are still 0x400 the
     * overlay is sampling only the top-left corner of the frame - which is
     * why it started moving after step 74 but never matched the Canon
     * histogram.  The four histogram numbers make "accurate" measurable:
     * pure black -> bin0 dominates / peak 0; pure white -> bin127 dominates
     * / peak 127. */
    {
        int peak = 0;
        for (int i = 1; i < HIST_WIDTH; i++)
            if (histogram.hist[i] > histogram.hist[peak]) peak = i;
        g[40] = (uint32_t) bm2lv.sx;
        g[41] = (uint32_t) bm2lv.sy;
        g[42] = (uint32_t) bm2lv.tx;
        g[43] = (uint32_t) bm2lv.ty;
        g[44] = (uint32_t) vram_lv.pitch;
        g[45] = (uint32_t) vram_lv.width;
        g[46] = (uint32_t) vram_lv.height;
        g[47] = ((uint32_t) os.x_ex << 16) | (uint32_t) os.y_ex;
        g[48] = histogram.total_px;
        g[49] = histogram.hist[0];
        g[50] = histogram.hist[HIST_WIDTH - 1];
        g[51] = (uint32_t) peak;
    }

    /* Step 93: the tail of the hiprio loop.  g[20] (draw_call) staying at zero
     * while g[22] (shouldrun_hit) climbs is the exact symptom this port has
     * been staring at; g[52..57] say where in between it stops.  reached_draw
     * climbing with draw_call frozen means ovl_lv_live() returned 0, and
     * lv_gate / lv_fallback say which half of it answered. */
    g[52] = ovl_loop_iter;
    g[53] = ovl_reached_draw;
    g[54] = ovl_lv_gate;
    g[55] = ovl_lv_fallback;
    g[56] = ovl_mz_gate;
    g[57] = ovl_bvram_null;
    g[58] = ovl_zd_ok;

    /* Step 95: the guard that was never counted.  g[59] is the mirror
     * address itself - zero means zebra, peaking and false colour are all
     * returning before they draw.  g[60..63] separate "the mirror is missing"
     * from "the mirror is fine and something else is wrong", and g[64..65]
     * count the flicker: how often the hiprio loop wanted to wipe the screen
     * while LiveView was still up, and how often the wipe was skipped. */
    g[59] = (uint32_t)(uintptr_t) get_bvram_mirror();
    g[60] = ovl_mirror_null;
    g[61] = ovl_mirror_ok;
    g[62] = (uint32_t) falsecolor_draw;
    g[63] = (uint32_t) focus_peaking;
    g[64] = ovl_gate_false;
    g[65] = ovl_redraw_skip;

    /* Step 97: the two numbers that separate "it drew" from "it showed".  If
     * zebra_words climbs while the screen stays empty, the pixels are going to
     * a buffer nobody composites - which is what bmp_vram_real() was on this
     * body.  zebra_buf is the address they went to, so the two together name
     * the bug without another guess. */
    g[66] = ovl_zebra_words;
    g[67] = ovl_zebra_buf;

    /* Step 101: the numbers that turn "the zebra does not appear" into a
     * reading.  Until now they existed only on the 自省 page, which the tester
     * has to be in LiveView to read - and the first thing a bad build does is
     * bury that page under the assert console.  With these ten in OVL.TXT the
     * answer survives a card pull.
     *
     *   zebra_hi / zebra_lo   zlh / zll after the *255/100 mapping
     *   zebra_max / zebra_min brightest / darkest luma byte the loop saw
     *   zebra_cs              which branch ran: 0 luma, 1 RGB clipping
     *
     * "max under hi" means the frame genuinely has no blown highlight and the
     * threshold is the whole story.  "max near zero on a bright scene" means
     * the loop is reading the wrong bytes.  Those two used to look identical. */
    g[68] = ovl_zebra_hi;
    g[69] = ovl_zebra_lo;
    g[70] = ovl_zebra_lvmax;
    g[71] = ovl_zebra_lvmin;
    g[72] = ovl_zebra_cs;

    /* The same for focus peaking, whose threshold is adaptive and whose
     * failure modes are therefore not comparable to the zebra's. */
    g[73] = ovl_peak_words;
    g[74] = ovl_peak_thr;
    g[75] = ovl_peak_nover;
    g[76] = ovl_peak_alloc;
    g[77] = ovl_peak_ntotal;

    /* Step 102: which guard refused the pixels.  zg_total vs zg_ran is the
     * whole zebra story; zg_bp0 is the first overlay word of the pass, so a
     * non-zero value next to zg_g1 == zg_total proves the "indexed" layer is
     * carrying the picture rather than only the overlays. */
    g[78] = ovl_zg_total;
    g[79] = ovl_zg_g1;
    g[80] = ovl_zg_g2;
    g[81] = ovl_zg_g3;
    g[82] = ovl_zg_ran;
    g[83] = ovl_zg_bp0;
    g[84] = ovl_zg_mp0;
    g[85] = ovl_peak_gm;

    /* Step 114: the liveness test.  Two 16-point samples 150 ms apart in each
     * candidate buffer; the score is how many of the 16 moved.  A live LV frame
     * moves almost all of them, a frozen buffer moves none, and a tie leaves
     * the pointer where it was.  If both read 0 the scene is static and the
     * test says nothing - which is why it is recorded rather than trusted. */
    {
        extern uint32_t lvp_live_score(int which);
        g[86] = lvp_live_score(0);
        g[87] = lvp_live_score(1);
        g[88] = ovl_zg_hi;
        /* Step 118: the measured content height of the LV frame. */
        {
            extern int lvp_content_rows(void);
            g[89] = (uint32_t) lvp_content_rows();
        }
    }
}

/* Step 74: RAM-only dirty handshake.  The GUI hook must never touch the card
 * (that rule is the reason CONFIG_BRINGUP_NO_CARD_EARLY exists), so a toggle
 * only sets this flag; the parked init task turns it into a real config_save()
 * on its next tick.  This is the same split used for every other card write
 * in this port. */
volatile int bringup_config_dirty;

/* Step 70: let the bring-up menu's Overlay/Zebra rows really toggle the
 * ML draw master switch instead of just flipping a local label. */
void bringup_set_gdraw(int v)
{
    /* Official Global Draw is 0..3 (OFF / LiveView / QuickReview / all modes).
     * The bring-up menu only offers ON/OFF, so ON maps to the official default
     * 3 rather than 1: otherwise the value written back to magic.cfg would not
     * match what a real ML Overlay menu produces. */
    int next = v ? 3 : 0;
    if (global_draw != next)
    {
        global_draw = next;
        bringup_config_dirty = 1;
    }
}

void bringup_toggle_zebra(void)
{
    zebra_draw = zebra_draw ? 0 : 1;

    /* Step 97: zebra and false colour share one draw slot in the hiprio task -
     * `if (falsecolor_draw) draw_false_downsampled(); else
     * draw_zebra_and_focus();` - so switching zebra on while false colour is
     * on produces a working switch and an unchanged screen.  That reads as
     * "zebra is broken", which is the report this whole step is about.  The
     * 拍摄 page and the 功能 page must agree, so the exclusion lives here as
     * well as in bringup_ctl_step_value(). */
    if (zebra_draw) falsecolor_draw = 0;

    bringup_config_dirty = 1;
}

int bringup_get_gdraw(void) { return global_draw; }
int bringup_get_zebra(void) { return zebra_draw; }

/* Step 99: get_global_draw() ANDs eight conditions, and when it returns 0
 * nothing in this file draws - zebra, focus peaking, the false-colour frame,
 * all of it, silently.  The 自省 page used to show `gdraw`, which is the *menu
 * setting* (global_draw), not the verdict; a setting of 1 next to a dead
 * overlay therefore said nothing at all.
 *
 * This returns the verdict's inputs as a bitmask: a set bit means that
 * condition is satisfied, so the first clear bit names the shut gate.
 *
 *   0x01 ml_started            0x10 bmp_is_on()
 *   0x02 global_draw setting   0x20 DISPLAY_IS_ON
 *   0x04 lv_disp_mode == 0     0x40 !LV_PAUSED
 *   0x08 !idle_globaldraw_...  0x80 job_state_ready_to_take_pic()
 *
 * 0xFF with a dead overlay would mean get_global_draw() is not compiled in
 * (FEATURE_GLOBAL_DRAW off), which is the only way past this function.
 *
 * Read-only, and every term is one get_global_draw() already evaluates on
 * every hiprio pass, so asking for them here adds no new contact with Canon.
 * 0x04 is the one upstream's own warning text points at: "Press INFO (outside
 * ML menu) to turn Canon displays off." */
uint32_t bringup_gdraw_inputs(void)
{
    extern int ml_started;
    uint32_t m = 0;
    if (ml_started)                    m |= 0x01;
    if (global_draw)                   m |= 0x02;
    if (lv_disp_mode == 0)             m |= 0x04;
    if (!idle_globaldraw_disable)      m |= 0x08;
    if (bmp_is_on())                   m |= 0x10;
    if (DISPLAY_IS_ON)                 m |= 0x20;
    if (!LV_PAUSED)                    m |= 0x40;
    if (job_state_ready_to_take_pic()) m |= 0x80;
    return m;
}

/* Step 92: the ML 5DS menu gets real photographic switches.
 *
 * focus_peaking is `static CONFIG_INT` in this file, so the menu in bmp.c
 * cannot reach it - which is why the panel spent five steps showing toggles
 * for two things and labels for the rest.  These are the same three lines the
 * existing pair above uses: change the value, mark the config dirty, let the
 * parked task do the card write.  Nothing here touches Canon state, so this
 * cannot be what produced Err 70 in step 89. */
void bringup_set_peaking(int v)
{
    int next = v ? 1 : 0;
    if (focus_peaking != next)
    {
        focus_peaking = next;
        bringup_config_dirty = 1;
    }
}

int bringup_get_peaking(void) { return focus_peaking; }

/* Step 97: false colour is a global in falsecolor.c, so bmp.c could flip it
 * directly - but it must not flip it alone.  Zebra and false colour share one
 * draw slot in the hiprio task, so the pair has to move together, and the
 * variable that has to move with it (zebra_draw) is static here. */
void bringup_set_falsecolor(int v)
{
    int next = v ? 1 : 0;
    if (falsecolor_draw == next) return;
    falsecolor_draw = next;
    if (next) zebra_draw = 0;
    bringup_config_dirty = 1;
}

/* ---- Step 97: the 功能 page's control table ------------------------------
 *
 * Step 96 gave that page a read-only browser of upstream's menu tree: sixteen
 * menus, fifty-nine entries, every value visible and none of them changeable.
 * That answered "what does ML have" and not "make my zebras appear", and the
 * overlays stayed off because the only place to switch them on was Canon's own
 * menu path, which this port does not route to ML.
 *
 * So the page becomes a control panel: thirteen rows, each one a real int32
 * that a real draw path reads, adjusted from the camera's own navigator keys.
 * The table lives here rather than in bmp.c because most of these variables
 * are `static CONFIG_INT` in this file - the same reason bringup_set_peaking()
 * exists - and because keeping the whole set in one place is what stops the
 * menu from growing a row that quietly changes nothing.
 *
 * Nothing below touches a Canon property, a DIGIC register or a task
 * notification: every row is a RAM write into an ML configuration variable,
 * followed by the same bringup_config_dirty handshake the two switches above
 * already use (the parked task turns it into a config_save() on the card).
 * The two exceptions are rows 11 and 12, which are actions, not values. */

enum
{
    BCTL_ZEBRA = 0,
    BCTL_ZHI,
    BCTL_ZLO,
    BCTL_ZCS,
    BCTL_ZTHIN,
    BCTL_PEAK,
    BCTL_PEAKC,
    BCTL_PEAKT,
    BCTL_LVDY,
    BCTL_LVSC,
    BCTL_FALSE,
    BCTL_FCPAL,
    BCTL_HIST,
    BCTL_WAVE,
    BCTL_SPOT,
    BCTL_SAVE,
    BCTL_SDBENCH,
    BCTL_COUNT
};

/* The two actions write to the parked task, not to the card: a key handler
 * that called config_save() or opened an 8 MB test file would be doing exactly
 * what CONFIG_BRINGUP_NO_CARD_EARLY exists to prevent.  These four live in
 * init.c next to that task. */
extern volatile int sd_bench_request;   /* 1 = run the SD benchmark */
extern volatile int sd_bench_state;     /* 0 idle, 1 running, 2 done */
extern volatile int sd_bench_wr_x10;    /* write MB/s x 10 */
extern volatile int sd_bench_rd_x10;    /* read  MB/s x 10 */

/* Step 123: the two alignment trims are defined in vram.c, next to the
 * transform they modify.  Editing them here takes effect on the next frame,
 * because lvp_sync_bm2lv() re-applies them every time the geometry changes. */
extern int lv_dy;
extern int lv_scale;

int bringup_ctl_count(void) { return BCTL_COUNT; }

const char * bringup_ctl_label(int i)
{
    static const char *n[BCTL_COUNT] =
    {
        "斑马纹", "上限", "下限", "斑马色", "密度", "对焦峰值", "峰值颜色",
        "阈值",   "对齐", "缩放", "伪彩", "伪彩板", "直方图", "波形", "点测光",
        "保存",   "测速"
    };
    return (i >= 0 && i < BCTL_COUNT) ? n[i] : "";
}

int bringup_ctl_action(int i) { return i == BCTL_SAVE || i == BCTL_SDBENCH; }

static int * bringup_ctl_ptr(int i)
{
    switch (i)
    {
        case BCTL_ZEBRA: return &zebra_draw;
        case BCTL_ZHI:   return &zebra_level_hi;
        case BCTL_ZLO:   return &zebra_level_lo;
        case BCTL_ZCS:   return &zebra_colorspace;
        /* Step 124: 密度.  The hatch was 50% coverage (two pixels in four) and
         * read as "太密"; 疏 is one in four, a 1 px diagonal with 3 px gaps. */
        case BCTL_ZTHIN: return &zebra_thin;
        case BCTL_PEAK:  return &focus_peaking;
        case BCTL_PEAKC: return &focus_peaking_color;
        case BCTL_PEAKT: return &focus_peaking_pthr;
        /* Step 123: the two alignment trims live in vram.c, next to the
         * transform they modify.  Non-static there for exactly this reason. */
        case BCTL_LVDY:  return &lv_dy;
        case BCTL_LVSC:  return &lv_scale;
        case BCTL_FALSE: return &falsecolor_draw;
        case BCTL_FCPAL: return &falsecolor_palette;
        case BCTL_HIST:  return &hist_draw;
        case BCTL_WAVE:  return &waveform_draw;
        case BCTL_SPOT:  return &spotmeter_draw;
    }
    return 0;
}

static int bringup_ctl_min(int i)
{
    if (i == BCTL_PEAKT) return 1;
    /* 对齐 is in BMP rows: +20 is a tenth of the 480-row panel, so -80..80
     * covers anything a wrong scan-out model can produce and still lets the
     * useful part of the range be reached in ten presses. */
    if (i == BCTL_LVDY)  return -80;
    if (i == BCTL_LVSC)  return 850;
    return 0;
}

static int bringup_ctl_max(int i)
{
    switch (i)
    {
        case BCTL_ZHI:
        case BCTL_ZLO:   return 100;
        /* 0 = luma, 1 = RGB clipping.  Upstream's third value, 2
         * ("LumaFast"), needs FEATURE_ZEBRA_FAST - the DIGIC hardware zebra
         * register - which this body does not have, so it is not offered. */
        case BCTL_ZCS:   return 1;
        case BCTL_PEAKC: return 7;
        case BCTL_PEAKT: return 20;
        case BCTL_FCPAL: return 5;
        case BCTL_HIST:  return 2;
        case BCTL_LVDY:  return 80;
        case BCTL_LVSC:  return 1150;
    }
    return 1;
}

static int bringup_ctl_step(int i)
{
    /* Zebra thresholds are percentages; 5 is the useful granularity and
     * matches the step upstream's pickbox uses. */
    if (i == BCTL_ZHI || i == BCTL_ZLO) return 5;
    /* 对齐 moves two rows per press: one row is invisible on a 480-row panel,
     * and two lets the whole -80..80 range be crossed in 80 presses. */
    if (i == BCTL_LVDY) return 2;
    if (i == BCTL_LVSC) return 5;
    return 1;
}

/* The value column.  "开"/"关" for the switches, a letter for the peaking
 * colour (upstream's own R/G/B/C/M/Y order), a number otherwise. */
void bringup_ctl_value(int i, char *out, int outsz)
{
    out[0] = 0;
    if (i < 0 || i >= BCTL_COUNT) return;

    if (bringup_ctl_action(i))
    {
        if (i == BCTL_SAVE)    snprintf(out, outsz, "SET");
        else if (sd_bench_state == 1) snprintf(out, outsz, "..");
        else if (sd_bench_state == 2)
            snprintf(out, outsz, "%d.%d/%d.%d",
                     sd_bench_wr_x10 / 10, sd_bench_wr_x10 % 10,
                     sd_bench_rd_x10 / 10, sd_bench_rd_x10 % 10);
        else                   snprintf(out, outsz, "--");
        return;
    }

    int v = *bringup_ctl_ptr(i);

    if (i == BCTL_PEAKC)
    {
        static const char *c[8] = { "R", "G", "B", "C", "M", "Y", "C1", "C2" };
        snprintf(out, outsz, "%s", (v >= 0 && v < 8) ? c[v] : "?");
        return;
    }

    /* Step 100: 斑马色 is not a switch, it picks the reader - and it used to
     * print 开/关 because its range happens to be 0..1.  The card came back
     * with it saved as 1, i.e. RGB clipping, which the tester read as "the row
     * does nothing" while it was silently choosing the branch that needs an
     * R, G or B channel above 251 to paint anything at all. */
    if (i == BCTL_ZCS)
    {
        snprintf(out, outsz, "%s", v ? "RGB" : "亮度");
        return;
    }

    /* Step 124: 密度 is a two-state hatch, not a switch - printing 开/关 here
     * would say "on" for the dense one and "off" for the thin one, which reads
     * as a broken toggle. */
    if (i == BCTL_ZTHIN)
    {
        snprintf(out, outsz, "%s", v ? "疏" : "密");
        return;
    }

    if (bringup_ctl_min(i) == 0 && bringup_ctl_max(i) == 1)
    {
        snprintf(out, outsz, "%s", v ? "开" : "关");
        return;
    }

    if (i == BCTL_HIST)
    {
        snprintf(out, outsz, "%s", v == 2 ? "RGB" : (v ? "亮度" : "关"));
        return;
    }

    if (i == BCTL_ZCS)
    {
        snprintf(out, outsz, "%s", v == 1 ? "RGB" : "亮度");
        return;
    }

    snprintf(out, outsz, "%d", v);
}

/* One increment, one decrement or one action.  Returns 1 when the value
 * actually changed, so the caller knows whether to repaint. */
int bringup_ctl_step_value(int i, int dir)
{
    if (i < 0 || i >= BCTL_COUNT) return 0;

    if (bringup_ctl_action(i))
    {
        if (i == BCTL_SAVE)
        {
            /* Same handshake as every other toggle in this port. */
            bringup_config_dirty = 1;
            return 1;
        }
        if (sd_bench_state != 1) sd_bench_request = 1;
        return 1;
    }

    int *p = bringup_ctl_ptr(i);
    if (!p) return 0;

    int lo = bringup_ctl_min(i), hi = bringup_ctl_max(i);
    int v  = *p + dir * bringup_ctl_step(i);

    /* Wrap rather than clamp: the 0..1 switches are the common case and a
     * clamp there means "press down forever and nothing happens". */
    if (v > hi) v = lo;
    if (v < lo) v = hi;

    if (*p == v) return 0;
    *p = v;

    /* Step 123: the two alignment rows must be visible immediately.  The
     * transform is rebuilt from scratch on every sync (it derives sy from the
     * measured content height, not from its own previous value), so calling it
     * here is idempotent and costs one division. */
    if (i == BCTL_LVDY || i == BCTL_LVSC)
    {
        extern void lvp_sync_bm2lv(void);
        lvp_sync_bm2lv();
    }

    /* Zebra and false colour share one draw slot upstream -
     * `if (falsecolor_draw) draw_false_downsampled(); else
     * draw_zebra_and_focus();` - so enabling one while the other is on looks
     * exactly like "zebra is broken".  Turning one on turns the other off. */
    if (i == BCTL_ZEBRA && v)     falsecolor_draw = 0;
    if (i == BCTL_FALSE && v)     zebra_draw = 0;

    /* Step 74's rule: wipe the stale overlay at once.  Once a draw switch goes
     * to 0 the hiprio task stops painting but never erases, so the pixels stay
     * on screen until LV is left and re-entered.  clrscr() only clears ML's
     * indexed buffer, so Canon's own UI is untouched. */
    clrscr();
    ml_refresh_display_needed = 1;

    bringup_config_dirty = 1;
    return 1;
}
