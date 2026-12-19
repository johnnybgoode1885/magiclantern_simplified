"""Strict command/response transport for 5D4 video receivers.

Pass a mapping from (opcode, *args) to the allowed payload sizes. Devices
send complete data containers terminated by short packets for these modes.
The returned memoryview owns the underlying PyUSB array.
"""
import os
import struct

OK = 0x2001
HEADER = struct.Struct("<IHHI")


class PTP:
    """One owner, one outstanding command. PyUSB is needed only for live input."""

    def __init__(self, sizes):
        self.sizes = sizes
        self.tid = 0
        self.broken = False
        if os.environ.get("ML5D4_USB_NATIVE") == "1":
            from usb5d4_native import Endpoints
            self.inp = self.out = Endpoints()
            self.release = self.inp.close
        else:
            self._claim_pyusb()
        try:
            code, data = self.call(0x1002, 1, tid=0)
            if code != OK or data:
                raise RuntimeError(f"cannot open exclusive PTP session ({code:#06x})")
        except BaseException:
            self.release()
            raise

    def _claim_pyusb(self):
        import usb.core
        import usb.util
        candidates = list(usb.core.find(find_all=True, idVendor=0x04A9, idProduct=0x3281))
        if len(candidates) != 1:
            raise RuntimeError("connect exactly one 5D4 via USB")
        self.dev, = candidates
        interface = self.dev.get_active_configuration()[(0, 0)]
        if (interface.bInterfaceClass, interface.bInterfaceSubClass, interface.bInterfaceProtocol) != (6, 1, 1):
            raise RuntimeError("camera is not presenting the imaging interface")
        endpoints = {ep.bEndpointAddress: ep for ep in interface if ep.bmAttributes & 3 == 2}
        self.inp, self.out = endpoints[0x81], endpoints[0x02]
        usb.util.claim_interface(self.dev, 0)

        def release():
            try:
                usb.util.release_interface(self.dev, 0)
            finally:
                usb.util.dispose_resources(self.dev)
        self.release = release

    def close(self):
        try:
            if not self.broken:
                code, data = self.call(0x1003)
                if code != OK or data:
                    raise RuntimeError(f"CloseSession rejected ({code:#06x})")
        finally:
            self.release()

    def call(self, opcode, *params, tid=None):
        if self.broken:
            raise RuntimeError("PTP session lost")
        if tid is None:
            self.tid += 1
            tid = self.tid
        cmd = HEADER.pack(HEADER.size + 4 * len(params), 1, opcode, tid)
        cmd += struct.pack(f"<{len(params)}I", *params)
        self.broken = True
        if self.out.write(cmd, timeout=2000) != len(cmd):
            raise RuntimeError("short PTP command")
        allowed = self.sizes.get((opcode, *params), ())
        # The 12-byte header leaves a final short packet at all link speeds.
        # Keep the request aligned to a whole SuperSpeed packet.
        # A variable-length LJ92 block may be several MiB. Do not iterate
        # through every legal byte count to compute the receive capacity.
        ceiling = (allowed[-1] if isinstance(allowed, range) and allowed and allowed.step > 0
                   else max(allowed, default=0))
        limit = (ceiling + HEADER.size + 1023) & ~1023
        part = memoryview(self.inp.read(limit, timeout=5000))
        payload = b""
        if len(part) >= HEADER.size and HEADER.unpack_from(part)[1] == 2:
            size = len(part) - HEADER.size
            if size not in allowed or HEADER.unpack_from(part) != (len(part), 2, opcode, tid):
                raise RuntimeError("unexpected data header")
            payload = part[HEADER.size:]
            part = memoryview(self.inp.read(1024, timeout=5000))
            # A full SuperSpeed packet can leave the terminating zero-length
            # packet in front of the response. Consume it once, never resend.
            if not part and (size + HEADER.size) % 1024 == 0:
                part = memoryview(self.inp.read(1024, timeout=5000))
        if len(part) < HEADER.size or len(part) > 32 or len(part) % 4:
            raise RuntimeError("invalid response length")
        length, kind, code, reply_tid = HEADER.unpack_from(part)
        if length != len(part) or kind != 3 or reply_tid != tid:
            raise RuntimeError("out-of-order PTP response")
        self.last_params = struct.unpack_from(f"<{(length - HEADER.size) // 4}I", part, HEADER.size)
        self.broken = False
        return code, payload
