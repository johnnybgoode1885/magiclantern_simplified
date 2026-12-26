#include "dryos.h"
#include "menu.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "property.h"
#include "shoot.h"
#include "tasks.h"
#include "raw.h"
#include "mem.h"
#include "timer.h"
#include "fio-ml.h"
#include "arm-mcr.h"
#include <string.h>
#include "rawprobe.h"
#include "rawusb.h"
#include "../usbraw4/wide_crc.h"
#ifdef USB_COMBINED
#include "config.h"
#include "lens.h"
#include "bmp.h"
#include "../usbplus/service.h"
extern int display_is_on(void);
extern void redraw(void);
static int files_ready;
static void usb_poll_ui(void);
static void usb_service_tick(void);
static int usb_stream_active(void);
static void usb_stream_release(void);
static void usb_scratch_release(void);
static unsigned usb_scratch_size;
static volatile int usb_disconnect_pending;
static int usb_extended_busy(void);
static int usb_ptp_active(void);
static int usb_debug_busy(void);
#endif

#define RAWUSB_OPCODE 0xa1e9
#define RAWUSB_CAPABILITIES 0x5241570f
#define RAWUSB_DOWNLOAD 0x52415710
#define RAWUSB_TRACE_STATUS 0x52415722
#define RAWUSB_USB_STATUS 0x52415723
/* Recorded MLV files, which Canon's own PTP object list does not show. */
#define RAWUSB_MLV_LIST 0x52415730
#define RAWUSB_GEOMETRY 0x52415731     /* read-only EDMAC geometry snapshot */
#define RAWUSB_CH8_FRAME 0x52415732     /* one EDMAC 8 Bayer buffer, sent as is */
/* Read-only download of research logs from ML/LOGS (crop_log/crop_exp):
 * page = 0x4C000000 | kind << 16 | number. Kinds: 1 CRnnn.LOG, 2 CXnnn.LOG,
 * 3 CXnnnA.RAW, 4 CXnnnB.RAW, 5 CRnnn.MIO, 6 RBbbM.LOG, 7 RBbbM.DAT
 * (number = block * 4 + mode, mode 0 K, 1 F, 2 O), 8 TPnnn.LOG,
 * 9 TPnnnA.BIN, 10 TPnnnB.BIN (crop_exp test pack). */
#define RAWUSB_LOGFILE 0x4C000000
#define RAWUSB_MLV_CHUNK 0x46000000         /* | file index << 16 | 1 MiB chunk */
#define RAWUSB_MLV_CHUNK_BYTES (1024 * 1024)
#define RAWUSB_MLV_MAX_FILES 255
#define CANON_PTP_SET_UI_LOCK 0x911b
#define CANON_PC_CONNECT_START 0x10000078
#define CANON_PC_CONNECT_NOTIFY 0x1000013c
#define CANON_USB_UI_LOCK (UILOCK_REQUEST | 0x5f)

/* Canon's pRequestChange entry for 5D IV 1.3.3. */
static void (*const canon_request_property)(unsigned, const void *, size_t) =
    (void (*)(unsigned, const void *, size_t))0xfe4a5263;
#define RAWUSB_UPDATE_LIMIT (2 * 1024 * 1024)
#define RAWUSB_FILE_LIMIT (512 * 1024)

#include "../ptp_5d4.h"
extern uint32_t raw_5d4_write_ticks(void);
extern uint32_t raw_5d4_write_mem1_wr2(void);
extern uint32_t raw_5d4_write_edmac8(void);
extern void (*volatile pre_isr_hook)(uint32_t);
extern const volatile uint32_t isr_table_handler[];

/* Channel IRQ mapping from Canon's table at 0xfeb82614. */
enum { edmac1_irq = 0x171, edmac8_irq = 0xb1, edmac14_irq = 0x111, edmac22_irq = 0x1 };
static volatile uint32_t edmac1_irq_count;
static volatile uint32_t edmac14_irq_count;
static volatile uint32_t edmac22_irq_count;
static volatile uint32_t edmac8_irq_count;
static volatile uint32_t edmac8_irq_tick;
static volatile uint32_t edmac8_irq_status;
static int edmac8_irq_observed;

static void sample_edmac8_irq(uint32_t irq)
{
    if (irq == edmac8_irq)
    {
        edmac8_irq_tick = GET_DIGIC_TIMER();
        edmac8_irq_status = *(const volatile uint32_t *)0xd0026430;
        edmac8_irq_count++;
    }
    else if (irq == edmac1_irq)
        edmac1_irq_count++;
    else if (irq == edmac14_irq)
        edmac14_irq_count++;
    else if (irq == edmac22_irq)
        edmac22_irq_count++;
}

static void stop_edmac8_irq_probe(void)
{
    uint32_t irq = cli();
    if (pre_isr_hook == sample_edmac8_irq)
        pre_isr_hook = NULL;
    sei(irq);
}

static int registered;
static int module_update_in_progress;
static void *rawprobe_module;
static void (*rawprobe_run_active)(uint32_t result[4]) = rawprobe_measure;
static int (*rawprobe_can_unload)(void);
static void (*rawprobe_poll)(void);
static int rawprobe_running;
static volatile int rawusb_stopping;
static int register_rawusb(void);
static void enable_usb_local_controls(void);
static volatile int usb_transition_active;
enum usb_trace_state {
    USB_TRACE_IDLE, USB_TRACE_WAITING, USB_TRACE_ARMED, USB_TRACE_NO_LIVE_VIEW,
    USB_TRACE_NO_MEMORY, USB_TRACE_IN_RAM, USB_TRACE_SAVED, USB_TRACE_CARD_ERROR,
};
static volatile enum usb_trace_state usb_trace_state;
static uint8_t *usb_trace_data;
static unsigned int usb_trace_size;
static volatile int usb_trace_downloading;
static volatile uint32_t usb_connect_value;
static volatile uint32_t usb_connect_tick;
static volatile uint32_t usb_lv_action;
static volatile uint32_t usb_lv_tick;
static volatile uint32_t usb_bridge_tick;
static volatile uint32_t usb_bridge_seen;
static volatile uint32_t usb_icu_lock_value;
static volatile uint32_t usb_icu_lock_tick;
static volatile uint32_t usb_icu_current;
static volatile uint32_t usb_icu_lock_generation;
static uint32_t usb_icu_handled_generation;
static volatile uint32_t usb_icu_unlock_requests;

typedef int (*canon_dialog_handler)(void *, uint32_t, void *, uint32_t);
struct canon_idle_dialog {
    canon_dialog_handler callback;
};
/* fe4fef66 stores the idle dialog at 0xb428 + 4. fe64f728 calls its first word. */
static struct canon_idle_dialog *volatile *const idle_dialog =
    (struct canon_idle_dialog *volatile *)0xb42c;
static const canon_dialog_handler canon_idle_handler = (canon_dialog_handler)0xfe4f9a1f;
static const canon_ptp_handler canon_set_ui_lock = (canon_ptp_handler)0xfe2caa3f;

/* Boot with the cable already in: the hooks go in as on any other boot. A
 * version that stayed passive until the cable was pulled still crashed, and it
 * let Canon's UI lock through. The boot is only logged here. */
#define CANON_PROP_PHYSICAL_CONNECT 0x80030016 /* 0 = disconnected (fe75039e) */
/* Set by Canon's USB task on tcVBUS_ASSERTED (fe35301e), cleared on
 * tcVBUS_NEGATED (fe353406). */
static const volatile uint32_t *const canon_vbus = (const volatile uint32_t *)0x9878;
static int usb_boot_cable;
static volatile uint32_t usb_physical_connect = UINT32_MAX;
static volatile uint32_t usb_device_connect = UINT32_MAX;
static uint32_t usb_boot_start_ms;
#ifdef USB_COMBINED
static volatile uint32_t usb_first_paint_ms;
#endif

static volatile uint32_t usb_pc_start_skips, usb_pc_notify_skips, usb_lock_skips;
static int usb_lock_hook_installed;

static int keep_local_gui(void *context, uint32_t event, void *object, uint32_t arg)
{
    if (event == CANON_PC_CONNECT_START)
    {
        usb_pc_start_skips++;
        return 0;
    }
    if (event == CANON_PC_CONNECT_NOTIFY)
    {
        usb_pc_notify_skips++;
        return 0;
    }
    return canon_idle_handler(context, event, object, arg);
}

static int keep_local_ptp_ui(void *unused, struct ptp_context *context, uint32_t opcode,
                             uint32_t session, uint32_t transaction, uint32_t param,
                             uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    if (!context || !context->send_resp)
        return 1;
    struct ptp_msg response = {
        .id = PTP_RC_OK,
        .session = session,
        .transaction = transaction,
    };
    usb_lock_skips++;
    return context->send_resp(context->handle, &response);
}

static int restore_ptp_ui_lock(void)
{
    if (!usb_lock_hook_installed)
        return 1;
    canon_ptp_handler handler = NULL;
    if (ptp_5d4_find_operation(CANON_PTP_SET_UI_LOCK, &handler) != 0)
        return 0;
    if (handler == keep_local_ptp_ui &&
        ptp_5d4_add_operation(CANON_PTP_SET_UI_LOCK, canon_set_ui_lock, 0) != 19)
        return 0;
    usb_lock_hook_installed = 0;
    return 1;
}

static int set_local_gui_hook(int enable)
{
    uint32_t irq = cli();
    struct canon_idle_dialog *dialog = *idle_dialog;
    int ok = IS_ML_PTR(dialog) && !((uintptr_t)dialog & 3) &&
             (dialog->callback == canon_idle_handler || dialog->callback == keep_local_gui);
    if (ok && dialog->callback != (enable ? keep_local_gui : canon_idle_handler))
        dialog->callback = enable ? keep_local_gui : canon_idle_handler;
    sei(irq);
    return ok;
}

PROP_HANDLER(CANON_PROP_PHYSICAL_CONNECT)
{
    if (len >= 1 && len <= 4)
    {
        uint32_t value = 0;
        memcpy(&value, buf, len);
        usb_physical_connect = value;
#ifdef USB_COMBINED
        if (!value) usb_disconnect_pending = 1;
#endif
    }
}

PROP_HANDLER(PROP_USBDEVICE_CONNECT)
{
    if (len)
        usb_device_connect = *(const uint8_t *)buf;
    if (usb_transition_active && len)
    {
        usb_connect_value = *(const uint8_t *)buf;
        usb_connect_tick = GET_DIGIC_TIMER();
    }
}

PROP_HANDLER(PROP_LV_ACTION)
{
    if (usb_transition_active && len)
    {
        usb_lv_action = *(const uint8_t *)buf;
        usb_lv_tick = GET_DIGIC_TIMER();
    }
}

PROP_HANDLER(PROP_ICU_UILOCK)
{
    if (len != sizeof(uint32_t))
        return;

    uint32_t value;
    memcpy(&value, buf, sizeof(value));
    uint32_t previous = usb_icu_current;
    usb_icu_current = value;
    if (value == CANON_USB_UI_LOCK && previous != value)
        usb_icu_lock_generation++;

    if (usb_trace_state == USB_TRACE_ARMED)
    {
        usb_icu_lock_value = value;
        usb_icu_lock_tick = GET_DIGIC_TIMER();
    }
}

