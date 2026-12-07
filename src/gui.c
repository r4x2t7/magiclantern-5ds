/**
 * MagicLantern GuiMainTask override
 * This was previously camera-specific
 **/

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

#include <gui.h>

#include <dryos.h>
#include <property.h>
#include <bmp.h>
#include <config.h>
#include <consts.h>
#include <lens.h>
#include <config-defines.h>
#include <boot-hack.h>
#include <menu.h>

/**
 * Supported cameras [E] Means it's enabled
 * [E] 1100D: counter_0x0c <-> msg_queue_0x30
 * [E] 600D : counter_0x0c <-> msg_queue_0x30
 * [E] 60D  : counter_0x0c <-> msg_queue_0x30
 * [E] 650D : counter_0x0c <-> msg_queue_0x30
 * [E] EOSM : counter_0x0c <-> msg_queue_0x30
 * [E] 700D : counter_0x0c <-> msg_queue_0x30
 * [E] 100D : counter_0x0c <-> msg_queue_0x30
 * [E] 5D3  : counter_0x0c <-> msg_queue_0x30
 * [E] 6D   : counter_0x0c <-> msg_queue_0x30
 */

/**
 * Easy to support cameras
 * [E] 550D : counter_0x04 <-> msg_queue_0x38
 * [D] 7D   : counter_0x04 <-> msg_queue_0x38
 */

/**
 * Unsupported cameras for now
 * 5D2  : counter_0x04 <-> msg_queue_0x34
 * 50D  : counter_0x04 <-> msg_queue_0x34
 * 500D : counter_0x04 <-> msg_queue_0x34
 */

struct semaphore * gui_sem;

// return 0 if you want to block this event
static int handle_buttons(struct event * event)
{
    ASSERT(event->type == 0)

    /* Step 90: 0x600 is written once, the first time this function is called
     * from the takeover loop.  It is the proof that the bridge is compiled in
     * and reachable at all - without it, a boot log full of PB keys and no MM
     * lines would be indistinguishable from "the macro is still off". */
    {
        static int traced = 0;
        extern void ml_menu_trace(unsigned int);
        if (!traced) { traced = 1; ml_menu_trace(0x600); }
    }

    if (event->type != 0) return 1; // only handle events with type=0 (buttons)
    if (handle_common_events_startup(event) == 0) return 0;
    extern int ml_started;
    if (!ml_started)
    {
        static int traced_startup = 0;
        extern void ml_menu_trace(unsigned int);
        if (!traced_startup) { traced_startup = 1; ml_menu_trace(0x601); }
        return 1;
    }

// SJE Want to log button presses?  Uncomment the following line
//    DryosDebugMsg(0,15,"event: %08x", event->param);
    if (handle_common_events_by_feature(event) == 0) return 0;

    return 1;
}

/** TODO: rename stuff in this structure, don't use camera names maybe?
 * Other possibility, move in-structure offset to platform dir and define
 * per camera. */
struct gui_main_struct {
  void *          obj;                     // off_0x00;
  uint32_t        counter_550d;
  uint32_t        off_0x08;
  uint32_t        counter;                 // off_0x0c;
  uint32_t        off_0x10;
  uint32_t        off_0x14;
  struct msg_queue *    msg_queue_m50;     // off_0x18;
  struct msg_queue *    msg_queue_eosr;    // off_0x1C;
  uint32_t        off_0x20;
  uint32_t        off_0x24;
  uint32_t        off_0x28;
  uint32_t        off_0x2c;
  struct msg_queue *    msg_queue;         // off_0x30;
  struct msg_queue *    off_0x34;          // off_0x34;
  struct msg_queue *    msg_queue_550d;    // off_0x38;
  uint32_t        off_0x3c;
};

extern struct gui_main_struct gui_main_struct;

#ifdef CONFIG_BRINGUP_GUI_TASK_TAKEOVER

