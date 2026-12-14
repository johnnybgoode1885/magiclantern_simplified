/* Optional Linux video backend. Queue at most two 1 MiB transfers, reuse
 * descriptors, and let Python own every final frame through disk write.
 * Read the first block separately so an early PTP rejection leaves no IN
 * request waiting for the next PTP transaction. */
#include <libusb-1.0/libusb.h>
#include <stdint.h>
#include <stdlib.h>

enum { STEP = 1 << 20, LIMIT = 32 << 20 };
struct camera {
    libusb_context *ctx;
    libusb_device_handle *dev;
    struct libusb_transfer *pool[2];
};
struct queue {
    struct camera *cam;
    unsigned char *dst;
    int size, offset, outstanding, failed;
    unsigned timeout;
};

void usb5d4_close(struct camera *cam)
{
    if (!cam) return;
    for (int i = 0; i < 2; ++i)
        if (cam->pool[i]) libusb_free_transfer(cam->pool[i]);
    if (cam->dev) {
        libusb_release_interface(cam->dev, 0);
        libusb_close(cam->dev);
    }
    libusb_exit(cam->ctx);
    free(cam);
}

static int imaging(libusb_device *dev)
{
    struct libusb_config_descriptor *config;
    if (libusb_get_active_config_descriptor(dev, &config)) return 0;
    int in = 0, out = 0;
    if (config->bNumInterfaces == 1 && config->interface[0].num_altsetting == 1) {
        const struct libusb_interface_descriptor *d = config->interface[0].altsetting;
        if (!d->bInterfaceNumber && !d->bAlternateSetting &&
            d->bInterfaceClass == 6 && d->bInterfaceSubClass == 1 && d->bInterfaceProtocol == 1) {
            for (unsigned i = 0; i < d->bNumEndpoints; ++i) {
                const struct libusb_endpoint_descriptor *ep = d->endpoint+i;
                if ((ep->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK) continue;
                in |= ep->bEndpointAddress == 0x81;
                out |= ep->bEndpointAddress == 0x02;
            }
        }
    }
    libusb_free_config_descriptor(config);
    return in && out;
}

struct camera *usb5d4_open(void)
{
    struct camera *cam = calloc(1, sizeof(*cam));
    if (!cam) return NULL;
    if (libusb_init(&cam->ctx)) { free(cam); return NULL; }
    libusb_device **list = NULL;
    ssize_t n = libusb_get_device_list(cam->ctx, &list);
    libusb_device *found = NULL;
    for (ssize_t i = 0; i < n; ++i) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) ||
            desc.idVendor != 0x04a9 || desc.idProduct != 0x3281) continue;
        if (found) { found = NULL; break; }
        found = list[i];
    }
    int ok = found && imaging(found) && !libusb_open(found, &cam->dev);
    if (list) libusb_free_device_list(list, 1);
    if (!ok || libusb_claim_interface(cam->dev, 0) ||
        !(cam->pool[0] = libusb_alloc_transfer(0)) || !(cam->pool[1] = libusb_alloc_transfer(0))) {
        usb5d4_close(cam);
        return NULL;
    }
    return cam;
}

int usb5d4_command(struct camera *cam, unsigned char *cmd, int n, unsigned timeout)
{
    int actual = 0;
    if (!cam || !cmd || n < 12 || n > 32 || (n & 3) || cmd[4] != 1 || cmd[5])
        return LIBUSB_ERROR_INVALID_PARAM;
    int rc = libusb_bulk_transfer(cam->dev, 2, cmd, n, &actual, timeout);
    return rc ? rc : actual;
}

static void schedule(struct queue *q, struct libusb_transfer *x);
static void LIBUSB_CALL complete(struct libusb_transfer *x)
{
    struct queue *q = x->user_data;
    --q->outstanding;
    int left = q->size - (int)(x->buffer - q->dst);
    if (x->status != LIBUSB_TRANSFER_COMPLETED || x->actual_length != (left < STEP ? left : STEP))
        q->failed = 1;
    schedule(q, x);
}

static void schedule(struct queue *q, struct libusb_transfer *x)
{
    if (q->failed || q->offset >= q->size) return;
    int bytes = q->size - q->offset;
    if (bytes > STEP) bytes = STEP;
    int aligned = (bytes + 1023) & ~1023;
    libusb_fill_bulk_transfer(x, q->cam->dev, 0x81, q->dst + q->offset, aligned,
                              complete, q, q->timeout);
    if (libusb_submit_transfer(x)) { q->failed = 1; return; }
    q->offset += bytes;
    ++q->outstanding;
}

int usb5d4_read(struct camera *cam, unsigned char *dst, int capacity, unsigned timeout)
{
    if (!cam || !dst || capacity < 1024 || capacity > LIMIT || capacity % 1024 || !timeout)
        return LIBUSB_ERROR_INVALID_PARAM;
    int first = capacity < STEP ? capacity : STEP;
    int actual = 0;
    int rc = libusb_bulk_transfer(cam->dev, 0x81, dst, first, &actual, timeout);
    if (rc) return rc;
    if (actual != STEP || capacity == STEP) return actual;
    uint32_t size = dst[0] | dst[1]<<8 | dst[2]<<16 | (uint32_t)dst[3]<<24;
    if (size == STEP) return STEP;
    if (size < STEP || size > (unsigned)capacity || dst[4] != 2 || dst[5])
        return LIBUSB_ERROR_IO;
    struct queue q = { cam, dst, (int)size, STEP, 0, 0, timeout };
    schedule(&q, cam->pool[0]);
    schedule(&q, cam->pool[1]);
    while (q.outstanding) {
        rc = libusb_handle_events(cam->ctx);
        if (rc < 0 && rc != LIBUSB_ERROR_INTERRUPTED) q.failed = 1;
    }
    return q.failed || q.offset != q.size ? LIBUSB_ERROR_IO : q.size;
}
