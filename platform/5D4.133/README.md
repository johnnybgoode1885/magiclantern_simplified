# Canon EOS 5D Mark IV 1.3.3 experimental port

This port targets Canon firmware **1.3.3**. Other firmware revisions are not
supported by its hardcoded interfaces. See the [changelog](../../CHANGELOG.md)
and [Python tools guide](../../tools/5D4_TOOLS.md).

See [RAW benchmarks](../../tools/5D4_RAWBENCH.md) for profiling, storage
sweeps, USB test takes, log analysis and buffer simulation.

## Playback and shooting controls

- RAW video → FHD review → Q opens the player controls. Still and Replay
  start with the most recent local take. Leave Cache LJ previews off for
  disk playback. Plain 16-bit review is limited to the last chunk.
- In idle FHD25 on the internal LCD, choose Folder (current DCIM folder
  or A:/RAW4K or B:/RAW4K), press Q on Scan clips and close the menu.
  Reopen it and select Clip. Folder page selects groups of 32 short .MLV
  filenames in directory order within the first 4096 entries. Rescan after
  changing page, folder or card. Q on Thumbnail or Open clip runs when the menu
  closes. These actions select a clip in place of the last take and clear
  its optional RAM preview cache. Thumbnail shows one first-frame preview
  with the path, dimensions, precision, 25p cadence and frame/chunk counts.
  Only complete, matching 5D4 FHD25 LJ92 sets with supported headers open.
- Use Q on Previous frame or Next frame to step, or set Still position
  and use Q on Seek to position. Close the menu to see each action.
  A RAM index keeps 64 recent positions plus 64 checkpoints at 32-frame
  intervals. A cache miss may require rescanning. Replay step decodes
  every 1st, 2nd, 4th or 8th LJ92 disk frame. Replay rate sets a ceiling
  of 1, 2 or 5 displayed frames/s or removes the extra delay. Actual speed depends on decoding. Half-press
  exits. No sound playback or 4K playback.
- LJ disk preview → Color samples Bayer quads up to 360×204. Preview EV
  adjusts brightness by whole stops. Preview WB offers approximate daylight,
  tungsten, shade or custom red and blue trims in sixteenths of base gain.
  Color look offers Mono grain, Warm and Cool. These settings affect only
  the color replay display. The original Green option remains the default.
- RAW histogram → Wide zebra, Wide color or Wide peak selects a
  full-width sampled RAW monitor where aspect permits. LJ92 starts with
  72×40 samples. If the scan runs over 6 ms, the next scan uses 36×20.
  Waveform can reduce its sampling from four Bayer quads per cell to one. The display refreshes at most twice a second.
  Small highlights and edges between samples can be missed.
  They may disappear under load. Check recording performance before use.
- Pre-record → Auto retains up to 96 compressed frames without sound or
  64 with sound at FHD25. The visible count depends on free contiguous
  memory. REC arms, REC saves and REC stops. Arming expires after 60 s.
- Adaptive writes uses the actual padded lengths of queued frames up to
  8, 12 or 16 MiB per write depending on queue depth. Time left adds a scene estimate. LJ next take can suggest lower
  precision after 50 saved frames. Q applies the change for future takes.
  10-bit uses Canon tables. The precision stays fixed within a take.
- Overlay → LCD aid → Large preview → Full anam. fits a 720-wide luma
  view for the four anamorphic modes on the idle internal FHD25 display.
  Level (test) listens for Canon level reports. It sends no enable request.
  Posture and angular units need hardware confirmation.
- Shoot → Interval cues uses Timelapse plan timing for manual shooting.
  Enable Counter guard before starting to skip cues when the previous
  file number has not advanced or the camera is busy. It stops on counter
  jumps, unexpected changes or a drive/folder change. File counts do not
  confirm a successful save. HDR prompts can announce the next shutter
  after an observed bracket shot. Both options default to off.
  In fixed ISO photo M, store center in HDR shot plan, then start Photo
  sequence. HDR next shutter changes Tv on Q. Release manually, check
  results and restore the original shutter afterwards. No automatic release.
