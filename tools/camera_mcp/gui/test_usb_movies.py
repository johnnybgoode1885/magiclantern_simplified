"""A pretend camera sends movies through the panel's receiver. The camera's rules are those of movie_usb_5d4.h."""
from pathlib import Path
import struct
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
from . import usb_movies as m

FEED = 70000


def clip(n, f, size, long=False):
    """The pieces of one clip, and the movie they make."""
    body = bytes((i * 7 + n) & 255 for i in range(256)) * (size // 256 + 1)
    data = (b"\0\0\0\1mdat" + bytes(8) if long else bytes(4) + b"mdat\0\0\0\x08wide") + body[:size]
    name, index = f"/DCIM/100EOS5D/IMG_{n:04}.DAT", b"INDEX%d" % n * 40
    pieces = [(m.NAME, f, 0, name.encode().ljust(40, b"\0"))]
    pieces += [(m.DATA, f, at, data[at:at + FEED]) for at in range(0, len(data), FEED)] + [(m.CLOSED, f, 0, b"")]
    pieces += [(m.NAME, f + 1, 0, name.encode()), (m.DATA, f + 1, 8 if long else 0, bytes(8) if long else b"\0\0\1\1"),
               (m.CLOSED, f + 1, 0, b"")]
    pieces += [(m.NAME, f + 2, 0, name.replace(".DAT", ".MOV").encode()), (m.DATA, f + 2, 0, index), (m.CLOSED, f + 2, 0, b"")]
    n = len(data)
    return pieces, index + (data[:8] + struct.pack(">Q", n) + data[16:] if long else struct.pack(">I", n) + data[4:])


class Camera:
    """Stands in for the shared USB transport. queue holds pieces, or the name of a fault."""
    broken = False

    def __init__(self, queue=(), there=True):
        self.wire = threading.Lock()
        self.queue, self.there, self.k, self.recording = list(queue), there, 0, False
        self.params, self.collected, self.refuse_stops, self.on_start, self.cards = (), 0, 0, None, []

    def _collect_events(self):
        assert self.wire.locked()
        self.collected += 1

    def _command(self, op, params, expect_in=False, bulk=0):
        assert self.wire.locked() and (op, params[0]) == (m.OP, m.KEY)
        _, k, cmd, p4, _ = params
        self.params = ()
        if not self.there:
            return m.UNKNOWN, b""
        if cmd == m.START and not self.recording:
            self.recording, self.queue = True, self.on_start()
        if cmd == m.STOP:
            self.refuse_stops -= 1
            self.recording = self.refuse_stops >= 0
        if cmd == m.HELLO:
            self.k = 0
        if cmd != m.NEXT:
            return m.OK, b""
        if k != self.k:
            return 0x2002, b""
        piece = self.queue.pop(0) if self.queue else None
        if piece == "refused":
            return 0x2002, b""
        if piece in (None, "broken"):
            self.params = (0, k, 0, int(self.recording), int(piece == "broken"))
            return m.OK, b""
        kind, f, at, body = piece
        skip = 5 if kind == m.DATA else 0
        self.k += 1
        self.params = (skip + len(body), k, kind | f << 4 | skip << 16, at & 0xFFFFFFFF, at >> 32)
        return m.OK, bytes(skip) + body


class Session:
    def __init__(self, camera, card=2):
        self.camera, self.card, self.raw, self.state = camera, card, 0, dict(mode="video", liveview="on", activity="idle")

    def paced(self, name, **args):
        if name == "camera_state":
            return self.state
        if name == "ml_menu_get":
            return {"value": self.raw}
        if name == "ml_settings_set":
            self.card = args["value"]
            self.camera.there = self.card == m.TO_USB
        return {"values": [{"key": "movie.card", "value": self.card}]}


class UsbMovieTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)

    def link(self, camera, folder=None):
        link = m.MovieLink(camera, lambda: str(folder or self.folder))
        link.SLOW = link.IDLE = .01
        self.addCleanup(link.close)
        return link

    def drain(self, link, camera):
        link.start()
        end = time.monotonic() + 10
        while (camera.queue or link.busy) and time.monotonic() < end:
            time.sleep(.01)
        time.sleep(.05)

    def test_clips(self):
        a, movie_a = clip(1, 1, 300000)
        b, movie_b = clip(2, 4, 500001, long=True)
        camera = Camera(a + b)
        link = self.link(camera)
        self.drain(link, camera)
        self.assertEqual([p.name for p in link.done], ["IMG_0001.MOV", "IMG_0002.MOV"])
        self.assertEqual([p.read_bytes() for p in link.done], [movie_a, movie_b])
        self.assertEqual(len(list(self.folder.iterdir())), 2)
        self.assertTrue(camera.collected)
        camera.queue = clip(1, 7, 1000)[0]          # the camera counts from the start again
        end = time.monotonic() + 5
        while len(link.done) < 3 and time.monotonic() < end:
            time.sleep(.01)
        self.assertEqual(link.done[2].name, "IMG_0001-1.MOV")
        self.assertEqual(link.done[0].read_bytes(), movie_a)

    def test_transfer_breaks(self):
        for fault in ("broken", "refused"):
            with self.subTest(fault):
                after, movie = clip(4, 8, 1000)
                camera = Camera(clip(3, 7, 300000)[0][:3] + [fault] + after)
                link = self.link(camera)
                self.drain(link, camera)
                self.assertEqual([p.read_bytes() for p in link.done], [movie])
                self.assertEqual(link.failed, ["IMG_0003"])
                self.assertTrue(any("IMG_0003 is not complete" in text and bad for text, bad in link.messages))
                self.assertEqual(len(list(self.folder.glob("*.index"))), 0)
        self.assertEqual(len(list(self.folder.glob("IMG_0003*.part"))), 2)

    def test_the_card_gets_it_when_the_pc_cannot(self):
        camera = Camera()
        link = self.link(camera, self.folder / "missing")
        with patch.object(camera, "_command", side_effect=AssertionError("the camera would send the clip here")):
            self.assertEqual(link.step(), link.SLOW)
        self.assertIn("folder", link.why)
        link.folder = lambda: str(self.folder)
        link.step()
        self.assertTrue(link.ready)
        link.paused = True          # a RAW take on the same connection
        link.step()
        self.assertFalse(link.ready)

    def test_full_disk_stops_the_clip(self):
        pieces = clip(5, 1, 300000)[0]
        camera = Camera(pieces)
        camera.recording = True
        link = self.link(camera)
        usage = lambda free: type("Usage", (), {"free": free})
        with patch.object(m.shutil, "disk_usage", side_effect=[usage(1 << 40)] * 2 + [usage(m.RESERVE)] * 99):
            for _ in range(5):
                link.step()
        self.assertTrue(link.full)
        self.drain(link, camera)
        self.assertFalse(camera.recording)
        self.assertEqual([p.name for p in link.done], ["IMG_0005.MOV"])

    def test_start_and_stop(self):
        pieces, movie = clip(6, 1, 200000)
        camera = Camera(there=False)
        camera.on_start = lambda: pieces[:3]
        camera.refuse_stops = 1
        session, link = Session(camera), self.link(camera)
        link.start()
        take = m.UsbMovie(session, link)
        take.start()
        self.assertEqual(session.card, m.TO_USB)
        self.assertTrue(link.active)
        threading.Timer(1.8, lambda: camera.queue.extend(pieces[3:])).start()
        files = take.stop()
        self.assertEqual(files[0].read_bytes(), movie)
        self.assertEqual(session.card, 2)

    def test_start_is_refused(self):
        camera = Camera(there=False)
        session, link = Session(camera), self.link(camera)
        session.raw = 1
        self.assertRaisesRegex(RuntimeError, "RAW video is on", m.UsbMovie(session, link).start)
        session.raw, session.state = 0, dict(mode="photo", liveview="off", activity="idle")
        self.assertRaisesRegex(RuntimeError, "Live View", m.UsbMovie(session, link).start)
        session.state = dict(mode="video", liveview="on", activity="idle")
        with patch.object(m.UsbMovie, "until", return_value=False):
            self.assertRaises(RuntimeError, m.UsbMovie(session, link).start)
        self.assertEqual(session.card, 2)       # put back


if __name__ == "__main__":
    unittest.main()
