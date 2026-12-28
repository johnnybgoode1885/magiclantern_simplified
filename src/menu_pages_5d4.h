/* The pages of the combined menu on the 5D4: which ML setting goes where.
 * Included by menu.c; menu_live_5d4.h shows these pages in Canon's menu.
 *
 * This is a view over the existing menus. Nothing is moved: each row points to
 * a menu entry in the menu that owns it, and selecting a row selects that entry
 * in that menu, so submenus, help and saved settings work as before. */

#include "menu_icons_5d4.h"

#define PG_ROWS       7
#define QUALITY_ROWS  9     /* only on the page Movie rec quality */
#define PG_ITEMS      9     /* per table line; more than PG_ROWS spill to a next page */
#define PG_MAX_ROWS   320
#define PG_MAX_PAGES  72


/* Canon's own group colours: strip colour set, and a tab type of that group */
#define THEME_RED     1, 0x00
#define THEME_PURPLE  2, 0x0B
#define THEME_BLUE    3, 0x10
#define THEME_YELLOW  4, 0x13
#define THEME_ORANGE  5, 0x18
#define THEME_GREEN   6, 0x20

struct pg_group
{
    const char * name;
    const uint32_t * icon;
    uint8_t theme;          /* Canon's colour set for the tab strip */
    uint8_t rows;           /* tab type whose colours the rows take */
    uint8_t canon;          /* icon id of the Canon group these pages continue, 0 = a group of its own */
};

/* menu = 0 ends a page. entry = 0 takes everything still unplaced in that menu,
 * menu = "*" everything still unplaced anywhere. Those spill over to extra pages. */
struct pg_item
{
    const char * menu;
    const char * entry;
};

struct pg_def
{
    uint8_t group;
    const char * title;
    struct pg_item items[PG_ITEMS + 1];
};

enum { PG_SHOOT, PG_FOCUS, PG_SETUP, PG_RAW, PG_DISPLAY, PG_MODULES, PG_DEBUG, PG_GROUPS };

static const struct pg_group pg_groups[PG_GROUPS] = {
    [PG_SHOOT]   = { "SHOOT",   0,                   THEME_RED,    0x09 },
    [PG_FOCUS]   = { "FOCUS",   0,                   THEME_PURPLE, 0x0A },
    [PG_SETUP]   = { "SETUP",   0,                   THEME_YELLOW, 0x0C },
    [PG_RAW]     = { "RAW",     menu_icon_movie,     THEME_BLUE },
    [PG_DISPLAY] = { "DISPLAY", menu_icon_device_tv, THEME_ORANGE },
    [PG_MODULES] = { "MODULES", menu_icon_cpu,       THEME_GREEN },
    [PG_DEBUG]   = { "DEBUG",   menu_icon_bug,       THEME_RED },
};

/* what Canon's "Movie rec quality" opens: Canon's formats and the RAW ones in one list, see menu_sizes_5d4.h */
#define QUALITY_TITLE "Movie rec quality"
#define QUALITY_LIST  "Movie quality list"
static struct menu_entry pg_quality[QUALITY_ROWS] = {
    { .name = "Codec" }, { .name = "Bit depth" }, { .name = "Movie rec. size" }, { .name = "Destination" }, { .name = "FPS" },
    { .name = "Compressed" }, { .name = "Crop factor" }, { .name = "Aspect ratio" }, { .name = "Bandwidth" },
};
/* Canon's own screen, for 24.00p */
#define CANON_FORMAT  "Canon format"
static struct menu_entry pg_canon_format = {
    .name = CANON_FORMAT,
    .help = "Canon's movie size, frame rate and compression.",
    .help2 = "Needs the camera in movie mode.",
};

