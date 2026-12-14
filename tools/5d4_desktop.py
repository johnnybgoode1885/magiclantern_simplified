"""Build a standalone Python archive for a Linux desktop with FUSE 2."""
from pathlib import Path
import tempfile
import zipfile
import fuse
import usb

MAIN = '''
from pathlib import Path
import sys
import os
import importlib
s = importlib.import_module("5d4_storage")
mount = Path.home() / "5D4"
if sys.argv[1:] == ["--check"]:
    import usb.backend.libusb1
    importlib.import_module("5d4_devices")
    if usb.backend.libusb1.get_backend() is None:
        sys.exit("libusb-1.0 unavailable")
    print("Desktop helper imports, libusb and FUSE OK")
    sys.exit(0)
if not sys.argv[1:]:
    if os.path.ismount(mount):
        sys.exit("Already mounted at " + str(mount))
    print("Keep this terminal open. Press Ctrl+C here to unmount after closing files.", flush=True)
    sys.argv += ["--browse", "--devices"]
if "--mount" not in sys.argv:
    sys.argv += ["--mount", str(mount)]
try:
    s.main()
except KeyboardInterrupt:
    pass
except Exception as e:
    sys.exit(str(e))
'''

base = Path(__file__).resolve().parent
folder = Path(tempfile.mkdtemp(prefix="5d4-",dir="/tmp"))
out = folder / "files.pyz"
with zipfile.ZipFile(out,'x',zipfile.ZIP_DEFLATED) as z:
    z.writestr("__main__.py",MAIN)
    for name in ["5d4_storage.py","5d4_control.py","5d4_devices.py","5d4_raw_usb.py"]:
        z.write(base/name,name)
    z.write(fuse.__file__,"fuse.py")
    package=Path(usb.__file__).parent
    for path in package.rglob("*.py"):
        z.write(path,path.relative_to(package.parent))
out.chmod(0o644)
folder.chmod(0o755)
print(out)
