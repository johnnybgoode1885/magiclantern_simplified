"""Canon's own tethering commands (PTP), next to the MCP wire. They work without a memory card write."""
import re
import struct
import time
from pathlib import Path

SET, EVENTS, CAPACITY, COMPLETE, PART = 0x9110, 0x9116, 0x911A, 0x9117, 0x9107
RELEASE_ON, RELEASE_OFF = 0x9128, 0x9129
AE_MODE, DESTINATION = 0xD105, 0xD11C
TO_PC = 4
CHANGED, CHOICES, TRANSFER, TRANSFER64 = 0xC189, 0xC18A, 0xC186, 0xC1A9
HALF, FULL, NO_AF = 1, 2, 1
PROGRAMS = {"P": 0, "Tv": 1, "Av": 2, "M": 3, "B": 4}
CHUNK = 1 << 20
SMALL = 65536
LARGE = 8 << 20
STORAGES, OBJECTS, INFO = 0x1004, 0x1007, 0x1008      # standard PTP
CARDS = {"cf": 1, "sd": 2}                              # upper half of a storage ID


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


def file_of(body):
    """(handle, size, name) of a finished picture."""
    # Bodies differ in where the name starts, so look for it by its shape.
    name = re.search(rb"[A-Za-z0-9_]{8}\.[A-Za-z0-9]{3}", body[0x10:])
    return u32(body, 0), u32(body, 0x0C), name.group().decode() if name else ""


def suffix(start):
    return ".CR2" if start[:4] == b"II*\0" and start[8:10] == b"CR" else ".JPG" if start[:2] == b"\xff\xd8" else ".bin"


