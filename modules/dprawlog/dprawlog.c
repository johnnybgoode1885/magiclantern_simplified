#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <fio-ml.h>
#include <lens.h>
#include <propvalues.h>
#include <ptp.h>
#include <shoot.h>
#include <stddef.h>

#include "../ptp_5d4.h"
#include "gain_trial.h"
#include "trace.h"

#define WINDOW_MS 90000
#define SIO_PRE  0x7538
#define SIO_POST 0x753C
#define SIO_CONTEXT 0x7540
#define DPRAW_OPCODE 0xA1EF
#define REMOTE_MAGIC 0x31525044 /* DPR1 */

enum { REMOTE_IDLE, REMOTE_QUEUED, REMOTE_BUSY, REMOTE_DONE, REMOTE_FAILED };
enum { GET_STATUS, CAPTURE_ONE, RESTORE_SETTINGS, CAPTURE_FIELD, GET_FIELD_RESULT };
enum { BAD_MODE = 1, ISO_FAILED, DPRAW_FAILED, OBSERVER_BUSY, SHOT_FAILED,
       FILE_COUNTER_STALLED, LOG_FAILED, FIELD_NOT_OBSERVED, FIELD_RESTORE_FAILED };

static uint32_t (*const get_dpraw)(void) = (void *)0xFE4B041B;
static void (*const set_dpraw)(uint32_t) = (void *)0xFE4B0409;

struct remote_job {
    volatile uint32_t state;
    uint32_t ticket, command, iso, dpraw, trace;
    uint32_t error, number, folder, trace_number;
};

static struct remote_job remote;
static struct gain_trial gain;
static struct field_result {
    uint32_t ticket, field, patch_error, stock_error;
    uint32_t changed, patch_complete, ram_restored, stock_complete;
    uint32_t patch_number, patch_folder, patch_trace;
    uint32_t stock_number, stock_folder, stock_trace;
} field_result;
static volatile int ptp_busy;
static int ptp_registered;

static struct trace_header header;
static struct trace_record records[TRACE_MAX_LISTS];
static uint32_t started_ms, elapsed_ms;
static volatile int armed, save_requested, save_busy;
static int last_file = -1;

/* The Canon bus callbacks and ML menu run on the main ARM core. */
static uint32_t trace_lock(void)
{
    uint32_t irq = cli();
    asm volatile ("" ::: "memory");
    return irq;
}

static void trace_unlock(uint32_t irq)
{
    asm volatile ("" ::: "memory");
    sei(irq);
}

static uint32_t trace_begin(uint32_t context, const volatile uint32_t *source, uint32_t bus)
{
    if (context || (bus != 1 && bus != 2))
        return 0;

    uint32_t irq = trace_lock();
    if (!armed) {
        trace_unlock(irq);
        return 0;
    }
    uint32_t address = (uint32_t)(uintptr_t)source;
    if (!trace_address_valid(address)) {
        header.invalid++;
        trace_unlock(irq);
        return 0;
    }
    if (header.count == TRACE_MAX_LISTS) {
        header.dropped++;
        trace_unlock(irq);
        return 0;
    }

    struct trace_record *record = &records[header.count++];
    record->bus = bus;
    record->dpraw = MEM(0x4CBC);
    record->address = address;
    record->ms = elapsed_ms;
    uint32_t end = address < 0x80000000 ? ((address & 0x40000000) | 0x3FFFFFFC)
                                       : 0xFFFFFFFC;
    int terminated = trace_copy(record, source, (end - address) / 4);
    if (!terminated)
        header.truncated++;
    uint32_t cookie = terminated ? header.count : 0;
    if (gain.phase && cookie && bus == 2 && record->dpraw == 1 && record->count == 4 &&
        header.still_ife && address == header.still_ife + 0x428 && address < 0x80000000)
        gain_begin(&gain, (volatile uint32_t *)source, record->words, cookie);
    trace_unlock(irq);
    return cookie;
}

static uint32_t trace_end(uint32_t context, const volatile uint32_t *end, uint32_t cookie,
                          uint32_t bus)
{
    if (context || !cookie || cookie > TRACE_MAX_LISTS)
        return 0;
    uint32_t irq = trace_lock();
    if (armed && cookie <= header.count) {
        struct trace_record *record = &records[cookie - 1];
        record->complete = trace_finished(record, bus, (uint32_t)(uintptr_t)end);
        if (gain.phase)
            gain_end(&gain, cookie, record->complete);
    }
    trace_unlock(irq);
    return 0;
}