static const struct pg_def pg_defs[] = {
    { PG_SHOOT, "Exposure", {
        { "Expo", "ISO" }, { "Expo", "Shutter" }, { "Expo", "Aperture" }, { "Expo", "Auto ETTR" },
        { "Expo", "Auto exposure" }, { "Shoot", "Exposure match" }, { "Shoot", "Motion freeze" } } },
    { PG_SHOOT, "Color and look", {
        { "Expo", "White Balance" }, { "Expo", "Picture Style" }, { "Expo", "Auto Lighting Optimizer" }, { "Overlay", "Film simulation" } } },
    { PG_SHOOT, "Movie", {
        { "Movie", "HDR video" }, { "Movie", "Canon HDR movie" }, { "Movie", "Canon REC monitor" }, { "Movie", "Shutter planner" },
        { "Movie", "Scene watch" }, { "Movie", "Long movies" }, { "Movie", "Sharpening" } } },
    { PG_SHOOT, "HDR and ND", {
        { "Shoot", "HDR+ / Night Sight" }, { "Shoot", "HDR range" }, { "Shoot", "HDR shot plan" }, { "Shoot", "HDR next shutter" },
        { "Shoot", "HDR prompts" }, { "Shoot", "ND exposure" }, { "Shoot", "ND by duration" } } },
    { PG_SHOOT, "Photo tools", {
        { "Shoot", "Silent Picture" }, { "Shoot", "Burst monitor" }, { "Shoot", "Canon Bulb Timer" }, { "Shoot", "Shot continuity" },
        { "Shoot", "Photo sequence" }, { "Shoot", "Sequence cues" }, { "Shoot", "Series review" } } },
    { PG_SHOOT, "Timelapse", {
        { "Shoot", "Timelapse plan" }, { "Shoot", "Interval cues" }, { "Shoot", "Exposure ramp" }, { "Shoot", "Ramping options" },
        { "Shoot", "Timelapse review" }, { "Shoot", "Post Deflicker" } } },
    { PG_SHOOT, "More", { { "Movie", 0 }, { "Movie Tweaks", 0 }, { "Audio", 0 }, { "Expo", 0 }, { "Shoot", 0 } } },

    { PG_RAW, QUALITY_TITLE, {
        { "RAW video", QUALITY_LIST } } },
    { PG_RAW, "Sound and takes", {
        { "RAW video", "Sound" }, { "RAW video", "Audio monitor" }, { "RAW video", "Slate and markers" }, { "RAW video", "Take controls" },
        { "RAW video", "Pre-record" }, { "RAW video", "Pre trigger" }, { "RAW video", "Rec trigger" } } },
    { PG_RAW, "Picture", {
        { "RAW video", "RAW standby" }, { "RAW video", "RAW histogram" }, { "RAW video", "FHD review" }, { "RAW video", "Playback" },
        { "RAW video", "HDR+ output" }, { "RAW video", "Canon video" }, { "RAW video", "Time left" } } },
    { PG_RAW, "Special clips", {
        { "RAW video", CANON_FORMAT },
        { "Movie", "Two-card RAW" }, { "Movie", "Crop mode" }, { "Movie", "High speed RAW clip" }, { "Movie", "Long-row RAW take" },
        { "Shoot", "Long-row RAW take" }, { "Shoot", "Creative modes" } } },
    { PG_RAW, "Card and memory", {
        { "RAW video", "Card warm-up" }, { "RAW video", "Adaptive writes" }, { "RAW video", "Write while recording" },
        { "RAW video", "Frame buffers" }, { "RAW video", "Extra RAW buffer" }, { "RAW video", "Spare memory" },
        { "RAW video", "Card Spanning" } } },
    { PG_RAW, "Logs and checks", {
        { "RAW video", "Clip timing" }, { "RAW video", "Log settings" }, { "RAW video", "LJ next take" }, { "RAW video", "Huffman advice" },
        { "RAW video", "Profile LJ92" }, { "RAW video", "Profile batch" }, { "RAW video", "Verify LJ92" } } },
    { PG_RAW, "More", { { "RAW video", 0 }, { "RAW video (MLV)", 0 } } },

    { PG_FOCUS, "Manual focus", {
        { "Focus", "MF Confirm" }, { "Focus", "Focus marks" }, { "Focus", "Focus travel" }, { "Focus", "Pull rehearsal" },
        { "Focus", "Focus sequence" }, { "Focus", "Focus preset" } } },
    { PG_FOCUS, "Depth and AF", {
        { "Focus", "Depth of field" }, { "Focus", "DOF Settings" }, { "Focus", "Stack guide" }, { "Focus", "Stack auto-next" },
        { "Focus", "Focus Patterns" }, { "Focus", "DotTune AFMA" }, { "Focus", "OVF focus log" } } },
    { PG_FOCUS, "More", { { "Focus", 0 } } },

    { PG_DISPLAY, "Overlays", {
        { "Overlay", "Global Draw" }, { "Overlay", "Histogram" }, { "Overlay", "Waveform" }, { "Overlay", "LCD aid" },
        { "Overlay", "Shutter angle" } } },
    { PG_DISPLAY, "Framing", {
        { "Overlay", "Cropmark guides" }, { "Overlay", "Movie framing" }, { "Overlay", "Photo grid" } } },
    { PG_DISPLAY, "More", { { "Overlay", 0 }, { "Display", 0 } } },

    { PG_SETUP, "Files and lens", {
        { "Prefs", "Config options" }, { "Prefs", "Card settings" }, { "Shoot", "Image file naming" }, { "Debug", "File Manager" },
        { "Prefs", "Lens Info Prefs" }, { "Prefs", "Customize Menus" } } },
    { PG_SETUP, "Computer", {
        { "MCP", "MCP USB writes" }, { "MCP", "MCP confirm next" }, { "MCP", "MCP confirm each" },
        { "Prefs", "USB mode" }, { "Prefs", "Ask USB mode" }, { "Prefs", "USB card writes" } } },
    { PG_SETUP, "My Menu", { { MY_MENU_NAME, 0 }, { "Recent", 0 } } },
    { PG_SETUP, "Changed", { { MOD_MENU_NAME, 0 } } },
    { PG_SETUP, "Help", { { "Help", 0 } } },
    { PG_SETUP, "More", { { "Prefs", 0 }, { "MCP", 0 } } },

    { PG_MODULES, "Modules", { { "Modules", 0 } } },
    { PG_MODULES, "Scripts", { { "Scripts", 0 } } },
    { PG_MODULES, "Games", { { "Games", 0 } } },
    { PG_MODULES, "Other", { { "*", 0 } } },

    { PG_DEBUG, "Status", {
        { "Debug", "Shutter Count" }, { "Debug", "Lens info" }, { "Debug", "Free Memory" }, { "Debug", "Image buffers" },
        { "Debug", "Memory patches" }, { "Debug", "Show tasks" }, { "Debug", "Show GUI events" } } },
    { PG_DEBUG, "Capture", {
        { "Debug", "Screenshot - 10s" }, { "Debug", "Show console" }, { "Debug", "Dump ROM and RAM" }, { "Debug", "Dump image buffers" },
        { "Debug", "Save RAW video status" }, { "Debug", "Save RAW USB snapshot" }, { "Debug", "Modules debug" } } },
    { PG_DEBUG, "Tests", {
        { "Debug", "Self tests" }, { "Debug", "Menu edit tests" }, { "Debug", "Fault emulation" }, { "Debug", "Benchmarks" },
        { "Debug", "RAW benchmarks" }, { "RAW video", "Test capture RAM" }, { "RAW video", "Test LJ92 RAM" }, { "RAW video", "Verify RAW copy" } } },
    { PG_DEBUG, "RAW and USB", {
        { "Debug", "Test RAW buffer rotation" }, { "Debug", "Test RAW DMA frame size" }, { "Debug", "Test RAW DMA scratch copy" },
        { "Debug", "Trace USB Live View exit" }, { "Debug", "EDMAC channel" },
        { "RAW video", "Show graph" }, { "RAW video", "Show EDMAC" } } },
    { PG_DEBUG, "More", { { "Debug", 0 } } },
};

