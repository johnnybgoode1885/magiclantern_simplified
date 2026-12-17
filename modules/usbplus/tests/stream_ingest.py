"""Generate valid split LJ92 + PCM fixtures and exercise lossless ingest offline."""
import hashlib
import importlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch
import zlib

TOOLS = Path(__file__).resolve().parents[3] / "tools"
sys.path.insert(0, str(TOOLS))
take = importlib.import_module("5d4_stream_ingest")
W, H = 1920, 1080


def block(name, body, stamp=0):
    return struct.pack("<4sIQ", name, len(body)+16, stamp) + body


def segment(marker, payload):
    return struct.pack(">HH", marker, len(payload)+2) + payload


def image():
    # One length-1 Huffman symbol with category zero for each predictor.
    table = b"\x01" + bytes(16)
    dht = segment(0xffc4, b"\0"+table+b"\1"+table)
    sof = segment(0xffc3, struct.pack(">BHH", 14, H, W//2) + bytes.fromhex("02011100021100"))
    sos = segment(0xffda, bytes.fromhex("0201000210010000"))
    return b"\xff\xd8" + dht + sof + sos + bytes(W * H // 8) + b"\xff\xd9"


def piece(index=0, total=1, guid=100, **flags):
    stamp = index * 40000
    mlvi = take.MLVI.pack(b"MLVI", 52, b"v2.0", guid, index, total, flags.get("flags", 0),
                         33, 1, int(not flags.get("tail")), flags.get("blocks", 0), 25000, 1000)
    rawi = block(b"RAWI", struct.pack("<HH9i", W, H, 1, 0, H, W, W*14//8, W*H*14//8,
                                     14, 2048, 16383) + bytes(124))
    wavi = block(b"WAVI", struct.pack("<HHIIHH", *take.WAVI))
    head = struct.pack("<I4HI", flags.get("seq", index), 0, 0, 0, 0, 0)
    img = flags.get("img", image())
    video = b"" if flags.get("tail") else block(b"VIDF", head + img, flags.get("video_ts", stamp))
    audio = block(b"AUDF", struct.pack("<II", index, 0) + bytes(3840), flags.get("ts", stamp))
    return mlvi + rawi + wavi + block(b"NULL", bytes(take.BLOCK)) + video + audio


class Camera:
    def __init__(self, data, bad_crc=False):
        self.data = data
        self.bad_crc = bad_crc
        self.closed = False

    def call(self, op, page):
        assert op == take.OP
        if page == take.LIST:
            data = f"3 {len(self.data)} B:/DCIM/100EOS5D/R000001.MLV\n".encode()
        else:
            assert page >> 16 == 0x4603
            first = (page & 65535) * take.BLOCK
            data = self.data[first:first+take.BLOCK]
        assert len(data) in self.sizes[(op, page)]
        crc = zlib.crc32(data)
        self.last_params = len(data), crc ^ int(page != take.LIST and self.bad_crc)
        return 0x2001, data

    def close(self):
        self.closed = True


def reject(callback, errors=(ValueError,)):
    try:
        callback()
    except errors:
        return
    raise AssertionError("invalid take accepted")


def test(root):
    decoder = root / "lj92"
    subprocess.run(["cc", "-std=c11", "-O3", "-Wall", "-Wextra", "-Werror",
                    str(TOOLS / "5d4_stream_lj92.c"), "-o", str(decoder)], check=True)
    source = root / "test.MLV"
    tail = root / "test.M00"
    source.write_bytes(piece(0, 2))
    reject(lambda: take.inspect(source), (FileNotFoundError,))
    for broken in (piece(1, 2, guid=200), piece(1, 2, flags=8), piece(1, 2, seq=0),
                   piece(1, 2, ts=1), piece(1, 2, img=image()[:-4]), piece(1, 2)[:-1],
                   piece(1, 2, img=image().replace(b"\xff\xc3", b"\xff\xc0"))):
        tail.write_bytes(broken)
        reject(lambda: take.inspect(source))
    for broken in (piece(1, 2, tail=True), piece(1, 2, blocks=2), piece(1, 2, tail=True, blocks=2)):
        tail.write_bytes(broken)
        reject(lambda: take.inspect(source))
    tail.write_bytes(piece(1, 2, tail=True, blocks=1))
    info = take.ingest(source, None, root / "audio-tail", True, decoder)
    assert info["frames"] == 1 and info["audio_samples"] == 3840
    assert info["audio_end_minus_video_us"] == 40000
    assert (root / "audio-tail/test.M00").read_bytes() == tail.read_bytes()
    tail.write_bytes(piece(1, 2, video_ts=120000))
    info = take.inspect(source)
    take.ingest(source, None, root / "timed")
    timeline = (root / "timed/timeline.csv").read_text().splitlines()
    assert len(timeline) == 3 and timeline[-1].startswith("1,1,120000,1,")
    assert info["missing_ordinals"] == 0 and info["missing_time_slots"] == 2
    assert info["gap_intervals"] == 1 and info["audio_end_minus_video_us"] == -80000
    reject(lambda: take.inspect(source, True))
    tail.write_bytes(piece(1, 2, seq=3))
    assert take.inspect(source)["missing_ordinals"] == 2
    reject(lambda: take.inspect(source, True))
    tail.write_bytes(piece(1, 2))
    output = root / "copy"
    info = take.ingest(source, None, output, True, decoder)
    assert info["frames"] == 2 and info["audio_samples"] == 3840 and info["audio_blocks"] == 2
    # Canon RAW14 groups of eight 8192-valued samples, seven little-endian words.
    group = int("10000000000000" * 8, 2).to_bytes(14, "big")
    packed = b"".join(group[i:i+2][::-1] for i in range(0, 14, 2)) * (W * H * 2 // 8)
    assert (output / "frames.raw14").read_bytes() == packed
    assert hashlib.sha256(packed).hexdigest() == info["raw14_sha256"]
    assert (output / "test.M00").read_bytes() == tail.read_bytes()
    reject(lambda: take.ingest(source, None, output), (FileExistsError,))
    invalid_scan = image()[:-128] + b"\xff\xd9"
    result = subprocess.run([str(decoder), str(W), str(H)], input=invalid_scan, capture_output=True)
    assert result.returncode != 0
    for fail in (True, False):
        camera = Camera(piece(), fail)
        directory = root / str(fail)
        with patch.object(take, "PTP", return_value=camera):
            if fail:
                reject(lambda: take.ingest(None, 3, directory))
                assert not list(directory.iterdir())
            else:
                assert take.ingest(None, 3, directory)["frames"] == 1
                assert (directory / "take003.MLV").read_bytes() == camera.data
            assert camera.closed
    print("split/channel checks, PCM continuity, direct USB CRC, short-scan rejection and RAW14 packing passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        test(Path(temp))
