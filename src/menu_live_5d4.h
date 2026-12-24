/* One menu for Canon and ML settings on the 5D4 (firmware 1.3.3).
 *
 * Canon's menu tables are in ROM, but the open menu is a set of dialogs in RAM.
 * When Canon opens its menu, we add the ML groups to its tab strip and put our
 * handlers in front of Canon's. An ML page is a page of that same menu: Canon's
 * code draws the rows, the choice lists, the icons and the page numbers.
 *
 * Pages that belong to one of Canon's groups follow its pages there, with the next numbers.
 * Canon's own pages are not touched, and Canon's handler never gets a selection
 * made on an ML page: it would look the row up in its own table. While an ML page
 * is showing, Canon has HOST_TAB open. Nothing here outlives the open menu.
 *
 * Runs in the GUI task. All addresses: 5D4 1.3.3. */

typedef int (*canon_fn)();
#define FN(a) ((canon_fn) ((a) | 1))

#define canon_ctrlsrv_timer(ms, f, late, arg) FN(0xFE2E9DD0)(ms, f, late, arg)
#define canon_visible(d, w, on)         FN(0xFE4C35BA)(d, w, on)
#define canon_get_item(d, w)            FN(0xFE4C4EAE)(d, w)
#define canon_set_prop(d, w, p, v, n)   FN(0xFE4C4F50)(d, p, v, n, w)
#define canon_get_prop(d, w, p, pv, pn) FN(0xFE4C4FA6)(d, p, pv, pn, w)
#define canon_set_focus(d, w)           FN(0xFE4C5288)(d, w)
#define canon_clear_focus(d)            FN(0xFE4C535E)(d)
#define canon_get_focus(d, pw)          FN(0xFE4C53B0)(d, pw)
#define canon_update(d)                 FN(0xFE4C387A)(d)
#define canon_set_size(i, cx, cy)       FN(0xFE48D3B0)(i, cx, cy)
#define canon_set_pos(i, x, y)          FN(0xFE48D372)(i, x, y)
#define canon_get_pos(i, px, py)        FN(0xFE48D3FA)(i, px, py)
#define canon_get_size(i, pcx, pcy)     FN(0xFE48D4C0)(i, pcx, pcy)
#define canon_delete_item(i)            FN(0xFE48D162)(i)
#define canon_create_item(d, kind, x, y, cx, cy, w) FN(0xFE48D0BE)(d, kind, x, y, cx, cy, w)
#define canon_switch_tab(s, from, to)   FN(0xFE5A0844)(s, from, to)
#define canon_type_to_tab(type)         FN(0xFE5A09BA)(type)
#define canon_strip_theme(n)            FN(0xFE5A1742)(n)
#define canon_mode_mask()               FN(0xFE5A01E4)()
#define canon_next_tab(event, tab)      FN(0xFE5A0E36)(event, tab)

/* windows are still painted while the screen is held, but only shown on release */
#define canon_hold_screen()             FN(0xFE4C021C)()
#define canon_drop_hold()               FN(0xFE4C0224)()
#define canon_show_screen()             FN(0xFE4C022E)()        /* everything at once, ends the hold */
#define CANON_SCREEN_HELD       (*(volatile uint32_t *) (0xFE64 + 0x20))
#define CANON_SCREEN_LOCKED     (*(volatile uint32_t *) (0xFE64 + 0x24))

#define CANON_MAIN      (*(uint32_t * volatile *) 0x17A7C)  /* page area */
#define CANON_STRIP     (*(uint32_t * volatile *) 0x124A4)  /* group icons */
#define CANON_NUMBERS   ((uint32_t *) FN(0xFE5B3B18)())     /* page numbers and title */
#define CANON_HANDLER(d) ((d)[25])

#define PROP_ICON       0x80C06400      /* u32 */
#define PROP_STYLE      0xD0C03300      /* u16 */
#define PROP_TITLE      0x10C00900      /* string */
#define PROP_LABEL      0x0000000B      /* string */
#define PROP_OPTION     0x11C08D00      /* + n: string */
#define PROP_OPTIONS    0x01E01F00      /* u32 */
#define PROP_LINES      0x01D02F00      /* u32 */
#define POPUP_CURRENT   (0x1D0 / 4)     /* word in the popup row object */

/* Canon only looks for a touch on items that have both of these */
#define PROP_TOUCH_ON   5               /* u32 */
#define PROP_TOUCH_KIND 6               /* u32 from Canon's table */
#define TOUCH_KINDS     ((const uint32_t *) 0x16AC0)
#define TOUCH_ROW       6
#define TOUCH_TAB       13
#define TOUCH_DOWN      1               /* what a handler gets with the touched item */
#define TOUCH_UP        2
#define TOUCH_CANCEL    0x20
#define canon_touch_enabled()           FN(0xFE4BADAC)()
#define canon_touch_colors(d, w, theme) FN(0xFE4B9CAC)(d, w, theme)

#define KIND_POPUP      0x0B
#define KIND_TOUCH      0x1B
#define KIND_ICON       0x1C

#define ROW_WIDGET      0x10            /* 0x10..0x16 */
#define ROW_BLOCK       0x09            /* 0x09..0x0F, shown for rows of another kind */
#define ROW_FUNC        0x13            /* a plain popup item in Canon's catalog */
#define TITLE_WIDGET    0x42
#define NUM_WIDGET      0x22            /* same as the tab id; touch area is 0x20 less */
#define NUM_COUNT       32
#define NUM_SHOWN       12
#define NUM_ROOM        480             /* the page numbers share this width, the title follows */
#define NUM_STEP        56              /* at most */
#define ML_NUM          0x60            /* our page numbers and their touch areas */
#define ML_NUM_TOUCH    0x50
#define CANON_GROUPS    6               /* icons 9..0xE, touch areas 3..8 */
#define QUALITY_TAB     0x27            /* SHOOT4:Movie, and its row Movie rec quality */
#define QUALITY_ROW     0x13
#define HOST_TAB        0x31            /* playback 3: in every mode, and has all 7 rows */

#define ML_ICON         0x20            /* our widgets in the strip */
#define ML_TOUCH        0x30
#define ML_ICON_ID      0x40000700
#define ML_ICONS        (PG_GROUPS + COUNT(live_numbers))
#define ICON_W          72              /* 10 groups in 720 */
#define ICON_H          49

#define CANON_ICON_TABLE (*(canon_fn volatile *) 0x587C)    /* returns the icon table */
#define CANON_NUM_ICONS ((const uint32_t *) 0xFEE22494)

#define CANON_MENU_MODE     2           /* CURRENT_GUI_MODE; consts.h differs */
#define CANON_TAB_CURRENT   (*(volatile uint32_t *) 0x468B4)    /* type of the open tab */
#define CANON_EV_NEXT       0x807
#define CANON_EV_PREV       0x809

struct canon_tab { uint16_t icon, id, number, touch; uint32_t modes, theme, group, type, x18, x1c, page, x24, x28; canon_fn dialog; uint32_t x30, x34; };
_Static_assert(sizeof(struct canon_tab) == 56, "Canon tab record");
#define CANON_TABS      ((const struct canon_tab *) 0xFEE21D94)
#define CANON_TAB_COUNT 32

#define LIVE_LEVELS     4
#define LIVE_TEXT       96

static int live_shown;                  /* an ML page is showing */
static int live_page;                   /* index in pg_pages */
static int live_want;                   /* show an ML page as soon as Canon's menu is up */
static int live_resume;                 /* Canon's menu was closed on an ML page */
static int live_help;                   /* the help text is showing */
static int live_from = HOST_TAB;        /* Canon tab to go back to */
static int live_quality;                /* opened from Canon's Movie rec quality row */

static int live_level;                  /* submenu depth */
static struct { struct pg_row row; int page; int focus; } live_stack[LIVE_LEVELS];
static int live_sub_page, live_sub_pages;

static struct pg_row live_rows[PG_ROWS];
static int live_count;
static char live_label[PG_ROWS][LIVE_TEXT];
static char live_value[PG_ROWS][LIVE_TEXT];

