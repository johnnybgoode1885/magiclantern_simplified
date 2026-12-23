enum { DISK_OFF, DISK_PENDING, DISK_RUNNING, DISK_DONE };
static volatile int disk_state, disk_stop;
#ifndef USB_PANEL_FIXTURE
#include "native_disk.h"
static int disk_start(void)
{
    uint32_t task=task_create("usb_disk",0x1d,0x4000,disk_worker,NULL);
    return task && !(task&1);
}
#endif

/* Called after the panel has been restored. Never start disk service
 * in the key callback or select it through a host command. */
static void disk_poll(void)
{
    if (disk_state==DISK_PENDING)
    {
        if (disk_stop || usb_disconnect_pending || !usb_cable_in() || (lv && usb_service!=USB_CAMERA_FS) || RECORDING ||
            ml_shutdown_requested) disk_state=DISK_DONE;
        else if (!usb_painted && !usb_play_attempted && !usb_transaction)
        {
            disk_state=DISK_RUNNING;
            if (!disk_start()) disk_state=DISK_DONE;
        }
    }
    if (disk_state==DISK_DONE)
    {
        uint32_t irq=cli();
        usb_service=USB_PTP;
        disk_stop=0;
        disk_state=DISK_OFF;
        sei(irq);
        if (!ml_shutdown_requested && !usb_disconnect_pending && usb_cable_in())
        {
#ifndef USB_PANEL_FIXTURE
            if (disk_result==9) NotifyBox(6000,"SD remount failed. Restart camera.");
            else if (disk_result) NotifyBox(5000,"USB disk stopped (%d)",disk_result);
            else
#endif
            {
                /* The cable stays connected across a logical eject. Reuse
                 * the startup path to wake playback and route the dials.
                 * A new SET is required before sharing the card again. */
                popup=(struct usb_selector){0};
                /* Without the list, sharing again would undo the eject.
                 * Stay in PTP until the cable is unplugged. */
                if (!usb_chooser) popup.connected=1;
            }
        }
    }
}
