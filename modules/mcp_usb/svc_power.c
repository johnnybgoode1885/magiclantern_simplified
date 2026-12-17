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
        if (json_get_bool(args, "enabled", &enabled, 1, 1, err) < 0) return -1;
        if (plat_display_set(enabled) < 0) {
            mcp_err_set(err, "IO_ERROR", "display control was not accepted", 1, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"enabled\":");
        mcp_puts(r, enabled ? "true" : "false");
        mcp_puts(r, ",\"lv_impact\":\"none-claimed\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_standby") == 0) {
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording is active", 0, "not_applied");
            return -1;
        }
        if (plat_standby() < 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "Live View is not active to pause", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"state\":\"standby\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_wake") == 0) {
        if (plat_wake() < 0) {
            mcp_err_set(err, "IO_ERROR", "Live View resume was not accepted", 1, "unknown");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"state\":\"awake\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "power_shutdown") == 0 || strcmp(name, "camera_restart") == 0) {
        mcp_err_set(err, "PHYSICAL_ACTION_REQUIRED", "no validated software restart or shutdown primitive; power-cycle the camera", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown power tool", 0, "not_applied");
    return -1;
}
