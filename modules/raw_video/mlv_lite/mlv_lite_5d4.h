#ifndef MLV_LITE_5D4_H
#define MLV_LITE_5D4_H

#include <menu.h>
#include <ml-cbr.h>

extern int raw_5d4_shoot_mode;
extern int raw_5d4_scene, raw_5d4_shot, raw_5d4_take, raw_5d4_marker;
#ifdef MLV_5D4_RECORDER
ml_cbr_action mlv_lite_5d4_usb(const char *event, void *data);
ml_cbr_action mlv_lite_5d4_remote(const char *event, void *data);

ml_cbr_action mlv_lite_5d4_restart(const char *event, void *data);

/* 5D4: record Canon's 4K/25 frames through the core redirect hooks. */
void mlv_lite_5d4_resolution(struct menu_entry *entry, struct menu_entry *crop,
                             int *area, int *lj_area);
void mlv_lite_5d4_init(volatile int *raw_video_enabled, int *buffers, int *write_live,
                       int *card_mode, int *half_rate, int *lossless, int *prewrite, int *startup_warmup);
void mlv_lite_5d4_update(struct menu_entry *entry, struct menu_display_info *info);
int mlv_lite_5d4_busy(void);
/* Raw keypress hook (5D4 1080p "Canon video off"): 0 = event consumed. */
int mlv_lite_5d4_keypress(unsigned int raw_param);
/* from the shoot task */
void mlv_lite_5d4_poll(void);

#else   /* other cameras: see Makefile */
static inline void mlv_lite_5d4_resolution(struct menu_entry *entry, struct menu_entry *crop,
                                           int *area, int *lj_area) {}
static inline void mlv_lite_5d4_init(volatile int *raw_video_enabled, int *buffers, int *write_live,
                                     int *card_mode, int *half_rate, int *lossless, int *prewrite, int *startup_warmup) {}
static inline void mlv_lite_5d4_update(struct menu_entry *entry, struct menu_display_info *info) {}
static inline int mlv_lite_5d4_busy(void) { return 0; }
static inline int mlv_lite_5d4_keypress(unsigned int raw_param) { return 1; }
static inline void mlv_lite_5d4_poll(void) {}
#endif

#endif