/* Step 59: the GUI task, actually taken over this time.
 *
 * Every previous step only *watched* Canon's event ring, so both interfaces
 * reacted to one press: MENU opened Canon's menu underneath ours, SET changed
 * a Canon setting, Q closed Canon's menu and ours fought over the same pixels.
 * The two cannot be separated by watching - the event has to be taken.
 *
 * Taking it needs the dispatch table gui_main_task uses, and that was the
 * missing piece: the value inherited from the 5D4 (0xfe850ba8) is ARM code on
 * this ROM.  gui_main_task itself (0xFE12B1F0) loads its table from the
 * literal at 0xFE12B5B8, which holds 0xFE743808 - seven pointers, all inside
 * the same GUI module, the first of them the button handler that looks up
 * event->param in a table.
 *
 * With the table in hand the takeover is small: copy it, swap entry 0 for a
 * wrapper, and run the same receive loop the firmware runs.  The wrapper asks
 * ML first and passes anything ML declines to the original handler, so the
 * shutter, the dials and every key the menu does not claim behave exactly as
 * before - which is the only way a key can be taken over without a camera
 * that stops responding.
 *
 * ML's own handle_buttons()/handle_other_events() are deliberately not called:
 * they carry a pile of 5D4 assumptions and this step only needs the menu.  The
 * wrapper is the whole feature. */

extern void boot_log(const char *msg);
extern void boot_log_hex(const char *label, unsigned int v);
#include "ml-hooks.h"

static void (*gmt_orig_0)(void *);
static void *gmt_funcs[GMT_NFUNCS];   /* what the loop dispatches through */
static void *gmt_orig[GMT_NFUNCS];    /* Canon's own pointers, untouched */

/* Step 66: every dispatch slot, not just the button one.
 *
 * The table gui_main_task copies out of 0xFE743808 has seven entries and ML
 * only ever wrapped entry 0, so everything else - GUI mode requests, terminate
 * requests, the refresh notifications - went straight to Canon and was
 * invisible.  Those are exactly the events that say whether SetGUIRequestMode
 * (which menu_open() uses) arrives at all on this body, and whether Canon's
 * own menu is being entered behind ours.
 *
 * So slots 1..6 are wrapped too: count, keep the last payload, forward.  No
 * event is consumed, so behaviour is unchanged - the only difference is that
 * the card log can now say "type 3 arrived 12 times" instead of nothing.
 * Memory only; the dump is written by ML's own task (bringup_gui_event_dump).
 */
static volatile unsigned int gmt_evt_n[GMT_NFUNCS];
static volatile unsigned int gmt_evt_last[GMT_NFUNCS][4];

static void gmt_hook_other(void *ev)
{
    struct event *e = (struct event *) ev;

    if (!e) return;

    int i = e->type;
    if (i <= 0 || i >= GMT_NFUNCS) return;

    gmt_evt_n[i]++;
    gmt_evt_last[i][0] = (unsigned int) e->param;
    gmt_evt_last[i][1] = (unsigned int) e->arg;
    gmt_evt_last[i][2] = (unsigned int) e->obj;
    gmt_evt_last[i][3] = (unsigned int) e->type;
    ml_hook_hit(HK_GUI_EVT);

    /* Canon's own handler, not the table the loop dispatches through: that one
     * holds this wrapper, and calling it would recurse until the stack ends. */
    void (*f)(void *) = gmt_orig[i];
    if (f) f(ev);
}

int bringup_gui_event_dump(void)
{
    static unsigned int seen[GMT_NFUNCS][4];
    static unsigned int seen_n[GMT_NFUNCS];
    int changed = 0;

    for (int i = 1; i < GMT_NFUNCS; i++)
    {
        if (gmt_evt_n[i] != seen_n[i] ||
            gmt_evt_last[i][0] != seen[i][0] ||
            gmt_evt_last[i][1] != seen[i][1])
            changed = 1;
    }
    if (!changed) return 0;

    for (int i = 1; i < GMT_NFUNCS; i++)
    {
        static const char *labels[GMT_NFUNCS] =
            { "H ge0 n", "H ge1 n", "H ge2 n", "H ge3 n",
              "H ge4 n", "H ge5 n", "H ge6 n" };
        static const char *plabels[GMT_NFUNCS] =
            { "H ge0 p", "H ge1 p", "H ge2 p", "H ge3 p",
              "H ge4 p", "H ge5 p", "H ge6 p" };

        seen_n[i] = gmt_evt_n[i];
        seen[i][0] = gmt_evt_last[i][0];
        seen[i][1] = gmt_evt_last[i][1];

        if (!gmt_evt_n[i]) continue;
        boot_log_hex(labels[i], gmt_evt_n[i]);
        boot_log_hex(plabels[i], gmt_evt_last[i][0]);
    }
    return 1;
}

