/* Combined Files mode only. All accesses serialized by usb_files_enter.
 * The selected path and reusable window belong to this lease. */
static FILE *seq_file;
static uint64_t seq_size, seq_next;

static void seq_close(void)
{
    if (seq_file) FIO_CloseFile(seq_file);
    seq_file = NULL;
    seq_next = seq_size = 0;
}

static int seq_read(struct ptp_context *ctx, struct ptp_msg *reply, uint32_t index)
{
    uint64_t pos = (uint64_t)index * USBSTOR_WINDOW;
    if (!read_window || !current_path[0] || !ctx->send_data)
        goto fail;
    if (!seq_file)
    {
        if (FIO_GetFileSize64(current_path, &seq_size) || pos >= seq_size)
            goto fail;
        seq_file = FIO_OpenFile(current_path, O_RDONLY | O_SYNC);
        if (!seq_file) goto fail;
    }
    if (pos >= seq_size || (pos != seq_next &&
        FIO_SeekSkipFile(seq_file, pos, SEEK_SET) != (int64_t)pos))
        goto fail;
    uint32_t n = seq_size - pos > USBSTOR_WINDOW ? USBSTOR_WINDOW : (uint32_t)(seq_size - pos);
    if (FIO_ReadFile(seq_file, read_window, n) != (int)n ||
        !send_all(ctx, read_window, n))
        goto fail;
    reply->param_count = 3;
    reply->param[0] = n;
    reply->param[1] = (uint32_t)seq_size;
    reply->param[2] = (uint32_t)(seq_size >> 32);
    seq_next = pos + n;
    if (seq_next == seq_size) seq_close();
    return 1;
fail:
    seq_close();
    return 0;
}
