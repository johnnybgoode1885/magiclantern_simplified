"""Capture RAW12 from idle 5D4.133 Live View over USB without starting a MOV."""
import argparse
from contextlib import contextmanager
import hashlib
import importlib
import json
import os
from pathlib import Path
import shutil

ctl = importlib.import_module("5d4_control")
rx = importlib.import_module("5d4_raw4")
mlv = importlib.import_module("5d4_raw4_mlv")
bridge = ctl.bridge
MODULE = Path(os.environ["ML_5D4_IDLE_MODULE"]) if os.getenv("ML_5D4_IDLE_MODULE") else None
# Multiple probes share the same loader name. Only load the tested idle sender.
DIGEST = "2922946aea91a4220406891765937b8a70424fa8b9501c231c318efa0986e41c"


def inspect(request):
    state = ctl.run(request, "inspect")
    if (state["mode"] != "ptp" or not state["live_view"] or not state["movie_mode"]
            or state["movie_select"] != 2 or state["resolution_code"] != 3
            or state["fps_code"] != 25 or any(state[k] for k in (
                "recording", "recording_custom", "mounted", "file_writes", "streaming",
                "assert_count", "selector_waiting", "gui_state", "trace_state"))):
        raise RuntimeError("need idle 4K25 movie Live View with the combined PTP bridge")
    remote = ctl.remote(request, "status")
    if (not remote["recorder"] or not remote["raw_enabled"] or remote["format"]
            or remote["pending"] or remote["busy"] or remote["menu"]):
        raise RuntimeError("need idle mlv_lite with RAW enabled and 1080p format set to 16-bit")
    return state


def progress(cam):
    code, data = cam.call(bridge.RAWUSB_OPCODE, bridge.RAW_PROGRESS)
    result = cam.last_params
    if code != rx.OK or data or len(result) != 5 or result[0] != bridge.RAW_PROGRESS:
        raise RuntimeError("idle probe state unknown, restart before loading another probe")
    return result


@contextmanager
def on_exit(action):
    """Keep a primary capture failure and attach any later cleanup failure."""
    try:
        yield
    except BaseException as primary:
        try:
            action()
        except Exception as cleanup_error:
            primary.add_note(f"cleanup failed: {cleanup_error}")
        raise
    else:
        action()


def record(directory, count, *, lossless=None):
    if not 2 <= count <= 1500:
        raise ValueError("choose 2 to 1500 frames")
    if shutil.disk_usage(directory.parent).free < count*(48 << 20 if lossless else rx.SIZE)*2 + 1024**3:
        raise ValueError("insufficient host space for capture plus MLV")
    if MODULE is None:
        raise ValueError("Set ML_5D4_IDLE_MODULE to the external idle sender")
    binary = MODULE.read_bytes()
    if hashlib.sha256(binary).hexdigest() != DIGEST:
        raise ValueError("unexpected probe build")
    os.environ["ML5D4_USB_NATIVE"] = "1"
    directory.mkdir()

    def save(name, obj):
        with (directory / (name + ".json")).open("x") as f:
            json.dump(obj, f, indent=2)

    with ctl.session() as request:
        before = inspect(request)
        save("before", before)
        code, _ = request(bridge.RAWUSB_OPCODE, bridge.RELOAD_PROBE,
                          upload=bridge.module_record(MODULE, binary))
        if code != rx.OK:
            raise RuntimeError("idle probe upload rejected")
    cam = rx.PTP({(rx.OP, rx.NEXT+32): (rx.SIZE,)})
    end = None

    def check_cleanup():
        nonlocal end
        if cam.broken:
            raise RuntimeError("PTP lost, restart before loading another probe")
        end = progress(cam)
        save("cleanup", end)
        if end[1] or end[4]:
            raise RuntimeError(f"probe cleanup failed {end}")

    with on_exit(cam.close):
        if lossless:
            cam.inp.reserve_reads(rx.SIZE, 10)
        state = progress(cam)
        if state[1:] != (1, 0, 0, 0):
            raise RuntimeError(f"probe did not attach cleanly {state}")
        with on_exit(check_cleanup):
            save("start", state)
            report = rx.receive(cam, directory / "take", count, idle=True, lossless=lossless)
    with ctl.session() as request:
        after = inspect(request)
        save("end", after)
    if any(before[k] != after[k] for k in ("shutter_count", "shutter_plus_lv")):
        raise RuntimeError("unexpected change in mechanical counters")
    if end[2:4] != (count, 0) or report["issues"]:
        raise RuntimeError(f"incomplete capture {end} {report}")
    print(json.dumps(report), flush=True)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="new host directory")
    parser.add_argument("--frames", type=int, default=100)
    parser.add_argument("--full", action="store_true", help="retain 4104x2166 in the MLV")
    parser.add_argument("--lj92", action="store_true", help="encode lossless RAW12 on the host during transfer")
    args = parser.parse_args()
    encoder = None
    if args.lj92:
        from usb5d4_lj12 import Lossless
        encoder = Lossless(not args.full)
    record(args.directory, args.frames, lossless=encoder)
    result = mlv.convert(args.directory / "take", args.directory / "IDLE4K.MLV", not args.full)
    print(json.dumps(result))
