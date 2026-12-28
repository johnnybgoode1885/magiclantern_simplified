"""Desktop recording paths. Never open a second USB owner."""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import json
import struct
from pathlib import Path
from queue import Full, Queue
import shutil
import threading
import time
import numpy as np
import pc_sound

from .preview import raw_monitor, lossless_monitor
from .scopes import SoundMeter
from .rawusb_session import stream, mirror, RawUsbSession, SharedPTP

RESERVE = 256 << 20


class TestSource:
    """Synthetic PTP frames for an explicitly selected simulator session."""
    def __init__(self):
        self.n = 0
        x = np.linspace(4088, 12280, stream.WIDTH, dtype="<u2")
        self.pattern = np.broadcast_to(x, (stream.HEIGHT, stream.WIDTH))

    def call(self, op, page):
        if page == stream.START:
            self.last_params = stream.MAGIC
        elif page == stream.STOP:
            self.last_params = (stream.STOP,)
        else:
            time.sleep(1 / stream.FPS)
            self.n += 1
            buf = np.roll(self.pattern, self.n * 20, axis=1).tobytes()
            self.last_params = (page, self.n, self.n * stream.PERIOD, 100, stream.fingerprint(buf))
            return stream.OK, buf
        return stream.OK, b""


class Take:
    def __init__(self, directory, lossless=False, simulate=False, usb_only=False, sound=None):
        if not directory.strip():
            raise ValueError("Choose a destination folder")
        self.directory = Path(directory).expanduser().resolve()
        self.usb_only = usb_only
        self.lossless = lossless = lossless or usb_only
        self.simulate = simulate
        prefix = "SIM_" if simulate else "EOS_"
        self.path = self.directory / (prefix + time.strftime("%Y%m%d_%H%M%S") +
                                      (".MLV" if lossless else ".raw"))
        self.stop = threading.Event()
        self.latest = deque(maxlen=1)
        self.last = 0
        self.low_disk = False
        self.geometry = None
        self.phase = "Preparing USB"
        self.decoder = Path(__file__).parent / "build" / "lj92"
        self.monitor_error = "" if self.decoder.is_file() else "Build preview with make preview"
        self.decoded = deque(maxlen=1)
        self.scope = None
        self.source = sound if lossless else None
        self.times = []
        self.camera_audio = None
        self.sound = SoundMeter()
        self.sound_blocks = deque()     # filled here, read by the window
        self.next_decode = 0
        self.decode_job = None
        self.card = None
        self.cancel = threading.Event()

    def progress(self, frames, size, skips=None, frame=None):
        now = time.monotonic()
        if now - self.last < 0.15:
            return
        self.last = now
        if shutil.disk_usage(self.directory).free < RESERVE:
            self.low_disk = True
            self.cancel.set()
            self.stop.set()
        self.latest.append((frames, size, skips, raw_monitor(frame) if frame else None))

    def run(self, session, limit=0):
        if not self.directory.is_dir() or shutil.disk_usage(self.directory).free < RESERVE + stream.SIZE:
            raise RuntimeError("Choose an existing folder with at least 260 MiB free")
        if self.path.exists() or self.path.is_symlink():
            raise FileExistsError(self.path)
        if self.simulate:
            if self.lossless:
                from .simulated import MirrorSource
                return self.mirror_take(MirrorSource(self.stop))
            transport = TestSource()
            limit = min(limit or 25, 25)
        else:
            if self.usb_only:
                # Never change USB service, menu configuration or camera REC.
                transport = session.ptp if isinstance(session, RawUsbSession) else SharedPTP(session.tx)
                try:
                    return self.mirror_take(transport)
                finally:
                    # A take makes no MCP calls, so a long one outlives the lease.
                    if hasattr(session, "renew"):
                        try:
                            session.renew()
                        except Exception as error:
                            session._note(f"lease not renewed: {error}")
            if not isinstance(session, RawUsbSession):
                if self.lossless:
                    self.card = session
                    for menu, entry, allowed in [("Movie", "RAW video", (1,)),
                                                  ("RAW video", "1080p format", (1,2,3,4,5,6)),
                                                  ("RAW video", "RAW card", (1,)),
                                                  ("RAW video", "Pre-record", (0,))]:
                        if session.invoke("ml_menu_get", menu=menu, entry=entry)["value"] not in allowed:
                            raise RuntimeError("Enable ML RAW, choose lossless, Canon’s card and pre-record off")
                raw = RawUsbSession()
                raw.ptp = SharedPTP(session.tx)
                session = raw
            state = session.set_mode("raw")
            if not state["movie_mode"] or not state["live_view"] or any(
                    state[k] for k in ("recording", "recording_custom", "streaming", "mounted")):
                raise RuntimeError("Use idle movie Live View with menus closed")
            transport = session.ptp
        if self.lossless:
            if state["resolution_code"] != 0 or state["fps_code"] != 25:
                raise RuntimeError("Lossless mirror requires Canon 1080p25")
            report = self.mirror_take(transport)
        else:
            def received(frame, skips):
                self.progress(frame.sequence, frame.sequence * stream.SIZE, skips, frame)
            report = stream.receive(transport, self.path, limit, self.stop, progress=received)
            self.phase = "Checking frame hashes"
            report.update(stream.verify(self.path))
        if self.low_disk:
            report["warning"] = "Stopped early due to low free space"
        return report

    def decode(self, block):
        try:
            image, self.scope = lossless_monitor(self.decoder, block, self.geometry)
            self.decoded.append(image)
        except Exception as error:
            self.monitor_error = f"Preview unavailable · {error}"

    def block(self, frames, size, data):
        if data[:4] == b"MLVI":
            offset = mirror.ingest.MLVI.size
            if data[offset:offset+4] != b"RAWI":
                raise ValueError("Missing mirror RAWI")
            w, h, _, _, _, _, _, _, _, black, white = struct.unpack_from("<HH9i", data, offset+16)
            if (w, h) not in mirror.ingest.RASTERS:
                raise ValueError("Unsupported lossless raster")
            self.geometry = w, h, black, white
            self.phase = "REC   /   USB ONLY" if self.usb_only else "Receiving MLV"
        elif data[:4] == b"VIDF":
            if self.source:
                arrival = time.monotonic_ns()
                stamp, number = struct.unpack_from("<I4xI", data, 8)
                self.times.append([number, arrival, stamp])
            if (not self.monitor_error and time.monotonic() >= self.next_decode
                    and (not self.decode_job or self.decode_job.done())):
                self.next_decode = time.monotonic() + 0.08
                self.decode_job = self.pool.submit(self.decode, data)
        elif data[:4] == b"AUDF":
            if self.camera_audio is not None:
                try:
                    self.camera_audio.put_nowait(bytes(data))
                except Full:
                    self.camera_audio = None
            self.sound_blocks.append(bytes(data[24 + struct.unpack_from("<I", data, 20)[0]:]))
        self.progress(frames, size)

    def mirror_take(self, transport):
        if not self.source:
            return self.capture(transport)
        wav = self.path.with_suffix(".sound.wav")
        times = self.path.with_suffix(".times.json")
        info = wav.with_suffix(".json")
        audio = self.path.with_suffix(".audf")
        try:
            for path in (times, info, audio):
                if path.exists() or path.is_symlink():
                    raise FileExistsError(path)
            mic = pc_sound.Recorder(self.source, wav)
            mic.start()
        except Exception as error:
            report = self.capture(transport)
            report["sound_error"] = f"Could not start the microphone: {error}"
            return report

        queue = self.camera_audio = Queue(32)

        def write_audio():
            with audio.open("xb") as file:
                while (data := queue.get()) is not None:
                    file.write(data)

        report = {}
        with ThreadPoolExecutor(1) as writer:
            job = writer.submit(write_audio)
            try:
                report = self.capture(transport)
            finally:
                try:
                    while not job.done():
                        try:
                            queue.put(None, timeout=.1)
                            break
                        except Full:
                            pass
                    result = mic.stop()
                    job.result()
                    if report:
                        self.finish_sound(report, result, times, wav, audio)
                except Exception as error:
                    report["sound_error"] = f"{error}. Kept the available sound and timing files beside the video."
        return report

    def finish_sound(self, report, result, times, wav, audio):
        self.phase = "Matching sound to video"
        summary = dict(frames=report["frames"], mode=f'{report["width"]}x{report["height"]} {"usb" if self.usb_only else "mirror"}')
        with times.open("x") as file:
            json.dump(dict(summary=summary, rows=self.times), file)
        if result.get("error"):
            raise RuntimeError(result["error"])
        camera = audio if self.camera_audio is not None else None
        report["sound"] = pc_sound.align(times, wav, self.path.with_suffix(".wav"), camera_sound=camera)
        for path in (wav, wav.with_suffix(".json"), times, audio):
            path.unlink()

    def capture(self, transport):
        # Poll the mirror while MCP waits for the body. The shared wire lock
        # permits only one outstanding PTP command, including its response.
        start = finish = None
        def poll():
            nonlocal start, finish
            if self.usb_only:
                if self.stop.is_set() and not finish:
                    self.phase = "Finishing USB video and audio"
                    code, data = transport.call(mirror.OP, mirror.DRAIN)
                    if code != mirror.OK or data or transport.last_params != (mirror.DRAIN,):
                        raise RuntimeError("USB drain request refused")
                    finish = True
                return
            if not self.card:
                if self.geometry is None:
                    self.phase = "Armed · press REC on camera"
                return
            if start is None:
                if self.stop.is_set():
                    raise RuntimeError("Cancelled before REC")
                self.phase = "Starting ML RAW"
                start = self.pool.submit(self.card.invoke, "video_start", backend="ml_raw")
            if start.done():
                rec = start.result()
                if self.stop.is_set() and not finish:
                    self.phase = "Stopping camera · draining MLV"
                    finish = self.pool.submit(self.card.call_tool, "video_stop",
                                              {"recording_id": rec["recording_id"]})
                if finish and finish.done() and not finish.result()["ok"]:
                    self.phase = "Check card REC · stop on body if active"

        with ThreadPoolExecutor(max_workers=2) as self.pool:
            if self.usb_only:
                self.phase = "Starting USB-only RAW"
                report = mirror.capture(transport, self.path, self.cancel, progress=self.block,
                                        poll=poll, usb_only=True)
                if not finish and not self.simulate:
                    report["warning"] = "The camera ended this take, not the panel"
                return report
            event = self.cancel if self.card or self.simulate else self.stop
            report = mirror.capture(transport, self.path, event, progress=self.block, poll=poll)
            if start:
                report["card_start"] = start.result()
            if finish:
                report["card_stop"] = finish.result()
            elif start:
                report["card_stop"] = {"ok": False, "error": "Mirror ended without a PC stop receipt"}
            if self.monitor_error:
                report["preview"] = self.monitor_error
            return report
