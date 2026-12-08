/* Step 87 (2026-12-07) - BUILD TAG.
 *
 * Every other identifier in this file says what the firmware can do; none of
 * them says *which build is on the card*.  After six flashes that all looked
 * identical on the body, that is the one piece of information the tester kept
 * asking for: "is this the new one or the old one?".  build_version alone does
 * not answer it - it reads "2026-12-07.5DS.114", i.e. the date, which is the
 * same for every build made today.
 *
 * So the step number is a first-class string here.  It is drawn on the
 * LiveView frame, in the ML menu footer, on the menu Help page, and - the
 * channel that cannot lie - as the first line of B2.TXT on every boot.
 * BUMP THIS ON EVERY BUILD; it is the only reliable way to tell a successful
 * flash from a silent no-op.
 *
 * Step 88: the tag itself is the proof-of-boot.  Step 87 was in fact running
 * (MAGIC.CFG on the card carried its commit hash 16112be), but its badge was
 * invisible because the "first 10 s of LV" window had already expired by the
 * time anyone looked.  Hence the extra channels and the "always" default. */
#define ML_BUILD_TAG "s107"
#define ML_BUILD_TAG_FULL "ML 5DS 1.1.4 " ML_BUILD_TAG

/* Step 91 (2026-12-07, 22:00) - STEP 89 REVERSED.  THE PANEL IS THE PRODUCT.
 *
 * Step 89 looked at the tester's photo IMG_20261207_213356.jpg - a five-row
 * panel headed "ML 5DS / firmware 1.1.4 / bring-up port" with Overlay / Zebra /
 * LV frame / Key codes / Hooks - and concluded that the port was stuck on a
 * leftover step 55 demo while the "real" Magic Lantern menu sat unreachable.
 * On that reading it moved the panel to RATE and handed the erase key to
 * upstream ML's handle_buttons().
 *
 * The reading was wrong in its premise.  That panel is not a leftover and not
 * a demo: it is ML 5DS, the menu this port is deliberately building instead of
 * upstream's, specified in UI-DESIGN.md (grayscale hierarchy, chamfered 1 px
 * borders, yellow selection bar, no full-row inversion).  The tester had
 * photographed the product and was told it was scaffolding.
 *
 * The consequences were immediate and both showed up on the next boot:
 *
 *   - ERR 70 in LiveView.  handle_buttons() drags in
 *     handle_common_events_by_feature(), i.e. every FEATURE_* key handler,
 *     which is the exact combination step 76 proved unsafe on this body.
 *   - The erase key stopped opening anything in stills mode, because the panel
 *     that owns it had been moved to a key nobody presses.
 *
 * So the bridge is off again and TRASH belongs to the panel.  Two rules follow
 * from this, and they are the ones this port keeps needing:
 *
 *   1. "Upstream ML does it this way" is not an argument here.  This port has
 *      its own menu with its own design document; upstream's menu is a
 *      different program that happens to share a source tree.
 *   2. A screenshot shows what the product does.  When it shows something the
 *      design document describes, the product is working and the question is
 *      "what is missing from it", not "what is this thing hiding".
 *
 * If upstream's menu is ever wanted on this body, it gets its own experiment
 * and its own switch - and it does not take the working menu's key to get one. */
/* #define CONFIG_BRINGUP_MENU_BRIDGE */

/* Step 76 master switch.  Defined at the very top so the
 * CONFIG_PROP_REQUEST_CHANGE gate at line ~785 can see it; the feature-set
 * include itself is at the bottom of the file.  Undefine this one macro to
 * return the port to the step 75 (12-macro) build.
 *
 * STEP 84 (2026-12-07): DISABLED.  Four on-camera boots (80/81/82/83) all
 * ended in "ML menu will not open" + Err 70 when switching to movie mode.
 * Card-I/O volume, bmp_printf screen painting, GUISTATE_IDLE, MPU hooks and
 * the parked-task auto dump were each falsified in turn.  The last build the
 * tester confirmed as "no problem" is step 75 (12 FEATURE_* macros, LV OSD
 * only).  Step 76 raised that to the full 79-feature upstream set and the
 * menu was never re-confirmed afterwards.  Return to that known-good set
 * first; features can be added back in groups once the menu is stable. */
/* #define CONFIG_BRINGUP_ALL_FEATURES_TRIAL */

/* Step 84: runtime introspection has been removed entirely from the firmware
 * (src/init.c, src/property.c, src/gui.c, modules/bench/bench.c reverted to
 * step 79; src/intro_stubs.h deleted).  The three successful on-camera dumps
 * already provided everything needed offline.  No further data collection
 * is required from the tester. */

#define FEATURE_VRAM_RGBA

/* CreateRecursiveLock (stub 0xFE7A9250) faults during boot on this port, and
 * the BMP lock is not needed while init is single-threaded.  Compile the
 * lock/unlock pair out instead of handing BMP_LOCK a bogus handle. */
#define CONFIG_BMP_LOCK_NOP

/* Every address the OSD push used to need is still the 5D4's, but only the
 * Ximr part turned out to be needed at all - see CONFIG_VRAM_REFRESH_NO_XIMR
 * below.  This switch stops the whole refresh, which was the right answer
 * while rgb_vram_info was NULL and XimrExe unverified; it is off as of step
 * 35, where the copy is enabled and only the Ximr call is dropped. */
/* #define CONFIG_VRAM_REFRESH_SKIP */

/* BISECT STEP 35 (2026-12-06, 17:10) - "the real ML path, by hand".
 *
 *   step 33  _rgb_vram_info = 0xDB5C is correct at runtime:
 *            ptr 0x034C6100, sig "MARV", bitmap 0x032CBD00, 960x540
 *   step 34  raw pixels written into bitmap_data appear on screen with no
 *            Ximr call, and 0x1FA400 = 960*540*4 proves the surface is the
 *            RGBA layer the compositor reads
 *
 * So the address question and the compositor question are both settled, and
 * all that is left is ML's own half of the path:
 *
 *     indexed buffer -> indexed2rgb() with alpha -> bitmap_data
 *
 * This build compiles that copy back in and drops only the XimrExe trigger
 * (0xFE1FD630 and XIMR_CONTEXT 0x4d1fc exist nowhere in this ROM), then runs
 * it by hand from the boot task at t=25 s via bringup_refresh_test():
 *
 *   - paints a 400x60 bar through bmp_vram(), the same pointer bmp_printf
 *     uses, left half COLOR_RED and right half COLOR_WHITE
 *   - calls refresh_yuv_from_rgb() directly, so the result does not depend on
 *     redraw_task being scheduled or on DISPLAY_IS_ON (0x58f4, still a 5D4
 *     address and logged as P7 disp_on)
 *   - reads the RGBA words back out of bitmap_data
 *
 * rgb_vram_info is no longer initialised once at t=0.2 s; refresh_yuv_from_rgb
 * calls rgb_vram_preinit() itself whenever the pointer is still NULL, so the
 * "Canon has not filled it yet" race is gone.
 *
 *   bar on screen, body fine -> RGB path complete; next is menus and overlays
 *   bar missing, log sane    -> copy ran but photo mode is not compositing
 *   Err 70 / black           -> the copy is unsafe and needs throttling
 */
/* Step 38: this switch now only decides whether the display test function
 * exists and gets called; what it draws is controlled by BAR_TEST and
 * HUD_DEMO below.  Turning it off disabled the whole function, UI included,
 * so the build drew nothing at all. */
#define CONFIG_VRAM_REFRESH_NO_XIMR
#define CONFIG_BRINGUP_VRAM_REFRESH_TEST
/* The red/white bar from step 35 - its job is done and it sits where the UI
 * panel now goes. */
/* #define CONFIG_BRINGUP_BAR_TEST */

