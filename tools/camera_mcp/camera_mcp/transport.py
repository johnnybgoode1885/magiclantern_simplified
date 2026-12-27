"""Wire transports: fake simulator process and USB/PTP."""
from __future__ import annotations

import json
import os
import secrets
import struct
import subprocess
import time
from pathlib import Path

HELLO = 0
SUBMIT = 1
FETCH = 2
ACK = 3
BULK_WRITE = 4
BULK_READ = 5
POLL_EVENTS = 6
CANCEL = 7
GOODBYE = 8

ROOT = Path(__file__).resolve().parents[1]
SIM = Path(__file__).resolve().parents[3] / "modules" / "mcp_usb" / "tests" / "mcp_sim"


def _bulk_pause(busy: int) -> None:
    # The first BUSY normally queues the chunk. Back off on a slow card
    # without imposing a full idle poll interval on every transfer.
    time.sleep((0.003, 0.006, 0.012, 0.020)[min(busy, 4) - 1])


def _validate_hello(hello: dict) -> dict:
    if hello.get("magic") != "MLMP":
        raise RuntimeError("HELLO magic mismatch")
    if hello.get("platform") != "5D4.133":
        raise RuntimeError("platform mismatch")
    return hello


# Nine captures can each wait out take_a_pic, and a burst may add its interval.
FETCH_WAIT_S = 900.0
# After CANCEL, wait only briefly for the slot to settle, then ACK.
ABANDON_WAIT_S = 5.0


def _abandon_fetch(tx, rid: int) -> None:
    """Cancel a timed-out request and free the camera slot."""
    try:
        tx.call(CANCEL, rid, 0, 0, 0, b"")
    except Exception:
        pass
    deadline = time.monotonic() + float(getattr(tx, "abandon_wait_s", ABANDON_WAIT_S))
    while time.monotonic() < deadline:
        try:
            rc, frame = tx.call(FETCH, rid, 0, 16384, 0, b"")
        except Exception:
            break
        if rc == 0x2019:
            time.sleep(0.02)
            continue
        if rc != 0x2001:
            break
        try:
            state, _total, _plen, _payload = _parse_fetch(frame, 0)
        except Exception:
            break
        if state == 0:
            time.sleep(0.02)
            continue
        break
    try:
        tx.call(ACK, rid, 0, 0, 0, b"")
    except Exception:
        pass


def _parse_fetch(frame: bytes, offset: int) -> tuple[int, int, int, bytes]:
    if len(frame) < 24 or frame[:4] != b"MLMP":
        raise RuntimeError("FETCH frame magic mismatch")
    major, minor = struct.unpack_from("<HH", frame, 4)
    if major != 1 or minor != 0:
        raise RuntimeError("FETCH wire version mismatch")
    state, total_len, off, plen = struct.unpack_from("<IIII", frame, 8)
    if state not in (0, 1, 2):
        raise RuntimeError("FETCH state invalid")
    if off != offset:
        raise RuntimeError("FETCH offset mismatch")
    if plen > len(frame) - 24 or len(frame) != 24 + plen:
        raise RuntimeError("FETCH length mismatch")
    if total_len > 65536:
        raise RuntimeError("FETCH total too large")
    if offset + plen > total_len and not (state == 0 and total_len == 0):
        raise RuntimeError("FETCH page exceeds total")
    return state, total_len, plen, frame[24:24 + plen]


