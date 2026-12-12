#include "../../src/rom_guard_5d4.h"
#include "dryos.h"
#include "module.h"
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

extern int ptp_5d4_find_operation(uint32_t opcode, int (**handler)(void *, struct ptp_context *, uint32_t, uint32_t, uint32_t, uint32_t));
extern int ptp_5d4_add_operation(uint32_t opcode, int (*handler)(void *, struct ptp_context *, uint32_t, uint32_t, uint32_t, uint32_t), int notify);
extern int ptp_5d4_remove_operation(uint32_t opcode, int notify);

static int registered;
static volatile int busy;
static char current_path[120];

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

static int path_ok(const uint8_t *text, int length)
{
    int i;
    if (length < 2 || length >= (int)sizeof(current_path))
        return 0;
    if ((text[0] != 'A' && text[0] != 'B') || text[1] != ':')
        return 0;
    if (length > 2 && text[2] != '/')
        return 0;
    for (i = 0; i < length; i++)
    {
        if (text[i] < 0x20 || text[i] >= 0x7f || text[i] == '\\')
            return 0;
        if (i + 1 < length && text[i] == '.' && text[i + 1] == '.')
            return 0;
    }
    return 1;
}

static void remember_path(const uint8_t *text, int length)
{
    if (length == 2)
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

static int take_path(struct ptp_context *context)
{
    uint8_t text[sizeof(current_path)];
    int size;
    int offset;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    size = context->get_data_size(context->handle);
    if (size < 2 || size >= (int)sizeof(text))
        return 0;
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

static int stat_path(struct ptp_msg *response)
{
    struct fio_file *entry;
    struct fio_dirent *dirent;
    uint32_t size = 0;
    if (!current_path[0])
        return 0;
    if (!FIO_GetFileSize(current_path, &size))
    {
        response->param_count = 3;
        response->param[0] = size;
        response->param[1] = 2;
        response->param[2] = 0;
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

static int list_path(struct ptp_context *context, struct ptp_msg *response)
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
        char child[240];
        uint32_t size = 0;
        uint32_t stamp;
        uint8_t kind;
        while (nlen < 100 && info.name[nlen])
            nlen++;
        if (!nlen || nlen == 100 ||
            (info.name[0] == '.' && (nlen == 1 || (nlen == 2 && info.name[1] == '.'))))
        {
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
            !FIO_GetFileSize(child, &size))
            ;
        else
            size = 0;
        stamp = (uint32_t)info.timestamp;
        buf[pos] = kind;
        buf[pos + 1] = (uint8_t)nlen;
        buf[pos + 2] = 0;
        buf[pos + 3] = 0;
        memcpy(buf + pos + 4, &size, 4);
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
    uint32_t offset;
    uint32_t size = 0;
    uint32_t count;
    uint8_t *buf;
    FILE *file;
    int got;
    if (!current_path[0] || !context->send_data)
        return 0;
    if (index > 0xffffffffu / USBSTOR_CHUNK)
        return 0;
    offset = index * USBSTOR_CHUNK;
    if (FIO_GetFileSize(current_path, &size) || offset >= size)
        return 0;
    count = size - offset;
    if (count > USBSTOR_CHUNK)
        count = USBSTOR_CHUNK;
    buf = fio_malloc(count);
    if (!buf)
        return 0;
    file = FIO_OpenFile(current_path, O_RDONLY | O_SYNC);
    if (!file)
    {
        fio_free(buf);
        return 0;
    }
    got = FIO_SeekSkipFile(file, offset, SEEK_SET) == (int64_t)offset &&
          FIO_ReadFile(file, buf, count) == (int)count;
    FIO_CloseFile(file);
    if (!got || !send_all(context, buf, count))
    {
        fio_free(buf);
        return 0;
    }
    fio_free(buf);
    response->param_count = 2;
    response->param[0] = count;
    response->param[1] = size;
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
    uint8_t junk[512];
    while (size > 0)
    {
        int part = size > (int)sizeof(junk) ? (int)sizeof(junk) : size;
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

static int make_dir(void)
{
    uint32_t size;
    if (card_root() || path_is_dir())
        return 0;
    if (!FIO_GetFileSize(current_path, &size))
        return 0;
    return FIO_CreateDirectory(current_path) == 0;
}

static int create_file(void)
{
    FILE *file;
    if (card_root() || path_is_dir())
        return 0;
    FIO_RemoveFile(current_path);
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
    if (!context->get_data_size || !context->recv_data || card_root())
        return 0;
    size = context->get_data_size(context->handle);
    if (size < 4 || size > (int)USBSTOR_CHUNK + 4)
        return size > 0 ? discard_upload(context, size) && 0 : 0;
    buf = fio_malloc((unsigned int)size);
    if (!buf || !recv_exact(context, buf, size))
    {
        if (buf)
            fio_free(buf);
        return 0;
    }
    memcpy(&offset, buf, 4);
    payload = size - 4;
    file = FIO_OpenFile(current_path, O_RDWR | O_SYNC);
    if (!file && offset == 0 && !path_is_dir())
        file = FIO_CreateFile(current_path);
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
    uint8_t raw[4];
    int n;
    if (!context->get_data_size || !context->recv_data || card_root())
        return 0;
    n = context->get_data_size(context->handle);
    if (n != 4)
        return n > 0 ? discard_upload(context, n) && 0 : 0;
    if (!recv_exact(context, raw, 4))
        return 0;
    memcpy(&length, raw, 4);
    if (!FIO_GetFileSize(current_path, &size) && length == size)
        return 1;
    if (length != 0)
        return 0;
    return create_file();
}

static int rename_paths(struct ptp_context *context)
{
    uint8_t buf[240];
    char src[120];
    char dst[120];
    int size;
    int slen;
    int dlen;
    if (!context->get_data_size || !context->recv_data)
        return 0;
    size = context->get_data_size(context->handle);
    if (size < 4 || size > (int)sizeof(buf))
        return size > 0 ? discard_upload(context, size) && 0 : 0;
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
    if ((src[2] == '/' && src[3] == 0) || (dst[2] == '/' && dst[3] == 0))
        return 0;
    return FIO_RenameFile(src, dst) == 0;
}

static int usbstor_handle(void *unused, struct ptp_context *context, uint32_t opcode,
                          uint32_t session, uint32_t transaction, uint32_t cmd)
{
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
    busy = 1;
    if (cmd == 0)
    {
        response.param_count = 2;
        response.param[0] = USBSTOR_MAGIC;
        response.param[1] = USBSTOR_VERSION;
        ok = 1;
    }
    else if (cmd == 1)
        ok = take_path(context);
    else if (cmd == 4)
        ok = stat_path(&response);
    else if (cmd == 2)
        ok = list_path(context, &response);
    else if ((cmd >> 28) == 3)
        ok = read_path(context, &response, cmd);
    else if (cmd == USBSTOR_WRITE)
        ok = write_file(context);
    else if (cmd == USBSTOR_CREATE)
        ok = create_file();
    else if (cmd == USBSTOR_UNLINK)
        ok = !card_root() && !path_is_dir() && FIO_RemoveFile(current_path) == 0;
    else if (cmd == USBSTOR_MKDIR)
        ok = make_dir();
    else if (cmd == USBSTOR_RMDIR)
        ok = !card_root() && path_is_dir() && FIO_RemoveFile(current_path) == 0;
    else if (cmd == USBSTOR_RENAME)
        ok = rename_paths(context);
    else if (cmd == USBSTOR_TRUNC)
        ok = truncate_file(context);
    if (ok)
        response.id = PTP_RC_OK;
    rc = context->send_resp(context->handle, &response);
    busy = 0;
    return rc;
}

static int register_usbstor(void)
{
    int (*handler)(void *, struct ptp_context *, uint32_t, uint32_t, uint32_t, uint32_t) = NULL;
    int result = ptp_5d4_find_operation(USBSTOR_OPCODE, &handler);
    registered = (result == 0 && handler == usbstor_handle) ||
                 (result == 25 && ptp_5d4_add_operation(USBSTOR_OPCODE, usbstor_handle, 0) == 0);
    return registered;
}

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
    int (*handler)(void *, struct ptp_context *, uint32_t, uint32_t, uint32_t, uint32_t) = NULL;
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
