/* Freestanding QEMU virt test. Use real TCC ELF and runtime relocation
 * functions with an in-memory section and already-resolved symbols. */
#include "tcc.h"
#undef fprintf
#define fprintf(...) ((void)0)
#include "tccelf.c"
static TCCState state;
Section *symtab_section;
void tcc_error_noabort(const char *fmt,...) { state.nb_errors++; }
void tcc_error(const char *fmt,...) { state.nb_errors++; }
void *memset(void *p,int v,size_t n){unsigned char *q=p;while(n--)*q++=v;return p;}
void *memcpy(void *p,const void *s,size_t n){unsigned char *q=p;const unsigned char *r=s;while(n--)*q++=*r++;return p;}
#define tcc_add_runtime(s)
#define relocate_common_syms()
#define tcc_add_linker_symbols(s)
#define build_got_entries(s)
#define relocate_syms(s,n)
#define set_pages_executable(p,n)
#include "runtime.inc"
#define CHECK(x) do {if(!(x))return __LINE__;}while(0)
static Section symtab, code, reloc;
static Section *sections[]={0,&code};
static ElfW(Sym) sym[2];
static ElfW_Rel rel[2];
static uint32_t words[4];

static void setup(unsigned instruction,unsigned type,unsigned target)
{
    state=(TCCState){.output_type=TCC_OUTPUT_MEMORY,.nb_sections=2,.sections=sections};
    symtab_section=&symtab;
    symtab.data=(void*)sym;
    sym[1].st_value=target;
    rel[0].r_info=ELFW(R_INFO)(1,type);
    rel[0].r_offset=4;
    reloc.data=(void*)rel;
    reloc.data_offset=sizeof(rel[0]);
    code.data=(void*)words;
    code.data_offset=sizeof words;
    code.sh_flags=SHF_ALLOC|SHF_EXECINSTR;
    code.reloc=&reloc;
    words[0]=0xe92d4010; /* push {r4,lr} */
    words[1]=instruction;
    words[2]=0xe8bd8010; /* pop {r4,pc} */
    words[3]=0;
}

static int execute(uint32_t base,uint32_t delta,int thumb,int distant)
{
    uint32_t *p=(uint32_t *)base;
    uint32_t dest=base+12+delta;
    if(thumb){
        volatile uint16_t *q=(volatile uint16_t *)dest;
        q[0]=0x202a; q[1]=0x4770; /* movs r0,42; bx lr */
    }else{
        volatile uint32_t *q=(volatile uint32_t *)dest;
        q[0]=0xe3a0002a; q[1]=0xe12fff1e;
    }
    setup(0xebfffffe,R_ARM_CALL,dest+thumb);
    CHECK(tcc_relocate_ex(&state,NULL)==32+8+10240);
    CHECK(state.arm_veneer_bytes==8);
    p[8]=p[10]=0x12345678;
    CHECK(!tcc_relocate_ex(&state,p));
    CHECK(state.runtime_plt_and_got_offset==(distant?8:0) && p[10]==0x12345678);
    if(distant) CHECK(p[8]==0xe51ff004 && p[9]==dest+thumb);
    else CHECK(p[8]==0x12345678);
    asm volatile("dsb sy; isb" ::: "memory");
    CHECK(((int(*)(void))p)()==42);
    return 0;
}
/* Test the real module allocation branch with a stubbed allocator and
 * relocation status. A NULL buffer must never trigger a second size pass. */
static unsigned allocations,queries,links,releases;
static void *module_code;
static int requested, link_result;
static int allocation_test(int size_hint, int available, int status)
{
    TCCState *state = 0;
    allocations=queries=links=releases=0;
    module_code=NULL;
    requested=size_hint;
    link_result=status;
#undef malloc
#undef free
#define malloc(size) (allocations++,available ? (void *)words : NULL)
#define free(ptr) do { CHECK((ptr)==(void *)words); releases++; } while(0)
#define tcc_relocate(s,ptr) ((ptr) ? (links++,link_result) : (queries++,requested))
#include "allocation.inc"
        return -1;
    return 0;
#undef malloc
#undef free
#undef tcc_relocate
}

