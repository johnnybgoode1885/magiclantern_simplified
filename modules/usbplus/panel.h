/* Canon-style USB choice screen. Coordinates are in the 720x480 LCD area.
 * Use ML's indexed bitmap, never a Canon-owned dialog or direct RGBA write. */
static void usb_checkbox(int x, int y, int checked)
{
    bmp_fill(COLOR_WHITE, x, y, 26, 26);
    bmp_fill(COLOR_BLACK, x+2, y+2, 22, 22);
    if (checked) bmp_fill(COLOR_ORANGE, x+6, y+6, 14, 14);
}

#if !defined(USB_PANEL_CLASSIC) && !defined(USB_RASTER_MENU)
#include "build/usb_masks.h"
#endif
#ifndef USB_RASTER_MENU
#include "panel_classic.h"
#else
/* Precomputed levels from src/bmp.c indexed2rgbLUT. Grayscale antialiasing
 * stays on black or gray surfaces. Accent pixels are outside the text. */
static void usb_label(unsigned id, int x, int cy, int selected, int muted)
{
    static const unsigned char shades[4][16] = {
        {2,39,41,45,48,51,54,59,61,64,66,70,72,74,77,1},
        {2,38,40,41,44,46,48,50,52,54,57,59,61,63,65,67},
        {42,45,48,50,52,55,58,61,63,65,68,70,72,74,77,1},
        {42,44,46,48,50,51,53,55,57,59,60,62,64,65,66,67}
    };
    const unsigned char *map = shades[2 * !selected + !!muted];
    const unsigned char *p = usb_masks + usb_offsets[id];
    const unsigned char *end = usb_masks + usb_offsets[id+1];
    int w = p[0] + 256*p[1], y = cy - p[2]/2, col = 0;
    p += 3;
    unsigned char *vram = bmp_vram();
    while (p < end)
    {
        int left = 1 + (*p >> 4), coverage = *p++ & 15;
        while (left)
        {
            int n = left < w-col ? left : w-col;
            if (coverage)
                for (int j = 0; j < n; j++)
                    bmp_putpixel_fast(vram, x+col+j, y, map[coverage]);
            left -= n;
            col += n;
            if (col == w) { col = 0; y++; }
        }
    }
}

static void usb_panel_paint(int selected, int error, int remember)
{
    bmp_fill(COLOR_BLACK, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
    usb_label(0, 40, 43, 1, 0);
    bmp_fill(COLOR_ORANGE, 0, 80, 720, 4);
    for (int i = 0; i < USB_MODES; i++)
    {
        int active = selected == i;
        int y = 94 + 52*i;
        if (active)
        {
            bmp_fill(COLOR_ORANGE, 22, y, 676, 50);
            bmp_fill(COLOR_BLACK, 26, y+4, 668, 42);
            for (int j = 0; j < 12; j++)
                bmp_fill(COLOR_WHITE, 40+j, y+11+j, 1, 28-2*j);
        }
        else bmp_fill(42, 22, y, 676, 50);
        usb_label(i == USB_CAMERA_FS ? 16 : i == USB_RAMDISK ? 14 : 1+i, 68, y+25, active, 0);
        usb_label(i == USB_FILES && !files_ready ? 9 : i == USB_CAMERA_FS ? 17 : i == USB_RAMDISK ? 15 : 5+i, 378, y+25, active, 1);
    }
    bmp_fill(COLOR_GRAY(30), 0, 411, 720, 2);
    if (error) usb_label(13, 36, 445, 1, 0);
    else
    {
        for (int j = 0; j < 9; j++)
        {
            bmp_fill(COLOR_WHITE, 46-j, 432+j, 1+2*j, 1);
            bmp_fill(COLOR_WHITE, 46-j, 458-j, 1+2*j, 1);
        }
        usb_label(10, 72, 445, 1, 0);
        bmp_fill(COLOR_WHITE, 176, 427, 72, 36);
        bmp_fill(COLOR_BLACK, 178, 429, 68, 32);
        usb_label(19, 187, 445, 1, 0);
        usb_checkbox(262, 432, remember);
        usb_label(18, 300, 445, 1, 0);
    }
    bmp_fill(COLOR_WHITE, 557, 427, 64, 36);
    bmp_fill(COLOR_BLACK, 559, 429, 60, 32);
    usb_label(11, 568, 445, 1, 0);
    usb_label(12, 636, 445, 1, 0);
}
#endif
