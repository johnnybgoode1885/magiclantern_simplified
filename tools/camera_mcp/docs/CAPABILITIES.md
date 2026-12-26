# Capability report

Grade: host/simulator unless marked otherwise. Body gates are listed in [HARDWARE.md](HARDWARE.md).
ISO/AE Canon units are `raw_iso` / `raw_ae` until a verified conversion exists. `power_standby` / `power_wake` stay `UNSUPPORTED` (PauseLiveView is not standby).

## Available on host (fake) and implemented for camera where noted

| Area | Status | Notes |
|---|---|---|
| Native PTP vendor opcode `0xA1EC` | implemented | module `mcpusb.mo` |
| Host MCP stdio bridge | implemented | `camera-mcp --backend fake\|usb` |
| Wire HELLO/SUBMIT/FETCH/ACK/bulk/POLL/CANCEL/GOODBYE | implemented | versioned in `protocol/wire.md` |
| Tool schemas | implemented | 120 tools; generated `protocol/tools.schema.json` |
| Filesystem CRUD (ordinary files) | host tested; body H03 pass on SD (CF not present) | journaled overwrite; protected paths refused; weak etag from size/mtime/ends |
| Canon setting get/set (allowlisted) | host tested; body H04 pass | picture style, clock, `exposure_compensation` and `drive` read-only (`PROP_AE` / `PROP_DRIVE` not allow-listed) |
| Movie format (`movie_format`) | host tested; QEMU path tested with a modelled MPU reply; hardware: 4K 25 MJPEG ↔ FHD 25 ALL-I set, read back and restored in stills mode with Live View off (other pairs, movie mode and NTSC unrun) | e.g. `fhd-25-all-i`; MOV 4K MJPEG and FHD ALL-I/IPB in the current video system, from a listed format only; 24.00p only from 24.00p; stills mode with Live View off or movie mode with Live View (stills Live View refused); `BUSY` while an earlier change is undelivered; persistent Canon property; H07 unrun |
| High Frame Rate (`high_frame_rate`) | host tested; not yet run on the camera | Canon menu call FE4B14AA, PROP 0x80040070 |
| Photo / burst / focus stack | host tested; body H06 pass for single photo and burst | under-confirmed shutter → `partial`; `job_cancel` cannot rewrite finished jobs; `photo_bracket` refused (no validated exposure setter) |
| Video start/stop / max duration | host tested; body start did not begin recording | 5D4 port leaves `CONFIG_MOVIE` unset, so `movie_start` is a no-op. The loaded module reports `IO_ERROR`; the tree now reports `UNSUPPORTED`. Enable and validate Canon movie start on this port |
| Live View enable/disable/frame/stream | host tested; body H08 steps pass in movie mode at 25 fps | frames are not mapped in other modes; full-frame heap blob up to 2 MiB when geometry exceeds 64 KiB stage |
| Owned RAM CRUD | host tested; body H09 pass | |
| Sensors / watch | host tested; body H10 pass | long ids rejected; watch expires; `shutter_count` lags within a session |
| ML settings allowlist | host tested | save reports `durable:false` |
| Keep-awake | host tested; body H13 pass | expires; restores powersave |
| Standby / wake | `UNSUPPORTED` | PauseLiveView is not power standby |
| Camera restart | experimental; body H13 pass | `ml_5d4_recovery_request` / `PROP_REBOOT` |
| Focus stack | host tested | `photo_focus_stack` drives focus between shots |
| Direct shutter SW1/SW2 | host tested | `shutter_control`; no file path claimed |
| System monitor | host tested | `diag_status` adds battery, EFIC raw/°C (host), task_max; CPU % null |
| Side-channel advertise | implemented | `sidechannel_info`; high-rate media stays off MCP JSON |
| Artifacts | host-owned | camera returns `UNSUPPORTED` |
| Agent TCP front-door | host | `camera-mcp --listen host:port` newline JSON-RPC |

See [FEATURES.md](FEATURES.md) for the full operator request map and [SIDECHANNEL.md](SIDECHANNEL.md) for video/RAW ingest.

## Unavailable or partial (with missing prerequisites)

| Capability | Code | Missing prerequisite / cause | Required work |
|---|---|---|---|
| Software shutdown | `PHYSICAL_ACTION_REQUIRED` | no validated power-off | verified shutdown + H13 |
| RAM / CPU / sensor execute & sensor MMIO | `UNSUPPORTED` | tools present; no allowlist/trampoline | map + hang policy + H09 |
| Stabilizer / mirror-only | `UNSUPPORTED` | no validated setter/primitive | IS/MLU remote API + H05 |
| Camera °C on body | null | no `EFIC_CELSIUS` on 5D4.133 | calibrated conversion + H10 |
| Empty directory delete on camera | implemented (host untested on body) | `FE4946A3` empty-dir remove, same as usbstor | H03 |
| Nested recursive delete | implemented (host tested) | up to 16 files, depth 4; dirs removed bottom-up | H03 |
| Existing firmware RAM regions | `UNSUPPORTED` | no validated address allowlist | map + coherence rules + H09 |
| Package install / rollback | host tested; body H12 unrun | HMAC-SHA256 with the enrolled grant key; Ed25519 is not verified on camera | sacrificial-media H12 |
| Boot confirm after install | host tested; body H12 unrun | requires `INSTALLED_PENDING_BOOT`, a new boot id, and a matching running build | depends on H12 |
| ML settings import apply / live reload | `UNSUPPORTED` | not proven safe | validated import path + H11 |
| Canon settings factory reset | `UNSUPPORTED` | defaults not validated | allowlisted reset + H04 |
| Camera mode set (still/movie selector) | body: `PHYSICAL_ACTION_REQUIRED`; fake: succeeds | physical switch on camera; host sim toggles state | local action; H05 |
| Autosleep setter | `UNSUPPORTED` | property not on 5D4 write allowlist | allowlist evidence + H13 |
| ML RAW recording | `UNSUPPORTED` on hardware | pipeline not validated | ML RAW control proof + H07 |
| Video format catalog | partial | `movie_format` refuses HD 100/119.88, MP4, IPB Light, HDR and time-lapse; unlisted blocks read as `raw:` words | body evidence per mode + H07 |
| Photo `timeout_ms` wait | reported unused | does not fire a second shutter | optional AF/shutter wait + H06 |
| Stream `timeout_ms` wait | waits for frame interval only | does not invent a later `after_seq`; waits up to timeout for the pull interval | H08 |
| Photo result path on hardware | body H06 | polls up to 10 s for a settled `XXXX####` file in the DCIM folder (this body uses `IMGL`); `OUTCOME_UNKNOWN` if missing | confirmed on H06 |
| Video clip path on hardware | best-effort `/DCIM/.../MVI_|IMG_####.{MOV,MP4}` | recorded around stop via `file_number` + `get_dcim_dir()`; empty if missing | H07 |
| Battery percent | null on hardware | getter not exported | export or alternate source + H10 |
| Audio meters as dB | not claimed | unvalidated on 5D4 | calibration + H10 |
| >=4 GiB files | refused | `FIO_GetFileSize64` then 32-bit seek/bulk offsets | matching autoexec export + H03 |
| Enrolled device keys | offline-provisioned SD/host key | host tests and ARM build | physical validation |

## Hardware validation

See [HARDWARE.md](HARDWARE.md). Simulator results are not hardware passes.