/* BISECT STEP 36 (2026-12-06, 17:20) - "the bar is on the screen, now the text".
 *
 * Step 35's result on the body: the red/white bar drawn through bmp_vram() ->
 * refresh_yuv_from_rgb() appears exactly where predicted, over an otherwise
 * untouched Canon UI (screenshots/5ds-rgb-path-2026-12-06.jpg).  The
 * conversion loop, the alpha path, the channel order and the 720x480 crop are
 * all confirmed, and redraw_task is live.
 *
 * Two things stand between that and a menu: fonts, and then the menu task.
 *
 * Fonts first, because a menu without text is a box.  They are card files
 * (BFNT/RBF) and _load_fonts() only ran when CONFIG_BRINGUP_NO_CARD_EARLY was
 * off - i.e. never in any build since the card-I/O rule was found.  So the
 * font path has never once executed on this body and every dynamic font's
 * bitmap is NULL.
 *
 * CONFIG_BRINGUP_LATE_FONTS:  _load_fonts() right after _find_ml_card() at
 *   t=10 s, with one log line per dynamic font bitmap.  A missing ML/FONTS
 *   directory on the card then shows up as zeros instead of a blank screen.
 * CONFIG_BRINGUP_TEXT_TEST:   bmp_printf("ML 5DS 1.1.4") through the same
 *   refresh path, under the bar, plus a count of white pixels in that band of
 *   the indexed buffer - the count says whether the glyphs reached the buffer
 *   even if the screen shows nothing.
 *
 *   text on screen, white px > 0 -> fonts and text both work; release the menu
 *   white px = 0                 -> the font loaded but bmp_puts did not draw
 *   "no font bitmap"             -> ML/FONTS is not on the card
 *   Err 70 / black               -> font loading itself is unsafe here
 */
#define CONFIG_BRINGUP_LATE_FONTS
/* BISECT STEP 42 (2026-12-06, 17:35) - "a toast, not a panel".
 *
 * Steps 40 and 41 put a permanent HUD and a 300x150 panel on the screen, and
 * the hardware photos showed both attempts losing to Canon's furniture: in
 * shooting mode every corner is already taken, so a permanent block sits on
 * the mode dial "P", on AF mode, on ISO, on the quality column - it reads as a
 * rendering fault, not as an overlay.  ML does not do this either: its menu
 * exists only while you are inside it, and its messages are short-lived.
 *
 * So what the port needs first is not a layout but the two primitives every
 * overlay is built from:
 *
 *   t = 20 s  show a compact card in the middle of the frame
 *   t = 25 s  wipe it back to transparent
 *
 * The card proves text and layout.  The wipe proves ML can also *return* the
 * pixels: COLOR_TRANSPARENT_BLACK (palette index 3) maps to alpha 0 and the
 * copy in refresh_yuv_from_rgb() leaves the destination untouched for those
 * pixels, so Canon's own drawing reappears where nothing is drawn.
 *
 * Same class of bug as step 38: the block sits in bringup_refresh_test() but
 * the function is now always compiled, so this switch no longer drags the bar
 * or the function along with it. */
/* Step 43 kept the toast and added a surface-level probe.  The card log was
 * not what I expected - the copy works and Canon does not overwrite it:
 *
 *     P9 rgba old = 0xFFF0F0F0   P9 rgba new = 0xFF292929
 *     PA left px  = 0            PA rgba ctr = 0xFF292929   (10 s later)
 *
 * yet the screen showed Canon the whole time.  The surface centre is bright
 * while the screen at that spot is dark, so the MARV at 0xDB5C is not the one
 * being scanned out.  vram.h says DIGIC 6 keeps vram1 / vram2 / back_vram and
 * that "we need to write to the other one".
 *
 * Step 44 therefore hunts the surfaces instead of the drawing: scan main RAM
 * for "MARV" signatures, paint each 960x540 hit a different solid colour, and
 * read the answer off the screen. */
/* #define CONFIG_BRINGUP_UI_TOAST */
/* Step 47 (2026-12-06, 18:25) - the toast again, now that it can present.
 *
 * Steps 42-45 drew a correct card and the screen never showed it: the indexed
 * buffer held 25336 px, the RGBA surface still held our colour ten seconds
 * later, and the display stayed bare.  Step 46 explained why (no present call)
 * and step 47 made presenting part of refresh_yuv_from_rgb().
 *
 * So this build runs the original toast schedule with nothing else changed:
 *
 *   t = 20 s  card drawn, the refresh presents it, and the redraw task
 *             re-presents it every 500 ms for the next 10 s
 *   t = 30 s  card wiped to COLOR_TRANSPARENT_BLACK (alpha 0), refresh
 *             presents, keepalive off - Canon's own UI has to come back
 *
 *   card visible, gone at 30 s  -> draw, erase and present all work; the UI
 *                                  only has to be redrawn when Canon
 *                                  recomposites, i.e. from the property handler
 *   card never visible          -> present works only for a fully opaque
 *                                  surface; then the layer's alpha is next
 *   card visible but stale      -> Canon composites into the buffer we hold,
 *                                  and the answer is to present after every
 *                                  Canon redraw instead of on a timer
 */
/* Step 48 RESULT (2026-12-06, 18:33): the round trip is complete, pixel for
 * pixel - the card covers Canon, and restoring the saved rectangle brings
 * Canon's own pixels back bit for bit (PA rgba ctr = 0xFFF0F0F0 again).  The
 * toast has done its job, so it is off and the screen stays clean for the
 * next measurement. */
/* #define CONFIG_BRINGUP_UI_TOAST */

/* Step 49 (2026-12-06, 18:40) - "what does a button press look like?".
 *
 * Drawing, presenting and erasing all work now, so the gate to a real UI is
 * input.  ML's own path is ml_gui_main_task(), which replaces Canon's GUI task
 * and dispatches through GMT_FUNCTABLE - both still 5D4 values, and driving
 * them is what killed PropMgr in step 20.
 *
 * The same traffic can be watched without touching it: GUI_Control
 * (0xFE12B396) tail-calls 0xFE12B188, which writes each 16-byte request into a
 * ring at 0x1C7F0 and posts [gui_main_struct+0x30].  The write index at
 * [gui_main_struct+0x28] wraps at 0x401, so sampling it from the redraw task
 * every 50 ms reveals every request - read only, nothing consumed, Canon's own
 * handler still receives everything.
 *
 * Two seconds of quiet opens a new "group", so presses can be told apart in a
 * log that carries no timestamps.
 */
/* Step 60 (2026-12-06, 20:20) - and the takeover still never happened.
 *
 * The body reported "keys work normally, ML never appears", which is the
 * signature of an override that was registered and matched nothing: Canon's
 * GUI task kept running, so every press went to Canon and MENU opened Canon's
 * menu, while ML's replacement task was never scheduled even once.
 *
 * The cause is ordering, not addresses.  my_big_init_task() sets ml_started=1
 * when it finishes, and task_dispatch_hook() returns early on every task start
 * after that.  Canon creates the GUI task later in its own boot, so by the time
 * it was created the matching had already been switched off - no log line, no
 * error, just silence.
 *
 * So the task is not touched at all now.  gui_main_task keeps the address of
 * its seven-pointer table (0xFE743808) in a register and indexes it on every
 * event, so replacing entry 0 with a wrapper intercepts buttons with no task
 * replacement, no queue handle guess and no ordering assumption.  Everything
 * ML does not claim - heartbeat, properties, dials, shutter - still reaches
 * Canon's own handler untouched.
 *
 * The second fix is in bmp.c: mp_save() used to refuse to open the menu when
 * the 844 KB backup allocation failed, which is what "P7 no backup - not
 * opening" had been saying since step 55.  It now draws anyway; with MENU taken
 * from Canon there is no Canon menu underneath worth preserving.
 *
 * Step 61 (2026-12-06, 20:55) - and the table hook was dropped again.
 *
 * It reported exactly what a read-only write looks like: Canon's menu still
 * opened, ML still absent.  patch_d6.c is explicit that a DIGIC 6 body can only
 * patch RAM, so 0xFE743808 never changed; and the disassembly of gui_main_task
 * shows why that address could not have helped anyway - its second instruction
 * is memcpy(sp+4, 0xFE743808, 28), i.e. Canon copies the seven pointers onto
 * its own stack before the first event arrives.  The task is the only seam.
 *
 * So the task override comes back, and the real fix is one line in init.c:
 * the `if (ml_started) return;` guard used to block every task created after
 * ML's init finished, which is precisely when Canon creates the GUI task.  That
 * guard now lets 0xFE12B1F0 through and nothing else.
 *
 * The disassembly also confirms the loop ML was already running: msg_queue at
 * gui_main_struct+0x30, counter at +0x0C, event->type at +0, dispatch through
 * [sp+4+type*4].  The 5D4 struct layout turned out to be correct on this body. */
#define CONFIG_BRINGUP_GUI_TASK_TAKEOVER

