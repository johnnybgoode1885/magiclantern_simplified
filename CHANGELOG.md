# Changelog

## Unreleased 5D4 1.3.3 work

### 2026-12-28

- Add an experimental electronic shutter to Night Sight on the 5D4. It
  saves 2 to 100 RAW shots for merging on the PC. Use a tripod. Mechanical
  can merge in the camera or save the CR2 list for the PC.

### 2026-12-26

The complete package with these changes has not been tested on a camera.
Most fixes were checked on the PC only. The main USB control functions
passed on a 5D4 in earlier builds: Canon settings, the ML menu list, signed
module installs, the restart and the stack overflow fix.

#### New on the 5D4

- Add experimental stereo sound for 1080p lossless RAW. Left and right and
  the sync with the picture still need a camera check.
- Move two-card RAW into the RAW recorder, under Movie > Two-card RAW. It
  records silent 2304x1296 RAW14 at 25p to both cards. Experimental and off
  by default.
- Save scene, shot and take numbers, a Good take flag and up to 64 markers
  in each lossless RAW clip.
- Record 1080p lossless RAW straight to a PC over USB, without a card file.
  Experimental. If a take fails, the PC names the reason.
- Add HDR+ / Night Sight to the Shoot menu. It merges bursts of full-size
  RAW photos into a DNG and keeps the CR2 files. Shoot Night Sight takes the
  photos itself with the mechanical shutter. Experimental.
- Add longexp, shown as Creative modes. It makes one DNG from a 1080p
  lossless RAW clip: smooth motion, light trails, graduated ND, time sweep,
  slit-scan, clean plate, lightning, double exposure or focus stack.
  Experimental.
- Add Angle lock to the Shutter planner. It keeps the shutter angle, to the
  nearest third stop, when the movie frame rate changes. Experimental.
- Add Cine EI, which shows the 1080p25 preview at another exposure index
  beside the normal one. Exposure and recordings do not change.

#### USB control and desktop tools

- Add a desktop control panel for settings, recording and preview. On a 5D4,
  a script operated its window to connect, set up the camera, record over USB
  and restore the settings. Preview, card recording and photos from the
  window have not been tested on a camera.
- Set up camera in the panel prepares USB recording in one click: 1080p25
  movie Live View, 14-bit lossless RAW and a fixed ISO. Restore camera, also
  done on Disconnect, puts the previous settings back.
- Show a RAW histogram, clipped areas and a sound meter in the panel during
  USB recording, and the recording time left on the PC.
- Renew the camera connection in the panel by itself after a minute without
  use.
- Set more Canon settings over USB: photo quality, recording card, photo or
  movie mode, high frame rate, Movie Servo AF, exposure compensation, drive,
  AF mode, metering, picture style, movie audio, exposure simulation and the
  clock.
- List the whole ML menu over USB and change its plain values. Start
  creative pictures and HDR+ merges there too.
- Move the focus motor in single steps over USB. The camera does not confirm
  the steps, so check the reported distance. ML's own focus features still
  cannot move the lens.
- Set AF microadjustment and run Dot-Tune over USB. Not tested on a camera.
- Install signed ML packages through rawusb, restart an idle camera from the
  PC, and list saved crash logs.
- Create files of up to 64 MiB over USB. Changing an existing file is still
  limited to 1 MiB.
- Fix a stack overflow in Canon's USB task when an update record was on the
  card.
- Keep the old file until the new one has been checked, and restore the
  white balance mode when a change is undone.
- Handle files over 4 GB correctly in USB Files. Renaming one could lose
  most of it.
- Download every piece of a long take, finish downloads on FAT32 and exFAT
  drives, and keep incomplete files as `.part`.

#### Recording and playback fixes

- Never reuse a file name or write into pieces of an older take, in the RAW
  recorder and in mlv_rec.
- Keep correct frame times in 5D4 RAW takes longer than 35 minutes, and fill
  lost sound with silence so that later sound stays in sync.
- Record the next RAW take when REC is pressed while the last one is still
  being saved.
- Fix two-card RAW stopping early with full buffers, and a failed start
  damaging the previous clip.
