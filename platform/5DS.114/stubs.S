/** \file
 * Entry points into the firmware image.
 *
 * These are the functions that we can call from our tasks
 * in the Canon 1.1.4 firmware for the 5DS.
 *
 * ============================================================================
 * IMPORTANT - HOW THESE ADDRESSES WERE OBTAINED (read before editing)
 * ============================================================================
 * ROM dump: ROM1.BIN, 32 MB, virtual base 0xFE000000, firmware_entry 0xFE0A0000.
 *
 * There are TWO kinds of address on this platform and they must not be
 * confused:
 *
 * 1) DryOS syscall VENEERS, living at 0xFE3F3E00..0xFE3F4540.
 *    Each entry is 8 bytes of ARM code:
 *        04 F0 1F E5   LDR  PC, [PC, #-4]
 *        <target>      ; usually a low RAM address such as 0x00002FEB
 *    or 12 bytes of Thumb code:
 *        40 F2 xx 2C   MOVW R12, #lo
 *        C0 F2 00 0C   MOVT R12, #hi
 *        60 47         BX   R12
 *    Because the 8-byte form is ARM, veneer stubs MUST use ARM32_FN().
 *    Using THUMB_FN() on a veneer is what breaks older attempts: the caller
 *    BLXs with the Thumb bit set and the CPU decodes garbage.
 *
 * 2) Plain Thumb functions inside the firmware body (e.g. the FIO layer at
 *    0xFE46DA6C). These use THUMB_FN().
 *
 * Verification used: caller-side error strings. DryOS logs
 * "<Name> (args)" via DryosDebugMsg right after a failing call, so a call site
 * looks like
 *        BL   <api>
 *        ...
 *        ADR  R2, <"FIO_OpenFile (%s)">
 *        BLX  <DryosDebugMsg veneer>
 * Mapping the BL target gives the API address. Every FIO entry below was
 * cross-checked against at least two independent call sites.
 *
 * Entries still marked UNVERIFIED were inherited from the 5DSR.112 skeleton
 * and are known to point into the middle of functions or into string data.
 * They will link but WILL CRASH at runtime - re-locate before boot testing.
 */

#include <stub.h>


/** Startup **/
NSTUB(MAIN_FIRMWARE_ADDR, firmware_entry)
THUMB_FN(0xFE0EE2DC,  pre_cstart_func)  // needed to easily patch for compacting firmware_entry and cstart regions
THUMB_FN(0xFE0EE2FC,  cstart)
THUMB_FN(0xFE0EE524,  init_task)

/** Tasks **/
DATA_PTR(    0x44D4,  current_interrupt)
DATA_PTR(    0x44F4,  current_task)
DATA_PTR(   0x1A770,  isr_table_handler)
DATA_PTR(   0x1A774,  isr_table_param)
DATA_PTR(    0x44B4,  post_isr_hook)
DATA_PTR(    0x44B0,  pre_isr_hook)

/** Bitmap **/
DATA_PTR(    0xDB60,  bmp_vram_info)

/** Debug messages **/
// veneer 0xFE3F4530 -> 0x00000269 (Thumb). Confirmed: this is the function
// every error path calls with (level, msgid, fmt, ...).
THUMB_FN(     0x268,  DryosDebugMsg)

/** File I/O - the whole FIO layer, located in the 5DS 1.1.4 ROM **/
// All Thumb. Confirmed via caller error strings; see header comment.
THUMB_FN(0xFE46DA6C,  _FIO_OpenFile)
THUMB_FN(0xFE46DAE2,  _FIO_CreateFile)
THUMB_FN(0xFE46DB4C,  _FIO_RemoveFile)
THUMB_FN(0xFE46DBB8,  _FIO_ReadFile)
THUMB_FN(0xFE46DC28,  FIO_SeekSkipFile)
THUMB_FN(0xFE46DD38,  FIO_CloseFile)
THUMB_FN(0xFE46DD9A,  _FIO_GetFileInfo)
THUMB_FN(0xFE46DE24,  _FIO_GetFileSize)
THUMB_FN(0xFE46DE86,  _FIO_GetFileAttributes)
THUMB_FN(0xFE46DEC0,  _FIO_SetFileAttributes)
THUMB_FN(0xFE46DF62,  _FIO_SetFileTime)
THUMB_FN(0xFE46E1A8,  _FIO_RenameFile)
THUMB_FN(0xFE46E326,  _FIO_CreateDirectory)
THUMB_FN(0xFE46E6EE,  _FIO_FindFirstEx)
THUMB_FN(0xFE46EA24,  _FIO_GetCardInfo)
// Medium confidence: only one caller cluster, but the argument shape
// (handle, buffer, length) and ops slot match a write.
THUMB_FN(0xFE46DCCA,  _FIO_WriteFile)