/* Step 59 (2026-12-06, 20:05) - taking MENU away from Canon, for real.
 *
 * Watching the event ring could never work: the event reaches Canon first, so
 * MENU opened Canon's menu under ours, SET changed a Canon setting, and the
 * two interfaces fought over the same surface.
 *
 * The dispatch table was the missing piece.  gui_main_task (0xFE12B1F0) copies
 * seven function pointers out of the literal at 0xFE12B5B8, which holds
 * 0xFE743808; the inherited 5D4 value 0xfe850ba8 is ARM code on this ROM, which
 * is why the override never survived contact before.  With the right table the
 * ML task runs the same receive loop as the firmware and swaps entry 0 - the
 * button handler - for a wrapper that asks ML first and forwards anything the
 * menu does not claim.
 *
 * The task override itself also needed a fix: a Thumb function can be
 * 0xFE12B1F0 or 0xFE12B1F1 and the two sides here stored different ones, so a
 * strict comparison never matched and the GUI task had never been replaced at
 * all.  Comparing code addresses matches either spelling.
 *
 * The ring sniffer is retired: the events now arrive through the queue the
 * firmware itself uses. */

/* Step 58: the per-event trace is off (the six lines per press rotated the log
 * ring and lost the half that mattered), and the first 0x100 bytes of
 * gui_main_struct are scanned for ROM pointers - the candidate for a one-word
 * interception of Canon's GUI dispatch. */
#define CONFIG_BRINGUP_GUI_EVENT_QUIET
#define CONFIG_BRINGUP_GUI_STRUCT_SCAN

/* Step 53 (2026-12-06, 19:10) - read the key code off the screen.
 *
 * "Press it N times and count" got the SET pair right (0x04 press, 0x05
 * release) but could not separate MENU / INFO / Q from it: one press emits a
 * burst of four or five entries, some of which are housekeeping that repeats,
 * so the counts do not stay clean.  Guessing there would have copied a wrong
 * table into the port and every later menu bug would have been blamed on
 * something else.
 *
 * With drawing and presenting finished, the display itself is the instrument:
 * every non-housekeeping button event is drawn in the corner, newest first,
 * with arg and obj, and the header counts all button events.  The person
 * holding the camera reads the number back.  That is a direct measurement
 * instead of an inference, and "I pressed it and the counter did not move" is
 * a definite answer too.
 *
 * The job is done and the reading is in the notes (MENU 06, INFO 07, Q 1D,
 * SET 04/05), so the box is off from step 56: it had no close path by design,
 * which made every press look like "the panel will not go away", and its text
 * sat on top of whatever Canon was showing underneath.
 */
/* #define CONFIG_BRINGUP_KEY_SHOW */

/* Step 55 (2026-12-06, 19:20) - the first interactive panel.
 *
 * Verified on hardware, not inferred: each press arrives as a clean burst
 * 0x54 -> code -> 0x11 -> 0x0F, with codes MENU 0x06, INFO 0x07, Q 0x1D,
 * SET 0x04 press / 0x05 release.  That matches gui.h exactly as copied from the
 * 5D4, so that table is right for this body after all.
 *
 * So MENU opens a panel, Q or MENU closes it, and closing returns every pixel
 * from a saved copy - the same primitive the toast used.  Nothing is taken from
 * Canon: the ring is sampled, not consumed, so Canon still reacts to the same
 * presses and its own menu can open behind ours.  Interception is a later step;
 * this one proves the loop key -> draw -> present -> erase.
 *
 * Step 56 (2026-12-06, 19:35) - why that panel never appeared, and what changed.
 *
 *   "P5 no backup buffer" in the card log.  600x200x4 is 480 KB and this body's
 *   DryOS malloc pool is ~800 KB in total with 384 KB promised elsewhere, so
 *   the allocation failed and mp_save() returned 0 before anything was drawn.
 *   What was on the screen was the step 53 key echo box: permanent by design,
 *   so Q could not remove it, and sitting right on top of Canon's menu text.
 *
 *   The backup now comes from _AllocateMemory(), the larger pool the VRAM
 *   mirror uses, and asks for the whole screen first (960x540, 2 MB).  A menu
 *   is a screen, not a card: painting all of it and giving it back on close is
 *   what stops two UIs from being readable on top of each other.
 *
 *   Also fixed: closing restored the pixels but left the glyphs in the indexed
 *   buffer, which refresh_yuv_from_rgb() converts on every call - so the menu
 *   text was written straight back.  Closing clears that region first now.
 *
 *   And Canon repainting its own menu overwrites our pixels in the surface we
 *   hold, so re-presenting cannot bring them back; while the menu is open the
 *   keepalive checks four background pixels and redraws the screen if they
 *   moved. */
#define CONFIG_BRINGUP_MENU_DEMO

/* Step 66 (2026-12-06, 21:40) - "the hooks, before the camera comes back".
 *
 * Three things were still being guessed rather than observed, and all three
 * are answered by seams the port already owns:
 *
 *   the scheduler   task_dispatch_hook ran, but only ever looked for one
 *                   address.  It now also keeps a census of every task it sees
 *                   - entry, id, priority, and the task's own name string - so
 *                   LiveView's task, the EDMAC helpers and the JPEG writers can
 *                   be named instead of guessed.  The same hook applies
 *                   replacements by *name* as a fallback to the address table,
 *                   which is the failure mode this port has hit twice
 *                   (0xFE12B1F0 vs 0xFE12B1F1).
 *
 *   the GUI task    only slot 0 of Canon's seven-entry dispatch table was
 *                   wrapped, so every non-button event vanished.  Slots 1..6
 *                   are now counted and their last payload kept; this is what
 *                   will show whether SetGUIRequestMode - the call menu_open()
 *                   relies on - actually reaches this body.
 *
 *   PropMgr         a RAM ring of the last 32 distinct (property, value) pairs,
 *                   which is how the open question "does PROP_GUI_STATE move
 *                   on this body" gets answered without writing a 16 KB log
 *                   every second and rotating the evidence out of it.
 *
 * Everything here is memory-only and runs inside Canon's own tasks: no card
 * I/O, no allocation, no locks.  The card log is written by ML's parked init
 * task once every ten seconds. */
#define CONFIG_BRINGUP_PROP_WATCH

/* ===========================================================================
 * STEP 67 (2026-12-06, camera on charge) - hooks for the next porting wave.
 *
 * Everything below is预埋: the addresses and code paths are in place, but the
 * three switches are OFF in the default build so this firmware behaves exactly
 * like the last verified one.  Turn one on only after the hook layer in step 66
 * has been read back from a hardware run.
 *
 *   CONFIG_BRINGUP_PROP_WRITE   releases prop_request_change (0xFE465CE2),
 *                               enabling the exposure-control family.  The stub
 *                               itself is always present in stubs.S.
 *   CONFIG_BRINGUP_LV_OVERLAYS  creates livev_hiprio_task / livev_loprio_task,
 *                               which zebra/histogram/false-colour/vectorscope
 *                               have been waiting for.  Their frame pointer is
 *                               already correct (DispVCtrl+0x78).
 *
 * Not switches, just always-on observation added this step:
 *   - the Hooks menu page prints gui_state / CURRENT_GUI_MODE / DISPLAY_IS_ON /
 *     lv live, so the menu-trigger predicate can be checked on hardware;
 *   - the button ring (step 64) already records every key including the half
 *     shutter 0x4E - no change needed there.
 * =========================================================================== */
/* #define CONFIG_BRINGUP_PROP_WRITE */
/* Step 69: released - the LV frame pointer is confirmed on hardware
 * (0x7F424000/0x7F81E800 double buffering) and the real 1080p geometry is
 * now fed into vram_lv by the probe, so zebra/peak/waveform can finally draw
 * into the OSD layer. */
/* Step 94: two lines of live numbers on the LV frame, at fixed coordinates.
 * Off once the overlay geometry is settled; until then it is the cheapest way
 * to answer "why is nothing drawing" from a single photograph. */
#define CONFIG_BRINGUP_LV_HUD

#define CONFIG_BRINGUP_LV_OVERLAYS

/* Step 66 also settles the LiveView frame pointer, and that one is a
 * correction rather than an addition: 0xA4BC is the firmware's "DispVCtrl"
 * block (the ROM's own symbol table says so), and +0x78 is the address the
 * getter next to the string "CurrentImgAddr" reports.  The step 65 build
 * hunted for that word by copying 128 KB of SRAM three times; the address was
 * in the ROM all along.  consts.h now defines the two macros against it, and
 * bmp.c scores six candidate line lengths against the picture instead of
 * trusting the 1080p guess that the buffer spacing implies. */
