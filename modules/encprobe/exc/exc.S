    .syntax unified
    .arm
    .text
/* Exception catcher for undef / prefetch abort / data abort (5D4, vectors at 0x0).
 * On the first exception: save registers, fault status/address, the interrupted mode's
 * sp/lr and 32 stack words. If the interrupted code ran in a task mode (usr/sys/svc),
 * resume that task in an msleep loop ("park") so the rest of the camera, USB included,
 * keeps running. Otherwise, or on later exceptions, hand over to Canon's handler.
 * Data block 'data':
 *  0 'EXCP', 4 count, 8 kind of first (1 und, 3 pabt, 4 dabt), C parked,
 *  10 orig und, 14 orig pabt, 18 orig dabt, 1C msleep,
 *  20..50 r0..r12, 54 lr_exc, 58 spsr, 5C cpsr, 60 DFSR, 64 DFAR, 68 IFSR, 6C IFAR,
 *  70 task sp, 74 task lr, 80..FC stack[32] */
und_entry:
    push    {r12}
    mov     r12, #1
    b       common
pabt_entry:
    push    {r12}
    mov     r12, #3
    b       common
dabt_entry:
    push    {r12}
    mov     r12, #4
common:
    push    {r0-r12}               /* [0..44] r0-r11, [48] kind, [52] r12 */
    adr     r0, data
    ldr     r1, [r0, #4]
    add     r1, r1, #1
    str     r1, [r0, #4]
    cmp     r1, #1
    bne     chain
    str     r12, [r0, #8]
    add     r1, r0, #0x20
    ldmia   sp, {r2-r12}           /* r0..r10 */
    stmia   r1!, {r2-r12}
    ldr     r2, [sp, #44]          /* r11 */
    ldr     r3, [sp, #52]          /* r12 */
    stmia   r1!, {r2, r3}
    str     lr, [r0, #0x54]
    mrs     r1, spsr
    str     r1, [r0, #0x58]
    mrs     r1, cpsr
    str     r1, [r0, #0x5c]
    mrc     p15, 0, r1, c5, c0, 0
    str     r1, [r0, #0x60]
    mrc     p15, 0, r1, c6, c0, 0
    str     r1, [r0, #0x64]
    mrc     p15, 0, r1, c5, c0, 1
    str     r1, [r0, #0x68]
    mrc     p15, 0, r1, c6, c0, 2
    str     r1, [r0, #0x6c]
    mrs     r2, cpsr
    mrs     r4, spsr
    and     r4, r4, #0x1f
    cmp     r4, #0x10
    moveq   r4, #0x1f
    bic     r3, r2, #0x1f
    orr     r3, r3, r4
    msr     cpsr_c, r3
    mov     r5, sp
    mov     r6, lr
    msr     cpsr_c, r2
    str     r5, [r0, #0x70]
    str     r6, [r0, #0x74]
    cmp     r5, #0x4000
    blo     1f
    cmp     r5, #0x40000000
    bhs     1f
    add     r7, r0, #0x80
    mov     r8, #32
2:  ldr     r9, [r5], #4
    str     r9, [r7], #4
    subs    r8, r8, #1
    bne     2b
1:  cmp     r4, #0x1f
    cmpne   r4, #0x13
    bne     chain
    ldr     r1, [r0, #0x1c]        /* no msleep pointer: don't park */
    cmp     r1, #0
    beq     chain
    mov     r1, #1
    str     r1, [r0, #0xc]
    adr     lr, park
    mrs     r1, spsr
    bic     r1, r1, #0x20          /* ARM state */
    bic     r1, r1, #0x06000000    /* IT[1:0] */
    bic     r1, r1, #0xfc00        /* IT[7:2] */
    bic     r1, r1, #0x80          /* IRQs on */
    msr     spsr_cxsf, r1
    pop     {r0-r11}
    add     sp, sp, #4
    pop     {r12}
    movs    pc, lr
chain:
    ldr     r12, [sp, #48]         /* kind */
    adr     r0, data
    cmp     r12, #1
    ldreq   r12, [r0, #0x10]
    cmp     r12, #3
    ldreq   r12, [r0, #0x14]
    cmp     r12, #4
    ldreq   r12, [r0, #0x18]
    str     r12, [sp, #48]
    pop     {r0-r11}
    ldr     r12, [sp, #4]
    ldr     pc, [sp], #8
park:
    mov     r0, #1000
    adr     r1, data
    ldr     r1, [r1, #0x1c]
    blx     r1
    b       park
    .align 3
data:
    .space 0x100
