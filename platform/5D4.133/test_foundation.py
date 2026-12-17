"""Negative controls for check_foundation.py. Original files are read only."""
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import check_foundation as audit


class FoundationTests(unittest.TestCase):
    def test_reviewed_entry(self):
        entries = audit.stubs()
        entries['smemShowFix'] = ('THUMB_FN',0xfe2e747a)
        with self.assertRaisesRegex(SystemExit, 'smemShowFix'):
            audit.reviewed_stubs(entries)

    def test_transport(self):
        reviews = audit.reviewed_stubs(audit.stubs())
        for name, bad in [('CancelTimer','void(i32)'),
                          ('LiveViewApp_handler','i32(ptr,ptr,u32)'),
                          ('FIO_SeekFile64','i64(ptr,i32,i32)'),
                          ('FIO_SeekFile64','i32(ptr,i64,i32)'),
                          ('FIO_SeekFile','i32(ptr,u32,i32)'),
                          ('_FIO_GetFileSize64','i64(ptr)'),
                          ('canon_asif_start_dma_adc','i32(ptr,u32,ptr,u32,ptr,u32)'),
                          ('canon_edmac_set_address','void(u32,u32)'),
                          ('mpu_send','i32(ptr,u32)')]:
            with self.subTest(name=name,bad=bad), self.assertRaisesRegex(SystemExit,name):
                audit.check_transport(reviews[name],bad)
        audit.check_transport(reviews['FIO_SeekFile64'],'i64(ptr,i64,i32)')

    def test_branch_decode(self):
        # Assemble synthetic forward and backward branches independently
        # of the firmware image. Check narrow, wide and linked encodings.
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / 'branches.s'
            obj = source.with_suffix('.o')
            binary = source.with_suffix('.bin')
            source.write_text('.syntax unified\n.thumb\n'
                              'b.n 1f\nnop\n1: nop\nnop\n'
                              'b.w 2f\n2: bl 2b\n')
            audit.run('arm-none-eabi-as', '-march=armv7-r', source, '-o', obj)
            audit.run('arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', obj, binary)
            code = binary.read_bytes()
        for offset, target in ((0, 4), (8, 12), (12, 12)):
            self.assertEqual(audit.thumb_target(code, audit.BASE + offset), audit.BASE + target)
        with self.assertRaisesRegex(SystemExit, 'expected Thumb branch'):
            audit.thumb_target(bytes(4),audit.BASE)

    def test_asif_mapping(self):
        from dma_abi import start_map
        code = ['ldr r0, [sp, #40]', 'str r0, [r4, #64]']
        mapping = start_map(code,92)
        self.assertEqual(mapping[:6], (13,14,15,16,17,18))
        self.assertEqual(mapping[16],0)
        with self.assertRaisesRegex(ValueError,'ABI mismatch'):
            start_map(code+code,92)
        with self.assertRaisesRegex(ValueError,'ABI mismatch'):
            start_map(['ldr r0, [sp, #36]', code[1]],92)

    def test_selector_ranges(self):
        source = (audit.ROOT/'src/edmac.c').read_text()
        code = """
#include <assert.h>
#include <stdint.h>
#define CONFIG_5D4 1
#define EDMAC_CONN_TABLE_ADDR 0x1000
#define EDMAC_READ_ROUTES 0x2000
#define EDMAC_SELECTOR_BASE 0x4000
static uint32_t ram[50], rows[134][3], shadow[0x1000/4];
static uint32_t MEM(uint32_t addr) {
    if (addr < EDMAC_READ_ROUTES) return ram[(addr-EDMAC_CONN_TABLE_ADDR)/4];
    unsigned delta = addr-EDMAC_READ_ROUTES;
    assert(delta%12==0 && delta/12<134);
    return rows[delta/12][0];
}
static uint32_t shamem_read(uint32_t addr) {
    if (addr == 0xd0005000) return 7;
    assert(addr >= EDMAC_SELECTOR_BASE && addr < EDMAC_SELECTOR_BASE+0x1000);
    return shadow[(addr-EDMAC_SELECTOR_BASE)/4];
}
"""
        for text in [source.split('#else',1)[0],(audit.ROOT/'src/edmac.h').read_text()]:
            code += '\n'.join(line for line in text.splitlines() if line.startswith(
                ('#define NUM_EDMAC_', '#define EDMAC_DIR_')))+'\n'
        for fn in ['edmac_get_dir','edmac_get_connection']:
            start = source.index('uint32_t '+fn+'(')
            code += source[start:source.index('\n}',start)+2]+'\n'
        code += """
int main(void) {
    ram[0] = 0xd0005000;
    assert(edmac_get_connection(0,EDMAC_DIR_WRITE)==7);
    ram[0] = 0xd0105000;
    assert(edmac_get_connection(0,EDMAC_DIR_WRITE)==255);
    ram[0] = 0xd0005001;
    assert(edmac_get_connection(0,EDMAC_DIR_WRITE)==255);
    assert(edmac_get_connection(25,EDMAC_DIR_WRITE)==255);
    assert(edmac_get_connection(26,EDMAC_DIR_WRITE)==255);
    for (unsigned i=0; i<134; i++) {
        rows[i][0] = i<56 ? 32+4*i : i<100 ? 1024+4*(i-56) : 2304+4*(i-100);
        shadow[rows[i][0]/4] = 0xffffffff;
    }
    for (unsigned i=0; i<134; i++) {
        shadow[rows[i][0]/4] = 0;
        assert(edmac_get_connection(26,EDMAC_DIR_READ)==i);
        shadow[rows[i][0]/4] = 0xffffffff;
    }
    shadow[rows[0][0]/4] = 0;
    unsigned saved = rows[133][0];
    rows[133][0] = 0x1000;
    assert(edmac_get_connection(26,EDMAC_DIR_READ)==255);
    rows[133][0] = 33;
    assert(edmac_get_connection(26,EDMAC_DIR_READ)==255);
    rows[133][0] = 0xfffffffc;
    assert(edmac_get_connection(26,EDMAC_DIR_READ)==255);
    rows[133][0] = saved;
    assert(edmac_get_connection(26,EDMAC_DIR_READ)==0);
    ram[49] = 0x103;
    shadow[rows[56][0]/4] = shadow[rows[100][0]/4] = ram[49];
    assert(edmac_get_connection(49,EDMAC_DIR_READ)==255);
    assert(edmac_get_connection(50,EDMAC_DIR_READ)==UINT32_MAX);
}
"""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'routes.c'
            path.write_text(code)
            audit.run('cc','-std=c99','-Wall','-Werror',path,'-o',path.with_suffix(''))
            audit.run(path.with_suffix(''))

    def test_module_keys(self):
        # Compile the actual translations and sender with recording stubs.
        source = (audit.ROOT/'src/module.c').read_text()
        keys = (audit.ROOT/'src/module.h').read_text().splitlines()
        code = '\n'.join(line for line in keys if line.startswith('#define MODULE_KEY_'))
        code += r"""
#include <assert.h>
#include "gui.h"
#define CONFIG_5D4 1
static int sw1, sw2, posted = -100;
static void SW1(int value, int wait) { sw1 = value; }
static void SW2(int value, int wait) { sw2 = value; }
static void fake_simple_button(int key) { posted = key; }
"""
        code += source[source.index('#define MODULE_TRANSLATE_KEY('):source.index('int handle_module_keys(')]
        code += r"""
int main(void) {
    assert(module_translate_key(78, MODULE_KEY_PORTABLE) == 0);
    assert(module_translate_key(19, MODULE_KEY_PORTABLE) == 0);
    assert(module_translate_key(BGMT_PRESS_HALFSHUTTER, MODULE_KEY_PORTABLE) == MODULE_KEY_PRESS_HALFSHUTTER);
    assert(module_translate_key(BGMT_UNPRESS_HALFSHUTTER, MODULE_KEY_PORTABLE) == MODULE_KEY_UNPRESS_HALFSHUTTER);
    module_send_keypress(MODULE_KEY_PRESS_HALFSHUTTER);
    module_send_keypress(MODULE_KEY_PRESS_FULLSHUTTER);
    assert(sw1 && sw2);
    module_send_keypress(MODULE_KEY_UNPRESS_FULLSHUTTER);
    assert(sw1 && !sw2);
    module_send_keypress(MODULE_KEY_UNPRESS_HALFSHUTTER);
    assert(!sw1 && !sw2);
    assert(module_send_keypress(MODULE_KEY_PICSTYLE) < 0);
    assert(module_send_keypress(9999) < 0 && posted == -100);
    assert(!module_send_keypress(MODULE_KEY_WHEEL_UP) && posted == 0);
}
"""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'keys.c'
            path.write_text(code)
            audit.run('cc','-std=c99','-Wall','-Werror','-iquote',audit.PORT,path,'-o',path.with_suffix(''))
            audit.run(path.with_suffix(''))

    def test_wrong_event(self):
        # A valid ADR in a different TBH case is insufficient.
        import struct
        base = 0x29098e
        data = bytearray(base+600)
        struct.pack_into('<H',data,base+2*83,220)
        struct.pack_into('<H',data,base+2*89,230)
        struct.pack_into('<H',data,base+440+14,0xa201)
        struct.pack_into('<H',data,base+460+14,0xa201)
        data[base+462:base+478] = b'GUICMD_LOCK_OFF\0'
        def window(offset, length):
            return (offset, length) == (base - 4, 4)

        audit.check_command(data,window,'GUICMD_LOCK_OFF',83,14)
        with self.assertRaisesRegex(SystemExit, 'does not dispatch'):
            audit.check_command(data,window,'GUICMD_LOCK_OFF',89,14)

    def test_wrong_callback(self):
        original = audit.signatures
        for target in ('evf_readout_done','rawusb_dispatch'):
            def changed(*args):
                for name, result, params in original(*args):
                    if name == target:
                        if target == 'evf_readout_done':
                            result = 'ptr'
                        else:
                            params = params[:6]
                    yield name, result, params
            with self.subTest(target=target), patch.object(audit,'signatures',changed):
                with self.assertRaisesRegex(SystemExit,target+' expected'):
                    audit.check_prototypes(set(audit.stubs()))

    def test_wrong_capture(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'ROM1.BIN'
            path.write_bytes(bytes(32))
            with self.assertRaisesRegex(SystemExit, 'unrecognized capture'):
                audit.read_dump(path,audit.ROM_HASH)

    def test_stale_stub(self):
        entries = audit.stubs()
        # A different, valid Thumb entry must not pass just because it exists.
        entries['msleep'] = entries['task_create']
        with self.assertRaisesRegex(SystemExit, 'stub inventory changed'):
            audit.check_build(entries)

    def test_lost_thumb_bit(self):
        real = audit.symbols(audit.BUILD/'stubs.o')
        real['msleep'] &= ~1
        with patch.object(audit, 'symbols', return_value=real):
            with self.assertRaisesRegex(SystemExit, 'stubs.o differs'):
                audit.check_build(audit.stubs())

    def test_wrong_field_width(self):
        original = audit.run
        def narrow(*args):
            return original(*args).replace('LVAE_MOV_M_CTRL (*(volatile uint32_t',
                                           'LVAE_MOV_M_CTRL (*(volatile uint8_t')
        with patch.object(audit, 'run', side_effect=narrow):
            with self.assertRaisesRegex(SystemExit, 'LVAE_MOV_M_CTRL differs'):
                audit.check_headers()


if __name__ == '__main__':
    unittest.main()
