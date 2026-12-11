/** \file
 * Common startup code (for all models).
 *
 * !!!!!! FOR NEW PORTS, READ PROPERTY.C FIRST !!!!!!
 * OTHERWISE YOU CAN CAUSE PERMANENT CAMERA DAMAGE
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

#include "dryos.h"
#include "dryos_rpc.h"
#include "config.h"
#include "version.h"
#include "bmp.h"
#include "menu.h"
#include "property.h"
#include "consts.h"
#include "tskmon.h"
#include "rom_values.h"

#include "boot-hack.h"
#include "ml-cbr.h"
#include "backtrace.h"
#include "ml-hooks.h"

/* Card-LED bring-up probes.  NOTE: boot_led.h currently hardcodes the 5DS
 * lamp register (0xD20B089C); the marks below are porting scaffolding for
 * that camera only and must be removed or parameterised before upstreaming. */
#include "boot_led.h"

extern int uart_printf(const char * fmt, ...);

extern void platform_post_init();

#if defined(FEATURE_GPS_TWEAKS)
#include "gps.h"
#endif

#if defined(CONFIG_HELLO_WORLD)
#include "fw-signature.h"
#endif

#if defined(CONFIG_MMU_REMAP)
#include "patch.h"
#endif

static int _hold_your_horses = 1; // 0 after config is read
int ml_started = 0; // 1 after ML is fully loaded
int ml_gui_initialized = 0; // 1 after gui_main_task is started 
/* Step 49: 5-second ticks since ML took over, read by the GUI event sniffer. */
volatile int ml_alive_ticks = 0;
struct task *first_task = 0; // first item in the array of task structs

/**
 * Called by DryOS when it is dispatching (or creating?)
 * a new task.
 */
/* Step 62: "is this task being dispatched for the first time" used to be
 * answered by comparing context->pc with task_trampoline.  That symbol is
 * declared in stubs.S as 0x80001724 with the comment "5D4.133, placeholder",
 * so on this body the comparison never held and the function returned on every
 * task switch.  A one-slot cache answers the same question without that
 * address. */
static struct task *tdh_last_task;

/* Step 66: the hook layer.
 *
 * The port has exactly one working seam - the scheduler - and until now it
 * used it for one thing: replacing the GUI task.  Everything else that has to
 * happen "when Canon does something" was guessed instead of observed.  Three
 * jobs are added here, all of them memory-only because this function runs
 * inside the scheduler and must never block:
 *
 *   census   every distinct task Canon (or ML) starts, with its entry point,
 *            task id, priority and its own name string.  This is what names
 *            LiveView's task, the EDMAC helpers, the JPEG writers - the things
 *            a hook would otherwise have to be written against a guessed
 *            address for.  Reading t->name is a string copy into our own RAM.
 *
 *   hooks    a table of named replacements, applied by task *name* rather than
 *            by address.  The address spelling is the thing that has bitten
 *            this port twice (0xFE12B1F0 vs 0xFE12B1F1), and a name cannot
 *            drift.  The GUI entry is the fallback for exactly that case; any
 *            further hook is one line in ml_named_hooks[].
 *
 *   counters one word per hook so the card log says which seam actually fired.
 *            "registered and matched nothing" is the failure this port kept
 *            hitting, and a zero counter is a direct observation of it.
 *
 * The dump is written by ML's own task (tdh_dump), never from here: boot_log()
 * touches the card and a blocking SD transaction in the scheduler is one of
 * the two ways this hook hung the body before.
 */
#define TDH_MAX   48
#define TDH_NAME  20

struct tdh_task
{
    uint32_t entry;
    uint32_t id;
    uint32_t prio;
    char     name[TDH_NAME];
};

void boot_log_hex(const char *label, unsigned int v);
void boot_log(const char *msg);
void boot_log_pair(const char *prefix, const char *suffix);

static volatile struct tdh_task tdh_tasks[TDH_MAX];
static volatile int tdh_tasks_n;
static volatile uint32_t tdh_switches;

/* One counter per hook.  The labels are what appears in the card log. */
static volatile uint32_t ml_hook_count[HK_N];
static const char * const ml_hook_label[HK_N] =
{
    "H switch", "H newtask", "H ovr", "H named",
    "H gui", "H key", "H prop", "H lv",
};

void ml_hook_hit(int id)
{
    if (id >= 0 && id < HK_N) ml_hook_count[id]++;
}

unsigned int ml_hook_get(int id)
{
    return (id >= 0 && id < HK_N) ? ml_hook_count[id] : 0;
}

int ml_hook_task_count(void) { return tdh_tasks_n; }
uint32_t ml_hook_task_switches(void) { return tdh_switches; }

const char *ml_hook_task_name(int i)
{
    if (i < 0 || i >= tdh_tasks_n) return "?";
    return (const char *) (uintptr_t) tdh_tasks[i].name;
}

uint32_t ml_hook_task_entry(int i)
{
    return (i >= 0 && i < tdh_tasks_n) ? tdh_tasks[i].entry : 0;
}

static int tdh_str_plausible(const char *s)
{
    uint32_t v = (uint32_t) s;
    if (v >= 0x00001000u && v < 0x60000000u) return 1;   /* RAM / stolen mem */
    if (v >= 0xFE000000u && v < 0xFF000000u) return 1;   /* ROM strings */
    return 0;
}

static void tdh_copy_name(volatile char *dst, const char *src)
{
    int i = 0;

    if (tdh_str_plausible(src))
    {
        while (i < TDH_NAME - 1 && src[i])
        {
            dst[i] = src[i];
            i++;
        }
    }
    else
    {
        dst[i++] = '?';
    }
    dst[i] = '\0';
}

/* Step 66: hooks keyed by task name.  Compared after the address table has
 * had its chance, so an entry here only ever acts as a fallback. */
struct ml_named_hook
{
    const char *name;
    thunk       replacement;
};

extern void ml_gui_main_task(void);

static const struct ml_named_hook ml_named_hooks[] =
{
    /* The one override ML cannot do without: without it MENU opens Canon's
     * menu and every press goes to Canon.  Guarded by the address table
     * already, and this is what saves the port if the Thumb bit ever differs
     * again. */
    { "GuiMainTask", (thunk) ml_gui_main_task },
};

/* Add the task if its entry point is new.  Called on task switches only, i.e.
 * a few hundred times a second at most, and the loop is over at most 48
 * entries compared as 32-bit words. */
static void tdh_census(struct task *t)
{
    uint32_t entry = (uint32_t) t->entry;

    for (int i = 0; i < tdh_tasks_n; i++)
        if (tdh_tasks[i].entry == entry) return;

    /* A task whose entry this port has already replaced comes back with our
     * own address in that field, so it would be counted a second time under a
     * different key.  Nothing to learn from that row. */
    for (unsigned k = 0; k < sizeof(ml_named_hooks) / sizeof(*ml_named_hooks); k++)
        if (entry == (uint32_t) ml_named_hooks[k].replacement) return;

    if (tdh_tasks_n >= TDH_MAX) return;

    int i = tdh_tasks_n;
    tdh_tasks[i].entry = entry;
    tdh_tasks[i].id    = t->taskId;
    tdh_tasks[i].prio  = t->run_prio;
    tdh_copy_name(tdh_tasks[i].name, t->name);
    tdh_tasks_n = i + 1;
    ml_hook_hit(HK_NEWTASK);
}