/* alignment and colours of an icon or a page number */
static const uint8_t look_props[] = { 0x07, 0x09, 0x0F, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x31 };
struct look { uint32_t value[COUNT(look_props)]; uint8_t len[COUNT(look_props)]; };
static struct look live_number_look[6]; /* per colour set */
static uint32_t live_num_cy, live_num_touch_cy;
static struct { uint32_t x, y, cx, cy; } live_title_place;

static canon_fn canon_main_handler, canon_strip_handler, canon_numbers_handler;

static int live_main_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f);
static int live_quality_page();

/* Canon's dialogs belong to its CtrlSrv task, which frees and draws items while other tasks run.
 * Touching them from anywhere else crashes sooner or later (DlgItm.c asserts). So whatever
 * changes or reads a dialog is a ui_... function, and live_ui() has CtrlSrv run it. The menu
 * entries' own actions stay in GuiMainTask, some of them wait for CtrlSrv. */
enum { UI_FOCUS, UI_DRAW, UI_REFRESH, UI_HELP, UI_SHOW, UI_LEAVE, UI_LIST, UI_TAB, UI_NUMBERS, UI_CANON_ROW, UI_AFTER_EVENT };
static int live_ui(int what, int a, int b);

#define live_focus()        live_ui(UI_FOCUS, 0, 0)
#define live_draw(row)      live_ui(UI_DRAW, row, 0)
#define live_refresh()      live_ui(UI_REFRESH, 0, 0)
#define live_show_help(row) live_ui(UI_HELP, row, 0)
#define live_show(page, row) live_ui(UI_SHOW, page, row)
#define live_leave(tab)     live_ui(UI_LEAVE, tab, 0)
#define live_leave_to(tab, row) live_ui(UI_LEAVE, tab, row)

static int canon_tabs_known()
{
    static int known = -1;
    if (known < 0)
    {
        const uint16_t * code = (const uint16_t *) 0xFE5A0E36;
        known = CANON_TABS[0].id == 0x22 && CANON_TABS[31].id == 0x41 && code[0] == 0xE92D && code[1] == 0x4FF0;
    }
    return known;
}

static void live_touchable(void * d, int w, int kind)
{
    uint32_t on = canon_touch_enabled() != 0, value = TOUCH_KINDS[2 * kind + 1];
    if (on)
        canon_set_prop(d, w, PROP_TOUCH_KIND, &value, 4);
    canon_set_prop(d, w, PROP_TOUCH_ON, &on, 4);
}

/* ---- icons ---- */

/* Canon's page numbers end at 8 */
#define CANON_NUMBER_ICONS 8
static const uint32_t * const live_numbers[] = { menu_icon_number_9, menu_icon_number_10, menu_icon_number_11, menu_icon_number_12 };

static uint32_t live_number_icon(int i)
{
    i %= CANON_NUMBER_ICONS + COUNT(live_numbers);
    return i < CANON_NUMBER_ICONS ? CANON_NUM_ICONS[i] : (uint32_t) (ML_ICON_ID + PG_GROUPS + i - CANON_NUMBER_ICONS);
}

static uint32_t * live_icon_table;
static int live_get_icon_table() { return (int) live_icon_table; }

/* Canon finds icons in a table of (id, offset), and gets that table through a
 * function pointer in RAM. Give it a copy with our icons at the end. */
static int live_add_icons()
{
    if (!live_icon_table)
    {
        const uint32_t * rom = (const uint32_t *) CANON_ICON_TABLE();
        int n = rom[0];
        if (n < 1 || n > 4096 || rom[1] != 0x40000001)
            return 0;
        uint32_t * table = malloc((1 + 2 * (n + ML_ICONS)) * 4);
        if (!table)
            return 0;
        table[0] = n + ML_ICONS;
        for (int i = 0; i < n; i++)
        {
            table[1 + 2 * i] = rom[1 + 2 * i];
            table[2 + 2 * i] = rom[2 + 2 * i] + ((uint32_t) rom - (uint32_t) table);
        }
        for (int i = 0; i < ML_ICONS; i++)
        {
            const uint32_t * icon = i >= PG_GROUPS ? live_numbers[i - PG_GROUPS] : pg_groups[i].icon ? pg_groups[i].icon : menu_icon_cpu;
            table[1 + 2 * (n + i)] = ML_ICON_ID + i;
            table[2 + 2 * (n + i)] = (uint32_t) icon - (uint32_t) table;
        }
        live_icon_table = table;
        sync_caches();          /* the icons are drawn by the graphics core */
    }
    CANON_ICON_TABLE = live_get_icon_table;
    return 1;
}

/* ---- text ---- */

/* Canon's font has no ML symbols */
static void live_copy(char * out, const char * in)
{
    int n = 0;
    for (; *in && n < LIVE_TEXT - 4; in++)
    {
        const char * s = 0;
        switch (*in)
        {
            case '\x7F': s = "..";  break;
            case '\x80': s = "ISO"; break;
            case '\x81': s = "f/";  break;
            case '\x82': s = "1/";  break;
            case '\x83': s = " deg"; break;
            case '\x84': s = "u";   break;
            case '\x85': s = "+/-"; break;
            case '\x86': s = "LV";  break;
            case '\x87': s = "-";   break;
            case '\x88': s = "x";   break;
            case '\x89': s = "c";   break;
            case '\x8A': s = "m";   break;
            case '\x8B': s = "inf"; break;
        }
        if (s)
            while (*s && n < LIVE_TEXT - 1) out[n++] = *s++;
        else if (*in >= 32 && *in < 127)
            out[n++] = *in;
    }
    while (n && out[n - 1] == ' ')
        n--;
    out[n] = 0;
}

static struct menu_display_info * live_info(struct menu_entry * entry, int selected)
{
    static struct menu_display_info info;
    int was_selected = entry->selected;
    entry->selected = selected;
    entry_default_display_info(entry, &info);
    info.x = info.x_val = info.y = 0;
    info.can_custom_draw = 0;
    char typed[MENU_MAX_VALUE_LEN];
    int typing = selected && edit_mode && uses_caret_editing(entry);
    if (typing)
        snprintf(typed, sizeof(typed), "%s", info.value);
    if (entry->update)
        entry->update(entry, &info);
    if (typing)
        snprintf(info.value, MENU_MAX_VALUE_LEN, "%s", typed);
    entry->selected = was_selected;
    return &info;
}

static int live_has_submenu(struct menu_entry * entry)
{
    return entry->children && !MENU_IS_EOL(entry->children);
}

/* rows where SET opens Canon's list of choices */
static int live_has_list(struct menu_entry * entry)
{
    return !customize_mode && entry->select != customize_toggle && !live_help && !IS_ACTION(entry) && CAN_HAVE_PICKBOX(entry) && NUM_CHOICES(entry) <= 40;
}

static int live_is_drawn(struct menu_entry * entry);

static void live_row_text(int r, int focus)
{
    struct menu_entry * entry = live_rows[r].entry;
    struct menu_display_info * info = live_info(entry, r == focus);
    char value[LIVE_TEXT];
    live_copy(live_label[r], info->name);
    live_copy(value, info->value);

    if (entry == &pg_canon_format)
        snprintf(value, sizeof(value), ">");
    else if (customize_mode)
        snprintf(value, sizeof(value), "%s", entry->select == customize_toggle ? "ON" : entry->hidden ? "Hidden" : entry->starred ? "In My Menu" : "Shown");
    else if (edit_mode && r == focus)
    {
        /* mark what the dial changes: one digit, or the whole value */
        char v[LIVE_TEXT];
        snprintf(v, sizeof(v), "%s", value);
        int at = (int) strlen(v) - 1 - caret_position;
        if (uses_caret_editing(entry) && at >= 0)
        {
            char digit = v[at];
            v[at] = 0;
            snprintf(value, sizeof(value), "%s[%c]%s", v, digit, v + at + 1);
        }
        else
            snprintf(value, sizeof(value), "< %s >", v);
    }
    else if (live_has_submenu(entry) || live_is_drawn(entry))
    {
        int n = strlen(value);
        snprintf(value + n, sizeof(value) - n, n ? "  >" : ">");
    }
    snprintf(live_value[r], LIVE_TEXT, "%s", value);
}

/* ---- what is on the page ---- */

/* call with menu_sem taken */
/* pages can come and go ("Changed" does); stay on the same one */
static void live_build()
{
    int slot = live_page < pg_num_pages ? pg_pages[live_page].slot : -1;
    pg_build();
    for (int p = 0; p < pg_num_pages; p++)
        if (pg_pages[p].slot == slot)
        {
            live_page = p;
            break;
        }
}

static void live_collect()
{
    live_count = 0;
    live_build();
    if (live_level)
    {
        struct menu * menu = menu_find_by_name_internal(live_stack[live_level - 1].row.entry->name, 0);
        int n = 0;
        if (menu)
        {
            advanced_mode = menu->advanced;
            for (struct menu_entry * e = menu->children; e; e = e->next)
                if (e->name && is_visible(e))
                    n++;
            live_sub_pages = MAX((n + PG_ROWS - 1) / PG_ROWS, 1);
            live_sub_page = COERCE(live_sub_page, 0, live_sub_pages - 1);
            int i = 0;
            for (struct menu_entry * e = menu->children; e; e = e->next)
            {
                if (!e->name || !is_visible(e))
                    continue;
                if (i / PG_ROWS == live_sub_page && live_count < PG_ROWS)
                    live_rows[live_count++] = (struct pg_row) { menu, e };
                i++;
            }
        }
        advanced_mode = 1;
        return;
    }
    if (!pg_num_pages)
        return;
    live_page = COERCE(live_page, 0, pg_num_pages - 1);
    live_count = pg_pages[live_page].count;
    for (int i = 0; i < live_count; i++)
        live_rows[i] = pg_rows[pg_pages[live_page].first + i];
}

/* keep the menus' own selection flags in step, ML code looks at them */
static void live_select(int r)
{
    if (r < 0 || r >= live_count)
        return;
    if (!live_level)
    {
        pg_select(live_page, r);
        return;
    }
    for (struct menu_entry * e = live_rows[r].menu->children; e; e = e->next)
        e->selected = e == live_rows[r].entry;
}

static int ui_focus()
{
    uint32_t w = 0;
    canon_get_focus(CANON_MAIN, &w);
    return COERCE((int) (w & 0xFFFF) - ROW_WIDGET, 0, MAX(live_count - 1, 0));
}

/* ---- drawing with Canon's code ---- */

static void look_get(uint32_t * d, int w, struct look * look)
{
    for (int i = 0; i < COUNT(look_props); i++)
    {
        uint32_t len = 0;
        void * from = 0;
        look->len[i] = 0;
        look->value[i] = 0;
        if (canon_get_prop(d, w, 0x80C00000 | look_props[i] << 8, &from, &len) || !from || len > 4)
            continue;
        memcpy(&look->value[i], from, len);
        look->len[i] = len;
    }
}

static void look_set(uint32_t * d, int w, struct look * look)
{
    for (int i = 0; i < COUNT(look_props); i++)
        if (look->len[i])
            canon_set_prop(d, w, 0x80C00000 | look_props[i] << 8, &look->value[i], look->len[i]);
}

/* Canon's pages of one of its groups that exist in this shooting mode */
static int live_canon_pages(int icon, uint8_t * tabs)
{
    int n = 0, mask = canon_mode_mask();
    for (int i = 0; i < CANON_TAB_COUNT; i++)
        if (CANON_TABS[i].icon == icon && (CANON_TABS[i].modes & mask) && canon_next_tab(CANON_EV_PREV, canon_next_tab(CANON_EV_NEXT, CANON_TABS[i].id)) == CANON_TABS[i].id)
            tabs[n++] = CANON_TABS[i].id;
    return n;
}

static int live_num_step(int total)
{
    return MIN(NUM_STEP, NUM_ROOM / MAX(MIN(total, NUM_SHOWN), 1));
}

/* our own number widgets [from, to): place i shows number first + i + 1 */
static void live_put_numbers(uint32_t * nums, int from, int to, int first, int step, int theme, int open)
{
    static const uint16_t num_normal = 30, num_open = 32;
    for (int i = 0; i < NUM_SHOWN; i++)
    {
        int on = i >= from && i < to;
        if (on)
        {
            int item = canon_get_item(nums, ML_NUM + i), touch = canon_get_item(nums, ML_NUM_TOUCH + i);
            canon_set_size(item, step, live_num_cy);
            canon_set_pos(item, i * step, 52);
            canon_set_size(touch, step, live_num_touch_cy);
            canon_set_pos(touch, i * step, 52);
            look_set(nums, ML_NUM + i, &live_number_look[theme - 1]);
            uint32_t icon = live_number_icon(first + i);
            canon_set_prop(nums, ML_NUM + i, PROP_ICON, &icon, 4);
            canon_set_prop(nums, ML_NUM + i, PROP_STYLE, first + i == open ? &num_open : &num_normal, 2);
        }
        canon_visible(nums, ML_NUM + i, on);
        canon_visible(nums, ML_NUM_TOUCH + i, on);
    }
}

static int live_group_pages(int group)
{
    int n = 0;
    for (int p = 0; p < pg_num_pages; p++)
        n += pg_pages[p].group == group;
    return n;
}

static int live_group_of_icon(int icon)
{
    for (int g = 0; g < PG_GROUPS; g++)
        if (pg_groups[g].canon == icon)
            return g;
    return -1;
}

static void live_place_title(int x)
{
    int item = canon_get_item(CANON_NUMBERS, TITLE_WIDGET);
    canon_set_pos(item, x, live_title_place.y);
    canon_set_size(item, live_title_place.x + live_title_place.cx - x, live_title_place.cy);
}

static void live_set_row_text(uint32_t * d, int r)
{
    int w = ROW_WIDGET + r;
    struct menu_entry * entry = live_help ? 0 : live_rows[r].entry;
    int list = entry && live_has_list(entry);
    uint32_t n = list ? NUM_CHOICES(entry) : 1;
    int current = list ? COERCE(SELECTED_INDEX(entry), 0, (int) n - 1) : 0;

    canon_set_prop(d, w, PROP_LABEL, live_label[r], strlen(live_label[r]) + 1);
    canon_set_prop(d, w, PROP_OPTIONS, &n, 4);
    uint32_t lines = MIN(n, 7);
    canon_set_prop(d, w, PROP_LINES, &lines, 4);
    for (int i = 0; i < (int) n; i++)
    {
        char text[LIVE_TEXT];
        if (i == current)
            snprintf(text, sizeof(text), "%s", live_value[r]);
        else
            live_copy(text, pickbox_string(entry, entry->min + i));
        canon_set_prop(d, w, PROP_OPTION + i, text, strlen(text) + 1);
    }
    uint32_t * obj = ((uint32_t **) canon_get_item(d, w))[1];
    obj[POPUP_CURRENT] = current;
}

/* offset: how many of Canon's pages come before ours in this group */
static void live_draw_strip(int group, int number, int pages, const char * title)
{
    uint32_t * strip = CANON_STRIP;
    uint32_t * nums = CANON_NUMBERS;
    static const uint16_t icon_normal = 36, icon_open = 39;
    const struct pg_group * g = &pg_groups[group];

    for (int i = 0; i < CANON_GROUPS; i++)
        canon_set_prop(strip, 9 + i, PROP_STYLE, 9 + i == g->canon ? &icon_open : &icon_normal, 2);
    for (int i = 0; i < PG_GROUPS; i++)
        if (!pg_groups[i].canon)
            canon_set_prop(strip, ML_ICON + i, PROP_STYLE, i == group ? &icon_open : &icon_normal, 2);
    canon_strip_theme(g->theme);
    canon_set_focus(strip, g->canon ? g->canon : ML_ICON + group);

    int first = number / NUM_SHOWN * NUM_SHOWN;
    int shown = MIN(pages - first, NUM_SHOWN);
    int step = live_num_step(pages);
    int wide = (int) strlen(title) - 13;            /* long titles start further left */
    live_place_title(MAX(shown * step + 10, (int) live_title_place.x - MAX(wide, 0) * 18));
    canon_clear_focus(nums);        /* the focused one has colours of its own, and does not hide */
    for (int i = 0; i < NUM_COUNT; i++)
    {
        canon_visible(nums, NUM_WIDGET + i, 0);
        canon_visible(nums, NUM_WIDGET - 0x20 + i, 0);
    }
    live_put_numbers(nums, 0, shown, first, step, g->theme, number);
    canon_set_focus(nums, ML_NUM + number - first);
    canon_set_prop(nums, TITLE_WIDGET, PROP_TITLE, title, strlen(title) + 1);
    dialog_redraw((void *) strip);
    dialog_redraw((void *) nums);
}

