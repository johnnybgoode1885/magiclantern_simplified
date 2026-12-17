/* RAM-only read-only HELLO probe for the MCP vendor opcode. */
#include "dryos.h"
#include "module.h"
#include "ptp.h"
#include "../ptp_5d4.h"

#define MCP_OPCODE 0xA1EC

static volatile int registered;
static volatile int busy;

static int hello_handler(void *unused, struct ptp_context *context, uint32_t opcode,
                         uint32_t session, uint32_t transaction, uint32_t p1,
                         uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    struct ptp_msg response = {
        .id = PTP_RC_OK,
        .session = session,
        .transaction = transaction,
        .param_count = 0,
    };
    static const char hello[] =
        "{\"magic\":\"MLMP\",\"major\":1,\"minor\":0,\"probe\":\"mcphello\",\"platform\":\"5D4.133\",\"read_only\":true}";
    (void)unused;
    (void)opcode;
    (void)p2;
    (void)p3;
    (void)p4;
    (void)p5;
    if (!context || !context->send_resp) return 1;
    if (busy) {
        response.id = PTP_RC_ERROR;
        return context->send_resp(context->handle, &response);
    }
    busy = 1;
    if (p1 != 0) response.id = PTP_RC_ERROR;
    else if (!context->send_data ||
             context->send_data(context->handle, (void *)hello, (int)sizeof(hello) - 1,
                                (int)sizeof(hello) - 1, 0, 0, 0))
        response.id = PTP_RC_ERROR;
    busy = 0;
    return context->send_resp(context->handle, &response);
}

static unsigned int mcphello_init(void)
{
    canon_ptp_handler handler = NULL;
    int result;
    if (!is_camera("5D4", "1.3.3")) return 1;
    result = ptp_5d4_find_operation(MCP_OPCODE, &handler);
    registered = (result == 25 && ptp_5d4_add_operation(MCP_OPCODE, hello_handler, 0) == 0);
    return registered ? 0 : 1;
}

static unsigned int mcphello_deinit(void)
{
    canon_ptp_handler handler = NULL;
    {
        int spins = 0;
        while (busy && spins++ < 50) msleep(10);
        if (busy) return 1;
    }
    if (registered && ptp_5d4_find_operation(MCP_OPCODE, &handler) == 0 && handler == hello_handler)
        ptp_5d4_remove_operation(MCP_OPCODE, 0);
    registered = 0;
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(mcphello_init)
    MODULE_DEINIT(mcphello_deinit)
MODULE_INFO_END()
