#!/usr/bin/env python3
"""Writes hdrplus_loops.h, the inner loops of the quick merge in assembler.

The camera's Cortex-R4 runs a single load or store and a plain instruction in
one cycle, if neither needs the other's result. Multiplications and double
loads run alone. Results of loads and multiplications can be used one cycle
later, and one more if they are shifted or multiplied. So the loops are
written here in reading order and this script finds an order that wastes few
cycles. Same script, same output.

    python3 hdrplus_loops.py > hdrplus_loops.h
"""
import random

LATENCY = {'ld': 2, 'st': 0, 'mul': 2, 'alu': 1}


class Loop:
    """Instructions with named values: {x} in the text is a value that gets a
    register from the pool, anything else is a fixed register. A use may be
    marked ! (needed early, as shifted or multiplied) or ~ (late, as a sum or
    data to store)."""

    def __init__(self):
        self.ops = []

    def add(self, text, sets, uses, kind='alu'):
        self.ops.append((text, sets.split(), uses.split(), kind))

    def needs(self):
        last, users, needs = {}, {}, []
        for i, (_, sets, uses, _) in enumerate(self.ops):
            need = []
            for use in uses:
                name = use.rstrip('!~')
                if name in last:
                    wait = LATENCY[self.ops[last[name]][3]] + (use[-1] == '!')
                    if use[-1] == '~':
                        wait = max(1, wait - 1)
                    need.append((last[name], wait))
                users.setdefault(name, []).append(i)
            for name in sets:       # after all who want the value before
                need += [(j, 0) for j in users.pop(name, []) if j != i]
                if name in last:
                    need.append((last[name], 1))
                last[name] = i
            needs.append(need)
        return needs

    def order(self, pool, tries=600):
        """(cycles, lines) of the best order found that fits the pool"""
        ops, needs, n = self.ops, self.needs(), len(self.ops)
        rand = random.Random(1)
        after = [[] for _ in ops]
        for i in range(n):
            for j, wait in needs[i]:
                after[j].append((i, wait))
        height = [1] * n
        for i in reversed(range(n)):
            height[i] = max([height[k] + wait for k, wait in after[i]] + [1])
        fixed = set(x for o in ops for x in o[1] + [u.rstrip('!~') for u in o[2]] if '{' + x not in o[0] and '{=' + x not in o[0])
        wants = [set(u.rstrip('!~') for u in o[2]) - fixed for o in ops]
        gives = [set(o[1]) - fixed for o in ops]
        best = None
        for attempt in range(tries):
            noise = rand.choice([.5, 1, 2, 4]) if attempt else 0
            steep, spare, ahead = rand.choice([.05, .1, .2, .4, .8]), rand.choice([0, 1, 2]), rand.choice([10, 14, 20, 30])
            rank = [height[i] * steep - i * .25 + rand.random() * noise for i in range(n)]
            open_, early = [len(x) for x in needs], [0] * n
            ready, left = {i for i in range(n) if not open_[i]}, {}
            for w in wants:
                for x in w:
                    left[x] = left.get(x, 0) + 1
            place, free, lines, done, cycle, idle, low = {}, list(pool), [], [False] * n, 0, 0, 0
            while len(lines) < n and idle < 12 and (not best or cycle < best[0]):
                now, first = set(), None
                while len(now) < 2:
                    fit = []
                    for i in ready:
                        kind = ops[i][3]
                        if early[i] > cycle or i > low + ahead:
                            continue
                        if now and (first not in ('ld', 'st') or kind != 'alu' or any(j in now and wait for j, wait in needs[i])):
                            continue
                        new = len(gives[i] - place.keys())
                        room = len(free) + sum(left[x] == 1 for x in wants[i])
                        if new > room or (new and kind == 'ld' and len(free) <= spare and i > low + 6):
                            continue
                        fit.append((rank[i] + 3 * (not now and kind in ('ld', 'st')), i))
                    if not fit:
                        break
                    i = max(fit)[1]
                    ready.discard(i)
                    now.add(i)
                    done[i] = True
                    text = ops[i][0]
                    for x in sorted(wants[i]):
                        text = text.replace('{' + x + '}', place[x])
                        left[x] -= 1
                        if not left[x]:
                            free.append(place.pop(x))
                    for x in sorted(gives[i]):
                        if x not in place:
                            place[x] = free.pop()
                        text = text.replace('{=' + x + '}', place[x])
                    lines.append(text)
                    for k, wait in after[i]:
                        early[k] = max(early[k], cycle + wait)
                        open_[k] -= 1
                        if not open_[k]:
                            ready.add(k)
                    first = ops[i][3]
                    while low < n and done[low]:
                        low += 1
                idle = 0 if now else idle + 1
                cycle += 1
            if len(lines) == n and (not best or cycle < best[0]):
                best = cycle, lines
        return best


def out(*lines):
    for line in lines:
        print('    "%s\\n\\t"' % line)