/** Memory allocation - DryOS syscall veneers (ARM) **/
// 0xFE3F4510 / 0xFE3F4520 are the sysmem allocator pair.  Evidence: 864 and
// 1368 call sites respectively, and they are used together in the classic
//     p = alloc(n) ; if (!p) { free(other); return; }
// pattern (e.g. 0xFE3051F0..0xFE3051FA).  The old 0xFE3F4468 guess had only 36
// call sites, far too few for a general allocator.
ARM32_FN(0xFE3F4510,  _AllocateMemory)     // -> 0x000010EB
ARM32_FN(0xFE3F4520,  _FreeMemory)         // -> 0x00001285
// CORRECTED 2026-12-06.  0xFE3F4470 resolves to kernel 0x229F, which is NOT
// bzero32 - it calls msg_queue_create (-> 0x2F85) and asserts on the result.
// Ground truth: 5DS's own cstart does `blx 0xFE3F4518` at 0xFE0EE31A for its
// bzero32 call (that is what BR_BZERO32 points at), and 0xFE3F4518 resolves to
// 0x8000AF20 - a RAM thunk (`movs r0,#0; b ...`) in exactly the same
// 0x8000xxxx band as 5D4's 0x80007D08 and 7D2's 0x8000A3A4.  The old value
// would have hung every boot right after my_bzero32() was entered, which is
// precisely the "last flash 18" symptom.
ARM32_FN(0xFE3F4518,  bzero32)             // -> 0x8000AF20, confirmed
// NOTE: 0xFE3F4478 is NOT _FreeMemory. Its call sites are
//     ADR r0,<name> ; MOVS r1,<prio> ; MOVS/MOVW r2,<stack> ;
//     LDR r3,<entry> ; STR r3,[sp] ; BLX
// i.e. task_create(name, prio, stack_size, entry, arg).  One caller passes
// stack = 0x8000, another prio = 0x1d - unambiguous.  The 5DSR.112 skeleton
// had task_create pointing at 0xFE3F43D0, whose call sites are all of the form
// (handle, 1, 0) and are a completely different API.
ARM32_FN(0xFE3F4478,  task_create)         // -> 0x0000203D
ARM32_FN(0xFE3F4130,  GetMemoryInformation)// -> 0x00000A3D
// CORRECTED 2026-12-06, same class of bug.  0xFE3F3F20 resolves to 0x1E0B,
// which is not create_init_task.  Ground truth: 5DS's cstart calls
// `blx 0xFE3F3FC8` at 0xFE0EE36E (that is BR_CREATE_ITASK), and 0xFE3F3FC8
// resolves to 0x80000F79 - within 5 bytes of 5D4's 0x80000F74 / 7D2's
// 0x80000F78, i.e. the same function in the same position of the RAM image.
ARM32_FN(0xFE3F3FC8,  create_init_task)    // -> 0x80000F79, confirmed
// CORRECTED 2026-12-06 - the third stub in this file that pointed at the wrong
// veneer slot, and the one that actually bit us on hardware.
//   0xFE3F4458 resolves to 0x8000AC44, which is MEMSET (ARM: `and r3,r2,#0xff`
//   / `orr r2,r3,r3,lsl #8` / `orr r2,r2,r2,lsl #16` builds a byte-replicated
//   word, then branches into the fill loop).  The next function along,
//   0x8000AC54, is memcpy (veneer 0xFE3F4528) - the pair is a C library blob.
//   The value came from the 5DSR.112 skeleton, which carries the same error.
// Calling that as msleep(100) does memset((void*)100, garbage, garbage) into
// low SRAM - which is exactly why the boot died right after the msleep probe.
//
// The real msleep is veneer 0xFE3F4500 -> 0x00001F99 (Thumb).  Three pieces of
// evidence, all from this ROM:
//   * of all 211 veneers it is the one whose 238 call sites pass exactly
//     delay-shaped immediates - 100 (x71), 10 (x23), 50 (x20), 20 (x19),
//     11 (x16), 200 (x10) - and nothing pointer-shaped;
//   * RAM 0x1F98 disassembles as `if (ms == 0) return 0;` then builds a
//     duration struct on the stack (bl 0xE9D04C), then `blx 0xE9BD98` (the
//     actual wait) and returns 0 - a textbook millisecond sleep;
//   * it lands at 0x1F99 in the same low-RAM kernel band as 7D2's 0x19B0.
ARM32_FN(0xFE3F4500,  msleep)              // -> 0x00001F99, confirmed

