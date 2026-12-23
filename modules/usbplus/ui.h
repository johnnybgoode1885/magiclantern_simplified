#include "selector.h"

static CONFIG_INT("usb.service", usb_last_service, USB_PTP);
static CONFIG_INT("usb.chooser", usb_chooser, 1);
/* Used only while the chooser is off. Host mode changes never alter it. */
static CONFIG_INT("usb.default", usb_default, USB_PTP);
static volatile int usb_service = USB_PTP;
static const char *const usb_labels[] = {"PTP", "PTP files", "RAW video", "Webcam", "File storage", "Camera FS"};
static volatile struct usb_selector popup;
static volatile int usb_transaction, usb_mounted, usb_writes;

static volatile int usb_painted;
static int usb_play_attempted;
#include "disk_ui.h"

static int usb_waiting(void)
{
    return popup.visible || popup.pending;
}

/* Caller owns usb_transaction. The shoot task restores the screen.
 * Mark even a very early request connected so the first poll cannot
 * reopen the chooser or overwrite a host-selected service. */
static void usb_claim_ptp(void)
{
    if (usb_service == USB_PTP && usb_cable_in() && !usb_disconnect_pending &&
        !ml_shutdown_requested)
    {
        popup.connected = 1;
        popup.visible = popup.pending = 0;
    }
}

static int usb_blocked(void)
{
    return disk_state || rawusb_stopping || usb_mirror_active() || RECORDING || raw_probe_running || rawprobe_running ||
           module_update_in_progress || usb_transition_active;
}

/* Serialize the two vendor handlers with UI changes on the ML core.
 * Interrupts are masked only for state changes, never for USB or FIO. */
static int usb_enter(void)
{
    uint32_t irq = cli();
    int ok = !rawusb_stopping && !disk_state && !usb_transaction;
    if (ok) usb_transaction = 1;
    sei(irq);
    return ok;
}

void usb_files_leave(void)
{
    usb_transaction = 0;
}

/* 0 = denied, 1 = read-only, 2 = writable. A lease spans FUSE requests. */
int usb_files_enter(unsigned cmd)
{
    if (!usb_enter()) return 0;
    if (cmd == 6)
    {
        usb_mounted = 0;
        usb_writes = 0;
        return 1;
    }
    if (usb_waiting() || usb_service != USB_FILES || usb_blocked() || !usb_cable_in() ||
        usb_disconnect_pending || ((cmd == 5 || cmd == 7) && usb_mounted) ||
        (cmd >= 0x11 && cmd <= 0x17 && (!usb_mounted || !usb_writes)))
    {
        usb_files_leave();
        return 0;
    }
    if (cmd == 5 || cmd == 7) usb_mounted = 1;
    return usb_writes ? 2 : 1;
}

static int usb_choose(int mode, int toggle_write)
{
    uint32_t irq = cli();
    int ok = !usb_transaction && !usb_mounted && !usb_blocked() && !usb_stream_active() &&
             !usb_disconnect_pending && (mode != USB_FILES || files_ready) &&
             (!toggle_write || (usb_service == USB_FILES && usb_cable_in()));
    if (mode>=USB_RAMDISK)
        ok=ok && usb_waiting() && (!lv || mode==USB_CAMERA_FS) && !usb_scratch_size && usb_cable_in() &&
           !ml_shutdown_requested && !sensor_cleaning;
    if (ok)
    {
        if (mode>=USB_RAMDISK) disk_state=DISK_PENDING;
        usb_files_forget();
        usb_writes = toggle_write ? !usb_writes : 0;
        usb_service = usb_last_service = usb_valid_mode(mode);
    }
    sei(irq);
    return ok;
}

#include "panel.h"
#include "backdrop.h"
static volatile unsigned usb_wheel_events, usb_last_wheel, usb_paint_count;

static volatile int usb_repaint, usb_set_held;
static uint32_t usb_last_paint;