static unsigned int release_usb_ui_lock(unsigned int unused)
{
    if (rawusb_stopping)
        return 0;

#ifdef USB_COMBINED
    usb_poll_ui();
#endif
    uint32_t generation = usb_icu_lock_generation;
    if (generation == usb_icu_handled_generation)
        return 0;
    usb_icu_handled_generation = generation;
    if (usb_icu_current == CANON_USB_UI_LOCK)
    {
        /* Same property and value as Canon's USB unlock at fe4229c2. */
        const uint32_t unlock = UILOCK_REQUEST | UILOCK_NONE;
        usb_icu_unlock_requests++;
        canon_request_property(PROP_ICU_UILOCK, &unlock, sizeof(unlock));
    }
    return 0;
}
static uint32_t saved_status[5];
static uint32_t saved_detail[5];
static uint32_t saved_mode[5];
static int snapshot_pending;
static int raw_probe_running;
static volatile int raw_probe_active;
static volatile unsigned int raw_probe_frames;
static volatile unsigned int raw_probe_buffer_changes;
static void *raw_probe_last_buffer;
static unsigned int raw_probe_last_write;
static unsigned int raw_probe_min_lag;
static unsigned int raw_probe_max_lag;
static unsigned int raw_probe_lag_samples;
static unsigned int raw_probe_param_matches;
static unsigned int raw_probe_slot_mask;
static unsigned int raw_probe_min_period;
static unsigned int raw_probe_max_period;
static unsigned int raw_probe_previous_tick;
static uintptr_t raw_probe_param_address;

static struct raw_probe_sample
{
    uintptr_t buffer;
    uintptr_t destination;
    uintptr_t slot0;
    uintptr_t capture_mem1;
    uintptr_t capture_control;
    uintptr_t bayer_control;
    uintptr_t bayer_mem1;
    uintptr_t mem1_wr2;
    uintptr_t completion_wr2;
    uintptr_t evf_mem1_request;
    uint32_t wr2_shadow;
    uint32_t wr2_shadow_geometry;
    uint32_t edmac_match[2];
    uint32_t edmac8_live;
    uint32_t edmac8_state;
    uint32_t edmac8_shadow[4];
    uint32_t completion_edmac8;
    uint32_t routed_addr[3];
    uint32_t routed_geometry[3];
    uint32_t raw_fingerprint;
    uint32_t irq_handler;
    uint32_t irq_context;
    uint32_t irq_count;
    uint32_t irq_tick;
    uint32_t irq_status;
    uint32_t irq_ch1_count;
    uint32_t irq_ch14_count;
    uint32_t irq_ch22_count;
    uint32_t ch8_callback;
    uint32_t ch8_callback_context;
    int irq_observed;
    int fingerprint_valid;
    int raw_width;
    int raw_height;
    int raw_bpp;
    unsigned int capture_control_valid;
    unsigned int slot_count;
    unsigned int evf_tick;
    unsigned int write;
    unsigned int write_tick;
    unsigned int write_valid;
} raw_probe_trace[128];
static volatile unsigned int raw_probe_trace_count;

static int raw_probe_control_valid(uintptr_t control)
{
    return control >= 0x4000 && control < 0x1ffffeec && !(control & 3);
}

static void sample_edmac_matches(struct raw_probe_sample *sample)
{
    /* Canon's 5D IV 1.3.3 EDMAC table contains 50 (base, flags) pairs. */
    const uint32_t (*channels)[2] = (const void *)0xfeb82484;
    uint32_t raw_address = sample->buffer & 0x3fffffff;

    for (unsigned int i = 0; i < 50; i++)
    {
        uint32_t address = shamem_read(channels[i][0] + 8) & 0x3fffffff;
        if (address == raw_address)
            sample->edmac_match[i / 32] |= 1u << (i % 32);
    }
}

static void sample_raw_fingerprint(struct raw_probe_sample *sample)
{
    sample->fingerprint_valid = sample->write_valid &&
        rawprobe_fingerprint(sample->buffer, sample->raw_width, sample->raw_height,
                             sample->raw_bpp, sample->edmac8_shadow[0], sample->edmac8_shadow[2],
                             sample->edmac8_state, sample->write, &sample->raw_fingerprint);
}

static unsigned int sample_raw_frame(unsigned int unused)
{
    if (!raw_probe_active || !lv || !raw_lv_is_enabled())
        return 0;

    unsigned int evf_tick = GET_DIGIC_TIMER();
    void *buffer = lv_raw_get_buffer();
    if (buffer)
    {
        if (raw_probe_last_buffer && buffer != raw_probe_last_buffer)
            raw_probe_buffer_changes++;
        raw_probe_last_buffer = buffer;
        raw_probe_frames++;

        /* fe14a394 copies the EVF Mem1 request here and to 0x4763c.
         * This is a firmware parameter, not the hardware writer address. */
        uintptr_t param_address = *(const volatile uint32_t *)0x476d8;
        raw_probe_param_address = param_address;
        if (param_address && CACHEABLE((void *)param_address) == CACHEABLE(buffer))
            raw_probe_param_matches++;

        struct raw_probe_sample sample = {
            .buffer = (uintptr_t)buffer,
            .destination = param_address,
            /* Canon's MEM1[WR2] diagnostic at fe34fcba reads this register. */
            .mem1_wr2 = *(const volatile uint32_t *)0xd0004208,
            .wr2_shadow = shamem_read(0xd0004208),
            .wr2_shadow_geometry = shamem_read(0xd0004210),
            .evf_mem1_request = *(const volatile uint32_t *)0x4763c,
            .evf_tick = evf_tick,
            .edmac8_live = *(const volatile uint32_t *)0xd0026408,
            .edmac8_state = *(const volatile uint32_t *)0xd0026400,
            .raw_width = lv_raw_get_width(),
            .raw_height = lv_raw_get_height(),
            .raw_bpp = lv_raw_get_bits_per_pixel(),
        };
        for (unsigned int i = 0; i < COUNT(sample.edmac8_shadow); i++)
            sample.edmac8_shadow[i] = shamem_read(0xd0026408 + 4 * i);
        sample_edmac_matches(&sample);
        static const uint32_t routed_channels[] = {0xd0004100, 0xd0030300, 0xd0058000};
        for (unsigned int i = 0; i < COUNT(routed_channels); i++)
        {
            sample.routed_addr[i] = shamem_read(routed_channels[i] + 8);
            sample.routed_geometry[i] = shamem_read(routed_channels[i] + 0x10);
        }
        /* fe2452e0 saves the last LvCapture control block at 0x18c30.
         * Canon's dump labels the word at +0x110 pMem1WrAddress. */
        sample.capture_control = *(const volatile uint32_t *)0x18c30;
        uintptr_t capture = (uintptr_t)CACHEABLE((void *)sample.capture_control);
        sample.capture_control_valid = raw_probe_control_valid(capture);
        if (sample.capture_control_valid)
            sample.capture_mem1 = *(const volatile uint32_t *)(sample.capture_control + 0x110);

        /* BayerRawPath keeps its op-4 control buffer in state +0x20. */
        sample.bayer_control = *(const volatile uint32_t *)0x13620;
        uintptr_t bayer = (uintptr_t)CACHEABLE((void *)sample.bayer_control);
        if (sample.bayer_control == sample.capture_control)
            sample.bayer_mem1 = sample.capture_mem1;
        else if (raw_probe_control_valid(bayer))
            sample.bayer_mem1 = *(const volatile uint32_t *)(sample.bayer_control + 0x110);
        uintptr_t store = *(const volatile uint32_t *)0xbbd8;
        if (store >= 0x4000 && store < 0x1fffff00 && !(store & 3))
        {
            unsigned int count = *(const volatile uint32_t *)(store + 0xfc);
            const volatile uint32_t *slots = (void *)(store + 40);
            sample.slot_count = count;
            if (count && count <= 5)
                sample.slot0 = slots[0];
            for (unsigned int i = 0; count <= 5 && i < count; i++)
                if (CACHEABLE((void *)(uintptr_t)slots[i]) == CACHEABLE(buffer))
                    raw_probe_slot_mask |= 1u << i;
        }

        unsigned int write = raw_5d4_write_completions();
        sample.write = write;
        if (write != raw_probe_last_write)
        {
            unsigned int tick = raw_5d4_write_ticks();
            uint32_t completion_wr2 = raw_5d4_write_mem1_wr2();
            uint32_t completion_edmac8 = raw_5d4_write_edmac8();
            unsigned int lag = (evf_tick - tick) & (DIGIC_TIMER_MAX - 1);
            if (write == raw_5d4_write_completions() && lag < DIGIC_TIMER_MAX / 2)
            {
                sample.write_tick = tick;
                sample.write_valid = 1;
                sample.completion_wr2 = completion_wr2;
                sample.completion_edmac8 = completion_edmac8;
                if (raw_probe_lag_samples && write - raw_probe_last_write == 1)
                {
                    unsigned int period = (tick - raw_probe_previous_tick) & (DIGIC_TIMER_MAX - 1);
                    raw_probe_min_period = MIN(raw_probe_min_period, period);
                    raw_probe_max_period = MAX(raw_probe_max_period, period);
                }
                raw_probe_previous_tick = tick;
                raw_probe_last_write = write;
                raw_probe_min_lag = MIN(raw_probe_min_lag, lag);
                raw_probe_max_lag = MAX(raw_probe_max_lag, lag);
                raw_probe_lag_samples++;
            }
        }
        sample_raw_fingerprint(&sample);
        uint32_t irq = cli();
        sample.irq_handler = isr_table_handler[2 * edmac8_irq];
        sample.irq_context = isr_table_handler[2 * edmac8_irq + 1];
        sample.irq_observed = edmac8_irq_observed && pre_isr_hook == sample_edmac8_irq;
        sample.irq_count = edmac8_irq_count;
        sample.irq_tick = edmac8_irq_tick;
        sample.irq_status = edmac8_irq_status;
        sample.irq_ch1_count = edmac1_irq_count;
        sample.irq_ch14_count = edmac14_irq_count;
        sample.irq_ch22_count = edmac22_irq_count;
        /* fe14904a dispatches through callback/context at 0x3f064 + 8 * channel. */
        sample.ch8_callback = *(const volatile uint32_t *)0x3f0a4;
        sample.ch8_callback_context = *(const volatile uint32_t *)0x3f0a8;
        sei(irq);
        unsigned int index = raw_probe_trace_count;
        if (index < COUNT(raw_probe_trace))
        {
            raw_probe_trace[index] = sample;
            raw_probe_trace_count = index + 1;
        }
    }
    return 0;
}