static int live_numbers_tries;
static int live_numbers_tab;            /* the Canon page they were drawn for */
static void ui_numbers();
static int live_strip_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f);

static void ui_numbers_again()
{
    if (CANON_STRIP && CANON_HANDLER(CANON_STRIP) == (uint32_t) live_strip_handler && CANON_NUMBERS && CANON_MAIN)
    {
        live_numbers_tab = 0;
        ui_numbers();
    }
}

/* put our handler in front of the one of the open page */
static void ui_hook_main()
{
    uint32_t * d = CANON_MAIN;
    if (CANON_HANDLER(d) != (uint32_t) live_main_handler)
    {
        canon_main_handler = (canon_fn) CANON_HANDLER(d);
        CANON_HANDLER(d) = (uint32_t) live_main_handler;
    }
}

/* one of Canon's pages is open: our pages of that group get the numbers after Canon's */
static void ui_numbers()
{
    uint32_t * nums = CANON_NUMBERS;
    static uint32_t * done_nums;
    static int done_total;
    if (live_shown)
    {
        live_numbers_tab = 0;
        return;
    }
    uint32_t w = 0;
    canon_get_focus(nums, &w);
    int tab = w & 0xFFFF;
    if (tab < NUM_WIDGET || tab >= NUM_WIDGET + CANON_TAB_COUNT)
    {
        /* just opened, Canon has not marked the page yet */
        if (live_numbers_tries++ < 20)
            canon_ctrlsrv_timer(50, ui_numbers_again, ui_numbers_again, 0);
        return;
    }
    live_numbers_tries = 0;
    if (tab == QUALITY_TAB && CANON_MAIN)
        ui_hook_main();                 /* for touches on Movie rec quality */
    int icon = CANON_TABS[tab - NUM_WIDGET].icon, group = live_group_of_icon(icon);
    uint8_t tabs[CANON_TAB_COUNT];
    int n = live_canon_pages(icon, tabs);
    int total = n + (group < 0 ? 0 : live_group_pages(group));
    if (nums == done_nums && tab == live_numbers_tab && total == done_total)
        return;
    done_nums = nums;
    live_numbers_tab = tab;
    done_total = total;
    int step = live_num_step(total);
    for (int i = 0; i < n; i++)
    {
        int item = canon_get_item(nums, tabs[i]), touch = canon_get_item(nums, tabs[i] - 0x20);
        canon_set_size(item, step, live_num_cy);
        canon_set_pos(item, i * step, 52);
        canon_set_size(touch, step, live_num_touch_cy);
        canon_set_pos(touch, i * step, 52);
    }
    live_put_numbers(nums, n, MIN(total, NUM_SHOWN), 0, step, icon - 8, -1);
    live_place_title(live_title_place.x);
    dialog_redraw((void *) nums);
}

static void live_draw_rows(int row)
{
    uint32_t * d = CANON_MAIN;
    int colors = pg_groups[pg_pages[live_page].group].rows;
    for (int r = 0; r < PG_ROWS; r++)
    {
        int w = ROW_WIDGET + r;
        canon_visible(d, ROW_BLOCK + r, 0);
        if (r >= live_count)
        {
            canon_visible(d, w, 0);
            continue;
        }
        uint32_t x = 0, y = 0, cx = 0, cy = 0;
        int item = canon_get_item(d, w);
        canon_get_pos(item, &x, &y);
        canon_get_size(item, &cx, &cy);
        canon_delete_item(item);
        canon_create_item(d, KIND_POPUP, x, y, cx, cy, w);
        FN(0xFE42B258)(d, w, KIND_POPUP);           /* Canon's layout, colours and item for a row */
        FN(0xFE42AD04)(d, w, KIND_POPUP, colors);
        FN(0xFE42B3D4)(d, w, ROW_FUNC);
        live_touchable(d, w, TOUCH_ROW);
        canon_touch_colors(d, w, colors);
        live_set_row_text(d, r);
        FN(0xFE42B436)(d, w, r);                    /* where the list opens */
        canon_visible(d, w, 1);
    }
    if (live_count)
        canon_set_focus(d, ROW_WIDGET + COERCE(row, 0, live_count - 1));
    for (int r = live_count; r < PG_ROWS; r++)
        canon_visible(d, ROW_WIDGET + r, 0);        /* the row that had the focus stays otherwise */
    dialog_redraw((void *) d);
}

static void ui_draw(int row)
{
    char title[LIVE_TEXT];
    take_semaphore(menu_sem, 0);
    live_collect();
    if (!pg_num_pages)
    {
        give_semaphore(menu_sem);
        return;
    }
    row = COERCE(row, 0, MAX(live_count - 1, 0));
    live_select(row);
    live_help = 0;
    for (int r = 0; r < live_count; r++)
        live_row_text(r, row);

    struct pg_page * page = &pg_pages[live_page];
    uint8_t tabs[CANON_TAB_COUNT];
    int before = pg_groups[page->group].canon ? live_canon_pages(pg_groups[page->group].canon, tabs) : 0;
    int number = before + page->number - 1, pages = before + live_group_pages(page->group);
    if (live_level)
    {
        number = live_sub_page;
        pages = live_sub_pages;
        live_copy(title, live_stack[live_level - 1].row.entry->name);
    }
    else
        snprintf(title, sizeof(title), "%s", page->title);
    live_draw_strip(page->group, number, pages, title);
    live_draw_rows(row);
    give_semaphore(menu_sem);
}

/* values can change by themselves; repaint only what did */
static void ui_refresh()
{
    static struct pg_row before[PG_ROWS];
    static char label[PG_ROWS][LIVE_TEXT], value[PG_ROWS][LIVE_TEXT];
    if (!live_shown || live_help || !CANON_MAIN || (uint32_t) get_current_dialog_handler() != CANON_HANDLER(CANON_MAIN))
        return;

    int row = live_focus();
    int count = live_count;
    memcpy(before, live_rows, sizeof(before));
    memcpy(label, live_label, sizeof(label));
    memcpy(value, live_value, sizeof(value));

    take_semaphore(menu_sem, 0);
    live_collect();
    int same = count == live_count && !memcmp(before, live_rows, count * sizeof(before[0]));
    int changed = 0;
    for (int r = 0; same && r < live_count; r++)
    {
        live_row_text(r, row);
        if (streq(label[r], live_label[r]) && streq(value[r], live_value[r]))
            continue;
        live_set_row_text(CANON_MAIN, r);
        changed = 1;
    }
    give_semaphore(menu_sem);
    if (!same)
        live_draw(row);
    else if (changed)
        canon_update(CANON_MAIN);
}

/* INFO: the help of a setting, as a page of text */
static void ui_show_help(int row)
{
    char text[3 * MENU_MAX_HELP_LEN];
    if (row >= live_count)
        return;
    take_semaphore(menu_sem, 0);
    struct menu_entry * entry = live_rows[row].entry;
    live_select(row);
    struct menu_display_info * info = live_info(entry, 1);
    char line1[MENU_MAX_HELP_LEN], line2[MENU_MAX_HELP_LEN];
    int choice = IS_ML_PTR(entry->priv) ? SELECTED_INDEX(entry) : 0;
    snprintf(line1, sizeof(line1), "%s", info->help[0] ? info->help : entry->help ? menu_help_get_line(entry->help, choice, text) : "");
    snprintf(line2, sizeof(line2), "%s", entry->help2 ? menu_help_get_line(entry->help2, choice, text) : "");
    snprintf(text, sizeof(text), "%s\n%s\n%s", line1, line2, info->warning);
    char name[LIVE_TEXT];
    live_copy(name, info->name);
    give_semaphore(menu_sem);

    live_count = 0;
    char * p = text;
    while (*p && live_count < PG_ROWS)
    {
        while (*p == ' ' || *p == '\n') p++;
        int n = 0, cut = 0;
        while (p[n] && p[n] != '\n' && n < 44)
        {
            if (p[n] == ' ') cut = n;
            n++;
        }
        if (n == 44 && cut)
            n = cut;
        if (!n)
            break;
        char part[48];
        memcpy(part, p, n);
        part[n] = 0;
        live_copy(live_label[live_count], part);
        live_value[live_count][0] = 0;
        live_count++;
        p += n;
    }
    if (!live_count)
    {
        snprintf(live_label[0], LIVE_TEXT, "No help for this setting");
        live_value[0][0] = 0;
        live_count = 1;
    }
    live_help = row + 1;
    canon_set_prop(CANON_NUMBERS, TITLE_WIDGET, PROP_TITLE, name, strlen(name) + 1);
    dialog_redraw((void *) CANON_NUMBERS);
    live_draw_rows(0);
}

