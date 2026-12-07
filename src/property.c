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
#define PW_N 32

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
