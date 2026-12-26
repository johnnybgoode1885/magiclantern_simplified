"""Run the offline combined USB suite. Guest tests never attach host devices."""
import argparse
import os
from pathlib import Path
import resource
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
tests = Path("modules/usbplus/tests")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--reference", type=Path, help="external fixture archive")
parser.add_argument("--guests", action="store_true", help="boot isolated Linux kernels under QEMU")
args = parser.parse_args()
ref = args.reference.resolve() if args.reference else None
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
os.chdir(root)


def run(*cmd):
    print("+", *cmd, flush=True)
    subprocess.run(cmd, check=True)


def test(name, *options):
    run(sys.executable, "-B", tests / (name + ".py"), *options)


test("stack")
test("restart")
run("make", "-C", "modules/usbplus")
run("make", "-C", "modules/usbplus/recorder")
imports = set(Path("modules/usbplus/build/rawusb.dep").read_text().split())
exports = {s.split()[1] for s in Path("platform/5D4.133/build/5D4_133.sym").read_text().splitlines() if len(s.split()) >= 2}
if imports - exports:
    sys.exit(f"missing 5D4 symbols {sorted(imports - exports)}")
print(len(imports), "resolved imports")
with tempfile.TemporaryDirectory() as tmp:
    pair = Path(tmp) / "paired.o"
    run("arm-none-eabi-ld", "-r", "modules/usbplus/recorder/build/mlv_lite.mo",
        "modules/usbplus/build/rawusb.mo", "-o", pair)
    # The loader sets a missing weak import to zero, so only "U" names are required.
    undefined = subprocess.check_output(["arm-none-eabi-nm", "-u", pair], text=True).splitlines()
    required = {line.split()[1] for line in undefined if line.split()[0] == "U"}
    if required - exports:
        sys.exit(f"missing paired symbols {sorted(required - exports)}")
    print(len(required), "resolved paired imports")
    for name in ("check", "ui", "recovery", "native", "mirror_lifetime", "disk_owner", "sd", "camera_fs"):
        binary = Path(tmp) / name
        libs = ["-lusb-1.0"] if name == "native" else ["-no-pie"] if name=="disk_owner" else []
        run("cc", "-O2", "-Wall", "-Wextra", "-Werror", tests / (name + ".c"), "-o", binary, *libs)
        run(binary)
run(sys.executable, "-B", "modules/rawusb/tests/test_ram.py")
with tempfile.TemporaryDirectory() as tmp:
    run("cc", "-O2", "-Wall", "-Wextra", "-Werror", "modules/rawusb/tests/crc.c", "-o", Path(tmp) / "crc")
    run(Path(tmp) / "crc")
test("bridge")
test("mirror", *(["--archive", ref / "reference.MLV"] if ref else []))
test("file_disk")
test("stream_ingest")
trace = ref / "usb-logs/raw-fhd-srm-first-run" if ref else None
test("stream", *(["--trace", trace / "FHDPOLL.CSV"] if ref else []))
ram = ["--ram4", ref / "LOGS/RAM4.BIN"] if ref else []
test("webcam", "--qemu", *ram)
if ref:
    test("stream_replay", trace / "stream.MLV")
    run(sys.executable, "tools/5d4_volume_audit.py", ref / "LOGS")
run("sh", "modules/usbstor/tests/run.sh", *(["--guest-fuse"] if args.guests else []))
if args.guests:
    run(sys.executable, "modules/usbstor/tests/qemu_disk.py", "--gadget")
    run(sys.executable, "modules/usbstor/tests/qemu_disk.py", "--camera")
    test("ptp_qemu")
    test("webcam_qemu", *ram)
print("PASS offline USB suite")