static int tdh_name_is(const char *a, const char *b)
{
    if (!tdh_str_plausible(a) || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return (*a == '\0' && *b == '\0');
}

static void tdh_dump(void)
{
    boot_log_hex("K seen  ", tdh_switches);
    boot_log_hex("K tasks ", (unsigned int) tdh_tasks_n);

    for (int i = 0; i < tdh_tasks_n && i < TDH_MAX; i++)
    {
        char tmp[64];
        int n = 0;
        static const char hx[] = "0123456789ABCDEF";

        tmp[n++] = 'K'; tmp[n++] = ' '; tmp[n++] = 't'; tmp[n++] = ' ';
        for (int k = 0; k < TDH_NAME - 1 && tdh_tasks[i].name[k]; k++)
            tmp[n++] = tdh_tasks[i].name[k];
        tmp[n++] = ' ';
        tmp[n++] = 'i'; tmp[n++] = 'd'; tmp[n++] = ' ';
        for (int s = 28; s >= 0; s -= 4) tmp[n++] = hx[(tdh_tasks[i].id >> s) & 0xF];
        tmp[n++] = ' ';
        for (int s = 28; s >= 0; s -= 4) tmp[n++] = hx[(tdh_tasks[i].entry >> s) & 0xF];
        tmp[n] = '\0';
        boot_log(tmp);
    }
}

/* Called from the parked init task: write the counter block when it moved. */
void bringup_hooks_dump(void)
{
    static uint32_t seen[HK_N];
    int changed = 0;

    for (int i = 0; i < HK_N; i++)
    {
        if (ml_hook_count[i] != seen[i])
        {
            seen[i] = ml_hook_count[i];
            changed = 1;
        }
    }
    if (!changed) return;

    for (int i = 0; i < HK_N; i++)
        boot_log_hex(ml_hook_label[i], ml_hook_count[i]);
}


static void
my_task_dispatch_hook(
        struct context **p_context_old,    /* on new DryOS (6D+), this argument is different (small number, unknown meaning) */
        struct task *prev_task_unused,     /* only present on new DryOS */
        struct task *next_task_new         /* only present on new DryOS; old versions use HIJACK_TASK_ADDR */
)
{
    struct task * next_task = 
        #ifdef CONFIG_NEW_DRYOS_TASK_HOOKS
        next_task_new;
        #else
        *(struct task **)(HIJACK_TASK_ADDR);
        #endif

/* very verbose; disabled by default */
#undef DEBUG_TASK_HOOK
#ifdef DEBUG_TASK_HOOK
#ifdef CONFIG_NEW_DRYOS_TASK_HOOKS
    /* new DryOS */
    qprintf("[****] task_hook(%x) %x(%s) -> %x(%s), from %x\n",
        p_context_old,
        prev_task_unused, prev_task_unused ? prev_task_unused->name : "??",
        next_task, next_task ? next_task->name : "??",
        read_lr()
    );
#else
    /* old DryOS */
    qprintf("[****] task_hook(%x) -> %x(%s), from %x\n",
        p_context_old,
        next_task, next_task ? next_task->name : "??",
        read_lr()
    );
#endif  /* CONFIG_NEW_DRYOS_TASK_HOOKS */
#endif  /* DEBUG_TASK_HOOK */

    if (!next_task)
        return;

#ifdef CONFIG_TSKMON
    tskmon_task_dispatch(next_task);
#endif

    /* Step 66: the census runs before any of the gates below, because its
     * whole point is to see the tasks the gates deliberately ignore.  Two
     * compares per switch, and a table walk only when a new task appears. */
    ml_hook_hit(HK_SWITCH);

    if (next_task != tdh_last_task)
    {
        tdh_last_task = next_task;
        tdh_census(next_task);
    }

    /* Step 62: no context is read here any more.
     *
     * The only thing context was needed for was context->pc, and that gate is
     * gone.  Keeping "if (!context) return" would leave a second, equally
     * invisible way for this function to do nothing - and on a body where the
     * context layout is inherited from the 5D4, that is not a risk worth
     * carrying. */

    if (ml_started)
    {
        /* Step 61: one override has to survive this flag.
         *
         * my_big_init_task() finishes and sets ml_started before Canon creates
         * its GUI task, so the GUI takeover - the only one ML actually needs -
         * was being blocked by this guard: registered, matched nothing, and the
         * body went on using Canon's own menu, with no log line to say why.
         *
         * Patching the dispatch table instead does not work here.  This is a
         * DIGIC 6 body, where only RAM can be patched (patch_d6.c), so writing
         * 0xFE743808 is silently dropped; and in any case gui_main_task copies
         * that table onto its own stack in its first two instructions, so there
         * is nothing outside the task left to intercept.
         *
         * Letting this one address through is therefore the whole fix.  It
         * cannot match anything but the GUI task: the address is a single known
         * handler, compared with the Thumb bit masked off. */
        thunk late_entry = (thunk) next_task->entry;
        if (((uintptr_t) late_entry & ~(uintptr_t)1) != 0xFE12B1F0u)
            return;
    }

    /* Step 62: the trampoline gate, and why it is gone.
     *
     * task_trampoline is declared in stubs.S as 0x80001724, commented
     * "5D4.133, placeholder".  On this body context->pc is never that value,
     * so every call returned right here: the override table below was never
     * searched, the card log never carried a single "T saw" line, and both
     * attempts at taking the GUI task over were dead before they started.
     *
     * The gate is not needed for correctness.  A task's entry point is only
     * read when the task begins, so replacing it while the task is already
     * running is harmless and idempotent - it takes effect on a restart, which
     * is exactly when it should. */
    thunk entry = (thunk) next_task->entry;

    /* Step 62: no qprintf either.  This runs on every context switch and the
     * old version printed a line per switch on the UART. */

    // Search the task_mappings array for a matching entry point
    extern struct task_mapping _task_overrides_start[];
    extern struct task_mapping _task_overrides_end[];
    struct task_mapping *mapping = _task_overrides_start;

    for( ; mapping < _task_overrides_end ; mapping++ )
    {
#if defined(POSITION_INDEPENDENT)
        mapping->replacement = PIC_RESOLVE(mapping->replacement);
#endif
        uintptr_t orig_code = (uintptr_t) mapping->orig;
        uintptr_t new_code  = (uintptr_t) entry;

        /* Step 59: a Thumb function has two representations, with and without
         * the low bit, and the two sides here do not agree on which one to
         * store: THUMB_FN() defines gui_main_task as 0xFE12B1F1, while the
         * entry Canon writes into its task creator may be 0xFE12B1F0.  A
         * strict comparison therefore never matches.  Comparing the code
         * addresses matches either spelling and cannot match the wrong task,
         * because the address is the identity. */
        if( (orig_code & ~(uintptr_t)1) != (new_code & ~(uintptr_t)1) )
            continue;

        next_task->entry = mapping->replacement;
        ml_hook_hit(HK_OVERRIDE);
        return;
    }

    /* Step 66: the address table found nothing, so ask the task's own name.
     * Same comparison rule as above - the entry point identifies the task, and
     * a name cannot pick up a stray Thumb bit.  Only a handful of names are in
     * this table, so the cost of the string compare is bounded. */
    for (unsigned k = 0; k < sizeof(ml_named_hooks) / sizeof(*ml_named_hooks); k++)
    {
        if (!tdh_name_is(next_task->name, ml_named_hooks[k].name))
            continue;

        next_task->entry = ml_named_hooks[k].replacement;
        ml_hook_hit(HK_NAMED);
        return;
    }
}

/* card log, defined further down; used by call_init_funcs() above it */
void boot_log(const char *msg);

#ifdef CONFIG_BRINGUP_INIT_SKIP
/** Is this init function named in CONFIG_BRINGUP_INIT_SKIP?
 *
 * The list is written as "|name1|name2|" and matching is exact, so "lens"
 * does not match "lens_info".  Hand-rolled on purpose: this runs before
 * anything else is trusted, and it needs no library at all.
 */
static int init_name_is_skipped(const char *name)
{
    const char *list = CONFIG_BRINGUP_INIT_SKIP;
    int n = 0;
    while (name[n])
        n++;

    for (const char *p = list; *p; p++)
    {
        if (p > list && p[-1] != '|')
            continue;

        int i = 0;
        while (i < n && p[i] == name[i])
            i++;

        if (i == n && p[n] == '|')
            return 1;
    }
    return 0;
}
#endif

/** Call all of the init functions  */
static void
call_init_funcs()
{
    extern struct task_create _init_funcs_start[];
    extern struct task_create _init_funcs_end[];
    struct task_create * init_func = _init_funcs_start;

    for( ; init_func < _init_funcs_end ; init_func++ )
    {
#if defined(POSITION_INDEPENDENT)
        init_func->entry = PIC_RESOLVE(init_func->entry);
        init_func->name = PIC_RESOLVE(init_func->name);
#endif
#ifdef CONFIG_BRINGUP_INIT_SKIP
        /* Bisect by name: the log records "07skip" plus the name it skipped,
         * so every boot states exactly which inits did not run. */
        if (init_name_is_skipped(init_func->name))
        {
            boot_log("07skip");
            boot_log(init_func->name);
            continue;
        }
#endif
        /* Name first, "07ok" after it returns.  A name without a following
         * 07ok means that init func (or the DebugMsg below) is the crasher. */
        boot_log(init_func->name);
        DebugMsg( DM_MAGIC, 3,
            "Calling init_func %s (%x)",
            init_func->name,
            (uint32_t) init_func->entry
        );
        thunk entry = (thunk) init_func->entry;
        entry();
        boot_log("07ok");
    }
}

static void nop( void ) { }
void menu_init( void ) __attribute__((weak,alias("nop")));
void debug_init( void ) __attribute__((weak,alias("nop")));

static int magic_off = 0; // Set to 1 to disable ML
static int magic_off_request = 0;

int magic_is_off() 
{
    return magic_off; 
}

void _disable_ml_startup() {
    magic_off_request = 1;
}

#if defined(CONFIG_AUTOBACKUP_ROM)

#define BACKUP_BLOCKSIZE 0x00100000

static void backup_region(char *file, uint32_t base, uint32_t length)
{
    FILE *handle = NULL;
    uint32_t size = 0;
    uint32_t pos = 0;

    if (base == 0 || length == 0)
        return;

    /* already backed up that region? */
    if((FIO_GetFileSize( file, &size ) == 0) && (size == length) )
    {
        return;
    }
    
    /* no, create file and store data */

    void* buf = malloc(BACKUP_BLOCKSIZE);
    if (!buf) return;

    handle = FIO_CreateFile(file);
    if (handle)
    {
      while(pos < length)
      {
         uint32_t blocksize = BACKUP_BLOCKSIZE;
        
          if(length - pos < blocksize)
          {
              blocksize = length - pos;
          }
          
          /* copy to RAM before saving, because ROM is slow and may interfere with LiveView */
          memcpy(buf, &((uint8_t*)base)[pos], blocksize);
          
          FIO_WriteFile(handle, buf, blocksize);
          pos += blocksize;
      }
      FIO_CloseFile(handle);
    }
    
    free(buf);
}

static void backup_rom_task()
{
    backup_region("ML/LOGS/ROM1.BIN", ROM1_ADDR, ROM1_SIZE);
    backup_region("ML/LOGS/ROM0.BIN", ROM0_ADDR, ROM0_SIZE);
}
#endif

#ifdef CONFIG_HELLO_WORLD

static void draw_test_pattern(int colour)
{
    uint8_t *b = bmp_vram();

    // draw a rectangle on the exact visible border
    for (int y=0; y < 480; y++)
    {
        bmp_putpixel_fast(b, 0, y, colour);
        bmp_putpixel_fast(b, 719, y, colour);
    }
    for (int x=0; x < 720; x++)
    {
        bmp_putpixel_fast(b, x, 0, colour);
        bmp_putpixel_fast(b, x, 479, colour);
    }
}

#ifdef FEATURE_VRAM_RGBA

/** kitor: This aint pretty, but we selectively call bmp init functions
 *  and run required tasks. Other solution would be to have function in bmp.c
 *  to break static scope.
 *
 * We should be safe to run them as:
 * - we are already past _mem_init()
 * - if this code runs, we successfully started ml_init task */
static void init_bmp_indexed()
{
    //first call bmp_init
    extern struct task_create _init_funcs_start[];
    extern struct task_create _init_funcs_end[];
    struct task_create * init_func = _init_funcs_start;

    for( ; init_func < _init_funcs_end ; init_func++ )
    {
        if(strcmp(init_func->name, "bmp_init") == 0)
        {
            thunk entry = (thunk) init_func->entry;
            entry();
            break;
        }
    }

    //then start redraw_task
    extern struct task_create _tasks_start[];
    extern struct task_create _tasks_end[];
    struct task_create * task = _tasks_start;

    for( ; task < _tasks_end ; task++ )
    {
        if(strcmp(task->name, "redraw_task") == 0)
        {
            task_create(
                task->name,
                task->priority,
                task->stack_size,
                task->entry,
                task->arg
            );
            break;
        }
    }
}
#endif

static void hello_world()
{
    int sig = compute_signature((uint32_t*)SIG_START, 0x10000);

    #ifdef FEATURE_VRAM_RGBA
    //kitor: see comment on init_bmp_indexed() above
    init_bmp_indexed();
    #endif

    // wait for GUI to be up
    //kitor: we already did it once in boot_post_init_task() ?!
    while (!bmp_vram_raw())
        msleep(100);

    //DryosDebugMsg(0, 15, "==== HELLO WORLD ====");
    int colour = 4;
    while(1)
    {
        bmp_printf(FONT_LARGE, 140, 50, "Hello, World!");
        bmp_printf(FONT_LARGE, 140, 400, "firmware signature = 0x%x", sig);

        if (colour == 15)
            colour = 4;
        else
            colour++;
        //DryosDebugMsg(0, 15, "display mode: %d", display_output_mode);
        DryosDebugMsg(0, 15, "colour: %d", colour);
        draw_test_pattern(colour);

        ml_refresh_display_needed = 1;
        msleep(200);
        //info_led_blink(1, 500, 500);
    }
}
#endif

#ifdef CONFIG_DUMPER_BOOTFLAG
static void dumper_bootflag()
{
    msleep(5000);
    SetGUIRequestMode(GUIMODE_PLAY);
    msleep(1000);
    bmp_fill(COLOR_BLACK, 0, 0, 720, 480);
    bmp_printf(FONT_LARGE, 50, 100, "Please wait...");
    msleep(2000);

    if (CURRENT_GUI_MODE != GUIMODE_PLAY)
    {
        bmp_printf(FONT_LARGE, 50, 150, "Hudson, we have a problem!");
        return;
    }
    
    /* this requires CONFIG_AUTOBACKUP_ROM */
    bmp_printf(FONT_LARGE, 50, 150, "ROM Backup...");
    backup_rom_task();

    // do not try to enable bootflag in LiveView, or during sensor cleaning (it will fail while writing to ROM)
    // no check is done here, other than a large delay and doing this while in Canon menu
    // todo: check whether the issue is still present with interrupts disabled
    bmp_printf(FONT_LARGE, 50, 200, "EnableBootDisk...");
    uint32_t old = cli();
    call("EnableBootDisk");
    sei(old);

    bmp_printf(FONT_LARGE, 50, 250, ":)");
}
#endif

static void led_fade(int arg1, void * on)
{
    /* emulate a fade-out PWM using a HPTimer */
    static int k = 16000;
    if (k > 0)
    {
        if (on)
            _card_led_on();
        else
            _card_led_off();
        int next_delay = (on ? k : 16000 - k);   /* cycle: 16000 us => 62.5 Hz */
        SetHPTimerNextTick(arg1, next_delay, led_fade, led_fade, (void *) !on);
        k -= MAX(16, k/32);  /* adjust fading speed and shape here */
    }
}

/* ---------------------------------------------------------------------------
 * BOOTLOG.TXT - ground truth on the card.
 *
 * The card lamp has taken this port as far as it can.  It is the same lamp
 * Canon drives for card access AND for its own error indication, so a count of
 * blinks now costs more than it explains ("one long blink, then a couple of
 * very fast ones, then Err 70" cannot be resolved into a line of code).
 *
 * A file does not have that problem: it is written by us, it carries text, and
 * it survives whatever kills the boot.  The whole log is kept in RAM and
 * rewritten in full at every stage, so the last complete write always reflects
 * the last stage reached - no append semantics, no buffering, nothing left in
 * a flushed-out cache when the camera dies.
 *
 * Written to the card root rather than ML/ because this card has no ML
 * directory yet, and FIO_CreateFile cannot create a missing parent.
 * ------------------------------------------------------------------------- */
/* 8 KiB, not 32: see features.h step 21.  Every byte of this buffer is stolen
 * from Canon's user pool (ml_reserved_mem = _bss_end - user_mem_start), and on
 * this body the pool has no headroom - a 24 KiB bigger buffer turned "boots and
 * shoots" into Err 70.  The log truncates its front and keeps the tail; that is
 * the right trade when the alternative is no usable camera. */
#define BOOT_LOG_CAP 16384

/* Filled in by boot-d678.c from Canon's cstart struct, long before FIO exists.
 * Reported from the card log so we can see how many task slots DryOS actually
 * has - the 17 tasks ML adds get IDs 106..119 and then 2, 5, 19, which reads
 * like a table already at its ceiling. */
uint32_t ml_dryos_task_max;
uint32_t ml_dryos_prio_max;
uint32_t ml_dryos_user_start;
uint32_t ml_dryos_user_len;
uint32_t ml_boot_text_start;
uint32_t ml_boot_bss_end;
uint32_t ml_dryos_objs_start;
uint32_t ml_dryos_objs_end;

#ifdef CONFIG_5DS
/* Step 86: FEATURE_SHOW_TASKS declares `extern unsigned int task_max;` and
 * expects it to be a stub pointing at Canon's task-table size in RAM, the way
 * 5D3.113/stubs.S has NSTUB(0x25114, task_max).  This port has no such address:
 * the value is not a fixed global on DIGIC 6, it is a field of the cstart
 * struct that boot-d678.c receives in r0, which is why nothing here ever
 * needed the symbol until the task list menu was compiled.
 *
 * Rather than guess a RAM address, publish the measured field: boot-d678.c
 * copies it out of that struct below, before any ML task exists, so by the
 * time tasks.c reads it the number is Canon's own.  Definition lives here so
 * the symbol exists exactly once in the 5DS link; other platforms keep their
 * stubs. */
uint32_t task_max;
#endif

static char boot_log_buf[BOOT_LOG_CAP];
static int  boot_log_len;

/* Zero until the deferral experiment below decides the card is safe to talk
 * to.  While it is zero boot_log() only appends to the RAM buffer, so the boot
 * performs no card I/O at all before the chosen moment. */
int boot_log_flush_enabled;

/* Step 135: when the card I/O stops.
 *
 * "越到后边越卡" is a statement about a session, not about a frame: the
 * overlay's own cost per pass is flat (the 23:xx card's 21 five-second windows
 * run 3.4-4.4 s of draw each, with no trend), so the growth has to be in
 * something that only happens over time.  The only such thing in this build was
 * this log: a whole-buffer rewrite to B2.TXT every 250 ms, growing from 1 KB to
 * 16 KB, plus a 2 KB OVL.TXT every ten seconds - forever.
 *
 * A boot log's job is over once the body is up.  Forty-five seconds is eight
 * times the longest boot this port has ever measured, and after it the RAM ring
 * keeps recording for anyone who asks for a dump later; nothing is written to
 * the card on a timer any more. */
uint32_t boot_log_flush_until;

/* Write the accumulated log to one file.  Separate name from the caller so the
 * same bytes can be mirrored - the card turned up completely empty once, which
 * could mean either "the write never happened" or "this file's directory entry
 * was lost", and two names tell those apart. */
static void boot_log_flush_to(const char *name)
{
    /* Remove every existing directory entry with this name before creating it.
     *
     * On this port FIO_CreateFile on a name that already exists does not
     * truncate: it ADDS a second directory entry.  After the last few boots
     * the card root held four files all called B2.TXT, of lengths 7040, 7025,
     * 7025 and 7025 - and an open then reads whichever twin the FAT driver
     * returns, so a boot that wrote 7 KB could be read back as an older one,
     * or as nothing at all ("this boot produced no log").  A delete only
     * unlinks one entry at a time, hence the loop; the first failure means
     * there is nothing left to remove. */
    for (int i = 0; i < 8; i++)
    {
        if (FIO_RemoveFile(name) != 0) break;
    }

    FILE *f = FIO_CreateFile(name);
    if (!f) return;

    /* Step 135: the tail, not the whole ring.
     *
     * This used to write all `boot_log_len` bytes, and `boot_log_len` only ever
     * grows until the ring truncates at 16384 - so the first flush of a session
     * moved ~1 KB and every flush after the first minute moved 14 KB.  That is
     * the one quantity in the whole overlay path that grows with time, and it
     * lands on a card whose write latency is measured in hundreds of
     * milliseconds.  "越到后边越卡" is this line.
     *
     * The tail is what a boot log is for: the last thing that happened before
     * the camera died.  Three kilobytes is ~40 lines, which is more than the
     * distance between any two stages. */
    #define BOOT_LOG_TAIL 3072
    int n = boot_log_len;
    int start = 0;
    if (n > BOOT_LOG_TAIL) start = n - BOOT_LOG_TAIL;
    FIO_WriteFile(f, boot_log_buf + start, n - start);
    FIO_CloseFile(f);
}

/* Non-static: fio-ml.c uses it to report card probing results. */
void boot_log(const char *msg)
{
    /* Guard against re-entry: the write path goes through FIO, which may in
     * turn allocate, and some of our probes run close to malloc.
     *
     * The flag is taken BEFORE anything else touches the buffer.  It used to
     * be tested here and set only much further down, just before the memcpy,
     * with strlen and the buffer-shift in between.  While the boot was single
     * threaded that window never mattered.  Once our tasks started running it
     * did: a preemption inside the window let a second task past the test, and
     * both appended at the same index.  That is why the card log filled up
     * with orphan half-lines ("0T end:" with no name behind it) and why 16 of
     * the 17 task names never appeared at all. */
    static volatile int in_log;
    int n;

    if (in_log)
    {
        /* Someone else is inside the write.  Dropping the line is what ate
         * the task trace, so wait instead.  The spin is bounded: if the owner
         * never releases, it died inside FIO - which is itself the crash being
         * hunted - and a silent logger is the worst possible outcome, so take
         * the buffer over rather than lose the rest of the boot. */
        for (volatile int spin = 0; spin < 20000000 && in_log; spin++)
            ;
    }
    in_log = 1;
    n = strlen(msg);

    /* The last line is the one that matters: it names the stage the boot died
     * in.  The old code simply returned once the 1 KB buffer was full, which
     * made a later crash read as "the log stops at bmp_init" when in fact
     * everything after it was being thrown away.  When the buffer fills now,
     * the older half is discarded and logging continues. */
    if (boot_log_len + n + 2 > BOOT_LOG_CAP)
    {
        int keep = BOOT_LOG_CAP / 2;
        int drop = boot_log_len - keep;
        if (drop > 0)
        {
            for (int i = 0; i < keep; i++)
                boot_log_buf[i] = boot_log_buf[i + drop];
            boot_log_len = keep;
        }
        if (boot_log_len + n + 2 > BOOT_LOG_CAP)
        {
            in_log = 0;     /* early return must release the flag */
            return;
        }
    }

    memcpy(boot_log_buf + boot_log_len, msg, n);
    boot_log_len += n;
    boot_log_buf[boot_log_len++] = '\n';

    /* Flush at most every 250 ms, to one file.
     *
     * This used to flush on EVERY logged line, and to three names at once.
     * Once the property notification trace started, that meant hundreds of
     * create/write/close cycles per second landing on the card in the middle
     * of Canon's own initialisation - each one a blocking SD transaction.
     * That is a plausible way to miss Canon's timing window and get Err 70,
     * and it is also what multiplied the B2.TXT directory entries.  A quarter
     * of a second still keeps the dying moment within a few lines, and one
     * write per 250 ms cannot disturb anything. */
    if (boot_log_flush_enabled)
    {
        static uint32_t last_flush;
        uint32_t now = get_ms_clock();
        /* Step 135: and it stops.  See boot_log_flush_until. */
        if (boot_log_flush_until && (int32_t)(now - boot_log_flush_until) > 0)
        {
            boot_log_flush_enabled = 0;
            in_log = 0;             /* must release: the spin above waits on it */
            return;
        }
        if (now - last_flush >= 250)
        {
            last_flush = now;
            boot_log_flush_to("B2.TXT");
        }
    }
    in_log = 0;
}

/* Same as boot_log, but appends a 32-bit value in hex: "label=0x1234ABCD".
 * Used to inspect allocator return values during the port. */
void boot_log_hex(const char *label, unsigned int v)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[72];
    int i = 0;

    while (*label && i < 56)
        tmp[i++] = *label++;
    tmp[i++] = '=';
    tmp[i++] = '0';
    tmp[i++] = 'x';
    for (int s = 28; s >= 0; s -= 4)
        tmp[i++] = hx[(v >> s) & 0xF];
    tmp[i] = '\0';

    boot_log(tmp);
}

