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

/* have CtrlSrv call a function: as soon as it can, or after some ms */
#define canon_ctrlsrv_now(f)            FN(0xFE2E9DD0)(0, f, f, 0)      /* takes a clock time, 0 has passed */
#define canon_ctrlsrv_after(ms, f)      FN(0xFE2E9F94)(ms, f, f, 0)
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
#define POPUP_CURRENT   (0x1AC / 4)     /* word in the popup row object */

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
#define KIND_RECTANGLE  0x0D
#define KIND_TOUCH      0x1B
#define KIND_ICON       0x1C

#define ROW_WIDGET      0x10            /* 0x10..0x16; rows after that are ours, see live_widget() */
#define LIVE_ROWS       QUALITY_ROWS
#define QUALITY_CY      36              /* from row to row there; Canon has 7 rows of 52 */
#define QUALITY_BOX     42              /* height of a row there: 36 cuts off the lower end of letters like p */
#define canon_plain_font(d, w)          FN(0xFE4141D4)(d, 0, w)    /* text item: Canon's normal font, not the narrow one of titles */
#define EXTRA_LINES     (LIVE_ROWS - 1)
#define EXTRA_ITEMS     (LIVE_ROWS - PG_ROWS + 1 + EXTRA_LINES)     /* the rows after Canon's 7, the warning below them and the lines between them */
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
#define CANON_EV_ON_TOP     0x800       /* the screen over this page was closed; not shown yet */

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
static int live_from = HOST_TAB;        /* Canon tab to go back to */
static int live_quality;                /* opened from Canon's Movie rec quality row: that page is still marked in the strip */
static enum { FORMAT_NONE, FORMAT_OPENING, FORMAT_OPEN } live_format;   /* Canon's own format screen, opened from our page */
static int live_format_slot;            /* the page it was opened from */
static int live_format_since;
static uint32_t live_format_handler;    /* the screen that was on top when the hold began */

static int live_level;                  /* submenu depth */
static struct { struct pg_row row; int page; int focus; } live_stack[LIVE_LEVELS];
static int live_sub_page, live_sub_pages;

static struct pg_row live_rows[LIVE_ROWS];
static int live_count;
static char live_label[LIVE_ROWS][LIVE_TEXT];
static char live_value[LIVE_ROWS][LIVE_TEXT];

/* alignment and colours of an icon or a page number */
static const uint8_t look_props[] = { 0x07, 0x09, 0x0F, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x31 };
struct look { uint32_t value[COUNT(look_props)]; uint8_t len[COUNT(look_props)]; };
static struct look live_number_look[6]; /* per colour set */
static uint32_t live_num_cy, live_num_touch_cy;
static struct { uint32_t x, y, cx, cy; } live_title_place;

static canon_fn canon_main_handler, canon_strip_handler, canon_numbers_handler;

static int live_main_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f);
static int live_quality_page();
static int live_page_on_top();
static int ui_format_back();

/* Canon's dialogs belong to its CtrlSrv task, which frees and draws items while other tasks run.
 * Touching them from anywhere else crashes sooner or later (DlgItm.c asserts). So whatever
 * changes or reads a dialog is a ui_... function, and live_ui() has CtrlSrv run it. The menu
 * entries' own actions stay in GuiMainTask, some of them wait for CtrlSrv. */
enum { UI_FOCUS, UI_MOVE, UI_DRAW, UI_REFRESH, UI_HELP, UI_SHOW, UI_LEAVE, UI_LIST, UI_TAB, UI_NUMBERS, UI_CANON_ROW, UI_FORMAT, UI_AFTER_EVENT };
static int live_ui(int what, int a, int b);

#define live_focus()        live_ui(UI_FOCUS, 0, 0)
#define live_draw(row)      live_ui(UI_DRAW, row, 0)
#define live_refresh()      live_ui(UI_REFRESH, 0, 0)
#define live_show_help(row) live_ui(UI_HELP, row, 0)
#define live_show(page, row) live_ui(UI_SHOW, page, row)
#define live_leave(tab)     live_ui(UI_LEAVE, tab, 0)
#define live_leave_to(tab, row) live_ui(UI_LEAVE, tab, row)

/* the group whose icon and colours are used */
static int live_group()
{
    return live_quality ? PG_SHOOT : pg_pages[live_page].group;
}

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

static void live_copy(char * out, const char * in);
static char * pickbox_string(struct menu_entry * entry, int i);

/* ---- icons ---- */

#define canon_item_place(d, px, py, w)  FN(0xFE4C5BAC)(d, px, py, w)
#define canon_item_move(d, x, y, w)     FN(0xFE4C5ACA)(d, x, y, w)
#include "menu_help_5d4.h"
#include "menu_sizes_5d4.h"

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
    if (q_row(entry) >= 0 || q_size_row(entry) >= 0 || q_pick_row(entry) >= 0)
        return q_row(entry) == Q_SIZE || (q_row(entry) >= 0 && q_long(q_row(entry)));
    if (!entry->children || MENU_IS_EOL(entry->children))
        return 0;
    /* RAW video: its settings have pages of their own */
    for (int d = 0; !live_level && d < COUNT(pg_defs); d++)
        for (const struct pg_item * it = pg_defs[d].items; it < pg_defs[d].items + PG_ITEMS && it->menu; it++)
            if (!it->entry && streq(it->menu, entry->name))
                return 0;
    return 1;
}

