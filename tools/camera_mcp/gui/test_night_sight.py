"""Night Sight on the PC: finding series, copying them from a pretend card, and driving the merge.
With NIGHT_SIGHT_PHOTOS=folder the window test also merges a real series (its HDR_ list and photos)."""
import os
import shutil
import tempfile
import threading
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
from PySide6.QtCore import QSettings, Qt
from PySide6.QtGui import QImage
from PySide6.QtWidgets import QApplication, QDialog
from . import night_panel, night_sight as n
from .main_window import MainWindow

# Behaves like pc_merge/tests/hdrplus_burst and hdrplus_folder: arguments, output lines, files, exit codes.
BURST = """#!/bin/sh
out=$1; shift
printf half > "$out"
[ -n "$SLOW" ] && sleep 20
case "$1" in *BAD*) echo "$1: not part of this burst, or damaged"; rm "$out"; exit 1;; esac
cat "$@" > "$out"; cp "$PICTURE" "$out.JPG"
echo "reference 1, merged $#, coverage 90%"
"""
FOLDER = """#!/bin/sh
echo "$2/HDR_A.DNG: 2 shots"
printf half > "$2/HDR_A.DNG"
cp "$PICTURE" "$2/HDR_A.DNG.JPG"
echo "$2/HDR_B.DNG: 3 shots"
printf half > "$2/HDR_B.DNG"
[ -n "$SLOW" ] && sleep 20
cp "$PICTURE" "$2/HDR_B.DNG.JPG"
echo "2 bursts, 0 failed, 1 single shots"
"""


class Card:
    """Two cards behind the panel's session. Lists come in pages of 32."""
    def __init__(self, files):
        self.files, self.reads, self.closed = files, [], 0
        self.hello, self.tx = {"limits": {"bulk": 65536}}, SimpleNamespace(bulk_read=self.read, broken=False)
        self.handles = []

    def paced(self, name, **a):
        if name == "fs_volumes":
            return {"volumes": [{"id": "cf", "present": True}, {"id": "sd", "present": False}]}
        assert name == "fs_list" and a["volume"] == "cf", (name, a)
        if a["path"] == "/DCIM":
            rows = [{"name": "100EOS5D", "type": "dir", "size": "0", "mtime": None}]
        else:
            rows = [{"name": k, "type": "file", "size": str(len(v)), "mtime": 100 + i} for i, (k, v) in enumerate(self.files.items())]
            rows.append({"name": "HUGE.MOV", "type": "file", "size": None, "mtime": 1})
        at = int(a.get("cursor", 0))
        return {"entries": rows[at:at + 32], "next_cursor": str(at + 32) if at + 32 < len(rows) else None}

    def invoke(self, name, volume, path, length):
        self.handles.append(self.files[Path(path).name])
        return {"size": str(len(self.handles[-1])), "bulk_handle": len(self.handles) - 1, "object_id": "o"}

    def read(self, handle, offset, length):
        self.reads.append(handle)
        return self.handles[handle][offset:offset + length]

    def call_tool(self, *_):
        self.closed += 1


def series(number, *photos):
    return f"HDRPLUS 1\nshots {len(photos)}\nfocus_cm 9\n".encode() + b"".join(b"shot %s 2 192\n" % p.encode() for p in photos)