/* Step 44 result: the scan found exactly ONE 960x540 MARV - the very one we
 * already write (0x034C6100 / bitmap 0x032CBD00) - painted it solid red, and
 * the screen did not change at all.  So there is no "other buffer" to find:
 * whatever the display is showing, it is not being read out of this surface
 * while Canon idles.
 *
 * Step 45 stops looking for a second surface and reads the fields of this one
 * that were never inspected.  struct MARV (src/vram.h) is
 *
 *     signature, bitmap_data, opacity_data, flags, width, height, pmem
 *
 * and opacity_data was never even printed.  For DIGIC 6 that field decides
 * whether the layer contributes to the composite at all: with a separate
 * opacity plane present and zeroed, every pixel is transparent no matter what
 * bitmap_data holds - which is exactly "we wrote, Canon kept it, screen showed
 * nothing".  pmem is the permanent-memory descriptor the display engine reads,
 * so its first words are worth having too.
 *
 * The probe also dumps the four words around 0xDB54, because 0xDB5C is base+8
 * and was inferred, not verified: the literal 0xDB5C occurs zero times in the
 * ROM while 0xDB54 occurs eight times, so Canon reaches these fields through
 * one base register and the neighbours tell us whether our reading is right. */
/* #define CONFIG_BRINGUP_MARV_PROBE */

/* Step 46 - the missing step is a separate "present" call, found in the ROM.
 *
 * Step 45's answers: opacity_data is NULL (no separate opacity plane, theory
 * dead), pmem points at the struct's own tail (magic "PMEM"), the red really is
 * in physical memory after clean+invalidate, and by t=40 s Canon had painted
 * its UI back over our red - so the surface is live and Canon writes it, while
 * the screen still shows Canon.
 *
 * Reading the display module at 0xFE45Bxxx..0xFE45D5xx explains all of it:
 * 0xFE45CF58 is the OSD present routine, and it uses the globals at
 * 0xDB54 as
 *
 *     +0x08 source MARV (0xDB5C, our 0x034C6100 / 0x032CBD00)
 *     +0x0C presented buffer A (0xDB60)
 *     +0x10 presented buffer B (0xDB64)
 *     +0x14 which one is current (0xDB68) - A and B alternate after each
 *     +0x1C pending flag (0xDB70) - returns immediately when zero
 *           and calls, in order: fe29adb6(ctx, vram), fe268b14(ctx) which is
 *           this body's XimrExe, then fe594a9e(vram, 0) to submit.
 *
 * That is why sparse drawings appeared in steps 34/35/40 and full-screen paint
 * did nothing in 42-45: presenting is a separate call, triggered by Canon when
 * its own UI goes dirty, never by writing the surface.  Step 46 paints, sets
 * the pending flag and calls 0xFE45CF58 directly.
 *
 *   screen turns red -> draw-then-present is the whole rule; the UI just has
 *                       to call this after every refresh
 *   screen unchanged -> the routine needs a Canon-side lock/context we cannot
 *                       satisfy from a task; then hook its callers instead
 */
/* Step 46 RESULT (2026-12-06, 18:20): the screen turned red.  Presenting is a
 * separate call, and 0xFE45CF58 does not need anything from the caller beyond
 * a clean surface and the pending flag.  The test's job is done and it is off;
 * step 47 moved the call into refresh_yuv_from_rgb() itself (osd_present()),
 * so every ML draw now ends with a present. */
/* #define CONFIG_BRINGUP_PRESENT_TEST */

/* The two Canon calls that describe the AllocateMemory pool are wrong here,
 * both inherited from the 5D4 stub table:
 *
 *   GetMemoryInformation (0xFE3F4130) - the kernel routine behind it keeps
 *     all four argument registers, so the two pointers mem.c passes leave
 *     r2/r3 as stack garbage used as pointers.  It faults on the spot; this
 *     is what killed the boot at bmp_init's 518 KB VRAM buffer.
 *   GetSizeOfMaxRegion (0xFE3F4138) - "bx pc ; nop ; b 0xFE73F858", and that
 *     target is a 64-bit divide helper, not a size query.
 *
 * Report 0 instead so the allocator search skips the pool.  _AllocateMemory
 * itself is a normal veneer (0xFE3F4510) and is still usable directly. */
#define CONFIG_MEMINFO_STUBS_UNVERIFIED

/* Step 95 (2026-12-08): the mirror is back, and it is the answer.
 *
 * The note that used to live here read "Both __mem_malloc() and raw _malloc()
 * fault on the 518400-byte BVRAM mirror request during boot ... Skip the
 * mirror during bring-up and revisit it once the main init chain completes."
 * That skip is why zebra, focus peaking and false colour have never drawn a
 * single pixel on any build through step 94.
 *
 * draw_zebra_and_focus() opens with two guards:
 *
 *     if (!bvram)        { ...; return 0; }      bvram was fine
 *     if (!bvram_mirror)            return 0;    this one always fired
 *
 * The histogram and the spotmeter never read the mirror, which is exactly why
 * they were the only two things that worked.  Everything the tester reported
 * as missing - 斑马纹, 对焦峰值, 伪彩 - bails on that one line.
 *
 * The original diagnosis was half right.  _malloc() and __mem_malloc() do
 * fail, but not because memory is short: the DryOS pool is only ~800 KB in
 * total with 384 KB reserved by mem.c's entry, so a 518 KB block cannot come
 * from there.  bmp_init() takes the same 518400 bytes for its own indexed OSD
 * buffer and succeeds, from _AllocateMemory - a different, much larger pool
 * reached through a normal veneer at 0xFE3F4510.  The mirror was asking the
 * wrong allocator, one function away from the one that works.
 *
 * bvram_mirror_init() now uses _AllocateMemory first and _malloc second.  The
 * switch below is gone rather than merely undefined so it cannot come back by
 * accident; ovl_mirror_ok / ovl_mirror_null in OVL.TXT and the `mi` / `mn` /
 * `mo` fields on the LV HUD report whether it took. */

/* BISECT STEP 10 (2026-12-06, 15:10) - "one msleep, nothing else".
 *
 * Step 9 booted normally AND its log answered the data question outright:
 *
 *     P4  preinit ptr = 0x00000000
 *     P4b raw     ptr = 0x00000000
 *
 * Both are NULL on this body, so in the old build every bounded poll ran its
 * full count (4 x 150 ms + 10 x 150 ms + 20 x 50 ms, about 4 s of spinning)
 * before post_init could go on.  With no waiting at all the body boots, so
 * the two reads are innocent and the fault is somewhere in the waiting.
 *
 * This build keeps the reads and adds exactly one syscall-based sleep, with a
 * log line on each side of it.  One boot decides the two halves of the wait:
 *
 *   Err 70 -> msleep() inside the init task at this point is the fault, and
 *             the busy waits are not; the park loop at the end (which also
 *             uses msleep, but only after ml_init exists) becomes interesting
 *   normal -> msleep is fine and the fault is the ~4 s of busy spinning, i.e.
 *             the init task being kept from finishing
 */
#define CONFIG_BRINGUP_VRAM_NO_WAIT
#define CONFIG_BRINGUP_VRAM_MSLEEP



/* BISECT STEP 5 (2026-12-06, 14:40).
 *
 * Step 4 disproved the "init task returns" theory: the build logs
 * "0I init_task returned - parking forever" and the body still reports Err 70
 * while ML keeps ticking for 20 s.
 *
 * That leaves one class of interaction with Canon that has never actually been
 * removed in any test so far: card I/O.  Even the "quiet boot" build buffered
 * only the *log*, while ml_init still called _find_ml_card(), _load_fonts()
 * and config_load() in the first second - i.e. three file operations on the
 * card while Canon is still bringing up its own card driver.  Err 70 is
 * exactly the code Canon uses when a subsystem fails to initialise.
 *
 * This build defers every one of those to t=15 s, past the point where the
 * error normally appears, and keeps the log in RAM until then.
 *
 *   no Err 70  -> card I/O during Canon's startup is the fault; the fix is to
 *                 open the card late, which is harmless for ML
 *   still 70   -> card I/O is innocent and the fault is in the boot layer
 *                 itself (relocation, the four ROM patches, the user_mem steal
 *                 or the init_task swap) */
#define CONFIG_BRINGUP_NO_CARD_EARLY

/* BISECT STEP 4 (2026-12-06, evening).
 *
 * Step 1/2 left only the boot layer running - no module init, no ML task -
 * and the body still reported Err 70 about eight seconds in, with 765 KB of
 * Canon's pool free.  The boot log then showed "P0 post_init entered" and
 * "P1 platform_post_init ok", which are only reachable AFTER Canon's
 * init_task returns.  On every working port it never returns.  Here it does,
 * so my_init_task falls through to `return ans` - a return from a DryOS task
 * entry point, which unwinds into a scheduler that never expected it.
 *
 * This define parks the init task forever instead of returning, so the boot
 * no longer depends on Canon's task never coming back. */
