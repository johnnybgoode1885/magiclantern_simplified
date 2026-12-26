#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "ptp.h"
#include "tasks.h"
#include "config.h"
#include "property.h"
#include "../ptp_5d4.h"
#include "mcp.h"
#include "mcp_priv.h"

static volatile int registered;
static volatile int handler_busy;
static volatile int worker_in_poll;
static volatile int worker_executing;
static volatile int worker_run;
static volatile int worker_alive;
static int menu_added;
static int worker_created;
static volatile int worker_started;
static CONFIG_INT("mcp.usb.writes", mcp_menu_writes, 0);
static CONFIG_INT("mcp.usb.confirm", mcp_menu_confirm, 1);
/* Scratch for discarding a refused OUT data phase; requests are received
 * straight into their slot. */
static uint8_t drainbuf[512] __attribute__((aligned(32)));
static uint8_t txbuf[MCP_FRAME_HEADER + MCP_JSON_MAX];

static int mcp_recv(struct ptp_context *ctx, uint8_t *buf, uint32_t len)
{
    uint32_t got;
    if (!ctx || !ctx->get_data_size || !ctx->recv_data) return -1;
    got = (uint32_t)ctx->get_data_size(ctx->handle);
    if (got != len) return -1;
    if (ctx->recv_data(ctx->handle, buf, len, 0, 0)) return -1;
    return 0;
}

static void mcp_drain(struct ptp_context *ctx)
{
    uint32_t left;
    if (!ctx || !ctx->get_data_size || !ctx->recv_data) return;
    left = (uint32_t)ctx->get_data_size(ctx->handle);
    while (left) {
        uint32_t n = left > sizeof(drainbuf) ? (uint32_t)sizeof(drainbuf) : left;
        if (ctx->recv_data(ctx->handle, drainbuf, n, 0, 0)) return;
        left -= n;
    }
}

static int mcp_send(struct ptp_context *ctx, const uint8_t *buf, uint32_t len)
{
    if (!ctx || !ctx->send_data) return -1;
    if (len == 0) return 0;
    if (ctx->send_data(ctx->handle, (void *)buf, (int)len, (int)len, 0, 0, 0)) return -1;
    return 0;
}

/* Clear busy only after the response: deinit frees this code once busy drops. */
static int mcp_respond(struct ptp_context *context, struct ptp_msg *response)
{
    int r = context->send_resp(context->handle, response);
    handler_busy = 0;
    return r;
}

static int mcp_handler(void *unused, struct ptp_context *context, uint32_t opcode,
                       uint32_t session, uint32_t transaction, uint32_t p1,
                       uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    struct ptp_msg response = {
        .id = PTP_RC_OK,
        .session = session,
        .transaction = transaction,
        .param_count = 0,
    };
    uint32_t out_len = 0;
    uint32_t rc = PTP_RC_OK;
    const uint8_t *reply = txbuf;
    int wr;
    (void)unused;
    (void)opcode;
    if (!context || !context->send_resp) return 1;
    if (handler_busy) {
        if (p1 == MCP_SUB_SUBMIT || p1 == MCP_SUB_BULK_WRITE) mcp_drain(context);
        response.id = PTP_RC_ERROR;
        return context->send_resp(context->handle, &response);
    }
    /* Raise busy before reading mcp_unloading: deinit sets unloading and then
     * reads busy, so one side always sees the other. */
    handler_busy = 1;
    if (mcp_unloading) {
        if (p1 == MCP_SUB_SUBMIT || p1 == MCP_SUB_BULK_WRITE) mcp_drain(context);
        response.id = PTP_RC_ERROR;
        return mcp_respond(context, &response);
    }
    if (worker_in_poll || (worker_executing && p1 != MCP_SUB_FETCH && p1 != MCP_SUB_CANCEL)) {
        if (p1 == MCP_SUB_SUBMIT || p1 == MCP_SUB_BULK_WRITE) mcp_drain(context);
        response.id = PTP_RC_BUSY;
        return mcp_respond(context, &response);
    }
    mcp_core_lock = 1;
    /* The menu profile is saved and stays in force; lease expiry only drops grants and owned resources.
     * A running tool keeps the profile it started with. */
    if (!worker_executing) {
        mcp_expired_lock = 0;
        mcp_confirm_each = mcp_menu_confirm ? 1 : 0;
        plat_set_writes_unlocked(mcp_menu_writes > 0 ? 1 : 0);
        plat_set_profile(mcp_menu_writes);
        mcp_menu_profile = plat_profile();
    }

    if (p1 == MCP_SUB_SUBMIT) {
        uint32_t rx_rc = PTP_RC_ERROR;
        uint8_t *in = (uint8_t *)mcp_submit_begin(p2, p3, &rx_rc);
        if (!in || mcp_recv(context, in, p3) < 0) {
            /* Host already queued an OUT data phase; drain leftovers before the response. */
            mcp_drain(context);
            if (in) mcp_submit_end(p2, 0, 0);
            response.id = in ? PTP_RC_ERROR : rx_rc;
            mcp_core_lock = 0;
            return mcp_respond(context, &response);
        }
        mcp_submit_end(p2, p3, 1);
        wr = 0;
    } else if (p1 == MCP_SUB_BULK_WRITE) {
        uint32_t rx_rc = PTP_RC_ERROR;
        uint8_t *in = mcp_bulk_rx(p5, &rx_rc);
        if (!in || mcp_recv(context, in, p5) < 0) {
            mcp_drain(context);
            response.id = in ? PTP_RC_ERROR : rx_rc;
            mcp_core_lock = 0;
            return mcp_respond(context, &response);
        }
        wr = mcp_wire_ex(p1, p2, p3, p4, p5, in, p5, txbuf, sizeof(txbuf), &out_len, &reply, &rc);
    } else {
        wr = mcp_wire_ex(p1, p2, p3, p4, p5, NULL, 0, txbuf, sizeof(txbuf), &out_len, &reply, &rc);
        if (wr == 0 && out_len &&
            (p1 == MCP_SUB_HELLO || p1 == MCP_SUB_FETCH || p1 == MCP_SUB_BULK_READ || p1 == MCP_SUB_POLL_EVENTS)) {
            if (mcp_send(context, reply, out_len) < 0) rc = PTP_RC_ERROR;
        } else if (wr == 0 && p1 == MCP_SUB_BULK_READ && out_len == 0) {
            if (mcp_send(context, txbuf, 0) < 0) rc = PTP_RC_ERROR;
            if (context->send_data) context->send_data(context->handle, txbuf, 0, 0, 0, 0, 0);
        }
    }
    if (wr < 0) response.id = rc ? rc : PTP_RC_ERROR;
    else response.id = rc;
    mcp_core_lock = 0;
    return mcp_respond(context, &response);
}

