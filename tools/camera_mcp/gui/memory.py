"""Memory tab, shown in Debug RAM mode. Canon's RAM is read only; your own blocks can be written."""
import hashlib
import re
from PySide6.QtGui import QFontDatabase
from PySide6.QtWidgets import QLineEdit, QPlainTextEdit
from .widgets import button, combo, label

FIRST, LAST = 0x4000, 0x3FFFFFFF
STEP = 256


def number(text):
    try:
        return int(text.strip().replace("_", ""), 16)
    except ValueError:
        raise ValueError("Enter an address in hexadecimal, for example 0x4000") from None


def dump(data, base):
    """Classic hex view, 8 bytes a line to fit the panel."""
    lines = []
    for at in range(0, len(data), 8):
        part = data[at:at + 8]
        text = "".join(chr(b) if 32 <= b < 127 else "·" for b in part)
        lines.append(f"{base + at:08X}  {part.hex(' '):<23}  {text}")
    return "\n".join(lines)


def read_ram(call, address, length):
    if not (FIRST <= address and length > 0 and address + length - 1 <= LAST):
        raise ValueError(f"Camera RAM runs from {FIRST:#x} to {LAST:#x}")
    data = b""
    while len(data) < length:
        want = min(STEP, length - len(data))
        data += bytes.fromhex(call("ram_region_read", region_id="ram-main", offset=address + len(data), length=want)["hex"])
    return data


def read_block(call, block, offset, length):
    data = b""
    while len(data) < length:
        want = min(128, length - len(data))
        data += bytes.fromhex(call("ram_read", object_id=block, offset=offset + len(data), length=want)["hex"])
    return data


def write_block(session, call, block, offset, data):
    """Staged and checked by its SHA-256. Returns the block's new id."""
    up = call("ram_write_begin", object_id=block, offset=offset, length=len(data))
    try:
        session.tx.bulk_write(up["bulk_handle"], 0, data)
        return call("ram_write_commit", upload_id=up["upload_id"], sha256=hashlib.sha256(data).hexdigest())["object_id"]
    except Exception:
        session.call_tool("ram_write_abort", {"upload_id": up["upload_id"]})
        raise


