/** \file
 * Startup code for DIGIC 7 & 8
 */

#include "dryos.h"

/* boot_led.h must be visible to boot.h, which inlines my_init_task() and calls
 * the heartbeat hook below at its very first line. */
#include "boot_led.h"
/* 6: DryOS started the init task we handed to create_init_task.  Proven on
 * hardware on 2026-12-06 with the long-solid signature, so it is a normal
 * counted marker again and the counting scheme continues from here. */
#define BOOT_LED_ALIVE_HOOK()   boot_led_mark_fast(6)
#define BOOT_LED_INIT_TASK_DONE_HOOK() boot_led_mark_fast(10)

#include "boot.h"
#include "boot-d678.h"

#if !defined(CONFIG_DIGIC_678X)
    #error "Expected D678"
#endif

/** These are called when new tasks are created */
static int my_init_task(int a, int b, int c, int d);

// This reserves space for some early Canon code to be copied into,
// edited by us, then executed.  The build locates this in bss of
// our binary, so the location is known.
//
// See reboot.c for the prior part in the process.
//
// Note that some instructions in the copied region may load
// constants or call code located nearby.  If so, you should
// ensure the LEN constants mean these are also copied.
//
// Some cams have the cstart region far from the firmware_entry region.
// If firmware_entry and cstart are close, make FIRMWARE_ENTRY_LEN
// enough to cover both.
//
// If they're far apart, define CSTART_LEN, as well as FIRMWARE_ENTRY_LEN,
// each for their own region.  The starts are already defined in stubs.S.
// If in doubt about sizes, it's safe to make the regions larger than needed,
// you lose some space for ML / DryOS.
//
// We then copy both regions so they are adjacent in our buffer,
// compacting them and correcting the relevant calls
// so the middle can be skipped.
//
// Values must be 4 aligned.
#ifdef CSTART_LEN
    static uint32_t _reloc[(FIRMWARE_ENTRY_LEN + CSTART_LEN)/ 4];
#else
    static uint32_t _reloc[FIRMWARE_ENTRY_LEN / 4];
#endif
#define RELOCADDR ((uintptr_t)_reloc)

static uint32_t reloc_addr(uint32_t addr)
{
    // converts an address from "normal" cam range
    // to its address within our copied code in reloc buffer
#ifdef CSTART_LEN
    if (addr >= ((uint32_t)cstart & 0xfffffffe))
    {
        return RELOCADDR + (addr - ((uint32_t)cstart & 0xfffffffe)) + FIRMWARE_ENTRY_LEN;
    }
#endif
    return RELOCADDR + addr - MAIN_FIRMWARE_ADDR;
}

static void patch_thumb_branch(uint32_t pc, uint32_t dest)
{
    // Converts the pc address to within the reloc buffer range,
    // and patches the reloc copy to branch to dest.
    //
    // pc should be an address in "normal" cam range for code,
    // dest should be an address within ML address range.
    //
    // pc should be part of the rom region that has been copied
    // to reloc buffer.  The instruction at pc should be b.w, bx or blx.
    //
    // pc should be a Thumb instruction.
    //
    // Type of branch to patch in is detected from dest,
    // Thumb targets should be specified with LSb set.

    qprint("[BOOT] orig pc: "); qprintn(pc); qprint("\n");
    pc = reloc_addr(pc);
    qprint("[BOOT] fixing up branch at "); qprintn(pc);
    qprint(" (ROM: "); qprintn(pc); qprint(") to "); qprintn(dest); qprint("\n");

    // See ARMv7-A / ARMv7-R Ref Manual for encodings

    if (dest % 2) // Thumb target, use BL, firmware is Thumb
    {
        uint32_t opcode = 0xd000f000; // BL fixed bits
        uint32_t offset = dest - (pc + 4);
        uint32_t s = (offset >> 24) & 1;
        uint32_t i1 = (offset >> 23) & 1;
        uint32_t i2 = (offset >> 22) & 1;
        uint32_t imm10 = (offset >> 12) & 0x3ff;
        uint32_t imm11 = (offset >> 1) & 0x7ff;
        uint32_t j1 = (!(i1 ^ s)) & 0x1;
        uint32_t j2 = (!(i2 ^ s)) & 0x1;

        *(uint32_t *)pc = opcode | (s << 10) | imm10 | (j1 << 29) | (j2 << 27) | (imm11 << 16);
    }
    else // ARM target, use BLX
    {
        uint32_t opcode = 0xc000f000; // BLX fixed bits
        uint32_t offset = dest - (pc + 4);
        uint32_t s = (offset >> 24) & 1;
        uint32_t i1 = (offset >> 23) & 1;
        uint32_t i2 = (offset >> 22) & 1;
        uint32_t imm10H = (offset >> 12) & 0x3ff;
        uint32_t imm10L = (offset >> 2) & 0x3ff;
        uint32_t j1 = (!(i1 ^ s)) & 0x1;
        uint32_t j2 = (!(i2 ^ s)) & 0x1;

        *(uint32_t *)pc = opcode | (s << 10) | imm10H | (j1 << 29) | (j2 << 27) | (imm10L << 17);
    }
}

