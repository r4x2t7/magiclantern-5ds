/**
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 * !!! VERY IMPORTANT !!!                                                                                                   !!!
 * !!! For new ports, DISABLE prop_request_change first (see below) !!!                                                     !!!
 * !!! BEFORE enabling it, check and double-check that meaning and valid range of values for each prop_request_change call  !!!
 * !!! are identical to the ones from fully working ports.                                                                  !!!
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 */

/** \file
 * Property handler installation
 *
 * Rather than registering a handler for each property (which seems to overload DryOS),
 * it's probably better to have a single global property handler.
 *
 * Old implementation: property-old.c
 */

#include "dryos.h"
#include "property.h"
#include "bmp.h"
#include "ml-hooks.h"
#include "intro_stubs.h"      /* step 82: generated ROM stub sanity table */

#ifdef CONFIG_DIGIC_678X
#include "property_whitelist.h"
#endif

extern struct prop_handler _prop_handlers_start[];
extern struct prop_handler _prop_handlers_end[];

static void * global_token = NULL;

/* ===== step 66: the property tap =========================================
 *
 * Every notification Canon issues passes through global_property_handler
 * below before it reaches any handler of ours, so this is where a record can
 * be kept without registering a second slave.  The point is not to implement
 * anything - it is to answer the questions that have been open for several
 * steps with a measurement instead of a guess:
 *
 *   - does PROP_GUI_STATE actually move on this body, or does it stay 0
 *     (which is what the erase-key guard in bmp.c depends on)?
 *   - what does Canon announce around a button press, not only at boot?
 *
 * A ring of the last PW_N distinct (property, value) pairs is cheap, survives
 * the boot flood (which earlier rotated a 16 KB card log out from under the
 * measurement), and can be dumped on demand.  Like every other hook here it
 * writes memory only: this runs inside PropMgr, and a card transaction from
 * there is what once stalled the body.
 */
#ifdef CONFIG_BRINGUP_PROP_WATCH
/* Step 82: 32 -> 128.  step 80/81 saw 233 prop notifications but only kept
 * the last 32; with buffered card writes the extra 96 rows cost one extra
 * flush, so keep a much wider window for the offline prop/name analysis. */
#define PW_N 128

struct pw_entry
{
    uint32_t prop;
    uint32_t value;
    uint32_t seq;
};

static volatile struct pw_entry pw[PW_N];
static volatile int pw_head;
static volatile int pw_n;
static volatile uint32_t pw_total;

void bringup_prop_note(uint32_t property, const void *buf, unsigned len)
{
    uint32_t v = 0;

    if (buf)
    {
        if (len >= 4)      memcpy(&v, buf, 4);
        else if (len >= 2) { uint16_t h = 0; memcpy(&h, buf, 2); v = h; }
        else if (len >= 1) v = *(const uint8_t *) buf;
    }

    int last = (pw_head + PW_N - 1) % PW_N;
    if (pw_n > 0 && pw[last].prop == property && pw[last].value == v)
        return;

    pw[pw_head].prop  = property;
    pw[pw_head].value = v;
    pw[pw_head].seq   = ++pw_total;
    pw_head = (pw_head + 1) % PW_N;
    if (pw_n < PW_N) pw_n++;
    ml_hook_hit(HK_PROP);
}

int bringup_prop_dump(void)
{
    extern void boot_log_hex(const char *label, unsigned int v);
    static uint32_t seen;
    if (pw_n == 0 || pw_total == seen) return 0;
    seen = pw_total;

    boot_log_hex("H prop n", (unsigned int) pw_n);

    int first = (pw_head + PW_N - pw_n) % PW_N;
    for (int i = 0; i < pw_n; i++)
    {
        static char lbl[20];
        static const char hx[] = "0123456789ABCDEF";
        int e = (first + i) % PW_N;
        uint32_t p = pw[e].prop;

        /* "H p 8002 0000" - split at the same place the property names use,
         * so 0x80020000 reads as 8002 0000 and not as one long number. */
        lbl[0] = 'H'; lbl[1] = ' '; lbl[2] = 'p'; lbl[3] = ' ';
        for (int k = 0; k < 4; k++) lbl[4 + k] = hx[(p >> (28 - k * 4)) & 0xF];
        lbl[8] = ' ';
        for (int k = 0; k < 4; k++) lbl[9 + k] = hx[(p >> (12 - k * 4)) & 0xF];
        lbl[13] = '\0';

        boot_log_hex(lbl, pw[e].value);
    }
    return 1;
}
#endif

/* we are building a list of property handlers that can be updated and re-registered */
static int actual_num_handlers = 0;
static int actual_num_properties = 0;
static struct prop_handler property_handlers[256];
static unsigned property_list[256];