static __attribute__((noinline)) unsigned int usb_key(unsigned int key)
{
    /* Never swallow unmapped system messages (including shutdown). */
    if (!key) return 1;
    if (key == MODULE_KEY_UNPRESS_SET && usb_set_held)
    {
        usb_set_held = 0;
        return 0;
    }
    if (disk_state && key==MODULE_KEY_PRESS_SET)
    {
        usb_set_held=1;
        /* Eject on the host. SET cannot end a mounted write session. */
        if (disk_state==DISK_PENDING) disk_stop=1;
        return 0;
    }
    if (!popup.visible || !usb_painted || !usb_cable_in() || usb_disconnect_pending ||
        gui_menu_shown() || usb_blocked() || ml_shutdown_requested) return 1;
    switch (key)
    {
        case MODULE_KEY_WHEEL_LEFT: case MODULE_KEY_WHEEL_UP:
        case MODULE_KEY_PRESS_UP: case MODULE_KEY_PRESS_LEFT:
            popup.cursor = usb_step(popup.cursor, -1);
            popup.error = 0;
            break;
        case MODULE_KEY_WHEEL_RIGHT: case MODULE_KEY_WHEEL_DOWN:
        case MODULE_KEY_PRESS_DOWN: case MODULE_KEY_PRESS_RIGHT:
            popup.cursor = usb_step(popup.cursor, 1);
            popup.error = 0;
            break;
        case MODULE_KEY_PRESS_SET:
            usb_set_held = 1;
            if (usb_choose(popup.cursor, 0))
            {
                if (popup.remember)
                {
                    usb_default = popup.cursor;
                    usb_chooser = 0;
                }
                popup.visible = 0;
            }
            else popup.error = 1;
            break;
        case MODULE_KEY_INFO:
            popup.remember = !popup.remember;
            popup.error = 0;
            break;
        default:
            return 0;
    }
    usb_repaint = 1;
    return 0;
}

/* CBR_KEYPRESS expands event->arg into N identical callbacks. Grouped
 * callbacks can wrap all the way around the menu. Handle the
 * original 5D4 event once, regardless of its acceleration count. */
static unsigned int usb_raw_event(const struct event *event)
{
    if (!event || (!popup.visible && !usb_set_held && !disk_state)) return 1;
    if ((unsigned)event->param < 4)
    {
        static const unsigned wheel[] = { MODULE_KEY_WHEEL_UP, MODULE_KEY_WHEEL_DOWN,
                                          MODULE_KEY_WHEEL_LEFT, MODULE_KEY_WHEEL_RIGHT };
        if (popup.visible) { usb_last_wheel = event->param; usb_wheel_events++; }
        return usb_key(wheel[event->param]);
    }
    return usb_key(module_translate_key(event->param, MODULE_KEY_PORTABLE));
}

/* As in menu.c, open a Canon screen to wake the LCD and get the dials.
 * On this body mode 1 is playback and 2 is Canon's menu, whose page strip
 * keeps drawing over the list. The list is drawn first, with the LCD still
 * dark, and again on every tick while playback opens, to cover it.
 * Only the shoot task changes GUI modes. Leave playback and LV alone. */
enum { USB_PLAY_MODE = 1 };
enum { USB_COVER_MS = 1500 };
static uint32_t usb_play_since, usb_shown_since, usb_leave_since;

static void usb_leave_play(void)
{
    if (usb_play_attempted && !lv && !sensor_cleaning && !RECORDING &&
        !gui_menu_shown() && get_gui_mode() == USB_PLAY_MODE)
    {
        /* Playback reads the card. Sharing waits until it has closed. */
        uint32_t now = get_ms_clock();
        if (usb_play_attempted == 1)
        {
            usb_play_attempted = 2;
            usb_leave_since = now;
            SetGUIRequestMode(0);
        }
        if (now - usb_leave_since < 2000) return;
    }
    usb_play_attempted = 0;
}