/* Step 70: overlay draw diagnostic.
 *
 * The overlay pipeline's gate verdicts are the one thing B2.TXT cannot tell
 * us: that file is an 8 KB ring which the park dump overwrites every few
 * seconds, so any boot-time line about livev_hiprio_task or zebra_should_run()
 * is gone before the user can pull the card.  This writes a SEPARATE file that
 * nothing else touches, once per park tick, from the parked task (never from a
 * scheduler hook).  One hardware run then says exactly which gate is shut. */
#ifdef CONFIG_BRINGUP_LV_OVERLAYS
static void ovl_dump(void)
{
    extern void bringup_overlay_gates(uint32_t *g);
    uint32_t g[90];
    bringup_overlay_gates(g);

    /* Step 74 logged the LV frame addresses and the luma gate inputs.
     * Step 75 adds 12 more: the BMP->LV transform / frame geometry that makes
     * the histogram sample the right pixels, plus a numeric self-check of the
     * histogram itself (darkest bin, brightest bin, peak bin, total pixels).
     * On a pure black frame hist_bin0 should dominate and peak=0; on a pure
     * white frame hist_bin127 should dominate and peak=127.  That is the
     * numeric counterpart of Canon's "peak at the far left / far right". */
    /* Step 93 adds the six counters that sit between "the gate said yes" and
     * "draw_zebra_and_focus() was called" - the stretch the 2026-12-07 card
     * narrowed the zebra bug down to. */
    static const char *name[90] = {
        "global_draw", "zebra_draw", "lv", "lv_paused",
        "lv_disp_mode", "gui_state", "gui_mode", "display_on",
        "bmp_is_on", "job_ready", "LVApp_dialog", "get_global_draw",
        "lv_idle", "should_run", "is_movie", "expsim",
        "idle_gdraw_off", "is_zoom_no_z", "hiprio_beat", "loprio_beat",
        "draw_call", "draw_pass", "shouldrun_hit", "reserved",
        "GD_ml_started", "GD_recording", "GD_play_mode", "GD_console",
        "GD_disp_mode0", "GD_idle_ok", "GD_disp_on", "GD_paused_ready",
        "luma_gate", "luma_official", "iso_gain", "lv_frame_raw",
        "lv_frame_disp", "vram_lv_ptr", "lcd_422_ptr", "fastrefresh_ptr",
        "bm2lv_sx", "bm2lv_sy", "bm2lv_tx", "bm2lv_ty",
        "lv_pitch", "lv_width", "lv_height", "os_ex",
        "hist_total", "hist_bin0", "hist_bin127", "hist_peak",
        "loop_iter", "reached_draw", "lv_gate", "lv_fallback",
        "mz_gate", "bvram_null", "zd_ok",
        "mirror_ptr", "mirror_null", "mirror_ok", "falsecolor",
        "peaking", "gate_false", "redraw_skip",
        "zebra_words", "zebra_buf",
        "zebra_hi", "zebra_lo", "zebra_max", "zebra_min", "zebra_cs",
        "peak_words", "peak_thr", "peak_nover", "peak_alloc", "peak_ntotal",
        "zg_total", "zg_g1", "zg_g2", "zg_g3", "zg_ran", "zg_bp0", "zg_mp0",
        "peak_gm",
        "lvp_live_a", "lvp_live_b", "zg_hi", "lv_content_h"
    };

    char line[96];
    char buf[6400];
    int len = 0;
    for (int i = 0; i < 90; i++)
    {
        int n = snprintf(line, sizeof(line), "%s = 0x%08X\n", name[i], g[i]);
        if (n < 0) n = 0;
        if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
        if (len + n >= (int)sizeof(buf) - 1) break;
        memcpy(buf + len, line, n);
        len += n;
    }
    buf[len] = '\0';

    for (int i = 0; i < 8; i++)
        if (FIO_RemoveFile("OVL.TXT") != 0) break;

    FILE *f = FIO_CreateFile("OVL.TXT");
    if (f)
    {
        FIO_WriteFile(f, buf, len);
        FIO_CloseFile(f);
    }

    /* Step 104: the key table, next to the overlay gates.  Same parked task,
     * same rule - the GUI hook only records into RAM. */
    {
        extern int bringup_keys_dump(void);
        bringup_keys_dump();
    }

    /* Step 106: the screenshot request, same task and same reason. */
    {
        extern volatile int mp_dump_request;
        extern int bringup_dump_overlay(void);
        if (mp_dump_request)
        {
            mp_dump_request = 0;
            bringup_dump_overlay();
        }
    }

    /* Step 113: and once per boot, without being asked.
     *
     * Every round so far has cost the tester a menu walk plus a card pull, and
     * half of them were spent establishing something the two PGMs would have
     * shown in one look.  So: four seconds after the display comes up, write
     * ML/OVL.PGM and ML/LUMA.PGM by itself; two seconds later write LUMA2.PGM.
     *
     * Two luma dumps are the point - if they are byte-identical the frame is
     * frozen (the pointer is wrong again), and if they differ it is live and
     * the fault is somewhere else.  One boot, one card pull, no key presses. */
    {
        extern int get_ms_clock(void);
        extern int bringup_dump_overlay(void);
        extern int bringup_dump_luma(const char *name);
        extern void bringup_force_config(void);
        static int auto_state;
        static int auto_t0;

        /* Step 130: the diagnostics were part of the slow boot.
         *
         * Step 127 made every boot write ~1.1 MB of PGMs and two reports, and
         * step 113 made the park task rewrite OVL.TXT plus the key, property
         * and hook dumps every ten seconds forever.  On a card whose read path
         * measures 0.0 MB/s that is not free, and "ML 启动速度有点慢" is the
         * bill.  Neither is needed once the question they answer has been
         * answered:
         *
         *   - the one-shot audit runs only if AUDIT2.TXT is not on the card.
         *     Delete that file (or the whole ML/AUDIT*.TXT pair) to arm it
         *     again for the next boot.
         *   - the periodic dumps stop after the first minute.  The files stay,
         *     with the numbers from the moment they matter. */
        if (auto_state == 0)
        {
            bringup_force_config();

            uint32_t asz = 0;
            if (FIO_GetFileSize("ML/AUDIT2.TXT", &asz) == 0)
                auto_state = 99;            /* already audited on an earlier boot */
            else
                auto_state = 10;
        }

        if (auto_state == 10)
        {
            /* Step 122: the gate was DISPLAY_IS_ON, and that is why none of
             * this ever ran.
             *
             * `DISPLAY_IS_ON` is `*(int *)0x58f4`, a constant copied from
             * another body.  B2.TXT has never contained the "P7 disp_on" line
             * that lvp_step() writes unconditionally, and - the decisive one -
             * it has never contained "LV pick", which lvp_pick_buffer() writes
             * here.  So this whole block has been dead code since step 114:
             * lvp_pick_buffer() never picked, lvp_pick stayed 0, and
             * get_yuv422_vram() kept handing out the CACHEABLE() alias of the
             * frame, i.e. stale bytes.
             *
             * The replacement gate is the frame pointer itself: if DispVCtrl
             * names a plausible buffer, there is something to measure.  That
             * is true whether or not 0x58f4 is right. */
            extern uint32_t lvp_frame_ptr_fresh(void);
            int now = get_ms_clock();
            if (!auto_t0) auto_t0 = now;
            if (now - auto_t0 > 4000 && lvp_frame_ptr_fresh())
            {
                /* Step 114: decide which candidate pointer is a live frame
                 * before dumping, so the dumps and the overlays that follow
                 * both use the winner.  Two reads 150 ms apart, 16 points
                 * each - a live frame moves, a frozen buffer does not. */
                extern void lvp_probe_live(void);
                extern void lvp_measure_content(void);
                extern void lvp_sync_bm2lv(void);
                extern void lvp_pick_buffer(void);
                /* Step 120: choose the LV buffer by looking at it before
                 * anything else reads it. */
                lvp_pick_buffer();
                lvp_probe_live();
                /* Step 118: how much of the frame is picture, then rebuild
                 * the transform around that measurement.  Done here because
                 * this task may sleep and the scan is 240 row reads. */
                lvp_measure_content();
                lvp_sync_bm2lv();
                bringup_dump_overlay();
                auto_state = 1;
                auto_t0 = now;
            }
        }
        else if (auto_state == 1)
        {
            int now = get_ms_clock();
            if (now - auto_t0 > 2000)
            {
                bringup_dump_luma("ML/LUMA2.PGM");
                auto_state = 2;
                auto_t0 = now;
            }
        }
        /* Step 127: a second, later audit with LiveView definitely running.
         *
         * The 4 s pass can land before Canon has started scanning out frames -
         * which is exactly how step 125's alias self-check "confirmed" two
         * empty buffers.  Eight seconds later there is a real picture, so the
         * candidate ranking is re-run and everything is dumped again.  Two
         * snapshots, one power-on, no key presses: AUDIT.TXT from the first
         * pass and AUDIT2.TXT from the second are enough to tell "wrong
         * pointer" apart from "wrong threshold" from "wrong geometry" without
         * another build. */
        else if (auto_state == 2)
        {
            extern void lvp_measure_content(void);
            extern void lvp_sync_bm2lv(void);
            extern void lvp_pick_buffer(void);
            extern int bringup_audit_dump(const char *name);
            int now = get_ms_clock();

            /* Step 128: three seconds, not six, and no pointer gate.
             *
             * The 21:55 card has AUDIT.TXT and LUMA2.PGM but no AUDIT2.TXT and
             * no LUMA3.PGM, so this state never completed - either the camera
             * was switched off inside the window or `lvp_frame_ptr_fresh()`
             * returned 0 at that instant.  A diagnostic that depends on the
             * thing it is diagnosing is not a diagnostic: drop the gate, and
             * write the report before the card dumps so a slow write cannot
             * eat it. */
            if (now - auto_t0 > 3000)
            {
                /* Step 131: retry, and say so.
                 *
                 * Three boots in a row produced AUDIT.TXT but no AUDIT2.TXT,
                 * from the same function and the same card - so the write
                 * failed silently and nobody could tell.  Log the result and
                 * try again on the next tick instead of advancing past it. */
                static int audit2_tries;
                extern int bringup_audit_dump(const char *name);
                int wrote = bringup_audit_dump("ML/AUDIT2.TXT");
                boot_log_hex("AUD2 wrote", (uint32_t) wrote);

                if (!wrote && audit2_tries < 3)
                {
                    audit2_tries++;
                    auto_t0 = now;      /* next park tick, try again */
                }
                else
                {
                    /* Step 129: ask the cache-alias question with a live frame
                     * in front of it.  See lvp_alias_probe(). */
                    extern int lvp_alias_probe(void);
                    lvp_alias_probe();

                    lvp_pick_buffer();
                    lvp_measure_content();
                    lvp_sync_bm2lv();
                    bringup_dump_overlay();
                    bringup_dump_luma("ML/LUMA3.PGM");
                    auto_state = 3;
                }
            }
        }
    }
}
#endif

