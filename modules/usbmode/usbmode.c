#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "property.h"
#include "mem.h"
#include <string.h>

/*
 * Enumeration hook for the 5D4 1.3.3 USB descriptors.
 *
 * GET_DESCRIPTOR does not read the ROM template. It reads pointer/length
 * pairs that SetUSBDescriptor stored in RAM (static trace):
 *   USB3 configuration  0xF970  (getter base 0xF958 + 24, setter type 11)
 *   USB2 configuration  0xF928  (table 0xF914 + 20, setter type 2)
 *   USB2 other config   0xF940  (table 0xF914 + 44, setter type 9)
 * Each pair is {pointer, length}. The other-speed buffer is USB type 7.
 * The active configurations are type 2. The copy keeps whichever type it read.
 *
 * PTP leaves those pairs alone. Mass storage copies the live configuration
 * into RAM and changes the interface class to 08/06/50 (SCSI bulk-only).
 * Auto does that only in playback. The ROM setter cannot be wrapped, so a
 * connect property applies at once and the task then polls for 300 ms.
 * This does not answer bulk-only commands, so a disk will not mount yet.
 */

#define USB3_CFG  0xF970u
#define USB2_CFG  0xF928u
#define USB2_ALT  0xF940u

CONFIG_INT("usbmode.mode", usb_mode, 0);

static uint8_t cfg_usb3[256];
static uint8_t cfg_usb2[256];
static uint8_t cfg_other[256];

struct usb_desc_slot {
    uint32_t addr;
    uint8_t *copy;
    uint32_t saved_ptr;
    uint32_t saved_len;
    int holding;
    int other_speed;
};

static struct usb_desc_slot slots[3];
static volatile int stop_task;
static volatile int task_done;
static volatile int applying;
static volatile int catch_left;
static int auto_disk;

static void poll_auto(void)
{
    if (is_play_mode())
        auto_disk = 1;
    else if (!gui_menu_shown())
        auto_disk = 0;
}

static int want_msc(void)
{
    if (usb_mode <= 0)
        return 0;
    if (usb_mode == 1)
        return 1;
    return auto_disk;
}

static int ptr_range(uint32_t ptr)
{
    if (ptr & 3)
        return 0;
    if (ptr >= 0x1000u && ptr < 0x20000000u)
        return 1;
    if (ptr >= 0x40000000u && ptr < 0x80000000u)
        return 1;
    if (ptr >= 0xFE000000u)
        return 1;
    return 0;
}

static int config_size(uint32_t ptr, uint32_t len, uint32_t *out_n, int other_speed)
{
    const uint8_t *p;
    uint32_t n;
    if (!ptr_range(ptr))
        return 0;
    p = (const uint8_t *)ptr;
    if (p[0] < 9)
        return 0;
    if (p[1] != 2 && !(other_speed && p[1] == 7))
        return 0;
    n = (uint32_t)p[2] | ((uint32_t)p[3] << 8);
    if (n < 9 || n > 240 || p[0] > n)
        return 0;
    if (len && (len < n || len > 512))
        return 0;
    *out_n = n;
    return 1;
}

static int patch_interface(uint8_t *d, uint32_t n)
{
    uint32_t off = 0;
    while (off + 1 < n)
    {
        uint32_t step = d[off];
        if (step < 2 || off + step > n)
            return 0;
        if (d[off + 1] == 4 && step >= 9)
        {
            if (d[off + 5] != 6 && d[off + 5] != 8)
                return 0;
            d[off + 5] = 8;
            d[off + 6] = 6;
            d[off + 7] = 0x50;
            d[off + 8] = 0;
            return 1;
        }
        off += step;
    }
    return 0;
}