#include "menu_text_5d4.h"

struct pg_row  { struct menu * menu; struct menu_entry * entry; };
struct pg_page {
    int slot;           /* which definition, and which of its pages: stays the same when others come and go */ const char * title; uint8_t group; uint8_t number; uint8_t count; int16_t first; };

/* all protected by menu_sem */
static struct pg_row  pg_rows[PG_MAX_ROWS];
static struct pg_page pg_pages[PG_MAX_PAGES];
static int pg_num_rows;
static int pg_num_pages;
static uint8_t pg_last_row[COUNT(pg_defs) * 4];     /* by slot */

static int pg_active()
{
    return !junkie_mode && !menu_lv_transparent_mode;
}

static int pg_is_placed(struct menu_entry * entry)
{
    for (int i = 0; i < pg_num_rows; i++)
        if (pg_rows[i].entry == entry)
            return 1;
    return 0;
}

/* entries named somewhere in the table must not be taken by a catch-all first */
static int pg_is_named(struct menu * menu, struct menu_entry * entry)
{
    for (int d = 0; d < COUNT(pg_defs); d++)
        for (const struct pg_item * it = pg_defs[d].items; it < pg_defs[d].items + PG_ITEMS && it->menu; it++)
            if (it->entry && streq(it->entry, entry->name) && streq(it->menu, menu->name))
                return 1;
    return 0;
}

