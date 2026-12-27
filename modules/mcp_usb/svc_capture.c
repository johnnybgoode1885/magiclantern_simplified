#include "mcp_priv.h"
#include "canon_ae.h"

/* Shutter count usable as capture evidence; 0 when the body updates it late. */
static int shot_count(int *count)
{
    return plat_shutter_count_per_shot() && plat_shutter_count(count) == 0;
}

static const char *recorder_name(int recorder)
{
    return recorder == MOVIE_REC_RAW ? "ml_raw" : recorder == MOVIE_REC_CANON ? "canon" : "unknown";
}

/* "cf" or "sd": the card a new file is on. */
void mcp_saved_volume(const char *logical, char *dest, int cap)
{
    const char *known = movie_split_clip(logical) ? "cf" : plat_clip_volume(logical);
    if (known) memcpy(dest, known, 3);
    else if (plat_setting_get("file_destination", dest, cap) < 0 || !dest[0]) memcpy(dest, "sd", 3);
}

static void put_clip_volume(mcp_out *r, const char *clip)
{
    char dest[8] = {0};
    mcp_saved_volume(clip, dest, (int)sizeof(dest));
    mcp_puts(r, ",\"volume\":");
    mcp_put_json_str(r, dest);
}

static int saved_file_bytes(const char *logical, uint32_t *size)
{
    char dest[8];
    char native[96];
    int isdir = 0;
    uint32_t mtime = 0, attr = 0;
    char drive;
    int n;
    dest[0] = 0;
    if (!logical || logical[0] != '/' || !size) return -1;
    mcp_saved_volume(logical, dest, (int)sizeof(dest));
    drive = plat_drive_letter(dest);
    if (drive < 'A' || drive > 'Z') return -1;
    n = 0;
    while (logical[n]) n++;
    if (n + 3 >= (int)sizeof(native)) return -1;
    native[0] = drive;
    native[1] = ':';
    memcpy(native + 2, logical, (size_t)n + 1);
    {
        int src = plat_fs_stat(native, &isdir, size, &mtime, &attr);
        /* -2 is an oversized file, not a missing capture. Callers still fail closed. */
        if (src == -2) return -2;
        if (src < 0 || isdir || *size == 0) return -1;
    }
    return 0;
}

static void bracket_stop(mcp_err *err, const char *files, int shot, int n, const char *cur, int restore, int exposure_failed)
{
    int restored = 0;
    char back[16];
    mcp_capture_busy = 0;
    if (restore && cur && cur[0] && plat_setting_set("exposure_compensation", cur) == 0) {
        back[0] = 0;
        if (plat_setting_get("exposure_compensation", back, (int)sizeof(back)) == 0 && strcmp(back, cur) == 0)
            restored = 1;
    }
    mcp_bump_revision();
    if (shot <= 0) {
        mcp_err_set(err, exposure_failed ? "IO_ERROR" : "OUTCOME_UNKNOWN",
            exposure_failed ? "bracket exposure failed" : "capture ran but the saved file was not identified",
            exposure_failed ? 1 : 0, "not_applied");
    } else {
        mcp_err_set(err, "PARTIAL",
            exposure_failed ? "bracket stopped because exposure compensation was not accepted" : "bracket stopped after a shot whose file was not identified",
            0, "partially_applied");
    }
    {
        mcp_out d;
        int pass;
        for (pass = 0; pass < 2; pass++) {
            mcp_out_init(&d, err->details, (int)sizeof(err->details));
            mcp_puts(&d, "{\"files\":");
            if (pass) mcp_puts(&d, "null,\"files_truncated\":true");
            else mcp_puts(&d, files && files[0] ? files : "[]");
            mcp_puts(&d, ",\"completed\":");
            mcp_put_i32(&d, shot);
            mcp_puts(&d, ",\"not_attempted\":");
            mcp_put_i32(&d, n - shot - (shot < n ? 1 : 0));
            mcp_puts(&d, ",\"restored\":");
            mcp_puts(&d, restored ? "true" : "false");
            mcp_putc(&d, '}');
            if (!d.err) break;
        }
    }
}

static int afma_refused(int rc, mcp_err *err)
{
    const char *why =
        rc == -10 ? "the Dot-Tune module is not loaded" :
        rc == -1 ? "a Dot-Tune scan is running" :
        rc == -2 ? "the camera has not reported its AF microadjustment, or this build is read-only" :
        rc == -3 ? "attach a lens with electronic contacts" :
        rc == -4 ? "AF microadjustment is off; set mode 1 or 2 first" :
        rc == -5 ? "switch to photo mode" :
        rc == -6 ? "switch the lens to MF" :
        rc == -7 ? "no Dot-Tune scan is running" : "refused";
    mcp_err_set(err, rc == -10 ? "UNSUPPORTED" : rc == -6 || rc == -3 ? "PHYSICAL_ACTION_REQUIRED" :
                "NOT_AVAILABLE_IN_STATE", why, 0, "not_applied");
    return -1;
}

static int afma_tool(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    static const char *const scan[] = {"idle", "running", "done", "failed"};
    mcp_afma a;
    int rc, i;
    if (strcmp(name, "focus_halfpress") == 0) {
        int32_t hold = 0;
        int seen = 0;
        if (json_get_i32(args, "hold_ms", &hold, 1, err) < 0) return -1;
        if (plat_is_recording() || mcp_capture_busy) {
            mcp_err_set(err, "BUSY", "a recording or capture is active", 1, "not_applied");
            return -1;
        }
        rc = plat_halfpress((int)hold, &seen);
        if (rc < 0) return afma_refused(rc, err);
        mcp_write_ok_prefix(r);
        mcp_puts(r, seen ? "{\"seen\":true}" : "{\"seen\":false}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "focus_dottune") == 0) {
        char action[8];
        int start;
        if (json_get_str(args, "action", action, sizeof(action), 1, err) < 0) return -1;
        start = strcmp(action, "start") == 0;
        if (start && (plat_is_recording() || mcp_capture_busy)) {
            mcp_err_set(err, "BUSY", "a recording or capture is active", 1, "not_applied");
            return -1;
        }
        rc = plat_dottune(start);
        if (rc < 0) return afma_refused(rc, err);
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, start ? "{\"requested\":\"start\"}" : "{\"requested\":\"cancel\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "focus_afma_set") == 0) {
        int32_t mode = 0, wide = 0, tele = 0, all = 0;
        if (json_get_i32(args, "mode", &mode, 1, err) < 0 || json_get_i32(args, "wide", &wide, 1, err) < 0 ||
            json_get_i32(args, "tele", &tele, 1, err) < 0 || json_get_i32(args, "all", &all, 1, err) < 0) return -1;
        rc = plat_afma_set(mode, wide, tele, all);
        if (rc < 0) return afma_refused(rc, err);
        mcp_bump_revision();
        rc = plat_afma_get(&a);
        if (rc < 0 || a.mode != mode || a.wide != wide || a.tele != tele || a.all != all) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "AF microadjustment readback differs from the request", 0, "unknown");
            return -1;
        }
    }
    rc = plat_afma_get(&a);
    if (rc < 0) return afma_refused(rc, err);
    mcp_write_ok_prefix(r);
    mcp_puts(r, a.known ? "{\"known\":true" : "{\"known\":false");
    mcp_puts(r, ",\"mode\":"); mcp_put_i32(r, a.mode);
    mcp_puts(r, ",\"wide\":"); mcp_put_i32(r, a.wide);
    mcp_puts(r, ",\"tele\":"); mcp_put_i32(r, a.tele);
    mcp_puts(r, ",\"all\":"); mcp_put_i32(r, a.all);
    mcp_puts(r, ",\"scan\":"); mcp_put_json_str(r, scan[a.scan & 3]);
    mcp_puts(r, ",\"scan_result\":");
    if (a.scan == 2) mcp_put_i32(r, a.result); else mcp_puts(r, "null");
    mcp_puts(r, ",\"passes\":"); mcp_put_i32(r, a.passes);
    mcp_puts(r, ",\"scores_from_minus_20\":[");
    for (i = 0; i < MCP_AFMA_SCORES; i++) {
        if (i) mcp_putc(r, ',');
        mcp_put_i32(r, a.score[i]);
    }
    mcp_puts(r, "]}");
    mcp_write_ok_suffix(r);
    return 0;
}

