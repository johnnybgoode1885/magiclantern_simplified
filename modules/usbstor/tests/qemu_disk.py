"""Boot a stock Linux kernel with a disposable FAT image and no host devices."""
import lzma
import os
import re
import shutil
import sysconfig
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[3]
tests = Path(__file__).resolve().parent
kernels = [p for p in Path("/lib/modules").glob("*/vmlinuz") if p.is_file()]
direct = "--camera" in sys.argv
gadget = "--gadget" in sys.argv
with_fuse = "--guest-fuse" in sys.argv
kernel = max(kernels, key=lambda p: p.stat().st_mtime)
release = kernel.parent.name
cc = ["cc", "-std=gnu11", "-O2", "-static", "-Wall", "-Wextra", "-Werror"]


def run(*args):
    subprocess.run(list(map(str, args)), check=True)


def add_python_runtime(d):
    # Copy runtime files only to a temporary initramfs. Guest has no shared folders.
    for name in ("camera", "proc", "lib64", "usr/bin", "etc", "tmp"):
        (d / name).mkdir(parents=True)
    (d / "etc/passwd").write_text("root:x:0:0::/:/bin/sh\ncamera:x:1000:1000::/:/bin/sh\n")
    (d / "etc/group").write_text("root:x:0:\ncamera:x:1000:\n")
    (d / "etc/mtab").symlink_to("/proc/mounts")
    (d / "bin").symlink_to("/usr/bin")
    for h in ("dryos.h", "ptp.h", "fio-ml.h", "mem.h"):
        (d / h).touch()
    run("cc", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared", "-O2", "-I", d,
        tests / "card_mock.c", "-o", d / "mock.so")
    if direct:
        run(*cc, root / "tools/5d4_attach.c", "-o", d / "attach")
        shutil.copy(root / "tools/5d4_camera_disk.py", d / "relay.py")
        shutil.copy(tests / "guest_disk.py", d)
        import usb
        (d / "ptp-test-guest").touch()
        shutil.copy(root / "modules/usbplus/tests/ptp_guest.py", d)
        for source in ("5d4_raw_usb.py", "5d4_control.py", "5d4_stream.py", "5d4_webcam.py", "usb5d4_ptp.py"):
            shutil.copy(root / "tools" / source, d)
        shutil.copytree(Path(usb.__file__).parent, d / "usb", ignore=shutil.ignore_patterns("__pycache__"))
        shutil.copy("/lib64/libusb-1.0.so.0", d / "lib64/libusb-1.0.so.0")
    else:
        shutil.copy(tests / "guest_fuse.py", d)
        for source in ("5d4_devices.py", "5d4_control.py", "5d4_raw_usb.py"):
            shutil.copy(root / "tools" / source, d)
        (d / "mock-ram").write_bytes(bytes(range(256))*32)
    shutil.copy(tests / "mock_ptp.py", d)
    if not direct:
        shutil.copy(root / "tools/5d4_storage.py", d / "storage.py")
        fusepy = os.environ.get("FUSE_PY")
        if not fusepy:
            fusepy = next((root.parent / "5d4_133/.venv-usb/lib").glob("python*/site-packages/fuse.py"), None)
        if not fusepy:
            import fuse
            fusepy = fuse.__file__
        shutil.copy(fusepy, d / "fuse.py")
    stdlib = Path(sysconfig.get_path("stdlib"))
    shutil.copytree(stdlib, d / stdlib.relative_to("/"), ignore=shutil.ignore_patterns(
        "site-packages", "__pycache__", "tests", "test", "idlelib", "tkinter"))
    libs = {d / "lib64/libusb-1.0.so.0"} if direct else set()
    def copy_binary(binary, target):
        shutil.copyfile(binary, d / target)
        (d / target).chmod(0o755)
        libs.add(Path(binary))
    copy_binary(sys.executable, "usr/bin/python3")
    if not direct:
        copy_binary(shutil.which("fusermount"), "usr/bin/fusermount")
        copy_binary("/lib64/libfuse.so.2", "lib64/libfuse.so.2")
    libs.update((stdlib / "lib-dynload").glob("*.so"))
    deps = subprocess.check_output(["ldd", *sorted(libs)], text=True)
    for dep in set(re.findall(r"(/[^\s]+) \(0x", deps)):
        out = d / dep[1:]
        out.parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(dep, out)
        out.chmod(0o755)