static void pg_add_row(const struct pg_def * def, struct menu * menu, struct menu_entry * entry, int * page_open)
{
    if (pg_num_rows >= PG_MAX_ROWS)
        return;

    struct pg_page * page = *page_open ? &pg_pages[pg_num_pages - 1] : 0;
    if (!page || page->count >= (streq(def->title, QUALITY_TITLE) ? QUALITY_ROWS : PG_ROWS))
    {
        if (pg_num_pages >= PG_MAX_PAGES)
            return;
        int number = 1;
        if (pg_num_pages && pg_pages[pg_num_pages - 1].group == def->group)
            number = pg_pages[pg_num_pages - 1].number + 1;
        page = &pg_pages[pg_num_pages++];
        page->title = def->title;
        page->slot = (def - pg_defs) * 4;
        if (*page_open)
            page->slot = page[-1].slot + ((page[-1].slot & 3) < 3);
        page->group = def->group;
        page->number = number;
        page->count = 0;
        page->first = pg_num_rows;
        *page_open = 1;
    }
    pg_rows[pg_num_rows].menu = menu;
    pg_rows[pg_num_rows].entry = entry;
    pg_num_rows++;
    page->count++;
}

/* Rebuild the page list from the menus as they are now (modules can add and
 * remove entries, and entries can be hidden). Call with menu_sem taken. */
/* pages that may share one when they have little on them, and what that is called then */
static const char * pg_family(const struct pg_def * def)
{
    static const char * const photo[] = { "HDR and ND", "Photo tools", "Timelapse" };
    if (def->group == PG_FOCUS)
        return "Focus";
    for (int i = 0; def->group == PG_SHOOT && i < COUNT(photo); i++)
        if (streq(def->title, photo[i]))
            return "Photo tools";
    return 0;
}

/* a small page goes on the one before it, if both belong together and there is room */
static void pg_join(const struct pg_def * def, int pages_before)
{
    int more = streq(def->title, "More");
    if (pg_num_pages != pages_before + 1 || !pages_before || (!def->items[0].entry && !more))
        return;
    struct pg_page * page = &pg_pages[pages_before];
    if (page[-1].group != page->group || page[-1].count + page->count > PG_ROWS)
        return;
    if (!more)
    {
        const char * mine = pg_family(def), * before = pg_family(&pg_defs[page[-1].slot / 4]);
        if (!mine || !before || !streq(mine, before))
            return;
        page[-1].title = mine;
    }
    page[-1].count += page->count;      /* the rows follow each other already */
    pg_num_pages--;
}

static void pg_build()
{
    pg_num_rows = pg_num_pages = 0;

    for (int g = 0; g < PG_GROUPS; g++)
    {
        for (int d = 0; d < COUNT(pg_defs); d++)
        {
            const struct pg_def * def = &pg_defs[d];
            if (def->group != g)
                continue;

            int page_open = 0, pages_before = pg_num_pages;
            for (const struct pg_item * it = def->items; it < def->items + PG_ITEMS && it->menu; it++)
            {
                int any_menu = streq(it->menu, "*");
                if (it->entry && streq(it->entry, QUALITY_LIST))
                {
                    struct menu * raw = menu_find_by_name_internal(it->menu, 0);
                    for (int r = 0; raw && is_movie_mode() && r < QUALITY_ROWS; r++)
                        pg_add_row(def, raw, &pg_quality[r], &page_open);
                    continue;
                }
                if (it->entry && streq(it->entry, CANON_FORMAT))
                {
                    struct menu * raw = menu_find_by_name_internal(it->menu, 0);
                    if (raw && is_movie_mode())
                        pg_add_row(def, raw, &pg_canon_format, &page_open);
                    continue;
                }
                for (struct menu * menu = menus; menu; menu = menu->next)
                {
                    if (any_menu)
                    {
                        if (IS_SUBMENU(menu))
                            continue;
                        /* only menus that no other page takes as a whole */
                        int taken = 0;
                        for (int k = 0; k < COUNT(pg_defs) && !taken; k++)
                            for (const struct pg_item * o = pg_defs[k].items; o < pg_defs[k].items + PG_ITEMS && o->menu; o++)
                                if (!o->entry && streq(o->menu, menu->name))
                                    taken = 1;
                        if (taken)
                            continue;
                    }
                    else if (!streq(menu->name, it->menu))
                    {
                        continue;
                    }

                    for (struct menu_entry * entry = menu->children; entry; entry = entry->next)
                    {
                        if (!entry->name || !is_visible(entry) || pg_is_hidden(menu, entry))
                            continue;
                        if (entry->select == menu_advanced_toggle)
                            continue;   /* only means something inside its submenu */
                        if (it->entry ? !streq(entry->name, it->entry) : pg_is_named(menu, entry))
                            continue;
                        if (pg_is_placed(entry))
                            continue;
                        pg_add_row(def, menu, entry, &page_open);
                        if (it->entry)
                            break;
                    }
                }
            }
            pg_join(def, pages_before);
        }
    }
}

/* The selection lives in the menus' own flags. Returns 0 if it is on no page. */
static int pg_find_selection(int * page, int * row)
{
    for (int p = 0; p < pg_num_pages; p++)
        for (int r = 0; r < pg_pages[p].count; r++)
        {
            struct pg_row * it = &pg_rows[pg_pages[p].first + r];
            if (it->menu->selected && it->entry->selected)
            {
                *page = p;
                *row = r;
                return 1;
            }
        }
    *page = *row = 0;
    return 0;
}

static void pg_select(int page, int row)
{
    if (page < 0 || page >= pg_num_pages)
        return;
    row = COERCE(row, 0, pg_pages[page].count - 1);
    pg_last_row[pg_pages[page].slot] = row;
    struct pg_row * it = &pg_rows[pg_pages[page].first + row];

    /* The RAW group shows the rows of a submenu directly. While one of them is
     * selected, that submenu takes the place of the selected top-level menu. */
    for (struct menu * menu = menus; menu; menu = menu->next)
        menu->selected = (menu == it->menu);
    for (struct menu_entry * entry = it->menu->children; entry; entry = entry->next)
        entry->selected = (entry == it->entry);

    struct menu * top = IS_SUBMENU(it->menu) && it->menu->parent_menu ? it->menu->parent_menu : it->menu;
    menu_first_by_icon = top->icon;
    caret_position = it->entry->unit == UNIT_TIME ? 1 : 0;
}
