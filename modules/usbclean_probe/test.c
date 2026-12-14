#define TEST_CLEAN
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
struct file_info{int mode;char name[20];};
struct fio_file{struct file_info i;};
struct fio_dirent{int n;} dir;
static int busy,removed;
#define alloc_fio_file() calloc(1,sizeof(struct fio_file))
#define IS_ERROR(x) (!(x))
#define convert_fio_file_info(f) ((f)->i)
static struct fio_dirent *FIO_FindFirstEx(const char *p,struct fio_file *f)
{
    assert(!strcmp(p,"B:/UTA7F942"));
    strcpy(f->i.name,".");dir.n=0;return &dir;
}
static int FIO_FindNextEx(struct fio_dirent *d,struct fio_file *f)
{
    if (++d->n==1) {strcpy(f->i.name,"..");return 0;}
    if (d->n==2) { f->i.name[0]=0;return 0; }
    if (busy) {strcpy(f->i.name,".hidden");return 0;}
    return -1;
}
static void FIO_FindClose(struct fio_dirent *d){assert(d==&dir);}
static int remove_empty(const char *p){assert(!strcmp(p,"B:/UTA7F942"));removed++;return 0;}
#include "usbclean.c"
int main(void)
{
    uint32_t r[4];
    busy=1;rawprobe_run(r);assert(!removed && r[1]==2);
    busy=attempted=0;rawprobe_run(r);assert(removed==1 && r[1]==3 && r[2]==0 && r[3]==1);
    rawprobe_run(r);assert(removed==1 && r[1]==1);
}