static int save_raw_probe_trace(void)
{
    const char header[] = "frame,raw_address,dest_address,slot0_address,slot_count,"
                          "evf_tick,write_count,write_tick,write_valid,capture_mem1_address,"
                          "capture_control,capture_control_valid,bayer_control,bayer_mem1_address,mem1_wr2,"
                          "completion_wr2,evf_mem1_request,wr2_shadow,wr2_shadow_geometry,"
                          "edmac_match_0_31,edmac_match_32_49,edmac8_live,edmac8_state,"
                          "edmac8_shadow_addr,edmac8_shadow_0c,edmac8_shadow_10,edmac8_shadow_14,"
                          "completion_edmac8,raw_width,raw_height,raw_bpp,"
                          "ch1_addr,ch1_geometry,ch14_addr,ch14_geometry,ch22_addr,ch22_geometry,"
                          "raw_fingerprint,fingerprint_valid,"
                          "irq_b1_handler,irq_b1_context,irq_probe_active,irq_b1_count,irq_b1_tick,irq_b1_status,"
                          "irq_ch1_count,irq_ch14_count,irq_ch22_count,ch8_callback,ch8_callback_context\n";
    unsigned int count = raw_probe_trace_count;
    if (!count)
        return 0;

    enum { line_capacity = 608 };
    char *csv = fio_malloc(sizeof(header) + count * line_capacity);
    if (!csv)
        return 0;

    unsigned int used = sizeof(header) - 1;
    memcpy(csv, header, used);
    for (unsigned int i = 0; i < count; i++)
    {
        const struct raw_probe_sample *sample = &raw_probe_trace[i];
        /* Canon's formatter supports %d and %x, but prints %u as a literal u. */
        int length = snprintf(csv + used, line_capacity,
                              "%d,0x%08x,0x%08x,0x%08x,%d,%d,%d,%d,%d,0x%08x,0x%08x,%d,"
                              "0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,"
                              "0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,%d,%d,%d,"
                              "0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,0x%08x,%d,"
                              "0x%08x,0x%08x,%d,%d,%d,0x%08x,%d,%d,%d,0x%08x,0x%08x\n",
                              (int)i + 1, (unsigned int)sample->buffer,
                              (unsigned int)sample->destination, (unsigned int)sample->slot0,
                              (int)sample->slot_count, (int)sample->evf_tick, (int)sample->write,
                              (int)sample->write_tick, (int)sample->write_valid,
                              (unsigned int)sample->capture_mem1,
                              (unsigned int)sample->capture_control, (int)sample->capture_control_valid,
                              (unsigned int)sample->bayer_control, (unsigned int)sample->bayer_mem1,
                              (unsigned int)sample->mem1_wr2, (unsigned int)sample->completion_wr2,
                              (unsigned int)sample->evf_mem1_request,
                              sample->wr2_shadow, sample->wr2_shadow_geometry,
                              sample->edmac_match[0], sample->edmac_match[1],
                              sample->edmac8_live, sample->edmac8_state,
                              sample->edmac8_shadow[0], sample->edmac8_shadow[1],
                              sample->edmac8_shadow[2], sample->edmac8_shadow[3],
                              sample->completion_edmac8, sample->raw_width,
                              sample->raw_height, sample->raw_bpp,
                              sample->routed_addr[0], sample->routed_geometry[0],
                              sample->routed_addr[1], sample->routed_geometry[1],
                              sample->routed_addr[2], sample->routed_geometry[2],
                              sample->raw_fingerprint, sample->fingerprint_valid,
                              sample->irq_handler, sample->irq_context, sample->irq_observed,
                              (int)sample->irq_count, (int)sample->irq_tick, sample->irq_status,
                              (int)sample->irq_ch1_count, (int)sample->irq_ch14_count,
                              (int)sample->irq_ch22_count, sample->ch8_callback, sample->ch8_callback_context);
        if (length <= 0 || length >= line_capacity)
        {
            fio_free(csv);
            return 0;
        }
        used += length;
    }

    FILE *file = FIO_CreateFile("ML/LOGS/RAWTRACE.CSV");
    int ok = 0;
    if (file)
    {
        ok = FIO_WriteFile(file, csv, used) == (int)used;
        FIO_CloseFile(file);
    }
    fio_free(csv);
    return ok;
}

static struct edmac8_poll_sample
{
    uint32_t tick;
    uint32_t state;
    uint32_t live;
    uint32_t shadow;
    uint32_t staged;
    unsigned int writes;
    uint32_t active_channels[2];
    unsigned int channel_scan;
} edmac8_poll_trace[768];

enum { edmac8_sample_period = 500, edmac8_window_samples = 256,
       edmac8_window_gap = 250000 };
static volatile unsigned int edmac8_poll_count;
static volatile int edmac8_poll_active;
static volatile int edmac8_timer_error;

static void edmac8_timer_overrun(int expiry, void *priv)
{
    edmac8_timer_error = 1;
    edmac8_poll_active = 0;
}

static void edmac8_timer_sample(int expiry, void *priv)
{
    if (!edmac8_poll_active)
        return;

    unsigned int count = edmac8_poll_count;
    struct edmac8_poll_sample sample = {
        .tick = GET_DIGIC_TIMER(),
        .state = *(const volatile uint32_t *)0xd0026400,
        .live = *(const volatile uint32_t *)0xd0026408,
        .shadow = shamem_read(0xd0026408),
        .staged = *(const volatile uint32_t *)0x4763c,
        .writes = raw_5d4_write_completions(),
    };
    /* Scan on every eighth tick to compare active channels in both phases. */
    if ((count & 7) == 0)
    {
        const uint32_t (*channels)[2] = (const void *)0xfeb82484;
        sample.channel_scan = 1;
        for (unsigned int i = 0; i < 50; i++)
        {
            uint32_t state = *(const volatile uint32_t *)(uintptr_t)channels[i][0];
            if (state & 8)
                sample.active_channels[i / 32] |= 1u << (i % 32);
        }
    }
    edmac8_poll_trace[count] = sample;
    edmac8_poll_count = ++count;
    if (count == COUNT(edmac8_poll_trace) || !lv)
    {
        edmac8_poll_active = 0;
        return;
    }

    /* Successful scheduling returns an even timer handle. */
    int delay = count % edmac8_window_samples ? edmac8_sample_period : edmac8_window_gap;
    /* FE32F5AC and FE32F5C4 call overrun synchronously for 0x15. */
    int status = SetHPTimerNextTick(expiry, delay, edmac8_timer_sample,
                                   edmac8_timer_overrun, NULL);
    if ((status & 1) && status != 0x15)
        edmac8_timer_overrun(expiry, priv);
}

static int save_edmac8_poll_trace(unsigned int count)
{
    const char header[] = "tick,state,live_address,shadow_address,write_count,staged_address,window,"
                          "channel_scan,active_0_31,active_32_49\n";
    enum { line_capacity = 112 };
    if (!count)
        return 0;

    char *csv = fio_malloc(sizeof(header) + count * line_capacity);
    if (!csv)
        return 0;

    unsigned int used = sizeof(header) - 1;
    memcpy(csv, header, used);
    for (unsigned int i = 0; i < count; i++)
    {
        const struct edmac8_poll_sample *sample = &edmac8_poll_trace[i];
        int length = snprintf(csv + used, line_capacity,
                              "%d,0x%08x,0x%08x,0x%08x,%d,0x%08x,%d,%d,0x%08x,0x%08x\n",
                              (int)sample->tick, sample->state, sample->live,
                              sample->shadow, (int)sample->writes, sample->staged,
                              (int)(i / edmac8_window_samples) + 1, (int)sample->channel_scan,
                              sample->active_channels[0], sample->active_channels[1]);
        if (length <= 0 || length >= line_capacity)
        {
            fio_free(csv);
            return 0;
        }
        used += length;
    }

    FILE *file = FIO_CreateFile("ML/LOGS/RAWEDMAC.CSV");
    int ok = 0;
    if (file)
    {
        ok = FIO_WriteFile(file, csv, used) == (int)used;
        FIO_CloseFile(file);
    }
    fio_free(csv);
    return ok;
}

static void test_raw_buffer_rotation(void)
{
    uint32_t irq = cli();
    if (raw_probe_running || RECORDING
#ifdef USB_COMBINED
        || usb_debug_busy()
#endif
        )
    {
        sei(irq);
        return;
    }
    raw_probe_running = 1;
    sei(irq);
    NotifyBox(3000, "Close ML menu and return to RAW movie Live View");
    for (int i = 0; i < 100; i++)
    {
        msleep(100);
        if (gui_menu_shown() || !lv || !is_movie_mode() || !raw_lv_is_enabled())
            continue;

        raw_probe_frames = 0;
        raw_probe_trace_count = 0;
        raw_probe_buffer_changes = 0;
        raw_probe_last_buffer = NULL;
        unsigned int start = raw_5d4_write_completions();
        raw_probe_last_write = start;
        raw_probe_min_lag = DIGIC_TIMER_MAX;
        raw_probe_max_lag = 0;
        raw_probe_lag_samples = 0;
        raw_probe_param_matches = 0;
        raw_probe_param_address = 0;
        raw_probe_slot_mask = 0;
        raw_probe_min_period = DIGIC_TIMER_MAX;
        raw_probe_max_period = 0;
        edmac8_poll_count = 0;
        edmac8_timer_error = 0;
        edmac8_poll_active = 1;
        uint32_t irq = cli();
        edmac1_irq_count = 0;
        edmac14_irq_count = 0;
        edmac22_irq_count = 0;
        edmac8_irq_count = 0;
        edmac8_irq_tick = 0;
        edmac8_irq_status = 0;
        edmac8_irq_observed = !pre_isr_hook;
        if (edmac8_irq_observed)
            pre_isr_hook = sample_edmac8_irq;
        sei(irq);
        raw_probe_active = 1;
        /* The first window covers the end of the observed startup interval.
         * Later windows cover steady state if the transition shifts. */
        /* FE32F560 already dispatched the callback on 0x15. */
        int timer_status = SetHPTimerAfterNow(300000, edmac8_timer_sample,
                                              edmac8_timer_overrun, NULL);
        if ((timer_status & 1) && timer_status != 0x15)
            edmac8_timer_overrun(0, NULL);
        msleep(2000);
        if (edmac8_poll_active)
            edmac8_timer_overrun(0, NULL);
        raw_probe_active = 0;
        stop_edmac8_irq_probe();
        unsigned int writes = raw_5d4_write_completions() - start;
        int saved = save_raw_probe_trace();
        int poll_saved = save_edmac8_poll_trace(edmac8_poll_count);
        NotifyBox(12000, "EVF %d W %d Chg %d\nLag %d-%d us\nPeriod %d-%d us\nDest %x Match %d Slot %x\nRAWTRACE %s, RAWEDMAC %s",
                  (int)raw_probe_frames, (int)writes,
                  (int)raw_probe_buffer_changes, raw_probe_lag_samples ? (int)raw_probe_min_lag : 0,
                  (int)raw_probe_max_lag,
                  raw_probe_max_period ? (int)raw_probe_min_period : 0,
                  (int)raw_probe_max_period, (unsigned int)raw_probe_param_address,
                  (int)raw_probe_param_matches, raw_probe_slot_mask, saved ? "saved" : "unavailable",
                  poll_saved ? (edmac8_timer_error ? "partial" : "saved") : "unavailable");
        raw_probe_running = 0;
        return;
    }
    raw_probe_running = 0;
    NotifyBox(5000, "RAW buffer test needs movie Live View with RAW enabled");
}

extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_sync(int channel, void *dst, void *src, unsigned int size);

static void run_raw_dma(unsigned int size)
{
    enum { guard = 64 };
    uint8_t *source_allocation = fio_malloc(size + 3 * guard);
    uint8_t *dest_allocation = fio_malloc(size + 3 * guard);
    if (!source_allocation || !dest_allocation)
    {
        if (source_allocation) fio_free(source_allocation);
        if (dest_allocation) fio_free(dest_allocation);
        NotifyBox(5000, "RAW DMA scratch allocation failed");
        return;
    }

    uint8_t *src = UNCACHEABLE((void *)(((uintptr_t)source_allocation + guard - 1) & ~(uintptr_t)(guard - 1)));
    uint8_t *dst = UNCACHEABLE((void *)(((uintptr_t)dest_allocation + guard - 1) & ~(uintptr_t)(guard - 1)));
    memset(src, 0xa5, size + 2 * guard);
    memset(dst, 0x5a, size + 2 * guard);
    for (unsigned int i = 0; i < size; i++)
        src[guard + i] = (i ^ (i >> 8) ^ (i >> 16)) & 255;

    int channel = -1;
    if (hpcopy_reserve(&channel))
    {
        fio_free(source_allocation);
        fio_free(dest_allocation);
        NotifyBox(5000, "RAW DMA channel unavailable");
        return;
    }
    uint64_t start = get_us_clock();
    int result = xdmac_copy_sync(channel, dst + guard, src + guard, size);
    int elapsed = get_us_clock() - start;
    int release_result = hpcopy_release(channel);

    int valid = 1;
    for (unsigned int i = 0; i < guard; i++)
        if (src[i] != 0xa5 || src[guard + size + i] != 0xa5 ||
            dst[i] != 0x5a || dst[guard + size + i] != 0x5a)
            valid = 0;
    for (unsigned int i = 0; valid && i < size; i++)
        if (src[guard + i] != ((i ^ (i >> 8) ^ (i >> 16)) & 255) ||
            dst[guard + i] != src[guard + i])
            valid = 0;

    fio_free(source_allocation);
    fio_free(dest_allocation);
    if (result || release_result)
        NotifyBox(7000, "RAW DMA error %d, release %d", result, release_result);
    else if (!valid)
        NotifyBox(7000, "RAW DMA data check failed");
    else
        NotifyBox(7000, "RAW DMA passed, %d MiB in %d us", (int)(size >> 20), elapsed);
}

