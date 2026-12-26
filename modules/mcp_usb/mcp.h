#ifndef MCP_H
#define MCP_H

#include <stdint.h>
#include <stddef.h>

#define MCP_WIRE_MAJOR 1
#define MCP_WIRE_MINOR 0
#define MCP_OPCODE 0xA1EC
#define MCP_JSON_MAX 16384
#define MCP_FRAME_HEADER 24
#define MCP_JSON_NEST 16
#define MCP_JSON_TOKENS 1024
#define MCP_SLOTS 2
#define MCP_JOBS 8
#define MCP_HANDLES 8
#define MCP_EVENTS 64
#define MCP_BULK_CHUNK 65536
#define MCP_RAM_ONE 65536
#define MCP_RAM_ALL 262144
#define MCP_RAM_OBJS 8
#define MCP_PATH_MAX 128
#define MCP_NAME_MAX 64
#define MCP_ID_MAX 40
#define MCP_STAGE_MAX 65536
/* One Live View / preview frame may exceed STAGE_MAX; allocated on the handle blob. */
#define MCP_LV_FRAME_MAX (2 * 1024 * 1024)
#define MCP_FILE_STAGE_MAX 1048576
/* A new file is streamed to staging and renamed; it is never combined in place. */
#define MCP_FILE_CREATE_MAX 67108864
#define MCP_LOGS 32
#define MCP_NONCE 32

#define MCP_SUB_HELLO 0
#define MCP_SUB_SUBMIT 1
#define MCP_SUB_FETCH 2
#define MCP_SUB_ACK 3
#define MCP_SUB_BULK_WRITE 4
#define MCP_SUB_BULK_READ 5
#define MCP_SUB_POLL_EVENTS 6
#define MCP_SUB_CANCEL 7
#define MCP_SUB_GOODBYE 8

#define MCP_ST_PENDING 0
#define MCP_ST_COMPLETE 1
#define MCP_ST_ERROR 2

#define PTP_RC_OK 0x2001
#define PTP_RC_ERROR 0x2002
#define PTP_RC_PARAM 0x2006
#define PTP_RC_BUSY 0x2019

void mcp_release_owned(void);
void mcp_touch_lease(void);
void mcp_expire_lease(void);
extern int mcp_lease_last_ms;
extern int mcp_host_profile;
extern int mcp_host_signed_profile;
void mcp_init(void);
void mcp_reset(void);
void mcp_shutdown(void);
void mcp_expire_keepawake(void);
void mcp_worker_housekeeping(void);
#ifdef MCP_HOST
void mcp_worker_poll(void);
#endif
int mcp_worker_claim(const char **req, int *len, int *slot_index);
void mcp_worker_complete(int slot_index, const char *result, int len);
char *mcp_submit_begin(uint32_t request_id, uint32_t len, uint32_t *rc);
void mcp_submit_end(uint32_t request_id, uint32_t len, int ok);
int mcp_busy(void);

int mcp_wire(uint32_t sub, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5,
             const uint8_t *in, uint32_t in_len,
             uint8_t *out, uint32_t out_cap, uint32_t *out_len,
             uint32_t *rc);
/* Like mcp_wire, but bulk reads may set *reply to the source bytes instead of copying into out.
 * The source stays valid until the next wire call or worker step. */
int mcp_wire_ex(uint32_t sub, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5,
                const uint8_t *in, uint32_t in_len,
                uint8_t *out, uint32_t out_cap, uint32_t *out_len,
                const uint8_t **reply, uint32_t *rc);

/* Direct JSON-RPC entry used by host tests. */
int mcp_jsonrpc(const char *in, int in_len, char *out, int out_cap, int *out_len);

#endif
