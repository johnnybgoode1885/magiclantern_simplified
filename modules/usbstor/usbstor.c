#include "dryos.h"
#ifndef USB_COMBINED
#include "module.h"
#endif
#include "ptp.h"
#include "fio-ml.h"
#include "mem.h"
#include <string.h>

#define USBSTOR_OPCODE 0xA1EA
#define USBSTOR_MAGIC  0x55534653
#define USBSTOR_VERSION 2
#define USBSTOR_CHUNK  (64 * 1024)
#define USBSTOR_LIST   (32 * 1024)
#define USBSTOR_WRITE  0x11
#define USBSTOR_CREATE 0x12
#define USBSTOR_UNLINK 0x13
#define USBSTOR_MKDIR  0x14
#define USBSTOR_RMDIR  0x15
#define USBSTOR_RENAME 0x16
#define USBSTOR_TRUNC  0x17

#include "../ptp_5d4.h"

static int registered;
static volatile int busy;
static char current_path[120];
/* Only the handler holding busy uses these workspaces. Keep discard
 * storage separate: a rejected upload never owns the filesystem lease. */

#ifdef USB_COMBINED
#include "../usbplus/service.h"
#define send_all usb_send_buffer
/* Optional 1 MiB read window, allocated once for the mounted session.
 * The original 64 KiB command retains its wire format and fallback. */
#define USBSTOR_WINDOW (1024u * 1024)
static uint8_t *read_window;
static int disk_lease;
#include "msc/camera.h"
#include "sequential.h"
void usb_files_release(void)
{
    seq_close();
    disk_lease = 0;
    image_close();
    if (read_window) fio_free(read_window);
    read_window = NULL;
    current_path[0] = 0;
}
void usb_files_forget(void) { current_path[0] = 0; }
#else
static int send_all(struct ptp_context *context, void *data, unsigned int size)
{
    unsigned int offset = 0;
    if (!context->send_data)
        return 0;
    while (offset < size)
    {
        unsigned int part = size - offset;
        if (part > 64 * 1024)
            part = 64 * 1024;
        if (context->send_data(context->handle, (uint8_t *)data + offset, (int)part,
                               offset ? 0 : (int)size, 0, 0, 0))
            return 0;
        offset += part;
    }
    return 1;
}

#endif