class SimTransport:
    def __init__(self, binary: Path | None = None):
        exe = Path(binary or SIM)
        if not exe.exists():
            raise FileNotFoundError(f"simulator missing: {exe}")
        self.grant_key = secrets.token_bytes(32)
        self.proc = subprocess.Popen(
            [str(exe)],
            env={**os.environ, "CAMERA_MCP_SIM_KEY": self.grant_key.hex()},
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
        )
        self.req = 1
        self.hello = {}
        self.broken = False

    def close(self) -> None:
        try:
            self.call(GOODBYE, 0, 0, 0, 0, b"")
        except Exception:
            pass
        try:
            if self.proc.stdin:
                self.proc.stdin.close()
            if self.proc.stdout:
                self.proc.stdout.close()
        except Exception:
            pass
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=2)

    def reconnect(self) -> dict:
        self.close()
        self.__init__()
        return self.connect()

    def call(self, sub: int, p2: int, p3: int, p4: int, p5: int, payload: bytes) -> tuple[int, bytes]:
        if self.broken:
            raise RuntimeError("session is broken")
        assert self.proc.stdin and self.proc.stdout
        try:
            hdr = struct.pack("<IIIIIII", sub, p2, p3, p4, p5, 0, len(payload))
            self.proc.stdin.write(hdr + payload)
            self.proc.stdin.flush()
            rh = self.proc.stdout.read(8)
            if len(rh) != 8:
                raise RuntimeError("simulator closed")
            rc, n = struct.unpack("<II", rh)
            if n > 70000:
                raise RuntimeError("simulator reply too large")
            data = self.proc.stdout.read(n) if n else b""
            return rc, data
        except Exception:
            self.broken = True
            raise

    def connect(self) -> dict:
        rc, data = self.call(HELLO, 1, 0, 0, 0, b"")
        if rc != 0x2001:
            raise RuntimeError(f"HELLO failed {rc:#x}")
        self.hello = _validate_hello(json.loads(data.decode("utf-8")))
        if self.hello.get("major") not in (None, 1):
            raise RuntimeError("wire major mismatch")
        return self.hello

    def rpc(self, message: dict) -> dict:
        raw = json.dumps(message, separators=(",", ":")).encode("utf-8")
        if len(raw) > 16384:
            raise RuntimeError("JSON request exceeds 16 KiB")
        rid = self.req
        self.req += 1
        if self.req == 0 or self.req > 0xFFFFFF00:
            self.req = 1
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(SUBMIT, rid, len(raw), 0, 0, raw)
            if rc == 0x2019:
                busy += 1
                time.sleep(0.02)
        if rc != 0x2001:
            raise RuntimeError(f"SUBMIT failed {rc:#x}")
        assembled = b""
        offset = 0
        deadline = time.monotonic() + float(getattr(self, "fetch_wait_s", FETCH_WAIT_S))
        while time.monotonic() < deadline:
            rc, frame = self.call(FETCH, rid, offset, 16384, 0, b"")
            if rc == 0x2019:
                time.sleep(0.02)
                continue
            if rc != 0x2001:
                raise RuntimeError("FETCH failed")
            state, total_len, plen, payload = _parse_fetch(frame, offset)
            if state == 0:
                check = getattr(self, "cancel_check", None)
                if check and check():
                    self.call(CANCEL, rid, 0, 0, 0, b"")
                    try:
                        self.call(FETCH, rid, 0, 16384, 0, b"")
                        self.call(ACK, rid, 0, 0, 0, b"")
                    except Exception:
                        pass
                    raise RuntimeError("cancelled")
                time.sleep(0.02)
                continue
            if state == 2:
                # Free the slot: the camera has only two.
                try:
                    self.call(ACK, rid, 0, 0, 0, b"")
                except Exception:
                    pass
                raise RuntimeError("slot error")
            if plen == 0 and offset < total_len:
                raise RuntimeError("empty FETCH page")
            assembled += payload
            offset += plen
            if offset >= total_len:
                break
        else:
            _abandon_fetch(self, rid)
            raise RuntimeError("FETCH pending timeout")
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(ACK, rid, 0, 0, 0, b"")
            if rc == 0x2019:
                busy += 1
                time.sleep(0.02)
        if rc != 0x2001:
            raise RuntimeError("ACK failed")
        return json.loads(assembled.decode("utf-8"))

    def bulk_write(self, handle: int, offset: int, data: bytes) -> None:
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(BULK_WRITE, handle, offset & 0xFFFFFFFF, offset >> 32, len(data), data)
            if rc == 0x2019:
                busy += 1
                _bulk_pause(busy)
        if rc != 0x2001:
            raise RuntimeError("BULK_WRITE failed")

    def bulk_read(self, handle: int, offset: int, length: int) -> bytes:
        rc = 0x2019
        busy = 0
        data = b""
        while rc == 0x2019 and busy < 3000:
            rc, data = self.call(BULK_READ, handle, offset & 0xFFFFFFFF, offset >> 32, length, b"")
            if rc == 0x2019:
                busy += 1
                _bulk_pause(busy)
        if rc != 0x2001:
            raise RuntimeError("BULK_READ failed")
        if len(data) > length:
            raise RuntimeError("BULK_READ longer than requested")
        return data


