/* Runs the module's own task on files in the current folder: glue LOOK START LENGTH [stop] */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>
#define MENU_SELECT_FUNC(f) void f(void *priv, int delta)
#define MENU_UPDATE_FUNC(f) void f(void *entry, void *info)
#define MENU_SET_NAME(...) ((void)0)
#define MENU_SET_VALUE(...) (printf(__VA_ARGS__), puts(""))
#define MENU_SET_HELP(...) (printf(__VA_ARGS__), puts(""))
#define CONFIG_INT(n, v, d) int v = d
static int ml_shutdown_requested, RECORDING, power, inuse;
struct fio_file { uint32_t head[6]; struct dirent *e; char dir[64]; }; struct fio_dirent { int x; };
struct file_info { uint16_t mode; uint32_t size; uint64_t timestamp; char name[256]; };
static DIR *open_dir;
static const char *get_dcim_dir(void) { return "dcim"; }
static struct fio_file *alloc_fio_file(void) { return calloc(1, sizeof(struct fio_file)); }
static int FIO_FindNextEx(void *d, struct fio_file *f) { (void)d; f->e = readdir(open_dir); return !f->e; }
static struct fio_dirent *FIO_FindFirstEx(const char *n, struct fio_file *f)
{ static struct fio_dirent d __attribute__((aligned(8))); strcpy(f->dir, n); open_dir = opendir(n); if (!open_dir) return (void *)1; return FIO_FindNextEx(&d, f) ? (void *)1 : &d; }
static void FIO_FindClose(void *d) { (void)d; closedir(open_dir); }
static struct file_info convert_fio_file_info(struct fio_file *f)
{ struct file_info i = {0}; struct stat s; char p[400]; snprintf(p, 400, "%s/%s", f->dir, f->e->d_name); stat(p, &s); i.mode = S_ISDIR(s.st_mode) ? 0x10 : 0; i.timestamp = s.st_size; f->head[4] = s.st_mtime; strcpy(i.name, f->e->d_name); return i; }
static FILE *FIO_OpenFile(const char *n, int m) { (void)m; return fopen(n, "rb"); }
static FILE *FIO_CreateFile(const char *n) { return fopen(n, "wbx"); }
static int FIO_ReadFile(FILE *f, void *p, unsigned n) { return fread(p, 1, n, f); }
static int FIO_WriteFile(FILE *f, const void *p, unsigned n) { return fwrite(p, 1, n, f); }
static void FIO_CloseFile(FILE *f) { fclose(f); }
static int64_t FIO_SeekSkipFile(FILE *f, int64_t at, int w) { return fseeko(f, at, w) ? -1 : ftello(f); }
static int FIO_GetFileSize(const char *n, uint32_t *s) { struct stat t; if (stat(n, &t)) return -1; *s = t.st_size; return 0; }
static void FIO_RemoveFile(const char *n) { remove(n); }
static void *fio_malloc(unsigned n) { inuse++; return malloc(n); }
static void fio_free(void *p) { inuse--; free(p); }
static void *tmp_malloc(unsigned n) { return malloc(n); }
static void powersave_prohibit(void) { power++; }
static void powersave_permit(void) { power--; }
static int get_ms_clock(void) { return 0; }
#define NotifyBox(ms, ...) (printf(__VA_ARGS__), puts(""))
typedef void (*task_fn)(void *);
static int task_create_optional(const char *n, uint32_t p, uint32_t s, task_fn f, void *a) { (void)n; (void)p; (void)s; f(a); return 1; }
static int menu_get_value_from_script(const char *a, const char *b) { (void)a; (void)b; return 0; }
static int menu_set_value_from_script(const char *a, const char *b, int v) { (void)a; (void)b; (void)v; return 1; }
#define MENU_SET_ICON(a, b) ((void)0)
#include "body.h"
int main(int c, char **a)
{
    mode = atoi(a[1]); start_s = atoi(a[2]); length_s = atoi(a[3]);
    if (c > 4) RECORDING = 1;
    make(0, 0); make_update(0, 0);
    return busy || power || inuse;
}
