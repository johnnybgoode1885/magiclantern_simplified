"""5D4.133 build and real-dump checks. No camera access or emulator input."""
import argparse
import csv
from collections import defaultdict
from check_analysis import module_objects, module_products
from abi import signatures
from dma_abi import check_dma
import hashlib
import os
import json
from pathlib import Path
import re
import sqlite3
import struct
import subprocess
import tempfile

PORT = Path(__file__).resolve().parent
ROOT = PORT.parents[1]
BUILD = PORT / 'build'
MODULES = BUILD / 'zip/ML/modules'
ROM_HASH = 'f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159'
RAM_HASH = os.environ.get("ML_5D4_RAM_SHA256")
# Reviewed symbol names, kinds and addresses only.
STUB_MAP_SHA256 = 'bebcf15b8a8fbe08d2fbcbe0c13a2d68143e0e8e583a3a4bbc9b2ca097f017c4'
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


def reviewed_stubs(entries):
    with (PORT/'stub_abi.tsv').open() as f:
        rows = list(csv.DictReader(f, delimiter='\t'))
    result = {row['name']:row for row in rows}
    require(len(result) == len(rows) == 84, 'missing or duplicate ABI review')
    for name, row in result.items():
        require(entries.get(name) == ('THUMB_FN', int(row['entry'],16)) and row['evidence'],
                f'{name} reviewed Thumb entry changed')
    return result


def check_transport(row, signature):
    # Check observed machine classes, without claiming signedness for a word.
    name = row['name']
    inputs = row['inputs']
    result, args = signature[:-1].split('(')
    args = args.split(',') if args else []
    # No supported C aggregate layout for these by-value transfers.
    require(not inputs.startswith('frame'), f'{name} needs an audited aggregate declaration')
    if name == 'FIO_SeekFile64':
        # An aligned doubleword skips r1, leaving origin at entry SP.
        require(len(args)==3 and args[0] in ('ptr','u32','i32') and args[1] in ('u64','i64')
                and args[2] in ('u32','i32'), f'{name} wrong register alignment')
    else:
        slots = [] if inputs == '-' else inputs.split(',')
        require(len(args)==len(slots), f'{name} wrong argument count')
        for slot, arg in zip(slots,args):
            allowed = ('ptr',) if slot.endswith('*') else ('i32','u32')
            if slot in ('address','context','handle','completion','object','token','arg','entry','word'):
                allowed = ('ptr','i32','u32')
            if slot == 'signed-offset':
                allowed = ('i32',)
            require(arg in allowed, f'{name} wrong {slot} argument class {arg}')
    allowed = {'noreturn':('void',), 'discard':('void',), 'pair':('i64','u64'), 'address':('ptr','u32'),
               'byte':('u8','u32','i32'), 'word':('i32','u32'), 'low32':('i32','u32'),
               'zero':('i32','u32'), 'status':('i32','u32')}
    require(result in allowed[row['result']], f'{name} wrong result class {result}')


def check_call_headers(reviews):
    # Inactive declarations are usually absent from the final ELF. Compile
    # a separate, never linked ARM object so they cannot inflate coverage.
    header = (PORT/'include/platform/canon_calls.h').read_text()
    names = set(re.findall(r'^extern \w+ (\w+)\(',header,re.M))
    names.update(('CancelTimer','create_init_task','dialog_set_property_str',
                  'gui_massive_event_loop','dm_set_print_level','dm_set_store_level',
                  'prop_deliver','LockEngineResources','UnLockEngineResources','GetEdmacAddress'))
    declarations = ['#include "dryos.h"', '#include "property.h"', '#include "edmac.h"']
    declarations.append('_Static_assert(__builtin_has_attribute(create_init_task, noreturn), "scheduler return");')
    for name in reviews:
        if name.endswith('_handler'):
            declarations.append(f'extern canon_dialog_fn {name};')
            names.add(name)
    declarations.append('void *references[] = {' + ','.join('&'+n for n in sorted(names)) + '};')
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp)/'calls.o'
        subprocess.run(['arm-none-eabi-gcc','-x','c','-std=gnu99','-D__ARM__',
                        '-DCONFIG_MAGICLANTERN=1','-DCONFIG_5D4=1','-DCONFIG_5D4_133=1',
                        '-march=armv7-r','-mthumb','-I../../include','-I../../src','-I.',
                        '-Iinclude','-Ibuild','-g','-c','-o',obj,'-'], cwd=PORT,
                       input='\n'.join(declarations),text=True,check=True)
        found = set()
        for name, result, args in signatures(run('arm-none-eabi-readelf','-wi',obj),names,{}):
            check_transport(reviews[name],f'{result}({",".join(args)})')
            found.add(name)
    require(found == names, f'missing ARM declarations {names-found}')
    print(f'Checked {len(found)} declarations in separate ARM header probe')


