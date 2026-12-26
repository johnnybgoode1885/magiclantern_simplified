#include "mcp_priv.h"

#define CRASH_LOGS_SHOWN 16
typedef struct { mcp_out *r; int found; } crash_list;

/* The core saves CRASHnn.LOG and ASSERTnn.LOG in the root of the ML card. */
static void crash_log_visit(void *ctx, const char *name, int dir, uint32_t size, uint32_t mtime)
{
    crash_list *l = ctx;
    size_t n = strlen(name);
    (void)size; (void)mtime;
    if (dir || !((n == 11 && strncmp(name, "CRASH", 5) == 0) ||
                 (n == 12 && strncmp(name, "ASSERT", 6) == 0)) ||
        name[n-6] < '0' || name[n-6] > '9' || name[n-5] < '0' || name[n-5] > '9' ||
        strcmp(name + n - 4, ".LOG") != 0) return;
    if (l->found++ >= CRASH_LOGS_SHOWN) return;
    if (l->found > 1) mcp_putc(l->r, ',');
    mcp_put_json_str(l->r, name);
}

/* Not while recording or taking a picture: the card is needed then. */
static void put_crash_logs(mcp_out *r)
{
    char root[] = "?:/";
    crash_list l = { r, 0 };
    if (plat_is_recording() || mcp_capture_busy) {
        mcp_puts(r, ",\"crash_logs\":null,\"crash_log_count\":null");
        return;
    }
    root[0] = mcp_ml_drive();
    mcp_puts(r, ",\"crash_logs\":[");
    plat_fs_walk(root, 0, 256, 13, 256, crash_log_visit, &l, NULL, NULL);
    mcp_puts(r, "],\"crash_log_count\":");
    mcp_put_i32(r, l.found);
}

