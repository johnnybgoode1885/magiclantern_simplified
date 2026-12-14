"""5D4.133 build and real-dump checks. No camera access or emulator input."""
import argparse
from collections import defaultdict
from check_analysis import module_objects
import hashlib
import os
import json
from pathlib import Path
import re
import sqlite3
import struct
import subprocess

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
BUILD = PORT / 'build'
MODULES = BUILD / 'zip/ML/modules'
ROM_HASH = 'f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159'
RAM_HASH = os.environ.get("ML_5D4_RAM_SHA256")
# Reviewed symbol names, kinds and addresses only.
STUB_MAP_SHA256 = '36e3cb13492b00b2e69fad0993b04c6b2f164f6ced3690deea0185e41ea38fd5'
BASE = 0xfe000000


def require(condition, message):
    if not condition:
        raise SystemExit(f'5D4 audit failed: {message}')


def read_dump(path, digest):
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == digest, f'unrecognized capture {path}')
    return data


def run(*args):
    return subprocess.check_output(args, text=True)


def symbols(path):
    return {n: int(v, 16) for v, kind, n in
            (line.split() for line in run('arm-none-eabi-nm', '-g', '--defined-only', path).splitlines())
            if kind == 'A'}


def word(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def define(path, name):
    text = path.read_text()
    match = re.search(r'^#define\s+' + name + r'\s+(0x[\da-fA-F]+|\d+)\b', text, re.M)
    require(match, f'missing numeric {name}')
    return int(match[1], 0)


def stubs():
    declared = {}
    for line in (PORT / 'stubs.S').read_text().splitlines():
        line = line.strip()
        if not line or line.startswith(('/', '*', '#')):
            continue
        match = re.match(r'(THUMB_FN|ARM32_FN|DATA_PTR)\(\s*(0x\w+),\s*(\w+)\)', line)
        require(match, f'unclassified stub {line}')
        kind, value, name = match.groups()
        addr = int(value, 16)
        require(name not in declared and addr and addr % (2 if kind == 'THUMB_FN' else 4) == 0, line)
        declared[name] = (kind, addr)
    return declared


def check_prototypes(names):
    # Debug records are present in the core and original module objects,
    # not necessarily in the stripped .mo. Use top-level records only.
    prototypes = defaultdict(lambda: defaultdict(set))
    for obj in [BUILD/'magiclantern', *module_objects()]:
        info = run('arm-none-eabi-readelf', '-wi', obj)
        for block in info.split('\n <1>'):
            if 'DW_TAG_subprogram)' not in block.split('\n', 1)[0]:
                continue
            head = block.split('\n <2>', 1)[0]
            if 'DW_AT_external' not in head or 'DW_AT_prototyped' not in head:
                continue
            match = re.search(r'DW_AT_name\s+.*: (\w+)\n',head)
            if match and match[1] in names:
                count = len(re.findall(r'\n <2>.*DW_TAG_formal_parameter',block))
                variadic = re.search(r'\n <2>.*DW_TAG_unspecified_parameters',block)
                arity = str(count) + ('+' if variadic else '')
                prototypes[match[1]][arity].add(str(obj.relative_to(ROOT)))
    # Explicit counts from 1.3.3 accessors, dispatchers and their callers.
    for name, count in {
        'dcache_clean':2, 'icache_invalidate':2, 'shamem_read':1,
        'canon_get_button_swap':1, 'canon_set_button_swap':2,
        'canon_edmac_flags_now':2, 'canon_edmac_address_now':2,
        'canon_edmac_geometry_now':2, '_engio_write':1, '_prop_request_change':3,
        'lv_raw_get_width':0, 'lv_raw_get_height':0, 'lv_raw_get_bits_per_pixel':0,
        'msg_queue_count':2, 'msg_queue_receive':3, 'msleep':1
    }.items():
        require(str(count) in prototypes[name], f'{name} missing expected {count}-argument declaration')
    rows = ['name\tparameters\tobjects']
    for name, variants in sorted(prototypes.items()):
        require(len(variants)==1, f'conflicting argument counts for {name}: {dict(variants)}')
        for count, objects in variants.items():
            rows.append(f'{name}\t{count}\t{",".join(sorted(objects))}')
    (BUILD/'prototypes.tsv').write_text('\n'.join(rows)+'\n')
    print(f'{len(prototypes)} external functions with explicit DWARF parameter counts')


def check_headers():
    # Match source definitions to the preprocessor records actually in the ELF.
    # Keep a separate review list. A macro appearing in DWARF is not proof of
    # its meaning on a 5D4, or even that it was used at runtime.
    debug = run('arm-none-eabi-readelf', '-wm', BUILD/'magiclantern')
    definitions = set(re.findall(r'macro : (.+)', debug))
    rows = ['header\tmacro\tdefinition']
    for path in sorted([*PORT.glob('*.h'), *(PORT/'include/platform').glob('*.h')]):
        text = re.sub(r'/\*.*?\*/|//[^\n]*', '', path.read_text(), flags=re.S)
        for line in text.splitlines():
            match = re.match(r'^\s*#define\s+(\w+)\s+(.+)',line)
            if not match:
                continue
            name, body = match.groups()
            body = ' '.join(body.split())
            if not body:
                continue
            require(f'{name} {body}' in definitions, f'{path.name} {name} differs from compiled macro')
            rows.append(f'{path.relative_to(PORT)}\t{name}\t{body}')
    (BUILD/'platform-macros.tsv').write_text('\n'.join(rows)+'\n')
    print(f'{len(rows)-1} platform macro values matched linked debug records')


def check_build(entries):
    check_headers()
    inventory = json.dumps(entries, sort_keys=True, separators=(',', ':')).encode()
    require(hashlib.sha256(inventory).hexdigest() == STUB_MAP_SHA256,
            'stub inventory changed, review against ROM1/RAM4')
    expected = {n: a | int(k == 'THUMB_FN') for n, (k, a) in entries.items()}
    require(symbols(BUILD / 'stubs.o') == expected, 'stubs.o differs from stubs.S')
    linked = symbols(BUILD / 'magiclantern')
    exports = {}
    for line in (MODULES / '5D4_133.sym').read_text().splitlines():
        value, name = line.split()
        require(name not in exports and int(value, 16), f'duplicate or null export {name}')
        exports[name] = int(value, 16)
    # readelf preserves bit zero of Thumb symbols, unlike nm for .text.
    elf = {}
    for line in run('arm-none-eabi-readelf', '-Ws', BUILD/'magiclantern').splitlines():
        fields = line.split()
        if len(fields) == 8 and fields[4] in ('GLOBAL', 'WEAK') and fields[6] != 'UND':
            elf[fields[7]] = int(fields[1], 16)
    for name, address in exports.items():
        require(elf.get(name) == address, f'stale export {name}')
    for name, address in expected.items():
        require(linked.get(name) == address, f'ELF binding {name}')
        if name in exports or not name.startswith('_'):
            require(exports.get(name) == address, f'module binding {name}')
    modules = sorted(MODULES.glob('*.mo'))
    included = {line.strip() for line in (PORT/'modules.included').read_text().splitlines()
                if line.strip() and not line.startswith('#')}
    included.add('edmac')  # 5D4-specific viewer staged by the port Makefile
    require({p.stem for p in modules} == included, 'unexpected/missing staged modules')
    imports = []
    for path in modules:
        folder = {'edmac':'dev_tools/edmac_5d4','mlv_lite':'raw_video/mlv_lite'}.get(path.stem,path.stem)
        require(path.read_bytes() == (ROOT/'modules'/folder/'build'/path.name).read_bytes(),
                f'stale module {path.name}')
        for line in run('arm-none-eabi-nm', '-u', path).splitlines():
            name = line.split()[-1]
            require(name in exports, f'{path.name} unresolved {name}')
            imports.append(f'{path.name}\t{name}\t{exports[name]:08x}')
    (BUILD/'module-bindings.tsv').write_text('module\timport\taddress\n' + '\n'.join(imports)+'\n')

    check_prototypes(set(entries) | {line.split('\t')[1] for line in imports})

    # Literal pools also contain masks, floats and inactive multi-camera paths.
    # Keep the containing function so these can be reviewed without conflation.
    rows = ['binary\tfunction\tliteral\tclassification']
    known = {v: n for n, v in expected.items()}
    for path in [BUILD/'magiclantern', *modules]:
        fn = ''
        for line in run('arm-none-eabi-objdump', '-d', path).splitlines():
            if line.endswith('>:'):
                fn = line.split('<')[-1][:-2]
            match = re.search(r'\.word\s+0x([\da-f]{8})', line)
            if not match:
                continue
            addr = int(match[1], 16)
            if not (0xc0000000 <= addr < 0xc1000000 or 0xd0000000 <= addr < 0xd3000000
                    or BASE <= addr < 0xfff00000 or addr in known):
                continue
            if 0xc0f00000 <= addr < 0xc1000000 or addr in (0xc0920110, 0xc0400000):
                require(path.name == 'mlv_lite.mo' and fn in
                        ('raw_rec_vsync_cbr', 'lossless_compress_raw_rectangle', 'edmac_spy_poll'),
                        f'legacy register {addr:#x} in {path.name} {fn}')
            rows.append(f'{path.name}\t{fn}\t{addr:08x}\t{known.get(addr, "review")}')
    (BUILD/'literal-pools.tsv').write_text('\n'.join(rows)+'\n')
    print(f'{len(entries)} linked stubs, {len(exports)} ELF exports, {len(imports)} imports in {len(modules)} modules')


def check_dumps(entries, research):
    rom = read_dump(research/'LOGS/ROM1.BIN', ROM_HASH)
    ram = read_dump(research/'LOGS/RAM4.BIN', RAM_HASH)
    db = research/'firmware-analysis/rom-index/rom1.sqlite3'
    index = sqlite3.connect(db.resolve().as_uri() + '?mode=ro', uri=True)
    require(index.execute("SELECT value FROM meta WHERE key='rom_sha256'").fetchone() == (ROM_HASH,),
            'ROM index belongs to a different image')
    # FE0A00B2..FE0A00EC copies ATCM, BTCM and initialized data in this order.
    copies = list(struct.iter_unpack('<III', rom[0xa0108:0xa012c]))
    require(copies == [(0xfef2a094,0,0x338e), (0xfef2d424,0x80000800,0x80009c78),
                       (0xfef3689c,0x4000,0x1fa88)], 'boot copy ranges')
    for name, (kind, addr) in sorted(entries.items()):
        if kind == 'DATA_PTR':
            require(0x4000 <= addr < word(rom, 0xa012c), f'outside DryOS data {name}')
            require(addr + 4 <= len(ram), f'RAM word outside capture {name}')
        else:
            source = addr
            if addr < BASE:
                source = next((src + addr - lo for src, lo, hi in copies[:2]
                               if lo <= addr and addr + 12 <= hi), None)
                require(source, f'no TCM source {name}')
            else:
                mode = index.execute('SELECT mode FROM functions WHERE entry=?', (addr,)).fetchone()
                if name == 'canon_edmac_flags_now' and addr == 0xfe147894:
                    require(window(rom,0x147966) == '05b26113ccfdd1f26fa58f15', 'EDMAC caller')
                elif name == 'canon_set_button_swap' and addr == 0xfe480144:
                    require(index.execute('SELECT 1 FROM xrefs WHERE src=0xfe721418 AND dst=?',
                                          (addr,)).fetchone(), f'unconfirmed entry {name}')
                else:
                    require(mode == ('Thumb',) and kind == 'THUMB_FN', f'unconfirmed entry {name}')
            sample = rom[source-BASE:source-BASE+12]
            require(len(sample) == 12 and len(set(sample)) > 1, f'empty code {name}')

    constants = PORT/'consts.h'
    for key, offset in [('CARD_LED_ADDRESS',0x26a5a8), ('LEDON',0x26a5a4), ('LEDOFF',0x26a5ac),
                        ('DRYOS_ASSERT_HANDLER',0x365b78)]:
        require(define(constants,key) == word(rom,offset), key)
    for key, fingerprint in [('BR_PRE_CSTART','d891e057b98586ad633c81c6'), ('BR_CSTART','9881464fc3fb464fbb8b2456'),
                        ('BR_BZERO32','fd9e7dbc3436a06eb23e2aa2'), ('BR_CREATE_ITASK','b1b4bb47adf7a41d47fdfabb')]:
        off = define(constants,key) - BASE
        require(window(rom,off) == fingerprint, key)
    for key, off in [('MAIN_FIRMWARE_ADDR', BASE+0xa0000), ('RESTARTSTART', word(rom,0xdd584))]:
        match = re.search(r'^'+key+r'\s*=\s*(0x\w+)', (PORT/'Makefile').read_text(), re.M)
        require(match and int(match[1],16) == off, key)
    signature = sum(struct.unpack_from('<65536I',rom,0xa0000)) & 0xffffffff
    require(define(ROOT/'src/fw-signature.h','SIG_5D4_133') == signature, 'firmware signature')
    for offset, name in [(0x435258,'bzero32'), (0x434d00,'create_init_task'), (0xdd590,'init_task'),
                         (0xde3714,'canon_bayer_raw_update'), (0xb60770,'canon_4k_reader_stage_start'),
                         (0x2430e4,'lv_capture_callback'), (0x273774,'sd_device')]:
        kind, addr = entries[name]
        require(word(rom,offset) == addr + (kind == 'THUMB_FN'), name)
    require(entries['lv_capture_callback_context'][1] == word(rom,0x2430e4)+4, 'capture callback context')
    require(word(ram,0x7a48) == entries['mpu_recv'][1]+1, 'MPU callback')
    require(word(ram,0x9448) == 0xfe3e0315 and word(ram,word(ram,0x9444)) == 0xfe273321, 'SD layout')
    require(word(ram,0x4ab0) == 0xfe0de167 and word(ram,word(ram,0xb42c)) ==
            word(rom,0x4ff354) == 0xfe4f9a1f, 'rawusb handlers')
    require(word(ram,0x4d1fc) >> 16 == 720 and word(ram,0x4d200) & 0xffff == 480, 'XIMR')
    require(word(rom,0x48cd70) == 0x9fe8 and word(ram,0x9fe8) ==
            (word(ram,0x1ac14b8) | 0x40000000) == 0x40d6c000, 'Canon and Omar shadows')
    require(word(rom,0x129e9c)+4 == 0xb7f8 and word(rom,0x20d148)==0x56a30,
            'save_raw flag or selector base')
    require(word(rom,0x55e770)==0xa050 and word(rom,0x5062a4)==0xfedf6948,
            'Mem1ToRaw callback block or resources')
    require(word(rom,0x48b3b4)==0x5160 and word(rom,0x42e354)+0x5c==0x8b84, 'SRM slots')
    require(word(rom,0xb1b0d4)==0xd0037240 and word(rom,0xb1b0dc)==0xd003724c,
            'Pepper register list')
    # Verify the entire channel map in the firmware build, including channels
    # that only the recorder and read-only viewer use.
    dma = (ROOT/'src/edmac.c').read_text().split('edmac_bases_5d4[50]')[1].split('};')[0]
    channels = [int(v,16) for v in re.findall(r'0x[0-9a-fA-F]+',dma)]
    require(len(channels)==50, 'EDMAC table length')
    for i, channel in enumerate(channels):
        addr, flags = struct.unpack_from('<II',rom,0xb82484+8*i)
        require(addr == channel and flags & 3 == (1 if i<26 else 2), f'EDMAC channel {i}')
    require(define(constants,'RAW_LV_EDMAC_CHANNEL_ADDR') == channels[8] and
            define(constants,'MEM1_WR2_EDMAC_CHANNEL_ADDR') == channels[2], 'RAW channel mapping')
    # FE24D3A4 loads timer base, reads +20, extracts bits 0..19.
    timer = word(rom,0x24d528) + 20
    require(f'0x{timer:08X}' in (ROOT/'src/timer.h').read_text(), 'DIGIC timer')
    # FE20CDF4/FA and FE20CE00. Idle RAM4 contains the full packed Bayer tap.
    require(struct.unpack_from('<II',ram,word(rom,0x20d14c)+52) == (2304,1290)
            and word(ram,word(rom,0x20d148)+8) == 0, 'RAW dimensions or packing')
    # Decode immediate STR/STRH instructions from lvae event procedures.
    # Compare both width and offset. FE5538DA pre-adds 0x44 to r1.
    require(word(rom,0x553aa0) == word(rom,0x554228) ==
            define(constants,'LVAE_STRUCT'), 'LVAE base')
    require(rom[0x5538da:0x5538dc] == b'\x44\x31', 'display gain ADD')
    for name, pc in [('LVAE_MOV_M_CTRL',0x553e94), ('CONTROL_BV',0x553e7c),
                     ('CONTROL_BV_TV',0x553a64), ('CONTROL_BV_AV',0x553a68),
                     ('CONTROL_BV_ISO',0x553a6c), ('CONTROL_BV_ZERO',0x553a6e),
                     ('LVAE_DISP_GAIN',0x5538e0)]:
        insn = struct.unpack_from('<H',rom,pc)[0]
        width = {0x6000:4,0x8000:2}.get(insn & 0xf800)
        require(width, f'not a word/halfword store at {pc:x}')
        offset = ((insn>>6)&31)*width + (0x44 if pc==0x5538e0 else 0)
        definition = re.search(r'^#define\s+'+name+r'\s+(.+)',constants.read_text(),re.M)
        require(definition and definition[1] ==
                f'(*(volatile uint{width*8}_t *)(LVAE_STRUCT+{offset:#x}))', name)
    require(define(constants,'EDMAC_CONN_TABLE_ADDR')==word(rom,0x148d1c), 'EDMAC connections')
    require(define(constants,'XIMR_CONTEXT')==0x4d1fc, 'XIMR context')
    require(f'(*(volatile int*){word(rom,0x4a8d60)+0x58:#x})' in constants.read_text(), 'GUI mode')
    require(define(constants,'YUV422_LV_PITCH')==2*word(ram,0x3c944),'Imac pitch')
    for i in range(3):
        addr = define(constants, f'YUV422_LV_BUFFER_{i+1}')
        require(addr==word(ram,0x46dcc4+i*8)==word(ram,0x69c99c+i*4), 'Imac pool')
    table = define(constants,'GMT_FUNCTABLE')-BASE
    count = define(constants,'GMT_NFUNCS')
    require(count == word(ram,entries['gui_main_struct'][1]) == 7 and not word(rom,table+4*count)
            and all(BASE < word(rom,table+4*i) and word(rom,table+4*i)&1 for i in range(count)), 'GUI dispatch')
    evf = PORT/'include/platform/state-object.h'
    for obj, matrix, inputs, states, handler, slots in [
            (word(ram,0x7c2c), define(evf,'EVF_STATE_MATRIX'),21,10,define(evf,'EVF_READOUT_DONE'),[53,54,55,56]),
            (word(ram,word(ram,0x6668)+8),0xfeb5429c,4,3,0xfe0a420d,[3])]:
        require(struct.unpack_from('<III',ram,obj+16) == (matrix,inputs,states), 'state object dimensions')
        require([i for i in range(inputs*states) if word(rom,matrix-BASE+8*i+4)==handler] == slots,
                'state transition positions')
    for off, action in [(0x55e860,'Set'), (0x55e880,'Start'), (0x55e8a4,'Stop')]:
        require(rom.startswith(f'SHT_SSDEVELOP_PATH_{action}Mem1ToRaw'.encode(),off), 'LJ92 backend')
    require(window(rom,0x2348a0) == '7abd8841dadd14c8f3ed9095' and word(rom,0x25b0e0)==0xd2121100, 'filmlook panel')
    logs = research/'data/usb-logs'
    pepper = json.loads((logs/'PEPPER-ADDRESSES.json').read_text())
    require(pepper['source']=='live' and set(pepper['raw_progress']['pepper_slots']) ==
            {'0x43b50000','0x761a8000'}, 'Pepper addresses')
    slots = re.search(r'pepper_source\[\] = \{([^}]+)',(PORT/'function_overrides.c').read_text())
    require(slots and slots[1].split(', ') == list(pepper['raw_progress']['pepper_slots']), 'Pepper slot order')
    lite = ROOT/'modules/raw_video/mlv_lite'
    # Confirm the original DHT in both processor images. Optional custom
    # Huffman codes are a codec experiment, not a Canon calibration.
    huffman = (lite/'fhd_lj_huffman.h').read_text()
    require('0xfeb1a448u' in huffman, 'stock DHT address')
    table = rom[0xb1a448:0xb1a468]
    costs = [0]*15
    k = 16
    for length, count in enumerate(table[:16], 1):
        for _ in range(count):
            category = table[k]
            costs[category] = length + category
            k += 1
    require(', '.join(map(str,costs)) in huffman, 'stock residual cost model')
    for image, offset in [(rom,0xb1a448), (ram,0x1d5fdd4), (ram,0x1d7832c)]:
        require(all(image.startswith(table, offset+i) for i in (0,48)), 'Canon Huffman pair')
    for path, key, log in [(lite/'mlv_lite_5d4.c','FHD_GEOMETRY','kicksel-pre-rec-run/1.json'),
                           (lite/'fhd_lj.h','LJ_GEOM_REC','ltkbench2-first-run/2-run.json')]:
        match = re.search(r'^#define\s+'+key+r'\s+(0x[0-9a-fA-F]+)',path.read_text(),re.M)
        capture = json.loads((logs/log).read_text())
        require(match and capture['source']=='live' and any(match[1].lower() in row
                for row in capture['probe_words']),key)
    # Pin direct calls which do not pass through stubs.S. Compare the
    # literal in the source and the entry in the ROM, including Thumb bit.
    for path, calls in [
        (PORT/'usb_hold.c',[0xfe0a420d,0xfe3bf577,0xfe4f9a1f]),
        (ROOT/'modules/filmlook/panel.h',[0xfe2348a1]),
        (ROOT/'modules/rawusb/rawusb.c',[0xfe4a5263,0xfe4f9a1f,0xfe2caa3f,0xfe0de167,0xfe494339]),
        (lite/'fhd_lj.h',[0xfe55e61f,0xfe55e641,0xfe55e65b,0xfe27493d,0xfe274233])]:
        source = re.sub(r'/\*.*?\*/|//[^\n]*', '', path.read_text(),flags=re.S).lower()
        for addr in calls:
            require(f'{addr:#x}' in source, f'{path.name} missing {addr:#x}')
            entry = addr-1
            if addr == 0xfe4f9a1f:
                continue  # ROM dispatch and live RAM handler checked above
            prefixes = {0xfe55e61f:'7c236231417983937fc7ca07',0xfe55e641:'7d1cebb07e946b96bd6870bd',0xfe55e65b:'9d2d52e101e5ce97a72150d5'}
            if addr in prefixes:
                require(window(rom,entry-BASE) == prefixes[addr], f'LJ92 {addr:#x}')
            else:
                require(index.execute('SELECT mode FROM functions WHERE entry=?',(entry,)).fetchone()
                        == ('Thumb',), f'{path.name} Thumb entry {addr:#x}')
    print('Real ROM1/RAM4 identities, boot, GUI, EVF, USB, Bayer, recorder and panel checks passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('research', type=Path, nargs='?')
    args = parser.parse_args()
    entries = stubs()
    check_build(entries)
    if args.research:
        check_dumps(entries, args.research)