static void test_raw_dma(unsigned int size)
{
    uint32_t irq = cli();
    if (raw_probe_running || RECORDING
#ifdef USB_COMBINED
        || usb_debug_busy()
#endif
        )
    {
        sei(irq);
        NotifyBox(2000, "Stop USB or RAW activity first");
        return;
    }
    raw_probe_running = 1;
    sei(irq);
    run_raw_dma(size);
    raw_probe_running = 0;
}

static void test_raw_dma_small(void)
{
    test_raw_dma(1 << 20);
}

static void test_raw_dma_frame(void)
{
    test_raw_dma(16 << 20);
}

static void collect_status(uint32_t status[5])
{
    const int live = !!lv;
    const int raw = live && raw_lv_is_enabled();
    status[0] = 1;
    status[1] = live | (!!is_movie_mode() << 1) | (raw << 2);
    status[2] = status[3] = status[4] = 0;
    if (raw && lv_raw_get_buffer())
    {
        status[1] |= 8;
        status[2] = lv_raw_get_width();
        status[3] = lv_raw_get_height();
        status[4] = lv_raw_get_bits_per_pixel();
    }
}

static void save_status(const uint32_t status[5])
{
    const uint32_t detail[] = {
        (uintptr_t)lv_raw_get_buffer(), (uintptr_t)raw_info.buffer,
        raw_info.width, raw_info.height, raw_info.pitch,
    };
    const uint32_t mode[] = {
        video_mode_resolution, video_mode_fps, lv_movie_select, shooting_mode, gui_state,
    };
    /* Keep the last usable RAW sample even if Live View exits or RAW stops. */
    if ((saved_status[1] & 8) && !(status[1] & 8))
        return;
    memcpy(saved_detail, detail, sizeof(detail));
    memcpy(saved_mode, mode, sizeof(mode));
    memcpy(saved_status, status, sizeof(saved_status));
}

/* Canon's assert handler (pointer at 0x4ab0, installed by fe365b70) raises the
 * error screen and stops the asserting task. The text only reaches Canon's
 * debug log, so keep a copy and save it to the card. */
/* FE365B50 loads the branch target into r3. Only r0-r2 are arguments. */
typedef void (*canon_assert_handler_t)(const char *, const char *, int);
#define CANON_ASSERT_HANDLER_PTR ((canon_assert_handler_t volatile *)0x4ab0)
static const canon_assert_handler_t canon_assert_handler =
    (canon_assert_handler_t)0xfe0de167;
/* fe0de1d0: Canon sets this word on its first assert since power-on. */
static const volatile uint32_t *const canon_assert_seen = (const volatile uint32_t *)0x45ec;

static struct {
    uint32_t ms;
    uint32_t line;
    char task[20];
    char file[48];
    char msg[80];
} assert_log[4];
static volatile uint32_t assert_count;
static int assert_hook_installed;

static void copy_assert_text(char *dst, const char *src, unsigned int size)
{
    unsigned int i = 0;
    if (src)
        for (; i + 1 < size && src[i]; i++)
            dst[i] = src[i] >= ' ' && src[i] < 127 ? src[i] : '.';
    dst[i] = 0;
}

static void record_canon_assert(const char *msg, const char *file, int line)
{
    uint32_t irq = cli();
    uint32_t n = assert_count;
    if (n < COUNT(assert_log))
    {
        assert_log[n].ms = get_ms_clock();
        assert_log[n].line = line;
        copy_assert_text(assert_log[n].task, get_current_task_name(), sizeof(assert_log[n].task));
        copy_assert_text(assert_log[n].file, file, sizeof(assert_log[n].file));
        copy_assert_text(assert_log[n].msg, msg, sizeof(assert_log[n].msg));
    }
    assert_count = n + 1;
    sei(irq);
    canon_assert_handler(msg, file, line);
}

/* Canon asserts since this module loaded. Also read by mcp_usb. */
unsigned rawusb_assert_count(void)
{
    return assert_count;
}

static void set_assert_hook(int enable)
{
    canon_assert_handler_t from = enable ? canon_assert_handler : record_canon_assert;
    canon_assert_handler_t to = enable ? record_canon_assert : canon_assert_handler;
    uint32_t irq = cli();
    if (*CANON_ASSERT_HANDLER_PTR == from)
    {
        *CANON_ASSERT_HANDLER_PTR = to;
        assert_hook_installed = enable;
    }
    sei(irq);
}

/* Append-only text log, rewritten as a whole. It is only written when the
 * cable was in at boot or Canon asserted. */
static char usb_boot_log[3072];
static unsigned int usb_boot_log_len;

static int usb_cable_screen(void)
{
    uint32_t mode = *(const volatile uint32_t *)0x6fc0;
    uint32_t request = *(const volatile uint32_t *)0x6fc8;
    return mode == 0x5a || mode == 0x24 || request == 0x5a || request == 0x24;
}

/* The physical-connect property may not be delivered before its first change,
 * so an unknown value counts as "no information". */
static int usb_cable_in(void)
{
    return *canon_vbus ||
           (usb_physical_connect != 0 && usb_physical_connect != UINT32_MAX);
}

static void usb_boot_note(const char *what)
{
    if (sizeof(usb_boot_log) - usb_boot_log_len < 320)
        return;
    uintptr_t com = *(const volatile uintptr_t *)0x6668;
    int com_ok = com >= 0x400000 && com < 0x20000000 && !(com & 3);
    usb_boot_log_len += snprintf(usb_boot_log + usb_boot_log_len,
        sizeof(usb_boot_log) - usb_boot_log_len,
        "%d ms %s: cable %d hooks %d skips %d %d %d unlocks %d vbus %d physical 0x%x usbdev 0x%x uilock 0x%x comlock 0x%x "
        "gui 0x%x req 0x%x lv %d asserted %d hook %d\n",
        (int)get_ms_clock(), what, usb_boot_cable,
        usb_lock_hook_installed, (int)usb_pc_start_skips, (int)usb_pc_notify_skips,
        (int)usb_lock_skips, (int)usb_icu_unlock_requests, (int)*canon_vbus, usb_physical_connect, usb_device_connect,
        usb_icu_current, com_ok ? *(const volatile uint32_t *)(com + 0x38c) : 0xffffffff,
        *(const volatile uint32_t *)0x6fc0, *(const volatile uint32_t *)0x6fc8,
        !!lv, (int)*canon_assert_seen, assert_hook_installed);
}

static void usb_boot_save(void)
{
    FILE *file = FIO_CreateFile("ML/LOGS/USBBOOT.LOG");
    if (!file)
        return;
    FIO_WriteFile(file, usb_boot_log, usb_boot_log_len);
    FIO_CloseFile(file);
}

static void usb_boot_poll(void)
{
    static uint32_t asserts_logged;
    static int notes;
    uint32_t elapsed = get_ms_clock() - usb_boot_start_ms;
    int changed = 0;

#ifdef USB_COMBINED
    /* Keep log formatting in the existing logger, off the drawing path. */
    static int paint_logged;
    uint32_t paint = usb_first_paint_ms;
    if (paint && !paint_logged && sizeof(usb_boot_log) - usb_boot_log_len >= 96)
    {
        usb_boot_log_len += snprintf(usb_boot_log + usb_boot_log_len,
            sizeof(usb_boot_log) - usb_boot_log_len,
            "%d ms USB picker first paint (%d ms after module start)\n",
            (int)paint, (int)(paint - usb_boot_start_ms));
        paint_logged = 1;
    }
#endif
    /* A cable seen this early was in at boot. */
    if (!usb_boot_cable && elapsed < 5000 &&
        (usb_cable_in() || usb_cable_screen() || (usb_icu_current & 0x5f) == 0x5f))
        usb_boot_cable = 1;
    if ((usb_boot_cable || *canon_assert_seen) && notes < 7 &&
        elapsed >= (uint32_t)notes * 4000)
    {
        notes++;
        usb_boot_note(*canon_assert_seen ? "Canon asserted" : "cable in at boot");
        /* Save once, after the last note (about 24 s). Rewriting the file every
         * 4 s stalled RAW card writes in the first ~25 s after a cable-in boot.
         * An assert still saves at once. */
        if (notes == 7)
            changed = 1;
    }

    uint32_t asserts = assert_count;
    while (asserts_logged < asserts && asserts_logged < COUNT(assert_log))
    {
        if (sizeof(usb_boot_log) - usb_boot_log_len > 320)
            usb_boot_log_len += snprintf(usb_boot_log + usb_boot_log_len,
                sizeof(usb_boot_log) - usb_boot_log_len,
                "ASSERT at %d ms: %s, %s line %d, task %s\n",
                (int)assert_log[asserts_logged].ms, assert_log[asserts_logged].msg,
                assert_log[asserts_logged].file, (int)assert_log[asserts_logged].line,
                assert_log[asserts_logged].task);
        asserts_logged++;
        usb_boot_note("after assert");
        changed = 1;
    }
    if (changed)
        usb_boot_save();
}

static unsigned int sample_movie_live_view(unsigned int unused)
{
    if (rawusb_stopping)
        return 0;
    /* Serialize idle cleanup with both the PTP caller and module replacement. */
    uint32_t irq = cli();
    int poll = rawprobe_poll && !rawusb_stopping && !rawprobe_running && !module_update_in_progress;
    if (poll) rawprobe_running = 1;
    sei(irq);
    if (poll)
    {
        rawprobe_poll();
        rawprobe_running = 0;
    }
    usb_boot_poll();
#ifdef USB_COMBINED
    usb_service_tick();
    if (!files_ready) files_ready = usb_files_register();
#endif
    register_rawusb();
    enable_usb_local_controls();

    if (lv && is_movie_mode() && !gui_menu_shown())
    {
        uint32_t status[5];
        collect_status(status);
        if ((status[1] & 3) == 3)
            save_status(status);
    }
    return 0;
}

static const char *const trace_paths[] = {
    "ML/LOGS/RAWTRACE.CSV", "ML/LOGS/RAWEDMAC.CSV", "ML/LOGS/RAWVIDEO.TXT",
    "ML/LOGS/USBTRACE.CSV",
    "ML/LOGS/PEPPER12.RAW", "ML/LOGS/PEPADJ1.RAW", "ML/LOGS/PEPADJ2.RAW",
    "ML/LOGS/MPUBOOT.BIN",
    /* 8-10: 5D4 RAW recorder session logs (mlv_lite_5d4.c) */
    "ML/LOGS/RAW4K.LOG", "ML/LOGS/RAW4K.CSV", "ML/LOGS/FHDPOLL.CSV",
    "ML/LOGS/USBBOOT.LOG",
    "ML/LOGS/USBHOLD.LOG", /* usb_hold.c in the ML core */
};

