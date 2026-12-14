/* Versioned diagnostics for opcode A1E9. Keep all host offsets relative to
 * module-owned memory. No property writes, host-selected addresses or MMIO. */
#define USB_CONTROL_BASE 0x55535000u
#define USB_CONTROL_CAP  (0x1d800u | (usb_waiting() ? 0x2000u : 0u))
#define USB_SCRATCH_MAX  65536u
static uint8_t *usb_scratch;

static void usb_scratch_release(void)
{
    if (usb_scratch) fio_free(usb_scratch);
    usb_scratch = NULL;
    usb_scratch_size = 0;
}

/* Old data is retained until the entire replacement has arrived and its
 * checksum matches. A rejected upload still needs to consume its data. */
static int usb_scratch_set(struct ptp_context *ctx, int allowed)
{
    if (!ctx->get_data_size || !ctx->recv_data) return 0;
    int n = ctx->get_data_size(ctx->handle);
    if (n <= 4 || n > (int)USB_SCRATCH_MAX + 4 || !allowed)
        return rawusb_discard(ctx, n);
    uint8_t *next = fio_malloc(n);
    if (!next) return rawusb_discard(ctx, n);
    unsigned size = (unsigned)n - 4;
    int first = n > 65536 ? 65536 : n;
    if (ctx->recv_data(ctx->handle, next, first, NULL, NULL) ||
        (n > first && ctx->recv_data(ctx->handle, next + first, n - first, NULL, NULL)))
    {
        fio_free(next);
        return 0;
    }
    uint32_t crc;
    memcpy(&crc, next + size, 4);
    if (crc != rawusb_crc32(next, size))
    {
        fio_free(next);
        return 0;
    }
    usb_scratch_release();
    usb_scratch = next;
    usb_scratch_size = size;
    return 1;
}

static int usb_state(struct ptp_context *ctx, struct ptp_msg *r)
{
    /* The host checks magic, revision, exact length and CRC. Sample cached
     * properties only. Card sizes represent last received events. */
    uint32_t words[] = {
        USB_CONTROL_BASE, 1, get_ms_clock(), (unsigned)usb_service,
        !!usb_mounted, !!usb_writes, !!files_ready, usb_stream_active() || usb_mirror_active(),
        !!lv, !!is_movie_mode(), __recording, __recording_custom,
        video_mode_resolution, video_mode_fps, lv_movie_select, shooting_mode,
        gui_state, af_mode, drive_mode, metering_mode,
        battery_level_bars, efic_temp, shutter_count, shutter_count_plus_lv_actuations,
        lens_info.lens_id, lens_info.focal_len, lens_info.focus_dist, lens_info.aperture,
        lens_info.shutter, lens_info.iso, lens_info.iso_auto, lens_info.ae,
        lens_info.wb_mode, lens_info.kelvin, lens_info.picstyle, lens_info.IS,
        raw_info.width, raw_info.height, raw_info.pitch, raw_info.bits_per_pixel,
        raw_info.black_level, raw_info.white_level, usb_icu_current, usb_icu_unlock_requests,
        usb_trace_state, assert_count, usb_scratch_size, avail_shot,
        0, 0, 0, 0, 0, 0, pic_quality, shooting_type,
    };
    for (int card = 0; card < 2; card++)
    {
        uint64_t bytes = 0;
        if (get_card_free_bytes(get_card(card), &bytes))
        {
            words[48+3*card] = 1;
            words[49+3*card] = (uint32_t)bytes;
            words[50+3*card] = (uint32_t)(bytes >> 32);
        }
    }
    return rawusb_send_log(ctx, r, (uint8_t *)words, sizeof(words));
}

static int usb_control_request(struct ptp_context *ctx, uint32_t page, struct ptp_msg *r)
{
    int idle = !usb_waiting() && !usb_blocked() && !usb_mounted && !usb_stream_active() && !usb_disconnect_pending;
    if (page >= USB_CONTROL_BASE + 16 && page < USB_CONTROL_BASE + 16 + USB_RAMDISK)
    {
        int mode = page - (USB_CONTROL_BASE + 16);
        /* The PTP wrapper already owns usb_transaction. No remote write enable. */
        if (!idle || (mode == USB_FILES && !files_ready)) return 0;
        usb_files_forget();
        usb_writes = 0;
        usb_service = usb_last_service = mode;
        r->param[0] = page;
        r->param_count = 1;
        return 1;
    }
    switch (page - USB_CONTROL_BASE)
    {
        case 0: return usb_state(ctx, r);
        case 1: return usb_scratch_set(ctx, idle);
        case 2: return idle && usb_scratch && rawusb_send_log(ctx, r, usb_scratch, usb_scratch_size);
        case 3:
            if (!idle) return 0;
            usb_scratch_release();
            return 1;
        case 4:
        {
            /* 5D4 1.3.3 FIO_GetDeviceName (FE494ECE) checks this RAM
             * slot for id 4. Never follow it or invoke a provider. */
            uint32_t present = !!*(volatile uint32_t *)0x941c;
            return rawusb_send_log(ctx, r, (uint8_t *)&present, sizeof(present));
        }
        case 7:
        {
            uint32_t stats[]={disk_written,disk_verified,disk_packets,disk_max_packet,disk_rx_error};
            return rawusb_send_log(ctx,r,(uint8_t *)stats,sizeof(stats));
        }
        case 6:
        {
            uint32_t stats[]={disk_state,disk_result,disk_commands};
            return rawusb_send_log(ctx,r,(uint8_t *)stats,sizeof(stats));
        }
        case 5:
        {
            uint32_t diagnostics[] = {popup.visible, popup.cursor, usb_wheel_events,
                usb_last_wheel, usb_paint_count, usb_restores, usb_save_failures,
                usb_restore_skips};
            return rawusb_send_log(ctx, r, (uint8_t *)diagnostics, sizeof(diagnostics));
        }
        default: return 0;
    }
}
