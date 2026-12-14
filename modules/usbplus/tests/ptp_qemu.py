"""Boot an isolated stock Linux guest to test PyUSB and native video transport.

Needs a readable local Linux kernel and matching vhci_hcd modules, PyUSB,
libusb, a C compiler with static libc, cpio and qemu-system-x86_64.
No host USB devices, network adapters, disks or host shares are attached.
"""
import argparse
import lzma
from pathlib import Path
import re
import shutil
import subprocess
import sys
import sysconfig
import tempfile

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[2] / "tools"


def runtime(d):
    import usb
    for name in ("dev", "proc", "sys", "tmp", "usr/bin", "lib64", "build", "etc"):
        (d / name).mkdir(parents=True)
    (d / "ptp-test-guest").touch()
    shutil.copy(HERE / "ptp_guest.py", d)
    for source in ("5d4_stream.py", "5d4_lj_mirror.py", "5d4_stream_ingest.py", "5d4_webcam.py", "usb5d4_ptp.py", "usb5d4_native.py"):
        shutil.copy(TOOLS / source, d)
    cc = ["cc", "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror"]
    subprocess.run([*cc, "-static", HERE / "ptp_init.c", "-o", d / "init"], check=True)
    library = d / "build/libusb5d4.so"
    subprocess.run([*cc, "-shared", "-fPIC", TOOLS / "usb5d4_native.c", "-o", library,
                    "-lusb-1.0"], check=True)
    shutil.copyfile(sys.executable, d / "usr/bin/python3")
    (d / "usr/bin/python3").chmod(0o755)
    shutil.copytree(Path(usb.__file__).parent, d / "usb", ignore=shutil.ignore_patterns("__pycache__"))
    stdlib = Path(sysconfig.get_path("stdlib"))
    shutil.copytree(stdlib, d / stdlib.relative_to("/"), ignore=shutil.ignore_patterns(
        "site-packages", "__pycache__", "test", "tests", "idlelib", "tkinter"))
    libs = [sys.executable, library, *(stdlib / "lib-dynload").glob("*.so")]
    deps = subprocess.check_output(["ldd", *libs], text=True)
    for path in set(re.findall(r"(/[^\s]+) \(0x", deps)):
        out = d / path[1:]
        out.parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(path, out)
        out.chmod(0o755)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--kernel", type=Path, help="/lib/modules/RELEASE/vmlinuz")
    kernel = ap.parse_args().kernel
    if not kernel:
        kernel = max(Path("/lib/modules").glob("*/vmlinuz"), key=lambda p: p.stat().st_mtime)
    with tempfile.TemporaryDirectory(prefix="5d4-ptp-") as tmp:
        d = Path(tmp, "guest")
        runtime(d)
        deps = subprocess.check_output(["modprobe", "-S", kernel.parent.name, "--show-depends",
                                        "vhci_hcd"], text=True)
        modules = [Path(s.split()[1]) for s in deps.splitlines() if s.startswith("insmod ")]
        for i, module in enumerate(modules):
            data = module.read_bytes()
            if module.suffix == ".xz":
                data = lzma.decompress(data)
            if module.suffix == ".zst":
                data = subprocess.check_output(["zstd", "-dc", module])
            (d / f"{i}.ko").write_bytes(data)
        archive = Path(tmp, "initramfs")
        paths = "\n".join(str(p.relative_to(d)) for p in sorted(d.rglob("*"))) + "\n"
        with archive.open("wb") as out:
            subprocess.run(["cpio", "-o", "-H", "newc", "--owner=0:0"], cwd=d,
                           input=paths.encode(), stdout=out, check=True)
        command = ["qemu-system-x86_64", "-nodefaults", "-no-reboot", "-accel", "tcg",
                   "-cpu", "max", "-display", "none", "-serial", "stdio", "-m", "768M",
                   "-nic", "none", "-kernel", kernel, "-initrd", archive, "-append",
                   "console=ttyS0 loglevel=6 panic=-1 rdinit=/init"]
        print(f"QEMU Linux PTP test with {kernel}", flush=True)
        try:
            result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    timeout=120)
        except subprocess.TimeoutExpired as error:
            print(error.output.decode(errors="replace"))
            raise
        print(result.stdout.decode(errors="replace"))
        if result.returncode or b"USB PTP GUEST PASSED" not in result.stdout or b"WARNING:" in result.stdout:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
