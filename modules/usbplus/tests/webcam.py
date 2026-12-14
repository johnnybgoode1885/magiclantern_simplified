"""5D4 webcam replay. No USB or video device needed. Optional exact RAM4.BIN input."""
import argparse
import hashlib
import os
import importlib
import json
from pathlib import Path
import resource
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
webcam = importlib.import_module("5d4_webcam")
from usb5d4_ptp import PTP

RAM4_SUM = os.environ.get("ML_5D4_RAM_SHA256")


class Wire:
    def __init__(self, packets):
        self.packets = list(packets)
        self.tid = 0

    def write(self, packet, timeout):
        self.tid += 1
        assert struct.unpack("<IHHII", packet) == (16, 1, webcam.OP, self.tid, webcam.PAGE)
        return len(packet)

    def read(self, limit, timeout):
        data = self.packets.pop(0)
        assert len(data) <= limit and limit % 1024 == 0
        return data


def session(*packets):
    ptp = PTP.__new__(PTP)
    ptp.inp = ptp.out = Wire(packets)
    ptp.tid = 0
    ptp.broken = False
    ptp.sizes = {(webcam.OP, webcam.PAGE): webcam.SIZES}
    return ptp


def synthetic(rows, address):
    node = [0] * 37
    node[:4] = [0x43414d49, 0x07000001, 0x26a6c, 13]
    node[20:28] = [0x5652414d, address, 0, 0x08040200, 928, 600 if rows == 506 else 475, 0, 0x3c934]
    frame = bytearray(webcam.pattern(1).data[:1856 * rows])
    for y in range(rows):
        frame[y * 1856 + 1800:(y + 1) * 1856] = b"X" * 56
    return struct.pack("<37I", *node) + frame


def saved(path):
    with path.open("rb") as f:
        h = hashlib.sha256()
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
        if h.hexdigest() != RAM4_SUM:
            raise ValueError("wrong RAM4.BIN")
        f.seek(0x3c8e4)
        node = f.read(148)
        assert struct.unpack_from("<I", node, 0x54)[0] == 0x418d0800
        f.seek(0x18d0800)
        return node + f.read(1856 * 506)


def build(tmp, arm):
    cmd = ["-O2", "-Wall", "-Wextra", "-Werror", "-std=gnu99", str(HERE / "webcam.c")]
    if arm:
        exe = tmp / "arm"
        subprocess.run(["arm-none-eabi-gcc", "-ffreestanding", "-nostdlib", "-mcpu=cortex-r4",
                        "-marm", "-Wl,-e,_start,-Ttext=0x11000000", *cmd, "-o", exe], check=True)
        return ["qemu-arm", "-cpu", "cortex-r5", exe]
    exe = tmp / "native"
    subprocess.run(["cc", *cmd, "-o", exe], check=True)
    return [exe]


def must_reject(*packets):
    try:
        webcam.read_preview(session(*packets))
    except RuntimeError:
        return
    raise AssertionError("invalid webcam packet accepted")


def test_frame(tmp, index, commands, fixture):
    outputs = [subprocess.check_output(cmd, input=fixture, timeout=10) for cmd in commands]
    out = outputs[0]
    assert all(data == out for data in outputs)
    packet, reply = out[:-32], out[-32:]
    preview = webcam.read_preview(session(packet, reply))
    assert preview.stamp == 123456 and 1856 * preview.height == len(fixture) - 148
    for row in range(preview.height):
        a = row * 1856
        assert preview.data[a:a + 1800] == fixture[a + 148:a + 1948]
        assert preview.data[a + 1800:a + 1856] == bytes(56)
    must_reject(packet[:-1], reply)
    must_reject(packet, reply[:8] + struct.pack("<I", 12) + reply[12:])
    must_reject(packet, reply[:24] + struct.pack("<I", 99999) + reply[28:])
    must_reject(packet, reply[:12] + bytes(20))
    must_reject(struct.pack("<IHHI", 12, 3, 0x2002, 1))
    retry = struct.pack("<IHHIII", 20, 3, 0x2001, 1, webcam.PAGE, 0)
    packet2 = packet[:8] + struct.pack("<I", 2) + packet[12:]
    reply2 = reply[:8] + struct.pack("<I", 2) + reply[12:]
    assert webcam.read_preview(session(retry, packet2, reply2)) == preview
    retries = [struct.pack("<IHHIII", 20, 3, 0x2001, i, webcam.PAGE, 0) for i in range(1, 5)]
    must_reject(*retries)
    # Validate unsigned clock wrap and detect repeated frames. Mock the
    # clock and source to keep this test independent of wall time.
    settings = SimpleNamespace(check=True, fps=2, frames=5, test_pattern=False)
    frozen = [webcam.Preview(preview.data, preview.height,
                             (0xffff0000 + i * 500000) & 0xffffffff) for i in range(5)]
    with patch.object(webcam, "read_preview", side_effect=frozen), patch.object(webcam.time, "sleep"):
        try:
            webcam.run(settings, None, lambda: False)
        except RuntimeError as exc:
            assert "no preview image change" in str(exc)
        else:
            raise AssertionError("frozen source accepted")
    # Real transport parser -> real FFmpeg sink. File stays in the temporary directory.
    args = SimpleNamespace(file=tmp / f"frame{index}.mkv", device=None, uvc=False, size="1280x720",
                           fps=25, frames=1, test_pattern=False, check=False)
    summary = webcam.run(args, session(packet, reply), lambda: False)
    assert summary["frames"] == 1
    meta = subprocess.check_output(["ffprobe", "-v", "error", "-count_frames", "-select_streams", "v",
                                    "-show_entries", "stream=width,height,nb_read_frames,r_frame_rate",
                                    "-of", "json", args.file])
    assert json.loads(meta)["streams"] == [
        {"width": 1280, "height": 720, "nb_read_frames": "1", "r_frame_rate": "25/1"}]
    print(f"{index}: {preview.height} rows, {len(out)} wire bytes, sha256 {hashlib.sha256(out).hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", action="store_true")
    parser.add_argument("--ram4", type=Path)
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory() as work:
        tmp = Path(work)
        commands = [build(tmp, False)]
        if args.qemu:
            commands.append(build(tmp, True))
        cases = [synthetic(506, 0x41678800), synthetic(475, 0x417a4800)]
        if args.ram4:
            cases.append(saved(args.ram4))
        for index, data in enumerate(cases):
            test_frame(tmp, index, commands, data)
        cli = [sys.executable, str(TOOLS / "5d4_webcam.py"), "--test-pattern", "--frames", "3"]
        yuyv = subprocess.check_output([*cli, "--stdout-yuyv", "--size", "900x506"], timeout=10)
        assert len(yuyv) == 3 * 900 * 506 * 2
        row = webcam.pattern(0).data[:1800]
        line = bytearray(1800)
        line[::2], line[1::2] = row[1::2], row[::2]
        assert yuyv[:1800] == line and yuyv[:1800] != yuyv[900*506*2:900*506*2+1800]
        existing = tmp / "existing.mkv"
        existing.write_bytes(b"keep")
        assert subprocess.run([*cli, "--file", existing], capture_output=True).returncode != 0
        assert existing.read_bytes() == b"keep"
    print("webcam replay passed")


if __name__ == "__main__":
    main()
