"""Host-only two-lane MLV storage experiment. No device I/O.

Preserve the exact sequence including metadata, PCM, split-local headers and
alignment. The temporary files are fragments, never standalone camera clips.
"""
import hashlib
import os
from concurrent.futures import ThreadPoolExecutor
from collections import deque
from pathlib import Path
from tempfile import TemporaryDirectory
from time import monotonic_ns
from zlib import crc32
import rawbench as rb


def check(condition, message):
    if not condition:
        raise ValueError(message)


def plan(movie, schedule):
    """Attach each interleaved non-video interval to the preceding VIDF."""
    offsets = [row[3] for row in rb.blocks(movie,offsets=True)]
    check(len(offsets)==len(schedule)>0, 'stripe map must cover every VIDF')
    offsets[0]=0
    offsets.append(movie.stat().st_size)
    sizes=[0,0]
    parts=[]
    for i,lane in enumerate(schedule):
        size=offsets[i+1]-offsets[i]
        check(lane in (0,1) and size>0,'invalid stripe')
        if parts and parts[-1][0]==lane:
            parts[-1][2]+=size
        else:
            parts.append([lane,sizes[lane],size])
        sizes[lane]+=size
    return sizes,parts


def verify(paths, manifest, expected):
    digest=hashlib.sha256()
    with paths[0].open('rb') as a, paths[1].open('rb') as b:
        for lane,offset,n,crc in manifest:
            stream=(a,b)[lane]
            check(stream.tell()==offset, 'invalid fragment order')
            data=stream.read(n)
            check(len(data)==n and crc32(data)==crc, 'short or corrupt stripe')
            digest.update(data)
        check(not a.read(1) and not b.read(1), 'unexpected trailing data')
    check(digest.hexdigest()==expected,'reassembled digest mismatch')


def experiment(movie, schedule, preallocate=False, corrupt=False):
    sizes,parts=plan(movie,schedule)
    check(all(sizes),'both simulated cards must receive data')
    manifest=[]
    source=hashlib.sha256()
    start=monotonic_ns()
    with TemporaryDirectory() as tmp:
        paths=[Path(tmp)/name for name in ('first','second')]
        with paths[0].open('xb') as a, paths[1].open('xb') as b, movie.open('rb') as src:
            streams=(a,b)
            if preallocate:
                check(hasattr(os,"posix_fallocate"), "preallocation needs posix_fallocate")
                for stream,n in zip(streams,sizes):
                    os.posix_fallocate(stream.fileno(),0,n)
            allocated=monotonic_ns()
            # Single owner per mock card. Bound in-flight memory even if one stalls.
            def write(stream,data):
                check(stream.write(data)==len(data),'short write')
            with ThreadPoolExecutor(1) as first, ThreadPoolExecutor(1) as second:
                jobs=deque()
                for lane,offset,left in parts:
                    while left:
                        if len(jobs)>=4:
                            jobs.popleft().result()
                        n=min(left,4<<20)
                        data=src.read(n)
                        check(len(data)==n,'short source read')
                        source.update(data)
                        manifest.append((lane,offset,n,crc32(data)))
                        jobs.append((first,second)[lane].submit(write,streams[lane],data))
                        left-=n
                        offset+=n
                while jobs:
                    jobs.popleft().result()
            check(not src.read(1),'source grew')
            for stream in streams:
                stream.flush()
                os.fsync(stream.fileno())
        end=monotonic_ns()
        if corrupt:
            with paths[1].open('r+b') as f:
                first_byte=f.read(1)[0]
                f.seek(0)
                f.write(bytes([first_byte^1]))
        verify(paths,manifest,source.hexdigest())
    return dict(lane_bytes=sizes,sha256=source.hexdigest(),fragments=len(manifest),
                host_setup_us=(allocated-start)//1000,host_copy_us=(end-allocated)//1000)