static void gmt_hook_0(void *ev)
{
    struct event *e = (struct event *) ev;

    if (e && e->type == 0)
    {
        ml_hook_hit(HK_GUI_KEY);

#ifdef CONFIG_BRINGUP_MENU_DEMO
        extern int bringup_menu_demo_key(unsigned int);
        extern void bringup_menu_key_note(unsigned int);

        /* Step 64: remember the raw code first, then let the menu decide.  The
         * note call is memory-only; the card write happens from ML's own task
         * (bringup_menu_key_dump), because this one is the GUI task. */
        bringup_menu_key_note(e->param);

        /* 1 means ML used it.  0 means nobody claimed it and Canon must. */
        if (bringup_menu_demo_key(e->param))
            return;
#endif
    }

    if (gmt_orig_0) gmt_orig_0(ev);
}

void ml_gui_main_task()
{
    struct event * event = NULL;

    memcpy(gmt_orig, (void*)GMT_FUNCTABLE, 4*GMT_NFUNCS);
    memcpy(gmt_funcs, gmt_orig, 4*GMT_NFUNCS);

    boot_log_hex("G gmt0   ", (unsigned int) gmt_funcs[0]);
    boot_log_hex("G gmt6   ", (unsigned int) gmt_funcs[6]);
    boot_log_hex("G queue  ", (unsigned int) gui_main_struct.msg_queue);

    gmt_orig_0 = (void (*)(void *)) gmt_orig[0];
    gmt_funcs[0] = (void *) gmt_hook_0;

    /* Step 66: slots 1..6 get the observer wrapper.  Entry 0 keeps the menu
     * hook above, which forwards too. */
    for (int i = 1; i < GMT_NFUNCS; i++)
        gmt_funcs[i] = (void *) gmt_hook_other;

    gui_init_end(); // no params?

    while(1)
    {
        msg_queue_receive(gui_main_struct.msg_queue, &event, 0);
        gui_main_struct.counter--;

        if (event == NULL) {
            continue;
        }

        int index = event->type;

        if ((index >= GMT_NFUNCS) || (index < 0)) {
            continue;
        }

#if defined(CONFIG_BRINGUP_MENU_BRIDGE) || defined(CONFIG_BRINGUP_ALL_FEATURES_TRIAL)
        /* Step 76: bridge the takeover GUI loop into upstream ML's button
         * handler.  This port replaced gui_main_task with its own loop that
         * dispatched straight into GMT_FUNCTABLE and never called
         * handle_buttons(), so handle_ml_menu_erase() (TRASH -> official ML
         * menu), handle_ml_menu_keys() (MENU/SET/arrows) and every FEATURE_*
         * key handler were dead code.  menu_init() is called from init.c:1212
         * and menu_task/gui_sem are live, so the official menu works once the
         * events reach it.
         *
         * handle_buttons() returns 0 when ML consumed the event; we then skip
         * the GMT dispatch so the bring-up panel cannot also claim TRASH.
         * If it returns 1 (e.g. ml_started still 0), the original path still
         * runs - so this bridge fails safe.
         *
         * STEP 89: this used to hang off CONFIG_BRINGUP_ALL_FEATURES_TRIAL,
         * which step 84 undefined - and that silently took the official menu
         * with it.  Without the bridge nothing in this build can reach
         * handle_ml_menu_erase(), so the only menu that ever opened was the
         * five-row bring-up panel in bmp.c, which claims TRASH itself.  The
         * tester was pressing the erase key, getting that panel, and
         * correctly concluding the real menu did not exist.
         *
         * It is now an independent switch: the bridge is one variable, the
         * feature set is another, and the property-write family is a third.
         * Step 76 turned all three on at once, which is why its failure was
         * never attributable.
         *
         * STEP 91: step 89 acted on that and enabled the bridge on its own -
         * which brought back ERR 70 in LiveView, because handle_buttons()
         * reaches every FEATURE_* key handler and step 76 had already proved
         * that unsafe here.  The macro is undefined again.  Upstream's menu is
         * not what this port is building; see the note at the top of
         * platform/5DS.114/features.h. */
        if (event->type == 0 && !magic_is_off())
        {
            if (handle_buttons(event) == 0)
                continue;
        }
#endif

        void(*f)(struct event *) = gmt_funcs[index];
        if (f != NULL)
            f(event);
    }
}

