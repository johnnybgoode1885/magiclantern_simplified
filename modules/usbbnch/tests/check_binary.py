from pathlib import Path
import runpy, subprocess, tempfile
here = Path(__file__).resolve().parent
Receiver = runpy.run_path(str(here.parents[2]/'tools/5d4_binary_check.py'))['Receiver']
with tempfile.TemporaryDirectory() as d:
    exe = Path(d)/'source'
    subprocess.run(['cc','-Wall','-Werror',str(here/'binary_source.c'),'-o',exe],check=True)
    stream = subprocess.check_output([exe])
for step in (1021,65536,1048576):
    r = Receiver()
    for i in range(0,len(stream),step):
        r.feed(stream[i:i+step])
    assert r.finish() == (16, 94*65536)
for pos in (0,4,11,12,16,65553,-16,-4):
    bad = bytearray(stream)
    bad[pos] ^= 1
    try:
        r = Receiver()
        r.feed(bad)
        r.finish()
    except ValueError:
        continue
    raise AssertionError(pos)
for bad in (stream[:-1],stream+b'x',stream[:65552]+stream):
    try:
        r = Receiver()
        r.feed(bad)
        r.finish()
    except ValueError:
        continue
    raise AssertionError('bad framing')
print('binary stream passed split/coalesced reads and 11 fault cases')