def thumb_target(rom, pc):
    """Decode unconditional Thumb B, B.W and BL using the two J bits."""
    hi, lo = struct.unpack_from('<HH', rom, pc-BASE)
    if hi & 0xf800 == 0xe000:
        displacement = (hi & 0x7ff) << 1
        sign = 1 << 11
    else:
        require(hi & 0xf800 == 0xf000 and lo & 0xd000 in (0x9000, 0xd000),
                f'expected Thumb branch at {pc:#x}')
        s = (hi >> 10) & 1
        i1 = 1 ^ s ^ ((lo >> 13) & 1)
        i2 = 1 ^ s ^ ((lo >> 11) & 1)
        displacement = s << 24 | i1 << 23 | i2 << 22 | (hi & 1023) << 12 | (lo & 2047) << 1
        sign = 1 << 24
    return pc + 4 + ((displacement ^ sign) - sign)


def check_review_evidence(entries, rom, ram, index, copies):
    # A saved callback is independent evidence of its Thumb bit. For ordinary
    # BL targets a RAM function pointer is neither expected nor required.
    registrations = {'lv_90fps_off_eventproc':0x7e30, 'lv_90fps_on_eventproc':0x7e28,
                     'lv_print_mode_eventproc':0x7e38, 'lv_set_movie_resol_eventproc':0x7ea8,
                     'smemShowFix':0x8c08}
    for name, slot in registrations.items():
        require(word(ram,slot) == word(rom,copies[2][0]-BASE+slot-copies[2][1])
                == entries[name][1]+1, f'{name} ROM/RAM registration')
    registrations['mpu_recv'] = 0x7a48
    registrations['LiveViewApp_handler'] = word(ram,entries['LiveViewApp_dialog'][1])+0x64
    total_calls = 0
    body_only = []
    rows = ['name\tROM_source\tdirect_branches\tfirst_branch\textra_ref\tRAM_callback_slot']
    reviews = reviewed_stubs(entries)
    for name, review in reviews.items():
        addr = entries[name][1]
        source = next((src + addr-lo for src,lo,hi in copies[:2] if lo <= addr < hi), addr)
        if name in registrations:
            require(word(ram,registrations[name])==addr+1, f'{name} RAM callback')
        calls = {src for src, in index.execute(
            "SELECT src FROM xrefs WHERE dst=? AND flow='call'", (addr,))}
        ref = review['extra_ref']
        if ref != '-':
            kind, address = ref.split(':')
            pc = int(address,16)
            if kind == 'branch':
                calls.add(pc)
            else:
                offset = pc-BASE
                require(kind in ('named','literal','veneer'), f'{name} unknown reference')
                if kind == 'veneer':
                    require(word(rom,offset)==0xe51ff004, f'{name} ARM LDR pc veneer')
                    offset += 4
                if kind == 'named':
                    label = name.removesuffix('_eventproc').encode()
                    require(rom.startswith(label+b'\0',offset+4), f'{name} ROM label')
                require(word(rom,offset)==addr+1, f'{name} Thumb literal')
        elif not calls and name not in registrations:
            body_only.append(name)
        for pc in calls:
            require(thumb_target(rom,pc)==addr, f'{name} branch target at {pc:#x}')
        count = len(calls)
        total_calls += count
        first = min(calls,default=None)
        rows.append('\t'.join([name,hex(source),str(count),hex(first) if first else '-',ref,
                               hex(registrations[name]) if name in registrations else '-']))
    require(set(body_only)=={n for n in reviews if n.startswith('canon_edmac_')},
            f'changed set of body-only stubs: {body_only}')
    (BUILD/'stub-evidence.tsv').write_text('\n'.join(rows)+'\n')
    print(f'Checked {len(rows)-1} reviewed Thumb entries, {total_calls} direct branches, {len(registrations)} RAM callback slots')