- Fix mlv_rec hanging after a failed start or when stopping with sound.
- MLV player: delete only pieces of the selected clip, show old .RAW clips
  correctly and handle low memory.
- Start and stop movies from Lua on the 5D4.
- FPS override: bring sound back after recording and keep working when Live
  View closes.

#### Photo and exposure fixes

- Intervalometer: apply settings to the photo they belong to, keep third and
  half ISO steps, and load sequences over 4 KB and negative focus values.
- Auto ETTR: measure all channels, so bright green or blue no longer clips.
- Auto Exposure: respect the minimum ISO and match the shutter to the real
  aperture.
- Gradual Exposure: take the planned number of frames and always remove its
  brightness correction.
- Write the camera's white balance into DNG files made in the camera, and
  report failed writes. Correct the colors for the 550D and 50D.
- Write complete XMP files from Post Deflicker, and count a photo as done
  only when its file was saved.
- Correct the spotmeter, histogram, waveform, HistoBar and focus peaking.
- Use the full-frame value for depth of field on the 5D4.
- Focus stacking: stop with MENU during autofocus and restore the drive
  mode. Lens steps are no longer dropped without a message.
- Restore the old white balance when Auto Kelvin or automatic white balance
  is interrupted.
- Film looks: remove the old look when a LUT fails to load, show Original
  without any film effect, and leave files unchanged with LCD only.
- Dual ISO on the 5D2 uses the chosen second ISO again.

#### Cards, settings and memory

- File Manager: ask before replacing files, and keep the original unless the
  copy is complete.
- Keep the saved settings when the file cannot be read at startup or a write
  fails. Restore defaults no longer turns off the modules, and Undo is
  complete.
- Check the ML files on the card after a Canon format. Do not format when an
  ML folder cannot be read.
- Fix photo buffers that stayed blocked until a restart, a locked shutter
  after an interrupted request, and memory lost with each screenshot.
- Show Preferred card only on the 5D3, where it works.

#### Clip and photo tools

- mlv_dump: refuse to write over an input file, decompress before changing
  the bit depth, keep the last row of odd heights and average over all
  pieces of a clip.
- cr2hdr: keep the original when embedding it fails, and use the white
  balance of each photo.
- Clip recovery and repack accept 4K frames with filler bytes and a last
  piece with only sound. Repack refuses interrupted recordings.
- raw-stack: do not write over recordings, and reject outliers in takes of
  more than 4096 frames. These changes have not been compiled.
- EOSMovieFixer: do not save after a failed repair.

#### Other cameras and builds

- Compile the 7D again. Not tested on a camera.
- Build the 5D4 RAW recorder only for the 5D4. In the general RAW module it
  kept all modules from loading on other cameras.
- Leave modules that cannot load out of the 7D2, 1100D, R5, SX70 and XF605
  packages.

### 2026-12-23 to 2026-12-24

#### Menu and controls

- Show ML settings as pages of Canon's own menu. The classic ML menu stays
  available.
- Bring back Auto Exposure, Deflicker, Dot-Tune and Image Name. Deflicker
  meters each saved full-size CR2. Image Name is display only. Dot-Tune
  changes the camera's saved AF microadjustment, and a full scan has not
  been verified on a camera.
- Add Canon's Auto Lighting Optimizer to the Expo menu.
- Fix ISO values above 6400. ISO 8000 was shown and saved as 12800, and
  32000 and above as Auto. Files recorded earlier keep the wrong value.
- Sample the correct area of the preview for the spotmeter, automatic white
  balance, motion detection and focus score.
- Deliver camera events to modules and Lua scripts that load late. Keep Lua
  scripts loaded while their tasks run.
- Report focus steps that the camera refuses. Lens focus steps are still
  blocked on the 5D4.
- Show a cancelled Bulb Timer shot as cancelled.

#### Movies and RAW recording

- Add long_mov to record Canon movies past 29:59 by starting a new file
  every 29 minutes. Tested with short 1080p25 files only.
- Add hfr_clip for RAW clips of up to 1.4 seconds at 100 fps, 2256x764.
  119.88 fps has not been tried.
