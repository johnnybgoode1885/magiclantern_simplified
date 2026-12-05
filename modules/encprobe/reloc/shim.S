    .syntax unified
    .thumb
    .text
/* Wraps SetupParam (FE3B2EB6) called from the RAM StartUp copy. Canon picks H.264
 * level_idc 41 for resolution modes >= 3 (ctx+0x140, FE3B3290); the codec core then
 * aborts ("LevelIDC Error ... Correct Level IDC more than <50>"). After SetupParam
 * returns, set level 51 for modes >= 3. Stack arguments are left untouched. */
shim:
    adr.w   r12, slot
    str     lr, [r12]
    ldr     r12, =0xfe3b2eb7
    blx     r12
    push    {r0, r1, r2, r3}
    ldr     r0, =0xef28
    ldr     r0, [r0]
    ldr.w   r1, [r0, #0xf08]
    cmp     r1, #3
    blo     1f
    ldr.w   r1, [r0, #0x140]
    adr.w   r2, slot
    str     r1, [r2, #4]          /* level Canon chose */
    ldr     r1, level
    str.w   r1, [r0, #0x140]
1:  pop     {r0, r1, r2, r3}
    adr.w   r12, slot
    ldr     pc, [r12]
    .align 2
level:  .word 0x33
slot:   .word 0, 0
    .ltorg