- Focus → Focus travel monitors a manual move to a mark, stack or rack
  target. Choose Rack step number before starting a rack rehearsal.
  It never drives a lens. Distance reports can be coarse.

## Firmware and RAM audit

Run the ARM loader test with an ARM cross compiler and QEMU. The optional
ZIP scan models two placements for direct calls into Thumb core code.
The guest runs the relocation functions with synthetic sections and
exercises direct and distant calls, jump capacity and allocation failures.

```sh
python3 platform/5D4.133/check_loader.py --qemu qemu-system-arm --package platform/5D4.133/build/magiclantern.zip
```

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
| build/prototypes.tsv | Compiled return and argument classes across the core and staged module objects, including selected static callbacks |
| build/stub-coverage.tsv | Function entry with instruction set bit, staged import flag and explicit DWARF prototype flag |
| build/asif-layout.tsv | Input word indices copied to Canon event payloads, reconstructed by [dma_abi.py](dma_abi.py) with verified dumps |
| build/stub-evidence.tsv | Verified ROM source after relocation, decoded direct branches, extra ROM witness and independent RAM callback slot when available. Generated with captures only |
| build/platform-macros.tsv | Single-line platform macro values seen by the compiler |
| build/literal-pools.tsv | Candidate address words by function, including masks, floats and other-camera branches in shared modules |

The signature check compares integer width and signedness, floating-point
classes, pointers, void results and variadic arguments. It rejects the ARM
VFP register calling convention. A matching pointer class leaves the
pointee layout and callback prototype open. Some entries are used only
as addresses. For example, MLV Lite compares ErrCardForLVApp_handler to
the current dialog handler. It never calls that address.

### The 82 functions initially missing compiled prototypes

[The review table](stub_abi.tsv) records the even instruction address for
each Thumb function. Inputs occupy r0 through r3, then successive words at
entry SP. A star marks a pointer, a dash means no input observed, and an
underscore skips a register for alignment. A frame count includes the four
register words. It does not establish how Canon grouped fields into C
aggregates. Keep the three ASIF frames out of the scalar audio API.

Results use r0 except for a pair in r0:r1. The 32-bit seek caller tests
only the low word. A byte is zero extended. Status, zero and word describe
observed values without assuming the original C signedness. Discard means
the caller must ignore the result. It does not prove a C void declaration.

The checker decodes indexed Thumb branches from ROM1 and checks additional
references recorded in the table. The 11 canon_edmac_* bodies have no
independent caller or registration in this review. Keep their programming
interfaces disabled. RAM corroborates five boot-copied registrations, the
installed MPU callback and the active Live View dialog. ML's own symbol
table in RAM cannot independently verify the port. TCM entries use Canon's
boot copy ranges to locate code in ROM1.

The separate ARM header probe checks [private declarations](include/platform/canon_calls.h)
and shared interfaces without adding calls to the camera build or counting
probe symbols as linked prototypes. Every emitted prototype in the review
is checked against the recorded argument and result classes.

### DMA and return paths

The 11 EDMAC routines, three ASIF routines and 30 return investigations
cover 35 distinct functions. Nine EDMAC routines are in both groups.
The exit notes in the review table distinguish observable r0 values
from results callers can use. For example, the shadow write leaves a
masked address, and three IRQ restore paths pass the saved interrupt
mask through r0. Neither value establishes a success code. The startup
handoff is different. The BTCM scheduler transfers control to FE366258,
which replaces SP and executes RFEIA. The 5D4 declaration is noreturn.

The connection query follows the 134 ROM rows at FEB82960. Read selector
offsets jump at 56 and 100. The first word in each row is relative to
D0005000. Words two and three identify the mask register and bit used by
disconnect. A unique shadow match identifies the selector, without proving
the transfer is active. A duplicate match returns 0xFF. Channel 26 has
read code zero. Channel 25 has no write selector. The two IRQ dispatchers
load the context from the second word of the callback pair into r0.
No observed call to the 11 wrappers establishes a valid programming
sequence or a safe bank selection.