def comment(text):
    print('    /* %s */' % text)


def begin(name):
    out('.balign 32', '.global ' + name, '.type %s, %%function' % name, name + ':')


def end(name):
    out('.size %s, . - %s' % (name, name))


def loop(what, body, pool):
    cycles, lines = body.order(pool)
    comment('%s: %d instructions in %d cycles' % (what, len(lines), cycles))
    out(*lines)


# ---- 16 samples of 14 bits without gaps ----
def unpack():
    """Seven words, first sample highest, little-endian halfwords. A sample
    inside a word is turned into place. For one across two words, pkhbt first
    puts the halfwords with its parts together. Out come 4 times the samples."""
    b = Loop()
    for i in range(7):
        b.add('ldr {=w%d}, [r0, #%d]' % (i, 4 * i), 'w%d' % i, 'r0', 'ld')

    def across(name, v, w):
        b.add('pkhbt {=%s}, {%s}, {%s}' % (name, v, w), name, v + ' ' + w)

    def turn(name, v, by):
        b.add('ror {=%s}, {%s}, #%d' % (name, v, by), name, v + '!')

    def down(i, top, low, by):      # top is in place, low comes down
        b.add('pkhtb {=p%d}, {%s}, {%s}%s' % (i, top, low, ', asr #%d' % by if by else ''), 'p%d' % i, top + ' ' + low + ('!' if by else ''))

    def up(i, low, top, by):
        b.add('pkhbt {=p%d}, {%s}, {%s}, lsl #%d' % (i, low, top, by), 'p%d' % i, low + ' ' + top + '!')

    turn('a0', 'w0', 2), down(0, 'a0', 'w0', 0)
    across('b1', 'w1', 'w0'), turn('a1', 'w1', 6), down(1, 'a1', 'b1', 4)
    across('b2', 'w2', 'w1'), turn('a2', 'w2', 10), down(2, 'a2', 'b2', 8)
    across('b3', 'w3', 'w2'), turn('a3', 'w3', 14), down(3, 'a3', 'b3', 12)
    across('b4', 'w4', 'w3'), turn('a4', 'b4', 18), down(4, 'a4', 'w3', 16)
    across('b5', 'w5', 'w4'), turn('a5', 'w4', 20), up(5, 'a5', 'b5', 10)
    across('b6', 'w6', 'w5'), turn('a6', 'w5', 24), up(6, 'a6', 'b6', 6)
    turn('a7', 'w6', 28), up(7, 'a7', 'w6', 2)
    for i in range(8):
        b.add('and {=q%d}, {p%d}, lr' % (i, i), 'q%d' % i, 'p%d lr' % i)
        b.add('str {q%d}, [r1, #%d]' % (i, 4 * i), 'm%d' % i, 'q%d~ r1' % i, 'st')
    b.add('pld [r0, #92]', 'none', 'r0', 'ld')
    b.add('subs r2, r2, #1', 'r2', 'r2')
    begin('hdrplus_unpack')
    out('push    {r4-r11, lr}', 'movw    lr, #0xfffc', 'orr     lr, lr, lr, lsl #16', '1:')
    loop('16 samples', b, ['r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12'])
    out('add     r0, r0, #28', 'add     r1, r1, #32', 'bne     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_unpack')


def narrow():
    """16 samples from 4 times their value"""
    begin('hdrplus_narrow')
    out('push    {r4-r10, lr}', '1:', 'ldr     r3, [r0]', 'pld     [r0, #32]')
    for i in range(1, 8):
        out('ldr     r%d, [r0, #%d]' % (3 + i, 4 * i))
        if i >= 2:
            out('lsr     r%d, r%d, #2' % (i + 1, i + 1))
    out('add     r0, r0, #32', 'lsr     r9, r9, #2', 'subs    r2, r2, #1',
        'lsr     r10, r10, #2', 'stmia   r1!, {r3-r10}', 'bne     1b', 'pop     {r4-r10, pc}')
    end('hdrplus_narrow')