#define CONFIG_PARK_INIT_TASK_RETURN

/* BISECT STEP 13 (2026-12-06, 15:20) - "second half of the init chain off".
 *
 * Step 12 skipped bmp_init alone and the body was still black, so bmp_init is
 * not the culprit on its own.  All 24 inits return successfully, ML stays
 * alive, and Canon alone fails to bring the display up, so the offender has to
 * be found by elimination rather than by a log line.
 *
 * Skip-list bisection is the cheapest way: this build keeps the first twelve
 * inits (module.c, fio-ml.c, debug, exmem, bmp_init, config, tweaks.c,
 * lens_info, lens, property.c, movtweaks.c, help_menu) and skips the rest.
 *
 *   normal -> the culprit is in the second half; split that half next
 *   black  -> it is in the first half; split that one instead
 *
 * Note for the timing hypothesis: if BOTH halves are black, then no single
 * init is at fault and the problem is cumulative - the boot simply takes too
 * long with the whole chain enabled, which needs a different answer. */
/* BISECT STEP 15 (2026-12-06, 15:40) - "property.c alone".
 *
 * Step 14 (five Canon-facing inits off) booted, so the culprit is one of
 * those five.  Reading them killed four:
 *
 *   fio_init()        menu_add() + CARD_A_MAKER strings only
 *   exmem_init()      three create_named_semaphore() calls
 *   lens_init()       one semaphore, one menu_add(), one struct field
 *   lens_info_init()  lvinfo_add_items(), pure ML
 *
 * only property.c is left, and it is the one that talks to Canon:
 *
 *   prop_reset_registration() -> prop_register_slave(property_list,
 *       actual_num_properties, global_property_handler, NULL,
 *       global_token_handler)
 *
 * That call hands PropMgr a callback table.  The trace on the card backs it
 * up: "0P calls" never appears, so fewer than 512 notifications arrived, and
 * after the boot log was flushed at t=15 s there is not one more "0P prop"
 * line while "0H alive" keeps counting.  Canon's PropMgr is dead, and every
 * display update on this body goes through PropMgr - hence a black screen
 * with a perfectly healthy ML.
 *
 *   normal -> property.c confirmed; the fix is to find the real
 *             prop_register_slave for 5DS and register properly
 *   black  -> the fault is in PropMgr-independent ground and the
 *             bookkeeping inits need bisecting
 */
/* BISECT STEP 17 (2026-12-06, 16:05) - "the handler that died".
 *
 * Step 16 traced every property handler on the card.  Exactly one "0Qb" has
 * no matching "0Qa":
 *
 *     0Qb=0x7A030030        entry 0x7A (122), property 0x030030
 *
 * The handler table in the ELF puts entry 122 at _prop_handler_
 * PROP_LV_OUTPUT_TYPE in zebra.c:392, and its whole body is
 *
 *     if (ml_started) redraw();
 *
 * redraw() is fake_simple_button(MLEV_REDRAW), which walks Canon's GUI
 * through gui_main_struct (0x4BD0) and gui_task_list (0xFCFC) - both still
 * the 5D4 values, and neither occurs once in this 36 MB ROM.  Injecting a
 * button through those lands somewhere random, PropMgr dies, and the body
 * goes black while ML keeps ticking.
 *
 * This build keeps the notification and only drops the injection, so the
 * property system can be judged on its own.  When the two GUI globals are
 * found in the ROM, remove CONFIG_BRINGUP_NO_REDRAW_FROM_PROP and the
 * overlays come back. */
#define CONFIG_PARK_INIT_TASK_RETURN
/* BISECT STEP 26 (2026-12-06, 16:20) - "back to the level that used to work".
 *
 * Corrected reading of step 24: the minimal build BOOTED (the log stops after
 * two heartbeats because the camera was switched off, not because it died).
 *
 *     minimal, no inits, no tasks   -> boots
 *     full inits, three tasks       -> Err 70  (steps 21, 22, 23)
 *     same thing two hours earlier  -> boots, and shot a photo (step 18)
 *
 * So the fault is inside the twenty-four inits or the three tasks, but it was
 * not there when this level was first built, and nothing executed has changed
 * since: GUI_Control is referenced zero times in the image, and a DATA_PTR
 * value cannot alter code for a symbol nobody reads.  Either this level fails
 * intermittently, or some of the recent "70" readings were not actually this
 * image failing.
 *
 * This build is that level, unchanged and freshly linked.  Two boots on it
 * settle which of the two it is. */
/* no skip list - every module init runs in this build */
#define CONFIG_BRINGUP_INIT_SKIP "|"
/* BISECT STEP 27 (2026-12-06, 16:35) - "the logger is the suspect, not the code".
 *
 * Steps 24 and 26 line up like this:
 *
 *     no inits, no tasks            -> boots   (172 byte log)
 *     twenty-four inits + 3 tasks   -> Err 70  (6.8 KB log, twice in a row)
 *
 * but that same second configuration booted and shot a photo earlier today, and
 * nothing executed has changed since.  The one thing that DID change is when
 * and how often the log reaches the card:
 *
 *   - boot_log() takes a global flag on entry and keeps it until it returns;
 *   - boot_log_flush_to() - FIO_RemoveFile, FIO_CreateFile, 7 KB write,
 *     FIO_CloseFile - runs INSIDE that window, at most every 250 ms;
 *   - the property trace fires from Canon's own PropMgr task, and Canon sends
 *     several hundred notifications during boot.
 *
 * So from the moment the card is opened (t=10 s) Canon's property thread is
 * being stalled on blocking SD transactions, several times per second, exactly
 * while the body is finishing its own initialisation.  The minimal build does
 * the same I/O but writes 172 bytes three times in total, which is why it
 * survives: the problem is volume, not the presence of I/O.
 *
 * This build turns the property trace off and changes nothing else.  The trace
 * has already done its job - it named zebra.c:392 as the handler that killed
 * PropMgr - so the volume it produces is now pure cost.
 *
 *   boots  -> the logger was the trigger; the inits and the three tasks are
 *             innocent, and logging has to be reworked before it is turned
 *             back on (RAM buffer, flush only after boot settles, or on the
 *             shutdown property)
 *   Err 70 -> logging is not it, and the split moves to inits versus tasks
 */
/* #define CONFIG_PROP_HANDLER_TRACE */
/* BISECT STEP 28 (2026-12-06, 16:40) - "inits without tasks".
 *
 * Step 27 turned the property trace off: still Err 70.  The logger's volume is
 * therefore not what breaks the boot, and the last two candidates are the
 * twenty-four module inits and the three ML tasks.  This build separates them
 * along that line only:
 *
 *     all twenty-four inits run, no ML task is ever created
 *
 *   boots  -> the inits are clean and the fault is in a task (console_task is
 *             the only one of the three that ever draws, through bmp_printf and
 *             therefore through the VRAM pointers still taken from the 5D4)
 *   Err 70 -> the inits carry it, and the next cut is inside those twenty-four
 */
/* BISECT STEP 31 result: module_task with its scan deferred 20 s -> BOOTS.
 *
 * So the module loader was never broken, it was just early: two unrelated
 * features (the log flusher and the module scanner) both broke the boot the
 * same way, by touching the card while the body was still starting.  Deferring
 * the scan is enough, and module_task can stay.
 *
 * STEP 32 is the last unknown.  Everything is now enabled except
 * console_task: twenty-four inits, module_task (deferred), debug_task, and the
 * property system.  console_task was switched off back in step 29 and has not
 * been judged on its own since.  It is the only task of the three that writes
 * to the display - through bmp_printf and bmp_draw_rect, i.e. through the VRAM
 * pointers that are still 5D4 values (rgb_vram_info 0xDB5C appears nowhere in
 * this ROM).  If the body dies here, that pointer is the reason and finding the
 * real one becomes the next job; if it boots, the port is whole at the task
 * level and only the display addresses are missing.
 */
