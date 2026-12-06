/** \file
 * Card-LED signalling for port bring-up.
 *
 * The 5DS has no easily reachable UART, so the only channel available during
 * boot is the card access LED.  This header is shared by the two halves of the
 * loader:
 *
 *   src/reboot.c     -> build/autoexec.bin, runs from 0x800000
 *   src/boot-d678.c  -> build/magiclantern.bin, runs from RESTARTSTART
 *
 * They are linked into two *separate* binaries, so nothing here can be a real
 * function - everything is `static inline` and each translation unit gets its
 * own copy.  The delay is a plain volatile spin loop on purpose: it must work
 * before any timer or cache is set up, and it must never touch a hardware
 * register we have not verified on this body.
 *
 * ---------------------------------------------------------------------------
 * PROTOCOL (fifth revision, current)
 *
 * Everything here was shaped by field readings, so keep the history in mind
 * before changing the numbers:
 *   rev 1  numbered every step 1..19, 15-tick blinks -> unreadable at 120 fps
 *   rev 2  vocabulary cut to 1..5, blinks ~3x longer -> still too fast
 *   rev 3  added a 3-blink error prefix and 17x slower blinks -> far too slow
 *          (one tick turned out to be ~1.2 ms, not "a few ms")
 *   rev 4  two rates: fast hum for proven stages, N blinks per group for the
 *          ones under investigation
 *   rev 5  "N blinks per group" is itself the problem - it asks the observer
 *          to count inside a group AND remember which group it was.  The tail
 *          is now one pulse per stage, so the only question is "how many
 *          single blinks did you see".
 *
 * TWO RATES.  Everything that is already proven on hardware runs at the FAST
 * rate: a ~35 ms staccato hum, impossible to count and not meant to be.  Only
 * the stages still being investigated get the SLOW rate, one pulse each.
 *
 * Revision 6 demoted what rev 5 had already proven.  Stages 21..23 used to be
 * slow pulses; now the screen lights up on this body, so they joined the hum
 * and every SLOW blink in the boot belongs to ML's own init task.  A side
 * benefit: no section-divider blink is needed any more, because the change of
 * rate from hum to slow ticks is itself the boundary.
 *
 * Vocabulary:
 *   FAST hum, stages 1..23   -> the proven prelude is still intact
 *                              (loader, cstart patches, memory, DryOS init,
 *                               VRAM probes, msleep test, ml_init creation)
 *
 * The whole SLOW section is read as a PULSE COUNT, one pulse per ML stage
 * (this is the only part worth counting):
 *   1 memory pool + ML card located      2 REQUIRE.SET check passed
 *   3 fonts loaded                       4 current_task readable
 *   5 DisablePowerSave + cbr + menu + debug_init
 *   6 call_init_funcs (modules)          7 config_load
 *   8 ML tasks created, my_big_init_task complete
 *
 * If the slow section never starts at all, the boot chain itself regressed
 * before ml_init - the hum alone no longer proves success, the absence of
 * slow pulses does.
 *
 * A single pulse is a LONG dash: ~370 ms lit, ~270 ms dark, ~200 ms silent
 * before it.  Length is the whole point.  DryOS drives this same lamp for SD
 * card access, and the read of REQUIRE.SET lands right between stage 1 and
 * stage 2, so short blinks there get lost in card flicker - field report,
 * rev 6: "第 2 下那一瞬间闪了两三下".  Card flicker is a few tens of
 * milliseconds per pulse and cannot pass for a 370 ms dash, so a long blink
 * can be told apart from card activity without any extra vocabulary.
 * Nothing to decode: count "one, two, three".
 *
 * Failures keep the 3-fast-blink prefix and REPEAT FOREVER, which is what
 * distinguishes them from stage pulses (pulses never repeat, never come in a
 * burst):
 *   1 dryos region ordering wrong      2 RESTARTSTART != user_mem_start
 *   3 not enough user_mem left         4 user_mem arithmetic went wrong
 *   5 a jump returned that never should have
 *   6 create_init_task returned
 */
#ifndef BOOT_LED_H
#define BOOT_LED_H

/* Prelude silence switch.
 *
 * The fast hum used to announce "the proven part of the boot is still intact".
 * Every stage it covered has now been observed on hardware at least once, and
 * the hum cost the observer attention without adding information, so the whole
 * prelude is muted.  The LED stays dark from power-on until the first ML stage
 * pulse, which means the only blinks left in the whole boot are the ones worth
 * counting.
 *
 * The trade-off, accepted deliberately: a regression *before* ml_init is now
 * silent rather than audible, so "power on, no blinks at all, screen dark" has
 * to be read as "the boot chain itself broke" rather than as a crash in ML.
 *
 * Flip this to 0 to bring the hum back; nothing else needs changing. */
