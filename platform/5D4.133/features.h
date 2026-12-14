#define FEATURE_VRAM_RGBA

// A blank features.h still has many features defined.
// Undef some broken or dangerous ones.

// prevent ML attempting stack unwinding in some cases.
// This does not yet work (assumes ARM, not Thumb).  Alex recommends
// a good looking fix:
// http://www.mcternan.me.uk/ArmStackUnwinding/
#undef CONFIG_CRASH_LOG

#undef CONFIG_ADDITIONAL_VERSION
#define CONFIG_PROP_REQUEST_CHANGE
#define FEATURE_WHITE_BALANCE  /* EXPO01A */
#define FEATURE_EXPO_ISO
#define FEATURE_EXPO_SHUTTER
#define FEATURE_EXPO_APERTURE
#define FEATURE_PICSTYLE
#define FEATURE_REC_PICSTYLE
#undef CONFIG_AUTOBACKUP_ROM

#define FEATURE_SHOW_SHUTTER_COUNT

#define FEATURE_SCREENSHOT

// We can't yet rely on image capture.  Cam crashes due to null pointer,
// I think?  If it fails to AF lock, for example.
#define CONFIG_IMAGE_CAPTURE_NOT_WORKING

#define CONFIG_STATE_OBJECT_HOOKS
#define CONFIG_LIVEVIEW
#define CONFIG_RAW_LIVEVIEW

/* Read-only tools. Drawing requires a validated idle Imac1 FHD frame. */
#define FEATURE_GLOBAL_DRAW
#define FEATURE_HISTOGRAM
#define FEATURE_WAVEFORM
#define FEATURE_SHOW_GUI_EVENTS
#define FEATURE_SHOW_TASKS
#define FEATURE_SHOW_IMAGE_BUFFERS_INFO
