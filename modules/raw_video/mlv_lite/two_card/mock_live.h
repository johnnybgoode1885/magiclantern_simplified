/* Host stand-ins for live.h. Tasks are coroutines on the model's clock, so every run is the same. */
#include <ucontext.h>
typedef struct { uint8_t b[160]; } __attribute__((packed)) raw_info_t;
#include "../../mlv_rec/mlv.h"
#define CPTR(a) ((void *)(mem+(uint32_t)(a)))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define cli() 0
#define sei(x) ((void)(x))
struct memSuite; struct memChunk;
static struct { int iso,iso_auto,iso_analog_raw,iso_digital_ev,wb_mode,kelvin,WBGain_R,WBGain_G,WBGain_B,wbs_gm,wbs_ba; } lens_info={400,0,72,0,9,5200,1024,1024,1024,0,0};
static char camera_model[32]="Canon EOS 5D Mark IV",camera_serial[32]="0";static int camera_model_id=0x349;
static int get_current_shutter_reciprocal_x1000(void){return 50000;}
/* photo memory as on the camera: 32 MB, a 16 byte heap header, then the rest of a 55 MB area; one area across the middle */
static uint32_t chunk[][2]={{0x10000000,0x02000000},{0x12000010,0x0145c000},{0x13460000,0x02000000},{0x15460010,0x0145c000},{0x1e800000,0x03000000},{0x30000000,0x02000000},{0x32000010,0x0145c000},{0x33460000,0x02000000},{0x35460010,0x0145c000},{0,0}};
static const uint32_t mhead[]={0x52000000,0x55460000,0x72000000,0x75460000};
static void heads_check(void){for(int i=0;i<4;i++)for(int j=0;j<4;j++)if(W32(mhead[i]+4*j)!=0x5d400000u+i*16+j){fputs("HEAP HEADER LOST\n",stderr);abort();}}
static void canon_again(void *);
static int held,files,channels,co_take=-1;
static struct memSuite *shoot_malloc_suite(size_t n){(void)n;if(fault==21)return 0;if(fault==22)chunk[5][0]=0;held++;for(int i=0;i<4;i++)for(int j=0;j<4;j++)W32(mhead[i]+4*j)=0x5d400000u+i*16+j;return (struct memSuite *)chunk;}
static void shoot_free_suite(struct memSuite *s){heads_check();for(int i=0;i<8;i++)if(co[i].live&&i!=co_take&&co[i].f!=canon_again){fputs("FREED UNDER A TASK\n",stderr);abort();}if((void*)s!=(void*)chunk||held!=1||(raw&&!paused&&(target&0x3fffffff)!=0x0c000040&&target!=0x6201988))abort();held--;}
static struct memChunk *GetFirstChunkFromSuite(struct memSuite *s){return (struct memChunk *)s;}
static struct memChunk *GetNextMemoryChunk(struct memSuite *s,struct memChunk *c){(void)s;uint32_t (*k)[2]=(void *)c;return k[1][0]?(void *)&k[1]:0;}
static int GetSizeOfMemoryChunk(struct memChunk *c){return (*(uint32_t (*)[2])c)[1];}
static void *GetMemoryAddressOfMemoryChunk(struct memChunk *c){return (void *)(uintptr_t)(*(uint32_t (*)[2])c)[0];}
enum { CARD_A, CARD_B };
static int is_dir(const char *p){return !(fault==43&&p[0]=='A');}
static int get_card(int c){return c;}
static int get_card_free_bytes(int c,uint64_t *b){*b=fault==44&&c?1u<<28:fault==53&&!c?(256ull<<20)+(60ull<<20):100ull<<30;return 1;}
struct tm { int tm_sec,tm_min,tm_hour,tm_mday,tm_mon,tm_year,tm_wday,tm_yday,tm_isdst; long tm_gmtoff; };
static void LoadCalendarFromRTC(struct tm *x){memset(x,0,sizeof *x);x->tm_hour=1;x->tm_min=23;x->tm_sec=59;}
static int FIO_CreateDirectory(const char *n){(void)n;abort();}
static char have[200][32];static unsigned nhave;static unsigned takes;
static int FIO_GetFileSize(const char *n,uint32_t *s){(void)s;if(strlen(n)!=20||memcmp(n+1,":/RAW4K/S",9)||n[16]!='.')abort();
    if(!memcmp(n+2,"/RAW4K/S012359",14)&&n[0]=='B')return 0; /* taken: the next second, 00 */
    for(unsigned i=0;i<nhave;i++)if(!strcmp(have[i],n))return 0;
    return -1;}
static struct { FILE *f; int c; } lf[8];
static unsigned writes_[2],parts_seen;
static FILE *FIO_CreateFile(const char *n){
    int c=n[0]-'A';uint32_t z;if(c<0||c>1||!FIO_GetFileSize(n,&z)||nhave>=200)abort();
    if(fault==23&&c)return 0;
    if(fault==52&&n[17]=='M'&&n[18]=='0'&&n[19]=='1')return 0; /* no second file on that card */
    if(held!=1)abort();
    strcpy(have[nhave++],n);parts_seen++;
    char p[400];snprintf(p,sizeof p,"%s.%s",getenv("CLIP_OUT"),n+9);files++;
    for(int i=0;i<8;i++)if(!lf[i].f){lf[i].c=c;msleep(30);return lf[i].f=fopen(p,"w+b");}
    abort();}