static void apply_slot(struct usb_desc_slot *slot, int want)
{
    uint32_t irq;
    uint32_t ptr;
    uint32_t len;
    uint32_t n;

    irq = cli();
    ptr = MEM(slot->addr);
    len = MEM(slot->addr + 4);
    if (want)
    {
        if (ptr == (uint32_t)slot->copy)
        {
            slot->holding = 1;
            sei(irq);
            return;
        }
        if (!config_size(ptr, len, &n, slot->other_speed) || n > sizeof(cfg_usb3))
        {
            sei(irq);
            return;
        }
        memcpy(slot->copy, (const void *)ptr, n);
        if (!patch_interface(slot->copy, n))
        {
            sei(irq);
            return;
        }
        slot->saved_ptr = ptr;
        slot->saved_len = len;
        MEM(slot->addr) = (uint32_t)slot->copy;
        MEM(slot->addr + 4) = n;
        slot->holding = 1;
    }
    else if (ptr == (uint32_t)slot->copy && slot->saved_ptr)
    {
        MEM(slot->addr) = slot->saved_ptr;
        MEM(slot->addr + 4) = slot->saved_len;
        slot->holding = 0;
    }
    else
        slot->holding = 0;
    sei(irq);
}

static int apply_mode(int want)
{
    uint32_t irq;
    int i;

    irq = cli();
    if (applying)
    {
        sei(irq);
        return 0;
    }
    applying = 1;
    /* Once unloading starts, only restore. The copies live in module
     * memory, and a late connect event must not point Canon back at them
     * after the task's final restore. Read under applying, so either this
     * call sees stop_task or the final restore waits for it to finish. */
    if (stop_task)
        want = 0;
    sei(irq);
    for (i = 0; i < 3; i++)
        apply_slot(&slots[i], want);
    irq = cli();
    applying = 0;
    sei(irq);
    return 1;
}

static void usbmode_task(void *unused)
{
    (void)unused;
    while (!stop_task)
    {
        poll_auto();
        int want = want_msc();
        apply_mode(want);
        if (catch_left > 0)
        {
            catch_left--;
            msleep(1);
        }
        else if (want || slots[0].holding || slots[1].holding || slots[2].holding)
            msleep(2);
        else
            msleep(50); /* PTP: nothing to hold or restore */
    }
    while (!apply_mode(0))
        msleep(1);
    task_done = 1;
}

PROP_HANDLER(PROP_USBDEVICE_CONNECT)
{
    (void)property;
    (void)token;
    (void)buf;
    (void)len;
    catch_left = 300;
    apply_mode(want_msc());
}

static MENU_UPDATE_FUNC(usbmode_update)
{
    uint32_t n = 0;
    const char *offer = "USB down";
    if (MEM(USB3_CFG) == (uint32_t)cfg_usb3)
        offer = "offering disk";
    else if (config_size(MEM(USB3_CFG), MEM(USB3_CFG + 4), &n, 0) && n)
        offer = "offering PTP";
    MENU_SET_RINFO("%s", offer);
    if (want_msc())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING,
            "Replug to apply. Disk commands are not answered yet.");
}

static struct menu_entry usbmode_menu[] = {{
    .name = "USB connect",
    .priv = &usb_mode,
    .max = 2,
    .choices = CHOICES("PTP", "Mass storage", "Auto"),
    .update = usbmode_update,
    .help = "PTP: camera tools.\n"
            "Mass storage: tell the computer this is a disk.\n"
            "Auto: disk in playback, PTP while shooting. This menu does not flip it.",
    .help2 = "The computer reads this when the cable enumerates. Unplug and plug.",
}};

static unsigned int usbmode_init(void)
{
    if (!is_camera("5D4", "1.3.3"))
        return 1;
    slots[0].addr = USB3_CFG;
    slots[0].copy = cfg_usb3;
    slots[0].other_speed = 0;
    slots[1].addr = USB2_CFG;
    slots[1].copy = cfg_usb2;
    slots[1].other_speed = 0;
    slots[2].addr = USB2_ALT;
    slots[2].copy = cfg_other;
    slots[2].other_speed = 1;
    stop_task = 0;
    task_done = 0;
    catch_left = 0;
    menu_add("Prefs", usbmode_menu, COUNT(usbmode_menu));
    task_create("usbmode", 0x1c, 0x1000, usbmode_task, 0);
    return 0;
}

static unsigned int usbmode_deinit(void)
{
    int waits = 0;
    stop_task = 1;
    while (!task_done && waits < 50)
    {
        msleep(10);
        waits++;
    }
    if (!task_done)
        return 1;
    menu_remove("Prefs", usbmode_menu, COUNT(usbmode_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(usbmode_init)
    MODULE_DEINIT(usbmode_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(usb_mode)
MODULE_CONFIGS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_USBDEVICE_CONNECT)
MODULE_PROPHANDLERS_END()
