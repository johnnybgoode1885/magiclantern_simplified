#!/usr/bin/env python3
"""Read 5D4 diagnostics and install Magic Lantern updates over USB PTP."""

import argparse
from bisect import bisect_right
import json
from pathlib import Path
import re
import struct
import sys
import time
import zlib
from zipfile import ZipFile

RAWUSB_OPCODE = 0xA1E9
CAPABILITIES = 0x5241570F
TRACE_STATUS = 0x52415722
USB_STATUS = 0x52415723
RAW_PROGRESS = 0x52415724
RELOAD_PROBE = 0x52415725
TRACE_STATES = (
    "no trace started since boot", "waiting for movie Live View", "armed",
    "movie Live View unavailable", "trace allocation failed", "trace buffered in RAM",
    "trace saved to card and RAM", "card save failed, trace buffered in RAM",
)
PEPPER_FRAME_DOWNLOAD = 0x52415714
PEPPER_BURST_DOWNLOAD = (0x52415715, 0x52415716)
PEPPER_FRAME_BYTES = 6156 * 2166
FILE_LIMIT = 512 * 1024
WEBCAM_FRAME = 0x57434201
WEBCAM_FRAME_BYTES = 1856 * 506  # the largest Live View preview
MLV_CHUNK_PAGE = 0x46000000
MLV_CHUNK_BYTES = 1 << 20
UPDATE_LIMIT = 2 * 1024 * 1024
LOG_FILES = ("RAWTRACE.CSV", "RAWEDMAC.CSV", "RAWVIDEO.TXT", "USBTRACE.CSV")


def pepper_handoff_timing(writer_requests, reader_requests, completions, redirects=()):
    """Pair reader events with the preceding writer generation in this 4K trace."""
    if not writer_requests or not reader_requests:
        return {}

    address_mask = 0x3fffffff
    origin = writer_requests[0]["tick_us"]

    def tick(value):
        return (value - origin + 0x80000000) % 0x100000000 - 0x80000000

    writer_ticks = [tick(record["tick_us"]) for record in writer_requests]
    reader_ticks = [tick(record["tick_us"]) for record in reader_requests]
    writer_slots = [int(record["address"], 16) & address_mask for record in writer_requests]
    reader_slots = [int(record["address"], 16) & address_mask for record in reader_requests]
    writer_to_reader, reader_to_complete, complete_to_reuse = [], [], []
    redirected_reads = [frame for frame in redirects
                        if frame["state"] in ("reader redirected", "reader complete")]
    confirmed_redirects = set()
    mismatches = 0
    previous_read = -1

    for completion in completions:
        completed = tick(completion["tick_us"])
        read = bisect_right(reader_ticks, completed) - 1
        if read < 0:
            continue
        requested = reader_ticks[read]
        slot = reader_slots[read]
        # Match the original slot and the same handoff window used by the camera hook.
        first = bisect_right(writer_ticks, requested - 70000)
        last = bisect_right(writer_ticks, requested - 40000)
        writers = [index for index in range(first, last) if writer_slots[index] == slot]
        if not writers and requested < writer_ticks[0] + 70000:
            continue
        if len(writers) != 1:
            mismatches += 1
            continue
        written = writers[0]
        redirects_for_read = [index for index, frame in enumerate(redirected_reads)
                              if abs(tick(frame["writer_tick_us"]) - writer_ticks[written]) < 1000 and
                              abs(tick(frame["reader_tick_us"]) - requested) < 1000]
        if len(redirects_for_read) > 1:
            mismatches += 1
            continue
        redirect = redirects_for_read[0] if redirects_for_read else None
        target = slot if redirect is None else int(redirected_reads[redirect]["address"], 16) & address_mask
        next_write = next((time for time, address in zip(writer_ticks[written + 1:],
                                                         writer_slots[written + 1:])
                           if address == slot), None)
        if (read == previous_read or completion["state"] != 0 or
                (redirect is None and next_write is not None and next_write <= completed) or
                int(completion["reader_live"], 16) != target + PEPPER_FRAME_BYTES):
            mismatches += 1
            continue

        previous_read = read
        writer_to_reader.append(requested - writer_ticks[written])
        reader_to_complete.append(completed - requested)
        if redirect is not None:
            confirmed_redirects.add(redirect)
        elif next_write is not None:
            complete_to_reuse.append(next_write - completed)

    def bounds(values):
        return [min(values), max(values)] if values else None

    return dict(paired_frames=len(writer_to_reader), mismatches=mismatches,
                matched_redirects=len(confirmed_redirects),
                unmatched_redirects=len(redirected_reads) - len(confirmed_redirects),
                writer_to_reader_us=bounds(writer_to_reader),
                reader_to_completion_us=bounds(reader_to_complete),
                completion_to_next_writer_us=bounds(complete_to_reuse))


def exchange(incoming, outgoing, opcode, transaction, *params, upload=None, download=False,
             response_timeout=None):
    command = struct.pack("<IHHI" + "I" * len(params),
                          12 + 4 * len(params), 1, opcode, transaction, *params)
    if outgoing.write(command, timeout=1500) != len(command):
        raise RuntimeError("short PTP command write")

    if upload is not None:
        packet = struct.pack("<IHHI", 12 + len(upload), 2, opcode, transaction) + upload
        if outgoing.write(packet, timeout=5000) != len(packet):
            raise RuntimeError("short PTP data write")

    if response_timeout is None:
        response_timeout = 30000 if upload is not None else 5000
    response = bytes(incoming.read(64 * 1024, timeout=response_timeout))
    data = None
    if download and len(response) >= 12:
        length, kind, code, tid = struct.unpack_from("<IHHI", response)
        if kind == 2:
            download_limit = (PEPPER_FRAME_BYTES if opcode == RAWUSB_OPCODE and
                              params in ((PEPPER_FRAME_DOWNLOAD,), (PEPPER_BURST_DOWNLOAD[0],), (PEPPER_BURST_DOWNLOAD[1],)) else FILE_LIMIT)
            if opcode == RAWUSB_OPCODE and len(params) == 1 and (params[0] & 0xff000000) == MLV_CHUNK_PAGE:
                download_limit = MLV_CHUNK_BYTES
            elif opcode == RAWUSB_OPCODE and params == (WEBCAM_FRAME,):
                download_limit = WEBCAM_FRAME_BYTES
            if code != opcode or tid != transaction or not 12 <= length <= 12 + download_limit:
                raise RuntimeError("invalid PTP data container")
            packet = bytearray(response)
            while len(packet) < length:
                packet.extend(incoming.read(64 * 1024, timeout=5000))
            data = bytes(packet[12:length])
            response = bytes(packet[length:]) or bytes(incoming.read(512, timeout=5000))
    if len(response) < 12:
        raise RuntimeError("short PTP response")
    length, kind, code, tid = struct.unpack_from("<IHHI", response)
    if length != len(response) or kind != 3 or tid != transaction:
        raise RuntimeError("unexpected PTP response")
    return (code, response[12:], data) if download else (code, response[12:])


