# Changelog

## Unreleased 5D4 1.3.3 work — 2026-11-21

### Firmware and modules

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

### Python tools and documentation

- Add USB diagnostics, PTP downloads, MPU boot trace decoding, RAW12-to-MLV
  wrapping, and MLV frame inspection tools.
- Add same-shot Dual Pixel RAW highlight blending and tests. This combines
  A+B and A-only planes; independent A/B analog gain remains unsupported.
- Document dependencies, commands, generated files, camera-write operations
  and verification limits in the 5D4 and Python tool guides.

### Validation and limitations

The local 5D4 firmware, `rawusb`, `mlv_lite` and `mfconf` module builds
passed. The focus tracker, synthetic focus-rack tests and three Dual Pixel
blend tests passed. Build success does not validate all firmware addresses,
1080p completion timing, recording throughput or camera stability. This is
an experimental port rather than a general release.
