#ifndef _cameraspecific_gui_h_
#define _cameraspecific_gui_h_

// button codes as received by gui_main_task
// Switch dispatch starts at FE10A1AA.
#define BGMT_WHEEL_UP 0
#define BGMT_WHEEL_DOWN 1
#define BGMT_WHEEL_LEFT 2
#define BGMT_WHEEL_RIGHT 3

#define BGMT_PRESS_SET 4
#define BGMT_UNPRESS_SET 5

#define BGMT_MENU 6
#define BGMT_INFO 7
#define BGMT_PLAY 0xB
#define BGMT_TRASH 0xD

/*
 * 5D4: legacy DP codes removed.
 * 0x2f and 0x35 belong to the multi-controller on this camera.
 * Leave BGMT_PRESS_DP / BGMT_UNPRESS_DP undefined until their
 * real hardware codes are identified.
 */
#define BGMT_RATE 0x21
#define BGMT_REC 0x1E


// Switch 8, FE10A2B6. 0x13 is the release of 0x12.
#define BGMT_PRESS_ZOOM_IN 0x12
#define BGMT_UNPRESS_ZOOM_IN 0x13

#define BGMT_LV 0x1E
#define BGMT_Q 0x1d

#define BGMT_JOY_CENTER 0x37

/*
 * 5D4 multi-controller button codes.
 * Verified against hardware behavior; these follow the
 * newer DIGIC 6 GUI event layout rather than the 5D3 layout.
 */
#define BGMT_PRESS_UP 0x2f
#define BGMT_PRESS_UP_RIGHT 0x30
#define BGMT_PRESS_UP_LEFT 0x31
#define BGMT_PRESS_RIGHT 0x32
#define BGMT_PRESS_LEFT 0x33
#define BGMT_PRESS_DOWN_RIGHT 0x34
#define BGMT_PRESS_DOWN_LEFT 0x35
#define BGMT_PRESS_DOWN 0x36

#define BGMT_UNPRESS_UDLR 0x2e
/* ML-only edges from EventMgr SW1. Canon event 78 is MADE_QR_MWB. */
#define BGMT_PRESS_HALFSHUTTER (-21)
#define BGMT_UNPRESS_HALFSHUTTER (-20)

/* Zero is wheel-up. Leave unknown flash/ISO movie keys undefined. */
#define GMT_GUICMD_PRESS_BUTTON_SOMETHING 75

#define BGMT_LIGHT 0x20 // the little button for top screen backlight

#define GMT_OLC_INFO_CHANGED 103 // backtrace copyOlcDataToStorage call in gui_massive_event_loop

// FE29098A TBH cases with GUICMD names at FE291688, FE2916A8 and FE291744
#define GMT_GUICMD_START_AS_CHECK 89
#define GMT_GUICMD_OPEN_SLOT_COVER 85
#define GMT_GUICMD_LOCK_OFF 83

#define BTN_ZEBRAS_FOR_PLAYBACK BGMT_LIGHT // what button to use for zebras in Play mode
#define BTN_ZEBRAS_FOR_PLAYBACK_NAME "LIGHT"

#endif