def check_prototypes(names):
    # Include static callbacks reached via RAM tables and module hooks.
    ptp = 'i32(ptr,ptr,u32,u32,u32,u32,u32,u32,u32,u32)'
    local = {
        'edmac8_timer_sample': 'void(i32,ptr)',
        'edmac8_timer_overrun': 'void(i32,ptr)',
        'redraw_after_cbr': 'void(i32,ptr)',
        'leds_on': 'void(i32,ptr)',
        'rawusb_dispatch': ptp,
        'usb_connect': 'u32(ptr,u32,u32)',
        'evf_readout_done': 'u32(ptr,u32,u32)',
        'keep_local_gui': 'i32(ptr,u32,ptr,u32)',
        'keep_local_ptp_ui': ptp,
        'record_canon_assert': 'void(ptr,ptr,i32)',
        'lj_done_cb': 'void(u32,u32)',
    }
    expected = dict(local, GUI_Control='void(i32,ptr,i32)', gui_init_end='void()',
                    SetTimerAfter='i32(i32,ptr,ptr,ptr)',
                    SetHPTimerAfterNow='i32(i32,ptr,ptr,ptr)',
                    SetHPTimerNextTick='i32(i32,i32,ptr,ptr,ptr)',
                    _prop_request_change='void(u32,ptr,u32)',
                    ptp_5d4_find_operation='i32(u32,ptr)',
                    ptp_5d4_add_operation='i32(u32,ptr,i32)',
                    ptp_5d4_remove_operation='i32(u32,i32)')
    prototypes = defaultdict(lambda: defaultdict(set))
    for obj in [BUILD/'magiclantern', *module_objects()]:
        require('Tag_ABI_VFP_args: VFP registers' not in run('arm-none-eabi-readelf','-A',obj),
                f'hard-float calls in {obj}')
        for name, result, args in signatures(run('arm-none-eabi-readelf','-wi',obj), names, local):
            signature = f'{result}({",".join(args)})'
            prototypes[name][signature].add(str(obj.relative_to(ROOT)))
    for name, signature in expected.items():
        require(set(prototypes[name]) == {signature}, f'{name} expected {signature}, got {dict(prototypes[name])}')
    # Explicit counts from 1.3.3 accessors, dispatchers and their callers.
    for name, count in {
        'dcache_clean':2, 'icache_invalidate':2, 'shamem_read':1,
        'canon_get_button_swap':1, 'canon_set_button_swap':2,
        'canon_edmac_flags_now':2, 'canon_edmac_address_now':2,
        'canon_edmac_geometry_now':2, '_engio_write':1, '_prop_request_change':3,
        'lv_raw_get_width':0, 'lv_raw_get_height':0, 'lv_raw_get_bits_per_pixel':0,
        'msg_queue_count':2, 'msg_queue_receive':3, 'msleep':1
    }.items():
        require(prototypes[name] and all(arity(sig) == str(count) for sig in prototypes[name]),
                f'{name} missing expected {count}-argument declaration')
    reviews = reviewed_stubs(stubs())
    check_call_headers(reviews)
    for name, row in reviews.items():
        for signature in prototypes.get(name, {}):
            check_transport(row, signature)
    rows = ['name\tparameters\tobjects\tsignature']
    for name, variants in sorted(prototypes.items()):
        require(len(variants)==1, f'conflicting signatures for {name}: {dict(variants)}')
        for sig, objects in variants.items():
            rows.append(f'{name}\t{arity(sig)}\t{",".join(sorted(objects))}\t{sig}')
    (BUILD/'prototypes.tsv').write_text('\n'.join(rows)+'\n')
    print(f'{len(prototypes)} DWARF signatures including {len(local)} local callbacks')
    return set(prototypes)