static void disarm(void)
{
    uint32_t irq = trace_lock();
    gain_restore_ram(&gain);
    armed = 0;
    if (MEM(SIO_PRE) == (uintptr_t)trace_begin)
        MEM(SIO_PRE) = 0;
    if (MEM(SIO_POST) == (uintptr_t)trace_end)
        MEM(SIO_POST) = 0;
    trace_unlock(irq);
}

static int start_trace(void)
{
    if (lv || is_movie_mode() || armed || save_requested || save_busy || header.count)
        return 0;
    uint32_t irq = trace_lock();
    if (MEM(SIO_PRE) || MEM(SIO_POST) || MEM(SIO_CONTEXT)) {
        trace_unlock(irq);
        return 0;
    }
    header = (struct trace_header){
        .magic = TRACE_MAGIC,
        .still_cmos = MEM(0x4CD4), .still_ife = MEM(0x4CD8), .mode_ife = MEM(0x7558),
    };
    started_ms = get_ms_clock();
    elapsed_ms = 0;
    armed = 1;
    MEM(SIO_POST) = (uintptr_t)trace_end;
    MEM(SIO_PRE) = (uintptr_t)trace_begin;
    trace_unlock(irq);
    return 1;
}

static MENU_SELECT_FUNC(arm_trace)
{
    (void)priv;
    (void)delta;
    if (remote.state == REMOTE_BUSY || remote.state == REMOTE_QUEUED || !start_trace())
        NotifyBox(3000, "DPRAW trace unavailable. Use OVF and save any pending trace.");
    else
        NotifyBox(3000, "DPRAW trace armed. Close menu and take one still.");
}

static int save_trace(void)
{
    char path[32];
    FIO_CreateDirectory("ML/LOGS");
    for (int number = 0; number < 1000; number++) {
        uint32_t existing;
        snprintf(path, sizeof(path), "ML/LOGS/DP%03d.DPL", number);
        if (FIO_GetFileSize(path, &existing) == 0)
            continue;
        FILE *file = FIO_CreateFile(path);
        if (!file)
            return -1;
        uint32_t size = sizeof(header);
        int ok = FIO_WriteFile(file, &header, size) == (int)size;
        for (uint32_t i = 0; i < header.count && ok; i++) {
            int length = offsetof(struct trace_record, words) + 4 * records[i].count;
            ok = FIO_WriteFile(file, &records[i], length) == length;
            size += length;
        }
        FIO_CloseFile(file);
        return ok && FIO_GetFileSize(path, &existing) == 0 && existing == size ? number : -1;
    }
    return -1;
}

static MENU_SELECT_FUNC(request_save)
{
    (void)priv;
    (void)delta;
    if (!save_busy && remote.state != REMOTE_QUEUED && remote.state != REMOTE_BUSY) {
        disarm();
        save_requested = 1;
    }
}

static MENU_UPDATE_FUNC(save_status)
{
    (void)entry;
    if (save_requested)
        MENU_SET_RINFO("close menu to save");
    else if (armed)
        MENU_SET_RINFO("armed, %d lists", (int)header.count);
    else if (header.count)
        MENU_SET_RINFO("%d lists to save", (int)header.count);
    else if (last_file >= 0)
        MENU_SET_RINFO("DP%03d.DPL", last_file);
}

static int camera_ready(void)
{
    return !ml_shutdown_requested && !lv && !is_movie_mode() && !gui_menu_shown() && job_state_ready_to_take_pic() &&
           !armed && !save_requested && !save_busy;
}

static uint32_t capture_remote_frame(void)
{
    remote.number = 0;
    remote.folder = 0;
    remote.trace_number = UINT32_MAX;
    struct card_info *card = get_shooting_card();
    if (!card || !camera_ready() || header.count || shooting_mode != SHOOTMODE_M || drive_mode != 0)
        return BAD_MODE;
    if (remote.command == CAPTURE_FIELD && (lens_info.raw_iso != ISO_100 || get_dpraw() != 1))
        return BAD_MODE;
    int previous = card->file_number;
    if (remote.trace && !start_trace())
        return OBSERVER_BUSY;
    int failed = take_a_pic(0);
    for (int wait = 0; !failed && previous == card->file_number && wait < 100; wait++)
        msleep(50);
    if (remote.trace)
        disarm();
    if (failed || card->file_number == previous)
        return failed ? SHOT_FAILED : FILE_COUNTER_STALLED;
    remote.number = card->file_number;
    remote.folder = card->folder_number;
    if (remote.trace) {
        int file = header.count ? save_trace() : -1;
        if (file < 0)
            return LOG_FAILED;
        last_file = file;
        header.count = 0;
        remote.trace_number = file;
    }
    return 0;
}