/* the token is needed for unregistering handlers and property cleanup */
static void global_token_handler(void * token)
{
    global_token = token;
}

//~ static int current_prop_handler = 0;

static void *
global_property_handler(
    unsigned        property,
    void *          UNUSED_ATTR( priv ),
    void *          buf,
    unsigned        len
)
{
    /* Canon stub */
    extern void* _prop_cleanup(void* token, int property);
    
#ifdef CONFIG_5DC
    if (property == 0x80010001) return (void*)_prop_cleanup(global_token, property);
#endif

#ifdef CONFIG_BRINGUP_PROP_TRACE
    /* Bring-up trace (2026-12-06).
     *
     * This function is the only place where our code runs inside a Canon task
     * (PropMgr).  Everything else of ours lives on our own tasks, and those
     * stayed alive for 85 s while the body still reported Err 70 - so the
     * failure is plausibly here: if a handler below faults, PropMgr dies,
     * Canon reports Err 70, and the rest of the system (including the card
     * log) carries on and looks perfectly healthy.
     *
     * Each distinct property is named once, before its handler runs, so the
     * last "0P prop" line on the card is the property that killed PropMgr.
     * Logging only on change keeps this to a few dozen lines instead of one
     * per notification - writing the card on every prop would stall Canon. */
    {
        extern void boot_log_hex(const char *label, unsigned int v);
        static uint32_t last_prop = 0xFFFFFFFF;
        if (property != last_prop)
        {
            last_prop = property;
            boot_log_hex("0P prop", property);
            boot_log_hex("0P len ", len);
        }

        /* Proof of life for PropMgr itself: fires only every 512 notifications,
         * so if the "0H alive" ticks keep coming while these stop, PropMgr is
         * gone and the property above is the one that took it down. */
        static uint32_t prop_calls;
        if (((++prop_calls) & 0x1FF) == 0)
            boot_log_hex("0P calls", prop_calls);
    }
#else
    /* Step 62: the per-property trace is off.
     *
     * Canon emits these notifications dozens of times a second, and the card
     * log is a 16 KB ring - the last read of it was almost entirely
     * "0P prop=0x80020000" with the boot half already rotated out.  Which is
     * why the line that mattered ("T saw", "K entry") could never be seen. */
#endif

#ifdef CONFIG_BRINGUP_PROP_WATCH
    /* Step 66: keep the last PW_N changes in a RAM ring instead.  Same
     * question, no card traffic, and it survives the boot flood. */
    bringup_prop_note(property, buf, len);
#endif

    for (int entry = 0; entry < actual_num_handlers; entry++)
    {
        struct prop_handler *handler = &property_handlers[entry];

        if (handler->property == property)
        {
            /* cache length of property if not set yet */
            if (handler->property_length == 0)
            {
                handler->property_length = len;
            }

            /* signal that our property handler has fired */
            handler->property_ack = 1;

            /* execute handler, if any */
            if (handler->handler != NULL)
            {
#ifdef CONFIG_PROP_HANDLER_TRACE
                /* Bring-up trace (2026-12-06): the property.c init is the one
                 * that takes PropMgr down, and the registration itself is
                 * proven good, so the culprit is one of these handlers.  One
                 * line before, one line after: a "0Qb" without its "0Qa" is
                 * the handler that died, and the entry number in the top
                 * byte names it. */
                extern void boot_log(const char *msg);
                extern void boot_log_hex(const char *label, unsigned int v);
                boot_log_hex("0Qb", ((unsigned)entry << 24) | (property & 0xFFFFFFu));
#endif
                //~ current_prop_handler = property;
                handler->handler(property, priv, buf, len);
                //~ current_prop_handler = 0;
#ifdef CONFIG_PROP_HANDLER_TRACE
                boot_log("0Qa");
#endif
            }
        }
    }
    return (void*)_prop_cleanup(global_token, property);
}


void prop_add_handler (uint32_t property, void *handler)
{
    // SJE TODO investigate and fix all currently denied
    // properties (those known to cause problems on D678 cams)
    #ifdef CONFIG_DIGIC_678X
    const uint32_t deny_count = sizeof(prop_handler_deny) / sizeof(*prop_handler_deny);
    for(uint32_t i = 0;
        deny_count > 0 && i < deny_count;
        i++)
    {
        if (prop_handler_deny[i] == property)
        {
            DryosDebugMsg(0, 15, "not adding prop handler: 0x%x", property);
            return;
        }
    }
    #endif

    //DryosDebugMsg(0, 15, "adding prop handler: 0x%x", property);
#if defined(POSITION_INDEPENDENT)
    handler[entry].handler = PIC_RESOLVE(handler[entry].handler);
#endif
    property_handlers[actual_num_handlers].handler = handler;
    property_handlers[actual_num_handlers].property = property;
    actual_num_handlers++;

    int duplicate = 0;
    for (int i = 0; i < actual_num_properties; i++)
    {
        if (property_list[i] == property)
        {
            duplicate = 1;
            break;
        }
    }

    if (!duplicate)
    {
        property_list[actual_num_properties] = property;
        actual_num_properties++;
    }
    if (actual_num_properties >= COUNT(property_list))
    {
        bmp_printf(FONT_CANON, 0, 0, "Too many prop handlers");
    }
}

