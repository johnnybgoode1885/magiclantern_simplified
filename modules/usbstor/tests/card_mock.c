/* Host-only FIO shims. Compiled into the offline test inside a disposable
 * directory, with A: and B: as local subdirectories. No USB interface. */
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define USB_COMBINED
#define IS_ERROR(x) (!(x))
#define PTP_RC_OK 0x2001
#define PTP_RC_GeneralError 0x2002
#define ATTR_DIRECTORY 0x10
struct ptp_msg { uint32_t id, session, transaction, param_count, param[5]; };
struct ptp_context {
    void *handle;
    int (*send_data)(void *, void *, int, int, int, int, int);
    int (*recv_data)(void *, void *, size_t, void *, void *);
    int (*send_resp)(void *, struct ptp_msg *);
    int (*get_data_size)(void *);
};
struct file_info { int mode; uint32_t timestamp; char name[128]; };
struct fio_file { struct file_info info; };
struct fio_dirent { DIR *dir; };
#define alloc_fio_file() calloc(1, sizeof(struct fio_file))
#define convert_fio_file_info(f) ((f)->info)
#define fio_free free
static int no_window, fail_open;
static void *fio_malloc(unsigned size)
{
    return size == (1u << 20) && no_window ? NULL : malloc(size);
}
static int FIO_GetFileSize(const char *p, uint32_t *n)
{
    struct stat st;
    if (stat(p, &st) || !S_ISREG(st.st_mode)) return -1;
    *n = st.st_size;
    return 0;
}
static int FIO_GetFileSize64(const char *p, uint64_t *n)
{
    struct stat st;
    if (stat(p, &st) || !S_ISREG(st.st_mode)) return -1;
    if (strstr(p, "NOSIZE")) return -1;
    *n = st.st_size;
    return 0;
}
static int FIO_FindNextEx(struct fio_dirent *de, struct fio_file *f)
{
    struct dirent *e = readdir(de->dir);
    if (!e) return -1;
    assert(strlen(e->d_name) < sizeof(f->info.name));
    strcpy(f->info.name, e->d_name);
    f->info.mode = e->d_type == DT_DIR ? ATTR_DIRECTORY : 0;
    return 0;
}
static struct fio_dirent *FIO_FindFirstEx(const char *p, struct fio_file *f)
{
    static struct fio_dirent de;
    de.dir = opendir(p);
    if (!de.dir) return NULL;
    assert(!FIO_FindNextEx(&de, f));
    return &de;
}
static void FIO_FindClose(struct fio_dirent *de) { closedir(de->dir); }
#define FIO_OpenFile(p,mode) (fail_open == 1 ? NULL : fopen(p, (mode) & O_RDWR ? "r+b" : "rb"))
#define FIO_CreateFile(p) fopen(p, "wb")
#define FIO_SeekSkipFile(f,x,m) (fseeko(f,x,m) ? -1L : ftello(f))
#define FIO_ReadFile(f,b,n) ((int)fread(b,1,n,f))
static int FIO_WriteFile(FILE *f, void *b, size_t n)
{
    if (fail_open == 2) return (int)fwrite(b, 1, n / 2, f);
    if (fail_open == 3 && n) ((uint8_t *)b)[0] ^= 1;
    return (int)fwrite(b, 1, n, f);
}
#define FIO_CloseFile fclose
#define FIO_RemoveFile remove
#define FIO_CreateDirectory(p) mkdir(p, 0700)
#define FIO_RenameFile rename
#include "../usbstor.c"

typedef canon_ptp_handler handler;
int ptp_5d4_find_operation(uint32_t op, handler *h) { (void)op; (void)h; return 25; }
int ptp_5d4_add_operation(uint32_t op, handler h, int n) { (void)op; (void)h; (void)n; return 0; }
int ptp_5d4_remove_operation(uint32_t op, int n) { (void)op; (void)n; return 0; }

static int mounted, can_write;
void usb_files_leave(void) {}
int usb_files_enter(unsigned cmd)
{
    if ((cmd == 5 || cmd == 7) && mounted) return 0;
    if (cmd == 5 || cmd == 7) mounted = 1;
    if (cmd == 6) can_write = mounted = 0;
    if (cmd >= 0x11 && cmd <= 0x17 && (!mounted || !can_write)) return 0;
    return can_write ? 2 : 1;
}

struct transfer {
    uint32_t params[5];
    int code, count, n, remaining;
    uint8_t data[1<<20];
    const uint8_t *source;
};

static int send_data(void *handle, void *buf, int n, int total, int a, int b, int c)
{
    struct transfer *t = handle;
    assert(!a && !b && !c && total == n && t->n == 0 && (size_t)n <= sizeof(t->data));
    memcpy(t->data, buf, n);
    t->n = n;
    return 0;
}
static int recv_data(void *handle, void *buf, size_t n, void *a, void *b)
{
    struct transfer *t = handle;
    assert(!a && !b && n <= (size_t)t->remaining);
    memcpy(buf, t->source, n);
    t->remaining -= n;
    t->source += n;
    return 0;
}
static int reply(void *handle, struct ptp_msg *msg)
{
    struct transfer *t = handle;
    t->code = msg->id;
    t->count = msg->param_count;
    memcpy(t->params, msg->param, t->count * 4);
    return 0;
}
static int data_size(void *handle) { return ((struct transfer *)handle)->remaining; }
void options(int rw, int low, int fault) { can_write = rw; no_window = low; fail_open = fault; }
void execute(unsigned cmd, const void *data, int size, struct transfer *t)
{
    t->source = data;
    t->remaining = size;
    t->n = 0;
    struct ptp_context ctx = {t, send_data, recv_data, reply, data_size};
    assert(!usbstor_handle(NULL, &ctx, USBSTOR_OPCODE, 1, 1, cmd, 0, 0, 0, 0));
    assert(t->remaining == 0);
}