/* =====================================================================
 * Step 99 - the SD card benchmark, rebuilt around how the driver actually
 * wants to be called.
 *
 * "发挥一下 5DS 真正的能力，5D3 不支持高速 SD 啊咱们支持高速 SD 卡" is still the
 * one requirement no amount of upstream porting answers: ML's own SD speed
 * test is a module (bench.mo) that calls the same FIO_* entry points this port
 * already links against, and modules do not load here yet.  So the test is
 * native.  Step 97 wrote it; step 99 fixes why it did not work.
 *
 * Step 97 reported a write speed and a read speed of exactly 0.0, and the
 * write number moved by tens of percent between runs.  Neither fault was the
 * card's.  Both were in this file, and both had the same cause: FIO_* was
 * handed a *cacheable* buffer.
 *
 *   read   src/fio-ml.c:FIO_ReadFile() treats a cacheable pointer as a bug
 *          report - it printf()s "fixme: please use fio_malloc", then
 *          ASSERT(count <= 8192) and diverts through a temporary
 *          fio_malloc().  This test read 64 KB at a time, so the assert
 *          fired; and fio_malloc() has no DMA pool on this body (step 78 hit
 *          the same wall), so it returned NULL and the read returned 0.  A
 *          failed ASSERT is not quiet here: ml_assert_handler() writes an
 *          ASSERTnn.LOG and calls console_show(), which is the wall of text
 *          that appeared over the live view.
 *
 *   write  src/fio-ml.c:FIO_WriteFile() calls sync_caches() whenever the
 *          source is cacheable - once per call.  256 calls of 64 KB meant 256
 *          full data-cache flushes, each one throwing away the BMP mirror and
 *          everything else ML had warm.  That is the jitter.
 *
 * The cure is the one upstream's own modules/bench/card_bench.c uses: pass an
 * *uncacheable* alias of the buffer.  FIO_ReadFile() then skips the whole
 * assert branch (ptr != CACHEABLE(ptr)) and FIO_WriteFile() skips
 * sync_caches(), because in both cases the driver is already pointed at
 * memory the DMA engine can read directly.  This is not a guess about the
 * memory map: FIO_WriteFile() has always forwarded UNCACHEABLE(ptr) to Canon,
 * so the alias is proven mapped and usable on this body.
 *
 * The catch is that the buffer must be *filled* through that same alias.
 * Writing the pattern to the cacheable pointer would leave it dirty in the
 * cache and the card would receive stale bytes.
 *
 * Two more habits came from card_bench.c:
 *
 *   - a warm-up pass that is measured and then thrown away.  The first
 *     megabytes into a freshly created file pay for FAT and directory updates
 *     and for the card's own garbage collection; that is the slow outlier,
 *     and it was dragging down a single-sample average on every run.
 *   - several measured passes, best kept.  The worst pass is reported too, so
 *     the spread is visible instead of hidden behind one number.
 *
 * Everything still runs from the parked init task and never from a key
 * handler: creating a 16 MB file from the GUI task is exactly the kind of
 * card I/O CONFIG_BRINGUP_NO_CARD_EARLY exists to keep out of Canon's way.
 * The menu only sets sd_bench_request.  Per-pass numbers also go to
 * ML/DATA/SPDBENCH.TXT so they can be read on a PC.
 * ===================================================================== */
volatile int sd_bench_request;   /* 1 = run it on the next parked-task tick */
volatile int sd_bench_state;     /* 0 idle, 1 running, 2 done              */
volatile int sd_bench_wr_x10;    /* best measured write,  MB/s x 10        */
volatile int sd_bench_rd_x10;    /* best measured read,   MB/s x 10        */
volatile int sd_bench_wr_lo_x10; /* worst measured write pass, MB/s x 10   */
volatile int sd_bench_rd_lo_x10; /* worst measured read  pass, MB/s x 10   */

#define SD_BENCH_FILE   "ML/DATA/SPDTEST.BIN"
#define SD_BENCH_LOG    "ML/DATA/SPDBENCH.TXT"
#define SD_BENCH_TOTAL  (16 * 1024 * 1024)      /* bytes per measured pass */
#define SD_BENCH_PASSES 3                       /* measured passes, best kept */

extern int get_ms_clock(void);
extern void *_AllocateMemory(size_t size);
extern void  _FreeMemory(void *ptr);
extern void  sync_caches(void);

/* MB/s x 10.  int64 because 16 MB * 10000 is 1.7e11, and because the divisor
 * (ms * 1024 * 1024) overflows 32 bits as soon as a pass takes 4 s. */
static int sd_bench_mbps_x10(long long bytes, int ms)
{
    if (ms <= 0 || bytes <= 0) return 0;
    return (int)((bytes * 10000) / ((long long) ms * 1024 * 1024));
}

/* One measured write pass.  The file is removed first so every pass starts
 * from an empty file - a pass that appended to the previous one would be
 * measuring a different thing every time. */
static long long sd_bench_write_pass(const uint8_t *ub, int chunk, int chunks, int *out_ms)
{
    FIO_RemoveFile(SD_BENCH_FILE);
    FILE *f = FIO_CreateFile(SD_BENCH_FILE);
    if (!f) { *out_ms = 0; return 0; }

    int t0 = get_ms_clock();
    long long wrote = 0;
    for (int i = 0; i < chunks; i++)
    {
        if (FIO_WriteFile(f, ub, chunk) != chunk) break;
        wrote += chunk;
    }
    FIO_CloseFile(f);
    *out_ms = get_ms_clock() - t0;
    return wrote;
}

/* One measured read pass.  O_SYNC is what upstream uses: it keeps the file
 * from being satisfied out of Canon's own buffer cache, which would report
 * RAM speed instead of card speed.  Never reads past what the write pass
 * actually landed, so a card that filled up halfway cannot inflate the
 * number. */
static long long sd_bench_read_pass(uint8_t *ub, int chunk, long long limit, int *out_ms)
{
    FILE *f = FIO_OpenFile(SD_BENCH_FILE, O_RDONLY | O_SYNC);
    if (!f) { *out_ms = 0; return 0; }

    int t0 = get_ms_clock();
    long long got = 0;
    while (got + chunk <= limit)
    {
        int done = 0;
        while (done < chunk)
        {
            int n = FIO_ReadFile(f, ub + done, chunk - done);
            if (n <= 0) break;
            done += n;
        }
        if (done < chunk) break;
        got += chunk;
    }
    FIO_CloseFile(f);
    *out_ms = get_ms_clock() - t0;
    return got;
}

static void sd_bench_run(void)
{
    sd_bench_state = 1;
    sd_bench_wr_x10 = sd_bench_rd_x10 = 0;
    sd_bench_wr_lo_x10 = sd_bench_rd_lo_x10 = 0;

    /* Descending probe.  1 MB is 16 calls per pass, which is where per-call
     * overhead stops mattering; but this body's allocator is already holding
     * the 518400-byte BMP mirror and may refuse.  Whatever succeeds is used.
     * 64 KB is the step-97 size and the floor: below that the card's own
     * erase granularity dominates and the number stops meaning anything. */
    static const int probe[] = { 1024*1024, 512*1024, 256*1024, 128*1024, 64*1024 };
    uint8_t *buf = 0;
    int chunk = 0;
    for (unsigned i = 0; i < sizeof(probe) / sizeof(probe[0]); i++)
    {
        buf = (uint8_t *) _AllocateMemory(probe[i]);
        if (buf) { chunk = probe[i]; break; }
    }
    if (!buf) { boot_log("BS no buffer"); sd_bench_state = 2; return; }

    /* Fill through the alias, not through buf: buf's lines would stay dirty in
     * the cache and the DMA engine would read whatever was in RAM before.
     * sync_caches() first, once, so that whatever the previous owner of this
     * memory left dirty is already in RAM and cannot be written back over the
     * pattern later. */
    sync_caches();
    uint8_t *ub = (uint8_t *) UNCACHEABLE(buf);
    {
        uint32_t *w = (uint32_t *) ub;
        for (int i = 0; i < chunk / 4; i++) w[i] = 0x5A5A5A5A;
    }

    int chunks = SD_BENCH_TOTAL / chunk;
    boot_log_hex("BS chunk",  (unsigned) chunk);
    boot_log_hex("BS chunks", (unsigned) chunks);

    int wr_pass[SD_BENCH_PASSES];
    int rd_pass[SD_BENCH_PASSES];
    for (int p = 0; p < SD_BENCH_PASSES; p++) wr_pass[p] = rd_pass[p] = 0;

    /* --- warm-up: a real half-size write, measured, then thrown away --- */
    {
        int ms = 0;
        long long b = sd_bench_write_pass(ub, chunk, chunks / 2, &ms);
        boot_log_hex("BS warm wr", (unsigned) sd_bench_mbps_x10(b, ms));
    }

    /* --- measured writes; the last one leaves the file behind for the reads --- */
    long long file_bytes = 0;
    int wbest = 0, wworst = 0;
    for (int p = 0; p < SD_BENCH_PASSES; p++)
    {
        int ms = 0;
        long long b = sd_bench_write_pass(ub, chunk, chunks, &ms);
        file_bytes = b;
        int v = sd_bench_mbps_x10(b, ms);
        wr_pass[p] = v;
        if (v > 0)
        {
            if (v > wbest) wbest = v;
            if (!wworst || v < wworst) wworst = v;
        }
        boot_log_hex("BS wr pass", (unsigned) v);
    }
    sd_bench_wr_x10    = wbest;
    sd_bench_wr_lo_x10 = wworst;

    /* --- reads, off the file the last write pass left on the card --- */
    if (file_bytes <= 0)
    {
        boot_log("BS nothing written");
    }
    else
    {
        /* Let the card settle: upstream sleeps 2 s between its write and read
         * phases for the same reason - a card still flushing its own write
         * buffer answers reads from that buffer and reports RAM speed. */
        msleep(1000);

        int rbest = 0, rworst = 0;
        for (int p = 0; p < SD_BENCH_PASSES; p++)
        {
            int ms = 0;
            long long b = sd_bench_read_pass(ub, chunk, file_bytes, &ms);
            int v = sd_bench_mbps_x10(b, ms);
            rd_pass[p] = v;
            if (v > 0)
            {
                if (v > rbest) rbest = v;
                if (!rworst || v < rworst) rworst = v;
            }
            boot_log_hex("BS rd pass", (unsigned) v);
        }
        sd_bench_rd_x10    = rbest;
        sd_bench_rd_lo_x10 = rworst;
    }

    /* --- the numbers, on the card, per pass --- */
    {
        FILE *log = FIO_CreateFile(SD_BENCH_LOG);
        if (log)
        {
            my_fprintf(log, "ML 5DS SD benchmark (step 99)\n");
            my_fprintf(log, "chunk %d KB x %d = %d MB per pass, %d measured passes + 1 warm-up\n",
                       chunk / 1024, chunks, chunk / 1024 * chunks / 1024, SD_BENCH_PASSES);

            my_fprintf(log, "\n-- write (MB/s) --\n");
            for (int p = 0; p < SD_BENCH_PASSES; p++)
                my_fprintf(log, "pass %d : %d.%d\n", p + 1, wr_pass[p] / 10, wr_pass[p] % 10);
            my_fprintf(log, "best %d.%d   worst %d.%d\n",
                       sd_bench_wr_x10 / 10, sd_bench_wr_x10 % 10,
                       sd_bench_wr_lo_x10 / 10, sd_bench_wr_lo_x10 % 10);

            my_fprintf(log, "\n-- read (MB/s) --\n");
            for (int p = 0; p < SD_BENCH_PASSES; p++)
                my_fprintf(log, "pass %d : %d.%d\n", p + 1, rd_pass[p] / 10, rd_pass[p] % 10);
            my_fprintf(log, "best %d.%d   worst %d.%d\n",
                       sd_bench_rd_x10 / 10, sd_bench_rd_x10 % 10,
                       sd_bench_rd_lo_x10 / 10, sd_bench_rd_lo_x10 % 10);

            my_fprintf(log, "\n-- context --\n");
            my_fprintf(log, "5D3 SD slot    : ~20 MB/s (legacy, and it slows the whole body)\n");
            my_fprintf(log, "5DS SD slot    : UHS-I SDR104, 104 MB/s bus\n");
            my_fprintf(log, "write / bus    : %d percent (60-80 is normal for sustained write)\n",
                       sd_bench_wr_x10 ? sd_bench_wr_x10 * 100 / 1040 : 0);
            my_fprintf(log, "read  / bus    : %d percent\n",
                       sd_bench_rd_x10 ? sd_bench_rd_x10 * 100 / 1040 : 0);
            FIO_CloseFile(log);
        }
    }

    FIO_RemoveFile(SD_BENCH_FILE);
    _FreeMemory(buf);

    boot_log_hex("BS wr x10", (unsigned) sd_bench_wr_x10);
    boot_log_hex("BS rd x10", (unsigned) sd_bench_rd_x10);
    sd_bench_state = 2;
}

