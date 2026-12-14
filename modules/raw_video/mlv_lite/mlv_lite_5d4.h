#ifndef MLV_LITE_5D4_H
#define MLV_LITE_5D4_H

#include <menu.h>

/* 5D4: record Canon's 4K/25 frames through the core redirect hooks. */
void mlv_lite_5d4_resolution(struct menu_entry *entry, struct menu_entry *crop,
                             int *area, int *lj_area);
void mlv_lite_5d4_init(volatile int *raw_video_enabled, int *buffers, int *write_live,
                       int *card_mode, int *half_rate, int *lossless);
void mlv_lite_5d4_update(struct menu_entry *entry, struct menu_display_info *info);
int mlv_lite_5d4_busy(void);
/* Raw keypress hook (5D4 1080p "Canon video off"): 0 = event consumed. */
int mlv_lite_5d4_keypress(unsigned int raw_param);

#endif