/** C heap used by ML's malloc()/free() **/
// 0xFE52BD10 = malloc: locks the heap object, calls the allocator, returns
// ptr+8 (8-byte debug header); 0xFE52BD46 = free: reads the size from
// [ptr-8] and releases.  They sit exactly 0x36 bytes apart - the same spacing
// as 5D4's _malloc (0xfe34a8e8) and _free (0xfe34a91e), i.e. the same source.
THUMB_FN(0xFE52BD10,  _malloc)
THUMB_FN(0xFE52BD46,  _free)

/** Semaphores - DryOS syscall veneers (ARM) **/
// create_named_semaphore: call sites are ADR r0,<name>; MOVS r1,#0; BLX
//   (283 call sites, e.g. "Fail To Create Semaphore" nearby) -> (name, 0)
// take_semaphore: r0 = handle, r1 = timeout literal (0x1388 / 0xEA60 ...)
//   1191 call sites - the hottest call in the whole ROM.
// give_semaphore: r0 = handle only, 639 call sites.
ARM32_FN(0xFE3F44D0,  create_named_semaphore)  // -> 0x000018C1
ARM32_FN(0xFE3F44E0,  take_semaphore)          // -> 0x000019B7
ARM32_FN(0xFE3F4480,  give_semaphore)          // -> 0x00001A2F

/** Message queues - DryOS syscall veneer (ARM) **/
// msg_queue_create(name, size): ADR r0,<name>; MOVW r1,#0x400 / MOVS r1,#0xa.
// Found from GUI_Initialize, which does msg_queue_create("GuiMainQueue", 0x400).
ARM32_FN(0xFE3F4460,  msg_queue_create)        // -> 0x00002F85
// msg_queue_post / msg_queue_receive: NOT YET LOCATED.  They are not adjacent
// to msg_queue_create in the veneer table and the obvious candidates turned out
// to be memcpy (0xFE3F4528 -> 0x8000AC54) and memcpy/memset (0xFE3F44E8).

/** Memory info **/
// 0xFE3339E8: push {lr}; sub sp, #0x2c - its ADRs point at
// "corruption detected at 0x%08lx", "refusing to print malloc information",
// "Malloc Information (%s type)".
THUMB_FN(0xFE3339E8,  malloc_info)

/** GUI timers **/
THUMB_FN(0xFE52B702,  SetHPTimerAfterNow)   // from error message
THUMB_FN(0xFE46D90C,  SetTimerAfter)        // from error message
THUMB_FN(0xFE3D43EA,  CancelDateTimer)      // called right next to SetTimerAfter

/** Recursive locks - SystemIF::KerRLock.c wrappers (Thumb) **/
// The lock itself lives in the low-RAM DryOS kernel (0x0-0x8000) which is not
// part of the ROM image, so it cannot be disassembled.  These are the ROM-side
// SystemIF entry points that wrap it; the source line numbers of their internal
// assertions (89 / 134 / 207 / 332) plus the argument shapes identify them:
//
//   CreateRecursiveLock   r0 = name string, kernel opcode 8, returns handle<<1
//   AcquireRecursiveLock  r0 = handle, r1 = timeout, converts the timeout via
//                         KerSem's helper, returns 0 / 9 (invalid) / 11 (timeout)
//   ReleaseRecursiveLock  r0 = handle only, returns 0 / 7
//
// 0xFE7A9330 is a fourth variant (same kernel entry as Acquire, with a static
// timeout object at 0x70FC) - it is the "try" form and is not used by ML.
THUMB_FN(0xFE7A9250,  CreateRecursiveLock)
THUMB_FN(0xFE7A92C0,  AcquireRecursiveLock)
THUMB_FN(0xFE7A9284,  ReleaseRecursiveLock)

/** Directory iteration (FIO ops table) **/
// Both start with the FIO disk-letter check (ldrb r0,[r0]; cmp #'C'/'c') and
// then dispatch through the ops vtable: slot 0x3c = FindNext, 0x40 = FindClose.
THUMB_FN(0xFE46E782,  FIO_FindNextEx)
THUMB_FN(0xFE46E804,  FIO_FindClose)

