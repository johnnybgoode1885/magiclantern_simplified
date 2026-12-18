"""Direct rawusb / combined-bridge session using tools/5d4_*.py."""
from __future__ import annotations

import importlib
import struct
import sys
import threading
import time
from pathlib import Path
from typing import Any

TOOLS = Path(__file__).resolve().parents[2]
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

bridge = importlib.import_module("5d4_raw_usb")
control = importlib.import_module("5d4_control")
webcam = importlib.import_module("5d4_webcam")


class RawUsbSession:
    """Exclusive PTP owner for the combined rawusb bridge (not MCP)."""

    def __init__(self):
        self._lock = threading.RLock()
        self._dev = None
        self._incoming = None
        self._outgoing = None
        self._tid = 0
        self._broken = False
        self._log: list[str] = []
        self.state: dict[str, Any] = {}
        self.mode = "ptp"

    def _note(self, msg: str) -> None:
        line = f"{time.strftime('%H:%M:%S')} {msg}"
        self._log.append(line)
        if len(self._log) > 400:
            self._log = self._log[-300:]

    def logs(self) -> list[str]:
        return list(self._log)

    def connect(self) -> dict[str, Any]:
        import usb.core
        import usb.util

        with self._lock:
            self.close()
            devices = list(usb.core.find(find_all=True, idVendor=0x04A9, idProduct=0x3281))
            if len(devices) != 1:
                raise RuntimeError("connect exactly one 5D4 and close other USB tools (MCP/gphoto)")
            dev = devices[0]
            intf = dev.get_active_configuration()[(0, 0)]
            if intf.bInterfaceClass != 6:
                raise RuntimeError("camera needs its PTP interface")
            incoming = next(ep for ep in intf if ep.bEndpointAddress == 0x81)
            outgoing = next(ep for ep in intf if ep.bEndpointAddress == 0x02)
            usb.util.claim_interface(dev, 0)
            self._dev = dev
            self._incoming = incoming
            self._outgoing = outgoing
            self._tid = 0
            self._broken = False
            code, _ = self._exchange(0x1002, 1)
            if code != 0x2001:
                self.close()
                raise RuntimeError("cannot open exclusive PTP session")
            self._note("rawusb PTP session open")
            self.refresh_state()
            return dict(self.state)

    def close(self) -> None:
        import usb.util

        with self._lock:
            if self._dev is None:
                return
            try:
                if not self._broken:
                    try:
                        self._exchange(0x1003)
                    except Exception:
                        pass
            finally:
                try:
                    usb.util.release_interface(self._dev, 0)
                except Exception:
                    pass
                try:
                    usb.util.dispose_resources(self._dev)
                except Exception:
                    pass
                self._dev = None
                self._incoming = None
                self._outgoing = None
                self._note("rawusb session closed")

    def _exchange(self, op, *params, **kwargs):
        if self._dev is None:
            raise RuntimeError("not connected")
        self._tid += 1
        self._broken = True
        reply = bridge.exchange(self._incoming, self._outgoing, op, self._tid, *params, **kwargs)
        self._broken = False
        return reply

    def _request(self, op, *params, **kwargs):
        """Same callable shape as 5d4_control.session's request()."""
        return self._exchange(op, *params, **kwargs)

    def refresh_state(self) -> dict[str, Any]:
        with self._lock:
            self.state = control.run(self._request, "inspect")
            self.mode = self.state.get("mode", "ptp")
            return dict(self.state)

    def set_mode(self, mode: str) -> dict[str, Any]:
        with self._lock:
            self.state = control.run(self._request, "mode", mode=mode)
            self.mode = self.state.get("mode", mode)
            self._note(f"mode -> {self.mode}")
            return dict(self.state)

    def remote(self, command: str) -> dict[str, Any]:
        with self._lock:
            result = control.remote(self._request, command)
            self._note(f"remote {command}")
            return result

    def fetch_preview(self) -> tuple[memoryview, int, int, int]:
        """UYVY Imac1 preview: (pixels, active_width, height, pitch). Webcam mode required."""
        with self._lock:
            for _ in range(4):
                code, params_bytes, data = self._exchange(
                    webcam.OP, webcam.PAGE, download=True, response_timeout=5000
                )
                if code != 0x2001:
                    raise RuntimeError(
                        f"preview refused ({code:#06x}). Set bridge mode Webcam + idle movie LV"
                    )
                params = ()
                if params_bytes and len(params_bytes) % 4 == 0:
                    params = struct.unpack(f"<{len(params_bytes) // 4}I", params_bytes)
                if params == (webcam.PAGE, 0) and not data:
                    time.sleep(0.003)
                    continue
                if len(params) != 5:
                    for rows in webcam.HEIGHTS:
                        if data and len(data) == webcam.PITCH * rows:
                            params = (webcam.PAGE, webcam.WIDTH, rows, webcam.PITCH, 0)
                            break
                    else:
                        raise RuntimeError("missing preview metadata; check combined rawusb")
                page, width, rows, pitch, _stamp = params
                if (
                    (page, width, pitch) != (webcam.PAGE, webcam.WIDTH, webcam.PITCH)
                    or rows not in webcam.HEIGHTS
                    or not data
                    or len(data) != pitch * rows
                ):
                    raise RuntimeError("invalid preview geometry or payload")
                return memoryview(data).toreadonly(), width, rows, pitch
            raise RuntimeError("preview changed during four consecutive copies")