/* ---- actions ---- */

/* A few items draw their own full screen (files, module info, task list). Canon's menu can not
 * hold those: they open in ML's own view, and leaving the item comes back to the page. */
static enum { DRAWN_NONE, DRAWN_CLOSING, DRAWN_OPENING, DRAWN_OPEN, DRAWN_BACK } live_drawn;
static struct pg_row live_drawn_row;
static int live_drawn_since;

static int live_is_drawn(struct menu_entry * entry)
{
    if (!live_has_submenu(entry))
        return entry->select == menu_open_submenu;
    const char * first = entry->children->name;
    return first && (streq(first, "Module info") || streq(first, "Task list"));
}

static void live_drawn_step(int next)
{
    live_drawn = next;
    live_drawn_since = get_ms_clock();
}

static void live_open_drawn(int row)
{
    live_select(row);
    live_drawn_row = live_rows[row];
    live_drawn_step(DRAWN_CLOSING);
    SetGUIRequestMode(0);
}

static int live_open();
static void menu_redraw_full();

/* called after every event; the redraw task sends one now and then while this is going on */
static void live_drawn_poll()
{
    int late = get_ms_clock() - live_drawn_since > 3000;
    switch (live_drawn)
    {
        case DRAWN_NONE:
            return;
        case DRAWN_CLOSING:
            if (!CANON_STRIP && gui_state == GUISTATE_IDLE)
            {
                select_menu_by_name((char *) live_drawn_row.menu->name, live_drawn_row.entry->name);
                live_drawn_step(DRAWN_OPENING);
                gui_open_menu();
            }
            else if (late)
                live_drawn_step(DRAWN_NONE);
            return;
        case DRAWN_OPENING:
            if (menu_shown)
            {
                submenu_level = 0;
                if (live_drawn_row.entry->select_Q)
                    live_drawn_row.entry->select_Q(live_drawn_row.entry->priv, 1);
                submenu_level = 1;
                live_drawn_step(DRAWN_OPEN);
                menu_redraw_full();
            }
            else if (late)
                live_drawn_step(DRAWN_NONE);
            return;
        case DRAWN_OPEN:
            if (menu_shown && submenu_level)
                return;
            live_drawn_step(DRAWN_BACK);
            if (menu_shown)
                give_semaphore(gui_sem);
            return;
        case DRAWN_BACK:
            if ((!menu_shown && !CANON_STRIP && live_open()) || late)
                live_drawn_step(DRAWN_NONE);
            return;
    }
}

static void live_push(int row)
{
    if (live_is_drawn(live_rows[row].entry))
    {
        live_open_drawn(row);
        return;
    }
    if (live_level >= LIVE_LEVELS || !live_has_submenu(live_rows[row].entry) || !menu_find_by_name(live_rows[row].entry->name, 0))
        return;
    live_select(row);
    live_stack[live_level].row = live_rows[row];
    live_stack[live_level].page = live_sub_page;
    live_stack[live_level].focus = row;
    submenu_level = ++live_level;
    live_sub_page = 0;
    live_draw(0);
}

static void live_pop()
{
    submenu_level = --live_level;
    live_sub_page = live_stack[live_level].page;
    live_draw(live_stack[live_level].focus);
}

/* mode as for menu_entry_select */
static void live_run(int row, int mode)
{
    live_select(row);
    menu_entry_select(live_rows[row].menu, mode);
    menu_lv_transparent_mode = 0;
    submenu_level = live_level;
}

static void live_set(int row)
{
    struct menu_entry * entry = live_rows[row].entry;
    if (entry == &pg_canon_format)
        return;
    if (customize_mode && !is_customize_selected(live_rows[row].menu) && !streq(entry->name, "Customize Menus"))
    {
        live_select(row);
        menu_entry_customize_toggle(live_rows[row].menu);
    }
    else if (entry->select == customize_toggle)
        live_run(row, 0);
    else if (edit_mode)
        edit_mode = 0;
    else if (live_is_drawn(entry) && entry->select == menu_open_submenu)
    {
        live_open_drawn(row);
        return;
    }
    else if (live_has_submenu(entry) && (entry->icon_type == IT_SUBMENU || (!entry->select && !IS_ML_PTR(entry->priv))))
    {
        live_push(row);
        return;
    }
    else if (entry->edit_mode & EM_SHOW_LIVEVIEW && !IS_ACTION(entry))
        edit_mode = 1;
    else
    {
        live_run(row, 3);
        if (edit_mode)
            caret_position = entry->unit == UNIT_TIME ? 1 : 0;
    }
    live_draw(row);
}

/* Canon's list was closed with a choice */
static int live_chosen_row = -1, live_chosen_value;

/* in CtrlSrv: note what was chosen */
static void ui_chosen(int row)
{
    if (row >= live_count || live_help)
        return;
    uint32_t * obj = ((uint32_t **) canon_get_item(CANON_MAIN, ROW_WIDGET + row))[1];
    live_chosen_value = obj[POPUP_CURRENT];
    live_chosen_row = row;
    fake_simple_button(MLEV_MENU_REDRAW);
}

/* in GuiMainTask: do it */
static void live_chosen()
{
    int row = live_chosen_row;
    live_chosen_row = -1;
    if (row < 0 || row >= live_count || live_help || !live_shown)
        return;
    struct menu_entry * entry = live_rows[row].entry;
    if (!live_has_list(entry))
    {
        live_set(row);          /* touched a row without a list */
        return;
    }
    int want = COERCE(live_chosen_value, 0, NUM_CHOICES(entry) - 1);
    if (entry->select)
    {
        /* these can refuse or skip values, so step there like the dial does */
        for (int i = 0; i < NUM_CHOICES(entry) && SELECTED_INDEX(entry) != want; i++)
            live_run(row, SELECTED_INDEX(entry) < want ? 0 : 1);
    }
    else if (SELECTED_INDEX(entry) != want)
    {
        live_select(row);
        *(int *) entry->priv = entry->min + want;
        menu_update_usage_counters(entry);
        config_dirty = 1;
        mod_menu_dirty = 1;
    }
}

/* ---- moving between pages; Canon's pages and ours form one ring ---- */

#define RING_PAGE 0x100                 /* + page; below that it is a Canon tab id */
static uint16_t live_ring[CANON_TAB_COUNT + PG_MAX_PAGES];
static int live_ring_count;

static void live_ring_group(int group)
{
    for (int p = 0; p < pg_num_pages; p++)
        if (pg_pages[p].group == group)
            live_ring[live_ring_count++] = RING_PAGE + p;
}

/* each Canon group followed by our pages for it, then the groups Canon does not have */
static void live_make_ring()
{
    live_ring_count = 0;
    for (int icon = 9; icon < 9 + CANON_GROUPS; icon++)
    {
        uint8_t tabs[CANON_TAB_COUNT];
        int n = live_canon_pages(icon, tabs);
        for (int i = 0; i < n; i++)
            live_ring[live_ring_count++] = tabs[i];
        int group = live_group_of_icon(icon);
        if (group >= 0)
            live_ring_group(group);
    }
    for (int g = 0; g < PG_GROUPS; g++)
        if (!pg_groups[g].canon)
            live_ring_group(g);
}