/* Sections keep their ELF alignment on a buffer of any alignment, the
 * size pass covers the worst-case skew, and bad alignments are refused. */
static Section blob;
static Section *aligned_sections[]={0,&code,&blob};
static int alignment_test(void)
{
    static const uint8_t bytes[8]={1,2,3,4,5,6,7,8};
    uint8_t *q=(uint8_t *)0x43300008; /* 8 bytes past a 64-byte line */
    int size;
    state=(TCCState){.output_type=TCC_OUTPUT_MEMORY,.nb_sections=3,.sections=aligned_sections};
    code=(Section){.data=(void*)words,.data_offset=16,.sh_flags=SHF_ALLOC|SHF_EXECINSTR};
    blob=(Section){.data=(void*)bytes,.data_offset=8,.sh_flags=SHF_ALLOC,.sh_addralign=64};
    size=tcc_relocate_ex(&state,NULL);
    CHECK(size==80+64);
    for(int i=-16;i<size+16;i++) q[i]=0xa5;
    CHECK(!tcc_relocate_ex(&state,q));
    CHECK(!(blob.sh_addr&63) && !(code.sh_addr&15));
    CHECK(code.sh_addr>=(unsigned)q && blob.sh_addr+8<=(unsigned)q+size);
    CHECK(blob.sh_addr>=code.sh_addr+16);
    CHECK(((uint8_t *)blob.sh_addr)[0]==1 && ((uint8_t *)blob.sh_addr)[7]==8);
    for(int i=-16;i<0;i++) CHECK(q[i]==0xa5);
    for(int i=size;i<size+16;i++) CHECK(q[i]==0xa5);
    /* A buffer already on a 64-byte line needs no skew. */
    CHECK(!tcc_relocate_ex(&state,(void *)0x43300040) && blob.sh_addr==0x43300080);
    blob.sh_addralign=48;
    CHECK(tcc_relocate_ex(&state,NULL)==-1 && state.nb_errors==1);
    blob.sh_addralign=8192;
    CHECK(tcc_relocate_ex(&state,NULL)==-1);
    blob.sh_addralign=8; /* below 16: placed on 16 as before */
    state.nb_errors=0;
    CHECK(tcc_relocate_ex(&state,NULL)==32+16);
    return 0;
}

static int test_section_alignment(void)
{
    static unsigned char arena[512] __attribute__((aligned(64)));
    Section data = {.sh_flags=SHF_ALLOC, .sh_addralign=32,
                    .data=(void *)words, .data_offset=sizeof words};
    Section bss = {.sh_flags=SHF_ALLOC, .sh_addralign=64,
                   .sh_type=SHT_NOBITS, .data_offset=7};
    Section *mixed[] = {NULL, &data, &bss};
    state = (TCCState){.sections=mixed, .nb_sections=3};
    words[0] = 0x12345678;
    int size = tcc_relocate_ex(&state, NULL);
    CHECK(size > 0 && size < sizeof arena - 64);
    for (unsigned skew=1; skew<=64; skew++) {
        unsigned char *base = arena + skew;
        memset(arena, 0xa5, sizeof arena);
        CHECK(tcc_relocate_ex(&state, base) == 0);
        CHECK(data.sh_addr >= (addr_t)base && !(data.sh_addr & 31));
        CHECK(bss.sh_addr >= data.sh_addr + sizeof words && !(bss.sh_addr & 63));
        CHECK(*(unsigned *)data.sh_addr == words[0]);
        CHECK(((unsigned char *)bss.sh_addr)[6] == 0);
        CHECK(state.runtime_plt_and_got >= (char *)bss.sh_addr + 7);
        CHECK(state.runtime_plt_and_got <= (char *)base + size);
        CHECK(base[-1] == 0xa5 && base[size] == 0xa5);
    }
    bss.sh_addralign = 3;
    CHECK(tcc_relocate_ex(&state, NULL) == -1);
    bss.sh_addralign = 64;
    bss.data_offset = 0x7fffffff;
    CHECK(tcc_relocate_ex(&state, NULL) == -1);
    bss.data_offset = 0x7fffffb0; /* payload fits, alignment slack does not */
    CHECK(tcc_relocate_ex(&state, NULL) == -1);
    return 0;
}