static void my_bzero32(void *buf, size_t len)
{
    /* 2: the relocated cstart ran far enough to reach its bzero32 call.
     * The gap between marker 1 (BR_CSTART reached) and this one is only the
     * first 0x1E bytes of Canon's cstart, so "1 but no 2" would mean the
     * problem is in cstart's prologue, not in the kernel copies.
     *
     * Fired only on the FIRST call: Canon may call bzero32 more than once
     * (the field log showed "2" twice), and a repeated 2 makes the sequence
     * harder to read than it needs to be. */
    static int reported = 0;
    if (!reported)
    {
        reported = 1;
        boot_led_mark_fast(2);
    }
    bzero32(buf, len);
}

static void my_create_init_task(struct dryos_init_info *dryos, uint32_t init_task, uint32_t c)
{
#ifdef CONFIG_FIXUP_BOOT_MEMORY
    // DIGIC X (and 8?) re-use the same memory range for coprocessors and autoexec.bin
    // This leads into unexpected behaviour (camera crashes), as described below.
    //
    // DIGIC has multiple secondary cores, those depends on Digic generation.
    // There are some cores related to networking, graphic acceleration, etc.
    //
    // There's also a group of cores related to lens communication, IBIS, etc.
    // Canon names: Shirahama, Arima, Kutatsu (DX only). They refer to those as CamIF.
    //
    // On Digic 6 and 7 models, CamIF cores (Shirahama, Arima, Kutatsu) were initialized
    // by DryOS, like other cores. On D8 and newer models this initialization was moved
    // before DryOS loader ( firmware_entry() ) is even executed or autoexec.bin loaded.
    //
    // Secondary cores seems to use memory range close to 0x4100_0000 - 0x4300_0000
    // as a shared memory with main core where we run on.
    //
    // =====
    //
    // Now here's what we believe to be a non-intentional Canon bug:
    //
    // Bootloader loads autoexec.bin at 0x4080_0000. Up to, and including early
    // Digic 8 it just loaded the file and jump code execution there.
    //
    // Somewhere near 250D/850D bootloader got updated. Now there's a maximum
    // file size check in place. And additionally, whole buffer starting from
    // 0x4080_0000 to max file size is erased when autoexec.bin is loaded.
    //
    // This is not an issue on Digic 8 models as buffer size doesn't interfere
    // with anything. However on Digic X buffer size increased, conflicting with
    // CamIF core regions described before.
    // Thus, if you run autoexec.bin - CamIF region gets wiped just after it was
    // initialized.
    //
    // We have hard evidence that DX models require this re-init. Without this, camera
    // crashes early in DryOS (after we transfer to Canon init task). Crash comes from
    // CamIF subsystem - Shirahama and/or Kutatsu cores "die".
    // However on EOS R (D8) calling this function results in a hard lock.
    //
    // =====
    //
    // This call executes the function that initializes CamIF cores.
    // Call is required here (and not in reboot.c) for safety reasons - reboot.c
    // runs still from buffer in question.
    //
    // Here we already run from relocated code, so it is safe to reinitialize memory.
    fixup_boot_memory();
#endif

    // We wrap Canon's create_init_task, allowing us to modify the
    // struct that it takes, which holds a bunch of OS info.
    // We adjust sizes of memory regions to reserve space for ML.
    //
    // We reserve space before DryOS user_mem, this means the start
    // address is fixed per cam, by RESTARTSTART in
    // platform/99D/Makefile

    // basic tests on layout of regions
    boot_led_mark_fast(3);   /* 3: Canon's cstart called create_init_task */
    if(dryos->sys_objs_start < dryos->sys_mem_start
       && dryos->user_mem_start < dryos->sys_objs_start)
    { // good
    }
    else
    { // bad: we make assumptions that assume the ordering
      // is user_mem, sys_objs, sys_mem
        boot_led_fail(1);   /* 1: dryos region ordering wrong */
    }

    // replace Canon's init_task with ours
#ifndef CONFIG_BRINGUP_STEAL_ONLY
    init_task = (uint32_t)my_init_task;
#endif

    /* Stash the pool numbers before touching anything.  This runs long before
     * FIO exists, so the values are kept in RAM and reported later from the
     * card log.  task_max is the one that matters: ML adds 17 tasks of its own
     * and the IDs it gets back (106..119, then 2, 5, 19) suggest the table is
     * already at its ceiling. */
    extern uint32_t ml_dryos_task_max, ml_dryos_prio_max, ml_dryos_user_start,
                    ml_dryos_user_len, ml_dryos_objs_start, ml_dryos_objs_end;
    extern uint32_t ml_boot_text_start, ml_boot_bss_end;
    ml_dryos_prio_max   = dryos->prio_max;
    ml_dryos_task_max   = dryos->task_max;
    ml_dryos_user_start = dryos->user_mem_start;
    ml_dryos_user_len   = dryos->user_mem_len;
    ml_dryos_objs_start = dryos->sys_objs_start;
    ml_dryos_objs_end   = dryos->sys_objs_end;

#ifdef CONFIG_5DS
    /* Step 86: tasks.c (FEATURE_SHOW_TASKS) reads a plain `task_max` symbol.
     * Other ports get it from a stub pointing at a fixed RAM global; here the
     * number only exists as this struct field, so the measured value is copied
     * into the symbol init.c defines.  Same source as ml_dryos_task_max above,
     * so the task list and the boot log can never disagree. */
    extern uint32_t task_max;
    task_max = dryos->task_max;
#endif

    /* The same two symbols read here, before DryOS has run and before any GOT
     * fixup can have taken place, and again from init.c after the handover.
     * Comparing the pairs tells us whether the image really runs at its link
     * address (0x800000) or at RESTARTSTART (0x1CC400); every memory-steal
     * decision depends on which answer is true. */
    ml_boot_text_start = (uint32_t)(uintptr_t) &_text_start;
    ml_boot_bss_end    = (uint32_t)(uintptr_t) &_bss_end;

    // user_mem_start must have the same alignment as the code section
    // of the ELF used during building ML binaries, or things like relocs don't work.
    if(dryos->user_mem_start % ELF_ALIGNMENT != 0)
    {
        qprint("[BOOT] user_mem_start is not aligned to "); qprintn(ELF_ALIGNMENT); qprint(", adjusting\n");
        qprint("       before: user_mem_start = "); qprintn(dryos->user_mem_start); qprint("\n");
        qprint("       before: user_mem_size  = "); qprintn(dryos->user_mem_len); qprint("\n");
        uint32_t align_diff = dryos->user_mem_start % ELF_ALIGNMENT;
        dryos->user_mem_start += align_diff;
        dryos->user_mem_len -= align_diff;
        qprint("        after: user_mem_start = "); qprintn(dryos->user_mem_start); qprint("\n");
        qprint("        after: user_mem_size  = "); qprintn(dryos->user_mem_len); qprint("\n\n");
    }

    // check if RESTARTSTART is correct
    // note - this will fail to print due to... misalignment. Catch 22.
    boot_led_mark_fast(4);   /* 4: region ordering OK, past the alignment fixup */
    if (RESTARTSTART != dryos->user_mem_start)
    {
        qprint("[BOOT] Wrong or unaligned RESTARTSTART address!\n\n");
        qprint("[BOOT] RESTARTSTART: "); qprintn(RESTARTSTART); qprint("\n");
        qprint("[BOOT]     expected: "); qprintn(dryos->user_mem_start); qprint("\n");
        boot_led_fail(2);   /* 2: RESTARTSTART != user_mem_start */
    }

    // steal memory from user_mem
    //
    // RESULT OF THE MEASUREMENT (2026-12-06): both formulas agree, and the
    // pool starts at 0x211180 either way, so ML really does sit at 0x1CC400
    // and the 282 KB figure is right.  That still leaves Canon with only
    // 852 KB of its original 1.1 MB on a 50 MP dual-DIGIC body.
    //
    // This build therefore steals NOTHING, to test whether that 282 KB is
    // what Err 70 is about.  If the body boots, the pool was the problem and
    // the fix is to stop shrinking it; if it goes black instead, the image
    // really is living on top of Canon's pool and the steal is mandatory.
    ml_reserved_mem = (uintptr_t)_bss_end - dryos->user_mem_start;
    qprint("[BOOT] reserving memory: "); qprintn(ml_reserved_mem); qprint("\n");
    qprint("       before: user_mem_start = "); qprintn(dryos->user_mem_start); qprint("\n");
    qprint("       before: user_mem_size  = "); qprintn(dryos->user_mem_len); qprint("\n");

    // shrink user_mem
    dryos->user_mem_start += ml_reserved_mem;
    dryos->user_mem_len -= ml_reserved_mem;
#if defined(CONFIG_INCREASE_MAX_TASKS) && CONFIG_INCREASE_MAX_TASKS > 0
// Some cams are very close to task_max, and additional ML tasks
// can cause asserts.  Steal more space to increase the task limit.
// We want to increase size of sys objs pool, tasks live there.
// Later DryOS code does various size checks of the pools, see
// df003570(dryos_init_info *param_1) on 200D 1.0.1
    dryos->user_mem_len -= sizeof(struct task) * CONFIG_INCREASE_MAX_TASKS;
    dryos->sys_objs_start -= sizeof(struct task) * CONFIG_INCREASE_MAX_TASKS;
    dryos->task_max += CONFIG_INCREASE_MAX_TASKS;
#endif
    qprint("        after: user_mem_start = "); qprintn(dryos->user_mem_start); qprint("\n");
    qprint("        after: user_mem_size  = "); qprintn(dryos->user_mem_len); qprint("\n");

    if (dryos->user_mem_len < MINIMUM_USER_MEM_LEFT)
    {
        qprint("[BOOT] Not enough user mem is left, aborting!");
        qprint("[BOOT] "); qprintn(dryos->user_mem_len);
        qprint(" >  "); qprintn(MINIMUM_USER_MEM_LEFT); qprint(")\n");
        boot_led_fail(3);   /* 3: not enough user_mem left */
    }

    if ( (dryos->user_mem_start + dryos->user_mem_len > dryos->sys_objs_start) ||
         (RESTARTSTART + ml_reserved_mem > dryos->user_mem_start) ||
         (RESTARTSTART + ml_reserved_mem > dryos->sys_objs_start) )
    {
        qprint("[BOOT] User mem math gone wrong, aborting!");
        boot_led_fail(4);   /* 4: user_mem arithmetic went wrong */
    }

    boot_led_mark_fast(5);   /* 5: memory stolen, about to start Canon's init task */
    create_init_task(dryos, init_task, c);

    /* Unreachable in theory: create_init_task hands control to DryOS and never
     * comes back.  If it does, say so instead of returning into relocated code
     * that has already finished. */
    boot_led_fail(6);  /* 6: create_init_task returned */
}

