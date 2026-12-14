#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <edmac.h>

/* FEB82484 has 50 entries. Start on the Bayer stream. Avoid reading
 * live MMIO on potentially unclocked engines, even for the status bit. */
static int channel = 8;

static MENU_UPDATE_FUNC(show_channel)
{
    unsigned ch = channel;
    if (ch >= 50) return;
    unsigned dir = edmac_get_dir(ch);
    MENU_SET_VALUE("%s %u", dir == EDMAC_DIR_WRITE ? "Write" : "Read", ch);
    MENU_SET_RINFO("%08x", edmac_get_base(ch));
    MENU_SET_HELP("Shadow address %08x   YB/XB %08x",
                  edmac_get_address(ch), edmac_get_length(ch));
}

static struct menu_entry viewer[] = {
    {
        .name = "EDMAC channel",
        .priv = &channel,
        .max = 49,
        .update = show_channel,
        .help = "Cached values may be stale or unavailable.",
    }
};

static unsigned int viewer_init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    menu_add("Debug", viewer, COUNT(viewer));
    return 0;
}

static unsigned int viewer_deinit(void)
{
    menu_remove("Debug", viewer, COUNT(viewer));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(viewer_init)
    MODULE_DEINIT(viewer_deinit)
MODULE_INFO_END()