# ---- small copies ----
def shrink():
    """Four small samples and what they add to a coarse one, from 4 times the
    samples: halving the first two sums loses nothing."""
    b = Loop()
    for k in range(4):
        for j, r in enumerate(('r0', 'r1')):
            for i in range(2):
                b.add('ldr {=x%d%d%d}, [%s, #%d]' % (k, j, i, r, 8 * k + 4 * i), 'x%d%d%d' % (k, j, i), r, 'ld')
            b.add('uhadd16 {=y%d%d}, {x%d%d0}, {x%d%d1}' % (k, j, k, j, k, j), 'y%d%d' % (k, j), 'x%d%d0 x%d%d1' % (k, j, k, j))
        b.add('uhadd16 {=z%d}, {y%d0}, {y%d1}' % (k, k, k), 'z%d' % k, 'y%d0 y%d1' % (k, k))
    for i in range(2):
        p, q = 'z%d' % (2 * i), 'z%d' % (2 * i + 1)
        b.add('pkhbt {=e%d}, {%s}, {%s}, lsl #16' % (i, p, q), 'e%d' % i, p + ' ' + q + '!')
        b.add('pkhtb {=o%d}, {%s}, {%s}, asr #16' % (i, q, p), 'o%d' % i, q + ' ' + p + '!')
        b.add('uhadd16 {=h%d}, {e%d}, {o%d}' % (i, i, i), 'h%d' % i, 'e%d o%d' % (i, i))
        b.add('uhadd16 {=s%d}, {h%d}, r7' % (i, i), 's%d' % i, 'h%d r7' % i)
        b.add('str {s%d}, [r2, #%d]' % (i, 4 * i), 'm%d' % i, 's%d~ r2' % i, 'st')
    b.add('uadd16 {=t}, {s0}, {s1}', 't', 's0 s1')
    b.add('uxth {=u}, {t}', 'u', 't!')
    b.add('add {=v}, {u}, {t}, lsr #16', 'v', 'u t!')
    b.add('ldrh {=c}, [r3]', 'c', 'r3', 'ld')
    b.add('add {=d}, {c}, {v}, lsr #3', 'd', 'c v!')
    b.add('strh {d}, [r3], #2', 'r3 m3', 'd~ r3', 'st')
    b.add('subs r12, r12, #1', 'r12', 'r12')
    begin('hdrplus_shrink')
    out('ldr     r12, [sp]', 'push    {r4-r11, lr}', 'mov     r7, #0', '1:')
    # Prefetch the last word's line of the lower row on entry. After both
    # rows have arrived, start the upper row's next line during reduction.
    cycles, lines = b.order(['r4', 'r5', 'r6', 'r8', 'r9', 'r10', 'r11', 'lr'])
    split = 1 + max(i for i, op in enumerate(lines) if '[r0,' in op or '[r1,' in op)
    comment('4 small samples: %d instructions in %d cycles plus two hints' % (len(lines), cycles))
    out('pld     [r1, #28]', *lines[:split], 'pld     [r0, #60]', *lines[split:])
    out('add     r0, r0, #32', 'add     r1, r1, #32', 'add     r2, r2, #8', 'bne     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_shrink')


# ---- how a tile differs ----
def coarse():
    """198 unsigned halfwords at stride four. Keep two differences in flight."""
    name = 'hdrplus_coarse_row'
    begin(name)
    out('push    {r4-r8, lr}', 'mov     r2, #22', 'mov     r12, #0', '1:')
    for i in range(11):
        if i < 9:
            out('ldrh    r%d, [r0, #%d]' % (3 + 2 * (i % 3), i * 4))
        if i >= 2:
            a = 3 + 2 * ((i - 2) % 3)
            out('subs    r%d, r%d, r%d' % (a, a, a + 1))
        if i < 9:
            out('ldrh    r%d, [r1, #%d]' % (4 + 2 * (i % 3), i * 4))
        if i >= 2:
            out('rsbmi   r%d, r%d, #0' % (a, a), 'add     r12, r12, r%d' % a)
    out('add     r0, r0, #36', 'add     r1, r1, #36', 'subs    r2, r2, #1', 'bne     1b',
        'mov     r0, r12', 'pop     {r4-r8, pc}')
    end(name)


def apart(pairs, odd):
    """Sum of |a - b| over rows. a is packed tightly; for odd b it begins with
    the first and the last sample, and the pairs are those from the second on.
    Stops above a limit. ssub16 notes which halves are not negative, sel picks
    1 or -1 for them, and smlad does the rest."""
    name = 'hdrplus_apart_%d%s' % (pairs, 'odd' if odd else 'even')
    b = Loop()
    for i in range(pairs):
        b.add('ldr {=x%d}, [r0, #%d]' % (i, 4 * i), 'x%d' % i, 'r0', 'ld')
        if odd and not i:
            b.add('ldrh {=f}, [r1]', 'f', 'r1', 'ld')
            b.add('ldrh {=l}, [r1, #%d]' % (4 * pairs - 2), 'l', 'r1', 'ld')
            b.add('orr {=y0}, {f}, {l}, lsl #16', 'y0', 'f l!')
        else:
            b.add('ldr {=y%d}, [r1, #%d]' % (i, 4 * i - 2 * odd), 'y%d' % i, 'r1', 'ld')
        b.add('ssub16 {=d%d}, {x%d}, {y%d}' % (i, i, i), 'd%d ge' % i, 'x%d y%d' % (i, i))
        b.add('sel {=s%d}, r10, r11' % i, 's%d' % i, 'ge')
        b.add('smlad r12, {d%d}, {s%d}, r12' % (i, i), 'r12', 'd%d! s%d! r12~' % (i, i), 'mul')
    b.add('subs r3, r3, #1', 'r3', 'r3')
    begin(name)
    out('ldr     r12, [sp]', 'push    {r4-r11, lr}', 'mov     lr, r12', 'mov     r12, #0',
        'movw    r10, #1', 'movt    r10, #1', 'mvn     r11, #0', '1:', 'add     r4, r1, r2', 'pld     [r4]', 'pld     [r4, #32]')
    loop('a row', b, ['r4', 'r5', 'r6', 'r7', 'r8', 'r9'])
    out('add     r0, r0, #%d' % (4 * pairs), 'add     r1, r1, r2', 'beq     2f', 'cmp     r12, lr',
        'bls     1b', '2:', 'mov     r0, r12', 'pop     {r4-r11, pc}')
    end(name)


