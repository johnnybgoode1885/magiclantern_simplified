#define ML5D4_CHECK(addr, expected) rom_ok
/* Host replay of the photo and movie looks on a saved or synthetic RAM image.
 * Usage: files [RAM image [output for the look tables]] */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint32_t *ram;
enum { SIZE=0x1000000 };
static unsigned writes,stray,mock_clock=5000;
static int rom_ok=1;
static uint32_t RD(uint32_t a) {
    if(a==0xfe5918a0) return 0xb784;
    if(a==0xfeb69314) return 0xfef24cdd;
    a&=0x3fffffff;
    assert(a<SIZE && !(a&3));
    return ram[a/4];
}
static void allowed_write(uint32_t a);
static void WR(uint32_t a,uint32_t v) {
    allowed_write(a);
    writes++;
    ram[(a&0x3fffffff)/4]=v;
}
#include "../matrix.h"
#define ABS(a) ((a)<0?-(a):(a))
#include "../lucky.h"
#include "../presets.h"
static void allowed_write(uint32_t a) {
    uint32_t base=RD(LUCKY_STATE+8);
    for(int k=0;k<TABLES;k++) if(a-table_at(base,k)<4096) return;
    for(int i=0;i<LIVE_TABLES;i++) if(a-live_table(i)<4096) return;
    stray++;
}
struct semaphore;
static int stop,ml_shutdown_requested,enabled=1,lv=1,lv_paused,RECORDING,gui_state,lv_dispsize=1,menu;
static struct {unsigned job_state;} lens_info;
static int held,sem_fail,recording_starts;
static int take_semaphore(struct semaphore *s,int ms) {
    (void)ms;assert(s && !held);
    if(sem_fail) return 1;
    held=1;RECORDING|=recording_starts;return 0;
}
static int give_semaphore(struct semaphore *s) {(void)s;assert(held);held=0;return 0;}
#define gui_menu_shown() menu
#define display_is_on() 1
#define get_ms_clock() mock_clock
static int family,stock,recipe,process,lut_pick,amount=4,warmth,saturation,monochrome,lcd_only,contrast,halation,expired,haze,haze_for=-1,grain,preset=-1;
static int loaded=-1,last_recipe=-1,bypass,load_request;
static unsigned char sony[729][3];
static struct lut custom;
static unsigned loads;
static int load_fails;
static void load_cube(int i) {loads++;loaded=load_fails?-1:i;}
/* The LCD worker is tested in preview.c. Its firmware calls are not used here. */
#define owner() 0
#define stock_controls() 0
#define panel_matches(m) ((void)(m),0)
#define set_panel(m) ((void)(m),1)
static int movie_mode,motion_kind;
#define is_movie_mode() movie_mode
#define get_halfshutter_pressed() 0
#define NotifyBox(...) ((void)0)
static int video_mode_fps=25,video_mode_resolution;
enum {MODULE_KEY_WHEEL_UP=5,MODULE_KEY_WHEEL_DOWN,MODULE_KEY_WHEEL_LEFT,MODULE_KEY_WHEEL_RIGHT,
      MODULE_KEY_PRESS_SET,MODULE_KEY_UNPRESS_SET};
#include "../keys.h"
#include "../preview.h"
#include "../files.h"

