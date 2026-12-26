"""Exercise actual ML card handler and Linux FUSE callbacks with disposable media."""
import ctypes as c
import errno
from pathlib import Path
import os
import runpy
import subprocess
import sys
import tempfile
from types import ModuleType
from unittest.mock import patch
from mock_ptp import Camera, Transfer

tests = Path(__file__).resolve().parent
fuse = ModuleType("fuse")
fuse.Operations, fuse.FUSE, fuse.FuseOSError = object, object, OSError
with patch.dict(sys.modules, {"usb": ModuleType("usb"), "usb.core": ModuleType("usb.core"),
                              "usb.util": ModuleType("usb.util"), "fuse": fuse}):
    fetch = runpy.run_path(str(tests.parents[2] / "tools/5d4_ptp_fetch.py"))
    host = runpy.run_path(str(tests.parents[2] / "tools/5d4_storage.py"))


def fails(code, f, *args):
    try:
        f(*args)
    except OSError as ex:
        assert ex.args[0] == code, (ex, code)
        return
    raise AssertionError(f"expected errno {code} from {f}")


def exercise():
    for drive in ("A:", "B:"):
        Path(drive).mkdir()
    for i in range(600):
        (Path("A:") / f"IMG{i:04d}.CR2").touch()
    ptp = Camera(media)
    media.options(1, 0, 0)
    assert host["module_version"](ptp) == 2 and ptp.last_params[2] == 1
    fs = host["CameraFS"](host["ModuleBackend"](ptp, True, True))
    assert fs.writable and fs.backend.step == 1 << 20
    assert fs.readdir("/", None) == [".", "..", "A", "B"]
    files = fs.readdir("/A", None)
    assert len(files) == 602 and len(set(files)) == 602
    assert 0x20000100 in ptp.calls and 0x20000200 in ptp.calls
    assert ptp.call(0xa1ea, 5)[0] != 0x2001  # nested lease
    path = "/B/TAKES/CLIP..01.RAW"
    fs.mkdir("/B/TAKES", 0o700)
    fs.create(path, 0o600)
    data = bytearray(bytes(range(251)) * 4300)
    assert fs.write(path, bytes(data), 0, None) == len(data)
    assert fs.read(path, len(data), 0, None) == data
    data[65534:65538] = b"TEST"
    fs.write(path, b"TEST", 65534, None)
    assert fs.read(path, 4, 65534, None) == b"TEST"
    media.options(1, 0, 1)
    fails(errno.EIO, fs.write, path, b"lost", 0, None)
    media.options(1, 0, 0)
    fails(errno.EEXIST, fs.create, path, 0o600)
    assert ptp.call(0xa1ea, 0x12)[0] == 0x2002  # camera also guards existing targets
    assert fs.read(path, len(data), 0, None) == data
    fails(errno.EFBIG, fs.write, path, b"boom", 0xffffffff, None)
    fails(errno.EXDEV, fs.rename, path, "/A/TEMP")
    fails(errno.EPERM, fs.unlink, "/A")
    for invalid in ("../bad", "./bad", "bad:/evil", "bad*", "bad ", "bad.", "bad//file"):
        fails(errno.EINVAL, fs.unlink, "/A/" + invalid)
    for invalid in (b"X:/evil", b"A:/../evil", b"A://evil", b"A:/B:/evil", b"A:/./evil", b"A:/evil. "):
        assert ptp.call(0xa1ea, 1, upload=b"B:/TAKES/CLIP..01.RAW")[0] == 0x2001
        assert ptp.call(0xa1ea, 1, upload=invalid)[0] == 0x2002
        assert ptp.call(0xa1ea, 0x13)[0] == 0x2002
    assert fs.read(path, len(data), 0, None) == data
    for fault in (2, 3):  # short writes and same-length corruption
        media.options(1, 0, fault)
        fails(errno.EIO, fs.rename, path, "/B/TAKES/BAD.RAW")
        assert fs.read(path, len(data), 0, None) == data
        fs.unlink("/B/TAKES/BAD.RAW")
    media.options(1, 0, 0)
    fs.rename(path, "/B/TAKES/NEW.RAW")
    path = "/B/TAKES/NEW.RAW"
    assert fs.getattr(path)["st_size"] == len(data)
    # A size that cannot be read is an error, not an empty file.
    Path("B:/TAKES/NOSIZE.MOV").write_bytes(b"data")
    fs.readdir("/B/TAKES", None)
    fails(errno.ENOENT, fs.getattr, "/B/TAKES/NOSIZE.MOV")
    Path("B:/TAKES/NOSIZE.MOV").unlink()
    # Past 4 GB (sparse file).
    with open("B:/TAKES/BIG.MOV", "wb") as f:
        f.seek((5 << 30) + 100)
        f.write(b"end")
    big = "/B/TAKES/BIG.MOV"
    fs.readdir("/B/TAKES", None)
    assert fs.getattr(big)["st_size"] == (5 << 30) + 103
    assert fs.read(big, 50, (5 << 30) + 100, None) == b"end"
    fs.backend.cache.clear()
    assert fs.getattr(big)["st_size"] == (5 << 30) + 103
    assert fs.getattr(big)["st_mtime"] == fs.getattr(big)["st_mtime"] == fs.mounted
    Path("B:/TAKES/BIG.MOV").unlink()
    fails(errno.EIO, fs.rmdir, "/B/TAKES")
    fails(errno.EIO, fs.rmdir, path)
    fs.truncate(path, 0)
    assert fs.getattr(path)["st_size"] == 0
    fs.unlink(path)
    fs.rmdir("/B/TAKES")
    assert fs.readdir("/B", None) == [".", ".."]
    fs.destroy("/")
    fs.backend.close()
    assert ptp.calls.count(6) == 1 and ptp.closed

    sequential_reads()
    disk_faults()
    camera = Camera(media)
    media.options(0, 1, 0)
    backend = host["ModuleBackend"](camera, True, True)
    assert not backend.writable and backend.step == 65536
    fails(errno.EROFS, backend.create, ["A", "new"])
    assert camera.call(0xa1ea, 0x11, upload=b"\0"*8)[0] == 0x2002
    camera.disconnected = True
    fails(errno.EIO, backend.readdir, ["A"])
    fails(errno.ENODEV, backend.readdir, ["A"])
    backend.close()
    assert camera.abandoned and 6 not in camera.calls
    print("PTP/FUSE + C FIO shim passed. CRUD, 600 entries, path guards, "
          "1 MiB and 64 KiB, write faults, lease and disconnect")



