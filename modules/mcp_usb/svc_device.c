#include "mcp_priv.h"

static const char *maturity_for(const struct mcp_tool_desc *t)
{
    const char *why = plat_unavailable_reason(t->name);
    if (why && why[0]) return "unavailable";
    if (plat_is_fake()) return "experimental";
    return "experimental";
}

int mcp_svc_device(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "camera_info") == 0) {
        char model[32], serial[32], fw[32], mlver[48], build[48], boot[32];
        plat_identity(model, sizeof(model), serial, sizeof(serial), fw, sizeof(fw),
                      mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"model\":");
        mcp_put_json_str(r, model);
        mcp_puts(r, ",\"serial\":");
        if (serial[0]) mcp_put_json_str(r, serial); else mcp_puts(r, "null");
        mcp_puts(r, ",\"canon_firmware\":");
        mcp_put_json_str(r, fw);
        mcp_puts(r, ",\"ml_version\":");
        mcp_put_json_str(r, mlver);
        mcp_puts(r, ",\"ml_build\":");
        mcp_put_json_str(r, build);
        mcp_puts(r, ",\"boot_id\":");
        mcp_put_json_str(r, mcp_boot_id);
        mcp_puts(r, ",\"wire_major\":1,\"wire_minor\":0,\"connection\":");
        mcp_put_json_str(r, mcp_lease_active ? "ml_ready" : "ptp_ready");
        mcp_puts(r, ",\"backend\":");
        mcp_put_json_str(r, plat_backend_name());
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "camera_capabilities") == 0) {
        char cursor[32];
        int32_t limit = 32;
        int start = 0, i, emitted = 0;
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)mcp_tool_count, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (limit <= 0 || limit > 32) limit = 32;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"capabilities\":[");
        for (i = start; i < mcp_tool_count && emitted < limit; i++) {
            const struct mcp_tool_desc *t = &mcp_tools[i];
            const char *why = plat_unavailable_reason(t->name);
            if (emitted) mcp_putc(r, ',');
            mcp_puts(r, "{\"name\":");
            mcp_put_json_str(r, t->name);
            mcp_puts(r, ",\"maturity\":");
            mcp_put_json_str(r, maturity_for(t));
            mcp_puts(r, ",\"available_now\":");
            {
                int avail = 1;
                if (why && why[0]) avail = 0;
                else if (t->profile > 0 && !plat_writes_unlocked()) avail = 0;
                else if (plat_profile() < t->profile) avail = 0;
                mcp_puts(r, avail ? "true" : "false");
            }
            mcp_puts(r, ",\"reason\":");
            if (why && why[0]) mcp_put_json_str(r, why); else mcp_puts(r, "null");
            mcp_puts(r, ",\"required_state\":\"idle-or-any-for-reads\",\"backend\":");
            mcp_put_json_str(r, t->host_only ? "host" : plat_backend_name());
            if (t->host_only && !plat_is_fake()) {
                /* listed with backend host; camera does not execute these */
            }
            mcp_puts(r, ",\"evidence\":\"unvalidated-on-hardware\"}");
            emitted++;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (start + emitted < mcp_tool_count) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, start + emitted);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "camera_state") == 0) {
        char conn[20], mode[16], lv[16], activity[20], power[20];
        int rev = 0, sample = 0, bars = 0;
        plat_state(conn, mode, lv, activity, power, &rev, &sample);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"connection\":");
        mcp_put_json_str(r, conn);
        mcp_puts(r, ",\"mode\":");
        mcp_put_json_str(r, mode);
        mcp_puts(r, ",\"liveview\":");
        mcp_put_json_str(r, lv);
        mcp_puts(r, ",\"activity\":");
        mcp_put_json_str(r, activity);
        mcp_puts(r, ",\"power\":");
        mcp_put_json_str(r, power);
        mcp_puts(r, ",\"revision\":");
        mcp_put_i32(r, mcp_state_revision);
        mcp_puts(r, ",\"sample_ms\":");
        mcp_put_i32(r, sample);
        mcp_puts(r, ",\"battery_bars\":");
        if (plat_battery_bars(&bars) == 0) mcp_put_i32(r, bars); else mcp_puts(r, "null");
        mcp_puts(r, ",\"battery_max\":4,\"photo_job\":");
        mcp_put_i32(r, plat_photo_job());
        mcp_puts(r, ",\"display\":");
        {
            int disp = plat_display_observed();
            if (disp < 0) mcp_puts(r, "null");
            else mcp_puts(r, disp ? "true" : "false");
        }
        mcp_puts(r, ",\"active_jobs\":");
        {
            int i, n = 0;
            for (i = 0; i < MCP_JOBS; i++)
                if (mcp_jobs[i].used && strcmp(mcp_jobs[i].state, "running") == 0) n++;
            mcp_put_i32(r, n);
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "job_get") == 0) {
        char id[MCP_ID_MAX];
        mcp_job *j;
        if (json_get_str(args, "job_id", id, sizeof(id), 1, err) < 0) return -1;
        j = mcp_job_find(id);
        if (!j) {
            mcp_err_set(err, "NOT_FOUND", "job not found", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_json_str(r, j->id);
        mcp_puts(r, ",\"state\":");
        mcp_put_json_str(r, j->state);
        mcp_puts(r, ",\"progress\":");
        mcp_put_i32(r, j->progress);
        mcp_puts(r, ",\"result\":");
        if (j->result_truncated) mcp_puts(r, "null,\"result_truncated\":true");
        else mcp_put_json_str(r, j->result);
        mcp_puts(r, ",\"created_ms\":");
        mcp_put_i32(r, j->created_ms);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "job_list") == 0) {
        int i, first = 1, emitted = 0;
        uint32_t skip = 0, seen = 0;
        int32_t limit = 32;
        char state[32], cursor[32];
        if (json_get_str(args, "state", state, sizeof(state), 0, err) < 0) return -1;
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, 0xffffffffu, &start_u, err) < 0) return -1;
            skip = start_u;
        }
        if (limit <= 0 || limit > 32) limit = 32;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"jobs\":[");
        for (i = 0; i < MCP_JOBS; i++) {
            if (!mcp_jobs[i].used) continue;
            if (state[0] && strcmp(state, mcp_jobs[i].state) != 0) continue;
            if (seen++ < skip) continue;
            if (emitted >= limit) break;
            if (!first) mcp_putc(r, ',');
            first = 0;
            mcp_puts(r, "{\"job_id\":");
            mcp_put_json_str(r, mcp_jobs[i].id);
            mcp_puts(r, ",\"state\":");
            mcp_put_json_str(r, mcp_jobs[i].state);
            mcp_putc(r, '}');
            emitted++;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (emitted >= limit) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_u32(&co, skip + (uint32_t)emitted);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "job_cancel") == 0) {
        char id[MCP_ID_MAX];
        mcp_job *j;
        if (json_get_str(args, "job_id", id, sizeof(id), 1, err) < 0) return -1;
        j = mcp_job_find(id);
        if (!j) {
            mcp_err_set(err, "NOT_FOUND", "job not found", 0, "not_applied");
            return -1;
        }
        /* Only in-flight jobs can be cancelled. Finished partial/unconfirmed
         * captures already wrote files; rewriting them as cancelled invites a
         * duplicate shoot. */
        if (strcmp(j->state, "queued") != 0 && strcmp(j->state, "running") != 0) {
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"accepted\":false,\"state\":");
            mcp_put_json_str(r, j->state);
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
        j->cancel = 1;
        strncpy(j->state, "cancelled", sizeof(j->state) - 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"accepted\":true,\"state\":\"cancelled\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "events_poll") == 0) {
        char cursor[32];
        int32_t limit = 32;
        int i, emitted = 0;
        uint32_t seq = 0;
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        if (mcp_cursor_u32(cursor, 0xffffffffu, &seq, err) < 0) return -1;
        if (limit <= 0 || limit > 32) limit = 32;
        {
            int gap = 0;
            int begin = mcp_event_first(seq, &gap);
            uint32_t next = seq;
            if (mcp_event_overflow) gap = 1;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"events\":[");
            if (begin >= 0) {
                for (i = begin; i < mcp_event_count && emitted < limit; i++) {
                    int idx = (mcp_event_head + i) % MCP_EVENTS;
                    if (emitted) mcp_putc(r, ',');
                    mcp_puts(r, "{\"seq\":");
                    mcp_put_u32(r, mcp_events[idx].seq);
                    mcp_puts(r, ",\"kind\":");
                    mcp_put_i32(r, mcp_events[idx].kind);
                    mcp_puts(r, ",\"ms\":");
                    mcp_put_i32(r, mcp_events[idx].ms);
                    mcp_puts(r, ",\"text\":");
                    mcp_put_json_str(r, mcp_events[idx].text);
                    mcp_putc(r, '}');
                    next = mcp_events[idx].seq;
                    emitted++;
                }
            }
            mcp_puts(r, "],\"next_cursor\":");
            {
                char cbuf[16];
                mcp_out co;
                mcp_out_init(&co, cbuf, sizeof(cbuf));
                mcp_put_u32(&co, next);
                mcp_put_json_str(r, cbuf);
            }
            mcp_puts(r, ",\"overflow\":");
            mcp_puts(r, gap ? "true" : "false");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            if (gap) mcp_event_overflow = 0;
        }
        return 0;
    }
    if (strcmp(name, "device_lease_release") == 0) {
        char id[MCP_ID_MAX];
        int i, active = 0;
        if (json_get_str(args, "lease_id", id, sizeof(id), 1, err) < 0) return -1;
        if (strcmp(id, mcp_lease_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "lease mismatch", 0, "not_applied");
            return -1;
        }
        for (i = 0; i < MCP_JOBS; i++)
            if (mcp_jobs[i].used && strcmp(mcp_jobs[i].state, "running") == 0) active++;
        if (mcp_video_needs_finalize()) {
            /* Same as idle-expiry: keep lease for video_stop; do not drop mid-recording. */
            mcp_release_owned();
            mcp_grant_reset();
            nonce_reset();
            mcp_priv_confirm = 0;
            mcp_lease_finalize_only = 1;
            mcp_touch_lease();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"released\":false,\"finalize_only\":true,\"active_jobs\":");
            mcp_put_i32(r, active);
            mcp_puts(r, ",\"reason\":\"recording or pending clip requires video_stop first\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        mcp_lease_active = 0;
        mcp_lease_finalize_only = 0;
        mcp_release_owned();
        nonce_reset();
        mcp_priv_confirm = 0;
        plat_set_profile(0);
        mcp_host_profile = -1;
        mcp_host_signed_profile = -1;
        if (!plat_is_fake()) plat_set_writes_unlocked(0);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"released\":true,\"active_jobs\":");
        mcp_put_i32(r, active);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown device tool", 0, "not_applied");
    return -1;
}