#else

void ml_gui_main_task()
{
    struct event * event = NULL;
    int index = 0;
    void* funcs[GMT_NFUNCS];
    memcpy(funcs, (void*)GMT_FUNCTABLE, 4*GMT_NFUNCS);

    gui_init_end(); // no params?

    while(1)
    {
        #if defined(CONFIG_550D) || defined(CONFIG_7D)
        msg_queue_receive(gui_main_struct.msg_queue_550d, &event, 0);
        gui_main_struct.counter_550d--;
        #elif defined(CONFIG_R) || defined(CONFIG_RP) || defined(CONFIG_850D) || defined (CONFIG_R5) || defined(CONFIG_SX70) || defined(CONFIG_M6II)
        msg_queue_receive(gui_main_struct.msg_queue_eosr, &event, 0);
        gui_main_struct.counter_550d--;
        #elif defined(CONFIG_M50) || defined(CONFIG_SX740)
        msg_queue_receive(gui_main_struct.msg_queue_m50, &event, 0);
        gui_main_struct.counter_550d--;
        #else
        msg_queue_receive(gui_main_struct.msg_queue, &event, 0);
        gui_main_struct.counter--;
        #endif

        if (event == NULL) {
            continue;
        }

        index = event->type;

        if (!magic_is_off())
        {

            if (event->type == 0)
            {
                if (handle_buttons(event) == 0) { // ML button/event handler
                    continue;
                }
            }
            else
            {
                if (handle_other_events(event) == 0) {
                    continue;
                }
            }
        }

        if (IS_FAKE(event)) {
           event->arg = 0;      /* do not pass the "fake" flag to Canon code */
        }

        if (event->type == 0 && event->param < 0) {
            continue;           /* do not pass internal ML events to Canon code */
        }

        if ((index >= GMT_NFUNCS) || (index < 0)) {
            continue;
        }

        void(*f)(struct event *) = funcs[index];
        if (f != NULL)
            f(event);
    }
}

#endif

TASK_OVERRIDE( gui_main_task, ml_gui_main_task);

#ifdef CONFIG_BRINGUP_GUI_EVENT_SNIFF
extern void boot_log(const char *msg);
extern void boot_log_hex(const char *label, unsigned int v);

/* Step 49 (2026-12-06, 18:40) - "what does a button press look like?".
 *
 * The display side is finished: drawing, presenting and erasing all work. The
 * gate to anything interactive is input, and ML's input is `ml_gui_main_task`
 * above - it takes over Canon's GUI task, receives from `msg_queue`, and
 * dispatches through `GMT_FUNCTABLE`. On this body that override is unusable:
 * both the task list and the function table are still 5D4 values, and trying
 * to drive them is what killed PropMgr in step 20.
 *
 * There is a smaller, non-destructive way to see the same traffic. This ROM's
 * GUI_Control (0xFE12B396) tail-calls 0xFE12B188, which stores its four
 * arguments as one 16-byte entry in a ring buffer at 0x1C7F0 and posts the
 * queue at [gui_main_struct+0x30]. The write index lives at
 * [gui_main_struct+0x28] and wraps at 0x401. So sampling that index from an
 * already-running task reveals every GUI request Canon makes - read only,
 * nothing is consumed, no task is replaced, and Canon's own handler still gets
 * its event.
 *
 * Called from refresh_yuv_from_rgb_task every 50 ms. Idle time between events
 * opens a new "group", so a person pressing one button, pausing, then pressing
 * another produces groups that can be told apart in a log that has no
 * timestamps.
 */
