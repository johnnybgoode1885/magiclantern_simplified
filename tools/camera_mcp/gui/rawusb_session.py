"""Share one PTP session across control, webcam, RAW and lossless mirror."""
from contextlib import nullcontext
import importlib
import struct
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[2]
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

bridge = importlib.import_module("5d4_raw_usb")
control = importlib.import_module("5d4_control")
webcam = importlib.import_module("5d4_webcam")
stream = importlib.import_module("5d4_stream")
mirror = importlib.import_module("5d4_lj_mirror")


class RawUsbSession:
    """Owned exclusively by the console's single I/O worker."""
    def __init__(self):
        self.ptp = None

    def connect(self):
        self.ptp = stream.PTP({(webcam.OP, webcam.PAGE): webcam.SIZES,
                               (stream.OP, stream.NEXT): (stream.SIZE,), **mirror.SIZES})
        try:
            return self.refresh_state()
        except Exception:
            self.close()
            raise

    def close(self):
        ptp, self.ptp = self.ptp, None
        if ptp:
            ptp.close()

    def _request(self, opcode, *params, **kwargs):
        # Small control pages can carry uploads. Share the streaming TID and
        # leave the session marked broken after any incomplete exchange.
        p = self.ptp
        with p.tx.wire if isinstance(p, SharedPTP) else nullcontext():
            if not p or p.broken:
                raise RuntimeError("Reconnect rawusb")
            p.tid += 1
            p.broken = True
            result = bridge.exchange(p.inp, p.out, opcode, p.tid, *params, **kwargs)
            p.broken = False
        return result

    def refresh_state(self):
        return control.run(self._request, "inspect")

    def set_mode(self, mode):
        state = control.run(self._request)
        if state["mode"] != mode:
            if state["mounted"] or state["streaming"] or state["recording"] or state["recording_custom"]:
                raise RuntimeError("Unmount storage and stop recording before switching USB modes")
            state = control.run(self._request, "mode", mode=mode)
            if state["mode"] != mode:
                raise RuntimeError("Camera did not confirm USB mode")
        return state

    def remote(self, command):
        self.set_mode("ptp")
        return control.remote(self._request, command)

    def fetch_preview(self):
        frame = webcam.read_preview(self.ptp)
        return frame.data, webcam.WIDTH, frame.height, webcam.PITCH

    def update(self, path):
        build = path.suffix.lower() == ".zip"
        data = bridge.build_payload(path) if build else bridge.module_payload(path)
        state = self.set_mode("ptp")
        if state["live_view"] or state["recording"] or state["recording_custom"] or state["mounted"]:
            raise RuntimeError("Stop recording, unmount storage and leave Live View first")
        code, caps = self._request(bridge.RAWUSB_OPCODE, bridge.CAPABILITIES)
        if code != 0x2001 or len(caps) != 8:
            raise RuntimeError("No update capabilities")
        magic, flags = struct.unpack("<II", caps)
        if magic != bridge.CAPABILITIES or not flags & 1 or (build and not flags & 4):
            raise RuntimeError("Bridge not armed or build updates unsupported")
        code, _ = self._request(bridge.RAWUSB_OPCODE, 0x52415721 if build else 0x52415720, upload=data)
        if code != 0x2001:
            raise RuntimeError(f"Update refused ({code:#06x})")
        return "Card update accepted. Verify files before restarting. Running build unchanged."


class SharedPTP(stream.PTP):
    """Borrow MCP endpoints without opening another PTP session or resetting TIDs."""
    def __init__(self, tx):
        self.tx = tx
        self.inp, self.out = tx.ep_in, tx.ep_out
        self.sizes = {(webcam.OP, webcam.PAGE): webcam.SIZES, (stream.OP, stream.NEXT): (stream.SIZE,), **mirror.SIZES}

    @property
    def tid(self):
        return self.tx.tid

    @tid.setter
    def tid(self, value):
        self.tx.tid = value

    @property
    def broken(self):
        return self.tx.broken

    @broken.setter
    def broken(self, value):
        self.tx.broken = value

    def call(self, *args):
        with self.tx.wire:
            if self.tx._rx:
                raise RuntimeError("Pending MCP data, reconnect before recording")
            return super().call(*args)

    def close(self):
        pass  # Session lifetime belongs to MCP.