def arity(signature):
    args = signature.split('(')[1][:-1].split(',')
    return str(len([a for a in args if a and a != '...'])) + ('+' if '...' in args else '')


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
    products = module_products()
    require({p.stem for p in modules} == set(products), 'unexpected/missing staged modules')
    # Modules call optional providers through weak references. Check that the
    # package actually supplies each one, even if its .en flag is absent.
    providers = {sym: mod for mod, names in {
        'longexp': 'longexp_run', 'silent': 'hdrplus_run',
        'mlv_lite': 'raw4k2c_last_clip mlv_lite_5d4_busy',
        'hfr_clip': 'hfr_clip_run',
        'rawusb': 'rawusb_assert_count rawusb_apply rawusb_crc32 usbplus_lj_v1',
        'dot_tune': 'dot_tune_report dot_tune_start dot_tune_cancel dot_tune_halfpress dot_tune_set',
    }.items() for sym in names.split()}
    imports = []
    for path in modules:
        require(path.read_bytes() == products[path.stem].read_bytes(),
                f'stale module {path.name}')
        for line in run('arm-none-eabi-nm', '-u', path).splitlines():
            kind, name = line.split()
            if kind == 'w' and name in providers:
                consumer = {'usbplus_lj_v1': 'mlv_lite',
                            'mlv_lite_5d4_busy': 'mfconf'}.get(name, 'mcpusb')
                require(path.stem == consumer, f'unexpected weak import {name} in {path.name}')
                provider = products[providers[name]]
                defined = run('arm-none-eabi-nm', '-g', '--defined-only', provider)
                require(any(row.endswith(' T ' + name) for row in defined.splitlines()),
                        f'{provider.name} does not export {name}')
                imports.append(f'{path.name}\t{name}\tweak:{provider.name}')
                continue
            require(name in exports, f'{path.name} unresolved {name}')
            imports.append(f'{path.name}\t{name}\t{exports[name]:08x}')
    (BUILD/'module-bindings.tsv').write_text('module\timport\taddress\n' + '\n'.join(imports)+'\n')

    imported = {line.split('\t')[1] for line in imports}
    typed = check_prototypes(set(entries) | imported)
    functions = {n for n, (kind, _) in entries.items() if kind != 'DATA_PTR'}
    rows = ['name\tentry\tmodule_import\tdwarf_prototype']
    for name in sorted(functions):
        rows.append(f'{name}\t{expected[name]:08x}\t{int(name in imported)}\t{int(name in typed)}')
    (BUILD/'stub-coverage.tsv').write_text('\n'.join(rows)+'\n')
    print(f'{len(typed & functions)}/{len(functions)} function stubs have explicit DWARF prototypes')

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


def check_command(rom, name, code, delta):
    # FE29098A TBH [pc,r4,lsl #1]. Decode the case's ADR r2,log_string.
    base = 0x29098e
    require(0 <= code < 210 and rom[base-4:base].hex()=='dfe814f0', 'GUI command table')
    case = base + 2*struct.unpack_from('<H',rom,base+2*code)[0]
    adr = case + delta
    op = struct.unpack_from('<H',rom,adr)[0]
    label = ((adr+4) & ~3) + 4*(op & 255)
    require(op >> 8 == 0xa2 and rom.startswith(name.encode()+b'\0',label),
            f'GUI event {code} does not dispatch {name}')


def check_switches(rom, header):
    for name, delta in [('PRESS_BUTTON_SOMETHING',6),('LOCK_OFF',14),
                        ('OPEN_SLOT_COVER',14),('START_AS_CHECK',14)]:
        label = 'GUICMD_'+name
        check_command(rom, label+('(0x%x)' if delta==6 else ''), define(header,'GMT_'+label),delta)
    check_command(rom, 'GUICMD_MADE_QR_MWB(0x%x)', 78, 14)
    for name in ('BGMT_PRESS_HALFSHUTTER','BGMT_UNPRESS_HALFSHUTTER'):
        require(re.search(r'^#define\s+'+name+r'\s+\(-[0-9]+\)$',header.read_text(),re.M),
                f'{name} must remain internal')

    # bindReceiveSwitch uses TBB on the MPU switch, then on joystick state.
    base = 0x10a1e6
    require(rom[base-4:base].hex() == 'dfe80af0', 'switch TBB')
    def event(name, offset):
        value = define(header, 'BGMT_'+name)
        require(value < 256 and struct.unpack_from('<H',rom,offset)[0] == 0x2400+value,
                f'BGMT_{name} differs from MOVS r4 at {BASE+offset:#x}')

    for switch, offset, name in [
            (0,0,'MENU'), (1,10,'INFO'), (3,4,'PLAY'), (4,12,'TRASH'),
            (8,4,'PRESS_ZOOM_IN'), (8,8,'UNPRESS_ZOOM_IN'),
            (12,4,'PRESS_SET'), (12,8,'UNPRESS_SET'),
            (13,18,'WHEEL_LEFT'), (13,34,'WHEEL_RIGHT'),
            (14,18,'WHEEL_UP'), (14,34,'WHEEL_DOWN'),
            (0x20,4,'Q'), (0x21,12,'LV'), (0x21,12,'REC'), (0x23,4,'LIGHT'), (0x29,4,'RATE')]:
        start = base + 2*rom[base+switch]
        if switch >= 0x20:
            # 16-bit unconditional Thumb branch to the second switch block.
            branch = struct.unpack_from('<H',rom,start)[0]
            require(branch & 0xf800 == 0xe000, name)
            start += 4 + ((branch & 0x7ff) ^ 0x400)*2 - 0x800
        if switch in (8,12):
            require(rom[start:start+4].hex() == '012d01d1', f'{name} press/release branch')
        event(name, start+offset)
    joy = base + 2*rom[base+11] + 8
    require(rom[joy-8:joy].hex() == '0a2d2dd2dfe805f0', 'joystick TBB')
    directions = 'UP UP_RIGHT UP_LEFT RIGHT LEFT DOWN_RIGHT DOWN_LEFT DOWN'.split()
    for state, name in enumerate(['UNPRESS_UDLR','JOY_CENTER'] + ['PRESS_'+d for d in directions]):
        event(name, joy+2*rom[joy+state])
    require(not re.search(r'^\s*#define\s+BGMT_PICSTYLE\b',header.read_text(),re.M),
            'no independently identified Picture Style switch')