- Add mv_sharp to turn off Canon's movie sharpening. Checked in 1080p25.
- Use the full RAW buffer by default and warn when photo quality or a
  setting makes it smaller. Set photo quality to RAW only.
- Tag 1080p LJ92 clips with their real GBRG color pattern. Earlier clips
  have the wrong tag.
- Keep complete frames when a card write fails partway, and report the
  failure at the end of the clip.
- Add experimental HDR+ merging for buffered 4K25 RAW12 takes and for two
  consecutive CR2 photos. Neither has been checked on a camera.

#### Film looks

- Apply filmlook to JPEG files and Canon movies as well as Live View. RAW
  data does not change.
- Add Kodachrome 64, more Konica, Fuji and Kodak color films, expired film,
  halation, matched white balance and grain in saved JPEG files.
- Add 8, 16 and 35 mm film motion and VHS tape faults to 1080p movies up
  to 29.97p. 8 mm and VHS were checked on a camera.
- Rebuild the VHS lines from their causes in real decks: fewer, less regular
  and with a slower tracking bar. Checked on the PC only.

#### Cards, startup and USB

- "Load modules after crash" is now a file, `ML/SETTINGS/NOSKIP`. While it
  exists on either card, modules load even after an unclean shutdown. Delete it
  to get the usual skip back. An older setting of this option is ignored.
- Add cardfmt, which keeps ML and its settings when Canon formats the SD
  card. ML/LOGS is not kept.
- Fix Err 70 at startup with CF and SD cards inserted. ML now waits for
  Canon's GUI, or stays off if it never starts.
- Remember the USB mode instead of asking at every connection.
- Start and stop Canon or ML RAW movies over USB with mcp_usb, and shorten
  its waits during file transfers.
- Recover complete frames from interrupted raw4 journals.

### 2026-12-18 to 2026-12-22

- Add the mcp_usb camera service and its computer tools for files,
  settings, capture and movie format. Writes are off by default and need
  approval. Add signed ML update packages with rollback.
- Draw antialiased text in the ML menu and fix half-drawn screens.
- Add a focus rehearsal and planning tools for framing and exposure, plus
  Live View display aids.
- Improve LJ92 recorder startup and buffering, and add on-camera review of
  the last take. Split MLV files on exFAT cards by default.
- Add an experimental 4K25 RAW14 capture path that uses both JPEG encoders.
- Add computer tools to recover and verify clips. Keep Bayer metadata and
  the default crop in DNG files from mlv_dump.
- Load modules with ARM and Thumb calls between them, and place their
  sections on the correct alignment.

### 2026-12-16

- Default to a 384 MiB extra RAW buffer and Prewrite for 5D4 LJ92 card
  recording to reduce frame drops during SD stalls. Both settings can be
  turned off independently and saved. Prewrite may delay capture by
  several seconds and adds up to 64 MiB per clip.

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

### 2026-12-14

- Filmlook v3 uses the native FHD25 panel matrix with monochrome, fitted looks and a joystick shortcut. The temporary hardware test confirmed color change and restoration in the panel feed. LCD behavior still needs confirmation.
- Hardware feedback exposed flicker, tighter framing and missed dials in filmlook v2. Keep preview off. Raw button handling and a joystick alternative are under offline test.
- Filmlook v2 covers the active Movie Live View image. Hold SET and turn either dial to browse built-in looks or tap SET to compare. Preview starts off and stops during recording.

- Added filmlook to the 5D4 package list. The native Overlay menu offers eight M-Film stocks, 71 Sony-derived settings and four custom LUT slots. The internal LCD preview is experimental. Verified the module on the SD card, with no change to the boot file.
- Added standalone storm for six-frame pre-capture and lightning experiments. Tested the bounded ring, timing and MLV export offline. No hardware installation.

### 2026-12-13

- V15 adds experimental nested exFAT writes under Camera FS mnt/sd with Live View off. The Linux guest verified persistence and deletion on independent mounts of the original volume.
- V14 Camera FS maps actual card files read-only under mnt, samples proc/meminfo on device reads, and adds a sensor LUN for supported movie Live View. QEMU verified nested names, large offsets and changing mock frames.
- V13 adds Camera FS as a separate native FAT12 snapshot alongside writable SD File storage. Includes status, root inventories, private scratch RAM and a validated USB row preference on eject. Linux QEMU mounted the generated volume without FUSE.

