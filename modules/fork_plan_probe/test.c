#define MENU_TEST
typedef unsigned uint32_t;
struct menu_display_info {int x;};
static int ready,value,fail;
static int idle(void){return ready;}
static int menu_get_value_from_script(const char*g,const char*e){return value;}
static int menu_set_value_from_script(const char*g,const char*e,int v){if(fail)return 0;value=v;return 1;}
static char *menu_get_str_value_from_script(const char*g,const char*e,struct menu_display_info*i){return "test";}
static void *memset(void*p,int v,unsigned n){while(n)((char*)p)[--n]=v;return p;}
static void snprintf(char*p,int n,const char*f,const char*s){*p=*s;}
#include "body.c"
int test(void){
 uint32_t a[4];
 rawprobe_run(a);if(pos)return 1;
 ready=1;rawprobe_run(a);
 for(unsigned i=0;i<sizeof(rows)/sizeof(*rows);i++){
  const struct row*r=rows+i;value=r->low;
  rawprobe_run(a);
  if(r->high<r->low){if(a[0]!='t')return 2;continue;}
  if(a[0]!=i+1||a[3]!=1||value!=r->low||a[2]!=(r->high-r->low>40?2:r->high-r->low+1))return 3;
 }
 fail=1;pos=1;value=0;rawprobe_run(a);if(a[3]||pos!=10000)return 4;
 return 0;
}
#ifdef __arm__
void _start(void){int rc=test();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#else
int main(void){return test();}
#endif
