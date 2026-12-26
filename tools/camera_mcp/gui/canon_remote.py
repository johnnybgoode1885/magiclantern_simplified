"""Canon's own tethering commands (PTP), next to the MCP wire. They work without a memory card write."""
import re
import struct
import time
from pathlib import Path

SET, EVENTS, CAPACITY, COMPLETE, PART = 0x9110, 0x9116, 0x911A, 0x9117, 0x9107
RELEASE_ON, RELEASE_OFF = 0x9128, 0x9129
AE_MODE, DESTINATION = 0xD105, 0xD11C
TO_PC = 4
CHANGED, CHOICES, ADDED, TRANSFER, TRANSFER64 = 0xC189, 0xC18A, 0xC181, 0xC186, 0xC1A9
HALF, FULL, NO_AF = 1, 2, 1
PROGRAMS = {"P": 0, "Tv": 1, "Av": 2, "M": 3, "B": 4}
CHUNK = 65536


def u32(data, at):
    return struct.unpack_from("<I", data, at)[0]


def records(data):
    at = 0
    while at + 8 <= len(data):
        size, kind = struct.unpack_from("<II", data, at)
        if size < 8 or not kind or at + size > len(data):
            return
        yield kind, data[at + 8:at + size]
        at += size


def file_of(kind, body):
    """(handle, size, name) of a finished picture."""
    size = 0x14 if kind == ADDED else 0x0C
    # Bodies differ in where the name starts, so look for it by its shape.
    name = re.search(rb"[A-Za-z0-9_]{8}\.[A-Za-z0-9]{3}", body[size + 4:])
    return u32(body, 0), u32(body, size), name.group().decode() if name else ""


def suffix(start):
    return ".CR2" if start[:4] == b"II*\0" and start[8:10] == b"CR" else ".JPG" if start[:2] == b"\xff\xd8" else ".bin"


class CanonRemote:
    def __init__(self, transport):
        self.tx = transport
        self.values, self.choices, self.files, self.seen = {}, {}, [], set()

    def command(self, code, *params, data=None, reply=False):
        with self.tx.wire:
            status, answer = self.tx._command(code, list(params), data_out=data, expect_in=reply)
        if status != 0x2001:
            raise RuntimeError({0x2019: "The camera is busy", 0x201B: "The camera does not take this value",
                                0x200F: "The camera refused"}.get(status, f"Canon command {code:#x} failed, {status:#x}"))
        return answer

    def poll(self):
        """Read everything that changed since the last call."""
        for _ in range(20):
            got = 0
            for kind, body in records(self.command(EVENTS, reply=True)):
                got += 1
                self.seen.add(kind)
                if kind == CHANGED and len(body) >= 8:
                    self.values[u32(body, 0)] = u32(body, 4)
                elif kind == CHOICES and len(body) >= 12:
                    count = min(u32(body, 8), (len(body) - 12) // 4)
                    self.choices[u32(body, 0)] = [u32(body, 12 + 4 * i) for i in range(count)]
                elif kind in (ADDED, TRANSFER, TRANSFER64):
                    self.files.append(file_of(kind, body))
            if not got:
                return

    def put(self, prop, value):
        self.command(SET, data=struct.pack("<III", 12, prop, value))
        end = time.monotonic() + 3
        while time.monotonic() < end:
            self.poll()
            if self.values.get(prop) == value:
                return
            time.sleep(.05)
        raise RuntimeError("The camera did not confirm the change")

    def programs(self):
        self.poll()
        codes = self.choices.get(AE_MODE, [])
        return [name for name, code in PROGRAMS.items() if code in codes]

    def put_program(self, name):
        self.put(AE_MODE, PROGRAMS[name])

    def press(self):
        """Half press, full press, let go. Without autofocus, so a lens that finds no focus still shoots."""
        self.command(RELEASE_ON, HALF, NO_AF)
        try:
            time.sleep(.2)
            self.command(RELEASE_ON, FULL, NO_AF)
            self.command(RELEASE_OFF, FULL)
        finally:
            self.command(RELEASE_OFF, HALF)

    def shoot_to_pc(self, folder, timeout=40):
        """One picture, straight to the PC. The save setting is put back in every case."""
        self.poll()
        before = self.values.get(DESTINATION)
        if before is None:
            raise RuntimeError("The camera does not report where it saves pictures")
        self.files.clear()
        self.seen.clear()
        saved = []
        try:
            if before != TO_PC:
                self.put(DESTINATION, TO_PC)
            self.command(CAPACITY, 0x0FFFFFFF, 0x1000, 1)
            self.press()
            end = time.monotonic() + timeout
            quiet = None
            while time.monotonic() < end and (quiet is None or time.monotonic() < quiet):
                self.poll()
                while self.files:
                    saved.append(self.fetch(*self.files.pop(0), Path(folder)))
                    quiet = time.monotonic() + 1.5      # RAW + JPEG arrive as two files
                time.sleep(.05)
        finally:
            if before != TO_PC:
                self.put(DESTINATION, before)
        if not saved:
            raise RuntimeError("No picture arrived. Check the camera. Events: " + " ".join(f"{k:04x}" for k in sorted(self.seen)))
        return saved

    def fetch(self, handle, size, name, folder):
        first = self.command(PART, handle, 0, min(CHUNK, size), reply=True)
        target = new_file(folder, name or time.strftime("photo-%Y%m%d-%H%M%S") + suffix(first))
        with target.open("xb") as f:
            f.write(first)
            while f.tell() < size:
                part = self.command(PART, handle, f.tell(), min(CHUNK, size - f.tell()), reply=True)
                if not part:
                    raise RuntimeError(f"{target.name} is incomplete")
                f.write(part)
        self.command(COMPLETE, handle)
        return str(target)


def new_file(folder, name):
    """A path that does not exist yet."""
    target = Path(folder).expanduser() / name
    n = 1
    while target.exists():
        target = target.with_name(f"{Path(name).stem}-{n}{Path(name).suffix}")
        n += 1
    return target


def copy_from_card(session, volume, path, folder):
    """Fetch a finished file from the camera's card through MCP."""
    info = session.invoke("fs_read", volume=volume, path=path, length=1)
    size = int(info["size"])
    target = new_file(folder, Path(path).name)
    try:
        with target.open("xb") as f:
            while f.tell() < size:
                part = session.tx.bulk_read(info["bulk_handle"], f.tell(), min(CHUNK, size - f.tell()))
                if not part:
                    raise RuntimeError(f"{target.name} is incomplete")
                f.write(part)
    finally:
        session.call_tool("fs_transfer_close", {"object_id": info["object_id"]})
    return str(target)
