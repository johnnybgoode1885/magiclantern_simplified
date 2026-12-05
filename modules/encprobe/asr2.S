    .syntax unified
    .arm
    .text
handler:
    push    {r0-r12, lr}
    adr     r12, data
    ldr     r4, [r12, #4]
    add     r4, r4, #1
    str     r4, [r12, #4]
    /* ring of the first 4 asserts at data+0x160: line, lr, file, msg */
    cmp     r4, #4
    bhi     6f
    sub     r5, r4, #1
    add     r5, r12, r5, lsl #4
    add     r5, r5, #0x160
    str     r2, [r5]
    str     lr, [r5, #4]
    str     r1, [r5, #8]
    str     r0, [r5, #12]
6:  cmp     r4, #1
    bne     tail
    add     r5, r12, #8
    stmia   r5, {r0-r3}
    str     sp, [r12, #0x18]
    str     lr, [r12, #0x3c]
    mov     r6, r0
    add     r7, r12, #0x60
    bl      scopy
    ldr     r6, [r12, #0xc]
    add     r7, r12, #0xa0
    bl      scopy
    add     r6, sp, #56
    add     r7, r12, #0xe0
    mov     r8, #32
1:  ldr     r9, [r6], #4
    str     r9, [r7], #4
    subs    r8, r8, #1
    bne     1b
tail:
    adr     r12, data
    ldr     r4, [r12, #0x34]
    cmp     r4, #1
    beq     chain
    cmp     r4, #2
    beq     ret
3:  mov     r0, #1000
    adr     r12, data
    ldr     r4, [r12, #0x30]
    blx     r4
    b       3b
ret:
    pop     {r0-r12, lr}
    bx      lr
chain:
    pop     {r0-r12, lr}
    adr     r12, data
    ldr     pc, [r12, #0x20]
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
5:  mov     r9, #0
    strb    r9, [r7, r8]
    bx      lr
    .align 5
data:
    .space 0x1a0