/* all three ML tasks run in this build */
#define CONFIG_BRINGUP_DEFER_MODULE_LOAD
#define CONFIG_BRINGUP_MODULE_LOAD_DELAY_MS 20000
/* BISECT STEP 32 result: twenty-four inits + all three tasks -> BOOTS, and the
 * body stayed alive for more than a minute of heartbeats while Canon's own UI
 * kept answering keys.  The task layer is done; nothing of ML's is fighting
 * Canon any more, as long as card work waits until the body has settled.
 *
 * What is left is the display.  Every GUI task is still disabled because every
 * one of them draws, and drawing needs Canon's MARV structures:
 *
 *   _rgb_vram_info  = 0xDB5C, base 0xDB54 + 8
 *   bmp_vram_info   = 0xDB60, base 0xDB54 + 12
 *
 * The base is solid - 0xDB54 occurs exactly eight times in this ROM, all inside
 * the screen module at 0xFE45Bxxx..0xFE45Dxxx, and the +8 / +0xC split is what
 * 5D4 and 7D2 both use.  What has never been tested is whether the *variables*
 * hold a pointer at runtime.  The old build only ever read them in the first
 * second, got NULL, and spun in `while (!rgb_vram_preinit()) msleep(100);` -
 * which on hardware looked like "slow blinks stop at 11, screen stays black".
 *
 * STEP 33 therefore adds a read-only probe at t ~ 25 s: the pointer, and if it
 * looks like memory, the signature and the six fields of the MARV it points at.
 * MARV's signature is the string "MARV", so a wrong address is easy to spot.
 * Nothing is drawn and nothing is refreshed - this is a measurement. */
#define CONFIG_BRINGUP_VRAM_PROBE
/* BISECT STEP 34 (2026-12-06, 16:50) - "the pointer is real, so paint on it".
 *
 * Step 33's probe came back clear:
 *
 *     P5 rgb_ptr=0x034C6100   P5 sig    =0x5652414D   <- "MARV"
 *     P5 bmpdata=0x032CBD00   P5 width  =0x000003C0   <- 960
 *     P5 height =0x0000021C   <- 540   (0x034C6100 - 0x032CBD00 = 960*540*4)
 *
 * So _rgb_vram_info = 0xDB5C is correct, the MARV layout matches, and the
 * surface is a 960x540 RGBA layer - exactly what FEATURE_VRAM_RGBA assumes.
 * P5 raw was still 0 only because ML's own rgb_vram_info copy is never set:
 * rgb_vram_preinit() ran at t=0.2 s, when Canon had not filled the global yet.
 *
 * Which means the remaining unknown is not an address but a mechanism: does
 * this body composite that surface every frame by itself, or only when XimrExe
 * is poked?  XimrExe and XIMR_CONTEXT are still 5D4 values, so the answer
 * decides whether the RGB path can be finished without more reverse work.
 *
 * This build paints two raw blocks - 0xFFFF0000 and 0xFF00FF00 - at the
 * top-left corner, with no Ximr, no refresh_yuv_from_rgb, no ML drawing code.
 * Seeing them means the surface is live; the colours also give the channel
 * order.  Ten seconds later it reads the same pixels back to see whether Canon
 * overwrote them. */
/* Off since step 35: the raw-block test did its job, and it paints over the
 * same corner the refresh test uses. */
/* #define CONFIG_BRINGUP_VRAM_DRAW_TEST */
/* BISECT STEP 20 (2026-12-06, 15:58) - "injection back, Err 70 back".
 *
 * Step 19 turned the injection on with the two GUI values rebuilt from this
 * ROM (GUI_Control 0xFE12B396, gui_main_struct 0x4B80).  The body answered
 * with Err 70 again, and the card log ends like this:
 *
 *     0P prop=0x80010001                 <- PROP_TERMINATE_SHUT_REQ
 *     0Qb=0x6F010001                     <- and never returns
 *
 * That property is Canon announcing that it is shutting down, i.e. the error
 * had already happened before it.  Every handler before it returned normally
 * (0Qa present), so nothing wedged inside the notification path itself: the
 * injected GUI event was consumed asynchronously by Canon's GUI task, and
 * that task is what failed.  Two candidates remain, and neither can be
 * settled from the log alone:
 *
 *   a) the event code (MLEV_REDRAW) has no meaning on this body's GUI, or
 *   b) the value at 0x4B80+0x30 is not the queue GUI_Control expects.
 *
 * So injection goes off again - a body that boots and shoots beats a body
 * with a half-working overlay - and instead of guessing, this build asks the
 * GUI structures themselves.  Right after ml_started is set, init.c reads
 * 0x4B80+0x00/0x0C/0x28/0x30 and the event buffer pointer, and writes them to
 * the card as "0G gui *".  Reading cannot wedge anything; a wrong address
 * just shows up as a number that makes no sense. */
#define CONFIG_BRINGUP_NO_REDRAW_FROM_PROP

/* BISECT STEP 18 (2026-12-06, 16:20) - "three ML tasks, display paths skipped".
 *
 * With the zebra handler no longer injecting buttons, the body boots with the
 * full module-init chain and a working property system.  What is still off is
 * ML itself: CONFIG_BRINGUP_SKIP_ALL_TASKS kept all seventeen of our tasks
 * from ever being created, so there is no menu, no console, no overlays -
 * just a normal camera with a shadow of ML inside it.
 *
 * This build allows the three tasks that cannot touch a graphical Canon
 * structure - console_task, module_task, debug_task - and nothing else
 * (that is the keep[] list in ml_task_wanted()).  Both display paths stay
 * skipped (refresh_yuv_from_rgb via CONFIG_VRAM_REFRESH_SKIP, button
 * injection via CONFIG_BRINGUP_NO_REDRAW_FROM_PROP), so no task can reach
 * the 5D4 VRAM or GUI addresses that are still unfound.
 *
 *   normal -> the task mechanic itself is sound, and the remaining tasks can
 *             be released as soon as gui_main_struct / gui_task_list /
 *             rgb_vram_info have real 5DS addresses
 *   Err 70 / black -> one of these three is not as innocent as it looks
 */
/* ML's own tasks: the three harmless ones run, the rest stay off until the
 * GUI globals are found.  Removing CONFIG_BRINGUP_SKIP_ALL_TASKS is what
 * releases console_task / module_task / debug_task (see ml_task_wanted). */

// A blank features.h still has many features defined.
// Undef some broken or dangerous ones.

// prevent ML attempting stack unwinding in some cases.
// This does not yet work (assumes ARM, not Thumb).  Alex recommends
// a good looking fix:
// http://www.mcternan.me.uk/ArmStackUnwinding/
#define CONFIG_CRASH_LOG

#undef CONFIG_ADDITIONAL_VERSION
/* Step 67: prop_request_change is now a real address (0xFE465CE2, see stubs.S),
 * so the exposure-control family can be compiled.  Kept behind an explicit
 * bring-up switch: the default build must not start *writing* properties just
 * because the stub exists.  Define CONFIG_BRINGUP_PROP_WRITE to release it. */
#if defined(CONFIG_BRINGUP_PROP_WRITE) || defined(CONFIG_BRINGUP_ALL_FEATURES_TRIAL)
/* Step 76: the full upstream feature set also releases the property-write
 * family (expo/white balance/HDR bracketing/follow focus/MLU/...).  The stub
 * is a real address (0xFE465CE2) but writing properties is UNVERIFIED on this
 * body; this build is explicitly experimental and can be reverted with one
 * macro. */
#define CONFIG_PROP_REQUEST_CHANGE
#else
#undef CONFIG_PROP_REQUEST_CHANGE
#endif
#undef CONFIG_AUTOBACKUP_ROM

#define FEATURE_SHOW_SHUTTER_COUNT

/* Step 85 - first incremental group after returning to the step 75 baseline.
 * All three are read-only / draw-only: they never write Canon state, so they
 * cannot disturb the menu task or the storage tasks.  Verified to compile
 * against the 12-macro baseline before being added. */
#define FEATURE_SHOW_FREE_MEMORY
#define FEATURE_SHOW_CPU_USAGE
#define FEATURE_SHOW_CMOS_TEMPERATURE

#define FEATURE_SCREENSHOT

// We can't yet rely on image capture.  Cam crashes due to null pointer,
// I think?  If it fails to AF lock, for example.
#define CONFIG_IMAGE_CAPTURE_NOT_WORKING

/* Step 72 (2026-12-06, 23:10) - enable the ML overlay feature set.
 *
 * This port's features.h is a from-scratch minimal set and never included
 * all_features.h, so FEATURE_GLOBAL_DRAW and friends were all undefined.
 * get_global_draw() is wrapped in #ifdef FEATURE_GLOBAL_DRAW; with the macro
 * missing, its entire body compiled out and it always returned 0. That made
 * zebra_should_run() false forever, so livev_hiprio_task parked after one
 * loop and draw_zebra_and_focus() was never called - no overlay, ever,
 * regardless of the menu switches. OVL.TXT on step 70/71 confirmed every
 * gate was green except get_global_draw == 0. Define the core overlay
 * features here; the RAW/EDMAC, audio and movie features stay off (not ported).
 */
