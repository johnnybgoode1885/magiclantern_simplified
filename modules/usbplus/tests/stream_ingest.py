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
    wavi = block(b"WAVI", struct.pack("<HHIIHH", *flags.get("fmt", take.WAVI)))
    head = struct.pack("<I4HI", flags.get("seq", index), 0, 0, 0, 0, 0)
    img = flags.get("img", image())
    video = b"" if flags.get("tail") else block(b"VIDF", head + img, flags.get("video_ts", stamp))
    audio = block(b"AUDF", struct.pack("<II", index, 0) + flags.get("pcm", bytes(3840)), flags.get("ts", stamp))
    return mlvi + rawi + wavi + flags.get("metadata", b"") + block(b"NULL", bytes(take.BLOCK)) + video + audio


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


def stereo(root):
    mirror = importlib.import_module("5d4_lj_mirror")
    recover = importlib.import_module("5d4_mlv_recover").recover
    repack = importlib.import_module("5d4_mlv_repack")
    fmt = (1, 2, 48000, 192000, 4, 16)
    pcm = struct.pack("<hh", -1234, 5678) * 1920
    meta = b"".join(block(k, bytes(n - 16)) for k, n in
                    ((b"RTCI", 44), (b"EXPO", 40), (b"LENS", 96), (b"WBAL", 44), (b"INFO", 128)))
    mark = block(b"MARK", struct.pack("<I", 1), 123)
    card, host = root / "stereo.MLV", root / "mirror.MLV"
    split = card.with_suffix(".M00")
    card.write_bytes(piece(0, 2, fmt=fmt, pcm=pcm, metadata=meta))
    for bad in (piece(1, 2), piece(1, 2, fmt=fmt, pcm=pcm, ts=80000)):
        split.write_bytes(bad)
        reject(lambda: take.inspect(card))
    split.write_bytes(piece(1, 2, fmt=fmt, pcm=pcm, metadata=meta) + mark)
    report = take.inspect(card, True)
    assert report["audio_channels"] == 2 and report["audio_samples"] == 3840
    assert report["audio_end_minus_video_us"] == 0
    extracted = root / "extracted.MLV"
    assert recover(split, extracted)["audio_samples"] == 1920
    assert recover(extracted)["audio_samples"] == 1920
    split.unlink()
    for bad in ((1, 2, 48000, 96000, 4, 16), (1, 2, 48000, 192000, 2, 16),
                (1, 3, 48000, 288000, 6, 16), (1, 2, 44100, 176400, 4, 16)):
        card.write_bytes(piece(fmt=bad, pcm=pcm))
        reject(lambda: take.inspect(card))
        reject(lambda: recover(card))
    for bad in (piece(fmt=fmt, pcm=pcm[:-2]), piece(fmt=fmt, pcm=pcm, ts=1000)):
        card.write_bytes(bad)
        reject(lambda: take.inspect(card))
        assert recover(card)["stop"] == "invalid b'AUDF'"
    card.write_bytes(piece(fmt=fmt, pcm=pcm, blocks=1, metadata=meta) + mark)
    restored = root / "restored.MLV"
    assert recover(card, restored)["stop"] == "eof"
    assert restored.read_bytes() == card.read_bytes()
    assert repack.inspect(card)[-1]["audio_samples"] == 1920
    # The USB header omits the card slate and trailing markers.
    wire = piece(fmt=fmt, pcm=pcm)
    vid, aud = wire.index(b"VIDF"), wire.index(b"AUDF")
    events = (wire[:36] + bytes(8) + wire[44:wire.index(b"NULL")],
              wire[vid:aud], wire[aud:])
    with patch.object(mirror, "blocks", return_value=(b for b in events)):
        assert mirror.capture(None, host, None)["audio_channels"] == 2
    assert host.read_bytes().endswith(pcm)
    assert mirror.compare(host, card)["audio_samples"] == 1920
    host.write_bytes(host.read_bytes()[:-4] + struct.pack("<hh", 5678, -1234))
    reject(lambda: mirror.compare(host, card))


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
        stereo(Path(temp))
        test(Path(temp))
