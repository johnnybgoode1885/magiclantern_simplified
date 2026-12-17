#!/usr/bin/env python3
"""Read-only full-file verification of two video copies including split MLVs."""
import argparse
import hashlib
from pathlib import Path
import re
import struct


def parts(path):
    if path.suffix.upper() in ('.MOV','.MP4'):
        return [path]
    if path.suffix.upper() != '.MLV':
        raise ValueError('Supply the first .MLV or a MOV/MP4')
    siblings = sorted(p for p in path.parent.iterdir() if p.stem.casefold()==path.stem.casefold()
                      and re.fullmatch(r'\.m[0-9]{2}',p.suffix,re.I))
    result = [path] + sorted(siblings,key=lambda p:p.suffix.upper())
    for i,p in enumerate(result):
        if i and p.suffix.upper()!=f'.M{i-1:02}':
            raise ValueError(f'Split number mismatch at {p}')
        with p.open('rb') as fp:
            data = fp.read(28)
        tag,size,ident,number,total = struct.unpack('<4sI8xQHH',data)
        if i==0:
            guid = ident
        if (tag!=b'MLVI' or not ident or ident!=guid or size<28 or size>p.stat().st_size
                or number!=i or total!=len(result)):
            raise ValueError(f'Unconfirmed MLV split set at {p}')
    return result


def digest(path):
    before = path.stat()
    if not path.is_file() or not before.st_size:
        raise ValueError(f'Expected a nonempty regular file at {path}')
    h = hashlib.sha256()
    with path.open('rb') as fp:
        for block in iter(lambda:fp.read(1024*1024),b''):
            h.update(block)
    after = path.stat()
    if (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns)!=(
            after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns):
        raise ValueError(f'File changed during comparison at {path}')
    return before.st_size,h.hexdigest()


def verify(first,second,copies=False):
    if first.name.casefold()!=second.name.casefold():
        raise ValueError('Clip names differ')
    a,b = parts(first),parts(second)
    if len(a)!=len(b):
        raise ValueError('Different part counts')
    for left,right in zip(a,b):
        if left.samefile(right) or (not copies and left.stat().st_dev==right.stat().st_dev):
            raise ValueError('Need separate filesystems, or use --copies for offline files')
        result = digest(left)
        if result!=digest(right):
            raise ValueError(f'Content mismatch at {left.name}')
        print(left.name,*result)
    print('Matching bytes across',len(a),'part(s)')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('a',type=Path)
    p.add_argument('b',type=Path)
    p.add_argument('--copies',action='store_true',help='Permit distinct copies on one filesystem')
    args = p.parse_args()
    try:
        verify(args.a,args.b,args.copies)
    except (OSError,ValueError,struct.error) as exc:
        p.error(str(exc))
