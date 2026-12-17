#ifndef USBPLUS_REMOTE_H
#define USBPLUS_REMOTE_H
/* Fixed commands, no host addresses, arbitrary keys or property writes. */
enum remote_action {
    REMOTE_STATUS = 32, PHOTO_ON, PHOTO_OFF, MENU_ON, MENU_OFF,
    VERIFY_ON, VERIFY_OFF, SOUND_ON, SOUND_OFF, TEST_TAKE, TEST_STOP
};
struct remote_raw {
    unsigned action, accepted, enabled, format, verify, sound, pending, busy;
};
#define REMOTE_RAW_EVENT "5d4_raw_test"
/* Separate event keeps older recorder/bridge pairs fail-closed. */
#define RAW_RESTART_EVENT "5d4_raw_restart"
enum { RR_NONE, RR_QUEUED, RR_STARTING, RR_READY, RR_REFUSED };
struct raw_restart { unsigned submit, phase, previous, current, generation; };
#define REMOTE_TAKE_MS 13000u
#endif