#define GUI_RING_BASE     0x001C7F0u
#define GUI_RING_ENTRIES  0x401

void bringup_gui_event_sniff(void)
{
    static int started, logged, group;
    static unsigned int last;
    static int idle;
    static unsigned int heartbeat;
#ifndef CONFIG_BRINGUP_GUI_EVENT_QUIET
    static unsigned int seq;
#endif

    volatile unsigned int *g = (volatile unsigned int *) 0x4B80;
    unsigned int idx = g[0x28 / 4] % GUI_RING_ENTRIES;

    /* Step 49: only once the body has settled.  Canon generates GUI traffic
     * throughout boot, and that would use up the log budget before anybody has
     * pressed a key.  Keep following the index meanwhile, so the first logged
     * group is a real press and not a backlog. */
    extern volatile int ml_alive_ticks;
    if (ml_alive_ticks < 4)
    {
        last = idx;
        return;
    }

    if (!started)
    {
        started = 1;
        last = idx;
        boot_log_hex("PG ring idx", idx);
        boot_log_hex("PG ring base word", *(volatile unsigned int *) GUI_RING_BASE);
        boot_log_hex("PG queue   ", g[0x30 / 4]);

#ifdef CONFIG_BRINGUP_KEY_SHOW
        {
            extern void bringup_key_box_init(void);
            bringup_key_box_init();
        }
#endif

#ifdef CONFIG_BRINGUP_GUI_STRUCT_SCAN
        {
            extern void bringup_gui_struct_scan(void);
            bringup_gui_struct_scan();
        }
#endif

        /* Keep the queue's own words as well.  If buttons turn out not to travel
         * through the ring above, they are still posted into this queue, and its
         * head/tail counters are enough to peek without consuming anything. */
        volatile unsigned int *mq = (volatile unsigned int *) g[0x30 / 4];
        if ((unsigned int) mq > 0x1000 && (unsigned int) mq < 0x400000)
        {
            for (int i = 0; i < 8; i++)
                boot_log_hex("PG mq     ", mq[i]);
        }
        return;
    }

    if (idx == last)
    {
        if (idle < 1000) idle++;
        return;
    }

    /* A new run of events.  Two seconds of quiet separates groups - but quiet
     * has to mean "no real event", because the heartbeat keeps the index moving
     * and would otherwise reset the timer forever. */
    unsigned int n = (idx + GUI_RING_ENTRIES - last) % GUI_RING_ENTRIES;
    if (n > 64) n = 64;        /* bounded walk; the index moves a few per 50 ms */

    /* 0xFE12B188 stores the entry under the OLD index and only then increments
     * [gui_main_struct+0x28] (add.w r1, r0, r6, lsl #4 with r6 = the index it
     * read first).  So the slots that were written since the last sample are
     * last .. idx-1, not last+1 .. idx - reading the latter returns the next,
     * still empty slot, which is exactly how the first attempt came back all
     * zeros. */
    int real = 0;
    for (unsigned int k = 0; k < n && logged < 300; k++)
    {
        unsigned int e = (last + k) % GUI_RING_ENTRIES;
        volatile unsigned int *p =
            (volatile unsigned int *) (GUI_RING_BASE + e * 16);

        /* Step 52: only buttons (type 0) and the rare GUI state change (type 1).
         * Everything else here is noise that rotates the log out from under the
         * measurement: type 2 is the heartbeat and the GUI notifications, type 4
         * is a property-change notice fired in bursts of eight.  The previous
         * run wrote ~17 KB through an 8 KB ring, so the first half of the good
         * data was overwritten before it could be read - which is why the counts
         * that were supposed to identify the keys did not add up. */
        if (p[0] == 2 || p[0] == 4)
        {
            heartbeat++;
            continue;
        }

        if (!real)
        {
            if (idle > 40 || group == 0)
            {
                group++;
                boot_log_hex("PG group  ", (unsigned int) group);
                boot_log_hex("PG idx    ", idx);
                boot_log_hex("PG hb sum ", heartbeat); /* proves the filter works */
            }
            real = 1;
        }

#ifndef CONFIG_BRINGUP_GUI_EVENT_QUIET
        /* Step 58: the codes are measured and recorded, so the per-event trace
         * is off - it costs six log lines per press and rotates the ring, which
         * is how the first half of two earlier runs disappeared before it could
         * be read.  What remains in the log is what this step needs: the
         * allocator's answers and the pointer scan. */
        boot_log_hex("PG n      ", (unsigned int) ++seq);
        boot_log_hex("PG t      ", (unsigned int) ml_alive_ticks); /* 500 ms units */
        boot_log_hex("PG type   ", p[0]);
        boot_log_hex("PG param  ", p[1]);
        boot_log_hex("PG arg    ", p[2]);
        boot_log_hex("PG obj    ", p[3]);
#endif
        logged++;

#ifdef CONFIG_BRINGUP_KEY_SHOW
        /* Step 53: show it.  Reading the code off the screen is the only
         * identification method that cannot be wrong - no counting, no
         * inference from order, and it also answers "did this key reach the
         * ring at all", because the counter in the box moves for every event. */
        if (p[0] == 0)
        {
            extern void bringup_key_show(unsigned int, unsigned int, unsigned int);
            bringup_key_show(p[1], p[2], p[3]);
        }
#endif

#ifdef CONFIG_BRINGUP_MENU_DEMO
        /* Step 55: the same events, now driving something.  MENU opens the
         * panel, Q or MENU closes it, any other key updates the readout. */
        if (p[0] == 0)
        {
            extern int bringup_menu_demo_key(unsigned int);
            bringup_menu_demo_key(p[1]);
        }
#endif
    }

    if (real) idle = 0;
    else if (idle < 1000) idle++;

    last = idx;
}
#endif