int mcp_svc_capture(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strncmp(name, "focus_afma_", 11) == 0 || strcmp(name, "focus_dottune") == 0 ||
        strcmp(name, "focus_halfpress") == 0)
        return afma_tool(name, args, r, err);
    if (strcmp(name, "photo_capture") == 0) {
        /* Default off: this port's AF-lock capture path is not validated. */
        int af = 0;
        char dest[12];
        char file[80];
        char job[MCP_ID_MAX];
        uint32_t timeout_ms = 0;
        int have_timeout;
        if (json_get_bool(args, "autofocus", &af, 0, 0, err) < 0) return -1;
        if (json_get_str(args, "destination", dest, sizeof(dest), 0, err) < 0) return -1;
        have_timeout = json_get_u32(args, "timeout_ms", &timeout_ms, 0, err);
        if (have_timeout < 0) return -1;
        if (dest[0] && strcmp(dest, "card") != 0) {
            mcp_err_set(err, "UNSUPPORTED", "host destination is not verified; use card then transfer", 0, "not_applied");
            return -1;
        }
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is active", 0, "not_applied");
            return -1;
        }
        {
        int shutter_before = 0, shutter_after = 0;
        int rem_before = 0, rem_after = 0;
        uint64_t free_before = 0, free_after = 0;
        int have_before = shot_count(&shutter_before);
        int have_rem_before = plat_remaining_shots(&rem_before) == 0;
        int have_free_before = plat_shooting_free(&free_before) == 0;
        mcp_capture_busy = 1;
        if (plat_photo_capture(af, file, sizeof(file)) < 0 || file[0] != '/') {
            const char *diag = plat_capture_diag();
            mcp_capture_busy = 0;
            mcp_bump_revision();
            mcp_err_set(err, "OUTCOME_UNKNOWN", "capture ran but the saved file was not identified", 0, "unknown");
            if (diag && diag[0]) {
                mcp_out d;
                mcp_out_init(&d, err->details, (int)sizeof(err->details));
                mcp_puts(&d, "{\"diag\":");
                mcp_put_json_str(&d, diag);
                mcp_putc(&d, '}');
                if (d.err) err->details[0] = 0;
            }
            return -1;
        }
        {
            uint32_t bytes = 0;
            {
                int saved = saved_file_bytes(file, &bytes);
                if (saved == -2) {
                    mcp_out d;
                    mcp_capture_busy = 0;
                    mcp_bump_revision();
                    mcp_err_set(err, "OUT_OF_RANGE", "capture file exceeds 32-bit size", 0, "unknown");
                    mcp_out_init(&d, err->details, (int)sizeof(err->details));
                    mcp_puts(&d, "{\"file\":");
                    mcp_put_json_str(&d, file);
                    mcp_puts(&d, ",\"finalized\":false}");
                    return -1;
                }
                if (saved < 0) {
                    mcp_out d;
                    mcp_capture_busy = 0;
                    mcp_bump_revision();
                    mcp_err_set(err, "OUTCOME_UNKNOWN", "capture returned a path but the file was not on the card", 0, "unknown");
                    mcp_out_init(&d, err->details, (int)sizeof(err->details));
                    mcp_puts(&d, "{\"file\":");
                    mcp_put_json_str(&d, file);
                    mcp_puts(&d, ",\"finalized\":false}");
                    return -1;
                }
            }
            mcp_capture_busy = 0;
            {
                int have_after = shot_count(&shutter_after);
                int have_rem_after = plat_remaining_shots(&rem_after) == 0;
                int have_free_after = plat_shooting_free(&free_after) == 0;
                int counted = have_before && have_after;
                int rem_moved = have_rem_before && have_rem_after && rem_after < rem_before;
                int free_fell = have_free_before && have_free_after && free_after <= free_before &&
                                free_before - free_after >= bytes;
                /* Without a shutter counter, the new file plus the card space it took or a
                 * falling remaining-shot estimate is the exposure evidence. */
                int advanced = counted ? shutter_after > shutter_before : (free_fell || rem_moved);
                int free_ok = have_free_before && have_free_after && free_after + bytes == free_before;
                const char *job_state = advanced ? "succeeded" : "unconfirmed";
                if (mcp_job_create(job_state, file, job) < 0) job[0] = 0;
                mcp_event_push(4, file);
                mcp_bump_revision();
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"job_id\":");
                mcp_put_job_id(r, job);
                mcp_puts(r, ",\"state\":");
                mcp_put_json_str(r, job_state);
                mcp_puts(r, ",\"file\":");
                mcp_put_json_str(r, file);
                mcp_puts(r, ",\"exposure\":");
                mcp_put_json_str(r, advanced ? "complete" : "unconfirmed");
                mcp_puts(r, ",\"shutter_before\":");
                if (have_before) mcp_put_i32(r, shutter_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"shutter_after\":");
                if (have_after) mcp_put_i32(r, shutter_after); else mcp_puts(r, "null");
                mcp_puts(r, ",\"remaining_before\":");
                if (have_rem_before) mcp_put_i32(r, rem_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"remaining_after\":");
                if (have_rem_after) mcp_put_i32(r, rem_after); else mcp_puts(r, "null");
                mcp_puts(r, ",\"free_before\":");
                if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"free_after\":");
                if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
                mcp_puts(r, ",\"finalized\":true,\"bytes\":");
                mcp_put_u64s(r, bytes);
                mcp_puts(r, ",\"free_space_check\":");
                mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
                if (!advanced && counted) mcp_puts(r, ",\"reason\":\"shutter count did not advance\"");
                else if (!advanced) mcp_puts(r, ",\"reason\":\"shutter counter does not track each shot and neither card space nor remaining shots moved\"");
                else if (!counted && free_fell) mcp_puts(r, ",\"reason\":\"shutter counter does not track each shot; the new file and the card space it took confirm the exposure\"");
                else if (!counted) mcp_puts(r, ",\"reason\":\"shutter counter does not track each shot; the new file and remaining shot counter confirm the exposure\"");
                else if (!rem_moved) mcp_puts(r, ",\"reason\":\"remaining shot counter did not change\"");
                if (have_timeout > 0) {
                    mcp_puts(r, ",\"requested_timeout_ms\":");
                    mcp_put_u32(r, timeout_ms);
                    mcp_puts(r, ",\"waited_ms\":0,\"timeout_applied\":false");
                }
                mcp_putc(r, '}');
            }
            mcp_write_ok_suffix(r);
            return 0;
        }
        }
    }
    if (strcmp(name, "photo_burst") == 0) {
        int32_t count = 1, i;
        uint32_t interval = 0;
        int af = 0;
        int shutter_before = 0, shutter_after = 0, have_before = 0;
        int rem_before = 0, rem_after = 0, have_rem_before = 0;
        uint32_t saved_bytes = 0;
        uint64_t free_before = 0, free_after = 0;
        int have_free_before = 0;
        char job[MCP_ID_MAX];
        char files[2048];
        mcp_out fo;
        if (json_get_i32(args, "count", &count, 1, err) < 0) return -1;
        if (json_get_bool(args, "autofocus", &af, 0, 0, err) < 0) return -1;
        if (json_get_u32(args, "interval_ms", &interval, 0, err) < 0) return -1;
        if (interval > 10000) {
            mcp_err_set(err, "OUT_OF_RANGE", "burst interval must be 0..10000 ms", 0, "not_applied");
            return -1;
        }
        if (count < 1 || count > 9) {
            mcp_err_set(err, "OUT_OF_RANGE", "burst count must be 1..9", 0, "not_applied");
            return -1;
        }
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is active", 0, "not_applied");
            return -1;
        }
        have_before = shot_count(&shutter_before);
        have_rem_before = plat_remaining_shots(&rem_before) == 0;
        have_free_before = plat_shooting_free(&free_before) == 0;
        mcp_capture_busy = 1;
        mcp_out_init(&fo, files, sizeof(files));
        mcp_putc(&fo, '[');
        for (i = 0; i < count; i++) {
            char file[80];
            uint32_t bytes = 0;
            int missing;
            file[0] = 0;
            missing = plat_photo_capture(af && i == 0, file, sizeof(file)) < 0 || file[0] != '/';
            if (!missing) {
                int saved = saved_file_bytes(file, &bytes);
                if (saved == -2) missing = 3;
                else if (saved < 0) missing = 2;
            }
            if (missing) {
                mcp_capture_busy = 0;
                mcp_putc(&fo, ']');
                mcp_bump_revision();
                if (i == 0) {
                    mcp_err_set(err, missing == 3 ? "OUT_OF_RANGE" : "OUTCOME_UNKNOWN",
                                missing == 3 ? "capture file exceeds 32-bit size" :
                                missing == 2 ? "capture returned a path but the file was not on the card" : "capture ran but the saved file was not identified",
                                0, "unknown");
                } else {
                    mcp_out d;
                    int pass;
                    mcp_err_set(err, "PARTIAL",
                                missing == 3 ? "burst stopped after a file that exceeds 32-bit size" :
                                missing == 2 ? "burst stopped after a path that was not on the card" : "burst stopped after a shot whose file was not identified",
                                0, "partially_applied");
                    for (pass = 0; pass < 2; pass++) {
                        mcp_out_init(&d, err->details, (int)sizeof(err->details));
                        mcp_puts(&d, "{\"files\":");
                        mcp_puts(&d, pass ? "null,\"files_truncated\":true" : files);
                        mcp_puts(&d, ",\"completed\":");
                        mcp_put_i32(&d, i);
                        mcp_puts(&d, ",\"not_attempted\":");
                        mcp_put_i32(&d, count - i - 1);
                        mcp_putc(&d, '}');
                        if (!d.err) break;
                    }
                }
                return -1;
            }
            if (i) mcp_putc(&fo, ',');
            mcp_put_json_str(&fo, file);
            if (fo.err) {
                mcp_capture_busy = 0;
                mcp_bump_revision();
                mcp_err_set(err, "PARTIAL", "burst file list does not fit", 0, "partially_applied");
                return -1;
            }
            saved_bytes += bytes;
            if (interval && i + 1 < count) plat_delay_ms((int)interval);
        }
        mcp_putc(&fo, ']');
        mcp_capture_busy = 0;
        if (fo.err) {
            mcp_bump_revision();
            mcp_err_set(err, "PARTIAL", "burst file list does not fit", 0, "partially_applied");
            return -1;
        }
        {
            int have_after = shot_count(&shutter_after);
            int have_rem_after = plat_remaining_shots(&rem_after) == 0;
            int have_free_after = plat_shooting_free(&free_after) == 0;
            int confirmed = -1, rem_delta = -1, free_ok = 0;
            if (have_before && have_after && shutter_after >= shutter_before)
                confirmed = shutter_after - shutter_before;
            if (have_rem_before && have_rem_after && rem_before >= rem_after)
                rem_delta = rem_before - rem_after;
            if (have_free_before && have_free_after && free_after + saved_bytes == free_before)
                free_ok = 1;
            {
                const char *state = "succeeded";
                if (confirmed >= 0 && confirmed < count) state = "partial";
                else if (confirmed < 0 && !(free_ok || (rem_delta >= count))) state = "unconfirmed";
                if (mcp_job_create(state, files, job) < 0) job[0] = 0;
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"job_id\":");
                mcp_put_job_id(r, job);
                mcp_puts(r, ",\"state\":");
                mcp_put_json_str(r, state);
                mcp_puts(r, ",\"files\":");
                mcp_puts(r, files);
                mcp_puts(r, ",\"dropped\":null,\"interval_ms\":");
                mcp_put_u32(r, interval);
                mcp_puts(r, ",\"shutter_before\":");
                if (have_before) mcp_put_i32(r, shutter_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"shutter_after\":");
                if (have_after) mcp_put_i32(r, shutter_after); else mcp_puts(r, "null");
                mcp_puts(r, ",\"exposures_confirmed\":");
                if (confirmed < 0) mcp_puts(r, "null"); else mcp_put_i32(r, confirmed);
                mcp_puts(r, ",\"remaining_before\":");
                if (have_rem_before) mcp_put_i32(r, rem_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"remaining_after\":");
                if (have_rem_after) mcp_put_i32(r, rem_after); else mcp_puts(r, "null");
                mcp_puts(r, ",\"bytes_saved\":");
                mcp_put_u64s(r, saved_bytes);
                mcp_puts(r, ",\"free_before\":");
                if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
                mcp_puts(r, ",\"free_after\":");
                if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
                if (confirmed >= 0 && confirmed < count)
                    mcp_puts(r, ",\"reason\":\"dropped frames are not observed; the shutter count confirmed fewer files than were saved\"");
                else if (confirmed >= 0 && rem_delta >= 0 && rem_delta < confirmed)
                    mcp_puts(r, ",\"reason\":\"dropped frames are not observed; the remaining-shot counter fell by less than the confirmed exposures\"");
                else if (!free_ok)
                    mcp_puts(r, ",\"reason\":\"dropped frames are not observed; card free space did not fall by the saved bytes\"");
                else
                    mcp_puts(r, ",\"reason\":\"dropped frames are not observed\"");
                mcp_putc(r, '}');
            }
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "photo_bracket") == 0) {
        const jfield *ev;
        int32_t offsets[9], ev_base = 0;
        int n = 0, k, restore = 1, shot = 0;
        int shutter_before = 0, shutter_after = 0, have_before = 0;
        int rem_before = 0, rem_after = 0, have_rem_before = 0;
        uint32_t saved_bytes = 0;
        uint64_t free_before = 0, free_after = 0;
        int have_free_before = 0;
        char cur[16], files[2048], job[MCP_ID_MAX];
        mcp_out fo;
        int i = 0;
        const char *why = plat_unavailable_reason(name);
        if (why && why[0]) {
            mcp_err_set(err, "UNSUPPORTED", why, 0, "not_applied");
            return -1;
        }
        ev = json_get(args, "ev_offsets");
        if (json_get_bool(args, "restore", &restore, 0, 1, err) < 0) return -1;
        if (!ev || ev->type != JV_ARR || !ev->raw) {
            mcp_err_set(err, "INVALID_ARGUMENT", "ev_offsets must be an array", 0, "not_applied");
            return -1;
        }
        while (i < ev->rawlen && n < 9) {
            char num[16];
            int ni = 0;
            int32_t parsed = 0;
            while (i < ev->rawlen && (ev->raw[i] == ' ' || ev->raw[i] == ',' || ev->raw[i] == '[' || ev->raw[i] == ']')) i++;
            if (i >= ev->rawlen) break;
            if (ev->raw[i] == '+') i++;
            else if (ev->raw[i] == '-') num[ni++] = ev->raw[i++];
            if (i >= ev->rawlen || ev->raw[i] < '0' || ev->raw[i] > '9') {
                mcp_err_set(err, "INVALID_ARGUMENT", "ev_offsets must be integers", 0, "not_applied");
                return -1;
            }
            while (i < ev->rawlen && ev->raw[i] >= '0' && ev->raw[i] <= '9' && ni + 1 < (int)sizeof(num))
                num[ni++] = ev->raw[i++];
            num[ni] = 0;
            if (i < ev->rawlen && ev->raw[i] >= '0' && ev->raw[i] <= '9') {
                mcp_err_set(err, "OUT_OF_RANGE", "bracket offset does not fit in 32 bits", 0, "not_applied");
                return -1;
            }
            if (mcp_parse_i32(num, &parsed) < 0) {
                mcp_err_set(err, "OUT_OF_RANGE", "bracket offset does not fit in 32 bits", 0, "not_applied");
                return -1;
            }
            offsets[n++] = parsed;
        }
        while (i < ev->rawlen && (ev->raw[i] == ' ' || ev->raw[i] == ',' || ev->raw[i] == '[' || ev->raw[i] == ']')) i++;
        if (i < ev->rawlen) {
            mcp_err_set(err, "OUT_OF_RANGE", "bracket accepts at most 9 offsets", 0, "not_applied");
            return -1;
        }
        if (n < 1) {
            mcp_err_set(err, "OUT_OF_RANGE", "bracket needs 1..9 offsets", 0, "not_applied");
            return -1;
        }
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is active", 0, "not_applied");
            return -1;
        }
        cur[0] = 0;
        /* Offsets are relative to the current value, and restore writes it back:
         * without it the bracket would set values it cannot undo. */
        if (plat_setting_get("exposure_compensation", cur, sizeof(cur)) < 0 ||
            mcp_parse_i32(cur, &ev_base) < 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "current exposure compensation is not readable", 1, "not_applied");
            return -1;
        }
        char mode[16], exposure[16], selector[24];
        int limit = plat_lv_on() || plat_mode_get(mode, sizeof(mode), exposure, sizeof(exposure),
                    selector, sizeof(selector)) < 0 || strcmp(mode, "photo") ? 24 : 40;
        for (k = 0; k < n; k++) {
            int64_t target = (int64_t)ev_base + offsets[k];
            if (!canon_ae_valid(target, limit)) {
                mcp_err_set(err, "OUT_OF_RANGE", "bracket offset moves exposure compensation out of range", 0, "not_applied");
                return -1;
            }
        }
        {
            const jfield *base = json_get(args, "base_settings");
            if (base) {
                int bi;
                if (base->type != JV_OBJ) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "base_settings must be an object", 0, "not_applied");
                    return -1;
                }
                /* Empty closed object only; applying base exposure is unimplemented. */
                for (bi = 0; base->raw && bi < base->rawlen; bi++) {
                    if (base->raw[bi] == '"') {
                        mcp_err_set(err, "UNSUPPORTED", "base_settings is not applied", 0, "not_applied");
                        return -1;
                    }
                }
            }
        }
        have_before = shot_count(&shutter_before);
        have_rem_before = plat_remaining_shots(&rem_before) == 0;
        have_free_before = plat_shooting_free(&free_before) == 0;
        mcp_capture_busy = 1;
        mcp_out_init(&fo, files, sizeof(files));
        mcp_putc(&fo, '[');
        for (k = 0; k < n; k++) {
            char val[16], file[80];
            mcp_out vo;
            file[0] = 0;
            mcp_out_init(&vo, val, sizeof(val));
            mcp_put_i32(&vo, (int32_t)((int64_t)ev_base + offsets[k]));
            char observed[16];
            if (plat_setting_set("exposure_compensation", val) < 0 ||
                plat_setting_get("exposure_compensation", observed, sizeof(observed)) < 0 ||
                strcmp(observed, val)) {
                mcp_putc(&fo, ']');
                bracket_stop(err, files, shot, n, cur, restore, 1);
                return -1;
            }
            if (plat_photo_capture(0, file, sizeof(file)) < 0 || file[0] != '/') {
                mcp_putc(&fo, ']');
                bracket_stop(err, files, shot, n, cur, restore, 0);
                return -1;
            }
            {
                uint32_t bytes = 0;
                {
                    int saved = saved_file_bytes(file, &bytes);
                    if (saved == -2) {
                        mcp_putc(&fo, ']');
                        bracket_stop(err, files, shot, n, cur, restore, 0);
                        mcp_err_set(err, "OUT_OF_RANGE", "bracket file exceeds 32-bit size", 0, "unknown");
                        return -1;
                    }
                    if (saved < 0) {
                        mcp_putc(&fo, ']');
                        bracket_stop(err, files, shot, n, cur, restore, 0);
                        return -1;
                    }
                }
                saved_bytes += bytes;
            }
            if (shot) mcp_putc(&fo, ',');
            mcp_put_json_str(&fo, file);
            if (fo.err) {
                mcp_capture_busy = 0;
                if (restore && cur[0]) plat_setting_set("exposure_compensation", cur);
                mcp_bump_revision();
                mcp_err_set(err, "PARTIAL", "bracket file list does not fit", 0, "partially_applied");
                return -1;
            }
            shot++;
        }
        mcp_putc(&fo, ']');
        mcp_capture_busy = 0;
        if (fo.err) {
            if (restore && cur[0]) plat_setting_set("exposure_compensation", cur);
            mcp_bump_revision();
            mcp_err_set(err, "PARTIAL", "bracket file list does not fit", 0, "partially_applied");
            return -1;
        }
        {
            int did_restore = 0;
            int have_after, confirmed = -1, have_rem_after, rem_delta = -1, have_free_after, free_ok = 0;
            char back[16];
            back[0] = 0;
            if (restore && cur[0] && plat_setting_set("exposure_compensation", cur) == 0 &&
                plat_setting_get("exposure_compensation", back, (int)sizeof(back)) == 0 &&
                strcmp(back, cur) == 0) did_restore = 1;
            have_after = shot_count(&shutter_after);
            have_rem_after = plat_remaining_shots(&rem_after) == 0;
            if (have_before && have_after && shutter_after >= shutter_before)
                confirmed = shutter_after - shutter_before;
            if (have_rem_before && have_rem_after && rem_before >= rem_after)
                rem_delta = rem_before - rem_after;
            have_free_after = plat_shooting_free(&free_after) == 0;
            if (have_free_before && have_free_after && free_after + saved_bytes == free_before)
                free_ok = 1;
        {
            const char *state = "succeeded";
            if (confirmed >= 0 && confirmed < shot) state = "partial";
            else if (confirmed < 0 && !(free_ok || (rem_delta >= shot))) state = "unconfirmed";
            if (mcp_job_create(state, files, job) < 0) job[0] = 0;
            mcp_bump_revision();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":");
            mcp_put_json_str(r, state);
            mcp_puts(r, ",\"files\":");
            mcp_puts(r, files);
            mcp_puts(r, ",\"restored\":");
            mcp_puts(r, did_restore ? "true" : "false");
            mcp_puts(r, ",\"shutter_before\":");
            if (have_before) mcp_put_i32(r, shutter_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"shutter_after\":");
            if (have_after) mcp_put_i32(r, shutter_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"exposures_confirmed\":");
            if (confirmed < 0) mcp_puts(r, "null"); else mcp_put_i32(r, confirmed);
            mcp_puts(r, ",\"remaining_before\":");
            if (have_rem_before) mcp_put_i32(r, rem_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"remaining_after\":");
            if (have_rem_after) mcp_put_i32(r, rem_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"bytes_saved\":");
            mcp_put_u64s(r, saved_bytes);
            mcp_puts(r, ",\"free_before\":");
            if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            if (confirmed >= 0 && confirmed < shot)
                mcp_puts(r, ",\"reason\":\"the shutter count confirmed fewer files than were saved\"");
            else if (confirmed >= 0 && rem_delta >= 0 && rem_delta < confirmed)
                mcp_puts(r, ",\"reason\":\"the remaining-shot counter fell by less than the confirmed exposures\"");
            else if (!free_ok)
                mcp_puts(r, ",\"reason\":\"card free space did not fall by the saved bytes\"");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
            }
        }
    }
    if (strcmp(name, "focus_autofocus") == 0) {
        uint32_t timeout = 2000;
        int confirmed = 0, waited = 0, applied = 0, cm = 0, have_cm;
        if (json_get_u32(args, "timeout_ms", &timeout, 0, err) < 0) return -1;
        if (json_get(args, "region")) {
            mcp_err_set(err, "UNSUPPORTED", "focus region is not applied", 0, "not_applied");
            return -1;
        }
        if (plat_focus_af((int)timeout, &confirmed, &waited, &applied) < 0) {
            mcp_err_set(err, "IO_ERROR", "autofocus did not run", 1, "not_applied");
            return -1;
        }
        have_cm = plat_lens_focus_cm(&cm) == 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"confirmed\":");
        mcp_puts(r, confirmed ? "true" : "false");
        mcp_puts(r, ",\"unknown\":");
        mcp_puts(r, confirmed ? "false" : "true");
        mcp_puts(r, ",\"requested_timeout_ms\":");
        mcp_put_u32(r, timeout);
        mcp_puts(r, ",\"waited_ms\":");
        mcp_put_i32(r, waited);
        mcp_puts(r, ",\"applied_timeout_ms\":");
        mcp_put_i32(r, applied);
        mcp_puts(r, ",\"distance_cm\":");
        if (have_cm) mcp_put_i32(r, cm); else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "focus_drive") == 0) {
        char dir[8];
        int32_t steps = 1, step_size = 1;
        if (json_get_str(args, "direction", dir, sizeof(dir), 1, err) < 0) return -1;
        if (json_get_i32(args, "steps", &steps, 1, err) < 0) return -1;
        if (strcmp(dir, "near") != 0 && strcmp(dir, "far") != 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "direction must be near or far", 0, "not_applied");
            return -1;
        }
        if (steps < 1 || steps > 100) {
            mcp_err_set(err, "OUT_OF_RANGE", "focus steps must be 1..100", 0, "not_applied");
            return -1;
        }
        {
            int got_size = json_get_i32(args, "step_size", &step_size, 0, err);
            if (got_size < 0) return -1;
            if (got_size == 0) step_size = 1;
            if (step_size < 1 || step_size > 3) {
                mcp_err_set(err, "OUT_OF_RANGE", "step_size must be 1..3", 0, "not_applied");
                return -1;
            }
        }
        {
            int before = 0, after = 0, done = 0, confirmed = 0, rc;
            int have_before, have_after, moved = -1;
            have_before = plat_lens_focus_cm(&before) == 0;
            rc = plat_focus_drive(strcmp(dir, "near") == 0, steps, step_size, &done, &confirmed);
            if (rc == -1) {
                mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", plat_focus_drive_block(), 1, "not_applied");
                return -1;
            }
            have_after = plat_lens_focus_cm(&after) == 0;
            if (have_before && have_after) moved = before != after;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"requested\":");
            mcp_put_i32(r, steps);
            mcp_puts(r, ",\"completed\":");
            mcp_put_i32(r, done);
            mcp_puts(r, ",\"confirmed\":");
            mcp_put_i32(r, confirmed);
            mcp_puts(r, ",\"direction\":");
            mcp_put_json_str(r, dir);
            mcp_puts(r, ",\"distance_before_cm\":");
            if (have_before) mcp_put_i32(r, before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"distance_after_cm\":");
            if (have_after) mcp_put_i32(r, after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"moved\":");
            if (moved < 0) mcp_puts(r, "null");
            else mcp_puts(r, moved ? "true" : "false");
            mcp_puts(r, ",\"reason\":");
            if (rc == -3) mcp_puts(r, "\"out of time; ask again for the remaining steps\"}");
            else if (rc < 0) mcp_puts(r, "\"stopped: Live View, AF or the camera state changed\"}");
            else if (confirmed < done) mcp_puts(r, "\"steps sent; the camera does not confirm them, check the distance\"}");
            else mcp_puts(r, "null}");
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "video_formats") == 0) {
        char backend[12];
        int movie = 0, resolution = -1, fps = -1;
        const char *label = NULL;
        if (json_get_str(args, "backend", backend, sizeof(backend), 0, err) < 0) return -1;
        mcp_write_ok_prefix(r);
        if (backend[0] && strcmp(backend, "ml_raw") == 0) {
            /* Build capabilities. Presence and readiness depend on loaded modules. */
            static const char *const formats[] = {
                "{\"mode\":\"High speed RAW clip\",\"size\":[[2256,764]],\"bits\":[14],\"fps\":[100,119.88],\"audio\":[\"off\"],\"route\":\"ml_menu_run hfr_clip\",\"destination\":\"card\",\"requires\":\"Optional hfr_clip module and Canon HFR\"}",
                "{\"mode\":\"USB only\",\"source\":\"full-hd\",\"size\":[[2232,1261]],\"bits\":[14],\"fps\":[25],\"codec\":\"LJ92\",\"audio\":[\"mono\"],\"route\":\"rawusb\",\"destination\":\"PC\",\"requires\":\"Guarded core and paired rawusb and mlv_lite\"}",
                "{\"mode\":\"Full HD lossless\",\"source\":\"full-hd\",\"size\":[[2232,1261],[1920,1080],[1280,720],[2232,936]],\"bits\":[14,12,10],\"fps\":[25],\"codec\":\"LJ92\",\"audio\":[\"off\",\"mono\",\"stereo\"],\"route\":\"ml_raw\",\"destination\":\"card or card and PC\",\"requires\":\"10-bit and stereo experimental\"}",
                "{\"mode\":\"Full HD plain\",\"source\":\"full-hd\",\"size\":[[1824,774]],\"bits\":[16],\"fps\":[25,12.5],\"route\":\"ml_raw\",\"destination\":\"card\",\"requires\":\"Use canon for simultaneous Canon recording\"}",
                "{\"mode\":\"4K RAW12\",\"source\":\"4k\",\"size\":[[4104,2166],[2560,1440],[1920,1080],[1280,720],[4096,2160],[2064,2160]],\"bits\":[12],\"fps\":[25,12.5],\"route\":\"canon\",\"destination\":\"card\",\"requires\":\"Canon movie alongside RAW. HDR+ needs buffered 25p\"}",
                "{\"mode\":\"Two-card RAW\",\"source\":\"4k\",\"size\":[[2304,1296]],\"bits\":[14],\"fps\":[25],\"audio\":[\"off\"],\"route\":\"ml_raw\",\"destination\":\"CF and SD\",\"requires\":\"Two-card RAW on and ordinary RAW off\"}",
                "{\"mode\":\"Direct USB\",\"source\":\"full-hd\",\"size\":[[1824,774]],\"bits\":[16],\"fps\":[25],\"audio\":[\"off\"],\"route\":\"rawusb\",\"destination\":\"PC\",\"requires\":\"Ordinary RAW off\"}"
            };
            mcp_puts(r, "{\"observed\":false,\"formats\":[");
            for (unsigned i=0; i<sizeof(formats)/sizeof(formats[0]); i++) {
                if (i) mcp_putc(r, ',');
                mcp_puts(r,formats[i]);
            }
            mcp_puts(r, "],\"reason\":\"5D4 build options. Check enabled modules and current movie mode before recording.\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (plat_movie_observed(&movie, &resolution, &fps) < 0 ||
            resolution < 0 || resolution > 16 || fps < 1 || fps > 240) {
            mcp_puts(r, "{\"formats\":[],\"reason\":\"current movie mode could not be read\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (resolution == 0) label = "full-hd";
        else if (resolution == 1) label = "720p";
        else if (resolution == 2) label = "480p";
        else if (resolution == 3) label = "4k";
        mcp_puts(r, "{\"formats\":[{\"backend\":\"canon\",\"resolution\":");
        mcp_put_i32(r, resolution);
        mcp_puts(r, ",\"fps\":");
        mcp_put_i32(r, fps);
        mcp_puts(r, ",\"label\":");
        if (label) mcp_put_json_str(r, label); else mcp_puts(r, "null");
        mcp_puts(r, ",\"movie_mode\":");
        mcp_puts(r, movie ? "true" : "false");
        mcp_puts(r, ",\"observed\":true}],\"reason\":\"only the current movie mode is observed; other combinations are not enumerated\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_reconcile_video_start();
    if (mcp_video_start_pending && strcmp(name, "video_stop") == 0) {
        mcp_err_set(err, "OUTCOME_UNKNOWN", "start still pending; check video_status before stopping",
                    1, "unknown");
        return -1;
    }
    if (strcmp(name, "video_start") == 0) {
        char backend[12], job[MCP_ID_MAX];
        int want;
        const char *why = plat_unavailable_reason(name);
        if (why && why[0]) {
            mcp_err_set(err, "UNSUPPORTED", why, 0, "not_applied");
            return -1;
        }
        if (json_get_str(args, "backend", backend, sizeof(backend), 1, err) < 0) return -1;
        {
            char format_id[32], destination[32];
            if (json_get_str(args, "format_id", format_id, sizeof(format_id), 0, err) < 0) return -1;
            if (json_get_str(args, "destination", destination, sizeof(destination), 0, err) < 0) return -1;
            if (format_id[0] || destination[0]) {
                mcp_err_set(err, "UNSUPPORTED", "format_id and destination are not validated", 0, "not_applied");
                return -1;
            }
        }
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is already active", 0, "not_applied");
            return -1;
        }
        if (mcp_video_start_pending) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording start is pending", 0, "not_applied");
            return -1;
        }
        if (mcp_video_stop_unknown || mcp_video_pending_clip[0]) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE",
                        "finalize the previous clip with video_stop before starting another recording",
                        0, "not_applied");
            return -1;
        }
        want = strcmp(backend, "ml_raw") == 0 ? MOVIE_REC_RAW : MOVIE_REC_CANON;
        {
            uint32_t max_duration = 0;
            if (json_get_u32(args, "max_duration_s", &max_duration, 0, err) < 0) return -1;
            if (max_duration > 3600) {
                mcp_err_set(err, "OUT_OF_RANGE", "max duration must be 0..3600 seconds", 0, "not_applied");
                return -1;
            }
            {
                const char *block = plat_video_block_reason();
                if (!block || !block[0]) block = plat_video_backend_block(want);
                if (block && block[0]) {
                    mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", block, 0, "not_applied");
                    return -1;
                }
            }
            int started_at = plat_now_ms();
            int status = plat_video_start();
            if (status < 0) {
                mcp_err_set(err, "IO_ERROR", "recording did not start", 1, "not_applied");
                return -1;
            }
            if (!status && !plat_is_recording()) {
                mcp_err_set(err, "OUTCOME_UNKNOWN", "recording ended before confirmation", 0, "unknown");
                return -1;
            }
            mcp_video_start_ms = started_at;
            mcp_video_max_s = max_duration;
            mcp_video_want = want;
            mcp_video_stop_misses = 0;
            mcp_recording_owned = status == 0;
            if (status > 0) {
                mcp_out d;
                mcp_video_start_pending = 1;
                mcp_reconcile_video_start();
                if (mcp_video_start_pending) mcp_bump_revision();
                mcp_err_set(err, "OUTCOME_UNKNOWN",
                            "start timed out; check video_status and use video_stop for rec-1",
                            0, "unknown");
                mcp_out_init(&d, err->details, (int)sizeof(err->details));
                mcp_puts(&d, "{\"recording_id\":\"rec-1\",\"recording\":");
                mcp_puts(&d, mcp_recording_owned ? "true}" : "false}");
                return -1;
            }
            if (plat_video_recorder() != want) {
                char msg[160], clip[80];
                mcp_out m;
                int stopped = plat_video_stop() == 0 && !plat_is_recording();
                clip[0] = 0;
                if (stopped) {
                    plat_last_clip(clip, (int)sizeof(clip));
                    mcp_clear_capture_state();
                } else {
                    mcp_video_max_s = 1; /* the worker keeps trying */
                }
                mcp_bump_revision();
                mcp_out_init(&m, msg, (int)sizeof(msg));
                mcp_puts(&m, want == MOVIE_REC_RAW ? "Canon video started instead of ML RAW; "
                                                   : "ML RAW started instead of Canon video; ");
                mcp_puts(&m, stopped ? "stopped, clip " : "it is still recording, use video_stop");
                if (stopped) mcp_puts(&m, clip[0] ? clip : "not identified");
                mcp_err_set(err, "OUTCOME_UNKNOWN", msg, 0, "unknown");
                return -1;
            }
        }
        if (mcp_job_create("succeeded", "rec-1", job) < 0) job[0] = 0;
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"recording_id\":\"rec-1\",\"recorder\":");
        mcp_put_json_str(r, recorder_name(want));
        if (want == MOVIE_REC_RAW)
            mcp_puts(r, ",\"note\":\"ML prepares the card first; the first frame can come 1 to 8 s later\"");
        mcp_puts(r, ",\"max_duration_s\":");
        mcp_put_u32(r, mcp_video_max_s);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "video_status") == 0) {
        int elapsed = -1;
        uint64_t freeb = 0;
        int have_free = plat_shooting_free(&freeb) == 0;
        char recording_id[MCP_ID_MAX];
        if (json_get_str(args, "recording_id", recording_id, sizeof(recording_id), 0, err) < 0) return -1;
        if (recording_id[0] && strcmp(recording_id, "rec-1") != 0) {
            mcp_err_set(err, "NOT_FOUND", "recording_id does not match the MCP recording", 0, "not_applied");
            return -1;
        }
        if (plat_is_recording() && mcp_recording_owned) {
            int now = plat_now_ms();
            if (now >= mcp_video_start_ms) elapsed = now - mcp_video_start_ms;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"state\":");
        mcp_put_json_str(r, plat_is_recording() ? "recording" : "idle");
        mcp_puts(r, ",\"recorder\":");
        if (plat_is_recording()) mcp_put_json_str(r, recorder_name(plat_video_recorder())); else mcp_puts(r, "null");
        mcp_puts(r, ",\"start_pending\":");
        mcp_puts(r, mcp_video_start_pending ? "true" : "false");
        mcp_puts(r, ",\"elapsed_ms\":");
        if (elapsed < 0) mcp_puts(r, "null"); else mcp_put_i32(r, elapsed);
        mcp_puts(r, ",\"frames\":null,\"drops\":null,\"bytes\":null,\"free_bytes\":");
        if (have_free) mcp_put_u64s(r, freeb); else mcp_puts(r, "null");
        mcp_puts(r, ",\"max_duration_s\":");
        mcp_put_u32(r, mcp_video_max_s);
        mcp_puts(r, ",\"pending_clip\":");
        if (mcp_video_pending_clip[0] == '/') mcp_put_json_str(r, mcp_video_pending_clip);
        else mcp_puts(r, "null");
        mcp_puts(r, ",\"max_duration_unfinalized\":");
        mcp_puts(r, mcp_video_stop_unknown ? "true" : "false");
        mcp_puts(r, ",\"reason\":\"frames, drops and recorded bytes are not observed\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "video_stop") == 0) {
        char job[MCP_ID_MAX];
        char recording_id[MCP_ID_MAX];
        const char *why = plat_unavailable_reason(name);
        if (why && why[0]) {
            mcp_err_set(err, "UNSUPPORTED", why, 0, "not_applied");
            return -1;
        }
        if (json_get_str(args, "recording_id", recording_id, sizeof(recording_id), 0, err) < 0) return -1;
        if (recording_id[0] && strcmp(recording_id, "rec-1") != 0) {
            mcp_err_set(err, "NOT_FOUND", "recording_id does not match the MCP recording", 0, "not_applied");
            return -1;
        }
        if (mcp_video_stop_unknown) {
            char clip[80];
            uint32_t bytes = 0;
            clip[0] = 0;
            plat_last_clip(clip, (int)sizeof(clip));
            if (clip[0] == '/' && saved_file_bytes(clip, &bytes) == 0) {
                mcp_video_stop_unknown = 0;
                mcp_recording_owned = 0;
                mcp_video_max_s = 0;
                mcp_video_pending_clip[0] = 0;
                if (mcp_job_create("succeeded", clip, job) < 0) job[0] = 0;
                mcp_bump_revision();
                mcp_apply_deferred_expired_lock();
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"job_id\":");
                if (job[0]) mcp_put_job_id(r, job); else mcp_puts(r, "null");
                mcp_puts(r, ",\"state\":\"succeeded\",\"finalized\":true,\"file\":");
                mcp_put_json_str(r, clip);
                put_clip_volume(r, clip);
                mcp_puts(r, ",\"bytes\":");
                mcp_put_u64s(r, bytes);
                mcp_puts(r, ",\"reason\":\"clip identified after an unfinished stop\"}");
                mcp_write_ok_suffix(r);
                return 0;
            }
            if (++mcp_video_stop_misses < 2) {
                mcp_err_set(err, "OUTCOME_UNKNOWN", "recording stopped but the clip file was not identified", 0, "unknown");
                return -1;
            }
            /* Asked twice. Nothing records, so do not hold the camera for it. */
            mcp_clear_capture_state();
            mcp_bump_revision();
            mcp_apply_deferred_expired_lock();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"state\":\"unknown\",\"finalized\":false,\"file\":null,"
                        "\"reason\":\"recording stopped; the clip was not identified and is no longer tracked\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (mcp_video_pending_clip[0] == '/') {
            char clip[80];
            uint32_t bytes = 0;
            int n = 0;
            while (mcp_video_pending_clip[n] && n + 1 < (int)sizeof(clip)) {
                clip[n] = mcp_video_pending_clip[n];
                n++;
            }
            clip[n] = 0;
            mcp_video_pending_clip[0] = 0;
            mcp_recording_owned = 0;
            mcp_video_max_s = 0;
            {
                int saved = saved_file_bytes(clip, &bytes);
                if (saved == -2) {
                    mcp_video_stop_unknown = 1;
                    mcp_apply_deferred_expired_lock();
                    mcp_err_set(err, "OUT_OF_RANGE", "max duration clip exceeds 32-bit size", 0, "unknown");
                    return -1;
                }
                if (saved < 0) {
                    mcp_video_stop_unknown = 1;
                    mcp_apply_deferred_expired_lock();
                    mcp_err_set(err, "OUTCOME_UNKNOWN", "max duration clip path was not on the card", 0, "unknown");
                    return -1;
                }
            }
            if (mcp_job_create("succeeded", clip, job) < 0) job[0] = 0;
            mcp_bump_revision();
            mcp_apply_deferred_expired_lock();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            if (job[0]) mcp_put_job_id(r, job); else mcp_puts(r, "null");
            mcp_puts(r, ",\"state\":\"succeeded\",\"finalized\":true,\"file\":");
            mcp_put_json_str(r, clip);
            put_clip_volume(r, clip);
            mcp_puts(r, ",\"bytes\":");
            mcp_put_u64s(r, bytes);
            mcp_puts(r, ",\"reason\":\"recording stopped at max duration\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (!plat_is_fake() && !mcp_recording_owned) {
            mcp_err_set(err, "PERMISSION_DENIED", "recording was not started by MCP", 0, "not_applied");
            return -1;
        }
        /* An owned recording that already ended is finalized below. */
        {
        uint64_t free_before = 0, free_after = 0;
        int have_free_before = plat_shooting_free(&free_before) == 0;
        if (plat_video_stop() < 0) {
            if (plat_video_saving()) {
                mcp_err_set(err, "TIMEOUT", "ML RAW stopped and is still saving; call video_stop again", 1, "unknown");
                return -1;
            }
            mcp_err_set(err, "IO_ERROR", "recording did not stop", 1, "unknown");
            return -1;
        }
        if (!plat_is_fake() && plat_is_recording()) {
            mcp_err_set(err, "TIMEOUT", "recording stop was not confirmed", 1, "unknown");
            return -1;
        }
        mcp_recording_owned = 0;
        mcp_video_max_s = 0;
        mcp_video_pending_clip[0] = 0;
        {
            char clip[80];
            uint32_t bytes = 0;
            int have = 0, have_free_after, free_ok = 0;
            clip[0] = 0;
            plat_last_clip(clip, (int)sizeof(clip));
            {
                int saved = clip[0] == '/' ? saved_file_bytes(clip, &bytes) : -1;
                if (saved == 0) have = 1;
                else if (saved == -2) {
                    mcp_video_stop_unknown = 1;
                    mcp_apply_deferred_expired_lock();
                    mcp_err_set(err, "OUT_OF_RANGE", "recording stopped but the clip exceeds 32-bit size", 0, "unknown");
                    return -1;
                }
            }
            have_free_after = plat_shooting_free(&free_after) == 0;
            if (have && have_free_before && have_free_after && free_after + bytes == free_before) free_ok = 1;
            if (!have) {
                mcp_video_stop_unknown = 1;
                mcp_apply_deferred_expired_lock();
                mcp_video_stop_misses = 1;
                mcp_err_set(err, "OUTCOME_UNKNOWN", "recording stopped but the clip file was not identified", 0, "unknown");
                return -1;
            }
            if (mcp_job_create("succeeded", clip, job) < 0) job[0] = 0;
            mcp_bump_revision();
            mcp_apply_deferred_expired_lock();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            if (job[0]) mcp_put_job_id(r, job); else mcp_puts(r, "null");
            mcp_puts(r, ",\"state\":\"succeeded\",\"finalized\":true,\"file\":");
            mcp_put_json_str(r, clip);
            put_clip_volume(r, clip);
            mcp_puts(r, ",\"bytes\":");
            mcp_put_u64s(r, bytes);
            mcp_puts(r, ",\"free_before\":");
            if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
        }
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "photo_focus_stack") == 0) {
        int32_t count = 0, steps = 0;
        char dir[8];
        int af_first = 0, near, i, shot = 0;
        char files[9][80];
        if (json_get_i32(args, "count", &count, 1, err) < 0) return -1;
        if (json_get_str(args, "direction", dir, sizeof(dir), 1, err) < 0) return -1;
        if (json_get_i32(args, "steps_per_shot", &steps, 1, err) < 0) return -1;
        if (json_get_bool(args, "autofocus_first", &af_first, 0, 0, err) < 0) return -1;
        if (count < 2 || count > 9) {
            mcp_err_set(err, "OUT_OF_RANGE", "focus stack count must be 2..9", 0, "not_applied");
            return -1;
        }
        if (strcmp(dir, "near") != 0 && strcmp(dir, "far") != 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "direction must be near or far", 0, "not_applied");
            return -1;
        }
        if (steps < 1 || steps > 100) {
            mcp_err_set(err, "OUT_OF_RANGE", "steps_per_shot must be 1..100", 0, "not_applied");
            return -1;
        }
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is active", 0, "not_applied");
            return -1;
        }
        near = strcmp(dir, "near") == 0;
        {
            int shutter_before = 0, shutter_after = 0, have_before = 0, have_after = 0, confirmed = -1;
            int rem_before = 0, rem_after = 0;
            const char *state = "succeeded";
            have_before = shot_count(&shutter_before);
            if (plat_remaining_shots(&rem_before) < 0) rem_before = -1;
            mcp_capture_busy = 1;
            if (af_first) {
                int af_ok = 0, waited = 0, applied = 0;
                (void)plat_focus_af(2000, &af_ok, &waited, &applied);
            }
            for (i = 0; i < count; i++) {
                files[i][0] = 0;
                if (i > 0 && plat_focus_drive(near, steps, 1, NULL, NULL) < 0) {
                    mcp_capture_busy = 0;
                    mcp_err_set(err, "PARTIAL", "focus drive failed mid-stack", 1, "unknown");
                    return -1;
                }
                if (plat_photo_capture(0, files[i], (int)sizeof(files[i])) < 0 || files[i][0] != '/') {
                    mcp_capture_busy = 0;
                    mcp_bump_revision();
                    mcp_err_set(err, shot ? "PARTIAL" : "OUTCOME_UNKNOWN",
                                shot ? "focus stack stopped after a missing file" : "first stack file was not identified",
                                0, "unknown");
                    return -1;
                }
                {
                    uint32_t bytes = 0;
                    {
                    int saved = saved_file_bytes(files[i], &bytes);
                    if (saved == -2) {
                        mcp_capture_busy = 0;
                        mcp_bump_revision();
                        mcp_err_set(err, "OUT_OF_RANGE", "stack file exceeds 32-bit size", 0, "unknown");
                        return -1;
                    }
                    if (saved < 0) {
                        mcp_capture_busy = 0;
                        mcp_bump_revision();
                        mcp_err_set(err, shot ? "PARTIAL" : "OUTCOME_UNKNOWN",
                                    shot ? "focus stack stopped after an unverified file" : "first stack file was not on the card",
                                    0, "unknown");
                        return -1;
                    }
                    }
                }
                shot++;
            }
            mcp_capture_busy = 0;
            have_after = shot_count(&shutter_after);
            if (have_before && have_after && shutter_after >= shutter_before)
                confirmed = shutter_after - shutter_before;
            if (confirmed >= 0 && confirmed < shot) state = "partial";
            else if (confirmed < 0) {
                int card = rem_before >= 0 && plat_remaining_shots(&rem_after) == 0 &&
                           rem_before - rem_after >= shot;
                if (!card) state = "unconfirmed";
            }
            mcp_bump_revision();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"state\":");
            mcp_put_json_str(r, state);
            mcp_puts(r, ",\"completed\":");
            mcp_put_i32(r, shot);
            mcp_puts(r, ",\"files\":[");
            for (i = 0; i < shot; i++) {
                if (i) mcp_putc(r, ',');
                mcp_put_json_str(r, files[i]);
            }
            mcp_puts(r, "],\"direction\":");
            mcp_put_json_str(r, dir);
            mcp_puts(r, ",\"steps_per_shot\":");
            mcp_put_i32(r, steps);
            mcp_puts(r, ",\"shutter_before\":");
            if (have_before) mcp_put_i32(r, shutter_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"shutter_after\":");
            if (have_after) mcp_put_i32(r, shutter_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"exposures_confirmed\":");
            if (confirmed < 0) mcp_puts(r, "null"); else mcp_put_i32(r, confirmed);
            if (confirmed >= 0 && confirmed < shot)
                mcp_puts(r, ",\"reason\":\"the shutter count confirmed fewer files than were saved\"");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
    }
    if (strcmp(name, "shutter_control") == 0) {
        int sw1 = 0, sw2 = 0;
        int32_t hold = 0;
        if (json_get_bool(args, "sw1", &sw1, 0, 0, err) < 0) return -1;
        if (json_get_bool(args, "sw2", &sw2, 0, 0, err) < 0) return -1;
        if (json_get_i32(args, "hold_ms", &hold, 0, err) < 0) return -1;
        if (hold < 0 || hold > 5000) {
            mcp_err_set(err, "OUT_OF_RANGE", "hold_ms must be 0..5000", 0, "not_applied");
            return -1;
        }
        if (plat_shutter_lines(sw1, sw2, (int)hold) < 0) {
            mcp_err_set(err, "IO_ERROR", "shutter lines were not accepted", 1, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"sw1\":");
        mcp_puts(r, sw1 ? "true" : "false");
        mcp_puts(r, ",\"sw2\":");
        mcp_puts(r, sw2 ? "true" : "false");
        mcp_puts(r, ",\"hold_ms\":");
        mcp_put_i32(r, hold);
        mcp_puts(r, ",\"file\":null,\"reason\":\"direct shutter lines do not report a saved path\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "mirror_control") == 0 || strcmp(name, "lens_stabilizer_set") == 0) {
        const char *why = mcp_common_unavailable(name);
        mcp_err_set(err, "UNSUPPORTED", why && why[0] ? why : "not available", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown capture tool", 0, "not_applied");
    return -1;
}