static int live_ring_find(int where)
{
    for (int i = 0; i < live_ring_count; i++)
        if (live_ring[i] == where)
            return i;
    return -1;
}

/* the group icon of a place in the ring; ours count on from Canon's */
static int live_ring_icon(int where)
{
    if (where < RING_PAGE)
        return CANON_TABS[where - NUM_WIDGET].icon;
    int group = pg_pages[where - RING_PAGE].group;
    return pg_groups[group].canon ? pg_groups[group].canon : ML_ICON + group;
}

/* the next place in a direction, or the start of the next group */
static int live_ring_next(int where, int direction, int next_group)
{
    int at = live_ring_find(where);
    if (at < 0)
        return -1;
    for (int i = 1; i <= live_ring_count; i++)
    {
        int to = live_ring[MOD(at + i * direction, live_ring_count)];
        if (!next_group || live_ring_icon(to) != live_ring_icon(where))
            return to;
    }
    return -1;
}

/* CANON_TAB_CURRENT can be out of date right after opening (from another shooting mode);
 * the number that is highlighted is always right */
static int ui_canon_tab()
{
    uint32_t w = 0;
    canon_get_focus(CANON_NUMBERS, &w);
    w &= 0xFFFF;
    return w >= 0x22 && w < 0x22 + CANON_TAB_COUNT ? (int) w : canon_type_to_tab(CANON_TAB_CURRENT);
}

/* the row of Canon's page that has the focus */
static int ui_canon_row()
{
    uint32_t w = 0;
    canon_get_focus(CANON_MAIN, &w);
    return w & 0xFFFF;
}

static void ui_show(int page, int row)
{
    uint32_t * strip = CANON_STRIP;
    if (!live_shown)
    {
        live_from = ui_canon_tab();
        if (live_from != HOST_TAB)
            canon_switch_tab(strip, live_from, HOST_TAB);
        ui_hook_main();
        live_shown = 1;
    }
    live_level = submenu_level = live_sub_page = edit_mode = live_quality = 0;
    live_page = page;
    live_draw(row);
}

static void live_reset()
{
    live_shown = live_help = live_quality = 0;
    live_level = submenu_level = live_sub_page = edit_mode = customize_mode = 0;
}

/* give the strip back to Canon */
static void live_restore_strip()
{
    static const uint16_t icon_normal = 36;
    live_reset();
    canon_clear_focus(CANON_NUMBERS);
    for (int g = 0; g < PG_GROUPS; g++)
        if (!pg_groups[g].canon)
            canon_set_prop(CANON_STRIP, ML_ICON + g, PROP_STYLE, &icon_normal, 2);
    for (int i = 0; i < NUM_SHOWN; i++)
    {
        canon_visible(CANON_NUMBERS, ML_NUM + i, 0);
        canon_visible(CANON_NUMBERS, ML_NUM_TOUCH + i, 0);
    }
    live_place_title(live_title_place.x);
}

/* row: widget to put the focus on, 0 = where Canon does */
static void ui_leave(int tab, int row)
{
    ui_numbers();                   /* forget what was drawn */
    live_restore_strip();
    canon_switch_tab(CANON_STRIP, HOST_TAB, tab);
    ui_numbers();
    if (row)
    {
        canon_set_focus(CANON_MAIN, row);
        dialog_redraw((void *) CANON_MAIN);
    }
    dialog_redraw((void *) CANON_STRIP);
    dialog_redraw((void *) CANON_NUMBERS);
}

static void live_go(int where)
{
    if (where < 0)
        return;
    if (where < RING_PAGE)
        live_leave(where);
    else
        live_show(where - RING_PAGE, pg_last_row[pg_pages[where - RING_PAGE].slot]);
}

static void live_turn(int direction)
{
    if (live_level)
    {
        live_sub_page = MOD(live_sub_page + direction, live_sub_pages);
        live_draw(0);
        return;
    }
    live_make_ring();
    live_go(live_ring_next(RING_PAGE + live_page, direction, 0));
}

static void live_open_group(int group)
{
    for (int p = 0; p < pg_num_pages; p++)
        if (pg_pages[p].group == group)
        {
            live_show(p, pg_last_row[pg_pages[p].slot]);
            return;
        }
}

static void live_count_pages()
{
    take_semaphore(menu_sem, 0);
    live_build();
    give_semaphore(menu_sem);
}

/* ---- handlers in front of Canon's ---- */

/* like Canon's rows: touching one selects it, letting go is SET */
static void ui_touch_row(int row, int action)
{
    static int armed = -1;
    if (live_help)
    {
        if (action == TOUCH_UP)
            fake_simple_button(BGMT_INFO);          /* closes the help */
        return;
    }
    if (row >= live_count)
        return;
    int focus = ui_focus();
    if (action == TOUCH_DOWN)
    {
        armed = -1;
        if (edit_mode && row != focus)
            return;
        armed = row;
        if (row != focus)
        {
            canon_set_focus(CANON_MAIN, ROW_WIDGET + row);
            canon_update(CANON_MAIN);
        }
        return;
    }
    if (action == TOUCH_UP && armed == row && row == focus)
    {
        fake_simple_button(BGMT_PRESS_SET);
        fake_simple_button(BGMT_UNPRESS_SET);
    }
    armed = -1;
}

static int live_main_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f)
{
    if (live_shown && event >= ROW_WIDGET && event < ROW_WIDGET + PG_ROWS)
    {
        if (e)
            ui_touch_row(event - ROW_WIDGET, d);
        else
            ui_chosen(event - ROW_WIDGET);
        return 0;
    }
    if (!live_shown && e && d == TOUCH_UP && event == QUALITY_ROW && is_movie_mode()
        && ui_canon_tab() == QUALITY_TAB && ui_canon_row() == QUALITY_ROW && live_quality_page() >= 0)
    {
        /* Canon has selected the row; SET then opens our page instead of Canon's screen */
        int result = canon_main_handler(a, b, event, TOUCH_CANCEL, e, f);
        fake_simple_button(BGMT_PRESS_SET);
        fake_simple_button(BGMT_UNPRESS_SET);
        return result;
    }
    return canon_main_handler(a, b, event, d, e, f);
}

/* no button event follows a touch on Canon's own icons and page numbers. Other events come here
 * twice a second: drawing again for those would never end */
static int live_after_touch(int item, int action, int result)
{
    if (item && (action == TOUCH_DOWN || action == TOUCH_UP) && !live_shown)
        canon_ctrlsrv_timer(100, ui_numbers_again, ui_numbers_again, 0);
    return result;
}

/* touch: the event is the number of the touched area, d what happened to it */
static int live_strip_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f)
{
    if (event >= ML_TOUCH && event < ML_TOUCH + PG_GROUPS)
    {
        int group = event - ML_TOUCH;
        live_count_pages();
        if (d == TOUCH_DOWN && (!live_shown || live_level || pg_pages[live_page].group != group))
            live_open_group(group);
        return 0;
    }
    if (live_shown && event >= 3 && event < 3 + CANON_GROUPS)
    {
        for (int i = 0; d == TOUCH_DOWN && i < CANON_TAB_COUNT; i++)
            if (CANON_TABS[i].icon == event + 6 && (CANON_TABS[i].modes & canon_mode_mask()))
            {
                live_leave(CANON_TABS[i].id);
                break;
            }
        return 0;
    }
    return live_after_touch(event >= 3 && event < 3 + CANON_GROUPS, d, canon_strip_handler(a, b, event, d, e, f));
}

static int live_numbers_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f)
{
    if (event >= ML_NUM_TOUCH && event < ML_NUM_TOUCH + NUM_SHOWN)
    {
        int i = event - ML_NUM_TOUCH;
        if (d != TOUCH_DOWN)
            return 0;
        if (live_shown && live_level)
        {
            int to = live_sub_page / NUM_SHOWN * NUM_SHOWN + i;
            if (to < live_sub_pages && to != live_sub_page)
            {
                live_sub_page = to;
                live_draw(0);
            }
            return 0;
        }
        /* the i-th place of this group in the ring */
        live_make_ring();
        int here = live_shown ? RING_PAGE + live_page : ui_canon_tab(), at = live_ring_find(here);
        if (at < 0)
            return 0;
        int start = at;
        while (start > 0 && live_ring_icon(live_ring[start - 1]) == live_ring_icon(here))
            start--;
        if (live_shown)
            i += (at - start) / NUM_SHOWN * NUM_SHOWN;
        if (start + i < live_ring_count && start + i != at && live_ring_icon(live_ring[start + i]) == live_ring_icon(here))
            live_go(live_ring[start + i]);
        return 0;
    }
    return live_after_touch(event >= NUM_WIDGET - 0x20 && event < NUM_WIDGET - 0x20 + CANON_TAB_COUNT, d, canon_numbers_handler(a, b, event, d, e, f));
}