class Memory:
    def __init__(self, window, page):
        self.window = window
        self.limit = label("", "", True)
        self.limit.setStyleSheet("color:#ffb454")
        page.line(self.limit)
        page.heading("Camera RAM")
        self.address = QLineEdit("0x00004000")
        self.address.setToolTip("First address in hexadecimal, 0x4000 to 0x3FFFFFFF")
        self.address.returnPressed.connect(self.read)
        self.length = combo({"128 bytes": 128, "256 bytes": 256, "1 KB": 1024, "4 KB": 4096})
        self.length.setToolTip("How much to read at once")
        page.line(self.address, self.length)
        page.line(button("◀", lambda: self.move(-1), tip="Read the bytes before these", tool="ram_region_read"),
                  button("Read", self.read, tip="Read this address from the camera", tool="ram_region_read"),
                  button("▶", lambda: self.move(1), tip="Read the bytes after these", tool="ram_region_read"))
        self.view = QPlainTextEdit()
        self.view.setReadOnly(True)
        self.view.setLineWrapMode(QPlainTextEdit.NoWrap)
        font = QFontDatabase.systemFont(QFontDatabase.FixedFont)
        self.view.setStyleSheet(f'font: 11px "{font.family()}"')
        self.view.setMinimumHeight(210)
        self.view.setAccessibleName("Memory contents")
        page.box.addWidget(self.view)
        page.hint("Canon’s RAM is read only here. Registers and ROM are left out, because reading some registers stops the camera.")
        page.heading("Your memory blocks")
        self.size = combo({"256 bytes": 256, "4 KB": 4096, "64 KB": 65536, "1 MB": 1 << 20})
        self.size.setToolTip("Size of the new block")
        page.line(self.size, button("Allocate", self.allocate, tip="Reserve an empty block in the camera’s RAM", tool="ram_alloc"))
        self.block = combo([])
        self.block.setToolTip("Blocks reserved over USB")
        page.line(self.block, button("List", self.list, tip="Show the reserved blocks again", tool="ram_list"),
                  button("Free", self.free, tip="Give this block back to the camera", tool="ram_free"))
        self.offset = QLineEdit("0x0")
        self.offset.setToolTip("Where in the block to read or write, in hexadecimal")
        self.data = QLineEdit()
        self.data.setPlaceholderText("DE AD BE EF")
        self.data.setToolTip("Bytes to write, in hexadecimal")
        page.line(label("Offset"), self.offset)
        page.line(label("Bytes"), self.data)
        page.line(button("Read block", self.read_own, tip="Show 128 bytes from this offset", tool="ram_read"),
                  button("Write", self.write, tip="Write these bytes into the block and check them", tool="ram_write_commit"),
                  button("Clear", self.zero, tip="Fill the whole block with zeros", tool="ram_zero"))
        page.heading("Tasks")
        page.line(button("List tasks", self.tasks, tip="Names, priorities and states of the running tasks", tool="diag_tasks"))

    def submit(self, title, work, done):
        self.window.submit(title, work, done)

    def show(self, base, data):
        self.view.setPlainText(dump(data, base))

    def attempt(self, run):
        try:
            run()
        except ValueError as error:
            self.window.log(error, True)

    def read(self):
        def run():
            at, n, call = number(self.address.text()), self.length.currentData(), self.window.paced
            self.submit(f"Read RAM {at:#x}", lambda: read_ram(call, at, n), lambda data: self.show(at, data))
        self.attempt(run)

    def move(self, way):
        def run():
            n = self.length.currentData()
            at = min(max(FIRST, number(self.address.text()) + way * n), LAST + 1 - n)
            self.address.setText(f"0x{at:08X}")
            self.read()
        self.attempt(run)

    def refill(self, blocks, keep=None):
        self.block.clear()
        for b in blocks:
            self.block.addItem(f'{b["size"]:,} bytes  ·  {b["object_id"]}', b)
            if keep == b["object_id"]:
                self.block.setCurrentIndex(self.block.count() - 1)

    def list(self, keep=None):
        call = self.window.paced
        self.submit("List blocks", lambda: call("ram_list")["objects"], lambda blocks: self.refill(blocks, keep))

    def allocate(self):
        call, n = self.window.paced, self.size.currentData()
        def work():
            new = call("ram_alloc", size=n, label="panel")["object_id"]
            return call("ram_list")["objects"], new
        self.submit("Allocate", work, lambda r: self.refill(*r))

    def chosen(self):
        b = self.block.currentData()
        if not b:
            raise ValueError("Allocate or list a block first")
        return b

    def free(self):
        def run():
            call, b = self.window.paced, self.chosen()
            def work():
                call("ram_free", object_id=b["object_id"])
                return call("ram_list")["objects"]
            self.submit("Free block", work, self.refill)
        self.attempt(run)

    def read_own(self):
        def run():
            call, b, at = self.window.paced, self.chosen(), number(self.offset.text())
            n = min(128, b["size"] - at)
            if n <= 0:
                raise ValueError("The offset is outside the block")
            self.submit("Read block", lambda: read_block(call, b["object_id"], at, n), lambda data: self.show(at, data))
        self.attempt(run)

    def write(self):
        def run():
            text = re.sub(r"[\s,]|0x", "", self.data.text())
            if not text or len(text) % 2 or re.search(r"[^0-9a-fA-F]", text):
                raise ValueError("Enter whole bytes in hexadecimal, for example DE AD BE EF")
            data, call, b, at = bytes.fromhex(text), self.window.paced, self.chosen(), number(self.offset.text())
            if at + len(data) > b["size"]:
                raise ValueError("The bytes do not fit into the block")
            session = self.window.session
            def work():
                new = write_block(session, call, b["object_id"], at, data)
                return call("ram_list")["objects"], new, read_block(call, new, at, min(128, b["size"] - at))
            def done(result):
                self.refill(*result[:2])
                self.show(at, result[2])
            self.submit("Write block", work, done)
        self.attempt(run)

    def zero(self):
        def run():
            call, b = self.window.paced, self.chosen()
            def work():
                call("ram_zero", object_id=b["object_id"], offset=0, length=b["size"])
                return call("ram_list")["objects"]
            self.submit("Clear block", work, self.refill)
        self.attempt(run)

    def tasks(self):
        call = self.window.paced
        def work():
            rows, cursor = [], None
            for _ in range(32):
                page = call("diag_tasks", limit=32, **({"cursor": cursor} if cursor else {}))
                rows += page["tasks"]
                cursor = page.get("next_cursor")
                if not cursor:
                    return rows
            return rows
        def done(rows):
            self.view.setPlainText(" ID  PRI  STATE  NAME\n" + "\n".join(
                f'{t["id"]:3}  {t["priority"]:3}  {t["state"]:5}  {t["name"]}' for t in rows))
        self.submit("List tasks", work, done)