static int FIO_RemoveFile(const char *n){char p[400];snprintf(p,sizeof p,"%s.%s",getenv("CLIP_OUT"),n+9);for(unsigned i=0;i<nhave;i++)if(!strcmp(have[i],n)){have[i][0]=0;return remove(p);}return -1;}
static int FIO_WriteFile(FILE *f,const void *p,size_t n){
    uintptr_t ca=(uintptr_t)p;if(ca>=0x40000000&&ca<0x80000000)p=mem+ca; /* a camera address */
    int c=-1;for(int i=0;i<8;i++)if(lf[i].f==f)c=lf[i].c;
    if(c<0||!held)abort();heads_check();unsigned k=writes_[c]++;
    if(fault==24&&c&&k==4)return 5;
    if(fault==41&&!c&&k==4)return 5;
    if(fault==42&&k==3+(unsigned)c)return 5;
    if(fault==45&&c&&k==3)for(;;)msleep(1000);
    msleep(n/(fault==46?20000:c?88000:120000)+1);
    if(c&&k&&k%9==0&&n>4096)msleep(fault==47?3000:900);
    if(fwrite(p,1,n,f)!=n)abort();
    return n;}
static int FIO_SeekSkipFile(FILE *f,int o,int w){return fseek(f,o,w);}
static void FIO_CloseFile(FILE *f){for(int i=0;i<8;i++)if(lf[i].f==f)lf[i].f=0;fclose(f);files--;}
static int hpcopy_reserve(int *c){if((fault==48&&channels)||fault==49)return 1;*c=channels++;return 0;}
static int hpcopy_release(int c){(void)c;channels--;return 0;}
static int xdmac_copy_chain_sync(int ch,void *l,unsigned n){
    static unsigned lists;uint32_t *p=l;if(ch>1||n!=8)abort();
    if(fault==50&&lists==500){lists++;return -1;}
    for(;n--;p+=3){if((p[0]|p[1]|p[2])&3||p[0]&63)abort();for(unsigned i=0;i<p[2];i+=4)W32(p[0]+i)=pixel(p[1]+i)|pixel(p[1]+i+2)<<16;}
    if(!(++lists%(fault==51?1:4)))msleep(1);
    return 0;}
static void co_go(int i){co[i].f(co[i].a);co[i].live=0;swapcontext(&co[i].c,&co_main);}
static uint32_t task_create(const char *n,int prio,int size,void *f,void *a){
    (void)prio;(void)size;
    for(int i=0;i<8;i++)if(!co[i].live){
        if(!strcmp(n,"raw4k2c"))co_take=i;
        co[i].f=(void(*)(void *))f;co[i].a=a;co[i].live=1;co[i].wake=t;
        getcontext(&co[i].c);co[i].c.uc_stack.ss_sp=malloc(1<<18);co[i].c.uc_stack.ss_size=1<<18;co[i].c.uc_link=&co_main;
        makecontext(&co[i].c,(void(*)(void))co_go,1,i);return 2*i+2;}
    return 1;}

/* Magic Lantern's side of raw4k2c.c */
struct event { int type,param; void *obj; int arg; };
enum { MODULE_KEY_PORTABLE=1, CUSTOM_RECORDING_NOT_RECORDING=0, CUSTOM_RECORDING_RAW=1, PICQ_RAW=0x4060000, COLOR_RED=1, COLOR_BLACK, COLOR_WHITE, FONT_MED_LARGE, KEY_MENU=5, INTERNAL=0x61 };
#define FONT(a,b,c) 0
#define CONFIG_INT(n,v,d) int v=d
#define COUNT(x) (sizeof(x)/sizeof(*(x)))
static int module_translate_key(int k,int d){(void)d;return k==KEY_MENU?9:k==0x1e?27:0;}
static int custom,quality=PICQ_RAW,servo,menu_open,gui_state,powersave_held;static char notice[200];
#define continuous_af_movie_ servo
#define pic_quality quality
#define RECORDING custom
static void set_recording_custom(int s){custom=s;}
static int gui_menu_shown(void){return menu_open;}
static void powersave_prohibit(void){powersave_held++;}
static void powersave_permit(void){powersave_held--;}
static void bmp_fill(int c,int x,int y,int w,int h){(void)c;(void)x;(void)y;(void)w;(void)h;}
static unsigned press_at;static volatile uint32_t *askp;static unsigned shown;static int key_event(int p);
static unsigned stopped;static void canon_again(void *a){(void)a;msleep(800);ResumeLiveView();}
static void bmp_printf(int f,int x,int y,const char *s,const char *a){
    (void)f;(void)x;(void)y;(void)s;unsigned m,k,l;if(sscanf(a,"RAW 2304x1296 %u:%u  lost %u",&m,&k,&l)!=3)return;
    shown++;k+=60*m;
    if(key_event(KEY_MENU)||!key_event(INTERNAL))abort(); /* blocked during the take, Canon's own events pass */
    if(k>=press_at){if(key_event(0x1e))abort();}
    if(k>=2){if(fault==60)moviemode=0;if(fault==61&&!paused){paused=1;W32(0x13608)=0;W32(0x842c)=0;}if(fault==62)magnify=5;if(fault==63&&!paused&&!stopped++){paused=1;W32(0x13608)=0;W32(0x842c)=0;task_create("canon",0,0,canon_again,0);}}}
#define NotifyBox(ms,...) snprintf(notice,sizeof notice,__VA_ARGS__)
static FILE *FIO_CreateFileOrAppend(const char *n){(void)n;return stderr;}
#define my_fprintf fprintf
#define FIO_CloseFile(f) ((f)==stderr?(void)0:FIO_CloseFile(f))
#define MOCK_NO_MENU