/* =====================================================================
 * STEP 98 - 截图: write the indexed OSD surface to a BMP on the card.
 *
 * This is the one piece of evidence the port has never been able to produce.
 * OVL.TXT says whether the draw function ran and how many pixels it painted;
 * it cannot say *where* those pixels are.  A 720x480 dump of the very buffer
 * refresh_yuv_from_rgb() reads answers that, and it costs one file.
 *
 * Written by hand rather than through take_screenshot(): that one converts to
 * 24-bit RGB through a 1 MB malloc, and malloc of that size is exactly what
 * fails on this body (the BMP mirror had to fall back to _AllocateMemory).  A
 * row-at-a-time writer needs 2160 bytes of stack and no allocator at all, so
 * it either works or fails on FIO_CreateFile - never on memory.
 *
 * The pixels are palette indices, not colours.  Grey = index * 4, which is not
 * the on-screen colour but is enough to see structure: zebra stripes, the
 * self-test block and the menu all appear at their own distinct levels, and
 * "the buffer is empty" is unambiguous at a glance.
 *
 * Like the SD benchmark, the file I/O runs in the parked task, never in the
 * key handler.
 * ===================================================================== */

volatile int shot_request;   /* 1 = write one on the next parked-task tick */
volatile int shot_state;     /* 0 idle, 1 done, -1 failed                 */

#define SHOT_FILE "ML/DATA/VRAM.BMP"