static void trace_usb_live_view(void)
{
    uint32_t irq = cli();
    if (usb_transition_active || usb_trace_downloading || usb_trace_state == USB_TRACE_IN_RAM ||
        raw_probe_running || RECORDING
#ifdef USB_COMBINED
        || usb_debug_busy()
#endif
        )
    {
        sei(irq);
        NotifyBox(3000, "Stop recording or wait for the active USB/RAW test");
        return;
    }
    usb_trace_size = 0;
    usb_trace_state = USB_TRACE_WAITING;
    usb_transition_active = 1;
    sei(irq);

    NotifyBox(3000, "Waiting for movie Live View");
    int ready_samples = 0;
    for (int i = 0; i < 100; i++)
    {
        if (!gui_menu_shown() && lv && is_movie_mode())
        {
            if (++ready_samples == 4)
                break;
        }
        else
            ready_samples = 0;
        msleep(100);
    }
    if (ready_samples != 4 || RECORDING)
    {
        usb_trace_state = USB_TRACE_NO_LIVE_VIEW;
        usb_transition_active = 0;
        NotifyBox(4000, "USB trace did not arm: movie Live View unavailable");
        return;
    }

    enum { capacity = 8192, line_capacity = 256 };
    if (!usb_trace_data)
        usb_trace_data = fio_malloc(capacity);
    if (!usb_trace_data)
    {
        usb_trace_state = USB_TRACE_NO_MEMORY;
        usb_transition_active = 0;
        NotifyBox(4000, "USB trace allocation failed");
        return;
    }
    char *csv = (char *)usb_trace_data;
    const char header[] = "elapsed_ms,digic_tick,current_gui_mode,requested_gui_mode,gui_state,"
                          "live_view,bayer_writes,usb_value,usb_tick,lv_action,lv_action_tick,bridge_tick,"
                          "ml_menu_open,bridge_seen,pc_start_skips,pc_notify_skips,ptp_ui_lock_skips,"
                          "icu_ui_lock,icu_ui_lock_tick,usb_icu_unlock_requests\n";
    memcpy(csv, header, sizeof(header) - 1);
    unsigned int used = sizeof(header) - 1;
    uint32_t previous[17] = {0};
    uint32_t start = get_ms_clock();
    uint32_t bridge_elapsed = 0;
    usb_connect_value = usb_lv_action = 255;
    usb_connect_tick = usb_lv_tick = usb_bridge_tick = 0;
    usb_bridge_seen = 0;
    usb_icu_lock_value = UINT32_MAX;
    usb_icu_lock_tick = 0;
    usb_trace_state = USB_TRACE_ARMED;
    NotifyBox(4000, "USB trace armed. Connect USB now");
    while (used + line_capacity <= capacity)
    {
        uint32_t elapsed = (uint32_t)get_ms_clock() - start;
        if (elapsed >= 60000 || (bridge_elapsed && elapsed - bridge_elapsed >= 3000))
            break;
        const uint32_t bridge_seen = usb_bridge_seen;
        if (bridge_seen && !bridge_elapsed)
            bridge_elapsed = MAX(elapsed, 1);
        /* SetGUIRequestMode stores the requested mode at 0x6f68 + 0x60. */
        uint32_t state[] = {
            *(const volatile uint32_t *)0x6fc0, *(const volatile uint32_t *)0x6fc8,
            gui_state, !!lv, usb_connect_value, usb_connect_tick,
            usb_lv_action, usb_lv_tick, usb_bridge_tick, !!gui_menu_shown(), bridge_seen,
            usb_pc_start_skips, usb_pc_notify_skips, usb_lock_skips,
            usb_icu_lock_value, usb_icu_lock_tick, usb_icu_unlock_requests,
        };
        if (used == sizeof(header) - 1 || memcmp(previous, state, sizeof(state)))
        {
            int length = snprintf(csv + used, line_capacity,
                                  "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,0x%08x,%d,%d\n",
                                  (int)elapsed, (int)GET_DIGIC_TIMER(),
                                  (int)state[0], (int)state[1], (int)state[2], (int)state[3],
                                  (int)raw_5d4_write_completions(), (int)state[4], (int)state[5],
                                  (int)state[6], (int)state[7], (int)state[8], (int)state[9], (int)state[10],
                                  (int)state[11], (int)state[12], (int)state[13],
                                  state[14], (int)state[15], (int)state[16]);
            if (length <= 0 || length >= line_capacity)
                break;
            used += length;
            memcpy(previous, state, sizeof(state));
        }
        msleep(10);
    }
    usb_trace_size = used;
    usb_trace_state = USB_TRACE_IN_RAM;
    usb_transition_active = 0;
    FILE *file = FIO_CreateFile(trace_paths[3]);
    int saved = 0;
    if (file)
    {
        saved = FIO_WriteFile(file, csv, used) == (int)used;
        FIO_CloseFile(file);
    }
    usb_trace_state = saved ? USB_TRACE_SAVED : USB_TRACE_CARD_ERROR;
    NotifyBox(4000, saved ? "USBTRACE.CSV saved" : "USB trace available over USB from RAM");
}

/* Slicing-by-8 IEEE CRC32, identical to the former bitwise loop. Every
 * download is checksummed before it is sent (1 MiB MLV chunks, 13 MiB
 * Pepper frames), so this sits directly on the USB throughput path.
 * Built in rawusb_init, before any handler or task can use it. A caller
 * that runs without init (host harness) builds it on first use; a
 * concurrent second build writes identical values, and the flag is
 * only raised once the tables are complete. */
static struct wcrc_tables rawusb_crc_tables;
static volatile int rawusb_crc_ready;

static void rawusb_crc_init(void)
{
    wcrc_init(&rawusb_crc_tables);
    __asm__ volatile ("" ::: "memory");
    rawusb_crc_ready = 1;
}

uint32_t rawusb_crc32(const uint8_t *data, unsigned int size)
{
    if (!rawusb_crc_ready)
        rawusb_crc_init();
    return wcrc_update(&rawusb_crc_tables, 0, data, size, 1);
}

static int rawusb_send_log(struct ptp_context *context, struct ptp_msg *response,
                          uint8_t *data, unsigned int size)
{
    response->param[0] = size;
    response->param[1] = rawusb_crc32(data, size);
    response->param_count = 2;
#ifdef USB_COMBINED
    return usb_send_buffer(context, data, size);
#else
    for (unsigned int offset = 0; offset < size;)
    {
        unsigned int part = MIN(64 * 1024u, size - offset);
        if (context->send_data(context->handle, data + offset, part,
                               offset ? 0 : size, 0, 0, 0))
            return 0;
        offset += part;
    }
    return 1;
#endif
}

static int rawusb_download(struct ptp_context *context, unsigned int id, struct ptp_msg *response)
{
    if (id == 3 && context->send_data)
    {
        uint32_t irq = cli();
        if (usb_transition_active || usb_trace_downloading)
        {
            sei(irq);
            return 0;
        }
        unsigned int size = usb_trace_size;
        enum usb_trace_state state = usb_trace_state;
        usb_trace_downloading = size != 0;
        sei(irq);
        if (size)
        {
            int ok = rawusb_send_log(context, response, usb_trace_data, size);
            usb_trace_downloading = 0;
            return ok;
        }
        if (state != USB_TRACE_IDLE)
            return 0;
    }
    uint32_t size;
    const int pepper_frame = id >= 4 && id <= 6;
    if (raw_probe_running || (pepper_frame && RECORDING) ||
        id >= COUNT(trace_paths) || !context->send_data ||
        FIO_GetFileSize(trace_paths[id], &size) || !size ||
        (pepper_frame ? size != 6156u * 2166u : size > RAWUSB_FILE_LIMIT))
        return 0;

    uint8_t *data = fio_malloc(size);
    if (!data)
        return 0;
    FILE *file = FIO_OpenFile(trace_paths[id], O_RDONLY | O_SYNC);
    int ok = 0;
    if (file)
    {
        ok = FIO_ReadFile(file, data, size) == (int)size;
        FIO_CloseFile(file);
    }
    if (ok)
        ok = rawusb_send_log(context, response, data, size);
    fio_free(data);
    return ok;
}


static int rawusb_logfile(struct ptp_context *context, uint32_t page, struct ptp_msg *response)
{
    unsigned int kind = (page >> 16) & 0xff, num = page & 0xffff;
    char path[40];
    static const char *const modes[] = {"K", "F", "O"};
    switch (kind)
    {
        case 1: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/CR%03d.LOG", num); break;
        case 2: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/CX%03d.LOG", num); break;
        case 3: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/CX%03dA.RAW", num); break;
        case 4: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/CX%03dB.RAW", num); break;
        case 5: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/CR%03d.MIO", num); break;
        case 6: case 7:
            if ((num & 3) > 2 || num / 4 > 99) return 0;
            snprintf(path, sizeof(path), "ML/LOGS/RB%02d%s.%s", num / 4, modes[num & 3], kind == 6 ? "LOG" : "DAT");
            break;
        case 8: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/TP%03d.LOG", num); break;
        case 9: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/TP%03dA.BIN", num); break;
        case 10: if (num > 999) return 0; snprintf(path, sizeof(path), "ML/LOGS/TP%03dB.BIN", num); break;
        default: return 0;
    }
    uint32_t size;
    if (raw_probe_running || !context->send_data || FIO_GetFileSize(path, &size) || !size ||
        size > RAWUSB_FILE_LIMIT)
        return 0;
    uint8_t *data = fio_malloc(size);
    if (!data)
        return 0;
    FILE *file = FIO_OpenFile(path, O_RDONLY | O_SYNC);
    int ok = 0;
    if (file)
    {
        ok = FIO_ReadFile(file, data, size) == (int)size;
        FIO_CloseFile(file);
    }
    if (ok)
        ok = rawusb_send_log(context, response, data, size);
    fio_free(data);
    return ok;
}

/* One per-request workspace for either a listing or an indexed lookup.
 * The latter only needs the selected file's authoritative FIO size. */
struct rawusb_mlv_scan
{
    char dcim[32], path[64];
    uint32_t size;
    unsigned used;
};
#define RAWUSB_LIST_BYTES (16u * 1024)

static __attribute__((noinline)) int rawusb_scan_mlv(struct rawusb_mlv_scan *scan,
                                                      char *list, int wanted)
{
    snprintf(scan->dcim, sizeof(scan->dcim), "%s", get_dcim_dir());
    const char *dirs[] = { scan->dcim, "A:/RAW4K", "B:/RAW4K" };
    struct fio_file *entry = alloc_fio_file();
    if (!entry) return 0;
    scan->used = 0;
    int index = 0, found = 0;
    for (unsigned d = 0; d < COUNT(dirs) && !found && index < RAWUSB_MLV_MAX_FILES; d++)
    {
        struct fio_dirent *dirent = FIO_FindFirstEx(dirs[d], entry);
        if (IS_ERROR(dirent)) continue;
        do
        {
            struct file_info info = convert_fio_file_info(entry);
            unsigned len = 0;
            while (len < sizeof(info.name) && info.name[len]) len++;
            if (info.mode & ATTR_DIRECTORY || len == sizeof(info.name) ||
                len < 5 || info.name[len - 4] != '.' ||
                (info.name[len - 3] | 0x20) != 'm' ||
                /* .MLV, and .M00, .M01... for the next pieces of a long take */
                !(((info.name[len - 2] | 0x20) == 'l' && (info.name[len - 1] | 0x20) == 'v') ||
                  (info.name[len - 2] >= '0' && info.name[len - 2] <= '9' &&
                   info.name[len - 1] >= '0' && info.name[len - 1] <= '9')) ||
                strlen(dirs[d]) + 1 + len >= sizeof(scan->path))
                continue;
            int item = index++;
            if (!list && item != wanted) continue;
            snprintf(scan->path, sizeof(scan->path), "%s/%s", dirs[d], info.name);
            if (FIO_GetFileSize(scan->path, &scan->size)) scan->size = 0;
            if (!list) { found = 1; break; }
            scan->used += snprintf(list + scan->used, RAWUSB_LIST_BYTES - scan->used,
                                   "%d %d %s\n", item, (int)scan->size, scan->path);
        }
        while (index < RAWUSB_MLV_MAX_FILES && scan->used + 96 <= RAWUSB_LIST_BYTES &&
               FIO_FindNextEx(dirent, entry) == 0);
        FIO_FindClose(dirent);
        if (scan->used + 96 > RAWUSB_LIST_BYTES) break;
    }
    free(entry);
    return list || found;
}

static int rawusb_mlv_busy(void)
{
    return RECORDING || raw_probe_running || module_update_in_progress;
}

