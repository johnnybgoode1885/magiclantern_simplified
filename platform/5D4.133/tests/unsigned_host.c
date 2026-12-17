/* Host reference for the 5D4 unsigned formatter. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../unsigned-format.h"
static void check(const char *fmt,...)
{
    char a[160], b[160];
    va_list args;
    va_start(args,fmt);
    int n=vsnprintf(a,sizeof(a),fmt,args);
    va_end(args);
    assert(n>=0 && n<(int)sizeof(a)-2);
    for(int i=0;i<n+2;i++){
        memset(b,0xcc,sizeof(b));
        va_start(args,fmt);
        int len=ml_vsnprintf(b,i,fmt,args);
        va_end(args);
        assert(len==(i<n?i:n) && !memcmp(a,b,len) && !b[len] && (unsigned char)b[i+1]==0xcc);
    }
}
int main(void)
{
    assert(!uses_unsigned_decimal("%%u %%02u %d %s"));
    uint32_t x=0;
    for(int i=0;i<2048;i++){
        check("%s %u %03u %08x %d %04d %% %-7s %5u","frame",x,x%1000,x,(int)x,-23,"ok",x%256);
        check("%%u %u %u %u %s %d",0u,UINT32_MAX,x,"abc",INT32_MIN);
        check("%3u%% %u %u %u %u %u %u %u %u",x%100,x,x,x,x,x,x,x,x);
        x=x*1664525u+1013904223u;
    }
    puts("6144 mixed rows passed at every truncation boundary");
}
