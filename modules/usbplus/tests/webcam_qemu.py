"""Test a separate Linux SBC's USB webcam port inside isolated x86 QEMU.

Needs a readable kernel with matching build headers and modules, Python,
FFmpeg, static glibc, cpio and qemu-system-x86_64. No privileges required.
"""
import argparse
import lzma
from pathlib import Path
import platform
import resource
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[2] / "tools"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release", default=platform.release())
    parser.add_argument("--ram4", type=Path,
                        help="replay one real saved preview through the ARM handler and UVC")
    args = parser.parse_args()
    kdir = Path("/lib/modules") / args.release
    kernel = kdir / "vmlinuz"
    if not kernel.exists():
        kernel = Path("/boot") / ("vmlinuz-" + args.release)
    with tempfile.TemporaryDirectory(prefix="ml-uvc-") as work:
        build = Path(work, "build")
        build.mkdir()
        for part in ["ml5d4uvc.c", "Makefile"]:
            shutil.copyfile(TOOLS / "5d4_webcam_uvc" / part, build / part)
        subprocess.run(["make", "-C", kdir / "build", f"M={build}", "modules"], check=True)
        d = Path(work, "guest")
        for directory in ["sys", "dev"]:
            (d / directory).mkdir(parents=True)
        (d / "webcam-guest-only").touch()
        shutil.copyfile(build / "ml5d4uvc.ko", d / "ml5d4uvc.ko")
        subprocess.run(["cc", "-std=gnu11", "-O2", "-static", "-Wall", "-Wextra", "-Werror",
                        HERE / "webcam_guest.c", "-o", d / "init"], check=True)
        with (d / "bars").open("wb") as out:
            subprocess.run([sys.executable, TOOLS / "5d4_webcam.py", "--test-pattern", "--size",
                            "640x360", "--frames", "5", "--stdout-yuyv"], stdout=out, check=True)
        if args.ram4:
            import webcam as replay
            from types import SimpleNamespace
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            cmd = replay.build(Path(work), True)
            wire = subprocess.check_output(cmd, input=replay.saved(args.ram4), timeout=10)
            preview = replay.webcam.read_preview(replay.session(wire[:-32], wire[-32:]))
            settings = SimpleNamespace(size="640x360", fps=25, device=None, file=None)
            conversion = replay.webcam.ffmpeg_args(settings, preview.height)
            image = subprocess.check_output(conversion, input=preview.data, timeout=10)
            assert len(image) == 640 * 360 * 2
            with (d / "bars").open("r+b") as out:
                out.write(image)
            print("First frame uses ARM handler with saved RAM4 preview", flush=True)
        loaded = set()
        for module in ("dummy_hcd", "libcomposite", "uvcvideo"):
            lines = subprocess.check_output(["modprobe", "-S", args.release, "--show-depends", module],
                                            text=True)
            for line in lines.splitlines():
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
        archive = Path(work, "initramfs")
        paths = "\n".join(p.name for p in d.iterdir()) + "\n"
        with archive.open("wb") as fd:
            subprocess.run(["cpio", "-o", "-H", "newc", "--owner=0:0"], input=paths.encode(),
                           stdout=fd, cwd=d, check=True)
        cmd = ["qemu-system-x86_64", "-nodefaults", "-no-reboot", "-accel", "tcg", "-cpu", "max",
               "-display", "none", "-serial", "stdio", "-m", "512M", "-nic", "none",
               "-kernel", kernel, "-initrd", archive,
               "-append", "console=ttyS0 loglevel=7 panic=-1 rdinit=/init"]
        result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=80)
        print(result.stdout.decode(errors="replace"))
        if result.returncode or b"USB WEBCAM TEST PASSED" not in result.stdout or b"WARNING:" in result.stdout:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