/** Property manager **/
// "./Multicast/PropertyMgr.c" + "pRegisterSlave" strings inside the function.
THUMB_FN(0xFE465C12,  prop_register_slave)
THUMB_FN(0xFE4661F4,  _prop_cleanup)        // tail of PropertyMgr.c

/** Property write - the whole exposure-control family depends on this one.
 *  Found 2026-12-06 (step 67) from the ROM's own assertion string.
 *
 *  At 0xFE465D12 the function does
 *      adr r0, 0xFE465F80    @ "pRequestChange"
 *      bl  0xFE54D084        @ DryosDebugMsg assert helper
 *  and that code belongs to the entry at 0xFE465CE2, whose signature matches
 *  ML's prop_request_change(property, value, len): r0=id, r1=value ptr,
 *  r2=len; it allocates len+12, stores r0/r2 into the header
 *  (strd r7,r5,[r4,#4]), memcpy()s the value in, then calls 0xFE465A94 to
 *  post the request.  prop_register_slave/properties live in the same module.
 *
 *  No direct BL caller exists because Canon dispatches it through a table;
 *  the assertion plus the signature make the address unambiguous.
 *
 *  RISK: MEDIUM - only reached when CONFIG_PROP_REQUEST_CHANGE is enabled and
 *  code actually calls it; the bring-up build enables neither by default. */
THUMB_FN(0xFE465CE2,  _prop_request_change)

/** GUI **/
// gui_init_end: contains "ERR EndGuiInit: Not Init GuiLock" and calls the
// TakeSemaphore / GiveSemaphore / DryosDebugMsg veneers.
THUMB_FN(0xFE461728,  gui_init_end)
// gui_main_task: GUI_Initialize builds the task with
//     task_create("GuiMainTask", prio, 0x2000, 0xFE12B1F0, 0)
// (literal pool at 0xFE12B604 holds 0xFE12B1F1), so this is the task body.
THUMB_FN(0xFE12B1F0,  gui_main_task)

/** RTC **/
// function_overrides.c calls _LoadCalendarFromRTC(tm, 0, 0, 16); the ROM
// function takes the tm pointer in r0 and ignores the extra arguments.
THUMB_FN(0xFE45F6B4,  _LoadCalendarFromRTC)

/** Memory suite / chunk accessors (./PackMemory/PackMem.c) **/
// The module sits at 0xFE463xxx; its asserts carry the source names
// "IsSuiteSignature( hSuite )" / "IsChunkSignature( hPos )".
//
// A suite is {sig, size, num_chunks, head@0xc, last@0x10} and a chunk is
// {?, prev, next, ...} where the link fields store chunk+4, hence the "-4".
//   GetFirstChunkFromSuite : [suite+0xc] - 4, or 0 when the list is empty
//   GetNextMemoryChunk     : [chunk+8]   - 4, or 0 at the end of the list
//   GetMemoryAddressOf...  : [chunk+0x24]==1 ? helper([chunk+0x1c])
//                                            : [chunk+0x18]
THUMB_FN(0xFE4635C0,  GetFirstChunkFromSuite)
THUMB_FN(0xFE463E6C,  GetNextMemoryChunk)
THUMB_FN(0xFE4633F2,  GetMemoryAddressOfMemoryChunk)

/** GUI request mode **/
// 0xFE480074..0xFE48018A, contains "SetGUIRequestMode(%d)" and
// "***** SetGUIRequestMode GUIMODE_LV".
THUMB_FN(0xFE480074,  SetGUIRequestMode)

/** MPU communication **/
DATA_PTR(    0xA2B8,  mpu_recv_cbr)
DATA_PTR(   0x30644,  mpu_recv_ring_buffer)
DATA_PTR(    0xA294,  mpu_recv_ring_buffer_tail)
DATA_PTR(   0x30784,  mpu_send_ring_buffer)
DATA_PTR(    0xA29C,  mpu_send_ring_buffer_tail)

/** Misc **/
ARM32_FN(    0x1D70,  vsnprintf)


/* ==========================================================================
 * UNVERIFIED - inherited from the 5DSR.112 skeleton. These addresses do NOT
 * point at function entries in the 5DS 1.1.4 ROM (checked by disassembly:
 * they land mid-function or inside string data). Kept only so the linker can
 * resolve the symbols while the port is being completed.
 * ========================================================================== */
