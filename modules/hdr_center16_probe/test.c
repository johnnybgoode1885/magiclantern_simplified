#define MENU_TEST
typedef unsigned uint32_t;
struct menu_display_info {int x;};
static struct {int raw_shutter;} lens_info={96};
static int ready,value=1,fail;
static int idle(void){return ready;}
static int menu_get_value_from_script(const char*g,const char*e){return value;}
static int menu_set_value_from_script(const char*g,const char*e,int v){value=v;return 1;}
static char *state="Press SET";
static char *menu_get_str_value_from_script(const char*g,const char*e,struct menu_display_info*i){return state;}
static char *lens_format_shutter(int tv){return "1/60";}
static int menu_set_str_value_from_script(const char*g,const char*e,char*v,int n){if(fail)return 0;state="1/60";return 1;}
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
static void memcpy(void*p,char*s,int n){while(n--)((char*)p)[n]=s[n];}
static int strcmp(const char*a,const char*b){while(*a && *a==*b){a++;b++;}return *a-*b;}
static void snprintf(char*p,int n,const char*f,const char*s){while((*p++=*s++));}
#include "body.c"
int test(void){
 uint32_t a[4];rawprobe_run(a);if(pos)return 1;
 ready=fail=1;rawprobe_run(a);if(a[0])return 2;
 pos=fail=0;rawprobe_run(a);
 if(a[0]!=96||a[2]!=6||a[3]!=1||value!=1)return 3;
 for(int i=0;i<14;i++){rawprobe_run(a);if(a[0]!=(i%2?0:0x30362f31))return 4;}
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
