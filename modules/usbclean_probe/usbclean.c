#ifndef TEST_CLEAN
#include "dryos.h"
#include "fio-ml.h"
#include "mem.h"
#include <string.h>
#endif
const uint32_t rawprobe_abi=1;
static int attempted;
void rawprobe_run(uint32_t r[4])
{
    static const char folder[]="B:/UTA7F942";
    r[0]=0x524d4431;
    r[1]=1; r[2]=r[3]=0;
    if (attempted) return;
    attempted=1;
#ifndef TEST_CLEAN
    if (*(volatile uint16_t *)0xfe4946a2!=0xb5f8 || *(volatile uint16_t *)0xfe4946a4!=0x4604) return;
    int (*remove_empty)(const char *)=(void *)0xfe4946a3;
#endif
    struct fio_file *f=alloc_fio_file();
    if (!f) return;
    struct fio_dirent *d=FIO_FindFirstEx(folder,f);
    if (IS_ERROR(d)) {free(f);return;}
    int empty=1;
    do {
        struct file_info info=convert_fio_file_info(f);
        const char *s=info.name;
        /* The combined card enumerator also skips zero-length entries. */
        if (!s[0]) continue;
        if (s[0]!='.' || (s[1] && (s[1]!='.' || s[2]))) {empty=0;r[2]=(unsigned char)s[0];r[3]=info.mode;break;}
    } while (!FIO_FindNextEx(d,f));
    FIO_FindClose(d);
    free(f);
    r[1]=2;
    if (!empty) return;
    r[1]=3;
    r[2]=remove_empty(folder);
    r[3]=1;
}