# ---- compare and add ----
def clipped():
    """Inspect raw samples only after the other tests pass. r1 is bytes."""
    name = 'hdrplus_clipped'
    begin(name)
    out('push    {r4-r8, lr}', 'mov     r3, #16', 'mov     lr, #0x8000',
        'orr     lr, lr, lr, lsl #16', '1:')
    b = Loop()
    for i in range(8):
        b.add('ldr {=x%d}, [r0, #%d]' % (i, 4 * i), 'x%d' % i, 'r0', 'ld')
        b.add('add {=y%d}, r2, {x%d}, lsr #2' % (i, i), 'y%d' % i, 'r2 x%d!' % i)
    b.add('orr r12, {y0}, {y1}', 'r12', 'y0 y1')
    for i in range(2, 8):
        b.add('orr r12, r12, {y%d}' % i, 'r12', 'r12 y%d' % i)
    loop('clip test', b, ['r4', 'r5', 'r6', 'r7', 'r8'])
    out('tst     r12, lr', 'bne     2f', 'subs    r3, r3, #1', 'add     r0, r0, r1',
        'bne     1b', '2:', 'mov     r0, r3', 'pop     {r4-r8, pc}')
    end(name)


def across(n, lit, clip):
    """A row of 16 samples. r0 sum, r1 4 times the shot, r2 r3 gains, r11
    squares, r12 differences. On the way a line of the shot is loaded ahead. lr collects clipped samples, r10 is what to add. Without clip
    lr is the upper half of that and r10 the lower one."""
    b = Loop()
    for i in range(8):
        v = {k: k + str(i) for k in 'xyvabzwtdefgs'}
        def add(text, sets, uses, kind='alu'):
            b.add(text.format(**{k: '{%s}' % x for k, x in v.items()}, **{k.upper(): '{=%s}' % x for k, x in v.items()}),
                  ' '.join(v.get(s, s) for s in sets.split()),
                  ' '.join(v.get(u.rstrip('!~'), u.rstrip('!~')) + u[len(u.rstrip('!~')):] for u in uses.split()), kind)
        add('ldr {Y}, [r1, #%d]' % (4 * i), 'y', 'r1', 'ld')
        add('ldr {X}, [r0, #%d]' % (4 * i), 'x', 'r0', 'ld')
        if clip:
            add('orr lr, lr, {y}', 'lr', 'lr y')
        add('lsr {V}, {y}, #2', 'v', 'y!')
        val = 'v'
        if lit and clip:
            add('smulwb {A}, r2, {v}', 'a', 'r2 v!', 'mul')
            add('smulwt {B}, r3, {v}', 'b', 'r3 v!', 'mul')
            add('pkhbt {W}, {a}, {b}, lsl #16', 'w', 'a b!')
            add('uadd16 {Z}, {w}, r10', 'z', 'w r10')
        elif lit:
            add('smlawb {A}, r2, {v}, r10', 'a', 'r2 v! r10', 'mul')
            add('smlawt {B}, r3, {v}, lr', 'b', 'r3 v! lr', 'mul')
            add('pkhbt {Z}, {a}, {b}, lsl #16', 'z', 'a b!')
        if lit:
            add('usat16 {S}, #14, {z}', 's', 'z')
            val = 's'
        elif n >= 5:
            # Exact half gain with offsets of 0 or 1. r10 holds twice
            # the offset in both lanes, so this is floor(v/2) + offset.
            add('uhadd16 {S}, {v}, r10', 's', 'v r10')
            val = 's'
        y = '{%s}' % val
        add(('uadd16' if n else 'usub16') + ' {T}, {x}, ' + y, 't', 'x ' + val)
        add('str {t}, [r0, #%d]' % (4 * i), 'm%d' % i, 't~ r0', 'st')
        if not n:
            continue
        if n < 3:
            add('usub16 {D}, {x}, ' + y, 'd', 'x ' + val)
            if n == 2:
                add('usub16 {D}, {d}, ' + y, 'd', 'd ' + val)
        else:
            if n == 6:
                add('add {G}, %s, %s, lsl #1' % (y, y), 'g', val + '!')
                add('lsl {F}, {g}, #1', 'f', 'g!')
            else:
                add({3: 'add {F}, %s, %s, lsl #1', 5: 'add {F}, %s, %s, lsl #2', 7: 'rsb {F}, %s, %s, lsl #3'}[n] % (y, y), 'f', val + '!')
            add('uhsub16 {D}, {x}, {f}', 'd', 'x f')
        add('ssat16 {E}, #12, {d}', 'e', 'd')
        add('smlad r11, {e}, {e}, r11', 'r11', 'e! r11~', 'mul')
        add('sadd16 r12, r12, {e}', 'r12', 'r12 e')
        if i == 3:
            ahead(b, 12)
    return b


