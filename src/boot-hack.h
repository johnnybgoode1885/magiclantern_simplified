#ifndef __BOOT_HACK_H_
#define __BOOT_HACK_H_

int magic_is_off();
void _disable_ml_startup();

#ifdef CONFIG_5D4
void _cancel_disable_ml_startup();

/* boot-time GUI event log, see init.c */
enum boot_event_kind {
    BOOT_EVT_GUI = 0,           /* event received by gui_main_task */
    BOOT_EVT_SET_HW,            /* SET press with hardware-switch shape */
    BOOT_EVT_SET_OTHER,         /* SET-coded event that is not a switch press */
    BOOT_EVT_SET_RELEASE,       /* SET release before the startup decision */
    BOOT_EVT_INIT_START,        /* my_big_init_task started */
    BOOT_EVT_DECISION,          /* param = skip request, arg = REQUIRE.SET */
    BOOT_EVT_ML_STARTED,
};
void boot_event_record(int kind, int type, int param, void *obj, int arg);
#endif

/* Blocks execution until config is read */
void hold_your_horses();

#endif // __BOOT_HACK_H