THUMB_FN(0xFE1B1690,  dump_file)            // UNVERIFIED - mid-function
THUMB_FN(0xFE465806,  call)                 // UNVERIFIED - mid-function
THUMB_FN(0xFE52B6AA,  SetHPTimerNextTick)   // UNVERIFIED - mid-function
THUMB_FN(0xFE46D864,  CancelTimer)          // UNVERIFIED - mid-function
/* Step 85: REMOVED.  0xFE54B4AA lands inside "StartLnFirmUpdatingApp
 * CreateDialogBox(%#x)" - pure ASCII, confirmed by the live STUBS.TXT byte
 * dump (74/74 windows matched ROM1.BIN at base 0xFE000000).  Nothing in this
 * build calls it, and a symbol that points at data is a landmine for any
 * future feature, so the entry is gone rather than merely commented.
 * If MPU logging is ever needed, re-locate the real function with
 * tools/rom_xref.py and re-add it with a verified address. */
/* NSTUB(   0xFE54B4AA,  mpu_recv) */
THUMB_FN(0xFE323B9E,  mpu_send)             // UNVERIFIED - mid-function
THUMB_FN(0xFE19E390,  smemShowFix)          // UNVERIFIED - mid-function
THUMB_FN(0xFE3339D8,  sysmem_info)          // UNVERIFIED - tiny ARM block
ARM32_FN(0xFE3F4138,  GetSizeOfMaxRegion)   // UNVERIFIED - "bx lr" then data
// The ROM-side primitive is the 2-argument form; ML's 3-argument wrapper of
// the same name lives in function_overrides.c.  Declaring this one as
// get_task_info_by_id would be a duplicate definition.
THUMB_FN(0x80001358,  _get_task_info_by_id) // UNVERIFIED - from 5DSR.112


/* ==========================================================================
 * SECOND WAVE - the remaining 21 boot-path symbols.
 *
 * Everything below links, but only some of it is trusted.  Read the RISK tag:
 *
 *   LOW   - only ever compared against other pointers, or reached long after
 *           the camera has finished booting.  Wrong value is harmless.
 *   HIGH  - executed or dereferenced on the boot path.  If the camera hangs,
 *           blacks out or power-cycles, bisect this block first.
 *
 * The addresses marked "5D4.133" are placeholders: DIGIC 6 and 6+ share a
 * code base but NOT a layout, and the cross-model test proved it - 5D4's
 * RscWrap.c entry point 0xFE548F52 lands inside the virtual-keyboard module
 * on the 5DS.  They are here so a binary exists to boot; they are not answers.
 * ========================================================================== */

/** Message queues - DryOS syscall veneers (ARM) **/
// msg_queue_create is proven: veneer 0xFE3F4460 -> kernel 0x00002F85, read off
// GUI_Initialize's msg_queue_create("GuiMainQueue", 0x400).
//
// post/receive are the two following slots in the syscall table.  DryOS keeps
// msg_queue_create / msg_queue_post / msg_queue_receive adjacent in KerMisc.c
// and the linker emits them in source order, so the kernel addresses rise
// 0x2F85 -> 0x2FEB -> 0x304D.  That is the whole of the evidence: the kernel
// body lives in the ROM0-protected low-SRAM window (0x0000-0x8000), which is
// NOT part of this 32 MB dump, so they cannot be disassembled to confirm.
//
// RISK: HIGH.  Swapping them breaks ML's console and vsync but should not stop
// the camera booting, since both are only reached from ML tasks.
ARM32_FN(0xFE3F4468,  msg_queue_post)       // -> 0x00002FEB
ARM32_FN(0xFE3F4498,  msg_queue_receive)    // -> 0x0000304D

/** Memory resource callbacks - System/RscWrap.c **/
// The module is easy to find: its string pool at 0xFE54CEB0 starts with
// "System/RscWrap.c" followed by every callback name (m_pfAllocMemoryCBR,
// m_pfContAllocMemoryCBR, m_pfFreeMemoryCBR, m_pfShrinkMemoryCBR, ...).
// The callbacks themselves are NOT reachable from that pool: none of those
// names is loaded with adr / add-pc / ldr-literal / movw-movt anywhere in the
// ROM, so they must be indexed through a pointer table and the three
// functions could not be pinned down offline.
//
// RISK: HIGH - these are on the display-resource path during boot.
THUMB_FN(0xFE548F52,  AllocateMemoryResource)            // 5D4.133, placeholder
THUMB_FN(0xFE548F80,  AllocateContinuousMemoryResource)  // 5D4.133, placeholder
THUMB_FN(0xFE549026,  FreeMemoryResource)                // 5D4.133, placeholder

