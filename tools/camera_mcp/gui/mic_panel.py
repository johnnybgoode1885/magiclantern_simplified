"""PC microphone selection and a live meter, independent of the camera connection."""
from collections import deque
import threading
from concurrent.futures import ThreadPoolExecutor

from PySide6.QtCore import QRectF
from PySide6.QtGui import QPainter
from PySide6.QtWidgets import QWidget
import pc_sound

from .scopes import draw_level, FLOOR
from .widgets import button, combo, label, row


class Level(QWidget):
    levels = FLOOR, FLOOR

    def paintEvent(self, event):
        with QPainter(self) as painter:
            draw_level(painter, QRectF(0, 2, self.width(), 6), *self.levels)


class Listen:
    """The meter only appends a block. A slow output loses old blocks."""
    def __init__(self, meter):
        self.meter = meter
        self.output = None
        self.blocks = meter.tap = deque(maxlen=3)
        self.done = threading.Event()
        self.error = ""
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        try:
            output = self.output = pc_sound.Speaker(channels=self.meter.channels)
            try:
                while not self.done.is_set():
                    if not self.blocks:
                        self.done.wait(.003)
                        continue
                    if output.latency_us() > 200_000:
                        output.flush()
                        self.blocks.clear()
                    else:
                        output.write(self.blocks.popleft())
            finally:
                output.close()
        except Exception as error:
            self.error = str(error) or "Could not play the microphone."

    def stop(self):
        self.meter.tap = None
        self.done.set()
        if self.output is not None and hasattr(self.output, "abort"):
            self.output.abort()


class MicPanel:
    def __init__(self, window):
        self.w = window
        self.combo = combo([])
        self.combo.setAccessibleName("Microphone")
        self.combo.setToolTip("PC sound is recorded beside RAW video, matched to the camera’s clock. "
                              "Not for Canon movies yet.")
        self.bar = Level()
        self.bar.setFixedSize(150, 10)
        self.bar.setToolTip("Average sound level and peak. Red means close to clipping.")
        self.text = label("", "muted", True)
        self.text.setFixedWidth(166)
        self.text.setToolTip("Peak level in decibels. Turn down the microphone if it gets too loud.")
        self.listener = None
        self.listen = button("Listen", self.toggle, tip="Use headphones. A loudspeaker near the microphone causes echo.")
        self.listen.setCheckable(True)
        self.listen.setEnabled(False)
        self.row = row(label("Microphone"), self.combo, self.listen, self.bar, self.text)
        self.name = window.prefs.value("microphone", "")
        self.sources = {}
        self.io = ThreadPoolExecutor(1, thread_name_prefix="microphone")
        self.running = self.meter = self.starting = self.listing = None
        self.next_check = self.loud = 0
        self.populate()
        self.combo.currentIndexChanged.connect(self.choose)
        self.refresh()

    @property
    def source(self):
        return self.sources.get(self.name)

    def populate(self):
        c = self.combo
        c.blockSignals(True)
        c.clear()
        c.addItem("No PC sound", "")
        for s in sorted(self.sources.values(), key=lambda s: s["monitor"]):
            c.addItem(("Computer sound: " if s["monitor"] else "") + s["description"], s["name"])
        if self.name and not self.source:
            c.addItem(self.name + " (not found)", self.name)
        c.addItem("Refresh list")
        c.setCurrentIndex(c.findData(self.name))
        c.blockSignals(False)

    def refresh(self):
        if not self.listing:
            self.listing = self.io.submit(pc_sound.sources)
        self.retry = True

    def choose(self):
        name = self.combo.currentData()
        if name is None:
            self.combo.setCurrentIndex(self.combo.findData(self.name))
            self.refresh()
            return
        self.name = name
        self.w.prefs.setValue("microphone", name)
        self.restart()

    def switch(self, source):
        """Only the worker owns running, even when choices change during startup."""
        if self.running:
            old, self.running = self.running, None
            old.stop()
        if source:
            mic = pc_sound.Recorder(source, None)
            mic.start()
            self.running = mic
            return mic

    def toggle(self):
        if self.listen.isChecked() and self.meter and self.source:
            if not self.source["monitor"]:
                self.listener = Listen(self.meter)
                return
            self.w.log("Listening to computer sound would cause a feedback loop.")
        self.quiet()

    def quiet(self):
        if self.listener:
            self.listener.stop()
            self.listener = None
        self.listen.setChecked(False)

    def restart(self):
        self.quiet()
        self.listen.setEnabled(False)
        self.meter = None
        self.text.clear()
        self.bar.levels = FLOOR, FLOOR
        self.bar.update()
        self.loud = 0
        self.starting = self.io.submit(self.switch, self.source)

    def tick(self, now):
        if self.listing and self.listing.done():
            job, self.listing = self.listing, None
            self.next_check = now + 5
            try:
                items = job.result()
            except Exception as error:
                if self.retry:
                    self.w.log(error, True)
            else:
                before = self.source
                sources = {s["name"]: s for s in items}
                if self.retry or sources != self.sources:
                    self.sources = sources
                    self.populate()
                if self.retry or bool(before) != bool(self.source):
                    self.restart()
        if self.source and not self.listing and now >= self.next_check:
            self.listing = self.io.submit(pc_sound.sources)
            self.retry = False
        if self.starting and self.starting.done():
            job, self.starting = self.starting, None
            try:
                self.meter = job.result()
                self.listen.setEnabled(bool(self.meter))
                self.since = now
            except Exception as error:
                self.text.setText(str(error))
        if not self.meter:
            return
        if self.listener and self.listener.error:
            self.w.log(self.listener.error, True)
            self.quiet()
        if self.meter.error:
            self.quiet()
            self.listen.setEnabled(False)
            self.text.setText(self.meter.error)
            self.meter = None
            self.bar.levels = FLOOR, FLOOR
        else:
            rms, peak, silent = self.meter.level()
            self.bar.levels = rms, peak
            if not silent:
                self.since = now
            if peak >= -1:
                self.loud = now + 2
            self.text.setText("Muted in the system" if self.source["muted"] else
                              "Only silence" if now - self.since > 2 else
                              "Too loud" if now < self.loud else f"{peak:.1f} dB")
        self.bar.update()

    def recording(self):
        if self.source:
            if self.source["muted"]:
                self.w.log("The microphone is muted in the system. The recording may have no sound.", True)
            elif self.meter and self.meter.level()[2]:
                self.w.log("The microphone is sending only silence. Check the sound level.", True)
        return self.source

    def close(self):
        self.quiet()
        if self.io:
            self.io.submit(self.switch, None)
            self.io.shutdown(wait=True)
            self.io = None
