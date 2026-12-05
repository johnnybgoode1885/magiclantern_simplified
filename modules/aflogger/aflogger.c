/* Adapted from Hydrogen aflogger (d822a3484): property-layer telemetry.
 * 5D4 diagnostic backend: bounded raw payloads, no property writes, no
 * allocation or file I/O in PropMgr. Interpret payloads only after capture.
 */
#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <property.h>
#include <fio-ml.h>
#include <string.h>

#define EVENT_COUNT 128
#define PAYLOAD_BYTES 32
struct af_event {
    uint32_t tick, property, length;
    uint8_t data[PAYLOAD_BYTES];
};
static struct af_event events[EVENT_COUNT];
static unsigned int head, tail;
static volatile unsigned int dropped;
static volatile int capturing;
static int enabled;
static FILE *file;
static unsigned int saved;
static int io_error;

static void snapshot(uint32_t property, const void *buf, unsigned int len)
{
    if (!capturing || !buf) return;
    uint32_t flags = cli();
    if (head - tail < EVENT_COUNT)
    {
        struct af_event *event = &events[head % EVENT_COUNT];
        event->tick = (uint32_t)get_us_clock();
        event->property = property;
        event->length = len;
        memset(event->data, 0, PAYLOAD_BYTES);
        memcpy(event->data, buf, MIN(len, PAYLOAD_BYTES));
        head++;
    }
    else dropped++;
    sei(flags);
}

PROP_HANDLER(PROP_HALF_SHUTTER) { snapshot(property, buf, len); }
PROP_HANDLER(PROP_LV_FOCUS_DATA) { snapshot(property, buf, len); }
PROP_HANDLER(PROP_APERTURE) { snapshot(property, buf, len); }
PROP_HANDLER(PROP_LV_LENS_STABILIZE) { snapshot(property, buf, len); }

static void finish(void)
{
    capturing = 0;
    if (file)
    {
        char line[96];
        int size = snprintf(line, sizeof(line), "# saved=%u,dropped=%u,io_error=%d\n",
                            saved, dropped, io_error);
        FIO_WriteFile(file, line, size);
        FIO_CloseFile(file);
        file = 0;
    }
}

static unsigned int poll(unsigned int ctx)
{
    (void)ctx;
    if (enabled && !file)
    {
        char name[64];
        /* Unique per boot tick; never overwrite an earlier capture. */
        snprintf(name, sizeof(name), "ML/LOGS/AF%08X.CSV", (uint32_t)get_us_clock());
        uint32_t existing;
        FIO_CreateDirectory("ML/LOGS");
        if (FIO_GetFileSize(name, &existing) == 0)
        {
            enabled = 0;
            return CBR_RET_CONTINUE;
        }
        file = FIO_CreateFile(name);
        if (!file) { enabled = 0; io_error = 1; return CBR_RET_CONTINUE; }
        const char *header = "tick_us,property,length,copied,payload_hex\n";
        saved = dropped = head = tail = 0;
        io_error = 0;
        if (FIO_WriteFile(file, header, strlen(header)) != (int)strlen(header))
        {
            io_error = 1;
            enabled = 0;
            finish();
            return CBR_RET_CONTINUE;
        }
        capturing = 1;
    }
    if (!enabled) capturing = 0;
    for (int count = 0; file && count < 16; count++)
    {
        struct af_event event;
        uint32_t flags = cli();
        int ready = head != tail;
        if (ready) event = events[tail++ % EVENT_COUNT];
        sei(flags);
        if (!ready) break;
        char line[144];
        unsigned int copied = MIN(event.length, PAYLOAD_BYTES);
        int size = snprintf(line, sizeof(line), "%u,%08X,%u,%u,",
                            event.tick, event.property, event.length, copied);
        for (unsigned int i = 0; i < copied; i++)
            size += snprintf(line + size, sizeof(line) - size, "%02X", event.data[i]);
        line[size++] = '\n';
        if (FIO_WriteFile(file, line, size) != size)
        {
            io_error = 1;
            enabled = 0;
            finish();
            break;
        }
        saved++;
    }
    if (!enabled && file && head == tail) finish();
    return CBR_RET_CONTINUE;
}

static MENU_UPDATE_FUNC(status)
{
    MENU_SET_RINFO("%u / %u lost%s", saved, dropped, io_error ? " ERR" : "");
}
static struct menu_entry menu[] = {{
    .name = "AF event log",
    .priv = &enabled,
    .max = 1,
    .update = status,
    .help = "Save AF/lens property events to ML/LOGS/AF*.CSV.",
    .help2 = "Turn off before removing the card. Raw payloads, not focus distances.",
}};
static unsigned int init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    menu_add("Debug", menu, COUNT(menu));
    return 0;
}
static unsigned int deinit(void)
{
    enabled = capturing = 0;
    /* Finish queued events before closing. */
    while (file && head != tail) poll(0);
    finish();
    menu_remove("Debug", menu, COUNT(menu));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(init)
    MODULE_DEINIT(deinit)
MODULE_INFO_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, poll, 0)
MODULE_CBRS_END()
MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_HALF_SHUTTER)
    MODULE_PROPHANDLER(PROP_LV_FOCUS_DATA)
    MODULE_PROPHANDLER(PROP_APERTURE)
    MODULE_PROPHANDLER(PROP_LV_LENS_STABILIZE)
MODULE_PROPHANDLERS_END()
