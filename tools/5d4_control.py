#!/usr/bin/env python3
"""Read the combined 5D4 bridge state and use its private diagnostic RAM."""
import argparse
from contextlib import contextmanager
import importlib
import json
from pathlib import Path
import struct
import sys
import zlib

bridge = importlib.import_module("5d4_raw_usb")
BASE = 0x55535000
MODES = ("ptp", "files", "raw", "webcam")
DISPLAY_MODES = MODES + ("ramdisk","camera_fs")
LIMIT = 65536
FIELDS = """
magic version uptime_ms mode mounted file_writes files_ready streaming
live_view movie_mode recording recording_custom resolution_code fps_code movie_select shooting_mode
gui_state af_mode drive_mode metering_mode battery_bars efic_temp_raw shutter_count shutter_plus_lv
lens_id focal_mm focus_cm aperture shutter iso iso_auto ae_eighths
wb_mode kelvin picture_style stabilization
raw_width raw_height raw_pitch raw_bits black_level white_level ui_lock unlock_requests
trace_state assert_count scratch_bytes available_shots
a_known a_lo a_hi b_known b_lo b_hi picture_quality shooting_type
""".split()


def decode_state(data):
    if len(data) != 4 * len(FIELDS):
        raise ValueError("unexpected state size")
    fields = dict(zip(FIELDS, struct.unpack(f"<{len(FIELDS)}I", data)))
    if fields.pop("magic") != BASE or fields["version"] != 1 or fields["mode"] >= len(DISPLAY_MODES):
        raise ValueError("incompatible USB state revision or mode")
    fields["mode"] = DISPLAY_MODES[fields["mode"]]
    for name in ("ae_eighths", "efic_temp_raw", "available_shots"):
        if fields[name] >= 1 << 31:
            fields[name] -= 1 << 32
    for card in ("a", "b"):
        size = fields.pop(card + "_lo") | (fields.pop(card + "_hi") << 32)
        fields[card + "_free_bytes"] = size if fields.pop(card + "_known") else None
    return fields


def run(request, action="state", data=None, mode=None):
    code, params = request(bridge.RAWUSB_OPCODE, bridge.CAPABILITIES)
    if code != 0x2001 or len(params) != 8:
        raise RuntimeError("bridge capabilities unavailable")
    magic, flags = struct.unpack("<II", params)
    if magic != bridge.CAPABILITIES or not flags & 0x800:
        raise RuntimeError("requires the combined rawusb build with control pages")

    if flags & 0x2000 and action not in ("state", "inspect"):
        raise RuntimeError("Confirm the USB mode with SET on the camera first")

    def get(page):
        code, meta, result = request(bridge.RAWUSB_OPCODE, page, download=True)
        if code != 0x2001 or not result or len(result) > LIMIT or len(meta) != 8:
            raise RuntimeError("data unavailable, empty or camera busy")
        if struct.unpack("<II", meta) != (len(result), zlib.crc32(result)):
            raise ValueError("USB length or CRC mismatch")
        return result

    if action == "inspect":
        state = decode_state(get(BASE))
        if flags & 0x1000:
            state["selector_waiting"] = bool(flags & 0x2000)
        if flags & 0x4000:
            values = struct.unpack("<8I", get(BASE + 5))
            state["selector"] = dict(zip(
                ("visible", "cursor", "wheel_events", "last_wheel", "paints",
                 "restores", "save_failures", "restore_skips"), values))
            state["selector"]["highlight"] = DISPLAY_MODES[values[1]]
        if flags & 0x8000:
            state["ramdisk"] = dict(zip(("state", "result", "commands"),
                                        struct.unpack("<3I", get(BASE + 6))))
        if flags & 0x10000:
            state["disk_io"] = dict(zip(("written_sectors", "verified_sectors", "out_packets",
                                         "max_packet", "error_length_plus_one"),
                                        struct.unpack("<5I", get(BASE + 7))))
        provider = get(BASE + 4)
        if provider not in (bytes(4), struct.pack("<I", 1)):
            raise ValueError("invalid optional volume flag")
        state["c_provider_registered"] = bool(provider[0])
        code, _, ids = request(0x1004, download=True)
        if code != 0x2001 or not ids or len(ids) < 4 or len(ids) != 4 + 4 * struct.unpack_from("<I", ids)[0]:
            raise ValueError("invalid Canon storage ID list")
        state["ptp_storage_ids"] = [hex(i) for i, in struct.iter_unpack("<I", ids[4:])]
        return state
    if action == "mode":
        page = BASE + 16 + MODES.index(mode)
        code, reply = request(bridge.RAWUSB_OPCODE, page)
        if code != 0x2001 or reply != struct.pack("<I", page):
            raise RuntimeError("mode unavailable, mounted or busy")
    elif action == "put":
        if not data or len(data) > LIMIT:
            raise ValueError("scratch accepts 1 to 65536 bytes")
        payload = data + struct.pack("<I", zlib.crc32(data))
        code, _ = request(bridge.RAWUSB_OPCODE, BASE + 1, upload=payload)
        if code != 0x2001 or get(BASE + 2) != data:
            raise RuntimeError("scratch write or readback failed")
    elif action == "get":
        return get(BASE + 2)
    elif action == "clear":
        code, _ = request(bridge.RAWUSB_OPCODE, BASE + 3)
        if code != 0x2001:
            raise RuntimeError("scratch release failed")
    elif action != "state":
        raise ValueError("unknown control action")
    return decode_state(get(BASE))


