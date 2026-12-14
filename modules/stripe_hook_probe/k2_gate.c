/* Offline only. This entire gate, its data and the table must remain
 * resident until reboot. Never link it into the reloadable probe. */
typedef unsigned (*handler)(unsigned,unsigned,unsigned);
struct gate { unsigned state; handler work,stock; };
#define CLOSED (1u<<31)
static int enter(struct gate *g){
    unsigned n=__atomic_load_n(&g->state,__ATOMIC_ACQUIRE);
    do {
        if(n>=CLOSED-1) return 0;
    } while(!__atomic_compare_exchange_n(&g->state,&n,n+1,0,
                                         __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    return 1;
}
static void leave(struct gate *g){
    __atomic_fetch_sub(&g->state,1,__ATOMIC_ACQ_REL);
}
static void close_gate(struct gate *g){
    __atomic_fetch_or(&g->state,CLOSED,__ATOMIC_ACQ_REL);
}
/* After closing and detaching, the resident owner must refuse unload
 * until drained. Never reopen or recycle this gate. */
static int drained(struct gate *g){
    return __atomic_load_n(&g->state,__ATOMIC_ACQUIRE)==CLOSED;
}
static struct gate g;
static unsigned resident(unsigned a,unsigned b,unsigned c){
    if(!enter(&g)) return g.stock(a,b,c);
    unsigned v=g.work(a,b,c);
    leave(&g);
    return v;
}
static __attribute__((noreturn)) void finish(unsigned n){
 register unsigned a asm("r0")=n,b asm("r7")=1;
 asm volatile("svc 0"::"r"(a),"r"(b):"memory");__builtin_unreachable();
}
#define CHECK(c) do{if(!(c))finish(__LINE__);}while(0)
static unsigned stock(unsigned a,unsigned b,unsigned c){return a+b+c;}
static unsigned work(unsigned a,unsigned b,unsigned c){
    CHECK(enter(&g)); /* second paused user */
    close_gate(&g);
    CHECK(!drained(&g) && !enter(&g));
    leave(&g);
    CHECK(!drained(&g)); /* still returning through work */
    return a*b*c;
}
void _start(void){
    g.stock=stock; g.work=work;
    handler volatile stale=resident;
    CHECK(!drained(&g));
    CHECK(resident(2,3,4)==24);
    CHECK(drained(&g));
    g.work=0; /* unloaded */
    CHECK(stale(2,3,4)==9 && drained(&g));
    finish(0);
}