class TestNightSight(unittest.TestCase):
    def setUp(self):
        for mock in (patch("pc_sound.sources", return_value=[]), patch("pc_sound.Recorder")):
            mock.start()
            self.addCleanup(mock.stop)
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.top = Path(t.name)
        self.out = self.top / "out"
        self.out.mkdir()
        self.app = QApplication.instance() or QApplication([])
        for form in (QSettings.NativeFormat, QSettings.IniFormat):
            QSettings.setPath(form, QSettings.UserScope, str(self.top / "prefs"))
        picture = self.top / "picture.jpg"
        QImage(60, 40, QImage.Format_RGB32).save(str(picture))
        tools = []
        for name, text in (("burst", BURST), ("folder", FOLDER)):
            tools.append(self.top / name)
            tools[-1].write_text(text)
            tools[-1].chmod(0o755)
        for p in (patch.dict(os.environ, PICTURE=str(picture)), patch.object(n, "programs", return_value=tools),
                  patch.object(n, "room")):
            p.start()
            self.addCleanup(p.stop)
        self.photos = {f"IMGL{i}.CR2": bytes([i]) * 70000 for i in range(1, 5)}

    def merge(self, **kw):
        m = n.Merge(self.out, **kw)
        m.start()
        m.join(30)
        self.assertFalse(m.is_alive())
        return m

    def names(self):
        return sorted(p.name for p in self.out.iterdir())

    def test_lists(self):
        self.assertEqual(n.read_list(series(1, "A1.CR2", "A2.CR2").decode()), ["A1.CR2", "A2.CR2"])
        for bad in ("", "hello", "HDRPLUS 1\nshots 3\nshot A.CR2 1 2\n", "HDRPLUS 1\nshots 1\nshot ../A.CR2 1 2\n"):
            with self.assertRaises(RuntimeError):
                n.read_list(bad)

    def test_choosing_files(self):
        for name, data in self.photos.items():
            (self.top / name).write_bytes(data)
        (self.top / "HDR_0001.TXT").write_bytes(series(1, "IMGL3.CR2", "imgl4.cr2"))
        (self.top / "NSGT0002.MLV").write_bytes(b"x")
        one, = n.chosen([self.top / "HDR_0001.TXT"])
        self.assertEqual([p.name for p in one.files], ["IMGL3.CR2", "IMGL4.CR2"])
        silent, photos = n.chosen([self.top / x for x in ("IMGL2.CR2", "NSGT0002.MLV", "IMGL1.CR2")])
        self.assertEqual((silent.name, [p.name for p in photos.files]), ("NSGT0002", ["IMGL1.CR2", "IMGL2.CR2"]))
        self.assertIn("silent", str(silent))
        for wrong in (["IMGL1.CR2"], [f"X{i}.CR2" for i in range(101)]):
            with self.assertRaises(RuntimeError):
                n.chosen([self.top / x for x in wrong])
        (self.top / "IMGL4.CR2").unlink()
        with self.assertRaisesRegex(RuntimeError, "IMGL4|imgl4"):
            n.chosen([self.top / "HDR_0001.TXT"])

    def test_card(self):
        files = {f"IMG_{i}.JPG": b"x" for i in range(40)}
        files |= self.photos | {"HDR_0001.TXT": series(1, "IMGL1.CR2", "IMGL2.CR2"), "HDR_0002.TXT": series(2, "IMGL3.CR2", "GONE.CR2"),
                                "NSGT0003.MLV": b"m" * 9, "NSGT0003.M00": b"n" * 5, "NSGT_0004.MLV": b"o"}
        card = Card(files)
        sets, notes = n.on_cards(card)
        self.assertEqual([s.name for s in sets], ["NSGT_0004", "NSGT0003", "HDR_0001"])
        self.assertRegex(notes[0], "HDR_0002.TXT: GONE.CR2")
        here = n.fetch(card, sets, self.out, threading.Event(), lambda text: None)
        self.assertEqual(sorted(p.name for p in (self.out / "HDR_0001").iterdir()), ["HDR_0001.TXT", "IMGL1.CR2", "IMGL2.CR2"])
        self.assertEqual((self.out / "NSGT0003/NSGT0003.M00").read_bytes(), b"n" * 5)
        self.assertEqual([p.read_bytes() for p in here[2].files], [self.photos["IMGL1.CR2"], self.photos["IMGL2.CR2"]])
        self.assertEqual([p.name for p in here[1].files], ["NSGT0003.MLV"])
        before = len(card.reads)
        (self.out / "HDR_0001/IMGL2.CR2").write_bytes(b"short")
        n.fetch(card, sets, self.out, threading.Event(), lambda text: None)
        self.assertEqual(len(card.reads) - before, 2)            # only the short photo again, in two pieces
        self.assertEqual(card.closed, len(card.handles))
        stop = threading.Event()
        stop.set()
        with self.assertRaisesRegex(RuntimeError, "Stopped"):
            n.fetch(card, sets, self.out, stop, lambda text: None)

    def test_merge(self):
        for name, data in self.photos.items():
            (self.top / name).write_bytes(data)
        chosen = n.chosen([self.top / x for x in self.photos])
        m = self.merge(sets=chosen)
        self.assertEqual(self.names(), ["HDR_IMGL1.DNG", "HDR_IMGL1.DNG.JPG"])
        self.assertIn("merged 4 of 4 shots", m.messages[0][0])
        (self.out / "HDR_IMGL1.DNG").write_bytes(b"mine")
        self.assertIn("exists already", self.merge(sets=chosen).messages[0][0])
        self.assertEqual((self.out / "HDR_IMGL1.DNG").read_bytes(), b"mine")
        for x in ("BAD1.CR2", "BAD2.CR2"):
            (self.top / x).write_bytes(b"?")
        m = self.merge(sets=n.chosen([self.top / "BAD1.CR2", self.top / "BAD2.CR2"]))
        self.assertTrue(m.messages[0][1])
        self.assertIn("not part of this burst", m.messages[0][0])
        self.assertEqual(len(self.names()), 2)

    def test_folder_and_stop(self):
        (self.out / "HDR_OLD.DNG").write_bytes(b"old")
        with patch.dict(os.environ, SLOW="1"):
            m = n.Merge(self.out, source=self.top)
            m.start()
            end = time.monotonic() + 10
            while not (self.out / "HDR_B.DNG").exists() and time.monotonic() < end:
                time.sleep(.01)
            time.sleep(.1)
            m.stop()
            m.join(5)
        self.assertFalse(m.is_alive())
        self.assertEqual(self.names(), ["HDR_A.DNG", "HDR_A.DNG.JPG", "HDR_OLD.DNG"])     # the unfinished one is gone
        for f in ("HDR_A.DNG", "HDR_A.DNG.JPG"):
            (self.out / f).unlink()
        (self.top / "NSGT0001.MLV").write_bytes(b"x")
        os.truncate(self.top / "NSGT0001.MLV", 30 * 54_780_416)       # 30 frames, takes no space
        m = self.merge(source=self.top)
        self.assertEqual(n.room.call_args.args[1] // n.SCRATCH, 31)
        self.assertIn("2 series found: 2 merged. 1 photos", m.messages[-1][0])
        self.assertEqual(len(m.saved), 2)

    def window(self, card):
        w = MainWindow("fake", "control", software=True)
        self.addCleanup(w.close)
        w.folder.setText(str(self.out))
        def go(until, seconds=60):
            end = time.monotonic() + seconds
            while not until() and time.monotonic() < end:
                self.app.processEvents()
                time.sleep(.005)
            self.assertTrue(until(), w.history.toPlainText())
        self.assertTrue(w.night.files.isEnabled())
        self.assertFalse(w.night.camera.isEnabled())
        w.connection.click()
        go(lambda: w.session and not w.job)
        self.assertTrue(w.night.camera.isEnabled())
        real, night_find, night_fetch = w.session, n.on_cards, n.fetch
        with patch.object(night_panel.ChooseSets, "exec", lambda d: QDialog.Accepted), \
                patch.object(n, "on_cards", lambda s: night_find(card)), \
                patch.object(n, "fetch", lambda s, *a: night_fetch(card, *a)):
            w.night.from_camera()
            go(lambda: w.night.merge or w.night.copying)
            self.assertFalse(w.night.files.isEnabled())
            go(lambda: not w.job and not w.night.busy())
        self.assertIs(w.session, real)
        self.assertEqual(w.source.text(), "NIGHT SIGHT", w.history.toPlainText())
        self.assertFalse(w.monitor.image.isNull())
        return w

    def test_window(self):
        self.window(Card(self.photos | {"HDR_0001.TXT": series(1, *self.photos)}))
        self.assertEqual(self.names(), ["HDR_0001", "HDR_IMGL1.DNG", "HDR_IMGL1.DNG.JPG"])

    def test_dialog(self):
        sets = [n.Set(f"HDR_{i}", [("A.CR2", 30_000_000)] * 4, "cf", "/DCIM/100EOS5D") for i in range(2)]
        d = night_panel.ChooseSets(None, sets, self.out)
        self.assertEqual([s.name for s in d.chosen()], ["HDR_0"])
        self.assertEqual(d.list.item(0).text(), "HDR_0   ·   4 shots   ·   120 MB   ·   CF card")
        d.list.item(1).setCheckState(Qt.Checked)
        self.assertEqual(len(d.chosen()), 2)

    @unittest.skipUnless(os.getenv("NIGHT_SIGHT_PHOTOS"), "needs real photos")
    def test_real_photos(self):
        patch.stopall()
        photos = Path(os.environ["NIGHT_SIGHT_PHOTOS"])
        w = self.window(Card({p.name: p.read_bytes() for p in sorted(photos.iterdir())}))
        w.resize(1280, 810)
        w.grab().save(os.environ["NIGHT_SIGHT_PHOTOS_SHOT"])
        print(w.history.toPlainText())


if __name__ == "__main__":
    unittest.main()
