#!/usr/bin/env python3
"""Generate firmware schema tables, host schemas and human docs from one registry."""
from __future__ import annotations

import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent
ML = ROOT.parents[2]
MOD = ML / "modules" / "mcp_usb"

# Risk: R read, W write, D destructive, M maintenance, X debug memory
# Profile: 0 read-only, 1 control, 2 destructive, 3 maintenance, 4 debug-ram

def obj(props, required=None, extra=None):
    schema = {
        "type": "object",
        "properties": props,
        "additionalProperties": False,
    }
    if required:
        schema["required"] = required
    if extra:
        schema.update(extra)
    return schema


S = {"type": "string", "maxLength": 128}
S256 = {"type": "string", "maxLength": 256}
PATH = {"type": "string", "maxLength": 127}
VOL = {"type": "string", "enum": ["sd", "cf"]}
U32 = {"type": "integer", "minimum": 0, "maximum": 4294967295}
I32 = {"type": "integer", "minimum": -2147483648, "maximum": 2147483647}
BOOL = {"type": "boolean"}
CUR = {"type": "string", "maxLength": 31}
LIM = {"type": "integer", "minimum": 1, "maximum": 32}
ID = {"type": "string", "maxLength": 39}
AID = {"type": "string", "maxLength": 64}
U64S = {"type": "string", "maxLength": 20, "pattern": "^[0-9]+$"}
READLEN = {"type": "integer", "minimum": 0, "maximum": 256}
CANONKEY = {"type": "string", "maxLength": 31}
MLKEY = {"type": "string", "maxLength": 47}
SENSORID = {"type": "string", "maxLength": 31}
MODID = {"type": "string", "maxLength": 15}
KEYS = {"type": "array", "items": S, "maxItems": 16, "minItems": 1}
CANONKEYS = {"type": "array", "items": CANONKEY, "maxItems": 16, "minItems": 1}
MLKEYS = {"type": "array", "items": MLKEY, "maxItems": 16, "minItems": 1}
SENSORIDS = {"type": "array", "items": SENSORID, "maxItems": 16, "minItems": 1}

TOOLS = []


def add(name, desc, schema, risk, profile, host=False, readonly=None, destructive=None, idempotent=False):
    if readonly is None:
        readonly = risk == "R"
    if destructive is None:
        destructive = risk in ("D", "M")
    TOOLS.append({
        "name": name,
        "description": desc,
        "inputSchema": schema,
        "risk": risk,
        "profile": profile,
        "host": host,
        "annotations": {
            "readOnlyHint": readonly,
            "destructiveHint": destructive,
            "idempotentHint": idempotent,
            "openWorldHint": False,
        },
    })


