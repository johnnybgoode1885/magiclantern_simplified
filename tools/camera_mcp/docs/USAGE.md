# Operator usage

Build the simulator and module:

```sh
python3 tools/camera_mcp/protocol/generate.py
make -C modules/mcp_usb/tests test
make -C modules/mcp_usb build/module_complete
```

Run the host adapter against the fake camera:

```sh
python3 tools/camera_mcp/camera-mcp --backend fake --profile read-only
```

Optional agent front-door (newline JSON-RPC over TCP; same tool schemas; not a second camera protocol):

```sh
python3 tools/camera_mcp/camera-mcp --backend fake --profile read-only --listen 127.0.0.1:8765
```

High-rate video/RAW/PCM must use a dedicated USB ingest process — see `docs/SIDECHANNEL.md`.

## Local Qt console

Operator GUI (MCP and/or rawusb). Only one PTP owner at a time — do not run
`camera-mcp --backend usb` and RawUSB together.

```sh
python3 -m venv /tmp/camera-gui-venv
/tmp/camera-gui-venv/bin/pip install -r tools/camera_mcp/requirements.txt
# RawUSB direct (default): uses tools/5d4_raw_usb.py + 5d4_control.py + webcam page
/tmp/camera-gui-venv/bin/python tools/camera_mcp/camera-gui --backend rawusb
# MCP simulator
make -C modules/mcp_usb/tests mcp_sim
/tmp/camera-gui-venv/bin/python tools/camera_mcp/camera-gui --backend fake
```

RawUSB preview needs the combined bridge in **webcam** mode and idle movie Live View
(FHD25/4K25), same as `tools/5d4_webcam.py`.

Standard MCP client config (replace `ML_ROOT` with the absolute Magic Lantern tree path):

```json
{
  "mcpServers": {
    "camera": {
      "command": "python3",
      "args": [
        "ML_ROOT/tools/camera_mcp/camera-mcp",
        "--device", "<serial>",
        "--profile", "read-only",
        "--backend", "usb"
      ],
      "cwd": "ML_ROOT"
    }
  }
}
```

The USB command is implemented. It is not hardware-validated by this document.
No root execution is required. Do not present a bare `camera-mcp` binary as installed unless that entry point exists on `PATH`.

## Hardware bring-up order

1. Load `mcpusb.mo` with `MCP USB writes` OFF. Run H01/H02 HELLO.
2. Confirm lease/profile with a read-only `tools/list` and `camera_info`.
3. Enable writes from the MCP USB menu when intentional; inject a host grant.
4. Exercise media, settings, capture and Live View only after the matching H0x gate.

Gate runner (reports `blocked` when no Canon USB; never treats host/sim as pass):

```sh
python3 tools/camera_mcp/hw_gates.py --check
python3 tools/camera_mcp/hw_gates.py --try-hello --json /tmp/mcp-hw-gates.json
```

See `docs/HARDWARE.md` for gate definitions and recording a pass.

## Example tool calls (fake backend)

```text
tools/call camera_info {}
tools/call fs_list {"volume":"sd","path":"/"}
tools/call photo_capture {"destination":"card","autofocus":false}
# autofocus defaults to false; autofocus true uses the unvalidated AF-lock capture path
tools/call canon_settings_get {"keys":["movie_format"]}
tools/call canon_settings_set {"key":"movie_format","value":"fhd-25-all-i"}   # stills with LV off, or movie mode with LV
tools/call canon_settings_set {"key":"high_frame_rate","value":"on"}   # movie mode with LV; changes the movie format, turn it off again
tools/call canon_settings_set {"key":"image_quality","value":"raw"}   # Live View off, for the card Canon records to; back with "raw+large-fine". RAW only frees about 330 MB of buffer
tools/call canon_settings_set {"key":"file_destination","value":"cf"}   # card Canon records to, "cf" or "sd"; Live View off. Each card has its own image_quality
tools/call canon_settings_set {"key":"movie_servo_af","value":"off"}   # movie mode with LV; lets focus_drive move the lens
tools/call camera_mode_set {"mode":"video"}   # back with "photo"; close menus first
tools/call video_start {"backend":"canon"}
tools/call video_stop {"recording_id":"rec-1"}
tools/call liveview_stream_open {"max_fps":2}
tools/call diag_status {}   # canon_assert_count needs rawusb.mo; ml_fatal_count comes from the ML core
tools/call diag_logs {}     # also names CRASHnn.LOG and ASSERTnn.LOG on the ML card, except while recording
tools/call liveview_stream_next {"stream_id":"<id>","timeout_ms":500}
```

Install modules, a core or test code (`rawusb.mo` must be loaded, Live View off):

```sh
cd tools/camera_mcp   # the operator runs this, with CAMERA_MCP_GRANT_KEY_FILE set
python3 -m camera_mcp.package --boot-id <boot_id> --build-id <ml_build> -o update.mlpk mcpusb.mo rawusb.mo
./camera-mcp --register-artifact update.mlpk
```

`camera_info` gives `boot_id` and `ml_build`. Give `autoexec.bin` and `5D4_133.sym` of one build together, or `rawprobe.mo` alone. The tool prints the kind and `total_bytes`.

```text
tools/call ml_update_begin {"kind":"module","manifest":{"total_bytes":"<total_bytes>"}}
tools/call artifact_upload {"artifact_id":"<id>","upload_id":"<upload_id>"}
tools/call ml_update_verify {"update_id":"<id>"}
tools/call ml_update_commit {"update_id":"<id>","plan_digest":"<digest>"}   # active after a restart
tools/call ml_probe_load {"update_id":"<id>","plan_digest":"<digest>"}      # kind "probe" instead of commit; active now
tools/call ml_update_rollback {"update_id":"<id>","dry_run":false}          # previous files back, then restart
```

Qt console MCP USB needs a selector:

```sh
/tmp/camera-gui-venv/bin/python tools/camera_mcp/camera-gui --backend usb --device <serial>
# or: --path <bus>:<address>
```

Unavailable tools return `UNSUPPORTED` or `PHYSICAL_ACTION_REQUIRED` with a reason; do not retry them as if they succeeded.
