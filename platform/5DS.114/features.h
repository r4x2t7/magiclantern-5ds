#define FEATURE_VRAM_RGBA

/* CreateRecursiveLock (stub 0xFE7A9250) faults during boot on this port, and
 * the BMP lock is not needed while init is single-threaded.  Compile the
 * lock/unlock pair out instead of handing BMP_LOCK a bogus handle. */
#define CONFIG_BMP_LOCK_NOP

/* Every address the OSD push uses is still the 5D4's (rgb_vram_info,
 * XIMR_CONTEXT 0x4d1fc, XimrExe 0xFE1FD630).  The first redraw after
 * ml_started writes 518400 pixels through them and the camera dies with
 * Err 70 and no assert log.  Stop the push until those are found. */
#define CONFIG_VRAM_REFRESH_SKIP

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

/* Both __mem_malloc() and raw _malloc() fault on the 518400-byte BVRAM mirror
 * request during boot, while 4-6 KB requests from _ml_cbr_init succeed - so the
 * problem is large-block allocation, not the wrapper's pool choice.  Skip the
 * mirror during bring-up and revisit it once the main init chain completes. */
#define CONFIG_BVRAM_MIRROR_SKIP

/* BISECT STEP 1 (2026-12-06).
 *
 * All module inits reported "07ok" and ML's tasks stayed up for 30 s, yet the
 * body still showed Err 70 about 8 s into the boot.  Returning successfully
 * does not prove an init left Canon's state alone, so this build removes the
 * whole module-init chain in one move and keeps the rest identical.
 *
 * Remove this define to get the normal build back. */
#define CONFIG_BRINGUP_SKIP_ALL_INITS
/* ...and no ML task either, so nothing of ours runs concurrently with Canon
 * and nothing of ours touches a Canon structure.  What is left is purely the
 * boot layer: relocation, the user_mem steal, task_dispatch_hook, and a parked
 * init task that only writes the card log. */
#define CONFIG_BRINGUP_SKIP_ALL_TASKS

// A blank features.h still has many features defined.
// Undef some broken or dangerous ones.

// prevent ML attempting stack unwinding in some cases.
// This does not yet work (assumes ARM, not Thumb).  Alex recommends
// a good looking fix:
// http://www.mcternan.me.uk/ArmStackUnwinding/
#define CONFIG_CRASH_LOG

#undef CONFIG_ADDITIONAL_VERSION
#undef CONFIG_PROP_REQUEST_CHANGE
#undef CONFIG_AUTOBACKUP_ROM

#define FEATURE_SHOW_SHUTTER_COUNT

#define FEATURE_SCREENSHOT

// We can't yet rely on image capture.  Cam crashes due to null pointer,
// I think?  If it fails to AF lock, for example.
#define CONFIG_IMAGE_CAPTURE_NOT_WORKING