static uint32_t run_field(void)
{
    /* No exposure or DPRAW property changes in this test command. */
    if (!camera_ready() || lens_info.raw_iso != ISO_100 || get_dpraw() != 1)
        return BAD_MODE;
    if (field_result.field) {
        gain.field = field_result.field - 1;
        gain.phase = GAIN_PATCH;
        field_result.patch_error = capture_remote_frame();
        field_result.patch_number = remote.number;
        field_result.patch_folder = remote.folder;
        field_result.patch_trace = remote.trace_number;
        field_result.changed = gain.changed;
        field_result.ram_restored = gain.ram_restored;
        field_result.patch_complete = gain.patch_complete;
        gain.phase = GAIN_NONE;
        if (!gain.changed)
            return field_result.patch_error ? field_result.patch_error : FIELD_NOT_OBSERVED;

        /* Replay through normal Canon still setup. The shutter may already have
         * run even if file save failed, so restore after any observed patch.
         * A failed patched trace is reported and may be lost to make room here. */
        header.count = 0;
    }

    gain.phase = GAIN_STOCK;
    field_result.stock_error = capture_remote_frame();
    gain.phase = GAIN_NONE;
    field_result.stock_number = remote.number;
    field_result.stock_folder = remote.folder;
    field_result.stock_trace = remote.trace_number;
    field_result.stock_complete = gain.stock_complete;
    if (gain.changed && (!gain.ram_restored || !gain.stock_complete))
        return FIELD_RESTORE_FAILED;
    if (field_result.patch_error || field_result.stock_error)
        return field_result.patch_error ? field_result.patch_error : field_result.stock_error;
    if (!gain.stock_complete || (field_result.field && !gain.patch_complete))
        return FIELD_NOT_OBSERVED;
    return 0;
}

static uint32_t run_remote(void)
{
    if (remote.command == CAPTURE_FIELD)
        return run_field();
    if (!camera_ready() || (remote.command == CAPTURE_ONE &&
        (header.count || shooting_mode != SHOOTMODE_M || drive_mode != 0)))
        return BAD_MODE;

    /* The Canon menu setter uses property 0x8004006F. Its getter is a cache.
     * The host checks the effective DPRAW value in each resulting CR2. */
    if (get_dpraw() != remote.dpraw) {
        set_dpraw(remote.dpraw);
        msleep(300);
    }
    if (get_dpraw() != remote.dpraw)
        return DPRAW_FAILED;
    if (lens_info.raw_iso != remote.iso && !lens_set_rawiso(remote.iso))
        return ISO_FAILED;
    if (lens_info.raw_iso != remote.iso)
        return ISO_FAILED;
    return remote.command == RESTORE_SETTINGS ? 0 : capture_remote_frame();
}

