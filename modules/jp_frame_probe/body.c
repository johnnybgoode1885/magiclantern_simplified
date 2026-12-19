#include "dryos.h"
#include "module.h"
#include "../raw_video/mlv_lite/jp_recorder.h"
const uint32_t rawprobe_abi=1;
/* Fixed pages only. No retained tasks, interrupt handlers or caller pointers.
 * A reloaded bridge can drain a prior result instead of resubmitting. */
static unsigned page;
void rawprobe_run(uint32_t out[4]){
    struct jp_request r={.action=JP_PAGE,.page=(page&&page<=113)?page:1};
    ml_notify_cbr(JP_EVENT,&r);
    if(!page){
        if(!r.state||r.state==JP_DENIED){
#ifdef JP_DIRECT_BRIDGE
            r.action=JP_SUBMIT_RAW;
#else
            r.action=JP_SUBMIT;
#endif
            ml_notify_cbr(JP_EVENT,&r);
        }
        page=1;
    }
    if(r.state==JP_READY && page==114){
        r.action=JP_CLOSE;
        ml_notify_cbr(JP_EVENT,&r);
    }
    if(r.state==JP_READY&&page<=113){
        out[0]=page++;
        for(unsigned i=0;i<3;i++)out[i+1]=r.value[i];
    }else{
        out[0]=0;out[1]=r.state;out[2]=out[3]=0;
    }
}
