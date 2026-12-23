/* 5D4 1.3.3. ML and Canon share the RGBA surface. clrscr() erases both,
 * and redraw() has no Canon dialog to refresh outside Live View. Preserve
 * both layers for the short lifetime of the USB selection screen. */
enum { USB_PIXELS = 960*540, USB_ORIGIN = 960*30+120 };
static unsigned char *usb_saved, *usb_indexed, *usb_rgba;
static int usb_saved_gui, usb_saved_lv;
static unsigned usb_restores, usb_save_failures, usb_restore_skips;

#ifndef USB_PANEL_FIXTURE
extern struct semaphore *winsys_sem;
static unsigned char *usb_surface(void)
{
    /* _rgb_vram_info in platform/5D4.133/stubs.S, verified against RAM4.
     * Accept only the known internal LCD surface and its exact geometry. */
    const uint32_t *m = *(const uint32_t *volatile *)0xfdf8;
    if (!IS_ML_PTR(m) || ((uintptr_t)m & 3) || m[0] != 0x5652414d ||
        m[1] != 0x03911d00 || m[2] || m[3] != 0x05040100 ||
        m[4] != 960 || m[5] != 540) return NULL;
    return (unsigned char *)(uintptr_t)m[1];
}
#endif

static void usb_backdrop_free(void)
{
    if (usb_saved) fio_free(usb_saved);
    usb_saved = usb_indexed = usb_rgba = NULL;
}

/* Called under BMP_LOCK. The same winsys semaphore serializes the ML
 * conversion task and Canon. Never invoke a dialog or redraw under it. */
static int usb_backdrop_copy(int restore)
{
    struct semaphore *sem = winsys_sem;
    if (!usb_saved || !sem || take_semaphore(sem, 30)) return 0;
    unsigned char *indexed = bmp_vram();
    unsigned char *rgba = usb_surface();
    int ok = 0;
    if (!restore && indexed && rgba)
    {
        usb_saved_gui = gui_state;
        usb_saved_lv = !!lv;
        usb_indexed = indexed;
        usb_rgba = rgba;
        memcpy(usb_saved, indexed-USB_ORIGIN, USB_PIXELS);
        memcpy(usb_saved+USB_PIXELS, rgba, 4*USB_PIXELS);
        ok = 1;
    }
    if (restore && usb_indexed && usb_rgba)
    {
        if (indexed == usb_indexed)
            memcpy(indexed-USB_ORIGIN, usb_saved, USB_PIXELS);
        if (indexed == usb_indexed && rgba == usb_rgba &&
            (gui_state == usb_saved_gui || usb_play_attempted) && !!lv == usb_saved_lv && !gui_menu_shown())
        {
            memcpy(rgba, usb_saved+USB_PIXELS, 4*USB_PIXELS);
            usb_restores++;
        }
        else usb_restore_skips++;
        /* Let the core submit the restored bitmap on its next display tick. */
        ml_refresh_display_needed = 1;
        ok = 1;
    }
    give_semaphore(sem);
    return ok;
}
