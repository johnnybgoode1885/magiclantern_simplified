#include "mcp_priv.h"

static uint32_t lv_still_id;
static uint32_t lv_stream_id;
static uint32_t lv_raw_id;
static int stream_have_copy;
static int stream_last_ms;
static int stream_interval_ms = 500;
static int32_t stream_max_w;
static int32_t stream_max_h;

static void release_preview(uint32_t id)
{
    mcp_handle *h;
    if (!id) return;
    h = mcp_handle_find_id(id);
    if (h && (h->kind == 4 || h->kind == 5)) mcp_handle_release(h);
}

/* Prefer a full-frame heap blob when geometry exceeds MCP_STAGE_MAX. */
static int fill_lv_handle(mcp_handle *handle, int *len, int *w, int *h,
                          char *fmt, int fcap, int *truncated, int *pitch, mcp_err *err)
{
    int gw = 0, gh = 0, gp = 0;
    uint32_t need = MCP_STAGE_MAX;
    char gfmt[8];
    gfmt[0] = 0;
    if (plat_lv_geometry(&gw, &gh, &gp, gfmt, (int)sizeof(gfmt)) == 0 && gp > 0 && gh > 0) {
        uint64_t bytes = (uint64_t)gp * (uint64_t)gh;
        if (bytes > MCP_LV_FRAME_MAX) {
            mcp_err_set(err, "UNSUPPORTED", "Live View frame exceeds MCP preview buffer", 0, "not_applied");
            return -1;
        }
        need = (uint32_t)bytes;
    }
    if (mcp_handle_ensure_blob(handle, need) < 0) {
        mcp_err_set(err, "QUOTA_EXCEEDED", "Live View frame buffer could not be allocated", 1, "not_applied");
        return -1;
    }
    if (plat_lv_frame(mcp_handle_bytes(handle), (int)mcp_handle_cap(handle),
                      len, w, h, fmt, fcap, truncated, pitch) < 0) {
        const char *why = plat_lv_unmapped_reason();
        mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", why ? why : "Live View frame is not mapped", 1, "not_applied");
        return -1;
    }
    if (*len < 0) *len = 0;
    if ((uint32_t)*len > mcp_handle_cap(handle)) *len = (int)mcp_handle_cap(handle);
    return 0;
}

void mcp_liveview_drop_frames(void)
{
    if (!lv_still_id && !lv_stream_id && !lv_raw_id) return;
    release_preview(lv_still_id);
    release_preview(lv_stream_id);
    release_preview(lv_raw_id);
    lv_still_id = 0;
    lv_stream_id = 0;
    lv_raw_id = 0;
    stream_have_copy = 0;
}

void mcp_liveview_reset_owned(void)
{
    release_preview(lv_still_id);
    release_preview(lv_stream_id);
    release_preview(lv_raw_id);
    lv_still_id = 0;
    lv_stream_id = 0;
    lv_raw_id = 0;
    stream_have_copy = 0;
    stream_last_ms = 0;
    stream_interval_ms = 500;
    stream_max_w = 0;
    stream_max_h = 0;
    mcp_stream_active = 0;
    mcp_stream_id[0] = 0;
    mcp_stream_seq = 0;
}

static void put_frame_layout(mcp_out *r, const char *fmt, int pitch)
{
    mcp_puts(r, ",\"pitch\":");
    if (pitch > 0) mcp_put_i32(r, pitch); else mcp_puts(r, "null");
    mcp_puts(r, ",\"packing\":");
    if (fmt && strcmp(fmt, "yuv") == 0) mcp_puts(r, "\"yuv422\"");
    else mcp_puts(r, "null");
}

static int preview_format_ok(const jobject *args, int32_t *max_w, int32_t *max_h, mcp_err *err)
{
    char format[8];
    format[0] = 0;
    *max_w = 0;
    *max_h = 0;
    if (json_get_str(args, "format", format, sizeof(format), 0, err) < 0) return -1;
    if (format[0] && strcmp(format, "yuv") != 0) {
        mcp_err_set(err, "UNSUPPORTED", "only yuv Live View frames are available; jpeg needs a validated Canon LV JPEG encoder path", 0, "not_applied");
        return -1;
    }
    if (json_get_i32(args, "max_width", max_w, 0, err) < 0) return -1;
    if (json_get_i32(args, "max_height", max_h, 0, err) < 0) return -1;
    return 0;
}

