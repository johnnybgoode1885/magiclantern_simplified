"""Send host tool operations through the actual ARM PTP handlers in QEMU.

Only the packet pipe, external camera functions and card contents are fixtures.
"""
from pathlib import Path
import importlib
import struct
import subprocess
import sys
import zlib
import tempfile
from types import SimpleNamespace
from unittest.mock import patch
from zipfile import ZipFile

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[2] / "tools"))
control = importlib.import_module("5d4_control")
bridge = control.bridge
RAW = bridge.RAWUSB_OPCODE
FILES = 0xa1ea
OK = 0x2001
ERROR = 0x2002


def check_download_limit(page, size, accepted):
    payload = bytes(size)
    packet = bytearray(struct.pack("<IHHI", size + 12, 2, RAW, 1) + payload)
    def read(n, timeout):
        if not packet:
            return struct.pack("<IHHI", 12, 3, OK, 1)
        chunk = packet[:n]
        del packet[:n]
        return chunk
    endpoint = SimpleNamespace(read=read, write=lambda data, timeout: len(data))
    try:
        result = bridge.exchange(endpoint, endpoint, RAW, 1, page, download=True)
    except RuntimeError as exc:
        if accepted or str(exc) != "invalid PTP data container":
            raise
    else:
        assert accepted and result == (OK, b"", payload)


check_download_limit(0x46030000, 1 << 20, True)
check_download_limit(0x46030000, (1 << 20) + 1, False)
check_download_limit(0x52415730, bridge.FILE_LIMIT + 1, False)


class Pipe:
    def __init__(self, child):
        self.child = child
        self.tid = 0
        self.parts = []
        self.pending = None
        self.commands = 0

    def write(self, packet, timeout):
        n, kind, op, tid = struct.unpack_from("<IHHI", packet)
        assert len(packet) == n and tid == self.tid
        if kind == 1:
            self.commands += 1
        if op in (0x1002, 0x1003, 0x9114, 0x9151, 0x9152):
            assert kind == 1 and not self.parts and not self.pending
            self.parts.append(struct.pack("<IHHI", 12, 3, OK, tid))
            return n
        assert op in (RAW, FILES)
        if kind == 1:
            assert not self.parts and not self.pending and n in (12, 16)
            self.pending = op, tid, struct.unpack_from("<I", packet, 12)[0] if n == 16 else 0
        else:
            assert kind == 2 and self.pending[:2] == (op, tid)
            self.dispatch(packet[12:])
        return n

    def dispatch(self, payload):
        op, tid, page = self.pending
        self.pending = None
        self.child.stdin.write(struct.pack("<4I", op, tid, page, len(payload)) + payload)
        self.child.stdin.flush()
        raw = self.child.stdout.read(40)
        if len(raw) != 40:
            raise RuntimeError(f"ARM handler stopped on {op:#x}/{page:#x}, exit {self.child.wait()}")
        code, session, echoed, count, *tail = struct.unpack("<10I", raw)
        assert session == 1 and echoed == tid and count <= 5
        size = tail[-1]
        if size:
            data = self.child.stdout.read(size)
            assert len(data) == size
            self.parts.append(struct.pack("<IHHI", size+12, 2, op, tid) + data)
        self.parts.append(struct.pack("<IHHI", 12+count*4, 3, code, tid) + raw[16:16+4*count])

    def read(self, size, timeout):
        if self.pending:
            self.dispatch(b"")
        part = self.parts.pop(0)
        if len(part) > size:
            self.parts.insert(0, part[size:])
        return part[:size]

    def request(self, op, *params, **kwargs):
        self.tid += 1
        return bridge.exchange(self, self, op, self.tid, *params, **kwargs)


