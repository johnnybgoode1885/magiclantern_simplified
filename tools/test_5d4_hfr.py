"""Synthetic HFRD v1 controls. Run with python3 tools/test_5d4_hfr.py."""
import runpy
from pathlib import Path
import struct
import unittest

api = runpy.run_path(str(Path(__file__).with_name('5d4_hfr_check.py')))
snapshot, banks = api['snapshot'], api['banks']


def put(buf, start, *values):
    struct.pack_into(f'<{len(values)}I', buf, start, *values)


def make_blob():
    data = bytearray(0x37e0)
    for end in (0x3398+131*4, 0x3338+16, 0x3768+16):
        put(data, end, 0xffffffff)
    put(data, 0x170, 0x12441920, 0x35001950)
    put(data, 0x3428, 0x19201244, 0x19503500)
    put(data, 0xd58, 0x19201242, 0x19502301)
    put(data, 0xf38, 0x19201244, 0x19503500)
    put(data, 0xf44, 0x1a0000d1, 0x1a400847)
    for base in (0xd04, 0xee4):
        put(data, base+113*4, 0xffffffff)
    for i in range(9):
        base = 0x2c54+196*i
        put(data, base+128, 0x1400, 0x1cb2001, 0xd11a00, 0x8471a40)
        put(data, base+168, 0xffffffff)
    return data


def synthetic(rec=True, short=False):
    page = int(not rec)
    lv, head = bytearray(256), bytearray(256)
    put(lv, 0x2c, 6, page)
    put(lv, 0x58, 2304, 786 if rec else 922, 2248, 762 if rec else 900)
    put(lv, 0xac, 0xfee31ef8+92*page, 0xfee321b4+28*page, 0xfee32378+128*page, 0xfee326f8)
    put(head, 0x60, 0x10000, 0x20000)
    put(head, 0x74, 555 if rec else 826)
    words = [0x44524648, 1, 0, 7 if rec else 3, 100, 1, 0, 6]
    for name, addr, data in [(b'LVPT',0x13600,lv), (b'LVHD',0x12f00,head),
                             (b'CMOS',0x20000,make_blob()[:8192 if short else 0x37e0]),
                             (b'P28 ',0x10000,bytes(16))]:
        key = int.from_bytes(name,'big')
        if name in (b'CMOS',b'P28 '):
            words.extend([0x50545220, key, addr])
        words.extend([key, addr, len(data)])
        words.extend(struct.unpack(f'<{len(data)//4}I',data))
    words.append(0x454e4421)
    words.extend([0]*(-len(words)%4))
    return [list(map(hex,words[i:i+4])) for i in range(0,len(words),4)]


class TestHFR(unittest.TestCase):
    def test_modes(self):
        for rec, h in [(True,786), (False,922)]:
            for short in (True,False):
                info, _, _ = snapshot(synthetic(rec,short))
                self.assertEqual(info['v_request_model_bytes'], h*8)
                self.assertEqual(info['gain_table_present'], not short)
                self.assertIsNone(info['active_bank'])
                self.assertFalse(info['dma_verified'])

    def test_mixed(self):
        for index in (0,1,3,4,5,6,7,9,10,11+0x2c//4,11+0x30//4,11+0x5c//4,
                      11+0xac//4,11+0xb4//4,78+0x64//4,78+0x74//4):
            rows = synthetic()
            rows[index//4][index%4] = '0x78'
            with self.subTest(index=index), self.assertRaises(ValueError):
                snapshot(rows)
        for rows in (synthetic()[:-2],synthetic()+[['0']*4],synthetic()[:1]):
            with self.assertRaises(ValueError):
                snapshot(rows)

    def test_banks(self):
        b = make_blob()
        put(b, 0x2c54+196*8+128, 0x22c1400, 0x2282001)
        self.assertEqual(banks(b), [None]*8+[556])
        for pos in (0x170,0x3428,0xf38,0xd58,0xf44,0xee4+113*4,
                    0x2c54+196*8+132,0x2c54+196*8+136,0x2c54+168):
            broken = b.copy()
            broken[pos] ^= 1
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                banks(broken)
        put(b,0x2c54+4,0x12441920)
        with self.assertRaises(ValueError):
            banks(b)
        with self.assertRaises(ValueError):
            banks(b[:8192])


if __name__ == '__main__':
    unittest.main()
