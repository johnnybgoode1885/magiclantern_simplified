/* Movie > Sharpening: turn off Canon's sharpening in movie mode.
 * RAM only. A restart always brings back Canon's own values. */
#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "property.h"
#include "propvalues.h"

static inline uint32_t rd32(uint32_t a) { return *(volatile uint32_t *)(uintptr_t) a; }
static inline uint16_t rd16(uint32_t a) { return *(volatile uint16_t *)(uintptr_t) a; }
static inline void wr16(uint32_t a, uint16_t v) { *(volatile uint16_t *)(uintptr_t) a = v; }

#include "sharp_table.h"

static CONFIG_INT("movie.sharpening.off", sharpening_off, 0);
static int movie_select = -1;
static volatile int stopping;

static int movie_mode_now(void)
{
    /* the property event can arrive before ML updates its own copy */
    if (movie_select >= 0)
        return movie_select == LVMS_ENABLE_MOVIE || shooting_mode == SHOOTMODE_MOVIE;
    return is_movie_mode();
}

/* Photos may use the same table, so Off only applies in movie mode.
 * Nothing is written during H.264 or RAW recording. */
static void apply(void)
{
    uint32_t old = cli();
    if (!RECORDING)
        table_set(sharpening_off && !stopping && movie_mode_now());
    sei(old);
}

static unsigned int mv_sharp_seconds_cbr(unsigned int unused)
{
    apply();
    return 0;
}

PROP_HANDLER(PROP_LV_MOVIE_SELECT)
{
    movie_select = buf[0];
    apply();
}

static MENU_UPDATE_FUNC(sharpening_update)
{
    enum table_state s = table_check();

    if (s == TABLE_WRONG_FIRMWARE)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Unavailable: firmware data is not where 1.3.3 has it.");
    else if (s == TABLE_CHANGED)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Unavailable: sharpening table was changed by something else.");
    else if (s == TABLE_FACTORY_MODE)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Unavailable: Canon is using fixed factory settings.");
    else if (s == TABLE_NOT_LOADED)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Waiting for Canon to load its picture settings.");
    else if (sharpening_off && !movie_mode_now())
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Photo mode: Canon sharpening is kept. Off applies to movies.");
    else if ((s == TABLE_OFF) != !!sharpening_off)
        MENU_SET_WARNING(MENU_WARN_ADVICE, RECORDING ? "Recording: will change after you stop." : "Changing...");
    else if (lv && live_is_off() >= 0 && live_is_off() != !!sharpening_off)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Not in the picture yet. Restart Live View to apply.");
    else if (lv && sharpening_off && live_is_off() == 1)
        MENU_SET_WARNING(MENU_WARN_INFO, "Active now: Canon sharpening is 0 in the running picture.");
}

static struct menu_entry sharpening_menu[] =
{
    {
        .name    = "Sharpening",
        .priv    = &sharpening_off,
        .max     = 1,
        .choices = CHOICES("Canon", "Off"),
        .update  = sharpening_update,
        .help    = "Off: no Canon sharpening, whatever the Picture Style is set to.",
        .help2   = "Canon video only, not RAW. Applies when Live View starts.",
    },
};

static unsigned int mv_sharp_init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    stopping = 0;
    apply();    /* saved Off, before Live View opens if possible */
    menu_add("Movie", sharpening_menu, COUNT(sharpening_menu));
    return 0;
}

static unsigned int mv_sharp_deinit(void)
{
    stopping = 1;
    apply();
    menu_remove("Movie", sharpening_menu, COUNT(sharpening_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(mv_sharp_init)
    MODULE_DEINIT(mv_sharp_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SECONDS_CLOCK, mv_sharp_seconds_cbr, 0)
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_LV_MOVIE_SELECT)
MODULE_PROPHANDLERS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(sharpening_off)
MODULE_CONFIGS_END()
