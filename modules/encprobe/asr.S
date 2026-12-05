    .syntax unified
    .arm
    .text
    .global handler
handler:
    push    {r0-r12, lr}
    adr     r12, data
    ldr     r4, [r12, #4]
    add     r4, r4, #1
    str     r4, [r12, #4]
    cmp     r4, #1
    bne     tail
    add     r5, r12, #8
    stmia   r5, {r0-r3}
    str     sp, [r12, #0x18]
    str     lr, [r12, #0x3c]
    /* copy msg (r0) -> data+0x60, 63 chars max */
    mov     r6, r0
    add     r7, r12, #0x60
    bl      scopy
    ldr     r6, [r12, #0xc]
    add     r7, r12, #0xa0
    bl      scopy
    /* stack snapshot: 32 words above our saved regs */
    add     r6, sp, #56
    add     r7, r12, #0xe0
    mov     r8, #32
1:  ldr     r9, [r6], #4
    str     r9, [r7], #4
    subs    r8, r8, #1
    bne     1b
    /* clean dcache over data block (0x160 bytes) */
    mov     r6, r12
    add     r7, r12, #0x180
2:  mcr     p15, 0, r6, c7, c10, 1
    add     r6, r6, #32
    cmp     r6, r7
    blo     2b
    dsb
    /* write data block to the card */
    add     r0, r12, #0x40
    ldr     r4, [r12, #0x38]
    blx     r4
    adr     r12, data
    add     r0, r12, #0x40
    ldr     r4, [r12, #0x24]
    blx     r4
    adr     r12, data
    str     r0, [r12, #0x1c]
    cmn     r0, #1
    beq     tail
    cmp     r0, #0
    beq     tail
    mov     r5, r0
    orr     r1, r12, #0x40000000
    mov     r2, #0x160
    ldr     r4, [r12, #0x28]
    blx     r4
    mov     r0, r5
    adr     r12, data
    ldr     r4, [r12, #0x2c]
    blx     r4
tail:
    adr     r12, data
    ldr     r4, [r12, #0x34]
    cmp     r4, #0
    bne     chain
3:  mov     r0, #1000
    adr     r12, data
    ldr     r4, [r12, #0x30]
    blx     r4
    b       3b
chain:
    pop     {r0-r12, lr}
    adr     r12, data
    ldr     pc, [r12, #0x20]

/* r6 = src, r7 = dst; copies up to 63 bytes, NUL-terminates; skips if src == 0 */
scopy:
    mov     r8, #0
    cmp     r6, #0
    beq     5f
4:  ldrb    r9, [r6, r8]
    strb    r9, [r7, r8]
    cmp     r9, #0
    bxeq    lr
    add     r8, r8, #1
    cmp     r8, #63
    blo     4b
5:  strb    r8, [r7, r8]   /* r8 is 0 here only if src==0; otherwise writes 63 at end, fixed below */
    mov     r9, #0
    strb    r9, [r7, r8]
    bx      lr
    .align 5
data:
    .space 0x160