static int test(void)
{
    { int e=test_section_alignment(); if(e) return e; }
    { int e=alignment_test(); if(e) return e; }
    CHECK(allocation_test(-1,1,0)==-1 && !allocations && !module_code);
    CHECK(allocation_test(64,0,0)==-1 && queries==1 && !links && !module_code);
    CHECK(allocation_test(64,1,-1)==-1 && releases==1 && !module_code);
    CHECK(allocation_test(64,1,1)==-1 && releases==1 && !module_code);
    CHECK(allocation_test(64,1,0)==0 && !releases && module_code==words);
#include "sites.inc"
    static const uint32_t offsets[]={0x1000,0x1002,0x1fffffc,0x1fffffe,0xfe000000,0xfe000002,
                                     0x2000000,0x2000002,0xfdfffffe,0xfdfffffc};
    for(unsigned i=0;i<10;i++){
        unsigned base=0x43800000+i*0x10000;
        int e=execute(base,offsets[i],1,i>=6); if(e)return e;
        if(!(offsets[i]&3)){
            e=execute(base+0x8000,offsets[i],0,i>=6);if(e)return e;
        }
    }
    uint32_t *p=(uint32_t *)0x43200000;
    setup(0xebfffffe,R_ARM_CALL,0x47000001);
    CHECK(tcc_relocate_ex(&state,0)>0);
    state.arm_veneer_bytes=7;
    p[8]=p[0]=0x1357;
    CHECK(tcc_relocate_ex(&state,p)==-1 && p[0]==0x1357 && p[8]==0x1357);
    CHECK(state.nb_errors==1 && !state.runtime_plt_and_got_offset);
    setup(0xeafffffe,R_ARM_JUMP24,0x43200401);
    CHECK(tcc_relocate_ex(&state,0)>0 && !tcc_relocate_ex(&state,p));
    CHECK(p[1]==0xea000005 && p[9]==0x43200401);
    setup(0x1bffffff,R_ARM_CALL,0x47000001);
    CHECK(tcc_relocate_ex(&state,0)>0 && !tcc_relocate_ex(&state,p));
    CHECK(p[1]==0x1b000005 && p[9]==0x47000005);
    setup(0xebfffffe,R_ARM_CALL,0x47000001);
    state.arm_veneer_bytes=8; state.runtime_plt_and_got=(char *)0x46f00000;
    code.sh_addr=(unsigned)p;
    relocate_section(&state,&code);
    CHECK(state.nb_errors==1 && !state.runtime_plt_and_got_offset && words[1]==0xebfffffe);
    /* The size pass sees no placement. Two far calls require exactly
     * two entries, even if both destinations are the same symbol. */
    setup(0xebfffffe,R_ARM_CALL,0x47000003);
    rel[1]=rel[0]; rel[1].r_offset=8;
    reloc.data_offset=sizeof rel;
    words[2]=words[1];
    CHECK(tcc_relocate_ex(&state,NULL)==32+16+10240);
    p[12]=0x5678;
    CHECK(tcc_relocate_ex(&state,p)==0 && state.runtime_plt_and_got_offset==16);
    CHECK(p[9]==0x47000003 && p[11]==p[9] && p[12]==0x5678);
    return 0;
}
static void semi(unsigned op,void *param){
    register unsigned r0 asm("r0")=op,r1 asm("r1")=(unsigned)param;
    asm volatile("svc 0x123456":"+r"(r0):"r"(r1):"memory");
}
void run(void){
    unsigned e=test(),result[]={0x20026,e};
    semi(4,e?"FAIL relocation\n":"PASS executed 10 Thumb and 5 ARM calls, limits, capacity, addend, conditional, jump, unreachable stub, allocation failures, section alignment\n");
    semi(0x20,result);for(;;){}
}
asm(".global _start\n_start: ldr sp,=0x47f00000\nb run\n");
