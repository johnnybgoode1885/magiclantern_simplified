#include "mcp_priv.h"

static const char *schema_token(unsigned char c)
{
    return (c && c < 32 && c < mcp_schema_token_count) ? mcp_schema_tokens[c] : NULL;
}

int mcp_schema_expand(const char *src, char *dst, int cap)
{
    int n = 0;
    if (!src || !dst || cap <= 0) return -1;
    for (; *src; src++) {
        const char *frag = schema_token((unsigned char)*src);
        int len = frag ? (int)strlen(frag) : 1;
        if (n + len >= cap) {
            dst[0] = 0;
            return -1;
        }
        if (frag) memcpy(dst + n, frag, (size_t)len);
        else dst[n] = *src;
        n += len;
    }
    dst[n] = 0;
    return n;
}

void mcp_put_schema(mcp_out *o, const char *src)
{
    for (; src && *src; src++) {
        const char *frag = schema_token((unsigned char)*src);
        if (frag) mcp_puts(o, frag);
        else mcp_putc(o, *src);
    }
}

static const struct mcp_tool_desc *find_tool(const char *name)
{
    int i;
    for (i = 0; i < mcp_tool_count; i++)
        if (strcmp(mcp_tools[i].name, name) == 0) return &mcp_tools[i];
    return NULL;
}

static int starts_with(const char *s, const char *p)
{
    return strncmp(s, p, strlen(p)) == 0;
}

int mcp_dispatch_tool(const char *name, const jobject *args, const char *raw_args, int raw_len,
                      mcp_out *result, mcp_err *err)
{
    const struct mcp_tool_desc *tool = find_tool(name);
    const char *why;
    (void)raw_args;
    (void)raw_len;
    if (!tool) {
        mcp_err_set(err, "NOT_FOUND", "unknown tool", 0, "not_applied");
        return -1;
    }
    why = plat_unavailable_reason(name);
    if (why && why[0] && !plat_is_fake()) {
        /* Still dispatch; handlers return explicit UNSUPPORTED where needed. */
    }
    if (strcmp(name, "camera_mode_get") == 0 || strcmp(name, "camera_mode_set") == 0 ||
        strcmp(name, "camera_exposure_mode_set") == 0)
        return mcp_svc_canon(name, args, result, err);
    if (strcmp(name, "camera_restart") == 0)
        return mcp_svc_power(name, args, result, err);
    if (starts_with(name, "camera_") || starts_with(name, "job_") ||
        strcmp(name, "events_poll") == 0 || strcmp(name, "device_lease_release") == 0)
        return mcp_svc_device(name, args, result, err);
    if (strcmp(name, "video_standby_end") == 0) {
        /* mcp_policy_check did it, or answered BUSY. */
        mcp_write_ok_prefix(result);
        mcp_puts(result, "{\"standby\":false}");
        mcp_write_ok_suffix(result);
        return 0;
    }
    if (starts_with(name, "ui_")) return mcp_svc_ui(name, args, result, err);
    if (starts_with(name, "fs_")) return mcp_svc_fs(name, args, result, err);
    if (starts_with(name, "canon_"))
        return mcp_svc_canon(name, args, result, err);
    if (starts_with(name, "photo_") || starts_with(name, "focus_") || starts_with(name, "video_") ||
        strcmp(name, "shutter_control") == 0 || strcmp(name, "mirror_control") == 0 ||
        strcmp(name, "lens_stabilizer_set") == 0)
        return mcp_svc_capture(name, args, result, err);
    if (starts_with(name, "liveview_") || strcmp(name, "raw_snapshot") == 0)
        return mcp_svc_liveview(name, args, result, err);
    if (starts_with(name, "ram_") || starts_with(name, "cpu_regs_") || starts_with(name, "sensor_regs_"))
        return mcp_svc_ram(name, args, result, err);
    if (strcmp(name, "sidechannel_info") == 0)
        return mcp_svc_diag(name, args, result, err);
    if (starts_with(name, "sensors_")) return mcp_svc_sensors(name, args, result, err);
    if (starts_with(name, "ml_settings_") || starts_with(name, "ml_menu_")) return mcp_svc_ml_config(name, args, result, err);
    if (starts_with(name, "ml_core_") || starts_with(name, "ml_module") || starts_with(name, "ml_update_") ||
        strcmp(name, "ml_probe_load") == 0)
        return mcp_svc_update(name, args, result, err);
    if (starts_with(name, "power_"))
        return mcp_svc_power(name, args, result, err);
    if (starts_with(name, "diag_") || starts_with(name, "artifact_"))
        return mcp_svc_diag(name, args, result, err);
    mcp_err_set(err, "UNSUPPORTED", "tool has no dispatcher", 0, "not_applied");
    return -1;
}

const struct mcp_tool_desc *mcp_find_tool(const char *name)
{
    return find_tool(name);
}
