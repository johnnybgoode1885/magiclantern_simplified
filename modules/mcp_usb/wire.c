#include "mcp_priv.h"

static volatile int bulk_state; /* 0 idle, 1 queued, 2 ready, 3 error */
static int bulk_op; /* 1 read, 2 write */
static uint32_t bulk_hid, bulk_off, bulk_len, bulk_got, bulk_rc;
/* Allocated only while a file transfer can use it. The PTP handler and the worker
 * never touch it at the same time: the worker uses it only inside housekeeping,
 * while worker_in_poll makes the handler refuse every operation. */
static uint8_t *bulk_buf;
static int bulk_last_read_ms;
static uint32_t bulk_completed_ms;
static int bulk_burst;

/* Short waits only while adjacent chunks are likely. The worker still
 * yields between polls and all card I/O stays off the PTP task. */
int mcp_worker_delay_ms(void)
{
    if (bulk_state == 1) return 2;
    if (bulk_burst) {
        if ((uint32_t)plat_now_ms() - bulk_completed_ms < 100u) return 2;
        bulk_burst = 0;
    }
    return 20;
}
#ifdef MCP_HOST
int mcp_host_defer_bulk;
#endif

void mcp_bulk_reset(void)
{
    bulk_burst = 0;
    bulk_state = 0;
    bulk_op = 0;
    bulk_hid = bulk_off = bulk_len = bulk_got = bulk_rc = 0;
}

int mcp_bulk_ensure(void)
{
    if (!bulk_buf) bulk_buf = plat_alloc(MCP_BULK_CHUNK);
    return bulk_buf ? 0 : -1;
}

void mcp_bulk_trim(int force)
{
    int i;
    if (!bulk_buf) return;
    if (!force) {
        if (bulk_state == 1 || (bulk_state == 2 && bulk_op == 1 && mcp_handle_find_id(bulk_hid))) return;
        /* Writes keep the buffer for their whole handle. An open file read keeps it
         * only while chunks keep coming; the next read allocates it again. */
        for (i = 0; i < MCP_HANDLES; i++) {
            const mcp_handle *h = &mcp_handles[i];
            if (h->used && (h->kind == 2 || h->kind == 3)) return;
            if (h->used && h->kind == 1 && !h->ram_id && plat_now_ms() - bulk_last_read_ms < 2000) return;
        }
    }
    plat_free(bulk_buf);
    bulk_buf = NULL;
    mcp_bulk_reset();
}

uint8_t *mcp_bulk_rx(uint32_t len, uint32_t *rc)
{
    *rc = PTP_RC_ERROR;
    if (!bulk_buf || len > MCP_BULK_CHUNK) return NULL;
    if (bulk_state == 1 && bulk_op == 2) {
        *rc = PTP_RC_BUSY;
        return NULL;
    }
    /* Incoming data replaces a finished read that was never fetched; the host
     * queues that read again. */
    if (bulk_state == 2 && bulk_op == 1) bulk_state = 0;
    return bulk_buf;
}

static int bulk_match(int op, uint32_t hid, uint32_t off, uint32_t len)
{
    return bulk_op == op && bulk_hid == hid && bulk_off == off && bulk_len == len;
}

int mcp_bulk_pending_read(uint32_t id)
{
    return bulk_state != 0 && bulk_op == 1 && bulk_hid == id;
}

static void read_delivered(mcp_handle *h, uint32_t offset, uint32_t got)
{
    h->read_ms = (uint32_t)plat_now_ms();
    h->read_active = offset + got < h->size - h->offset;
}

static int bulk_file_read_now(mcp_handle *h, uint32_t offset, uint32_t length,
                             uint8_t *out, uint32_t *got, uint32_t *rc)
{
    uint32_t remain;
    int is_dir = 0;
    uint32_t now_size = 0, now_mtime = 0, now_attr = 0;
    char now_etag[48];
    if (h->offset > h->size) {
        *rc = PTP_RC_PARAM;
        return -1;
    }
    remain = h->size - h->offset;
    if (offset > remain) {
        *rc = PTP_RC_PARAM;
        return -1;
    }
    if (length > remain - offset) length = remain - offset;
    if (h->offset + offset < h->offset) {
        *rc = PTP_RC_PARAM;
        return -1;
    }
    {
        int src = plat_fs_stat(h->path, &is_dir, &now_size, &now_mtime, &now_attr);
        if (src == -2 || src < 0 || now_size != h->size) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
    }
    if (h->mtime && now_mtime != h->mtime) {
        *rc = PTP_RC_ERROR;
        return -1;
    }
    if (h->expected_etag[0] && (!h->etag_checked ||
        h->etag_seq != mcp_mutation_seq || length >= remain - offset)) {
        mcp_etag_of_path(h->path, now_etag, (int)sizeof(now_etag));
        if (!now_etag[0] || strcmp(now_etag, h->expected_etag) != 0) {
            h->etag_checked = 0;
            *rc = PTP_RC_ERROR;
            return -1;
        }
        h->etag_checked = 1;
        h->etag_seq = mcp_mutation_seq;
    }
    if (plat_fs_read(h->path, h->offset + offset, out, length, got) < 0) {
        *rc = PTP_RC_ERROR;
        return -1;
    }
    return 0;
}