static int path_ok(const uint8_t *text, int length)
{
    int i;
    if (length < 2 || length >= (int)sizeof(current_path))
        return 0;
    if ((text[0] != 'A' && text[0] != 'B') || text[1] != ':')
        return 0;
    if (length > 2 && text[2] != '/')
        return 0;
    /* Root is A:, B:, A:/ or B:/. Never accept a drive change,
     * relative components, DOS aliases such as "name. " or wildcards. */
    for (i = 3; i < length; i++)
    {
        uint8_t c = text[i];
        if (c < 0x20 || c >= 0x7f || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return 0;
        if (c == '/' && (text[i-1] == '/' || text[i-1] == '.' || text[i-1] == ' '))
            return 0;
    }
    if (text[length-1] == '.' || text[length-1] == ' ')
        return 0;
    return 1;
}

static void remember_path(const uint8_t *text, int length)
{
    if (length == 2 || (length == 3 && text[2] == '/'))
    {
        current_path[0] = (char)text[0];
        current_path[1] = ':';
        current_path[2] = '/';
        current_path[3] = 0;
        return;
    }
    if (text[length - 1] == '/')
        length--;
    memcpy(current_path, text, length);
    current_path[length] = 0;
}

static int join_child(char *out, unsigned int cap, const char *name)
{
    unsigned int dlen = (unsigned int)strlen(current_path);
    unsigned int nlen = (unsigned int)strlen(name);
    int slash = dlen && current_path[dlen - 1] != '/';
    if (dlen + (unsigned int)slash + nlen + 1 > cap)
        return 0;
    memcpy(out, current_path, dlen);
    if (slash)
        out[dlen++] = '/';
    memcpy(out + dlen, name, nlen + 1);
    return 1;
}

static int discard_upload(struct ptp_context *context, int size);

/* Small recv_data targets (path, rename pair, truncate length, discard).
 * The receive may be a DMA write, so it must own whole 32-byte cache
 * lines: never the stack, never a line shared with other statics. The
 * module loader places sections on 16-byte boundaries only
 * (tcc_relocate_ex), so aligned(32) alone does not guarantee that. Pad
 * by one line and round up at run time instead. One PTP transaction at
 * a time, and each user is done with the bytes before the next receive. */
#define USBSTOR_RX 512
#define USBSTOR_RENAME_MAX 240
static uint8_t rx_store[USBSTOR_RX + 32];
typedef char usbstor_rx_fits[sizeof(current_path) < USBSTOR_RX &&
                             USBSTOR_RENAME_MAX <= USBSTOR_RX ? 1 : -1];

static uint8_t *rx_lines(void)
{
    return (uint8_t *)(((uintptr_t)rx_store + 31) & ~(uintptr_t)31);
}

static int take_path(struct ptp_context *context)
{
    uint8_t *text = rx_lines();
    int size;
    int offset;
    current_path[0] = 0; /* failed selection must not target the last file */
    if (!context->get_data_size || !context->recv_data)
        return 0;
    size = context->get_data_size(context->handle);
    if (size < 2 || size >= (int)sizeof(current_path))
    {
        if (size > 0 && size <= USBSTOR_CHUNK) discard_upload(context, size);
        return 0;
    }
    for (offset = 0; offset < size; )
    {
        int part = size - offset;
        if (part > 64 * 1024)
            part = 64 * 1024;
        if (context->recv_data(context->handle, text + offset, (size_t)part, NULL, NULL))
            return 0;
        offset += part;
    }
    if (!path_ok(text, size))
        return 0;
    remember_path(text, size);
    return 1;
}

/* Sizes have 48 bits in the listing. This one means that the size could not be read. */
#define USBSTOR_NO_SIZE 0xffffffffffffULL

static int stat_path(struct ptp_msg *response)
{
    struct fio_file *entry;
    struct fio_dirent *dirent;
    uint64_t size = 0;
    if (!current_path[0])
        return 0;
    if (current_path[3] && !FIO_GetFileSize64(current_path, &size))
    {
        response->param_count = 3;
        response->param[0] = (uint32_t)size;
        response->param[1] = 2;
        response->param[2] = (uint32_t)(size >> 32);
        return 1;
    }
    entry = alloc_fio_file();
    if (!entry)
        return 0;
    dirent = FIO_FindFirstEx(current_path, entry);
    if (IS_ERROR(dirent))
    {
        free(entry);
        return 0;
    }
    FIO_FindClose(dirent);
    free(entry);
    response->param_count = 3;
    response->param[0] = 0;
    response->param[1] = 1;
    response->param[2] = 0;
    return 1;
}

static __attribute__((noinline)) int list_path(struct ptp_context *context, struct ptp_msg *response, uint32_t skip)
{
    uint8_t *buf;
    struct fio_file *entry;
    struct fio_dirent *dirent;
    unsigned int pos = 4;
    unsigned int count = 0;
    int truncated = 0;
    int more;
    if (!current_path[0] || !context->send_data)
        return 0;
    buf = fio_malloc(USBSTOR_LIST);
    entry = alloc_fio_file();
    if (!buf || !entry)
    {
        if (buf)
            fio_free(buf);
        if (entry)
            free(entry);
        return 0;
    }
    dirent = FIO_FindFirstEx(current_path, entry);
    if (IS_ERROR(dirent))
    {
        fio_free(buf);
        free(entry);
        return 0;
    }
    more = 1;
    while (more)
    {
        struct file_info info = convert_fio_file_info(entry);
        unsigned int nlen = 0;
        unsigned int need;
        static char child[240];
        uint64_t size = 0;
        uint32_t size_low, stamp;
        uint16_t size_high;
        uint8_t kind;
        while (nlen < sizeof(info.name) && info.name[nlen])
            nlen++;
        if (!nlen || nlen == sizeof(info.name) ||
            (info.name[0] == '.' && (nlen == 1 || (nlen == 2 && info.name[1] == '.'))))
        {
            more = FIO_FindNextEx(dirent, entry) == 0;
            continue;
        }
        if (skip)
        {
            skip--;
            more = FIO_FindNextEx(dirent, entry) == 0;
            continue;
        }
        need = 12 + nlen;
        if (count == 256 || pos + need > USBSTOR_LIST)
        {
            truncated = 1;
            break;
        }
        kind = (info.mode & ATTR_DIRECTORY) ? 1 : 2;
        if (kind == 2 && join_child(child, sizeof(child), info.name) &&
            !FIO_GetFileSize64(child, &size) && size < USBSTOR_NO_SIZE)
            ;
        else
            size = kind == 2 ? USBSTOR_NO_SIZE : 0;
        size_low = (uint32_t)size;
        size_high = (uint16_t)(size >> 32);
        stamp = (uint32_t)info.timestamp;
        buf[pos] = kind;
        buf[pos + 1] = (uint8_t)nlen;
        memcpy(buf + pos + 2, &size_high, 2);
        memcpy(buf + pos + 4, &size_low, 4);
        memcpy(buf + pos + 8, &stamp, 4);
        memcpy(buf + pos + 12, info.name, nlen);
        pos += need;
        count++;
        more = FIO_FindNextEx(dirent, entry) == 0;
    }
    FIO_FindClose(dirent);
    free(entry);
    memcpy(buf, &count, 4);
    response->param_count = 2;
    response->param[0] = count;
    response->param[1] = (uint32_t)truncated;
    more = send_all(context, buf, pos);
    fio_free(buf);
    return more;
}

static int read_path(struct ptp_context *context, struct ptp_msg *response, uint32_t cmd)
{
    uint32_t index = cmd & 0x0fffffffu;
    uint64_t offset;
    uint64_t size = 0;
    uint32_t count;
    uint8_t *buf;
    FILE *file;
    int got;
    if (!current_path[0] || !context->send_data)
        return 0;
    unsigned step = USBSTOR_CHUNK;
    uint8_t *window = NULL;
#ifdef USB_COMBINED
    if ((cmd >> 28) == 4)
    {
        if (!read_window) return 0;
        window = read_window;
        step = USBSTOR_WINDOW;
    }
#endif
    offset = (uint64_t)index * step;
    if (FIO_GetFileSize64(current_path, &size) || offset >= size)
        return 0;
    count = size - offset > step ? step : (uint32_t)(size - offset);
    buf = window ? window : fio_malloc(count);
    if (!buf) return 0;
    file = FIO_OpenFile(current_path, O_RDONLY | O_SYNC);
    got = file && FIO_SeekSkipFile(file, offset, SEEK_SET) == (int64_t)offset &&
          FIO_ReadFile(file, buf, count) == (int)count;
    if (file) FIO_CloseFile(file);
    int sent = got && send_all(context, buf, count);
    if (!window) fio_free(buf);
    if (!sent) return 0;
    response->param_count = 3;
    response->param[0] = count;
    response->param[1] = (uint32_t)size;
    response->param[2] = (uint32_t)(size >> 32);
    return 1;
}

static int card_root(void)
{
    return !current_path[0] || (current_path[2] == '/' && current_path[3] == 0);
}

static int recv_exact(struct ptp_context *context, uint8_t *buf, int size)
{
    int offset;
    for (offset = 0; offset < size; )
    {
        int part = size - offset;
        if (part > 64 * 1024)
            part = 64 * 1024;
        if (context->recv_data(context->handle, buf + offset, (size_t)part, NULL, NULL))
            return 0;
        offset += part;
    }
    return 1;
}

static int discard_upload(struct ptp_context *context, int size)
{
    uint8_t *junk = rx_lines();
    while (size > 0)
    {
        int part = size > USBSTOR_RX ? USBSTOR_RX : size;
        if (context->recv_data(context->handle, junk, (size_t)part, NULL, NULL))
            return 0;
        size -= part;
    }
    return 1;
}

static int path_is_dir(void)
{
    struct fio_file *entry;
    struct fio_dirent *dirent;
    uint32_t size;
    if (!current_path[0] || !FIO_GetFileSize(current_path, &size))
        return 0;
    entry = alloc_fio_file();
    if (!entry)
        return 0;
    dirent = FIO_FindFirstEx(current_path, entry);
    if (IS_ERROR(dirent))
    {
        free(entry);
        return 0;
    }
    FIO_FindClose(dirent);
    free(entry);
    return 1;
}

/* Canon FIO_RemoveFile cannot remove an empty directory on 5D4.133.
 * Use the separate, nonrecursive rmdir entry verified by usbclean v2.
 * Never route a failed directory check to the regular unlink operation. */
static __attribute__((noinline)) int remove_directory(void)
{
    if (card_root()) return 0;
    struct fio_file *entry=alloc_fio_file();
    if (!entry) return 0;
    struct fio_dirent *dir=FIO_FindFirstEx(current_path,entry);
    if (IS_ERROR(dir)) { free(entry); return 0; }
    int empty=1;
    do {
        struct file_info info=convert_fio_file_info(entry);
        const char *s=info.name;
        if (!s[0]) continue;
        if (s[0]!='.' || (s[1] && (s[1]!='.' || s[2]))) { empty=0; break; }
    } while (!FIO_FindNextEx(dir,entry));
    FIO_FindClose(dir);
    free(entry);
    if (!empty) return 0;
#ifdef __arm__
    if (*(volatile uint16_t *)0xfe4946a2!=0xb5f8 ||
        *(volatile uint16_t *)0xfe4946a4!=0x4604) return 0;
    int (*remove_empty)(const char *)=(void *)0xfe4946a3;
    return remove_empty(current_path)==0;
#else
    return rmdir(current_path)==0;
#endif
}

static int make_dir(void)
{
    uint32_t size;
    if (card_root() || path_is_dir())
        return 0;
    if (!FIO_GetFileSize(current_path, &size))
        return 0;
    return FIO_CreateDirectory(current_path) == 0;
}

static int create_file(int truncate)
{
    FILE *file;
    uint32_t size;
    if (card_root() || path_is_dir())
        return 0;
    /* FIO_CreateFile first unlinks an existing path. Only allow that
     * destructive behavior for an explicit request to truncate to zero. */
    if ((!FIO_GetFileSize(current_path, &size)) != truncate)
        return 0;
    file = FIO_CreateFile(current_path);
    if (!file)
        return 0;
    FIO_CloseFile(file);
    return 1;
}

static int write_file(struct ptp_context *context)
{
    int size;
    int payload;
    uint32_t offset;
    uint8_t *buf;
    FILE *file;
    int ok = 0;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    size = context->get_data_size(context->handle);
    if (card_root() || size < 4 || size > (int)USBSTOR_CHUNK + 4)
    {
        if (size > 0 && size <= USBSTOR_CHUNK + 4) discard_upload(context, size);
        return 0;
    }
    buf = fio_malloc((unsigned int)size);
    if (!buf || !recv_exact(context, buf, size))
    {
        if (buf)
            fio_free(buf);
        else
            discard_upload(context, size);
        return 0;
    }
    memcpy(&offset, buf, 4);
    payload = size - 4;
    /* Never silently replace an existing file after an open error. */
    uint32_t existing;
    if (offset > 0xffffffffu - (uint32_t)payload ||
        FIO_GetFileSize(current_path, &existing) || offset > existing)
    {
        fio_free(buf);
        return 0;
    }
    file = FIO_OpenFile(current_path, O_RDWR | O_SYNC);
    if (file)
    {
        ok = (offset == 0 || FIO_SeekSkipFile(file, offset, SEEK_SET) == (int64_t)offset) &&
             (payload == 0 || FIO_WriteFile(file, buf + 4, (size_t)payload) == payload);
        FIO_CloseFile(file);
    }
    fio_free(buf);
    return ok;
}

static int truncate_file(struct ptp_context *context)
{
    uint32_t length;
    uint32_t size = 0;
    uint8_t *raw = rx_lines();
    int n;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    n = context->get_data_size(context->handle);
    if (n != 4 || card_root())
    {
        if (n > 0 && n <= USBSTOR_CHUNK) discard_upload(context, n);
        return 0;
    }
    if (!recv_exact(context, raw, 4))
        return 0;
    memcpy(&length, raw, 4);
    if (!FIO_GetFileSize(current_path, &size) && length == size)
        return 1;
    if (length != 0)
        return 0;
    return create_file(1);
}

/* On this port FIO_RenameFile delegates to copy + erase. An early EOF
 * must never turn into source deletion, so check sizes and compare the
 * closed copy byte-for-byte first. Non-atomic, requires free space. */
static int checked_move(const char *src, const char *dst, uint64_t size)
{
    /* The idle session window turns each O_SYNC copy step from 32 KiB
     * into 512 KiB. Nothing else uses it during this command. */
    unsigned half = USBSTOR_CHUNK / 2;
    uint8_t *scratch = NULL;
#ifdef USB_COMBINED
    if (read_window && !image_handle)
    {
        scratch = read_window;
        half = USBSTOR_WINDOW / 2;
    }
#endif
    uint8_t *owned = scratch ? NULL : fio_malloc(USBSTOR_CHUNK);
    if (!scratch) scratch = owned;
    if (!scratch) return 0;
    int ok = 1;
    for (int check = 0; check < 2 && ok; check++)
    {
        FILE *a = FIO_OpenFile(src, O_RDONLY | O_SYNC);
        FILE *b = !a ? NULL : check ? FIO_OpenFile(dst, O_RDONLY | O_SYNC) : FIO_CreateFile(dst);
        ok = a && b;
        uint64_t remaining = size;
        while (remaining && ok)
        {
            unsigned n = remaining < half ? (unsigned)remaining : half;
            ok = FIO_ReadFile(a, scratch, n) == (int)n;
            if (ok && check)
                ok = FIO_ReadFile(b, scratch + half, n) == (int)n &&
                     !memcmp(scratch, scratch + half, n);
            else if (ok)
                ok = FIO_WriteFile(b, scratch, n) == (int)n;
            remaining -= n;
        }
        if (b) FIO_CloseFile(b);
        if (a) FIO_CloseFile(a);
        uint64_t src_size, dst_size;
        ok = ok && !FIO_GetFileSize64(src, &src_size) && src_size == size &&
             !FIO_GetFileSize64(dst, &dst_size) && dst_size == size;
    }
    if (owned) fio_free(owned);
    /* Leave a partial destination for inspection after any media failure. */
    return ok && FIO_RemoveFile(src) == 0;
}

static int rename_paths(struct ptp_context *context)
{
    uint8_t *buf = rx_lines();
    static char src[120];
    static char dst[120];
    int size;
    int slen;
    int dlen;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    size = context->get_data_size(context->handle);
    if (size < 4 || size > USBSTOR_RENAME_MAX)
    {
        if (size > 0 && size <= USBSTOR_CHUNK) discard_upload(context, size);
        return 0;
    }
    if (!recv_exact(context, buf, size))
        return 0;
    slen = buf[0];
    if (slen < 2 || slen >= (int)sizeof(src) || 1 + slen >= size)
        return 0;
    dlen = buf[1 + slen];
    if (dlen < 2 || dlen >= (int)sizeof(dst) || 2 + slen + dlen != size)
        return 0;
    if (!path_ok(buf + 1, slen) || !path_ok(buf + 2 + slen, dlen))
        return 0;
    memcpy(src, buf + 1, slen);
    src[slen] = 0;
    memcpy(dst, buf + 2 + slen, dlen);
    dst[dlen] = 0;
    /* Current 5D4 FIO_RenameFile can be implemented as copy + erase.
     * Preserve existing destinations (including case aliases). */
    if (slen <= 3 || dlen <= 3 || src[0] != dst[0] ||
        src[slen-1] == '/' || dst[dlen-1] == '/') return 0;
    uint64_t before, after;
    if (FIO_GetFileSize64(src, &before) || !FIO_GetFileSize64(dst, &after))
        return 0;
    memcpy(current_path, dst, dlen + 1);
    int is_dir = path_is_dir();
    current_path[0] = 0;
    return !is_dir && checked_move(src, dst, before);
}

#ifdef USB_COMBINED
static void reject_upload(struct ptp_context *ctx, unsigned cmd)
{
    if ((cmd == 1 || cmd == USBSTOR_WRITE || cmd == USBSTOR_RENAME ||
         cmd == USBSTOR_TRUNC || cmd == 0x34) && ctx->get_data_size && ctx->recv_data)
    {
        int n = ctx->get_data_size(ctx->handle);
        if (n > 0 && n <= USBSTOR_CHUNK + 4) discard_upload(ctx, n);
    }
}

static int disk_transfer(struct ptp_context *ctx, unsigned cmd, struct ptp_msg *r)
{
    int result;
    if (cmd == 0x34 && ctx->get_data_size && ctx->recv_data)
    {
        int n = ctx->get_data_size(ctx->handle);
        if (n < 1 || n > USBSTOR_CHUNK) { reject_upload(ctx, cmd); return 0; }
        if (!recv_exact(ctx, read_window, n)) return 0;
        result = bot_out(&camera_disk, read_window, n);
    }
    else if (cmd > 0x50000000 && cmd <= 0x50000000 + USBSTOR_CHUNK)
    {
        result = bot_in(&camera_disk, read_window, cmd - 0x50000000);
        if (result > 0 && !send_all(ctx, read_window, result)) return 0;
    }
    else if (cmd == 0x35)
    {
        bot_reset(&camera_disk);
        result = 0;
    }
    else
    {
        reject_upload(ctx, cmd);
        return 0;
    }
    r->param[0] = (uint32_t)result;
    r->param[1] = image_fault;
    r->param_count = 2;
    return 1;
}
#endif

static int usbstor_handle(void *unused, struct ptp_context *context, uint32_t opcode,
                          uint32_t session, uint32_t transaction, uint32_t cmd,
                          uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    (void)p2; (void)p3; (void)p4; (void)p5;
    struct ptp_msg response = {
        .id = PTP_RC_GeneralError,
        .session = session,
        .transaction = transaction,
        .param_count = 0,
    };
    int ok = 0;
    int rc;
    (void)unused;
    (void)opcode;
    if (!context || !context->send_resp)
        return 1;
    if (busy)
        return context->send_resp(context->handle, &response);
#ifdef USB_COMBINED
    int version = usb_files_enter(cmd);
    if (!version)
    {
        /* A host may have already queued the data phase. */
        reject_upload(context, cmd);
        return context->send_resp(context->handle, &response);
    }
#endif
    busy = 1;
#ifdef USB_COMBINED
    /* A path change or any other command invalidates the stream. */
    if ((cmd >> 28) != 6) seq_close();
#endif
    if (cmd == 0)
    {
        response.param[0] = USBSTOR_MAGIC;
#ifdef USB_COMBINED
        response.param_count = 3;
        response.param[1] = version;
        response.param[2] = 1; /* explicit mount lease */
#else
        response.param_count = 2;
        response.param[1] = USBSTOR_VERSION;
#endif
        ok = 1;
    }
#ifdef USB_COMBINED
    else if (cmd == 5 || cmd == 7)
    {
        usb_files_release();
        disk_lease = cmd == 7;
        read_window = fio_malloc(USBSTOR_WINDOW);
        response.param_count = 2;
        response.param[0] = version;
        response.param[1] = read_window ? USBSTOR_WINDOW : USBSTOR_CHUNK;
        ok = 1;
    }
    else if (cmd == 6)
    {
        usb_files_release();
        ok = 1;
    }
    else if (disk_lease)
    {
        if (image_handle)
            ok = disk_transfer(context, cmd, &response);
        else if (cmd >= 0x30 && cmd <= 0x33)
            ok = image_open(cmd, version, &response);
        else reject_upload(context, cmd);
    }
    else if (cmd == 0x34)
        reject_upload(context, cmd);
    else if (cmd == 8 && read_window)
    {
        response.param_count = 1;
        response.param[0] = 0x60000000;
        ok = 1;
    }
    else if ((cmd >> 28) == 6)
        ok = seq_read(context, &response, cmd & 0x0fffffffu);
    else if ((cmd >> 28) == 4)
        ok = read_path(context, &response, cmd);
#endif
    else if (cmd == 1)
        ok = take_path(context);
    else if (cmd == 4)
        ok = stat_path(&response);
    else if (cmd == 2 || (cmd >> 28) == 2)
        ok = list_path(context, &response, cmd == 2 ? 0 : cmd & 0x0fffffffu);
    else if ((cmd >> 28) == 3)
        ok = read_path(context, &response, cmd);
    else if (cmd == USBSTOR_WRITE)
        ok = write_file(context);
    else if (cmd == USBSTOR_CREATE)
        ok = create_file(0);
    else if (cmd == USBSTOR_UNLINK)
    {
        uint32_t size;
        ok = !card_root() && !FIO_GetFileSize(current_path, &size) &&
             FIO_RemoveFile(current_path) == 0;
    }
    else if (cmd == USBSTOR_MKDIR)
        ok = make_dir();
    else if (cmd == USBSTOR_RMDIR)
        ok = remove_directory();
    else if (cmd == USBSTOR_RENAME)
        ok = rename_paths(context);
    else if (cmd == USBSTOR_TRUNC)
        ok = truncate_file(context);
    if (ok)
        response.id = PTP_RC_OK;
    rc = context->send_resp(context->handle, &response);
#ifdef USB_COMBINED
    if (rc) seq_close();
#endif
    busy = 0;
#ifdef USB_COMBINED
    usb_files_leave();
#endif
    return rc;
}

static int register_usbstor(void)
{
    canon_ptp_handler handler = NULL;
    int result = ptp_5d4_find_operation(USBSTOR_OPCODE, &handler);
    registered = (result == 0 && handler == usbstor_handle) ||
                 (result == 25 && ptp_5d4_add_operation(USBSTOR_OPCODE, usbstor_handle, 0) == 0);
    return registered;
}

#ifdef USB_COMBINED
int usb_files_register(void) { return register_usbstor(); }

int usb_files_remove(void)
{
    canon_ptp_handler handler = NULL;
    if (busy) return 0;
    if (registered && (ptp_5d4_find_operation(USBSTOR_OPCODE, &handler) != 0 ||
        handler != usbstor_handle || ptp_5d4_remove_operation(USBSTOR_OPCODE, 0) != 0))
        return 0;
    registered = 0;
    usb_files_release();
    return 1;
}
#else
static unsigned int usbstor_init(void)
{
    if (!is_camera("5D4", "1.3.3"))
        return 1;
    if (!register_usbstor())
        return 1;
    return 0;
}

static unsigned int usbstor_deinit(void)
{
    canon_ptp_handler handler = NULL;
    if (busy)
        return 1;
    if (registered &&
        ptp_5d4_find_operation(USBSTOR_OPCODE, &handler) == 0 &&
        handler == usbstor_handle)
        ptp_5d4_remove_operation(USBSTOR_OPCODE, 0);
    registered = 0;
    current_path[0] = 0;
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(usbstor_init)
    MODULE_DEINIT(usbstor_deinit)
MODULE_INFO_END()

#endif
