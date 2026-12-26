"""Offline host checks. Inject lost ACKs and post-handoff state changes."""
import importlib
from pathlib import Path
import struct
import sys
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
control = importlib.import_module("5d4_control")
page = control.BASE + 55
idle = dict(mode="ptp", movie_select=2, movie_mode=1, live_view=1, recording=0,
            recording_custom=0, mounted=0, streaming=0, file_writes=0, assert_count=0,
            gui_state=0, resolution_code=1, fps_code=25, shutter_count=79997, shutter_plus_lv=72766)
ack = (0x2001, struct.pack("<4I", page, 60, 61, 1))


def refused(before=idle, after=idle, reply=ack, expected=1):
    request = Mock(return_value=reply)
    with patch.object(control, "run", side_effect=[before, after]):
        try:
            control.restart_recorder(request)
        except (ValueError, RuntimeError):
            pass
        else:
            raise AssertionError("accepted an unverified restart")
    if expected:
        request.assert_called_once_with(control.bridge.RAWUSB_OPCODE, page)
    else:
        request.assert_not_called()


for change in (dict(mode="files"), dict(movie_select=1), dict(live_view=0),
               dict(recording_custom=1), dict(streaming=1), dict(assert_count=1)):
    refused(before={**idle, **change}, expected=0)
for change in (dict(live_view=0), dict(fps_code=50), dict(shutter_count=79998),
               dict(shutter_plus_lv=72767), dict(assert_count=1), dict(recording=1)):
    refused(after={**idle, **change})
for invalid in ((page, 60, 60, 1), (page, 0, 61, 1), (page, 60, 61, 0), (page-1, 60, 61, 1)):
    refused(reply=(0x2001, struct.pack("<4I", *invalid)))
refused(reply=(0x2002, b""))
refused(reply=(0x2001, b""))
camera = dict(idle, movie_select=1, movie_mode=0, live_view=0, uptime_ms=5000)
page = control.BASE + 56


def camera_restart(before, reply=(0x2001, struct.pack("<2I", page, 1)), stuck=False, **kw):
    request = Mock(return_value=reply, **kw)
    with patch.object(control, "run", return_value=before):
        try:
            return control.restart_camera(request, stuck), request.call_count
        except RuntimeError:
            return None, request.call_count


assert camera_restart(camera) == (dict(uptime_ms=5000, asked=True), 1)
for change in (dict(mode="files"), dict(movie_select=2), dict(movie_mode=1), dict(live_view=1), dict(recording=1),
               dict(recording_custom=1), dict(mounted=1), dict(streaming=1), dict(file_writes=1), dict(gui_state=1)):
    assert camera_restart({**camera, **change}) == (None, 0), change
for change in (dict(movie_select=2), dict(movie_mode=1), dict(live_view=1)):
    assert camera_restart({**camera, **change}, stuck=True) == (dict(uptime_ms=5000, asked=True), 1), change
for change in (dict(mode="files"), dict(recording=1), dict(recording_custom=1), dict(mounted=1), dict(gui_state=1)):
    assert camera_restart({**camera, **change}, stuck=True) == (None, 0), change
for reply in ((0x2002, b""), (0x2001, b""), (0x2001, struct.pack("<2I", page, 0))):
    assert camera_restart(camera, reply) == (None, 1)
lost, calls = camera_restart(camera, side_effect=OSError("gone"))
assert calls == 1 and lost["asked"] is None
print("Recorder restart refusal, lost ACK and changed state checks passed without retries")