/* a setting can have several values with the same label (they differ in ways only a developer
 * cares about): the list shows each label once, and picks the first value that has it */
static int live_same_choice(struct menu_entry * entry, int a, int b)
{
    return a == b || (entry->choices && streq(pickbox_string(entry, entry->min + a), pickbox_string(entry, entry->min + b)));
}

static int live_first_choice(struct menu_entry * entry, int index)
{
    int first = 0;
    while (!live_same_choice(entry, first, index))
        first++;
    return first;
}

/* line in the list to value, and back */
static int live_line_choice(struct menu_entry * entry, int line)
{
    int n = NUM_CHOICES(entry), last = 0;
    for (int i = 0; i < n; i++)
        if (live_first_choice(entry, i) == i)
        {
            last = i;
            if (!line--)
                break;
        }
    return last;
}

static int live_choice_line(struct menu_entry * entry, int index)
{
    int line = 0;
    index = live_first_choice(entry, index);
    for (int i = 0; i < index; i++)
        line += live_first_choice(entry, i) == i;
    return line;
}

/* Canon's list does not scroll: 10 lines of 52 reach the top of the screen. It covers the page numbers while it is open */
#define LIST_LINES 10
static int live_list_lines(struct menu_entry * entry)
{
    int n = 0;
    for (int i = 0; i < NUM_CHOICES(entry); i++)
        n += live_first_choice(entry, i) == i;
    return n;
}

/* rows where SET opens Canon's list of choices; the others are changed in place */
static int live_has_list(struct menu_entry * entry)
{
    if (q_row(entry) >= 0 || q_size_row(entry) >= 0 || q_pick_row(entry) >= 0)
        return q_row(entry) >= 0 && q_count[q_row(entry)] && !q_long(q_row(entry));
    return !customize_mode && entry->select != customize_toggle && !IS_ACTION(entry) && CAN_HAVE_PICKBOX(entry) && NUM_CHOICES(entry) <= 40
        && live_list_lines(entry) <= LIST_LINES;
}

static int live_is_drawn(struct menu_entry * entry);

