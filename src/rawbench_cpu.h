#ifndef RAWBENCH_CPU_H
#define RAWBENCH_CPU_H
/* One dispatch timer, no module pointers or callbacks retained by the core.
 * Charge switch-to-switch time (including interrupts) to the previous task.
 * The underlying 20-bit clock cannot resolve a full wrap between switches. */
struct rawbench_cpu {
    unsigned ids[3], registered, previous, last, running;
    unsigned elapsed[4], switches[4];
};
static inline void rawbench_switch(struct rawbench_cpu *c, unsigned next, unsigned now)
{
    if (!c->running) return;
    unsigned group=3;
    for (unsigned i=0;i<3;i++)
        if ((c->registered & (1u<<i)) && c->previous==c->ids[i]) { group=i; break; }
    c->elapsed[group]+=(now-c->last)&0xfffff;
    c->switches[group]++;
    c->previous=next;
    c->last=now;
}
#endif