static int remote_handler(void *unused, struct ptp_context *ctx, uint32_t opcode,
                          uint32_t session, uint32_t transaction, uint32_t command,
                          uint32_t ticket, uint32_t iso, uint32_t dpraw, uint32_t trace)
{
    (void)unused;
    (void)opcode;
    struct ptp_msg response = { .id = PTP_RC_OK, .session = session, .transaction = transaction };
    if (!ctx || !ctx->send_resp)
        return 1;
    ptp_busy = 1;
    if (command == GET_STATUS && !ticket && !iso && !dpraw && !trace) {
        uint32_t irq = trace_lock();
        uint32_t data[] = {REMOTE_MAGIC, remote.state, remote.ticket, remote.error,
                           remote.number, remote.folder, remote.trace_number,
                           lens_info.raw_iso, get_dpraw()};
        trace_unlock(irq);
        if (!ctx->send_data || ctx->send_data(ctx->handle, data, sizeof(data), sizeof(data), 0, 0, 0))
            response.id = PTP_RC_ERROR;
    } else if (command == GET_FIELD_RESULT && !ticket && !iso && !dpraw && !trace) {
        uint32_t irq = trace_lock();
        struct field_result result = field_result;
        trace_unlock(irq);
        if (!ctx->send_data || ctx->send_data(ctx->handle, &result, sizeof(result), sizeof(result), 0, 0, 0))
            response.id = PTP_RC_ERROR;
    } else if ((GAIN_TRIAL_AVAILABLE && command == CAPTURE_FIELD && iso <= 4 && !dpraw && !trace) ||
               (dpraw <= 1 && ((command == CAPTURE_ONE && trace <= 1 &&
               (iso == ISO_100 || iso == ISO_200 || iso == ISO_800)) ||
               (command == RESTORE_SETTINGS && !trace && (iso == 0 || (iso >= ISO_100 && iso <= 160)))))) {
        uint32_t irq = trace_lock();
        if (ticket <= remote.ticket || remote.state == REMOTE_QUEUED || remote.state == REMOTE_BUSY ||
            (gain.changed && (!gain.ram_restored || !gain.stock_complete))) {
            response.id = PTP_RC_ERROR;
        } else {
            if (command == CAPTURE_FIELD) {
                gain = (struct gain_trial){0};
                field_result = (struct field_result){ .ticket = ticket, .field = iso,
                    .patch_trace = UINT32_MAX, .stock_trace = UINT32_MAX };
                trace = 1;
            }
            remote = (struct remote_job){ .state = REMOTE_QUEUED, .command = command, .ticket = ticket,
                                          .iso = iso, .dpraw = dpraw, .trace = trace,
                                          .trace_number = UINT32_MAX };
        }
        trace_unlock(irq);
    } else {
        response.id = PTP_RC_ParameterNotSupported;
    }
    int result = ctx->send_resp(ctx->handle, &response);
    ptp_busy = 0;
    return result;
}

static unsigned int poll(unsigned int context)
{
    (void)context;
    if (remote.state == REMOTE_QUEUED) {
        uint32_t irq = trace_lock();
        remote.state = REMOTE_BUSY;
        trace_unlock(irq);
        uint32_t error = run_remote();
        irq = trace_lock();
        remote.error = error;
        remote.state = error ? REMOTE_FAILED : REMOTE_DONE;
        trace_unlock(irq);
    }
    if (armed) {
        uint32_t now = get_ms_clock();
        uint32_t irq = trace_lock();
        if (armed)
            elapsed_ms = now - started_ms;
        int stop = armed && (elapsed_ms >= WINDOW_MS || lv || is_movie_mode());
        trace_unlock(irq);
        if (stop)
            disarm();
    }
    if (save_requested && !gui_menu_shown()) {
        save_busy = 1;
        save_requested = 0;
        if (header.count) {
            last_file = save_trace();
            if (last_file >= 0) {
                header.count = 0;
                NotifyBox(4000, "DPRAW trace saved: DP%03d.DPL", last_file);
            } else {
                NotifyBox(4000, "DPRAW trace write failed. Retry Save.");
            }
        } else {
            NotifyBox(4000, "DPRAW trace: no command lists recorded");
        }
        save_busy = 0;
    }
    return CBR_RET_CONTINUE;
}

static struct menu_entry menu[] = {
    { .name = "Arm DPRAW trace", .select = arm_trace,
      .help = "Close menu and take one optical-viewfinder still within 90 s." },
    { .name = "Save DPRAW trace", .select = request_save, .update = save_status,
      .help = "Wait for the card light to go out. Select and close the menu." },
};

static unsigned int init(void)
{
    if (!is_camera("5D4", "1.3.3") || MEM(0xFE4C9894) != 0xB1236A73 ||
        MEM(0xFE4C9C8C) != 0x2202B123 || MEM(0xFE4C9D3C) != 0xB1256ABD)
        return 1;
    menu_add("Debug", menu, COUNT(menu));
    canon_ptp_handler existing = NULL;
    if (MEM(0xFE4B0408) == 0x22044995 && MEM(0xFE4B06F0) == 0x8004005F &&
        ptp_5d4_find_operation(DPRAW_OPCODE, &existing) == 25)
        ptp_registered = ptp_5d4_add_operation(DPRAW_OPCODE, remote_handler, 0) == 0;
    return 0;
}

static unsigned int deinit(void)
{
    if (ptp_registered) {
        canon_ptp_handler existing = NULL;
        if (ptp_5d4_find_operation(DPRAW_OPCODE, &existing) == 0 && existing == remote_handler)
            ptp_5d4_remove_operation(DPRAW_OPCODE, 0);
        ptp_registered = 0;
    }
    disarm();
    save_requested = 0;
    if (ptp_busy || remote.state == REMOTE_BUSY)
        return 1;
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
