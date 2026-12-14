#pragma once
#include <stdint.h>
#ifndef GET
#define GET(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#define PUT(a,v) do { (*(volatile uint32_t *)(uintptr_t)(a))=(v); __asm__ volatile("dsb sy":::"memory"); } while (0)
#define DELAY() msleep(10)
#endif
static struct { uint32_t v[6]; unsigned count; } result;
static int ready(void)
{
    return !lv && GET(0xfe3e02dc)==0xd2032802 && GET(0xfe4cbbe8)==0x4604b510 &&
        GET(0x9870)==0 && GET(0x9878)==0 && GET(0xf990)==0;
}
static void sample(void)
{
    if (result.count || !ready()) return;
    result.count=1;
    PUT(0xd209b5d0,0x03000010);
    PUT(0xd6005004,7);
    result.v[0]=GET(0xd209b5d0);
    result.v[1]=GET(0xd6005004);
    result.v[2]=GET(0xd6005000);
    result.v[3]=GET(0xd600500c);
    result.v[4]=GET(0xd6003010);
    result.v[5]=GET(0xd6003014);
    PUT(0xd6005004,0);
    PUT(0xd209b5d0,0);
    result.count=2;
}