def ahead(b, at):
    """In the middle of a row, as two loads ahead at once wait for each other"""
    b.add('ldr {=ahead}, [sp, #%d]' % at, 'ahead', 'r12', 'ld')
    b.add('pld [{ahead}]', 'none', 'ahead!', 'ld')


def step(n, lit, clip):
    """The struct is hq_step. Same light: r2 is the struct and r3 the pairs of
    rows done. Else r4 and r6 between the rows, and both are on the stack with
    the next offset. Above them is what the row loads ahead of the shot."""
    name = 'hdrplus_step_%d%d%d' % (n, lit, clip)
    at, done = ('r4', 'r6') if lit else ('r2', 'r3')
    pool = ['r4', 'r5', 'r6', 'r7', 'r8', 'r9'] + ([] if lit else ['r10'] + ([] if clip else ['lr']))
    halves = n >= 5 and not lit
    if halves:
        pool.remove('r10')
    row = across(n, lit, clip).order(pool)
    split = ['asr     lr, r10, #16', 'sxth    r10, r10'] if lit and not clip else []
    begin(name)
    out('push    {r4-r11, lr}', 'sub     sp, sp, #16')
    out(*['mov     %s, r0' % at, 'mov     %s, #0' % done, 'ldr     r0, [%s]' % at, 'ldr     r1, [%s, #4]' % at, 'mov     r11, #0', 'mov     lr, #0'])
    if lit:
        out('str     r4, [sp]', 'str     r6, [sp, #4]', 'ldr     r7, [r4, #16]')
    out('1:', 'ldr     r5, [%s, #8]' % at)
    if lit:
        out('and     r8, r6, #1', 'ldr     r10, [r7], #4', 'add     r8, r4, r8, lsl #3', 'str     r7, [sp, #8]', 'ldrd    r2, r3, [r8, #20]')
    if n:
        out('ldr     r9, [%s, #72]' % at)
    out('add     r5, r0, r5, lsl #1', 'mov     r12, #0', 'pld     [r5]', *split)
    if n:
        out('add     r9, r1, r9, lsl #1', 'add     r9, r9, #28', 'str     r9, [sp, #12]')
    if halves:
        # The first row in each pair has zero rounding offset.
        out('mov     r10, #0')
    comment('a row: %d instructions in %d cycles' % (len(row[1]), row[0]))
    out(*row[1])
    if lit:
        out('ldr     r4, [sp]', 'ldr     r7, [sp, #8]', 'ldr     r6, [sp, #4]')
    out('ldr     r5, [%s, #8]' % at, 'ldr     r9, [%s, #72]' % at, 'add     r1, r1, r9, lsl #1')
    if lit:
        out('ldr     r10, [r7], #4')
    out('tst     %s, #1' % done, 'add     r0, r0, r5, lsl #1')
    if lit:
        out('str     r7, [sp, #8]')
    if n:
        out('rsbeq   r9, r9, #0')
    out('rsbeq   r5, r5, #0', 'cmp     %s, #7' % done, 'add     r5, r0, r5', 'ldreq   r5, [%s, #68]' % at, 'pld     [r5]', *split)
    if n:
        out('add     r9, r1, r9', 'ldreq   r9, [%s, #64]' % at, 'add     r9, r9, #28', 'str     r9, [sp, #12]')
    if halves:
        # The second has offset 1 for pairs 2, 3, 6, 7.
        out('and     r10, r3, #2', 'orr     r10, r10, r10, lsl #16')
    out(*row[1])
    if lit:
        out('ldr     r4, [sp]', 'ldr     r6, [sp, #4]', 'ldr     r7, [sp, #8]')
    out('ldr     r5, [%s, #8]' % at)
    if n:
        out('and     r10, %s, #1' % done, 'ldr     r8, [%s, #12]' % at, 'add     r10, %s, r10, lsl #3' % at)
        out('ldr     r9, [r10, #36]', 'cmp     r11, r8', 'ldr     r8, [r10, #40]',
            'sxtah   r9, r9, r12', 'str     r9, [r10, #36]', 'sxtah   r8, r8, r12, ror #16', 'str     r8, [r10, #40]', 'bhi     3f')
    out('tst     %s, #1' % done, 'ldr     r9, [%s, #60]' % at, 'add     %s, %s, #1' % (done, done))
    if lit:
        out('str     r6, [sp, #4]')
    out('ldr     r8, [%s, #72]' % at, 'subeq   r1, r1, r8', 'addne   r1, r1, r8')
    out('subeq   r0, r0, r5', 'addne   r0, r0, r5', 'cmp     %s, r9' % done, 'blo     1b')
    if n:
        out('b       4f', '3:', 'add     %s, %s, #1' % (done, done), '4:')
    if not clip:
        out('mov     lr, #0')
    out('str     lr, [%s, #52]' % at, 'str     r11, [%s, #56]' % at, 'mov     r0, %s' % done, 'add     sp, sp, #16', 'pop     {r4-r11, pc}')
    end(name)


