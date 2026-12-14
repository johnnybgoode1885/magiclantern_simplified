#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "property.h"
#include "clock_test.h"

static int armed;
static unsigned page;
static MENU_SELECT_FUNC(arm_test)
{
    if (result.count) { page^=1; return; }
    armed=!armed && !result.count && ready();
}
static MENU_SELECT_FUNC(run_test)
{
    if (!armed) return;
    armed=0;
    sample();
}
static MENU_UPDATE_FUNC(show_test)
{
    if (result.count)
    {
        const uint32_t *v=result.v+page*3;
        MENU_SET_VALUE("%d %08x",page+1,v[0]);
        MENU_SET_HELP("%08x %08x  SET: next",v[1],v[2]);
    }
    else if (!ready())
    {
        armed=0;
        MENU_SET_VALUE("Blocked");
        MENU_SET_HELP("Unplug USB. Idle stills, Live View off.");
    }
    else
    {
        MENU_SET_VALUE("%s",armed?"Q: test":"SET: arm");
        MENU_SET_HELP("USB unplugged only. May freeze. SET cancels after arming.");
    }
}
static struct menu_entry info[]={{
    .name="USB clocks v6", .select=arm_test,.select_Q=run_test,.update=show_test,
    .help="Unplug USB. SET to arm, Q to sample once. May freeze."
}};
static unsigned int start_test(void)
{
    if (!is_camera("5D4","1.3.3")) return 1;
    menu_add("Debug",info,COUNT(info));
    return 0;
}
static unsigned int stop_test(void)
{
    menu_remove("Debug",info,COUNT(info));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(start_test)
    MODULE_DEINIT(stop_test)
MODULE_INFO_END()
