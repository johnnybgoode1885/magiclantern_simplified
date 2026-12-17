#include "focus_marks.h"

static struct focus_marks stored_marks;
static int marks_on, marks_drawn;

static unsigned marks_sample_locked(void)
{
    return marks_sample(&stored_marks, LV_NON_PAUSED && lens_info.lens_exists,
        lens_info.lens_serial, lens_info.lens_id, lens_info.focal_len,
        lens_info.focus_dist);
}

/* Publish lens identity and both distances as one snapshot. Do not hold
 * the interrupt mask across formatting, drawing or DOF calculations. */
static unsigned marks_current(struct focus_marks *snapshot)
{
    uint32_t irq = cli();
    unsigned cm = marks_sample_locked();
    *snapshot = stored_marks;
    sei(irq);
    return cm;
}

static const char *marks_label(unsigned cm, char *buf)
{
    if (!cm) return "--";
    if (cm == 65535) return "Inf";
    snprintf(buf, 12, "%u cm", cm);
    return buf;
}

static void store_mark(unsigned index)
{
    if (RECORDING || get_halfshutter_pressed()) return;
    uint32_t irq = cli();
    unsigned cm = marks_sample_locked();
    if (marks_set(&stored_marks,index,cm)) marks_on = 1;
    sei(irq);
}

static MENU_SELECT_FUNC(mark_a) { store_mark(0); }
static MENU_SELECT_FUNC(mark_b) { store_mark(1); }
static MENU_SELECT_FUNC(mark_clear)
{
    uint32_t irq = cli();
    stored_marks = (struct focus_marks){0};
    sei(irq);
}

static MENU_UPDATE_FUNC(mark_status)
{
    char buf[12];
    struct focus_marks marks;
    unsigned cm = marks_current(&marks);
    unsigned index = entry->select == mark_b;
    MENU_SET_VALUE("%s", marks_label(marks.cm[index], buf));
    if (!cm || RECORDING || get_halfshutter_pressed())
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Use idle Live View with lens distance. Release half-shutter.");
    else if (cm == marks.cm[1-index])
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Choose a different distance for each mark.");
    else
        MENU_SET_RINFO("Now %s", marks_label(cm, buf));
}

static struct menu_entry marks_menu[] = {{
    .name = "Focus marks", .priv = &marks_on, .max = 1,
    .help = "Q to store two lens distances. Turn the ring by hand.",
    .help2 = "Approximate. Zoom, lens change or leaving LV clears marks.",
    .children = (struct menu_entry[]) {
        { .name = "Store A", .select = mark_a, .update = mark_status,
          .help = "SET saves the current reported distance as A." },
        { .name = "Store B", .select = mark_b, .update = mark_status,
          .help = "SET saves the current reported distance as B." },
        { .name = "Clear marks", .select = mark_clear,
          .help = "Forget both distances." },
        MENU_EOL,
    }
}};

static void marks_erase(void)
{
    if (marks_drawn && can_draw()) bmp_fill(COLOR_EMPTY, 120, 68, 480, 22);
    marks_drawn = 0;
}

static void marks_poll(void)
{
    if (!marks_on && !marks_drawn && !stored_marks.mm) return;
    struct focus_marks marks;
    unsigned cm = marks_current(&marks);
    if (!marks_on || !cm || !marks.cm[0] || !marks.cm[1] ||
        RECORDING || !can_draw() || get_halfshutter_pressed())
    {
        marks_erase();
        return;
    }
    struct vram_info *vr = get_yuv422_vram();
    if (!vr || !vr->vram) { marks_erase(); return; }
    char a[12], b[12], now[12];
    bmp_printf(FONT_SMALL, 120, 68, "A %-8s  %-8s  B %-8s %-7s",
        marks_label(marks.cm[0], a), marks_label(cm, now),
        marks_label(marks.cm[1], b), marks_hint(&marks,cm));
    marks_drawn = 1;
}