def update_record(name, data):
    return struct.pack("<9sI", name.encode("ascii"), zlib.crc32(data)) + data


def module_record(path, data):
    if path.suffix.lower() != ".mo" or not re.fullmatch("[a-z0-9][a-z0-9_]{0,8}", path.stem):
        raise ValueError("expected a .mo file with a lowercase module name of up to nine characters")
    if not (52 <= len(data) <= FILE_LIMIT - 13 and data[:7] == b"\x7fELF\x01\x01\x01"
            and struct.unpack_from("<HH", data, 16) == (1, 40)):
        raise ValueError("expected a relocatable ARM module under 512 KiB")
    return update_record(path.stem, data)


def module_payload(path):
    path = Path(path)
    with path.open("rb") as file:
        return module_record(path, file.read(FILE_LIMIT))


def build_payload(path, skip_long_names=False):
    def read_file(archive, member):
        with archive.open(member) as file:
            data = file.read(FILE_LIMIT + 1)
        if len(data) > FILE_LIMIT:
            raise ValueError(f"{member} exceeds the per-file limit")
        return data

    with ZipFile(path) as archive:
        symbols = read_file(archive, "ML/modules/5D4_133.sym")
        if not re.fullmatch(rb"(?:[0-9a-fA-F]{8} [^\x00-\x20\x7f]+\r?\n)+", symbols):
            raise ValueError("invalid 5D IV 1.3.3 module symbol file")
        boot = read_file(archive, "autoexec.bin")
        if (len(boot) < 8 or len(boot) % 4 or boot[-8:-4] != b"\x13\xff\x2f\xe1"
                or b"ML/MODULES/5D4_133.sym\0" not in boot):
            raise ValueError("expected a 5D IV 1.3.3 autoexec.bin")
        checksum = 0
        for (word,) in struct.iter_unpack("<I", boot):
            checksum ^= word
        if checksum:
            raise ValueError("invalid autoexec.bin boot checksum")
        modules = [member for member in archive.namelist()
                   if re.fullmatch(r"ML/modules/[^/]+\.mo", member)]
        if len(modules) > 22 or len(modules) != len(set(modules)):
            raise ValueError("too many or duplicate modules in the build")
        if "ML/modules/rawusb.mo" not in modules:
            raise ValueError("build must include rawusb.mo to keep USB debugging available")
        if skip_long_names:
            skipped = [member for member in modules if len(Path(member).stem) > 8]
            for member in skipped:
                print(f"USB bundle skips until bridge restart: {member}", file=sys.stderr)
            modules = [member for member in modules if member not in skipped]
        records = [update_record("@symbols", symbols)]
        records.extend(module_record(Path(member), read_file(archive, member)) for member in modules)
        records.append(update_record("@boot", boot))
    payload = b"".join(struct.pack("<I", len(record)) + record for record in records)
    if len(payload) > UPDATE_LIMIT:
        raise ValueError("build update exceeds the 2 MiB transfer limit")
    return payload


def pepper_burst_timing(burst, writer_requests):
    if len(burst) != 2 or any(frame["state"] != "reader complete" for frame in burst):
        return None

    tick_mask = 0xffffffff
    matched = []
    for frame in burst:
        slot = int(frame["address"], 16) & 0x20000000
        candidates = [index for index, event in enumerate(writer_requests)
                      if (int(event["address"], 16) & 0x20000000) == slot and
                      ((frame["writer_tick_us"] - event["tick_us"]) & tick_mask) < 1000]
        if len(candidates) != 1:
            break
        matched.append(candidates[0])

    timing = {"frame_interval_us": (burst[1]["writer_tick_us"] - burst[0]["writer_tick_us"]) & tick_mask}
    if len(matched) == 2 and matched[0] < matched[1]:
        timing["canon_writer_events_between"] = matched[1] - matched[0] - 1
    return timing


def download_pepper_frame(request, page, path):
    code, params, data = request(RAWUSB_OPCODE, page, download=True, response_timeout=15000)
    if code != 0x2001:
        raise RuntimeError(f"Pepper frame unavailable: {code:#06x}")
    if (data is None or len(data) != PEPPER_FRAME_BYTES or len(params) != 8 or
            struct.unpack("<II", params) != (len(data), zlib.crc32(data))):
        raise RuntimeError("Pepper frame length or checksum mismatch")
    with path.open("xb") as frame_file:
        frame_file.write(data)