int mcp_svc_diag(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "diag_status") == 0) {
        int bars = 0, temp = 0, temp_c = 0, tasks = 0, asserts, crashes, load = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"free_heap\":");
        mcp_put_i32(r, plat_free_mem());
        mcp_puts(r, ",\"handles\":");
        {
            int i, n = 0;
            for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) n++;
            mcp_put_i32(r, n);
        }
        mcp_puts(r, ",\"backend\":");
        mcp_put_json_str(r, plat_backend_name());
        mcp_puts(r, ",\"log_dropped\":");
        mcp_put_i32(r, mcp_log_dropped);
        mcp_puts(r, ",\"battery_bars\":");
        if (plat_battery_bars(&bars) == 0) mcp_put_i32(r, bars); else mcp_puts(r, "null");
        mcp_puts(r, ",\"battery_percent\":");
        {
            int pct = 0;
            if (plat_battery_percent(&pct) == 0) mcp_put_i32(r, pct); else mcp_puts(r, "null");
        }
        mcp_puts(r, ",\"efic_temp_raw\":");
        if (plat_efic_temp(&temp) == 0) mcp_put_i32(r, temp); else mcp_puts(r, "null");
        mcp_puts(r, ",\"efic_temp_c\":");
        if (plat_efic_temp_c(&temp_c) == 0) mcp_put_i32(r, temp_c); else mcp_puts(r, "null");
        mcp_puts(r, ",\"task_max\":");
        tasks = plat_task_max();
        if (tasks > 0) mcp_put_i32(r, tasks); else mcp_puts(r, "null");
        plat_fault_counts(&asserts, &crashes);
        mcp_puts(r, ",\"canon_assert_count\":");
        if (asserts >= 0) mcp_put_i32(r, asserts); else mcp_puts(r, "null");
        mcp_puts(r, ",\"ml_fatal_count\":");
        mcp_put_i32(r, crashes);
        if (plat_cpu_percent(&load) == 0) {
            mcp_puts(r, ",\"cpu_percent\":");
            mcp_put_i32(r, load);
            mcp_puts(r, ",\"cpu_percent_reason\":\"main CPU only, share of time not asleep\"");
        } else mcp_puts(r, ",\"cpu_percent\":null,\"cpu_percent_reason\":\"no measurement yet, ask again\"");
        mcp_puts(r, ",\"recording\":");
        mcp_puts(r, plat_is_recording() ? "true" : "false");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "sidechannel_info") == 0) {
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"mcp_json_frames\":false,\"backends\":[");
        mcp_puts(r, "{\"id\":\"ptp_preview\",\"plane\":\"control_preview\",\"status\":\"mcp_liveview_stream\",\"max_fps\":2},");
        mcp_puts(r, "{\"id\":\"usbraw4\",\"plane\":\"high_rate_raw\",\"status\":\"separate_module\",\"bound\":false},");
        mcp_puts(r, "{\"id\":\"usbplus\",\"plane\":\"high_rate_media\",\"status\":\"separate_module\",\"bound\":false}");
        mcp_puts(r, "],\"guidance\":\"use MCP for start/stop and telemetry; carry video/RAW/PCM on a dedicated USB ingest process\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "diag_logs") == 0) {
        int i, n = mcp_log_count, start = 0, emitted = 0;
        int32_t limit = 32;
        char cursor[32];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        {
            char level[16];
            if (json_get_str(args, "level", level, sizeof(level), 0, err) < 0) return -1;
            if (level[0] && strcmp(level, "info") != 0) {
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"records\":[],\"dropped\":");
                mcp_put_i32(r, mcp_log_dropped);
                mcp_puts(r, ",\"next_cursor\":null}");
                mcp_write_ok_suffix(r);
                return 0;
            }
        }
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)n, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (limit <= 0 || limit > 32) limit = 32;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"records\":[");
        for (i = start; i < n && emitted < limit; i++) {
            int idx = (mcp_log_head - n + i + MCP_LOGS) % MCP_LOGS;
            if (emitted) mcp_putc(r, ',');
            mcp_put_json_str(r, mcp_logs[idx]);
            emitted++;
        }
        mcp_puts(r, "],\"dropped\":");
        mcp_put_i32(r, mcp_log_dropped);
        mcp_puts(r, ",\"next_cursor\":");
        if (start + emitted < n) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, start + emitted);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        if (start == 0) put_crash_logs(r);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "diag_tasks") == 0) {
        int32_t limit = 32;
        int start = 1, id, emitted = 0, examined = 0, max;
        char cursor[32];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, 512, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (start < 1) start = 1;
        if (limit <= 0 || limit > 32) limit = 32;
        max = plat_task_max();
        if (max < 1) {
            mcp_err_set(err, "UNSUPPORTED", "task table bounds are not usable", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"tasks\":[");
        for (id = start; id <= max && emitted < limit && examined < 128; id++) {
            char tname[32];
            uint32_t pri = 0, state = 0, wait_id = 0;
            examined++;
            if (plat_task_at(id, tname, (int)sizeof(tname), &pri, &state, &wait_id) < 0) continue;
            if (emitted) mcp_putc(r, ',');
            mcp_puts(r, "{\"id\":");
            mcp_put_i32(r, id);
            mcp_puts(r, ",\"name\":");
            mcp_put_json_str(r, tname);
            mcp_puts(r, ",\"priority\":");
            mcp_put_u32(r, pri);
            mcp_puts(r, ",\"state\":");
            mcp_put_u32(r, state);
            mcp_puts(r, ",\"wait_id\":");
            mcp_put_u32(r, wait_id);
            mcp_putc(r, '}');
            emitted++;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (id <= max) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, id);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_puts(r, ",\"reason\":\"DryOS task attribute block used by the task menu; fields are raw and tasks are not changed\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "diag_selftest") == 0) {
        char suite[24], job[MCP_ID_MAX];
        jobject probe;
        mcp_err perr;
        int ok = 1;
        if (json_get_str(args, "suite", suite, sizeof(suite), 1, err) < 0) return -1;
        if (strcmp(suite, "protocol") != 0) {
            mcp_err_set(err, "UNSUPPORTED", "named selftest suite is not implemented", 0, "not_applied");
            return -1;
        }
        if (json_parse_object("{\"a\":1}", 7, &probe, &perr) < 0) ok = 0;
        if (json_parse_object("{\"a\":1,\"a\":2}", 13, &probe, &perr) == 0) ok = 0;
        if (!ok) {
            mcp_err_set(err, "INTERNAL", "protocol selftest failed", 0, "not_applied");
            return -1;
        }
        if (mcp_job_create("succeeded", suite, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"suite\":");
        mcp_put_json_str(r, suite);
        mcp_puts(r, ",\"hardware\":false}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "artifact_info") == 0 || strcmp(name, "artifact_download") == 0 ||
        strcmp(name, "artifact_upload") == 0 || strcmp(name, "artifact_release") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "artifact tools are host-owned", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown diagnostic tool", 0, "not_applied");
    return -1;
}
