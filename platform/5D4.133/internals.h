/**
 * Camera internals for 5D Mark IV 1.3.3
 */

// Has SD and CF slots
#define CONFIG_DUAL_SLOT

// This camera has a DIGIC VI chip
#define CONFIG_DIGIC_VI

// Digic 6 does not have bitmap font in ROM, try to load it from card
#define CONFIG_NO_BFNT

// wanted to get raw_rec_vsync_cbr running via vsync_func, for mlv_lite
#define CONFIG_EVF_STATE_SYNC

// SRM_BUFFER_SIZE measured on-camera 2026-11-28; ML srm_malloc itself not yet exercised on 5D4
//#define CONFIG_MEMORY_SRM_NOT_WORKING

#define CONFIG_MALLOC_STRUCT_V2

#define CONFIG_TASK_STRUCT_V2
#define CONFIG_TASK_ATTR_STRUCT_V4
