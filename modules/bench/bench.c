/* Benchmarks */

#include <module.h>
#include <dryos.h>
#include <bmp.h>
#include <menu.h>
#include <screenshot.h>
#include <console.h>
#include <version.h>
#include <property.h>
#include <zebra.h>
#include <edmac-memcpy.h>
#include <powersave.h>
#include <shoot.h>

#include "cache.c"

extern void peaking_benchmark();
extern void menu_benchmark();

/* Step 80: core-side runtime introspection payload (src/property.c).  It is
 * not a module symbol we call into a module - it is the other way round: core
 * exposes introspect_run() and this module merely provides the menu entry.
 * Core writes the files to B:/ itself, from the separate task that
 * run_in_separate_task creates, so no card I/O ever happens on a GUI hook. */
extern void introspect_run(void);

/* fixme: how to use multiple files without exporting a bunch of symbols from the module? */
#include "card_bench.c"
#include "mem_bench.c"
#include "mem_perf.c"

static struct menu_entry bench_menu[] =
{
    {
        .name        = "Benchmarks",
        .select        = menu_open_submenu,
        .help = "Check how fast is your camera. Card, CPU, graphics...",
        .submenu_width = 650,
        .children =  (struct menu_entry[]) {
            {
                .name        = "Card Benchmarks",
                .select        = menu_open_submenu,
                .help = "CF or SD card benchmarks",
                .children =  (struct menu_entry[]) {
                    {
                        .name = "Quick R/W benchmark (1 min)",
                        .select = run_in_separate_task,
                        .priv = card_benchmark_task_quick,
                        .help = "Check card read/write speed with a 16MB buffer. Uses a 1GB temp file.",
                        .help2 = "For raw video, you want to run it either in movie mode or in PLAY mode."
                    },
                    {
                        .name = "CF+SD write benchmark (1 min)",
                        .select = run_in_separate_task,
                        .priv = twocard_benchmark_task,
                        .help = "Write speed on both CF and SD cards at the same time.",
                        .shidden = 1,   /* only appears if you have two cards inserted */
                    },
                    {
                        .name = "UHS-I card write probe (5DS)",
                        .select = run_in_separate_task,
                        .priv = uhs_card_benchmark_task,
                        .help = "Sustained write: single SD, single CF, or CF+SD striped.",
                        .help2 = "Works with only an SD card. Saves UHS.TXT to the card.",
                        .shidden = 1,   /* shown on 5DS whenever any card is present */
                    },
                    {
                        .name = "Buffer R/W benchmark (5 min)",
                        .select = run_in_separate_task,
                        .priv = card_benchmark_task_full,
                        .help = "Checks various buffer sizes. You don't need it for raw video benchmarks,",
                        .help2 = "but if you want to optimize the video buffering algorithms, try it."
                    },
                    {
                        .name = "Buffer write benchmark (inf)",
                        .select = run_in_separate_task,
                        .priv = card_bufsize_benchmark_task,
                        .help = "Experiment for finding optimal write buffer sizes.",
                        .help2 = "Results saved in BENCH.LOG."
                    },
                    MENU_EOL,
                },
            },
            {
                .name        = "Runtime Introspection",
                .select        = menu_open_submenu,
                .help = "Dump live runtime state to B:/ for offline reverse engineering.",
                .children =  (struct menu_entry[]) {
                    {
                        .name = "Introspection dump (5DS)",
                        .select = run_in_separate_task,
                        .priv = introspect_run,
                        .help = "Exports INTRO/PROPS/HOOKS/MEMXREF/MEMIDX.TXT to B:/.",
                        .help2 = "Read-only. Run after boot settled, never during Canon startup (Err 70).",
                        .shidden = 1,   /* 5DS/5DSR with an SD card only */
                    },
                    MENU_EOL,
                },
            },
            {
                .name        = "Memory Benchmarks",
                .select        = menu_open_submenu,
                .help = "Memory or cache benchmarks",
                .children =  (struct menu_entry[]) {
                    {
                        .name = "Memcpy benchmark (20s)",
                        .select = run_in_separate_task,
                        .priv = mem_benchmark_simple_task,
                        .help = "Check memcpy speed using different subsystems.",
                        .help2 = "(memcpy, dma_memcpy, DMA unit, EDMAC unit)"
                    },
                    {
                        .name = "Memory benchmark (1 min)",
                        .select = run_in_separate_task,
                        .priv = mem_benchmark_task,
                        .help = "Check memory read/write speed using different methods.",
                        .help2 = "(cacheable, uncacheable, EDMAC, different data types...)"
                    },
                    {
                        .name = "Cache benchmark (RAM)",
                        .select = run_in_separate_task,
                        .priv = mem_perf_test_cached,
                        .help = "Detect RAM cache size by benchmarking (look for a sharp speed drop).",
                        .help2 = "Tip: load the 'plot' module to get a nice graph.",
                    },
                    {
                        .name = "Cache benchmark (RAM, no cache)",
                        .select = run_in_separate_task,
                        .priv = mem_perf_test_uncached,
                        .help = "This checks if the speed drop is indeed caused by cache overflow.",
                        .help2 = "Tip: load the 'plot' module to get a nice graph.",
                    },
                    {
                        .name = "Cache benchmark (ROM)",
                        .select = run_in_separate_task,
                        .priv = mem_perf_test_rom,
                        .help = "Detect ROM cache size by benchmarking (look for a sharp speed drop).",
                        .help2 = "Tip: load the 'plot' module to get a nice graph.",
                    },
                    MENU_EOL,
                },
            },
            {
                .name        = "Misc Benchmarks",
                .select        = menu_open_submenu,
                .help = "Benchmarks for focus peaking and menu backend (for now)",
                .children =  (struct menu_entry[]) {
                    {
                        .name = "Focus peaking benchmark (30s)",
                        .select = run_in_separate_task,
                        .priv = peaking_benchmark,
                        .help = "Check how fast peaking runs in PLAY mode (1000 iterations).",
                        .help2 = "You should have a valid image on the card."
                    },
                    {
                        .name = "Menu benchmark (10s)",
                        .select = run_in_separate_task,
                        .priv = menu_benchmark,
                        .help = "Check speed of menu backend."
                    },
                    MENU_EOL,
                },
            },
            MENU_EOL,
        }
    },
};

