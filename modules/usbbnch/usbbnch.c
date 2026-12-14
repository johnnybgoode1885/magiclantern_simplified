#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "propvalues.h"
#include "mem.h"
#include "timer.h"
#include "send.h"
#include <string.h>
#include "tasks.h"
#include "tskmon.h"
#include "reuse.h"

typedef int (*handler_t)(void *, struct ptp_context *, uint32_t, uint32_t, uint32_t, uint32_t);
extern int ptp_5d4_find_operation(uint32_t opcode, handler_t *handler);
extern int ptp_5d4_add_operation(uint32_t opcode, handler_t handler, int notify);
extern int ptp_5d4_remove_operation(uint32_t opcode, int notify);
static volatile int busy;

static int bench(void *unused, struct ptp_context *ctx, uint32_t opcode,
                 uint32_t session, uint32_t transaction, uint32_t page)
{
    if (!ctx || !ctx->send_resp) return 1;
    struct ptp_msg r = {.id = PTP_RC_GeneralError, .session = session, .transaction = transaction};
    if (busy) return ctx->send_resp(ctx->handle, &r);
    busy = 1;
    if (page == BENCH_MAGIC)
    {
        r.param[0] = BENCH_MAGIC;
        r.param[1] = 1;
        r.param[2] = (uintptr_t)ctx->send_data;
        r.param[3] = !!RECORDING;
        r.param[4] = !!lv;
        r.param_count = 5;
        r.id = PTP_RC_OK;
    }
    else if (page == REUSE + 15)
    {
        r.param[0] = REUSE;
        r.param[1] = 2;
        r.param[2] = capacity;
        r.param[3] = !!RECORDING;
        r.param[4] = !!lv;
        r.param_count = 5;
        r.id = PTP_RC_OK;
    }
    else if ((page >> 16) == (REUSE >> 16) ? reuse_request(ctx, page, &r) : bench_send(ctx, page, &r))
        r.id = PTP_RC_OK;
    int rc = ctx->send_resp(ctx->handle, &r);
    busy = 0;
    return rc;
}

static unsigned int bench_init(void)
{
    handler_t handler = NULL;
    if (!is_camera("5D4", "1.3.3") || ptp_5d4_find_operation(BENCH_OP, &handler) != 25)
        return 1;
    return ptp_5d4_add_operation(BENCH_OP, bench, 0) != 0;
}

static unsigned int bench_deinit(void)
{
    handler_t handler = NULL;
    if (busy) return 1;
    release_source();
    if (!ptp_5d4_find_operation(BENCH_OP, &handler) && handler == bench)
        return ptp_5d4_remove_operation(BENCH_OP, 0) != 0;
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(bench_init)
    MODULE_DEINIT(bench_deinit)
MODULE_INFO_END()