# ---- another light for a small copy ----
def light():
    """r0 to r1, two samples: r2 gain, lr offset. Kept in 0..32767."""
    b = Loop()
    for i in range(4):
        b.add('ldr {=x%d}, [r0, #%d]' % (i, 4 * i), 'x%d' % i, 'r0', 'ld')
        b.add('smlawb {=a%d}, r2, {x%d}, r3' % (i, i), 'a%d' % i, 'x%d! r2 r3' % i, 'mul')
        b.add('smlawt {=b%d}, r2, {x%d}, r3' % (i, i), 'b%d' % i, 'x%d! r2 r3' % i, 'mul')
        b.add('usat {=c%d}, #15, {a%d}' % (i, i), 'c%d' % i, 'a%d!' % i)
        b.add('usat {=d%d}, #15, {b%d}' % (i, i), 'd%d' % i, 'b%d!' % i)
        b.add('orr {=e%d}, {c%d}, {d%d}, lsl #16' % (i, i, i), 'e%d' % i, 'c%d d%d!' % (i, i))
        b.add('str {e%d}, [r0, #%d]' % (i, 4 * i), 'm%d' % i, 'e%d~ r0' % i, 'st')
    b.add('pld [r0, #64]', 'none', 'r0', 'ld')
    begin('hdrplus_light')
    out('push    {r4-r11, lr}', '1:')
    loop('8 samples', b, ['r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12', 'lr'])
    out('add     r0, r0, #16', 'cmp     r0, r1', 'blo     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_light')


def tile():
    """12 pairs a row: r0 to r1 as they are and to r2 a sample later, the first
    sample with the last one of the row. r3 bytes to the next row, on the stack the rows."""
    begin('hdrplus_tile_12')
    out('push    {r4-r11, lr}', 'ldr     lr, [sp, #36]', '1:', 'ldrh    r12, [r0, #46]')
    for part in range(3):
        out('ldmia   r0!, {r4-r7}', 'stmia   r1!, {r4-r7}')
        # r12 is the sample before
        out('orr     r8, r12, r4, lsl #16' if part else 'pkhbt   r8, r4, r12, lsl #16', 'lsr     r12, r7, #16')
        for i in range(1, 4):
            out('lsr     r%d, r%d, #16' % (8 + i, 3 + i), 'orr     r%d, r%d, r%d, lsl #16' % (8 + i, 8 + i, 4 + i))
        out('stmia   r2!, {r8-r11}')
    out('subs    lr, lr, #1', 'add     r0, r0, r3', 'bne     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_tile_12')


def fetch():
    """The cell of the reference at r0, r2 bytes a row, 4 times its value, to 16 rows
    in one piece at r1. The one to its right is loaded ahead."""
    begin('hdrplus_fetch')
    out('push    {r4-r11, lr}', 'mov     lr, #16', '1:', 'ldr     r3, [r0]', 'pld     [r0, #60]')
    for i in range(1, 8):
        out('ldr     r%d, [r0, #%d]' % (3 + i, 4 * i))
        if i >= 2:
            out('lsr     r%d, r%d, #2' % (i + 1, i + 1))
    out('add     r0, r0, r2', 'lsr     r9, r9, #2', 'subs    lr, lr, #1',
        'lsr     r10, r10, #2', 'stmia   r1!, {r3-r10}', 'bne     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_fetch')


def put():
    """A cell in one piece at r0 to r1, r2 bytes a row"""
    begin('hdrplus_put')
    out('push    {r4-r11, lr}', 'mov     lr, #16', '1:', 'ldmia   r0!, {r4-r11}', 'subs    lr, lr, #1',
        'stmia   r1, {r4-r11}', 'add     r1, r1, r2', 'bne     1b', 'pop     {r4-r11, pc}')
    end('hdrplus_put')


# ---- 4 shots, and from 8 on: compare a cell, then move the mean ----
# Offsets in struct hq_look
LOOK = dict(a=0, q=4, val=8, pitch=12, limit=16, offset=20, room=24, far=28, gain=32, bias=48, dev=64, bright=68, wide=72, past=76)


