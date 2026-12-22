#include "mcp_priv.h"

static void emit_sample(mcp_out *r, const char *id, int first)
{
    int bars = 0, pct = 0, temp = 0;
    if (!first) mcp_putc(r, ',');
    mcp_puts(r, "{\"id\":");
    mcp_put_json_str(r, id);
    mcp_puts(r, ",\"sample_ms\":");
    mcp_put_i32(r, plat_now_ms());
    if (strcmp(id, "battery_bars") == 0) {
        if (plat_battery_bars(&bars) == 0) {
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, bars);
            mcp_puts(r, ",\"unit\":\"bars\",\"quality\":\"measured\",\"source\":\"ml\",\"reason\":null}");
        } else {
            mcp_puts(r, ",\"value\":null,\"unit\":\"bars\",\"quality\":\"unknown\",\"source\":\"ml\",\"reason\":\"unavailable\"}");
        }
        return;
    }
    if (strcmp(id, "battery_percent") == 0) {
        if (plat_battery_percent(&pct) == 0) {
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, pct);
            mcp_puts(r, ",\"unit\":\"percent\",\"quality\":\"measured\",\"source\":\"ml\",\"reason\":null}");
        } else {
            mcp_puts(r, ",\"value\":null,\"unit\":\"percent\",\"quality\":\"unknown\",\"source\":\"ml\",\"reason\":\"percentage getter not exported\"}");
        }
        return;
    }
    if (strcmp(id, "efic_temp_raw") == 0) {
        if (plat_efic_temp(&temp) == 0) {
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, temp);
            mcp_puts(r, ",\"unit\":\"raw\",\"quality\":\"measured\",\"source\":\"ml\",\"reason\":\"raw EFIC / board thermistor code; not Celsius\"}");
        } else {
            mcp_puts(r, ",\"value\":null,\"unit\":\"raw\",\"quality\":\"unknown\",\"source\":\"ml\",\"reason\":\"unavailable\"}");
        }
        return;
    }
    if (strcmp(id, "efic_temp_c") == 0 || strcmp(id, "camera_temp_c") == 0) {
        int c = 0;
        if (plat_efic_temp_c(&c) == 0) {
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, c);
            mcp_puts(r, ",\"unit\":\"C\",\"quality\":");
            mcp_puts(r, plat_is_fake() ? "\"estimated\"" : "\"measured\"");
            mcp_puts(r, ",\"source\":\"ml\",\"reason\":");
            mcp_puts(r, plat_is_fake() ? "\"host fake only\"" : "null");
            mcp_putc(r, '}');
        } else {
            mcp_puts(r, ",\"value\":null,\"unit\":\"C\",\"quality\":\"unknown\",\"source\":\"ml\",\"reason\":\"no validated EFIC_CELSIUS conversion on 5D4.133; use efic_temp_raw\"}");
        }
        return;
    }
    if (strcmp(id, "heap_free") == 0) {
        mcp_puts(r, ",\"value\":");
        mcp_put_i32(r, plat_free_mem());
        mcp_puts(r, ",\"unit\":\"bytes\",\"quality\":\"measured\",\"source\":\"ml\",\"reason\":null}");
        return;
    }
    if (strcmp(id, "focal_length_mm") == 0 || strcmp(id, "focus_distance_cm") == 0) {
        int v = 0;
        int ok = strcmp(id, "focal_length_mm") == 0 ? plat_lens_focal_mm(&v) : plat_lens_focus_cm(&v);
        mcp_puts(r, ",\"value\":");
        if (ok == 0) mcp_put_i32(r, v); else mcp_puts(r, "null");
        mcp_puts(r, ",\"unit\":");
        mcp_put_json_str(r, strcmp(id, "focal_length_mm") == 0 ? "mm" : "cm");
        mcp_puts(r, ",\"quality\":");
        mcp_puts(r, ok == 0 ? "\"measured\"" : "\"unknown\"");
        mcp_puts(r, ",\"source\":\"lens\",\"reason\":");
        if (ok == 0) mcp_puts(r, "null");
        else mcp_put_json_str(r, strcmp(id, "focal_length_mm") == 0 ? "lens did not report a focal length" : "lens did not report a distance");
        mcp_putc(r, '}');
        return;
    }
    if (strcmp(id, "remaining_shots") == 0) {
        int v = 0;
        int ok = plat_remaining_shots(&v);
        mcp_puts(r, ",\"value\":");
        if (ok == 0) mcp_put_i32(r, v); else mcp_puts(r, "null");
        mcp_puts(r, ",\"unit\":\"count\",\"quality\":");
        mcp_puts(r, ok == 0 ? "\"measured\"" : "\"unknown\"");
        mcp_puts(r, ",\"source\":\"canon\",\"reason\":");
        if (ok != 0) mcp_put_json_str(r, "remaining-shot counter is not observed");
        else if (v == 0) mcp_put_json_str(r, "counter is zero; it may not have been updated yet");
        else mcp_puts(r, "null");
        mcp_putc(r, '}');
        return;
    }
    if (strcmp(id, "shooting_card_free_bytes") == 0) {
        uint64_t bytes = 0;
        int ok = plat_shooting_free(&bytes);
        mcp_puts(r, ",\"value\":");
        if (ok == 0) mcp_put_u64s(r, bytes); else mcp_puts(r, "null");
        mcp_puts(r, ",\"unit\":\"bytes\",\"quality\":");
        mcp_puts(r, ok == 0 ? "\"measured\"" : "\"unknown\"");
        mcp_puts(r, ",\"source\":\"canon\",\"reason\":");
        if (ok == 0) mcp_puts(r, "null");
        else mcp_put_json_str(r, "card free space has not been reported");
        mcp_putc(r, '}');
        return;
    }
    if (strcmp(id, "clock_unix") == 0) {
        uint32_t t = plat_unix_time();
        mcp_puts(r, ",\"value\":");
        if (t) mcp_put_u32(r, t); else mcp_puts(r, "null");
        mcp_puts(r, ",\"unit\":\"seconds\",\"quality\":");
        mcp_puts(r, t ? "\"measured\"" : "\"unknown\"");
        mcp_puts(r, ",\"source\":\"rtc\",\"reason\":");
        if (t) mcp_put_json_str(r, "camera RTC as local Unix seconds; no timezone");
        else mcp_put_json_str(r, "RTC did not return a usable date");
        mcp_putc(r, '}');
        return;
    }
    if (strcmp(id, "shutter_count") == 0 || strcmp(id, "shutter_count_lv") == 0) {
        int v = 0;
        int ok = strcmp(id, "shutter_count") == 0 ? plat_shutter_count(&v) : plat_shutter_count_lv(&v);
        mcp_puts(r, ",\"value\":");
        if (ok == 0) mcp_put_i32(r, v); else mcp_puts(r, "null");
        mcp_puts(r, ",\"unit\":\"count\",\"quality\":");
        mcp_puts(r, ok == 0 ? "\"measured\"" : "\"unknown\"");
        mcp_puts(r, ",\"source\":\"ml\",\"reason\":");
        if (ok == 0) {
            if (strcmp(id, "shutter_count_lv") == 0)
                mcp_put_json_str(r, "includes Live View actuations");
            else if (!plat_shutter_count_per_shot())
                mcp_put_json_str(r, "Canon updates this counter late; it can lag recent shots");
            else mcp_puts(r, "null");
        } else if (strcmp(id, "shutter_count_lv") == 0)
            mcp_put_json_str(r, "the second counter word is not a Live View actuation total on this camera");
        else mcp_put_json_str(r, "shutter counter is not observed");
        mcp_putc(r, '}');
        return;
    }
    mcp_puts(r, ",\"value\":null,\"unit\":null,\"quality\":\"unknown\",\"source\":\"none\",\"reason\":\"unsupported sensor\"}");
}

