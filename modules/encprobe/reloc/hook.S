    .syntax unified
    .arm
    .text
/* DryosDebugMsg replacement (entered from the 0xC14 stub via bx r12, ARM mode).
 * On the call from FE3B4B24 (lr = FE3B4B4B) in 4K (F08 >= 3) with a non-MJPEG codec and
 * the encoder not yet started (ctx+0x310 == 0), run the RAM copy of FE3B4B24 first.
 * It starts the H.264 encoder with the larger pool and sets ctx+0x310 = 1, so Canon's
 * own FE3B4B24 then skips its start. Everything else passes to 'orig' (0 = drop). */
hook:
    /* once armed (our 4K start ran), log calls into a 1024-entry ring that wraps:
     * lr, class, level, fmt, arg1, arg2, seq, 0. The per-frame '%s' chatter from FE413243
     * is skipped. The first encdrwrapErrorCBR or ASSERT message starts a 300-message
     * countdown; after it the ring freezes, so the readout's own USB traffic can't
     * overwrite what led up to the failure. */
    push    {r0-r5}
    adr     r4, ring
    ldr     r5, [r4, #8]
    cmp     r5, #0
    beq     1f
    ldr     r5, [r4]
    cmp     r5, #0
    beq     1f
    ldr     r12, noisy
    cmp     lr, r12
    beq     1f
    ldr     r12, [r4, #12]         /* countdown: 0 idle, 1 frozen, >1 running */
    cmp     r12, #1
    beq     1f
    subhi   r12, r12, #1
    strhi   r12, [r4, #12]
    bhi     2f
    ldr     r12, errcb
    cmp     lr, r12
    beq     3f
    ldr     r12, asrlo
    cmp     lr, r12
    blo     2f
    add     r12, r12, #0x200
    cmp     lr, r12
    bhs     2f
3:  mov     r12, #300
    str     r12, [r4, #12]
    ldr     r12, [r4, #4]
    str     r12, [r4, #16]         /* count at the first error */
2:  ldr     r12, [r4, #4]
    add     r12, r12, #1
    str     r12, [r4, #4]
    sub     r4, r12, #1
    lsl     r4, r4, #22
    lsr     r4, r4, #22            /* index mod 1024 */
    add     r5, r5, r4, lsl #5
    str     lr, [r5]
    stmib   r5, {r0-r3}
    ldr     r4, [sp, #24]          /* first stacked argument */
    str     r4, [r5, #20]
    str     r12, [r5, #24]
1:  pop     {r0-r5}
    ldr     r12, site
    cmp     lr, r12
    bne     pass
    push    {r0-r6, lr}
    adr     r4, hdata
    ldr     r5, [r4, #0]          /* enabled */
    cmp     r5, #0
    beq     out
    ldr     r5, ctxp
    ldr     r5, [r5]
    ldr     r6, [r5, #0x310]
    cmp     r6, #0
    bne     out
    add     r12, r5, #0xf00
    ldr     r6, [r12, #0x10]      /* F10 codec */
    cmp     r6, #4
    beq     out
    ldr     r6, [r12, #0x08]      /* F08 resolution mode */
    cmp     r6, #3
    blo     out
    ldr     r6, [r4, #4]
    add     r6, r6, #1
    str     r6, [r4, #4]          /* runs */
    adr     r6, ring
    mov     r5, #1
    str     r5, [r6, #8]          /* arm the log */
    ldr     r6, [r4, #8]          /* entry: RAM FE3B4B24 copy | 1 */
    blx     r6
    adr     r4, hdata
    ldr     r5, ctxp
    ldr     r5, [r5]
    ldr     r6, [r5, #0x310]
    str     r6, [r4, #12]         /* started flag after our run */
    add     r12, r5, #0x1000
    ldr     r6, [r12, #0x1c]
    str     r6, [r4, #16]         /* pool entry 0 */
    ldr     r6, smacp
    ldr     r6, [r6]
    cmp     r6, #0
    ldrne   r6, [r6]
    str     r6, [r4, #20]         /* codec cpuif right after the start (ctrl at 0x8628) */
out:
    pop     {r0-r6, lr}
pass:
    ldr     r12, orig
    cmp     r12, #0
    bxeq    lr
    bx      r12
site:   .word 0xfe3b4b4b
ctxp:   .word 0xef28
smacp:  .word 0x8628
orig:   .word 0
ring:   .word 0, 0, 0, 0, 0        /* log base (set by C), count, armed, countdown, count at error */
noisy:  .word 0xfe413243
errcb:  .word 0xfe3b2b03
asrlo:  .word 0xfe0de100
hdata:  .word 0, 0, 0, 0, 0, 0     /* enabled, runs, entry, 0x310 after, pool[0], cpuif */
/* Original DryosDebugMsg head (0xC14..0xC1F, overwritten by the stub), replayed:
 *   push {r0-r3}; ldr r2,[pc,#0x1c0] (literal at 0xDD8, value filled in at install);
 *   push.w {r4-r8,lr}; mov r6,r1; ldr r1,[r2]; then continue at 0xC20. */
    .thumb
    .align 2
dm_orig:
    push    {r0-r3}
    ldr     r2, dm_lit
    push.w  {r4-r8, lr}
    mov     r6, r1
    ldr     r1, [r2]
    ldr.w   pc, dm_back
    .align 2
dm_lit:  .word 0
dm_back: .word 0xc21