def look_row(lit, room, half=None):
    """Eight pairs. r0 mean, r1 4 times the shot, r4 val, r11 squares, r12 the sum of the
    differences, lr clipped samples. Half of mean - 4 * sample goes to val as
    it is: the mean moves by a part of just that. With half the sum of 4 shots
    becomes one of halves here, rounded down (0) or up (1), and val gets what
    was there. Without room two offsets go into the multiplications, if lit."""
    b = Loop()
    for i in range(8):
        def add(text, sets, uses, kind='alu'):
            names = lambda t: ' '.join(u if u[0] in 'r' and u[1:].rstrip('!~').isdigit() or u.rstrip('!~') == 'lr' else
                                       u.rstrip('!~') + str(i) + u[len(u.rstrip('!~')):] for u in t.split())
            for v in set(names(sets).split() + names(uses).split()):
                v = v.rstrip('!~')
                text = text.replace('{=%s}' % v[0], '{=%s}' % v).replace('{%s}' % v[0], '{%s}' % v)
            b.add(text, names(sets), names(uses), kind)
        add('ldr {=y}, [r1, #%d]' % (4 * i), 'y', 'r1', 'ld')
        add('ldr {=x}, [r0, #%d]' % (4 * i), 'x', 'r0', 'ld')
        if lit or room or half is not None:
            add('lsr {=v}, {y}, #2', 'v', 'y!')
        if room:
            add('uadd16 {=c}, {v}, %s' % room, 'c', 'v ' + room)
            add('orr lr, lr, {c}', 'lr', 'lr c')
        else:
            add('orr lr, lr, {y}', 'lr', 'lr y')
        v = 'v'
        if lit:
            if lit == 2:
                add('smlawb {=a}, r2, {v}, r10', 'a', 'r2 v! r10', 'mul')
                add('smlawt {=b}, r3, {v}, r5', 'b', 'r3 v! r5', 'mul')
                add('pkhbt {=z}, {a}, {b}, lsl #16', 'z', 'a b!')
            else:
                add('smulwb {=a}, r2, {v}', 'a', 'r2 v!', 'mul')
                add('smulwt {=b}, r3, {v}', 'b', 'r3 v!', 'mul')
                add('pkhbt {=w}, {a}, {b}, lsl #16', 'w', 'a b!')
                add('uadd16 {=z}, {w}, r10', 'z', 'w r10')
            add('usat16 {=s}, #14, {z}', 's', 'z')
            v = 's'
        f = 'y'
        if lit:
            add('lsl {=f}, {s}, #2', 'f', 's!')
            f = 'f'
        add('uhsub16 {=d}, {x}, {%s}' % f, 'd', 'x ' + f)
        if half is None:
            add('str {d}, [r4, #%d]' % (4 * i), 'm', 'd~ r4', 'st')
        else:
            add('str {x}, [r4, #%d]' % (4 * i), 'm', 'x~ r4', 'st')
            if half:
                add('uhsub16 {=g}, {x}, {%s}' % v, 'g', 'x ' + v)
                add('usub16 {=h}, {x}, {g}', 'h', 'x g')
            else:
                add('uhadd16 {=h}, {x}, {%s}' % v, 'h', 'x ' + v)
            add('str {h}, [r0, #%d]' % (4 * i), 'n', 'h~ r0', 'st')
        add('ssat16 {=e}, #12, {d}', 'e', 'd')
        add('smlad r11, {e}, {e}, r11', 'r11', 'e! r11~', 'mul')
        add('sadd16 r12, r12, {e}', 'r12', 'r12 e')
        if i == 3:
            ahead(b, 4)
    return b


