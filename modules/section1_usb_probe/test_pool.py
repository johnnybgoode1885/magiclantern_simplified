"""Exercise the paired sender with the USB ownership test harness."""
from pathlib import Path
s = Path('../usbraw4/tests/ownership.c').read_text()
s = s.replace('#include "../usbraw4.c"', '#include "sender.h"')
s = s.replace('#include <stdio.h>', '''
#ifdef __arm__
#undef assert
#define assert(x) do { if (!(x)) fail_line(__LINE__); } while (0)
static void fail_line(int error){asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(error):"r0","r7");}
#define puts(x) ((void)0)
#else
#include <stdio.h>
#endif''')
s = s.replace('unsigned j=allocs++;', '''unsigned j=allocs++;
    if(one_half==2)return (void *)(uintptr_t)(0x41000000u+j*0x01000000u+(j<10?0x20000000u:0));''')
s = s.replace('    one_half=1;', '''
    one_half=2;
    assert(reserve_pool() && count==6 && allocs==13);
    cancel_pool(); cancel_pool(); assert(!count && allocs==frees);
    one_half=1;''')
s += '''
#ifdef __arm__
void _start(void){fail_line(main());}
#endif
'''
Path('build/test_pool.c').write_text(s)
