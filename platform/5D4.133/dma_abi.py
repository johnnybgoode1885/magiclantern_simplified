"""Offline checks of Canon call frames and shared structures. No hardware access."""
import re
import struct
import subprocess


def expect(ok, detail):
    if not ok:
        raise ValueError(f'5D4 ABI mismatch: {detail}')


def instructions(image, start, end):
    lines = subprocess.check_output([
        'arm-none-eabi-objdump', '-D', '-b', 'binary', '-marm', '-Mforce-thumb',
        '--adjust-vma=0xfe000000', '--start-address='+hex(0xfe000000+start),
        '--stop-address='+hex(0xfe000000+end), '--no-show-raw-insn', image], text=True)
    for line in lines.splitlines():
        match = re.match(r'^fe([0-9a-f]{6}):\s+([^@]+)',line)
        if match:
            yield int(match[1],16), ' '.join(match[2].split())


# Canon copies the last six input words first, then scatters the earlier
# words into a 76-byte event. None means no observed store to that offset.
# Index 0 is r0, 3 is r3, and 4 is the first word at entry SP.
START_MAPS = {
    'adc': (13,14,15,16,17,18,6,3,None,None,8,7,10,11,12,4,0,1,2),
    'dac': (14,15,16,17,18,19,6,3,8,9,None,7,11,12,13,None,0,1,2),
}


