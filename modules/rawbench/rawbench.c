/* Explicit foreground test only. Never borrow capture buffers or program hardware. */
#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <fio-ml.h>
#include <string.h>

#define MIB (1u<<20)
static struct semaphore *lock;
static int card_slot, tail_size;
static const unsigned sizes[]={4096,65536,MIB,4*MIB,8*MIB,16*MIB,32*MIB};

static void sweep(int storage, int tail)
{
    if (take_semaphore_now(lock)) return;
    const char *result="Stop Live View and recording";
    void *mem=NULL;
    FILE *file=NULL;
    char name[48];
    uint64_t available;
    unsigned open_us=0, close_us=0, count=0, timer=0;
    /* 100 samples per alignment. Recreate the temporary file every 50
     * writes to keep even the largest sweep below 2 GiB per file. */
    struct { unsigned size, offset, us, ok; } rows[200];
    const unsigned selected = sizes[tail_size];
    const unsigned segment = tail ? 50*selected : 245*MIB;
    struct card_info *card=get_card(card_slot ? CARD_B : CARD_A);
    if (lv || RECORDING) goto done;
    if (storage)
    {
        result="Insufficient free space";
        if (!card || !get_card_free_bytes(card,&available) || available < 267ull*MIB+segment) goto done;
        snprintf(name,sizeof(name),"%s:/RB54.TMP",card->drive_letter);
        uint32_t existing;
        result="RB54.TMP exists";
        if (!FIO_GetFileSize(name,&existing)) goto done;
    }
    NotifyBox(30000,"RAW bench: keep LV off. MENU to cancel.");
    unsigned limit=tail ? selected : storage ? 32*MIB : 4*MIB;
    for (;limit>=(tail ? selected : MIB);limit/=2)
    {
        mem=fio_malloc(limit*(storage ? 1 : 2)+8192);
        if (mem) break;
    }
    result="No benchmark memory";
    if (!mem) goto done;
    uint8_t *src=(uint8_t *)(((uintptr_t)mem+4095)&~(uintptr_t)4095);
    memset(src,0x5a,limit+512);
    uint8_t *dst=storage ? NULL : src+limit+512;
    uint32_t t=get_us_clock();
    for (int i=0;i<1000;i++) (void)get_us_clock();
    timer=(uint32_t)get_us_clock()-t;
    if (lv || RECORDING) { result="Cancelled"; goto done; }
    result="OK";
    for (unsigned pass=0;pass<4;pass++)
    {
        if (storage && !file)
        {
            if (lv || RECORDING || gui_menu_shown()) { result="Cancelled"; goto finish; }
            uint32_t existing;
            if (!FIO_GetFileSize(name,&existing)) { result="RB54.TMP exists"; goto finish; }
            t=get_us_clock();
            file=FIO_OpenFile(name,O_CREAT|O_EXCL|O_WRONLY|O_SYNC);
            open_us+=(uint32_t)get_us_clock()-t;
            if (!file) { result="Exclusive create failed"; goto finish; }
        }
        for (unsigned j=0;j<(tail ? 50 : COUNT(sizes));j++)
        {
            unsigned n=tail ? selected : sizes[(pass&1) ? COUNT(sizes)-1-j : j];
            if (n>limit) continue;
            if (lv || RECORDING || gui_menu_shown()) { result="Cancelled"; goto finish; }
            unsigned offset=tail ? ((j+pass)&1)*512 : (pass>=2 ? 512 : 0);
            t=get_us_clock();
            int ok;
            if (storage) ok=FIO_WriteFile(file,src+offset,n)==(int)n;
            else
            {
                memcpy(dst,src+offset,n);
                __asm__ volatile ("" ::: "memory");
                ok=1;
            }
            unsigned elapsed=(uint32_t)get_us_clock()-t;
            if (!storage) ok=!memcmp(dst,src+offset,n);
            rows[count++]=(typeof(rows[0])){n,offset,elapsed,ok};
            if (!ok) { result="Transfer failed"; goto finish; }
        }
        if (tail && file)
        {
            t=get_us_clock();
            FIO_CloseFile(file);
            close_us+=(uint32_t)get_us_clock()-t;
            file=NULL;
            if (FIO_RemoveFile(name)) { result="Check RB54.TMP"; goto finish; }
        }
    }
finish:
    if (file)
    {
        t=get_us_clock();
        FIO_CloseFile(file);
        close_us+=(uint32_t)get_us_clock()-t;
        if (FIO_RemoveFile(name)) result="Check RB54.TMP";
    }
    if (!RECORDING)
    {
        FILE *log=FIO_CreateFileOrAppend("ML/LOGS/RAWBENCH.LOG");
        if (!log) { result="No log"; goto done; }
        my_fprintf(log,"RB1 %s %s %u %u %u %u %u\n",storage?"write":"copy",
                   storage?card->drive_letter:"RAM",limit,timer,open_us,close_us,count);
        for (unsigned i=0;i<count;i++)
            my_fprintf(log,"RBS %u %u %u %u\n",rows[i].size,rows[i].offset,rows[i].us,rows[i].ok);
        my_fprintf(log,"RBEND %s\n",result);
        FIO_CloseFile(log);
    }
done:
    if (mem) fio_free(mem);
    NotifyBox(5000,"RAW bench: %s (%d samples)",result,count);
    give_semaphore(lock);
}
static void write_test(int arg) { (void)arg; sweep(1,0); }
static void copy_test(int arg) { (void)arg; sweep(0,0); }
static void tail_test(int arg) { (void)arg; sweep(1,1); }
#include "copy.h"
/* Alternate test order to spread scheduler noise across both kernels. */
static void compare_copy(int arg)
{
    (void)arg;
    if (take_semaphore_now(lock)) return;
    const char *result="No RAM or camera busy";
    unsigned live=!!lv, n=0, elapsed[2][100];
    unsigned *src=NULL;
    if (RECORDING) goto done;
    src=fio_malloc(2*65536);
    if (!src) goto done;
    unsigned *dst=src+16384;
    for (unsigned i=0;i<16384;i++) src[i]=1+i*31337u;
    for (;n<100;n++)
    {
        for (unsigned j=0;j<2;j++)
        {
            if (RECORDING || live!=!!lv || gui_menu_shown()) { result="Cancelled"; goto done; }
            unsigned arm=(j+n)&1;
            memset(dst,0,65536);
            uint32_t start=get_us_clock();
            if (arm) rb_copy_arm(dst,src,65536);
            else rb_copy_c(dst,src,65536);
            elapsed[arm][n]=(uint32_t)get_us_clock()-start;
            if (memcmp(dst,src,65536)) { result="Copy mismatch"; goto done; }
        }
        if (!(n%10)) msleep(10);
    }
    if (RECORDING) goto done;
    FILE *log=FIO_CreateFileOrAppend("ML/LOGS/RAWBENCH.LOG");
    if (!log) { result="No log"; goto done; }
    for (unsigned arm=0;arm<2;arm++)
    {
        my_fprintf(log,"RB1 %s %s 65536 0 0 0 100\n",arm?"arm":"c",live?"LV":"idle");
        for (unsigned i=0;i<100;i++)
            my_fprintf(log,"RBS 65536 0 %u 1\n",elapsed[arm][i]);
        my_fprintf(log,"RBEND OK\n");
    }
    FIO_CloseFile(log);
    result="OK";
done:
    if (src) fio_free(src);
    NotifyBox(4000,"C vs ARM: %s",result);
    give_semaphore(lock);
}
static struct menu_entry entries[]={
    {
        .name="RAW benchmarks", .select=menu_open_submenu,
        .children=(struct menu_entry[]){
            {.name="Test card",.priv=&card_slot,.max=1,.choices=CHOICES("CF","SD")},
            {.name="Write sweep",.select=run_in_separate_task,.priv=write_test,
             .help="Writes up to 245 MiB to RB54.TMP then removes it. LV off."},
            {.name="Latency size",.priv=&tail_size,.max=6,
             .choices=CHOICES("4 KiB","64 KiB","1 MiB","4 MiB","8 MiB","16 MiB","32 MiB")},
            {.name="Write latency",.select=run_in_separate_task,.priv=tail_test,
             .help="200 writes of selected size. Up to 6.25 GiB. MENU cancels.",
             .help2="100 per alignment. Uses four temporary files in sequence."},
            {.name="RAM copy sweep",.select=run_in_separate_task,.priv=copy_test,
             .help="Uncached buffers. Results in ML/LOGS/RAWBENCH.LOG."},
            {.name="C vs ARM copy",.select=run_in_separate_task,.priv=compare_copy,
             .help="100 verified copies per kernel. Compare LV on and off."},
            MENU_EOL
        }
    }
};
static unsigned int rawbench_init(void)
{
    if (!is_camera("5D4","1.3.3")) return 1;
    lock=create_named_semaphore("rawbench",SEM_CREATE_UNLOCKED);
    if (!lock || ((uintptr_t)lock & 1)) return 1;
    menu_add("Debug",entries,COUNT(entries));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(rawbench_init)
MODULE_INFO_END()
