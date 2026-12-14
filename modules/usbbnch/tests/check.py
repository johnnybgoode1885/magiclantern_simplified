from pathlib import Path
import runpy, subprocess, tempfile
root=Path(__file__).resolve().parents[3]
bench=runpy.run_path(str(root/'tools/5d4_usb_ram_bench.py'))
with tempfile.TemporaryDirectory() as d:
    exe=Path(d)/'check'
    subprocess.run(['cc','-Wall','-Werror',str(Path(__file__).with_suffix('.c')),'-o',exe],check=True)
    with subprocess.Popen([exe],stdout=subprocess.PIPE) as p:
        for m in (1,2,3):
            for s in range(5):
                page=0x424e7b00|(s<<4)|m
                data=p.stdout.read(1<<(18+2*m))
                bench['verify'](page,data,65536<<s)
        assert not p.stdout.read() and p.wait()==0
print('15 chunk and payload combinations verified')