static void mcp_worker(void *arg)
{
    (void)arg;
    worker_alive = 1;
    worker_started = 1;
    while (worker_run) {
        const char *req = NULL;
        int slot = -1;
        int len = 0;
        int out_len = 0;
        if (!mcp_core_lock && !handler_busy) {
            worker_in_poll = 1;
            if (!handler_busy && !mcp_unloading) {
                mcp_worker_housekeeping();
                if (mcp_worker_claim(&req, &len, &slot)) {
                    /* Raise executing before dropping in_poll: the handler must never
                     * see both clear while a claimed request is about to run. */
                    worker_executing = 1;
                    worker_in_poll = 0;
                    /* Reply in place: mcp_jsonrpc copies what it needs from the request first. */
                    mcp_jsonrpc(req, len, (char *)req, MCP_JSON_MAX, &out_len);
                    worker_executing = 0;
                    for (;;) {
                        while (handler_busy) msleep(1);
                        worker_in_poll = 1;
                        if (!handler_busy) {
                            mcp_worker_complete(slot, req, out_len);
                            break;
                        }
                        worker_in_poll = 0;
                    }
                }
            }
            worker_in_poll = 0;
        }
        msleep(mcp_worker_delay_ms());
    }
    worker_alive = 0;
}


static void mcp_unregister(void)
{
    canon_ptp_handler handler = NULL;
    if (registered && ptp_5d4_find_operation(MCP_OPCODE, &handler) == 0 && handler == mcp_handler)
        ptp_5d4_remove_operation(MCP_OPCODE, 0);
    registered = 0;
}

static MENU_SELECT_FUNC(mcp_toggle_writes)
{
    (void)priv;
    if (plat_ui_recent()) return;           /* only a hand on the camera may do this */
    mcp_menu_writes = (mcp_menu_writes + 1) % 5;
    mcp_expired_lock = 0;
    plat_set_writes_unlocked(mcp_menu_writes > 0);
    mcp_confirm_each = mcp_menu_confirm ? 1 : 0;
    plat_set_profile(mcp_menu_writes);
}

static MENU_UPDATE_FUNC(mcp_update_writes)
{
    MENU_SET_VALUE(mcp_menu_writes == 0 ? "OFF" : mcp_menu_writes == 1 ? "WRITE" : mcp_menu_writes == 2 ? "DELETE" : mcp_menu_writes == 3 ? "MAINT" : "RAM");
    MENU_SET_HELP("Local MCP profile, saved with ML settings. WRITE, DELETE, MAINT and RAM are separate.");
}

static MENU_SELECT_FUNC(mcp_toggle_confirm_each)
{
    (void)priv;
    if (plat_ui_recent()) return;           /* only a hand on the camera may do this */
    mcp_menu_confirm = !mcp_menu_confirm;
    mcp_confirm_each = mcp_menu_confirm;
    mcp_priv_confirm = 0;
}

static MENU_UPDATE_FUNC(mcp_update_confirm_each)
{
    MENU_SET_VALUE(mcp_menu_confirm ? "ON" : "OFF");
    MENU_SET_HELP(mcp_menu_confirm ? "Each destructive MCP call needs MCP confirm next. Saved."
                                   : "Destructive MCP calls need only host approval and a grant. Saved.");
}

