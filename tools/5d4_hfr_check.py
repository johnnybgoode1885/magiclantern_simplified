#!/usr/bin/env python3
"""Read-only 5D4.133 stock 100p HFRD v1 and optional blobdump validator."""
import argparse
import json
from pathlib import Path
import struct


def require(condition, message):
    if not condition:
        raise ValueError(message)


def word(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def snapshot(rows):
    require(isinstance(rows, list) and 2 <= len(rows) <= 2048, 'bad probe row count')
    words = []
    for row in rows:
        require(isinstance(row, list) and len(row) == 4, 'expected four words per row')
        for raw in row:
            require(isinstance(raw, str), 'expected hex words')
            value = int(raw, 16)
            require(0 <= value <= 0xffffffff, 'word outside uint32')
            words.append(value)
    magic, version, ms, flags, fps, res, crop, mode = words[:8]
    require((magic, version) == (0x44524648, 1), 'expected HFRD v1')
    require(flags in (3, 7) and (fps, res, crop, mode) == (100, 1, 0, 6),
            'expected stock 100p movie Live View, uncropped, scan mode 6')
    i, sections, pointers = 8, {}, {}
    while i < len(words) and words[i] != 0x454e4421:
        require(i + 3 <= len(words), 'short section header')
        tag, address, size = words[i:i+3]
        i += 3
        if tag == 0x50545220:
            require(address not in pointers, 'duplicate pointer')
            pointers[address] = size
            continue
        require(tag not in sections and size % 4 == 0 and size <= 0x4000
                and i + size//4 <= len(words), 'duplicate, short or malformed section')
        sections[tag] = address, struct.pack(f'<{size//4}I', *words[i:i+size//4])
        i += size//4
    require(i < len(words) and len(words)-i <= 4 and not any(words[i+1:]),
            'missing END or unexpected trailing rows')

    def section(tag, address, size):
        key = int.from_bytes(tag, 'big')
        start, data = sections.get(key, (None, b''))
        require(start == address and len(data) >= size, f'bad {tag!r} section')
        if tag in (b'CMOS', b'P28 '):
            require(pointers.get(key) == start and 0x4000 <= start < 0x80000000
                    and not start % 4 and (start & 0x3fffffff) >= 0x4000
                    and (start & 0x3fffffff)+len(data) <= 0x40000000, 'bad RAM pointer')
        return data

    lv = section(b'LVPT', 0x13600, 0xbc)
    head = section(b'LVHD', 0x12f00, 0x78)
    cmos = section(b'CMOS', word(head, 0x64), 0x10c4)
    p28 = section(b'P28 ', word(head, 0x60), 16)
    rec = flags == 7
    # FE20CD40 calls FE20C49E then FE20C804. The page at 13630 selects
    # a second set of 19 geometry records even when scan mode is unchanged.
    page = int(not rec)
    path = 2 + page
    require((word(lv, 0x2c), word(lv, 0x30)) == (6, page), 'inconsistent scan/page')
    fifo = struct.unpack_from('<4I', lv, 0x58)
    require(fifo == ((2304, 786, 2248, 762) if rec else (2304, 922, 2248, 900)),
            'inconsistent FIFO or nominal size')
    published = struct.unpack_from('<4I', lv, 0xac)
    require(published == (0xfee31e40 + 92*path, 0xfee3217c + 28*path,
                          0xfee32278 + 128*path, 0xfee326f8), 'inconsistent path publications')
    n = word(head, 0x74)
    require(n in ((555, 556) if rec else (826, 827)), 'unrecognized 100p period count')
    check_patterns(cmos)
    return dict(state='REC' if rec else 'standby', ms=ms, page=page, periods=n,
                fifo=list(fifo[:2]), nominal=list(fifo[2:]), published=list(published),
                v_request_model_bytes=8*fifo[1], gain_table_present=len(cmos) >= 0x3338,
                active_bank=None, dma_verified=False), cmos, p28


def check_patterns(cmos):
    # EOS R efb84363a src/rectest_r.c rr_h33w top-row hypothesis.
    # FE5A38BE selects 480-byte lists on the 5D4. Never use donor addresses.
    for kind, pair in ((3, (0x19201242, 0x19502301)), (4, (0x19201244, 0x19503500))):
        start = 0x764 + 480*kind
        require(struct.unpack_from('<II', cmos, start+84) == pair, 'unexpected row pattern')
        data = struct.unpack_from('<114I', cmos, start)
        require(data[113] == 0xffffffff and 0xffffffff not in data[:113], 'bad full-list length')
        require([i for i,x in enumerate(data[:113]) if x >> 22 in (0x64,0x65)] == [21,22],
                'duplicate full-list row command')
    require(struct.unpack_from('<II', cmos, 0xee4+96) == (0x1a0000d1, 0x1a400847),
            'unexpected vertical window')


def banks(blob):
    require(len(blob) in (0x37e0, 0x47e0), 'expected complete CMOS or CMOS plus mode table')
    check_patterns(blob)
    # FE5A3824 and FE5A38E0 both submit stock row commands before
    # the type-specific list. First form is DMA halfword order.
    require(struct.unpack_from('<II',blob,0x170) == (0x12441920,0x35001950)
            and struct.unpack_from('<II',blob,0x3428) == (0x19201244,0x19503500),
            'unexpected common initialization pattern')
    for base, count, swapped, expected in ((0, 458, True, [92,93]),
                                           (0x3398, 131, False, [36,37]),
                                           (0x3338, 4, False, []),
                                           (0x3768, 4, False, [])):
        commands = struct.unpack_from(f'<{count}I', blob, base)
        if not swapped:
            require(0xffffffff not in commands and word(blob,base+4*count) == 0xffffffff,
                    'bad common list length')
        shift = 6 if swapped else 22
        require([i for i,x in enumerate(commands) if (x >> shift & 1023) in (0x64,0x65)]
                == expected, 'unexpected common row command')
    result = []
    for k in range(9):
        # FE5A39AA. The gain words have swapped 16-bit halves.
        start = 0x10c4 + 1764*4 + 196*k
        data = struct.unpack_from('<49I', blob, start)
        # 0x54 halfwords in this dispatch, followed by a sentinel.
        require(data[42] == 0xffffffff and 0xffffffff not in data[:42], 'bad gain length')
        require(not any((x >> 6 & 1023) in (0x64, 0x65) for x in data[:42]),
                f'row command inside bank {k}')
        require(data[34:36] == (0x00d11a00, 0x08471a40), f'window mismatch in bank {k}')
        a, b = data[32:34]
        require(a & 65535 == 0x1400 and b & 65535 == 0x2001, f'bad timing tags in bank {k}')
        n = a >> 16
        require((n == 0 and b >> 16 == 459) or
                (n in (555, 556) and b >> 16 == n-4), f'unrecognized timing in bank {k}')
        result.append(n or None)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('snapshot', type=Path, help='single rawusb HFRD v1 JSON')
    parser.add_argument('--blob', type=Path, help='independent stock CMOS blobdump binary')
    args = parser.parse_args()
    try:
        info, cmos, _ = snapshot(json.loads(args.snapshot.read_text())['probe_words'])
        if info['gain_table_present']:
            info['snapshot_bank_periods'] = banks(cmos[:0x37e0])
        if args.blob:
            info['separate_blob_bank_periods'] = banks(args.blob.read_bytes())
        info['published'] = [hex(v) for v in info['published']]
        print(json.dumps(info, indent=2))
    except (ValueError, OSError, TypeError, KeyError, struct.error) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