int mcp_svc_liveview(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "liveview_status") == 0) {
        int w = 0, h = 0, pitch = 0;
        char fmt[8];
        int mapped;
        fmt[0] = 0;
        mapped = plat_lv_geometry(&w, &h, &pitch, fmt, (int)sizeof(fmt)) == 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"state\":");
        mcp_put_json_str(r, plat_lv_on() ? "on" : "off");
        mcp_puts(r, ",\"format\":");
        if (mapped && fmt[0]) mcp_put_json_str(r, fmt); else mcp_puts(r, "null");
        mcp_puts(r, ",\"frame_age_ms\":null,\"width\":");
        if (mapped) mcp_put_i32(r, w); else mcp_puts(r, "null");
        mcp_puts(r, ",\"height\":");
        if (mapped) mcp_put_i32(r, h); else mcp_puts(r, "null");
        mcp_puts(r, ",\"pitch\":");
        if (mapped && pitch > 0) mcp_put_i32(r, pitch); else mcp_puts(r, "null");
        mcp_puts(r, ",\"packing\":");
        if (mapped && strcmp(fmt, "yuv") == 0) mcp_puts(r, "\"yuv422\""); else mcp_puts(r, "null");
        mcp_puts(r, ",\"reason\":");
        if (!mapped && plat_lv_unmapped_reason()) mcp_put_json_str(r, plat_lv_unmapped_reason());
        else if (!mapped && plat_lv_on()) mcp_put_json_str(r, "Live View is on but the viewfinder buffer is not mapped");
        else if (!mapped) mcp_put_json_str(r, "Live View buffer is not mapped");
        else mcp_put_json_str(r, "frame age is not observed");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_enable") == 0) {
        char job[MCP_ID_MAX];
        int waited = 0;
        int display_on = -1;
        int have_display = json_get_bool(args, "display_on", &display_on, 0, 0, err);
        if (have_display < 0) return -1;
        if (have_display > 0) {
            if (plat_display_set(display_on) < 0) {
                mcp_err_set(err, "IO_ERROR", "display_on was not accepted", 1, "not_applied");
                return -1;
            }
            if ((display_on && !plat_display_observed()) || (!display_on && plat_display_observed())) {
                mcp_err_set(err, "OUTCOME_UNKNOWN", "display_on did not match the observed display state", 1, "unknown");
                return -1;
            }
        }
        if (plat_lv_enable() < 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "Live View enable was refused", 1, "not_applied");
            return -1;
        }
        while (!plat_is_fake() && !plat_lv_on() && waited < 2000) {
            plat_delay_ms(50);
            waited += 50;
        }
        if (!plat_is_fake() && !plat_lv_on()) {
            mcp_err_set(err, "TIMEOUT", "Live View enable was not confirmed", 1, "unknown");
            return -1;
        }
        if (mcp_job_create("succeeded", plat_lv_on() ? "on" : "off", job) < 0) job[0] = 0;
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"actual\":");
        mcp_put_json_str(r, plat_lv_on() ? "on" : "unknown");
        mcp_puts(r, ",\"waited_ms\":");
        mcp_put_i32(r, waited);
        if (have_display > 0) {
            mcp_puts(r, ",\"display_on\":");
            mcp_puts(r, plat_display_observed() ? "true" : "false");
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_disable") == 0) {
        char job[MCP_ID_MAX];
        int waited = 0;
        if (plat_is_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "recording requires Live View", 0, "not_applied");
            return -1;
        }
        if (plat_lv_disable() < 0) {
            mcp_err_set(err, "IO_ERROR", "Live View disable was refused", 1, "not_applied");
            return -1;
        }
        while (!plat_is_fake() && plat_lv_on() && waited < 2000) {
            plat_delay_ms(50);
            waited += 50;
        }
        if (!plat_is_fake() && plat_lv_on()) {
            mcp_err_set(err, "TIMEOUT", "Live View disable was not confirmed", 1, "unknown");
            return -1;
        }
        if (mcp_job_create("succeeded", "off", job) < 0) job[0] = 0;
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"actual\":");
        mcp_put_json_str(r, plat_lv_on() ? "on" : "off");
        mcp_puts(r, ",\"waited_ms\":");
        mcp_put_i32(r, waited);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_frame") == 0) {
        int len = 0, w = 0, h = 0, pitch = 0, truncated = 0;
        int32_t max_w = 0, max_h = 0;
        char fmt[12];
        mcp_handle *handle;
        if (preview_format_ok(args, &max_w, &max_h, err) < 0) return -1;
        release_preview(lv_still_id);
        lv_still_id = 0;
        handle = mcp_handle_alloc(4);
        if (!handle) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles", 1, "not_applied");
            return -1;
        }
        fmt[0] = 0;
        if (fill_lv_handle(handle, &len, &w, &h, fmt, (int)sizeof(fmt), &truncated, &pitch, err) < 0) {
            mcp_handle_release(handle);
            return -1;
        }
        if ((max_w > 0 && w > max_w) || (max_h > 0 && h > max_h)) {
            mcp_handle_release(handle);
            mcp_err_set(err, "UNSUPPORTED", "Live View frame is larger than the requested maximum", 0, "not_applied");
            return -1;
        }
        handle->size = (uint32_t)len;
        handle->received = (uint32_t)len;
        lv_still_id = handle->id;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"object_id\":");
        {
            char id[MCP_ID_MAX];
            mcp_id_from_u32(id, "art-", handle->id, handle->generation);
            mcp_put_json_str(r, id);
        }
        mcp_puts(r, ",\"width\":");
        mcp_put_i32(r, w);
        mcp_puts(r, ",\"height\":");
        mcp_put_i32(r, h);
        mcp_puts(r, ",\"format\":");
        mcp_put_json_str(r, fmt[0] ? fmt : "");
        put_frame_layout(r, fmt, pitch);
        mcp_puts(r, ",\"timestamp_ms\":");
        mcp_put_i32(r, plat_now_ms());
        mcp_puts(r, ",\"size\":");
        mcp_put_u32(r, (uint32_t)len);
        mcp_puts(r, ",\"truncated\":");
        mcp_puts(r, truncated ? "true" : "false");
        mcp_puts(r, ",\"handle_size\":");
        mcp_put_u32(r, (uint32_t)len);
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, handle->id);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_stream_open") == 0) {
        int32_t max_w = 0, max_h = 0, fps = 0;
        int got_fps, applied;
        int gw = 0, gh = 0, gp = 0;
        char gfmt[8];
        if (preview_format_ok(args, &max_w, &max_h, err) < 0) return -1;
        got_fps = json_get_i32(args, "max_fps", &fps, 0, err);
        if (got_fps < 0) return -1;
        if (got_fps > 0 && fps < 0) {
            mcp_err_set(err, "OUT_OF_RANGE", "max_fps must be 0 or greater", 0, "not_applied");
            return -1;
        }
        gfmt[0] = 0;
        if (plat_lv_geometry(&gw, &gh, &gp, gfmt, (int)sizeof(gfmt)) == 0) {
            if ((max_w > 0 && gw > max_w) || (max_h > 0 && gh > max_h)) {
                mcp_err_set(err, "UNSUPPORTED", "Live View frame is larger than the requested maximum", 0, "not_applied");
                return -1;
            }
        }
        if (mcp_stream_active) {
            release_preview(lv_stream_id);
            lv_stream_id = 0;
            stream_have_copy = 0;
            mcp_stream_active = 0;
            mcp_stream_id[0] = 0;
            mcp_stream_seq = 0;
        }
        applied = (!got_fps || fps == 0 || fps > 2) ? 2 : fps;
        stream_interval_ms = 1000 / applied;
        stream_max_w = max_w > 0 ? max_w : 0;
        stream_max_h = max_h > 0 ? max_h : 0;
        stream_have_copy = 0;
        mcp_stream_active = 1;
        mcp_stream_seq = 0;
        mcp_id_from_u32(mcp_stream_id, "stm-", mcp_alloc_id(), 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"stream_id\":");
        mcp_put_json_str(r, mcp_stream_id);
        mcp_puts(r, ",\"max_fps\":");
        mcp_put_i32(r, applied);
        mcp_puts(r, ",\"requested_max_fps\":");
        if (got_fps > 0) mcp_put_i32(r, fps); else mcp_puts(r, "null");
        mcp_puts(r, ",\"max_width\":");
        if (stream_max_w > 0) mcp_put_i32(r, stream_max_w); else mcp_puts(r, "null");
        mcp_puts(r, ",\"max_height\":");
        if (stream_max_h > 0) mcp_put_i32(r, stream_max_h); else mcp_puts(r, "null");
        mcp_puts(r, ",\"lease\":");
        mcp_put_json_str(r, mcp_lease_id);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_stream_next") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "stream_id", id, sizeof(id), 1, err) < 0) return -1;
        if (!mcp_stream_active || strcmp(id, mcp_stream_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "stream not found", 0, "not_applied");
            return -1;
        }
        {
            int len = 0, w = 0, h = 0, pitch = 0, truncated = 0;
            int32_t max_w = 0, max_h = 0;
            uint32_t after = 0, timeout_ms = 0, dropped = 0;
            int have_after, have_timeout;
            char fmt[12];
            mcp_handle *handle;
            if (preview_format_ok(args, &max_w, &max_h, err) < 0) return -1;
            have_after = json_get_u32(args, "after_seq", &after, 0, err);
            if (have_after < 0) return -1;
            have_timeout = json_get_u32(args, "timeout_ms", &timeout_ms, 0, err);
            if (have_timeout < 0) return -1;
            if (have_after > 0 && after > mcp_stream_seq) {
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"sequence\":");
                mcp_put_u32(r, mcp_stream_seq);
                mcp_puts(r, ",\"dropped\":0,\"timeout\":true,\"waited_ms\":0,\"requested_timeout_ms\":");
                mcp_put_u32(r, timeout_ms);
                mcp_puts(r, ",\"frame\":null,\"reason\":\"a future sequence is not produced by waiting; the next call copies one frame\"}");
                mcp_write_ok_suffix(r);
                return 0;
            }
            if (have_after > 0 && mcp_stream_seq > after) dropped = mcp_stream_seq - after;
            if (stream_max_w > 0 && (max_w <= 0 || stream_max_w < max_w)) max_w = stream_max_w;
            if (stream_max_h > 0 && (max_h <= 0 || stream_max_h < max_h)) max_h = stream_max_h;
            {
                uint32_t waited_ms = 0;
            if (stream_have_copy) {
                int now = plat_now_ms();
                int elapsed = now - stream_last_ms;
                /* Clock wrap or skew: treat as interval not elapsed. */
                if (elapsed < 0) elapsed = 0;
                if (elapsed < stream_interval_ms) {
                    int need = stream_interval_ms - elapsed;
                    int covered = 0;
                    if (have_timeout > 0 && timeout_ms > 0) {
                        int wait = need;
                        if ((uint32_t)wait > timeout_ms) wait = (int)timeout_ms;
                        if (wait > 10000) wait = 10000;
                        if (wait > 0) {
                            plat_delay_ms(wait);
                            waited_ms = (uint32_t)wait;
                        }
                        /* The RTOS sleep can end a tick early; a full wait counts as elapsed. */
                        covered = wait >= need;
                        now = plat_now_ms();
                        elapsed = now - stream_last_ms;
                        if (elapsed < 0) elapsed = 0;
                    }
                    if (elapsed < stream_interval_ms && !covered) {
                        mcp_write_ok_prefix(r);
                        mcp_puts(r, "{\"sequence\":");
                        mcp_put_u32(r, mcp_stream_seq);
                        mcp_puts(r, ",\"dropped\":");
                        mcp_put_u32(r, dropped);
                        if (have_timeout > 0 && timeout_ms > 0 && waited_ms > 0) {
                            mcp_puts(r, ",\"timeout\":true,\"throttled\":true,\"frame\":null");
                            mcp_puts(r, ",\"requested_timeout_ms\":");
                            mcp_put_u32(r, timeout_ms);
                            mcp_puts(r, ",\"waited_ms\":");
                            mcp_put_u32(r, waited_ms);
                            mcp_puts(r, ",\"reason\":\"frame interval did not elapse before timeout\"}");
                        } else {
                            mcp_puts(r, ",\"timeout\":false,\"throttled\":true,\"frame\":");
                            if (lv_stream_id) {
                                mcp_handle *prev = mcp_handle_find_id(lv_stream_id);
                                if (prev && prev->kind == 4) {
                                    char fid[MCP_ID_MAX];
                                    mcp_id_from_u32(fid, "art-", prev->id, prev->generation);
                                    mcp_put_json_str(r, fid);
                                } else mcp_puts(r, "null");
                            } else mcp_puts(r, "null");
                            if (have_timeout > 0) {
                                mcp_puts(r, ",\"requested_timeout_ms\":");
                                mcp_put_u32(r, timeout_ms);
                                mcp_puts(r, ",\"waited_ms\":0");
                            }
                            mcp_puts(r, ",\"reason\":\"frame interval has not elapsed\"}");
                        }
                        mcp_write_ok_suffix(r);
                        return 0;
                    }
                }
            }
            release_preview(lv_stream_id);
            lv_stream_id = 0;
            handle = mcp_handle_alloc(4);
            if (!handle) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles", 1, "not_applied");
                return -1;
            }
            fmt[0] = 0;
            if (fill_lv_handle(handle, &len, &w, &h, fmt, (int)sizeof(fmt), &truncated, &pitch, err) < 0) {
                mcp_handle_release(handle);
                return -1;
            }
            if ((max_w > 0 && w > max_w) || (max_h > 0 && h > max_h)) {
                mcp_handle_release(handle);
                mcp_err_set(err, "UNSUPPORTED", "Live View frame is larger than the requested maximum", 0, "not_applied");
                return -1;
            }
            handle->size = (uint32_t)len;
            handle->received = (uint32_t)len;
            lv_stream_id = handle->id;
            mcp_stream_seq++;
            stream_have_copy = 1;
            stream_last_ms = plat_now_ms();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"sequence\":");
            mcp_put_u32(r, mcp_stream_seq);
            mcp_puts(r, ",\"dropped\":");
            mcp_put_u32(r, dropped);
            mcp_puts(r, ",\"timeout\":false,\"frame\":");
            {
                char id[MCP_ID_MAX];
                mcp_id_from_u32(id, "art-", handle->id, handle->generation);
                mcp_put_json_str(r, id);
            }
            mcp_puts(r, ",\"width\":");
            mcp_put_i32(r, w);
            mcp_puts(r, ",\"height\":");
            mcp_put_i32(r, h);
            mcp_puts(r, ",\"format\":");
            mcp_put_json_str(r, fmt);
            put_frame_layout(r, fmt, pitch);
            mcp_puts(r, ",\"size\":");
            mcp_put_u32(r, (uint32_t)len);
            mcp_puts(r, ",\"truncated\":");
            mcp_puts(r, truncated ? "true" : "false");
            mcp_puts(r, ",\"handle_size\":");
            mcp_put_u32(r, (uint32_t)len);
            mcp_puts(r, ",\"bulk_handle\":");
            mcp_put_u32(r, handle->id);
            if (have_timeout > 0) {
                mcp_puts(r, ",\"requested_timeout_ms\":");
                mcp_put_u32(r, timeout_ms);
                mcp_puts(r, ",\"waited_ms\":");
                mcp_put_u32(r, waited_ms);
            }
            mcp_putc(r, '}');
            }
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "liveview_stream_close") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "stream_id", id, sizeof(id), 1, err) < 0) return -1;
        if (!mcp_stream_active || strcmp(id, mcp_stream_id) != 0) {
            mcp_err_set(err, "STALE_HANDLE", "stream not found", 0, "not_applied");
            return -1;
        }
        release_preview(lv_stream_id);
        lv_stream_id = 0;
        stream_have_copy = 0;
        stream_last_ms = 0;
        stream_max_w = 0;
        stream_max_h = 0;
        mcp_stream_active = 0;
        mcp_stream_id[0] = 0;
        mcp_stream_seq = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"closed\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "raw_snapshot") == 0) {
        char source[16];
        int len = 0, w = 0, h = 0, pitch = 0, bpp = 0, truncated = 0;
        uint32_t need;
        mcp_handle *handle;
        if (json_get_str(args, "source", source, sizeof(source), 1, err) < 0) return -1;
        if (strcmp(source, "photo_raw") != 0 && strcmp(source, "liveview_raw") != 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "source must be photo_raw or liveview_raw", 0, "not_applied");
            return -1;
        }
        {
            char expect_id[68];
            expect_id[0] = 0;
            if (json_get_str(args, "expected_capture_id", expect_id, sizeof(expect_id), 0, err) < 0) return -1;
            if (expect_id[0]) {
                mcp_err_set(err, "NOT_FOUND", "expected_capture_id cannot be matched to a mapped buffer", 0, "not_applied");
                return -1;
            }
        }
        if (strcmp(source, "photo_raw") == 0) {
            mcp_err_set(err, "UNSUPPORTED", "photo RAW is not mapped separately from Live View RAW", 0, "not_applied");
            return -1;
        }
        {
            int frame = plat_raw_frame_size();
            if (frame <= 0) {
                mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "RAW buffer is not mapped", 1, "not_applied");
                return -1;
            }
            need = frame > MCP_LV_FRAME_MAX ? MCP_LV_FRAME_MAX : (uint32_t)frame;
        }
        /* One RAW copy at a time, even if the new copy then fails: frames over
         * 512 KiB come from Canon's shoot memory, which must be empty before some
         * playback operations. */
        release_preview(lv_raw_id);
        lv_raw_id = 0;
        handle = mcp_handle_alloc(5);
        if (!handle) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles", 1, "not_applied");
            return -1;
        }
        if (mcp_handle_ensure_blob(handle, need) < 0) {
            mcp_handle_release(handle);
            mcp_err_set(err, "QUOTA_EXCEEDED", "RAW frame buffer could not be allocated", 1, "not_applied");
            return -1;
        }
        if (plat_raw_copy(mcp_handle_bytes(handle), (int)mcp_handle_cap(handle),
                          &len, &w, &h, &pitch, &bpp, &truncated) < 0) {
            mcp_handle_release(handle);
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "RAW buffer is not mapped", 1, "not_applied");
            return -1;
        }
        if (len < 0) len = 0;
        if ((uint32_t)len > mcp_handle_cap(handle)) len = (int)mcp_handle_cap(handle);
        handle->size = (uint32_t)len;
        handle->received = (uint32_t)len;
        lv_raw_id = handle->id;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"object_id\":");
        {
            char id[MCP_ID_MAX];
            mcp_id_from_u32(id, "art-", handle->id, handle->generation);
            mcp_put_json_str(r, id);
        }
        mcp_puts(r, ",\"source\":");
        mcp_put_json_str(r, source);
        mcp_puts(r, ",\"width\":");
        mcp_put_i32(r, w);
        mcp_puts(r, ",\"height\":");
        mcp_put_i32(r, h);
        mcp_puts(r, ",\"pitch\":");
        mcp_put_i32(r, pitch);
        mcp_puts(r, ",\"bits_per_pixel\":");
        mcp_put_i32(r, bpp);
        {
            int black = -1, white = -1, area[4];
            uint32_t cfa = 0;
            int ai;
            plat_raw_meta(&black, &white, &cfa, area);
            mcp_puts(r, ",\"black_level\":");
            if (black < 0) mcp_puts(r, "null"); else mcp_put_i32(r, black);
            mcp_puts(r, ",\"white_level\":");
            if (white < 0) mcp_puts(r, "null"); else mcp_put_i32(r, white);
            mcp_puts(r, ",\"cfa_pattern\":");
            if (!cfa) mcp_puts(r, "null,\"cfa_name\":null");
            else {
                char hex[12];
                static const char *hexd = "0123456789abcdef";
                hex[0] = '0';
                hex[1] = 'x';
                for (ai = 0; ai < 8; ai++) hex[2 + ai] = hexd[(cfa >> (28 - 4 * ai)) & 15];
                hex[10] = 0;
                mcp_put_json_str(r, hex);
                mcp_puts(r, ",\"cfa_name\":");
                if (cfa == 0x02010100u) mcp_puts(r, "\"rgbg\"");
                else mcp_puts(r, "null");
            }
            mcp_puts(r, ",\"active_area\":");
            if (area[2] < 0) mcp_puts(r, "null");
            else {
                mcp_puts(r, "{\"y1\":");
                mcp_put_i32(r, area[0]);
                mcp_puts(r, ",\"x1\":");
                mcp_put_i32(r, area[1]);
                mcp_puts(r, ",\"y2\":");
                mcp_put_i32(r, area[2]);
                mcp_puts(r, ",\"x2\":");
                mcp_put_i32(r, area[3]);
                mcp_putc(r, '}');
            }
        }
        mcp_puts(r, ",\"size\":");
        mcp_put_u32(r, (uint32_t)len);
        mcp_puts(r, ",\"truncated\":");
        mcp_puts(r, truncated ? "true" : "false");
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, handle->id);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown Live View tool", 0, "not_applied");
    return -1;
}