@contextmanager
def session():
    import usb.core
    import usb.util
    devices = list(usb.core.find(find_all=True, idVendor=0x04a9, idProduct=0x3281))
    if len(devices) != 1:
        raise RuntimeError("connect exactly one 5D4 and close other USB tools")
    dev = devices[0]
    intf = dev.get_active_configuration()[(0, 0)]
    if intf.bInterfaceClass != 6:
        raise RuntimeError("camera needs its PTP interface")
    incoming, outgoing = (next(ep for ep in intf if ep.bEndpointAddress == addr)
                          for addr in (0x81, 0x02))
    tid = 0
    broken = False

    def request(op, *args, **kwargs):
        nonlocal tid, broken
        tid += 1
        broken = True
        reply = bridge.exchange(incoming, outgoing, op, tid, *args, **kwargs)
        broken = False
        return reply

    usb.util.claim_interface(dev, 0)
    try:
        if bridge.exchange(incoming, outgoing, 0x1002, 0, 1)[0] != 0x2001:
            raise RuntimeError("cannot open an exclusive PTP session")
        try:
            yield request
        finally:
            if not broken and request(0x1003)[0] != 0x2001:
                raise RuntimeError("CloseSession failed")
    finally:
        try:
            usb.util.release_interface(dev, 0)
        finally:
            usb.util.dispose_resources(dev)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    sub.add_parser("state")
    sub.add_parser("inspect", help="read state, optional C provider flag and Canon storage IDs")
    sub.add_parser("mode").add_argument("mode", choices=MODES)
    sub.add_parser("put", help="replace scratch RAM and verify").add_argument("file", type=Path)
    sub.add_parser("get", help="save scratch RAM, refusing overwrite").add_argument("file", type=Path)
    sub.add_parser("clear")
    args = parser.parse_args()
    data = None
    if args.action == "put":
        with args.file.open("rb") as src:
            data = src.read(LIMIT + 1)
        if not data or len(data) > LIMIT:
            parser.error("scratch accepts 1 to 65536 bytes")
    with session() as request:
        result = run(request, args.action, data, getattr(args, "mode", None))
    if args.action == "get":
        with args.file.open("xb") as out:
            out.write(result)
    else:
        print(json.dumps(result, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, ValueError, ImportError) as exc:
        sys.exit(str(exc))
