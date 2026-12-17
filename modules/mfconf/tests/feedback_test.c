#include "../feedback_5d4.h"
static int feedback_test(void)
{
    for (int room=-6;room<=80;room++)
    {
        int pos=0;
        struct exposure_loop e={0};
        for(unsigned t=50;t<2000 && e.state<FB_DONE;t+=50)
        {
            int v=room-(pos*10)/3;
            if (exposure_feedback(&e,t,v<0?ROOM_CLIPPED:v,pos,-32,32,0)==FB_APPLY)
                pos=e.requested;
        }
        int residual=room-(pos*10)/3;
        if (e.state!=FB_DONE || residual<3 || residual>6) return 31;
    }
    struct exposure_loop e={0};
    if (exposure_feedback(&e,50,ROOM_UNKNOWN,0,-4,4,0)!=FB_STOP) return 32;
    e=(struct exposure_loop){0};
    if (exposure_feedback(&e,50,16,0,-4,4,0)!=FB_APPLY ||
        exposure_feedback(&e,100,16,0,-4,4,0)!=FB_WAIT ||
        exposure_feedback(&e,1051,16,0,-4,4,0)!=FB_STOP) return 33;
    struct focus_marks m={.id=42,.mm=50,.cm={100,500}};
    static struct stack_plan plan;
    stack_build(&plan,&m,80,30,0);
    struct focus_loop f;
    unsigned cm=98,receipt=12;
    if (!feedback_start(&f,&plan,0,cm,receipt,0)) return 34;
    for (unsigned t=50;t<60000 && f.state<FB_DONE;t+=50)
    {
        int act=focus_feedback(&f,&m,cm,receipt,t,0);
        if (act==FB_MOVE) cm=f.aim;
        if (act==FB_SAVE) receipt++;
    }
    if (f.state!=FB_DONE || receipt!=12+plan.count || cm!=500) return 35;
    struct focus_path path={0};
    path_add(&path,&m,500,2);path_add(&path,&m,100,2);
    cm=100;
    if (!feedback_start(&f,0,&path,cm,0,0xfffffff0u)) return 36;
    for (unsigned t=50;t<=4500 && f.state<FB_DONE;t+=50)
    {
        if (focus_feedback(&f,&m,cm,0,t-16,0)==FB_MOVE) cm=f.aim;
        if (t==1000 && cm!=166) return 37;
    }
    if (f.state!=FB_DONE || cm!=100) return 38;
    feedback_start(&f,&plan,0,100,7,0);
    for(unsigned i=1;i<=3;i++) focus_feedback(&f,&m,100,7,i*50,0);
    if (f.state!=FB_SAVE || focus_feedback(&f,&m,100,9,200,0)!=FB_STOP) return 39;
    feedback_start(&f,0,&path,100,0,0);
    m.id++;
    if (focus_feedback(&f,&m,100,0,50,0)!=FB_STOP) return 40;
    return 0;
}