#define FEATURE_GLOBAL_DRAW
#define FEATURE_ZEBRA
/* Step 85: focus peaking lives in src/zebra.c and needs only
 * FEATURE_GLOBAL_DRAW plus the LV frame pointer (fixed at steps 74/75).  It
 * reads the LV frame and draws on the OSD layer - no Canon state is written,
 * which is why it is the first feature added back. */
#define FEATURE_FOCUS_PEAK
/* FEATURE_ZEBRA_FAST is the hardware DIGIC highlight-zebra path (direct
 * EngDrvOut to 0xC0F140cc + alter_bitmap_palette_entry, which lives behind
 * FEATURE_COLOR_SCHEME). 5DS is DIGIC6 and neither the color-scheme palette
 * nor that register path is ported; the software zebra drawn on the OSD is
 * what we want here. Leave FEATURE_ZEBRA_FAST undefined. */
#define FEATURE_HISTOGRAM
#define FEATURE_CROPMARKS
#define FEATURE_SPOTMETER
#define FEATURE_FALSE_COLOR
#define FEATURE_GHOST_IMAGE
#define FEATURE_WAVEFORM
#define FEATURE_VECTORSCOPE

/* ===========================================================================
 * STEP 86 (2026-12-07) - second group: the read-only / draw-only half of the
 * Display, Debug and Playback menus.
 *
 * Selection rule, applied mechanically to all 79 upstream features rather than
 * picked by eye.  A feature is admitted only if all three hold:
 *
 *   (a) it never calls prop_request_change() - i.e. it never *writes* a Canon
 *       property.  Those all sit behind CONFIG_PROP_REQUEST_CHANGE and stay
 *       off; that family is group 3.
 *   (b) it never writes a DIGIC register through EngDrvOut().  Every
 *       0xC0F14xxx address in tweaks.c (saturation 0xC0F140c4, brightness /
 *       contrast 0xC0F141B8, display gain, the 0xC0F14080 palette block) is a
 *       DIGIC 4/5 address inherited from 5D3.  DIGIC 6 moved that register
 *       file; writing the old address on this body is a guess, and a wrong
 *       register write is exactly the class of fault that produces Err 70.
 *       So FEATURE_LV_SATURATION, FEATURE_LV_BRIGHTNESS_CONTRAST,
 *       FEATURE_LV_CRAZY_COLORS, FEATURE_LV_DISPLAY_GAIN,
 *       FEATURE_DIGIC_FOCUS_PEAKING and FEATURE_COLOR_SCHEME are all held
 *       back until the register base is measured.
 *   (c) it needs neither the RAW/EDMAC backend nor the audio backend, neither
 *       of which is ported.
 *
 * What is left is menus that only read Canon state and draw on ML's own OSD
 * layer, plus ML-internal bookkeeping (task list, GUI event log, buffer info,
 * screen layout).  None of them can corrupt a Canon structure because none of
 * them touch one.
 *
 * This group is also the experiment for the step 76 regression.  If the menu
 * still opens and there is no Err 70, then "79 features at once" was not the
 * problem - the property-write family was - and group 3 can be attacked one
 * stub at a time instead of one feature at a time.
 * ======================================================================== */

/* --- Debug menu: pure read-only displays -------------------------------- */
#define FEATURE_SHOW_TASKS              /* task list + stack + CPU            */
#define FEATURE_SHOW_GUI_EVENTS         /* Canon GUI event stream, read-only  */
#define FEATURE_SHOW_IMAGE_BUFFERS_INFO /* image buffer pointers, read-only   */
#define FEATURE_SHOW_EDMAC_INFO         /* EDMAC channel table, read-only     */
#define FEATURE_DONT_CLICK_ME           /* menu page of harmless buttons      */

/* --- Display menu: draws on the OSD layer only -------------------------- */
#define FEATURE_CLEAR_OVERLAYS          /* hide every overlay with one key    */
#define FEATURE_OVERLAYS_IN_PLAYBACK_MODE
#define FEATURE_SCREEN_LAYOUT           /* OSD origin/size for HDMI + LCD     */
#define FEATURE_IMAGE_POSITION
#define FEATURE_UPSIDE_DOWN
/* Step 86: FEATURE_MAGIC_ZOOM held back - same root cause as QUICK_ZOOM below.
 * zebra.c:3313 needs BGMT_UNPRESS_ZOOM_IN to tell a "zoom released" from a
 * "zoom pressed" so Magic Zoom does not toggle twice.  platform/5DS.114/gui.h
 * has BGMT_PRESS_ZOOM_IN (0x12, verified on hardware) but the release code was
 * never observed, and 0x13 is already BGMT_PICSTYLE, so press+1 cannot be
 * assumed.  One extra button dump while pressing the magnify buttons settles
 * it; until then Magic Zoom would toggle on press and again on release. */
/* #define FEATURE_MAGIC_ZOOM */
#define FEATURE_LV_FOCUS_BOX_AUTOHIDE
#define FEATURE_FLEXINFO                /* focus distance / DOF / hyperfocal text */
#define FEATURE_STICKY_DOF
#define FEATURE_STICKY_HALFSHUTTER
#define FEATURE_WARNINGS_FOR_BAD_SETTINGS

/* --- Playback menu: ML-side scrollwheel remap, no Canon writes ---------- */
#define FEATURE_SET_MAINDIAL
/* Step 86: FEATURE_QUICK_ZOOM held back.  It needs four per-camera constants
 * that this port's consts.h does not have and that cannot be guessed:
 *   BGMT_PRESS_ZOOM_IN / BGMT_UNPRESS_ZOOM_IN / BGMT_PRESS_ZOOM_OUT /
 *   BGMT_UNPRESS_ZOOM_OUT   - the Canon button-event codes for the zoom
 *                             rocker (0xe / 0xf on 100D, 1100D, 1300D; not
 *                             necessarily the same on DIGIC 6)
 *   IMGPLAY_ZOOM_LEVEL_ADDR - the RAM address of Canon's playback zoom
 *                             counter, found by disassembling GuiImageZoomDown
 *   IMGPLAY_ZOOM_LEVEL_MAX  - the number of zoom steps
 * Compiling it produced exactly those four errors.  Needs one on-camera
 * button dump (B2.TXT already logs the raw codes) plus a ROM xref, so it moves
 * to a later group instead of being stubbed with 5D3 values. */
/* #define FEATURE_QUICK_ZOOM */
#define FEATURE_QUICK_ERASE

/* ===========================================================================
 * STEP 74 (2026-12-07, offline while the battery charges) - "fix the data,
 * not the drawing".
 *
 * Step 72 proved the overlay DRAW pipeline is alive: OVL.TXT came back with
 * get_global_draw=1, should_run=1, draw_call=draw_pass=0x17B and every GD_*
 * clause green.  The three photos (black / white / normal) still showed the
 * same frozen histogram, the same green peak, the same centre percentage and
 * no zebra stripes.  The gate is open and the brush is moving - what is wrong
 * is the pixels it reads.
 *
 * Cause 1 - LV frame alias.  Canon publishes the frame at DispVCtrl+0x78 as
 * 0x7F424000 / 0x7F81E800 (double buffered) and writes through that uncached
 * view.  ML's generic CACHEABLE() clears bit30 -> 0x3F42xxxx, a different
 * region that never changes.  lvp_draw_hist() on the diagnostic page reads
 * the raw pointer and always showed real changes, so that is the only source
 * proven on hardware.  Step 73 fixed get_yuv422_vram(); three readers were
 * still left behind:
 *   - get_yuv422buffer() -> get_lcd_422_buf() / get_fastrefresh_422_buf()
 *   - get_spot_motion()'s vr2
 *   - draw_zebra_and_focus()'s focus-peak path
 * CONFIG_BRINGUP_LV_FRAME_ALIAS routes all of them through lvp_frame_ptr().
 * CACHEABLE() itself is deliberately NOT redefined: FIO_ReadFile,
 * FIO_WriteFile, EDMAC and RAW all depend on its current meaning.
 *
 * Cause 2 - lv_luma_is_accurate().  In photo mode it requires
 * get_expsim() && DIGIC_ISO_GAIN_PHOTO == 1024.  get_expsim() reads _expsim,
 * populated by PROP_LIVE_VIEW_VIEWTYPE - an inherited 5D4 property that has
 * never been verified on this body.  If it reads 0 the entire zebra /
 * waveform / false-colour family is skipped, which is exactly the reported
 * "no zebra, histogram never changes".  CONFIG_BRINGUP_LUMA_GATE_BYPASS
 * forces the gate open for bring-up; OVL.TXT now also logs the raw expsim,
 * iso gain and the official verdict, so the real property can be ported later
 * from a measurement instead of a guess.
 *
 * Cause 3 - config never loaded.  CONFIG_BRINGUP_NO_CARD_EARLY skips
 * config_load() during boot (card I/O inside Canon's startup window = Err 70)
 * and the deferred _find_ml_card() at tick==1 never followed it up.  MAGIC.CFG
 * therefore never reached global_draw / zebra_draw, so every boot fell back
 * to the CONFIG_INT defaults (global.draw=3, zebra.draw=1) - the reported
 * "always on at power-on".  CONFIG_BRINGUP_DEFER_CONFIG adds a deferred
 * config_load() once the card is open and routes the bring-up toggles through
 * a RAM dirty flag that the parked task turns into a real config_save().
 * No GUI hook ever touches the card, which is the rule this port is built on.
 *
 * The three switches are independent so a single card flash can bisect them.
 * =========================================================================== */
