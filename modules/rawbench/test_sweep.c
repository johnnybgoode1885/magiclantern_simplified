/* Compile the actual sweep body with fake storage and timer services. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define O_CREAT 1
#define O_EXCL 2
#define O_SYNC 4
#define O_WRONLY 8
#define CARD_A 0
#define CARD_B 1
#define NotifyBox(...) ((void)result)
#define my_fprintf fprintf
struct semaphore;
static int lv, RECORDING, low, exists, short_write, opened, writes, removed, cancel, held;
static unsigned tick;
static struct card_info {const char *drive_letter;} card_a={"A"};
static struct card_info *get_card(int n) { assert(!n); return &card_a; }
static int get_card_free_bytes(struct card_info *c,uint64_t *n)
{ assert(c==&card_a); *n=low?0:1ull<<30; return 1; }
static int take_semaphore_now(struct semaphore *s) { (void)s; assert(!held); held=1; return 0; }
static void give_semaphore(struct semaphore *s) { (void)s; assert(held); held=0; }
static int FIO_GetFileSize(const char *name,uint32_t *n)
{ assert(!strcmp(name,"A:/RB54.TMP")); *n=0; return exists?0:-1; }
static FILE *FIO_OpenFile(const char *name,int mode)
{ (void)name; assert(mode&O_EXCL); opened++; return stderr; }
static int FIO_WriteFile(FILE *f,void *buf,unsigned n)
{ assert(f==stderr && ((uint8_t*)buf)[n-1]==0x5a); writes++; return n-short_write; }
static int FIO_RemoveFile(const char *name)
{ (void)name; removed++; return 0; }
static void FIO_CloseFile(FILE *f) { (void)f; }
static FILE *FIO_CreateFileOrAppend(const char *name) { (void)name; return stdout; }
static int gui_menu_shown(void) { return cancel && opened>removed; }
static void *fio_malloc(unsigned n) { return n>3*1024*1024 ? NULL : malloc(n); }
#define fio_free free
static uint32_t get_us_clock(void) { return ++tick; }
#include "sweep.inc"
int main(void)
{
    low=1; sweep(1,0); low=0;
    lv=1; sweep(1,0); lv=0;
    exists=1; sweep(1,0); exists=0;
    assert(!opened && !removed && !held);
    short_write=1; sweep(1,0); short_write=0;
    assert(writes==1 && removed==1);
    cancel=1; sweep(1,0); cancel=0;
    assert(writes==1 && removed==2);
    sweep(1,0);
    assert(writes==13 && removed==3);
    sweep(0,0);
    assert(opened==3 && removed==3 && !held);
    sweep(1,1);
    assert(opened==7 && removed==7 && writes==213 && !held);
    tail_size=6;
    sweep(1,1);
    assert(opened==7 && !held);
}
