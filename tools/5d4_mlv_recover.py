#!/usr/bin/env python3
"""Audit a 5D4 MLV chunk. Optionally export its contiguous complete prefix."""
import argparse
import json
from pathlib import Path
from struct import unpack_from, pack_into


def valid_lj(data, pos, width, height):
    """Check 5D4 LJ92 framing and tables. Does not decode entropy."""
    if width % 2 or data[pos:pos+2] != b'\xff\xd8':
        return False
    pos += 2
    ids = None
    tables = set()
    while pos + 4 <= len(data):
        prefix, marker, size = unpack_from('>BBH', data, pos)
        pos += 2
        if prefix != 255 or size < 2 or pos+size > len(data):
            return False
        p = data[pos+2:pos+size]
        pos += size
        if marker == 0xc4:
            while p:
                if len(p) < 17 or p[0] > 1:
                    return False
                count = sum(p[1:17])
                slots = 1
                for n in p[1:17]:
                    slots = 2*slots - n
                    if slots < 0:
                        return False
                if not 1 <= count <= 16 or len(p) < 17+count or max(p[17:17+count]) > 15:
                    return False
                tables.add(p[0] << 4)
                p = p[17+count:]
        elif marker == 0xc3:
            if (ids or size != 14 or p[0] not in (10, 12, 14)
                    or unpack_from('>HHB', p, 1) != (height, width//2, 2)
                    or p[6] == p[9] or p[7:9] != b'\x11\0' or p[10:] != b'\x11\0'):
                return False
            ids = p[6], p[9]
        elif marker == 0xda:
            if (size != 10 or p[0] != 2 or ids != (p[1], p[3])
                    or p[2] not in tables or p[4] not in tables or p[5:] != b'\1\0\0'):
                return False
            end = data.find(b'\xff\xd9', pos)
            return (end >= pos + (width*height+7)//8 and len(data)-end <= 5
                    and not any(data[end+2:]))
        else:
            return False
    return False


def scan(src, dst=None, audio_only=False):
    """audio_only: also accept a piece without video, such as the last one of a long take."""
    head = bytearray(src.read(52))
    if len(head) != 52 or head[:8] != b'MLVI4\0\0\0':
        raise ValueError('Invalid MLVI')
    video, audio, declared, sounds = unpack_from('<HHII', head, 32)
    if video not in (1, 33) or audio > 1:
        raise ValueError('Unsupported classes')
    if dst:
        dst.write(head)
    frames = aud = gaps = 0
    last = stamp = raster = None
    offset = 52
    reason = 'eof'
    wav = None
    audio_bytes = 0
    # A recovered split can begin partway through the audio timeline.
    origin = None
    metadata = {b'RTCI': 44, b'EXPO': 40, b'LENS': 96, b'WBAL': 44, b'INFO': 128, b'MARK': 20}
    audio_last = audio_stamp = -1
    while hdr := src.read(8):
        reason = 'short header'
        if len(hdr) < 8:
            break
        kind, length = unpack_from('<4sI', hdr)
        reason = 'invalid size'
        if not 16 <= length <= 16*1024*1024:
            break
        data = hdr + src.read(length-8)
        reason = 'torn block'
        if len(data) != length:
            break
        reason = 'invalid ' + repr(kind)
        if kind == b'RAWI':
            if raster or length != 180:
                break
            w, h = unpack_from('<HH', data, 16)
            pitch, size, bits = unpack_from('<III', data, 36)
            if not (0 < w <= 4104 and 0 < h <= 2166 and bits in (12, 14, 16)
                    and unpack_from('<II', data, 28) == (h, w)
                    and pitch*8 == w*bits and size == pitch*h):
                break
            raster = size
        elif kind == b'WAVI':
            if not audio or length != 32 or wav:
                break
            fmt = unpack_from('<HHIIHH', data, 16)
            if fmt not in ((1, 1, 48000, 96000, 2, 16), (1, 2, 48000, 192000, 4, 16)):
                break
            wav = fmt
        elif kind in metadata:
            if length != metadata[kind]:
                break
        elif kind == b'VIDF':
            if length < 32 or not raster or (audio and not wav):
                break
            tick, number = unpack_from('<QI', data, 8)
            start = 32 + unpack_from('<I', data, 28)[0]
            if start >= length or (last is not None and (number <= last or tick < stamp)):
                break
            if video == 33:
                if not valid_lj(data, start, w, h):
                    break
            else:
                # The camera fills uncompressed frames up to a whole sector,
                # and mlv_lite adds 4 check bytes before that.
                spare = length-start-raster
                if spare and not (0 < spare < 512+4 and length % 512 == 0):
                    break
            if last is not None:
                gaps += number-last-1
            stamp, last = tick, number
            frames += 1
        elif kind == b'AUDF':
            if not wav or length < 24:
                break
            n = length-24-unpack_from('<I', data, 20)[0]
            tick, number = unpack_from('<QI', data, 8)
            if n <= 0 or n % wav[4] or number <= audio_last or tick < audio_stamp:
                break
            if origin is None:
                origin = tick if number else 0
            if abs(tick - origin - audio_bytes * 1000000 // wav[3]) > 1:
                break
            audio_bytes += n
            audio_last, audio_stamp = number, tick
            aud += 1
        elif kind not in (b'IDNT', b'RAWC', b'NULL'):
            break
        offset += length
        if dst:
            dst.write(data)
        reason = 'eof'
    if not frames and not (audio_only and aud and reason == 'eof'):
        raise ValueError('No complete video frames')
    if dst:
        pack_into('<HH', head, 24, 0, 1)
        flags = unpack_from('<I', head, 28)[0] | (2 if gaps else 0) | (8 if reason != 'eof' else 0)
        pack_into('<I', head, 28, flags)
        pack_into('<II', head, 36, frames, aud)
        dst.seek(0)
        dst.write(head)
    return dict(video=frames, audio=aud, audio_channels=wav[1] if wav else 0,
                audio_samples=audio_bytes // wav[4] if wav else 0, declared_video=declared,
                declared_audio=sounds, complete_bytes=offset, missing_numbers=gaps, stop=reason)


def recover(path, output=None):
    with path.open('rb') as src:
        if not output:
            return scan(src)
        dst = output.open('xb')
        try:
            with dst:
                return scan(src, dst)
        except BaseException:
            output.unlink(missing_ok=True)
            raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('chunk', type=Path)
    parser.add_argument('--output', type=Path, help='New standalone MLV, never overwrites')
    args = parser.parse_args()
    print(json.dumps(recover(args.chunk, args.output), indent=2))