ASIF start inputs are numbered from zero across r0-r3 and the entry
stack. Both handlers build 19-word events. A dash in the generated map
means no store observed, not zero. ADC copies inputs 13–18 and DAC copies
14–19 to event words 0–5. Both copy inputs 0–2 to event words 16–18.
The DAC caller supplies 48000, 16 and 2 at FE27515E..166. ADC inputs 5
and 9 and DAC inputs 4, 5 and 10 have no corresponding event store.

The next DAC buffer frame has 57 words. Word 0 counts lengths beginning
at word 1. The validator sums them and checks the span between start and
stop addresses at words 51 and 52. It checks words 53–54 and 55–56 as
pairs for consistent zero values. The posting routine copies the count,
the selected lengths and both addresses. At FE27B332 a count of 50 or
more goes directly to the zero exit, so zero alone cannot prove a post.
The allocation failure path returns 5. Both observed callers ignore the
posting result. The frame descriptions are for analysis only.

### 1.3.3 interface evidence

| ROM1 location | Check against the ML interface |
| --- | --- |
| FE1718EE, FE1716E0, FE171748 | Three GUI_Control arguments, four words per event, ring cursor at GUI+40, pending count at +12 and queue at +48 |
| FE10A1E2, FE10A2D4 | Switch and controller jump tables. Switch 8 emits 18 and 19 on press and release. This proves the pair independently of the printed key label |
| FE29098A | The dispatch cases load GUICMD log strings for generic button 75, lock off 83, slot cover open 85 and startup check 89. Event 78 is MADE_QR_MWB |
| FE4E3F88, FE2A6CB2, FE2A6CF6 | EventMgr at the pointer in 0x4E88, SW1 at +0x84. The state object and matrix are checked in RAM4 and ROM1 |
| FE49579C, FE49580E, FE495824, FE495BA6 | GUILockTask stores on, muted and off as 0, 1 and 2 at 0x4C48. The old 0x58F4 tracks the display sensor |
| FEF2C14A relocated to 0x20B6 | Five dispatcher arguments, three matrix callback arguments and a word result. Both EVF and ComMgr use this dispatcher |
| FE365B50, FE0DE166 | The assertion branch uses r3 for its target and passes message, file and line in r0 through r2 |
| FE31A52A, FE43DDF2 | PTP loads four registers and copies six stack words. Response dispatch uses the context handle at +0 and callback at +12 |
| FE4A81AE, FE32F554, FE32F5A8, FE32F5BA | Timer callbacks receive expiry and context. Status 0x15 already invokes the overrun callback |
| FE55E62E, FE55E6BE | Mem1ToRaw stores its callback at block offset +4 and forwards two words |

ML samples SW1 on GUI wakeups and dispatches changes locally. A complete
press and release between wakeups can be missed. Check fast taps, display
mute and wake, card-cover shutdown and USB transfers on a real camera.
No dedicated full-shutter GUI event is inferred from the adjacent codes.

Remaining review includes complete parameter types, register ownership,
GUI key meanings, mode-dependent buffer lifetimes and live callback
sequences. The literal scan cannot see every computed pointer or instruction
immediate. The macro comparison detects stale builds. Only the separate
dump assertions check hardware meaning. The stock pair was found in both 5D4 dumps. Only Canon programs the encoder tables.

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
make -C platform/5D4.133 -j8
```

The complete package is `platform/5D4.133/build/magiclantern.zip`.
Use the matching core, symbols and modules together. See `modules.included`
and `modules.5d4`. The camera-specific `mlv_lite` and `silent` products
are built under `build_5d4/`. The combined `rawusb.mo` comes from `usbplus`. A firmware build alone does not package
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

The [experimental 5208-column probe](../../modules/longrow_probe/README.md)
checks wider RAW readout in memory.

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
  2232 × 1261 (default), 1920 × 1080, 1280 × 720 or 2232 × 936 without a Canon movie.
  The smaller sizes are experimental centered crops from the same readout.
  The 16-bit path stays fixed at 1824 × 774. Both paths default to
  **RAW only** with either card. To request a parallel Canon movie in
  uncompressed mode, choose **Canon video → 16-bit + Canon**. This
  selection lasts until restart. LJ92 always captures RAW alone.

The capture task runs ahead of the encoder, then the writer. A Canon
movie start detected during an ML-only take stops further capture even
when the writer is waiting on the card. The LJ92 session logs a detected
overlap as `canon_conflict=1`. This samples Canon's movie recording state
and cannot measure internal Live View codec activity. When the disk queue
exceeds six frames, optional LJ92 metering and audio graphics yield to
the writer. PRE history before the trigger is excluded from this limit.

**RAW histogram** works across these RAW formats and crops. Choose RGB,
Guide or Guide 0.1% before recording. Guide estimates highlight room in
stops and marks low cells with blue dots. The 0.1% option excludes five
high samples per plane from the estimate only. Packed formats use nominal
levels and mark the lowest 1/256 of usable signal. Flat peak warns of a
repeated high maximum below nominal clipping. The 16-bit mode measures
optical black. Busy queues or stale frames can suppress the display.
Verify exposure on the recorded image, especially for small bright lights.

**Huffman advice** estimates alternate code lengths for 14-bit and
12-bit recordings. It never switches encoder tables. The recorder uses
Canon tables for 14, 12 and 10 bits. Plain 16-bit bypasses LJ92.

**DMA and recording faults.** A single acknowledged JPEG job with
invalid frame markers can retry within the normal three attempts. Missing
or duplicate completions, an invalid completion record or an unconfirmed
channel stop end the take and retain the affected memory until restart.
The recorder polls channel 8 for 2 ms before yielding and allows one
25p frame period for idle confirmation. The session log reports the
longest wait in `ch8_idle_max_us`. If Canon owns a different destination
before the first transfer, the recorder cancels that start without
disabling later takes.

In 16-bit mode, the recorder discards copies that take a full frame
period or finish with an unexpected cursor. The loss estimate uses
alternating buffers and excludes intentional half-rate skips. At 250 ms
of continuous copy or reservation delay the writer ends the take. RAW
remains unavailable until the worker exits. In explicit Canon proxy mode
REC still controls Canon recording, even if RAW is unavailable. A late
4K reader completion releases its buffer while the frame stays counted
as lost.

**Extra RAW buffer** defaults to 384 MiB for 1080p LJ92. The recorder
requests extra RAM to hold frames while the card is busy. Fixed sizes
keep a 64 MiB reserve and the actual allocation depends on available RAM.
Choose a smaller size or OFF to leave more memory for other tasks.
Max (test) can leave only 4 MiB free.

**Card warm-up → Before LJ92 take** defaults to Prewrite. It writes
up to 64 MiB of padding into the MLV in 16 MiB NULL blocks so an early
SD stall can happen before frames start arriving. Capture may start
several seconds after pressing Record. Choose OFF for direct start.
Pre-record and RAM tests skip this step. Startup warm-up is separate.
Both the extra buffer and Prewrite can be changed independently and
are saved with the module settings. Neither prevents all frame loss.

The recorder checks for cancellation between writes and stops padding
after four blocks, a write lasting at least 300 ms or a total of one
second, whichever comes first. An in-flight write can exceed that budget.
Prewrite can shift a stall to setup and still leave later stalls. In RAW4K.LOG, setup_ms measures session
entry to capture task creation and first_queue_ms measures session entry to
the first frame seen by the writer (zero if none). Neither includes time
spent waiting for the recorder task to handle the key press. writer_sem
indicates whether the writer can wake on the first queued frame.

**Saved Navy and Fit settings** now select Canon tables at the same
precision. A 2232 × 936 Navy10 trial lost camera response. The recorder
no longer reads or writes the encoder table registers directly. It checks
both tables in each completed JPEG before publishing it. A mismatch stops
the take. Precision reduction still loses information. Black and white
levels are 512/4095 at 12 bits and 128/1023 at 10 bits.

The 2232 × 936 framing adapts eos-m10-raw 94e2eff module/m10_cine.c to
the existing 5D4 pitch. Short 25p tests with waveform and Canon tables
at 12 and 10 bits each saved 122 frames with one missing time slot.

**Capture timing** uses recorder status text during card takes. The encoder
skips a launch window when the preview change and capture restart are
within 1 ms. RAW4K.LOG records launch_deferred, white_retries and meter
scan counts. A deferred launch can use a ring slot without dropping a
frame. The 10-bit recorder checks the observed white JPEG prefix against
the first input pixel and retries a mismatch within the normal attempt
limit. This cannot detect every damaged frame.

**Verify LJ92** defaults off and applies at the start of a take. The
source comparison in magiclantern-eosr `efb84363a`, `src/rectest_r.c`,
and the M10 recorder’s late discard inspired this check. It samples nine
RAW14 words after capture and again after each encode while the input
slot is held. A changed word drops that frame before queueing or retry.
A stable slot may still contain old rows. Use a moving textured scene
and check the decoded images separately. The samples contain image data.

For a 14-bit take, run the following from the repository root with NumPy,
a C compiler and MLV-App sources. Supply every chunk of the last FHD take
in the log. The checker compares the first pixel of each sampled group
by VIDF frame number. It rejects missing accepted frames and any logged
changed frame found in the file. It cannot verify unlogged frames.

```sh
python3 platform/5D4.133/check_lj_verify.py RAW4K.LOG ../MLV-App/src/mlv/liblj92/lj92.c clip.MLV
```

The stop log retains the latest 32 successful attempts, 32 rejected
attempts and 32 write batches separately. Sort by frame and attempt.
Times are microseconds. Clock stamps are hexadecimal and wrap at 32 bits.

- `LJVERIFY` gives total accepted jobs, rejected attempts and changed slots.
- `LJJOB` gives frame, attempt, queued frames, Set clock, first ready and
  acceptance offsets from Set, gate, pre-Start offset from Set, age of the
  latest observed preview swap and kick, callback wait, Stop duration,
  callback error (hex), Huffman error, JPEG bytes, changed flag and nine
  source levels in row order. Gate values 0–3 mean no gate, preview window,
  bit fallback and timeout fallback. Missing offsets use −1 and an unseen
  ready event uses zero. Sampling just before the Start call measures the
  software launch. The wait includes task wakeup and validation.
- `LJBATCH` gives first and last frame numbers, write clock, elapsed time,
  requested bytes and the returned write count. Frame ranges can have gaps.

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
module. See [validation notes](../../doc/research/manual-focus.md) for the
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
- The combined rawusb service and mcpusb are optional. The recorder can
  mirror LJ92 picture and audio blocks when a host arms the USB service.
  Remove stale standalone USB handlers and raw4k2c from the test card first.
- With mlv_lite loaded, leave ordinary RAW video and RAW overlays off to
  select **Movie > Two-card RAW**. It uses 4K 25p input, RAW-only stills,
  Movie Servo AF off and both cards. Output is silent 2304×1296 RAW14 at
  25p. See the [split-file guide](../../modules/raw_video/mlv_lite/two_card/README.rst).
  This setting starts off. Enable it only for a dedicated test.
- **RAW video > Sound** selects Off, Mono (default) or experimental Stereo
  for 1080p25 lossless RAW. The built-in mic is mono. Connect a stereo
  microphone for separate left and right inputs. Choose Stereo
  before the first mono take after power-on. The mono stream stays open
  between takes, so switching from Mono to Stereo requires a restart.
  Stereo requests two channels of 48 kHz, 16-bit PCM. The optional meter
  shows L above R. A failed stereo start cancels recording. Restart if
  shutdown cannot be confirmed. Playback still skips audio. Verify channel
  separation, levels and sync on hardware before relying on a recording.
- **RAW video > Slate and markers** adds scene, shot, take and a keeper flag.
  RATE or SET can mark a running clip. The default leaves both keys alone.
  **Take controls** reports writer losses and card speed. For LJ92, Clip rate
  measures saved bytes over clip duration. Audio report flags missing, padded
  or incomplete audio and dropped callbacks. Equal lengths cannot prove sync.
- The dedicated silent module provides [HDR+ and Night Sight](../../modules/silent/burst/README.md).
  Only Q on Shoot Night Sight requests mechanical exposures. Manual pair
  and last-burst merging still work separately. Remove a stale silent.hid.
- Optional longexp adds [Creative modes](../../modules/longexp/README.rst).
  Storm adds pre-capture and lightning. Movie options include long_mov,
  mv_sharp and hfr_clip. Use one capture mode at a time.
- The ZIP excludes crop_rec (only OFF) and dual_iso (no CMOS tables). sd_clock lacks
  a 5D4 backend. Legacy silent capture and its codec remain excluded.
- autoexpo reads Canon's exposure display block at 0xADA8. On a camera it
  matched Canon's Auto ISO brightness once the meter had settled. Hold the
  half-press for about a second: a shot right after a pause can be dark. ettr stays
  hidden because it needs a photo RAW histogram.
- deflick meters the small linear image inside each saved full-size CR2.
  tests/meter.c compares it with full RAW decodes. It needs no image review.
- dot_tune changes AF microadjustment (0x80040027), which is saved in the
  camera. CONFIG_5D4_AFMA_WRITES in internals.h allows it. Note the original
  value before a scan. A completed scan is not verified on a camera yet.
- img_name is display-only. 0x01000007 is the factory code here and must not
  be written. Canon's File name menu sets the prefix (0x02050004/08/09).
- mlv_play and pic_view remain excluded. Last-take review in mlv_lite
  has its own limited software decoder. mlv_snd uses legacy audio DMA. selftest needs unavailable palette
  and DMA functions. The generic recorders assume control of RAW buffers.

### RAW color calibration

See [RAW color calibration](../../doc/research/raw-color-calibration.md)
for the D65 matrix, Bayer phase and white-level assumptions.
Reproduce the measurements using NumPy and the local MLV-App LJ92 decoder.

```sh
python3 platform/5D4.133/check_fhd.py "$RESEARCH_5D4" ../MLV-App/src/mlv/liblj92/lj92.c
```

### Live buffers and Canon movie statistics

The core reads the completed Imac1 descriptor at 0x3c934, documented in
[the webcam probes](../../doc/5d4-research/usb-webcam.md). It only returns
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
arm-none-eabi-gcc 15.2. Use a fresh build directory and limit parallelism for periodic analysis.

```sh
make -C platform/5D4.133 BUILD_DIR=/tmp/ml-5d4-analysis ML_ANALYZE=1 -j2
python3 tools/test_analyze_compile.py
python3 platform/5D4.133/check_port.py "$RESEARCH_5D4"
```

With `ML_ANALYZE=1`, the shared ARM CC and CXX wrappers run GCC's path-sensitive analyzer for
each C or C++ object compilation, including nested modules and TCC.
They run a separate unoptimized analysis pass with production defines,
target ABI, all default analyzer checkers, fine-grained states, transitive
constraints, follow-up warnings, verbosity 3 and increased exploration
budgets. Normal code generation follows with the original compiler flags.
Assembly, prebuilt libraries and host-only tools are outside this check.

Each analyzed object has a sibling .analyzer.log. A standalone build refreshes
module dependencies, then check_analysis.py checks the core, TCC and
packaged modules before ZIP creation, including cached reports on
incremental builds. The summary is in build/analysis.txt. Missing reports
or analyzer findings stop packaging except for explicit unconditional
fatal stops in known objects and complexity diagnostics. Those diagnostics
mean GCC stopped exploring particular paths or expressions. They remain
in the logs. Other camera builds and unpackaged modules get diagnostics
without the 5D4 package gate. A clean report cannot verify hardware timing,
callback lifetime or behavior under live DMA.
