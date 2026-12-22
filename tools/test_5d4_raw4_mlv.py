"""Exercise recovery with synthetic RAW12 frames encoded by the host LJ92 codec."""
import ctypes
import hashlib
import importlib
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

mlv = importlib.import_module("5d4_raw4_mlv")


class ConversionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with TemporaryDirectory() as tmp:
            lib = Path(tmp) / 'encoder.so'
            subprocess.run(['cc', '-O2', '-shared', '-fPIC', Path(__file__).with_name('5d4_lj12.c'),
                            '-o', lib], check=True)
            encode = ctypes.CDLL(str(lib)).encode12
            encode.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint, ctypes.c_uint,
                               ctypes.c_void_p, ctypes.c_size_t]
            encode.restype = ctypes.c_size_t
            cls.frames = []
            out = ctypes.create_string_buffer(48 << 20)
            for n in range(3):
                data = bytes([n]) * (6156 * 2166)
                size = encode(data, len(data), 4104, 2166, out, len(out))
                assert size > 100
                cls.frames.append(out[:size])

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.output = self.folder / "take.MLV"
        self.rows = [dict(index=i, writer_us=40000*i, delta_us=40000 if i else None, send_us=1,
                          encoded_width=4104, encoded_bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                     for i, data in enumerate(self.frames)]
        (self.folder / "frames.jsonl").write_text(''.join(json.dumps(row) + '\n' for row in self.rows))
        self.payload = self.folder / "frames.lj92"
        self.payload.write_bytes(b''.join(self.frames))
        self.limit = max(map(len, self.frames)) + 1024

    def test_trailing_payload(self):
        complete = self.payload.read_bytes()
        with self.payload.open('ab') as stream:
            stream.write(b'torn')
        summary = self.folder / 'summary.json'
        summary.write_text(json.dumps(dict(codec='LJ92', issues=[], width=4104, height=2166, pitch=6156, frames=3)))
        with self.assertRaisesRegex(ValueError, 'payload length'):
            mlv.convert(self.folder, self.output)
        summary.unlink()
        report = mlv.convert(self.folder, self.output, recover=True)
        self.assertEqual(report['frames'], 3)
        self.assertTrue(report['recovered_prefix'])
        self.assertEqual(self.payload.read_bytes(), complete + b'torn')
        with self.output.open('rb') as stream:
            stream.seek(mlv.fmt.MLVI.size + mlv.fmt.RAWI.size + mlv.fmt.IDNT.size)
            for expected in self.frames:
                stream.read(mlv.fmt.VIDF.size)
                self.assertEqual(stream.read(len(expected)), expected)
            self.assertEqual(stream.read(), b'')

    def test_torn_journal(self):
        journal = self.folder / 'frames.jsonl'
        complete = journal.read_text()
        journal.write_text(complete + '{"index": 3, "sha256": "abc')
        summary = self.folder / 'summary.json'
        summary.write_text(json.dumps(dict(issues=[], frames=3)))
        with self.assertRaises(json.JSONDecodeError):
            mlv.convert(self.folder, self.output)
        summary.unlink()
        report = mlv.convert(self.folder, self.output, recover=True)
        self.assertEqual(report['frames'], 3)
        self.output.unlink()
        for malformed in ('{"bad": }', '{"index": 3, "sha256": "abc\n'):
            with self.subTest(malformed=malformed):
                journal.write_text(complete + malformed)
                with self.assertRaises(json.JSONDecodeError):
                    mlv.convert(self.folder, self.output, recover=True)
                self.assertFalse(self.output.exists())

    def test_missing_send_time(self):
        del self.rows[-1]['send_us']
        (self.folder / 'frames.jsonl').write_text(''.join(json.dumps(row) + '\n' for row in self.rows))
        with self.assertRaises(KeyError):
            mlv.convert(self.folder, self.output, recover=True, limit=self.limit)
        self.assertFalse(any(self.folder.glob('take.*')))

    def test_short_or_corrupt_prefix(self):
        valid = self.payload.read_bytes()
        for data in (valid[:-1], valid[:150] + bytes([valid[150] ^ 1]) + valid[151:]):
            with self.subTest(length=len(data)):
                self.payload.write_bytes(data)
                with self.assertRaises(ValueError):
                    mlv.convert(self.folder, self.output, recover=True, limit=self.limit)
                self.assertFalse(any(self.folder.glob('take.*')))

    def test_split_publication_failure(self):
        original = Path.hardlink_to
        cont = self.output.with_suffix('.M00')

        def collision(dest, staged):
            if dest == cont:
                dest.write_bytes(b'concurrent file')
            original(dest, staged)

        with patch.object(Path, 'hardlink_to', collision), self.assertRaises(FileExistsError):
            mlv.convert(self.folder, self.output, recover=True, limit=self.limit)
        self.assertEqual(cont.read_bytes(), b'concurrent file')
        self.assertFalse(self.output.with_suffix('.M01').exists())
        self.assertFalse(self.output.exists())
        cont.unlink()
        report = mlv.convert(self.folder, self.output, recover=True, limit=self.limit)
        self.assertEqual(report['pieces'], 3)


if __name__ == '__main__':
    unittest.main()