void prop_add_internal_handlers ()
{
    struct prop_handler * handler = _prop_handlers_start;

    for ( ; handler < _prop_handlers_end; handler++)
    {
#if defined(POSITION_INDEPENDENT)
        handler->handler = PIC_RESOLVE(handler->handler);
#endif
        prop_add_handler(handler->property, handler->handler);
    }
}

/* this unregisters all ML handlers from canon fiormware */
static void
prop_unregister_handlers()
{
#if defined(CONFIG_UNREGISTER_PROP)
    if (global_token != NULL)
    {
        prop_unregister_slave(global_token);
        global_token = 0;
    }
#endif
}

static void
prop_register_handlers()
{
    if (global_token == NULL)
    {
        prop_register_slave(
            property_list,
            actual_num_properties,
            global_property_handler,
            NULL,
            global_token_handler
        );
    }
}

/* reset handler setup to the state after startup */
void
prop_reset_registration()
{
    prop_unregister_handlers();
    actual_num_properties = 0;
    actual_num_handlers = 0;
    prop_add_internal_handlers();
    prop_register_handlers();
}

/* only re-register handlers in case it was updated in meantime */
void
prop_update_registration()
{
    prop_unregister_handlers();
    prop_register_handlers();
}

/* init function, called on startup */
void
prop_init( void* unused )
{
    prop_reset_registration();
}

#if 0
// for reading simple integer properties
// not reliable in realtime scenarios (race condition?)
int _get_prop(int prop)
{
    int* data = 0;
    size_t len = 0;
    int err = prop_get_value(prop, (void **) &data, &len);
    if (!err) return data[0];
    return 0;
}

// for strings
// not reliable in realtime scenarios (race condition?)
char* _get_prop_str(int prop)
{
    char* data = 0;
    size_t len = 0;
    int err = prop_get_value(prop, (void **) &data, &len);
    if (!err) return data;
    return 0;
}
#endif
/* not reliable


// prop_get_value may take a long time to run, so let's try to use a small cache
int _get_prop_len_uncached(int prop)
{
    int* data = 0;
    size_t len = 0;
    int err = prop_get_value(prop, (void **) &data, &len);
    if (!err) return (int)len;
    return 0;
}

// plc = property length cache
// circular buffer
static int plc_prop[32] = {0};
static int plc_len[32] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static int plc_i = 0;

int _get_prop_len(int prop)
{
    for (int i = 0; i < 32; i++)
    {
        if (plc_prop[i] == prop && plc_len[i] >= 0)
            return plc_len[i];
    }
    int len = get_prop_len_uncached(prop);
    plc_prop[plc_i] = prop;
    plc_len[plc_i] = len;
    plc_i = (plc_i + 1) % 32;
    return len;
}*/

/* return cached length of property */
static uint32_t prop_get_prop_len(uint32_t property)
{
    for (int entry = 0; entry < actual_num_handlers; entry++)
    {
        struct prop_handler *handler = &property_handlers[entry];
        if (handler->property == property)
        {
            return handler->property_length;
        }
    }

    return 0;
}

/* return the acknowledge flag (set if the handler was executed) */
static uint32_t prop_get_ack(uint32_t property)
{
    for (int entry = 0; entry < actual_num_handlers; entry++)
    {
        struct prop_handler *handler = &property_handlers[entry];
        if (handler->property == property)
        {
            return handler->property_ack;
        }
    }

    return 0;
}

/* reset the acknowledge flag (will be set when the handler will get executed again) */
static void prop_reset_ack(uint32_t property)
{
    for (int entry = 0; entry < actual_num_handlers; entry++)
    {
        struct prop_handler *handler = &property_handlers[entry];
        if (handler->property == property)
        {
            handler->property_ack = 0;
        }
    }
}

// FIXME this would be better as a real CONFIG style flag,
// not Digic generation based.  We probably get cleaner code if we
// can limit properties for older cams too, sometimes they special
// case behaviour, where banning an individual property might be cleaner.
#ifdef CONFIG_DIGIC_678X
static int is_prop_allowed(uint32_t property)
{
    for(int32_t i = 0;
        i < (int32_t)(sizeof(prop_write_allow) / sizeof(*prop_write_allow));
        i++)
    {
        if (prop_write_allow[i] == property)
        {
            return 1;
        }
    }
    return 0;
}
#else
static int is_prop_allowed(uint32_t property)
{
    return 1;
}
#endif