- V12 reopens the selector after successful eject. Verified on the physical 5D4 with PTP active and zero asserts. V11 hardware confirmed an ordinary Linux exFAT mount, a persistent file copy, immediate readback of eight written sectors and PTP recovery. The LCD stayed black on V11.
- V11 adds experimental native read/write SD storage, with Canon unmount and remount, USB OUT staging and readback checks. The selector distinguishes File storage from PTP files. Physical SD handoff passed. CF remains untested.

- V10 fixed SD root detection and empty-directory removal. Hardware passed create, read, update, rename, delete, cleanup and PTP return in Files. Added optional POSIX camera views and two independent USB storage units in the Linux emulator. CF was absent on the camera.

- Installed v9 on the 5D4 after PTP recovery. Readback verified the module, v8 backup and unchanged symbol table. Linux mounted the camera as a native read-only MLRAM disk. Eject restored PTP after 132 commands. MENU worked after the LCD went black.

- Verified PTP while USB disk was highlighted. V8 disconnected without Linux storage enumeration. Reproduced a missed restart in the disk worker fixture and corrected the offline candidate.

- Physical usbpipe v12 passed both storage class requests, all 48 commands and PTP recovery. Installed v8 and verified its bytes twice. Saved v7 on the host because the on-card backup differed. Native Linux binding remains unverified.

- Physical usbpipe v10 passed 48 SCSI commands in one PTP window and recovered after 600 ms idle. Temporary v11 stalled before class testing. Added a local-only USB disk selector candidate, protected RAM medium, diagnostics and offline ownership tests. Hardware re-enumeration pending.

- Temporary usbpipe v9 read the complete protected FAT12 RAM disk on a physical 5D4. Verified all 48 status packets and 1,474,560 bytes. Each command used a separate PTP window.

- Physical USB 3 probe returned a temporary mass-storage descriptor and read a RAM disk sector using direct bulk SCSI. PTP recovered after one command. A multiple-command experiment stalled. Native disk mode remains disabled.

- USB v7 starts each connection in PTP and remembers the previous highlight. Idle selector requests Canon playback for dial routing.
- Confirmed both wheels and PTP discovery on the body. Linux in QEMU mounted the experimental SuperSpeed disk and passed VFAT CRUD across four connections.

- USB v6 handles grouped wheel input once per event, saves and restores the LCD backdrop, and exposes selector diagnostics. Added a read-only desktop opener for the Linux Files client.

- USB selector v5 supports anti-aliased labels from an optional standalone font. The classic bitmap fallback remains available.

- USB selector v4 adds a persistent full-screen mode list, joystick navigation, SET confirmation and host inspection of pending selection.

- Added an optional lossless MLV and PCM mirror to USB services, paired recorder build, Linux receiver and offline card comparison. Both modules loaded in EOS QEMU. Physical camera validation remains open.

- Run SCSI on the camera over a
  dedicated PTP lease. Forward USB transfers from Linux without FUSE.
  Verify each write by readback and stop image I/O after a fault.
  Tested on two virtual USB buses and in an ARM handler replay.

- Expand USB services with stock LV RAW
  streaming, indexed recording, MLV export, preview and Linux/SBC webcam.
- Add guarded two-card CRUD, paginated listings, verified file moves,
  Linux removable FAT disk and reviewed folder synchronization.
- Add state and volume inspection, checked diagnostic RAM and remote mode
  selection. Exercise legacy updates in ARM emulation and both PTP receivers,
  SCSI storage and UVC in isolated Linux guests. Physical tests pending.

### 2026-12-12

- Verify 4 GiB of synthetic RAM data over Canon PTP at 396.60 MB/s including
  64 standard storage queries. Add interleave tests to the Linux receiver.
  USB measurements exclude live capture.
- Build an optional combined USB module
  with a remembered connection popup, runtime mode selection, guarded Files
  access and one-frame RAW downloads. Add negotiated FUSE read windows and
  mount locking. Offline tested. Camera validation remains pending.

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
