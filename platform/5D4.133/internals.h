/**
 * Camera internals for 5D Mark IV 1.3.3
 */

// Has SD and CF slots
#define CONFIG_DUAL_SLOT

// Full-frame sensor (depth of field, crop factor)
#define CONFIG_FULLFRAME

// This camera has a DIGIC VI chip
#define CONFIG_DIGIC_VI

// Digic 6 does not have bitmap font in ROM, try to load it from card
#define CONFIG_NO_BFNT

// wanted to get raw_rec_vsync_cbr running via vsync_func, for mlv_lite
#define CONFIG_EVF_STATE_SYNC

// SRM_BUFFER_SIZE measured on-camera 2026-11-28; ML srm_malloc itself not yet exercised on 5D4
//#define CONFIG_MEMORY_SRM_NOT_WORKING

#define CONFIG_MALLOC_STRUCT_V2

// Canon allows 119 tasks. A saved Live View dump with ML shows 114 in use,
// and Canon's USB tasks come on top while ML starts. With the cable in at
// boot, task_create failed in ml_init (KerTask.c:191, Err 70).
#define CONFIG_INCREASE_MAX_TASKS 16

#define CONFIG_TASK_STRUCT_V2

// AF microadjustment has separate wide and tele values, as on the 5D3.
// CONFIG_AFMA_EXTENDED (+/-100) is not verified here, so Canon's +/-20 applies.
#define CONFIG_AFMA
#define CONFIG_AFMA_WIDE_TELE

// Microadjustment is saved in the camera. This opt-in lets Dot-Tune change it.
// Without it, Dot-Tune only shows the current values.
#define CONFIG_5D4_AFMA_WRITES
#define CONFIG_TASK_ATTR_STRUCT_V4
