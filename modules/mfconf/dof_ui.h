#include "dof_plan.h"

static int coc_index, diffraction;
static unsigned coc_um(void) { return coc_index == 2 ? 10 : coc_index == 1 ? 20 : 30; }

static MENU_UPDATE_FUNC(airy_status)
{
    unsigned blur = airy_tenths(lens_info.aperture);
    if (!blur || !LV_NON_PAUSED || !lens_info.lens_exists) MENU_SET_VALUE("--");
    else
    {
        MENU_SET_VALUE("%u.%u um",blur/10,blur%10);
        if (!defocus_um(coc_um(),lens_info.aperture)) MENU_SET_RINFO("Limit");
    }
}

static struct menu_entry dof_children[];
static MENU_UPDATE_FUNC(dof_status)
{
    struct focus_marks marks;
    unsigned cm = marks_current(&marks);
    unsigned f = marks.mm, n = lens_info.aperture;
    unsigned um = diffraction ? defocus_um(coc_um(),n) : coc_um();
    if (!um && f && airy_tenths(n)) { MENU_SET_VALUE("Blur limit"); return; }
    struct dof_range r = dof_range_at(f,n,um,cm);
    unsigned value = entry == &dof_children[1] ? r.hyper :
                     entry == &dof_children[2] ? r.near_mm : r.far_mm;
    if (!value) MENU_SET_VALUE("--");
    else if (value == ~0u) MENU_SET_VALUE("Inf");
    else MENU_SET_VALUE("%u mm", value);
}

static MENU_UPDATE_FUNC(stack_status)
{
    char buf[12];
    struct focus_marks marks;
    unsigned cm = marks_current(&marks);
    unsigned a = marks.cm[0], b = marks.cm[1];
    unsigned start = a < b ? a : b, end = a < b ? b : a;
    unsigned f = marks.mm, n = lens_info.aperture;
    unsigned um = diffraction ? defocus_um(coc_um(),n) : coc_um();
    if (!um && f && airy_tenths(n)) { MENU_SET_VALUE("Blur limit"); return; }
    if (!cm || !dof_range_at(f,n,um,cm).far_mm) MENU_SET_VALUE("No data");
    else if (!start) MENU_SET_VALUE("Set A and B");
    else if (cm < start) MENU_SET_VALUE("Start %s", marks_label(start,buf));
    else if (cm >= end) MENU_SET_VALUE("At/past end");
    else
    {
        unsigned next = dof_next(f,n,um,cm,end);
        if (next) MENU_SET_VALUE("%s", marks_label(next,buf));
        else MENU_SET_VALUE("Step <1 cm");
    }
}

static struct menu_entry dof_children[] = {
    { .name = "Circle of confusion", .priv = &coc_index, .max = 2,
      .choices = CHOICES("30 um", "20 um", "10 um"),
      .help = "Smaller blur circles give tighter depth estimates." },
    { .name = "Hyperfocal", .update = dof_status, .icon_type = IT_ALWAYS_ON },
    { .name = "Near limit", .update = dof_status, .icon_type = IT_ALWAYS_ON },
    { .name = "Far limit", .update = dof_status, .icon_type = IT_ALWAYS_ON },
    { .name = "Next focus", .update = stack_status, .icon_type = IT_ALWAYS_ON,
      .help = "Set Focus marks A/B. Start at the nearer mark.",
      .help2 = "After each shot, turn by hand to the suggested distance." },
    { .name = "DOF model", .priv = &diffraction, .max = 1,
      .choices = CHOICES("Geometric", "Diffraction"),
      .help = "Allow for diffraction at 550 nm in depth and stack steps." },
    { .name = "Airy diameter", .update = airy_status, .icon_type = IT_ALWAYS_ON,
      .help = "Estimated blur at infinity. Limit means try a wider aperture." },
    MENU_EOL,
};

static struct menu_entry dof_menu[] = {{
    .name = "Depth of field", .icon_type = IT_ALWAYS_ON,
    .help = "Q for optical estimates from Live View lens data.",
    .help2 = "Approximate only. Check actual sharpness and overlap.",
    .children = dof_children,
}};
