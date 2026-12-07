/*
 *  5DS 1.1.4 consts
 *  Derived from 5DSR.112; verified against user's own ROM1.BIN dump.
 *  ROM base 0xFE000000, firmware_entry at 0xFE0A0000 (confirmed).
 */

#define CARD_LED_ADDRESS            0xD20B089C
#define LEDON                       0xD0002
#define LEDOFF                      0xC0003

#define BR_PRE_CSTART     0xFE0A00A4 // call to function just before cstart
#define BR_CSTART         0xFE0A00FE // b.w to cstart, end of firmware_entry
#define BR_BZERO32        0xFE0EE31A
#define BR_CREATE_ITASK   0xFE0EE36E


// Constants for copying and modifying ROM code before transferring control,
// see boot-d678.c
// If you define CSTART_LEN boot logic does more complicated things and
// may save you space; this is only needed on some cams (D6 only so far).
#define FIRMWARE_ENTRY_LEN 0x140
#define CSTART_LEN         0xa0



/*
 *  PLACEHOLDER constants copied from 5D4.133 (also DIGIC6 Dual, full frame).
 *  Most are unverified guesses. DO NOT enable features that depend on them
 *  until cross-checked against the 1.1.4 ROM. Safe for boot + hello-world.
 */
/* 5DS 1.1.4: the DryOS malloc pool control block.  Verified from the ROM:
 * _malloc (0xFE52BD10) and _free (0xFE52BD46) both load 0x22BDC into a
 * register and take the semaphore at [+0x24] from it; the info routine at
 * 0xFE4C3E9C loads the same literal and copies total_size_external from [+8].
 * The 5D4 value 0x21750 does not appear anywhere in this 32 MB ROM. */
#define MALLOC_STRUCT_ADDR 0x22BDC
//#define MALLOC_FREE_MEMORY (MEM(MALLOC_STRUCT + 8) - MEM(MALLOC_STRUCT + 0x1C))

#define DRYOS_ASSERT_HANDLER 0x4ab0 // from debug_assert function, hard to miss

#define CURRENT_GUI_MODE (*(int*)0x6fc0) // from SetGUIRequestMode

#define GUIMODE_PLAY 1
#define GUIMODE_MENU 2

//address of XimrContext structure to redraw in FEATURE_VRAM_RGBA
#define XIMR_CONTEXT 0x4d1fc // see 0xfe444ff0, check setup for that call

// In bindGUIEventFromGUICBR, look for "LV Set" => arg0 = 8
// Next, in SetGUIRequestMode, look at what code calls NotifyGUIEvent(8, something)
// skip RECORDING variant for now
#define GUIMODE_ML_MENU (lv ? 0x48 : GUIMODE_PLAY)

// I can't find any official data. Unofficial say 100k
#define CANON_SHUTTER_RATING 100000

/* Step 59: the 5D4 value (0xfe850ba8) is ARM code on this ROM, not a table.
 * gui_main_task (0xFE12B1F0) loads its dispatch table from the literal
 * 0xFE12B5B8, which holds 0xFE743808, and copies seven pointers out of it
 * before it enters the receive loop:
 *   [0] 0xFE12B53B  buttons (event->param looked up in a table)
 *   [1] 0xFE12B801  [2] 0xFE12B867  [3] 0xFE12B89B
 *   [4] 0xFE12B8ED  [5] 0xFE12B8F5  [6] 0xFE12B8FB
 * All seven live in the same GUI module, which is what a dispatch table
 * looks like. */
#define GMT_FUNCTABLE 0xfe743808 // read from [0xFE12B5B8] by gui_main_task
#define GMT_NFUNCS    0x7        // size of table above

#define LVAE_STRUCT 0x385a8
#define CONTROL_BV (*(uint16_t*)(LVAE_STRUCT+0x28)) // via "lvae_sentcontrolbv"
#define CONTROL_BV_TV   (*(uint16_t*)(LVAE_STRUCT+0x2a)) // via "lvae_setcontrolaeparam"
#define CONTROL_BV_AV   (*(uint16_t*)(LVAE_STRUCT+0x2c)) // via "lvae_setcontrolaeparam"
#define CONTROL_BV_ISO  (*(uint16_t*)(LVAE_STRUCT+0x2e)) // via "lvae_setcontrolaeparam"
#define CONTROL_BV_ZERO (*(uint16_t*)(LVAE_STRUCT+0x30)) // via "lvae_setcontrolaccumh"
#define LVAE_DISP_GAIN  (*(uint16_t*)(LVAE_STRUCT+0x44)) // via "lvae_setdispgain"
#define LVAE_MOV_M_CTRL (*(uint8_t* )(LVAE_STRUCT+0x24)) // via "lvae_setmoviemanualcontrol"