static MENU_SELECT_FUNC(mcp_confirm_priv)
{
    (void)priv;
    if (plat_ui_recent()) return;           /* only a hand on the camera may do this */
    mcp_priv_confirm = 1;
}

static MENU_UPDATE_FUNC(mcp_update_confirm)
{
    MENU_SET_VALUE(mcp_priv_confirm ? "ARMED" : "IDLE");
    MENU_SET_HELP("Arm one privileged MCP operation. The model cannot set this.");
}

int mcp_menu_own(const void *priv)
{
    return priv == &mcp_menu_writes || priv == &mcp_menu_confirm || priv == &mcp_priv_confirm;
}

static struct menu_entry mcp_menu[] = {
    {
        .name = "MCP USB writes",
        .priv = &mcp_menu_writes,
        .select = mcp_toggle_writes,
        .update = mcp_update_writes,
        .help = "Unlock privileged MCP operations. Remembered across restarts.",
    },
    {
        .name = "MCP confirm next",
        .priv = &mcp_priv_confirm,
        .select = mcp_confirm_priv,
        .update = mcp_update_confirm,
        .help = "Local confirmation for the next privileged operation.",
    },
    {
        .name = "MCP confirm each",
        .priv = &mcp_menu_confirm,
        .select = mcp_toggle_confirm_each,
        .update = mcp_update_confirm_each,
        .help = "Require MCP confirm next for every destructive call.",
    },
};

static unsigned int mcpusb_init(void)
{
    canon_ptp_handler handler = NULL;
    int result;
    if (!is_camera("5D4", "1.3.3")) return 1;
    mcp_init();
    if (mcp_menu_writes < 0 || mcp_menu_writes > 4) mcp_menu_writes = 0;
    plat_set_writes_unlocked(mcp_menu_writes > 0);
    plat_set_profile(mcp_menu_writes);
    result = ptp_5d4_find_operation(MCP_OPCODE, &handler);
    registered = (result == 0 && handler == mcp_handler) ||
                 (result == 25 && ptp_5d4_add_operation(MCP_OPCODE, mcp_handler, 0) == 0);
    if (!registered) { mcp_clear_grant_key(); return 1; }
    worker_run = 1;
    /* Deepest measured worker path (-fstack-usage): mcp_jsonrpc -> mcp_svc_canon,
     * about 10 KB before Canon property and FIO frames. */
    {
        uint32_t task = task_create("mcp_worker", 0x1c, 0x8000, mcp_worker, 0);
        int waited = 0;
        if (!task || (task & 1)) {
            worker_run = 0;
            mcp_unregister();
            mcp_shutdown();
            return 1;
        }
        worker_created = 1;
        while (!worker_alive && waited < 10000) {
            msleep(20);
            waited += 20;
        }
    }
    if (!worker_alive) {
        /* The task exists but has not run yet; failing the load would free code it
         * is about to execute. Stay resident and inert instead. */
        worker_run = 0;
        mcp_unloading = 1;
        mcp_unregister();
        return 0;
    }
    menu_add("MCP", mcp_menu, COUNT(mcp_menu));
    menu_added = 1;
    return 0;
}

static unsigned int mcpusb_deinit(void)
{
    int spins = 0;
    /* A created worker that never ran would start inside freed code. */
    if (worker_created && !worker_started) return 1;
    mcp_unloading = 1;
    /* Do not retire the worker between admission and a late start or
     * while it is responsible for enforcing the recording deadline. */
    if (handler_busy || worker_in_poll || worker_executing ||
        mcp_video_start_pending || (mcp_recording_owned && plat_is_recording())) {
        mcp_unloading = 0;
        return 1;
    }
    worker_run = 0;
    while (worker_alive && spins++ < 100) msleep(20);
    if (worker_alive) {
        worker_run = 1;
        mcp_unloading = 0;
        return 1;
    }
    mcp_unregister();
    /* Let a handler that entered before removal, and the worker's return path,
     * leave module code before the image is freed. */
    msleep(100);
    spins = 0;
    while (handler_busy && spins++ < 100) msleep(20);
    if (handler_busy) return 1;
    if (menu_added) menu_remove("MCP", mcp_menu, COUNT(mcp_menu));
    menu_added = 0;
    mcp_release_owned();
    mcp_shutdown();
    return 0;
}

/* The camera reports each finished focus motor step here. */
volatile unsigned mcp_focus_done_events;
PROP_HANDLER(PROP_LV_FOCUS_DONE)
{
    mcp_focus_done_events++;
}

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_LV_FOCUS_DONE)
MODULE_PROPHANDLERS_END()

MODULE_INFO_START()
    MODULE_INIT(mcpusb_init)
    MODULE_DEINIT(mcpusb_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(mcp_menu_writes)
    MODULE_CONFIG(mcp_menu_confirm)
MODULE_CONFIGS_END()
