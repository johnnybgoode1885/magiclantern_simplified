#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "../usbhost_probe/sample.h"

static MENU_UPDATE_FUNC(status_update)
{
    uint32_t d[12];
    host_sample(d);
    MENU_SET_RINFO("%x/%x/%x",d[0],d[1],d[2]);
    MENU_SET_HELP("HDD %08x   Drives %d%d%d   Config %d/%d",
                  d[3],d[8],d[5],d[4],d[6],d[7]);
}
static struct menu_entry info[]={{
    .name="USB host evidence",
    .update=status_update,
    .help="RAM only. State / USB HAL / connection. Records no files."
}};
static unsigned int start_info(void)
{
    if (!is_camera("5D4","1.3.3") || !matches_rom()) return 1;
    menu_add("Debug",info,COUNT(info));
    return 0;
}
static unsigned int stop_info(void)
{
    menu_remove("Debug",info,COUNT(info));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(start_info)
    MODULE_DEINIT(stop_info)
MODULE_INFO_END()