def start_map(ins, tail):
    # PUSH r0-r3 followed by ten saved words. The saved r0 is at SP+40.
    result = [None]*19
    result[:6] = range((tail-40)//4, (tail-40)//4+6)
    source = None
    for op in ins:
        load = re.fullmatch(r'ldr r0, \[sp, #(\d+)\]',op)
        store = re.fullmatch(r'str r0, \[r4, #(\d+)\]',op)
        if load:
            offset = int(load[1])
            expect(source is None and 40 <= offset < tail and offset%4 == 0, op)
            source = (offset-40)//4
        elif store:
            offset = int(store[1])
            expect(source is not None and offset%4 == 0 and offset < 76
                   and result[offset//4] is None, op)
            result[offset//4] = source
            source = None
        else:
            expect(op in ('movs r3, #76','movs r2, #4','movs r2, #0'), op)
    expect(source is None, 'unpaired event load')
    return tuple(result)


def check_routes(rom, ram, word):
    routes = word(rom,0x148d1c)
    rows = word(rom,0x148d58)-0xfe000000
    base = word(rom,0x148d5c)
    shadow = word(ram,word(rom,0x148d20)) & 0x3fffffff
    selectors = []
    for i in range(134):
        offset, mask_reg, bit = struct.unpack_from('<III',rom,rows+12*i)
        first, start = (0,0x20) if i<56 else (56,0x400) if i<100 else (100,0x900)
        expect(offset==start+4*(i-first) and bit==1<<(i%32)
               and mask_reg==0xd0005500+(16+4*(i//32))%32, f'EDMAC selector {i}')
        selectors.append(word(ram,shadow+((base+offset)&0xfffff)))
    # Verify the live shadow contains unique matches in each disjoint range.
    codes = [word(ram,routes+i*4) for i in range(26,50)]
    expect(len(set(codes))==24 and codes[0]==0, 'read channel codes')
    matches = [selectors.index(code) for code in codes if selectors.count(code)==1]
    expect(all(any(lo<=i<hi for i in matches) for lo,hi in [(0,56),(56,100),(100,134)]),
           'selector range without independent RAM match')


def check_dma(image, rom, ram, reviews, branch, output):
    def word(data, pos):
        return struct.unpack_from('<I',data,pos)[0]

    def ops(start, end, expected):
        decoded = dict(instructions(image,start,end))
        for pc, op in expected.items():
            expect(decoded.get(pc)==op, f'FE{pc:06X} expected {op}, got {decoded.get(pc)}')
        return decoded

    def target(pc, dest):
        expect(branch(rom,0xfe000000+pc)==0xfe000000+dest, f'branch FE{pc:06X}')

    # BTCM source and runtime addresses differ by a constant. The final
    # veneer loads the absolute address of the exception return in ROM.
    target(0xf2dbde,0xf2d6d0)
    target(0xf2d6f4,0xf31e12)
    ops(0xf31e12,0xf31e1c,{0xf31e12:'movw ip, #25177',0xf31e16:'movt ip, #65078',
                           0xf31e1a:'bx ip'})
    ops(0x366258,0x366264,{0x366258:'ldr.w sp, [r0]',0x366260:'rfeia sp!'})
    expect(reviews['create_init_task']['result']=='noreturn','scheduler handoff')

    ops(0x27515e,0x27516a,{0x27515e:'movw r9, #48000',0x275162:'mov.w sl, #16',
                            0x275166:'mov.w fp, #2'})
    slot = word(rom,0x27ae00)
    stream = word(ram,slot)
    expect(slot==word(rom,0x27b434) and word(ram,stream+4)
           and rom.startswith(b'AStrm\0',word(ram,stream)-0xfe000000), 'ASIF event target')
    report = ['function\tinput_words\tevent_word_sources']
    for kind, pc, first, end, call, tail, block in [
            ('adc',0x27ac20,0x27ac6a,0x27ac9e,0x2743e2,92,0x27ac2a),
            ('dac',0x27b066,0x27b0c8,0x27b0fc,0x2751b6,96,0x27b06c)]:
        name = 'canon_asif_start_dma_'+kind
        target(call,pc)
        count = (tail-40)//4+6
        expect(reviews[name]['inputs']==f'frame{count}',name)
        saved = '{r6, r7, r8, r9, sl, fp}'
        code = ops(pc,end,{pc:'push {r0, r1, r2, r3}',
                           block-4:'stmdb sp!, {r3, r4, r5, r6, r7, r8, r9, sl, fp, lr}',
                           block:f'add r6, sp, #{tail}',first:'stmia.w r4, '+saved})
        expect('ldmia.w r6, '+saved in code.values(),name+' trailing words')
        mapping = start_map([v for k,v in code.items() if k>first],tail)
        expect(mapping==START_MAPS[kind],name+' event layout')
        report.append(f'{name}\t{count}\t'+','.join('-' if x is None else str(x) for x in mapping))

    name = 'canon_asif_set_next_dac_buffer'
    expect(reviews[name]['inputs']=='frame57',name)
    for pc in (0x44a458,0x44a4a4):
        target(pc,0x27b2d2)
        ops(pc-14,pc,{pc-14:'movs r2, #212',pc-10:'add r1, sp, #240',
                      pc-4:'add r0, sp, #224',pc-2:'ldmia r0, {r0, r1, r2, r3}'})
    ops(0x44a38a,0x44a3e8,{0x44a38a:'ldr.w r1, [r4, #204]',0x44a396:'ldr.w r0, [r4, #208]',
                            0x44a3be:'ldrd r0, r3, [r4, #212]',0x44a3d2:'ldr.w r1, [r4, #220]',
                            0x44a3d8:'ldr.w r1, [r4, #224]'})
    ops(0x27b304,0x27b3a4,{0x27b304:'movs r0, #228',0x27b324:'movs r0, #5',
                             0x27b330:'cmp r1, #50',0x27b332:'bcs.n 0xfe27b3a0',
                             0x27b334:'ldr r1, [sp, #220]',0x27b34a:'str r2, [r3, #4]',
                             0x27b356:'str.w r1, [r0, #204]',0x27b35c:'ldr r1, [sp, #224]',
                             0x27b35e:'str.w r1, [r0, #208]',0x27b39c:'movs r0, #1',
                             0x27b3a0:'movs r0, #0'})
    report.append(name+'\t57\t0,1..count (count<50),51,52')
    # The direction table is boot-copied. Slot 25 has a null target and
    # bit 7 in its flags, which the write-connection code explicitly rejects.
    routes = word(rom,0x148d1c)
    src = 0xf3689c + routes-0x4000
    expect(ram[routes:routes+200]==rom[src:src+200], 'EDMAC route table')
    channels = word(rom,0x148d18)-0xfe000000
    irq = word(rom,0x148d74)-0xfe000000
    expect(channels+0xfe000000==word(rom,0x14913c) and irq+0xfe000000==word(rom,0x149144),
           'EDMAC shared tables')
    for i in range(50):
        flags = word(rom,channels+8*i+4)
        handler = word(rom,irq+8*i+4)
        expect(handler==(0xfe14904b if i<26 else 0xfe1490e7),f'IRQ handler {i}')
        if i<26:
            expect(bool(word(ram,routes+i*4)) == ((flags & 0x81)==1),f'write route {i}')
    expect(word(rom,0x148d10)+64==word(rom,0x14916c) and word(rom,0x148d78)==0xfe148bcf,
           'EDMAC callback pairs and default')
    ops(0x1489ec,0x1489f4,{0x1489ec:'and.w r0, r0, #129',0x1489f0:'cmp r0, #1'})
    ops(0x148bac,0x148bf2,{0x148bb0:'str.w r1, [r3, r0, lsl #3]',0x148bba:'str r2, [r1, #4]',
                            0x148bce:'bx lr',0x148bee:'str r1, [r0, #4]'})
    ops(0x1490d4,0x149120,{0x1490de:'ldr r0, [r0, #4]',0x1490e4:'bx r1',
                            0x149118:'ldr r1, [r1, #4]',0x14911c:'mov r0, r1',0x14911e:'bx r2'})
    for pc, dest in [(0x148b42,0x48ccfe),(0x148ba8,0x48cd26),(0x148bca,0x434b7a),
                     (0x148dcc,0x434af6),(0x148e66,0x4cbdc4),(0x148e76,0x48cd48),
                     (0x148f22,0x4cbdf8),(0x148fa4,0x4cbdc4),(0x148fb6,0x48cd48),
                     (0x149038,0x4cbdc4),(0x149046,0x48cd48)]:
        target(pc,dest)
    ops(0x148a4a,0x148a78,{0x148a4c:'add.w r1, r5, r5, lsl #1',
                            0x148a54:'ldr.w r5, [r2, r1, lsl #2]',0x148a62:'str r3, [r5, r4]'})
    ops(0x148f16,0x148f26,{0x148f1a:'movs r2, #8',0x148f1c:'mov r3, r8'})
    ops(0x148d9e,0x148da6,{0x148d9e:'movs r1, #3',0x148da4:'str r1, [r2, #52]'})
    ops(0x2e7608,0x2e7614,{0x2e760a:'cmp r0, #0',0x2e760c:'bne.n 0xfe2e75fe'})
    for pc in (0x292f76,0x48cd22):
        target(pc,0x434af6)
    ops(0x2f30b6,0x2f30c8,{0x2f30be:'orr.w r1, r1, r0',0x2f30c6:'bx lr'})
    check_routes(rom,ram,word)
    print('Checked scheduler handoff, three ASIF layouts, 50 EDMAC IRQ entries and 134 selectors')
    output.write_text('\n'.join(report)+'\n')