#define BOOT_LED_QUIET_PRELUDE 1

/* Master mute for every remaining blink, added once BOOTLOG.TXT proved the
 * card write path works.  The lamp was never a reliable channel on this body
 * (DryOS drives the same LED for SD access and error codes), and the stage
 * pulses cost ~700 ms of busy-wait each, which only widens the window for a
 * timing-sensitive crash.  With this on, the whole boot is silent and the card
 * log is the single source of truth.  Flip to 0 to bring the pulses back. */
#define BOOT_LED_QUIET_ALL 1

/* Card access LED.  Verified: writing LEDON here is what made the first test
 * build light up solid red, so the register is right. */
#define BOOT_LED_ADDR 0xD20B089C
#define BOOT_LED_ON   0xD0002
#define BOOT_LED_OFF  0xC0003

/* One tick is 100000 iterations of a volatile increment.
 *
 * CALIBRATION, measured in the field three times:
 *   - at 45/50 ticks the blink needed 120 fps to resolve  -> 45 ticks < 100 ms
 *   - at 780/850 ticks the blink was visibly long and the gaps felt
 *     "特别长"                                              -> 780 ticks > 1 s
 *   - at 220/220 the whole run felt "一组太慢"               -> 220 ticks too slow
 * Together these bracket one tick at roughly 1.2-1.4 ms.
 *
 * The observer reads this as a COUNT OF GAPS, not as a measurement of blink
 * length, so the blink only has to be long enough to be seen as a pulse and
 * the gap only has to be clearly longer than the blink.  ~160 ms on, ~160 ms
 * off, ~400 ms between groups gives that at roughly double the old speed. */
#define BOOT_LED_ON_TICKS    280
#define BOOT_LED_OFF_TICKS   120
#define BOOT_LED_GAP_TICKS   220
#define BOOT_LED_SEP_TICKS   150
#define BOOT_LED_FAIL_GAP   1800

/* Fast prelude rate, for stage markers that are already proven on hardware:
 * a ~20 ms staccato with almost no gaps, so the whole 1..10 prelude costs
 * about three seconds instead of the better part of ten.  These cannot be
 * counted by eye and do not need to be - they are a "yes, the boot prelude is
 * still intact" hum, nothing more.  Everything the observer actually has to
 * read uses the slow rate above. */
#define BOOT_LED_FAST_ON_TICKS    14
#define BOOT_LED_FAST_OFF_TICKS   14
#define BOOT_LED_FAST_SEP_TICKS   30
#define BOOT_LED_FAST_GAP_TICKS   40

/* The three-blink "this is a failure, not a stage" burst.  Deliberately much
 * faster than a counting blink so the eye reads it as one word rather than
 * three items to count. */
#define BOOT_LED_BURST_ON      40
#define BOOT_LED_BURST_OFF     55
#define BOOT_LED_BURST_GAP    400

static inline void boot_led_delay(int ticks)
{
    static volatile int sink;
    for (int i = 0; i < ticks; i++)
        for (int j = 0; j < 100000; j++)
            sink++;
}

static inline void boot_led_set(unsigned int v)
{
    *(volatile unsigned int *)BOOT_LED_ADDR = v;
}

/** Flash n times, then pause, then return.  Use between boot steps: the count
 *  you see after a hang is the number of the last step that completed. */
static inline void boot_led_mark(int n)
{
    /* Start from a forced-dark separator.  The loader leaves the LED latched
     * ON (cstart never turns it off), so without this the first blink of the
     * very first group would be invisible - the LED would already be lit. */
    boot_led_set(BOOT_LED_OFF);
    boot_led_delay(BOOT_LED_SEP_TICKS);

    for (int i = 0; i < n; i++)
    {
        boot_led_set(BOOT_LED_ON);
        boot_led_delay(BOOT_LED_ON_TICKS);
        boot_led_set(BOOT_LED_OFF);
        boot_led_delay(BOOT_LED_OFF_TICKS);
    }
    boot_led_delay(BOOT_LED_GAP_TICKS);
}

/** Same as boot_led_mark(), but at the fast prelude rate.  Use it for stages
 *  that have already been proven on hardware: it keeps the boot audible
 *  without costing a second per blink.  Do NOT use it for anything the
 *  observer still has to count. */