class UsbTransport:
    """One PTP owner for the selected 5D4. Discovers endpoints from descriptors."""

    VID = 0x04A9
    PID = 0x3281
    OPCODE = 0xA1EC
    OK = 0x2001
    EVENT_MODE = False      # Canon's change events, for a program that uses them
    COLLECT_S = 2.0

    def __init__(self, serial: str | None = None, path: str | None = None):
        import usb.core
        import usb.util

        if not serial and not path:
            raise RuntimeError("USB backend requires --device serial or --path bus:address")
        devices = list(usb.core.find(find_all=True, idVendor=self.VID, idProduct=self.PID))
        if not devices:
            raise RuntimeError("no 5D4 USB device found")
        chosen = None
        candidates = []
        for dev in devices:
            ident = f"{dev.bus}:{dev.address}"
            if path and ident != path:
                continue
            candidates.append(dev)
        if serial:
            usb_matches = []
            for dev in candidates:
                try:
                    usb_serial = usb.util.get_string(dev, dev.iSerialNumber)
                except Exception:
                    usb_serial = ""
                if usb_serial == serial:
                    usb_matches.append(dev)
            if len(usb_matches) == 1:
                chosen = usb_matches[0]
            elif len(candidates) == 1:
                chosen = candidates[0]
        elif len(candidates) == 1 or (candidates and path):
            chosen = candidates[0]
        if chosen is None:
            raise RuntimeError("requested camera not found")
        self.dev = chosen
        try:
            self.serial = usb.util.get_string(chosen, chosen.iSerialNumber) or ""
        except Exception:
            self.serial = ""
        self.requested_serial = serial
        self.path = path
        self.bus = chosen.bus
        self.address = chosen.address
        cfg = self.dev.get_active_configuration()
        iface = None
        for candidate in cfg:
            if (candidate.bInterfaceClass, candidate.bInterfaceSubClass, candidate.bInterfaceProtocol) == (6, 1, 1):
                iface = candidate
                break
        if iface is None:
            raise RuntimeError("still-image interface not found")
        self.iface = iface.bInterfaceNumber
        try:
            if self.dev.is_kernel_driver_active(self.iface):
                self.dev.detach_kernel_driver(self.iface)
                self.detached = True
            else:
                self.detached = False
        except Exception:
            self.detached = False
        usb.util.claim_interface(self.dev, self.iface)
        self.ep_in = None
        self.ep_out = None
        self.ep_int = None
        for ep in iface:
            kind = ep.bmAttributes & 3
            if kind == 3 and self.ep_int is None:
                self.ep_int = ep
                continue
            if kind != 2:
                continue
            if ep.bEndpointAddress & 0x80:
                if self.ep_in is None:
                    self.ep_in = ep
            elif self.ep_out is None:
                self.ep_out = ep
        if not self.ep_in or not self.ep_out:
            raise RuntimeError("bulk endpoints not found")
        self.tid = 0
        self.req = 1
        self.hello = {}
        self.broken = False
        self.remote_owned = False
        self._rx = b""
        try:
            self._drain_events()
            self._get_device_info()
            self._open_session()
            self._negotiate_remote()
        except Exception:
            # A killed previous owner can leave bulk endpoints halted.
            self._clear_stalls()
            self.broken = False
            self.tid = 0
            self._rx = b""
            self._drain_events()
            self._get_device_info()
            self._open_session()
            self._negotiate_remote()

    def _next_tid(self) -> int:
        self.tid += 1
        return self.tid

    def _drain_events(self) -> None:
        if not self.ep_int:
            return
        for _ in range(16):
            try:
                data = self.ep_int.read(self.ep_int.wMaxPacketSize or 64, timeout=20)
                if not data:
                    break
            except Exception:
                break

    def _clear_stalls(self) -> None:
        self._rx = b""
        for ep in (self.ep_in, self.ep_out, self.ep_int):
            if ep is None:
                continue
            try:
                self.dev.clear_halt(ep.bEndpointAddress)
            except Exception:
                pass

    def _write(self, data: bytes) -> None:
        try:
            n = self.ep_out.write(data, timeout=5000)
        except Exception:
            self._clear_stalls()
            raise
        if n != len(data):
            raise RuntimeError("short PTP write")

    def _read(self, n: int) -> bytes:
        try:
            # SuperSpeed bulk max packet is 1024. A short host buffer overflows.
            # PTP responses can be 12 bytes, so a leftover short packet must not
            # force another USB read.
            pkt = int(getattr(self.ep_in, "wMaxPacketSize", 0) or 512)
            # SuperSpeed max packet is 1024. Never ask for less than one packet,
            # and never pull a blind 64 KiB that can swallow the next container.
            zlps = 0
            while len(self._rx) < n:
                want = max(n - len(self._rx), pkt)
                chunk = bytes(self.ep_in.read(want, timeout=8000))
                if not chunk:
                    # A zero-length packet ends a container whose length is a
                    # multiple of the packet size; the next container follows.
                    zlps += 1
                    if zlps > 2:
                        break
                    continue
                self._rx += chunk
                if len(chunk) < want:
                    break
            out = self._rx[:n]
            self._rx = self._rx[n:]
            return out
        except Exception:
            self._clear_stalls()
            raise

    def _container(self, kind: int, code: int, tid: int, payload: bytes) -> bytes:
        return struct.pack("<IHHI", 12 + len(payload), kind, code, tid) + payload

    def _command(self, opcode: int, params: list[int], data_out: bytes | None = None, expect_in: bool = False, tid: int | None = None,
                 bulk: int = 0) -> tuple[int, bytes]:
        """bulk is the size of a data part. Looking for events costs 20 ms, so it happens twice a second at most."""
        if self.broken:
            raise RuntimeError("session is broken")
        if tid is None:
            tid = self._next_tid()
        payload = b"".join(struct.pack("<I", p) for p in params)
        try:
            self._write(self._container(1, opcode, tid, payload))
            if data_out is not None:
                self._write(self._container(2, opcode, tid, data_out))
            data = b""
            if expect_in:
                if time.monotonic() - getattr(self, "_drained", 0) > .5:
                    self._drain_events()
                    self._drained = time.monotonic()
                hdr = self._read(12)
                if len(hdr) < 12:
                    raise RuntimeError("short PTP data header")
                length, kind, code, rtid = struct.unpack_from("<IHHI", hdr, 0)
                if kind == 3 and rtid == tid:
                    if length < 12 or length > 64:
                        raise RuntimeError("PTP response length invalid")
                    # Consume any response parameters so they cannot be read
                    # as the start of the next container.
                    extra = self._read(length - 12) if length > 12 else b""
                    if len(extra) != length - 12:
                        raise RuntimeError("short PTP response")
                    self.params = struct.unpack(f"<{len(extra) // 4}I", extra[:len(extra) & ~3])
                    return code, b""
                if kind != 2 or rtid != tid or code != opcode:
                    raise RuntimeError("unexpected PTP data phase")
                if length < 12 or length > max(70000, bulk + 4096):
                    raise RuntimeError("PTP data length invalid")
                data = b""
                while len(data) + 12 < length:
                    chunk = self._read(length - 12 - len(data))
                    if not chunk:
                        raise RuntimeError("short PTP data")
                    data += chunk
                data = data[: length - 12]
            resp = self._read(64)
            if len(resp) < 12:
                raise RuntimeError("short PTP response")
            length, kind, code, rtid = struct.unpack_from("<IHHI", resp, 0)
            if kind != 3 or rtid != tid:
                raise RuntimeError("out-of-order PTP response")
            if length < 12 or length > 64:
                # PTP responses carry at most five parameters (32 bytes); never
                # size a USB read from a garbled length field.
                raise RuntimeError("PTP response length invalid")
            if length > len(resp):
                extra = self._read(length - len(resp))
                resp += extra
            if length > len(resp):
                raise RuntimeError("PTP response length invalid")
            self.params = struct.unpack_from(f"<{(length - 12) // 4}I", resp, 12)
            return code, data
        except Exception:
            self.broken = True
            raise

    def _get_device_info(self) -> None:
        code, _ = self._command(0x1001, [], expect_in=True, tid=0xFFFFFFFF)
        if code != self.OK:
            raise RuntimeError("GetDeviceInfo failed")

    def _open_session(self) -> None:
        code, _ = self._command(0x1002, [1], tid=0)
        self.tid = 0
        if code not in (self.OK, 0x201E):
            raise RuntimeError(f"OpenSession failed {code:#x}")

    def _negotiate_remote(self) -> None:
        code, _ = self._command(0x9114, [1])
        if code == self.OK:
            self.remote_owned = True
        elif code not in (0x2005, 0x2019, 0x201E):
            raise RuntimeError(f"SetRemoteMode failed {code:#x}")
        if self.EVENT_MODE:
            code, _ = self._command(0x9115, [1])
            if code not in (self.OK, 0x2005, 0x2019, 0x201E):
                raise RuntimeError(f"SetEventMode failed {code:#x}")
        self._drain_events()

    def reconnect(self) -> dict:
        serial = getattr(self, "hello_serial", None) or self.requested_serial
        path = None if serial else self.path
        if not serial and not path:
            raise RuntimeError("reconnect identity unavailable")
        self.close()
        self.__init__(serial=serial, path=path)
        hello = self.connect()
        hello_serial = hello.get("serial")
        if serial and hello_serial and hello_serial != serial:
            self.close()
            raise RuntimeError("reconnect identity mismatch")
        if serial and not hello_serial and getattr(self, "serial", None) and self.serial != serial:
            self.close()
            raise RuntimeError("reconnect identity mismatch")
        return hello

    def close(self) -> None:
        import usb.util
        was_broken = self.broken
        if not was_broken:
            try:
                self.call(GOODBYE, 0, 0, 0, 0, b"")
            except Exception:
                pass
        self.broken = was_broken
        if getattr(self, "remote_owned", False):
            try:
                if self.EVENT_MODE:
                    self._command(0x9115, [0])
                self._command(0x9114, [0])
            except Exception:
                pass
            self.remote_owned = False
        try:
            self._command(0x1003, [])
        except Exception:
            pass
        try:
            usb.util.release_interface(self.dev, self.iface)
            if getattr(self, "detached", False):
                try:
                    self.dev.attach_kernel_driver(self.iface)
                except Exception:
                    pass
        finally:
            usb.util.dispose_resources(self.dev)

    def call(self, sub: int, p2: int, p3: int, p4: int, p5: int, payload: bytes) -> tuple[int, bytes]:
        expect_in = sub in (HELLO, FETCH, BULK_READ, POLL_EVENTS)
        data_out = payload if sub in (SUBMIT, BULK_WRITE) else None
        reply = self._command(self.OPCODE, [sub, p2, p3, p4, p5], data_out=data_out, expect_in=expect_in,
                              bulk=p5 if sub == BULK_READ else 0)
        if sub != GOODBYE:
            self._collect_events()
        return reply

    def _collect_events(self) -> None:
        """Empty Canon's event list. Canon stops with Err 70 when it reaches 128 KB. Event mode turned on by
        an earlier session may still be filling it, so this runs without event mode as well."""
        now = time.monotonic()
        if now - getattr(self, "_collected", 0) < self.COLLECT_S:
            return
        self._collected = now
        try:
            for _ in range(3):      # Canon hands over at most 64 KB at a time
                code, data = self._command(0x9116, [], expect_in=True)
                if code != self.OK:
                    return
                self.keep_events(data)
                if len(data) < 32768:
                    return
        except Exception:
            pass                    # The reply above is good. A broken session shows at the next call.

    def keep_events(self, data: bytes) -> None:
        """Nobody here reads them."""

    def connect(self) -> dict:
        rc = 0x2019
        data = b""
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, data = self.call(HELLO, 1, 0, 0, 0, b"")
            if rc == 0x2019:
                busy += 1
                time.sleep(0.02)
        if rc != self.OK:
            raise RuntimeError(f"HELLO failed {rc:#x}")
        self.hello = _validate_hello(json.loads(data.decode("utf-8")))
        if self.hello.get("major") not in (None, 1):
            raise RuntimeError("wire major mismatch")
        hello_serial = self.hello.get("serial")
        if self.requested_serial:
            if hello_serial:
                if hello_serial != self.requested_serial:
                    raise RuntimeError("HELLO serial mismatch")
            elif self.serial:
                if self.serial != self.requested_serial:
                    raise RuntimeError("USB serial mismatch")
            else:
                raise RuntimeError("camera serial unavailable")
        if hello_serial:
            self.hello_serial = hello_serial
        return self.hello

    def rpc(self, message: dict) -> dict:
        raw = json.dumps(message, separators=(",", ":")).encode("utf-8")
        if len(raw) > 16384:
            raise RuntimeError("JSON request exceeds 16 KiB")
        rid = self.req
        self.req += 1
        if self.req == 0 or self.req > 0xFFFFFF00:
            self.req = 1
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(SUBMIT, rid, len(raw), 0, 0, raw)
            if rc == 0x2019:
                busy += 1
                time.sleep(0.02)
        if rc != self.OK:
            raise RuntimeError(f"SUBMIT failed {rc:#x}")
        assembled = b""
        offset = 0
        deadline = time.monotonic() + float(getattr(self, "fetch_wait_s", FETCH_WAIT_S))
        while time.monotonic() < deadline:
            rc, frame = self.call(FETCH, rid, offset, 16384, 0, b"")
            if rc == 0x2019:
                time.sleep(0.02)
                continue
            if rc != self.OK:
                raise RuntimeError("FETCH failed")
            state, total_len, plen, payload = _parse_fetch(frame, offset)
            if state == 0:
                check = getattr(self, "cancel_check", None)
                if check and check():
                    self.call(CANCEL, rid, 0, 0, 0, b"")
                    # If the worker already started, keep FETCHing the real body.
                    cancel_pending = 0
                    assembled = b""
                    offset = 0
                    while cancel_pending < 3000:
                        rc2, frame2 = self.call(FETCH, rid, offset, 16384, 0, b"")
                        if rc2 == 0x2019:
                            cancel_pending += 1
                            time.sleep(0.02)
                            continue
                        if rc2 != self.OK:
                            raise RuntimeError("cancelled")
                        st2, total2, plen2, payload2 = _parse_fetch(frame2, offset)
                        if st2 == 0:
                            cancel_pending += 1
                            time.sleep(0.02)
                            continue
                        if st2 == 2:
                            # Free the slot as the non-cancel path does: the camera has only two.
                            try:
                                self.call(ACK, rid, 0, 0, 0, b"")
                            except Exception:
                                pass
                            raise RuntimeError("cancelled")
                        assembled += payload2
                        offset += plen2
                        if offset >= total2:
                            break
                    else:
                        raise RuntimeError("cancelled")
                    try:
                        self.call(ACK, rid, 0, 0, 0, b"")
                    except Exception:
                        pass
                    reply = json.loads(assembled.decode("utf-8"))
                    if isinstance(reply, dict):
                        reply["_mcp_cancel_requested"] = True
                    return reply
                time.sleep(0.02)
                continue
            if state == 2:
                # Free the slot: the camera has only two.
                try:
                    self.call(ACK, rid, 0, 0, 0, b"")
                except Exception:
                    pass
                raise RuntimeError("slot error")
            if plen == 0 and offset < total_len:
                raise RuntimeError("empty FETCH page")
            assembled += payload
            offset += plen
            if offset >= total_len:
                break
        else:
            _abandon_fetch(self, rid)
            raise RuntimeError("FETCH pending timeout")
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(ACK, rid, 0, 0, 0, b"")
            if rc == 0x2019:
                busy += 1
                time.sleep(0.02)
        if rc != self.OK:
            raise RuntimeError("ACK failed")
        return json.loads(assembled.decode("utf-8"))

    def bulk_write(self, handle: int, offset: int, data: bytes) -> None:
        rc = 0x2019
        busy = 0
        while rc == 0x2019 and busy < 3000:
            rc, _ = self.call(BULK_WRITE, handle, offset & 0xFFFFFFFF, offset >> 32, len(data), data)
            if rc == 0x2019:
                busy += 1
                _bulk_pause(busy)
        if rc != self.OK:
            raise RuntimeError("BULK_WRITE failed")

    def bulk_read(self, handle: int, offset: int, length: int) -> bytes:
        rc = 0x2019
        busy = 0
        data = b""
        while rc == 0x2019 and busy < 3000:
            rc, data = self.call(BULK_READ, handle, offset & 0xFFFFFFFF, offset >> 32, length, b"")
            if rc == 0x2019:
                busy += 1
                _bulk_pause(busy)
        if rc != self.OK:
            raise RuntimeError("BULK_READ failed")
        if len(data) > length:
            raise RuntimeError("BULK_READ longer than requested")
        return data