/**
 * This is just a safe wrapper for changing camera settings (well... only slightly safer than Canon's)
 * Double-check the len parameter => less chances that our call will cause permanent damage.
 */

/**
 * You can also pass len=0; in this case, the length will be detected automatically.
 * Don't abuse this, only use it for properties where length is camera-specific,
 * and if you call something with len=0, don't forget to back it up with an ASSERT
 * which checks if len is not higher than the max len assumed by ML.
 */


/**
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 * !!! VERY IMPORTANT !!!                                                                                                   !!!
 * !!! For new ports, DISABLE this function first!!!                                                                        !!!
 * !!! BEFORE enabling it, check and double-check that meaning and valid range of values for each prop_request_change call  !!!
 * !!! are identical to the ones from fully working ports.                                                                  !!!
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 */

void prop_request_change(unsigned property, const void* addr, size_t len)
{
#ifdef CONFIG_PROP_REQUEST_CHANGE

    #if defined(CONFIG_40D)
    if (property != PROP_AFPOINT) {
        return;
    }
    #endif

    #if defined(CONFIG_DIGIC_V) && defined(CONFIG_FULLFRAME)
    if (property == PROP_VIDEO_MODE) // corrupted video headers on 5D3
        return;
    #endif

    int correct_len = prop_get_prop_len((int)property);
    if (len == 0)
        len = correct_len;
    if (len == 0)
    {
        char msg[100];
        snprintf(msg, sizeof(msg), "PROP_LEN(%x) = 0", property);
        bmp_printf(FONT(FONT_LARGE, COLOR_WHITE, COLOR_RED), 100, 100, msg);
        ml_assert_handler(msg, __FILE__, __LINE__, __func__);
        info_led_blink(10,50,50);
        return;
    }

    if (property == PROP_BATTERY_REPORT && len == 1)
        goto ok; // exception: this call is correct for polling battery level

    #ifndef CONFIG_5DC
    if (property == PROP_REMOTE_SW1 || property == PROP_REMOTE_SW2)
        ASSERT(len <= 4); // some cameras have len=2, others 4; we pass a single integer as param, so max len is 4
    #endif

    if (correct_len != (int)len)
    {
        char msg[100];
        snprintf(msg, sizeof(msg), "PROP_LEN(%x) correct:%x called:%x", property, correct_len, len);
        bmp_printf(FONT(FONT_MED, COLOR_WHITE, COLOR_RED), 0, 100, msg);
        ml_assert_handler(msg, __FILE__, __LINE__, __func__);
        info_led_blink(10,50,50);
        return;
    }

ok:
    (void)0;
    //~ printf("prop:%x data:%x len:%x\n", property, MEM(addr), len);

    #ifdef CONFIG_DIGIC_678X
    if (is_prop_allowed(property))
    {
        // SJE TODO could put some logging here, but I'm betting
        // DryosDebugMsg() may hang given the context we may be in
        //DryosDebugMsg(0, 15, "changing prop: %x", property);
    }
    else
    { // prop not allowed
        //DryosDebugMsg(0, 15, "prop not allowed: %x", property);
        return;
    }
    #endif

    /* call Canon stub */
    extern void _prop_request_change(unsigned property, const void* addr, size_t len);
    _prop_request_change(property, addr, len);
#endif
}

int prop_request_change_wait(unsigned property, const void* addr, size_t len, int timeout)
{
    if (!is_prop_allowed(property))
        return 0; // avoid timing out if this property cannot be changed

    prop_reset_ack(property);
    prop_request_change(property, addr, len);
    
    if (streq(get_current_task_name(), "PropMgr"))
    {
        /* never wait when called from a property handler (it would lock-up) */
        return 0;
    }

    for (int i = 0; i < timeout/20; i++)
    {
        msleep(20);
        if (prop_get_ack(property))
        {
            return 1;
        }
    }
    return 0;
}

/**
 * For new ports, disable this function on first boots (although it should be pretty much harmless).
 */
INIT_FUNC( __FILE__, prop_init );

/* register those as dummy handlers to make sure we receive them (for getting prop length) */
REGISTER_PROP_HANDLER(PROP_REMOTE_SW1, NULL);
REGISTER_PROP_HANDLER(PROP_REMOTE_SW2, NULL);
REGISTER_PROP_HANDLER(PROP_LV_LENS_DRIVE_REMOTE, NULL);
REGISTER_PROP_HANDLER(PROP_REMOTE_AFSTART_BUTTON, NULL);
REGISTER_PROP_HANDLER(PROP_WB_MODE_PH, NULL);
REGISTER_PROP_HANDLER(PROP_WB_KELVIN_PH, NULL);
REGISTER_PROP_HANDLER(PROP_ICU_AUTO_POWEROFF, NULL);
REGISTER_PROP_HANDLER(PROP_REBOOT, NULL);
REGISTER_PROP_HANDLER(PROP_NUMBER_OF_CONTINUOUS_MODE, NULL);
REGISTER_PROP_HANDLER(PROP_LV_AF_RESULT, NULL);