static inline void boot_led_mark_fast(int n)
{
#if BOOT_LED_QUIET_PRELUDE
    /* Muted on purpose - see BOOT_LED_QUIET_PRELUDE at the top of this file. */
    (void) n;
#else
    boot_led_set(BOOT_LED_OFF);
    boot_led_delay(BOOT_LED_FAST_SEP_TICKS);

    for (int i = 0; i < n; i++)
    {
        boot_led_set(BOOT_LED_ON);
        boot_led_delay(BOOT_LED_FAST_ON_TICKS);
        boot_led_set(BOOT_LED_OFF);
        boot_led_delay(BOOT_LED_FAST_OFF_TICKS);
    }
    boot_led_delay(BOOT_LED_FAST_GAP_TICKS);
#endif
}

/** One single counting pulse at the slow rate.  The tail stages each cost
 *  exactly one of these instead of N blinks in a group, so the observer only
 *  has to count pulses: 1st = stage 21, 2nd = 22, 3rd = 23.
 *
 *  This is the whole point of rev 5.  A group of N blinks forces two skills at
 *  once (count inside the group, then map the group to a stage); a pulse just
 *  accumulates.
 *
 *  Spacing is deliberately regular - dark separator, one blink, one gap - so
 *  the pulses read as a metronome at roughly two per second.  Do NOT insert a
 *  longer gap between these calls, or the "how many pulses" count degrades
 *  straight back into "which group was that". */
static inline void boot_led_tick(void)
{
#if BOOT_LED_QUIET_ALL
    /* muted - see BOOT_LED_QUIET_ALL at the top of this file */
#else
    boot_led_set(BOOT_LED_OFF);
    boot_led_delay(BOOT_LED_SEP_TICKS);

    boot_led_set(BOOT_LED_ON);
    boot_led_delay(BOOT_LED_ON_TICKS);
    boot_led_set(BOOT_LED_OFF);
    boot_led_delay(BOOT_LED_GAP_TICKS);
#endif
}

/* Busy-wait delay, in milliseconds, used only where a syscall-based sleep is
 * itself under suspicion.  It needs no stub at all, so it cannot be broken by
 * a wrong ROM address - the price is that it burns CPU instead of yielding.
 *
 * Calibration is taken from the blink rate below: 220 ticks is ~300 ms, so one
 * tick is ~1.36 ms.  Using one tick per millisecond therefore waits somewhat
 * LONGER than asked for, never shorter, which is the safe direction for a poll
 * interval. */
static inline void boot_busy_ms(int ms)
{
    boot_led_delay(ms);
}

/** Report a failure code and hang.  Repeats forever so it can be re-read.
 *
 *  Layout of one repetition: three fast blinks (error prefix), a pause, then
 *  n slow blinks, then a long dark gap.  The fast prefix is what makes this
 *  unmistakable from a stage marker - no counting required to tell them apart.
 *
 *  noreturn is needed: it lets callers such as my_cstart_entry() be declared
 *  noreturn without GCC complaining that the function may fall through. */
static inline void boot_led_fail(int n) __attribute__((noreturn));
static inline void boot_led_fail(int n)
{
    while (1)
    {
        boot_led_set(BOOT_LED_OFF);
        boot_led_delay(BOOT_LED_SEP_TICKS);

        /* error prefix: three quick blinks */
        for (int i = 0; i < 3; i++)
        {
            boot_led_set(BOOT_LED_ON);
            boot_led_delay(BOOT_LED_BURST_ON);
            boot_led_set(BOOT_LED_OFF);
            boot_led_delay(BOOT_LED_BURST_OFF);
        }
        boot_led_delay(BOOT_LED_BURST_GAP);

        /* the code itself, at the slow counting rate */
        for (int i = 0; i < n; i++)
        {
            boot_led_set(BOOT_LED_ON);
            boot_led_delay(BOOT_LED_ON_TICKS);
            boot_led_set(BOOT_LED_OFF);
            boot_led_delay(BOOT_LED_OFF_TICKS);
        }
        boot_led_delay(BOOT_LED_FAIL_GAP);
    }
}

/** One short "da-da" pair.  Used as a low-noise marker for a step that has
 *  already been proven once (default no-op unless a port opts in). */
static inline void boot_led_pair(void)
{
    for (int i = 0; i < 2; i++)
    {
        boot_led_set(BOOT_LED_ON);
        boot_led_delay(BOOT_LED_BURST_ON);
        boot_led_set(BOOT_LED_OFF);
        boot_led_delay(BOOT_LED_BURST_OFF);
    }
}

#endif
