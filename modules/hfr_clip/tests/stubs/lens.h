#pragma once
struct li { int iso, iso_auto, iso_analog_raw, iso_digital_ev, wb_mode, kelvin, WBGain_R, WBGain_G, WBGain_B, wbs_gm, wbs_ba; }; extern struct li lens_info;
extern char camera_model[32], camera_serial[32]; extern int camera_model_id;
static inline int get_current_shutter_reciprocal_x1000(void) { return 200000; }
