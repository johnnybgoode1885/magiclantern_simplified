#include "mcp_priv.h"

volatile int mcp_core_lock;
volatile int mcp_unloading;
uint32_t mcp_used_ids[64];
int mcp_used_n;
uint32_t mcp_last_req;
int mcp_watch_until_ms;
int mcp_menu_profile;
int mcp_priv_confirm;
int mcp_recording_owned;
int mcp_video_stop_unknown;
int mcp_expired_lock;
uint32_t mcp_event_seq;
int mcp_capture_busy;
uint32_t mcp_video_max_s;
int mcp_video_start_ms;
int mcp_lease_last_ms;
int mcp_host_profile = -1;
int mcp_host_signed_profile = -1;
int mcp_state_revision;
char mcp_device_id[32];
char mcp_boot_id[32];
char mcp_lease_id[32];
uint32_t mcp_lease_challenge;
int mcp_lease_active;
mcp_ram mcp_rams[MCP_RAM_OBJS];
mcp_handle mcp_handles[MCP_HANDLES];
mcp_job mcp_jobs[MCP_JOBS];
mcp_slot mcp_slots[MCP_SLOTS];
mcp_event mcp_events[MCP_EVENTS];
int mcp_event_head;
int mcp_event_count;
int mcp_event_overflow;
uint32_t mcp_next_id;
mcp_nonce mcp_nonces[MCP_NONCE];
int mcp_keepawake_until;
char mcp_keepawake_id[MCP_ID_MAX];
int mcp_watch_interval;
int mcp_watch_last_ms;
int mcp_watch_active;
char mcp_watch_id[MCP_ID_MAX];
char mcp_watch_ids[8][32];
int mcp_watch_n;
int mcp_stream_active;
char mcp_stream_id[MCP_ID_MAX];
uint32_t mcp_stream_seq;
int mcp_update_used;
char mcp_update_id[MCP_ID_MAX];
char mcp_update_state[32];
char mcp_update_plan[65];
uint32_t mcp_update_bytes;
char mcp_logs[MCP_LOGS][96];
int mcp_log_head;
int mcp_log_count;
int mcp_log_dropped;

void mcp_log(const char *msg)
{
    int i = mcp_log_head;
    strncpy(mcp_logs[i], msg, 95);
    mcp_logs[i][95] = 0;
    mcp_log_head = (mcp_log_head + 1) % MCP_LOGS;
    if (mcp_log_count < MCP_LOGS) mcp_log_count++;
    else mcp_log_dropped++;
}

void mcp_bump_revision(void)
{
    mcp_state_revision++;
    mcp_media_bump();
    mcp_event_push(1, "state");
}

uint32_t mcp_alloc_id(void)
{
    if (mcp_next_id >= 0xfffffff0u) return 0;
    mcp_next_id++;
    if (mcp_next_id == 0) mcp_next_id = 1;
    return mcp_next_id;
}

void mcp_touch_lease(void)
{
    mcp_lease_last_ms = plat_now_ms();
}

void mcp_release_owned(void)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used) mcp_handle_release(&mcp_handles[i]);
    }
    for (i = 0; i < MCP_RAM_OBJS; i++) {
        if (mcp_rams[i].used && mcp_rams[i].data) {
            memset(mcp_rams[i].data, 0, mcp_rams[i].size);
            plat_free(mcp_rams[i].raw ? mcp_rams[i].raw : mcp_rams[i].data);
        }
        memset(&mcp_rams[i], 0, sizeof(mcp_rams[i]));
    }
    mcp_watch_active = 0;
    mcp_stream_active = 0;
    mcp_keepawake_until = 0;
}

void mcp_expire_lease(void)
{
    if (!mcp_lease_active) return;
    if (plat_now_ms() - mcp_lease_last_ms > 60000) {
        mcp_lease_active = 0;
        mcp_release_owned();
        mcp_grant_reset();
        memset(mcp_nonces, 0, sizeof(mcp_nonces));
        mcp_expired_lock = 1;
        mcp_priv_confirm = 0;
        if (!plat_is_fake()) {
            plat_set_writes_unlocked(0);
            plat_set_profile(0);
        }
    }
}

void mcp_id_from_u32(char *dst, const char *prefix, uint32_t id, uint32_t gen)
{
    mcp_out o;
    mcp_out_init(&o, dst, MCP_ID_MAX);
    mcp_puts(&o, prefix);
    mcp_put_u32(&o, id);
    mcp_putc(&o, '-');
    mcp_put_u32(&o, gen);
}

int mcp_id_parse(const char *s, const char *prefix, uint32_t *id, uint32_t *gen)
{
    uint32_t a = 0, b = 0;
    int i = 0;
    size_t plen = strlen(prefix);
    if (strncmp(s, prefix, plen) != 0) return -1;
    s += plen;
    if (*s < '0' || *s > '9') return -1;
    while (*s >= '0' && *s <= '9') {
        if (a > 429496729u || (a == 429496729u && (*s - '0') > 5)) return -1;
        a = a * 10u + (uint32_t)(*s - '0');
        s++;
        if (++i > 10) return -1;
    }
    if (*s != '-') return -1;
    s++;
    if (*s < '0' || *s > '9') return -1;
    i = 0;
    while (*s >= '0' && *s <= '9') {
        if (b > 429496729u || (b == 429496729u && (*s - '0') > 5)) return -1;
        b = b * 10u + (uint32_t)(*s - '0');
        s++;
        if (++i > 10) return -1;
    }
    if (*s) return -1;
    *id = a;
    *gen = b;
    return 0;
}

int mcp_job_create(const char *state, const char *result, char *id_out)
{
    int i;
    for (i = 0; i < MCP_JOBS; i++) {
        if (!mcp_jobs[i].used || strcmp(mcp_jobs[i].state, "succeeded") == 0 ||
            strcmp(mcp_jobs[i].state, "failed") == 0 || strcmp(mcp_jobs[i].state, "cancelled") == 0) {
            uint32_t id = mcp_alloc_id();
            memset(&mcp_jobs[i], 0, sizeof(mcp_jobs[i]));
            mcp_jobs[i].used = 1;
            mcp_id_from_u32(mcp_jobs[i].id, "job-", id, 1);
            strncpy(mcp_jobs[i].state, state, sizeof(mcp_jobs[i].state) - 1);
            if (result) strncpy(mcp_jobs[i].result, result, sizeof(mcp_jobs[i].result) - 1);
            mcp_jobs[i].created_ms = plat_now_ms();
            mcp_jobs[i].progress = strcmp(state, "succeeded") == 0 ? 100 : 0;
            if (id_out) strncpy(id_out, mcp_jobs[i].id, MCP_ID_MAX - 1);
            mcp_event_push(10, mcp_jobs[i].id);
            return i;
        }
    }
    return -1;
}

mcp_job *mcp_job_find(const char *id)
{
    int i;
    for (i = 0; i < MCP_JOBS; i++)
        if (mcp_jobs[i].used && strcmp(mcp_jobs[i].id, id) == 0) return &mcp_jobs[i];
    return NULL;
}
