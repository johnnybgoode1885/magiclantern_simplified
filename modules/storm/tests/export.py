import sys, subprocess, struct
from pathlib import Path
from tempfile import TemporaryDirectory
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from unpack import convert,stream
with TemporaryDirectory() as d:
    root=Path(d)
    source=root/'test.BST'
    movie=root/'test.MLV'
    with source.open('xb') as f:
        subprocess.run(['build/test-host'],stdout=f,check=True)
    row=convert(source,movie)
    assert row['verified_frames']==6 and row['trigger_us']==160000 and row['trigger_index']==4
    with movie.open('rb') as f, source.open('rb') as raw:
        raw.seek(512)
        f.seek(348)
        for i in range(6):
            assert struct.unpack('<4sIQI',f.read(20))==(b'VIDF',stream.SIZE+32,40000*i,i)
            f.read(12)
            assert raw.read(stream.SIZE)==f.read(stream.SIZE)
    print('MLV payloads and timestamps match across timer wrap', row)
    with source.open('r+b') as f:
        f.truncate(source.stat().st_size-1)
    try:
        convert(source,root/'partial.MLV')
        raise AssertionError('accepted truncation')
    except ValueError:
        assert not (root/'partial.MLV').exists()
