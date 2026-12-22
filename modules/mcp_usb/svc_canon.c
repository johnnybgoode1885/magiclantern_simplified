#include "mcp_priv.h"

static int parse_value_text(const jobject *args, const char *key, char *out, int cap, mcp_err *err)
{
    const jfield *f = json_get(args, key);
    if (!f) {
        mcp_err_set(err, "INVALID_ARGUMENT", "missing value", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_STR) {
        if (json_get_str(args, key, out, cap, 1, err) < 0) return -1;
        return 0;
    }
    if (f->type == JV_INT) {
        mcp_out o;
        if (f->i < -2147483648LL || f->i > 2147483647LL) {
            mcp_err_set(err, "OUT_OF_RANGE", "setting value does not fit in 32 bits", 0, "not_applied");
            return -1;
        }
        mcp_out_init(&o, out, cap);
        mcp_put_i32(&o, (int32_t)f->i);
        return 0;
    }
    mcp_err_set(err, "INVALID_ARGUMENT", "value must be string or integer", 0, "not_applied");
    return -1;
}

static int setting_writable(const char *key)
{
    int i, n = plat_setting_count();
    for (i = 0; i < n; i++) {
        char k[40], g[16], t[16];
        int w = 0;
        if (plat_setting_desc(i, k, (int)sizeof(k), g, (int)sizeof(g), t, (int)sizeof(t), &w) < 0) continue;
        if (strcmp(k, key) == 0) return w ? 1 : 0;
    }
    return -1;
}

int mcp_svc_canon(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "canon_settings_list") == 0) {
        int i, n = plat_setting_count();
        int32_t limit = 32;
        char cursor[32], group[32];
        int start = 0, emitted = 0, next = -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_str(args, "group", group, sizeof(group), 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)n, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (limit <= 0 || limit > 32) limit = 32;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"settings\":[");
        for (i = 0; i < n; i++) {
            char key[32], g[16], type[16];
            int writable = 0;
            plat_setting_desc(i, key, sizeof(key), g, sizeof(g), type, sizeof(type), &writable);
            if (group[0] && strcmp(group, g) != 0) continue;
            if (i < start) continue;
            if (emitted >= limit) { next = i; break; }
            if (emitted) mcp_putc(r, ',');
            mcp_puts(r, "{\"key\":");
            mcp_put_json_str(r, key);
            mcp_puts(r, ",\"group\":");
            mcp_put_json_str(r, g);
            mcp_puts(r, ",\"type\":");
            mcp_put_json_str(r, type);
            mcp_puts(r, ",\"writable\":");
            mcp_puts(r, writable ? "true" : "false");
            mcp_puts(r, ",\"unit\":");
            if (strcmp(key, "iso") == 0) mcp_puts(r, "\"raw_iso\"");
            else if (strcmp(key, "aperture") == 0) mcp_puts(r, "\"raw_aperture\"");
            else if (strcmp(key, "shutter") == 0) mcp_puts(r, "\"raw_shutter\"");
            else if (strcmp(key, "wb_kelvin") == 0) mcp_puts(r, "\"kelvin\"");
            else if (strcmp(key, "exposure_compensation") == 0) mcp_puts(r, "\"raw_ae\"");
            else if (strcmp(key, "wb_mode") == 0) mcp_puts(r, "\"mode\"");
            else if (strcmp(key, "image_quality") == 0) mcp_puts(r, "\"quality\"");
            else if (strcmp(key, "movie_audio") == 0) mcp_puts(r, "\"state\"");
            else if (strcmp(key, "file_destination") == 0) mcp_puts(r, "\"volume\"");
            else if (strcmp(key, "exposure_simulation") == 0) mcp_puts(r, "\"raw\"");
            else if (strcmp(key, "clock") == 0) mcp_puts(r, "\"local-rtc\"");
            else if (strcmp(key, "wb_shift_gm") == 0 || strcmp(key, "wb_shift_ba") == 0) mcp_puts(r, "\"step\"");
            else if (strcmp(key, "movie_format") == 0) mcp_puts(r, "\"format\"");
            else mcp_puts(r, "null");
            mcp_puts(r, ",\"persistence\":");
            mcp_puts(r, strcmp(key, "movie_format") == 0 ? "\"canon-property\"" : "\"runtime\"");
            mcp_puts(r, ",\"availability\":\"experimental\",\"backend\":\"ml\"}");
            emitted++;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (next >= 0) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, next);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "canon_settings_get") == 0) {
        const jfield *keys = json_get(args, "keys");
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"values\":[");
        if (keys && keys->type == JV_ARR) {
            /* Parse a bounded array of strings from raw JSON. */
            const char *p = keys->raw;
            int n = keys->rawlen, i = 0, first = 1;
            while (i < n) {
                if (p[i] == '"') {
                    char key[32];
                    int k = 0;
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
                    {
                        char val[48];
                        if (!first) mcp_putc(r, ',');
                        first = 0;
                        mcp_puts(r, "{\"key\":");
                        mcp_put_json_str(r, key);
                        if (plat_setting_get(key, val, sizeof(val)) < 0) {
                            mcp_puts(r, ",\"value\":null,\"reason\":\"unsupported\"}");
                        } else {
                            mcp_puts(r, ",\"value\":");
                            mcp_put_json_str(r, val);
                            mcp_putc(r, '}');
                        }
                    }
                    continue;
                }
                i++;
            }
        }
        mcp_puts(r, "],\"revision\":");
        mcp_put_i32(r, mcp_state_revision);
        mcp_puts(r, ",\"observed_ms\":");
        mcp_put_i32(r, plat_now_ms());
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "canon_settings_set") == 0) {
        char key[32], value[48], observed[48];
        if (json_get_str(args, "key", key, sizeof(key), 1, err) < 0) return -1;
        if (parse_value_text(args, "value", value, sizeof(value), err) < 0) return -1;
        {
            int rc = plat_setting_set(key, value);
            if (rc == MCP_SETTING_UNKNOWN) {
                mcp_err_set(err, "OUTCOME_UNKNOWN", "camera did not confirm the setting change", 0, "unknown");
                return -1;
            }
            if (rc == MCP_SETTING_BUSY) {
                mcp_err_set(err, "BUSY", "an earlier change of this setting is still undelivered", 1, "not_applied");
                return -1;
            }
            if (rc < 0) {
                mcp_err_set(err, "UNSUPPORTED", "setting cannot be changed through a validated setter", 0, "not_applied");
                return -1;
            }
        }
        if (plat_setting_get(key, observed, sizeof(observed)) < 0) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "setting write lacked readback", 0, "unknown");
            return -1;
        }
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"key\":");
        mcp_put_json_str(r, key);
        mcp_puts(r, ",\"requested\":");
        mcp_put_json_str(r, value);
        mcp_puts(r, ",\"observed\":");
        mcp_put_json_str(r, observed);
        if (strcmp(value, observed) != 0) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "setting readback did not match the request", 0, "unknown");
            return -1;
        }
        mcp_puts(r, ",\"confirmation\":\"confirmed\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "canon_settings_set_many") == 0) {
        int dry = 0;
        char policy[24];
        const jfield *changes = json_get(args, "changes");
        if (json_get_bool(args, "dry_run", &dry, 0, 0, err) < 0) return -1;
        if (json_get_str(args, "policy", policy, sizeof(policy), 0, err) < 0) return -1;
        if (changes && changes->type == JV_ARR) {
            const char *p = changes->raw;
            int n = changes->rawlen, i = 0;
            while (i < n) {
                if (p[i] == '{') {
                    char key[32] = {0};
                    int j = i, depth = 0, start = i, in_str = 0, fi;
                    jobject change;
                    mcp_err perr;
                    for (; j < n; j++) {
                        char c = p[j];
                        if (in_str) {
                            if (c == '\\' && j + 1 < n) { j++; continue; }
                            if (c == '"') in_str = 0;
                            continue;
                        }
                        if (c == '"') { in_str = 1; continue; }
                        if (c == '{') depth++;
                        else if (c == '}') {
                            depth--;
                            if (depth == 0) { j++; break; }
                        }
                    }
                    if (depth != 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change object is truncated", 0, "not_applied");
                        return -1;
                    }
                    memset(&perr, 0, sizeof(perr));
                    if (json_parse_object(p + start, j - start, &change, &perr) < 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change is not a valid object", 0, "not_applied");
                        return -1;
                    }
                    for (fi = 0; fi < change.n; fi++) {
                        if (strcmp(change.f[fi].key, "key") != 0 && strcmp(change.f[fi].key, "value") != 0) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "unknown batch change field", 0, "not_applied");
                            return -1;
                        }
                    }
                    {
                        const jfield *kf = json_get(&change, "key");
                        if (!kf || kf->type != JV_STR) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch key is required", 0, "not_applied");
                            return -1;
                        }
                        if (kf->slen >= (int)sizeof(key)) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "setting key does not fit", 0, "not_applied");
                            return -1;
                        }
                    }
                    if (json_get_str(&change, "key", key, sizeof(key), 1, err) < 0) return -1;
                    {
                        char scratch[48];
                        if (setting_writable(key) != 1 || plat_setting_get(key, scratch, (int)sizeof(scratch)) < 0) {
                            mcp_err_set(err, "UNSUPPORTED", "batch contains an unsupported setting", 0, "not_applied");
                            return -1;
                        }
                    }
                    i = j;
                    continue;
                }
                i++;
            }
        }
        {
        char outcomes[700];
        char report[960];
        mcp_out oc;
        mcp_out rep;
        int failed = 0;
        int rolled = 0;
        int rollback_ok = 1;
        int unknown = 0;
        int busy = 0;
        int touched = 0;
        int refused = 0;
        int stop = 0;
        int first = 1;
        char failed_key[32];
        failed_key[0] = 0;
        mcp_out_init(&oc, outcomes, (int)sizeof(outcomes));
        mcp_puts(&oc, "[");
        if (changes && changes->type == JV_ARR) {
            const char *p = changes->raw;
            int n = changes->rawlen, i = 0;
            char prev_key[16][32];
            char prev_val[16][48];
            int prev_n = 0;
            while (i < n) {
                if (p[i] == '{') {
                    char key[32] = {0};
                    char value[48] = {0};
                    char observed[48];
                    int j = i, depth = 0, in_str = 0, fi;
                    int start = i;
                    jobject change;
                    mcp_err perr;
                    for (; j < n; j++) {
                        char c = p[j];
                        if (in_str) {
                            if (c == '\\' && j + 1 < n) { j++; continue; }
                            if (c == '"') in_str = 0;
                            continue;
                        }
                        if (c == '"') { in_str = 1; continue; }
                        if (c == '{') depth++;
                        else if (c == '}') {
                            depth--;
                            if (depth == 0) { j++; break; }
                        }
                    }
                    if (depth != 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change object is truncated", 0, "not_applied");
                        return -1;
                    }
                    memset(&perr, 0, sizeof(perr));
                    if (json_parse_object(p + start, j - start, &change, &perr) < 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change is not a valid object", 0, "not_applied");
                        return -1;
                    }
                    for (fi = 0; fi < change.n; fi++) {
                        if (strcmp(change.f[fi].key, "key") != 0 && strcmp(change.f[fi].key, "value") != 0) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "unknown batch change field", 0, "not_applied");
                            return -1;
                        }
                    }
                    {
                        const jfield *kf = json_get(&change, "key");
                        if (!kf || kf->type != JV_STR) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch key is required", 0, "not_applied");
                            return -1;
                        }
                        if (kf->slen >= (int)sizeof(key)) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "setting key does not fit", 0, "not_applied");
                            return -1;
                        }
                    }
                    if (json_get_str(&change, "key", key, sizeof(key), 1, err) < 0) return -1;
                    {
                        const jfield *vf = json_get(&change, "value");
                        if (!vf) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch value is required", 0, "not_applied");
                            return -1;
                        }
                        if (vf->type == JV_STR) {
                            if (json_get_str(&change, "value", value, sizeof(value), 1, err) < 0) return -1;
                        } else if (vf->type == JV_INT) {
                            mcp_out vo;
                            if (vf->i < -2147483648LL || vf->i > 2147483647LL) {
                                mcp_err_set(err, "OUT_OF_RANGE", "setting value does not fit in 32 bits", 0, "not_applied");
                                return -1;
                            }
                            mcp_out_init(&vo, value, (int)sizeof(value));
                            mcp_put_i32(&vo, (int32_t)vf->i);
                            if (vo.err) {
                                mcp_err_set(err, "INVALID_ARGUMENT", "batch value does not fit", 0, "not_applied");
                                return -1;
                            }
                        } else {
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch value must be string or integer", 0, "not_applied");
                            return -1;
                        }
                    }
                    if (!first) mcp_putc(&oc, ',');
                    first = 0;
                    mcp_puts(&oc, "{\"key\":");
                    mcp_put_json_str(&oc, key);
                    if (dry || stop) {
                        mcp_puts(&oc, stop ? ",\"status\":\"skipped\"}" : ",\"status\":\"planned\"}");
                    } else if (!key[0] || plat_setting_get(key, observed, (int)sizeof(observed)) < 0) {
                        failed = 1;
                        refused = 1;
                        strncpy(failed_key, key, sizeof(failed_key) - 1);
                        mcp_puts(&oc, ",\"status\":\"unsupported\"}");
                        if (strcmp(policy, "rollback_on_failure") == 0 && prev_n) {
                            int rbi;
                            rolled = 1;
                            for (rbi = 0; rbi < prev_n; rbi++) {
                                char back[48];
                                if (plat_setting_set(prev_key[rbi], prev_val[rbi]) < 0 ||
                                    plat_setting_get(prev_key[rbi], back, (int)sizeof(back)) < 0 ||
                                    strcmp(back, prev_val[rbi]) != 0) rollback_ok = 0;
                            }
                        }
                        stop = 1;
                    } else {
                        int pushed = 0;
                        if (prev_n < 16) {
                            pushed = 1;
                            strncpy(prev_key[prev_n], key, 31);
                            prev_key[prev_n][31] = 0;
                            strncpy(prev_val[prev_n], observed, 47);
                            prev_val[prev_n][47] = 0;
                            prev_n++;
                        } else rollback_ok = 0;
                        int src = plat_setting_set(key, value);
                        if (src < 0 ||
                            plat_setting_get(key, observed, (int)sizeof(observed)) < 0 ||
                            strcmp(observed, value) != 0) {
                            failed = 1;
                            strncpy(failed_key, key, sizeof(failed_key) - 1);
                            if (src == MCP_SETTING_UNKNOWN) unknown = 1;
                            if (src == MCP_SETTING_BUSY) busy = 1;
                            /* A refused or busy write left this key unchanged. */
                            if (src == -1 || src == MCP_SETTING_BUSY) {
                                if (pushed) prev_n--;
                                if (src == -1) refused = 1;
                            } else touched = 1;
                            mcp_puts(&oc, src == MCP_SETTING_UNKNOWN ? ",\"status\":\"unknown\"}" :
                                          src == MCP_SETTING_BUSY ? ",\"status\":\"busy\"}" : ",\"status\":\"failed\"}");
                            if (strcmp(policy, "rollback_on_failure") == 0) {
                                int rbi;
                                rolled = 1;
                                for (rbi = 0; rbi < prev_n; rbi++) {
                                    char back[48];
                                    if (plat_setting_set(prev_key[rbi], prev_val[rbi]) < 0 ||
                                        plat_setting_get(prev_key[rbi], back, (int)sizeof(back)) < 0 ||
                                        strcmp(back, prev_val[rbi]) != 0) rollback_ok = 0;
                                }
                                stop = 1;
                            }
                        } else {
                            touched = 1;
                            mcp_puts(&oc, ",\"status\":\"applied\",\"observed\":");
                            mcp_put_json_str(&oc, observed);
                            mcp_putc(&oc, '}');
                        }
                    }
                    i = j;
                    continue;
                }
                i++;
            }
        }
        mcp_putc(&oc, ']');
        mcp_out_init(&rep, report, (int)sizeof(report));
        mcp_puts(&rep, "{\"dry_run\":");
        mcp_puts(&rep, dry ? "true" : "false");
        mcp_puts(&rep, ",\"rolled_back\":");
        mcp_puts(&rep, rolled && rollback_ok ? "true" : "false");
        mcp_puts(&rep, ",\"outcomes\":");
        mcp_puts(&rep, outcomes);
        mcp_putc(&rep, '}');
        if (oc.err || rep.err) {
            mcp_err_set(err, "INTERNAL", "batch report exceeded its buffer", 0, "unknown");
            return -1;
        }
        if (!dry && failed) {
            if (busy && !touched && !refused)
                mcp_err_set(err, "BUSY", "an earlier setting change is still in flight", 1, "not_applied");
            else
                mcp_err_set(err, "PARTIAL", failed_key[0] ? "batch change failed" : "one or more setting changes failed", 0,
                            !rollback_ok || unknown ? "unknown" : touched ? "partially_applied" : "not_applied");
            if (failed_key[0]) {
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
            if (!dry) mcp_bump_revision();
            return -1;
        }
        if (!dry) mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, report);
        mcp_write_ok_suffix(r);
        return 0;
        }
    }
    if (strcmp(name, "canon_settings_reset") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "factory-safe defaults are not validated for reset", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "camera_mode_get") == 0) {
        char pv[16], ex[16], sel[24];
        plat_mode_get(pv, sizeof(pv), ex, sizeof(ex), sel, sizeof(sel));
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"mode\":");
        mcp_put_json_str(r, pv);
        mcp_puts(r, ",\"exposure\":");
        mcp_put_json_str(r, ex);
        mcp_puts(r, ",\"selector\":");
        mcp_put_json_str(r, sel);
        mcp_puts(r, ",\"selector_reason\":");
        if (strcmp(sel, "unknown") == 0) mcp_put_json_str(r, "physical selector is not observed");
        else mcp_puts(r, "null");
        mcp_puts(r, ",\"remote_override\":null}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "camera_mode_set") == 0) {
        char mode[16], job[MCP_ID_MAX], pv[16], ex[16], sel[24];
        if (json_get_str(args, "mode", mode, sizeof(mode), 1, err) < 0) return -1;
        if (plat_mode_set(mode) < 0) {
            plat_mode_get(pv, sizeof(pv), ex, sizeof(ex), sel, sizeof(sel));
            if (!plat_is_fake()) {
                mcp_err_set(err, "PHYSICAL_ACTION_REQUIRED", "photo/video selector must be changed locally", 0, "not_applied");
                return -1;
            }
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "mode change rejected", 0, "not_applied");
            return -1;
        }
        plat_mode_get(pv, sizeof(pv), ex, sizeof(ex), sel, sizeof(sel));
        if (mcp_job_create("succeeded", pv, job) < 0) job[0] = 0;
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"requested\":");
        mcp_put_json_str(r, mode);
        mcp_puts(r, ",\"effective\":");
        mcp_put_json_str(r, pv);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "camera_exposure_mode_set") == 0) {
        char mode[8], job[MCP_ID_MAX], pv[16], ex[16], sel[24];
        if (json_get_str(args, "mode", mode, sizeof(mode), 1, err) < 0) return -1;
        if (plat_exposure_set(mode) < 0) {
            mcp_err_set(err, "UNSUPPORTED", "exposure mode setter is not validated", 0, "not_applied");
            return -1;
        }
        plat_mode_get(pv, sizeof(pv), ex, sizeof(ex), sel, sizeof(sel));
        if (strcmp(ex, mode) != 0) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "exposure mode did not change to the requested value", 0, "unknown");
            return -1;
        }
        if (mcp_job_create("succeeded", ex, job) < 0) job[0] = 0;
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"actual\":");
        mcp_put_json_str(r, ex);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown Canon tool", 0, "not_applied");
    return -1;
}
