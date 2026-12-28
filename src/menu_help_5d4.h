/* The help of a setting, in Canon's own help window (DlgMnHelp.c, 5D4 1.3.3): title, lines with a
 * scroll bar and arrows to touch, return button. Canon fills it from a table in ROM; we open it with
 * one of Canon's texts and put ours in before it is shown. MENU, INFO and the return button close it.
 * All of this runs in CtrlSrv. */

struct canon_help { uint32_t * dialog; uint32_t shown, lines, top, type, title, theme; };
#define CANON_HELP          (*(volatile struct canon_help *) 0x16D58)
#define canon_help_open(theme, title, type) FN(0xFE5B3840)(theme, title, type)
#define canon_help_top()    FN(0xFE5B316E)()    /* tells list and scroll bar the first line */
#define canon_help_arrows() FN(0xFE5B309C)()
#define canon_list_add(d, element, w)       FN(0xFE456D2E)(d, element, w)
#define canon_list_delete(d, n, first, w)   FN(0xFE456D7E)(d, n, first, w)
#define HELP_ANY_TITLE      0x212               /* 4K, as Movie rec. size opens it */
#define HELP_ANY_TYPE       0x53
#define HELP_TITLE          4
#define HELP_LIST           7
#define HELP_BAR            8
#define HELP_LINES          60
#define HELP_LINE           80
#define HELP_WIDTH          440                 /* of a line, in help_width() units */

static char help_line[HELP_LINES][HELP_LINE];   /* Canon's list keeps pointers to these */
static int help_lines;

/* Canon's font is proportional; its widths at this size, a little generous */
static int help_width(char c)
{
    if (strchr("il.,:;'!|I", c)) return 7;
    if (strchr("fjrt()[]/-\" ", c)) return 9;
    if (strchr("mwMW%@", c)) return 22;
    if (c >= 'A' && c <= 'Z') return 17;
    return 14;
}

/* adds a paragraph, broken between words; indent: spaces before the lines after the first */
static void help_add(const char * text, int indent)
{
    static char clean[512];
    snprintf(clean, sizeof(clean), "%s", text);
    for (char * c = clean; *c; c++)
        if (*c == '\n')
            *c = ' ';
    char * p = clean;
    int first = 1;
    while (help_lines < HELP_LINES)
    {
        while (*p == ' ') p++;
        if (!*p)
            return;
        char part[LIVE_TEXT];
        int pad = first ? 0 : indent, n = 0, cut = 0, width = pad * 9;
        while (p[n] && n < 60)
        {
            width += help_width(p[n]);
            if (width > HELP_WIDTH)
                break;
            if (p[n] == ' ')
                cut = n;
            n++;
        }
        if (p[n] && p[n] != ' ' && cut)
            n = cut;
        memset(part, ' ', pad);
        memcpy(part + pad, p, n);
        part[pad + n] = 0;
        char out[LIVE_TEXT];
        live_copy(out, part);
        snprintf(help_line[help_lines++], HELP_LINE, "%s", out);
        p += n;
        first = 0;
    }
}

static void help_gap()
{
    if (help_lines && help_lines < HELP_LINES && help_line[help_lines - 1][0])
        help_line[help_lines++][0] = 0;
}

static int help_show(const char * title, int theme)
{
    while (help_lines && !help_line[help_lines - 1][0])
        help_lines--;
    if (!help_lines || CANON_HELP.dialog)
        return 0;
    canon_help_open(theme, HELP_ANY_TITLE, HELP_ANY_TYPE);
    void * d = CANON_HELP.dialog;
    if (!d || !CANON_HELP.shown)
        return 0;

    FN(0xFE4C3508)(d, HELP_TITLE, title);
    for (int i = CANON_HELP.lines - 1; i >= 0; i--)
        canon_list_delete(d, 1, i, HELP_LIST);
    uint32_t n = help_lines, shown = CANON_HELP.shown, more = n > shown;
    canon_set_prop(d, HELP_LIST, 0x01D01400, &n, 4);
    for (uint32_t i = 0; i < n; i++)
    {
        static uint32_t element[0x128 / 4];
        memset(element, 0, sizeof(element));
        element[0] = i + 1;
        element[2] = (uint32_t) (help_line[i][0] ? help_line[i] : " ");
        element[10] = 0x40000001;
        canon_list_add(d, element, HELP_LIST);
    }
    CANON_HELP.lines = n;
    CANON_HELP.top = 0;

    /* the scroll bar, as FE5B31AC does it */
    uint32_t x = 0, y = 0, cx = 0, cy = 0, touch = more && canon_touch_enabled();
    FN(0xFE4C5BC8)(d, &cx, &cy, HELP_LIST);
    canon_item_place(d, &x, &y, HELP_BAR);
    cx = touch ? 644 : 668;
    FN(0xFE4C5B3C)(d, cx, cy, HELP_LIST);
    canon_set_prop(d, HELP_LIST, 0x00C01700, &cx, 4);
    canon_item_move(d, 652, y, HELP_BAR);
    if (more)
    {
        uint32_t steps = n - shown + 1, last = shown - 1;
        uint32_t knob[2] = { 18, cy / ((n > 6 * shown ? 5 * shown : n - shown) + 1) };
        FN(0xFE4B8A6E)(d, HELP_BAR, theme);
        canon_set_prop(d, HELP_BAR, 0x01C00F00, &steps, 4);
        canon_set_prop(d, HELP_LIST, 0x00C02500, &last, 4);
        canon_set_prop(d, HELP_BAR, 0x60C00800, knob, 8);
    }
    canon_visible(d, HELP_BAR, more);
    for (int w = 14; w <= 19; w++)
        canon_visible(d, w, touch);
    canon_help_top();
    canon_help_arrows();
    canon_update(d);
    return 1;
}

/* a help text can have one line for each choice */
static void help_choices(struct menu_entry * entry, const char * text)
{
    int many = strchr(text, '\n') != 0, choice = 0;
    while (*text)
    {
        static char line[512];
        int n = 0;
        while (text[n] && text[n] != '\n')
            n++;
        line[0] = 0;
        if (many && IS_ML_PTR(entry->priv) && choice < NUM_CHOICES(entry) && entry->choices && n && !strstr(text, entry->choices[choice]))
            snprintf(line, sizeof(line), "%s: ", entry->choices[choice]);
        int at = strlen(line);
        n = MIN(n, (int) sizeof(line) - 1 - at);
        memcpy(line + at, text, n);
        line[at + n] = 0;
        help_add(line, many ? 3 : 0);
        text += n;
        if (*text == '\n')
            text++;
        choice++;
    }
}
