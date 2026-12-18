#include "mcp_priv.h"

mcp_handle *mcp_handle_alloc(int kind)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        if (!mcp_handles[i].used) {
            memset(&mcp_handles[i], 0, sizeof(mcp_handles[i]));
            mcp_handles[i].used = 1;
            mcp_handles[i].id = mcp_alloc_id();
            if (mcp_handles[i].id == 0) {
                memset(&mcp_handles[i], 0, sizeof(mcp_handles[i]));
                return NULL;
            }
            mcp_handles[i].generation = 1;
            mcp_handles[i].kind = kind;
            return &mcp_handles[i];
        }
    }
    return NULL;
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
    return h->blob ? h->blob : h->stage;
}

uint32_t mcp_handle_cap(const mcp_handle *h)
{
    if (!h) return 0;
    return h->blob ? h->blob_cap : (uint32_t)MCP_STAGE_MAX;
}

int mcp_handle_ensure_blob(mcp_handle *h, uint32_t need)
{
    uint8_t *p;
    if (!h || need == 0) return -1;
    if (need <= MCP_STAGE_MAX) {
        if (h->blob) {
            plat_free(h->blob);
            h->blob = NULL;
            h->blob_cap = 0;
        }
        return 0;
    }
    if (need > MCP_LV_FRAME_MAX) return -1;
    if (h->blob && h->blob_cap >= need) return 0;
    if (h->blob) {
        plat_free(h->blob);
        h->blob = NULL;
        h->blob_cap = 0;
    }
    p = (uint8_t *)plat_alloc(need);
    if (!p) return -1;
    h->blob = p;
    h->blob_cap = need;
    return 0;
}

void mcp_handle_release(mcp_handle *h)
{
    if (!h) return;
    if (h->stage_path[0] && plat_fs_exists(h->stage_path))
        plat_fs_remove(h->stage_path);
    if (h->blob) {
        plat_free(h->blob);
        h->blob = NULL;
        h->blob_cap = 0;
    }
    memset(h, 0, sizeof(*h));
}
