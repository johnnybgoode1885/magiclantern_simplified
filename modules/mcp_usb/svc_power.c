#include "mcp_priv.h"

int mcp_svc_power(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "power_status") == 0) {
        int bars = 0, pct = 0;
        mcp_expire_keepawake();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"battery_bars\":");
        if (plat_battery_bars(&bars) == 0) mcp_put_i32(r, bars); else mcp_puts(r, "null");
        mcp_puts(r, ",\"battery_percent\":");
        if (plat_battery_percent(&pct) == 0) mcp_put_i32(r, pct); else mcp_puts(r, "null");
        mcp_puts(r, ",\"keepawake\":");
        mcp_puts(r, mcp_keepawake_id[0] ? "true" : "false");
        mcp_puts(r, ",\"external_power\":null,\"display\":");
        {
            int disp = plat_display_observed();
            if (disp < 0) mcp_puts(r, "null");
            else mcp_puts(r, disp ? "true" : "false");
        }
        mcp_puts(r, ",\"sleep\":null,\"sleep_reason\":\"sleep state is not observed\",\"autosleep_s\":");
        {
            int sec = 0;
            if (plat_autosleep_timeout(&sec) == 0) mcp_put_i32(r, sec);
            else mcp_puts(r, "null");
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_keepawake") == 0) {
        int32_t dur = 0;
        if (json_get_i32(args, "duration_s", &dur, 1, err) < 0) return -1;
        if (dur < 1 || dur > 900) {
            mcp_err_set(err, "OUT_OF_RANGE", "keep-awake duration must be 1..900 seconds", 0, "not_applied");
            return -1;
        }
        {
            int64_t until = (int64_t)plat_now_ms() + (int64_t)dur * 1000;
            if (until > 2147483647LL) {
                mcp_err_set(err, "OUT_OF_RANGE", "keep-awake end does not fit the camera clock", 0, "not_applied");
                return -1;
            }
            if (plat_powersave(1) < 0) {
                mcp_err_set(err, "IO_ERROR", "keep-awake was not accepted", 1, "not_applied");
                return -1;
            }
            mcp_keepawake_until = (int)until;
        }
        mcp_id_from_u32(mcp_keepawake_id, "awk-", mcp_alloc_id(), 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"lease_id\":");
        mcp_put_json_str(r, mcp_keepawake_id);
        mcp_puts(r, ",\"duration_s\":");
        mcp_put_i32(r, dur);
        mcp_puts(r, ",\"effective\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_keepawake_release") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "lease_id", id, sizeof(id), 1, err) < 0) return -1;
        if (!mcp_keepawake_id[0] || strcmp(id, mcp_keepawake_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "keep-awake lease not found", 0, "not_applied");
            return -1;
        }
        plat_powersave(0);
        mcp_keepawake_until = 0;
        mcp_keepawake_id[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"released\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_autosleep_get") == 0) {
        int sec = 0;
        mcp_write_ok_prefix(r);
        if (plat_autosleep_timeout(&sec) < 0) {
            mcp_puts(r, "{\"enabled\":null,\"timeout_s\":null,\"reason\":\"auto power-off time is not observed\"}");
        } else {
            mcp_puts(r, "{\"enabled\":");
            mcp_puts(r, sec ? "true" : "false");
            mcp_puts(r, ",\"timeout_s\":");
            mcp_put_i32(r, sec);
            mcp_puts(r, ",\"persistence\":\"canon-property\",\"reason\":\"timeout is the observed auto power-off property; changing it is not implemented\"}");
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_autosleep_set") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "autosleep setter is not validated", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "power_display_set") == 0) {
        int enabled = 1;
        int observed;
        if (json_get_bool(args, "enabled", &enabled, 1, 1, err) < 0) return -1;
        if (plat_display_set(enabled) < 0) {
            mcp_err_set(err, "IO_ERROR", "display control was not accepted", 1, "not_applied");
            return -1;
        }
        observed = plat_display_observed();
        if ((enabled && !observed) || (!enabled && observed)) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "display state did not match the requested value", 1, "unknown");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"enabled\":");
        mcp_puts(r, observed ? "true" : "false");
        mcp_puts(r, ",\"lv_impact\":\"none-claimed\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_standby") == 0) {
        mcp_err_set(err, "UNSUPPORTED",
                    "no verified power standby primitive; PauseLiveView is not standby",
                    0, "not_applied");
        return -1;
    }
    if (strcmp(name, "power_wake") == 0) {
        mcp_err_set(err, "UNSUPPORTED",
                    "no verified power wake primitive; ResumeLiveView is not wake-from-standby",
                    0, "not_applied");
        return -1;
    }
    if (strcmp(name, "camera_restart") == 0) {
        char work[24];
        int rc;
        work[0] = 0;
        if (json_get_str(args, "active_work", work, sizeof(work), 0, err) < 0) return -1;
        if (mcp_video_start_pending) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording start is pending", 1, "not_applied");
            return -1;
        }
        if (!work[0]) strcpy(work, "refuse");
        if (strcmp(work, "stop_and_finalize") == 0) {
            int needed_clip = plat_is_recording() || mcp_recording_owned ||
                              mcp_video_pending_clip[0] || mcp_video_stop_unknown;
            if (plat_is_recording()) {
                if (plat_video_stop() < 0 || plat_is_recording()) {
                    mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording did not stop before restart", 1, "not_applied");
                    return -1;
                }
            }
            if (needed_clip) {
                char clip[80];
                char native[96];
                char dest[8];
                uint32_t bytes = 0, mt = 0, at = 0;
                int isdir = 0;
                int have = 0;
                mcp_err path_err;
                clip[0] = 0;
                plat_last_clip(clip, (int)sizeof(clip));
                if (clip[0] != '/' && mcp_video_pending_clip[0] == '/')
                    strncpy(clip, mcp_video_pending_clip, sizeof(clip) - 1);
                dest[0] = 0;
                if (plat_setting_get("file_destination", dest, (int)sizeof(dest)) < 0 || !dest[0]) {
                    dest[0] = 's'; dest[1] = 'd'; dest[2] = 0;
                }
                memset(&path_err, 0, sizeof(path_err));
                if (clip[0] == '/' &&
                    mcp_path_to_native(movie_split_clip(clip) ? "cf" : dest, clip, native, (int)sizeof(native), &path_err) == 0 &&
                    plat_fs_stat(native, &isdir, &bytes, &mt, &at) == 0 && !isdir && bytes > 0)
                    have = 1;
                if (!have) {
                    mcp_video_stop_unknown = 1;
                    mcp_lease_finalize_only = 1;
                    mcp_touch_lease();
                    mcp_err_set(err, "OUTCOME_UNKNOWN",
                                "recording stopped but no clip is on the card; refuse restart",
                                0, "unknown");
                    return -1;
                }
            }
            mcp_recording_owned = 0;
            mcp_video_pending_clip[0] = 0;
            mcp_video_stop_unknown = 0;
            mcp_lease_finalize_only = 0;
            mcp_release_owned();
            mcp_stage_gc();
            mcp_apply_deferred_expired_lock();
        } else if (plat_is_recording() || mcp_capture_busy) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "active capture/recording; pass stop_and_finalize or finish work", 0, "not_applied");
            return -1;
        }
        rc = plat_restart();
        if (rc == -2) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is still active", 0, "not_applied");
            return -1;
        }
        if (rc < 0) {
            mcp_err_set(err, "PHYSICAL_ACTION_REQUIRED", "PROP_REBOOT request was not accepted; power-cycle the camera", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"accepted\":true,\"state\":\"restarting\",\"usb\":\"expect_disconnect\",\"primitive\":\"ml_5d4_recovery_request\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_shutdown") == 0) {
        mcp_err_set(err, "PHYSICAL_ACTION_REQUIRED", "no validated software shutdown primitive; power-cycle the camera", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown power tool", 0, "not_applied");
    return -1;
}
