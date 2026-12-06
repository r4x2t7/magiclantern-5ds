/** \file
 * The bring-up hook layer (5DS 1.1.4 port, step 66).
 *
 * One place that lists every seam this port has taken over, so the counters in
 * init.c, the GUI wrappers in gui.c, the property tap and the menu page all
 * agree on what "hook 4" means.  Without this the ids were an enum in one file
 * and a guess in the next, which is the kind of bug that reads as "the hook
 * never fired".
 */

#ifndef ML_HOOKS_H
#define ML_HOOKS_H

/* One id per hook.  Order is part of the card log - append, never renumber. */
enum ml_hook_id
{
    HK_SWITCH = 0,  /* scheduler calls (one per task switch) */
    HK_NEWTASK,     /* a task added to the census */
    HK_OVERRIDE,    /* replaced through the address table */
    HK_NAMED,       /* replaced through the name table */
    HK_GUI_EVT,     /* non-button GUI events wrapped (types 1..6) */
    HK_GUI_KEY,     /* button events seen by the GUI hook (type 0) */
    HK_PROP,        /* property notifications tapped */
    HK_LV,          /* reads of DispVCtrl (+0x78) */
    HK_N
};

/** Bump a counter.  Memory only - safe from the scheduler and from Canon tasks. */
void ml_hook_hit(int id);

/** Read a counter back (0 for an unknown id). */
unsigned int ml_hook_get(int id);

/** Task census, as seen by the dispatch hook. */
int      ml_hook_task_count(void);
uint32_t ml_hook_task_switches(void);
const char *ml_hook_task_name(int i);
uint32_t ml_hook_task_entry(int i);

/** Write the counter block to the card log.  Call from ML's own task only. */
void bringup_hooks_dump(void);

/** Write the GUI event block to the card log.  Returns 1 when it changed. */
int bringup_gui_event_dump(void);

/** Write the property tap to the card log.  Returns 1 when it changed. */
int bringup_prop_dump(void);

/** Record a property notification.  Called from Canon's PropMgr task. */
void bringup_prop_note(uint32_t property, const void *buf, unsigned len);

#endif /* ML_HOOKS_H */