static void live_row_text(int r, int focus)
{
    struct menu_entry * entry = live_rows[r].entry;
    int q = q_row(entry), size = q_size_row(entry);
    if (q_pick_row(entry) >= 0)
    {
        snprintf(live_label[r], LIVE_TEXT, "%s", entry->name);
        live_value[r][0] = 0;
        return;
    }
    if (q >= 0 || size >= 0)
    {
        if (q >= 0)
            q_label(q, live_label[r], LIVE_TEXT);
        else
            snprintf(live_label[r], LIVE_TEXT, "%s", q_size_name[size]);
        snprintf(live_value[r], LIVE_TEXT, "%s%s", q >= 0 ? q_value[q] : q_size_value[size], q == Q_SIZE || (q >= 0 && q_long(q)) ? " >" : "");
        return;
    }
    struct menu_display_info * info = live_info(entry, r == focus);
    char value[LIVE_TEXT];
    const struct pg_text * known = pg_text(live_rows[r].menu, entry);
    live_copy(live_label[r], known && known->label ? known->label : info->name);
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
    int window = live_level ? q_row(live_stack[live_level - 1].row.entry) : -1;
    if (window >= 0)
    {
        if (window == Q_SIZE)
            q_make_sizes();
        else
            q_make_picks(window);
        int lines = window == Q_SIZE ? q_sizes : q_count[window];
        live_sub_pages = MAX((lines + PG_ROWS - 1) / PG_ROWS, 1);
        live_sub_page = COERCE(live_sub_page, 0, live_sub_pages - 1);
        for (int i = live_sub_page * PG_ROWS; i < lines && live_count < PG_ROWS; i++)
            live_rows[live_count++] = (struct pg_row) { live_stack[live_level - 1].row.menu, window == Q_SIZE ? &q_size[i] : &q_pick[i] };
        return;
    }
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
    if (live_count && q_row(live_rows[0].entry) >= 0)
    {
        size_load();
        q_make();
    }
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

/* Canon's page has 7 rows; the 2 more and the warning get numbers after its last item */
static int live_extra, live_extra_made;
static uint32_t live_lists;             /* the lists of the quality page that were drawn */
static int live_widget(int r) { return r < PG_ROWS ? ROW_WIDGET + r : live_extra + r - PG_ROWS; }

static int live_widget_row(int w)
{
    if (w >= ROW_WIDGET && w < ROW_WIDGET + PG_ROWS)
        return w - ROW_WIDGET;
    return live_extra && w >= live_extra && w < live_extra + LIVE_ROWS - PG_ROWS ? w - live_extra + PG_ROWS : -1;
}

/* Canon's screen has a table of its items, just long enough for its own. Give it a longer one.
 * Canon frees it when the screen closes (FE4C40B6). */
static int live_more_rows(uint32_t * d)
{
    uint32_t ** table = (uint32_t **) &d[0xA8 / 4], * count = &d[0xAC / 4], extra = EXTRA_ITEMS;
    if (live_extra && *count == live_extra + extra)
        return 1;
    if (!*table || *count < 0x17 || *count > 0x200)
        return 0;                               /* not the screen we know */
    uint32_t want = *count + extra;
    uint32_t * more = (uint32_t *) FN(0xFE46A7A0)(want * 4);
    if (!more || ((uint32_t) more & 3))
        return 0;
    memset(more, 0, want * 4);
    FN(0xFE2935AE)(1);                          /* Canon's lock for its screens */
    uint32_t * old = *table;
    memcpy(more, old, *count * 4);
    *table = more;
    live_extra = *count;
    live_extra_made = 0;
    *count = want;
    FN(0xFE2935AE)(0);
    FN(0xFE46A844)(old);
    return 1;
}

static int ui_focus()
{
    uint32_t w = 0;
    canon_get_focus(CANON_MAIN, &w);
    return COERCE(live_widget_row(w & 0xFFFF), 0, MAX(live_count - 1, 0));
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

static struct { uint32_t x, y, step, cx, cy; } live_row_place;     /* Canon's */
static int live_dense() { return live_count > PG_ROWS; }
static int live_wide_row = -1;          /* of the nine rows: the one that has Canon's place and height, while its list is open */

/* where the list opens: beside its row, but not past the bottom */
static void live_list_place(uint32_t * d, int r, int lines)
{
    FN(0xFE42B436)(d, live_widget(r), MIN(r, PG_ROWS - 1));
    if (!live_dense())
        return;
    uint32_t place[2] = { 386, MIN(r * QUALITY_CY, PG_ROWS * 52 - lines * QUALITY_BOX) };
    canon_set_prop(d, live_widget(r), 0x50C02100, place, 8);
}

/* gray for what is not available; the way Canon does it (FE42A2BC), and its gray and white */
static void live_row_look(uint32_t * d, int w, struct menu_entry * entry)
{
    static const uint32_t text[] = { 0x90C03600, 0x90C03A00, 0x90C03700, 0x90C03B00 };
    static const uint32_t color[] = { 0x40000001, 0x40000034 };
    int q = q_row(entry);
    for (int i = 0; q >= 0 && i < COUNT(text); i++)
        canon_set_prop(d, w, text[i], &color[q_look[q]], 4);
}

static void live_set_row_text(uint32_t * d, int r)
{
    int w = live_widget(r);
    struct menu_entry * entry = live_rows[r].entry;
    int list = entry && live_has_list(entry);
    uint32_t n = list ? live_list_lines(entry) : 1;
    int current = list ? live_choice_line(entry, COERCE(SELECTED_INDEX(entry), 0, NUM_CHOICES(entry) - 1)) : 0;

    canon_set_prop(d, w, PROP_LABEL, live_label[r], strlen(live_label[r]) + 1);
    canon_set_prop(d, w, PROP_OPTIONS, &n, 4);
    canon_set_prop(d, w, PROP_LINES, &n, 4);            /* fewer would hide the rest */
    for (int i = 0; i < (int) n; i++)
    {
        char text[LIVE_TEXT];
        if (i == current)
            snprintf(text, sizeof(text), "%s", live_value[r]);
        else
            live_copy(text, pickbox_string(entry, entry->min + live_line_choice(entry, i)));
        canon_set_prop(d, w, PROP_OPTION + i, text, strlen(text) + 1);
    }
    uint32_t * obj = ((uint32_t **) canon_get_item(d, w))[1];
    obj[POPUP_CURRENT] = current;
    live_list_place(d, r, n);
    live_row_look(d, w, entry);
}

static int live_extra_ready(uint32_t * d) { return live_extra_made && d[0xAC / 4] == (uint32_t) live_extra + EXTRA_ITEMS; }
#define live_note_widget() (live_extra + LIVE_ROWS - PG_ROWS)
#define live_line_widget(i) (live_note_widget() + 1 + (i))

/* Canon's pages have a black line of 2 between two rows. The nine rows overlap and cover theirs, so it is drawn on top,
 * where no letter reaches. */
static void live_lines(uint32_t * d)
{
    static const uint32_t black = 0x40000002;
    for (int i = 0; i < EXTRA_LINES; i++)
    {
        int w = live_line_widget(i), old = live_extra_made ? canon_get_item(d, w) : 0;
        if (old && !(old & 1))
            canon_delete_item(old);
        canon_create_item(d, KIND_RECTANGLE, 0, live_row_place.y + i * QUALITY_CY + 40, 720, 2, w);
        for (int p = 22; p <= 24; p++)              /* border and filling, as in FE4BC4DE */
            canon_set_prop(d, w, p, &black, 4);
        canon_visible(d, w, 1);
    }
}

static void live_hide_lines(uint32_t * d)
{
    for (int i = 0; live_extra_ready(d) && i < EXTRA_LINES; i++)
        canon_visible(d, live_line_widget(i), 0);
}

/* Canon's list paints 7 rows as high as the one it belongs to, and lines of that height. With one of the nine lower rows
 * it did not fill the page. So the page takes Canon's 7 places while a list is open: the row of the list in its place,
 * the others empty. */
static void live_list_wide(int row)
{
    uint32_t * d = CANON_MAIN;
    if (!live_dense() || !live_extra_ready(d) || row >= live_count || live_list_lines(live_rows[row].entry) > PG_ROWS)
        return;
    int open = MIN(row, PG_ROWS - 1), slot = 0;
    for (int r = 0; r < live_count; r++)
    {
        int w = live_widget(r), item = canon_get_item(d, w);
        if (r != row && slot == open)
            slot++;
        int at = r == row ? open : slot++;
        if (r != row)
        {
            uint32_t * obj = ((uint32_t **) item)[1];
            canon_set_prop(d, w, PROP_LABEL, "", 1);
            canon_set_prop(d, w, PROP_OPTION + obj[POPUP_CURRENT], "", 1);
        }
        if (at >= PG_ROWS)
        {
            canon_visible(d, w, 0);
            continue;
        }
        canon_set_size(item, live_row_place.cx, live_row_place.cy);
        canon_set_pos(item, live_row_place.x, live_row_place.y + at * live_row_place.step);
    }
    FN(0xFE42B436)(d, live_widget(row), open);
    live_hide_lines(d);
    canon_visible(d, live_note_widget(), 0);
    live_wide_row = row;
    canon_update(d);
}

/* its list was closed. What was chosen is still to be read from the row itself */
static void live_list_narrow()
{
    uint32_t * d = CANON_MAIN;
    int row = live_wide_row;
    live_wide_row = -1;
    if (row < 0 || row >= live_count || !live_dense() || !d || !live_extra_ready(d))
        return;
    for (int r = 0; r < live_count; r++)
    {
        int w = live_widget(r), item = canon_get_item(d, w);
        canon_set_size(item, live_row_place.cx, QUALITY_BOX);
        canon_set_pos(item, live_row_place.x, live_row_place.y + r * QUALITY_CY);
        if (r == row)
            live_list_place(d, r, live_list_lines(live_rows[r].entry));
        else
            live_set_row_text(d, r);
        canon_visible(d, w, 1);
    }
    for (int i = 0; i < EXTRA_LINES; i++)
        canon_visible(d, live_line_widget(i), 1);
    char text[LIVE_TEXT] = "";
    q_note(text, sizeof(text));
    canon_visible(d, live_note_widget(), text[0] != 0);
}

/* The warning is a line of text below the rows, like Canon's page title: no focus, no touch.
 * New ones are plain text of Canon's, in red and from the left. */
static int live_note(uint32_t * d, int fresh)
{
    static char shown[LIVE_TEXT];
    static const uint32_t red = 0x4000005B, left = 0;
    char text[LIVE_TEXT] = "";
    if (live_dense())
        q_note(text, sizeof(text));
    if (!live_extra_ready(d) && !fresh)
        return 0;
    int w = live_note_widget();
    if (fresh)
    {
        int title = canon_get_item(CANON_NUMBERS, TITLE_WIDGET), old = live_extra_made ? canon_get_item(d, w) : 0;
        if (old && !(old & 1))
            canon_delete_item(old);
        if (!title || (title & 1))
            return 0;
        uint32_t * type = ((uint32_t **) title)[4];
        canon_create_item(d, type[0], live_row_place.x + 50, live_row_place.y + LIVE_ROWS * QUALITY_CY - 3, 660, QUALITY_CY + 5, w);
        canon_set_prop(d, w, 0x80C00800, &red, 4);
        canon_set_prop(d, w, 0x80C00B00, &left, 4);
        canon_plain_font(d, w);
    }
    else if (streq(text, shown))
        return 0;
    snprintf(shown, sizeof(shown), "%s", text);
    canon_set_prop(d, w, PROP_TITLE, text, strlen(text) + 1);
    canon_visible(d, w, text[0] != 0);
    return 1;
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
            canon_ctrlsrv_after(50, ui_numbers_again);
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
    int colors = pg_groups[live_group()].rows, theme = pg_groups[live_group()].theme;
    if (!live_row_place.cy)
    {
        uint32_t x, y;
        canon_get_pos(canon_get_item(d, ROW_WIDGET), &live_row_place.x, &live_row_place.y);
        canon_get_size(canon_get_item(d, ROW_WIDGET), &live_row_place.cx, &live_row_place.cy);
        canon_get_pos(canon_get_item(d, ROW_WIDGET + 1), &x, &y);
        live_row_place.step = y - live_row_place.y;
    }
    if (live_dense() && !live_more_rows(d))
        live_count = PG_ROWS;
    live_wide_row = -1;                         /* all rows are made new */
    int dense = live_dense();
    /* Canon paints items in the order they were made. The nine rows overlap and have a solid background, so they are made
     * from the bottom up: each row then covers the empty top of the next one, not the lower end of its letters. */
    for (int i = 0; i < LIVE_ROWS; i++)
    {
        int r = dense ? LIVE_ROWS - 1 - i : i;
        int w = live_widget(r);
        if (r < PG_ROWS)
            canon_visible(d, ROW_BLOCK + r, 0);
        int item = r < PG_ROWS || live_extra_ready(d) ? canon_get_item(d, w) : 0;
        if (r >= live_count)
        {
            if (item)
                canon_visible(d, w, 0);
            continue;
        }
        if (item)
            canon_delete_item(item);
        canon_create_item(d, KIND_POPUP, live_row_place.x, live_row_place.y + r * (dense ? QUALITY_CY : live_row_place.step),
            live_row_place.cx, dense ? QUALITY_BOX : live_row_place.cy, w);
        FN(0xFE42B258)(d, w, KIND_POPUP);           /* Canon's layout, colours and item for a row */
        FN(0xFE42AD04)(d, w, KIND_POPUP, theme);     /* 1..6, as the strip: the bars of the focus and the frame of the list */
        FN(0xFE42B3D4)(d, w, ROW_FUNC);
        live_touchable(d, w, TOUCH_ROW);
        canon_touch_colors(d, w, colors);
        live_set_row_text(d, r);
        canon_visible(d, w, 1);
    }
    live_lists = q_lists();
    live_note(d, dense);
    if (dense)
    {
        live_lines(d);
        live_extra_made = 1;
    }
    else
        live_hide_lines(d);
    if (live_count)
        canon_set_focus(d, live_widget(COERCE(row, 0, live_count - 1)));
    for (int r = live_count; r < PG_ROWS; r++)
        canon_visible(d, ROW_WIDGET + r, 0);        /* the row that had the focus stays otherwise */
    for (int r = PG_ROWS; !dense && live_extra_ready(d) && r < LIVE_ROWS; r++)
        canon_visible(d, live_widget(r), 0);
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
    for (int r = 0; r < live_count; r++)
        live_row_text(r, row);

    struct pg_page * page = &pg_pages[live_page];
    uint8_t tabs[CANON_TAB_COUNT];
    int group = live_group();
    int before = pg_groups[group].canon ? live_canon_pages(pg_groups[group].canon, tabs) : 0;
    int number = before + page->number - 1, pages = before + live_group_pages(group);
    if (live_quality)
        for (int i = 0; i < before; i++)
            if (tabs[i] == QUALITY_TAB)
                number = i;
    if (live_level)
    {
        number = live_sub_page;
        pages = live_sub_pages;
        live_copy(title, live_stack[live_level - 1].row.entry->name);
    }
    else
        snprintf(title, sizeof(title), "%s", live_quality ? "Rec quality" : page->title);
    live_draw_strip(group, number, pages, title);
    live_draw_rows(row);
    give_semaphore(menu_sem);
}

/* values can change by themselves; repaint only what did */
static void ui_refresh()
{
    static struct pg_row before[LIVE_ROWS];
    static char label[LIVE_ROWS][LIVE_TEXT], value[LIVE_ROWS][LIVE_TEXT];
    static int covered;
    if (!live_shown || !CANON_MAIN)
        return;
    if ((uint32_t) get_current_dialog_handler() != CANON_HANDLER(CANON_MAIN))
    {
        covered = 1;
        return;
    }
    live_list_narrow();
    int tall = 0;                               /* a list that reached over the page numbers: Canon cleans only its rows */
    for (int r = 0; covered && r < live_count; r++)
        tall |= live_has_list(live_rows[r].entry) && live_list_lines(live_rows[r].entry) > PG_ROWS;
    if (covered && (live_dense() || tall))
        dialog_redraw((void *) CANON_MAIN);     /* Canon cleans up behind a list as if rows had its own height */
    if (tall && CANON_STRIP && CANON_NUMBERS)
    {
        dialog_redraw((void *) CANON_STRIP);
        dialog_redraw((void *) CANON_NUMBERS);
    }
    covered = 0;

    int row = live_focus();
    int count = live_count;
    memcpy(before, live_rows, sizeof(before));
    memcpy(label, live_label, sizeof(label));
    memcpy(value, live_value, sizeof(value));

    take_semaphore(menu_sem, 0);
    live_collect();
    int same = count == live_count && !memcmp(before, live_rows, count * sizeof(before[0]));
    /* a row keeps the room for the lines it was made with (FE18C058), so other lists need new rows */
    if (same && live_count && q_row(live_rows[0].entry) >= 0 && live_lists != q_lists())
        same = 0;
    int changed = 0;
    for (int r = 0; same && r < live_count; r++)
    {
        live_row_text(r, row);
        if (streq(label[r], live_label[r]) && streq(value[r], live_value[r]))
            continue;
        live_set_row_text(CANON_MAIN, r);
        changed = 1;
    }
    if (same && live_note(CANON_MAIN, 0))
        changed = 1;
    give_semaphore(menu_sem);
    if (!same)
        live_draw(row);
    else if (changed)
        canon_update(CANON_MAIN);
}

/* INFO: the help of a setting in Canon's help window */
static int live_help_row = -1;          /* while that is open */
static void ui_show_help(int row)
{
    if (row >= live_count)
        return;
    static char text[3 * MENU_MAX_HELP_LEN];
    take_semaphore(menu_sem, 0);
    struct menu_entry * entry = live_rows[row].entry;
    live_select(row);
    if (q_row(entry) >= 0 || q_size_row(entry) >= 0 || q_pick_row(entry) >= 0)
    {
        char name[LIVE_TEXT];
        help_lines = 0;
        if (q_say && q_row(entry) == q_say_row)
        {
            help_add(q_say, 0);
            help_gap();
        }
        q_say = 0;
        if (q_row(entry) >= 0)
            q_help(q_row(entry));
        else if (q_pick_row(entry) >= 0)
            q_help(q_pick_of);
        else
            q_help_size(q_size_code[q_size_row(entry)]);
        snprintf(name, sizeof(name), "%s", entry->name);
        give_semaphore(menu_sem);
        if (help_show(name, pg_groups[live_group()].theme))
            live_help_row = row;
        return;
    }
    struct menu_display_info * info = live_info(entry, 1);
    const struct pg_text * known = pg_text(live_rows[row].menu, entry);
    help_lines = 0;
    if (known && known->help)
        help_add(known->help, 0);
    else if (entry->help)
        help_choices(entry, entry->help);
    if (info->help[0] && (!entry->help || !strstr(entry->help, info->help)))
        help_add(info->help, 0);        /* made up by the setting itself */
    if (entry->help2 && !(known && known->help && !strchr(entry->help2, '\n')))
        help_choices(entry, entry->help2);
    if (!help_lines)
        help_add("No help for this setting.", 0);
    if (info->warning[0])
    {
        help_gap();
        snprintf(text, sizeof(text), "Now: %s", info->warning);
        help_add(text, 0);
    }
    help_gap();
    if (entry != &pg_canon_format && live_value[row][0] && !live_has_submenu(entry))
    {
        snprintf(text, sizeof(text), "Set to: %s", live_value[row]);
        help_add(text, 0);
    }
    if (live_has_submenu(entry))
        help_add("Q opens its own settings.", 0);
    char name[LIVE_TEXT];
    live_copy(name, known && known->label ? known->label : info->name);
    give_semaphore(menu_sem);
    if (help_show(name, pg_groups[live_group()].theme))
        live_help_row = row;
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
    int q = q_row(live_rows[row].entry), sizes = q == Q_SIZE || (q >= 0 && q_long(q));
    if (live_level >= LIVE_LEVELS || !live_has_submenu(live_rows[row].entry) || (!sizes && !menu_find_by_name(live_rows[row].entry->name, 0)))
        return;
    live_select(row);
    live_stack[live_level].row = live_rows[row];
    live_stack[live_level].page = live_sub_page;
    live_stack[live_level].focus = row;
    submenu_level = ++live_level;
    int at = q == Q_SIZE ? q_make_sizes() : sizes ? q_make_picks(q) : 0;        /* the page and the row of the size in use */
    live_sub_page = at / PG_ROWS;
    live_draw(at % PG_ROWS);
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
    if (q_size_row(entry) >= 0)
    {
        take_semaphore(menu_sem, 0);
        q_choose_size(q_size_row(entry));
        give_semaphore(menu_sem);
        live_pop();
        return;
    }
    if (q_pick_row(entry) >= 0)
    {
        take_semaphore(menu_sem, 0);
        q_choose(q_pick_of, q_pick_row(entry));
        give_semaphore(menu_sem);
        live_pop();
        return;
    }
    if (q_row(entry) >= 0)
    {
        if (q_row(entry) == Q_SIZE || q_long(q_row(entry)))
            live_push(row);
        return;
    }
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
    if (row >= live_count)
        return;
    uint32_t * obj = ((uint32_t **) canon_get_item(CANON_MAIN, live_widget(row)))[1];
    live_chosen_value = obj[POPUP_CURRENT];
    live_chosen_row = row;
    fake_simple_button(MLEV_MENU_REDRAW);
}

/* in GuiMainTask: do it */
static void live_chosen()
{
    int row = live_chosen_row;
    live_chosen_row = -1;
    if (row < 0 || row >= live_count || !live_shown)
        return;
    struct menu_entry * entry = live_rows[row].entry;
    if (!live_has_list(entry))
    {
        live_set(row);          /* touched a row without a list */
        return;
    }
    if (q_row(entry) >= 0)
    {
        take_semaphore(menu_sem, 0);
        q_choose(q_row(entry), live_chosen_value);
        live_value[row][0] = 0;         /* Canon wrote the chosen line there: write what it is now */
        give_semaphore(menu_sem);
        return;
    }
    int want = live_line_choice(entry, live_chosen_value);
    if (entry->select)
    {
        /* these can refuse or skip values, so step there like the dial does */
        for (int i = 0; i < NUM_CHOICES(entry) && !live_same_choice(entry, SELECTED_INDEX(entry), want); i++)
            live_run(row, SELECTED_INDEX(entry) < want ? 0 : 1);
    }
    else if (!live_same_choice(entry, SELECTED_INDEX(entry), want))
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

/* row -1: as what Canon's Movie rec quality row opens */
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
    live_level = submenu_level = live_sub_page = edit_mode = 0;
    live_quality = row < 0;
    live_page = page;
    live_draw(MAX(row, 0));
}

static void live_reset()
{
    live_shown = live_quality = 0;
    live_level = submenu_level = live_sub_page = edit_mode = customize_mode = 0;
}

/* give the strip back to Canon */
static void live_restore_strip()
{
    static const uint16_t icon_normal = 36;
    if (live_dense() && CANON_MAIN && ui_focus() >= PG_ROWS)
        canon_set_focus(CANON_MAIN, ROW_WIDGET);        /* a row does not hide while it has the focus */
    if (live_dense() && CANON_MAIN)             /* Canon reads the places of its rows from the rows */
        for (int r = 0; r < LIVE_ROWS; r++)
        {
            int item = canon_get_item(CANON_MAIN, live_widget(r));
            if (r >= PG_ROWS)
            {
                canon_visible(CANON_MAIN, live_widget(r), 0);
                continue;
            }
            canon_set_size(item, live_row_place.cx, live_row_place.cy);
            canon_set_pos(item, live_row_place.x, live_row_place.y + r * live_row_place.step);
        }
    live_count = 0;
    if (CANON_MAIN)
    {
        live_note(CANON_MAIN, 0);
        live_hide_lines(CANON_MAIN);
    }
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

/* our place in the ring */
static int live_here()
{
    return live_quality ? QUALITY_TAB : RING_PAGE + live_page;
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
    live_go(live_ring_next(live_here(), direction, 0));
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
            canon_set_focus(CANON_MAIN, live_widget(row));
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
    if (event == CANON_EV_ON_TOP)
        live_list_narrow();
    if (live_shown && live_widget_row(event) >= 0)
    {
        if (e)
            ui_touch_row(live_widget_row(event), d);
        else
            ui_chosen(live_widget_row(event));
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
    int result = canon_main_handler(a, b, event, d, e, f);
    if (event == CANON_EV_ON_TOP)
    {
        ui_format_back();
        if (live_shown && live_help_row >= 0)
            ui_draw(live_help_row);     /* Canon has just refreshed the page it thinks is here */
        live_help_row = -1;
    }
    return result;
}

/* no button event follows a touch on Canon's own icons and page numbers. Other events come here
 * twice a second: drawing again for those would never end */
static int live_after_touch(int item, int action, int result)
{
    if (item && (action == TOUCH_DOWN || action == TOUCH_UP) && !live_shown)
        canon_ctrlsrv_now(ui_numbers_again);
    return result;
}

/* touch: the event is the number of the touched area, d what happened to it */
static int live_strip_handler(uint32_t a, uint32_t b, uint32_t event, uint32_t d, uint32_t e, uint32_t f)
{
    if (event >= ML_TOUCH && event < ML_TOUCH + PG_GROUPS)
    {
        int group = event - ML_TOUCH;
        live_count_pages();
        if (d == TOUCH_DOWN && (!live_shown || live_level || live_group() != group))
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
        int here = live_shown ? live_here() : ui_canon_tab(), at = live_ring_find(here);
        if (at < 0)
            return 0;
        int start = at;
        while (start > 0 && live_ring_icon(live_ring[start - 1]) == live_ring_icon(here))
            start--;
        if (live_shown)
            i += (at - start) / NUM_SHOWN * NUM_SHOWN;
        if (start + i < live_ring_count && (start + i != at || live_quality) && live_ring_icon(live_ring[start + i]) == live_ring_icon(here))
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
    canon_ctrlsrv_now(ui_numbers_again);    /* Canon may still be placing its own */
}

/* from ml_gui_main_task, after Canon has handled an event */
static void ui_after_event()
{
    uint32_t * strip = CANON_STRIP;
    if (!strip)
    {
        if (live_shown)
        {
            live_resume = live_quality ? -1 : 1;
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
            live_want = live_resume;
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
        int quality = live_want < 0;
        live_want = 0;
        live_count_pages();
        if (quality && live_quality_page() >= 0)
        {
            live_show(live_quality_page(), -1);
            return;
        }
        if (live_page >= pg_num_pages)
            live_page = 0;
        live_show(live_page, pg_last_row[pg_pages[live_page].slot]);
    }
}

/* the list has no use for the submenu mark; the next refresh puts it back */
static void ui_list(int row)
{
    live_list_wide(row);
    int n = strlen(live_value[row]);
    if (n > 3 && streq(live_value[row] + n - 3, "  >"))
    {
        live_value[row][n - 3] = 0;
        live_set_row_text(CANON_MAIN, row);
    }
}

/* ---- Canon's format screen, opened from our page and left to it ----
 * Canon can only open it from its own row, so its page is open underneath. The screen is held
 * while that page would show. */

static int ui_do(int what, int a, int b);

static void ui_format_release()
{
    if (CANON_SCREEN_LOCKED)
        canon_drop_hold();
    else if (CANON_SCREEN_HELD)
        canon_show_screen();
}

/* Canon's format screen was closed: put our page in place of the one below it */
static int ui_format_back()
{
    if (live_format != FORMAT_OPEN || live_shown || !live_page_on_top())
        return 0;
    live_format = FORMAT_NONE;
    live_count_pages();
    for (int p = 0; p < pg_num_pages; p++)
        if (pg_pages[p].slot == live_format_slot)
            ui_do(UI_SHOW, p, pg_last_row[live_format_slot]);
    return 1;
}

static void ui_format_poll()
{
    static int held_since;
    int now = get_ms_clock();
    if (!CANON_STRIP || !CANON_MAIN || !CANON_NUMBERS || CANON_HANDLER(CANON_STRIP) != (uint32_t) live_strip_handler)
        live_format = FORMAT_NONE;          /* the menu was closed */
    if (live_format_handler && !held_since)
        held_since = now | 1;
    int on_page = live_format != FORMAT_NONE && live_page_on_top();

    if (live_format == FORMAT_OPENING)
    {
        if (!on_page)
            live_format = FORMAT_OPEN;
        else if (now - live_format_since > 1000)
            live_format = FORMAT_NONE;      /* Canon did not open it */
    }
    else if (on_page)
        ui_format_back();                   /* the usual way is live_main_handler */

    if (live_format_handler && (live_format == FORMAT_NONE || now - held_since > 1000
        || (uint32_t) get_current_dialog_handler() != live_format_handler))
    {
        live_format_handler = 0;
        ui_format_release();
    }
    if (!live_format_handler)
        held_since = 0;
    if (live_format != FORMAT_NONE)
        canon_ctrlsrv_after(20, ui_format_poll);
}

static void ui_format_hold()
{
    if (CANON_SCREEN_HELD || CANON_SCREEN_LOCKED)
        return;
    canon_hold_screen();
    live_format_handler = (uint32_t) get_current_dialog_handler();
}

static void ui_format()
{
    int slot = pg_pages[live_page].slot, polling = live_format != FORMAT_NONE;
    ui_format_hold();
    ui_leave(QUALITY_TAB, QUALITY_ROW);
    if (live_format_handler)
        live_format_handler = (uint32_t) get_current_dialog_handler();
    live_format_slot = slot;
    live_format_since = get_ms_clock();
    live_format = FORMAT_OPENING;
    if (!polling)
        canon_ctrlsrv_after(20, ui_format_poll);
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
        case UI_MOVE:
            canon_set_focus(CANON_MAIN, live_widget(MOD(ui_focus() + a, MAX(live_count, 1))));
            canon_update(CANON_MAIN);
            break;
        case UI_TAB:     return ui_canon_tab();
        case UI_DRAW:    ui_draw(a); break;
        case UI_REFRESH: ui_refresh(); break;
        case UI_HELP:    ui_show_help(a); break;
        case UI_SHOW:    ui_show(a, b); break;
        case UI_LEAVE:   ui_leave(a, b); break;
        case UI_NUMBERS: ui_numbers(); break;
        case UI_CANON_ROW: return ui_canon_row();
        case UI_LIST:    ui_list(a); break;
        case UI_FORMAT:  ui_format(); break;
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
    uint32_t timer = canon_ctrlsrv_now(ui_callback);
    if (!timer || timer == 0x17)
    {
        live_ui_busy = 0;       /* no timer left, or CtrlSrv not running */
        return 0;
    }
    if (take_semaphore(live_ui_done, 2000))
        return 0;
    return live_ui_result;
}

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
        if (pg_pages[p].count > 1 && pg_rows[pg_pages[p].first].entry == &pg_quality[0])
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
        if (q_say && !CANON_STRIP)
        {
            NotifyBox(4000, "Movie quality not set");
            q_say = 0;
        }
        if (q_say && live_shown && live_page_on_top() && live_count && q_row(live_rows[0].entry) >= 0)
            live_ui(UI_HELP, q_say_row, 0);
        return 0;
    }
    int key = event->param;
    if (!live_page_on_top())
    {
        /* a list over an ML page: only let through what works inside a list */
        if (live_shown && CANON_STRIP)
            switch (key)
            {
                case BGMT_INFO:
                    return CANON_HELP.dialog != 0;      /* closes the help */
                case BGMT_Q:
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
            live_show(page, -1);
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

    if (live_dense())                           /* Canon only goes through its own 7 rows */
        switch (key)
        {
            case BGMT_WHEEL_UP:
            case BGMT_PRESS_UP:
                live_ui(UI_MOVE, -1, 0);
                return 0;
            case BGMT_WHEEL_DOWN:
            case BGMT_PRESS_DOWN:
                live_ui(UI_MOVE, 1, 0);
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
                live_ui(UI_FORMAT, 0, 0);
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
                live_go(live_ring_next(live_here(), 1, 1));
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