static int rawusb_mlv_list(struct ptp_context *context, struct ptp_msg *response)
{
    if (!context->send_data || rawusb_mlv_busy())
        return 0;
    struct rawusb_mlv_scan *scan = fio_malloc(sizeof(*scan) + RAWUSB_LIST_BYTES);
    if (!scan) return 0;
    char *list = (char *)(scan + 1);
    int ok = rawusb_scan_mlv(scan, list, -1);
    if (ok)
    {
        if (!scan->used) list[scan->used++] = '\n';
        ok = rawusb_send_log(context, response, (uint8_t *)list, scan->used);
    }
    fio_free(scan);
    return ok;
}

/* One 1 MiB chunk of the indexed MLV; the final chunk is shorter. */
static __attribute__((noinline)) int rawusb_mlv_chunk(struct ptp_context *context, uint32_t page, struct ptp_msg *response)
{
    if (!context->send_data || rawusb_mlv_busy())
        return 0;
    struct rawusb_mlv_scan *scan = fio_malloc(sizeof(*scan));
    if (!scan) return 0;
    uint64_t offset = (uint64_t)(page & 0xffff) * RAWUSB_MLV_CHUNK_BYTES;
    if (!rawusb_scan_mlv(scan, NULL, (page >> 16) & 0xff) || offset >= scan->size)
    {
        fio_free(scan);
        return 0;
    }
    unsigned int size = MIN((uint64_t)RAWUSB_MLV_CHUNK_BYTES, scan->size - offset);
    FILE *file = FIO_OpenFile(scan->path, O_RDONLY | O_SYNC);
    fio_free(scan);
    if (!file) return 0;
    uint8_t *data = fio_malloc(size);
    int ok = 0;
    if (data)
        ok = FIO_SeekSkipFile(file, offset, SEEK_SET) == (int64_t)offset &&
             FIO_ReadFile(file, data, size) == (int)size;
    FIO_CloseFile(file);
    if (!data) return 0;
    if (ok)
        ok = rawusb_send_log(context, response, data, size);
    fio_free(data);
    return ok;
}

/* Which Bayer DMA paths run in the current Canon mode, and their sizes.
 * Two snapshots 200 ms apart; only register reads, nothing is written.
 * Geometry words: high half = rows - 1, low half = bytes per row. */
static void rawusb_geometry_snapshot(uint32_t *out)
{
    static const uint32_t channels[] = {
        0xd0004200,     /* MEM1 WR2: ML's lv_raw buffer channel */
        0xd0026400,     /* EDMAC 8: 14-bit Bayer writer seen in 4K */
        0xd0058000,     /* EDMAC 22: Pepper 4K RAW12 writer */
        0xd0058c00,     /* EDMAC 41: Pepper reader */
    };
    out[0] = get_ms_clock();
    out[1] = raw_5d4_write_completions();
    for (unsigned int i = 0; i < COUNT(channels); i++)
    {
        out[2 + 3 * i] = shamem_read(channels[i] + 8);
        out[3 + 3 * i] = shamem_read(channels[i] + 0x10);
        out[4 + 3 * i] = *(const volatile uint32_t *)(channels[i] + 8);   /* live pointer */
    }
}

static __attribute__((noinline)) int rawusb_geometry(struct ptp_context *context, struct ptp_msg *response)
{
    if (!context->send_data)
        return 0;
    uint32_t words[34] = {
        0x47454f31,     /* 'GEO1' */
        video_mode_resolution, video_mode_fps, !!lv, RECORDING, is_movie_mode(),
    };
    rawusb_geometry_snapshot(&words[6]);
    msleep(200);
    rawusb_geometry_snapshot(&words[20]);
    return rawusb_send_log(context, response, (uint8_t *)words, sizeof(words));
}

/* Send the EDMAC 8 buffer that just finished, straight from memory (no
 * copy, no CRC: Canon may start rewriting it while USB reads it, so the
 * frame can tear). For format analysis only. Read-only on the camera. */
static int rawusb_ch8_frame(struct ptp_context *context, struct ptp_msg *response)
{
    if (!context->send_data || !lv || RECORDING || raw_probe_running)
        return 0;
    uint32_t first = shamem_read(0xd0026408) & 0x3fffffff;
    uint32_t done = 0;
    for (int wait = 0; wait < 100 && !done; wait++)
    {
        uint32_t now = shamem_read(0xd0026408) & 0x3fffffff;
        if (now != first)
            done = first;   /* the shadow moved on: the previous target is complete */
        else
            msleep(2);
    }
    uint32_t geometry = shamem_read(0xd0026410);
    uint32_t size = ((geometry >> 16) + 1) * (geometry & 0xffff);
    if (!done || size < 1024 || size > 32 * 1024 * 1024 || done < 0x4000 ||
        done + size > 0x40000000)
        return 0;
    const uint8_t *data = (const uint8_t *)(done | 0x40000000);    /* uncached alias */
    response->param[0] = size;
    response->param[1] = 0;
    response->param[2] = geometry;
    response->param[3] = done;
    response->param_count = 4;
#ifdef USB_COMBINED
    return usb_send_buffer(context, data, size);
#else
    for (uint32_t offset = 0; offset < size;)
    {
        unsigned int part = MIN(64 * 1024u, size - offset);
        if (context->send_data(context->handle, (void *)(data + offset), part,
                               offset ? 0 : size, 0, 0, 0))
            return 0;
        offset += part;
    }
    return 1;
#endif
}

enum { update_header_size = 13, update_max_files = 24 };

struct rawusb_update_file
{
    char target[40];
    char stage[44];
    char backup[44];
    int backed_up;
    int installed;
};

static int rawusb_valid_module_name(const char name[10])
{
    unsigned int len = 0;
    while (len < 9 && ((name[len] >= 'a' && name[len] <= 'z') ||
                       (name[len] >= '0' && name[len] <= '9') || name[len] == '_'))
        len++;
    if (!len || name[0] == '_')
        return 0;
    for (unsigned int i = len; i < 10; i++)
        if (name[i])
            return 0;
    return 1;
}

static int rawusb_stage_file(const char *path, uint8_t *scratch, const uint8_t *data,
                            unsigned int size, uint32_t crc)
{
    memcpy(scratch, data, size);
    FILE *file = FIO_CreateFile(path);
    if (!file)
        return 0;
    int ok = FIO_WriteFile(file, scratch, size) == (int)size;
    FIO_CloseFile(file);

    uint32_t staged_size;
    file = ok && !FIO_GetFileSize(path, &staged_size) && staged_size == size
           ? FIO_OpenFile(path, O_RDONLY | O_SYNC) : NULL;
    if (!file)
        return 0;
    ok = FIO_ReadFile(file, scratch, size) == (int)size && rawusb_crc32(scratch, size) == crc;
    FIO_CloseFile(file);
    return ok;
}

static int rawusb_valid_autoexec(const uint8_t *data, unsigned int size)
{
    if (size < 8 || (size & 3))
        return 0;
    uint32_t footer, checksum = 0;
    memcpy(&footer, data + size - 8, 4);
    if (footer != 0xe12fff13)
        return 0;
    for (unsigned int offset = 0; offset < size; offset += 4)
    {
        uint32_t word;
        memcpy(&word, data + offset, 4);
        checksum ^= word;
    }
    return !checksum;
}

static int rawusb_valid_symbols(const uint8_t *data, unsigned int size)
{
    if (size < 10 || data[8] != ' ' || data[size - 1] != '\n')
        return 0;
    for (unsigned int i = 0; i < size; i++)
        if (!data[i])
            return 0;
    return 1;
}

static int rawusb_install_update(const uint8_t *data, unsigned int size, int bundle)
{
    /* Native same-volume rename. ML's exported wrapper copies then deletes. */
    int (*canon_rename)(const char *, const char *) = (void *)0xfe494339;
    struct card_info *card = get_ml_card();
    if (!card || !card->drive_letter)
        return 0;
    struct rawusb_update_file *files = fio_malloc(update_max_files * sizeof(*files));
    uint8_t *scratch = fio_malloc(MIN(size, RAWUSB_FILE_LIMIT));
    if (!files || !scratch)
    {
        if (files) fio_free(files);
        if (scratch) fio_free(scratch);
        return 0;
    }

    unsigned int count = 0;
    int ok = 1;
    while (size && count < update_max_files)
    {
        /* A bundle prefixes each module-style record with its uint32 length. */
        unsigned int record_size = size;
        if (bundle && size >= 4)
        {
            memcpy(&record_size, data, 4);
            data += 4;
            size -= 4;
        }
        if (record_size <= update_header_size || record_size > size)
        {
            ok = 0;
            break;
        }

        char name[10] = {0};
        uint32_t crc;
        memcpy(name, data, 9);
        memcpy(&crc, data + 9, sizeof(crc));
        const uint8_t *body = data + update_header_size;
        unsigned int body_size = record_size - update_header_size;
        struct rawusb_update_file *file = &files[count];
        memset(file, 0, sizeof(*file));
        if (bundle && count == 0 && !memcmp(name, "@symbols", 9) &&
            rawusb_valid_symbols(body, body_size))
            snprintf(file->target, sizeof(file->target), "%s:/ML/modules/5D4_133.sym", card->drive_letter);
        else if (bundle && count > 0 && record_size == size &&
                 !memcmp(name, "@boot\0\0\0", 9) && rawusb_valid_autoexec(body, body_size))
            snprintf(file->target, sizeof(file->target), "%s:/autoexec.bin", card->drive_letter);
        else if ((!bundle || (count > 0 && record_size < size)) &&
                 rawusb_valid_module_name(name) && body_size >= 52 &&
                 !memcmp(body, "\177ELF\1\1\1", 7) &&
                 body[16] == 1 && !body[17] && body[18] == 40 && !body[19])
            snprintf(file->target, sizeof(file->target), "%s:/ML/modules/%s.mo", card->drive_letter, name);
        else
        {
            ok = 0;
            break;
        }

        for (unsigned int i = 0; i < count; i++)
            if (!strcmp(files[i].target, file->target))
                ok = 0;
        if (!ok || body_size > RAWUSB_FILE_LIMIT || rawusb_crc32(body, body_size) != crc)
        {
            ok = 0;
            break;
        }

        strcpy(file->stage, file->target);
        strcpy(file->backup, file->target);
        strcpy(strrchr(file->stage, '.'), ".tmp");
        strcpy(strrchr(file->backup, '.'), ".bak");
        count++;
        if (!rawusb_stage_file(file->stage, scratch, body, body_size, crc))
        {
            ok = 0;
            break;
        }
        data += record_size;
        size -= record_size;
    }

    ok = ok && !size && count && (!bundle || (count >= 2 &&
         !strcmp(strrchr(files[count - 1].target, '/') + 1, "autoexec.bin")));
    for (unsigned int i = 0; ok && i < count; i++)
    {
        struct rawusb_update_file *file = &files[i];
        uint32_t old_size;
        if (!FIO_GetFileSize(file->target, &old_size))
        {
            if ((!FIO_GetFileSize(file->backup, &old_size) && FIO_RemoveFile(file->backup)) ||
                canon_rename(file->target, file->backup))
            {
                ok = 0;
                break;
            }
            file->backed_up = 1;
        }
        ok = !canon_rename(file->stage, file->target);
        file->installed = ok;
    }
    if (!ok)
    {
        while (count)
        {
            struct rawusb_update_file *file = &files[--count];
            if (file->installed)
                FIO_RemoveFile(file->target);
            if (file->backed_up)
                canon_rename(file->backup, file->target);
            FIO_RemoveFile(file->stage);
        }
    }
    fio_free(scratch);
    fio_free(files);
    return ok;
}

/* Dispatch serializes probe runs with update jobs. Call only while neither
 * can change probe state. Legacy probes always permit replacement. */
static int rawusb_probe_replaceable(void)
{
    return !rawprobe_can_unload || rawprobe_can_unload();
}