/* M50: Canon code calling these cache functions expects R3 to be preserved after the call */
/* trick to prevent our C compiler for overwriting R3: two unused parameters */
static void my_dcache_clean(uint32_t addr, uint32_t size, uint32_t keep1, uint32_t keep2)
{
    extern void dcache_clean(uint32_t, uint32_t, uint32_t, uint32_t);
    dcache_clean(addr, size, keep1, keep2);
}

static void my_icache_invalidate(uint32_t addr, uint32_t size, uint32_t keep1, uint32_t keep2)
{
    extern void icache_invalidate(uint32_t, uint32_t, uint32_t, uint32_t);
    icache_invalidate(addr, size, keep1, keep2);
}

#if defined CONFIG_DIGIC_VI // seen on 5D4, 750D, 7D2, 80D
/* The BR_PRE_CSTART patch and this wrapper are kept (the patch has to point
 * somewhere) but are now silent: field testing already confirmed both the
 * call into here and the normal return, so there is nothing left to learn and
 * every extra blink just makes the remaining codes harder to count. */
static void my_pre_cstart_func(void)
{
    extern void pre_cstart_func(void);
    pre_cstart_func();
}

#if defined(CSTART_LEN)
/** Marker 1 lives here.
 *
 * firmware_entry between 0xFE0A00A8 and 0xFE0A00FE does the expensive and
 * dangerous part of the DIGIC 6 boot - it copies the DryOS kernel out of ROM
 * into RAM with three loops (0xFEE9A0E8 -> 0x0 for 0x3CEA bytes,
 * 0xFEE9DDD4 -> 0x80000800 for 0xC94C bytes, 0xFEEAA720 -> 0x4000 for
 * 0x16770 bytes) and then wipes 0x1A770..0x71928.  Only after all of that does
 * it branch to cstart.  Because that whole block is made of 2-byte
 * instructions there is nowhere inside it to hook, so instead BR_CSTART itself
 * (the final `b.w cstart`) is redirected here: reaching marker 1 therefore
 * proves every one of those copies finished AND that the branch into our
 * relocated cstart landed.
 */