with tempfile.TemporaryDirectory(prefix="ml-usbdisk-") as out:
    d = Path(out)
    for name in ["dev", "mnt", "sys"]:
        (d / name).mkdir()
    (d / "guest-only-5d4").touch()
    if "--camera-rw" in sys.argv:
        if "--native" not in sys.argv or any(x in sys.argv for x in ("--ramdisk","--dual","--ram-write","--camera-fs")):
            raise ValueError("Camera RW needs one native volume")
        cc.append("-DUSB_TEST_EX")
    if "--camera-fs" in sys.argv:
        if "--native" not in sys.argv or any(x in sys.argv for x in ("--ramdisk","--dual","--ram-write")):
            raise ValueError("Camera FS needs a single native test volume")
        cc.append("-DUSB_TEST_CFS")
    if "--ram-write" in sys.argv:
        if "--native" not in sys.argv or "--ramdisk" in sys.argv or "--dual" in sys.argv:
            raise ValueError("RAM write test requires native and one disposable volume")
        cc.append("-DUSB_TEST_RAM_WRITE")
    if "--dual" in sys.argv:
        if gadget or with_fuse or direct or "--ramdisk" in sys.argv:
            raise ValueError("dual test requires two isolated images")
        (d / "second").mkdir()
        run("mkfs.fat", "-C", "-n", "MLSECOND", d / "second.img", 8192)
        cc.append("-DUSB_TEST_DUAL")
    if "--ramdisk" in sys.argv:
        if "--native" not in sys.argv:
            raise ValueError("--ramdisk requires --native and ROM")
        cc.append("-DUSB_TEST_RAMDISK")
    if "--native" in sys.argv:
        if gadget or with_fuse or direct:
            raise ValueError("native test requires the isolated local image")
        rom = Path(sys.argv[sys.argv.index("--native")+1]).resolve()
        run(*cc, tests / "native.c", "-o", d / "validate")
        run(d / "validate", rom)
        with rom.open("rb") as f:
            f.seek(0xf43b80)
            template = f.read(57)
        (d / "template.h").write_text("static const unsigned char ptp_template[] = {" +
                                      ",".join(map(str, template)) + "};")
        cc.extend(["-DUSB_TEST_SS", "-I", d])
    run(*cc, tests / "guest.c", "-o", d / "init")
    run(*cc, root / "tools/5d4_usbdisk.c", tests.parent / "msc/bot.c", "-o", d / "disk")
    run("mkfs.fat", "-C", "-n", "MLUSBTEST", d / "media.img", 16400)
    loaded = set()
    modules = ["vhci_hcd", "usb-storage", "sd_mod", "vfat", "nls_cp437", "nls_iso8859-1"]
    if "--camera-rw" in sys.argv:
        modules.extend(["exfat","nls_utf8"])
        (d/"lib64").mkdir()
        shutil.copy(shutil.which("fsck.exfat"),d/"fsck.exfat")
        for lib in ("libc.so.6","ld-linux-x86-64.so.2"):
            shutil.copy(Path("/lib64")/lib,d/"lib64"/lib)
        run("truncate","-s","64M",d/"media.img")
        run("mkfs.exfat","-L","EOS_DIGITAL","-c",os.getenv("TEST_CLUSTER","128K"),d/"media.img")
    if gadget:
        if with_fuse:
            raise ValueError("use a local snapshot for gadget tests")
        modules[0:1] = ["dummy_hcd", "libcomposite", "usb_f_mass_storage"]
        (d / "proc").mkdir()
        run(*cc, root / "tools/5d4_disk_gadget.c", "-o", d / "gadget")
    if direct:
        add_python_runtime(d)
    if with_fuse:
        modules.append("fuse")
        add_python_runtime(d)
    for module in modules:
        deps = subprocess.check_output(["modprobe", "-S", release, "--show-depends", module],
                                       text=True)
        for line in deps.splitlines():
            if not line.startswith("insmod "):
                continue
            path = Path(line.split()[1])
            if path in loaded:
                continue
            data = path.read_bytes()
            if path.suffix == ".xz":
                data = lzma.decompress(data)
            if path.suffix == ".zst":
                data = subprocess.check_output(["zstd", "-dc", path])
            (d / f"{len(loaded)}.ko").write_bytes(data)
            loaded.add(path)
    archive = d / "initramfs"
    paths = "\n".join(str(p.relative_to(d)) for p in sorted(d.rglob("*"))) + "\n"
    with archive.open("wb") as fd:
        subprocess.run(["cpio", "-o", "-H", "newc", "--owner=0:0"], input=paths.encode(),
                       stdout=fd, cwd=d, check=True)
    cmd = ["qemu-system-x86_64", "-nodefaults", "-no-reboot", "-accel", "tcg", "-cpu", "max",
           "-display", "none", "-serial", "stdio", "-m", "768M", "-nic", "none",
           "-kernel", kernel, "-initrd", archive,
           "-append", "console=ttyS0 loglevel=6 panic=-1 rdinit=/init"]
    print(f"QEMU kernel {kernel}", flush=True)
    try:
        result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240 if direct else 120)
    except subprocess.TimeoutExpired as exc:
        print(exc.output.decode(errors="replace"))
        raise
    print(result.stdout.decode(errors="replace"))
    if direct and result.stdout.count(b"CAMERA BOT PASSED") != 4:
        raise SystemExit(1)
    if ("--camera-fs" in sys.argv or "--camera-rw" in sys.argv) and b"I/O error" in result.stdout:
        raise SystemExit("Camera FS kernel I/O error")
    if result.returncode or b"USB DISK TEST PASSED" not in result.stdout:
        raise SystemExit(1)