/* ===========================================================================
 * Step 80 (2026-12-07) - runtime introspection payload.
 *
 * "Reverse engineering from the inside": instead of grinding the static ROM
 * disassembly for symbols that are not there, ask the body to dump what it
 * already has in RAM while it is alive.  The static ROM1.BIN tells us code;
 * these files tell us which code is wired to which data structure at runtime.
 *
 * Why not the official prop_dump() in src/debug.c: it needs prop_get_value(),
 * and that stub is NOT resolved on this port (every platform's
 * _prop_get_value entry is commented out as "unsafe" / "might be good"; 5DS
 * has no entry at all).  What this port DOES have is a passive tap: every
 * property notification Canon issues is recorded by bringup_prop_note() into
 * a small ring (see the CONFIG_BRINGUP_PROP_WATCH block above).  That is a
 * genuine event stream - arguably more useful than a snapshot - but until
 * now it only ever reached B2.TXT, an 8 KB ring log that overwrites itself.
 *
 * What is exported (all to B:/, explicitly):
 *
 *   INTRO.TXT    manifest: versions, memory map, card detection, file list
 *   PROPS.TXT    full prop event ring (seq, id, value, ASCII preview)
 *   HOOKS.TXT    hook hit counters, sampled task table, 52 overlay gates
 *   MEMXREF.TXT  every 32-bit word in the DryOS object pool that points
 *                into Canon ROM (0xFE000000..0xFF000000) -> live function
 *                pointers / vtables, ready for offline xref into ROM1.BIN
 *   MEMIDX.TXT   64-byte hexdumps around the live LV frame / vram pointers
 *
 * Hard constraints, learned the expensive way on this port:
 *   - NO card I/O from a scheduler hook, GUI hook or PropMgr (Err 70).  This
 *     is called from bench's run_in_separate_task, i.e. its own ML task, and
 *     only when the user picks the menu entry after boot has settled.
 *   - NO registers are written, NO prop_request_change, NO clock/MMIO pokes.
 *     Every read is from an address ML already dereferences.
 *   - Explicit "B:/" paths: CONFIG_DUAL_SLOT makes SHOOTING_CARD default to
 *     A:/ CF (step 78), and the tester has no CF card, so a relative path
 *     would silently target a drive that does not exist.
 *   - Every address is range-checked before dereference; all output is bounded.
 * =========================================================================== */

#define INTRO_DRV "B:/"

/* Step 81: batch the card writes.  Step 80 issued one FIO_WriteFile per line
 * (MEMXREF.TXT alone was 633 calls, ~800 writes total) and called
 * FIO_RemoveFile explicitly before every FIO_CreateFile - but FIO_CreateFile
 * already removes the old file inside _FIO_CreateFileEx().  On the first
 * on-camera run that dense card I/O in FHD ALL-I movie mode collided with
 * Canon's storage tasks: Err 70 on the shoulder LCD and a black LV image
 * (the dump itself completed - "Done: INTRO/..." was on screen and all five
 * files landed intact).  Now each file is assembled in a static buffer and
 * flushed only a handful of times; no redundant deletes, no per-line sleeps. */
#define INTRO_BUF_SIZE 8192
static char intro_buf[INTRO_BUF_SIZE];
static int intro_buf_len = 0;
static FILE * intro_cur = NULL;

static void intro_flush(void)
{
    if (intro_cur && intro_cur != (FILE *) -1 && intro_buf_len > 0)
    {
        FIO_WriteFile(intro_cur, intro_buf, (size_t) intro_buf_len);
    }
    intro_buf_len = 0;
}

static FILE * intro_create(const char * name)
{
    char path[24];
    snprintf(path, sizeof(path), "%s%s", INTRO_DRV, name);
    intro_buf_len = 0;
    intro_cur = FIO_CreateFile(path);   /* removes any old file internally */
    return intro_cur;
}

static void intro_close(FILE * f)
{
    intro_flush();
    if (f && f != (FILE *) -1) FIO_CloseFile(f);
    intro_cur = NULL;
}

static void intro_put(FILE * f, const char * s)
{
    if (!f || f == (FILE *) -1 || !s) return;
    int n = (int) strlen(s);
    if (n <= 0) return;
    if (n > INTRO_BUF_SIZE) n = INTRO_BUF_SIZE;
    if (intro_buf_len + n >= INTRO_BUF_SIZE) intro_flush();
    memcpy(intro_buf + intro_buf_len, s, (size_t) n);
    intro_buf_len += n;
}