def legacy_cli(pipe):
    class Interface(list):
        bInterfaceClass = 6
        bAlternateSetting = bInterfaceNumber = 0

    def outgoing(packet, timeout):
        if struct.unpack_from("<H", packet, 4)[0] == 1:
            pipe.tid = struct.unpack_from("<I", packet, 8)[0]
        return pipe.write(packet, timeout)

    intf = Interface([SimpleNamespace(bEndpointAddress=2, bmAttributes=2, write=outgoing),
                      SimpleNamespace(bEndpointAddress=0x81, bmAttributes=2, read=pipe.read)])
    camera = SimpleNamespace(get_active_configuration=lambda: [intf], is_kernel_driver_active=lambda _: False)
    devices = SimpleNamespace(find=lambda **kwargs: [camera])
    util = SimpleNamespace(endpoint_type=lambda x: x, ENDPOINT_TYPE_BULK=2,
                           claim_interface=lambda dev, n: None, release_interface=lambda dev, n: None,
                           dispose_resources=lambda dev: None)
    with patch.dict(sys.modules, {"usb": SimpleNamespace(core=devices, util=util),
                                 "usb.core": devices, "usb.util": util}), tempfile.TemporaryDirectory() as d:
        directory = Path(d)
        module = here.parent / "build/rawusb.mo"
        contents = module.read_bytes()
        bundle_path = directory / "camera.zip"
        platform = here.parents[2] / "platform/5D4.133/build"
        with ZipFile(bundle_path, "w") as archive:
            archive.write(platform / "5D4_133.sym", "ML/modules/5D4_133.sym")
            archive.write(platform / "autoexec.bin", "autoexec.bin")
            archive.writestr("ML/modules/rawusb.mo", contents)
        assert bridge.probe()["source"] == "live"
        assert bridge.probe(module=bridge.module_payload(module))["update"]
        assert bridge.probe(build=bridge.build_payload(bundle_path))["update"]
        result = bridge.probe(reload_probe=bridge.update_record("rawprobe", contents),
                              logs_dir=directory, probe_words=3, raw_progress=True)
        assert (directory / "RAWTRACE.CSV").read_bytes() == b"test\n"
        assert result["raw_progress"]["bayer_writes"] == 101
        assert result["probe_words"] == [["0x00000064","0x00000065","0x00000066","0x00000067"]]*3
        print("unchanged host probe(), real bundle parser, ARM update and log pipeline passed")