add("camera_info", "Return model, serial if available, Canon firmware, ML build, boot ID, wire version and backend.", obj({}), "R", 0, idempotent=True)
add("camera_capabilities", "Page capabilities with maturity, availability, backend and prerequisite.", obj({"cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("camera_state", "Return state dimensions, effective modes, revision, active jobs and sampled telemetry summary.", obj({}), "R", 0, idempotent=True)
add("job_get", "Return job status, progress, result or error, and timestamps.", obj({"job_id": ID}, ["job_id"]), "R", 0, idempotent=True)
add("job_list", "Page job records.", obj({"cursor": CUR, "limit": LIM, "state": {"type": "string", "maxLength": 31}}), "R", 0, idempotent=True)
add("job_cancel", "Request cooperative cancellation of a job.", obj({"job_id": ID}, ["job_id"]), "W", 1)
add("events_poll", "Return bounded events, next cursor and overflow flag.", obj({"cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("device_lease_release", "Release an owned lease and report remaining active jobs.", obj({"lease_id": ID}, ["lease_id"]), "W", 1)

add("fs_volumes", "List SD/CF volumes, capacity, free space, writable flag and media generation.", obj({}), "R", 0, idempotent=True)
add("fs_list", "List directory entries with name, type, size, mtime, etag and next cursor.", obj({"volume": VOL, "path": PATH, "cursor": CUR, "limit": LIM}, ["volume", "path"]), "R", 0, idempotent=True)
add("fs_stat", "Return identity, size, type, mtime, attributes and etag.", obj({"volume": VOL, "path": PATH}, ["volume", "path"]), "R", 0, idempotent=True)
add("fs_mkdir", "Create a directory. parents creates missing parents.", obj({"volume": VOL, "path": PATH, "parents": BOOL}, ["volume", "path"]), "W", 1)
add("fs_create", "Create an empty file. exclusive defaults to true; no implicit overwrite.", obj({"volume": VOL, "path": PATH, "exclusive": BOOL}, ["volume", "path"]), "W", 1)
add("fs_read", "Read a small text payload or return a binary artifact handle.", obj({"volume": VOL, "path": PATH, "offset": U64S, "length": READLEN, "expected_etag": S}, ["volume", "path"]), "R", 0, idempotent=True)
add("fs_write_begin", "Begin a staged upload. Modes: create, replace, append, patch.", obj({
    "volume": VOL, "path": PATH,
    "mode": {"type": "string", "enum": ["create", "replace", "append", "patch"]},
    "size": U64S, "sha256": {"type": "string", "maxLength": 64},
    "expected_etag": S,
    "ranges": {"type": "array", "maxItems": 16, "items": obj({"offset": U64S, "length": U64S}, ["offset", "length"])},
}, ["volume", "path", "mode", "size"]), "W", 1)
add("fs_write_status", "Return received size, next offset and upload state.", obj({"upload_id": ID}, ["upload_id"]), "R", 0, idempotent=True)
add("fs_write_commit", "Commit a staged upload after size and optional digest checks.", obj({"upload_id": ID, "sha256": {"type": "string", "maxLength": 64}}, ["upload_id"]), "D", 2)
add("fs_write_abort", "Discard staging; existing file unchanged.", obj({"upload_id": ID}, ["upload_id"]), "W", 1)
add("fs_truncate", "Truncate or extend a file through staged replacement.", obj({"volume": VOL, "path": PATH, "size": U64S, "expected_etag": S}, ["volume", "path", "size", "expected_etag"]), "D", 2)
add("fs_rename", "Rename a file or directory. overwrite defaults to false.", obj({"volume": VOL, "path": PATH, "new_path": PATH, "overwrite": BOOL, "expected_etag": S}, ["volume", "path", "new_path", "expected_etag"]), "D", 2)
add("fs_copy", "Copy a file, optionally across volumes.", obj({"src_volume": VOL, "src_path": PATH, "dst_volume": VOL, "dst_path": PATH, "overwrite": BOOL}, ["src_volume", "src_path", "dst_volume", "dst_path"]), "W", 1)
add("fs_move", "Move a file. Cross-volume move copies, verifies, then deletes source.", obj({"src_volume": VOL, "src_path": PATH, "dst_volume": VOL, "dst_path": PATH, "overwrite": BOOL, "expected_etag": S}, ["src_volume", "src_path", "dst_volume", "dst_path", "expected_etag"]), "D", 2)
add("fs_delete", "Delete a file or empty directory. Recursive delete requires confirm_plan after reading the plan.", obj({"volume": VOL, "path": PATH, "recursive": BOOL, "confirm_plan": BOOL, "expected_etag": S}, ["volume", "path", "expected_etag"]), "D", 2)
add("fs_hash", "Compute SHA-256 of a file.", obj({"volume": VOL, "path": PATH, "algorithm": {"type": "string", "enum": ["sha256"]}, "expected_etag": S}, ["volume", "path", "algorithm"]), "R", 0, idempotent=True)
add("fs_transfer_close", "Close a read handle and release resources.", obj({"object_id": ID}, ["object_id"]), "R", 0, readonly=True, idempotent=True)

add("canon_settings_list", "Page Canon setting descriptors with type, legal values, unit and availability.", obj({"group": {"type": "string", "maxLength": 31}, "cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("canon_settings_get", "Read effective values for logical setting keys.", obj({"keys": CANONKEYS}, ["keys"]), "R", 0, idempotent=True)
add("canon_settings_set", "Set one logical Canon setting and read back the effective value.", obj({"key": CANONKEY, "value": {}, "expected_revision": I32}, ["key", "value"]), "W", 1)
add("canon_settings_set_many", "Apply a batch of setting changes with optional dry run and rollback policy.", obj({
    "changes": {"type": "array", "maxItems": 16, "items": obj({"key": CANONKEY, "value": {}}, ["key", "value"])},
    "policy": {"type": "string", "enum": ["best_effort", "rollback_on_failure"]},
    "dry_run": BOOL,
}, ["changes", "policy"]), "W", 1)
add("canon_settings_reset", "Reset supported known defaults. Does not factory-reset the camera.", obj({"keys": CANONKEYS, "dry_run": BOOL}, ["keys"]), "D", 2)
add("camera_mode_get", "Return photo/video mode, exposure dial, physical selector and remote override if known.", obj({}), "R", 0, idempotent=True)
add("camera_mode_set", "Switch between photo and movie mode. Done once the camera reports the new mode. Returns a job.", obj({"mode": {"type": "string", "enum": ["photo", "video"]}}, ["mode"]), "W", 1, idempotent=True)
add("camera_exposure_mode_set", "Request an exposure mode from the advertised subset. Returns a job.", obj({"mode": {"type": "string", "enum": ["P", "Tv", "Av", "M", "B"]}}, ["mode"]), "W", 1)

add("photo_capture", "Capture one photo. Distinguishes shutter accepted, exposure complete and file finalized.", obj({"destination": {"type": "string", "enum": ["card", "host", "both"]}, "autofocus": BOOL, "timeout_ms": U32}), "W", 1)
add("photo_burst", "Capture a bounded burst on the camera.", obj({"count": {"type": "integer", "minimum": 1, "maximum": 9}, "interval_ms": U32, "autofocus": BOOL}, ["count"]), "W", 1)
add("photo_bracket", "Capture a bounded exposure bracket and restore settings when requested.", obj({"ev_offsets": {"type": "array", "minItems": 1, "maxItems": 9, "items": I32}, "base_settings": obj({}), "restore": BOOL}, ["ev_offsets"]), "W", 1)
add("photo_focus_stack", "Drive focus between shots and capture a bounded stack on the card.", obj({
    "count": {"type": "integer", "minimum": 2, "maximum": 9},
    "direction": {"type": "string", "enum": ["near", "far"]},
    "steps_per_shot": {"type": "integer", "minimum": 1, "maximum": 100},
    "autofocus_first": BOOL,
}, ["count", "direction", "steps_per_shot"]), "W", 1)
add("shutter_control", "Direct half/full shutter lines (SW1/SW2). Does not invent a saved file path.", obj({
    "sw1": BOOL, "sw2": BOOL, "hold_ms": {"type": "integer", "minimum": 0, "maximum": 5000},
}), "W", 1)
add("mirror_control", "Request mirror up/down when a validated primitive exists.", obj({"action": {"type": "string", "enum": ["up", "down", "cycle"]}}, ["action"]), "X", 4)
add("lens_stabilizer_set", "Set lens image stabilizer when a validated setter exists.", obj({"enabled": BOOL}, ["enabled"]), "W", 1)
add("focus_autofocus", "Run autofocus and report confirmed or unknown result.", obj({"region": obj({"x": I32, "y": I32, "w": I32, "h": I32}), "timeout_ms": U32}), "W", 1)
add("focus_afma_get", "Read the saved AF microadjustment and the Dot-Tune scan state.", obj({}), "R", 0, idempotent=True)
add("focus_afma_set", "Write the saved AF microadjustment. mode: 0 off, 1 all lenses, 2 this lens.", obj({"mode": {"type": "integer", "minimum": 0, "maximum": 2}, "wide": {"type": "integer", "minimum": -20, "maximum": 20}, "tele": {"type": "integer", "minimum": -20, "maximum": 20}, "all": {"type": "integer", "minimum": -20, "maximum": 20}}, ["mode", "wide", "tele", "all"]), "D", 2)
add("focus_dottune", "Start or cancel a Dot-Tune scan. A finished scan saves its result as the AF microadjustment.", obj({"action": {"type": "string", "enum": ["start", "cancel"]}}, ["action"]), "D", 2)
add("focus_halfpress", "Hold the shutter button halfway and report whether the camera saw it.", obj({"hold_ms": {"type": "integer", "minimum": 100, "maximum": 5000}}, ["hold_ms"]), "W", 1)
add("focus_drive", "Move the focus motor by relative steps, size 1 to 3. Needs Live View and the lens on AF. Reports the steps sent, the steps the camera confirmed, and the lens distance.", obj({"direction": {"type": "string", "enum": ["near", "far"]}, "steps": {"type": "integer", "minimum": 1, "maximum": 100}, "step_size": {"type": "integer", "minimum": 1, "maximum": 3}}, ["direction", "steps"]), "W", 1)
add("video_formats", "Report the observed Canon movie mode or the 5D4 ML recording options and their required routes.", obj({"backend": {"type": "string", "enum": ["canon", "ml_raw"]}}), "R", 0, idempotent=True)
add("video_start", "Start recording after preflight. Success requires confirmed recording state.", obj({"backend": {"type": "string", "enum": ["canon", "ml_raw"]}, "format_id": {"type": "string", "maxLength": 31}, "max_duration_s": U32, "destination": {"type": "string", "maxLength": 31}}, ["backend"]), "W", 1)
add("video_status", "Return recording state, elapsed time, frames, bytes and warnings.", obj({"recording_id": ID}), "R", 0, idempotent=True)
add("video_stop", "Stop recording. Success requires recording ended and files closed.", obj({"recording_id": ID}, ["recording_id"]), "W", 1)
add("video_standby_end", "End the RAW recorder's standby, which looks like a recording, and hold it off for 10 s. BUSY means it is still ending, try again. Tools that change the camera do this by themselves.", obj({}), "W", 1, idempotent=True)

add("liveview_status", "Return effective Live View state, format, frame age and supported dimensions.", obj({}), "R", 0, idempotent=True)
add("liveview_enable", "Enable Live View and report the actual state.", obj({"display_on": BOOL}), "W", 1)
add("liveview_disable", "Disable Live View. Refuses if recording requires Live View.", obj({}), "W", 1)
add("liveview_frame", "Capture an immutable preview snapshot artifact.", obj({"format": {"type": "string", "enum": ["jpeg", "yuv", "raw"]}, "max_width": U32, "max_height": U32}), "R", 0)
add("liveview_stream_open", "Open a pull-based latest-frame preview lease.", obj({"format": {"type": "string", "enum": ["jpeg", "yuv", "raw"]}, "max_fps": U32, "max_width": U32, "max_height": U32}), "W", 1)
add("liveview_stream_next", "Return the latest preview artifact or a timeout.", obj({"stream_id": ID, "after_seq": U32, "timeout_ms": U32}, ["stream_id"]), "R", 0)
add("liveview_stream_close", "Release a preview lease and restore only owned Live View state if safe.", obj({"stream_id": ID}, ["stream_id"]), "W", 1)
add("raw_snapshot", "Capture an immutable RAW snapshot when buffer lifetime is verified.", obj({"source": {"type": "string", "enum": ["photo_raw", "liveview_raw"]}, "expected_capture_id": ID}, ["source"]), "X", 4)

add("ram_info", "Return allocator statistics if verified, budget and allocation count.", obj({}), "R", 0, idempotent=True)
add("ram_alloc", "Allocate an owned memory object. Zero initialization is mandatory in normal mode.", obj({"size": U32, "alignment": U32, "zero": BOOL, "label": {"type": "string", "maxLength": 23}}, ["size"]), "X", 4)
add("ram_list", "List owned memory objects and generation.", obj({"cursor": CUR, "limit": LIM}), "X", 4, readonly=True)
add("ram_read", "Read bytes from an owned object.", obj({"object_id": ID, "offset": U32, "length": U32}, ["object_id", "offset", "length"]), "X", 4, readonly=True)
add("ui_state", "Return whether Canon's or Magic Lantern's menu is open, the open tab, why buttons are refused, and the row of Magic Lantern's menus that has the focus. Name a submenu in menu to get its row.", obj({"menu": {"type": "string", "maxLength": 63}}), "R", 0)
add("ui_screen", "Capture the camera's own screen, 720 x 480, without the Live View picture. Pass the last hash in have to skip an unchanged screen. The bulk data is one 32-bit word for each run of equal pixels: blue, green, red, length - 1.", obj({"have": {"type": "string", "maxLength": 8}}), "R", 0)
add("ui_key", "Press a camera button. It acts like the real button, so look at the screen before SET. Never confirm Format, Erase or Clear for the user.", obj({"key": {"type": "string", "enum": ["menu", "set", "info", "play", "q", "trash", "rate", "up", "down", "left", "right", "wheel_up", "wheel_down", "dial_left", "dial_right", "zoom"]}, "count": {"type": "integer", "minimum": 1, "maximum": 20}}, ["key"]), "D", 2)
add("ui_tap", "Tap the camera's touch screen, in screen pixels. Never confirm Format, Erase or Clear for the user.", obj({"x": {"type": "integer", "minimum": 0, "maximum": 719}, "y": {"type": "integer", "minimum": 0, "maximum": 479}}, ["x", "y"]), "D", 2)
add("ram_write_begin", "Begin a staged write into an owned object.", obj({"object_id": ID, "offset": U32, "length": U32, "expected_digest": {"type": "string", "maxLength": 64}}, ["object_id", "offset", "length"]), "X", 4)
add("ram_write_commit", "Commit a staged owned-memory write after hash and generation checks.", obj({"upload_id": ID, "sha256": {"type": "string", "maxLength": 64}}, ["upload_id", "sha256"]), "X", 4)
add("ram_write_abort", "Discard staged owned-memory bytes.", obj({"upload_id": ID}, ["upload_id"]), "X", 4)
add("ram_resize", "Resize an owned object by replacement, preserving the prefix.", obj({"object_id": ID, "new_size": U32, "zero_extend": BOOL}, ["object_id", "new_size"]), "X", 4)
add("ram_zero", "Clear a range of an owned object.", obj({"object_id": ID, "offset": U32, "length": U32}, ["object_id", "offset", "length"]), "X", 4)
add("ram_free", "Free an owned object after dependent handles close.", obj({"object_id": ID}, ["object_id"]), "X", 4)
add("ram_regions", "List verified existing RAM regions and allowed access.", obj({"cursor": CUR, "limit": LIM}), "X", 4, readonly=True)
add("ram_region_read", "Read a snapshot from an allowlisted existing region.", obj({"region_id": ID, "offset": U32, "length": U32}, ["region_id", "offset", "length"]), "X", 4, readonly=True)
add("ram_region_write", "Write an allowlisted existing region under maintenance unlock.", obj({"region_id": ID, "offset": U32, "artifact_id": AID, "expected_digest": S}, ["region_id", "offset", "artifact_id", "expected_digest"]), "X", 4)
add("ram_dump", "Dump allowlisted regions with per-segment checksums.", obj({"region_ids": {"type": "array", "items": ID, "maxItems": 8, "minItems": 1}, "max_bytes": U32}, ["region_ids"]), "X", 4)
add("ram_execute", "Execute at an owned or allowlisted address when a trampoline exists.", obj({"object_id": ID, "entry_offset": U32, "arg0": U32}, ["object_id", "entry_offset"]), "X", 4)
add("cpu_regs_read", "Read CPU registers when a debug path exists.", obj({"names": KEYS}, ["names"]), "X", 4, readonly=True)
add("cpu_regs_write", "Write CPU registers when a debug path exists.", obj({"values": obj({})}, ["values"]), "X", 4)
add("cpu_regs_execute", "Continue or step CPU execution when a debug path exists.", obj({"action": {"type": "string", "enum": ["continue", "step", "halt"]}}, ["action"]), "X", 4)
add("sensor_regs_read", "Read allowlisted imaging/sensor MMIO.", obj({"region_id": ID, "offset": U32, "length": U32}, ["region_id", "offset", "length"]), "X", 4, readonly=True)
add("sensor_regs_write", "Write allowlisted imaging/sensor MMIO.", obj({"region_id": ID, "offset": U32, "value": U32}, ["region_id", "offset", "value"]), "X", 4)
add("sensor_regs_execute", "Trigger an allowlisted sensor command sequence.", obj({"sequence_id": S}, ["sequence_id"]), "X", 4)
add("sidechannel_info", "Advertise high-rate USB media backends that must not use MCP JSON for frame bytes.", obj({}), "R", 0, idempotent=True)

add("sensors_list", "List sensor descriptors, units, source, sample rate and availability.", obj({"cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("sensors_read", "Read samples with value, unit, time, quality and reason.", obj({"ids": SENSORIDS, "max_age_ms": U32}, ["ids"]), "R", 0, idempotent=True)
add("sensors_watch_open", "Open a bounded sensor watch.", obj({"ids": SENSORIDS, "interval_ms": U32, "duration_s": U32}, ["ids", "interval_ms"]), "W", 1)
add("sensors_watch_poll", "Poll a bounded sample batch.", obj({"watch_id": ID, "cursor": CUR, "limit": LIM}, ["watch_id"]), "R", 0)
add("sensors_watch_close", "Stop a sensor watch.", obj({"watch_id": ID}, ["watch_id"]), "W", 1)

add("ml_settings_list", "List ML core or module settings.", obj({"scope": {"type": "string", "enum": ["core", "module", "all"]}, "module_id": MODID, "cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("ml_settings_get", "Read current and persisted ML settings.", obj({"keys": MLKEYS}, ["keys"]), "R", 0, idempotent=True)
add("ml_settings_set", "Set one ML setting. persist defaults to false.", obj({"key": MLKEY, "value": I32, "persist": BOOL, "expected_revision": I32}, ["key", "value"]), "W", 1)
add("ml_settings_set_many", "Set multiple ML settings.", obj({"changes": {"type": "array", "maxItems": 16, "items": obj({"key": MLKEY, "value": I32}, ["key", "value"])}, "persist": BOOL, "dry_run": BOOL}, ["changes"]), "W", 1)
add("ml_settings_reset", "Reset listed ML settings to defaults.", obj({"keys": MLKEYS, "persist": BOOL}, ["keys"]), "D", 2)
add("ml_settings_save", "Persist ML settings and report durability.", obj({"scope": {"type": "string", "maxLength": 15}, "module_id": MODID}), "W", 1)
add("ml_settings_load", "Reload ML settings only if a safe live reload exists.", obj({"scope": {"type": "string", "maxLength": 15}, "module_id": MODID}), "D", 2)
add("ml_settings_export", "Export sanitized typed ML configuration.", obj({"scope": {"type": "string", "maxLength": 15}, "module_id": MODID}), "R", 0, idempotent=True)
add("ml_settings_import", "Validate or apply an ML configuration artifact. dry_run defaults to true.", obj({"artifact_id": AID, "dry_run": BOOL, "persist": BOOL}, ["artifact_id"]), "D", 2)

add("ml_menu_list", "List ML menu entries as they are now, submenus included: number, shown text, range or choices, and whether ml_menu_set may change it. text is null where reading it could draw on the screen.", obj({"menu": {"type": "string", "maxLength": 34}, "cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("ml_menu_get", "Read one ML menu entry by its menu and entry names, as in ml_menu_list.", obj({"menu": {"type": "string", "maxLength": 34}, "entry": {"type": "string", "maxLength": 34}}, ["menu", "entry"]), "R", 0, idempotent=True)
add("ml_menu_set", "Set one ML menu entry to a number. ml_menu_list says which entries are settable.", obj({"menu": {"type": "string", "maxLength": 34}, "entry": {"type": "string", "maxLength": 34}, "value": I32}, ["menu", "entry", "value"]), "W", 1)
add("ml_menu_run", "Run one listed ML action: make a creative picture from the newest RAW clip, stop making it, save the armed pre-capture, merge or cancel HDR+, or request a high-speed RAW clip on card.", obj({"action": {"type": "string", "enum": ["creative_make", "creative_stop", "precapture_save", "hdr_merge", "hdr_cancel", "hfr_clip"]}}, ["action"]), "W", 1)

add("ml_core_info", "Return running build, card build if readable, ABI, config schema and update status.", obj({}), "R", 0, idempotent=True)
add("ml_modules_list", "List installed or loaded modules, ABI, dependencies and errors.", obj({"cursor": CUR, "limit": LIM}), "R", 0, idempotent=True)
add("ml_module_enable", "Enable a module. Defaults to next boot.", obj({"module_id": {"type": "string", "maxLength": 15}, "apply": {"type": "string", "enum": ["next_boot", "live"]}}, ["module_id"]), "M", 3)
add("ml_module_disable", "Disable a module. Defaults to next boot.", obj({"module_id": {"type": "string", "maxLength": 15}, "apply": {"type": "string", "enum": ["next_boot", "live"]}}, ["module_id"]), "M", 3)
add("ml_module_remove", "Plan or remove a module. dry_run defaults to true.", obj({"module_id": {"type": "string", "maxLength": 15}, "dry_run": BOOL}, ["module_id"]), "M", 3)
add("ml_update_begin", "Begin staging a signed package: ML modules, a core with its symbols, or a test probe.", obj({"kind": {"type": "string", "enum": ["core", "module", "bundle", "probe"]}, "manifest": obj({"total_bytes": {"type": "string", "maxLength": 20, "pattern": "^[0-9]+$"}}, ["total_bytes"])}, ["kind", "manifest"]), "M", 3)
add("ml_update_status", "Return durable update state, received bytes and recovery flags. files says what is on the card when recovery is needed.", obj({"update_id": ID}, ["update_id"]), "R", 0, idempotent=True)
add("ml_update_verify", "Verify hashes, compatibility, space and power, and produce a change plan.", obj({"update_id": ID}, ["update_id"]), "M", 3)
add("ml_update_commit", "Install a verified package through rawusb.mo. Each previous file stays beside the new one as .bak. Takes effect after a restart, which this does not do.", obj({"update_id": ID, "plan_digest": S}, ["update_id", "plan_digest"]), "M", 3)
add("ml_probe_load", "Load a verified probe package now, through rawusb.mo. It stays until restart. A previous probe that still holds a buffer or hook is kept and the load is refused.", obj({"update_id": ID, "plan_digest": S}, ["update_id", "plan_digest"]), "X", 4)
add("ml_update_abort", "Discard staging unless commit has passed the safe boundary.", obj({"update_id": ID}, ["update_id"]), "M", 3)
add("ml_update_rollback", "Plan or restore the previous known-good generation.", obj({"update_id": ID, "dry_run": BOOL}, ["update_id"]), "M", 3)
add("ml_update_confirm_boot", "Confirm a verified new boot and retain the previous build as configured.", obj({"update_id": ID, "expected_build_id": S}, ["update_id", "expected_build_id"]), "M", 3)

add("power_status", "Return battery, external power, sleep/display state and known limits.", obj({}), "R", 0, idempotent=True)
add("power_keepawake", "Request a bounded keep-awake lease.", obj({"duration_s": {"type": "integer", "minimum": 1, "maximum": 900}, "reason": S}, ["duration_s"]), "W", 1)
add("power_keepawake_release", "Release a keep-awake lease.", obj({"lease_id": ID}, ["lease_id"]), "W", 1)
add("power_autosleep_get", "Return the effective inactivity policy.", obj({}), "R", 0, idempotent=True)
add("power_autosleep_set", "Set inactivity timeout when a validated setter exists.", obj({"timeout_s": U32, "enabled": BOOL}, ["enabled"]), "W", 1)
add("power_display_set", "Set display state and report Live View impact.", obj({"enabled": BOOL}, ["enabled"]), "W", 1)
add("power_standby", "Request standby where a verified primitive exists.", obj({}), "D", 2)
add("power_wake", "Attempt host-backed wake only when verified supported.", obj({}), "W", 1)
add("power_shutdown", "Request graceful shutdown. Default refuses active work.", obj({"active_work": {"type": "string", "enum": ["refuse", "stop_and_finalize"]}}), "D", 2)
add("camera_restart", "Request restart. Returns PHYSICAL_ACTION_REQUIRED if no software restart primitive exists.", obj({"active_work": {"type": "string", "enum": ["refuse", "stop_and_finalize"]}}), "D", 2)

add("diag_status", "Return heap, handles, battery, temperature, and Canon assert and ML crash counts since start. canon_assert_count is null without rawusb.mo.", obj({}), "R", 0, idempotent=True)
add("diag_logs", "Return bounded diagnostic log records. The first page also names CRASH and ASSERT logs on the ML card.", obj({"cursor": CUR, "limit": LIM, "level": {"type": "string", "maxLength": 15}}), "R", 0, idempotent=True)
add("diag_tasks", "Return verified read-only task metadata.", obj({"cursor": CUR, "limit": LIM}), "X", 4, readonly=True)
add("diag_selftest", "Run a bounded self-test suite.", obj({"suite": {"type": "string", "enum": ["protocol", "storage_scratch", "ram_owned", "read_only"]}}, ["suite"]), "W", 1)
add("artifact_info", "Return size, hash, media type, source, expiry and local availability.", obj({"artifact_id": AID}, ["artifact_id"]), "R", 0, host=True, idempotent=True)
add("artifact_download", "Download a camera object into the restricted host artifact store.", obj({"object_id": ID}, ["object_id"]), "R", 0, host=True)
add("artifact_upload", "Upload a host artifact into a camera staging upload.", obj({"artifact_id": AID, "upload_id": ID}, ["artifact_id", "upload_id"]), "W", 1, host=True)
add("artifact_release", "Release a cached artifact. Deletes only service-owned temporary objects.", obj({"artifact_id": AID}, ["artifact_id"]), "W", 1, host=True)

RISK_N = {"R": 0, "W": 1, "D": 2, "M": 3, "X": 4}


def c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


SCHEMA_TOKEN_MAX = 31
_PROP_RE = re.compile(r'"[A-Za-z_]+":\{"type":"[a-z]+"(?:,"[A-Za-z]+":(?:-?[0-9]+|\[[^\]]*\]|"[^"]*"))*\}')
_STRUCT = (
    '{"type":"object","properties":{', ',"additionalProperties":false', ',"required":["',
    '{"type":"string","maxLength":', '{"type":"integer","minimum":', ',"maximum":',
    '{"type":"boolean"}', '"type":"', ',"maxLength":', '{"type":"array","items":',
    ',"maximum":4294967295}', ',"maximum":2147483647}', '"enum":["', ',"pattern":"^[0-9]+$"}',
)


def schema_tokens(schemas):
    """Pick repeated fragments greedily. Bytes 1..31 never occur in compact JSON,
    so each token expands to exactly one fragment and decoding needs no nesting."""
    texts = sorted(set(schemas))
    cands = set(_STRUCT)
    for t in texts:
        cands.update(m.group() for m in _PROP_RE.finditer(t))
    picked = []
    while len(picked) < SCHEMA_TOKEN_MAX:
        best = None
        for c in sorted(cands):
            gain = sum(t.count(c) for t in texts) * (len(c) - 1) - (len(c) + 1)
            if gain > 0 and (best is None or gain > best[0]):
                best = (gain, c)
        if not best:
            break
        picked.append(best[1])
        cands.discard(best[1])
        texts = [t.replace(best[1], chr(len(picked))) for t in texts]
    return picked


def compact_schema(schema, tokens):
    for i, frag in enumerate(tokens, 1):
        schema = schema.replace(frag, chr(i))
    return schema


def c_escape_compact(s: str) -> str:
    return "".join("\\%03o" % ord(ch) if ord(ch) < 32 else ch for ch in c_escape(s))


def main() -> None:
    names = [t["name"] for t in TOOLS]
    assert len(names) == len(set(names)), "duplicate tool names"
    schema_doc = {
        "$schema": "https://json-schema.org/draft/2020-12/schema",
        "title": "camera-mcp tools",
        "tools": [{k: t[k] for k in ("name", "description", "inputSchema", "annotations", "risk", "profile", "host")} for t in TOOLS],
    }
    (ROOT / "tools.schema.json").write_text(json.dumps(schema_doc, indent=2) + "\n", encoding="utf-8")
    (ROOT / "registry.json").write_text(json.dumps({"version": 1, "tools": TOOLS}, indent=2) + "\n", encoding="utf-8")
    errors = {
        "application": [
            "UNSUPPORTED", "NOT_AVAILABLE_IN_STATE", "INVALID_ARGUMENT", "PERMISSION_DENIED",
            "APPROVAL_REQUIRED", "BUSY", "CONFLICT", "NOT_FOUND", "STALE_HANDLE", "STALE_CURSOR",
            "OUT_OF_RANGE", "QUOTA_EXCEEDED", "NO_MEDIA", "NO_SPACE", "MEDIA_CHANGED", "IO_ERROR",
            "CHECKSUM_MISMATCH", "INCOMPATIBLE_BUILD", "SIGNATURE_INVALID", "POWER_UNSAFE",
            "THERMAL_UNSAFE", "PHYSICAL_ACTION_REQUIRED", "TIMEOUT", "DISCONNECTED", "CANCELLED",
            "PARTIAL", "OUTCOME_UNKNOWN", "RECOVERY_REQUIRED", "INTERNAL",
        ],
        "jsonrpc": [-32700, -32600, -32601, -32602, -32603],
    }
    (ROOT / "errors.json").write_text(json.dumps(errors, indent=2) + "\n", encoding="utf-8")

    schemas = [json.dumps(t["inputSchema"], separators=(",", ":")) for t in TOOLS]
    tokens = schema_tokens(schemas)
    schema_max = (max(len(x) for x in schemas) + 1 + 63) // 64 * 64
    h = [
        "#ifndef MCP_SCHEMA_GEN_H",
        "#define MCP_SCHEMA_GEN_H",
        "struct mcp_tool_desc {",
        "    const char *name;",
        "    const char *description;",
        "    const char *schema;",
        "    int risk;",
        "    int profile;",
        "    int host_only;",
        "    int read_only;",
        "    int destructive;",
        "    int idempotent;",
        "};",
        "extern const struct mcp_tool_desc mcp_tools[];",
        "extern const int mcp_tool_count;",
        "/* Schemas are stored compact: byte N in 1..31 stands for mcp_schema_tokens[N]. */",
        "extern const char *const mcp_schema_tokens[];",
        "extern const int mcp_schema_token_count;",
        "#define MCP_SCHEMA_MAX %d" % schema_max,
        "#endif",
        "",
    ]
    (MOD / "schema_gen.h").write_text("\n".join(h), encoding="utf-8")
    c = ['#include "schema_gen.h"', "", "const char *const mcp_schema_tokens[] = {", "    0,"]
    c += ['    "%s",' % c_escape(frag) for frag in tokens]
    c += ["};", "const int mcp_schema_token_count = %d;" % (len(tokens) + 1), ""]
    c.append("const struct mcp_tool_desc mcp_tools[] = {")
    for t in TOOLS:
        schema = compact_schema(json.dumps(t["inputSchema"], separators=(",", ":")), tokens)
        c.append(
            '    {"%s", "%s", "%s", %d, %d, %d, %d, %d, %d},'
            % (
                t["name"],
                c_escape(t["description"]),
                c_escape_compact(schema),
                RISK_N[t["risk"]],
                t["profile"],
                1 if t["host"] else 0,
                1 if t["annotations"]["readOnlyHint"] else 0,
                1 if t["annotations"]["destructiveHint"] else 0,
                1 if t["annotations"]["idempotentHint"] else 0,
            )
        )
    c.append("};")
    c.append("const int mcp_tool_count = %d;" % len(TOOLS))
    c.append("")
    (MOD / "schema_gen.c").write_text("\n".join(c), encoding="utf-8")
    print("generated", len(TOOLS), "tools")


if __name__ == "__main__":
    main()