static void intro_putf(FILE * f, const char * fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    /* Canon's vsnprintf writes n+1 bytes (see src/stdio.c), so pass n-1. */
    vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    intro_put(f, line);
}

/* 64 bytes around a live pointer, with an ASCII column.  Addresses are Canon
 * uncached aliases (0x7F...) or plain RAM; both are already read by ML. */
static void intro_hexdump(FILE * f, const char * label, uint32_t addr, int n)
{
    char line[192];
    if (!f || f == (FILE *) -1) return;

    intro_putf(f, "\n[%s] 0x%08X\n", label, addr);
    if (addr < 0x00001000u || addr >= 0x80000000u || (addr & 3u))
    {
        intro_put(f, "  skipped: not a sane, aligned RAM pointer\n");
        return;
    }

    const uint8_t * p = (const uint8_t *) addr;
    for (int off = 0; off < n; off += 16)
    {
        int m = n - off;
        if (m > 16) m = 16;

        int o = snprintf(line, sizeof(line), "  0x%08X :", addr + off);
        for (int i = 0; i < m && o < (int) sizeof(line) - 8; i++)
            o += snprintf(line + o, sizeof(line) - o, " %02X", p[off + i]);
        for (int i = m; i < 16 && o < (int) sizeof(line) - 24; i++)
            o += snprintf(line + o, sizeof(line) - o, "   ");
        o += snprintf(line + o, sizeof(line) - o, " |");
        for (int i = 0; i < m && o < (int) sizeof(line) - 3; i++)
        {
            uint8_t c = p[off + i];
            o += snprintf(line + o, sizeof(line) - o, "%c",
                          (c >= 32 && c < 127) ? (char) c : '.');
        }
        o += snprintf(line + o, sizeof(line) - o, "|\n");
        intro_put(f, line);
    }
}

/* Step 82: verify every ROM stub address against the bytes actually mapped
 * in the running camera.  This is the on-camera counterpart of finsig/bindiff
 * and needs no reference firmware: a real Thumb-2 function entry starts with
 * a PUSH (2D E9 / B5xx / 2D ED), an ARM entry with E9 2D / E1 A0 C0 0D,
 * while an address that lands inside ASCII text or zeros is a guaranteed
 * crash when called.  Pure reads from Canon's own ROM mapping. */
static void intro_stub_scan(FILE * f)
{
    intro_put(f, "# addr name kind unverified first16 verdict\n");
    for (int i = 0; i < INTRO_STUB_N; i++)
    {
        uint32_t a = intro_stub_list[i].addr;
        const uint8_t * p = (const uint8_t *) a;
        char hex[64];
        int o = 0;
        for (int j = 0; j < 16; j++)
            o += snprintf(hex + o, sizeof(hex) - o, "%02X", p[j]);

        int printable = 0;
        for (int j = 0; j < 16; j++)
            if (p[j] >= 32 && p[j] < 127) printable++;

        const char * verdict;
        if (p[0] == 0x2D && p[1] == 0xE9) verdict = "THUMB_PUSH_W";
        else if (p[1] == 0xB5 || p[1] == 0xB4) verdict = "THUMB_PUSH";
        else if (p[2] == 0x2D && p[3] == 0xE9) verdict = "ARM_STMFD";
        else if (p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0) verdict = "ZERO_BAD";
        else if (printable >= 13) verdict = "ASCII_BAD";
        else verdict = "UNKNOWN_CHECK";

        intro_putf(f, "0x%08X %s %s %d %s %s\n",
                   a, intro_stub_list[i].name, intro_stub_list[i].kind,
                   intro_stub_list[i].unverified, hex, verdict);
    }
    intro_putf(f, "# total %d stubs\n", INTRO_STUB_N);
}

/* Step 82: full GUI event snapshot - which event types are reaching ML at
 * all, and the last payload.  Directly answers "the ML menu won't open". */
static void intro_gui(FILE * f)
{
    extern void bringup_gui_event_snapshot(unsigned int *, unsigned int *, int);
    extern int bringup_gui_event_slots(void);
    unsigned int counts[16], last4[64];
    int n = bringup_gui_event_slots();
    if (n > 16) n = 16;
    for (int i = 0; i < 16; i++) counts[i] = 0;
    for (int i = 0; i < 64; i++) last4[i] = 0;
    bringup_gui_event_snapshot(counts, last4, n);
    intro_put(f, "# slot count last_param last_arg last_obj last_type\n");
    for (int i = 0; i < n; i++)
        intro_putf(f, "%d %d 0x%08X 0x%08X 0x%08X 0x%08X\n",
                   i, counts[i], last4[i*4+0], last4[i*4+1],
                   last4[i*4+2], last4[i*4+3]);
}