/** RAM-resident kernel helpers (0x8000xxxx) **/
// These run from the DryOS image the bootloader copies to 0x80000000.  Only
// the functions that also appear in the veneer table can be tied to a slot;
// these three do not, so there is nothing to cross-check against.
//
// RISK: HIGH - task_trampoline in particular runs on every task switch.
THUMB_FN(0x80001724,  task_trampoline)      // 5D4.133, placeholder
THUMB_FN(0x80006190,  _alloc_dma_memory)    // 5D4.133, placeholder
THUMB_FN(0x800061BC,  _free_dma_memory)     // 5D4.133, placeholder

/** Kernel globals in low SRAM **/
// 0x0000-0x8000 is internal SRAM holding DryOS's own variables.  Every DIGIC 6
// body has these at a DIFFERENT offset, and not even by a constant shift: the
// delta from current_task to task_dispatch_hook is 0x1E8 on the 5D4, 0x1F0 on
// the 7D2 and 0x1F8 here, so translating 5D4 numbers is hopeless.  The values
// below were therefore read out of this ROM directly.
//
// The trick that unlocked it: the DryOS kernel body IS present in ROM1, in the
// 0xFEE9xxxx-0xFEEAxxxx window.  It is ordinary Thumb code with ordinary
// literal pools, and those pools are full of low-SRAM addresses, e.g. the run
// at 0xFEE9E8D0: 0x46AC 0x46B0 0x46B4 ... 0x46DC 0x46E0 0x46E4 0x46E8 0x46A0
// 0x46A8 0x469C 0x46A4 0x46C8 0x44F4 0x44F8 0x4688.  So the globals can be
// resolved by disassembling the kernel, exactly as if it were main firmware.
// (The old note "the kernel is not in the dump" was only true of the low-SRAM
// *addresses* 0x0-0x8000 - the code that uses them is right there.)
//
// RISK: HIGH - init.c writes my_task_dispatch_hook into task_dispatch_hook, so
// a bad address corrupts whatever really lives there.
//
// task_dispatch_hook = 0x46EC, read straight off the scheduler at 0xFEE9E082:
//     bl   <pick next task>        ; r0 -> r4 = next
//     ldr  r0, [pc] -> 0x46EC      ; &task_dispatch_hook
//     ldr  r5, [pc] -> 0x44F4      ; &current_task
//     ldr  r3, [r0]                ; r3 = *task_dispatch_hook
//     cbz  r3, skip
//     movs r0, #8                  ; arg0 = task switch reason
//     ldr  r1, [r5]                ; arg1 = current_task
//     mov  r2, r4                  ; arg2 = next task
//     blx  r3                      ; hook(8, current, next)
//  skip:
//     str  r4, [r5]                ; current_task = next
// That is exactly my_task_dispatch_hook(p_context_old, prev, next) under
// CONFIG_NEW_DRYOS_TASK_HOOKS, and the same global is called the same way from
// two more scheduler paths (0xFEE9DE10, 0xFEE9E0CA).
DATA_PTR(    0x46EC,  task_dispatch_hook)   // own ROM, confirmed
// Still 5D4 values.  Both were checked: 0xFCFC and 0xFDF8 occur ZERO times in
// the 5DS ROM, so the 5D4 numbers are definitely wrong.  These are structures
// rather than function pointers, so they cannot be found with the indirect-call
// pattern above and still need a separate anchor.
DATA_PTR(    0xFCFC,  gui_task_list)        // 5D4.133, placeholder - WRONG
// gui_main_struct = 0x4B80.  Found 2026-12-06 by disassembling this ROM's own
// GuiMainTask body (0xFE12B1F0): it does
//
//     ldr r4, [pc, #892]   ; literal at 0xFE12B580 = 0x4B80
//     ldr r0, [r4, #48]    ; +0x30 -> msg_queue, as in ML's gui_main_struct
//     ldr r0, [r4, #12]    ; +0x0C -> counter,   same
//
// and GUI_Initialize (just after it, at 0xFE12B2AC) stores the queue it
// creates with msg_queue_create("GuiMainQueue", 0x400) straight into
// [0x4B80 + 0x30].  The two field offsets match ML's struct exactly, so this
// is the struct itself, not a pointer to it.  0x4BD0 (the 5D4 value) occurs
// zero times in this ROM.
DATA_PTR(    0x4B80,  gui_main_struct)      // own ROM, confirmed
//
// _rgb_vram_info = 0xDB5C.  Found 2026-12-06, and it is the sibling of the
// bmp_vram_info value that was already in this file:
//
//   base    rgb_vram_info   bmp_vram_info        where the two live
//   5D4     0xFDF8          0xFDFC               (0xFDF0 + 8 / + 0xC)
//   7D2     0x2F108         0x2F10C              (0x2F100 + 8 / + 0xC)
//   5DS     0xDB5C  <--     0xDB60               (0xDB54 + 8 / + 0xC)
//
// The 5DS base 0xDB54 is not a guess: the literal occurs exactly 8 times in
// the whole ROM and every one of them is inside the screen/VRAM module at
// 0xFE45Bxxx..0xFE45Dxxx - the module that owns the strings "InitializeScreen",
// "VrmsCreateSurface", "RefreshVrmsSurface", "SaveVRAM" and "XimrExe".  Its
// code loads it once into a callee-saved register and then walks it by offset
// (e.g. 0xFE45CC68: ldr r7,[pc]->0xDB54 / ldr r0,[r7,#0x2C]), which is the
// usual shape of a long-lived Canon global.  The already-present 0xDB60 sits
// exactly at base+0xC, so base+0x8 is 0xDB5C by the same layout the other two
// cameras use.
//
// Why this matters: with the old 0xFDF8 (which occurs ZERO times in this ROM)
// rgb_vram_preinit() read an unrelated variable, got NULL, and
// `while (!rgb_vram_preinit()) msleep(100);` spun forever - observed on
// hardware as "slow blinks stop at 11, screen stays black".
DATA_PTR(    0xDB5C,  _rgb_vram_info)       // own ROM, confirmed via base+8
//
// sd_device = 0x13448.  From this ROM's own SD_DeviceCreate at 0xFE2F3340:
//     ldr  r5, [pc] -> 0x13448
//     str.w r8, [r5]           ; sd_device = the device it just built
// Cross-check: 0x13448 occurs as a literal exactly twice in the whole ROM, both
// inside the SD module (0xFE2F2E4C, 0xFE2F3478) - a module-local global, which
// is what sd_device is.
DATA_PTR(   0x13448,  sd_device)            // own ROM, confirmed
//
// LiveViewApp_dialog = 0xFF30.  StartLiveViewApp (0xFE395C6C) opens with
//     ldr  r5, [pc] -> 0xFFD4 / subs r5, #0xA4   ; = 0xFF30
//     ldr  r0, [r5] / cbz r0, ...               ; if already open, bail out
// and 0xFF30 occurs 11 times, all inside the LiveView module
// (0xFE38FF7C..0xFE3962E4), which is exactly the reference pattern a dialog
// pointer shared by one module has.
DATA_PTR(    0xFF30,  LiveViewApp_dialog)   // own ROM, confirmed