def check_interfaces(rom, ram, entries):
    for caller in (0xfe772ed4, 0xfe77c1c8, 0xfe7b1366):
        require(rom[caller-BASE-2:caller-BASE] == bytes.fromhex('0020') and
                thumb_target(rom, caller) == 0xfe4b81cc, 'zero reboot argument')
    require(thumb_target(rom, 0xfe4b81e0) == 0xfe4a5262, 'reboot property dispatch')
    check_switches(rom, PORT/'gui.h')
    # Validate instruction sequences as well as their PC-relative data.
    for offset, code, label in [
            (0x4b81cc,'08b503215da2009083207df742e8624804226946edf73ff808bd','reboot word and length'),
            (0x4b8364,'03000180','PROP_REBOOT literal'),
            (0x270d00,'0300018035f326fe','reboot handler'),
            (0x1718ee,'f8b505460e4614460346','GUI_Control saves r0-r2'),
            (0x171906,'2346324629460020bde8f040e5e6','enqueue type zero'),
            (0x1716e4,'05460f4690469946','type, param, object, arg'),
            (0x1716f0,'f94c40f20142a16a0e46491c91fbf2f302fb1311a162','cursor modulo 1025'),
            (0x17170a,'f44800eb061181e8a003206b','16-byte event store and queue'),
            (0x17174c,'f0491c2201a8','copy seven dispatch pointers'),
            (0x171756,'23f391fe','EndGuiInit'),
            (0x171762,'69460022206bc3f2dcece068401ee060','GUI receive and decrement'),
            (0x171788,'0098016855f821108847','dispatch via event type'),
            (0x171d6c,'241d07ccbde838401ef12cbd','dispatch three button fields'),
            (0x365b50,'094b10b51b6813b1bde810401847','assert target in r3'),
            (0xde166,'f0b593b004461d200d4616461290','assert takes r0-r2'),
            (0xde1d0,'ff48016a31bb01210162','first assert word'),
            (0x4c4646,'089b2a4600932046d4e91961079bb0470128','DIALOG five words and result'),
            (0x493aee,'08b51946029b00930b46fff790ff08bd','aligned seek offset and stacked origin'),
            (0x493adc,'08b51346ca17009313460a46fff798ff08bd','sign-extended seek offset'),
            (0x2743ce,'09a8c0f12cef242268461aa9c0f128ef16a80fc8','ADC start stack blocks'),
            (0x27519e,'0aa8c0f144e8282268461aa9c0f140e833465a46','DAC start stack blocks'),
            (0x44a44a,'d42268463ca9eaf7ecee38a80fc830f63bff35b0','DAC 212-byte stack block'),
            (0x293102,'aa6a601d617990470320','MPU buffer, first byte and discarded result'),
            (0xf2db98,'70b504460d461646','BTCM init task inputs'),
            (0x4cbeec,'0b4bc2ebc20210b553f82240','register bank index in r2'),
            (0x64f742,'d4e900403b4632462946a047','dialog handler and context'),
            (0x31a47c,'0df1300b','PTP packet base'),
            (0x31a52a,'1822684605f108011af17cee0aa8149e0fc8b0470646c007','PTP six stack words and r0-r3'),
            (0x43ddf2,'ea682146286805b0bde830401047','PTP send response slot and handle'),
            (0x4a8190,'f8b5044654480d4617461e46','timer arguments'),
            (0x4a81ae,'00983146b8471520','timer callback and overrun status'),
            (0x32f51a,'044659480f4616469846','HP timer arguments'),
            (0x32f554,'1528044603d1c5f313004146b0472046','HP overrun dispatch'),
            (0x32f56a,'044645480d461746ddf818801e46','next tick context from stack'),
            (0x32f5a8,'41462046b0471520','expired tick dispatch'),
            (0x32f5ba,'1528054602d141462046b0472846','next tick status'),
            (0x4405d4,'204670bd','PTP add status'),
            (0x440606,'204670bd','PTP remove status'),
            (0x440648,'0020f8bd1920f8bdc0682060','PTP find status and output'),
            (0x4a5262,'2de9f84302f10c08074689461546','property id, buffer, size'),
            (0x494338,'2de9f84340f2b123074620208846','rename paths'),
            (0xf2c14a,'2de9f8431546484a0e46016904460068ddf820801f46','transition fifth word on stack'),
            (0xf2c18c,'01684246e16139464368304698470028e4d1','matrix call and result test'),
            (0xa42d0,'a068bde8fc81','connect returns ComMgr USB state'),
            (0x55e62e,'50482a4606214460','Mem1ToRaw callback slot'),
            (0x55e6be,'2c484268002a04d029462046bde870401047','Mem1ToRaw forwards two words')]:
        require(rom.startswith(bytes.fromhex(code),offset), label)

    prop = ROOT/'src/property.h'
    require(define(prop,'PROP_REMOTE_SW1') == word(rom,0x4aef84) and
            define(prop,'PROP_REMOTE_SW2') == word(rom,0x4aef84)+1 and
            rom[0x4aeba2:0x4aebac].hex() == 'f84802226946f6f75bfb' and
            rom[0x4aebbe:0x4aebca].hex() == 'f14802226946401cf6f74cfb',
            'remote shutter property pair and two-byte requests')
    constants = PORT/'consts.h'
    # GUILockTask uses r4=0, r5=1, r6=2. Follow its state stores and
    # transition logs, independently of the display sensor property.
    tft = define(constants,'GUI_TFT_STATE_ADDR')
    require(tft == word(rom,0x495844)+68 and word(ram,tft) in (0,1,2) and
            rom[0x49579c:0x4957a4].hex() == '294f002401250226', 'TFT state')
    for text, log, store, code in [
            ('TurnOn -> TurnOff',0x495b3c,0x49580e,'c7e91046'),
            ('TurnOn -> MuteOn',0x495b5c,0x495824,'7d64'),
            ('TurnOff -> TurnOn',0x495f6c,0x495ba6,'7c64'),
            ('MuteOn -> TurnOn',0x495f8c,0x495ba6,'7c64'),
            ('MuteOn -> TurnOff',0x495fb0,0x495c50,'7e64')]:
        require(rom.startswith(b'GUILockTask '+text.encode(),log) and
                rom.startswith(bytes.fromhex(code),store),text)
    require('#define DISPLAY_IS_ON (*(const volatile unsigned *)GUI_TFT_STATE_ADDR == 0)'
            in constants.read_text(), 'TFT polarity')

    slot = define(constants,'EVENT_MGR_SLOT')
    sw1 = define(constants,'EVENT_MGR_SW1_OFFSET')
    mgr = word(ram,slot)
    em = word(ram,word(rom,0x2a6f44))
    require(slot==word(rom,0x4e3dd4) and rom[0x4e3f88:0x4e3f8a].hex()=='3c60' and
            rom.startswith(b'EventMgr\0',word(ram,mgr)-BASE) and word(ram,mgr+8)==em and
            rom.startswith(b'EMState\0',word(ram,em+4)-BASE) and
            word(rom,word(ram,em+16)-BASE+2*8+4)==0xfe2a6c81, 'EventMgr state dispatch')
    require(rom[0x2a6c8c:0x2a6c98].hex()=='01210020182e73d2dfe806f0' and
            sw1==132 and word(ram,mgr+sw1) in (0,1), 'SW1 field')
    for switch, store, log, suffix, code in [(0,0x2a6cb2,0x2a6fe0,'ON','c4f88410'),
                                             (11,0x2a6cf6,0x2a7040,'OFF','c4f88400')]:
        require(0x2a6c98+2*rom[0x2a6c98+switch]+2==store and
                rom.startswith(bytes.fromhex(code),store) and
                rom.startswith(b'emDeliverMulticastEvent : SW1'+suffix.encode(),log), 'SW1 '+suffix)
    require(rom.startswith(b'MeteringStart',0x1373f8) and
            rom.startswith(b'CurrentDispSensor',0x138388), 'legacy metering and sensor fields')
    require(define(ROOT/'src/property.h','PROP_TFT_STATUS')==word(rom,0x496080), 'TFT property')
    gui = word(rom,0x171ad8)
    ring = word(rom,0x171adc)
    require(gui == entries['gui_main_struct'][1] and word(ram,gui+40)<1025 and
            word(ram,gui+12)<=1025 and word(ram,gui+48), 'GUI queue fields')
    require(word(rom,0x435128)==entries['msg_queue_receive'][1]+1 and
            word(rom,0x435130)==entries['msg_queue_post'][1]+1, 'GUI queue veneers')
    require(word(rom,0x171b10)==define(PORT/'consts.h','GMT_FUNCTABLE'), 'GUI table literal')
    events = list(struct.iter_unpack('<4I',ram[ring:ring+16*1025]))
    require(len(events)==1025 and all(t<7 for t,_,_,_ in events), 'GUI event ring')
    seen = {param for t,param,_,_ in events if t==0}
    for name in ('MENU','TRASH','PRESS_SET','UNPRESS_SET','UNPRESS_UDLR','PRESS_DOWN','PRESS_UP'):
        require(define(PORT/'gui.h','BGMT_'+name) in seen, f'missing captured event {name}')
    require(rom[0x29091c:0x29091e] == bytes([define(PORT/'gui.h','GMT_OLC_INFO_CHANGED'),0x2c])
            and define(PORT/'gui.h','GMT_OLC_INFO_CHANGED') in seen, 'OLC comparison and captured event')
    dialog = word(ram,entries['LiveViewApp_dialog'][1])
    window = word(ram,dialog+4)
    require(rom.startswith(b'DIALOG\0',word(ram,dialog)-BASE) and
            rom.startswith(b'Window Instance\0',word(ram,window)-BASE) and
            word(ram,dialog+0x64)==entries["LiveViewApp_handler"][1]+1 and
            word(ram,window+36)==dialog and ram[dialog+44:dialog+52]==ram[window+16:window+24],
            'Live View dialog and window')
    rawusb = (ROOT/'modules/rawusb/rawusb.c').read_text()
    for field, address in [('CANON_ASSERT_HANDLER_PTR',word(rom,0x365b78)),
                           ('canon_assert_seen',word(rom,0xde5d0)+32), ('idle_dialog',0xb42c)]:
        require(re.search(r'\b'+field+r'\b[^;#]*?\)'+hex(address)+r'\b',rawusb),field)
    print('Checked 26 switch mappings, four GUI commands, 1025 RAM event slots and Canon callback dispatch')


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
                    require(rom[0x147966:0x14796a].hex() == 'fff795ff', 'EDMAC caller')
                elif name == 'smemShowFix':
                    # The index starts at PUSH, skipping two argument loads.
                    slot = 0x4000 + 0xf3b4a0 - 0xf3689c
                    require(kind == 'THUMB_FN' and addr == 0xfe2e7474 and
                            rom.startswith(b'smemShowFix\0',word(rom,0xf3b4a0)-BASE) and
                            word(rom,0xf3b4a4) == addr+1 and
                            ram[slot:slot+8] == rom[0xf3b4a0:0xf3b4a8] and
                            rom[0x2e7474:0x2e747a].hex() == 'd64940f21412', 'smemShowFix registration')
                elif name == 'canon_set_button_swap' and addr == 0xfe480144:
                    require(index.execute('SELECT 1 FROM xrefs WHERE src=0xfe721418 AND dst=?',
                                          (addr,)).fetchone(), f'unconfirmed entry {name}')
                else:
                    require(mode == ('Thumb',) and kind == 'THUMB_FN', f'unconfirmed entry {name}')
            sample = rom[source-BASE:source-BASE+12]
            require(len(sample) == 12 and len(set(sample)) > 1, f'empty code {name}')

    check_review_evidence(entries, rom, ram, index, copies)
    check_dma(research/'LOGS/ROM1.BIN',rom,ram,reviewed_stubs(entries),thumb_target,
              BUILD/'asif-layout.tsv')
    check_interfaces(rom, ram, entries)
    constants = PORT/'consts.h'
    for key, offset in [('CARD_LED_ADDRESS',0x26a5a8), ('LEDON',0x26a5a4), ('LEDOFF',0x26a5ac),
                        ('DRYOS_ASSERT_HANDLER',0x365b78)]:
        require(define(constants,key) == word(rom,offset), key)
    for key, opcode in [('BR_PRE_CSTART','3df018fa'), ('BR_CSTART','3df0fbb9'),
                        ('BR_BZERO32','57f39eee'), ('BR_CREATE_ITASK','57f3c8eb')]:
        off = define(constants,key) - BASE
        require(rom[off:off+4].hex() == opcode, key)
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
    require(define(constants,'EDMAC_READ_ROUTES')==word(rom,0x148d58) and
            define(constants,'EDMAC_SELECTOR_BASE')==word(rom,0x148d5c), 'EDMAC read selectors')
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
        require(word(ram,obj)==word(rom,0xf2a094+word(rom,0xf2c274)) and
                word(ram,obj+12)==0xf2c14a-0xf2a094+1 and word(ram,obj+28)<states,
                'state object type, dispatcher or current state')
        require(struct.unpack_from('<III',ram,obj+16) == (matrix,inputs,states), 'state object dimensions')
        require([i for i in range(inputs*states) if word(rom,matrix-BASE+8*i+4)==handler] == slots,
                'state transition positions')
    for off, action in [(0x55e860,'Set'), (0x55e880,'Start'), (0x55e8a4,'Stop')]:
        require(rom.startswith(f'SHT_SSDEVELOP_PATH_{action}Mem1ToRaw'.encode(),off), 'LJ92 backend')
    require(word(rom,0x2348a0)==0x43f8e92d and word(rom,0x25b0e0)==0xd2121100, 'filmlook panel')
    logs = research/'data/usb-logs'
    pepper = json.loads((logs/'PEPPER-ADDRESSES.json').read_text())
    require(pepper['source']=='live' and set(pepper['raw_progress']['pepper_slots']) ==
            {'0x43b50000','0x761a8000'}, 'Pepper addresses')
    slots = re.search(r'pepper_source\[\] = \{([^}]+)',(PORT/'function_overrides.c').read_text())
    require(slots and slots[1].split(', ') == list(pepper['raw_progress']['pepper_slots']), 'Pepper slot order')
    lite = ROOT/'modules/raw_video/mlv_lite'
    # Confirm the original DHT in both processor images. Optional custom
    # Huffman codes are a codec experiment, not a Canon calibration.
    huffman = (lite/'fhd_lj_huffman.h').read_text().split('lj_canon[8] = {')[1].split('}')[0]
    table = struct.pack('<8I', *(int(x.strip(),0) for x in huffman.split(',') if x.strip()))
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
        (ROOT/'modules/rawusb/rawusb.c',[0xfe4a5263,0xfe4f9a1f,0xfe2caa3f,0xfe0de167,entries['_FIO_RenameFile'][1]+1]),
        (lite/'lj_stereo.h',[0xfe277963,0xfe449a13,0xfe44a01b,0xfe449aa9,
                             0xfe449b4b,0xfe449adf,0xfe449b11]),
        (lite/'fhd_lj.h',[0xfe55e61f,0xfe55e641,0xfe55e65b,0xfe27493d,0xfe274233])]:
        source = re.sub(r'/\*.*?\*/|//[^\n]*', '', path.read_text(),flags=re.S).lower()
        for addr in calls:
            require(f'{addr:#x}' in source, f'{path.name} missing {addr:#x}')
            entry = addr-1
            if addr == 0xfe4f9a1f:
                continue  # ROM dispatch and live RAM handler checked above
            prefixes = {0xfe55e61f:'70b58fa20546',0xfe55e641:'0321a5208ea2',0xfe55e65b:'0321a52091a2'}
            if addr in prefixes:
                require(rom[entry-BASE:entry-BASE+6].hex() == prefixes[addr], f'LJ92 {addr:#x}')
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