/* Sweep the DryOS object pool for words pointing into Canon ROM.  This is
 * the "other kind of decompilation": no disassembler, just live vtables and
 * callback pointers that map data structures straight to ROM code. */
static void intro_memxref(FILE * f)
{
    extern uint32_t ml_dryos_user_start, ml_dryos_user_len;
    extern uint32_t ml_dryos_objs_start, ml_dryos_objs_end;

    uint32_t s = ml_dryos_objs_start;
    uint32_t e = ml_dryos_objs_end;

    intro_putf(f, "# RAM -> ROM pointer candidates\n");
    intro_putf(f, "# user_start=0x%08X user_len=0x%08X objs_start=0x%08X objs_end=0x%08X\n",
               ml_dryos_user_start, ml_dryos_user_len, s, e);
    intro_put(f, "# format: RAM_ADDR ROM_TARGET\n");

    if (!s || !e || e <= s || (e - s) > 0x80000u ||
        s < 0x00001000u || e >= 0x80000000u)
    {
        intro_put(f, "# skipped: object-pool bounds not sane on this boot\n");
        return;
    }

    int hits = 0;
    for (uint32_t a = (s + 3u) & ~3u; a + 4 <= e && hits < 4096; a += 4)
    {
        uint32_t v = *(const uint32_t *) a;
        if (v >= 0xFE000000u && v < 0xFF000000u)
        {
            intro_putf(f, "0x%08X 0x%08X\n", a, v);
            hits++;
        }
    }
    intro_putf(f, "# total %d candidates (cap 4096)\n", hits);
}

/* The prop ring lives in the CONFIG_BRINGUP_PROP_WATCH block above and is
 * static, so the snapshot has to be produced in this file. */
#ifdef CONFIG_BRINGUP_PROP_WATCH
static void intro_props(FILE * f)
{
    intro_put(f, "# seq prop_id value ascii\n");
    intro_putf(f, "# ring: %d of %d entries, %d notifications seen\n",
               pw_n, PW_N, pw_total);

    int first = (pw_head + PW_N - pw_n) % PW_N;
    for (int i = 0; i < pw_n; i++)
    {
        int k = (first + i) % PW_N;
        uint32_t p = pw[k].prop;
        uint32_t v = pw[k].value;
        char a[5];
        for (int b = 0; b < 4; b++)
        {
            uint8_t c = (v >> (24 - 8 * b)) & 0xFF;
            a[b] = (c >= 32 && c < 127) ? (char) c : '.';
        }
        a[4] = '\0';
        /* Canon's vsnprintf has NO %u (it prints the letter u) - %d only. */
        intro_putf(f, "%08d %08X %08X %s\n", pw[k].seq, p, v, a);
    }
}
#else
static void intro_props(FILE * f)
{
    intro_put(f, "# CONFIG_BRINGUP_PROP_WATCH not enabled in this build\n");
}
#endif