int mcp_svc_sensors(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "sensors_list") == 0) {
        static const char *ids[] = {
            "battery_bars", "battery_percent", "efic_temp_raw", "efic_temp_c", "camera_temp_c",
            "heap_free", "focal_length_mm", "focus_distance_cm", "shutter_count",
            "shutter_count_lv", "remaining_shots", "shooting_card_free_bytes", "clock_unix"
        };
        static const char *units[] = {
            "bars", "percent", "raw", "C", "C", "bytes", "mm", "cm", "count",
            "count", "count", "bytes", "seconds"
        };
        static const char *sources[] = {
            "ml", "ml", "ml", "ml", "ml", "ml", "lens", "lens", "ml",
            "ml", "canon", "canon", "rtc"
        };
        int n = 13, start = 0, emitted = 0, limit = 32, i;
        int32_t want = 32;
        char cursor[32];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &want, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)n, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (want > 0 && want <= 32) limit = want;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"sensors\":[");
        for (i = start; i < n && emitted < limit; i++) {
            int avail = 1;
            if (!plat_is_fake() && (strcmp(ids[i], "battery_percent") == 0 ||
                                    strcmp(ids[i], "efic_temp_c") == 0 ||
                                    strcmp(ids[i], "camera_temp_c") == 0))
                avail = 0;
            if (emitted) mcp_putc(r, ',');
            mcp_puts(r, "{\"id\":");
            mcp_put_json_str(r, ids[i]);
            mcp_puts(r, ",\"unit\":");
            mcp_put_json_str(r, units[i]);
            mcp_puts(r, ",\"source\":");
            mcp_put_json_str(r, sources[i]);
            mcp_puts(r, ",\"available\":");
            mcp_puts(r, avail ? "true" : "false");
            mcp_putc(r, '}');
            emitted++;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (start + emitted < n) {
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
    if (strcmp(name, "sensors_read") == 0) {
        const jfield *ids = json_get(args, "ids");
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"samples\":[");
        if (ids && ids->type == JV_ARR) {
            const char *p = ids->raw;
            int n = ids->rawlen, i = 0, first = 1;
            while (i < n) {
                if (p[i] == '"') {
                    char id[32];
                    int k = 0;
                    i++;
                    while (i < n && p[i] != '"' && k + 1 < (int)sizeof(id)) id[k++] = p[i++];
                    if (i < n && p[i] != '"') {
                        mcp_err_set(err, "INVALID_ARGUMENT", "sensor id is too long", 0, "not_applied");
                        return -1;
                    }
                    if (k == 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "sensor id is empty", 0, "not_applied");
                        return -1;
                    }
                    id[k] = 0;
                    if (i < n && p[i] == '"') i++;
                    emit_sample(r, id, first);
                    first = 0;
                    continue;
                }
                i++;
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "sensors_watch_open") == 0) {
        uint32_t interval = 0, duration = 0;
        char chosen[8][32];
        int chosen_n = 0;
        const jfield *ids = json_get(args, "ids");
        if (json_get_u32(args, "interval_ms", &interval, 1, err) < 0) return -1;
        if (json_get_u32(args, "duration_s", &duration, 0, err) < 0) return -1;
        if (interval > 2147483647u) {
            mcp_err_set(err, "OUT_OF_RANGE", "watch interval does not fit", 0, "not_applied");
            return -1;
        }
        if (interval < 100) interval = 100;
        if (duration > 3600) {
            mcp_err_set(err, "OUT_OF_RANGE", "watch duration must be 0..3600 seconds", 0, "not_applied");
            return -1;
        }
        if (!ids || ids->type != JV_ARR || !ids->raw) {
            mcp_err_set(err, "INVALID_ARGUMENT", "watch needs sensor ids", 0, "not_applied");
            return -1;
        }
        {
            const char *p = ids->raw;
            int n = ids->rawlen, i = 0;
            while (i < n) {
                if (p[i] == '"') {
                    int k = 0;
                    if (chosen_n >= 8) {
                        mcp_err_set(err, "OUT_OF_RANGE", "a watch accepts at most 8 sensors", 0, "not_applied");
                        return -1;
                    }
                    i++;
                    while (i < n && p[i] != '"' && k + 1 < 32) chosen[chosen_n][k++] = p[i++];
                    if (i < n && p[i] != '"') {
                        mcp_err_set(err, "INVALID_ARGUMENT", "sensor id is too long", 0, "not_applied");
                        return -1;
                    }
                    if (k == 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "sensor id is empty", 0, "not_applied");
                        return -1;
                    }
                    chosen[chosen_n][k] = 0;
                    if (i < n && p[i] == '"') i++;
                    chosen_n++;
                    continue;
                }
                i++;
            }
        }
        if (chosen_n == 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "watch needs sensor ids", 0, "not_applied");
            return -1;
        }
        mcp_watch_n = chosen_n;
        memcpy(mcp_watch_ids, chosen, sizeof(chosen));
        mcp_watch_active = 1;
        mcp_watch_interval = (int)interval;
        mcp_watch_until_ms = duration ? plat_now_ms() + (int)duration * 1000 : 0;
        mcp_watch_last_ms = 0;
        mcp_id_from_u32(mcp_watch_id, "wat-", mcp_alloc_id(), 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"watch_id\":");
        mcp_put_json_str(r, mcp_watch_id);
        mcp_puts(r, ",\"interval_ms\":");
        mcp_put_u32(r, interval);
        mcp_puts(r, ",\"duration_s\":");
        mcp_put_u32(r, duration);
        mcp_puts(r, ",\"sensors\":");
        mcp_put_i32(r, chosen_n);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "sensors_watch_poll") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "watch_id", id, sizeof(id), 1, err) < 0) return -1;
        if (!mcp_watch_active || strcmp(id, mcp_watch_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "watch not found", 0, "not_applied");
            return -1;
        }
        if (mcp_watch_until_ms && plat_now_ms() > mcp_watch_until_ms) {
            mcp_watch_active = 0;
            mcp_watch_n = 0;
            mcp_watch_until_ms = 0;
            mcp_err_set(err, "STALE_HANDLE", "watch duration elapsed", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"samples\":[");
        if (mcp_watch_last_ms && plat_now_ms() - mcp_watch_last_ms < mcp_watch_interval) {
            mcp_puts(r, "],\"gaps\":0,\"overflow\":false,\"pending\":true,\"next_cursor\":null}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        mcp_watch_last_ms = plat_now_ms();
        {
            int wi;
            for (wi = 0; wi < mcp_watch_n; wi++)
                emit_sample(r, mcp_watch_ids[wi], wi == 0);
        }
        mcp_puts(r, "],\"gaps\":0,\"overflow\":false,\"next_cursor\":null}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "sensors_watch_close") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "watch_id", id, sizeof(id), 1, err) < 0) return -1;
        if (!mcp_watch_active || strcmp(id, mcp_watch_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "watch not found", 0, "not_applied");
            return -1;
        }
        mcp_watch_active = 0;
        mcp_watch_n = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"closed\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown sensor tool", 0, "not_applied");
    return -1;
}
