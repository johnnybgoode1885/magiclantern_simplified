# 5D4 Python tools

Run these commands from the repository root with Python 3. The USB tools
target the experimental 5D4 firmware 1.3.3 port. Offline converters can be
used without a connected camera. Paths below are examples, not bundled data.

Jump to [capture and recovery](#choosing-a-capture-or-recovery-tool),
[Files and disk images](#files-images-and-desktop-helpers),
[USB measurements](#usb-measurements-and-offline-diagnostics) or
[build and test helpers](#build-and-test-helpers).

## Dependencies

```sh
python3 -m pip install pyusb numpy
```

PyUSB also needs a host libusb backend and permission to claim the camera's
PTP interface. Close other applications using the camera and connect exactly
one Canon camera. NumPy is needed by `5d4_mlv_check.py`; the trace decoder,
RAW12 wrapper, EEPROM decoder and Dual Pixel blend use the standard library.
The USB bridge and recorder modules must be built and installed separately;
see the [5D4 guide](../platform/5D4.133/README.md).

## USB diagnostics and downloads

With `rawusb.mo` loaded:

```sh
python3 tools/5d4_raw_usb.py > status.json
python3 tools/5d4_raw_usb.py --logs-dir captures/logs > logs-status.json
python3 tools/5d4_raw_usb.py --mpu-boot captures/MPUBOOT.BIN > boot-status.json
python3 tools/5d4_raw_usb.py --raw-progress > progress.json
```

Create `captures/` before downloading the boot trace. Plain status does not
request Live View or upload files, but the loaded bridge itself installs
experimental control hooks. `--raw-progress` samples the RAW pipeline and
may execute the active reloadable probe. Start movie Live View manually
when investigating its buffers.

For standard Canon files, `5d4_ptp_fetch.py` uses PTP object downloads. MLV
listing/download requires the bridge with MLV capability:

```sh
python3 tools/5d4_ptp_fetch.py --list --pattern '*.MOV'
python3 tools/5d4_ptp_fetch.py --get MVI_0001.MOV --out captures
python3 tools/5d4_ptp_fetch.py --mlv-list
python3 tools/5d4_ptp_fetch.py --mlv-get 0 --out captures
python3 tools/5d4_ptp_fetch.py --rec-logs captures/logs
python3 tools/5d4_ptp_fetch.py --geometry
```

The MLV index is taken from the current `--mlv-list` output. Retrieve every
chunk of a split recording. Downloads check transfer sizes and MLV chunks
use CRC checks. A failed transfer can leave a partial host file; preserve
the camera original. `--geometry --live-view` changes Canon remote mode,
starts Live View, then attempts to stop it and leave remote mode.

Use `--help` for the additional buffer-capture and USB-tracing options.
The custom bridge version must match the tool's capability checks.

## Camera updates and probe execution

These operations change the card or execute code on the camera. Retain the
previous working files before using them:

```sh
python3 tools/5d4_raw_usb.py --upload-module modules/rawusb/build/rawusb.mo
python3 tools/5d4_raw_usb.py --upload-build path/to/5D4-build.zip
make -C modules/rawprobe build/rawprobe.mo
python3 tools/5d4_raw_usb.py --reload-probe modules/rawprobe/build/rawprobe.mo --raw-progress > probe.json
```

Uploads replace card files; restart to load them. `--upload-build` expects
the build ZIP format, not an individual `autoexec.bin`. `--reload-probe`
activates a synchronous `rawprobe.mo` for the current boot. Probe effects
depend on the compiled probe: the RAW probe may install temporary capture
hooks and alter the RAW path. It is not merely a file download.

`--remote-live-view` starts and stops Canon Live View around diagnostics.
Do not combine it with log retrieval or uploads; the parser rejects those
combinations. No command in this guide should be run just to check its syntax
while a camera is connected; use `--help` for that purpose.

## MPU boot trace decoding

```sh
python3 tools/5d4_decode_mpu_boot.py captures/MPUBOOT.BIN > mpu-messages.txt
```

This expects the ML startup recorder's `MPU1` format, containing at most
512 bounded records. It validates record sizes and prints direction and
packet bytes. Other files named MPUBOOT.BIN may have unrelated formats.

## RAW12 burst wrapping and MLV inspection

The RAW12 wrapper expects USB probe JSON containing
`raw_progress.pepper_burst`, plus completed full frames in capture order.
Retrieve those with the matching burst probe and bridge:

```sh
python3 tools/5d4_raw_usb.py --download-burst-dir captures/burst > burst.json
python3 tools/5d4_pepper_to_mlv.py burst.json captures/burst/frame1.raw captures/burst/frame2.raw --output diagnostic.MLV
python3 tools/5d4_mlv_check.py diagnostic.MLV --preview preview.png
```

Use the filenames actually produced by the download. Each input frame must
be exactly 13,333,896 bytes (4104 × 2166 × 12 / 8), with a matching completed
burst record. The wrapper refuses to overwrite its output. Its default CFA
is GBRG and default black level 512 is provisional; set `--cfa`, `--black`
and `--white` from the measured input when appropriate.

The MLV checker reports geometry, frame-number continuity, timestamp deltas,
pixel ranges and distinct-frame count. Preview output is a grayscale green
plane rendering. It loads the entire MLV into RAM; use a complete, manageable
file. Its timing-gap estimate assumes 25 fps, so intentional half-rate output
must be interpreted accordingly. It is not a general decoder for compressed
or arbitrary-bit-depth MLV.

## EEPROM diagnostic decoding

Keep Live View and recording off. Building the probe does not run it:

```sh
make -C modules/eepprobe build/rawprobe.mo
python3 tools/5d4_raw_usb.py --reload-probe modules/eepprobe/build/rawprobe.mo --probe-words 66 > eeprom-rows.json
python3 modules/eepprobe/decode_rows.py eeprom-rows.json eeprom.bin
```

This probe checks ROM signatures and readiness, then reads four bytes per
request. It references no EEPROM write routine, but powers the capture
device during reads. Check the decoder's missing-byte count: it still writes
a 256-byte file with zeros for missing bytes, so file size alone does not
prove a complete dump. EEPROM data may identify a camera; keep raw captures
private unless reviewed and redacted.

## Dual Pixel RAW highlight blending

See [DPRAW_HDR.md](DPRAW_HDR.md) for input preparation and calibration:

```sh
python3 tools/dpraw_hdr.py combined.pgm half.pgm blended.pgm --black 2048 --white 15000 --scale 2 --knee 512
python3 tools/test_dpraw_hdr.py
```

The example levels must be replaced with measured values. Inputs are linear,
aligned, same-shot A+B and A-only Bayer PGM planes. Output is a Bayer plane,
not a metadata-complete DNG or proof of separate A/B analog gains.

## Sharing results

The repository contains source and documentation, not raw firmware dumps,
camera captures or EEPROM contents. Captured files can contain identifiers,
filenames, timestamps and image data. Review those separately before sharing;
the source audit does not certify the privacy of future captures.

## Combined USB services on 5D4 1.3.3

Build the optional combined variant with `make -C modules/usbplus`. Its
output is `modules/usbplus/build/rawusb.mo`. It replaces the normal rawusb
binary. Disable standalone usbstor, usbbnch and usbmode for that build. Back up the
prior module and settings before installation. Changing binaries requires
a restart. Changing services within this build does not.

The list highlights the saved choice until you press SET or unplug.
Turn a dial or move the joystick to navigate. While selector_waiting is true,
host mode changes are refused. After confirmation use **Prefs → USB mode**. For Files, install fusepy and libfuse, select Files
first and run the first command. Run the second in another terminal before
changing modes. If only DCIM/MISC appears, the fallback is active. Unmount
and check the camera selection. Keep recording off and use one client.

```sh
python3 tools/5d4_storage.py --mount mnt/camera --devices
python3 tools/5d4_storage.py --mount mnt/camera --unmount
```

Files starts read-only in the combined build. Enable **USB card writes**
before mounting only when needed. Standalone usbstor v2 remains writable.
For RAW snapshot, enter idle movie Live View and run
`python3 tools/5d4_ptp_fetch.py --ch8-frame frame.raw`. A snapshot can tear.

### Combined services · 13 December 2026

Use a trusted host and one program at a time. Unmount Files and stop any
capture before changing modes. The legacy bridge retains privileged module
and probe upload support. Files read-only mode applies to the card service.

```sh
python3 tools/5d4_control.py inspect
python3 tools/5d4_control.py mode raw
python3 tools/5d4_stream.py --frames 25 check.raw
python3 tools/5d4_stream.py --verify check.raw
python3 tools/5d4_control.py mode webcam
python3 tools/5d4_webcam.py --check --frames 50
python3 tools/5d4_control.py mode ptp
```

Inspect is read-only and adds the optional C provider flag and storage IDs
to the 56-word cached state report. State fields can be stale. For RAW
and webcam start stock 1080p25 movie LV with recording and LTKIDS off.
The older single snapshot remains available in RAW video mode.
Use `state` for state only. The `put FILE`, `get NEWFILE` and `clear`
subcommands operate on 1–65536 bytes of private diagnostic RAM with CRC
and write readback. A disconnect clears it. No arbitrary address interface.

- Direct MLDISK.IMG relay runs SCSI on the camera over PTP without FUSE.
- Files, a FAT snapshot, and an SBC flash drive are separate card views.
- The RAW recorder and finalized lossless takes use the stream tools above.
- Preview, loopback, and the SBC webcam use the webcam tool above.

Run the offline suite from a built 5D4.133 checkout with Python 3.11+,
PyUSB, NumPy, FFmpeg, mtools, dosfstools, libusb development files, Clang,
the ARM toolchain and qemu-arm. The optional guest tests also require a
matching kernel and modules. Omit --reference without
the private archive, and --guests without matching kernel files.

```sh
python3 modules/usbplus/tests/run.py --reference "$RESEARCH_5D4" --guests
```

### PTP interleave diagnostic

Requires the separate usbbnch v2 module, Linux libusb development files,
one exclusive 5D4 and no recording. These commands read synthetic data and
Canon storage IDs. Stop at the first error. Keep the output of each run.

```sh
cc -O3 -Wall -Wextra -Werror tools/5d4_usb_async.c -pthread -lusb-1.0 -o ./usb5d
./usb5d --test
./usb5d --interleave
./usb5d --interleave-long
```


## Optional paired lossless recorder

Requires paired modules, PyUSB and a hard-link capable output filesystem. Recording still uses the card.

    python3 tools/5d4_lj_mirror.py take.MLV --strict
    python3 tools/5d4_lj_mirror.py take.MLV --compare card/ORIGINAL.MLV


### V10 Files and POSIX views

For writable SD or CF access, enable **USB card writes** in Prefs after
choosing Files and before opening the mount. Release clears this setting.
The optional device views live under the mount. Read dev/sensor or dev/state for one JSON snapshot.
dev/sda and dev/sdb link to the corresponding mounted card roots. The mem
and rom views require explicit local dump paths. Native USB disk still
serves only the protected RAM test image.

## Choosing a capture or recovery tool

| Source | Tool | Result |
| --- | --- | --- |
| Idle 1080p25 Live View in RAW mode | `5d4_stream.py` | Bayer frames and a matching JSONL timing and hash index |
| A single frame or a live RAW feed | `5d4_compose.py` | Alignment preview and clean frame grabs |
| A lossless take about to start | `5d4_lj_mirror.py` | Host mirror alongside the card recording |
| A completed lossless take | `5d4_stream_ingest.py` | Integrity report or a verified copy with a manifest |
| A running Canon 4K25 recording | `5d4_raw4.py` | Experimental packed RAW12 capture with delivery statistics |
| A saved six-frame pre-capture burst | `modules/storm/unpack.py` | MLV retaining the burst timestamps |

### Align and save a frame

Install Pillow and Tk for the finder. Replay accepts one or more individual
1824 × 774 little-endian Bayer frames. Each file must contain one frame.
For a live feed, omit `--replay` and use the same camera setup as
`5d4_stream.py`. Adjust the first image opacity to line up the next shot.
**Save clean RAW** saves the current frame without the overlay.

```sh
python3 tools/5d4_compose.py --first reference.png --replay first.raw second.raw --output stills
python3 tools/test_5d4_compose.py first.raw second.raw
```

The offline smoke test needs two visually distinct RAW frames. Add `--gui`
to exercise the controls on a test display.

### Inspect or copy a take offline

Keep split chunks together. Give the metadata reader every chunk to inspect.
It counts blocks and reports RAWX and AFLG fields without decoding pixels.
For ingest, supply only the first file. Omit `--output` to inspect in place.
Strict mode rejects missing frame numbers and intervals of 60 ms or longer.
Use `--decoder` with the built `5d4_stream_lj92` helper for pixel validation.

```sh
python3 tools/5d4_mlv_metadata.py take.MLV take.M00
python3 tools/5d4_stream_ingest.py take.MLV --strict --output verified
python3 tools/5d4_stream.py --mlv preview.MLV check.raw
python3 modules/storm/unpack.py burst.BST event.MLV
```

The third command requires the stream's original JSONL sidecar. The last
command accepts a BST1 file from the optional storm module. For a one-piece
take over USB, replace the ingest source with `--usb-index N` from the current
MLV listing and supply a new output directory.

### Experimental 4K and wide captures

Read the [RAW12 module restrictions](../modules/usbraw4/README.rst) first.
The receiver requires an existing Canon 4K25 card recording and an idle
`usbraw4` sender. Keep other recorder and probe modules disabled. Use a new
directory and allow 13,333,896 bytes per frame plus 64 MiB of free space.

```sh
python3 tools/5d4_raw4.py take4k --frames 10
```

Check `summary.json` for timing and loss flags before using `frames.raw`
and `frames.jsonl`. The receiver exits with an error when it detects issues.
Restart the camera after a disconnect or pinned buffer.

The following two tools run offline and take different inputs.
`5d4_wide10_budget.py` models buffer demand from a successful `--wide10`
benchmark JSON record. The estimate excludes sensor load.
`5d4_wide_recover.py` pairs WJB1 or WJS1 bands in unordered chunks and
writes complete little-endian 16-bit frames and `report.json` to a new
directory. Review skipped pairs in the report and retain the input chunks.

```sh
python3 tools/5d4_wide10_budget.py timing.json
cc -O2 tools/5d4_wide_decode.c -ljpeg -lm -o wide_decode
python3 tools/5d4_wide_recover.py --decoder ./wide_decode --out recovered part1.bin part2.bin
```

## Files, images and desktop helpers

- `5d4_devices.py` implements the optional views for `5d4_storage.py --devices`.
  They appear inside the mount. Memory views read user-supplied dumps.
- `python3 tools/5d4_desktop.py` packages the Files client with fusepy and
  PyUSB and prints the archive location. Run `python3 files.pyz --check`
  beside the archive to check Linux FUSE 2 and libusb before mounting.
- `python3 tools/5d4_camera_disk.py A HS_PORT` attaches slot A's
  `MLDISK.IMG` through the Linux disk relay. Substitute the numeric high-speed
  port and use `B` for the other slot. This requires the privileged
  `5d4-attach` helper. Leave `--writable` off for read-only access.

For a FAT snapshot, use Python 3.11+ and install mtools and dosfstools.
Choose a mounted data subfolder and a new, separate workspace. Export creates `camera.img` and
a backup. Eject the image after editing it and keep the source unchanged.

```sh
python3 tools/5d4_file_disk.py export card/DCIM snapshot --mib 512
python3 tools/5d4_file_disk.py plan card/DCIM snapshot
```

Review the proposed changes. Only `apply` writes them back to the mounted
folder. It requires write access, and removals or renames also require
`--allow-delete`. Keep an independent backup before applying changes.

## USB measurements and offline diagnostics

Use one client and an idle camera for each live benchmark. Run only the
command for the installed module. Card reads include storage latency.
Synthetic transfers measure the USB path without writing a recording.

| Command after `python3 tools/` | Requirement and measurement |
| --- | --- |
| `5d4_usb_link.py` | Read Linux USB descriptors, or use `--rom ROM1.BIN` offline to inspect firmware templates. |
| `5d4_ptp_read_bench.py --mib 32 --compare` | Standard PTP and a MOV or MP4 of at least 32 MiB. Compare 8 and 32 MiB requests without saving media. |
| `5d4_usb_ram_bench.py --rounds 1` | Time and verify the rawusb synthetic RAM payloads. |
| `5d4_usb_read_compare.py` | Use the same rawusb sender to compare Linux read sizes for a fixed 4 MiB payload. |
| `5d4_usb_send_compare.py --status` | Check the usbbnch sender. Omit `--status` to compare camera send sizes. |

`usb5d4_ptp.py` checks replies for video clients. `usb5d4_native.py`
provides optional libusb endpoints. Both are imported by clients.

```sh
python3 tools/5d4_binary_check.py < synthetic.bin
python3 tools/5d4_volume_audit.py fixtures
```

The first command checks a synthetic 5DB1 stream through its end marker and
prints record and byte counts. The second checks the reference ROM1.BIN and
RAM4.BIN digests before reporting candidate volumes as JSON. Follow the
[fixture instructions](../platform/5D4.133/fixtures.md) for the trusted RAM
digest. Keep dumps, reports and captured media out of Git.

## Build and test helpers

The build invokes `analyze_compile.py` to run GCC analysis separately
before compiling ARM C and C++ objects. Run `python3 tools/test_analyze_compile.py`
with the ARM toolchain to check the compiler rules. For the combined USB
suite, see the dependencies and test command above.

### Module and platform scripts

These support the build, fixture checks and protocol tests. Use the suite
runner where available. Some scripts generate files or require external
inputs. Keep generated headers, private inputs and reports outside Git.

| Directory | Scripts and purpose |
| --- | --- |
| `platform/5D4.133` | `make_help.py` builds indexed help. `check_analysis.py` verifies GCC reports. `check_port.py`, `check_foundation.py` and `test_foundation.py` check the port and firmware assumptions. `check_fhd.py` checks phase and clipping against external frames. |
| `modules` | `readme2modulestrings.py` converts module documentation to build metadata. |
| `modules/encprobe` | `generate_headers.py` prepares private probe headers. `reloc/dl.py`, `reloc/reloc.py` and `reloc/gen.py` support firmware analysis and relocation. |
| `modules/filmlook` | `generate.py` rebuilds look tables and `generate_label.py` renders glyphs. `tests/check.py` and `tests/matrix_check.py` exercise replay and matrices. `tests/native_fit.py` estimates fit error offline. |
| `modules/storm` | `tests/export.py` exercises the BST1 conversion described above. |
| `modules/rawusb` and `modules/usbbnch` | `tests/test_ram.py` checks the RAM benchmark. The usbbnch scripts `tests/check.py` and `tests/check_binary.py` check sender behavior and binary records. |
| `modules/usbpipe_probe` | `media.py` builds test media. `window.py` defines disk requests and `wire.py` checks the response sequence. |
| `modules/usbplus` | `panel_font.py` generates panel glyphs. Start the offline suite with `python3 modules/usbplus/tests/run.py`. |
| `modules/usbplus/tests` | `bridge.py`, `panel_check.py`, `storage.py` and `file_disk.py` cover control, display and files. `stream.py`, `stream_ingest.py`, `stream_replay.py`, `mirror.py` and `webcam.py` cover media. Guest helpers include `ptp_guest.py`, `ptp_qemu.py` and `webcam_qemu.py`. |
| `modules/usbraw4/tests` | `verify.py`, `replay.py`, `budget.py` and `disk.py` check RAW12 behavior, timing estimates and disk throughput. |
| `modules/usbstor/tests` | `card.py` and `mock_ptp.py` exercise card access and simulate transport. `qemu_disk.py`, `guest_disk.py` and `guest_fuse.py` exercise disk and FUSE access in guests. |
