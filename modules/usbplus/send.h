/* Source must stay valid through synchronous completion. No scratch copies.
 * Only the first call announces the size of the complete PTP data phase. */
static int usb_send_buffer(struct ptp_context *ctx, const void *data, unsigned size)
{
    if (!ctx || !ctx->send_data || !data || !size || size > 0x7fffffffu)
        return 0;
    for (unsigned offset = 0; offset < size; )
    {
        unsigned part = size - offset;
        if (part > 4u * 1024 * 1024)
            part = 4u * 1024 * 1024;
        if (ctx->send_data(ctx->handle, (void *)((const uint8_t *)data + offset),
                           part, offset ? 0 : size, 0, 0, 0))
            return 0;
        offset += part;
    }
    return 1;
}
