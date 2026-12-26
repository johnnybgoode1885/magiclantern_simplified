# Porting record

Target: Canon EOS 5D Mark IV, firmware 1.3.3, Magic Lantern platform `5D4.133`.
ML branch: `dev`.
License: GPL v2.
Firmware fingerprint: survey ROM `data/LOGS/ROM1.BIN` SHA-256 `f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159`.

## Discovery

| Area | Evidence | Decision | Status |
|---|---|---|---|
| PTP registration | `ptp_5d4_add_operation` at FE4405A4, used by rawusb/usbstor | Register opcode `0xA1EC` | static trace |
| Opcode collisions | 0xA1E8..0xA1EB and 0xA1ED already used | Use 0xA1EC | static trace |
| Volume mapping | `fio-ml.c` CARD A=`A` CF, CARD B=`B` SD | logical `cf`/`sd` | static trace |
| Module loader | 5D4 loads `.mo` modules | Prototype as `mcpusb.mo` | static trace |
| Restart / shutdown | `copy_and_restart` is boot trampoline; no safe software power-off | `PHYSICAL_ACTION_REQUIRED` | static trace |
| Empty directory delete | `FE4946A3` Thumb empty-dir remove (usbstor/usbclean v2); signature `b5f8 4604` at `FE4946A2` | `plat_fs_remove` uses it for directories | static + ROM bytes |
| Preview frame | `plat_lv_frame` / geometry | host fake yuv422 (64x48, pitch 128) like the camera; body H08 steps pass in movie 25p | host tested / hardware partial |
| Photo RAW | no separate mapped buffer | `UNSUPPORTED` for `photo_raw` | host tested |
| Live View RAW | mapped when available; black/white/CFA null when unknown | report measured fields only | host tested |
| Existing RAM regions | 1 GB of main RAM above the first 16 KB, read only | `ram_region_read` returns up to 256 bytes; write/dump `UNSUPPORTED` | read untested on the body |
| Owned RAM | in-module alloc/read/write/resize/zero/free | body H09 pass | host tested / hardware pass |
| Keep-awake | `powersave_prohibit` / `permit` | expires; reported in `power_status`; body H13 pass | host tested / hardware pass |
| Standby / wake | PauseLiveView is not power standby | `UNSUPPORTED` | host tested / hardware reported |
| Autosleep set | `PROP_AUTO_POWEROFF_TIME` not on 5D4 write allowlist | `UNSUPPORTED` | static trace |
| Device entropy / key storage | not verified | operator-generated SD/host key, trusted card storage | open |
| Recovery bootstrap | none proven | manual card-reader restore | open |
| Package install | MLPK1 container, HMAC-SHA256 with the enrolled grant key, written by `rawusb.mo` | Ed25519 is not verified on camera; hardware H12 unrun | host tested |
| ML RAW recording | not validated for MCP | refused on hardware | static / host |
| Video formats catalog | only current movie mode observed | no invented combinations | host tested |
| Max-duration stop | housekeeping stops recording; clip path kept for `video_stop` | finalized when path exists | host tested |
| Throughput / CPU / heap vs recording | not measured on body | keep PTP short; no sleeps under locks; refuse ML RAW control until proven | open — needs H07/H15 soak |

Do not copy addresses from another camera.
Body gate results are in [HARDWARE.md](HARDWARE.md). Open gates still need a body run.
