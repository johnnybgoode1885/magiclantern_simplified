#include "mcp_priv.h"

volatile int mcp_core_lock;
volatile int mcp_unloading;
uint32_t mcp_last_req;
int mcp_watch_until_ms;
int mcp_menu_profile;
int mcp_priv_confirm;
int mcp_confirm_each = 1;
int mcp_recording_owned;
int mcp_video_start_pending;
int mcp_video_stop_unknown;
int mcp_video_stop_misses;
int mcp_video_want;
char mcp_video_pending_clip[80];
int mcp_expired_lock;
int mcp_lease_finalize_only;
uint32_t mcp_event_seq;
int mcp_capture_busy;
uint32_t mcp_video_max_s;
int mcp_video_start_ms;
int mcp_lease_last_ms;
int mcp_host_profile = -1;
int mcp_host_signed_profile = -1;
int mcp_state_revision;
uint32_t mcp_mutation_seq;
char mcp_device_id[32];
char mcp_boot_id[32];
char mcp_lease_id[32];
uint32_t mcp_lease_challenge;
int mcp_lease_active;
mcp_ram mcp_rams[MCP_RAM_OBJS];
mcp_handle mcp_handles[MCP_HANDLES];
mcp_job mcp_jobs[MCP_JOBS];
mcp_slot *mcp_slots;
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

const char *mcp_common_unavailable(const char *tool)
{
    if (!tool || !tool[0]) return NULL;
    if (strcmp(tool, "power_shutdown") == 0)
        return "this firmware build has no validated software shutdown call";
    if (strcmp(tool, "camera_mode_set") == 0)
        return "photo/video selector has no software setter";
    if (strcmp(tool, "ram_region_read") == 0 || strcmp(tool, "ram_region_write") == 0 || strcmp(tool, "ram_dump") == 0)
        return "no bounded RAM map is linked into this build";
    if (strcmp(tool, "ram_execute") == 0)
        return "no validated execute trampoline for owned or firmware RAM";
    if (strcmp(tool, "cpu_regs_read") == 0 || strcmp(tool, "cpu_regs_write") == 0 || strcmp(tool, "cpu_regs_execute") == 0)
        return "CPU register access is not exposed over the PTP MCP path";
    if (strcmp(tool, "sensor_regs_read") == 0 || strcmp(tool, "sensor_regs_write") == 0 || strcmp(tool, "sensor_regs_execute") == 0)
        return "imaging/sensor MMIO map is not allowlisted; reads can hang the body";
    if (strcmp(tool, "lens_stabilizer_set") == 0)
        return "no validated image-stabilizer setter on this port";
    if (strcmp(tool, "mirror_control") == 0)
        return "no remote mirror-only primitive; use shutter_control or MLU paths when validated";
    if (strcmp(tool, "ml_settings_import") == 0)
        return "ML settings import apply is not validated";
    if (strcmp(tool, "ml_settings_load") == 0)
        return "safe live reload of ML configuration is not proven";
    if (strcmp(tool, "canon_settings_reset") == 0)
        return "factory-safe defaults are not validated for reset";
    if (strcmp(tool, "power_autosleep_set") == 0)
        return "autosleep setter is not validated";
    if (strcmp(tool, "power_standby") == 0 || strcmp(tool, "power_wake") == 0)
        return "no verified power standby/wake primitive; PauseLiveView is not standby";
    if (strcmp(tool, "artifact_info") == 0 || strcmp(tool, "artifact_download") == 0 ||
        strcmp(tool, "artifact_upload") == 0 || strcmp(tool, "artifact_release") == 0)
        return "artifact tools are host-owned";
    return NULL;
}

void mcp_log(const char *msg)
{
    int i = mcp_log_head;
    strncpy(mcp_logs[i], msg, 95);
    mcp_logs[i][95] = 0;
    mcp_log_head = (mcp_log_head + 1) % MCP_LOGS;
    if (mcp_log_count < MCP_LOGS) mcp_log_count++;
    else mcp_log_dropped++;
}