#define CONFIG_BRINGUP_LV_FRAME_ALIAS
#define CONFIG_BRINGUP_LUMA_GATE_BYPASS
#define CONFIG_BRINGUP_DEFER_CONFIG

/* Step 75 (2026-12-07): with the frame pointer fixed the histogram and the
 * centre percentage DO react to black / white / normal scenes, but the shape
 * still does not match Canon's own histogram.  Root cause: _update_vram_params()
 * computes bm2lv with the generic 720x480 identity transform (sx=sy=1024,
 * tx=ty=0) while lvp_apply_vram() replaces vram_lv with the measured
 * 1920x1080 / pitch 3840 frame.  BM2LV() mixes the two, so hist_build() only
 * scanned the top-left ~1/6 of the real frame and spotmeter_step() sampled
 * (360,240) instead of (960,540).  That is exactly "it moves now but is not
 * accurate".  CONFIG_BRINGUP_LV_GEOMETRY_SYNC keeps bm2lv and its x LUT in
 * step with the probed geometry, using the same 2x + (120,30) OSD-window
 * transform the generic code already uses for 1080p HDMI output.  Kept as an
 * independent switch so a single card flash can bisect it. */
#define CONFIG_BRINGUP_LV_GEOMETRY_SYNC

/* ===========================================================================
 * Step 76 (2026-12-07): inherit the complete upstream feature set.
 *
 * 5D3.113/features.h is literally one line - #include "all_features.h" -
 * plus a handful of #undefs for things Canon already provides.  This port
 * started from scratch with a minimal feature set and only ever defined 12
 * FEATURE_* macros, which is why "so many ML features, so few here".
 *
 * CONFIG_BRINGUP_ALL_FEATURES_TRIAL pulls in all_features.h at the very end
 * of this file, so every CONFIG_* decision above (CONFIG_PROP_REQUEST_CHANGE,
 * CONFIG_MOVIE, ...) is already made and the conditional groups in
 * all_features.h resolve exactly as they would on a stable port.  Features
 * that need backends this body does not have yet are #undef'd below, one by
 * one, each with the link error that forced it.  Undefine this single switch
 * to return to the step 75 feature set without touching anything else.
 * =========================================================================== */
/* CONFIG_BRINGUP_ALL_FEATURES_TRIAL is defined at the top of this file. */
#ifdef CONFIG_BRINGUP_ALL_FEATURES_TRIAL
#include "all_features.h"

/* ---------------------------------------------------------------------------
 * Step 76 - DIGIC 6 backends that do not exist on this body.
 *
 * Each #undef below is backed by a ROM / cross-platform check, not a guess:
 *
 *  - FEATURE_NITRATE (bitrate.c): 5D3's nitrate edits mvr_config via
 *    MOV_RES_AND_FPS_COMBINATIONS / MOV_OPT_NUM_PARAMS / MOV_OPT_STEP /
 *    MOV_GOP_OPT_NUM_PARAMS and the fullhd_30fps_opt_size_I[] struct.
 *    "mvr_config", "MOV_OPT", "fullhd", "fullhd_30fps" -> 0 hits in ROM1.BIN.
 *    There is no such structure in 1.1.4 to write to.
 *  - FEATURE_FORCE_LIVEVIEW (movtweaks.c): GUIMODE_MOVIE_PRESS_LV_TO_RESUME /
 *    ...ENSURE_A_LENS_IS_ATTACHED are undefined on EVERY DIGIC 6 platform
 *    (5D4 / 7D2 / 750D / 5DS / R5 ...), only defined on DIGIC 4/5 bodies.
 *  - Play-mode zoom (tweaks.c, zebra.c): BGMT_UNPRESS_ZOOM_IN,
 *    BGMT_PRESS_ZOOM_OUT / UNPRESS_ZOOM_OUT are commented-out placeholders
 *    (0x1234 / 0x5678) in BOTH 5DS.114/gui.h and 5D4.133/gui.h, and
 *    IMGPLAY_ZOOM_LEVEL_ADDR in our consts.h is marked "//wrong".
 *    Faking those keys would inject bogus GUI events.
 *  - YUV422_HD_BUFFER_1/2 (shoot.c): undefined on all DIGIC 6 platforms;
 *    5D3's 0x54000000 / 0x4ee00000 are old-generation physical addresses.
 *    Writing them here would hit unrelated memory.
 *  - FEATURE_ZEBRA_FAST: step 72 already proved it needs
 *    alter_bitmap_palette_entry + DIGIC_ZEBRA_REGISTER, neither ported.
 *
 * Everything else in all_features.h stays enabled.  Undefining
 * CONFIG_BRINGUP_ALL_FEATURES_TRIAL returns to the 12-macro step 75 set.
 * --------------------------------------------------------------------------- */
#undef FEATURE_NITRATE
#undef FEATURE_FORCE_LIVEVIEW

#undef FEATURE_QUICK_ZOOM
#undef FEATURE_REMEMBER_LAST_ZOOM_POS_5D3
#undef FEATURE_MAGIC_ZOOM
#undef FEATURE_MAGIC_ZOOM_FULL_SCREEN

#undef FEATURE_PLAY_EXPOSURE_FUSION
#undef FEATURE_PLAY_EXPOSURE_ADJUST
#undef FEATURE_PLAY_COMPARE_IMAGES

#undef FEATURE_ZEBRA_FAST

/* Four more symbols are undefined on EVERY DIGIC 6 platform: 5D4.133/stubs.S
 * carries them commented out as 0x???????? too.  ROM1.BIN confirms why:
 *   - LCD_Palette: 5DS uses the 960x540 RGBA layer; ROM "Palette" hits are all
 *     PaletteBitmap UI widgets, there is no indexed LCD palette array.
 *   - _audio_ic_read: no CONFIG_AUDIO_CONTROLS on any DIGIC 6 port.  ROM does
 *     have TestSetAudioICReg / TestGetAudioICReg / Test_SendDataForAudioIC,
 *     so audio is portable later - but the stub addresses must be found first.
 *   - ErrCardForLVApp_handler: 5DS names the dialog StopErrCardApp /
 *     DlgErrCard.c, so upstream's handler symbol does not exist here.
 *   - task_max: ROM hits are only the DryOS "task_max %8d" debug printf;
 *     our boot-d678.c already reads dryos->task_max into ml_dryos_task_max,
 *     but no global task_max symbol exists and no CONFIG_TSKMON is ported.
 * Keep the four features off rather than faking stubs that would silently
 * misbehave; each is a concrete reverse-engineering target for a later step. */
#undef FEATURE_COLOR_SCHEME
#undef FEATURE_AUDIO_METERS
#undef FEATURE_MOVIE_RESTART
#undef FEATURE_SHOW_TASKS

/* FEATURE_MLU / MLU_HANDHELD need set_mlu() from the CFN (custom function)
 * layer, which is not ported here - cfn-generic.h never gets included.
 * 5D3.113/features.h also #undefs MLU_HANDHELD ("Canon's silent mode is much
 * better"), and the 5Ds has native mirror lockup, so closing both matches
 * upstream's own trimming rather than losing a capability. */
#undef FEATURE_MLU
#undef FEATURE_MLU_HANDHELD
#endif
