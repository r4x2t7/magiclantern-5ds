#include <dryos.h>
#include <property.h>
#include <cfn-generic.h>

/*
 * The 5DS keeps ALO / HTP / MLU in the main shooting menus rather than in the
 * Custom Function pages, so the generic property-backed getters are enough.
 * Same situation as 5D4 (DIGIC 6+).
 */
GENERIC_GET_ALO
GENERIC_GET_HTP
GENERIC_GET_MLU
/* GENERIC_SET_MLU - not wired up yet, MLU is read-only on this port */

/*
 * AF button assignment: on this generation the setting lives in a CFn property
 * blob (PROP 0x80010007) at byte offset 9.  The property handler below is
 * disabled until the blob length has been verified against the real camera;
 * until then the getter returns 0 and the setter only updates the local cache,
 * which is exactly what the 5D4 port does.
 */
static int8_t some_cfn[0x2f];

int cfn_get_af_button_assignment(void) { return some_cfn[9]; }

void cfn_set_af_button(int value)
{
    some_cfn[9] = COERCE(value, 0, 2);
    /* prop_request_change(0x80010007, some_cfn, 0x2f); */
}