/* Canon's menu has just been built: add our groups to its strip */
static void live_install(uint32_t * strip, uint32_t * nums)
{
    if (!live_add_icons())
        return;
    canon_strip_handler = (canon_fn) CANON_HANDLER(strip);
    CANON_HANDLER(strip) = (uint32_t) live_strip_handler;
    canon_numbers_handler = (canon_fn) CANON_HANDLER(nums);
    CANON_HANDLER(nums) = (uint32_t) live_numbers_handler;

    live_count_pages();
    int x = 0;
    for (int i = 0; i < CANON_GROUPS; i++, x += ICON_W)
    {
        int icon = canon_get_item(strip, 9 + i), touch = canon_get_item(strip, 3 + i);
        canon_set_size(icon, ICON_W, ICON_H);
        canon_set_pos(icon, x, 0);
        canon_set_size(touch, ICON_W, 80);
        canon_set_pos(touch, x, 0);
    }
    uint32_t open = 0;
    canon_get_focus(strip, &open);
    for (int g = 0; g < PG_GROUPS; g++)
    {
        if (pg_groups[g].canon)
            continue;
        uint32_t id = ML_ICON_ID + g;
        uint16_t style = 36;
        canon_create_item(strip, KIND_TOUCH, x, 0, ICON_W, 80, ML_TOUCH + g);
        live_touchable(strip, ML_TOUCH + g, TOUCH_TAB);
        canon_visible(strip, ML_TOUCH + g, 1);
        canon_create_item(strip, KIND_ICON, x, 0, ICON_W, ICON_H, ML_ICON + g);
        int like = 8 + pg_groups[g].theme;
        struct look look;
        canon_set_focus(strip, like == 9 ? 10 : 9);     /* the open icon has other colours */
        look_get(strip, like, &look);
        look_set(strip, ML_ICON + g, &look);
        canon_set_prop(strip, ML_ICON + g, PROP_STYLE, &style, 2);
        canon_set_prop(strip, ML_ICON + g, PROP_ICON, &id, 4);
        x += ICON_W;
    }
    canon_set_focus(strip, open & 0xFFFF);

    canon_get_focus(nums, &open);
    for (int t = 0; t < COUNT(live_number_look); t++)
    {
        static const uint8_t first[] = { 0x22, 0x2A, 0x2F, 0x32, 0x37, 0x3C };
        look_get(nums, first[t] + ((open & 0xFFFF) == first[t]), &live_number_look[t]);
    }
    uint32_t cx;
    canon_get_size(canon_get_item(nums, NUM_WIDGET), &cx, &live_num_cy);
    canon_get_size(canon_get_item(nums, NUM_WIDGET - 0x20), &cx, &live_num_touch_cy);
    for (int i = 0; i < NUM_SHOWN; i++)
    {
        canon_create_item(nums, KIND_TOUCH, 0, 52, NUM_STEP, live_num_touch_cy, ML_NUM_TOUCH + i);
        live_touchable(nums, ML_NUM_TOUCH + i, TOUCH_TAB);
        canon_create_item(nums, KIND_ICON, 0, 52, NUM_STEP, live_num_cy, ML_NUM + i);
        canon_visible(nums, ML_NUM + i, 0);
        canon_visible(nums, ML_NUM_TOUCH + i, 0);
    }
    int title = canon_get_item(nums, TITLE_WIDGET);
    canon_get_pos(title, &live_title_place.x, &live_title_place.y);
    canon_get_size(title, &live_title_place.cx, &live_title_place.cy);
    dialog_redraw((void *) strip);
    live_numbers_tries = 0;
    ui_numbers();
    canon_ctrlsrv_timer(100, ui_numbers_again, ui_numbers_again, 0);    /* Canon may still be placing its own */
}

/* from ml_gui_main_task, after Canon has handled an event */
static void ui_after_event()
{
    uint32_t * strip = CANON_STRIP;
    if (!strip)
    {
        if (live_shown)
        {
            live_resume = 1;
            live_reset();
        }
        return;
    }
    uint32_t * nums = CANON_NUMBERS;
    if (!nums)
        return;
    if (CANON_HANDLER(strip) != (uint32_t) live_strip_handler)
    {
        live_install(strip, nums);
        if (live_resume && canon_type_to_tab(CANON_TAB_CURRENT) == HOST_TAB)
            live_want = 1;
        live_resume = 0;
    }
    if (live_shown && canon_type_to_tab(CANON_TAB_CURRENT) != HOST_TAB)
    {
        /* Canon went to another tab by itself */
        int tab = canon_type_to_tab(CANON_TAB_CURRENT);
        ui_numbers();
        live_restore_strip();
        canon_switch_tab(strip, tab, tab);
        ui_numbers();
    }
    if (live_want)
    {
        live_want = 0;
        live_count_pages();
        if (live_page >= pg_num_pages)
            live_page = 0;
        live_show(live_page, pg_last_row[pg_pages[live_page].slot]);
    }
}

/* the list has no use for the submenu mark; the next refresh puts it back */
static void ui_list(int row)
{
    int n = strlen(live_value[row]);
    if (n > 3 && streq(live_value[row] + n - 3, "  >"))
    {
        live_value[row][n - 3] = 0;
        live_set_row_text(CANON_MAIN, row);
    }
}

static int live_ui_what, live_ui_a, live_ui_b, live_ui_result;
static volatile int live_ui_busy;
static struct semaphore * live_ui_done;

static int ui_do_now(int what, int a, int b)
{
    if (what == UI_AFTER_EVENT)
    {
        ui_after_event();
        return 0;
    }
    if (!CANON_STRIP || !CANON_NUMBERS || !CANON_MAIN || CANON_HANDLER(CANON_STRIP) != (uint32_t) live_strip_handler)
        return 0;               /* the menu went away meanwhile */
    switch (what)
    {
        case UI_FOCUS:   return ui_focus();
        case UI_TAB:     return ui_canon_tab();
        case UI_DRAW:    ui_draw(a); break;
        case UI_REFRESH: ui_refresh(); break;
        case UI_HELP:    ui_show_help(a); break;
        case UI_SHOW:    ui_show(a, b); break;
        case UI_LEAVE:   ui_leave(a, b); break;
        case UI_NUMBERS: ui_numbers(); break;
        case UI_CANON_ROW: return ui_canon_row();
        case UI_LIST:    ui_list(a); break;
    }
    return 0;
}

/* our pages are reached through one of Canon's: do not show the steps in between */
static int ui_do(int what, int a, int b)
{
    int hold = (what == UI_SHOW || what == UI_LEAVE || what == UI_DRAW || what == UI_HELP || what == UI_AFTER_EVENT)
        && !CANON_SCREEN_HELD && !CANON_SCREEN_LOCKED;
    if (hold)
        canon_hold_screen();
    int result = ui_do_now(what, a, b);
    if (hold)
    {
        if (CANON_SCREEN_LOCKED)
            canon_drop_hold();
        else
            canon_show_screen();
    }
    return result;
}

static void ui_callback()
{
    live_ui_result = ui_do(live_ui_what, live_ui_a, live_ui_b);
    live_ui_busy = 0;
    give_semaphore(live_ui_done);
}

