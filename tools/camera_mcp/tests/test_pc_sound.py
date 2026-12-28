"""A microphone and a camera running on different clocks, with no sound server."""
import io
import json
import struct
import subprocess
import tempfile
import threading
import time
import unittest
import wave
from pathlib import Path
from unittest.mock import patch

import numpy as np

import pc_sound as sound

RATE = 48000
CAMERA = 1.000060
MIC = .999920
ZERO = 12345.


class Files(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir="/tmp")
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name)
        self.wav = self.top / "TAKE.sound.wav"
        self.info = self.wav.with_suffix(".json")
        self.pic = self.top / "TAKE.LJ2.json"
        self.out = self.top / "OUT.wav"


class Alignment(Files):
    def movie(self, seconds, block=1, lead=0, lost=()):
        rng = np.random.default_rng(817)
        rows = []
        clicks = []
        for i in range(-lead, seconds * 25 // block):
            if i in lost:
                continue
            t = i * block / 25
            stamp = round((t - seconds / 2) * CAMERA * 1e6) % 2**32
            jitter = .3 if i % 113 == 7 else rng.exponential(.009)
            pc = round((ZERO + t + .045 + jitter) * 1e9)
            rows.append([i + lead, pc, stamp])
            if i >= 0 and i % 19 == 1:
                clicks.append(t)
        data = dict(rows=rows, summary=dict(frames=(len(rows) - lead) * block))
        if block > 1:
            data["fast"] = [len(rows), block, 0, 2500, 1]
        self.pic.write_text(json.dumps(data))
        return clicks

    def audio(self, seconds, clicks=(), channels=1, start=-.4, gap=False, late=False, tone=False):
        rate = RATE * MIC
        count = round(seconds * rate)
        split = RATE * 5

        def pause(n):
            return .7 if gap and n >= split else 0

        anchors = []
        for n in range(960, count, RATE // 2):
            t = start + n / rate + pause(n)
            if late and n == RATE * 2 + 960:
                t += .3
            anchors.append([n, round((ZERO + t + .030) * 1e9), 30000])
        self.info.write_text(json.dumps(dict(anchors=anchors, silent=not clicks and not tone,
                                             clipped=0, samples=count, channels=channels, rate=RATE)))
        with wave.open(str(self.wav), "wb") as f:
            f.setparams((channels, 2, RATE, count, "NONE", ""))
            indices = [round((t - start - pause((t - start) * rate)) * rate) for t in clicks]
            for first in range(0, count, RATE):
                a = np.full((min(RATE, count - first), channels), 1000 if gap else 0, "<i2")
                if tone:
                    t = (np.arange(len(a)) + first) / rate + start
                    a[:, 0] = np.rint(20000 * np.sin(2 * np.pi * 1000 * t))
                for index in indices:
                    if first <= index < first + len(a):
                        a[index - first, -1] = 30000
                f.writeframesraw(a.tobytes())

    def align(self):
        return sound.align(self.pic, self.wav, self.out, delay_us=45000)

    def check_clicks(self, clicks, channels, seconds, tolerance_ms=2):
        with wave.open(str(self.out), "rb") as f:
            self.assertEqual((f.getnchannels(), f.getframerate(), f.getsampwidth()), (channels, RATE, 2))
            self.assertAlmostEqual(f.getnframes(), seconds * CAMERA * RATE, delta=1)
            for t in clicks:
                center = round(t * CAMERA * RATE)
                f.setpos(center - 480)
                a = np.frombuffer(f.readframes(960), "<i2").reshape(-1, channels)
                self.assertGreater(a[:, -1].max(), 15000, t)
                self.assertLess(abs(a[:, -1].argmax() - 480), tolerance_ms * 48, t)
                if channels == 2:
                    self.assertFalse(a[:, 0].any())

    def test_noisy_reads(self):
        for seconds, tolerance in [(300, 2), (10, 5)]:
            with self.subTest(seconds=seconds):
                clicks = self.movie(seconds)
                self.audio(seconds + 1, clicks)
                blocks = (seconds + 1) * 50
                rng = np.random.default_rng(123)
                t = np.arange(1, blocks + 1) / (50 * MIC)
                jitter = rng.uniform(0, .010, blocks)
                jitter[103::517] = .200
                arrival = np.maximum.accumulate(t + jitter)
                wander = .005 + .020 * np.maximum(0, 1 - t / 15)
                queued = rng.random(blocks) * wander + arrival - t
                latency = 30000 + np.floor(queued / .005).astype(int) * 5000
                stream = Stream(blocks, fail=True)
                stream.latency_us = lambda: int(latency[stream.n - 1])
                mic = sound.Recorder("mic", None, lambda: round((ZERO - .4 + .030 +
                                     arrival[stream.n - 1]) * 1e9), stream)
                mic.record()
                anchors = mic.stop()["anchors"]
                self.assertEqual(len(anchors), blocks // 25)
                self.info.write_text(json.dumps(dict(anchors=anchors)))
                report = self.align()
                self.assertEqual(report["sound_latency_ms"], 30)
                self.assertEqual(report["gaps"], 0)
                self.check_clicks(clicks, 1, seconds, tolerance)
                self.out.unlink()

    def test_camera_clock(self):
        """The arrival of the frames is unknown here, the camera's status answers tell its clock."""
        for seconds, block, answers in [(60, 1, [-8, -3.3, -1.7, -.9, 60.8, 61.5]), (600, 1, [-2.2, -1.1]), (20, 5, [-1.5, 21])]:
            with self.subTest(seconds=seconds):
                clicks = self.movie(seconds, block=block)
                self.audio(seconds + 1, clicks)
                data = json.loads(self.pic.read_text())
                rng = np.random.default_rng(5)
                data["clock"] = []
                for t in answers:
                    before, after = rng.uniform(.001, .012, 2)
                    ms = int((t - seconds / 2) * CAMERA * 1e6 % 2**32) // 1000
                    data["clock"].append([round((ZERO + t - before) * 1e9), ms, round((ZERO + t + after) * 1e9)])
                data["summary"].update(shutter_us=10000, readout_us=50000)      # together: shown when it is stamped
                self.pic.write_text(json.dumps(data))
                report = sound.align(self.pic, self.wav, self.out)
                self.assertEqual(report["warnings"], [])
                self.assertAlmostEqual(report["clock"]["arrival_ms"], 45, delta=9)
                self.check_clicks(clicks, 1, seconds, 9)
                self.out.unlink()
                data["clock"] = [[a + 2 * 10**9, ms, b + 2 * 10**9] for a, ms, b in data["clock"]]
                report = sound.align(data, self.wav, self.out)
                self.assertIn("uncertain", report["warnings"][-1])
                self.out.unlink()

    def test_missing_threshold(self):
        rows = [[i, round((ZERO + .045 + i / 25) * 1e9), i * 40000] for i in range(50)]
        self.pic.write_text(json.dumps(dict(rows=rows, summary=dict(frames=50))))
        for missing in (960, 961):
            self.audio((2 * RATE - missing) / (RATE * MIC), start=.010)
            report = self.align()
            self.assertEqual("Parts of the picture have no sound." in report["warnings"], missing > 960)
            self.out.unlink()

    def test_five_minutes(self):
        for block, channels in [(1, 1), (5, 2)]:
            with self.subTest(block=block):
                clicks = self.movie(300, block, lead=6, lost=(9, 24, 25, 82))
                self.audio(301, clicks, channels)
                report = self.align()
                self.assertEqual(report["frames"], 7500 - block * 4)
                self.assertAlmostEqual(report["camera_ppm"], 60, delta=3)
                self.assertAlmostEqual(report["sound_ppm"], -80, delta=.01)
                self.assertFalse(report["warnings"])
                self.check_clicks(clicks, channels, 300)
                self.out.unlink()

    def test_gap_and_late_anchor(self):
        clicks = [t for t in self.movie(12) if not 4.3 < t < 5.6]
        self.audio(13, clicks, gap=True, late=True)
        report = self.align()
        self.assertEqual(report["gaps"], 1)
        self.assertIn("Parts of the picture have no sound.", report["warnings"])
        self.check_clicks(clicks, 1, 12)
        with wave.open(str(self.out), "rb") as f:
            f.setpos(round(4.2 * RATE))
            a = np.frombuffer(f.readframes(2 * RATE), "<i2")
            self.assertGreater(a[0], 900)
            self.assertGreater(a[-1], 900)
            # Each end rounds independently to the output sample grid.
            expected = .7 * (1 + report["camera_ppm"] / 1e6) * RATE
            self.assertAlmostEqual(np.count_nonzero(a == 0), expected, delta=1)

    def test_one_late_anchor(self):
        self.movie(8)
        self.audio(9, tone=True)
        self.align()
        with wave.open(str(self.out), "rb") as f:
            reference = np.frombuffer(f.readframes(f.getnframes()), "<i2").astype(int)
        self.out.unlink()
        self.audio(9, tone=True, late=True)
        self.assertEqual(self.align()["gaps"], 0)
        with wave.open(str(self.out), "rb") as f:
            actual = np.frombuffer(f.readframes(f.getnframes()), "<i2")
        self.assertLessEqual(np.max(np.abs(reference - actual)), 1)

    def test_uncertain_timing(self):
        self.movie(12)
        data = json.loads(self.pic.read_text())
        for row in data["rows"][100:175]:
            row[1] += 80000000
        self.audio(13)
        report = sound.align(data, self.wav, self.out, 45000)
        self.assertGreater(report["fit_ms"], 75)
        self.assertTrue(any("20 ms" in w for w in report["warnings"]))

    def test_tone(self):
        self.movie(8)
        self.audio(9, tone=True, late=True)
        report = self.align()
        self.assertEqual(report["gaps"], 0)
        with wave.open(str(self.out), "rb") as f:
            a = np.frombuffer(f.readframes(f.getnframes()), "<i2").astype(float)
        # Fit only amplitude and phase. Frequency follows the measured camera clock.
        phase = np.arange(len(a)) * (2 * np.pi * 1000 / RATE) / (1 + report["camera_ppm"] / 1e6)
        basis = np.array([np.cos(phase), np.sin(phase)])
        fit = np.linalg.solve(basis @ basis.T, basis @ a) @ basis
        self.assertLess(np.mean((a - fit)**2) / np.mean(a**2), 1e-6)
        self.assertAlmostEqual(np.count_nonzero(np.diff(a > 0)) / (2 * report["seconds"]), 1000, delta=.3)

    def test_short_silent_sound(self):
        self.movie(2)
        self.audio(1, start=.4)
        data = json.loads(self.info.read_text())
        data["error"] = "Disk full"
        self.info.write_text(json.dumps(data))
        report = self.align()
        self.assertTrue(report["silent"])
        self.assertEqual(report["camera_ppm"], 0)
        self.assertAlmostEqual(report["missing_start_ms"], 400, delta=4)
        self.assertAlmostEqual(report["missing_end_ms"], 600, delta=4)
        self.assertEqual(len(report["warnings"]), 3)
        with wave.open(str(self.out), "rb") as f:
            self.assertFalse(any(f.readframes(f.getnframes())))

    def test_bad_take(self):
        self.movie(4, 5)
        self.audio(2, start=10)
        with self.assertRaisesRegex(ValueError, "overlap"):
            self.align()
        self.assertEqual(set(self.top.iterdir()), {self.pic, self.wav, self.info})
        data = json.loads(self.pic.read_text())
        for count in (0, 96, 105):
            data["summary"]["frames"] = count
            with self.assertRaisesRegex(ValueError, "frame count"):
                sound.align(data, self.wav, self.out)
        with self.assertRaisesRegex(ValueError, "rows"):
            sound.align({}, self.wav, self.out)
        self.out.write_bytes(b"original")
        with self.assertRaises(FileExistsError):
            self.align()
        self.assertEqual(self.out.read_bytes(), b"original")


class CameraSound(Files):
    def room(self, seconds, offset, kind="", lost=()):
        rng = np.random.default_rng(724)
        slope = 1.000035
        stamp = 2**32 - 600000
        rows = [[i, round((ZERO + .080 + slope * i / 25) * 1e9),
                 (stamp + i * 40000) % 2**32] for i in range(25 * seconds)]
        sidecar = dict(rows=rows, summary=dict(frames=len(rows), exposure_us=-4000))
        n = seconds * RATE
        t = np.arange(n) / RATE
        voice = rng.normal(size=n) * np.maximum(0, np.sin(14*t) + .3)
        camera = np.convolve(voice, [.2, .5, .3], "same") * 5000 + rng.normal(0, 300, n)
        echoes = np.zeros(960)      # a room: the microphone hears the walls as loud as the speaker
        echoes[[0, 130, 310, 420, 600, 900]] = .5, -.45, .5, .4, -.35, .3
        desk = np.convolve(voice, echoes)[:len(voice)] * (900 + 500*np.sin(5*t))
        if kind == "tone":
            camera = desk = 4000 * np.sin(2 * np.pi * 443 * t)
        if kind == "silent":
            camera.fill(0)
        if kind == "noise":
            desk.fill(0)
        self.camera = self.top / "TAKE.audf"
        with self.camera.open("wb") as f:
            for i, chunk in enumerate(np.split(camera, seconds * 5)):
                if i in lost:
                    continue
                us = stamp + 200000*i + int(rng.integers(-800, 801))
                f.write(struct.pack("<4sIQII4x", b"AUDF", 28 + 2*len(chunk), us, i, 4))
                f.write(chunk.astype("<i2").tobytes())
        at = np.arange(n + RATE) / RATE - .5 - offset / 1000
        mic = np.interp(at / slope, t, desk, left=0, right=0)
        noise = rng.normal(0, 160, (len(mic), 2))
        noise[:, 1] += mic
        with wave.open(str(self.wav), "wb") as f:
            f.setparams((2, 2, RATE, 0, "NONE", ""))
            f.writeframes(noise.astype("<i2").tobytes())
        anchors = [[i, round((ZERO - .5 + i / RATE) * 1e9), 0] for i in range(0, len(mic), RATE)]
        self.info.write_text(json.dumps(dict(anchors=anchors)))
        return sidecar

    def test_offsets(self):
        for seconds, offset in [(2, -250), (6, 0), (18, 180), (18, 460)]:
            with self.subTest(offset=offset):
                data = self.room(seconds, offset, lost=(4,))
                report = sound.align(data, self.wav, self.out, camera_sound=self.camera)
                match = report["camera_sound"]
                self.assertFalse(report["warnings"])
                self.assertAlmostEqual(match["offset_ms"], offset, delta=8)
                self.assertLessEqual(match["spread_ms"], 5)
                self.assertEqual(report["delay_us"], 24000)
                with wave.open(str(self.out)) as f:
                    self.assertEqual(f.getnframes(), seconds * RATE)
                    output = np.frombuffer(f.readframes(RATE), "<i2")[1::2]
                with wave.open(str(self.wav)) as f:
                    f.setpos(round((.5 + offset / 1000 - .024) * RATE))
                    expected = np.frombuffer(f.readframes(RATE), "<i2")[1::2]
                self.assertLess(abs(sound.peak(expected, output[:, None])), 2)
                self.out.unlink()

    def test_fallback(self):
        for kind in ("tone", "noise", "silent"):
            with self.subTest(kind=kind):
                data = self.room(3, 180, kind)
                report = sound.align(data, self.wav, self.out, camera_sound=self.camera)
                self.assertIsNone(report["camera_sound"])
                self.assertIn("has not been measured", report["warnings"][0])
                self.assertEqual(report["delay_us"], 80000)
                self.out.unlink()

    def test_half_hour(self):
        # Repeat a short recording without building either long file.
        pcm = np.random.default_rng(8).integers(-3000, 3000, RATE * 10, dtype="<i2")
        size = 24 + 19200

        class Camera(io.BytesIO):
            def read(self, count):
                i = self.tell() // size
                if i >= 9000:
                    return b""
                self.seek(count, 1)
                if count == 24:
                    return struct.pack("<4sIQII", b"AUDF", size, i * 200000, i, 0)
                return pcm.reshape(50, -1)[i % 50].tobytes()

        class Mic:
            def getnchannels(self):
                return 1

            def setpos(self, pos):
                self.pos = pos

            def readframes(self, count):
                return pcm.take(np.arange(self.pos, self.pos + count) - 8640, mode="wrap").tobytes()

        start = time.monotonic()
        result = sound.match_sound(Camera(), Mic(), [(0, 1800 * RATE, 0, 1)], 0, 0, 1)
        self.assertLess(time.monotonic() - start, 10)
        self.assertEqual(result["windows"], [20, 20])
        self.assertAlmostEqual(result["offset_ms"], 180, delta=8)

    def test_consensus(self):
        self.room(22, 0)
        with self.camera.open("rb") as camera, wave.open(str(self.wav)) as mic:
            lines = [(0, mic.getnframes(), 0, 1)]
            for values in ([10, 41, 73], [10, None, 73], [10, 11, 73]):
                camera.seek(0)
                with patch.object(sound, "peak", side_effect=values):
                    match = sound.match_sound(camera, mic, lines, .5, 2**32 - 600000, 1)
                if values[1] == 11:
                    self.assertEqual(match["windows"], [2, 3])
                    self.assertEqual(match["offset_ms"], 10.5)
                else:
                    self.assertIsNone(match)

    def test_precedence(self):
        data = self.room(2, 180)
        data["clock"] = [[int(ZERO * 1e9), data["rows"][0][2] // 1000, int(ZERO * 1e9)]]
        for delay in (None, 0):
            report = sound.align(data, self.wav, self.out, delay, self.camera)
            self.assertIsNone(report["camera_sound"])
            self.assertEqual(bool(report["clock"]), delay is None)
            self.assertEqual(report["delay_us"], 24000 if delay is None else 0)
            self.out.unlink()


class Stream:
    def __init__(self, blocks, fail=False, hang=False):
        self.blocks, self.fail, self.hang = blocks, fail, hang
        self.n = 0
        self.waiting = threading.Event()
        self.closed = threading.Event()

    def read(self, size):
        if self.n == self.blocks:
            self.waiting.set()
            if self.fail:
                raise OSError("Microphone lost")
            if self.hang:
                self.closed.wait(10)
            else:
                time.sleep(.03)
        self.n += 1
        if self.n == 1:
            return b"\xff\x7f\x00\x80" + bytes(size - 4)
        return bytes(size)

    def latency_us(self):
        return 3000

    def close(self):
        self.closed.set()


class Recording(Files):
    def mic(self, stream, meter=False):
        return sound.Recorder(dict(name="mic", channels=1), None if meter else self.wav,
                              lambda: stream.n * 20000000, lambda: stream)

    def test_break_in_last_window(self):
        stream = Stream(70, fail=True)
        mic = self.mic(stream, meter=True)
        mic.clock = lambda: stream.n * 20000000 + (100000000 if stream.n > 57 else 0)
        mic.record()
        report = mic.stop()
        lines, _ = sound.pieces(report["anchors"], report["samples"])
        self.assertEqual([line[0] for line in lines], [0, 57 * sound.BLOCK])

    def test_header_and_levels(self):
        stream = Stream(60)
        mic = self.mic(stream)
        mic.start()
        self.addCleanup(mic.stop)
        self.assertTrue(stream.waiting.wait(1))
        with wave.open(str(self.wav), "rb") as f:
            self.assertEqual(f.getnframes(), RATE)
            self.assertEqual(f.readframes(2), b"\xff\x7f\x00\x80")
        self.assertEqual(mic.level(), (-60, -60, False))
        report = mic.stop()
        self.assertEqual(report, mic.stop())
        self.assertEqual(report, json.loads(self.info.read_text()))
        self.assertEqual(report["clipped"], 2)
        self.assertEqual(report["anchors"], [[960, 20000000, 3000], [24960, 520000000, 3000],
                                             [48960, 1020000000, 3000]])
        with wave.open(str(self.wav), "rb") as f:
            self.assertEqual(f.getnframes(), report["samples"])
        with self.assertRaises(FileExistsError):
            self.mic(Stream(1)).start()

    @patch("pc_sound.subprocess.Popen")
    def test_stream_pipe(self, popen):
        child = popen.return_value
        child.stdout = io.BytesIO(struct.pack("<qQ", 20000000, 3000) + bytes(3840))
        child.stderr = io.BytesIO(b"Microphone lost")
        mic = sound.Recorder(dict(name="mic", channels=6), self.wav)
        mic.start()
        mic.thread.join(1)
        report = mic.stop()
        self.assertEqual(report["channels"], 2)
        self.assertEqual(report["anchors"], [[960, 20000000, 3000]])
        self.assertTrue(report["silent"])
        self.assertIn("lost", report["error"])
        child.kill.assert_called_once()

    def test_lost(self):
        stream = Stream(7, fail=True)
        mic = self.mic(stream)
        mic.start()
        self.assertTrue(stream.closed.wait(1))
        self.assertIn("lost", mic.stop()["error"])
        with wave.open(str(self.wav), "rb") as f:
            self.assertEqual(f.getnframes(), 7 * 960)

    def test_full_disk(self):
        write = wave.Wave_write.writeframesraw

        def limited(wav, data):
            if wav.tell() >= 5 * 960:
                raise OSError("Disk full")
            write(wav, data)

        stream = Stream(10)
        mic = self.mic(stream)
        with patch.object(wave.Wave_write, "writeframesraw", limited):
            mic.start()
            self.assertTrue(stream.closed.wait(1))
        report = mic.stop()
        self.assertIn("Disk full", report["error"])
        with wave.open(str(self.wav), "rb") as f:
            self.assertEqual(f.getnframes(), 5 * 960)

    def test_no_data(self):
        for stream in (Stream(0, fail=True), Stream(0, hang=True)):
            mic = self.mic(stream)
            with self.assertRaises(RuntimeError):
                mic.start()
            self.assertTrue(stream.closed.wait(.5))
            self.assertFalse(list(self.top.iterdir()))

    def test_hang(self):
        stream = Stream(1, hang=True)
        mic = self.mic(stream)
        mic.start()
        self.assertTrue(stream.waiting.wait(1))
        start = time.monotonic()
        report = mic.stop()
        self.assertLess(time.monotonic() - start, 2.1)
        self.assertEqual(report["samples"], 960)
        self.assertTrue(report["error"])
        self.assertTrue(stream.closed.wait(.5))

    def test_meter(self):
        mic = self.mic(Stream(1), meter=True)
        mic.start()
        rms, peak, silent = mic.level()
        self.assertFalse(silent)
        self.assertAlmostEqual(peak, 0)
        self.assertAlmostEqual(rms, -26.81, delta=.02)
        mic.stop()
        self.assertFalse(list(self.top.iterdir()))

    @patch("pc_sound.subprocess.check_output")
    def test_sources(self, run):
        run.return_value = json.dumps([dict(name="out.monitor", mute=True, sample_specification="s16le 2ch 48000Hz"),
                                       dict(name="mic", description="Desk", sample_specification="float32le 1ch 44100Hz")])
        mic, monitor = sound.sources()
        self.assertTrue(monitor["monitor"])
        self.assertTrue(monitor["muted"])
        self.assertEqual(mic, dict(name="mic", description="Desk", channels=1, rate=44100, muted=False, monitor=False))
        run.return_value = "mic\n"
        self.assertEqual(sound.default_source(), "mic")
        run.side_effect = subprocess.CalledProcessError(1, "pactl")
        self.assertEqual(sound.default_source(), "")
        with self.assertRaises(RuntimeError):
            sound.sources()
