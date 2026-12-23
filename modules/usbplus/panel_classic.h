/* Shared 720x480 safe area on the 5D4 LCD. All rendering runs from the
 * shoot callback. The ML refresh task owns the Canon XIMR submission. */
static void usb_panel_paint(int selected, int error, int remember)
{
    const char *const detail[] = {
        "Camera control", "Requires helper", "Stream Bayer frames", "Live preview", "SD card (read/write)", "SD RW (LV read only)"
    };
    bmp_fill(COLOR_BLACK, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
    bmp_printf(FONT_LARGE, 36, 16, "USB connection");
    bmp_printf(FONT(FONT_MED, COLOR_GRAY(76), COLOR_BLACK), 535, 23, "EOS 5D IV");
    bmp_fill(COLOR_GRAY(30), 32, 68, 656, 2);
    for (int i = 0; i < USB_MODES; i++)
    {
        int y = 78 + i * 56;
        int active = selected == i;
        int bg = active ? COLOR_ORANGE : COLOR_GRAY(12);
        int fg = active ? COLOR_BLACK : COLOR_WHITE;
        int muted = active ? COLOR_BLACK : COLOR_GRAY(80);
        bmp_fill(bg, 32, y, 656, 54);
        if (active) bmp_printf(FONT(FONT_LARGE, fg, bg), 50, y+9, ">");
        bmp_printf(FONT(FONT_LARGE, fg, bg), 90, y+9, "%s", usb_labels[i]);
        bmp_printf(FONT(FONT_MED, muted, bg), 346, y+14, "%s",
            i == USB_FILES && !files_ready ? "Unavailable" : detail[i]);
    }
    bmp_fill(COLOR_GRAY(30), 32, 416, 656, 2);
    bmp_printf(FONT(FONT_MED, error ? COLOR_ORANGE : COLOR_WHITE, COLOR_BLACK),
               36, 432, "%s", error ? "Busy or unavailable. Choose again." : "Select");
    if (!error)
    {
        bmp_fill(COLOR_WHITE, 138, 430, 74, 34);
        bmp_printf(FONT(FONT_MED, COLOR_BLACK, COLOR_WHITE), 148, 431, "INFO");
        usb_checkbox(226, 434, remember);
        bmp_printf(FONT_MED, 264, 432, "Don't ask again");
    }
    bmp_fill(COLOR_WHITE, 502, 430, 68, 34);
    bmp_printf(FONT(FONT_MED, COLOR_BLACK, COLOR_WHITE), 514, 431, "SET");
    bmp_printf(FONT_MED, 582, 432, "Confirm");
}
