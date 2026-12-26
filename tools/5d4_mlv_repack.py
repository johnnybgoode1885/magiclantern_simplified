#!/usr/bin/env python3
"""Losslessly repack a complete local 5D4 LJ92 MLV set into a new directory."""
import argparse
import json
import runpy
import subprocess
from pathlib import Path
from struct import pack_into, unpack_from

scan = runpy.run_path(str(Path(__file__).with_name('5d4_mlv_recover.py')))['scan']


def inspect(path):
    with path.open('rb') as stream:
        header = stream.read(52)
        if len(header) != 52 or header[:8] != b'MLVI4\0\0\0':
            raise ValueError(f'Bad MLVI in {path.name}')
        guid, index, count, flags, video, audio = unpack_from('<QHHIHH', header, 16)
        if not guid or not 1 <= count <= 100 or video != 33 or flags & 8:
            raise ValueError(f'Need a complete LJ92 recording in {path.name}')
        raw = stream.read(180)
        if len(raw) != 180 or raw[:4] != b'RAWI':
            raise ValueError('Expected 5D4 RAWI following MLVI')
        w, h = unpack_from('<HH', raw, 16)
        if not (0 < w <= 2248 and w % 2 == 0 and 0 < h <= 1265):
            raise ValueError('Unsupported raster')
        stream.seek(0)
        # Sound that did not fit any more can be alone in the last piece.
        info = scan(stream, audio_only=0 < index == count-1)
        if not info['video'] and not (audio and info['declared_audio']):
            raise ValueError(f'The camera cannot play {path.name}: no sound information')
        # The local writer may leave audioFrameCount at zero even with PCM.
        if (info['stop'] != 'eof' or info['video'] != info['declared_video']
                or info['declared_audio'] not in (0, info['audio'])):
            raise ValueError(f'Incomplete or inconsistent chunk {path.name}')
        identity = guid, count, audio, header[44:52], raw[16:], info["audio_channels"]
        return identity, index, w, h, info


def transcode(src, writer, encoder, w, h):
    with src.open('rb') as reader:
        writer.write(reader.read(52))
        while header := reader.read(8):
            if len(header) != 8:
                raise ValueError('Short header')
            tag, length = unpack_from('<4sI', header)
            if not 16 <= length <= 16*1024*1024:
                raise ValueError('Invalid block length')
            block = header + reader.read(length-8)
            if len(block) != length:
                raise ValueError('Short block')
            if tag != b'VIDF':
                writer.write(block)
                continue
            start = 32 + unpack_from('<I', block, 28)[0]
            if start >= length:
                raise ValueError('Invalid frame padding')
            payload = subprocess.check_output([encoder, str(w), str(h)],
                                              input=block[start:], timeout=60)
            if not payload or len(payload) > length-start:
                raise ValueError('Invalid encoder result')
            # Preserve the recorder frameSpace and all existing metadata.
            pad = (length-start-len(payload)) % 4
            prefix = bytearray(block[:start])
            pack_into('<I', prefix, 4, start+len(payload)+pad)
            writer.write(prefix)
            writer.write(payload)
            writer.write(bytes(pad))


def repack(movie, output, encoder):
    if movie.suffix.upper() != '.MLV':
        raise ValueError('Start with the .MLV file')
    key, index, w, h, first = inspect(movie)
    if index != 0:
        raise ValueError('Expected first chunk')
    parts = [(movie, first)]
    for i in range(1, key[1]):
        part = movie.with_suffix(f'.M{i-1:02d}')
        k, n, _, _, info = inspect(part)
        if k != key or n != i:
            raise ValueError(f'Inconsistent split {part.name}')
        parts.append((part, info))
    # An interrupted recording still has the first count in its header.
    extra = [p.name for i in range(key[1] - 1, 99) if (p := movie.with_suffix(f'.M{i:02d}')).exists()]
    if extra:
        raise ValueError(f'{movie.name} declares {key[1]} piece(s), but there is also {", ".join(extra)}. '
                         'The recording was interrupted: use 5d4_mlv_recover.py on each piece')
    output.mkdir()
    made = []
    try:
        for i, (part, info) in enumerate(parts):
            dst = output / part.name
            # Track only files successfully created by this invocation.
            with dst.open('xb') as writer:
                made.append(dst)
                transcode(part, writer, encoder, w, h)
            k, n, _, _, after = inspect(dst)
            if (k != key or i != n or any(info[f] != after[f] for f in
                    ('video', 'audio', 'missing_numbers'))):
                raise ValueError(f'Postflight mismatch in {dst.name}')
        return dict(chunks=len(parts), frames=sum(x['video'] for _, x in parts),
                    pcm_blocks=sum(x['audio'] for _, x in parts),
                    original_bytes=sum(x['complete_bytes'] for _, x in parts),
                    packed_bytes=sum(p.stat().st_size for p in made))
    except BaseException:
        for path in made:
            path.unlink(missing_ok=True)
        output.rmdir()
        raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('movie', type=Path)
    parser.add_argument('output', type=Path, help='New directory, must not exist')
    parser.add_argument('--encoder', required=True, type=Path, help='Built 5d4_lj_repack executable')
    args = parser.parse_args()
    print(json.dumps(repack(args.movie, args.output, args.encoder.resolve()), indent=2))