def exercise(pipe):
    request = pipe.request
    assert struct.unpack("<5I", request(RAW)[1]) == (2, 2, 0, 0, 0)
    caps, flags = struct.unpack("<2I", request(RAW, bridge.CAPABILITIES)[1])
    assert caps == bridge.CAPABILITIES and flags & 0xbfd == 0xbfd and not flags & 0x400
    assert request(RAW, bridge.USB_STATUS)[1][-4:] == struct.pack("<I", 77)
    assert request(RAW, bridge.TRACE_STATUS)[0] == OK
    code, meta, data = request(RAW, 0x52415710, download=True)
    assert code == OK and data == b"test\n" and struct.unpack("<2I", meta) == (5,zlib.crc32(data))
    print("legacy status, capabilities, trace and log download passed", flush=True)
    def inspect(op, *params, **kwargs):
        if op == 0x1004:
            return OK, b"", struct.pack("<3I", 2, 1, 2)
        return request(op, *params, **kwargs)
    report = control.run(inspect, "inspect")
    assert report["c_provider_registered"] is False and report["ptp_storage_ids"] == ["0x1", "0x2"]
    assert control.stack(request)==dict(task_id=42, used=3072, free=1024, total=4096, sampled=True)
    state = control.run(request)
    assert state["mode"] == "ptp" and state["efic_temp_raw"] == -8
    assert state["a_free_bytes"] == 12345678901 and state["b_free_bytes"] is None
    assert control.recovery(request, "status")["state"] == "off"
    assert control.recovery(request, "disarm")["state"] == "off"
    assert request(RAW, control.BASE + 49)[0] == ERROR  # no assert hook
    assert control.remote(request, "status")["recorder"] == 0
    assert control.remote(request, "menu-on")["menu"] == 1
    assert control.remote(request, "menu-off")["menu"] == 0
    for command in ("photo-on", "test-take", "test-stop", "sound-on"):
        assert request(RAW, control.BASE + 32 + control.REMOTE.index(command))[0] == ERROR
    assert request(RAW, 0x55420000)[0] == ERROR
    def setup_restart(fault):
        pipe.child.stdin.write(struct.pack("<4I", 5, fault, 0, 0))
        pipe.child.stdin.flush()
    restart_page = control.BASE + 55
    assert request(RAW, restart_page)[0] == ERROR  # no Live View
    for fault in (*range(1, 18), 19, 20, 21):
        setup_restart(fault)
        assert request(RAW, restart_page)[0] == ERROR, fault
    for gen in (1, 2):
        setup_restart(0)
        # A pending or visible chooser accepts PTP. A highlighted service
        # without SET is never selected by the restart.
        pipe.child.stdin.write(struct.pack("<4I", 3, 98 if gen==1 else 0, 0, 0))
        pipe.child.stdin.flush()
        assert control.run(inspect, "inspect")["selector_waiting"]
        ack = control.restart_recorder(request)
        assert not control.run(inspect, "inspect")["selector_waiting"]
        assert (ack["previous_task"], ack["current_task"], ack["generation"]) == (59+gen, 60+gen, gen)
    for fault in (22, 23):  # Counter changes invalidate an otherwise good ACK.
        setup_restart(fault)
        assert request(RAW, restart_page)[0] == ERROR
    setup_restart(18)
    assert request(RAW, restart_page)[0] == ERROR
    setup_restart(99)
    print("Recorder restart passed two confirmed handoffs and 24 refusal/timeout/counter cases", flush=True)
    for n in (1, 513, 65531, 65532, 65533, 65536):
        payload = bytes(i % 251 for i in range(n))
        assert control.run(request, "put", payload)["scratch_bytes"] == n
    assert request(RAW, control.BASE+1, upload=b"bad crc")[0] == ERROR
    assert request(RAW, control.BASE+1, upload=bytes(65541))[0] == ERROR
    assert request(RAW, 0x52415720, upload=b"short")[0] == ERROR
    assert control.run(request, "get") == payload
    assert control.run(request, "clear")["scratch_bytes"] == 0
    assert request(RAW, control.BASE+2, download=True)[0] == ERROR
    print("state, scratch boundaries, checksum and release passed", flush=True)
    module = bridge.module_payload(here.parent / "build/rawusb.mo")
    pipe.child.stdin.write(struct.pack("<4I",4,0,0,0))  # task creation fails once
    assert request(RAW, 0x52415720, upload=module)[0] == ERROR
    bad = module[:-1] + bytes([module[-1] ^ 1])
    assert request(RAW, 0x52415720, upload=bad)[0] == ERROR
    assert request(RAW, 0x52415720, upload=module)[0] == OK
    assert request(RAW, 0x52415720, upload=module)[0] == OK
    probe = bridge.update_record("rawprobe", module[13:])
    assert request(RAW, bridge.RELOAD_PROBE, upload=probe)[0] == OK
    assert struct.unpack("<5I", request(RAW, bridge.RAW_PROGRESS)[1]) == (bridge.RAW_PROGRESS,100,101,102,103)
    print("update, repeated replace, staged probe and stub probe result passed", flush=True)
    def apply(expected, page, data):
        pipe.child.stdin.write(struct.pack("<4I", 7, expected, page, len(data)) + data)
        pipe.child.stdin.flush()
        request(RAW)  # the fixture checked the result
    for expected, page, data in ((1, 0x52415720, module), (0, 0x52415720, bad), (1, bridge.RELOAD_PROBE, probe),
                                 (0, bridge.RAW_PROGRESS, module), (0, 0x52415720, module[:64])):
        apply(expected, page, data)
    print("checked bytes from another module passed the same update path", flush=True)
    assert request(FILES, 0)[0] == ERROR
    assert control.run(request, "mode", mode="files")["mode"] == "files"
    apply(0, 0x52415720, module)
    assert control.run(request, "mode", mode="ptp")["mode"] == "ptp"
    def key(code):
        pipe.child.stdin.write(struct.pack("<4I", 3, code, 0, 0))
        pipe.child.stdin.flush()
    assert request(RAW,control.BASE+20)[0]==ERROR
    key(0)
    for code,expected in [(3,"raw"),(2,"files"),(0,"ptp"),(0,"camera_fs"),(0,"ramdisk"),(1,"camera_fs"),(1,"ptp"),(1,"files")]:
        pipe.child.stdin.write(struct.pack("<4I", 3, 99, code, 0))
        pipe.child.stdin.flush()
        assert control.run(inspect, "inspect")["selector"]["highlight"]==expected
    key(22)  # MENU
    key(24)  # PLAY
    pending = control.run(inspect, "inspect")
    assert pending["ramdisk"]==dict(state=0,result=0,commands=0)
    assert pending["selector_waiting"] and pending["mode"] == "ptp" and pending["selector"]["highlight"] == "files"
    assert control.remote(request, "status")["recorder"] == 0
    assert not control.run(inspect, "inspect")["selector_waiting"]
    key(98)
    assert control.chooser(request, "status")["chooser"]
    assert control.run(inspect, "inspect")["selector_waiting"]
    assert not control.chooser(request, "off")["chooser"]
    assert not control.run(inspect, "inspect")["selector_waiting"]
    assert control.chooser(request, "on")["chooser"]
    key(98)
    assert control.run(inspect, "inspect")["selector_waiting"]
    assert control.run(request, "mode", mode="ptp")["mode"] == "ptp"
    key(0)
    assert request(RAW, 0x52415720, upload=module)[0] == OK
    key(0)
    assert request(FILES, 5)[0] == ERROR
    key(23)  # INFO marks the box, SET stores the choice
    assert control.chooser(request, "status")["chooser"]
    key(9)  # SET
    key(10)
    assert not control.chooser(request, "status")["chooser"]
    assert not control.run(inspect, "inspect")["selector_waiting"]
    assert request(RAW, control.BASE + 52)[0] == ERROR
    assert request(RAW, control.BASE + 32, download=True)[0] == ERROR
    assert request(RAW, bridge.RAW_PROGRESS)[0] == ERROR
    assert request(RAW, 0x52415720, upload=module)[0] == ERROR
    print("Default PTP accepts pending and visible chooser requests, SET selects Files", flush=True)
    assert struct.unpack("<3I", request(FILES,0)[1]) == (0x55534653,1,1)
    assert request(FILES,5)[0] == OK and request(FILES,5)[0] == ERROR
    assert request(FILES,7)[0] == ERROR and request(FILES,0x31)[0] == ERROR
    assert request(FILES,1,upload=b"A:/ML/modules/rawusb.mo")[0] == OK
    assert request(FILES,0x40000000,download=True)[2] == module[13:]
    assert request(FILES,0x11,upload=b"\0"*8)[0] == ERROR
    assert request(RAW,control.BASE+16)[0] == ERROR
    assert request(RAW,0x52415720,upload=module)[0] == ERROR
    assert request(RAW,bridge.RAW_PROGRESS)[0] == ERROR
    assert request(FILES,6)[0] == OK
    relay = importlib.import_module("5d4_camera_disk")
    disk = relay.Disk(request)
    assert request(FILES, 0x31)[0] == ERROR  # no lease
    assert disk.start("B", False) == 2048
    assert request(FILES, 0x33)[0] == ERROR
    assert request(FILES, 1, upload=b"B:/MLDISK.IMG")[0] == ERROR
    assert request(FILES, 0x13)[0] == ERROR
    def scsi(op, incoming, payload):
        cbw = struct.pack("<4sIIBBB", b"USBC", 7, 512, incoming * 128, 0, 10)
        cbw += bytes([op]) + bytes(7) + bytes([1]) + bytes(7)
        assert disk.bulk(False, 31, cbw) == b""
        data = disk.bulk(incoming, 512, payload)
        return data, struct.unpack("<4sIIB", disk.bulk(True, 13, b""))
    original, result = scsi(0x28, True, b"")
    assert result == (b"USBS", 7, 0, 0) and original[54:59] == b"FAT12"
    assert scsi(0x2a, False, bytes(512))[1] == (b"USBS", 7, 512, 1)
    assert scsi(0x28, True, b"")[0] == original
    assert disk.bulk(False, 31, bytes(31)) is None
    assert disk.transfer(0x35) == b""
    assert scsi(0x28, True, b"")[0] == original
    disk.stop()
    pipe.child.stdin.write(bytes(16))  # fixture-only on-body toggle
    assert disk.start("B", True) == 2048
    # Send 128 KiB as a single URB. The transport must split into 64 KiB
    # requests, preserve block offsets, and release write permission on stop.
    sample = bytes(range(256)) * 256 + bytes(reversed(range(256))) * 256
    for op in (0x2a, 0x28):
        incoming = op == 0x28
        cmd = struct.pack("<4sIIBBB", b"USBC", 8, len(sample), 128 * incoming, 0, 10)
        cmd += struct.pack(">BBIBHB6x", op, 0, 128, 0, 256, 0)
        assert disk.bulk(False, 31, cmd) == b""
        assert disk.bulk(incoming, len(sample), sample) == (sample if incoming else b"")
        assert disk.bulk(True, 13, b"") == struct.pack("<4sIIB", b"USBS", 8, 0, 0)
    assert scsi(0x28, True, b"")[0] == original
    disk.stop()
    assert not control.run(request)["file_writes"]
    print("ARM BOT, protected write, 128 KiB read/write, stall recovery and disk lease passed", flush=True)
    for mode in ("raw", "webcam", "ptp"):
        assert control.run(request, "mode", mode=mode)["mode"] == mode
        for page in (0x53540001, 0x57434201, 0x52415732):
            assert request(RAW, page)[0] == ERROR  # Live View off
    print("lease, readback, write denial, mode switching and idle guards passed", flush=True)


if __name__ == "__main__":
    with subprocess.Popen(["bash", str(here / "arm_bridge.sh")],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        pipe = Pipe(proc)
        try:
            exercise(pipe)
            legacy_cli(pipe)
        finally:
            proc.stdin.close()
        assert proc.wait() == 0
        print(f"PASS {pipe.commands} PTP commands through emulated session and ARM handlers")
