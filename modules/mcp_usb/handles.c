#include "mcp_priv.h"

mcp_handle *mcp_handle_alloc(int kind)
{
    mcp_handle *slot = NULL;
    uint32_t id, oldest = 0, now = (uint32_t)plat_now_ms();
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        mcp_handle *h = &mcp_handles[i];
        uint32_t idle;
        if (!h->used) {
            slot = h;
            break;
        }
        /* Only file reads can be recreated from the path and etag.
         * Protect queued replies and give partial downloads one lease
         * interval to resume, even if other RPCs keep the lease live. */
        if (h->kind != 1 || h->ram_id || !h->path[0] || mcp_bulk_pending_read(h->id)) continue;
        idle = now - h->read_ms;
        if (h->read_active && idle < 60000u) continue;
        if (!slot || idle > oldest || (idle == oldest && h->id < slot->id)) {
            slot = h;
            oldest = idle;
        }
    }
    if (!slot) return NULL;
    /* Never discard a live read for an allocation that cannot succeed. */
    if ((kind == 2 || kind == 3) && mcp_bulk_ensure() < 0) return NULL;
    id = mcp_alloc_id();
    if (!id) return NULL;
    if (slot->used) mcp_handle_release(slot);
    memset(slot, 0, sizeof(*slot));
    slot->id = id;
    slot->generation = 1;
    slot->kind = kind;
    slot->read_ms = now;
    slot->used = 1;
    return slot;
}

mcp_handle *mcp_handle_find_id(uint32_t id)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++)
        if (mcp_handles[i].used && mcp_handles[i].id == id) return &mcp_handles[i];
    return NULL;
}

mcp_handle *mcp_handle_find_str(const char *id)
{
    uint32_t a = 0, g = 0;
    mcp_handle *h;
    if (mcp_id_parse(id, "obj-", &a, &g) < 0 &&
        mcp_id_parse(id, "up-", &a, &g) < 0 &&
        mcp_id_parse(id, "art-", &a, &g) < 0)
        return NULL;
    h = mcp_handle_find_id(a);
    if (!h) return NULL;
    if (h->generation != g) return NULL;
    return h;
}

uint8_t *mcp_handle_bytes(mcp_handle *h)
{
    if (!h) return NULL;
    return h->blob;
}

uint32_t mcp_handle_cap(const mcp_handle *h)
{
    if (!h) return 0;
    return h->blob_cap;
}

int mcp_handle_ensure_blob(mcp_handle *h, uint32_t need)
{
    uint8_t *p;
    if (!h || need == 0) return -1;
    if (need > MCP_LV_FRAME_MAX) return -1;
    if (h->blob_cap >= need) return 0;
    p = plat_alloc(need);
    if (!p) return -1;
    if (h->blob) {
        memcpy(p, h->blob, h->blob_cap);
        plat_free(h->blob);
    }
    h->blob = p;
    h->blob_cap = need;
    return 0;
}

int mcp_stage_defer;
/* One per handle; the PTP task releases at most every open handle before the worker sweeps. */
#define MCP_STAGE_PENDING MCP_HANDLES
static char mcp_stage_pending[MCP_STAGE_PENDING][160];
static int mcp_stage_pending_n;

void mcp_stage_gc(void)
{
    int i;
    for (i = 0; i < mcp_stage_pending_n; i++) {
        if (mcp_stage_pending[i][0] && plat_fs_exists(mcp_stage_pending[i]))
            plat_fs_remove(mcp_stage_pending[i]);
        mcp_stage_pending[i][0] = 0;
    }
    mcp_stage_pending_n = 0;
}

void mcp_handle_release(mcp_handle *h)
{
    if (!h) return;
    if (h->stage_path[0] && (mcp_stage_defer || plat_fs_exists(h->stage_path))) {
        if (mcp_stage_defer) {
            /* Never FIO on the PTP task. If the queue is full, leave the file for a later worker sweep. */
            if (mcp_stage_pending_n < MCP_STAGE_PENDING) {
                int n = 0;
                while (h->stage_path[n] && n + 1 < (int)sizeof(mcp_stage_pending[0])) {
                    mcp_stage_pending[mcp_stage_pending_n][n] = h->stage_path[n];
                    n++;
                }
                mcp_stage_pending[mcp_stage_pending_n][n] = 0;
                mcp_stage_pending_n++;
            }
        } else {
            plat_fs_remove(h->stage_path);
        }
    }
    if (h->blob) {
        plat_free(h->blob);
        h->blob = NULL;
        h->blob_cap = 0;
    }
    memset(h, 0, sizeof(*h));
}
