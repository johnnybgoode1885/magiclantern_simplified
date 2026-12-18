#define MENU_TEST
#include <assert.h>
#include <stdint.h>
#include <string.h>
struct menu_display_info {int dummy;};
static int ready, bad, writes;
static int idle(void){return ready;}
static int menu_get_value_from_script(const char*,const char*);
static int menu_set_value_from_script(const char*,const char*,int);
static const char *menu_get_str_value_from_script(const char*,const char*,struct menu_display_info*);
#include "merged.c"
static int vals[NROWS];
static int indexof(const char *g,const char *e){
    for(int i=0;i<NROWS;i++)if(!strcmp(g,rows[i].group)&&!strcmp(e,rows[i].item))return i;
    assert(0);
}
static int menu_get_value_from_script(const char*g,const char*e){
    return vals[indexof(g,e)];
}
static int menu_set_value_from_script(const char*g,const char*e,int v){
    int i=indexof(g,e);
    if (v<rows[i].min || v>rows[i].max || (bad && i==0 && v==3)) return 0;
    vals[i]=v;writes++;return 1;
}
static const char *menu_get_str_value_from_script(const char*g,const char*e,struct menu_display_info *p){
    assert(!strcmp(g,"Timelapse plan")&&!strcmp(e,"Output length")&&p);
    assert(vals[10]==5 && vals[11]==10 && vals[12]==1);
    return "120 shots, 4.8 s";
}
int main(void){
    uint32_t a[4];
    rawprobe_run(a);assert(!writes && !done);
    ready=1;
    rawprobe_run(a);assert(!writes && done);
    for(bad=0;bad<2;bad++){
        for(int i=0;i<NROWS;i++) vals[i]=rows[i].min+1;
        done=0; rawprobe_run(a);
        assert(a[1]==0x1fffu-bad && a[2]==a[1] && a[3]==0x11fff);
        for(int i=0;i<NROWS;i++) assert(vals[i]==rows[i].min+1);
        int n=writes;rawprobe_run(a);assert(writes==n);
    }
}
