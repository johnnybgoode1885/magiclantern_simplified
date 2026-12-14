"""Test host files and MLV export with four archived 5D4 FHD16 VIDF payloads.

Run with a Python interpreter providing numpy for 5d4_mlv_check.py.
No USB or camera access. Input footage is never modified.
"""
import argparse
import hashlib
import importlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading

TOOLS = Path(__file__).resolve().parents[3] / "tools"
sys.path.insert(0, str(TOOLS))
stream = importlib.import_module("5d4_stream")


def frames(file):
    while header := file.read(8):
        kind, size = struct.unpack("<4sI", header)
        if size < 8:
            raise ValueError("invalid MLV record")
        if kind != b"VIDF":
            file.seek(size - 8, 1)
            continue
        stamp, number, *_, pad = struct.unpack("<QIHHHHI", file.read(24))
        if size - 32 - pad != stream.SIZE:
            raise ValueError("expected a 5D4 1824 x 774 uncompressed 16-bit MLV")
        file.seek(pad, 1)
        data = file.read(stream.SIZE)
        assert len(data) == stream.SIZE
        yield stamp, number, data


class Archive:
    def __init__(self, raw):
        self.source = frames(raw)
        self.original = []

    def call(self, opcode, page):
        assert opcode == stream.OP
        if page == stream.START:
            self.last_params = stream.MAGIC
            return stream.OK, b""
        if page == stream.STOP:
            self.last_params = (stream.STOP,)
            return stream.OK, b""
        assert page == stream.NEXT
        stamp, number, data = next(self.source)
        self.original.append((stamp, number, hashlib.sha256(data).digest()))
        self.last_params = (page, number + 1, stamp & 0xffffffff, 12300, stream.fingerprint(data))
        return stream.OK, data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work, args.source.open("rb") as source:
        out = Path(work) / "data.raw"
        movie = Path(work) / "movie.MLV"
        transport = Archive(source)
        assert stream.receive(transport, out, 4, threading.Event())["frames"] == 4
        assert stream.export_mlv(out, movie)["verified_frames"] == 4
        with movie.open("rb") as result:
            exported = [(stamp, n, hashlib.sha256(buf).digest()) for stamp, n, buf in frames(result)]
        first_stamp = transport.original[0][0]
        assert exported == [(stamp - first_stamp, n, digest)
                            for stamp, n, digest in transport.original]
        subprocess.run([sys.executable, str(TOOLS / "5d4_mlv_check.py"), str(movie)], check=True)
        print("archived pixels, ordinals and relative timestamps preserved")


if __name__ == "__main__":
    main()