static int bulk_file_write_now(mcp_handle *h, uint32_t offset, uint32_t length,
                              const uint8_t *in, uint32_t *rc)
{
    if (offset != h->received) {
        uint8_t prev[256];
        uint32_t got = 0, done = 0;
        if (offset > h->received || length > h->received - offset) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        while (done < length) {
            uint32_t chunk = length - done;
            if (chunk > sizeof(prev)) chunk = sizeof(prev);
            if (plat_fs_read(h->stage_path, offset + done, prev, chunk, &got) < 0 || got != chunk ||
                memcmp(prev, in + done, chunk) != 0) {
                *rc = PTP_RC_PARAM;
                return -1;
            }
            done += chunk;
        }
        return 0;
    }
    if (offset > h->size || length > h->size - offset) {
        *rc = PTP_RC_PARAM;
        return -1;
    }
    if (plat_fs_write_chunk(h->stage_path, offset, in, length) < 0) {
        *rc = PTP_RC_ERROR;
        return -1;
    }
    h->received = offset + length;
    if (strcmp(h->mode, "update") == 0) mcp_update_bytes = h->received;
    return 0;
}

void mcp_bulk_service(void)
{
    mcp_handle *h;
    uint32_t rc = PTP_RC_OK;
    if (bulk_state != 1) return;
    h = mcp_handle_find_id(bulk_hid);
    if (!h) {
        bulk_rc = PTP_RC_ERROR;
        bulk_state = 3;
        return;
    }
    if (bulk_op == 1) {
        if (mcp_bulk_ensure() < 0) {
            bulk_rc = PTP_RC_BUSY;
            asm volatile("" ::: "memory");
            bulk_state = 3;
            return;
        }
        bulk_last_read_ms = plat_now_ms();
        if (bulk_file_read_now(h, bulk_off, bulk_len, bulk_buf, &bulk_got, &rc) < 0) {
            bulk_rc = rc ? rc : PTP_RC_ERROR;
            asm volatile("" ::: "memory");
            bulk_state = 3;
            return;
        }
        bulk_completed_ms = (uint32_t)plat_now_ms();
        bulk_burst = 1;
        asm volatile("" ::: "memory");
        bulk_state = 2;
        return;
    }
    if (bulk_op == 2 && bulk_buf) {
        if (bulk_file_write_now(h, bulk_off, bulk_len, bulk_buf, &rc) < 0) {
            bulk_rc = rc ? rc : PTP_RC_ERROR;
            asm volatile("" ::: "memory");
            bulk_state = 3;
            return;
        }
        bulk_completed_ms = (uint32_t)plat_now_ms();
        bulk_burst = 1;
        asm volatile("" ::: "memory");
        bulk_state = 2;
        return;
    }
    bulk_rc = PTP_RC_ERROR;
    asm volatile("" ::: "memory");
    bulk_state = 3;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int write_frame(uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t state,
                       uint32_t total, uint32_t offset, const char *payload, uint32_t plen)
{
    if (cap < MCP_FRAME_HEADER + plen) return -1;
    out[0] = 'M'; out[1] = 'L'; out[2] = 'M'; out[3] = 'P';
    put_u16(out + 4, MCP_WIRE_MAJOR);
    put_u16(out + 6, MCP_WIRE_MINOR);
    put_u32(out + 8, state);
    put_u32(out + 12, total);
    put_u32(out + 16, offset);
    put_u32(out + 20, plen);
    if (plen && payload != (const char *)out + MCP_FRAME_HEADER) memcpy(out + MCP_FRAME_HEADER, payload, plen);
    *out_len = MCP_FRAME_HEADER + plen;
    return 0;
}

static void slots_clear(void)
{
    if (mcp_slots) memset(mcp_slots, 0, MCP_SLOTS * sizeof(*mcp_slots));
}

/* Only from the worker inside housekeeping, from the PTP handler while no tool
 * runs, or at unload: nothing else can hold a slot pointer then. */
static void *slots_raw;

static int slots_alloc(void)
{
    uintptr_t p;
    if (mcp_slots) return 0;
    slots_raw = plat_alloc(MCP_SLOTS * sizeof(*mcp_slots) + 32);
    if (!slots_raw) return -1;
    p = ((uintptr_t)slots_raw + 31u) & ~(uintptr_t)31u;
    mcp_slots = (mcp_slot *)p;
    slots_clear();
    return 0;
}

void mcp_slots_free(void)
{
    if (!mcp_slots) return;
    plat_free(slots_raw);
    slots_raw = NULL;
    mcp_slots = NULL;
}

/* A call that ends the lease (device_lease_release, the video_stop that
 * finishes a finalize-only lease) still owes the host its reply. Keep the
 * slots until that reply is acknowledged or the host has gone idle. */
void mcp_slots_free_unowed(void)
{
    int i;
    if (!mcp_slots) return;
    if (plat_now_ms() - mcp_lease_last_ms <= 60000) {
        for (i = 0; i < MCP_SLOTS; i++)
            if (mcp_slots[i].used && mcp_slots[i].state != MCP_ST_PENDING) return;
    }
    mcp_slots_free();
}

static mcp_slot *slot_find(uint32_t request_id)
{
    int i;
    if (!mcp_slots) return NULL;
    for (i = 0; i < MCP_SLOTS; i++)
        if (mcp_slots[i].used && mcp_slots[i].request_id == request_id) return &mcp_slots[i];
    return NULL;
}

static mcp_slot *slot_alloc(uint32_t request_id)
{
    int i;
    mcp_slot *s = slot_find(request_id);
    if (s) return s;
    if (!mcp_slots) return NULL;
    for (i = 0; i < MCP_SLOTS; i++) {
        if (!mcp_slots[i].used) {
            memset(&mcp_slots[i], 0, sizeof(mcp_slots[i]));
            mcp_slots[i].used = 1;
            mcp_slots[i].request_id = request_id;
            return &mcp_slots[i];
        }
    }
    return NULL;
}

/* SUBMIT in two steps so the PTP handler can receive the request straight
 * into the slot: validate and reserve, then publish or free it. */
char *mcp_submit_begin(uint32_t request_id, uint32_t len, uint32_t *rc)
{
    mcp_slot *s;
    *rc = PTP_RC_ERROR;
    if (!mcp_lease_active) return NULL;
    if (request_id == 0 || len == 0 || len > MCP_JSON_MAX) {
        *rc = PTP_RC_PARAM;
        return NULL;
    }
    /* Request ids only increase within a lease, so a replayed id is refused here. */
    if (request_id <= mcp_last_req || slot_find(request_id)) return NULL;
    s = slot_alloc(request_id);
    if (!s) return NULL;
    *rc = PTP_RC_OK;
    return s->payload;
}

void mcp_submit_end(uint32_t request_id, uint32_t len, int ok)
{
    mcp_slot *s = slot_find(request_id);
    if (!s || s->state != 0 || s->method[0]) return;
    if (!ok || len == 0 || len > MCP_JSON_MAX) {
        s->used = 0;
        return;
    }
    mcp_last_req = request_id;
    mcp_touch_lease();
    s->payload[len] = 0;
    s->payload_len = (int)len;
    s->cancelled = 0;
    s->acked = 0;
    asm volatile("" ::: "memory");
    s->method[0] = 'Q';
    s->state = MCP_ST_PENDING;
}

void mcp_init(void)
{
    mcp_load_grant_key();
    mcp_reset();
    mcp_fs_recover();
    mcp_fs_sweep_staging();
    mcp_update_boot();
}

void mcp_reset(void)
{
    int i;
    mcp_bulk_reset();
    mcp_release_owned();
    mcp_apply_powersave_permit();
    mcp_stage_gc();
    memset(mcp_rams, 0, sizeof(mcp_rams));
    memset(mcp_handles, 0, sizeof(mcp_handles));
    memset(mcp_jobs, 0, sizeof(mcp_jobs));
    slots_clear();
    memset(mcp_events, 0, sizeof(mcp_events));
    nonce_reset();
    mcp_event_head = mcp_event_count = mcp_event_overflow = 0;
    mcp_next_id = 1;
    mcp_state_revision = 1;
    mcp_lease_active = 0;
    mcp_lease_finalize_only = 0;
    mcp_watch_active = 0;
    mcp_stream_active = 0;
    mcp_update_used = 0;
    mcp_log_head = mcp_log_count = mcp_log_dropped = 0;
    for (i = 0; i < MCP_RAM_OBJS; i++) mcp_rams[i].data = NULL;
    mcp_refresh_identity();
    mcp_lease_challenge = (uint32_t)plat_now_ms() ^ 0x5d413300u ^ (uint32_t)mcp_next_id;
    mcp_touch_lease();
    mcp_host_profile = -1;
    mcp_host_signed_profile = -1;
    mcp_id_from_u32(mcp_lease_id, "lea-", mcp_alloc_id(), 1);
    plat_set_writes_unlocked(plat_is_fake() ? 1 : 0);
    plat_set_profile(plat_is_fake() ? 4 : 0);
    mcp_log("mcp reset");
}

void mcp_shutdown(void)
{
    nonce_reset();
    mcp_slots_free();
    mcp_clear_grant_key();
    int i;
    mcp_release_owned();
    mcp_apply_powersave_permit();
    mcp_stage_gc();
    mcp_bulk_trim(1);
    for (i = 0; i < MCP_RAM_OBJS; i++) {
        if (mcp_rams[i].used && mcp_rams[i].data) {
            memset(mcp_rams[i].data, 0, mcp_rams[i].size);
            plat_free(mcp_rams[i].raw ? mcp_rams[i].raw : mcp_rams[i].data);
            mcp_rams[i].data = NULL;
            mcp_rams[i].used = 0;
        }
    }
    mcp_lease_active = 0;
}

int mcp_busy(void)
{
    int i;
    if (!mcp_slots) return 0;
    for (i = 0; i < MCP_SLOTS; i++)
        if (mcp_slots[i].used && mcp_slots[i].state == MCP_ST_PENDING) return 1;
    return 0;
}

void mcp_expire_keepawake(void)
{
    if (mcp_keepawake_id[0] && mcp_keepawake_until && plat_now_ms() > mcp_keepawake_until) {
        plat_powersave(0);
        mcp_keepawake_until = 0;
        mcp_keepawake_id[0] = 0;
    }
}

void mcp_worker_housekeeping(void)
{
    mcp_apply_powersave_permit();
    mcp_bulk_service();
    mcp_reconcile_video_start();
    mcp_expire_lease();
    {
        /* Stopped on the camera: the time limit was for that take, not for the next one. */
        static int seen;
        if (!mcp_recording_owned || mcp_video_start_pending) seen = 0;
        else if (plat_is_recording()) seen = 1;
        else if (seen) { seen = 0; mcp_video_max_s = 0; }
    }
    if (mcp_video_max_s && mcp_recording_owned && plat_is_recording() &&
        (uint32_t)plat_now_ms() - (uint32_t)mcp_video_start_ms >= mcp_video_max_s * 1000u) {
        plat_video_stop();
        if (!plat_is_recording()) {
            char clip[80];
            clip[0] = 0;
            plat_last_clip(clip, (int)sizeof(clip));
            mcp_video_max_s = 0;
            mcp_recording_owned = 0;
            mcp_video_pending_clip[0] = 0;
            if (clip[0] == '/') {
                int n = 0;
                while (clip[n] && n + 1 < (int)sizeof(mcp_video_pending_clip)) {
                    mcp_video_pending_clip[n] = clip[n];
                    n++;
                }
                mcp_video_pending_clip[n] = 0;
                mcp_video_stop_unknown = 0;
                mcp_event_push(7, mcp_video_pending_clip);
            } else {
                mcp_video_stop_unknown = 1;
                mcp_event_push(7, "max_duration_unfinalized");
            }
        } else {
            /* Keep the limit and retry. Report the failure once per second, not every poll. */
            static uint32_t last_fail_ms;
            uint32_t now = plat_now_ms();
            if (!last_fail_ms || now - last_fail_ms >= 1000) {
                last_fail_ms = now ? now : 1;
                mcp_event_push(7, "max_duration_stop_failed");
            }
        }
    }
    mcp_expire_keepawake();
    /* Large frame copies live in Canon's shoot memory; playback edits need it empty. */
    if (plat_playback_active()) mcp_liveview_drop_frames();
    mcp_stage_gc();
    if (mcp_update_stale) mcp_update_load();
    mcp_bulk_trim(0);
    if (mcp_watch_active && mcp_watch_until_ms && plat_now_ms() > mcp_watch_until_ms) {
        mcp_watch_active = 0;
        mcp_watch_until_ms = 0;
    }
}

int mcp_worker_claim(const char **req, int *len, int *slot_index)
{
    int i;
    if (!req || !len || !slot_index || !mcp_slots || !mcp_lease_active) return 0;
    for (i = 0; i < MCP_SLOTS; i++) {
        mcp_slot *s = &mcp_slots[i];
        if (!s->used || s->state != MCP_ST_PENDING || s->method[0] != 'Q') continue;
        if (s->cancelled) {
            strncpy(s->payload, "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32603,\"message\":\"cancelled\"}}", MCP_JSON_MAX - 1);
            s->payload_len = (int)strlen(s->payload);
            s->state = MCP_ST_COMPLETE;
            s->method[0] = 'D';
            continue;
        }
        if (s->payload_len < 0 || s->payload_len > MCP_JSON_MAX) {
            s->state = MCP_ST_ERROR;
            s->method[0] = 'D';
            continue;
        }
        /* The request is parsed in place. While it runs the handler accepts only
         * FETCH and CANCEL, and neither touches the payload. */
        s->payload[s->payload_len] = 0;
        *req = s->payload;
        *len = s->payload_len;
        *slot_index = i;
        s->method[0] = 'R';
        return 1;
    }
    return 0;
}

void mcp_worker_complete(int slot_index, const char *result, int len)
{
    mcp_slot *s;
    if (slot_index < 0 || slot_index >= MCP_SLOTS || !mcp_slots) return;
    s = &mcp_slots[slot_index];
    if (!s->used || s->method[0] != 'R') return;
    if (!result || len < 0) len = 0;
    if (len > MCP_JSON_MAX) len = MCP_JSON_MAX;
    if (len > 0 && result && result != s->payload) memcpy(s->payload, result, (size_t)len);
    s->payload[len] = 0;
    s->payload_len = len;
    asm volatile("" ::: "memory");
    s->state = MCP_ST_COMPLETE;
    s->method[0] = 'D';
}

#ifdef MCP_HOST
/* Host simulator only; on the camera mcp_worker() in mcp_usb.c runs the queue.
 * Both reply in place: mcp_jsonrpc copies what it needs from the request
 * before it writes the reply over it. */
void mcp_worker_poll(void)
{
    const char *req = NULL;
    int len = 0;
    int slot = -1;
    int out_len = 0;
    mcp_worker_housekeeping();
    while (mcp_worker_claim(&req, &len, &slot)) {
        out_len = 0;
        mcp_jsonrpc(req, len, (char *)req, MCP_JSON_MAX, &out_len);
        mcp_worker_complete(slot, req, out_len);
    }
}
#endif

int mcp_wire(uint32_t sub, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5,
             const uint8_t *in, uint32_t in_len,
             uint8_t *out, uint32_t out_cap, uint32_t *out_len,
             uint32_t *rc)
{
    return mcp_wire_ex(sub, p2, p3, p4, p5, in, in_len, out, out_cap, out_len, NULL, rc);
}

int mcp_wire_ex(uint32_t sub, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5,
                const uint8_t *in, uint32_t in_len,
                uint8_t *out, uint32_t out_cap, uint32_t *out_len,
                const uint8_t **reply, uint32_t *rc)
{
    (void)p5;
    *out_len = 0;
    *rc = PTP_RC_OK;
    if (reply) *reply = out;
    if (sub == MCP_SUB_HELLO) {
        mcp_out o;
        char serial[32], fw[32], build[48], unused[48];
        if (p2 != 0 && p2 != MCP_WIRE_MAJOR) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (slots_alloc() < 0) {
            *rc = PTP_RC_BUSY;
            return -1;
        }
        plat_identity(unused, sizeof(unused), serial, sizeof(serial), fw, sizeof(fw),
                      unused, sizeof(unused), build, sizeof(build), unused, sizeof(unused));
        mcp_bulk_reset();
        mcp_release_owned();
        /* Keep finalize-only when a recording/pending/unknown clip survives release. */
        mcp_lease_finalize_only = mcp_video_needs_finalize();
        mcp_host_profile = -1;
        mcp_host_signed_profile = -1;
        mcp_priv_confirm = 0;
        memset(mcp_events, 0, sizeof(mcp_events));
        mcp_event_head = mcp_event_count = mcp_event_overflow = 0;
        slots_clear();
        memset(mcp_jobs, 0, sizeof(mcp_jobs));
        nonce_reset();
        mcp_update_used = 0;
        mcp_update_bytes = 0;
        /* This task has 4 KB of stack: the worker reads the journal before it takes a request. */
        mcp_update_stale = 1;
        mcp_watch_active = 0;
        mcp_stream_active = 0;
        mcp_last_req = 0;
        mcp_id_from_u32(mcp_lease_id, "lea-", mcp_alloc_id(), 1);
        mcp_lease_active = 1;
        mcp_grant_reset();
        mcp_touch_lease();
        mcp_refresh_identity();
        mcp_lease_challenge = (uint32_t)plat_now_ms() ^ 0x5d413300u ^ mcp_lease_challenge;
        mcp_out_init(&o, (char *)out, (int)out_cap);
        mcp_puts(&o, "{\"magic\":\"MLMP\",\"major\":1,\"minor\":0,\"serial\":");
        if (serial[0]) mcp_put_json_str(&o, serial); else mcp_puts(&o, "null");
        mcp_puts(&o, ",\"platform\":\"5D4.133\",\"canon_firmware\":");
        mcp_put_json_str(&o, fw);
        mcp_puts(&o, ",\"ml_build\":");
        mcp_put_json_str(&o, build);
        mcp_puts(&o, ",\"boot_id\":");
        mcp_put_json_str(&o, mcp_boot_id);
        mcp_puts(&o, ",\"lease_id\":");
        mcp_put_json_str(&o, mcp_lease_id);
        mcp_puts(&o, ",\"challenge\":");
        mcp_put_u32(&o, mcp_lease_challenge);
        /* Sample once so both protocol spellings agree across a tick. */
        uint32_t camera_time = plat_unix_time();
        mcp_puts(&o, ",\"camera_unix_time\":");
        mcp_put_u32(&o, camera_time);
        mcp_puts(&o, ",\"unix_time\":");
        mcp_put_u32(&o, camera_time);
        mcp_puts(&o, ",\"limits\":{\"json\":");
        mcp_put_i32(&o, MCP_JSON_MAX);
        mcp_puts(&o, ",\"slots\":");
        mcp_put_i32(&o, MCP_SLOTS);
        mcp_puts(&o, ",\"jobs\":");
        mcp_put_i32(&o, MCP_JOBS);
        mcp_puts(&o, ",\"handles\":");
        mcp_put_i32(&o, MCP_HANDLES);
        mcp_puts(&o, ",\"bulk\":");
        mcp_put_i32(&o, MCP_BULK_CHUNK);
        mcp_putc(&o, '}');
        mcp_puts(&o, ",\"features\":{\"bulk\":true,\"events\":true,\"cancel\":true}");
        mcp_puts(&o, ",\"writes_unlocked\":");
        mcp_puts(&o, plat_writes_unlocked() ? "true" : "false");
        mcp_puts(&o, ",\"profile\":");
        mcp_put_i32(&o, plat_writes_unlocked() ? plat_profile() : 0);
        mcp_puts(&o, ",\"confirm_each\":");
        mcp_puts(&o, mcp_confirm_each ? "true" : "false");
        mcp_putc(&o, '}');
        if (o.err) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        *out_len = (uint32_t)o.len;
        return 0;
    }
    if (sub == MCP_SUB_SUBMIT) {
        char *dst;
        if (in_len != p3 || !in) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        dst = mcp_submit_begin(p2, p3, rc);
        if (!dst) return -1;
        memcpy(dst, in, in_len);
        mcp_submit_end(p2, in_len, 1);
        return 0;
    }
    if (sub != MCP_SUB_HELLO && sub != MCP_SUB_GOODBYE && !mcp_lease_active) {
        /* A call may end the lease while the host polls for its reply: its slot
         * can still be fetched and acknowledged. Housekeeping drops a request
         * that can no longer run. */
        if ((sub != MCP_SUB_FETCH && sub != MCP_SUB_ACK) || !slot_find(p2)) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
    }
    if (sub != MCP_SUB_HELLO) mcp_touch_lease();
    if (sub == MCP_SUB_FETCH) {
        mcp_slot *s;
        uint32_t offset = p3;
        uint32_t maxb = p4 ? p4 : MCP_JSON_MAX;
        uint32_t plen, total;
#ifdef MCP_HOST
        /* Before the lookup: housekeeping may free the slots. */
        mcp_worker_poll();
#endif
        s = slot_find(p2);
        if (!s) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (s->state == MCP_ST_PENDING) {
            if (write_frame(out, out_cap, out_len, MCP_ST_PENDING, 0, 0, "", 0) < 0) {
                *rc = PTP_RC_ERROR;
                return -1;
            }
            return 0;
        }
        total = (uint32_t)s->payload_len;
        if (offset > total) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        plen = total - offset;
        if (plen > maxb) plen = maxb;
        if (plen > MCP_JSON_MAX) plen = MCP_JSON_MAX;
        if (write_frame(out, out_cap, out_len, (uint32_t)s->state, total, offset, s->payload + offset, plen) < 0) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        return 0;
    }
    if (sub == MCP_SUB_ACK) {
        mcp_slot *s = slot_find(p2);
        if (!s) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (s->state == MCP_ST_PENDING) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        s->acked = 1;
        s->used = 0;
        return 0;
    }
    if (sub == MCP_SUB_BULK_WRITE) {
        mcp_handle *h = mcp_handle_find_id(p2);
        uint32_t offset = p3; /* offset_lo; p4 is offset_hi */
        uint32_t length = p5;
        if (p4 != 0) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (!h || (h->kind != 2 && h->kind != 3)) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (!plat_writes_unlocked() || plat_profile() < 1) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (h->kind == 3 && plat_profile() < 4) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (strcmp(h->mode, "update") == 0 && plat_profile() < 3) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (plat_is_recording() || mcp_capture_busy) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        mcp_mutation_seq++;
        if (length != in_len || length > MCP_BULK_CHUNK) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (h->kind == 2 && h->stage_path[0]) {
#ifdef MCP_HOST
            if (!mcp_host_defer_bulk) {
                if (bulk_file_write_now(h, offset, length, in, rc) < 0) return -1;
                return 0;
            }
#endif
            if (bulk_state == 2 && bulk_match(2, h->id, offset, length)) {
                asm volatile("" ::: "memory");
                bulk_state = 0;
                return 0;
            }
            if (bulk_state == 3 && bulk_match(2, h->id, offset, length)) {
                *rc = bulk_rc ? bulk_rc : PTP_RC_ERROR;
                bulk_state = 0;
                return -1;
            }
            if (bulk_state == 1) {
                *rc = PTP_RC_BUSY;
                return -1;
            }
            if (!bulk_buf) {
                *rc = PTP_RC_ERROR;
                return -1;
            }
            if (in != bulk_buf) memcpy(bulk_buf, in, length);
            bulk_op = 2;
            bulk_hid = h->id;
            bulk_off = offset;
            bulk_len = length;
            bulk_got = 0;
            bulk_rc = PTP_RC_OK;
            bulk_state = 1;
            *rc = PTP_RC_BUSY;
            return -1;
        }
        if (!h->blob || h->size > h->blob_cap) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (offset != h->received) {
            if (length <= MCP_STAGE_MAX && offset <= MCP_STAGE_MAX - length &&
                offset + length <= h->received &&
                memcmp(h->blob + offset, in, length) == 0) {
                return 0;
            }
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (offset > h->size || length > h->size - offset) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (offset + length > MCP_STAGE_MAX) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        memcpy(h->blob + offset, in, length);
        h->received = offset + length;
        if (strcmp(h->mode, "update") == 0) mcp_update_bytes = h->received;
        return 0;
    }
    if (sub == MCP_SUB_BULK_READ) {
        mcp_handle *h = mcp_handle_find_id(p2);
        uint32_t offset = p3;
        uint32_t length = p5;
#ifdef MCP_HOST
        uint32_t got = 0;
#endif
        if (p4 != 0) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (!h) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (length > MCP_BULK_CHUNK || (!reply && length > out_cap)) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        if (h->kind == 4 || h->kind == 5) {
            uint8_t *bytes = mcp_handle_bytes(h);
            if (!bytes) {
                *rc = PTP_RC_ERROR;
                return -1;
            }
            if (offset > h->size || length > h->size - offset) {
                *rc = PTP_RC_PARAM;
                return -1;
            }
            if (length > h->size - offset) length = h->size - offset;
            if (reply) *reply = bytes + offset;
            else memcpy(out, bytes + offset, length);
            *out_len = length;
            return 0;
        }
        if (h->kind == 1 && h->ram_id) {
            int i;
            for (i = 0; i < MCP_RAM_OBJS; i++) {
                if (mcp_rams[i].used && mcp_rams[i].id == h->ram_id && mcp_rams[i].generation == h->ram_gen) {
                    if (offset > h->size || length > h->size - offset) {
                        *rc = PTP_RC_PARAM;
                        return -1;
                    }
                    if (reply) *reply = mcp_rams[i].data + h->offset + offset;
                    else memcpy(out, mcp_rams[i].data + h->offset + offset, length);
                    *out_len = length;
                    return 0;
                }
            }
            *rc = PTP_RC_ERROR;
            return -1;
        }
        if (h->kind == 1) {
#ifdef MCP_HOST
            if (!mcp_host_defer_bulk) {
                if (length > out_cap) {
                    *rc = PTP_RC_PARAM;
                    return -1;
                }
                if (bulk_file_read_now(h, offset, length, out, &got, rc) < 0) return -1;
                read_delivered(h, offset, got);
                *out_len = got;
                return 0;
            }
#endif
            if (bulk_state == 2 && bulk_match(1, h->id, offset, length)) {
                asm volatile("" ::: "memory");
                if (reply) *reply = bulk_buf;
                else memcpy(out, bulk_buf, bulk_got);
                read_delivered(h, offset, bulk_got);
                *out_len = bulk_got;
                bulk_state = 0;
                return 0;
            }
            if (bulk_state == 3 && bulk_match(1, h->id, offset, length)) {
                *rc = bulk_rc ? bulk_rc : PTP_RC_ERROR;
                bulk_state = 0;
                return -1;
            }
            if (bulk_state == 1) {
                *rc = PTP_RC_BUSY;
                return -1;
            }
            bulk_op = 1;
            bulk_hid = h->id;
            bulk_off = offset;
            bulk_len = length;
            bulk_got = 0;
            bulk_rc = PTP_RC_OK;
            bulk_state = 1;
            *rc = PTP_RC_BUSY;
            return -1;
        }
        *rc = PTP_RC_ERROR;
        return -1;
    }
    if (sub == MCP_SUB_POLL_EVENTS) {
        mcp_out o;
        uint32_t cursor = p2;
        uint32_t maxe = p3 ? p3 : 16;
        uint32_t i, emitted = 0;
        if (maxe > 32) maxe = 32;
        {
            int gap = 0;
            int start = mcp_event_first(cursor, &gap);
            uint32_t next = cursor;
            if (mcp_event_overflow) gap = 1;
            if (out_cap < MCP_FRAME_HEADER) {
                *rc = PTP_RC_ERROR;
                return -1;
            }
            mcp_out_init(&o, (char *)out + MCP_FRAME_HEADER,
                         out_cap - MCP_FRAME_HEADER < MCP_JSON_MAX ? (int)(out_cap - MCP_FRAME_HEADER) : MCP_JSON_MAX);
            mcp_puts(&o, "{\"events\":[");
            if (start >= 0) {
                for (i = (uint32_t)start; i < (uint32_t)mcp_event_count && emitted < maxe; i++) {
                    int idx = (mcp_event_head + (int)i) % MCP_EVENTS;
                    int mark = o.len;
                    if (emitted) mcp_putc(&o, ',');
                    mcp_puts(&o, "{\"seq\":");
                    mcp_put_u32(&o, mcp_events[idx].seq);
                    mcp_puts(&o, ",\"kind\":");
                    mcp_put_i32(&o, mcp_events[idx].kind);
                    mcp_puts(&o, ",\"text\":");
                    mcp_put_json_str(&o, mcp_events[idx].text);
                    mcp_putc(&o, '}');
                    /* Leave room for the trailer; the host resumes from the cursor. */
                    if (o.err || o.cap - o.len - 1 < 48) {
                        o.len = mark;
                        o.err = 0;
                        break;
                    }
                    next = mcp_events[idx].seq;
                    emitted++;
                }
            }
            mcp_puts(&o, "],\"cursor\":");
            mcp_put_u32(&o, next);
            mcp_puts(&o, ",\"overflow\":");
            mcp_puts(&o, gap ? "true" : "false");
        }
        mcp_putc(&o, '}');
        if (o.err || write_frame(out, out_cap, out_len, MCP_ST_COMPLETE, (uint32_t)o.len, 0, o.buf, (uint32_t)o.len) < 0) {
            *rc = PTP_RC_ERROR;
            return -1;
        }
        mcp_event_overflow = 0;
        return 0;
    }
    if (sub == MCP_SUB_CANCEL) {
        mcp_slot *s = slot_find(p2);
        if (!s) {
            *rc = PTP_RC_PARAM;
            return -1;
        }
        s->cancelled = 1;
        return 0;
    }
    if (sub == MCP_SUB_GOODBYE) {
        int needs_finalize;
        mcp_grant_reset();
        mcp_bulk_reset();
        mcp_release_owned();
        needs_finalize = mcp_video_needs_finalize();
        nonce_reset();
        slots_clear();
        memset(mcp_jobs, 0, sizeof(mcp_jobs));
        mcp_host_profile = -1;
        mcp_host_signed_profile = -1;
        mcp_priv_confirm = 0;
        if (needs_finalize) {
            /* Same as idle expiry: keep lease for video_stop; do not open a full lease. */
            mcp_lease_finalize_only = 1;
            mcp_lease_active = 1;
            mcp_touch_lease();
            return 0;
        }
        mcp_lease_active = 0;
        mcp_lease_finalize_only = 0;
        mcp_slots_free();
        plat_set_profile(0);
        if (!plat_is_fake()) plat_set_writes_unlocked(0);
        return 0;
    }
    (void)get_u32;
    *rc = PTP_RC_PARAM;
    return -1;
}
