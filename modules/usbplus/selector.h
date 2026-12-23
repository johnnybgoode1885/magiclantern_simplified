/* A saved choice is only a highlight until the operator confirms it. */
enum { USB_PTP, USB_FILES, USB_DATA, USB_WEBCAM, USB_RAMDISK, USB_CAMERA_FS, USB_MODES };
struct usb_selector {
    int connected, pending, visible, cursor, error, remember;
    uint32_t since;
};

static int usb_valid_mode(int value)
{
    return value >= 0 && value < USB_MODES ? value : USB_PTP;
}

static int usb_step(int value, int delta)
{
    return (usb_valid_mode(value) + (delta < 0 ? USB_MODES - 1 : 1)) % USB_MODES;
}

/* Asking is off. Return 1 once the remembered service should start. Other
 * services start at once. Sharing the card waits three seconds, so startup
 * and cable contact can settle. */
static int usb_auto_poll(volatile struct usb_selector *s, int blocked, int mode, uint32_t now)
{
    if (!s->connected)
    {
        s->connected = s->pending = 1;
        s->since = now;
        s->cursor = usb_valid_mode(mode);
    }
    if (s->visible)
    {
        s->visible = 0;
        s->pending = 1;
    }
    return s->pending && !blocked && (mode < USB_RAMDISK || now - s->since >= 3000);
}

/* Return 1 to draw, -1 to dismiss and zero for no UI work. */
static int usb_select_poll(volatile struct usb_selector *s, int cable, int blocked,
                           int mode, uint32_t now)
{
    if (!cable)
    {
        int hide = s->visible;
        *s = (struct usb_selector){0};
        return -hide;
    }
    if (!s->connected)
    {
        s->connected = s->pending = 1;
        s->since = now;
        s->cursor = usb_valid_mode(mode);
    }
    if (s->visible && blocked)
    {
        s->visible = 0;
        s->pending = 1;
        return -1;
    }
    if (!blocked && s->pending && now - s->since >= 750)
    {
        s->pending = 0;
        s->visible = 1;
        return 1;
    }
    return 0;
}