class CanonRemote:
    def __init__(self, transport):
        self.tx = transport
        self.values, self.choices, self.files, self.seen = {}, {}, [], set()
        self.took = []          # size and seconds of each file

    def command(self, code, *params, data=None, reply=False, bulk=0):
        with self.tx.wire:
            status, answer = self.tx._command(code, list(params), data_out=data, expect_in=reply, bulk=bulk)
        if status != 0x2001:
            raise RuntimeError({0x2019: "The camera is busy", 0x201B: "The camera does not take this value",
                                0x200F: "The camera refused"}.get(status, f"Canon command {code:#x} failed, {status:#x}"))
        return answer

    def poll(self):
        """Read everything that changed since the last call."""
        for _ in range(20):
            got = 0
            data = self.command(EVENTS, reply=True)
            kept = getattr(self.tx, "kept", [])     # collected between two polls, so older than data
            batches = [kept.pop(0) for _ in range(len(kept))] + [data]
            for kind, body in (r for batch in batches for r in records(batch)):
                got += 1
                self.seen.add(kind)
                if kind == CHANGED and len(body) >= 8:
                    self.values[u32(body, 0)] = u32(body, 4)
                elif kind == CHOICES and len(body) >= 12:
                    count = min(u32(body, 8), (len(body) - 12) // 4)
                    self.choices[u32(body, 0)] = [u32(body, 12 + 4 * i) for i in range(count)]
                elif kind in (TRANSFER, TRANSFER64):     # C181 is a file on the card, nobody waits for it
                    self.files.append(file_of(body))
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

    def shoot_to_pc(self, folder, photo_job, timeout=40, expected=None):
        """One picture, straight to the PC. The save setting is put back in every case.

        The camera keeps a picture job open until the PC has taken every file of it, and says it is
        recording images for as long. So files left from an earlier picture are fetched as well, and
        photo_job(), Canon's job state, must be 0 before and after. expected is the number of files of
        one picture. Without it the panel waits 1.5 s for another one."""
        self.poll()
        before = self.values.get(DESTINATION)
        if before is None:
            raise RuntimeError("The camera does not report where it saves pictures")
        saved = self.collect(folder)
        self.wait_closed(photo_job)
        self.seen.clear()
        new = []
        try:
            if before != TO_PC:
                self.put(DESTINATION, TO_PC)
            self.command(CAPACITY, 0x0FFFFFFF, 0x1000, 1)
            self.press()
            end = time.monotonic() + timeout
            quiet = None
            while time.monotonic() < end and len(new) != expected and (
                    quiet is None or time.monotonic() < quiet or photo_job()):
                self.poll()
                if self.files:
                    new += self.collect(folder)
                    quiet = time.monotonic() + 1.5
                else:
                    time.sleep(.03)
            self.wait_closed(photo_job)
        finally:
            if before != TO_PC:
                self.put(DESTINATION, before)
        if not new:
            raise RuntimeError("No picture arrived. Check the camera. Events: " + " ".join(f"{k:04x}" for k in sorted(self.seen)))
        return saved + new

    def collect(self, folder):
        """Fetch every waiting file. The camera waits until it has them all, so a failed one is tried
        again, and stays in the list for the next picture if that does not help."""
        saved, failed = [], 0
        while self.files:
            try:
                saved.append(self.fetch(*self.files[0], Path(folder)))
            except RuntimeError:
                failed += 1
                if self.tx.broken or failed > 3:
                    raise
                time.sleep(.3)
                continue
            self.files.pop(0)
        return saved

    def wait_closed(self, photo_job, timeout=10):
        end = time.monotonic() + timeout
        while photo_job():
            if time.monotonic() > end:
                raise RuntimeError("The camera still waits for a picture. Switch it off and on")
            time.sleep(.05)

    def fetch(self, handle, size, name, folder):
        start = time.monotonic()
        step = CHUNK
        def part(at):
            return self.command(PART, handle, at, min(step, size - at), reply=True, bulk=step)
        try:
            first = part(0)
        except RuntimeError:
            if self.tx.broken:
                raise
            step = SMALL
            first = part(0)
        target = new_file(folder, name or time.strftime("photo-%Y%m%d-%H%M%S") + suffix(first))
        try:
            with target.open("xb") as f:
                f.write(first)
                while f.tell() < size:
                    data = part(f.tell())
                    if not data:
                        raise RuntimeError(f"{target.name} is incomplete")
                    f.write(data)
        except Exception:
            target.unlink(missing_ok=True)
            raise
        self.command(COMPLETE, handle)
        self.took.append((size, time.monotonic() - start))
        return str(target)


def new_file(folder, name):
    """A path that does not exist yet."""
    target = Path(folder).expanduser() / name
    n = 1
    while target.exists():
        target = target.with_name(f"{Path(name).stem}-{n}{Path(name).suffix}")
        n += 1
    return target


class CardFiles:
    """Canon's handles of the files on the cards. Reading by handle gives about 80 MB/s, through MCP 2.5 MB/s.
    Canon knows only its own kinds of file, so an .MLV or .TXT has no handle."""

    def __init__(self, transport):
        self.ask = CanonRemote(transport).command
        self.known = {}         # handle: (name, size)

    def words(self, *command):
        data = self.ask(*command, reply=True, bulk=CHUNK)
        return struct.unpack_from(f"<{u32(data, 0)}I", data, 4)

    def info(self, handle):
        if handle not in self.known:
            data = self.ask(INFO, handle, reply=True, bulk=SMALL)
            self.known[handle] = data[53:53 + 2 * data[52]].decode("utf-16-le").rstrip("\0"), u32(data, 8)
        return self.known[handle]

    def find(self, volume, path, size):
        for storage in self.words(STORAGES):
            if storage >> 16 != CARDS[volume]:
                continue
            handles = self.words(OBJECTS, storage, 0, 0xFFFFFFFF)
            for part in path.strip("/").split("/"):
                at = next((h for h in reversed(handles) if self.info(h)[0].upper() == part.upper()), None)
                if at is None:
                    break
                if part == path.rsplit("/", 1)[1]:
                    return at if self.info(at)[1] == size else None
                handles = self.words(OBJECTS, storage, 0, at)

    def read(self, handle, at, size):
        return self.ask(PART, handle, at, size, reply=True, bulk=LARGE)


def copy_from_card(session, volume, path, folder):
    """Fetch a finished file from the camera's card, with Canon's own command where possible."""
    info = session.invoke("fs_read", volume=volume, path=path, length=1)
    size = int(info["size"])
    piece = min(CHUNK, int(session.hello["limits"]["bulk"]))      # the camera refuses more
    handle = None
    if size > CHUNK and hasattr(session.tx, "wire"):
        session.card_files = getattr(session, "card_files", None) or CardFiles(session.tx)
        try:
            handle = session.card_files.find(volume, path, size)
        except (RuntimeError, IndexError, struct.error):
            if session.tx.broken:
                raise
    target = new_file(folder, Path(path).name)
    try:
        with target.open("xb") as f:
            while f.tell() < size:
                left = size - f.tell()
                part = (session.card_files.read(handle, f.tell(), min(LARGE, left)) if handle else
                        session.tx.bulk_read(info["bulk_handle"], f.tell(), min(piece, left)))
                if not part:
                    raise RuntimeError(f"{target.name} is incomplete")
                f.write(part)
    finally:
        session.call_tool("fs_transfer_close", {"object_id": info["object_id"]})
    return str(target)
