#include "mcp_priv.h"

int mcp_svc_ml_config(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "ml_settings_list") == 0) {
        int i, n = plat_ml_setting_count();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"settings\":[");
        for (i = 0; i < n && i < 32; i++) {
            char key[48];
            int value = 0, defv = 0;
            plat_ml_setting_desc(i, key, sizeof(key), &value, &defv);
            if (i) mcp_putc(r, ',');
            mcp_puts(r, "{\"key\":");
            mcp_put_json_str(r, key);
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, value);
            mcp_puts(r, ",\"default\":");
            mcp_put_i32(r, defv);
            mcp_puts(r, ",\"persist\":false}");
        }
        mcp_puts(r, "],\"next_cursor\":null}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_get") == 0) {
        const jfield *keys = json_get(args, "keys");
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"values\":[");
        if (keys && keys->type == JV_ARR) {
            const char *p = keys->raw;
            int n = keys->rawlen, i = 0, first = 1;
            while (i < n) {
                if (p[i] == '"') {
                    char key[48];
                    int k = 0, value = 0;
                    i++;
                    while (i < n && p[i] != '"' && k + 1 < (int)sizeof(key)) key[k++] = p[i++];
                    if (i < n && p[i] != '"') {
                        mcp_err_set(err, "INVALID_ARGUMENT", "setting key does not fit", 0, "not_applied");
                        return -1;
                    }
                    if (k == 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "setting key is empty", 0, "not_applied");
                        return -1;
                    }
                    key[k] = 0;
                    if (i < n && p[i] == '"') i++;
                    if (!first) mcp_putc(r, ',');
                    first = 0;
                    mcp_puts(r, "{\"key\":");
                    mcp_put_json_str(r, key);
                    if (plat_ml_setting_get(key, &value) < 0) mcp_puts(r, ",\"value\":null}");
                    else {
                        mcp_puts(r, ",\"value\":");
                        mcp_put_i32(r, value);
                        mcp_putc(r, '}');
                    }
                    continue;
                }
                i++;
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_set") == 0) {
        char key[48];
        int32_t value = 0;
        int persist = 0, actual = 0;
        if (json_get_str(args, "key", key, sizeof(key), 1, err) < 0) return -1;
        if (json_get_i32(args, "value", &value, 1, err) < 0) return -1;
        json_get_bool(args, "persist", &persist, 0, 0, err);
        if (plat_ml_setting_set(key, value) < 0) {
            mcp_err_set(err, "UNSUPPORTED", "unknown or unsettable ML setting", 0, "not_applied");
            return -1;
        }
        plat_ml_setting_get(key, &actual);
        if (actual != value) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "ML setting readback does not match the requested value", 0, "unknown");
            return -1;
        }
        if (persist && plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed", 0, "unknown");
            return -1;
        }
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"key\":");
        mcp_put_json_str(r, key);
        mcp_puts(r, ",\"value\":");
        mcp_put_i32(r, actual);
        mcp_puts(r, ",\"dirty\":");
        mcp_puts(r, persist ? "false" : "true");
        mcp_puts(r, strcmp(key, "module.autoload") == 0 ? ",\"restart_required\":true}" : ",\"restart_required\":false}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_set_many") == 0) {
        int dry = 0, persist = 0;
        const jfield *changes = json_get(args, "changes");
        char report[700];
        mcp_out rep;
        int failed = 0, rolled = 0, rollback_ok = 1, stop = 0, first = 1, applied = 0;
        char failed_key[48];
        char prev_key[16][48];
        int prev_val[16];
        int prev_n = 0;
        failed_key[0] = 0;
        json_get_bool(args, "dry_run", &dry, 0, 0, err);
        json_get_bool(args, "persist", &persist, 0, 0, err);
        mcp_out_init(&rep, report, (int)sizeof(report));
        mcp_puts(&rep, "{\"outcomes\":[");
        if (changes && changes->type == JV_ARR) {
            const char *p = changes->raw;
            int n = changes->rawlen, i = 0;
            while (i < n) {
                if (p[i] == '{') {
                    char key[48] = {0};
                    int value = 0, actual = 0, previous = 0, j = i, depth = 0, start = i;
                    int saw_value = 0, fit = 1;
                    do {
                        if (p[j] == '{') depth++;
                        else if (p[j] == '}') depth--;
                        j++;
                    } while (j < n && depth > 0);
                    {
                        const char *k = strstr(p + start, "\"key\"");
                        const char *v = strstr(p + start, "\"value\"");
                        if (k && k < p + j) {
                            k = strchr(k + 5, '"');
                            if (k) {
                                int c = 0;
                                k++;
                                while (*k && *k != '"' && c + 1 < (int)sizeof(key)) key[c++] = *k++;
                                if (*k && *k != '"') fit = 0;
                                key[c] = 0;
                            }
                        }
                        if (!v || v >= p + j) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch value is required", 0, "not_applied");
                            return -1;
                        }
                        v += 7;
                        while (*v && (*v == ':' || *v == ' ')) v++;
                        {
                            char num[16];
                            int ni = 0;
                            if (*v == '-') num[ni++] = *v++;
                            while (*v >= '0' && *v <= '9' && ni + 1 < (int)sizeof(num)) num[ni++] = *v++;
                            num[ni] = 0;
                            if (*v >= '0' && *v <= '9') saw_value = 0;
                            else {
                                int32_t parsed = 0;
                                saw_value = mcp_parse_i32(num, &parsed) == 0;
                                if (saw_value) value = parsed;
                            }
                        }
                    }
                    if (!fit || !saw_value || !key[0]) {
                        int rbi;
                        for (rbi = 0; rbi < prev_n; rbi++) plat_ml_setting_set(prev_key[rbi], prev_val[rbi]);
                        mcp_err_set(err, "INVALID_ARGUMENT", !fit ? "setting key does not fit" : "batch value must be an integer", 0, "not_applied");
                        return -1;
                    }
                    if (!first) mcp_putc(&rep, ',');
                    first = 0;
                    mcp_puts(&rep, "{\"key\":");
                    mcp_put_json_str(&rep, key);
                    if (dry || stop) {
                        mcp_puts(&rep, stop ? ",\"status\":\"skipped\"}" : ",\"status\":\"planned\"}");
                    } else if (plat_ml_setting_get(key, &previous) < 0) {
                        int rbi;
                        failed = 1;
                        strncpy(failed_key, key, sizeof(failed_key) - 1);
                        mcp_puts(&rep, ",\"status\":\"failed\"}");
                        if (prev_n) {
                            rolled = 1;
                            for (rbi = 0; rbi < prev_n; rbi++) {
                                int back = 0;
                                if (plat_ml_setting_set(prev_key[rbi], prev_val[rbi]) < 0 ||
                                    plat_ml_setting_get(prev_key[rbi], &back) < 0 ||
                                    back != prev_val[rbi]) rollback_ok = 0;
                            }
                        }
                        stop = 1;
                    } else {
                        if (prev_n < 16) {
                            strncpy(prev_key[prev_n], key, sizeof(prev_key[0]) - 1);
                            prev_key[prev_n][sizeof(prev_key[0]) - 1] = 0;
                            prev_val[prev_n] = previous;
                            prev_n++;
                        } else rollback_ok = 0;
                        if (plat_ml_setting_set(key, value) < 0 ||
                            plat_ml_setting_get(key, &actual) < 0 || actual != value) {
                            failed = 1;
                            strncpy(failed_key, key, sizeof(failed_key) - 1);
                            mcp_puts(&rep, ",\"status\":\"failed\"}");
                            rolled = 1;
                            {
                                int rbi;
                                for (rbi = 0; rbi < prev_n; rbi++) {
                                    int back = 0;
                                    if (plat_ml_setting_set(prev_key[rbi], prev_val[rbi]) < 0 ||
                                        plat_ml_setting_get(prev_key[rbi], &back) < 0 ||
                                        back != prev_val[rbi]) rollback_ok = 0;
                                }
                            }
                            stop = 1;
                        } else {
                            applied++;
                            mcp_puts(&rep, ",\"status\":\"applied\",\"value\":");
                            mcp_put_i32(&rep, actual);
                            mcp_putc(&rep, '}');
                        }
                    }
                    i = j;
                    continue;
                }
                i++;
            }
        }
        mcp_puts(&rep, "],\"partial\":");
        mcp_puts(&rep, failed ? "true" : "false");
        mcp_puts(&rep, ",\"rolled_back\":");
        mcp_puts(&rep, rolled && rollback_ok ? "true" : "false");
        mcp_putc(&rep, '}');
        if (rep.err) {
            mcp_err_set(err, "INTERNAL", "ML batch report exceeded its buffer", 0, "unknown");
            return -1;
        }
        if (!dry && failed) {
            mcp_err_set(err, applied ? "PARTIAL" : "UNSUPPORTED",
                        failed_key[0] ? "ML batch change failed" : "one or more ML setting changes failed",
                        0, rolled && rollback_ok ? "not_applied" : "unknown");
            {
                mcp_out d;
                mcp_out_init(&d, err->details, (int)sizeof(err->details));
                mcp_puts(&d, "{\"failed_key\":");
                mcp_put_json_str(&d, failed_key);
                mcp_puts(&d, ",\"rolled_back\":");
                mcp_puts(&d, rolled && rollback_ok ? "true" : "false");
                mcp_puts(&d, ",\"report\":");
                mcp_puts(&d, report);
                mcp_putc(&d, '}');
                if (d.err) err->details[0] = 0;
            }
            return -1;
        }
        if (!dry && persist && plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed after the batch was applied", 0, "unknown");
            return -1;
        }
        if (!dry) mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, report);
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_reset") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "ML setting reset is limited to known defaults after validation", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ml_settings_save") == 0) {
        char job[MCP_ID_MAX];
        if (plat_is_recording() || mcp_capture_busy) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "config save refused while recording or capture is active", 0, "not_applied");
            return -1;
        }
        if (plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed", 0, "unknown");
            return -1;
        }
        if (mcp_job_create("succeeded", "saved", job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"durable\":false,\"reason\":\"save return is not a media durability proof\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_load") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "safe live reload of ML configuration is not proven", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ml_settings_export") == 0) {
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"schema\":1,\"build\":");
        mcp_put_json_str(r, mcp_boot_id);
        mcp_puts(r, ",\"settings\":[");
        {
            int i, n = plat_ml_setting_count();
            for (i = 0; i < n && i < 32; i++) {
                char key[48];
                int value = 0, defv = 0;
                plat_ml_setting_desc(i, key, sizeof(key), &value, &defv);
                if (i) mcp_putc(r, ',');
                mcp_puts(r, "{\"key\":");
                mcp_put_json_str(r, key);
                mcp_puts(r, ",\"value\":");
                mcp_put_i32(r, value);
                mcp_putc(r, '}');
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_import") == 0) {
        int dry = 1;
        json_get_bool(args, "dry_run", &dry, 0, 1, err);
        if (!plat_is_fake()) {
            mcp_err_set(err, "UNSUPPORTED", "ML settings import requires host artifact validation", 0, "not_applied");
            return -1;
        }
        if (!dry) {
            mcp_err_set(err, "UNSUPPORTED", "ML settings import apply is not validated", 0, "not_applied");
            return -1;
        }
        {
            char artifact[65];
            if (json_get_str(args, "artifact_id", artifact, sizeof(artifact), 1, err) < 0) return -1;
            if (!artifact[0]) {
                mcp_err_set(err, "NOT_FOUND", "import artifact is required", 0, "not_applied");
                return -1;
            }
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"dry_run\":true,\"plan\":[],\"applied\":false,\"reason\":\"import artifact is host-owned; camera plan is empty until apply is validated\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown ML settings tool", 0, "not_applied");
    return -1;
}
