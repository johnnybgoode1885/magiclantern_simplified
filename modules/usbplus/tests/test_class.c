#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../../usbstor/msc/bot.c"
static volatile unsigned received;
#include "../class.h"
static uint32_t control[16];
int main(void)
{
    unsigned owner=(uintptr_t)control;
    uint32_t *s=control+10;
    s[0]=s[1]=s[2]=1; s[3]=254; s[4]=65536;
    class_ready(owner,1); assert(class_pending==1);
    s[4]=1;
    class_ready(owner,1); assert(class_pending==3);
    s[2]=s[4]=0; s[3]=255;
    class_ready(owner,1); assert(class_pending==2);
    s[0]=0;
    class_ready(owner,1); assert(class_pending==3);
}
