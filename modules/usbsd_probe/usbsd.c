#include "dryos.h"
#include "fio-ml.h"
#include "mem.h"
#include <string.h>
const uint32_t rawprobe_abi=1;
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
static int attempted;
static unsigned le(const unsigned char *p)
{
    return p[0]|p[1]<<8|p[2]<<16|(unsigned)p[3]<<24;
}
void rawprobe_run(uint32_t r[4])
{
    unsigned d=W(0x4c44c);
    r[0]=0x53440000; r[1]=d; r[2]=W(0x9444); r[3]=0;
    if (attempted++ || d!=r[2] || d<0x10000 || d>=0x1ffff000 || (d&3)) return;
    r[0]++;
    r[2]=W(d);r[3]=W(d+4);
    if (r[2]!=0xfe273321 || r[3]!=0xfe2734e3) return;
    int (*mounted)(const char *)=(void *)0xfe494fa5;
    r[0]++;
    r[1]=W(d+0x60);r[2]=W(d+0x64);r[3]=W(d+0x28);
    if (r[3]!=512 || !mounted("B:/")) return;
    unsigned char *p=fio_malloc(2048);
    if (!p) return;
    memset(p,0,1024);
    int (*read_sd)(unsigned,void*,unsigned,unsigned)=(void*)0xfe273321;
    int rc=read_sd(d,p,0,1);
    r[0]+=1+((rc&255)<<8);
    r[2]=le(p+454); r[3]=le(p+458);
    if (p[510]==85 && p[511]==170) r[0]|=0x80;
    if (rc==1 && r[2] && r[2]<r[1] && read_sd(d,p+512,r[2],1)==1 && p[1022]==85 && p[1023]==170)
        r[0]|=0x40;
    if (r[0]==0x534401c3 && r[1]-r[2]==r[3] && W(d+0x64)==r[2])
    {
        int (*release_sd)(unsigned)=(void*)0xfe231b37;
        int (*restore_sd)(unsigned,unsigned,unsigned)=(void*)0xfe231693;
        unsigned a=W(d+0x78)&255,b=W(d+0xa0); uint32_t size=0;
        r[0]=0x53450000; r[1]=a; r[2]=b; r[3]=0;
        if (!FIO_GetFileSize("B:/ML/MODULES/rawusb.mo",&size) && size==86020 && a<=1 && b<=1)
        {
            r[0]|=1;
            if (!release_sd(1))
            {
                r[0]|=2;
                msleep(250);
                for (unsigned i=0;i<25 && mounted("B:/");i++) msleep(20);
                if (!mounted("B:/")) r[0]|=4;
                r[1]=W(0x4c44c); r[2]=r[3]=0;
                if (W(0x9444)==d && W(d)==0xfe273321 && W(d+0x28)==512)
                {
                    r[0]|=8; r[2]=W(d+96); r[3]=W(d+100);
                    if ((r[0]&4) && read_sd(d,p+1024,0,1)==1 &&
                        read_sd(d,p+1536,le(p+454),1)==1 && !memcmp(p,p+1024,1024))
                        r[0]|=16;
                }
                if (!restore_sd(1,a,b))
                {
                    r[0]|=32;
                    msleep(300);
                    for (unsigned i=0;i<200 && !mounted("B:/");i++) msleep(20);
                    if (mounted("B:/"))
                    {
                        r[0]|=64;
                        if (!FIO_GetFileSize("B:/ML/MODULES/rawusb.mo",&size) && size==86020)
                        {r[0]|=128;}
                    }
                }
            }
        }
    }
    fio_free(p);
}
