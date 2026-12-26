/* Raw GUI codes of the RATE and SET buttons (platform/5D4.133/gui.h). */
static int clip_mark_key(unsigned param)
{
    static const unsigned char button[] = { 0, 0x21, 0x04 };
    if (raw_5d4_marker <= 0 || raw_5d4_marker >= (int)COUNT(button) ||
        param != button[raw_5d4_marker] || !session_active || gui_menu_shown())
        return 0;
    if (ml_only ? !ml_rec_request || ml_rec_request == RAW_ARMED : !RECORDING_H264_STARTED)
        return 0;
    clip_mark(get_us_clock());
    return 1;
}

static MENU_SELECT_FUNC(slate_number)
{
    menu_numeric_toggle((int *)priv, delta, 1, 999);
    raw_5d4_take = 1;
}

static MENU_SELECT_FUNC(slate_good)
{
    if (session_active || ml_rec_request || RECORDING) return;
    if (!slate_set_good(!slate_last.good))
        NotifyBox(3000, "Last RAW clip not found");
}

static MENU_UPDATE_FUNC(slate_good_display)
{
    if (!slate_last.name[0]) { MENU_SET_VALUE("--"); return; }
    MENU_SET_VALUE(slate_last.good ? "Yes" : "No");
    MENU_SET_RINFO("%d/%d/%d", slate_last.scene, slate_last.shot, slate_last.take);
}

static MENU_UPDATE_FUNC(slate_marks)
{
    if (session_active) { MENU_SET_VALUE("Busy"); return; }
    MENU_SET_VALUE("%d", mark_count);
    if (mark_lost) MENU_SET_RINFO("%d not kept", mark_lost);
}

static struct menu_entry slate_rows[] = {
    { .name = "Scene", .priv = &raw_5d4_scene, .min = 1, .max = 999, .select = slate_number,
      .help = "Saved in each RAW clip. Changing it starts again at take 1." },
    { .name = "Shot", .priv = &raw_5d4_shot, .min = 1, .max = 999, .select = slate_number,
      .help = "Saved in each RAW clip. Changing it starts again at take 1." },
    { .name = "Next take", .priv = &raw_5d4_take, .min = 1, .max = 999,
      .help = "Goes up by itself after every saved clip." },
    { .name = "Good take", .select = slate_good, .update = slate_good_display,
      .help = "Flag the last RAW clip as a keeper. The flag is saved in the clip." },
    { .name = "Marker button", .priv = &raw_5d4_marker, .max = 2,
      .choices = CHOICES("OFF", "RATE", "SET"),
      .help = "Press while recording RAW to mark a moment, up to 64 per clip.",
      .help2 = "The REC line shows M and the count. Canon ignores the button then." },
    { .name = "Last markers", .update = slate_marks, .icon_type = IT_ALWAYS_ON,
      .help = "Markers in the most recent RAW clip." },
    MENU_EOL,
};
