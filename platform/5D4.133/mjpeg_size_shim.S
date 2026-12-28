/* MJPEG width shim for Canon's TCM memcpy at 0x80007C24 (5D4 1.3.3), core build of the UHD kit's uhd_shim.S
 * (Hardware 2026-12-27 run uhd2: every frame of a 25p take 3840x2160 through both
 * JPEG cores). Here the width, X and the expected height are words set by mjpeg_heights.c, and the MOV header is
 * written by mjpeg_heights.c at each frame's ENCDRWRAP_StartEncode, so the block calls nothing.
 *
 *   path 1  "[JPW] Core1 GO": FE5C77CA -> FE54B1B0, 56-byte descriptor copied at FE54B1C4 (lr FE54B1C9)
 *           d0 src, d1 1, d2 pitch, d3 width, d4 H, d5 X, d6 Y, d7 out W, d8 out H, d9 list, d10 n, d11 FEB540B4,
 *           d12 job+8, d13 FEB53DF8
 *   path 2  "[JPW] Core2 GO": FE5C79C6 -> FE54B23E, 60-byte descriptor copied at FE54B254 (lr FE54B259)
 *           w0 = 0 (11/6 only with Canon's Log gamma flag), then w1..w14 = d0..d13 of path 1
 * Miss: Canon's first two instructions replayed (push {r4,lr}; subs r2,r2,#32), on to 0x80007C2C.
 * Hit: the copy runs through 0x80007C24 (a miss now); the new block must hold pitch 4096, read and out width 4096,
 * H and out H = mjs_shim_h (2160, or the height the take was set to), X = Y = 0 and Canon's two table words (and
 * w0 = 0 on path 2). With mjs_shim_mode 1, read and out width become mjs_shim_w and X mjs_shim_x.
 * The block runs in place inside the core (never unloaded). No call leaves it.                                   */
    .syntax unified
    .arm
    .text
    .balign 4
    .global mjs_shim_start, mjs_shim_end
mjs_shim_start:
    ldr     ip, L_lr
    cmp     lr, ip
    cmpeq   r2, #56
    beq     hit1
    ldr     ip, L_lr2
    cmp     lr, ip
    cmpeq   r2, #60
    beq     hit2
    push    {r4, lr}
    adr     r4, misses
    ldr     ip, [r4]
    add     ip, ip, #1
    str     ip, [r4]
    subs    r2, r2, #32
    ldr     pc, L_cont
hit1:
    mov     ip, #0
    b       hit
hit2:
    mov     ip, #4
hit:
    push    {r0, r3, r4, r5, ip, lr}   @ destination, pad, r4, r5, path offset, lr: sp stays 8-aligned
    ldr     ip, L_entry
    blx     ip                      @ Canon's copy, through 0x80007C24 (lr = here: a miss)
    ldr     r4, [sp]
    ldr     r5, [sp, #16]
    adr     ip, hits
    add     ip, ip, r5, lsl #2
    ldr     r4, [ip]
    add     r4, r4, #1
    str     r4, [ip]
    ldr     r4, [sp]
    cmp     r5, #0
    ldrne   ip, [r4]                @ path 2: w0 must be 0
    cmpne   ip, #0
    bne     odd
    add     r4, r4, r5
    ldr     ip, [r4, #8]            @ pitch
    cmp     ip, #4096
    ldreq   ip, [r4, #12]           @ read width
    cmpeq   ip, #4096
    ldreq   ip, [r4, #28]           @ output width
    cmpeq   ip, #4096
    bne     odd
    ldr     r5, exp_h
    ldr     ip, [r4, #16]           @ height
    cmp     ip, r5
    ldreq   ip, [r4, #32]           @ output height
    cmpeq   ip, r5
    ldreq   ip, [r4, #20]           @ X
    cmpeq   ip, #0
    ldreq   ip, [r4, #24]           @ Y
    cmpeq   ip, #0
    bne     odd
    ldr     ip, [r4, #44]
    ldr     r5, L_d11
    cmp     ip, r5
    ldreq   ip, [r4, #52]
    ldreq   r5, L_d13
    cmpeq   ip, r5
    bne     odd
    ldr     r5, [sp, #16]
    adr     ip, seen
    add     ip, ip, r5, lsl #2
    ldr     r5, [ip]
    add     r5, r5, #1
    str     r5, [ip]
    ldr     r5, mode
    cmp     r5, #1
    bne     out
    ldr     r5, new_w
    str     r5, [r4, #12]
    str     r5, [r4, #28]
    ldr     r5, new_x
    str     r5, [r4, #20]
    ldr     r5, [sp, #16]
    adr     ip, changed
    add     ip, ip, r5, lsl #2
    ldr     r5, [ip]
    add     r5, r5, #1
    str     r5, [ip]
    b       out
odd:                                @ keep the first hit that does not match: path offset + 1, then 15 words
    adr     ip, odd_n
    ldr     r4, [ip]
    cmp     r4, #0
    bne     out
    ldr     r5, [sp, #16]
    add     r4, r5, #1
    str     r4, [ip], #4
    ldr     r4, [sp]
    mov     r5, #14
    ldr     ip, [sp, #16]
    add     r5, r5, ip, lsr #2
    adr     ip, odd_w
1:  ldr     lr, [r4], #4
    str     lr, [ip], #4
    subs    r5, r5, #1
    bne     1b
out:
    add     sp, sp, #8
    pop     {r4, r5, ip, lr}
    bx      lr
    .balign 4
L_lr:    .word 0xfe54b1c9
L_lr2:   .word 0xfe54b259
L_cont:  .word 0x80007c2c
L_entry: .word 0x80007c24
L_d11:   .word 0xfeb540b4
L_d13:   .word 0xfeb53df8
    .global mjs_shim_mode, mjs_shim_w, mjs_shim_x, mjs_shim_h, mjs_shim_misses, mjs_shim_hits, mjs_shim_seen
    .global mjs_shim_changed, mjs_shim_odd_n, mjs_shim_odd_w
mjs_shim_mode:
mode:    .word 0                    @ 0 count only, 1 change the descriptor
mjs_shim_w:
new_w:   .word 4096
mjs_shim_x:
new_x:   .word 0
mjs_shim_h:
exp_h:   .word 2160
mjs_shim_misses:
misses:  .word 0
mjs_shim_hits:
hits:    .word 0                    @ path 2 counters are 16 bytes further (word index + 4)
mjs_shim_seen:
seen:    .word 0
mjs_shim_changed:
changed: .word 0
    .word 0
    .word 0                         @ hits2
    .word 0                         @ seen2
    .word 0                         @ changed2
mjs_shim_odd_n:
odd_n:   .word 0
mjs_shim_odd_w:
odd_w:   .space 60
    .balign 4
mjs_shim_end:
