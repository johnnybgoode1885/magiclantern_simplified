# Canon EOS 5D Mark IV 1.3.3 experimental port

This port targets Canon firmware **1.3.3**. Other firmware revisions are not
supported by its hardcoded interfaces. See the [changelog](../../CHANGELOG.md)
and [Python tools guide](../../tools/5D4_TOOLS.md).

## Firmware and RAM audit

The ZIP build runs [check_foundation.py](check_foundation.py) after module
staging. Set `RESEARCH_5D4` to an external fixture directory for the
optional firmware and capture checks. Provide the trusted reference RAM
digest in `ML_5D4_RAM_SHA256`. Without these fixtures, leave the directory
unset to check the build and inventory alone. Run from the ML root.

```sh
make -C platform/5D4.133 -j8
python3 platform/5D4.133/check_foundation.py "$RESEARCH_5D4"
python3 platform/5D4.133/test_foundation.py
python3 platform/5D4.133/check_port.py "$RESEARCH_5D4"
```

The [foundation checker](check_foundation.py) pins a SHA-256 digest of
the symbol names, kinds and addresses declared in [stubs.S](stubs.S).
The digest covers sorted, compact JSON built from those declarations.
Review changes against the instructions and callers before updating it.
With verified inputs, the checker also validates boot relocation ranges,
function entries and data addresses in memory. It does not export samples.

| Build report | Interpretation |
| --- | --- |
| build/module-bindings.tsv | Each staged module import resolved against the linked core ELF |
| build/prototypes.tsv | Counts from explicit external function prototypes in DWARF, with selected Canon argument counts checked |
| build/platform-macros.tsv | Single-line platform macro values seen by the compiler |
| build/literal-pools.tsv | Candidate address words by function, including masks, floats and other-camera branches in shared modules |

Remaining review includes complete parameter types, register ownership,
GUI key meanings, mode-dependent buffer lifetimes and live callback
sequences. The literal scan cannot see every computed pointer or instruction
immediate. The macro comparison detects stale builds. Only the separate
dump assertions check hardware meaning. Custom Navy Huffman codes are a
7D2-derived experiment. The stock pair was found in both 5D4 dumps.
Neither the alternate codes nor live bank writes have been validated by
this audit. Use Canon tables for baseline testing.

The old SD boot-block writer is unavailable on this port. RAM4 at 9448
contains FE3E0315, a code pointer where the generic path expects a device.
Generic zoom position, vignetting writes and audio meter reads lack verified
5D4 mappings and are excluded. The separate ASIF audio path remains.
The LED values come from FE26A1BC and FE26A1D6. The LVAE stores and their
widths are checked in the FE5538D6 through FE553E94 event procedures.

## Build

From the repository root, with the existing ML ARM toolchain and build
dependencies installed:

```sh
make -C platform/5D4.133 -j8 build/autoexec.bin
make -C modules/rawusb build/module_complete
make -C modules/raw_video/mlv_lite build/module_complete
make -C modules/mfconf build/module_complete
```

Firmware output is `platform/5D4.133/build/autoexec.bin`. Each module is
written to its own `build/` directory. A firmware build alone does not package
all module files or establish that a camera is ready for installation. Use
an already prepared ML card and retain its previous working build before
testing an update. This guide does not enable camera/card boot flags.

For the full update ZIP, run `make -C platform/5D4.133 -j8`. The build
renders seven indexed help pages from the bundled Argand font. Press INFO
on RAW video and turn the wheel to browse them. This checkout has no
5D4 ML-SETUP.FIR installer.

The local EOS QEMU model emulates the NFC tag on I2C0 with a synthetic
camera URI. Tag writes last for the session. This tests startup and local
reads and writes only. It does not emulate wireless pairing.

## RAW recording

Load `mlv_lite.mo`, enable RAW video, select Canon **4K 25p** or **1080p 25p**,
and start recording with Canon's Record button. **Resolution** shows the
dimensions saved in the MLV. Select the source in Canon's movie menu.

- **4K 25p** records packed RAW12 alongside Canon's movie. Choose the full
  4104 × 2166 frame or a centered crop in Resolution. DCI 4K is 4096 × 2160,
  Stripe is 2064 × 2160, QHD is 2560 × 1440, Full HD is 1920 × 1080 and
  HD is 1280 × 720. Stripe matches the dimensions of one internal MJPEG
  stripe. All crops use the same sensor readout.
- **1080p 25p** has a separate saved Resolution selection. Choose
  **14-bit lossless** or **12-bit lossless** in **1080p format** to record
  2232 × 1261 (default), 1920 × 1080 or 1280 × 720 without a Canon movie.
  The smaller sizes are experimental centered crops from the same readout.
  The 16-bit path stays fixed at 1824 × 774.

**12-bit Navy** and **10-bit Navy** are experimental 1080p format options.
They use Navy's 7D2 Huffman tables for the two LJ92 components. Both keep
14-bit stream precision, with reduced input levels (black/white 512/4095
and 128/1023 respectively). Reducing precision loses information. Huffman
coding preserves the resulting samples. Neither mode has been tested on
5D4 hardware. The 4K path still records packed RAW12.

For a first test, record a short 12-bit lossless reference, then 12-bit Navy
with identical exposure and framing. Check both DHTs, decoded levels, frame
sizes and dropped frames. Repeat the reference to check restoration before
testing 10-bit Navy. The recorder stops on a Navy error. The Huffman line
in RAW4K.LOG reports 1 for unexpected stock banks, 2 for write mismatch,
3 for unexpected DHT and 4 for failed restoration. Restart the camera on
error 4. Select the original 12-bit or 14-bit lossless option for Canon tables.

**Crop factor** shows horizontal crop relative to the 6720-pixel sensor
width, accounting for 3× horizontal sampling in 1080p. The 1824 × 774
figure is an estimate based on RAWC metadata.

RAW video settings select RAM buffer count, writing during recording,
destination card and output area. Half rate applies only to uncompressed RAW. Holding frames in RAM
limits 4K clip length; 1080p streams to the card. When possible, the default
destination is the card Canon is not recording to, under `RAW4K/`. The
alternative uses Canon's recording card. Follow the session log for the
actual output path. Large clips continue in `.M00`, `.M01`, and later chunks.

Per-session summary and write timings are saved to `ML/LOGS/RAW4K.LOG` and
`RAW4K.CSV`; 1080p capture polls are logged to `FHDPOLL.CSV`. Completion
timing assumptions and sustainable throughput still need camera validation.

## Focus confirmation

Load `mfconf.mo` and enable Focus / MF Confirm in Live View. Turn the focus
ring through best focus so the tracker can learn a contrast peak. This
works from image sharpness rather than a measured focus distance or phase
error. A chipless lens cannot gain viewfinder AF confirmation from this
module. See [validation notes](../../modules/mfconf/VALIDATION.md) for the
provisional image source and host tests.

## Diagnostics

Load `rawusb.mo` for the USB bridge and use the Python tools guide. The bridge
includes experimental local-control hooks and update operations; inspect the
chosen command's effects before using it. Reloadable probes run until return
and must leave no tasks, timers or callbacks behind.

The optional EEPROM probe builds as `rawprobe.mo`. Building it does not
install or run it. EEPROM reads can contain a body identifier. Keep the
results private.

## Timing and module audit, 2026-12-14

Build the shared modules first so the shared completion marker cannot mask
source changes. From the ML root run the following commands.

```sh
make -C modules -j6
make -C platform/5D4.133 -j8
python3 platform/5D4.133/check_port.py "$RESEARCH_5D4"
```

The checker uses the owner's 1.3.3 LOGS/ROM1.BIN, the five TG tables at
FEE2DF10 through FEE2E110, the channel map at FEB82484, the fifth VSize
run and the first SRM grant-size run. At 1080p25, 1210 clocks per line and alternating
1652/1653 lines match 50 MHz. The TG writes bypass ENGIO shadows.
Read clocks per line and base VSize from 0x47BF4 and 0x47BF0, then
current VSize from 0x12F74. Check against the active head mode at
0x21A54 and the five ROM table timings. Inconsistent snapshots fall
back to Canon's movie property. The reported rate stays nominal within
one line of dither. This measures Canon's configured timing. Direct
register overrides can bypass it. The clock constant does not set a PLL.
RAWVIDEO.TXT distinguishes Mem1 WR2 from the channel 8 Bayer stream.

[Canon specifications](https://www.usa.canon.com/support/p/eos-5d-mark-iv)
give ±5 EV for viewfinder stills, ±3 EV in Live View and movies, and
±3 EV flash compensation. Property write permissions are unchanged.
The 150,000-cycle debug estimate comes from
[The Digital Picture](https://www.the-digital-picture.com/Reviews/Canon-EOS-5D-Mark-IV.aspx).

On a fresh default settings directory, QEMU loaded adv_int, arkanoid,
bench, edmac, file_man, filmlook, lua, mfconf and mlv_lite together.
The existing LvGainController line 590 assertion also occurred on the
earlier filmlook baseline. Loading does not validate operation on hardware.
Old card .hid files can still hide menus. Existing .en files and custom
presets can change which modules load.

- adv_int uses external triggering and Quick Review. Internal release
  remains disabled. Lua exposes interval settings and a zero internal count.
- Use only the packaged 5D4 edmac.mo. It displays register shadows.
  Generic DMA tests and logging use unsupported interfaces.
- rawusb remains selectable because it accepts USB build updates and probes.
- The ZIP excludes crop_rec (only OFF) and dual_iso (no CMOS tables). sd_clock lacks
  a 5D4 backend. silent requires RAW redirection, which is a no-op here.
- autoexpo and ettr lack AE/BV hooks. deflick needs photo RAW and histogram
  support. dot_tune lacks AFMA access. img_name lacks prefix write permission.
- mlv_play and pic_view lack a working lossless decoder and verified display
  path. mlv_snd uses legacy audio DMA. selftest needs unavailable palette
  and DMA functions. The generic recorders assume control of RAW buffers.

### RAW color calibration

The core and the FHD USB and 4K Pepper exporters use the 5D4 D65 matrix
from model 0x80000349 in `modules/raw_video/mlv_rec/dng/camera_id.h`.
RAWI carries one matrix, so its first slot holds the DNG database's second
matrix with illuminant 21. The offline checker compares the linked
`raw_info` and both exported headers with that entry and checks VIDF bytes
against the saved camera frames. Existing recordings are unchanged.

For 14-bit Photo Live View, calibration checks the top border for dark
samples across all four Bayer phases. If that fails, calibration retries.
An isolated highlight peak with matching same-color neighbors on multiple
rows supplies the preview white level. Otherwise the default is 16200.
The estimator has synthetic tests only. The border location and clipping
behavior need a real Photo Live View capture. This does not predict CR2
exposure or assume the 7D2 gain register has the same meaning here.

FHD RAWI uses RGGB. The 1824 × 774 format uses the same phase
provisionally. The 4K format uses GBRG. The 14-bit and 12-bit ceilings
are 16383 and 4095. USB export accepts --white for calibration.
To reproduce the measurements, supply the firmware capture directory and the MLV-App LJ92 decoder source to `check_fhd.py`. The check requires NumPy.

### Live buffers and Canon movie statistics

The core reads the completed Imac1 descriptor at 0x3c934. It only returns
a borrowed preview in idle internal LCD movie LV at 25p. FHD has 900 × 506
active pixels with 1856 bytes per row. The 4K preview has 475 rows and
still needs on-camera pixel format confirmation. No writable playback
buffer is exposed. MF Confirm uses this same source.

Save RAW video status writes the Canon frame count, current file size
in hexadecimal bytes and buffer usage to ML/LOGS/RAWVIDEO.TXT when the
encoder owns the expected callback. FE3B421E installs the callback and
context. FE5E477E increments WriteFrameCount, FE5E232E updates the
indexed file size and FE5E4104 computes buffer usage. These ROM-derived
fields need comparison with a recorded Canon file on hardware. MLV has
separate counters.

Generic memory and rectangle copies run synchronously on the CPU.
Completion callbacks run inline in read then write order. Invalid
rectangles and overlapping copies with unequal strides return NULL.
SetEDmac programs idle channels during non-recording Live View through
the native setters. FE14736C and FE147894 supply the geometry and flag
constraints. A 64-bit address check covers repeated tiles, signed skips
and the final cursor. Callers must own the channel and provide sufficient
buffer space. The check cannot infer allocation boundaries. Routing,
starting transfers and IRQ setup remain outside this wrapper. The dedicated
5D4 recorder retains its own transfer routines. check_port.py runs the
host copy and movie counter tests and checks LOGS/RAM4.BIN.


### Port compatibility checks

DryOS task IDs use one-based slots and a generation in the upper half.
In RAM4 the active task 0x0A0D0066 is run_test in slot 102. The next
slot is console_task. Full IDs are checked against the current generation.
The partition decoder preserves both packed CHS fields and the LBA fields
from an unaligned 16-byte MBR entry. RTC arguments match FE5F432E and
FE5F4424.

The ENGIO list wrapper accepts terminated lists of up to 500 aligned
TG/HEAD register pairs in D0006000–D0007FFC during active Live View.
FE4E6588 returns a pair count. The wrapper checks the list before calling
Canon. Register values and sequencing remain the caller's responsibility.
No timing list is sent automatically. The single-register API accepts
six standalone TG/HEAD pairs. During non-recording Live View it also
accepts the current mode's exact pairs from FEE31494, FEE3108C and
FEE319AC when all three descriptor pointers agree with the mode index.
This supports replay, not switching modes. Save RAW video status records
rejections in ML/LOGS/RAWVIDEO.TXT. Generic bit-depth and gain requests
leave metadata unchanged. The dedicated recorder handles its own formats.

AF remapping requires agreement between the button assignment property
and Canon's getter. A temporary change waits for a property update and
attempts rollback on timeout. Restoration preserves intervening Canon menu
changes. The ComMgr focus lock indication still needs on-camera testing.
The copied playback zoom address, Canon dialog numbers, bottom-bar flag
and simulated front buffer flag have been removed. Q no longer opens
Focus based on the unverified Canon dialog number 9.

### Additional 5D4 menus

Enable **Overlay → Global Draw** in idle 1080p25 movie Live View on the
internal LCD. The histogram (luma or RGB) and waveform sample Canon's
completed UYVY preview. They describe the processed preview, including
picture style. They cannot measure RAW sensor clipping. Global Draw
defaults to off, uses its own 5D4 setting and pauses for recording,
menus, external monitors and unverified preview modes. Only the
low-priority scope renderer is needed. The legacy high-priority overlay
task is omitted on this port.

**Debug** now includes Show tasks, Show GUI events, Image buffers and
Free Memory. The event log prints the object value without dereferencing
it. Free Memory reports the Canon malloc pool only. Image buffers shows
Imac1 preview dimensions and row pitch when the descriptor is valid.
These controls still need hardware checks for screen placement, mode
transitions, memory pressure and redraw behavior. The unused zero
flash/ISO key aliases collided with wheel-up. They and the unverified
5D3 refresh event are omitted.

### Build analysis

Use Python 3 and an ARM GCC toolchain with the analyzer flags in
[analyze_compile.py](../../tools/analyze_compile.py). Tested with
arm-none-eabi-gcc 15.2. The normal standalone build is sufficient.

```sh
make -C platform/5D4.133 -j6
python3 tools/test_analyze_compile.py
python3 platform/5D4.133/check_port.py "$RESEARCH_5D4"
```

The shared ARM CC and CXX wrappers run GCC's path-sensitive analyzer for
each C or C++ object compilation, including nested modules and TCC.
They run a separate unoptimized analysis pass with production defines,
target ABI, all default analyzer checkers, fine-grained states, transitive
constraints, follow-up warnings, verbosity 3 and increased exploration
budgets. Normal code generation follows with the original compiler flags.
Assembly, prebuilt libraries and host-only tools are outside this check.

Each object has a sibling .analyzer.log. A standalone build refreshes
module dependencies, then check_analysis.py checks the core, TCC and
packaged modules before ZIP creation, including cached reports on
incremental builds. The summary is in build/analysis.txt. Missing reports
or analyzer findings stop packaging except for explicit unconditional
fatal stops in known objects and complexity diagnostics. Those diagnostics
mean GCC stopped exploring particular paths or expressions. They remain
in the logs. Other camera builds and unpackaged modules get diagnostics
without the 5D4 package gate. A clean report cannot verify hardware timing,
callback lifetime or behavior under live DMA.