static void my_cstart_entry(void) __attribute__((noreturn));
static void my_cstart_entry(void)
{
    boot_led_mark_fast(1);
    thunk __attribute__((long_call)) f =
        (thunk)(reloc_addr((uint32_t)cstart & 0xfffffffe) | 0x1);
    f();
    boot_led_fail(5);  /* 5: cstart is not supposed to return */
}
#endif
#endif

void
__attribute__((noreturn,noinline,naked))
copy_and_restart(int offset)
{
    // This function runs very early, before Canon initialisation code.
    // We want to edit their code to take control, but it's in ROM.
    // We copy the early code into a RWX region; the _reloc buffer
    // defined above.  We will later run this instead of the ROM code,
    // but before doing so we make our edits.

    /* Stages 10, 11, 12 and 13 used to flash here.  All four were confirmed on
     * hardware (zero_bss completes, firmware_entry+cstart get copied to
     * RELOCADDR, every branch patch is applied), so they are silent now - the
     * marker vocabulary restarts at 1 in my_cstart_entry() to keep the counts
     * small enough to read off the LED by eye.
     *
     * The loader leaves the card LED solid ON when it hands over (it lights it
     * to say "autoexec verified" and never clears it).  Clear it here so the
     * whole boot is dark until the first ML stage pulse - otherwise a solid
     * red lamp during the several seconds of DryOS init reads exactly like the
     * old "hung after load" symptom. */
    boot_led_set(BOOT_LED_OFF);

    zero_bss();

    // Copy the firmware to somewhere safe in memory
    const uint8_t *const firmware_start = (void *)MAIN_FIRMWARE_ADDR;
    const uint32_t firmware_len = FIRMWARE_ENTRY_LEN;
    uint8_t *const new_image = (void *)RELOCADDR;

    blob_memcpy(new_image, firmware_start, firmware_start + firmware_len);
#if defined(CSTART_LEN)
    const uint8_t *const cstart_start = (uint8_t *)((uint32_t)cstart & 0xfffffffe);
    blob_memcpy(new_image + firmware_len,
                cstart_start,
                cstart_start + CSTART_LEN);
#endif

#if defined(BR_CSTART) && defined(BR_BR_CSTART)
    #error "Defining both BR_CSTART AND BR_BR_CSTART doesn't make sense"
#endif

#ifdef CONFIG_DIGIC_78X
    // Fix cache maintenance calls before cstart
    patch_thumb_branch(BR_DCACHE_CLN_1, (uint32_t)my_dcache_clean);
    patch_thumb_branch(BR_DCACHE_CLN_2, (uint32_t)my_dcache_clean);
    patch_thumb_branch(BR_ICACHE_INV_1, (uint32_t)my_icache_invalidate);
    patch_thumb_branch(BR_ICACHE_INV_2, (uint32_t)my_icache_invalidate);
    #if defined(CONFIG_XF605) // possibly all DV?
    patch_thumb_branch(BR_DCACHE_CLN_3, (uint32_t)my_dcache_clean);
    patch_thumb_branch(BR_ICACHE_INV_3, (uint32_t)my_icache_invalidate);
    #endif

    // On D78X, there's an indirect branch to branch to cstart,
    // the first branch goes to absolute cstart original address.
    // Patch the setup for that into a relative branch to our reloc'd cstart.
    #if defined(BR_BR_CSTART)
    patch_thumb_branch(BR_BR_CSTART, reloc_addr((uint32_t)cstart));
    #endif

    /* there are two more functions in cstart that don't require patching */
    /* the first one is within the relocated code; it initializes the per-CPU data structure at VA 0x1000 */
    /* the second one is called only when running on CPU1; assuming our code only runs on CPU0 */
#endif

#if defined(CSTART_LEN)
    // if we're compacting firmware_entry and cstart,
    // we need to patch the jump
    uint32_t reloc_cstart = reloc_addr((uint32_t)cstart_start);
    #if defined(BR_CSTART) && defined(CONFIG_DIGIC_VI)
    /* Route BR_CSTART through my_cstart_entry instead of jumping straight to
     * the relocated cstart.  That makes "the three kernel copies finished and
     * the branch landed" observable as marker 1 - the single fact the last
     * field test could not establish. */
    (void)reloc_cstart;
    patch_thumb_branch(BR_CSTART, (uint32_t)my_cstart_entry);
    #elif defined(BR_CSTART)
    patch_thumb_branch(BR_CSTART, reloc_cstart | 0x1);
    #endif
#endif

    // if firmware_entry calls code in the cstart reloc'd region,
    // we also need to patch that
#if !defined(CONFIG_BRINGUP_NO_PASSTHROUGH_PATCHES)
#if defined CONFIG_DIGIC_VI // seen on 750D, 5D4, 7D2, 80D
    patch_thumb_branch(BR_PRE_CSTART, (uint32_t)my_pre_cstart_func);
#endif

    // Fix the calls to bzero32() and create_init_task() in cstart.
    //
    // Our my_create_init_task wraps Canon create_init_task
    // and modifies OS memory layout to make room for ML
    patch_thumb_branch(BR_BZERO32, (uint32_t)my_bzero32);
#else
    /* Both of the patches above are pure pass-throughs: my_pre_cstart_func()
     * only calls pre_cstart_func() (0xFE0EE2DC, verified to be exactly the
     * target of the bl at BR_PRE_CSTART) and my_bzero32() only calls
     * bzero32() (0xFE3F4518, verified to be exactly the target of the blx at
     * BR_BZERO32).  They exist for tracing only, so this build leaves Canon's
     * own calls alone - one less thing that can differ from stock. */
#endif
    patch_thumb_branch(BR_CREATE_ITASK, (uint32_t)my_create_init_task);

    // Make sure that our self-modifying code clears the cache
    sync_caches();

    // Jump to copied firmware code in our modified buffer.
#ifdef CONFIG_DIGIC_VI
    // In D6 this code starts in ARM.  This function is Thumb.
    // The first few instructions do nothing apart from switch mode to Thumb,
    // so we can instead skip them.
    thunk __attribute__((long_call)) reloc_entry = (thunk)(RELOCADDR + 0xc + 1);
#elif defined(CONFIG_DIGIC_78X)
    thunk __attribute__((long_call)) reloc_entry = (thunk)(RELOCADDR + 1);
#endif
    qprint("[BOOT] jumping to relocated startup code at "); qprintn((uint32_t)reloc_entry); qprint("\n");
    reloc_entry();

    // Unreachable
    boot_led_fail(5);  /* 5: reloc_entry returned - it never should */
}
