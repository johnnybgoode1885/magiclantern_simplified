/* Combined Files mode only. All accesses serialized by usb_files_enter.
 * The selected path and reusable window belong to this lease. */
static FILE *seq_file;
static uint32_t seq_size, seq_next;

static void seq_close(void)
{
    if (seq_file) FIO_CloseFile(seq_file);
    seq_file = NULL;
    seq_next = seq_size = 0;
}

static int seq_read(struct ptp_context *ctx, struct ptp_msg *reply, uint32_t index)
{
    if (!read_window || !current_path[0] || !ctx->send_data ||
        index > 0xffffffffu / USBSTOR_WINDOW)
        goto fail;
    uint32_t pos = index * USBSTOR_WINDOW;
    if (!seq_file)
    {
        if (FIO_GetFileSize(current_path, &seq_size) || pos >= seq_size)
            goto fail;
        seq_file = FIO_OpenFile(current_path, O_RDONLY | O_SYNC);
        if (!seq_file) goto fail;
    }
    if (pos >= seq_size || (pos != seq_next &&
        FIO_SeekSkipFile(seq_file, pos, SEEK_SET) != (int64_t)pos))
        goto fail;
    uint32_t n = seq_size - pos;
    if (n > USBSTOR_WINDOW) n = USBSTOR_WINDOW;
    if (FIO_ReadFile(seq_file, read_window, n) != (int)n ||
        !send_all(ctx, read_window, n))
        goto fail;
    reply->param_count = 2;
    reply->param[0] = n;
    reply->param[1] = seq_size;
    seq_next = pos + n;
    if (seq_next == seq_size) seq_close();
    return 1;
fail:
    seq_close();
    return 0;
}