/* Core entry point; resolved by bench through the module symbol table. */
void introspect_run(void)
{
    extern unsigned int ml_hook_get(int id);
    extern int ml_hook_task_count(void);
    extern uint32_t ml_hook_task_switches(void);
    extern const char * ml_hook_task_name(int i);
    extern uint32_t ml_hook_task_entry(int i);
    extern void bringup_overlay_gates(uint32_t * g);

    static const char * const hook_label[8] = {
        "switch", "newtask", "override", "named",
        "gui_evt", "gui_key", "prop", "lv"
    };
    static const char * const gate_name[52] = {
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
        "hist_total", "hist_bin0", "hist_bin127", "hist_peak"
    };

    uint32_t t0 = (uint32_t) get_ms_clock();
    /* Step 82: NO screen drawing.  Step 80/81 painted two bmp_printf lines
     * here ("Introspection dump -> B:/ ..." and "Done: ...TXT" top-left).
     * In non-LV mode the BMP VRAM belongs to Canon's GUI; writing into it
     * from a parked task is the best explanation for the Err 70 + "ML menu
     * won't open" that persisted after card I/O was buffered down to 5 writes.
     * The dump is now completely silent on screen - files on B:/ are the
     * only output. */

    /* ---- manifest ---------------------------------------------------- */
    FILE * m = intro_create("INTRO.TXT");
    intro_put(m,
        "ML 5DS runtime introspection payload (step 82)\n"
        "READ-ONLY. Auto once ~30 s after boot, or Debug menu. No registers written.\n"
        "Step 82: no bmp_printf (GUI-safe), ROM base corrected to 0xFE000000,\n"
        "         prop ring 32->128, wider pointer sweep, ROM offsets inlined.\n"
        "Parsed by tools/introspect_parse.py -> INTRO_SUMMARY.md\n"
        "Cross-referenced by tools/rom_xref.py -> ROM_XREF_REPORT.md\n\n");
    intro_putf(m, "t_ms=%d\n", t0);
    intro_putf(m, "A:/=%d  B:/=%d\n", is_dir("A:/"), is_dir("B:/"));
    intro_putf(m, "ROM1 load base=0xFE000000 size=0x02000000 (32 MB, already dumped)\n");
    intro_putf(m, "ROM1 firmware_entry=0xFE0A0000 (file offset 0x000A0000)\n");
    intro_putf(m, "ROM pointer range for MEMXREF.TXT: 0xFE000000..0xFEFFFFFF\n");
    intro_putf(m, "file_offset = ROM_TARGET - 0xFE000000\n\n");
    intro_put(m,
        "Files:\n"
        "  PROPS.TXT    prop notification event stream (seq / id / value / ascii)\n"
        "  HOOKS.TXT    hook counters, sampled task table, 52 overlay gates\n"
        "  GUI.TXT      GUI event type counters + last payload (menu diagnosis)\n"
        "  STUBS.TXT    first 16 bytes at each of 74 ROM stubs, live verdict\n"
        "  MEMXREF.TXT  RAM->ROM pointers from DryOS object pool (live vtables)\n"
        "  MEMIDX.TXT   64-byte hexdumps around live LV frame / vram pointers\n\n"
        "Caveats:\n"
        "  - prop_get_value() is NOT resolved on this port; PROPS.TXT is the\n"
        "    passive event ring, not a full property-space scan.\n"
        "  - MEMXREF.TXT candidates are raw words, not verified code entry\n"
        "    points; resolve them against ROM1.BIN offline.\n"
        "  - STUBS.TXT ASCII_BAD / ZERO_BAD entries are stubs that WILL crash\n"
        "    when called; re-locate them offline with tools/rom_xref.py.\n"
        "  - All paths are B:/ because SHOOTING_CARD defaults to A:/ CF here.\n");
    intro_close(m);

    /* ---- prop event stream ------------------------------------------- */
    FILE * f = intro_create("PROPS.TXT");
    intro_props(f);
    intro_close(f);

    /* ---- hooks, tasks, overlay gates --------------------------------- */
    f = intro_create("HOOKS.TXT");
    intro_put(f, "[hook counters]\n");
    for (int i = 0; i < 8; i++)
        intro_putf(f, "%d %s %d\n", i, hook_label[i], ml_hook_get(i));

    intro_putf(f, "\n[task table] count=%d switches=%d\n",
               ml_hook_task_count(), ml_hook_task_switches());
    for (int i = 0; i < ml_hook_task_count() && i < 64; i++)
        intro_putf(f, "%d name=%s entry=0x%08X\n",
                   i, ml_hook_task_name(i), ml_hook_task_entry(i));

    uint32_t g[52] = {0};
    bringup_overlay_gates(g);
    intro_put(f, "\n[overlay gates]\n");
    for (int i = 0; i < 52; i++)
        intro_putf(f, "%s = 0x%08X\n", gate_name[i], g[i]);
    intro_close(f);

    /* ---- GUI event routing (step 82: why the ML menu won't open) ------ */
    f = intro_create("GUI.TXT");
    intro_gui(f);
    intro_close(f);

    /* ---- ROM stub sanity, checked against the LIVE mapping ------------ */
    f = intro_create("STUBS.TXT");
    intro_stub_scan(f);
    intro_close(f);

    /* ---- live function pointers --------------------------------------- */
    f = intro_create("MEMXREF.TXT");
    intro_memxref(f);
    intro_close(f);

    /* ---- raw bytes around the live frame pointers --------------------- */
    f = intro_create("MEMIDX.TXT");
    intro_put(f, "Live structure bytes (64 bytes per pointer, read-only)\n");
    intro_hexdump(f, "lv_frame_raw",    g[35], 64);
    intro_hexdump(f, "lv_frame_disp",   g[36], 64);
    intro_hexdump(f, "vram_lv_ptr",     g[37], 64);
    intro_hexdump(f, "lcd_422_ptr",     g[38], 64);
    intro_hexdump(f, "fastrefresh_ptr", g[39], 64);
    intro_putf(f, "\nGeometry: pitch=%d width=%d height=%d bm2lv=(%d,%d,%d,%d)\n",
               g[44], g[45], g[46], g[40], g[41], g[42], g[43]);
    intro_putf(f, "Histogram: total=%d bin0=%d bin127=%d peak=%d\n",
               g[48], g[49], g[50], g[51]);
    intro_close(f);

    /* Step 82: deliberately no on-screen "Done" banner (see comment above).
     * Confirmation is the five files on B:/ plus the B2.TXT heartbeat. */
}