static void usb_poll_ui(void)
{
    disk_poll();
    int cable = !!usb_cable_in();
    if (usb_disconnect_pending || (!cable && (popup.connected || usb_writes ||
        usb_mounted || usb_stream_active() || usb_mirror_active() || usb_scratch_size)))
    {
        if (!usb_enter()) return;
        usb_disconnect_pending = 0;
        popup = (struct usb_selector){0};
        usb_set_held = 0;
        usb_service = USB_PTP;
        usb_writes = usb_mounted = 0;
        usb_stream_release();
        usb_mirror_close();
        usb_scratch_release();
        usb_files_release();
        usb_files_leave();
    }
    uint32_t now = get_ms_clock();
    int blocked = usb_blocked() || usb_mounted || usb_stream_active() ||
                  gui_menu_shown() || ml_shutdown_requested || sensor_cleaning;
    uint32_t irq = cli();
    if (usb_transaction || usb_disconnect_pending)
    {
        sei(irq);
        return;
    }
    if (cable && !popup.connected) usb_service = USB_PTP;
    int result = 0, refused = 0;
    if (cable && !usb_chooser)
    {
        int mode = usb_valid_mode(usb_default);
        int disk = mode >= USB_RAMDISK;
        /* Never take the card later, when a recording or Live View ends. */
        refused = disk && popup.pending && (RECORDING || (lv && mode != USB_CAMERA_FS));
        if (refused) popup.pending = 0;
        else if (usb_auto_poll(&popup, blocked, mode, now))
        {
            int last = usb_last_service;
            int started = usb_choose(mode, 0);
            usb_last_service = last; /* highlight only what was picked */
            refused = disk && !started;
            if (started || refused) popup.pending = 0;
        }
    }
    else result = usb_select_poll(&popup, cable, blocked, usb_last_service, now);
    sei(irq);
    if (refused) NotifyBox(4000, "Card not shared, USB is in PTP");
    if (ml_shutdown_requested) return;
    if (!popup.visible)
    {
        if (usb_painted)
        {
            int restored;
            BMP_LOCK(restored = usb_backdrop_copy(1);)
            if (!restored) return; /* retry on the next shoot-task tick */
            usb_backdrop_free();
            usb_painted = 0;
        }
        if (usb_play_attempted && now - usb_play_since < 250) return;
        usb_leave_play();
        return;
    }
    if (usb_play_attempted == 2)
    {
        /* Asked again while playback was still closing */
        usb_leave_play();
        if (usb_play_attempted) return;
    }
    int idle = !usb_play_attempted && !lv && !gui_state && !get_gui_mode();
    if (idle && usb_painted && (!display_is_on() || now - usb_shown_since >= 150))
    {
        usb_play_attempted = 1;
        usb_play_since = now;
        SetGUIRequestMode(USB_PLAY_MODE);
        return;
    }
    int covering = usb_play_attempted && now - usb_play_since < USB_COVER_MS;
    if (!display_is_on() && (usb_painted || !idle))
    {
        usb_repaint = 1;
        if (usb_painted) ml_refresh_display_needed = 1;
        return;
    }
    /* Repaint after Canon redraws. No countdown or default acceptance. */
    if (result > 0 || usb_repaint || !usb_painted || covering || now - usb_last_paint >= 300)
    {
        usb_repaint = 0;
        usb_last_paint = now;
        if (!usb_painted)
        {
            usb_saved = fio_malloc(USB_PIXELS * 5);
            int saved;
            BMP_LOCK(saved = usb_backdrop_copy(0);)
            if (!saved)
            {
                usb_backdrop_free();
                usb_save_failures++;
                /* Do not trap keys or erase Canon's screen on an unknown display. */
                popup.visible = 0;
                usb_leave_play();
                NotifyBox(2500, "USB mode in Prefs");
                return;
            }
        }
        BMP_LOCK(usb_panel_paint(popup.cursor, popup.error, popup.remember);)
        ml_refresh_display_needed = 1;
        if (!usb_painted) usb_shown_since = now;
        if (!usb_paint_count)
            usb_first_paint_ms = get_ms_clock();
        usb_paint_count++;
        usb_painted = 1;
    }
}

static MENU_SELECT_FUNC(usb_select_mode)
{
    int next=usb_step(usb_service,delta);
    while (next>=USB_RAMDISK) next=usb_step(next,delta);
    if (usb_waiting() || !usb_choose(next, 0))
        NotifyBox(2000, "USB busy or unavailable");
}

static MENU_SELECT_FUNC(usb_select_writes)
{
    (void)delta;
    if (usb_waiting() || !usb_choose(usb_service, 1))
        NotifyBox(2000, "Connect in Files and unmount first");
}

/* Turning the question off here keeps the service in use now. */
static MENU_SELECT_FUNC(usb_select_ask)
{
    (void)delta;
    if (usb_chooser) usb_default = usb_valid_mode(usb_service);
    usb_chooser = !usb_chooser;
}

static MENU_UPDATE_FUNC(usb_ask_value)
{
    if (usb_chooser) MENU_SET_VALUE("ON");
    else MENU_SET_VALUE("OFF, %s", usb_labels[usb_valid_mode(usb_default)]);
}

static MENU_UPDATE_FUNC(usb_mode_value)
{
    MENU_SET_VALUE("%s", usb_labels[usb_valid_mode(usb_service)]);
}

static MENU_UPDATE_FUNC(usb_write_value)
{
    MENU_SET_VALUE("%s", usb_writes ? "Enabled" : "Off");
}

static struct menu_entry usb_prefs[] = {
    { .name = "USB mode", .select = usb_select_mode, .update = usb_mode_value,
      .help = "PTP, Files, RAW video or Webcam. Stop or unmount first." },
    { .name = "Ask USB mode", .priv = &usb_chooser, .min = 0, .max = 1,
      .select = usb_select_ask, .update = usb_ask_value,
      .help = "Show the mode list on every connection.",
      .help2 = "OFF starts the remembered mode without asking." },
    { .name = "USB card writes", .select = usb_select_writes, .update = usb_write_value,
      .help = "Allow file changes in Files until unmount or disconnect." },
};