def look(half, lit, clip):
    """clip: against room. Else all samples are or-ed as they are. Returns the
    number of rows done."""
    name = 'hdrplus_%s_%d%d' % ('halve' if half else 'look', lit, clip)
    room = None if not clip else 'r5' if lit else 'r10'
    lit *= 1 if clip else 2
    pool = ['r5', 'r6', 'r7', 'r8', 'r9'] if lit else ['r2', 'r3', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10']
    if room or lit:
        pool.remove(room or 'r5')
    at = LOOK
    begin(name)
    out('push    {r0, r4-r11, lr}', 'sub     sp, sp, #8', 'mov     r5, r0', 'mov     r6, #0',
        'ldm     r0, {r0, r1, r4}', 'mov     r11, #0', 'mov     lr, #0', '1:',
        'ldr     r7, [r5, #%d]' % at['pitch'], 'cmp     r6, #14', 'str     r6, [sp]', 'lsl     r8, r7, #1',
        'ldrhs   r8, [r5, #%d]' % at['far'], 'mov     r12, #0', 'pld     [r0, r8]',
        'ldr     r9, [r5, #%d]' % at['wide'], 'lsl     r9, r9, #1', 'ldrhs   r9, [r5, #%d]' % at['past'],
        'add     r9, r9, r1', 'add     r9, r9, #28', 'str     r9, [sp, #4]')
    if lit:
        out('ldr     r9, [r5, #%d]' % at['offset'], 'and     r8, r6, #7', 'and     r7, r6, #1', 'ldr     r10, [r9, r8, lsl #2]',
            'add     r7, r5, r7, lsl #3', 'ldrd    r2, r3, [r7, #%d]' % at['gain'])
    if half:
        out('tst     r6, #2')
    if room:
        out('ldr     %s, [r5, #%d]' % (room, at['room']))
    elif lit:
        out('asr     r5, r10, #16', 'sxth    r10, r10')
    if half:
        out('bne     3f')
        loop('a row', look_row(lit, room, 0), pool)
        out('b       4f', '3:')
        loop('a row rounded up', look_row(lit, room, 1), pool)
        out('4:')
    else:
        loop('a row', look_row(lit, room), pool)
    out('ldr     r5, [sp, #8]', 'ldr     r6, [sp]', 'ldr     r7, [r5, #%d]' % at['pitch'], 'and     r8, r6, #1',
        'add     r8, r5, r8, lsl #3', 'ldr     r9, [r8, #%d]' % at['bias'], 'ldr     r10, [r8, #%d]' % (at['bias'] + 4),
        'add     r0, r0, r7', 'sxtah   r9, r9, r12', 'str     r9, [r8, #%d]' % at['bias'], 'sxtah   r10, r10, r12, ror #16',
        'str     r10, [r8, #%d]' % (at['bias'] + 4), 'ldr     r9, [r5, #%d]' % at['limit'], 'add     r6, r6, #1', 'add     r4, r4, #32')
    out('ldr     r7, [r5, #%d]' % at['wide'], 'add     r1, r1, r7', 'cmp     r11, r9', 'bhi     2f', 'cmp     r6, #16', 'blo     1b', '2:',
        'str     r11, [r5, #%d]' % at['dev'], 'str     lr, [r5, #%d]' % at['bright'], 'mov     r0, r6', 'add     sp, sp, #12', 'pop     {r4-r11, pc}')
    end(name)


def move():
    """r0 mean, r1 differences, r2 pitch, r3 part, then random. Returns the
    next one. 16 rows."""
    b = Loop()
    for i in range(8):
        b.add('ldr {=p%d}, [r0, #%d]' % (i, 4 * i), 'p%d' % i, 'r0', 'ld')
        b.add('ldr {=d%d}, [r1, #%d]' % (i, 4 * i), 'd%d' % i, 'r1', 'ld')
        b.add('mla r12, r12, r10, r11', 'r12', 'r12! r10 r11', 'mul')
        b.add('lsr {=h%d}, r12, #16' % i, 'h%d' % i, 'r12!')
        b.add('uxth {=l%d}, r12' % i, 'l%d' % i, 'r12!')
        b.add('smlabb {=a%d}, {d%d}, r3, {h%d}' % (i, i, i), 'a%d' % i, 'd%d! r3 h%d' % (i, i), 'mul')
        b.add('smlatb {=b%d}, {d%d}, r3, {l%d}' % (i, i, i), 'b%d' % i, 'd%d! r3 l%d' % (i, i), 'mul')
        b.add('pkhtb {=e%d}, {b%d}, {a%d}, asr #16' % (i, i, i), 'e%d' % i, 'b%d a%d!' % (i, i))
        b.add('usub16 {=f%d}, {p%d}, {e%d}' % (i, i, i), 'f%d' % i, 'p%d e%d' % (i, i))
        b.add('str {f%d}, [r0, #%d]' % (i, 4 * i), 'm%d' % i, 'f%d~ r0' % i, 'st')
    begin('hdrplus_move')
    out('ldr     r12, [sp]', 'push    {r4-r11, lr}', 'movw    r10, #%d' % (1664525 & 0xffff), 'movt    r10, #%d' % (1664525 >> 16),
        'movw    r11, #%d' % (1013904223 & 0xffff), 'movt    r11, #%d' % (1013904223 >> 16), 'mov     lr, #16', '1:')
    loop('a row', b, ['r4', 'r5', 'r6', 'r7', 'r8', 'r9'])
    out('subs    lr, lr, #1', 'add     r0, r0, r2', 'add     r1, r1, #32', 'bne     1b', 'mov     r0, r12', 'pop     {r4-r11, pc}')
    end('hdrplus_move')


STEPS = [(n, lit, clip) for n in (1, 2, 3) for lit in (0, 1) for clip in (0, 1)] + \
        [(n, lit, clip) for n in (5, 6, 7) for lit in (0, 1) for clip in (0, 1)] + [(0, 0, 0), (0, 1, 0)]

print("""/* The inner loops of hdrplus_fast.h. Written by hdrplus_loops.py, don't edit. */
asm (
    ".pushsection .text\\n\\t"
    ".syntax unified\\n\\t"
    ".arm\\n\\t\"""")
unpack()
narrow()
shrink()
coarse()
clipped()
light()
tile()
fetch()
put()
for pairs in (10, 12):
    for odd in (0, 1):
        apart(pairs, odd)
for what in STEPS:
    step(*what)
for half in (0, 1):
    for lit in (0, 1):
        for clip in (0, 1):
            look(half, lit, clip)
move()
print('    ".popsection");')