static int live_ui(int what, int a, int b)
{
    if (streq(get_current_task_name(), "CtrlSrv"))
        return ui_do(what, a, b);

    if (!live_ui_done)
        live_ui_done = create_named_semaphore("live_ui", 0);
    if (live_ui_busy)
        return 0;               /* an earlier one timed out and is still waiting for its turn */
    live_ui_what = what;
    live_ui_a = a;
    live_ui_b = b;
    live_ui_result = 0;
    while (take_semaphore(live_ui_done, 1) == 0) {}     /* left over from one that timed out */
    live_ui_busy = 1;
    /* Canon's timer for CtrlSrv: delay in ms, callback, callback when late, argument */
    uint32_t timer = canon_ctrlsrv_timer(10, ui_callback, ui_callback, 0);
    if (!timer || timer == 0x17)
    {
        live_ui_busy = 0;       /* no timer left, or CtrlSrv not running */
        return 0;
    }
    if (take_semaphore(live_ui_done, 2000))
        return 0;
    return live_ui_result;
}

static int live_page_on_top();

/* from ml_gui_main_task, after Canon has handled an event */
void live_menu_after_event()
{
    if (!canon_tabs_known())
        return;
    if (!CANON_STRIP ? live_shown : CANON_NUMBERS && (live_want
        || CANON_HANDLER(CANON_STRIP) != (uint32_t) live_strip_handler
        || (live_shown && canon_type_to_tab(CANON_TAB_CURRENT) != HOST_TAB)))
        live_ui(UI_AFTER_EVENT, 0, 0);
    if (CANON_STRIP && !live_shown && live_page_on_top())
        live_ui(UI_NUMBERS, 0, 0);          /* Canon may have turned a page */
}

/* ---- keys ---- */

/* is a plain page on top? lists and settings screens are dialogs of their own */
static int live_page_on_top()
{
    if (CURRENT_GUI_MODE != CANON_MENU_MODE || !canon_tabs_known() || !CANON_STRIP
        || CANON_HANDLER(CANON_STRIP) != (uint32_t) live_strip_handler)
        return 0;
    uint32_t handler = (uint32_t) get_current_dialog_handler();
    /* AF1 and My Menu have a handler of their own; anything else is a list or a settings
     * screen on top of the page */
    return handler == 0xFE529F9F || handler == 0xFE519687 || (CANON_MAIN && handler == CANON_HANDLER(CANON_MAIN));
}

/* TRASH outside the menu. Returns 0 if the old ML menu should open instead. */
static int live_open()
{
    if (!canon_tabs_known() || RECORDING || RECORDING_RAW || sensor_cleaning || gui_state != GUISTATE_IDLE)
        return 0;
    live_want = 1;
    SetGUIRequestMode(CANON_MENU_MODE);
    return 1;
}

/* the page with the RAW formats, or -1 without the RAW recorder */
static int live_quality_page()
{
    for (int p = 0; p < pg_num_pages; p++)
        if (pg_pages[p].count > 1 && pg_rows[pg_pages[p].first].entry == &pg_canon_format)
            return p;
    return -1;
}

/* every button while the old ML menu is closed; returns 0 if Canon should not see it */
static int live_menu_keys(struct event * event)
{
    if (event->param == MLEV_MENU_REDRAW)
    {
        if (live_chosen_row >= 0)
            live_chosen();
        if (live_shown)
            live_refresh();
        return 0;
    }
    int key = event->param;
    if (!live_page_on_top())
    {
        /* a list over an ML page: only let through what works inside a list */
        if (live_shown && CANON_STRIP)
            switch (key)
            {
                case BGMT_Q:
                case BGMT_INFO:
                case BGMT_TRASH:
                case BGMT_WHEEL_LEFT:
                case BGMT_WHEEL_RIGHT:
                case BGMT_PRESS_LEFT:
                case BGMT_PRESS_RIGHT:
                    return 0;
            }
        return 1;
    }

    if (key == BGMT_PRESS_RIGHT) key = BGMT_WHEEL_RIGHT;
    if (key == BGMT_PRESS_LEFT) key = BGMT_WHEEL_LEFT;

    if (!live_shown)
    {
        int set = (key == BGMT_PRESS_SET || key == BGMT_JOY_CENTER) && is_movie_mode();
        if (key != BGMT_WHEEL_RIGHT && key != BGMT_WHEEL_LEFT && key != BGMT_Q && key != BGMT_TRASH && !set)
            return 1;
        int tab = live_ui(UI_TAB, 0, 0);
        if (tab < NUM_WIDGET || tab >= NUM_WIDGET + CANON_TAB_COUNT)
            return 1;
        live_count_pages();
        if (!pg_num_pages)
            return 1;
        if (set)
        {
            /* Movie rec quality: Canon's formats and the RAW ones on one page */
            int page = live_quality_page();
            if (tab != QUALITY_TAB || page < 0 || live_ui(UI_CANON_ROW, 0, 0) != QUALITY_ROW)
                return 1;
            live_show(page, 0);
            live_quality = 1;
            return 0;
        }
        live_make_ring();
        int to = key == BGMT_TRASH ? RING_PAGE + MIN(live_page, pg_num_pages - 1)
               : live_ring_next(tab, key == BGMT_WHEEL_LEFT ? -1 : 1, key == BGMT_Q);
        if (to < RING_PAGE)
        {
            /* Canon turns its own pages, but does not know ours are in between */
            return 1;
        }
        live_go(to);
        return 0;
    }

    if (live_help)
    {
        switch (key)
        {
            case BGMT_PRESS_SET:
            case BGMT_JOY_CENTER:
            case BGMT_MENU:
            case BGMT_INFO:
            case BGMT_Q:
            case BGMT_TRASH:
            case BGMT_WHEEL_LEFT:
            case BGMT_WHEEL_RIGHT:
                live_draw(live_help - 1);
                return 0;
        }
        return 1;
    }

    int row = live_focus();
    struct menu_entry * entry = live_count ? live_rows[row].entry : 0;

    if (edit_mode && entry)
    {
        switch (key)
        {
            case BGMT_WHEEL_LEFT:
            case BGMT_WHEEL_RIGHT:
                if (uses_caret_editing(entry))
                {
                    caret_move(entry, key == BGMT_WHEEL_LEFT ? 1 : -1);
                    break;
                }
                live_run(row, key == BGMT_WHEEL_RIGHT ? 0 : 1);
                break;
            case BGMT_WHEEL_UP:
            case BGMT_PRESS_UP:
                live_run(row, uses_caret_editing(entry) ? 0 : 1);
                break;
            case BGMT_WHEEL_DOWN:
            case BGMT_PRESS_DOWN:
                live_run(row, uses_caret_editing(entry) ? 1 : 0);
                break;
            case BGMT_PRESS_SET:
            case BGMT_JOY_CENTER:
            case BGMT_MENU:
            case BGMT_Q:
            case BGMT_INFO:
            case BGMT_TRASH:
                edit_mode = 0;
                break;
            default:
                return 1;
        }
        live_refresh();
        return 0;
    }

    switch (key)
    {
        case BGMT_WHEEL_LEFT:
            live_turn(-1);
            return 0;
        case BGMT_WHEEL_RIGHT:
            live_turn(1);
            return 0;
        case BGMT_PRESS_SET:
        case BGMT_JOY_CENTER:
            if (!entry)
                return 0;
            if (entry == &pg_canon_format)
            {
                live_leave_to(QUALITY_TAB, QUALITY_ROW);
                return 1;           /* Canon opens its own screen for that row */
            }
            if (live_has_list(entry))
            {
                live_select(row);
                live_ui(UI_LIST, row, 0);
                return 1;           /* Canon opens the list */
            }
            live_set(row);
            return 0;
        case BGMT_MENU:
            if (!live_level && live_quality)
            {
                live_leave_to(QUALITY_TAB, QUALITY_ROW);
                return 0;
            }
            if (!live_level)
                return 1;
            live_pop();
            return 0;
        case BGMT_Q:
            if (entry && (live_has_submenu(entry) || live_is_drawn(entry)))
                live_push(row);
            else if (entry && entry->select_Q)
            {
                live_run(row, 2);
                live_draw(row);
            }
            else if (live_level)
                live_pop();
            else
            {
                live_make_ring();
                live_go(live_ring_next(RING_PAGE + live_page, 1, 1));
            }
            return 0;
        case BGMT_INFO:
            if (entry)
                live_show_help(row);
            return 0;
        case BGMT_TRASH:
            live_leave(live_from);
            return 0;
    }
    return 1;
}
