"""Exercise the FAT export/sync path using only disposable local data."""
import fcntl
import importlib
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
disk = importlib.import_module("5d4_file_disk")


def reject(call):
    try:
        call()
    except (ValueError, BlockingIOError):
        return
    raise AssertionError("accepted an unsafe operation")


with tempfile.TemporaryDirectory() as d:
    root = Path(d)
    src, work = root / "Example", root / "pack"
    src.mkdir()
    (src / "Nested").mkdir()
    (src / "Nested" / "orig.raw").write_bytes(bytes(range(256)) * 5000)
    (src / "clip.bin").write_bytes(b"old")
    (src / "zero").touch()
    original = disk.tree(src)
    disk.export(src, work, 16)
    img = work / "camera.img"
    with img.open("rb") as fp:
        fcntl.flock(fp, fcntl.LOCK_EX)
        reject(lambda: disk.reconcile(src, work))
    (root / "one").write_bytes(b"new" * 4000)
    disk.cmd("mcopy", "-o", "-i", img, root / "one", "::/clip.bin")
    disk.cmd("mmove", "-i", img, "::/Nested/orig.raw", "::/New name.raw")
    disk.cmd("mrd", "-i", img, "::/Nested")
    disk.cmd("mdel", "-i", img, "::/zero")
    disk.cmd("mmd", "-i", img, "::/Dailies")
    disk.cmd("mcopy", "-i", img, root / "one", "::/Dailies/one.raw")
    plan = disk.reconcile(src, work)
    assert plan["replace"] == ["clip.bin"] and "zero" in plan["delete"]
    assert disk.tree(src) == original
    reject(lambda: disk.reconcile(src, work, True))
    (src / "conflict").touch()
    reject(lambda: disk.reconcile(src, work, True, True))
    (src / "conflict").unlink()
    assert disk.reconcile(src, work, True, True)["verified"]
    assert disk.tree(work / "original") == original
    assert (src / "New name.raw").read_bytes() == bytes(range(256)) * 5000
    reject(lambda: disk.reconcile(src, work, True, True))
    for bad in ("../escape", ".hidden", "x/y/..", "CON", "/abs", "a?b"):
        reject(lambda: disk.checked(bad))
print("FAT round-trip, CRC-independent SHA-256, conflict and deletion guards passed")
