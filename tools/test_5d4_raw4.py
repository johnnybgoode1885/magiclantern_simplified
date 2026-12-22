"""Offline coverage of the RAW4 receiver's ordered writer and terminal cleanup."""
from contextlib import ExitStack, nullcontext
import hashlib
import importlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch

receiver = importlib.import_module("5d4_raw4")


class Sender:
    def __init__(self, stop_fails=False):
        self.broken = False
        self.stop_fails = stop_fails
        self.next_frame = 0
        self.calls = []

    def call(self, opcode, page):
        assert opcode == receiver.OP
        self.calls.append(page)
        data = b""
        if page == receiver.HELLO:
            params = [page, receiver.SIZE, 1, 0, 0]
        elif page == receiver.START:
            params = [4]
        elif page == receiver.NEXT:
            n = self.next_frame
            params = [n, 40000 * n, n % 4, 0, 0]
            data = bytes([n]) * receiver.SIZE
            self.next_frame += 1
        elif page in (receiver.STOP, receiver.STATS):
            if self.stop_fails:
                raise OSError("USB cleanup failed")
            params = [0, self.next_frame, 0, 0, 0]
        else:
            raise AssertionError(page)
        self.last_params = params
        return receiver.OK, data


class Encoder:
    width = height = 8

    def __init__(self, fail=False):
        self.fail = fail

    def __call__(self, meta, data):
        if self.fail and meta['index'] == 1:
            raise ValueError("encoder failed")
        return data[:8]


class ReceiverTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.directory = Path(tmp.name) / "take"
        size = patch.object(receiver, "SIZE", 96)
        size.start()
        self.addCleanup(size.stop)

    def rows(self):
        return [json.loads(line) for line in (self.directory / 'frames.jsonl').read_text().splitlines()]

    def test_success(self):
        camera = Sender()
        result = receiver.receive(camera, self.directory, 12, lossless=Encoder())
        expected = [bytes([i]) * 8 for i in range(12)]
        self.assertEqual((self.directory / 'frames.lj92').read_bytes(), b''.join(expected))
        self.assertEqual([r['sha256'] for r in self.rows()], [hashlib.sha256(p).hexdigest() for p in expected])
        self.assertEqual(json.loads((self.directory / 'summary.json').read_text()), result)
        self.assertEqual(result['issues'], [])
        self.assertEqual(camera.calls.count(receiver.STOP), 1)

    def test_encoder_and_cleanup_failure(self):
        camera = Sender(stop_fails=True)
        with self.assertRaisesRegex(ValueError, "encoder failed"):
            receiver.receive(camera, self.directory, 12, lossless=Encoder(fail=True))
        self.assertEqual((self.directory / 'frames.lj92').read_bytes(), bytes(8))
        self.assertEqual([r['index'] for r in self.rows()], [0])
        self.assertFalse((self.directory / 'summary.json').exists())
        self.assertEqual(camera.calls.count(receiver.STOP), 1)

    def test_idle_receiver_failure_survives_progress_and_close(self):
        idle = importlib.import_module("5d4_idle4")
        primary = ValueError("encoder failed")
        cam = Mock(broken=False)
        cam.close.side_effect = OSError("close failed")
        probe = self.directory.parent / "probe"
        probe.write_bytes(b"synthetic")
        with ExitStack() as mocks:
            mocks.enter_context(patch.dict(idle.os.environ))
            mocks.enter_context(patch.object(idle, "MODULE", probe))
            mocks.enter_context(patch.object(idle, "DIGEST", hashlib.sha256(b"synthetic").hexdigest()))
            mocks.enter_context(patch.object(idle.shutil, "disk_usage", return_value=Mock(free=1 << 40)))
            mocks.enter_context(patch.object(idle.ctl, "session", return_value=nullcontext(Mock(return_value=(receiver.OK, b"")))))
            mocks.enter_context(patch.object(idle, "inspect", return_value={}))
            mocks.enter_context(patch.object(idle.bridge, "module_record", return_value=b""))
            mocks.enter_context(patch.object(idle.rx, "PTP", return_value=cam))
            mocks.enter_context(patch.object(idle, "progress", side_effect=[(0, 1, 0, 0, 0), OSError("progress failed")]))
            mocks.enter_context(patch.object(idle.rx, "receive", side_effect=primary))
            with self.assertRaises(ValueError) as raised:
                idle.record(self.directory, 2, lossless=Encoder())
        self.assertIs(raised.exception, primary)
        self.assertEqual(primary.__notes__, ["cleanup failed: progress failed", "cleanup failed: close failed"])
        cam.close.assert_called_once_with()

    def test_short_write(self):
        camera = Sender()
        original_open = Path.open

        class ShortWriter:
            def __init__(self, stream):
                self.stream = stream

            def __enter__(self):
                return self

            def __exit__(self, *args):
                self.stream.close()

            def write(self, payload):
                if self.stream.tell():
                    return self.stream.write(payload[:2])
                return self.stream.write(payload)

        def open_file(path, *args, **kwargs):
            stream = original_open(path, *args, **kwargs)
            return ShortWriter(stream) if path.name == "frames.raw" else stream

        with patch.object(Path, "open", open_file), self.assertRaisesRegex(OSError, "short frame write"):
            receiver.receive(camera, self.directory, 12)
        self.assertEqual((self.directory / 'frames.raw').read_bytes(), bytes(96) + bytes([1, 1]))
        self.assertEqual([r['index'] for r in self.rows()], [0])
        self.assertFalse((self.directory / 'summary.json').exists())
        self.assertEqual(camera.calls.count(receiver.STOP), 1)


if __name__ == "__main__":
    unittest.main()