void mcp_audit(const char *tool, const char *outcome, int profile)
{
    char buf[96];
    mcp_out o;
    mcp_out_init(&o, buf, (int)sizeof(buf));
    mcp_put_i32(&o, plat_now_ms());
    mcp_putc(&o, ' ');
    mcp_puts(&o, tool && tool[0] ? tool : "?");
    mcp_putc(&o, ' ');
    mcp_puts(&o, outcome && outcome[0] ? outcome : "?");
    mcp_puts(&o, " p=");
    mcp_put_i32(&o, profile);
    if (!o.err) mcp_log(buf);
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

int mcp_video_needs_finalize(void)
{
    return mcp_video_start_pending || (mcp_recording_owned && plat_is_recording()) ||
           mcp_video_pending_clip[0] || mcp_video_stop_unknown;
}

/* Worker only. A transport timeout says nothing about whether the shooting
 * task has issued the button event. Keep the original watchdog deadline. */
void mcp_reconcile_video_start(void)
{
    int status;
    if (!mcp_video_start_pending) return;
    status = plat_video_start_poll();
    if (status > 0) return;
    mcp_video_start_pending = 0;
    mcp_recording_owned = status == 0;
    /* The other recorder took the button: let the duration limit end it now. */
    if (mcp_recording_owned && mcp_video_want && plat_video_recorder() != mcp_video_want)
        mcp_video_max_s = 1;
    if (!mcp_recording_owned) {
        mcp_video_max_s = 0;
        mcp_video_start_ms = 0;
    }
    mcp_bump_revision();
}

void mcp_clear_capture_state(void)
{
    mcp_video_start_pending = 0;
    mcp_recording_owned = 0;
    mcp_video_stop_unknown = 0;
    mcp_video_stop_misses = 0;
    mcp_video_pending_clip[0] = 0;
    mcp_video_max_s = 0;
    mcp_video_start_ms = 0;
    mcp_capture_busy = 0;
}

void mcp_apply_deferred_expired_lock(void)
{
    if (!mcp_lease_finalize_only) return;
    if (mcp_video_needs_finalize())
        return;
    mcp_lease_finalize_only = 0;
    mcp_lease_active = 0;
    mcp_expired_lock = 1;
    mcp_priv_confirm = 0;
    if (!plat_is_fake()) {
        plat_set_writes_unlocked(0);
        plat_set_profile(0);
    }
}

int mcp_powersave_permit_pending;

void mcp_apply_powersave_permit(void)
{
    if (!mcp_powersave_permit_pending) return;
    mcp_powersave_permit_pending = 0;
    if (!mcp_keepawake_id[0]) plat_powersave(0);
}

void mcp_release_owned(void)
{
    int i;
    /* Do not stop an in-progress recording on lease teardown / HELLO / GOODBYE.
     * Keep ownership and any max-duration pending clip for a later video_stop. */
    int keep_recording = mcp_video_start_pending || (mcp_recording_owned && plat_is_recording());
    int keep_pending = mcp_video_pending_clip[0] || mcp_video_stop_unknown;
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
    mcp_liveview_reset_owned();
    if (keep_recording) {
        mcp_capture_busy = 0;
    } else if (keep_pending) {
        mcp_recording_owned = 0;
        mcp_video_max_s = 0;
        mcp_video_start_ms = 0;
        mcp_capture_busy = 0;
    } else {
        mcp_clear_capture_state();
    }
    mcp_watch_active = 0;
    mcp_stream_active = 0;
    if (mcp_keepawake_id[0]) {
        /* PTP-task callers leave the property request to the worker. */
        if (mcp_stage_defer) mcp_powersave_permit_pending = 1;
        else plat_powersave(0);
    }
    mcp_keepawake_until = 0;
    mcp_keepawake_id[0] = 0;
}

void mcp_expire_lease(void)
{
    int needs_finalize;
    if (mcp_lease_finalize_only) {
        mcp_apply_deferred_expired_lock();
        if (!mcp_lease_active) mcp_slots_free_unowed();
        return;
    }
    /* Runs inside the worker's poll window, so no slot pointer is live here. */
    if (!mcp_lease_active) {
        mcp_slots_free_unowed();
        return;
    }
    if (plat_now_ms() - mcp_lease_last_ms <= 60000) return;

    needs_finalize = mcp_video_needs_finalize();
    if (needs_finalize) {
        /* Keep the lease alive so video_stop can still be submitted. Do not
         * latch the write-lock until the recording/pending clip is cleared. */
        mcp_release_owned();
        mcp_grant_reset();
        nonce_reset();
        mcp_priv_confirm = 0;
        mcp_lease_finalize_only = 1;
        mcp_touch_lease();
        return;
    }

    mcp_lease_active = 0;
    mcp_release_owned();
    mcp_grant_reset();
    nonce_reset();
    mcp_slots_free();
    mcp_expired_lock = 1;
    mcp_priv_confirm = 0;
    if (!plat_is_fake()) {
        plat_set_writes_unlocked(0);
        plat_set_profile(0);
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

static int job_finished(const mcp_job *j)
{
    static const char *const done[] = { "succeeded", "failed", "cancelled", "unconfirmed", "partial", 0 };
    int k;
    for (k = 0; done[k]; k++)
        if (strcmp(j->state, done[k]) == 0) return 1;
    return 0;
}

int mcp_job_create(const char *state, const char *result, char *id_out)
{
    int i, pick = -1;
    uint32_t id;
    /* A free slot first, then the oldest finished job. */
    for (i = 0; i < MCP_JOBS && pick < 0; i++)
        if (!mcp_jobs[i].used) pick = i;
    if (pick < 0)
        for (i = 0; i < MCP_JOBS; i++)
            if (job_finished(&mcp_jobs[i]) &&
                (pick < 0 || mcp_jobs[i].created_ms - mcp_jobs[pick].created_ms < 0))
                pick = i;
    if (pick < 0) return -1;
    id = mcp_alloc_id();
    memset(&mcp_jobs[pick], 0, sizeof(mcp_jobs[pick]));
    mcp_jobs[pick].used = 1;
    mcp_id_from_u32(mcp_jobs[pick].id, "job-", id, 1);
    strncpy(mcp_jobs[pick].state, state, sizeof(mcp_jobs[pick].state) - 1);
    if (result && strlen(result) < sizeof(mcp_jobs[pick].result))
        strcpy(mcp_jobs[pick].result, result);
    else if (result)
        mcp_jobs[pick].result_truncated = 1;
    mcp_jobs[pick].created_ms = plat_now_ms();
    mcp_jobs[pick].progress = strcmp(state, "succeeded") == 0 ? 100 : 0;
    if (id_out) strncpy(id_out, mcp_jobs[pick].id, MCP_ID_MAX - 1);
    mcp_event_push(10, mcp_jobs[pick].id);
    return pick;
}

mcp_job *mcp_job_find(const char *id)
{
    int i;
    for (i = 0; i < MCP_JOBS; i++)
        if (mcp_jobs[i].used && strcmp(mcp_jobs[i].id, id) == 0) return &mcp_jobs[i];
    return NULL;
}
