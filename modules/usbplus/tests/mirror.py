"""Replay recorder events against the actual ARM USB object and host receiver."""
import argparse
import importlib
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import threading

import bridge
import stream_ingest as fixture

m = importlib.import_module("5d4_lj_mirror")
from usb5d4_ptp import PTP


def records(data):
    head = bytearray()
    at = 0
    while at < len(data):
        key, size = struct.unpack_from("<4sI", data, at)
        assert 16 <= size <= len(data) - at
        record = data[at:at+size]
        at += size
        if key == b"NULL":
            continue
        if key not in (b"VIDF", b"AUDF"):
            head.extend(record)
        else:
            if head:
                head[36:44] = bytes(8)
                yield 1, bytes(head)
                head.clear()
            yield (2 if key == b"VIDF" else 3), record
    yield 4, b""


class Session(PTP):
    def __init__(self, proc):
        self.inp = self.out = bridge.Pipe(proc)
        self.tid = 0
        self.sizes = m.SIZES
        self.broken = False
        self.events = iter(())

    def emit(self, event, data=b"", source=1):
        gap = struct.unpack_from("<I", data, 28)[0] if source in (1, 2) and event == 2 else 0
        self.out.child.stdin.write(struct.pack("<4I", source, event, gap, len(data)) + data)
        self.out.child.stdin.flush()

    def call(self, op, *args):
        if args == (m.NEXT,):
            event = next(self.events, None)
            if event:
                self.emit(*event)
        self.out.tid = self.tid + 1
        return super().call(op, *args)


def exercise(ptp, root, archive):
    assert ptp.call(m.OP, bridge.control.BASE + 18)[0] == m.OK
    def invoke(page):
        code, data = ptp.call(m.OP, page)
        assert code == m.OK
        return ptp.last_params, data
    assert ptp.call(m.OP, m.ARM)[0] != m.OK
    ptp.emit(0)
    for fault in (1, 2, 3, 4):
        invoke(m.ARM)
        assert ptp.call(m.OP, bridge.control.BASE + 16)[0] != m.OK
        assert invoke(m.NEXT)[0][1] == 1
        ptp.emit(1, bytes(500))
        if fault == 1:
            for _ in range(6):
                ptp.emit(3, bytes(512))
        elif fault == 2:
            ptp.emit(3, bytes(8))
        elif fault == 3:
            ptp.emit(258, bytes(64))
        else:
            ptp.emit(5)
        params, data = invoke(m.NEXT)
        assert params[1] == 4 and params[-1] == fault and not data
        invoke(m.STOP)
        ptp.emit(4)
    invoke(m.ARM)
    ptp.emit(1, bytes(500))
    params, data = invoke(m.NEXT)
    assert params[3] == 500 and len(data) == 501 and not data[-1]
    ptp.emit(2, bytes(32) + bytes([19]) * ((5 << 20) - 32))
    ptp.emit(4)
    params, data = invoke(m.NEXT)
    assert params[1] == 3 and len(data) == 5 << 20 and data[-1] == 19
    assert invoke(m.NEXT)[0][1:4] == (3, 2, 0)
    invoke(m.STOP)
    invoke(m.ARM)
    ptp.emit(1, bytes(128))
    invoke(m.NEXT)
    for i in range(6):
        ptp.emit(2, bytes(32) + bytes([i+1]) * ((3 << 20) - 32))
    for i in range(6):
        params, data = invoke(m.NEXT)
        assert params[2] == i+1 and len(data) == 3 << 20 and data[-1] == i+1
    ptp.emit(4)
    invoke(m.STOP)
    print("six queued 3 MiB blocks preserved their individual payloads")
    print("ARM mirror overflow, invalid size, DMA refusal, recorder error, short packet and 5 MiB passed")
    decoder = root / "lj92"
    subprocess.run(["cc", "-O3", "-Wall", "-Werror", fixture.TOOLS/"5d4_stream_lj92.c", "-o", decoder],
                   check=True)
    ptp.events = ((kind, payload, 2) for kind, payload in records(fixture.piece()))
    result = m.capture(ptp, root / "sound.MLV", threading.Event(), strict=True, decoder=decoder)
    assert result["frames"] == 1 and result["audio_samples"] == 1920
    reference = root / "primary.MLV"
    reference.write_bytes(fixture.piece())
    assert m.compare(root / "sound.MLV", reference)["audio_samples"] == 1920
    with reference.open("r+b") as f:
        f.seek(-1, 2)
        f.write(b"X")
    try:
        m.compare(root / "sound.MLV", reference)
    except ValueError as error:
        assert "media_sha256" in str(error)
    else:
        raise AssertionError("accepted a changed PCM sample")
    ptp.events = iter([(1, bytes(100))])
    try:
        m.capture(ptp, root / "broken.MLV", threading.Event())
    except ValueError:
        pass
    else:
        raise AssertionError("published malformed take")
    assert not (root / "broken.MLV").exists() and (root / "broken.partial.MLV").exists()
    ptp.emit(4)
    print("synthetic LJ92 + PCM, decode, failed take preservation and release passed")
    if archive:
        ptp.events = records(archive.read_bytes())
        result = m.capture(ptp, root / "replay.MLV", threading.Event(), decoder=decoder)
        assert result["frames"] == 30 and result["missing_ordinals"] == 22
        assert result["raw14_sha256"] == os.environ["ML_5D4_RAW_SHA256"]
        assert m.compare(root / "replay.MLV", archive)["frames"] == 30
        print("30 archived 1080p LJ92 frames matched RAW14 hash", result["raw14_sha256"])
        # The archive ends in a torn video block. Replay only a verified
        # prefix for this test, including the first PCM block.
        prefix = archive.parent / "partial.MLV"
        subset = bytearray()
        with prefix.open("rb") as f:
            while True:
                key, n = struct.unpack("<4sI", f.read(8))
                if key == b"NULL":
                    f.seek(n - 8, 1)
                    continue
                assert 16 <= n <= m.CAP
                subset.extend(struct.pack("<4sI", key, n))
                subset.extend(f.read(n - 8))
                if key == b"AUDF":
                    break
        ptp.events = records(subset)
        output = root / "audio2k.MLV"
        result = m.capture(ptp, output, threading.Event(), strict=True, decoder=decoder)
        assert result["width"] == 2232 and result["height"] == 1261 and result["audio_samples"]
        expected = bytearray(subset)
        struct.pack_into("<II", expected, 36, result["frames"], 1)
        at = 0
        while at < len(expected):
            key, n = struct.unpack_from("<4sI", expected, at)
            if key == b"VIDF":
                gap, = struct.unpack_from("<I", expected, at + 28)
                expected[at+32:at+32+gap] = bytes(gap)
            at += n
        assert hashlib.sha256(expected).hexdigest() == result["pieces"][0]["sha256"]
        print("verified 2232x1261 prefix including PCM", result)
    assert ptp.call(m.OP, bridge.control.BASE + 16)[0] == m.OK


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--archive", type=Path)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as root, subprocess.Popen(
            ["bash", str(bridge.here / "arm_bridge.sh")],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(Session(proc), Path(root), args.archive)
        finally:
            proc.stdin.close()
        assert proc.wait() == 0