#ifdef CONFIG_BRINGUP_GUI_STRUCT_SCAN
/* Step 58, groundwork for taking MENU away from Canon.
 *
 * Right now the ring is only sampled, so every press reaches Canon as well:
 * MENU opens Canon's menu underneath ours, and Canon repaints over our screen
 * whenever it feels like it.  That is the "both sides are driving" the screen
 * shows.  ML's normal answer is to replace Canon's GUI task, which is where
 * step 20 died - the dispatch table it needs is a 5D4 address.
 *
 * A lighter way in is a single word: if the GUI loop calls through a function
 * pointer stored in gui_main_struct, replacing that word redirects every event
 * without understanding anything else - data, not code.  This scan lists the
 * words in the first 0x100 bytes that point into ROM, which is where such a
 * pointer would be.  Nothing is written.
 */
void bringup_gui_struct_scan(void)
{
    volatile unsigned int *g = (volatile unsigned int *) 0x4B80;
    static char lbl[8];
    static const char hx[] = "0123456789ABCDEF";
    int found = 0;

    for (int i = 0; i < 0x40; i++)
    {
        unsigned int v = g[i];
        if (v < 0xFE000000u || v >= 0xFEF00000u) continue;

        lbl[0] = 'P';
        lbl[1] = '8';
        lbl[2] = '+';
        lbl[3] = hx[(i >> 4) & 0xF];
        lbl[4] = hx[i & 0xF];
        lbl[5] = ' ';
        lbl[6] = '\0';
        boot_log_hex(lbl, v);
        found++;
    }

    boot_log_hex("P8 count  ", (unsigned int) found);
    boot_log_hex("P8 queue  ", g[0x30 / 4]);
}
#endif