def probe(remote_live_view=False, logs_dir=None, module=None, build=None, *, trace_usb=False,
          raw_progress=False, reload_probe=None, pepper_export=None, pepper_frame=None,
          pepper_frame_index=0, burst_dir=None, mpu_boot=None, probe_words=0):
    if sum(payload is not None for payload in (module, build, reload_probe)) > 1:
        raise ValueError("choose one update per session")
    update = reload_probe if reload_probe is not None else (build if build is not None else module)
    if burst_dir is not None:
        if reload_probe is None or remote_live_view or trace_usb or pepper_frame is not None:
            raise ValueError("burst capture requires a probe reload in local Movie Live View")
        burst_dir.mkdir(parents=True, exist_ok=True)
        if any(burst_dir.iterdir()):
            raise ValueError("burst capture requires an empty output directory")
        raw_progress = True
    if remote_live_view and (logs_dir is not None or build is not None or module is not None or pepper_frame is not None or mpu_boot is not None):
        raise ValueError("log retrieval and module uploads run with remote Live View disabled")
    # A probe reload may run with remote Live View: Canon's viewfinder is started
    # before the probe runs and stays up through it, so lv/movie-mode probes fire.
    if trace_usb and (logs_dir is None or remote_live_view or update is not None):
        raise ValueError("USB transition timing requires log retrieval without camera controls or updates")
    import usb.core
    import usb.util

    interfaces = [
        (camera, interface)
        for camera in usb.core.find(find_all=True, idVendor=0x04A9)
        for interface in camera.get_active_configuration()
        if (interface.bInterfaceClass, interface.bAlternateSetting) == (6, 0)
    ]
    if len(interfaces) != 1:
        raise RuntimeError("connect exactly one Canon camera in USB PTP mode")

    camera, interface = interfaces[0]
    number = interface.bInterfaceNumber
    try:
        if camera.is_kernel_driver_active(number):
            raise RuntimeError("PTP interface is busy")
        endpoints = [
            endpoint for endpoint in interface
            if usb.util.endpoint_type(endpoint.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK
        ]
        incoming, = [endpoint for endpoint in endpoints if endpoint.bEndpointAddress & 0x80]
        outgoing, = [endpoint for endpoint in endpoints if not endpoint.bEndpointAddress & 0x80]
        usb.util.claim_interface(camera, number)
        try:
            if trace_usb:
                # Allow cable attach/enumeration to settle before sending any PTP command.
                time.sleep(3)
                open_started = time.monotonic()
            code, _ = exchange(incoming, outgoing, 0x1002, 0, 1)
            if code != 0x2001:
                raise RuntimeError(f"OpenSession failed: {code:#06x}")
            if trace_usb:
                open_completed = time.monotonic()
            transaction = 0

            def request(opcode, *params, **kwargs):
                nonlocal transaction
                transaction += 1
                return exchange(incoming, outgoing, opcode, transaction, *params, **kwargs)

            def control(opcode, *params):
                status, _ = request(opcode, *params)
                if status != 0x2001:
                    raise RuntimeError(f"Canon PTP {opcode:#06x}: {status:#06x}")

            remote = viewfinder = False
            try:
                if remote_live_view:
                    control(0x9114, 1)  # SetRemoteMode
                    remote = True
                    control(0x9151)  # InitiateViewfinder
                    viewfinder = True
                    time.sleep(1)
                if trace_usb:
                    # Align the host intervals with the first bridge request in USBTRACE.CSV.
                    time.sleep(2)
                    bridge_started = time.monotonic()
                code, payload = request(RAWUSB_OPCODE)
                detail = mode = None
                if code == 0x2001 and len(payload) == 20:
                    version, flags, *_ = struct.unpack("<5I", payload)
                    if version == 2 and flags & 16:
                        for page in (0x52415701, 0x52415702):
                            page_code, values = request(RAWUSB_OPCODE, page)
                            if page_code != 0x2001 or len(values) != 20:
                                raise RuntimeError(f"RAW snapshot page unavailable: {page_code:#06x}")
                            if page == 0x52415701:
                                detail = dict(zip(
                                    ("canon_buffer", "ml_buffer", "ml_width", "ml_height", "ml_pitch"),
                                    struct.unpack("<5I", values),
                                ))
                            else:
                                mode = dict(zip(
                                    ("canon_resolution", "canon_fps", "movie_select", "shooting_mode", "gui_state"),
                                    struct.unpack("<5I", values),
                                ))
                if code != 0x2001 or len(payload) != 20:
                    raise RuntimeError(f"RAW status unavailable: {code:#06x}")
                upload_armed = False
                trace_status = None
                usb_status = None
                progress = None
                probe_rows = None
                if logs_dir is not None or update is not None or raw_progress or mpu_boot is not None or probe_words:
                    cap_code, capabilities = request(RAWUSB_OPCODE, CAPABILITIES)
                    if (cap_code != 0x2001 or len(capabilities) != 8 or
                            struct.unpack_from("<I", capabilities)[0] != CAPABILITIES):
                        raise RuntimeError("Install the updated rawusb.mo for USB file transfers")
                    bridge_flags = struct.unpack_from("<I", capabilities, 4)[0]
                    if build is not None and not bridge_flags & 4:
                        raise RuntimeError("Install the updated rawusb.mo for full build updates")
                    upload_armed = bool(bridge_flags & 1)
                    if reload_probe is not None:
                        if not bridge_flags & 64:
                            raise RuntimeError("Install and restart into the new rawusb.mo first")
                        reload_code, _ = request(RAWUSB_OPCODE, RELOAD_PROBE, upload=reload_probe)
                        if reload_code != 0x2001:
                            raise RuntimeError(f"RAW probe reload failed: {reload_code:#06x}")
                    if logs_dir is not None and bridge_flags & 2:
                        deadline = time.monotonic() + 22
                        while bridge_flags & 2 and time.monotonic() < deadline:
                            time.sleep(0.5)
                            cap_code, capabilities = request(RAWUSB_OPCODE, CAPABILITIES)
                            if (cap_code != 0x2001 or len(capabilities) != 8 or
                                    struct.unpack_from("<I", capabilities)[0] != CAPABILITIES):
                                raise RuntimeError("USB bridge became unavailable during the trace")
                            bridge_flags = struct.unpack_from("<I", capabilities, 4)[0]
                    if logs_dir is not None and bridge_flags & 8:
                        status_code, trace_params = request(RAWUSB_OPCODE, TRACE_STATUS)
                        if (status_code == 0x2001 and len(trace_params) == 8 and
                                struct.unpack_from("<I", trace_params)[0] == TRACE_STATUS):
                            trace_state = struct.unpack_from("<I", trace_params, 4)[0]
                            if trace_state < len(TRACE_STATES):
                                trace_status = TRACE_STATES[trace_state]
                    if bridge_flags & 16:
                        status_code, usb_params = request(RAWUSB_OPCODE, USB_STATUS)
                        if status_code != 0x2001 or len(usb_params) != 20:
                            raise RuntimeError("USB live status unavailable")
                        page, live, lock, unlocks, bayer = struct.unpack("<5I", usb_params)
                        if page != USB_STATUS:
                            raise RuntimeError("unexpected USB live status page")
                        usb_status = {
                            "live_view": bool(live),
                            "icu_ui_lock": f"{lock:#010x}",
                            "unlock_requests": unlocks,
                            "bayer_writes": bayer,
                        }
                    if probe_words:
                        # Raw words from a reloaded diagnostic probe, one PTP request per row.
                        if not bridge_flags & 32:
                            raise RuntimeError("Load the updated rawusb.mo for probe requests")
                        probe_rows = []
                        for _ in range(probe_words):
                            row_code, row = request(RAWUSB_OPCODE, RAW_PROGRESS, response_timeout=70000)
                            if row_code != 0x2001 or len(row) != 20:
                                raise RuntimeError(f"probe request failed: {row_code:#06x}")
                            probe_rows.append([f"{word:#010x}" for word in struct.unpack("<5I", row)[1:]])
                    if raw_progress:
                        if not bridge_flags & 32:
                            raise RuntimeError("Load the updated rawusb.mo for RAW progress sampling")
                        status_code, progress_params = request(RAWUSB_OPCODE, RAW_PROGRESS,
                                                               response_timeout=70000)
                        if status_code != 0x2001 or len(progress_params) != 20:
                            raise RuntimeError("RAW progress unavailable")
                        page, elapsed, writes, valid, changed = struct.unpack("<5I", progress_params)
                        if page != RAW_PROGRESS:
                            raise RuntimeError("unexpected RAW progress page")
                        if elapsed == 0x4D4A50E1:
                            reasons = {
                                1: "Movie Live View required with ML RAW off",
                                2: "Bayer buffer unavailable",
                                3: "Movie Live View lost or ML recording started",
                                4: "Canon recording state not observed before timeout",
                                5: "Automatic clip requires idle 4K/25 Movie Live View and a fresh probe reload",
                                6: "Canon recording did not stop within the probe timeout",
                                7: "No suitable private RAW frame buffer available",
                                8: "Canon recording started but no private RAW buffer was available in the other address half",
                                9: "Canon recording card has less than 256 MiB free",
                                10: "ML card has less than 32 MiB free for RAW after reserving space for the Canon clip",
                            }
                            progress = dict(
                                canon_recording_detected=False,
                                failure=reasons.get(writes, f"unknown probe failure {writes}"),
                                live_view=bool(valid & 1),
                                movie_mode=bool(valid & 2),
                                ml_recording=bool(valid & 4),
                                bayer_enabled=bool(valid & 8),
                                canon_recording_state=changed,
                            )
                        elif elapsed in (0x4D4A5038, 0x4D4A5039, 0x4D4A503A, 0x4D4A503B, 0x4D4A503C, 0x4D4A503D, 0x4D4A503E, 0x4D4A503F, 0x4D4A5040, 0x4D4A5041, 0x4D4A5042, 0x4D4A5043, 0x4D4A5044, 0x4D4A5045, 0x4D4A5046, 0x4D4A5047, 0x4D4A5048, 0x4D4A5049, 0x4D4A504A, 0x4D4A504B, 0x4D4A504C, 0x4D4A504D, 0x4D4A504E, 0x4D4A504F, 0x4D4A5050, 0x4D4A5051, 0x4D4A5052, 0x4D4A5053, 0x4D4A5054):
                            counter_names = {
                                0x4D4A5038: ("matching_shadow_polls", "idle_shadow_polls"),
                                0x4D4A5039: ("busy_to_idle", "dma_passed_sample_rows"),
                                0x4D4A503A: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A503B: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A503C: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A503D: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A503E: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A503F: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5040: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5041: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5042: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5043: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5044: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5045: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5046: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5047: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5048: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5049: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504A: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504B: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504C: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504D: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504E: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A504F: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5050: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5051: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5052: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5053: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                                0x4D4A5054: ("dma_switched_to_other_slot", "dma_passed_sample_rows"),
                            }
                            first_counter, second_counter = counter_names[elapsed]
                            progress = dict(
                                canon_recording_detected=True,
                                elapsed_ms=(writes & 0x3f) * 64,
                                bayer_writes=(writes >> 7) & 0x3f,
                                valid_fingerprints=(writes >> 13) & 0x3f,
                                fingerprint_changes=(writes >> 19) & 0x3f,
                                encoder_requests=(writes >> 25) & 0x3f,
                                mem1_zero_seen=bool(writes & (1 << 31)),
                                mem1_nonzero_seen=bool(writes & (1 << 6)),
                                pepper_slots={
                                    address: dict(completed_samples=counts & 0xff,
                                                  fingerprint_changes=(counts >> 8) & 0xff,
                                                  **{first_counter: (counts >> 16) & 0xff,
                                                     second_counter: counts >> 24})
                                    for address, counts in zip(("0x43b50000", "0x761a8000"),
                                                               (valid, changed))
                                },
                            )
                            if elapsed in (0x4D4A503B, 0x4D4A503C, 0x4D4A503D, 0x4D4A503E, 0x4D4A503F, 0x4D4A5040, 0x4D4A5041, 0x4D4A5042, 0x4D4A5043, 0x4D4A5044, 0x4D4A5045, 0x4D4A5046, 0x4D4A5047, 0x4D4A5048, 0x4D4A5049, 0x4D4A504A, 0x4D4A504B, 0x4D4A504C, 0x4D4A504D, 0x4D4A504E, 0x4D4A504F, 0x4D4A5050, 0x4D4A5051, 0x4D4A5052, 0x4D4A5053, 0x4D4A5054):
                                progress.pop("elapsed_ms")
                                frames = writes & 0x3f
                                frame_limit, frame_words = (8, 26) if elapsed == 0x4D4A503B else (4, 87)
                                if frames > frame_limit:
                                    raise RuntimeError("invalid Pepper sample count")
                                samples = bytearray()
                                pixel_words = frames * frame_words
                                register_addresses = (
                                    0xd0008094, 0xd0008264, 0xd0008268, 0xd0008bf0,
                                    0xd0008124, 0xd000827c, 0xd0008c58,
                                    0xd003724c, 0xd0037254, 0xd0037258, 0xd0037264,
                                    0xd0008064, 0xd0008074, 0xd0008084, 0xd00371fc, 0xd0037224,
                                    0xd0008068, 0xd0008078, 0xd0008088, 0xd0037200, 0xd0037228,
                                ) if elapsed >= 0x4D4A503E or (elapsed == 0x4D4A503D and frames) else ()
                                route_words = {0x4D4A503E: 18, 0x4D4A503F: 20, 0x4D4A5040: 22, 0x4D4A5041: 33, 0x4D4A5042: 43, 0x4D4A5043: 47, 0x4D4A5044: 51, 0x4D4A5045: 56, 0x4D4A5046: 56, 0x4D4A5047: 60, 0x4D4A5048: 68, 0x4D4A5049: 381, 0x4D4A504A: 581, 0x4D4A504B: 600, 0x4D4A504C: 605, 0x4D4A504D: 760, 0x4D4A504E: 880, 0x4D4A504F: 1010, 0x4D4A5050: 1332, 0x4D4A5051: 1462, 0x4D4A5052: 1468, 0x4D4A5053: 1474, 0x4D4A5054: 1475}.get(elapsed, 4 if register_addresses else 0)
                                for _ in range((pixel_words + len(register_addresses) + route_words + 2) // 3):
                                    code, packet = request(RAWUSB_OPCODE, RAW_PROGRESS)
                                    if (code != 0x2001 or len(packet) != 20 or
                                            struct.unpack_from("<2I", packet) != (RAW_PROGRESS, 0x4D4A50B0)):
                                        raise RuntimeError("invalid Pepper sample packet")
                                    samples.extend(packet[8:])
                                progress["exported_samples"] = frames
                                if register_addresses:
                                    registers = struct.unpack_from(f"<{len(register_addresses)}I",
                                                                   samples, pixel_words * 4)
                                    progress["pepper_register_shadow"] = {
                                        f"{address:#010x}": f"{value:#010x}"
                                        for address, value in zip(register_addresses, registers)
                                    }
                                    input_addr, output_addr, low_mask, high_mask = struct.unpack_from(
                                        "<4I", samples, (pixel_words + len(register_addresses)) * 4)
                                    mask = low_mask | (high_mask << 32)
                                    progress["pepper_route"] = dict(
                                        yuv_descriptor_in_crw=f"{input_addr:#010x}",
                                        yuv_descriptor_wr_raw=f"{output_addr:#010x}",
                                        edmac_channels_matching_slots=[i for i in range(50) if mask & (1 << i)],
                                    )
                                if elapsed >= 0x4D4A503E:
                                    reader = struct.unpack_from(f"<{18 if elapsed >= 0x4D4A5040 else route_words - 4}I", samples,
                                                                (pixel_words + len(register_addresses) + 4) * 4)
                                    progress["pepper_reader"] = dict(
                                        channel=41,
                                        selector_code=f"{reader[0]:#010x}",
                                        geometry=f"{reader[1]:#010x}",
                                        matching_selector_endpoints=[
                                            i for i in range(134) if reader[2 + i // 32] & (1 << (i % 32))
                                        ],
                                        active_polls=reader[7],
                                        slot_polls=list(reader[8:10]),
                                        slot_switches=reader[10],
                                        writer_same_slot_polls=reader[11],
                                        max_slot_offsets=list(reader[12:14]),
                                    )
                                    if elapsed >= 0x4D4A503F:
                                        progress["pepper_reader"].update(
                                            observed_state_bits=f"{reader[14]:#010x}",
                                            live_address_changes=reader[15],
                                        )
                                    if elapsed >= 0x4D4A5040:
                                        reader_status = progress["pepper_reader"]
                                        reader_status["advancing_polls"] = reader_status.pop("active_polls")
                                        reader_status["endpoint_62_control_shadow"] = f"{reader[16]:#010x}"
                                        reader_status["reader_ahead_on_same_slot_polls"] = reader[17]
                                if elapsed >= 0x4D4A5041:
                                    setup = struct.unpack_from("<11I", samples,
                                                               (pixel_words + len(register_addresses) + 22) * 4)
                                    progress["pepper_path_setup"] = {
                                        name: dict(raw_write_channel=setup[i + 1],
                                                   crw_read_channel=setup[i + 2],
                                                   presel_blocks_for_62=[j for j in range(32)
                                                                         if setup[i + 3] & (1 << j)])
                                        if setup[i] else None
                                        for name, i in (("bayer", 0), ("yuv", 4))
                                    }
                                    progress["pepper_path_setup"]["engine_select_shadow"] = {
                                        f"{address:#010x}": f"{value:#010x}"
                                        for address, value in zip((0xd0037010, 0xd0037014, 0xd0037018), setup[8:])
                                    }
                                    if elapsed >= 0x4D4A5042:
                                        direct = struct.unpack_from(
                                            "<10I", samples, (pixel_words + len(register_addresses) + 33) * 4)
                                        progress["direct_ss_setup"] = dict(
                                            path_flags=f"{direct[0]:#010x}",
                                            input_phase=direct[1],
                                            adjusted_phase=direct[2],
                                            horizontal_phase_delta=direct[3] - direct[4],
                                            vertical_phase_delta=direct[5] - direct[6],
                                            cleur_control=[f"{value:#010x}" for value in direct[7:9]],
                                            engine_select_7028=f"{direct[9]:#010x}",
                                        )
                                    if elapsed >= 0x4D4A5043:
                                        present, through, width, xmode = struct.unpack_from(
                                            "<4I", samples, (pixel_words + len(register_addresses) + 43) * 4)
                                        progress["bayer_pack32"] = dict(
                                            through=through, bit_width=width, dmac_xmode=xmode,
                                        ) if present else None
                                    if elapsed >= 0x4D4A5044:
                                        dma_modes = struct.unpack_from(
                                            "<4I", samples, (pixel_words + len(register_addresses) + 47) * 4)
                                        progress["pepper_dma_mode_shadow"] = {
                                            f"{address:#010x}": f"{value:#010x}"
                                            for address, value in zip(
                                                (0xd0058cd0, 0xd0058cd8, 0xd00580d0, 0xd00580d8), dma_modes)
                                        }
                                    if elapsed >= 0x4D4A5045:
                                        tail = struct.unpack_from(
                                            "<5I", samples, (pixel_words + len(register_addresses) + 51) * 4)
                                        progress["pepper_writer_tail"] = dict(
                                            max_slot_offsets=list(tail[:2]),
                                            max_slot_rows=[offset // 6156 for offset in tail[:2]],
                                            exported_tail_samples_by_slot=list(tail[2:4]),
                                            fast_poll_windows=tail[4],
                                            bottom_patch_first_row=2164 if elapsed >= 0x4D4A5046 else 2163,
                                        )
                                    if elapsed >= 0x4D4A5047:
                                        bounds = struct.unpack_from(
                                            "<4I", samples, (pixel_words + len(register_addresses) + 56) * 4)
                                        progress["pepper_reuse_window_us"] = {
                                            address: dict(lower=lower, upper=upper) if upper else None
                                            for address, (lower, upper) in zip(
                                                ("0x43b50000", "0x761a8000"), (bounds[:2], bounds[2:]))
                                        }
                                    if elapsed == 0x4D4A5048:
                                        status, attempts, buffered, partial, copy_us, chunk_us, total_us, card_us = (
                                            struct.unpack_from("<8I", samples,
                                                               (pixel_words + len(register_addresses) + 60) * 4)
                                        )
                                        statuses = (
                                            "allocation failed", "DMA channel unavailable", "no early writer poll",
                                            "reuse deadline or recording ended", "DMA copy error", "copy check failed",
                                            "Canon recording did not stop in time", "card save failed or file exists",
                                            "saved", "DMA channel release failed",
                                        )
                                        progress["pepper_capture"] = dict(
                                            status=statuses[status - 1] if 1 <= status <= len(statuses) else status,
                                            attempts=attempts, buffered_bytes=buffered, best_partial_bytes=partial,
                                            last_attempt_copy_us=copy_us, last_attempt_max_chunk_us=chunk_us,
                                            last_attempt_elapsed_us=total_us, card_write_and_close_us=card_us or None,
                                            sample_on_camera="ML/LOGS/PEPPER12.RAW" if status == 9 else None,
                                            card_write_mb_s=round(6156 * 2166 / card_us, 1) if card_us else None,
                                        )
                                    if elapsed in (0x4D4A5049, 0x4D4A504A, 0x4D4A504B, 0x4D4A504C, 0x4D4A504D, 0x4D4A504E, 0x4D4A504F, 0x4D4A5050, 0x4D4A5051, 0x4D4A5052, 0x4D4A5053, 0x4D4A5054):
                                        offset = (pixel_words + len(register_addresses) + 60) * 4
                                        count, = struct.unpack_from("<I", samples, offset)
                                        if count > 40:
                                            raise RuntimeError("invalid Pepper address trace count")
                                        fields = ("tick_us", "raw_write", "sb_hivh_read", "crw_read",
                                                  "writer_shadow", "reader_shadow", "writer_live", "reader_live")
                                        if elapsed >= 0x4D4A504A:
                                            fields += ("reader_callback", "reader_context", "reader_state",
                                                       "reader_irq_status", "reader_at_end")
                                        if elapsed >= 0x4D4A504D:
                                            fields += ("multi_operation", "multi_stage_source",
                                                       "multi_request", "multi_reader_address")
                                        if elapsed >= 0x4D4A504E:
                                            fields += ("writer_dispatch_table", "writer_update_handler",
                                                       "writer_descriptor")
                                        end = offset + 4 + count * len(fields) * 4
                                        trace = struct.iter_unpack(f"<{len(fields)}I", samples[offset + 4:end])
                                        progress["pepper_addresses"] = [
                                            dict(zip(fields, (tick, *(f"{value:#010x}" for value in addresses))))
                                            for tick, *addresses in trace
                                        ]
                                        if elapsed >= 0x4D4A504B:
                                            multi_offset = offset + (1 + 40 * len(fields)) * 4
                                            present, flags, channel = struct.unpack_from("<3I", samples, multi_offset)
                                            if present == 1:
                                                progress["pepper_multi"] = dict(
                                                    flags=f"{flags:#010x}", channel=channel,
                                                    callback_thumb=samples[multi_offset + 12:multi_offset + 76].hex(),
                                                )
                                        if elapsed == 0x4D4A504C:
                                            status, copied, dma_us, window_us, slot = struct.unpack_from(
                                                "<5I", samples, multi_offset + 76
                                            )
                                            statuses = (
                                                "no eligible writer transition", "allocation failed",
                                                "DMA channel unavailable", "copy window expired",
                                                "DMA copy failed", "sample mismatch", "DMA release failed",
                                                "Canon recording still active", "card save failed or file exists", "saved",
                                            )
                                            progress["pepper_banded_copy"] = dict(
                                                status=statuses[status - 1] if 1 <= status <= len(statuses) else status,
                                                copied_bytes=copied, dma_us=dma_us, window_us=window_us,
                                                slot=f"{slot:#010x}" if slot else None,
                                                sample_on_camera="ML/LOGS/PEPPER12.RAW" if status == 10 else None,
                                            )
                                        if elapsed >= 0x4D4A504F:
                                            start = multi_offset + 76
                                            installed, rows = struct.unpack_from("<2I", samples, start)
                                            if rows > 64 or installed not in (0, 1) or (not installed and rows):
                                                raise RuntimeError("invalid Bayer writer hook trace")
                                            progress["bayer_writer_hook"] = dict(
                                                installed=bool(installed),
                                                requests=[
                                                    dict(tick_us=tick, address=f"{address:#010x}")
                                                    for tick, address in struct.iter_unpack(
                                                        "<2I", samples[start + 8:start + 8 + rows * 8]
                                                    )
                                                ],
                                            )
                                        if elapsed >= 0x4D4A5050:
                                            start = multi_offset + 76 + (2 + 64 * 2) * 4
                                            installed, rows = struct.unpack_from("<2I", samples, start)
                                            if rows > 64 or installed not in (0, 1) or (not installed and rows):
                                                raise RuntimeError("invalid 4K reader completion trace")
                                            records = struct.iter_unpack("<5I", samples[start + 8:start + 8 + rows * 20])
                                            progress["reader_completion_hook"] = dict(
                                                installed=bool(installed),
                                                completions=[
                                                    dict(tick_us=tick, context=f"{context:#010x}", state=state,
                                                         reader_live=f"{reader:#010x}", writer_live=f"{writer:#010x}")
                                                    for tick, context, state, reader, writer in records
                                                ],
                                            )
                                        if elapsed >= 0x4D4A5051:
                                            start = multi_offset + 76 + (2 + 64 * 2 + 2 + 64 * 5) * 4
                                            installed, rows = struct.unpack_from("<2I", samples, start)
                                            if rows > 64 or installed not in (0, 1) or (not installed and rows):
                                                raise RuntimeError("invalid 4K reader request trace")
                                            progress["reader_request_hook"] = dict(
                                                installed=bool(installed),
                                                requests=[
                                                    dict(tick_us=tick, address=f"{address:#010x}")
                                                    for tick, address in struct.iter_unpack(
                                                        "<2I", samples[start + 8:start + 8 + rows * 8]
                                                    )
                                                ],
                                            )
                                        burst = []
                                        if elapsed >= 0x4D4A5052:
                                            offset = start + (2 + 64 * 2) * 4
                                            for index in range(2 if elapsed >= 0x4D4A5053 else 1):
                                                state, address, write, read, done, saved = struct.unpack_from(
                                                    "<6I", samples, offset + index * 24
                                                )
                                                if state > 4 or saved not in (0, PEPPER_FRAME_BYTES):
                                                    raise RuntimeError("invalid frame redirect result")
                                                burst.append(dict(
                                                    state=("not armed", "armed", "writer redirected",
                                                           "reader redirected", "reader complete")[state],
                                                    address=f"{address:#010x}", writer_tick_us=write,
                                                    reader_tick_us=read, completion_tick_us=done, saved_bytes=saved,
                                                ))
                                            if elapsed == 0x4D4A5052:
                                                progress["pepper_redirect"] = burst[0]
                                            else:
                                                progress["pepper_burst"] = burst
                                                timing = pepper_burst_timing(burst, progress["bayer_writer_hook"]["requests"])
                                                if timing is not None:
                                                    progress["pepper_burst_timing"] = timing
                                            if elapsed >= 0x4D4A5054:
                                                progress["stop_timed_out"] = bool(struct.unpack_from("<I", samples, offset + 48)[0])
                                        if elapsed >= 0x4D4A5051:
                                            progress["pepper_handoff_timing"] = pepper_handoff_timing(
                                                progress["bayer_writer_hook"]["requests"],
                                                progress["reader_request_hook"]["requests"],
                                                progress["reader_completion_hook"]["completions"],
                                                burst,
                                            )
                                if frames and pepper_export is not None:
                                    pepper_export.write_bytes(samples[:pixel_words * 4])
                                    progress["sample_file"] = str(pepper_export)
                        elif elapsed == 0x4D4A5037:
                            progress = dict(
                                canon_recording_detected=True,
                                elapsed_ms=(writes & 0x3f) * 64,
                                bayer_writes=(writes >> 7) & 0x3f,
                                valid_fingerprints=(writes >> 13) & 0x3f,
                                fingerprint_changes=(writes >> 19) & 0x3f,
                                encoder_requests=(writes >> 25) & 0x3f,
                                mem1_zero_seen=bool(writes & (1 << 31)),
                                mem1_nonzero_seen=bool(writes & (1 << 6)),
                                pepper_slots={
                                    address: dict(completed_samples=counts & 0xffff,
                                                  fingerprint_changes=counts >> 16)
                                    for address, counts in zip(("0x43b50000", "0x761a8000"),
                                                               (valid, changed))
                                },
                            )
                        elif elapsed == 0x4D4A5036:
                            progress = dict(
                                canon_recording_detected=True,
                                elapsed_ms=(writes & 0x3f) * 64,
                                bayer_writes=(writes >> 7) & 0x3f,
                                valid_fingerprints=(writes >> 13) & 0x3f,
                                fingerprint_changes=(writes >> 19) & 0x3f,
                                encoder_requests=(writes >> 25) & 0x3f,
                                bayer_descriptor={
                                    "mem1_zero_seen": bool(writes & (1 << 31)),
                                    "mem1_nonzero_seen": bool(writes & (1 << 6)),
                                    "pepper_destination_mem1_zero": f"{valid:#010x}" if valid else None,
                                    "pepper_destination_mem1_nonzero": f"{changed:#010x}" if changed else None,
                                },
                            )
                        elif elapsed == 0x4D4A5035:
                            progress = dict(
                                canon_recording_detected=bool(writes),
                                elapsed_ms=(writes & 0x3f) * 64,
                                bayer_writes=(writes >> 7) & 0x3f,
                                valid_fingerprints=(writes >> 13) & 0x3f,
                                fingerprint_changes=(writes >> 19) & 0x3f,
                                encoder_requests=(writes >> 25) & 0x3f,
                                encoder_yuv_inputs=[f"{address:#010x}" if address else None
                                                    for address in (valid, changed)],
                                yuv_descriptor_has_destination=bool(writes & (1 << 31)),
                                yuv_descriptor_matches_encoder=bool(writes & (1 << 6)),
                            )
                        elif elapsed == 0x4D4A5034:
                            progress = dict(
                                canon_recording_detected=bool(writes or valid or changed),
                                elapsed_ms=(writes & 0x7f) * 32,
                                bayer_writes=(writes >> 7) & 0x3f,
                                valid_fingerprints=(writes >> 13) & 0x3f,
                                fingerprint_changes=(writes >> 19) & 0x3f,
                                encoder_requests=writes >> 25,
                                mjpeg_yuv_destination=f"{valid:#010x}" if valid else None,
                                mjpeg_yuv_matching_encoder=f"{changed:#010x}" if changed else None,
                            )
                        elif elapsed in (0x4D4A5032, 0x4D4A5033):
                            progress = dict(
                                canon_recording_detected=bool(writes),
                                elapsed_ms=writes & 0xfff,
                                bayer_writes=(writes >> 12) & 0x7f,
                                valid_fingerprints=(writes >> 19) & 0x7f,
                                fingerprint_changes=writes >> 26,
                                raw_width=changed & 0x1fff,
                                raw_height=(changed >> 13) & 0x1fff,
                                raw_bit_depth=(changed >> 26) & 0x1f,
                                bayer_buffer_rotated=bool(changed >> 31),
                            )
                            if elapsed == 0x4D4A5033:
                                progress.update(encoder_samples=valid & 0xffff,
                                                encoder_requests=valid >> 16)
                            else:
                                progress["mjpeg_yuv_destination"] = f"{valid:#010x}" if valid else None
                        elif elapsed == 0x4D4A5031:
                            progress = dict(
                                capture_setup=f"{writes:#010x}" if writes else None,
                                mjpeg_yuv_enable=valid >> 16 if writes else None,
                                mjpeg_yuv_bit_width_field=valid & 0xffff if writes else None,
                                mjpeg_yuv_destination=f"{changed:#010x}" if writes else None,
                            )
                        elif elapsed == 0x43505531:
                            progress = dict(cpu_copy_1mib_us=writes or None,
                                            cpu_copy_4mib_us=valid or None,
                                            cpu_copy_16mib_us=changed or None)
                        elif elapsed == 0x48504331:
                            progress = dict(hpcopy_1mib_us=writes or None,
                                            hpcopy_4mib_us=valid or None,
                                            hpcopy_16mib_us=changed or None)
                        elif elapsed == 0x48504332:
                            progress = dict(hpcopy_6mib_us=writes or None,
                                            hpcopy_8mib_us=valid or None,
                                            hpcopy_9mib_us=changed or None)
                        elif elapsed == 0x434F5059:
                            progress = dict(
                                scratch_bytes=16 * 1024 * 1024,
                                scratch_allocated=bool(writes & 1),
                                hpcopy_reserved=bool(writes & 2),
                                live_view_after_copy=bool(writes & 4),
                                cpu_max_us=valid or None,
                                hpcopy_max_us=changed or None,
                            )
                        else:
                            progress = dict(elapsed_ms=elapsed, bayer_writes=writes,
                                            valid_fingerprints=valid, fingerprint_changes=changed)
                saved_logs = {}
                if logs_dir is not None:
                    logs_dir = Path(logs_dir)
                    logs_dir.mkdir(parents=True, exist_ok=True)
                    for index, name in enumerate(LOG_FILES):
                        log_code, params, data = request(RAWUSB_OPCODE, 0x52415710 + index, download=True)
                        if log_code != 0x2001:
                            saved_logs[name] = f"unavailable ({log_code:#06x})"
                            continue
                        if (data is None or len(params) != 8 or
                                struct.unpack("<II", params) != (len(data), zlib.crc32(data))):
                            raise RuntimeError(f"{name}: invalid file length or checksum")
                        path = logs_dir / name
                        path.write_bytes(data)
                        saved_logs[name] = str(path)
                if mpu_boot is not None:
                    log_code, params, data = request(RAWUSB_OPCODE, 0x52415717, download=True)
                    if (log_code != 0x2001 or data is None or len(params) != 8 or
                            struct.unpack("<II", params) != (len(data), zlib.crc32(data))):
                        raise RuntimeError("MPU startup trace unavailable or invalid")
                    Path(mpu_boot).write_bytes(data)
                if pepper_frame is not None:
                    page = PEPPER_BURST_DOWNLOAD[pepper_frame_index - 1] if pepper_frame_index else PEPPER_FRAME_DOWNLOAD
                    download_pepper_frame(request, page, Path(pepper_frame))
                if burst_dir is not None and progress is not None:
                    for index, frame in enumerate(progress.get("pepper_burst", [])):
                        if frame["saved_bytes"] != PEPPER_FRAME_BYTES:
                            continue
                        path = burst_dir / f"frame{index + 1}.raw"
                        try:
                            download_pepper_frame(request, PEPPER_BURST_DOWNLOAD[index], path)
                        except (RuntimeError, OSError) as error:
                            frame["download_error"] = str(error)
                        else:
                            frame["download"] = str(path)
                if update is not None and reload_probe is None:
                    if not upload_armed:
                        raise RuntimeError("The running module uses the older upload limit. Restart to rearm it, or use Allow USB module update in the ML Debug menu if shown.")
                    upload_page = 0x52415721 if build is not None else 0x52415720
                    upload_code, _ = request(RAWUSB_OPCODE, upload_page, upload=update)
                    if upload_code != 0x2001:
                        hint = ""
                        if build is not None:
                            hint = (" (an older running USB bridge rejects nine-character module names"
                                    " such as mfconfirm; if not already used, retry with --skip-long-names)")
                        raise RuntimeError(f"ML update failed: {upload_code:#06x}{hint}")
            finally:
                try:
                    if viewfinder:
                        control(0x9152)  # TerminateViewfinder
                finally:
                    try:
                        if remote:
                            control(0x9114, 0)
                    finally:
                        control(0x1003)
        finally:
            usb.util.release_interface(camera, number)
    finally:
        usb.util.dispose_resources(camera)

    version, flags, width, height, bit_depth = struct.unpack("<5I", payload)
    if version not in (1, 2):
        raise RuntimeError(f"unknown RAW status version: {version}")
    return {
        "source": "saved_snapshot" if flags & 16 else "live",
        "live_view": bool(flags & 1),
        "movie_mode": bool(flags & 2),
        "raw_enabled": bool(flags & 4),
        "raw_buffer_present": bool(flags & 8),
        "width": width,
        "height": height,
        "bit_depth": bit_depth,
        **(detail or {}),
        **(mode or {}),
        **({"pepper_frame": str(pepper_frame)} if pepper_frame is not None else {}),
        **({"logs": saved_logs} if logs_dir is not None else {}),
        **({"usb_trace_status": trace_status} if trace_status is not None else {}),
        **({"usb_status": usb_status} if usb_status is not None else {}),
        **({"raw_progress": progress} if progress is not None else {}),
        **({"probe_words": probe_rows} if probe_rows is not None else {}),
        **({"usb_trace_timing_ms_before_bridge": {
            "open_session_sent": round(1000 * (bridge_started - open_started)),
            "open_session_replied": round(1000 * (bridge_started - open_completed)),
        }} if trace_usb else {}),
        **({"update": "RAW probe active until restart"} if reload_probe is not None else
           {"update": "installed on card, restart camera to load"} if update is not None else {}),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--remote-live-view", action="store_true",
                        help="start and stop Canon Live View around the snapshot")
    parser.add_argument("--logs-dir", type=Path, help="download saved RAW debug logs")
    parser.add_argument("--mpu-boot", type=Path, help="download the 5D4 startup MPU trace")
    parser.add_argument("--raw-progress", action="store_true",
                        help="sample 4K RAW buffer changes for two seconds in movie Live View")
    parser.add_argument("--pepper-export", type=Path,
                        help="save the channel 22 sample records and enable RAW progress")
    parser.add_argument("--download-pepper-frame", type=Path,
                        help="retrieve the saved full RAW12 frame with the updated USB bridge")
    parser.add_argument("--download-burst-dir", type=Path,
                        help="run the reloaded burst probe and retrieve its saved frames into an empty directory")
    parser.add_argument("--trace-usb", action="store_true",
                        help="separate USB attach, PTP session open and first ML request for USBTRACE.CSV")
    parser.add_argument("--pepper-frame-index", type=int, choices=(1, 2), default=0,
                        help="select a frame from the two-frame burst for download")
    updates = parser.add_mutually_exclusive_group()
    updates.add_argument("--upload-module", type=Path, help="replace one .mo file on the ML card")
    updates.add_argument("--upload-build", type=Path,
                         help="install autoexec.bin, symbols and modules from a 5D4.133 build ZIP")
    parser.add_argument("--skip-long-names", action="store_true",
                        help="omit nine-character module names for an older running USB bridge")
    updates.add_argument("--reload-probe", type=Path, help="activate a rawprobe.mo for this boot")
    parser.add_argument("--probe-words", type=int, default=0,
                        help="request this many raw 4-word rows from the active probe and print them")
    args = parser.parse_args()
    if args.remote_live_view and (args.logs_dir is not None or args.upload_module or args.upload_build or args.download_pepper_frame):
        parser.error("log retrieval and module uploads run with remote Live View disabled")
    if args.trace_usb and (args.logs_dir is None or args.remote_live_view or args.upload_module or args.upload_build or args.reload_probe or args.download_pepper_frame):
        parser.error("--trace-usb requires --logs-dir and cannot send camera controls or updates")
    try:
        module = module_payload(args.upload_module) if args.upload_module else None
        build = build_payload(args.upload_build, args.skip_long_names) if args.upload_build else None
        if args.reload_probe and args.reload_probe.name != "rawprobe.mo":
            raise ValueError("expected rawprobe.mo")
        reload_probe = module_payload(args.reload_probe) if args.reload_probe else None
        print(json.dumps(probe(args.remote_live_view, args.logs_dir, module, build,
                               trace_usb=args.trace_usb, raw_progress=args.raw_progress or args.pepper_export is not None,
                               reload_probe=reload_probe, pepper_export=args.pepper_export,
                               pepper_frame=args.download_pepper_frame, pepper_frame_index=args.pepper_frame_index,
                               burst_dir=args.download_burst_dir, mpu_boot=args.mpu_boot,
                               probe_words=args.probe_words), indent=2))
    except Exception as error:
        sys.exit(str(error))
