#include "../pull_guide.h"
#include "../stack_guide.h"

static int guide_test(void)
{
    if (pull_percent(100,65535,200)!=50 || pull_percent(300,100,150)!=50 ||
        pull_percent(50000,65000,65000)!=100 || pull_percent(100,300,50)) return 241;
    struct pull_run r={0};
    for (int i=0;i<3;i++) pull_sample(&r,100,300,100,1000,0u-150+50*i);
    if (r.state!=PULL_READY) return 242;
    pull_sample(&r,100,300,150,1000,0);
    pull_sample(&r,100,300,140,1000,50);
    pull_sample(&r,100,300,310,1000,100);
    if (r.state!=PULL_DONE || !r.overshoot || r.turns!=1 || r.elapsed!=150) return 243;
    for (int i=0;i<3;i++) pull_sample(&r,100,300,300,1000,150+50*i);
    pull_sample(&r,100,300,100,1000,400);
    if (r.state!=PULL_DONE || r.overshoot || r.elapsed!=150 || r.turns) return 244;
    pull_sample(&r,100,300,140,1000,800);
    if (r.state!=PULL_WAIT) return 245;
    for (int i=0;i<3;i++) pull_sample(&r,100,300,100,1000,900+50*i);
    pull_sample(&r,100,300,0,1000,1100);
    if (r.from || r.state!=PULL_WAIT) return 246;

    struct focus_marks m={.id=1,.mm=50,.cm={500,100}};
    struct stack_plan p;
    stack_build(&p,&m,80,30,0);
    unsigned standard=p.count;
    if (p.state!=STACK_READY || standard<2 || p.targets[0]!=100 || p.targets[standard-1]!=500) return 247;
    stack_build(&p,&m,80,30,1);
    if (p.state!=STACK_READY || p.count<=standard || !stack_matches(&p,&m,80,30,1)) return 248;
    for (unsigned i=1;i<p.count;i++)
    {
        struct dof_range a=dof_range_at(m.mm,80,30,p.targets[i-1]);
        struct dof_range b=dof_range_at(m.mm,80,30,p.targets[i]);
        if (p.targets[i]<=p.targets[i-1] || b.near_mm>a.far_mm) return 249;
    }
    m.serial++;
    if (stack_matches(&p,&m,80,30,1)) return 250;
    m.cm[0]=65535;
    stack_build(&p,&m,80,30,1);
    if (p.state!=STACK_READY || p.targets[p.count-1]!=65535) return 251;
    stack_build(&p,&m,80,0,0);
    if (p.state!=STACK_OPTICS) return 252;
    m.mm=200;
    stack_build(&p,&m,28,10,0);
    if (p.state!=STACK_FINE) return 253;
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return guide_test();}
#endif
