#include "../wide_jpeg.h"
static struct wj_pool pool[4];
int init(unsigned b,unsigned size,unsigned limit){return b<4 && wj_init(pool+b,size,limit);}
unsigned reserve(unsigned b,uint32_t *offset){return b<4?wj_reserve(pool+b,offset):0;}
int commit(unsigned b,unsigned id,unsigned bytes,int ok){return b<4 && wj_commit(pool+b,id,bytes,ok);}
int release(unsigned b,unsigned id){return b<4 && wj_release(pool+b,id);}