static int rawusb_reload_probe(const uint8_t *data, unsigned int size)
{
    extern void dcache_clean(uint32_t, uint32_t);
    extern void icache_invalidate(uint32_t, uint32_t);
    static char path[] = "ML/MODULES/rawprobe.tmp";
    if (!rawusb_probe_replaceable() || size <= update_header_size ||
        memcmp(data, "rawprobe\0", 9))
        return 0;

    uint32_t crc;
    memcpy(&crc, data + 9, sizeof(crc));
    data += update_header_size;
    size -= update_header_size;
    if (size < 52 || memcmp(data, "\177ELF\1\1\1", 7) ||
        data[16] != 1 || data[17] || data[18] != 40 || data[19] ||
        rawusb_crc32(data, size) != crc)
        return 0;

    uint8_t *scratch = fio_malloc(size);
    if (!scratch)
        return 0;
    int staged = rawusb_stage_file(path, scratch, data, size, crc);
    fio_free(scratch);
    void *candidate = staged ? module_load(path) : NULL;
    FIO_RemoveFile(path);
    if (!candidate)
        return 0;

    const uint32_t *abi = (const uint32_t *)module_get_symbol(candidate, "rawprobe_abi");
    void (*run)(uint32_t result[4]) =
        (void (*)(uint32_t result[4]))module_get_symbol(candidate, "rawprobe_run");
    int (*can_unload)(void) = NULL;
    void (*poll)(void) = NULL;
    if (abi && *abi == RAWUSB_PROBE_POLL_ABI)
        poll = (void (*)(void))module_get_symbol(candidate, "rawprobe_poll");
    if (abi && (*abi == RAWUSB_PROBE_PIN_ABI || (*abi == RAWUSB_PROBE_POLL_ABI && poll)))
        can_unload = (int (*)(void))module_get_symbol(candidate, "rawprobe_can_unload");

    if (!abi || !run || (*abi != RAWUSB_PROBE_ABI && !can_unload))
    {
        module_unload(candidate);
        return 0;
    }

    void *previous = rawprobe_module;
    /* The runtime linker copies instructions through the data cache. */
    dcache_clean(0, 0x4000);
    icache_invalidate(0, 0x4000);
    rawprobe_module = candidate;
    rawprobe_run_active = run;
    rawprobe_can_unload = can_unload;
    rawprobe_poll = poll;
    if (previous)
        module_unload(previous);
    return 1;
}

/* Consume rejected host uploads within the existing update limit. The
 * receive may be a DMA write, so it must own whole 32-byte lines. Module
 * sections are only 16-byte aligned by tcc_relocate_ex, so aligned(32)
 * is not enough: pad by one line and round up at run time. */
static int rawusb_discard(struct ptp_context *ctx, int size)
{
    static uint8_t store[512 + 32];
    uint8_t *buffer = (uint8_t *)(((uintptr_t)store + 31) & ~(uintptr_t)31);
    if (size > RAWUSB_UPDATE_LIMIT || !ctx->recv_data) return 0;
    while (size > 0)
    {
        int part = MIN(size, 512);
        if (ctx->recv_data(ctx->handle, buffer, part, NULL, NULL)) break;
        size -= part;
    }
    return 0;
}

/* One producer holds module_update_in_progress through completion. The
 * worker gets no PTP context. Only the session task owns USB callbacks,
 * and it must keep the payload alive until the worker publishes a result. */
struct rawusb_job
{
    const uint8_t *data;
    unsigned size;
    uint32_t page;
    volatile int done;
    int ok;
};

static void rawusb_update_worker(void *arg)
{
    struct rawusb_job *job = arg;
    job->ok = job->page == RAWUSB_RELOAD_PROBE
        ? rawusb_reload_probe(job->data, job->size)
        : rawusb_install_update(job->data, job->size, job->page == RAWUSB_UPDATE);
    __asm__ volatile ("" ::: "memory");
    job->done = 1;
}

static int rawusb_update_wait(const uint8_t *data, unsigned size, uint32_t page)
{
    static struct rawusb_job job;
    job = (struct rawusb_job){ .data=data, .size=size, .page=page };
    uint32_t task = task_create("usb_update", 0x1d, 0x4000, rawusb_update_worker, &job);
    if (!task || (task & 1)) return 0;
    /* Returning early would release data during a filesystem operation. */
    while (!job.done) msleep(10);
    __asm__ volatile ("" ::: "memory");
    return job.ok;
}

/* Installs an update or loads a probe when nothing else is using the camera. */
static int rawusb_update(const uint8_t *data, unsigned size, uint32_t page)
{
    uint32_t irq = cli();
    int ok = !module_update_in_progress && !rawprobe_running && !rawusb_stopping &&
             !RECORDING && !raw_probe_running && !usb_transition_active &&
             usb_trace_state != USB_TRACE_IN_RAM;
#ifdef USB_COMBINED
    if (usb_extended_busy() || !usb_ptp_active()) ok = 0;
#endif
    if (ok)
        module_update_in_progress = 1;
    sei(irq);
    if (ok)
    {
        ok = rawusb_update_wait(data, size, page);
        irq = cli();
        module_update_in_progress = 0;
        sei(irq);
    }
    return ok;
}

static int rawusb_upload(struct ptp_context *context, uint32_t page)
{
    int bundle = page == RAWUSB_UPDATE;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    int size = context->get_data_size(context->handle);
    if (size < 13 + 52 || size > (bundle ? RAWUSB_UPDATE_LIMIT : RAWUSB_FILE_LIMIT))
        return rawusb_discard(context, size);
    uint8_t *data = fio_malloc(size);
    if (!data)
        return rawusb_discard(context, size);
    int ok = 1;
    for (int offset = 0; ok && offset < size;)
    {
        int part = MIN(64 * 1024, size - offset);
        ok = !context->recv_data(context->handle, data + offset, part, NULL, NULL);
        offset += part;
    }
    ok = ok && rawusb_update(data, size, page);
    fio_free(data);
    return ok;
}

#ifdef USB_COMBINED
#include "ml-cbr.h"
extern int fio_usb_guard(int acquire) __attribute__((weak));
static int (*volatile usb_guard_fn)(int) = fio_usb_guard;
static void usb_only_unlock(void) { usb_guard_fn(0); }
static int usb_only_lock(void) { return usb_guard_fn && usb_guard_fn(1); }
#include "../usbplus/mirror.h"
#include "../usbplus/stream.h"
#include "../usbplus/ui.h"
static unsigned int usb_raw_key(unsigned int opaque)
{
    return usb_raw_event((const struct event *)(uintptr_t)opaque);
}
#include "../usbplus/control.h"
#include "../usbplus/webcam.h"
static int usb_ptp_active(void)
{
    return usb_service == USB_PTP && usb_cable_in() && !ml_shutdown_requested;
}

static int usb_extended_busy(void)
{
    return usb_waiting() || usb_mounted || usb_stream_active() || usb_mirror_active() || usb_disconnect_pending;
}

static int usb_debug_busy(void)
{
    return usb_extended_busy() || usb_transaction || usb_blocked();
}

static void usb_service_tick(void)
{
    recovery_poll();
    if ((usb_stream_expired() || usb_mirror_active()) && usb_enter())
    {
        usb_stream_poll();
        usb_mirror_poll();
        usb_files_leave();
    }
}
#define RAWUSB_RAM_CAP USB_CONTROL_CAP
#else
#include "ram_bench.h"
#endif

static int rawusb_dispatch(void *unused, struct ptp_context *context, uint32_t opcode,
                         uint32_t session, uint32_t transaction, uint32_t page,
                         uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    if (!context || !context->send_resp)
        return 1;

    if (usb_trace_state == USB_TRACE_ARMED && !usb_bridge_seen)
    {
        usb_bridge_tick = GET_DIGIC_TIMER();
        usb_bridge_seen = 1;
    }

    struct ptp_msg response = {
        .id = PTP_RC_OK,
        .session = session,
        .transaction = transaction,
        .param_count = 5,
    };
    if (page == RAWUSB_CAPABILITIES)
    {
        response.param_count = 2;
        response.param[0] = RAWUSB_CAPABILITIES;
        response.param[1] = 1 | (usb_transition_active ? 2 : 0) | 4 | 8 | 16 | 32 | 64 | 128 | 256 | 512 | RAWUSB_RAM_CAP;
        return context->send_resp(context->handle, &response);
    }
#ifndef USB_COMBINED
    if ((page & 0xffff0000u) == RAWUSB_RAM_PAGE)
    {
        response.param_count = 0;
        if (!rawusb_ram_bench(context, page, &response))
            response.id = PTP_RC_GeneralError;
        return context->send_resp(context->handle, &response);
    }
#else
    if (page >= MIRROR_BASE && page <= MIRROR_BASE + 4)
    {
        response.param_count = 0;
        int only = page == MIRROR_BASE + 3 || mirror.exclusive;
        int start = page == MIRROR_BASE + 1 || page == MIRROR_BASE + 3;
        int mode = only ? (usb_service == USB_PTP || usb_service == USB_DATA || usb_service == USB_WEBCAM)
                        : usb_service == USB_DATA;
        int ready = !usb_waiting() && mode && !usb_mounted && !usb_stream_active() &&
                    !usb_disconnect_pending && usb_cable_in() && !rawusb_stopping &&
                    (!start || !usb_blocked());
        if (!mirror_request(context, page, &response, ready)) response.id = PTP_RC_GeneralError;
        return context->send_resp(context->handle, &response);
    }
    if ((page & 0xffffff00u) == USB_CONTROL_BASE ||
        (page & 0xffff0000u) == 0x53540000u || page == USB_WEBCAM_FRAME)
    {
        response.param_count = 0;
        int ok;
        if ((page & 0xffffff00u) == USB_CONTROL_BASE)
            ok = usb_control_request(context, page, &response);
        else
        {
            int ready = !usb_waiting() && !usb_blocked() && !usb_disconnect_pending && !usb_mounted &&
                        usb_cable_in() && !gui_menu_shown();
            if (page == USB_WEBCAM_FRAME)
                ok = ready && usb_service == USB_WEBCAM && usb_webcam_frame(context, &response);
            else
                ok = usb_stream_request(context, page, &response, ready && usb_service == USB_DATA);
        }
        if (!ok)
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        return context->send_resp(context->handle, &response);
    }
    if ((page & 0xffff0000u) == 0x55420000u ||
        (usb_extended_busy() && (page == RAWUSB_RAW_PROGRESS || page == RAWUSB_CH8_FRAME)) ||
        (page == RAWUSB_RAW_PROGRESS && !usb_ptp_active()) ||
        (page == RAWUSB_CH8_FRAME && usb_service != USB_DATA))
    {
        response.id = PTP_RC_GeneralError;
        response.param_count = 0;
        return context->send_resp(context->handle, &response);
    }
#endif
    if (page == RAWUSB_USB_STATUS)
    {
        /* Report current state even when the main status page serves a saved snapshot. */
        response.param[0] = RAWUSB_USB_STATUS;
        response.param[1] = !!lv;
        response.param[2] = usb_icu_current;
        response.param[3] = usb_icu_unlock_requests;
        response.param[4] = raw_5d4_write_completions();
        return context->send_resp(context->handle, &response);
    }
    if (page == RAWUSB_RAW_PROGRESS)
    {
        uint32_t irq = cli();
        int available = !rawprobe_running && !module_update_in_progress && !rawusb_stopping;
        if (available)
            rawprobe_running = 1;
        sei(irq);
        if (available)
        {
            uint32_t result[4] = {0};
            response.param[0] = RAWUSB_RAW_PROGRESS;
            rawprobe_run_active(result);
            memcpy(&response.param[1], result, sizeof(result));
            rawprobe_running = 0;
        }
        else
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        return context->send_resp(context->handle, &response);
    }
    if (page == RAWUSB_TRACE_STATUS)
    {
        response.param_count = 2;
        response.param[0] = RAWUSB_TRACE_STATUS;
        response.param[1] = usb_trace_state;
        return context->send_resp(context->handle, &response);
    }
    if ((page & 0xff000000) == RAWUSB_LOGFILE)
    {
        response.param_count = 0;
        if (!rawusb_logfile(context, page, &response))
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        return context->send_resp(context->handle, &response);
    }
    if (page == RAWUSB_MLV_LIST || page == RAWUSB_GEOMETRY || page == RAWUSB_CH8_FRAME ||
        (page & 0xff000000) == RAWUSB_MLV_CHUNK)
    {
        response.param_count = 0;
        if (!(page == RAWUSB_MLV_LIST ? rawusb_mlv_list(context, &response) :
              page == RAWUSB_GEOMETRY ? rawusb_geometry(context, &response) :
              page == RAWUSB_CH8_FRAME ? rawusb_ch8_frame(context, &response)
                                      : rawusb_mlv_chunk(context, page, &response)))
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        return context->send_resp(context->handle, &response);
    }
    if ((page >= RAWUSB_DOWNLOAD && page - RAWUSB_DOWNLOAD < COUNT(trace_paths)) ||
        page == RAWUSB_UPLOAD || page == RAWUSB_UPDATE || page == RAWUSB_RELOAD_PROBE)
    {
        response.param_count = 0;
        if (!(page >= RAWUSB_UPLOAD ? rawusb_upload(context, page)
                                   : rawusb_download(context, page - RAWUSB_DOWNLOAD, &response)))
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        return context->send_resp(context->handle, &response);
    }
    uint32_t status[5];
    collect_status(status);
    if (page == 0x52415701 || page == 0x52415702)
    {
        if (!saved_status[0])
        {
            response.id = PTP_RC_GeneralError;
            response.param_count = 0;
        }
        else
            memcpy(response.param, page == 0x52415701 ? saved_detail : saved_mode, sizeof(status));
        return context->send_resp(context->handle, &response);
    }
    if (!(status[1] & 1) && saved_status[0])
    {
        memcpy(status, saved_status, sizeof(status));
        status[1] |= 16;
    }
    status[0] = 2;
    memcpy(response.param, status, sizeof(status));
    return context->send_resp(context->handle, &response);
}