static void shot_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v      );
    p[1] = (uint8_t)(v >>  8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void shot_run(void)
{
    uint8_t * const b = bmp_vram_overlay();
    if (!b) { shot_state = -1; return; }

    const int W = 720;
    const int H = 480;
    const int row_bytes = W * 3;            /* 2160, already a multiple of 4 */
    static uint8_t row[720 * 3];

    FILE *f = FIO_CreateFile(SHOT_FILE);
    if (!f) { shot_state = -1; return; }

    uint8_t hdr[54];
    for (int i = 0; i < 54; i++) hdr[i] = 0;
    hdr[0] = 'B'; hdr[1] = 'M';
    shot_put32(hdr +  2, 54 + row_bytes * H);   /* file size      */
    shot_put32(hdr + 10, 54);                   /* pixel offset   */
    shot_put32(hdr + 14, 40);                   /* header size    */
    shot_put32(hdr + 18, W);
    shot_put32(hdr + 22, H);
    hdr[26] = 1;                                /* planes         */
    hdr[28] = 24;                               /* bits per pixel */
    shot_put32(hdr + 34, row_bytes * H);        /* image size     */
    FIO_WriteFile(f, hdr, 54);

    /* BMP stores bottom row first.  bmp_vram_overlay() already has the HDMI
     * offset folded in, so BM(0,y) is (y - BMP_H_MINUS) * BMPPITCH. */
    for (int y = H - 1; y >= 0; y--)
    {
        const uint8_t *src = b + (y - BMP_H_MINUS) * BMPPITCH + (-BMP_W_MINUS);
        for (int x = 0; x < W; x++)
        {
            uint8_t v = (uint8_t)(src[x] * 4);
            row[x * 3 + 0] = v;
            row[x * 3 + 1] = v;
            row[x * 3 + 2] = v;
        }
        FIO_WriteFile(f, row, row_bytes);
    }

    FIO_CloseFile(f);
    shot_state = 1;
}

/* =====================================================================
 * STEP 98 - the 工具 page's table.
 *
 * The 功能 page is a column of switches for the overlay column: everything on
 * it is read by a draw path that already runs.  This page is the other half of
 * "多做点功能" - the tools that answer "is any of this reaching the screen, and
 * how do I get the evidence off the camera".
 *
 * WHY THERE IS NO INTERVALOMETER HERE
 * -----------------------------------
 * The obvious feature for this page was 间隔拍摄, and shoot.c still carries a
 * complete intervalometer: state machine in shoot_task(), trigger logic in
 * intervalometer_check_trigger(), shutter through take_a_pic().  Two facts
 * make it unusable on this body right now, and both were found while wiring it
 * up rather than after a crash:
 *
 * 1. shoot_task is not in the keep[] list below, so it is never created.  Its
 *    first act is CreateRecursiveLock(shoot_task_rlock), and take_a_pic()
 *    acquires that lock - so with the task absent, the lock is NULL and the
 *    first shot dereferences it.
 *
 * 2. Even bypassing take_a_pic() and calling lens_take_picture() directly does
 *    not help: the shutter is fired by call("Release"), and "Release" does not
 *    exist in platform/5DS.114/stubs.S.  call() is a runtime name lookup, so
 *    the build links happily and the jump target is zero at run time.
 *
 * Both are fixable - locate Release in ROM1.BIN the way the FIO entries were
 * located, then add shoot_task to keep[] - but each is a boot-level change
 * that can produce exactly the Err 70 this port has already spent twenty steps
 * on.  Shipping a button that jumps to address zero, on a night when the
 * tester is asleep and cannot recover the body, is not a trade worth making.
 * So the page ships what is provably safe, and the notes record the two
 * blockers for the next session.
 * ===================================================================== */

enum
{
    BTL_SELFTEST = 0,   /* the 200x120 block that proves the path works  */
    BTL_REC,            /* red dot and elapsed time while recording      */
    BTL_CLEAR,          /* wipe the OSD layer and let it be repainted    */
    BTL_SHOT,           /* write the indexed surface to a BMP on the card */
    BTL_COUNT
};

extern int  bringup_selftest_get(void);
extern void bringup_selftest_set(int v);
extern uint32_t bringup_selftest_frames(void);
extern int  bringup_rec_get(void);
extern void bringup_rec_set(int v);
extern void bringup_clear_overlays(void);

int bringup_tool_count(void) { return BTL_COUNT; }

const char * bringup_tool_label(int i)
{
    static const char *n[BTL_COUNT] =
    {
        "叠加自检", "录制指示", "清屏", "截图"
    };
    return (i >= 0 && i < BTL_COUNT) ? n[i] : "";
}

/* Rows 3 and 4 are buttons, not values. */
int bringup_tool_action(int i) { return i == BTL_CLEAR || i == BTL_SHOT; }

void bringup_tool_value(int i, char *out, int outsz)
{
    if (!out || outsz <= 0) return;
    out[0] = 0;

    switch (i)
    {
        case BTL_SELFTEST: snprintf(out, outsz, "%s", bringup_selftest_get() ? "开" : "关"); break;
        case BTL_REC:      snprintf(out, outsz, "%s", bringup_rec_get() ? "开" : "关"); break;

        case BTL_CLEAR:    snprintf(out, outsz, "%s", ""); break;

        case BTL_SHOT:
            snprintf(out, outsz, "%s",
                     shot_state == 1  ? "done" :
                     shot_state == -1 ? "fail" : "idle");
            break;

        default: break;
    }
}

int bringup_tool_step(int i, int dir)
{
    extern int bringup_config_dirty;

    switch (i)
    {
        case BTL_SELFTEST:
            /* Deliberately not saved: a diagnostic that survives a reboot is a
             * diagnostic somebody forgets is on and then blames the firmware
             * for a red rectangle. */
            bringup_selftest_set(!bringup_selftest_get());
            return 1;

        case BTL_REC:
            bringup_rec_set(!bringup_rec_get());
            bringup_config_dirty = 1;
            return 1;

        case BTL_CLEAR:
            bringup_clear_overlays();
            return 1;

        case BTL_SHOT:
            /* The write itself happens in the parked task - a key handler that
             * opened a 345 KB file would be doing exactly what
             * CONFIG_BRINGUP_NO_CARD_EARLY exists to prevent. */
            shot_request = 1;
            return 1;

        default:
            return 0;
    }
}

/* Free space in MB, or -1 when ML never filled in the card table.  Read from
 * struct card_info, which the FIO layer owns; nothing here opens the card. */
int bringup_free_space_mb(void)
{
    extern struct card_info * get_shooting_card(void);
    extern int get_free_space_32k(const struct card_info * card);

    struct card_info * c = get_shooting_card();
    if (!c || c->free_space_raw <= 0) return -1;

    return get_free_space_32k(c) * 32 / 1024;
}

/* Bring-up A/B helper: which ML tasks are allowed to exist right now.
 * Temporary - the goal is to confirm or rule out task-table exhaustion. */
static int ml_task_wanted(const char *name)
{
#ifdef CONFIG_BRINGUP_SKIP_ALL_TASKS
    /* BISECT STEP 1 (2026-12-06).  Together with CONFIG_BRINGUP_SKIP_ALL_INITS
     * this reduces ML to the boot layer only: memory steal, task_dispatch_hook,
     * relocation, then a parked task that does nothing but write the log.
     * Nothing of ours runs concurrently with Canon and nothing of ours touches
     * a Canon structure.  If the body still reports Err 70 in this state, the
     * fault cannot be in any module or task and has to be in the boot layer
     * (or in the body itself). */
    (void) name;
    return 0;
#else
    /* BISECT STEP 28/29 (2026-12-06).
     *
     * Step 28 ran all twenty-four module inits with no ML task at all and the
     * body booted, so the inits are clean and the fault sits in one of these
     * three.  console_task is the only one that ever touches graphics: its
     * stdout path is bmp_printf -> bmp.c -> the VRAM pointers, and those are
     * still the 5D4 values that occur nowhere in this ROM.  module_task and
     * debug_task do nothing until they are handed a message.
     *
     * CONFIG_BRINGUP_SKIP_CONSOLE_TASK removes it alone, keeping the other
     * two, so a single boot separates "the console draws into a wrong address"
     * from "task creation itself is the problem". */
    static const char *keep[] = {
#ifndef CONFIG_BRINGUP_SKIP_CONSOLE_TASK
        "console_task",
#endif
#ifndef CONFIG_BRINGUP_SKIP_MODULE_TASK
        "module_task",
#endif
        "debug_task",
        /* Step 35: the render pipeline.  redraw_task does nothing until
         * something sets ml_refresh_display_needed, and every call it makes
         * now goes through rgb_vram_info, which refresh_yuv_from_rgb() fills
         * itself the first time it runs.  Releasing it here is what turns ML's
         * drawing into pixels on this body. */
        "redraw_task"
#ifdef CONFIG_BRINGUP_LV_OVERLAYS
        /* Step 67: the image-processing overlays.  Their code (zebra,
         * histogram, false colour, vectorscope, cropmarks) has been compiled
         * into this firmware all along; the only thing that ever stopped them
         * was the LV frame pointer (now DispVCtrl+0x78, step 66) and these two
         * tasks not being created.  Behind a switch so the default build is
         * unchanged until the pointer is confirmed on hardware. */
        , "livev_hiprio_task", "livev_loprio_task"
#endif
    };

    for (unsigned k = 0; k < sizeof(keep) / sizeof(*keep); k++)
    {
        const char *a = name;
        const char *b = keep[k];
        while (*a && *a == *b) { a++; b++; }
        if (!*a && !*b) return 1;
    }
    return 0;
#endif
}

/* Two-part line in a single call: "prefix:name".
 *
 * Composing the line before handing it over matters because each boot_log is
 * one atomic append-and-rewrite.  Logging the prefix and the name as two calls
 * let a crash - or another task - land between them, and the card ended up
 * holding lines like "0T end:" with nothing after them.  One call, one line. */
void boot_log_pair(const char *prefix, const char *suffix)
{
    char tmp[96];
    int i = 0;

    while (*prefix && i < 48)
        tmp[i++] = *prefix++;
    while (*suffix && i < 94)
        tmp[i++] = *suffix++;
    tmp[i] = '\0';

    boot_log(tmp);
}

/* Bring-up instrumentation (2026-12-06).
 *
 * After "09 ml tasks created - my_big_init_task complete" the camera still
 * reports Err 70, but no ASSERT00.LOG appears - so whatever dies is not an
 * assert, it is a hard fault that never reaches the assert handler.  The one
 * thing that starts happening at exactly that moment is our own tasks, so
 * wrap each entry: the card log then names every task as it starts and as it
 * finishes, and the last "start" without a matching "end" is where the body
 * died.  Passes `task` (a .tasks entry, part of ML's image) as the argument,
 * and calls the real entry with the real argument.
 *
 * Temporary - remove once the boot is clean.
 */
static void ml_traced_task_entry(void *arg)
{
    struct task_create *task = (struct task_create *) arg;
    boot_log_pair("0T start:", task->name);
    task->entry(task->arg);
    boot_log_pair("0T end:", task->name);
}

/* This runs ML initialization routines and starts user tasks.
 * Unlike init_task, from here we can do file I/O and others.
 */
/* Step 130: how long ML takes to get out of Canon's way.  Written once, and
 * read by AUDIT.TXT, so "启动速度有点慢" becomes a number instead of a feeling. */
uint32_t boot_ms_ml_ready;

static void my_big_init_task()
{
    /* Every stage below costs exactly one long blink, counted from the moment
     * the lamp first lights up.  The whole proven prelude is silent, so stage 1
     * is simply the first blink after power-on.
     *
     * The opening three stages used to be one ("memory pool and card"), which
     * made the region opaque exactly where the boot now dies: a report of
     * "one long blink, then a couple of very fast ones, then Err 70" cannot be
     * resolved into a single line of code.  Splitting them costs two extra
     * blinks and turns one unknown into three. */

    boot_log("01 dryos handed control to ml_init");
    boot_log_hex("0D prio_max", ml_dryos_prio_max);
    boot_log_hex("0D task_max", ml_dryos_task_max);
    boot_log_hex("0D user_len", ml_dryos_user_len);
    boot_log_hex("0D objs_start", ml_dryos_objs_start);
    boot_log_hex("0D objs_end", ml_dryos_objs_end);
    boot_log_hex("0D sizeof task", (unsigned int) sizeof(struct task));
    /* Address sanity check.  0T pairs are captured in the loader, before
     * DryOS starts; 0S pairs are the same symbols read here, after the GOT
     * fixup.  If 0S == 0T == 0x800xxx, the image runs at its link address and
     * Canon's pool (0x1CC400) does not overlap it at all.  If 0S reports
     * 0x1CCxxx instead, the image was relocated into the pool and the steal is
     * mandatory. */
    boot_log_hex("0D user_start", ml_dryos_user_start);
    boot_log_hex("0T text_start", ml_boot_text_start);
    boot_log_hex("0T bss_end", ml_boot_bss_end);
    {
        extern uint32_t _text_start[], _bss_end[];
        boot_log_hex("0S text_start", (unsigned int)(uintptr_t)_text_start);
        boot_log_hex("0S bss_end", (unsigned int)(uintptr_t)_bss_end);
    }
    boot_led_tick();        /* 1: DryOS handed control to ML's init task */
    _mem_init();
    boot_log("02 _mem_init ok");
    boot_led_tick();        /* 2: ML's heap and pools are ready */

    boot_log("02b before _find_ml_card");
#ifndef CONFIG_BRINGUP_NO_CARD_EARLY
    _find_ml_card();
    boot_log("03 _find_ml_card ok");
#else
    /* Card access deferred (see CONFIG_BRINGUP_NO_CARD_EARLY).  Nothing below
     * touches the card until the heartbeat loop opens it, so this boot can
     * answer one question: does Canon's startup survive when ML keeps its
     * hands off the card entirely? */
    boot_log("03Z card access DEFERRED (no I/O early test)");
#endif
    boot_led_tick();        /* 3: ML directory found on the card */

    /* The REQUIRE.SET probe has been REMOVED.  The "hold SET to skip ML"
     * branch that consumed it is disabled below, so the value was unused - and
     * FIO_GetFileSize() was the only card access sitting between the last
     * verified stage and the first failure.  If Err 70 disappears with this in
     * place, the crash was that read; if it stays, the fault is further on. */
    extern int _set_at_startup;     /* lives in config.c; left at its default */
    (void) _set_at_startup;

    /* PORTING SWITCH - the "hold SET to skip ML" convenience is disabled on
     * this body, because it can fire spuriously and kill the boot.
     *
     * The check reads a startup property through gui-common.c's event handler,
     * and both that handler and the property itself are unverified here.  A
     * spurious trigger makes ML call _disable_ml_startup(), set magic_off and
     * leave through the branch below - which ends with SetHPTimerAfterNow(1000,
     * led_fade, ...), a 62.5 Hz PWM fade that reads as "a couple of very fast
     * blinks" on the card lamp.  That is exactly what a field report described
     * right after stage 1, so the branch is neutralised until the handler is
     * verified.  Skipping ML during porting buys nothing anyway.
     *
     * To restore the feature, delete the `0 &&`. */
    if (0 && magic_off_request != _set_at_startup)
    {
        /* should we bypass loading ML? */
        /* (pressing SET after this point will be ignored) */
        magic_off = 1;

    #if defined(CONFIG_ADDITIONAL_VERSION)
        /* fixme: enable on all models */
        extern char additional_version[];
        additional_version[0] = '-';
        additional_version[1] = 'm';
        additional_version[2] = 'l';
        additional_version[3] = '-';
        additional_version[4] = 'o';
        additional_version[5] = 'f';
        additional_version[6] = 'f';
        additional_version[7] = '\0';
    #endif

        /* some very basic feedback - fade out the SD led */
        SetHPTimerAfterNow(1000, led_fade, led_fade, 0);

        /* do not continue loading ML */
        return;
    }

#if defined(CONFIG_MMU_REMAP) && defined(CONFIG_RPC)
    int err = apply_normal_patches();
    if (err < 0)
        qprintf("Error from apply_normal_patches: %d\n", err);
#endif

#ifndef CONFIG_BRINGUP_NO_CARD_EARLY
    _load_fonts();
    boot_log("04 _load_fonts ok");
#else
    boot_log("04Z fonts skipped (no card I/O early test)");
#endif
    boot_led_tick();        /* 4: fonts loaded */

    // SJE not sure on best place to do this.  Before HELLO_WORLD is nice
    // if possible, needs to be after DryOS inits task scheduler.  I assume
    // that has happened but don't know how to check.
    //
    // DryOS keeps task structs in an array, the first task is created
    // very early and never removed (the "idle" task).  TaskId is index
    // into the array, so we can find first item knowing any other.
    first_task = current_task->self - ((current_task->taskId & 0xffff) - 1);
    boot_log("05 current_task ok");
    boot_led_tick();        /* 5: current_task readable - struct layout matches */

#ifdef CONFIG_HELLO_WORLD
    hello_world();
    return;
#endif

#ifdef CONFIG_DUMPER_BOOTFLAG
    dumper_bootflag();
    return;
#endif

#ifdef CONFIG_XF605
    uart_printf("hello from ML, before early tasks");
#endif

    /* call("DisablePowerSave") is SKIPPED for now: call() is stubbed at
     * 0xFE465806, marked "UNVERIFIED - mid-function" in stubs.S, so invoking
     * it jumps into the middle of unrelated code.  It only stops the body from
     * entering powersave while ML works, so it is not needed to boot.  Restore
     * once a verified stub for the real function is located. */
    boot_log("05a DisablePowerSave skipped");
    _ml_cbr_init();
    boot_log("05c _ml_cbr_init ok");
    menu_init();
    boot_log("05d menu_init ok");
    debug_init();
    boot_log("06 early inits ok");
    boot_led_tick();        /* 6: DisablePowerSave + cbr + menu + debug inits ran */

#ifdef CONFIG_BRINGUP_SKIP_ALL_INITS
    /* BISECT STEP 1 (2026-12-06).
     *
     * Every module init reported "07ok", the card log ran for 30 s, and the
     * body still showed Err 70 about 8 s in.  "returned without crashing" is
     * not the same as "left Canon alone": an init can quietly write into a
     * structure Canon reads later and only then does the body notice.
     *
     * So this build skips the entire module-init chain - no bmp_init, no
     * property registration, no lens, no zebra, no patch layer - and keeps
     * everything else byte-for-byte identical (boot layer, memory steal,
     * task_dispatch_hook, ML's own tasks, ml_started).
     *
     *   no Err 70  -> the fault is inside one of the module inits; bisect them
     *   still 70   -> the fault is in the boot layer or in the body itself,
     *                 and no amount of module work will help
     */
    boot_log("07Z ALL INIT FUNCS SKIPPED (bisect step 1)");
#else
    call_init_funcs(); // among other things, this initialises modules
    msleep(200); // leave some time for property handlers to run
#endif
    boot_log("07 call_init_funcs ok");
    boot_led_tick();        /* 7: init funcs (modules) done */

#ifdef CONFIG_XF605
    uart_printf("hello from ML, after early tasks");
#endif

    #if defined(CONFIG_AUTOBACKUP_ROM) && !defined(CONFIG_QEMU)
    /* backup ROM first time to be prepared if anything goes wrong. choose low prio */
    /* On 5D3, this needs to run after init functions (after card tests) */
    task_create("ml_backup", 0x1f, 0x4000, backup_rom_task, 0 );
    #endif

    /* Read ML config. if feature disabled, nothing happens */
#ifndef CONFIG_BRINGUP_NO_CARD_EARLY
    config_load();
    boot_log("08 config_load ok");
#else
    boot_log("08Z config_load skipped (no card I/O early test)");
    _hold_your_horses = 0;
#endif
    boot_led_tick();        /* 8: config read from card */
    
    debug_init_stuff();

    #ifdef FEATURE_GPS_TWEAKS
    gps_tweaks_startup_hook();
    #endif

    _hold_your_horses = 0; // config read, other overriden tasks may start doing their job

    // Create all of our auto-create tasks, defined via TASK_CREATE()
    extern struct task_create _tasks_start[];
    extern struct task_create _tasks_end[];
    struct task_create * task = _tasks_start;

    int ml_tasks = 0;
    for( ; task < _tasks_end ; task++ )
    {
#if defined(POSITION_INDEPENDENT)
        task->name = PIC_RESOLVE(task->name);
        task->entry = PIC_RESOLVE(task->entry);
        task->arg = PIC_RESOLVE(task->arg);
#endif
        /* A/B test (2026-12-06): create only three of the seventeen tasks.
         *
         * The IDs handed back are the clue: fourteen came out sequential
         * (106..119) and the last three got 2, 5 and 19 - low numbers that can
         * only mean slots freed by Canon's own finished boot tasks.  A table
         * that hands out recycled low slots is full.  ML upstream has the same
         * warning for other bodies: "additional ML tasks can cause asserts",
         * which on this body shows up as Err 70 some 8 s into the boot.
         *
         * Three tasks are enough for ML to run; if Err 70 disappears, the task
         * table is the cause and the fix is to enlarge it (CONFIG_INCREASE_
         * MAX_TASKS) rather than to travel without our tasks. */
        if (!ml_task_wanted(task->name))
            continue;

        boot_log_pair("0TC name:", task->name);
        uint32_t tr = task_create(
            task->name,
            task->priority,
            task->stack_size,
            ml_traced_task_entry,
            task
        );
        boot_log_hex("0TR id", (unsigned int) tr);

        ml_tasks++;
    }
    boot_log_hex("0U ml_tasks", (unsigned int) ml_tasks);
    
    msleep(500);
#ifdef CONFIG_XF605
    uart_printf("hello from ML, after late tasks");
#endif

    boot_ms_ml_ready = (uint32_t) get_ms_clock();
    boot_log("09 ml tasks created - my_big_init_task complete");
    boot_led_tick();        /* 9: ML tasks created - my_big_init_task complete */
    ml_started = 1;

    /* Park immediately, with a very slow heartbeat.
     *
     * The last three boots all ended the log on the final heartbeat, which
     * looked like "the body dies when this loop ends".  That reading was an
     * artefact: the loop was simply the last thing that wrote to the card, so
     * of course the log ended there.  This version parks at once and then ticks
     * every 5 s, so the log no longer marks the loop's end - if the body dies
     * at a fixed moment after boot, the tick count now says exactly when.
     *
     * Parking also removes the task-exit path from the picture: Canon's own
     * tasks never return either. */
    /* The first write after "09" is deliberately delayed: the previous build
     * died in the microseconds between one heartbeat's flush and the next
     * line's flush, so an immediate write here would hide the answer again.
     * Sleeping first means a log that stops at "09" says "died within 5 s, on
     * its own", while any "0H alive" line says "survived the park". */
    for (int tick = 0; ; tick++)
    {
        /* Step 97: the park sleeps 5 s, but the SD benchmark is started from
         * a key press and should not wait that long to begin.  Ten half-second
         * slices keep the 5 s cadence exactly while cutting the latency of a
         * 测速 request to at most 0.5 s.  The card I/O happens here, in this
         * task, never in the GUI hook. */
        for (int w = 0; w < 10; w++)
        {
            if (sd_bench_request || shot_request) break;
            msleep(500);
        }
        if (sd_bench_request)
        {
            sd_bench_request = 0;
            sd_bench_run();
        }
        /* Step 98: same contract for 截图 - the flag is set from the panel and
         * the file is written here. */
        if (shot_request)
        {
            shot_request = 0;
            shot_run();
        }
        /* Step 49: the GUI event sniffer in gui.c only starts logging once the
         * body has settled, so boot-time GUI traffic does not use up its
         * budget before anyone has pressed a key. */
        ml_alive_ticks = tick;

        /* Step 62/66: write out what the dispatch hook collected, from this
         * task rather than from the scheduler.  Only when it changed, so a
         * quiet body does not spend the log on repeats. */
        if (tick >= 2 && (tick & 1) == 0)
        {
            /* Step 134: the heavy dumps stop after a minute, but OVL.TXT keeps
             * going - it is 2 KB and it is the only record of how the counters
             * drift over a session, which is what "时间越久越卡" needs.  The
             * PGM dumps are separate and one-shot. */
            if (tick < 12)
            {
            static int last_tasks = -1;
            if (tdh_tasks_n != last_tasks)
            {
                last_tasks = tdh_tasks_n;
                tdh_dump();
            }
            bringup_hooks_dump();
            extern int bringup_gui_event_dump(void);
            bringup_gui_event_dump();
            extern int bringup_prop_dump(void);
            bringup_prop_dump();

            /* Step 64: the button codes the GUI task saw, written from here for
             * the same reason - the hook itself must not touch the card. */
            extern int bringup_menu_key_dump(void);
            bringup_menu_key_dump();

            /* Step 90: how far the erase key got towards menu_open().  Same
             * rule again: the markers are plain stores in the GUI task, the
             * card write happens here. */
            extern int ml_menu_trace_dump(void);
            ml_menu_trace_dump();

            }
            /* Step 70: overlay gate verdicts into their own file, so the B2.TXT
             * ring cannot overwrite them before the card is read. */
            #ifdef CONFIG_BRINGUP_LV_OVERLAYS
            extern uint32_t boot_log_flush_until;
            /* Step 135: five snapshots, not one every ten seconds forever.
             *
             * Step 134 made this run for the whole session so the counters
             * could be watched over time, and that was the right question with
             * the wrong instrument: it answered "does it drift" by writing
             * 2 KB to the card every ten seconds, which is itself a way to
             * make a session drift.  Ticks 2/6/10/14/18 are t=10/30/50/70/90 s -
             * five points are enough to see a trend, and then the card is left
             * alone. */
            if (boot_log_flush_until && (tick & 3) == 2 && tick <= 18)
                ovl_dump();

            /* Step 135: two more copies of the audit, at t=50 s and t=90 s.
             *
             * AUDIT.TXT is written at t=5 s, before LiveView has been running
             * long enough to have a rate.  "越到后边越卡" is a statement about
             * the difference between two moments, so it needs at least two
             * moments with the same counters in them.  These are 1.4 KB each,
             * twice, and then nothing. */
            if (tick == 10 || tick == 18)
            {
                extern int bringup_audit_dump(const char *name);
                bringup_audit_dump(tick == 10 ? "ML/AUDIT2.TXT" : "ML/AUDIT3.TXT");
            }
            #endif
        }
#ifdef CONFIG_BRINGUP_DEFER_CONFIG
        /* Step 74: a toggle made from the GUI hook only set a RAM flag.  Do
         * the actual card write from this parked task, at most 5 s later, so
         * the setting survives the next boot.  config_save() is the official
         * path (it re-encodes global_draw / zebra_draw into disp.mode.x), so
         * magic.cfg ends up exactly as a real ML Overlay menu would write it. */
        if (tick >= 2)
        {
            extern int bringup_config_dirty;
            if (bringup_config_dirty)
            {
                bringup_config_dirty = 0;
                config_save();
                boot_log("0S bringup config saved");
            }
        }
#endif
#if defined(CONFIG_BRINGUP_NO_CARD_EARLY) && !defined(CONFIG_BRINGUP_NO_CARD_AT_ALL)
        /* Open the card at t=5 s, not t=15 s: a body that dies at 8 s with
         * Err 70 never gets a second chance to write, and every short test
         * session was silently producing no log at all. */
        if (tick == 1)
        {
            extern int boot_log_flush_enabled;
            extern uint32_t boot_log_flush_until;
            extern int get_ms_clock(void);
            _find_ml_card();
            boot_log_flush_enabled = 1;
            /* Step 135: the deadline.  Everything that needs the card has
             * happened by t=45 s - fonts, config, the audit dump.  After that
             * a timer that writes to the card is a timer that makes the
             * overlay stutter, and this card's write latency is the reason
             * "越到后边越卡" exists. */
            boot_log_flush_until = (uint32_t) get_ms_clock() + 45000u;
            boot_log("0L card opened at t=15s - deferred I/O test");
#ifdef CONFIG_BRINGUP_LATE_FONTS
            /* Step 36: the fonts are card files (BFNT/RBF), and loading them is
             * exactly the kind of card I/O that must not happen during Canon's
             * boot window - that is why CONFIG_BRINGUP_NO_CARD_EARLY skipped
             * them and there is no text anywhere yet.  Load them here, once the
             * card is open and the body is long since up, and log one pointer
             * per dynamic font so a missing ML/FONTS on the card shows up as a
             * zero instead of a blank screen. */
            _load_fonts();
            boot_log("0F _load_fonts done");
            for (int f = 0; f < MAX_DYN_FONTS; f++)
            {
                boot_log_hex("0F dyn bitmap", (unsigned int) font_dynamic[f].bitmap);
            }
#endif
#ifdef CONFIG_BRINGUP_DEFER_CONFIG
            /* Step 74: config_load() was compiled out of the boot path by
             * CONFIG_BRINGUP_NO_CARD_EARLY, and the deferred _find_ml_card()
             * above never followed it up - so magic.cfg was never read and
             * every power-on fell back to the CONFIG_INT defaults
             * (global.draw=3, zebra.draw=1).  The card is open now and the
             * body is long since up, so it is safe here.  Fonts are loaded
             * first because config_load() can raise a NotifyBox when a
             * startup preset is selected. */
            config_load();
            boot_log("0C deferred config_load ok");
#endif
        }
#endif
#ifdef CONFIG_BRINGUP_VRAM_PROBE
        /* Read-only probe of the two display pointers, four heartbeats in
         * (t ~ 25 s), by which time the body has certainly filled them.
         *
         * The address itself is not in doubt: 0xDB54 occurs exactly eight times
         * in this ROM, every one of them inside the screen module at
         * 0xFE45Bxxx..0xFE45Dxxx, and the layout shared by 5D4 and 7D2 puts
         * rgb_vram_info at base+8 and bmp_vram_info at base+0xC.  What has never
         * been checked is whether those two variables actually hold anything at
         * runtime - the old build proved only that reading them early returns 0,
         * which is why rgb_vram_preinit() spun forever and the screen stayed
         * black.
         *
         * Reading cannot break anything: a wrong pointer only turns into a
         * number that makes no sense.  Nothing is drawn and nothing is
         * refreshed here. */
        if (tick == 4)
        {
            extern struct MARV * _rgb_vram_info;

            unsigned int marv = (unsigned int) _rgb_vram_info;
            boot_log_hex("P5 rgb_ptr", marv);

            if (marv > 0x1000 && marv < 0x80000000)
            {
                /* struct MARV for DIGIC 6 is
                 *   +0x00 signature ("MARV", i.e. 0x5652414D)
                 *   +0x04 bitmap_data
                 *   +0x08 opacity_data
                 *   +0x0C flags
                 *   +0x10 width
                 *   +0x14 height
                 *   +0x18 pmem
                 * so the signature doubles as a validity check: a wrong pointer
                 * almost never spells MARV. */
                boot_log_hex("P5 sig    ", *(volatile unsigned int *)(marv + 0x00));
                boot_log_hex("P5 bmpdata", *(volatile unsigned int *)(marv + 0x04));
                boot_log_hex("P5 opacity", *(volatile unsigned int *)(marv + 0x08));
                boot_log_hex("P5 flags  ", *(volatile unsigned int *)(marv + 0x0C));
                boot_log_hex("P5 width  ", *(volatile unsigned int *)(marv + 0x10));
                boot_log_hex("P5 height ", *(volatile unsigned int *)(marv + 0x14));
                boot_log_hex("P5 pmem   ", *(volatile unsigned int *)(marv + 0x18));
            }
            else
            {
                boot_log("P5 rgb_ptr is NULL or implausible");
            }

            boot_log_hex("P5 raw    ", (unsigned int) bmp_vram_raw());
        }
#endif
#ifdef CONFIG_BRINGUP_VRAM_REFRESH_TEST
        /* Step 35: the real ML path, by hand.  See bringup_refresh_test() in
         * bmp.c - it paints through bmp_vram(), runs refresh_yuv_from_rgb()
         * and reads the RGBA word back.  The call itself lives in the UI_TOAST
         * block below now, which drives the same function on a schedule. */
#endif
#ifdef CONFIG_BRINGUP_UI_TOAST
        /* Step 42: the toast is only worth having if it can leave again.
         * One tick is 5 s.  Step 43 repeats the cycle twice - on at t=20 s and
         * t=40 s, off at t=30 s and t=50 s - because a single 5 s flash said
         * nothing: the card was drawn and wiped correctly according to both
         * logs, yet the screen never showed it, which points at *when* Canon
         * composites the layer rather than at the drawing.  Ten seconds on is
         * long enough to catch a repaint even if the body is idle. */
        if (tick == 4 || tick == 8)
        {
            extern void bringup_refresh_test(void);
            extern int osd_present_keepalive;
            /* Step 47: raise the flag first, so the 500 ms re-present loop is
             * already running when the card is drawn - otherwise the first
             * Canon repaint would win. */
            osd_present_keepalive = 1;
            bringup_refresh_test();
        }
        if (tick == 6 || tick == 10)
        {
            extern void bringup_toast_hide(void);
            extern int osd_present_keepalive;
            osd_present_keepalive = 0;
            bringup_toast_hide();
        }
#endif
#ifdef CONFIG_BRINGUP_PRESENT_TEST
        /* Step 46: paint, then ask Canon's own routine to present the surface.
         * Twice, 20 s apart, because the presented buffers alternate. */
        if (tick == 4 || tick == 8)
        {
            extern void bringup_present_test(void);
            bringup_present_test();
        }
#endif
#ifdef CONFIG_BRINGUP_MARV_PROBE
        /* Step 45: the step 44 scan found only the surface we already write,
         * so instead of looking for another one, read this one's untouched
         * fields (opacity_data, pmem) and force the layer opaque.  Painted
         * twice, 20 s apart, so the second pass also reports whether Canon
         * put its own pixels back. */
        if (tick == 4 || tick == 8)
        {
            extern void bringup_marv_probe(void);
            bringup_marv_probe();
        }
#endif
#ifdef CONFIG_BRINGUP_SURFACE_SCAN
        /* Step 44: paint every MARV a different colour, twice, 20 s apart.
         * Whatever colour appears names the surface the display really uses;
         * if nothing appears, no surface is scanned out and the composite has
         * to be triggered by us - a different job altogether. */
        if (tick == 4 || tick == 8)
        {
            extern void bringup_surface_scan(void);
            bringup_surface_scan();
        }
#endif
#ifdef CONFIG_BRINGUP_VRAM_DRAW_TEST
        /* First drawing attempt, now that the pointer is proven.
         *
         * Step 33 read _rgb_vram_info at t=25 s and got
         *   rgb_ptr   0x034C6100   sig "MARV"   width 960   height 540
         *   bmpdata   0x032CBD00
         * and 0x034C6100 - 0x032CBD00 = 0x1FA400 = 960*540*4, i.e. the layer
         * is a 960x540 RGBA surface, exactly what FEATURE_VRAM_RGBA expects.
         * So the address question is settled; what is still unknown is whether
         * anything on this body composites that surface to the screen without
         * XimrExe - and XimrExe is still a 5D4 address.
         *
         * This build answers that by simply putting pixels in it:
         *
         *   t=25 s  rgb_vram_preinit() (the step the old build spun on), then
         *           two 200x100 blocks in the top-left corner, painted with
         *           the raw values 0xFFFF0000 and 0xFF00FF00 so that the colour
         *           you see also tells us the channel order
         *   t=35 s  read those pixels back and write a third block elsewhere
         *
         * No Ximr, no refresh, no ML drawing code is involved - if the blocks
         * show up, the surface is live and the whole RGB path opens up without
         * needing XimrExe at all.  If they do not, the read-back at t=35 s
         * still says whether Canon overwrote them (display layer alive) or the
         * values are intact (we wrote the wrong buffer). */
        if (tick == 4)
        {
            extern struct MARV * _rgb_vram_info;
            uint8_t *dst = rgb_vram_preinit();

            boot_log_hex("P6 preinit ", (unsigned int) dst);
            boot_log_hex("P6 rgb_info", (unsigned int) rgb_vram_info);
            boot_log_hex("P6 marv    ", (unsigned int) _rgb_vram_info);

            if (dst)
            {
                volatile uint32_t *p = (volatile uint32_t *) dst;
                for (int y = 0; y < 100; y++)
                {
                    for (int x = 0; x < 200; x++)
                    {
                        p[y * BMPPITCH + x]       = 0xFFFF0000u;  /* block A */
                        p[y * BMPPITCH + 220 + x] = 0xFF00FF00u;  /* block B */
                    }
                }
                boot_log_hex("P6 A       ", p[50 * BMPPITCH + 100]);
                boot_log_hex("P6 B       ", p[50 * BMPPITCH + 320]);
                boot_log("P6 drew two blocks at the top-left corner");
            }
            else
            {
                boot_log("P6 preinit returned NULL - nothing drawn");
            }
        }
        if (tick == 6 && rgb_vram_info)
        {
            /* Did our pixels survive ten seconds of Canon drawing?  If they
             * did, the compositor is not reading this surface every frame and
             * XimrExe really is required.  If they were replaced by 0 or by
             * something else, the surface is live and the problem is only
             * knowing when to write it. */
            volatile uint32_t *p = (volatile uint32_t *) rgb_vram_info->bitmap_data;
            boot_log_hex("P6 A later ", p[50 * BMPPITCH + 100]);
            boot_log_hex("P6 B later ", p[50 * BMPPITCH + 320]);
            boot_log("P6 survival check done");
        }
#endif
        boot_log_hex("0H alive", (unsigned int) tick);
    }
}

/** Blocks execution until config is read */
void hold_your_horses()
{
    while (_hold_your_horses)
    {
        msleep( 100 );
    }
}

/**
 * Custom assert handler - intercept ERR70 and try to save a crash log.
 * Crash log should contain Canon error message.
 */
static char assert_msg[512] = "";
static int (*old_assert_handler)(char*,char*,int,int) = 0;
const char* get_assert_msg() { return assert_msg; }

static int my_assert_handler(char* msg, char* file, int line, int arg4)
{
    if (msg == NULL)
        msg = "nullptr";

    uint32_t lr = read_lr();

#ifdef CONFIG_DIGIC_678X
    // compiler warning on unused len
    snprintf(assert_msg, sizeof(assert_msg),
#else
    int len = snprintf(assert_msg, sizeof(assert_msg), 
#endif
        "ASSERT: %s\n"
        "at %s:%d, %s:%x\n"
        "lv:%d mode:%d\n\n", 
        msg, 
        file, line, get_current_task_name(), lr,
        lv, shooting_mode
    );
// SJE FIXME: assert handling is buggy on modern Digic.
// Disable some of it here and do quick hack output:
#ifdef CONFIG_DIGIC_678X
    uart_printf("[SJE] my_assert_msg: %s", assert_msg);
#else
    backtrace_getstr(assert_msg + len, sizeof(assert_msg) - len);
#endif
    request_crash_log(1);
    return old_assert_handler(msg, file, line, arg4);
}

void ml_assert_handler(char* msg, char* file, int line, const char* func)
{
    int len = snprintf(assert_msg, sizeof(assert_msg), 
        "ML ASSERT:\n%s\n"
        "at %s:%d (%s), task %s\n"
        "lv:%d mode:%d\n\n", 
        msg, 
        file, line, func, get_current_task_name(), 
        lv, shooting_mode
    );
// SJE FIXME: assert handling is buggy on modern Digic.
// Disable some of it here and do quick hack output:
#ifdef CONFIG_DIGIC_678X
    uart_printf("[SJE] ml_assert_msg: %s", assert_msg);
#endif
    backtrace_getstr(assert_msg + len, sizeof(assert_msg) - len);
    request_crash_log(2);
}

void ml_crash_message(char* msg)
{
    snprintf(assert_msg, sizeof(assert_msg), "%s", msg);
    request_crash_log(1);
}

#ifdef CONFIG_RPC
uint32_t is_cpu1_ready = 0;
static void cpu1_ready(void)
{
    is_cpu1_ready = 1;
}
#endif

/* called before Canon's init_task */
void boot_pre_init_task()
{
#if defined(CONFIG_HELLO_WORLD) || defined(CONFIG_DUMPER_BOOTFLAG)
    // don't hook
#else
    // normally, we create sems via INIT_FUNC macro,
    // but that happens via tasks, which is later than we need
    // for early MMU remapping.
    #if defined(CONFIG_RPC)
    RPC_sem = create_named_semaphore("RPC", SEM_CREATE_UNLOCKED);
    #endif
    #if defined(CONFIG_MMU_REMAP)
    if (mmu_init() < 0)
        DryosDebugMsg(0, 15, "ERROR doing mmu_init()");
    #endif

    /* 7: everything before the scheduler hook is done - the named semaphore
     * and, where enabled, the MMU remap.  A hang here points at
     * create_named_semaphore or mmu_init. */
    boot_led_mark_fast(7);

    // Install our task creation hooks
    qprint("[BOOT] installing task dispatch hook at "); qprintn((int)&task_dispatch_hook); qprint("\n");
    DryosDebugMsg(0, 15, "replacing task_dispatch_hook");
    /* ===== 5DS BRING-UP (2026-12-06, step 62): the hook is installed again =====
     * It was disabled early on, when the body died at the exact moment DryOS
     * began switching tasks, and two suspects were named: the address of the
     * global, and the struct task layout.
     *
     * Both are now settled.  stubs.S carries the disassembly of the scheduler
     * at 0xFEE9E082 - ldr r0,[pc] -> 0x46EC, ldr r3,[r0], blx r3 with
     * (8, current_task, next) - so 0x46EC is the global and the call shape is
     * this signature exactly.  The layout is settled too: ML already creates
     * its own tasks through the same struct (0U ml_tasks=4, and those tasks
     * run), so entry/name are where the header says.
     *
     * The one thing the old attempt did that must not be repeated is talking
     * on the UART from here: this runs on every context switch.  The startup
     * qprintf below is gone, and the diagnostic lines are bounded. */
    task_dispatch_hook = my_task_dispatch_hook;

    /* 8: reached the point where the dispatch hook would be installed.  (The
     * store itself is disabled for this experiment - see above.)  Keeping the
     * marker here means the numbering stays comparable between builds. */
    boot_led_mark_fast(8);

    #ifdef CONFIG_TSKMON
    /* Disabled together with the hook above: tskmon walks the same struct
     * task fields, so it carries the same layout risk. */
    // tskmon_init();
    #endif

    /* 9: boot_pre_init_task finished; Canon's init_task is next. */
    boot_led_mark_fast(9);
#endif
}

/* called right after Canon's init_task, while their initialization continues in background */
void boot_post_init_task(void)
{
#ifdef ML_BUILD_TAG
    /* Step 88: the first line of B2.TXT is now the build identity.
     *
     * This is the only channel that cannot lie.  The badge can be missed, the
     * menu can be unreadable, the screen can be dark - but if the firmware
     * ran at all, it ran this line, and the card gets written.  Reading B2.TXT
     * therefore answers "did the flash take?" with certainty, which is a
     * question that cost this project two rounds of guessing: at step 87 the
     * badge was invisible and the build looked absent, while MAGIC.CFG on the
     * same card carried that build's own commit hash.  Never again infer it
     * from the screen. */
    boot_log(ML_BUILD_TAG_FULL);
#endif
    boot_log("P0 post_init entered");
#if defined(CONFIG_PLATFORM_POST_INIT)
    platform_post_init();
#endif
    boot_log("P1 platform_post_init ok");
#if defined(CONFIG_CRASH_LOG) && !defined(CONFIG_5DS_114)
    // decompile TH_assert to find out the location
    old_assert_handler = (void*)MEM(DRYOS_ASSERT_HANDLER);
    *(void**)(DRYOS_ASSERT_HANDLER) = (void*)my_assert_handler;
#endif // (CONFIG_CRASH_LOG)
    /* ===== DISABLED FOR 5DS BRING-UP (2026-12-06) =====
     * DRYOS_ASSERT_HANDLER is 0x4ab0, copied verbatim from the 5D4.133
     * skeleton - the value is model specific and every other port has a
     * completely different one (7D2 0x28d50, 80D 0x5c0c, 77D 0x4000).  The
     * store above therefore almost certainly writes my_assert_handler into
     * four bytes of unrelated low SRAM, i.e. corrupts a DryOS structure on
     * every boot.
     *
     * Field log that made this the prime suspect: the boot now completes
     * (three pulses, then the screen lights up) but the camera immediately
     * shows "Err 70".  Err70 is Canon's assert path, so a corrupted assert
     * related global fits the symptom exactly.
     *
     * Nothing is lost by disabling it: my_assert_handler only records a crash
     * log we cannot read yet, and the hook was never firing anyway (we see
     * Canon's dialog, not ML's).  Re-enable once the real global is found -
     * look for the code that loads a low-SRAM pointer, tests it and jumps
     * through it, the same shape as task_dispatch_hook.
     */

    /* 11: Canon's init_task returned and platform_post_init() (plus the crash
     * log hook) survived.  A hang before this marker means one of the
     * platform stubs called from platform_post_init is wrong. */
    boot_led_mark_fast(11);

    DebugMsg( DM_MAGIC, 3, "Magic Lantern %s (%s)",
        build_version,
        build_id
    );

    DebugMsg( DM_MAGIC, 3, "Built on %s by %s",
        build_date,
        build_user
    );

// kitor: on D678 this gets executed before value
//        is updated with running fw version
#if defined(CONFIG_ADDITIONAL_VERSION)
    // Re-write the version string.
    // Don't use strcpy() so that this can be done
    // before strcpy() or memcpy() are located.
    extern char additional_version[];
    additional_version[0] = '-';
    additional_version[1] = 'm';
    additional_version[2] = 'l';
    additional_version[3] = '-';
    additional_version[4] = build_version[0];
    additional_version[5] = build_version[1];
    additional_version[6] = build_version[2];
    additional_version[7] = build_version[3];
    additional_version[8] = build_version[4];
    additional_version[9] = build_version[5];
    additional_version[10] = build_version[6];
    additional_version[11] = build_version[7];
    additional_version[12] = build_version[8];
    additional_version[13] = '\0';
#endif

#ifdef CONFIG_RPC
    // Get cpu1 to flag when it's fully active,
    // this proves SGI handlers are usable, so we can use request_RPC()
    task_create_ex(NULL, 0x10, 0x200, cpu1_ready, NULL, 1);
#endif

    /* 12: still alive after the DebugMsg/version block, i.e. we are about to
     * enter the VRAM waits.  A hang between 11 and 12 would point at the
     * debug formatter rather than at the frame buffer. */
    boot_led_mark_fast(12);

#ifndef CONFIG_BRINGUP_SKIP_VRAM_WAIT
    /* ===== BISECT STEP 9 (2026-12-06, 15:05) =====
     *
     * Step 8 removed this whole section and the body booted normally, so the
     * fault is one of the four things that live here and nowhere else:
     *
     *   1. rgb_vram_preinit()  - reads Canon's MARV pointer and one field of it
     *   2. bmp_vram_raw()      - reads Canon's bitmap structure
     *   3. msleep(100)         - the syscall-based delay
     *   4. the waiting itself  - up to ~7 s of spinning and sleeping inside the
     *                            init task before it is allowed to finish
     *
     * This build does 1 and 2 exactly once each, logs both pointers, and skips
     * 3 and 4 completely.  One boot therefore splits the four in half:
     *
     *   Err 70 -> the two reads, or the pointer they store, are the problem
     *   normal -> the reads are harmless and the fault is the delay (the init
     *             task not finishing for several seconds), not the data
     */
    boot_led_mark_fast(13);

#ifdef FEATURE_VRAM_RGBA
    uint8_t *vram = rgb_vram_preinit();
    boot_log_hex("P4 preinit ptr", (unsigned int) vram);
#else
    uint8_t *vram = bmp_vram_raw();
#endif
    boot_log_hex("P4b raw ptr", (unsigned int) bmp_vram_raw());
    boot_led_mark_fast(14);
    (void) vram;

#ifdef CONFIG_BRINGUP_VRAM_MSLEEP
    /* ===== BISECT STEP 10 (2026-12-06, 15:10) =====
     * Step 9 showed both pointers are NULL on this body
     * (rgb_vram_preinit -> 0, bmp_vram_raw -> 0), so in the old build every
     * bounded poll below ran its full count and then slept.  With those polls
     * removed the body boots, so the reads are innocent and the fault is in
     * the waiting.  This single syscall sleep is the cheapest half of it. */
    boot_log("P6 msleep before");
    msleep(100);
    boot_log("P6 msleep after");
#endif

#ifndef CONFIG_BRINGUP_VRAM_NO_WAIT
    if (!vram)
    {
        /* Give the GUI layer at most ~3 s to appear.  The upstream code waits
         * forever, which is fine on a working port and useless on a fresh
         * one: it converts "VRAM never showed up" into "nothing happens". */
        for (int i = 0; i < 4 && !vram; i++)
        {
            boot_busy_ms(150);
            vram = rgb_vram_preinit();
        }
        boot_led_mark_fast(16);
    }

    for (int i = 0; i < 10 && !bmp_vram_raw(); i++)
        boot_busy_ms(150);
    boot_led_mark_fast(17);

    for (int i = 0; i < 20; i++)
    {
        if (ml_gui_initialized)
            break;
        boot_busy_ms(50);
    }
    boot_log("P7 gui wait done");
    boot_led_mark_fast(22);
#endif
#endif  /* !CONFIG_BRINGUP_SKIP_VRAM_WAIT */

    boot_log("P2 creating ml_init task");
    task_create("ml_init", 0x1e, 0x4000, my_big_init_task, 0 );
    boot_log("P3 ml_init task created");

    /* 23: ML's own init task exists.  Everything past this point happens in
     * ml_init, so a hang here means the camera is up as far as ML's boot
     * sequence goes and the failure has moved into my_big_init_task. */
    boot_led_mark_fast(23);

    return;
}
