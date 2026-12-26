/* 5D4 photo entry point. The legacy silent capture and lossless backends
 * program older DMA and codec registers and cannot be linked on DIGIC 6+. */
#include <module.h>
#include <dryos.h>
#include <config.h>

void hdrplus_photo_add_menu(void);
void hdrplus_photo_stop(void);

CONFIG_INT("hdrplus.shots", hdrplus_shots, 4);
CONFIG_INT("hdrplus.method", hdrplus_method, 0);

static unsigned int silent_init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    hdrplus_photo_add_menu();
    return 0;
}

static unsigned int silent_deinit(void)
{
    hdrplus_photo_stop();
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(silent_init)
    MODULE_DEINIT(silent_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(hdrplus_shots)
    MODULE_CONFIG(hdrplus_method)
MODULE_CONFIGS_END()
