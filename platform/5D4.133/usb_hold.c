/** \file
 * Boot with the USB cable in, 5D4 1.3.3.
 *
 * With the cable in at power-on, Canon's ComMgr starts the PC connection
 * (UI lock, PTP responder) long before modules load, so rawusb cannot keep
 * the controls local. Plugging in after boot works. This file makes the
 * first case look like the second: ComMgr's "connect" transition is
 * postponed, then replayed through Canon's own retry message once rawusb
 * has hooked the idle dialog.
 *
 * Everything here is RAM only. Addresses are static traces of 1.3.3.
 */
#include "dryos.h"
#include "state-object.h"
#include "usb_hold.h"

#define RAM_PTR(p) ((uintptr_t)(p) >= 0x4000 && (uintptr_t)(p) < 0x10000000 && !((uintptr_t)(p) & 3))

#define COM_MGR             (*(uint8_t *volatile *)0x6668)
#define COM_USB_STATE(com)  (*(struct state_object *volatile *)((com) + 8))
#define COM_CABLE(com)      (*(const volatile uint32_t *)((com) + 0x6c84))

/* 4 inputs x 3 states. Input 1 in state 0 is comPhysicalConnectUSB. */
#define USB_MATRIX          ((const struct state_transition *)0xfeb5429c)
#define USB_CONNECT         ((state_transition_function_t)0xfe0a420d)
#define USB_INPUTS          4
#define USB_STATES          3

/* Posts ComMgr message 0xa9. Its handler (fe3dc34b) runs the connect
 * transition again if the cable is still in. */
#define COM_RETRY_CONNECT   ((void (*)(void))0xfe3bf577)

/* rawusb replaces the first word of Canon's idle dialog. */
#define IDLE_DIALOG         (*(uint32_t *volatile *)0xb42c)
#define CANON_IDLE_HANDLER  0xfe4f9a1f

/* DryOS task table: limit, tasks now, most at once since power-on. */
#define TASKS_MAX           (*(const volatile int *)0x4750)
#define TASKS_NOW           (*(const volatile int *)0x46e4)
#define TASKS_PEAK          (*(const volatile int *)0x46e8)

#define HOOK_SETTLE_MS      500
#define NO_RAWUSB_MS        8000    /* after ML has started */
#define LIMIT_MS            40000   /* whatever happens, USB comes back */

extern int ml_started;
int magic_is_off(void);

static struct state_transition matrix[USB_INPUTS * USB_STATES];
static int prepared;
static volatile int installed, released, held;
static volatile int installed_ms, held_ms, connect_ms;

static struct state_object *usb_connect(void *com, void *y, void *z, void *w)
{
    if (!released)
    {
        /* Same result as Canon's own "connection prohibited" path. */
        if (!held)
            held_ms = get_ms_clock();
        held = 1;
        return COM_USB_STATE((uint8_t *)com);
    }
    connect_ms = get_ms_clock();
    return USB_CONNECT(com, y, z, w);
}

/* Before Canon's init task. */
void usb_hold_prepare(void)
{
    int found = 0;
    for (int i = 0; i < USB_INPUTS * USB_STATES; i++)
    {
        matrix[i] = USB_MATRIX[i];
        if (matrix[i].state_transition_function == USB_CONNECT)
        {
            matrix[i].state_transition_function = usb_connect;
            found++;
        }
    }
    prepared = found == 1;
}

/* From the task dispatch hook: plain memory accesses only. */
void usb_hold_install(void)
{
    if (!prepared || installed || released)
        return;
    uint8_t *com = COM_MGR;
    if (!RAM_PTR(com))
        return;
    struct state_object *state = COM_USB_STATE(com);
    if (!RAM_PTR(state) || state->state_matrix != USB_MATRIX ||
        state->max_inputs != USB_INPUTS || state->max_states != USB_STATES ||
        state->current_state != 0)
        return;
    state->state_matrix = matrix;
    installed = 1;
}

static int rawusb_hooked(void)
{
    uint32_t *dialog = IDLE_DIALOG;
    return RAM_PTR(dialog) && *dialog != CANON_IDLE_HANDLER && RAM_PTR(*dialog & ~3);
}

static void save_log(const char *why, int release_ms)
{
    static char text[320];
    uint8_t *com = COM_MGR;
    int len = snprintf(text, sizeof(text),
        "USB boot hold\n"
        "prepared %d installed %d (seen %d ms)\n"
        "held %d at %d ms\n"
        "released at %d ms: %s\n"
        "connect ran at %d ms\n"
        "cable %d state %d\n"
        "tasks %d now, %d peak, %d max\n",
        prepared, installed, installed_ms, held, held_ms, release_ms, why, connect_ms,
        RAM_PTR(com) ? (int)COM_CABLE(com) : -1,
        RAM_PTR(com) && RAM_PTR(COM_USB_STATE(com)) ? (int)COM_USB_STATE(com)->current_state : -1,
        TASKS_NOW, TASKS_PEAK, TASKS_MAX);
    FILE *f = FIO_CreateFile("ML/LOGS/USBHOLD.LOG");
    if (!f)
        return;
    FIO_WriteFile(f, text, len);
    FIO_CloseFile(f);
}

void usb_hold_task(void *unused)
{
    int start = get_ms_clock();
    int started_at = 0, hooked_at = 0;
    const char *why;

    while (1)
    {
        int now = get_ms_clock();
        if (installed && !installed_ms)
            installed_ms = now;
        if (ml_started && !started_at)
            started_at = now;
        if (!rawusb_hooked())
            hooked_at = 0;
        else if (!hooked_at)
            hooked_at = now;

        if (magic_is_off()) { why = "ML off"; break; }
        if (started_at && hooked_at && now - hooked_at >= HOOK_SETTLE_MS) { why = "rawusb ready"; break; }
        if (started_at && now - started_at >= NO_RAWUSB_MS)     { why = "no rawusb"; break; }
        if (now - start >= LIMIT_MS)                            { why = "time limit"; break; }
        msleep(50);
    }

    int release_ms = get_ms_clock();
    if (!magic_is_off() && held)
        save_log(why, release_ms);      /* before the connect, in case it crashes */

    released = 1;
    uint8_t *com = COM_MGR;
    if (held && RAM_PTR(com) && COM_CABLE(com) == 1)
        COM_RETRY_CONNECT();

    /* Cable-free boots leave the log of the last cable-in boot alone. */
    if (!magic_is_off() && held)
    {
        msleep(3000);
        save_log(why, release_ms);
    }
}
