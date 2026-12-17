#include "lj_catalog.h"
/* Keep filesystem work on the existing review task, never on the menu task. */
static int browse_dir,browse_slot=1,play_rate,browse_page=1,play_stride;
static int scanned_dir,scanned_page;

static char browse_root[48],browse_names[32][13];
static volatile unsigned browse_count;


enum { B_SCAN=1,B_OPEN,B_PREV,B_NEXT,B_SEEK,B_THUMB };
#define B_ACTION(fn,op) static MENU_SELECT_FUNC(fn) { if (!session_active && !ml_rec_request && !RECORDING) browse_request=op; }
B_ACTION(b_scan,B_SCAN)
B_ACTION(b_open,B_OPEN)
B_ACTION(b_prev,B_PREV)
B_ACTION(b_next,B_NEXT)
B_ACTION(b_seek,B_SEEK)
B_ACTION(b_thumb,B_THUMB)
#undef B_ACTION
static MENU_UPDATE_FUNC(browse_label)
{
    char name[sizeof browse_names[0]];
    uint32_t irq=cli();
    unsigned i=(unsigned)browse_slot-1, count=browse_count;
    int current=browse_page==scanned_page && browse_dir==scanned_dir;
    if (current && i<count) memcpy(name,browse_names[i],sizeof name);
    sei(irq);
    if (!current) MENU_SET_VALUE("Scan folder");
    else if (i<count) MENU_SET_VALUE("%u %s",i+1,name);
    else MENU_SET_VALUE("%u of %u",i+1,count);
}
static void browse_scan(void)
{
    /* Withdraw all names before reusing their storage. */
    uint32_t irq=cli();
    browse_count=0;
    browse_slot=1;
    scanned_page=browse_page;
    scanned_dir=browse_dir;
    sei(irq);
    if (scanned_page<1 || scanned_page>128) return;
    unsigned skip=(scanned_page-1)*32;
    const char *path=scanned_dir==1 ? "A:/RAW4K" : scanned_dir==2 ? "B:/RAW4K" : get_dcim_dir();
    if (!path || !*path || strlen(path)>=sizeof browse_root) return;
    snprintf(browse_root,sizeof browse_root,"%s",path);
    struct fio_file *file=alloc_fio_file();
    if (!file) return;
    struct fio_dirent *dir=FIO_FindFirstEx(browse_root,file);
    unsigned count=0;
    if (dir && !((uintptr_t)dir&1))
    {
        unsigned visited=0;
        do {
            if (!review_ready() || ++visited>4096) break;
            struct file_info info=convert_fio_file_info(file);
            if (!(info.mode&0x10) && clip_name_ok(info.name))
            {
                if (skip) { skip--; continue; }
                memcpy(browse_names[count++],info.name,13);
                if (count==32) break;
            }
        } while (!FIO_FindNextEx(dir,file));
        FIO_FindClose(dir);
    }
    free(file);
    if (!review_ready()) return;
    irq=cli();
    browse_count=count;
    sei(irq);
    if (review_ready()) NotifyBox(1800,"%u MLV names. Choose Clip in FHD review.",count);
}
static void browse_poll(void)
{
    int op=browse_request;
    if (!op) return;
    if (!lv || !movie_is_fhd25() || get_halfshutter_pressed() || hdmi_code ||
        session_active || ml_rec_request || RECORDING) { browse_request=0; return; }
    if (!review_ready()) return;
    browse_request=0;
    if (op==B_SCAN) { review_mode=0; browse_scan(); return; }
    if (op==B_OPEN || op==B_THUMB)
    {
        unsigned i=(unsigned)browse_slot-1;
        if (browse_page!=scanned_page || browse_dir!=scanned_dir || i>=browse_count) { NotifyBox(1500,"Scan and select a clip"); return; }
        char path[64];
        snprintf(path,sizeof path,"%s/%s",browse_root,browse_names[i]);
        struct clip_meta c;
        if (!clip_meta_read(path,&c))
        {
            if (review_ready()) NotifyBox(1800,"Need complete 5D4 LJ92 FHD25 clip");
            return;
        }
        review_reset();
        snprintf(review_name,sizeof review_name,"%s",path);
        play_w=c.w;play_h=c.h;play_chunks=c.chunks;play_depth=c.bits;
        play_bggr=c.bggr;
        review_count=c.frames;review_guid=c.guid;review_header=c.header;
        review_at=0;
        review_thumb=op==B_THUMB;
        review_mode=1;
        review_hold=1;
        return;
    }
    if (!review_count || strip) { NotifyBox(1400,"Need disk review"); return; }
    review_thumb=0;
    if (op==B_SEEK) review_hold=0;
    else
    {
        if (op==B_PREV && review_at) review_at--;
        if (op==B_NEXT && review_at+1<review_count) review_at++;
        review_hold=1;
    }
    review_mode=1;
}