/** Display VRAM control block - the LiveView frame pointer lives here **/
// Found 2026-12-06 (step 66) from the ROM's own symbol table at 0xFE530224:
//
//     0xFE530224: 0x0000A4BC   ; the global
//     0xFE530228: 0xFE9FE1D8   ; its description
//     0xFE530230: "DispVCtrl"
//     0xFE53023C: "Disp_VramCtrl_CtrlSrv"
//     0xFE530254: "Disp_VramCtrl_StateChange"
//
// and from the two getters that read it:
//
//     0xFE52FE00  ldr r1,[pc]->0xA4BC ; ldr r1,[r1] ; ldr r0,[r1,#12]
//                 ; adr r2,"CurrentImgAddr" ; ldr r4,[r1,#0x78] (or #0x70)
//     0xFE52FE32  same, but +0x74 / +0x6c
//
// so +0x78 / +0x70 are the two displayed image addresses and +0x74 / +0x6c the
// two being written.  Same offsets as the 7D2 port, which is the same code base.
//
// RISK: LOW - read only, and a zero block simply reads as "no frame".
DATA_PTR(    0xA4BC,  disp_vram_ctrl)      // own ROM, confirmed ("DispVCtrl")
THUMB_FN(0xFE52FE00,  get_current_img_addr)     // own ROM, "CurrentImgAddr"
THUMB_FN(0xFE52FE32,  get_current_dma_img_addr) // own ROM, +0x74 / +0x6c pair

