#include <stdio.h>
#include <string.h>
#include "../clip_clock.h"
#include "../take_result.h"
#define CHECK(x) do {if(!(x))return __LINE__;}while(0)
int main(void){
 struct clip_clock c={.period=40000};
 char s[96];
 for(unsigned i=0;i<87;i++)clip_frame(&c,0xfffff000U+40000*i);
 take_result(s,sizeof s,&c,87,result_total(102,15),53589);
 CHECK(!strcmp(s,"87/87 saved  00:03.48  53.5 MB/s"));
 clip_frame(&c,c.last+80000);
 take_result(s,sizeof s,&c,88,result_total(104,15),60100);
 CHECK(!strcmp(s,"88/89 saved  00:03.56  60.1 MB/s"));
 CHECK(result_total(0,1)==0 && result_cs(&c,0)==0);
 c.period=80000;
 CHECK(result_cs(&c,751)==6008);
 return 0;
}