//#define LVAE_ISO_STRUCT 0x71f28
//#define LVAE_ISO_MIN    (*(uint8_t* )LVAE_ISO_STRUCT + 0x0E ) // via string: ISOMin:%d
//#define LVAE_ISO_HIS    (*(uint8_t* )(LVAE_STRUCT+0xXX)) // no idea, not referenced in ./src?!
//#define LVAE_ISO_SPEED  (*(uint8_t* )(LVAE_STRUCT+0xXX))  //WRONG, not sure how to follow

// FIXME these are wrong, copied from 750d
#define YUV422_LV_BUFFER_1 0x5F422800 // IMG_VRAM1?
#define YUV422_LV_BUFFER_2 0x5F817000 // IMG_VRAM2?
#define YUV422_LV_BUFFER_3 0x5FC0B800 // IMG_VRAM3?
#define YUV422_LV_PITCH    1024

/* ===========================================================================
 * THE LIVEVIEW FRAME POINTER - found in the 5DS ROM on 2026-12-06 (step 66)
 * ===========================================================================
 *
 * 0xA4BC is the firmware's own display control block: the ROM's symbol table
 * at 0xFE530224 stores {0xA4BC, 0xFE9FE1D8, "DispVCtrl"} right next to the
 * service names "Disp_VramCtrl_CtrlSrv" and "Disp_VramCtrl_StateChange", and
 * the literal 0xA4BC occurs exactly three times in the whole 32 MB image.
 *
 * Two getters in that module read it, at 0xFE52FE00 and 0xFE52FE32:
 *
 *     ldr  r1, [pc] -> 0xA4BC      ; DispVCtrl
 *     ldr  r1, [r1]                ; -> the control block
 *     ldr  r0, [r1, #12]           ; which output is active (0 / 1 / 2)
 *     ...
 *     movs r0, #0x51               ; DryosDebugMsg level
 *     adr  r2, "CurrentImgAddr"    ; <- the ROM names the field for us
 *     ldr  r3, [r1, #0x78]         ; display 1
 *     ldr  r3, [r1, #0x70]         ; display 2
 *     blx  DryosDebugMsg
 *
 * and the second getter uses +0x74 / +0x6c for the same two displays, which is
 * the pair the display engine is writing into while the first pair is on the
 * panel.  The 7D2 port defines the same macro against the same +0x78 offset
 * ("see func using CurrentImgAddr string"), so this is the code base's own
 * layout, not a guess.
 *
 * What this replaces: the step 65 build hunted for the pointer by copying
 * 128 KB of low SRAM three times and looking for a word that flipped between
 * two 2 KB aligned addresses.  That works only if the pointer moves during the
 * two samples, and it can also match something that is not a frame.  The
 * firmware names the answer itself, so the scan is gone.
 *
 * The three fixed buffer addresses above stay for the code paths that compare
 * against them, but on DIGIC 6 get_yuv422buffer() takes the CONFIG_DIGIC_678X
 * branch and never looks at them.
 */
#define DISP_VRAM_STRUCT_PTR ((unsigned int *)(*(int *)0xA4BC))
#define YUV422_LV_BUFFER_DISPLAY_ADDR (*(DISP_VRAM_STRUCT_PTR + (0x78 / 4))) // "CurrentImgAddr", display 1
#define YUV422_HD_BUFFER_DMA_ADDR     (*(DISP_VRAM_STRUCT_PTR + (0x74 / 4))) // display 1, being written

#define DISPLAY_IS_ON (*(int *)0x58f4)
#define HALFSHUTTER_PRESSED (*(int *)0x58d8)

#define NUM_PICSTYLES 10 // guess, but seems to be always 9 for old cams, 10 for new

#define AUDIO_MONITORING_HEADPHONES_CONNECTED 0
#define INFO_BTN_NAME "INFO"
#define Q_BTN_NAME "Q"