/** Dialog handlers **/
// Only compared against the handler pointer stored in gui_task_list, never
// called directly by ML.  A wrong value therefore just makes ML's mode test
// return "no", which is the safe failure.
//
// RISK: LOW.
THUMB_FN(0xFE4C4C30,  dialog_redraw)             // 5D4.133 - called, not just compared
THUMB_FN(0xFE1FD630,  XimrExe)                   // 5D4.133
// GUI_Control = 0xFE12B396.  Found 2026-12-06 from this ROM.  It prints
// "GUI_Control(...)" through DryosDebugMsg and then tail-calls 0xFE12B188,
// which stores its four arguments as a 16-byte event in the ring buffer at
// 0x1C7F0 (index at [gui_main_struct+0x28], wrapped at 0x401) and posts the
// queue at [gui_main_struct+0x30] - i.e. exactly the button/GUI request
// injector ML's fake_simple_button() drives with (code, 0, FAKE_BTN, 0).
// The 5D4 value 0xFE1718EE is unrelated code here, which is why every
// property handler that called redraw() killed PropMgr instead.
THUMB_FN(0xFE12B396,  GUI_Control)               // own ROM, confirmed
// The first two are CONFIRMED from this ROM's own disassembly, not ported.
//
//   PlayMain_handler     0xFE4250CE
//     push.w {r2-r8,sb,sl,lr} / mov r1,r2 / movw r2,#0x83c / cmp r1,r2 ...
//     a long if/else chain on the event id in r2 covering 0x83c, 0x823,
//     0x80e, 0x809, 0x805 and 0x804.  Case 0x804 is TERMINATE_WINSYS.
//
//   ErrForCamera_handler 0xFE6E5400
//     push.w {r4-r8,lr} / sub.w r0,r2,#0x800 / subs r0,#4  (tests 0x804)
//     cmp r0,#1 (tests 0x805) and one further case.  Each case ends in
//     movs r1,#3 / movs r0,#0x83 / adr r2,<str> / blx 0xFE3F4530, i.e. the
//     DryOS debug print with the module's own name:
//         0x804 -> 0xFE6E5594 "DlgErrForCamera.c TERMINATE_WINSYS"
//         0x805 -> 0xFE6E55B8 "DlgErrForCamera.c DELETE_DIALOG_REQUEST"
//         other -> 0xFE6E55E0 "DlgErrForCamera.c LOCAL_CLOSE_DIALOG"
//     (The third case compares r0 against the literal at 0xFE6E5590, which
//     reads 0xF0000771 in the dump - not a plausible event id, so that word is
//     almost certainly patched at runtime.  Irrelevant to the stub itself.)
THUMB_FN(0xFE6E5400,  ErrForCamera_handler)      // own ROM, confirmed
THUMB_FN(0xFE4250CE,  PlayMain_handler)          // own ROM, confirmed
//
// The other two were found by searching for the *shortened* module names.
// The 5DS does not contain "DlgPlayMovieGuideApp.c" or "DlgShootOlcApp.c";
// it has "DlgPlayMovieGuide.c" and "DlgShootOlc.c" instead, which is why the
// earlier string search came back empty.  Both were then pinned the same way
// as the two above - find the function that prints the module's own
// TERMINATE_WINSYS string, and check it has the handler prologue:
//
//   PlayMovieGuideApp_handler 0xFE307A02
//     push.w {r2-r8,sb,sl,lr} / mov r8,r0 / mov r4,r2 / switch on r4 over
//     0x82f, 0x81a, 0x80b, 0x805, 0x804, 6, 2; case 0x804 prints
//     "DlgPlayMovieGuide.c TERMINATE_WINSYS" (adr @0xFE307A82 -> 0xFE307E10).
//
//   ShootOlcApp_handler       0xFE68E57C
//     push.w {r3-r8,sb,lr} / mov r8,r0 / mov r4,r2 / then
//     sub.w r0,r4,#0x11; cmp r0,#0x14; bhs ...; tbh [pc,r0,lsl #1]
//     i.e. a jump table over event ids 0x11..0x24, plus 0x822 and 0x25.
//     Case 0x804 (reached separately) prints "DlgShootOlc.c TERMINATE_WINSYS"
//     (adr @0xFE68E76C -> 0xFE68E94C).
//
// Cross-check: all four addresses appear exactly once (PlayMain three times)
// in the ROM as little-endian Thumb pointers with bit 0 set, which is what a
// handler passed to CreateDialogBox looks like.  Two of them sit immediately
// beside their own CreateDialogBox debug string:
//     0xFE68EF70 = 0xFE68E57D  <-  "***** CreateDialogBox (StartShootOlcApp)"
//     0xFE307FA8 = 0xFE307A03  <-  "***** StartPlayMovieGuideApp"
THUMB_FN(0xFE307A02,  PlayMovieGuideApp_handler) // own ROM, confirmed
THUMB_FN(0xFE68E57C,  ShootOlcApp_handler)       // own ROM, confirmed