#ifdef USB_COMBINED
static int rawusb_status(void *unused, struct ptp_context *context, uint32_t opcode,
                         uint32_t session, uint32_t transaction, uint32_t page,
                         uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    if (!usb_enter())
    {
        if (context && context->get_data_size && (page == RAWUSB_UPLOAD ||
            page == RAWUSB_UPDATE || page == RAWUSB_RELOAD_PROBE || page == USB_CONTROL_BASE + 1))
            rawusb_discard(context, context->get_data_size(context->handle));
        struct ptp_msg error = { .id = PTP_RC_GeneralError, .session = session,
                                 .transaction = transaction };
        return context && context->send_resp ? context->send_resp(context->handle, &error) : 1;
    }
    /* Passive inspection leaves the dial available. A host control
     * session accepts the default, never the highlighted service. */
    unsigned cmd = page - USB_CONTROL_BASE;
    if (page == MIRROR_BASE + 3 || page == RAWUSB_UPLOAD || page == RAWUSB_UPDATE || page == RAWUSB_RELOAD_PROBE ||
        page == RAWUSB_RAW_PROGRESS || (cmd >= 1 && cmd <= 3) ||
        (cmd >= 16 && cmd < 16 + USB_RAMDISK) ||
        (cmd >= REMOTE_STATUS && cmd <= TEST_STOP) || cmd == 49 || cmd == 50 ||
        cmd == 52 || cmd == 53 || cmd == 56 || (cmd == 55 && lv && !lv_paused))
        usb_claim_ptp();
    int rc = rawusb_dispatch(unused, context, opcode, session, transaction, page, p2, p3, p4, p5);
    usb_files_leave();
    return rc;
}
#else
#define rawusb_status rawusb_dispatch
#endif

int rawusb_apply(const uint8_t *data, unsigned size, uint32_t page)
{
    if ((page != RAWUSB_UPLOAD && page != RAWUSB_UPDATE && page != RAWUSB_RELOAD_PROBE) ||
        size < 13 + 52 || size > (page == RAWUSB_UPDATE ? RAWUSB_UPDATE_LIMIT : RAWUSB_FILE_LIMIT))
        return 0;
#ifdef USB_COMBINED
    if (!usb_enter())
        return 0;
    usb_claim_ptp();
#endif
    int ok = rawusb_update(data, size, page);
#ifdef USB_COMBINED
    usb_files_leave();
#endif
    return ok;
}

static int register_rawusb(void)
{
    canon_ptp_handler handler = NULL;
    int result = ptp_5d4_find_operation(RAWUSB_OPCODE, &handler);
    registered = (result == 0 && handler == rawusb_status) ||
                 (result == 25 && ptp_5d4_add_operation(RAWUSB_OPCODE, rawusb_status, 0) == 0);
    return registered;
}

static MENU_SELECT_FUNC(start_usb_trace)
{
    run_in_separate_task(trace_usb_live_view, 0);
}

static void enable_usb_local_controls(void)
{
    if (RECORDING || raw_probe_running)
        return;
    canon_ptp_handler handler = NULL;
    if (ptp_5d4_find_operation(CANON_PTP_SET_UI_LOCK, &handler) != 0)
        return;
    if (handler == keep_local_ptp_ui)
    {
        set_local_gui_hook(1);
        return;
    }
    if (handler != canon_set_ui_lock || !set_local_gui_hook(1))
        return;
    /* Canon returns 19 when it replaces an existing operation handler. */
    int result = ptp_5d4_add_operation(CANON_PTP_SET_UI_LOCK, keep_local_ptp_ui, 0);
    if (result != 19)
    {
        if (result == 0)
            ptp_5d4_add_operation(CANON_PTP_SET_UI_LOCK, canon_set_ui_lock, 0);
        set_local_gui_hook(0);
        return;
    }
    usb_lock_hook_installed = 1;
}

static void save_rawusb_snapshot(void)
{
    if (snapshot_pending)
        return;
    snapshot_pending = 1;
    NotifyBox(3000, "Close ML menu and return to movie Live View");
    uint32_t status[5];
    for (int i = 0; i < 150; i++)
    {
        msleep(100);
        if (gui_menu_shown())
            continue;
        collect_status(status);
        if ((status[1] & 3) != 3)
            continue;
        /* Give the RAW request task time to react to Live View restarting. */
        msleep(500);
        collect_status(status);
        if (gui_menu_shown() || (status[1] & 3) != 3)
            continue;
        save_status(status);
        snapshot_pending = 0;
        NotifyBox(3000, "RAW USB snapshot saved until restart");
        return;
    }
    snapshot_pending = 0;
    NotifyBox(3000, "Snapshot timed out waiting for movie Live View");
}

static struct menu_entry rawusb_menu[] = {
#ifdef USB_COMBINED
    { .name = "Crash recovery", .select = recovery_select, .update = recovery_update,
      .help = "Experimental. Arm one restart this boot after an idle fault.",
      .help2 = "Needs mlv_lite. Cannot recover a stopped scheduler." },
#endif
    { .name = "Test RAW buffer rotation", .priv = test_raw_buffer_rotation,
      .select = run_in_separate_task,
      .help = "Count RAW frame events for two seconds and save ML/LOGS/RAWTRACE.CSV." },
    { .name = "Test RAW DMA scratch copy", .priv = test_raw_dma_small,
      .select = run_in_separate_task,
      .help = "Copy and verify 1 MiB between scratch buffers using Canon HPCopy." },
    { .name = "Test RAW DMA frame size", .priv = test_raw_dma_frame,
      .select = run_in_separate_task,
      .help = "Copy and verify 16 MiB between scratch buffers using Canon HPCopy." },
    { .name = "Trace USB Live View exit", .select = start_usb_trace,
      .help = "Trace for up to 60 seconds. Connect after the armed message and start the host tool." },
    { .name = "Save RAW USB snapshot", .priv = save_rawusb_snapshot,
      .select = run_in_separate_task,
      .help = "Close the ML menu within 15 seconds to capture movie Live View status." },
};

static unsigned int rawusb_init(void)
{
    if (!is_camera("5D4", "1.3.3"))
        return 1;
    rawusb_crc_init();
#ifdef USB_COMBINED
    usb_last_service = usb_valid_mode(usb_last_service);
    usb_default = usb_valid_mode(usb_default);
    usb_service = USB_PTP;
    if (usb_chooser) usb_select_poll(&popup, !!usb_cable_in(), 1, usb_last_service, get_ms_clock());
    files_ready = usb_files_register();
    menu_add("Prefs", usb_prefs, COUNT(usb_prefs));
#endif
    menu_add("Debug", rawusb_menu, COUNT(rawusb_menu));
    usb_boot_start_ms = get_ms_clock();
    set_assert_hook(1);
    register_rawusb();
    enable_usb_local_controls();
    return 0;
}

static unsigned int rawusb_deinit(void)
{
    uint32_t irq = cli();
    int active = rawprobe_running || module_update_in_progress ||
                 !rawusb_probe_replaceable();
#ifdef USB_COMBINED
    active = active || usb_painted || usb_saved || usb_transaction || usb_mounted || usb_blocked() ||
             usb_stream_active() || usb_trace_downloading || usb_trace_state == USB_TRACE_IN_RAM ||
             snapshot_pending || edmac8_poll_active;
#endif
    if (!active) rawusb_stopping = 1;
    sei(irq);
    if (active) return 1;
    set_assert_hook(0);
    if (assert_hook_installed)
        return 1;
    if (rawprobe_module && !rawprobe_running && !module_update_in_progress)
    {
        module_unload(rawprobe_module);
        rawprobe_module = NULL;
        rawprobe_can_unload = NULL;
        rawprobe_poll = NULL;
        rawprobe_run_active = rawprobe_measure;
    }
    if (usb_lock_hook_installed)
    {
        set_local_gui_hook(0);
        if (!restore_ptp_ui_lock())
            return 1;
    }
    if (usb_transition_active || usb_trace_downloading || usb_trace_state == USB_TRACE_IN_RAM)
        return 1;
    edmac8_poll_active = 0;
    stop_edmac8_irq_probe();
    if (registered)
    {
        canon_ptp_handler handler = NULL;
        if (ptp_5d4_find_operation(RAWUSB_OPCODE, &handler) != 0 ||
            handler != rawusb_status || ptp_5d4_remove_operation(RAWUSB_OPCODE, 0) != 0)
            return 1;
        registered = 0;
    }
#ifdef USB_COMBINED
    if (files_ready && !usb_files_remove()) return 1;
    files_ready = 0;
    usb_scratch_release();
    menu_remove("Prefs", usb_prefs, COUNT(usb_prefs));
#endif
    menu_remove("Debug", rawusb_menu, COUNT(rawusb_menu));
    if (usb_trace_data)
    {
        fio_free(usb_trace_data);
        usb_trace_data = NULL;
    }
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(rawusb_init)
    MODULE_DEINIT(rawusb_deinit)
MODULE_INFO_END()

#ifdef USB_COMBINED
MODULE_CONFIGS_START()
    MODULE_CONFIG(usb_last_service)
    MODULE_CONFIG(usb_chooser)
    MODULE_CONFIG(usb_default)
MODULE_CONFIGS_END()
#endif

MODULE_CBRS_START()
#ifdef USB_COMBINED
    MODULE_CBR(CBR_KEYPRESS_RAW, usb_raw_key, 0)
#endif
    MODULE_CBR(CBR_SECONDS_CLOCK, sample_movie_live_view, 0)
    MODULE_CBR(CBR_SHOOT_TASK, release_usb_ui_lock, 0)
    MODULE_CBR(CBR_VSYNC, sample_raw_frame, 0)
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(CANON_PROP_PHYSICAL_CONNECT)
    MODULE_PROPHANDLER(PROP_USBDEVICE_CONNECT)
    MODULE_PROPHANDLER(PROP_LV_ACTION)
    MODULE_PROPHANDLER(PROP_ICU_UILOCK)
MODULE_PROPHANDLERS_END()
