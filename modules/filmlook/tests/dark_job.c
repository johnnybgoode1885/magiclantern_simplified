/* Invoke the real card/decoder sequence. No camera code or file writes to
 * the source directory. The caller supplies an empty output directory. */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "dark_print.h"
#include "../dark_names.h"
enum { SRM_BYTES=0x3458000, UILOCK_SHUTTER=1 };
static unsigned progress,number,icu_uilock,decodes,creates,removes;
static int srm_pending=-1,fail,stopped;
static char saved[64];
static struct card_info {int slot;} card;
static uintptr_t srm_block[2][2];
static const char *rawname,*packedname;
#define UNCACHEABLE(a) ((void *)(uintptr_t)(a))
#define CACHEABLE(a) UNCACHEABLE(a)
#define get_ms_clock() ((void)0)
#define get_shooting_card() (&card)
#define FIO_CloseFile fclose
#define FIO_SeekSkipFile(f,a,w) (fseek(f,a,w)?UINT32_MAX:(a))
#define FIO_ReadFile(f,p,n) ((int)fread(p,1,n,f))
#define FIO_CreateDirectory(p) 0
#define get_card_free_bytes(c,p) (*(p)=100u<<20,1)
#define chip_free() (fail!=1)
#define chip_ready() 1
#define dark_sync() ((void)0)
static int photo_stopped(void) {return stopped;}
static int srm_take(int n) {icu_uilock=1; return fail==2?1:n;}
static int chip_start(uintptr_t in,unsigned n,uintptr_t out,unsigned wide)
{
    assert(in==srm_block[0][0] && out==srm_block[1][0] && n>10000 && !wide);
    decodes++;
    return fail!=3;
}
static int chip_wait(void)
{
    if (fail==4) return 0;
    FILE *f=fopen(packedname,"rb"); assert(f);
    assert(!fseek(f,sizeof(struct cr2_photo),SEEK_SET));
    assert(fread((void *)srm_block[1][0],1,DARK_BYTES,f)==DARK_BYTES);
    fclose(f);
    return 1;
}
struct fio_file {uint32_t fields[6];};
struct fio_dirent {unsigned index;};
static struct fio_dirent dir;
static struct fio_file *alloc_fio_file(void) {return calloc(1,sizeof(struct fio_file));}
static struct fio_dirent *FIO_FindFirstEx(const char *p,struct fio_file *f) {dir.index=0;return &dir;}
static int FIO_FindNextEx(struct fio_dirent *d,struct fio_file *f) {f->fields[4]++;return ++d->index>=3;}
static void FIO_FindClose(struct fio_dirent *d) {}
struct file_info {int mode;const char *name;};
static struct file_info convert_fio_file_info(struct fio_file *f)
{
    const char *names[]={"TEST0011.CR2","TEST0012.CR2","TEST0013.JPG"};
    return (struct file_info){0,names[dir.index]};
}
static const char *local(const char *path)
{
    if (!strcmp(path,"B:/DCIM/100EOS5D/TEST0012.CR2")) return rawname;
    assert(!strncmp(path,"B:/DARKROOM/TEST0012/",21));
    return path+21;
}
static int FIO_GetFileSize(const char *path,uint32_t *n)
{
    struct stat st;
    if (stat(local(path),&st)) return -1;
    *n=st.st_size;
    return 0;
}
static FILE *FIO_OpenFile(const char *path,int flags)
{
    if (flags==O_RDONLY) return fopen(local(path),"rb");
    assert(flags==(O_WRONLY|O_CREAT|O_EXCL|O_SYNC));
    creates++;
    return fopen(local(path),"wbx");
}
static int FIO_WriteFile(FILE *f,const void *p,unsigned n)
{
    if (fail==5) return -1;
    if (fail==6) stopped=1;
    return fwrite(p,1,n,f);
}
static void FIO_RemoveFile(const char *path)
{
    assert(!strcmp(local(path),"F01_0003.JPG"));
    assert(!remove(local(path)));
    removes++;
}
#include "../dark_job.h"

static int run(int error,unsigned stock)
{
    struct dark_job *j=calloc(1,sizeof(*j));
    assert(j);
    active=j;fail=error;stopped=0;
    j->card=&card;j->settings.index=stock;j->requested=number;
    print_setup(&j->frame,stock,j->grid); j->name=stocks[stock].name;
    strcpy(j->dir,"B:/DCIM/100EOS5D");
    j->io=malloc(IO_BYTES);
    const char *problem=dark_develop(j);
    if (j->file) fclose(j->file);
    free(j->io);free(j);active=NULL;
    printf("%d: %s\n",error,problem?problem:saved);
    return problem==NULL;
}
int main(int argc,char **argv)
{
    assert(argc==3);
    rawname=argv[1];packedname=argv[2];
    struct dark_source s={0};
    dark_consider(&s,"TEST1234.CR2",1,1234);
    dark_consider(&s,"ABCD1234.CR2",2,1234);
    assert(s.ambiguous);
    for (int i=0;i<2;i++) {
        srm_block[i][0]=(uintptr_t)malloc(SRM_BYTES);
        srm_block[i][1]=SRM_BYTES;
        assert(srm_block[i][0]);
    }
    for (int i=1;i<=4;i++) assert(!run(i,0) && !creates);
    assert(decodes==2 && number==12);
    assert(run(0,0) && !strcmp(local(saved),"F01_0001.JPG"));
    assert(run(0,7) && !strcmp(local(saved),"F08_0001.JPG"));
    assert(run(0,0) && !strcmp(local(saved),"F01_0002.JPG"));
    assert(!run(5,0) && !run(6,0) && removes==2);
    for (int i=0;i<2;i++) free((void *)srm_block[i][0]);
}
