# Changelog

## Unreleased 5D4 1.3.3 work

- Add ARM/Thumb module relocations and 5D4 firmware interface checks.
- Extend in-camera focus and exposure guides, preview aids and Filmlook.
- Add LJ92 recorder startup, buffer management, monitoring, and clip review
  improvements. The default extra buffer is 384 MiB and Prewrite can be
  turned off. Prewrite can delay capture and adds padding to each clip.
- Extend optional USB control, storage and RAW transport. Add offline clip
  verification, recovery and benchmarking tools.

### 2026-12-13 to 2026-12-14

#### Camera controls and packaging

- Add seven indexed help pages and a read-only EDMAC channel viewer to
  the 5D4 package. Include filmlook, Advanced Intervalometer, Arkanoid and
  Lua. Omit crop_rec and dual_iso, which lack 5D4 backends.
- Add filmlook for idle 1080p25 movie Live View. Browse presets and custom
  cube files with the dial or joystick. Preview starts off and stops during
  recording. The panel matrix approximates the selected look.
- Drive intervalometer ramps from Quick Review and sample completed preview
  frames for focus confirmation. Limit memory benchmarks to owned buffers.
- Add optional storm pre-capture for six frames around a marked event.
  Saving the burst to the card is a separate action. Lightning detection
  remains experimental.

#### Recording, USB and desktop tools

- Keep lossless recording on the LTKIDS path, report missing stop events
  in raw_vidx and include the 5D4 D65 matrix in Pepper MLV exports.
- Add optional usbplus services for Files, RAW streaming and webcam output.
  Confirm the service on the camera and unmount Files before switching.
  Card writes require explicit opt-in in the combined module.
- Add host tools for frame alignment, lossless MLV mirroring and ingest,
  FAT image exchange, USB benchmarks and recovery of paired wide frames.
  See the [Python tools guide](tools/5D4_TOOLS.md) for setup and examples.
- Add an experimental RAW12 receiver for an existing Canon 4K25 recording.
  Offline replay does not establish sustained capture on hardware.

#### Build and diagnostics

- Run GCC analysis before compiling 5D4 objects and check the reports
  during packaging. Add offline tests for USB services and media handling.
- Add optional probes for preview state, 4K timing and USB transfers.
  Keep experimental capture modes out of the standard package.

### 2026-12-12

- Add 25 fps lossless RAW recording with camera audio in MLV. Check Live View
  geometry before capture, recover out-of-phase captures, and queue compressed
  frames across up to four SRM blocks. Hardware tests produced 2232×1261 clips
  with no dropped frames on some takes. Long card-write stalls still caused
  overruns on others.
- Delay Canon's USB connection until `rawusb` can keep the camera controls
  active, and raise the DryOS task limit. One cable-connected hardware boot
  passed after the change. The separate MPU boot capture is now opt-in.
- Add `usbstor` and `tools/5d4_storage.py` for FUSE access to both cards over
  PTP. Version 2 supports writes. The fallback shows Canon's read-only PTP
  object view. The experimental `usbmode` selector changes the advertised
  USB personality. Its mass-storage option has no disk command responder.
- Use the ROM-verified 50-channel EDMAC map on the 5D4. The connection lookup
  is based on static analysis and still needs hardware validation.
- Preserve opt-in encoder, audio, startup, Live View timing, and 4K width
  probes. A 25-to-24 fps Live View redirect worked on hardware. The 30 fps
  and shortened-line experiments failed.

### 2026-11-21

#### Firmware and modules

- Add experimental Bayer writer/reader redirection and buffer ownership
  tracking, Live View state hooks, firmware interfaces, and card free-space
  reporting for the 5D4 recorder.
- Synchronize RGBA refresh with Canon's display semaphore and show startup
  progress without waiting indefinitely for a bitmap surface.
- Capture bounded startup MPU exchanges to `ML/LOGS/MPUBOOT.BIN` for analysis.
- Add the `rawusb` PTP diagnostics bridge, card file retrieval and updates,
  local-control experiments, and synchronous reloadable RAW probes.
- Add `mlv_lite` recording paths for Canon 4K 25p and 1080p 25p, with card
  selection, 4K output crops, half-rate output and split MLV files.
- Guard unavailable crop-rec hooks and block opening the ML menu while RAW
  recording is active. Sensor crop presets remain unimplemented on 5D4.
- Add `mfconf` Live View contrast focus confirmation, including tracker and
  synthetic-image tests. The Live View image layout needs camera validation.
- Add a ROM-signature-guarded sensor EEPROM read probe. No EEPROM write
  routine is included.

#### Python tools and documentation

- Add USB diagnostics, PTP downloads, MPU boot trace decoding, RAW12-to-MLV
  wrapping, and MLV frame inspection tools.
- Add same-shot Dual Pixel RAW highlight blending and tests. This combines
  A+B and A-only planes; independent A/B analog gain remains unsupported.
- Document dependencies, commands, generated files, camera-write operations
  and verification limits in the 5D4 and Python tool guides.

#### Validation and limitations

The local 5D4 firmware, `rawusb`, `mlv_lite` and `mfconf` module builds
passed. The focus tracker, synthetic focus-rack tests and three Dual Pixel
blend tests passed. Build success does not validate all firmware addresses,
1080p completion timing, recording throughput or camera stability. This is
an experimental port rather than a general release.