/* fixme: only iterates the card benchmarks submenu */
static struct menu_entry * bench_menu_entry(const char* entry_name)
{
    /* menu entries are not yet linked, so iterate as in array, not as in linked list */
    for(struct menu_entry * entry = bench_menu[0].children[0].children ; !MENU_IS_EOL(entry) ; entry++ )
    {
        if (entry != NULL && entry->name != NULL && entry_name != NULL)
        {
            if (streq(entry->name, entry_name))
            {
                return entry;
            }
        }
    }
    return 0;
}

/* fixme: move to core */
static void bench_menu_show(const char* entry_name)
{
    struct menu_entry * entry = bench_menu_entry(entry_name);
    if (entry)
    {
        entry->shidden = 0;
    }
    else
    {
        console_show();
        printf("Could not find '%s'\n", entry_name);
    }
}


static void twocard_init()
{
    twocard_mq = (void*)msg_queue_create("twocard", 100);
    bench_menu_show("CF+SD write benchmark (1 min)");
}

static unsigned int bench_init()
{
    int cf_present = is_dir("A:/");
    int sd_present = is_dir("B:/");

    /* Step 78: the probe must work with a SINGLE SD card.  Step 77 gated it
     * on both A:/ and B:/ being present, which made it dead code on bodies
     * with no CF card - the exact configuration most 5DS owners use, and the
     * one where the UHS-I SD slot matters most.  Non-5DS bodies keep the
     * original two-card-only behaviour. */
    int is_5ds = is_camera("5DS", "*") || is_camera("5DSR", "*");

    if (is_5ds && (cf_present || sd_present))
    {
        bench_menu_show("UHS-I card write probe (5DS)");
    }
    else if (cf_present && sd_present)
    {
        /* Upstream's "CF+SD write benchmark" writes from the literal
         * 0x50000000 (a DIGIC 5 RAM address, not a verified buffer on DIGIC 6)
         * and calls fio_malloc(), which returns NULL here.  Never expose it
         * on this body. */
        twocard_init();
    }

    /* Step 80: the introspection payload always writes to B:/ explicitly,
     * so it needs the SD card.  No CF card required (and SHOOTING_CARD
     * defaults to A:/ here, which is precisely why core uses B:/ paths). */
    if (is_5ds && sd_present)
    {
        bench_menu_show("Introspection dump (5DS)");
    }

    menu_add("Debug", bench_menu, COUNT(bench_menu));

    return 0;
}

static unsigned int bench_deinit()
{
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(bench_init)
    MODULE_DEINIT(bench_deinit)
MODULE_INFO_END()