#define MIN_MSLEEP 11
#define PLAY_MODE (gui_state == GUISTATE_PLAYMENU && CURRENT_GUI_MODE == GUIMODE_PLAY)
#define MENU_MODE (gui_state == GUISTATE_PLAYMENU && CURRENT_GUI_MODE == GUIMODE_MENU)

/* WRONG: copied straight from 200d/50d */
// Definitely wrong / hacks / no testing at all:
extern int winsys_bmp_dirty_bit_neg;
#define WINSYS_BMP_DIRTY_BIT_NEG MEM(&winsys_bmp_dirty_bit_neg) // faked via function_overrides.c
#define FOCUS_CONFIRMATION 0 // wrong, but safe, no focus lock

#define LV_BOTTOM_BAR_DISPLAYED 0x0 // wrong, fake bool
// this block all copied from 50D, and probably wrong, though likely safe
#define FASTEST_SHUTTER_SPEED_RAW 160
#define MAX_AE_EV 2
#define FLASH_MAX_EV 3
#define FLASH_MIN_EV -10
#define COLOR_FG_NONLV 80
#define AF_BTN_HALFSHUTTER 0
#define AF_BTN_STAR 2
// another block copied from 50D
#define GUIMODE_WB 5
#define GUIMODE_FOCUS_MODE 9
#define GUIMODE_DRIVE_MODE 8
#define GUIMODE_PICTURE_STYLE 4
#define GUIMODE_Q_UNAVI 0x18
#define GUIMODE_FLASH_AE 0x22
#define GUIMODE_PICQ 6

// all these MVR ones are junk, don't try and record video and they probably don't get used?
#define MVR_190_STRUCT (*(void**)0x1ed8) // look in MVR_Initialize for AllocateMemory call;
                                         // decompile it and see where ret_AllocateMemory is stored.
#define div_maybe(a,b) ((a)/(b))
// see mvrGetBufferUsage, which is not really safe to call => err70
// macros copied from arm-console
#define MVR_BUFFER_USAGE 70 /* obviously wrong, don't try and record video
       // div_maybe(-100*MEM(236 + MVR_190_STRUCT) - \
       // 100*MEM(244 + MVR_190_STRUCT) - 100*MEM(384 + MVR_190_STRUCT) - \
       // 100*MEM(392 + MVR_190_STRUCT) + 100*MEM(240 + MVR_190_STRUCT) + \
       // 100*MEM(248 + MVR_190_STRUCT), \
       // - MEM(236 + MVR_190_STRUCT) - MEM(244 + MVR_190_STRUCT) + \
       // MEM(240 + MVR_190_STRUCT) +  MEM(248 + MVR_190_STRUCT)) */
#define MVR_FRAME_NUMBER (*(int*)(220 + MVR_190_STRUCT))
//#define MVR_LAST_FRAME_SIZE (*(int*)(512 + MVR_752_STRUCT))
#define MVR_BYTES_WRITTEN MEM((212 + MVR_190_STRUCT))

#define IMGPLAY_ZOOM_LEVEL_ADDR (0x2CBC) //wrong, code looks different

/* Step 76: trap-focus OSD constants.  These are pure screen coordinates and
 * display strings - no firmware addresses - so the 5D3 values are safe on the
 * 720x480 visible window.  The 5DS skeleton consts.h simply never had them,
 * which was the only reason FEATURE_TRAP_FOCUS failed to compile once the
 * full upstream feature set was inherited. */
#define DISPLAY_TRAP_FOCUS_POS_X 50
#define DISPLAY_TRAP_FOCUS_POS_Y 360
#define DISPLAY_TRAP_FOCUS_MSG       "TRAP FOCUS"
#define DISPLAY_TRAP_FOCUS_MSG_BLANK "          "

/* Step 76: FEATURE_ARROW_SHORTCUTS uses this as menu help text only (no
 * key code).  5D3 uses "RATE"; the 5Ds has the same rating button.  The
 * shortcut behaviour itself still needs a run on the body to confirm.
 *
 * Step 84: this line did not exist at step 75.  With the full feature set
 * disabled, FEATURE_ARROW_SHORTCUTS is undefined and menuindex.c raises
 * #error "Please remove unused definition of ARROW_MODE_TOGGLE_KEY".
 * Keep it scoped to the full-feature build that actually needs it. */
#if defined(CONFIG_BRINGUP_ALL_FEATURES_TRIAL) || defined(FEATURE_ARROW_SHORTCUTS)
#define ARROW_MODE_TOGGLE_KEY "RATE"
#endif