static uint32_t *before;
static void step(int ms) {mock_clock+=ms;files_poll(enabled && !lcd_only && !stop);assert(!held && !stray);}
static int untouched(void) {return !memcmp(ram,before,SIZE);}
static void synthetic(void) {
    const uint32_t base=0x9e3700,work=0x6b90c0,root=0x6ba8e0;
    ram[0xb784/4]=1;ram[0xb788/4]=0x2540178;ram[0xb78c/4]=0x40000000|base;
    ram[0x3864c/4]=0xfef24cdd;ram[0x38bdc/4]=0x40000000|work;
    for(int i=0;i<6;i++) ram[base/4+i]=0x10001;
    for(int k=0;k<TABLES;k++) for(int r=0;r<10;r++) for(int g=0;g<10;g++) for(int b=0;b<10;b++) {
        int x[3]={r<8?64*r:512,g<8?64*g:512,b<8?64*b:512};
        int y=(306*x[0]+601*x[1]+117*x[2]+512)>>10;
        int u=limit(((x[2]-y)*(560-4*k)+512)>>10,-512,511),v=limit(((x[0]-y)*(720-4*k)+512)>>10,-512,511);
        ram[(table_at(base,k)/4)+node(r,g,b)]=y<<20|(u&1023)<<10|(v&1023);
    }
    for(int i=0;i<8;i++) {
        ram[(work+0x1330)/4+i]=0x40000000|(root+i*0x4840);
        for(int n=0;n<WORDS;n++) {
            uint32_t w=ram[table_at(base,8)/4+n];
            ram[(root+i*0x4840+0x27a8)/4+n]=w&&n%3?live_word(w,0,(n%5)<<10|n%7):w;
        }
    }
}
/* Integer path against a floating point one. Error in 512ths of white. */
static double reference_error(const uint32_t *from,const uint32_t *to,const struct look *look) {
    double worst=0;
    for(int k=0;k<TABLES;k++) for(int r=0;r<10;r++) for(int g=0;g<10;g++) for(int b=0;b<10;b++) {
        int at=k*WORDS+node(r,g,b);
        double y=from[at]>>20,u=chroma(from[at]>>10),v=chroma(from[at]);
        double x[3]={y+1.402*v,y-0.344136*u-0.714136*v,y+1.772*u},c[3],f[3];
        int lo[3];
        for(int j=0;j<3;j++) {
            c[j]=fmin(fmax(x[j],0),512)*8/512;lo[j]=c[j]>=8?7:(int)c[j];f[j]=c[j]-lo[j];
        }
        for(int j=0;j<3;j++) {
            double s=0;
            for(int q=0;q<8;q++) {
                double w=(q&1?f[0]:1-f[0])*(q&2?f[1]:1-f[1])*(q&4?f[2]:1-f[2]);
                s+=w*look->lut.rgb[lo[0]+(q&1)+9*(lo[1]+(q>>1&1))+81*(lo[2]+(q>>2))][j];
            }
            c[j]=s*512/255;
        }
        double fy=0.299*c[0]+0.587*c[1]+0.114*c[2];
        double e=fmax(fabs((to[at]>>20)-fy),fmax(fabs(chroma(to[at]>>10)-(c[2]-fy)*0.564),
            fabs(chroma(to[at])-(c[0]-fy)*0.713)));
        if(e>worst) worst=e;
    }
    return worst;
}
int main(int argc,char **argv) {
    ram=calloc(1,SIZE);before=malloc(SIZE);assert(ram && before);
    if(argc>1) {FILE *f=fopen(argv[1],"rb");assert(f && fread(ram,1,SIZE,f)==SIZE);fclose(f);}
    else synthetic();
    memcpy(before,ram,SIZE);
    char used[WORDS]={0};
    for(int i=0;i<1000;i++) {int n=node(i%10,i/10%10,i/100);assert(n<WORDS && !used[n]++);}

    enabled=0;step(10);assert(untouched() && !files);
    /* Nothing is written unless everything is recognized. */
    enabled=1;
    rom_ok=0;step(10);assert(!strcmp(status,"Color tables not found"));rom_ok=1;
    uint32_t base=RD(LUCKY_STATE+8),t=table_at(base,13)&0x3fffffff;
    ram[LUCKY_STATE/4]=0;step(2000);assert(!writes);ram[LUCKY_STATE/4]=1;
    ram[t/4+node(3,3,3)]^=1;step(2000);assert(!writes && !strcmp(status,"Color tables not stock"));
    ram[t/4+node(3,3,3)]^=1;
    sem_fail=1;step(2000);assert(!writes && !files->base);sem_fail=0;
    recording_starts=1;step(2000);assert(!writes && RECORDING);recording_starts=RECORDING=0;
    RECORDING=1;step(2000);assert(!writes && !strcmp(status,"Locked while recording"));RECORDING=0;
    lens_info.job_state=11;step(2000);assert(!writes);lens_info.job_state=0;
    assert(untouched());

    /* A look reaches every table and every live copy in one step. */
    step(2000);
    assert(files->base==base && files_ready && files_keys() && tables_equal(base,files->ours));
    unsigned n=writes;
    int live=0,drift=0;
    for(int i=0;i<LIVE_TABLES;i++) for(int k=0;k<TABLES;k++)
        if(k==live_source(ram+(live_table(i)&0x3fffffff)/4,files->ours)) {
            /* Canon's correction, then the look, against our shortcut. */
            struct look look;const char *name;
            choose_look(&look,&name);
            assert(k==8);live++;
            for(int n=0;n<WORDS;n++) {
                uint32_t was=before[(live_table(i)&0x3fffffff)/4+n],is=RD(live_table(i)+4*n);
                if(!was) continue;
                uint32_t want=film_word(was,&look);
                int d=abs((int)(is>>20)-(int)(want>>20))+abs(chroma(is>>10)-chroma(want>>10))+abs(chroma(is)-chroma(want));
                if(d>drift) drift=d;
            }
        }
    printf("%d live copies, %u words, correction drift %d of 512\n",live,n,drift);
    assert(live==LIVE_TABLES && n==(TABLES+LIVE_TABLES)*WORDS);
    for(int i=0;i<300;i++) step(10);
    assert(writes==n);
    if(argc>2) {FILE *f=fopen(argv[2],"wb");assert(f && fwrite(files->ours,1,sizeof(files->ours),f)==sizeof(files->ours));fclose(f);}
    assert(STOCKS==79);
    for(int k=0;k<STOCKS;k++) {
        assert(own_grain(stocks[k].name,0)>0);
        for(int j=0;j<k;j++) {
            assert(strcmp(stocks[k].name,stocks[j].name));
            assert(memcmp(stocks[k].rgb,stocks[j].rgb,sizeof(film_grid)));
        }
    }
    double worst=0;
    for(stock=0;stock<STOCKS;stock++) {
        step(10);
        struct look look;const char *name;
        choose_look(&look,&name);assert(status==name);
        assert(preset==(stock<9?stock:1000+stock));
        double e=reference_error(files->stock,files->ours,&look);
        if(e>worst) worst=e;
    }
    printf("%d film stocks, worst error %.2f of 512\n",STOCKS,worst);
    assert(worst<3);
    /* Every stock moves the three settings. A choice made by hand stays
     * until the next stock, and the sliders act from the stock's own values. */
    static uint32_t plain[TABLE_WORDS];
    int seen_w=0,seen_s=0,seen_h=0;
    for(int e=0;e<4;e++) {
        int *p[]={&stock,&recipe,&lut_pick,&process},count[]={STOCKS,SONY,LUTS,PROCESSES};
        family=e;
        for(*p[e]=0;*p[e]<count[e];++*p[e]) {
            warmth=saturation=contrast=halation=77;step(10);
            struct look look;const char *name;
            choose_look(&look,&name);
            if(e==1) assert(preset==9+recipe);
            assert(!look.warmth && !look.saturation && !look.contrast && contrast==own.contrast && warmth==own.warmth && saturation==own.saturation);
            assert(warmth>=-5 && warmth<=5 && saturation>=-5 && saturation<=5 && halation>=0 && halation<=3);
            seen_w|=1<<(warmth+5);seen_s|=1<<(saturation+5);seen_h|=1<<halation;
            printf("%-34s warmth %+d saturation %+d contrast %+d halation %d%s\n",name,warmth,saturation,contrast,halation,own.gray?" gray":"");
        }
        *p[e]=0;
    }
    assert(seen_h==15 && (seen_w&(seen_w-1)) && (seen_s&(seen_s-1)));
    family=0;stock=3;step(10);memcpy(plain,files->ours,sizeof(plain));
    assert(warmth>0 && halation==2);
    int kept_w=warmth;
    warmth--;halation=0;step(10);assert(warmth==kept_w-1 && !halation && memcmp(plain,files->ours,sizeof(plain)));
    warmth=kept_w;step(10);assert(!memcmp(plain,files->ours,sizeof(plain)));
    int hot=node(6,2,2),was_v=chroma(plain[hot]);
    saturation=5;step(10);assert(chroma(files->ours[hot])>was_v);
    saturation=-5;step(10);assert(chroma(files->ours[hot])<was_v && chroma(files->ours[hot])>chroma(files->ours[node(4,4,4)]));
    saturation=own.saturation;
    int dark=node(2,2,2),bright=node(6,6,6);
#define SLOPE(t) ((int)((t)[bright]>>20)-(int)((t)[dark]>>20))
    for(stock=0;stock<STOCKS;stock+=5) {
        step(10);memcpy(plain,files->ours,sizeof(plain));
        int kept_c=contrast;
        contrast=5;step(10);assert(SLOPE(files->ours)>SLOPE(plain));
        contrast=-5;step(10);assert(SLOPE(files->ours)<SLOPE(plain) && SLOPE(files->ours)>0);
        contrast=kept_c;step(10);assert(!memcmp(plain,files->ours,sizeof(plain)));
    }
    stock=0;step(10);assert(halation==3 && warmth==own.warmth);

    /* Expired film. Zero is exact, fog grows with age, black and white stays
     * gray, and Konica gets green shadows with magenta light tones, as scanned. */
    memcpy(plain,files->ours,sizeof(plain));
    int last=(int)(plain[node(0,0,0)]>>20);
    for(expired=1;expired<=EXPIRED_MAX;expired++) {
        step(10);int black=files->ours[node(0,0,0)]>>20;
        assert(black>=last && black>0 && black<260);last=black;
    }
    expired=0;step(10);assert(!memcmp(plain,files->ours,sizeof(plain)));
    monochrome=1;expired=30;step(10);
    assert(files->ours[node(0,0,0)]>>20 && !(files->ours[node(0,0,0)]&0xfffff));
    monochrome=0;
    for(int e=0;e<4;e++) {
        int *p[]={&stock,&recipe,&lut_pick,&process},count[]={STOCKS,SONY,LUTS,PROCESSES};
        family=e;
        for(*p[e]=0;*p[e]<count[e];++*p[e]) {
            expired=0;step(10);struct look fresh;const char *name;choose_look(&fresh,&name);
            expired=30;step(10);struct look old;choose_look(&old,&name);
            for(int c=0;c<3;c++) for(int i=1;i<AGE_NODES;i++) assert(old.age[c][i]>=old.age[c][i-1] && old.age[c][i]<=512);
            int d[2];
            for(int i=0;i<2;i++) {int n=i?26:4;d[i]=old.age[1][n]-(old.age[0][n]+old.age[2][n])/2;}
            if(own.gray) assert(!d[0] && !d[1]);
            if(has_part(name,"Konica") && !own.gray) assert(d[0]>20 && d[1]<-20);
            printf("%-34s 30 years: black %3d %3d %3d, light %3d %3d %3d\n",name,old.age[0][0],old.age[1][0],old.age[2][0],
                old.age[0][26],old.age[1][26],old.age[2][26]);
        }
        *p[e]=0;
    }
    /* Grain comes with the stock and grows with age. A hand setting stays until then. */
    for(int k=0;k<BUILTINS;k++) {
        const char *name=k<STOCKS?stocks[k].name:k<STOCKS+SONY?recipes[k-STOCKS].name:mix_name(k-STOCKS-SONY);
        int before=own_grain(name,0);printf("%-34s grain %2d, 17 years %2d\n",name,before,own_grain(name,17));
        for(int y=1;y<=EXPIRED_MAX;y++) {int g=own_grain(name,y);assert(g>=before && g<=GRAIN_MAX && !g==!before);before=g;}
    }
    for(unsigned i=0;i<sizeof(stock_grain)/sizeof(*stock_grain);i++) {
        int used=0;
        for(int k=0;k<BUILTINS;k++) used|=has_part(k<STOCKS?stocks[k].name:k<STOCKS+SONY?recipes[k-STOCKS].name:mix_name(k-STOCKS-SONY),stock_grain[i].part);
        assert(used);
    }
    family=0;stock=0;expired=0;step(10);assert(grain==8);
    grain=3;step(10);assert(grain==3);expired=10;step(10);assert(grain>8);expired=0;step(10);assert(grain==8);
    stock=2;step(10);assert(grain==4);
    /* Haze follows the stock and the years, and a hand setting holds until
     * one of them changes. Its own value is the exact fog of the film. */
    family=2;lut_pick=0;while(!has_part(mix_name(lut_pick),"Centuria Super 200")) lut_pick++;
    expired=0;step(10);assert(!haze);memcpy(plain,files->ours,sizeof(plain));
    int prior=0;
    for(expired=1;expired<=EXPIRED_MAX;expired++) {step(10);assert(haze>=prior && haze<=HAZE_MAX);prior=haze;}
    assert(prior>=6);
    expired=17;step(10);int film_haze=haze,b0=files->ours[node(0,0,0)]>>20;assert(film_haze>=4 && film_haze<=6);
    haze=0;step(10);int b1=files->ours[node(0,0,0)]>>20;assert(!haze && b1<b0);
    haze=HAZE_MAX;step(10);int b2=files->ours[node(0,0,0)]>>20;assert(haze==HAZE_MAX && b2>b0);
    haze=film_haze;step(10);assert((int)(files->ours[node(0,0,0)]>>20)==b0);
    haze=1;expired=18;step(10);assert(haze>=film_haze);
    expired=0;step(10);assert(!haze && !memcmp(plain,files->ours,sizeof(plain)));
    haze=10;step(10);assert(haze==10 && memcmp(plain,files->ours,sizeof(plain)));
    /* Haze on fresh film is neutral, and every setting gives a rising curve. */
    for(int k=0;k<BUILTINS;k++) for(int g=0;g<2;g++) for(int y=0;y<=EXPIRED_MAX;y+=5) for(int h=0;h<=HAZE_MAX;h++) {
        const char *name=k<STOCKS?stocks[k].name:k<STOCKS+SONY?recipes[k-STOCKS].name:mix_name(k-STOCKS-SONY);
        int16_t t[3][AGE_NODES];age_curves(t,name,g,y,h);
        for(int c=0;c<3;c++) for(int i=0;i<AGE_NODES;i++) {
            assert(t[c][i]>=0 && t[c][i]<=512 && (!i || t[c][i]>=t[c][i-1]));
            if(!y) assert(t[c][i]==t[0][i]);
        }
    }
    haze=0;lut_pick=0;family=0;step(10);
    /* Fuji negative film fogs less than Konica and stays near neutral. */
    for(int y=5;y<=EXPIRED_MAX;y+=5) {
        int16_t t[3][AGE_NODES];age_curves(t,"Fuji Pro 400H",0,y,own_haze("Fuji Pro 400H",0,y));
        assert(own_haze("Fuji Pro 400H",0,y)<=own_haze("Konica Centuria Super 200",0,y));
        assert(ABS(t[0][0]-t[1][0])<16);
    }
    /* Names that only look like a film must not pick up its aging. */
    for(unsigned i=0;i<sizeof(stock_aging)/sizeof(*stock_aging);i++) {
        int used=0;
        for(int n=0;n<BUILTINS;n++) {
            const char *name=n<STOCKS?stocks[n].name:n<STOCKS+SONY?recipes[n-STOCKS].name:mix_name(n-STOCKS-SONY);
            used|=aging_row(name)==(int)i;
        }
        assert(used);
    }
    assert(aging_row("Hasselblad HNCS Natural")<0 && aging_row("GR Negative Film")<0);
    assert(stock_aging[aging_row("Nostalgic Neg")].kind==FUJI_FILM && stock_aging[aging_row("Fuji Natura 1600")].rate==180);
    assert(stock_aging[aging_row("Konica VX 400")].rate==75);
    assert(stock_aging[aging_row("Minolta 7D Natural")].kind==KONICA_FILM);
    family=0;amount=0;expired=15;step(10);assert(!untouched());amount=4;expired=0;step(10);

    /* Locked while recording, and still ours afterwards. */
    n=writes;RECORDING=1;stock=1;for(int i=0;i<300;i++) step(10);
    assert(writes==n && !files_keys() && tables_equal(base,files->ours));
    enabled=0;step(10);assert(writes==n);enabled=1;
    RECORDING=0;step(10);assert(writes>n && files_ready);
    /* A stuck job state cannot block for good. */
    n=writes;lens_info.job_state=1;stock=2;step(10);assert(writes==n);
    for(int i=0;i<400;i++) step(10);
    assert(writes>n);lens_info.job_state=0;

    /* Compare returns to Canon's exact values. */
    bypass=1;step(10);assert(untouched() && files_ready && !strcmp(status,"Original"));
    bypass=0;step(10);assert(!untouched() && files_ready);
    monochrome=1;step(10);
    for(int i=0;i<TABLE_WORDS;i++) if(i%WORDS==node(9,0,0)) assert(!(files->ours[i]&0xfffff));
    monochrome=0;step(10);

    /* Canon loads its tables again, at the same and at a new address. */
    for(int k=0;k<TABLES;k++) memcpy(ram+(table_at(base,k)&0x3fffffff)/4,files->stock+k*WORDS,4096);
    step(1100);assert(tables_equal(base,files->ours) && files_ready);
    uint32_t moved=0x40c00000;
    memcpy(ram+(moved&0x3fffffff)/4,before+(base&0x3fffffff)/4,0x1e000);
    ram[(LUCKY_STATE+8)/4]=moved;step(1100);assert(files->base==moved && files_ready);
    enabled=0;step(10);step(10);assert(!files && !memcmp(ram+0xc00000/4,before+(base&0x3fffffff)/4,0x1e000));
    memset(ram+0xc00000/4,0,0x1e000);
    memcpy(ram,before,SIZE);enabled=1;step(10);assert(files_ready);

    /* Something else changed the tables. Leave them alone. */
    n=writes;ram[t/4+node(3,3,3)]^=1;step(1100);
    assert(writes==n && !files->base && !strcmp(status,"Color tables not stock"));
    memcpy(ram,before,SIZE);step(1100);assert(files_ready);

    /* A live copy Canon mixed itself is left alone. */
    uint32_t mixed=live_table(3)&0x3fffffff;
    ram[mixed/4+5]^=0x10000000;uint32_t kept=ram[mixed/4+9];
    stock=3;step(10);assert(ram[mixed/4+9]==kept);
    memcpy(ram+mixed/4,ram+(live_table(2)&0x3fffffff)/4,4096);

    amount=0;step(10);assert(untouched());amount=4;
    family=2;lut_pick=LUTS;step(10);assert(untouched() && !strcmp(status,"Loading LUT"));load_request=1;step(10);assert(loads==1 && untouched());family=0;
    step(1100);assert(files_ready);
    /* A LUT that fails to load leaves no old look behind. */
    step(10);assert(files->base && !untouched());
    family=2;lut_pick=LUTS;load_fails=1;load_request=1;step(10);step(10);
    assert(!files->base && untouched());
    load_fails=0;family=0;step(10);assert(files->base && !untouched());
    lv=0;enabled=0;step(10);step(10);
    for(int i=0;i<LIVE_TABLES;i++) memcpy(ram+(live_table(i)&0x3fffffff)/4,before+(live_table(i)&0x3fffffff)/4,4096);
    assert(untouched() && !files && !stray);
    /* The tape look in movie mode: Canon's color, gray blacks, no film. Back to the film after it. */
    {
        int was=motion_kind;struct look look;const char *name;
        enabled=1;stop=bypass=lcd_only=monochrome=0;stock=2;expired=30;motion_kind=LOOK_VHS;movie_mode=1;step(2000);step(2000);
        assert(!strcmp(status,"VHS tape") && files_ready);
        for(int k=0;k<TABLES;k++) for(int i=0;i<10;i++) {
            uint32_t from=files->stock[k*WORDS+node(i,i,i)],v=files->ours[k*WORDS+node(i,i,i)];
            assert((v&0xfffff)==(from&0xfffff) && v>>20>=28 && v>>20<=475);
        }
        assert(files->ours[node(0,0,0)]==28u<<20 && files->ours[node(8,8,8)]>>20==433+(28+460-433)/2);
        unsigned n=writes;for(int i=0;i<300;i++) step(10);
        assert(writes==n);
        /* No tape look where Motion does not draw. */
        video_mode_fps=50;step(10);assert(strcmp(status,"VHS tape"));
        video_mode_fps=25;step(10);assert(!strcmp(status,"VHS tape"));
        video_mode_resolution=3;step(10);assert(strcmp(status,"VHS tape"));
        video_mode_resolution=0;step(10);assert(!strcmp(status,"VHS tape"));
        movie_mode=0;step(10);choose_look(&look,&name);assert(status==name && files->ours[node(0,0,0)]!=28u<<20);
        motion_kind=was;expired=0;step(10);puts("Tape tones passed");
    }
    puts("Photo and movie looks passed");
}