def sequential_reads():
    name = "B:/TEST.MLV"
    data = bytes(range(251)) * 18000
    Path(name).write_bytes(data)
    for low in (0, 1):
        media.options(0, low, 0)
        camera = Camera(media)
        fs = host["ModuleBackend"](camera, lease=True)
        part = ["B", "TEST.MLV"]
        reader = fs.stream_file(part, len(data))
        assert next(reader) == data[:fs.step]
        if not low:
            # Further opens now fail. Sequential reads must use the first handle.
            media.options(0, 0, 1)
        assert b"".join(reader) == data[fs.step:]
        if not low:
            assert camera.call(0xa1ea, 0x60000000)[0] == 0x2002  # closed at EOF
            media.options(0, 0, 0)
            assert camera.call(0xa1ea, 0x60000000)[1] == data[:fs.step]
            assert camera.call(0xa1ea, 0x60000002)[1] == data[2*fs.step:3*fs.step]
            assert camera.call(0xa1ea, 0x60001000)[0] == 0x2002
        out = Path("download" + str(low))
        out.mkdir()
        partial = out / "B_TEST.MLV.part"
        partial.write_bytes(bytes(fs.step))
        try:
            fetch["copy_stream"](fs, name, len(data), out)
            raise AssertionError("accepted mismatching partial")
        except RuntimeError as error:
            assert "does not match" in str(error)
        partial.write_bytes(data[:2*fs.step+33])
        result = fetch["copy_stream"](fs, name, len(data), out)
        assert result.read_bytes() == data and not partial.exists()
        # A complete file is accepted again. Another file with the same name is not touched.
        assert fetch["copy_stream"](fs, name, len(data), out) == result
        other = data[:-1] + b"!"
        result.write_bytes(other)
        try:
            fetch["copy_stream"](fs, name, len(data), out)
            raise AssertionError("accepted another file")
        except FileExistsError:
            assert result.read_bytes() == other
        fs.close()
    Path(name).unlink()
    print("Sequential read, EOF cleanup, random seek, fallback and resume passed")


def disk_faults():
    import struct
    disk = Path("B:/MLDISK.IMG")
    cam = Camera(media)
    def call(cmd, data=None):
        return cam.call(0xa1ea, cmd, upload=data)
    def request(cmd, data=None):
        code, result = call(cmd, data)
        assert code == 0x2001, hex(cmd)
        return result
    media.options(1, 0, 0)
    disk.write_bytes(bytes(1 << 20))
    request(7)
    assert call(0x33)[0] == 0x2002  # invalid BPB
    assert call(0x34, bytes(31))[0] == 0x2002
    request(6)
    subprocess.run(["mkfs.fat", str(disk)], check=True, stdout=subprocess.DEVNULL)
    media.options(0, 0, 0)
    request(7)
    assert call(0x33)[0] == 0x2002
    request(6)
    for fault in (0, 2, 3):
        media.options(1, 0, 0)
        request(7)
        request(0x33)
        assert call(5)[0] == call(7)[0] == 0x2002
        assert call(0x11, bytes(8))[0] == 0x2002
        assert call(0x34, bytes(65537))[0] == 0x2002
        assert call(0x50010001)[0] == 0x2002
        media.options(1, 0, fault)
        cbw = struct.pack("<4sIIBBB", b"USBC", 9, 65536, 0, 0, 10)
        cbw += struct.pack(">BBIBHB6x", 0x2a, 0, 128, 0, 128, 0)
        request(0x34, cbw)
        data = bytes([33 + fault]) * 65536
        request(0x34, data)
        assert cam.last_params == (65536, int(bool(fault)))
        csw = request(0x5000000d)
        assert csw[-1] == int(bool(fault))
        if fault:
            # BOT reset cannot clear a latched media failure.
            request(0x35)
            media.options(1, 0, 0)
            request(0x34, cbw)
            request(0x34, bytes(65536))
            assert request(0x5000000d)[-1] == 1
        request(6)
        observed = disk.read_bytes()[65536:131072]
        if fault:
            assert observed != bytes(65536) and observed != data
        else:
            assert observed == data
    print("Disk BPB, exclusive lease, bounds, write, corruption and short-write latch passed")


with tempfile.TemporaryDirectory(prefix="5d4-fio-") as work:
    d = Path(work)
    for name in ("dryos.h", "ptp.h", "fio-ml.h", "mem.h"):
        (d / name).touch()
    lib = d / "mock.so"
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
                    "-O2", "-I", d, tests / "card_mock.c", "-o", lib], check=True)
    media = c.CDLL(str(lib))
    media.execute.argtypes = [c.c_uint, c.c_char_p, c.c_int, c.POINTER(Transfer)]
    media.execute.restype = media.options.restype = None
    original = Path.cwd()
    try:
        os.chdir(d)
        exercise()
    finally:
        os.chdir(original)
